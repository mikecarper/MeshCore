#pragma once

#include <MeshCore.h>
#include <Arduino.h>
#include <helpers/NRF52Board.h>
#include <helpers/RefCountedDigitalPin.h>
#include <helpers/KeyValueStore.h>
#include "LoRaFEMControl.h"
#ifdef ENABLE_FEM_RXPS_GATE
#include <helpers/nrf52/FemRxpsGateNrf.h>
#endif

class T096Board : public NRF52BoardDCDC {
  KeyValueStore* _prefs = NULL;

#ifdef ENABLE_FEM_RXPS_GATE
  FemRxpsGateNrf fem_rxps_gate{P_LORA_BUSY, P_LORA_KCT8103L_PA_CTX};
#endif

protected:
#ifdef NRF52_POWER_MANAGEMENT
  void initiateShutdown(uint8_t reason) override;
#endif
  void variant_shutdown();

public:
  RefCountedDigitalPin periph_power;
  LoRaFEMControl loRaFEMControl;

  T096Board() :periph_power(PIN_VEXT_EN,PIN_VEXT_EN_ACTIVE), NRF52Board("T096_OTA") {}
  void begin();
  void attachDynamicPrefs(KeyValueStore* prefs);
  bool handleCommand(const char* command, uint32_t sender_timestamp, char* reply) override;

  void applyLedPolicy() override;
  void onBeforeTransmit(void) override;
  void onAfterTransmit(void) override;
  bool supportsBatteryCalibration() const override { return true; }

  uint16_t getBattMilliVolts() override;
  const char* getManufacturerName() const override ;
  void shutdownPeripherals() override;
  bool setLoRaFemLnaEnabled(bool enable) override;
  bool canControlLoRaFemLna() const override;
  bool isLoRaFemLnaEnabled() const override;
  // KCT8103L TX has no populated bypass path on T096. CSD shuts down the
  // whole FEM, so the PA is always used when this board transmits.
  bool isLoRaFemPaGainEnabled() const override { return true; }
#ifdef ENABLE_FEM_RXPS_GATE
  FemRxpsGateNrf& femRxpsGate() { return fem_rxps_gate; }
  void onBeforeLightSleep() override;
  void onAfterLightSleep() override;
#endif
};
