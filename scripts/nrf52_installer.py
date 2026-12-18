"""OTAFIX 2.4.18 combined installers. Keep the permanent application byte-identical."""
from pathlib import Path
import hashlib
import io
import json
import sys
import zipfile

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools/mota"))
import motalib as ml

BUNDLE = "OTAFIX-2.4.18-bootloader-mota.zip"
BUNDLE_SHA256 = "c8f3716997d192e19005e2b833832c569fb3d2e0335f4c4fd64957bcc9392a8e"
BUNDLE_URL = ("https://github.com/mikecarper/Adafruit_nRF52_Bootloader_OTAFIX/"
              "releases/download/v0.11.0-OTAFIX2.4.18/" + BUNDLE)
BUNDLE_ASSET = {"name": BUNDLE, "size": 906284, "sha256": BUNDLE_SHA256, "url": BUNDLE_URL}
# Independent pins let ordinary builds compile completely offline. The optional
# download contains the already signed packages for all 23 boards.
PINS = json.loads(Path(__file__).with_name("otafix_2_4_18_hashes.json").read_text())
PAD = b"\xff" * 3
PACKAGE_HEADER = 365


def package_for(profile, data):
    with zipfile.ZipFile(io.BytesIO(data)) as z:
        package = z.read(f"mota/update-{profile}_bootloader-v0.11.0-OTAFIX2.4.18.mota")
    check_package(package, profile)
    return package


def check_package(package, profile):
    pin = PINS[profile]
    if (len(package) != ml.INSTALLER_PACKAGE_LEN
            or hashlib.sha256(package).hexdigest() != pin["package"]
            or hashlib.sha256(package[PACKAGE_HEADER:-5]).hexdigest() != pin["image"]):
        raise ValueError("wrong or damaged signed OTAFIX installer package")


def stamp(code, layout, ident, package=None):
    """Pad *before* MCTail18. DFU and UF2 then record the same complete size."""
    record = ml.build_nrf52_layout(layout)
    padding = (-(len(code) + 8 + len(record) + ml.ENDF_LEN + ml.INSTALLER_TAIL_LEN)) % 256
    body = code + b"\xff" * padding + ml.INSTALLER_MARKER + record
    app = body + ml.build_endf(body, ident)
    if package is None:
        return app
    if len(package) != ml.INSTALLER_PACKAGE_LEN:
        raise ValueError("invalid OTAFIX installer size")
    combined = app + PAD + package + PAD + record
    return combined + ml.build_endf(combined, ident)


def verify(image, profile):
    app = ml.permanent_application(image)
    if len(app) == len(image):
        raise ValueError("missing OTAFIX installer tail")
    check_package(image[len(app)+3:len(app)+3+ml.INSTALLER_PACKAGE_LEN], profile)
    return app
