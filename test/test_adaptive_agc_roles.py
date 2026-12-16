"""Exercise the shared primary AGC cadence across roles and power mode changes."""
from pathlib import Path
import os
import subprocess
import tempfile
import unittest

from test_radio_receive_contract import method

ROOT = Path(__file__).resolve().parents[1]


class AdaptiveAGCRoleTests(unittest.TestCase):
    def test_primary_cadence_is_independent_of_power_preferences(self):
        default = method((ROOT / "src/Dispatcher.h").read_text(), "virtual bool useAdaptiveAGC() const")
        for role, header in (
            ("companion", "examples/companion_radio/MyMesh.h"),
            ("repeater", "examples/simple_repeater/MyMesh.h"),
            ("room", "examples/simple_room_server/MyMesh.h"),
            ("sensor", "examples/simple_sensor/SensorMesh.h"),
        ):
            with self.subTest(role=role), tempfile.TemporaryDirectory(prefix="meshcore-agc-role-") as tmp:
                header_text = (ROOT / header).read_text()
                gate = method(header_text, "bool useAdaptiveAGC() const") if "useAdaptiveAGC(" in header_text else ""
                source = r'''
#include <helpers/AGCResetScheduler.h>
#include <cassert>
#include <cstdint>
#include <initializer_list>
struct Base { @DEFAULT@ };
struct Role : Base {
  struct { uint8_t powersaving_enabled = 0, rx_powersaving_enabled = 0; } _prefs;
  @GATE@
};
int main() {
  Role role;
  for (uint8_t rxps : {0, 1}) {
    mesh::AGCResetScheduler timer;
    uint32_t now = 0;
    for (uint8_t power : {0, 1, 2, 0}) {
      role._prefs.powersaving_enabled = power;
      role._prefs.rx_powersaving_enabled = rxps;
      assert(role.useAdaptiveAGC());
      timer.configure(now, 16000, role.useAdaptiveAGC(), 0);
      assert(timer.interval() == (now < 32000 ? 16000U : 32000U));
      timer.noteTransmit(now + 1000);
      now += timer.interval();
      assert(timer.due(now));
      timer.noteAttempt(now);
    }
    assert(timer.interval() == 60000);
    timer.configure(now, 16000, role.useAdaptiveAGC(), 1);
    assert(timer.interval() == 16000);
    timer.configure(now, 0, role.useAdaptiveAGC(), 1);
    assert(!timer.due(now + 60000));
  }
}
'''
                cpp, binary = Path(tmp) / "test.cpp", Path(tmp) / "test"
                cpp.write_text(source.replace("@DEFAULT@", default).replace("@GATE@", gate), encoding="ascii")
                result = subprocess.run([
                    os.environ.get("CXX", "c++"), "-std=c++17", "-Wall", "-Wextra", "-Werror",
                    "-I", str(ROOT / "src"),
                    str(cpp), "-o", str(binary),
                ], capture_output=True, text=True, timeout=60)
                self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
                result = subprocess.run([str(binary)], capture_output=True, text=True, timeout=10)
                self.assertEqual(result.returncode, 0, result.stdout + result.stderr)


if __name__ == "__main__":
    unittest.main()
