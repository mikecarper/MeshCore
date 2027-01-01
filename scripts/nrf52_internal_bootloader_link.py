"""Enable shared-slot internal bootloader update support on qualified nRF52840 targets.

The bootloader package uses the ordinary bottom-aligned internal OTA store
below 0xED000. Qualified internal-only targets also use a dedicated linker that
reserves the top 64 KiB of SRAM for hybrid flash-prefix/RAM-suffix staging.
This pre-script binds these features to the exact release inventory and fails
closed if a target does not use the normal S140 v6/v7 1 MiB application layout.
"""

Import("env")

import importlib.util
import os
import sys
from pathlib import Path


inventory_path = Path(env["PROJECT_DIR"]) / "tools/mota/nrf52_internal_bootloader_targets.txt"
sys.path.insert(0, str(inventory_path.parent))
try:
    import sd06
finally:
    sys.path.pop(0)
try:
    direct_targets = {
        line.strip()
        for line in inventory_path.read_text(encoding="utf-8").splitlines()
        if line.strip() and not line.lstrip().startswith("#")
    }
except OSError as exc:
    raise RuntimeError(f"cannot read nRF52 internal-bootloader inventory: {exc}")

requested = (
    os.environ.get("MESHCORE_NRF52_INTERNAL_BOOTLOADER_UPDATE") == "1"
    or env["PIOENV"] in direct_targets
)

def effective_defines():
    policy_path = Path(env["PROJECT_DIR"]) / "scripts/nrf52_flash_trim.py"
    spec = importlib.util.spec_from_file_location("nrf52_link_flags", policy_path)
    policy = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(policy)
    return policy.flag_defines(env.get("BUILD_FLAGS", ()), env.get("CPPDEFINES", ()))


# The X1 Full release uses the USB Companion recipe with both transports and
# external QSPI storage. Keep its application within the legacy 0xD4000 limit:
# OTAFIX uses that limit when it cannot verify an expanded storage layout.
if env["PIOENV"] == "MeshTracker_X1_companion_radio_usb":
    flags = effective_defines()
    if flags.get("MOTA_X1_LFS_SLOTS") == "1":
        board = env.BoardConfig()
        required = ("COMPANION_RADIO_FULL", "QSPIFLASH", "MOTA_MANUAL_COMPANION_SLOTS")
        if (requested or env.get("BOARD") != "seeed-mesh-tracker-x1"
                or board.get("build.mcu") != "nrf52840"
                or any(flags.get(flag) != "1" for flag in required)
                or Path(board.get("build.ldscript", "")).name != "nrf52840_s140_v7_extrafs.ld"):
            raise RuntimeError("X1 slots require the Full Companion with its external QSPI filesystem")
        linker = Path(env["PROJECT_DIR"]) / "boards/nrf52840_s140_v7.ld"
        board.update("build.ldscript", str(linker))
        board.update("upload.maximum_size", 0xD4000 - 0x27000)
        env.Replace(LDSCRIPT_PATH=str(linker))
        print("X1 Full Companion: external QSPI filesystem; portable application upload limit 0xD4000")

# A field node on OTAFIX2.4 cannot receive a hybrid flash/RAM handoff or
# replace its own bootloader. Keep its ordinary application OTA path and
# linker when explicitly building a legacy-compatible destination image.
legacy_flash = os.environ.get("MESHCORE_NRF52_LEGACY_FLASH_OTA")
if os.environ.get("MESHCORE_NRF52_LEGACY_BOOTLOADER"):
    if os.environ.get("MESHCORE_NRF52_EMBED_BOOTLOADER") != "2.4.12":
        raise RuntimeError("legacy bootloader input requires the embedded 2.4.12 variant")
    if legacy_flash not in (None, "1"):
        raise RuntimeError("legacy bootloader delivery cannot use retained-RAM staging")
    legacy_flash = "1"
    requested = True  # the resource hook separately verifies the exact RAK legacy profile
if legacy_flash not in (None, "0", "1"):
    raise RuntimeError("MESHCORE_NRF52_LEGACY_FLASH_OTA must be 0 or 1")
if legacy_flash == "1":
    if not requested:
        raise RuntimeError("legacy flash OTA requires a qualified internal nRF52 OTA target")


def enable_role_storage(suffix, *, tower=False):
    # Release aliases compile the base PIO environment. Match the logical
    # target ID supplied by build.sh, never the sensor feature set.
    flags = effective_defines()
    if (flags.get("MESH_GP37_STANDARD_PACK") or flags.get("OTA_SEEDER_ONLY")
            or os.getenv("MESHCORE_NRF52_SOFTDEVICE", "s140").lower() != "s140"
            or os.getenv("MESHCORE_NRF52_EMBED_BOOTLOADER") not in (None, "", "2.4.25", "2.4.26")
            or ((flags.get("OTA_SD_STORE") or flags.get("OTA_QSPI_STORE"))
                and not (flags.get("OTA_RAK_AUTO_STORE") or tower))):
        return
    if not flags.get("ENABLE_OTA") or not flags.get("OTA_FLASH_STORE"):
        return
    sys.path.insert(0, str(inventory_path.parent))
    try:
        from motalib import hardware_id_for_env
        roles = sd06.role_profiles()
    finally:
        sys.path.pop(0)
    expected = env["PIOENV"]
    if tower:
        expected = sd06.TOWER_BUILD_ROLES[expected]
    target = flags.get("MOTA_TARGET_ID")
    if target:
        target = int(target, 0)
    else:
        target = next((tid for tid, row in roles.items() if row[0] == expected), None)
    if target not in roles:
        if tower:
            raise RuntimeError("unknown MeshTower SD application identity")
        return
    logical, hardware, profile = roles[target]
    if tower and logical != expected:
        raise RuntimeError("unexpected MeshTower SD application identity")
    if hardware_id_for_env(env["PIOENV"]) != hardware:
        raise RuntimeError("SD06 target does not match the build hardware: " + logical)
    stack, _, pages = sd06.BOARDS[profile]
    if suffix != ("v7" if pages == 38 else "v6"):
        raise RuntimeError("SD06 stack does not match the application linker: " + logical)
    defs = [("MOTA_SD06_BOARD", "0x%08X" % stack), ("MOTA_PREAPP_PAGES", pages),
            ("MESH_NRF52_OPTIONAL_S140", 1), ("MESH_NRF52_RESIDENT_UPDATE", 1),
            ("MESH_GP37_LOCAL_PACK", 1), ("MESH_GP37_STANDARD_PACK", 1),
            ("MESH_GP37_BLE_RECOVERY", 1)]
    if not flags.get("MOTA_TARGET_ID"):
        defs.append(("MOTA_TARGET_ID", "0x%08X" % target))
    if not flags.get("MOTA_HW_ID"):
        defs.append(("MOTA_HW_ID", '\\"' + hardware + '\\"'))
    env.AppendUnique(CPPDEFINES=defs)
    env.AppendUnique(SRC_FILTER=["+<helpers/ota/OtaPreApp.c>"])
    print("SD06 role %s: application 0x%08X, recovery 0x%08X" % (logical, target, stack))
    return True


# The combined Tower loader accepts retained RAM for application deltas.
# Its separate privileged SD path must never grant internal loader updates.
if not requested and env["PIOENV"] in sd06.TOWER_BUILD_ROLES:
    flags = effective_defines()
    board = env.BoardConfig()
    if (not all(flags.get(key) for key in ("HELTEC_TOWER_V2_SDCARD", "OTA_TOWER_AUTO_STORE",
                                          "OTA_SD_STORE", "OTA_SD_BOOTLOADER_UPDATE"))
            or Path(str(board.get("build.ldscript", ""))).name != "nrf52840_s140_v6_sd_ota.ld"):
        raise RuntimeError("MeshTower requires its combined SD/internal profile")
    if enable_role_storage("v6", tower=True):
        linker = Path(env["PROJECT_DIR"]) / "boards/nrf52840_s140_v6_mota64.ld"
        env.AppendUnique(CPPDEFINES=["OTA_HYBRID_RAM_STORE", "OTA_SETTINGS_SPILL"])
        board.update("build.ldscript", str(linker))
        env.Replace(LDSCRIPT_PATH=str(linker))


if requested:
    if effective_defines().get("MESH_GP37_STANDARD_PACK") == "1":
        env.AppendUnique(SRC_FILTER=["+<helpers/ota/OtaPreApp.c>"])
    board = env.BoardConfig()
    # Most variants inherit the framework's top-level ``build.ldscript``.
    # A few otherwise ordinary Adafruit nRF52840 boards (notably Keepteen LT1)
    # declare it under ``build.arduino.ldscript`` instead.  Resolve both forms
    # before making the safety decision; an unknown map still fails closed.
    current = str(
        board.get("build.ldscript", "")
        or board.get("build.arduino.ldscript", "")
    )
    linker_versions = {
        "nrf52840_s140_v6.ld": "v6",
        "nrf52840_s140_v7.ld": "v7",
    }
    # Compare the complete filename, not merely a suffix: a custom linker such
    # as ``board_nrf52840_s140_v6.ld`` must not be mistaken for the qualified
    # normal map and silently replaced with the mOTA layout.
    current_name = current.replace("\\", "/").rsplit("/", 1)[-1]
    suffix = linker_versions.get(current_name)
    mcu = str(board.get("build.mcu", "")).lower()
    if mcu != "nrf52840" or suffix is None:
        raise RuntimeError(
            "shared-slot bootloader update requires an nRF52840 with the normal "
            f"S140 v6/v7 non-ExtraFS linker; found mcu={mcu or 'none'} "
            f"linker={current or 'none'}"
        )
    if legacy_flash == "1":
        # Unified RAK receivers can select SD at runtime even in legacy flash
        # mode. Reserve its 72-byte authorization ABI without a hybrid arena.
        definitions = effective_defines()
        sd_receiver = (definitions.get("OTA_SD_STORE") is not None and
                       definitions.get("OTA_SEEDER_ONLY") is None)
        if sd_receiver:
            sd_linker = Path(env["PROJECT_DIR"]) / "boards" / (
                "nrf52840_s140_%s_sd_ota.ld" % suffix
            )
            if not sd_linker.is_file():
                raise RuntimeError("missing legacy SD authorization linker: %s" % sd_linker)
            board.update("build.ldscript", str(sd_linker))
            env.Replace(LDSCRIPT_PATH=str(sd_linker))
            print("nRF52 legacy flash OTA: %s; reserved SD authorization; no hybrid RAM or bootloader self-update"
                  % sd_linker.name)
        else:
            print("nRF52 legacy flash OTA: ordinary linker; no hybrid RAM or bootloader self-update")
    else:
        mota_linker = Path(env["PROJECT_DIR"]) / "boards" / (
            "nrf52840_s140_%s_mota64.ld" % suffix
        )
        if not mota_linker.is_file():
            raise RuntimeError("missing mOTA hybrid linker: %s" % mota_linker)

        enable_role_storage(suffix)
        # Direct PIO and build.sh aliases must select the same feature/map pair.
        # Only hybrid receivers can borrow work and free InternalFS pages.
        # The running firmware still requires the loader's MOTAFS01 marker.
        env.AppendUnique(CPPDEFINES=[
            "OTA_INTERNAL_BOOTLOADER_UPDATE",
            "OTA_HYBRID_RAM_STORE",
            "OTA_SETTINGS_SPILL",
        ])
        # Keep section GC effective during the final LTO pass. This saves
        # staging space and keeps the FreeRTOS Thumb literal pools within
        # reach on large receivers such as the Full RAK3401.
        env.AppendUnique(LINKFLAGS=["-ffunction-sections", "-fdata-sections"])
        # The framework normally resolves LDSCRIPT_PATH from BoardConfig. Set
        # both so ordering relative to that framework step cannot change it.
        board.update("build.ldscript", str(mota_linker))
        env.Replace(LDSCRIPT_PATH=str(mota_linker))
        print(
            "nRF52 shared-slot bootloader update: %s; fixed 64 KiB mOTA RAM arena; runtime EndF headroom required"
            % mota_linker.name
        )
