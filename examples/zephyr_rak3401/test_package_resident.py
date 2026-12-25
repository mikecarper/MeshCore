"""Offline GP24 and GP37 packaging tests. No SDK, signer or board required."""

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
GP37_TARGETS = (("rak3401", 0x5A340110), ("t096", 0x5A009610),
                ("gat562_30s", 0x5A056210), ("tower_v2", 0x5A000210))


def write_hex(path, address, data):
    ihex = IntelHex()
    ihex.puts(address, data)
    ihex.write_hex_file(str(path))


def app_image(board, total=1024, flags=0x10, reset=0x26009, marker=b"MCRFSD24"):
    layout = ml.Nrf52Layout(0x26000, 0xED000, 0xED000, flags)
    ident = ml.FwIdent(1, board.tag, board.app_hw)
    body = (struct.pack("<II", 0x20030000, reset) + marker).ljust(total - 80, b"\xff")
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
        vectors = struct.pack("<II", 0x20018000, 0x1009)
        self.bins = {name: vectors + name.encode("ascii") for name in pkg.GP37_BOARDS}
        boards = {name: replace(board, zephyr_sha256=sha256(self.bins[name]).hexdigest())
                  for name, board in pkg.BOARDS.items()}
        gp37 = {name: replace(board, zephyr_sha256=sha256(self.bins[name]).hexdigest())
                for name, board in pkg.GP37_BOARDS.items()}
        for p in (patch.object(pkg, "BOARDS", boards),
                  patch.object(pkg, "GP37_BOARDS", gp37),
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

    def test_extended_recovery_pair_selects_field_header_without_switches(self):
        board = pkg.GP37_BOARDS["rak3401"]
        zephyr = struct.pack("<II", 0x20030000, 0x1009) + b"recovery"
        self.args.zephyr.write_bytes(zephyr)
        pin = sha256(zephyr.ljust(pkg.ZEPHYR_SIZE, b"\xff")).digest()
        marker = b"MCRFSD37 MCRFDFU1 MCRFLR20 " + pin
        write_hex(self.args.app, pkg.APP_BASE, app_image(board, marker=marker))
        self.args.app2 = self.args.app.with_name("second.hex")
        with patch.dict(pkg.RECOVERY, rak3401=sha256(zephyr).hexdigest()):
            write_hex(self.args.app2, pkg.APP_BASE, app_image(board, marker=marker.replace(b"MCRFLR20", b"")))
            with self.assertRaisesRegex(ValueError, "matching GP37 recovery"):
                pkg.package(self.args)
            write_hex(self.args.app2, pkg.APP_BASE, app_image(board, marker=marker + b"second"))
            with redirect_stdout(StringIO()):
                pkg.package(self.args)
        header = (self.args.out / "resident.h").read_text()
        self.assertIn("#define MOTA_GP37_RETAIN_LOW_RAM 1", header)
        self.assertIn("#define MOTA_GP37_RECOVERY 1", header)
        self.assertNotIn("MOTA_GP37_LOCAL_PACK", header)
        for name in ("app-recovery.zip", "app2-recovery.zip", "zephyr.mota", "s140.mota"):
            self.assertTrue((self.args.out / name).is_file())

    def test_extended_pack_selects_local_storage_without_switches(self):
        self.args.zephyr = self.args.key = None
        board = pkg.GP37_BOARDS["rak3401"]
        write_hex(self.args.app, pkg.APP_BASE, app_image(board, marker=b"MCRFSD37 MCRFPK05 MCRFLR20"))
        with self.assertRaisesRegex(ValueError, "conflicting"):
            pkg.package(self.args)
        write_hex(self.args.app, pkg.APP_BASE, app_image(board, marker=b"MCRFSD37 MCRFPK05"))
        with redirect_stdout(StringIO()):
            pkg.package(self.args)
        header = (self.args.out / "resident.h").read_text()
        self.assertIn("#define MOTA_GP37_RETAIN_LOW_RAM 1", header)
        self.assertIn("#define MOTA_GP37_LOCAL_PACK 1", header)
        self.assertEqual({p.name for p in self.args.out.iterdir()}, {"app.bin", "resident.h"})

    def test_local_pack_needs_matching_firmware_and_no_radio_stack_files(self):
        self.args.gp37 = True
        self.args.local_pack = True
        self.args.key = None
        app = app_image(pkg.GP37_BOARDS["rak3401"], marker=b"MCRFSD37 MCRFPK04")
        write_hex(self.args.app, pkg.APP_BASE, app)
        with self.assertRaises(ValueError):
            pkg.package(self.args)
        self.args.zephyr = None
        self.args.app2 = self.args.app.with_name("app2.hex")
        write_hex(self.args.app2, pkg.APP_BASE, app_image(pkg.GP37_BOARDS["rak3401"], marker=b"MCRFSD37"))
        with self.assertRaises(ValueError):
            pkg.package(self.args)
        self.args.app2 = None
        with redirect_stdout(StringIO()):
            pkg.package(self.args)
        self.assertEqual({p.name for p in self.args.out.iterdir()}, {"app.bin", "resident.h"})
        self.assertIn("#define MOTA_GP37_LOCAL_PACK 1", (self.args.out / "resident.h").read_text())
        self.assertNotIn("MOTA_GP37_RETAIN_LOW_RAM", (self.args.out / "resident.h").read_text())

    def test_low_ram_needs_a_matched_pair(self):
        self.args.gp37 = self.args.local_pack = True
        self.args.key = self.args.zephyr = None
        self.args.app2 = self.args.app.with_name("app2.hex")
        board = pkg.GP37_BOARDS["rak3401"]
        write_hex(self.args.app, pkg.APP_BASE, app_image(board, marker=b"MCRFSD37 MCRFPK05"))
        for suffix in (b"04", b"04 MCRFPK05"):
            write_hex(self.args.app2, pkg.APP_BASE, app_image(board, marker=b"MCRFSD37 MCRFPK" + suffix))
            with self.assertRaises(ValueError):
                pkg.package(self.args)
        write_hex(self.args.app2, pkg.APP_BASE, app_image(board, marker=b"MCRFSD37 MCRFPK05 second"))
        with redirect_stdout(StringIO()):
            pkg.package(self.args)
        self.assertIn("#define MOTA_GP37_RETAIN_LOW_RAM 1", (self.args.out / "resident.h").read_text())

    def test_second_application_is_separately_pinned(self):
        self.args.app2 = self.args.app.with_name("app2.hex")
        for invalid in (self.app, app_image(pkg.BOARDS["t096"]),
                        app_image(self.board, total=pkg.APP_LIMIT + 1)):
            write_hex(self.args.app2, pkg.APP_BASE, invalid)
            with self.assertRaises(ValueError):
                pkg.package(self.args)
        second = app_image(self.board, marker=b"MCRFSD24-next")
        write_hex(self.args.app2, pkg.APP_BASE, second)
        with redirect_stdout(StringIO()):
            pkg.package(self.args)
        header = (self.args.out / "resident.h").read_text().splitlines()
        self.assertIn("#define MOTA_RESIDENT_APP2_SIZE 1024u", header)
        self.check_digest(header, "APP", self.app)
        self.check_digest(header, "APP2", second)
        self.assertEqual((self.args.out / "app2.bin").read_bytes(), second)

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
                self.assertIn("#define MOTA_RESIDENT_PREAPP_PAGES 24u", header)
                self.assertIn("#define MOTA_RESIDENT_APP_SIZE 1024u", header)
                self.assertEqual((self.args.out / "app.bin").read_bytes(), self.app)
                self.check_digest(header, "APP", self.app)
                self.assertEqual(ml.parse_endf_ident(self.app).target_id, tag)
                zephyr = self.bins[name].ljust(53248, b"\xff")
                for stem, target, offset, image in (("zephyr", tag + 1, 413, zephyr),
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

    def test_field_only_profiles_require_gp37_and_the_exact_hardware(self):
        for name, hw in (("gat562_30s", "GAT562_30S_Mesh_Kit"), ("tower_v2", "Heltec_tower_v2")):
            self.args.board = name
            self.args.gp37 = False
            with self.assertRaisesRegex(ValueError, "requires --gp37"):
                pkg.package(self.args)
            self.args.gp37 = True
            board = pkg.GP37_BOARDS[name]
            self.assertEqual(board.app_hw, hw)
            wrong = replace(board, app_hw="Heltec_t096")
            write_hex(self.args.app, pkg.APP_BASE, app_image(wrong, marker=b"MCRFSD37"))
            with self.assertRaisesRegex(ValueError, "wrong board"):
                pkg.package(self.args)
            write_hex(self.args.app, pkg.APP_BASE, app_image(board, marker=b"MCRFSD37"))
            self.args.zephyr.write_bytes(self.bins["t096"])
            with self.assertRaisesRegex(ValueError, "unrecognized packed"):
                pkg.package(self.args)

    def test_gp37_only_emits_s140_return_and_preserves_the_second_target_slot(self):
        self.args.gp37 = True
        self.args.zephyr = None
        pub = ml.ed25519_public_bytes(pkg.signing_key(self.args.key))
        for name, tag in GP37_TARGETS:
            board = pkg.GP37_BOARDS[name]
            self.args.board = name
            first = app_image(board, marker=b"MCRFSD37")
            second = app_image(board, marker=b"MCRFSD37-next")
            write_hex(self.args.app, pkg.APP_BASE, first)
            for paired in (False, True):
                out = self.args.out.parent / f"{name}-{paired}"
                self.args.out = out
                self.args.app2 = self.args.app.with_name("app2.hex") if paired else None
                if paired:
                    write_hex(self.args.app2, pkg.APP_BASE, second)
                with redirect_stdout(StringIO()):
                    pkg.package(self.args)
                header = (out / "resident.h").read_text(encoding="ascii").splitlines()
                self.assertIn(f"#define MOTA_RESIDENT_BOARD 0x{tag:08X}u", header)
                self.assertIn("#define MOTA_RESIDENT_PREAPP_PAGES 37u", header)
                self.assertFalse(any("ZEPHYR" in line for line in header))
                self.assertFalse((out / "zephyr.mota").exists())
                self.check_digest(header, "APP", first)
                self.assertEqual((out / "app2.bin").exists(), paired)
                if paired:
                    self.check_digest(header, "APP2", second)
                raw = (out / "s140.mota").read_bytes()
                self.assertEqual(raw[797:], self.sd + ml.TRAILER)
                parsed = ml.parse_container(raw)
                self.assertEqual(ml.verify(parsed, expect_pub=pub), [])
                m = parsed.manifest
                self.assertEqual((m.target_id, m.hw_id, m.fw_version),
                                 (tag + 2, ml.hw_id_bytes("RESIDENT_" + name.upper()), 1))
                self.assertEqual((m.format_ver, m.flags, m.hash_algo, m.codec_id, m.block_size),
                                 (2, 3, 0x12, 0, 1024))
                self.check_digest(header, "S140", self.sd)
                self.check_digest(header, "S140_FILE", raw[:201] + bytes(4) + raw[205:])

    def test_gp37_optional_zephyr_all_boards(self):
        self.args.gp37 = True
        pub = ml.ed25519_public_bytes(pkg.signing_key(self.args.key))
        for name, tag in GP37_TARGETS:
            board = pkg.GP37_BOARDS[name]
            self.args.board = name
            self.args.zephyr.write_bytes(self.bins[name])
            app = app_image(board, marker=b"MCRFSD37")
            write_hex(self.args.app, pkg.APP_BASE, app)
            self.args.out = self.args.out.parent / name
            with redirect_stdout(StringIO()):
                pkg.package(self.args)
            header = (self.args.out / "resident.h").read_text(encoding="ascii").splitlines()
            self.assertIn("#define MOTA_RESIDENT_PREAPP_PAGES 37u", header)
            self.check_digest(header, "APP", app)
            for stem, target, image in (("zephyr", tag + 1, self.bins[name].ljust(53248, b"\xff")),
                                        ("s140", tag + 2, self.sd)):
                raw = (self.args.out / (stem + ".mota")).read_bytes()
                parsed = ml.parse_container(raw)
                self.assertEqual(ml.verify(parsed, expect_pub=pub), [])
                self.assertEqual(parsed.manifest.target_id, target)
                self.assertEqual(parsed.payload, image)
                self.check_digest(header, stem.upper(), image)
                self.check_digest(header, stem.upper() + "_FILE", raw[:201] + bytes(4) + raw[205:])

    def test_gp37_rejects_mixed_boards_profiles_and_stale_residents(self):
        board = pkg.GP37_BOARDS["rak3401"]
        good = app_image(board, marker=b"MCRFSD37")
        write_hex(self.args.app, pkg.APP_BASE, good)
        with self.assertRaisesRegex(ValueError, "wrong board/target"):
            pkg.package(self.args)
        self.args.gp37 = True
        self.args.zephyr.write_bytes(self.bins["t096"])
        with self.assertRaisesRegex(ValueError, "Zephyr"):
            pkg.package(self.args)
        self.args.zephyr = None
        for invalid in (self.app, app_image(board), app_image(board, marker=b"MCRFSD37MCRFSD24"),
                        app_image(pkg.GP37_BOARDS["t096"], marker=b"MCRFSD37")):
            write_hex(self.args.app, pkg.APP_BASE, invalid)
            with self.assertRaises(ValueError):
                pkg.package(self.args)
        write_hex(self.args.app, pkg.APP_BASE, good)
        self.args.app2 = self.args.app.with_name("wrong.hex")
        write_hex(self.args.app2, pkg.APP_BASE, self.app)
        with self.assertRaisesRegex(ValueError, "wrong board/target"):
            pkg.package(self.args)
        self.args.app2 = None
        self.args.out.mkdir()
        (self.args.out / "zephyr.mota").write_bytes(b"old")
        with self.assertRaisesRegex(ValueError, "already exist"):
            pkg.package(self.args)
        self.assertFalse((self.args.out / "s140.mota").exists())
        write_hex(self.args.s140, 0x1000, b"bad")
        with self.assertRaisesRegex(ValueError, "S140"):
            pkg.package(self.args)

    def check_digest(self, header, label, data):
        initializer = ",".join(f"0x{b:02X}" for b in sha256(data).digest())
        self.assertIn(f"#define MOTA_RESIDENT_{label}_SHA {{{initializer}}}", header)

    def test_app_checks(self):
        for msg, image in (("wrong board", app_image(pkg.BOARDS["t096"])),
                           ("invalid EndF", self.app[:-56]),
                           ("invalid EndF", self.app[:8] + b"x" + self.app[9:]),
                           ("MCRFSD24", app_image(self.board, marker=b"")),
                           ("MCRFSD24", app_image(self.board, marker=b"MCRFSD16")),
                           ("MCRFSD24", app_image(self.board, marker=b"MCRFSD23")),
                           ("flash layout", app_image(self.board, flags=0)),
                           ("vectors", app_image(self.board, reset=0x1001)),
                           ("vectors", app_image(self.board, reset=0x26008))):
            with self.subTest(msg=msg), self.assertRaisesRegex(ValueError, msg):
                write_hex(self.args.app, 0x26000, image)
                pkg.package(self.args)
        self.assertFalse(self.args.out.exists())

    def test_reject_ordinary_targets_even_with_marker(self):
        for name, board in pkg.BOARDS.items():
            env = board.app_hw + "_repeater_lora_ota_no_external_sensors"
            ordinary = replace(board, tag=ml.target_id_for_env(env))
            self.select(name)
            write_hex(self.args.app, 0x26000, app_image(ordinary))
            with self.subTest(board=name), self.assertRaisesRegex(ValueError, "wrong board/target"):
                pkg.package(self.args)
        self.assertFalse(self.args.out.exists())

    def test_app_limit_includes_endf(self):
        for size in (712704, 712705):
            # Represent the erased gap sparsely to keep this test small.
            image = app_image(self.board, total=size)
            ihex = IntelHex()
            ihex.puts(0x26000, image[:16])
            ihex.puts(0x26000 + size - 80, image[-80:])
            ihex.write_hex_file(str(self.args.app))
            if size == 712704:
                self.assertEqual(pkg.application(self.args.app, self.board), image)
            else:
                with self.assertRaisesRegex(ValueError, "712704"):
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

    def test_pins_must_still_obey_resident_layout(self):
        good = self.bins["rak3401"].ljust(53248, b"\xff")
        for error, offset, value in (("vectors", 0, 0x20030000),
                                     ("vectors", 4, 0x1008),
                                     ("vectors", 4, 0xe001),
                                     ("SoftDevice", 0x2004, 0x51B1E5DB),
                                     ("SoftDevice", 0x2008, 0x26000),
                                     ("SoftDevice", 0x2008, 0x27000),
                                     ("Zephyr", 53248, 0)):
            image = good[:offset] + struct.pack("<I", value) + good[offset + 4:]
            self.args.zephyr.write_bytes(image)
            board = replace(self.board, zephyr_sha256=sha256(image).hexdigest())
            with self.subTest(offset=offset, value=value), self.assertRaisesRegex(ValueError, error):
                pkg.resident_images(self.args, board)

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
        self.assertFalse((self.args.out / "app.bin").exists())


if __name__ == "__main__":
    unittest.main()
