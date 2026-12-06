"""Locate and verify the pinned RadioLib sources used by the transport tests."""

import hashlib
import json
import os
from pathlib import Path
import re
import subprocess


ROOT = Path(__file__).resolve().parents[1]
ARCHIVE = re.compile(r"https://github\.com/jgromes/RadioLib/archive/([0-9a-f]{40})\.tar\.gz")
# SHA-256 of the upstream files exercised by the transport tests.
TRANSPORT_DIGESTS = {
    "src/Module.cpp": "6899ee39319d95fe48289b3756ed00455501456d504425ab5ca7b561272ddc05",
    "src/Hal.cpp": "47bd7ed96b171446ae1d34983f491c7c0c9dddb34beaf42781cd091baeeb296c",
    "src/modules/LR11x0/LR_common.cpp": "21d817b68642d8e92e5cf3ebfb40c8b2abe414875edc0b18b8ea40fa93d28f00",
    "src/modules/LR11x0/LR11x0.cpp": "14872dfb9e9404899559cbc77fa3c174f0a5a87729dc7f37146758063cb21a7d",
    "src/modules/LR2021/LR2021.cpp": "7662c16d8a2e4d10cd1fee7d5910a85a5a246d79f3c76586195af16a2fbbbfa9",
    "src/modules/SX126x/SX126x_commands.cpp": "11b61c1c892cb84e04221bc0a4abc9ffbd2a69ddb753eb4a93121b0bceec2904",
    "src/modules/SX126x/SX126x.cpp": "b4b82318bd68b45bfb1832698a7f33f2a0a22b5f50e0d0fdbff1a9fd87033b87",
}


def pinned_source():
    dependency = ARCHIVE.search((ROOT / "platformio.ini").read_text())
    candidates = sorted((ROOT / ".pio/libdeps").glob("*/RadioLib"))
    if installed := os.environ.get("MESH_TEST_RADIOLIB_DIR"):
        candidates.insert(0, Path(installed))
    for candidate in candidates:
        if (candidate / ".git").exists():
            revision = subprocess.run(["git", "-C", str(candidate), "rev-parse", "HEAD"],
                                      capture_output=True, text=True)
            if revision.returncode or revision.stdout.strip() != dependency[1]:
                continue
        else:
            metadata = candidate / ".piopm"
            if not metadata.is_file() or json.loads(metadata.read_text())["spec"]["uri"] != dependency[0]:
                continue
        for source, expected in TRANSPORT_DIGESTS.items():
            actual = hashlib.sha256((candidate / source).read_bytes()).hexdigest()
            if actual != expected:
                raise AssertionError(f"Pinned RadioLib transport source differs: {candidate / source}")
        return candidate / "src"
    return None
