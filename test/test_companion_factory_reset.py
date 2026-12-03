"""Exercise the production reset command with a transport that queues replies."""
from pathlib import Path
import os
import shutil
import subprocess
import tempfile
import unittest

from test_replay_reset_integration import extract_braced


HARNESS = r"""
#include <cassert>
#include <cstdint>
#include <cstring>

static uint32_t now, queued, delivered;
static bool enabled, full, stalled, success, new_session, rebooted;
static uint32_t millis() { return now; }
static void delay(unsigned ms) { now += ms; }
#define MESH_DEBUG_PRINTLN(...)
enum { CMD_FACTORY_RESET = 51, RESP_CODE_OK = 0, ERR_CODE_FILE_IO_ERROR = 3 };
struct BaseSerialInterface {
    uint32_t generation = 1;
    uint32_t sessionGeneration() { return generation; }
    BaseSerialInterface* captureReplyRoute() { return this; }
    bool isReplyRouteAvailable(BaseSerialInterface* route) { return enabled && route == this; }
    size_t writeFrameToRoute(BaseSerialInterface* route, const uint8_t* data, size_t size) {
        assert(isReplyRouteAvailable(route) && size == 1 && *data == RESP_CODE_OK);
        if (full) return 0;
        ++queued;
        return size;
    }
    size_t checkRecvFrame(uint8_t*, size_t) {
        full = false;
        if (!stalled) delivered = queued;
        return 0;
    }
    void disable() { enabled = false; }
} serial, *_serial = &serial;
struct Store {
    bool formatFileSystem() {
        if (new_session) ++serial.generation;
        return success;
    }
} store, *_store = &store;
struct Board { void reboot() { assert(!enabled); rebooted = true; } } board;
static void writeErrFrame(int error, BaseSerialInterface* route) {
    assert(error == ERR_CODE_FILE_IO_ERROR && route == &serial && enabled);
}
static void reset() {
    uint8_t cmd_frame[16] = {CMD_FACTORY_RESET, 'r', 'e', 's', 'e', 't'};
    size_t len = 6;
    @RESET@
}
int main() {
    enabled = full = success = true;
    now = UINT32_MAX - 3;
    reset();
    assert(queued == 1 && delivered == 1 && rebooted && now == 996);
    enabled = stalled = true; rebooted = false;
    reset();
    assert(queued == 2 && delivered == 1 && rebooted);
    enabled = new_session = true; rebooted = false;
    reset();
    assert(queued == 2 && rebooted);
    enabled = true; success = rebooted = new_session = false;
    reset();
    assert(enabled && !rebooted && queued == 2);
}
"""

ESP32_STORAGE_HARNESS = r"""
#include <cassert>
#define ESP32 1
using esp_err_t = int;
constexpr esp_err_t ESP_OK = 0;
static bool filesystem_ok;
static esp_err_t nvs_result;
static unsigned nvs_erases;
static esp_err_t nvs_flash_erase() { ++nvs_erases; return nvs_result; }
namespace fs {
struct SPIFFSFS { bool format() { return filesystem_ok; } };
}
struct DataStore {
    fs::SPIFFSFS filesystem, *_fs = &filesystem;
    struct { void clear() {} } _advert_write;
    int _contact_recovery = 0;
    bool _identity_creation_blocked = false, _prefs_load_incomplete = false,
        _channel_load_incomplete = false, _contact_write_requested = false,
        _uncached_contact_load_incomplete = false;
    void *_prefs_recovery_source = nullptr, *_channel_recovery_source = nullptr;
    bool formatFileSystem();
};
@FORMAT@
int main() {
    DataStore store;
    store._contact_recovery = 1;
    assert(!store.formatFileSystem() && nvs_erases == 0);
    assert(store._contact_recovery == 1);
    filesystem_ok = true;
    nvs_result = 1;
    assert(!store.formatFileSystem() && nvs_erases == 1);
    assert(store._contact_recovery == 1);
    nvs_result = ESP_OK;
    assert(store.formatFileSystem() && nvs_erases == 2);
    assert(store._contact_recovery == 0);
}
"""


class CompanionFactoryResetTest(unittest.TestCase):
    def test_reply_drains_before_reboot(self):
        source = Path(__file__).resolve().parents[1] / "examples/companion_radio/MyMesh.cpp"
        branch = extract_braced(source.read_text(encoding="ascii"), "} else if (cmd_frame[0] == CMD_FACTORY_RESET")
        compiler = os.environ.get("CXX") or shutil.which("g++") or shutil.which("clang++")
        self.assertIsNotNone(compiler, "host C++ compiler required")
        with tempfile.TemporaryDirectory() as folder:
            code = Path(folder) / "reset.cpp"
            binary = Path(folder) / "reset"
            code.write_text(HARNESS.replace("@RESET@", branch.replace("} else if", "if", 1)))
            subprocess.run([compiler, "-std=c++17", "-Wall", "-Wextra", "-Werror", str(code), "-o", str(binary)],
                           check=True, timeout=30)
            subprocess.run([str(binary)], check=True, timeout=10)

    def test_esp32_preserves_nvs_after_format_failure_and_clears_state_after_success(self):
        source = Path(__file__).resolve().parents[1] / "examples/companion_radio/DataStore.cpp"
        body = extract_braced(source.read_text(encoding="ascii"), "bool DataStore::formatFileSystem()")
        compiler = os.environ.get("CXX") or shutil.which("g++") or shutil.which("clang++")
        self.assertIsNotNone(compiler, "host C++ compiler required")
        with tempfile.TemporaryDirectory() as folder:
            code = Path(folder) / "storage.cpp"
            binary = Path(folder) / "storage"
            code.write_text(ESP32_STORAGE_HARNESS.replace("@FORMAT@", body))
            subprocess.run([compiler, "-std=c++17", "-Wall", "-Wextra", "-Werror", str(code), "-o", str(binary)],
                           check=True, timeout=30)
            subprocess.run([str(binary)], check=True, timeout=10)


if __name__ == "__main__":
    unittest.main()
