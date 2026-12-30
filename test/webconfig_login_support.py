"""Build extracted HTTP handlers with the same Crypto library as firmware."""
from pathlib import Path


def login_flags(source):
    if '#include "webconfig_login_client.h"' not in source:
        return []
    root = Path(__file__).resolve().parents[1]
    header = next((root / ".pio/libdeps").glob("*/Crypto/SHA256.h"), None)
    if not header:
        raise RuntimeError("Install rweather/Crypto@0.4.0 for WebConfig fixtures")
    return ["-I" + str(root / "test/fixtures"), "-I" + str(header.parent),
            *(str(header.parent / f) for f in ("Hash.cpp", "SHA256.cpp", "Crypto.cpp"))]
