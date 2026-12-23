#ifdef WITH_BLE_BRIDGE
#include <Arduino.h>
#include <atomic>
#include "bridges/BleBridgeRadio.h"

#if defined(BLE_PIN_CODE)
#error "The advertising bridge owns the repeater's BLE radio"
#elif defined(NRF52_PLATFORM)
#include <bluefruit.h>
// SoftDevice has one advertising set. The private Bluefruit build shares
// this handle with the original buttonless DFU service.
uint8_t meshBleAdvHandle = BLE_GAP_ADV_SET_HANDLE_NOT_SET;
extern bool meshBeginRepeaterBluetooth();
extern bool meshRepeaterDfuActive();
#elif defined(ESP32_PLATFORM)
#include <esp_bt.h>
#include <esp_bt_main.h>
#include <esp_gap_ble_api.h>
#if !CONFIG_BT_BLE_50_FEATURES_SUPPORTED
#error "The BLE bridge requires extended advertising and scanning"
#endif
#else
#error "Unsupported BLE bridge platform"
#endif

namespace mesh { namespace blebridge { namespace radio {
namespace {
constexpr unsigned Depth = 6;
Frame frames[Depth];
std::atomic<unsigned> head{0}, tail{0};
std::atomic<uint32_t> overflow{0};
std::atomic<bool> listening{false}, transmitting{false}, failed{false};
uint32_t started;

void report(const uint8_t* data, size_t size) {
  if (!listening.load() || !matches(data, size)) return;
  unsigned i = head.load(std::memory_order_relaxed);
  if (i - tail.load(std::memory_order_acquire) >= Depth) { ++overflow; return; }
  Frame& frame = frames[i % Depth];
  frame.size = size;
  memcpy(frame.data, data, size);
  head.store(i+1, std::memory_order_release);
}

#if defined(NRF52_PLATFORM)
uint8_t scanBuffer[BLE_GAP_SCAN_BUFFER_EXTENDED_MAX_SUPPORTED];
ble_data_t buffer = {scanBuffer, sizeof(scanBuffer)};
ble_gap_adv_data_t adv;
Frame air;
bool codedPhy;
SemaphoreHandle_t scanLock;

void event(ble_evt_t* e) {
  if (e->header.evt_id == BLE_GAP_EVT_ADV_SET_TERMINATED) {
    if (e->evt.gap_evt.params.adv_set_terminated.reason ==
        BLE_GAP_EVT_ADV_SET_TERMINATED_REASON_LIMIT_REACHED) transmitting = false;
  } else if (e->header.evt_id == BLE_GAP_EVT_ADV_REPORT) {
    // S140 pauses scanning until the application has consumed this report.
    // Serialize resume with stop so an in-flight callback cannot restart it.
    xSemaphoreTake(scanLock, portMAX_DELAY);
    if (listening) {
      const auto& r = e->evt.gap_evt.params.adv_report;
      if (r.type.status == BLE_GAP_ADV_DATA_STATUS_COMPLETE)
        report(r.data.p_data, r.data.len);
      if (sd_ble_gap_scan_start(nullptr, &buffer) != NRF_SUCCESS) failed = true;
    }
    xSemaphoreGive(scanLock);
  }
}
#else
// Bluedroid queues GAP operations. Only issue the next operation after the
// matching completion. After timeout tear down the stack before any retry.
SemaphoreHandle_t completed;
std::atomic<int> awaiting{-1};
std::atomic<bool> success{false};
bool registered, timedOut, ownsController;

void event(esp_gap_ble_cb_event_t e, esp_ble_gap_cb_param_t* p) {
  if (e == ESP_GAP_BLE_EXT_ADV_REPORT_EVT) {
    const auto& r = p->ext_adv_report.params;
    if (r.data_status == ESP_BLE_GAP_EXT_ADV_DATA_COMPLETE) report(r.adv_data, r.adv_data_len);
    return;
  }
  if (e == ESP_GAP_BLE_ADV_TERMINATED_EVT) { transmitting = false; return; }
  if (awaiting.load() != int(e)) return;
  esp_bt_status_t status;
  switch (e) {
    case ESP_GAP_BLE_EXT_ADV_SET_PARAMS_COMPLETE_EVT: status=p->ext_adv_set_params.status; break;
    case ESP_GAP_BLE_EXT_ADV_DATA_SET_COMPLETE_EVT: status=p->ext_adv_data_set.status; break;
    case ESP_GAP_BLE_EXT_ADV_START_COMPLETE_EVT: status=p->ext_adv_start.status; break;
    case ESP_GAP_BLE_EXT_ADV_STOP_COMPLETE_EVT: status=p->ext_adv_stop.status; break;
    case ESP_GAP_BLE_SET_EXT_SCAN_PARAMS_COMPLETE_EVT: status=p->set_ext_scan_params.status; break;
    case ESP_GAP_BLE_EXT_SCAN_START_COMPLETE_EVT: status=p->ext_scan_start.status; break;
    case ESP_GAP_BLE_EXT_SCAN_STOP_COMPLETE_EVT: status=p->ext_scan_stop.status; break;
    default: return;
  }
  success = status == ESP_BT_STATUS_SUCCESS;
  xSemaphoreGive(completed);
}

template<class F>
bool request(esp_gap_ble_cb_event_t expected, F issue) {
  if (timedOut) return false;
  awaiting = int(expected);
  const bool sent = issue() == ESP_OK;
  if (sent && xSemaphoreTake(completed, pdMS_TO_TICKS(400)) != pdTRUE) timedOut = true;
  awaiting = -1;
  return sent && !timedOut && success.load();
}

bool init() {
  if (registered) return !timedOut;
  if (!completed) completed=xSemaphoreCreateBinary();
  if (!completed) return false;
  if (esp_bt_controller_get_status() == ESP_BT_CONTROLLER_STATUS_IDLE) {
    esp_bt_controller_config_t cfg = BT_CONTROLLER_INIT_CONFIG_DEFAULT();
    if (esp_bt_controller_init(&cfg) != ESP_OK) return false;
    ownsController = true;
  }
  if (!ownsController) return false;
  if (esp_bt_controller_get_status() == ESP_BT_CONTROLLER_STATUS_INITED &&
      esp_bt_controller_enable(ESP_BT_MODE_BLE) != ESP_OK) return false;
  if (esp_bluedroid_get_status() == ESP_BLUEDROID_STATUS_UNINITIALIZED &&
      esp_bluedroid_init() != ESP_OK) return false;
  if (esp_bluedroid_get_status() == ESP_BLUEDROID_STATUS_INITIALIZED &&
      esp_bluedroid_enable() != ESP_OK) return false;
  registered = esp_ble_gap_register_callback(event) == ESP_OK;
  return registered;
}

// Release the running controller and host while disabled or during OTA.
// Keep the controller's reserved memory so the user can enable it again.
bool shutdown() {
  if (!ownsController) return true;
  registered = false;
  if (esp_bluedroid_get_status() == ESP_BLUEDROID_STATUS_ENABLED &&
      esp_bluedroid_disable() != ESP_OK) return false;
  if (esp_bluedroid_get_status() == ESP_BLUEDROID_STATUS_INITIALIZED &&
      esp_bluedroid_deinit() != ESP_OK) return false;
  if (esp_bt_controller_get_status() == ESP_BT_CONTROLLER_STATUS_ENABLED &&
      esp_bt_controller_disable() != ESP_OK) return false;
  if (esp_bt_controller_get_status() == ESP_BT_CONTROLLER_STATUS_INITED &&
      esp_bt_controller_deinit() != ESP_OK) return false;
  ownsController = timedOut = false;
  xSemaphoreTake(completed, 0);
  return true;
}
#endif
} // namespace

bool receive(Frame& f) {
  unsigned i = tail.load(std::memory_order_relaxed);
  if (i == head.load(std::memory_order_acquire)) return false;
  f = frames[i % Depth];
  tail.store(i+1, std::memory_order_release);
  return true;
}

uint32_t dropped() { return overflow.load(); }
bool running() { return listening && !failed; }
bool busy() {
  if (transmitting && millis() - started > 1000) failed = true;
  return transmitting;
}
bool otaActive() {
#if defined(NRF52_PLATFORM)
  return meshRepeaterDfuActive();
#else
  return false;
#endif
}

bool start(bool coded) {
  if (listening || transmitting || otaActive()) return false;
  failed = false;
  tail = head.load();
#if defined(NRF52_PLATFORM)
  if (!scanLock) scanLock = xSemaphoreCreateMutex();
  if (!scanLock || !meshBeginRepeaterBluetooth() || Bluefruit.connected()) return false;
  codedPhy = coded;
  Bluefruit.setEventCallback(event);
  ble_gap_scan_params_t p{};
  p.extended = 1;
  p.scan_phys = coded ? BLE_GAP_PHY_CODED : BLE_GAP_PHY_1MBPS;
  p.interval = 96;
  p.window = 80;
  listening = true;
  if (sd_ble_gap_scan_start(&p, &buffer) != NRF_SUCCESS) listening = false;
#else
  if (!init()) return false;
  esp_ble_gap_ext_adv_params_t a{};
  a.type = ESP_BLE_GAP_SET_EXT_ADV_PROP_NONCONN_NONSCANNABLE_UNDIRECTED;
  a.interval_min = a.interval_max = 48;
  a.channel_map = ADV_CHNL_ALL;
  a.own_addr_type = BLE_ADDR_TYPE_PUBLIC;
  a.filter_policy = ADV_FILTER_ALLOW_SCAN_ANY_CON_ANY;
  a.tx_power = EXT_ADV_TX_PWR_NO_PREFERENCE;
  a.primary_phy = coded ? ESP_BLE_GAP_PRI_PHY_CODED : ESP_BLE_GAP_PRI_PHY_1M;
  a.secondary_phy = coded ? ESP_BLE_GAP_PHY_CODED : ESP_BLE_GAP_PHY_1M;
  esp_ble_ext_scan_params_t scan{};
  scan.own_addr_type = BLE_ADDR_TYPE_PUBLIC;
  scan.filter_policy = BLE_SCAN_FILTER_ALLOW_ALL;
  scan.scan_duplicate = BLE_SCAN_DUPLICATE_DISABLE;
  scan.cfg_mask = coded ? ESP_BLE_GAP_EXT_SCAN_CFG_CODE_MASK : ESP_BLE_GAP_EXT_SCAN_CFG_UNCODE_MASK;
  scan.coded_cfg = scan.uncoded_cfg = {BLE_SCAN_TYPE_PASSIVE, 96, 80};
  if (!request(ESP_GAP_BLE_EXT_ADV_SET_PARAMS_COMPLETE_EVT,
               [&]{ return esp_ble_gap_ext_adv_set_params(0, &a); }) ||
      !request(ESP_GAP_BLE_SET_EXT_SCAN_PARAMS_COMPLETE_EVT,
               [&]{ return esp_ble_gap_set_ext_scan_params(&scan); }) ||
      !request(ESP_GAP_BLE_EXT_SCAN_START_COMPLETE_EVT,
               []{ return esp_ble_gap_start_ext_scan(0, 0); })) return false;
  listening = true;
#endif
  return running();
}

bool send(const Frame& frame) {
  if (!running() || busy() || !matches(frame.data, frame.size)) return false;
  started = millis();
#if defined(NRF52_PLATFORM)
  // The SoftDevice borrows the advertising buffer through termination.
  air = frame;
  adv.adv_data = {air.data, air.size};
  ble_gap_adv_params_t p{};
  p.properties.type = BLE_GAP_ADV_TYPE_EXTENDED_NONCONNECTABLE_NONSCANNABLE_UNDIRECTED;
  p.primary_phy = p.secondary_phy = codedPhy ? BLE_GAP_PHY_CODED : BLE_GAP_PHY_1MBPS;
  p.interval = 48;
  p.max_adv_evts = 3;
  if (sd_ble_gap_adv_set_configure(&meshBleAdvHandle, &adv, &p) != NRF_SUCCESS) return false;
  transmitting = true;
  if (sd_ble_gap_adv_start(meshBleAdvHandle, BLE_CONN_CFG_TAG_DEFAULT) == NRF_SUCCESS) return true;
#else
  if (!request(ESP_GAP_BLE_EXT_ADV_DATA_SET_COMPLETE_EVT, [&]{
        return esp_ble_gap_config_ext_adv_data_raw(0, frame.size, frame.data);
      })) return false;
  esp_ble_gap_ext_adv_t a{};
  a.max_events = 3;
  transmitting = true;
  if (request(ESP_GAP_BLE_EXT_ADV_START_COMPLETE_EVT,
              [&]{ return esp_ble_gap_ext_adv_start(1, &a); })) return true;
#endif
  transmitting = false;
  return false;
}

bool stop() {
  bool ok = true;
#if defined(NRF52_PLATFORM)
  if (scanLock) {
    xSemaphoreTake(scanLock, portMAX_DELAY);
    if (listening.exchange(false)) {
      const auto rc = sd_ble_gap_scan_stop();
      ok = rc == NRF_SUCCESS || rc == NRF_ERROR_INVALID_STATE;
    }
    xSemaphoreGive(scanLock);
  }
  if (transmitting) {
    const auto rc = sd_ble_gap_adv_stop(meshBleAdvHandle);
    ok = ok && (rc == NRF_SUCCESS || rc == NRF_ERROR_INVALID_STATE);
  }
#else
  if (listening.exchange(false))
    ok = request(ESP_GAP_BLE_EXT_SCAN_STOP_COMPLETE_EVT, []{return esp_ble_gap_stop_ext_scan();});
  if (transmitting) {
    uint8_t id = 0;
    const bool stopped = request(ESP_GAP_BLE_EXT_ADV_STOP_COMPLETE_EVT,
                                 [&]{ return esp_ble_gap_ext_adv_stop(1, &id); });
    ok = ok && (stopped || !transmitting);
  }
  ok = shutdown() && ok;
#endif
  transmitting = false;
  return ok;
}
}}}
#endif
