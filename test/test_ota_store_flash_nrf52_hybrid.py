#!/usr/bin/env python3
"""Execute the real nRF52 flash/SRAM hybrid staging store on host mappings."""

from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[1]
FIXTURE = ROOT / "test/fixtures/ota_store_flash_nrf52_hybrid"
sys.path.insert(0, str(ROOT / "tools/mota"))
import motalib as ml


def signed_package(board, target, total):
    # Exercise the authenticated container geometry. The store treats patch
    # bytes as opaque, so no detools encoding or application is needed here.
    from cryptography.hazmat.primitives.asymmetric.ed25519 import Ed25519PrivateKey
    key = Ed25519PrivateKey.generate()
    blocks = (total - 210 + 1027) // 1028
    payload = bytes(i % 251 for i in range(total - 210 - 4 * blocks))
    manifest = ml.build_manifest(
        target_id=target, hw_id={"RAK_3401": "RAK_3401", "HELTEC_T096": "Heltec_t096",
                                 "HELTEC_TOWER_V2": "Heltec_tower_v2",
                                 "GAT562_30S_MESH_KIT": "GAT562_30S_Mesh_Kit"}[board],
        fw_version=1, image_size=696 * 1024, image_hash=ml.mh32(b"target"),
        base_hash=ml.mh32(b"base")[:8], payload=payload, block_size=1024,
        codec_id=ml.CODEC_DETOOLS_INPLACE, is_full=False, sign_priv=key)
    blob = ml.build_container(manifest, payload)
    problems = ml.verify(ml.parse_container(blob), expect_pub=ml.ed25519_public_bytes(key))
    if len(blob) != total or problems:
        raise AssertionError(f"Invalid capacity fixture ({len(blob)} bytes): {problems}")
    return blob


class OtaStoreFlashNrf52HybridTest(unittest.TestCase):
    def test_real_store_hybrid_lifecycle(self):
        self.run_fixture(12)

    def test_preapp_hybrid_lifecycle(self):
        self.run_fixture(15, "-DMOTA_PREAPP_PAGES=16", "-DMOTA_TEST_SD_INFO=0x00010000u")

    def test_gp24_split_s140_lifecycle(self):
        self.run_resident_fixture(24, 0x5A340100, 0x5A009600)

    def test_gp37_s140_loan_lifecycle(self):
        self.run_resident_fixture(37, 0x5A340110, 0x5A009610)

    def test_gp37_ble_recovery_legacy_layout(self):
        self.run_resident_fixture(37, 0x5A340110, 0x5A009610, "-DMESH_GP37_BLE_RECOVERY=1",
                                  "-DMESH_GP37_RETAIN_LOW_RAM=0")

    def test_gp37_packed_defaults_to_extended_storage(self):
        self.run_resident_fixture(37, 0x5A340110, 0x5A009610, "-DMESH_GP37_BLE_RECOVERY=1",
                                  "-DMESH_GP37_LOCAL_PACK=1")

    def test_gp37_zephyr_and_loan_default_to_extended_storage(self):
        self.run_resident_fixture(37, 0x5A340110, 0x5A009610, "-DMESH_GP37_BLE_RECOVERY=1")

    def test_gp37_explicit_low_ram(self):
        self.run_resident_fixture(37, 0x5A340110, 0x5A009610, "-DMESH_GP37_BLE_RECOVERY=1",
                                  "-DMESH_GP37_RETAIN_LOW_RAM=1")

    def run_resident_fixture(self, pages, rak, t096, *profile):
        boards = [("RAK_3401", rak, 17 if pages == 37 else 16),
                  ("HELTEC_T096", t096, 17 if pages == 37 else 16)]
        if "-DMESH_GP37_LOCAL_PACK=1" in profile:
            boards = [(board, tag, 1) for board, tag, _ in boards]
        elif pages == 37:
            boards += [("GAT562_30S_MESH_KIT", 0x5A056210, 3), ("HELTEC_TOWER_V2", 0x5A000210, 3)]
        for board, target, checks in boards:
            if ("-DMESH_GP37_BLE_RECOVERY=1" in profile and "-DMESH_GP37_RETAIN_LOW_RAM=0" not in profile
                    and "-DMESH_GP37_LOCAL_PACK=1" not in profile):
                checks = 2
            with self.subTest(board=board):
                self.run_fixture(checks, *profile, f"-DMOTA_PREAPP_PAGES={pages}",
                                 "-DMOTA_TEST_SD_INFO=0x00010000u",
                                 "-DMESH_NRF52_OPTIONAL_S140=1", "-DMESH_NRF52_RESIDENT_UPDATE=1",
                                 "-DOTA_INTERNAL_BOOTLOADER_UPDATE=1", f"-D{board}=1",
                                 f"-DMOTA_TARGET_ID=0x{target:08X}u", resident=(board, target, pages))

    def run_fixture(self, checks, *defines, resident=None):
        compiler = shutil.which("g++") or shutil.which("clang++")
        if compiler is None:
            self.skipTest("a host C++17 compiler is required")
        # Build outside the checkout. On Windows an application-control policy
        # may deny linker output or execution from newly-created repository
        # subdirectories, and a denied executable can leave that directory
        # locked during TemporaryDirectory cleanup.
        with tempfile.TemporaryDirectory(prefix="meshcore-ota-hybrid-") as directory:
            binary = Path(directory) / "ota-store-hybrid.exe"
            compiled = subprocess.run(
                [
                    compiler,
                    "-std=c++17",
                    "-Wall",
                    "-Wextra",
                    "-Werror",
                    "-Wno-unused-parameter",  # shared board interfaces and host mocks
                    "-Wno-sign-compare",      # existing Stream mock
                    "-DNRF52_PLATFORM=1",
                    "-DOTA_FLASH_STORE=1",
                    "-DOTA_HYBRID_RAM_STORE=1",
                    "-DOTA_SETTINGS_SPILL=1",
                    "-DMOTA_NRF52_TEST_APP_BASE=0x00026000u",
                    "-DMOTA_NRF52_TEST_LAYOUT_STAGE_CEILING=0x000ED000u",
                    *defines,
                    f"-I{FIXTURE / 'mocks'}",
                    f"-I{ROOT / 'src'}",
                    f"-I{ROOT / 'test/mocks'}",
                    str(FIXTURE / "test_ota_store_flash_nrf52_hybrid.cpp"),
                    str(ROOT / "src/helpers/ota/MotaContainer.cpp"),
                    str(ROOT / "src/helpers/ota/MerkleTree.cpp"),
                    str(ROOT / "src/Utils.cpp"),
                    "-o",
                    str(binary),
                ],
                capture_output=True,
                text=True,
                timeout=60,
            )
            self.assertEqual(compiled.returncode, 0, compiled.stdout + compiled.stderr)
            command = [binary]
            if resident:
                board, target, pages = resident
                sizes = [276, 328] if pages == 37 else [276]
                if "-DMESH_GP37_BLE_RECOVERY=1" in defines and "-DMESH_GP37_RETAIN_LOW_RAM=0" not in defines:
                    sizes = [248] if "-DMESH_GP37_LOCAL_PACK=1" in defines else [296, 348]
                for kib in sizes:
                    path = Path(directory) / f"delta-{kib}.mota"
                    path.write_bytes(signed_package(board, target, kib * 1024))
                    command.append(path)
            checked = subprocess.run(command, capture_output=True, text=True, timeout=10)
            self.assertEqual(checked.returncode, 0, checked.stdout + checked.stderr)
            self.assertIn(
                f"{checks} OtaStoreFlashNrf52 hybrid lifecycle checks passed",
                checked.stdout,
            )
            self.assertEqual(checked.stdout.count("PASS:"), checks)


if __name__ == "__main__":
    unittest.main()
