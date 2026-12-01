#pragma once

#if defined(ESP32_PLATFORM) && defined(MESH_ESP32_RX_QUIET_WINDOW) \
    && MESH_ESP32_RX_QUIET_WINDOW

#include "../RadioSwitchTuning.h"
#include <Arduino.h>
#include <Preferences.h>
#include <atomic>
#include <esp_attr.h>
#include <driver/gpio.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <soc/gpio_reg.h>
#include <soc/soc.h>
#include <stdio.h>
#include <string.h>

namespace mesh::rxquiet {

#if defined(HELTEC_LORA_V4)
constexpr char PreferencesNamespace[] = "v4rxquiet"; // retain saved V4 settings
#else
constexpr char PreferencesNamespace[] = "rxquiet";
#endif
constexpr uint32_t PollIntervalMs = 8;
constexpr uint32_t MaximumHoldUs = 700000;
constexpr UBaseType_t HoldPriority = configMAX_PRIORITIES - 2;
#if defined(USE_SX1276) && defined(P_LORA_DIO_0)
constexpr int RxDonePin = P_LORA_DIO_0;
#elif defined(P_LORA_DIO_1)
constexpr int RxDonePin = P_LORA_DIO_1;
#else
constexpr int RxDonePin = -1;
#endif
constexpr bool Supported = RxDonePin >= 0 && RxDonePin < GPIO_NUM_MAX;
#if defined(CONFIG_FREERTOS_UNICORE) && CONFIG_FREERTOS_UNICORE
constexpr bool SingleCore = true;
#else
constexpr bool SingleCore = false;
#endif

inline TaskHandle_t core0Worker = nullptr;
inline std::atomic<bool> releaseCore0{true};
inline std::atomic<uint32_t> requested{0};
inline std::atomic<uint32_t> finished{0};
inline std::atomic<uint32_t> maximumCycles{0};
#if defined(HELTEC_LORA_V4)
inline bool enabled = true;
#else
inline bool enabled = false;
#endif
inline bool loaded = false;
inline bool timedOutPacket = false;
inline uint32_t nextPollAt = 0;
inline uint32_t holds = 0;
inline uint32_t timeouts = 0;
inline uint32_t lastHoldUs = 0;
inline uint32_t cpuMHz = 80;

inline IRAM_ATTR uint32_t cpuCycles() {
  uint32_t value;
#if defined(__XTENSA__)
  asm volatile("rsr.ccount %0" : "=a"(value));
#elif defined(__riscv)
  asm volatile("rdcycle %0" : "=r"(value));
#else
  value = ESP.getCycleCount();
#endif
  return value;
}

inline IRAM_ATTR bool rxDone() {
  if constexpr (RxDonePin < 0) return false;
  else if constexpr (RxDonePin < 32) return REG_READ(GPIO_IN_REG) & (1U << RxDonePin);
#if defined(GPIO_IN1_REG)
  else if constexpr (RxDonePin < 64) return REG_READ(GPIO_IN1_REG) & (1U << (RxDonePin - 32));
#endif
  else return gpio_get_level(static_cast<gpio_num_t>(RxDonePin)) != 0;
}

inline void waitForRxDone(uint32_t maxCycles) {
  const uint32_t start = cpuCycles();
  do {
    if (rxDone()) return;
    if (releaseCore0.load(std::memory_order_relaxed)) return;
  } while (cpuCycles() - start < maxCycles);
}

inline void core0Task(void*) {
  for (;;) {
    ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
    const uint32_t sequence = requested.load(std::memory_order_acquire);
    if (sequence != finished.load(std::memory_order_relaxed)) {
      waitForRxDone(maximumCycles.load(std::memory_order_acquire));
      finished.store(sequence, std::memory_order_release);
    }
  }
}

inline bool ensureWorker() {
  if (!Supported) return false;
  if constexpr (SingleCore) return true;
  if (core0Worker) return true;
  const BaseType_t other_core = xPortGetCoreID() == 0 ? 1 : 0;
  if (xTaskCreatePinnedToCore(core0Task, "RxQuietPeer", 2048, nullptr,
          HoldPriority, &core0Worker, other_core) == pdPASS) return true;
  return false;
}

inline bool begin() {
  cpuMHz = getCpuFrequencyMhz();
  if (!loaded) {
    Preferences preferences;
    if (preferences.begin(PreferencesNamespace, true)) {
      enabled = preferences.getBool("enabled", enabled);
      preferences.end();
    }
    loaded = true;
  }
  if (!enabled) return true;
  if (ensureWorker()) return true;
  enabled = false;
  return false;
}

inline bool saveEnabled(bool value) {
  Preferences preferences;
  if (!preferences.begin(PreferencesNamespace, false)) return false;
  const bool saved = preferences.putBool("enabled", value) == 1;
  preferences.end();
  return saved;
}

inline bool ready() {
  return Supported && (SingleCore || core0Worker != nullptr);
}

template <typename Radio>
inline bool updateArmedState(Radio& radio, bool allowed) {
  const bool armed = allowed && enabled && ready() && !radio.isRxPowerSavingEnabled();
#if MESH_RADIO_SWITCH_TUNING && (defined(HELTEC_LORA_V4) || defined(HELTEC_V4_R8))
  // Apply the clock before the preamble probe and keep it through packet reads.
  radio.setRxQuietSpiClock(armed);
#endif
  return armed;
}

inline bool shouldProbe(uint32_t intervalMs = PollIntervalMs) {
  const uint32_t now = millis();
  if (static_cast<int32_t>(now - nextPollAt) < 0) return false;
  nextPollAt = now + intervalMs;
  return true;
}

inline void noPacket() { timedOutPacket = false; }

inline bool holdUntilRxDone(uint32_t maxHoldUs = MaximumHoldUs) {
  if (timedOutPacket || (!SingleCore && !core0Worker)) return false;
  const uint32_t holdCycles = cpuMHz * maxHoldUs;
  maximumCycles.store(holdCycles, std::memory_order_release);
  releaseCore0.store(false, std::memory_order_relaxed);
  if constexpr (!SingleCore) {
    requested.fetch_add(1, std::memory_order_release);
    xTaskNotifyGive(core0Worker);
  }
  const UBaseType_t previousPriority = uxTaskPriorityGet(nullptr);
  vTaskPrioritySet(nullptr, HoldPriority);
  const uint32_t start = micros();
  waitForRxDone(holdCycles);
  lastHoldUs = micros() - start;
  releaseCore0.store(true, std::memory_order_release);
  vTaskPrioritySet(nullptr, previousPriority);
  ++holds;
  if (!rxDone()) {
    ++timeouts;
    timedOutPacket = true;
  }
  return true;
}

template <typename Radio>
inline bool service(Radio& radio, bool allowed) {
  if (!updateArmedState(radio, allowed) || !shouldProbe()) return false;
  if (!radio.isInRecvMode()) {
    noPacket();
    return false;
  }
  if (radio.hasPendingRadioInterrupt()) return false;
  if (!radio.isReceivingPacket()) {
    noPacket();
    cpuMHz = getCpuFrequencyMhz();
    return false;
  }
  return holdUntilRxDone();
}

#if defined(HELTEC_LORA_V4)
template <typename Radio>
inline bool serviceRadio2(Radio& radio, bool allowed) {
  constexpr uint32_t pollIntervalMs = 1;
  constexpr uint32_t maxHoldUs = 260000;
  constexpr uint32_t timeoutBackoffMs = 50;
  // Keep one SPI clock for the scan pair, including visits to the other profile.
  if (!updateArmedState(radio, allowed && radio.radio2SupportsRxQuiet())
      || !shouldProbe(pollIntervalMs) || radio.hasPendingRadioInterrupt()) return false;
  // At SF7/250 kHz the weak-signal loss can start before the header is valid.
  if (!radio.radio2PreambleDetected()) {
    noPacket();
    return false;
  }
  if (timedOutPacket || radio.hasPendingRadioInterrupt()) return false;
  cpuMHz = getCpuFrequencyMhz();
  if (!holdUntilRxDone(maxHoldUs)) return false;
  // A false preamble can keep the pin low. Let the scanner and foreground
  // run before accepting another quiet window after a timeout.
  if (timedOutPacket) nextPollAt = millis() + timeoutBackoffMs;
  return true;
}
#endif

inline bool handleCommand(const char* command, char* reply, size_t size) {
  if (strcmp(command, "get radio.rxquiet") == 0) {
    snprintf(reply, size, "enabled=%u ready=%u holds=%lu timeouts=%lu last_us=%lu peer=%lu",
        unsigned(enabled), unsigned(ready()),
        static_cast<unsigned long>(holds), static_cast<unsigned long>(timeouts),
        static_cast<unsigned long>(lastHoldUs),
        static_cast<unsigned long>(finished.load(std::memory_order_acquire)));
    return true;
  }
  if (strcmp(command, "set radio.rxquiet on") == 0) {
    if (!ensureWorker() || !saveEnabled(true)) {
      snprintf(reply, size, "Error: RX quiet setting could not be enabled and saved");
      return true;
    }
    enabled = true;
  } else if (strcmp(command, "set radio.rxquiet off") == 0) {
    if (!saveEnabled(false)) {
      snprintf(reply, size, "Error: RX quiet setting could not be saved");
      return true;
    }
    enabled = false;
  } else {
    return false;
  }
  snprintf(reply, size, "enabled=%u ready=%u saved=1", unsigned(enabled),
      unsigned(ready()));
  return true;
}

}  // namespace mesh::rxquiet

#endif
