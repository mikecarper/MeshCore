#pragma once

#include "Radio24GHzProfile.h"
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

namespace mesh { namespace bletx {

#if defined(ESP32_PLATFORM) || defined(NRF52_PLATFORM)
#if defined(NRF52832_XXAA)
static constexpr int8_t levels[] = {-40, -20, -16, -12, -8, -4, 0, 3, 4};
#elif defined(NRF52_PLATFORM)
static constexpr int8_t levels[] = {-40, -20, -16, -12, -8, -4, 0, 2, 3, 4, 5, 6, 7, 8};
#elif defined(CONFIG_IDF_TARGET_ESP32)
static constexpr int8_t levels[] = {-12, -9, -6, -3, 0, 3, 6, 9};
#else
static constexpr int8_t levels[] = {-24, -21, -18, -15, -12, -9, -6, -3,
                                    0, 3, 6, 9, 12, 15, 18, 20};
#endif
static constexpr size_t levelCount = sizeof(levels) / sizeof(levels[0]);

inline bool valid(int dbm) {
  for (int8_t level : levels) if (level == dbm) return true;
  return false;
}

inline int8_t configured(uint8_t encoded) {
  const int saved = int(encoded) - 64;
  if (encoded && valid(saved)) return static_cast<int8_t>(saved);
#if defined(BLE_TX_POWER)
  return BLE_TX_POWER;
#elif defined(HELTEC_LORA_V4) || defined(HELTEC_V4_R8)
  return radio24::screenMayBeFitted() ? levels[0] : levels[levelCount - 1];
#elif defined(NRF52_PLATFORM)
  return 4;
#else
  return 3;
#endif
}

inline uint8_t& preference() {
  static uint8_t encoded = 0;
  return encoded;
}

inline uint32_t& restartAt() {
  static uint32_t deadline = 0;
  return deadline;
}

constexpr int8_t AdvertisingPowerUnknown = INT8_MIN;

inline std::atomic<int8_t>& advertisingPower() {
  static std::atomic<int8_t> power{AdvertisingPowerUnknown};
  return power;
}

inline void formatStatus(char* reply, size_t size, uint8_t encoded) {
  const int8_t desired = configured(encoded);
  const int8_t advertising = advertisingPower().load();
  const char* mode = encoded ? "" : "auto, ";
  if (advertising == AdvertisingPowerUnknown) {
    snprintf(reply, size, "> %s%d dBm | adv unknown", mode, desired);
  } else {
    snprintf(reply, size, "> %s%d dBm | advertising %d dBm%s", mode, desired, advertising,
             advertising == desired ? "" : " (change pending)");
  }
}
#endif

}} // namespace mesh::bletx
