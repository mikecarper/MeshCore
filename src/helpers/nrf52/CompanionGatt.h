#pragma once
#include <ble.h>
#include <string.h>

namespace mesh_nrf52 { namespace gatt {

constexpr uint8_t uartUuid[] = {
    0x9e,0xca,0xdc,0x24,0x0e,0xe5,0xa9,0xe0,0x93,0xf3,0xa3,0xb5,1,0,0x40,0x6e
};

inline bool authenticated(const ble_gap_conn_sec_t& security) {
  return security.sec_mode.sm == 1 && security.sec_mode.lv >= 3;
}

inline bool setPin(const char* digits) {
  if (!digits || strlen(digits) != BLE_GAP_PASSKEY_LEN) return false;
  ble_opt_t option{};
  option.gap_opt.passkey.p_passkey = reinterpret_cast<const uint8_t*>(digits);
  return sd_ble_opt_set(BLE_GAP_OPT_PASSKEY, &option) == NRF_SUCCESS;
}

// Same fixed passkey profile as the pinned SDK's setPIN(). S140 handles
// SMP, PIN verification, key generation and link encryption.
template<class Keys>
bool pair(uint16_t link, bool blocked, Keys& pending) {
  if (blocked)
    return sd_ble_gap_sec_params_reply(link, BLE_GAP_SEC_STATUS_REPEATED_ATTEMPTS,
                                       nullptr, nullptr) == NRF_SUCCESS;
  ble_gap_sec_params_t params{};
  params.bond = params.mitm = 1;
  params.io_caps = BLE_GAP_IO_CAPS_DISPLAY_ONLY;
  params.min_key_size = 7;
  params.max_key_size = 16;
  params.kdist_own.enc = params.kdist_own.id = 1;
  params.kdist_peer = params.kdist_own;
  pending = {};
  ble_gap_sec_keyset_t keys{};
  keys.keys_own.p_enc_key = &pending.own_enc;
  keys.keys_peer.p_enc_key = &pending.peer_enc;
  keys.keys_peer.p_id_key = &pending.peer_id;
  return sd_ble_gap_sec_params_reply(link, BLE_GAP_SEC_STATUS_SUCCESS, &params, &keys) == NRF_SUCCESS;
}

inline bool vendor(const uint8_t* bytes, ble_uuid_t& uuid) {
  ble_uuid128_t base{};
  memcpy(base.uuid128, bytes, 16);
  uuid.uuid = uint16_t(bytes[12]) | uint16_t(bytes[13]) << 8;
  return sd_ble_uuid_vs_add(&base, &uuid.type) == NRF_SUCCESS;
}

struct Notify {
  ble_gatts_char_handles_t handles{};

  bool notifyEnabled(uint16_t handle) const {
    uint8_t flags[2]{};
    ble_gatts_value_t value{2, 0, flags};
    return handles.cccd_handle != BLE_GATT_HANDLE_INVALID &&
           sd_ble_gatts_value_get(handle, handles.cccd_handle, &value) == NRF_SUCCESS &&
           value.len == 2 && (flags[0] & 1);
  }

  size_t write(uint16_t handle, const uint8_t* data, size_t length, bool* full = nullptr) const {
    ble_gap_conn_sec_t sec{};
    if (!length || length > UINT16_MAX || sd_ble_gap_conn_sec_get(handle, &sec) != NRF_SUCCESS ||
        !authenticated(sec)) return 0;
    uint16_t size = length;
    ble_gatts_hvx_params_t p{};
    p.handle = handles.value_handle;
    p.type = BLE_GATT_HVX_NOTIFICATION;
    p.p_data = data;
    p.p_len = &size;
    const auto rc = sd_ble_gatts_hvx(handle, &p);
    if (full) *full = rc == NRF_ERROR_RESOURCES;
    return rc == NRF_SUCCESS ? size : 0;
  }
};

enum class Role { Notify, Write, UartInput };
inline bool add(uint16_t service, ble_uuid_t uuid, const char* label, uint16_t size,
                Role role, ble_gatts_char_handles_t& handles) {
  ble_gatts_attr_md_t data{}, desc{}, cccd{};
  data.vloc = desc.vloc = cccd.vloc = BLE_GATTS_VLOC_STACK;
  data.vlen = 1;
  ble_gatts_char_md_t meta{};
  if (role == Role::Notify) {
    BLE_GAP_CONN_SEC_MODE_SET_ENC_WITH_MITM(&data.read_perm);
    BLE_GAP_CONN_SEC_MODE_SET_OPEN(&cccd.read_perm);
    cccd.write_perm = data.read_perm;
    meta.char_props.notify = 1;
    meta.p_cccd_md = &cccd;
  } else {
    BLE_GAP_CONN_SEC_MODE_SET_ENC_WITH_MITM(&data.write_perm);
    meta.char_props.write = 1;
    meta.char_props.write_wo_resp = role == Role::UartInput;
  }
  desc.read_perm = data.read_perm;
  meta.p_user_desc_md = &desc;
  meta.p_char_user_desc = (uint8_t*)label;
  meta.char_user_desc_max_size = meta.char_user_desc_size = strlen(label);
  ble_gatts_attr_t value{};
  value.p_uuid = &uuid;
  value.p_attr_md = &data;
  value.max_len = size;
  return sd_ble_gatts_characteristic_add(service, &meta, &value, &handles) == NRF_SUCCESS;
}

inline bool uart(Notify& tx, ble_gatts_char_handles_t& rx, uint16_t mtu) {
  ble_uuid_t uuid{};
  uint16_t service;
  if (!vendor(uartUuid, uuid) ||
      sd_ble_gatts_service_add(BLE_GATTS_SRVC_TYPE_PRIMARY, &uuid, &service) != NRF_SUCCESS)
    return false;
  // Handles are cached by bonded phones. Preserve service, TXD + description,
  // RXD + description, optional DFU, then optional mOTA in precisely this order.
  uuid.uuid = 3;
  if (!add(service, uuid, "TXD", mtu, Role::Notify, tx.handles)) return false;
  uuid.uuid = 2;
  return add(service, uuid, "RXD", mtu, Role::UartInput, rx);
}

#if COMPANION_FEATURE_BLE_MOTA_SOURCE
inline bool vendor(const char* text, ble_uuid_t& uuid) {
  uint8_t bytes[16]{};
  for (int i = 31; i >= 0; --i) {
    if (*text == '-') ++text;
    char c = *text++;
    unsigned nibble = c >= '0' && c <= '9' ? c - '0' : unsigned(c - 'a') + 10;
    if (nibble > 15) return false;
    bytes[i / 2] |= nibble << ((i & 1) * 4);
  }
  return !*text && vendor(bytes, uuid);
}

inline bool mota(Notify& requests, ble_gatts_char_handles_t& responses) {
  ble_uuid_t id{};
  uint16_t svc;
  return vendor(mesh::ota::BLE_MOTA_SERVICE_UUID, id) &&
         sd_ble_gatts_service_add(BLE_GATTS_SRVC_TYPE_PRIMARY, &id, &svc) == NRF_SUCCESS &&
         vendor(mesh::ota::BLE_MOTA_REQUEST_UUID, id) &&
         add(svc, id, "mOTA device request", mesh::ota::BLE_MOTA_REQUEST_MAX, Role::Notify,
             requests.handles) &&
         vendor(mesh::ota::BLE_MOTA_RESPONSE_UUID, id) &&
         add(svc, id, "mOTA host response", mesh::ota::BLE_MOTA_RESPONSE_MAX, Role::Write, responses);
}
#endif

}} // namespace mesh_nrf52::gatt
