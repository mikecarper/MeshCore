#!/usr/bin/env python3
"""Build a board-specific S140 return archive for an SD06 receiver (signing optional)."""

import argparse
from hashlib import sha256
from pathlib import Path

from intelhex import IntelHex, IntelHexError

from package_resident import ml, require, signed_container, signing_key
from sd06 import BOARDS

# Hash the whole post-MBR stack, including erased padding up to the app.
STACKS = {
    37: ("6.1.1", "2e31ca4bcb7d24368e9ccc1c26b6d0f40b7aea268961fe8836f93a70be576695", "0A058357"),
    38: ("7.3.0", "52102c1f530069395431dab626cf618310dd54ce579b8bf25aba1908526afd0b", "9913D410"),
}


def package(board, hex_path, key=None):
    target, _, pages = BOARDS[board]
    version, digest, mid = STACKS[pages]
    image = IntelHex(str(hex_path)).tobinstr(start=4096, size=pages * 4096)
    require(sha256(image).hexdigest() == digest, f"{board} requires the pinned Nordic S140 {version}")
    blob, _, actual_mid = signed_container(image, target + 2, "RESIDENT_SD06", key)
    require(actual_mid == mid and len(blob) == 205 + pages * 16 + len(image) + 5,
            "wrong return archive geometry or MID")
    return blob


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--board", choices=sorted(BOARDS), required=True)
    parser.add_argument("--s140", type=Path, required=True, help="Nordic S140 HEX including the MBR")
    parser.add_argument("--key", type=Path, help="optional enrolled Ed25519 seed outside the checkout")
    parser.add_argument("--out", type=Path, required=True)
    args = parser.parse_args()
    try:
        key = signing_key(args.key) if args.key else None
        blob = package(args.board, args.s140, key)
        with args.out.open("xb") as stream:
            stream.write(blob)
    except (ValueError, OSError, IntelHexError) as exc:
        parser.error(str(exc))
    target, _, pages = BOARDS[args.board]
    version, _, mid = STACKS[pages]
    print(f"{args.out}  {args.board}  S140 {version}  target={target+2:08X}  MID={mid}")
    if key is not None:
        public = ml.ed25519_public_bytes(key).hex().upper()
        print(f"Signer public key {public}  (ota key prefix {public[:16]})")
        print("Serve only the return archive for this board and enrolled signer for that MID.")
    else:
        print("Unsigned return archive built. Serve only the return archive for this board for that MID.")


if __name__ == "__main__":
    main()
