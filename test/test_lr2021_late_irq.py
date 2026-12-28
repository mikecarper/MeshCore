"""Exercise the ESP32 LR2021 FIFO cleanup after a delayed DIO interrupt."""
import unittest

import test_radio_interrupt_recovery as irq


CHECKS = r'''
static_assert(MESH_RADIO_PROFILE_CHIP == 2021, "LR2021 chip selection");
constexpr unsigned pin = 14;  // W12 DIO8
constexpr uint32_t preamble = RADIOLIB_LR2021_IRQ_PREAMBLE_DETECTED;
constexpr uint32_t header = RADIOLIB_LR2021_IRQ_LORA_HEADER_VALID;
constexpr uint32_t headerError = RADIOLIB_LR2021_IRQ_LORA_HDR_CRC_ERROR;
constexpr uint32_t timeout = 1U << 21, crcError = 1U << 22;

static void staleEvent(CustomLR2021Wrapper& w) {
  uint8_t bytes[16] = {};
  now_ms = 100;
  assert(w.registerInterruptAction());
  w.chip.module.irq = pin;
  w.chip.rx_status = 1;
  w.chip.irq = RADIOLIB_LR2021_IRQ_RX_DONE;
  gpio_levels[pin] = true;
  // The first poll sees DIO high just as the ISR publishes the same event.
  gpio_read_hook = w.chip.callback;
  assert(w.recvRaw(bytes, sizeof(bytes)) == 4);
  assert(w.n_recv == 1 && w.chip.arms == 1 && w.hasPendingRadioInterrupt());
  assert(!gpio_levels[pin]);
  for (unsigned i = 1; i <= 2; ++i) {
    assert(w.recvRaw(bytes, sizeof(bytes)) == 0 && w._irq_probe_failures == i);
  }
}

int main() {
  uint8_t bytes[16] = {};
  for (bool duty : {false, true}) {
    for (uint32_t activity : {preamble, header, header | headerError, preamble | headerError}) {
      CustomLR2021Wrapper w;
      staleEvent(w);
      // A low DIO and a fresh preamble or valid header after a malformed frame.
      w._rx_ps_armed = duty;
      w.chip.irq = activity;
      w.chip.fifo = 2;
      const unsigned stops = w.chip.standbys, clears = w.chip.clears;
      assert(w.recvRaw(bytes, sizeof(bytes)) == 0);
      assert(w.chip.standbys == stops && w.chip.clears == clears);
      assert(w.chip.fifo == 2 && w.chip.arms == 1 && !w.hasPendingRadioInterrupt());
      w.chip.irq |= RADIOLIB_LR2021_IRQ_RX_DONE;
      w.chip.fifo = 4;
      w.chip.rx_status = 1;
      gpio_levels[pin] = true;
      w.chip.callback();
      assert(w.recvRaw(bytes, sizeof(bytes)) == 4 && w.n_recv == 2);
      assert(w.recvRaw(bytes, sizeof(bytes)) == 0 && w.chip.reads == 2);
    }
  }
  // A false preamble or stalled header must not prevent normal cleanup.
  for (uint32_t activity : {preamble, header}) {
    CustomLR2021Wrapper w;
    staleEvent(w);
    w.chip.irq = activity;
    assert(w.isReceivingPacket());
    now_ms += (activity == preamble ? w.chip._preambleMillis : w.chip._maxPayloadMillis) + 1;
    assert(w.recvRaw(bytes, sizeof(bytes)) == 0);
    assert(w.chip.arms == 2 && w.chip.fifo == 0 && !w.hasPendingRadioInterrupt());
  }
  // RXPS maps terminal events to DIO even when RX_DONE is absent.
  for (uint32_t terminal : {preamble | timeout, header | crcError, preamble | headerError}) {
    CustomLR2021Wrapper w;
    staleEvent(w);
    w._rx_ps_armed = true;
    w.chip.irq = terminal;
    gpio_levels[pin] = true;
    assert(w.recvRaw(bytes, sizeof(bytes)) == 0);
    assert(w.chip.arms == 2 && w.n_recv == 1 && w.chip.reads == 1);
    gpio_levels[pin] = false;
  }
  // If AGC already stopped the chip, a low DIO must still allow the FIFO
  // probe. Stale activity on an empty handoff cannot be a new reception.
  for (bool ready : {false, true}) {
    CustomLR2021Wrapper w;
    assert(w.registerInterruptAction());
    w.chip.module.irq = pin;
    w._rxps_pulse.admitted(w.micros());
    assert(w.chip.standby() == 0);
    w._rxps_pulse.packetOwned();
    w.chip.rx_status = ready;
    w.chip.irq = header | (ready ? RADIOLIB_LR2021_IRQ_RX_DONE : timeout);
    assert(!w.hasPendingRadioInterrupt());
    if (!ready) {
      for (int i = 0; i < 2; ++i)
        assert(w.recvRaw(bytes, sizeof(bytes)) == 0 && w.chip.stopped);
    }
    assert(w.recvRaw(bytes, sizeof(bytes)) == (ready ? 4 : 0));
    assert(w.chip.arms == 1 && !w.chip.stopped && !w._rxps_pulse.pending);
    assert(w.recvRaw(bytes, sizeof(bytes)) == 0 && w.chip.reads == unsigned(ready));
  }
}
'''


class LR2021LateInterruptTests(unittest.TestCase):
    def test_late_edge_preserves_new_activity_and_releases_failed_frames(self):
        source = irq.RadioInterruptRecoveryTests().source()
        probe = "bool isReceivingPacket(){return false;}"
        self.assertEqual(source.count(probe), 1)
        source = source.replace(probe, "bool isReceivingPacket(){return chip.isReceiving();}")
        for extra in ([], ["-DRADIO_CLASS=CustomLR2021"]):
            with self.subTest(extra=extra):
                irq.compile_run(source + CHECKS, ["-DESP32_PLATFORM=1", "-DUSE_LR2021=1",
                                                  "-DMESH_WARM_RX_REFRESH=1", *extra])


if __name__ == "__main__":
    unittest.main()
