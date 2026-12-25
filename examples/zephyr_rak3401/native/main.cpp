#include "MyMesh.h"
#include "CompanionBluetoothInterval.h"
#include "BluetoothTiming.h"
#include <helpers/BluetoothTxPower.h>
#include "CompanionWireless.h"
#include "BluetoothName.h"
#include <helpers/UsbDataLock.h>
#include <helpers/nrf52/BootHealth.h>
#include <helpers/nrf52/WatchdogReload.h>
#include "McBleSerial.h"
#include "usb/NativeUsb.h"
#include <helpers/MultiSerialInterface.h>
#include "recovery.h"
#include "native_storage.h"

mesh::NativeRadio radio_driver;
VolatileRTCClock rtc_clock;
#ifndef CONFIG_BOARD_MESH_T096
SensorManager sensors;
#endif
ZephyrBoard board;
static SimpleMeshTables tables;
static DataStore store(InternalFS, ExtraFS, rtc_clock);
static StdRNG rng;
static MyMesh companion(radio_driver, rng, rtc_clock, tables, store);
static McBleSerial ble;
static NativeUsb usb;
static MultiSerialInterface routes;
static CompanionBluetoothInterval interval;
static BluetoothTiming timing;
static bool bleStarted;
static int bleError;
static int identityError;

static bool claimFirstPeer;
static bool rotateOnConnect;

static int prepareIdentity() {
  using namespace mesh::companion;
  bool rotated;
  if (!companion.prepareBluetoothMacForBoot(rotated)) return -EIO;
  const auto& prefs = *companion.getNodePrefs();
  auto mode = prefs.bluetooth_mac_mode;
  if (!isValidBluetoothMacMode(mode)) return -EINVAL;
  const uint8_t *address = nullptr;
  uint8_t random[BLUETOOTH_MAC_BYTES];
  if (mode == BLUETOOTH_MAC_RANDOM_EVERY_BOOT) {
    rng.random(random, sizeof(random));
    makeRandomStaticBluetoothMac(random);
    address = random;
  } else if (bluetoothMacModeUsesSavedAddress(mode)) {
    if (!isValidBluetoothMac(prefs.bluetooth_mac)) return -EINVAL;
    address = prefs.bluetooth_mac;
  }
  rotateOnConnect = bluetoothMacModeIsRandomAfterConnect(mode);
  claimFirstPeer = prefs.bluetooth_stealth_mode == BLUETOOTH_STEALTH_PAIRING;
  const bool paired = prefs.bluetooth_stealth_mode == BLUETOOTH_STEALTH_PAIRED;
  return mc_ble_configure_identity(address, prefs.bluetooth_stealth_peer_type,
                                   paired ? prefs.bluetooth_stealth_peer : nullptr);
}

static void serviceIdentity(uint32_t now) {
  static uint32_t retry;
  if ((!claimFirstPeer && !rotateOnConnect) || !ble.isConnected() ||
      (retry && int32_t(now - retry) < 0)) return;
  retry = now + 1000;
  if (claimFirstPeer) {
    mesh::companion::BluetoothPeerIdentity peer;
    identityError = mc_ble_claim_peer(ble.sessionGeneration(), &peer.type, peer.address);
    if (!identityError) {
      if (companion.saveBluetoothStealthPeer(peer)) claimFirstPeer = rotateOnConnect = false;
      else identityError = -EIO;
    }
  } else if (companion.armBluetoothMacRotationAfterConnection()) {
    rotateOnConnect = false;
  }
}

static bool startBluetooth() {
  if (bleError) return false;
  if (!bleStarted) {
    const auto& prefs = *companion.getNodePrefs();
    char name[MC_BLE_NAME_MAX + 1];
    mesh::companion::formatBluetoothName(name, sizeof(name), prefs.bluetooth_name,
                                       "MeshCore-", companion.getNodeName());
    bleError = prepareIdentity();
    if (bleError) return false;
    mc_ble_set_tx_power(mesh::bletx::configured(prefs.bluetooth_tx));
    bleError = mc_ble_start(name, companion.getBLEPin());
    bleStarted = bleError == 0;
    if (bleStarted) mesh::bletx::advertisingPower().store(mc_ble_advertising_power());
  }
  return bleStarted;
}

// A new Zephyr link starts at the controller default. Apply the saved step
// in the application thread, without disconnecting the phone to change it.
static void serviceBluetoothPower(uint32_t now) {
  if (!bleStarted) return;
  static uint32_t generation;
  auto& deadline = mesh::bletx::restartAt();
  const uint32_t live = mc_ble_generation();
  if (generation == live && (!deadline || int32_t(now - deadline) < 0)) return;
  generation = live;
  const int rc = mc_ble_set_tx_power(mesh::bletx::configured(companion.getNodePrefs()->bluetooth_tx));
  if (!rc) {
    mesh::bletx::advertisingPower().store(mc_ble_advertising_power());
    deadline = 0;
  } else {
    mesh::bletx::advertisingPower().store(mesh::bletx::AdvertisingPowerUnknown);
    deadline = now + 1000;
    if (!deadline) deadline = 1;
  }
}

bool companionIsBluetoothRoute(BaseSerialInterface *route) { return route == &ble; }
bool companionApplyBluetoothPin(uint32_t pin) { return !bleStarted || mc_ble_set_pin(pin) == 0; }

// The native build has no USB radio-log producer.
void MyMesh::beginUsbLoggingReplyBarrier(BaseSerialInterface*) {}
void MyMesh::endUsbLoggingReplyBarrier(bool) {}

class Wireless final : public mesh::wireless::Backend {
 public:
  uint8_t available() const override { return bleStarted && companion.isBluetoothEnabledPreference() ? mesh::wireless::Bluetooth : 0; }
  uint8_t enabled() const override { return ble.isEnabled() ? available() : 0; }
  uint8_t clients() const override { return ble.isConnected() ? available() : 0; }
  bool replyBusy() const override { return ble.hasPendingIO(); }
  mesh::wireless::Result set(uint8_t service, bool on) override {
    using namespace mesh::wireless;
    if (service != Bluetooth || (on && !available())) return Result::Failed;
    if (on) ble.enable(); else ble.disable();
    return ble.isEnabled() == on ? Result::Done : Result::Failed;
  }
};
static Wireless wireless;

bool handleCompanionWirelessCommand(const char* command, char* reply, size_t size,
                                    CompanionWirelessSource source) {
  return mesh::wireless::control().handle(command, reply, size, millis(),
      source == CompanionWirelessSource::Framed && routes.isReplyRouteFor(&ble)
          ? mesh::wireless::Bluetooth : 0);
}

bool handleCompanionBluetoothCommand(const char* command, char* reply, size_t size,
                                     CompanionBluetoothCommandSource source) {
  if (interval.handle(timing, command, reply, size)) return true;
  const auto action = parseCompanionBluetoothCommand(command);
  if (action == CompanionBluetoothCommand::None) return false;
  const bool wired = usb.isConnected() &&
      (source == CompanionBluetoothCommandSource::Terminal ||
       (source == CompanionBluetoothCommandSource::Framed && routes.isReplyRouteFor(&usb)));
  if (action == CompanionBluetoothCommand::Get) {
    if (bleError) snprintf(reply, size, "bluetooth off (startup error %d)", bleError);
    else if (identityError) snprintf(reply, size, "bluetooth %s (peer error %d)",
                                     ble.isEnabled() ? "on" : "off", identityError);
    else snprintf(reply, size, "bluetooth %s", ble.isEnabled() ? "on" : "off");
  } else if (action == CompanionBluetoothCommand::Invalid) {
    snprintf(reply, size, "Error: use set bluetooth on|off");
  } else if (action == CompanionBluetoothCommand::On) {
    const bool wasOn = companion.isBluetoothEnabledPreference();
    if (!mesh::wireless::control().allowService(mesh::wireless::Bluetooth)) {
      snprintf(reply, size, "Error: 2.4ghz is off or changing");
    } else if (!wasOn && !companion.setBluetoothEnabledPreference(true)) {
      snprintf(reply, size, "Error: Bluetooth preference save failed");
    } else {
      if (startBluetooth()) routes.enableBluetooth();
      routes.setBluetoothAutoEnable(ble.isEnabled());
      if (ble.isEnabled()) snprintf(reply, size, "OK - Bluetooth on (saved)");
      else if (!wasOn && !companion.setBluetoothEnabledPreference(false))
        snprintf(reply, size, "Error: Bluetooth start and preference rollback failed");
      else snprintf(reply, size, "Error: Bluetooth startup failed (%d)", bleError);
    }
  } else if (!wired) {
    snprintf(reply, size, "Error: turn Bluetooth off from USB");
  } else if (!companion.setBluetoothEnabledPreference(false)) {
    snprintf(reply, size, "Error: Bluetooth preference save failed");
  } else {
    companion.cancelSerialResponseStream(&ble);
    companion.cancelSerialOperationsForRoute(&ble);
    routes.setBluetoothAutoEnable(false);
    routes.disableBluetooth();
    snprintf(reply, size, "OK - Bluetooth off (saved)");
  }
  return true;
}

#ifdef MESH_NATIVE_TRIAL
extern "C" void native_trial_stage(int step, int code);
extern "C" bool native_trial_watchdog;
#else
static void native_trial_stage(int, int) {}
#endif

static inline void serviceWatchdog() {
#ifdef MESH_NATIVE_TRIAL
  // The bench deadline must survive a stalled work queue.
  if (native_trial_watchdog) return;
#endif
  if (NRF_WDT->RUNSTATUS) mesh::nrf52_reload_watchdog();
}

static int startupFailure() {
  // A matching application hash does not guarantee compatible settings.
  // Keep the pinned return image reachable without formatting either volume.
  if (mesh_recovery_available(MESH_RECOVERY_SECURE) &&
      !mesh_recovery_available(MESH_RECOVERY_LEGACY)) {
    (void)mesh_recovery_request(MESH_RECOVERY_SECURE);
  }
  return 1;
}

int main() {
  serviceWatchdog();
  // Always keep recovery reachable if either existing filesystem fails.
  mesh::applyUsbDataLockAtBoot();
  int rc = mesh_recovery_init();
  native_trial_stage(1, rc);
  if (rc != 0 && !mesh_recovery_available(MESH_RECOVERY_LEGACY) &&
      !mesh_recovery_available(MESH_RECOVERY_SECURE)) return 1;
  rc = native_storage_init();
  native_trial_stage(2, rc);
  if (rc != 0) return startupFailure();
  store.begin();
  native_trial_stage(3, store.trialStorageReady() ? 0 : -1);
  if (!store.trialStorageReady()) return startupFailure();
  serviceWatchdog();
  mesh::wireless::control().begin(wireless);
  companion.begin(false, false);
  serviceWatchdog();
  const auto& prefs = *companion.getNodePrefs();
#if ENV_INCLUDE_GPS
  sensors.powersaving_enabled = prefs.powersaving_enabled;
  sensors.begin();
  companion.applyGpsPrefs();
#endif
  interval.load(store.getPrimaryFS(), timing);
  native_trial_stage(4, store.trialStorageReady() ? 0 : -EIO);
  if (!store.trialStorageReady()) return startupFailure();
  const bool wired = rc == 0 && usb.start();
  if (wired) routes.addInterface(InterfaceType::USB, &usb);
  const bool wanted = prefs.bluetooth_enabled &&
      !mesh::wireless::control().blocked(mesh::wireless::Bluetooth);
  const bool enabled = wanted && startBluetooth();
  native_trial_stage(5, wanted && !enabled ? (bleError ? bleError : -ENOTSUP) : 0);
  if (!wired && wanted && !enabled) return startupFailure();
  routes.addInterface(InterfaceType::Bluetooth, &ble);
  routes.setBluetoothAutoEnable(enabled);
  companion.startInterface(routes);
  if (radio_driver.configure(prefs.freq, prefs.bw, prefs.sf, prefs.cr, prefs.tx_power_dbm))
    companion.activateRadio();
  native_trial_stage(6, radio_driver.lastError());
  // OTAFIX retains its boot attempt just below this application's RAM.
  // Acknowledge only after the same healthy interval as the Arduino build.
  auto& attempt = *reinterpret_cast<volatile uint32_t*>(0x20006084u);
  const uint32_t started = millis();
  while (true) {
    serviceWatchdog();
    if (!radio_driver.lastError())
      mesh::ota::acknowledgeBoot(attempt, started, millis(), [] { return false; });
    rtc_clock.tick();
    usb.service(companion, routes);
    serviceBluetoothPower(millis());
    serviceIdentity(millis());
    timing.service(millis(), ble.hasPendingIO() || companion.hasActiveSerialTransfer(),
                   prefs.powersaving_enabled);
    routes.loop();
    companion.loop();
#if ENV_INCLUDE_GPS
    sensors.loop();
    nativeDisplayService(companion, ble.isConnected());
#endif
    mesh::wireless::control().service(millis());
    delay(1);
  }
}
