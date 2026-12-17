#pragma once

#include "SensorManager.h"
#include <RTClib.h>

namespace mesh { namespace gps {

inline void formatCliStatus(SensorManager& sensors, uint8_t mode, bool device_power_saving,
                            char* reply, size_t capacity) {
  if (!capacity) return;
  LocationProvider* gps = sensors.getLocationProvider();
  if (!gps) {
    snprintf(reply, capacity, "Can't find GPS");
    return;
  }

  const char* power = sensors.isGpsPowered() ? "powered" : "unpowered";
  const char* setting = sensors.getSettingByKey("gps");
  if (!setting || strcmp(setting, "1") != 0) {
    snprintf(reply, capacity, "off, %s", power);
    return;
  }

  const char* fix = gps->isValid() ? "fix" : "no fix";
  const int sats = gps->satellitesCount();
  const char* state = modeName(mode, device_power_saving);
  const bool saving = gps->getGPSPowerSaving();
  const uint32_t off = saving ? gps->getNextGPSOff() : 0;
  const uint32_t deadline = !saving || off ? off : gps->getNextGPSOn();
  if (!deadline) {
    snprintf(reply, capacity, "%s, %s, %s, %d sats", state, power, fix, sats);
    if (!saving) return;
  } else {
    const int32_t remaining = int32_t(deadline - uint32_t(millis()));
    unsigned value = remaining > 0 ? unsigned(remaining) / 1000 : 0;
    // Keep the two most significant units, using a single format for all pairs.
    static constexpr char units[] = "smhd";
    static constexpr uint8_t scale[] = {60, 60, 24};
    unsigned unit = 0, lower = 0;
    while (unit < 3 && value >= scale[unit]) {
      lower = value % scale[unit];
      value /= scale[unit];
      ++unit;
    }
    char duration[16];
    if (unit) {
      snprintf(duration, sizeof(duration), "%u%c %u%c", value, units[unit], lower, units[unit - 1]);
    } else {
      snprintf(duration, sizeof(duration), "%us", value);
    }
    snprintf(reply, capacity, "%s, %s (%s in %s)", state, power, off ? "sleep" : "wake", duration);
    if (off && mode != Clock) {
      const size_t used = strlen(reply);
      snprintf(reply + used, capacity - used, ", %s, %d sats", fix, sats);
    }
  }
  const size_t used = strlen(reply);
  const uint32_t sync = gps->getLastValidTimeSync();
  if (sync) {
    const DateTime dt(sync);
    snprintf(reply + used, capacity - used, ", last sync: %02d:%02d - %d/%d/%d UTC",
             dt.hour(), dt.minute(), dt.day(), dt.month(), dt.year());
  } else {
    snprintf(reply + used, capacity - used, ", last sync: none");
  }
}

} }
