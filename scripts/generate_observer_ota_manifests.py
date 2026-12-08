#!/usr/bin/env python3
"""Generate an Observer channel's manifests, including Station G3 OTA aliases."""

import argparse
import json
import subprocess
import sys
from pathlib import Path
from urllib.parse import urlsplit

from station_g3_profiles import MARKER, canonical_target


LEGACY_TARGETS = (
    "Station_G3_ESP32_r2_repeater_observer_mqtt",
    "Station_G3_ESP32_r2_room_server_observer_mqtt",
)


def generate(generator, manifest_dir, bin_dir, static_path, base_version, build):
    # Keep regenerated aliases out of the flasher generator's prune budget.
    for legacy in LEGACY_TARGETS:
        (manifest_dir / f"{legacy}.json").unlink(missing_ok=True)
    subprocess.run([
        sys.executable, str(generator), "--prune", "--bin-dir", str(bin_dir),
        "--static-path", static_path, "--out-dir", str(manifest_dir),
        "--base-version", base_version, "--build", str(build),
        "--partsig-dir", str(bin_dir),
    ], check=True)

    aliases = {}
    for legacy in LEGACY_TARGETS:
        target = canonical_target(legacy)
        data = (manifest_dir / f"{target}.json").read_bytes()
        manifest = json.loads(data)
        url = manifest["file"]
        name = urlsplit(url).path.rsplit("/", 1)[-1]
        if (url != f"{static_path.rstrip('/')}/{name}"
                or not name.startswith(f"{target}-")
                or not name.endswith(".bin") or name.endswith("-merged.bin")):
            raise ValueError(f"{legacy} requires the same channel's {target} application")
        part_sig = (bin_dir / f"{target}.partsig").read_text(encoding="ascii").strip()
        if not part_sig or manifest.get("partSig") != part_sig:
            raise ValueError(f"{target} manifest needs the built partition signature")
        if MARKER.encode("ascii") + b"\0" not in (bin_dir / name).read_bytes():
            raise ValueError(f"{name} does not support automatic radio slot selection")
        aliases[legacy] = data

    # Older nodes still fetch the original filename. Serve the same manifest
    # bytes so they receive the regular role's image and inherit its OTA name.
    for legacy, data in aliases.items():
        (manifest_dir / f"{legacy}.json").write_bytes(data)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("generator", type=Path)
    parser.add_argument("--out-dir", type=Path, required=True)
    parser.add_argument("--bin-dir", type=Path, required=True)
    parser.add_argument("--static-path", required=True)
    parser.add_argument("--base-version", required=True)
    parser.add_argument("--build", type=int, required=True)
    args = parser.parse_args()
    generate(args.generator, args.out_dir, args.bin_dir, args.static_path,
             args.base_version, args.build)


if __name__ == "__main__":
    main()
