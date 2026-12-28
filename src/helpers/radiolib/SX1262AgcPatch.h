#pragma once

#include <stdint.h>

// Match upstream's selector, with the ST workaround as our default.
#ifndef SX126X_REGISTER_PATCH
#define SX126X_REGISTER_PATCH 2
#endif
static_assert(SX126X_REGISTER_PATCH >= 0 && SX126X_REGISTER_PATCH <= 2,
              "SX126X_REGISTER_PATCH must be 0 (off), 1 (legacy) or 2 (ST)");

// Select once before radio initialization. A reboot resets both the old
// register value and the chip's limited retention list before changing modes.
inline uint8_t& sx126xAgcPatchMode() {
  static uint8_t mode = SX126X_REGISTER_PATCH;
  return mode;
}

inline uint16_t sx126xAgcPatchAddress() {
  switch (sx126xAgcPatchMode()) {
    case 1: return 0x08B5;
    case 2: return 0x08A3;
    default: return 0;
  }
}
