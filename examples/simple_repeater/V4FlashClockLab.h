#pragma once

#include <Arduino.h>
#include <esp_rom_efuse.h>
#include <soc/io_mux_reg.h>
#include <soc/soc.h>
#include <soc/spi_mem_reg.h>
#include <soc/extmem_reg.h>
#include <cstring>

extern "C" void spi_timing_change_speed_mode_cache_safe(bool switch_down);

inline bool handleV4FlashDrive(const char* command, char* reply, size_t size) {
  const bool query = strcmp(command, "get rxlab.flash-drive") == 0;
  const bool normal = strcmp(command, "set rxlab.flash-drive normal") == 0;
  const bool slow = strcmp(command, "set rxlab.flash-drive slow") == 0;
  const bool weak = strcmp(command, "set rxlab.flash-drive weak") == 0;
  const bool weakest = strcmp(command, "set rxlab.flash-drive weakest") == 0;
  if (!query && !normal && !slow && !weak && !weakest) return false;

  constexpr uint32_t pad = PERIPHS_IO_MUX_SPICLK_U;
  constexpr uint32_t spi0Div4 = 0x00030103;
  const uint32_t map = esp_rom_efuse_get_flash_gpio_info();
  const uint32_t function = REG_GET_FIELD(pad, MCU_SEL);
  static const uint32_t bootDrive = REG_GET_FIELD(pad, FUN_DRV);
  static bool reducedClock;
  if (!query) {
    // Only the default MSPI clock pad takes part. Do not remap the pin or
    // touch CS or the data lines. The settings last until reboot.
    if (map != 0 || function != FUNC_SPICLK_SPICLK || ESP.getFlashChipSpeed() != 80000000UL) {
      snprintf(reply, size, "Error: unsupported external flash clock mapping");
      return true;
    }
    if (normal) {
      REG_SET_FIELD(pad, FUN_DRV, bootDrive);
      if (reducedClock) spi_timing_change_speed_mode_cache_safe(false);
      reducedClock = false;
    } else {
      if (!reducedClock) spi_timing_change_speed_mode_cache_safe(true);
      if (REG_READ(SPI_MEM_CLOCK_REG(0)) != spi0Div4) {
        REG_SET_FIELD(pad, FUN_DRV, bootDrive);
        spi_timing_change_speed_mode_cache_safe(false);
        reducedClock = false;
        snprintf(reply, size, "Error: MSPI did not enter the verified 20 MHz mode");
        return true;
      }
      reducedClock = true;
      uint32_t drive = bootDrive;
      if (weakest) drive = 0;
      else if (weak && drive > 0) --drive;
      REG_SET_FIELD(pad, FUN_DRV, drive);
    }
  }
  snprintf(reply, size, "> drive=%u boot=%u mux=%u map=%08x spi0=%08x",
           static_cast<unsigned>(REG_GET_FIELD(pad, FUN_DRV)), static_cast<unsigned>(bootDrive),
           static_cast<unsigned>(function), static_cast<unsigned>(map),
           static_cast<unsigned>(REG_READ(SPI_MEM_CLOCK_REG(0))));
  return true;
}

inline void printV4FlashClock(char* reply, size_t size) {
  snprintf(reply, size,
           "> header=%lu core=%08lx spi0=%08lx spi1=%08lx psram=%08lx",
           static_cast<unsigned long>(ESP.getFlashChipSpeed()),
           static_cast<unsigned long>(REG_READ(SPI_MEM_CORE_CLK_SEL_REG(0))),
           static_cast<unsigned long>(REG_READ(SPI_MEM_CLOCK_REG(0))),
           static_cast<unsigned long>(REG_READ(SPI_MEM_CLOCK_REG(1))),
           static_cast<unsigned long>(REG_READ(SPI_MEM_SRAM_CLK_REG(0))));
}

inline bool handleV4MemoryDiagnostics(const char* command, char* reply, size_t size) {
  if (handleV4FlashDrive(command, reply, size)) return true;
  if (strcmp(command, "get rxlab.flashclk") == 0) {
    printV4FlashClock(reply, size);
    return true;
  }
  if (strcmp(command, "get rxlab.cache") == 0) {
    snprintf(reply, size, "> imiss=%lu flashmiss=%lu psrammiss=%lu",
             static_cast<unsigned long>(REG_READ(EXTMEM_IBUS_ACS_MISS_CNT_REG)),
             static_cast<unsigned long>(REG_READ(EXTMEM_DBUS_ACS_FLASH_MISS_CNT_REG)),
             static_cast<unsigned long>(REG_READ(EXTMEM_DBUS_ACS_SPIRAM_MISS_CNT_REG)));
    return true;
  }
  return false;
}
