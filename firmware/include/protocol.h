// Shared definitions between the sensor node and the gateway.
#pragma once

#include <stdint.h>

// The gateway gives its Wi-Fi station interface this fixed, locally
// administered MAC address, so sensor nodes can reach it without any
// pairing or per-device configuration. Change it only if it clashes with
// another device on your network (keep the first byte's low two bits = 10).
static const uint8_t DUREN_GATEWAY_MAC[6] = {0x5E, 'D', 'U', 'R', 'E', 'N'};

static const uint32_t DUREN_MAGIC = 0x4E525544;  // "DURN" little-endian
static const uint8_t DUREN_PROTOCOL_VERSION = 1;

enum DurenMsgType : uint8_t {
  DUREN_MSG_MOTION = 1,  // PIR output went high: someone is there
  DUREN_MSG_CLEAR = 2,   // PIR output went low: no motion for the hold time
};

struct __attribute__((packed)) DurenMsg {
  uint32_t magic;     // DUREN_MAGIC
  uint8_t version;    // DUREN_PROTOCOL_VERSION
  uint8_t type;       // DurenMsgType
  uint32_t node_id;   // ESP.getChipId() of the sensor node
  uint16_t vcc_mv;    // supply voltage seen by the ESP, in millivolts
  uint8_t channel;    // Wi-Fi channel the message was sent on
  uint8_t attempts;   // send attempts needed (link-quality hint)
};

static_assert(sizeof(DurenMsg) == 14, "DurenMsg layout changed");
