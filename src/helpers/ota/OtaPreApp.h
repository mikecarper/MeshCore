#pragma once

#include <stdint.h>
#include <stdbool.h>

#define MOTA_PREAPP_END   0x26000u

// Only the dedicated split layout reserves these pages. The MBR and
// resident image (including any erased padding) always stay below them.
// Never search firmware for 0xff or infer ownership from a missing SD.
#if defined(MOTA_PREAPP_PAGES) && MOTA_PREAPP_PAGES == 37
#if !defined(MESH_NRF52_RESIDENT_UPDATE) || !MESH_NRF52_OPTIONAL_S140
#error "GP37 requires the dedicated direct-MBR app and paired loader"
#endif
#define MOTA_PREAPP_BEGIN 0x01000u
#define MOTA_PREAPP_MARKER "MOTAGP37"
#define MOTA_RESIDENT_MARKER "MOTASD02"
#define MOTA_GP37_ZEPHYR_BEGIN 0x0E000u
#include <string.h>

// SD03 keeps normalized S140 and Zephyr package digests followed by
// two application digests (including EndF). Only app2 can be absent.
static inline const uint8_t* mota_gp37_pins(const uint8_t* marker, size_t length) {
  if (length < 136 || memcmp(marker, "MOTASD03", 8)) return NULL;
  const uint8_t* pins = marker + 8;
  if (!memcmp(pins, pins + 32, 32) || !memcmp(pins + 64, pins + 96, 32)) return NULL;
  for (unsigned i = 0; i < 128; i += 32) {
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
#if MOTA_PREAPP_PAGES == 37
  // This loader never routes the application through S140. Storage is
  // independent of random words in the middle of a received delta.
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
  return address >= MOTA_PREAPP_BEGIN && address < MOTA_PREAPP_END &&
         size && size <= MOTA_PREAPP_END - address &&
         size <= 4096u - (address & 4095u);
}

#ifdef __cplusplus
extern "C" {
#endif
bool mota_preapp_loader_present(void);
int mesh_flash_nrf5x_write_preapp(uint32_t address, const void* data, uint32_t len);
#ifdef __cplusplus
}
#endif
#endif
