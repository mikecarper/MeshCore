"""Exercise LR11x0 activity transitions with an IRQ arriving during cleanup."""
from pathlib import Path
import unittest

from cpp_source import body
from test_radio_interrupt_recovery import compile_run


DRIVERS = Path(__file__).resolve().parents[1] / "src/helpers/radiolib"

HARNESS = r'''
#include <cassert>
#include <cstdint>
#define MESH_DEBUG_PRINTLN(...) ((void)0)
constexpr uint8_t STATE_IDLE = 0, STATE_RX = 1, STATE_TX_WAIT = 3;
constexpr int16_t RADIOLIB_ERR_NONE = 0, RADIOLIB_ERR_UNSUPPORTED = -1;
constexpr unsigned RADIOLIB_IRQ_HEADER_ERR = 6, RADIOLIB_IRQ_RX_DONE = 2;
constexpr uint32_t RADIOLIB_LR11X0_IRQ_ALL = UINT32_MAX;
constexpr uint32_t RADIOLIB_LR11X0_IRQ_PREAMBLE_DETECTED = 16;
constexpr uint32_t RADIOLIB_LR11X0_IRQ_SYNC_WORD_HEADER_VALID = 32;
constexpr uint32_t RADIOLIB_LR11X0_IRQ_HEADER_ERR = 64;
struct Chip {
  uint32_t irq = 0, on_clear = 0, now = UINT32_MAX - 10;
  uint32_t _activityAt = 0, _preambleMillis = 100, _maxPayloadMillis = 1600;
  bool _headerSeen = false, clear_error = false, stopped = false;
  bool isChipBusy() const { return false; }
  uint32_t millis() const { return now; }
  uint32_t getIrqStatus() const { return irq; }
  int16_t checkIrq(unsigned bit) const { return (irq >> bit) & 1U; }
  int16_t standby() { stopped = true; return 0; }
  int16_t clearRxBuffer() { assert(stopped); return 0; }
  int16_t clearIrqState(uint32_t mask) {
    if (clear_error) return -2;
    irq = (irq | on_clear) & ~mask;
    return 0;
  }
  @ACTIVITY@
  @RECOVERY@
};
struct RadioLibWrapper {
  Chip chip;
  Chip* _radio = &chip;
  uint8_t state = STATE_RX, _irq_probe_failures = 0;
  unsigned n_recv_errors = 0;
  bool _loop_event_pending = false, _rx_ps_armed = true, _rx_hold_continuous = true;
  @RESTART@
  virtual @PROBE@
};
struct Wrapper : RadioLibWrapper {
  @READY@
};
int main() {
  Chip chip;
  chip.irq = RADIOLIB_LR11X0_IRQ_SYNC_WORD_HEADER_VALID;
  assert(chip.isReceiving());
  @CHECK@
}
'''


class LR11x0RxActivityTests(unittest.TestCase):
    def check_drivers(self, check):
        for family in ("CustomLR1110", "CustomLR1121"):
            with self.subTest(family=family):
                code = (DRIVERS / (family + ".h")).read_text()
                wrapper = (DRIVERS / (family + "Wrapper.h")).read_text()
                base = (DRIVERS / "RadioLibWrappers.cpp").read_text()
                source = (HARNESS.replace("@ACTIVITY@", body(code, "bool isReceiving()"))
                          .replace("@RECOVERY@", body(code, "int16_t recoverReceivePath()"))
                          .replace("@RESTART@", body(base, "void RadioLibWrapper::requestRestartRecv()"))
                          .replace("@PROBE@", body(base, "bool RadioLibWrapper::isPacketReady()"))
                          .replace("@READY@", body(wrapper, "bool isPacketReady()").replace(family, "Chip"))
                          .replace("RadioLibWrapper::requestRestartRecv", "requestRestartRecv")
                          .replace("bool RadioLibWrapper::isPacketReady", "bool isPacketReady"))
                compile_run(source.replace("@CHECK@", check))

    def test_header_recovery_ends_probe_sequence_and_requires_rearm(self):
        self.check_drivers(r'''
  for (int failure = 0; failure < 2; ++failure) {
    Wrapper w;
    for (unsigned i = 1; i <= 2; ++i) {
      assert(!w.isPacketReady() && w._loop_event_pending && w._irq_probe_failures == i);
      w._loop_event_pending = false;  // recvRaw claims the retry before probing.
    }
    w.chip.irq = RADIOLIB_LR11X0_IRQ_HEADER_ERR | RADIOLIB_LR11X0_IRQ_SYNC_WORD_HEADER_VALID;
    w.chip.clear_error = failure;
    assert(!w.isPacketReady() && w.chip.stopped && w.n_recv_errors == 1);
    assert(!w._rx_hold_continuous && !w._rx_ps_armed);
    assert(w.state == STATE_IDLE && !w._loop_event_pending && w._irq_probe_failures == 0);
  }
''')

    def test_header_expiry_cannot_clear_concurrent_recovery_irq(self):
        self.check_drivers(r'''
  chip.now += chip._maxPayloadMillis + 1;
  chip.on_clear = RADIOLIB_LR11X0_IRQ_HEADER_ERR;
  assert(!chip.isReceiving());
  assert(chip.irq == RADIOLIB_LR11X0_IRQ_HEADER_ERR);
  assert(!chip.isReceiving() && chip.irq == RADIOLIB_LR11X0_IRQ_HEADER_ERR);
''')

    def test_new_preamble_has_its_own_deadline(self):
        self.check_drivers(r'''
  chip.now += chip._preambleMillis + 1;
  chip.irq = RADIOLIB_LR11X0_IRQ_PREAMBLE_DETECTED;
  assert(chip.isReceiving() && !chip._headerSeen);
  chip.now += chip._preambleMillis;
  assert(chip.isReceiving());
  ++chip.now;
  assert(!chip.isReceiving() && chip.irq == 0);
''')


if __name__ == "__main__":
    unittest.main()
