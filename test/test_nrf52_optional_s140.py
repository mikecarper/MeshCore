"""Exercise the GP24 and GP37 ARM SVC and flash paths under Unicorn."""

from hashlib import sha256
import importlib.util
import os
from pathlib import Path
import shutil
import struct
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
PACKAGES = Path(os.environ.get("PLATFORMIO_CORE_DIR", Path.home() / ".platformio")) / "packages"
HELPERS = ROOT / "src/helpers/nrf52"
PROBE = r"""
#include "OptionalS140.h"
SVCALL(0x80, uint32_t, four_args(uint32_t, uint32_t, uint32_t, uint32_t));
#define ENTRY extern "C" __attribute__((used, noinline)) uint32_t
ENTRY enabled(uint8_t *value) { return sd_softdevice_is_enabled(value); }
ENTRY erase(uint32_t page) { return sd_flash_page_erase(page); }
ENTRY program(uint32_t *dst, uint32_t *src, uint32_t n) { return sd_flash_write(dst, src, n); }
ENTRY wait_event() { return sd_app_evt_wait(); }
ENTRY probe(uint32_t a, uint32_t b, uint32_t c, uint32_t d) { return four_args(a,b,c,d); }
#if defined(MESH_GP37_BLE_RECOVERY)
ENTRY route(uint32_t magic) { return gp37_capture_route(magic); }
#endif
ENTRY allowed(uint32_t address) { return mesh_nvmc_address_allowed(address); }
#if MOTA_PREAPP_PAGES == 37
// The hybrid store fixture covers the full digest and loan policy. Supply
// both outcomes here to exercise the real SVC wrappers and NVMC writer.
static volatile uint32_t floor_address = 0x26000;
extern "C" uint32_t mota_gp37_storage_begin(void) { return floor_address; }
ENTRY permit(uint32_t value) { floor_address = value; return floor_address; }
#endif
"""


class OptionalS140Test(unittest.TestCase):
    def test_optional_supervisor_calls(self):
        self.run_profile(24)

    def test_gp37_direct_mbr(self):
        for board in (None, "HELTEC_TOWER_V2", "GAT562_30S_MESH_KIT"):
            with self.subTest(board=board):
                self.run_profile(37, board)

    def test_gp37_recovery_routing(self):
        self.run_profile(37, "HELTEC_T096", recovery=True)

    def run_profile(self, pages, board=None, recovery=False):
        try:
            from unicorn import UC_HOOK_INTR, UC_HOOK_MEM_WRITE
            from unicorn.arm_const import (UC_ARM_REG_LR, UC_ARM_REG_PC, UC_ARM_REG_PRIMASK,
                                           UC_ARM_REG_R0, UC_ARM_REG_SP)
            spec = importlib.util.spec_from_file_location(
                "arm_image", ROOT / "examples/rak_location/tests/arm_image.py")
            images = importlib.util.module_from_spec(spec)
            spec.loader.exec_module(images)
        except ImportError as exc:
            self.skipTest(str(exc))
        compiler = PACKAGES / "toolchain-gccarmnoneeabi/bin/arm-none-eabi-g++"
        if not compiler.is_file():
            compiler = shutil.which("arm-none-eabi-g++")
        nordic = PACKAGES / "framework-arduinoadafruitnrf52/cores/nRF5/nordic"
        sdk = nordic / "softdevice/s140_nrf52_6.1.1_API/include"
        cmsis = PACKAGES / "framework-cmsis/CMSIS/Core/Include"
        if not compiler or not sdk.is_dir() or not cmsis.is_dir():
            self.skipTest("requires the nRF52840 SDK and Arm compiler")
        with tempfile.TemporaryDirectory() as work:
            source = Path(work) / "probe.cpp"
            elf = Path(work) / "probe.elf"
            source.write_text(PROBE)
            subprocess.run([
                compiler, "-mcpu=cortex-m4", "-mthumb", "-Os", "-flto", "-nostdlib",
                "-ffreestanding", "-DNRF52_PLATFORM", "-DNRF52840_XXAA",
                "-DMESH_NRF52_OPTIONAL_S140=1", f"-DMOTA_PREAPP_PAGES={pages}",
                "-DMESH_NRF52_RESIDENT_UPDATE=1",
                *([f"-D{board}=1"] if board else []),
                *(["-DMESH_GP37_BLE_RECOVERY=1", "-DMOTA_TARGET_ID=0x5A009610"] if recovery else []),
                "-I", HELPERS, "-I", nordic / "nrfx/mdk", "-I", sdk, "-I", cmsis,
                "-include", HELPERS / "SoftDeviceSvcCompat.h",
                "-Wl,-Ttext=0x26000", "-Wl,-Tdata=0x20001000", "-Wl,-e,enabled",
                "-Wl,-u,mesh_flash_nrf5x_write_preapp", source, "-x", "c",
                HELPERS.parent / "ota/OtaPreApp.c", "-lc", "-lgcc", "-o", elf,
            ], check=True, timeout=30)
            app = images.ArmImage(elf)

        cpu = app.cpu
        cpu.mem_map(0x10000000, 8192)  # FICR and UICR
        app.put_word(0x10000010, 4096)
        app.put_word(0x10000100, 0x52840)
        app.put_word(0x10001014, 0xF4000)
        cpu.mem_map(0x4001E000, 4096)
        cpu.mem_map(0xE000E000, 4096)
        app.put_word(0x4001E400, 1)  # NVMC READY
        app.put_word(0xE000ED08, 0x26000)  # SCB VTOR
        svcs = []

        def svc(cpu, exception, context):
            pc = cpu.reg_read(UC_ARM_REG_PC)
            svcs.append((cpu.mem_read(pc - 2, 1)[0], [app.arg(i) for i in range(4)]))
            cpu.reg_write(UC_ARM_REG_R0, 0x123)

        erases = []

        def erase_page(cpu, access, address, size, value, context):
            erases.append(value)
            cpu.mem_write(value, b"\xff" * 4096)

        cpu.hook_add(UC_HOOK_INTR, svc)
        cpu.hook_add(UC_HOOK_MEM_WRITE, erase_page, begin=0x4001E508, end=0x4001E508)
        ram = 0x20010000
        app.put_word(ram, 0x12345678)
        self.assertEqual(app.call("enabled", ram), 0)
        self.assertEqual(app.word(ram), 0x12345600)
        self.assertNotEqual(app.call("wait_event"), 0)
        # The 40 KiB loader scan and full-page verification need more than
        # the 20,000 instructions allowed by ArmImage.call().
        def preapp(address, size=4):
            cpu.reg_write(UC_ARM_REG_SP, 0x2003ff00)
            cpu.reg_write(UC_ARM_REG_LR, app.stop | 1)
            for reg, value in zip(images.REGS, (address, ram, size)):
                cpu.reg_write(reg, value)
            cpu.emu_start(app.symbols["mesh_flash_nrf5x_write_preapp"] | 1, app.stop, count=500000)
            self.assertEqual(cpu.reg_read(UC_ARM_REG_PC), app.stop)
            return struct.unpack("<i", struct.pack("<I", app.arg(0)))[0]

        marker = b"MOTARAMA" + struct.pack("<HHI", 1, 72, 65536) + b"MOTAFS01"
        if pages == 37:
            if recovery:
                # The default SD03 recovery profile advertises retained low RAM.
                marker = marker[:16] + b"MOTALR20" + marker[16:]
                # Only a loader-confirmed SD boot may issue Nordic SVCs.
                self.assertEqual(app.call("route", 0x66), 0)
                self.assertEqual(app.call("probe", 1, 2, 3, 4), 0x123)
                self.assertEqual(svcs.pop(), (0x80, [1, 2, 3, 4]))
                for magic in (0x67, 0x64, 0, 0x65):
                    self.assertEqual(app.call("route", magic), int(magic == 0x65))
                    self.assertEqual(app.call("enabled", ram), 0)
                    self.assertFalse(svcs)
            self.check_gp37(app, preapp, marker, ram, svcs, erases, board)
            return

        # Only the dedicated GP24 writer may touch [0xE000, 0x26000).
        self.assertEqual(app.call("allowed", 0xDFFF), 0)
        self.assertEqual(app.call("allowed", 0xE000), 1)
        for invalid in (b"MOTAGP16MOTASD01", b"MOTAGP24" + b"\xff" * 8):
            cpu.mem_write(0xF4000, marker + invalid)
            self.assertEqual(preapp(0xE000), -1)
        cpu.mem_write(0xF4000, marker + b"MOTAGP24MOTASD01")
        for address in (0, 0x1000, 0xDFFC, 0x26000, 0xF4000):
            self.assertEqual(preapp(address), -1)
        self.assertEqual(preapp(0x25FFC, 8), -1)
        app.put_word(0xE004, 0xCAFEBABE)
        for address in (0xE000, 0x25FFC):
            self.assertEqual(preapp(address), 4)
            self.assertEqual(app.word(address), app.word(ram))
        self.assertEqual(app.word(0xE004), 0xCAFEBABE)
        # S140 arrives in 1 KiB blocks. Avoid four erases of a fresh page,
        # but preserve the other three blocks when replacing one of them.
        cpu.mem_write(0xF000, b"\xff" * 4096)
        erases.clear()
        for i in range(4):
            cpu.mem_write(ram, bytes([i]) * 1024)
            self.assertEqual(preapp(0xF000 + i * 1024, 1024), 1024)
        self.assertEqual(erases, [])
        cpu.mem_write(ram, b"\xaa" * 1024)
        for _ in range(2):
            self.assertEqual(preapp(0xF400, 1024), 1024)
        self.assertEqual(erases, [0xF000])
        self.assertEqual(cpu.mem_read(0xF000, 4096),
                         b"\x00" * 1024 + b"\xaa" * 1024 + b"\x02" * 1024 + b"\x03" * 1024)
        for address in (0, 0x1000, 0xD000, *range(0xE000, 0x26000, 4096), 0xF4000, 0xFF000):
            self.assertNotEqual(app.call("erase", address // 4096), 0)
            self.assertNotEqual(app.call("program", address, ram, 1), 0)
        self.assertNotEqual(app.call("program", 0xEDFFC, ram, 2), 0)
        for prior_mask in (0, 1):
            cpu.reg_write(UC_ARM_REG_PRIMASK, prior_mask)
            self.assertEqual(app.call("program", 0xED000, ram, 1), 0)
            self.assertEqual(app.word(0xED000), app.word(ram))
            self.assertEqual(app.call("erase", 0xED), 0)
            self.assertEqual(app.word(0xED000), 0xFFFFFFFF)
            self.assertEqual(cpu.reg_read(UC_ARM_REG_PRIMASK), prior_mask)
        self.assertEqual(app.word(0x4001E504), 0)  # returned to read mode
        cpu.reg_write(UC_ARM_REG_PRIMASK, 0)
        for magic, size in ((0x51B1E5DB, 0), (0, 0x26000), (0, 0x27000)):
            cpu.mem_write(0x3004, struct.pack("<II", magic, size))
            self.assertNotEqual(app.call("erase", 0xED), 0)
            self.assertEqual(preapp(0xE000), -1)
        self.assertEqual(svcs, [])

        cpu.mem_write(0x3004, struct.pack("<IIIII", 0x51B1E5DB, 0x26000, 0xFFFF00B6, 140, 6001001))
        self.assertEqual(preapp(0xE000), -1)
        self.assertEqual(app.call("enabled", ram), 0x123)
        self.assertEqual(app.call("program", 0xED000, ram, 1), 0x123)
        self.assertEqual(app.call("probe", 1, 2, 3, 4), 0x123)
        self.assertEqual([number for number, _ in svcs], [0x12, 0x29, 0x80])
        self.assertEqual(svcs[1][1][:3], [0xED000, ram, 1])
        self.assertEqual(svcs[2][1], [1, 2, 3, 4])

    def check_gp37(self, app, preapp, marker, ram, svcs, erases, board):
        try:
            from intelhex import IntelHex
        except ImportError as exc:
            self.skipTest(str(exc))
        boot = PACKAGES / "framework-arduinoadafruitnrf52/bootloader"
        images = sorted(boot.glob("*/*_s140_6.1.1.hex"))
        if not images:
            self.skipTest("requires the SDK's bundled S140 v6.1.1 image")
        # Copy only the dormant SoftDevice, excluding the MBR and bootloader.
        s140 = IntelHex(str(images[0])).tobinstr(start=0x1000, end=0x25FFF)
        self.assertEqual(sha256(s140).hexdigest(),
                         "2e31ca4bcb7d24368e9ccc1c26b6d0f40b7aea268961fe8836f93a70be576695")
        cpu = app.cpu
        cpu.mem_write(0x1000, s140)
        if board == "HELTEC_TOWER_V2":
            marker = marker[:16] + b"MOTASTOR" + struct.pack("<HHI", 1, 16, 2) + marker[16:]
        valid = marker + (b"MOTAGP37MOTASD03" + bytes(range(128)) if board else b"MOTAGP37MOTASD02")
        if board == "HELTEC_T096":
            valid += struct.pack("<III", 0x5A009610, 696 * 1024, 0)
        cpu.mem_write(0xF4000, valid)
        mbr = cpu.mem_read(0, 4096)
        code = cpu.mem_read(0x26000, 4096)

        def direct_mbr():
            app.put_word(ram, 0x12345678)
            self.assertEqual(app.call("enabled", ram), 0)
            self.assertEqual(app.word(ram), 0x12345600)
            self.assertNotEqual(app.call("wait_event"), 0)
            self.assertNotEqual(app.call("probe", 1, 2, 3, 4), 0)
            self.assertEqual(app.call("erase", 0xED), 0)
            self.assertEqual(app.word(0xED000), 0xFFFFFFFF)
            self.assertEqual(app.call("program", 0xED000, ram, 1), 0)
            self.assertEqual(app.word(0xED000), app.word(ram))
            self.assertEqual(svcs, [])

        # A loan uses direct MBR dispatch even with an exact S140 stored.
        direct_mbr()
        for address in (0x1000, 0x3004, 0xE000, 0x25FFC):
            self.assertEqual(app.call("allowed", address), 0)
            self.assertEqual(preapp(address), -1)
        self.assertEqual(cpu.mem_read(0x1000, len(s140)), s140)
        self.assertEqual(app.call("permit", 0x1000), 0x1000)
        if board:
            cpu.mem_write(0xF4000, marker + b"MOTAGP37MOTASD02")
            self.assertEqual(preapp(0x1000), -1)
        if board == "HELTEC_T096":
            for extension in (bytes(12), struct.pack("<III", 0x5A340110, 696 * 1024, 0)):
                cpu.mem_write(0xF4000, valid[:-12] + extension)
                self.assertEqual(preapp(0x1000), -1)
        if board == "HELTEC_TOWER_V2":
            cpu.mem_write(0xF4000, valid[:16] + valid[32:])
            self.assertEqual(preapp(0x1000), -1)
            cpu.mem_write(0xF4000, valid[:28] + b"\x14" + valid[29:])
            self.assertEqual(preapp(0x1000), -1)
        for invalid in (b"MOTAGP24MOTASD01", b"MOTAGP24MOTASD02", b"MOTAGP37MOTASD01",
                        b"MOTAGP37MOTASD0\xff"):
            cpu.mem_write(0xF4000, marker + invalid)
            self.assertEqual(preapp(0x1000), -1)
        cpu.mem_write(0xF4000, valid)
        app.put_word(0xE000ED08, 0x1000)  # VTOR no longer points to the app
        self.assertEqual(preapp(0x1000), -1)
        self.assertNotEqual(app.call("erase", 0xED), 0)
        self.assertNotEqual(app.call("program", 0xED000, ram, 1), 0)
        app.put_word(0xE000ED08, 0x26000)
        for address in (0, 0xFFC, 0x26000, 0xF4000):
            self.assertEqual(preapp(address), -1)
        self.assertEqual(preapp(0x1FFC, 8), -1)
        self.assertEqual(preapp(0x25FFC, 8), -1)
        # The ordinary SDK API must still refuse every low page during a loan.
        for address in (*range(0, 0x26000, 4096), 0xF4000):
            self.assertNotEqual(app.call("erase", address // 4096), 0)
            self.assertNotEqual(app.call("program", address, ram, 1), 0)
        self.assertEqual(cpu.mem_read(0x1000, len(s140)), s140)
        self.assertEqual(erases, [0xED000])

        # Replacing just the first page leaves a convincing S140 header.
        # Then test torn header fields and an entire 37-page transfer.
        cpu.mem_write(ram, b"\xA5" * 1024)
        self.assertEqual(preapp(0x1000, 1024), 1024)
        self.assertEqual(cpu.mem_read(0x1000, len(s140)), b"\xA5" * 1024 + s140[1024:])
        direct_mbr()
        for magic, size in ((0x51B1E5DB, 0), (0, 0x26000), (0, 0x27000)):
            cpu.mem_write(0x3004, struct.pack("<II", magic, size))
            direct_mbr()
            self.assertEqual(preapp(0x3004), 4)
        erases.clear()
        expected = bytearray()
        for index in range(37 * 4):
            address = 0x1000 + index * 1024
            block = bytes([index + 1]) * 1024
            expected.extend(block)
            cpu.mem_write(ram, block)
            self.assertEqual(preapp(address, 1024), 1024)
            before = len(erases)
            self.assertEqual(preapp(address, 1024), 1024)
            self.assertEqual(len(erases), before)  # duplicate radio block
        self.assertEqual(cpu.mem_read(0x1000, len(s140)), expected)
        self.assertEqual(app.call("permit", 0x26000), 0x26000)
        self.assertEqual(preapp(0x1000), -1)
        direct_mbr()
        self.assertEqual(app.word(0x4001E504), 0)
        self.assertEqual(cpu.mem_read(0, 4096), mbr)
        self.assertEqual(cpu.mem_read(0x26000, 4096), code)
        self.assertEqual(cpu.mem_read(0xF4000, len(valid)), valid)
        # Only the pinned three-tier loader may use the Zephyr tail.
        sd03 = marker + b"MOTAGP37MOTASD03"
        cpu.mem_write(0xF4000, sd03 + bytes(128))
        self.assertEqual(app.call("permit", 0xE000), 0xE000)
        self.assertEqual(preapp(0xE000), -1)
        cpu.mem_write(0xF4000, sd03 + bytes(range(128)))
        self.assertEqual(app.call("allowed", 0xDFFF), 0)
        self.assertEqual(preapp(0xDFFC), -1)
        self.assertEqual(preapp(0xE000), 4)
        self.assertEqual(preapp(0x25FFC), 4)
        self.assertEqual(cpu.mem_read(0x1000, 13 * 4096), expected[:13 * 4096])


if __name__ == "__main__":
    unittest.main()
