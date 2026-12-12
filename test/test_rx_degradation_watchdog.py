"""Exercise the rate watchdog with a fake clock and the production Dispatcher."""
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]


class RxDegradationTest(unittest.TestCase):
    def test_rate_and_recovery(self):
        compiler = shutil.which("g++") or shutil.which("clang++")
        self.assertIsNotNone(compiler)
        flags = ["-std=c++17", "-DMESH_ENABLE_RADIO_DIRECTION=1"]
        if os.name != "nt":
            flags += ["-fsanitize=address,undefined", "-fno-omit-frame-pointer", "-no-pie"]
        with tempfile.TemporaryDirectory() as tmp:
            exe = Path(tmp) / "rx_degradation.exe"
            subprocess.run([compiler, *flags, "-Itest/mocks", "-Isrc",
                            "src/Dispatcher.cpp", "src/Packet.cpp",
                            "src/helpers/StaticPoolPacketManager.cpp",
                            "test/fixtures/dispatcher/rx_degradation.cpp",
                            "-o", str(exe)], cwd=ROOT, check=True)
            # Packet pools last for the firmware lifetime.
            subprocess.run([str(exe)], check=True,
                           env=dict(os.environ, ASAN_OPTIONS="detect_leaks=0"))


if __name__ == "__main__":
    unittest.main()
