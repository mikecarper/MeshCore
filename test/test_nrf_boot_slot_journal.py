"""Exercise the live switch/catalog code with a simulated flash page and InternalFS."""
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
OTA = ROOT / "src/helpers/ota"


class BootSlotJournalTests(unittest.TestCase):
    def test_restart_at_each_write_boundary(self):
        cxx = os.environ.get("CXX") or shutil.which("g++") or shutil.which("clang++")
        if not cxx:
            self.skipTest("needs a native C++ compiler")
        production = (OTA / "OtaApply.cpp").read_text()
        code = production[production.index("struct BootSlotCatalog {"):
                          production.index("#endif\n\ntemplate <typename Store>\nstatic bool prepare_rollback")]
        # Map the device's physical page to an ordinary byte array in this host process.
        code = code.replace("reinterpret_cast<const uint32_t*>(page)", "flash_words(page)")
        code = code.replace("reinterpret_cast<const volatile uint32_t*>(page)", "flash_words(page)")
        code = code.replace("reinterpret_cast<const uint8_t*>(addr)", "loader_bytes(addr)")
        code = code.replace("reinterpret_cast<const uint8_t*>(first)", "reinterpret_cast<const uint8_t*>(reserved)")
        with tempfile.TemporaryDirectory() as tmp:
            folder = Path(tmp)
            (folder / "journal.inc").write_text(code)
            for ceiling, flags in (("0xD4000", []), ("0xED000", []),
                                   ("0xED000", ["-DMOTA_X1_LFS_SLOTS=1"]),
                                   ("0xD4000", ["-DMESHCORE_DUAL_SETTINGS=1"]),
                                   ("0xED000", ["-DMESHCORE_DUAL_SETTINGS=1"])):
                binary = folder / ("journal" + ceiling)
                subprocess.run([
                    cxx, *flags, "-DCOMPANION_RADIO_FULL=1", "-std=c++17", "-Wall", "-Wextra", "-Werror",
                    "-DMOTA_NRF52_TEST_APP_BASE=" + ("0x27000" if flags else "0x26000"), "-DMOTA_NRF52_TEST_LAYOUT_STAGE_CEILING=" + ceiling,
                    "-I", str(folder), "-I", str(OTA), "-I", str(ROOT / "src"),
                    str(ROOT / "test/fixtures/nrf_boot_slot_journal.cpp"), "-o", str(binary),
                ], check=True)
                subprocess.run([str(binary)], check=True)


if __name__ == "__main__":
    unittest.main()
