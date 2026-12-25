"""Opt in to Nordic S113 7.2.0 for a matched nRF52840 OTAFIX bench board."""

import binascii
import json
import os
from pathlib import Path
import re
import struct
import zipfile


APP_BASE = 0x1C000
FWID = 0x0102


def verify_application(package, start, image, limit):
    if start != APP_BASE or not 8 <= len(image) <= limit:
        raise ValueError("Wrong S113 application address or size")
    sp, reset = struct.unpack_from("<II", image)
    if not (0x20000000 < sp <= 0x20040000 and sp % 8 == 0 and
            reset & 1 and start < reset < start + len(image)):
        raise ValueError("Invalid S113 application vectors")
    with zipfile.ZipFile(package) as z:
        app = json.loads(z.read("manifest.json"))["manifest"]["application"]
        dat = z.read(app["dat_file"])
        if (app["init_packet_data"]["softdevice_req"] != [FWID] or
                len(dat) != 14 or struct.unpack_from("<HHH", dat, 8) !=
                (1, FWID, binascii.crc_hqx(image, 0xffff)) or
                z.read(app["bin_file"]) != image):
            raise ValueError("S113 Legacy DFU requires matching image, CRC and FWID 0x0102")


def check_package(source, target, env):
    from intelhex import IntelHex
    path = Path(target[0].get_abspath())
    hex_file = IntelHex(str(path.with_suffix(".hex")))
    verify_application(path, hex_file.minaddr(), hex_file.tobinstr(),
                       int(env.BoardConfig().get("upload.maximum_size")))
    print("S113 application: verified 0x1C000 vectors, HEX and Legacy DFU package")


def peripheral_source(name, source):
    # Apply after the CCCD and pairing fixes. Require the pinned Bluefruit
    # source to match so an SDK change cannot silently drop a peripheral path.
    def edit(pattern, replacement="", count=1):
        nonlocal source
        source, changed = re.subn(pattern, replacement, source, flags=re.MULTILINE)
        if changed != count:
            raise ValueError(f"Unexpected {name} in S113 peripheral build: {pattern}")

    if name == "bluefruit.cpp":
        edit(r"^  _central_count = central_count;", "  if (central_count) return false;\n  _central_count = 0;")
        edit(r"^  blecfg\.gap_cfg\.role_count_cfg\.central_.*\n", count=2)
        edit(r"^  blecfg\.gap_cfg\.role_count_cfg\.periph_role_count  = _prph_count;",
             "  blecfg.gap_cfg.role_count_cfg.adv_set_count = 1;\n"
             "  blecfg.gap_cfg.role_count_cfg.periph_role_count = _prph_count;")
        edit(r"^  if \(_central_count\)  Central\.begin\(\);\n")
        edit(r"^        if \( Central\._(?:dis)?connect_cb \).*\n", count=2)
        edit(r"^  Scanner\._eventHandler\(evt\);\n")
        edit(r"^  // Central Event Handler.*\n  if .*BLE_GAP_ROLE_CENTRAL.*\n  \{\n    Central\._eventHandler\(evt\);\n  \}\n")
        edit(r'^  if \( _central_count \)\n  \{\n    logger.printf\(title_fmt, "Central Paired Devices"\);\n    logger.println\(\);\n    bond_print_list\(BLE_GAP_ROLE_CENTRAL\);\n  \}\n')
    elif name == "debug.cpp":
        edit(r"^    \{ \.key = BLE_GAP_EVT_(?:ADV_REPORT|CONN_PARAM_UPDATE_REQUEST|QOS_CHANNEL_SURVEY_REPORT) .*\n", count=3)
    elif name == "BLEAdvertising.cpp":
        edit(r"^    case BLE_GAP_ADV_TYPE_EXTENDED_.*:\n", count=3)
    elif name == "BLESecurity.cpp":
        # Only BLECentral calls _encrypt. Peripheral bonding is still handled
        # through SEC_INFO_REQUEST and sd_ble_gap_sec_info_reply.
        edit(r"^bool BLESecurity::_encrypt\(.*\n\{\n[^}]*sd_ble_gap_encrypt[^}]*\}\n")
    else:
        raise ValueError(f"Unexpected S113 source: {name}")
    return source


def build_peripheral(build_env, node):
    src = Path(node.srcnode().get_abspath())
    if src.name in ("BLECentral.cpp", "BLEScanner.cpp"):
        return None
    patched = peripheral_source(src.name, src.read_text())
    dest = Path(build_env.subst("$BUILD_DIR")) / "s113-peripheral" / src.name
    dest.parent.mkdir(parents=True, exist_ok=True)
    if not dest.exists() or dest.read_text() != patched:
        dest.write_text(patched)
    return build_env.File(str(dest))


def linker_text(source):
    # Preserve each board's RAM, ExtraFS, OTA and retained-memory regions.
    pattern = r"(FLASH\s*\(rx\)\s*:\s*ORIGIN\s*=\s*)(0x2[67]000)(,\s*LENGTH\s*=\s*(0x[0-9a-fA-F]+)\s*-\s*)\2\b"
    matches = list(re.finditer(pattern, source))
    if len(matches) != 1 or int(matches[0][4], 16) not in (0xd4000, 0xe0000, 0xed000):
        raise ValueError("S113 requires a known nRF52840 flash layout")
    old = int(matches[0][2], 16)
    return re.sub(pattern, r"\g<1>0x1c000\g<3>0x1c000", source), old


def configure(env):
    profile = os.getenv("MESHCORE_NRF52_SOFTDEVICE", "s140").lower()
    if profile == "s140":
        return
    board = env.BoardConfig()
    if profile != "s113" or board.get("build.mcu") != "nrf52840":
        raise ValueError("Select s140 or use s113 with an nRF52840 board")
    if (os.getenv("MESHCORE_NRF52_EMBED_BOOTLOADER") or os.getenv("MESHCORE_NRF52_INSTALLER_APP") == "1"
            or os.getenv("MESHCORE_NRF52_LEGACY_FLASH_OTA") == "1"):
        raise ValueError("S140 installers and legacy OTA profiles cannot be used with S113")
    root = Path(os.environ["MESHCORE_S113_DIR"]).resolve()
    include = root / "s113_nrf52_7.2.0_API/include"
    if not (include / "nrf_sdm.h").is_file() or not (include / "nrf52/nrf_mbr.h").is_file():
        raise ValueError("MESHCORE_S113_DIR must contain the Nordic S113 7.2.0 headers")
    original = Path(board.get("build.ldscript", "") or board.get("build.arduino.ldscript", ""))
    if not original.is_absolute():
        original = Path(env["PROJECT_DIR"]) / "boards" / original.name
    content, base = linker_text(original.read_text())
    linker = Path(env.subst("$BUILD_DIR")) / "nrf52840_s113.ld"
    linker.parent.mkdir(parents=True, exist_ok=True)
    if not linker.exists() or linker.read_text() != content:
        linker.write_text(content)
    board.update("build.ldscript", str(linker))
    board.update("build.softdevice.sd_name", "s113")
    board.update("build.softdevice.sd_version", "7.2.0")
    board.update("build.softdevice.sd_flags", "-DS113")
    board.update("build.softdevice.sd_fwid", f"0x{FWID:04x}")
    board.update("upload.offset_address", hex(APP_BASE))
    board.update("upload.maximum_size", int(board.get("upload.maximum_size")) + base - APP_BASE)
    # The project's lib/nrf52 supplies S140 headers. LDF puts those ahead
    # of CPPPATH even when the latter is prepended.
    env.GetProjectConfig().set("env:" + env["PIOENV"], "lib_ignore",
                               [*env.GetProjectOption("lib_ignore", []), "nrf52"])
    env.Prepend(CPPPATH=[str(include), str(include / "nrf52")])
    env.AddBuildMiddleware(build_peripheral, "*cores/nRF5/utility/debug.cpp")
    for name in ("bluefruit", "BLECentral", "BLEScanner", "BLESecurity", "BLEAdvertising"):
        env.AddBuildMiddleware(build_peripheral, f"*Bluefruit52Lib*{name}.cpp")
    if "WITH_BLE_BRIDGE" in str(env.get("BUILD_FLAGS")):
        print("S113: omitting the BLE advertising bridge (requires scanning)")
        env.Append(BUILD_UNFLAGS=["-D WITH_BLE_BRIDGE=1"])
    env.AppendUnique(CPPDEFINES=["S113", "MESH_NRF52_S113"])
    env.Replace(LDSCRIPT_PATH=str(linker))
    # Direct PIO users may share the default build directory with S140.
    # The wrapper always sets a dedicated s113 build root.
    if linker.parent.parent.name != "s113":
        env.Replace(PROGNAME="firmware-s113")
    env.AddPostAction("$BUILD_DIR/${PROGNAME}.zip", check_package)


if "Import" in globals():
    Import("env")
    configure(env)
