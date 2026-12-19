#pragma once

#include <MeshCore.h>
#include <Arduino.h>
#include <helpers/NRF52Board.h>

#include <helpers/HeltecBms.h>

// LoRa radio module pins for Heltec T114
#define  P_LORA_DIO_1     20
#define  P_LORA_NSS       24
#define  P_LORA_RESET     25
#define  P_LORA_BUSY      17
#define  P_LORA_SCLK      19
#define  P_LORA_MISO      23
#define  P_LORA_MOSI      22

#define SX126X_DIO2_AS_RF_SWITCH  true
#define SX126X_DIO3_TCXO_VOLTAGE   1.8

class MeshSolarBoard : public NRF52BoardDCDC {
public:
  MeshSolarBoard() : NRF52Board("MESH_SOLAR_OTA") {}
  void begin();

  uint16_t getBattMilliVolts() override {
    return mesh::power::solarBatteryMv();
  }

  const char* getBatteryChargeTargetUnsupportedReason() const override {
    // The I/F hardware versions use different CN3795 charger voltages. BQ4050
    // charge-algorithm requests and protection thresholds do not set that CV.
    return "Mesh Solar CN3795 charge voltage is hardware-set; BQ4050 settings do not change charger voltage";
  }

  const char* getManufacturerName() const override {
    return "Heltec Mesh Solar";
  }
};
