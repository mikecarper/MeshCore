#pragma once
#include <stdint.h>
#include "radiolib/SX1262Target.h"
#if MESH_RADIO_AUTO_FAMILY || MESH_RADIO_AUTO_LR1121
#include "LoRaRadioFamily.h"
#endif

namespace mesh {
namespace agcDefaults {
// Universal images only know the physical family after probing the slot.
inline bool sx1262() {
#if MESH_RADIO_AUTO_FAMILY || MESH_RADIO_AUTO_LR1121
  return autoLoRaRxPowerSavingFamily() == LoRaRadioFamily::SX126x;
#elif defined(MESH_RXPS_FIXED_SX1262)
  return true;
#else
  return false;
#endif
}

constexpr uint8_t Policy = 0xA6;
constexpr uint32_t MinimumSeconds = 600;
inline uint8_t marker() { return sx1262() ? Policy : 0; }

inline uint32_t migrateSeconds(uint32_t seconds) {
  return seconds && seconds < MinimumSeconds ? MinimumSeconds : seconds;
}

// Primary intervals are stored in units of four seconds. Only old, untagged
// records use the former 16-second default. Subsequent CLI values are exact.
inline uint8_t primary(uint8_t ticks, uint8_t tag) {
  if (tag == Policy || !sx1262()) return ticks;
  return ticks == 4 ? 0 : uint8_t(migrateSeconds(uint32_t(ticks) * 4) / 4);
}
} // namespace agcDefaults
} // namespace mesh
