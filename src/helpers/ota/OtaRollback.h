#pragma once

namespace mesh {
namespace ota {

#if defined(NRF52_PLATFORM) && defined(ENABLE_OTA) && (!defined(OTA_SEEDER_ONLY) || defined(MOTA_MANUAL_COMPANION_SLOTS)) && \
    (defined(OTA_SD_STORE) || defined(OTA_QSPI_STORE) || defined(MOTA_T1000_MANUAL_SLOTS) || defined(MOTA_X1_LFS_SLOTS) || defined(MOTA_MANUAL_NOR))
bool ota_nrf52_trial_pending();
void ota_nrf52_confirm_pending_trial();
#if defined(COMPANION_RADIO_FULL)
bool companion_trial_services_ready();
#endif
#else
inline bool ota_nrf52_trial_pending() { return false; }
inline void ota_nrf52_confirm_pending_trial() {}
#endif

#if defined(NRF52_PLATFORM)
void confirmBootHealth();
#endif

// Called after a successful mesh loop in Companion, repeater, room and sensor.
inline void ota_nrf52_confirm_trial() {
  ota_nrf52_confirm_pending_trial();
#if defined(NRF52_PLATFORM)
  confirmBootHealth();
#endif
}

} // namespace ota
} // namespace mesh
