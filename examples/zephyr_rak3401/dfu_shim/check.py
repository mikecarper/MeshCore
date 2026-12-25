"""Exercise the SRAM-linked GATT callbacks and real OTAFIX core on Cortex-M."""
import hashlib
from pathlib import Path
import struct
import sys
import zlib

from elftools.elf.elffile import ELFFile

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "rak_location/tests"))
from arm_image import ArmImage


def check(path):
    with open(path, "rb") as stream:
        for seg in ELFFile(stream).iter_segments():
            if seg["p_type"] == "PT_LOAD" and seg["p_memsz"]:
                for address in ("p_paddr", "p_vaddr"):
                    assert 0x20000000 <= seg[address] <= 0x20040000 - seg["p_memsz"]

    image = ArmImage(path)
    read = image.cpu.mem_read
    # Zephyr 4.3 ARM ABI. Verify the linked service and write callback pointers.
    table = image.symbols["attr_shim"]
    control, packet = table + 2 * 20, table + 5 * 20
    assert read(image.word(table + 12) + 2, 2) == b"\x59\xfe"
    for attr, index in ((control, 1), (packet, 2)):
        properties = read(image.word(attr - 20 + 12) + 6, 1)[0]
        assert properties == (0x18 if index == 1 else 0x04)
        assert read(image.word(attr) + 1, 16) == (
            bytes.fromhex("50eada308883b89f604f15f3") + bytes([index]) + b"\0\xc9\x8e")
        assert image.word(attr + 8) == image.symbols["receive"]

    peer, buf = 0x20031000, 0x20032000
    subscribed, result = False, 0
    replies, begins = [], []

    def subscription():
        assert [image.arg(i) for i in range(3)] == [peer, control, 1]
        image.ret(int(subscribed))

    def notify():
        attr, data, length = struct.unpack("<IIH", read(image.arg(1) + 4, 10))
        assert image.arg(0) == peer and attr == control and 3 <= length <= 15
        replies.append(bytes(read(data, length)))
        image.ret(result)

    image.hook("bt_gatt_is_subscribed", subscription)
    image.hook("bt_gatt_notify_cb", notify)
    # Observe entry but run the actual denial hook. No parser logic is mocked.
    image.hook("secure_dfu_begin", lambda: begins.append(image.arg(0)))

    def write(attr, data, expected=None, *, offset=0, flags=None, reject=False):
        replies.clear()
        image.cpu.mem_write(buf, data)
        if flags is None:
            flags = 2 if attr == packet else 0
        rc = image.call("receive", peer, attr, buf, len(data), offset, flags)
        assert (rc > 0xffffff00 if reject else rc == len(data)), hex(rc)
        assert replies == ([] if expected is None else [expected]), replies

    def cmd(data, status=1, extra=b"", **kwargs):
        write(control, data, bytes([0x60, data[0], status]) + extra, **kwargs)

    def crc(data):
        return struct.pack("<II", len(data), zlib.crc32(data))

    write(control, b"\x06\x01", reject=True)
    subscribed = True
    write(control, b"\x06\x01", flags=2, reject=True)
    write(packet, b"x", flags=0, reject=True)
    write(control, b"\x03", offset=1, reject=True)
    write(packet, bytes(245), reject=True)
    cmd(b"\x06\x01", extra=struct.pack("<III", 256, 0, 0))
    cmd(b"\x01\x02\x10\0\0\0", 8)  # no validated command
    cmd(b"\x02\x02\0")  # checksum notification every two packets

    # Synthetic vector table, not a firmware image. HW=0x3401, FWID=0xb6.
    payload = struct.pack("<II", 0x20010000, 0x26009) + bytes(8)
    init = (bytes.fromhex("10816818b60120003810422408031220")
            + hashlib.sha256(payload).digest()[::-1])
    metadata = bytes([10, len(init) + 4, 8, 1, 18, len(init)]) + init
    cmd(b"\x01\x01" + struct.pack("<I", len(metadata)))
    write(packet, metadata[:18])
    cmd(b"\x04", 5)  # incomplete metadata
    write(packet, metadata[18:], b"\x60\x03\x01" + crc(metadata))
    cmd(b"\x03", extra=crc(metadata))
    cmd(b"\x04")
    cmd(b"\x06\x02", extra=struct.pack("<III", 4096, 0, 0))
    cmd(b"\x01\x02\x10\0\0\0")
    write(packet, bytes(16))
    cmd(b"\x04", 5)  # bad vectors must never reach storage
    assert not begins
    cmd(b"\x01\x02\x10\0\0\0")
    write(packet, payload)
    write(packet, b"x", b"\x60\x08\x08")  # no overrun
    cmd(b"\x03", extra=crc(payload))
    cmd(b"\x04", 8)  # full object received, storage denied
    assert len(begins) == 1
    cmd(b"\x04", 8)
    assert len(begins) == 2
    image.call("disconnected", peer, 0)
    cmd(b"\x03", 8)
    result = -12  # submission failed
    cmd(b"\x06\x01", extra=struct.pack("<III", 256, 0, 0), reject=True)
    result = 0
    cmd(b"\x03", 8)
    print("PASS SRAM-only FE59 GATT, OTAFIX object protocol, CRC, storage denial, reset")


if __name__ == "__main__":
    if not __debug__:
        sys.exit("Run without -O to enable checks")
    check(sys.argv[1])
