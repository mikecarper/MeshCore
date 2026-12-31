"""Exercise internal nRF52 defrag against the pinned Adafruit LittleFS v1 code."""
import os
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
LFS = Path(os.environ.get("PLATFORMIO_CORE_DIR", Path.home() / ".platformio")) / (
    "packages/framework-arduinoadafruitnrf52/libraries/Adafruit_LittleFS/src/littlefs")


class DefragTest(unittest.TestCase):
    def test_internal_receiver_selection(self):
        flags = {"NRF52_PLATFORM", "ENABLE_OTA", "OTA_FLASH_STORE",
                 "OTA_HYBRID_RAM_STORE", "OTA_SETTINGS_SPILL"}
        cases = [(flags, True), (flags | {"MESH_GP37_STANDARD_PACK"}, True),
                 (flags | {"OTA_SEEDER_ONLY"}, False),
                 (flags | {"OTA_SD_STORE"}, False),
                 (flags | {"OTA_QSPI_STORE"}, False),
                 (flags | {"OTA_QSPI_STORE", "OTA_RAK_AUTO_STORE", "OTA_SD_STORE"}, True),
                 (flags | {"OTA_TOWER_AUTO_STORE", "OTA_SD_STORE"}, True)]
        cases.extend((flags - {flag}, False) for flag in flags)
        for defined, enabled in cases:
            with self.subTest(defines=sorted(defined)):
                source = ('#include <helpers/ota/OtaSettingsDefrag.h>\n'
                          f'static_assert(MOTA_SETTINGS_DEFRAG == {int(enabled)});\n')
                subprocess.run([os.environ.get("CXX", "g++"), "-std=c++17", "-Isrc",
                                *("-D" + name for name in sorted(defined)),
                                "-x", "c++", "-fsyntax-only", "-"],
                               cwd=ROOT, input=source, text=True, check=True)

    @unittest.skipUnless((LFS / "lfs.c").exists(), "install the Adafruit nRF52 framework")
    def test_compaction_and_recovery(self):
        with tempfile.TemporaryDirectory() as tmp:
            exe = Path(tmp) / "defrag"
            objects = []
            for name in ("lfs", "lfs_util"):
                obj = str(exe) + name + ".o"
                subprocess.run(["cc", "-std=c11",
                                "-c", LFS / (name + ".c"), "-o", obj], check=True)
                objects.append(obj)
            subprocess.run([os.environ.get("CXX", "g++"), "-std=c++17", "-Wall", "-Werror",
                            "-Isrc", "-Itest/mocks", "-I" + str(LFS),
                            "test/fixtures/sd06_defrag.cpp", *objects, "-o", exe], cwd=ROOT, check=True)
            subprocess.run([exe], check=True, timeout=20)
