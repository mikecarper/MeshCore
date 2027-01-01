#pragma once

// Stack images use the full-image transfer protocol with their own target
// and hardware IDs. They must never be installed as application images.
#if defined(MESH_NRF52_RESIDENT_UPDATE)
#include "MotaContainer.h"
#include "OtaFlashLayout_nrf52.h"
#include "OtaPreApp.h"
#include <string.h>

#if !MESH_NRF52_OPTIONAL_S140 || (MOTA_PREAPP_PAGES != 24 && MOTA_PREAPP_PAGES < 37) || !defined(OTA_FLASH_STORE) || \
    !defined(OTA_HYBRID_RAM_STORE) || \
    ((defined(OTA_QSPI_STORE) || defined(OTA_SD_STORE)) && \
     !(defined(MOTA_SD06_BOARD) && (defined(OTA_RAK_AUTO_STORE) || \
       (defined(OTA_TOWER_AUTO_STORE) && MOTA_SD06_BOARD == 0x5A000220)))) || \
    defined(OTA_SEEDER_ONLY) || (defined(OTA_BOOTLOADER_MIGRATION) && !defined(MESH_GP37_STANDARD_PACK))
#error "Resident updates require an internal hybrid receiver"
#endif

namespace mesh {
namespace ota {

#if defined(MESH_GP37_STANDARD_PACK)
constexpr uint32_t RESIDENT_BOARD = MOTA_TARGET_ID;
constexpr char RESIDENT_HW[32] = "RESIDENT_SD06";
#else
constexpr uint32_t RESIDENT_PROFILE = MOTA_PREAPP_PAGES >= 37 ? 0x10u : 0u;
#if defined(RAK_3401)
constexpr uint32_t RESIDENT_BOARD = 0x5A340100u + RESIDENT_PROFILE;
constexpr char RESIDENT_HW[32] = "RESIDENT_RAK3401";
#elif defined(HELTEC_T096)
constexpr uint32_t RESIDENT_BOARD = 0x5A009600u + RESIDENT_PROFILE;
constexpr char RESIDENT_HW[32] = "RESIDENT_T096";
#elif MOTA_PREAPP_PAGES >= 37 && defined(GAT562_30S_MESH_KIT)
constexpr uint32_t RESIDENT_BOARD = 0x5A056210u;
constexpr char RESIDENT_HW[32] = "RESIDENT_GAT562_30S";
#elif MOTA_PREAPP_PAGES >= 37 && defined(HELTEC_TOWER_V2)
constexpr uint32_t RESIDENT_BOARD = 0x5A000210u;
constexpr char RESIDENT_HW[32] = "RESIDENT_TOWER_V2";
#else
#error "No qualified resident profile for this board"
#endif
#endif

constexpr uint32_t RESIDENT_ZEPHYR = RESIDENT_BOARD + 1;
#if defined(MOTA_SD06_BOARD)
constexpr uint32_t RESIDENT_S140 = MOTA_SD06_BOARD + 2;
#else
constexpr uint32_t RESIDENT_S140 = RESIDENT_BOARD + 2;
#endif
constexpr uint32_t RESIDENT_START = 0x1000;
// Both profiles restore the same exact S140 image. Keep its first 13
// pages separate until activation, regardless of the delta staging area.
constexpr uint32_t RESIDENT_TAIL_START = 0xE000u;
constexpr uint32_t RESIDENT_ZEPHYR_SIZE = RESIDENT_TAIL_START - RESIDENT_START;
constexpr uint32_t RESIDENT_TAIL_BYTES = MOTA_PREAPP_END - RESIDENT_TAIL_START;
constexpr uint32_t RESIDENT_S140_SIZE = MOTA_PREAPP_END - RESIDENT_START;
// Reuse the portable app boundary, with no ExtraFS occupying the space
// above it on these repeaters. Count the layout and EndF in the limit.
constexpr uint32_t RESIDENT_APP_END = MOTA_NRF52_EXTRAFS_START - (MOTA_PREAPP_PAGES == 38 ? 4096u : 0u);
constexpr uint32_t RESIDENT_APP_LIMIT = RESIDENT_APP_END - MOTA_PREAPP_END;
static_assert(RESIDENT_APP_LIMIT == (MOTA_PREAPP_PAGES == 38 ? 688u : 696u) * 1024u &&
              MOTA_NRF52_APP_END - RESIDENT_APP_END == RESIDENT_S140_SIZE - 12 * 4096u,
              "Invalid S140 recovery reserve");
// In the S140 direction the last 24 pages go straight to their final
// addresses. Keep header, first 13 pages and trailer together above the
// application. The loader can verify the entire stream after a cold reset.
constexpr uint32_t RESIDENT_STAGE = 0xDF000u;
constexpr uint32_t RESIDENT_S140_OFFSET = 8 + MOTA_MFL + 4 * (RESIDENT_S140_SIZE / 1024);
constexpr uint32_t RESIDENT_TAIL = RESIDENT_S140_OFFSET + RESIDENT_ZEPHYR_SIZE;
static_assert(RESIDENT_TAIL == (MOTA_PREAPP_PAGES == 38 ? 54061 : 54045) && RESIDENT_STAGE + RESIDENT_TAIL + 5 <= MOTA_NRF52_APP_END,
              "Resident ABI must match the loader");
static_assert(MOTA_TARGET_ID == RESIDENT_BOARD, "Resident app needs a distinct target");
constexpr uint8_t RESIDENT_APPLY = 0x69;
constexpr uint8_t RESIDENT_PROBE = 0x68;
extern "C" bool mesh_nrf52_has_s140();

#if MOTA_PREAPP_PAGES >= 37
#if MOTA_PREAPP_PAGES == 38
constexpr uint8_t S140_SHA256[32] = {
  0x52,0x10,0x2c,0x1f,0x53,0x00,0x69,0x39,0x54,0x31,0xda,0xb6,0x26,0xcf,0x61,0x83,
  0x10,0xdd,0x54,0xce,0x57,0x9b,0x8b,0xf2,0x5a,0xba,0x19,0x08,0x52,0x6a,0xfd,0x0b
};
constexpr uint8_t S140_MID[4] = {0x99,0x13,0xD4,0x10};
#else
// Exact Nordic 6.1.1 image after the MBR, including erased padding.
constexpr uint8_t S140_SHA256[32] = {
  0x2e,0x31,0xca,0x4b,0xcb,0x7d,0x24,0x36,0x8e,0x9c,0xcc,0x1c,0x26,0xb6,0xd0,0xf4,
  0x0b,0x7a,0xea,0x26,0x89,0x61,0xfe,0x88,0x36,0xf9,0x3a,0x70,0xbe,0x57,0x66,0x95
};
constexpr uint8_t S140_MID[4] = {0x0A,0x05,0x83,0x57};
#endif
#if defined(MESH_GP37_STANDARD_PACK)
extern bool ota_full_loan;
#elif defined(MESH_GP37_BLE_RECOVERY)
#include "OtaGp37Recovery.h"
#else
// Packed GP24 probe binaries, padded to 13 pages. SD03 authorizes a new
// signed file for this board's GP37 target, never a GP24 container.
#if defined(RAK_3401)
constexpr uint8_t ZEPHYR_SHA256[32] = {
  0x59,0x18,0xcf,0x06,0x08,0x02,0xbf,0x97,0x9a,0xbd,0x21,0x59,0xa0,0x2f,0x72,0xf1,
  0x34,0xca,0x4b,0xab,0x01,0xbb,0x79,0x3c,0xfa,0xe0,0x08,0x1d,0xa0,0xc0,0x67,0xb4
};
constexpr uint8_t ZEPHYR_MID[4] = {0x21,0x0F,0x7D,0x49};
#elif defined(HELTEC_T096)
constexpr uint8_t ZEPHYR_SHA256[32] = {
  0xee,0xe0,0x8c,0x32,0x3e,0x08,0xf7,0xaf,0x38,0x87,0xef,0xc6,0x57,0xa9,0x50,0x3b,
  0x51,0x31,0xca,0x07,0xcc,0x3c,0x11,0xb0,0x56,0xf7,0xa7,0x33,0x7b,0xde,0x04,0xcd
};
constexpr uint8_t ZEPHYR_MID[4] = {0x36,0x0D,0x99,0x7C};
#elif defined(GAT562_30S_MESH_KIT)
constexpr uint8_t ZEPHYR_SHA256[32] = {
  0xF6,0xF8,0x18,0x94,0x47,0x56,0xB5,0xF5,0xE5,0x32,0xDD,0x95,0x4D,0xF2,0xBE,0x35,
  0x3E,0x65,0x4D,0x2E,0xCB,0xE8,0x52,0xF4,0x7F,0xCF,0x44,0x18,0xC7,0x86,0x19,0x7F
};
constexpr uint8_t ZEPHYR_MID[4] = {0xC6,0x90,0x87,0x27};
#elif defined(HELTEC_TOWER_V2)
constexpr uint8_t ZEPHYR_SHA256[32] = {
  0x29,0x1A,0x82,0x62,0x35,0x1E,0x10,0xEC,0xD2,0xAB,0xDB,0xB5,0xC1,0x60,0x6F,0x6F,
  0x00,0x06,0x9A,0x8D,0x5F,0x1F,0x15,0x94,0x8E,0x71,0x55,0xE3,0x77,0xE9,0xC0,0x53
};
constexpr uint8_t ZEPHYR_MID[4] = {0x76,0xE7,0x50,0x24};
#else
#error "Missing board-specific Zephyr pin"
#endif
#endif
bool ota_s140_intact();
bool ota_zephyr_intact();
const uint8_t* ota_resident_pins();
extern bool ota_s140_loan;
struct OtaContext;
void ota_s140_recovery_tick(OtaContext& c);
#if !defined(MESH_GP37_STANDARD_PACK)
inline bool resident_app_pinned(const uint8_t* image_hash) {
  const auto* pins = ota_resident_pins();
  if (!pins) return mota_preapp_loader_present();  // SD02 verifies its own pins on reboot.
  static constexpr uint8_t zero[32] = {};
  return !memcmp(image_hash, pins + 64, 32) ||
         (memcmp(pins + 96, zero, 32) && !memcmp(image_hash, pins + 96, 32));
}
#endif
inline bool resident_restore_needed(uint8_t last_rc) {
#if defined(MESH_GP37_LOCAL_PACK)
  (void)last_rc;
  return false; // The loader owns local restore, including with an invalid app.
#endif
  // SD03 reports 0xA9 for the initial swap. Leave Zephyr in place until
  // the delta succeeds or the recovery session returns to a valid app.
  return !ota_s140_loan && !ota_s140_intact() && (!ota_zephyr_intact() || last_rc == 0xB8
#if defined(MESH_GP37_BLE_RECOVERY)
      || last_rc == 0xA7 // A valid app returned from the Zephyr recovery window.
#endif
  );
}
#endif

// Ordinary roles retain their native application and archive policy while
// S140 is present. Dedicated recovery images always use the stricter policy.
inline bool resident_update_required() {
#ifdef MOTA_SD06_BOARD
  return ota_s140_loan;
#else
  return true;
#endif
}

// The loader authenticates the complete current stack before booting.
// The application independently rules out a torn or wrong-size S140 header.
inline uint32_t resident_destination() {
#if defined(MESH_GP37_STANDARD_PACK)
  return mota_full_loan() && !ota_s140_intact() ? RESIDENT_S140 : 0;
#elif defined(MESH_GP37_LOCAL_PACK)
  return 0; // SD04 has no stack transfers.
#elif MOTA_PREAPP_PAGES >= 37
  if (!ota_s140_intact()) return RESIDENT_S140;
  return ota_resident_pins() && !ota_s140_loan ? RESIDENT_ZEPHYR : 0;
#else
  if (mesh_nrf52_has_s140()) return RESIDENT_ZEPHYR;
  return mota_preapp_no_softdevice() ? RESIDENT_S140 : 0;
#endif
}

inline bool resident_geometry(uint32_t target, uint32_t size, uint32_t offset) {
#if MOTA_PREAPP_PAGES >= 37
#if defined(MESH_GP37_STANDARD_PACK)
  if (target != RESIDENT_S140 || !ota_resident_pins()) return false;
#else
  if (target == RESIDENT_ZEPHYR && !ota_resident_pins()) return false;
#endif
#endif
  return ((target == RESIDENT_ZEPHYR && size == RESIDENT_ZEPHYR_SIZE) ||
          (target == RESIDENT_S140 && size == RESIDENT_S140_SIZE)) &&
         offset == 8 + MOTA_MFL + 4 * (size / 1024);
}

inline bool resident_manifest(const MotaManifest& m, uint32_t target) {
  static const uint8_t zero[8] = {};
  return m.format_ver == MOTA_APP_FORMAT_VER && (m.flags & ~MFLAG_SIGNED) == MFLAG_FULL &&
#if defined(MESH_GP37_STANDARD_PACK)
      target == RESIDENT_S140 &&
      !memcmp(m.image_hash, S140_SHA256, 32) && !memcmp(m.merkle_root, S140_MID, 4) &&
#elif MOTA_PREAPP_PAGES >= 37
      !memcmp(m.image_hash, target == RESIDENT_S140 ? S140_SHA256 : ZEPHYR_SHA256, 32) &&
      !memcmp(m.merkle_root, target == RESIDENT_S140 ? S140_MID : ZEPHYR_MID, 4) &&
#endif
      m.hash_algo == HASH_ALGO_SHA256 && m.codec_id == CODEC_FULL &&
      m.target_id == target && m.fw_version == 1 && m.block_size_log2 == 10 &&
      m.image_size == m.payload_size &&
      resident_geometry(target, m.payload_size, 8 + MOTA_MFL + 4 * m.block_count) &&
      !memcmp(m.hw_id, RESIDENT_HW, sizeof(RESIDENT_HW)) && !memcmp(m.base_hash, zero, 8);
}

#if defined(MESH_GP37_STANDARD_PACK)
// Called only after authenticating the whole signed container.
inline bool commit_s140_prefix() {
  if (!mota_full_loan() || resident_destination() != RESIDENT_S140) return false;
  // The verified tail is already at its final address. Commit the prefix
  // high to low, vectors last. On a torn copy the loader will dispatch
  // the same receiver without S140 so the signed return can be retried.
  for (uint32_t off = RESIDENT_ZEPHYR_SIZE; off; ) {
    off -= 4096;
    const void* page = (const void*)(uintptr_t)(RESIDENT_STAGE + RESIDENT_S140_OFFSET + off);
#ifdef MOTA_SD06_BOARD
    // Stack restores are exclusively flash-backed, never hybrid. Borrow
    // the inactive retained arena for this verified, full-page copy.
    auto* scratch = reinterpret_cast<uint32_t*>(MOTA_NRF52_HYBRID_RAM_START);
    if (mesh_flash_nrf5x_write_preapp(RESIDENT_START + off, page, 4096, scratch) != 4096) return false;
#else
    if (mesh_flash_nrf5x_write_preapp(RESIDENT_START + off, page, 4096) != 4096) return false;
#endif
  }
  return true;
}
#endif

void ota_arm_resident_reboot(uint8_t request);

} // namespace ota
} // namespace mesh
#endif
