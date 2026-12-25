"""Package a built native Companion as a board-labelled Legacy application ZIP."""

import argparse
import binascii
import hashlib
import json
from pathlib import Path
import struct
import subprocess
import tempfile
import zipfile

S113 = bytes.fromhex("51cc9398d529cb9fac294d28b2ddc934f6a7f901bec2ae7eea36bdb5611eb9a3")
S140 = bytes.fromhex("2e31ca4bcb7d24368e9ccc1c26b6d0f40b7aea268961fe8836f93a70be576695")


def check(build, board, trial, s113=False):
    # Nordic Legacy packages share a device type across all these boards.
    # Check the build, the linked model and the actual vector addresses.
    cache = (build / "CMakeCache.txt").read_text().splitlines()
    expected = {
        "CMAKE_PROJECT_NAME:STATIC=meshcore_native",
        f"CACHED_BOARD:STRING=mesh_{board}/nrf52840",
        "MESH_NATIVE_TRIAL:BOOL=" + ("ON" if trial else "OFF"),
    }
    if not expected.issubset(cache):
        raise ValueError("wrong project, board or trial profile")
    configured = any(line.startswith("MESH_NATIVE_S113:BOOL=") and
                     line.split("=", 1)[1].upper() in ("ON", "TRUE", "YES", "1")
                     for line in cache)
    if configured != s113:
        raise ValueError("S113 build and --s113 selection disagree")
    # The reset vector can lie in the overlap of the two layouts. Check the
    # actual Zephyr partition and the compiled image as well as the vector.
    base = 0x1c000 if s113 else 0x26000
    config = (build / "zephyr/.config").read_text().splitlines()
    if (f"CONFIG_FLASH_LOAD_OFFSET={base:#x}" not in config or
            f"CONFIG_FLASH_LOAD_SIZE={0xd2000 - base:#x}" not in config):
        raise ValueError("wrong application partition")
    image = (build / "zephyr/zephyr.bin").read_bytes()
    if not 8 <= len(image) <= 0xd2000 - base or len(image) % 4:
        raise ValueError("invalid application extent")
    if (S113 in image, S140 in image) != (s113, not s113):
        raise ValueError("wrong SoftDevice profile")
    sp, reset = struct.unpack_from("<II", image)
    if not (0x20008000 < sp <= 0x20040000 and sp % 8 == 0 and reset & 1
            and base < reset < base + len(image)):
        raise ValueError("invalid application vectors")
    version = b"v1.19-zephyr-trial" if trial else b"v1.19-zephyr-dev"
    if (f"mesh_{board}\0".encode() not in image or version not in image
            or (b"Native trial stage=" in image) != trial):
        raise ValueError("image does not match selected build")
    return image


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("build", type=Path)
    parser.add_argument("board", choices=("rak3401", "t096", "gat562_30s", "tower_v2"))
    parser.add_argument("--trial", action="store_true")
    parser.add_argument("--s113", action="store_true", help="require S113 7.2.0 and a 0x1c000 build")
    parser.add_argument("--nrfutil", default="adafruit-nrfutil")
    args = parser.parse_args()
    image = check(args.build, args.board, args.trial, args.s113)
    profile = "trial" if args.trial else "dev"
    if args.s113:
        profile += "-s113-7.2.0"
    fwid = 0x0102 if args.s113 else 0xfffe
    name = f"{args.board}-companion-zephyr-{profile}"
    with tempfile.TemporaryDirectory(dir=args.build) as tmp:
        binary = Path(tmp) / (name + ".bin")
        package = binary.with_suffix(".zip")
        binary.write_bytes(image)
        subprocess.run([args.nrfutil, "dfu", "genpkg", "--dev-type", "0x0052",
                        "--dev-revision", "52840", "--sd-req", hex(fwid), "--application", str(binary),
                        str(package)], check=True)
        with zipfile.ZipFile(package) as archive:
            manifest = json.loads(archive.read("manifest.json"))["manifest"]
            app = manifest["application"]
            init = struct.pack("<HHIHHH", 0x52, 52840, 0xffffffff, 1, fwid,
                               binascii.crc_hqx(image, 0xffff))
            if (set(manifest) != {"application", "dfu_version"}
                    or archive.read(app["bin_file"]) != image
                    or app["init_packet_data"]["softdevice_req"] != [fwid]
                    or archive.read(app["dat_file"]) != init):
                raise ValueError("unexpected package contents")
        dest = package.replace(args.build / package.name)
    print(hashlib.sha256(dest.read_bytes()).hexdigest(), dest)


if __name__ == "__main__":
    main()
