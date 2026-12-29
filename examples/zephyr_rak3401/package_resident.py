#!/usr/bin/env python3
"""Package lab-only nRF52840 resident images. Never flash them as apps.

GP24 packages Zephyr and S140. GP37 always packages S140 and can also
pin the same board's compact Zephyr resident with --zephyr.
Use a temporary Ed25519 seed outside the checkout, e.g. motatool keygen --out.
The lab receiver must independently trust the corresponding public key.
"""

import argparse
from dataclasses import dataclass, replace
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
APP_LIMIT = 0xD4000 - APP_BASE  # 696 KiB incl. layout and EndF. Retain 100 KiB to 0xED000.
PREAPP_PAGES = 24
APP_MARKER = b"MCRFSD24"
LOAN_PAGES = 37
LOAN_MARKER = b"MCRFSD37"
ZEPHYR_SIZE = APP_BASE - MBR_END - PREAPP_PAGES * 4096
# Unpadded, emulated GP37 Secure DFU receivers. These are separate from
# the GP24 UART probes, which must never be selected on app failure.
RECOVERY = {
    "rak3401": "1a9e10a3f30a3a50ee1b9d24cd890cb401c60d49f31d9bc6c4f7fe583f35dedf",
    "t096": "d1700bd273a6f7461dc3b666886550a4d27ffe96746e1bfe313aa32bb8f314e2",
    "gat562_30s": "da85ee76b9a99598787b5fbefe1add0800658e039024d341b6cb188d38e43ef1",
    "tower_v2": "389190a358fd6bb5d7bdbb1ce500437f6b5921b0c197072b2878a894291d9cd0",
}
S140_SHA256 = "2e31ca4bcb7d24368e9ccc1c26b6d0f40b7aea268961fe8836f93a70be576695"


@dataclass(frozen=True)
class Board:
    tag: int  # Application target. Zephyr uses tag + 1, S140 always uses tag + 2.
    app_hw: str
    zephyr_sha256: str
    pages: int = PREAPP_PAGES


# Exact packed GP24 images, before erased-page padding.
BOARDS = {
    "rak3401": Board(0x5A340100, "RAK_3401",
                     "375502f41d4e0ffd44c74740ba4ff988c9b2ba9e9df7375bd3be94665d16496c"),
    "t096": Board(0x5A009600, "Heltec_t096",
                  "952b7254ffb05bc084c0634771d45998d9ae1fca10c7d134540d304d87b4226f"),
}
GP37_BOARDS = {
    name: replace(board, tag=board.tag + 0x10, pages=LOAN_PAGES)
    for name, board in BOARDS.items()
}
# These boards only use the field layout. Never infer a GP24 target by
# subtracting the profile offset or by sharing a vendor's USB VID/PID.
GP37_BOARDS.update({
    "gat562_30s": Board(0x5A056210, "GAT562_30S_Mesh_Kit",
                        "27891c9b53bd18572becb205e72e31521c578aa917ddf4e14f37549c1c26d4d2", LOAN_PAGES),
    "tower_v2": Board(0x5A000210, "Heltec_tower_v2",
                      "9e1172deb1527e20c1a01e10e9131c1427371f34e7a26f7e419934fecbe368d2", LOAN_PAGES),
})


def require(condition, message):
    if not condition:
        raise ValueError(message)


def read_hex(path):
    lines = path.read_text(encoding="ascii").strip().splitlines()
    require(lines and lines[-1].upper() == ":00000001FF" and
            all(line[7:9] != "01" for line in lines[:-1]), "invalid Intel HEX EOF")
    return IntelHex(str(path))


def read_application(path):
    ihex = read_hex(path)
    require(ihex.minaddr() == APP_BASE and ihex.maxaddr() < APP_BASE + APP_LIMIT,
            f"expected app-only HEX at 0x26000, at most 696 KiB ({APP_LIMIT} bytes) including EndF")
    return ihex.tobinstr()


def application(path, board):
    return validate_application(read_application(path), board)


def validate_application(image, board):
    ident = ml.parse_endf_ident(image)
    require(ident and (ident.target_id, ident.hw_id) == (board.tag, board.app_hw),
            f"invalid EndF or wrong board/target for the GP{board.pages} OTA receiver")
    expected = ml.Nrf52Layout(APP_BASE, ml.NRF52_APP_END, ml.NRF52_APP_END,
                              ml.NRF52_LAYOUT_FLAG_HYBRID_RAM)
    require(ml.parse_nrf52_layout(image) == expected, "wrong application flash layout")
    body_len = len(image) - ml.ENDF_LEN - ml.NRF52_LAYOUT_LEN
    marker, other = ((LOAN_MARKER, APP_MARKER) if board.pages == LOAN_PAGES
                     else (APP_MARKER, LOAN_MARKER))
    require(marker in image[:body_len] and other not in image[:body_len],
            f"expected only GP{board.pages} resident receiver marker {marker.decode('ascii')}")
    stack, reset = struct.unpack_from("<II", image)
    require(0x20000000 < stack <= 0x20030000 and stack % 8 == 0 and reset & 1 and
            APP_BASE <= reset < APP_BASE + body_len,
            "invalid application vectors")
    return image


def resident_images(args, board):
    zephyr_path = getattr(args, "zephyr", None)
    require(zephyr_path is not None or board.pages == LOAN_PAGES,
            "GP24 requires --zephyr")
    ihex = read_hex(args.s140)
    require(ihex.minaddr() in (0, MBR_END) and ihex.maxaddr() < APP_BASE,
            "expected Nordic SoftDevice HEX without an app or bootloader")
    s140 = ihex.tobinstr(start=MBR_END, end=APP_BASE - 1)
    require(sha256(s140).hexdigest() == S140_SHA256, "wrong Nordic S140 6.1.1 image")
    if zephyr_path is None:
        return None, s140
    zephyr = zephyr_path.read_bytes()
    recovery = getattr(args, "ble_recovery", False)
    expected = RECOVERY[args.board] if recovery else board.zephyr_sha256
    require(8 < len(zephyr) <= ZEPHYR_SIZE and sha256(zephyr).hexdigest() == expected,
            "unrecognized packed Zephyr image for this board and profile")
    stack, reset = struct.unpack_from("<II", zephyr)
    require(stack == (0x20030000 if recovery else 0x20018000) and reset & 1 and MBR_END + 8 <= reset < MBR_END + len(zephyr),
            "invalid resident vectors")
    zephyr = zephyr.ljust(ZEPHYR_SIZE, b"\xff")
    # Same fixed addresses checked by the receiver and bootloader before lending flash.
    magic, end = struct.unpack_from("<II", zephyr, 0x3004 - MBR_END)
    require(magic != 0x51B1E5DB and end not in (0x26000, 0x27000),
            "resident image resembles a SoftDevice")
    return zephyr, s140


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


def signed_container(image, target, hw, key=None):
    manifest = ml.build_manifest(
        target_id=target, hw_id=hw, fw_version=1, image_size=len(image), payload=image,
        block_size=1024, image_hash=sha256(image).digest(), codec_id=ml.CODEC_FULL,
        is_full=True, sign_priv=key)
    blob = ml.build_container(manifest, image)
    parsed = ml.parse_container(blob)
    if key is not None:
        require(parsed.manifest.is_signed and
                not ml.verify(parsed, expect_pub=ml.ed25519_public_bytes(key)),
                "generated mOTA failed signature or integrity checks")
    else:
        require(not parsed.manifest.is_signed and not ml.verify(parsed),
                "generated mOTA failed integrity checks")
    # Match OtaVerify.cpp. Approval is erased on disk, normalized to zero
    # for authorization. The digest includes all leaves and the trailer.
    require(blob[201:205] == ml.APPROVAL_NOT, "unexpected mOTA approval offset")
    digest = sha256(blob[:201] + bytes(4) + blob[205:]).digest()
    return blob, digest, manifest.merkle_root.hex().upper()


def initializer(digest):
    return "{" + ",".join(f"0x{b:02X}" for b in digest) + "}"


def package(args):
    app = read_application(args.app)
    # Extended images identify their handoff explicitly. Keep old GP24 and
    # probe selection unchanged. Both images still have to pass the board,
    # EndF, vector, layout, digest and matching marker checks below.
    body = app[:-ml.ENDF_LEN - ml.NRF52_LAYOUT_LEN]
    retained = b"MCRFLR20" in body
    packed = b"MCRFPK05" in body
    if LOAN_MARKER in body and (retained or packed):
        require(not (retained and packed), "conflicting GP37 storage markers")
        args = argparse.Namespace(**vars(args))
        args.gp37 = True
        if packed:
            args.local_pack = True
        else:
            args.ble_recovery = True
    profiles = GP37_BOARDS if getattr(args, "gp37", False) else BOARDS
    require(args.board in profiles, f"{args.board} requires --gp37")
    board = profiles[args.board]
    recovery = getattr(args, "ble_recovery", False)
    local_pack = getattr(args, "local_pack", False)
    require(not local_pack or (board.pages == LOAN_PAGES and args.board in ("rak3401", "t096")
                               and not recovery and not args.zephyr),
            "local S140 compression requires GP37 on RAK3401 or T096 without Zephyr")
    require(not recovery or (board.pages == LOAN_PAGES and args.zephyr),
            "BLE recovery requires --gp37 and --zephyr")
    validate_application(app, board)
    zephyr, s140 = resident_images(args, board)
    if not local_pack:
        require(args.key, "a signing key is required for stack transfers")
        key = signing_key(args.key)
    hw = "RESIDENT_" + args.board.upper()
    app_hash = sha256(app).digest()
    header = ["#pragma once", f"#define MOTA_RESIDENT_BOARD 0x{board.tag:08X}u",
              f"#define MOTA_RESIDENT_PREAPP_PAGES {board.pages}u",
              f"#define MOTA_RESIDENT_APP_SIZE {len(app)}u",
              f"#define MOTA_RESIDENT_APP_SHA {initializer(app_hash)}"]
    outputs = {"app.bin": app}
    report = [f"app.bin {board.app_hw} target={board.tag:08X} bytes={len(app)} sha256={app_hash.hex()}"]
    if getattr(args, "app2", None) is not None:
        app2 = application(args.app2, board)
        require(app != app2, "second application must be different")
        digest = sha256(app2).digest()
        header.extend([f"#define MOTA_RESIDENT_APP2_SIZE {len(app2)}u",
                       f"#define MOTA_RESIDENT_APP2_SHA {initializer(digest)}"])
        outputs["app2.bin"] = app2
        report.append(f"app2.bin {board.app_hw} target={board.tag:08X} bytes={len(app2)} sha256={digest.hex()}")
    low_ram = local_pack and b"MCRFPK05" in app
    require(all((b"MCRFPK04" in image) == (local_pack and not low_ram) and
                (b"MCRFPK05" in image) == low_ram for image in outputs.values()),
            "local S140 compression requires matching apps and --local-pack")
    tier_ram = recovery and b"MCRFLR20" in app
    require(all((b"MCRFLR20" in image) == tier_ram for image in outputs.values()),
            "split RAM requires matching GP37 recovery apps")
    if low_ram or tier_ram:
        header.append("#define MOTA_GP37_RETAIN_LOW_RAM 1")
    if local_pack:
        header.extend(["#define MOTA_GP37_RECOVERY 1", "#define MOTA_GP37_LOCAL_PACK 1",
                       f"#define MOTA_RESIDENT_S140_SHA {initializer(sha256(s140).digest())}",
                       "#define MOTA_RESIDENT_S140_FILE_SHA {0}"])
    elif not recovery:
        require(all(b"MCRFDFU1" not in image for image in outputs.values()),
                "GP37 recovery apps require --ble-recovery and matching loader")
    if recovery:
        if __package__:
            from .zdfu import secure_client
        else:
            from zdfu import secure_client
        header.append("#define MOTA_GP37_RECOVERY 1")
        recovery_files = {}
        padded_hash = sha256(zephyr).digest()
        for name, image in outputs.items():
            require(b"MCRFDFU1" in image and padded_hash in image,
                    "repeater app missing matching GP37 BLE recovery pins")
            recovery_files[name[:-4] + "-recovery.zip"] = (image, secure_client.command(
                image, sha256(image).hexdigest(), board.tag, repeater=True))
    for index, (name, image) in enumerate((("zephyr", zephyr), ("s140", s140)), 1):
        if image is None or local_pack:
            continue
        target = board.tag + index
        blob, digest, mid = signed_container(image, target, hw, key)
        offset = len(blob) - len(image) - len(ml.TRAILER)
        require(offset == (413 if name == "zephyr" else 797), "unexpected mOTA payload offset")
        outputs[name + ".mota"] = blob
        header += [f"#define MOTA_RESIDENT_{name.upper()}_SHA {initializer(sha256(image).digest())}",
                   f"#define MOTA_RESIDENT_{name.upper()}_FILE_SHA {initializer(digest)}"]
        report.append(f"{name}.mota {hw} target={target:08X} MID={mid} bytes={len(blob)} "
                      f"payload={len(image)} offset={offset} normalized_sha256={digest.hex()}")
    outputs["resident.h"] = ("\n".join(header) + "\n").encode("ascii")
    args.out.mkdir(mode=0o700, parents=True, exist_ok=True)
    require(not any((args.out / name).exists() for name in set(outputs) | {"app2.bin", "zephyr.mota", "app-recovery.zip", "app2-recovery.zip"}),
            "output files already exist")
    for name, data in outputs.items():
        with (args.out / name).open("xb") as stream:
            stream.write(data)
    if recovery:
        for name, (image, dat) in recovery_files.items():
            secure_client.write_package(args.out / name, image, dat, False)
    print(*report, sep="\n")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--board", choices=GP37_BOARDS, required=True)
    parser.add_argument("--local-pack", action="store_true",
                        help="local S140 compression and restoration (automatic for SD05)")
    parser.add_argument("--ble-recovery", action="store_true",
                        help="GP37 BLE recovery and matching DFU ZIPs (automatic for MCRFLR20)")
    parser.add_argument("--app2", type=Path, help="also pin this exact application after a signed LoRa delta")
    parser.add_argument("--gp37", action="store_true", help="GP37 receiver (automatic for extended images)")
    parser.add_argument("--zephyr", type=Path, help="packed resident.bin, required for GP24")
    for name, help_text in (("s140", "Nordic 6.1.1 HEX"),
                            ("app", "receiver firmware.hex, up to 696 KiB including EndF"),
                            ("key", "temporary lab seed"),
                            ("out", "directory for app.bin, resident .mota files and resident.h")):
        parser.add_argument("--" + name, type=Path, required=name != "key", help=help_text)
    try:
        package(parser.parse_args())
    except (ValueError, OSError, IntelHexError) as exc:
        parser.error(str(exc))


if __name__ == "__main__":
    main()
