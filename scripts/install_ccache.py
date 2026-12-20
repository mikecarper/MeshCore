"""Provide a private ccache for firmware builds when none is on PATH."""

import hashlib
import http.client
import io
import os
from pathlib import Path
import platform
import shutil
import subprocess
import sys
import tarfile
import tempfile
import time
import urllib.request
import zipfile


# Official release assets and SHA-256 digests from
# https://github.com/ccache/ccache/releases/tag/v4.14.4
VERSION = "4.14.4"
ARCHIVES = {
    "linux-x86_64-musl-static.tar.xz": "fd8e69ccb112308b60e4d2af96dab4f862f92118d115a10510bd6bfd8f52285b",
    "linux-aarch64-musl-static.tar.xz": "d8b20d0a43eba8c22b83c6a22ab5f752493f9daf510fc5c1439231ec622b36fb",
    "linux-riscv64-musl-static.tar.xz": "ec96350ce9f17ddab6092a91d80e4044eb5505a43b7d36b62c0827456769a504",
    "linux-s390x-musl-static.tar.xz": "f8cf6cbb882f9897e294aa1af68d6f170f97b4360ad154acbe8cacb1708b0189",
    "darwin.tar.gz": "de1429cbcd37d761c5b01153aa99f6f7df7b9a6796d0bd6661bea72782954c72",
    "windows-x86_64.zip": "e3084bd3660319dd27d561edb95e33a926b11ca1617985ea50ed8a2ec24fe80e",
}


def archive_for(system, machine):
    machine = {"amd64": "x86_64", "arm64": "aarch64"}.get(machine.lower(), machine.lower())
    if system == "Linux":
        name = f"linux-{machine}-musl-static.tar.xz"
        return name if name in ARCHIVES else None
    if system == "Darwin" and machine in ("aarch64", "x86_64"):
        return "darwin.tar.gz"
    if system == "Windows" and machine == "x86_64":
        return "windows-x86_64.zip"
    return None


def download_binary(archive, executable):
    url = f"https://github.com/ccache/ccache/releases/download/v{VERSION}/ccache-{VERSION}-{archive}"
    with urllib.request.urlopen(url, timeout=15) as response:
        data = response.read(4 * 1024 * 1024 + 1)
    if hashlib.sha256(data).hexdigest() != ARCHIVES[archive]:
        raise ValueError("archive checksum mismatch")
    # Read only the executable. Never extract paths or links from an archive.
    if archive.endswith(".zip"):
        with zipfile.ZipFile(io.BytesIO(data)) as package:
            item, = [p for p in package.namelist() if Path(p).name == executable]
            return package.read(item)
    with tarfile.open(fileobj=io.BytesIO(data)) as package:
        item, = [p for p in package if p.isfile() and Path(p.name).name == executable]
        return package.extractfile(item).read()


def install(directory, archive):
    executable = "ccache.exe" if archive.endswith(".zip") else "ccache"
    target = directory / executable
    if target.is_file() and os.access(target, os.X_OK):
        return target
    if os.environ.get("MESHCORE_CCACHE_AUTO_INSTALL") == "0":
        return None
    directory.mkdir(mode=0o700, parents=True, exist_ok=True)
    # All checkouts and workers share the same attempt. A failed download
    # must not be repeated for every target in an offline matrix build.
    attempt = directory / "attempt"
    if attempt.exists() and time.time() - attempt.stat().st_mtime >= 86400:
        attempt.unlink(missing_ok=True)
    try:
        attempt.touch(exist_ok=False)
    except FileExistsError:
        return None
    print(f"Installing ccache {VERSION} for MeshCore builds", file=sys.stderr)
    with tempfile.TemporaryDirectory(dir=directory) as tmp:
        staged = Path(tmp) / executable
        staged.write_bytes(download_binary(archive, executable))
        staged.chmod(0o700)
        result = subprocess.run([str(staged), "--version"], capture_output=True,
                                check=True, timeout=5)
        if result.stdout.splitlines()[:1] != [f"ccache version {VERSION}".encode()]:
            raise ValueError("unexpected ccache version")
        staged.replace(target)
    attempt.unlink(missing_ok=True)
    return target


def prepare(build_env):
    child = build_env["ENV"]
    if os.environ.get("CCACHE_DISABLE") or shutil.which("ccache", path=child.get("PATH")):
        return
    archive = archive_for(platform.system(), platform.machine())
    if not archive:
        return
    try:
        parent = Path(os.environ.get("XDG_CACHE_HOME") or Path.home() / ".cache")
        tools = parent.resolve() / "meshcore" / "tools"
        tools.mkdir(mode=0o700, parents=True, exist_ok=True)
        reserve = 2 if os.environ.get("GITHUB_ACTIONS") == "true" else 20
        if shutil.disk_usage(tools).free < reserve * 1024**3:
            return
        target = install(tools / f"ccache-{VERSION}-{archive.split('.')[0]}", archive)
        if target:
            build_env.PrependENVPath("PATH", str(target.parent))
    except (OSError, ValueError, http.client.HTTPException, subprocess.SubprocessError,
            tarfile.TarError, zipfile.BadZipFile) as error:
        print(f"Optional ccache installation failed ({error}). Compiling directly.", file=sys.stderr)


if "Import" in globals():
    Import("env")  # noqa: F821
    prepare(env)  # noqa: F821
