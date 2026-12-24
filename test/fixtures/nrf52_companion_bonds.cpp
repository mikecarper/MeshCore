#include "helpers/nrf52/CompanionBonds.h"

static uint8_t subscription;
uint32_t sd_ecb_block_encrypt(nrf_ecb_hal_data_t*) { return NRF_ERROR_INVALID_STATE; }
uint32_t sd_ble_gatts_sys_attr_get(uint16_t, uint8_t* data, uint16_t* n, uint32_t) {
  assert(*n >= 2);
  data[0] = subscription;
  data[1] = 0;
  *n = 2;
  return NRF_SUCCESS;
}
uint32_t sd_ble_gatts_sys_attr_set(uint16_t, const uint8_t* data, uint16_t n, uint32_t) {
  assert(n == 2 && data);
  subscription = data[0];
  return NRF_SUCCESS;
}
int main() {
  using namespace mesh_nrf52::bonds;
  assert(begin(false));
  Keys keys{};
  keys.own_enc.enc_info.auth = 1;
  keys.own_enc.enc_info.ltk_len = 16;
  const ble_gap_addr_t phone{0, BLE_GAP_ADDR_TYPE_RANDOM_STATIC, {1,2,3,4,5,0xc6}};
  keys.peer_id.id_addr_info = phone;
  assert(save(keys) && !InternalFS.open);
  assert(!attributes(0, keys, false) && !InternalFS.open);
  for (int round = 0; round < 4; ++round) {
    subscription = round % 2;
    assert(attributes(0, keys, true) && !InternalFS.open);
    assert(attributes(0, keys, true) && !InternalFS.open);
    // Discard all connection state and recover solely from committed bytes.
    keys = {};
    subscription = 99;
    assert(load(phone, keys) && !InternalFS.open);
    assert(attributes(1, keys, false) && subscription == round % 2 && !InternalFS.open);
  }
  InternalFS.files["/adafruit/bond_prph/0102030405C6"].resize(5);
  assert(!load(phone, keys) && !InternalFS.open);
  assert(begin(true) && !load(phone, keys) && !InternalFS.open);
}
