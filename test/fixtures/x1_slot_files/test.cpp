#include "CustomLFS_QSPIFlash.h"
#include "OtaStoreX1Slots.h"
#include "OtaStore.h"
#ifdef MESHCORE_WHOLE_BANKS
#include "whole_bank.h"
namespace mesh { namespace ota {
bool bank_lfs_block(unsigned, const wb_block&, uint32_t&);
} }
#endif
#include "../slot_upload_checks.h"
#include <algorithm>
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>
#include <zlib.h>

using namespace mesh::ota;
TestX1Flash QSPIFlash;
static OtaBootSlot savedCatalog[2]{};
static bool compressedLoader;
namespace mesh { namespace ota {
bool ota_x1_slot_deflate_supported() { return compressedLoader; }
static bool legacyJournal;
bool ota_x1_legacy_journal() { return legacyJournal; }
bool ota_read_boot_slots(OtaBootSlot slots[2]) { memcpy(slots, savedCatalog, sizeof(savedCatalog)); return true; }
} }
extern "C" void* pvPortMalloc(size_t size) { return malloc(size); }
extern "C" void vPortFree(void* p) { free(p); }
static std::vector<uint8_t> nor(8 * 1024 * 1024);
static int writes, cut = -1;
static lfs_config cfg{};

static int readBlock(const lfs_config*, uint32_t b, uint32_t off, void* data, uint32_t n) {
  assert(b < cfg.block_count && n <= 4096 - off);
  memcpy(data, nor.data() + b * 4096 + off, n);
  return 0;
}
static int programBlock(const lfs_config*, uint32_t b, uint32_t off, const void* data, uint32_t n) {
  if (cut >= 0 && writes >= cut) return LFS_ERR_IO;
  assert(b < cfg.block_count && n <= 4096 - off);
  const auto* src = static_cast<const uint8_t*>(data);
  for (unsigned i = 0; i < n; ++i) {
    auto& dest = nor[b * 4096 + off + i];
    assert((dest & src[i]) == src[i]);
    dest = src[i];
  }
  ++writes;
  return 0;
}
static int eraseBlock(const lfs_config*, uint32_t b) {
  if (cut >= 0 && writes >= cut) return LFS_ERR_IO;
  assert(b < cfg.block_count);
  memset(nor.data() + b * 4096, 0xff, 4096);
  ++writes;
  return 0;
}
static int syncDisk(const lfs_config*) { return 0; }
static void mount(bool reset) {
  if (reset) {
    std::fill(nor.begin(), nor.end(), 0xff);
    assert(lfs_format(&QSPIFlash.fs, &cfg) == 0);
  }
  QSPIFlash.fs = {};
  assert(lfs_mount(&QSPIFlash.fs, &cfg) == 0);
  x1_boot_slot_filesystem_mounted(true);
}
static void unmount() {
  x1_boot_slot_filesystem_mounted(false);
  assert(lfs_unmount(&QSPIFlash.fs) == 0);
}
static void putFile(const char* path, const std::vector<uint8_t>& data) {
  lfs_file_t f{};
  assert(lfs_file_open(&QSPIFlash.fs, &f, path, LFS_O_CREAT | LFS_O_WRONLY) == 0);
  assert(lfs_file_write(&QSPIFlash.fs, &f, data.data(), data.size()) == int(data.size()));
  assert(lfs_file_close(&QSPIFlash.fs, &f) == 0);
}
static void checkFile(const char* path, const std::vector<uint8_t>& expected) {
  std::vector<uint8_t> actual(expected.size());
  lfs_file_t f{};
  assert(lfs_file_open(&QSPIFlash.fs, &f, path, LFS_O_RDONLY) == 0 && f.size == expected.size());
  assert(lfs_file_read(&QSPIFlash.fs, &f, actual.data(), actual.size()) == int(actual.size()));
  assert(lfs_file_close(&QSPIFlash.fs, &f) == 0 && expected == actual);
}
static std::vector<uint8_t> firmware(size_t size, uint8_t seed) {
  std::vector<uint8_t> data(size);
  for (size_t i = 0; i < size; ++i) data[i] = uint8_t(i / 13 + seed * (i ^ (i >> 8)));
  uint32_t vectors[] = {0x20010000, mota_nrf52_app_base() + 0x101};
  memcpy(data.data(), vectors, sizeof(vectors));
  return data;
}
static void checkBootView(const OtaBootSlot& slot, const std::vector<uint8_t>& expected) {
  // Resolve sequential blocks using only the head descriptor and first pointer
  // of each CTZ block. This implementation is independent of the app's LFS API.
  std::vector<uint32_t> blockList;
  bool packed = slot.media == MOTA_SLOT_MEDIA_X1_DEFLATE;
  size_t bytes = packed ? slot.offset >> 11 : expected.size();
  std::vector<uint8_t> data(bytes);
  size_t end = 0;
  for (unsigned i = 0; end < bytes; ++i) {
    blockList.push_back(0);
    end += 4096 - (i ? 4 * (1 + __builtin_ctz(i)) : 0);
  }
  uint32_t block = slot.offset & 2047u;
  for (unsigned i = blockList.size(); i--;) {
    assert(block >= 2 && block < cfg.block_count);
    blockList[i] = block;
    if (i) memcpy(&block, nor.data() + block * 4096, 4);
  }
  size_t pos = 0;
  for (unsigned i = 0; i < blockList.size(); ++i) {
    unsigned off = i ? 4 * (1 + __builtin_ctz(i)) : 0;
    size_t count = std::min<size_t>(4096 - off, bytes - pos);
    memcpy(data.data() + pos, nor.data() + blockList[i] * 4096 + off, count);
    pos += count;
  }
  if (!packed) { assert(data == expected); return; }
  std::vector<uint8_t> decoded(expected.size());
  pos = 0;
  size_t cursor = 0;
  for (; pos < decoded.size();) {
    assert(cursor + 2 <= data.size());
    uint16_t header = data[cursor] | uint16_t(data[cursor + 1]) << 8;
    cursor += 2;
    size_t n = header & 0x7fff, plain = std::min<size_t>(2048, decoded.size() - pos);
    assert(n && cursor + n <= data.size());
    if (header & 0x8000) {
      assert(n == plain);
      memcpy(decoded.data() + pos, data.data() + cursor, plain);
    } else {
      z_stream zs{};
      assert(inflateInit2(&zs, -15) == Z_OK);
      zs.next_in = data.data() + cursor; zs.avail_in = n;
      zs.next_out = decoded.data() + pos; zs.avail_out = plain;
      assert(inflate(&zs, Z_FINISH) == Z_STREAM_END && zs.avail_in == 0 && zs.avail_out == 0);
      assert(inflateEnd(&zs) == Z_OK);
    }
    pos += plain; cursor += n;
  }
  assert(cursor == data.size() && decoded == expected);
}
int main() {
#ifdef MOTA_CUSTOM_LFS_SLOTS
  const auto mib = atoi(getenv("MESH_TEST_MIB"));
  assert(mib == 2 || mib == 4 || mib == 8);
  QSPIFlash.bytes = mib * 1024 * 1024;
  nor.resize(QSPIFlash.bytes);
#endif
  cfg.read = readBlock; cfg.prog = programBlock; cfg.erase = eraseBlock; cfg.sync = syncDisk;
  cfg.read_size = cfg.prog_size = 256; cfg.block_size = 4096; cfg.block_count = nor.size() / 4096; cfg.lookahead = 32;
  const std::vector<uint8_t> contacts = {'r','a','d','i','o'}, channels = {1,3,5};
  const uint32_t reserved = mota_nrf52_layout_stage_ceiling() - mota_nrf52_app_base() - 4096;
  assert(x1_boot_slot_probe(true).state == TrackerSlotState::Unavailable);
  mount(true);
  putFile("/contacts3", contacts); putFile("/channels2", channels);
#ifdef MESHCORE_WHOLE_BANKS
  uint32_t sectors[2 * WB_BLOCKS] = {};
  wb_block block{};
  for (unsigned n = 1; n <= 2 * WB_BLOCKS; ++n) {
    unsigned i = n % (2 * WB_BLOCKS);
    block.cookie.index = i;
    memset(block.data, uint8_t(i), sizeof block.data);
    assert(bank_lfs_block(i, block, sectors[i]));
    assert(!(sectors[i] & 7) && sectors[i] >= 16);
    assert(!memcmp(nor.data() + sectors[i] * 512, &block, WB_PAGE));
  }
  assert(!bank_lfs_block(1, block, sectors[1]));
  unmount();
  // Bootloader writes by raw sector, including the complete final page.
  for (unsigned i = 0; i < 2 * WB_BLOCKS; ++i)
    memset(nor.data() + sectors[i] * 512, (i + 1) & 255, WB_PAGE);
  mount(false);
  for (unsigned i = 0; i < 2 * WB_BLOCKS; ++i) {
    char path[32];
    snprintf(path, sizeof path, "/mc_fw_slots/%03u", i);
    checkFile(path, std::vector<uint8_t>(WB_PAGE, (i + 1) & 255));
  }
  checkFile("/contacts3", contacts);
  checkFile("/channels2", channels);
  unmount();
  mount(true);
  putFile("/contacts3", contacts); putFile("/channels2", channels);
#endif
#ifdef MOTA_CUSTOM_LFS_SLOTS
  QSPIFlash.bytes /= 2;
  assert(!x1_boot_slot_store() && !x1_boot_slot_claim(reserved));
  QSPIFlash.bytes *= 2;
#else
  QSPIFlash.name = "unexpected";
  assert(!x1_boot_slot_store() && !x1_boot_slot_claim(reserved));
  QSPIFlash.name = "GD25Q64C";
#endif
  int unchanged = writes;
  assert(x1_boot_slot_probe(false).state == TrackerSlotState::Unchecked);
  auto r = x1_boot_slot_probe(true);
  assert(r.state == TrackerSlotState::Ready && r.slotBytes == reserved && writes == unchanged);
  // An existing unrelated directory is never adopted or emptied.
  assert(lfs_mkdir(&QSPIFlash.fs, "/mc_fw_slots") == 0);
  putFile("/mc_fw_slots/user.txt", contacts);
  unchanged = writes;
  assert(x1_boot_slot_probe(true).state == TrackerSlotState::Occupied && !x1_boot_slot_claim(reserved));
  assert(writes == unchanged);
  checkFile("/mc_fw_slots/user.txt", contacts);
  assert(lfs_remove(&QSPIFlash.fs, "/mc_fw_slots/user.txt") == 0);
  // Interrupted initialization can be retried and both reservations occupy real space.
  cut = writes + 250;
  assert(!x1_boot_slot_claim(reserved));
  cut = -1;
  unmount(); mount(false);
  assert(x1_boot_slot_claim(reserved));
  r = x1_boot_slot_probe(true);
  assert(r.state == TrackerSlotState::Owned && r.free + 2 * reserved <= nor.size());
  unchanged = writes;
  assert(x1_boot_slot_claim(reserved) && writes == unchanged);
  auto* store = x1_boot_slot_store();
  auto a = firmware(499000, 37), b = firmware(400000, 48), c = firmware(660000, 19);
  OtaBootSlot (&catalog)[2] = savedCatalog, newSlot{};
  assert(store && store->bootSlotCapacity() == reserved);
#ifndef MOTA_CUSTOM_LFS_SLOTS
  legacyJournal = true;
  assert(!store->beginBootSlotUpload(704513, catalog) && writes == unchanged);
  legacyJournal = false;
#endif
  assert(store->saveBootSlot(a.data(), a.size(), catalog, newSlot));
  catalog[0] = newSlot;
  assert(catalog[0].media == MOTA_SLOT_MEDIA_X1);
  compressedLoader = true;
  for (size_t pos = 4096; pos + 2048 < b.size(); pos += 4096) memset(b.data() + pos, 0x61, 2048);
  for (size_t pos = 4096; pos + 2048 < c.size(); pos += 4096) memset(c.data() + pos, 0x62, 2048);
  if (const char* image = getenv("MESH_X1_SLOT_TEST_FIRMWARE")) {
    FILE* f = fopen(image, "rb"); assert(f);
    c.resize(reserved);
    const auto count = fread(c.data(), 1, c.size(), f);
    assert(count > 4096 && fgetc(f) == EOF && !ferror(f));
    fclose(f);
    c.resize(count);
  }
  uint32_t beforePacked = x1_boot_slot_probe(true).free;
  assert(store->saveBootSlot(b.data(), b.size(), catalog, newSlot));
  catalog[1] = newSlot;
  assert(catalog[1].media == MOTA_SLOT_MEDIA_X1_DEFLATE);
  assert(x1_owned_slots_need_deflate());
  assert(x1_boot_slot_probe(true).free > beforePacked + reserved - b.size());
  compressedLoader = false;
  assert(!x1_boot_slot_store()); // downgraded loader cannot accidentally replace a packed slot
  compressedLoader = true;
  x1_boot_slot_saved(catalog);
  for (int i = 0; i < 2; ++i) assert(store->verifyBootSlot(catalog[i]));
  checkBootView(catalog[0], a); checkBootView(catalog[1], b);
  checkSlotUpload(*store, catalog, c);
  // Failure while creating a replacement preserves both selected files on remount.
  cut = writes + 90;
  assert(!store->saveBootSlot(c.data(), c.size(), catalog, newSlot));
  cut = -1;
  unmount(); mount(false);
  assert(store->verifyBootSlot(catalog[0]) && store->verifyBootSlot(catalog[1]));
  // A malformed chunk length on disk fails full verification before a switch.
  {
    lfs_file_t packed{};
    assert(lfs_file_open(&QSPIFlash.fs, &packed, "/mc_fw_slots/1", LFS_O_RDONLY) == 0);
    uint8_t first;
    assert(lfs_file_read(&QSPIFlash.fs, &packed, &first, 1) == 1);
    const uint32_t address = 4096u * packed.block;
    assert(lfs_file_close(&QSPIFlash.fs, &packed) == 0);
    unmount();
    const uint8_t firstTwo[] = {nor[address], nor[address + 1]};
    nor[address] = nor[address + 1] = 0;
    mount(false);
    assert(!store->verifyBootSlot(catalog[1]) && store->verifyBootSlot(catalog[0]));
    unmount();
    memcpy(nor.data() + address, firstTwo, sizeof(firstTwo));
    mount(false);
  }
  assert(store->saveBootSlot(c.data(), c.size(), catalog, newSlot));
  checkBootView(newSlot, c);
  assert(store->verifyBootSlot(catalog[0]) && store->verifyBootSlot(catalog[1]));
  auto retired = catalog[0];
  catalog[0] = newSlot; x1_boot_slot_saved(catalog);
  assert(!store->bootSlotPresent(retired) && store->verifyBootSlot(catalog[0]) && store->verifyBootSlot(catalog[1]));
  auto wrong = catalog[1]; wrong.sha256[0] ^= 1;
  assert(!store->verifyBootSlot(wrong));
  checkFile("/contacts3", contacts); checkFile("/channels2", channels);
  if (const char* dump = getenv("MESH_X1_SLOT_TEST_DUMP")) {
    FILE* f = fopen(dump, "wb"); assert(f);
    assert(fwrite(nor.data(), 1, nor.size(), f) == nor.size()); fclose(f);
    printf("CTZ media=%u offset=%u head=%u stored=%u size=%u sha256=",
           newSlot.media, newSlot.offset, newSlot.offset & 2047, newSlot.offset >> 11, newSlot.size);
    for (auto byte : newSlot.sha256) printf("%02x", byte);
    puts("");
  }
  // High-entropy bytes cannot benefit from deflate: save them using raw media.
  uint32_t seed = 0x3570a80b;
  for (size_t pos = 8; pos < c.size(); ++pos) {
    seed ^= seed << 13; seed ^= seed >> 17; seed ^= seed << 5;
    c[pos] = uint8_t(seed);
  }
  assert(store->saveBootSlot(c.data(), c.size(), catalog, newSlot));
  assert(newSlot.media == MOTA_SLOT_MEDIA_X1);
  checkBootView(newSlot, c);
  unmount(); mount(true);
  putFile("/contacts3", std::vector<uint8_t>(nor.size() - reserved, 0x42));
  unchanged = writes;
  assert(x1_boot_slot_probe(true).state == TrackerSlotState::NoRoom && !x1_boot_slot_claim(reserved));
  assert(writes == unchanged);
  unmount();
}
