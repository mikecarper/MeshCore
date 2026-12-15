#pragma once

#include <stdint.h>

namespace mesh { namespace power {

// MESH_ROLE_COMPANION is derived from the application sources by client_acl_role.py,
// including BLE, USB and WiFi Companions. A Full Companion running KISS stays
// a Companion. Standalone KISS uses the same per-cell policy as other nodes.
#if MESH_ROLE_COMPANION || defined(COMPANION_RADIO_FULL)
constexpr bool CompanionBatteryDefaults = true;
#else
constexpr bool CompanionBatteryDefaults = false;
#endif

constexpr uint16_t defaultCutoff(unsigned cells = 1) {
  return CompanionBatteryDefaults ? 0 : 2950 * cells;
}

constexpr uint16_t defaultBootlock(uint16_t companionMv, unsigned cells = 1) {
  return CompanionBatteryDefaults ? companionMv : 3350 * cells;
}

}} // namespace mesh::power
