#pragma once
// Single peripheral, one connection, no central role or BLE client services.
// Included once by the paired nRF52 serial transport.
#include "CompanionBonds.h"
#include "SoftDeviceRuntime.h"
#include "ShutdownLeds.h"
#include "../LedPolicy.h"
#include "../Nrf52BootloaderVersion.h"
#if COMPANION_FEATURE_BLE_DFU
#include "SoftDeviceHandoff.h"
#endif

namespace mesh_nrf52 {

struct Payload {
  uint8_t buffer[BLE_GAP_ADV_SET_DATA_SIZE_MAX]{};
  uint16_t length = 0;
  void clearData() { length = 0; }
  unsigned count() const { return length; }
  const uint8_t* getData() const { return buffer; }
  void addName() {
    uint16_t n = sizeof(buffer) - 2;
    if (sd_ble_gap_device_name_get(buffer + 2, &n) != NRF_SUCCESS) return;
    const bool shortName = n > sizeof(buffer) - 2;
    if (shortName) n = sizeof(buffer) - 2;
    buffer[0] = n + 1;
    buffer[1] = shortName ? BLE_GAP_AD_TYPE_SHORT_LOCAL_NAME : BLE_GAP_AD_TYPE_COMPLETE_LOCAL_NAME;
    length = n + 2;
  }
};

struct Link {
  std::atomic<uint16_t> handle{BLE_CONN_HANDLE_INVALID};
  std::atomic<uint16_t> mtu{BLE_GATT_ATT_MTU_DEFAULT};
  ble_gap_conn_params_t params{};
  ble_gap_addr_t address{};
  bool encrypted = false;
  bool saved = false;
  bool subscribed = false;
  bonds::Keys keys{};
  bool connected() const { return handle != BLE_CONN_HANDLE_INVALID; }
  bool secured() const { return encrypted; }
  bool bonded() const { return saved; }
  ble_gap_addr_t getPeerAddr() const { return saved ? keys.peer_id.id_addr_info : address; }
  uint16_t getMtu() const { return mtu; }
  uint16_t getConnectionInterval() const { return params.max_conn_interval; }
  uint16_t getSlaveLatency() const { return params.slave_latency; }
  uint16_t getSupervisionTimeout() const { return params.conn_sup_timeout; }
};

struct Advertiser : Payload {
  uint8_t id = BLE_GAP_ADV_SET_HANDLE_NOT_SET;
  uint8_t type = BLE_GAP_ADV_TYPE_CONNECTABLE_SCANNABLE_UNDIRECTED;
  ble_gap_addr_t peer{};
  std::atomic<bool> running{false};
  std::atomic<bool> resume{false};
  void setType(uint8_t t) { type = t; }
  void setPeerAddress(const ble_gap_addr_t& addr) { peer = addr; }
  void restartOnDisconnect(bool on) { resume = on; }
  bool isRunning() const { return running; }
  bool start(bool slow);
  bool stop();
  void uart(int8_t dbm) {
    const uint8_t header[] = {2, BLE_GAP_AD_TYPE_FLAGS, BLE_GAP_ADV_FLAGS_LE_ONLY_GENERAL_DISC_MODE,
        2, BLE_GAP_AD_TYPE_TX_POWER_LEVEL, uint8_t(dbm), 17, BLE_GAP_AD_TYPE_128BIT_SERVICE_UUID_COMPLETE};
    memcpy(buffer, header, sizeof(header));
    memcpy(buffer + sizeof(header), gatt::uartUuid, sizeof(gatt::uartUuid));
    length = sizeof(header) + sizeof(gatt::uartUuid);
  }
};

struct CompanionPeripheral {
  Link link;
  Advertiser Advertising;
  Payload ScanResponse;
  SemaphoreHandle_t notificationSlot = nullptr;
  TaskHandle_t systemTask = nullptr;
  TaskHandle_t bleTask = nullptr;
  std::atomic<bool> ready{false};
  std::atomic<bool> stopped{false};
  int8_t power = 0;
#if COMPANION_FEATURE_BLE_DFU
  dfu::Service dfuService;
  uint32_t boot = 0;
#endif
  int8_t getTxPower() const { return power; }
  bool setTxPower(int8_t dbm) {
    if (link.connected() && sd_ble_gap_tx_power_set(BLE_GAP_TX_POWER_ROLE_CONN,
                                                    link.handle, dbm) != NRF_SUCCESS) return false;
    power = dbm;
    return true;
  }
  bool setName(const char* name) {
    ble_gap_conn_sec_mode_t mode{};
    BLE_GAP_CONN_SEC_MODE_SET_OPEN(&mode);
    return sd_ble_gap_device_name_set(&mode, (const uint8_t*)name, strlen(name)) == NRF_SUCCESS;
  }
  size_t getName(char* name, uint16_t n) const {
    return sd_ble_gap_device_name_get((uint8_t*)name, &n) == NRF_SUCCESS ? n : 0;
  }
  Link* Connection(uint16_t handle) {
    return handle != BLE_CONN_HANDLE_INVALID && link.handle == handle ? &link : nullptr;
  }
  bool connected() const { return link.connected(); }
  void wake() { if (bleTask) xTaskNotifyGive(bleTask); }
  bool begin(TaskFunction_t run);
};
static CompanionPeripheral peripheral;
constexpr uint8_t connectionTag = 1;

inline bool Advertiser::start(bool slow) {
  if (!peripheral.ready || peripheral.stopped || peripheral.connected() || !resume) return false;
  if (running) return true;
  const bool directed = type == BLE_GAP_ADV_TYPE_CONNECTABLE_NONSCANNABLE_DIRECTED;
  ble_gap_adv_params_t params{};
  params.properties.type = type;
  params.primary_phy = BLE_GAP_PHY_1MBPS;
  params.interval = slow ? BLE_ADV_INTERVAL_MAX : BLE_ADV_INTERVAL_MIN;
  params.duration = slow ? 0 : BLE_ADV_FAST_TIMEOUT * 100;
  params.p_peer_addr = directed ? &peer : nullptr;
  ble_gap_adv_data_t data{};
  if (!directed) {
    data.adv_data = {buffer, length};
    data.scan_rsp_data = {peripheral.ScanResponse.buffer, peripheral.ScanResponse.length};
  }
  if (sd_ble_gap_adv_set_configure(&id, directed ? nullptr : &data, &params) != NRF_SUCCESS ||
      sd_ble_gap_tx_power_set(BLE_GAP_TX_POWER_ROLE_ADV, id, peripheral.power) != NRF_SUCCESS)
    return false;
  running = true;
  if (sd_ble_gap_adv_start(id, connectionTag) != NRF_SUCCESS) running = false;
  peripheral.wake();
  return running;
}

inline bool Advertiser::stop() {
  if (!running) return true;
  const auto rc = sd_ble_gap_adv_stop(id);
  if (rc != NRF_SUCCESS && rc != NRF_ERROR_INVALID_STATE) return false;
  running = false;
  peripheral.wake();
  return true;
}

void shutdownCompanionBle() {
  peripheral.stopped = true;
  peripheral.Advertising.restartOnDisconnect(false);
  peripheral.Advertising.stop();
  if (peripheral.connected())
    sd_ble_gap_disconnect(peripheral.link.handle, BLE_HCI_REMOTE_USER_TERMINATED_CONNECTION);
  peripheral.wake();
}

void applyBluetoothLedPolicy() { peripheral.wake(); }

static TickType_t serviceConnectionLed() {
#if defined(LED_BLUE) && !defined(DISABLE_BLE_LED)
  if (LED_BLUE >= 0 && uint32_t(LED_BLUE) < PINS_COUNT && digitalPinToPinName(LED_BLUE) != 0xff) {
    static bool lit;
    static uint32_t last;
    const bool allowed = !peripheral.stopped && mesh::leds::enabled();
    const bool blink = allowed && peripheral.Advertising.running;
    const uint32_t elapsed = millis() - last;
    if (blink && elapsed < 250) return pdMS_TO_TICKS(250 - elapsed) + 1;
#if defined(RAK_BOARD)
    const bool on = blink && !lit;
#else
    const bool on = blink ? !lit : allowed && peripheral.connected();
#endif
    if (blink) last = millis();
    if (lit != on) {
      digitalWrite(LED_BLUE, on ? LED_STATE_ON : !LED_STATE_ON);
      pinMode(LED_BLUE, OUTPUT);
      lit = on;
    }
    if (blink) return pdMS_TO_TICKS(250);
  }
#endif
  return portMAX_DELAY;
}

// The filesystem can wait for a SoftDevice flash completion during pairing.
// Keep those completions on an independent task, never behind a bond write.
extern "C" void SD_EVT_IRQHandler() {
  if (peripheral.systemTask) vTaskNotifyGiveFromISR(peripheral.systemTask, nullptr);
}

static void runSystem(void*) {
  for (;;) {
    ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
    runtime::drainSystemEvents();
    if (peripheral.ready) peripheral.wake();
  }
}

inline bool CompanionPeripheral::begin(TaskFunction_t run) {
  uint8_t active = 0;
  if (systemTask || softdeviceIsEnabled(active) != NRF_SUCCESS || active) return false;
  notificationSlot = xSemaphoreCreateBinary();
  if (!notificationSlot || xTaskCreate(runSystem, "SD events", 512, nullptr, TASK_PRIO_HIGH, &systemTask) != pdPASS ||
      xTaskCreate(run, "BLE", 1280, nullptr, TASK_PRIO_HIGH, &bleTask) != pdPASS ||
      !runtime::enable()) return false;
  uint32_t ram = reinterpret_cast<uintptr_t>(__data_start__);
  ble_cfg_t cfg{};
  const auto configure = [&](uint32_t key) {
    const auto result = sd_ble_cfg_set(key, &cfg, ram);
    cfg = {};
    return result == NRF_SUCCESS;
  };
  cfg.gap_cfg.role_count_cfg.adv_set_count = 1;
  cfg.gap_cfg.role_count_cfg.periph_role_count = 1;
  if (!configure(BLE_GAP_CFG_ROLE_COUNT)) return false;
  cfg.common_cfg.vs_uuid_cfg.vs_uuid_count = 5;
  if (!configure(BLE_COMMON_CFG_VS_UUID)) return false;
  cfg.gatts_cfg.service_changed.service_changed = 1;
  if (!configure(BLE_GATTS_CFG_SERVICE_CHANGED)) return false;
  cfg.gatts_cfg.attr_tab_size.attr_tab_size = 4096;
  if (!configure(BLE_GATTS_CFG_ATTR_TAB_SIZE)) return false;
  cfg.conn_cfg.conn_cfg_tag = connectionTag;
  cfg.conn_cfg.params.gap_conn_cfg.conn_count = 1;
  cfg.conn_cfg.params.gap_conn_cfg.event_length = COMPANION_BLE_PRPH_EVENT_LENGTH;
  if (!configure(BLE_CONN_CFG_GAP)) return false;
  cfg.conn_cfg.conn_cfg_tag = connectionTag;
  cfg.conn_cfg.params.gatt_conn_cfg.att_mtu = COMPANION_BLE_PRPH_MTU;
  if (!configure(BLE_CONN_CFG_GATT)) return false;
  cfg.conn_cfg.conn_cfg_tag = connectionTag;
  cfg.conn_cfg.params.gatts_conn_cfg.hvn_tx_queue_size = COMPANION_BLE_PRPH_HVN_QUEUE;
  if (!configure(BLE_CONN_CFG_GATTS)) return false;
  cfg.conn_cfg.conn_cfg_tag = connectionTag;
  cfg.conn_cfg.params.gattc_conn_cfg.write_cmd_tx_queue_size = COMPANION_BLE_PRPH_WRCMD_QUEUE;
  if (!configure(BLE_CONN_CFG_GATTC) || sd_ble_enable(&ram) != NRF_SUCCESS) return false;
  ble_opt_t opt{};
  opt.common_opt.conn_evt_ext.enable = 1;
  if (sd_ble_opt_set(BLE_COMMON_OPT_CONN_EVT_EXT, &opt) != NRF_SUCCESS) return false;
  ready = true;
  wake();
  return true;
}
} // namespace mesh_nrf52
