"""Exercise the constrained Full builds' storage lifetimes with the real C++ classes."""

import os
from pathlib import Path
import subprocess
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[1]
FIXTURES = ROOT / "test/fixtures/esp32_fhss_memory"


class Esp32FhssMemoryTest(unittest.TestCase):
    def run_fixture(self, fixture, flags, *sources):
        with tempfile.TemporaryDirectory() as tmp:
            binary = Path(tmp) / "check"
            (Path(tmp) / "sdkconfig.h").write_text("#define CONFIG_IDF_TARGET_ESP32 1\n")
            subprocess.run([
                os.environ.get("CXX", "g++"), "-std=c++17", "-O1", "-fno-pie", "-no-pie",
                "-fsanitize=address,undefined", "-fno-sanitize-recover=all",
                "-ffunction-sections", "-fdata-sections", "-Wl,--gc-sections",
                "-DESP32_PLATFORM=1", *flags, "-I", tmp, "-I", str(FIXTURES),
                "-Isrc", "-Itest/mocks", str(FIXTURES / fixture), *sources, "-o", str(binary),
            ], cwd=ROOT, check=True, timeout=90)
            subprocess.run([str(binary)], check=True, timeout=10)

    def test_independent_mesh_and_bridge_histories_and_file_format(self):
        for iram in (0, 1):
            with self.subTest(iram=iram):
                self.run_fixture("history.cpp", [
                    "-DARDUINO=1", "-DESP32=1", "-DMESHCORE_EXPANDED_PARTITION_PROFILE=1",
                    "-DWITH_ESPNOW_BRIDGE=1", "-DWITH_UDP_BRIDGE=1",
                    f"-DFLOOD_ADVERT_IRAM_WORD_STORAGE={iram}", f"-DMESH_PACKET_HISTORY_IRAM={iram}",
                ], "src/Packet.cpp", "src/helpers/PacketHistory.cpp")

    def test_queue_loan_pins_active_buffers_and_restores_every_frame(self):
        self.run_fixture("queue.cpp", [
            "-DCOMPANION_RADIO_FULL=1", "-DOTA_SEEDER_ONLY=1", "-DOTA_SHARED_COMPANION_QUEUE=1",
            "-DOTA_QUEUE_SOURCE_BUFFERS=1",
        ], "src/helpers/ota/OtaManager.cpp", "src/helpers/ota/MerkleTree.cpp")


if __name__ == "__main__":
    unittest.main()
