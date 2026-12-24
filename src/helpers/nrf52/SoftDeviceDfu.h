#pragma once
// Included once by NRF52Board.cpp for builds without a paired BLE serial port.
#include "DfuService.h"
#include "SoftDeviceHandoff.h"
#include "ShutdownLeds.h"
#include "../LedPolicy.h"
#include "SoftDeviceRuntime.h"
#ifdef WITH_BLE_BRIDGE
namespace mesh { namespace blebridge { namespace radio {
void onSoftDeviceEvent(ble_evt_t*);
}}}
#endif
uint8_t meshBleAdvHandle = BLE_GAP_ADV_SET_HANDLE_NOT_SET;

namespace mesh_nrf52 { namespace dfu {

static TaskHandle_t worker;
static SemaphoreHandle_t mutex;
static std::atomic<bool> ready{false};
static Service service;
static Advertisement advertisement;
static std::atomic<bool> enabled{false};
static std::atomic<uint16_t> connection{BLE_CONN_HANDLE_INVALID};
static ble_gap_addr_t peerAddress;
static uint16_t interval;
static uint32_t bootAddress;
static bool handingOff;
static bool advertising;

static bool busy() { return enabled || connection != BLE_CONN_HANDLE_INVALID; }

struct Guard {
  Guard() { xSemaphoreTake(mutex, portMAX_DELAY); }
  ~Guard() { xSemaphoreGive(mutex); }
};

static void wake() {
  if (worker) xTaskNotifyGive(worker);
}

#if defined(LED_BLUE) && !defined(DISABLE_BLE_LED)
static bool ledAllowed;
static bool ledOn;
static uint32_t lastBlink;
static TickType_t updateLed() {
  if (LED_BLUE < 0 || uint32_t(LED_BLUE) >= PINS_COUNT || digitalPinToPinName(LED_BLUE) == 0xff)
    return portMAX_DELAY;
  const bool blink = ledAllowed && advertising;
  const uint32_t now = millis();
  const uint32_t elapsed = now - lastBlink;
  if (blink && elapsed < 250) return pdMS_TO_TICKS(250 - elapsed) + 1;
  const bool on = blink ? !ledOn : ledAllowed && enabled && connection != BLE_CONN_HANDLE_INVALID;
  if (blink) lastBlink = now;
  if (on != ledOn) {
    digitalWrite(LED_BLUE, on ? LED_STATE_ON : !LED_STATE_ON);
    pinMode(LED_BLUE, OUTPUT);
    ledOn = on;
  }
  return blink ? pdMS_TO_TICKS(250) : portMAX_DELAY;
}
static void refreshLed() {
  if (!mutex) return;
  Guard lock;
  ledAllowed = mesh::leds::enabled();
  updateLed();
  wake();
}
#else
static TickType_t updateLed() { return portMAX_DELAY; }
static void refreshLed() {}
#endif

static bool advertise(bool fast) {
  ble_gap_adv_params_t p{};
  p.properties.type = BLE_GAP_ADV_TYPE_CONNECTABLE_SCANNABLE_UNDIRECTED;
  p.primary_phy = BLE_GAP_PHY_1MBPS;
  p.interval = fast ? 32 : 244;
  p.duration = fast ? 3000 : 0; // 30 seconds, then slow until stopped.
  advertising = sd_ble_gap_adv_set_configure(&meshBleAdvHandle, &advertisement.packet, &p) == NRF_SUCCESS
      && sd_ble_gap_tx_power_set(BLE_GAP_TX_POWER_ROLE_ADV, meshBleAdvHandle, 4) == NRF_SUCCESS
      && sd_ble_gap_adv_start(meshBleAdvHandle, BLE_CONN_CFG_TAG_DEFAULT) == NRF_SUCCESS;
  if (!advertising) enabled = false;
  return advertising;
}

static void dispatch(const ble_evt_t& e) {
  const auto id = e.header.evt_id;
  const auto link = e.evt.common_evt.conn_handle;
  const auto& gap = e.evt.gap_evt.params;
  if (id == BLE_GAP_EVT_ADV_SET_TERMINATED) {
    if (enabled && advertising && gap.adv_set_terminated.adv_handle == meshBleAdvHandle &&
        gap.adv_set_terminated.reason == BLE_GAP_EVT_ADV_SET_TERMINATED_REASON_TIMEOUT)
      advertise(false);
    return;
  }
  if (id == BLE_GAP_EVT_CONNECTED) {
    advertising = false;
    connection = link;
    peerAddress = gap.connected.peer_addr;
    interval = gap.connected.conn_params.max_conn_interval;
    if (!enabled) sd_ble_gap_disconnect(link, BLE_HCI_REMOTE_USER_TERMINATED_CONNECTION);
    else sd_ble_gatts_sys_attr_set(link, nullptr, 0, 0);
    return;
  }
  if (link == BLE_CONN_HANDLE_INVALID || link != connection) return;
  switch (id) {
    case BLE_GAP_EVT_DISCONNECTED:
      connection = BLE_CONN_HANDLE_INVALID;
      if (enabled && !handingOff) advertise(true);
      break;
    case BLE_GAP_EVT_CONN_PARAM_UPDATE:
      interval = gap.conn_param_update.conn_params.max_conn_interval;
      break;
    case BLE_GAP_EVT_SEC_PARAMS_REQUEST:
      // This is an open, buttonless update session, never a serial pairing.
      sd_ble_gap_sec_params_reply(link, BLE_GAP_SEC_STATUS_PAIRING_NOT_SUPP, nullptr, nullptr);
      break;
    case BLE_GAP_EVT_SEC_INFO_REQUEST:
      sd_ble_gap_sec_info_reply(link, nullptr, nullptr, nullptr);
      break;
    case BLE_GATTS_EVT_SYS_ATTR_MISSING:
      sd_ble_gatts_sys_attr_set(link, nullptr, 0, 0);
      break;
    case BLE_GATTS_EVT_EXCHANGE_MTU_REQUEST:
      sd_ble_gatts_exchange_mtu_reply(link, BLE_GATT_ATT_MTU_DEFAULT);
      break;
    case BLE_GAP_EVT_PHY_UPDATE_REQUEST: {
      const ble_gap_phys_t phys{BLE_GAP_PHY_AUTO, BLE_GAP_PHY_AUTO};
      sd_ble_gap_phy_update(link, &phys);
      break;
    }
    case BLE_GAP_EVT_DATA_LENGTH_UPDATE_REQUEST:
      sd_ble_gap_data_length_update(link, nullptr, nullptr);
      break;
    case BLE_EVT_USER_MEM_REQUEST:
      sd_ble_user_mem_reply(link, nullptr);
      break;
    case BLE_GATTS_EVT_TIMEOUT:
    case BLE_GATTC_EVT_TIMEOUT:
      sd_ble_gap_disconnect(link, BLE_HCI_REMOTE_USER_TERMINATED_CONNECTION);
      break;
    case BLE_GATTS_EVT_RW_AUTHORIZE_REQUEST: {
      if (!service.authorize(link, e.evt.gatts_evt.params.authorize_request,
                             enabled && !handingOff)) break;
      handingOff = true;
      Peer peer{};
      peer.address = peerAddress;
      uint16_t length = sizeof(peer.attributes);
      sd_ble_gatts_sys_attr_get(link, peer.attributes, &length, BLE_GATTS_SYS_ATTR_FLAG_SYS_SRVCS);
      peer.finish();
      // The authorization reply is queued. Give it two connection events
      // on air before disabling the stack (interval is in 1.25 ms units).
      delay((interval * 5u + 1u) / 2u + 1u);
      mesh_nrf52_direct_dfu_handoff(link, &peer, bootAddress);
      handingOff = false;
      enabled = false;
      break;
    }
  }
}

// One wake-driven task owns the SoftDevice queues. USB power and asynchronous
// flash completions must continue even after the user stops advertising.
extern "C" void SD_EVT_IRQHandler() {
  if (worker) vTaskNotifyGiveFromISR(worker, nullptr);
}

static void run(void*) {
  TickType_t wait = portMAX_DELAY;
  for (;;) {
    ulTaskNotifyTake(pdTRUE, wait);
    // Scan reports borrow the separate scanner buffer. Reserve room for
    // the largest Nordic event even when negotiating only the default MTU.
    alignas(4) uint8_t buffer[BLE_EVT_LEN_MAX(247)];
    for (;;) {
      runtime::drainSystemEvents();
      if (!ready) break;
      uint16_t length = sizeof(buffer);
      if (sd_ble_evt_get(buffer, &length) != NRF_SUCCESS) break;
      auto* e = reinterpret_cast<ble_evt_t*>(buffer);
#ifdef WITH_BLE_BRIDGE
      if (e->header.evt_id == BLE_GAP_EVT_ADV_REPORT ||
          (e->header.evt_id == BLE_GAP_EVT_ADV_SET_TERMINATED &&
           e->evt.gap_evt.params.adv_set_terminated.reason == BLE_GAP_EVT_ADV_SET_TERMINATED_REASON_LIMIT_REACHED)) {
        mesh::blebridge::radio::onSoftDeviceEvent(e);
        continue;
      }
#endif
      Guard lock;
      dispatch(*e);
    }
    Guard lock;
    wait = updateLed();
  }
}

static bool begin() {
  if (ready) return true;
  // Never take over an already running stack or start a second event owner
  // after a partial initialization. No USB changes on allocation failure.
  uint8_t active = 0;
  if (worker || softdeviceIsEnabled(active) != NRF_SUCCESS || active) return false;
  if (!mutex) mutex = xSemaphoreCreateMutex();
  if (!mutex || xTaskCreate(run, "DFU", 768, nullptr, TASK_PRIO_HIGH, &worker) != pdPASS)
    return false;
  if (!runtime::enable()) return false;
  uint32_t ram = reinterpret_cast<uintptr_t>(__data_start__);
  ble_cfg_t config{};
  config.gap_cfg.role_count_cfg.adv_set_count = 1;
  config.gap_cfg.role_count_cfg.periph_role_count = 1;
  if (sd_ble_cfg_set(BLE_GAP_CFG_ROLE_COUNT, &config, ram) != NRF_SUCCESS) return false;
  config = {};
  config.common_cfg.vs_uuid_cfg.vs_uuid_count = 1;
  if (sd_ble_cfg_set(BLE_COMMON_CFG_VS_UUID, &config, ram) != NRF_SUCCESS) return false;
  config = {};
  config.gatts_cfg.service_changed.service_changed = 1;
  if (sd_ble_cfg_set(BLE_GATTS_CFG_SERVICE_CHANGED, &config, ram) != NRF_SUCCESS ||
      sd_ble_enable(&ram) != NRF_SUCCESS || !service.install()) return false;
  ready = true;
  wake();
  refreshLed();
  return true;
}

static bool start(const char* name, uint32_t bootloader) {
  if (!bootloader || !begin()) return false;
  Guard lock;
  if (enabled) return true;
  if (busy() || !advertisement.prepare(name)) return false;
  bootAddress = bootloader;
  if (sd_ble_gap_device_name_set(nullptr, reinterpret_cast<const uint8_t*>(name),
                                 strlen(name)) != NRF_SUCCESS) return false;
  enabled = true;
  if (!advertise(true)) return false;
  wake();
  return true;
}

static bool stop() {
  if (!ready) return true;
  Guard lock;
  if (handingOff) return false;
  enabled = false;
  if (advertising) {
    const auto rc = sd_ble_gap_adv_stop(meshBleAdvHandle);
    if (rc != NRF_SUCCESS && rc != NRF_ERROR_INVALID_STATE) {
      enabled = true;
      return false;
    }
    advertising = false;
  }
  if (connection != BLE_CONN_HANDLE_INVALID) {
    const auto rc = sd_ble_gap_disconnect(connection, BLE_HCI_REMOTE_USER_TERMINATED_CONNECTION);
    if (rc != NRF_SUCCESS && rc != NRF_ERROR_INVALID_STATE && rc != BLE_ERROR_INVALID_CONN_HANDLE)
      return false;
  }
  wake();
  return true;
}

static void shutdown() {
  if (!ready) return;
#ifdef WITH_BLE_BRIDGE
  mesh::blebridge::radio::stop();
#endif
  stop();
}

}} // namespace mesh_nrf52::dfu
