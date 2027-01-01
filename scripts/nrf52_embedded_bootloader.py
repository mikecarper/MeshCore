"""Embed an exact published OTAFIX image in an opt-in infrastructure build."""
from __future__ import annotations

import binascii
import hashlib
import io
import json
from pathlib import Path
import re
import stat
import struct
import sys
import tempfile
from urllib.request import urlopen
import zipfile

from nrf52_legacy_bootloaders import legacy_bootloaders_for

ROOT = Path(__file__).resolve().parents[1]
VERSION = "2.4.12"
BOOT_VERSION = 0x02040CFF
MANIFEST_SHA256 = "d2f62a4ec9b7c5643d8ed787d9e1710a2fabac34607a0bbb6ea5883a458e6df3"
LEGACY_SHA256 = "64bfe69d56eefc2d0fe51770902aff70ea0cc06cad261d3d219e4a3c0efac8dc"
BOOT_BASE, BOOT_SIZE = 0xF4000, 0xA000
REPOSITORY = "mikecarper/Adafruit_nRF52_Bootloader_OTAFIX"
TAG = "v0.11.0-OTAFIX" + VERSION
STABLE_2_4_13 = "2.4.13"
STABLE_2_4_13_MANIFEST_SHA256 = "7c4ef90598701cec20bf7c368f62582b48f21437ea1171fd4c999b46293a9029"
STABLE_2_4_14 = "2.4.14"
STABLE_2_4_14_MANIFEST_SHA256 = "a3b407bcf8cbe3e4c7a0436d56dd50770a45b0e6a38a83f24271d8535929600f"
STABLE_2_4_15 = "2.4.15"
STABLE_2_4_15_MANIFEST_SHA256 = "7c1c2efeabcf6a8d79f12ac6a50801e1df3e9af4687b233c670f41dfb5cc34f3"
STABLE_2_4_16 = "2.4.16"
STABLE_2_4_16_MANIFEST_SHA256 = "5ca49b0e4bd4f40f554a95d8ae86b6e54e604a580041cc03f09a2e5ca885624b"
STABLE_2_4_18 = "2.4.18"
STABLE_2_4_18_MANIFEST_SHA256 = "c0d2f397800fbfa77b73aa7a240046a24c3d65ed56d3e310ae80fbffae970f1b"
STABLE_2_4_19 = "2.4.19"
STABLE_2_4_19_MANIFEST_SHA256 = "63910ca160eb94445616b1866c17707cffc94ca47a6a0a22ab685103a838c7ea"
STABLE_2_4_20 = "2.4.20"
STABLE_2_4_20_MANIFEST_SHA256 = "3fdee06c9a230d18bafa4b6bda631b5e7035181912efc5369c04eab1e9fc1fde"
STABLE_2_4_21 = "2.4.21"
STABLE_2_4_21_MANIFEST_SHA256 = "2d36106166b5a879142cbcc77c270acae042f1cc2990b12ee40a5d1996ae9498"
STABLE_2_4_22 = "2.4.22"
STABLE_2_4_22_MANIFEST_SHA256 = "7fc1bac0bfe2f15b7eb0d9d599b87f439d83d390899d19d0854570382c1239f5"
STABLE_2_4_25 = "2.4.25"
STABLE_2_4_25_MANIFEST_SHA256 = "d6399198d848a149610fc5f50f3495e9996b11ae1f375651037d2e1696df5d79"
STABLE_2_4_26 = "2.4.26"
STABLE_2_4_26_MANIFEST_SHA256 = "ebfc99c2361e33c46e4b4cc90dfc5048431a0aa154a1c1c595834bdeaeb2f40b"
INSTALLER_VERSIONS = (STABLE_2_4_18, STABLE_2_4_19, STABLE_2_4_20, STABLE_2_4_21, STABLE_2_4_22, STABLE_2_4_25, STABLE_2_4_26)
INSTALLER_VERSION = STABLE_2_4_26
# Stable catalogs that include MeshTracker X1 without a preview overlay.
STABLE_X1_CATALOGS = (STABLE_2_4_13, STABLE_2_4_14, STABLE_2_4_15, STABLE_2_4_16, *INSTALLER_VERSIONS)
PREVIEW_VERSION = "2.4.13-preview.1"
PREVIEW_TAG = "v0.11.0-OTAFIX" + PREVIEW_VERSION
PREVIEW_BOOT_VERSION = 0x02040D01
PREVIEW_MANIFEST_SHA256 = "e32a52f0524530229120527d5ed56ba265e6b890f6bad04cbc77ad2832b91456"
MAX_ZIP_SIZE = 2 * 1024 * 1024


def _unique_object(pairs):
    result = {}
    for key, value in pairs:
        if key in result:
            raise ValueError("duplicate JSON key: " + key)
        result[key] = value
    return result


def _json(data):
    return json.loads(data.decode("utf-8"), object_pairs_hook=_unique_object)


def catalog_settings(version):
    if version == VERSION:
        return TAG, BOOT_VERSION, MANIFEST_SHA256, "bootloader_manifest.json", False
    if version == STABLE_2_4_13:
        return ("v0.11.0-OTAFIX" + STABLE_2_4_13, 0x02040DFF,
                STABLE_2_4_13_MANIFEST_SHA256, "bootloader_2_4_13_manifest.json", False)
    if version == STABLE_2_4_14:
        return ("v0.11.0-OTAFIX" + STABLE_2_4_14, 0x02040EFF,
                STABLE_2_4_14_MANIFEST_SHA256, "bootloader_2_4_14_manifest.json", False)
    if version == STABLE_2_4_15:
        return ("v0.11.0-OTAFIX" + STABLE_2_4_15, 0x02040FFF,
                STABLE_2_4_15_MANIFEST_SHA256, "bootloader_2_4_15_manifest.json", False)
    if version == STABLE_2_4_16:
        return ("v0.11.0-OTAFIX" + STABLE_2_4_16, 0x020410FF,
                STABLE_2_4_16_MANIFEST_SHA256, "bootloader_2_4_16_manifest.json", False)
    if version == STABLE_2_4_18:
        return ("v0.11.0-OTAFIX" + STABLE_2_4_18, 0x020412FF,
                STABLE_2_4_18_MANIFEST_SHA256, "bootloader_2_4_18_manifest.json", False)
    if version == STABLE_2_4_19:
        return ("v0.11.0-OTAFIX" + STABLE_2_4_19, 0x020413FF,
                STABLE_2_4_19_MANIFEST_SHA256, "bootloader_2_4_19_manifest.json", False)
    if version == STABLE_2_4_20:
        return ("v0.11.0-OTAFIX" + STABLE_2_4_20, 0x020414FF,
                STABLE_2_4_20_MANIFEST_SHA256, "bootloader_2_4_20_manifest.json", False)
    if version == STABLE_2_4_21:
        return ("v0.11.0-OTAFIX" + STABLE_2_4_21, 0x020415FF,
                STABLE_2_4_21_MANIFEST_SHA256, "bootloader_2_4_21_manifest.json", False)
    if version == STABLE_2_4_22:
        return ("v0.11.0-OTAFIX" + STABLE_2_4_22, 0x020416FF,
                STABLE_2_4_22_MANIFEST_SHA256, "bootloader_2_4_22_manifest.json", False)
    if version == STABLE_2_4_25:
        return ("v0.11.0-OTAFIX" + STABLE_2_4_25, 0x020419FF,
                STABLE_2_4_25_MANIFEST_SHA256, "bootloader_2_4_25_manifest.json", False)
    if version == STABLE_2_4_26:
        return ("v0.11.0-OTAFIX" + STABLE_2_4_26, 0x02041AFF,
                STABLE_2_4_26_MANIFEST_SHA256, "bootloader_2_4_26_manifest.json", False)
    if version == PREVIEW_VERSION:
        return PREVIEW_TAG, PREVIEW_BOOT_VERSION, PREVIEW_MANIFEST_SHA256, "bootloader_preview_manifest.json", True
    raise ValueError("unsupported embedded OTAFIX release")


def load_manifest(project=ROOT, version=VERSION):
    tag, _, digest, filename, prerelease = catalog_settings(version)
    data = (Path(project) / "docs/_data" / filename).read_bytes()
    if hashlib.sha256(data).hexdigest() != digest:
        raise ValueError("embedded bootloader requires its pinned OTAFIX download manifest")
    manifest = _json(data)
    if (manifest.get("schemaVersion") != 1 or manifest.get("repository") != REPOSITORY
            or manifest.get("tag") != tag or manifest.get("version") != version
            or manifest.get("prerelease") is not prerelease):
        raise ValueError("unexpected embedded bootloader release identity")
    return manifest


# A PA/module choice does not change the MCU bootloader or its flash wiring.
# This map must never be used for application hardware_id or MOTA target IDs.
BOOTLOADER_HARDWARE = {
    "ProMicro_m33s": "ProMicro",
    "ProMicro_400m33s": "ProMicro",
    "Xiao_nrf52_m33s": "Xiao_nrf52",
    "Xiao_nrf52_400m33s": "Xiao_nrf52",
    "ikoka_handheld_nrf_e22_33dbm": "Xiao_nrf52",
    "ikoka_handheld_nrf_e22_33dbm_096": "Xiao_nrf52",
    "ikoka_handheld_nrf_e22_400m33s": "Xiao_nrf52",
    "ikoka_handheld_nrf_e22_400m33s_096": "Xiao_nrf52",
    "ikoka_nano_nrf_400m33s": "Xiao_nrf52",
    "ikoka_stick_nrf_400m33s": "Xiao_nrf52",
    "solarxiao_400M33S": "Xiao_nrf52",
}

# Independently reviewed against the pinned 2.4.12 release images. USB IDs
# and DFU names are reused, so neither value alone identifies a bootloader.
# New release profiles must be reviewed and added here before embedding.
PROFILE_IDENTITIES = {
    "gat562": (0x239A0029, "GAT562_DFU"),
    "heltec_mesh_pocket": (0x239A0071, "MESH_POCKET_OTA"),
    "heltec_mesh_tower_v2_sdcard": (0x239A0071, "TOWER_V2_OTA"),
    "heltec_t096": (0x239A0071, "T096_DFU"),
    "heltec_t1": (0x239A0071, "T1_DFU"),
    "heltec_t114": (0x239A0071, "T114_DFU"),
    "keepteen_lt1": (0x239A00B3, "KeepteenLT1_OTA"),
    "lilygo_techo": (0x239A0029, "LGTE_DFU"),
    "lilygo_techo_lite": (0x239A00DA, "LTEL_DFU"),
    "minewsemi_mx25le01": (0x239A0029, "MX25_DFU"),
    "pca10056": (0x239A00DA, "N056_DFU"),
    "promicro_nrf52840": (0x239A00B3, "PROM_DFU"),
    "sensecap_solar_p1": (0x28860044, "SCAP_DFU"),
    "t1000_e": (0x28860057, "T1KE_DFU"),
    "thinknode_m1": (0x239A00DA, "TNM1_DFU"),
    "thinknode_m3": (0x239A00DA, "TNM3_DFU"),
    "thinknode_m6": (0x239A00DA, "TNM6_DFU"),
    "wio_tracker_l1": (0x28861667, "WTL1_DFU"),
    "wiscore_rak3401_auto": (0x239A0029, "3401_DFU"),
    "wiscore_rak4631_auto": (0x239A0029, "4631_DFU"),
    "wismesh_tag": (0x239A0029, "RTAG_DFU"),
    "xiao_nrf52840_ble": (0x28860044, "XIAO_DFU"),
    "xiao_nrf52840_ble_sense": (0x28860045, "XIAO_DFU"),
}

PREVIEW_PROFILE_IDENTITIES = {
    "heltec_mesh_solar": (0x239A0071, "SOLARINT_DFU"),
    "lilygo_techo_card": (0x239A00DA, "LTECARD_DFU"),
    "lilygo_t_impulse_plus": (0x239A00DA, "LTIMP_DFU"),
    "meshtracker_x1": (0x28860057, "X1INT_DFU"),
    "muzi_base": (0x239A0081, "MUZIB_DFU"),
    "nano_g2_ultra": (0x42518695, "NANOG2_DFU"),
}

STABLE_2_4_13_PROFILE_IDENTITIES = {
    **PROFILE_IDENTITIES,
    "meshtracker_x1": (0x28860057, "X1INT_DFU"),
}

# BLE and Sense now share the BLE image. The historical Sense board ID
# remains distinct when checking an installed bootloader for remote updates.
STABLE_2_4_16_PROFILE_IDENTITIES = {
    key: value for key, value in STABLE_2_4_13_PROFILE_IDENTITIES.items()
    if key != "xiao_nrf52840_ble_sense"
}


# Only 2.4.26 and later have standard release images for these nine boards.
# Shared USB IDs still require a board-specific device name and storage layout.
STABLE_2_4_26_PROFILE_IDENTITIES = {
    **STABLE_2_4_16_PROFILE_IDENTITIES,
    "gat562_mesh_watch13": (0x239A0029, "GATW13_DFU"),
    "heltec_mesh_pocket_v2": (0x239A0071, "MESH_PKT_V2_OTA"),
    "heltec_mesh_solar": (0x239A0071, "SOLARINT_DFU"),
    "heltec_rc52": (0x239A0071, "RC52_DFU"),
    "lilygo_techo_card": (0x239A00DA, "LTECARD_DFU"),
    "lilygo_t_impulse_plus": (0x239A00DA, "LTIMP_DFU"),
    "meshtiny": (0x239A0029, "MT001_DFU"),
    "muzi_base": (0x239A0081, "MUZIB_DFU"),
    "nano_g2_ultra": (0x42518695, "NANOG2_DFU"),
}


def matches_bootloader_hardware(profile, hardware):
    """The universal Muzi role needs one loader covering both radios."""
    models = profile.get("meshcoreHardware", ())
    if hardware == "muzi_base":
        return (profile.get("id") == "muzi_base"
                and {"muzi_base_uno", "muzi_base_duo"}.issubset(models))
    return hardware in models


def receiver_identity(target, parsed):
    # The room server keeps its deployed application ID. New builds use the
    # same SD-capable bootloader as the Tower repeater, never the retired loader.
    if target in ("Heltec_tower_v2_room_server",
                  "Heltec_tower_v2_room_server_lora_ota_no_external_sensors"):
        if parsed["role"] != "room" or parsed["sourceHardware"] != "Heltec_tower_v2":
            raise ValueError("invalid MeshTower room-server identity")
        return dict(parsed, sourceHardware="Heltec_tower_v2_sdcard", hardware="Heltec_tower_v2_sdcard")
    return parsed


def select_profile(manifest, target):
    from generate_mesh_america_release import target_profiles
    parsed = receiver_identity(target, target_profiles([target])[target])
    if parsed["role"] not in ("repeater", "room"):
        raise ValueError("embedded bootloader is limited to repeater and room-server roles")
    names = {BOOTLOADER_HARDWARE.get(name, name)
             for name in (parsed["sourceHardware"], parsed["hardware"])}
    if any(matches_bootloader_hardware(item, parsed["sourceHardware"])
           for item in manifest.get("unavailableProfiles", ())):
        raise ValueError("this exact hardware has no qualified OTAFIX download")
    matches = [item for item in manifest["profiles"]
               if any(matches_bootloader_hardware(item, name) for name in names)]
    if len(matches) != 1:
        raise ValueError("hardware must map to one exact published bootloader profile")
    return matches[0], parsed


def _asset(profile, version=VERSION):
    tag, _, _, _, _ = catalog_settings(version)
    asset = profile["files"]["zip"]
    name, size, digest = asset["name"], asset["size"], asset["sha256"]
    if (not re.fullmatch(r"[A-Za-z0-9][A-Za-z0-9._-]*\.zip", name)
            or type(size) is not int or not 0 < size <= MAX_ZIP_SIZE
            or not re.fullmatch(r"[0-9a-f]{64}", digest)
            or asset["url"] != f"https://github.com/{REPOSITORY}/releases/download/{tag}/{name}"):
        raise ValueError("invalid pinned bootloader ZIP metadata")
    return asset


def download_zip(profile, cache_dir, version=VERSION, *, previous_cache=None):
    return cached_asset(_asset(profile, version), cache_dir, previous_cache=previous_cache)


def cached_asset(asset, cache_dir, *, previous_cache=None):
    cache = Path(cache_dir)
    cache.mkdir(parents=True, exist_ok=True)
    path = cache / (asset["sha256"] + "-" + asset["name"])

    def valid(data):
        return len(data) == asset["size"] and hashlib.sha256(data).hexdigest() == asset["sha256"]

    for directory in (cache, previous_cache):
        if directory is None:
            continue
        candidate = Path(directory) / path.name
        if candidate.is_file() and candidate.stat().st_size == asset["size"]:
            data = candidate.read_bytes()
            if valid(data):
                if candidate == path:
                    return data
                break
    else:
        with urlopen(asset["url"], timeout=60) as response:
            data = response.read(asset["size"] + 1)
        if not valid(data):
            raise ValueError("downloaded bootloader ZIP size/SHA-256 mismatch")
    temporary = None
    try:
        with tempfile.NamedTemporaryFile(dir=cache, prefix="otafix-", delete=False) as stream:
            temporary = Path(stream.name)
            stream.write(data)
        temporary.replace(path)
    finally:
        if temporary is not None:
            temporary.unlink(missing_ok=True)
    return data


def _unsigned_init(packet, metadata, firmware):
    if len(packet) < 12 or len(packet) > 4096:
        raise ValueError("invalid Legacy DFU init-packet length")
    device, revision, app_version, count = struct.unpack_from("<HHIH", packet)
    if not count or count > 64 or len(packet) != 12 + count * 2:
        raise ValueError("invalid Legacy DFU SoftDevice requirements")
    requirements = list(struct.unpack_from(f"<{count}H", packet, 10))
    crc = struct.unpack_from("<H", packet, 10 + count * 2)[0]
    expected = {"device_type": device, "device_revision": revision,
                "application_version": app_version, "softdevice_req": requirements,
                "firmware_crc16": crc}
    if (metadata != expected or device != 0x52 or revision != 52840
            or crc != binascii.crc_hqx(firmware, 0xFFFF)):
        raise ValueError("Legacy DFU init metadata/firmware CRC mismatch")


def asset_layout(asset):
    platforms = {"6.1.1": (0xB6, 0x26000), "7.3.0": (0x123, 0x27000)}
    match = re.search(r"_s140_([0-9.]+)\.zip$", asset["name"])
    if not match or match[1] not in platforms:
        raise ValueError("unknown candidate SoftDevice/application layout")
    return platforms[match[1]]


def _read_dfu_zip(data, *, standalone):
    with zipfile.ZipFile(io.BytesIO(data)) as archive:
        entries = archive.infolist()
        names = [entry.filename for entry in entries]
        if len(entries) != 3 or len(set(names)) != 3 or "manifest.json" not in names:
            raise ValueError("bootloader ZIP must contain exactly one manifest/BIN/DAT")
        for entry in entries:
            if (not re.fullmatch(r"[A-Za-z0-9][A-Za-z0-9._-]*", entry.filename)
                    or entry.is_dir() or entry.flag_bits & 1
                    or entry.compress_type not in (zipfile.ZIP_STORED, zipfile.ZIP_DEFLATED)
                    or stat.S_IFMT(entry.external_attr >> 16) not in (0, stat.S_IFREG)
                    or not 0 < entry.file_size <= (512 * 1024 if entry.filename.endswith(".bin") else 65536)):
                raise ValueError("unsupported bootloader ZIP member")
        document = _json(archive.read("manifest.json"))
        if set(document) != {"manifest"}:
            raise ValueError("invalid bootloader ZIP manifest root")
        manifest = document["manifest"]
        kind = "bootloader" if standalone else "softdevice_bootloader"
        if set(manifest) != {"dfu_version", kind} or manifest["dfu_version"] != 0.5:
            raise ValueError("unexpected Legacy DFU bootloader package type")
        entry = manifest[kind]
        keys = {"bin_file", "dat_file", "init_packet_data"}
        if not standalone:
            keys.update(("sd_size", "bl_size"))
        if set(entry) != keys:
            raise ValueError("invalid bootloader manifest entry")
        if set(names) != {"manifest.json", entry["bin_file"], entry["dat_file"]}:
            raise ValueError("bootloader ZIP references do not match its members")
        if not entry["bin_file"].endswith(".bin") or not entry["dat_file"].endswith(".dat"):
            raise ValueError("bootloader ZIP has incorrect member extensions")
        firmware = archive.read(entry["bin_file"])
        packet = archive.read(entry["dat_file"])
    _unsigned_init(packet, entry["init_packet_data"], firmware)
    return entry, firmware


def validate_bootloader_only_zip(data, candidate):
    """The Nordic -bl.zip must contain just the exact validated 40 KiB loader."""
    _, image = _read_dfu_zip(data, standalone=True)
    if len(image) != BOOT_SIZE or image != candidate:
        raise ValueError("standalone DFU bootloader image mismatch")


def validate_candidate_zip(data, profile, project=ROOT, version=VERSION):
    asset = _asset(profile, version)
    _, boot_version, _, _, _ = catalog_settings(version)
    if len(data) != asset["size"] or hashlib.sha256(data).hexdigest() != asset["sha256"]:
        raise ValueError("bootloader ZIP does not match its pinned release asset")
    entry, firmware = _read_dfu_zip(data, standalone=False)
    sd_size, bl_size = entry["sd_size"], entry["bl_size"]
    if (type(sd_size) is not int or type(bl_size) is not int or sd_size <= 0
            or sd_size % 4 or bl_size != BOOT_SIZE or sd_size + bl_size != len(firmware)):
        raise ValueError("invalid SoftDevice/bootloader payload geometry")
    image = firmware[sd_size:]
    sys.path.insert(0, str(Path(project) / "tools/mota"))
    import motalib as ml
    identity = ml.parse_bootloader_identity(image)
    sp, reset = struct.unpack_from("<II", image)
    if (identity is None or identity.manifest_offset != BOOT_SIZE - 76
            or not (0x20000000 <= sp <= 0x20040000 and sp % 8 == 0 and reset & 1
                    and BOOT_BASE <= reset & ~1 < BOOT_BASE + BOOT_SIZE)
            or identity.boot_version != boot_version or identity.softdevice_family != 140
            or identity.layout_abi != 1 or identity.compat_flags != 0
            or identity.device_name != profile["deviceName"]):
        raise ValueError("candidate bootloader identity/version/vector/CRC mismatch")
    identities = {VERSION: PROFILE_IDENTITIES,
                  **dict.fromkeys(STABLE_X1_CATALOGS, STABLE_2_4_13_PROFILE_IDENTITIES),
                  STABLE_2_4_16: STABLE_2_4_16_PROFILE_IDENTITIES,
                  **dict.fromkeys(INSTALLER_VERSIONS, STABLE_2_4_16_PROFILE_IDENTITIES),
                  STABLE_2_4_26: STABLE_2_4_26_PROFILE_IDENTITIES,
                  PREVIEW_VERSION: PREVIEW_PROFILE_IDENTITIES}[version]
    expected_identity = identities.get(profile.get("id"))
    if expected_identity is None or (identity.board_id, identity.device_name) != expected_identity:
        raise ValueError("candidate bootloader board/name does not match the reviewed profile")
    if (identity.softdevice_fwid, identity.app_base) != asset_layout(asset):
        raise ValueError("candidate SoftDevice/application layout differs from its release asset")
    actual_storage = ml.bootloader_caps_storage(image)
    expected_storage = {"internal": 0x0A, "qspi": 0x0E, "sd": 0x09, "adaptive": 0x0A}
    if actual_storage != expected_storage.get(profile["storage"]):
        raise ValueError("candidate OTA capability marker differs from its exact profile")
    if (profile["storage"] == "internal"
            and (version == PREVIEW_VERSION
                 or (version in STABLE_X1_CATALOGS
                     and profile["id"] == "meshtracker_x1"))):
        ram = b"MOTARAMA" + struct.pack("<HHI", 1, 72, 65536)
        if (sum(image[off:off + 16] == ram for off in range(0, len(image) - 15, 4)) != 1
                or sp > 0x20030000):
            raise ValueError("internal bootloader lacks its 64 KiB hybrid RAM arena")
    if profile["storage"] == "adaptive" and ml.bootloader_optional_app_storage(image) != 0x14:
        raise ValueError("adaptive candidate lacks its exact optional storage contract")
    if version in (STABLE_2_4_19, STABLE_2_4_20, STABLE_2_4_21, STABLE_2_4_22, STABLE_2_4_25, STABLE_2_4_26) and profile["storage"] == "adaptive":
        # The firmware looks for the spill marker directly after the RAK storage record.
        if not image.startswith(b"MOTAFS01", image.index(b"MOTASTOR") + 16):
            raise ValueError("adaptive candidate lacks the settings overflow capability")
    # The pinned asset is authoritative for newly published hardware. Keep the
    # existing signed-MOTA inventory strict; do not expand it for embedding.
    if ml.bootloader_qualified_storage_profiles(identity.board_id, identity.device_name) is not None:
        ml.validate_bootloader_image(image)
    return image, identity


def application_base(project, linker):
    if not linker:
        return None
    path = Path(linker)
    path = path if path.is_absolute() else Path(project) / path
    if path.is_file():
        match = re.search(r"FLASH\s*\([^)]*\)\s*:\s*ORIGIN\s*=\s*(0x[0-9A-Fa-f]+)", path.read_text())
        if match:
            return int(match[1], 16)
    match = re.fullmatch(r"nrf52840_s140_v([67])(?:_[A-Za-z0-9_]+)?\.ld", Path(str(linker).replace("\\", "/")).name)
    if match:
        return 0x26000 if match[1] == "6" else 0x27000
    raise ValueError("cannot verify application base from the board linker")


def load_legacy(path):
    path = Path(path)
    if path.suffix.lower() == ".hex":
        from intelhex import IntelHex
        image = bytes(IntelHex(str(path)).tobinarray(start=BOOT_BASE, size=BOOT_SIZE))
    else:
        image = path.read_bytes()
    if len(image) != BOOT_SIZE or hashlib.sha256(image).hexdigest() != LEGACY_SHA256:
        raise ValueError("legacy override must match the qualified MeshEnvy RAK4631 full bootloader hash")
    return image


def is_ota_receiver(definitions):
    # An explicit -U is represented by None. Room Server overlays undo the
    # board's DISABLE_LORA_OTA definition before enabling the receiver.
    def enabled(key):
        value = definitions.get(key)
        return value is not None and str(value).strip("\"'() ") not in ("", "0")
    return (enabled("NRF52_PLATFORM") and enabled("ENABLE_OTA")
            and definitions.get("DISABLE_LORA_OTA") is None
            and definitions.get("OTA_SEEDER_ONLY") is None)


def compact_source_hashes(profile, version=INSTALLER_VERSION):
    """Exact normal 40 KiB images whose USB volume omits INFO_UF2.TXT."""
    from nrf52_installer import pins_for
    if (version == STABLE_2_4_26 and profile in STABLE_2_4_26_PROFILE_IDENTITIES
            and profile not in STABLE_2_4_16_PROFILE_IDENTITIES):
        # Never substitute a preview, a different board or a zero digest for
        # an earlier normal release that did not exist.
        return []
    older = _json(Path(__file__).with_name("otafix_compact_sources.json").read_bytes())
    hashes = [older[v][profile] for v in ("2.4.15", "2.4.16", "2.4.17")]
    hashes += [pins_for(v)[profile]["image"] for v in (STABLE_2_4_18, STABLE_2_4_19)]
    if version in (STABLE_2_4_21, STABLE_2_4_22, STABLE_2_4_25, STABLE_2_4_26):
        # Both public 2.4.20 builds omit the label. Only the replacement
        # is an install target, but either exact image can be upgraded.
        hashes += [older["2.4.20-original"][profile], pins_for(STABLE_2_4_20)[profile]["image"]]
    if version in (STABLE_2_4_22, STABLE_2_4_25, STABLE_2_4_26):
        hashes.append(pins_for(STABLE_2_4_21)[profile]["image"])
    if version in (STABLE_2_4_25, STABLE_2_4_26):
        hashes.append(pins_for(STABLE_2_4_22)[profile]["image"])
    if version == STABLE_2_4_26:
        hashes.append(pins_for(STABLE_2_4_25)[profile]["image"])
    if any(not re.fullmatch(r"[0-9a-f]{64}", h) or h == "0" * 64 for h in hashes):
        raise ValueError("invalid compact bootloader source digest")
    return [bytes.fromhex(h) for h in hashes]


def emit_resource(project, target, output, *, flags=(), cppdefines=(), src_filter=(),
                  linker=None, legacy_path=None, cache_dir=None, version=VERSION, ordinary=False):
    from nrf52_flash_trim import flag_defines, source_selected
    definitions = flag_defines(flags, cppdefines)
    if not is_ota_receiver(definitions):
        raise ValueError("embedded bootloader requires an nRF52 OTA receiver")
    _, _, manifest_sha256, _, _ = catalog_settings(version)
    manifest = load_manifest(project, version)
    profile, parsed = select_profile(manifest, target)
    # Sensor-reduced release overlays compile the underlying PlatformIO
    # environment while retaining the synthetic overlay's on-air identity.
    # Permit only the mapping constructed by build_legacy.sh, and independently
    # require the same exact hardware, role and reviewed bootloader profile.
    # In particular, sharing an MCU or a DFU name never permits a different
    # board (such as a XIAO Sense) to select this resource.
    alias = definitions.get("OTA_VARIANT")
    if alias is not None:
        logical = str(alias).strip("\"'")
        if (not re.fullmatch(r"[A-Za-z0-9_][A-Za-z0-9_.-]*", logical)
                or (logical != target and logical != target.removesuffix("_")
                    + "_lora_ota_no_external_sensors")):
            raise ValueError("embedded bootloader target does not match its build environment")
        logical_profile, logical_parsed = select_profile(manifest, logical)
        if (logical_profile["id"] != profile["id"]
                or logical_parsed["sourceHardware"] != parsed["sourceHardware"]
                or logical_parsed["role"] != parsed["role"]):
            raise ValueError("embedded bootloader target changes the build hardware or role")
        target, profile, parsed = logical, logical_profile, logical_parsed
    role_sources = {"repeater": "../examples/simple_repeater/main.cpp",
                    "room": "../examples/simple_room_server/main.cpp"}
    if (not source_selected(src_filter, role_sources[parsed["role"]])
            or source_selected(src_filter, role_sources[
                "room" if parsed["role"] == "repeater" else "repeater"])
            or any(source_selected(src_filter, source) for source in (
                "../examples/companion_radio/MyMesh.cpp", "../examples/simple_secure_chat/main.cpp",
                "../examples/simple_sensor/main.cpp", "../examples/kiss_modem/main.cpp"))):
        raise ValueError("embedded bootloader requires its exact repeater or room-server source tree")
    if legacy_path and (version != VERSION or parsed["sourceHardware"] != "RAK_4631"
                        or profile["id"] != "wiscore_rak4631_auto"):
        raise ValueError("the qualified legacy bridge is restricted to RAK4631")
    project_cache = Path(project) / ".pio/otafix-cache"
    tail = version in INSTALLER_VERSIONS
    if ordinary and not tail:
        raise ValueError("ordinary firmware requires a pinned OTAFIX installer tail")
    if tail:
        from nrf52_installer import PACKAGE_HEADER, bundle_asset, package_for, pins_for
        pin = pins_for(version)[profile["id"]]
    if ordinary:
        # The ordinary app has the same installer checks, but no loader bytes
        # and no network dependency. Derive its constants from the reviewed pins.
        from types import SimpleNamespace
        identities = (STABLE_2_4_26_PROFILE_IDENTITIES if version == STABLE_2_4_26
                      else STABLE_2_4_16_PROFILE_IDENTITIES)
        board_id, name = identities[profile["id"]]
        fwid, base = asset_layout(_asset(profile, version))
        identity = SimpleNamespace(board_id=board_id, device_name=name, app_base=base,
                                   softdevice_fwid=fwid, boot_version=catalog_settings(version)[1])
        digest = bytes.fromhex(pin["image"])
    else:
        archive = download_zip(profile, cache_dir or project_cache, version,
                               previous_cache=project_cache if cache_dir else None)
        image, identity = validate_candidate_zip(archive, profile, project, version)
        digest = hashlib.sha256(image).digest()
        if tail:
            bundle = cached_asset(bundle_asset(version), cache_dir or project_cache,
                                  previous_cache=project_cache if cache_dir else None)
            package = package_for(profile["id"], bundle, version)
            if image != package[PACKAGE_HEADER:PACKAGE_HEADER+BOOT_SIZE]:
                raise ValueError("signed OTAFIX package differs from the exact DFU image")
    linked_base = application_base(project, linker)
    if linked_base is not None and linked_base != identity.app_base:
        raise ValueError("candidate SoftDevice base does not match the application linker")
    legacy = load_legacy(legacy_path) if legacy_path else None
    stock_hardware = BOOTLOADER_HARDWARE.get(parsed["sourceHardware"], parsed["sourceHardware"])
    stock_legacy = legacy_bootloaders_for(profile["id"], stock_hardware,
                                         identity.app_base, identity.softdevice_fwid)
    if len(stock_legacy) > 32:
        raise ValueError("too many reviewed stock bootloader identities")
    output = Path(output)
    output.mkdir(parents=True, exist_ok=True)
    arrays = {"migration_candidate_sha256": digest,
              "migration_legacy_sha256": hashlib.sha256(legacy).digest() if legacy else bytes(32)}
    header = "#pragma once\n#include <stdint.h>\n#define OTA_BOOTLOADER_RELEASE " + json.dumps(version) + "\n"
    if tail:
        header += "#define OTA_BOOTLOADER_TAIL 1\n"
        arrays["migration_package_sha256"] = bytes.fromhex(pin["package"])
    else:
        arrays["migration_candidate"] = image
    source = '#include "BootloaderMigrationResource.h"\n'
    for name, data in arrays.items():
        header += f"extern const uint8_t {name}[{len(data)}];\n"
        source += f"alignas(4) const uint8_t {name}[{len(data)}] = {{\n"
        source += "".join("  " + ", ".join(f"0x{value:02X}" for value in data[index:index + 16]) + ",\n"
                          for index in range(0, len(data), 16)) + "};\n"
    # A zero-count resource retains one inert row so C++ never needs a
    # non-standard zero-length array. The count, not the sentinel, authorizes it.
    stock_hashes = [bytes.fromhex(item["image_sha256"]) for item in stock_legacy]
    tables = {"migration_stock_sha256": stock_hashes or [bytes(32)]}
    if version in (STABLE_2_4_20, STABLE_2_4_21, STABLE_2_4_22, STABLE_2_4_25, STABLE_2_4_26):
        header += "#define OTA_BOOTLOADER_COMPACT_SOURCES 1\n"
        history = compact_source_hashes(profile["id"], version)
        if history:
            tables["migration_compact_sha256"] = history
        else:
            header += "#define OTA_BOOTLOADER_NO_COMPACT_HISTORY 1\n"
    for name, hashes in tables.items():
        header += f"extern const uint8_t {name}[{len(hashes)}][32];\n"
        source += f"alignas(4) const uint8_t {name}[{len(hashes)}][32] = {{\n"
        source += "".join("  {" + ", ".join(f"0x{value:02X}" for value in row) + "},\n"
                          for row in hashes) + "};\n"
    values = {"migration_has_legacy": ("bool", "true" if legacy else "false"),
              "migration_stock_count": ("uint32_t", str(len(stock_hashes))),
              "migration_app_base": ("uint32_t", hex(identity.app_base)),
              "migration_boot_version": ("uint32_t", hex(identity.boot_version)),
              "migration_board_id": ("uint32_t", hex(identity.board_id)),
              "migration_softdevice_fwid": ("uint16_t", hex(identity.softdevice_fwid))}
    for name, (kind, value) in values.items():
        header += f"extern const {kind} {name};\n"
        source += f"const {kind} {name} = {value};\n"
    header += "extern const char migration_device_name[16];\n"
    source += "const char migration_device_name[16] = " + json.dumps(identity.device_name) + ";\n"
    (output / "BootloaderMigrationResource.h").write_text(header, encoding="ascii")
    (output / "BootloaderMigrationResource.cpp").write_text(source, encoding="ascii")
    if not ordinary:
        (output / "BootloaderMigrationResource.bin").write_bytes(image)
        if tail:
            (output / "installer.mota").write_bytes(package)
    metadata = {"target": target, "hardware": parsed["sourceHardware"], "role": parsed["role"],
                "profile": profile["id"], "release": version, "version": version,
                "manifest_sha256": manifest_sha256,
                "asset_sha256": profile["files"]["zip"]["sha256"],
                "source_zip_sha256": profile["files"]["zip"]["sha256"],
                "candidate_sha256": digest.hex(),
                "legacy_sha256": hashlib.sha256(legacy).hexdigest() if legacy else None,
                "stock_legacy": stock_legacy,
                "image_size": BOOT_SIZE, "app_base": identity.app_base,
                "boot_version": identity.boot_version, "board_id": identity.board_id,
                "softdevice_fwid": identity.softdevice_fwid, "device_name": identity.device_name}
    (output / "BootloaderMigrationResource.json").write_text(json.dumps(metadata, indent=2) + "\n", encoding="ascii")
    return metadata
