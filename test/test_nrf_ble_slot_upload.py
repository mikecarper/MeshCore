"""Run the Companion staging handler with a real candidate parser and a volatile external slot."""
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
OTA = ROOT / "src/helpers/ota"


class SlotUploadTest(unittest.TestCase):
    def test_transfer_reconnect_and_validation(self):
        cxx = os.environ.get("CXX") or shutil.which("g++") or shutil.which("clang++")
        if not cxx:
            self.skipTest("needs a C++ compiler")
        source = (OTA / "OtaCli.cpp").read_text()
        start = source.index("struct SlotUploadSession {")
        handler = source.index("size_t ota_slot_upload_frame(", start)
        code = source[start:source.index("\n}\n#endif", handler) + 2]
        code = code.replace("reinterpret_cast<const uint8_t*>(uintptr_t(mota_nrf52_app_base()))", "live.data()")
        with tempfile.TemporaryDirectory() as tmp:
            folder = Path(tmp)
            (folder / "upload.inc").write_text(code)
            exe = folder / "upload"
            build = [cxx, "-std=c++17", "-Wall", "-Wextra", "-Werror",
                            "-DMOTA_NRF52_TEST_APP_BASE=0x26000", "-DNRF52_PLATFORM",
                            "-DMOTA_NRF52_TEST_LAYOUT_STAGE_CEILING=0xD4000",
                            "-DENABLE_OTA", "-DCOMPANION_RADIO_FULL", "-DOTA_QSPI_STORE",
                            "-I", str(folder), "-I", str(OTA), "-I", str(ROOT / "test/mocks"),
                            str(ROOT / "test/fixtures/nrf_ble_slot_upload.cpp"), "-o", str(exe)]
            for extra in ([], ["-DMOTA_X1_LFS_SLOTS=1"], ["-DMESHCORE_DUAL_SETTINGS=1"],
                          ["-DMESHCORE_DUAL_SETTINGS=1", "-DMOTA_X1_LFS_SLOTS=1"]):
                subprocess.run(build + extra, check=True)
                subprocess.run([str(exe)], check=True)
