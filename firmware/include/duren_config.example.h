// Gateway configuration.
//
// Copy this file to duren_config.h (same folder) and fill in your values.
// duren_config.h is git-ignored so your passwords never get committed.
#pragma once

// Your home Wi-Fi. 2.4 GHz only (the ESP8266 has no 5 GHz radio).
#define WIFI_SSID "your-wifi"
#define WIFI_PASSWORD "your-wifi-password"

// MQTT broker, e.g. the Mosquitto add-on of Home Assistant. Use its IP address:
// ".local" names may not resolve on the ESP8266.
#define MQTT_HOST "192.168.1.10"
#define MQTT_PORT 1883
#define MQTT_USER ""
#define MQTT_PASSWORD ""

// Topics: states go to <MQTT_BASE_TOPIC>/<node id>/..., and Home Assistant
// discovers the sensors under <HA_DISCOVERY_PREFIX>/...
#define MQTT_BASE_TOPIC "duren"
#define HA_DISCOVERY_PREFIX "homeassistant"

// If a node reports "occupied" and then is silent this long (its CLEAR
// message was lost), report "clear" anyway.
#define OCCUPANCY_SAFETY_TIMEOUT_S (12UL * 3600UL)

// Mark a node unavailable if it has not been heard from for this long.
// A node only talks when it sees motion, so pick something longer than the
// longest time nobody walks past it (e.g. a holiday).
#define NODE_STALE_TIMEOUT_S (7UL * 24UL * 3600UL)

// Report a low battery once the ESP's supply falls below this. The node runs
// behind a 3.3 V regulator, so this only drops once the cell is nearly empty.
#define LOW_BATTERY_MV 3150
