/* The split-layout nRF52840 has no SoftDevice flash services. Keep this
 * writer separate from the normal app and filesystem flash drivers. The
 * caller owns staging exclusively and serializes flash operations.
 */
#include "OtaPreApp.h"

#if defined(MOTA_PREAPP_PAGES)
#include <string.h>
#include <nrf.h>
#ifdef __ZEPHYR__
#include <zephyr/device.h>
#include <zephyr/drivers/flash.h>
#elif defined(MESH_NRF52_OPTIONAL_S140)
#include "../nrf52/OptionalNvmc.h"
#else
#include <nrfx_nvmc.h>
#endif

#ifndef MOTA_SD06_BOARD
static uint32_t page[4096 / sizeof(uint32_t)];
#endif

bool mota_preapp_loader_present(void) {
  // Fixed, aligned MOTARAMA ABI 1 followed by the matching storage markers.
  const uint8_t* match = NULL;
  const uint8_t* const end = (const uint8_t*)0xfe000u;
  for (const uint8_t* p = (const uint8_t*)0xf4000u; p <= end - 16; p += 4) {
    if (memcmp(p, "MOTARAMA\x01\x00\x48\x00\x00\x00\x01\x00", 16)) continue;
    if (match) return false;
    match = p + 16;
  }
  if (!match || match > end - 16) return false;
#if MOTA_PREAPP_PAGES >= 37 && defined(HELTEC_TOWER_V2)
  if (memcmp(match, "MOTASTOR\x01\x00\x10\x00\x02\x00\x00\x00", 16)) return false;
#endif
  if (!memcmp(match, "MOTASTOR", 8)) match += 16;
#if defined(MESH_GP37_RETAIN_LOW_RAM) && !defined(MESH_GP37_LOCAL_PACK)
  if (match > end - 8 || memcmp(match, "MOTALR20", 8)) return false;
  match += 8;
#endif
#if MOTA_PREAPP_PAGES >= 37
  if (match > end - 24 || memcmp(match, "MOTAFS01" MOTA_PREAPP_MARKER, 16)) return false;
#if defined(MESH_GP37_STANDARD_PACK)
  // The SD06 check below includes the target and rejects all older records.
#elif defined(MESH_GP37_BLE_RECOVERY)
  // The paired profiles bind the board and app lengths in this extension.
  // Never grant a loan to a probe or an older direct-MBR SD02 loader.
  uint32_t extension[3];
  if ((size_t)(end - match) < 152 + sizeof(extension)) return false;
  memcpy(extension, match + 152, sizeof(extension));
  if (extension[0] != MOTA_TARGET_ID || !extension[1] ||
      extension[1] > 696u * 1024u || extension[2] > 696u * 1024u) return false;
#elif !defined(HELTEC_TOWER_V2) && !defined(GAT562_30S_MESH_KIT)
  if (!memcmp(match + 16, MOTA_RESIDENT_MARKER, 8)) return true;
#endif
  return mota_gp37_pins(match + 16, end - (match + 16)) != NULL;
#elif defined(MESH_NRF52_RESIDENT_UPDATE)
  return match <= end - 24 && !memcmp(match, "MOTAFS01" MOTA_PREAPP_MARKER MOTA_RESIDENT_MARKER, 24);
#else
  return match <= end - 16 && !memcmp(match, "MOTAFS01" MOTA_PREAPP_MARKER, 16);
#endif
}

#ifdef MOTA_SD06_BOARD
int mesh_flash_nrf5x_write_preapp(uint32_t address, const void* data, uint32_t len, uint32_t* page) {
  if (!page || ((uintptr_t)page & 3)) return -1;
#else
int mesh_flash_nrf5x_write_preapp(uint32_t address, const void* data, uint32_t len) {
#endif
#if MOTA_PREAPP_PAGES >= 37
  if (address < mota_gp37_storage_begin()) return -1;
#endif
  if (!data || !mota_preapp_span(address, len) || SCB->VTOR != MOTA_PREAPP_END ||
      NRF_FICR->INFO.PART != 0x52840 || NRF_FICR->CODEPAGESIZE != 4096 ||
      NRF_UICR->NRFFW[0] != 0xf4000u ||
      !mota_preapp_no_softdevice() || !mota_preapp_loader_present()) return -1;

  const uint32_t base = address & ~4095u;
  const volatile uint32_t* const flash = (const volatile uint32_t*)base;
  for (unsigned i = 0; i < 1024; ++i) page[i] = flash[i];
  uint8_t* const dst = (uint8_t*)page + (address - base);
  if (!memcmp(dst, data, len)) return (int)len;
  memcpy(dst, data, len);
#ifdef __ZEPHYR__
  const struct device* dev = DEVICE_DT_GET(DT_NODELABEL(flash_controller));
  if (!device_is_ready(dev) || flash_erase(dev, base, sizeof(page)) ||
      flash_write(dev, base, page, sizeof(page))) return -1;
#elif defined(MESH_NRF52_OPTIONAL_S140)
  // A fresh gap is already erased. Program each new word once, even when
  // the radio supplies a page in four blocks. A changed, programmed word
  // still requires erase and restoration of its neighbors. The NVMC
  // writer skips unchanged words and verifies each result.
  for (unsigned i = (address - base) / 4; i < (address - base + len + 3) / 4; ++i) {
    const uint32_t old = flash[i];
    if (old != UINT32_MAX && old != page[i]) {
      if (!mesh_nvmc_erase(base)) return -1;
      break;
    }
  }
  if (!mesh_nvmc_write(base, page, 1024)) return -1;
#else
  if (nrfx_nvmc_page_erase(base) != NRFX_SUCCESS) return -1;
  nrfx_nvmc_words_write(base, page, 1024);
#endif
  for (unsigned i = 0; i < 1024; ++i) {
    if (flash[i] != page[i]) return -1;
  }
  return (int)len;
}
#endif

#if defined(GP37_ENCODE_ACTIVE)
// Keep ota_s140_encoder.h identical to OTAFIX src/ota_s140_encoder.h.
// These two boards run the same encoder before startup or at shutdown.
// Only the upper recovery area is writable. The loader authenticates it
// again before it may overwrite a single byte of S140.
static void feed_inherited_watchdog(void) {
  if (NRF_WDT->RUNSTATUS) {
    for (unsigned mask = NRF_WDT->RREN & 255; mask; mask &= mask - 1)
      NRF_WDT->RR[__builtin_ctz(mask)] = WDT_RR_RR_Reload;
  }
}
#include "OtaS140Encode.inc"

bool mesh_encode_s140(void) {
  if (SCB->VTOR != MOTA_PREAPP_END || NRF_UICR->NRFFW[0] != 0xF4000u ||
      NRF_FICR->CODEPAGESIZE != 4096 || !mota_preapp_loader_present()) return false;
  return encode_s140_upper((const uint8_t*)MOTA_PREAPP_BEGIN, (uint8_t*)0x2003D000u);
}
#endif
