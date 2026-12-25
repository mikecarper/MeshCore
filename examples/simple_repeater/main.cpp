#include <helpers/UsbDataLock.h>
#include <helpers/RegulatorSettings.h>
#if defined(USE_LR2021)
#include <helpers/radiolib/LR2021CalibrationSettings.h>
#include <helpers/radiolib/LR2021SafeMode.h>
#endif
#include <helpers/sensors/SolarXiaoPower.h>
#include <helpers/LedSettings.h>
#include <Arduino.h>   // needed for PlatformIO
#include <helpers/RadioDirectionSettings.h>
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
#include <helpers/PowerManagementUtils.h>
#include <helpers/IdlePollSettings.h>
#include <helpers/radiolib/SX1262TcxoSettings.h>
#include <helpers/ReceiveIdle.h>
#include <helpers/EmergencyPowerRuntime.h>
#include <helpers/HilStartupTrace.h>
#if MESH_PACKET_LOGGING
  #include <helpers/SerialPacketLog.h>
#endif

#include "MyMesh.h"
#if defined(ESP32_PLATFORM) && defined(MESH_ESP32_RX_QUIET_WINDOW) \
    && MESH_ESP32_RX_QUIET_WINDOW
#include <helpers/esp32/Esp32RxQuietWindow.h>
#endif
#include <helpers/ota/OtaRollback.h>
#if defined(OTA_BOOTLOADER_MIGRATION)
#include <helpers/ota/BootloaderMigration.h>
#endif
#if defined(MESH_SOAK_DIAGNOSTICS)
#include "../../tools/hil/S3SoakDiagnostics.h"
#endif
#if defined(ESP32_PLATFORM)
  #include <helpers/ESP32TrueRandom.h>
  #include <helpers/esp32/ProfileIdleSleep.h>
  #include <helpers/esp32/BootFileSystem.h>
#endif
#if defined(NRF52_PLATFORM)
  #include <helpers/nrf52/InternalPrimaryFsBoot.h>
  #include <helpers/nrf52/RamFallbackFileSystem.h>
  #if MESH_NRF52_DEFER_USB_STARTUP
    #include <Adafruit_TinyUSB.h>
  #endif
#endif
#if defined(ESP32) && MAX_RECENT_REPEATERS > 0
  #include <new>
#endif

#ifdef DISPLAY_CLASS
  #if defined(HELTEC_MESH_POCKET_V2)
    #include <MeshPocketServerUi.h>
  #else
    #include "UITask.h"
  #endif
  static UITask ui_task(board, display);
  static bool display_ready = false;
#endif

#ifdef ETHERNET_ENABLED
  #define ETHERNET_CLI_BANNER "MeshCore Repeater CLI"
  #include <helpers/nrf52/EthernetCLI.h>
#if defined(RAK4631_COMBINED_ETHERNET)
  #include <helpers/nrf52/EthernetModeSettings.h>
  static mesh::nrf52::EthernetModeSettings ethernet_mode_settings;
#endif
#endif

#if defined(ESP32) && defined(CONFIG_BT_ENABLED) && defined(WITH_BLE_BRIDGE)
extern "C" bool btInUse() { return true; }
#elif defined(ESP32) && defined(CONFIG_BT_ENABLED) && !defined(BLE_PIN_CODE)
// A repeater has no Bluetooth transport, but the Arduino SDK is built with the
// BT controller enabled, so its memory stays reserved unless the application
// says otherwise. initArduino() calls esp_bt_controller_mem_release() when
// this weak hook returns false, handing that region to the heap. Note this
// only grows the *runtime heap*: the same reservation is also carved out of
// the linker's dram0_0_seg (0xdb5c on classic ESP32), and no runtime call can
// give those static bytes back. It is what makes the heap-allocated tables
// above comfortable, not a substitute for them.
extern "C" bool btInUse();
extern "C" bool btInUse() { return false; }
#endif

StdRNG fast_rng;
#if MAX_RECENT_REPEATERS > 0
// Compact rows retain the complete prefix/SNR/32-bit age at every capacity.
// All accesses are owned by this loop, including deferred network commands.
  #if defined(MESH_RECENT_REPEATERS_RTC_SLOW) && MESH_RECENT_REPEATERS_RTC_SLOW
  #if !defined(ESP32_PLATFORM) || !defined(CONFIG_IDF_TARGET_ESP32) || !defined(LILYGO_TLORA) || !defined(MESHCORE_EXPANDED_PARTITION_PROFILE)
  #error "RTC recent history requires a qualified classic ESP32 TLora Full profile"
  #endif
  #if defined(FLOOD_ADVERT_RTC_SLOW_SLOTS) && FLOOD_ADVERT_RTC_SLOW_SLOTS
  #error "RTC recent history cannot share its bank with RTC advert history"
  #endif
  #include <esp_attr.h>
static_assert(MAX_RECENT_REPEATERS * sizeof(SimpleMeshTables::RecentRepeaterInfo) <= 4096,
              "RTC recent history must leave the SDK at least 4 KiB of RTC SLOW memory");
alignas(4) RTC_SLOW_ATTR SimpleMeshTables::RecentRepeaterInfo recent_repeater_storage[MAX_RECENT_REPEATERS];
SimpleMeshTables tables(recent_repeater_storage, MAX_RECENT_REPEATERS);
  #elif defined(ESP32)
// Classic ESP32 has a much smaller link-time DRAM window than its runtime heap
// map. Allocate this large, fixed-capacity history at startup so enabling WiFi
// features (including WebConfig) does not overflow that static DRAM window.
// Global constructors run before setup(), while the heap is still
// unfragmented; a failed allocation safely falls back to no history table.
SimpleMeshTables::RecentRepeaterInfo* recent_repeater_storage =
    new (std::nothrow) SimpleMeshTables::RecentRepeaterInfo[MAX_RECENT_REPEATERS];
SimpleMeshTables tables(recent_repeater_storage,
                        recent_repeater_storage ? MAX_RECENT_REPEATERS : 0);
  #else
SimpleMeshTables::RecentRepeaterInfo recent_repeater_storage[MAX_RECENT_REPEATERS];
SimpleMeshTables tables(recent_repeater_storage, MAX_RECENT_REPEATERS);
  #endif
#else
SimpleMeshTables tables;
#endif

MyMesh the_mesh(board, radio_driver, *new ArduinoMillis(), fast_rng, rtc_clock, tables);
#include "../InfrastructureWireless.h"

#if defined(RAK4631_COMBINED_ETHERNET)
// Storage selection and OTA policy belong to the mesh loop. The Ethernet
// worker only handles its own controller and asks these hooks to hand the
// shared WisBlock pins over before/after it runs.
static bool prepareCombinedEthernet(void*, char* error, size_t capacity) {
  auto* context = mesh::ota::ota_context_if_active();
  if (!context) {
    snprintf(error, capacity, "Error: OTA storage is not ready");
    return false;
  }
#if defined(OTA_RAK15002_SD_STORE)
  if (mesh::ota::ota_rak15002_sd_card_present()) {
    snprintf(error, capacity, "Error: RAK15002 SD card fitted; Ethernet shares its IO slot");
    return false;
  }
  if (!context->prepareRakSdForEthernet() ||
      !mesh::ota::rak4631_try_acquire_spi(mesh::ota::RakSharedSpiOwner::Ethernet)) {
    snprintf(error, capacity, "Error: Ethernet bus is locked by OTA activity or storage");
    return false;
  }
  return true;
#else
  return context->prepareRakEthernet(error, capacity);
#endif
}

static bool canReleaseCombinedEthernet(void*) {
  auto* context = mesh::ota::ota_context_if_active();
#if defined(OTA_RAK15002_SD_STORE)
  return context && context->canReleaseRakSdForEthernet();
#else
  return context && context->canReleaseRakEthernet();
#endif
}

static bool releaseCombinedEthernet(void*) {
  auto* context = mesh::ota::ota_context_if_active();
#if defined(OTA_RAK15002_SD_STORE)
  if (!context || !context->releasedRakSdEthernet()) return false;
  mesh::ota::rak4631_release_spi(mesh::ota::RakSharedSpiOwner::Ethernet);
  return true;
#else
  return context && context->releaseRakEthernet();
#endif
}
#endif

void halt() {
  while (1) ;
}

#if MESH_ENABLE_HOST_CLI
static constexpr size_t LOCAL_SERIAL_COMMAND_MAX =
    mesh::HostCliBridge::SERIAL_REPLY_COMMAND_MAX;
#else
static constexpr size_t LOCAL_SERIAL_COMMAND_MAX = 159U;
#endif
static char command[LOCAL_SERIAL_COMMAND_MAX + 2U];
static bool command_overflow = false;
#if MESH_ENABLE_DIRECT_OTA_ADMIN
static bool command_sensitive = false;
#endif
#ifdef ETHERNET_ENABLED
static char ethernet_command[160];
#endif

// For power saving
unsigned long POWERSAVING_FIRSTSLEEP_SECS = 300; // Leave five minutes for the startup console.

#if defined(PIN_USER_BTN) && defined(_SEEED_SENSECAP_SOLAR_H_)
static unsigned long userBtnDownAt = 0;
#define USER_BTN_HOLD_OFF_MILLIS 1500
#endif

#if MESH_REPEATER_REQUIRE_PSRAM
static bool required_psram_failed = false;
static uint32_t required_psram_notice_at = 0;

// A required-memory failure leaves native USB available for diagnosis and
// reflashing. Do not enter the mesh loop or run commands against partial state.
static void serviceRequiredPsramFailure() {
  mesh::serviceUsbLoggingPort();
#if MESH_USB_CONSOLE_COOPERATIVE
  mesh::serviceUsbTerminalPort();
#endif
  auto& console = mesh::usbConsolePort();
  bool requested = false;
  for (unsigned consumed = 0; consumed < 256 && console.available(); ++consumed) {
    const int value = console.read();
    if (value == '\r' || value == '\n') requested = true;
  }
  const uint32_t now = millis();
  if (requested || uint32_t(now - required_psram_notice_at) >= 5000UL) {
    console.println("ERROR: required PSRAM tables unavailable; LoRa startup stopped. Check PSRAM or flash standard firmware.");
    required_psram_notice_at = now;
  }
  delay(10);
}
#endif

void setup() {
  mesh::applyUsbDataLockAtBoot();
#ifdef MESH_INFRASTRUCTURE_WIRELESS_POLICY
  mesh::wireless::control().begin(infrastructure_wireless);
#endif
#if !MESH_NRF52_DEFER_USB_STARTUP
  mesh::prepareUsbLoggingPort();
  if (!mesh::usbDataLocked()) Serial.begin(115200);
#if MESH_USB_CONSOLE_COOPERATIVE
  mesh::beginUsbLoggingPort();
#endif
#if MESH_PACKET_LOGGING
  mesh::serialLogBegin();
#endif
  mesh::hilStartupTrace("serial_ready");
#endif
  mesh::hilStartupTrace("board_begin");
  board.begin();
  CrashReport::captureAtBoot();
  mesh::hilStartupTrace("board_ready");

#if MESH_REPEATER_REQUIRE_PSRAM
  // Board startup resets the transceiver. Admit the complete external tables
  // before radio_init(), identity generation, or any mesh/network operation.
  if (!the_mesh.prepareStartupStorage()) {
    required_psram_failed = true;
    required_psram_notice_at = millis() - 5000UL;
    serviceRequiredPsramFailure();
    return;
  }
#endif

#ifdef HAS_EXTERNAL_WATCHDOG
  external_watchdog.begin();
#endif

  mesh::hilStartupTrace("fs_begin");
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
#if MESH_ENABLE_RADIO_DIRECTION
  // Load direction before first RX. A RAM fallback cannot prove TX is allowed.
  mesh::radioDirection::loadDirectionSettings(regulator_prefs_fs);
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
  mesh::hilStartupTrace("fs_ready");
#ifdef DISPLAY_CLASS
  mesh::hilStartupTrace("display_begin");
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
  mesh::hilStartupTrace("display_ready");
#endif

#if !MESH_NRF52_DEFER_USB_STARTUP
  // Let serial settle after the display is already showing startup.
  delay(1000);
#endif

  mesh::hilStartupTrace("radio_begin");
  int radioinit_attempts = 0;
  while (!radio_init()) {
    ++radioinit_attempts;
    MESH_DEBUG_PRINTLN("Radio init failed! (attempt %d)", radioinit_attempts);
    if (radioinit_attempts >= 3) {
#ifdef RECOVERABLE_EXTERNAL_RADIO
      // A remote external-radio node must not churn USB or require a physical
      // power cut merely because its radio is temporarily unavailable. Keep
      // the MCU alive and retry in place; target radio_init() performs the
      // board-specific regulator/reset/wake recovery on each attempt.
      mesh::usbConsolePort().println("Radio unavailable; retrying in 60 seconds");
      radioinit_attempts = 0;
      const uint32_t retry_started = millis();
      while (millis() - retry_started < 60000UL) {
#if MESH_USB_CONSOLE_COOPERATIVE
        mesh::serviceUsbLoggingPort();
        mesh::serviceUsbTerminalPort();
#endif
#if defined(NRF52_PLATFORM)
        board.feedWatchdog();
#endif
#ifdef HAS_EXTERNAL_WATCHDOG
        external_watchdog.loop();
#endif
        delay(10);
      }
#else
      MESH_DEBUG_PRINTLN("Radio init failed 3x - rebooting");
      board.reboot();
#endif
    }
    delay(500);
  }
  mesh::hilStartupTrace("radio_ready");

  fast_rng.begin(radio_driver.getRngSeed());

  mesh::hilStartupTrace("identity_begin");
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
  mesh::hilStartupTrace("identity_ready");

#if defined(ESP32_PLATFORM)
  // Identity recovery/persistence has finished before taking the inventory.
  // The mesh retains this FS view after setup, so the view has static lifetime.
  static mesh::Esp32BootFileSystem boot_fs(*fs);
  fs = &boot_fs;
  boot_fs.beginInventory();
#endif

#if !MESH_NRF52_DEFER_USB_STARTUP
  // Print the running firmware version at boot so it's visible after an OTA
  // reboot without having to issue `ver` manually.
  Stream& console = mesh::usbConsolePort();
  console.print("Firmware: "); console.print(FIRMWARE_VERSION);
  console.print(" (built "); console.print(FIRMWARE_BUILD_DATE); console.println(")");

  console.print("Repeater ID: ");
  mesh::Utils::printHex(console, the_mesh.self_id.pub_key, PUB_KEY_SIZE); console.println();
#endif

  command[0] = 0;
#ifdef ETHERNET_ENABLED
  ethernet_command[0] = 0;
#endif

#if ENV_INCLUDE_GPS == 1
  // With GPS manually off, an authorized location telemetry request may wake
  // the receiver only until the first valid fix has been cached.
  sensors.setGpsTelemetryStopAfterFix(true);
#endif

  mesh::hilStartupTrace("sensors_begin");
  sensors.begin();
  mesh::hilStartupTrace("sensors_ready");

  mesh::hilStartupTrace("mesh_begin");
#if defined(NRF52_PLATFORM)
  the_mesh.begin(fs, !volatile_primary_fs);
#else
  the_mesh.begin(fs);
#endif
  mesh::hilStartupTrace("mesh_ready");
#if defined(OTA_BOOTLOADER_MIGRATION)
  mesh::ota::bootloader_migration_begin(volatile_primary_fs ? nullptr : fs);
#endif

  mesh::hilStartupTrace("watchdog_begin");
#if defined(NRF52_PLATFORM)
  mesh::loadUsbLoggingWatchdog(fs, !volatile_primary_fs,
      []() -> uint32_t { return rtc_clock.getCurrentTime(); });
#else
  mesh::loadUsbLoggingWatchdog(fs, true,
      []() -> uint32_t { return rtc_clock.getCurrentTime(); });
#endif
  mesh::hilStartupTrace("watchdog_ready");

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
    mesh::hilStartupTrace("display_task_begin");
#ifdef WITH_MQTT_BRIDGE
    ui_task.setObserverPrefs(the_mesh.getObserverPrefs());
#endif
#ifdef DISPLAY_ACTIVITY_DASHBOARD
    ui_task.setActivityWindow(the_mesh.getActivityWindow());
#endif
    ui_task.begin(the_mesh.getNodePrefs(), FIRMWARE_BUILD_DATE, FIRMWARE_VERSION);
    mesh::hilStartupTrace("display_task_ready");
  }
#endif

#ifdef ETHERNET_ENABLED
#if defined(RAK4631_COMBINED_ETHERNET)
  EthernetCliHooks hooks;
  ethernet_mode_settings.begin(volatile_primary_fs ? nullptr : fs);
  hooks.save = [](void*, bool enabled) { return ethernet_mode_settings.setEnabled(enabled); };
  hooks.prepare = prepareCombinedEthernet;
  hooks.can_release = canReleaseCombinedEthernet;
  hooks.released = releaseCombinedEthernet;
#if defined(OTA_RAK15002_SD_STORE)
  hooks.storage_conflict = [](void*) { return mesh::ota::ota_rak15002_sd_card_present(); };
#endif
  ethernet_configure(hooks, ethernet_mode_settings.enabled());
#endif
  ethernet_start_task();
#endif

  // send out initial zero hop Advertisement to the mesh
#if ENABLE_ADVERT_ON_BOOT == 1
  the_mesh.sendSelfAdvertisement(16000, false);
#endif

  mesh::hilStartupTrace("boot_complete_begin");
#if defined(ESP32_PLATFORM)
  mesh::endEsp32BootFileInventory();
#endif
  board.onBootComplete();
#if defined(ESP32_PLATFORM) && defined(MESH_ESP32_RX_QUIET_WINDOW) \
    && MESH_ESP32_RX_QUIET_WINDOW
  mesh::rxquiet::begin();
#endif
  mesh::hilStartupTrace("boot_complete_ready");
#if MESH_NRF52_DEFER_USB_STARTUP
  // The configurator sends its clock command as soon as USB enumerates.
  // Finish filesystem, radio and mesh startup before exposing the port.
  // Keep the new port silent so host TTY echo cannot feed a banner into the CLI.
  if (!mesh::usbDataLocked()) TinyUSB_Device_Init(0);
  mesh::beginUsbLoggingPort();
  mesh::hilStartupTrace("serial_ready");
#endif
}

static void __attribute__((noinline)) serviceCommandInterfaces() {
#if defined(MESH_HIL_STARTUP_TRACE) && MESH_HIL_STARTUP_TRACE
  static bool first_cli_entry = true;
  static bool first_cli_ready = true;
  static bool first_cli_blocked = true;
  static bool first_cli_rx = true;
  if (first_cli_entry) {
    first_cli_entry = false;
    mesh::hilStartupTrace("cli_first_entry");
  }
#endif
  bool usb_ready = true;
#if MESH_USB_CONSOLE_COOPERATIVE
  mesh::serviceUsbLoggingPort();
  if (mesh::takeUsbTerminalSessionReset()) {
#if MESH_ENABLE_HOST_KISS
    mesh::hostkiss::resetUsbSession();
#endif
#if MESH_ENABLE_DIRECT_OTA_ADMIN
    mesh::DirectOtaAdminClient::clearInput(command, sizeof(command));
    command_sensitive = false;
    the_mesh.closeDirectOtaAdmin();
#if defined(MESH_OTA_FOLDER_SERIAL_SHARED_CONSOLE)
    mesh::ota::OtaContext::serialFolderSource().resetSessionState();
#endif
#endif
    command[0] = 0;
    command_overflow = false;
    the_mesh.cancelPendingSerialOutput();
  }
#endif
  Stream& console = mesh::usbConsolePort();
#if MESH_ENABLE_DIRECT_OTA_ADMIN && defined(MESH_OTA_FOLDER_SERIAL_SHARED_CONSOLE)
  auto& control_source = mesh::ota::OtaContext::serialFolderSource();
  control_source.enableSharedTextControl();
  auto console_available = [&]() { return control_source.availableControlBytes(); };
  auto console_read = [&]() { return control_source.readControlByte(); };
#else
  auto console_available = [&]() { return console.available(); };
  auto console_read = [&]() { return console.read(); };
#endif
#if MESH_ENABLE_HOST_KISS
  const auto kiss_can_read = [&]() {
#if MESH_ENABLE_DIRECT_OTA_ADMIN && defined(MESH_OTA_FOLDER_SERIAL_SHARED_CONSOLE)
    return control_source.canReleaseControlInput();
#else
    return true;
#endif
  };
#endif
#if MESH_ENABLE_HOST_KISS
  // Claim binary input before a pending terminal listing can append text.
  // Keep the rest of this function alive for Ethernet and board housekeeping.
  if (kiss_can_read() && mesh::hostkiss::serviceUsb()) {
#if MESH_ENABLE_DIRECT_OTA_ADMIN
    mesh::DirectOtaAdminClient::clearInput(command, sizeof(command));
    command_sensitive = false;
    the_mesh.closeDirectOtaAdmin();
#endif
    command[0] = 0;
    command_overflow = false;
#if MESH_USB_CONSOLE_COOPERATIVE
    the_mesh.cancelPendingSerialOutput();
#endif
    usb_ready = false;
  }
#endif
#if MESH_USB_CONSOLE_COOPERATIVE
  if (usb_ready) mesh::serviceUsbTerminalPort();
  // A busy USB session cleanup may defer the CLI, never the radio loop.
  usb_ready = usb_ready && mesh::tryCompleteUsbTerminalSessionReset();
  // Large listings advance from MyMesh::loop without blocking radio service.
  usb_ready = usb_ready && !the_mesh.hasPendingSerialOutput()
      && mesh::canAcceptUsbConsoleCommand();
#endif
#if defined(MESH_HIL_STARTUP_TRACE) && MESH_HIL_STARTUP_TRACE
  if (usb_ready && first_cli_ready) {
    first_cli_ready = false;
    mesh::hilStartupTrace("cli_ready");
  } else if (!usb_ready && first_cli_blocked) {
    first_cli_blocked = false;
    mesh::hilStartupTrace("cli_gate_blocked");
  }
  if (usb_ready && first_cli_rx && console.available() > 0) {
    first_cli_rx = false;
    mesh::hilStartupTrace("cli_rx_seen");
  }
#endif
  // Handle Serial CLI
  int len = strlen(command);
  bool line_complete = false;
  bool overlong_line_complete = false;
  size_t read_budget = 256;
  while (usb_ready && read_budget-- > 0 && console_available()) {
#if MESH_ENABLE_HOST_KISS
    // Reserve raw FEND only at a complete mOTA/text boundary. A late binary
    // response body can contain FEND and must stay with its source framer.
    if (kiss_can_read() && mesh::hostkiss::usbInputReserved(console.peek())) break;
#endif
    const int value = console_read();
    if (value == -2) continue; // retained mOTA response byte, never CLI text
    if (value < 0) break;
    if (value == 0) { // source control-queue overflow invalidates the whole line
#if MESH_ENABLE_DIRECT_OTA_ADMIN
      mesh::DirectOtaAdminClient::clearInput(command, sizeof(command));
#else
      command[0] = 0;
#endif
      len = 0;
      command_overflow = true;
      continue;
    }
    char c = static_cast<char>(value);
    if (c == '\n') continue;
#if MESH_ENABLE_DIRECT_OTA_ADMIN
    command_sensitive = command_sensitive || mesh::DirectOtaAdminClient::sensitiveInput(command);
    console.print(command_sensitive && c != '\r' ? '*' : c);
#else
    console.print(c);
#endif

    if (command_overflow) {
      if (c == '\r') {
        command_overflow = false;
        overlong_line_complete = true;
        break;
      }
      continue;
    }
    if (c == '\r') {
      line_complete = true;
      break;
    }
    if ((size_t)len < LOCAL_SERIAL_COMMAND_MAX) {
      command[len++] = c;
      command[len] = 0;
    } else {
      // Discard the entire record through its delimiter. Never parse a
      // truncated prefix as one command and its tail as a second command.
      command[0] = 0;
      len = 0;
      command_overflow = true;
    }
  }

  if (overlong_line_complete) {
#if MESH_ENABLE_DIRECT_OTA_ADMIN
    mesh::DirectOtaAdminClient::clearInput(command, sizeof(command));
    command_sensitive = false;
#endif
    console.print('\n');
    console.println("  -> Err - command too long");
    command[0] = 0;
    return;
  }

  if (line_complete) {
    console.print('\n');
    char reply[160];
    reply[0] = 0;
    if (strlen(command) == static_cast<size_t>(len)) {
      mesh::noteUsbConsoleCommand(command);
      mesh::noteUsbLoggingStatsCommand(command);
    }
#if defined(MESH_SOAK_DIAGNOSTICS)
    if (mesh::hil::handleSoakCommand(command, reply, sizeof(reply))) {
      console.print("  -> ");
      console.println(reply);
      command[0] = 0;
      return;
    }
#endif
#ifdef ETHERNET_ENABLED
    if (!ethernet_handle_command(command, reply)) {
#if MESH_ENABLE_HOST_CLI
      if (!the_mesh.handleHostCliSerialReply(command, reply)) {
        the_mesh.handleUsbCommand(command, reply);
      }
#else
      the_mesh.handleUsbCommand(command, reply);
#endif
    }
#else
#if MESH_ENABLE_HOST_CLI
    if (!the_mesh.handleHostCliSerialReply(command, reply)) {
      the_mesh.handleUsbCommand(command, reply);
    }
#else
    the_mesh.handleUsbCommand(command, reply);
#endif
#endif
    if (reply[0]) {
      console.printf("  -> %s\r\n", reply);
    }

#if MESH_ENABLE_DIRECT_OTA_ADMIN
    if (command_sensitive) mesh::DirectOtaAdminClient::clearInput(command, sizeof(command));
    command_sensitive = false;
#endif
    command[0] = 0;  // reset command buffer
  }

  mesh::power::serviceRegulatorSettings();
#if defined(MESH_SOLARXIAO_POWER) && MESH_SOLARXIAO_POWER
  mesh::solar::service();
#endif
  board.loop();   // let the board feed its watchdog, run periodic housekeeping

#ifdef ETHERNET_ENABLED
  ethernet_loop_maintain();
#if defined(RAK4631_COMBINED_ETHERNET)
  // The facade never accesses SPI while startup, renewal, or shutdown owns
  // the controller. Keep pending output during a temporary renewal pause.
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
}

static bool usbLoggingRecoverySafe(void*) {
#if MESH_ENABLE_HOST_KISS
  if (mesh::hostkiss::usbActive()) return false;
#endif
  if (board.isOTAUpdateRunning() || board.isRadioTestActive()
      || radio_driver.isWatchdogObserving() || radio_driver.isCalibratingNoiseFloor()
      || !the_mesh.canRecoverUsbLogging()) return false;
  const auto usb = mesh::usbLoggingStatus();
  // A stale line/listing from a disconnected or stalled host cannot lock out
  // recovery forever. Protect a functional live command pump, not diagnostics.
  return !usb.reader_connected || usb.stalled
      || (!command[0] && !command_overflow
#if MESH_USB_CONSOLE_COOPERATIVE
          && !the_mesh.hasPendingSerialOutput()
#endif
      );
}

#if defined(ESP32_PLATFORM) && defined(HELTEC_LORA_V4)
static constexpr uint32_t V4IdleYieldMs = 8;
static constexpr uint32_t V4HousekeepingIntervalMs = 128;
static constexpr uint32_t V4MaxHousekeepingIntervalMs = 512;
#endif

void loop() {
#if defined(ESP32_PLATFORM)
  board.observeUartConsoleInput();
#endif
#if defined(ESP32_PLATFORM) && defined(MESH_ESP32_RX_QUIET_WINDOW) \
    && MESH_ESP32_RX_QUIET_WINDOW
  const auto quiet_block = mesh::rxquiet::runtimeBlock(
      mesh::wireless::control().enabled() || mesh::wireless::control().pending(),
      mesh::morseTimingActive(&radio_driver), board.isOTAUpdateRunning(), board.isRadioTestActive());
  mesh::rxquiet::SleepUntil sleep_rx = nullptr;
#if defined(HELTEC_LORA_V4)
  sleep_rx = [](uint32_t deadline_us) {
    return the_mesh.getNodePrefs()->powersaving_enabled
        && the_mesh.millisHasNowPassed(POWERSAVING_FIRSTSLEEP_SECS * 1000)
        && !mesh::isUsbLoggingWatchdogArmed() && board.sleepUntilMicroseconds(deadline_us);
  };
#endif
  if (the_mesh.isDualRadioActive()) {
#if defined(HELTEC_LORA_V4)
    if (mesh::rxquiet::serviceRadio2(radio_driver, quiet_block, sleep_rx)) return;
#else
    mesh::rxquiet::updateArmedState(radio_driver, mesh::rxquiet::Block::Radio2);
#endif
  } else if (mesh::rxquiet::service(radio_driver, quiet_block, sleep_rx)) return;
#endif
#if MESH_WARM_RX_REFRESH
  // Service the short radio lease before board, sensor, UI or transport work.
  if (radio_driver.serviceAGCMaintenanceFastLane()) return;
#endif
#if MESH_REPEATER_REQUIRE_PSRAM
  if (required_psram_failed) {
    serviceRequiredPsramFailure();
    return;
  }
#endif
#if defined(NRF52_PLATFORM)
  board.prepareSleepCycle();
#endif
  mesh::serviceUsbLoggingPort();
  mesh::wireless::control().service(millis());
#if defined(NRF52_PLATFORM)
  board.feedWatchdog(the_mesh.getNodePrefs()->system_watchdog_enabled != 0);
#endif
  serviceCommandInterfaces();

#if defined(ESP32_PLATFORM) && defined(HELTEC_LORA_V4)
  const bool gfsk_ota_active =
#if MESH_OTA_GFSK_ENABLED && defined(ENABLE_OTA)
      radio_driver.isOtaGfskActive();
#else
      false;
#endif
  // Reduce application activity while the SX1262 listens. Service all IRQs
  // through normal dispatch and bound the deferral of periodic housekeeping.
  static uint32_t last_housekeeping_at = 0;
  const uint32_t now = millis();
  const uint32_t since_housekeeping = now - last_housekeeping_at;
  const bool housekeeping_due = since_housekeeping >= V4HousekeepingIntervalMs;
  const bool dual_radio = the_mesh.isDualRadioActive();
  const bool pace_radio2 = radio_driver.canPaceRadioProfiles();
  // A complete 300 kbps GFSK frame can arrive during the normal idle yield.
  if (!gfsk_ota_active && radio_driver.isInRecvMode() && !radio_driver.hasPendingRadioInterrupt()
#if MESH_ENABLE_FHSS
      && !(radio_driver.profiles() && radio_driver.profiles()->hoppingActive())
#endif
      && (!dual_radio || pace_radio2) && !radio_driver.isRxPowerSavingEnabled()
      && (pace_radio2 || !the_mesh.getNodePrefs()->powersaving_enabled || board.isUsbDataConnected()
          || board.isUsbSleepHeld()
#if MESH_USB_LOGGING_AVAILABLE
          || mesh::isUsbLoggingEnabled()
#endif
      )
      && !mesh::morseTimingActive(&radio_driver)
      && !board.isOTAUpdateRunning() && !board.isRadioTestActive()
      && !the_mesh.hasV4RepeaterWorkDue()
#ifdef PIN_USER_BTN
      && digitalRead(PIN_USER_BTN) != LOW
#if defined(DISPLAY_CLASS)
      && !user_btn.needsPolling()
#endif
#endif
#if MESH_ENABLE_HOST_KISS
      && !mesh::hostkiss::usbActive()
#endif
  ) {
    const bool defer_for_packet = !dual_radio && housekeeping_due
        && since_housekeeping < V4MaxHousekeepingIntervalMs
        && !radio_driver.isChipBusy() && radio_driver.isReceivingPacket();
    if (!housekeeping_due || defer_for_packet) {
      if (pace_radio2) {
        radio_driver.loop();
        uint32_t delay_ms;
        if (radio_driver.getCooperativeProfileDelay(V4IdleYieldMs, delay_ms)) {
          if (delay_ms != 0 && !radio_driver.hasPendingRadioInterrupt()) delay(delay_ms);
          return;
        }
      } else {
        if (!defer_for_packet) radio_driver.loop();
        delay(V4IdleYieldMs);
        return;
      }
    }
  }
  if (housekeeping_due) last_housekeeping_at = now;
#endif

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

#if defined(PIN_USER_BTN) && defined(_SEEED_SENSECAP_SOLAR_H_) && !defined(DISPLAY_CLASS)
  // Hold the user button to power off the SenseCAP Solar repeater.
  int btnState = digitalRead(PIN_USER_BTN);
  if (btnState == LOW) {
    if (userBtnDownAt == 0) {
      userBtnDownAt = millis();
    } else if ((unsigned long)(millis() - userBtnDownAt) >= USER_BTN_HOLD_OFF_MILLIS) {
      mesh::usbConsolePort().println("Powering off...");
      board.powerOff();  // does not return
    }
  } else {
    userBtnDownAt = 0;
  }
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
#ifdef INDICATOR_DEFER_BOOT_FONT
  if (display_ready && !morse_timing) display.serviceLocalFont();
#endif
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
  // Report the guard that really stopped this iteration, without probing
  // later guards or changing their short-circuit hardware access.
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
  // GPIO wake starts the first poll. Keep debounce and multi-click deadlines
  // awake too, so a release cannot strand the remaining 25/280 ms interval.
  // The G3 also retains its two-minute button wake interval here.
  can_power_save = can_power_save && sleep_guard(!user_btn.needsPolling(), mesh::powerdiag::Reason::Button);
#endif
#if defined(ESP32_PLATFORM) && defined(HELTEC_LORA_V4)
  can_power_save = can_power_save && sleep_guard(!gfsk_ota_active, mesh::powerdiag::Reason::Ota);
  uint32_t single_radio_wait_ms = 0;
#endif
#if defined(ESP32_PLATFORM) && defined(WITH_RS232_BRIDGE)
  const bool rs232_running = the_mesh.isRs232BridgeRunning();
#endif
  if (can_power_save) {
#if defined(ESP32_PLATFORM)
    const uint32_t sleep_budget_started_us = static_cast<uint32_t>(esp_timer_get_time());
#elif defined(NRF52_PLATFORM) || defined(RP2040_PLATFORM)
    const uint32_t sleep_budget_started_ms = millis();
#endif
#if defined(ESP32_PLATFORM) && defined(WITH_RS232_BRIDGE)
    const bool rs232_cpu_idle = rs232_running && mesh::esp32::manualCpuSleepEnabled()
        && !board.isRadioTestActive() && !board.isOTAUpdateRunning() && !the_mesh.isDualRadioActive()
        && radio_driver.canIdleBetweenReceivePolls() && the_mesh.canIdleWithRs232();
    uint32_t sleep_ms = the_mesh.getPowerSaveSleepMilliseconds(mesh::power::idlePollMillis(), rs232_cpu_idle);
#else
    uint32_t sleep_ms = the_mesh.getPowerSaveSleepMilliseconds(mesh::power::idlePollMillis());
#endif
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
      }
#if defined(WITH_RS232_BRIDGE)
      else if (rs232_cpu_idle) {
        mesh::esp32::waitForPeripheralIdle(sleep_budget_started_us + sleep_ms * 1000UL, []() {
          return radio_driver.hasPendingRadioInterrupt() || !the_mesh.canIdleWithRs232();
        });
      }
#endif
      else
#endif
      {
#if defined(ESP32_PLATFORM) && defined(HELTEC_LORA_V4)
        const uint32_t wait_started_at = millis();
#endif
#if defined(RP2040_PLATFORM)
        mesh::power::waitForReceiveIdle(board, radio_driver, sleep_budget_started_ms,
            sleep_ms, noise_floor_wait, !the_mesh.isDualRadioActive());
#else
        board.sleepMilliseconds(sleep_ms); // Wake for scheduled jobs or a LoRa packet.
#endif
#if defined(ESP32_PLATFORM) && defined(HELTEC_LORA_V4)
        single_radio_wait_ms = millis() - wait_started_at;
#endif
      }
    } else if (sleep_ms > 0 && mesh::powerdiag::enabled()) {
      mesh::powerdiag::decision(mesh::powerdiag::mask(mesh::powerdiag::Reason::Startup), millis());
    }
#endif
  }

#if defined(ESP32_PLATFORM)
#if defined(HELTEC_LORA_V4)
  if (gfsk_ota_active
#if MESH_ENABLE_FHSS
      || (radio_driver.profiles() && radio_driver.profiles()->hoppingActive())
#endif
      ) {
    if (!radio_driver.hasPendingRadioInterrupt()) delay(1);
  } else if (!morse_timing && single_radio_wait_ms < V4IdleYieldMs
#if defined(WITH_RS232_BRIDGE)
      && !rs232_running
#endif
      && !radio_driver.hasPendingRadioInterrupt()) {
    if (the_mesh.isDualRadioActive()) {
      if (!board.isOTAUpdateRunning() && !board.isRadioTestActive()) {
        uint32_t delay_ms;
        if (radio_driver.getCooperativeProfileDelay(V4IdleYieldMs, delay_ms)
            && delay_ms != 0 && !radio_driver.hasPendingRadioInterrupt()) delay(delay_ms);
      }
    } else {
      delay(V4IdleYieldMs - single_radio_wait_ms);
    }
  }
#else
  // Live radio2 and Morse need the zero-delay polling cadence.
  if (!morse_timing && !can_power_save && !the_mesh.isDualRadioActive()
      && the_mesh.getNodePrefs()->powersaving_enabled) {
    delay(1); // Idle without suspending USB or the button wake interval.
  }
#endif
#endif

  if (the_mesh.getNodePrefs()->reboot_interval > 0 &&
      the_mesh.millisHasNowPassed(the_mesh.getNodePrefs()->reboot_interval * 3600000)) {
    board.reboot();
  }
}
