"""Exercise the WM1110 first-install image and its flash boundaries."""

import json
import os
from pathlib import Path
import struct
import sys
import tempfile
import unittest
import zipfile

from intelhex import IntelHex

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools/mota"))
import package_wm1110_swd as swd
import motalib as ml


class FirstFlash(unittest.TestCase):
    def setUp(self):
        work = tempfile.TemporaryDirectory()
        self.addCleanup(work.cleanup)
        self.work = Path(work.name)
        self.application = self.work / "app.zip"

    def write(self, *, entry=0x27009, board=swd.RECOVERY, hw=swd.HARDWARE, extra=False, corrupt=False):
        target = ml.target_id_for_env("wio_wm1110_repeater")
        code = struct.pack("<II", 0x20030000, entry) + bytes(504)
        tail = struct.pack("<II8s", board, target, b"MCRFRM01")
        body = ml.ensure_nrf52_layout(code + tail, ml.Nrf52Layout(0x27000, 0xED000, 0xED000, 16))
        app = body + ml.build_endf(body, ml.FwIdent(0x01130003, target, hw))
        manifest = {"application": {"bin_file": "firmware.bin"}}
        if extra:
            manifest["softdevice"] = {}
        with zipfile.ZipFile(self.application, "w") as out:
            out.writestr("manifest.json", json.dumps({"manifest": manifest}))
            out.writestr("firmware.bin", app if not corrupt else app[:8] + b"x" + app[9:])
        return app

    def test_role_geometry_and_endf(self):
        self.assertEqual(self.write(), swd.application(self.application))
        for case in (dict(entry=0x27008), dict(entry=0xF4001), dict(board=0x5A000220),
                     dict(hw="Heltec_tower_v2"), dict(extra=True), dict(corrupt=True)):
            with self.subTest(case=case), self.assertRaises(ValueError):
                self.write(**case)
                swd.application(self.application)

    def test_valid_bank_settings(self):
        settings = swd.boot_settings(b"123456789")
        self.assertEqual(len(settings), 32)
        self.assertEqual(struct.unpack("<HHHHIIIII", settings[:28]), (1, 0x29b1, 255, 1, 9, 0, 0, 0, 0))
        crc, inv = struct.unpack("<HH", settings[28:])
        self.assertEqual(crc ^ inv, 0xffff)

    @unittest.skipUnless(os.getenv("OTAFIX_SD06_BUILDS"), "requires compiled OTAFIX HEX files")
    def test_combined_swd_ranges(self):
        root = Path(os.getenv("OTAFIX_ROOT", ROOT.parent / "Adafruit_nRF52_Bootloader_OTAFIX"))
        stack = root / "lib/softdevice/s140_nrf52_7.3.0/s140_nrf52_7.3.0_softdevice.hex"
        loader = Path(os.environ["OTAFIX_SD06_BUILDS"]) / swd.BOARD / "bootloader.hex"
        app = self.write()
        flash = swd.combine(stack, loader, self.application)
        self.assertEqual(flash.gets(swd.APP, len(app)), app)
        self.assertEqual(flash.gets(swd.SETTINGS, 32), swd.boot_settings(app))
        self.assertEqual(flash.gets(swd.UICR, 8), struct.pack("<II", swd.LOADER, swd.PARAMS))
        self.assertTrue(all(hi <= swd.APP + len(app) or swd.LOADER <= lo < hi <= swd.PARAMS or
                            (lo, hi) in ((swd.SETTINGS, swd.SETTINGS + 32), (swd.UICR, swd.UICR + 8))
                            for lo, hi in flash.segments()))
        for addr in (swd.UICR, swd.LOADER, 0xED000):
            bad = IntelHex(str(loader))
            bad[addr] ^= 0x01
            path = self.work / "bad.hex"
            bad.write_hex_file(str(path))
            with self.subTest(address=addr), self.assertRaises(ValueError):
                swd.combine(stack, path, self.application)
        with self.assertRaisesRegex(ValueError, "S140 7.3.0"):
            swd.combine(loader, loader, self.application)


if __name__ == "__main__":
    unittest.main()
