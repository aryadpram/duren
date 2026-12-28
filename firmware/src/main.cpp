#include <Arduino.h>
#include <espnow.h>
#include <ESP8266WiFi.h>
#include <user_interface.h>

#define SENDER // Comment this line if you want to use the receiver code

uint8_t receiverAddress[] = {0x5E, 0x44, 0x55, 0x52, 0x45, 0x4E};  // MAC address of receiver, the receiver sets this by itself

// Data sent from sender to receiver
struct Message {
  uint32_t deviceID;
  uint16_t voltage;  // in mV
  uint8_t motion;    // 1 = motion, 0 = clear
};

#ifdef SENDER

  #include <EEPROM.h>
  #include <gpio.h>

  ADC_MODE(ADC_VCC);  // Needed to read the voltage

  const int latchPin = 0;  // Keeps the ESP on while HIGH
  const int pirPin = 2;

  uint8_t channel = 1;  // WiFi channel of the receiver
  volatile bool sent = false;
  volatile bool delivered = false;

  // ESPNOW callback function
  void onDataSent(uint8_t* mac, uint8_t status) {
    delivered = (status == 0);
    sent = true;
  }

  bool sendOnChannel(uint8_t ch, Message& message) {
    wifi_set_channel(ch);
    esp_now_set_peer_channel(receiverAddress, ch);

    for (int i = 0; i < 3; i++) {
      sent = false;
      delivered = false;
      esp_now_send(receiverAddress, (uint8_t*)&message, sizeof(message));

      unsigned long start = millis();
      while (!sent && millis() - start < 40) delay(1);  // Wait until it is really sent
      if (delivered) return true;
    }
    return false;
  }

  void sendMessage(uint8_t motion) {
    WiFi.persistent(false);
    WiFi.mode(WIFI_STA);
    WiFi.disconnect();

    if (esp_now_init() == 0) {
      esp_now_set_self_role(ESP_NOW_ROLE_CONTROLLER);
      esp_now_register_send_cb(onDataSent);
      esp_now_add_peer(receiverAddress, ESP_NOW_ROLE_SLAVE, channel, NULL, 0);

      Message message;
      message.deviceID = ESP.getChipId();
      message.voltage = ESP.getVcc();
      message.motion = motion;

      if (!sendOnChannel(channel, message)) {
        // Router might have changed channel, try all of them
        for (uint8_t ch = 1; ch <= 13; ch++) {
          if (ch != channel && sendOnChannel(ch, message)) {
            channel = ch;
            EEPROM.write(0, channel);  // Remember it for next time
            EEPROM.commit();
            break;
          }
        }
      }
      esp_now_deinit();
    }

    // Turn off the radio
    wifi_station_disconnect();
    wifi_set_opmode_current(NULL_MODE);
  }

  // Light sleep until PIR goes low
  void waitForClear() {
    while (digitalRead(pirPin) == HIGH) {
      wifi_fpm_set_sleep_type(LIGHT_SLEEP_T);
      wifi_fpm_open();
      gpio_pin_wakeup_enable(GPIO_ID_PIN(pirPin), GPIO_PIN_INTR_LOLEVEL);
      wifi_fpm_do_sleep(0xFFFFFFF);  // Sleep until the pin wakes it up
      delay(10);
      gpio_pin_wakeup_disable();
      wifi_fpm_close();
    }
  }

  void setup() {
    pinMode(latchPin, OUTPUT);
    digitalWrite(latchPin, HIGH);  // Keep itself on
    pinMode(pirPin, INPUT);

    EEPROM.begin(1);
    uint8_t savedChannel = EEPROM.read(0);
    if (savedChannel >= 1 && savedChannel <= 13) channel = savedChannel;

    sendMessage(1);
    waitForClear();
    sendMessage(0);
  }

  void loop() {
    digitalWrite(latchPin, LOW);  // Turn itself off
    delay(100);
    ESP.deepSleep(0);  // Only gets here if something still keeps it on
  }

#else

  #include <WiFiManager.h>
  #include <PubSubClient.h>

  // MQTT Parameters
  const char* mqttServer = "192.168.1.10";  // IP address of your MQTT broker
  int port = 1883;
  const char* mqttClientId = "duren-gateway";
  const char* mqttUsername = "";
  const char* mqttPassword = "";  // Don't push your password to GitHub
  const char* statusTopic = "duren/gateway/status";

  const int maxDevices = 16;
  const int queueSize = 16;
  const int lowBattery = 3150;                           // in mV
  const unsigned long clearTimeout = 12UL * 3600 * 1000;  // Clear if there is no news for 12 hours
  const unsigned long offlineTimeout = 7UL * 24 * 3600 * 1000;  // Offline if there is no news for 7 days

  struct Device {
    uint32_t id;  // 0 = empty
    uint16_t voltage;
    bool motion;
    bool online;
    unsigned long lastSeen;
  };

  Device devices[maxDevices];
  Message queue[queueSize];
  volatile int queueHead = 0;
  volatile int queueTail = 0;

  WiFiManager wm;
  WiFiClient espClient;
  PubSubClient client(espClient);

  // ESPNOW callback function, only saves the message because MQTT can't be used in here
  void onDataRecv(uint8_t* mac, uint8_t* incomingData, uint8_t len) {
    int next = (queueHead + 1) % queueSize;
    if (len != sizeof(Message) || next == queueTail) return;
    memcpy(&queue[queueHead], incomingData, len);
    queueHead = next;
  }

  void publishState(Device& device, const char* name, const char* value) {
    char topic[48];
    snprintf(topic, sizeof(topic), "duren/%06x/%s", device.id, name);
    client.publish(topic, value, true);
  }

  void publishDevice(Device& device) {
    char voltage[8];
    snprintf(voltage, sizeof(voltage), "%u.%02u", device.voltage / 1000, device.voltage % 1000 / 10);

    publishState(device, "occupancy", device.motion ? "ON" : "OFF");
    publishState(device, "voltage", voltage);
    publishState(device, "battery", device.voltage < lowBattery ? "ON" : "OFF");
    publishState(device, "availability", device.online ? "online" : "offline");
  }

  // Makes the device show up in Home Assistant by itself
  void addToHomeAssistant(Device& device, const char* type, const char* name, const char* extra) {
    char topic[96];
    char config[512];
    snprintf(topic, sizeof(topic), "homeassistant/%s/duren_%06x/%s/config", type, device.id, name);
    snprintf(config, sizeof(config),
      "{\"name\":\"%s\",\"unique_id\":\"duren_%06x_%s\",\"state_topic\":\"duren/%06x/%s\","
      "\"device_class\":\"%s\"%s,\"availability_mode\":\"all\","
      "\"availability\":[{\"topic\":\"%s\"},{\"topic\":\"duren/%06x/availability\"}],"
      "\"device\":{\"identifiers\":[\"duren_%06x\"],\"name\":\"duren %06x\"}}",
      name, device.id, name, device.id, name, name, extra, statusTopic, device.id, device.id, device.id);
    client.publish(topic, config, true);
  }

  void addDevice(Device& device) {
    addToHomeAssistant(device, "binary_sensor", "occupancy", "");
    addToHomeAssistant(device, "binary_sensor", "battery", "");
    addToHomeAssistant(device, "sensor", "voltage", ",\"unit_of_measurement\":\"V\"");
  }

  void handleMessage(Message& message) {
    for (Device& device : devices) {
      if (device.id != 0 && device.id != message.deviceID) continue;

      bool isNew = (device.id == 0);
      device.id = message.deviceID;
      device.voltage = message.voltage;
      device.motion = message.motion;
      device.online = true;
      device.lastSeen = millis();

      Serial.printf("%06x %s %u mV\n", device.id, device.motion ? "motion" : "clear", device.voltage);
      if (client.connected()) {
        if (isNew) addDevice(device);
        publishDevice(device);
      }
      return;
    }
    Serial.println("Too many devices");
  }

  void checkTimeouts() {
    for (Device& device : devices) {
      if (device.id == 0) continue;
      unsigned long silent = millis() - device.lastSeen;
      bool changed = false;

      if (device.motion && silent > clearTimeout) {
        device.motion = false;
        changed = true;
      }
      if (device.online && silent > offlineTimeout) {
        device.online = false;
        changed = true;
      }
      if (changed) publishDevice(device);
    }
  }

  void reconnect() {
    static unsigned long lastTry = 0;
    if (lastTry != 0 && millis() - lastTry < 5000) return;  // Try every 5 seconds
    lastTry = millis();

    if (client.connect(mqttClientId, mqttUsername, mqttPassword, statusTopic, 0, true, "offline")) {
      Serial.println("Connected to MQTT broker");
      client.publish(statusTopic, "online", true);
      for (Device& device : devices) {
        if (device.id == 0) continue;
        addDevice(device);
        publishDevice(device);
      }
    } else {
      Serial.println("Failed to connect to MQTT broker");
    }
  }

  void setup() {
    Serial.begin(115200);

    WiFi.mode(WIFI_STA);
    wifi_set_macaddr(STATION_IF, receiverAddress);

    wm.setConfigPortalTimeout(180);  // Try again if the router was just slow to turn on
    if (!wm.autoConnect("Gateway Duren")) ESP.restart();

    // The MAC address can change back after the WiFi setup page is used
    uint8_t mac[6];
    wifi_get_macaddr(STATION_IF, mac);
    if (memcmp(mac, receiverAddress, 6) != 0) ESP.restart();

    WiFi.setSleepMode(WIFI_NONE_SLEEP);  // Or else it will miss messages
    client.setServer(mqttServer, port);
    client.setBufferSize(768);  // Home Assistant config is long

    if (esp_now_init() != 0) {
      Serial.println("ESP-NOW initialization failed");
      ESP.restart();
    }

    esp_now_set_self_role(ESP_NOW_ROLE_SLAVE);
    esp_now_register_recv_cb(onDataRecv);  // Register callback
  }

  void loop() {
    if (!client.connected()) reconnect();  // Reconnect if MQTT is disconnected
    client.loop();  // Maintain MQTT connection

    while (queueTail != queueHead) {
      handleMessage(queue[queueTail]);
      queueTail = (queueTail + 1) % queueSize;
    }

    if (client.connected()) checkTimeouts();
  }

#endif
