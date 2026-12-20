#!/usr/bin/env python3
"""Exact target, capacity and build-failure contracts for expanders."""

import json
import os
import shutil
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest
from unittest import mock

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "scripts"))
from esp32_migration_expanders import (  # noqa: E402
    LEGACY_SLOT_BYTES, TARGET_MARKER, build_expander_candidates,
    evaluate_candidate, expander_environment, overlay_section,
    project_overlay, target_id_for_env, verify_compiled_target,
)
from package_esp32_partition_migration import BOARDS  # noqa: E402


def image_for(target, size=1024):
    header = bytearray(24)
    header[0], header[3] = 0xE9, 0x4F  # ESP32-S3, 16 MiB
    struct.pack_into("<H", header, 12, 9)
    head = bytes(header) + TARGET_MARKER + struct.pack("<I", target_id_for_env(target))
    return head + bytes(max(0, size - len(head)))


class ExpanderCandidateTests(unittest.TestCase):
    def setUp(self):
        self.board = "heltec-v4"
        self.spec = BOARDS[self.board]
        self.target = self.spec["target"]
        self.version = "v1.18.0.1-test"

    def test_known_expander_uses_reviewed_slim_board_and_disables_usb_cdc(self):
        overlay = overlay_section(self.board, self.spec)
        self.assertIn("extends = env:heltec_v4_partition_expander", overlay)
        self.assertIn("-DARDUINO_USB_CDC_ON_BOOT=0", overlay)
        self.assertIn(f"-D MOTA_MIGRATION_TARGET_ID=0x{target_id_for_env(self.target):08x}", overlay)
        self.assertIn("+<../examples/partition_expander/*.cpp>", overlay)
        self.assertNotIn("board_build.flash_mode", overlay)

    def test_other_boards_extend_exact_role_and_exclude_all_role_entrypoints(self):
        spec = BOARDS["tenstar-c3-sx1268-repeater"]
        overlay = overlay_section("tenstar-c3-sx1268-repeater", spec)
        self.assertIn("extends = env:Tenstar_C3_sx1268_repeater", overlay)
        for role in ("simple_repeater", "simple_room_server", "simple_sensor"):
            self.assertIn(f"-<../examples/{role}>", overlay)
        self.assertIn("MESHCORE_MIGRATION_STRICT_4MB=1", overlay)

    def test_classic_esp32_uses_bounded_heap_ota_window(self):
        spec = BOARDS["heltec-v2-repeater"]
        self.assertEqual(0, spec["usb_chip"])
        overlay = overlay_section("heltec-v2-repeater", spec)
        self.assertIn("-D OTA_FETCH_PIPELINE=1", overlay)
        self.assertNotIn("-D OTA_FETCH_PIPELINE=4", overlay)

    def test_reviewed_w12_and_ct62_slim_bases_retain_required_flags(self):
        w12 = overlay_section("meshnology-w12-repeater", BOARDS["meshnology-w12-repeater"])
        self.assertIn("extends = meshnology_w12", w12)
        self.assertIn("-D MESH_ENABLE_LR2021_AUTO_XTRIM=1", w12)
        self.assertNotIn("MESH_W12_PRAM_EXPERIMENT", w12)
        ct62 = overlay_section("heltec-ct62-repeater", BOARDS["heltec-ct62-repeater"])
        self.assertIn("extends = Heltec_ct62", ct62)
        self.assertIn("-D LIGHTWEIGHT_WIFI_OTA=1", ct62)
        from esp32_full_size import compact_definitions
        for name, value in compact_definitions(4 * 1024 * 1024).items():
            self.assertIn(f"-D {name}={value}", ct62)

    def test_reviewed_board_bases_cannot_be_reused_for_another_target(self):
        with self.assertRaisesRegex(ValueError, "slim expander does not match target"):
            overlay_section("meshnology-w12-repeater", dict(BOARDS["meshnology-w12-repeater"],
                                                           target="meshnology_w12_room_server"))
        with self.assertRaisesRegex(ValueError, "reviewed expander does not match target"):
            overlay_section(self.board, dict(self.spec, target="heltec_v4_room_server"))

    def test_v4_and_tracker_slim_roles_keep_radio_bases_and_bus_selection(self):
        normalized_v4 = []
        for board in ("heltec-v4-room-server", "heltec-v4-sensor",
                      "heltec-v4-expansionkit-repeater"):
            with self.subTest(board=board):
                overlay = overlay_section(board, BOARDS[board])
                self.assertIn("extends = Heltec_lora32_v4", overlay)
                for flag in ("HELTEC_V4_DISPLAY_UNIFIED=1", "PIN_BOARD_SDA=4",
                             "PIN_BOARD_SCL=3", "ENV_PIN_SDA=4", "ENV_PIN_SCL=3"):
                    self.assertIn(flag, overlay)
                self.assertIn("-<helpers/ui/HeltecV4DisplaySettings.cpp>", overlay)
                self.assertNotIn("DISPLAY_CLASS", overlay)
                target = BOARDS[board]["target"]
                normalized_v4.append(overlay.replace(expander_environment(board, target), "ENV")
                                     .replace(f"0x{target_id_for_env(target):08x}", "TARGET_ID"))
        self.assertEqual([normalized_v4[0]] * 3, normalized_v4)
        tracker = overlay_section("heltec-tracker-v2-repeater", BOARDS["heltec-tracker-v2-repeater"])
        self.assertIn("extends = Heltec_tracker_v2", tracker)
        self.assertNotIn("DISPLAY_CLASS", tracker)

    def test_overlay_is_unique_and_rejects_bad_names_or_duplicate_boards(self):
        overlay = project_overlay("[platformio]\n", [self.board], BOARDS)
        self.assertIn("[env:" + expander_environment(self.board, self.target) + "]", overlay)
        with self.assertRaises(ValueError):
            project_overlay("", [self.board, self.board], BOARDS)
        with self.assertRaises(ValueError):
            expander_environment("../../bad", self.target)

    def test_compiled_identity_is_required_and_exact(self):
        image = image_for(self.target)
        self.assertEqual(target_id_for_env(self.target), verify_compiled_target(image, self.target))
        for bad in (b"bad", b"\xe9" + TARGET_MARKER,
                    image_for("heltec_v4_room_server"), image + TARGET_MARKER):
            with self.subTest(size=len(bad)), self.assertRaises(ValueError):
                verify_compiled_target(bad, self.target)

    def test_capacity_requires_space_for_lora_metadata_as_well_as_image(self):
        fits = evaluate_candidate(self.board, self.spec, image_for(self.target), self.version)
        self.assertEqual("combined", fits["decision"])
        self.assertEqual(f"0x{target_id_for_env(self.target):08x}", fits["target_id"])
        tight = evaluate_candidate(self.board, self.spec,
                                   image_for(self.target, LEGACY_SLOT_BYTES - 2048), self.version)
        self.assertLess(tight["image_bytes"], LEGACY_SLOT_BYTES)
        self.assertGreater(tight["mota_staging_bytes"], LEGACY_SLOT_BYTES)
        self.assertEqual("oversize", tight["decision"])
        oversized = evaluate_candidate(self.board, self.spec,
                                       image_for(self.target, LEGACY_SLOT_BYTES + 1), self.version)
        self.assertEqual("oversize", oversized["decision"])

    def test_candidate_chip_and_flash_header_must_match_the_board(self):
        image = bytearray(image_for(self.target))
        image[12] = 5  # C3, not S3
        with self.assertRaisesRegex(ValueError, "chip or flash header"):
            evaluate_candidate(self.board, self.spec, bytes(image), self.version)
        image[12] = 9
        image[3] = 0x2f  # 4 MiB, not 16 MiB
        with self.assertRaisesRegex(ValueError, "chip or flash header"):
            evaluate_candidate(self.board, self.spec, bytes(image), self.version)

    def test_only_successful_real_candidate_can_produce_evidence(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            (root / "platformio.ini").write_text("[platformio]\n", encoding="utf-8")
            build_dir, output = root / "build", root / "proof"
            env = expander_environment(self.board, self.target)
            image_path = build_dir / env / "firmware.bin"
            image_path.parent.mkdir(parents=True)
            image_path.write_bytes(b"legacy artifact must survive")
            with mock.patch("subprocess.run", side_effect=subprocess.CalledProcessError(1, "pio")):
                with self.assertRaises(subprocess.CalledProcessError):
                    build_expander_candidates([self.board], self.version, 1, root, build_dir, {}, output)
            self.assertEqual(b"legacy artifact must survive", image_path.read_bytes())
            self.assertFalse((output / (self.board + ".json")).exists())

            def successful_build(command, **kwargs):
                self.assertEqual(["bash", str(root / "tools/ci/pio_retry.sh"),
                                  "run", "--project-conf"], command[:4])
                self.assertEqual(["-e", env, "-j", "1"], command[5:])
                self.assertEqual(root, kwargs["cwd"])
                self.assertTrue(kwargs["check"])
                isolated = Path(kwargs["env"]["PLATFORMIO_BUILD_DIR"])
                self.assertNotEqual(isolated, build_dir)
                # Simulate PIO clearing the entire project build tree when
                # switching --project-conf; the legacy tree must survive.
                shutil.rmtree(isolated)
                candidate = isolated / env / "firmware.bin"
                candidate.parent.mkdir(parents=True)
                candidate.write_bytes(image_for(self.target))
            with mock.patch("subprocess.run", side_effect=successful_build):
                build_expander_candidates([self.board], self.version, 1, root, build_dir, {}, output)
            candidate = (output / (self.board + ".bin")).read_bytes()
            evidence = json.loads((output / (self.board + ".json")).read_text())
            self.assertEqual(evaluate_candidate(self.board, self.spec, candidate, self.version), evidence)
            self.assertEqual("combined", evidence["decision"])
            self.assertEqual(b"legacy artifact must survive", image_path.read_bytes())
            self.assertEqual({self.board + ".bin", self.board + ".json"},
                             {item.name for item in output.iterdir()})

    @unittest.skipUnless(os.name == "posix" and shutil.which("bash"),
                         "the release builder uses POSIX bash")
    def test_expander_retries_transient_package_download_before_publishing(self):
        # Exercise the production wrapper with a fake PIO; no actual build,
        # download, or delay is needed. The success output must still pass the
        # normal expander identity and capacity checks.
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            bin_dir = root / "bin"
            bin_dir.mkdir()
            pio = bin_dir / "pio"
            pio.write_text('''#!/bin/sh
if [ ! -f "$MESH_TEST_ATTEMPT" ]; then
  : > "$MESH_TEST_ATTEMPT"
  echo "PackageException: Got the unrecognized status code '504' when downloaded https://example.invalid/archive.zip"
  exit 1
fi
while [ "$#" -gt 0 ]; do
  if [ "$1" = -e ]; then shift; env_name=$1; break; fi
  shift
done
mkdir -p "$PLATFORMIO_BUILD_DIR/$env_name"
cp "$MESH_TEST_IMAGE" "$PLATFORMIO_BUILD_DIR/$env_name/firmware.bin"
''', encoding="utf-8")
            pio.chmod(0o755)
            sleep = bin_dir / "sleep"
            sleep.write_text("#!/bin/sh\nexit 0\n", encoding="utf-8")
            sleep.chmod(0o755)
            image = root / "image.bin"
            image.write_bytes(image_for(self.target))
            environment = dict(os.environ,
                               PATH=str(bin_dir) + os.pathsep + os.environ.get("PATH", ""),
                               MESH_TEST_ATTEMPT=str(root / "attempt"),
                               MESH_TEST_IMAGE=str(image))
            output = root / "proof"
            build_expander_candidates([self.board], self.version, 1, ROOT,
                                      root / "legacy-build", environment, output)
            self.assertTrue((root / "attempt").is_file())
            self.assertEqual("combined", json.loads(
                (output / (self.board + ".json")).read_text())["decision"])

    def test_checkpoint_survives_interruption_and_is_revalidated(self):
        from esp32_migration_expanders import MigrationCheckpoints
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            (root / "platformio.ini").write_text("[platformio]\n")
            proof = root / "proof"
            boards = [self.board, "heltec-v4-room-server"]
            envs = {expander_environment(b, BOARDS[b]["target"]): BOARDS[b]["target"] for b in boards}
            calls = []

            def compile_one(command, cwd, env, check):
                name = command[command.index("-e") + 1]
                calls.append(name)
                if len(calls) == 2:
                    raise subprocess.CalledProcessError(1, command)
                path = Path(env["PLATFORMIO_BUILD_DIR"]) / name / "firmware.bin"
                path.parent.mkdir(parents=True)
                path.write_bytes(image_for(envs[name]))

            def build(recipe, resume):
                checkpoints = MigrationCheckpoints(root / "cache", recipe, resume)
                with mock.patch("subprocess.run", side_effect=compile_one):
                    build_expander_candidates(boards, self.version, 1, root, root / "build",
                                              {}, proof, checkpoints=checkpoints)

            with self.assertRaises(subprocess.CalledProcessError):
                build("first", False)
            self.assertFalse(list(proof.iterdir()))
            build("first", True)
            self.assertEqual(calls, [*envs, list(envs)[1]])
            self.assertEqual(len(list(proof.iterdir())), 4)
            build("first", True)
            self.assertEqual(len(calls), 3)
            key = next(iter(envs))
            (root / "cache" / (key + ".cache")).write_bytes(b"damaged")
            build("first", True)
            self.assertEqual(len(calls), 4)
            build("second", True)
            self.assertEqual(len(calls), 6)
            build("second", False)
            self.assertEqual(len(calls), 8)
            MigrationCheckpoints(root / "cache", "second", True).save(key, image_for("wrong"))
            with self.assertRaisesRegex(ValueError, "target"):
                build("second", True)

    def test_build_refuses_symlinked_output_before_unlink_or_pio(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            (root / "platformio.ini").write_text("[platformio]\n", encoding="utf-8")
            build = root / "build"
            build.mkdir()
            outside = root / "outside"
            outside.mkdir()
            sentinel = outside / "firmware.bin"
            sentinel.write_bytes(b"preserve")
            from esp32_migration_expanders import write_project_overlay
            def malicious_overlay(path, project, boards, catalog):
                write_project_overlay(path, project, boards, catalog)
                link = path.parent / "pio-build" / expander_environment(self.board, self.target)
                try:
                    link.symlink_to(outside, target_is_directory=True)
                except (OSError, NotImplementedError):
                    self.skipTest("directory symlinks unavailable")
            with mock.patch("esp32_migration_expanders.write_project_overlay", side_effect=malicious_overlay), \
                 mock.patch("subprocess.run") as run:
                with self.assertRaisesRegex(ValueError, "unsafe expander build output path"):
                    build_expander_candidates([self.board], self.version, 1,
                                              root, build, {}, root / "proof")
                run.assert_not_called()
            self.assertEqual(b"preserve", sentinel.read_bytes())


if __name__ == "__main__":
    unittest.main()
