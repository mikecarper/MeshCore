"""Offline GP16 packaging tests. No SDK, signer or board required."""

from argparse import Namespace
from contextlib import redirect_stdout
from dataclasses import replace
from hashlib import sha256
from io import StringIO
import os
from pathlib import Path
import struct
import tempfile
import unittest
from unittest.mock import patch

from intelhex import IntelHex

if __package__:
    from . import package_resident as pkg
else:
    import package_resident as pkg

ml = pkg.ml


def write_hex(path, address, data):
    ihex = IntelHex()
    ihex.puts(address, data)
    ihex.write_hex_file(str(path))


def app_image(board, total=1024, flags=0x10, reset=0x26009):
    layout = ml.Nrf52Layout(0x26000, 0xED000, 0xED000, flags)
    ident = ml.FwIdent(1, board.app_target, board.app_hw)
    body = struct.pack("<II", 0x20030000, reset).ljust(total - 80, b"\xff")
    body += ml.build_nrf52_layout(layout)
    return body + ml.build_endf(body, ident)


class TestResident(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        root = Path(temp.name)
        self.args = Namespace(board="rak3401", app=root / "app.hex", s140=root / "s140.hex",
                              zephyr=root / "zephyr.bin", key=root / "bench.key", out=root / "out")
        self.args.key.write_bytes(os.urandom(32))
        self.sd = b"test-S140".ljust(151552, b"\xff")
        write_hex(self.args.s140, 0, b"MBR".ljust(4096, b"\xff") + b"test-S140")
        # Only synthetic inputs use substitute pins. Each board has a distinct fixture.
        self.bins = {name: name.encode("ascii") for name in pkg.BOARDS}
        boards = {name: replace(board, zephyr_sha256=sha256(self.bins[name]).hexdigest())
                  for name, board in pkg.BOARDS.items()}
        for p in (patch.object(pkg, "BOARDS", boards),
                  patch.object(pkg, "S140_SHA256", sha256(self.sd).hexdigest())):
            p.start()
            self.addCleanup(p.stop)
        self.select("rak3401")

    def select(self, name):
        self.args.board = name
        self.args.zephyr.write_bytes(self.bins[name])
        self.board = pkg.BOARDS[name]
        self.app = app_image(self.board)
        write_hex(self.args.app, 0x26000, self.app)

    def test_both_boards(self):
        for name, tag in (("rak3401", 0x5A340100), ("t096", 0x5A009600)):
            with self.subTest(name=name):
                self.select(name)
                self.args.out = self.args.out.parent / name
                if name == "t096":
                    self.args.key.write_text(os.urandom(32).hex() + "\n", encoding="ascii")
                with redirect_stdout(StringIO()) as report:
                    pkg.package(self.args)
                pub = ml.ed25519_public_bytes(pkg.signing_key(self.args.key))
                header = (self.args.out / "resident.h").read_text(encoding="ascii").splitlines()
                self.assertIn(f"#define MOTA_RESIDENT_BOARD 0x{tag:08X}u", header)
                self.assertIn("#define MOTA_RESIDENT_APP_SIZE 1024u", header)
                self.check_digest(header, "APP", self.app)
                env = self.board.app_hw + "_repeater_lora_ota_no_external_sensors"
                self.assertEqual(self.board.app_target, ml.target_id_for_env(env))
                zephyr = self.bins[name].ljust(86016, b"\xff")
                for stem, target, offset, image in (("zephyr", tag + 1, 541, zephyr),
                                                    ("s140", tag + 2, 797, self.sd)):
                    raw = (self.args.out / (stem + ".mota")).read_bytes()
                    self.assertEqual(raw[offset:], image + b"vk496")
                    self.assertEqual(raw[201:205], b"\xff" * 4)
                    parsed = ml.parse_container(raw)
                    m = parsed.manifest
                    self.assertEqual(ml.verify(parsed, expect_pub=pub), [])
                    self.assertTrue(ml.verify(parsed, expect_pub=bytes(32)))
                    self.assertEqual((m.target_id, m.hw_id, m.fw_version),
                                     (target, ml.hw_id_bytes("RESIDENT_" + name.upper()), 1))
                    self.assertEqual((m.format_ver, m.flags, m.hash_algo, m.codec_id, m.block_size),
                                     (2, 3, 0x12, 0, 1024))
                    self.assertEqual(m.image_hash, sha256(image).digest())
                    normalized = raw[:201] + bytes(4) + raw[205:]
                    self.check_digest(header, stem.upper(), image)
                    self.check_digest(header, stem.upper() + "_FILE", normalized)
                    self.assertIn(sha256(normalized).hexdigest(), report.getvalue())
                    corrupt = bytearray(raw)
                    corrupt[offset] ^= 1
                    self.assertTrue(ml.verify(ml.parse_container(bytes(corrupt)), expect_pub=pub))

    def check_digest(self, header, label, data):
        initializer = ",".join(f"0x{b:02X}" for b in sha256(data).digest())
        self.assertIn(f"#define MOTA_RESIDENT_{label}_SHA {{{initializer}}}", header)

    def test_app_checks(self):
        for msg, image in (("wrong board", app_image(pkg.BOARDS["t096"])),
                           ("invalid EndF", self.app[:-56]),
                           ("invalid EndF", self.app[:8] + b"x" + self.app[9:]),
                           ("flash layout", app_image(self.board, flags=0)),
                           ("vectors", app_image(self.board, reset=0x1001)),
                           ("vectors", app_image(self.board, reset=0x26008))):
            with self.subTest(msg=msg), self.assertRaisesRegex(ValueError, msg):
                write_hex(self.args.app, 0x26000, image)
                pkg.package(self.args)
        self.assertFalse(self.args.out.exists())

    def test_app_limit_includes_endf(self):
        for size in (659456, 659457):
            # Represent the erased gap sparsely to keep this test small.
            image = app_image(self.board, total=size)
            ihex = IntelHex()
            ihex.puts(0x26000, image[:8])
            ihex.puts(0x26000 + size - 80, image[-80:])
            ihex.write_hex_file(str(self.args.app))
            if size == 659456:
                self.assertEqual(pkg.application(self.args.app, self.board), image)
            else:
                with self.assertRaisesRegex(ValueError, "659456"):
                    pkg.package(self.args)

    def test_rejects_other_board_and_modified_softdevice(self):
        self.args.zephyr.write_bytes(self.bins["t096"])
        with self.assertRaisesRegex(ValueError, "Zephyr"):
            pkg.package(self.args)
        self.args.zephyr.write_bytes(self.bins["rak3401"])
        write_hex(self.args.s140, 0x1000, b"bad")
        with self.assertRaisesRegex(ValueError, "S140"):
            pkg.package(self.args)
        self.assertFalse(self.args.out.exists())

    def test_seed_and_output_guards(self):
        with self.assertRaisesRegex(ValueError, "outside the checkout"):
            pkg.signing_key(Path(__file__))
        self.args.out.mkdir()
        header = self.args.out / "resident.h"
        header.write_bytes(b"old")
        with self.assertRaisesRegex(ValueError, "already exist"):
            pkg.package(self.args)
        self.assertEqual(header.read_bytes(), b"old")
        self.assertFalse((self.args.out / "zephyr.mota").exists())


if __name__ == "__main__":
    unittest.main()
