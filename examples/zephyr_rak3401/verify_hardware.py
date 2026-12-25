"""Check the short-lived Zephyr bench image twice over BLE (Bleak 3.0.2)."""

import argparse
import asyncio
import json
import re

from bleak import BleakClient, BleakScanner
from bleak.backends import BleakBackend


BOARDS = {
    "rak3401": ("MC-Z-Rak", "RAK3401"),
    "t096": ("MC-Z-T096", "T096"),
    "gat562_30s": ("MC-Z-GAT", "GAT562"),
    "tower_v2": ("MC-Z-TWR", "Tower"),
}
LEGACY = "0000153{}-1212-efde-1523-785feabcd123"
SECURE = "8ec9000{}-f315-4f60-9fb8-838830daea50"
NUS = "6e40000{}-b5a3-f393-e0a9-e50e24dcca9e"


def report(event, **details):
    print(json.dumps({"event": event, **details}, separators=(",", ":")), flush=True)


def check_handles(client):
    # BlueZ exposes characteristic declaration handles. ATT values immediately
    # follow them. Service and CCCD handles need no adjustment.
    offset = int(client.backend_id == BleakBackend.BLUEZ_DBUS)
    services = (
        (0x0e, LEGACY.format(0), [(0x10, LEGACY.format(2)), (0x12, LEGACY.format(1)),
                                  (0x15, LEGACY.format(4))]),
        (0x16, "180a", [(0x18, "2a29"), (0x1a, "2a24"), (0x1c, "2a26")]),
        (0x1d, "fe59", [(0x1f, SECURE.format(1)), (0x22, SECURE.format(2))]),
    )
    for start, uuid, values in services:
        service = client.services.get_service(uuid)
        if service is None or service.handle != start:
            raise ValueError(f"expected service {uuid} at {start:#x}")
        for handle, char_uuid in values:
            char = service.get_characteristic(char_uuid)
            if char is None or char.handle + offset != handle:
                raise ValueError(f"expected value {char_uuid} at {handle:#x}")
            if handle in (0x12, 0x1f):
                cccd = char.get_descriptor("2902")
                if cccd is None or cccd.handle != handle + 1:
                    raise ValueError(f"expected CCCD at {handle + 1:#x}")


async def verify_identity(client, board, layout, uid):
    # Subscribing writes the CCCD. Complete all checks before starting notifications.
    check_handles(client)
    for uuid, expected in (
        ("2a24", BOARDS[board][1].encode("ascii")),
        ("2a26", f"ZEPHYR {layout} {uid}".encode("ascii")),
        ("2a29", b"MeshCore"),
        (LEGACY.format(4), b"\x08\x00"),
    ):
        if await client.read_gatt_char(uuid, use_cached=False) != expected:
            raise ValueError(f"unexpected {uuid}, refusing writes")


async def exchange(client, write_uuid, notify_uuid, frames):
    received = asyncio.Queue()
    await client.start_notify(notify_uuid, lambda _, data: received.put_nowait(bytes(data)))
    for i, (payload, expected) in enumerate(frames, start=1):
        await client.write_gatt_char(write_uuid, payload, response=True)
        try:
            reply = await asyncio.wait_for(received.get(), timeout=3)
        except asyncio.TimeoutError:
            raise TimeoutError(f"missing {notify_uuid} frame {i}") from None
        if reply != expected:
            raise ValueError(f"wrong {notify_uuid} frame {i} ({len(reply)} bytes)")
    await client.stop_notify(notify_uuid)
    if not received.empty():
        raise ValueError(f"extra {notify_uuid} notification")


async def verify(board, layout, uid):
    name, model = BOARDS[board]
    for cycle in (1, 2):
        report("scan", name=name, cycle=cycle)
        device = await BleakScanner.find_device_by_name(name, timeout=15)
        if device is None:
            raise TimeoutError(f"no advertisement for {name}")
        async with BleakClient(device, timeout=12) as client:
            await verify_identity(client, board, layout, uid)
            report("verified", model=model, layout=layout, uid=uid, revision=8)
            for control, unsupported in ((LEGACY.format(1), b"\x10\x01\x03"),
                                         (SECURE.format(1), b"\x60\x01\x02")):
                await exchange(client, control, control, [(b"\x01", unsupported)])
            report("dfu", legacy="unsupported", secure="unsupported")

            # Different ascending patterns make stale echoes across reconnects visible.
            data = bytes((i + cycle - 1) % 256 for i in range(4096))
            chunks = [data[:n] for n in (1, 20, 244)]
            chunks.extend(data[i:i + 244] for i in range(0, len(data), 244))
            await exchange(client, NUS.format(2), NUS.format(3), [(c, c) for c in chunks])
            report("echo", cycle=cycle, frames=len(chunks), bytes=sum(map(len, chunks)))
        report("disconnected", cycle=cycle)
    report("pass", board=board, layout=layout)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("board", choices=BOARDS)
    parser.add_argument("layout", choices=("app", "mbr", "gap", "run", "ram"))
    parser.add_argument("uid", help="16 hex digits from the USB serial number")
    args = parser.parse_args()
    if not re.fullmatch("[0-9A-Fa-f]{16}", args.uid):
        parser.error("expected exactly 16 hexadecimal digits for the USB serial number")
    try:
        test = verify(args.board, args.layout, args.uid.upper())
        asyncio.run(asyncio.wait_for(test, timeout=70))
    except Exception as exc:
        report("fail", error=type(exc).__name__, detail=str(exc) or "70s timeout")
        raise SystemExit(1) from None


if __name__ == "__main__":
    main()
