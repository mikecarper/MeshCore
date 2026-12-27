#pragma once

// Forced include for the two universal T-Beam Full Observer images only.
// Keep Arduino's log levels, colors, timestamps and message arguments.
// Share the core millis() implementation instead of emitting a timer read
// and 64-bit division at every call site. C HAL and IDF logs stay unchanged.
#if defined(__cplusplus) && !defined(__ASSEMBLER__) && !defined(USE_ESP_IDF_LOG)
#include <esp32-hal-log.h>
extern "C" unsigned long millis();
#undef ARDUHAL_LOG_FORMAT
#define ARDUHAL_LOG_FORMAT(letter, format) \
  ARDUHAL_LOG_COLOR_ ## letter "[%6u][" #letter "] " format ARDUHAL_LOG_RESET_COLOR "\r\n", \
  static_cast<unsigned>(::millis())
#endif
