"""Exercise the SD06 admission checks against synthetic flash and DFU settings."""
import os
from pathlib import Path
import subprocess
import tempfile
import unittest

from cpp_source import body

ROOT = Path(__file__).resolve().parents[1]
OTA = ROOT / "src/helpers/ota"


class MigrationTests(unittest.TestCase):
    def test_stack_and_installer_guards(self):
        migration = (OTA / "BootloaderMigration.cpp").read_text()
        policy = (OTA / "BootloaderMigrationPolicy.h").read_text()
        checks = "\n".join(body(migration, name) for name in (
            "static bool known_compact_source(", "bool migration_stack_ready()", "bool bootloader_migration_legacy_s140()",
            "bool bootloader_migration_can_pack()"))
        source = HARNESS.replace("/*policy*/", body(policy, "inline bool legacy_digest_allowed("))
        source = source.replace("/*checks*/", checks.replace("installer::SETTINGS", "bank"))
        for first_release in (False, True):
            with self.subTest(first_release=first_release):
                self.run_migration_checks(source, first_release)

    def run_migration_checks(self, source, first_release):
        if first_release:
            source = "#define OTA_BOOTLOADER_NO_COMPACT_HISTORY 1\n" + source
        with tempfile.TemporaryDirectory() as tmp:
            exe = Path(tmp) / "sd06"
            subprocess.run([os.environ.get("CXX", "g++"), "-std=c++17", "-Wall", "-Werror",
                            "-Itools/mota/tests/migration_stubs", "-I.", "-Isrc", "-x", "c++",
                            "-", "-o", str(exe)], input=source, cwd=ROOT, text=True, check=True)
            subprocess.run([str(exe)], check=True)

    def test_guards_precede_flash_and_retry_state(self):
        migration = (OTA / "BootloaderMigration.cpp").read_text()
        for method, action in (("void install()", "sd_softdevice_disable("),
                               ("bool bootloader_migration_request(", "verified_tail("),
                               ("void bootloader_migration_tick(", "write_reboot_marker(")):
            code = body(migration, method)
            self.assertLess(code.index("!migration_stack_ready()"), code.index(action))
        apply = (OTA / "OtaApply.cpp").read_text()
        pack = body(apply, "static void reboot_with_packed_s140()")
        order = ["!bootloader_migration_can_pack()", "sd_softdevice_disable()", "__disable_irq()",
                 "mesh_encode_s140()", "if (!memcmp(digest", "GP37_LOAN_REQUEST"]
        offsets = [pack.index(step) for step in order]
        self.assertEqual(offsets, sorted(offsets))


HARNESS = r"""
#include <cassert>
#include <initializer_list>
#include "test/mocks/SHA256.h"
#include "helpers/ota/FirmwareInfo.h"
#include "helpers/ota/BootloaderTail.h"
using namespace mesh::ota;

void mesh::Utils::sha256(uint8_t *out, size_t len, const uint8_t *data, int size) {
  SHA256 h;
  h.update(data, size);
  h.finalize(out, len);
}

namespace migration {
  uint8_t BOOT_BASE[40960];
  constexpr auto BOOT_SIZE = sizeof(BOOT_BASE);
  /*policy*/
}
uint8_t migration_compact_sha256[1][32];
constexpr uint32_t RESIDENT_APP_LIMIT = 696 * 1024, RESIDENT_BOARD = 0x5a463120;
uint8_t MOTA_PREAPP_END[RESIDENT_APP_LIMIT], RESIDENT_START[37 * 4096], S140_SHA256[32];
constexpr auto RESIDENT_S140_SIZE = sizeof(RESIDENT_START);
uint32_t bank[17] = {1};
bool ota_s140_loan, ota_full_loan, pending, active, current;
SelfFwInfo info;

bool ota_self_firmware(SelfFwInfo& app) { app = info; return true; }
bool installed_up_to_date() { return current; }
bool mesh_nrf52_has_s140() { return active; }
bool ota_s140_intact() {
  uint8_t h[32];
  mh32(h, RESIDENT_START, RESIDENT_S140_SIZE);
  return !memcmp(h, S140_SHA256, 32);
}
/*checks*/

int main() {
  mh32(S140_SHA256, RESIDENT_START, RESIDENT_S140_SIZE);
  mh32(migration_compact_sha256[0], migration::BOOT_BASE, migration::BOOT_SIZE);
#ifdef OTA_BOOTLOADER_NO_COMPACT_HISTORY
  assert(!bootloader_migration_legacy_s140());
#else
  assert(bootloader_migration_legacy_s140());
#endif
  assert(!migration_stack_ready());  // intact bytes, no S140 dispatch
  migration::BOOT_BASE[10] ^= 1;
  assert(!bootloader_migration_legacy_s140());
  migration::BOOT_BASE[10] ^= 1;
  active = true;
  assert(migration_stack_ready());
  RESIDENT_START[RESIDENT_S140_SIZE - 1] ^= 1;
  assert(!migration_stack_ready() && !bootloader_migration_legacy_s140());
  RESIDENT_START[RESIDENT_S140_SIZE - 1] ^= 1;

  const uint32_t n = 706104;
  info.valid = true;
  info.target_id = RESIDENT_BOARD;
  info.image_len = bank[2] = n;
  memcpy(MOTA_PREAPP_END + n - 88, "MCTail18", 8);
  current = true;
  assert(bootloader_migration_can_pack());  // ordinary app, stale tail
  for (auto flag : {&pending, &ota_s140_loan, &ota_full_loan}) {
    *flag = true;
    assert(!bootloader_migration_can_pack());
    if (flag != &pending) assert(!migration_stack_ready());
    *flag = false;
  }
  info.target_id++;
  assert(!bootloader_migration_can_pack());
  info.target_id--;
  info.image_len = RESIDENT_APP_LIMIT + 1;
  assert(!bootloader_migration_can_pack());
  info.image_len = n;
  bank[2] = n + installer::TAIL_SIZE;
  bank[16] = 0xffffffff;
  assert(!bootloader_migration_can_pack());  // unsealed
  bank[16] = 0xffff1234;
  assert(!bootloader_migration_can_pack());  // interrupted seal
  bank[16] = 0xedcb1234;
  current = false;
  assert(!bootloader_migration_can_pack());  // still need installer
  current = true;
  assert(bootloader_migration_can_pack());
  MOTA_PREAPP_END[n - 88] ^= 1;
  assert(!bootloader_migration_can_pack());  // inconsistent bank
}
"""
