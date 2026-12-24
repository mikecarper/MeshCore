#pragma once
#include <ble.h>
#include <nrf_soc.h>
#include <InternalFileSystem.h>

namespace mesh_nrf52 { namespace bonds {

// Retain the existing peripheral bond directory and length-prefixed records.
// Firmware changes in either direction must leave previous pairings usable.
struct Keys {
  ble_gap_enc_key_t own_enc;
  ble_gap_enc_key_t peer_enc;
  ble_gap_id_key_t peer_id;
};
static_assert(sizeof(Keys) == 80, "Check the Adafruit bond file ABI");

using BondFile = Adafruit_LittleFS_Namespace::File;
// Adafruit LittleFS File does not close on destruction. In particular,
// writes are not committed until close, even when write() reports success.
// Keep every early return (including an unchanged subscription) leak-free.
struct ScopedBondFile : BondFile {
  using BondFile::BondFile;
  ScopedBondFile(const ScopedBondFile&) = delete;
  ScopedBondFile& operator=(const ScopedBondFile&) = delete;
  ~ScopedBondFile() { close(); }
};
constexpr char directory[] = "/adafruit/bond_prph";
constexpr char temp[] = "/adafruit/prph.tmp";
constexpr uint32_t flags = BLE_GATTS_SYS_ATTR_FLAG_SYS_SRVCS | BLE_GATTS_SYS_ATTR_FLAG_USR_SRVCS;
constexpr uint16_t maxAttrs = 128;
using Path = char[sizeof(directory) + 13];

static bool begin(bool clear) {
  if (!InternalFS.begin()) return false;
  if (clear && InternalFS.exists(directory) && !InternalFS.rmdir_r(directory)) return false;
  return InternalFS.exists(directory) || InternalFS.mkdir(directory);
}

static bool pathFor(const ble_gap_addr_t& address, Path& path) {
  if (address.addr_type != BLE_GAP_ADDR_TYPE_PUBLIC &&
      address.addr_type != BLE_GAP_ADDR_TYPE_RANDOM_STATIC) return false;
  const auto* a = address.addr;
  snprintf(path, sizeof(path), "%s/%02X%02X%02X%02X%02X%02X", directory,
           a[0], a[1], a[2], a[3], a[4], a[5]);
  return true;
}

// Bluetooth Core ah(), using the same Nordic ECB API and byte order as
// the SDK. An address match only selects a candidate for re-encryption.
static bool resolves(const ble_gap_addr_t& address, const ble_gap_irk_t& key) {
  nrf_ecb_hal_data_t block{};
  uint8_t valid = 0;
  for (unsigned i = 0; i < 16; ++i) {
    valid |= key.irk[i];
    block.key[15-i] = key.irk[i];
  }
  if (!valid) return false;
  for (unsigned i = 0; i < 3; ++i) block.cleartext[15-i] = address.addr[3+i];
  if (sd_ecb_block_encrypt(&block) != NRF_SUCCESS) return false;
  for (unsigned i = 0; i < 3; ++i)
    if (block.ciphertext[15-i] != address.addr[i]) return false;
  return true;
}

static bool readKeys(BondFile& file, Keys& keys) {
  return file && file.read() == sizeof(keys) &&
         file.read(reinterpret_cast<uint8_t*>(&keys), sizeof(keys)) == sizeof(keys) &&
         keys.own_enc.enc_info.auth && keys.own_enc.enc_info.ltk_len >= 7;
}

static bool load(const ble_gap_addr_t& address, Keys& keys) {
  Path path;
  if (pathFor(address, path)) {
    ScopedBondFile file(path, Adafruit_LittleFS_Namespace::FILE_O_READ, InternalFS);
    return readKeys(file, keys) && keys.peer_id.id_addr_info.addr_type == address.addr_type &&
           !memcmp(keys.peer_id.id_addr_info.addr, address.addr, sizeof(address.addr));
  }
  if (address.addr_type != BLE_GAP_ADDR_TYPE_RANDOM_PRIVATE_RESOLVABLE) return false;
  ScopedBondFile dir(directory, Adafruit_LittleFS_Namespace::FILE_O_READ, InternalFS);
  BondFile file(InternalFS);
  while (dir && (file = dir.openNextFile(Adafruit_LittleFS_Namespace::FILE_O_READ))) {
    const bool found = readKeys(file, keys) && resolves(address, keys.peer_id.id_info);
    file.close();
    if (found) return true;
  }
  return false;
}

static bool field(BondFile& file, const void* data, uint8_t size) {
  return file.write(size) == 1 && file.write(static_cast<const uint8_t*>(data), size) == size;
}

static bool save(const Keys& keys) {
  Path path;
  if (!pathFor(keys.peer_id.id_addr_info, path) || !keys.own_enc.enc_info.auth) return false;
  if (InternalFS.exists(temp) && !InternalFS.remove(temp)) return false;
  BondFile file(temp, Adafruit_LittleFS_Namespace::FILE_O_WRITE, InternalFS);
  // The optional display name is a NUL-terminated field. No outbound GATT
  // client discovery is necessary to populate it.
  const bool wrote = file && field(file, &keys, sizeof(keys)) && field(file, "", 1);
  file.close();
  return wrote && InternalFS.rename(temp, path);
}

static bool attributes(uint16_t handle, const Keys& keys, bool save) {
  Path path;
  if (!pathFor(keys.peer_id.id_addr_info, path) || !InternalFS.exists(path)) return false;
  ScopedBondFile file(path, save ? Adafruit_LittleFS_Namespace::FILE_O_WRITE : Adafruit_LittleFS_Namespace::FILE_O_READ, InternalFS);
  if (!file || !file.seek(0) || file.read() != sizeof(keys) || !file.seek(1 + sizeof(keys))) return false;
  const int name = file.read();
  if (name <= 0 || !file.seek(file.position() + name)) return false;
  const auto offset = file.position();
  const int old = file.read();
  uint8_t previous[maxAttrs];
  const bool stored = old > 0 && old <= maxAttrs && file.read(previous, old) == old;
  if (!save)
    return stored && sd_ble_gatts_sys_attr_set(handle, previous, old, flags) == NRF_SUCCESS;
  uint8_t attrs[maxAttrs];
  uint16_t size = sizeof(attrs);
  if (sd_ble_gatts_sys_attr_get(handle, attrs, &size, flags) != NRF_SUCCESS ||
      size == 0 || size > sizeof(attrs)) return false;
  if (stored && old == size && !memcmp(previous, attrs, size)) return true;
  return file.seek(offset) && field(file, attrs, size);
}

}} // namespace mesh_nrf52::bonds
