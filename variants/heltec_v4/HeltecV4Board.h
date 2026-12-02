#pragma once

#include <Arduino.h>
#include <helpers/RefCountedDigitalPin.h>
#include <helpers/ESP32Board.h>
#ifdef ENABLE_FEM_RXPS_GATE
#include <helpers/esp32/FemRxpsGate.h>
#endif
#include "LoRaFEMControl.h"

#ifndef ADC_MULTIPLIER
  #define ADC_MULTIPLIER 5.42
#endif

class HeltecV4Board : public ESP32Board {
  KeyValueStore* _prefs = NULL;
#ifdef ENABLE_FEM_RXPS_GATE
  FemRxpsGate fem_rxps_gate{P_LORA_BUSY, P_LORA_KCT8103L_PA_CTX};
#endif

protected:
  float adc_mult = ADC_MULTIPLIER;

public:
  RefCountedDigitalPin periph_power;
  LoRaFEMControl loRaFEMControl;
  HeltecV4Board() : periph_power(PIN_VEXT_EN,PIN_VEXT_EN_ACTIVE) { }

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
  bool setLoRaFemLnaEnabled(bool enable) override;
  bool canControlLoRaFemLna() const override;
  bool isLoRaFemLnaEnabled() const override;
  bool supportsBatteryCalibration() const override { return true; }

  uint16_t getBattMilliVolts() override;
  bool setAdcMultiplier(float multiplier) override {
    if (!isfinite(multiplier) || multiplier < 0.0f || multiplier > 10.0f) return false;
    if (multiplier == 0.0f) {
      adc_mult = ADC_MULTIPLIER;
    } else {
      adc_mult = multiplier;
    }
    return true;
  }
  float getAdcMultiplier() const override { return adc_mult; }
  const char* getManufacturerName() const override;
};
