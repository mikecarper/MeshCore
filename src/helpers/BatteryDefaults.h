#pragma once

#include <stdint.h>

namespace mesh { namespace power {

// MESH_ROLE_COMPANION is derived from the application sources by client_acl_role.py,
// including BLE, USB and WiFi Companions. A Full Companion running KISS stays
// a Companion. Only builds that select a cutoff use the shared confirmation
// and recovery path. Other Companions retain the existing UI and board policy.
#if (MESH_ROLE_COMPANION || defined(COMPANION_RADIO_FULL)) && !defined(MESH_BATTERY_MIN_MV)
constexpr bool CompanionBatteryDefaults = true;
#else
constexpr bool CompanionBatteryDefaults = false;
#endif

#ifdef MESH_BATTERY_MIN_MV
constexpr uint16_t defaultCutoff(unsigned = 1) {
  return MESH_BATTERY_MIN_MV;  // Pack mV. Sources in docs/battery_monitoring.md.
}

constexpr unsigned higherVoltage(unsigned a, unsigned b) {
  return a > b ? a : b;
}

constexpr uint16_t defaultBootlock(uint16_t boardMv, unsigned cells = 1) {
  // Keep at least 50 mV/cell of hysteresis for boards rated above 3.30 V.
  return higherVoltage(boardMv, higherVoltage(3350 * cells, defaultCutoff() + 50 * cells));
}
#else
constexpr uint16_t defaultCutoff(unsigned cells = 1) {
  return CompanionBatteryDefaults ? 0 : 2950 * cells;
}

constexpr uint16_t defaultBootlock(uint16_t boardMv, unsigned cells = 1) {
  return CompanionBatteryDefaults ? boardMv : 3350 * cells;
}
#endif

}} // namespace mesh::power
