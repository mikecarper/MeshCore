"""Exercise application firmware slots using the board SDK's actual LittleFS v1."""
import os
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
FIXTURES = ROOT / "test/fixtures/x1_slot_files"
OTA = ROOT / "src/helpers/ota"


class X1BootFilesTest(unittest.TestCase):
    def test_filesystem_reservation_and_switches(self):
        packages = Path(os.environ.get("PLATFORMIO_PACKAGES_DIR",
                            Path(os.environ.get("PLATFORMIO_CORE_DIR", Path.home() / ".platformio")) / "packages"))
        lfs = packages / "framework-arduinoadafruitnrf52/libraries/Adafruit_LittleFS/src/littlefs"
        self.assertTrue((lfs / "lfs.c").is_file(), "install the project's nRF52 PlatformIO SDK first")
        with tempfile.TemporaryDirectory() as path:
            tmp = Path(path)
            for name in ("lfs", "lfs_util"):
                subprocess.run(["cc", "-std=c99", "-O1", "-DLFS_NO_ASSERT", "-I", str(lfs),
                                "-c", str(lfs / (name + ".c")), "-o", str(tmp / (name + ".o"))], check=True)
            for source in (OTA / "tinydeflate/deflate.c", OTA / "tinf/tinflate.c"):
                subprocess.run(["cc", "-std=c99", "-O1", "-DMESHCORE_TINF_IMPLEMENTATION=1", "-DMOTA_X1_LFS_SLOTS=1", "-c", str(source),
                                "-o", str(tmp / (source.stem + ".o"))], check=True)
            exe = tmp / "x1-slots"
            build = ["c++", "-std=c++17", "-Wall", "-Wextra", "-Werror", "-O1",
                            "-DMOTA_X1_LFS_SLOTS=1", "-DMOTA_BOOT_SLOTS_SUPPORTED=1", "-DMESHCORE_WHOLE_BANKS=1",
                            "-DCOMPANION_RADIO_FULL=1",
                            "-DMOTA_NRF52_TEST_APP_BASE=0x27000", "-DMOTA_NRF52_TEST_LAYOUT_STAGE_CEILING=0xED000",
                            "-I", str(FIXTURES), "-I", str(lfs),
                            "-I", str(ROOT / "test/mocks"), "-I", str(ROOT / "src"), "-I", str(OTA),
                            str(OTA / "OtaStoreX1Slots.cpp"), str(FIXTURES / "test.cpp"),
                            str(tmp / "lfs.o"), str(tmp / "lfs_util.o"), str(tmp / "deflate.o"), str(tmp / "tinflate.o"),
                            "-lz", "-o", str(exe)]
            subprocess.run(build, check=True)
            subprocess.run([str(exe)], check=True)
            subprocess.run(build + ["-DMOTA_CUSTOM_LFS_SLOTS=1"], check=True)
            for mib in (2, 4, 8):
                with self.subTest(mib=mib):
                    subprocess.run([str(exe)], check=True, env=dict(os.environ, MESH_TEST_MIB=str(mib)))


if __name__ == "__main__":
    unittest.main()
