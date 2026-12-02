#pragma once

#include <Arduino.h>
#include <helpers/RefCountedDigitalPin.h>
#include <helpers/ESP32Board.h>
#ifdef ENABLE_FEM_RXPS_GATE
#include <helpers/esp32/FemRxpsGate.h>
#endif
#include "LoRaFEMControl.h"

class HeltecTrackerV2Board : public ESP32Board {
  KeyValueStore* _prefs = NULL;
#ifdef ENABLE_FEM_RXPS_GATE
  FemRxpsGate fem_rxps_gate{P_LORA_BUSY, P_LORA_KCT8103L_PA_CTX};
#endif

public:
  RefCountedDigitalPin periph_power;
  LoRaFEMControl loRaFEMControl;

  HeltecTrackerV2Board() : periph_power(PIN_VEXT_EN,PIN_VEXT_EN_ACTIVE) { }

  void begin();
  void attachDynamicPrefs(KeyValueStore* prefs);
  bool handleCommand(const char* command, uint32_t sender_timestamp, char* reply) override;

#ifdef ENABLE_FEM_RXPS_GATE
  FemRxpsGate& femRxpsGate() { return fem_rxps_gate; }

  void onBeforeLightSleep() override;
  void onAfterLightSleep(bool slept) override;
#endif
  void onBeforeTransmit(void) override;
  void onAfterTransmit(void) override;
  void shutdownPeripherals() override;
  bool supportsBatteryCalibration() const override { return true; }

  uint16_t getBattMilliVolts() override;
  const char* getManufacturerName() const override ;
  bool setLoRaFemLnaEnabled(bool enable) override;
  bool canControlLoRaFemLna() const override;
  bool isLoRaFemLnaEnabled() const override;

};
