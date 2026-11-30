#pragma once

// GPIO40 and GPIO41 are hard-wired to GNSS WAKE and PPS respectively.
// Keep them unavailable even when no GNSS data is detected at startup.
#define USER_GPIO_RESERVED_PINS 40, 41
// The unified image additionally reserves TFT touch pins 44/47/48 through
// UserGpioPinPolicy unless an explicit OLED-only expansion mode was latched
// at boot. Merely detecting OLED, Off, or no display never releases them.

#define RADIOLIB_STATIC_ONLY 1
#include <RadioLib.h>
#include <helpers/radiolib/RadioLibWrappers.h>
#include <HeltecV4Board.h>
#include <helpers/radiolib/CustomSX1262Wrapper.h>
#include <helpers/AutoDiscoverRTCClock.h>
#include <helpers/SensorManager.h>
#include <helpers/sensors/EnvironmentSensorManager.h>
#ifdef DISPLAY_CLASS
#if defined(HELTEC_V4_DISPLAY_UNIFIED) && HELTEC_V4_DISPLAY_UNIFIED
    #include <helpers/ui/HeltecV4Display.h>
#elif defined(HELTEC_LORA_V4_OLED)
    #include <helpers/ui/SSD1306Display.h>
#elif defined(HELTEC_LORA_V4_TFT)
    #include <helpers/ui/ST7789LCDDisplay.h>
#else
    // If DISPLAY_CLASS is defined but OLED/TFT flags aren't set,
    // assume SSD1306Display (most common case)
    // This handles cases where DISPLAY_CLASS is set directly in build flags
    #include <helpers/ui/SSD1306Display.h>
#endif
  #include <helpers/ui/MomentaryButton.h>

#endif

extern HeltecV4Board board;
extern WRAPPER_CLASS radio_driver;
extern AutoDiscoverRTCClock rtc_clock;
extern EnvironmentSensorManager sensors;

#ifdef DISPLAY_CLASS
  extern DISPLAY_CLASS display;
  extern MomentaryButton user_btn;

#endif

bool radio_init();
mesh::LocalIdentity radio_new_identity();
