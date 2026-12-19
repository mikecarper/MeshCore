#!/usr/bin/env python3
"""Exercise the Full overlay, real linker reserve, and sensor allocation failure."""

from pathlib import Path
import json
import re
import subprocess
import tempfile
import unittest

from test_upstream_observer_recipes import Recipes

ROOT = Path(__file__).resolve().parents[1]


def method(text, signature):
    start = text.index(signature)
    end = text.index("{", start) + 1
    depth = 1
    while depth:
        depth += (text[end] == "{") - (text[end] == "}")
        end += 1
    return text[start:end]


def full_flags(target):
    recipes = Recipes()
    candidates = (target, target.replace("companion_radio_full", "companion_radio_ble"),
                  target.replace("companion_radio_full", "companion_radio_usb"))
    base = next(name for name in candidates if recipes.config.has_section("env:" + name))
    section = "env:" + base
    board = recipes.value(section, "board")
    options = [["board", board], *[
        [key, recipes.value(section, key).splitlines()]
        for key in ("build_flags", "build_src_filter", "extra_scripts")]]
    result = subprocess.run([
        "bash", "-c", r'''
source build.sh
IFS= read -r PIO_CONFIG_JSON
PIO_ENV_PLATFORM_BY_NAME["$1"]=NRF52_PLATFORM
PIO_ENV_BOARD_BY_NAME["$1"]="$3"
PIO_ENV_BUILD_BASE_BY_NAME["$1"]="$2"
apply_companion_radio_full_profile "$1" "$2"
printf '%s\n%s\n' "$PLATFORMIO_BUILD_FLAGS" "$PLATFORMIO_BUILD_UNFLAGS"
''', "test", target, base, board], input=json.dumps([[section, options]]) + "\n",
        cwd=ROOT, text=True, capture_output=True, check=True)
    return result.stdout


class T096FullMemoryTest(unittest.TestCase):
    def test_compact_full_recipes_keep_both_transports_and_target_names(self):
        for target in ("Heltec_t096_companion_radio_full_femon",
                       "Heltec_t096_companion_radio_full_femoff", "R1Neo_companion_radio_full"):
            with self.subTest(target=target):
                flags = full_flags(target).splitlines()[0]
                for feature in ("MESH_CLI_SHARE_REPLY_COPIES", "MESH_CLI_SHARE_MEMORY_OPERATIONS",
                                "OTA_TARGET_NAME_FINGERPRINTS", "ED25519_COMPACT_FIELD",
                                "COMPANION_FEATURE_BLE_MOTA_SOURCE", "COMPANION_FEATURE_USB_MOTA_SOURCE"):
                    self.assertIn("-D" + feature + "=1", flags)
                self.assertNotIn("-DMESH_OTA_LOCAL_TARGET_NAME_ONLY", flags)
                self.assertIn("-DOFFLINE_QUEUE_SIZE=256", flags)

    def test_t096_full_overlay_preserves_features_and_reserves_heap(self):
        for suffix in ("femon", "femoff"):
            with self.subTest(suffix=suffix):
                flags = full_flags("Heltec_t096_companion_radio_full_" + suffix)
                self.assertIn("-fno-tree-pre", flags)
                self.assertIn("-fno-code-hoisting", flags)
                self.assertIn("-DOFFLINE_QUEUE_SIZE=256", flags.splitlines()[0])
                self.assertNotIn("-DOFFLINE_QUEUE_SIZE=128", flags.splitlines()[0])
                self.assertIn("-DOTA_SHARED_COMPANION_QUEUE=1", flags)
                self.assertIn("--defsym=__mesh_nrf52_min_heap_size=73728", flags)
                for feature in ("ENABLE_USB_INTERFACE", "OTA_SEEDER_ONLY",
                                "COMPANION_FEATURE_BLE_MOTA_SOURCE",
                                "COMPANION_FEATURE_USB_MOTA_SOURCE",
                                "COMPANION_FEATURE_DEDICATED_USB_LOGGING"):
                    self.assertIn("-D" + feature + "=1", flags)
                self.assertNotIn("-DMAX_CONTACTS", flags)
                self.assertNotIn("-DMAX_GROUP_CHANNELS", flags)
                self.assertIn("-DCFG_TUD_CDC=2", flags)
                self.assertIn("-DMESH_DUAL_CDC_LOGGING=1", flags)

    def test_single_stream_profiles_keep_ota_sources_without_dual_cdc(self):
        for target in ("t1000e_companion_radio_full", "wio_wm1110_companion_radio_full"):
            with self.subTest(target=target):
                flags = full_flags(target)
                for feature in ("COMPANION_FEATURE_BLE_MOTA_SOURCE", "COMPANION_FEATURE_USB_MOTA_SOURCE"):
                    self.assertIn("-D" + feature + "=1", flags)
                for option in ("COMPANION_FEATURE_DEDICATED_USB_LOGGING=1",
                               "CFG_TUD_CDC=2", "MESH_DUAL_CDC_LOGGING=1"):
                    self.assertNotIn("-D" + option, flags)

    def test_all_nrf52_full_profiles_share_without_changing_legacy(self):
        for target in ("RAK_4631_companion_radio_full", "WioTrackerL1Eink_companion_radio_full",
                       "Heltec_t114_companion_radio_full", "RAK_3401_companion_radio_full"):
            with self.subTest(target=target):
                flags = full_flags(target)
                self.assertIn("-DOTA_SHARED_COMPANION_QUEUE=1", flags)
                self.assertIn("-DOFFLINE_QUEUE_SIZE=256", flags.splitlines()[0])
        flags = full_flags("Heltec_t096_companion_radio_ble_femon")
        self.assertNotIn("-DOTA_SHARED_COMPANION_QUEUE", flags)
        self.assertNotIn("__mesh_nrf52_min_heap_size", flags)

    def test_t1_full_uses_the_compact_canvas_and_keeps_the_full_queue(self):
        flags = full_flags("Heltec_t1_companion_radio_full")
        self.assertIn("-DST7735_BUFFER_COLOR_DEPTH=8", flags.splitlines()[0])
        self.assertIn("-DOFFLINE_QUEUE_SIZE=256", flags.splitlines()[0])
        self.assertIn("-DONE_KEY_DM_COMPACT_HELD=1", flags.splitlines()[0])
        self.assertNotIn("-DMAX_CONTACTS", flags)
        self.assertNotIn("-DMAX_GROUP_CHANNELS", flags)

    def test_real_linker_rejects_release_heap_and_enforces_boundary(self):
        flags = full_flags("Heltec_t096_companion_radio_full_femon")
        reserve = int(re.search(r"__mesh_nrf52_min_heap_size=(\d+)", flags)[1])
        self.assertIn('INCLUDE "boards/nrf52_heap_reserve.ld"',
                      (ROOT / "boards/nrf52840_s140_v6_extrafs.ld").read_text())
        with tempfile.TemporaryDirectory(prefix="meshcore-heap-") as temp:
            obj = Path(temp) / "empty.o"
            subprocess.run(["cc", "-x", "c", "-c", "-", "-o", str(obj)],
                           input="int linked_fixture;", text=True, check=True)
            # Released 26303793 leaves 54,724 bytes between the real heap
            # symbols. Static RAM fitting alone previously admitted it.
            for size, minimum, accepted in (
                (54724, reserve, False), (reserve - 1, reserve, False),
                (reserve, reserve, True), (reserve + 16384, reserve, True),
                (-1, reserve, False), (1024, None, True),
            ):
                with self.subTest(size=size, minimum=minimum):
                    command = ["ld", "-r", str(obj), "-o", str(Path(temp) / "linked.o"),
                               "-T", str(ROOT / "boards/nrf52_heap_reserve.ld"),
                               "--defsym=__HeapBase=0x20006008",
                               f"--defsym=__HeapLimit={0x20006008 + size}"]
                    if minimum is not None:
                        command += [f"--defsym=__mesh_nrf52_min_heap_size={minimum}"]
                    result = subprocess.run(command, text=True, capture_output=True)
                    self.assertEqual(result.returncode == 0, accepted, result.stderr)
                    if not accepted:
                        self.assertIn("nRF52", result.stderr)

    def test_sensor_page_survives_failed_cayenne_allocation(self):
        refresh = method((ROOT / "examples/companion_radio/ui-new/UITask.cpp").read_text(),
                         "void refresh_sensors()")
        harness = r'''
#include <cassert>
#include <cstdint>
#include <stdexcept>
#define AUTO_OFF_MILLIS 15000
#define UI_RECENT_LIST_SIZE 3
#define TELEM_CHANNEL_SELF 0
uint32_t now = 100;
uint32_t millis() { return now; }
struct Display {
  bool eink = false;
  bool isEink() const { return eink; }
} display;
struct Lpp {
  uint8_t storage[8];
  bool allocated = false;
  uint8_t size = 0;
  uint8_t* getBuffer() { return allocated ? storage : nullptr; }
  void reset() { size = 0; }
  uint8_t getSize() { return size; }
  void addVoltage(int, float) {
    if (!getBuffer()) throw std::runtime_error("sensor menu NULL write");
    size = 4;
  }
};
struct LPPReader {
  bool pending;
  LPPReader(uint8_t* buf, int size) : pending(buf && size) {}
  bool readHeader(uint8_t&, uint8_t&) { bool p = pending; pending = false; return p; }
  void skipData(uint8_t) {}
};
struct Board { int getBattMilliVolts() { return 4000; } } board;
struct Sensors { int calls = 0; void querySensors(int, Lpp&) { ++calls; } } sensors;
struct Home {
  Lpp sensors_lpp;
  int sensors_nb = 5, sensors_scroll_offset = 4;
  uint32_t last_sensors_refresh = 0;
  bool sensors_scroll = true;
  @REFRESH@
};
int main() {
  for (unsigned mode = 0; mode < 2; ++mode) {
    display.eink = mode != 0;
    const uint32_t interval = display.eink ? 60000 : 5000;
    sensors.calls = 0;
    now = 100;
    Home home;
    home.refresh_sensors();
    assert(home.sensors_nb == 0 && !home.sensors_scroll);
    assert(home.sensors_scroll_offset == 0 && sensors.calls == 0);
    home.sensors_lpp.allocated = true;
    home.refresh_sensors();
    assert(home.sensors_nb == 1 && sensors.calls == 1);
    assert(home.last_sensors_refresh == now);
    now += interval - 1;
    home.refresh_sensors();
    assert(sensors.calls == 1);
    ++now;
    home.refresh_sensors();
    assert(sensors.calls == 2 && home.last_sensors_refresh == now);
    // Empty data forces a refresh before either display's interval expires.
    home.sensors_lpp.size = 0;
    home.refresh_sensors();
    assert(sensors.calls == 3);
    // The same interval boundaries remain valid across millis() wraparound.
    home.last_sensors_refresh = UINT32_MAX - 100;
    now = interval - 102;
    home.refresh_sensors();
    assert(sensors.calls == 3);
    ++now;
    home.refresh_sensors();
    assert(sensors.calls == 4 && home.last_sensors_refresh == now);
  }
}
'''.replace("@REFRESH@", refresh)
        with tempfile.TemporaryDirectory(prefix="meshcore-sensor-oom-") as temp:
            binary = Path(temp) / "menu"
            built = subprocess.run(["c++", "-std=c++17", "-x", "c++", "-",
                                    "-o", str(binary)], input=harness,
                                   text=True, capture_output=True)
            self.assertEqual(built.returncode, 0, built.stderr)
            result = subprocess.run([str(binary)], text=True, capture_output=True)
            self.assertEqual(result.returncode, 0, result.stderr)

    def test_shared_queue_preserves_fifo_across_wrap_and_workspace_reuse(self):
        harness = r'''
#include <helpers/BorrowableFrameBuffer.h>
#include <cassert>
#include <cstdint>
#include <deque>
#include <cstring>
struct Frame { uint8_t len; uint8_t buf[176]; };
struct Workspace {
  static int alive;
  uint32_t words[4906]; // matches the roughly 19 KiB embedded mOTA context
  Workspace() { ++alive; memset(words, 0xA5, sizeof words); }
  ~Workspace() { --alive; memset(words, 0x5A, sizeof words); }
};
int Workspace::alive = 0;
using Buffer = mesh::BorrowableFrameBuffer<Frame, 256, 128, Workspace>;
int main() {
  Buffer buffer;
  int head = 0, count = 0;
  unsigned sequence = 0;
  std::deque<unsigned> expected;
  auto add = [&]() {
    assert(count < int(buffer.capacity()));
    Frame& frame = buffer.at((head + count) % buffer.capacity());
    frame.len = 176;
    memset(frame.buf, sequence % 251, sizeof frame.buf);
    memcpy(frame.buf, &sequence, sizeof sequence);
    expected.push_back(sequence++);
    ++count;
  };
  auto pop = [&]() {
    assert(count > 0);
    const Frame& frame = buffer.at(head);
    unsigned id;
    memcpy(&id, frame.buf, sizeof id);
    assert(frame.len == 176 && id == expected.front());
    for (unsigned i = sizeof id; i < sizeof frame.buf; ++i)
      assert(frame.buf[i] == id % 251);
    expected.pop_front();
    --count;
    head = count ? (head + 1) % buffer.capacity() : 0;
  };
  for (int cycle = 0; cycle < 300; ++cycle) {
    while (count < 256) add();
    // A full queue refuses the loan without dropping or reordering messages.
    int previous_head = head;
    assert(!buffer.acquire(count, head));
    assert(count == 256 && head == previous_head && Workspace::alive == 0);
    while (count > 129) pop();
    assert(!buffer.acquire(count, head));
    pop();
    // Exercise every possible wrapped head at the exact 128-frame boundary.
    for (int i = 0; i < cycle % 256; ++i) { pop(); add(); }
    Workspace* workspace = buffer.acquire(count, head);
    assert(workspace && head == 0 && buffer.capacity() == 128);
    assert(Workspace::alive == 1 && buffer.acquire(count, head) == workspace);
    for (auto& word : workspace->words) word = 0xC0DEC0DE;
    for (int i = 0; i < cycle % 128; ++i) { pop(); add(); }
    buffer.release(head);
    assert(head == 0 && buffer.capacity() == 256 && Workspace::alive == 0);
    buffer.release(head); // repeated stop is harmless
    while (count < 256) add();
    while (count) pop();
  }
  assert(expected.empty());
  assert(buffer.acquire(count, head)); // empty queue / destructor while borrowed
}
'''
        with tempfile.TemporaryDirectory(prefix="meshcore-shared-queue-") as temp:
            binary = Path(temp) / "shared_queue"
            built = subprocess.run([
                "c++", "-std=c++11", "-fsanitize=address,undefined", "-g",
                "-I", str(ROOT / "src"), "-x", "c++", "-", "-o", str(binary),
            ], input=harness, text=True, capture_output=True)
            self.assertEqual(built.returncode, 0, built.stderr)
            result = subprocess.run([str(binary)], text=True, capture_output=True)
            self.assertEqual(result.returncode, 0, result.stderr)


if __name__ == "__main__":
    unittest.main()
