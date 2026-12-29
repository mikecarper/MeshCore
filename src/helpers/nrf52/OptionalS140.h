#pragma once

// Included once by NRF52Board.cpp. The entry points are called from the
// SDK's naked SVC stubs, including C translation units in the framework.
#if MESH_NRF52_OPTIONAL_S140
#if !defined(NRF52840_XXAA)
#error "Optional S140 requires the nRF52840 split layout"
#endif
#include "OptionalNvmc.h"
#include <nrf_sdm.h>

extern "C" uint32_t __flash_arduino_start[];

#if defined(MESH_GP37_BLE_RECOVERY)
// The loader verifies the entire S140 and selects IRQ routing. Latch this
// once before core startup. Never infer a live SD from bytes in a delta.
static bool gp37_sd_active;
static bool gp37_capture_route(uint32_t entry) {
  gp37_sd_active = entry == GP37_SD_ACTIVE;
#if defined(MESH_GP37_STANDARD_PACK)
  if (entry == GP37_FULL_ACTIVE) return true;
#endif
  return entry == GP37_LOAN_ACTIVE;
}
#endif

extern "C" __attribute__((used, externally_visible, noipa))
bool mesh_nrf52_has_s140() {
#if defined(MESH_GP37_BLE_RECOVERY)
  return gp37_sd_active;
#elif MOTA_PREAPP_PAGES >= 37
  // GP37 dispatches directly through the MBR. S140, even if intact, is
  // reserved for bootloader BLE recovery and owns no app services.
  return false;
#else
  // Use the v6.1.1 identity, not whether Bluetooth was enabled this boot.
  // The dormant SoftDevice still owns flash SVCs on a normal repeater.
  const auto *info = reinterpret_cast<const volatile uint32_t *>(0x3004u);
  return info[0] == 0x51B1E5DBu && info[1] == 0x26000u &&
         uint16_t(info[2]) == 0xB6u && info[3] == 140 && info[4] == 6001001u;
#endif
}

extern "C" __attribute__((used, externally_visible, noipa))
uint32_t mesh_nrf52_no_s140(uint32_t arg, uint32_t source, uint32_t count, uint32_t call) {
  if (call == SD_SOFTDEVICE_IS_ENABLED) {
    if (!arg) return NRF_ERROR_INVALID_ADDR;
    *reinterpret_cast<uint8_t *>(arg) = 0;
    return NRF_SUCCESS;
  }
  if (call != SD_FLASH_PAGE_ERASE && call != SD_FLASH_WRITE)
    return NRF_ERROR_SOFTDEVICE_NOT_ENABLED;

  // Never substitute raw writes on a wrong or partially erased S140.
  if (SCB->VTOR != MOTA_PREAPP_END) return NRF_ERROR_FORBIDDEN;
#if MOTA_PREAPP_PAGES < 37
  const auto *info = reinterpret_cast<const volatile uint32_t *>(0x3004u);
  if (info[0] == 0x51B1E5DBu || info[1] == 0x26000u || info[1] == 0x27000u)
    return NRF_ERROR_FORBIDDEN;
#endif
  if (call == SD_FLASH_PAGE_ERASE) {
    if (arg < MOTA_PREAPP_END / 4096u || arg >= 0xF4u) return NRF_ERROR_INVALID_ADDR;
    return mesh_nvmc_erase(arg * 4096u) ? NRF_SUCCESS : NRF_ERROR_INTERNAL;
  }
  if (arg < MOTA_PREAPP_END || source < 0x20000000u || source >= 0x20040000u ||
      count > (0x20040000u - source) / 4u) return NRF_ERROR_INVALID_ADDR;
  return mesh_nvmc_write(arg, reinterpret_cast<const uint32_t *>(source), count)
             ? NRF_SUCCESS : NRF_ERROR_INTERNAL;
}
#endif
