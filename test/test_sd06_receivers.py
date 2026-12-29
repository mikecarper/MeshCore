"""Exercise the SD06 build overlay and the files copied for qualification."""

import hashlib
import json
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
    def test_overlay(self):
        self.assertEqual(set(build.RECEIVERS), set(sd06.BOARDS) - {"pca10056"})
        for board in build.RECEIVERS:
            target, hw, pages = sd06.BOARDS[board]
            with self.subTest(board=board):
                flags = ["-D RADIO_PIN=7", "-D OTA_QSPI_STORE=1", "-D OTA_QSPI_BOOTLOADER_UPDATE=1",
                         "-D OTA_LOCAL_TARGET_ID=0x123", "-D OTA_LOCAL_TARGET_NAME=old",
                         "-D ST7735_BUFFER_COLOR_DEPTH=8"]
                config = {"env:" + build.base_env(board): {"build_flags": flags},
                          "sd06_receiver": {"build_flags": "-D MOTA_PREAPP_PAGES=37\n-D MESH_GP37_STANDARD_PACK=1"}}
                name, ini = build.receiver_config(board, config)
                self.assertTrue(name.endswith("_repeater_sd06"))
                if board in build.DEDICATED:
                    self.assertEqual(ini, "")
                    continue
                self.assertIn("extends = env:" + build.base_env(board), ini)
                self.assertIn("-D RADIO_PIN=7", ini)
                self.assertNotIn("OTA_QSPI_", ini)
                self.assertNotIn("OTA_LOCAL_TARGET_NAME", ini)
                self.assertIn("-D OTA_QSPI_STORE=1", flags)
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
