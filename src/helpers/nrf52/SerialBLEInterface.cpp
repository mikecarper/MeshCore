// Some USB-only profiles include this file via a wildcard. Without a BLE
// companion, NRF52Board.cpp owns the SoftDevice interrupt and DFU handoff.
#if defined(BLE_PIN_CODE)
#include "../BluetoothTxPower.h"
#include "SerialBLEInterface.h"
#include <helpers/CompanionBleTiming.h>
#include <helpers/BlePinBackoff.h>
#include "../BluetoothMac.h"
#include "../CompanionFrameQueue.h"
#include "SoftDeviceState.h"
#include "SleepCycleState.h"
#include "BleDebugTrace.h"
#if !MESH_NRF52_DIRECT_COMPANION
#include "BluetoothLed.h"
#endif
#include <stdio.h>
#include <string.h>
#include "ble_gap.h"
#include "ble_hci.h"
#if !MESH_NRF52_DIRECT_COMPANION
#include <utility/bonding.h>
#endif

// Called synchronously at SEC_PARAMS_REQUEST, before accepting a
// pairing. A phone using its existing bond goes through SEC_INFO_REQUEST.
bool meshBlePairingBlocked() {
  return mesh::ble::pinBackoff().blocked(millis());
}

#if defined(MESH_NRF52_BLE_TRACE) && MESH_NRF52_BLE_TRACE
extern "C" {
__attribute__((used, externally_visible)) MeshBleTraceBuffer mesh_ble_trace;
}
#endif

// Magic numbers came from actual testing
#define BLE_HEALTH_CHECK_INTERVAL  10000  // Advertising watchdog check every 10 seconds
#define BLE_RETRY_THROTTLE_MS      250    // Throttle retries to 250ms when queue buildup detected
#define BLE_BOND_PERSIST_TIMEOUT_MS 15000 // Bound first-pair transition recovery
#define BLE_COMPANION_START_TIMEOUT_MS 15000 // Release a secured link with no app data

// Connection parameters (units: interval=1.25ms, timeout=10ms)
#define BLE_SLAVE_LATENCY          4
#define BLE_CONN_SUP_TIMEOUT       200    // 2000ms

// Advertising parameters
#define BLE_ADV_INTERVAL_MIN       32     // 20ms (units: 0.625ms)
#define BLE_ADV_INTERVAL_MAX       244    // 152.5ms (units: 0.625ms)
#define BLE_ADV_FAST_TIMEOUT       30     // seconds

#if MESH_NRF52_DIRECT_COMPANION
#include "CompanionPeripheral.h"
using mesh_nrf52::peripheral;
using bond_keys_t = mesh_nrf52::bonds::Keys;
using BLEAdvertisingData = mesh_nrf52::Payload;
static auto& blePeripheral = peripheral;
static bool bond_load_keys(uint8_t, const ble_gap_addr_t* peer, bond_keys_t* keys) {
  return mesh_nrf52::bonds::load(*peer, *keys);
}
#else
static auto& blePeripheral = Bluefruit;
#endif

static SerialBLEInterface* instance = nullptr;

ble_gap_conn_params_t SerialBLEInterface::connectionParams(uint16_t interval) {
  // With latency 4, supervision must exceed ten connection intervals.
  // Allow twelve intervals where possible, within the 32-second BLE limit.
  const unsigned timeout = (3u * interval + 1u) / 2u;
  return {
      interval ? interval : mesh::ble::minInterval,
      interval ? interval : mesh::ble::maxInterval,
      BLE_SLAVE_LATENCY,
      uint16_t(timeout < BLE_CONN_SUP_TIMEOUT ? BLE_CONN_SUP_TIMEOUT
                                             : timeout > 3200 ? 3200 : timeout),
  };
}

#ifndef MESH_NRF52_FIXED_BLE_INTERVAL
void SerialBLEInterface::setPreferredInterval(uint16_t interval) {
  _preferred_interval.store(interval, std::memory_order_relaxed);
}

void SerialBLEInterface::servicePreferredInterval(bool transfer_pending, bool power_saving) {
  const uint16_t handle = _conn_handle;
  uint32_t generation;
  if (!recv_queue.snapshot(handle, generation)) return;
  const uint32_t now = millis();
  if (_interval_request_generation != generation) {
    _interval_request_generation = generation;
    _interval_requested = 0;  // A new connection starts with the normal interval.
    _interval_activity_at = now;
    _interval_retry_pending = false;
  }
  const bool notifications_completed =
      _interval_tx_completed.exchange(false, std::memory_order_relaxed);
  const bool busy = transfer_pending || hasPendingIO()
#if COMPANION_FEATURE_BLE_MOTA_SOURCE
      || _mota_stream.isActive()
#endif
      || !_companionDataSeen.load(std::memory_order_acquire);
  if (busy || notifications_completed) {
    _interval_activity_at = now;
  }
  // Allow the app to process one reply and enqueue the next before slowing.
  const uint16_t interval = power_saving && !busy && now - _interval_activity_at >= 3000
      ? _preferred_interval.load(std::memory_order_relaxed) : 0;
  if (interval == _interval_requested || (_interval_retry_pending && now - _interval_retry_at < 250)
      || !recv_queue.current(handle, generation)) return;
  const auto params = connectionParams(interval);
  _interval_retry_pending = sd_ble_gap_conn_param_update(handle, &params) == NRF_ERROR_BUSY;
  if (_interval_retry_pending) _interval_retry_at = now;
  else _interval_requested = interval;
}

__attribute__((noinline))
void SerialBLEInterface::formatConnectionTiming(char* reply, size_t capacity) const {
  const unsigned requested = _preferred_interval.load(std::memory_order_relaxed);
  const unsigned wanted = requested ? requested : mesh::ble::maxInterval;
  unsigned live = 0, latency = 0, timeout = 0;
  // The BLE event task can invalidate this connection on disconnect.
  taskENTER_CRITICAL();
  auto* conn = blePeripheral.Connection(_conn_handle);
  if (conn && conn->connected()) {
    live = conn->getConnectionInterval();
    latency = conn->getSlaveLatency();
    timeout = conn->getSupervisionTimeout();
  }
  taskEXIT_CRITICAL();
  snprintf(reply, capacity, live ? "Req %s%u.%02u ms, live %u.%02u ms L%u T%u ms"
                                 : "Req %s%u.%02u ms, link down",
           requested ? "" : "auto 15-", wanted * 5 / 4, wanted % 4 * 25,
           live * 5 / 4, live % 4 * 25, latency, timeout * 10);
}
#endif

#if defined(MESH_NRF52_BLE_TRACE) && MESH_NRF52_BLE_TRACE
void SerialBLEInterface::formatDebugState(char* reply, size_t capacity) {
  snprintf(reply, capacity,
      "> enabled=%u,ready=%u,handle=%u,secured=%u,adv=%u,conn=%u,data=%u,txq=%u,rxq=%u,recovery=%u,notify=%u,mtu=%u",
      (unsigned)_isEnabled, (unsigned)_begin_ready, (unsigned)_conn_handle,
      (unsigned)_isDeviceConnected, (unsigned)blePeripheral.Advertising.isRunning(),
      (unsigned)blePeripheral.connected(),
      (unsigned)_companionDataSeen.load(std::memory_order_acquire),
      (unsigned)send_queue_len, (unsigned)recv_queue.size(),
      (unsigned)_tx_disconnect_recovery.pending(),
      (unsigned)(_conn_handle != BLE_CONN_HANDLE_INVALID && bleuart.notifyEnabled(_conn_handle)),
      (unsigned)_debug_mtu.load());
}
void meshBleTraceState(char* reply, size_t capacity) {
  if (instance) instance->formatDebugState(reply, capacity);
  else snprintf(reply, capacity, "> Bluetooth not initialized");
}

void meshBleTraceIdentity(char* reply, size_t capacity) {
  if (!instance) {
    snprintf(reply, capacity, "> Bluetooth not initialized");
    return;
  }
  ble_gap_addr_t address = {};
  const uint32_t address_status = sd_ble_gap_addr_get(&address);
  // Read the real GAP name rather than the application's saved preferences.
  // The SDK returns a non-NUL-terminated byte string and the complete length,
  // even when it only copies the supplied buffer's bounded prefix.
  uint8_t name[32] = {};
  uint16_t name_length = sizeof(name);
  const uint32_t name_status = sd_ble_gap_device_name_get(name, &name_length);
  // The global SVC ABI guard protects these calls under LTO. Also retain the
  // explicit output reload barrier used by the other diagnostic SDK queries.
  __asm__ __volatile__("" ::: "memory");
  static const char hex[] = "0123456789abcdef";
  char address_hex[13] = {};
  if (address_status == NRF_SUCCESS) {
    for (size_t i = 0; i < sizeof(address.addr); ++i) {
      const uint8_t byte = address.addr[sizeof(address.addr) - 1 - i];
      address_hex[2 * i] = hex[byte >> 4];
      address_hex[2 * i + 1] = hex[byte & 15];
    }
  }
  char name_hex[2 * sizeof(name) + 1] = {};
  if (name_status == NRF_SUCCESS) {
    const size_t copied = name_length < sizeof(name) ? name_length : sizeof(name);
    for (size_t i = 0; i < copied; ++i) {
      name_hex[2 * i] = hex[name[i] >> 4];
      name_hex[2 * i + 1] = hex[name[i] & 15];
    }
  }
  snprintf(reply, capacity,
      "> a=%lu,t=%u,mac=%s,n=%lu,len=%u,hex=%s,adv=%u,scan=%u",
      (unsigned long)address_status,
      address_status == NRF_SUCCESS ? (unsigned)address.addr_type : 255u,
      address_hex, (unsigned long)name_status, (unsigned)name_length,
      name_hex, (unsigned)blePeripheral.Advertising.count(),
      (unsigned)blePeripheral.ScanResponse.count());
}

void meshBleTraceStack(char* reply, size_t capacity) {
  uint8_t enabled = 0;
  if (!instance || mesh_nrf52::softdeviceIsEnabled(enabled) != NRF_SUCCESS || !enabled) {
    snprintf(reply, capacity, "> Bluetooth not initialized");
    return;
  }
  // Query the running stack: a build's SDK setting or bootloader version
  // label alone cannot prove which SoftDevice firmware is installed.
  ble_version_t version = {};
  const uint32_t status = sd_ble_version_get(&version);
  __asm__ __volatile__("" ::: "memory");
  if (status != NRF_SUCCESS) {
    snprintf(reply, capacity, "> status=%lu", (unsigned long)status);
    return;
  }
  snprintf(reply, capacity, "> status=0,link_layer=%u,company=%u,fwid=0x%04x",
      (unsigned)version.version_number, (unsigned)version.company_id,
      (unsigned)version.subversion_number);
}

void meshBleTraceAdvertiser(char* reply, size_t capacity) {
  uint8_t enabled = 0;
  if (!instance || mesh_nrf52::softdeviceIsEnabled(enabled) != NRF_SUCCESS || !enabled) {
    snprintf(reply, capacity, "> Bluetooth not initialized");
    return;
  }
  // Query the SoftDevice directly to check the cached running flag. Its
  // advertising handle is private; bounded read-only enumeration avoids
  // assuming its value or depending on the framework's object layout.
  unsigned active = 0, idle = 0, invalid = 0;
  unsigned first_handle = BLE_GAP_ADV_SET_HANDLE_NOT_SET;
  uint32_t unexpected = NRF_SUCCESS;
  ble_gap_addr_t first_address = {};
  for (unsigned handle = 0; handle < BLE_GAP_ADV_SET_HANDLE_NOT_SET; ++handle) {
    ble_gap_addr_t address = {};
    const uint32_t status = sd_ble_gap_adv_addr_get((uint8_t)handle, &address);
    __asm__ __volatile__("" ::: "memory");
    if (status == NRF_SUCCESS) {
      if (!active) {
        first_handle = handle;
        first_address = address;
      }
      ++active;
    } else if (status == NRF_ERROR_INVALID_STATE) {
      ++idle;
    } else if (status == BLE_ERROR_INVALID_ADV_HANDLE) {
      ++invalid;
    } else {
      unexpected = status;
      break;
    }
  }
  ble_gap_privacy_params_t privacy = {};
  const uint32_t privacy_status = sd_ble_gap_privacy_get(&privacy);
  __asm__ __volatile__("" ::: "memory");
  snprintf(reply, capacity,
      "> cached=%u,active=%u,idle=%u,invalid=%u,error=%lu,h=%u,t=%u,mac=%02x%02x%02x%02x%02x%02x,privacy_status=%lu,privacy=%u,cycle=%u",
      (unsigned)blePeripheral.Advertising.isRunning(), active, idle, invalid,
      (unsigned long)unexpected, first_handle, (unsigned)first_address.addr_type,
      first_address.addr[5], first_address.addr[4], first_address.addr[3],
      first_address.addr[2], first_address.addr[1], first_address.addr[0],
      (unsigned long)privacy_status,
      privacy_status == NRF_SUCCESS ? (unsigned)privacy.privacy_mode : 0u,
      privacy_status == NRF_SUCCESS ? (unsigned)privacy.private_addr_cycle_s : 0u);
}

void meshBleTraceAdvertising(char* reply, size_t capacity) {
  if (!instance) {
    snprintf(reply, capacity, "> Bluetooth not initialized");
    return;
  }
  // Legacy advertising/scan-response bytes are public. Read the configured
  // payloads themselves: the GAP name getter cannot prove what addName copied.
  // Retain a hard 31-byte bound even if an invalid count is ever observed.
  const auto encode = [](BLEAdvertisingData& payload, char* output) -> unsigned {
    static const char hex[] = "0123456789abcdef";
    const unsigned count = payload.count();
    const uint8_t* bytes = payload.getData();
    const unsigned copied = bytes ? (count < 31u ? count : 31u) : 0u;
    for (unsigned i = 0; i < copied; ++i) {
      output[2 * i] = hex[bytes[i] >> 4];
      output[2 * i + 1] = hex[bytes[i] & 15];
    }
    output[2 * copied] = 0;
    return count;
  };
  char advertising_hex[63], scan_hex[63];
  const unsigned advertising_length = encode(blePeripheral.Advertising, advertising_hex);
  const unsigned scan_length = encode(blePeripheral.ScanResponse, scan_hex);
  snprintf(reply, capacity, "> adv_len=%u,adv_hex=%s,scan_len=%u,scan_hex=%s",
      advertising_length, advertising_hex, scan_length, scan_hex);
}
#endif

static bool formatDeviceName(char* dest, size_t capacity,
                             const char* prefix, const char* name) {
  if (dest == nullptr || capacity == 0 || prefix == nullptr || name == nullptr) {
    return false;
  }
  char resolved_name[32];
  const char* suffix = name;
  if (strcmp(name, "@@MAC") == 0) {
    ble_gap_addr_t addr;
    if (sd_ble_gap_addr_get(&addr) == NRF_SUCCESS) {
      snprintf(resolved_name, sizeof(resolved_name),
               "%02X%02X%02X%02X%02X%02X",
               addr.addr[5], addr.addr[4], addr.addr[3], addr.addr[2],
               addr.addr[1], addr.addr[0]);
      suffix = resolved_name;
    }
  }
  const int length = snprintf(dest, capacity, "%s%s", prefix, suffix);
  return length >= 0 && length < (int)capacity;
}

#if defined(COMPANION_RADIO_FULL) && COMPANION_RADIO_FULL
// Cache the small SoftDevice system-attribute image for warm reconnects.
// Both backends also save it in the peer's bond record for cold boot.
// Clients that retain their subscription need it to receive replies after
// reboot. SoftDeviceSvcCompat.h protects the SDK queries under LTO.
static constexpr uint16_t CCCD_RAM_CACHE_MAX = 128;
static constexpr uint32_t CCCD_SYS_ATTR_FLAGS =
    BLE_GATTS_SYS_ATTR_FLAG_SYS_SRVCS | BLE_GATTS_SYS_ATTR_FLAG_USR_SRVCS;
struct CccdRamCache {
  uint8_t attrs[CCCD_RAM_CACHE_MAX] = {};
  uint16_t length = 0;
  ble_gap_addr_t peer = {};
  std::atomic<bool> valid{false};
};
static CccdRamCache cccd_ram_cache;
static bool cccd_written_this_connection = false;

static bool cccdPeersMatch(const ble_gap_addr_t& a,
                           const ble_gap_addr_t& b) {
  if (a.addr_type == b.addr_type
      && memcmp(a.addr, b.addr, sizeof(a.addr)) == 0) return true;

  // iPhones may reconnect from a different resolvable private address. The
  // stored bond maps both addresses to the same stable peer identity.
  ble_gap_addr_t a_lookup = a;
  ble_gap_addr_t b_lookup = b;
  bond_keys_t a_keys;
  bond_keys_t b_keys;
  return bond_load_keys(BLE_GAP_ROLE_PERIPH, &a_lookup, &a_keys)
      && bond_load_keys(BLE_GAP_ROLE_PERIPH, &b_lookup, &b_keys)
      && a_keys.peer_id.id_addr_info.addr_type
             == b_keys.peer_id.id_addr_info.addr_type
      && memcmp(a_keys.peer_id.id_addr_info.addr,
                b_keys.peer_id.id_addr_info.addr,
                sizeof(a_keys.peer_id.id_addr_info.addr)) == 0;
}

bool mesh_nrf52_restore_ram_cccd(uint16_t handle,
                                  const ble_gap_addr_t* peer) {
  if (!cccd_ram_cache.valid.load(std::memory_order_acquire)
      || cccd_written_this_connection || !peer
      || !cccdPeersMatch(cccd_ram_cache.peer, *peer)) {
    BLE_DEBUG_PRINTLN("CCCD RAM not restored at initialization: valid=%u written=%u",
                      (unsigned)cccd_ram_cache.valid.load(std::memory_order_relaxed),
                      (unsigned)cccd_written_this_connection);
    return false;
  }
  // The first sys_attr_set on a connection must contain the saved CCCD.
  // Bluefruit's no-file fallback initializes everything to off otherwise.
  const uint32_t status = sd_ble_gatts_sys_attr_set(
      handle, cccd_ram_cache.attrs, cccd_ram_cache.length,
      CCCD_SYS_ATTR_FLAGS);
  meshBleTrace(0xf041, handle, status, cccd_ram_cache.length);
  if (status != NRF_SUCCESS) {
    BLE_DEBUG_PRINTLN("CCCD RAM initialization failed: %lu",
                      (unsigned long)status);
    cccd_ram_cache.valid.store(false, std::memory_order_release);
    return false;
  }
  BLE_DEBUG_PRINTLN("CCCD RAM initialized: len=%u",
                    (unsigned)cccd_ram_cache.length);
  return true;
}

static void captureCccdInRam(uint16_t handle, const ble_gap_addr_t& peer) {
  cccd_ram_cache.valid.store(false, std::memory_order_release);
  uint16_t length = sizeof(cccd_ram_cache.attrs);
  const uint32_t status = sd_ble_gatts_sys_attr_get(
      handle, cccd_ram_cache.attrs, &length, CCCD_SYS_ATTR_FLAGS);
  // Retain a local reload barrier in addition to the global SVC ABI guard.
  // The original SDK wrapper does not declare writes through this pointer.
  __asm__ __volatile__("" ::: "memory");
  meshBleTrace(0xf042, handle, status, length);
  if (status != NRF_SUCCESS || length == 0
      || length > CCCD_RAM_CACHE_MAX) {
    BLE_DEBUG_PRINTLN("CCCD RAM capture: status=%lu len=%u",
                      (unsigned long)status, (unsigned)length);
    return;
  }
  cccd_ram_cache.length = length;
  cccd_ram_cache.peer = peer;
  cccd_ram_cache.valid.store(true, std::memory_order_release);
  BLE_DEBUG_PRINTLN("CCCD RAM captured: len=%u", (unsigned)length);
}

#if !MESH_NRF52_DIRECT_COMPANION
static void captureCccdDeferred(uint16_t handle, ble_gap_addr_t* peer) {
  if (peer) captureCccdInRam(handle, *peer);
}
#endif
#endif

static bool isBondAuthenticationFailure(uint8_t reason) {
  return reason == BLE_HCI_AUTHENTICATION_FAILURE ||
         reason == BLE_HCI_STATUS_CODE_PIN_OR_KEY_MISSING ||
         reason == BLE_HCI_CONN_TERMINATED_DUE_TO_MIC_FAILURE;
}

void SerialBLEInterface::onConnect(uint16_t connection_handle) {
  meshBleTrace(0xf001, connection_handle);
#if defined(MESH_NRF52_BLE_TRACE) && MESH_NRF52_BLE_TRACE
  mesh_ble_trace.connects.fetch_add(1);
#endif
  BLE_DEBUG_PRINTLN("SerialBLEInterface: connected handle=0x%04X", connection_handle);
  if (instance) {
    // A queued connect callback can arrive after disable() stopped advertising
    // and sampled an invalid handle, including after it was enabled again.
    // Do not admit a link whose physical RX observation was invalidated.
    // In the pinned Bluefruit core the BLE worker (priority 3) reaches our raw
    // observer before the deferred callback task (priority 2) can run: the
    // intervening peripheral CONNECT handlers do not block or yield.
    if (!instance->_isEnabled
        || !instance->recv_queue.hasConnection(connection_handle)) {
      if (instance->_conn_handle == BLE_CONN_HANDLE_INVALID
          || instance->_conn_handle == connection_handle) {
        instance->_conn_handle = connection_handle;
        instance->_isDeviceConnected = false;
        instance->_security_timer.cancel();
        instance->_companion_start_timer.cancel();
        instance->disconnect();
      } else {
        sd_ble_gap_disconnect(connection_handle, BLE_HCI_REMOTE_USER_TERMINATED_CONNECTION);
      }
      return;
    }
    instance->_pairingRequestPending.store(false, std::memory_order_release);
    instance->_conn_handle = connection_handle;
    instance->_isDeviceConnected = false;
    instance->_security_timer.start(millis());
    instance->_companion_start_timer.cancel();
    instance->_companionDataSeen.store(false, std::memory_order_release);
    instance->clearBuffers();
#if COMPANION_FEATURE_BLE_MOTA_SOURCE
    instance->setMotaStreamActive(false);
#endif
  }
}

void SerialBLEInterface::onDisconnect(uint16_t connection_handle, uint8_t reason) {
  meshBleTrace(0xf002, connection_handle, reason);
#if defined(MESH_NRF52_BLE_TRACE) && MESH_NRF52_BLE_TRACE
  mesh_ble_trace.disconnects.fetch_add(1);
  mesh_ble_trace.last_reason.store(reason);
  mesh_ble_trace.last_disconnect_ms.store(millis());
#endif
  BLE_DEBUG_PRINTLN("SerialBLEInterface: disconnected handle=0x%04X reason=%u", connection_handle, reason);
  if (instance) {
    if (instance->_conn_handle == connection_handle
        && !instance->recv_queue.hasConnection(connection_handle)) {
      instance->_pairingRequestPending.store(false, std::memory_order_release);
      instance->_conn_handle = BLE_CONN_HANDLE_INVALID;
      instance->_isDeviceConnected = false;
      instance->_security_timer.cancel();
      instance->_companion_start_timer.cancel();
      instance->clearBuffers();
#if COMPANION_FEATURE_BLE_MOTA_SOURCE
      instance->setMotaStreamActive(false);
#endif
    }
  }
}

#if COMPANION_FEATURE_BLE_MOTA_SOURCE
void SerialBLEInterface::onMotaResponse(
    uint16_t conn_handle,
#if !MESH_NRF52_DIRECT_COMPANION
    BLECharacteristic* characteristic,
#endif
    uint8_t* data, uint16_t length) {
  if (!instance
#if !MESH_NRF52_DIRECT_COMPANION
      || characteristic != &instance->_mota_response
#endif
      || instance->_conn_handle != conn_handle || !instance->isConnected()
      || !instance->_mota_stream.isActive()) {
    return;
  }

  if (length == 0 || length > mesh::ota::BLE_MOTA_RESPONSE_MAX
      || !instance->_mota_stream.pushRx(data, length)) {
    // A response that cannot fit intact would make the byte stream ambiguous.
    // Disable the link so the current transaction times out and the main loop
    // detaches it instead of consuming a partial or injected frame.
    instance->setMotaStreamActive(false);
  } else {
    instance->_companionDataSeen.store(true, std::memory_order_release);
    instance->_companion_start_timer.cancel();
  }
}

size_t SerialBLEInterface::sendMotaRequest(void* context,
                                           const uint8_t* data,
                                           size_t length) {
  SerialBLEInterface* self = static_cast<SerialBLEInterface*>(context);
  if (!self || !data || length == 0
      || length > mesh::ota::BLE_MOTA_REQUEST_MAX
      || !self->isMotaChannelReady() || !self->_mota_stream.isActive()) {
    return 0;
  }
#if MESH_NRF52_DIRECT_COMPANION
  return self->_mota_request.write(self->_conn_handle, data, length);
#else
  return self->_mota_request.notify(self->_conn_handle, data, length)
             ? length : 0;
#endif
}
#endif

void SerialBLEInterface::onSecured(uint16_t connection_handle) {
  meshBleTrace(0xf003, connection_handle);
  BLE_DEBUG_PRINTLN("SerialBLEInterface: onSecured handle=0x%04X", connection_handle);
  if (instance) {
    if (instance->_conn_handle == connection_handle
        && !instance->recv_queue.hasConnection(connection_handle)) {
      instance->_isDeviceConnected = false;
      instance->_security_timer.cancel();
      instance->_companion_start_timer.cancel();
      instance->disconnect();
      return;
    }
    if (instance->isValidConnection(connection_handle, true)) {
      auto* conn = blePeripheral.Connection(connection_handle);
      if (conn == nullptr || !conn->secured()) {
        BLE_DEBUG_PRINTLN("SerialBLEInterface: security update did not secure the link");
        instance->_isDeviceConnected = false;
        instance->_security_timer.cancel();
        // A security failure may be transient; retain the peer bond.
        instance->disconnect();
        return;
      }

      instance->_isDeviceConnected = true;
      instance->recv_queue.secure(connection_handle);
#if defined(MESH_NRF52_BLE_TRACE) && MESH_NRF52_BLE_TRACE
      mesh_ble_trace.secured.fetch_add(1);
      meshBleTrace(0xf006, connection_handle, conn->bonded(),
                   instance->bleuart.notifyEnabled(connection_handle));
#endif
      if (conn->bonded()) {
        instance->noteSuccessfulConnection(conn->getPeerAddr());
      } else {
        BLE_DEBUG_PRINTLN(
            "SerialBLEInterface: secured connection was not bonded");
      }
      instance->_security_timer.cancel();
      if (!instance->_companionDataSeen.load(std::memory_order_acquire)) {
        instance->_companion_start_timer.start(millis());
      }
      
      // Start at the default timing so service discovery and the Companion
      // handshake finish before requesting a slower link.
      const auto conn_params = connectionParams();
      uint32_t err_code = sd_ble_gap_conn_param_update(connection_handle, &conn_params);
      meshBleTrace(0xf011, connection_handle, err_code,
                   conn_params.slave_latency | (uint32_t(conn_params.conn_sup_timeout) << 16));
      if (err_code == NRF_SUCCESS) {
        BLE_DEBUG_PRINTLN("Connection parameter update requested: %u-%ums interval, latency=%u, %ums timeout",
                         conn_params.min_conn_interval * 5 / 4,  // convert to ms (1.25ms units)
                         conn_params.max_conn_interval * 5 / 4,
                         conn_params.slave_latency,
                         conn_params.conn_sup_timeout * 10);  // convert to ms (10ms units)
      } else {
        BLE_DEBUG_PRINTLN("Failed to request connection parameter update: %lu", err_code);
      }
    } else {
      BLE_DEBUG_PRINTLN("onSecured: ignoring stale/duplicate callback");
    }
  }
}

bool SerialBLEInterface::onPairingPasskey(uint16_t connection_handle, uint8_t const passkey[6], bool match_request) {
  meshBleTrace(0xf004, connection_handle, match_request);
  (void)passkey;
  BLE_DEBUG_PRINTLN("SerialBLEInterface: pairing passkey request match=%d", match_request);
  if (instance && instance->isValidConnection(connection_handle)) {
    instance->_pairingRequestPending.store(true, std::memory_order_release);
  }
  return true;
}

void SerialBLEInterface::onPairingComplete(uint16_t connection_handle, uint8_t auth_status) {
  meshBleTrace(0xf005, connection_handle, auth_status);
  BLE_DEBUG_PRINTLN("SerialBLEInterface: pairing complete handle=0x%04X status=%u", connection_handle, auth_status);
  if (instance) {
    if (instance->isValidConnection(connection_handle)) {
      if (auth_status == BLE_GAP_SEC_STATUS_SUCCESS) {
        BLE_DEBUG_PRINTLN("SerialBLEInterface: pairing successful");
        auto* conn = blePeripheral.Connection(connection_handle);
        if (conn != nullptr && conn->secured()) {
          // Bluefruit may invoke onSecured before it marks a newly paired
          // connection as bonded. Record the completed pairing here as well;
          // resolveSuccessfulPeer() will keep the event pending until the
          // deferred bond write can be loaded.
          instance->noteSuccessfulConnection(conn->getPeerAddr());
        }
      } else {
        BLE_DEBUG_PRINTLN("SerialBLEInterface: pairing failed; keeping existing bond");
        instance->_isDeviceConnected = false;
        instance->_security_timer.cancel();
        instance->disconnect();
      }
    } else {
      BLE_DEBUG_PRINTLN("onPairingComplete: ignoring stale callback");
    }
  }
}

void SerialBLEInterface::onBLEEvent(ble_evt_t* evt) {
#if defined(MESH_NRF52_BLE_TRACE) && MESH_NRF52_BLE_TRACE
  uint32_t detail = 0, extra = 0;
  const ble_gap_conn_params_t* params = nullptr;
  if (evt->header.evt_id == BLE_GAP_EVT_CONNECTED) {
    params = &evt->evt.gap_evt.params.connected.conn_params;
  } else if (evt->header.evt_id == BLE_GAP_EVT_CONN_PARAM_UPDATE) {
    params = &evt->evt.gap_evt.params.conn_param_update.conn_params;
  } else if (evt->header.evt_id == BLE_GAP_EVT_DISCONNECTED) {
    detail = evt->evt.gap_evt.params.disconnected.reason;
  } else if (evt->header.evt_id == BLE_GAP_EVT_ADV_SET_TERMINATED) {
    detail = evt->evt.gap_evt.params.adv_set_terminated.reason;
  }
  if (evt->header.evt_id == BLE_GAP_EVT_AUTH_STATUS) {
    const auto& auth = evt->evt.gap_evt.params.auth_status;
    detail = auth.auth_status;
    extra = auth.error_src | (auth.bonded << 8) | (auth.lesc << 9);
  } else if (evt->header.evt_id == BLE_GAP_EVT_CONN_SEC_UPDATE) {
    const auto& sec = evt->evt.gap_evt.params.conn_sec_update.conn_sec;
    detail = sec.sec_mode.sm | (sec.sec_mode.lv << 8);
    extra = sec.encr_key_size;
  } else if (evt->header.evt_id == BLE_GAP_EVT_TIMEOUT) {
    detail = evt->evt.gap_evt.params.timeout.src;
  } else if (evt->header.evt_id == BLE_GATTS_EVT_WRITE) {
    const auto& write = evt->evt.gatts_evt.params.write;
    detail = write.handle | (write.len << 16);
    extra = write.op;
    if (write.uuid.type == BLE_UUID_TYPE_BLE
        && write.uuid.uuid == BLE_UUID_DESCRIPTOR_CLIENT_CHAR_CONFIG) {
      extra |= 0x100;
      // Only a descriptor's public subscription bits; never characteristic data.
      if (write.len == 2) extra |= (write.data[0] | (write.data[1] << 8)) << 16;
    }
  } else if (evt->header.evt_id == BLE_GATTS_EVT_EXCHANGE_MTU_REQUEST) {
    detail = evt->evt.gatts_evt.params.exchange_mtu_request.client_rx_mtu;
  } else if (evt->header.evt_id == BLE_GATTS_EVT_HVN_TX_COMPLETE) {
    detail = evt->evt.gatts_evt.params.hvn_tx_complete.count;
  } else if (evt->header.evt_id == BLE_GATTS_EVT_TIMEOUT) {
    detail = evt->evt.gatts_evt.params.timeout.src;
  } else if (evt->header.evt_id == BLE_GAP_EVT_PHY_UPDATE) {
    const auto& phy = evt->evt.gap_evt.params.phy_update;
    detail = phy.status;
    extra = phy.tx_phy | (phy.rx_phy << 8);
  } else if (evt->header.evt_id == BLE_GAP_EVT_DATA_LENGTH_UPDATE) {
    const auto& data = evt->evt.gap_evt.params.data_length_update.effective_params;
    detail = data.max_tx_octets | (data.max_rx_octets << 16);
    extra = data.max_tx_time_us | (data.max_rx_time_us << 16);
  }
  if (params) {
    detail = params->min_conn_interval | (params->max_conn_interval << 16);
    extra = params->slave_latency | (params->conn_sup_timeout << 16);
  }
  meshBleTrace(evt->header.evt_id, evt->evt.common_evt.conn_handle, detail, extra);
#else
  meshBleTrace(evt->header.evt_id, evt->evt.common_evt.conn_handle);
#endif
  if (!instance) return;

#if defined(NRF52_PLATFORM) && !defined(MESH_NRF52_FIXED_BLE_INTERVAL)
  if (evt->header.evt_id == BLE_GATTS_EVT_HVN_TX_COMPLETE
      && evt->evt.common_evt.conn_handle == instance->_conn_handle) {
    instance->_interval_tx_completed.store(true, std::memory_order_relaxed);
  }
#endif

#if defined(MESH_NRF52_BLE_TRACE) && MESH_NRF52_BLE_TRACE
  if (evt->header.evt_id == BLE_GAP_EVT_CONNECTED
      || evt->header.evt_id == BLE_GATTS_EVT_EXCHANGE_MTU_REQUEST) {
    auto* conn = blePeripheral.Connection(evt->evt.common_evt.conn_handle);
    instance->_debug_mtu.store(conn ? conn->getMtu() : 0);
  } else if (evt->header.evt_id == BLE_GAP_EVT_DISCONNECTED) {
    instance->_debug_mtu.store(0);
  }
#endif

  if (evt->header.evt_id == BLE_GAP_EVT_CONNECTED) {
    ble_gap_evt_connected_t const* connected = &evt->evt.gap_evt.params.connected;
    if (connected->role == BLE_GAP_ROLE_PERIPH) {
      // Observe the physical session in the BLE worker before its deferred
      // onConnect callback. A disable/re-enable between the event and that
      // callback must not allow the old link to reopen the RX queue.
      instance->recv_queue.connect(evt->evt.gap_evt.conn_handle);
      instance->_peer_address = connected->peer_addr;
      instance->_peer_address_valid = true;
      instance->_peer_connection_handle = evt->evt.gap_evt.conn_handle;
#if defined(COMPANION_RADIO_FULL) && COMPANION_RADIO_FULL
      cccd_written_this_connection = false;
      BLE_DEBUG_PRINTLN("CCCD RAM connect: cached=%u",
                        (unsigned)cccd_ram_cache.valid.load(std::memory_order_relaxed));
#endif
    }
  } else if (evt->header.evt_id == BLE_GAP_EVT_AUTH_STATUS) {
    // Count the synchronous result once, even if the phone disconnects
    // before the deferred pairing callback. Re-encryption uses SEC_UPDATE.
    if (evt->evt.gap_evt.conn_handle != instance->_peer_connection_handle) return;
    const auto& auth = evt->evt.gap_evt.params.auth_status;
    if (auth.auth_status == BLE_GAP_SEC_STATUS_SUCCESS && auth.bonded) {
      mesh::ble::pinBackoff().paired();
    } else if (auth.auth_status == BLE_GAP_SEC_STATUS_CONFIRM_VALUE
               || auth.auth_status == BLE_GAP_SEC_STATUS_DHKEY_FAILURE) {
      // SoftDevice encodes SMP failures with bit 7 set.
      mesh::ble::pinBackoff().rejected(auth.auth_status & 0x7f, millis());
    }
  } else if (evt->header.evt_id == BLE_GAP_EVT_CONN_SEC_UPDATE) {
    uint16_t conn_handle = evt->evt.gap_evt.conn_handle;
    auto* conn = blePeripheral.Connection(conn_handle);
    if (conn_handle == instance->_peer_connection_handle &&
        conn != nullptr && conn->connected() && !conn->secured()) {
      BLE_DEBUG_PRINTLN("CONN_SEC_UPDATE: link is not secured, bonded=%d", conn->bonded());
      instance->_isDeviceConnected = false;
      instance->_security_timer.cancel();
      sd_ble_gap_disconnect(conn_handle, BLE_HCI_REMOTE_USER_TERMINATED_CONNECTION);
    }
#if defined(COMPANION_RADIO_FULL) && COMPANION_RADIO_FULL
  } else if (evt->header.evt_id == BLE_GATTS_EVT_WRITE) {
    const ble_gatts_evt_write_t& write = evt->evt.gatts_evt.params.write;
    if (write.uuid.type == BLE_UUID_TYPE_BLE
        && write.uuid.uuid == BLE_UUID_DESCRIPTOR_CLIENT_CHAR_CONFIG
        && instance->_peer_address_valid) {
      cccd_written_this_connection = true;
      BLE_DEBUG_PRINTLN("CCCD RAM write: len=%u value=%u",
                        (unsigned)write.len,
                        (unsigned)(write.len ? write.data[0] : 0));
      // Mirror Bluefruit's deferred CCCD save timing for the warm RAM cache.
      // Reading during the BLE event is too early: sys_attr_get succeeds but
      // returns the pre-write CCCD even though notifyEnabled() is already on.
      cccd_ram_cache.valid.store(false, std::memory_order_release);
#if MESH_NRF52_DIRECT_COMPANION
      captureCccdInRam(evt->evt.gatts_evt.conn_handle, instance->_peer_address);
#else
      if (!ada_callback(&instance->_peer_address,
                        sizeof(instance->_peer_address), captureCccdDeferred,
                        evt->evt.gatts_evt.conn_handle,
                        &instance->_peer_address)) {
        BLE_DEBUG_PRINTLN("CCCD RAM capture could not be queued");
      }
#endif
    }
#endif
  } else if (evt->header.evt_id == BLE_GATTS_EVT_SYS_ATTR_MISSING) {
    BLE_DEBUG_PRINTLN("CCCD RAM system attributes missing");
  } else if (evt->header.evt_id == BLE_GAP_EVT_DISCONNECTED) {
    instance->recv_queue.disconnect(evt->evt.gap_evt.conn_handle);
    if (evt->evt.gap_evt.conn_handle != instance->_peer_connection_handle) return;
    ble_gap_evt_disconnected_t const* disconnected = &evt->evt.gap_evt.params.disconnected;
    if (isBondAuthenticationFailure(disconnected->reason)) {
      BLE_DEBUG_PRINTLN("SerialBLEInterface: authentication disconnect; keeping bond");
    }
#if defined(COMPANION_RADIO_FULL) && COMPANION_RADIO_FULL
    cccd_written_this_connection = false;
#endif
    instance->_peer_address_valid = false;
    instance->_peer_connection_handle = BLE_CONN_HANDLE_INVALID;
#if !defined(MESH_NRF52_S113)
  // Only a central receives this request. S113 supports peripheral links.
  } else if (evt->header.evt_id == BLE_GAP_EVT_CONN_PARAM_UPDATE_REQUEST) {
    uint16_t conn_handle = evt->evt.gap_evt.conn_handle;
    if (instance->isValidConnection(conn_handle)) {
      BLE_DEBUG_PRINTLN("CONN_PARAM_UPDATE_REQUEST: handle=0x%04X, min_interval=%u, max_interval=%u, latency=%u, timeout=%u",
                       conn_handle,
                       evt->evt.gap_evt.params.conn_param_update_request.conn_params.min_conn_interval,
                       evt->evt.gap_evt.params.conn_param_update_request.conn_params.max_conn_interval,
                       evt->evt.gap_evt.params.conn_param_update_request.conn_params.slave_latency,
                       evt->evt.gap_evt.params.conn_param_update_request.conn_params.conn_sup_timeout);
      
      uint32_t err_code = sd_ble_gap_conn_param_update(conn_handle, NULL);
      if (err_code == NRF_SUCCESS) {
        BLE_DEBUG_PRINTLN("Accepted CONN_PARAM_UPDATE_REQUEST (using PPCP)");
      } else {
        BLE_DEBUG_PRINTLN("ERROR: Failed to accept CONN_PARAM_UPDATE_REQUEST: 0x%08X", err_code);
      }
    } else {
      BLE_DEBUG_PRINTLN("CONN_PARAM_UPDATE_REQUEST: ignoring stale callback for handle=0x%04X", conn_handle);
    }
#endif
  }
}

void SerialBLEInterface::noteSuccessfulConnection(
    const ble_gap_addr_t& peer_address) {
  if (_stealth_pair_once) {
    _advertisingSuppressed.store(true, std::memory_order_release);
    blePeripheral.Advertising.restartOnDisconnect(false);
  }

  if (!_successfulConnectionPending.load(std::memory_order_acquire)) {
    _successful_peer_address = peer_address;
    _successfulConnectionStarted.store(
        (uint32_t)millis(), std::memory_order_relaxed);
    _successfulConnectionPending.store(true, std::memory_order_release);
  }
}

bool SerialBLEInterface::resolveSuccessfulPeer(
    mesh::companion::BluetoothPeerIdentity& peer) const {
  ble_gap_addr_t lookup = _successful_peer_address;
  bond_keys_t keys;
  if (!bond_load_keys(BLE_GAP_ROLE_PERIPH, &lookup, &keys)) {
    return false;
  }

  const ble_gap_addr_t& identity = keys.peer_id.id_addr_info;
  if (identity.addr_type == BLE_GAP_ADDR_TYPE_PUBLIC) {
    peer.type = mesh::companion::BLUETOOTH_PEER_ADDRESS_PUBLIC;
  } else if (identity.addr_type == BLE_GAP_ADDR_TYPE_RANDOM_STATIC) {
    peer.type = mesh::companion::BLUETOOTH_PEER_ADDRESS_RANDOM;
  } else {
    return false;
  }
  for (size_t i = 0; i < mesh::companion::BLUETOOTH_MAC_BYTES; i++) {
    peer.address[i] = identity.addr[
        mesh::companion::BLUETOOTH_MAC_BYTES - 1 - i];
  }
  return mesh::companion::isValidBluetoothPeerIdentity(peer);
}

bool SerialBLEInterface::configureBondedOnlyAdvertising(
    const mesh::companion::BluetoothPeerIdentity& peer,
    bool require_stored_bond) {
  if (!mesh::companion::isValidBluetoothPeerIdentity(peer)) return false;

  ble_gap_addr_t native_peer = {};
  native_peer.addr_type =
      peer.type == mesh::companion::BLUETOOTH_PEER_ADDRESS_PUBLIC
          ? BLE_GAP_ADDR_TYPE_PUBLIC
          : BLE_GAP_ADDR_TYPE_RANDOM_STATIC;
  for (size_t i = 0; i < mesh::companion::BLUETOOTH_MAC_BYTES; i++) {
    native_peer.addr[i] = peer.address[
        mesh::companion::BLUETOOTH_MAC_BYTES - 1 - i];
  }

  ble_gap_addr_t lookup = native_peer;
  bond_keys_t keys;
  if (!bond_load_keys(BLE_GAP_ROLE_PERIPH, &lookup, &keys)
      || keys.peer_id.id_addr_info.addr_type != native_peer.addr_type
      || memcmp(keys.peer_id.id_addr_info.addr, native_peer.addr,
                sizeof(native_peer.addr)) != 0) {
    if (require_stored_bond) {
      requestBondedOnlyRecovery("saved peer bond is unavailable");
    }
    return false;
  }

  if (isAdvertising() && !blePeripheral.Advertising.stop()) {
    requestBondedOnlyRecovery("general advertising could not stop");
    return false;
  }

  // A bonded phone may reconnect from a resolvable private address. Loading
  // its identity key lets the SoftDevice put a current RPA in TargetA instead
  // of directing advertisements only to the phone's static identity address.
  const ble_gap_id_key_t* peer_identities[] = {&keys.peer_id};
  const uint32_t identity_error = sd_ble_gap_device_identities_set(
      peer_identities, nullptr, 1);
  if (identity_error != NRF_SUCCESS) {
    BLE_DEBUG_PRINTLN(
        "SerialBLEInterface: peer identity-list setup failed: %lu",
        (unsigned long)identity_error);
    requestBondedOnlyRecovery("peer identity-list setup failed");
    return false;
  }

  // Legacy directed advertisements do not carry an advertising or scan
  // response payload. Leaving the normal name/service payload configured can
  // make the SoftDevice reject the directed advertising parameters.
  blePeripheral.Advertising.clearData();
  blePeripheral.ScanResponse.clearData();
  blePeripheral.Advertising.setType(
      BLE_GAP_ADV_TYPE_CONNECTABLE_NONSCANNABLE_DIRECTED);
  blePeripheral.Advertising.setPeerAddress(native_peer);
  blePeripheral.Advertising.restartOnDisconnect(_isEnabled);
  _bonded_only = true;
  _stealth_pair_once = false;
  _advertisingSuppressed.store(false, std::memory_order_release);

  if (_isEnabled && _conn_handle == BLE_CONN_HANDLE_INVALID
      && !startAdvertising("directed advertising failed to start")) {
    return false;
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
  blePeripheral.Advertising.restartOnDisconnect(false);
  if (isAdvertising()) blePeripheral.Advertising.stop();
}

bool SerialBLEInterface::advertisingAllowed() const {
  return _isEnabled
      && !_advertisingSuppressed.load(std::memory_order_acquire)
      && !_bondedOnlyRecoveryPending.load(std::memory_order_acquire);
}

bool SerialBLEInterface::startAdvertising(const char* failure_cause) {
  if (!advertisingAllowed()) return false;
  const bool started = blePeripheral.Advertising.start(0);
  mesh::bletx::advertisingPower().store(started ? blePeripheral.getTxPower() : mesh::bletx::AdvertisingPowerUnknown);
  meshBleTrace(0xf012, 0xffff, started, _bonded_only);
  if (started) return true;
  if (_bonded_only) requestBondedOnlyRecovery(failure_cause);
  return false;
}

void SerialBLEInterface::configureAdvertisingData() {
  blePeripheral.Advertising.clearData();
#if MESH_NRF52_DIRECT_COMPANION
  peripheral.Advertising.uart(peripheral.power);
#else
  blePeripheral.Advertising.addFlags(BLE_GAP_ADV_FLAGS_LE_ONLY_GENERAL_DISC_MODE);
  blePeripheral.Advertising.addTxPower();
  blePeripheral.Advertising.addService(bleuart);
#endif
}

bool SerialBLEInterface::setPin(uint32_t pin_code) {
  if (!_begin_ready || pin_code > 999999) return false;
  char pin[7];
  snprintf(pin, sizeof(pin), "%06lu", (unsigned long)pin_code);
#if MESH_NRF52_DIRECT_COMPANION
  return mesh_nrf52::gatt::setPin(pin);
#else
  return Bluefruit.Security.setPIN(pin);
#endif
}

bool SerialBLEInterface::begin(const char* prefix, const char* name,
                               uint32_t pin_code,
                               const uint8_t* custom_address,
                               bool clear_bonds, bool stealth_pair_once,
                               const mesh::companion::BluetoothPeerIdentity*
                                   bonded_only_peer) {
  // We cannot safely reinitialize a partly started SoftDevice: doing
  // so leaks worker tasks, FIFOs and GATT registrations on every retry. Keep
  // USB/UI usable after a failed start; recovery requires a corrected build
  // or configuration and a reboot.
  if (_begin_attempted) return _begin_ready;
  _begin_attempted = true;
  _begin_failure[0] = 0;
  instance = this;
  meshBleTrace(0xf000, 0xffff, NRF_POWER->RESETREAS, mesh::bletx::configured(mesh::bletx::preference()));
  _successfulConnectionPending.store(false, std::memory_order_release);
  _successfulConnectionStarted.store(0, std::memory_order_relaxed);
  _companionDataSeen.store(false, std::memory_order_release);
  _companion_start_timer.cancel();
  _bondedOnlyRecoveryPending.store(false, std::memory_order_release);
  _advertisingSuppressed.store(false, std::memory_order_release);
  _stealth_pair_once = stealth_pair_once;
  _bonded_only = false;
  _bonded_only_configure_pending = false;
  _pending_bonded_peer = mesh::companion::BluetoothPeerIdentity();

  char charpin[7];
  snprintf(charpin, sizeof(charpin), "%06lu", (unsigned long)pin_code);
  
#if MESH_NRF52_DIRECT_COMPANION
  if (pin_code > 999999 || !peripheral.begin(runBle) ||
      !mesh_nrf52::bonds::begin(clear_bonds) || !mesh_nrf52::gatt::setPin(charpin)) {
    strcpy(_begin_failure, "Bluetooth stack, bond store or passkey unavailable");
    instance = nullptr;
    return false;
  }
#else
  mesh_nrf52::applyBluetoothLedPolicy();
  // Configure individual connection values rather than the all-or-nothing
  // Bluefruit preset. Defaults are identical to BANDWIDTH_MAX; constrained
  // board profiles can lower event/buffer reservations without shrinking the
  // Companion's negotiated 247-byte MTU.
  Bluefruit.configPrphConn(COMPANION_BLE_PRPH_MTU,
                           COMPANION_BLE_PRPH_EVENT_LENGTH,
                           COMPANION_BLE_PRPH_HVN_QUEUE,
                           COMPANION_BLE_PRPH_WRCMD_QUEUE);
  // The pinned nRF52 core is built with LTO. Its internal xTaskCreate() calls
  // are resolved before the application's linker wrappers, so a wrapper-based
  // task observation incorrectly reports that the BLE/SOC workers never
  // started. Bluefruit.begin() is the reliable startup result available to
  // this application.
  // A partial/failed begin must not leave the current loop's cached
  // SoftDevice state eligible for bare-metal sleep.
  mesh_nrf52::sleepCycleState().invalidate();
  if (!Bluefruit.begin()) {
    uint8_t softdevice_enabled = 0;
    const uint32_t softdevice_status =
        mesh_nrf52::softdeviceIsEnabled(softdevice_enabled);
    ble_gap_addr_t address = {};
    const uint32_t gap_status = softdevice_enabled
        ? sd_ble_gap_addr_get(&address) : NRF_ERROR_INVALID_STATE;
    snprintf(_begin_failure, sizeof(_begin_failure),
             "Bluefruit begin failed (SD %lu/%u, GAP %lu)",
             (unsigned long)softdevice_status,
             (unsigned)softdevice_enabled,
             (unsigned long)gap_status);
    instance = nullptr;
    mesh::usbLoggingPort().println(
        _begin_failure);
    return false;
  }

  mesh_nrf52::bluetoothLedStarted();
  if (clear_bonds) Bluefruit.Periph.clearBonds();

#endif
  if (custom_address != nullptr) {
    if (!mesh::companion::isValidBluetoothMac(custom_address)) {
      strncpy(_begin_failure, "custom Bluetooth MAC is invalid",
              sizeof(_begin_failure) - 1);
      _begin_failure[sizeof(_begin_failure) - 1] = 0;
      instance = nullptr;
      BLE_DEBUG_PRINTLN("Custom Bluetooth MAC is invalid");
      return false;
    }

    ble_gap_addr_t address = {};
    address.addr_type = BLE_GAP_ADDR_TYPE_RANDOM_STATIC;
    for (size_t i = 0; i < mesh::companion::BLUETOOTH_MAC_BYTES; i++) {
      address.addr[i] = custom_address[
          mesh::companion::BLUETOOTH_MAC_BYTES - 1 - i];
    }
    const uint32_t address_error = sd_ble_gap_addr_set(&address);
    if (address_error != NRF_SUCCESS) {
      snprintf(_begin_failure, sizeof(_begin_failure),
               "custom Bluetooth MAC rejected (%lu)",
               (unsigned long)address_error);
      instance = nullptr;
      BLE_DEBUG_PRINTLN("Custom Bluetooth MAC failed: %lu", address_error);
      return false;
    }
  }
 
  char dev_name[sizeof(_active_name)];
  if (!formatDeviceName(dev_name, sizeof(dev_name), prefix, name)) {
    strncpy(_begin_failure, "Bluetooth device name is too long",
            sizeof(_begin_failure) - 1);
    _begin_failure[sizeof(_begin_failure) - 1] = 0;
    instance = nullptr;
    BLE_DEBUG_PRINTLN("Bluetooth device name is too long");
    return false;
  }

  const auto ppcp_params = connectionParams();
  uint32_t err_code = sd_ble_gap_ppcp_set(&ppcp_params);
  meshBleTrace(0xf010, 0xffff, err_code);
  if (err_code == NRF_SUCCESS) {
    BLE_DEBUG_PRINTLN("PPCP set: %u-%ums interval, latency=%u, %ums timeout",
                     ppcp_params.min_conn_interval * 5 / 4,  // convert to ms (1.25ms units)
                     ppcp_params.max_conn_interval * 5 / 4,
                     ppcp_params.slave_latency,
                     ppcp_params.conn_sup_timeout * 10);  // convert to ms (10ms units)
  } else {
    BLE_DEBUG_PRINTLN("Failed to set PPCP: %lu", err_code);
  }
  
  blePeripheral.setTxPower(mesh::bletx::configured(mesh::bletx::preference()));
#if MESH_NRF52_DIRECT_COMPANION
  if (!peripheral.setName(dev_name)) {
    strcpy(_begin_failure, "Bluetooth device name rejected");
    instance = nullptr;
    return false;
  }
#else
  Bluefruit.setName(dev_name);
#endif
  memcpy(_active_name, dev_name, strlen(dev_name) + 1);

#if MESH_NRF52_DIRECT_COMPANION
  const bool uartReady = mesh_nrf52::gatt::uart(bleuart, uartInput, COMPANION_BLE_PRPH_MTU);
#else
  Bluefruit.Security.setMITM(true);
  Bluefruit.Security.setPIN(charpin);
  Bluefruit.Security.setIOCaps(true, false, false);
  Bluefruit.Security.setPairPasskeyCallback(onPairingPasskey);
  Bluefruit.Security.setPairCompleteCallback(onPairingComplete);

  Bluefruit.Periph.setConnectCallback(onConnect);
  Bluefruit.Periph.setDisconnectCallback(onDisconnect);
  Bluefruit.Security.setSecuredCallback(onSecured);

  Bluefruit.setEventCallback(onBLEEvent);

  bleuart.setPermission(SECMODE_ENC_WITH_MITM, SECMODE_ENC_WITH_MITM);
  const bool uartReady = bleuart.begin() == ERROR_NONE;
#endif
  if (!uartReady) {
    strncpy(_begin_failure, "Bluetooth UART service registration failed",
            sizeof(_begin_failure) - 1);
    _begin_failure[sizeof(_begin_failure) - 1] = 0;
    instance = nullptr;
    BLE_DEBUG_PRINTLN("Bluetooth UART service begin failed");
    return false;
  }
#if !MESH_NRF52_DIRECT_COMPANION
  bleuart.setRxCallback(onBleUartRX);
#if defined(MESH_NRF52_BLE_TRACE) && MESH_NRF52_BLE_TRACE
  bleuart.setNotifyCallback(onBleUartNotify);
  bleuart.setRxOverflowCallback(onBleUartOverflow);
#endif
#endif

  // Register the legacy DFU service before the optional mOTA service. A
  // fielded SoftDevice has a fixed GATT table: reserve the ordinary Companion
  // and firmware-recovery transports first, then use whatever remains for
  // the larger mOTA extension. Do not attempt a new service after an mOTA
  // registration failure because Bluefruit cannot remove attributes that did
  // fit from its active table.
#if COMPANION_FEATURE_BLE_DFU
#if MESH_NRF52_DIRECT_COMPANION
  mesh::Nrf52BootloaderRegion region;
  if (mesh::nrf52BootloaderRegion(NRF_FICR->CODEPAGESIZE, NRF_FICR->CODESIZE,
                                  *reinterpret_cast<volatile uint32_t*>(0xff8u),
                                  NRF_UICR->NRFFW[0], region) &&
      mesh::nrf52BootloaderVectorsValid(reinterpret_cast<const uint8_t*>(region.start),
                                       region.end - region.start, region.start) &&
      peripheral.dfuService.install(true)) peripheral.boot = region.start;
  const bool dfuReady = peripheral.boot != 0;
#else
  bledfu.setPermission(SECMODE_ENC_WITH_MITM, SECMODE_ENC_WITH_MITM);
  const bool dfuReady = bledfu.begin() == ERROR_NONE;
#endif
  if (!dfuReady) {
    mesh::usbLoggingPort().println(
        "Bluetooth DFU service unavailable; normal Companion Bluetooth continues");
  }
#endif

#if COMPANION_FEATURE_BLE_MOTA_SOURCE
  _mota_stream.setSender(sendMotaRequest, this);
  _mota_stream.setActive(false);
  _mota_available = false;

#if MESH_NRF52_DIRECT_COMPANION
  _mota_available = mesh_nrf52::gatt::mota(_mota_request, _mota_response);
#else
  _mota_service.setPermission(SECMODE_ENC_WITH_MITM,
                              SECMODE_ENC_WITH_MITM);
  if (_mota_service.begin() == ERROR_NONE) {
    _mota_request.setProperties(CHR_PROPS_NOTIFY);
    _mota_request.setPermission(SECMODE_ENC_WITH_MITM,
                                SECMODE_NO_ACCESS);
    _mota_request.setMaxLen(mesh::ota::BLE_MOTA_REQUEST_MAX);
    _mota_request.setUserDescriptor("mOTA device request");
    if (_mota_request.begin() == ERROR_NONE) {
      _mota_response.setProperties(CHR_PROPS_WRITE);
      _mota_response.setPermission(SECMODE_NO_ACCESS,
                                   SECMODE_ENC_WITH_MITM);
      _mota_response.setMaxLen(mesh::ota::BLE_MOTA_RESPONSE_MAX);
      _mota_response.setUserDescriptor("mOTA host response");
      _mota_response.setWriteCallback(onMotaResponse);
      _mota_available = _mota_response.begin() == ERROR_NONE;
    }
  }
#endif
  if (!_mota_available) {
    // GATT attributes cannot be removed after Bluefruit starts, so do not
    // retry here.  Continuing with the already-registered UART service keeps
    // the phone and USB recovery paths available; a corrected image can add
    // the optional mOTA service on the next reboot.
    mesh::usbLoggingPort().println(
        "Bluetooth mOTA unavailable; normal Companion Bluetooth continues");
  }
#endif

  blePeripheral.Advertising.setType(
      BLE_GAP_ADV_TYPE_CONNECTABLE_SCANNABLE_UNDIRECTED);
  configureAdvertisingData();

  blePeripheral.ScanResponse.addName();

#if !MESH_NRF52_DIRECT_COMPANION
  blePeripheral.Advertising.setInterval(BLE_ADV_INTERVAL_MIN, BLE_ADV_INTERVAL_MAX);
  blePeripheral.Advertising.setFastTimeout(BLE_ADV_FAST_TIMEOUT);
#endif

  blePeripheral.Advertising.restartOnDisconnect(_isEnabled);

  if (bonded_only_peer != nullptr) {
    configureBondedOnlyAdvertising(*bonded_only_peer, true);
  }

  _begin_ready = true;
  return true;
}

bool SerialBLEInterface::refreshName(const char* prefix, const char* name) {
  if (!_begin_ready || _conn_handle != BLE_CONN_HANDLE_INVALID) return false;

  char desired[sizeof(_active_name)];
  if (!formatDeviceName(desired, sizeof(desired), prefix, name)) return false;
  if (strcmp(desired, _active_name) == 0) return true;

  const bool was_advertising = isAdvertising();
  if (was_advertising && !blePeripheral.Advertising.stop()) return false;

  blePeripheral.setName(desired);
  char actual[sizeof(_active_name)];
  const size_t actual_len = blePeripheral.getName(actual, sizeof(actual));
  if (actual_len != strlen(desired)
      || memcmp(actual, desired, actual_len) != 0) {
    if (was_advertising) startAdvertising("advertising failed after name refresh");
    return false;
  }

  // Directed bonded-only advertisements have no payload to refresh.
  if (!_bonded_only) {
    blePeripheral.ScanResponse.clearData();
    blePeripheral.ScanResponse.addName();
  }
  memcpy(_active_name, desired, strlen(desired) + 1);
  if (was_advertising) startAdvertising("advertising failed after name refresh");
  return true;
}

bool SerialBLEInterface::takeSuccessfulConnection(
    mesh::companion::BluetoothPeerIdentity* peer) {
  if (!_successfulConnectionPending.load(std::memory_order_acquire)) {
    return false;
  }
  if (peer != nullptr && !resolveSuccessfulPeer(*peer)) {
    // Bond persistence can be deferred by the framework. Leave the event pending and
    // let the main loop retry after that callback has written the keys. If the
    // deferred write failed, reopen pairing instead of remaining hidden until
    // somebody manually power-cycles the node.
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
  if (!mesh::companion::isValidBluetoothPeerIdentity(peer)) return false;

  // The SoftDevice may reject identity-list changes while a connection is
  // using that list. Preserve the newly paired session and finish switching
  // to directed advertising from the main loop after it disconnects.
  if (_conn_handle != BLE_CONN_HANDLE_INVALID) {
    _pending_bonded_peer = peer;
    _bonded_only_configure_pending = true;
    _bonded_only = true;
    _stealth_pair_once = false;
    _advertisingSuppressed.store(true, std::memory_order_release);
    blePeripheral.Advertising.restartOnDisconnect(false);
    return true;
  }
  return configureBondedOnlyAdvertising(peer, false);
}

void SerialBLEInterface::serviceBondedOnlyTransition() {
  if (!_bonded_only_configure_pending
      || _conn_handle != BLE_CONN_HANDLE_INVALID) {
    return;
  }

  const mesh::companion::BluetoothPeerIdentity peer = _pending_bonded_peer;
  _bonded_only_configure_pending = false;
  configureBondedOnlyAdvertising(peer, true);
}

void SerialBLEInterface::cancelStealthPairingTransition() {
  if (!_stealth_pair_once) return;
  _stealth_pair_once = false;
  _advertisingSuppressed.store(false, std::memory_order_release);
  blePeripheral.Advertising.setType(
      BLE_GAP_ADV_TYPE_CONNECTABLE_SCANNABLE_UNDIRECTED);
  blePeripheral.Advertising.restartOnDisconnect(_isEnabled);
  if (_isEnabled && _conn_handle == BLE_CONN_HANDLE_INVALID
      && !isAdvertising()) {
    startAdvertising("advertising failed after stealth cancellation");
  }
}

void SerialBLEInterface::clearBuffers() {
  _tx_reset_pending.store(true, std::memory_order_release);
#if MESH_NRF52_DIRECT_COMPANION
  recv_queue.reset([]() {});
#else
  recv_queue.reset([this]() { bleuart.flush(); });
#endif
}

void SerialBLEInterface::resetTxState() {
  send_queue_len = 0;
  _last_retry_attempt = 0;
  _tx_stall_watchdog.reset();
  _tx_disconnect_recovery.complete();
  _tx_recovery_handle = BLE_CONN_HANDLE_INVALID;
  _tx_recovery_generation = 0;
}

bool SerialBLEInterface::servicePendingTxReset() {
  if (!_tx_reset_pending.exchange(false, std::memory_order_acq_rel)) return false;
  resetTxState();
  return true;
}

void SerialBLEInterface::shiftSendQueueLeft() {
  if (send_queue_len > 0) {
    send_queue_len--;
    for (uint8_t i = 0; i < send_queue_len; i++) {
      send_queue[i] = send_queue[i + 1];
    }
  }
}

size_t SerialBLEInterface::writeBleUartFrame(const Frame& frame) {
  const uint16_t handle = _conn_handle;
  uint32_t generation;
  if (!recv_queue.snapshot(handle, generation)
      || generation != _send_queue_generation) return 0;
  auto* conn = blePeripheral.Connection(handle);
  if (conn == nullptr || !conn->connected() ||
      !bleuart.notifyEnabled(handle)) {
    return 0;
  }

  const uint16_t mtu = conn->getMtu();
  if (mtu <= 3) return 0;
  const bool radio_marker = mesh::companionRadioLogMarkerPending(frame.buf, frame.len);
  // Project a full queued radio2 log to its marker only after the following
  // legacy raw frame fits. Reuse this method's existing connection/MTU read.
  if (radio_marker && frame.len > mtu - 3) return 0;
  const uint8_t* bytes = radio_marker ? mesh::COMPANION_RADIO2_LOG_MARKER : frame.buf;
  const size_t length = radio_marker ? sizeof(mesh::COMPANION_RADIO2_LOG_MARKER) : frame.len;
#if defined(MESH_NRF52_BLE_TRACE) && MESH_NRF52_BLE_TRACE
  // Record only public framing metadata, never characteristic payload data.
  meshBleTrace(0xf036, handle, frame.buf[0] | (frame.len << 8), mtu);
#endif

  // BLEUart::write() reports either the full requested length or zero, even
  // when its internal multi-notification loop queued an earlier fragment
  // before a later fragment failed. Submit one ATT payload at a time so a
  // non-zero return accurately tells us that part of the protocol frame is
  // already on the stream and must never be followed by a whole-frame retry.
  const size_t written = mesh::writeBleFrameInChunks(
      bytes, length, mtu - 3,
      [this, handle, generation](const uint8_t* data, size_t len) -> size_t {
        // Never continue an old frame on a replacement connection, including
        // when SoftDevice reuses the same numeric handle after a reconnect.
        // FIFO/SDK calls remain outside the RX metadata critical section.
        if (!recv_queue.current(handle, generation)) return 0;
#if MESH_NRF52_DIRECT_COMPANION
        // Wait only for a rejected chunk. A frame may exceed the controller's
        // entire notification queue at MTU 23. Recheck the session after
        // every wake, including a disconnect with a reused numeric handle.
        const uint32_t started = millis();
        size_t written;
        for (;;) {
          bool full = false;
          written = bleuart.write(handle, data, len, &full);
          if (!full) break;
          const uint32_t elapsed = millis() - started;
          if (elapsed >= 100 || !xSemaphoreTake(peripheral.notificationSlot, pdMS_TO_TICKS(100 - elapsed))
              || !recv_queue.current(handle, generation)) return 0;
        }
#else
        const size_t written = bleuart.write(handle, data, len);
#endif
        return recv_queue.current(handle, generation) ? written : 0;
      });
  // The caller advances one logical queue entry. A partial marker must stay
  // partial (not report completion), so its existing disconnect guard runs.
  return written == length ? frame.len : written;
}

void SerialBLEInterface::serviceTxRecovery(uint32_t now) {
  if (!_tx_disconnect_recovery.pending()) return;
  if (servicePendingTxReset()) return;
  const uint16_t handle = _tx_recovery_handle;
  const uint32_t generation = _tx_recovery_generation;
  if (handle == BLE_CONN_HANDLE_INVALID || _conn_handle != handle
      || recv_queue.generation() != generation) {
    resetTxState();
    return;
  }

  auto* conn = blePeripheral.Connection(handle);
  if (conn == nullptr || !conn->connected()) {
    BLE_DEBUG_PRINTLN("SerialBLEInterface: stalled TX link is already closed");
    {
      RxQueueGuard guard;
      if (_conn_handle != handle || recv_queue.generation() != generation) return;
      _conn_handle = BLE_CONN_HANDLE_INVALID;
      _isDeviceConnected = false;
      _peer_address_valid = false;
      _security_timer.cancel();
      _companion_start_timer.cancel();
      resetTxState();
    }
    if (_conn_handle == BLE_CONN_HANDLE_INVALID && advertisingAllowed() && !isAdvertising()) {
      startAdvertising("advertising failed after TX recovery");
    }
    return;
  }

  if (!_tx_disconnect_recovery.shouldAttempt(now)) return;
  if (servicePendingTxReset() || _conn_handle != handle
      || recv_queue.generation() != generation) return;

  const uint32_t result = sd_ble_gap_disconnect(
      handle, BLE_HCI_REMOTE_USER_TERMINATED_CONNECTION);
  meshBleTrace(0xf013, handle, result, 1);
  if (result == NRF_SUCCESS) {
    BLE_DEBUG_PRINTLN("SerialBLEInterface: stalled TX disconnect requested");
  } else if (result == NRF_ERROR_INVALID_STATE) {
    BLE_DEBUG_PRINTLN("SerialBLEInterface: stalled TX disconnect already in progress");
  } else {
    BLE_DEBUG_PRINTLN(
        "SerialBLEInterface: stalled TX disconnect failed, err=0x%08lX; will retry",
        (unsigned long)result);
  }
}

void SerialBLEInterface::recoverStalledTx(const char* cause,
                                          uint16_t expected_handle,
                                          uint32_t expected_generation) {
  if (expected_handle == BLE_CONN_HANDLE_INVALID) {
    expected_handle = _conn_handle;
    if (!recv_queue.snapshot(expected_handle, expected_generation)) return;
  }
  meshBleTrace(0xf020, expected_handle, send_queue_len, recv_queue.size());
  if (_tx_disconnect_recovery.pending()) return;

  BLE_DEBUG_PRINTLN("SerialBLEInterface: %s; forcing reconnect", cause);

  // Keep the physical connection state intact until the SoftDevice confirms
  // disconnection, but make isConnected() false through the recovery state so
  // no more companion frames enter this damaged stream.
  {
    RxQueueGuard guard;
    if (_tx_reset_pending.load(std::memory_order_acquire)
        || !recv_queue.current(expected_handle, expected_generation)) return;
    send_queue_len = 0;
    _last_retry_attempt = 0;
    _tx_stall_watchdog.reset();
    _companion_start_timer.cancel();
    recv_queue.disconnect(expected_handle);
    _tx_recovery_handle = expected_handle;
    _tx_recovery_generation = recv_queue.generation();
    _tx_disconnect_recovery.begin();
  }
  // Invalidate RX immediately, but let normal connection cleanup flush its
  // FIFO. An old recovery must not flush a replacement link after yielding.
#if COMPANION_FEATURE_BLE_MOTA_SOURCE
  setMotaStreamActive(false);
#endif
  serviceTxRecovery((uint32_t)millis());
}

bool SerialBLEInterface::isValidConnection(uint16_t handle, bool requireWaitingForSecurity) const {
  if (!_isEnabled || _conn_handle != handle || !recv_queue.hasConnection(handle)) {
    return false;
  }
  auto* conn = blePeripheral.Connection(handle);
  if (conn == nullptr || !conn->connected()) {
    return false;
  }
  if (requireWaitingForSecurity && _isDeviceConnected) {
    return false;
  }
  return true;
}

bool SerialBLEInterface::isAdvertising() const {
  return blePeripheral.Advertising.isRunning();
}

void SerialBLEInterface::enable() {
  if (_isEnabled) return;

  const int8_t dbm = mesh::bletx::configured(mesh::bletx::preference());
  if (dbm != blePeripheral.getTxPower() && blePeripheral.setTxPower(dbm) && !_bonded_only) {
    configureAdvertisingData();
  }
  recv_queue.setEnabled(true);
  _pairingRequestPending.store(false, std::memory_order_release);
  _isEnabled = true;
  clearBuffers();
  servicePendingTxReset();
  _last_health_check = millis();

  if (advertisingAllowed()) {
    blePeripheral.Advertising.restartOnDisconnect(true);
    startAdvertising("advertising failed while enabling Bluetooth");
  }
}

void SerialBLEInterface::disconnect() {
  if (_conn_handle != BLE_CONN_HANDLE_INVALID) {
    recv_queue.disconnect(_conn_handle);
    const uint32_t result = sd_ble_gap_disconnect(_conn_handle, BLE_HCI_REMOTE_USER_TERMINATED_CONNECTION);
    meshBleTrace(0xf013, _conn_handle, result, 0);
    (void)result;
  }
}

void SerialBLEInterface::disable() {
  recv_queue.setEnabled(false);
  _tx_reset_pending.store(true, std::memory_order_release);
  _isEnabled = false;
  _pairingRequestPending.store(false, std::memory_order_release);
  BLE_DEBUG_PRINTLN("SerialBLEInterface: disable");

  blePeripheral.Advertising.restartOnDisconnect(false);
  blePeripheral.Advertising.stop();
  mesh::bletx::advertisingPower().store(mesh::bletx::AdvertisingPowerUnknown);
  disconnect();
  _security_timer.cancel();
  _companion_start_timer.cancel();
  _last_health_check = 0;
#if COMPANION_FEATURE_BLE_MOTA_SOURCE
  setMotaStreamActive(false);
#endif
}

void SerialBLEInterface::loop() {
  const uint32_t now = (uint32_t)millis();
#if defined(MESH_NRF52_BLE_TRACE) && MESH_NRF52_BLE_TRACE
  if (_debug_last_loop_ms) meshBleTraceMax(mesh_ble_trace.max_loop_gap_ms,
                                          now - _debug_last_loop_ms);
  _debug_last_loop_ms = now;
#endif
  serviceBondedOnlyTransition();
  servicePendingTxReset();
  if (_tx_disconnect_recovery.pending()) {
    serviceTxRecovery(now);
    return;
  }
  if (!_isEnabled) return;

  if (_conn_handle != BLE_CONN_HANDLE_INVALID) {
    if (!recv_queue.hasConnection(_conn_handle)) {
      // An enable transition can invalidate RX while the asynchronous
      // disconnect is still pending. This link cannot provide a secured RX
      // snapshot, so enter the existing bounded disconnect recovery directly.
      {
        RxQueueGuard guard;
        if (_conn_handle == BLE_CONN_HANDLE_INVALID
            || recv_queue.hasConnection(_conn_handle)) return;
        _isDeviceConnected = false;
        _security_timer.cancel();
        _companion_start_timer.cancel();
        _tx_recovery_handle = _conn_handle;
        _tx_recovery_generation = recv_queue.generation();
        _tx_disconnect_recovery.begin();
      }
      serviceTxRecovery(now);
      return;
    }
    if (_security_timer.expired(now)) {
      // Keep the two-minute PIN-entry window, but do not let an unfinished
      // security exchange occupy the only BLE connection indefinitely.
      BLE_DEBUG_PRINTLN("SerialBLEInterface: security setup timed out");
      meshBleTrace(0xf021, _conn_handle);
      _security_timer.cancel();
      disconnect();
    }
    if (_companionDataSeen.load(std::memory_order_acquire)) {
      _companion_start_timer.cancel();
    } else if (_isDeviceConnected && _companion_start_timer.expired(
                   now, BLE_COMPANION_START_TIMEOUT_MS)) {
      // iOS can report a secured BLE link while the app never establishes its
      // UART session. Release that occupied link so the app can reconnect.
      meshBleTrace(0xf022, _conn_handle);
      recoverStalledTx("no Companion data after secured BLE connection");
    }
    return;
  }

  if (advertisingAllowed()) {
    // Bluefruit can restart advertising itself when an asynchronous
    // disconnect finishes, after enable() was too early to start it.
    if (mesh::bletx::advertisingPower().load() == mesh::bletx::AdvertisingPowerUnknown
        && isAdvertising()) {
      mesh::bletx::advertisingPower().store(blePeripheral.getTxPower());
    }
    if (now - _last_health_check >= BLE_HEALTH_CHECK_INTERVAL) {
      _last_health_check = now;
      if (!isAdvertising()) {
        BLE_DEBUG_PRINTLN("SerialBLEInterface: advertising watchdog restarting");
        meshBleTrace(0xf023);
        startAdvertising("advertising watchdog restart failed");
      }
    }
  }
}

bool SerialBLEInterface::hasRequiredReplyCapacity() const {
  if (_tx_reset_pending.load(std::memory_order_acquire)) return true;
  if (send_queue_len < FRAME_QUEUE_SIZE) return true;
  // Required responses may evict an unsent packet log, never another required
  // reply. Match enqueueCompanionFrame without growing either bounded queue.
  for (uint8_t i = 0; i < send_queue_len; ++i) {
    if (!mesh::companionFrameRequiresDelivery(send_queue[i].buf, send_queue[i].len))
      return true;
  }
  return false;
}

size_t SerialBLEInterface::writeFrame(const uint8_t src[], size_t len) {
  if (len > MAX_FRAME_SIZE) {
    BLE_DEBUG_PRINTLN("writeFrame(), frame too big, len=%u", (unsigned)len);
    return 0;
  }

  servicePendingTxReset();
  const uint16_t handle = _conn_handle;
  uint32_t generation;
  if (!recv_queue.snapshot(handle, generation)) return 0;
  if (send_queue_len && _send_queue_generation != generation) resetTxState();
  _send_queue_generation = generation;
  bool connected = isConnected();
  if (connected && len > 0) {
    if (!mesh::enqueueCompanionFrame(send_queue, send_queue_len, FRAME_QUEUE_SIZE,
                                     src, len)) {
      meshBleTrace(0xf033, _conn_handle, send_queue_len, len);
      BLE_DEBUG_PRINTLN("writeFrame(), send_queue is full!");
      return 0;
    }
    if (servicePendingTxReset() || !recv_queue.current(handle, generation)) {
      resetTxState();
      return 0;
    }
    return len;
  }
  return 0;
}

size_t SerialBLEInterface::checkRecvFrame(uint8_t dest[]) {
  const uint32_t check_now = (uint32_t)millis();
  serviceBondedOnlyTransition();
  servicePendingTxReset();
  if (_tx_disconnect_recovery.pending()) {
    serviceTxRecovery(check_now);
    return 0;
  }

  // Restored bonded subscriptions can be enabled while the client is still
  // discovering services and negotiating its MTU. An unsolicited push at the
  // default MTU can exhaust the notification slots partway through a frame.
  // The independent UART RX callback (or explicit mOTA activation) establishes
  // application readiness. Keep queued frames and their TX watchdog idle until
  // then; the secured-link no-data timer still bounds an abandoned connection.
  if (!_companionDataSeen.load(std::memory_order_acquire)) return 0;

  if (send_queue_len > 0) {
    if (!isConnected()) {
      BLE_DEBUG_PRINTLN("writeBytes: connection invalid, clearing send queue");
      send_queue_len = 0;
      _last_retry_attempt = 0;
      _tx_stall_watchdog.reset();
    } else {
      uint32_t now = check_now;
      bool throttle_active = (_last_retry_attempt > 0 && (now - _last_retry_attempt) < BLE_RETRY_THROTTLE_MS);

      if (!throttle_active) {
        const uint16_t handle = _conn_handle;
        const uint32_t generation = _send_queue_generation;
        Frame frame_to_send = send_queue[0];
        const bool delivery_required = mesh::companionFrameRequiresDelivery(
            frame_to_send.buf, frame_to_send.len);
        const bool radio_marker = mesh::companionRadioLogMarkerPending(
            frame_to_send.buf, frame_to_send.len);
        if (mesh::companionRadioLogDataPending(
                       frame_to_send.buf, frame_to_send.len)) {
          frame_to_send.buf[0] = mesh::COMPANION_LEGACY_RX_LOG;
        }

        // Pin before entering the SDK: a synchronous callback must not let
        // another admitted response move or evict the marker's owner.
        if (radio_marker) {
          send_queue[0].buf[0] = mesh::COMPANION_RADIO2_LOG_PENDING;
        }
        size_t written = writeBleUartFrame(frame_to_send);
        // A callback may reset or replace the link while the SDK waits for a
        // notification slot. Discard only the old TX state; do not recover or
        // dequeue against the replacement session using the old write result.
        if (servicePendingTxReset() || !recv_queue.current(handle, generation)) {
          resetTxState();
          return 0;
        }
        meshBleTrace(0xf031, _conn_handle, frame_to_send.len, written);
#if defined(MESH_NRF52_BLE_TRACE) && MESH_NRF52_BLE_TRACE
        if (written) mesh_ble_trace.tx.fetch_add(1);
#endif
        if (written == frame_to_send.len) {
          BLE_DEBUG_PRINTLN("writeBytes: sz=%u, hdr=%u", (unsigned)frame_to_send.len, (unsigned)frame_to_send.buf[0]);
          _last_retry_attempt = 0;
          _tx_stall_watchdog.reset();
          if (!radio_marker) shiftSendQueueLeft();
        } else if (written > 0) {
          BLE_DEBUG_PRINTLN("writeBytes: partial write, sent=%u of %u",
                            (unsigned)written,
                            (unsigned)frame_to_send.len);
          // The app cannot recover framing after receiving only part of one
          // protocol frame. Reconnect instead of following it with another
          // frame on the same BLE UART stream.
          meshBleTrace(0xf025, _conn_handle, written, frame_to_send.len);
          recoverStalledTx("partial BLE UART frame", handle, generation);
          return 0;
        } else {
          if (radio_marker) send_queue[0].buf[0] = mesh::COMPANION_RADIO2_LOG;
          if (!isConnected()) {
            BLE_DEBUG_PRINTLN("writeBytes failed: connection lost, dropping frame");
            _last_retry_attempt = 0;
            _tx_stall_watchdog.reset();
            shiftSendQueueLeft();
          } else if (radio_marker && send_queue_len > 1
                     && mesh::companionFrameRequiresDelivery(send_queue[1].buf, send_queue[1].len)) {
            // No marker bytes escaped. A callback admitted this response
            // behind our temporary pin; drop the whole unsent log so that
            // response can advance and run its normal stall watchdog.
            _last_retry_attempt = 0;
            _tx_stall_watchdog.reset();
            shiftSendQueueLeft();
          } else {
            BLE_DEBUG_PRINTLN("writeBytes failed (buffer full), keeping frame for retry");
            _last_retry_attempt = now;
            if (delivery_required) {
              if (_tx_stall_watchdog.noteBlocked((uint32_t)now)) {
                meshBleTrace(0xf024, _conn_handle);
                recoverStalledTx("command reply blocked for 10 seconds", handle, generation);
                return 0;
              }
            } else {
              // Best-effort pushes do not make an otherwise healthy but idle
              // app reconnect. A later response is inserted ahead of them and
              // starts its own bounded watchdog window.
              _tx_stall_watchdog.reset();
            }
          }
        }
      }
    }
  } else {
    _tx_stall_watchdog.reset();
  }
  
  // TX/recovery above must run even when full. Retain RX until a required
  // command reply can be admitted instead of silently losing that reply.
  if (hasRequiredReplyCapacity()) {
    const size_t len = recv_queue.pop(dest);
    if (len) {
#if defined(NRF52_PLATFORM) && !defined(MESH_NRF52_FIXED_BLE_INTERVAL)
      _interval_activity_at = check_now;
#endif
      BLE_DEBUG_PRINTLN("readBytes: sz=%u, hdr=%u", (unsigned)len, (unsigned)dest[0]);
    }
    return len;
  }
  
  return 0;
}

void SerialBLEInterface::onBleUartRX(uint16_t conn_handle
#if MESH_NRF52_DIRECT_COMPANION
    , const uint8_t* data, uint16_t length
#endif
    ) {
  SerialBLEInterface* self = instance;
  if (!self) return;

  uint32_t generation;
  if (!self->recv_queue.snapshot(conn_handle, generation)
      || !self->isConnected()) return;
#if MESH_NRF52_DIRECT_COMPANION
  // A write event already contains exactly one frame, borrowed until the
  // next sd_ble_evt_get(). Copy it once, directly into the session queue.
  meshBleTrace(0xf030, conn_handle, length, true);
  if (!length || length > MAX_FRAME_SIZE) return;
#else
  meshBleTrace(0xf030, conn_handle, self->bleuart.available(), true);
#endif
  while (self->recv_queue.current(conn_handle, generation)) {
#if MESH_NRF52_DIRECT_COMPANION
    Frame frame{};
    memcpy(frame.buf, data, length);
    frame.len = length;
#else
    const int avail = self->bleuart.available();
    if (avail <= 0) return;
    if (avail > MAX_FRAME_SIZE) {
      BLE_DEBUG_PRINTLN("onBleUartRX: WARN: BLE RX overflow, avail=%d, draining all", avail);
      self->bleuart.flush();
      return;
    }

    // BLEUart::read() is an immediate FIFO read. Stream::readBytes() may wait
    // for bytes flushed by a simultaneous reset. Stage outside the critical
    // section, then reject the frame if its connection generation changed.
    Frame frame = {};
    const int read_len = self->bleuart.read(frame.buf, avail);
    if (read_len != avail) return;
    frame.len = read_len;
#endif
    RxQueue::PushResult result;
    {
      RxQueueGuard guard;
      result = self->recv_queue.push(conn_handle, generation, frame);
      if (result == RxQueue::PushResult::Accepted) {
        self->_companionDataSeen.store(true, std::memory_order_release);
        self->_companion_start_timer.cancel();
      }
    }
    if (result == RxQueue::PushResult::Stale) return;
    if (result == RxQueue::PushResult::Full) {
#if !MESH_NRF52_DIRECT_COMPANION
      self->bleuart.flush();
#endif
      meshBleTrace(0xf034, conn_handle, FRAME_QUEUE_SIZE);
      BLE_DEBUG_PRINTLN("onBleUartRX: recv queue full, dropping data");
      return;
    }
#if defined(MESH_NRF52_BLE_TRACE) && MESH_NRF52_BLE_TRACE
    mesh_ble_trace.rx.fetch_add(1);
#endif
#if MESH_NRF52_DIRECT_COMPANION
    return;
#endif
  }
}

#if defined(MESH_NRF52_BLE_TRACE) && MESH_NRF52_BLE_TRACE
void SerialBLEInterface::onBleUartNotify(uint16_t handle, bool enabled) {
  meshBleTrace(0xf040, handle, enabled);
}
void SerialBLEInterface::onBleUartOverflow(uint16_t handle, uint16_t leftover) {
  meshBleTrace(0xf035, handle, leftover);
}
#endif

bool SerialBLEInterface::isConnected() const {
  uint32_t generation;
  return _isEnabled && (_tx_reset_pending.load(std::memory_order_acquire)
                       || !_tx_disconnect_recovery.pending()) && _isDeviceConnected &&
         recv_queue.snapshot(_conn_handle, generation) &&
         blePeripheral.connected() > 0;
}

#if COMPANION_FEATURE_BLE_MOTA_SOURCE
bool SerialBLEInterface::isMotaChannelReady() {
  return _mota_available && isConnected()
      && _conn_handle != BLE_CONN_HANDLE_INVALID
      && _mota_request.notifyEnabled(_conn_handle);
}

uint16_t SerialBLEInterface::motaResponseCapacity() {
  if (!isMotaChannelReady() || !_mota_stream.isActive()) return 0;
  auto* connection = blePeripheral.Connection(_conn_handle);
  if (!connection || !connection->connected()) return 0;
  const uint16_t mtu = connection->getMtu();
  if (mtu < 23) return 0;
  const uint16_t capacity = (uint16_t)(mtu - 3u);
  return capacity < mesh::ota::BLE_MOTA_RESPONSE_MAX
      ? capacity : mesh::ota::BLE_MOTA_RESPONSE_MAX;
}
#endif

bool SerialBLEInterface::isReadBusy() const {
  return recv_queue.size() > 0;
}

bool SerialBLEInterface::isWriteBusy() const {
  return !_tx_reset_pending.load(std::memory_order_acquire)
      && send_queue_len >= (FRAME_QUEUE_SIZE * 2 / 3);
}

bool SerialBLEInterface::hasPendingIO() const {
  return recv_queue.size() > 0
      || (!_tx_reset_pending.load(std::memory_order_acquire) && send_queue_len > 0);
}

#if MESH_NRF52_DIRECT_COMPANION
extern "C" bool meshPrepareDfuScratch() __attribute__((weak));

void SerialBLEInterface::runBle(void*) {
  TickType_t timeout = portMAX_DELAY;
  alignas(4) uint8_t buffer[BLE_EVT_LEN_MAX(COMPANION_BLE_PRPH_MTU)];
  for (;;) {
    ulTaskNotifyTake(pdTRUE, timeout);
    if (!peripheral.ready) continue;
    for (;;) {
      uint16_t length = sizeof(buffer);
      if (sd_ble_evt_get(buffer, &length) != NRF_SUCCESS) break;
      if (instance) instance->dispatchBle(reinterpret_cast<ble_evt_t*>(buffer));
    }
    timeout = mesh_nrf52::serviceConnectionLed();
  }
}

void SerialBLEInterface::dispatchBle(ble_evt_t* event) {
  using namespace mesh_nrf52;
  const auto id = event->header.evt_id;
  const auto handle = event->evt.common_evt.conn_handle;
  auto& gap = event->evt.gap_evt.params;
  auto& gatts = event->evt.gatts_evt.params;
  auto& adv = peripheral.Advertising;
  auto& link = peripheral.link;
  const auto closeLink = [handle]() {
    sd_ble_gap_disconnect(handle, BLE_HCI_REMOTE_USER_TERMINATED_CONNECTION);
  };

  if (id == BLE_GAP_EVT_ADV_SET_TERMINATED) {
    if (adv.running && gap.adv_set_terminated.adv_handle == adv.id &&
        gap.adv_set_terminated.reason == BLE_GAP_EVT_ADV_SET_TERMINATED_REASON_TIMEOUT) {
      adv.running = false;
      if (adv.resume && advertisingAllowed()) adv.start(true);
    }
    onBLEEvent(event);
    return;
  }
  if (id == BLE_GAP_EVT_CONNECTED) {
    adv.running = false;
    if (gap.connected.role != BLE_GAP_ROLE_PERIPH || link.connected() || peripheral.stopped) {
      closeLink();
      return;
    }
    link.address = gap.connected.peer_addr;
    link.params = gap.connected.conn_params;
    link.mtu = BLE_GATT_ATT_MTU_DEFAULT;
    link.encrypted = link.saved = link.subscribed = false;
    link.keys = {};
    link.handle = handle;
    sd_ble_gap_tx_power_set(BLE_GAP_TX_POWER_ROLE_CONN, handle, peripheral.power);
    onBLEEvent(event); // Open the RX generation before serial callbacks.
    onConnect(handle);
    return;
  }
  if (!peripheral.Connection(handle)) return;
  switch (id) {
    case BLE_GAP_EVT_DISCONNECTED:
      link.handle = BLE_CONN_HANDLE_INVALID;
      link.encrypted = link.saved = false;
      link.keys = {};
      onBLEEvent(event);
      xSemaphoreGive(peripheral.notificationSlot);
      onDisconnect(handle, gap.disconnected.reason);
      if (adv.resume && advertisingAllowed()) startAdvertising("BLE restart after disconnect failed");
      return;
    case BLE_GAP_EVT_CONN_PARAM_UPDATE:
      link.params = gap.conn_param_update.conn_params;
      break;
    case BLE_GAP_EVT_SEC_PARAMS_REQUEST:
      // Backoff applies to new pairings only. A previously bonded phone uses
      // SEC_INFO_REQUEST independently, even while new pairings are blocked.
      if (!_isEnabled || peripheral.stopped || !gatt::pair(handle, meshBlePairingBlocked(), link.keys))
        closeLink();
      break;
    case BLE_GAP_EVT_PASSKEY_DISPLAY:
      if (gap.passkey_display.match_request) {
        sd_ble_gap_auth_key_reply(handle, BLE_GAP_AUTH_KEY_TYPE_NONE, nullptr);
      } else {
        onPairingPasskey(handle, gap.passkey_display.passkey, false);
      }
      break;
    case BLE_GAP_EVT_SEC_INFO_REQUEST: {
      const auto& req = gap.sec_info_request;
      link.saved = bonds::load(req.peer_addr, link.keys) &&
                   link.keys.own_enc.master_id.ediv == req.master_id.ediv &&
                   !memcmp(link.keys.own_enc.master_id.rand, req.master_id.rand, sizeof(req.master_id.rand));
      if (sd_ble_gap_sec_info_reply(handle, link.saved ? &link.keys.own_enc.enc_info : nullptr,
                                    link.saved ? &link.keys.peer_id.id_info : nullptr, nullptr) != NRF_SUCCESS)
        closeLink();
      break;
    }
    case BLE_GAP_EVT_AUTH_STATUS: {
      const auto& result = gap.auth_status;
      if (result.auth_status == BLE_GAP_SEC_STATUS_SUCCESS && result.bonded) {
        if (!result.kdist_peer.id) link.keys.peer_id.id_addr_info = link.address;
        link.saved = bonds::save(link.keys);
        if (link.saved && link.subscribed) bonds::attributes(handle, link.keys, true);
      }
      onBLEEvent(event);
      onPairingComplete(handle, result.auth_status);
      return;
    }
    case BLE_GAP_EVT_CONN_SEC_UPDATE: {
      link.encrypted = gatt::authenticated(gap.conn_sec_update.conn_sec);
      if (link.encrypted && !link.subscribed) {
        bool restored = false;
#if defined(COMPANION_RADIO_FULL) && COMPANION_RADIO_FULL
        if (link.saved) restored = mesh_nrf52_restore_ram_cccd(handle, &link.address);
#endif
        if (!restored && link.saved) restored = bonds::attributes(handle, link.keys, false);
        if (!restored) sd_ble_gatts_sys_attr_set(handle, nullptr, 0, 0);
      }
      onBLEEvent(event);
      if (link.encrypted) onSecured(handle);
      return;
    }
    case BLE_GATTS_EVT_HVN_TX_COMPLETE:
      xSemaphoreGive(peripheral.notificationSlot);
      break;
    case BLE_GATTS_EVT_SYS_ATTR_MISSING:
      sd_ble_gatts_sys_attr_set(handle, nullptr, 0, 0);
      break;
    case BLE_GATTS_EVT_EXCHANGE_MTU_REQUEST: {
      const uint16_t requested = gatts.exchange_mtu_request.client_rx_mtu;
      if (sd_ble_gatts_exchange_mtu_reply(handle, COMPANION_BLE_PRPH_MTU) == NRF_SUCCESS)
        link.mtu = requested < COMPANION_BLE_PRPH_MTU ? requested : COMPANION_BLE_PRPH_MTU;
      break;
    }
    case BLE_GAP_EVT_PHY_UPDATE_REQUEST: {
      const ble_gap_phys_t phys{BLE_GAP_PHY_AUTO, BLE_GAP_PHY_AUTO};
      sd_ble_gap_phy_update(handle, &phys);
      break;
    }
    case BLE_GAP_EVT_DATA_LENGTH_UPDATE_REQUEST:
      sd_ble_gap_data_length_update(handle, nullptr, nullptr);
      break;
    case BLE_EVT_USER_MEM_REQUEST:
      sd_ble_user_mem_reply(handle, nullptr);
      break;
    case BLE_GATTS_EVT_TIMEOUT:
    case BLE_GATTC_EVT_TIMEOUT:
      closeLink();
      break;
    case BLE_GATTS_EVT_WRITE: {
      if (!link.encrypted || !_isEnabled || peripheral.stopped) return;
      auto& w = gatts.write;
      if (w.offset || (w.op != BLE_GATTS_OP_WRITE_REQ && w.op != BLE_GATTS_OP_WRITE_CMD)) return;
      if (w.uuid.type == BLE_UUID_TYPE_BLE && w.uuid.uuid == BLE_UUID_DESCRIPTOR_CLIENT_CHAR_CONFIG) {
        link.subscribed = true;
        if (link.saved) bonds::attributes(handle, link.keys, true);
      } else if (w.handle == uartInput.value_handle) {
        onBleUartRX(handle, w.data, w.len);
#if COMPANION_FEATURE_BLE_MOTA_SOURCE
      } else if (_mota_available && w.handle == _mota_response.value_handle) {
        onMotaResponse(handle, w.data, w.len);
#endif
      }
      break;
    }
#if COMPANION_FEATURE_BLE_DFU
    case BLE_GATTS_EVT_RW_AUTHORIZE_REQUEST: {
      const auto& req = gatts.authorize_request;
      const bool allowed = peripheral.boot && link.encrypted && isConnected() && !peripheral.stopped;
      if (!peripheral.dfuService.authorize(handle, req, allowed)) break;
      if (meshPrepareDfuScratch && !meshPrepareDfuScratch()) {
        NVIC_SystemReset();
        return;
      }
      dfu::Peer peer{};
      peer.address = link.getPeerAddr();
      if (link.saved) {
        peer.irk = link.keys.peer_id.id_info;
        peer.key = link.keys.own_enc;
      }
      uint16_t n = sizeof(peer.attributes);
      sd_ble_gatts_sys_attr_get(handle, peer.attributes, &n, BLE_GATTS_SYS_ATTR_FLAG_SYS_SRVCS);
      peer.finish();
      delay((link.getConnectionInterval() * 5u + 1u) / 2u + 1u);
      dfu::mesh_nrf52_direct_dfu_handoff(handle, &peer, peripheral.boot);
      break;
    }
#endif
  }
  onBLEEvent(event);
}
#endif
#endif  // defined(BLE_PIN_CODE)
