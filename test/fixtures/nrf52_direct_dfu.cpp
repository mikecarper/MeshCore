// Compile against Nordic's actual S140 types and SVC signatures, without a radio.
#include <cassert>
#include <atomic>
#include <cstring>
#include "helpers/nrf52/DfuService.h"

static unsigned additions, configs, starts, stops, disconnects, replies, handoffs, waited;
static bool subscribed, rejectWrite, failStart;
static uint16_t lastStatus, advInterval, advDuration;

uint32_t sd_ble_uuid_vs_add(const ble_uuid128_t* uuid, uint8_t* type) {
  assert(!memcmp(uuid->uuid128, mesh_nrf52::dfu::serviceUuid, 16));
  *type = 2;
  return NRF_SUCCESS;
}
uint32_t sd_ble_gatts_service_add(uint8_t kind, const ble_uuid_t* uuid, uint16_t* handle) {
  assert(kind == BLE_GATTS_SRVC_TYPE_PRIMARY && uuid->type == 2 && uuid->uuid == 0x1530);
  *handle = 12;
  return NRF_SUCCESS;
}
uint32_t sd_ble_gatts_characteristic_add(uint16_t handle, const ble_gatts_char_md_t* meta,
                                        const ble_gatts_attr_t* attr, ble_gatts_char_handles_t* out) {
  assert(handle == 12 && attr->p_uuid->type == 2 && attr->p_attr_md->vloc == BLE_GATTS_VLOC_STACK);
  switch (++additions) {
    case 1:
      assert(attr->p_uuid->uuid == 0x1532 && meta->char_props.write_wo_resp && attr->max_len == 20);
      break;
    case 2:
      assert(attr->p_uuid->uuid == 0x1531 && meta->char_props.write && meta->char_props.notify);
      assert(meta->p_cccd_md && attr->p_attr_md->wr_auth && attr->max_len == 23);
      out->value_handle = 16;
      out->cccd_handle = 17;
      break;
    case 3:
      assert(attr->p_uuid->uuid == 0x1534 && meta->char_props.read && !meta->char_props.write);
      assert(attr->init_len == 2 && attr->p_value[0] == 1 && attr->p_value[1] == 0);
      break;
    default: assert(false);
  }
  return NRF_SUCCESS;
}
uint32_t sd_ble_gatts_value_get(uint16_t link, uint16_t handle, ble_gatts_value_t* v) {
  assert(link == 7 && handle == 17 && v->len == 2);
  v->p_value[0] = subscribed;
  return NRF_SUCCESS;
}
uint32_t sd_ble_gatts_rw_authorize_reply(uint16_t link, const ble_gatts_rw_authorize_reply_params_t* r) {
  ++replies;
  assert(link == 7 && r->type == BLE_GATTS_AUTHORIZE_TYPE_WRITE);
  const auto& w = r->params.write;
  lastStatus = w.gatt_status;
  if (!lastStatus) assert(w.update && w.len == 2 && w.p_data[0] == 1 && w.p_data[1] == 4);
  return rejectWrite ? NRF_ERROR_BUSY : NRF_SUCCESS;
}
uint32_t sd_ble_gap_adv_set_configure(uint8_t* handle, const ble_gap_adv_data_t* a,
                                      const ble_gap_adv_params_t* p) {
  ++configs;
  assert(*handle == 3); // Borrow the existing bridge advertising set.
  assert(p->properties.type == BLE_GAP_ADV_TYPE_CONNECTABLE_SCANNABLE_UNDIRECTED);
  const uint8_t expected[] = {2, 1, 6, 2, 10, 4, 11, 9, 'G','A','T','5','6','2','_','O','T','A'};
  assert(a->adv_data.len == sizeof(expected) && !memcmp(a->adv_data.p_data, expected, sizeof(expected)));
  assert(a->scan_rsp_data.len == 18 && a->scan_rsp_data.p_data[0] == 17 && a->scan_rsp_data.p_data[1] == 7);
  assert(!memcmp(a->scan_rsp_data.p_data + 2, mesh_nrf52::dfu::serviceUuid, 16));
  advDuration = p->duration;
  advInterval = p->interval;
  return NRF_SUCCESS;
}
uint32_t sd_ble_gap_adv_start(uint8_t handle, uint8_t) {
  assert(handle == 3);
  ++starts;
  return failStart ? NRF_ERROR_BUSY : NRF_SUCCESS;
}
uint32_t sd_ble_gap_adv_stop(uint8_t handle) { assert(handle == 3); ++stops; return NRF_SUCCESS; }
uint32_t sd_ble_gap_tx_power_set(uint8_t, uint16_t h, int8_t dbm) { assert(h == 3 && dbm == 4); return 0; }
uint32_t sd_ble_gap_device_name_set(const ble_gap_conn_sec_mode_t*, const uint8_t* s, uint16_t n) {
  assert(n == 10 && !memcmp(s, "GAT562_OTA", 10));
  return 0;
}
uint32_t sd_ble_gap_disconnect(uint16_t h, uint8_t) { assert(h == 7); ++disconnects; return 0; }
uint32_t sd_ble_gatts_sys_attr_set(uint16_t, const uint8_t*, uint16_t, uint32_t) { return 0; }
uint32_t sd_ble_gatts_sys_attr_get(uint16_t, uint8_t* d, uint16_t* n, uint32_t) {
  assert(*n == 8);
  d[0] = 0x42;
  return 0;
}
uint32_t sd_ble_gap_sec_params_reply(uint16_t, uint8_t, const ble_gap_sec_params_t*, const ble_gap_sec_keyset_t*) { return 0; }
uint32_t sd_ble_gap_sec_info_reply(uint16_t, const ble_gap_enc_info_t*, const ble_gap_irk_t*, const ble_gap_sign_info_t*) { return 0; }
uint32_t sd_ble_gatts_exchange_mtu_reply(uint16_t, uint16_t mtu) { assert(mtu == 23); return 0; }
uint32_t sd_ble_gap_phy_update(uint16_t, const ble_gap_phys_t*) { return 0; }
uint32_t sd_ble_gap_data_length_update(uint16_t, const ble_gap_data_length_params_t*, ble_gap_data_length_limitation_t*) { return 0; }
uint32_t sd_ble_user_mem_reply(uint16_t, const ble_user_mem_block_t*) { return 0; }

namespace mesh_nrf52 { namespace dfu {
uint8_t meshBleAdvHandle = 3;
struct Guard { Guard() {} };
void wake() {}
void delay(unsigned ms) { waited += ms; }
@STATE@
bool begin() { return ready || (ready = service.install()); }
void mesh_nrf52_direct_dfu_handoff(uint16_t link, const Peer* peer, uint32_t) {
  assert(link == 7 && peer->address.addr[0] == 21 && peer->attributes[0] == 0x42);
  assert(waited == 61 && bootAddress == 0xf4000);
  ++handoffs;
  // Independent CRC check for the retained peer bytes.
  uint16_t crc = 0xffff;
  for (unsigned i = 0; i < 60; ++i) {
    uint8_t x = (crc >> 8) ^ reinterpret_cast<const uint8_t*>(peer)[i];
    x ^= x >> 4;
    crc = (crc << 8) ^ (uint16_t(x) << 12) ^ (uint16_t(x) << 5) ^ x;
  }
  assert(peer->crc == crc);
}
@SESSION@
}}

int main() {
  using namespace mesh_nrf52::dfu;
  constexpr auto name = "GAT562_OTA";
  assert(!start(name, 0) && !start("this name exceeds packet capacity", 0xf4000));
  failStart = true;
  assert(!start(name, 0xf4000) && !busy());
  failStart = false;
  assert(start(name, 0xf4000) && busy() && advInterval == 32 && advDuration == 3000);
  assert(start(name, 0xf4000) && starts == 2 && additions == 3);
  ble_evt_t e{};
  e.header.evt_id = BLE_GAP_EVT_ADV_SET_TERMINATED;
  auto& a = e.evt.gap_evt.params.adv_set_terminated;
  a.adv_handle = 3;
  a.reason = BLE_GAP_EVT_ADV_SET_TERMINATED_REASON_TIMEOUT;
  dispatch(e);
  assert(starts == 3 && advInterval == 244 && !advDuration);
  assert(stop() && !busy() && stops == 1);
  dispatch(e);
  assert(starts == 3);
  assert(start(name, 0xf4000));

  auto connect = [] {
    ble_evt_t e{};
    e.header.evt_id = BLE_GAP_EVT_CONNECTED;
    e.evt.gap_evt.conn_handle = 7;
    e.evt.gap_evt.params.connected.peer_addr.addr[0] = 21;
    e.evt.gap_evt.params.connected.conn_params.max_conn_interval = 24;
    dispatch(e);
    e.header.evt_id = BLE_GATTS_EVT_EXCHANGE_MTU_REQUEST;
    dispatch(e);
  };
  connect();
  e = {};
  e.header.evt_id = BLE_GAP_EVT_DISCONNECTED;
  e.evt.gap_evt.conn_handle = 7;
  dispatch(e);
  assert(starts == 5 && advInterval == 32);
  connect();
  assert(stop() && disconnects == 1 && busy());
  dispatch(e);
  assert(starts == 5 && !busy());
  assert(start(name, 0xf4000));
  connect();

  // Nordic app-mode START_DFU write (01 04). The second byte lives in
  // the event buffer immediately after Nordic's variable-size data[1].
  e = {};
  e.header.evt_id = BLE_GATTS_EVT_RW_AUTHORIZE_REQUEST;
  e.evt.gatts_evt.conn_handle = 7;
  auto& request = e.evt.gatts_evt.params.authorize_request;
  request.type = BLE_GATTS_AUTHORIZE_TYPE_WRITE;
  auto& w = request.request.write;
  w.op = BLE_GATTS_OP_WRITE_REQ;
  w.handle = 16;
  w.len = 2;
  const uint8_t payload[] = {1, 4};
  memcpy(reinterpret_cast<uint8_t*>(&w) + offsetof(ble_gatts_evt_write_t, data), payload, 2);
  dispatch(e);
  assert(lastStatus == BLE_GATT_STATUS_ATTERR_CPS_CCCD_CONFIG_ERROR);
  subscribed = true;
  w.len = 0; dispatch(e); assert(lastStatus);
  w.len = 2; w.offset = 1; dispatch(e); assert(lastStatus);
  w.offset = 0; w.data[0] = 3; dispatch(e); assert(lastStatus);
  w.data[0] = 1; w.op = BLE_GATTS_OP_PREP_WRITE_REQ; dispatch(e); assert(lastStatus);
  w.op = BLE_GATTS_OP_WRITE_REQ;
  rejectWrite = true; dispatch(e);
  assert(!waited && !handoffs);
  rejectWrite = false; dispatch(e);
  assert(!lastStatus && handoffs == 1 && replies == 7);
  dispatch(e);
  assert(lastStatus && handoffs == 1);
}
