#pragma once

#include <stdint.h>

namespace mesh { namespace power {

// Keep the existing one-byte preference. Older images read max as enabled.
constexpr uint8_t maxMode = 2;

inline uint8_t normalizeMode(uint8_t mode) {
  return mode == maxMode ? mode : uint8_t(mode != 0);
}

inline const char* modeName(uint8_t mode) {
  return mode == maxMode ? "max" : (mode ? "on" : "off");
}

}} // namespace mesh::power
