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
    def test_companion_slot_commands_require_a_local_transport(self):
        # Exercise the real Companion prefix and transport checks before general CLI dispatch.
        src = (ROOT / "examples/companion_radio/MyMesh.cpp").read_text()
        start = src.index("  if (command == NULL || reply == NULL)", src.index("bool MyMesh::handleCommand("))
        end = src.index('  if (!strcmp(command, "get usb.raw.max"))', start)
        fixture = ('#include "OtaBootSlot.h"\n#include <cassert>\n'
                   "bool admitted(const char* command, uint32_t sender_timestamp, char* reply) {\n"
                   + src[start:end] + """
    (void)reply_capacity; return false;
}
int main() {
  char reply[160] = {};
  assert(admitted("xy|  ota  boot A 11223344", 1, reply));
  assert(!strcmp(reply, "xy|ERR local transport only"));
  assert(admitted("ota slot save B", 1, reply));
  assert(admitted("ota slots", 1, reply));
  assert(admitted("xy|  set boot.slot B", 1, reply));
  assert(!strcmp(reply, "xy|ERR local transport only"));
  assert(admitted("get boot.slot", 1, reply));
  assert(!admitted("set boot.slot app1", 0, reply));
  assert(!admitted("set boot.slotting app0", 1, reply));
  assert(!admitted("ota boot B 55667788", 0, reply));
  assert(!admitted("ota ls", 1, reply));
}
""")
        with tempfile.TemporaryDirectory() as tmp:
            exe = Path(tmp) / ("cli.exe" if os.name == "nt" else "cli")
            subprocess.run([os.environ.get("CXX", "g++"), "-std=c++11", "-Wall", "-Werror",
                            "-DMOTA_MANUAL_COMPANION_SLOTS", "-DMOTA_NRF52_TEST_APP_BASE=0x26000",
                            "-DMOTA_NRF52_TEST_LAYOUT_STAGE_CEILING=0xD4000", "-I", str(OTA),
                            "-x", "c++", "-", "-o", str(exe)], input=fixture, text=True, check=True)
            subprocess.run([str(exe)], check=True)

    def test_boot_slot_aliases_reach_local_role_transports(self):
        companion = (ROOT / "examples/companion_radio/MyMesh.cpp").read_text()
        local = companion.index("bool MyMesh::handleLocalControlCommand(")
        self.assertIn("mesh::ota::handle_boot_slot_setting(command, board, reply, reply_size, true)",
                      companion[local:companion.index("mesh::esp32::handleBootSlotCommand", local)])
        self.assertIn("handleLocalControlCommand(command, local_reply, sizeof(local_reply))", companion)
        self.assertIn("handleLocalControlCommand(command, reply, sizeof(reply))", companion)
        self.assertIn("handleLocalControlCommand(command, reply, reply_capacity)", companion)
        common = (ROOT / "src/helpers/CommonCLI.cpp").read_text()
        self.assertRegex(common, r"handle_boot_slot_setting\(command, \*_board, reply, 157,\s*"
                         r"sender_timestamp == 0, _callbacks->isDeferredOtaUpdatePending\(\)\)")

    def test_slot_lifecycle_on_each_storage_configuration(self):
        source = (OTA / "OtaCli.cpp").read_text()
        start = source.index("static bool parse_hex_exact(")
        end = source.index("static bool staged_manifest(", start)
        fixture = (ROOT / "test/fixtures/dual_boot_cli.cpp").read_text()
        configs = (["OTA_QSPI_STORE"], ["OTA_SD_STORE"], ["OTA_SD_STORE", "OTA_TOWER_AUTO_STORE"],
                   ["OTA_QSPI_STORE", "OTA_RAK_AUTO_STORE"], ["OTA_QSPI_STORE", "OTA_SD_STORE",
                   "OTA_RAK_AUTO_STORE", "OTA_RAK15002_SD_STORE"], ["OTA_FLASH_STORE"],
                   ["OTA_SD_STORE", "OTA_SEEDER_ONLY"],
                   ["OTA_SD_STORE", "OTA_SEEDER_ONLY", "MOTA_MANUAL_COMPANION_SLOTS"],
                   ["OTA_SEEDER_ONLY", "MOTA_MANUAL_COMPANION_SLOTS", "MOTA_X1_LFS_SLOTS"],
                   ["OTA_SEEDER_ONLY", "MOTA_MANUAL_COMPANION_SLOTS", "MOTA_T1000_MANUAL_SLOTS"],
                   ["OTA_FLASH_STORE", "OTA_SEEDER_ONLY", "MOTA_MANUAL_COMPANION_SLOTS"])
        with tempfile.TemporaryDirectory() as tmp:
            exe = Path(tmp) / ("cli.exe" if os.name == "nt" else "cli")
            for config in configs:
                with self.subTest(config=config):
                    enabled = ("OTA_FLASH_STORE" not in config and
                               ("OTA_SEEDER_ONLY" not in config or "MOTA_MANUAL_COMPANION_SLOTS" in config))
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
