#include <zephyr/kernel.h>
#include <zephyr/devicetree.h>
#include <hal/nrf_gpio.h>

namespace {

#if defined(CONFIG_SOC_NRF52840) && !DT_NODE_HAS_STATUS(DT_NODELABEL(adc), okay) && \
    (defined(CONFIG_BOARD_MESH_T096) || defined(CONFIG_BOARD_MESH_RAK3401) || \
     defined(CONFIG_BOARD_MESH_GAT562_30S) || defined(CONFIG_BOARD_MESH_TOWER_V2))
#define NATIVE_BATTERY_SAADC 1

// This application owns the SAADC when it is disabled in the board DTS.
// Keep the DMA buffer alive even if the peripheral fails to stop.
K_MUTEX_DEFINE(adcLock);
alignas(4) volatile int16_t sample;

#if defined(CONFIG_BOARD_MESH_T096)
constexpr uint32_t input = SAADC_CH_PSELP_PSELP_AnalogInput1;  // P0.03
constexpr uint32_t gate = 47;  // P1.15, active high
constexpr uint32_t gain = SAADC_CH_CONFIG_GAIN_Gain1_5;
constexpr uint32_t samples = 1;
constexpr uint16_t millivolts(uint32_t raw) {
  // T096Board::getBattMilliVolts, internal 3.0 V range and 4.9 divider.
  return raw * 14700u / 4096u;
}
#elif defined(CONFIG_BOARD_MESH_TOWER_V2)
constexpr uint32_t input = SAADC_CH_PSELP_PSELP_AnalogInput2;  // P0.04
constexpr uint32_t gate = 21;
constexpr uint32_t gain = SAADC_CH_CONFIG_GAIN_Gain1_5;
constexpr uint32_t samples = 1;
constexpr uint16_t millivolts(uint32_t raw) {
  return raw * 14748u / 4096u;  // 3.0 V range, divider 4.916
}
#else
constexpr uint32_t input = SAADC_CH_PSELP_PSELP_AnalogInput3;  // P0.05
constexpr uint32_t gain = SAADC_CH_CONFIG_GAIN_Gain1_6;
constexpr uint32_t samples = 8;
constexpr uint16_t millivolts(uint32_t raw) {
#if defined(CONFIG_BOARD_MESH_GAT562_30S)
  return raw * 623175u / 409600u;  // 3 * 1.75 * 1.187 * 1000
#else
  // RAK3401Board uses the default 3.6 V range and its empirical scale
  // (3 * 1.73 * 1.187 * 1000) on the integer mean of eight samples.
  return raw * 616053u / 409600u;
#endif
}
#endif

bool awaitEvent(volatile uint32_t& event) {
  const uint32_t start = k_uptime_get_32();
  while (!event) {
    if (k_uptime_get_32() - start >= 5) return false;
    k_busy_wait(2);
  }
  return true;
}

uint32_t readOne() {
  auto* adc = NRF_SAADC;
  sample = 0;
  adc->RESULT.PTR = reinterpret_cast<uintptr_t>(&sample);
  adc->RESULT.MAXCNT = 1;
  adc->EVENTS_STARTED = adc->EVENTS_END = adc->EVENTS_STOPPED = 0;
  adc->TASKS_START = 1;
  bool ok = awaitEvent(adc->EVENTS_STARTED);
  if (ok) {
    adc->TASKS_SAMPLE = 1;
    ok = awaitEvent(adc->EVENTS_END) && adc->RESULT.AMOUNT == 1;
  }
  adc->TASKS_STOP = 1;
  if (!awaitEvent(adc->EVENTS_STOPPED) || !ok || sample <= 0 || sample > 4095) return 0;
  return sample;
}

uint16_t measure(bool vdd) {
  auto* adc = NRF_SAADC;
  adc->RESOLUTION = SAADC_RESOLUTION_VAL_12bit;
  adc->OVERSAMPLE = SAADC_OVERSAMPLE_OVERSAMPLE_Bypass;
  adc->SAMPLERATE = SAADC_SAMPLERATE_MODE_Task;
  for (auto& ch : adc->CH) {
    ch.PSELP = SAADC_CH_PSELP_PSELP_NC;
    ch.PSELN = SAADC_CH_PSELN_PSELN_NC;
  }
  const uint32_t selectedGain = vdd ? SAADC_CH_CONFIG_GAIN_Gain1_6 : gain;
  adc->CH[0].CONFIG = (selectedGain << SAADC_CH_CONFIG_GAIN_Pos) |
      (SAADC_CH_CONFIG_TACQ_40us << SAADC_CH_CONFIG_TACQ_Pos) |
      (SAADC_CH_CONFIG_REFSEL_Internal << SAADC_CH_CONFIG_REFSEL_Pos) |
      (SAADC_CH_CONFIG_MODE_SE << SAADC_CH_CONFIG_MODE_Pos);
  adc->CH[0].PSELP = vdd ? SAADC_CH_PSELP_PSELP_VDD : input;
  adc->ENABLE = SAADC_ENABLE_ENABLE_Enabled;
  if (vdd) {
    // Internal VDD has no divider and always needs the full 3.6 V range.
    return (readOne() * 3600u + 2048u) / 4096u;
  }
  uint32_t sum = 0;
  for (uint32_t i = 0; i < samples; ++i) {
    const uint32_t raw = readOne();
    if (!raw) return 0;  // never average a failed conversion into a low battery
    sum += raw;
  }
  return millivolts(sum / samples);
}
#endif

uint16_t readSupply(bool vdd) {
#if defined(NATIVE_BATTERY_SAADC)
  if (k_is_in_isr() || k_mutex_lock(&adcLock, K_NO_WAIT)) return 0;
  if (NRF_SAADC->ENABLE != SAADC_ENABLE_ENABLE_Disabled) {
    k_mutex_unlock(&adcLock);
    return 0;
  }
#if defined(CONFIG_BOARD_MESH_T096) || defined(CONFIG_BOARD_MESH_TOWER_V2)
  // The board GPIO hog configures the divider gate as an output, initially low.
  if (!vdd) {
    nrf_gpio_pin_set(gate);
    k_msleep(10);
  }
#endif
  const uint16_t result = measure(vdd);
  NRF_SAADC->ENABLE = SAADC_ENABLE_ENABLE_Disabled;
  NRF_SAADC->CH[0].PSELP = SAADC_CH_PSELP_PSELP_NC;
#if defined(CONFIG_BOARD_MESH_T096) || defined(CONFIG_BOARD_MESH_TOWER_V2)
  if (!vdd) nrf_gpio_pin_clear(gate);
#endif
  k_mutex_unlock(&adcLock);
  return result;
#else
  (void)vdd;
  return 0;
#endif
}

}  // namespace

uint16_t native_battery_mv() { return readSupply(false); }

namespace mesh::power {
uint16_t readVddMilliVolts() { return readSupply(true); }
}  // namespace mesh::power
