#pragma once

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

namespace mesh { namespace power {

#if defined(NRF52_PLATFORM)
// Live MCU supply, independent of the board's battery divider and calibration.
uint16_t readVddMilliVolts();

// Keep the base power reply in each role's existing CLI text packer.
inline void appendVdd(char* reply, size_t capacity) {
  const size_t used = strnlen(reply, capacity);
  if (used >= capacity) return;
  const unsigned vdd = readVddMilliVolts();
  if (vdd) snprintf(reply + used, capacity - used, " vdd:%u mV", vdd);
  else snprintf(reply + used, capacity - used, " vdd:n/a");
}
#endif

} } // namespace mesh::power
