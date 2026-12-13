"""Verify that only a completely erased T1000-E NOR can acquire the slot layout."""
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]


class TrackerFlashGuard(unittest.TestCase):
    def test_blank_claim_and_foreign_media(self):
        compiler = os.environ.get("CXX") or shutil.which("g++") or shutil.which("clang++")
        if not compiler:
            self.skipTest("requires a native C++ compiler")
        with tempfile.TemporaryDirectory() as directory:
            exe = Path(directory) / "tracker-test"
            subprocess.run([compiler, "-std=c++11", "-O2", "-Wall", "-Wextra", "-Werror",
                            "-I", str(ROOT / "src/helpers/ota"), str(ROOT / "test/fixtures/t1000_slot_guard.cpp"),
                            "-o", str(exe)], check=True)
            subprocess.run([str(exe)], check=True)

    def test_saved_images_survive_an_interrupted_replacement(self):
        compiler = os.environ.get("CXX") or shutil.which("g++") or shutil.which("clang++")
        if not compiler:
            self.skipTest("requires a native C++ compiler")
        ota = ROOT / "src/helpers/ota"
        source = (ota / "OtaT1000Slots.cpp").read_text()
        with tempfile.TemporaryDirectory() as directory:
            tmp = Path(directory)
            (tmp / "nrf.h").write_text("""
#pragma once
#include <stdint.h>
struct Watchdog { uint32_t RUNSTATUS=1, RREN=1, RR[8]={}; };
inline Watchdog wdt;
#define NRF_WDT (&wdt)
#define WDT_RR_RR_Reload 1u
""")
            (tmp / "t1000_store.inc").write_text(source[source.index("using t1000_slots::Layout;"):source.rindex("#endif")])
            cc = os.environ.get("CC") or shutil.which("gcc") or shutil.which("clang")
            if not cc:
                self.skipTest("requires a native C compiler")
            codec = tmp / "codec.o"
            subprocess.run([cc, "-std=c99", "-O2", "-DOTA_TRANSPORT_DEFLATE_TEST", "-DMOTA_T1000_MANUAL_SLOTS=1", "-c", str(ota / "OtaTinf.c"),
                            "-o", str(codec)], check=True)
            exe = tmp / "tracker-media"
            subprocess.run([compiler, "-std=c++17", "-O2", "-Wall", "-Wextra", "-Werror",
                            "-DMOTA_NRF52_TEST_APP_BASE=0x26000", "-DMOTA_BOOT_SLOTS_SUPPORTED=1", "-DMOTA_T1000_MANUAL_SLOTS=1",
                            "-DCOMPANION_RADIO_FULL=1",
                            "-I", str(tmp), "-I", str(ota), "-I", str(ROOT / "src"), "-I", str(ROOT / "test/mocks"),
                            str(ROOT / "test/fixtures/t1000_slot_media.cpp"), str(codec), "-o", str(exe)], check=True)
            subprocess.run([str(exe)], check=True)
            if os.environ.get("T1000_TEST_FIRMWARE") and os.environ.get("T1000_TEST_VOLUME"):
                subprocess.run([str(exe), os.environ["T1000_TEST_FIRMWARE"], os.environ["T1000_TEST_VOLUME"]], check=True)
            # Run the same production callbacks against the board's actual
            # LittleFS version when the nRF52 framework is available.
            lfs = Path(os.environ.get("T1000_TEST_LITTLEFS",
                       Path.home() / ".platformio/packages/framework-arduinoadafruitnrf52/libraries/Adafruit_LittleFS/src/littlefs"))
            if (lfs / "lfs.c").exists() or "T1000_TEST_LITTLEFS" in os.environ:
                volume = (ota / "CompanionBookVolume.cpp").read_text()
                (tmp / "book_volume.inc").write_text(volume[volume.index("namespace mesh { namespace ota {"):volume.rindex("#endif")])
                objects = []
                for name in ("lfs", "lfs_util"):
                    obj = tmp / (name + ".o")
                    subprocess.run([cc, "-std=c99", "-O2", "-c", str(lfs / (name + ".c")), "-o", str(obj)], check=True)
                    objects.append(str(obj))
                build = [compiler, "-std=c++17", "-O2", "-Wall", "-Wextra", "-Werror",
                                "-DMOTA_NRF52_TEST_APP_BASE=0x27000", "-DMOTA_BOOT_SLOTS_SUPPORTED=1",
                                "-DMOTA_T1000_MANUAL_SLOTS=1", "-DCOMPANION_RADIO_FULL=1", "-DCOMPANION_FEATURE_BOOKS=1", "-DMESH_READER_NOR=1",
                                "-I", str(tmp), "-I", str(ota), "-I", str(ROOT / "src"), "-I", str(ROOT / "test/mocks"),
                                "-I", str(lfs), str(ROOT / "test/fixtures/t1000_slot_media.cpp"), str(codec),
                                *objects, "-o", str(exe)]
                subprocess.run(build, check=True)
                args = [os.environ["T1000_TEST_FIRMWARE"]] if os.environ.get("T1000_TEST_FIRMWARE") else []
                subprocess.run([str(exe), *args], check=True)
                subprocess.run([*build, "-DMESH_READER_NOR_2M=1"], check=True)
                subprocess.run([str(exe)], check=True)


if __name__ == "__main__":
    unittest.main()
