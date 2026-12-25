// duren gateway
//
// Mains-powered ESP8266 (e.g. Wemos D1 mini) that listens for ESP-NOW
// messages from duren sensor nodes and publishes them to MQTT, with Home
// Assistant MQTT discovery so every node shows up as a device on its own.
//
// Configuration: copy include/duren_config.example.h to include/duren_config.h.

#include <Arduino.h>
#include <ESP8266WiFi.h>
#include <PubSubClient.h>
#include <espnow.h>

extern "C" {
#include <user_interface.h>
}

#include "protocol.h"

#if __has_include("duren_config.h")
#include "duren_config.h"
#else
#warning "include/duren_config.h not found: building with include/duren_config.example.h"
#include "duren_config.example.h"
#endif

namespace {

constexpr size_t MAX_NODES = 16;
constexpr size_t QUEUE_LEN = 16;

// ---------------------------------------------------------------------------
// ESP-NOW receive queue. The callback runs in the Wi-Fi stack's context, where
// blocking network calls are not allowed, so it only copies the message.

struct Received {
  DurenMsg msg;
};

Received queue[QUEUE_LEN];
volatile uint8_t queueHead = 0;  // written by the callback
volatile uint8_t queueTail = 0;  // written by loop()
volatile uint32_t droppedMessages = 0;

void onReceive(uint8_t* /*mac*/, uint8_t* data, uint8_t len) {
  if (len != sizeof(DurenMsg)) return;
  DurenMsg msg;
  memcpy(&msg, data, sizeof(msg));
  if (msg.magic != DUREN_MAGIC || msg.version != DUREN_PROTOCOL_VERSION) return;

  const uint8_t next = (queueHead + 1) % QUEUE_LEN;
  if (next == queueTail) {
    droppedMessages++;
    return;
  }
  queue[queueHead].msg = msg;
  queueHead = next;
}

bool popMessage(DurenMsg& out) {
  if (queueTail == queueHead) return false;
  out = queue[queueTail].msg;
  queueTail = (queueTail + 1) % QUEUE_LEN;
  return true;
}

// ---------------------------------------------------------------------------
// Node bookkeeping.

struct Node {
  uint32_t id = 0;
  bool used = false;
  bool occupied = false;
  bool online = false;
  bool announced = false;  // Home Assistant discovery published
  uint32_t lastSeenMs = 0;
  uint16_t vccMv = 0;
  uint8_t channel = 0;
  uint8_t attempts = 0;
};

Node nodes[MAX_NODES];

Node* findOrAddNode(uint32_t id) {
  Node* freeSlot = nullptr;
  for (Node& n : nodes) {
    if (n.used && n.id == id) return &n;
    if (!n.used && !freeSlot) freeSlot = &n;
  }
  if (!freeSlot) return nullptr;
  *freeSlot = Node{};
  freeSlot->used = true;
  freeSlot->id = id;
  return freeSlot;
}

// ---------------------------------------------------------------------------
// MQTT.

WiFiClient wifiClient;
PubSubClient mqtt(wifiClient);

char gatewayStatusTopic[64];

String nodeTopic(const Node& n, const char* leaf) {
  char buf[64];
  snprintf(buf, sizeof(buf), "%s/%08x/%s", MQTT_BASE_TOPIC, n.id, leaf);
  return String(buf);
}

void publish(const String& topic, const String& payload, bool retain = true) {
  mqtt.publish(topic.c_str(), payload.c_str(), retain);
}

// One Home Assistant discovery message. `extra` is appended inside the JSON.
void announceEntity(const Node& n, const char* component, const char* key,
                    const char* name, const String& stateTopic,
                    const char* extra) {
  char id[16];
  snprintf(id, sizeof(id), "%08x", n.id);

  String topic = String(HA_DISCOVERY_PREFIX) + "/" + component + "/duren_" +
                 id + "/" + key + "/config";

  String p;
  p.reserve(640);
  p += "{\"name\":\"";
  p += name;
  p += "\",\"unique_id\":\"duren_";
  p += id;
  p += "_";
  p += key;
  p += "\",\"state_topic\":\"";
  p += stateTopic;
  p += "\",\"availability_mode\":\"all\",\"availability\":[{\"topic\":\"";
  p += gatewayStatusTopic;
  p += "\"},{\"topic\":\"";
  p += nodeTopic(n, "availability");
  p += "\"}],\"device\":{\"identifiers\":[\"duren_";
  p += id;
  p += "\"],\"name\":\"duren ";
  p += id;
  p += "\",\"manufacturer\":\"duren\",\"model\":\"PIR presence sensor\"}";
  p += extra;
  p += "}";

  publish(topic, p);
}

void announceNode(Node& n) {
  announceEntity(n, "binary_sensor", "occupancy", "Occupancy",
                 nodeTopic(n, "occupancy"), ",\"device_class\":\"occupancy\"");
  announceEntity(n, "binary_sensor", "battery_low", "Battery low",
                 nodeTopic(n, "battery_low"),
                 ",\"device_class\":\"battery\",\"entity_category\":\"diagnostic\"");
  announceEntity(n, "sensor", "voltage", "Supply voltage",
                 nodeTopic(n, "voltage"),
                 ",\"device_class\":\"voltage\",\"unit_of_measurement\":\"V\","
                 "\"state_class\":\"measurement\",\"entity_category\":\"diagnostic\"");
  announceEntity(n, "sensor", "attempts", "Send attempts",
                 nodeTopic(n, "attempts"),
                 ",\"state_class\":\"measurement\",\"icon\":\"mdi:wifi-arrow-up\","
                 "\"entity_category\":\"diagnostic\"");
  n.announced = true;
}

void publishNodeState(const Node& n) {
  publish(nodeTopic(n, "availability"), n.online ? "online" : "offline");
  publish(nodeTopic(n, "occupancy"), n.occupied ? "ON" : "OFF");
  if (n.vccMv) {
    publish(nodeTopic(n, "voltage"), String(n.vccMv / 1000.0f, 2));
    publish(nodeTopic(n, "battery_low"), n.vccMv < LOW_BATTERY_MV ? "ON" : "OFF");
  }
  if (n.attempts) publish(nodeTopic(n, "attempts"), String(n.attempts));
}

void republishAll() {
  for (Node& n : nodes) {
    if (!n.used) continue;
    announceNode(n);
    publishNodeState(n);
  }
}

void onMqttMessage(char* topic, uint8_t* payload, unsigned int len) {
  // Home Assistant restarted: announce everything again.
  if (strcmp(topic, HA_DISCOVERY_PREFIX "/status") == 0 && len == 6 &&
      memcmp(payload, "online", 6) == 0) {
    republishAll();
  }
}

void ensureMqtt() {
  static uint32_t lastAttempt = 0;
  if (mqtt.connected() || WiFi.status() != WL_CONNECTED) return;
  if (lastAttempt && millis() - lastAttempt < 5000) return;
  lastAttempt = millis();

  char clientId[32];
  snprintf(clientId, sizeof(clientId), "duren-gateway-%06x", ESP.getChipId());
  const bool ok = strlen(MQTT_USER)
      ? mqtt.connect(clientId, MQTT_USER, MQTT_PASSWORD, gatewayStatusTopic, 0, true, "offline")
      : mqtt.connect(clientId, gatewayStatusTopic, 0, true, "offline");
  if (!ok) {
    Serial.printf("MQTT connect failed (state %d)\n", mqtt.state());
    return;
  }
  Serial.println("MQTT connected");
  mqtt.publish(gatewayStatusTopic, "online", true);
  mqtt.subscribe(HA_DISCOVERY_PREFIX "/status");
  republishAll();
}

// ---------------------------------------------------------------------------

void handleMessage(const DurenMsg& msg) {
  Node* n = findOrAddNode(msg.node_id);
  if (!n) {
    Serial.printf("node table full, ignoring %08x\n", msg.node_id);
    return;
  }
  n->lastSeenMs = millis();
  n->online = true;
  n->vccMv = msg.vcc_mv;
  n->channel = msg.channel;
  n->attempts = msg.attempts;
  if (msg.type == DUREN_MSG_MOTION) n->occupied = true;
  if (msg.type == DUREN_MSG_CLEAR) n->occupied = false;

  Serial.printf("node %08x %s vcc=%umV ch=%u attempts=%u\n", msg.node_id,
                msg.type == DUREN_MSG_MOTION ? "MOTION" : "CLEAR", msg.vcc_mv,
                msg.channel, msg.attempts);

  if (!mqtt.connected()) return;  // state is republished on reconnect
  if (!n->announced) announceNode(*n);
  publishNodeState(*n);
}

void checkTimeouts() {
  static uint32_t lastCheck = 0;
  if (millis() - lastCheck < 10000) return;
  lastCheck = millis();

  for (Node& n : nodes) {
    if (!n.used) continue;
    const uint32_t silentS = (millis() - n.lastSeenMs) / 1000;
    bool changed = false;
    if (n.occupied && silentS > OCCUPANCY_SAFETY_TIMEOUT_S) {
      n.occupied = false;
      changed = true;
    }
    if (n.online && silentS > NODE_STALE_TIMEOUT_S) {
      n.online = false;
      changed = true;
    }
    if (changed && mqtt.connected()) publishNodeState(n);
  }
}

}  // namespace

void setup() {
  Serial.begin(115200);
  Serial.println("\nduren gateway");

  snprintf(gatewayStatusTopic, sizeof(gatewayStatusTopic), "%s/gateway/status",
           MQTT_BASE_TOPIC);

  WiFi.persistent(false);
  WiFi.mode(WIFI_STA);
  // Sensor nodes send to this fixed address, so they need no pairing.
  uint8_t mac[6];
  memcpy(mac, DUREN_GATEWAY_MAC, sizeof(mac));
  wifi_set_macaddr(STATION_IF, mac);
  // Modem sleep turns the radio off between beacons and drops ESP-NOW frames.
  WiFi.setSleepMode(WIFI_NONE_SLEEP);
  WiFi.setAutoReconnect(true);
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);

  if (esp_now_init() != 0) {
    Serial.println("ESP-NOW init failed, restarting");
    delay(1000);
    ESP.restart();
  }
  esp_now_set_self_role(ESP_NOW_ROLE_SLAVE);
  esp_now_register_recv_cb(onReceive);

  mqtt.setServer(MQTT_HOST, MQTT_PORT);
  mqtt.setBufferSize(1024);  // discovery messages are larger than the default 256
  mqtt.setCallback(onMqttMessage);

  Serial.printf("gateway MAC %s\n", WiFi.macAddress().c_str());
}

void loop() {
  static bool wasConnected = false;
  const bool connected = WiFi.status() == WL_CONNECTED;
  if (connected != wasConnected) {
    wasConnected = connected;
    if (connected) {
      Serial.printf("Wi-Fi connected, IP %s, channel %d\n",
                    WiFi.localIP().toString().c_str(), WiFi.channel());
    } else {
      Serial.println("Wi-Fi disconnected");
    }
  }

  ensureMqtt();
  mqtt.loop();

  DurenMsg msg;
  while (popMessage(msg)) handleMessage(msg);

  static uint32_t reportedDrops = 0;
  if (droppedMessages != reportedDrops) {
    reportedDrops = droppedMessages;
    Serial.printf("receive queue overflow, %u messages dropped\n", reportedDrops);
  }

  checkTimeouts();
}
