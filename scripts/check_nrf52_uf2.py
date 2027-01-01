#!/usr/bin/env python3
"""Check nRF52840 UF2 geometry and the smaller OTAFIX upgrade window."""

from __future__ import annotations

import argparse
import json
from pathlib import Path
import struct
import sys
import zipfile

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools" / "mota"))
import motalib as ml
import sd06


SECTOR_BYTES = 512
PAYLOAD_BYTES = 256
APP_FAMILY = 0xADA52840
SAFE_APP_END = 0xE0000
# OTAFIX 2.4.15 through 2.4.19 protect possible ExtraFS
# even before its first mount. An expanded installation may allow more.
PORTABLE_APP_END = ml.NRF52_EXTRAFS_START
TOWER_AUTO_TARGETS = {name.lower() for name in sd06.TOWER_BUILD_ROLES}
MAGIC_START = (0x0A324655, 0x9E5D5157)
MAGIC_END = 0x0AB16F30
FAMILY_FLAG = 0x2000


def check_uf2(path: Path, app_end: int = SAFE_APP_END, *, s113: bool = False) -> tuple[int, int, int]:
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
    expected = (ml.NRF52_APP_BASE_S113_V7,) if s113 else (ml.NRF52_APP_BASE_S140_V6, ml.NRF52_APP_BASE_S140_V7)
    if start not in expected:
        raise ValueError(f"{path}: unexpected nRF52840 application base 0x{start:X}")
    if end > app_end:
        raise ValueError(
            f"{path}: application 0x{start:X}..0x{end:X} exceeds the "
            f"OTAFIX-compatible limit 0x{app_end:X}"
        )
    return start, end, count


def check_repeater_size(application: bytes, *, target: str, tower_auto: bool = False) -> ml.Nrf52Layout:
    """Reserve the same OTA workspace on every internal-capable receiver.

    RAK AUTO layouts already describe the internal fallback. MeshTower AUTO
    advertises its primary SD layout even with internal fallback enabled.
    The portable limit applies through the permanent EndF, leaving the
    existing linker and installation checks on the whole image in force.
    """
    permanent = ml.permanent_application(application)
    layout = ml.parse_nrf52_layout(permanent)
    if layout is None:
        raise ValueError(f"{target}: OTA repeater requires a valid nRF52 layout and EndF")
    internal_fallback = layout.sd_backed and (tower_auto or target.lower() in TOWER_AUTO_TARGETS)
    if layout.external_backed and not internal_fallback:
        return layout
    # Keep the smaller S113 stack's ten additional pages for the delta.
    # The protected S140 v6 image budget remains the upper bound.
    limit = PORTABLE_APP_END - max(layout.app_base, ml.NRF52_APP_BASE_S140_V6)
    if len(permanent) > limit:
        raise ValueError(
            f"{target}: permanent repeater application including layout and EndF is "
            f"{len(permanent)} bytes, exceeding the {limit}-byte portable limit "
            f"(0x{layout.app_base:X}..0x{layout.app_base + limit:X}) by {len(permanent) - limit} B"
        )
    return layout


def check_application_pair(uf2: Path, dfu: Path | None, *, repeater_target: str | None = None,
                           app_end: int = SAFE_APP_END, s113: bool = False) -> tuple[int, int]:
    """Measure the padded end and verify that a ZIP installs the same app."""
    start, end, _ = check_uf2(uf2, app_end, s113=s113)
    if dfu is not None:
        with zipfile.ZipFile(dfu) as package:
            images = json.loads(package.read("manifest.json"))["manifest"]
            if set(images) - {"dfu_version"} != {"application"}:
                raise ValueError(f"{dfu}: expected application-only DFU")
            application = package.read(images["application"]["bin_file"])
        if s113:
            from nrf52_softdevice import verify_application
            verify_application(dfu, start, application, app_end - start)
        data = uf2.read_bytes()
        payload = b"".join(data[i+32:i+32+PAYLOAD_BYTES]
                           for i in range(0, len(data), SECTOR_BYTES))
        if not payload.startswith(application) or len(payload) - len(application) >= PAYLOAD_BYTES:
            raise ValueError(f"{dfu}: application differs from UF2")
        if repeater_target:
            layout = check_repeater_size(application, target=repeater_target)
            if layout.app_base != start:
                raise ValueError(f"{dfu}: application base differs from UF2")
    elif repeater_target or s113:
        raise ValueError(f"{uf2}: this profile requires the matching DFU application")
    return start, end


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--s113", action="store_true",
                        help="Require a matched S113 7.2 application and Legacy DFU ZIP")
    parser.add_argument("--portable", action="store_true",
                        help="Require the image to fit with protected ExtraFS on OTAFIX 2.4.15 through 2.4.19")
    parser.add_argument("--ota-repeater", metavar="TARGET",
                        help="Check the permanent OTA repeater application in the matching DFU ZIP")
    parser.add_argument("uf2", type=Path)
    args = parser.parse_args()
    try:
        limit = PORTABLE_APP_END if args.portable else SAFE_APP_END
        if args.ota_repeater or args.s113:
            start, end = check_application_pair(args.uf2, args.uf2.with_suffix(".zip"),
                                                repeater_target=args.ota_repeater, app_end=limit, s113=args.s113)
            blocks = (end - start) // PAYLOAD_BYTES
        else:
            start, end, blocks = check_uf2(args.uf2, limit)
    except (OSError, ValueError, KeyError, zipfile.BadZipFile) as error:
        parser.exit(1, f"nRF52 UF2 qualification failed: {error}\n")
    print(f"nRF52 UF2: 0x{start:X}..0x{end:X}, {blocks} blocks")
    if end > PORTABLE_APP_END:
        print("This image needs an expanded application area on OTAFIX 2.4.15 through 2.4.19.")


if __name__ == "__main__":
    main()
