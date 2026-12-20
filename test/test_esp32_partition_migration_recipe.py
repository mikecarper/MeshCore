"""No-hardware contract tests for the serial ESP32 migration build recipe."""

import hashlib
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import unittest
import zipfile


ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "scripts"))
from build_esp32_partition_migration import (  # noqa: E402
    build_steps, bundle_release, verify_archive,
)
from package_esp32_partition_migration import (  # noqa: E402
    BOARDS, USB_BRIDGE_PROFILES, bridge_with_successor_endf, mota_full, readme,
)
from motalib import FwIdent, build_endf, parse_endf_ident  # noqa: E402


class Esp32MigrationRecipeTest(unittest.TestCase):
    def test_catalog_covers_all_three_roles_and_exact_flash_plans(self):
        self.assertEqual({"repeater", "room-server", "sensor"},
                         {spec["role"] for spec in BOARDS.values()})
        self.assertIn("heltec-v4-sensor", BOARDS)
        self.assertIn("xiao-s3-wio-sensor", BOARDS)
        self.assertIn("heltec-ct62-sensor", BOARDS)
        self.assertIn("nibble-zero-room-server", BOARDS)
        self.assertEqual("esp32_c3_4mb_partition_migrator",
                         BOARDS["heltec-ct62-sensor"]["wifi_bridge"])
        self.assertEqual("esp32_4mb_partition_migrator",
                         BOARDS["generic-e22-sx1262-repeater"]["wifi_bridge"])
        self.assertEqual("esp32_s3_8mb_partition_migrator",
                         BOARDS["heltec-v3-sensor"]["wifi_bridge"])
        self.assertEqual("heltec_v4_partition_expander",
                         BOARDS["heltec-v4"]["expander_bridge"])
        self.assertEqual("Xiao_S3_WIO_partition_expander",
                         BOARDS["xiao-s3-wio"]["expander_bridge"])
        self.assertEqual("esp32_8mb_partition_migrator",
                         BOARDS["heltec-v2-room-server"]["wifi_bridge"])
        expected_slots = {4 * 1024 * 1024: 0x1F0000,
                          8 * 1024 * 1024: 0x330000,
                          16 * 1024 * 1024: 0x640000}
        env_names = set()
        for config in (ROOT / "variants").glob("*/platformio.ini"):
            env_names.update(re.findall(r"^\[env:([^]]+)\]",
                                        config.read_text(), re.MULTILINE))
        for board, spec in BOARDS.items():
            with self.subTest(board=board):
                self.assertIn(spec["target"], env_names)
                self.assertIn(spec["wifi_bridge"], env_names)
                self.assertIn(spec["usb_bridge"], env_names)
                self.assertIn(spec["lora_bridge"], env_names)
                if spec.get("expander_bridge"):
                    self.assertIn(spec["expander_bridge"], env_names)
                self.assertEqual(expected_slots[spec["flash_bytes"]],
                                 spec["slot_bytes"])

    @unittest.skipIf(os.name == "nt", "POSIX shell menu runs in WSL/Linux")
    def test_shell_menu_and_noninteractive_selection(self):
        script = str(ROOT / "scripts/build_esp32_partition_migration.sh")
        common = ["--version", "v1.17.1.7-test",
                  "--radio-preset", "usa-cascadia", "--dry-run"]
        one = subprocess.run(["sh", script, "--board", "heltec-v4", *common],
                             cwd=ROOT, text=True, capture_output=True, check=True)
        self.assertIn("build-firmware heltec_v4_repeater", one.stdout)
        self.assertNotIn("build-firmware Xiao_S3_WIO_repeater", one.stdout)
        self.assertNotIn("Bundle all configured board/role recipes", one.stdout)
        all_boards = subprocess.run(["sh", script, "--all", *common],
                                    cwd=ROOT, text=True, capture_output=True, check=True)
        self.assertIn("build-firmware Xiao_S3_WIO_repeater", all_boards.stdout)
        self.assertIn("build-firmware ThinkNode_M2_Repeater", all_boards.stdout)
        self.assertIn("Bundle all configured board/role recipes", all_boards.stdout)
        sensors = subprocess.run(["sh", script, "--role", "sensor", *common],
                                 cwd=ROOT, text=True, capture_output=True,
                                 check=True)
        self.assertIn("build-firmware Xiao_S3_WIO_sensor", sensors.stdout)
        self.assertNotIn("build-firmware Xiao_S3_WIO_repeater", sensors.stdout)
        self.assertNotIn("Bundle all configured board/role recipes", sensors.stdout)
        interactive = subprocess.run(["sh", script], input="q\n",
                                     cwd=ROOT, text=True, capture_output=True,
                                     check=True)
        self.assertIn("ESP32 in-place partition migration", interactive.stdout)
        invalid = subprocess.run(["sh", script, "--board", "unknown", *common],
                                 cwd=ROOT, text=True, capture_output=True)
        self.assertNotEqual(0, invalid.returncode)
        self.assertIn("not configured", invalid.stderr)

    def test_full_images_precede_every_bridge_and_builds_are_serial(self):
        steps = build_steps(["heltec-v4", "xiao-s3-wio"], "v1.17.1.7-test",
                            "usa-cascadia", "cascade", 4)
        self.assertEqual(10, len(steps))
        self.assertEqual([True, True] + [False] * 8,
                         [full for _, full in steps])
        self.assertEqual("heltec_v4_repeater", steps[0][0][3])
        self.assertEqual("Xiao_S3_WIO_repeater", steps[1][0][3])
        self.assertTrue(all("--full-exact" in command for command, _ in steps[:2]))
        self.assertEqual([
            "heltec_v4_partition_migrator",
            "esp32_s3_16mb_partition_migrator_usb",
            "heltec_v4_partition_migrator_lora_repeater",
            "heltec_v4_partition_expander",
            "xiao_s3_partition_migrator",
            "esp32_s3_8mb_partition_migrator_usb",
            "xiao_s3_partition_migrator_lora_repeater",
            "Xiao_S3_WIO_partition_expander",
        ], [command[3] for command, _ in steps[2:]])
        guide = readme("heltec-v4", BOARDS["heltec-v4"],
                       "v1.17.1.7-test", "01234567", full_mota_blocks=960)
        self.assertIn("partition-expander.mota", guide)
        self.assertIn("automatically", guide)
        self.assertIn("already-expanded board", guide)

    def test_4mb_roles_share_three_chip_family_bridges(self):
        steps = build_steps(["thinknode-m2-repeater", "thinknode-m2-room-server"],
                            "v1.17.1.7-test", "usa-cascadia", "cascade", 4)
        self.assertEqual([True, True, False, False, False], [full for _, full in steps])
        self.assertEqual("ThinkNode_M2_Repeater", steps[0][0][3])
        self.assertEqual("ThinkNode_M2_room_server", steps[1][0][3])
        self.assertEqual("esp32_s3_4mb_partition_migrator", steps[2][0][3])
        self.assertEqual("esp32_s3_4mb_partition_migrator_usb", steps[3][0][3])
        self.assertEqual("esp32_s3_4mb_partition_migrator_lora", steps[4][0][3])
        guide = readme("thinknode-m2-repeater", BOARDS["thinknode-m2-repeater"],
                       "v1.17.1.7-test", "01234567", full_mota_blocks=900)
        self.assertIn("old slot B", guide)
        self.assertIn("original private key from NVS", guide)
        self.assertIn("accidentally installed on a node that already has", guide)
        self.assertIn("power loss during", guide)
        self.assertIn("exact\n   `Started:` URL", guide)
        self.assertIn("ota pull <id>", guide)
        large_guide = readme("heltec-v3-sensor", BOARDS["heltec-v3-sensor"],
                             "v1.17.1.7-test", "01234567", full_mota_blocks=1400)
        self.assertIn("5600 bytes of proof scratch", large_guide)

    def test_sensor_and_room_roles_share_the_8mb_bridge(self):
        steps = build_steps(["xiao-s3-wio-sensor", "xiao-s3-wio-room-server"],
                            "v1.17.1.7-test", "usa-cascadia", "cascade", 4)
        self.assertEqual([True, True, False, False, False], [full for _, full in steps])
        self.assertEqual("Xiao_S3_WIO_sensor", steps[0][0][3])
        self.assertEqual("Xiao_S3_WIO_room_server", steps[1][0][3])
        self.assertEqual("esp32_s3_8mb_partition_migrator", steps[2][0][3])
        self.assertEqual("esp32_s3_8mb_partition_migrator_usb", steps[3][0][3])
        self.assertEqual("esp32_s3_8mb_partition_migrator_lora", steps[4][0][3])

    def test_generated_guides_explain_credentials_for_each_recovery_route(self):
        for board in ("heltec-v2-room-server", "heltec-v4",
                      "waveshare-s3-lr1121-observer-repeater"):
            with self.subTest(board=board):
                guide = readme(board, BOARDS[board], "v1.18.0-test", "01234567")
                credentials = " ".join(guide.split("## Bridge Wi-Fi credentials\n", 1)[1]
                                       .split("## Wi-Fi route\n", 1)[0].split())
                for rule in ("saved admin password", "8 to 15 printable ASCII characters",
                             "shorter than 8", "nonprintable or non-ASCII", "cannot be read",
                             "Missing saved preferences", "meshcore-migrate",
                             "verify it survives a normal reboot"):
                    self.assertIn(rule, credentials)
                lora = " ".join(guide.split("## LoRa route", 1)[1].split())
                if BOARDS[board].get("expander_bridge") == BOARDS[board]["lora_bridge"]:
                    self.assertIn("uses the restored saved admin password", lora)
                    self.assertNotIn("post-expansion Wi-Fi recovery AP normally uses", lora)
                else:
                    self.assertIn("post-expansion Wi-Fi recovery AP normally uses `meshcore-migrate`",
                                  lora)
                if BOARDS[board].get("expander_bridge"):
                    expander = " ".join(guide.split("## Partition Expander route", 1)[1]
                                        .split("## LoRa route", 1)[0].split())
                    self.assertIn("uses the restored saved admin password", expander)

    def test_all_six_usb_chip_capacity_profiles_are_built_once_and_wifi_retained(self):
        steps = build_steps(list(BOARDS), "v1.17.1.7-test", "usa-cascadia", "cascade", 4)
        utilities = [command[3] for command, full in steps if not full]
        expected = set(USB_BRIDGE_PROFILES.values())
        self.assertEqual(6, len(expected))
        self.assertEqual(expected, {spec["usb_bridge"] for spec in BOARDS.values()})
        for env in expected:
            self.assertEqual(1, utilities.count(env))
        self.assertTrue({spec["wifi_bridge"] for spec in BOARDS.values()} <= set(utilities))
        self.assertTrue({spec["lora_bridge"] for spec in BOARDS.values()} <= set(utilities))
        guide = readme("heltec-v4", BOARDS["heltec-v4"], "v1.17.1.7-test", "01234567")
        self.assertIn("usb-bridge.bin", guide)
        self.assertIn("application USB\nCDC disabled", guide)
        self.assertIn("ROM download mode in software", guide)
        uart = readme("heltec-v2-repeater", BOARDS["heltec-v2-repeater"], "v1.17.1.7-test", "01234567")
        self.assertIn("DTR/RTS", uart)
        self.assertNotIn("ROM download mode in software", uart)

    def test_full_mota_can_exceed_old_seeder_scratch_limit(self):
        image = b"\xE9" + b"\0" * (1024 * 2048)
        package = mota_full(image, FwIdent(0x01020304, 0xAABBCCDD, "TEST"), 2048)
        self.assertGreater(len(package), len(image))

    def test_bridge_mota_rebinds_preexisting_temporary_role_endf(self):
        body = b"\xe9" + b"bridge image"
        temporary = body + build_endf(body, FwIdent(1, 0x12345678, "BOARD"))
        successor = FwIdent(2, 0x87654321, "BOARD")
        rebound = bridge_with_successor_endf(temporary, successor)
        self.assertEqual(len(temporary), len(rebound))
        self.assertEqual(successor, parse_endf_ident(rebound))
        self.assertEqual(body, rebound[:-56])

    def test_dry_run_has_no_build_side_effects(self):
        with tempfile.TemporaryDirectory(prefix="esp32-migration-plan-") as temporary:
            output_root = Path(temporary) / "release"
            result = subprocess.run([
                sys.executable, "-B",
                str(ROOT / "scripts/build_esp32_partition_migration.py"),
                "--version", "v1.17.1.7-test", "--radio-preset", "usa-cascadia",
                "--board", "heltec-v4", "--output-root", str(output_root),
                "--dry-run",
            ], cwd=ROOT, text=True, capture_output=True, check=True)
            self.assertIn("build-firmware heltec_v4_repeater", result.stdout)
            self.assertIn("pio run -e heltec_v4_partition_migrator", result.stdout)
            self.assertFalse(output_root.exists())

    def test_legacy_partition_expanders_fit_with_the_compact_table(self):
        for variant in ("heltec_v4", "xiao_s3_wio"):
            with self.subTest(variant=variant):
                config = (ROOT / "variants" / variant / "platformio.ini").read_text()
                expander = config.split("partition_expander]", 1)[1].split("\n[env:", 1)[0]
                self.assertIn("board_upload.maximum_size = 1310720", expander)
                self.assertIn("-D ED25519_SMALL_BASE=1", expander)

    def test_partition_expanders_use_adaptive_four_block_transfer_window(self):
        for variant in ("heltec_v4", "xiao_s3_wio"):
            config = (ROOT / "variants" / variant / "platformio.ini").read_text()
            expander = config.split("partition_expander]", 1)[1].split("\n[env:", 1)[0]
            self.assertIn("-D OTA_FETCH_PIPELINE=4", expander)

    def test_archive_verification_rejects_changed_payload(self):
        with tempfile.TemporaryDirectory(prefix="esp32-migration-zip-") as temporary:
            archive_path = Path(temporary) / "test.zip"
            payload = b"correct image"
            manifest = {
                "board": "heltec-v4", "firmware_version": "v1.17.1.7-test",
                "source_commit": "01234567", "files": {
                    "full-application.bin": {
                        "bytes": len(payload),
                        "sha256": hashlib.sha256(payload).hexdigest(),
                    }
                },
            }
            with zipfile.ZipFile(archive_path, "w") as archive:
                archive.writestr("manifest.json", json.dumps(manifest))
                archive.writestr("full-application.bin", payload)
            verify_archive(archive_path, "heltec-v4", "v1.17.1.7-test", "01234567")
            publication = Path(temporary) / "published.bin"
            publication.write_bytes(payload)
            verify_archive(archive_path, "heltec-v4", "v1.17.1.7-test", "01234567",
                           full_image=publication)
            publication.write_bytes(b"another build of the same source and version")
            with self.assertRaisesRegex(ValueError, "exact published Full image"):
                verify_archive(archive_path, "heltec-v4", "v1.17.1.7-test", "01234567",
                               full_image=publication)
            with zipfile.ZipFile(archive_path, "w") as archive:
                archive.writestr("manifest.json", json.dumps(manifest))
                archive.writestr("full-application.bin", b"damaged image")
            with self.assertRaisesRegex(ValueError, "invalid full-application.bin"):
                verify_archive(archive_path, "heltec-v4", "v1.17.1.7-test", "01234567")

    def test_all_bundle_contains_only_verified_board_packages(self):
        with tempfile.TemporaryDirectory(prefix="esp32-migration-release-") as temporary:
            output_root = Path(temporary)
            package_dir = output_root / "packages"
            package_dir.mkdir()
            version = "v1.17.1.7-test"
            source = "01234567"
            sample_boards = ["heltec-v4", "xiao-s3-wio-room-server",
                             "heltec-ct62-sensor"]
            for board in sample_boards:
                payload = (board + " image").encode()
                manifest = {
                    "board": board, "firmware_version": version,
                    "source_commit": source, "files": {
                        "full-application.bin": {
                            "bytes": len(payload),
                            "sha256": hashlib.sha256(payload).hexdigest(),
                        }
                    },
                }
                archive_path = package_dir / f"{board}-{version}-{source}-migration.zip"
                with zipfile.ZipFile(archive_path, "w") as archive:
                    archive.writestr("manifest.json", json.dumps(manifest))
                    archive.writestr("full-application.bin", payload)
            release = bundle_release(output_root, package_dir,
                                     sample_boards,
                                     version, source, "usa-cascadia", "cascade")
            with zipfile.ZipFile(release) as archive:
                self.assertIsNone(archive.testzip())
                release_manifest = json.loads(archive.read("release-manifest.json"))
                self.assertEqual(sample_boards,
                                 release_manifest["boards"])
                self.assertEqual(["repeater", "room-server", "sensor"],
                                 release_manifest["roles"])
                self.assertEqual("repeater",
                                 release_manifest["board_roles"]["heltec-v4"])
                self.assertEqual("room-server", release_manifest["board_roles"][
                    "xiao-s3-wio-room-server"])
                self.assertEqual("sensor", release_manifest["board_roles"][
                    "heltec-ct62-sensor"])
                for name, checks in release_manifest["packages"].items():
                    data = archive.read(name)
                    self.assertEqual(checks["bytes"], len(data))
                    self.assertEqual(checks["sha256"], hashlib.sha256(data).hexdigest())
            self.assertEqual(release, bundle_release(
                output_root, package_dir, sample_boards,
                version, source, "usa-cascadia", "cascade"))
            (package_dir / f"heltec-ct62-sensor-{version}-{source}-migration.zip").unlink()
            with self.assertRaisesRegex(ValueError, "missing heltec-ct62-sensor"):
                bundle_release(output_root, package_dir,
                               sample_boards,
                               version, source, "usa-cascadia", "cascade")


if __name__ == "__main__":
    unittest.main()
