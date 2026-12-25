"""Signed Zephyr recovery profile. Build with only a public key, sign separately."""

from hashlib import sha256
from pathlib import Path
import re
import struct

from cryptography.hazmat.primitives import serialization
from cryptography.hazmat.primitives.asymmetric import ec

import build_set
import pins
import secure_client as client

MARKER = b"MCZBL001MCZDFU02"
MAX_APP = 0xc6000 - client.BASE


def public_bytes(key):
    pins.check(isinstance(key, ec.EllipticCurvePublicKey) and isinstance(key.curve, ec.SECP256R1),
               "P-256 public key required")
    return key.public_bytes(serialization.Encoding.X962, serialization.PublicFormat.UncompressedPoint)[1:]


def prepare(root, board, sd, pub):
    key = public_bytes(serialization.load_pem_public_key(pub))
    pins.check(sha256(sd).hexdigest() == pins.S140, "wrong S140")
    (root / "verify.pem").write_bytes(pub)
    (root / "restore.bin").write_bytes(pins.bridge(sd, board, "stock"))
    pins.header(root / "zdfu_pins.h", board, {})
    with (root / "zdfu_pins.h").open("a") as stream:
        stream.write(f'#define ZDFU_PUBLIC_KEY {pins.blob(key)}\n')
        stream.write(f'#define ZDFU_KEY_SHA {pins.blob(sha256(key).digest())}\n')
        stream.write(f'#define ZDFU_BOARD_ID 0x{build_set.MODELS[board][1]:08x}u\n')
        stream.write(f'#define ZDFU_DEVICE_NAME "{pins.BOARDS[board][1]}"\n')
        stream.write(f'#define ZDFU_NAME "MC-Z-{board}"\n')
        stream.write(f'#ifndef CONFIG_BOARD_MESH_{board.upper()}\n#error "Wrong board"\n#endif\n')


def verifier_address(root):
    from elftools.elf.elffile import ELFFile
    with (root / "build-zdfu/zephyr/zephyr.elf").open("rb") as stream:
        table = ELFFile(stream).get_section_by_name(".symtab")
        symbol, = table.get_symbol_by_name("zdfu_verify_record")
        return symbol["st_value"] | 1


def finish(root, board, receiver):
    key = public_bytes(serialization.load_pem_public_key((root / "verify.pem").read_bytes()))
    restore = (root / "restore.bin").read_bytes()
    pins.vectors(receiver, 0x1000, 0x20008000)
    entry = verifier_address(root)
    pins.check(0x1001 <= entry < 0x1000 + len(receiver) <= 0x26000 and
               key in receiver and sha256(key).digest() in receiver and
               f"MC-Z-{board}\0".encode() in receiver and
               restore == pins.bridge(restore[pins.PAGE:], board, "stock") and
               sha256(restore[pins.PAGE:]).hexdigest() == pins.S140, "wrong recovery set")
    padded = receiver + b"\xff" * (-len(receiver) % pins.PAGE)
    install = pins.bridge(padded, board, "zephyr")
    (root / "install.bin").write_bytes(install)
    config = root / "resident.h"
    pins.header(config, board, {"MOTA_RESIDENT_ZEPHYR": padded,
                                "MOTA_RESIDENT_S140": restore[pins.PAGE:],
                                "ZDFU_INSTALL": install, "ZDFU_RESTORE": restore})
    with config.open("a") as stream:
        stream.write("#define MOTA_ZDFU 1\n#define ZDFU_SIGNED 1\n#define MOTA_RESIDENT_PREAPP_PAGES 37\n")
        stream.write(f"#define ZDFU_VERIFY_ADDR 0x{entry:x}u\n")
        stream.write(f"#define ZDFU_KEY_SHA {pins.blob(sha256(key).digest())}\n")
        stream.write(f"#define MOTA_RESIDENT_ZEPHYR_FILE_SHA {pins.blob(sha256(install).digest())}\n")
    print(f"{board}: {len(receiver)} bytes, {(37-len(padded)//4096)*4} KiB free below app")


def descriptor(root):
    key = public_bytes(serialization.load_pem_public_key((root / "verify.pem").read_bytes()))
    receiver = (root / "receiver.bin").read_bytes()
    padded = receiver + b"\xff" * (-len(receiver) % pins.PAGE)
    return (MARKER + bytes([len(padded) // pins.PAGE]) + bytes(31) +
            sha256(padded).digest() + sha256(key).digest() + bytes(32))


def validate(root, board, data, kind):
    if kind == "loader":
        version = client.loader_version(data, signed=True)
        pins.vectors(data, client.LOADER)
        pins.check(data.count(MARKER) == 1 and descriptor(root) in data and
                   struct.unpack_from("<I", data, -56)[0] == build_set.MODELS[board][1] and
                   data[-52:-36] == pins.BOARDS[board][1].encode().ljust(16, b"\0") and
                   struct.unpack_from("<HHIH", data, -16) == (140, 0xb6, client.BASE, 1) and
                   all(sha256((root / f"{name}.bin").read_bytes()).digest() in data
                       for name in ("restore", "install")), "wrong loader board, layout, key or recovery")
        return version
    if kind == "restore":
        sd = data[pins.PAGE:]
        pins.check(data == pins.bridge(sd, board, "stock") and sha256(sd).hexdigest() == pins.S140,
                   "wrong S140 restore capsule")
    else:
        pins.vectors(data, client.BASE, 0x20008000)
        # The S113 reset vector can lie inside the 0x26000 application's
        # address range. Require the matching recovery policy as well.
        pins.check(kind == "app" and MARKER in data and bytes.fromhex(pins.S140) in data and
                   f"mesh_{board}\0".encode() in data and
                   b"Native trial stage=" not in data and len(data) <= MAX_APP,
                   "expected a persistent native application for this board and recovery profile")


def sign(root, board, private_key, kind, data, archive, version=1):
    from cryptography.hazmat.primitives import hashes
    from cryptography.hazmat.primitives.asymmetric.utils import decode_dss_signature

    candidate = validate(root, board, data, kind)
    if kind == "loader":
        pins.check(candidate > validate(root, board, (root / "05.bin").read_bytes(), "loader"),
                   "loader must be newer than the bootstrap")
    key = serialization.load_pem_private_key(private_key.read_bytes(), password=None)
    verify = root / "verify.pem"
    pins.check(isinstance(key, ec.EllipticCurvePrivateKey) and
               public_bytes(key.public_key()) == public_bytes(serialization.load_pem_public_key(verify.read_bytes())),
               "signing key does not match this receiver")
    target = (sha256(data).hexdigest(), pins.BOARDS[board][0], client.FWID)
    loader = kind == "loader"
    init = client.init_command(data, *target, bootloader=loader, signed=True, app_version=version)
    r, s = decode_dss_signature(key.sign(init, ec.ECDSA(hashes.SHA256())))
    dat = client.signed_command(init, r.to_bytes(32, "little") + s.to_bytes(32, "little"))
    client.write_package(archive, data, dat, loader)
    client.read_package(archive, *target, bootloader=loader, verify_key=verify, app_version=version)
    archive.with_suffix(".raw").write_text(target[0] + "\n")
    checksum(archive)


def checksum(path):
    path.with_suffix(".sha").write_text(f"{sha256(path.read_bytes()).hexdigest()}  {path.name}\n")


def bootstrap(root, board, nrfutil):
    import shutil
    import subprocess

    pins.check(validate(root, board, (root / "05.bin").read_bytes(), "loader") == 0x02041705,
               "wrong bootstrap")
    kit = root / "kit"
    kit.mkdir()
    loader = kit / f"{board}-l5.zip"
    install = kit / f"{board}-inst.zip"
    shutil.copyfile(root / "05.zip", loader)
    subprocess.run([nrfutil, "dfu", "genpkg", "--dev-type", "0x0052", "--dev-revision", "52840",
                    "--application", root / "install.bin", install], check=True)
    for archive, kind, stem in ((loader, "bootloader", "05"), (install, "application", "install")):
        build_set.legacy(archive, kind, (root / f"{stem}.bin").read_bytes())
        checksum(archive)


def check_base(root, board):
    receiver = (root / "receiver.bin").read_bytes()
    padded = receiver + b"\xff" * (-len(receiver) % pins.PAGE)
    key = public_bytes(serialization.load_pem_public_key((root / "verify.pem").read_bytes()))
    pins.vectors(receiver, 0x1000, 0x20008000)
    pins.check(len(padded) <= 37 * pins.PAGE and key in receiver and
               sha256(key).digest() in receiver and f"MC-Z-{board}\0".encode() in receiver and
               (root / "install.bin").read_bytes() == pins.bridge(padded, board, "zephyr"),
               "receiver and bootstrap do not match")
    validate(root, board, (root / "restore.bin").read_bytes(), "restore")
    pins.check(validate(root, board, (root / "05.bin").read_bytes(), "loader") == 0x02041705,
               "wrong bootstrap loader")


def verify_kit(root, board):
    check_base(root, board)
    kit = root / "kit"
    expected = {"l5": "05", "inst": "install", "restore": "restore", "app": "app"}
    for item in kit.glob("*.zip"):
        match = re.fullmatch(rf"{board}-(app[1-9][0-9]*|[0-9]{{2}})", item.stem)
        if match:
            expected[match[1]] = match[1]
    pins.check({p.name for p in kit.glob("*.zip")} == {f"{board}-{k}.zip" for k in expected},
               "unexpected or missing kit ZIP")
    for suffix, stem in expected.items():
        archive = kit / f"{board}-{suffix}.zip"
        actual = sha256(archive.read_bytes()).hexdigest()
        pins.check(archive.with_suffix(".sha").read_text().strip() == f"{actual}  {archive.name}",
                   f"bad ZIP digest: {archive.name}")
        data = (root / f"{stem}.bin").read_bytes()
        if suffix in ("l5", "inst"):
            build_set.legacy(archive, "bootloader" if suffix == "l5" else "application", data)
            continue
        loader = suffix.isdecimal()
        app_version = int(stem[3:]) if stem.startswith("app") and stem != "app" else 1
        version = validate(root, board, data, "loader" if loader else
                           "app" if stem.startswith("app") else "restore")
        if loader:
            pins.check(version == 0x02041700 + int(stem) and version > 0x02041705,
                       "wrong successor version")
        raw = archive.with_suffix(".raw").read_text().strip()
        image, _ = client.read_package(archive, raw, pins.BOARDS[board][0], client.FWID,
                                       bootloader=loader, verify_key=root / "verify.pem",
                                       app_version=app_version)
        pins.check(data == image, f"unexpected payload in {archive.name}")
    d = descriptor(root)
    print(f"PASS {board}: {len(expected)} ZIPs, signed receiver, app, return capsule and matching loaders")
    print(f"profile=MCZDFU02 receiver={d[48:56].hex()} key={d[80:88].hex()} app_max_kib={MAX_APP//1024}")


def main():
    import argparse
    import os
    import shutil

    parser = argparse.ArgumentParser(description=__doc__)
    actions = parser.add_subparsers(dest="action", required=True)
    package = actions.add_parser("sign", help="sign one compatible native app, return capsule or loader")
    compile_bl = actions.add_parser("loader", help="compile another test loader for the existing receiver")
    for cmd in (package, compile_bl):
        cmd.add_argument("board", choices=pins.BOARDS)
        cmd.add_argument("out", type=lambda p: Path(p).resolve())
    package.add_argument("kind", choices=("app", "restore", "loader"))
    package.add_argument("image", type=Path)
    package.add_argument("archive", type=Path)
    package.add_argument("--private-key", type=Path, required=True)
    package.add_argument("--app-version", type=lambda x: int(x, 0), default=1)
    compile_bl.add_argument("preview", type=int, choices=range(6, 100), metavar="6..99")
    compile_bl.add_argument("--jobs", type=int, default=4)
    compile_bl.add_argument("--make", default="make")
    compile_bl.add_argument("--nrfutil", default="adafruit-nrfutil")
    compile_bl.add_argument("--otafix", type=Path, default=Path(os.environ.get("OTAFIX", build_set.DEFAULT_LOADER)))
    args = parser.parse_args()
    check_base(args.out, args.board)
    if args.action == "sign":
        pins.check(args.archive.suffix == ".zip" and not args.archive.exists(),
                   "choose a new .zip destination")
        sign(args.out, args.board, args.private_key, args.kind, args.image.read_bytes(),
             args.archive, args.app_version)
    else:
        pins.check(args.jobs > 0, "invalid job count")
        args.nrfutil = shutil.which(args.nrfutil)
        pins.check(args.nrfutil, "provide --nrfutil or install adafruit-nrfutil")
        args.otafix = args.otafix.resolve()
        channel = f"{args.preview:02}"
        pins.check(not (args.out / f"build-loader-{channel}").exists(), "choose a fresh preview number")
        data = build_set.compile_loader(args, channel)
        pins.check(validate(args.out, args.board, data, "loader") == 0x02041700 + args.preview,
                   "wrong built version")


if __name__ == "__main__":
    main()
