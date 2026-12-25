"""Bench client for pinned native Companion or OTAFIX images using Nordic Secure DFU."""

import argparse
import asyncio
import hashlib
import io
import json
from pathlib import Path
import re
import struct
import sys
import zipfile
import zlib


BASE, LIMIT, REPEATER_LIMIT = 0x26000, 0xC8000, 0xD4000
LOADER, LOADER_SIZE = 0xF4000, 40960
HW_VERSION, FWID = 0x3401, 0xFFFE
PAGE = 4096
SERVICE = "0000fe59-0000-1000-8000-00805f9b34fb"
CONTROL = "8ec90001-f315-4f60-9fb8-838830daea50"
DATA = "8ec90002-f315-4f60-9fb8-838830daea50"
CREATE, SET_PRN, CHECKSUM, EXECUTE, SELECT = 1, 2, 3, 4, 6
COMMAND_OBJ, DATA_OBJ = 1, 2


def require(condition, message):
    if not condition:
        raise ValueError(message)


def varint(n):
    require(0 <= n <= 0xffffffff, "invalid protobuf integer")
    encoded = bytearray()
    while n >= 128:
        encoded.append(0x80 | (n & 127))
        n >>= 7
    return bytes(encoded) + bytes([n])


def field(tag, payload):
    return bytes([tag]) + varint(len(payload)) + payload


def loader_version(image, *, signed=False):
    require(len(image) == LOADER_SIZE, "expected a complete 40 KiB bootloader")
    magic, fmt, header, start, size, board, name, crc = struct.unpack_from("<8sHHIII16sI", image, -76)
    require((magic, fmt, header, start, size) == (b"BLMFCRC1", 1, 44, LOADER, LOADER_SIZE)
            and board not in (0, 0xffffffff) and name[0] and not name[-1], "bad loader manifest")
    require(crc == zlib.crc32(image[:-36] + bytes(4) + image[-32:]), "bad loader CRC")
    magic, fmt, header, version, family, sd, start, abi, flags, reserved = struct.unpack_from(
        "<8sHHIHHIHHI", image, -32)
    require((magic, fmt, header, start, flags, reserved) == (b"BLM2SOFT", 2, 32, BASE, 0, 0)
            and family and sd and abi, "bad BLM2 manifest")
    require(version & 255 and version != 0xffffffff and
            (version >> 8 >= 0x020417 if signed else version >> 8 == 0x020417),
            "unexpected OTAFIX version")
    return version


def init_command(image, sha256, hw_version=HW_VERSION, fwid=FWID, *, bootloader=False,
                 signed=False, app_version=1, repeater=False):
    """Canonical Packet.command.init. Nordic transmits the SHA in reverse order."""
    require(not repeater or (not signed and not bootloader), "GP37 accepts only pinned apps")
    limit = REPEATER_LIMIT if repeater else LIMIT
    require(8 < len(image) <= limit - BASE and not len(image) % 4, "invalid image length")
    require(not signed or len(image) <= 0xc6000 - BASE, "signed image overlaps its record")
    require(0 <= fwid <= 0xffff, "invalid FWID")
    digest = hashlib.sha256(image).digest()
    require(digest.hex() == sha256.lower(), "raw image SHA-256 mismatch")
    base = LOADER if bootloader else BASE
    version = loader_version(image, signed=signed) if bootloader else app_version
    require(0 < version < 0xffffffff, "invalid image version")
    stack, pc = struct.unpack_from("<II", image)
    low = 0x20000000 if bootloader else 0x20008000
    require(low < stack <= 0x20040000 and not stack % 8, "bad stack vector")
    require(pc & 1 and base <= (pc & ~1) < base + len(image), "bad reset vector")
    # Image type 2 uses bl_size (field 6). Type 0 uses app_size (field 7).
    init = (b"\x08" + varint(version) + b"\x10" + varint(hw_version) + field(0x1a, varint(fwid))
            + (b"\x20\x02\x30" if bootloader else b"\x20\0\x38") + varint(len(image))
            + field(0x42, b"\x08\x03\x12\x20" + digest[::-1]))
    return init


def command(image, *target, bootloader=False, **options):
    init = init_command(image, *target, bootloader=bootloader, **options)
    return field(0x0a, b"\x08\x01" + field(0x12, init))


def signed_command(init, signature):
    require(len(signature) == 64, "expected a P-256 signature")
    packet = field(0x0a, b"\x08\x01" + field(0x12, init))
    return field(0x12, packet + b"\x10\0" + field(0x1a, signature))


def verify_signature(dat, key_path, init):
    from cryptography.hazmat.primitives import hashes, serialization
    from cryptography.hazmat.primitives.asymmetric import ec, utils

    sig = dat[-64:]
    require(dat == signed_command(init, sig), "signed metadata does not match image and target")
    key = serialization.load_pem_public_key(key_path.read_bytes())
    require(isinstance(key, ec.EllipticCurvePublicKey) and isinstance(key.curve, ec.SECP256R1),
            "expected a P-256 verification key")
    der = utils.encode_dss_signature(int.from_bytes(sig[:32], "little"), int.from_bytes(sig[32:], "little"))
    key.verify(der, init, ec.ECDSA(hashes.SHA256()))


def manifest(bootloader):
    kind = "bootloader" if bootloader else "application"
    return {"manifest": {kind: {"bin_file": kind + ".bin", "dat_file": kind + ".dat"}}}


def pack(source, dest, *target, bootloader=False):
    with source.open("rb") as stream:
        image = stream.read(LIMIT - BASE + 1)
    dat = command(image, *target, bootloader=bootloader)
    write_package(dest, image, dat, bootloader)


def write_package(dest, image, dat, bootloader):
    meta = manifest(bootloader)
    kind, files = next(iter(meta["manifest"].items()))
    with zipfile.ZipFile(dest, "x") as archive:
        for name, content in (("manifest.json", json.dumps(meta).encode()),
                              (files["bin_file"], image), (files["dat_file"], dat)):
            archive.writestr(zipfile.ZipInfo(name), content)
    base = LOADER if bootloader else BASE
    print(f"{kind} at 0x{base:x}, {len(image)} bytes, SHA-256 {hashlib.sha256(image).hexdigest()}")
    print(f"ZIP {dest} SHA-256 {hashlib.sha256(dest.read_bytes()).hexdigest()}")


def read_package(path, *target, bootloader=False, verify_key=None, app_version=1, repeater=False):
    require(not repeater or (not verify_key and not bootloader), "GP37 accepts only pinned apps")
    limit = REPEATER_LIMIT if repeater else LIMIT
    maximum = limit - BASE + 4096
    with path.open("rb") as stream:
        blob = stream.read(maximum + 1)
    require(len(blob) <= maximum, "oversized ZIP")
    with zipfile.ZipFile(io.BytesIO(blob)) as archive:
        meta = manifest(bootloader)
        kind, files = next(iter(meta["manifest"].items()))
        limits = {"manifest.json": 1024, files["bin_file"]: limit - BASE, files["dat_file"]: 256}
        require(sorted(archive.namelist()) == sorted(limits), f"expected only the {kind} files")
        for info in archive.infolist():
            require(info.file_size <= limits[info.filename] and info.compress_type == zipfile.ZIP_STORED,
                    "unexpected ZIP member size or compression")
        require(json.loads(archive.read("manifest.json")) == meta, "unexpected manifest")
        image = archive.read(files["bin_file"])
        dat = archive.read(files["dat_file"])
        if verify_key:
            init = init_command(image, *target, bootloader=bootloader, signed=True, app_version=app_version)
            verify_signature(dat, verify_key, init)
        else:
            require(app_version == 1 and command(image, *target, bootloader=bootloader, repeater=repeater) == dat,
                    "metadata does not match image and target")
        return image, dat


class DfuStatus(ValueError):
    def __init__(self, op, status):
        self.status = status
        super().__init__(f"DFU opcode {op} failed with status 0x{status:02x}")


class Sender:
    def __init__(self, client, packet_size, prn):
        self.client = client
        self.size = packet_size
        self.prn = prn
        self.responses = asyncio.Queue(maxsize=8)
        self.overflow = False
        self.confirmed = 0

    def notify(self, _characteristic, data):
        try:
            self.responses.put_nowait(bytes(data))
        except asyncio.QueueFull:
            self.overflow = True

    async def response(self, op):
        msg = await asyncio.wait_for(self.responses.get(), 30 if op == EXECUTE else 12)
        require(not self.overflow and msg[:2] == bytes([0x60, op]) and len(msg) >= 3,
                f"unexpected response for opcode {op}")
        if msg[2] != 1:
            require(len(msg) == 3, "invalid DFU status length")
            raise DfuStatus(op, msg[2])
        require(len(msg) == {SELECT: 15, CHECKSUM: 11}.get(op, 3), "invalid DFU reply length")
        return msg[3:]

    async def control(self, op, body=b""):
        require(self.responses.empty(), "unsolicited notification")
        await asyncio.wait_for(self.client.write_gatt_char(CONTROL, bytes([op]) + body,
                                                           response=True), 15)
        return await self.response(op)

    async def select(self, kind, content, fresh):
        payload = await self.control(SELECT, bytes([kind]))
        maximum, offset, crc = struct.unpack("<III", payload)
        require(maximum == (256 if kind == COMMAND_OBJ else PAGE), "unexpected object capacity")
        require(not fresh or offset == 0, "expected an empty DFU session")
        require(offset <= len(content) and crc == zlib.crc32(content[:offset]),
                "target offset or CRC disagrees with selected package")
        return offset

    async def upload(self, content, start, end, crc):
        count = 0
        while start < end:
            chunk = content[start:min(start + self.size, end)]
            await asyncio.wait_for(self.client.write_gatt_char(DATA, chunk, response=False), 12)
            start += len(chunk)
            crc = zlib.crc32(chunk, crc)
            count += 1
            if count == self.prn:
                require(await self.response(CHECKSUM) == struct.pack("<II", start, crc),
                        "packet receipt offset or CRC mismatch")
                count = 0
        require(await self.control(CHECKSUM) == struct.pack("<II", end, crc),
                "object offset or CRC mismatch")
        await self.control(EXECUTE)
        return crc

    async def transfer(self, image, metadata, *, fresh=False, stop_after_first=False):
        require(not stop_after_first or len(image) > PAGE, "cannot interrupt a one-page image")
        fresh = fresh or stop_after_first
        offset = await self.select(COMMAND_OBJ, metadata, fresh)
        if not offset:
            await self.control(CREATE, struct.pack("<BI", COMMAND_OBJ, len(metadata)))
        await self.control(SET_PRN, struct.pack("<H", self.prn))
        await self.upload(metadata, offset, len(metadata), zlib.crc32(metadata[:offset]))

        offset = await self.select(DATA_OBJ, image, fresh)
        print(f"Starting at {offset}/{len(image)} bytes, packet={self.size}, PRN={self.prn}", flush=True)
        crc = zlib.crc32(image[:offset])
        # A disconnect may have lost the EXECUTE acknowledgement. The receiver
        # accepts a repeated EXECUTE without rewriting the last committed page.
        check_boundary = False
        if offset and (offset == len(image) or offset % PAGE == 0):
            try:
                await self.control(EXECUTE)
            except DfuStatus as error:
                # A disconnect just after CREATE leaves an empty DATA
                # object. SELECT reports the preceding page's boundary.
                # Never accept NOT_PERMITTED as a final confirmation.
                if error.status != 0x08 or offset == len(image):
                    raise
                check_boundary = True
        while offset < len(image):
            base = offset - offset % PAGE
            end = min(base + PAGE, len(image))
            if offset == base:
                await self.control(CREATE, struct.pack("<BI", DATA_OBJ, end - base))
                if check_boundary:
                    # CREATE rolls back uncommitted data. Verify the saved
                    # prefix before sending anything at the assumed offset.
                    require(await self.control(CHECKSUM) == struct.pack("<II", offset, crc),
                            "receiver did not commit the preceding page")
                    check_boundary = False
            else:
                # Resume in an existing object. SET_PRN resets its packet counter.
                await self.control(SET_PRN, struct.pack("<H", self.prn))
            crc = await self.upload(image, offset, end, crc)
            offset = end
            self.confirmed = offset
            if stop_after_first:
                print("First DATA EXECUTE confirmed. Deliberate stop, image incomplete.", flush=True)
                return False
            if offset % (8 * PAGE) == 0 or offset == len(image):
                print(f"EXECUTE confirmed {offset}/{len(image)} bytes CRC32={crc:08X}", flush=True)
        return True


def matches(device, adv, address, name):
    return (device.address.upper() == address.upper() and adv.local_name == name
            and SERVICE in adv.service_uuids)


async def send(args):
    if args.repeater:
        if __package__:
            from .pins import BOARDS
        else:
            from pins import BOARDS
        require(any(args.name == "MC-R-" + name and args.hw_version == hw
                    for name, (hw, _) in BOARDS.items()) and args.fwid == FWID,
                "expected the matching GP37 name, hardware version and FWID")
    require(not (args.stop_after_first and args.bootloader and not args.verify_key),
            "loader interruption test requires signed recovery")
    image, metadata = read_package(args.package, args.sha256, args.hw_version, args.fwid,
                                   bootloader=args.bootloader, verify_key=args.verify_key,
                                   app_version=args.app_version, repeater=args.repeater)
    kind = "bootloader" if args.bootloader else "application"
    require(re.fullmatch(r"(?:[0-9a-fA-F]{2}:){5}[0-9a-fA-F]{2}", args.address), "invalid MAC")
    require(0 < len(args.name.encode()) <= 29, "invalid advertisement name")
    from bleak import BleakClient, BleakScanner

    device = await BleakScanner.find_device_by_filter(
        lambda d, a: matches(d, a, args.address, args.name), timeout=35)
    require(device is not None, "no exact address, name and FE59 advertisement match")
    disconnected = asyncio.Event()
    async with BleakClient(device, disconnected_callback=lambda _: disconnected.set(), timeout=25) as client:
        require(client.address.upper() == args.address.upper(), "unexpected BLE address")
        service = client.services.get_service(SERVICE)
        require(service is not None, "missing Secure DFU service")
        control = service.get_characteristic(CONTROL)
        data = service.get_characteristic(DATA)
        require(control and {"write", "notify"}.issubset(control.properties), "wrong control point")
        require(data and "write-without-response" in data.properties, "wrong packet characteristic")
        limit = data.max_write_without_response_size
        acquire = getattr(getattr(client, "_backend", None), "_acquire_mtu", None)
        if args.packet_size > 20 and acquire:
            try:
                await asyncio.wait_for(acquire(), 10)
                limit = client.mtu_size - 3
            except Exception:
                require(client.is_connected, "disconnected while acquiring MTU")
                limit = 20
        require(limit >= 20, "invalid ATT write capacity")
        sender = Sender(client, min(limit, args.packet_size), args.prn)
        await asyncio.wait_for(client.start_notify(CONTROL, sender.notify), 15)
        print(f"Connected to {args.name} {args.address}, {kind} SHA-256 {args.sha256}", flush=True)
        try:
            completed = await sender.transfer(image, metadata, fresh=args.fresh,
                                              stop_after_first=args.stop_after_first)
        except (TimeoutError, asyncio.TimeoutError, ConnectionError):
            print(f"Link interrupted. Last DATA EXECUTE confirmed in this connection: {sender.confirmed} bytes. "
                  "Check for a reboot. If still in recovery, reuse this ZIP without --fresh "
                  "or --stop-after-first to verify the offset and resume.", file=sys.stderr)
            raise
        if completed:
            try:
                await asyncio.wait_for(disconnected.wait(), 25)
            except (TimeoutError, asyncio.TimeoutError) as exc:
                raise RuntimeError("Final EXECUTE acknowledged but no disconnect. Check the installed "
                                   "version before retrying.") from exc
            print(f"Final EXECUTE acknowledged and link closed. Verify the installed {kind} separately.")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="action", required=True)
    generate = commands.add_parser("pack", help="create a single-image Secure DFU ZIP")
    generate.add_argument("image", type=Path)
    upload = commands.add_parser("send", help="transfer an exact package to an already advertising target")
    for cmd in (generate, upload):
        cmd.add_argument("package", type=Path)
        cmd.add_argument("--sha256", required=True, help="expected raw image SHA-256")
        cmd.add_argument("--bootloader", action="store_true", help="select a bootloader-only transfer")
        cmd.add_argument("--hw-version", type=lambda s: int(s, 0), default=HW_VERSION)
        cmd.add_argument("--fwid", type=lambda s: int(s, 0), default=FWID)
    upload.add_argument("--verify-key", type=Path, help="signed profile public PEM")
    upload.add_argument("--app-version", type=lambda s: int(s, 0), default=1)
    upload.add_argument("--repeater", action="store_true", help="GP37 pinned recovery app only")
    upload.add_argument("--name", required=True)
    upload.add_argument("--address", required=True)
    upload.add_argument("--packet-size", type=int, choices=(20, 182, 244), default=244)
    upload.add_argument("--prn", type=int, choices=(0, 1, 2, 4, 8), default=4)
    upload.add_argument("--fresh", action="store_true", help="refuse an in-progress transfer")
    upload.add_argument("--stop-after-first", action="store_true",
                        help="lab only, disconnect after first DATA EXECUTE leaving the image incomplete")
    args = parser.parse_args()
    try:
        if args.action == "pack":
            pack(args.image, args.package, args.sha256, args.hw_version, args.fwid, bootloader=args.bootloader)
        else:
            asyncio.run(send(args))
    except (TimeoutError, asyncio.TimeoutError):
        sys.exit("Timed out. Transfer unconfirmed, check the receiver before retrying.")
    except Exception as exc:
        sys.exit(f"Failed ({type(exc).__name__}) {exc}")


if __name__ == "__main__":
    main()
