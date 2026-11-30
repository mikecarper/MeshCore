#pragma once

#define RADIOLIB_STATIC_ONLY 1
#include <RadioLib.h>
#include <helpers/radiolib/RadioLibWrappers.h>
#include <XiaoNrf52Board.h>
#if defined(USE_SX1268)
#include <helpers/radiolib/CustomSX1268Wrapper.h>
#else
#include <helpers/radiolib/CustomSX1262Wrapper.h>
#endif
#include <helpers/ArduinoHelpers.h>
#include <helpers/sensors/EnvironmentSensorManager.h>

#ifndef DISABLE_I2C_RTC_SCAN
  #include <helpers/AutoDiscoverRTCClock.h>
#endif

#ifdef DISPLAY_CLASS
  #include <helpers/ui/NullDisplayDriver.h>
  #include <helpers/ui/MomentaryButton.h>

  extern DISPLAY_CLASS display;
  extern MomentaryButton user_btn;

#endif

extern XiaoNrf52Board board;
extern WRAPPER_CLASS radio_driver;
#ifdef DISABLE_I2C_RTC_SCAN
extern VolatileRTCClock rtc_clock;
#else
extern AutoDiscoverRTCClock rtc_clock;
#endif
extern EnvironmentSensorManager sensors;

bool radio_init();
mesh::LocalIdentity radio_new_identity();
