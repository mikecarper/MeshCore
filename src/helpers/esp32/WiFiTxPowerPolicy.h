#pragma once

#include <stdint.h>

// The SDK accepts quarter-dBm requests in [8, 84]. It maps requests at
// the upper end of that range to its top 20 dBm PHY step. WIFI_TX_POWER_DBM
// can override the automatic board profile's normal setting.
#if defined(WIFI_TX_POWER_DBM)
static_assert(WIFI_TX_POWER_DBM >= 2 && WIFI_TX_POWER_DBM <= 20,
              "WIFI_TX_POWER_DBM must be 2..20 dBm");
#endif

namespace mesh {
namespace wifi {

// One SDK step is 0.25 dBm.
static constexpr int8_t kTxPowerStepUnits = 4;
static constexpr int8_t kTxPowerMinUnits = 8;    // 2 dBm
static constexpr int8_t kTxPowerMaxUnits = 84;   // SDK request for the maximum step

inline bool hasConfiguredTxPowerCap() {
#if defined(WIFI_TX_POWER_DBM)
  return true;
#else
  return false;
#endif
}

// The SDK 0.25 dBm value to write, or 0 when the profile sets no cap.
inline int8_t configuredTxPowerUnits() {
#if defined(WIFI_TX_POWER_DBM)
  const int units = WIFI_TX_POWER_DBM * kTxPowerStepUnits;
  return static_cast<int8_t>(units < kTxPowerMinUnits ? kTxPowerMinUnits
                      : (units > kTxPowerMaxUnits ? kTxPowerMaxUnits : units));
#else
  return 0;
#endif
}

// The driver rounds a requested step down to the nearest table entry, so a
// reported value can sit below the requested one. Compare in whole dBm.
inline int txPowerDbmFromUnits(int8_t units) {
  return units / kTxPowerStepUnits;
}

// ESP-IDF 4.x documents the PHY mapping in esp_wifi_set_max_tx_power(). Some
// versions report the raw requested ceiling, others the table value. Accept
// either, but do not silently accept a stale lower ceiling on a power increase.
inline bool txCeilingSatisfied(int8_t applied, int8_t requested) {
  if (requested < kTxPowerMinUnits || requested > kTxPowerMaxUnits) return false;
  static constexpr int8_t levels[] = {8, 20, 28, 34, 44, 52, 56, 60, 66, 72, 80};
  int8_t mapped = levels[0];
  for (unsigned i = 1; i < sizeof(levels) / sizeof(levels[0]); ++i) {
    if (requested < levels[i]) break;
    mapped = levels[i];
  }
  return applied == requested || applied == mapped;
}

}  // namespace wifi
}  // namespace mesh
