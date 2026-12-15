#pragma once

#include "BatteryDefaults.h"

namespace mesh { namespace power {

// A short transmit load can depress a cold cell. A low observation starts
// confirmation, but is not one of the ten subsequent samples. Never replay a
// missed slot or count the same conversion more than once.
struct LowSamples {
  uint32_t last = 0;
  uint16_t cutoff = 0;
  uint16_t minimum = 1000;
  uint8_t count = 0;
  bool started = false;

  bool confirming() const { return !CompanionBatteryDefaults && count != 0; }
  bool due(uint32_t now) const {
    return !started || uint32_t(now - last) >= interval();
  }
  uint32_t interval() const {
    return CompanionBatteryDefaults ? 30000UL : confirming() ? 1000UL : 300000UL;
  }
  // Only fresh local readings from the sketch may start or cancel confirmation.
  // Only the scheduled ADC service may advance it or shut down.
  void reported(uint32_t now, uint16_t mv) {
    if (CompanionBatteryDefaults || !started || !cutoff) return;
    const bool low = mv > minimum && mv < cutoff;
    if ((confirming() && low) || (!confirming() && mv <= minimum)) return;
    last = now;
    count = low ? 1 : 0;
  }
  bool observe(uint32_t now, bool low) {
    if (!due(now)) return false;
    if (confirming() && uint32_t(now - last) >= 2000UL) count = 0;
    started = true;
    last = now;
    count = low ? count + 1 : 0;
    return count >= (CompanionBatteryDefaults ? 3 : 11);
  }

  uint32_t sleepBudget(uint32_t now, uint32_t budget) const {
    if (CompanionBatteryDefaults || !started || !cutoff) return budget;
    const uint32_t elapsed = now - last;
    // If another operation deferred a due reading, yield before retrying.
    const uint32_t remaining = elapsed < interval() ? interval() - elapsed : 25;
    return remaining < budget ? remaining : budget;
  }
};

// Shared by the board's ADC service and the role's normal and emergency sleep.
inline LowSamples& batteryCutoffSamples() {
  static LowSamples samples;
  return samples;
}

inline uint16_t reportBatteryReading(uint16_t mv, uint32_t now) {
#if defined(ESP32_PLATFORM) || defined(NRF52_PLATFORM)
  batteryCutoffSamples().reported(now, mv);
#else
  (void)now;
#endif
  return mv;
}

}} // namespace mesh::power
