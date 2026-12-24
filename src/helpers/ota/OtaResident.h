#pragma once

// Lab only. The two stack images use the full-image transfer protocol with
// their own target and hardware IDs. Neither one is an application image.
#if defined(MESH_NRF52_RESIDENT_UPDATE)
#include "MotaContainer.h"
#include "OtaPreApp.h"
#include <string.h>

#if !MESH_NRF52_OPTIONAL_S140 || MOTA_PREAPP_PAGES != 16 || !defined(OTA_FLASH_STORE) || \
    !defined(OTA_HYBRID_RAM_STORE) || defined(OTA_QSPI_STORE) || defined(OTA_SD_STORE) || \
    defined(OTA_SEEDER_ONLY) || defined(OTA_BOOTLOADER_MIGRATION)
#error "Resident updates require the dedicated GP16 internal-flash repeater"
#endif

namespace mesh {
namespace ota {

#if defined(RAK_3401)
constexpr uint32_t RESIDENT_BOARD = 0x5A340100u;
constexpr char RESIDENT_HW[32] = "RESIDENT_RAK3401";
#elif defined(HELTEC_T096)
constexpr uint32_t RESIDENT_BOARD = 0x5A009600u;
constexpr char RESIDENT_HW[32] = "RESIDENT_T096";
#else
#error "No qualified resident profile for this board"
#endif

constexpr uint32_t RESIDENT_ZEPHYR = RESIDENT_BOARD + 1;
constexpr uint32_t RESIDENT_S140 = RESIDENT_BOARD + 2;
constexpr uint32_t RESIDENT_START = 0x1000;
constexpr uint32_t RESIDENT_ZEPHYR_SIZE = MOTA_PREAPP_BEGIN - RESIDENT_START;
constexpr uint32_t RESIDENT_S140_SIZE = MOTA_PREAPP_END - RESIDENT_START;
constexpr uint8_t RESIDENT_APPLY = 0x69;
constexpr uint8_t RESIDENT_PROBE = 0x68;
extern "C" bool mesh_nrf52_has_s140();

// The loader authenticates the complete current stack before booting.
// The application independently rules out a torn or wrong-size S140 header.
inline uint32_t resident_destination() {
  if (mesh_nrf52_has_s140()) return RESIDENT_ZEPHYR;
  return mota_preapp_no_softdevice() ? RESIDENT_S140 : 0;
}

inline bool resident_geometry(uint32_t target, uint32_t size, uint32_t offset) {
  return ((target == RESIDENT_ZEPHYR && size == RESIDENT_ZEPHYR_SIZE) ||
          (target == RESIDENT_S140 && size == RESIDENT_S140_SIZE)) &&
         offset == 8 + MOTA_MFL + 4 * (size / 1024);
}

inline bool resident_manifest(const MotaManifest& m, uint32_t target) {
  static const uint8_t zero[8] = {};
  return m.format_ver == MOTA_APP_FORMAT_VER && m.flags == (MFLAG_FULL | MFLAG_SIGNED) &&
      m.hash_algo == HASH_ALGO_SHA256 && m.codec_id == CODEC_FULL &&
      m.target_id == target && m.fw_version == 1 && m.block_size_log2 == 10 &&
      m.image_size == m.payload_size &&
      resident_geometry(target, m.payload_size, 8 + MOTA_MFL + 4 * m.block_count) &&
      !memcmp(m.hw_id, RESIDENT_HW, sizeof(RESIDENT_HW)) && !memcmp(m.base_hash, zero, 8);
}

void ota_arm_resident_reboot(uint8_t request);

} // namespace ota
} // namespace mesh
#endif
