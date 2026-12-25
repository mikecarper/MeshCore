"""Offline signed capacity tests. No supplied firmware, keys or hardware."""
from pathlib import Path
import struct
import tempfile
import unittest

try:
    import detools
except ModuleNotFoundError as exc:
    if exc.name != "detools":
        raise
    raise unittest.SkipTest("capacity fixture requires detools") from exc

if __package__:
    from . import capacity_fixture as c
else:
    import capacity_fixture as c

ml = c.ml


class CapacityTests(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        self.key = c.pkg.Ed25519PrivateKey.generate()

    def source(self, board="rak3401", *, tag=None, marker=None, flags=16, reset=c.BASE + 9):
        profile = c.pkg.BOARDS.get(board, c.pkg.GP37_BOARDS[board])
        ident = ml.FwIdent(0x01130002, tag or profile.tag, profile.app_hw)
        layout = ml.Nrf52Layout(c.BASE, ml.NRF52_APP_END, ml.NRF52_APP_END, flags)
        body = struct.pack("<II", 0x20030000, reset)
        body += (c.pkg.APP_MARKER if marker is None else marker).ljust(64, b"\xff")
        body += ml.build_nrf52_layout(layout)
        path = self.root / "input.hex"
        data = c.IntelHex()
        data.puts(c.BASE, body + ml.build_endf(body, ident))
        data.write_hex_file(str(path))
        return path

    def test_every_free_page_count(self):
        for mode, kib, preapp in (("s140", 164, 0), ("packed", 212, 49152),
                                  ("packed-ram", 232, 69632),
                                  ("zephyr-ram", 280, 118784), ("loan-ram", 332, 172032),
                                  ("zephyr", 260, 98304), ("loan", 312, 151552)):
            kwargs = dict(tag=0x5A340110, marker=b"MCRFSD37") if mode == "loan" else {}
            if mode == "packed":
                kwargs = dict(tag=0x5A340110, marker=b"MCRFSD37 MCRFPK04")
            if mode == "packed-ram":
                kwargs = dict(tag=0x5A340110, marker=b"MCRFSD37 MCRFPK05")
            if mode in ("zephyr-ram", "loan-ram"):
                kwargs = dict(tag=0x5A340110, marker=b"MCRFSD37 MCRFDFU1 MCRFLR20")
            ident, old, new = c.apps(self.source(**kwargs), mode)
            for pages in range(7):
                total = c.capacity(mode, pages)
                self.assertEqual(total, (kib + pages * 4) * 1024)
                blob, args = c.delta(ident, old, new, total, self.key)
                self.assertEqual(len(blob), total)
                self.assertEqual(args.split()[2], ml.mh32(blob[:201] + bytes(4) + blob[205:]).hex())
                limits = dict(image_size=c.SIZE, settings_spill=(2 + pages) * 4096,
                              preapp_spill=preapp)
                def plan(size):
                    return ml.nrf52_hybrid_stage_plan(size, c.BASE, c.BASE + c.SIZE, 0xED000, **limits)
                self.assertEqual(plan(total)[1], 92 * 1024)
                self.assertIsNone(plan(total + 1))

    def test_local_pack_rejects_a_full_loan_or_zephyr_delta(self):
        for board, tag in (("rak3401", 0x5A340110), ("t096", 0x5A009610)):
            source = self.source(board, tag=tag, marker=b"MCRFSD37 MCRFPK04")
            self.assertEqual(c.apps(source, "packed"), c.apps(source, "s140"))
            for mode in ("zephyr", "loan", "packed-ram"):
                with self.assertRaises(ValueError):
                    c.apps(source, mode)
            source = self.source(board, tag=tag, marker=b"MCRFSD37 MCRFPK05")
            self.assertEqual(c.apps(source, "packed-ram"), c.apps(source, "s140"))
            for mode in ("zephyr", "loan", "packed"):
                with self.assertRaises(ValueError):
                    c.apps(source, mode)
            with self.assertRaises(ValueError):
                c.apps(self.source(board, tag=tag, marker=b"MCRFSD37"), "packed")

    def test_tier_ram_requires_matching_receiver(self):
        plain = self.source(tag=0x5A340110, marker=b"MCRFSD37 MCRFDFU1")
        for mode in ("zephyr-ram", "loan-ram"):
            with self.assertRaises(ValueError):
                c.apps(plain, mode)
        split = self.source(tag=0x5A340110, marker=b"MCRFSD37 MCRFDFU1 MCRFLR20")
        self.assertEqual(c.apps(split, "zephyr-ram"), c.apps(split, "loan-ram"))
        for mode in ("zephyr", "loan", "packed-ram"):
            with self.assertRaises(ValueError):
                c.apps(split, mode)

    def test_gp37_supports_all_three_levels_with_the_same_apps(self):
        for board, tag in (("rak3401", 0x5A340110), ("t096", 0x5A009610),
                           ("gat562_30s", 0x5A056210), ("tower_v2", 0x5A000210)):
            source = self.source(board, tag=tag, marker=b"MCRFSD37")
            pair = c.apps(source, "loan")
            self.assertEqual(pair, c.apps(source, "s140"))
            self.assertEqual(pair, c.apps(source, "zephyr"))
            ident, old, new = pair
            self.assertEqual(ident.target_id, tag)
            for mode, kib in (("s140", 180), ("zephyr", 276), ("loan", 328)):
                blob, _ = c.delta(ident, new, old, c.capacity(mode, 4), self.key)
                self.assertEqual(len(blob), kib * 1024)
                self.assertEqual(ml.parse_container(blob).manifest.target_id, tag)

    def test_both_t096_profiles_and_directions(self):
        for mode, kwargs in (("s140", dict(tag=c.ORDINARY, marker=b"ordinary")), ("zephyr", {})):
            src, out = self.source("t096", **kwargs), self.root / mode
            c.generate(src, mode, 3, out, self.key)
            with self.assertRaises(FileExistsError):
                c.generate(src, mode, 3, out, self.key)
            ident, first, second = c.apps(src, mode)
            self.assertNotEqual(first, second)
            for index, data in enumerate((first, second), 1):
                self.assertEqual(len(data), 712704)
                self.assertEqual(ml.parse_endf_ident(data), ident)
                self.assertEqual(c.pkg.read_hex(out / f"app{index}.hex").tobinstr(), data)
                self.assertEqual((out / f"app{index}.bin").read_bytes(), data)
            for name, a, b in (("forward", first, second), ("reverse", second, first)):
                blob = (out / (name + ".mota")).read_bytes()
                parsed = ml.parse_container(blob)
                self.assertEqual(parsed.manifest.base_hash, ml.parse_endf(a)[1])
                self.assertEqual(ml._apply_detools_delta(parsed.manifest.codec_id, parsed.payload, a), b)
                self.assertEqual(blob, c.delta(ident, a, b, len(blob), self.key)[0])

    def test_incompatible_inputs(self):
        for kwargs in (dict(tag=1), dict(tag=c.ORDINARY), dict(marker=b"wrong"),
                       dict(flags=0), dict(reset=c.BASE + 8)):
            with self.assertRaises(ValueError):
                c.apps(self.source(**kwargs), "zephyr")
        with self.assertRaises(ValueError):
            c.apps(self.source("t096", tag=c.ORDINARY, marker=b"ordinary"), "zephyr")
        for src in ({}, dict(tag=0x5A340110), dict(marker=b"MCRFSD37"),
                    dict(tag=0x5A009610, marker=b"MCRFSD37")):
            with self.assertRaises(ValueError):
                c.apps(self.source(**src), "loan")
        with self.assertRaises(ValueError):
            c.apps(self.source("t096", tag=c.ORDINARY, marker=b"MCRFSD37"), "s140")
        for n in (-1, 7):
            with self.assertRaises(ValueError):
                c.capacity("s140", n)


if __name__ == "__main__":
    unittest.main()
