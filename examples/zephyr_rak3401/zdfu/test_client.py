"""Check secure_client against the actual OTAFIX object parser, without BLE."""

import contextlib
import ctypes
import hashlib
import io
import os
from pathlib import Path
import struct
import subprocess
import tempfile
from types import SimpleNamespace
import unittest
import zipfile
import zlib

import secure_client as dfu


HERE = Path(__file__).resolve().parent
OTAFIX = Path(os.environ.get("OTAFIX", HERE.parents[3] / "Adafruit_nRF52_Bootloader_OTAFIX"))
IMAGE = struct.pack("<II", 0x20030000, dfu.BASE + 9) + bytes(range(256)) * 37
DIGEST = hashlib.sha256(IMAGE).hexdigest()


def loader_image():
    image = bytearray(dfu.LOADER_SIZE)
    struct.pack_into("<II", image, 0, 0x20030000, dfu.LOADER + 9)
    struct.pack_into("<8sHHIII16sI", image, -76, b"BLMFCRC1", 1, 44, dfu.LOADER,
                     len(image), 0x239a0029, b"3401_DFU", 0)
    struct.pack_into("<8sHHIHHIHHI", image, -32, b"BLM2SOFT", 2, 32,
                     0x02041702, 140, 0xb6, dfu.BASE, 1, 0, 0)
    struct.pack_into("<I", image, -36, zlib.crc32(image))
    return bytes(image)


class Package(unittest.TestCase):
    def test_package(self):
        with tempfile.TemporaryDirectory(dir=HERE) as tmp:
            source, archive = Path(tmp) / "app.bin", Path(tmp) / "app.zip"
            source.write_bytes(IMAGE)
            with contextlib.redirect_stdout(io.StringIO()):
                dfu.pack(source, archive, DIGEST)
            image, dat = dfu.read_package(archive, DIGEST)
            self.assertEqual(image, IMAGE)
            self.assertIn(hashlib.sha256(image).digest()[::-1], dat)
            with self.assertRaisesRegex(ValueError, "metadata"):
                dfu.read_package(archive, DIGEST, dfu.HW_VERSION, 0xb6)
            with self.assertRaisesRegex(ValueError, "metadata"):
                dfu.read_package(archive, DIGEST, 0x1234)
            with self.assertRaisesRegex(ValueError, "SHA"):
                dfu.read_package(archive, "0" * 64)
            with self.assertRaises(FileExistsError):
                dfu.pack(source, archive, DIGEST)
            with zipfile.ZipFile(archive, "a") as z:
                z.writestr("bootloader.bin", b"unexpected")
            with self.assertRaisesRegex(ValueError, "application files"):
                dfu.read_package(archive, DIGEST)

    def test_vectors_and_layout(self):
        for image in [b"", IMAGE[:-1], IMAGE.ljust(dfu.LIMIT - dfu.BASE + 4, b"\xff"),
                      bytes(4) + IMAGE[4:], IMAGE[:4] + struct.pack("<I", dfu.LIMIT + 1),
                      IMAGE[:4] + struct.pack("<I", dfu.BASE)]:
            with self.assertRaises(ValueError):
                dfu.command(image, hashlib.sha256(image).hexdigest())

    def test_only_explicit_loader(self):
        image = loader_image()
        sha = hashlib.sha256(image).hexdigest()
        with tempfile.TemporaryDirectory(dir=HERE) as tmp:
            source, archive = Path(tmp) / "bl.bin", Path(tmp) / "bl.zip"
            source.write_bytes(image)
            with self.assertRaisesRegex(ValueError, "reset vector"):
                dfu.pack(source, archive, sha)
            with contextlib.redirect_stdout(io.StringIO()):
                dfu.pack(source, archive, sha, bootloader=True)
            with self.assertRaisesRegex(ValueError, "application files"):
                dfu.read_package(archive, sha)
            self.assertEqual(dfu.read_package(archive, sha, bootloader=True)[0], image)
        bad = image[:8] + b"XXXX" + image[12:]
        with self.assertRaisesRegex(ValueError, "CRC"):
            dfu.command(bad, hashlib.sha256(bad).hexdigest(), bootloader=True)
        with self.assertRaisesRegex(ValueError, "40 KiB"):
            dfu.command(IMAGE, DIGEST, bootloader=True)

    def test_exact_advertisement(self):
        d = SimpleNamespace(address="01:02:03:04:05:06")
        a = SimpleNamespace(local_name="ZDFU", service_uuids=[dfu.SERVICE])
        self.assertTrue(dfu.matches(d, a, d.address, "ZDFU"))
        self.assertFalse(dfu.matches(d, a, d.address, "zdfu"))
        self.assertFalse(dfu.matches(d, a, "01:02:03:04:05:07", "ZDFU"))
        a.service_uuids = []
        self.assertFalse(dfu.matches(d, a, d.address, "ZDFU"))


class Protocol(unittest.IsolatedAsyncioTestCase):
    @classmethod
    def setUpClass(cls):
        tmp = tempfile.TemporaryDirectory(dir=HERE)
        cls.addClassCleanup(tmp.cleanup)
        library = Path(tmp.name) / "protocol.so"
        # Keep OTAFIX's test flash model. Its default FWID describes S140.
        adapter = """
        #define secure_dfu_fwid test_stock_fwid
        #define dfu_power_low test_good_power
        #include "secure_dfu_host.c"
        #undef secure_dfu_fwid
        #undef dfu_power_low
        uint16_t secure_dfu_fwid(void) { return 0xfffe; }
        static bool low_power;
        void test_power(int low) { low_power = low != 0; }
        bool dfu_power_low(void) { return low_power; }
        """
        src = OTAFIX / "src"
        subprocess.run([os.environ.get("CC", "cc"), "-std=c11", "-O2", "-shared", "-fPIC",
                        "-DNRF52840_XXAA", "-DSECURE_DFU_HW_VERSION=0x3401", "-I", src, "-I", OTAFIX / "test",
                        "-DSECURE_DFU_BOOTLOADER=1", "-DMOTA_NRF52_BL_SIZE=40960",
                        "-DMOTA_NRF52_BL_START=0xf4000",
                        src / "secure_dfu.c", src / "sha256.c", src / "usb/uf2/bootloader_image.c",
                        "-x", "c", "-", "-o", library], check=True, text=True, input=adapter,
                       env=dict(os.environ, TMPDIR=tmp.name))
        cls.api = ctypes.CDLL(str(library))
        cls.api.test_completed.restype = ctypes.c_bool
        cls.api.test_flash.restype = ctypes.c_void_p
        for fn in (cls.api.test_control, cls.api.test_packet):
            fn.argtypes = [ctypes.c_void_p, ctypes.c_size_t, ctypes.c_void_p]
            fn.restype = ctypes.c_size_t

    def setUp(self):
        self.api.test_reset()
        self.api.test_power(0)
        self.output = io.StringIO()
        self.enter_context = contextlib.redirect_stdout(self.output)
        self.enter_context.__enter__()
        self.addCleanup(self.enter_context.__exit__, None, None, None)
        self.metadata = dfu.command(IMAGE, DIGEST)
        self.corrupt_receipt = False
        self.drop_at_offset = None
        self.data_offset = 0
        self.sender = dfu.Sender(self, 244, 4)

    async def write_gatt_char(self, uuid, data, response):
        self.assertEqual(response, uuid == dfu.CONTROL)
        self.assertIn(uuid, (dfu.CONTROL, dfu.DATA))
        out = ctypes.create_string_buffer(15)
        if uuid == dfu.CONTROL:
            size = self.api.test_control(data, len(data), out)
        else:
            self.assertLessEqual(len(data), self.sender.size)
            size = self.api.test_packet(data, len(data), out)
            if self.api.test_writes():
                self.data_offset += len(data)
                if self.drop_at_offset and self.data_offset >= self.drop_at_offset:
                    raise ConnectionError("deliberate partial page")
        if size:
            reply = out.raw[:size]
            if self.corrupt_receipt and not response:
                reply = reply[:-1] + bytes([reply[-1] ^ 1])
            self.sender.notify(None, reply)

    def check_final(self):
        self.assertTrue(self.api.test_completed())
        self.assertEqual(self.api.test_writes(), 3)
        self.assertEqual(self.api.test_begins(), 1)
        self.assertEqual(self.api.test_finishes(), 1)
        self.assertEqual(ctypes.string_at(self.api.test_flash(), len(IMAGE)), IMAGE)

    async def test_fresh_then_resume_completed(self):
        self.assertTrue(await self.sender.transfer(IMAGE, self.metadata, fresh=True))
        self.check_final()
        self.sender = dfu.Sender(self, 20, 2)
        self.assertTrue(await self.sender.transfer(IMAGE, self.metadata))
        self.check_final()

    async def test_loader(self):
        image = loader_image()
        metadata = dfu.command(image, hashlib.sha256(image).hexdigest(), bootloader=True)
        self.assertTrue(await self.sender.transfer(image, metadata, fresh=True))
        self.assertTrue(self.api.test_completed())
        self.assertEqual(self.api.test_writes(), 10)
        self.assertEqual(ctypes.string_at(self.api.test_flash(), len(image)), image)

    async def test_stop_and_resume(self):
        self.assertFalse(await self.sender.transfer(IMAGE, self.metadata, stop_after_first=True))
        self.assertFalse(self.api.test_completed())
        self.assertEqual(self.api.test_writes(), 1)
        with self.assertRaisesRegex(ValueError, "empty"):
            await self.sender.transfer(IMAGE, self.metadata, fresh=True)
        self.sender = dfu.Sender(self, 20, 8)
        self.assertTrue(await self.sender.transfer(IMAGE, self.metadata))
        self.check_final()

    async def test_stop_and_restart(self):
        self.assertFalse(await self.sender.transfer(IMAGE, self.metadata, stop_after_first=True))
        self.api.test_reset()
        self.sender = dfu.Sender(self, 244, 1)
        self.assertTrue(await self.sender.transfer(IMAGE, self.metadata, fresh=True))
        self.check_final()

    async def test_resume_after_create_before_first_byte(self):
        self.assertFalse(await self.sender.transfer(IMAGE, self.metadata, stop_after_first=True))
        await self.sender.control(dfu.CREATE, struct.pack("<BI", dfu.DATA_OBJ, dfu.PAGE))
        self.sender = dfu.Sender(self, 244, 8)
        self.assertTrue(await self.sender.transfer(IMAGE, self.metadata))
        self.check_final()

    async def test_resume_must_not_skip_an_uncommitted_page(self):
        image = IMAGE + bytes(dfu.PAGE)
        metadata = dfu.command(image, hashlib.sha256(image).hexdigest())
        self.drop_at_offset = dfu.PAGE
        with self.assertRaises(ConnectionError):
            await self.sender.transfer(image, metadata)
        self.api.test_power(1)
        self.drop_at_offset = None
        self.sender = dfu.Sender(self, 244, 4)
        with self.assertRaisesRegex(ValueError, "did not commit"):
            await self.sender.transfer(image, metadata)
        self.assertEqual(self.api.test_writes(), 1)
        self.assertFalse(self.api.test_completed())

    async def test_resume_still_requires_final_execute(self):
        self.drop_at_offset = len(IMAGE) - dfu.PAGE
        with self.assertRaises(ConnectionError):
            await self.sender.transfer(IMAGE, self.metadata)
        self.api.test_power(1)
        self.sender = dfu.Sender(self, 244, 4)
        with self.assertRaisesRegex(dfu.DfuStatus, "opcode 4 failed with status 0x08"):
            await self.sender.transfer(IMAGE, self.metadata)
        self.assertFalse(self.api.test_completed())

    async def test_mid_page_disconnect(self):
        self.drop_at_offset = 500
        with self.assertRaises(ConnectionError):
            await self.sender.transfer(IMAGE, self.metadata)
        self.sender = dfu.Sender(self, 20, 4)
        self.drop_at_offset = None
        self.assertTrue(await self.sender.transfer(IMAGE, self.metadata))
        self.check_final()

    async def test_bad_prn(self):
        self.corrupt_receipt = True
        with self.assertRaisesRegex(ValueError, "packet receipt"):
            await self.sender.transfer(IMAGE, self.metadata)
        self.assertEqual(self.api.test_begins(), 0)

    async def test_wrong_fwid(self):
        with self.assertRaisesRegex(ValueError, "opcode 4 failed"):
            await self.sender.transfer(IMAGE, dfu.command(IMAGE, DIGEST, dfu.HW_VERSION, 0xb6))
        self.assertEqual(self.api.test_begins(), 0)

    async def test_write_rejection(self):
        self.api.test_fail_write(True)
        with self.assertRaisesRegex(ValueError, "opcode 4 failed"):
            await self.sender.transfer(IMAGE, self.metadata)
        self.assertFalse(self.api.test_completed())


if __name__ == "__main__":
    unittest.main()
