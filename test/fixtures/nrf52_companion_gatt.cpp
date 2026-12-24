// Direct Companion server contract using real S140 declarations.
#include <cassert>
#include <cstring>
#define COMPANION_FEATURE_BLE_MOTA_SOURCE 1
#include "helpers/BleMotaProtocol.h"
#include "helpers/nrf52/CompanionGatt.h"
#include "helpers/nrf52/DfuService.h"

static unsigned service, attribute, notified;
static bool secure, queueFull;
static uint8_t status;

uint32_t sd_ble_uuid_vs_add(const ble_uuid128_t*, uint8_t* type) {
  *type = BLE_UUID_TYPE_VENDOR_BEGIN;
  return NRF_SUCCESS;
}
uint32_t sd_ble_gatts_service_add(uint8_t kind, const ble_uuid_t* id, uint16_t* out) {
  constexpr uint16_t order[] = {1, 0x1530, 0x8fc2};
  assert(service < 3 && kind == BLE_GATTS_SRVC_TYPE_PRIMARY && id->uuid == order[service]);
  *out = ++service;
  return NRF_SUCCESS;
}
uint32_t sd_ble_gatts_characteristic_add(uint16_t svc, const ble_gatts_char_md_t* m,
                                        const ble_gatts_attr_t* a, ble_gatts_char_handles_t* h) {
  constexpr uint16_t order[] = {3,2,0x1532,0x1531,0x1534,0xa1ee,0x8a51};
  assert(svc == service && attribute < 7 && a->p_uuid->uuid == order[attribute]);
  const auto& md = *a->p_attr_md;
  if (m->char_props.write || m->char_props.write_wo_resp)
    assert(md.write_perm.sm == 1 && md.write_perm.lv == 3);
  if (m->char_props.read)
    assert(md.read_perm.sm == 1 && md.read_perm.lv == 3);
  if (m->char_props.notify) {
    assert(m->p_cccd_md && m->p_cccd_md->write_perm.sm == 1 && m->p_cccd_md->write_perm.lv == 3);
    h->cccd_handle = 10 + attribute;
  }
  if (attribute == 1) assert(m->char_props.write && m->char_props.write_wo_resp);
  if (attribute == 3) assert(md.wr_auth);
  h->value_handle = ++attribute;
  return NRF_SUCCESS;
}
uint32_t sd_ble_gap_conn_sec_get(uint16_t, ble_gap_conn_sec_t* sec) {
  if (secure) { BLE_GAP_CONN_SEC_MODE_SET_ENC_WITH_MITM(&sec->sec_mode); }
  else { BLE_GAP_CONN_SEC_MODE_SET_ENC_NO_MITM(&sec->sec_mode); }
  return NRF_SUCCESS;
}
uint32_t sd_ble_gatts_hvx(uint16_t, const ble_gatts_hvx_params_t* params) {
  assert(params->type == BLE_GATT_HVX_NOTIFICATION && *params->p_len == 2);
  if (queueFull) return NRF_ERROR_RESOURCES;
  ++notified;
  return NRF_SUCCESS;
}
uint32_t sd_ble_gap_sec_params_reply(uint16_t, uint8_t s, const ble_gap_sec_params_t* p,
                                     const ble_gap_sec_keyset_t* k) {
  status = s;
  if (s == BLE_GAP_SEC_STATUS_SUCCESS) {
    assert(p && p->bond && p->mitm && p->io_caps == BLE_GAP_IO_CAPS_DISPLAY_ONLY);
    assert(k && k->keys_own.p_enc_key && k->keys_peer.p_id_key);
  } else assert(!p && !k);
  return NRF_SUCCESS;
}
int main() {
  using namespace mesh_nrf52;
  gatt::Notify tx, request;
  ble_gatts_char_handles_t rx{}, response{};
  dfu::Service update;
  assert(gatt::uart(tx, rx, 247) && update.install(true) && gatt::mota(request, response));
  assert(attribute == 7 && service == 3);
  uint8_t data[] = {1,2};
  assert(!tx.write(0, data, 2) && !request.write(0, data, 2) && !notified);
  secure = queueFull = true;
  bool full = false;
  assert(!tx.write(0, data, 2, &full) && full && !notified);
  queueFull = false;
  assert(tx.write(0, data, 2) == 2 && request.write(0, data, 2) == 2 && notified == 2);
  struct { ble_gap_enc_key_t own_enc, peer_enc; ble_gap_id_key_t peer_id; } keys{};
  assert(gatt::pair(0, true, keys) && status == BLE_GAP_SEC_STATUS_REPEATED_ATTEMPTS);
  assert(gatt::pair(0, false, keys) && status == BLE_GAP_SEC_STATUS_SUCCESS);
}
