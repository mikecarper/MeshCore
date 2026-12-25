#pragma once
#include <MeshCore.h>
#include <helpers/ArduinoHelpers.h>
#include "radio/NativeRadio.h"
extern mesh::NativeRadio radio_driver;
extern VolatileRTCClock rtc_clock;
#include <helpers/SensorManager.h>
class KeyValueStore;
class ZephyrBoard final : public mesh::MainBoard {
 public:
  void attachDynamicPrefs(KeyValueStore*) {}
  uint16_t getBattMilliVolts() override;
  const char *getManufacturerName() const override;
  void reboot() override;
  uint8_t getStartupReason() const override;
  uint16_t getCpuFrequencyMHz() const { return 64; }
#if defined(CONFIG_BOARD_MESH_T096)
  bool setLoRaFemLnaEnabled(bool on) override { return radio_driver.setLoRaFemLnaEnabled(on); }
  bool canControlLoRaFemLna() const override { return true; }
  bool isLoRaFemLnaEnabled() const override { return radio_driver.isLoRaFemLnaEnabled(); }
  bool isLoRaFemPaGainEnabled() const override { return true; }
#endif
  bool rebootToUf2Bootloader() override;
  bool supportsLegacyBleDfuEntry() const override;
  bool rebootToBleBootloader(bool legacy) override;
  bool getBootloaderVersion(char *version, size_t max_len) override;
};
extern ZephyrBoard board;
#if defined(CONFIG_BOARD_MESH_T096)
extern SensorManager& sensors;
#include "t096/Peripherals.h"
#else
extern SensorManager sensors;
#endif
mesh::LocalIdentity radio_new_identity();
