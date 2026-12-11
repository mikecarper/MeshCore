"""Exercise the Windows compiler aliases and Git Bash build locks without PlatformIO."""

import os
from pathlib import Path
import runpy
import subprocess
import sys
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[1]
LOCK = ROOT / "scripts/windows_build_lock.py"
FRAMEWORK = ROOT / "scripts/windows_short_esp32_framework.py"


@unittest.skipUnless(os.name == "nt", "native Windows filesystem tests")
class WindowsFirmwareBuildTests(unittest.TestCase):
    def test_checkout_and_package_locks_follow_the_build_pipe(self):
        with tempfile.TemporaryDirectory(prefix="build lock ") as directory:
            paths = [Path(directory) / name for name in ("checkout", "packages")]
            command = [sys.executable, str(LOCK)]
            with subprocess.Popen(command + paths, stdin=subprocess.PIPE,
                                  stdout=subprocess.PIPE, text=True) as owner:
                try:
                    self.assertEqual(owner.stdout.readline().strip(), "locked")
                    for path in paths:
                        retry = subprocess.run(command + [path], input="", text=True,
                                               capture_output=True, timeout=10)
                        self.assertNotEqual(retry.returncode, 0)
                        self.assertIn("Cannot acquire build lock", retry.stderr)
                finally:
                    owner.stdin.close()
                self.assertEqual(owner.wait(timeout=10), 0)
            subprocess.run(command + paths, input="", text=True, capture_output=True,
                           check=True, timeout=10)

    def test_switching_frameworks_does_not_retarget_another_build(self):
        class Platform:
            def __init__(self, framework):
                self.framework = framework

            def get_package_dir(self, name):
                if name == "framework-arduinoespressif32":
                    return str(self.framework)
                return "toolchain"

        class Env:
            def __init__(self, framework):
                self.platform = Platform(framework)

            def PioPlatform(self):
                return self.platform

            def subst(self, value):
                return str(project)

        with tempfile.TemporaryDirectory(prefix="V4 build ") as directory:
            project = Path(directory)
            frameworks = [project / "packages" / ("framework-arduinoespressif32@src-" + key)
                          for key in ("one", "two")]
            for framework in frameworks:
                framework.mkdir(parents=True)
            aliases = []
            for framework in [*frameworks, frameworks[0]]:
                env = Env(framework)
                runpy.run_path(str(FRAMEWORK), init_globals={"Import": lambda _: None, "env": env})
                alias = Path(env.platform.get_package_dir("framework-arduinoespressif32"))
                self.assertLess(len(str(alias)), len(str(framework)))
                self.assertEqual(alias.resolve(), framework.resolve())
                self.assertEqual(env.platform.get_package_dir("other"), "toolchain")
                aliases.append(alias)
            self.assertNotEqual(aliases[0], aliases[1])
            self.assertEqual(aliases[0], aliases[2])
            self.assertEqual(aliases[1].resolve(), frameworks[1].resolve())


if __name__ == "__main__":
    unittest.main()
