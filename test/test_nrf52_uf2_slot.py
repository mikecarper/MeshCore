#!/usr/bin/env python3
"""Keep manual UF2 images below the OTAFIX scratch bank on nRF52840."""

from __future__ import annotations

import json
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest
import zipfile


sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "scripts"))
from check_nrf52_uf2 import PORTABLE_APP_END, check_application_pair, check_uf2  # noqa: E402
from package_cascade_release import nrf52_upgrade_notes, picker_downloads  # noqa: E402


def uf2(start: int, count: int, family: int = 0xADA52840) -> bytes:
    image = bytearray(count * 512)
    for index in range(count):
        offset = index * 512
        struct.pack_into("<8I", image, offset, 0x0A324655, 0x9E5D5157,
                         0x2000, start + index * 256, 256, index, count, family)
        struct.pack_into("<I", image, offset + 508, 0x0AB16F30)
    return bytes(image)


class Nrf52Uf2SlotTest(unittest.TestCase):
    def test_portable_build_checks_last_padded_block(self):
        checker = Path(__file__).resolve().parents[1] / "scripts/check_nrf52_uf2.py"
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "firmware.uf2"
            count = (PORTABLE_APP_END - 0x26000) // 256
            path.write_bytes(uf2(0x26000, count))
            command = [sys.executable, str(checker), str(path)]
            subprocess.run(command + ["--portable"], capture_output=True, check=True)
            path.write_bytes(uf2(0x26000, count + 1))
            failed = subprocess.run(command + ["--portable"], capture_output=True, text=True)
            self.assertNotEqual(failed.returncode, 0)
            self.assertIn("limit 0xD4000", failed.stderr)
            warning = subprocess.run(command, capture_output=True, text=True, check=True)
            self.assertIn("expanded application area", warning.stdout)

    def pair(self, name, start, size, *, target="RAK_3401_repeater_unified_lora_ota",
             profile="full", embedded=False, mismatch=False):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        image = Path(directory.name) / (name + ".uf2")
        image.write_bytes(uf2(start, (size + 255) // 256))
        dfu = image.with_suffix(".zip")
        with zipfile.ZipFile(dfu, "w") as archive:
            archive.writestr("manifest.json", json.dumps({"manifest": {
                "dfu_version": 0.5, "application": {"bin_file": "firmware.bin"}}}))
            archive.writestr("firmware.bin", bytes([int(mismatch)]) + bytes(size-1))
        manifest = dict(artifact_target=name, target=target, platform="NRF52_PLATFORM",
                        capabilities=["sensor.profile." + profile, "ota.update.lora"],
                        ota_update_methods=["lora"], verified=True, ota_update_verified=True,
                        verification=[dict(capability="ota.update.lora", present=True, source="linked image")])
        if embedded:
            manifest["embedded_bootloader"] = {"release": "2.4.15"}
        return dict(manifest=manifest, files=[image, dfu])

    def test_protected_upgrade_boundary_is_inclusive_on_both_softdevices(self):
        for start in (0x26000, 0x27000):
            size = PORTABLE_APP_END - start
            small = self.pair("ordinary", start, size)
            large = self.pair("embedded", start, size + 1, embedded=True)
            notes = nrf52_upgrade_notes([large, small], stable=True)
            self.assertEqual(list(notes), ["embedded"])
            self.assertIn("application ordinary instead", notes["embedded"])

    def test_rak3401_measured_sizes_and_alternative_identity(self):
        full = self.pair("unified-full", 0x26000, 718808)
        reduced = self.pair("unified-reduced", 0x26000, 660724, profile="reduced")
        internal = self.pair("internal-full", 0x26000, 702784, target="RAK_3401_repeater")
        other_base = self.pair("other", 0x27000, 660724, profile="reduced")
        embedded = self.pair("embedded", 0x26000, 700000, embedded=True)
        records = [full, internal, other_base, embedded]
        with self.assertRaisesRegex(ValueError, "missing same-target"):
            nrf52_upgrade_notes(records, stable=True)
        notes = nrf52_upgrade_notes(records + [reduced], stable=True)
        self.assertEqual(list(notes), ["unified-full"])
        self.assertIn("unified-reduced", notes["unified-full"])

    def test_rak4631_reduced_can_use_portable_ordinary_full(self):
        target = "RAK_4631_repeater_lora_ota_no_external_sensors"
        start = 0x26000
        limit = PORTABLE_APP_END - start
        reduced = self.pair("reduced", start, limit + 6144, target=target, profile="reduced")
        combo = self.pair("combo", start, limit + 47616, target=target, profile="reduced", embedded=True)
        full = self.pair("full", start, limit - 2304, target=target)
        wrong = [self.pair("other-base", 0x27000, limit - 8192, target=target),
                 self.pair("other-target", start, limit - 2304),
                 self.pair("installer", start, limit - 2304, target=target, embedded=True)]
        with self.assertRaisesRegex(ValueError, "missing same-target"):
            nrf52_upgrade_notes([reduced, *wrong], stable=True)
        notes = nrf52_upgrade_notes([reduced, combo, full, *wrong], stable=True)
        self.assertEqual(set(notes), {"reduced", "combo"})
        for note in notes.values():
            self.assertIn("application full instead", note)
        small = self.pair("small-reduced", start, limit, target=target, profile="reduced")
        notes = nrf52_upgrade_notes([combo, full, small], stable=True)
        self.assertIn("application small-reduced instead", notes["combo"])

    def test_local_picker_warns_before_the_affected_links_only(self):
        links = ['<a href="radio.uf2">uf2</a>', '<a href="radio.zip">zip</a>']
        self.assertEqual(picker_downloads(links), " | ".join(links))
        downloads = picker_downloads(links, "Use <ordinary-full> on protected layouts.")
        self.assertIn("&lt;ordinary-full&gt;", downloads)
        self.assertLess(downloads.index("ordinary-full"), downloads.index(links[0]))
        self.assertTrue(downloads.endswith(" | ".join(links)))

    def test_mismatched_dfu_cannot_be_a_fallback(self):
        bad = self.pair("mismatch", 0x26000, 499, mismatch=True)
        with self.assertRaisesRegex(ValueError, "differs from UF2"):
            check_application_pair(*bad["files"])

    def check(self, data: bytes) -> tuple[int, int, int]:
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "firmware.uf2"
            path.write_bytes(data)
            return check_uf2(path)

    def test_11717_rak4631_geometry_fits(self) -> None:
        self.assertEqual(self.check(uf2(0x26000, 2117)),
                         (0x26000, 0x26000 + 2117 * 256, 2117))

    def test_11716_rak4631_geometry_is_rejected(self) -> None:
        with self.assertRaisesRegex(ValueError, "exceeds the OTAFIX-compatible limit"):
            self.check(uf2(0x26000, 3138))

    def test_wrong_family_is_rejected(self) -> None:
        with self.assertRaisesRegex(ValueError, "wrong nRF52840 application family"):
            self.check(uf2(0x26000, 1, 0xE48BFF56))

    def test_missing_block_is_rejected(self) -> None:
        data = bytearray(uf2(0x26000, 2))
        struct.pack_into("<I", data, 512 + 12, 0x26300)
        with self.assertRaisesRegex(ValueError, "noncontiguous"):
            self.check(bytes(data))


if __name__ == "__main__":
    unittest.main()
