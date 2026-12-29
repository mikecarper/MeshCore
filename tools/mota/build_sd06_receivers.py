#!/usr/bin/env python3
"""Qualify LoRa repeaters using external storage where available and SD06 on internal boards."""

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
RECEIVERS = list(sd06.BOARDS)
TRACKERS = {"t1000_e": b"MCT1OTA1", "meshtracker_x1": b"MCX1OTA1"}
RAW_QSPI = {
    "lilygo_techo", "lilygo_techo_lite", "pca10056", "sensecap_solar_p1",
    "thinknode_m1", "thinknode_m6", "wio_tracker_l1", "xiao_nrf52840_ble",
}
ADAPTIVE = {
    "wiscore_rak3401_auto": "RAK_3401_repeater_unified_lora_ota",
    "wiscore_rak4631_auto": "RAK_4631_repeater_unified_lora_ota",
    "heltec_mesh_tower_v2_sdcard": "Heltec_tower_v2_sdcard_repeater_lora_ota_no_external_sensors",
}
REDUCED = {"heltec_t1", "heltec_t096", "heltec_t114", "t1000_e", "wiscore_rak3401_auto", "gat562"}


def storage_for(board, no_media=False):
    if board not in RECEIVERS:
        raise ValueError(f"no LoRa receiver for {board}")
    if no_media and board not in ADAPTIVE:
        raise ValueError("--no-media requires a RAK Auto or MeshTower board without optional storage")
    if board in TRACKERS:
        return "qspi-littlefs"
    if board in RAW_QSPI:
        return "qspi"
    if board in ADAPTIVE and not no_media:
        return "auto"
    return "sd06"


def base_env(board):
    if board == "lilygo_techo_lite":
        return "LilyGo_T-Echo-Lite_repeater_lora_ota"
    hw = sd06.BOARDS[board][1]
    suffix = "_lora_ota_no_external_sensors" if board in REDUCED else ""
    return hw + "_repeater" + suffix


def build_environment(env, board, storage, name):
    if storage == "sd06":
        return dict(env, MESHCORE_NRF52_INTERNAL_BOOTLOADER_UPDATE="1")
    if storage != "auto" or board == "heltec_mesh_tower_v2_sdcard":
        return env
    # Keep both the RAM and portable flash budgets of the Full sensor recipe.
    # The RAK3401 PIO defaults otherwise also define a four-block pipeline.
    flags, unflags = subprocess.check_output(["bash", "-ec", r"""
        source ./build.sh
        PIO_ENV_PLATFORM_BY_NAME[$1]=NRF52_PLATFORM
        NRF52_OTA_SENSOR_PROFILE=full
        append_platformio_build_unflags "-DOTA_FETCH_PIPELINE=4"
        apply_nrf52_size_profile "$1"
        apply_rak_full_size_profile "$1"
        printf '%s\0%s' "$PLATFORMIO_BUILD_FLAGS" "$PLATFORMIO_BUILD_UNFLAGS"
    """, "receiver", name], cwd=ROOT, env=env, text=True).split("\0")
    return dict(env, PLATFORMIO_BUILD_FLAGS=flags, PLATFORMIO_BUILD_UNFLAGS=unflags)


def receiver_config(board, config, no_media=False):
    """Keep variant pins, libraries, source filters and pre/post build checks."""
    storage = storage_for(board, no_media)
    if storage == "auto":
        return ADAPTIVE[board], ""
    base = base_env(board)
    if storage != "sd06":
        return base, ""
    if board == "wiscore_rak4631_auto":
        return "RAK_4631_repeater_sd06", ""
    target, hw, pages = sd06.BOARDS[board]
    env = hw + "_repeater_sd06"
    flags = dict(config["env:" + base])["build_flags"]
    common = dict(config["sd06_receiver"])["build_flags"].strip().splitlines()
    replace = {f.split("=", 1)[0] for f in common}
    replace.update(("-D OTA_LOCAL_TARGET_NAME", "-D OTA_LOCAL_TARGET_ID", "-D MOTA_TARGET_ID"))
    if board in ("heltec_t096", "heltec_t1"):
        replace.add("-D ST7735_BUFFER_COLOR_DEPTH")
        common.append("-D ST7735_BUFFER_COLOR_DEPTH=4")
    if any(f.startswith(("-D OTA_QSPI_", "-D OTA_SD_STORE")) for f in flags):
        raise ValueError(f"{board} cannot overlay SD06 on an external storage profile")
    flags = [f for f in flags if f.split("=", 1)[0] not in replace]
    flags.extend(f for f in common if not f.startswith("-D MOTA_PREAPP_PAGES="))
    flags.extend([f"-D MOTA_PREAPP_PAGES={pages}", f"-D MOTA_TARGET_ID=0x{target:08X}",
                  f"-D OTA_LOCAL_TARGET_ID=0x{target:08X}"])
    version = {37: 6, 38: 7}[pages]
    section = [f"[env:{env}]", f"extends = env:{base}",
               f"board_build.ldscript = boards/nrf52840_s140_v{version}.ld",
               f"board_upload.maximum_size = {0xED000 - (pages + 1) * 4096}", "build_flags ="]
    return env, "\n".join(section + ["  " + f for f in flags]) + "\n"


def verify(board, path, no_media=False):
    storage = storage_for(board, no_media)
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
    end = ml.NRF52_APP_END
    if storage == "sd06":
        flags = ml.NRF52_LAYOUT_FLAG_HYBRID_RAM
        limit = sd06.app_limit(pages)
        if b"MCRFPK06" not in body or not body[:-ml.NRF52_LAYOUT_LEN].endswith(sd06.REMOVAL):
            raise ValueError(f"{board} missing SD06 pack or removal marker")
    else:
        name = ADAPTIVE[board] if storage == "auto" else base_env(board)
        target = ml.target_id_for_env(name)
        if b"MCRFPK06" in body or body[:-ml.NRF52_LAYOUT_LEN].endswith(sd06.REMOVAL):
            raise ValueError(f"{board} external receiver contains SD06 markers")
        if storage == "qspi":
            flags = ml.NRF52_LAYOUT_FLAG_QSPI
            if board != "pca10056":
                end = ml.NRF52_BOOT_SCRATCH_START
                flags |= ml.NRF52_LAYOUT_FLAG_BOOTLOADER_SCRATCH
        elif board == "heltec_mesh_tower_v2_sdcard":
            flags = ml.NRF52_LAYOUT_FLAG_SD
        else:
            flags = ml.NRF52_LAYOUT_FLAG_AUTO_STORE | ml.NRF52_LAYOUT_FLAG_HYBRID_RAM
            if board in TRACKERS and (TRACKERS[board] not in body or b"/.meshcore-update.mota" not in body):
                raise ValueError(f"{board} missing tracker LittleFS staging marker or file")
        # Receivers with internal fallback must also fit the portable app
        # window checked by scripts/check_nrf52_uf2.py, including the EndF.
        limit = (end if storage == "qspi" else ml.NRF52_EXTRAFS_START) - start
    layout = ml.Nrf52Layout(start, end, ml.NRF52_APP_END, flags)
    if (not identity or (identity.target_id, identity.hw_id) != (target, hw)
            or ml.parse_nrf52_layout(image) != layout or len(image) > limit):
        raise ValueError(f"{board} wrong {storage} identity, layout or application size")
    firmware = IntelHex(str(path / "firmware.hex"))
    if firmware.segments() != [(start, start + len(image))] or firmware.tobinstr() != image:
        raise ValueError(f"{board} application HEX does not match the DFU ZIP")
    return dict(board=board, storage=storage, bytes=len(image), body_hash=digest.hex(), target=hex(target), hardware=hw,
                pages=pages, ram_free=memory["available_internal_bytes"] - memory["required_heap_bytes"],
                flash_free=limit - len(image))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("boards", nargs="*", help="OTAFIX board names (default all configured receivers)")
    parser.add_argument("--no-media", action="store_true",
                        help="build internal SD06 for named RAK Auto or MeshTower boards with no add-on storage")
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("-j", "--jobs", type=int, default=4)
    args = parser.parse_args()
    boards = args.boards or RECEIVERS
    try:
        choices = {b: storage_for(b, args.no_media) for b in boards}
    except ValueError as exc:
        parser.error(str(exc))
    print("LoRa repeater qualification only. Switching from Companion can overwrite "
          "internal ExtraFS contacts and channels. Export and verify backups first.", file=sys.stderr)
    env = dict(os.environ)
    # Ordinary profiles select the appropriate linker through their own inventory.
    env.pop("MESHCORE_NRF52_INTERNAL_BOOTLOADER_UPDATE", None)
    config = dict(json.loads(subprocess.check_output(["pio", "project", "config", "--json-output"],
                                                     cwd=ROOT, env=env)))
    for board, storage in choices.items():
        name, extra = receiver_config(board, config, args.no_media)
        print(f"{board}: {storage} ({name})", flush=True)
        output = args.output / board
        output.mkdir(parents=True, exist_ok=True)
        internal = storage == "sd06"
        if (output / ("receiver.json" if internal else "sd06.json")).exists():
            parser.error(f"{output} contains a different receiver profile, choose a fresh --output directory")
        build_env = build_environment(env, board, storage, name)
        with tempfile.TemporaryDirectory() as temp:
            command = ["pio", "run", "-j", str(args.jobs), "-e", name]
            if extra:
                ini = Path(temp) / "platformio.ini"
                ini.write_text((ROOT / "platformio.ini").read_text() + "\n" + extra)
                command.extend(["--project-conf", str(ini)])
            subprocess.run(command, check=True, cwd=ROOT, env=build_env)
        build = ROOT / env.get("PLATFORMIO_BUILD_DIR", ".pio/build") / name
        report = verify(board, build, args.no_media)
        report["environment"] = name
        for ext in ("zip", "elf", "hex", "memory.json"):
            shutil.copyfile(build / ("firmware." + ext), output / ("firmware." + ext))
        (output / ("sd06.json" if internal else "receiver.json")).write_text(json.dumps(report, indent=2) + "\n")
        print(json.dumps(report), flush=True)


if __name__ == "__main__":
    main()
