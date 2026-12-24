"""Run the application-mode DFU protocol with real Nordic S140 event layouts."""
import os
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]


class DirectDfuTest(unittest.TestCase):
    def test_s140_buttonless_service(self):
        core = Path(os.environ.get("PLATFORMIO_CORE_DIR", Path.home() / ".platformio"))
        sdk = next((core / "packages").glob(
            "framework-arduinoadafruitnrf52*/cores/nRF5/nordic/softdevice/s140_nrf52_7.3.0_API/include"
        ), None)
        if sdk is None:
            if os.environ.get("MESH_REQUIRE_S140"):
                self.fail("Missing S140 headers after nRF52 firmware build")
            self.skipTest("PlatformIO S140 headers unavailable")
        src = (ROOT / "src/helpers/nrf52/SoftDeviceDfu.h").read_text()
        # Keep the production state, GAP operations and dispatcher. Substitute
        # only the hardware startup, FreeRTOS lock/wakeup and final reset.
        state = src[src.index("static std::atomic<bool> ready"):src.index("struct Guard")]
        events = src[src.index("static bool advertise("):src.index("// One wake-driven task")]
        control = src[src.index("static bool start("):src.index("static void shutdown(")]
        fixture = (ROOT / "test/fixtures/nrf52_direct_dfu.cpp").read_text()
        with tempfile.TemporaryDirectory() as work:
            (Path(work) / "nrf.h").write_text("#define __STATIC_INLINE static inline")
            source = Path(work) / "direct.cpp"
            exe = Path(work) / "direct"
            source.write_text(fixture.replace("@STATE@", state).replace("@SESSION@", events + control))
            fixtures = ROOT / "test/fixtures"
            for case in (source, fixtures / "nrf52_companion_gatt.cpp", fixtures / "nrf52_companion_bonds.cpp"):
                subprocess.run(["g++", "-std=c++17", "-Wall", "-Werror", "-O2",
                                "-DSVCALL_AS_NORMAL_FUNCTION", "-I", work, "-I", str(ROOT / "src"),
                                "-I", str(fixtures / "companion_bonds"), "-isystem", str(sdk),
                                str(case), "-o", str(exe)], check=True)
                subprocess.run([str(exe)], check=True, timeout=10)


if __name__ == "__main__":
    unittest.main()
