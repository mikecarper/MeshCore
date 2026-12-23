#include "SerialBLEInterface.h"
#include <helpers/CompanionBleTiming.h>
#include <helpers/BlePinBackoff.h>
#include "../BluetoothMac.h"
#include "../BluetoothTxPower.h"
#include "../CompanionFrameQueue.h"
#include "esp_mac.h"
#include "esp_bt.h"

#if defined(MESH_USE_NIMBLE_ARDUINO)
// NimBLE's public completion callback only supplies connection state. The
// private host build reports the original SMP reason before that callback.
extern "C" int mesh_ble_pairing_blocked() {
  return mesh::ble::pinBackoff().blocked(millis());
}
extern "C" void mesh_ble_pin_rejected(uint8_t reason) {
  mesh::ble::pinBackoff().rejected(reason, millis());
}
#endif
#if defined(MESH_BLUEDROID_BOND_PROTECTION) && MESH_BLUEDROID_BOND_PROTECTION
#if !defined(CONFIG_BLUEDROID_ENABLED) || defined(MESH_USE_NIMBLE_ARDUINO) || defined(CONFIG_NIMBLE_ENABLED)
#error "Bluedroid bond protection requires the patched Bluedroid stack"
#endif
// SDK callbacks run on Bluetooth tasks; defer shutdown to the loop task.
static std::atomic<bool> mesh_bl_narrow_failed{false};
extern "C" void mesh_bl_narrow_failure(void) {
  mesh_bl_narrow_failed.store(true, std::memory_order_release);
}
extern "C" int mesh_bl_narrow_pending(void) {
  return mesh_bl_narrow_failed.load(std::memory_order_acquire);
}
extern "C" void mesh_bl_narrow_reset_staging(void);
// An unresolved symbol is intentional if the matching SDK patch is absent.
extern "C" void mesh_bl_narrow_sdk_guard(void);
#endif
#if defined(MESH_USE_NIMBLE_ARDUINO)
#include "NimbleNonEvictingStore.h"
static NimbleNonEvictingStore mesh_nimble_store_policy;
#endif
#include <stdlib.h>
#include <new>
#if defined(CONFIG_BLUEDROID_ENABLED) && !defined(MESH_USE_NIMBLE_ARDUINO)
#include "esp_gap_ble_api.h"
#include "esp_bt_main.h"
#endif
#if MESH_BLE_USES_NIMBLE && !defined(MESH_USE_NIMBLE_ARDUINO)
#include <host/ble_store.h>
#include <nimble/nimble_port.h>
#endif

// Arduino 3.x relies on a library constructor to mark BLE as used before
// initArduino(), and that constructor ordering is not reliable with all link
// layouts/LTO combinations. A strong override keeps the controller memory
// available until SerialBLEInterface::begin(); Full Companion then reserves
// BLE controller/host memory before starting WiFi.
extern "C" bool bleInUse(void) {
  return true;
}

// See the following for generating UUIDs:
// https://www.uuidgenerator.net/

#define SERVICE_UUID           "6E400001-B5A3-F393-E0A9-E50E24DCCA9E" // UART service UUID
#define CHARACTERISTIC_UUID_RX "6E400002-B5A3-F393-E0A9-E50E24DCCA9E"
#define CHARACTERISTIC_UUID_TX "6E400003-B5A3-F393-E0A9-E50E24DCCA9E"

#define ADVERT_RESTART_DELAY  1000   // millis
#define BLE_BOND_PERSIST_TIMEOUT_MS 15000

#define BLE_POWER_RETRY_MS 1000
#define BLE_CACHE_HANDSHAKE_GRACE_MS 5000

#if !MESH_BLE_USES_NIMBLE
// Bluedroid's BLEService registers its std::map<BLECharacteristic*, ...> in
// pointer order. Separate allocations can reverse TX/RX after a host restart,
// invalidating a bonded phone's cached value/CCCD handles. Members of one
// holder have a fixed address order, so retain the original TX-first layout.
struct SerialBLEInterface::OrderedGattCharacteristics {
  BLECharacteristic tx;
  BLECharacteristic rx;
  OrderedGattCharacteristics(uint32_t tx_properties, uint32_t rx_properties)
      : tx(CHARACTERISTIC_UUID_TX, tx_properties),
        rx(CHARACTERISTIC_UUID_RX, rx_properties) {}
};
#endif

#if MESH_BLE_AUTO_CACHE_REFRESH
std::atomic<SerialBLEInterface*> SerialBLEInterface::_cacheEventOwner{nullptr};

// IDF's queued attribute-table request copies these pointers, not their bytes.
// Keep every referenced value alive through its asynchronous callback.
static uint16_t cachePrimaryServiceUuid = ESP_GATT_UUID_PRI_SERVICE;
static uint8_t cacheMarkerUuid[16] = {
  0x91, 0x6a, 0x63, 0x7d, 0x2d, 0x1b, 0x44, 0x96,
  0x99, 0x61, 0x53, 0x43, 0x4d, 0x43, 0x00, 0x01
};
static const esp_gatts_attr_db_t cacheMarkerAttributes[] = {{
  {ESP_GATT_AUTO_RSP},
  {ESP_UUID_LEN_16, reinterpret_cast<uint8_t*>(&cachePrimaryServiceUuid),
   ESP_GATT_PERM_READ, sizeof(cacheMarkerUuid), sizeof(cacheMarkerUuid),
   cacheMarkerUuid}
}};

void SerialBLEInterface::installCacheGattHandler() {
  SerialBLEInterface* expected = nullptr;
  if (!_cacheEventOwner.compare_exchange_strong(expected, this)) return;
  _previousGattsHandler = BLEDevice::m_customGattsHandler;
  BLEDevice::setCustomGattsHandler(cacheGattEvent);
}

void SerialBLEInterface::retireCacheGattHandler() {
  // The host is quiescent before this runs; no callback can still own us.
  if (_cacheEventOwner.load(std::memory_order_acquire) != this) return;
  if (BLEDevice::m_customGattsHandler == cacheGattEvent)
    BLEDevice::setCustomGattsHandler(_previousGattsHandler);
  _cacheEventOwner.store(nullptr, std::memory_order_release);
  _cacheConnected.store(false, std::memory_order_release);
  _cacheAuthenticated.store(false, std::memory_order_release);
  _cacheConnection.store(0, std::memory_order_release);
  _cacheNusVerifiedConnection.store(0, std::memory_order_release);
  _cacheOperation.store(CacheOperation::None, std::memory_order_release);
  _cacheEvent.store(CacheOperation::None, std::memory_order_release);
  _cacheGattsIf = ESP_GATT_IF_NONE;
  _cacheMarker = CacheMarker::Absent;
  _cacheMarkerHandle = 0;
  _cacheStalled = false;
  _cacheAttemptConnection = _cacheEncryptedConnection = 0;
  _cacheAuthenticatedConnection = _cacheAuthenticatedAt = 0;
  _cacheTriggeredConnection = _cacheOperationConnection = 0;
  _cacheFailures = 0;
}

void SerialBLEInterface::cacheGattEvent(esp_gatts_cb_event_t event,
    esp_gatt_if_t gatts_if, esp_ble_gatts_cb_param_t* param) {
  SerialBLEInterface* owner = _cacheEventOwner.load(std::memory_order_acquire);
  if (owner == nullptr) return;
  if (owner->_previousGattsHandler != nullptr
      && owner->_previousGattsHandler != cacheGattEvent)
    owner->_previousGattsHandler(event, gatts_if, param);
  if (owner->_callbacksEnabled.load(std::memory_order_acquire) && param != nullptr)
    owner->handleCacheGattEvent(event, gatts_if, param);
}

void SerialBLEInterface::handleCacheGattEvent(esp_gatts_cb_event_t event,
    esp_gatt_if_t gatts_if, esp_ble_gatts_cb_param_t* param) {
  if (event == ESP_GATTS_CONNECT_EVT) {
    if (!_cacheConnected.load(std::memory_order_acquire)) {
      _cacheGattsIf = gatts_if;
      for (size_t i = 0; i < sizeof(param->connect.remote_bda); ++i)
        _cacheRemoteAddress[i].store(param->connect.remote_bda[i], std::memory_order_relaxed);
      _cacheAuthenticated.store(false, std::memory_order_release);
      _cacheConnection.fetch_add(1, std::memory_order_release);
      _cacheConnected.store(true, std::memory_order_release);
    }
    return;
  }
  if (gatts_if != _cacheGattsIf) return;
  if (event == ESP_GATTS_DISCONNECT_EVT) {
    _cacheConnected.store(false, std::memory_order_release);
    _cacheAuthenticated.store(false, std::memory_order_release);
    return;
  }
  CacheOperation completed;
  bool succeeded;
  uint16_t handle = 0;
  if (event == ESP_GATTS_CREAT_ATTR_TAB_EVT) {
    if (param->add_attr_tab.svc_inst_id != 0
        || param->add_attr_tab.svc_uuid.len != ESP_UUID_LEN_128
        || memcmp(param->add_attr_tab.svc_uuid.uuid.uuid128, cacheMarkerUuid,
                  sizeof(cacheMarkerUuid)) != 0) return;
    completed = CacheOperation::Create;
    succeeded = param->add_attr_tab.status == ESP_GATT_OK
        && param->add_attr_tab.num_handle == 1
        && param->add_attr_tab.handles != nullptr;
    if (succeeded) {
      handle = param->add_attr_tab.handles[0];
      succeeded = handle != 0;
    }
    if (!succeeded && param->add_attr_tab.status == ESP_GATT_OK)
      handle = UINT16_MAX; // Unknown successful allocation: do not create another.
  } else if (event == ESP_GATTS_START_EVT) {
    completed = CacheOperation::Start;
    handle = param->start.service_handle;
    succeeded = param->start.status == ESP_GATT_OK;
  } else if (event == ESP_GATTS_DELETE_EVT) {
    completed = CacheOperation::Delete;
    handle = param->del.service_handle;
    succeeded = param->del.status == ESP_GATT_OK;
  } else return;
  if (_cacheOperation.load(std::memory_order_acquire) != completed) return;
  if (completed != CacheOperation::Create && handle != _cacheMarkerHandle) return;
  CacheOperation expected = completed;
  if (!_cacheOperation.compare_exchange_strong(expected, CacheOperation::Completing))
    return; // Duplicate/unrelated callbacks must not advance the next action.
  _cacheEventHandle = handle; // Copy; IDF releases the handles array on return.
  _cacheEventSucceeded = succeeded;
  _cacheEvent.store(completed, std::memory_order_release);
}

void SerialBLEInterface::serviceGattCacheRefresh(uint32_t now) {
  if (_cacheEventOwner.load(std::memory_order_acquire) != this) return;
  const CacheOperation event = _cacheEvent.exchange(
      CacheOperation::None, std::memory_order_acq_rel);
  if (event != CacheOperation::None) {
    if (_cacheEventSucceeded) {
      if (event == CacheOperation::Create) {
        _cacheMarkerHandle = _cacheEventHandle;
        _cacheMarker = CacheMarker::Created;
      } else {
        _cacheMarker = event == CacheOperation::Start
            ? CacheMarker::Started : CacheMarker::Absent;
        // The SDK accepted an AUTO database change, NOT an ATT acknowledgement.
        // Only real client rediscovery/NUS traffic can prove cache recovery.
        _cacheTriggeredConnection = _cacheOperationConnection;
      }
    } else {
      ++_cacheFailures;
      _cacheLastAttempt = now; // Back off known failures, not successful progress.
      if (event == CacheOperation::Create && _cacheEventHandle == UINT16_MAX)
        _cacheStalled = true;
    }
    _cacheOperation.store(CacheOperation::None, std::memory_order_release);
  }
  if (_cacheOperation.load(std::memory_order_acquire) != CacheOperation::None) {
    if (mesh::bleElapsedAtLeast(now, _cacheOperationStarted, 5000))
      _cacheStalled = true; // Never duplicate an accepted operation of unknown outcome.
    return;
  }
  if (_cacheStalled || !_cacheConnected.load(std::memory_order_acquire)) return;
  const uint32_t connection = _cacheConnection.load(std::memory_order_acquire);
  if (_cacheAttemptConnection != connection) {
    _cacheAttemptConnection = connection;
    _cacheFailures = 0;
    _cacheLastAttempt = now - BLE_POWER_RETRY_MS;
  }
  if (_cacheFailures >= 3
      || !mesh::bleElapsedAtLeast(now, _cacheLastAttempt, BLE_POWER_RETRY_MS)) return;
  uint8_t remote[6];
  for (size_t i = 0; i < sizeof(remote); ++i)
    remote[i] = _cacheRemoteAddress[i].load(std::memory_order_relaxed);
  if (!_cacheConnected.load(std::memory_order_acquire)
      || _cacheConnection.load(std::memory_order_acquire) != connection) return;
  if (_cacheEncryptedConnection != connection) {
    if (!_cacheAuthenticated.load(std::memory_order_acquire)
        && mesh::ble::pinBackoff().blocked(now)) return;
    _cacheLastAttempt = now;
    // A stale cached handle can fail before its security permissions are
    // consulted. Request the same existing MITM security independently of NUS.
    if (esp_ble_set_encryption(remote, ESP_BLE_SEC_ENCRYPT_MITM) == ESP_OK) {
      _cacheEncryptedConnection = connection;
      _cacheLastAttempt = now - BLE_POWER_RETRY_MS;
    } else ++_cacheFailures;
    return;
  }
  if (!_cacheAuthenticated.load(std::memory_order_acquire)) return;
  if (_cacheAuthenticatedConnection != connection) {
    _cacheAuthenticatedConnection = connection;
    _cacheAuthenticatedAt = now;
  }
  if (_cacheNusVerifiedConnection.load(std::memory_order_acquire) == connection) {
    _cacheTriggeredConnection = connection;
  }
  if (_cacheTriggeredConnection == connection) return;
  // A database change invalidates characteristics the client just discovered.
  // Give the authenticated link time to prove its current NUS handles first;
  // genuinely stale clients still get the bounded cache recovery below.
  if (!mesh::bleElapsedAtLeast(now, _cacheAuthenticatedAt,
                              BLE_CACHE_HANDSHAKE_GRACE_MS)) return;
  _cacheLastAttempt = _cacheOperationStarted = now;
  _cacheOperationConnection = connection;
  const CacheOperation operation = _cacheMarker == CacheMarker::Absent
      ? CacheOperation::Create : (_cacheMarker == CacheMarker::Created
          ? CacheOperation::Start : CacheOperation::Delete);
  _cacheOperation.store(operation, std::memory_order_release);
  esp_err_t result;
  if (operation == CacheOperation::Create)
    result = esp_ble_gatts_create_attr_tab(cacheMarkerAttributes, _cacheGattsIf, 1, 0);
  else if (operation == CacheOperation::Start)
    result = esp_ble_gatts_start_service(_cacheMarkerHandle);
  else result = esp_ble_gatts_delete_service(_cacheMarkerHandle);
  if (result != ESP_OK) {
    _cacheOperation.store(CacheOperation::None, std::memory_order_release);
    ++_cacheFailures;
  } else {
    // Completion events serialize the successful phases; no timer is needed.
    _cacheLastAttempt = now - BLE_POWER_RETRY_MS;
  }
}
#endif

static bool stopBluetoothController() {
  if (esp_bt_controller_get_status() == ESP_BT_CONTROLLER_STATUS_ENABLED
      && esp_bt_controller_disable() != ESP_OK) return false;
  if (esp_bt_controller_get_status() == ESP_BT_CONTROLLER_STATUS_INITED
      && esp_bt_controller_deinit() != ESP_OK) return false;
  return esp_bt_controller_get_status() == ESP_BT_CONTROLLER_STATUS_IDLE;
}

#if !defined(MESH_USE_NIMBLE_ARDUINO)
// The newer wrapper owns its private service objects (the pinned 3.3.11
// ownership repair is build-local in esp32_ble_lifecycle_fix.py). Select this
// at compile time: a runtime if still compiles an inaccessible destructor.
// Both wrappers leave our known NUS characteristics/descriptors app-owned.
template <typename Device, typename Service>
static auto cleanupBluetoothService(Service*, int)
    -> decltype(Device::getServer(), bool()) { return true; }
template <typename Device, typename Service>
static bool cleanupBluetoothService(Service* service, ...) {
  delete service;
  return false;
}
#endif

void SerialBLEInterface::forgetGattPointers() {
  pServer = NULL;
  pService = NULL;
  pTxCharacteristic = NULL;
  pRxCharacteristic = NULL;
#if !defined(MESH_USE_NIMBLE_ARDUINO)
  pTxDescriptor = NULL;
#endif
}

bool SerialBLEInterface::stopBluetoothStack() {
  _callbacksEnabled.store(false, std::memory_order_release);
#if defined(MESH_USE_NIMBLE_ARDUINO)
  // clearAll is OBJECT ownership, not bond storage. Stop first without
  // deleting objects: a failed stop must leave callback targets valid.
  if (!BLEDevice::deinit(false)) return false;
  if (!stopBluetoothController()) return false;
  BLEDevice::deinit(true);
  forgetGattPointers();
  _advertisingConfigured = false;
#else
#if defined(CONFIG_BLUEDROID_ENABLED)
  // Stop callback dispatch before the newer wrapper deletes its server.
  // Never release controller memory: Bluetooth on must work in this boot.
  if (esp_bluedroid_get_status() == ESP_BLUEDROID_STATUS_ENABLED
      && esp_bluedroid_disable() != ESP_OK) return false;
  if (esp_bluedroid_get_status() == ESP_BLUEDROID_STATUS_INITIALIZED
      && esp_bluedroid_deinit() != ESP_OK) return false;
#elif defined(CONFIG_NIMBLE_ENABLED)
  if (!_nativeHostStopped && BLEDevice::getInitialized()) {
    if (nimble_port_stop() != 0) return false;
    _nativeHostStopped = true;
  }
#endif
#if defined(CONFIG_BLUEDROID_ENABLED)
  if (!stopBluetoothController()) return false;
#endif
#if MESH_BLE_AUTO_CACHE_REFRESH
  retireCacheGattHandler();
#endif
  BLEDevice::deinit(false);
  delete pTxDescriptor;
#if !MESH_BLE_USES_NIMBLE
  delete _orderedCharacteristics;
  _orderedCharacteristics = nullptr;
#else
  delete pRxCharacteristic;
  delete pTxCharacteristic;
#endif
  const bool owns_server = cleanupBluetoothService<BLEDevice>(pService, 0);
  pTxDescriptor = NULL;
  pRxCharacteristic = pTxCharacteristic = NULL;
  pService = NULL;
  if (owns_server) {
    pServer = NULL;
    _advertisingConfigured = false;
  }
  if (!stopBluetoothController()) return false;
#endif
  return true;
}

#if !defined(MESH_USE_NIMBLE_ARDUINO)
static void clearStoredBluetoothBonds() {
#if MESH_BLE_USES_NIMBLE
  const int result = ble_store_clear();
  if (result != 0) {
    BLE_DEBUG_PRINTLN("Could not clear NimBLE bonds: %d", result);
  }
#else
  int count = esp_ble_get_bond_device_num();
  if (count <= 0) return;

  esp_ble_bond_dev_t* devices = static_cast<esp_ble_bond_dev_t*>(
      calloc(count, sizeof(esp_ble_bond_dev_t)));
  if (devices == NULL) {
    BLE_DEBUG_PRINTLN("Could not allocate Bluetooth bond list");
    return;
  }
  if (esp_ble_get_bond_device_list(&count, devices) != ESP_OK) {
    BLE_DEBUG_PRINTLN("Could not read Bluetooth bond list");
    free(devices);
    return;
  }
  for (int i = 0; i < count; i++) {
    if (esp_ble_remove_bond_device(devices[i].bd_addr) != ESP_OK) {
      BLE_DEBUG_PRINTLN("Could not remove Bluetooth bond %d", i);
    }
  }
  free(devices);
#endif
}

#endif

static bool bluetoothPeersEqual(
    const mesh::companion::BluetoothPeerIdentity& lhs,
    const mesh::companion::BluetoothPeerIdentity& rhs) {
  return lhs.type == rhs.type
      && memcmp(lhs.address, rhs.address, sizeof(lhs.address)) == 0;
}

void SerialBLEInterface::noteSuccessfulConnection(
    const mesh::companion::BluetoothPeerIdentity& peer) {
  if (_stealth_pair_once) {
    _advertisingSuppressed.store(true, std::memory_order_release);
    _adv_restart_pending = false;
  }

  if (!_successfulConnectionPending.load(std::memory_order_acquire)) {
    _successfulPeer = peer;
    _successfulConnectionStarted.store(
        (uint32_t)millis(), std::memory_order_relaxed);
    _successfulConnectionPending.store(true, std::memory_order_release);
  }
}

#if MESH_BLE_USES_NIMBLE
static void bluetoothPeerFromNimbleAddress(
    const ble_addr_t& address,
    mesh::companion::BluetoothPeerIdentity& peer) {
  peer.type = (address.type & 0x01u) == BLE_ADDR_PUBLIC
      ? mesh::companion::BLUETOOTH_PEER_ADDRESS_PUBLIC
      : mesh::companion::BLUETOOTH_PEER_ADDRESS_RANDOM;
  for (size_t i = 0; i < mesh::companion::BLUETOOTH_MAC_BYTES; i++) {
    peer.address[i] = address.val[
        mesh::companion::BLUETOOTH_MAC_BYTES - 1 - i];
  }
}

static ble_addr_t nimbleAddressFromBluetoothPeer(
    const mesh::companion::BluetoothPeerIdentity& peer) {
  ble_addr_t address = {};
  address.type =
      peer.type == mesh::companion::BLUETOOTH_PEER_ADDRESS_PUBLIC
          ? BLE_ADDR_PUBLIC
          : BLE_ADDR_RANDOM;
  for (size_t i = 0; i < mesh::companion::BLUETOOTH_MAC_BYTES; i++) {
    address.val[i] = peer.address[
        mesh::companion::BLUETOOTH_MAC_BYTES - 1 - i];
  }
  return address;
}

static bool nimbleBondExistsForPeer(
    const mesh::companion::BluetoothPeerIdentity& peer) {
#if defined(MESH_USE_NIMBLE_ARDUINO)
  return BLEDevice::isBonded(BLEAddress(nimbleAddressFromBluetoothPeer(peer)));
#else
  ble_addr_t bonded_peers[8];
  int count = 0;
  if (ble_store_util_bonded_peers(
          bonded_peers, &count,
          sizeof(bonded_peers) / sizeof(bonded_peers[0])) != 0) {
    return false;
  }
  for (int i = 0; i < count; i++) {
    mesh::companion::BluetoothPeerIdentity candidate;
    bluetoothPeerFromNimbleAddress(bonded_peers[i], candidate);
    if (bluetoothPeersEqual(candidate, peer)) return true;
  }
  return false;
#endif
}
#else
static void bluetoothPeerFromBluedroidBond(
    const esp_ble_bond_dev_t& bond, uint8_t fallback_type,
    mesh::companion::BluetoothPeerIdentity& peer) {
  const bool has_identity =
      (bond.bond_key.key_mask & ESP_LE_KEY_PID) != 0;
  const uint8_t* address = has_identity
      ? bond.bond_key.pid_key.static_addr
      : bond.bd_addr;
  const uint8_t address_type = has_identity
      ? bond.bond_key.pid_key.addr_type
      : fallback_type;
  peer.type = address_type == BLE_ADDR_TYPE_PUBLIC
      ? mesh::companion::BLUETOOTH_PEER_ADDRESS_PUBLIC
      : mesh::companion::BLUETOOTH_PEER_ADDRESS_RANDOM;
  memcpy(peer.address, address, sizeof(peer.address));
}

static bool findBluedroidBondedPeer(
    const mesh::companion::BluetoothPeerIdentity& requested,
    mesh::companion::BluetoothPeerIdentity& resolved) {
  int count = esp_ble_get_bond_device_num();
  if (count <= 0) return false;

  // ESP-IDF 4.4 ORs key bits into the caller's buffer. A stale PID bit
  // selects a nonexistent identity instead of the saved device address
  // and makes stealth mode discard a valid peer after a host restart.
  esp_ble_bond_dev_t* devices = static_cast<esp_ble_bond_dev_t*>(
      calloc(count, sizeof(esp_ble_bond_dev_t)));
  if (devices == NULL) return false;
  if (esp_ble_get_bond_device_list(&count, devices) != ESP_OK) {
    free(devices);
    return false;
  }

  bool found = false;
  for (int i = 0; i < count; i++) {
    mesh::companion::BluetoothPeerIdentity candidate;
    bluetoothPeerFromBluedroidBond(
        devices[i],
        requested.type == mesh::companion::BLUETOOTH_PEER_ADDRESS_PUBLIC
            ? BLE_ADDR_TYPE_PUBLIC
            : BLE_ADDR_TYPE_RANDOM,
        candidate);
    if (bluetoothPeersEqual(candidate, requested)
        || memcmp(devices[i].bd_addr, requested.address,
                  sizeof(requested.address)) == 0
        || count == 1) {
      resolved = candidate;
      found = mesh::companion::isValidBluetoothPeerIdentity(resolved);
      break;
    }
  }
  free(devices);
  return found;
}
#endif

bool SerialBLEInterface::resolveSuccessfulPeer(
    mesh::companion::BluetoothPeerIdentity& peer) const {
#if MESH_BLE_USES_NIMBLE
  if (!mesh::companion::isValidBluetoothPeerIdentity(_successfulPeer)
      || !nimbleBondExistsForPeer(_successfulPeer)) {
    return false;
  }
  peer = _successfulPeer;
  return true;
#else
  if (!mesh::companion::isValidBluetoothPeerIdentity(_successfulPeer)) {
    return false;
  }
  return findBluedroidBondedPeer(_successfulPeer, peer);
#endif
}

bool SerialBLEInterface::configureBondedOnlyAdvertising(
    const mesh::companion::BluetoothPeerIdentity& peer,
    bool require_stored_bond) {
  if (!mesh::companion::isValidBluetoothPeerIdentity(peer)
      || pServer == NULL) {
    return false;
  }

#if MESH_BLE_USES_NIMBLE
  if (require_stored_bond && !nimbleBondExistsForPeer(peer)) {
    requestBondedOnlyRecovery("saved peer bond is unavailable");
    return false;
  }
  const ble_addr_t native_peer = nimbleAddressFromBluetoothPeer(peer);
  if (ble_gap_wl_set(&native_peer, 1) != 0) {
    requestBondedOnlyRecovery("could not set NimBLE allowlist");
    return false;
  }
#else
  if (require_stored_bond) {
    mesh::companion::BluetoothPeerIdentity resolved;
    if (!findBluedroidBondedPeer(peer, resolved)
        || !bluetoothPeersEqual(peer, resolved)) {
      requestBondedOnlyRecovery("saved peer bond is unavailable");
      return false;
    }
  }
  esp_bd_addr_t native_peer;
  memcpy(native_peer, peer.address, sizeof(native_peer));
  const esp_ble_wl_addr_type_t address_type =
      peer.type == mesh::companion::BLUETOOTH_PEER_ADDRESS_PUBLIC
          ? BLE_WL_ADDR_TYPE_PUBLIC
          : BLE_WL_ADDR_TYPE_RANDOM;
  // The Bluedroid API adds one entry at a time. Replace any controller state
  // left by an older mode/session so the requested peer is genuinely the only
  // address allowed to scan or connect.
  if (esp_ble_gap_clear_whitelist() != ESP_OK) {
    requestBondedOnlyRecovery("could not clear Bluedroid allowlist");
    return false;
  }
  if (esp_ble_gap_update_whitelist(true, native_peer, address_type)
      != ESP_OK) {
    requestBondedOnlyRecovery("could not set Bluedroid allowlist");
    return false;
  }
#endif

  BLEAdvertising* advertising = pServer->getAdvertising();
  if (advertising == NULL) {
    requestBondedOnlyRecovery("Bluetooth advertising is unavailable");
    return false;
  }
  advertising->stop();
  BLEAdvertisementData minimal_advertisement;
#if defined(MESH_USE_NIMBLE_ARDUINO)
  minimal_advertisement.setFlags(BLE_HS_ADV_F_BREDR_UNSUP);
  advertising->enableScanResponse(false);
#else
  minimal_advertisement.setFlags(ESP_BLE_ADV_FLAG_BREDR_NOT_SPT);
  advertising->setScanResponse(false);
#endif
  advertising->setScanFilter(true, true);
  advertising->setAdvertisementData(minimal_advertisement);

  _bonded_only = true;
  _bondedPeer = peer;
  _hasBondedPeer = true;
  _stealth_pair_once = false;
  _advertisingSuppressed.store(false, std::memory_order_release);
  _adv_restart_pending = false;
  if (_isEnabled && pServer->getConnectedCount() == 0) {
    advertising->start();
  }
  return true;
}

void SerialBLEInterface::requestBondedOnlyRecovery(const char* cause) {
  BLE_DEBUG_PRINTLN("SerialBLEInterface: stealth recovery required (%s)",
                    cause);
  _bonded_only = true;
  _stealth_pair_once = false;
  _advertisingSuppressed.store(true, std::memory_order_release);
  _bondedOnlyRecoveryPending.store(true, std::memory_order_release);
  _adv_restart_pending = false;
  if (pServer != NULL && pServer->getAdvertising() != NULL) {
    pServer->getAdvertising()->stop();
  }
}

bool SerialBLEInterface::advertisingAllowed() const {
  return _isEnabled
      && !_advertisingSuppressed.load(std::memory_order_acquire)
      && !_bondedOnlyRecoveryPending.load(std::memory_order_acquire);
}

bool SerialBLEInterface::setPin(uint32_t pin_code) {
  if (pin_code > 999999) return false;
#if defined(MESH_BLUEDROID_BOND_PROTECTION) && MESH_BLUEDROID_BOND_PROTECTION
  if (mesh_bl_narrow_pending()) return false;
#endif
  if (_stackActive && !_shutdownPending) {
#if defined(MESH_USE_NIMBLE_ARDUINO)
    // The pairing callback reads _pin_code directly. Keep NimBLE's sentinel
    // unchanged so the callback continues to provide the actual passkey.
#elif defined(CONFIG_NIMBLE_ENABLED)
    BLESecurity sec;
    sec.setPassKey(true, pin_code);
#elif defined(CONFIG_BLUEDROID_ENABLED)
    // Unlike BLESecurity::setStaticPIN(), this does not change authentication
    // mode or other security options, and lets us detect a controller error.
    if (esp_ble_gap_set_security_param(ESP_BLE_SM_SET_STATIC_PASSKEY,
                                      &pin_code, sizeof(pin_code)) != ESP_OK)
      return false;
#else
    return false;
#endif
  }
  _pin_code.store(pin_code, std::memory_order_release);
  return true;
}

bool SerialBLEInterface::begin(const char* prefix, const char* name,
                               uint32_t pin_code,
                               const uint8_t* custom_address,
                               bool clear_bonds, bool stealth_pair_once,
                               const mesh::companion::BluetoothPeerIdentity*
                                   bonded_only_peer) {
  if (_stackActive || _shutdownPending) return false;
  _pin_code = pin_code;
  _hasBondedPeer = false;
  _successfulConnectionPending.store(false, std::memory_order_release);
  _successfulConnectionStarted.store(0, std::memory_order_relaxed);
  _bondedOnlyRecoveryPending.store(false, std::memory_order_release);
  _advertisingSuppressed.store(false, std::memory_order_release);
  _successfulPeer = mesh::companion::BluetoothPeerIdentity();
  _stealth_pair_once = stealth_pair_once;
  _bonded_only = false;

  if (custom_address != nullptr
      && !mesh::companion::isValidBluetoothMac(custom_address)) {
    BLE_DEBUG_PRINTLN("Custom Bluetooth MAC is invalid");
    return false;
  }

  char resolved_name[32];
  const char* suffix = name;
  if (strcmp(name, "@@MAC") == 0) {
    uint8_t addr[8];
    memset(addr, 0, sizeof(addr));
    esp_efuse_mac_get_default(addr);
    snprintf(resolved_name, sizeof(resolved_name),
             "%02X%02X%02X%02X%02X%02X",
             addr[5], addr[4], addr[3], addr[2], addr[1], addr[0]);
    suffix = resolved_name;
  }
  char dev_name[32+16];
  const int dev_name_len = snprintf(dev_name, sizeof(dev_name), "%s%s",
                                    prefix, suffix);
  if (dev_name_len < 0 || dev_name_len >= (int)sizeof(dev_name)) {
    BLE_DEBUG_PRINTLN("Bluetooth device name is too long");
    return false;
  }

  memcpy(_deviceName, dev_name, dev_name_len + 1);
  _hasCustomAddress = custom_address != nullptr;
  if (_hasCustomAddress) {
    memcpy(_customAddress, custom_address, sizeof(_customAddress));
  }
  if (bonded_only_peer != nullptr) {
    _bondedPeer = *bonded_only_peer;
    _hasBondedPeer = true;
    _bonded_only = true;
  }
  _configured = true;
  if (startBluetoothStack(clear_bonds)) return true;
  servicePowerState();
  return false;
}

bool SerialBLEInterface::startBluetoothStack(bool clear_bonds) {
#if defined(MESH_BLUEDROID_BOND_PROTECTION) && MESH_BLUEDROID_BOND_PROTECTION
  mesh_bl_narrow_sdk_guard();
#endif
  const char* dev_name = _deviceName;
  const uint8_t* custom_address = _hasCustomAddress ? _customAddress : nullptr;
  const uint32_t pin_code = _pin_code.load(std::memory_order_acquire);
  // A failed start can have partially initialized the controller. Keep the
  // shutdown gate closed until servicePowerState() has cleaned it up.
  _stackActive = true;
  _nativeHostStopped = false;
  _callbacksEnabled.store(false, std::memory_order_release);
  // Reject bond-store overflow instead of evicting a saved peer.
#if defined(MESH_USE_NIMBLE_ARDUINO)
  BLEDevice::setDeviceCallbacks(&mesh_nimble_store_policy);
#endif
  // Create the BLE Device
#if MESH_BLE_USES_NIMBLE
  if (!BLEDevice::init(dev_name)) {
    BLE_DEBUG_PRINTLN("BLEDevice::init failed");
    _isEnabled = _enableRequested = false;
    _shutdownPending = true;
    return false;
  }
#else
  // Arduino-ESP32 2.x Bluedroid exposes a void init(). Its first observable
  // failure is a null server below, which is handled without dereferencing it.
  BLEDevice::init(dev_name);
#if defined(CONFIG_BLUEDROID_ENABLED)
  if (esp_bt_controller_get_status() != ESP_BT_CONTROLLER_STATUS_ENABLED
      || esp_bluedroid_get_status() != ESP_BLUEDROID_STATUS_ENABLED) {
    _isEnabled = _enableRequested = false;
    _shutdownPending = true;
    return false;
  }
#endif
#endif

#if defined(MESH_USE_NIMBLE_ARDUINO)
  if (clear_bonds && !BLEDevice::deleteAllBonds()) {
    BLE_DEBUG_PRINTLN("Could not clear NimBLE bonds for the new identity");
    _isEnabled = _enableRequested = false;
    _shutdownPending = true;
    return false;
  }
#else
  if (clear_bonds) clearStoredBluetoothBonds();
#endif

#if MESH_BLE_USES_NIMBLE
  if (custom_address != nullptr) {
    uint8_t native_address[mesh::companion::BLUETOOTH_MAC_BYTES];
    for (size_t i = 0; i < mesh::companion::BLUETOOTH_MAC_BYTES; i++) {
      native_address[i] = custom_address[
          mesh::companion::BLUETOOTH_MAC_BYTES - 1 - i];
    }
    if (!BLEDevice::setOwnAddr(native_address)
        || !BLEDevice::setOwnAddrType(BLE_OWN_ADDR_RANDOM)) {
      BLE_DEBUG_PRINTLN("Custom Bluetooth MAC setup failed");
      _isEnabled = _enableRequested = false;
      _shutdownPending = true;
      return false;
    }
  }
#if defined(MESH_USE_NIMBLE_ARDUINO)
  else if (!BLEDevice::setOwnAddrType(BLE_OWN_ADDR_PUBLIC)) {
    _isEnabled = _enableRequested = false;
    _shutdownPending = true;
    return false;
  }
#endif
#endif

#if !defined(MESH_USE_NIMBLE_ARDUINO)
  BLEDevice::setSecurityCallbacks(this);
#endif
  // ATT notifications consume three bytes of the negotiated MTU. Reserve
  // that overhead so a MAX_FRAME_SIZE protocol frame fits without truncation.
  BLEDevice::setMTU(MAX_FRAME_SIZE + 3);

#if defined(MESH_USE_NIMBLE_ARDUINO)
  // NimBLE-Arduino 2.5.1 bypasses onPassKeyDisplay() for a non-default
  // static passkey. Keep its callback sentinel here: our callback returns
  // the actual random/saved _pin_code and also wakes the pairing display.
  // This does not change the PIN used on air or weaken authentication.
  BLEDevice::setSecurityPasskey(123456);
  BLEDevice::setSecurityIOCap(BLE_HS_IO_DISPLAY_ONLY);
  BLEDevice::setSecurityAuth(true, true, true);
#else
  BLESecurity  sec;
#if MESH_BLE_USES_NIMBLE
  sec.setPassKey(true, pin_code);
  // A passkey alone does not provide MITM protection when the controller's
  // default capability is NoInputNoOutput: the peers can silently fall back
  // to Just Works and create an unauthenticated bond. The Companion displays
  // (or otherwise publishes) this PIN for entry on the phone/host, so declare
  // the peripheral as DisplayOnly and force the passkey-entry association.
  sec.setCapability(ESP_IO_CAP_OUT);
  sec.setAuthenticationMode(true, true, true);
#else
  sec.setStaticPIN(pin_code);
  sec.setCapability(ESP_IO_CAP_OUT);
  sec.setAuthenticationMode(ESP_LE_AUTH_REQ_SC_MITM_BOND);
#endif
#endif

  const int8_t dbm = mesh::bletx::configured(mesh::bletx::preference());
  const auto level = static_cast<esp_power_level_t>(
      dbm == 20 ? mesh::bletx::levelCount - 1 : (dbm - mesh::bletx::levels[0]) / 3);
  if (esp_ble_tx_power_set(ESP_BLE_PWR_TYPE_DEFAULT, level) != ESP_OK) {
    BLE_DEBUG_PRINTLN("Could not apply BLE TX power");
  }
  const bool advertising_power_set = esp_ble_tx_power_set(ESP_BLE_PWR_TYPE_ADV, level) == ESP_OK;
  mesh::bletx::advertisingPower().store(advertising_power_set ? dbm : mesh::bletx::AdvertisingPowerUnknown);
  (void)esp_ble_tx_power_set(ESP_BLE_PWR_TYPE_SCAN, level);

  // Create the BLE Server
#if !defined(MESH_USE_NIMBLE_ARDUINO)
  BLEServer* retired_server = pServer;
#endif
  pServer = BLEDevice::createServer();
#if !defined(MESH_USE_NIMBLE_ARDUINO)
  // createServer has replaced the legacy library's static callback pointer.
  // Its old server can now be freed, without ever exposing a dangling one.
  delete retired_server;
#endif
  if (pServer == NULL) {
    BLE_DEBUG_PRINTLN("BLEDevice::createServer failed");
    _isEnabled = _enableRequested = false;
    _shutdownPending = true;
    return false;
  }
#if defined(MESH_USE_NIMBLE_ARDUINO)
  // The interface is owned by the application, not by the NimBLE server.
  pServer->setCallbacks(this, false);
  pServer->advertiseOnDisconnect(false);
#else
  pServer->setCallbacks(this);
#endif

#if !MESH_BLE_USES_NIMBLE
  if (custom_address != nullptr) {
    esp_bd_addr_t native_address;
    memcpy(native_address, custom_address, sizeof(native_address));
    // Arduino-ESP32 2.x returns void here, while newer Bluedroid wrappers
    // return bool. Both configure the advertising address type and report any
    // controller failure through the BLE library log.
    pServer->getAdvertising()->setDeviceAddress(
        native_address, BLE_ADDR_TYPE_RANDOM);
  }
#endif

  // Create the BLE Service
  pService = pServer->createService(SERVICE_UUID);
  if (pService == NULL) {
    BLE_DEBUG_PRINTLN("BLEServer::createService failed");
    _isEnabled = _enableRequested = false;
    _shutdownPending = true;
    return false;
  }

  // Create a BLE Characteristic
#if defined(MESH_USE_NIMBLE_ARDUINO)
  uint32_t tx_properties = NIMBLE_PROPERTY::READ | NIMBLE_PROPERTY::NOTIFY |
                           NIMBLE_PROPERTY::READ_AUTHEN;
  uint32_t rx_properties = NIMBLE_PROPERTY::WRITE | NIMBLE_PROPERTY::WRITE_AUTHEN;
#else
  uint32_t tx_properties = BLECharacteristic::PROPERTY_READ |
                           BLECharacteristic::PROPERTY_NOTIFY;
  uint32_t rx_properties = BLECharacteristic::PROPERTY_WRITE;
#if MESH_BLE_USES_NIMBLE
  // NimBLE ignores setAccessPermissions(). Authentication requirements must
  // be part of the characteristic properties instead.
  tx_properties |= BLECharacteristic::PROPERTY_READ_AUTHEN;
  rx_properties |= BLECharacteristic::PROPERTY_WRITE_AUTHEN;
#endif
#endif
#if !MESH_BLE_USES_NIMBLE
  _orderedCharacteristics = new (std::nothrow)
      OrderedGattCharacteristics(tx_properties, rx_properties);
  if (_orderedCharacteristics != nullptr) {
    pTxCharacteristic = &_orderedCharacteristics->tx;
    pService->addCharacteristic(pTxCharacteristic);
  }
#else
  pTxCharacteristic = pService->createCharacteristic(
      CHARACTERISTIC_UUID_TX, tx_properties);
#endif
  if (pTxCharacteristic == NULL) {
    BLE_DEBUG_PRINTLN("BLEService::createCharacteristic(TX) failed");
    _isEnabled = _enableRequested = false;
    _shutdownPending = true;
    return false;
  }
#if !defined(MESH_USE_NIMBLE_ARDUINO)
  pTxCharacteristic->setAccessPermissions(ESP_GATT_PERM_READ_ENC_MITM);
#endif
  pTxCharacteristic->setCallbacks(this);
#if !MESH_BLE_USES_NIMBLE
  // NimBLE creates and owns the 0x2902 descriptor automatically.
  pTxDescriptor = new BLE2902();
  // Make notification setup start/finish pairing before the client begins its
  // short device-info request timeout. The RX and TX characteristics already
  // require the same MITM-encrypted link, so this does not add a new pairing
  // requirement; it only moves it earlier in the connection handshake.
  pTxDescriptor->setAccessPermissions(
      (esp_gatt_perm_t)(ESP_GATT_PERM_READ_ENC_MITM | ESP_GATT_PERM_WRITE_ENC_MITM));
  pTxCharacteristic->addDescriptor(pTxDescriptor);
#endif

#if !MESH_BLE_USES_NIMBLE
  pRxCharacteristic = &_orderedCharacteristics->rx;
  pService->addCharacteristic(pRxCharacteristic);
#else
  pRxCharacteristic = pService->createCharacteristic(
      CHARACTERISTIC_UUID_RX, rx_properties);
#endif
  if (pRxCharacteristic == NULL) {
    BLE_DEBUG_PRINTLN("BLEService::createCharacteristic(RX) failed");
    _isEnabled = _enableRequested = false;
    _shutdownPending = true;
    return false;
  }
#if !defined(MESH_USE_NIMBLE_ARDUINO)
  pRxCharacteristic->setAccessPermissions(ESP_GATT_PERM_WRITE_ENC_MITM);
#endif
  pRxCharacteristic->setCallbacks(this);

#if defined(MESH_USE_NIMBLE_ARDUINO)
  pServer->getAdvertising()->setName(dev_name);
  pServer->getAdvertising()->enableScanResponse(true);
#endif
  // Advertising intervals use 0.625 ms units.
  pServer->getAdvertising()->setMinInterval(320);
  pServer->getAdvertising()->setMaxInterval(320);
  if (!_advertisingConfigured) {
    pServer->getAdvertising()->addServiceUUID(SERVICE_UUID);
    _advertisingConfigured = true;
  }
  if (_bonded_only && _hasBondedPeer) {
    const bool suppressed = _advertisingSuppressed.load(std::memory_order_acquire);
    configureBondedOnlyAdvertising(_bondedPeer, true);
    if (suppressed) _advertisingSuppressed.store(true, std::memory_order_release);
  }
#if MESH_BLE_AUTO_CACHE_REFRESH
  installCacheGattHandler();
#endif
  _pinExchange = false;
  _callbacksEnabled.store(true, std::memory_order_release);
  return true;
}

// -------- BLESecurityCallbacks methods

#if defined(MESH_USE_NIMBLE_ARDUINO)
uint32_t SerialBLEInterface::onPassKeyDisplay() {
  if (!_callbacksEnabled.load(std::memory_order_acquire)) return _pin_code;
  if (mesh::ble::pinBackoff().blocked(millis())) {
    if (pServer) pServer->disconnect(last_conn_id);
    return UINT32_MAX;
  }
  _pinExchange = true;
  _pairingRequestPending.store(true, std::memory_order_release);
  return _pin_code;
}

void SerialBLEInterface::onAuthenticationComplete(NimBLEConnInfo& info) {
  if (!_callbacksEnabled.load(std::memory_order_acquire)) return;
  if (pServer == NULL || pServer->getConnectedCount() == 0
      || info.getConnHandle() != last_conn_id) return;
  if (info.isEncrypted() && info.isAuthenticated() && info.isBonded()) {
    if (_pinExchange.exchange(false)) mesh::ble::pinBackoff().paired();
    deviceConnected = true;
    mesh::companion::BluetoothPeerIdentity peer;
    bluetoothPeerFromNimbleAddress(*info.getIdAddress().getBase(), peer);
    noteSuccessfulConnection(peer);
  } else {
    // An unsuccessful exchange may be transient; retain the saved bond.
    _pinExchange = false;
    deviceConnected = false;
    pServer->disconnect(info.getConnHandle());
    if (advertisingAllowed()) scheduleAdvertisingRestart((uint32_t)millis());
  }
}
#else
uint32_t SerialBLEInterface::onPassKeyRequest() {
  if (!_callbacksEnabled.load(std::memory_order_acquire)) return _pin_code;
  if (mesh::ble::pinBackoff().blocked(millis())) {
    if (pServer) pServer->disconnect(last_conn_id);
    return UINT32_MAX;
  }
  _pinExchange = true;
  BLE_DEBUG_PRINTLN("onPassKeyRequest()");
  _pairingRequestPending.store(true, std::memory_order_release);
  return _pin_code;
}

void SerialBLEInterface::onPassKeyNotify(uint32_t pass_key) {
  if (!_callbacksEnabled.load(std::memory_order_acquire)) return;
  if (mesh::ble::pinBackoff().blocked(millis())) {
    if (pServer) pServer->disconnect(last_conn_id);
    return;
  }
  _pinExchange = true;
  BLE_DEBUG_PRINTLN("onPassKeyNotify(%u)", pass_key);
  _pairingRequestPending.store(true, std::memory_order_release);
}

bool SerialBLEInterface::onConfirmPIN(uint32_t pass_key) {
  if (!_callbacksEnabled.load(std::memory_order_acquire) || mesh::ble::pinBackoff().blocked(millis())) return false;
  BLE_DEBUG_PRINTLN("onConfirmPIN(%u)", pass_key);
  _pairingRequestPending.store(true, std::memory_order_release);
  return true;
}

bool SerialBLEInterface::onSecurityRequest() {
  BLE_DEBUG_PRINTLN("onSecurityRequest()");
  return _callbacksEnabled.load(std::memory_order_acquire) && !mesh::ble::pinBackoff().blocked(millis());
}

#if MESH_BLE_USES_NIMBLE
void SerialBLEInterface::onAuthenticationComplete(ble_gap_conn_desc* desc) {
  if (!_callbacksEnabled.load(std::memory_order_acquire)) return;
  const bool success = desc != NULL && desc->sec_state.encrypted &&
                       desc->sec_state.authenticated
                       && desc->sec_state.bonded;
  if (desc && desc->conn_handle != last_conn_id) return;
  if (_pinExchange.exchange(false)) {
    if (success) mesh::ble::pinBackoff().paired();
    // The bundled NimBLE callback only supplies connection state.
    else if (desc != nullptr) mesh::ble::pinBackoff().failedExchange(millis());
  }
  if (success) {
    BLE_DEBUG_PRINTLN(" - SecurityCallback - Authentication Success");
    deviceConnected = true;
    mesh::companion::BluetoothPeerIdentity peer;
    bluetoothPeerFromNimbleAddress(desc->peer_id_addr, peer);
    noteSuccessfulConnection(peer);
  } else {
    BLE_DEBUG_PRINTLN(" - SecurityCallback - Authentication Failure");

    // Keep the saved key and advertising policy on a failed exchange.
    deviceConnected = false;
    if (desc != NULL) {
      pServer->disconnect(desc->conn_handle);
    }
    if (advertisingAllowed()) {
      scheduleAdvertisingRestart((uint32_t)millis());
    }
  }
}
#else
void SerialBLEInterface::onAuthenticationComplete(esp_ble_auth_cmpl_t cmpl) {
  // The protected Bluedroid host requests a rebuild before delivering a
  // failed authentication. Record the radio-wide PIN result even if that
  // session is already closing, without accepting traffic from the peer.
  // ESP-IDF encodes SMP failures as BTA_DM_AUTH_FAIL_BASE + SMP reason.
  constexpr uint8_t smp_base = 0x43 + 10;  // HCI_ERR_MAX_ERR + 10
  const bool wrong_pin = !cmpl.success && cmpl.fail_reason >= smp_base
      && mesh::ble::PinBackoff::pinMismatch(cmpl.fail_reason - smp_base);
  if (wrong_pin) mesh::ble::pinBackoff().failedExchange(millis());
  if (!_callbacksEnabled.load(std::memory_order_acquire)) return;
#if defined(MESH_BLUEDROID_BOND_PROTECTION) && MESH_BLUEDROID_BOND_PROTECTION
  // The recovery host is single-session. Never associate an authentication
  // event with an ambiguous or already closing GATT session.
  if (mesh_bl_narrow_pending() || pServer == nullptr || pServer->getConnectedCount() != 1) {
    deviceConnected = false;
    mesh_bl_narrow_failure();
    return;
  }
#endif
#if MESH_BLE_AUTO_CACHE_REFRESH
  const uint32_t connection = _cacheConnection.load(std::memory_order_acquire);
  bool current_peer = _cacheConnected.load(std::memory_order_acquire);
  for (size_t i = 0; i < sizeof(cmpl.bd_addr); ++i)
    current_peer = current_peer && cmpl.bd_addr[i]
        == _cacheRemoteAddress[i].load(std::memory_order_relaxed);
  if (current_peer && connection == _cacheConnection.load(std::memory_order_acquire))
    _cacheAuthenticated.store(cmpl.success, std::memory_order_release);
#endif
  const bool pin_exchange = _pinExchange.exchange(false);
  if (cmpl.success) {
    if (pin_exchange) mesh::ble::pinBackoff().paired();
    // Bluedroid authenticates an address, not a connection handle. A late
    // callback for the previous peer must not tune a replacement session.
    const uint32_t generation = _sessionGeneration.load(std::memory_order_acquire);
    bool same_address = true;
    for (size_t i = 0; i < sizeof(cmpl.bd_addr); ++i)
      same_address &= timing_address[i].load(std::memory_order_relaxed) == cmpl.bd_addr[i];
    if (same_address) timing_authenticated_session.store(generation, std::memory_order_release);
    BLE_DEBUG_PRINTLN(" - SecurityCallback - Authentication Success");
    deviceConnected = true;
    mesh::companion::BluetoothPeerIdentity peer;
    peer.type = cmpl.addr_type == BLE_ADDR_TYPE_PUBLIC
        ? mesh::companion::BLUETOOTH_PEER_ADDRESS_PUBLIC
        : mesh::companion::BLUETOOTH_PEER_ADDRESS_RANDOM;
    memcpy(peer.address, cmpl.bd_addr, sizeof(peer.address));
    noteSuccessfulConnection(peer);
  } else {
    BLE_DEBUG_PRINTLN(" - SecurityCallback - Authentication Failure, reason=%u", (unsigned)cmpl.fail_reason);
#if defined(MESH_BLUEDROID_BOND_PROTECTION) && MESH_BLUEDROID_BOND_PROTECTION
    // The patched host preserves saved keys; reload its live records after a
    // failed exchange. Do not weaken the saved bonded-only policy.
    mesh_bl_narrow_failure();
    deviceConnected = false;
#else
    // Firmware flashing normally preserves the Bluetooth bond database. If
    // either side has forgotten or replaced its key, retaining the local key
    // makes every reconnect fail until the device is fully erased. Remove only
    // the peer whose authentication just failed; successful bonds are kept.
    // A rejected new pairing does not invalidate a previously saved phone.
    if (!wrong_pin && !pin_exchange && !mesh::ble::pinBackoff().blocked(millis())) {
      esp_err_t remove_result = esp_ble_remove_bond_device(cmpl.bd_addr);
      if (remove_result == ESP_OK) {
        BLE_DEBUG_PRINTLN(" - SecurityCallback - Cleared failed peer bond");
      } else {
        BLE_DEBUG_PRINTLN(" - SecurityCallback - No peer bond cleared, err=%d", (int)remove_result);
      }
      if (_bonded_only) {
        requestBondedOnlyRecovery("bond authentication failed");
      }
    }
    deviceConnected = false;
#endif
#if defined(MESH_BLUEDROID_BOND_PROTECTION) && MESH_BLUEDROID_BOND_PROTECTION
    pServer->disconnect(last_conn_id);
#else
    pServer->disconnect(pServer->getConnId());
#endif
    if (advertisingAllowed()) {
      scheduleAdvertisingRestart((uint32_t)millis());
    }
  }
}
#endif

#endif

// -------- BLEServerCallbacks methods

#if defined(MESH_USE_NIMBLE_ARDUINO)
void SerialBLEInterface::onConnect(BLEServer* pServer, NimBLEConnInfo& info) {
  if (!_callbacksEnabled.load(std::memory_order_acquire)) {
    last_conn_id = info.getConnHandle();
    pServer->disconnect(last_conn_id);
    return;
  }
  deviceConnected = false;
  last_conn_id = info.getConnHandle();
  _sessionGeneration.fetch_add(1, std::memory_order_acq_rel);
  oldDeviceConnected = false;
  notifySucceeded = false;
  notificationsEnabled.store(false, std::memory_order_release);
  xQueueReset(recv_queue);
  _tx_reset_pending.store(true, std::memory_order_release);
  _adv_restart_pending = false;
}

void SerialBLEInterface::onMTUChange(uint16_t mtu, NimBLEConnInfo& info) {
  (void)info;
  BLE_DEBUG_PRINTLN("onMtuChanged(), mtu=%d", mtu);
}
#else
void SerialBLEInterface::onConnect(BLEServer* pServer) {
}

#if MESH_BLE_USES_NIMBLE
void SerialBLEInterface::onConnect(BLEServer* pServer, ble_gap_conn_desc* desc) {
  if (!_callbacksEnabled.load(std::memory_order_acquire)) {
    last_conn_id = desc->conn_handle;
    pServer->disconnect(last_conn_id);
    return;
  }
  BLE_DEBUG_PRINTLN("onConnect(), conn_id=%d, mtu=%d", desc->conn_handle,
                    pServer->getPeerMTU(desc->conn_handle));
  deviceConnected = false;
  last_conn_id = desc->conn_handle;
  _sessionGeneration.fetch_add(1, std::memory_order_acq_rel);
  oldDeviceConnected = false;
  notifySucceeded = false;
  notificationsEnabled.store(false, std::memory_order_release);
  xQueueReset(recv_queue);
  _tx_reset_pending.store(true, std::memory_order_release);
  _adv_restart_pending = false;
}

void SerialBLEInterface::onMtuChanged(BLEServer* pServer,
                                      ble_gap_conn_desc* desc,
                                      uint16_t mtu) {
  (void)pServer;
  (void)desc;
  BLE_DEBUG_PRINTLN("onMtuChanged(), mtu=%d", mtu);
}
#else
void SerialBLEInterface::onConnect(BLEServer* pServer, esp_ble_gatts_cb_param_t *param) {
#if defined(MESH_BLUEDROID_BOND_PROTECTION) && MESH_BLUEDROID_BOND_PROTECTION
  // The patched host's pairing staging holds one peer. The callback happens
  // before Bluedroid increments the server connection count.
  // Track rejected connections too, so recovery can retry disconnecting them
  // if their first disconnect request does not complete immediately.
  bool tracked = false;
  for (auto& connection : _bondLiveConnections) {
    uint16_t empty = UINT16_MAX;
    if (connection.compare_exchange_strong(empty, param->connect.conn_id,
                                            std::memory_order_acq_rel)) {
      tracked = true;
      break;
    }
  }
  if (!tracked) {
    // Do not accept an untracked connection. The configured ACL limit should
    // cover all controller links, but late events still require qualification.
    mesh_bl_narrow_failure();
    pServer->disconnect(param->connect.conn_id);
    return;
  }
  if (!_callbacksEnabled.load(std::memory_order_acquire) || mesh_bl_narrow_pending()
      || pServer->getConnectedCount() != 0) {
    // Do not let security events from an additional peer share the current
    // staging record. Drain every connection and rebuild the host instead.
    mesh_bl_narrow_failure();
    pServer->disconnect(param->connect.conn_id);
    return;
  }
#else
  if (!_callbacksEnabled.load(std::memory_order_acquire)) {
    last_conn_id = param->connect.conn_id;
    pServer->disconnect(last_conn_id);
    return;
  }
#endif
  BLE_DEBUG_PRINTLN("onConnect(), conn_id=%d, mtu=%d", param->connect.conn_id, pServer->getPeerMTU(param->connect.conn_id));
  deviceConnected = false;
  for (size_t i = 0; i < sizeof(param->connect.remote_bda); ++i)
    timing_address[i].store(param->connect.remote_bda[i], std::memory_order_relaxed);
  last_conn_id = param->connect.conn_id;
  _sessionGeneration.fetch_add(1, std::memory_order_acq_rel);
  oldDeviceConnected = false;
  notifySucceeded = false;
  // BLE callbacks run outside the Arduino loop. FreeRTOS owns the RX queue,
  // so it is safe to reset here; defer the plain-array TX queue reset to the
  // loop to avoid racing a notification completion.
  xQueueReset(recv_queue);
  _tx_reset_pending.store(true, std::memory_order_release);
  _adv_restart_pending = false;
#if !defined(MESH_USE_NIMBLE_ARDUINO)
  if (pTxDescriptor != NULL) pTxDescriptor->setNotifications(false);
#endif
}

void SerialBLEInterface::onMtuChanged(BLEServer* pServer, esp_ble_gatts_cb_param_t* param) {
  BLE_DEBUG_PRINTLN("onMtuChanged(), mtu=%d", pServer->getPeerMTU(param->mtu.conn_id));
}
#endif

#endif

#if defined(MESH_USE_NIMBLE_ARDUINO)
void SerialBLEInterface::onDisconnect(BLEServer* pServer, NimBLEConnInfo& info,
                                       int reason) {
  (void)info;
  (void)reason;
#elif defined(MESH_BLUEDROID_BOND_PROTECTION) && MESH_BLUEDROID_BOND_PROTECTION && defined(CONFIG_BLUEDROID_ENABLED)
void SerialBLEInterface::onDisconnect(BLEServer* pServer) {
  (void)pServer;
}
void SerialBLEInterface::onDisconnect(BLEServer* pServer, esp_ble_gatts_cb_param_t* param) {
  if (param == nullptr) return;
  // Do this even during shutdown, when application callbacks are disabled.
  for (auto& connection : _bondLiveConnections) {
    uint16_t old = param->disconnect.conn_id;
    if (connection.compare_exchange_strong(old, UINT16_MAX,
                                            std::memory_order_acq_rel)) break;
  }
  if (param->disconnect.conn_id != last_conn_id) return;
  // Retire the host session before accepting another connection. This drains
  // deferred security events, even if the controller would reuse this ID.
  mesh_bl_narrow_failure();
#else
void SerialBLEInterface::onDisconnect(BLEServer* pServer) {
#endif
  if (!_callbacksEnabled.load(std::memory_order_acquire)) return;
  BLE_DEBUG_PRINTLN("onDisconnect()");
  _pinExchange = false;
  deviceConnected = false;
  _sessionGeneration.fetch_add(1, std::memory_order_acq_rel);
  notifySucceeded = false;
  notificationsEnabled.store(false, std::memory_order_release);
  xQueueReset(recv_queue);
  _tx_reset_pending.store(true, std::memory_order_release);
#if !defined(MESH_USE_NIMBLE_ARDUINO)
  if (pTxDescriptor != NULL) pTxDescriptor->setNotifications(false);
#endif
  if (advertisingAllowed()) {
    scheduleAdvertisingRestart((uint32_t)millis());
  }
}

// -------- BLECharacteristicCallbacks methods

#if defined(MESH_USE_NIMBLE_ARDUINO)
void SerialBLEInterface::onWrite(BLECharacteristic* pCharacteristic,
                                 NimBLEConnInfo& info) {
  if (!info.isEncrypted() || !info.isAuthenticated() || !info.isBonded()) return;
#elif MESH_BLE_USES_NIMBLE
void SerialBLEInterface::onWrite(BLECharacteristic* pCharacteristic,
                                 ble_gap_conn_desc* desc) {
  (void)desc;
#else
void SerialBLEInterface::onWrite(BLECharacteristic* pCharacteristic,
                                 esp_ble_gatts_cb_param_t* param) {
#if defined(MESH_BLUEDROID_BOND_PROTECTION) && MESH_BLUEDROID_BOND_PROTECTION
  if (param == nullptr || param->write.conn_id != last_conn_id || !deviceConnected) return;
#else
  (void)param;
#endif
#endif
  if (!_callbacksEnabled.load(std::memory_order_acquire)) return;
#if defined(MESH_BLUEDROID_BOND_PROTECTION) && MESH_BLUEDROID_BOND_PROTECTION
  if (mesh_bl_narrow_pending()) return;
#endif
  if (_tx_disconnect_recovery.pending()) {
    BLE_DEBUG_PRINTLN("onWrite(): dropping frame while BLE reconnect is pending");
    return;
  }

#if defined(MESH_USE_NIMBLE_ARDUINO)
  const auto value = pCharacteristic->getValue();
  const uint8_t* rxValue = value.data();
  const int len = value.size();
#else
  uint8_t* rxValue = pCharacteristic->getData();
  int len = pCharacteristic->getLength();
#endif

#if MESH_BLE_AUTO_CACHE_REFRESH
  // A stale CCCD write can land in RX after an old handle-order change.
  // Only real use of BOTH current NUS handles establishes a valid cache.
  if (pCharacteristic == pRxCharacteristic && len > 0 && len <= MAX_FRAME_SIZE
      && _cacheAuthenticated.load(std::memory_order_acquire)
      && pTxDescriptor != nullptr && pTxDescriptor->getNotifications()) {
    _cacheNusVerifiedConnection.store(
        _cacheConnection.load(std::memory_order_acquire), std::memory_order_release);
  }
#endif
  if (len > MAX_FRAME_SIZE) {
    BLE_DEBUG_PRINTLN("ERROR: onWrite(), frame too big, len=%d", len);
  } else {
    if (_otaFramingAllowed && !_otaFramingActive && mesh::ble_ota::isHello(rxValue, len)) {
      // A separate control mailbox needs no FreeRTOS queue-peek routine in
      // scarce IRAM. The loop drains older ordinary commands before ACKing.
      _otaHelloSession.store(_sessionGeneration.load(std::memory_order_acquire),
                             std::memory_order_release);
      return;
    }
    Frame frame = {};
    frame.len = len;
    memcpy(frame.buf, rxValue, len);

    if (xQueueSend(recv_queue, &frame, 0) != pdTRUE) {
      BLE_DEBUG_PRINTLN("ERROR: onWrite(), recv_queue is full!");
    }
  }
}

#if defined(MESH_USE_NIMBLE_ARDUINO)
void SerialBLEInterface::onSubscribe(BLECharacteristic* pCharacteristic,
                                     NimBLEConnInfo& info, uint16_t subValue) {
  (void)info;
#elif MESH_BLE_USES_NIMBLE
void SerialBLEInterface::onSubscribe(BLECharacteristic* pCharacteristic,
                                     ble_gap_conn_desc* desc,
                                     uint16_t subValue) {
  (void)desc;
#endif
#if MESH_BLE_USES_NIMBLE
  if (!_callbacksEnabled.load(std::memory_order_acquire)) return;
  if (pCharacteristic == pTxCharacteristic) {
    // NimBLE uses bit 0 for notification subscriptions.
    notificationsEnabled.store((subValue & 0x0001u) != 0,
                               std::memory_order_release);
  }
}
#endif

#if !defined(MESH_USE_NIMBLE_ARDUINO)
void SerialBLEInterface::onStatus(BLECharacteristic* pCharacteristic, Status status, uint32_t code) {
  (void)pCharacteristic;
  if (!_callbacksEnabled.load(std::memory_order_acquire)) return;
  notifySucceeded = status == SUCCESS_NOTIFY;
  if (!notifySucceeded) {
    BLE_DEBUG_PRINTLN("notify failed, status=%d, code=%u; retaining frame",
                      (int)status, (unsigned)code);
  }
}

#endif

// ---------- public methods

bool SerialBLEInterface::takeSuccessfulConnection(
    mesh::companion::BluetoothPeerIdentity* peer) {
  if (!_successfulConnectionPending.load(std::memory_order_acquire)) {
    return false;
  }
  if (peer != nullptr && !resolveSuccessfulPeer(*peer)) {
    // Bond storage can finish shortly after authentication. Keep the event
    // pending so the main loop can retry without reopening general access. A
    // failed bond write must not leave the node unavailable indefinitely.
    const uint32_t started = _successfulConnectionStarted.load(
        std::memory_order_relaxed);
    if (_stealth_pair_once
        && (uint32_t)((uint32_t)millis() - started)
            >= BLE_BOND_PERSIST_TIMEOUT_MS) {
      _successfulConnectionPending.store(false, std::memory_order_release);
      requestBondedOnlyRecovery("new peer bond did not persist");
    }
    return false;
  }
  const bool pending = _successfulConnectionPending.exchange(
      false, std::memory_order_acq_rel);
  if (pending) {
    _successfulConnectionStarted.store(0, std::memory_order_relaxed);
  }
  return pending;
}

bool SerialBLEInterface::enableBondedOnlyAdvertising(
    const mesh::companion::BluetoothPeerIdentity& peer) {
  return configureBondedOnlyAdvertising(peer, false);
}

void SerialBLEInterface::cancelStealthPairingTransition() {
  if (!_stealth_pair_once) return;
  _stealth_pair_once = false;
  _advertisingSuppressed.store(false, std::memory_order_release);
  if (_isEnabled && pServer != NULL && pServer->getConnectedCount() == 0) {
    scheduleAdvertisingRestart((uint32_t)millis());
  }
}

void SerialBLEInterface::clearBuffers() {
  xQueueReset(recv_queue);
  send_queue_len = 0;
  notifySucceeded = false;
  notificationsEnabled.store(false, std::memory_order_release);
  _tx_stall_watchdog.reset();
  _tx_disconnect_recovery.complete();
  _tx_reset_pending.store(false, std::memory_order_release);
  _otaFramingActive = false;
  _otaHelloSession.store(0, std::memory_order_release);
  _otaControlLen = _otaTxOffset = 0;
  _otaTxPinned = false;
  _otaReceiver.reset();
}

void SerialBLEInterface::servicePendingTxReset() {
  if (!_tx_reset_pending.exchange(false, std::memory_order_acq_rel)) return;
  send_queue_len = 0;
  notifySucceeded = false;
  _tx_stall_watchdog.reset();
  _tx_disconnect_recovery.complete();
  _otaFramingActive = false;
  _otaHelloSession.store(0, std::memory_order_release);
  _otaControlLen = _otaTxOffset = 0;
  _otaTxPinned = false;
  _otaReceiver.reset();
}

void SerialBLEInterface::scheduleAdvertisingRestart(uint32_t now) {
  if (!advertisingAllowed()) {
    _adv_restart_pending = false;
    return;
  }
  _adv_restart_started = now;
  _adv_restart_pending = true;
}

void SerialBLEInterface::serviceTxRecovery(uint32_t now) {
  if (!_tx_disconnect_recovery.pending()) return;

  if (pServer == NULL || pServer->getConnectedCount() == 0) {
    BLE_DEBUG_PRINTLN("SerialBLEInterface: stalled TX link is already closed");
    deviceConnected = false;
    clearBuffers();
    if (advertisingAllowed()) scheduleAdvertisingRestart(now);
    return;
  }

  if (!_tx_disconnect_recovery.shouldAttempt(now)) return;

  // BLEServer::disconnect() does not expose the controller return code. Keep
  // recovery pending and issue another bounded request until onDisconnect() or
  // getConnectedCount() confirms that the link actually closed.
  pServer->disconnect(last_conn_id);
  BLE_DEBUG_PRINTLN("SerialBLEInterface: stalled TX disconnect requested");
}

void SerialBLEInterface::recoverStalledTx(const char* cause) {
  if (_tx_disconnect_recovery.pending()) return;

  BLE_DEBUG_PRINTLN("SerialBLEInterface: %s; forcing reconnect", cause);

  // Preserve the controller's physical state until the disconnect callback,
  // while the recovery state makes isConnected() false to callers.
  xQueueReset(recv_queue);
  notifySucceeded = false;
  send_queue_len = 0;
  _tx_stall_watchdog.reset();
  _tx_disconnect_recovery.begin();
  serviceTxRecovery((uint32_t)millis());
}

void SerialBLEInterface::startServiceAndAdvertising() {
  if (pServer == NULL || pService == NULL) return;
  clearBuffers();
#if defined(MESH_USE_NIMBLE_ARDUINO)
  if (!pServer->start()) {
    _isEnabled = _enableRequested = false;
    _shutdownPending = true;
    _callbacksEnabled.store(false, std::memory_order_release);
    return;
  }
#else
  pService->start();
#endif
  _isEnabled = true;
  if (advertisingAllowed()) {
#if defined(MESH_USE_NIMBLE_ARDUINO)
    if (!pServer->getAdvertising()->start()) {
      _isEnabled = _enableRequested = false;
      _shutdownPending = true;
      _callbacksEnabled.store(false, std::memory_order_release);
      pServer->getAdvertising()->stop();
    }
#else
    pServer->getAdvertising()->start();
#endif
  }
  _adv_restart_pending = false;
}

void SerialBLEInterface::enable() {
  if (_isEnabled || !_configured) return;
  _enableRequested = true;
  if (_shutdownPending) {
    // Finish a previously requested disconnect/stop before rebuilding. A
    // second toggle must never revive half of a stopped host.
    servicePowerState();
    return;
  }
  if (!_stackActive && !startBluetoothStack(false)) {
    servicePowerState();
    return;
  }
  startServiceAndAdvertising();
}

void SerialBLEInterface::disable() {
  _isEnabled = _enableRequested = false;
#if defined(MESH_BLUEDROID_BOND_PROTECTION) && MESH_BLUEDROID_BOND_PROTECTION
  _bondRecoveryRestart = false;
#endif
  _adv_restart_pending = false;
  // The caller drains its command reply before this point. Only stop
  // advertising/disconnect here; the host is stopped in the loop task after
  // its asynchronous disconnect has completed.
  servicePowerState();
}

void SerialBLEInterface::servicePowerState() {
  const uint32_t now = (uint32_t)millis();
#if defined(MESH_BLUEDROID_BOND_PROTECTION) && MESH_BLUEDROID_BOND_PROTECTION
  if (mesh_bl_narrow_pending() && _stackActive && !_shutdownPending) {
    _bondRecoveryRestart = _enableRequested;
    _shutdownPending = true;
    _powerAttempted = false;
    _callbacksEnabled.store(false, std::memory_order_release);
    _adv_restart_pending = false;
    if (pServer != NULL) pServer->getAdvertising()->stop();
    oldDeviceConnected = deviceConnected = false;
  }
#endif
  if (!_enableRequested && _stackActive && !_shutdownPending) {
    _shutdownPending = true;
    _powerAttempted = false;
    _callbacksEnabled.store(false, std::memory_order_release);
    _adv_restart_pending = false;
    if (pServer != NULL) pServer->getAdvertising()->stop();
    oldDeviceConnected = deviceConnected = false;
  }
  if (!_shutdownPending) {
#if MESH_BLE_AUTO_CACHE_REFRESH
    if (_isEnabled) serviceGattCacheRefresh(now);
#endif
    return;
  }
  if (_powerAttempted
      && !mesh::bleElapsedAtLeast(now, _lastPowerAttempt, BLE_POWER_RETRY_MS))
    return;
  _powerAttempted = true;
  _lastPowerAttempt = now;
  if (pServer != NULL && pServer->getConnectedCount() != 0) {
#if defined(MESH_BLUEDROID_BOND_PROTECTION) && MESH_BLUEDROID_BOND_PROTECTION
    for (auto& connection : _bondLiveConnections) {
      const uint16_t id = connection.load(std::memory_order_acquire);
      if (id != UINT16_MAX) pServer->disconnect(id);
    }
#else
    pServer->disconnect(last_conn_id);
#endif
    return;
  }
  if (!stopBluetoothStack()) return;
  mesh::bletx::advertisingPower().store(mesh::bletx::AdvertisingPowerUnknown);
#if defined(MESH_BLUEDROID_BOND_PROTECTION) && MESH_BLUEDROID_BOND_PROTECTION
  // No Bluetooth task can access the staging state after host shutdown.
  mesh_bl_narrow_reset_staging();
  mesh_bl_narrow_failed.store(false, std::memory_order_release);
  for (auto& connection : _bondLiveConnections)
    connection.store(UINT16_MAX, std::memory_order_relaxed);
#endif
  _stackActive = false;
  _shutdownPending = false;
  _powerAttempted = false;
  clearBuffers();
  _pairingRequestPending.store(false, std::memory_order_release);
  _successfulConnectionPending.store(false, std::memory_order_release);
  _successfulConnectionStarted.store(0, std::memory_order_relaxed);
  if (_enableRequested) {
    if (startBluetoothStack(false)) {
      startServiceAndAdvertising();
#if defined(MESH_BLUEDROID_BOND_PROTECTION) && MESH_BLUEDROID_BOND_PROTECTION
      if (_isEnabled) {
        _bondRecoveryRestart = false;
      } else if (_bondRecoveryRestart) {
        _enableRequested = true;
        _powerAttempted = true;
        _lastPowerAttempt = now;
      }
#endif
    }
#if defined(MESH_BLUEDROID_BOND_PROTECTION) && MESH_BLUEDROID_BOND_PROTECTION
    else if (_bondRecoveryRestart) {
      _enableRequested = true;
      _powerAttempted = true;
      _lastPowerAttempt = now;
    }
#endif
  }
}

size_t SerialBLEInterface::writeFrame(const uint8_t src[], size_t len) {
  servicePendingTxReset();
  if (len > MAX_FRAME_SIZE) {
    BLE_DEBUG_PRINTLN("writeFrame(), frame too big, len=%d", len);
    return 0;
  }

  if (isConnected() && len > 0) {
    // A partially delivered framed notification must remain at the head.
    if (!mesh::ble_ota::enqueue(send_queue, send_queue_len, FRAME_QUEUE_SIZE,
                                _otaFramingActive && _otaTxPinned, src, len)) {
      BLE_DEBUG_PRINTLN("writeFrame(), send_queue is full!");
      return 0;
    }
    return len;
  }
  return 0;
}

#if defined(MESH_HIL_BLE_INTERVAL_MS)
#if !defined(MESH_HIL_BLE_BENCH) || MESH_HIL_BLE_BENCH != 1
#error "MESH_HIL_BLE_INTERVAL_MS requires the explicit MESH_HIL_BLE_BENCH=1 lab image"
#endif
#if MESH_HIL_BLE_INTERVAL_MS < 7 || MESH_HIL_BLE_INTERVAL_MS > 60
#error "MESH_HIL_BLE_INTERVAL_MS must be in 7..60 milliseconds"
#endif
#define BLE_WRITE_MIN_INTERVAL MESH_HIL_BLE_INTERVAL_MS
#elif defined(MESH_USE_NIMBLE_ARDUINO)
// Modern NimBLE returns queue acceptance synchronously, so failed sends retain
// their frame and accepted sends cannot be duplicated by a late status callback.
#define BLE_WRITE_MIN_INTERVAL 7
#else
// Preserve legacy NimBLE/Bluedroid pacing, whose status callbacks are async.
#define BLE_WRITE_MIN_INTERVAL 60
#endif

bool SerialBLEInterface::isReadBusy() const {
  return uxQueueMessagesWaiting(recv_queue) > 0
      || _otaHelloSession.load(std::memory_order_acquire) != 0 || _otaControlLen != 0;
}

bool SerialBLEInterface::hasRequiredReplyCapacity() const {
  if (send_queue_len < FRAME_QUEUE_SIZE) return true;
  // Match enqueueCompanionFrame's admission rule: a required response can
  // displace best-effort traffic, but must never displace another required one.
  for (int i = _otaFramingActive && _otaTxPinned ? 1 : 0; i < send_queue_len; ++i) {
    if (!mesh::companionFrameRequiresDelivery(send_queue[i].buf, send_queue[i].len))
      return true;
  }
  return false;
}

bool SerialBLEInterface::isWriteBusy() const {
  return !hasRequiredReplyCapacity()
      || !mesh::bleElapsedAtLeast((uint32_t)millis(), _last_write,
                                  BLE_WRITE_MIN_INTERVAL);
}

// ESP BLE intervals use 1.25 ms units and the supervision timeout uses 10 ms.
void SerialBLEInterface::serviceConnectionTiming() {
  const uint32_t session = _sessionGeneration.load(std::memory_order_acquire);
  if (!isConnected()) return;

#if !MESH_BLE_USES_NIMBLE
  if (session != timing_authenticated_session.load(std::memory_order_acquire)) return;
#endif
  // Request the same range once per authenticated connection, even in power saving.
  if (timing_session == session) return;
  constexpr uint16_t minimum = mesh::ble::minInterval;
  constexpr uint16_t maximum = mesh::ble::maxInterval;
  constexpr uint16_t latency = 0;
  constexpr uint16_t timeout = 400;
#if MESH_BLE_USES_NIMBLE
  const uint16_t handle = last_conn_id;
#else
  esp_bd_addr_t peer;
  for (size_t i = 0; i < sizeof(peer); ++i)
    peer[i] = timing_address[i].load(std::memory_order_relaxed);
#endif
  if (!isConnected() || session != _sessionGeneration.load(std::memory_order_acquire)) return;
  timing_session = session;
#if defined(MESH_USE_NIMBLE_ARDUINO)
  pServer->updateConnParams(handle, minimum, maximum, latency, timeout);
#elif MESH_BLE_USES_NIMBLE
  ble_gap_upd_params params{};
  params.itvl_min = minimum;
  params.itvl_max = maximum;
  params.latency = latency;
  params.supervision_timeout = timeout;
  ble_gap_update_params(handle, &params);
#else
  pServer->updateConnParams(peer, minimum, maximum, latency, timeout);
#endif
}

size_t SerialBLEInterface::checkRecvFrame(uint8_t dest[]) {
  return checkRecvFrame(dest, MAX_FRAME_SIZE);
}

size_t SerialBLEInterface::checkRecvFrame(uint8_t dest[], size_t capacity) {
  const uint32_t now = (uint32_t)millis();
#if defined(MESH_BLUEDROID_BOND_PROTECTION) && MESH_BLUEDROID_BOND_PROTECTION
  if (mesh_bl_narrow_pending()) return 0;
#endif
  if (!_isEnabled || !_stackActive || _shutdownPending) return 0;
  servicePendingTxReset();
  if (_tx_disconnect_recovery.pending()) {
    serviceTxRecovery(now);
    return 0;
  }

  serviceConnectionTiming();

  if (_otaFramingActive && (_otaControlLen || send_queue_len > 0)
      && mesh::bleElapsedAtLeast(now, _last_write, BLE_WRITE_MIN_INTERVAL)) {
    const uint16_t mtu = pServer->getPeerMTU(last_conn_id);
#if MESH_BLE_USES_NIMBLE
    const bool ready = notificationsEnabled.load(std::memory_order_acquire);
#else
    const bool ready = pTxDescriptor != NULL && pTxDescriptor->getNotifications();
#endif
    const bool control = _otaControlLen != 0;
    const bool marker = !control && mesh::companionRadioLogMarkerPending(send_queue[0].buf, send_queue[0].len);
    uint8_t wire[MAX_FRAME_SIZE + mesh::ble_ota::HEADER];
    size_t wire_len = 0;
    size_t original_len = 0;
    if (control) {
      memcpy(wire, _otaControl, _otaControlLen); wire_len = _otaControlLen;
    } else if (mtu > 6) {
      uint8_t marker_bytes[] = {mesh::COMPANION_RADIO2_LOG, 0xA1};
      uint8_t data[MAX_FRAME_SIZE];
      const uint8_t* source = send_queue[0].buf;
      original_len = send_queue[0].len;
      if (marker) { source = marker_bytes; original_len = sizeof(marker_bytes); }
      else if (mesh::companionRadioLogDataPending(source, original_len)) {
        memcpy(data, source, original_len); data[0] = mesh::COMPANION_LEGACY_RX_LOG; source = data;
      }
      const size_t limit = (size_t)(mtu - 3) < sizeof(wire) ? (size_t)(mtu - 3) : sizeof(wire);
      wire_len = mesh::ble_ota::fragment(source, original_len, _otaTxOffset, wire, limit);
    }
    if (ready && wire_len && mtu > 3 && wire_len <= mtu - 3) {
      _last_write = now;
      notifySucceeded = false;
      if (!control) _otaTxPinned = true;
      pTxCharacteristic->setValue(wire, wire_len);
      const uint16_t connection = last_conn_id;
#if defined(MESH_USE_NIMBLE_ARDUINO)
      notifySucceeded = pTxCharacteristic->notify(last_conn_id);
#else
      pTxCharacteristic->notify();
#endif
      if (_tx_reset_pending.load(std::memory_order_acquire) || !isConnected() || last_conn_id != connection) {
        servicePendingTxReset();
        return 0;
      }
      if (notifySucceeded) {
        if (control) _otaControlLen = 0;
        else {
          _otaTxOffset += wire_len - mesh::ble_ota::HEADER;
          if (_otaTxOffset == original_len) {
            _otaTxOffset = 0;
            _otaTxPinned = false;
            if (marker) send_queue[0].buf[0] = mesh::COMPANION_RADIO2_LOG_PENDING;
            else {
              --send_queue_len;
              for (int i = 0; i < send_queue_len; ++i) send_queue[i] = send_queue[i + 1];
            }
          }
        }
        _tx_stall_watchdog.reset();
      } else if (_tx_stall_watchdog.noteBlocked(now)) {
        recoverStalledTx("Bluetooth OTA notification blocked"); return 0;
      }
    } else if (_tx_stall_watchdog.noteBlocked(now)) {
      recoverStalledTx("Bluetooth OTA notification waiting for MTU"); return 0;
    }
  } else if (!_otaFramingActive && send_queue_len > 0   // first, check send queue
    && mesh::bleElapsedAtLeast(now, _last_write,
                               BLE_WRITE_MIN_INTERVAL)    // space the writes apart
  ) {
    const uint16_t peer_mtu = pServer->getPeerMTU(last_conn_id);
#if MESH_BLE_USES_NIMBLE
    const bool notifications_ready =
        notificationsEnabled.load(std::memory_order_acquire);
#else
    const bool notifications_ready =
        pTxDescriptor != NULL && pTxDescriptor->getNotifications();
#endif
    const bool frame_fits = peer_mtu > 3 && send_queue[0].len <= peer_mtu - 3;
    const bool delivery_required = mesh::companionFrameRequiresDelivery(
        send_queue[0].buf, send_queue[0].len);
    const bool radio_marker = mesh::companionRadioLogMarkerPending(
        send_queue[0].buf, send_queue[0].len);

    // A fresh pairing can deliver the app's first command before its CCCD
    // subscription or MTU exchange completes. Keep the response queued until
    // both are ready instead of silently dropping/truncating device info.
    if (notifications_ready && frame_fits) {
      _last_write = now;
      notifySucceeded = false;
      if (radio_marker) {
        // Admission from a synchronous SDK callback must see a pinned group.
        send_queue[0].buf[0] = mesh::COMPANION_RADIO2_LOG_PENDING;
        // Legacy Bluedroid's copying API takes a mutable pointer.
        uint8_t marker[] = {mesh::COMPANION_RADIO2_LOG, 0xA1};
        pTxCharacteristic->setValue(marker, sizeof(marker));
      } else {
        const uint8_t opcode = send_queue[0].buf[0];
        if (mesh::companionRadioLogDataPending(send_queue[0].buf, send_queue[0].len)) {
          send_queue[0].buf[0] = mesh::COMPANION_LEGACY_RX_LOG;
        }
        // setValue copies the bytes. Keep the pending state in the queue so
        // callbacks/admission cannot evict its raw half after a sent marker.
        pTxCharacteristic->setValue(send_queue[0].buf, send_queue[0].len);
        send_queue[0].buf[0] = opcode;
      }
      const uint16_t tx_connection = last_conn_id;
#if defined(MESH_USE_NIMBLE_ARDUINO)
      // NimBLE reports queue acceptance directly. Its status callback may run
      // later; do not retain or duplicate an already accepted frame awaiting it.
      notifySucceeded = pTxCharacteristic->notify(last_conn_id);
#else
      pTxCharacteristic->notify();
#endif
      // A synchronous SDK callback may close/reset the old session. Never
      // advance a replacement session using that old notification's result.
      if (_tx_reset_pending.load(std::memory_order_acquire)
          || !isConnected() || last_conn_id != tx_connection) {
        servicePendingTxReset();
        return 0;
      }

      const bool rejected_marker = radio_marker && !notifySucceeded;
      if (rejected_marker) send_queue[0].buf[0] = mesh::COMPANION_RADIO2_LOG;
      // The SDK accepted no marker. Release a response admitted behind our
      // temporary pin by dropping this whole unsent best-effort log.
      const bool discard_log = rejected_marker && send_queue_len > 1
          && mesh::companionFrameRequiresDelivery(send_queue[1].buf, send_queue[1].len);
      if (notifySucceeded || discard_log) {
        if (notifySucceeded) {
          BLE_DEBUG_PRINTLN("writeBytes: sz=%d, hdr=%d", (uint32_t)send_queue[0].len, (uint32_t) send_queue[0].buf[0]);
        }

        if (radio_marker && !discard_log) {
          send_queue[0].buf[0] = mesh::COMPANION_RADIO2_LOG_PENDING;
        } else {
          send_queue_len--;
          for (int i = 0; i < send_queue_len; i++) {   // delete top item from queue
            send_queue[i] = send_queue[i + 1];
          }
        }
        _tx_stall_watchdog.reset();
      } else {
        if (delivery_required && _tx_stall_watchdog.noteBlocked(now)) {
          recoverStalledTx("command reply notification blocked for 10 seconds");
          return 0;
        }
      }
    } else if (delivery_required
               && _tx_stall_watchdog.noteBlocked(now)) {
      recoverStalledTx("command reply waiting for notifications or MTU for 10 seconds");
      return 0;
    } else if (!delivery_required) {
      _tx_stall_watchdog.reset();
    }
  } else if (send_queue_len == 0) {
    _tx_stall_watchdog.reset();
  }

  if (deviceConnected && _otaFramingAllowed && !_otaFramingActive && !_otaControlLen
      && uxQueueMessagesWaiting(recv_queue) == 0) {
    const uint32_t hello = _otaHelloSession.exchange(0, std::memory_order_acq_rel);
    if (hello && hello == _sessionGeneration.load(std::memory_order_acquire)) {
      _otaReceiver.reset(new (std::nothrow) mesh::ble_ota::Receiver);
      if (!_otaReceiver) { recoverStalledTx("insufficient memory for Bluetooth OTA framing"); return 0; }
      _otaFramingActive = true;
      memcpy(_otaControl, mesh::ble_ota::MAGIC, sizeof(mesh::ble_ota::MAGIC));
      _otaControlLen = sizeof(mesh::ble_ota::MAGIC);
      return 0;
    }
  }
  Frame frame;
  // Service TX above even when full, then retain a command until its required
  // reply can be admitted. Dequeuing while all TX slots are required causes
  // one-shot replies (including CMD66) to be silently lost by writeFrame().
  if (deviceConnected && !_otaControlLen && hasRequiredReplyCapacity()
      && xQueueReceive(recv_queue, &frame, 0) == pdTRUE) {
    if (_otaFramingActive) {
      const auto result = _otaReceiver->accept(frame.buf, frame.len);
      if (result == mesh::ble_ota::Receiver::Result::Invalid) {
        recoverStalledTx("invalid Bluetooth OTA command fragments"); return 0;
      }
      _otaControl[0] = mesh::ble_ota::FRAGMENT;
      _otaControl[1] = 0;
      _otaControl[2] = _otaReceiver->received();
      _otaControlLen = 3;
      if (result == mesh::ble_ota::Receiver::Result::Complete)
        return _otaReceiver->copyTo(dest, capacity);
      return 0;
    }
    if (frame.len > capacity) return 0;
    memcpy(dest, frame.buf, frame.len);
    BLE_DEBUG_PRINTLN("readBytes: sz=%d, hdr=%d", (uint32_t) frame.len, (uint32_t) dest[0]);
    return frame.len;
  }

  if (deviceConnected != oldDeviceConnected) {
    if (!deviceConnected) {    // disconnecting
      clearBuffers();

      BLE_DEBUG_PRINTLN("SerialBLEInterface -> disconnecting...");

      if (advertisingAllowed()) scheduleAdvertisingRestart(now);
    } else {
      BLE_DEBUG_PRINTLN("SerialBLEInterface -> stopping advertising");
      BLE_DEBUG_PRINTLN("SerialBLEInterface -> connecting...");
      // connecting
      // do stuff here on connecting
      pServer->getAdvertising()->stop();
      _adv_restart_pending = false;
    }
    oldDeviceConnected = deviceConnected;
  }

  if (advertisingAllowed() && _adv_restart_pending &&
      mesh::bleElapsedAtLeast(now, _adv_restart_started,
                              ADVERT_RESTART_DELAY)) {
    if (pServer->getConnectedCount() == 0) {
      BLE_DEBUG_PRINTLN("SerialBLEInterface -> re-starting advertising");
#if defined(MESH_USE_NIMBLE_ARDUINO)
      _adv_restart_pending = !pServer->getAdvertising()->start();
      if (_adv_restart_pending) _adv_restart_started = now;
#else
      pServer->getAdvertising()->start();  // re-Start advertising
      _adv_restart_pending = false;
#endif
    } else {
      // A disconnect can take longer than the normal restart delay. Keep the
      // restart armed instead of losing it while the controller still reports
      // the old connection.
      _adv_restart_started = now;
    }
  }
  return 0;
}

bool SerialBLEInterface::isConnected() const {
#if defined(MESH_BLUEDROID_BOND_PROTECTION) && MESH_BLUEDROID_BOND_PROTECTION
  if (mesh_bl_narrow_pending()) return false;
#endif
  return _isEnabled && _stackActive && !_shutdownPending
      && !_tx_disconnect_recovery.pending() && deviceConnected;
}
