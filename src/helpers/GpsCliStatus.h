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
  if (!gps->getGPSPowerSaving()) {
    snprintf(reply, capacity, "%s, %s, %s, %d sats", state, power, fix, sats);
    return;
  }

  const uint32_t off = gps->getNextGPSOff();
  const uint32_t deadline = off ? off : gps->getNextGPSOn();
  if (!deadline) {
    snprintf(reply, capacity, "%s, %s, %s, %d sats", state, power, fix, sats);
  } else {
    const int32_t remaining = int32_t(deadline - uint32_t(millis()));
    const unsigned secs = remaining > 0 ? unsigned(remaining) / 1000 : 0;
    char duration[16];
    if (secs >= 86400) {
      snprintf(duration, sizeof(duration), "%ud %uh", secs / 86400, secs / 3600 % 24);
    } else if (secs >= 3600) {
      snprintf(duration, sizeof(duration), "%uh %um", secs / 3600, secs / 60 % 60);
    } else if (secs >= 60) {
      snprintf(duration, sizeof(duration), "%um %us", secs / 60, secs % 60);
    } else {
      snprintf(duration, sizeof(duration), "%us", secs);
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
