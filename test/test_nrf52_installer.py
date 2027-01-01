"""OTAFIX installers and ordinary applications must share a real OTA base."""
import hashlib
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest
from unittest import mock
import zipfile

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "scripts"))
sys.path.insert(0, str(ROOT / "tools" / "lora_ota"))
import lora_ota as ota
import build_local_release as release
from check_firmware_capabilities import nrf52_lora_details
import check_nrf52_uf2 as uf2
import nrf52_embedded_bootloader as resources
import nrf52_installer as installer
import motalib as ml
import sd06

LAYOUT = ml.Nrf52Layout(0x26000, 0xed000, 0xed000)
IDENT = ml.FwIdent(0x01130002, 17, "test")
PACKAGE = b"P" * ml.INSTALLER_PACKAGE_LEN
PIN = {"package": hashlib.sha256(PACKAGE).hexdigest(),
       "image": hashlib.sha256(PACKAGE[365:365 + 40960]).hexdigest()}


def record(directory, name, image):
    dfu, blocks = (directory / (name + suffix) for suffix in (".zip", ".uf2"))
    with zipfile.ZipFile(dfu, "w") as z:
        z.writestr("manifest.json", '{"manifest":{"application":{"bin_file":"app.bin"}}}')
        z.writestr("app.bin", image)
    padded = image + b"\xff" * (-len(image) % 256)
    with blocks.open("wb") as output:
        for offset in range(0, len(padded), 256):
            output.write(struct.pack("<8I256s220xI", *uf2.MAGIC_START, uf2.FAMILY_FLAG,
                                     LAYOUT.app_base + offset, 256, offset // 256, len(padded) // 256,
                                     uf2.APP_FAMILY, padded[offset:offset+256], uf2.MAGIC_END))
    return {"files": [dfu, blocks]}


class InstallerTest(unittest.TestCase):
    def setUp(self):
        self.code = bytes(range(256)) * 4
        self.app = installer.stamp(self.code, LAYOUT, IDENT)
        self.combined = installer.stamp(self.code, LAYOUT, IDENT, PACKAGE)

    def test_role_record_stays_inside_the_permanent_application_hash(self):
        role = struct.pack("<II", 0x5A340120, 17)
        for length in (1, 127, 255, 256, 257):
            code = b"A" * length
            app = installer.stamp(code, LAYOUT, IDENT, role=role)
            full = installer.stamp(code, LAYOUT, IDENT, PACKAGE, role=role)
            self.assertEqual(len(full) % 256, 0)
            self.assertEqual(ml.permanent_application(full), app)
            self.assertEqual(app[-96:-80], role + ml.INSTALLER_MARKER)
            self.assertEqual(app[-48:-40], hashlib.sha256(app[:-56]).digest()[:8])
        with self.assertRaisesRegex(ValueError, "record size"):
            installer.stamp(self.code, LAYOUT, IDENT, role=role[:4])

    def test_combined_installer_checks_the_permanent_receiver_and_both_size_limits(self):
        target = ml.target_id_for_env("Heltec_t096_repeater_lora_ota_no_external_sensors")
        ident = ml.FwIdent(IDENT.fw_version, target, "Heltec_t096")
        role, pages = sd06.role_record(0x5A009620, target, ident.hw_id)
        layout = ml.Nrf52Layout(0x26000, 0xED000, 0xED000, ml.NRF52_LAYOUT_FLAG_HYBRID_RAM)
        code = b"OTA: status\0invalid in-place patch geometry\0MCRFPK06"
        body = code.ljust(sd06.app_limit(pages) - 512, b"\xff")
        ordinary = installer.stamp(body, layout, ident, role=role)
        combined = installer.stamp(body, layout, ident, PACKAGE, role=role)
        self.assertLessEqual(len(ordinary), sd06.app_limit(pages))
        self.assertGreater(len(combined), sd06.app_limit(pages))
        self.assertEqual(nrf52_lora_details(combined), nrf52_lora_details(ordinary))
        self.assertEqual(nrf52_lora_details(combined)["s140_recovery"], "MOTARL01")
        for bad_body, bad_role in ((body + bytes(512), role), (body, bytes(8))):
            with self.assertRaisesRegex(ValueError, "S140 role record"):
                nrf52_lora_details(installer.stamp(bad_body, layout, ident, PACKAGE, role=bad_role))
        with self.assertRaisesRegex(ValueError, "linked flash region"):
            size = layout.linked_app_end - layout.app_base - ml.INSTALLER_TAIL_LEN
            nrf52_lora_details(installer.stamp(code.ljust(size), layout, ident, PACKAGE, role=role))
        with self.assertRaisesRegex(ValueError, "implementation is missing"):
            nrf52_lora_details(installer.stamp(b"source", layout, ident, code.ljust(len(PACKAGE))))

    def test_exact_version_and_profile_are_required(self):
        self.assertEqual(set(installer.BUNDLES), set(resources.INSTALLER_VERSIONS))
        for version in resources.INSTALLER_VERSIONS:
            manifest = resources.load_manifest(version=version)
            self.assertEqual(set(installer.pins_for(version)), {p["id"] for p in manifest["profiles"]})
            self.assertIn(manifest["tag"], installer.bundle_asset(version)["url"])
        with mock.patch.dict(installer.pins_for("2.4.19"), {"gat562": PIN}):
            self.assertEqual(installer.verify(self.combined, "gat562", "2.4.19"), self.app)
            with self.assertRaisesRegex(ValueError, "wrong or damaged"):
                installer.verify(self.combined, "gat562", "2.4.22")

    def test_compact_sources_are_exact_and_scoped_to_each_board(self):
        # Reviewed 40 KiB normal images from the signed 2.4.15 through
        # 2.4.17 and the original 2.4.20 bundle. Other builds use installer pins.
        inventory = ROOT / "scripts/otafix_compact_sources.json"
        self.assertEqual(hashlib.sha256(inventory.read_bytes()).hexdigest(),
                         "1ee3633d5d3c29bb3ae5b3838d1b911f930633d5c29748391476a98cde2f79d7")
        seen = set()
        for profile in installer.pins_for("2.4.26"):
            with self.subTest(profile=profile):
                hashes = resources.compact_source_hashes(profile)
                if profile not in installer.pins_for("2.4.25"):
                    self.assertEqual(hashes, [])
                    self.assertIn(profile, resources.STABLE_2_4_26_PROFILE_IDENTITIES)
                    continue
                self.assertEqual(len(set(hashes)), 10)
                self.assertEqual(hashes[:5], resources.compact_source_hashes(profile, "2.4.20"))
                self.assertEqual(hashes[6].hex(), installer.pins_for("2.4.20")[profile]["image"])
                self.assertEqual(hashes[:7], resources.compact_source_hashes(profile, "2.4.21"))
                self.assertEqual(hashes[7].hex(), installer.pins_for("2.4.21")[profile]["image"])
                self.assertEqual(hashes[:8], resources.compact_source_hashes(profile, "2.4.22"))
                self.assertEqual(hashes[8].hex(), installer.pins_for("2.4.22")[profile]["image"])
                self.assertEqual(hashes[:9], resources.compact_source_hashes(profile, "2.4.25"))
                self.assertEqual(hashes[9].hex(), installer.pins_for("2.4.25")[profile]["image"])
                self.assertNotIn(installer.pins_for("2.4.26")[profile]["image"], (h.hex() for h in hashes))
                self.assertTrue(seen.isdisjoint(hashes))
                seen.update(hashes)
                self.assertEqual([h.hex() for h in hashes[3:5]],
                                 [installer.pins_for(v)[profile]["image"] for v in ("2.4.18", "2.4.19")])

    def test_room_receiver_undoes_disable_without_downloading_loader(self):
        flags = "-DNRF52_PLATFORM -UENABLE_OTA -DDISABLE_LORA_OTA=1 -UDISABLE_LORA_OTA -DENABLE_OTA=1"
        with tempfile.TemporaryDirectory() as tmp, mock.patch.object(
                resources, "cached_asset", side_effect=AssertionError("unexpected download")):
            out = Path(tmp)
            metadata = resources.emit_resource(
                ROOT, "RAK_4631_room_server", out, flags=flags, ordinary=True,
                src_filter="+<../examples/simple_room_server>", version=installer.INSTALLER_VERSION)
            self.assertEqual(metadata["profile"], "wiscore_rak4631_auto")
            self.assertFalse((out / "installer.mota").exists())
            self.assertIn("migration_package_sha256", (out / "BootloaderMigrationResource.h").read_text())
            source = (out / "BootloaderMigrationResource.cpp").read_text()
            for digest in resources.compact_source_hashes(metadata["profile"]):
                self.assertIn(", ".join(f"0x{b:02X}" for b in digest), source)
            with self.assertRaisesRegex(ValueError, "OTA receiver"):
                resources.emit_resource(ROOT, "RAK_4631_room_server", out, flags=flags + " -UENABLE_OTA",
                                        ordinary=True, version=installer.INSTALLER_VERSION)

    @mock.patch.dict(installer.pins_for(installer.INSTALLER_VERSION), {"test": PIN})
    def test_release_checks_both_dfu_and_uf2(self):
        self.assertEqual(len(self.combined) % 256, 0)
        self.assertEqual(installer.verify(self.combined, "test"), self.app)
        self.assertEqual(ml.permanent_application(self.app), self.app)
        self.assertNotEqual(ml.parse_endf(self.app)[1], ml.parse_endf(self.combined)[1])
        with tempfile.TemporaryDirectory() as tmp:
            folder = Path(tmp)
            ordinary = record(folder, "ordinary", self.app)
            combined = record(folder, "combined", self.combined)
            release.verify_installer_pair(ordinary, combined, "test")
            target = ota.TargetInfo("test", IDENT.target_id, ml.parse_endf(self.app)[1],
                                    "nrf52", False, IDENT.hw_id, None, None, None, "", "")
            for pair in (ordinary, combined):
                self.assertEqual(ota.load_base_image(pair["files"][0], target).image, self.app)
            self.assertEqual(ml._ensure_base(self.combined), self.app)
            changed = installer.stamp(self.code + b"x", LAYOUT, IDENT)
            with self.assertRaisesRegex(ValueError, "permanent OTA application"):
                release.verify_installer_pair(record(folder, "new", changed), combined, "test")
            with self.assertRaisesRegex(ValueError, "differs from UF2"):
                release.verify_installer_pair(ordinary, {"files": [combined["files"][0],
                                                                  ordinary["files"][1]]}, "test")

    @mock.patch.dict(installer.pins_for(installer.INSTALLER_VERSION), {"test": PIN})
    def test_corruption_and_wrong_board_are_rejected(self):
        with self.assertRaises(ValueError):
            installer.verify(self.app, "test")
        with self.assertRaises(ValueError):
            installer.verify(self.combined[:-1], "test")
        for pos in (0, len(self.app) + 10, -24):
            damaged = bytearray(self.combined)
            damaged[pos] ^= 1
            with self.assertRaises(ValueError):
                installer.verify(bytes(damaged), "test")
        wrong = installer.stamp(self.code, LAYOUT, IDENT, b"X" + PACKAGE[1:])
        with self.assertRaisesRegex(ValueError, "damaged"):
            installer.verify(wrong, "test")
        other = ml.FwIdent(IDENT.fw_version, IDENT.target_id + 1, "other")
        body = self.combined[:-ml.ENDF_LEN]
        with self.assertRaises(ValueError):
            installer.verify(body + ml.build_endf(body, other), "test")

    @mock.patch.dict(installer.pins_for(installer.INSTALLER_VERSION), {"test": PIN})
    def test_packaging_preserves_the_application_and_checks_both_compiled_pins(self):
        import package_nrf52_installers as fast
        pins = b"".join(bytes.fromhex(v) for v in PIN.values())
        code = self.code + pins
        app = installer.stamp(code, LAYOUT, IDENT)
        pair = fast.combine(app, PACKAGE, "test", installer.INSTALLER_VERSION)
        self.assertEqual(pair, installer.stamp(code, LAYOUT, IDENT, PACKAGE))
        for other in (self.app, pair, installer.stamp(code[:-1], LAYOUT, IDENT)):
            with self.assertRaises(ValueError):
                fast.combine(other, PACKAGE, "test", installer.INSTALLER_VERSION)
        with self.assertRaisesRegex(ValueError, "damaged"):
            fast.combine(app, PACKAGE[:-1] + b"x", "test", installer.INSTALLER_VERSION)

    def test_fast_dfu_rebuild_is_repeatable_and_checks_softdevice_and_crc(self):
        import package_nrf52_installers as fast
        packet = struct.pack("<HHIHHH", 0x52, 65535, 0xffffffff, 1, 182, 0)
        init = dict(device_type=82, device_revision=65535, application_version=0xffffffff,
                    softdevice_req=[182])
        entry = dict(bin_file="firmware.bin", dat_file="firmware.dat", init_packet_data=init)
        manifest = {"manifest": {"application": entry, "dfu_version": 0.5}}
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "app.zip"
            fast.write_application(path, self.combined, manifest, packet, LAYOUT.app_base)
            contents = path.read_bytes()
            fast.write_application(path, self.combined, manifest, packet, LAYOUT.app_base)
            self.assertEqual(path.read_bytes(), contents)
            self.assertEqual(fast.read_application(path, 182)[0], self.combined)
            with self.assertRaisesRegex(ValueError, "SoftDevice"):
                fast.read_application(path, 291)
            fast.write_application(path, self.combined, manifest, b"x" + packet[1:], LAYOUT.app_base)
            with self.assertRaisesRegex(ValueError, "metadata"):
                fast.read_application(path, 182)

    def test_actual_firmware_scanner_and_installer_guards(self):
        with tempfile.TemporaryDirectory() as tmp:
            work = Path(tmp)
            source = work / "check.cpp"
            source.write_text(HARNESS, encoding="ascii")
            binary = work / "check"
            subprocess.run([os.environ.get("CXX", "g++"), "-std=c++17", "-Wall", "-Werror",
                            "-Itools/mota/tests/migration_stubs", "-I.", "-Isrc",
                            str(source), "src/helpers/ota/FirmwareInfo.cpp", "-o", str(binary)],
                           cwd=ROOT, check=True)
            subprocess.run([str(binary), str(len(self.app))], input=self.combined, check=True)


HARNESS = r"""
#include <cassert>
#include <iostream>
#include <vector>
#include "test/mocks/SHA256.h"
#include "helpers/ota/FirmwareInfo.h"
#include "helpers/ota/BootloaderTail.h"
using namespace mesh::ota;

void mesh::Utils::sha256(uint8_t *out, size_t len, const uint8_t *data, int size) {
  SHA256 h;
  h.update(data, size);
  h.finalize(out, len);
}

int main(int argc, char **argv) {
  std::vector<uint8_t> data(std::istreambuf_iterator<char>(std::cin), {});
  auto app = data.data();
  uint32_t n = std::stoul(argv[1]), total = data.size();
  SelfFwInfo a, b;
  assert(find_self_firmware(app, n, a, true));
  assert(find_self_firmware(app, total, b, true));
  assert(a.image_len == n && b.image_len == n && !memcmp(a.body_hash, b.body_hash, 8));
  uint32_t settings[17] = {1, 0, n};
  uint8_t digest[32];
  mh32(digest, app + n + 3, installer::PACKAGE_SIZE);
  // A previous flash may have left a complete tail behind an ordinary app.
  assert(!installer::candidate(app, n, total, settings, digest));
  settings[2] = total;
  assert(!installer::candidate(app, n, total - 1, settings, digest));
  assert(installer::candidate(app, n, total, settings, digest) == app + n + 368);
  settings[16] = 0xffffffff;
  assert(installer::protected_size(app, n, settings) == total);
  settings[16] = 0xffff1234;
  assert(installer::protected_size(app, n, settings) == total);
  settings[16] = 0xedcb1234;
  assert(installer::protected_size(app, n, settings) == n);
  digest[0] ^= 1;
  assert(!installer::candidate(app, n, total, settings, digest));
  digest[0] ^= 1;
  app[n + 368] ^= 1;
  assert(!installer::candidate(app, n, total, settings, digest));
  assert(find_self_firmware(app, total, b, true) && b.image_len == n);
}
"""


if __name__ == "__main__":
    unittest.main()
