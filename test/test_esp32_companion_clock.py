"""Check the S3 BLE wake clock and rollback without an ESP-IDF checkout."""
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]

PROGRAM = r"""
#include <cassert>
#include <cstdint>
#include <cstdlib>
#define ESP_IDF_VERSION_MAJOR 4
#define ESP_IDF_VERSION_MINOR 4
#define CONFIG_ESP32S3_RTC_CLK_SRC_INT_RC 1
#define CONFIG_BT_CTRL_LPCLK_SEL_MAIN_XTAL 1
#define CONFIG_BT_CTRL_MAIN_XTAL_PU_DURING_LIGHT_SLEEP 1
#define CONFIG_PM_ENABLE 1
#define CONFIG_ESP32S3_RTC_CLK_CAL_CYCLES 576

enum { RTC_SLOW_FREQ_RTC, RTC_SLOW_FREQ_8MD256, EXTERNAL_32K };
enum { RTC_CAL_8MD256, RTC_CAL_RTC_MUX };
static uint32_t period = 3200, first = 7000, second = 7005;
static int source = EXTERNAL_32K;
static bool enabled, divided;
uint32_t esp_clk_slowclk_cal_get() { return period; }
void esp_clk_slowclk_cal_set(uint32_t p) { period = p; }
int rtc_clk_slow_freq_get() { return source; }
void rtc_clk_slow_freq_set(int s) { source = s; }
bool rtc_clk_8m_enabled() { return enabled; }
bool rtc_clk_8md256_enabled() { return divided; }
void rtc_clk_8m_enable(bool e, bool d) { enabled = e; divided = d; }
uint32_t rtc_clk_cal(int s, int n) {
  assert(enabled && divided && n == 576);
  return s == RTC_CAL_8MD256 ? first : second;
}
uint32_t rtc_clk_freq_cal(uint32_t p) { return p * 10; }

#include <helpers/esp32/CompanionClock.h>
int main() {
  prepareCompanionClock();
  assert(source == EXTERNAL_32K && period == 3200 && !enabled && !divided);
  source = RTC_SLOW_FREQ_RTC;
  enabled = true;
  first = 0;
  prepareCompanionClock();
  assert(source == RTC_SLOW_FREQ_RTC && period == 3200 && enabled && !divided);
  first = 7000; second = 7500;
  prepareCompanionClock();
  assert(source == RTC_SLOW_FREQ_RTC && period == 3200 && enabled && !divided);
  second = 7005;
  prepareCompanionClock();
#if CONFIG_FREERTOS_USE_TICKLESS_IDLE
  assert(source == RTC_SLOW_FREQ_8MD256 && period == second && enabled && divided);
#else
  assert(source == RTC_SLOW_FREQ_RTC && period == 3200 && enabled && !divided);
#endif
}
"""


class CompanionClockTests(unittest.TestCase):
    def test_clock_guards_and_failed_calibration(self):
        with tempfile.TemporaryDirectory() as work:
            folder = Path(work)
            for name in ('esp_idf_version.h', 'esp_private/esp_clk.h', 'soc/rtc.h'):
                header = folder / name
                header.parent.mkdir(exist_ok=True)
                header.touch()
            binary = folder / 'companion_clock'
            for tickless in (0, 1):
                with self.subTest(tickless=tickless):
                    subprocess.run(['g++', '-std=c++11', '-I', folder, '-I', ROOT / 'src',
                                    f'-DCONFIG_FREERTOS_USE_TICKLESS_IDLE={tickless}',
                                    '-x', 'c++', '-', '-o', binary], input=PROGRAM, text=True, check=True)
                    subprocess.run([binary], check=True)


if __name__ == '__main__':
    unittest.main()
