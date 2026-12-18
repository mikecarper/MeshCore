#pragma once

#include <stdint.h>
#include <stdio.h>

namespace mesh { namespace ui {

inline void formatBatteryVoltage(char* text, size_t capacity, uint16_t mv) {
  if (mv == 0) {
    snprintf(text, capacity, "BAT: n/a");
  } else {
    const unsigned centivolts = (unsigned(mv) + 5) / 10;
    snprintf(text, capacity, "BAT: %u.%02uV", centivolts / 100, centivolts % 100);
  }
}

inline void formatServerPower(char* text, size_t capacity, uint16_t mv, bool saving) {
  char battery[16];
  formatBatteryVoltage(battery, sizeof(battery), mv);
  snprintf(text, capacity, "%s PS: %s", battery, saving ? "ON" : "OFF");
}

} }
