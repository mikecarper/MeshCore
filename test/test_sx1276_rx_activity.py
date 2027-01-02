"""Exercise SX127x activity limits with the tuned modem and a simulated clock."""
from pathlib import Path
import unittest

from cpp_source import body
from test_radio_interrupt_recovery import compile_run

RADIO = Path(__file__).resolve().parents[1] / "src/helpers/radiolib"

HARNESS = r'''
#include <cassert>
#include <stddef.h>
#include <cstdint>
#include <initializer_list>
#include <helpers/radiolib/RadioAirtime.h>
#define RADIOLIB_ERR_NONE 0
#define MAX_TRANS_UNIT 255
static uint32_t now;
uint32_t millis() { return now; }
struct SX1276 {
  uint8_t status = 0;
  int16_t startResult = 0;
  unsigned polls = 0, timingReads = 0;
  uint32_t airtime = 1000000;
  uint8_t getModemStatus() { ++polls; return status; }
  virtual int16_t startReceive() { return startResult; }
  int16_t setFrequency(float) { return 0; }
  int16_t setSpreadingFactor(uint8_t) { return 0; }
  int16_t setBandwidth(float) { return 0; }
  int16_t setCodingRate(uint8_t) { return 0; }
  uint32_t getTimeOnAir(int) { ++timingReads; return airtime; }
};
@CHIP@
struct PacketMillis { uint32_t preambleMillis, payloadMillis; };
struct RadioLibWrapper {
  CustomSX1276 chip;
  CustomSX1276* _radio = &chip;
  bool preambleOK = true;
  uint16_t preamble = 32;
  uint16_t _rx_preamble_extra = 0;
  bool updatePreamble(uint8_t, float) { return preambleOK; }
  uint16_t preambleLengthForParams(uint8_t, float) { return preamble; }
  PacketMillis calcMaxPacketMillis(uint8_t, float, uint8_t, uint16_t);
  @METHODS@
};
@TIMING@
int main() {
  RadioLibWrapper w;
  auto& chip = w.chip;
  assert(w.applyParams(910.525f, 62.5f, 7, 5));
  assert(chip.timingReads == 1);
  // Header timing for this test uses the fake one-second maximum frame.
  // Include a preamble crossing the millis() wrap and a first probe at zero.
  for (uint32_t start: {0U, UINT32_MAX - 50U}) {
    for (uint8_t bit: {1, 2, 4, 8}) {
      now = start;
      chip.status = 0xf0;  // Coding rate and channel clear are not RX.
      assert(!w.isReceivingPacket());
      chip.status |= bit;
      assert(w.isReceivingPacket());
      now += bit == 8 ? 1456 : 99;
      assert(w.isReceivingPacket());
      ++now;
      for (int i=0;i<5;i++) assert(!w.isReceivingPacket());
      now = start;  // A permanently high bit cannot regain a fresh timer.
      assert(!w.isReceivingPacket());
    }
  }
  assert(chip.timingReads == 1);
  assert(chip.polls == 8*9);
  chip.status = 0;
  assert(!w.isReceivingPacket());
  chip.status = 1;
  assert(w.isReceivingPacket());
  now += 99;
  chip.status = 3;
  assert(w.isReceivingPacket());
  ++now;
  assert(!w.isReceivingPacket());
  chip.status = 15;
  assert(w.isReceivingPacket());
  now += 1457;
  assert(!w.isReceivingPacket());
  chip.startResult = -1;
  assert(chip.startReceive() == -1 && !w.isReceivingPacket());
  chip.startResult = 0;
  assert(!chip.startReceive() && w.isReceivingPacket());
  // A failed retune keeps the last valid limits. The next successful
  // tune uses its actual spreading factor, bandwidth and preamble.
  w.preambleOK = false;
  assert(!w.applyParams(915, 500, 7, 5) && chip.timingReads == 1);
  w.preambleOK = true;
  w.preamble = 88;
  assert(w.applyParams(915, 500, 8, 5) && chip.timingReads == 2);
  assert(!chip.startReceive());
  chip.status = 4;
  assert(w.isReceivingPacket());
  now += 54;
  assert(w.isReceivingPacket());
  ++now;
  assert(!w.isReceivingPacket());
}
'''


class ReceiveTests(unittest.TestCase):
    def test_tuned_activity_expires_without_restarting_or_losing_new_frame(self):
        chip = (RADIO / "CustomSX1276.h").read_text()
        wrapper = (RADIO / "CustomSX1276Wrapper.h").read_text()
        base = (RADIO / "RadioLibWrappers.cpp").read_text()
        fields = chip[chip.index("#define RH_RF95_MODEM_STATUS_CLEAR"):chip.index("  public:")]
        driver = fields + "  public:\n" + "\n".join(body(chip, method) for method in (
            "void setReceiveLimits(", "void resetReceiveActivity(", "int16_t startReceive(",
            "bool isReceiving()")) + "\n};"
        methods = "\n".join(body(wrapper, method).replace(" override", "") for method in (
            "bool applyParams(", "bool isReceivingPacket("))
        timing = (body(base, "uint32_t fallbackPayloadMillis(") + "\n"
                  + body(base, "PacketMillis RadioLibWrapper::calcMaxPacketMillis("))
        source = (HARNESS.replace("@CHIP@", driver).replace("@METHODS@", methods)
                  .replace("@TIMING@", timing))
        for mode in (0, 1):
            with self.subTest(gfsk=mode):
                compile_run(source, ["-DENABLE_OTA", f"-DMESH_OTA_GFSK_ENABLED={mode}"])


if __name__ == "__main__":
    unittest.main()
