#pragma once

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

namespace mesh { namespace power {

#if defined(NRF52_PLATFORM)
// Live MCU supply, independent of the board's battery divider and calibration.
uint16_t readVddMilliVolts();
#endif

template<class Board>
void formatPowerStatus(Board& board, char* reply, size_t capacity) {
  const char* usb = board.hasUsbPowerDetect()
      ? (board.isUsbPowered() ? "yes" : "no") : "n/a";
  const char* solar = board.hasSolarChargerDetect()
      ? (board.isSolarChargerActive() ? "yes" : "no") : "n/a";
#if defined(NRF52_PLATFORM)
  const unsigned vdd = readVddMilliVolts();
#endif
  const int used = snprintf(reply, capacity,
      "batt:%u mV usb:%s solar_chg:%s ext:%s charger:%s",
      (unsigned)board.getBattMilliVolts(), usb, solar,
      board.isExternalPowered() ? "yes" : "no",
      board.isChargerActive() ? "yes" : "no");
#if defined(NRF52_PLATFORM)
  if (used > 0 && (size_t)used < capacity) {
    if (vdd) snprintf(reply + used, capacity - used, " vdd:%u mV", vdd);
    else snprintf(reply + used, capacity - used, " vdd:n/a");
  }
#else
  (void)used;
#endif
}

} } // namespace mesh::power
