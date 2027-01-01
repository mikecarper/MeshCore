"""Check LoRa receiver selection, the internal SD06 overlay and qualification artifacts."""

import configparser
import hashlib
import json
import os
from pathlib import Path
import sys
import tempfile
import unittest
import zipfile

from intelhex import IntelHex

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools/mota"))
import build_sd06_receivers as build
import motalib as ml
import sd06


class Receivers(unittest.TestCase):
    def test_migration_uses_paired_ids_and_internal_staging(self):
        inventory = (ROOT / "tools/mota/nrf52_internal_bootloader_targets.txt").read_text().splitlines()
        for name in ("PCA10056", "RAK_4631", "LilyGo_T-Echo-Lite"):
            self.assertIn(name + "_repeater_sd06", inventory)
        for target, hardware, _ in sd06.BOARDS.values():
            self.assertEqual(ml.target_id_for_env(hardware + "_repeater_sd06"), target)
        self.assertEqual(ml.target_id_for_env("RAK_4631_repeater_sd06"), 0x5A463120)
        with self.assertRaises(ValueError):
            ml.target_id_for_env("unregistered_repeater_sd06")
        name = "RAK_4631_repeater_lora_ota_no_external_sensors"
        self.assertEqual(ml.target_id_for_env(name), int.from_bytes(hashlib.sha256(name.encode()).digest()[:4], "little"))

    def test_standalone_covers_every_internal_receiver_board(self):
        inventory = ROOT / "tools/mota/nrf52_internal_bootloader_targets.txt"
        boards = {ml.hardware_id_for_env(line) for line in inventory.read_text().splitlines()
                  if line and not line.startswith("#")}
        covered = set()
        for board in build.INTERNAL:
            with self.subTest(board=board):
                self.assertEqual(build.storage_for(board, internal=True), "sd06")
                loader = build.loader_for(board)
                target, hw, pages = sd06.BOARDS[loader]
                if board in sd06.VARIANTS:
                    hw = board
                config = {"env:" + build.base_env(board): {"build_flags": ["-D RADIO_PIN=7"]},
                          "sd06_receiver": {"build_flags": "-D MESH_GP37_STANDARD_PACK=1"}}
                name, overlay = build.receiver_config(board, config, internal=True)
                self.assertEqual(ml.hardware_id_for_env(name), hw)
                self.assertEqual(ml.target_id_for_env(name), target)
                self.assertEqual(sd06.receiver_pages(target, hw), pages)
                self.assertIsNone(sd06.receiver_pages(target+1, hw))
                if board in sd06.VARIANTS:
                    self.assertIn(f"""-D MOTA_HW_ID='"{hw}"'""", overlay)
                    self.assertIn(f"extends = env:{build.base_env(board)}", overlay)
                covered.add(hw)
        self.assertEqual(covered, boards | {"Heltec_t114_without_display"})
        self.assertEqual(build.base_env("Heltec_t114_without_display"), build.base_env("heltec_t114"))
        with self.assertRaisesRegex(ValueError, "no internal"):
            build.storage_for("unknown", internal=True)
        for key in ("MESHCORE_NRF52_INSTALLER_APP", "MESHCORE_NRF52_EMBED_BOOTLOADER"):
            with self.assertRaisesRegex(ValueError, "without an installer"):
                build.build_environment({key:"1"}, "heltec_t096", "sd06", "Heltec_t096_repeater_sd06")

    def test_tracker_pro_keeps_ota_in_full_sensor_repeater(self):
        name = build.base_env("GAT562_Mesh_Tracker_Pro")
        self.assertEqual(name, "GAT562_Mesh_Tracker_Pro_repeater")
        config = configparser.ConfigParser(interpolation=None, inline_comment_prefixes=(";",))
        config.read(ROOT / "variants/gat562_mesh_tracker_pro/platformio.ini")
        flags = config["env:" + name]["build_flags"]
        self.assertNotIn("-UENABLE_OTA", flags)
        self.assertNotIn("DISABLE_LORA_OTA", flags)
        self.assertNotIn("no_external_sensors", flags)
        inventory = (ROOT / "tools/mota/nrf52_internal_bootloader_targets.txt").read_text()
        self.assertIn(name, inventory.splitlines())

    def test_default_storage(self):
        self.assertCountEqual(build.RECEIVERS, sd06.BOARDS)
        self.assertEqual(len(build.RECEIVERS), 28)
        external = {
            "t1000_e": "t1000e_repeater_lora_ota_no_external_sensors",
            "meshtracker_x1": "MeshTracker_X1_repeater",
            "pca10056": "PCA10056_repeater",
            "lilygo_techo": "LilyGo_T-Echo_repeater",
            "lilygo_techo_lite": "LilyGo_T-Echo-Lite_repeater_lora_ota",
            "sensecap_solar_p1": "SenseCap_Solar_repeater",
            "thinknode_m1": "ThinkNode_M1_repeater",
            "thinknode_m6": "ThinkNode_M6_repeater",
            "wio_tracker_l1": "WioTrackerL1_repeater",
            "xiao_nrf52840_ble": "Xiao_nrf52_repeater",
        }
        auto = {
            "wiscore_rak3401_auto": "RAK_3401_repeater_unified_lora_ota",
            "wiscore_rak4631_auto": "RAK_4631_repeater_unified_lora_ota",
            "heltec_mesh_tower_v2_sdcard": "Heltec_tower_v2_sdcard_repeater_lora_ota_no_external_sensors",
        }
        for board in build.RECEIVERS:
            with self.subTest(board=board):
                if board in external:
                    storage = "qspi-littlefs" if board in ("t1000_e", "meshtracker_x1") else "qspi"
                    self.assertEqual(build.storage_for(board), storage)
                    self.assertEqual(build.receiver_config(board, {}), (external[board], ""))
                    with self.assertRaisesRegex(ValueError, "no-media"):
                        build.receiver_config(board, {}, no_media=True)
                elif board in auto:
                    self.assertEqual(build.storage_for(board), "auto")
                    self.assertEqual(build.receiver_config(board, {}), (auto[board], ""))
                else:
                    self.assertEqual(build.storage_for(board), "sd06")
        with self.assertRaisesRegex(ValueError, "no LoRa receiver"):
            build.receiver_config("unknown", {})

    def test_release_flags_do_not_force_internal_staging(self):
        clean = {"PATH": os.environ["PATH"], "HOME": os.environ.get("HOME", "")}
        for board, blocks, rules in (("wiscore_rak3401_auto", 2, 47), ("wiscore_rak4631_auto", 1, 59)):
            name, _ = build.receiver_config(board, {})
            env = build.build_environment(clean, board, "auto", name)
            flags = env["PLATFORMIO_BUILD_FLAGS"].split()
            self.assertIn(f"-DOTA_FETCH_PIPELINE={blocks}", flags)
            self.assertIn(f"-DFLOOD_PACKET_FILTER_SLOTS={rules}", flags)
            self.assertIn("-DMESH_RAK_COMPACT_SENSORS=1", flags)
            self.assertNotIn("MESHCORE_NRF52_INTERNAL_BOOTLOADER_UPDATE", env)
        for board in ("pca10056", "t1000_e", "heltec_mesh_tower_v2_sdcard"):
            name, _ = build.receiver_config(board, {})
            env = build.build_environment(clean, board, build.storage_for(board), name)
            self.assertEqual(env, clean)
        env = build.build_environment(clean, "heltec_t096", "sd06", "Heltec_t096_repeater_sd06")
        self.assertEqual(env["MESHCORE_NRF52_INTERNAL_BOOTLOADER_UPDATE"], "1")

    def test_overlay(self):
        for board in build.RECEIVERS:
            no_media = board in build.ADAPTIVE
            if build.storage_for(board, no_media) != "sd06":
                continue
            target, hw, pages = sd06.BOARDS[board]
            with self.subTest(board=board):
                flags = ["-D RADIO_PIN=7", "-D OTA_LOCAL_TARGET_ID=0x123", "-D OTA_LOCAL_TARGET_NAME=old",
                         "-D ST7735_BUFFER_COLOR_DEPTH=8"]
                config = {"env:" + build.base_env(board): {"build_flags": flags},
                          "sd06_receiver": {"build_flags": "-D MOTA_PREAPP_PAGES=37\n-D MESH_GP37_STANDARD_PACK=1"}}
                name, ini = build.receiver_config(board, config, no_media)
                self.assertTrue(name.endswith("_repeater_sd06"))
                if board == "wiscore_rak4631_auto":
                    self.assertEqual(ini, "")
                    continue
                self.assertIn("extends = env:" + build.base_env(board), ini)
                self.assertIn("-D RADIO_PIN=7", ini)
                self.assertNotIn("OTA_QSPI_", ini)
                self.assertNotIn("OTA_LOCAL_TARGET_NAME", ini)
                for flag in ("-D OTA_QSPI_STORE=1", "-D OTA_SD_STORE=1"):
                    config["env:" + build.base_env(board)]["build_flags"] = flags + [flag]
                    with self.assertRaisesRegex(ValueError, "external storage"):
                        build.receiver_config(board, config, no_media)
                self.assertIn(f"board_upload.maximum_size = {0xED000 - 4096 * (pages + 1)}", ini)
                self.assertIn(f"s140_v{6 if pages == 37 else 7}.ld", ini)
                for macro, value in (("MOTA_TARGET_ID", f"0x{target:08X}"),
                                     ("OTA_LOCAL_TARGET_ID", f"0x{target:08X}"),
                                     ("MOTA_PREAPP_PAGES", pages)):
                    self.assertEqual(ini.count(f"-D {macro}="), 1)
                    self.assertIn(f"-D {macro}={value}", ini)
                depth = 4 if board in ("heltec_t096", "heltec_t1") else 8
                self.assertEqual(ini.count("ST7735_BUFFER_COLOR_DEPTH="), 1)
                self.assertIn(f"ST7735_BUFFER_COLOR_DEPTH={depth}", ini)

    def test_pca10056_shield_and_application_identity(self):
        target, hardware, pages = sd06.BOARDS["pca10056"]
        name, overlay = build.receiver_config("pca10056", {})
        self.assertEqual(name, hardware + "_repeater")
        self.assertNotEqual(ml.target_id_for_env(name), target)
        self.assertFalse(overlay)
        config = configparser.ConfigParser(interpolation=None)
        config.read(ROOT / "variants/pca10056/platformio.ini")
        receiver = config["env:" + name]
        env = config[receiver["extends"]]
        self.assertEqual(env["board"], "nrf52840_dk_adafruit")
        self.assertEqual(env["extends"], "nrf52_lora_ota")
        self.assertEqual(env["board_build.ldscript"], "boards/nrf52840_s140_v6.ld")
        self.assertEqual(int(env["board_upload.maximum_size"]), 0xED000 - (pages + 1) * 4096)
        self.assertIn("${pca10056_repeater_base.build_flags}", receiver["build_flags"])
        radio = "${pca10056_radio.build_flags}"
        self.assertIn(radio, env["build_flags"].splitlines())
        companion = config["env:PCA10056_companion_radio_full"]["build_flags"]
        self.assertIn(radio, companion.splitlines())
        common = config["pca10056_radio"]["build_flags"]
        flags = (env["build_flags"] + receiver["build_flags"]).replace(radio, common).splitlines()
        companion_flags = companion.replace(radio, common).splitlines()
        self.assertIn("${nrf52_qspi_ota.build_flags}", flags)
        self.assertNotIn("${sd06_receiver.build_flags}", flags)
        self.assertFalse(any("MOTA_TARGET_ID" in flag or "OTA_QSPI_BOOTLOADER_UPDATE" in flag for flag in flags))
        # SX1262MB2DAS A0, D3, D5, D7, D8, D11, D12 and D13 on the Nordic DK.
        for key, value in {
                "P_LORA_RESET": 3, "P_LORA_BUSY": 36, "P_LORA_DIO_1": 38,
                "P_LORA_NSS": 40, "SX126X_POWER_EN": 42, "P_LORA_MOSI": 45,
                "P_LORA_MISO": 46, "P_LORA_SCLK": 47, "SX126X_DIO2_AS_RF_SWITCH": "true",
                "SX126X_DIO3_TCXO_VOLTAGE": 0, "OTA_QSPI_SCK_FREQUENCY": "NRF_QSPI_FREQ_32MDIV4",
                "OTA_QSPI_EXPECTED_JEDEC_ID": "0xC22817UL", "OTA_QSPI_EXPECTED_SIZE": "8388608UL"}.items():
            for role_flags in (flags, companion_flags):
                self.assertEqual([f for f in role_flags if f.startswith(f"-D {key}=")], [f"-D {key}={value}"])
        lab = config["env:" + name + "_sd06"]["build_flags"]
        self.assertIn(f"-D MOTA_TARGET_ID=0x{target:08X}", lab)
        self.assertNotIn("nrf52_qspi_ota", lab)

    def test_tracker_files_require_external_storage(self):
        with tempfile.TemporaryDirectory() as temp:
            path = Path(temp)
            elf = b"linked image"
            (path / "firmware.elf").write_bytes(elf)
            (path / "firmware.memory.json").write_text(json.dumps({
                "passed": True, "elf_sha256": hashlib.sha256(elf).hexdigest(),
                "available_internal_bytes": 90000, "required_heap_bytes": 87000}))
            hybrid = ml.NRF52_LAYOUT_FLAG_HYBRID_RAM
            auto = hybrid | ml.NRF52_LAYOUT_FLAG_AUTO_STORE
            file = b"/.meshcore-update.mota"
            for board, marker in (("t1000_e", b"MCT1OTA1"), ("meshtracker_x1", b"MCX1OTA1")):
                with self.subTest(board=board):
                    lab, hw, _ = sd06.BOARDS[board]
                    target = ml.target_id_for_env(build.base_env(board))

                    def write(code, flags=auto, app=target):
                        layout = ml.Nrf52Layout(0x27000, 0xED000, 0xED000, flags)
                        body = ml.ensure_nrf52_layout(bytes(512) + code, layout)
                        image = body + ml.build_endf(body, ml.FwIdent(0x01130000, app, hw))
                        with zipfile.ZipFile(path / "firmware.zip", "w") as out:
                            out.writestr("manifest.json", json.dumps({"manifest": {"application": {"bin_file": "fw.bin"}}}))
                            out.writestr("fw.bin", image)
                        firmware = IntelHex()
                        firmware.frombytes(image, offset=0x27000)
                        firmware.write_hex_file(str(path / "firmware.hex"))

                    write(marker + file)
                    self.assertEqual(build.verify(board, path)["storage"], "qspi-littlefs")
                    for code in (marker, file, marker + file + b"MCRFPK06", marker + file + sd06.REMOVAL):
                        write(code)
                        with self.assertRaisesRegex(ValueError, "marker"):
                            build.verify(board, path)
                    for flags, app in ((hybrid, target), (auto, lab), (ml.NRF52_LAYOUT_FLAG_QSPI, target)):
                        write(marker + file, flags, app)
                        with self.assertRaisesRegex(ValueError, "identity"):
                            build.verify(board, path)

    def test_tower_requires_role_aware_auto_layout(self):
        board = "heltec_mesh_tower_v2_sdcard"
        recovery, hw, _ = sd06.BOARDS[board]
        target = ml.target_id_for_env(sd06.TOWER_SD)
        with tempfile.TemporaryDirectory() as temp:
            path = Path(temp)
            elf = b"linked image"
            (path / "firmware.elf").write_bytes(elf)
            (path / "firmware.memory.json").write_text(json.dumps({
                "passed": True, "elf_sha256": hashlib.sha256(elf).hexdigest(),
                "available_internal_bytes": 90000, "required_heap_bytes": 87000}))

            def write(board_id=recovery, flags=48):
                layout = ml.Nrf52Layout(0x26000, 0xED000, 0xED000, flags)
                record = board_id.to_bytes(4, "little") + target.to_bytes(4, "little")
                body = ml.ensure_nrf52_layout(bytes(512) + b"MCRFPK06" + record + ml.INSTALLER_MARKER, layout)
                image = body + ml.build_endf(body, ml.FwIdent(0x01130003, target, hw))
                with zipfile.ZipFile(path / "firmware.zip", "w") as out:
                    out.writestr("manifest.json", json.dumps({"manifest": {"application": {"bin_file": "fw.bin"}}}))
                    out.writestr("fw.bin", image)
                firmware = IntelHex()
                firmware.frombytes(image, offset=0x26000)
                firmware.write_hex_file(str(path / "firmware.hex"))

            write()
            self.assertEqual(build.verify(board, path)["storage"], "auto")
            write(0x5A102320)
            with self.assertRaisesRegex(ValueError, "marker"):
                build.verify(board, path)
            write(flags=1)
            with self.assertRaisesRegex(ValueError, "layout"):
                build.verify(board, path)

    def test_reject_mismatched_outputs(self):
        with tempfile.TemporaryDirectory() as temp:
            path = Path(temp)
            elf = b"linked image"
            (path / "firmware.elf").write_bytes(elf)
            memory = {"passed": True, "elf_sha256": hashlib.sha256(elf).hexdigest(),
                      "available_internal_bytes": 90000, "required_heap_bytes": 87000}
            (path / "firmware.memory.json").write_text(json.dumps(memory))
            board = "heltec_t096"
            target, hw, pages = sd06.BOARDS[board]
            layout = ml.Nrf52Layout(0x26000, 0xED000, 0xED000, ml.NRF52_LAYOUT_FLAG_HYBRID_RAM)
            ident = ml.FwIdent(0x01130000, target, hw)

            def write(marker=sd06.REMOVAL, size=512, pack=b"MCRFPK06"):
                body = ml.ensure_nrf52_layout(bytes(size) + pack + marker, layout)
                image = body + ml.build_endf(body, ident)
                with zipfile.ZipFile(path / "firmware.zip", "w") as out:
                    out.writestr("manifest.json", json.dumps({"manifest": {"application": {"bin_file": "fw.bin"}}}))
                    out.writestr("fw.bin", image)
                firmware = IntelHex()
                firmware.frombytes(image, offset=0x26000)
                firmware.write_hex_file(str(path / "firmware.hex"))
                return firmware

            firmware = write()
            self.assertEqual(build.verify(board, path)["ram_free"], 3000)
            with self.assertRaisesRegex(ValueError, "missing defrag"):
                build.verify(board, path, internal=True)
            with self.assertRaisesRegex(ValueError, "identity"):
                build.verify("heltec_t114", path)
            for offset in (0x26000, 0xF4000):
                with self.subTest(offset=offset):
                    firmware[offset] = 0x45
                    firmware.write_hex_file(str(path / "firmware.hex"))
                    with self.assertRaisesRegex(ValueError, "HEX"):
                        build.verify(board, path)
                    firmware = write()
            write(pack=b"")
            with self.assertRaisesRegex(ValueError, "marker"):
                build.verify(board, path)
            write(marker=b"")
            with self.assertRaisesRegex(ValueError, "marker"):
                build.verify(board, path)
            write(size=sd06.app_limit(pages))
            with self.assertRaisesRegex(ValueError, "size"):
                build.verify(board, path)
            write()
            (path / "firmware.elf").write_bytes(elf + b"changed")
            with self.assertRaisesRegex(ValueError, "RAM"):
                build.verify(board, path)


if __name__ == "__main__":
    unittest.main()
