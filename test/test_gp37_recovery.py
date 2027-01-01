#!/usr/bin/env python3
"""Run the GP37 recovery tick, CLI and signed receiver admission without hardware."""
from pathlib import Path
import subprocess
import tempfile
import unittest

from test_replay_reset_integration import extract_braced

ROOT = Path(__file__).resolve().parents[1]
OTA = ROOT / "src/helpers/ota"


def cli_fixture():
    # Keep policy and command handling identical to the actual repeater.
    cli = (OTA / "OtaCli.cpp").read_text()
    start = cli.index("static OtaStoreFlashNrf52* resident_store(")
    # The probe handler has alternative #if paths with a shared closing brace.
    end = cli.index("\n}\n#endif", cli.index("static void handle_resident(", start)) + 2
    cancel = extract_braced(cli, 'if (is_cmd(a, "drop|cancel|stop", &rest))')
    context = (OTA / "OtaContext.h").read_text()
    admit = context.index("manager.set_manifest_admission(")
    return "\n".join([
        "using OtaStoreFlashNrf52 = Store;",
        "void OtaContext::register_policy() {",
        context[admit:context.index("}, this);", admit) + len("}, this);")],
        "}",
        extract_braced(cli, "static char fstate_char("),
        extract_braced(cli, "static bool parse_hex_exact("),
        cli[start:end],
        "static bool cancel(OtaContext& c, char* reply) {",
        cancel[cancel.index("{") + 1:-1],
        "return true; }",
    ])


class GP37Recovery(unittest.TestCase):
    def run_checked(self, command):
        result = subprocess.run(command, cwd=ROOT, capture_output=True, text=True, timeout=90)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)

    def test_recovery_runs_only_on_an_active_tempradio_tick(self):
        source = (ROOT / "src/Mesh.cpp").read_text()
        begin = source.index("const bool ota_active = isAnyTempRadioActive();")
        inactive = extract_braced(source[begin:], "if (!ota_active)")
        self.assertRegex(inactive, r"return;\s*}$")
        tick = extract_braced(source[begin:], "if (millisHasNowPassed(_next_ota_tick))")
        self.assertLess(source.index(inactive), source.index(tick))
        call = "ota::ota_s140_recovery_tick(ota::ota_ctx());"
        self.assertEqual(source.count(call), 1)
        self.assertLess(tick.index("ota::ota_ctx().manager.loop();"), tick.index(call))

    def test_ble_recovery_then_restore_s140(self):
        self.run_recovery("-DMESH_GP37_BLE_RECOVERY=1")

    def test_ble_recovery_legacy_layout(self):
        self.run_recovery("-DMESH_GP37_BLE_RECOVERY=1", "-DMESH_GP37_RETAIN_LOW_RAM=0")

    def test_signed_policy_recovery_and_cancellation(self):
        self.run_recovery()

    def run_recovery(self, *profile):
        with tempfile.TemporaryDirectory(prefix="mc-gp37-") as tmp:
            directory = Path(tmp)
            (directory / "recovery.inc").write_text(cli_fixture())
            flags = ["-fsanitize=address,undefined", "-fno-sanitize-recover=all", "-fno-pie", "-no-pie"]
            self.run_checked(["gcc", *flags, "-DENABLE_OTA=1", "-c", OTA / "OtaTinf.c", "-o", directory / "tinf.o"])
            for board, target, hw in (("RAK_3401", "0x5A340110", "RAK_3401"),
                                      ("HELTEC_T096", "0x5A009610", "Heltec_t096"),
                                      ("GAT562_30S_MESH_KIT", "0x5A056210", "GAT562_30S_Mesh_Kit"),
                                      ("HELTEC_TOWER_V2", "0x5A000210", "Heltec_tower_v2")):
                with self.subTest(board=board):
                    self.run_checked([
                        "g++", "-std=c++17", *flags, *profile, "-I", "src", "-I", "test/mocks", "-I", directory,
                        "-DENABLE_OTA=1", "-DMESH_NRF52_RESIDENT_UPDATE=1", "-DMESH_NRF52_OPTIONAL_S140=1",
                        "-DMOTA_PREAPP_PAGES=37", "-DOTA_FLASH_STORE=1", "-DOTA_HYBRID_RAM_STORE=1",
                        "-DOTA_SETTINGS_SPILL=1",
                        f"-D{board}=1", f"-DMOTA_TARGET_ID={target}", f'-DMOTA_HW_ID="{hw}"',
                        "test/fixtures/gp37_recovery/test.cpp", "test/fixtures/ota_security/identity_verify.cpp",
                        "src/Utils.cpp", OTA / "OtaManager.cpp", OTA / "OtaProtocol.cpp",
                        OTA / "MotaContainer.cpp", OTA / "MerkleTree.cpp", OTA / "OtaDeflate.cpp",
                        directory / "tinf.o", "-lcrypto", "-o", directory / board])
                    self.run_checked([directory / board])


if __name__ == "__main__":
    unittest.main()
