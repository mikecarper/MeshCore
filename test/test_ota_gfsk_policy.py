import pathlib
import subprocess
import tempfile
import unittest


ROOT = pathlib.Path(__file__).resolve().parents[1]


class OtaGfskPolicyTest(unittest.TestCase):
    def test_airtime_tracks_packet_ends_and_wraps(self):
        source = r'''
#include "helpers/ota/OtaGfsk.h"
#include <assert.h>
using namespace mesh::ota::gfsk;

int main() {
  static_assert(BitRate == 150000, "fast profile");
  assert(isProfile(869.525f, 234.3f, 0, 0));
  assert(!isProfile(869.525f, 250.0f, 0, 0));
  assert(!isProfile(864.100f, 234.3f, 0, 0));
  assert(overlapsBand(869.618f, 62.5f));
  assert(!overlapsBand(868.000f, 500.0f));
  assert(airtimeMs(192) == 11);

  Airtime budget;
  assert(budget.reserve(59999, 60, true));
  assert(budget.reserve(60059, AirtimeLimitMs - 60, true));
  assert(!budget.reserve(60059, 1, true));
  assert(!budget.reserve(3660059, 1, false));
  assert(budget.reserve(4020000, AirtimeLimitMs, false));
  assert(budget.reserve(4020000, AirtimeLimitMs, true));
  assert(!budget.reserve(4020000, 1, true));

  Airtime wrap;
  assert(wrap.reserve(UINT32_MAX - 15, AirtimeLimitMs, true));
  assert(!wrap.reserve(30, 1, true));
  assert(wrap.reserve(HourMs + AirtimeLimitMs + 120000, 1, false));

  Airtime beforeReboot, afterReboot;
  assert(beforeReboot.reserve(424242, AirtimeLimitMs, true, CreditLifetimeMs));
  assert(afterReboot.restore(beforeReboot.snapshot(), 15));
  assert(!afterReboot.reserve(HourMs + 15, 1, false));
  assert(afterReboot.reserve(HourMs + CreditLifetimeMs + AirtimeLimitMs + 120000, 1, false));
}
'''
        with tempfile.TemporaryDirectory() as directory:
            binary = pathlib.Path(directory) / 'test'
            subprocess.run(['c++', '-std=c++11', '-Wall', '-Wextra', '-Werror',
                            '-DMESH_OTA_GFSK_EU_QUALIFIED=150000', '-I', str(ROOT / 'src'),
                            '-x', 'c++', '-', '-o', str(binary)], input=source,
                           text=True, check=True)
            subprocess.run([str(binary)], check=True)


if __name__ == '__main__':
    unittest.main()
