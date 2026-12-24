"""Run the optional ARM SVC path with and without the S140 v6.1.1 header."""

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
ENTRY allowed(uint32_t address) { return mesh_nvmc_address_allowed(address); }
"""


class OptionalS140Test(unittest.TestCase):
    def test_optional_supervisor_calls(self):
        try:
            from unicorn import UC_HOOK_INTR, UC_HOOK_MEM_WRITE
            from unicorn.arm_const import UC_ARM_REG_PC, UC_ARM_REG_PRIMASK, UC_ARM_REG_R0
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
                "-DMESH_NRF52_OPTIONAL_S140=1", "-DMOTA_PREAPP_PAGES=16",
                "-I", HELPERS, "-I", nordic / "nrfx/mdk", "-I", sdk, "-I", cmsis,
                "-include", HELPERS / "SoftDeviceSvcCompat.h",
                "-Wl,-Ttext=0x26000", "-Wl,-e,enabled", source, "-o", elf,
            ], check=True, timeout=30)
            app = images.ArmImage(elf)

        cpu = app.cpu
        cpu.mem_map(0x4001E000, 4096)
        cpu.mem_map(0xE000E000, 4096)
        app.put_word(0x4001E400, 1)  # NVMC READY
        app.put_word(0xE000ED08, 0x26000)  # SCB VTOR
        svcs = []

        def svc(cpu, exception, context):
            pc = cpu.reg_read(UC_ARM_REG_PC)
            svcs.append((cpu.mem_read(pc - 2, 1)[0], [app.arg(i) for i in range(4)]))
            cpu.reg_write(UC_ARM_REG_R0, 0x123)

        def erase_page(cpu, access, address, size, value, context):
            cpu.mem_write(value, b"\xff" * 4096)

        cpu.hook_add(UC_HOOK_INTR, svc)
        cpu.hook_add(UC_HOOK_MEM_WRITE, erase_page, begin=0x4001E508, end=0x4001E508)
        ram = 0x20010000
        app.put_word(ram, 0x12345678)
        self.assertEqual(app.call("enabled", ram), 0)
        self.assertEqual(app.word(ram), 0x12345600)
        self.assertNotEqual(app.call("wait_event"), 0)
        self.assertEqual(app.call("allowed", 0x15FFF), 0)
        self.assertEqual(app.call("allowed", 0x16000), 1)
        # Even in the 16-page profile the normal flash driver cannot touch
        # reserved staging, the resident, the MBR or the loader.
        for address in (0, 0x1000, 0x16000, 0x25000, 0xF4000, 0xFF000):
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
        self.assertEqual(svcs, [])

        cpu.mem_write(0x3004, struct.pack("<IIIII", 0x51B1E5DB, 0x26000, 0xFFFF00B6, 140, 6001001))
        self.assertEqual(app.call("enabled", ram), 0x123)
        self.assertEqual(app.call("program", 0xED000, ram, 1), 0x123)
        self.assertEqual(app.call("probe", 1, 2, 3, 4), 0x123)
        self.assertEqual([number for number, _ in svcs], [0x12, 0x29, 0x80])
        self.assertEqual(svcs[1][1][:3], [0xED000, ram, 1])
        self.assertEqual(svcs[2][1], [1, 2, 3, 4])


if __name__ == "__main__":
    unittest.main()
