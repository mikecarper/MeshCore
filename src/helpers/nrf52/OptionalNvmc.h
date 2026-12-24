#pragma once

// Synchronous internal flash access for the nRF52840 lab layout. The caller
// checks ownership of the destination (ordinary flash or reserved staging).
// Never invoke these functions while a SoftDevice is in control.
#include <stdbool.h>
#include <stdint.h>
#include <nrf.h>
#include "../ota/OtaPreApp.h"

// Ordinary flash requests have their own 0x26000 lower bound in
// OptionalS140.h. Only the dedicated, layout-checked pre-app writer can
// request a page below that boundary.
static inline bool mesh_nvmc_address_allowed(uint32_t address) {
  if (address >= MOTA_PREAPP_END) return address < 0xF4000u;
#if MOTA_PREAPP_PAGES == 37
  return address >= mota_gp37_storage_begin();
#elif defined(MOTA_PREAPP_PAGES)
  return address >= MOTA_PREAPP_BEGIN && mota_preapp_no_softdevice();
#else
  return false;
#endif
}

static inline void mesh_nvmc_wait(void) {
  while (!NRF_NVMC->READY) {}
}

static inline bool mesh_nvmc_erase(uint32_t address) {
  if (!mesh_nvmc_address_allowed(address) || (address & 4095u)) return false;
  const uint32_t mask = __get_PRIMASK();
  __disable_irq();
  mesh_nvmc_wait();
  NRF_NVMC->CONFIG = NVMC_CONFIG_WEN_Een;
  mesh_nvmc_wait();
  NRF_NVMC->ERASEPAGE = address;
  mesh_nvmc_wait();
  NRF_NVMC->CONFIG = NVMC_CONFIG_WEN_Ren;
  mesh_nvmc_wait();
  __set_PRIMASK(mask);
  const volatile uint32_t *page = (const volatile uint32_t *)(uintptr_t)address;
  for (unsigned i = 0; i < 1024; ++i) {
    if (page[i] != UINT32_MAX) return false;
  }
  return true;
}

static inline bool mesh_nvmc_write(uint32_t address, const uint32_t *words, uint32_t count) {
  if (!words || !count || ((address | (uintptr_t)words) & 3u) ||
      !mesh_nvmc_address_allowed(address) ||
      count > (4096u - (address & 4095u)) / 4u) return false;
  volatile uint32_t *dst = (volatile uint32_t *)(uintptr_t)address;
  const uint32_t mask = __get_PRIMASK();
  __disable_irq();
  mesh_nvmc_wait();
  NRF_NVMC->CONFIG = NVMC_CONFIG_WEN_Wen;
  mesh_nvmc_wait();
  for (uint32_t i = 0; i < count; ++i) {
    if (dst[i] == words[i]) continue;
    dst[i] = words[i];
    mesh_nvmc_wait();
  }
  NRF_NVMC->CONFIG = NVMC_CONFIG_WEN_Ren;
  mesh_nvmc_wait();
  __set_PRIMASK(mask);
  for (uint32_t i = 0; i < count; ++i) {
    if (dst[i] != words[i]) return false;
  }
  return true;
}
