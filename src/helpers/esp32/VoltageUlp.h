#pragma once

// Included only by ESP32VoltageMonitor.cpp, after the target pin definitions.
#include <esp_sleep.h>
#include <esp_idf_version.h>
#include <ulp_common.h>
#if CONFIG_IDF_TARGET_ESP32S3
#include <esp32s3/ulp.h>
#else
#include <esp32/ulp.h>
#endif
#if ESP_IDF_VERSION_MAJOR >= 5
#include <ulp_adc.h>
#else
#include <driver/adc.h>
#endif
#include <soc/rtc_io_reg.h>
#include <soc/sens_reg.h>
#include "../ESP32GpioHold.h"
#include "VoltagePolicy.h"

extern int _rtc_force_slow_end;

namespace mesh { namespace esp32 { namespace voltage { namespace ulp {

// Never infer an ADC1 channel from a digital pin number on classic ESP32.
inline int channel(int pin) {
#if CONFIG_IDF_TARGET_ESP32S3
  return pin >= 1 && pin <= 10 ? pin - 1 : -1;
#else
  const int pins[] = {36, 37, 38, 39, 32, 33, 34, 35};
  for (int i = 0; i < 8; ++i) if (pin == pins[i]) return i;
  return -1;
#endif
}

// On the pinned S3 framework the linker reserves zero bytes at address 0
// for ULP. Use only the unused tail, as FemRxpsGate does. Both programs
// are transient and mutually exclusive (terminal sleep vs live RXPS).
constexpr uint32_t Words = 32;
#if CONFIG_ULP_COPROC_RESERVE_MEM >= 128
constexpr uint32_t Start = 0;
inline bool available() { return true; }
#else
constexpr uint32_t Start = 2048 - Words;
inline bool available() {
  return uintptr_t(&_rtc_force_slow_end) <= uintptr_t(RTC_SLOW_MEM + Start);
}
#endif

inline bool configureAdc(unsigned pin, int ch) {
#if ESP_IDF_VERSION_MAJOR >= 5
  // Release Arduino's oneshot ownership before IDF claims ADC1 for the FSM.
  pinMode(pin, INPUT);
  ulp_adc_cfg_t config = {};
  config.adc_n = ADC_UNIT_1;
  config.channel = static_cast<adc_channel_t>(ch);
#if defined(HELTEC_RC32)
  config.atten = ADC_ATTEN_DB_2_5;  // match HeltecRC32Board::getBattMilliVolts()
#else
  config.atten = ADC_ATTEN_DB_12;
#endif
  config.width = ADC_BITWIDTH_12;
  config.ulp_mode = ADC_ULP_MODE_FSM;
  return ulp_adc_init(&config) == ESP_OK;
#else
  if (adc1_config_width(ADC_WIDTH_BIT_12) != ESP_OK ||
      adc1_config_channel_atten(static_cast<adc1_channel_t>(ch), ADC_ATTEN_DB_11) != ESP_OK)
    return false;
  adc1_ulp_enable();
  return true;
#endif
}

inline bool start(unsigned pin, int gate, bool active, uint16_t threshold) {
  const int ch = channel(pin);
  if (!threshold || ch < 0 || !available() ||
      (gate >= 0 && !supportsRtcGpio(static_cast<gpio_num_t>(gate)))) return false;
  ulp_timer_stop();
  if (!configureAdc(pin, ch)) return false;

  // Only pulse the divider for a measurement. Leaving GPIO37 asserted on
  // V4.2 would continuously supply base current through its 1 kOhm resistor.
  const gpio_num_t ctrl = static_cast<gpio_num_t>(gate);
  const bool pulse = gate >= 0;
  if (pulse) {
    if (rtc_gpio_init(ctrl) != ESP_OK ||
        rtc_gpio_set_direction(ctrl, RTC_GPIO_MODE_OUTPUT_ONLY) != ESP_OK ||
        rtc_gpio_set_level(ctrl, !active) != ESP_OK) return false;
#if CONFIG_IDF_TARGET_ESP32S3
    SET_PERI_REG_MASK(SENS_SAR_PERI_CLK_GATE_CONF_REG, SENS_IOMUX_CLK_EN);
#endif
  }

  const unsigned bit = RTC_GPIO_OUT_DATA_W1TS_S + (pulse ? rtc_io_number_get(ctrl) : 0);
  const ulp_insn_t high = I_WR_REG_BIT(RTC_GPIO_OUT_W1TS_REG, bit, 1);
  const ulp_insn_t low = I_WR_REG_BIT(RTC_GPIO_OUT_W1TC_REG, bit, 1);
  const ulp_insn_t noop = I_DELAY(1);
  const ulp_insn_t program[] = {
    pulse ? (active ? high : low) : noop,
    // Allow at least 10 ms settling time even with the S3's faster RTC clock.
    I_DELAY(pulse ? 60000 : 1), I_DELAY(pulse ? 60000 : 1), I_DELAY(pulse ? 60000 : 1),
    I_DELAY(pulse ? 60000 : 1),
    I_ADC(R0, 0, ch), // discard the first conversion after switching
    I_ADC(R0, 0, ch),
    I_ADC(R1, 0, ch), I_ADDR(R0, R0, R1),
    I_ADC(R1, 0, ch), I_ADDR(R0, R0, R1),
    I_ADC(R1, 0, ch), I_ADDR(R0, R0, R1),
    pulse ? (active ? low : high) : noop,
    I_BL(2, 4 * 4095), I_HALT(), // reject a saturated ADC
    I_BL(2, 4 * threshold),
    I_WAKE(),
    I_HALT()
  };
  static_assert(sizeof(program) <= Words * sizeof(uint32_t), "voltage ULP overflow");
  memcpy((void*)(RTC_SLOW_MEM + Start), program, sizeof(program));
#if ESP_IDF_VERSION_MAJOR < 5 || SOC_PM_SUPPORT_RTC_SLOW_MEM_PD
  if (esp_sleep_pd_config(ESP_PD_DOMAIN_RTC_SLOW_MEM, ESP_PD_OPTION_ON) != ESP_OK)
    return false;
#endif
  return esp_sleep_pd_config(ESP_PD_DOMAIN_RTC_PERIPH, ESP_PD_OPTION_AUTO) == ESP_OK
      && esp_sleep_enable_ulp_wakeup() == ESP_OK
      && ulp_set_wakeup_period(0, UlpPeriodUs) == ESP_OK
      && ulp_run(Start) == ESP_OK;
}

}}}} // namespace mesh::esp32::voltage::ulp
