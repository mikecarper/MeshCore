#pragma once

// Low selections are available only when this build also intercepts wireless
// startup. The RGB Indicator needs its existing display clock policy.
#if defined(MESH_ESP32_WIRELESS_CLOCK) && CONFIG_IDF_TARGET_ESP32S3 && CONFIG_PM_ENABLE \
    && !defined(SENSECAP_INDICATOR_LORA)
#define MESH_ESP32_ADAPTIVE_CLOCK 1

#include <atomic>
#include <mutex>
#include <esp_pm.h>
#include "LightSleepPolicy.h"

namespace mesh {
namespace esp32 {
namespace cpuclock {

// The main loop and an asynchronous network task can change the clock at
// the same time. Serialize the read/resolve/apply step, never the SDK call
// into the network stack. A starting driver isn't yet visible to the checks.
inline std::mutex& clockMutex() {
  static std::mutex mutex;
  return mutex;
}

inline std::atomic<unsigned>& startingDrivers() {
  static std::atomic<unsigned> count{0};
  return count;
}

inline bool needsWirelessClock() {
  return startingDrivers().load() != 0 || !manualLightSleepReady();
}

template <typename Start>
esp_err_t startWireless(Start start) {
  {
    std::lock_guard<std::mutex> lock(clockMutex());
    esp_pm_config_esp32s3_t config = {};
    esp_err_t result = esp_pm_get_configuration(&config);
    if (result != ESP_OK) return result;
    // Auto already permits 80 MHz via the SDK's normal APB locks. Never
    // replace a faster user selection or turn Auto into a fixed clock.
    if (config.max_freq_mhz < 80) {
      config.min_freq_mhz = config.max_freq_mhz = 80;
      result = esp_pm_configure(&config);
      if (result != ESP_OK) return result;
    }
    // A previous request may have timed out with 80 already in the PM
    // configuration but the hardware still running at the old speed.
    if (config.min_freq_mhz >= 80) {
      for (unsigned i = 0; getCpuFrequencyMhz() < 80 && i < 10; ++i) delay(1);
      if (getCpuFrequencyMhz() < 80) return ESP_ERR_INVALID_STATE;
    }
    ++startingDrivers();
  }
  const esp_err_t result = start();
  --startingDrivers();
  return result;
}

}  // namespace cpuclock
}  // namespace esp32
}  // namespace mesh
#else
#define MESH_ESP32_ADAPTIVE_CLOCK 0
#endif
