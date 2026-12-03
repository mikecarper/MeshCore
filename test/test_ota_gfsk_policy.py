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
  static_assert(Speeds[1].bitRate == 150000 && Speeds[2].bitRate == 300000, "fast levels");
  assert(isProfile(869.525f, 234.3f, 0, 0));
  assert(!isProfile(869.525f, 250.0f, 0, 0));
  assert(isProfile(864.100f, 234.3f, 0, 0));
  assert(!isProfile(864.100f, 467.0f, 0, 0));
  assert(!isProfile(433.175f, 467.0f, 0, 0));
  assert(!isProfile(869.525f, 467.0f, 0, 0));
  assert(findProfile(433.175f, 187.2f, 0, 0)->id == 1);
  assert(findProfile(864.100f, 187.2f, 0, 0)->id == 2);
  assert(findProfile(915.000f, 187.2f, 0, 0)->id == 3);
  assert(fastestSpeed(*statusProfile("get ota.gfsk 433"))->bitRate == 150000);
  assert(statusProfile("get ota.gfsk 864")->airtimeLimit == 3600);
  assert(statusProfile("get ota.gfsk 915")->airtimeLimit == 0);
  assert(fastestSpeed(*statusProfile("get ota.gfsk"))->bitRate == 150000);
  assert(fastestSpeed(*statusProfile("get ota.gfsk 864"))->level == 2);
  assert(fastestSpeed(*statusProfile("get ota.gfsk 915"))->level == 3);
  assert(fastestSpeed(Profiles[3].levels & (levelBit(1) | levelBit(2)))->level == 2);
  assert(!fastestSpeed(0));
  assert(!qualifiedSpeed(Profiles[2].levels, 467.0f));
  assert(!qualifiedSpeed(Profiles[3].levels & (levelBit(1) | levelBit(2)), 467.0f));
  assert(!statusProfile("get ota.gfsk 916"));
  assert(trackedBand(433.600f, 125.0f)->id == 1);
  assert(trackedBand(864.900f, 250.0f)->id == 2);
  assert(!trackedBand(915.000f, 187.2f));
  assert(overlapsBand(869.618f, 62.5f));
  assert(!overlapsBand(868.000f, 500.0f));
  assert(airtimeMs(192, Speeds[0]) == 21);
  assert(airtimeMs(192, Speeds[1]) == 11);
  assert(airtimeMs(192, Speeds[2]) == 6);

  Airtime eu864, eu433;
  assert(eu864.reserve(5000, 3600, true, 0, Profiles[2].airtimeLimit));
  assert(!eu864.reserve(9000, 1, true, 0, Profiles[2].airtimeLimit));
  assert(eu433.reserve(9000, 3600, true, 0, Profiles[1].airtimeLimit));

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
                            '-DMESH_OTA_GFSK_EU_QUALIFIED=150000', '-DMESH_OTA_GFSK_QUALIFIED_PR_PROFILES=7',
                            '-DMESH_OTA_GFSK_QUALIFIED_LEVEL2_PROFILES=7', '-DMESH_OTA_GFSK_QUALIFIED_915_300=1',
                            '-I', str(ROOT / 'src'),
                            '-x', 'c++', '-', '-o', str(binary)], input=source,
                           text=True, check=True)
            subprocess.run([str(binary)], check=True)


if __name__ == '__main__':
    unittest.main()
