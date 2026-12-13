"""Reproduce a fresh PlatformIO environment with two libraries named SD."""
from pathlib import Path
import sys
from types import SimpleNamespace
import unittest
from unittest.mock import Mock

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "scripts"))
from esp32_framework_sd import select_framework_sd


class FrameworkSDTest(unittest.TestCase):
    def test_only_framework_sd_reaches_normal_compatibility_checks(self):
        root = ROOT / ".pio" / "packages" / "framework-arduinoespressif32"
        env = Mock()
        env.PioPlatform.return_value.get_package_dir.return_value = str(root)
        original = env.IsCompatibleLibBuilder
        select_framework_sd(env)
        check, name = env.AddMethod.call_args.args
        self.assertEqual(name, "IsCompatibleLibBuilder")
        generic = SimpleNamespace(name="SD", path=ROOT / ".pio/libdeps/tdeck/SD")
        self.assertFalse(check(env, generic))
        original.assert_not_called()
        for lib in (SimpleNamespace(name="SD", path=root / "libraries/SD"),
                    SimpleNamespace(name="SD_MMC", path=root / "libraries/SD_MMC"),
                    SimpleNamespace(name="Other", path=ROOT / "lib/Other")):
            for allowed in (True, False):
                original.return_value = allowed
                self.assertIs(check(env, lib), allowed)
                original.assert_called_with(lib)

    def test_hook_is_scoped_to_esp32(self):
        config = (ROOT / "platformio.ini").read_text()
        hook = "pre:scripts/esp32_framework_sd.py"
        self.assertEqual(config.count(hook), 1)
        self.assertIn(hook, config.split("[esp32_base]", 1)[1].split("\n[", 1)[0])


if __name__ == "__main__":
    unittest.main()
