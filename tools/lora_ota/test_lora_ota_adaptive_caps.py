"""Read-only capability fallback for deployed adaptive storage diagnostics."""

import argparse
import contextlib
import io
import unittest
from unittest import mock

import lora_ota as ota


class AdaptiveBootloaderCapsTests(unittest.TestCase):
    prefix = "self body=100 image=156 base_hash=0011223344556677 | maxblk:2048 | "

    def test_only_rebuild_with_exact_live_settings_estimate_when_needed(self):
        command = ["motatool", "build"]
        error = ota.OtaError("in-place: container exceeds authenticated hybrid flash/RAM staging")
        probe = mock.Mock(return_value="OTA RAM: hybrid=1 abi=1 record=72 arena=65536 spill=28672")
        with mock.patch.object(ota, "run_checked", side_effect=["fit", error, "rebuilt"]) as run:
            self.assertEqual(ota.build_mota_checked(command, 60, probe), "fit")
            probe.assert_not_called()
            self.assertEqual(ota.build_mota_checked(command, 60, probe), "rebuilt")
            self.assertEqual(run.call_args.args[0], command + ["--settings-spill", "28672"])
            probe.assert_called_once()
        with mock.patch.object(ota, "run_checked", side_effect=error) as run:
            for suffix in ("", " spill=0", " spill=1", " spill=36864", " spill=4096 spill=4096"):
                with self.assertRaises(ota.OtaError):
                    ota.build_mota_checked(command, 60, lambda: "OTA RAM: hybrid=1 abi=1 record=72 arena=65536" + suffix)
            self.assertEqual(run.call_count, 5)

    def test_preapp_retry_requires_exact_live_profile_and_two_separate_estimates(self):
        command = ["motatool", "build"]
        error = ota.OtaError("exceeds authenticated hybrid flash/RAM staging")
        prefix = "> OTA RAM: hybrid=1 abi=1 record=72 arena=65536 "
        valid = prefix + "spill=8192 preapp=98304"
        with mock.patch.object(ota, "run_checked", side_effect=[error, "rebuilt"]) as run:
            read = mock.Mock(return_value=valid)
            self.assertEqual(ota.build_mota_checked(
                command, 60, read, allowed_preapp=98304), "rebuilt")
            self.assertEqual(run.call_args.args[0], command + [
                "--settings-spill", "8192", "--preapp-spill", "98304"])
            read.assert_called_once()
        for reply, eligible in [
            (valid, False),
            (valid.replace("abi=1", "abi=2"), True),
            (valid.replace("8192", "4096"), True),
            (valid.replace("8192", "32769"), True),
            (prefix + "preapp=98304", True),
            (prefix + "preapp=98304 spill=8192", True),
            (valid + " preapp=98304", True),
            (valid + "\nspill=8192", True),
            (prefix + "spill=8192 preapp=098304", True),
            (prefix + "spill=8192 preapp=45056", True),
            (prefix + "spill=8192 preapp=65536", True),
            (prefix + "spill=8192 preapp=94208", True),
            (prefix + "spill=8192 preapp=98303", True),
            (prefix + "spill=8192 preapp=98305", True),
        ]:
            with self.subTest(reply=reply, eligible=eligible), mock.patch.object(
                ota, "run_checked", side_effect=error
            ) as run:
                with self.assertRaises(ota.OtaError):
                    ota.build_mota_checked(command, 60, lambda: reply, allowed_preapp=98304 if eligible else 0)
                run.assert_called_once()

    def test_gp37_uses_only_live_capacity_and_exhausts_settings_first(self):
        command = ["motatool", "build"]
        error = ota.OtaError(ota.HYBRID_CAPACITY_ERROR)
        live = "OTA RAM: hybrid=1 abi=1 record=72 arena=65536 spill=24576 preapp=151552"
        settings = command + ["--settings-spill", "24576"]
        for results, expected in ((["fit"], command), ([error, "fit"], settings),
                                  ([error, error, "fit"], settings + ["--preapp-spill", "151552"])):
            read = mock.Mock(return_value=live)
            with mock.patch.object(ota, "run_checked", side_effect=results) as run:
                self.assertEqual(ota.build_mota_checked(command, 60, read, allowed_preapp=151552), "fit")
                self.assertEqual(run.call_args.args[0], expected)
                self.assertEqual(read.call_count, int(len(results) > 1))
        for bad in ("98304", "151551", "151553", "0151552", "151552 preapp=151552"):
            self.assertIsNone(ota.live_staging_spill(live.replace("151552", bad), allowed_preapp=151552))
        for profile in (0, 98304):
            self.assertIsNone(ota.live_staging_spill(live, allowed_preapp=profile))
        with mock.patch.object(ota, "run_checked", side_effect=error) as run:
            with self.assertRaises(ota.OtaError):
                ota.build_mota_checked(command, 60, lambda: live.split(" preapp=")[0], allowed_preapp=151552)
            self.assertEqual(run.call_args.args[0], settings)

    def test_gp37_low_ram_requires_live_suffix_and_matching_pair(self):
        prefix = "OTA RAM: hybrid=1 abi=1 record=72 arena=65536 spill=24576 "
        error = ota.OtaError(ota.HYBRID_CAPACITY_ERROR)
        for marker, flash in [(b"MCRFPK04", 49152), (b"MCRFPK05", 49152),
                              (b"MCRFLR20", 98304), (b"MCRFLR20", 151552)]:
            suffix = "" if marker == b"MCRFPK04" else " lowram=20480"
            total = flash + (20480 if suffix else 0)
            live = prefix + f"preapp={flash}" + suffix
            allowed = ota.gp37_image_spills(marker)
            with mock.patch.object(ota, "run_checked", side_effect=[error, error, "fit"]) as run:
                self.assertEqual(ota.build_mota_checked(
                    ["build"], 60, lambda: live, allowed_preapp=allowed), "fit")
                self.assertEqual(run.call_args.args[0],
                                 ["build", "--settings-spill", "24576", "--preapp-spill", str(total)])
            ota.check_gp37_spill(24576 + total, live)
            with self.assertRaises(ota.OtaError):
                ota.check_gp37_spill(24577 + total, live)
            for invalid in (live + " lowram=20480", prefix + "lowram=20480",
                            prefix + f"preapp={flash} lowram=20481",
                            prefix + f"preapp={total} lowram=20480"):
                self.assertIsNone(ota.live_staging_spill(invalid, allowed_preapp=allowed))
            if suffix:
                self.assertIsNone(ota.live_staging_spill(live.split(" lowram=")[0], allowed_preapp=allowed))
                self.assertIsNone(ota.live_staging_spill(live, allowed_preapp=ota.GP37_RECOVERY_SPILLS))
        self.assertFalse(ota.gp37_image_spills(b"MCRFPK05 MCRFLR20"))

    def fixture(self, hw="RAK_3401", storage="internal", auto=False, **overrides):
        if hw == "Heltec_tower_v2":
            board, name, caps = 0x239A0071, "TOWER_V2_OTA", 0x09
            tail = f"store:{storage} | bootloader:apply OK"
        else:
            family = "3401" if hw == "RAK_3401" else "4631"
            board = 0x239A0029
            name = family + ("_AUTO_DFU" if auto else "_DFU")
            caps = 0x1E if auto else 0x0A
            tail = {
                "internal": "internal store:252K | bootloader: delta apply OK",
                "QSPI": "QSPI store:2048K | bootloader: QSPI apply OK",
                "SD": "SD store | bootloader: authenticated SD apply OK",
            }[storage]
        replies = {
            "ota status": (
                f"OTA | this fw 00112233 (100K) hw={hw} | target:1234ABCD | "
                f"maxblk:2048 | bl:{storage} blrc:00 | no download"
            ),
            "get bootloader.ver": "> OTAFIX2.4.11-preview.126",
            "ota self": self.prefix + tail,
            "ota bootloader status": self.boot_reply(board, name, caps),
            "ota stats": "OTA | fw v1.18.0.1",
        }
        replies.update(overrides)
        controller = mock.Mock()

        def remote(_target, command, **kwargs):
            value = replies[command]  # Any mutating or unexpected command fails.
            if command == "ota bootloader status":
                self.assertIs(kwargs.get("retry"), False)
            if isinstance(value, Exception):
                raise value
            return value

        controller.remote_command.side_effect = remote
        return controller

    @staticmethod
    def boot_reply(board=0x239A0029, name="3401_DFU", caps=0x0A, abi=3):
        target = ota.bootloader_library().bootloader_target_id(board, name)
        return (
            f"BL board={board:08X} target={target:08X} name={name} "
            f"crc=12345678 abi={abi} caps={caps:02X} | staged:none mid=- hash=-"
        )

    def query(self, controller, package_kind="application"):
        with contextlib.redirect_stdout(io.StringIO()) as output:
            result = ota.query_target(
                controller, argparse.Namespace(target="remote", package_kind=package_kind)
            )
        return result, output.getvalue()

    def test_adaptive_rak_internal_qspi_and_sd(self):
        for hw in ("RAK_3401", "RAK4631"):
            for storage in ("internal", "QSPI", "SD"):
                if hw == "RAK_3401" and storage == "SD":
                    continue
                for auto in (False, True):
                    with self.subTest(hw=hw, storage=storage, auto=auto):
                        controller = self.fixture(hw, storage, auto)
                        result, log = self.query(controller)
                        self.assertEqual(result.bootloader_abi, 3)
                        self.assertEqual(result.bootloader_codecs, 0x5)
                        self.assertEqual(result.nrf_sd, storage == "SD")
                        self.assertEqual(result.nrf_qspi, storage == "QSPI")
                        self.assertIsNone(result.boot_target_id)
                        self.assertIn("guaranteed codec subset 0x5", log)
                        self.assertIn("storage flags are independent", log)
                        self.assertEqual(
                            sum(c.args[1] == "ota bootloader status"
                                for c in controller.remote_command.call_args_list), 1,
                        )

    def test_adaptive_tower_sd_and_internal(self):
        for storage in ("SD", "internal"):
            with self.subTest(storage=storage):
                result, _ = self.query(self.fixture("Heltec_tower_v2", storage))
                self.assertEqual(result.bootloader_abi, 3)
                self.assertEqual(result.bootloader_codecs, 5)
                self.assertEqual(result.nrf_sd, storage == "SD")

    def test_internal_estimate_is_display_only_and_preserves_legacy_proof(self):
        for hw, tail, lookups in [
            ("RAK_3401", "internal store:164K | bootloader: delta apply OK", 1),
            ("Heltec_tower_v2", "store:internal | bootloader:apply OK", 1),
            ("RAK4631", "bootloader: apply OK (abi=3 codecs=0x5 stage=ED000)", 0),
        ]:
            for suffix in ("", " | est:176K", " | est:272K"):
                reply = self.prefix + tail + suffix
                controller = self.fixture(hw, **{"ota self": reply})
                target, log = self.query(controller)
                self.assertEqual(target.self_status, reply)
                self.assertEqual(target.bootloader_codecs, 5)
                self.assertEqual(sum(c.args[1] == "ota bootloader status"
                                     for c in controller.remote_command.call_args_list), lookups)
                self.assertEqual("same-size delta container capacity" in log, bool(suffix))
                self.assertNotIn("ota ram", [c.args[1] for c in controller.remote_command.call_args_list])

    def test_estimate_requires_a_known_internal_tail_and_whole_pages(self):
        tail = "internal store:164K | bootloader: delta apply OK"
        for bad in ("0", "0176", "+176", "175", "64", "980", "1234", "176K | est:176", "176 K"):
            with self.subTest(bad=bad), self.assertRaises(ota.OtaError):
                self.query(self.fixture(**{"ota self": self.prefix + tail + f" | est:{bad}K"}))
        for external in ("QSPI store:2048K | bootloader: QSPI apply OK",
                         "store:SD | bootloader:apply OK",
                         "bootloader: apply OK (abi=3 codecs=0x5 stage=D4000)"):
            with self.assertRaises(ota.OtaError):
                ota.staging_estimate_kib(self.prefix + external + " | est:176K")

    def test_direct_fields_remain_authoritative_without_fallback(self):
        controller = self.fixture(**{
            "ota self": self.prefix + "bootloader: apply OK (abi=2 codecs=0x4)",
            "ota bootloader status": AssertionError("unexpected fallback"),
        })
        result, log = self.query(controller)
        self.assertEqual((result.bootloader_abi, result.bootloader_codecs), (2, 4))
        self.assertNotIn("guaranteed codec subset", log)
        self.assertNotIn("ota bootloader status", [
            c.args[1] for c in controller.remote_command.call_args_list
        ])

    def test_guaranteed_subset_never_substitutes_for_bootloader_exact_mask(self):
        controller = self.fixture()
        with self.assertRaisesRegex(ota.OtaError, "bootloader packages require a directly reported"):
            self.query(controller, package_kind="bootloader")
        self.assertNotIn("ota bootloader status", [
            c.args[1] for c in controller.remote_command.call_args_list
        ])

    def test_generic_or_malformed_missing_fields_are_not_inferred(self):
        tails = (
            "bootloader: apply OK", "bootloader: SD apply OK",
            "internal store:252K | bootloader: delta apply OK (abi=bad codecs=0x5)",
            "internal store:252K | bootloader: delta apply OK extra",
            "internal store:0K | bootloader: delta apply OK",
            "internal store:252K | bootloader: NO delta apply",
            "storage unsafe: unavailable",
        )
        for tail in tails:
            with self.subTest(tail=tail):
                controller = self.fixture(**{"ota self": self.prefix + tail})
                with self.assertRaisesRegex(ota.OtaError, "ABI and codec mask.*upgrade the application"):
                    self.query(controller)
                self.assertNotIn("ota bootloader status", [
                    c.args[1] for c in controller.remote_command.call_args_list
                ])

    def test_hardware_and_storage_views_must_agree(self):
        for status in (
            "OTA | hw=RAK_3401 | target:1234ABCD | maxblk:2048 | bl:QSPI blrc:00",
            "OTA | hw=RAK_3401 hw=RAK4631 | target:1234ABCD | maxblk:2048 | bl:internal",
            "OTA | hw=RAK_3401 | target:1234ABCD | maxblk:2048 | bl:internal bl:QSPI",
        ):
            with self.subTest(status=status):
                with self.assertRaisesRegex(ota.OtaError, "conflicting hardware/storage"):
                    self.query(self.fixture(**{"ota status": status}))
        with self.assertRaisesRegex(ota.OtaError, "upgrade the application"):
            self.query(self.fixture(**{
                "ota status": "OTA | hw=OtherBoard | target:1234ABCD | maxblk:2048 | bl:internal",
            }))

    def test_unavailable_or_malformed_status_remains_failure(self):
        valid = self.boot_reply()
        for reply in (
            "Unknown command",
            "Bootloader update unavailable: installed embedded manifest/CRC is invalid",
            ota.TransmissionError("missing reply"),
            valid[:-1], valid + " unexpected", valid + "\n" + valid,
            valid.replace("staged:none mid=- hash=-", "staged:none mid=12345678 hash=-"),
            valid.replace("staged:none mid=- hash=-", "staged:ready mid=- hash=-"),
            valid.replace("crc=12345678", "crc=00000000"),
            valid.replace("crc=12345678", "crc=FFFFFFFF"),
        ):
            with self.subTest(reply=reply):
                with self.assertRaisesRegex(ota.OtaError, "upgrade the application"):
                    self.query(self.fixture(**{"ota bootloader status": reply}))

    def test_bootloader_identity_abi_and_primary_profile_are_checked(self):
        valid = self.boot_reply()
        for reply in (
            valid.replace("target=23818A80", "target=00000000"),
            self.boot_reply(board=0x239A0071, name="TOWER_V2_OTA", caps=9),
            self.boot_reply(name="4631_DFU"),
            self.boot_reply(name="OTHER_DFU"),
            self.boot_reply(abi=2), self.boot_reply(abi=65535),
            self.boot_reply(caps=4), self.boot_reply(caps=9),
            self.boot_reply(caps=0x1E), self.boot_reply(caps=0xFF),
        ):
            with self.subTest(reply=reply):
                with self.assertRaisesRegex(ota.OtaError, "upgrade the application"):
                    self.query(self.fixture(**{"ota bootloader status": reply}))

    def test_missing_version_does_not_replace_live_status_validation(self):
        for version in ("> unknown", "Unknown command", ota.OtaError("optional unavailable")):
            with self.subTest(version=version):
                result, _ = self.query(self.fixture(**{"get bootloader.ver": version}))
                self.assertEqual(result.bootloader_codecs, 5)
                with self.assertRaisesRegex(ota.OtaError, "upgrade the application"):
                    self.query(self.fixture(**{
                        "get bootloader.ver": version,
                        "ota bootloader status": "Unknown command",
                    }))


if __name__ == "__main__":
    unittest.main()
