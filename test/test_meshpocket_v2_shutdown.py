"""Check the MeshPocket V2 power-bank UART across repeated shutdown calls."""

from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

from test_replay_reset_integration import extract_braced


ROOT = Path(__file__).resolve().parents[1]

HARNESS = r"""
#include <cassert>
#include <cstdint>
#include <initializer_list>
constexpr int PIN_9006_IO1 = 7;
constexpr unsigned hltPollMs=100, io1WindowMs=120, hltStatusMs=500;
constexpr unsigned gaugeNormalMs=3000, gaugeFastMs=500;
unsigned detached=0, io1Pulses=0;
unsigned millis() { return 10000; }
int digitalPinToInterrupt(int pin) { return pin; }
void detachInterrupt(int pin) { assert(pin==PIN_9006_IO1); ++detached; }
struct {
  bool running=false;
  unsigned stops=0;
  explicit operator bool() const { return running; }
  void end() { assert(running); running=false; ++stops; }
} Serial2;
struct PowerBank {
  bool hltStarted=false, gaugeStarted=false, draining=false, pageEvent=false;
  unsigned lastPoll=0, seenPulses=0, drainStarted=0, lastHlt=0, lastGauge=0, fastGaugeReads=0;
  struct { void poll() { assert(false); } } hlt;
  void readHlt() { assert(false); }
  void readGauge() { assert(false); }
  void end();
  void poll();
};
@END@
@POLL@
int main() {
  PowerBank bank;
  bank.end();
  assert(!detached && !Serial2.stops);
  for (bool running : {true, false}) {
    bank.gaugeStarted=bank.hltStarted=bank.draining=true;
    Serial2.running=running;
    bank.end();
    ++io1Pulses;
    bank.poll();
    bank.end();
    assert(!bank.draining && !bank.hltStarted && !bank.gaugeStarted);
  }
  assert(detached==2 && Serial2.stops==1);
}
"""


class PowerBankShutdown(unittest.TestCase):
    def test_stop_during_drain_and_after_uart_close(self):
        compiler = shutil.which("g++") or shutil.which("clang++")
        if not compiler:
            self.skipTest("requires a C++17 compiler")
        source = (ROOT / "variants/heltec_meshpocket_v2/PowerBank.cpp").read_text()
        harness = HARNESS.replace("@END@", extract_braced(source, "void PowerBank::end()"))
        harness = harness.replace("@POLL@", extract_braced(source, "void PowerBank::poll()"))
        with tempfile.TemporaryDirectory() as tmp:
            binary = Path(tmp) / "check"
            subprocess.run([compiler, "-std=c++17", "-Wall", "-Wextra", "-Werror",
                            "-x", "c++", "-", "-o", str(binary)],
                           text=True, input=harness, check=True, timeout=30)
            subprocess.run([binary], check=True, timeout=5)


if __name__ == "__main__":
    unittest.main()
