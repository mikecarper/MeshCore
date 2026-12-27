"""Exercise the RAK4631 startup function and repeater retry loop without RF."""
from pathlib import Path
import re
import unittest

from test_rak_sd_receiver import method, run_cpp


ROOT = Path(__file__).resolve().parents[1]
BOARD = ROOT / 'variants/rak4631'


class Rak4631RadioRecoveryTest(unittest.TestCase):
    def test_retry_rebinds_spi_without_reboot_or_slot_power_changes(self):
        flags = (BOARD / 'target.h').read_text() + (BOARD / 'variant.h').read_text()
        defines = re.findall(r'^#define\s+(?:P_LORA_\w+|RADIO_INIT_RETRY_IN_PLACE)\s+.*$',
                             flags, re.M)
        init = method((BOARD / 'target.cpp').read_text(), 'bool radio_init()')
        retry = method((ROOT / 'examples/simple_repeater/main.cpp').read_text(),
                       'while (!radio_init())')
        run_cpp('\n'.join(defines) + r'''
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <string>
#define NRF52_PLATFORM 1
#define MESH_DEBUG_PRINTLN(...) ((void)0)
enum { LOW=0, HIGH=1, INPUT, INPUT_PULLUP, OUTPUT };
static uint32_t now, reset_at, released;
static int modes[48], levels[48], attempts, failures, ends, pulses, feeds;
static int busy, miso;
static bool started;
static std::string log_text;
struct Port {
  void println(const char*) {}
  void printf(const char* fmt, int a, int b, int c, int d) {
    char buf[100];
    std::snprintf(buf, sizeof buf, fmt, a,b,c,d);
    log_text = buf;
  }
};
namespace mesh {
Port usbLoggingPort() { return {}; }
Port usbConsolePort() { return {}; }
}
struct { void feedWatchdog() { ++feeds; } } board;
struct { void begin(int) {} } rtc_clock;
int Wire;
struct Bus {
  void end() { assert(started && levels[P_LORA_NSS]); started=false; ++ends; }
} SPI;
struct {
  bool std_init(Bus* bus) {
    assert(bus == &SPI && !started);
    if (attempts) {
      assert(modes[P_LORA_RESET] == INPUT_PULLUP && modes[P_LORA_MISO] == INPUT);
      assert(pulses == attempts);
    }
    started=true;
    return ++attempts > failures;
  }
} radio;
void delay(uint32_t ms) { now += ms*1000; }
uint32_t micros() { now += 50; return now; }
uint32_t millis() { return now/1000; }
void digitalWrite(int p,int v) {
  assert(p==42 || p==43 || p==44 || p==38);
  levels[p]=v;
}
void pinMode(int p,int m) {
  assert(!started && (p==38 || p==45));
  if (p==38 && m==OUTPUT) { assert(!levels[p]); reset_at=now; }
  if (p==38 && m==INPUT_PULLUP) {
    assert(now-reset_at >= 50000);
    released=now;
    ++pulses;
  }
  modes[p]=m;
}
int digitalRead(int p) {
  if (p==38) return modes[p]==INPUT_PULLUP;
  if (p==45) { assert(modes[p]==INPUT_PULLUP); return miso; }
  assert(p==46);
  return busy==2 || (busy==1 && now-released < 1000);
}
''' + init + r'''
void boot(int fail, int busy_mode, int pullup) {
  now=UINT32_MAX-55000; // Cross micros() wrap during the first BUSY check.
  attempts=ends=pulses=feeds=0;
  started=false;
  failures=fail; busy=busy_mode; miso=pullup;
  int radioinit_attempts=0;
''' + retry + r'''
  assert(started && attempts==fail+1 && ends==fail && pulses==fail);
  assert(feeds == 6000*(fail/3));
}
int main() {
  boot(0,0,0);
  assert(log_text.empty() && now==UINT32_MAX-55000);
  boot(6,0,0);
  assert(log_text.find("busy_seen=0 busy=0 miso_pullup=0")!=std::string::npos);
  boot(1,1,1);
  assert(log_text.find("busy_seen=1 busy=0 miso_pullup=1")!=std::string::npos);
  boot(1,2,1);
  assert(log_text.find("busy_seen=1 busy=1 miso_pullup=1")!=std::string::npos);
}
''')


if __name__ == '__main__':
    unittest.main()
