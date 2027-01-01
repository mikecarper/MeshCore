"""OTAFIX combined installers. Keep the permanent application byte-identical."""
from functools import lru_cache
from pathlib import Path
import hashlib
import io
import json
import sys
import zipfile

from nrf52_embedded_bootloader import (INSTALLER_VERSION, REPOSITORY,
                                        STABLE_2_4_18, STABLE_2_4_19, STABLE_2_4_20, STABLE_2_4_21, STABLE_2_4_22, STABLE_2_4_25, STABLE_2_4_26)

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools/mota"))
import motalib as ml

BUNDLES = {
    STABLE_2_4_18: (906284, "c8f3716997d192e19005e2b833832c569fb3d2e0335f4c4fd64957bcc9392a8e"),
    STABLE_2_4_19: (909063, "b50f148f4fc5b837adc44bfbf4d77bf9f653bd6fa6f80b16006a0dbf5249af5a"),
    STABLE_2_4_20: (908601, "99535e970ce67f00b7f1e51096e6eb4ac2c8b5a7678862fb5942149083a8ea58"),
    STABLE_2_4_21: (912985, "40bbfaaa08c00e93b0550f119eeabec0abf93f4706203be0d66695b27ff7a74a"),
    STABLE_2_4_22: (913213, "963f1c95163ec1e076af64989339ba3db7a4e52eec7b56c85f94ff156b2e5f7e"),
    STABLE_2_4_25: (905543, "523b65061a74f625eabe5f5ac8cfc578403cb55c226cbeb7fda876206755e407"),
    STABLE_2_4_26: (1257108, "5941772a5980949bcf0ece6c93b459e9ce0a342e44d826ce012b35723460b875"),
}
PAD = b"\xff" * 3
PACKAGE_HEADER = 365


def bundle_asset(version):
    size, digest = BUNDLES[version]
    name = f"OTAFIX-{version}-bootloader-mota.zip"
    url = f"https://github.com/{REPOSITORY}/releases/download/v0.11.0-OTAFIX{version}/{name}"
    return {"name": name, "size": size, "sha256": digest, "url": url}


@lru_cache(maxsize=None)
def pins_for(version):
    # Ordinary builds must compile offline using the same pins as their installer.
    if version not in BUNDLES:
        raise ValueError("unsupported OTAFIX installer version")
    name = "otafix_" + version.replace(".", "_") + "_hashes.json"
    return json.loads(Path(__file__).with_name(name).read_text(encoding="ascii"))


def package_for(profile, data, version):
    with zipfile.ZipFile(io.BytesIO(data)) as z:
        package = z.read(f"mota/update-{profile}_bootloader-v0.11.0-OTAFIX{version}.mota")
    check_package(package, profile, version)
    return package


def check_package(package, profile, version):
    pin = pins_for(version)[profile]
    if (len(package) != ml.INSTALLER_PACKAGE_LEN
            or hashlib.sha256(package).hexdigest() != pin["package"]
            or hashlib.sha256(package[PACKAGE_HEADER:-5]).hexdigest() != pin["image"]):
        raise ValueError("wrong or damaged signed OTAFIX installer package")


def stamp(code, layout, ident, package=None, *, role=b""):
    """Pad before the optional role record and MCTail18 for both DFU and UF2."""
    if role and len(role) != 8:
        raise ValueError("invalid SD06 recovery record size")
    record = ml.build_nrf52_layout(layout)
    padding = (-(len(code) + len(role) + 8 + len(record) + ml.ENDF_LEN + ml.INSTALLER_TAIL_LEN)) % 256
    body = code + b"\xff" * padding + role + ml.INSTALLER_MARKER + record
    app = body + ml.build_endf(body, ident)
    if package is None:
        return app
    if len(package) != ml.INSTALLER_PACKAGE_LEN:
        raise ValueError("invalid OTAFIX installer size")
    combined = app + PAD + package + PAD + record
    return combined + ml.build_endf(combined, ident)


def verify(image, profile, version=INSTALLER_VERSION):
    app = ml.permanent_application(image)
    if len(app) == len(image):
        raise ValueError("missing OTAFIX installer tail")
    check_package(image[len(app)+3:len(app)+3+ml.INSTALLER_PACKAGE_LEN], profile, version)
    return app
