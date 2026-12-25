"""Run a pinned GP37 recovery ZIP through GATT, the DFU parser and flash model."""
import argparse
import asyncio
import ctypes
from hashlib import sha256
from pathlib import Path
import struct
import tempfile
import unittest
import zipfile

import pins
import secure_client as client
import test_service

MARKER = b"MOTAFS01MOTAGP37MOTASD03"


async def exercise(board, loader, image, dat):
    hw = pins.BOARDS[board][0]
    if len(loader) != 40960 or loader.count(MARKER) != 1:
        raise ValueError("expected one GP37 loader descriptor")
    pos = loader.index(MARKER) + len(MARKER) + 64
    device, first, second = struct.unpack_from("<III", loader, pos + 64)
    expected = ((first, loader[pos:pos + 32]), (second, loader[pos + 32:pos + 64]))
    digest = sha256(image)
    if device != hw or (len(image), digest.digest()) not in expected:
        raise ValueError("app is not enrolled on this loader")
    if dat != client.command(image, digest.hexdigest(), hw, repeater=True):
        raise ValueError("mismatched Secure DFU init command")
    with tempfile.TemporaryDirectory() as tmp:
        lib = test_service.build(Path(tmp), "service_link", "-shared", "-fPIC",
                                 "-DNRF52840_XXAA", "-DZDFU_STORAGE_TEST", "-DZDFU_REPEATER",
                                 "-USECURE_DFU_HW_VERSION", f"-DSECURE_DFU_HW_VERSION={hw}",
                                 test_service.LOADER / "src/sha256.c")
        peer = test_service.TestService()
        link = peer.link = ctypes.CDLL(str(lib))
        link.start_link.restype = link.resume_link.restype = None
        link.start_link(len(image), loader, 0)
        peer.sender = client.Sender(peer, 244, 4)
        peer.assertFalse(await peer.sender.transfer(image, dat, stop_after_first=True))
        link.resume_link()
        peer.sender = client.Sender(peer, 182, 0)
        peer.assertTrue(await peer.sender.transfer(image, dat))
        peer.assertEqual(link.installed(image, len(image)), 1)


class Repeater(unittest.TestCase):
    def test_max_app_and_other_board(self):
        image = struct.pack("<II", 0x20030000, 0x26009) + bytes(696 * 1024 - 8)
        loader = bytearray(40960)
        hw = pins.BOARDS["rak3401"][0]
        loader[:len(MARKER)] = MARKER
        pos = len(MARKER) + 64
        digest = sha256(image)
        loader[pos:pos + 32] = digest.digest()
        struct.pack_into("<III", loader, pos + 64, hw, len(image), 0)
        dat = client.command(image, digest.hexdigest(), hw, repeater=True)
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "app-recovery.zip"
            client.write_package(path, image, dat, False)
            target = (path, digest.hexdigest(), hw)
            self.assertEqual(client.read_package(*target, repeater=True), (image, dat))
            for options in ({}, {"repeater": True, "bootloader": True},
                            {"repeater": True, "verify_key": path}):
                with self.assertRaises(ValueError):
                    client.read_package(*target, **options)
        asyncio.run(exercise("rak3401", bytes(loader), image, dat))
        with self.assertRaises(ValueError):
            asyncio.run(exercise("t096", bytes(loader), image, dat))
        with self.assertRaises(ValueError):
            client.command(image, digest.hexdigest())  # Companion limit remains in force.
        with self.assertRaises(ValueError):
            client.command(image + bytes(4), sha256(image + bytes(4)).hexdigest(), hw, repeater=True)


if __name__ == "__main__":
    from intelhex import IntelHex

    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("board", choices=pins.BOARDS)
    parser.add_argument("loader", type=Path, help="Matched OTAFIX HEX")
    parser.add_argument("packages", type=Path, nargs="+")
    args = parser.parse_args()
    flash = IntelHex(str(args.loader)).tobinstr(start=0xf4000, end=0xfdfff)
    for path in args.packages:
        with zipfile.ZipFile(path) as archive:
            digest = sha256(archive.read("application.bin")).hexdigest()
        image, dat = client.read_package(path, digest, pins.BOARDS[args.board][0], repeater=True)
        asyncio.run(exercise(args.board, flash, image, dat))
        print(f"PASS {args.board} {path.name} verified with reconnect")
