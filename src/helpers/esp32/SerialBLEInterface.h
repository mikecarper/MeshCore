#pragma once

#include "../BaseSerialInterface.h"
#include "../BluetoothMac.h"
#include "../BleTxStallWatchdog.h"
#include "../UsbLogging.h"
#include "../BleOtaFraming.h"
#if defined(MESH_USE_NIMBLE_ARDUINO)
  #include <NimBLEDevice.h>
#else
  #include <BLEDevice.h>
  #include <BLEServer.h>
  #include <BLEUtils.h>
  #include <BLE2902.h>
#endif
#if defined(MESH_USE_NIMBLE_ARDUINO) || defined(CONFIG_NIMBLE_ENABLED)
  #define MESH_BLE_USES_NIMBLE 1
#else
  #define MESH_BLE_USES_NIMBLE 0
#endif
// Bluedroid AUTO mode rejects the manual Service Changed API. A small
// asynchronous marker service requests its supported AUTO notification.
#if defined(CONFIG_BLUEDROID_ENABLED) && !MESH_BLE_USES_NIMBLE && \
    ((defined(CONFIG_BT_GATTS_SEND_SERVICE_CHANGE_AUTO) && CONFIG_BT_GATTS_SEND_SERVICE_CHANGE_AUTO) || \
     (defined(CONFIG_GATTS_SEND_SERVICE_CHANGE_AUTO) && CONFIG_GATTS_SEND_SERVICE_CHANGE_AUTO))
  #define MESH_BLE_AUTO_CACHE_REFRESH 1
#else
  #define MESH_BLE_AUTO_CACHE_REFRESH 0
#endif
#include <atomic>
#include <memory>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>

class SerialBLEInterface : public BaseSerialInterface,
#if !defined(MESH_USE_NIMBLE_ARDUINO)
    public BLESecurityCallbacks,
#endif
    public BLEServerCallbacks, public BLECharacteristicCallbacks {
  BLEServer *pServer;
  BLEService *pService;
  BLECharacteristic * pTxCharacteristic;
  BLECharacteristic *pRxCharacteristic;
#if !MESH_BLE_USES_NIMBLE
  struct OrderedGattCharacteristics;
  OrderedGattCharacteristics* _orderedCharacteristics = nullptr;
#endif
#if !defined(MESH_USE_NIMBLE_ARDUINO)
  BLE2902 *pTxDescriptor;
#endif
#if MESH_BLE_AUTO_CACHE_REFRESH
  enum class CacheOperation : uint8_t { None, Create, Start, Delete, Completing };
  enum class CacheMarker : uint8_t { Absent, Created, Started };
  static std::atomic<SerialBLEInterface*> _cacheEventOwner;
  gatts_event_handler _previousGattsHandler = nullptr;
  std::atomic<CacheOperation> _cacheOperation{CacheOperation::None};
  std::atomic<CacheOperation> _cacheEvent{CacheOperation::None};
  std::atomic<uint32_t> _cacheConnection{0};
  std::atomic<uint32_t> _cacheNusVerifiedConnection{0};
  std::atomic<bool> _cacheConnected{false};
  std::atomic<bool> _cacheAuthenticated{false};
  std::atomic<esp_gatt_if_t> _cacheGattsIf{ESP_GATT_IF_NONE};
  std::atomic<uint8_t> _cacheRemoteAddress[6] = {};
  CacheMarker _cacheMarker = CacheMarker::Absent;
  std::atomic<uint16_t> _cacheMarkerHandle{0};
  uint16_t _cacheEventHandle = 0;
  bool _cacheEventSucceeded = false;
  bool _cacheStalled = false;
  uint8_t _cacheFailures = 0;
  uint32_t _cacheAttemptConnection = 0;
  uint32_t _cacheEncryptedConnection = 0;
  uint32_t _cacheAuthenticatedConnection = 0;
  uint32_t _cacheAuthenticatedAt = 0;
  uint32_t _cacheTriggeredConnection = 0;
  uint32_t _cacheOperationConnection = 0;
  uint32_t _cacheLastAttempt = 0;
  uint32_t _cacheOperationStarted = 0;
  static void cacheGattEvent(esp_gatts_cb_event_t event, esp_gatt_if_t gatts_if,
                             esp_ble_gatts_cb_param_t* param);
  void handleCacheGattEvent(esp_gatts_cb_event_t event, esp_gatt_if_t gatts_if,
                            esp_ble_gatts_cb_param_t* param);
  void installCacheGattHandler();
  void retireCacheGattHandler();
  void serviceGattCacheRefresh(uint32_t now);
#endif
  std::atomic<bool> deviceConnected{false};
  // The Companion loop owns the timing state. BLE callbacks publish the peer
  // at connect and only mark the connection usable after authentication.
  uint32_t timing_session = 0;
  uint32_t last_app_frame_ms = 0;
  uint8_t app_burst = 0;
  bool fast_timing = true;
  bool timing_power_save = false;
#if !MESH_BLE_USES_NIMBLE
  std::atomic<uint8_t> timing_address[6]{};
  std::atomic<uint32_t> timing_authenticated_session{0};
#endif
  void serviceConnectionTiming(uint32_t now, bool received_frame);
  bool oldDeviceConnected;
  bool notifySucceeded;
  std::atomic<bool> notificationsEnabled{false};
  bool _isEnabled;
  bool _enableRequested = false;
  // This interface outlives each host/controller session. Disable callbacks
  // before stopping the host, and only then destroy its GATT objects.
  std::atomic<bool> _callbacksEnabled{false};
  bool _stackActive = false;
  bool _shutdownPending = false;
#if defined(MESH_BLUEDROID_BOND_PROTECTION) && MESH_BLUEDROID_BOND_PROTECTION && defined(CONFIG_BLUEDROID_ENABLED) && !defined(MESH_USE_NIMBLE_ARDUINO)
#if !defined(CONFIG_BT_ACL_CONNECTIONS) || CONFIG_BT_ACL_CONNECTIONS < 1
#error "Bond recovery requires the configured ACL connection limit"
#endif
  bool _bondRecoveryRestart = false;
  // GATT callbacks own registration/removal; the loop only reads atomics.
  // Never iterate the Arduino BLEServer's unsynchronized connection map.
  std::atomic<uint16_t> _bondLiveConnections[CONFIG_BT_ACL_CONNECTIONS];
#endif
  bool _nativeHostStopped = false;
  bool _configured = false;
  bool _powerAttempted = false;
  uint32_t _lastPowerAttempt = 0;
  char _deviceName[48] = {};
  uint8_t _customAddress[mesh::companion::BLUETOOTH_MAC_BYTES] = {};
  bool _hasCustomAddress = false;
  bool _advertisingConfigured = false;
  bool _hasBondedPeer = false;
  mesh::companion::BluetoothPeerIdentity _bondedPeer;
  std::atomic<uint16_t> last_conn_id{0};
  // Pairing callbacks run on the Bluetooth host task while the Companion task
  // can change the PIN. Publish the new value without racing those callbacks.
  std::atomic<uint32_t> _pin_code{0};
  uint32_t _last_write;
  uint32_t _adv_restart_started;
  bool _adv_restart_pending;
  mesh::BleTxStallWatchdog _tx_stall_watchdog;
  mesh::BleDisconnectRecovery _tx_disconnect_recovery;
  std::atomic<bool> _tx_reset_pending{false};
  std::atomic<bool> _pairingRequestPending{false};
  std::atomic<bool> _successfulConnectionPending{false};
  std::atomic<uint32_t> _successfulConnectionStarted{0};
  mesh::companion::BluetoothPeerIdentity _successfulPeer;
  bool _stealth_pair_once;
  bool _bonded_only;
  std::atomic<bool> _advertisingSuppressed{false};
  std::atomic<bool> _bondedOnlyRecoveryPending{false};
  std::atomic<uint32_t> _sessionGeneration{0};
  bool _otaFramingAllowed = false;
  bool _otaFramingActive = false;
  std::atomic<uint32_t> _otaHelloSession{0};
  uint8_t _otaControl[5] = {};
  uint8_t _otaControlLen = 0;
  uint8_t _otaTxOffset = 0;
  bool _otaTxPinned = false;
  std::unique_ptr<mesh::ble_ota::Receiver> _otaReceiver;

  // PowerSaving variant
  // BLE power tuning
  uint16_t _adv_ms = 200;   // Advertising interval. 0 = stack default
  int8_t _tx_dbm = 3;        // TX Power. ESP32 default is +3 dBm
  uint16_t _conn_ms = 60;   // Idle connection interval. 0 = leave the interval to the phone
  uint8_t _conn_latency = 1; // Idle slave latency (also the iOS-safe cap)
  uint16_t _sync_ms = 15;    // Fast interval while the app is talking. 0 = never switch
  uint16_t _quiet_s = 2;     // Seconds of BLE silence before dropping to conn/lat

  bool _fast;             // currently on the sync profile
  uint8_t _burst;         // frames counted towards the next fast switch
  unsigned long _last_activity;
  esp_bd_addr_t _peer_bda;

  void applyConnParams();
  void setFastProfile(bool fast);
  void noteActivity();
  void pollConnParams();

  struct Frame {
    uint8_t len;
    uint8_t buf[MAX_FRAME_SIZE];
  };

  #define FRAME_QUEUE_SIZE  4
  StaticQueue_t recv_queue_state;
  uint8_t recv_queue_storage[FRAME_QUEUE_SIZE * sizeof(Frame)];
  QueueHandle_t recv_queue;
  int send_queue_len;
  Frame send_queue[FRAME_QUEUE_SIZE];

  void clearBuffers();
  bool startBluetoothStack(bool clear_bonds);
  bool stopBluetoothStack();
  void forgetGattPointers();
  void startServiceAndAdvertising();
  bool hasRequiredReplyCapacity() const;
  void servicePendingTxReset();
  void scheduleAdvertisingRestart(uint32_t now);
  void recoverStalledTx(const char* cause);
  void serviceTxRecovery(uint32_t now);
  void noteSuccessfulConnection(
      const mesh::companion::BluetoothPeerIdentity& peer);
  bool resolveSuccessfulPeer(
      mesh::companion::BluetoothPeerIdentity& peer) const;
  bool configureBondedOnlyAdvertising(
      const mesh::companion::BluetoothPeerIdentity& peer,
      bool require_stored_bond);
  void requestBondedOnlyRecovery(const char* cause);
  bool advertisingAllowed() const;

protected:
#if defined(MESH_USE_NIMBLE_ARDUINO)
  uint32_t onPassKeyDisplay() override;
  void onAuthenticationComplete(NimBLEConnInfo& info) override;
  void onConnect(BLEServer* server, NimBLEConnInfo& info) override;
  void onDisconnect(BLEServer* server, NimBLEConnInfo& info, int reason) override;
  void onMTUChange(uint16_t mtu, NimBLEConnInfo& info) override;
  void onWrite(BLECharacteristic* characteristic, NimBLEConnInfo& info) override;
  void onSubscribe(BLECharacteristic* characteristic, NimBLEConnInfo& info,
                   uint16_t value) override;
#else
  // BLESecurityCallbacks methods
  uint32_t onPassKeyRequest() override;
  void onPassKeyNotify(uint32_t pass_key) override;
  bool onConfirmPIN(uint32_t pass_key) override;
  bool onSecurityRequest() override;
  #if defined(CONFIG_NIMBLE_ENABLED)
  void onAuthenticationComplete(ble_gap_conn_desc* desc) override;
  #else
  void onAuthenticationComplete(esp_ble_auth_cmpl_t cmpl) override;
  #endif

  // BLEServerCallbacks methods
  void onConnect(BLEServer* pServer) override;
  #if defined(CONFIG_NIMBLE_ENABLED)
  void onConnect(BLEServer* pServer, ble_gap_conn_desc* desc) override;
  void onMtuChanged(BLEServer* pServer, ble_gap_conn_desc* desc, uint16_t mtu) override;
  #else
  void onConnect(BLEServer* pServer, esp_ble_gatts_cb_param_t *param) override;
  void onMtuChanged(BLEServer* pServer, esp_ble_gatts_cb_param_t* param) override;
  #if defined(MESH_BLUEDROID_BOND_PROTECTION) && MESH_BLUEDROID_BOND_PROTECTION && defined(CONFIG_BLUEDROID_ENABLED)
  void onDisconnect(BLEServer* pServer, esp_ble_gatts_cb_param_t* param) override;
  #endif
  #endif
  void onDisconnect(BLEServer* pServer) override;

  // BLECharacteristicCallbacks methods
  #if defined(CONFIG_NIMBLE_ENABLED)
  void onWrite(BLECharacteristic* pCharacteristic, ble_gap_conn_desc* desc) override;
  void onSubscribe(BLECharacteristic* pCharacteristic, ble_gap_conn_desc* desc,
                   uint16_t subValue) override;
  #else
  void onWrite(BLECharacteristic* pCharacteristic, esp_ble_gatts_cb_param_t* param) override;
  #endif
  void onStatus(BLECharacteristic* pCharacteristic, Status status, uint32_t code) override;
#endif

public:
  void setTimingPowerSaving(bool enabled) { timing_power_save = enabled; }

  SerialBLEInterface() {
    pServer = NULL;
    pService = NULL;
    pTxCharacteristic = NULL;
    pRxCharacteristic = NULL;
#if !defined(MESH_USE_NIMBLE_ARDUINO)
    pTxDescriptor = NULL;
#endif
    deviceConnected = false;
    oldDeviceConnected = false;
    notifySucceeded = false;
    notificationsEnabled.store(false, std::memory_order_relaxed);
    _adv_restart_started = 0;
    _adv_restart_pending = false;
    _isEnabled = false;
    _stealth_pair_once = false;
    _bonded_only = false;
    _last_write = 0;
    last_conn_id = 0;
#if defined(MESH_BLUEDROID_BOND_PROTECTION) && MESH_BLUEDROID_BOND_PROTECTION && defined(CONFIG_BLUEDROID_ENABLED) && !defined(MESH_USE_NIMBLE_ARDUINO)
    for (auto& connection : _bondLiveConnections)
      connection.store(UINT16_MAX, std::memory_order_relaxed);
#endif
    recv_queue = xQueueCreateStatic(
      FRAME_QUEUE_SIZE, sizeof(Frame), recv_queue_storage, &recv_queue_state
    );
    send_queue_len = 0;
  }

  // PowerSaving variant
  // True while the app is talking (the fast profile is up), which the main loop
  // uses to stay on the responsive cadence instead of the long idle tick.
  bool isLinkActive() const { return deviceConnected && _fast; }

  /**
   * init the BLE interface.
   * @param prefix   a prefix for the device name
   * @param name  a name for the device (combined with prefix); "@@MAC" uses the hardware address
   * @param pin_code   the BLE security pin
   * @param custom_address optional human-order BLE random-static address
   * @param clear_bonds clear saved peer bonds before accepting connections
   * @param stealth_pair_once suppress general advertising after first pairing
   * @param bonded_only_peer optional peer allowed to reconnect in stealth mode
   */
  bool begin(const char* prefix, const char* name, uint32_t pin_code,
             const uint8_t* custom_address = nullptr,
             bool clear_bonds = false, bool stealth_pair_once = false,
             const mesh::companion::BluetoothPeerIdentity*
                 bonded_only_peer = nullptr);

  // Change the passkey for subsequent pairings without touching saved bonds.
  // A disabled stack applies it when it next starts.
  bool setPin(uint32_t pin_code);

  // BaseSerialInterface methods
  void enable() override;
  void disable() override;
  bool isEnabled() const override { return _isEnabled; }
  // Call from the application task even while the logical interface is off.
  // Disconnects are asynchronous; never stop a host from its own callback.
  void servicePowerState();
  bool isPowerTransitionPending() const {
    return _shutdownPending || (_stackActive != _enableRequested);
  }

  bool isConnected() const override;

  bool isReadBusy() const override;
  bool isWriteBusy() const override;
  bool hasPendingIO() const override {
    return uxQueueMessagesWaiting(recv_queue) > 0 || send_queue_len > 0
        || _otaHelloSession.load(std::memory_order_acquire) != 0 || _otaControlLen != 0;
  }
  bool takePairingRequest() override {
    return _pairingRequestPending.exchange(false, std::memory_order_acq_rel);
  }
  bool takeSuccessfulConnection(
      mesh::companion::BluetoothPeerIdentity* peer = nullptr);
  bool enableBondedOnlyAdvertising(
      const mesh::companion::BluetoothPeerIdentity& peer);
  void cancelStealthPairingTransition();
  bool takeBondedOnlyRecovery() {
    return _bondedOnlyRecoveryPending.exchange(
        false, std::memory_order_acq_rel);
  }
  size_t writeFrame(const uint8_t src[], size_t len) override;
  size_t checkRecvFrame(uint8_t dest[]) override;
  size_t checkRecvFrame(uint8_t dest[], size_t capacity) override;
  void enableOtaFraming() { _otaFramingAllowed = true; }
  uint32_t sessionGeneration() const override { return _sessionGeneration.load(std::memory_order_acquire); }
  size_t usbRawPacketReceiveCapacity() const override {
    return _otaFramingActive ? MAX_USB_RAW_FRAME_SIZE : MAX_FRAME_SIZE;
  }
};

#if BLE_DEBUG_LOGGING && ARDUINO
  #include <Arduino.h>
  #define BLE_DEBUG_PRINT(F, ...) do { if (mesh::isUsbDebugLoggingEnabled()) { mesh::usbLoggingPort().printf("BLE: " F, ##__VA_ARGS__); } } while(0)
  #define BLE_DEBUG_PRINTLN(F, ...) do { if (mesh::isUsbDebugLoggingEnabled()) { mesh::usbLoggingPort().printf("BLE: " F "\n", ##__VA_ARGS__); } } while(0)
#else
  #define BLE_DEBUG_PRINT(...) {}
  #define BLE_DEBUG_PRINTLN(...) {}
#endif
