#pragma once

// All receivers that can borrow whole settings pages reserve the same
// 64 KiB arena. Adaptive receivers also check the selected medium at runtime.
#if defined(NRF52_PLATFORM) && defined(ENABLE_OTA) && defined(OTA_FLASH_STORE) && \
    defined(OTA_HYBRID_RAM_STORE) && defined(OTA_SETTINGS_SPILL) && !defined(OTA_SEEDER_ONLY) && \
    ((!defined(OTA_QSPI_STORE) && !defined(OTA_SD_STORE)) || defined(OTA_RAK_AUTO_STORE) || defined(OTA_TOWER_AUTO_STORE))
#define MOTA_SETTINGS_DEFRAG 1
namespace mesh { namespace ota {
bool recoverSettingsDefrag();
void settingsDefrag(const char* args, char* reply);
} }
#else
#define MOTA_SETTINGS_DEFRAG 0
#endif
