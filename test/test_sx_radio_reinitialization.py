"""Exercise actual boot and watchdog initializers with a failed SPI command."""
from pathlib import Path
import unittest

from cpp_source import body
from test_radio_interrupt_recovery import compile_run

ROOT = Path(__file__).resolve().parents[1]

PRELUDE = r"""
#include <cassert>
#include <cstdint>
#include <cstddef>
#define MESH_DEBUG_PRINTLN(...) ((void)0)
#define RADIOLIB_ERR_NONE 0
#define RADIOLIB_SX126X_SYNC_WORD_PRIVATE 18
#define SX126X_CURRENT_LIMIT 140
#define SX127X_CURRENT_LIMIT 120
#define SX126X_DIO2_AS_RF_SWITCH true
#define SX126X_RX_BOOSTED_GAIN true
#define RX_BOOSTED_GAIN true
#define STM32WL_TCXO_VOLTAGE 1.7f
#define LORA_FREQ 433.0f
#define LORA_BW 125.0f
#define LORA_SF 9
#define LORA_CR 5
#define LORA_TX_POWER 10
struct SPIClass {};
struct Port { template<class T> void print(T) {} void println(int) {} } Serial;
namespace mesh { Port& usbLoggingPort() { return Serial; } }
struct Chip {
  unsigned calls = 0, fail = 0;
  uint32_t tcxoDelay = 0, _rxDutyCycleTransitionUs = 0;
  int result() { return ++calls == fail ? -77 : 0; }
  template<class... T> int begin(T...) { return result(); }
  int setCRC(int) { return result(); }
  int setRxBoostedGainMode(bool) { return result(); }
  int setDio2AsRfSwitch(bool) { return result(); }
  int setCurrentLimit(int) { return result(); }
  int applyAgcLockupFix() { return result(); }
  int writeRegister(int, const uint8_t*, int) { return result(); }
  void setRfSwitchTable(int, int) {}
};
void check(Chip& radio, bool (*init)(), unsigned steps) {
  assert(init() && radio.calls == steps);
  for (unsigned i = 1; i <= steps; ++i) {
    radio.calls = 0;
    radio.fail = i;
    assert(!init() && radio.calls == i);
    radio.calls = radio.fail = 0;
    assert(init() && radio.calls == steps);
  }
}
"""


class RadioReinitializationTests(unittest.TestCase):
    def test_chip_initializers_stop_at_each_failed_command(self):
        for chip, steps in (("SX1262", 6), ("SX1268", 5), ("LLCC68", 5), ("SX1276", 3)):
            with self.subTest(chip=chip):
                source = (ROOT / f"src/helpers/radiolib/Custom{chip}.h").read_text()
                init = body(source, "bool std_init(SPIClass* spi = NULL)")
                compile_run(PRELUDE + "struct Driver : Chip { bool std_init(SPIClass* spi = nullptr) "
                            + init[init.index("{"):] + "} radio;\n"
                            + "int main() { check(radio, [] { return radio.std_init(); }, "
                            + str(steps) + "); }")

    def test_custom_board_initializers_retry_complete_setup(self):
        for board in ("wio-e5-mini", "wio-e5-dev", "rak3x72", "tiny_relay",
                      "nucleo_wl55jc", "lilygo_t3_stm32", "ebyte_eora_s3"):
            with self.subTest(board=board):
                source = (ROOT / f"variants/{board}/target.cpp").read_text()
                code = PRELUDE + r"""
Chip radio;
struct Clock { int calls = 0; void begin(int = 0) { ++calls; } operator int() const { return 0; } };
Clock Wire, rtc_clock, fallback_clock;
int rfswitch_pins = 0, rfswitch_table = 0;
struct Driver {
  bool (*retry)() = nullptr;
  void setDeepInitCallback(bool (*cb)()) { retry = cb; }
} radio_driver;
"""
                if board == "lilygo_t3_stm32":
                    code += body(source, "static bool check_radio_status(")
                if board == "wio-e5-mini":
                    code += body(source, "static bool initRadioHardware()")
                code += body(source, "bool radio_init()")
                if board == "ebyte_eora_s3":
                    code += "int main() { check(radio, radio_init, 6); }"
                elif board == "wio-e5-mini":
                    code += ("int main() { assert(radio_init() && radio_driver.retry); "
                             "radio.calls = 0; check(radio, radio_driver.retry, 3); "
                             "assert(Wire.calls == 1); }")
                else:
                    steps = 5 if board == "lilygo_t3_stm32" else 3
                    code += ("int main() { assert(radio_init() && radio_driver.retry == radio_init); "
                             f"radio.calls = 0; check(radio, radio_driver.retry, {steps}); }}")
                compile_run(code)


if __name__ == "__main__":
    unittest.main()
