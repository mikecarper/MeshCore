"""Exercise the Companion clock across two millis rollovers without rendering."""
import os
from pathlib import Path
import subprocess
import tempfile
import unittest

from test_replay_reset_integration import extract_braced

ROOT = Path(__file__).resolve().parents[1]


class CompanionUptimeTest(unittest.TestCase):
    def test_sleeping_display_and_stats_share_uptime(self):
        source = (ROOT / "examples/companion_radio/MyMesh.cpp").read_text()
        header = (ROOT / "examples/companion_radio/MyMesh.h").read_text()
        # Include startup work before the clock sample, including optional FHSS restore.
        loop = source.split("void MyMesh::loop() {", 1)[1]
        loop = loop[:loop.index(";", loop.index("_uptime_millis +=")) + 1]
        getter = extract_braced(header, "uint64_t getUptimeMillis() const")
        code = r'''
#include <cassert>
#include <cstdint>
struct Clock {
  uint32_t now = 0;
  uint32_t getMillis() { return now; }
};
struct MyMesh {
  Clock clock, *_ms = &clock;
  uint64_t _uptime_millis = 0;
  @GETTER@
  void loop() { @LOOP@ }
};
int main() {
  MyMesh node;
  assert(!node.getUptimeMillis());
  uint64_t elapsed = 42;
  for (unsigned i = 0; i < 100; ++i, elapsed += 90000000) {
    node.clock.now = uint32_t(elapsed);
    node.loop();
    node.loop();
    assert(node.getUptimeMillis() == elapsed);
  }
  assert(node.getUptimeMillis() > 2ULL * UINT32_MAX);
}
'''.replace("@GETTER@", getter).replace("@LOOP@", loop)
        with tempfile.TemporaryDirectory() as directory:
            exe = Path(directory) / "uptime"
            subprocess.run([os.environ.get("CXX", "g++"), "-std=c++17", "-Wall", "-Werror",
                            "-x", "c++", "-", "-o", str(exe)], input=code, text=True, check=True)
            subprocess.run([str(exe)], check=True)
        self.assertIn("uptime_secs = uint32_t(getUptimeMillis() / 1000)", source)
        for path in ("examples/companion_radio/ui-new", "src/helpers/ui/companion-new"):
            ui = (ROOT / path / "UITask.cpp").read_text()
            self.assertIn("the_mesh.getUptimeMillis()", ui)
            self.assertNotIn("_uptime_last_millis", ui)


if __name__ == "__main__":
    unittest.main()
