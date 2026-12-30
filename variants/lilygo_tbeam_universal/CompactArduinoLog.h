#pragma once

// Forced include for the two universal T-Beam Full Observer images only.
// Keep Arduino's log levels, colors, timestamps and message arguments.
// Share the core millis() implementation instead of emitting a timer read
// and 64-bit division at each call site. Only the Arduino core's C files
// can safely include esp32-hal-log.h ahead of their own headers.
#if (defined(__cplusplus) || defined(ARDUINO_CORE_BUILD)) && !defined(__ASSEMBLER__) && !defined(USE_ESP_IDF_LOG)
#include <esp32-hal-log.h>
#ifdef __cplusplus
extern "C" unsigned long millis();
#define MESH_ARDUHAL_LOG_MILLIS() static_cast<unsigned>(::millis())
#else
unsigned long millis(void);
#define MESH_ARDUHAL_LOG_MILLIS() ((unsigned)millis())
#endif
#undef ARDUHAL_LOG_FORMAT
#define ARDUHAL_LOG_FORMAT(letter, format) \
  ARDUHAL_LOG_COLOR_ ## letter "[%6u][" #letter "] " format ARDUHAL_LOG_RESET_COLOR "\r\n", \
  MESH_ARDUHAL_LOG_MILLIS()
#endif
