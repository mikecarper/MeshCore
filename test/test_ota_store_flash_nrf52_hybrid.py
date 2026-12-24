#!/usr/bin/env python3
"""Execute the real nRF52 flash/SRAM hybrid staging store on host mappings."""

from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[1]
FIXTURE = ROOT / "test/fixtures/ota_store_flash_nrf52_hybrid"


class OtaStoreFlashNrf52HybridTest(unittest.TestCase):
    def test_real_store_hybrid_lifecycle(self):
        self.run_fixture(12)

    def test_preapp_hybrid_lifecycle(self):
        self.run_fixture(15, "-DMOTA_PREAPP_PAGES=16", "-DMOTA_TEST_SD_INFO=0x00010000u")

    def test_gp24_split_s140_lifecycle(self):
        for board, target in (("RAK_3401", "0x5A340100u"), ("HELTEC_T096", "0x5A009600u")):
            with self.subTest(board=board):
                self.run_fixture(15, "-DMOTA_PREAPP_PAGES=24", "-DMOTA_TEST_SD_INFO=0x00010000u",
                                 "-DMESH_NRF52_OPTIONAL_S140=1", "-DMESH_NRF52_RESIDENT_UPDATE=1",
                                 "-DOTA_INTERNAL_BOOTLOADER_UPDATE=1", f"-D{board}=1",
                                 f"-DMOTA_TARGET_ID={target}")

    def run_fixture(self, checks, *defines):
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
            checked = subprocess.run(
                [str(binary)], capture_output=True, text=True, timeout=10
            )
            self.assertEqual(checked.returncode, 0, checked.stdout + checked.stderr)
            self.assertIn(
                f"{checks} OtaStoreFlashNrf52 hybrid lifecycle checks passed",
                checked.stdout,
            )
            self.assertEqual(checked.stdout.count("PASS:"), checks)


if __name__ == "__main__":
    unittest.main()
