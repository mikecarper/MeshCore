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
#if defined(STATION_G3_ESP32)
#include <StationG3RadioSlot.h>
#endif

namespace mesh::rxquiet {

#if defined(HELTEC_LORA_V4)
constexpr char PreferencesNamespace[] = "v4rxquiet"; // retain saved V4 settings
#else
constexpr char PreferencesNamespace[] = "rxquiet";
#endif
constexpr uint32_t PollIntervalMs = 8;
constexpr uint32_t MaximumHoldUs = 700000;
constexpr UBaseType_t HoldPriority = configMAX_PRIORITIES - 2;
using SleepUntil = bool (*)(uint32_t deadline_us);
#if defined(USE_SX1276) && defined(P_LORA_DIO_0)
constexpr int RxDonePin = P_LORA_DIO_0;
#elif defined(P_LORA_DIO_1)
constexpr int RxDonePin = P_LORA_DIO_1;
#else
constexpr int RxDonePin = -1;
#endif
#if defined(MESH_PRIMARY_ESPNOW) && MESH_PRIMARY_ESPNOW
constexpr bool Supported = false;
#else
constexpr bool Supported = RxDonePin >= 0 && RxDonePin < GPIO_NUM_MAX;
#endif
#if defined(STATION_G3_ESP32)
inline uint8_t activeRxDonePin = RxDonePin;
#endif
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
enum class Block { None, Starting, Off, Unavailable, Rxps, Wireless, Morse, Ota, RadioTest, Radio2 };
inline Block currentBlock = Block::Starting;
inline bool deferredPacket = false;
inline uint32_t lastPollAt = 0;
inline uint32_t pollDelayMs = 0;
inline uint32_t holds = 0;
inline uint32_t timeouts = 0;
inline uint32_t lastHoldUs = 0;
#if defined(HELTEC_LORA_V4)
constexpr bool DefaultSleepEnabled = true;
inline bool sleepEnabled = DefaultSleepEnabled;
inline uint32_t sleepHolds = 0;
#else
constexpr bool sleepEnabled = false;
constexpr uint32_t sleepHolds = 0;
#endif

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
  if constexpr (!Supported) return false;
#if defined(STATION_G3_ESP32)
  const unsigned pin = activeRxDonePin;
#else
  constexpr unsigned pin = RxDonePin;
#endif
  const uint32_t mask = 1U << (pin & 31U);
  if (pin < 32) return REG_READ(GPIO_IN_REG) & mask;
#if defined(GPIO_IN1_REG)
  if (pin < 64) return REG_READ(GPIO_IN1_REG) & mask;
#endif
  return gpio_get_level(static_cast<gpio_num_t>(pin)) != 0;
}

// This is task-context polling through the ESP-IDF GPIO driver.
inline bool foregroundButtonPressed() {
#if defined(PIN_USER_BTN) && PIN_USER_BTN >= 0 && defined(DISPLAY_CLASS)
#if defined(USER_BTN_PRESSED)
  return gpio_get_level(static_cast<gpio_num_t>(PIN_USER_BTN)) == USER_BTN_PRESSED;
#else
  return gpio_get_level(static_cast<gpio_num_t>(PIN_USER_BTN)) == LOW;
#endif
#else
  return false;
#endif
}

inline void waitForRxDone(uint32_t maxCycles) {
  const uint32_t start = cpuCycles();
  do {
    if (rxDone() || foregroundButtonPressed()) return;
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
  if (!loaded) {
#if defined(STATION_G3_ESP32)
    // Radio probing has selected this boot's socket. Cache its IRQ before
    // starting the peer so neither core reads the pin table during a hold.
    activeRxDonePin = station_g3::activePins().irq;
#endif
    Preferences preferences;
    if (preferences.begin(PreferencesNamespace, true)) {
      enabled = preferences.getBool("enabled", enabled);
#if defined(HELTEC_LORA_V4)
      sleepEnabled = preferences.getBool("sleep", DefaultSleepEnabled);
#endif
      preferences.end();
    }
    loaded = true;
  }
  if (!enabled) return true;
  return ensureWorker();
}

inline bool saveSetting(const char* key, bool value) {
  Preferences preferences;
  if (!preferences.begin(PreferencesNamespace, false)) return false;
  const bool saved = preferences.putBool(key, value) == 1;
  preferences.end();
  return saved;
}

inline bool ready() {
  return Supported && (SingleCore || core0Worker != nullptr);
}

template <typename Radio>
inline bool updateArmedState(Radio& radio, Block block) {
  if (!enabled) block = Block::Off;
  else if (!ready()) block = Block::Unavailable;
  else if (block == Block::None && radio.isRxPowerSavingEnabled()) block = Block::Rxps;
  currentBlock = block;
  const bool armed = block == Block::None;
#if MESH_RADIO_SWITCH_TUNING && (defined(HELTEC_LORA_V4) || defined(HELTEC_V4_R8))
  // Apply the clock before the preamble probe and keep it through packet reads.
  radio.setRxQuietSpiClock(armed);
#endif
  return armed;
}

inline Block runtimeBlock(bool wireless, bool morse, bool ota, bool radioTest) {
  if (wireless) return Block::Wireless;
  if (morse) return Block::Morse;
  if (ota) return Block::Ota;
  if (radioTest) return Block::RadioTest;
  return Block::None;
}

inline const char* blockName(Block block) {
  switch (block) {
    case Block::None: return "none";
    case Block::Starting: return "starting";
    case Block::Off: return "off";
    case Block::Unavailable: return "unavailable";
    case Block::Rxps: return "rxps";
    case Block::Wireless: return "2.4ghz";
    case Block::Morse: return "morse";
    case Block::Ota: return "ota";
    case Block::RadioTest: return "radio-test";
    case Block::Radio2: return "radio2";
  }
  return "unknown";
}

template <typename Radio>
inline bool shouldProbe(Radio& radio, uint32_t intervalMs = PollIntervalMs) {
  // Retire a deferred hold even when RX completion lands between polls.
  // Leave the pending event alone for the dispatcher to drain.
  if (deferredPacket && radio.hasPendingRadioInterrupt()) {
    deferredPacket = false;
    return false;
  }
  // The first probe, or a long suspension, can occur after 2^31 ms.
  const uint32_t now = millis();
  if (now - lastPollAt < pollDelayMs) return false;
  lastPollAt = now;
  pollDelayMs = intervalMs;
  return true;
}

inline void noPacket() { deferredPacket = false; }

inline bool holdUntilRxDone(uint32_t maxHoldUs, SleepUntil sleepUntil) {
  if (deferredPacket || (!SingleCore && !core0Worker) || rxDone()
      || foregroundButtonPressed()) return false;
  const uint32_t start = micros();
#if defined(HELTEC_LORA_V4)
  if (sleepEnabled && sleepUntil && sleepUntil(start + maxHoldUs)) {
    ++sleepHolds;
    ++holds;
    lastHoldUs = micros() - start;
    if (rxDone()) return true;
    if (lastHoldUs >= maxHoldUs) {
      ++timeouts;
      deferredPacket = true;
      return true;
    }
    // A button or an earlier board deadline woke us. Let the foreground
    // service it without attempting another quiet hold on this preamble.
    deferredPacket = true;
    return false;
  }
#else
  (void)sleepUntil;
#endif
  // A board veto leaves the original quiet hold available. Charge any
  // attempted sleep setup against the same deadline.
  if (rxDone() || foregroundButtonPressed()) return false;
  const uint32_t elapsedUs = micros() - start;
  if (elapsedUs >= maxHoldUs) {
    deferredPacket = true;
    return false;
  }
  const uint32_t holdCycles = getCpuFrequencyMhz() * (maxHoldUs - elapsedUs);
  maximumCycles.store(holdCycles, std::memory_order_release);
  releaseCore0.store(false, std::memory_order_relaxed);
  if constexpr (!SingleCore) {
    requested.fetch_add(1, std::memory_order_release);
    xTaskNotifyGive(core0Worker);
  }
  const UBaseType_t previousPriority = uxTaskPriorityGet(nullptr);
  vTaskPrioritySet(nullptr, HoldPriority);
  waitForRxDone(holdCycles);
  lastHoldUs = micros() - start;
  releaseCore0.store(true, std::memory_order_release);
  vTaskPrioritySet(nullptr, previousPriority);
  ++holds;
  if (foregroundButtonPressed()) {
    // The input poller must observe this press before another long receive
    // hold can occupy the foreground task.
    deferredPacket = true;
    return false;
  }
  if (!rxDone()) {
    ++timeouts;
    deferredPacket = true;
  }
  return true;
}

template <typename Radio>
inline bool service(Radio& radio, Block block, SleepUntil sleepUntil = nullptr) {
  if constexpr (Supported) {
    if (!updateArmedState(radio, block) || !shouldProbe(radio)) return false;
    if (!radio.isInRecvMode()) {
      noPacket();
      return false;
    }
    if (radio.hasPendingRadioInterrupt()) return false;
#if MESH_WARM_RX_REFRESH
    if (radio.isAGCMaintenanceActive()) return false;
#endif
    if (!radio.isReceivingPacket()) {
      noPacket();
      return false;
    }
    return holdUntilRxDone(MaximumHoldUs, sleepUntil);
  }
  currentBlock = enabled ? Block::Unavailable : Block::Off;
  return false;
}

#if defined(HELTEC_LORA_V4)
template <typename Radio>
inline bool serviceRadio2(Radio& radio, Block block, SleepUntil sleepUntil = nullptr) {
  constexpr uint32_t pollIntervalMs = 1;
  constexpr uint32_t maxHoldUs = 260000;
  constexpr uint32_t timeoutBackoffMs = 50;
  // Keep one SPI clock for the scan pair, including visits to the other profile.
  if (block == Block::None && !radio.radio2SupportsRxQuiet()) block = Block::Radio2;
  if (!updateArmedState(radio, block)
      || !shouldProbe(radio, pollIntervalMs) || radio.hasPendingRadioInterrupt()) return false;
  // At SF7/250 kHz the weak-signal loss can start before the header is valid.
  if (!radio.radio2PreambleDetected()) {
    noPacket();
    return false;
  }
  if (deferredPacket || radio.hasPendingRadioInterrupt()) return false;
  if (!holdUntilRxDone(maxHoldUs, sleepUntil)) return false;
  // A false preamble can keep the pin low. Let the scanner and foreground
  // run before accepting another quiet window after a timeout.
  if (deferredPacket) {
    lastPollAt = millis();
    pollDelayMs = timeoutBackoffMs;
  }
  return true;
}
#endif

inline bool handleCommand(const char* command, char* reply, size_t size) {
  if (strcmp(command, "get radio.rxquiet") == 0) {
    const bool workerReady = ready();
    const Block block = !enabled ? Block::Off : !workerReady ? Block::Unavailable : currentBlock;
    snprintf(reply, size, "enabled=%u ready=%u armed=%u block=%s holds=%lu timeouts=%lu last_us=%lu peer=%lu sleep_holds=%lu",
        unsigned(enabled), unsigned(workerReady), unsigned(block == Block::None), blockName(block),
        static_cast<unsigned long>(holds), static_cast<unsigned long>(timeouts),
        static_cast<unsigned long>(lastHoldUs),
        static_cast<unsigned long>(finished.load(std::memory_order_acquire)),
        static_cast<unsigned long>(sleepHolds));
    return true;
  }
#if defined(HELTEC_LORA_V4)
  if (strcmp(command, "get radio.rxquiet.sleep") == 0) {
    snprintf(reply, size, "%s", sleepEnabled ? "on" : "off");
    return true;
  }
  const bool enable_sleep = strcmp(command, "set radio.rxquiet.sleep on") == 0;
  if (enable_sleep || strcmp(command, "set radio.rxquiet.sleep off") == 0) {
    if (!saveSetting("sleep", enable_sleep)) {
      snprintf(reply, size, "Error: RX quiet sleep setting could not be saved");
      return true;
    }
    sleepEnabled = enable_sleep;
    snprintf(reply, size, "sleep=%s saved=1", sleepEnabled ? "on" : "off");
    return true;
  }
#endif
  if (strcmp(command, "set radio.rxquiet on") == 0) {
    if (!ensureWorker() || !saveSetting("enabled", true)) {
      snprintf(reply, size, "Error: RX quiet setting could not be enabled and saved");
      return true;
    }
    if (!enabled || currentBlock == Block::Unavailable) currentBlock = Block::Starting;
    enabled = true;
  } else if (strcmp(command, "set radio.rxquiet off") == 0) {
    if (!saveSetting("enabled", false)) {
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
