#!/usr/bin/env python3
"""Build and execute the GP24 lab unpacker, without flashing any board."""

import argparse
from hashlib import sha256
from pathlib import Path
import struct
import subprocess
import sys
from tempfile import TemporaryDirectory

from elftools.elf.elffile import ELFFile
from unicorn import Uc, UC_ARCH_ARM, UC_HOOK_MEM_WRITE, UC_MODE_MCLASS, UC_MODE_THUMB
from unicorn.arm_const import UC_ARM_REG_PC, UC_ARM_REG_PRIMASK, UC_ARM_REG_SP

HERE = Path(__file__).resolve().parent
FLASH = 0x1000
LIMIT = 0xe000
RAM = 0x20020000
RAM_END = 0x20040000


def require(condition, message):
    if not condition:
        raise ValueError(message)


def check_zephyr(directory, recovery=False):
    ram, end = (0x20008000, 0x20030000) if recovery else (RAM, RAM_END)
    config = set((directory / ".config").read_text().splitlines())
    boards = {'CONFIG_BOARD="mesh_rak3401"', 'CONFIG_BOARD="mesh_t096"',
              'CONFIG_BOARD="mesh_gat562_30s"', 'CONFIG_BOARD="mesh_tower_v2"'}
    require(len(boards & config) == 1, "wrong board")
    required = {
        f"CONFIG_SRAM_BASE_ADDRESS={ram:#x}", f"CONFIG_SRAM_SIZE={(end-ram)//1024}",
        "CONFIG_ARM_MPU=y", "CONFIG_MPU_STACK_GUARD=y", "CONFIG_GPIO_HOGS=y",
        "CONFIG_BT_PERIPHERAL=y", "CONFIG_BT_L2CAP_TX_MTU=247",
        "# CONFIG_XIP is not set", "CONFIG_FLASH=y" if recovery else "# CONFIG_FLASH is not set",
    }
    require(required <= config, f"missing configuration {required - config}")
    raw = (directory / "zephyr.bin").read_bytes()
    if recovery:
        require(len(raw) <= end - ram - 4096 and b"MC-R-" in raw and
                b"MOTAFS01MOTAGP37MOTASD03" in raw, "expected a GP37 recovery image")
    with (directory / "zephyr.elf").open("rb") as stream:
        elf = ELFFile(stream)
        for seg in elf.iter_segments():
            if seg["p_type"] == "PT_LOAD":
                require(ram <= seg["p_paddr"] == seg["p_vaddr"] <= end - seg["p_memsz"],
                        "Zephyr load outside reserved RAM")
        for section in elf.iter_sections():
            if section["sh_flags"] & 2 and section["sh_type"] != "SHT_NOBITS" and section["sh_size"]:
                offset = section["sh_addr"] - ram
                require(offset >= 0 and raw[offset:offset + section["sh_size"]] == section.data(),
                        f"ELF and binary differ at {section.name}")
        require(struct.unpack_from("<I", raw, 4)[0] == elf.header["e_entry"],
                "unexpected Zephyr reset vector")
    return raw


def execute(image, raw, expect_reset=False, recovery=False):
    """Emulate from the physical flash entry to the Zephyr reset handler."""
    sp, pc = struct.unpack_from("<II", image)
    ram, end = (0x20008000, 0x20030000) if recovery else (RAM, RAM_END)
    require(sp == (end if recovery else 0x20018000) and FLASH < pc < FLASH + len(image) and pc & 1,
            "invalid unpacker vectors")
    new_sp, new_pc = struct.unpack_from("<II", raw)
    cpu = Uc(UC_ARCH_ARM, UC_MODE_MCLASS | UC_MODE_THUMB)
    cpu.mem_map(FLASH, LIMIT - FLASH)
    cpu.mem_write(FLASH, image)
    if not recovery:
        cpu.mem_map(sp - 4096, 4096)
    cpu.mem_map(ram, end - ram)
    for base in (0xe000e000, 0x40000000, 0x40010000):  # SCB, POWER, WDT
        cpu.mem_map(base, 4096)
    cpu.reg_write(UC_ARM_REG_SP, sp)
    reset = []

    def aircr(uc, access, address, size, value, data):
        if value & 4:
            reset.append(value)
            uc.emu_stop()

    cpu.hook_add(UC_HOOK_MEM_WRITE, aircr, begin=0xe000ed0c, end=0xe000ed0c)
    cpu.emu_start(pc, new_pc & ~1, timeout=20_000_000, count=100_000_000)
    hint = (0x57 if expect_reset else 0) if recovery else 0x6d
    require(cpu.mem_read(0x4000051c, 4) == struct.pack("<I", hint), "wrong return code")
    if expect_reset:
        require(reset, "corrupt image did not reset")
        return
    require(not reset and cpu.reg_read(UC_ARM_REG_PC) == new_pc & ~1 and
            cpu.reg_read(UC_ARM_REG_SP) == new_sp and cpu.reg_read(UC_ARM_REG_PRIMASK) == 0 and
            cpu.mem_read(0xe000ed08, 4) == struct.pack("<I", ram), "incorrect Zephyr handoff")
    require(cpu.mem_read(ram, len(raw)) == raw, "unpacked image mismatch")


def build(directory, otafix, cmsis, recovery=False):
    sys.path.insert(0, str(otafix / "tools"))
    from pack_boot_code import pack

    raw = check_zephyr(directory, recovery)
    payload = pack(raw, thumb_calls=True, level=9)
    with TemporaryDirectory(dir=directory) as tmp:
        work = Path(tmp)
        (work / "zephyr.packed").write_bytes(payload)
        (work / "payload.S").write_text('.section .payload,"a",%progbits\n.incbin "zephyr.packed"\n')
        src = otafix / "src"
        subprocess.run([
            "arm-none-eabi-gcc", "-Os", "-flto", "-fno-builtin", "-mcpu=cortex-m4", "-mthumb",
            "-ffreestanding", "-fno-unwind-tables", "-fdata-sections", "-ffunction-sections",
            "-mno-unaligned-access", "-nostdlib", "-DNRF52840_XXAA", f"-DPROBE_SIZE={len(raw)}",
            *(["-DGP37_RECOVERY"] if recovery else []), f"-I{src}", f"-I{otafix / 'lib/nrfx/mdk'}", f"-I{cmsis}", "-Wl,--gc-sections",
            "-T", HERE / "entry.ld", HERE / "entry.c", src / "packed_upkr.c", src / "watchdog.c",
            "payload.S", "-lc_nano", "-lgcc", "-o", "resident.elf",
        ], cwd=work, check=True)
        subprocess.run(["arm-none-eabi-objcopy", "-O", "binary", "resident.elf", "resident.bin"],
                       cwd=work, check=True)
        image = (work / "resident.bin").read_bytes()
        require(len(image) <= LIMIT - FLASH and image.count(payload) == 1, "wrong packed layout")
        magic, size = struct.unpack_from("<II", image, 0x3004 - FLASH)
        require(magic != 0x51b1e5db and size not in (0x26000, 0x27000), "S140 header collision")
        execute(image, raw, recovery=recovery)
        broken = bytearray(image)
        broken[image.index(payload)] ^= 1  # Corrupt the CRC without changing the stream.
        execute(bytes(broken), raw, expect_reset=True, recovery=recovery)
        (work / "OTAFIX-LICENSE.txt").write_bytes((otafix / "LICENSE").read_bytes())
        for name in ("OTAFIX-LICENSE.txt", "resident.elf", "resident.bin"):
            (work / name).replace(directory / name)
    print(f"{directory} raw={len(raw)} packed={len(payload)} resident={len(image)} "
          f"sha256={sha256(image).hexdigest()}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("directory", type=Path, help="Zephyr build output containing zephyr.bin")
    parser.add_argument("--otafix", type=Path, required=True, help="OTAFIX checkout")
    parser.add_argument("--cmsis", type=Path, required=True, help="CMSIS Core/Include directory")
    parser.add_argument("--repeater", action="store_true", help="Pack the GP37 DFU receiver")
    args = parser.parse_args()
    build(args.directory.resolve(), args.otafix.resolve(), args.cmsis.resolve(), args.repeater)
