"""Run the firmware retry schedule and reboot persistence against a fake clock."""
import importlib.util
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
SPEC = importlib.util.spec_from_file_location("pin_gate", ROOT / "scripts/ble_pairing_backoff.py")
PATCH = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(PATCH)


class PinBackoffTest(unittest.TestCase):
    def test_reject_unrecognized_sdk(self):
        for patch in (PATCH.bluefruit, PATCH.nimble):
            with self.assertRaises(RuntimeError):
                patch("changed vendor source")

    def test_schedule_rollover_and_restart(self):
        compiler = shutil.which("g++") or shutil.which("clang++")
        if not compiler:
            self.skipTest("C++ compiler unavailable")
        with tempfile.TemporaryDirectory() as work:
            root = Path(work)
            for file in ("BlePinBackoff.h", "BlePinBackoffSettings.h"):
                shutil.copy(ROOT / "src/helpers" / file, root / file)
            (root / "CheckedSettingsFile.h").write_text(r"""
#include <cassert>
#include <cstring>
struct FILESYSTEM {
  unsigned writes = 0;
  bool offline = false;
  uint8_t bytes[2] = {};
};
namespace mesh {
struct AtomicFileWriter { enum class Outcome { Committed, Failed }; };
namespace storage {
bool readFixedSettingsFile(FILESYSTEM* fs, const char*, uint8_t* data, size_t len) {
  assert(len == 2);
  memcpy(data, fs->bytes, len);
  return fs->writes && !fs->offline;
}
AtomicFileWriter::Outcome writeCheckedSettingsFile(FILESYSTEM* fs, const char*,
                                                   const uint8_t* data, size_t len) {
  assert(len == 2);
  ++fs->writes;
  if (fs->offline) return AtomicFileWriter::Outcome::Failed;
  memcpy(fs->bytes, data, len);
  return AtomicFileWriter::Outcome::Committed;
}
}}
""")
            code = r"""
#define NRF52_PLATFORM 1
#include "BlePinBackoffSettings.h"
using namespace mesh::ble;
int main() {
  auto& gate = pinBackoff();
  FILESYSTEM fs;
  PinBackoffSettings store;
  store.begin(&fs, 0);
  uint32_t now = UINT32_MAX - 900;
  for (uint8_t reason : {1, 2, 3, 5, 6, 7, 8, 9, 10, 12}) gate.rejected(reason, now);
  assert(gate.failures() == 0);
  for (unsigned i = 1; i <= 85; ++i) {
    assert(!gate.blocked(now));
    gate.rejected(i % 2 ? 4 : 11, now);
    store.service(now);
    const unsigned expected = i <= 20 ? 0 : i <= 50 ? (i-20)*2000 :
                              i <= 79 ? 60000 + (i-50)*60000 : 1800000;
    assert(gate.failures() == (i < 79 ? i : 79));
    if (expected) {
      assert(gate.blocked(now));
      gate.rejected(4, now + expected - 1);
      assert(gate.blocked(now + expected - 1));
    }
    now += expected;
    assert(!gate.blocked(now));
  }
  assert(fs.writes == 79); // Capped retries never rewrite the same level.
  gate.paired(); // Simulate lost RAM, then boot with an unrelated uptime.
  PinBackoffSettings boot;
  boot.begin(&fs, 77);
  assert(gate.failures() == 79 && gate.blocked(1800076));
  assert(!gate.blocked(1800077));
  gate.paired();
  boot.service(1800077);
  assert(fs.writes == 80);
  gate.rejected(4, 1800078);
  // A power cut before service() leaves the previous committed level.
  PinBackoffSettings again;
  again.begin(&fs, 1);
  assert(gate.failures() == 0);
  gate.rejected(4, 3);
  fs.offline = true;
  again.service(3);
  again.service(500);
  assert(fs.writes == 81 && gate.failures() == 1);
  fs.offline = false;
  again.service(30003);
  assert(fs.writes == 82 && fs.bytes[0] == 1);
  fs.bytes[0] = 79; // Corrupt record cannot create a permanent lockout.
  gate.paired();
  PinBackoffSettings corrupt;
  corrupt.begin(&fs, 0);
  assert(!gate.blocked(0));
}
"""
            source = root / "test.cpp"
            source.write_text("#include <initializer_list>\n" + code)
            binary = root / "test"
            subprocess.run([compiler, "-std=c++11", "-Wall", "-Werror", str(source),
                            "-o", str(binary)], check=True)
            subprocess.run([str(binary)], check=True)
