#!/usr/bin/env python3
"""Package the two lab-only nRF52840 resident images. Never flash an application slot.

Use a temporary Ed25519 seed outside the checkout, e.g. motatool keygen --out.
The lab receiver must independently trust the corresponding public key.
"""

import argparse
from dataclasses import dataclass
from hashlib import sha256
from pathlib import Path
import struct
import sys

from cryptography.hazmat.primitives.asymmetric.ed25519 import Ed25519PrivateKey
from intelhex import IntelHex, IntelHexError

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools" / "mota"))
import motalib as ml

MBR_END = 0x1000
APP_BASE = 0x26000
APP_LIMIT = 659456
ZEPHYR_SIZE = 21 * 4096
S140_SHA256 = "2e31ca4bcb7d24368e9ccc1c26b6d0f40b7aea268961fe8836f93a70be576695"


@dataclass(frozen=True)
class Board:
    tag: int
    app_target: int
    app_hw: str
    zephyr_sha256: str


# Exact compact MBR-linked probes. The app-linked builds advertise the same names.
BOARDS = {
    "rak3401": Board(0x5A340100, 0x2FA509C1, "RAK_3401",
                     "9b89da67bd73909a9164eea5c39c70245654138b6a3d5aef292013668a9bafa4"),
    "t096": Board(0x5A009600, 0x98411AC6, "Heltec_t096",
                  "ce2b51d0c92243921515c0d7ed63812a36cf0745a4b2f9945364dcac4af7435f"),
}


def require(condition, message):
    if not condition:
        raise ValueError(message)


def read_hex(path):
    lines = path.read_text(encoding="ascii").strip().splitlines()
    require(lines and lines[-1].upper() == ":00000001FF" and
            all(line[7:9] != "01" for line in lines[:-1]), "invalid Intel HEX EOF")
    return IntelHex(str(path))


def application(path, board):
    ihex = read_hex(path)
    require(ihex.minaddr() == APP_BASE and ihex.maxaddr() < APP_BASE + APP_LIMIT,
            "expected app-only HEX at 0x26000, at most 659456 bytes including EndF")
    image = ihex.tobinstr()
    ident = ml.parse_endf_ident(image)
    require(ident and (ident.target_id, ident.hw_id) == (board.app_target, board.app_hw),
            "invalid EndF or wrong board/target for the lean OTA receiver")
    expected = ml.Nrf52Layout(APP_BASE, ml.NRF52_APP_END, ml.NRF52_APP_END,
                              ml.NRF52_LAYOUT_FLAG_HYBRID_RAM)
    require(ml.parse_nrf52_layout(image) == expected, "wrong application flash layout")
    stack, reset = struct.unpack_from("<II", image)
    require(0x20000000 < stack <= 0x20030000 and stack % 8 == 0 and reset & 1 and
            APP_BASE <= reset < APP_BASE + len(image) - ml.ENDF_LEN - ml.NRF52_LAYOUT_LEN,
            "invalid application vectors")
    return image


def resident_images(args, board):
    ihex = read_hex(args.s140)
    require(ihex.minaddr() in (0, MBR_END) and ihex.maxaddr() < APP_BASE,
            "expected Nordic SoftDevice HEX without an app or bootloader")
    s140 = ihex.tobinstr(start=MBR_END, end=APP_BASE - 1)
    require(sha256(s140).hexdigest() == S140_SHA256, "wrong Nordic S140 6.1.1 image")
    zephyr = args.zephyr.read_bytes()
    require(0 < len(zephyr) <= ZEPHYR_SIZE and sha256(zephyr).hexdigest() == board.zephyr_sha256,
            "unrecognized Zephyr MBR build for this board")
    return zephyr.ljust(ZEPHYR_SIZE, b"\xff"), s140


def signing_key(path):
    require(not path.resolve().is_relative_to(ROOT), "keep the temporary lab seed outside the checkout")
    data = path.read_bytes()
    if len(data) != 32:
        require(len(data.strip()) == 64, "expected a raw or hex Ed25519 seed")
        try:
            data = bytes.fromhex(data.strip().decode("ascii"))
        except ValueError:
            raise ValueError("expected a raw or hex Ed25519 seed") from None
    return Ed25519PrivateKey.from_private_bytes(data)


def signed_container(image, target, hw, key):
    manifest = ml.build_manifest(
        target_id=target, hw_id=hw, fw_version=1, image_size=len(image), payload=image,
        block_size=1024, image_hash=sha256(image).digest(), codec_id=ml.CODEC_FULL,
        is_full=True, sign_priv=key)
    blob = ml.build_container(manifest, image)
    parsed = ml.parse_container(blob)
    require(parsed.manifest.is_signed and
            not ml.verify(parsed, expect_pub=ml.ed25519_public_bytes(key)),
            "generated mOTA failed signature or integrity checks")
    # Match OtaVerify.cpp. Approval is erased on disk, normalized to zero
    # for authorization. The digest includes all leaves and the trailer.
    require(blob[201:205] == ml.APPROVAL_NOT, "unexpected mOTA approval offset")
    digest = sha256(blob[:201] + bytes(4) + blob[205:]).digest()
    return blob, digest, manifest.merkle_root.hex().upper()


def initializer(digest):
    return "{" + ",".join(f"0x{b:02X}" for b in digest) + "}"


def package(args):
    board = BOARDS[args.board]
    app = application(args.app, board)
    zephyr, s140 = resident_images(args, board)
    key = signing_key(args.key)
    hw = "RESIDENT_" + args.board.upper()
    app_hash = sha256(app).digest()
    header = ["#pragma once", f"#define MOTA_RESIDENT_BOARD 0x{board.tag:08X}u",
              f"#define MOTA_RESIDENT_APP_SIZE {len(app)}u",
              f"#define MOTA_RESIDENT_APP_SHA {initializer(app_hash)}"]
    outputs = {}
    report = [f"app {board.app_hw} target={board.app_target:08X} bytes={len(app)} sha256={app_hash.hex()}"]
    for index, (name, image) in enumerate((("zephyr", zephyr), ("s140", s140)), 1):
        target = board.tag + index
        blob, digest, mid = signed_container(image, target, hw, key)
        offset = len(blob) - len(image) - len(ml.TRAILER)
        require(offset == (541 if name == "zephyr" else 797), "unexpected mOTA payload offset")
        outputs[name + ".mota"] = blob
        header += [f"#define MOTA_RESIDENT_{name.upper()}_SHA {initializer(sha256(image).digest())}",
                   f"#define MOTA_RESIDENT_{name.upper()}_FILE_SHA {initializer(digest)}"]
        report.append(f"{name}.mota {hw} target={target:08X} MID={mid} bytes={len(blob)} "
                      f"payload={len(image)} offset={offset} normalized_sha256={digest.hex()}")
    outputs["resident.h"] = ("\n".join(header) + "\n").encode("ascii")
    args.out.mkdir(mode=0o700, parents=True, exist_ok=True)
    require(not any((args.out / name).exists() for name in outputs), "output files already exist")
    for name, data in outputs.items():
        with (args.out / name).open("xb") as stream:
            stream.write(data)
    print(*report, sep="\n")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--board", choices=BOARDS, required=True)
    for name, help_text in (("s140", "Nordic 6.1.1 HEX"), ("zephyr", "board-specific MBR .bin"),
                            ("app", "lean OTA firmware.hex"), ("key", "temporary lab seed"),
                            ("out", "output directory for both .mota files and resident.h")):
        parser.add_argument("--" + name, type=Path, required=True, help=help_text)
    try:
        package(parser.parse_args())
    except (ValueError, OSError, IntelHexError) as exc:
        parser.error(str(exc))


if __name__ == "__main__":
    main()
