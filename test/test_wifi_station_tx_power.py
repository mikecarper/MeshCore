"""Exercise the real station power helper with a fake ESP Wi-Fi driver and NVS."""
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]

WIFI = r'''
#pragma once
#include <stdint.h>
using wifi_ps_type_t = int;
using wifi_power_t = int;
constexpr int WIFI_PS_NONE = 0, WIFI_PS_MIN_MODEM = 1, WIFI_PS_MAX_MODEM = 2;
constexpr int WIFI_POWER_11dBm = 44, WIFI_POWER_19_5dBm = 78;
'''
ESP_WIFI = r'''
#pragma once
#include <stdint.h>
using esp_err_t = int;
constexpr int ESP_OK = 0, ESP_FAIL = -1, ESP_ERR_INVALID_STATE = -2;
extern int mode, power, set_ps_result, set_power_result, get_ps_result;
extern bool driver_ignores_write, readback_fails;
inline int esp_wifi_set_ps(int value) { if (set_ps_result) return set_ps_result; mode = value; return ESP_OK; }
inline int esp_wifi_get_ps(int* value) { if (get_ps_result) return get_ps_result; *value = mode; return ESP_OK; }
inline int esp_wifi_set_max_tx_power(int8_t value) { if (set_power_result) return set_power_result; if (!driver_ignores_write) power = value; return ESP_OK; }
inline int esp_wifi_get_max_tx_power(int8_t* value) { if (readback_fails) return ESP_FAIL; *value = static_cast<int8_t>(power); return ESP_OK; }
'''
NVS = r'''
#pragma once
#include <stdint.h>
#include <string.h>
using nvs_handle_t = int;
constexpr int NVS_READONLY = 0, NVS_READWRITE = 1, ESP_ERR_NVS_NOT_FOUND = -10;
extern bool nvs_available, nvs_present, nvs_write, nvs_bad_type, namespace_present, nvs_commit_ok;
extern uint8_t stored;
extern uint8_t stored_ota;
extern bool nvs_ota_present;
inline int nvs_open(const char*, int mode, nvs_handle_t* out) {
  if (!nvs_available) return -1;
  if (!namespace_present && mode == NVS_READONLY) return ESP_ERR_NVS_NOT_FOUND;
  namespace_present = true; *out = 1; return 0;
}
inline int nvs_get_u8(nvs_handle_t, const char* key, uint8_t* out) {
  const bool ota = strcmp(key, "ota-power") == 0;
  if (!(ota ? nvs_ota_present : nvs_present)) return ESP_ERR_NVS_NOT_FOUND;
  if (nvs_bad_type) return -1;
  *out = ota ? stored_ota : stored; return 0;
}
inline int nvs_set_u8(nvs_handle_t, const char* key, uint8_t value) {
  if (!nvs_write) return -1;
  if (strcmp(key, "ota-power") == 0) { nvs_ota_present = true; stored_ota = value; }
  else { nvs_present = true; stored = value; }
  return 0;
}
inline int nvs_commit(nvs_handle_t) { return nvs_commit_ok ? 0 : -1; }
inline void nvs_close(nvs_handle_t) {}
'''
HARNESS = r'''
#include <cassert>
int mode = 0, power = -1, set_ps_result = 0, set_power_result = 0, get_ps_result = 0;
bool nvs_available = true, nvs_present = false, nvs_write = true, nvs_bad_type = false;
bool namespace_present = false, nvs_commit_ok = true;
bool driver_ignores_write = false, readback_fails = false;
#include <stdint.h>
uint8_t stored = 0, stored_ota = 0;
bool nvs_ota_present = false;
#include "helpers/esp32/WiFiStationPower.h"
using namespace mesh::wifi;
int main() {
  uint8_t value = 99;
  assert(readStationTxPower(value) && value == kWifiTxPowerAuto);
  assert(!namespace_present); // a read on factory firmware does not create NVS
  const int normal =
#if defined(WIFI_TX_POWER_DBM)
      WIFI_TX_POWER_DBM * 4;
#elif defined(STATION_G2)
      78;
#elif defined(DISPLAY_CLASS) && MESH_24GHZ_HAS_SCREEN
      8;
#else
      84;
#endif
  const int sleeping =
#if defined(STATION_G2) && !defined(WIFI_TX_POWER_DBM)
      44;
#else
      normal;
#endif
  assert(applyStationTxPower() == ESP_OK && power == normal);
  assert(applyStationPowerSave(WIFI_PS_MIN_MODEM) == ESP_OK && power == sleeping);
  assert(applyStationPowerSave(WIFI_PS_MAX_MODEM) == ESP_OK && power == sleeping);
  setWiFiOtaPower(OtaServerPower, true);
  assert(applyStationTxPower() == ESP_OK && power == 84);
  setWiFiOtaPower(OtaServerPower, false);
  assert(power == sleeping);
  assert(applyStationPowerSave(WIFI_PS_NONE) == ESP_OK && power == normal);
  get_ps_result = -1;
  assert(applyStationTxPower() == ESP_OK && power == sleeping);
  get_ps_result = 0;
  assert(applyStationPowerSave(WIFI_PS_MIN_MODEM) == ESP_OK && power == sleeping);

  assert(saveStationTxPower(60));
  assert(readStationTxPower(value) && value == 60);
  assert(applyStationTxPower() == ESP_OK && power == 60);
  setWiFiOtaPower(OtaServerPower, true);
  assert(applyStationTxPower() == ESP_OK && power == 84);
  assert(applyStationPowerSave(WIFI_PS_MIN_MODEM) == ESP_OK && power == 84);
  assert(saveStationTxPower(44, true));
  assert(applyStationTxPower() == ESP_OK && power == 44);
  setWiFiOtaPower(OtaDownloadPower, true);
  setWiFiOtaPower(OtaServerPower, false);
  assert(power == 44);
  assert(saveStationTxPower(kOtaUseNormalPower, true));
  assert(applyStationTxPower() == ESP_OK && power == 60);
  assert(saveStationTxPower(52, true));
  assert(applyStationTxPower() == ESP_OK && power == 52);
  setWiFiOtaPower(OtaDownloadPower, false);
  assert(power == 60);

  assert(saveStationTxPower(44)); power = 84; driver_ignores_write = true;
  assert(applyStationTxPower() == ESP_ERR_INVALID_STATE);
  assert(saveStationTxPower(80)); power = 52;
  assert(applyStationTxPower() == ESP_ERR_INVALID_STATE);
  driver_ignores_write = false; readback_fails = true;
  assert(applyStationTxPower() == ESP_ERR_INVALID_STATE); readback_fails = false;
  assert(saveStationTxPower(kWifiTxPowerAuto));
  setPrimaryEspNowAutomaticTxPower(40);
  assert(applyStationTxPower() == ESP_OK && power == (normal < 40 ? normal : 40));
  assert(applyStationPowerSave(WIFI_PS_NONE) == ESP_OK && power == (normal < 40 ? normal : 40));
  assert(saveStationTxPower(60));
  assert(applyStationPowerSave(WIFI_PS_NONE) == ESP_OK && power == 60);
  assert(saveStationTxPower(kWifiTxPowerAuto));
  setPrimaryEspNowAutomaticTxPower(-1);
  assert(applyStationPowerSave(WIFI_PS_MIN_MODEM) == ESP_OK && power == sleeping);
  assert(!saveStationTxPower(7) && !saveStationTxPower(85));
  assert(saveStationTxPower(8) && saveStationTxPower(84));
  nvs_write = false; assert(!saveStationTxPower(44)); nvs_write = true;
  nvs_commit_ok = false; assert(!saveStationTxPower(44)); nvs_commit_ok = true;
  nvs_available = false; assert(!readStationTxPower(value));
  assert(applyStationTxPower() == ESP_FAIL); nvs_available = true;
  nvs_bad_type = true; assert(!readStationTxPower(value)); nvs_bad_type = false;
  stored = 5; assert(!readStationTxPower(value)); stored = 44;
  set_power_result = -5; assert(applyStationTxPower() == -5); set_power_result = 0;
  set_ps_result = -6; assert(applyStationPowerSave(WIFI_PS_NONE) == -6);
}
'''


class WiFiStationTxPowerTest(unittest.TestCase):
    def test_persistence_reconnect_and_espnow_precedence(self):
        compiler = shutil.which('g++')
        if not compiler:
            self.skipTest('g++ not installed')
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory)
            for name, text in [('WiFi.h', WIFI), ('esp_wifi.h', ESP_WIFI),
                               ('nvs.h', NVS), ('test.cpp', HARNESS)]:
                (path / name).write_text(text)
            executable = path / 'test'
            for flags in ([], ['-DWIFI_TX_POWER_DBM=13'], ['-DMESH_PRIMARY_ESPNOW=1'],
                          ['-DSTATION_G2', '-DDISPLAY_CLASS=SH1106Display'],
                          ['-DSTATION_G2', '-DDISPLAY_CLASS=SH1106Display', '-DWIFI_TX_POWER_DBM=13'],
                          ['-DDISPLAY_CLASS=HeltecV4Display'],
                          ['-DDISPLAY_CLASS=NullDisplayDriver']):
                subprocess.run([compiler, '-std=c++11', '-Wall', '-Wextra', '-Werror',
                                *flags, '-I', str(path), '-I', str(ROOT / 'src'),
                                str(path / 'test.cpp'), '-o', str(executable)], check=True)
                subprocess.run([str(executable)], check=True)


if __name__ == '__main__':
    unittest.main()
