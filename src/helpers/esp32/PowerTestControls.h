#pragma once

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "CpuClockPolicy.h"
#include "WirelessClock.h"
#include "../PowerSavingDiagnostics.h"
#if defined(ESP_PLATFORM)
#include <esp_pm.h>
#endif

namespace mesh {
namespace esp32 {

// Local experiments only. Nothing here is persisted; reboot restores the
// production policy. RF parameters and calibration settling are unchanged.
struct PowerTestControls {
  bool sleep_enabled = true;
  bool uart_idle_sleep = false;
  uint8_t slice_ms = 10;
  uint8_t guard_ms = 4;
  uint8_t minimum_ms = 2;
  uint8_t settle_ms = 0;  // zero selects the radio family's normal idle settle
};

inline PowerTestControls& powerTestControls() {
  static PowerTestControls value;
  return value;
}

// A deliberately volatile clock probe. A panic or reboot returns to the saved
// clock policy, and the loop restores it after the short deadline. Never write
// the probe range to preferences: an unsuitable clock must not boot-loop a node.
struct TemporaryCpuRange {
  uint16_t minimum = 0;
  uint16_t maximum = 0;
  uint16_t seen_minimum = UINT16_MAX;
  uint16_t seen_maximum = 0;
  uint32_t samples = 0;
  uint32_t outside_samples = 0;
  uint32_t measured_ms = 0;
  uint32_t measured_sleep_us = 0;
  uint32_t measured_sleep_calls = 0;
  uint32_t started_ms = 0;
  uint32_t start_sleep_us = 0;
  uint32_t start_sleep_calls = 0;
  uint32_t armed_until = 0;
  uint32_t host_absent_since = 0;
  uint32_t duration_ms = 0;
  uint32_t expires_at = 0;
  uint32_t park_at = 0;
  uint32_t apply_after = 0;
  bool host_interrupted = false;
  bool rejected = false;
  bool isolated = false;
  bool parked = false;
  bool remote = false;
  // HWCDC can re-enumerate before its host detector is trustworthy again.
  // Keep manual light sleep off after an isolated probe until reboot.
  bool native_usb_resume_hold = false;
};
inline TemporaryCpuRange& temporaryCpuRange() {
  static TemporaryCpuRange value;
  return value;
}
inline bool temporaryCpuMHz(uint16_t value) {
  return value == 2 || value == 4 || value == 5 || value == 10 || value == 20
      || value == 40 || value == 80;
}

inline bool applyTemporaryCpuRange(uint16_t minimum, uint16_t maximum) {
#if defined(ESP_PLATFORM) && CONFIG_IDF_TARGET_ESP32S3 && defined(CONFIG_PM_ENABLE) && CONFIG_PM_ENABLE
#if MESH_ESP32_ADAPTIVE_CLOCK
  std::lock_guard<std::mutex> lock(cpuclock::clockMutex());
  if (maximum < 80 && cpuclock::needsWirelessClock()) return false;
#endif
  esp_pm_config_esp32s3_t config = {};
  config.min_freq_mhz = minimum;
  config.max_freq_mhz = maximum;
  config.light_sleep_enable = false;
  return esp_pm_configure(&config) == ESP_OK;
#else
  (void)minimum;
  (void)maximum;
  return false;
#endif
}

inline void beginTemporaryCpuMeasurement(TemporaryCpuRange& range, uint32_t now_ms) {
  const auto& diag = mesh::powerdiag::state();
  range.started_ms = now_ms;
  range.start_sleep_us = diag.call_us;
  range.start_sleep_calls = diag.calls;
}

inline void finishTemporaryCpuMeasurement(TemporaryCpuRange& range, uint32_t now_ms) {
  if (!range.started_ms) return;
  const auto& diag = mesh::powerdiag::state();
  range.measured_ms = now_ms - range.started_ms;
  range.measured_sleep_us = diag.call_us - range.start_sleep_us;
  range.measured_sleep_calls = diag.calls - range.start_sleep_calls;
  range.started_ms = 0;
}

inline void restoreTemporaryCpuSerial(TemporaryCpuRange& range) {
#if defined(ESP_PLATFORM) && \
    ((defined(MESH_ESP32_HWCDC_SESSION_GUARD) && MESH_ESP32_HWCDC_SESSION_GUARD) || \
     (!defined(ARDUINO_USB_CDC_ON_BOOT) || !ARDUINO_USB_CDC_ON_BOOT))
  if (range.parked) {
    Serial.begin(115200);
#if defined(MESH_ESP32_HWCDC_SESSION_GUARD) && MESH_ESP32_HWCDC_SESSION_GUARD
    range.native_usb_resume_hold = true;
#endif
  }
#endif
  range.parked = false;
  range.park_at = 0;
}

template <typename Board>
bool serviceTemporaryCpuRange(Board& board, uint16_t saved_selection,
                              bool powersaving, uint32_t now_ms) {
  auto& range = temporaryCpuRange();
  if (range.armed_until) {
    if (range.remote) {
      // A remote admin reply must leave the radio before the CPU changes.
      // The trial is RAM-only, so any reset returns to the saved clock.
      if (static_cast<int32_t>(now_ms - range.armed_until) >= 0) {
        range.armed_until = 0;
        range.rejected = true;
        return false;
      }
      if (static_cast<int32_t>(now_ms - range.apply_after) < 0) return true;
      range.armed_until = 0;
      if (board.isUsbHostConnected() || !applyTemporaryCpuRange(range.minimum, range.maximum)) {
        range.rejected = true;
        (void)board.applyCpuFrequencyMHz(saved_selection, powersaving);
        return false;
      }
      range.expires_at = now_ms + range.duration_ms;
      if (!range.expires_at) range.expires_at = 1;
      beginTemporaryCpuMeasurement(range, now_ms);
      return true;
    }
#if defined(ESP_PLATFORM) && \
    ((defined(MESH_ESP32_HWCDC_SESSION_GUARD) && MESH_ESP32_HWCDC_SESSION_GUARD) || \
     (!defined(ARDUINO_USB_CDC_ON_BOOT) || !ARDUINO_USB_CDC_ON_BOOT))
    // Park the console while VBUS continues to power the board. Native USB
    // disconnects its PHY; external UART stops imposing an active-console load.
    if (range.isolated && !range.parked && range.park_at
        && static_cast<int32_t>(now_ms - range.park_at) >= 0) {
      Serial.end();
#if defined(MESH_ESP32_HWCDC_SESSION_GUARD) && MESH_ESP32_HWCDC_SESSION_GUARD
      // A new isolated run is safe to sleep; the previous run's USB hold
      // applies only after its console has been brought back.
      range.native_usb_resume_hold = false;
#endif
      range.parked = true;
      range.park_at = 0;
    }
#endif
    if (static_cast<int32_t>(now_ms - range.armed_until) >= 0) {
      range.armed_until = 0;
      range.host_absent_since = 0;
      range.duration_ms = 0;
      restoreTemporaryCpuSerial(range);
      return false;
    }
    // The native USB Serial/JTAG block cannot operate at a 2 MHz floor.
    // PR #39 kept the board at its normal clock while the host was present.
    if (board.isUsbHostConnected()) range.host_absent_since = 0;
    else if (!range.host_absent_since) range.host_absent_since = now_ms ? now_ms : 1;
    else if (static_cast<uint32_t>(now_ms - range.host_absent_since) >= 5000) {
      range.armed_until = 0;
      range.host_absent_since = 0;
      if (!applyTemporaryCpuRange(range.minimum, range.maximum)) {
        range.rejected = true;
        (void)board.applyCpuFrequencyMHz(saved_selection, powersaving);
        restoreTemporaryCpuSerial(range);
        return false;
      }
      range.expires_at = now_ms + range.duration_ms;
      if (!range.expires_at) range.expires_at = 1;
      beginTemporaryCpuMeasurement(range, now_ms);
    }
    return true;
  }
  if (!range.expires_at) return false;
  if (range.minimum < 80 && board.isUsbHostConnected()) {
    range.host_interrupted = true;
    range.expires_at = 0;
    finishTemporaryCpuMeasurement(range, now_ms);
    (void)board.applyCpuFrequencyMHz(saved_selection, powersaving);
    restoreTemporaryCpuSerial(range);
    return false;
  }
  const uint16_t actual = board.getCpuFrequencyMHz();
  if (actual < range.seen_minimum) range.seen_minimum = actual;
  if (actual > range.seen_maximum) range.seen_maximum = actual;
  if (actual < range.minimum || actual > range.maximum) ++range.outside_samples;
  ++range.samples;
  if (static_cast<int32_t>(now_ms - range.expires_at) < 0) return true;
  range.expires_at = 0;
  finishTemporaryCpuMeasurement(range, now_ms);
  (void)board.applyCpuFrequencyMHz(saved_selection, powersaving);
  restoreTemporaryCpuSerial(range);
  return false;
}

template <typename Board>
bool handleTemporaryCpuRangeCommand(Board& board, uint16_t saved_selection,
                                    bool powersaving, const char* command,
                                    char* reply, size_t capacity, bool local,
                                    uint32_t now_ms) {
  const bool get = strcmp(command, "get cpu.freq.test") == 0;
  const bool stats = strcmp(command, "get cpu.freq.test stats") == 0;
  const char* arg = strncmp(command, "set cpu.freq.test ", 18) == 0
      ? command + 18 : nullptr;
  if (!get && !stats && !arg) return false;
  auto& range = temporaryCpuRange();
  if (stats) {
    snprintf(reply, capacity, "span_ms=%lu sleep_us=%lu sleep_n=%lu outside=%lu/%lu; SDK wait time, not CPU idle proof",
        static_cast<unsigned long>(range.measured_ms),
        static_cast<unsigned long>(range.measured_sleep_us),
        static_cast<unsigned long>(range.measured_sleep_calls),
        static_cast<unsigned long>(range.outside_samples),
        static_cast<unsigned long>(range.samples));
    return true;
  }
  if (get) {
    const uint32_t left = range.expires_at && static_cast<int32_t>(range.expires_at - now_ms) > 0
        ? range.expires_at - now_ms : 0;
    snprintf(reply, capacity, "cpu_test=%s min=%u max=%u actual=%uMHz seen=%u..%u n=%lu left_ms=%lu host_stop=%u rejected=%u isolated=%u usb_hold=%u; RAM only",
        range.armed_until ? "armed" : left ? "on" : "off", unsigned(range.minimum), unsigned(range.maximum),
        unsigned(board.getCpuFrequencyMHz()),
        unsigned(range.samples ? range.seen_minimum : 0), unsigned(range.seen_maximum),
        static_cast<unsigned long>(range.samples), static_cast<unsigned long>(left),
        unsigned(range.host_interrupted), unsigned(range.rejected), unsigned(range.isolated),
        unsigned(range.native_usb_resume_hold));
    return true;
  }
  if (strcmp(arg, "off") == 0) {
    range.armed_until = 0;
    range.apply_after = 0;
    range.remote = false;
    range.duration_ms = 0;
    range.expires_at = 0;
    finishTemporaryCpuMeasurement(range, now_ms);
    const bool restored = board.applyCpuFrequencyMHz(saved_selection, powersaving);
    restoreTemporaryCpuSerial(range);
    snprintf(reply, capacity, restored ? "OK - saved CPU policy restored"
        : "Error: CPU policy restore failed; reboot");
    return true;
  }
#if defined(ESP_PLATFORM) && CONFIG_IDF_TARGET_ESP32S3 && defined(CONFIG_PM_ENABLE) && CONFIG_PM_ENABLE
  bool isolate = false;
  if (strncmp(arg, "isolate ", 8) == 0) {
    isolate = true;
    arg += 8;
  }
  if (!local && isolate) {
    snprintf(reply, capacity, "Error: isolate is local only");
    return true;
  }
#if !(defined(MESH_ESP32_HWCDC_SESSION_GUARD) && MESH_ESP32_HWCDC_SESSION_GUARD) && \
    defined(ARDUINO_USB_CDC_ON_BOOT) && ARDUINO_USB_CDC_ON_BOOT
  if (isolate) {
    snprintf(reply, capacity, "Error: isolate requires native USB/JTAG or hardware UART");
    return true;
  }
#endif
  unsigned minimum = 0, maximum = 0, seconds = 0;
  char extra = 0;
  if (sscanf(arg, "%u,%u,%u%c", &minimum, &maximum, &seconds, &extra) != 3
      || !temporaryCpuMHz(minimum) || !temporaryCpuMHz(maximum)
      || minimum > maximum || seconds < 5 || seconds > 120) {
    snprintf(reply, capacity, "Error: use min,max,seconds (2|4|5|10|20|40|80; 5..120s)");
    return true;
  }
  if (!local && board.isUsbHostConnected()) {
    snprintf(reply, capacity, "Error: USB host connected; remote clock trial not started");
    return true;
  }
  range.minimum = minimum;
  range.maximum = maximum;
  range.seen_minimum = UINT16_MAX;
  range.seen_maximum = 0;
  range.samples = 0;
  range.outside_samples = 0;
  range.measured_ms = 0;
  range.measured_sleep_us = 0;
  range.measured_sleep_calls = 0;
  range.started_ms = 0;
  range.host_interrupted = false;
  range.rejected = false;
  range.isolated = isolate;
  range.remote = !local;
  range.armed_until = 0;
  range.apply_after = 0;
  range.host_absent_since = 0;
  range.duration_ms = 0;
  range.expires_at = 0;
  if (!local) {
    // A slow LoRa reply can still be in flight after the command handler
    // returns. Begin later, then restore the saved clock without confirmation.
    range.duration_ms = seconds * 1000U;
    range.apply_after = now_ms + 20000U;
    range.armed_until = now_ms + 35000U;
    snprintf(reply, capacity, "OK - remote %u..%uMHz trial starts in 20s for %us; auto restore",
        minimum, maximum, seconds);
  } else if (isolate || (minimum < 80 && board.isUsbHostConnected())) {
    // Store the requested duration until the host has been absent for 5 s.
    range.duration_ms = seconds * 1000U;
    range.armed_until = now_ms + 30000U;
    if (!range.armed_until) range.armed_until = 1;
    range.park_at = isolate ? now_ms + 500U : 0;
    snprintf(reply, capacity, isolate
        ? "OK - console will pause for %u..%uMHz %us test, then resume"
        : "OK - armed %u..%uMHz for %us; remove USB data within 30s",
        minimum, maximum, seconds);
  } else if (!applyTemporaryCpuRange(minimum, maximum)) {
    range.rejected = true;
    (void)board.applyCpuFrequencyMHz(saved_selection, powersaving);
    snprintf(reply, capacity, "Error: CPU range rejected; saved policy restored");
  } else {
    range.expires_at = now_ms + seconds * 1000U;
    if (!range.expires_at) range.expires_at = 1;
    beginTemporaryCpuMeasurement(range, now_ms);
    snprintf(reply, capacity, "OK - temporary %u..%uMHz for %us; actual=%uMHz",
        minimum, maximum, seconds, unsigned(board.getCpuFrequencyMHz()));
  }
#else
  snprintf(reply, capacity, "Error: temporary clock range requires ESP32-S3 PM support");
#endif
  return true;
}

enum class UartQuietAction : uint8_t { Status, Schedule, Cancel };
using UartQuietHandler = bool (*)(void*, UartQuietAction, uint16_t, char*, size_t);
struct UartQuietControl {
  void* owner = nullptr;
  UartQuietHandler handle = nullptr;
};
inline UartQuietControl& uartQuietControl() {
  static UartQuietControl value;
  return value;
}
inline void registerUartQuietControl(void* owner, UartQuietHandler handle) {
  uartQuietControl().owner = owner;
  uartQuietControl().handle = handle;
}

// The physical UART and its role's protocol session must stop together. A
// failed Park callback must leave that session intact so the console remains
// usable. Infrastructure roles without a framed session need no callback.
enum class UartQuietSessionAction : uint8_t { Park, Resume };
using UartQuietSessionHandler = bool (*)(void*, UartQuietSessionAction);
struct UartQuietSessionControl {
  void* owner = nullptr;
  UartQuietSessionHandler handle = nullptr;
};
inline UartQuietSessionControl& uartQuietSessionControl() {
  static UartQuietSessionControl value;
  return value;
}
inline void registerUartQuietSessionControl(void* owner, UartQuietSessionHandler handle) {
  uartQuietSessionControl().owner = owner;
  uartQuietSessionControl().handle = handle;
}
inline bool transitionUartQuietSession(UartQuietSessionAction action) {
  const auto& control = uartQuietSessionControl();
  return !control.handle || control.handle(control.owner, action);
}

inline bool manualCpuSleepEnabled() { return powerTestControls().sleep_enabled; }
inline constexpr bool uartIdleSleepSupported() {
#if (defined(ARDUINO_USB_CDC_ON_BOOT) && ARDUINO_USB_CDC_ON_BOOT) \
    || defined(SERIAL_RX) || defined(SERIAL_TX)
  return false;
#else
  return true;
#endif
}
inline bool uartIdleSleepEnabled() {
  return uartIdleSleepSupported() && powerTestControls().uart_idle_sleep;
}
inline uint32_t profileSleepSliceMillis() { return powerTestControls().slice_ms; }
#if defined(MESH_W12_PRAM_EXPERIMENT) && MESH_W12_PRAM_EXPERIMENT
// The on-chip scanner needs only its periodic health poll; host-managed
// profile switching must continue to use the short slice above.
inline constexpr uint32_t autonomousProfileSleepSliceMillis() { return 1000; }
#endif
inline uint32_t profileSleepGuardMicros() { return uint32_t(powerTestControls().guard_ms) * 1000; }
inline uint32_t profileSleepMinimumMicros() { return uint32_t(powerTestControls().minimum_ms) * 1000; }
inline uint32_t profileSleepSettleMillis(uint32_t normal) {
  return powerTestControls().settle_ms ? powerTestControls().settle_ms : normal;
}

// Infrastructure has no Bluetooth modem policy, but must honor a saved CPU
// choice at boot and after preference changes without reconfiguring each loop.
template <typename Board>
bool serviceCpuFrequencyPolicy(Board& board, uint16_t selected, uint8_t power_mode,
                               uint32_t now_ms, bool force = false, bool profiles_enabled = false) {
  const bool powersaving = power_mode != 0;
  selected = cpuclock::effectiveSelection(board, selected, power_mode);
  if (serviceTemporaryCpuRange(board, selected, powersaving, now_ms)) return true;
  struct State {
    uint16_t selected = UINT16_MAX;
    bool powersaving = false;
    bool profiles_enabled = false;
    uint32_t retry_at = 0;
  };
  static State state;
  profiles_enabled = cpuclock::profilePerformanceEnabled(profiles_enabled);
  board.setRadioProfileCpuClockPolicy(profiles_enabled);
  if (!force && state.selected == selected && state.powersaving == powersaving
      && state.profiles_enabled == profiles_enabled
      && (!cpuclock::adaptive(selected)
          || board.getCpuFrequencyMHz() == board.resolveCpuFrequencyMHz(selected, powersaving))) return true;
  if (!force && state.retry_at && static_cast<int32_t>(now_ms - state.retry_at) < 0) return false;
  if (!board.applyCpuFrequencyMHz(selected, powersaving)) {
    state.retry_at = now_ms + 5000;
    if (!state.retry_at) state.retry_at = 1;
    return false;
  }
  state.selected = selected;
  state.powersaving = powersaving;
  state.profiles_enabled = profiles_enabled;
  state.retry_at = 0;
  return true;
}

inline bool powerTestNumber(const char* text, uint16_t minimum, uint16_t maximum, uint16_t& output) {
  if (!text || !*text) return false;
  uint32_t value = 0;
  for (const char* p = text; *p; ++p) {
    if (*p < '0' || *p > '9') return false;
    value = value * 10 + unsigned(*p - '0');
    if (value > maximum) return false;
  }
  if (value < minimum) return false;
  output = uint16_t(value);
  return true;
}

inline void formatPowerTestControls(char* reply, size_t capacity) {
  const auto& value = powerTestControls();
  char settle[8], uart[48] = "uart=unsupported";
  if (value.settle_ms) snprintf(settle, sizeof(settle), "%u", unsigned(value.settle_ms));
  else strcpy(settle, "auto");
  const auto& quiet = uartQuietControl();
  if (quiet.handle) quiet.handle(quiet.owner, UartQuietAction::Status, 0, uart, sizeof(uart));
  snprintf(reply, capacity, "sleep=%s slice_ms=%u guard_ms=%u min_ms=%u settle_ms=%s %s uart_idle=%s; RAM only",
      value.sleep_enabled ? "on" : "off", unsigned(value.slice_ms), unsigned(value.guard_ms),
      unsigned(value.minimum_ms), settle, uart,
      uartIdleSleepSupported() ? (value.uart_idle_sleep ? "on" : "off") : "unsupported");
}

inline bool handlePowerTestCommand(const char* command, char* reply, size_t capacity, bool local) {
  const bool get = strcmp(command, "get powersaving.test") == 0;
  const char* arguments = strncmp(command, "set powersaving.test ", 21) == 0 ? command + 21 : nullptr;
  if (!get && !arguments && strcmp(command, "set powersaving.test") != 0) return false;
  if (!local) {
    snprintf(reply, capacity, "Error: powersaving.test is local only");
    return true;
  }
  if (get) { formatPowerTestControls(reply, capacity); return true; }
  auto& value = powerTestControls();
  if (arguments && strcmp(arguments, "reset") == 0) {
    const auto& quiet = uartQuietControl();
    if (quiet.handle && !quiet.handle(quiet.owner, UartQuietAction::Cancel, 0, reply, capacity)) return true;
    value = PowerTestControls();
  } else if (arguments && (strcmp(arguments, "sleep on") == 0 || strcmp(arguments, "sleep off") == 0)) {
    value.sleep_enabled = strcmp(arguments, "sleep on") == 0;
  } else if (arguments && (strcmp(arguments, "uart_idle on") == 0 || strcmp(arguments, "uart_idle off") == 0)) {
    if (!uartIdleSleepSupported()) {
      snprintf(reply, capacity, "Error: uart_idle requires a default hardware UART console");
      return true;
    }
    value.uart_idle_sleep = strcmp(arguments, "uart_idle on") == 0;
  } else if (arguments && strncmp(arguments, "uart_quiet ", 11) == 0) {
    const auto& quiet = uartQuietControl();
    uint16_t seconds = 0;
    const bool cancel = strcmp(arguments + 11, "off") == 0;
    if (!cancel && !powerTestNumber(arguments + 11, 5, 300, seconds)) {
      snprintf(reply, capacity, "Error: uart_quiet requires 5..300 seconds or off"); return true;
    }
    if (!quiet.handle) snprintf(reply, capacity, "Error: UART quiet is unsupported");
    else quiet.handle(quiet.owner, cancel ? UartQuietAction::Cancel : UartQuietAction::Schedule,
                      seconds, reply, capacity);
    return true;
  } else {
    uint16_t number = 0;
    if (arguments && strncmp(arguments, "slice_ms ", 9) == 0
        && powerTestNumber(arguments + 9, 2, 20, number)) value.slice_ms = uint8_t(number);
    else if (arguments && strncmp(arguments, "guard_ms ", 9) == 0
        && powerTestNumber(arguments + 9, 0, 20, number)) value.guard_ms = uint8_t(number);
    else if (arguments && strncmp(arguments, "min_ms ", 7) == 0
        && powerTestNumber(arguments + 7, 1, 10, number)) value.minimum_ms = uint8_t(number);
    else if (arguments && strcmp(arguments, "settle_ms auto") == 0) value.settle_ms = 0;
    else if (arguments && strncmp(arguments, "settle_ms ", 10) == 0
        && powerTestNumber(arguments + 10, 1, 50, number)) value.settle_ms = uint8_t(number);
    else {
      snprintf(reply, capacity, "Error: use sleep on|off, slice_ms 2..20, guard_ms 0..20, min_ms 1..10, settle_ms auto|1..50, uart_idle on|off, uart_quiet 5..300|off, reset");
      return true;
    }
  }
  formatPowerTestControls(reply, capacity);
  return true;
}

}  // namespace esp32
}  // namespace mesh
