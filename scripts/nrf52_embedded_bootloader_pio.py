"""Explicit, build-local OTAFIX bootloader resource hook."""
Import("env")

import os
from pathlib import Path
import sys

requested = os.environ.get("MESHCORE_NRF52_EMBED_BOOTLOADER")
legacy = os.environ.get("MESHCORE_NRF52_LEGACY_BOOTLOADER")
if legacy and not requested:
    raise RuntimeError("legacy bootloader pin requires MESHCORE_NRF52_EMBED_BOOTLOADER=2.4.12")


def configure():
    project = Path(env["PROJECT_DIR"])
    sys.path.insert(0, str(project / "scripts"))
    from nrf52_embedded_bootloader import catalog_settings, emit_resource, is_ota_receiver
    from nrf52_embedded_bootloader import INSTALLER_VERSION, INSTALLER_VERSIONS, STABLE_2_4_25, STABLE_2_4_26, load_manifest, select_profile
    from nrf52_bootloader_exceptions import INSTALLER_RELEASES
    version = requested or INSTALLER_RELEASES.get(os.environ.get("FIRMWARE_VERSION"), INSTALLER_VERSION)
    from nrf52_flash_trim import flag_defines
    flags = flag_defines(env.get("BUILD_FLAGS", ()), env.get("CPPDEFINES", ()))
    if not requested:
        if (not is_ota_receiver(flags)
                or str(env.BoardConfig().get("build.mcu", "")).lower() != "nrf52840"):
            return
        catalog = load_manifest(project, version)
        try:
            select_profile(catalog, env["PIOENV"])
        except ValueError:
            # Unqualified hardware has no paired installer.
            return
    try:
        catalog_settings(version)
    except ValueError as error:
        raise RuntimeError("only pinned OTAFIX embedded bootloader releases are supported") from error
    board = env.BoardConfig()
    if str(board.get("build.mcu", "")).lower() != "nrf52840":
        raise RuntimeError("embedded OTAFIX bootloader requires an nRF52840")
    if flags.get("MESH_GP37_STANDARD_PACK") and version not in (STABLE_2_4_25, STABLE_2_4_26):
        raise RuntimeError("SD06 requires the reviewed OTAFIX 2.4.25 or 2.4.26 installer")
    generated = Path(env.subst("$BUILD_DIR")) / "bootloader-migration-resource"
    cache = Path(env.GetProjectConfig().get("platformio", "cache_dir")) / "meshcore-otafix"
    src_filter = env.get("SRC_FILTER")
    if src_filter is None:
        src_filter = env.GetProjectOption("build_src_filter", "")
    metadata = emit_resource(project, env["PIOENV"], generated,
        flags=env.get("BUILD_FLAGS", ()), cppdefines=env.get("CPPDEFINES", ()),
        src_filter=src_filter,
        linker=board.get("build.ldscript", "") or board.get("build.arduino.ldscript", ""),
        legacy_path=legacy, cache_dir=cache, version=version, ordinary=not requested)
    if version in INSTALLER_VERSIONS:
        mode = "combined" if requested else "ordinary"
        env["MESHCORE_INSTALLER_MODE"] = mode
        env["MESHCORE_INSTALLER_VERSION"] = version
        env["MESHCORE_INSTALLER_PROFILE"] = metadata["profile"]
    env.AppendUnique(CPPDEFINES=[("OTA_BOOTLOADER_MIGRATION", 1)], CPPPATH=[str(generated)])
    env.BuildSources(str(generated / "objects"), str(generated), src_filter=["+<*.cpp>"])
    print(f"OTAFIX resource {metadata['release']}: {metadata['profile']}; 40960 bytes; "
          f"SHA256 {metadata['candidate_sha256']}")


if requested or os.environ.get("MESHCORE_NRF52_INSTALLER_APP") == "1":
    configure()
