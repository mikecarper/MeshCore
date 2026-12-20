"""Generate paired OTAFIX installers from qualified, immutable ordinary packages."""

import binascii
from functools import lru_cache
import json
from pathlib import Path
import struct
import sys
import tempfile
import zipfile

import check_nrf52_uf2 as uf2
import firmware_memory_manifest as memory
import nrf52_embedded_bootloader as loader
import nrf52_installer as installer
from firmware_build_recipe import canonical_digest, recipe_record
from package_cascade_release import (embedded_stock_legacy_records, nrf52_sensor_profile,
                                     validate_manifest)
from qualify_nrf52_embedded_bootloader import qualify_application

sys.path.insert(0, str(loader.ROOT / "bin/uf2conv"))
import uf2conv


def read_application(path, softdevice):
    """Only repack the ordinary single-application Legacy DFU format we build."""
    with zipfile.ZipFile(path) as archive:
        if sorted(archive.namelist()) != ["firmware.bin", "firmware.dat", "manifest.json"]:
            raise ValueError("unexpected ordinary application ZIP contents")
        manifest = json.loads(archive.read("manifest.json"))
        data = archive.read("firmware.bin")
        packet = archive.read("firmware.dat")
    crc = binascii.crc_hqx(data, 0xffff)
    init = dict(device_type=0x52, device_revision=0xffff, application_version=0xffffffff,
                softdevice_req=[softdevice], firmware_crc16=crc)
    expected = dict(bin_file="firmware.bin", dat_file="firmware.dat", init_packet_data=init)
    if (manifest != {"manifest": {"application": expected, "dfu_version": 0.5}}
            or packet != struct.pack("<HHIHHH", 0x52, 0xffff, 0xffffffff, 1, softdevice, crc)):
        raise ValueError("application DFU metadata, SoftDevice or CRC mismatch")
    return data, manifest, packet


def write_application(path, data, manifest, packet, base):
    crc = binascii.crc_hqx(data, 0xffff)
    manifest["manifest"]["application"]["init_packet_data"]["firmware_crc16"] = crc
    # A fixed archive timestamp keeps a resumed package byte-identical.
    with zipfile.ZipFile(path, "w") as archive:
        archive.writestr(zipfile.ZipInfo("manifest.json"), json.dumps(manifest, indent=4, sort_keys=True))
        archive.writestr(zipfile.ZipInfo("firmware.dat"), packet[:-2] + struct.pack("<H", crc))
        archive.writestr(zipfile.ZipInfo("firmware.bin"), data)
    blocks = path.with_suffix(".uf2")
    previous = uf2conv.appstartaddr, uf2conv.familyid
    try:
        uf2conv.appstartaddr, uf2conv.familyid = base, uf2.APP_FAMILY
        blocks.write_bytes(uf2conv.convert_to_uf2(data))
    finally:
        uf2conv.appstartaddr, uf2conv.familyid = previous
    if uf2.check_application_pair(blocks, path) != (base, base + len(data)):
        raise ValueError("installer occupies an unexpected flash range")


def combine(app, package, profile, version):
    ml = installer.ml
    layout, ident = ml.parse_nrf52_layout(app), ml.parse_endf_ident(app)
    trailer = ml.ENDF_LEN + ml.NRF52_LAYOUT_LEN + len(ml.INSTALLER_MARKER)
    pins = installer.pins_for(version)[profile]
    if (not layout or not ident or ml.permanent_application(app) != app
            or app[-trailer:][:len(ml.INSTALLER_MARKER)] != ml.INSTALLER_MARKER
            or any(bytes.fromhex(digest) not in app for digest in pins.values())):
        raise ValueError("ordinary firmware lacks its exact installer pins or layout")
    combined = installer.stamp(app[:-trailer], layout, ident, package)
    if installer.verify(combined, profile, version) != app:
        raise ValueError("installer changed the permanent OTA application")
    return combined


def package_one(record, destination, version, catalog, get_payload):
    original = record["manifest"]
    target, artifact = original["target"], original["artifact_target"]
    sensor = nrf52_sensor_profile(original)
    if (not sensor or artifact != target + "-" + sensor + "-ota"
            or original["platform"] != "NRF52_PLATFORM" or original.get("embedded_bootloader")):
        raise ValueError(f"{artifact}: expected a qualified ordinary nRF52 sensor profile")
    source, = (p for p in record["files"] if p.suffix == ".zip")
    report = memory.validate_package(source.with_suffix(""))
    if (report["target"], report["artifact_target"]) != (target, artifact):
        raise ValueError(f"{artifact}: RAM report belongs to a different target")
    manifest = json.loads(source.with_suffix(".capabilities.json").read_bytes())
    if manifest != {k: v for k, v in original.items() if k != "runtime_ram"}:
        raise ValueError(f"{artifact}: ordinary qualification changed")
    profile, parsed = loader.select_profile(catalog, target)
    candidate, identity, package = get_payload(profile["id"])
    base, _ = uf2.check_application_pair(source.with_suffix(".uf2"), source)
    if base != identity.app_base:
        raise ValueError(f"{artifact}: ordinary application base differs from bootloader")
    app, dfu, packet = read_application(source, identity.softdevice_fwid)
    combined = combine(app, package, profile["id"], version)
    manifest["embedded_bootloader"] = qualify_application(
        target, combined, version, profile, candidate, identity,
        embedded_stock_legacy_records(profile, parsed))
    variant = target + "-with-bootloader-" + version + "-" + sensor + "-ota"
    path = destination / source.name.replace(artifact, variant, 1)
    write_application(path, combined, dfu, packet, base)
    if read_application(path, identity.softdevice_fwid)[0] != combined:
        raise ValueError("installer DFU readback failed")

    manifest["artifact_target"] = variant
    manifest["capabilities"].append("bootloader.embedded")
    manifest["verification"].append(dict(capability="bootloader.embedded", present=True,
                                         evidence="BL embedded " + version, source="packaged application"))
    for notice in manifest.get("third_party_notices", []):
        name = notice["file"]
        if name not in record["notices"] or Path(name).name != name or not name.startswith(source.stem + "."):
            raise ValueError("unqualified ordinary firmware notice")
        notice["file"] = name.replace(artifact, variant, 1)
        (destination / notice["file"]).write_bytes((source.parent / name).read_bytes())
    manifest["build_recipe"] = recipe_record(canonical_digest({
        "format": "otafix-paired-v1", "ordinary": manifest["build_recipe"],
        "inputs": report["files"], "installer": manifest["embedded_bootloader"],
    }))
    validate_manifest(manifest)
    path.with_suffix(".capabilities.json").write_text(json.dumps(manifest, indent=2, sort_keys=True) + "\n")
    # The application and ELF are unchanged. Bind their RAM report to the
    # verified, larger transport files only after comparing the permanent bytes.
    stem = path.with_suffix("")
    report.update(artifact_target=variant, files={f.name: memory.digest(f) for f in memory.artifact_files(stem)})
    path.with_suffix(".memory.json").write_text(json.dumps(report, indent=2) + "\n")
    memory.validate_package(stem)


def package_installers(records, targets, reduced_only, output, version):
    from parallel_release_workers import merge_worker_outputs
    catalog = loader.load_manifest(version=version)
    cache = loader.ROOT / ".pio/otafix-cache"
    bundle = loader.cached_asset(installer.bundle_asset(version), cache)
    profiles = {p["id"]: p for p in catalog["profiles"]}

    @lru_cache(maxsize=None)
    def payload(name):
        profile = profiles[name]
        image, identity = loader.validate_candidate_zip(
            loader.download_zip(profile, cache, version), profile, version=version)
        package = installer.package_for(name, bundle, version)
        if package[installer.PACKAGE_HEADER:-5] != image:
            raise ValueError(f"{name}: signed installer differs from pinned bootloader ZIP")
        return image, identity, package

    count = 0
    output.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=output.parent, prefix=".installers-") as temp:
        for record in records:
            manifest = record["manifest"]
            target = manifest["target"]
            if target not in targets or (target in reduced_only and nrf52_sensor_profile(manifest) == "full"):
                continue
            package_one(record, Path(temp), version, catalog, payload)
            count += 1
        merge_worker_outputs([Path(temp)], output)
    print(f"Packaged {count} OTAFIX {version} installers from qualified ordinary firmware", flush=True)
