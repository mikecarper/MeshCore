"""Compile the internal ExtraFS compactor against the actual LittleFS v1 implementation."""
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
LFS = ROOT / "arch/stm32/Adafruit_LittleFS_stm32/src"


class CompanionCompactionTest(unittest.TestCase):
    def test_recovery_and_contents(self):
        with tempfile.TemporaryDirectory(prefix="mesh-dfu-compact-") as temp:
            work = Path(temp)
            flags = ["-g", "-fsanitize=address,undefined", "-fno-sanitize-recover=all",
                     "-fno-pie", "-no-pie", "-I", str(LFS)]
            objects = []
            for name in ("lfs", "lfs_util"):
                obj = work / (name + ".o")
                subprocess.run(["cc", "-std=c11", *flags, "-c",
                                str(LFS / "littlefs" / (name + ".c")), "-o", str(obj)],
                               check=True, timeout=60)
                objects.append(str(obj))
            binary = work / "test"
            subprocess.run(["c++", "-std=c++14", "-Wall", "-Wextra", "-Werror", *flags,
                            "-I", str(ROOT / "examples/companion_radio"),
                            str(ROOT / "test/fixtures/companion_dfu/compaction.cpp"),
                            *objects, "-o", str(binary)], check=True, timeout=60)
            subprocess.run([str(binary)], check=True, timeout=30)


if __name__ == "__main__":
    unittest.main()
