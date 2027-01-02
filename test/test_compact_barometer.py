"""Check both Adafruit pressure types and the Pa versus hPa altitude inputs."""

from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[1]


class CompactBarometerTest(unittest.TestCase):
    def test_pressure_and_altitude_from_one_sample(self):
        compiler = shutil.which("g++") or shutil.which("clang++")
        if not compiler:
            self.skipTest("host C++ compiler required")
        source = r'''
#include "CompactBarometer.h"
#include <cassert>

struct Telemetry {
  float pressure, altitude;
  void addBarometricPressure(uint8_t ch, float value) { assert(ch == 7); pressure = value; }
  void addAltitude(uint8_t ch, float value) { assert(ch == 7); altitude = value; }
};

int main() {
  assert(mesh::barometerAltitude(0.0f) == 44330.0f);
  assert(isnan(mesh::barometerAltitude(-1.0f)));
  assert(isnan(mesh::barometerAltitude(NAN)));
  assert(mesh::barometerAltitude(INFINITY) == -INFINITY);
  for (int32_t pa = 30000; pa <= 110000; ++pa) {
    Telemetry bmp085{}, sensor280{};
    mesh::addBarometerSample(bmp085, 7, pa, 1013.25f);
    mesh::addBarometerSample(sensor280, 7, pa + 0.25f, 1013.25f);
    assert(bmp085.pressure == pa / 100);
    assert(sensor280.pressure == (pa + 0.25f) / 100);
    // The BMP085 driver uses Pa for sea level, the 280 drivers use hPa.
    const float a = 44330.0 * (1.0 - pow(pa / 101325.0f, 0.1903));
    const float b = 44330.0 * (1.0 - pow(sensor280.pressure / 1013.25f, 0.1903));
    assert(fabs(bmp085.altitude - a) < 0.01);
    assert(fabs(sensor280.altitude - b) < 0.01);
  }
}
'''
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "barometer.cpp"
            path.write_text(source, encoding="utf-8")
            executable = path.with_suffix(".exe")
            for compact, standard in ((0, "c++11"), (1, "gnu++11")):
                with self.subTest(compact=compact):
                    subprocess.run([compiler, f"-std={standard}", "-Wall", "-Werror", "-O2",
                                    f"-DMESH_COMPACT_RX_EXP={compact}", "-I",
                                    str(ROOT / "src/helpers/sensors"), str(path), "-o", str(executable)],
                                   check=True)
                    subprocess.run([str(executable)], check=True)


if __name__ == "__main__":
    unittest.main()
