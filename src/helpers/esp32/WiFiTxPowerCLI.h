#pragma once

#include <stdio.h>
#include <esp_wifi.h>
#include "WiFiStationPower.h"
#include "WiFiTxPowerValue.h"

namespace mesh { namespace wifi {

inline void formatTxPowerValue(uint8_t quarters, char* out, size_t len) {
  if (!(quarters % 4)) snprintf(out, len, "%u", unsigned(quarters / 4));
  else snprintf(out, len, "%u.%02u", unsigned(quarters / 4), unsigned(quarters % 4) * 25);
}

inline void formatTxPowerStatus(char* reply, size_t len, bool ota = false) {
  uint8_t setting;
  if (!readStationTxPower(setting, ota)) {
    snprintf(reply, len, "Error: cannot read WiFi TX power setting"); return;
  }
  char requested[24];
  if (setting == kWifiTxPowerAuto) {
    char power[12];
    formatTxPowerValue(ota ? kWifiTxPowerMax : automaticStationTxPower(), power, sizeof(power));
    snprintf(requested, sizeof(requested), "auto (%s dBm)", power);
  } else if (ota && setting == kOtaUseNormalPower) {
    snprintf(requested, sizeof(requested), "normal");
  } else {
    char power[12];
    formatTxPowerValue(setting, power, sizeof(power));
    snprintf(requested, sizeof(requested), "%s dBm", power);
  }
  int8_t driver = 0;
  if (esp_wifi_get_max_tx_power(&driver) == ESP_OK && driver >= 0) {
    char actual[12]; formatTxPowerValue(uint8_t(driver), actual, sizeof(actual));
    snprintf(reply, len, "> %s; driver limit %s dBm%s", requested, actual,
             wifiOtaPowerOwners().load() ? " (WiFi OTA)" : "");
  } else {
    snprintf(reply, len, "> %s; WiFi inactive", requested);
  }
}

inline void handleTxPowerSet(const char* value, char* reply, size_t len, bool ota = false) {
  uint8_t setting;
  if (value) value += strspn(value, " \t");
  if (ota && value && strcmp(value, "normal") == 0) {
    setting = kOtaUseNormalPower;
  } else if (!parseTxPowerValue(value, setting)) {
    snprintf(reply, len, "Error: use set %s %s dBm (0.25 steps)",
             ota ? "wifi.ota.tx" : "wifi.tx", ota ? "auto|normal|max|2..21" : "auto|max|2..21");
    return;
  }
  if (!saveStationTxPower(setting, ota)) {
    snprintf(reply, len, "Error: WiFi TX power save failed; reboot may differ"); return;
  }
  wifi_mode_t wifi_mode;
  const esp_err_t mode_result = esp_wifi_get_mode(&wifi_mode);
  if (mode_result == ESP_ERR_WIFI_NOT_INIT || mode_result == ESP_ERR_WIFI_NOT_STARTED
      || (mode_result == ESP_OK && wifi_mode == WIFI_MODE_NULL)) {
    snprintf(reply, len, "OK - saved; applies when WiFi starts"); return;
  }
  if (mode_result != ESP_OK) {
    snprintf(reply, len, "Error: saved, but WiFi status failed (%d)", int(mode_result)); return;
  }
  const esp_err_t result = applyStationTxPower();
  if (result == ESP_ERR_WIFI_NOT_INIT || result == ESP_ERR_WIFI_NOT_STARTED) {
    snprintf(reply, len, "OK - saved; applies when WiFi starts"); return;
  }
  if (result != ESP_OK) {
    snprintf(reply, len, "Error: saved, but WiFi TX power apply failed (%d)", int(result)); return;
  }
  char status[100]; formatTxPowerStatus(status, sizeof(status), ota);
  snprintf(reply, len, "OK - %s", status[0] == '>' && status[1] == ' ' ? status + 2 : status);
}

inline bool handleTxPowerCommand(const char* command, char* reply, size_t len) {
  if (!command) return false;
  const bool get = strncmp(command, "get ", 4) == 0;
  if (!get && strncmp(command, "set ", 4) != 0) return false;
  const char* key = command + 4;
  const bool ota = strncmp(key, "wifi.ota.tx", 11) == 0;
  if (!ota && strncmp(key, "wifi.tx", 7) != 0) return false;
  const char* value = key + (ota ? 11 : 7);
  if (get && !*value) {
    formatTxPowerStatus(reply, len, ota);
    return true;
  }
  if (!get && (!*value || *value == ' ' || *value == '\t')) {
    handleTxPowerSet(value, reply, len, ota);
    return true;
  }
  return false;
}

}} // namespace mesh::wifi
