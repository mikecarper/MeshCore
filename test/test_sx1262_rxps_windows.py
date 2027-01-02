"""Check what the production SX1262 wrapper actually sends to RadioLib."""
from pathlib import Path
import subprocess
import tempfile
import unittest

from cpp_source import body

ROOT = Path(__file__).resolve().parents[1]

HARNESS = r"""
#include <cassert>
#include <initializer_list>
#include <helpers/radiolib/SX1262RxPowerSaving.h>

using RadioLibIrqFlags_t = uint32_t;
enum { RADIOLIB_ERR_NONE, RADIOLIB_ERR_INVALID_SLEEP_PERIOD, RADIOLIB_ERR_INVALID_RX_PERIOD };
struct CustomSX1262 {
  uint8_t spreadingFactor = 7, timeout = 0;
  float bandwidthKhz = 62.5f;
  uint32_t rx = 0, sleep = 0;
  int16_t fail = 0;
  int16_t standby() { return 0; }
  int16_t stopRTC() { return 0; }
  int16_t setRxSymbolTimeout(uint8_t symbols) { timeout = symbols; return fail; }
  int16_t startReceiveDutyCycle(uint32_t r, uint32_t s, uint32_t flags, uint32_t mask) {
    assert(flags == 13 && mask == 12);
    rx = r;
    sleep = s;
    return 0;
  }
  int16_t startReceive() { assert(!timeout); return 0; }
};
struct Wrapper {
  CustomSX1262 radio;
  CustomSX1262* _radio = &radio;
  uint32_t _rx_ps_rx_us = 8000, _rx_ps_sleep_us = 20000, preamble = 32;
  bool _rxps_timeout_active = false;
  uint32_t currentPreambleLength() { return preamble; }
  uint32_t rxPowerSavingTransitionUs() { return 2600; }
  @METHODS@
  int16_t arm() {
    uint32_t r, s;
    int16_t status = armDutyCycle(13, 12, &r, &s);
    if (!status) assert(r == radio.rx && s == radio.sleep);
    return status;
  }
};

int main() {
  Wrapper w;
  assert(!w.arm());
  assert(w.radio.rx == 8016 && w.radio.sleep == 20000 && w.radio.timeout == 96);
  assert(!w.stopDutyCycleHardware() && !w.radio.timeout);
  assert(!w.arm() && !w.startContinuousReceive() && !w.radio.timeout);
  w.radio.fail = -123;
  assert(w.arm() == -123 && w.startContinuousReceive() == -123);
  w.radio.fail = 0;
  assert(!w.startContinuousReceive() && !w.radio.timeout);
  w.preamble = 64;
  assert(!w.arm() && w.radio.timeout == 0);
  w.preamble = 16;
  w._rx_ps_rx_us = 200000;
  assert(!w.arm() && w.radio.timeout == 0);
  w.radio.spreadingFactor = 12;
  assert(!w.arm() && w.radio.timeout == 96);
  w._rx_ps_sleep_us = 2601;
  assert(w.arm() == RADIOLIB_ERR_INVALID_SLEEP_PERIOD);
  w._rx_ps_sleep_us = 20000;
  w._rx_ps_rx_us = 0;
  assert(w.arm() == RADIOLIB_ERR_INVALID_RX_PERIOD);
  // Cascade USA, SX1262 with 1600 us TCXO startup, automatic P32 on air.
  for (int level : {6, 8, int(RX_POWERSAVING_OPTIMIZED)}) {
    w.radio.spreadingFactor = 7;
    w.preamble = 32;
    assert(recalcRxPowerSavingFromLevel(level, 7, 62.5f, 16, 0,
             &w._rx_ps_rx_us, &w._rx_ps_sleep_us, nullptr, nullptr, 2600));
    assert(!w.arm() && w.radio.timeout == 96);
    assert(w.radio.rx == (level == 6 ? 42016 : level == 8 ? 40016 : 8016));
    assert(w.radio.sleep == (level == 6 ? 11882 : level == 8 ? 15975 : 20000));
  }
  {
    // Allow the normal TCXO margin even when the wake delay is customized.
    uint32_t r, s;
    uint8_t level = 0;
    assert(recalcRxPowerSavingFromLevel(RX_POWERSAVING_OPTIMIZED, 5, 62.5f, 16,
                                        32, &r, &s, &level, nullptr, 4800));
    assert(level != RX_POWERSAVING_OPTIMIZED);
    assert(recalcRxPowerSavingFromLevel(RX_POWERSAVING_OPTIMIZED, 7, 62.5f, 16,
                                        96, &r, &s, &level));
    assert(level != RX_POWERSAVING_OPTIMIZED);
  }
  for (unsigned sf = 5; sf <= 8; ++sf) {
    const unsigned rx[] = {2000,6000,8000,16000}, sleep[] = {5000,8000,20000,40000};
    uint32_t r, s;
    uint8_t level;
    assert(recalcRxPowerSavingFromLevel(RX_POWERSAVING_OPTIMIZED, sf, 62.5f, 16, 32, &r, &s, &level));
    assert(r == rx[sf-5] && s == sleep[sf-5] && level == RX_POWERSAVING_OPTIMIZED);
    uint32_t other_r, other_s;
    assert(recalcRxPowerSavingFromLevel(RX_POWERSAVING_OPTIMIZED, sf, 125, 16, 32, &r, &s, &level));
    assert(recalcRxPowerSavingFromLevel(RX_POWERSAVING_BALANCED_LEVEL, sf, 125, 16, 32, &other_r, &other_s));
    assert(r == other_r && s == other_s);
  }
}
"""


class SX1262Windows(unittest.TestCase):
    def test_arm_and_exit(self):
        source = (ROOT / 'src/helpers/radiolib/CustomSX1262Wrapper.h').read_text()
        methods = '\n'.join(body(source, 'int16_t ' + name + '(')
                            for name in ('armDutyCycle', 'stopDutyCycleHardware',
                                         'clearRxpsTimeout', 'startContinuousReceive'))
        with tempfile.TemporaryDirectory() as work:
            code = HARNESS.replace('@METHODS@', methods.replace(' override', ''))
            binary = Path(work) / 'windows'
            subprocess.run(['g++', '-std=c++11', '-I', ROOT / 'src', '-x', 'c++',
                            '-', '-o', binary], input=code, text=True, check=True)
            subprocess.run([binary], check=True)


if __name__ == '__main__':
    unittest.main()
