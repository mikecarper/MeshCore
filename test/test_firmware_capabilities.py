#!/usr/bin/env python3

import json
import re
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
import struct
import io
import zipfile
import gzip


ROOT = Path(__file__).resolve().parents[1]
CHECKER = ROOT / "scripts" / "check_firmware_capabilities.py"
sys.path.insert(0, str(ROOT / "tools" / "mota"))
import motalib as mota


class FirmwareCapabilityCheckerTest(unittest.TestCase):
    def run_checker(self, image_bytes, *extra_args, artifacts=None):
        temp_dir = tempfile.TemporaryDirectory()
        self.addCleanup(temp_dir.cleanup)
        directory = Path(temp_dir.name)
        image = directory / "firmware.elf"
        manifest = directory / "firmware.capabilities.json"
        image.write_bytes(image_bytes)
        artifact_args = []
        for option, data in (artifacts or {}).items():
            path = directory / option
            path.write_bytes(data)
            artifact_args.extend(["--" + option, str(path)])
        result = subprocess.run(
            [
                sys.executable,
                str(CHECKER),
                "--image",
                str(image),
                "--output",
                str(manifest),
                "--target",
                "test_target",
                "--platform",
                "ESP32_PLATFORM",
                "--build-profile",
                "auto",
                *extra_args,
                *artifact_args,
            ],
            capture_output=True,
            text=True,
            check=False,
        )
        return result, json.loads(manifest.read_text())

    def test_writes_verified_manifest(self):
        result, manifest = self.run_checker(
            b"prefix retry.preset suffix",
            "--capability",
            "cli.retry_preset",
            "--expect",
            "cli.retry_preset=retry.preset",
        )
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertTrue(manifest["verified"])
        self.assertEqual(manifest["build_profile"], "auto")

    def test_fails_when_promised_marker_is_missing(self):
        result, manifest = self.run_checker(
            b"unrelated image",
            "--expect",
            "web.webconfig=start webconfig",
        )
        self.assertEqual(result.returncode, 1)
        self.assertFalse(manifest["verified"])
        self.assertIn("promised", result.stderr)

    def test_gzip_asset_requires_complete_validated_stream(self):
        page = gzip.compress(b"<title>MeshCore firmware update</title>", mtime=0)
        for image, accepted in [(b"ELF" + page + b"symbols", True),
                                (page[:-1], False),
                                (page[:-8] + b"\x00" * 8, False),
                                (b"MeshCore firmware update", False),
                                (gzip.compress(b"different page"), False),
                                (gzip.compress(b"MeshCore firmware update" + b"x" * 1048576), False)]:
            with self.subTest(accepted=accepted, size=len(image)):
                result, manifest = self.run_checker(
                    image, "--expect-gzip", "ota.update.wifi=MeshCore firmware update")
                self.assertEqual(result.returncode, 0 if accepted else 1, result.stderr)
                self.assertEqual(manifest["verified"], accepted)
                self.assertEqual(manifest["verification"][0]["source"], "linked gzip asset")

    def test_application_gate_rejects_elf_only_logging_evidence(self):
        # Debug/symbol strings in the ELF must not qualify an image whose
        # uploadable binary has had the implementation compiled or linked out.
        result, manifest = self.run_checker(
            b"USB logger", "--expect-application", "logging.usb.packets=USB logger",
            artifacts={"firmware-bin": b"no logging implementation"})
        self.assertEqual(result.returncode, 1, result.stderr)
        self.assertFalse(manifest["verified"])
        self.assertIn("packaged application", result.stderr)

    def test_application_gate_accepts_packaged_code_without_elf_marker(self):
        result, manifest = self.run_checker(
            b"stripped symbols", "--expect-application", "logging.usb.packets=USB logger",
            artifacts={"firmware-bin": b"USB logger"})
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertTrue(manifest["verified"])
        self.assertIn("logging.usb.packets", manifest["capabilities"])
        self.assertEqual(manifest["verification"][0]["source"], "packaged application")

    def test_full_app_wifi_gate_rejects_missing_read_or_save_operation(self):
        # Exercise exactly what release packaging promises, so parser
        # refactors cannot silently leave this fixture testing an old contract.
        operations = dict(re.findall(
            r'record_application_expectation\s+"companion\.app_wifi\.([^"\s]+)"\s+"([^"]+)"',
            (ROOT / "build_legacy.sh").read_text()))
        self.assertEqual(set(operations), {
            "get_enabled", "set_enabled", "get_ssid", "set_ssid",
            "get_password", "set_password", "get_status", "get_ip",
        })
        self.assertEqual(operations["get_enabled"], "wifi.enabled")
        self.assertEqual(operations["set_enabled"], "Error: WiFi setting could not be saved")
        arguments = []
        for operation, marker in operations.items():
            arguments += ["--expect-application", f"companion.app_wifi.{operation}={marker}"]
        # A complete ELF must not hide a missing operation in the shipped BIN.
        linked = "\0".join(operations.values()).encode()
        for missing in [None, *operations]:
            application = "\0".join(marker for operation, marker in operations.items()
                                     if operation != missing).encode()
            with self.subTest(missing=missing):
                result, manifest = self.run_checker(
                    linked, *arguments, artifacts={"firmware-bin": application})
                self.assertEqual(result.returncode, 0 if missing is None else 1, result.stderr)
                self.assertEqual(manifest["verified"], missing is None)

    def test_wifi_alias_requires_shared_parser_and_persistent_save_path(self):
        expectations = [
            "--expect-application", "companion.app_wifi.get_enabled=wifi.enabled",
            "--expect-application",
            "companion.app_wifi.set_enabled=Error: WiFi setting could not be saved",
        ]
        # Linked status/help text, or the alias parser alone, cannot qualify
        # an application whose persistent write path has been compiled out.
        for application, accepted in [
            (b"get wifi\0set wifi\0start webconfig\0wifi.status", False),
            (b"get wifi.enabled\0set wifi.enabled ", False),
            (b"wifi.enabled", False),
            (b"Error: WiFi setting could not be saved", False),
            (b"wifi.enabled\0Error: WiFi setting could not be saved", True),
        ]:
            with self.subTest(application=application):
                result, manifest = self.run_checker(
                    b"wifi.enabled\0Error: WiFi setting could not be saved",
                    *expectations, artifacts={"firmware-bin": application})
                self.assertEqual(result.returncode, 0 if accepted else 1, result.stderr)
                self.assertEqual(manifest["verified"], accepted)

    def test_full_logging_requires_packet_code_as_well_as_the_setting(self):
        expectations = ["--expect-application", "logging.usb.control=usb.logging",
                        "--expect-application", "logging.usb.packets=packet logger"]
        for body, accepted in [(b"usb.logging debug logger", False),
                               (b"packet logger", False),
                               (b"usb.logging packet logger", True)]:
            with self.subTest(body=body):
                result, manifest = self.run_checker(b"", *expectations,
                                                     artifacts={"firmware-bin": body})
                self.assertEqual(result.returncode, 0 if accepted else 1, result.stderr)
                self.assertEqual(manifest["verified"], accepted)

    def test_application_checks_require_the_installable_artifact(self):
        result, manifest = self.run_checker(
            b"USB logger", "--expect-application", "logging.usb.packets=USB logger")
        self.assertEqual(result.returncode, 2)
        self.assertFalse(manifest["verified"])
        self.assertIn("require --firmware-bin or --dfu-package", result.stderr)

    def test_nrf52_logging_is_checked_inside_the_dfu_application(self):
        for body, accepted in [(b"packet logger", True), (b"no logger", False)]:
            archive = io.BytesIO()
            with zipfile.ZipFile(archive, "w") as package:
                package.writestr("manifest.json", json.dumps({"manifest": {
                    "application": {"bin_file": "app.bin"}}}))
                package.writestr("app.bin", body)
                # A marker elsewhere in the ZIP is not proof of running code.
                package.writestr("notes.txt", "packet logger")
            result, manifest = self.run_checker(
                b"packet logger", "--platform", "NRF52_PLATFORM",
                "--expect-application", "logging.usb.packets=packet logger",
                artifacts={"dfu-package": archive.getvalue()})
            self.assertEqual(result.returncode, 0 if accepted else 1, result.stderr)
            self.assertEqual(manifest["verified"], accepted)

    def ota_artifacts(self, *, second_slot=True, image_size=48):
        def entry(kind, subtype, address, size):
            return struct.pack("<HBBII16sI", 0x50AA, kind, subtype,
                               address, size, b"test", 0)
        table = entry(1, 0, 0xe000, 0x2000) + entry(0, 0x10, 0x10000, 64)
        if second_slot:
            table += entry(0, 0x11, 0x20000, 64)
        return {"firmware-bin": b"x" * image_size, "partitions": table}

    def test_seeder_does_not_count_as_self_update(self):
        result, manifest = self.run_checker(
            b"ota folder on", "--require-ota", "--expect",
            "companion.usb_mota_source=ota folder on")
        self.assertEqual(result.returncode, 1)
        self.assertFalse(manifest["verified"])
        self.assertEqual(manifest["ota_update_methods"], [])

    def test_wifi_update_requires_two_slots(self):
        result, manifest = self.run_checker(
            b"uploader", "--require-ota", "--expect", "ota.update.wifi=uploader",
            artifacts=self.ota_artifacts(second_slot=False))
        self.assertEqual(result.returncode, 1)
        self.assertIn("ota_1", manifest["ota_update_evidence"])

    def test_esp32_full_lora_stages_metadata_in_the_smaller_slot(self):
        # Near 2 MiB the manifest extends into a second 4 KiB sector.
        slot_size = 0x1f0000
        identity = mota.FwIdent(1, 2, "ESP32")
        for smaller in (0, 1):
            for extra in (0, 1):
                with self.subTest(smaller=smaller, extra=extra):
                    table = self.ota_artifacts()["partitions"][:32]
                    for i in range(2):
                        size = slot_size if i == smaller else slot_size + 0x10000
                        table += struct.pack("<HBBII16sI", 0x50AA, 0, 16 + i,
                                             0x10000 + i * 0x200000, size, b"test", 0)
                    body = b"x" * (slot_size - 8192 + extra - mota.ENDF_LEN)
                    app = body + mota.build_endf(body, identity)
                    result, manifest = self.run_checker(
                        b"receiver", "--build-profile", "full", "--require-ota",
                        "--expect", "ota.update.lora=receiver",
                        artifacts={"firmware-bin": app, "partitions": table})
                    self.assertEqual(result.returncode, extra, result.stderr)
                    self.assertEqual(manifest["ota_update_verified"], extra == 0)
                    if extra:
                        self.assertIn("8192 aligned metadata bytes", result.stderr)

    def test_esp32_full_lora_requires_a_valid_trailer(self):
        result, manifest = self.run_checker(
            b"receiver", "--build-profile", "full", "--require-ota",
            "--expect", "ota.update.lora=receiver", artifacts=self.ota_artifacts())
        self.assertEqual(result.returncode, 1)
        self.assertIn("EndF", manifest["ota_update_evidence"])

    def test_wifi_update_must_fit_both_slots(self):
        result, manifest = self.run_checker(
            b"uploader", "--require-ota", "--expect", "ota.update.wifi=uploader",
            artifacts=self.ota_artifacts(image_size=65))
        self.assertEqual(result.returncode, 1)
        self.assertFalse(manifest["ota_update_verified"])

    def test_verified_wifi_update(self):
        result, manifest = self.run_checker(
            b"uploader", "--require-ota", "--expect", "ota.update.wifi=uploader",
            artifacts=self.ota_artifacts())
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertTrue(manifest["ota_update_verified"])
        self.assertEqual(manifest["ota_update_methods"], ["wifi"])

    def test_bluetooth_requires_a_real_dfu_package(self):
        result, manifest = self.run_checker(
            b"dfu", "--platform", "NRF52_PLATFORM", "--require-ota", "--expect",
            "ota.update.bluetooth=dfu")
        self.assertEqual(result.returncode, 1)
        archive = io.BytesIO()
        with zipfile.ZipFile(archive, "w") as package:
            package.writestr("manifest.json", json.dumps({"manifest": {
                "application": {"bin_file": "app.bin", "dat_file": "app.dat"}}}))
            package.writestr("app.bin", b"firmware")
            package.writestr("app.dat", b"init packet")
        result, manifest = self.run_checker(
            b"dfu", "--platform", "NRF52_PLATFORM", "--require-ota", "--expect",
            "ota.update.bluetooth=dfu", artifacts={"dfu-package": archive.getvalue()})
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(manifest["ota_update_methods"], ["bluetooth"])

    def test_usb_companion_can_report_no_self_update(self):
        result, manifest = self.run_checker(
            b"ota folder on", "--expect", "companion.usb_mota_source=ota folder on")
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertTrue(manifest["verified"])
        self.assertFalse(manifest["ota_update_verified"])

    def nrf_dfu(self, flags=16, *, receiver=True, corrupt=False, hardware="", target=0, trailer=b""):
        body = b"OTA: status" + (b"invalid in-place patch geometry" if receiver else b"source only")
        layout = mota.Nrf52Layout(0x26000, 0xED000, 0xED000, flags)
        body = mota.ensure_nrf52_layout(body + trailer, layout)
        image = body + mota.build_endf(body, mota.FwIdent(hw_id=hardware, target_id=target))
        if corrupt:
            image = b"X" + image[1:]
        archive = io.BytesIO()
        with zipfile.ZipFile(archive, "w") as package:
            package.writestr("manifest.json", json.dumps({"manifest": {
                "application": {"bin_file": "app.bin", "dat_file": "app.dat"}}}))
            package.writestr("app.bin", image)
            package.writestr("app.dat", b"init packet")
        return {"dfu-package": archive.getvalue()}

    def test_nrf52_lora_requires_packaged_receiver_and_valid_layout(self):
        for artifacts in [self.nrf_dfu(receiver=False), self.nrf_dfu(corrupt=True)]:
            result, manifest = self.run_checker(
                b"dfu invalid in-place patch geometry", "--platform", "NRF52_PLATFORM",
                "--require-ota", "--expect", "ota.update.bluetooth=dfu",
                "--expect", "ota.update.lora=invalid in-place patch geometry", artifacts=artifacts)
            self.assertEqual(result.returncode, 1)
            self.assertFalse(manifest["ota_update_verified"])
            self.assertNotIn("ota.update.lora", manifest["capabilities"])

    def test_separate_loaders_do_not_point_to_an_unrelated_release(self):
        for hw, flags, name in [
                ("GAT562_Mesh_Watch13", 4, "GATW13_DFU"), ("Meshtiny", 4, "MT001_DFU"),
                ("ThinkNode_M4", 16, "TNM4_DFU"), ("wio_wm1110", 16, "WM1110_OTA"),
                ("Nano_G2_Ultra", 4, "NANOG2_DFU"), ("muzi_base", 4, "MUZIB_DFU"),
                ("LilyGo_T-Echo_Card", 4, "LTECARD_DFU"), ("LilyGo_T_Impulse_Plus", 4, "LTIMP_DFU"),
                ("Heltec_mesh_solar", 16, "SOLARINT_DFU"), ("heltec_meshpocket_v2", 16, "MESH_PKT_V2_OTA"),
                ("heltec_rc52", 16, "RC52_DFU"), ("heltec_rc52_without_display", 16, "RC52_DFU")]:
            with self.subTest(hardware=hw):
                result, manifest = self.run_checker(
                    b"dfu invalid in-place patch geometry", "--platform", "NRF52_PLATFORM",
                    "--require-ota", "--expect", "ota.update.bluetooth=dfu",
                    "--expect", "ota.update.lora=invalid in-place patch geometry",
                    artifacts=self.nrf_dfu(flags, hardware=hw))
                self.assertEqual(result.returncode, 0, result.stderr)
                details = manifest["ota_update_requirements"]["lora"]
                if hw in ("ThinkNode_M4", "wio_wm1110"):
                    self.assertNotIn("bootloader_release", details)
                else:
                    self.assertTrue(details["bootloader_release"].endswith("v0.11.0-OTAFIX2.4.26"))
                self.assertIn(name, details["bootloader"])
                if hw == "ThinkNode_M4":
                    self.assertTrue(any("Compile-only" in note for note in details["notes"]))
                self.assertEqual(any("MOTARL01" in note for note in details["notes"]), flags == 16)

    def test_s140_requires_the_matching_role_record_and_tracker_loader(self):
        target = mota.target_id_for_env("MeshTracker_X1_room_server_lora_ota_no_external_sensors")
        for board, marker in ((0x5A100520, b"MCRFRM01"), (0x5A100520, mota.INSTALLER_MARKER),
                              (0x5A463120, b"MCRFRM01"), (0x5A100520, b"WRONGTAG")):
            with self.subTest(board=board, marker=marker):
                trailer = b"MCRFPK06" + struct.pack("<II", board, target) + marker
                result, manifest = self.run_checker(
                    b"dfu invalid in-place patch geometry", "--platform", "NRF52_PLATFORM",
                    "--require-ota", "--expect", "ota.update.bluetooth=dfu",
                    "--expect", "ota.update.lora=invalid in-place patch geometry",
                    artifacts=self.nrf_dfu(48, hardware="MeshTracker_X1", target=target, trailer=trailer))
                if board != 0x5A100520 or marker == b"WRONGTAG":
                    self.assertEqual(result.returncode, 1, result.stderr)
                    self.assertFalse(manifest["ota_update_verified"])
                    continue
                self.assertEqual(result.returncode, 0, result.stderr)
                details = manifest["ota_update_requirements"]["lora"]
                self.assertEqual(details["s140_recovery"], "MOTARL01")
                self.assertIn("LittleFS", details["bootloader"])
                self.assertNotIn("RAK", str(details))

    def test_nrf52_lora_reports_storage_specific_requirements(self):
        for flags, storage, types in [(16, "internal_flash_and_retained_ram", ["in_place_delta"]),
                                      (0, "internal_flash", ["in_place_delta"]),
                                      (4, "external_qspi", ["full", "in_place_delta"]),
                                      (48, "adaptive_internal_or_external_qspi", ["full", "in_place_delta"]),
                                      (32, "adaptive_internal_or_external_qspi", ["full", "in_place_delta"]),
                                      (1, "external_sd", ["full", "in_place_delta"])]:
            result, manifest = self.run_checker(
                b"dfu invalid in-place patch geometry", "--platform", "NRF52_PLATFORM",
                "--require-ota", "--expect", "ota.update.bluetooth=dfu",
                "--expect", "ota.update.lora=invalid in-place patch geometry", artifacts=self.nrf_dfu(flags))
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertEqual(manifest["ota_update_methods"], ["bluetooth", "lora"])
            details = manifest["ota_update_requirements"]["lora"]
            self.assertEqual(details["storage"], storage)
            self.assertEqual(details["package_types"], types)
            self.assertTrue(details["bootloader_release"].endswith("v0.11.0-OTAFIX2.4.11"))
            self.assertTrue(any("hardware-pending" in note for note in details["notes"]))
            if flags == 48:
                self.assertIn("adaptive OTAFIX", details["bootloader"])
                self.assertTrue(any("*_AUTO_DFU" in note for note in details["notes"]))
                self.assertFalse(any("self-update is unavailable" in note for note in details["notes"]))
            if flags == 32:
                self.assertTrue(any("flash-only" in note for note in details["notes"]))
                self.assertTrue(any("self-update are not compiled" in note for note in details["notes"]))
                self.assertFalse(any("needs the retained-RAM" in note for note in details["notes"]))

    def test_nrf52_full_companion_cannot_claim_lora_self_update(self):
        result, manifest = self.run_checker(
            b"invalid in-place patch geometry", "--platform", "NRF52_PLATFORM",
            "--target", "RAK_4631_companion_radio_full", "--require-ota",
            "--expect", "ota.update.lora=invalid in-place patch geometry", artifacts=self.nrf_dfu())
        self.assertEqual(result.returncode, 1)
        self.assertEqual(manifest["ota_update_methods"], [])


if __name__ == "__main__":
    unittest.main()
