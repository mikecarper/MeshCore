"""Exercise compiled OTAFIX discovery against a matching stock DFU ZIP offline."""
import argparse
import struct
import sys
import zlib
from pathlib import Path
from zipfile import ZipFile

from elftools.elf.elffile import ELFFile
from unicorn import UC_HOOK_MEM_WRITE
from unicorn.arm_const import UC_ARM_REG_LR, UC_ARM_REG_PC, UC_ARM_REG_SP

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "rak_location/tests"))
from arm_image import ArmImage, REGS


def verify_prefs(elf, loader, app):
    # Check the target actually compiled, independently of the host fixtures.
    # GAT562 Full is built on the RAK4631 profile. Both it and RAK3401
    # store an 8-byte peripheral mode footer in addition to the TXR footer.
    model = loader[-52:-36].split(b"\0", 1)[0]
    expected = {b"3401_DFU": 252, b"GAT562_DFU": 252,
                b"T096_DFU": 244, b"TOWER_V2_OTA": 244}[model]
    with elf.open("rb") as stream:
        image = ELFFile(stream)
        table, = (s for s in image.get_section_by_name(".symtab").iter_symbols()
                  if "loadPrefsInt" in s.name and "KNOWN_PREFS_SIZES" in s.name)
        section = image.get_section(table["st_shndx"])
        off = table["st_value"] - section["sh_addr"]
        sizes = section.data()[off:off + table["st_size"]]
    assert expected in sizes, f"{model!r} must read the stock {expected}-byte preferences"
    assert sizes in app, "packaged Companion preferences differ from the tested build"
    print(f"PASS {model.decode()} stock {expected}-byte preferences in ELF and packaged app")


def exercise(elf, package, field, older, zdfu=None, s113=False, alternate=None):
    image = ArmImage(elf)
    cpu = image.cpu
    with ZipFile(package) as z:
        combined = z.read("sd_bl.bin")
    base = 0x1c000 if s113 else 0x26000
    stack = combined[:-40960].ljust(base - 0x1000, b"\xff")
    assert len(stack) == base - 0x1000
    loader = combined[-40960:]
    profile = (113, 0x0102, base) if s113 else (140, 0x00b6, base)
    assert struct.unpack_from("<HHI", loader, -16) == profile
    version = struct.unpack_from("<I", loader, -20)[0]
    if s113:
        assert version >= 0x02041501
    else:
        assert version == 0x020416ff
    assert image.word(base) in range(0x20008000, 0x20040001)
    cpu.mem_write(0x1000, stack)
    cpu.mem_write(0xf4000, loader)
    result = 0x20001000

    def run(name, *args):
        # Full flash CRC and SHA checks take longer than the short callback tests.
        cpu.reg_write(UC_ARM_REG_SP, 0x2003ff00)
        cpu.reg_write(UC_ARM_REG_LR, image.stop | 1)
        for reg, value in zip(REGS, args):
            cpu.reg_write(reg, value)
        for i, value in enumerate(args[4:]):
            image.put_word(0x2003ff00 + 4 * i, value)
        cpu.emu_start(image.symbols[name] | 1, image.stop, count=50_000_000)
        assert cpu.reg_read(UC_ARM_REG_PC) == image.stop
        return image.arg(0)

    def inspect(version, legacy, secure, usb=True):
        # AAPCS aggregate return pointer precedes the four parameters.
        run("mc_recovery_inspect", result, 0xf4000, 40960, 0x1000, len(stack))
        v, *caps = struct.unpack("<I???", bytes(cpu.mem_read(result, 7)))
        assert (v, caps) == (version, [usb, legacy, secure]), (hex(v), caps)
        for i, magic in enumerate([0x72 * legacy, 0xa8 * secure, 0x57 * usb, 0]):
            assert image.call("mc_recovery_magic", result, i) == magic

    inspect(version, True, not s113)
    if alternate:
        with ZipFile(alternate) as z:
            other = z.read("sd_bl.bin")
        other_profile = struct.unpack_from("<HHI", other, -16)
        assert other_profile[0] == (140 if s113 else 113)
        # Change each manifest field independently with a valid CRC. The
        # app must reject the mismatch even if the installed stack is intact.
        for offset, fmt, value in zip((-16, -14, -12), ("<H", "<H", "<I"), other_profile):
            wrong = bytearray(loader)
            struct.pack_into(fmt, wrong, len(wrong) + offset, value)
            wrong[-36:-32] = bytes(4)
            struct.pack_into("<I", wrong, len(wrong) - 36, zlib.crc32(wrong))
            cpu.mem_write(0xf4000, bytes(wrong))
            inspect(0, False, False)
        cpu.mem_write(0xf4000, other[-40960:])
        inspect(0, False, False)
        cpu.mem_write(0xf4000, loader)
        cpu.mem_write(0x1000, other[:-40960][:len(stack)].ljust(len(stack), b"\xff"))
        inspect(version, False, False)
        cpu.mem_write(0x1000, stack)
        print("PASS other stack, loader and CRC-valid family, FWID and base mismatches rejected")
    cpu.mem_map(0x10000000, 0x2000)
    cpu.mem_map(0x40000000, 0x1000)
    cpu.mem_map(0xe000e000, 0x1000)
    image.put_word(0x10000010, 4096)
    image.put_word(0x10000014, 256)
    image.put_word(0x10001014, 0xf4000)
    registered = []
    power = []
    work = []
    enable_error = 0

    def record(log, value, ret=0):
        log.append(value)
        image.ret(ret)

    image.hook("usbd_msg_register_cb", lambda: record(registered, image.arg(0)))
    image.hook("usbd_enable", lambda: record(power, "on", enable_error))
    image.hook("usbd_disable", lambda: record(power, "off"))
    for scheduler in ("k_work_schedule", "k_work_reschedule"):
        image.hook(scheduler, lambda: record(work, image.arg(0), 1))

    def event(kind, dev=0):
        cpu.mem_write(result, struct.pack("<II", kind, dev))
        image.call("usb_event", registered[-1], result)

    def service_power(*expected):
        assert work and work[-1] == image.symbols["usb_power_work"]
        work.clear()
        assert not power  # the USB callback never toggles the driver inline
        image.call("update_usb_power", 0)
        assert power == list(expected), power
        power.clear()

    def initialize():
        # The complete app snapshots the lock once before recovery. A minimal
        # test harness may implement meshNrfUsbPowerLocked by reading it live.
        for symbol in image.symbols:
            if symbol.endswith("applyUsbDataLockAtBootEv"):
                image.call(symbol)
        return run("mesh_recovery_init")

    # Either lock marker keeps USB detached. BLE remains available.
    supply = 0x40000438  # NRF_POWER->USBREGSTATUS, VBUSDETECT is bit 0
    image.put_word(supply, 1)
    for copy in (0, 1):
        offset = 0xed000 + copy * 128 + 52
        cpu.mem_write(offset, b"MCULOCK1")
        assert initialize() == 0 and not registered and not work
        assert image.call("mesh_recovery_request", 2) != 0
        for mode in (0, 1):
            if s113 and mode == 1:
                assert image.call("mesh_recovery_request", mode) != 0
                continue
            assert image.call("mesh_recovery_request", mode) == 0
            image.put_word(image.symbols["pending"], 0)
            work.clear()
        cpu.mem_write(offset, b"\xff" * 8)
    # Wired start may have missed the initial VBUS event before registration.
    assert initialize() == 0
    assert len(registered) == 1
    service_power("on")
    event(0)  # USBD_MSG_VBUS_READY
    service_power()
    image.put_word(supply, 0)
    event(1)  # USBD_MSG_VBUS_REMOVED
    service_power("off")
    assert initialize() == 0  # boot on battery
    service_power()
    image.put_word(supply, 1)
    event(0)
    enable_error = -5
    service_power("on")
    enable_error = 0
    service_power("on")
    # Even a quick replug before work runs must end the previous USB session.
    event(1)
    event(0)
    service_power("off", "on")
    flush_error = True
    image.hook("native_storage_sync", lambda: image.ret(-1 if flush_error else 0))
    # A failed flush cancels recovery. A second request cannot change the
    # already pending route, and no register is touched until work runs.
    assert image.call("mesh_recovery_request", 0) == 0
    assert image.call("mesh_recovery_request", 1) != 0
    image.call("enter_loader", 0)
    assert image.word(0x4000051c) == 0
    flush_error = False
    resets = []

    def reset(uc, _access, _addr, _size, value, _data):
        resets.append((image.word(0x4000051c), value))
        uc.emu_stop()

    cpu.hook_add(UC_HOOK_MEM_WRITE, reset, begin=0xe000ed0c, end=0xe000ed0c)
    for mode, route in enumerate((0x72, 0xa8, 0x57)):
        if s113 and mode == 1:
            assert image.call("mesh_recovery_request", mode) != 0
            assert not image.word(image.symbols["pending"])
            continue
        assert image.call("mesh_recovery_request", mode) == 0
        assert image.word(0x4000051c) == 0
        cpu.emu_start(image.symbols["enter_loader"] | 1, image.stop, count=1000)
        assert resets == [(route, 0x05fa0004)]
        resets.clear()
        image.put_word(0x4000051c, 0)
        image.put_word(image.symbols["pending"], 0)

    # Exercise the actual USB event callback, mocking only the UART hardware.
    uart, = [a for s, a in image.symbols.items() if s.startswith("__device_dts_ord_")
             and cpu.mem_read(image.word(a), 13) == b"cdc_acm_uart\0"]

    def line_ctrl_get():
        assert image.arg(0) == uart
        image.put_word(image.arg(2), {1: rate, 4: dtr}[image.arg(1)])
        image.ret(0)

    image.hook("cdc_acm_line_ctrl_get", line_ctrl_get)
    images = [loader]
    if older:
        with ZipFile(older) as z:
            images.append(z.read("sd_bl.bin")[-40960:])
    for test in images:
        cpu.mem_write(0xf4000, test)
        assert initialize() == 0
        service_power()
        # Zephyr 4.3 usbd_msg_type: 4 reset, 8 line coding, 9 line state.
        for kind, rate, dtr in [(8, 115200, 1), (9, 115200, 0), (8, 1200, 1),
                                (4, 1200, 0), (9, 1200, 0), (9, 1200, 1),
                                (1, 1200, 0), (0, 1200, 0), (9, 1200, 0),
                                (9, 1200, 1), (9, 1200, 0)]:
            assert not image.word(image.symbols["pending"])
            event(kind, uart)
            if kind == 0:
                service_power("off", "on")
        assert image.word(image.symbols["pending"]) == 0x57
        image.put_word(image.symbols["pending"], 0)
    cpu.mem_write(0xf4000, loader)
    cpu.mem_write(base - 1, bytes([stack[-1] ^ 1]))
    inspect(version, False, False)
    cpu.mem_write(0x1000, stack)
    cpu.mem_write(0xf4100, bytes([loader[256] ^ 1]))
    inspect(0, False, False)
    cpu.mem_write(0xf4000, b"\0" * 8)
    inspect(0, False, False, False)
    if field:
        preview = field.read_bytes()
        assert len(preview) == 40960 and b"MOTAGP37" in preview
        cpu.mem_write(0xf4000, preview)
        inspect(struct.unpack_from("<I", preview, -20)[0], True, False)

    if zdfu:
        verify_prefs(elf, loader, (zdfu / "app.bin").read_bytes())
        receiver = (zdfu / "install.bin").read_bytes()[4096:]
        assert len(receiver) % 4096 == 0 and 0 < len(receiver) <= len(stack)
        signed = (zdfu / "verify.pem").is_file()
        marker = b"MCZBL001MCZDFU02" if signed else b"MCZBL001MCZDFU01"
        for revision in ((5, 6) if signed else (3, 4)):
            preview = (zdfu / f"{revision:02}.bin").read_bytes()
            assert len(preview) == 40960 and preview.count(marker) == 1
            version = 0x02041700 + revision
            cpu.mem_write(0xf4000, preview)
            cpu.mem_write(0x1000, stack)
            inspect(version, True, False)
            cpu.mem_write(0x1000, receiver.ljust(len(stack), b"\xff"))
            inspect(version, False, True)
            cpu.mem_write(0x1000 + len(receiver) - 1, bytes([receiver[-1] ^ 1]))
            inspect(version, False, False)
        cpu.mem_write(0x1000, receiver)
        cpu.mem_write(0xf4000, loader)
        inspect(0x020416ff, False, False)
        print("PASS matched Zephyr receiver, corrupt receiver, S140 and stock loader")

    image.put_word(result, 0)
    for rate, dtr, expect in [(1200, 0, 0), (115200, 1, 0), (115200, 0, 0),
                             (1200, 1, 0), (115200, 0, 0), (1200, 1, 0),
                             (1200, 0, 1), (1200, 0, 0)]:
        assert image.call("mc_recovery_touch", result, rate, dtr) == expect
    print(f"PASS {package.name} recovery, USB lock, VBUS and {len(images)} loader 1200 baud checks")


if __name__ == "__main__":
    if not __debug__:
        raise SystemExit("Run without -O to enable checks")
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("elf", type=Path, help="Native non-LTO zephyr.elf")
    parser.add_argument("package", type=Path, help="Matching combined 2.4.22 or S113 test ZIP")
    parser.add_argument("--s113", action="store_true", help="check the S113 7.2.0 bench profile")
    parser.add_argument("--alternate", type=Path, help="other family's combined ZIP for mismatch checks")
    parser.add_argument("--field", type=Path, help="Optional GP37 40 KiB loader.bin")
    parser.add_argument("--older", type=Path, help="Optional stock 2.4.19 ZIP for USB recovery")
    parser.add_argument("--zdfu", type=Path, help="Matched build_set.py output directory")
    args = parser.parse_args()
    if args.s113 and (args.field or args.older or args.zdfu):
        parser.error("S113 uses a separate application layout")
    exercise(args.elf, args.package, args.field, args.older, args.zdfu, args.s113, args.alternate)
