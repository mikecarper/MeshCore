"""Check S113 and S140 native packaging boundaries without a toolchain or hardware."""

import importlib.util
from pathlib import Path
import struct
import tempfile
import unittest

spec = importlib.util.spec_from_file_location("native_package", Path(__file__).with_name("package.py"))
package = importlib.util.module_from_spec(spec)
spec.loader.exec_module(package)


class TestLayout(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.build = Path(tmp.name)
        (self.build / "zephyr").mkdir()

    def fixture(self, s113):
        base = 0x1c000 if s113 else 0x26000
        size = 0xd2000 - base
        (self.build / "CMakeCache.txt").write_text(
            "CMAKE_PROJECT_NAME:STATIC=meshcore_native\n"
            "CACHED_BOARD:STRING=mesh_t096/nrf52840\n"
            "MESH_NATIVE_TRIAL:BOOL=OFF\n"
            "MESH_NATIVE_S113:BOOL=" + ("ON" if s113 else "OFF") + "\n")
        (self.build / "zephyr/.config").write_text(
            f"CONFIG_FLASH_LOAD_OFFSET={base:#x}\nCONFIG_FLASH_LOAD_SIZE={size:#x}\n")
        # A plausible reset address for both layouts must not decide the profile.
        data = struct.pack("<II", 0x20038000, 0x30001) + b"mesh_t096\0v1.19-zephyr-dev\0"
        data += package.S113 if s113 else package.S140
        self.binary = self.build / "zephyr/zephyr.bin"
        self.binary.write_bytes(data.ljust(size, b"\xff"))

    def test_maximum_and_bond_boundary(self):
        for s113 in (False, True):
            self.fixture(s113)
            data = package.check(self.build, "t096", False, s113)
            self.assertEqual(len(data), (728 if s113 else 688) * 1024)
            self.binary.write_bytes(data + bytes(4))
            with self.assertRaisesRegex(ValueError, "extent"):
                package.check(self.build, "t096", False, s113)

    def test_wrong_board_flag_or_binary(self):
        for s113 in (False, True):
            self.fixture(s113)
            with self.assertRaisesRegex(ValueError, "board"):
                package.check(self.build, "gat562_30s", False, s113)
            with self.assertRaisesRegex(ValueError, "selection"):
                package.check(self.build, "t096", False, not s113)
            old, new = (package.S113, package.S140) if s113 else (package.S140, package.S113)
            self.binary.write_bytes(self.binary.read_bytes().replace(old, new))
            with self.assertRaisesRegex(ValueError, "SoftDevice"):
                package.check(self.build, "t096", False, s113)

    def test_stale_partition(self):
        self.fixture(True)
        (self.build / "zephyr/.config").write_text(
            "CONFIG_FLASH_LOAD_OFFSET=0x26000\nCONFIG_FLASH_LOAD_SIZE=0xac000\n")
        with self.assertRaisesRegex(ValueError, "partition"):
            package.check(self.build, "t096", False, True)


if __name__ == "__main__":
    unittest.main()
