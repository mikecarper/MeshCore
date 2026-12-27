"""Run the actual tracker store against the same LittleFS v1 as the nRF52 core."""
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
OTA = ROOT / "src/helpers/ota"
LFS = (Path(os.getenv("PLATFORMIO_CORE_DIR", Path.home() / ".platformio")) /
       "packages/framework-arduinoadafruitnrf52/libraries/Adafruit_LittleFS/src/littlefs")


class TrackerStage(unittest.TestCase):
    def test_tracker_files(self):
        if not (LFS / "lfs.c").exists():
            self.skipTest("requires PlatformIO Adafruit nRF52 core")
        with tempfile.TemporaryDirectory() as d:
            work = Path(d)
            # Substitute the NOR peripheral and capability scan only.
            shutil.copy(OTA / "OtaTrackerStage.cpp", work)
            (work / "Adafruit_LittleFS.h").write_text('#include "lfs.h"\n')
            (work / "CompanionNorFlash.h").write_text('#include "mock_tracker_nor.h"\n')
            (work / "OtaBlInfo.h").write_text("""
struct AppCaps { bool present; };
static int ota_bootloader_ram_caps() { return 1; }
static bool ota_bootloader_supports_hybrid(int) { return true; }
static AppCaps ota_bootloader_app_caps() { return {true}; }
static const char marker[] = MOTA_TRACKER_STAGE_MARKER;
#define MOTA_NRF52_BL_START ((uintptr_t)marker)
#define MOTA_NRF52_BL_END ((uintptr_t)marker+8)
""")
            for source in ("lfs", "lfs_util"):
                subprocess.run(["cc", "-O2",
                                "-c", LFS / (source + ".c")], cwd=work, check=True)
            for board in ("MESH_TRACKER_X1", "T1000_E"):
                with self.subTest(board=board):
                    subprocess.run(["c++", "-no-pie", "-std=c++11", "-O2", "-Wall", "-Wextra", "-Werror",
                                    "-DNRF52_PLATFORM", "-DOTA_FLASH_STORE", "-DOTA_HYBRID_RAM_STORE",
                                    "-DOTA_SETTINGS_SPILL", "-D" + board, "-I", work, "-I", OTA, "-I", LFS,
                                    "-I", ROOT / "test/fixtures",
                                    ROOT / "test/fixtures/tracker_ota_littlefs.cpp",
                                    "lfs.o", "lfs_util.o", "-o", "check"], cwd=work, check=True)
                    subprocess.run([work / "check"], cwd=work, check=True)


if __name__ == "__main__":
    unittest.main()
