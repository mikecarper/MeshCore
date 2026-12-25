#pragma once
#include <stdint.h>
namespace mesh {
// Auto uses a fixed timer on a single profile. With Radio2 enabled the
// wrapper owns the legacy step after a successful long primary refresh.
constexpr uint32_t AGC_OLD_AUTO = UINT32_MAX;
constexpr uint32_t AGC_OLD_AUTO_SINGLE_MS = 240000UL;
inline bool validOldAGCInterval(uint32_t value) {
  return value == AGC_OLD_AUTO || value <= 86400;
}
inline uint32_t oldAGCIntervalMillis(uint32_t value) {
  return value <= 86400 ? value * 1000UL : 0;
}
} // namespace mesh
