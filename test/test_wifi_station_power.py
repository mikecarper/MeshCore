"""Exercise the shared ESP32 station power policy at its SDK boundary."""
from pathlib import Path
import unittest

import test_wifi_ota_start as wifi_start

ROOT = Path(__file__).resolve().parents[1]


def power_policy(include_profile=True):
    source = (ROOT / "src/helpers/esp32/WiFiStationPower.h").read_text()
    # These integration fixtures model the separate TX preference's NVS and
    # current driver state, while executing the production policy unchanged.
    sdk = r'''
#include <atomic>
using nvs_handle_t = int;
constexpr int ESP_ERR_NVS_NOT_FOUND = 73, NVS_READONLY = 0, NVS_READWRITE = 1;
static bool tx_pref_present = false;
static uint8_t tx_pref_value = 0;
int nvs_open(const char*, int mode, nvs_handle_t* h) {
  if (mode == NVS_READONLY && !tx_pref_present) return ESP_ERR_NVS_NOT_FOUND;
  *h = 1; return ESP_OK;
}
int nvs_get_u8(nvs_handle_t, const char*, uint8_t* value) {
  if (!tx_pref_present) return ESP_ERR_NVS_NOT_FOUND;
  *value = tx_pref_value; return ESP_OK;
}
int nvs_set_u8(nvs_handle_t, const char*, uint8_t value) {
  tx_pref_present = true; tx_pref_value = value; return ESP_OK;
}
int nvs_commit(nvs_handle_t) { return ESP_OK; }
void nvs_close(nvs_handle_t) {}
int esp_wifi_get_ps(wifi_ps_type_t* mode) {
  *mode = static_cast<wifi_ps_type_t>(applied_ps < 0 ? WIFI_PS_NONE : applied_ps);
  return ESP_OK;
}
'''
    profile = (ROOT / "src/helpers/Radio24GHzProfile.h").read_text() if include_profile else ""
    return tx_power_policy() + profile + sdk + source[source.index("namespace mesh {"):]


def tx_power_policy():
    # The whole header: the WIFI_TX_POWER_DBM range static_assert is part of the
    # contract the modem-sleep clamp depends on.
    return (ROOT / "src/helpers/esp32/WiFiTxPowerPolicy.h").read_text()


class WiFiStationPowerTest(unittest.TestCase):
    compile_and_run = wifi_start.WiFiOtaStartTest.compile_and_run

    def fixture(self):
        return r'''
#include <cassert>
#include <cstdint>
using esp_err_t = int;
enum wifi_ps_type_t { WIFI_PS_NONE, WIFI_PS_MIN_MODEM, WIFI_PS_MAX_MODEM };
enum wifi_power_t { WIFI_POWER_8_5dBm=34, WIFI_POWER_11dBm=44,
                    WIFI_POWER_17dBm=68, WIFI_POWER_19_5dBm=78 };
constexpr int ESP_OK=0, ESP_FAIL=-1, ESP_ERR_INVALID_STATE=0x103;
int ps_result=ESP_OK, applied_ps=-1, applied_tx=-1, tx_writes=0;
bool mapped_readback=false;
bool tx_success=true, driver_ignores_write=false;
int esp_wifi_set_ps(wifi_ps_type_t mode) { applied_ps=mode; return ps_result; }
int esp_wifi_set_max_tx_power(int8_t power) {
  ++tx_writes;
  if (!tx_success) return -8;
  if (!driver_ignores_write) {
    applied_tx=power;
    if (mapped_readback) {
      const int levels[] = {8,20,28,34,44,52,56,60,66,72,80};
      for (int level : levels) if (level <= power) applied_tx=level;
    }
  }
  return ESP_OK;
}
int esp_wifi_get_max_tx_power(int8_t* out) { *out = applied_tx; return ESP_OK; }
''' + power_policy() + r'''
int main() {
  using mesh::wifi::applyStationPowerSave;
  const int normal = mesh::wifi::boardStationTxPower();
  for (auto mode : {WIFI_PS_NONE, WIFI_PS_MIN_MODEM, WIFI_PS_MAX_MODEM,
                    WIFI_PS_NONE, WIFI_PS_NONE}) {
    assert(applyStationPowerSave(mode)==ESP_OK);
    assert(applied_ps==mode);
    assert(applied_tx==normal);
  }
  mapped_readback=true;
  assert(applyStationPowerSave(WIFI_PS_NONE)==ESP_OK);
  assert(mesh::wifi::txCeilingSatisfied(applied_tx, normal));
  mapped_readback=false;
  applied_tx=16;
  driver_ignores_write=true;
  assert(applyStationPowerSave(WIFI_PS_NONE)==ESP_ERR_INVALID_STATE);
  driver_ignores_write=false;
  ps_result=-7;
  const int previous_writes=tx_writes;
  assert(applyStationPowerSave(WIFI_PS_MIN_MODEM)==-7);
  assert(tx_writes==previous_writes);
  ps_result=ESP_OK; tx_success=false;
  assert(applyStationPowerSave(WIFI_PS_MIN_MODEM)==-8);
  tx_success=true;
  assert(applyStationPowerSave(WIFI_PS_NONE)==ESP_OK && applied_tx==normal);
}
'''

    def test_normal_power_restored_and_sdk_failures_propagated(self):
        self.compile_and_run("#include <initializer_list>\n" + self.fixture())

    def test_screen_limit_is_independent_of_modem_sleep(self):
        self.compile_and_run("#include <initializer_list>\n" + self.fixture(),
                             "-DDISPLAY_CLASS=HeltecV4Display")

    def test_profile_tx_override_survives_modem_sleep(self):
        self.compile_and_run("#include <initializer_list>\n" + self.fixture(),
                             "-DWIFI_TX_POWER_DBM=13")


if __name__ == "__main__":
    unittest.main()
