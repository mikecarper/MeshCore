#!/usr/bin/env python3
"""Exercise the device's slot command handler against QSPI/SD media and an internal journal."""

import os
from pathlib import Path
import subprocess
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[1]
OTA = ROOT / "src/helpers/ota"


class DualBootCliTest(unittest.TestCase):
    def test_slot_lifecycle_on_each_storage_configuration(self):
        source = (OTA / "OtaCli.cpp").read_text()
        start = source.index("static bool parse_hex_exact(")
        end = source.index("static bool staged_manifest(", start)
        fixture = (ROOT / "test/fixtures/dual_boot_cli.cpp").read_text()
        configs = (["OTA_QSPI_STORE"], ["OTA_SD_STORE"], ["OTA_SD_STORE", "OTA_TOWER_AUTO_STORE"],
                   ["OTA_QSPI_STORE", "OTA_RAK_AUTO_STORE"], ["OTA_QSPI_STORE", "OTA_SD_STORE",
                   "OTA_RAK_AUTO_STORE", "OTA_RAK15002_SD_STORE"], ["OTA_FLASH_STORE"],
                   ["OTA_SD_STORE", "OTA_SEEDER_ONLY"])
        with tempfile.TemporaryDirectory() as tmp:
            exe = Path(tmp) / ("cli.exe" if os.name == "nt" else "cli")
            for config in configs:
                with self.subTest(config=config):
                    enabled = config != ["OTA_FLASH_STORE"] and "OTA_SEEDER_ONLY" not in config
                    subprocess.run([os.environ.get("CXX", "g++"), "-std=c++11", "-Wall", "-Werror",
                                    "-Wno-unused-function", "-DNRF52_PLATFORM", "-DENABLE_OTA",
                                    "-DEXPECT_SLOTS=" + str(int(enabled)), "-DMOTA_NRF52_TEST_APP_BASE=0x26000",
                                    "-DMOTA_NRF52_TEST_LAYOUT_STAGE_CEILING=0xE0000",
                                    *["-D" + name for name in config],
                                    "-I", str(OTA), "-x", "c++", "-", "-o", str(exe)],
                                   input=fixture.replace("// PRODUCTION", source[start:end]), text=True, check=True)
                    subprocess.run([str(exe)], check=True)


if __name__ == "__main__":
    unittest.main()
