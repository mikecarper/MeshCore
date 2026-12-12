"""Check the repeater CLI, mode persistence and effective idle and clock choices together."""

from pathlib import Path
import subprocess
import tempfile
import unittest

from cpp_source import body


ROOT = Path(__file__).resolve().parents[1]

FILESYSTEM = r'''
#pragma once
#include <cstdint>
#include <cstddef>
struct File {
  operator bool() const { return false; }
  size_t size() { return 0; }
  size_t read(uint8_t*, size_t) { return 0; }
  void close() {}
};
struct FILESYSTEM { File open(const char*, const char*) { return {}; } };
'''

NVS = r'''
#pragma once
using nvs_handle_t = int;
using esp_err_t = int;
enum { ESP_OK, ESP_ERR_NVS_NOT_FOUND, NVS_READONLY, NVS_READWRITE };
uint16_t stored = 0, pending = 0;
int nvs_open(const char*, int, nvs_handle_t* h) { *h = 1; return ESP_OK; }
int nvs_get_u16(int, const char*, uint16_t* v) { *v = stored; return stored ? ESP_OK : ESP_ERR_NVS_NOT_FOUND; }
int nvs_set_u16(int, const char*, uint16_t v) { pending = v; return ESP_OK; }
int nvs_commit(int) { stored = pending; return ESP_OK; }
int nvs_erase_key(int, const char*) { pending = 0; return ESP_OK; }
void nvs_close(int) {}
'''

FIXTURE = r'''
#include <helpers/IdlePollSettings.cpp>
#include <helpers/esp32/CpuClockPolicy.h>
#include <cassert>
using namespace mesh::power;
using namespace mesh::esp32::cpuclock;
struct Prefs { uint8_t powersaving_enabled = 0; } prefs, *_prefs = &prefs;
struct Sensors {
  bool on = false;
  void setPowerSavingEnabled(bool enabled) { on = enabled; }
} sensors, *_sensors = &sensors;
struct Board {
  bool supports80 = true;
  bool supportsCpuFrequencyMHz(uint16_t mhz) { return mhz == 160 || (mhz == 80 && supports80); }
  uint16_t getCpuFrequencyMHz() { return 80; }
  bool applyCpuFrequencyMHz(uint16_t, bool) { assert(false); return false; }
} board;
uint8_t durable = 0;
bool reject = false;
bool trySavePrefs() {
  if (reject) return false;
  durable = prefs.powersaving_enabled;
  return true;
}
void set(const char* config, char* reply) { SET_MODE }
void get(const char* config, char* reply) { GET_MODE }

int main() {
  static_assert(maxCompanionPollMs(polledCompanionIdlePollMs) == 12, "polled");
  static_assert(maxCompanionPollMs(gpioCompanionIdlePollMs) == 32, "wake GPIO");
  static_assert(maxCompanionPollMs(noInputCompanionIdlePollMs) == 128, "headless");
  assert(normalizeMode(255) == 1 && normalizeMode(0) == 0 && normalizeMode(2) == 2);
  char reply[160] = {};
  auto& mode = prefs.powersaving_enabled;
  uint16_t manual = 160;
  auto reboot = [&]() {
    mode = normalizeMode(durable);
    beginIdlePollSettings(nullptr, infrastructureIdlePollMs, &mode, maxInfrastructurePollMs);
  };
  reboot();
  assert(idlePollMillis() == 64);
  assert(handleIdlePollCommand("set powersaving.poll.ms 1024", reply, sizeof(reply)));
  assert(stored == 1024 && idlePollMillis() == 1024);
  reject = true;
  set("powersaving max", reply);
  assert(!strncmp(reply, "Error:", 6) && !sensors.on && mode == 0 && idlePollMillis() == 1024);
  reject = false;
  set("powersaving max", reply);
  assert(!strcmp(reply, "OK - powersaving max") && mode == 2 && sensors.on);
  assert(idlePollMillis() == 512 && stored == 1024);
  mode = 0;
  reboot();
  get("powersaving", reply);
  assert(!strcmp(reply, "> max") && mode == 2);
  assert(handleIdlePollCommand("get powersaving.poll.ms", reply, sizeof(reply)));
  assert(!strcmp(reply, "> 512"));
  assert(handleIdlePollCommand("set powersaving.poll.ms 1", reply, sizeof(reply)));
  assert(strstr(reply, "set powersaving on") && stored == 1024);
  assert(effectiveSelection(board, manual, mode) == (automaticDownclockAllowed() ? 80 : 0));
  auto neverSave = []() { assert(false); return false; };
  assert(handleCommand(board, manual, mode, "get cpu.freq", reply, sizeof(reply), neverSave));
  assert(strstr(reply, automaticDownclockAllowed() ? "selected=80 " : "selected=auto "));
  assert(handleCommand(board, manual, mode, "set cpu.freq 80", reply, sizeof(reply), neverSave));
  assert(strstr(reply, "set powersaving on") && manual == 160);
  board.supports80 = false;
  assert(effectiveSelection(board, manual, mode) == 0);
  reject = true;
  set("powersaving off", reply);
  assert(!strncmp(reply, "Error:", 6) && mode == 2 && sensors.on && idlePollMillis() == 512);
  reject = false;
  set("powersaving on", reply);
  assert(sensors.on && mode == 1 && idlePollMillis() == 1024);
  assert(effectiveSelection(board, manual, mode) == 160);
  set("powersaving max", reply);
  set("powersaving off", reply);
  reboot();
  assert(!sensors.on && mode == 0 && idlePollMillis() == 1024);
  assert(effectiveSelection(board, manual, mode) == 160);
}
'''


class MaxPowerSavingTest(unittest.TestCase):
    def test_reversible_profile(self):
        cli = (ROOT / "src/helpers/CommonCLI.cpp").read_text()
        source = FIXTURE.replace("SET_MODE", body(cli, 'if (strcmp(config, "powersaving on") == 0'))
        source = source.replace("GET_MODE", body(cli, 'if (strcmp(config, "powersaving") == 0)'))
        with tempfile.TemporaryDirectory() as temp:
            work = Path(temp)
            (work / "helpers").mkdir()
            (work / "helpers/IdentityStore.h").write_text(FILESYSTEM)
            (work / "nvs.h").write_text(NVS)
            (work / "main.cpp").write_text(source)
            for flags in ([], ["-DSENSECAP_INDICATOR_LORA"]):
                with self.subTest(flags=flags):
                    subprocess.run(["g++", "-std=c++11", "-Wall", "-Wextra", "-DESP32_PLATFORM",
                                    *flags, "-I.", "-I" + str(ROOT / "src"), "main.cpp",
                                    "-o", "max_test"], cwd=work, check=True)
                    subprocess.run([str(work / "max_test")], cwd=work, check=True)


if __name__ == "__main__":
    unittest.main()
