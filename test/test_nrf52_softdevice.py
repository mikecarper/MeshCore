#!/usr/bin/env python3
"""Build-selection, Legacy DFU and in-place layout checks for S113 and S140."""

import binascii
import io
import json
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest
import zipfile

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "scripts"))
import nrf52_softdevice as sd
import check_nrf52_uf2 as uf2


class SoftDeviceTest(unittest.TestCase):
    def test_selection(self):
        class Default:
            def BoardConfig(self):
                raise AssertionError("S140 should not change the board")
        from unittest.mock import patch
        with patch.dict("os.environ", {}, clear=True):
            sd.configure(Default())
        with patch.dict("os.environ", MESHCORE_NRF52_SOFTDEVICE="s140"):
            sd.configure(Default())

    def test_linkers_keep_fixed_boundaries(self):
        for path in (ROOT / "boards").glob("nrf52840_s140*.ld"):
            source = path.read_text()
            with self.subTest(path=path.name):
                script, old = sd.linker_text(source)
                self.assertIn(old, (0x26000, 0x27000))
                self.assertEqual(script, source.replace(hex(old), "0x1c000"))
        with self.assertRaises(ValueError):
            sd.linker_text("FLASH (rx) : ORIGIN = 0x26000, LENGTH = 0xF4000 - 0x26000")

    def test_legacy_requires_matching_image_vectors_and_stack(self):
        body = struct.pack("<II", 0x20030000, 0x1c009) + bytes(248)

        def package(fwid=0x102, declared=0x102, image=body):
            buf = io.BytesIO()
            with zipfile.ZipFile(buf, "w") as z:
                app = dict(bin_file="fw.bin", dat_file="fw.dat", init_packet_data={"softdevice_req": [declared]})
                z.writestr("manifest.json", json.dumps({"manifest": {"application": app}}))
                z.writestr("fw.dat", struct.pack("<8xHHH", 1, fwid, binascii.crc_hqx(image, 0xffff)))
                z.writestr("fw.bin", image)
            return buf

        sd.verify_application(package(), 0x1c000, body, 256)
        for bad in [package(0), package(0xb6), package(0x123), package(declared=0xb6),
                    package(image=body + b"x")]:
            with self.assertRaises(ValueError):
                sd.verify_application(bad, 0x1c000, body, 256)
        with self.assertRaises(ValueError):
            sd.verify_application(package(), 0x26000, body, 256)
        with self.assertRaises(ValueError):
            sd.verify_application(package(), 0x1c000, body, 255)
        with tempfile.TemporaryDirectory() as work:
            path = Path(work) / "app.uf2"
            path.write_bytes(struct.pack("<8I", *uf2.MAGIC_START, uf2.FAMILY_FLAG, 0x1c000,
                                         256, 0, 1, uf2.APP_FAMILY) + body + bytes(220)
                             + struct.pack("<I", uf2.MAGIC_END))
            with self.assertRaises(ValueError):
                uf2.check_uf2(path)
            self.assertEqual(uf2.check_application_pair(path, package(), s113=True), (0x1c000, 0x1c100))

    def test_hybrid_geometry(self):
        size = 696 * 1024
        ml = uf2.ml
        def capacity(base, preapp=0):
            return ml.nrf52_hybrid_stage_capacity(base, base + size, 0xED000,
                                                  image_size=size, settings_spill=20480,
                                                  preapp_spill=preapp)
        self.assertEqual(capacity(0x1c000), capacity(0x26000) + 40960)
        self.assertEqual(capacity(0x1c000), capacity(0x27000) + 45056)
        self.assertEqual(capacity(0x1c000, ml.NRF52_PREAPP_SPILL), 0)

    def test_firmware_uses_matching_family_only(self):
        with tempfile.TemporaryDirectory() as work:
            binary = Path(work) / "geometry"
            for flags in ([], ["-DMESH_NRF52_S113"]):
                subprocess.run(["g++", "-std=c++17", "-Isrc", "-Itest/mocks", *flags,
                                "test/fixtures/nrf52_softdevice.cpp", "-o", binary],
                               cwd=ROOT, check=True)
                subprocess.run([binary], check=True)


if __name__ == "__main__":
    unittest.main()
