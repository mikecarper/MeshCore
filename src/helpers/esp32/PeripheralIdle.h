#pragma once

#include <esp_attr.h>
#include <esp_pm.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <helpers/PowerSavingDiagnostics.h>

namespace mesh::esp32 {

// The Arduino loop is the only waiter. This notification slot is unused by
// other loop services. The waiter is published before checking the radio IRQ
// so a packet arriving between that check and the wait still wakes the loop.
inline DRAM_ATTR TaskHandle_t peripheral_idle_waiter = nullptr;

// Keep this ISR helper and its Xtensa literal pool in the same object.
// An external inline copy can put its literals after the IRAM loads at link time.
static IRAM_ATTR __attribute__((noinline, unused)) void signalPeripheralIdleRadioEvent() {
  TaskHandle_t waiter = __atomic_load_n(&peripheral_idle_waiter, __ATOMIC_ACQUIRE);
  if (!waiter) return;
  if (xPortInIsrContext()) {
    BaseType_t reschedule = pdFALSE;
    vTaskNotifyGiveFromISR(waiter, &reschedule);
    if (reschedule) portYIELD_FROM_ISR();
  } else {
    // A GPIO expander can publish the same radio event from its polling task.
    xTaskNotifyGive(waiter);
  }
}

template <typename Pending>
bool waitForPeripheralIdle(uint32_t deadline_us, Pending pending) {
  constexpr uint32_t tick_us = 1000000UL / configTICK_RATE_HZ;
  if (tick_us > 1000 ||
      static_cast<int32_t>(deadline_us - uint32_t(esp_timer_get_time())) < int32_t(tick_us)) return false;

#if defined(CONFIG_PM_ENABLE) && CONFIG_PM_ENABLE
  static esp_pm_lock_handle_t keep_peripherals_on = nullptr;
  if (!keep_peripherals_on && esp_pm_lock_create(ESP_PM_NO_LIGHT_SLEEP, 0,
          "mesh_uart", &keep_peripherals_on) != ESP_OK) return false;
  if (esp_pm_lock_acquire(keep_peripherals_on) != ESP_OK) return false;
#endif

  // The UART ISR keeps filling its normal driver buffer. Bound the next poll
  // to one tick even if UART input is the only traffic. LoRa IRQs can end the
  // wait before that tick, without changing radio or UART configuration.
  ulTaskNotifyTake(pdTRUE, 0);
  __atomic_store_n(&peripheral_idle_waiter, xTaskGetCurrentTaskHandle(), __ATOMIC_RELEASE);
  const bool ready = pending();
  const uint32_t started_us = uint32_t(esp_timer_get_time());
  const bool waited = !ready && static_cast<int32_t>(deadline_us - started_us) >= int32_t(tick_us);
  if (waited) {
    const bool radio_event = ulTaskNotifyTake(pdTRUE, 1) != 0;
    powerdiag::observeCpuIdleWait(uint32_t(esp_timer_get_time()) - started_us, radio_event);
  }
  __atomic_store_n(&peripheral_idle_waiter, nullptr, __ATOMIC_RELEASE);
#if defined(CONFIG_PM_ENABLE) && CONFIG_PM_ENABLE
  esp_pm_lock_release(keep_peripherals_on);
#endif
  return waited;
}

}  // namespace mesh::esp32
