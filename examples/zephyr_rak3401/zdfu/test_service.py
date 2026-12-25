"""Exercise Zephyr DFU service.c with the real OTAFIX parser on a simulated link."""

import asyncio
import ctypes
import hashlib
import os
from pathlib import Path
import struct
import subprocess
import tempfile
import unittest

import secure_client
from test_client import loader_image


HERE = Path(__file__).resolve().parent
LOADER = Path(os.environ.get("OTAFIX", HERE.parents[3] / "Adafruit_nRF52_Bootloader_OTAFIX"))


def build(out, name, *options):
    # service.c includes these headers. The harness supplies their implementations.
    for path in ("hal/nrf_ficr.h", "zephyr/kernel.h", "zephyr/sys/byteorder.h",
                 "zephyr/bluetooth/bluetooth.h", "zephyr/bluetooth/hci_types.h",
                 "zephyr/bluetooth/conn.h", "zephyr/bluetooth/gatt.h"):
        (out / path).parent.mkdir(parents=True, exist_ok=True)
        (out / path).touch()
    src = LOADER / "src"
    subprocess.run([os.environ.get("CC", "cc"), "-std=c11", "-O2", "-Wall", "-Wextra",
                    "-Werror", "-DSECURE_DFU_HW_VERSION=0x3401", "-I", out,
                    "-I", src, *options, HERE / "test" / (name + ".c"), src / "secure_dfu.c",
                    src / "usb/uf2/bootloader_image.c", "-o", out / name], check=True)
    return out / name


class TestService(unittest.TestCase):
    def test_transport(self):
        with tempfile.TemporaryDirectory() as directory:
            out = Path(directory)
            image = struct.pack("<II", 0x20010000, 0x26009) + bytes(4096 + 8)
            metadata = secure_client.command(image, hashlib.sha256(image).hexdigest())
            (out / "metadata.h").write_text("static const uint8_t metadata[] = {" +
                                            ", ".join(str(x) for x in metadata) + "};\n")
            binary = build(out, "service")
            for mode in ("success", "failure", "timeout"):
                with self.subTest(mode=mode):
                    subprocess.run([binary, mode], check=True, timeout=5)

    async def write_gatt_char(self, uuid, data, response):
        self.assertEqual(uuid, secure_client.CONTROL if response else secure_client.DATA)
        reply = ctypes.create_string_buffer(15)
        length = self.link.write_link(int(response), data, len(data), reply)
        self.assertIn(length, (0, 3, 11, 15))
        if length:
            self.sender.notify(None, reply.raw[:length])

    async def transfer(self, image, loader):
        digest = hashlib.sha256(image)
        metadata = secure_client.command(image, digest.hexdigest(), bootloader=loader)
        self.link.start_link(len(image), digest.digest(), int(loader))
        self.sender = secure_client.Sender(self, 244, 4)
        self.assertFalse(await self.sender.transfer(image, metadata, stop_after_first=True))
        self.link.resume_link()
        self.sender = secure_client.Sender(self, 20 if loader else 244, 4)
        self.assertTrue(await self.sender.transfer(image, metadata))
        self.assertEqual(self.link.installed(image, len(image)), 1)

    def test_link(self):
        app = struct.pack("<II", 0x20010000, 0x26009) + bytes(range(256)) * 2150
        for loader in (False, True):
            with self.subTest(loader=loader), tempfile.TemporaryDirectory() as directory:
                self.link = ctypes.CDLL(str(build(
                    Path(directory), "service_link", "-fPIC", "-shared", "-DNRF52840_XXAA",
                    "-DZDFU_STORAGE_TEST", "-DSECURE_DFU_BOOTLOADER=1",
                    "-DMOTA_NRF52_BL_SIZE=40960", "-DMOTA_NRF52_BL_START=0xf4000",
                    LOADER / "src/sha256.c")))
                self.link.start_link.restype = self.link.resume_link.restype = None
                asyncio.run(asyncio.wait_for(self.transfer(loader_image() if loader else app, loader), 5))


if __name__ == "__main__":
    unittest.main()
