"""Build or verify one local, matched Zephyr recovery set. Never flashes a device."""

import argparse
import binascii
from hashlib import sha256
import json
import os
from pathlib import Path
import re
import shutil
import struct
import subprocess
import sys
import zipfile

import pins
import secure_client


HERE = Path(__file__).resolve().parent
DEFAULT_LOADER = HERE.parents[3] / "Adafruit_nRF52_Bootloader_OTAFIX"
MARKER = b"MCZBL001MCZDFU01"
MODELS = {"rak3401": ("wiscore_rak3401_auto", 0x239A0029),
          "t096": ("heltec_t096", 0x239A0071),
          "gat562_30s": ("gat562", 0x239A0029),
          "tower_v2": ("heltec_mesh_tower_v2_sdcard", 0x239A0071)}
SECURE = ("app", "restore", "04")


def legacy(path, kind, image):
    """Check the Legacy transport envelope, its exact payload and CRC16."""
    with zipfile.ZipFile(path) as archive:
        manifest = json.loads(archive.read("manifest.json"))["manifest"]
        pins.check(set(manifest) == {kind, "dfu_version"} and manifest["dfu_version"] == 0.5,
                   f"{path.name}: unexpected Legacy DFU type")
        item = manifest[kind]
        names = [item["bin_file"], item["dat_file"], "manifest.json"]
        pins.check(sorted(archive.namelist()) == sorted(names) and
                   archive.read(names[0]) == image, f"{path.name}: wrong payload")
        crc = binascii.crc_hqx(image, 0xffff)
        expected = struct.pack("<HHIHHH", 0x52, 52840, 0xffffffff, 1, 0xfffe, crc)
        metadata = {"device_type": 0x52, "device_revision": 52840, "application_version": 0xffffffff,
                    "firmware_crc16": crc, "softdevice_req": [0xfffe]}
        pins.check(archive.read(names[1]) == expected and item["init_packet_data"] == metadata,
                   f"{path.name}: bad init data")


def verify_images(board, root):
    """Follow every pin from the loader down to the transported bytes."""
    app, restore, install, receiver, first, successor = (
        (root / f"{name}.bin").read_bytes()
        for name in ("app", "restore", "install", "receiver", "03", "04"))
    pins.vectors(app, 0x26000, 0x20008000)
    pins.check(f"mesh_{board}\0".encode() in app and b"v1.19-zephyr-dev" in app and
               MARKER in app and b"Native trial stage=" not in app and
               len(app) <= secure_client.LIMIT - secure_client.BASE and len(app) % 4 == 0,
               "wrong native Companion board, build or layout")
    sd = restore[pins.PAGE:]
    pins.check(sha256(sd).hexdigest() == pins.S140 and restore == pins.bridge(sd, board, "stock"),
               "wrong S140 restore bridge")
    pins.vectors(receiver, 0x1000, 0x20008000)
    padded = receiver + b"\xff" * (-len(receiver) % pins.PAGE)
    pages = len(padded) // pins.PAGE
    pins.check(0 < pages <= 37 and install == pins.bridge(padded, board, "zephyr"),
               "wrong receiver bridge")
    pins.check(f"MC-Z-{board}\0".encode() in receiver and
               all(sha256(data).digest() in receiver for data in (app, restore)),
               "receiver was built for a different application, board or restore image")

    descriptor = MARKER + bytes([pages]) + bytes(31) + sha256(padded).digest() + sha256(app).digest()
    for number, image, next_pin in ((3, first, sha256(successor).digest()), (4, successor, bytes(32))):
        version = secure_client.loader_version(image)
        pins.check(version == 0x02041700 + number and
                   struct.unpack_from("<I", image, -56)[0] == MODELS[board][1] and
                   image[-52:-36] == pins.BOARDS[board][1].encode().ljust(16, b"\0"),
                   f"wrong loader board or version for preview.{number}")
        pins.vectors(image, secure_client.LOADER)
        pins.check(image.count(MARKER) == 1 and descriptor + next_pin in image and
                   all(sha256(data).digest() in image for data in (install, restore)),
                   f"preview.{number} does not match the recovery set")
    return pages


def verify(board, root):
    pages = verify_images(board, root)
    kit = root / "kit"
    for name in ("l3", "inst", *SECURE):
        stem = {"l3": "03", "inst": "install"}.get(name, name)
        package = kit / f"{board}-{name}.zip"
        expected = sha256(package.read_bytes()).hexdigest() + "  " + package.name
        pins.check(package.with_suffix(".sha").read_text().strip() == expected,
                   f"wrong ZIP digest for {package.name}")
        image = (root / f"{stem}.bin").read_bytes()
        if name in SECURE:
            digest = package.with_suffix(".raw").read_text().strip()
            payload, _ = secure_client.read_package(package, digest, bootloader=name == "04")
            pins.check(payload == image, f"wrong image in {package.name}")
        else:
            legacy(package, "bootloader" if name == "l3" else "application", image)
    print(f"PASS {board}: both 40 KiB loaders, {pages} receiver pages, "
          f"{(37-pages)*4} KiB below the app outside the receiver, five verified ZIPs in {kit}")


def package(board, root, nrfutil):
    verify_images(board, root)
    kit = root / "kit"
    kit.mkdir()
    shutil.copyfile(root / "03.zip", kit / f"{board}-l3.zip")
    subprocess.run([nrfutil, "dfu", "genpkg", "--dev-type", "0x0052", "--dev-revision", "52840",
                    "--application", root / "install.bin", kit / f"{board}-inst.zip"], check=True)
    for name in SECURE:
        source = root / f"{name}.bin"
        digest = sha256(source.read_bytes()).hexdigest()
        archive = kit / f"{board}-{name}.zip"
        secure_client.pack(source, archive, digest, bootloader=name == "04")
        archive.with_suffix(".raw").write_text(digest + "\n")
    for archive in kit.glob("*.zip"):
        digest = sha256(archive.read_bytes()).hexdigest()
        archive.with_suffix(".sha").write_text(f"{digest}  {archive.name}\n")
    verify(board, root)


def zephyr(args, source, *options):
    out = args.out / ("build-" + source.name)
    modules = args.zephyr_base.parent / "modules"
    paths = [modules / "hal/cmsis_6", modules / "hal/nordic"]
    if source.name == "native":
        paths.append(modules / "crypto/mbedtls")
    subprocess.run([args.cmake, "-GNinja", "-S", source, "-B", out,
                    f"-DUSER_CACHE_DIR={args.out / 'cache'}",
                    f"-DBOARD=mesh_{args.board}/nrf52840",
                    "-DZEPHYR_MODULES=" + ";".join(map(str, paths)), *options], check=True)
    subprocess.run([args.cmake, "--build", out, "--parallel", str(args.jobs)], check=True)
    return (out / "zephyr/zephyr.bin").read_bytes()


def loader(args, receiver, channel, successor=None):
    pins.finish(args.out, args.board, receiver, successor)
    return compile_loader(args, channel)


def compile_loader(args, channel):
    from intelhex import IntelHex

    root = args.out
    directory = root / f"build-loader-{channel}"
    # The loader Makefile expands these paths in unquoted recipe arguments.
    for path in (root, args.nrfutil, sys.executable):
        pins.check(re.fullmatch(r"[A-Za-z0-9_./+-]+", str(path)), f"unsupported Make path {path}")
    subprocess.run([args.make, f"-j{args.jobs}", f"BOARD={MODELS[args.board][0]}",
                    f"PYTHON={sys.executable}", f"NRFUTIL={args.nrfutil}", f"BUILD={directory}",
                    "MOTA_BOOTLOADER_TEST_BUILD=1", "MOTA_GP37_FIELD=1", "MOTA_PREAPP_PAGES=37",
                    f"MOTA_BOOTLOADER_VERSION_TEST_OVERRIDE=0x020417{int(channel):02x}",
                    f"MOTA_RESIDENT_CONFIG={root / 'resident.h'}", "all"],
                   cwd=args.otafix, check=True)
    for pattern, extension in (("*-bl.zip", "zip"), ("*_mbr.hex", "hex"), ("*_mbr.uf2", "uf2")):
        artifact, = directory.glob(pattern)
        shutil.copyfile(artifact, root / f"{channel}.{extension}")
    shutil.copyfile(root / "resident.h", root / f"{channel}.h")
    image = IntelHex(str(root / f"{channel}.hex")).tobinstr(start=0xf4000, end=0xfdfff)
    legacy(root / f"{channel}.zip", "bootloader", image)
    (root / f"{channel}.bin").write_bytes(image)
    return image


def build(args):
    from intelhex import IntelHex

    pins.check(args.zephyr_base and (args.zephyr_base / "west.yml").is_file(),
               "supply --zephyr-base or set ZEPHYR_BASE")
    os.environ.update(ZEPHYR_BASE=str(args.zephyr_base), PYTHONDONTWRITEBYTECODE="1")
    if args.gnuarmemb:
        os.environ.update(ZEPHYR_TOOLCHAIN_VARIANT="gnuarmemb",
                          GNUARMEMB_TOOLCHAIN_PATH=str(args.gnuarmemb),
                          PATH=str(args.gnuarmemb / "bin") + os.pathsep + os.environ["PATH"])
    sd_path = args.softdevice or args.otafix / "lib/softdevice/s140_nrf52_6.1.1/s140_nrf52_6.1.1_softdevice.hex"
    sd = IntelHex(str(sd_path)).tobinstr(start=0x1000, end=0x25fff)
    args.out.mkdir(parents=True, exist_ok=False)
    options = ["-DMESH_NATIVE_TRIAL=OFF"]
    if args.ada_root:
        options.append(f"-DADA_ROOT={args.ada_root}")
    if args.deps:
        options.append(f"-DDEPS={args.deps}")
    app = args.app.read_bytes() if args.app else zephyr(args, HERE.parent / "native", *options)
    if args.public_key:
        import signed_set

        signed_set.validate(args.out, args.board, app, "app")
        (args.out / "app.bin").write_bytes(app)
        signed_set.prepare(args.out, args.board, sd, args.public_key.read_bytes())
        receiver = zephyr(args, HERE, f"-DOTAFIX={args.otafix}", f"-DPINS={args.out}", "-DZDFU_SIGNED=ON")
        (args.out / "receiver.bin").write_bytes(receiver)
        signed_set.finish(args.out, args.board, receiver)
        compile_loader(args, "05")
        signed_set.bootstrap(args.out, args.board, args.nrfutil)
        print("Bootstrap built. Sign and verify the return capsule and app before using it.")
        return
    pins.check(MARKER in app, "native application predates independent recovery")
    pins.prepare(args.out, args.board, app, sd)
    receiver = zephyr(args, HERE, f"-DOTAFIX={args.otafix}", f"-DPINS={args.out}")
    (args.out / "receiver.bin").write_bytes(receiver)
    # Only one pinned successor. Its bytes must be final before compiling preview.3.
    successor = loader(args, receiver, "04")
    loader(args, receiver, "03", successor)
    package(args.board, args.out, args.nrfutil)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    sub = parser.add_subparsers(dest="action", required=True)
    run = sub.add_parser("build", help="compile a matched set into a new directory")
    check = sub.add_parser("verify", help="read-only verification of a completed build")
    for command in (run, check):
        command.add_argument("board", choices=MODELS)
        command.add_argument("out", type=lambda p: Path(p).resolve())
    run.add_argument("--otafix", type=Path, default=Path(os.environ.get("OTAFIX", DEFAULT_LOADER)))
    run.add_argument("--zephyr-base", type=Path, default=os.environ.get("ZEPHYR_BASE"))
    run.add_argument("--gnuarmemb", type=Path, help="Arm GNU toolchain root")
    run.add_argument("--softdevice", type=Path, help="stock S140 6.1.1 HEX")
    run.add_argument("--public-key", type=Path, help="build MCZDFU02 with this P-256 public PEM")
    run.add_argument("--app", type=Path, help="already built native Companion dev BIN")
    run.add_argument("--ada-root", type=Path)
    run.add_argument("--deps", type=Path)
    run.add_argument("--nrfutil", default="adafruit-nrfutil")
    run.add_argument("--cmake", default="cmake")
    run.add_argument("--make", default="make")
    run.add_argument("--jobs", type=int, default=4)
    args = parser.parse_args()
    if args.action == "verify":
        if (args.out / "verify.pem").is_file():
            import signed_set
            signed_set.verify_kit(args.out, args.board)
        else:
            verify(args.board, args.out)
        return
    if args.jobs < 1:
        parser.error("use at least one build job")
    for key, value in vars(args).items():
        if isinstance(value, Path):
            setattr(args, key, value.resolve())
    args.nrfutil = shutil.which(args.nrfutil)
    if not args.nrfutil:
        parser.error("provide --nrfutil or install adafruit-nrfutil")
    args.nrfutil = os.path.abspath(args.nrfutil)
    build(args)


if __name__ == "__main__":
    main()
