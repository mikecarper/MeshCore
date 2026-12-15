#pragma once
#include <stdint.h>

namespace mesh { namespace ota {
// Only acknowledge OTAFIX's armed startup cookies. No flash, watchdog,
// GPREGRET or trial state changes. The adjacent result stays intact.
inline bool bootAttemptArmed(uint32_t word) {
  return word - 0xb81cf340u < 3u;
}

inline bool acknowledgeBoot(volatile uint32_t& word, uint32_t firstLoop, uint32_t now, bool (*trialPending)()) {
  if (!bootAttemptArmed(word) || uint32_t(now - firstLoop) < 10000u || trialPending()) return false;
  word = 0xb81cf343u;
  return true;
}
} } // namespace mesh::ota
