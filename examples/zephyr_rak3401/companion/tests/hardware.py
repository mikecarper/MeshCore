"""Check one previously paired Zephyr Companion over Bleak. No firmware is sent."""

import argparse
import asyncio
import re
import sys

BOARDS = ("t096", "rak3401", "gat562_30s", "tower_v2")
UART = "6e40000{}-b5a3-f393-e0a9-e50e24dcca9e"
SERVICE, RX, TX = (UART.format(i) for i in (1, 2, 3))
PROTOCOL = 14
MAX_FRAME = 176
CLI = b"\x42"


class CheckError(Exception):
    """Messages may contain lengths or status labels only. Never include frame bodies."""


def require(condition, message):
    if not condition:
        raise CheckError(message)


def matches(device, advertisement, args):
    return (device.address.upper() == args.address.upper()
            and advertisement.local_name == args.name
            and SERVICE in advertisement.service_uuids)


def check_usb(args, identity):
    """Exercise both CDC modes while BLE is subscribed. Do not log frame contents."""
    import serial
    from serial.tools.list_ports import comports
    import time

    ports = [p for p in comports() if p.serial_number == args.usb_serial
             and p.product == "MeshCore Zephyr" and p.vid == 0x239a and p.pid == 0x8029]
    require(len(ports) == 1, "expected one matching native USB device")

    def open_port():
        return serial.Serial(ports[0].device, 115200, timeout=1, write_timeout=2, exclusive=True)

    def binary(port, payload, opcode):
        port.write(b"<" + len(payload).to_bytes(2, "little") + payload)
        for _ in range(32):
            prefix = port.read(3)
            require(len(prefix) == 3 and prefix[:1] == b">", "USB binary framing")
            size = int.from_bytes(prefix[1:], "little")
            require(0 < size <= MAX_FRAME, "USB frame size")
            frame = port.read(size)
            require(len(frame) == size, "truncated USB frame")
            if frame[0] < 128:
                require(frame[0] == opcode, "wrong USB reply")
                return frame
        raise CheckError("no USB reply")

    def terminal(port, payload):
        port.write(payload + b"\r")
        text = port.read_until(b"> ", 4096)
        # The CLI also uses an arrow before the response.
        if text.endswith(b"-> "):
            text += port.read_until(b"> ", 4096)
        require(text.endswith(b"> "), "missing USB prompt")
        return text

    with open_port() as port:
        response = binary(port, b"\x01" + bytes(7) + b"MeshCore-USB", 5)
        require(response[4:36] == identity, "USB/BLE identity mismatch")
        terminal(port, b"\r+++MESHCORE-TERM-START")
        require(b"zephyr" in terminal(port, b"ver"), "native USB CLI version")
        timing = terminal(port, b"get bluetooth.interval")
        live = re.search(rb"live (\d+\.\d\d) ms", timing)
        require(live, "no live BLE interval over USB")
        print(f"USB CLI live BLE interval {live[1].decode()} ms", flush=True)
        require(b"overlong" in terminal(port, b"X" * 600 + b"ver"), "overlong USB line")
        port.write(b"+++MESHCORE-TERM-STOP\r")
        require(len(binary(port, b"\x05", 9)) == 5, "USB did not return to binary mode")
        terminal(port, b"\r+++MESHCORE-TERM-START")
        port.write(b"get blue")
        port.flush()
    time.sleep(0.2)
    with open_port() as port:
        require(len(binary(port, b"\x05", 9)) == 5, "USB session not cleared on close")
    print("PASS USB binary, terminal, partial command discarded on reconnect", flush=True)


async def exercise(client, args, cycle, previous=None):
    service = client.services.get_service(SERVICE)
    require(service is not None, "Nordic UART missing")
    rx = service.get_characteristic(RX)
    tx = service.get_characteristic(TX)
    require(rx and {"write", "write-without-response"}.issubset(rx.properties),
            "Nordic UART RX properties mismatch")
    require(tx and "notify" in tx.properties, "Nordic UART TX properties mismatch")
    replies = asyncio.Queue()

    def notified(_, data):
        # Unsolicited pushes (including inbox notices) can legitimately
        # interleave. Dropping them here never consumes the device inbox.
        if not data or len(data) > MAX_FRAME or not data[0] & 0x80:
            replies.put_nowait(bytes(data))

    async def exchange(label, request, reply_id, minimum, maximum=None, response=True):
        require(0 < len(request) <= MAX_FRAME, "invalid outgoing frame length")
        require(replies.empty(), "unexpected queued reply")
        await asyncio.wait_for(client.write_gatt_char(rx, request, response=response), 10)
        data = await asyncio.wait_for(replies.get(), 10)
        require(data and data[0] == reply_id, f"{label} wrong reply ID")
        require(minimum <= len(data) <= (maximum or minimum), f"{label} wrong reply size")
        if label not in ("GET_CONTACTS", "GET_CHANNEL"):
            print(f"cycle={cycle} {label} tx={len(request)} rx={len(data)}", flush=True)
        return data

    await asyncio.wait_for(client.start_notify(tx, notified), 25)
    # The device info frame includes the saved PIN. Validate without logging it.
    info = await exchange("DEVICE_QUERY", bytes((22, PROTOCOL)), 13, 82)
    require(info[1] == PROTOCOL, "unexpected Companion protocol")
    board = info[20:60].split(b"\0", 1)[0]
    require(board == f"mesh_{args.board}".encode("ascii"), "unexpected Zephyr board")
    version = info[60:80].split(b"\0", 1)[0]
    require(version in (b"v1.19-zephyr-dev", b"v1.19-zephyr-trial"),
            "unexpected Companion firmware")
    if args.profile:
        require(version == f"v1.19-zephyr-{args.profile}".encode("ascii"),
                "unexpected Companion profile")
    print(f"cycle={cycle} firmware={version.decode('ascii')}", flush=True)
    max_contacts, max_channels = 2 * info[2], info[3]
    require(max_contacts and max_channels, "invalid contact or channel capacity")
    del info

    # BlueZ can report mtu_size=23 even on a much larger negotiated link.
    # A 176-byte write without response must fit in one ATT command. It
    # cannot silently become a sequence of prepare/execute writes.
    frame_size = 20 if cycle == 1 else MAX_FRAME
    if cycle == 2:
        # BlueZ can cache the previous characteristic size across a reconnect.
        # AcquireWrite reports the ATT MTU for the current connection.
        acquire = getattr(getattr(client, "_backend", None), "_acquire_mtu", None)
        capacity = rx.max_write_without_response_size
        if acquire and capacity < frame_size:
            await asyncio.wait_for(acquire(), 5)
            print(f"cycle={cycle} negotiated_mtu={client.mtu_size}", flush=True)
            capacity = client.mtu_size - 3
        elif capacity < frame_size:
            for _ in range(40):
                await asyncio.sleep(0.1)
                capacity = rx.max_write_without_response_size
                if capacity >= frame_size:
                    break
        require(capacity >= frame_size,
                "BlueZ did not expose a 176-byte ATT write payload")
    start = (b"\x01" + bytes(7) + b"MeshCore-HIL").ljust(frame_size, b".")
    info = await exchange("APP_START", start, 5, 58, 89, response=cycle == 1)
    identity = info[4:36]
    require(info[1] == 1 and identity not in (bytes(32), b"\xff" * 32),
            "invalid Companion identity")
    require(cycle == 1 or identity == previous, "identity changed on reconnect")
    del info

    if args.usb_serial:
        await asyncio.to_thread(check_usb, args, identity)
    await exchange("GET_TIME", b"\x05", 9, 5)
    status = await exchange("BATTERY_STORAGE", b"\x14", 12, 3, 11)
    require(len(status) in (3, 11), "invalid battery or storage reply length")
    core = await exchange("CORE_STATS", b"\x38\x00", 24, 11)
    packets = await exchange("PACKET_STATS", b"\x38\x02", 24, 30)
    require(core[1] == 0 and packets[1] == 2, "wrong stats type")
    print(f"cycle={cycle} battery_mv={int.from_bytes(core[2:4], 'little')} "
          f"uptime_s={int.from_bytes(core[4:8], 'little')} "
          f"rx={int.from_bytes(packets[2:6], 'little')} "
          f"tx={int.from_bytes(packets[6:10], 'little')}", flush=True)

    # CONTACTS_START reports the full count. The stream can omit records
    # whose lastmod is zero, even when the client did not send a filter.
    start = await exchange("GET_CONTACTS", b"\x04", 2, 5)
    total = int.from_bytes(start[1:], "little")
    require(total <= max_contacts, "invalid contact count")
    received = 0
    while True:
        record = await asyncio.wait_for(replies.get(), 10)
        if len(record) == 5 and record[0] == 4:
            break
        require(len(record) == 148 and record[0] == 3, "invalid contact record")
        received += 1
        require(received <= max_contacts, "too many contact records")
    print(f"cycle={cycle} contacts={total} streamed={received}", flush=True)

    # GET_CHANNEL carries secret bytes. Keep only a count of named slots.
    saved = 0
    for index in range(max_channels):
        channel = await exchange("GET_CHANNEL", bytes((31, index)), 18, 50)
        require(channel[1] == index, "wrong channel index")
        saved += int(channel[2] != 0)
        del channel
    print(f"cycle={cycle} saved_channels={saved} queried={max_channels}", flush=True)

    if cycle == 2:
        version = await exchange("LOADER_VERSION", CLI + b"get bootloader.ver\0", 29, 2, MAX_FRAME)
        match = re.fullmatch(rb"OTAFIX(\d+)\.(\d+)\.(\d+)(?:-preview\.\d+)?",
                             version[1:].rstrip(b"\0").lstrip(b"> ").strip())
        require(match, "unrecognized loader")
        print(f"loader={match[0].decode('ascii')}", flush=True)
        if args.signed_recovery:
            status = await exchange("RECOVERY", CLI + b"get ota.recovery\0", 29, 2, MAX_FRAME)
            text = status[1:].rstrip(b"\0").lstrip(b"> ").strip()
            profile = re.fullmatch(
                rb"profile=MCZDFU02 receiver=([0-9a-f]{16}) key=([0-9a-f]{16}) "
                rb"app_max_kib=640 erased_kib=([0-9]{1,3})", text)
            require(profile and profile[1].decode() == args.signed_recovery,
                    "unexpected signed recovery profile")
            require(not args.recovery_key or profile[2].decode() == args.recovery_key,
                    "unexpected recovery signing key")
            free = int(profile[3])
            require(free in range(0, 148, 4) and (args.erased_kib is None or free == args.erased_kib),
                    "unexpected erased low flash size")
            print(text.decode(), flush=True)
    if cycle == 2 and (args.enter_legacy or args.enter_secure or args.enter_default):
        require(not args.enter_default or args.signed_recovery,
                "default DFU test requires a verified signed receiver")
        mode = b"legacy" if args.enter_legacy else b"secure"
        require(tuple(map(int, match.groups())) >= (2, 4, 21),
                "DFU requires recognized OTAFIX 2.4.21 or newer")
        command = b"start ota" if args.enter_default else b"start ota " + mode
        label = "ENTER_DEFAULT" if args.enter_default else "ENTER_" + mode.decode().upper()
        result = await exchange(label, CLI + command + b"\0", 29, 2, MAX_FRAME)
        require(result[1:].rstrip(b"\0").lstrip(b"> ").strip() ==
                b"OK - " + mode.capitalize() + b" Bluetooth DFU scheduled",
                "DFU was not acknowledged")
        for _ in range(80):
            if not client.is_connected:
                break
            await asyncio.sleep(0.1)
        require(not client.is_connected, "DFU acknowledged but no disconnect")
        print(mode.decode().capitalize() + " DFU acknowledged, Companion disconnected. Verify DFU separately.", flush=True)
    else:
        await asyncio.wait_for(client.stop_notify(tx), 10)
        require(replies.empty(), "extra reply after final command")
    return identity


async def verify(args):
    from bleak import BleakClient, BleakScanner

    identity = None
    for cycle in (1, 2):
        device = await BleakScanner.find_device_by_filter(
            lambda d, a: matches(d, a, args), timeout=25)
        require(device is not None, "no exact address, local name and UART service match")
        async with BleakClient(device, timeout=20) as client:
            require(client.address.upper() == args.address.upper(), "unexpected BLE address")
            identity = await exercise(client, args, cycle, identity)
        if cycle == 1:
            await asyncio.sleep(1)
    print(f"PASS {args.board} Companion Bluetooth exchanges and reconnect")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--board", required=True, choices=BOARDS)
    parser.add_argument("--address", required=True, help="exact BLE MAC address")
    parser.add_argument("--name", required=True, help="exact advertised local name")
    parser.add_argument("--usb-serial", help="also exercise the matching USB Companion (pyserial)")
    parser.add_argument("--profile", choices=("dev", "trial"),
                        help="also check whether the six-minute trial is present")
    parser.add_argument("--signed-recovery", metavar="ID",
                        help="check get ota.recovery against the expected 16-digit receiver ID")
    parser.add_argument("--recovery-key", metavar="ID",
                        help="also check the expected public key ID before entering DFU")
    parser.add_argument("--erased-kib", type=int, metavar="KIB",
                        help="also check the erased low flash size before entering DFU")
    entry = parser.add_mutually_exclusive_group()
    entry.add_argument("--enter-legacy", action="store_true",
                       help="explicitly reboot this test target into Legacy DFU after both passes")
    entry.add_argument("--enter-secure", action="store_true",
                       help="explicitly reboot this test target into Secure DFU after both passes")
    entry.add_argument("--enter-default", action="store_true",
                       help="reboot with plain start ota and require Secure DFU on signed recovery")
    args = parser.parse_args()
    if not re.fullmatch(r"(?:[0-9a-fA-F]{2}:){5}[0-9a-fA-F]{2}", args.address):
        parser.error("expected an exact BLE address")
    if (args.recovery_key is not None or args.erased_kib is not None) and not args.signed_recovery:
        parser.error("--recovery-key and --erased-kib require --signed-recovery")
    if args.enter_default and not args.signed_recovery:
        parser.error("--enter-default requires --signed-recovery")
    for value in (args.signed_recovery, args.recovery_key):
        if value is not None and not re.fullmatch(r"[0-9a-f]{16}", value):
            parser.error("expected 16 lowercase hex digits for each recovery ID")
    if args.erased_kib is not None and args.erased_kib not in range(0, 148, 4):
        parser.error("erased KiB must describe whole pages outside the receiver")
    if not 1 <= len(args.name.encode("utf-8")) <= 29:
        parser.error("invalid name length")
    try:
        asyncio.run(verify(args))
    except CheckError as exc:
        sys.exit(f"FAIL {exc}")
    except ModuleNotFoundError:
        sys.exit("FAIL install Bleak and, for USB, pyserial in the test environment")
    except Exception as exc:
        # Avoid exposing any payloads that a backend exception might embed.
        sys.exit(f"FAIL transport error ({type(exc).__name__})")


if __name__ == "__main__":
    main()
