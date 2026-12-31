"""Exercise fresh AGC defaults and each role's production interval getter."""
from pathlib import Path
import os
import re
import subprocess
import tempfile
import unittest
from test_radio_receive_contract import method

ROOT = Path(__file__).resolve().parents[1]

class AGCDefaultTests(unittest.TestCase):
    def test_new_preferences_disable_sx1262_timers_only(self):
        common = (ROOT / 'src/helpers/CommonCLI.h').read_text()
        companion = (ROOT / 'examples/companion_radio/NodePrefs.h').read_text()
        for role, header, prefs in (
            ('companion', 'examples/companion_radio/MyMesh.h', companion),
            ('repeater', 'examples/simple_repeater/MyMesh.h', common),
            ('room', 'examples/simple_room_server/MyMesh.h', common),
            ('sensor', 'examples/simple_sensor/SensorMesh.cpp', common),
        ):
            with self.subTest(role=role), tempfile.TemporaryDirectory(prefix='mesh-agc-default-') as tmp:
                field = re.search(r'uint8_t agc_reset_interval\s*=[^;]+;', prefs).group()
                signature = 'int SensorMesh::getAGCResetInterval() const' if role == 'sensor' else 'int getAGCResetInterval() const'
                getter = method((ROOT / header).read_text(), signature).replace('SensorMesh::', '').replace(' override', '')
                code = '#include <helpers/AGCDefaults.h>\n#include <cassert>\n#include <cstdint>\n#include <initializer_list>\nstruct Role { struct {' + field + '} _prefs;\n' + getter + '\n};\n'
                code += 'int main(){Role role; assert(role.getAGCResetInterval()==EXPECTED); for(uint8_t saved : {0,1,4,7,255}){role._prefs.agc_reset_interval=saved;assert(role.getAGCResetInterval()==saved*4000);}}\n'
                cpp, binary = Path(tmp) / 'test.cpp', Path(tmp) / 'test'
                cpp.write_text(code)
                for driver, expected in (('CustomSX1262', 0), ('WioTrackerL1Radio', 0),
                                         ('CustomSX1268', 16000), ('CustomLR2021', 16000)):
                    built = subprocess.run([os.environ.get('CXX', 'c++'), '-std=c++17', '-I'+str(ROOT/'src'), '-DRADIO_CLASS='+driver, '-DEXPECTED='+str(expected), '-Wall', '-Wextra', '-Werror', str(cpp), '-o', str(binary)], capture_output=True, text=True, timeout=60)
                    self.assertEqual(built.returncode, 0, built.stderr)
                    ran = subprocess.run([str(binary)], capture_output=True, text=True, timeout=10)
                    self.assertEqual(ran.returncode, 0, ran.stderr)

    def test_builds_inherit_the_role_default(self):
        for path in [ROOT / 'build_legacy.sh', *ROOT.glob('platformio*.ini')]:
            self.assertNotIn('DEFAULT_AGC_RESET_INTERVAL_SECONDS=16', path.read_text())
        source = (ROOT / 'examples/simple_repeater/MyMesh.cpp').read_text()
        self.assertIn('#ifdef DEFAULT_AGC_RESET_INTERVAL_SECONDS', source)

    def test_install_migration_and_custom_overrides(self):
        code = """
#include <helpers/AGCDefaults.h>
#include <cassert>
int main(){
  using namespace mesh;
  for (auto family : {LoRaRadioFamily::SX126x, LoRaRadioFamily::SX1268,
                      LoRaRadioFamily::LR1121, LoRaRadioFamily::SX127x}) {
    autoLoRaRxPowerSavingFamily() = family;
    bool sx = family == LoRaRadioFamily::SX126x;
    assert(agcDefaults::sx1262() == sx);
    for (unsigned ticks = 0; ticks <= 255; ++ticks) {
      const unsigned expected = !sx ? ticks : ticks == 0 || ticks == 4 ? 0 : ticks < 150 ? 150 : ticks;
      assert(agcDefaults::primary(ticks, 0) == expected);
      assert(agcDefaults::primary(ticks, agcDefaults::marker()) == ticks);
    }
  }
}
"""
        with tempfile.TemporaryDirectory() as tmp:
            cpp, binary = Path(tmp) / 'm.cpp', Path(tmp) / 'm'
            cpp.write_text('#include <initializer_list>\n'+code)
            subprocess.run([os.environ.get('CXX', 'c++'), '-std=c++17', '-I'+str(ROOT/'src'),
                            '-DMESH_RADIO_AUTO_FAMILY=1', str(cpp), '-o', str(binary)], check=True)
            subprocess.run([str(binary)], check=True)

if __name__ == '__main__':
    unittest.main()
