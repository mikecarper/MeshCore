"""Exercise the linked Cortex-M verifier without a Zephyr runtime or peripherals."""
from hashlib import sha256
import struct
import sys
from pathlib import Path
import zipfile

import unicorn as uc
from unicorn import arm_const as arm

import signed_set


def verify(root, board, kind, current="05"):
    loader = kind.isdecimal()
    image = (root / f"{kind}.bin").read_bytes()
    with zipfile.ZipFile(root / "kit" / f"{board}-{kind}.zip") as z:
        command = z.read("bootloader.dat" if loader else "application.dat")
    receiver = (root / "receiver.bin").read_bytes()
    entry = signed_set.verifier_address(root)
    u = uc.Uc(uc.UC_ARCH_ARM, uc.UC_MODE_THUMB | uc.UC_MODE_MCLASS)
    u.mem_map(0x1000, 0x25000, uc.UC_PROT_READ | uc.UC_PROT_EXEC)
    u.mem_write(0x1000, receiver)
    u.mem_map(0x26000, 0xac000, uc.UC_PROT_READ)
    u.mem_map(0xf4000, 0xa000, uc.UC_PROT_READ)
    u.mem_write(0xf4000, (root / f"{current}.bin").read_bytes())
    base, record = (0xc8000, 0xc7000) if loader else (0x26000, 0xc6000)
    u.mem_write(base, image)
    # Only the top 4 KiB of OTAFIX's 8 KiB stack is mapped. A dependency on
    # initialized RAM, interrupt handlers or hardware must fault in this test.
    ram = 0x2002f000
    u.mem_map(ram, 4096, uc.UC_PROT_READ | uc.UC_PROT_WRITE)
    stop = 0x1000

    def run(dat, expected, target=loader):
        u.mem_write(record, struct.pack("<I", len(dat)) + dat)
        u.mem_write(ram, b"\xa5" * 4096)
        u.reg_write(arm.UC_ARM_REG_SP, ram + 4096)
        u.reg_write(arm.UC_ARM_REG_LR, stop | 1)
        u.reg_write(arm.UC_ARM_REG_R0, int(target))
        u.reg_write(arm.UC_ARM_REG_R1, ram)
        u.emu_start(entry, stop, timeout=5000000, count=25000000)
        assert u.reg_read(arm.UC_ARM_REG_PC) == stop
        assert u.reg_read(arm.UC_ARM_REG_R0) == (len(image) if expected else 0)
        if expected:
            assert u.mem_read(ram, 32) == sha256(image).digest()
        assert u.mem_read(ram + 32, 256) == b"\xa5" * 256

    run(command, True)
    run(command[:-1] + bytes([command[-1] ^ 1]), False)
    run(command[:-1], False)
    run(bytes(257), False)
    u.mem_write(0xc6000 if loader else 0xc7000, struct.pack("<I", len(command)) + command)
    run(command, False, not loader)
    if loader:
        u.mem_write(0xf4000, image)
        run(command, False)
        u.mem_write(0xf4000, (root / f"{current}.bin").read_bytes())
        u.mem_write(base + 64, bytes([image[64] ^ 1]))
        run(command, False)
    print(f"PASS {board} {current} -> {kind} pre-boot check, isolated stack and invalid records")


if __name__ == "__main__":
    if not __debug__:
        raise SystemExit("Run without -O to enable checks")
    board, root, *kinds = sys.argv[1:]
    for target in kinds or ["app", "restore", "06"]:
        verify(Path(root), board, target, "06" if target == "07" else "05")
