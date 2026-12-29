#!/usr/bin/env python3
"""Build and check internal SD06 repeaters without changing ordinary OTA profiles."""

import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import zipfile

from intelhex import IntelHex

import motalib as ml
import sd06


ROOT = Path(__file__).resolve().parents[2]
DEDICATED = {
    "wiscore_rak4631_auto": "RAK_4631_repeater_sd06",
    "lilygo_techo_lite": "LilyGo_T-Echo-Lite_repeater_sd06",
}
REDUCED = {"heltec_t1", "heltec_t096", "heltec_t114", "t1000_e", "wiscore_rak3401_auto", "gat562"}
# The Nordic DK has no built-in LoRa radio or matching MeshCore variant.
RECEIVERS = [board for board in sd06.BOARDS if board != "pca10056"]


def base_env(board):
    hw = sd06.BOARDS[board][1]
    suffix = "_lora_ota_no_external_sensors" if board in REDUCED else ""
    return DEDICATED.get(board, hw + "_repeater" + suffix)


def receiver_config(board, config):
    """Keep variant pins, libraries, source filters and pre/post build checks."""
    base = base_env(board)
    if board in DEDICATED:
        return base, ""
    target, hw, pages = sd06.BOARDS[board]
    env = hw + "_repeater_sd06"
    flags = dict(config["env:" + base])["build_flags"]
    common = dict(config["sd06_receiver"])["build_flags"].strip().splitlines()
    replace = {f.split("=", 1)[0] for f in common}
    replace.update(("-D OTA_LOCAL_TARGET_NAME", "-D OTA_LOCAL_TARGET_ID", "-D MOTA_TARGET_ID"))
    if board in ("heltec_t096", "heltec_t1"):
        replace.add("-D ST7735_BUFFER_COLOR_DEPTH")
        common.append("-D ST7735_BUFFER_COLOR_DEPTH=4")
    flags = [f for f in flags if f.split("=", 1)[0] not in replace and not f.startswith("-D OTA_QSPI_")]
    flags.extend(f for f in common if not f.startswith("-D MOTA_PREAPP_PAGES="))
    flags.extend([f"-D MOTA_PREAPP_PAGES={pages}", f"-D MOTA_TARGET_ID=0x{target:08X}",
                  f"-D OTA_LOCAL_TARGET_ID=0x{target:08X}"])
    version = {37: 6, 38: 7}[pages]
    section = [f"[env:{env}]", f"extends = env:{base}",
               f"board_build.ldscript = boards/nrf52840_s140_v{version}.ld",
               f"board_upload.maximum_size = {0xED000 - (pages + 1) * 4096}", "build_flags ="]
    return env, "\n".join(section + ["  " + f for f in flags]) + "\n"


def verify(board, path):
    target, hw, pages = sd06.BOARDS[board]
    memory = json.loads((path / "firmware.memory.json").read_text())
    elf_hash = hashlib.sha256((path / "firmware.elf").read_bytes()).hexdigest()
    if not memory["passed"] or memory["elf_sha256"] != elf_hash:
        raise ValueError(f"{board} missing matching RAM check")
    with zipfile.ZipFile(path / "firmware.zip") as package:
        manifest = json.loads(package.read("manifest.json"))["manifest"]
        if set(manifest) - {"dfu_version"} != {"application"}:
            raise ValueError(f"{board} expected an application-only ZIP")
        image = package.read(manifest["application"]["bin_file"])
    body, digest = ml.parse_endf(image)
    identity = ml.parse_endf_ident(image)
    start = (pages + 1) * 4096
    layout = ml.Nrf52Layout(start, 0xED000, 0xED000, ml.NRF52_LAYOUT_FLAG_HYBRID_RAM)
    if ((identity.target_id, identity.hw_id) != (target, hw) or ml.parse_nrf52_layout(image) != layout
            or b"MCRFPK06" not in body or not body[:-ml.NRF52_LAYOUT_LEN].endswith(sd06.REMOVAL)
            or len(image) > sd06.app_limit(pages)):
        raise ValueError(f"{board} wrong SD06 identity, layout, removal marker or application size")
    firmware = IntelHex(str(path / "firmware.hex"))
    if firmware.segments() != [(start, start + len(image))] or firmware.tobinstr() != image:
        raise ValueError(f"{board} application HEX does not match the DFU ZIP")
    return dict(board=board, bytes=len(image), body_hash=digest.hex(), target=hex(target), hardware=hw,
                pages=pages, ram_free=memory["available_internal_bytes"] - memory["required_heap_bytes"],
                flash_free=sd06.app_limit(pages) - len(image))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("boards", nargs="*", help="OTAFIX board names (default all configured receivers)")
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("-j", "--jobs", type=int, default=4)
    args = parser.parse_args()
    boards = args.boards or RECEIVERS
    for board in boards:
        if board not in RECEIVERS:
            parser.error(f"no SD06 radio profile for {board}")
    print("SD06 repeater qualification only. Switching from Companion can overwrite "
          "internal ExtraFS contacts and channels. Export and verify backups first.", file=sys.stderr)
    env = dict(os.environ, MESHCORE_NRF52_INTERNAL_BOOTLOADER_UPDATE="1")
    config = dict(json.loads(subprocess.check_output(["pio", "project", "config", "--json-output"],
                                                     cwd=ROOT, env=env)))
    for board in boards:
        name, extra = receiver_config(board, config)
        output = args.output / board
        output.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory() as temp:
            ini = Path(temp) / "platformio.ini"
            ini.write_text((ROOT / "platformio.ini").read_text() + "\n" + extra)
            subprocess.run(["pio", "run", "--project-conf", str(ini), "-j", str(args.jobs), "-e", name],
                           check=True, cwd=ROOT, env=env)
        build = ROOT / ".pio/build" / name
        report = verify(board, build)
        for ext in ("zip", "elf", "hex", "memory.json"):
            shutil.copyfile(build / ("firmware." + ext), output / ("firmware." + ext))
        (output / "sd06.json").write_text(json.dumps(report, indent=2) + "\n")
        print(json.dumps(report), flush=True)


if __name__ == "__main__":
    main()
