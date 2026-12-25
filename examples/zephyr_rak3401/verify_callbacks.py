"""Exercise the non-LTO ARM binaries without flashing a device or starting a radio."""

import argparse
from pathlib import Path
import struct
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "rak_location/tests"))
from arm_image import ArmImage

# Zephyr 4.3.0 Arm ABI. Run the actual GATT database registration code.
ATTR_SIZE = 20
BUFFER = 0x20020000
LEGACY = bytes.fromhex("23d1bcea5f782315deef121230150000")
SECURE = bytes.fromhex("50eada308883b89f604f15f30000c98e")


def exercise(path, dual):
    image = ArmImage(path)
    events = []
    subscribed = False
    notify_status = 0

    def read(address, length):
        return bytes(image.cpu.mem_read(address, length))

    def fields(address, count):
        items = []
        for i in range(count):
            kind, size, data = struct.unpack("<BB2xI", read(address + i * 8, 8))
            items.append((kind, read(data, size)))
        assert sum(2 + len(data) for _, data in items) <= 31
        return items

    def advertise():
        events.append((image.word(image.arg(0) + 8), fields(image.arg(1), image.arg(2)),
                       fields(image.arg(3), image.arg(4))))
        image.ret(0)

    def notify():
        attr, data, length = struct.unpack("<IIH", read(image.arg(1) + 4, 10))
        events.append((attr, read(data, length)))
        image.ret(notify_status)

    for name in ("k_sched_lock", "k_sched_unlock", "bt_enable"):
        image.hook(name, lambda: image.ret(0))
    image.hook("bt_le_adv_start", advertise)
    image.hook("bt_gatt_is_subscribed", lambda: image.ret(int(subscribed)))
    if dual:
        image.hook("bt_gatt_notify_cb", notify)
    assert image.call("main") == 0
    flags, name = (1, b"\x06"), (9, b"RAK3401_PROBE")
    if dual:
        assert events == [(40, [flags, (6, LEGACY), (3, b"\x59\xfe")], [name])]
    else:
        assert events == [(32, [flags, (10, b"\x04"), name], [(7, LEGACY)])]
    events.clear()

    def attribute(service, index):
        attr = image.symbols[service] + index * ATTR_SIZE
        start = {"legacy_dfu": 0x0e, "device_info": 0x16, "secure_dfu": 0x1d}[service]
        assert image.word(attr + 16) & 0xffff == start + index
        return attr

    def value(service, index, fn, short_uuid):
        attr = attribute(service, index)
        callback = image.word(attr + (4 if fn == "read_revision" else 8))
        assert callback == image.symbols[fn]
        base = LEGACY if service == "legacy_dfu" else SECURE
        uuid = base[:12] + struct.pack("<H", short_uuid) + base[14:]
        assert read(image.word(attr) + 1, 16) == uuid
        return attr

    def write(attr, data, expected, offset=0, flags=0, fn="control"):
        image.cpu.mem_write(BUFFER, data)
        result = image.call(fn, 1, attr, BUFFER, len(data), offset, flags)
        assert result == (expected & 0xffffffff), (data, result, expected)

    assert read(image.word(attribute("legacy_dfu", 0) + 12) + 1, 16) == LEGACY
    revision = value("legacy_dfu", 7, "read_revision", 0x1534)
    assert image.call("read_revision", 1, revision, BUFFER, 2, 0) == 2
    assert read(BUFFER, 2) == bytes([8 if dual else 1, 0])
    packet = value("legacy_dfu", 2, "packet", 0x1532)
    write(packet, b"data", -3, fn="packet")
    legacy = value("legacy_dfu", 4, "control", 0x1531)
    write(legacy, b"", -13)
    write(legacy, bytes(24), -13)
    write(legacy, b"\x01", -13, offset=1)
    write(legacy, b"\x01", -3, flags=2)
    write(legacy, b"\x01", -253)  # CCCD disabled.
    assert events == []
    subscribed = True
    if dual:
        for index, uuid in ((2, 0x2a29), (4, 0x2a24), (6, 0x2a26)):
            info = attribute("device_info", index)
            assert read(image.word(info) + 2, 2) == struct.pack("<H", uuid)
        assert read(image.word(attribute("secure_dfu", 0) + 12) + 2, 2) == b"\x59\xfe"
        secure = value("secure_dfu", 2, "control", 1)
        write(value("secure_dfu", 5, "packet", 2), bytes(244), -3, fn="packet")
        write(secure, bytes(21), -13)
        write(secure, b"\x06", 1)
        write(legacy, b"\x01", 1)
        assert events == [(secure, b"\x60\x06\x02"), (legacy, b"\x10\x01\x03")]
        notify_status = -1
        write(secure, b"\x01", -14)
    else:
        write(legacy, b"\x02", -6)
        counter = image.symbols["handoff_requests"]
        assert image.word(counter) == 0
        write(legacy, b"\x01\x04", 2)
        assert image.word(counter) == 1
    print(f"PASS {path.parent.parent.name} handles, advertising, revision, writes and control responses")


if __name__ == "__main__":
    if not __debug__:
        raise SystemExit("Run without -O to enable checks")
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path, help="Build directory passed to measure.py")
    args = parser.parse_args()
    for profile in ("buttonless", "recovery"):
        exercise(args.output / profile / "zephyr/zephyr.elf", profile == "recovery")
