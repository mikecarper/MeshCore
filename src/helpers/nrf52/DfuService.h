#pragma once

#include <stddef.h>
#include <ble.h>
#include <ble_hci.h>
#include <string.h>

// The application exposes Nordic's legacy buttonless DFU control point only.
// Firmware transfer and validation are performed by the installed bootloader.
namespace mesh_nrf52 { namespace dfu {

static constexpr uint8_t serviceUuid[16] = {
    0x23, 0xd1, 0xbc, 0xea, 0x5f, 0x78, 0x23, 0x15,
    0xde, 0xef, 0x12, 0x12, 0x30, 0x15, 0, 0
};

struct Service {
  ble_gatts_char_handles_t control{};

  bool install(bool authenticated = false) {
    ble_uuid128_t base{};
    memcpy(base.uuid128, serviceUuid, sizeof(serviceUuid));
    ble_uuid_t uuid{0x1530, 0};
    uint16_t service;
    if (sd_ble_uuid_vs_add(&base, &uuid.type) != NRF_SUCCESS ||
        sd_ble_gatts_service_add(BLE_GATTS_SRVC_TYPE_PRIMARY, &uuid, &service) != NRF_SUCCESS)
      return false;

    // Preserve the attribute order, permissions and application revision that
    // DFU clients cache. Only the control point accepts a request to reboot.
    ble_gatts_attr_md_t data{};
    data.vloc = BLE_GATTS_VLOC_STACK;
    data.vlen = 1;
    if (authenticated) {
      BLE_GAP_CONN_SEC_MODE_SET_ENC_WITH_MITM(&data.write_perm);
    } else {
      BLE_GAP_CONN_SEC_MODE_SET_OPEN(&data.write_perm);
    }
    ble_gatts_char_md_t meta{};
    meta.char_props.write_wo_resp = 1;
    ble_gatts_attr_t value{};
    value.p_uuid = &uuid;
    value.p_attr_md = &data;
    value.max_len = 20;
    ble_gatts_char_handles_t unused;
    uuid.uuid = 0x1532;
    if (sd_ble_gatts_characteristic_add(service, &meta, &value, &unused) != NRF_SUCCESS) return false;

    ble_gatts_attr_md_t cccd{};
    cccd.vloc = BLE_GATTS_VLOC_STACK;
    BLE_GAP_CONN_SEC_MODE_SET_OPEN(&cccd.read_perm);
    if (authenticated) {
      BLE_GAP_CONN_SEC_MODE_SET_ENC_WITH_MITM(&cccd.write_perm);
    } else {
      BLE_GAP_CONN_SEC_MODE_SET_OPEN(&cccd.write_perm);
    }
    meta.char_props.write_wo_resp = 0;
    meta.char_props.write = meta.char_props.notify = 1;
    meta.p_cccd_md = &cccd;
    data.wr_auth = 1;
    value.max_len = 23;
    uuid.uuid = 0x1531;
    if (sd_ble_gatts_characteristic_add(service, &meta, &value, &control) != NRF_SUCCESS) return false;

    meta = {};
    meta.char_props.read = 1;
    data = {};
    data.vloc = BLE_GATTS_VLOC_STACK;
    if (authenticated) {
      BLE_GAP_CONN_SEC_MODE_SET_ENC_WITH_MITM(&data.read_perm);
    } else {
      BLE_GAP_CONN_SEC_MODE_SET_OPEN(&data.read_perm);
    }
    uint8_t revision[] = {1, 0};
    value.p_value = revision;
    value.init_len = value.max_len = sizeof(revision);
    uuid.uuid = 0x1534;
    return sd_ble_gatts_characteristic_add(service, &meta, &value, &unused) == NRF_SUCCESS;
  }

  bool authorize(uint16_t link, const ble_gatts_evt_rw_authorize_request_t& request,
                 bool ready) const {
    ble_gatts_rw_authorize_reply_params_t reply{};
    reply.type = request.type;
    if (request.type != BLE_GATTS_AUTHORIZE_TYPE_WRITE) {
      reply.params.read.gatt_status = BLE_GATT_STATUS_ATTERR_READ_NOT_PERMITTED;
      sd_ble_gatts_rw_authorize_reply(link, &reply);
      return false;
    }
    const auto& w = request.request.write;
    auto& out = reply.params.write;
    uint8_t cccd[2]{};
    ble_gatts_value_t v{sizeof(cccd), 0, cccd};
    if (!ready || w.handle != control.value_handle || w.op != BLE_GATTS_OP_WRITE_REQ) {
      out.gatt_status = BLE_GATT_STATUS_ATTERR_WRITE_NOT_PERMITTED;
    } else if (w.offset || !w.len || w.len > 23) {
      out.gatt_status = BLE_GATT_STATUS_ATTERR_INVALID_ATT_VAL_LENGTH;
    } else if (w.data[0] != 1) {
      out.gatt_status = BLE_GATT_STATUS_ATTERR_REQUEST_NOT_SUPPORTED;
    } else if (sd_ble_gatts_value_get(link, control.cccd_handle, &v) != NRF_SUCCESS ||
               v.len != 2 || !(cccd[0] & 1)) {
      out.gatt_status = BLE_GATT_STATUS_ATTERR_CPS_CCCD_CONFIG_ERROR;
    } else {
      out.gatt_status = BLE_GATT_STATUS_SUCCESS;
      out.update = 1;
      out.len = w.len;
      out.p_data = w.data;
    }
    return sd_ble_gatts_rw_authorize_reply(link, &reply) == NRF_SUCCESS && out.update;
  }
};

// Legacy B1 peer ABI. Only an authenticated Companion supplies bond material.
struct Peer {
  ble_gap_addr_t address;
  ble_gap_irk_t irk;
  ble_gap_enc_key_t key;
  uint8_t attributes[8];
  uint16_t crc;

  void finish() {
    crc = 0xffff;
    const auto* bytes = reinterpret_cast<const uint8_t*>(this);
    for (size_t i = 0; i < offsetof(Peer, crc); ++i) {
      crc ^= uint16_t(bytes[i]) << 8;
      for (unsigned bit = 0; bit < 8; ++bit)
        crc = (crc << 1) ^ ((crc & 0x8000) ? 0x1021 : 0);
    }
  }
};
static_assert(offsetof(Peer, crc) == 60, "Legacy DFU retained peer layout");

struct Advertisement {
  uint8_t data[BLE_GAP_ADV_SET_DATA_SIZE_MAX];
  uint8_t response[18];
  ble_gap_adv_data_t packet{};

  bool prepare(const char* name) {
    const size_t n = name ? strlen(name) : 0;
    if (!n || n > sizeof(data) - 8) return false;
    const uint8_t header[] = {2, BLE_GAP_AD_TYPE_FLAGS, BLE_GAP_ADV_FLAGS_LE_ONLY_GENERAL_DISC_MODE,
                              2, BLE_GAP_AD_TYPE_TX_POWER_LEVEL, 4,
                              uint8_t(n + 1), BLE_GAP_AD_TYPE_COMPLETE_LOCAL_NAME};
    memcpy(data, header, sizeof(header));
    memcpy(data + sizeof(header), name, n);
    response[0] = 17;
    response[1] = BLE_GAP_AD_TYPE_128BIT_SERVICE_UUID_COMPLETE;
    memcpy(response + 2, serviceUuid, sizeof(serviceUuid));
    packet.adv_data = {data, uint16_t(n + sizeof(header))};
    packet.scan_rsp_data = {response, sizeof(response)};
    return true;
  }
};

}} // namespace mesh_nrf52::dfu
