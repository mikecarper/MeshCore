#pragma once

#include <Arduino.h>
#include <soc/soc.h>
#include <soc/spi_mem_reg.h>
#include <soc/extmem_reg.h>
#include <cstring>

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
