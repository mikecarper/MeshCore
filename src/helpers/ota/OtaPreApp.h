#pragma once

#include <stdint.h>
#include <stdbool.h>

#if defined(MESH_GP37_STANDARD_PACK) && (!defined(MESH_GP37_LOCAL_PACK) || MOTA_PREAPP_PAGES < 37 || \
    !defined(MESH_GP37_BLE_RECOVERY) || (defined(MESH_GP37_RETAIN_LOW_RAM) && !MESH_GP37_RETAIN_LOW_RAM))
#error "SD06 needs the internal GP37 recovery layout with low RAM"
#endif

#if MOTA_PREAPP_PAGES == 38 && defined(MESH_GP37_STANDARD_PACK)
#define MOTA_PREAPP_END 0x27000u
#define MOTA_PREAPP_MARKER "MOTAGP38"
#elif MOTA_PREAPP_PAGES > 37
#error "Only SD06 supports S140 7.3.0"
#else
#define MOTA_PREAPP_END 0x26000u
#define MOTA_PREAPP_MARKER_V6 "MOTAGP37"
#endif

// Default only paired GP37 recovery apps to the extended layout. Normalize
// the legacy opt-out for presence checks in both C and C++ staging code.
#if !defined(MESH_GP37_RETAIN_LOW_RAM)
#if defined(MOTA_PREAPP_PAGES) && MOTA_PREAPP_PAGES >= 37 && defined(MESH_GP37_BLE_RECOVERY)
#define MESH_GP37_RETAIN_LOW_RAM 1
#endif
#elif MESH_GP37_RETAIN_LOW_RAM == 0
#undef MESH_GP37_RETAIN_LOW_RAM
#elif MESH_GP37_RETAIN_LOW_RAM != 1
#error "MESH_GP37_RETAIN_LOW_RAM must be 0 or 1"
#endif

#if defined(MESH_GP37_RETAIN_LOW_RAM)
#if !defined(MESH_GP37_BLE_RECOVERY) || MOTA_PREAPP_PAGES < 37
#error "Low RAM staging requires the paired GP37 recovery profile"
#endif
// Only while the loader has dispatched the app without S140.
#define MOTA_LOW_RAM_START 0x20001000u
#define MOTA_LOW_RAM_BYTES (0x20006000u - MOTA_LOW_RAM_START)
#else
#define MOTA_LOW_RAM_BYTES 0u
#endif

// Only the dedicated split layout reserves these pages. The MBR and
// resident image (including any erased padding) always stay below them.
// Never search firmware for 0xff or infer ownership from a missing SD.
#if defined(MOTA_PREAPP_PAGES) && MOTA_PREAPP_PAGES >= 37
#if !defined(MESH_NRF52_RESIDENT_UPDATE) || !MESH_NRF52_OPTIONAL_S140
#error "GP37 requires the dedicated direct-MBR app and paired loader"
#endif
#define MOTA_PREAPP_BEGIN 0x01000u
#ifndef MOTA_PREAPP_MARKER
#define MOTA_PREAPP_MARKER MOTA_PREAPP_MARKER_V6
#endif
#define MOTA_RESIDENT_MARKER "MOTASD02"
#define MOTA_GP37_ZEPHYR_BEGIN 0x0E000u
#if defined(MESH_GP37_LOCAL_PACK)
#if !defined(MESH_GP37_BLE_RECOVERY) || (!defined(MESH_GP37_STANDARD_PACK) && !defined(RAK_3401) && !defined(HELTEC_T096))
#error "Local compression requires the optional S140 BLE repeater on RAK3401 or T096"
#endif
#define MOTA_PACKED_BEGIN 0x0D000u
#define MOTA_PACKED_FLASH (MOTA_PACKED_BEGIN - MOTA_PREAPP_BEGIN)
#if defined(MESH_GP37_STANDARD_PACK)
#define MOTA_PACKED_MARKER "MOTASD06"
#define MOTA_PACKED_STATUS "MCRFPK06"
#define GP37_FULL_ACTIVE  0x62u
#define GP37_FULL_REQUEST 0x63u
#if !defined(MOTA_SD06_BOARD)
#define MOTA_SD06_RECOVERY_ID MOTA_TARGET_ID
#else
#define MOTA_SD06_RECOVERY_ID MOTA_SD06_BOARD
#endif
#if MOTA_SD06_RECOVERY_ID == 0x5A463120 || MOTA_SD06_RECOVERY_ID == 0x5A100420
#define GP37_ENCODE_ACTIVE 0x61u
#endif
#ifdef __cplusplus
extern "C"
#endif
bool mota_full_loan(void);
#define MOTA_FULL_SPILL (MOTA_PREAPP_BYTES + MOTA_LOW_RAM_BYTES)
static inline uint32_t mota_local_spill(void) {
  return mota_full_loan() ? MOTA_PREAPP_END - MOTA_PREAPP_BEGIN + MOTA_LOW_RAM_BYTES : MOTA_PACKED_FLASH + MOTA_LOW_RAM_BYTES;
}
#elif defined(MESH_GP37_RETAIN_LOW_RAM)
#define MOTA_PACKED_STATUS "MCRFPK05"
#define MOTA_PACKED_MARKER "MOTASD05"
#else
#define MOTA_PACKED_MARKER "MOTASD04"
#endif
#define MOTA_PACKED_SPILL (MOTA_PACKED_FLASH + MOTA_LOW_RAM_BYTES)
#endif
#if defined(MESH_GP37_BLE_RECOVERY)
// GPREGRET. Requests and loader-confirmed dispatch modes are distinct.
#define GP37_RELEASE_REQUEST 0x64u
#define GP37_LOAN_ACTIVE     0x65u
#define GP37_SD_ACTIVE       0x66u
#define GP37_LOAN_REQUEST    0x67u
#endif
#include <string.h>

// SD03 keeps normalized S140 and Zephyr package digests followed by
// two application digests (including EndF). Only app2 can be absent.
static inline const uint8_t* mota_gp37_pins(const uint8_t* marker, size_t length) {
#if defined(MESH_GP37_STANDARD_PACK)
  // SD06 identifies the exact S140 and packed images followed by the
  // board's signed-delta target. No app hash array follows this record.
  uint32_t target;
  if (length < 76 || memcmp(marker, MOTA_PACKED_MARKER, 8)) return NULL;
  memcpy(&target, marker + 72, sizeof(target));
  if (target != MOTA_SD06_RECOVERY_ID) return NULL;
#if defined(MOTA_SD06_BOARD)
  // A 2.4.25 loader can run the ordinary role but cannot recover it
  // without S140. Require the role-aware extension before any loan.
  if (length < 92 || memcmp(marker + 76, "MOTARM01MOTARL01", 16)) return NULL;
#endif
#elif defined(MESH_GP37_LOCAL_PACK)
  if (length < 136 || memcmp(marker, MOTA_PACKED_MARKER, 8)) return NULL;
#else
  if (length < 136 || memcmp(marker, "MOTASD03", 8)) return NULL;
#endif
  const uint8_t* pins = marker + 8;
  if (!memcmp(pins, pins + 32, 32)) return NULL;
#if defined(MESH_GP37_STANDARD_PACK)
  const unsigned bytes = 64;
#else
  const unsigned bytes = 128;
  if (!memcmp(pins + 64, pins + 96, 32)) return NULL;
#endif
  for (unsigned i = 0; i < bytes; i += 32) {
    uint8_t any = 0, all = 0xff;
    for (unsigned j = i; j < i + 32; ++j) {
      any |= pins[j];
      all &= pins[j];
    }
    if ((!any && i != 96) || all == 0xff) return NULL;
  }
  return pins;
}
#ifdef __cplusplus
extern "C"
#endif
uint32_t mota_gp37_storage_begin(void);
static inline bool mota_s140_storage_available(void) {
  return mota_gp37_storage_begin() < MOTA_PREAPP_END;
}
#elif defined(MOTA_PREAPP_PAGES) && MOTA_PREAPP_PAGES == 24
#define MOTA_PREAPP_BEGIN 0x0E000u
#define MOTA_PREAPP_MARKER "MOTAGP24"
#define MOTA_RESIDENT_MARKER "MOTASD01"
#elif !defined(MOTA_PREAPP_PAGES) || MOTA_PREAPP_PAGES == 16
// Standalone, uncompressed Zephyr storage probe.
#define MOTA_PREAPP_BEGIN 0x16000u
#define MOTA_PREAPP_MARKER "MOTAGP16"
#else
#error "Unknown pre-application staging layout"
#endif
#define MOTA_PREAPP_BYTES (MOTA_PREAPP_END - MOTA_PREAPP_BEGIN)

#if defined(MOTA_PREAPP_PAGES)
static inline bool mota_preapp_no_softdevice(void) {
#if MOTA_PREAPP_PAGES >= 37
  // Storage admission includes the current dispatch mode and verified stack.
  return mota_s140_storage_available();
#else
#ifdef MOTA_TEST_SD_INFO
  const uintptr_t info = MOTA_TEST_SD_INFO;
#else
  const uintptr_t info = 0x3004u;
#endif
  const volatile uint32_t* sd = (const volatile uint32_t*)info;
  // Reject either intact field even if the other is corrupt.
  return sd[0] != 0x51B1E5DBu && sd[1] != 0x26000u && sd[1] != 0x27000u;
#endif
}

static inline bool mota_preapp_span(uint32_t address, uint32_t size) {
#if defined(MESH_GP37_LOCAL_PACK)
#if defined(MESH_GP37_STANDARD_PACK)
  if (!mota_full_loan())
#endif
  {
    if (address >= MOTA_PACKED_BEGIN || size > MOTA_PACKED_BEGIN - address) return false;
  }
#endif
  return address >= MOTA_PREAPP_BEGIN && address < MOTA_PREAPP_END &&
         size && size <= MOTA_PREAPP_END - address &&
         size <= 4096u - (address & 4095u);
}

#ifdef __cplusplus
extern "C" {
#endif
bool mota_preapp_loader_present(void);
#ifdef MOTA_SD06_BOARD
int mesh_flash_nrf5x_write_preapp(uint32_t address, const void* data, uint32_t len, uint32_t* page);
#else
int mesh_flash_nrf5x_write_preapp(uint32_t address, const void* data, uint32_t len);
#endif
#ifdef __cplusplus
}
#endif
#endif
