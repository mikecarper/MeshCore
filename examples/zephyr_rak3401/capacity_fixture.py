#!/usr/bin/env python3
"""Offline lab only. Make two same-version 696 KiB apps and exact-size signed deltas.

No device is queried. Free pages and resident describe the test setup.
Use loan for the 37 pages above the MBR on GP37, zephyr for the 24 pages
above Zephyr on GP24 or GP37 with Zephyr pins, or s140 to leave the
entire S140 region untouched.
Without --key a fresh signing key is generated in memory and discarded.
"""
import argparse
from pathlib import Path
import struct

from detools.common import pack_size as number
from detools.compression.crle import CrleCompressor, pack_size as run_size
from intelhex import IntelHex, IntelHexError

if __package__:
    from . import package_resident as pkg
else:
    import package_resident as pkg

ml, require = pkg.ml, pkg.require
BASE, SIZE, PAGE = pkg.APP_BASE, pkg.APP_LIMIT, ml.NRF52_FLASH_PAGE
ORDINARY = ml.target_id_for_env("Heltec_t096_repeater_lora_ota_no_external_sensors")
SPILL = {"s140": 0, "zephyr": ml.NRF52_PREAPP_SPILL, "loan": ml.NRF52_GP37_PREAPP_SPILL,
         "zephyr-ram": ml.NRF52_PREAPP_SPILL + ml.NRF52_LOW_RAM_SPILL,
         "loan-ram": ml.NRF52_GP37_PREAPP_SPILL + ml.NRF52_LOW_RAM_SPILL,
         "packed": ml.NRF52_PACKED_S140_SPILL, "packed-ram": ml.NRF52_PACKED_RAM_SPILL}


def apps(path, resident):
    require(resident in SPILL, "unknown resident")
    data = pkg.read_hex(path)
    require(data.minaddr() == BASE and data.maxaddr() < BASE + SIZE - 4,
            "need app-only HEX at 0x26000 with room for a four-byte test tag")
    image = data.tobinstr()
    ident = ml.parse_endf_ident(image)
    require(ident and ml.permanent_application(image) == image, "invalid EndF or installer")
    trailer = ml.NRF52_LAYOUT_LEN + ml.ENDF_LEN
    body, layout = image[:-trailer], image[-trailer:-ml.ENDF_LEN]
    if ident.target_id == ORDINARY:
        require(resident == "s140" and ident.hw_id == "Heltec_t096" and
                pkg.APP_MARKER not in body and pkg.LOAN_MARKER not in body,
                "ordinary T096 requires S140 and the original identity")
        require(ml.parse_nrf52_layout(image) == ml.Nrf52Layout(
            BASE, ml.NRF52_APP_END, ml.NRF52_APP_END, ml.NRF52_LAYOUT_FLAG_HYBRID_RAM),
            "wrong internal hybrid layout")
        require(len(body) >= 8, "missing vectors")
        sp, pc = struct.unpack_from("<II", body)
        require(0x20000000 < sp <= 0x20030000 and not sp % 8 and pc & 1 and
                BASE + 8 <= pc < BASE + len(body), "invalid vectors")
    else:
        standard = tuple(pkg.replace(b, tag=b.tag + 0x20, pages=37) for b in pkg.BOARDS.values())
        boards = (*pkg.BOARDS.values(), *pkg.GP37_BOARDS.values(), *standard)
        board = next((b for b in boards if b.tag == ident.target_id), None)
        require(board and pkg.application(path, board) == image, "unrecognized GP24 or GP37 input")
        require((board in standard) == (b"MCRFPK06" in body), "wrong SD06 application target")
        if resident != "s140":
            require((resident == "packed") == (b"MCRFPK04" in body) and
                    (resident == "packed-ram") == (b"MCRFPK05" in body or board in standard),
                    "choose the matching local S140 compression profile")
            require((resident in ("zephyr-ram", "loan-ram")) == (b"MCRFLR20" in body),
                    "choose the matching GP37 retained RAM profile")
        low = ml.NRF52_LOW_RAM_SPILL if resident.endswith("-ram") else 0
        require((not low or board.pages == 37) and SPILL[resident] <= board.pages * PAGE + low,
                f"resident {resident} is incompatible with GP{board.pages}")
    prefix = body.ljust(SIZE - trailer - 4, b"\xff")

    def pad(index):
        tagged = prefix + struct.pack("<I", index) + layout
        return tagged + ml.build_endf(tagged, ident)

    return ident, pad(1), pad(2)


def capacity(resident, free_pages):
    require(resident in SPILL and free_pages in range(7),
            "choose a supported resident profile and 0-6 free settings pages")
    total = ml.nrf52_hybrid_stage_capacity(
        BASE, BASE + SIZE, ml.NRF52_APP_END, image_size=SIZE,
        settings_spill=(2 + free_pages) * PAGE, preapp_spill=SPILL[resident])
    require(total > 0, "unsupported staging geometry")
    return total


def patch(old, new, size):
    # detools in-place (1), CRLE (2), one segment per flash page.
    header = b"\x12" + b"".join(map(number, (SIZE + 2 * PAGE, PAGE, 2 * PAGE, SIZE, SIZE)))
    raw = bytearray()
    for offset in range(0, SIZE, PAGE):
        raw += number(0)
        # A one-byte literal and seek align each subsequent page with its old copy.
        if offset:
            raw += number(0) + number(1) + new[offset:offset + 1] + number(PAGE + 1)
        start, end = offset + bool(offset), offset + PAGE
        diff = bytes((a - b) & 255 for a, b in zip(new[start:end], old[start:end]))
        raw += number(len(diff)) + diff + number(0) + number(0)
    # Tune an uncompressed CRLE prefix, never add ignored or trailing bytes.
    n = size - len(header)
    for _ in range(20):
        require(0 < n < len(raw), "unrepresentable patch size")
        codec = CrleCompressor()
        payload = (header + b"\0" + run_size(n) + raw[:n] +
                   codec.compress(bytes(raw[n:])) + codec.flush())
        if len(payload) == size:
            return payload
        n += size - len(payload)
    raise ValueError("could not reach exact CRLE size")


def delta(ident, old, new, total, key):
    # 8-byte header + 197-byte manifest + 4 bytes per block + 5-byte trailer.
    fixed, block = 8 + 197 + len(ml.TRAILER), 1024
    blocks = (total - fixed + block + 3) // (block + 4)
    payload = patch(old, new, total - fixed - 4 * blocks)
    manifest = ml.build_manifest(
        target_id=ident.target_id, hw_id=ident.hw_id, fw_version=ident.fw_version,
        image_size=SIZE, image_hash=ml.mh32(new), base_hash=ml.parse_endf(old)[1],
        payload=payload, block_size=block, codec_id=ml.CODEC_DETOOLS_INPLACE,
        is_full=False, sign_priv=key)
    blob = ml.build_container(manifest, payload)
    require(len(blob) == total and blob[201:205] == ml.APPROVAL_NOT, "wrong container geometry")
    parsed = ml.parse_container(blob)
    require(parsed.manifest.is_signed and not ml.verify(
        parsed, expect_pub=ml.ed25519_public_bytes(key), base_image=old),
        "signature, integrity or detools reconstruction failed")
    digest = ml.mh32(blob[:201] + bytes(4) + blob[205:]).hex()
    args = f"{manifest.merkle_root.hex()} {blocks} {digest} {ml.parse_endf(new)[1].hex()}\n"
    return blob, args


def generate(path, resident, free_pages, out, key):
    total = capacity(resident, free_pages)
    ident, first, second = apps(path, resident)
    forward = delta(ident, first, second, total, key)
    reverse = delta(ident, second, first, total, key)
    out.mkdir(mode=0o700, parents=True, exist_ok=False)
    (out / "signer.pub").write_text(ml.ed25519_public_bytes(key).hex() + "\n", encoding="ascii")
    for idx, image in enumerate((first, second), 1):
        data = IntelHex()
        data.puts(BASE, image)
        data.write_hex_file(str(out / f"app{idx}.hex"))
        (out / f"app{idx}.bin").write_bytes(image)
    for name, (blob, args) in (("forward", forward), ("reverse", reverse)):
        (out / (name + ".mota")).write_bytes(blob)
        (out / (name + ".args")).write_text(args, encoding="ascii")
    return f"{ident.hw_id} target={ident.target_id:08X} resident={resident} free={free_pages} bytes={total}"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--app", type=Path, required=True)
    parser.add_argument("--resident", choices=SPILL, required=True)
    parser.add_argument("--free-pages", type=int, required=True, help="free settings pages (0-6)")
    parser.add_argument("--out", type=Path, required=True, help="new lab directory")
    parser.add_argument("--key", type=Path, help="optional external temporary lab seed")
    args = parser.parse_args()
    try:
        key = pkg.signing_key(args.key) if args.key else pkg.Ed25519PrivateKey.generate()
        print(generate(args.app, args.resident, args.free_pages, args.out, key))
    except (ValueError, OSError, IntelHexError) as exc:
        parser.error(str(exc))


if __name__ == "__main__":
    main()
