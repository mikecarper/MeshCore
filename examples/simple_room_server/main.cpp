#include <helpers/UsbDataLock.h>
#include <helpers/RegulatorSettings.h>
#if defined(USE_LR2021)
#include <helpers/radiolib/LR2021CalibrationSettings.h>
#include <helpers/radiolib/LR2021SafeMode.h>
#endif
#include <helpers/sensors/SolarXiaoPower.h>
#include <helpers/LedSettings.h>
#include <Arduino.h>   // needed for PlatformIO
#if defined(ESP32_PLATFORM)
#include <helpers/RadioDirectionSettings.h>
#endif
#include <Mesh.h>
#include <helpers/IdentityGeneration.h>
#include <helpers/ui/StartupScreen.h>
#include <helpers/ui/DisplayPowerSettings.h>
#if defined(HELTEC_V4_DISPLAY_UNIFIED) && HELTEC_V4_DISPLAY_UNIFIED && defined(DISPLAY_CLASS)
#include <helpers/ui/HeltecV4DisplaySettings.h>
#endif
#if defined(OLED_AUTO_DETECT) && OLED_AUTO_DETECT
#include <helpers/ui/OLEDControllerSettings.h>
#endif
#include <helpers/UsbLoggingWatchdog.h>
#include <helpers/UsbLoggingClientActivity.h>
#include <helpers/HostKiss.h>
#include <helpers/CrashReport.h>
#include <helpers/MorseLoopPolicy.h>
#if defined(ESP32_PLATFORM) && defined(MESH_ESP32_RX_QUIET_WINDOW) \
    && MESH_ESP32_RX_QUIET_WINDOW
#include <helpers/esp32/Esp32RxQuietWindow.h>
#endif
#include <helpers/PowerManagementUtils.h>
#include <helpers/IdlePollSettings.h>
#include <helpers/radiolib/SX1262TcxoSettings.h>
#include <helpers/ReceiveIdle.h>
#include <helpers/EmergencyPowerRuntime.h>
#if MESH_PACKET_LOGGING
  #include <helpers/SerialPacketLog.h>
#endif

#include "MyMesh.h"
#include <helpers/ota/OtaRollback.h>
#if defined(OTA_BOOTLOADER_MIGRATION)
#include <helpers/ota/BootloaderMigration.h>
#endif

#if defined(ESP32_PLATFORM)
  #include <helpers/ESP32TrueRandom.h>
  #include <helpers/esp32/ProfileIdleSleep.h>
  #include <helpers/esp32/BootFileSystem.h>
#endif
#if defined(NRF52_PLATFORM)
  #include <helpers/nrf52/InternalPrimaryFsBoot.h>
  #include <helpers/nrf52/RamFallbackFileSystem.h>
#endif

#if defined(RAK4631_ROOM_OPTIONAL_ETHERNET) && (!defined(RAK_4631) || !defined(ETHERNET_ENABLED) || !defined(OTA_RAK15002_SD_STORE))
  #error "Optional Room Ethernet requires RAK4631 and guarded SD/Ethernet bus ownership"
#endif
#ifdef ETHERNET_ENABLED
  #define ETHERNET_CLI_BANNER "MeshCore Room Server CLI"
  #include <helpers/nrf52/EthernetCLI.h>
#if defined(OTA_RAK15002_SD_STORE)
  #include <helpers/nrf52/EthernetModeSettings.h>
  static mesh::nrf52::EthernetModeSettings ethernet_mode_settings;
#endif
#endif

#ifdef DISPLAY_CLASS
  #if defined(HELTEC_MESH_POCKET_V2)
    #include <MeshPocketServerUi.h>
  #else
    #include "UITask.h"
  #endif
  #if defined(DISPLAY_TOUCH_TOGGLE) || defined(HELTEC_MESH_POCKET_V2)
  static UITask ui_task(board, display);
  #else
  static UITask ui_task(display);
  #endif
  static bool display_ready = false;
#endif

StdRNG fast_rng;
SimpleMeshTables tables;
MyMesh the_mesh(board, radio_driver, *new ArduinoMillis(), fast_rng, rtc_clock, tables);
#include "../InfrastructureWireless.h"

#if defined(ETHERNET_ENABLED) && defined(OTA_RAK15002_SD_STORE)
#include <helpers/ota/OtaContext.h>
// The RAK15002 and RAK13800 occupy the same IO-slot chip select. Ethernet is
// opt-in, and only the mesh thread may release cached sources/staging owners
// and reserve the bus before its asynchronous DHCP worker starts.
static bool prepareSdEthernet(void*, char* error, size_t capacity) {
  auto* context = mesh::ota::ota_context_if_active();
  if (!context) {
    snprintf(error, capacity, "Error: OTA storage is not ready");
    return false;
  }
  if (mesh::ota::ota_rak15002_sd_card_present()) {
    snprintf(error, capacity, "Error: RAK15002 SD card fitted; Ethernet shares its IO slot");
    return false;
  }
  if (!context->prepareRakSdForEthernet() ||
      !mesh::ota::rak4631_try_acquire_spi(mesh::ota::RakSharedSpiOwner::Ethernet)) {
    snprintf(error, capacity, "Error: Ethernet bus is locked by OTA activity or storage");
    return false;
  }
#ifdef RAK4631_ROOM_OPTIONAL_ETHERNET
  sensors.setRoomEthernetPower(true);
#endif
  return true;
}

static bool canReleaseSdEthernet(void*) {
  auto* context = mesh::ota::ota_context_if_active();
  return context && context->canReleaseRakSdForEthernet();
}

static bool releaseSdEthernet(void*) {
  auto* context = mesh::ota::ota_context_if_active();
  if (!context || !context->releasedRakSdEthernet()) return false;
#ifdef RAK4631_ROOM_OPTIONAL_ETHERNET
  // The worker is stopped and its pads are idle. Keep the supply on if
  // the GPS, external NOR or the user's shared mode still requires it.
  sensors.setRoomEthernetPower(false);
#endif
  mesh::ota::rak4631_release_spi(mesh::ota::RakSharedSpiOwner::Ethernet);
  return true;
}
#endif

void halt() {
  while (1) ;
}

static char command[MAX_POST_TEXT_LEN+1];
#ifdef ETHERNET_ENABLED
static char ethernet_command[MAX_POST_TEXT_LEN+1];
#endif

// For power saving
unsigned long POWERSAVING_FIRSTSLEEP_SECS = 120; // The first sleep (if enabled) from boot

void setup() {
  mesh::applyUsbDataLockAtBoot();
#ifdef MESH_INFRASTRUCTURE_WIRELESS_POLICY
  mesh::wireless::control().begin(infrastructure_wireless);
#endif
  mesh::prepareUsbLoggingPort();
  if (!mesh::usbDataLocked()) Serial.begin(115200);
#if MESH_USB_CONSOLE_COOPERATIVE
  mesh::beginUsbLoggingPort();
#endif
#if MESH_PACKET_LOGGING
  mesh::serialLogBegin();
#endif
  board.begin();
  CrashReport::captureAtBoot();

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
#elif defined(RP2040_PLATFORM)
  LittleFS.begin();
  fs = &LittleFS;
  IdentityStore store(LittleFS, "/identity");
  store.begin();
#elif defined(ESP32)
  SPIFFS.begin(true);
  fs = &SPIFFS;
  IdentityStore store(SPIFFS, "/identity");
#else
  #error "need to define filesystem"
#endif
#if defined(ESP32_PLATFORM)
  mesh::radioDirection::loadDirectionSettings(fs);
#endif
  FILESYSTEM* regulator_prefs_fs = fs;
#if defined(NRF52_PLATFORM)
  if (volatile_primary_fs) regulator_prefs_fs = nullptr;
#endif
#if defined(MESH_SOLARXIAO_POWER) && MESH_SOLARXIAO_POWER
  // Apply the charge cutoff as soon as I2C and saved policy are available.
  mesh::solar::beginSettings(board, regulator_prefs_fs, MESH_ENABLE_TELEMETRY_HISTORY);
  mesh::solar::service();
#endif
#ifdef MESH_INFRASTRUCTURE_WIRELESS_POLICY
  mesh::wireless::loadBootPolicy(regulator_prefs_fs,
#if defined(MESH_PRIMARY_ESPNOW) && MESH_PRIMARY_ESPNOW
      true
#else
      false
#endif
  );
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

#if defined(ESP32_PLATFORM)
  // Identity writes have finished; this FS view remains alive after setup.
  static mesh::Esp32BootFileSystem boot_fs(*fs);
  fs = &boot_fs;
  boot_fs.beginInventory();
#endif

  Stream& console = mesh::usbConsolePort();
  console.print("Room ID: ");
  mesh::Utils::printHex(console, the_mesh.self_id.pub_key, PUB_KEY_SIZE); console.println();

  command[0] = 0;
#ifdef ETHERNET_ENABLED
  ethernet_command[0] = 0;
#endif

  sensors.begin();

  the_mesh.begin(fs);
#if defined(OTA_BOOTLOADER_MIGRATION)
  mesh::ota::bootloader_migration_begin(volatile_primary_fs ? nullptr : fs);
#endif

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
#ifdef WITH_MQTT_BRIDGE
    ui_task.setObserverPrefs(the_mesh.getObserverPrefs());
#endif
#ifdef DISPLAY_ACTIVITY_DASHBOARD
    ui_task.setActivityWindow(the_mesh.getActivityWindow());
#endif
    ui_task.begin(the_mesh.getNodePrefs(), FIRMWARE_BUILD_DATE, FIRMWARE_VERSION);
  }
#endif

#ifdef ETHERNET_ENABLED
#if defined(OTA_RAK15002_SD_STORE)
  EthernetCliHooks hooks;
  ethernet_mode_settings.begin(volatile_primary_fs ? nullptr : fs);
  hooks.save = [](void*, bool enabled) { return ethernet_mode_settings.setEnabled(enabled); };
  hooks.prepare = prepareSdEthernet;
  hooks.can_release = canReleaseSdEthernet;
  hooks.released = releaseSdEthernet;
  hooks.storage_conflict = [](void*) { return mesh::ota::ota_rak15002_sd_card_present(); };
  ethernet_configure(hooks, ethernet_mode_settings.enabled());
#endif
  ethernet_start_task();
#endif

  // send out initial zero hop Advertisement to the mesh
#if ENABLE_ADVERT_ON_BOOT == 1
  the_mesh.sendSelfAdvertisement(16000, false);
#endif

#if defined(ESP32_PLATFORM)
  mesh::endEsp32BootFileInventory();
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
  return !usb.reader_connected || usb.stalled
      || (!command[0]
#if MESH_USB_CONSOLE_COOPERATIVE
          && !the_mesh.hasPendingSerialOutput()
#endif
      );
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
        && the_mesh.millisHasNowPassed(POWERSAVING_FIRSTSLEEP_SECS * 1000)
        && !mesh::isUsbLoggingWatchdogArmed() && board.sleepUntilMicroseconds(deadline_us);
  };
#endif
  const auto quiet_block = mesh::rxquiet::runtimeBlock(
      mesh::wireless::control().enabled() || mesh::wireless::control().pending(),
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
  mesh::wireless::control().service(millis());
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
    the_mesh.cancelPendingSerialOutput();
  }
#endif
#if MESH_ENABLE_HOST_KISS
  if (mesh::hostkiss::serviceUsb()) {
    command[0] = 0;
#if MESH_USB_CONSOLE_COOPERATIVE
    the_mesh.cancelPendingSerialOutput();
#endif
    usb_ready = false;
  }
#endif
#if MESH_USB_CONSOLE_COOPERATIVE
  if (usb_ready) mesh::serviceUsbTerminalPort();
  usb_ready = usb_ready && mesh::tryCompleteUsbTerminalSessionReset();
  usb_ready = usb_ready && !the_mesh.hasPendingSerialOutput()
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
#ifdef ETHERNET_ENABLED
    if (!ethernet_handle_command(command, reply)) {
      the_mesh.handleUsbCommand(command, reply);
    }
#else
    the_mesh.handleUsbCommand(command, reply);
#endif
    if (reply[0]) {
      console.printf("  -> %s\r\n", reply);
    }

    command[0] = 0;  // reset command buffer
  }

#ifdef ETHERNET_ENABLED
  ethernet_loop_maintain();
#if defined(OTA_RAK15002_SD_STORE)
  if (ethernet_take_session_reset() || !ethernet_get_enabled()) {
#else
  if (ethernet_take_session_reset() || !ethernet_client.connected()) {
#endif
    the_mesh.cancelLocalOutput(ethernet_client);
    ethernet_command[0] = 0;
  }
  if (!the_mesh.hasPendingLocalOutput() && ethernet_read_line(ethernet_command, sizeof(ethernet_command))) {
    char reply[160];
    reply[0] = 0;
    if (!ethernet_handle_command(ethernet_command, reply)) {
      the_mesh.handleLocalCommand(ethernet_command, reply, ethernet_client);
    }
    ethernet_send_reply(reply);
    ethernet_command[0] = 0;
  }
#endif

  mesh::power::serviceRegulatorSettings();
#if defined(MESH_SOLARXIAO_POWER) && MESH_SOLARXIAO_POWER
  mesh::solar::service();
#endif
  board.loop();

#if MESH_ENABLE_EMERGENCY_POWER
  static mesh::power::EmergencyPowerRuntime emergency_power;
#if defined(ESP32_PLATFORM)
  board.servicePowerTestControls();
#endif
  rtc_clock.tick();
#ifdef HAS_EXTERNAL_WATCHDOG
  external_watchdog.loop();
#endif
  bool emergency_busy = command[0];
#if MESH_USB_CONSOLE_COOPERATIVE
  emergency_busy = emergency_busy || the_mesh.hasPendingSerialOutput();
#endif
  if (emergency_power.service(the_mesh, radio_driver, board,
          the_mesh.getPowerCLI(), emergency_busy, the_mesh.emergencyPowerBusy())) {
    // The radio stays asleep; reuse the existing CPU maintenance wake.
    if (the_mesh.getPowerCLI().emergencyActive()) the_mesh.sampleEmergencyTelemetry();
    return;
  }
#elif defined(ESP32_PLATFORM)
  mesh::esp32::voltage::service(command[0] != 0);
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
#ifdef TBEAM_1W
  board.updateFanControl();
#endif
#ifdef HAS_EXTERNAL_WATCHDOG
  external_watchdog.loop();
#endif
#if defined(NRF52_PLATFORM)
  if (the_mesh.getNodePrefs()->powersaving_enabled && the_mesh.isDualRadioActive()
      && !morse_timing) board.prepareProfileIdleCycle();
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
  bool can_power_save = sleep_guard(the_mesh.getNodePrefs()->powersaving_enabled,
                                    mesh::powerdiag::Reason::PolicyOff)
      && sleep_guard(!morse_timing, mesh::powerdiag::Reason::Morse)
      && sleep_guard(!board.isUsbDataConnected(), mesh::powerdiag::Reason::UsbSession)
      && sleep_guard(!mesh::isUsbLoggingWatchdogArmed(), mesh::powerdiag::Reason::UsbRecovery)
      && sleep_guard(!mesh::wireless::control().pending(), mesh::powerdiag::Reason::Wireless);
#if MESH_ENABLE_HOST_KISS
  can_power_save = can_power_save
      && sleep_guard(!mesh::hostkiss::usbActive(), mesh::powerdiag::Reason::UsbSession);
#endif
#if defined(MOMENTARY_BUTTON_WAKE_FROM_SLEEP) \
    && MOMENTARY_BUTTON_WAKE_FROM_SLEEP \
    && defined(PIN_USER_BTN) && defined(DISPLAY_CLASS)
  can_power_save = can_power_save && sleep_guard(!user_btn.needsPolling(), mesh::powerdiag::Reason::Button);
#endif
  if (can_power_save) {
#if defined(ESP32_PLATFORM)
    const uint32_t sleep_budget_started_us = static_cast<uint32_t>(esp_timer_get_time());
#elif defined(NRF52_PLATFORM) || defined(RP2040_PLATFORM)
    const uint32_t sleep_budget_started_ms = millis();
#endif
    uint32_t sleep_ms = the_mesh.getPowerSaveSleepMilliseconds(mesh::power::idlePollMillis());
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
      if (mesh::powerdiag::enabled()) mesh::powerdiag::decision(0, millis());
      mesh::power::waitForReceiveIdle(board, radio_driver, sleep_budget_started_ms,
          sleep_ms, noise_floor_wait, !the_mesh.isDualRadioActive());
    }
#else
    if (sleep_ms > 0 && the_mesh.millisHasNowPassed(POWERSAVING_FIRSTSLEEP_SECS * 1000)) { // To check if it is time to sleep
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
          sleep_ms, noise_floor_wait, !the_mesh.isDualRadioActive());
#else
      board.sleepMilliseconds(sleep_ms); // Wake for scheduled jobs or a LoRa packet.
#endif
    } else if (sleep_ms > 0 && mesh::powerdiag::enabled()) {
      mesh::powerdiag::decision(mesh::powerdiag::mask(mesh::powerdiag::Reason::Startup), millis());
    }
#endif
  }
#if defined(ESP32_PLATFORM)
  if (!morse_timing && !can_power_save && !the_mesh.isDualRadioActive()
      && the_mesh.getNodePrefs()->powersaving_enabled) {
    // Live radio2 needs the scanner's zero-delay polling cadence.
    delay(1); // Keep USB and the button wake interval serviced while idle.
  }
#endif
}
