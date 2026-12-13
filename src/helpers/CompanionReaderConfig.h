#pragma once

#ifndef COMPANION_FEATURE_READER
  #define COMPANION_FEATURE_READER 0
#endif

#ifndef COMPANION_READER_COMPACT_STREAM
  #define COMPANION_READER_COMPACT_STREAM 0
#endif

#ifndef COMPANION_FEATURE_BOOKS
  #if !COMPANION_FEATURE_READER && defined(COMPANION_RADIO_FULL) && defined(ENABLE_USB_INTERFACE) \
      && (defined(ESP32_PLATFORM) || defined(NRF52_PLATFORM))
    #define COMPANION_FEATURE_BOOKS 1
  #else
    #define COMPANION_FEATURE_BOOKS 0
  #endif
#endif

#if COMPANION_FEATURE_READER \
    && !(defined(COMPANION_RADIO_FULL) && defined(ENABLE_USB_INTERFACE) \
         && (defined(ESP32_PLATFORM) || defined(NRF52_PLATFORM)))
  #error "Reader lookup requires an ESP32 or nRF52 Full Companion USB terminal"
#endif

// Use only fixed, mapped NOR on Full Companions without a mounted QSPI
// filesystem or an active raw OTA receiver on the same chip.
#if COMPANION_FEATURE_BOOKS && defined(NRF52_PLATFORM) && defined(ENABLE_OTA) && \
    defined(OTA_SEEDER_ONLY) && !defined(OTA_QSPI_STORE) && !defined(QSPIFLASH)
#if defined(MOTA_T1000_MANUAL_SLOTS)
#define MESH_READER_NOR 1
#elif defined(SENSECAP_SOLAR_P1) || defined(THINKNODE_M6)
#define MESH_READER_NOR 1
#define MESH_READER_NOR_2M 1
#endif
#endif
