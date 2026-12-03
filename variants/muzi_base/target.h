#pragma once

#define RADIOLIB_STATIC_ONLY 1
#include <RadioLib.h>
#include <helpers/radiolib/RadioLibWrappers.h>
#include "MuziBaseBoard.h"
#if defined(MESH_RADIO_AUTO_FAMILY) && MESH_RADIO_AUTO_FAMILY && MESH_RADIO_AUTO_LR1121
  #include <helpers/radiolib/UniversalLoRaRadio.h>
#elif defined(USE_LR1121)
  #include <helpers/radiolib/CustomLR1121Wrapper.h>
#elif defined(USE_SX1262)
  #include <helpers/radiolib/CustomSX1262Wrapper.h>
#else
  #error "muzi_base: no radio selected (define USE_LR1121 or USE_SX1262)"
#endif
#include <helpers/ArduinoHelpers.h>
#include <helpers/SensorManager.h>
#include <helpers/sensors/LocationProvider.h>
#include <helpers/AutoDiscoverRTCClock.h>
#include <helpers/sensors/EnvironmentSensorManager.h>  // Added: Include for EnvironmentSensorManager
#include <helpers/ui/MomentaryButton.h>


#ifdef MUZI_BASE_SUPERIO
  #include <helpers/ui/SH1107Display.h>
  extern DISPLAY_CLASS display;
  extern MomentaryButton user_btn;
  extern MomentaryButton joystick_left;
  extern MomentaryButton joystick_right;
  extern MomentaryButton back_btn;

#elif defined(DISPLAY_CLASS)
  #include "helpers/ui/NullDisplayDriver.h"
  extern DISPLAY_CLASS display;
  extern MomentaryButton user_btn;

#endif

extern MuziBaseBoard board;
extern WRAPPER_CLASS radio_driver;
extern AutoDiscoverRTCClock rtc_clock;

#if defined(MESH_RADIO_AUTO_FAMILY) && MESH_RADIO_AUTO_FAMILY && MESH_RADIO_AUTO_LR1121
bool prepareUniversalLoRaRadio();
mesh::LoRaRadioFamily universalLoRaRadioFamily();
#endif

#if ENV_INCLUDE_GPS
namespace mesh::muzi {

// Preserve the packed values used by the SuperBase preview. Zero means
// unset in each position, so older configurations retain off/auto defaults.
inline uint8_t gpsSwitchMode(uint8_t config, bool upper) {
  const uint8_t stored = (config & 0xc0) == 0x80
      ? (config >> (upper ? 3 : 0)) & 7 : 0;
  if (stored == 1) return gps::Off;
  if (stored >= gps::Clock && stored <= gps::On) return stored;
  if (stored == 5) return gps::FollowDevicePowerSaving;
  return upper ? gps::FollowDevicePowerSaving : gps::Off;
}

inline uint8_t withGpsSwitchMode(uint8_t config, bool upper, uint8_t mode) {
  const unsigned shift = upper ? 3 : 0;
  const uint8_t bits = (config & 0xc0) == 0x80 ? config & 0x3f : 0;
  const uint8_t stored = mode == gps::Off ? 1
      : mode == gps::FollowDevicePowerSaving ? 5 : mode;
  return 0x80 | (bits & ~(7u << shift)) | (stored << shift);
}

inline const char* gpsSwitchModeName(uint8_t mode) {
  return mode == gps::FollowDevicePowerSaving ? "auto" : gps::modeName(mode);
}

}  // namespace mesh::muzi
#endif

class MuziBaseSensorManager : public EnvironmentSensorManager {
  unsigned long _pwr_last_click = 0;
  uint8_t _pwr_clicks = 0;
#if ENV_INCLUDE_GPS
  unsigned long _next_sw_check = 0;
  int _last_gps_sw = -1;
  uint8_t _gps_switch_config = 0;
  void applyGpsSwitchMode();
  bool probeGpsOnStartup() const override { return false; }
  bool allowGpsPositionTelemetry() const override { return getGpsMode() != mesh::gps::Off; }
#endif
public:
#if ENV_INCLUDE_GPS
  MuziBaseSensorManager(LocationProvider& location) : EnvironmentSensorManager(location) {}
  void configureGpsSwitch(uint8_t config);
  bool gpsSwitchOn() const { return _last_gps_sw == HIGH; }
#else
  MuziBaseSensorManager() {}
#endif
  bool begin() override;
  void loop() override;
};
extern MuziBaseSensorManager sensors;

bool radio_init();
uint32_t radio_get_rng_seed();
void radio_set_params(float freq, float bw, uint8_t sf, uint8_t cr);
void radio_set_tx_power(int8_t dbm);
mesh::LocalIdentity radio_new_identity();
