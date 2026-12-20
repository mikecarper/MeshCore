"""First-build compiler cache setup. No network or PlatformIO needed."""

import hashlib
import io
import os
from pathlib import Path
import subprocess
import sys
import tarfile
import tempfile
import time
import unittest
from unittest import mock
import zipfile

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "scripts"))
import install_ccache as setup


class BuildEnvironment(dict):
    def PrependENVPath(self, name, directory):
        self["ENV"][name] = directory + os.pathsep + self["ENV"][name]


class CcacheSetupTests(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        self.child = BuildEnvironment(ENV={"PATH": str(self.root / "empty")})
        for patch in (
            mock.patch.dict(os.environ, {"XDG_CACHE_HOME": temp.name}, clear=True),
            mock.patch.object(setup.platform, "system", return_value="Linux"),
            mock.patch.object(setup.platform, "machine", return_value="x86_64"),
            mock.patch.object(setup.shutil, "disk_usage", return_value=mock.Mock(free=30 << 30)),
        ):
            patch.start()
            self.addCleanup(patch.stop)
        fetch = mock.patch.object(setup.urllib.request, "urlopen", side_effect=OSError("offline"))
        self.fetch = fetch.start()
        self.addCleanup(fetch.stop)

    def test_official_archives_follow_host_architecture(self):
        for system, machine in [("Linux", "amd64"), ("Linux", "arm64"), ("Linux", "s390x"),
                                ("Linux", "riscv64"), ("Darwin", "x86_64"), ("Darwin", "arm64"),
                                ("Windows", "AMD64")]:
            name = setup.archive_for(system, machine)
            self.assertRegex(setup.ARCHIVES[name], r"^[0-9a-f]{64}$")
        self.assertIsNone(setup.archive_for("Linux", "armv7l"))
        self.assertIsNone(setup.archive_for("Windows", "ARM64"))

    def test_existing_disabled_offline_and_low_disk_skip_setup(self):
        initial = self.child["ENV"].copy()
        with mock.patch.object(setup.shutil, "which", return_value="ccache"):
            setup.prepare(self.child)
        for key, value in [("CCACHE_DISABLE", "1"), ("MESHCORE_CCACHE_AUTO_INSTALL", "0")]:
            with mock.patch.dict(os.environ, {key: value}):
                setup.prepare(self.child)
        with mock.patch.object(setup.shutil, "disk_usage", return_value=mock.Mock(free=1)):
            setup.prepare(self.child)
        self.fetch.assert_not_called()
        self.assertEqual(self.child["ENV"], initial)

    def test_offline_or_failed_install_is_throttled_across_workers(self):
        setup.prepare(self.child)
        setup.prepare(self.child)
        self.fetch.assert_called_once()
        marker, = self.root.rglob("attempt")
        yesterday = time.time() - 86401
        os.utime(marker, (yesterday, yesterday))
        setup.prepare(self.child)
        self.assertEqual(self.fetch.call_count, 2)
        self.assertEqual(list(self.root.rglob("ccache")), [])

    def test_invalid_download_is_never_executed(self):
        self.fetch.side_effect = None
        self.fetch.return_value = io.BytesIO(b"wrong archive")
        with mock.patch.object(setup.subprocess, "run") as run:
            setup.prepare(self.child)
        run.assert_not_called()
        self.assertEqual(list(self.root.rglob("ccache")), [])

    def test_install_and_reuse_only_the_verified_tool(self):
        name = setup.archive_for("Linux", "x86_64")
        data = io.BytesIO()
        with tarfile.open(fileobj=data, mode="w:gz") as archive:
            for path in ["release/ccache", "../unwanted"]:
                member = tarfile.TarInfo(path)
                member.size = 4
                archive.addfile(member, io.BytesIO(b"tool"))
        self.fetch.side_effect = None
        self.fetch.return_value = io.BytesIO(data.getvalue())
        version = f"ccache version {setup.VERSION}\n".encode()
        with mock.patch.dict(setup.ARCHIVES, {name: hashlib.sha256(data.getvalue()).hexdigest()}), \
                mock.patch.object(setup.subprocess, "run", return_value=mock.Mock(stdout=version)) as run:
            setup.prepare(self.child)
            second = BuildEnvironment(ENV={"PATH": str(self.root / "empty")})
            with mock.patch.dict(os.environ, {"MESHCORE_CCACHE_AUTO_INSTALL": "0"}):
                setup.prepare(second)
            run.assert_called_once()
        self.fetch.assert_called_once()
        self.assertEqual(self.child, second)
        tool = Path(self.child["ENV"]["PATH"].split(os.pathsep)[0]) / "ccache"
        self.assertEqual(tool.read_bytes(), b"tool")
        self.assertTrue(os.access(tool, os.X_OK))
        self.assertEqual(list(self.root.rglob("unwanted")), [])
        self.assertEqual(list(self.root.rglob("attempt")), [])

    def test_windows_zip_extracts_executable_only_and_checks_version(self):
        archive = setup.archive_for("Windows", "AMD64")
        data = io.BytesIO()
        with zipfile.ZipFile(data, "w") as package:
            package.writestr("ccache/ccache.exe", b"binary")
        self.fetch.side_effect = None
        self.fetch.return_value = io.BytesIO(data.getvalue())
        with mock.patch.dict(setup.ARCHIVES, {archive: hashlib.sha256(data.getvalue()).hexdigest()}), \
                mock.patch.object(setup.subprocess, "run", return_value=mock.Mock(stdout=b"unexpected")):
            with self.assertRaisesRegex(ValueError, "version"):
                setup.install(self.root, archive)
        self.assertFalse((self.root / "ccache.exe").exists())

    def test_build_hook_orders_setup_before_compilation_only(self):
        body = r'''
source build_legacy.sh
pio() { printf '%s' "${PLATFORMIO_EXTRA_SCRIPTS:-none}"; }
command() { if [[ $1 = -v && $2 = ccache ]]; then return 1; fi; builtin command "$@"; }
run_pio_with_size_detection "$1"
'''
        for operation, disabled, expected in [
                ("run", "", "pre:scripts/install_ccache.py\npre:scripts/firmware_ccache.py"),
                ("run", "1", "none"), ("pkg", "", "none")]:
            env = dict(os.environ, CCACHE_DISABLE=disabled)
            result = subprocess.run(["bash", "-c", body, "probe", operation], cwd=ROOT,
                                    env=env, check=True, capture_output=True, text=True)
            self.assertEqual(result.stdout.strip(), expected)


if __name__ == "__main__":
    unittest.main()
