#!/usr/bin/env python3
"""Make one first-install SWD HEX for an erased Seeed Wio-WM1110 Dev Kit."""

import argparse
import binascii
import hashlib
import io
import json
from pathlib import Path
import struct
import zipfile

from intelhex import IntelHex

import motalib as ml
import sd06

BOARD = "wio_wm1110"
RECOVERY, HARDWARE, PAGES = sd06.BOARDS[BOARD]
APP = (PAGES + 1) * 4096
LOADER, PARAMS, SETTINGS = 0xF4000, 0xFE000, 0xFF000
UICR = 0x10001014
# Nordic 7.3.0, including the MBR and erased gaps up to the application.
STACK_SHA256 = "2e31333a45727d0e081ee88ba029031ca82cdafeab106acb024138b0429fd7e4"


def boot_settings(app):
    """Match OTAFIX bootloader_settings_t and bootloader_settings_seal()."""
    record = struct.pack("<HHHHIIIII", 1, binascii.crc_hqx(app, 0xffff),
                         0xff, 1, len(app), 0, 0, 0, 0)
    crc = binascii.crc_hqx(record, 0xffff)
    return record + struct.pack("<HH", crc, crc ^ 0xffff)


def application(path):
    with zipfile.ZipFile(path) as z:
        manifest = json.loads(z.read("manifest.json"))["manifest"]
        if set(manifest) - {"dfu_version"} != {"application"}:
            raise ValueError("expected an application-only Nordic DFU ZIP")
        app = z.read(manifest["application"]["bin_file"])
    ident = ml.parse_endf_ident(app)
    if not ident or ident.hw_id != HARDWARE or sd06.role_profiles().get(
            ident.target_id, (None, None, None))[2] != BOARD:
        raise ValueError("expected a WM1110 role application with a valid EndF")
    if (len(app) > sd06.app_limit(PAGES) or len(app) % 4 or
            ml.parse_nrf52_layout(app) != ml.Nrf52Layout(
                APP, 0xED000, 0xED000, ml.NRF52_LAYOUT_FLAG_HYBRID_RAM) or
            app[-96:-80] != struct.pack("<II8s", RECOVERY, ident.target_id, sd06.REMOVAL)):
        raise ValueError("incompatible WM1110 application layout or recovery profile")
    sp, entry = struct.unpack_from("<II", app)
    if sp != 0x20030000 or not entry & 1 or not APP < entry < APP + len(app):
        raise ValueError("invalid WM1110 application vectors")
    return app


def combine(stack_path, loader_path, app_path):
    stack = IntelHex(str(stack_path))
    loader = IntelHex(str(loader_path))
    raw = stack.tobinstr(start=0, size=APP)
    if stack.maxaddr() >= APP or hashlib.sha256(raw).hexdigest() != STACK_SHA256:
        raise ValueError("expected the Nordic S140 7.3.0 SoftDevice with MBR")
    if (any(not (LOADER <= lo < hi <= PARAMS or (lo, hi) == (UICR, UICR + 8))
            for lo, hi in loader.segments()) or
            loader.tobinstr(start=UICR, size=8) != struct.pack("<II", LOADER, PARAMS)):
        raise ValueError("unexpected OTAFIX range or missing UICR boot pointers")
    image = loader.tobinstr(start=LOADER, size=PARAMS - LOADER)
    ident = ml.validate_bootloader_image(image)
    pin = b"MOTASD06" + hashlib.sha256(raw[4096:]).digest()
    offset = image.find(pin)
    if (ident.device_name != "WM1110_OTA" or ident.board_id != 0x574D1110 or
            ident.softdevice_family != 140 or ident.softdevice_fwid != 0x123 or
            ident.app_base != APP or offset < 0 or
            image[offset+72:offset+92] != struct.pack("<I", RECOVERY) + b"MOTARM01MOTARL01"):
        raise ValueError("expected WM1110 OTAFIX with matching S140 recovery support")
    app = application(app_path)
    # The nRF52 starts at the MBR. Discard ELF start records from the inputs.
    stack.start_addr = loader.start_addr = None
    stack.merge(loader, overlap="error")
    stack.puts(APP, app)
    stack.puts(SETTINGS, boot_settings(app))
    return stack


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--s140", type=Path, required=True, help="Nordic S140 7.3.0 HEX")
    parser.add_argument("--bootloader", type=Path, required=True, help="WM1110 OTAFIX bootloader.hex")
    parser.add_argument("--application", type=Path, required=True, help="MeshCore DFU ZIP")
    parser.add_argument("--out", type=Path, required=True, help="new SWD HEX file")
    args = parser.parse_args()
    merged = combine(args.s140, args.bootloader, args.application)
    buf = io.StringIO()
    merged.write_hex_file(buf)
    buf.seek(0)
    if IntelHex(buf).todict() != merged.todict():
        raise ValueError("SWD image failed round-trip verification")
    with args.out.open("x", encoding="ascii", newline="\n") as out:
        out.write(buf.getvalue())
    print(f"Verified {args.out} for first install via SWD")


if __name__ == "__main__":
    main()
