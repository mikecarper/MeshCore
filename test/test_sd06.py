"""Check SD06 stack identities, on-radio encoder and signed return packages."""

from hashlib import sha256
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
LOADER = Path(os.environ.get("OTAFIX_ROOT", ROOT.parent / "Adafruit_nRF52_Bootloader_OTAFIX"))
sys.path.insert(0, str(ROOT / "tools/mota"))
sys.path.insert(0, str(ROOT / "examples/zephyr_rak3401"))
import sd06


class SD06(unittest.TestCase):
    def test_browser(self):
        checks = (ROOT / "docs/_javascript/lora_ota_checks.js").read_text()
        for target, hw, pages in sd06.BOARDS.values():
            self.assertIn(f"[0x{target:08X}, ['{hw}', {pages}]]", checks)
        for hw, board in sd06.VARIANTS.items():
            self.assertIn(f"['{hw}', 0x{sd06.BOARDS[board][0]:08X}]", checks)

    @unittest.skipUnless((LOADER / "lib/softdevice").exists(), "set OTAFIX_ROOT to check the return CLI")
    def test_return_cli_records_the_requested_board(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "return.mota"
            version = "s140_nrf52_6.1.1"
            result = subprocess.check_output([
                sys.executable, "examples/zephyr_rak3401/package_sd06_return.py",
                "--board", "wiscore_rak4631_auto", "--s140",
                LOADER / "lib/softdevice" / version / (version + "_softdevice.hex"),
                "--out", path], cwd=ROOT, text=True)
            self.assertIn("target=5A463122  MID=0A058357", result)
            self.assertEqual(int.from_bytes(path.read_bytes()[11:15], "little"), 0x5A463122)

    @unittest.skipUnless((LOADER / "tools/sd06_boards.mk").exists(), "set OTAFIX_ROOT to check loader records")
    def test_board_table_and_return_files(self):
        from cryptography.hazmat.primitives.asymmetric.ed25519 import Ed25519PrivateKey
        import package_sd06_return as package
        records = re.findall(r"^SD06_(\w+) := (0x\w+)$", (LOADER / "tools/sd06_boards.mk").read_text(), re.M)
        self.assertEqual({name: int(t, 16) for name, t in records},
                         {name: v[0] for name, v in sd06.BOARDS.items()})
        self.assertEqual(len(sd06.TARGETS), 28)
        key = Ed25519PrivateKey.generate()
        paths = {pages: LOADER / f"lib/softdevice/s140_nrf52_{v}/s140_nrf52_{v}_softdevice.hex"
                 for pages, (v, _, _) in package.STACKS.items()}
        for name, (target, _, pages) in sd06.BOARDS.items():
            data = package.package(name, paths[pages], key)
            self.assertEqual(int.from_bytes(data[11:15], "little"), target + 2)
        with self.assertRaises(ValueError):
            package.package("heltec_t096", paths[38], key)

    @unittest.skipUnless((LOADER / "src/ota_s140_encoder.h").exists(), "set OTAFIX_ROOT for S140")
    def test_receiver_encoder(self):
        from intelhex import IntelHex
        self.assertEqual((ROOT / "src/helpers/ota/ota_s140_encoder.h").read_bytes(),
                         (LOADER / "src/ota_s140_encoder.h").read_bytes())
        hexfile = LOADER / "lib/softdevice/s140_nrf52_6.1.1/s140_nrf52_6.1.1_softdevice.hex"
        raw = IntelHex(str(hexfile)).tobinstr(start=4096, size=37 * 4096)
        with tempfile.TemporaryDirectory() as directory:
            binary = Path(directory) / "encode"
            subprocess.run(["cc", "-Isrc", "-O2", "-Wall", "-Werror", "test/fixtures/sd06_encode.c",
                            "-o", binary], cwd=ROOT, check=True)
            data = subprocess.check_output([binary], input=raw)
            self.assertEqual(sha256(data).hexdigest(), "b9f167212af5e7f2126e9f7c6edf44119306261b8972c5997a7515d5ab6a4634")


if __name__ == "__main__":
    unittest.main()
