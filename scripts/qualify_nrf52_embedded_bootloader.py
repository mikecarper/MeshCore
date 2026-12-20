#!/usr/bin/env python3
"""Bind an embedded bootloader claim to the actual packaged application."""
import argparse
import hashlib
import json
from pathlib import Path
import sys
import zipfile

from nrf52_embedded_bootloader import (ROOT, BOOT_SIZE, VERSION, INSTALLER_VERSIONS, catalog_settings,
    LEGACY_SHA256, BOOTLOADER_HARDWARE, load_manifest, select_profile, download_zip, validate_candidate_zip)
from nrf52_legacy_bootloaders import legacy_bootloaders_for

sys.path.insert(0, str(ROOT / "tools/mota"))
from motalib import parse_endf, parse_endf_ident, parse_nrf52_layout, target_id_for_env


def qualify(directory, manifest_path):
    directory, manifest_path = Path(directory), Path(manifest_path)
    manifest = json.loads(manifest_path.read_text())
    if manifest.get("platform") != "NRF52_PLATFORM" or manifest.get("verified") is not True:
        raise ValueError("embedded bootloader requires qualified nRF52 firmware")
    resource = directory / "bootloader-migration-resource"
    metadata = json.loads((resource / "BootloaderMigrationResource.json").read_text())
    version = metadata.get("release")
    _, _, manifest_sha256, _, _ = catalog_settings(version)
    profile, parsed = select_profile(load_manifest(version=version), manifest["target"])
    candidate, identity = validate_candidate_zip(
        download_zip(profile, ROOT / ".pio/otafix-cache", version), profile, version=version)
    hardware = BOOTLOADER_HARDWARE.get(parsed["sourceHardware"], parsed["sourceHardware"])
    stock_legacy = legacy_bootloaders_for(profile["id"], hardware,
                                         identity.app_base, identity.softdevice_fwid)
    if (metadata.get("profile") != profile["id"] or metadata.get("release") != version
            or metadata.get("manifest_sha256") != manifest_sha256
            or metadata.get("asset_sha256") != profile["files"]["zip"]["sha256"]
            or metadata.get("candidate_sha256") != hashlib.sha256(candidate).hexdigest()
            or metadata.get("legacy_sha256") not in (None, LEGACY_SHA256)
            or metadata.get("target") != manifest["target"]
            or metadata.get("hardware") != parsed["sourceHardware"]
            or metadata.get("role") != parsed["role"]
            or metadata.get("app_base") != identity.app_base
            or metadata.get("softdevice_fwid") != identity.softdevice_fwid
            or metadata.get("stock_legacy") != stock_legacy
            or (resource / "BootloaderMigrationResource.bin").read_bytes() != candidate):
        raise ValueError("embedded bootloader build resource differs from its pinned release")
    with zipfile.ZipFile(directory / "firmware.zip") as package:
        entry = json.loads(package.read("manifest.json"))["manifest"]["application"]
        application = package.read(entry["bin_file"])
    manifest["embedded_bootloader"] = qualify_application(
        manifest["target"], application, version, profile, candidate, identity, stock_legacy,
        metadata.get("legacy_sha256"))
    manifest_path.write_text(json.dumps(manifest, indent=2, sort_keys=True) + "\n")
    return manifest["embedded_bootloader"]


def qualify_application(target, application, version, profile, candidate, identity,
                        stock_legacy, legacy_sha256=None):
    """Check the actual packaged bytes for both direct and paired builds."""
    if version in INSTALLER_VERSIONS:
        from nrf52_installer import verify
        verify(application, profile["id"], version)
    body, _ = parse_endf(application)
    app_identity = parse_endf_ident(application)
    layout = parse_nrf52_layout(application)
    offset = body.find(candidate)
    if (not app_identity or app_identity.target_id != target_id_for_env(target)
            or not layout or layout.app_base != identity.app_base
            or len(application) > layout.linked_app_end - layout.app_base
            or offset < 0 or offset % 4 or body.find(candidate, offset + 1) >= 0
            or offset + BOOT_SIZE > len(body)
            or ("BL embedded " + version).encode("ascii") not in body):
        raise ValueError("packaged application lacks the complete aligned embedded bootloader or activation code")
    # Do not promote a copied JSON claim into legacy-update qualification. The
    # entire ordered hash table must exist in the EndF-verified application body
    # outside the replacement bootloader, not in its trailer or a sidecar file.
    stock_hashes = b"".join(bytes.fromhex(item["image_sha256"]) for item in stock_legacy)
    stock_offset = body.find(stock_hashes) if stock_hashes else None
    if stock_hashes and (stock_offset < 0 or stock_offset % 4
            or body.find(stock_hashes, stock_offset + 1) >= 0
            or not (stock_offset + len(stock_hashes) <= offset
                    or stock_offset >= offset + BOOT_SIZE)):
        raise ValueError("packaged application lacks its exact reviewed stock bootloader hash table")
    result = {
        "release": version, "profile": profile["id"],
        "candidate_sha256": hashlib.sha256(candidate).hexdigest(),
        "asset_sha256": profile["files"]["zip"]["sha256"],
        "manifest_sha256": catalog_settings(version)[2],
        "legacy_sha256": legacy_sha256,
        "stock_legacy": stock_legacy, "stock_legacy_offset": stock_offset,
        "app_offset": offset, "image_bytes": BOOT_SIZE,
        "activation": "ota bootloader update",
        "automatic_delay_seconds": 70,
    }
    if version != VERSION:
        result["hardware_tested"] = False
    return result


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("directory", type=Path)
    parser.add_argument("manifest", type=Path)
    args = parser.parse_args()
    try:
        result = qualify(args.directory, args.manifest)
    except (OSError, ValueError, KeyError, zipfile.BadZipFile) as exc:
        parser.exit(1, f"Embedded bootloader qualification failed: {exc}\n")
    print(f"Verified embedded OTAFIX {result['release']}: {result['profile']}; {result['image_bytes']} bytes")
