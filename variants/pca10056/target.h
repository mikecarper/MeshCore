#pragma once

#include <RadioLib.h>
#include <helpers/NRF52Board.h>
#include <helpers/radiolib/RadioLibWrappers.h>
#include <helpers/radiolib/CustomSX1262Wrapper.h>
#include <helpers/AutoDiscoverRTCClock.h>
#include <helpers/sensors/EnvironmentSensorManager.h>

class PCA10056Board : public NRF52BoardDCDC {
public:
  PCA10056Board() : NRF52Board("N056_DFU") {}
  void begin() override;
  void shutdownPeripherals() override;
  uint16_t getBattMilliVolts() override { return 0; }  // No battery divider on the DK.
  const char* getManufacturerName() const override { return "Nordic PCA10056"; }
};

extern PCA10056Board board;
extern WRAPPER_CLASS radio_driver;
extern AutoDiscoverRTCClock rtc_clock;
extern EnvironmentSensorManager sensors;

bool radio_init();
mesh::LocalIdentity radio_new_identity();
