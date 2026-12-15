#pragma once

#include "UsbDataLock.h"

#include <MeshCore.h>
#include <Arduino.h>

#ifndef USER_BTN_PRESSED
#define USER_BTN_PRESSED LOW
#endif

#if defined(ESP_PLATFORM)

#include <rom/rtc.h>
#include <sys/time.h>
#include <Wire.h>
#include "soc/rtc.h"
#include "esp_system.h"
#include <driver/rtc_io.h>
#include "ESP32TrueRandom.h"
#include "ESP32GpioHold.h"
#include "UsbLogging.h"
#include "UsbHostSleepPolicy.h"
#include "PowerSavingDiagnostics.h"
#include "ui/CompanionInputWake.h"
#include "esp32/LightSleepPolicy.h"
#include "esp32/PeripheralIdle.h"
#include "esp32/PowerTestControls.h"
#include "esp32/CpuClockPolicy.h"
#include "esp32/VoltageMonitor.h"
#if defined(MESH_W12_PRAM_EXPERIMENT) && MESH_W12_PRAM_EXPERIMENT
#include <esp_sleep.h>
#include <driver/gpio.h>
#include "radiolib/W12PramSleepDiag.h"
inline void w12RecordSleepWake(esp_err_t error, bool radio_wakeup, gpio_num_t pin) {
  if (error != ESP_OK) return;
  const auto cause = esp_sleep_get_wakeup_cause();
  const auto kind = cause == ESP_SLEEP_WAKEUP_GPIO ? mesh::w12pram::WakeKind::Gpio
      : cause == ESP_SLEEP_WAKEUP_TIMER ? mesh::w12pram::WakeKind::Timer
      : mesh::w12pram::WakeKind::Other;
  const bool radio_high = kind == mesh::w12pram::WakeKind::Gpio
      && radio_wakeup && gpio_get_level(pin) == HIGH;
  mesh::w12pram::sleepDiag().record(true, kind, radio_high);
}
#endif
#include <esp_pm.h>
// Only hardware USB Serial/JTAG with tickless idle supports this policy.
// USB OTG CDC and UART companions keep their existing sleep configuration.
#if MESH_ESP32_HWCDC_SESSION_GUARD && CONFIG_PM_ENABLE && CONFIG_FREERTOS_USE_TICKLESS_IDLE && \
    (defined(BLE_PIN_CODE) || defined(ENABLE_USB_INTERFACE))
#define MESH_HWCDC_AUTO_SLEEP 1
#include "esp32/UsbAutoLightSleep.h"
#else
#define MESH_HWCDC_AUTO_SLEEP 0
#endif
#if CONFIG_IDF_TARGET_ESP32
#include <soc/efuse_reg.h>
#endif
#if defined(STATION_G3_ESP32)
#include <StationG3RadioSlot.h>
#endif

#ifndef MESH_ESP32_USB_HOST_LOSS_SLEEP_GRACE_MS
  #define MESH_ESP32_USB_HOST_LOSS_SLEEP_GRACE_MS 120000UL
#endif
static_assert(MESH_ESP32_USB_HOST_LOSS_SLEEP_GRACE_MS <= 0x7fffffffUL,
              "USB host-loss sleep grace must fit a bounded millis interval");

#if defined(ARDUINO_USB_CDC_ON_BOOT) && ARDUINO_USB_CDC_ON_BOOT && \
    (!defined(ARDUINO_USB_MODE) || !ARDUINO_USB_MODE)
#include <USB.h>
#endif

#if !defined(LIGHTWEIGHT_WIFI_OTA)
class AsyncWebServer;
#elif defined(ADMIN_PASSWORD) || defined(COMPANION_RADIO_FULL)
#include <helpers/esp32/WiFiOtaSession.h>
#endif
#include <helpers/KeyValueStore.h>

class ESP32Board : public mesh::MainBoard {
protected:
  uint8_t startup_reason;
  bool inhibit_sleep = false;
  bool companion_button_wake = false;
#if defined(MOMENTARY_BUTTON_WAKE_FROM_SLEEP) && MOMENTARY_BUTTON_WAKE_FROM_SLEEP
  bool button_wake_hold_active = false;
  uint32_t button_wake_at = 0;
#endif
  bool ota_started_ap = false;
  bool ota_started_radio = false;
  bool companion_cpu_clock_policy = false;
  bool radio_profile_cpu_clock_policy = false;
  bool applied_profile_cpu_clock_policy = false;
#if MESH_HWCDC_AUTO_SLEEP
  mesh::esp32::UsbAutoLightSleep usb_auto_sleep;
#endif
  bool applied_cpu_clock_valid = false;
  uint16_t requested_cpu_clock_selection = 0;
  bool requested_cpu_clock_powersaving = false;
  uint16_t sampled_profile_cpu_mhz = 0;
  uint32_t profile_cpu_clock_retry_at = 0;
  uint32_t uart_quiet_start_at = 0;
  uint32_t uart_quiet_restore_at = 0;
  uint16_t uart_quiet_seconds = 0;
#if !defined(ARDUINO_USB_CDC_ON_BOOT) || !ARDUINO_USB_CDC_ON_BOOT
  uint32_t uart_console_last_rx = 0;
  bool uart_console_active = false;
#endif
#if MESH_ESP32_USB_CONSOLE_COOPERATIVE
  mesh::UsbHostSleepPolicy usb_host_sleep_policy;
#endif
#if defined(LIGHTWEIGHT_WIFI_OTA)
  void* ota_server = nullptr;
#if defined(ADMIN_PASSWORD) || defined(COMPANION_RADIO_FULL)
  mesh::wifi::OtaSessionIdentity ota_identity;
  friend class LightweightOTAServer;
#endif
#else
  AsyncWebServer* ota_server = nullptr;
#endif
  static inline portMUX_TYPE sleepMux = portMUX_INITIALIZER_UNLOCKED;

public:
  void begin() {
    mesh::esp32::voltage::checkWake();
    // Digital deep-sleep auto-hold survives wake. Clear it before runtime,
    // restoring the dedicated radio select before releasing its per-pin hold.
    mesh::esp32::resetTerminalDeepSleepHolds();
  #if defined(STATION_G3_ESP32)
    mesh::esp32::releaseOutputAfterDeepSleep(
        (gpio_num_t)station_g3::activePins().nss, HIGH);
  #elif defined(P_LORA_NSS)
    mesh::esp32::releaseOutputAfterDeepSleep((gpio_num_t)P_LORA_NSS, HIGH);
  #endif

    // Arduino's early init hook normally captured this before initVariant().
    // Keep this idempotent fallback before this class touches ADC peripherals.
    mesh::initializeESP32TrueRandom();

    // for future use, sub-classes SHOULD call this from their begin()
    startup_reason = BD_STARTUP_NORMAL;    

    mesh::esp32::registerUartQuietControl(this,
        [](void* owner, mesh::esp32::UartQuietAction action, uint16_t seconds,
           char* reply, size_t capacity) {
          return static_cast<ESP32Board*>(owner)->handleUartQuiet(action, seconds, reply, capacity);
        });

  #ifdef ESP32_CPU_FREQ
    setCpuFrequencyMhz(ESP32_CPU_FREQ);
  #endif

  #ifdef PIN_VBAT_READ
    // battery read support
    pinMode(PIN_VBAT_READ, INPUT);
  #if ESP_ARDUINO_VERSION_MAJOR < 3
    adcAttachPin(PIN_VBAT_READ);
  #endif
  #endif

  #ifdef P_LORA_TX_LED
    pinMode(P_LORA_TX_LED, OUTPUT);
    digitalWrite(P_LORA_TX_LED, LOW);
  #endif

  #if defined(PIN_BOARD_SDA) && defined(PIN_BOARD_SCL)
   #if PIN_BOARD_SDA >= 0 && PIN_BOARD_SCL >= 0
    Wire.begin(PIN_BOARD_SDA, PIN_BOARD_SCL);
   #endif
  #else
    Wire.begin();
  #endif    
  }

  void attachDynamicPrefs(KeyValueStore* prefs) { (void)prefs; }  // no-op

#if MESH_HWCDC_AUTO_SLEEP
  bool usbAutoSleepReady() const { return usb_auto_sleep.ready(); }
  void idleWithUsbSleepGuard(uint32_t ms, bool allow_configured_wait = false) {
    usb_auto_sleep.idle(ms, isUsbSleepHeld() || inhibit_sleep, allow_configured_wait);
  }
#endif

  void setCompanionCpuClockPolicy(bool enabled) { companion_cpu_clock_policy = enabled; }
  void enableCompanionButtonWake() { companion_button_wake = true; }
  void setRadioProfileCpuClockPolicy(bool enabled) {
    radio_profile_cpu_clock_policy = mesh::esp32::cpuclock::profilePerformanceEnabled(enabled);
  }
  uint16_t getCpuFrequencyMHz() const override { return ::getCpuFrequencyMhz(); }
  bool supportsCpuFrequencyMHz(uint16_t mhz) const override {
#if CONFIG_IDF_TARGET_ESP32H2
    (void)mhz;
    return false;
#else
    if (mhz == 80) return true;
#if MESH_ESP32_ADAPTIVE_CLOCK
    if (mesh::esp32::cpuclock::adaptive(mhz)) return mesh::esp32::cpuclock::validSelection(mhz);
#endif
#if CONFIG_IDF_TARGET_ESP32 || CONFIG_IDF_TARGET_ESP32S2 || CONFIG_IDF_TARGET_ESP32S3 \
    || CONFIG_IDF_TARGET_ESP32C3 || CONFIG_IDF_TARGET_ESP32C6
    if (mhz == 160) return true;
#endif
#if CONFIG_IDF_TARGET_ESP32 || CONFIG_IDF_TARGET_ESP32S2 || CONFIG_IDF_TARGET_ESP32S3
    if (mhz == 240) {
#if CONFIG_IDF_TARGET_ESP32
      if (REG_GET_BIT(EFUSE_BLK0_RDATA3_REG, EFUSE_RD_CHIP_CPU_FREQ_RATED)
          && REG_GET_BIT(EFUSE_BLK0_RDATA3_REG, EFUSE_RD_CHIP_CPU_FREQ_LOW)) return false;
#endif
      return true;
    }
#endif
    return false;
#endif
  }

  uint16_t resolveCpuFrequencyMHz(uint16_t selected, bool powersaving) {
#if MESH_ESP32_ADAPTIVE_CLOCK
    if (mesh::esp32::cpuclock::adaptive(selected)) {
      // A host's USB frames arrive before a CDC client opens the port.
      // VBUS alone and the sleep grace after unplug are not active data.
      bool usb = false;
      if (!mesh::usbDataLocked()) {
#if defined(ARDUINO_USB_CDC_ON_BOOT) && ARDUINO_USB_CDC_ON_BOOT
        usb = isUsbHostConnected();
#else
        // USB-to-UART adapters have no host signal. Use console activity.
        observeUartConsoleInput();
        usb = (uart_console_active && uint32_t(millis() - uart_console_last_rx) < 15000UL)
            || mesh::isUsbLoggingEnabled();
#endif
      }
      return mesh::esp32::cpuclock::serviceAdjustedMHz(selected, usb,
          mesh::esp32::cpuclock::needsWirelessClock(), radio_profile_cpu_clock_policy);
    }
#endif
    uint16_t maximum = mesh::esp32::cpuclock::resolveMHz(
        selected, powersaving, companion_cpu_clock_policy);
    if (!selected && radio_profile_cpu_clock_policy) {
      // Keep Auto at a stable 80 MHz while scanning with power saving on.
      // Explicit selections still win; PS off uses the fastest supported clock.
      if (powersaving) return 80;
      const uint16_t candidates[] = {240, 160, 80};
      for (uint16_t candidate : candidates) {
        if (supportsCpuFrequencyMHz(candidate)) return candidate;
      }
    }
    if (!selected && maximum == 240 && !supportsCpuFrequencyMHz(240)
        && supportsCpuFrequencyMHz(160)) maximum = 160;
    return maximum;
  }

  // Seed the loaded choice before saved profiles can retune the radio. Keep
  // this request even when the SDK cannot apply it on the first attempt.
  void setCpuFrequencyRequest(uint16_t selected, bool powersaving) override {
    if (requested_cpu_clock_selection != selected || requested_cpu_clock_powersaving != powersaving) {
      requested_cpu_clock_selection = selected;
      requested_cpu_clock_powersaving = powersaving;
      applied_cpu_clock_valid = false;
      profile_cpu_clock_retry_at = 0;
    }
  }

  bool applyCpuFrequencyMHz(uint16_t selected, bool powersaving) override {
    if (!mesh::esp32::cpuclock::validSelection(selected)
        || (selected && !supportsCpuFrequencyMHz(selected))) return false;
#if MESH_ESP32_ADAPTIVE_CLOCK
    std::lock_guard<std::mutex> lock(mesh::esp32::cpuclock::clockMutex());
#endif
    setCpuFrequencyRequest(selected, powersaving);
    const uint16_t maximum = resolveCpuFrequencyMHz(selected, powersaving);
    applied_cpu_clock_valid = false;
    bool verify_fixed_clock = selected || radio_profile_cpu_clock_policy
        || (companion_cpu_clock_policy && !mesh::esp32::cpuclock::automaticDownclockAllowed());
#if defined(CONFIG_PM_ENABLE) && CONFIG_PM_ENABLE
    const uint16_t minimum = !selected && !radio_profile_cpu_clock_policy
        && companion_cpu_clock_policy && powersaving
        && mesh::esp32::cpuclock::automaticDownclockAllowed() && maximum > 40
        ? 40 : maximum;
    verify_fixed_clock = minimum == maximum;
#if CONFIG_IDF_TARGET_ESP32C3
    esp_pm_config_esp32c3_t config;
#elif CONFIG_IDF_TARGET_ESP32S3
    esp_pm_config_esp32s3_t config;
#elif CONFIG_IDF_TARGET_ESP32
    esp_pm_config_esp32_t config;
#else
    esp_pm_config_t config;
#endif
    config.max_freq_mhz = maximum;
    config.min_freq_mhz = minimum;
#if MESH_HWCDC_AUTO_SLEEP
    config.light_sleep_enable = companion_cpu_clock_policy && powersaving && usb_auto_sleep.prepare();
#elif (defined(ARDUINO_USB_CDC_ON_BOOT) && ARDUINO_USB_CDC_ON_BOOT) || defined(ENABLE_USB_INTERFACE)
    config.light_sleep_enable = false;
#else
    config.light_sleep_enable = companion_cpu_clock_policy && powersaving && !Serial;
#endif
    if (esp_pm_configure(&config) != ESP_OK) return false;
    // IDF applies its new clock table on a PM mode transition. Yield before
    // checking a fixed clock so the previous speed cannot reject a valid
    // request. Stable clocks and variable Auto policies do not need to wait.
    if (verify_fixed_clock) {
      for (uint8_t attempt = 0; getCpuFrequencyMHz() != maximum && attempt < 10; ++attempt)
        delay(1);
    }
#else
    if (!setCpuFrequencyMhz(maximum)) return false;
#endif
    if (verify_fixed_clock && getCpuFrequencyMHz() != maximum) return false;
    applied_profile_cpu_clock_policy = radio_profile_cpu_clock_policy;
    applied_cpu_clock_valid = true;
    profile_cpu_clock_retry_at = 0;
    return true;
  }

  bool prepareRadioProfileCpuClock(bool enabled, bool& changed) override {
    changed = false;
    setRadioProfileCpuClockPolicy(enabled);
    uint16_t previous = 0;
    const bool fixed_clock = requested_cpu_clock_selection || radio_profile_cpu_clock_policy;
    const bool clock_drifted = fixed_clock && getCpuFrequencyMHz()
        != resolveCpuFrequencyMHz(requested_cpu_clock_selection, requested_cpu_clock_powersaving);
    if (!applied_cpu_clock_valid || applied_profile_cpu_clock_policy != radio_profile_cpu_clock_policy
        || clock_drifted) {
      const uint32_t now = millis();
      if (profile_cpu_clock_retry_at && static_cast<int32_t>(now - profile_cpu_clock_retry_at) < 0)
        return false;
      previous = getCpuFrequencyMHz();
      if (!applyCpuFrequencyMHz(requested_cpu_clock_selection, requested_cpu_clock_powersaving)) {
        profile_cpu_clock_retry_at = now + 5000;
        if (!profile_cpu_clock_retry_at) profile_cpu_clock_retry_at = 1;
        return false;
      }
      profile_cpu_clock_retry_at = 0;
    }
    // Observe explicit clock changes too. Reset only the pair's timing proof,
    // once per effective transition; hardware failure counters stay intact.
    if (radio_profile_cpu_clock_policy) {
      const uint16_t current = getCpuFrequencyMHz();
      changed = (previous && previous != current)
          || (sampled_profile_cpu_mhz && sampled_profile_cpu_mhz != current);
      sampled_profile_cpu_mhz = current;
    } else sampled_profile_cpu_mhz = 0;
    return true;
  }

  bool handleUartQuiet(mesh::esp32::UartQuietAction action, uint16_t seconds,
                       char* reply, size_t capacity) {
#if (defined(ARDUINO_USB_CDC_ON_BOOT) && ARDUINO_USB_CDC_ON_BOOT) \
    || defined(SERIAL_RX) || defined(SERIAL_TX)
    (void)seconds;
    const bool harmless = action != mesh::esp32::UartQuietAction::Schedule;
    snprintf(reply, capacity, harmless ? "uart=unsupported"
        : "Error: UART quiet requires a default hardware UART console");
    return harmless;
#else
    if (mesh::usbDataLocked()) {
      snprintf(reply, capacity, "uart=locked");
      return false;
    }
    if (action == mesh::esp32::UartQuietAction::Cancel) {
      uart_quiet_start_at = 0;
      if (uart_quiet_restore_at) {
        Serial.begin(115200);  // all four roles start this same default console
        if (!Serial) {
          uart_quiet_restore_at = millis() + 1000;
          if (!uart_quiet_restore_at) uart_quiet_restore_at = 1;
          snprintf(reply, capacity, "Error: UART restore failed; retrying automatically");
          return false;
        }
        if (!mesh::esp32::transitionUartQuietSession(
                mesh::esp32::UartQuietSessionAction::Resume)) {
          uart_quiet_restore_at = millis() + 1000;
          if (!uart_quiet_restore_at) uart_quiet_restore_at = 1;
          snprintf(reply, capacity, "Error: UART session restore failed; retrying automatically");
          return false;
        }
        uart_quiet_restore_at = 0;
      }
      uart_quiet_seconds = 0;
    } else if (action == mesh::esp32::UartQuietAction::Schedule) {
      if (seconds < 5 || seconds > 300 || uart_quiet_start_at || uart_quiet_restore_at
          || !Serial || inhibit_sleep || isOTAUpdateRunning() || isRadioTestActive()
          || mesh::isUsbLoggingEnabled()) {
        snprintf(reply, capacity, "Error: UART quiet needs an idle console, logging/OTA off, and 5..300 seconds");
        return false;
      }
      uart_quiet_seconds = seconds;
      uart_quiet_start_at = millis() + 100;
      if (!uart_quiet_start_at) uart_quiet_start_at = 1;
      snprintf(reply, capacity, "OK - UART quiet in 100ms after replies drain, for %us; automatic restore", unsigned(seconds));
      return true;
    }
    const int32_t remaining = static_cast<int32_t>(uart_quiet_restore_at - millis());
    snprintf(reply, capacity, "uart=%s remaining_s=%lu", uart_quiet_start_at ? "armed"
        : uart_quiet_restore_at ? "quiet" : "active", static_cast<unsigned long>(
            uart_quiet_start_at ? uart_quiet_seconds : uart_quiet_restore_at && remaining > 0
                ? (uint32_t(remaining) + 999) / 1000 : 0));
    return true;
#endif
  }

  // Call after the role's reply pump, and regardless of its sleep decision.
  // A quiet console is always restored by a timer; no permanent guard bypass.
  void servicePowerTestControls(bool replies_drained = true) {
#if (!defined(ARDUINO_USB_CDC_ON_BOOT) || !ARDUINO_USB_CDC_ON_BOOT) \
    && !defined(SERIAL_RX) && !defined(SERIAL_TX)
    char ignored[96];
    const uint32_t now = millis();
    if (uart_quiet_restore_at && (static_cast<int32_t>(now - uart_quiet_restore_at) >= 0
        || inhibit_sleep || isOTAUpdateRunning() || isRadioTestActive() || mesh::isUsbLoggingEnabled())) {
      handleUartQuiet(mesh::esp32::UartQuietAction::Cancel, 0, ignored, sizeof(ignored));
    }
    if (!uart_quiet_start_at || static_cast<int32_t>(now - uart_quiet_start_at) < 0) return;
    if (static_cast<int32_t>(now - uart_quiet_start_at) >= 1900
        || inhibit_sleep || isOTAUpdateRunning() || isRadioTestActive() || mesh::isUsbLoggingEnabled()) {
      uart_quiet_start_at = 0; uart_quiet_seconds = 0;
      return;
    }
    if (!replies_drained || mesh::hasPendingUsbTerminalOutput()) return;
    Serial.flush();  // drain the hardware FIFO containing the acknowledgement
    if (!mesh::esp32::transitionUartQuietSession(
            mesh::esp32::UartQuietSessionAction::Park)) return;
    Serial.end();
    uart_quiet_restore_at = millis() + uint32_t(uart_quiet_seconds) * 1000;
    if (!uart_quiet_restore_at) uart_quiet_restore_at = 1;
    uart_quiet_start_at = 0;
#else
    (void)replies_drained;
#endif
  }

  // Temperature from ESP32 MCU
  float getMCUTemperature() override {
    uint32_t raw = 0;

    // To get and average the temperature so it is more accurate, especially in low temperature
    for (int i = 0; i < 4; i++) {
      raw += temperatureRead();
    }

    return raw / 4;
  }

  virtual void shutdownPeripherals();
  virtual void powerOff() override;
  virtual void enterDeepSleep(uint32_t secs) override;
#if MESH_ENABLE_EMERGENCY_POWER
  bool supportsEmergencySleep() const override { return true; }
  bool emergencySleepMilliseconds(uint32_t millisecs) override;
#endif

#ifdef P_LORA_DIO_1
  uint32_t getIRQGpio() override {
  #ifdef P_LORA_DIO_1
    return P_LORA_DIO_1; // default for SX1262
  #else
    return -1;
  #endif
  }
#endif

  void sleep(uint32_t secs) override {
    sleepMicroseconds(static_cast<uint64_t>(secs) * 1000000ULL);
  }

  void sleepMilliseconds(uint32_t millisecs) override {
    if (millisecs != 0)
      sleepMicroseconds(static_cast<uint64_t>(millisecs) * 1000ULL, true);
  }

  void sleepMicroseconds(uint64_t wake_us, bool require_timer = false) {
    sleepMicrosecondsImpl(wake_us, require_timer, false, 0);
  }

  void observeUartConsoleInput() {
#if !defined(ARDUINO_USB_CDC_ON_BOOT) || !ARDUINO_USB_CDC_ON_BOOT
    if (Serial && Serial.available() > 0) {
      uart_console_last_rx = millis();
      uart_console_active = true;
    }
#endif
  }

  // Radio-profile visits use the low 32 bits of esp_timer_get_time()/micros().
  // An absolute deadline prevents setup work or a task preemption from making
  // the sleep slice outlast the visit which the scanner proved safe.
  bool sleepUntilMicroseconds(uint32_t deadline_us) {
    return sleepMicrosecondsImpl(0, true, true, deadline_us);
  }

  // Single-profile Companion idle may use a FreeRTOS idle wait when
  // the hardware UART has to remain powered. Scanner timing keeps its own API.
  bool idleUntilMicroseconds(uint32_t deadline_us) {
    return sleepMicrosecondsImpl(0, true, true, deadline_us, true);
  }

  bool sleepMicrosecondsImpl(uint64_t wake_us, bool require_timer,
                            bool has_deadline, uint32_t deadline_us,
                            bool allow_uart_idle = false) {
    using mesh::powerdiag::Reason;
    const bool diagnostics = mesh::powerdiag::enabled();
    // Preserve native-host signal history even while a test disables sleep.
    const bool usb_sleep_held = isUsbSleepHeld();
    if (!mesh::esp32::manualCpuSleepEnabled()) {
      if (diagnostics) mesh::powerdiag::boardVeto(Reason::PolicyOff, millis());
      return false;
    }
    // A temporary UART quiet interval must not sleep past console recovery.
    // This only shortens the request and leaves every normal wake guard live.
    if (uart_quiet_restore_at) {
      const int32_t remaining_ms = static_cast<int32_t>(uart_quiet_restore_at - millis());
      if (remaining_ms <= 0) return false;
      const uint32_t quiet_us = uint32_t(remaining_ms) * 1000UL;
      if (has_deadline) {
        const uint32_t now_us = micros();
        if (static_cast<int32_t>(deadline_us - now_us) > static_cast<int32_t>(quiet_us))
          deadline_us = now_us + quiet_us;
      } else {
        if (!wake_us || wake_us > quiet_us) wake_us = quiet_us;
        require_timer = true;
      }
    }
    // Native USB loses its connection in light sleep. An enumerated host
    // still needs USB serviced when no terminal asserts CDC DTR (for example,
    // after a Pi closes its serial port). Guard every caller here.
    // Sample even when another blocker is active, so an open console/OTA does
    // not leave the last positive native USB host signal stale.
    Reason veto_reason = Reason::Board;
    int32_t veto_detail = 1;  // Explicit inhibit_sleep.
    const auto hold = [&veto_reason, &veto_detail](bool active, Reason reason, int32_t detail = 0) {
      if (active) { veto_reason = reason; veto_detail = detail; }
      return active;
    };
    bool keep_awake = inhibit_sleep
        || hold(usb_sleep_held, Reason::UsbSession, 1)
        || hold(mesh::esp32::temporaryCpuRange().native_usb_resume_hold,
                Reason::UsbRecovery, 2)
        || hold(isRadioTestActive(), Reason::Board, 2);
#if defined(MOMENTARY_BUTTON_WAKE_FROM_SLEEP) && MOMENTARY_BUTTON_WAKE_FROM_SLEEP
    if (!companion_button_wake && button_wake_hold_active) {
      button_wake_hold_active = (uint32_t)(millis() - button_wake_at) < 30000UL;
      keep_awake = hold(button_wake_hold_active, Reason::Button) || keep_awake;
    }
#endif
#if !defined(ARDUINO_USB_CDC_ON_BOOT) || !ARDUINO_USB_CDC_ON_BOOT
    // Preserve the first command on a USB-to-UART bridge by default. An
    // operator can allow idle sleep and use a wake preamble before a command.
    observeUartConsoleInput();
    uart_console_active = uart_console_active && Serial
        && uint32_t(millis() - uart_console_last_rx) < 15000UL;
    const bool uart_can_sleep = mesh::esp32::uartIdleSleepEnabled() && !uart_console_active;
    keep_awake = keep_awake || hold(Serial && !uart_can_sleep, Reason::SerialIO);
#endif
#if MESH_USB_LOGGING_AVAILABLE
    // A live logging stream must also remain available before a host opens
    // it and across host disconnects. Compiled-out logging is not a blocker.
    keep_awake = keep_awake || hold(mesh::isUsbLoggingEnabled(), Reason::UsbLogging);
#endif
    if (!keep_awake) {
      const Reason wireless = mesh::esp32::manualLightSleepBlocker();
      keep_awake = hold(wireless != Reason::Count, wireless);
    }
    if (keep_awake) {
      if (diagnostics) mesh::powerdiag::boardVeto(veto_reason, millis(), veto_detail);
#if !defined(ARDUINO_USB_CDC_ON_BOOT) || !ARDUINO_USB_CDC_ON_BOOT
      if (veto_reason == Reason::SerialIO && (has_deadline ? allow_uart_idle : wake_us != 0)) {
        const uint32_t irq = getIRQGpio();
        const uint32_t end_us = has_deadline ? deadline_us
            : uint32_t(esp_timer_get_time()) + (wake_us > INT32_MAX ? INT32_MAX : uint32_t(wake_us));
        mesh::esp32::waitForPeripheralIdle(end_us, [irq]() {
          return Serial.available() > 0 || (irq != UINT32_MAX && gpio_get_level(gpio_num_t(irq)) == HIGH);
        });
        // UART work gets another loop immediately if it blocked even this
        // short wait. In particular, avoid the Companion's longer fallback.
        return true;
      }
#else
      (void)allow_uart_idle;
#endif
      if (!has_deadline) delay(1); // A bounded profile visit must retain polling.
      return false;
    }

    // Capture setup failures, but report them only after the wait (or veto).
    // Otherwise its real elapsed time would be mislabelled as blocked time.
    esp_err_t setup_error = ESP_OK;
    // Configure timer wakeup
    if (!has_deadline && wake_us > 0) {
      const esp_err_t error = esp_sleep_enable_timer_wakeup(wake_us);
      // A calibration slice must not inherit an old, longer timer after a
      // setup failure. Keep the legacy seconds API's policy unchanged.
      if (require_timer && error != ESP_OK) {
        if (diagnostics) mesh::powerdiag::boardError(error, millis());
        return false;
      }
      if (diagnostics && error != ESP_OK) setup_error = error;
    }

    const uint32_t irqGpio = getIRQGpio();
    const bool radio_wakeup = irqGpio != static_cast<uint32_t>(-1);
    if (has_deadline && !radio_wakeup) {
      // A timer-only wake cannot service a newly arrived profile packet.
      if (diagnostics) mesh::powerdiag::boardVeto(Reason::NoWake, millis());
      return false;
    }
#if defined(PIN_USER_BTN)
#if defined(MOMENTARY_BUTTON_WAKE_FROM_SLEEP) && MOMENTARY_BUTTON_WAKE_FROM_SLEEP
    const bool button_wake_enabled = true;
#else
    const bool button_wake_enabled = companion_button_wake;
#endif
    const int button_gpio = button_wake_enabled && uint32_t(PIN_USER_BTN) != irqGpio ? PIN_USER_BTN : -1;
#else
    constexpr int button_gpio = -1;
#endif
    if (!radio_wakeup && button_gpio < 0) {
      if (wake_us > 0) {
        if (diagnostics) mesh::powerdiag::sleepBegin(micros(), millis());
        const esp_err_t error = esp_light_sleep_start();
#if defined(MESH_W12_PRAM_EXPERIMENT) && MESH_W12_PRAM_EXPERIMENT
        w12RecordSleepWake(error, false, GPIO_NUM_0);
#endif
        if (diagnostics) {
          mesh::powerdiag::sleepEnd(micros());
          if (setup_error != ESP_OK) mesh::powerdiag::boardError(setup_error, millis());
          if (error != ESP_OK) mesh::powerdiag::boardError(error, millis());
        }
        return error == ESP_OK;
      } else if (diagnostics) {
        mesh::powerdiag::boardVeto(Reason::NoWake, millis());
      }
      return false;
    }

    // Set GPIO wakeup
    gpio_num_t wakeupPin = (gpio_num_t)irqGpio;

    // Disable CPU interrupt servicing
    portENTER_CRITICAL(&sleepMux);

    // Do not sleep over a pending packet or a press that needs polling.
    const bool radio_pending = radio_wakeup && gpio_get_level(wakeupPin) == HIGH;
    const bool button_pending = button_gpio >= 0
        && gpio_get_level((gpio_num_t)button_gpio) == USER_BTN_PRESSED;
    if (radio_pending || button_pending) {
      portEXIT_CRITICAL(&sleepMux);
      if (companion_button_wake && button_pending)
        mesh::ui::companionInputWake().noteActivity(millis());
      if (diagnostics && setup_error != ESP_OK) mesh::powerdiag::boardError(setup_error, millis());
      if (diagnostics) mesh::powerdiag::boardVeto(
          radio_pending ? Reason::Mesh : Reason::Button, millis(),
          radio_pending ? static_cast<int32_t>(irqGpio) : button_gpio);
      if (!has_deadline) delay(1);
      return false;
    }

    // Configure each level source before enabling global GPIO wake. Setup
    // errors must veto sleep even with diagnostics off: a timer alone cannot
    // replace the pending radio/button event which this caller must service.
    esp_err_t gpio_error = ESP_OK;
    if (radio_wakeup) {
      const esp_err_t error = gpio_wakeup_enable(wakeupPin, GPIO_INTR_HIGH_LEVEL);
      if (error != ESP_OK) gpio_error = error;
    }
    if (button_gpio >= 0) {
      const esp_err_t error = gpio_wakeup_enable((gpio_num_t)button_gpio,
          USER_BTN_PRESSED == LOW ? GPIO_INTR_LOW_LEVEL : GPIO_INTR_HIGH_LEVEL);
      if (gpio_error == ESP_OK && error != ESP_OK) gpio_error = error;
    }
    if (gpio_error == ESP_OK) gpio_error = esp_sleep_enable_gpio_wakeup();

    // The level source also catches an IRQ asserted while configuring wake.
    // Avoid entering the SDK at all if its pending state is already visible.
    const bool pending_after_setup = (radio_wakeup && gpio_get_level(wakeupPin) == HIGH)
        || (button_gpio >= 0
            && gpio_get_level((gpio_num_t)button_gpio) == USER_BTN_PRESSED);
    bool deadline_expired = false;
    if (has_deadline && gpio_error == ESP_OK && !pending_after_setup) {
      // Keep this immediately before the SDK wait with local interrupts held.
      // A short/rejected slice polls instead; it must not reuse an older timer.
      const int32_t remaining_us = static_cast<int32_t>(deadline_us - micros());
      if (remaining_us < static_cast<int32_t>(mesh::esp32::profileSleepMinimumMicros())) deadline_expired = true;
      else gpio_error = esp_sleep_enable_timer_wakeup(static_cast<uint32_t>(remaining_us));
    }
    esp_err_t sleep_error = ESP_OK;
    const bool can_enter_sleep = gpio_error == ESP_OK && !pending_after_setup && !deadline_expired;
    if (can_enter_sleep) {
      if (diagnostics) mesh::powerdiag::sleepBegin(micros(), millis());
#if defined(ENABLE_FEM_RXPS_GATE)
      onBeforeLightSleep();
#endif
      sleep_error = esp_light_sleep_start();
#if defined(ENABLE_FEM_RXPS_GATE)
      onAfterLightSleep(sleep_error == ESP_OK);
#endif
#if defined(MESH_W12_PRAM_EXPERIMENT) && MESH_W12_PRAM_EXPERIMENT
      w12RecordSleepWake(sleep_error, radio_wakeup, wakeupPin);
#endif
      if (diagnostics) mesh::powerdiag::sleepEnd(micros());
    }

    // Avoid ISR flood during wakeup due to HIGH LEVEL interrupt
    if (radio_wakeup) {
      gpio_wakeup_disable(wakeupPin);
      gpio_set_intr_type(wakeupPin, GPIO_INTR_POSEDGE);
    }
    const bool button_active_after_sleep = button_gpio >= 0
        && gpio_get_level((gpio_num_t)button_gpio) == USER_BTN_PRESSED;
    if (button_gpio >= 0) {
      gpio_wakeup_disable((gpio_num_t)button_gpio);
      // ESP32 MomentaryButton polls; only its sleep wake source is temporary.
      gpio_set_intr_type((gpio_num_t)button_gpio, GPIO_INTR_DISABLE);
#if defined(MOMENTARY_BUTTON_WAKE_FROM_SLEEP) && MOMENTARY_BUTTON_WAKE_FROM_SLEEP
      if (!companion_button_wake && gpio_get_level((gpio_num_t)button_gpio) == USER_BTN_PRESSED) {
        // Keep the UI responsive after the wake press has been released.
        button_wake_at = millis();
        button_wake_hold_active = true;
      }
#endif
    }

    // Enable CPU interrupt servicing
    portEXIT_CRITICAL(&sleepMux);
    if (companion_button_wake && button_active_after_sleep)
      mesh::ui::companionInputWake().noteActivity(millis());
    if (diagnostics) {
      if (setup_error != ESP_OK) mesh::powerdiag::boardError(setup_error, millis());
      if (gpio_error != ESP_OK) mesh::powerdiag::boardError(gpio_error, millis());
      if (sleep_error != ESP_OK) mesh::powerdiag::boardError(sleep_error, millis());
      if (pending_after_setup) mesh::powerdiag::boardVeto(
          radio_wakeup && gpio_get_level(wakeupPin) == HIGH ? Reason::Mesh : Reason::Button,
          millis());
      if (deadline_expired) mesh::powerdiag::boardVeto(Reason::Scheduled, millis());
    }
    return can_enter_sleep && sleep_error == ESP_OK;
  }

#ifdef ENABLE_FEM_RXPS_GATE
  // Sleep hooks run with interrupts disabled.
  virtual void onBeforeLightSleep() { }
  virtual void onAfterLightSleep(bool slept) { }
#endif

  uint8_t getStartupReason() const override { return startup_reason; }
  bool isUserGpioAvailable(uint8_t pin) const override;
  bool isPeripheralOutputAvailable(uint8_t pin) const override;
  bool isPeripheralPinAvailable(uint8_t pin, bool pullup = false) const override;
  bool isPeripheralButtonAvailable(uint8_t pin, bool pullup = true) const override;

  void applyLedPolicy() override {
    if (mesh::leds::enabled()) return;
#if defined(P_LORA_TX_LED)
    digitalWrite(P_LORA_TX_LED, LOW);
#elif defined(P_LORA_TX_NEOPIXEL_LED)
    neopixelWrite(P_LORA_TX_NEOPIXEL_LED, 0, 0, 0);
#endif
  }

#if defined(P_LORA_TX_LED)
  void onBeforeTransmit() override {
    if (mesh::leds::enabled()) digitalWrite(P_LORA_TX_LED, HIGH);   // turn TX LED on
  }
  void onAfterTransmit() override {
    digitalWrite(P_LORA_TX_LED, LOW);   // turn TX LED off
  }
#elif defined(P_LORA_TX_NEOPIXEL_LED)
  #define NEOPIXEL_BRIGHTNESS    64  // white brightness (max 255)

  void onBeforeTransmit() override {
    if (mesh::leds::enabled()) {
      neopixelWrite(P_LORA_TX_NEOPIXEL_LED, NEOPIXEL_BRIGHTNESS, NEOPIXEL_BRIGHTNESS, NEOPIXEL_BRIGHTNESS);   // turn TX neopixel on (White)
    }
  }
  void onAfterTransmit() override {
    neopixelWrite(P_LORA_TX_NEOPIXEL_LED, 0, 0, 0);   // turn TX neopixel off
  }
#endif

  bool supportsBatteryCalibration() const override {
#ifdef PIN_VBAT_READ
    return true;
#else
    return false;
#endif
  }

  uint16_t getBattMilliVolts() override {
    #ifdef PIN_VBAT_READ
    analogReadResolution(12);

    uint32_t raw = 0;
    for (int i = 0; i < 4; i++) {
      raw += analogReadMilliVolts(PIN_VBAT_READ);
    }
    raw = raw / 4;

    return calibrateBatteryMillivolts(2 * raw);
  #else
    return 0;  // not supported
  #endif
  }

  const char* getManufacturerName() const override {
    return "Generic ESP32";
  }

  void reboot() override {
    esp_restart();
  }

  bool startOTAUpdate(const char* id, char reply[], bool force_ap = false) override;
#if defined(LIGHTWEIGHT_WIFI_OTA) && (defined(ADMIN_PASSWORD) || defined(COMPANION_RADIO_FULL))
  bool getOTAIdentity(char reply[], size_t capacity) override;
#endif
  static bool rotateOTAAccessPoint(void* owner);
  bool stopOTAUpdate(char reply[]) override;
  bool isOTAUpdateRunning() const override { return ota_server != nullptr; }
  bool otaFromManifest(const char* manifest_base, const char* current_ver, bool dry_run, char reply[]) override;
  void otaCheck(uint8_t channel, const char* current_ver, char reply[]) override;
  // Heavy body (TLS + JSON + flash streaming). Runs in a dedicated large-stack task
  // spawned by otaFromManifest() - public only so that task entry point can call
  // it; not meant to be invoked directly.
  bool otaFromManifestImpl(const char* manifest_base, const char* current_ver, bool dry_run, char reply[]);

  bool isUsbDataConnected() override {
#if defined(ARDUINO_USB_CDC_ON_BOOT) && ARDUINO_USB_CDC_ON_BOOT
#if MESH_ESP32_USB_CONSOLE_COOPERATIVE
    // Role loops may never call sleep() while a CDC client is open. Keep the
    // native-host signal history current here too; host detection never calls us.
    (void)isUsbHostConnected();
#endif
    return (bool)Serial;
#else
    return false;
#endif
  }

  bool isUsbHostConnected() override {
    bool host_connected = false;
#if defined(ARDUINO_USB_CDC_ON_BOOT) && ARDUINO_USB_CDC_ON_BOOT
#if defined(ARDUINO_USB_MODE) && ARDUINO_USB_MODE
    host_connected = Serial.isPlugged();
#elif defined(CONFIG_TINYUSB_ENABLED) && CONFIG_TINYUSB_ENABLED
    host_connected = (bool)USB;
#else
    host_connected = (bool)Serial;
#endif
#endif
#if MESH_ESP32_USB_CONSOLE_COOPERATIVE
    usb_host_sleep_policy.observe(host_connected, millis());
#endif
    // The grace is a sleep policy, not proof that a USB host is still present.
    return host_connected;
  }

  void setInhibitSleep(bool inhibit) {
    inhibit_sleep = inhibit;
  }

  bool isUsbSleepHeld() {
    // Share the native host-loss grace with short Companion sleep slices.
    // Sample even when another inhibitor is active, preserving reconnects.
    const bool host_connected = isUsbHostConnected();
#if MESH_ESP32_USB_CONSOLE_COOPERATIVE
    return host_connected || usb_host_sleep_policy.shouldKeepAwake(
        millis(), MESH_ESP32_USB_HOST_LOSS_SLEEP_GRACE_MS);
#else
    return host_connected;
#endif
  }

  uint32_t getResetReason() const override {
    return esp_reset_reason();
  }

  // https://docs.espressif.com/projects/esp-idf/en/v4.4.7/esp32/api-reference/system/system.html
  const char* getResetReasonString(uint32_t reason) {
    switch (reason) {
      case ESP_RST_UNKNOWN:
        return "Unknown or first boot";
      case ESP_RST_POWERON:
        return "Power-on reset";
      case ESP_RST_EXT:
        return "External reset";
      case ESP_RST_SW:
        return "Software reset";
      case ESP_RST_PANIC:
        return "Panic / exception reset";
      case ESP_RST_INT_WDT:
        return "Interrupt watchdog reset";
      case ESP_RST_TASK_WDT:
        return "Task watchdog reset";
      case ESP_RST_WDT:
        return "Other watchdog reset";
      case ESP_RST_DEEPSLEEP:
        return "Wake from deep sleep";
      case ESP_RST_BROWNOUT:
        return "Brownout (low voltage)";
      case ESP_RST_SDIO:
        return "SDIO reset";
      default:
        static char buf[40];
        snprintf(buf, sizeof(buf), "Unknown reset reason (%d)", reason);
        return buf;
    }
  }
};

namespace mesh {
namespace esp32_clock {
extern uint32_t rtc_backup_time;
extern uint32_t rtc_backup_magic;
}  // namespace esp32_clock
}  // namespace mesh
#define RTC_BACKUP_MAGIC  0xAA55CC33
#define RTC_TIME_MIN      1772323200  // 1 Mar 2026

class ESP32RTCClock : public mesh::RTCClock {
public:
  ESP32RTCClock() { }
  void begin() {
    esp_reset_reason_t reason = esp_reset_reason();
    if (reason == ESP_RST_DEEPSLEEP) {
      return;  // ESP-IDF preserves system time across deep sleep
    }
    // All other resets (power-on, crash, WDT, brownout) lose system time.
    // Restore from RTC backup if valid, otherwise use hardcoded seed.
    struct timeval tv;
    if (mesh::esp32_clock::rtc_backup_magic == RTC_BACKUP_MAGIC
        && mesh::esp32_clock::rtc_backup_time > RTC_TIME_MIN) {
      tv.tv_sec = mesh::esp32_clock::rtc_backup_time;
    } else {
      tv.tv_sec = RTC_TIME_MIN;
    }
    tv.tv_usec = 0;
    settimeofday(&tv, NULL);
  }
  uint32_t getCurrentTime() override {
    time_t _now;
    time(&_now);
    return _now;
  }
  void setCurrentTime(uint32_t time) override {
    struct timeval tv;
    tv.tv_sec = time;
    tv.tv_usec = 0;
    settimeofday(&tv, NULL);
    mesh::esp32_clock::rtc_backup_time = time;
    mesh::esp32_clock::rtc_backup_magic = RTC_BACKUP_MAGIC;
  }
  void tick() override {
    time_t now;
    time(&now);
    if (now > RTC_TIME_MIN
        && (uint32_t)now != mesh::esp32_clock::rtc_backup_time) {
      mesh::esp32_clock::rtc_backup_time = (uint32_t)now;
      mesh::esp32_clock::rtc_backup_magic = RTC_BACKUP_MAGIC;
    }
  }
};

#endif
