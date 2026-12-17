#!/usr/bin/env python3
"""Check nRF52840 UF2 geometry and the smaller OTAFIX upgrade window."""

from __future__ import annotations

import argparse
import json
from pathlib import Path
import struct
import zipfile


SECTOR_BYTES = 512
PAYLOAD_BYTES = 256
APP_FAMILY = 0xADA52840
SAFE_APP_END = 0xE0000
# OTAFIX 2.4.15 through 2.4.18 protect possible ExtraFS
# even before its first mount. An expanded installation may allow more.
PORTABLE_APP_END = 0xD4000
MAGIC_START = (0x0A324655, 0x9E5D5157)
MAGIC_END = 0x0AB16F30
FAMILY_FLAG = 0x2000


def check_uf2(path: Path, app_end: int = SAFE_APP_END) -> tuple[int, int, int]:
    data = path.read_bytes()
    if not data or len(data) % SECTOR_BYTES:
        raise ValueError(f"{path}: incomplete UF2 sectors")
    count = len(data) // SECTOR_BYTES
    start = None
    for index in range(count):
        offset = index * SECTOR_BYTES
        magic0, magic1, flags, address, size, block_no, blocks, family = struct.unpack_from(
            "<8I", data, offset
        )
        trailer = struct.unpack_from("<I", data, offset + 508)[0]
        if (magic0, magic1) != MAGIC_START or trailer != MAGIC_END:
            raise ValueError(f"{path}: invalid UF2 block {index}")
        if (flags & FAMILY_FLAG) == 0 or flags & 1 or family != APP_FAMILY:
            raise ValueError(f"{path}: wrong nRF52840 application family")
        if size != PAYLOAD_BYTES or block_no != index or blocks != count:
            raise ValueError(f"{path}: inconsistent UF2 block {index}")
        if start is None:
            start = address
        if address != start + index * PAYLOAD_BYTES:
            raise ValueError(f"{path}: noncontiguous UF2 application")
    assert start is not None
    end = start + count * PAYLOAD_BYTES
    if start not in (0x26000, 0x27000):
        raise ValueError(f"{path}: unexpected nRF52840 application base 0x{start:X}")
    if end > app_end:
        raise ValueError(
            f"{path}: application 0x{start:X}..0x{end:X} exceeds the "
            f"OTAFIX-compatible limit 0x{app_end:X}"
        )
    return start, end, count


def check_application_pair(uf2: Path, dfu: Path | None) -> tuple[int, int]:
    """Measure the padded end and verify that a ZIP installs the same app."""
    start, end, _ = check_uf2(uf2)
    if dfu is not None:
        with zipfile.ZipFile(dfu) as package:
            images = json.loads(package.read("manifest.json"))["manifest"]
            if set(images) - {"dfu_version"} != {"application"}:
                raise ValueError(f"{dfu}: expected application-only DFU")
            application = package.read(images["application"]["bin_file"])
        data = uf2.read_bytes()
        payload = b"".join(data[i+32:i+32+PAYLOAD_BYTES]
                           for i in range(0, len(data), SECTOR_BYTES))
        if not payload.startswith(application) or len(payload) - len(application) >= PAYLOAD_BYTES:
            raise ValueError(f"{dfu}: application differs from UF2")
    return start, end


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--portable", action="store_true",
                        help="Require the image to fit with protected ExtraFS on OTAFIX 2.4.15 through 2.4.18")
    parser.add_argument("uf2", type=Path)
    args = parser.parse_args()
    try:
        start, end, blocks = check_uf2(args.uf2, PORTABLE_APP_END if args.portable else SAFE_APP_END)
    except (OSError, ValueError) as error:
        parser.exit(1, f"nRF52 UF2 qualification failed: {error}\n")
    print(f"nRF52 UF2: 0x{start:X}..0x{end:X}, {blocks} blocks")
    if end > PORTABLE_APP_END:
        print("This image needs an expanded application area on OTAFIX 2.4.15 through 2.4.18.")


if __name__ == "__main__":
    main()
