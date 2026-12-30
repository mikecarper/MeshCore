#pragma once

#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <freertos/semphr.h>

namespace mesh {
namespace esp32 {

// Both FHSS and Radio2 need the foreground loop during a flash write.
// A secondary-only lease keeps Radio2 configured but holds one channel.
template<typename Radio>
inline bool needsScanWorker(Radio* radio) {
  const auto* profiles = radio ? radio->profiles() : nullptr;
  return profiles && profiles->needsScanService() && !profiles->secondaryOnly();
}

// Single producer on the Arduino loop. Use a dedicated completion semaphore
// so polling never consumes a notification belonging to another driver.
class ScanWorker {
  TaskHandle_t task_ = nullptr;
  SemaphoreHandle_t done_ = nullptr;
  void (*work_)(void*) = nullptr;
  void* arg_ = nullptr;
  bool busy_ = false;
  bool enabled_ = false;

  static void worker(void* arg) {
    auto& io = *static_cast<ScanWorker*>(arg);
    for (;;) {
      if (!ulTaskNotifyTake(pdTRUE, portMAX_DELAY)) continue;
      if (!io.work_) {
        xSemaphoreGive(io.done_);
        vTaskSuspend(nullptr);
        continue;
      }
      io.work_(io.arg_);
      xSemaphoreGive(io.done_);
    }
  }

  bool begin() {
#if MESH_FHSS_COOPERATIVE_STORAGE
    // Constrained images always take the existing cooperative save path.
    // Never try to allocate a task or semaphore from the radio's reserve.
    return false;
#else
    if (task_) return true;
    done_ = xSemaphoreCreateBinary();
    if (!done_) return false;
#if CONFIG_FREERTOS_UNICORE
    constexpr BaseType_t core = 0;
#else
    const BaseType_t core = xPortGetCoreID() == 0 ? 1 : 0;
#endif
    // The Arduino loop runs at priority 1. On a C3 the bounded wait in
    // poll() lets SPIFFS run and the loop preempts it on the next tick.
    if (xTaskCreatePinnedToCore(worker, "ScanWorker", 5120, this,
                               tskIDLE_PRIORITY, &task_, core) == pdPASS) return true;
    vSemaphoreDelete(done_);
    done_ = nullptr;
    task_ = nullptr;
    return false;
#endif
  }

protected:
  void submit(void (*work)(void*), void* arg) {
    work_ = work;
    arg_ = arg;
    busy_ = true;
    xTaskNotifyGive(task_);
  }

public:
  ScanWorker() = default;
  ScanWorker(const ScanWorker&) = delete;
  ScanWorker& operator=(const ScanWorker&) = delete;
  ~ScanWorker() { stop(); }

  // Join the operation first. Delete a suspended worker from the foreground
  // so FreeRTOS returns its stack before the OTA context allocates scratch.
  void stop() {
    enabled_ = false;
    if (!task_) return;
    finish();
    submit(nullptr, nullptr);
    finish();
    while (eTaskGetState(task_) != eSuspended) vTaskDelay(1);
    vTaskDelete(task_);
    vSemaphoreDelete(done_);
    done_ = nullptr;
    task_ = nullptr;
  }

  bool poll() {
    if (busy_ && xSemaphoreTake(done_, 1) != pdTRUE) return false;
    busy_ = false;
    return true;
  }

  void finish() {
    if (busy_) {
      xSemaphoreTake(done_, portMAX_DELAY);
      busy_ = false;
    }
  }

  // Called lazily, only when a background save is due. A task allocation
  // failure leaves the ordinary cooperative writer available.
  bool enable(bool scanning) {
    enabled_ = scanning && begin();
    return enabled_;
  }
  bool enabled() const { return enabled_; }

  // For jobs touching shared state the foreground waits, servicing only the
  // radio. The worker never enters the radio, mesh, UI or command handlers.
  template<typename Work, typename Radio>
  void exclusive(Radio* radio, Work work) {
    submit([](void* arg) { (*static_cast<Work*>(arg))(); }, &work);
    while (!poll()) radio->loop();
  }
};

// One instance per firmware, shared by the role's synchronous save sites.
// Never create a task or acquire a radio on the ordinary fixed-channel path.
inline ScanWorker& scanWorker() {
  static ScanWorker worker;
  return worker;
}

template<typename Radio, typename Work>
inline bool saveWhileHopping(Radio* radio, Work work) {
  if (!needsScanWorker(radio) || !scanWorker().enable(true)) return work();
  bool success = false;
  scanWorker().exclusive(radio, [&]() { success = work(); });
  return success;
}

} // namespace esp32
} // namespace mesh
