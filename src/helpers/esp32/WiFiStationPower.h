#pragma once

#include <WiFi.h>
#include <atomic>
#include <esp_wifi.h>
#include <nvs.h>
#include "WiFiTxPowerPolicy.h"
#include "../Radio24GHzProfile.h"

namespace mesh {
namespace wifi {

// Zero means the existing automatic policy; other values are in quarter dBm,
// as accepted by esp_wifi_set_max_tx_power(). The driver and country policy
// may quantize or limit the actual value, which can be read back separately.
static constexpr uint8_t kWifiTxPowerAuto = 0;
static constexpr uint8_t kWifiTxPowerMin = 8;
static constexpr uint8_t kWifiTxPowerMax = 84;
static constexpr uint8_t kOtaUseNormalPower = 1;

enum WiFiOtaPowerOwner : uint8_t { OtaServerPower = 1, OtaDownloadPower = 2 };

inline std::atomic<uint8_t>& wifiOtaPowerOwners() {
  static std::atomic<uint8_t> owners{0};
  return owners;
}

inline bool validStationTxPower(uint8_t value) {
  return value == kWifiTxPowerAuto || (value >= kWifiTxPowerMin && value <= kWifiTxPowerMax);
}

// This separate namespace works for canonical Wi-Fi, older MQTT credentials,
// setup APs and ESP-NOW without altering their existing serialized formats.
inline bool readStationTxPower(uint8_t& value, bool ota = false) {
  nvs_handle_t handle;
  const esp_err_t open = nvs_open("mesh-wifi-tx", NVS_READONLY, &handle);
  if (open == ESP_ERR_NVS_NOT_FOUND) { value = kWifiTxPowerAuto; return true; }
  if (open != ESP_OK) return false;
  uint8_t saved = kWifiTxPowerAuto;
  const esp_err_t read = nvs_get_u8(handle, ota ? "ota-power" : "power", &saved);
  nvs_close(handle);
  if (read != ESP_OK && read != ESP_ERR_NVS_NOT_FOUND) return false;
  if (!validStationTxPower(saved) && !(ota && saved == kOtaUseNormalPower)) return false;
  value = saved;
  return true;
}

inline bool saveStationTxPower(uint8_t value, bool ota = false) {
  if (!validStationTxPower(value) && !(ota && value == kOtaUseNormalPower)) return false;
  const char* key = ota ? "ota-power" : "power";
  nvs_handle_t handle;
  if (nvs_open("mesh-wifi-tx", NVS_READWRITE, &handle) != ESP_OK) return false;
  uint8_t verify = 255;
  const bool ok = nvs_set_u8(handle, key, value) == ESP_OK
      && nvs_commit(handle) == ESP_OK && nvs_get_u8(handle, key, &verify) == ESP_OK && verify == value;
  nvs_close(handle);
  return ok;
}

// A primary ESP-NOW radio has its own saved `set tx` value. Remember it while
// active so changing wifi.tx back to auto can immediately restore that value.
inline std::atomic<int8_t>& primaryEspNowAutomaticTxPower() {
  static std::atomic<int8_t> value{-1};
  return value;
}

inline void setPrimaryEspNowAutomaticTxPower(int8_t value) {
  primaryEspNowAutomaticTxPower().store(value);
}

inline esp_err_t setStationTxPower(int8_t requested) {
  const esp_err_t result = esp_wifi_set_max_tx_power(requested);
  if (result != ESP_OK) return result;
  int8_t applied = 0;
  if (esp_wifi_get_max_tx_power(&applied) != ESP_OK
      || !txCeilingSatisfied(applied, requested)) return ESP_ERR_INVALID_STATE;
  return ESP_OK;
}

inline int8_t boardStationTxPower() {
#if defined(WIFI_TX_POWER_DBM)
  return configuredTxPowerUnits();
#elif defined(STATION_G2)
  // Restore the Station G2's 1.18 automatic limits. Its OLED used to
  // select the generic +2 dBm screen policy even on mains-powered sites.
  // Use the lower of the two requests while the driver is starting.
  wifi_ps_type_t mode;
  return esp_wifi_get_ps(&mode) == ESP_OK && mode == WIFI_PS_NONE
      ? WIFI_POWER_19_5dBm : WIFI_POWER_11dBm;
#else
  return radio24::screenPresent() ? kWifiTxPowerMin : kWifiTxPowerMax;
#endif
}

inline int8_t automaticStationTxPower() {
  // A primary ESP-NOW build still honors its saved radio-specific set tx.
  const int8_t espnow = primaryEspNowAutomaticTxPower().load();
  const int8_t board_power = boardStationTxPower();
  return espnow >= kWifiTxPowerMin && espnow < board_power ? espnow : board_power;
}

inline esp_err_t applyStationTxPower() {
  uint8_t saved = kWifiTxPowerAuto;
  if (wifiOtaPowerOwners().load()) {
    if (!readStationTxPower(saved, true)) return ESP_FAIL;
    if (saved != kOtaUseNormalPower) {
      return setStationTxPower(saved == kWifiTxPowerAuto ? kWifiTxPowerMax : saved);
    }
  }
  if (!readStationTxPower(saved)) return ESP_FAIL;
  if (saved != kWifiTxPowerAuto) return setStationTxPower(saved);

  return setStationTxPower(automaticStationTxPower());
}

inline esp_err_t applyStationPowerSave(wifi_ps_type_t mode) {
  const esp_err_t result = esp_wifi_set_ps(mode);
  return result == ESP_OK ? applyStationTxPower() : result;
}

inline void setWiFiOtaPower(WiFiOtaPowerOwner owner, bool enabled) {
  if (enabled) {
    wifiOtaPowerOwners().fetch_or(owner);
  } else if (wifiOtaPowerOwners().fetch_and(static_cast<uint8_t>(~owner)) & owner) {
    // Restore the current preference if OTA borrowed an already running radio.
    // Nothing needs writing when OTA shut down the radio it started.
    (void)applyStationTxPower();
  }
}

}} // namespace mesh::wifi
