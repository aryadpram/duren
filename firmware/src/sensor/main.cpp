// duren sensor node
//
// Runs on the ESP-01/ESP-01S on the duren PCB. The chip is normally fully
// unpowered (CH_PD held low by R4). When the PIR sees motion its output pulls
// CH_PD high through D1 and the ESP boots. The firmware then:
//
//   1. drives GPIO0 high, which holds CH_PD high through R2 (the "latch"),
//   2. sends a MOTION message to the gateway over ESP-NOW,
//   3. turns the radio off and light-sleeps while the PIR output stays high
//      (set the HC-SR501 jumper to H / retrigger, so it stays high while there
//      is movement and for the hold time after it),
//   4. when the PIR output falls, sends a CLEAR message,
//   5. drops GPIO0, which removes its own power until the next motion.
//
// Pairing is automatic: the gateway uses a fixed MAC address (protocol.h) and
// the node finds the gateway's Wi-Fi channel by trying each channel until the
// gateway acknowledges, then remembers that channel in flash.

#include <Arduino.h>
#include <EEPROM.h>
#include <ESP8266WiFi.h>
#include <espnow.h>

extern "C" {
#include <gpio.h>
#include <user_interface.h>
}

#include "protocol.h"

ADC_MODE(ADC_VCC);  // lets ESP.getVcc() read the supply voltage

// Uncomment to print progress on the UART (TX pin), e.g. on a programming jig.
// #define DUREN_DEBUG

#ifdef DUREN_DEBUG
#define LOG(...) Serial.printf(__VA_ARGS__)
#else
#define LOG(...)
#endif

namespace {

constexpr uint8_t LATCH_PIN = 0;  // GPIO0 -> R2 (1k) -> CH_PD
constexpr uint8_t PIR_PIN = 2;    // GPIO2 <- R3 (1k) <- PIR OUT

constexpr uint8_t MAX_CHANNEL = 13;
constexpr uint8_t TRIES_PER_CHANNEL = 3;
constexpr uint32_t ACK_TIMEOUT_MS = 40;

constexpr uint32_t PERSIST_MAGIC = 0x44524E31;  // "1NRD"

struct Persist {
  uint32_t magic;
  uint8_t channel;
};

uint8_t gatewayMac[6];
uint8_t channel = 1;  // last channel the gateway answered on

volatile bool sendDone = false;
volatile bool sendOk = false;

void onSent(uint8_t* /*mac*/, uint8_t status) {
  sendOk = (status == 0);  // 0 = the gateway acknowledged the frame
  sendDone = true;
}

void loadChannel() {
  EEPROM.begin(sizeof(Persist));
  Persist p;
  EEPROM.get(0, p);
  if (p.magic == PERSIST_MAGIC && p.channel >= 1 && p.channel <= MAX_CHANNEL) {
    channel = p.channel;
  }
}

void saveChannel(uint8_t ch) {
  // Only called when the channel changed, so flash wear is negligible.
  const Persist p{PERSIST_MAGIC, ch};
  EEPROM.put(0, p);
  EEPROM.commit();
}

bool radioUp() {
  WiFi.persistent(false);  // never write Wi-Fi settings to flash
  WiFi.mode(WIFI_STA);
  WiFi.disconnect();  // ESP-NOW only; never associate with an access point
  if (esp_now_init() != 0) {
    LOG("esp_now_init failed\n");
    return false;
  }
  esp_now_set_self_role(ESP_NOW_ROLE_CONTROLLER);
  esp_now_register_send_cb(onSent);
  esp_now_add_peer(gatewayMac, ESP_NOW_ROLE_SLAVE, channel, nullptr, 0);
  return true;
}

void radioDown() {
  esp_now_deinit();
  wifi_station_disconnect();
  wifi_set_opmode_current(NULL_MODE);
}

bool sendOn(uint8_t ch, DurenMsg& msg) {
  wifi_set_channel(ch);
  esp_now_set_peer_channel(gatewayMac, ch);
  msg.channel = ch;
  for (uint8_t i = 0; i < TRIES_PER_CHANNEL; ++i) {
    msg.attempts++;
    sendDone = false;
    sendOk = false;
    if (esp_now_send(gatewayMac, reinterpret_cast<uint8_t*>(&msg), sizeof(msg)) != 0) {
      continue;
    }
    const uint32_t start = millis();
    while (!sendDone && millis() - start < ACK_TIMEOUT_MS) {
      delay(1);
    }
    if (sendOk) return true;
  }
  return false;
}

bool send(DurenMsgType type) {
  DurenMsg msg{};
  msg.magic = DUREN_MAGIC;
  msg.version = DUREN_PROTOCOL_VERSION;
  msg.type = type;
  msg.node_id = ESP.getChipId();
  msg.vcc_mv = ESP.getVcc();

  if (sendOn(channel, msg)) {
    LOG("sent type %u on ch %u (%u attempts)\n", type, channel, msg.attempts);
    return true;
  }
  // The gateway's router may have changed channel: search all of them.
  for (uint8_t ch = 1; ch <= MAX_CHANNEL; ++ch) {
    if (ch == channel) continue;
    if (sendOn(ch, msg)) {
      LOG("gateway found on ch %u\n", ch);
      channel = ch;
      saveChannel(ch);
      return true;
    }
  }
  LOG("gateway not reachable\n");
  return false;
}

// Light-sleeps (radio off, GPIO0 still driven high) until the PIR output goes
// low. Falls back to a plain wait if light sleep is not entered.
void sleepWhilePirHigh() {
  while (digitalRead(PIR_PIN) == HIGH) {
    wifi_fpm_set_sleep_type(LIGHT_SLEEP_T);
    wifi_fpm_open();
    gpio_pin_wakeup_enable(GPIO_ID_PIN(PIR_PIN), GPIO_PIN_INTR_LOLEVEL);
    wifi_fpm_do_sleep(0xFFFFFFF);  // "forever": only the GPIO wakes us
    delay(10);                     // the chip actually sleeps in here
    gpio_pin_wakeup_disable();
    wifi_fpm_close();
  }
}

[[noreturn]] void powerOff() {
  digitalWrite(LATCH_PIN, LOW);  // R4 pulls CH_PD low: power is gone
  delay(100);
  // Still running, so something else holds CH_PD high (the PIR fired again,
  // or the module has its own CH_PD pull-up — see README). Sleep as deeply as
  // possible; the next CH_PD low-to-high edge starts us again.
  LOG("CH_PD still high, deep sleeping\n");
  ESP.deepSleep(0);
  while (true) delay(1000);
}

}  // namespace

void setup() {
  // First thing: keep ourselves powered after the PIR pulse ends.
  pinMode(LATCH_PIN, OUTPUT);
  digitalWrite(LATCH_PIN, HIGH);
  pinMode(PIR_PIN, INPUT);

#ifdef DUREN_DEBUG
  Serial.begin(115200);
  LOG("\nduren sensor %08x\n", ESP.getChipId());
#endif

  memcpy(gatewayMac, DUREN_GATEWAY_MAC, sizeof(gatewayMac));
  loadChannel();

  if (radioUp()) send(DUREN_MSG_MOTION);
  radioDown();

  sleepWhilePirHigh();

  if (radioUp()) send(DUREN_MSG_CLEAR);
  radioDown();

  powerOff();
}

void loop() {}
