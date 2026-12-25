#pragma once

#include <stdint.h>
#if defined(MESH_ZEPHYR_NATIVE)
#include <RadioProfiles.h>
#include <helpers/radiolib/RXPowerSaving.h>
#endif

// CommonRadioPrefs applies live settings through the target's global radio
// driver. Native serializer tests do not build a hardware variant, so provide
// the narrow interface that helper needs.
class NativeRadioDriverMock {
public:
  bool setRxBoostedGainMode(bool) { return true; }
  bool setTxPower(int8_t) { return true; }
#if defined(MESH_ZEPHYR_NATIVE)
  const mesh::RadioProfiles* profiles() const { return nullptr; }
  void getRxPowerSavingTimings(uint32_t&, uint32_t&) const {}
  uint16_t currentPreambleLength() const { return 16; }
  RxPowerSavingStatus getRxPowerSavingStatus() const { return {}; }
#endif
};

inline NativeRadioDriverMock radio_driver;
