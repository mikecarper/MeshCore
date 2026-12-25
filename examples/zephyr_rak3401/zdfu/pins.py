"""Create matched recovery inputs for an isolated nRF52840 bench build."""
import argparse
from hashlib import sha256
from pathlib import Path
import struct

PAGE = 4096
S140 = "2e31ca4bcb7d24368e9ccc1c26b6d0f40b7aea268961fe8836f93a70be576695"
BOARDS = {"rak3401": (0x5A340110, "3401_DFU"), "t096": (0x5A009610, "T096_DFU"),
          "gat562_30s": (0x5A056210, "GAT562_DFU"), "tower_v2": (0x5A000210, "TOWER_V2_OTA")}


def check(ok, message):
    if not ok:
        raise ValueError(message)


def blob(digest):
    return "{" + ",".join(f"0x{x:02x}" for x in digest) + "}"


def vectors(code, base, low=0x20000000):
    sp, reset = struct.unpack_from("<II", code)
    check(low < sp <= 0x20040000 and sp % 8 == 0 and reset & 1 and base < reset < base + len(code),
          "unexpected vector addresses")


def header(path, board, files):
    lines = ["#pragma once", f"#define MOTA_RESIDENT_BOARD 0x{BOARDS[board][0]:08X}u"]
    for name, data in files.items():
        lines += [f"#define {name}_SIZE {len(data)}u",
                  f"#define {name}_SHA {blob(sha256(data).digest())}"]
    path.write_text("\n".join(lines) + "\n")


def bridge(image, board, kind):
    # The loader consumes the exact package before jumping into its app.
    # On an incompatible loader, the fallback requests wired recovery only.
    # cpsid i / movs r0,#0x57 / ldr r1,GPREGRET / str r0,[r1] /
    # ldr r1,AIRCR / ldr r0,reset / str r0,[r1] / b .
    code = bytes.fromhex("72b6572002490860024903480860fee7")
    code += struct.pack("<III", 0x4000051C, 0xE000ED0C, 0x05FA0004)
    prefix = struct.pack("<II", 0x20040000, 0x26041)
    prefix += f"MC-ZDFU-1/{board}/{kind}".encode()
    return (prefix.ljust(64, b"\xff") + code).ljust(PAGE, b"\xff") + image


def prepare(out, board, app, sd):
    vectors(app, 0x26000, 0x20008000)
    check(len(app) <= 0xc8000 - 0x26000 and not len(app) % 4 and bytes.fromhex(S140) in app and
          b"v1.19-zephyr-dev" in app and f"mesh_{board}\0".encode() in app,
          "expected a matching native dev application")
    check(len(sd) == 37 * PAGE and sha256(sd).hexdigest() == S140, "wrong S140 6.1.1")
    out.mkdir(parents=True, exist_ok=True)
    restore = bridge(sd, board, "stock")
    (out / "restore.bin").write_bytes(restore)
    (out / "app.bin").write_bytes(app)
    header(out / "zdfu_pins.h", board, {"ZDFU_APP": app, "ZDFU_RESTORE": restore})
    with (out / "zdfu_pins.h").open("a") as stream:
        stream.write(f'#define ZDFU_NAME "MC-Z-{board}"\n')
        stream.write(f'#ifndef CONFIG_BOARD_MESH_{board.upper()}\n#error "Wrong board"\n#endif\n')


def finish(out, board, receiver, successor):
    app = (out / "app.bin").read_bytes()
    restore = (out / "restore.bin").read_bytes()
    check(f"mesh_{board}\0".encode() in app and
          restore == bridge(restore[PAGE:], board, "stock") and
          sha256(restore[PAGE:]).hexdigest() == S140, "wrong base images")
    vectors(receiver, 0x1000, 0x20008000)
    check(len(receiver) <= PAGE * 37 and f"MC-Z-{board}\0".encode() in receiver,
          "wrong receiver")
    receiver += b"\xff" * (-len(receiver) % PAGE)
    install = bridge(receiver, board, "zephyr")
    (out / "install.bin").write_bytes(install)
    pins = out / "resident.h"
    pages = len(receiver) // PAGE
    next_sha = bytes(32)
    if successor:
        from secure_client import loader_version
        loader_version(successor)
        descriptor = b"MCZBL001MCZDFU01" + bytes([pages]) + bytes(31)
        descriptor += sha256(receiver).digest() + sha256(app).digest()
        check(successor.count(descriptor) == 1 and
              successor[-52:-36].split(b"\0")[0] == BOARDS[board][1].encode(),
              "successor requires identical board, app and receiver")
        next_sha = sha256(successor).digest()
    header(pins, board, {"MOTA_RESIDENT_APP": app, "MOTA_RESIDENT_ZEPHYR": receiver,
                          "MOTA_RESIDENT_S140": restore[PAGE:], "ZDFU_INSTALL": install,
                          "ZDFU_RESTORE": restore})
    with pins.open("a") as stream:
        stream.write("#define MOTA_ZDFU 1\n#define MOTA_RESIDENT_PREAPP_PAGES 37\n")
        stream.write(f"#define MOTA_RESIDENT_ZEPHYR_FILE_SHA {blob(sha256(install).digest())}\n")
        stream.write(f"#define ZDFU_NEXT_SHA {blob(next_sha)}\n")
        if successor:
            stream.write("#define ZDFU_HAS_NEXT 1\n")
    print(f"{board}: {pages} receiver pages, {37-pages} pages free below the app")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("board", choices=BOARDS)
    parser.add_argument("out", type=Path)
    mode = parser.add_mutually_exclusive_group(required=True)
    mode.add_argument("--app", type=Path)
    mode.add_argument("--receiver", type=Path)
    parser.add_argument("--softdevice", type=Path)
    parser.add_argument("--next-loader", type=Path)
    args = parser.parse_args()
    if args.app and args.softdevice:
        from intelhex import IntelHex
        sd = IntelHex(str(args.softdevice)).tobinstr(start=0x1000, end=0x25fff)
        prepare(args.out, args.board, args.app.read_bytes(), sd)
    elif args.receiver:
        finish(args.out, args.board, args.receiver.read_bytes(),
               args.next_loader.read_bytes() if args.next_loader else None)
    else:
        parser.error("--app requires --softdevice")


if __name__ == "__main__":
    main()
