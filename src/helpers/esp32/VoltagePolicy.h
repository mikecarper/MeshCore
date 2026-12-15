#pragma once

#include <stdint.h>
#include <string.h>
#include "../BatteryCutoff.h"

namespace mesh { namespace esp32 { namespace voltage {

using mesh::power::LowSamples;
constexpr uint32_t UlpPeriodUs = 60000000;
constexpr uint32_t TimerSeconds = 60 * 60;
constexpr uint32_t BackupSeconds = 6 * TimerSeconds;

struct Policy {
  uint16_t cutoff = 0;
  uint16_t boot = 0;
  bool timer = false;

  bool valid(unsigned cells) const {
    const unsigned min = 2500 * cells, max = 4200 * cells;
    return (!cutoff || (cutoff >= min && cutoff < max))
        && (!boot || (boot >= min && boot <= max))
        && (!cutoff || (recovery(cells) > cutoff && recovery(cells) <= max));
  }

  uint16_t recovery(unsigned cells) const {
    return boot ? boot : cutoff ? cutoff + 200 * cells : 0;
  }

  // The NVS entry is a single checked 32-bit value, including the format tag.
  uint32_t pack() const {
    return 0xa0000000UL | (uint32_t(timer) << 28) | (uint32_t(boot) << 14) | cutoff;
  }
  bool unpack(uint32_t value, unsigned cells) {
    Policy candidate;
    candidate.cutoff = value & 0x3fff;
    candidate.boot = (value >> 14) & 0x3fff;
    candidate.timer = (value >> 28) & 1;
    if (candidate.pack() != value || !candidate.valid(cells)) return false;
    *this = candidate;
    return true;
  }

  bool setLevel(bool isBoot, const char* text, unsigned cells) {
    uint32_t level = 0;
    if (strcmp(text, "off") != 0) {
      for (; *text; ++text) {
        if (*text < '0' || *text > '9') return false;
        level = level * 10 + (*text - '0');
        if (level > 4200 * cells) return false;
      }
      if (!level) return false;
    }
    Policy candidate = *this;
    if (isBoot) candidate.boot = level;
    else candidate.cutoff = level;
    if (!candidate.valid(cells)) return false;
    *this = candidate;
    return true;
  }
};

inline bool validReading(uint16_t mv, unsigned cells) {
  return mv > 1000 * cells && mv <= 5000 * cells;
}

// The ULP only requests a wake. Recheck with the calibrated board driver
// before starting the radio, even when the timer rather than the ULP woke us.
inline uint16_t wakeCounts(uint16_t raw, uint16_t mv, uint16_t resume) {
  if (!mv || !resume || raw < 16 || raw >= 4095) return 0;
  const uint32_t counts = (uint32_t(raw) * resume + mv - 1) / mv;
  return counts > raw && counts < 4095 ? counts : 0;
}

}}} // namespace mesh::esp32::voltage
