"""Signed receiver tests with temporary keys, simulated flash and real P-256."""
import asyncio
import ctypes
from hashlib import sha256
import os
from pathlib import Path
import struct
import subprocess
import tempfile
import unittest
import zlib

from cryptography.hazmat.primitives import hashes
from cryptography.hazmat.primitives.asymmetric import ec, utils

import build_set
import pins
import secure_client as client
import signed_set
import test_service
from test_client import IMAGE, loader_image

HW = pins.BOARDS["rak3401"][0]


def loader(version, marker=signed_set.MARKER, name=b"3401_DFU"):
    data = bytearray(loader_image())
    data[512:528] = marker
    data[528] = 22
    struct.pack_into("<16sI", data, len(data)-52, name, 0)
    struct.pack_into("<I", data, len(data)-20, version)
    struct.pack_into("<I", data, len(data)-36, zlib.crc32(data))
    return bytes(data)


def metadata(data, key, hw=HW, bl=False):
    init = client.init_command(data, sha256(data).hexdigest(), hw, bootloader=bl, signed=True)
    r, s = utils.decode_dss_signature(key.sign(init, ec.ECDSA(hashes.SHA256())))
    return client.signed_command(init, r.to_bytes(32, "little") + s.to_bytes(32, "little"))


class SignedRecovery(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        tmp = tempfile.TemporaryDirectory()
        cls.addClassCleanup(tmp.cleanup)
        out = Path(tmp.name)
        cls.key = ec.generate_private_key(ec.SECP256R1())
        pub = signed_set.public_bytes(cls.key.public_key())
        (out / "test_key.h").write_text(f"""#define ZDFU_PUBLIC_KEY {pins.blob(pub)}
#define ZDFU_DEVICE_NAME "3401_DFU"
#define ZDFU_BOARD_ID 0x239a0029
""")
        ota = Path(os.environ.get("OTAFIX", build_set.DEFAULT_LOADER))
        src = ota / "src"
        tc = ota / "lib/tinycrypt/lib"
        lib = out / "signed.so"
        cls.options = ["-fPIC", "-shared", "-DNRF52840_XXAA", "-DZDFU_STORAGE_TEST",
                       "-DZDFU_SIGNED", "-DSIGNED_FW", "-DSECURE_DFU_BOOTLOADER",
                       "-DMOTA_NRF52_BL_START=0xf4000", "-DMOTA_NRF52_BL_SIZE=40960",
                       "-USECURE_DFU_HW_VERSION", f"-DSECURE_DFU_HW_VERSION={HW}", "-I", tc / "include",
                       "-include", out / "test_key.h", src / "sha256.c", tc / "source/ecc.c",
                       tc / "source/ecc_dsa.c", tc / "source/utils.c", tc / "source/ecc_platform_specific.c"]
        subprocess.run([os.environ.get("CC", "cc"), "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror",
                        "-I", src, *cls.options, build_set.HERE / "test/signed_storage.c",
                        src / "secure_dfu.c", src / "usb/uf2/bootloader_image.c", "-o", lib], check=True)
        cls.api = ctypes.CDLL(str(lib))
        cls.api.transfer.argtypes = (ctypes.c_char_p, ctypes.c_uint, ctypes.c_char_p, ctypes.c_uint)

    def setUp(self):
        self.api.install_fixture(loader(0x02041705))
        self.api.checkpoint_flash()
        self.api.reset_flash(0, 0)

    def send(self, dat, image):
        return self.api.transfer(dat, len(dat), image, len(image))

    def test_signed_disconnect_and_changed_packet_size(self):
        async def send(link, data, bl):
            dat = metadata(data, self.key, bl=bl)
            link.start_link(len(data), loader(0x02041705), int(bl))
            peer = test_service.TestService()
            peer.link = link
            peer.sender = client.Sender(peer, 20, 4)
            self.assertFalse(await peer.sender.transfer(data, dat, stop_after_first=True))
            # Disconnect 732 bytes into the next page, as observed on the
            # RAK3401. Change both write size and PRN on the new connection.
            await peer.sender.control(client.CREATE, struct.pack("<BI", client.DATA_OBJ, client.PAGE))
            for pos in range(client.PAGE, client.PAGE + 732, 244):
                await peer.write_gatt_char(client.DATA, data[pos:pos+244], response=False)
            link.resume_link()
            peer.sender = client.Sender(peer, 182, 0)
            self.assertEqual(await peer.sender.select(client.DATA_OBJ, data, False), client.PAGE + 732)
            self.assertTrue(await peer.sender.transfer(data, dat))
            self.assertEqual(link.installed(data, len(data)), 1)

        for bl, data in ((False, IMAGE), (True, loader(0x02041706))):
            with tempfile.TemporaryDirectory() as tmp:
                lib = test_service.build(Path(tmp), "service_link", *self.options)
                asyncio.run(send(ctypes.CDLL(str(lib)), data, bl))

    def test_rejected_before_erase(self):
        dat = metadata(IMAGE, self.key)
        wrong = ec.generate_private_key(ec.SECP256R1())
        for packet in (dat[:-1], dat[:-1] + bytes([dat[-1] ^ 1]), dat + b"\0",
                       metadata(IMAGE, wrong), metadata(IMAGE, self.key, pins.BOARDS["t096"][0]),
                       client.command(IMAGE, sha256(IMAGE).hexdigest(), HW)):
            self.assertEqual(self.send(packet, IMAGE), -1)
            self.assertTrue(self.api.untouched())
        for revision in (4, 5):
            image = loader(0x02041700 + revision)
            self.assertEqual(self.send(metadata(image, self.key, bl=True), image), -2)
            self.assertTrue(self.api.untouched())

    def test_wrong_layout_and_corrupt_data(self):
        for image in (loader(0x02041706, build_set.MARKER),
                      loader(0x02041706, name=b"T096_DFU")):
            self.api.reset_flash(0, 0)
            self.assertEqual(self.send(metadata(image, self.key, bl=True), image), -4)
            self.assertFalse(self.api.authorized(1))
            self.assertTrue(self.api.protected_regions_intact(1))
        self.api.reset_flash(0, 0)
        self.assertEqual(self.send(metadata(IMAGE, self.key), IMAGE[:-1] + b"\0"), -4)
        self.assertFalse(self.api.authorized(0))

    def test_each_erase_write_and_metadata_commit(self):
        for bl, data in enumerate((IMAGE, loader(0x02041706))):
            packet = metadata(data, self.key, bl=bool(bl))
            self.api.reset_flash(0, 0)
            count = self.send(packet, data)
            self.assertGreater(count, 0)
            self.assertTrue(self.api.authorized(bl))
            for op in range(1, count+1):
                for point in range(3):
                    self.api.reset_flash(op, point)
                    self.assertLess(self.send(packet, data), 0)
                    self.assertTrue(self.api.protected_regions_intact(bl))
                    # A completed physical write can report an error. Never
                    # authorize a partial image or a partial command.
                    self.assertEqual(self.api.authorized(bl), op == count and point == 2)
                    if bl:
                        self.assertTrue(self.api.authorized(0))
            self.api.reset_flash(0, 0)
            self.assertEqual(self.send(packet, data), count)
            self.api.checkpoint_flash()


if __name__ == "__main__":
    unittest.main()
