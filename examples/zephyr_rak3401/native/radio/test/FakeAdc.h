#pragma once

#include <cstdint>

struct FakeAdc {
  struct { uintptr_t PTR; uint32_t MAXCNT, AMOUNT; } RESULT;
  struct { uint32_t PSELP, PSELN, CONFIG; } CH[8];
  uint32_t RESOLUTION, OVERSAMPLE, SAMPLERATE, ENABLE;
  uint32_t EVENTS_STARTED, EVENTS_END, EVENTS_STOPPED;
  uint32_t TASKS_START, TASKS_SAMPLE, TASKS_STOP;
};
inline FakeAdc adc;
inline FakeAdc* NRF_SAADC = &adc;
constexpr int SAADC_CH_PSELP_PSELP_AnalogInput1 = 2, SAADC_CH_PSELP_PSELP_AnalogInput3 = 4;
constexpr int SAADC_CH_PSELP_PSELP_AnalogInput2 = 3;
constexpr int SAADC_CH_PSELP_PSELP_VDD = 9;
constexpr int SAADC_CH_CONFIG_GAIN_Gain1_5 = 1, SAADC_CH_CONFIG_GAIN_Gain1_6 = 0;
constexpr int SAADC_CH_CONFIG_GAIN_Pos = 8, SAADC_CH_CONFIG_TACQ_40us = 5;
constexpr int SAADC_CH_CONFIG_TACQ_Pos = 16, SAADC_CH_CONFIG_REFSEL_Internal = 0;
constexpr int SAADC_CH_CONFIG_REFSEL_Pos = 12, SAADC_CH_CONFIG_MODE_SE = 0;
constexpr int SAADC_CH_CONFIG_MODE_Pos = 20, SAADC_CH_PSELP_PSELP_NC = 0;
constexpr int SAADC_CH_PSELN_PSELN_NC = 0, SAADC_RESOLUTION_VAL_12bit = 2;
constexpr int SAADC_OVERSAMPLE_OVERSAMPLE_Bypass = 0, SAADC_SAMPLERATE_MODE_Task = 0;
constexpr int SAADC_ENABLE_ENABLE_Enabled = 1, SAADC_ENABLE_ENABLE_Disabled = 0;
#define K_MUTEX_DEFINE(name) bool name
constexpr int K_NO_WAIT = 0;
inline int k_mutex_lock(bool* lock, int) {
  if (*lock) return -1;
  *lock = true;
  return 0;
}
inline void k_mutex_unlock(bool* lock) { *lock = false; }
inline bool k_is_in_isr() { return false; }
inline void nrf_gpio_pin_set(int pin) { fake::pins[pin] = true; }
inline void nrf_gpio_pin_clear(int pin) { fake::pins[pin] = false; }
namespace fake {
inline unsigned conversions = 0, rejectSample = 0;
inline bool adcTimeout;
}
inline void k_busy_wait(uint32_t) {
  if (!adc.ENABLE) return;
  ++fake::clock;
  if (adc.TASKS_START) {
    adc.TASKS_START = 0;
    adc.EVENTS_STARTED = 1;
  }
  if (adc.TASKS_SAMPLE) {
    adc.TASKS_SAMPLE = 0;
    if (fake::adcTimeout) return;
    ++fake::conversions;
    int16_t raw;
    if (adc.CH[0].PSELP == 9) {
      assert(!fake::pins[47] && !(adc.CH[0].CONFIG & 0x700));
      raw = 3755;
    } else {
#ifdef CONFIG_BOARD_MESH_T096
      assert(fake::pins[47] && adc.CH[0].PSELP == 2 && (adc.CH[0].CONFIG & 0x700) == 0x100);
      raw = 1024;
#elif defined(CONFIG_BOARD_MESH_TOWER_V2)
      assert(fake::pins[21] && adc.CH[0].PSELP == 3 && (adc.CH[0].CONFIG & 0x700) == 0x100);
      raw = 1024;
#else
      assert(adc.CH[0].PSELP == 4 && !(adc.CH[0].CONFIG & 0x700));
      raw = 2560;
#endif
    }
    *reinterpret_cast<volatile int16_t*>(adc.RESULT.PTR) =
        fake::conversions == fake::rejectSample ? 0 : raw;
    adc.RESULT.AMOUNT = 1;
    adc.EVENTS_END = 1;
  }
  if (adc.TASKS_STOP) {
    adc.TASKS_STOP = 0;
    adc.EVENTS_STOPPED = 1;
  }
}
