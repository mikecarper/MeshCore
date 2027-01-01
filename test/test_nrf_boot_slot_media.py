"""Run the production external-slot methods against fault-injectable NOR and FAT media."""
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
OTA = ROOT / "src/helpers/ota"


class BootSlotMediaTests(unittest.TestCase):
    def test_swapping_media_and_interrupted_slot_replacement(self):
        compiler = os.environ.get("CXX") or shutil.which("g++") or shutil.which("clang++")
        if not compiler:
            self.skipTest("needs a native C++ compiler")
        nor = (OTA / "OtaStoreQspiNrf52.cpp").read_text()
        sd = (OTA / "OtaStoreSdNrf52.cpp").read_text()
        with tempfile.TemporaryDirectory() as tmp:
            directory = Path(tmp)
            (directory / "nrf.h").write_text("""
#pragma once
#include <stdint.h>
struct Wdt { uint32_t RUNSTATUS=1, RREN=1, RR[8]={}; };
inline Wdt wdt;
#define NRF_WDT (&wdt)
#define WDT_RR_RR_Reload 1u
""")
            bounds = nor[nor.index("uint32_t OtaStoreQspiNrf52::stagingLimit"):
                         nor.index("#ifdef MOTA_BOOT_SLOTS_SUPPORTED\nuint32_t OtaStoreQspiNrf52::qspiBootMedia")]
            operations = nor[nor.index("bool OtaStoreQspiNrf52::rawSlotAreaAvailable"):
                             nor.index("#endif\n\nbool OtaStoreQspiNrf52::saveRollback")]
            operations += nor[nor.index("bool OtaStoreQspiNrf52::saveRollback"):
                              nor.index("bool OtaStoreQspiNrf52::rawErasePage")]
            sd_ops = sd[sd.index("namespace {\n// Each file is one candidate"):
                        sd.index("#endif // MOTA_BOOT_SLOTS_SUPPORTED")]
            (directory / "media.inc").write_text(bounds + operations + sd_ops)
            objects = []
            for source in (OTA / "tinydeflate/deflate.c", OTA / "tinf/tinflate.c"):
                obj = directory / (source.stem + ".o")
                subprocess.run([os.environ.get("CC", "cc"), "-std=c99", "-O1",
                                "-DMESHCORE_TINF_IMPLEMENTATION=1", "-c", str(source), "-o", str(obj)], check=True)
                objects.append(str(obj))
            binary = directory / "test"
            subprocess.run([
                compiler, "-std=c++17", "-Wall", "-Wextra", "-Werror",
                "-DMOTA_NRF52_TEST_APP_BASE=0x26000", "-DMOTA_BOOT_SLOTS_SUPPORTED=1",
                "-DCOMPANION_RADIO_FULL=1",
                "-I", str(directory), "-I", str(ROOT / "test/fixtures/ota_sd_cache/mocks"),
                "-I", str(ROOT / "test/mocks"), "-I", str(ROOT / "src"), "-I", str(OTA),
                str(ROOT / "test/fixtures/nrf_boot_slot_media.cpp"), *objects, "-o", str(binary),
            ], check=True)
            subprocess.run([str(binary)], check=True)
            if os.environ.get("RAK_TEST_SLOT_FIRMWARE"):
                subprocess.run([str(binary), os.environ["RAK_TEST_SLOT_FIRMWARE"]], check=True)


if __name__ == "__main__":
    unittest.main()
