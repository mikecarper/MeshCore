#include <helpers/UsbDataLock.h>
#include <helpers/RegulatorSettings.h>
#if defined(USE_LR2021)
#include <helpers/radiolib/LR2021CalibrationSettings.h>
#include <helpers/radiolib/LR2021SafeMode.h>
#endif
#include <helpers/LedSettings.h>
#include <helpers/ota/OtaRollback.h>
#include "SensorMesh.h"
#include <math.h>
#include <helpers/IdentityGeneration.h>
#include <helpers/ui/StartupScreen.h>
#include <helpers/ui/DisplayPowerSettings.h>
#if defined(HELTEC_V4_DISPLAY_UNIFIED) && HELTEC_V4_DISPLAY_UNIFIED && defined(DISPLAY_CLASS)
#include <helpers/ui/HeltecV4DisplaySettings.h>
#endif
#if defined(OLED_AUTO_DETECT) && OLED_AUTO_DETECT
#include <helpers/ui/OLEDControllerSettings.h>
#endif
#if defined(NRF52_PLATFORM)
  #include <helpers/nrf52/InternalPrimaryFsBoot.h>
  #include <helpers/nrf52/RamFallbackFileSystem.h>
#endif
#include <helpers/UsbLogging.h>
#include <helpers/UsbLoggingWatchdog.h>
#include <helpers/UsbLoggingClientActivity.h>
#include <helpers/HostKiss.h>
#include <helpers/MorseLoopPolicy.h>
#if defined(ESP32_PLATFORM)
#include <helpers/WirelessControl.h>
#endif
#if defined(ESP32_PLATFORM) && defined(MESH_ESP32_RX_QUIET_WINDOW) \
    && MESH_ESP32_RX_QUIET_WINDOW
#include <helpers/esp32/Esp32RxQuietWindow.h>
#endif
#include <helpers/PowerManagementUtils.h>
#include <helpers/IdlePollSettings.h>
#include <helpers/radiolib/SX1262TcxoSettings.h>
#include <helpers/ReceiveIdle.h>
#include <helpers/EmergencyPowerRuntime.h>
#if defined(NRF52_PLATFORM) && MESH_ENABLE_SENSOR_TRACKER
#include <utility/SoftwareTimer.h>
static SoftwareTimer tracker_wake_timer;
static void trackerWakeCallback(TimerHandle_t) { }

// SYSTEMON event sleep has no built-in deadline. Arm a real timer before
// leaving the loop; allocation/queue failure keeps polling instead of hanging.
static bool armTrackerSleepWake(uint32_t seconds) {
  if (seconds == 0 || seconds > 30) return false;
  if (!tracker_wake_timer.getHandle()) {
    tracker_wake_timer.begin(1000, trackerWakeCallback, nullptr, false);
  }
  const TimerHandle_t handle = tracker_wake_timer.getHandle();
  if (!handle) return false;
  const TickType_t requested_ticks = pdMS_TO_TICKS(seconds * 1000UL);
  if (requested_ticks == 0) return false;

  // Reposting an unchanged timer command wakes the higher-priority timer task
  // and leaves a scheduler event immediately before every CPU sleep attempt.
  // An existing earlier wake is sufficient; do not keep postponing it.
  bool wake_ready = false;
  taskENTER_CRITICAL();
  if (xTimerIsTimerActive(handle) != pdFALSE) {
    // The compound snapshot must not race the one-shot becoming dormant:
    // xTimerGetExpiryTime() is defined only while the timer is active.
    const TickType_t expiry = xTimerGetExpiryTime(handle);
    const TickType_t now = xTaskGetTickCount();
    const TickType_t remaining = static_cast<TickType_t>(expiry - now);
    wake_ready = remaining != 0 && remaining <= requested_ticks;
  }
  taskEXIT_CRITICAL();
  if (wake_ready) return true;

  // Dormant/expired timers need a fresh command even when the period matches.
  // A failed queue send cannot promise an earlier deadline; keep polling.
  return xTimerChangePeriod(handle, requested_ticks, 0) == pdPASS;
}
#endif

#if MESH_ENABLE_SENSOR_TRACKER && defined(MESH_TRACKER_CHECK_BUTTON)
#include <helpers/ui/MomentaryButton.h>
static MomentaryButton tracker_check_button(MESH_TRACKER_CHECK_BUTTON, 1500,
    MESH_TRACKER_CHECK_ACTIVE_LOW, MESH_TRACKER_CHECK_INTERNAL_PULL, false);
#endif

#if defined(ESP32_PLATFORM)
  #include <helpers/ESP32TrueRandom.h>
  #include <helpers/esp32/ProfileIdleSleep.h>
#endif

#ifdef DISPLAY_CLASS
  #include "UITask.h"
  static UITask ui_task(display);
  static bool display_ready = false;
#endif

class MyMesh : public SensorMesh {
public:
  MyMesh(mesh::MainBoard& board, mesh::Radio& radio, mesh::MillisecondClock& ms, mesh::RNG& rng, mesh::RTCClock& rtc, mesh::MeshTables& tables)
     : SensorMesh(board, radio, ms, rng, rtc, tables), 
       battery_data(12*24, 5*60)    // 24 hours worth of battery data, every 5 minutes
  {
  }

protected:
  /* ========================== custom logic here ========================== */
  Trigger low_batt, critical_batt;
  TimeSeriesData  battery_data;

  void onSensorDataRead() override {
    float batt_voltage = getVoltage(TELEM_CHANNEL_SELF);
    // Boards without battery measurement return zero; do not alarm on it.
    const bool battery_available = batt_voltage > 0.0f && isfinite(batt_voltage);

    battery_data.recordData(getRTCClock(), batt_voltage);   // record battery
    alertIf(battery_available && batt_voltage < 3.4f, critical_batt, HIGH_PRI_ALERT, "Battery is critical!");
    alertIf(battery_available && batt_voltage < 3.6f, low_batt, LOW_PRI_ALERT, "Battery is low");
  }

  int querySeriesData(uint32_t start_secs_ago, uint32_t end_secs_ago, MinMaxAvg dest[], int max_num) override {
    battery_data.calcMinMaxAvg(getRTCClock(), start_secs_ago, end_secs_ago, &dest[0], TELEM_CHANNEL_SELF, LPP_VOLTAGE);
    return 1;
  }

  bool handleCustomCommand(uint32_t sender_timestamp, char* command, char* reply) override {
#if defined(ESP32_PLATFORM)
    // Sensor images do not start WiFi/Bluetooth/ESP-NOW services, but retain
    // the same query/set command family with an explicit unavailable reply.
    if (mesh::wireless::handleNoServices(command, reply, 160)) return true;
#if defined(MESH_ESP32_RX_QUIET_WINDOW) && MESH_ESP32_RX_QUIET_WINDOW
    if (mesh::rxquiet::handleCommand(command, reply, 160)) return true;
#endif
#endif
    if (strcmp(command, "magic") == 0) {    // example 'custom' command handling
      strcpy(reply, "**Magic now done**");
      return true;   // handled
    }
    return false;  // not handled
  }
  /* ======================================================================= */
};

StdRNG fast_rng;
SimpleMeshTables tables;

MyMesh the_mesh(board, radio_driver, *new ArduinoMillis(), fast_rng, rtc_clock, tables);

SensorMesh& activeSensorMesh() {
  return the_mesh;
}

void halt() {
  while (1) ;
}

static char command[160];
static const unsigned long POWERSAVING_FIRST_SLEEP_SECS = 120;

void setup() {
  mesh::applyUsbDataLockAtBoot();
  mesh::prepareUsbLoggingPort();
  if (!mesh::usbDataLocked()) Serial.begin(115200);
#if MESH_USB_CONSOLE_COOPERATIVE
  mesh::beginUsbLoggingPort();
#endif
  board.begin();
#if MESH_ENABLE_SENSOR_TRACKER && defined(MESH_TRACKER_CHECK_BUTTON)
  // A button held for power-on must not also trigger a tracker check.
  tracker_check_button.resume();
#endif

#ifdef HAS_EXTERNAL_WATCHDOG
  external_watchdog.begin();
#endif

  FILESYSTEM* fs;
#if defined(NRF52_PLATFORM)
  bool volatile_primary_fs = false;
  mesh::storage::RamFallbackFileSystem* ram_primary_fs = nullptr;
  const auto primary_fs_boot =
      mesh::storage::beginInternalPrimaryFilesystemSafely(InternalFS);
  if (mesh::storage::internalPrimaryFilesystemReady(primary_fs_boot)) {
    fs = &InternalFS;
  } else {
    ram_primary_fs = mesh::storage::createRamFallbackFileSystem();
    if (ram_primary_fs == nullptr) {
      MESH_DEBUG_PRINTLN("InternalFS and RAM fallback initialization failed; rebooting");
      board.reboot();
      return;
    }
    fs = &ram_primary_fs->filesystem();
    volatile_primary_fs = true;
  }
  IdentityStore store(*fs, "");
#elif defined(STM32_PLATFORM)
  InternalFS.begin();
  fs = &InternalFS;
  IdentityStore store(InternalFS, "");
#elif defined(ESP32)
  SPIFFS.begin(true);
  fs = &SPIFFS;
  IdentityStore store(SPIFFS, "/identity");
#elif defined(RP2040_PLATFORM)
  LittleFS.begin();
  fs = &LittleFS;
  IdentityStore store(LittleFS, "/identity");
  store.begin();
#else
  #error "need to define filesystem"
#endif
  FILESYSTEM* regulator_prefs_fs = fs;
#if defined(NRF52_PLATFORM)
  if (volatile_primary_fs) regulator_prefs_fs = nullptr;
#endif
  mesh::leds::beginSettings(board, regulator_prefs_fs);
  mesh::power::beginIdlePollSettings(regulator_prefs_fs, mesh::power::infrastructureIdlePollMs,
      &the_mesh.getNodePrefs()->powersaving_enabled, mesh::power::maxInfrastructurePollMs);
#if MESH_SX1262_TCXO
  mesh::tcxo::beginSettings(regulator_prefs_fs);
#endif
  if (!mesh::power::beginRegulatorSettings(board, radio_driver, regulator_prefs_fs)) {
    MESH_DEBUG_PRINTLN("Regulator selection could not be applied");
  }
  mesh::RadioProfileCLI::configureBootTuning(regulator_prefs_fs, radio_driver);
#if defined(USE_LR2021)
  mesh::lr2021::loadLR2021CalibrationSettings(regulator_prefs_fs, radio_driver);
#if defined(MESH_W12_PRAM_EXPERIMENT) && MESH_W12_PRAM_EXPERIMENT
  mesh::lr2021::loadSafeModeSettings(regulator_prefs_fs);
#endif
#endif
#ifdef DISPLAY_CLASS
  mesh::ui::loadDisplayPowerSettings(fs, false);
#if defined(HELTEC_V4_DISPLAY_UNIFIED) && HELTEC_V4_DISPLAY_UNIFIED
  mesh::ui::loadHeltecV4DisplaySettings(regulator_prefs_fs, display);
#endif
#if defined(OLED_AUTO_DETECT) && OLED_AUTO_DETECT
  mesh::ui::loadOLEDControllerSettings(regulator_prefs_fs);
#endif
  mesh::ui::StartupScreen startup_screen;
  display_ready = display.begin();
  if (display_ready) {
    startup_screen.begin(&display,
        board.isExternalPowered() || board.isUsbHostConnected());
  }
#endif

  // Let serial settle after the display is already showing startup.
  delay(1000);

#if defined(MESH_DEBUG) && defined(NRF52_PLATFORM)
  // Allow the USB console to settle before printing boot diagnostics.
  delay(5000);
#endif

  int radioinit_attempts = 0;
  while (!radio_init()) {
    ++radioinit_attempts;
    MESH_DEBUG_PRINTLN("Radio init failed! (attempt %d)", radioinit_attempts);
    if (radioinit_attempts >= 3) {
      MESH_DEBUG_PRINTLN("Radio init failed 3x - rebooting");
      board.reboot();
    }
    delay(500);
  }

  fast_rng.begin(radio_driver.getRngSeed());

#if defined(NRF52_PLATFORM)
  IdentityLoadResult identity_load = volatile_primary_fs
      ? store.loadResult("_main", the_mesh.self_id)
      : mesh::storage::loadIdentityWithPrimaryRecovery(
            InternalFS,
            [&store]() { return store.loadResult("_main", the_mesh.self_id); });
  if (identity_load == IdentityLoadResult::Unreadable) {
    ram_primary_fs = mesh::storage::createRamFallbackFileSystem();
    if (ram_primary_fs != nullptr) {
      fs = &ram_primary_fs->filesystem();
      store.useFileSystem(*fs);
      volatile_primary_fs = true;
      identity_load = IdentityLoadResult::Missing;
    }
  }
#else
  const IdentityLoadResult identity_load =
      store.loadResult("_main", the_mesh.self_id);
#endif
  const bool needs_identity = identity_load == IdentityLoadResult::Missing
      || (identity_load == IdentityLoadResult::Loaded
          && mesh::hasReservedIdentityPrefix(the_mesh.self_id));
  bool identity_ready = identity_load != IdentityLoadResult::Unreadable;
  if (needs_identity) {
#ifdef DISPLAY_CLASS
    startup_screen.generatingKey();
    mesh::ScopedIdentityGenerationProgress progress(
        mesh::ui::StartupScreen::progress, &startup_screen);
#endif
    MESH_DEBUG_PRINTLN("Generating new keypair");
    identity_ready = mesh::generateUsableLocalIdentity(the_mesh.self_id, radio_new_identity);
#ifdef DISPLAY_CLASS
    if (identity_ready) startup_screen.savingIdentity();
    else startup_screen.starting();
#endif
    if (identity_ready) identity_ready = store.saveWithRetry("_main", the_mesh.self_id);
#ifdef DISPLAY_CLASS
    startup_screen.starting();
#endif
  }

#if defined(ESP32_PLATFORM)
  mesh::discardESP32TrueRandom();
#endif
  if (!identity_ready) {
    MESH_DEBUG_PRINTLN("Identity generation or persistence failed after retries; rebooting");
    board.reboot();
    return;
  }

  Stream& console = mesh::usbConsolePort();
  console.print("Sensor ID: ");
  mesh::Utils::printHex(console, the_mesh.self_id.pub_key, PUB_KEY_SIZE);
  console.println();

  command[0] = 0;

  sensors.begin();

#if defined(NRF52_PLATFORM)
  the_mesh.setTrackerStorageAvailable(!volatile_primary_fs);
#endif
  the_mesh.begin(fs);

#if defined(NRF52_PLATFORM)
  mesh::loadUsbLoggingWatchdog(fs, !volatile_primary_fs,
      []() -> uint32_t { return rtc_clock.getCurrentTime(); });
#else
  mesh::loadUsbLoggingWatchdog(fs, true,
      []() -> uint32_t { return rtc_clock.getCurrentTime(); });
#endif

#if defined(NRF52_PLATFORM)
  if (volatile_primary_fs) {
    strncpy(the_mesh.getNodePrefs()->node_name,
            mesh::storage::BAD_FILESYSTEM_NODE_NAME,
            sizeof(the_mesh.getNodePrefs()->node_name));
    the_mesh.getNodePrefs()->node_name[
        sizeof(the_mesh.getNodePrefs()->node_name) - 1] = 0;
  }
#endif

#ifdef DISPLAY_CLASS
#if defined(NRF52_PLATFORM)
  mesh::ui::displayPowerPrefs().first_install_boot =
      identity_load == IdentityLoadResult::Missing && !volatile_primary_fs;
#else
  mesh::ui::displayPowerPrefs().first_install_boot =
      identity_load == IdentityLoadResult::Missing;
#endif
#if defined(HELTEC_V4_DISPLAY_UNIFIED) && HELTEC_V4_DISPLAY_UNIFIED
  // Initialize the UI dependency even when auto detection found no screen.
  // A later saved display.type change can enable it without restarting.
  display_ready = true;
#endif
  if (display_ready) {
    ui_task.begin(the_mesh.getNodePrefs(), FIRMWARE_BUILD_DATE, FIRMWARE_VERSION);
  }
#endif

  // send out initial zero hop Advertisement to the mesh
#if ENABLE_ADVERT_ON_BOOT == 1
  the_mesh.sendSelfAdvertisement(16000, false);
#endif

  board.onBootComplete();
#if defined(ESP32_PLATFORM) && defined(MESH_ESP32_RX_QUIET_WINDOW) \
    && MESH_ESP32_RX_QUIET_WINDOW
  mesh::rxquiet::begin();
#endif
}

static bool usbLoggingRecoverySafe(void*) {
#if MESH_ENABLE_HOST_KISS
  if (mesh::hostkiss::usbActive()) return false;
#endif
  if (board.isOTAUpdateRunning() || board.isRadioTestActive()
      || radio_driver.isWatchdogObserving() || radio_driver.isCalibratingNoiseFloor()
      || !the_mesh.canRecoverUsbLogging()) return false;
  const auto usb = mesh::usbLoggingStatus();
  return !usb.reader_connected || usb.stalled || !command[0];
}

void loop() {
#if defined(ESP32_PLATFORM)
  board.observeUartConsoleInput();
#endif
#if defined(ESP32_PLATFORM) && defined(MESH_ESP32_RX_QUIET_WINDOW) \
    && MESH_ESP32_RX_QUIET_WINDOW
  mesh::rxquiet::SleepUntil sleep_rx = nullptr;
#if defined(HELTEC_LORA_V4)
  sleep_rx = [](uint32_t deadline_us) {
    return the_mesh.getNodePrefs()->powersaving_enabled
        && the_mesh.millisHasNowPassed(POWERSAVING_FIRST_SLEEP_SECS * 1000UL)
        && !mesh::isUsbLoggingWatchdogArmed() && board.sleepUntilMicroseconds(deadline_us);
  };
#endif
  const auto quiet_block = mesh::rxquiet::runtimeBlock(false,
      mesh::morseTimingActive(&radio_driver), board.isOTAUpdateRunning(), board.isRadioTestActive());
  if (mesh::rxquiet::service(radio_driver, quiet_block, sleep_rx)) return;
#endif
#if MESH_WARM_RX_REFRESH
  // Service the short radio lease before board, sensor, UI or transport work.
  if (radio_driver.serviceAGCMaintenanceFastLane()) return;
#endif
#if defined(NRF52_PLATFORM)
  board.prepareSleepCycle();
#endif
  mesh::serviceUsbLoggingPort();
#if defined(NRF52_PLATFORM)
  board.feedWatchdog(the_mesh.getNodePrefs()->system_watchdog_enabled != 0);
#endif
  bool usb_ready = true;
#if MESH_USB_CONSOLE_COOPERATIVE
  mesh::serviceUsbLoggingPort();
  if (mesh::takeUsbTerminalSessionReset()) {
#if MESH_ENABLE_HOST_KISS
    mesh::hostkiss::resetUsbSession();
#endif
    command[0] = 0;
  }
#endif
#if MESH_ENABLE_HOST_KISS
  if (mesh::hostkiss::serviceUsb()) {
    command[0] = 0;
    usb_ready = false;
  }
#endif
#if MESH_USB_CONSOLE_COOPERATIVE
  if (usb_ready) mesh::serviceUsbTerminalPort();
  usb_ready = usb_ready && mesh::tryCompleteUsbTerminalSessionReset()
      && mesh::canAcceptUsbConsoleCommand();
#endif
  Stream& console = mesh::usbConsolePort();
  int len = strlen(command);
  // `command` must stay NUL-terminated within its bounds. If it ever isn't,
  // strlen() above can return >= sizeof(command) and the loop below would then
  // index past the buffer, so clamp defensively.
  if (len >= (int)sizeof(command)) {
    command[0] = 0;
    len = 0;
  }
  while (usb_ready && console.available() && len < sizeof(command)-1) {
#if MESH_ENABLE_HOST_KISS
    // Bytes may arrive after the loop-top KISS poll. Preserve its first FEND.
    if (mesh::hostkiss::usbInputReserved(console.peek())) break;
#endif
    char c = console.read();
    if (c != '\n') {
      command[len++] = c;
      command[len] = 0;
    }
    console.print(c);
  }
  if (len == sizeof(command)-1) {  // buffer full: treat as a completed line
    command[sizeof(command)-2] = '\r';  // place end-of-line marker inside the buffer
    command[sizeof(command)-1] = 0;     // keep the buffer NUL-terminated
  }

  if (len > 0 && command[len - 1] == '\r') {  // received complete line
    command[len - 1] = 0;  // replace newline with C string null terminator
    char reply[160];
    reply[0] = 0;
    if (len < static_cast<int>(sizeof(command) - 1)
        && strlen(command) == static_cast<size_t>(len - 1)) {
      mesh::noteUsbConsoleCommand(command);
      mesh::noteUsbLoggingStatsCommand(command);
    }
    the_mesh.handleCommand(0, command, reply);  // NOTE: there is no sender_timestamp via serial!
    if (reply[0]) {
      console.print("  -> ");
      console.println(reply);
    }

    command[0] = 0;  // reset command buffer
  }

  mesh::power::serviceRegulatorSettings();
  board.loop();   // let the board feed its watchdog, run periodic housekeeping

#if MESH_ENABLE_EMERGENCY_POWER
  static mesh::power::EmergencyPowerRuntime emergency_power;
#if defined(ESP32_PLATFORM)
  board.servicePowerTestControls();
#endif
  rtc_clock.tick();
#ifdef HAS_EXTERNAL_WATCHDOG
  external_watchdog.loop();
#endif
  if (emergency_power.service(the_mesh, radio_driver, board,
          the_mesh.getPowerCLI(), command[0], the_mesh.emergencyPowerBusy())) return;
#elif defined(ESP32_PLATFORM)
  mesh::esp32::voltage::service(command[0] != 0);
#endif
#if MESH_ENABLE_SENSOR_TRACKER && defined(MESH_TRACKER_CHECK_BUTTON)
  if (tracker_check_button.check() == BUTTON_EVENT_LONG_PRESS)
    the_mesh.requestTrackerCheck();
#endif
  radio_driver.setNoiseFloorPowerSaving(the_mesh.getNodePrefs()->powersaving_enabled != 0);
  the_mesh.loop();
  mesh::ota::ota_nrf52_confirm_trial();
#if MESH_WARM_RX_REFRESH
  // The Dispatcher may have admitted a new lease in this pass.
  if (radio_driver.serviceAGCMaintenanceFastLane()) return;
#endif
  const bool morse_timing = mesh::morseTimingActive(&radio_driver);
#if defined(USE_LR2021)
  if (!morse_timing) mesh::lr2021::loopLR2021CalibrationSettings(radio_driver);
#endif
  if (!morse_timing) sensors.loop();
#ifdef DISPLAY_CLASS
#if defined(HELTEC_V4_DISPLAY_UNIFIED) && HELTEC_V4_DISPLAY_UNIFIED
  if (display.selectedType() != mesh::ui::HeltecV4DisplayType::None) ui_task.loop();
#else
  if (display_ready) ui_task.loop();
#endif
#endif
  rtc_clock.tick();
  if (mesh::serviceUsbLoggingWatchdog(usbLoggingRecoverySafe)) board.reboot();
#if MESH_USB_CONSOLE_COOPERATIVE
#if MESH_ENABLE_HOST_KISS
  if (!mesh::hostkiss::usbActive())
#endif
  mesh::serviceUsbTerminalPort();
#endif
#ifdef HAS_EXTERNAL_WATCHDOG
  external_watchdog.loop();
#endif
#if defined(NRF52_PLATFORM)
  if ((the_mesh.getNodePrefs()->powersaving_enabled || the_mesh.isTrackerModeEnabled())
      && the_mesh.isDualRadioActive() && !morse_timing) board.prepareProfileIdleCycle();
#endif

#if defined(ESP32_PLATFORM)
#if !MESH_ENABLE_EMERGENCY_POWER
  board.servicePowerTestControls();
#endif
  mesh::esp32::serviceCpuFrequencyPolicy(board, the_mesh.getNodePrefs()->cpu_freq_mhz,
      the_mesh.getNodePrefs()->powersaving_enabled, millis(), false, the_mesh.isDualRadioActive());
#endif
  const auto sleep_guard = [](bool allowed, mesh::powerdiag::Reason reason) {
    if (!allowed && mesh::powerdiag::enabled())
      mesh::powerdiag::decision(mesh::powerdiag::mask(reason), millis());
    return allowed;
  };
  bool can_power_save = sleep_guard(the_mesh.getNodePrefs()->powersaving_enabled
                        || the_mesh.isTrackerModeEnabled(), mesh::powerdiag::Reason::PolicyOff)
      && sleep_guard(!morse_timing, mesh::powerdiag::Reason::Morse)
      && sleep_guard(!board.isUsbDataConnected(), mesh::powerdiag::Reason::UsbSession)
      && sleep_guard(!mesh::isUsbLoggingWatchdogArmed(), mesh::powerdiag::Reason::UsbRecovery);
#if MESH_ENABLE_HOST_KISS
  can_power_save = can_power_save
      && sleep_guard(!mesh::hostkiss::usbActive(), mesh::powerdiag::Reason::UsbSession);
#endif
#if defined(MOMENTARY_BUTTON_WAKE_FROM_SLEEP) \
    && MOMENTARY_BUTTON_WAKE_FROM_SLEEP \
    && defined(PIN_USER_BTN) && defined(DISPLAY_CLASS)
  can_power_save = can_power_save && sleep_guard(!user_btn.needsPolling(), mesh::powerdiag::Reason::Button);
#endif
#if MESH_ENABLE_SENSOR_TRACKER && defined(MESH_TRACKER_CHECK_BUTTON)
  can_power_save = can_power_save
      && sleep_guard(!tracker_check_button.needsPolling(), mesh::powerdiag::Reason::Button);
#endif
  if (can_power_save) {
#if defined(ESP32_PLATFORM)
    const uint32_t sleep_budget_started_us = static_cast<uint32_t>(esp_timer_get_time());
#elif defined(NRF52_PLATFORM) || defined(RP2040_PLATFORM)
    const uint32_t sleep_budget_started_ms = millis();
#endif
    const bool tracker_mode = the_mesh.isTrackerModeEnabled();
    uint32_t sleep_ms = the_mesh.getPowerSaveSleepMilliseconds(
        tracker_mode ? 30000 : mesh::power::idlePollMillis());
    sleep_ms = mesh::power::batteryCutoffSamples().sleepBudget(millis(), sleep_ms);
    uint32_t noise_floor_delay_ms = 0;
    const bool noise_floor_wait = the_mesh.getNextNoiseFloorWakeDelay(noise_floor_delay_ms);
    if (noise_floor_wait && noise_floor_delay_ms < sleep_ms) sleep_ms = noise_floor_delay_ms;
    if (noise_floor_wait && noise_floor_delay_ms == 0) {
      if (mesh::powerdiag::enabled())
        mesh::powerdiag::decision(mesh::powerdiag::mask(mesh::powerdiag::Reason::Calibration), millis());
      sleep_ms = 0;
    }
#ifdef HAS_EXTERNAL_WATCHDOG
    if (sleep_ms > 0) external_watchdog.feed();
#endif
#if defined(NRF52_PLATFORM)
    if (sleep_ms > 0 && the_mesh.canIdleDualRadio()) {
#if MESH_ENABLE_SENSOR_TRACKER
      if (!tracker_mode || armTrackerSleepWake(mesh::power::powerSaveSleepSeconds(sleep_ms))) {
        // Timer setup can schedule another task or consume the scan guard.
        if (the_mesh.canIdleDualRadio()) {
          if (mesh::powerdiag::enabled()) mesh::powerdiag::decision(0, millis());
          mesh::power::waitForReceiveIdle(board, radio_driver, sleep_budget_started_ms,
              sleep_ms, noise_floor_wait, !tracker_mode && !the_mesh.isDualRadioActive());
        }
      }
      else {
        if (mesh::powerdiag::enabled())
          mesh::powerdiag::boardVeto(mesh::powerdiag::Reason::NoWake, millis());
        delay(1);
      }
#else
      if (mesh::powerdiag::enabled()) mesh::powerdiag::decision(0, millis());
      mesh::power::waitForReceiveIdle(board, radio_driver, sleep_budget_started_ms,
          sleep_ms, noise_floor_wait, !the_mesh.isDualRadioActive());
#endif
    }
#else
    if (sleep_ms > 0
        && the_mesh.millisHasNowPassed(
            POWERSAVING_FIRST_SLEEP_SECS * 1000UL)) {
      if (mesh::powerdiag::enabled()) mesh::powerdiag::decision(0, millis());
#if defined(ESP32_PLATFORM)
      if (the_mesh.isDualRadioActive()) {
        if (!mesh::esp32::tryProfileIdleSleep(the_mesh, board, sleep_budget_started_us, sleep_ms)
            && mesh::powerdiag::enabled())
          mesh::powerdiag::decision(mesh::powerdiag::mask(mesh::powerdiag::Reason::DualRadio), millis());
      } else
#endif
#if defined(RP2040_PLATFORM)
      mesh::power::waitForReceiveIdle(board, radio_driver, sleep_budget_started_ms,
          sleep_ms, noise_floor_wait, !tracker_mode && !the_mesh.isDualRadioActive());
#else
      board.sleepMilliseconds(sleep_ms);
#endif
    } else if (sleep_ms > 0 && mesh::powerdiag::enabled()) {
      mesh::powerdiag::decision(mesh::powerdiag::mask(mesh::powerdiag::Reason::Startup), millis());
    }
#endif
  }
#if defined(ESP32_PLATFORM)
  if (!morse_timing && !can_power_save && !the_mesh.isDualRadioActive()
      && (the_mesh.getNodePrefs()->powersaving_enabled
                         || the_mesh.isTrackerModeEnabled())) {
    // Live radio2 needs the scanner's zero-delay polling cadence.
    delay(1); // Keep USB and the button wake interval serviced while idle.
  }
#endif
  if (the_mesh.getNodePrefs()->reboot_interval > 0 &&
      the_mesh.millisHasNowPassed(the_mesh.getNodePrefs()->reboot_interval * 3600000UL)) {
    board.reboot();
  }
}
