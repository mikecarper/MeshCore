"""Execute actual Secure DFU parsing and storage policy on a fake flash bank."""

import os
from pathlib import Path
import subprocess
import tempfile
import unittest


class StorageTest(unittest.TestCase):
    def test_power_loss(self):
        here = Path(__file__).resolve().parent
        loader = Path(os.environ.get("OTAFIX", here.parents[4] / "Adafruit_nRF52_Bootloader_OTAFIX"))
        src = loader / "src"
        with tempfile.TemporaryDirectory() as tmp:
            binary = Path(tmp) / "storage"
            for loader_support in (False, True):
                with self.subTest(loader_support=loader_support):
                    extra = (["-DSECURE_DFU_BOOTLOADER=1", "-DMOTA_NRF52_BL_SIZE=40960",
                              "-DMOTA_NRF52_BL_START=0xf4000"] if loader_support else [])
                    subprocess.run([
                        os.environ.get("CC", "cc"), "-std=c11", "-Wall", "-Wextra", "-Werror",
                        "-DNRF52840_XXAA", "-DZDFU_STORAGE_TEST", "-DSECURE_DFU_HW_VERSION=0x3401",
                        *extra, "-I", src, here / "storage.c", src / "secure_dfu.c", src / "sha256.c",
                        src / "usb/uf2/bootloader_image.c", "-o", binary,
                    ], check=True)
                    subprocess.run([binary], check=True)


if __name__ == "__main__":
    unittest.main()
