#ifdef MOTA_X1_LFS_SLOTS
#include "OtaStoreX1Slots.h"
#ifdef MESHCORE_WHOLE_BANKS
#include "whole_bank.h"
#include <stdio.h>
#endif
#include "OtaStore.h"
#include "OtaExternalSlot.h"
#include "OtaDualBoot.h"
#include "OtaSlotDeflate.h"
#include <CustomLFS_QSPIFlash.h>
#include <stdlib.h>

namespace mesh { namespace ota {
namespace {
// CustomLFS 0.2.3 uses the Adafruit LittleFS v1 CTZ layout, starting at NOR byte zero.
static_assert(LFS_DISK_VERSION == 0x00010001, "review X1 slot mapping for this LittleFS version");
constexpr uint32_t page = 4096;
#ifdef MOTA_CUSTOM_LFS_SLOTS
uint32_t blocks;
#else
constexpr uint32_t blocks = 2048;
#endif
constexpr char dir[] = "/mc_fw_slots";
constexpr char init[] = "/mc_fw_slots/claim";
constexpr char ready[] = "/mc_fw_slots/ready";
const char* const files[] = {"/mc_fw_slots/0", "/mc_fw_slots/1", "/mc_fw_slots/2"};
constexpr uint32_t signature[2] = {0x434D3158, 0x31305346}; // X1MCFS01
struct Claim { uint32_t tag[2], size, complement; };
bool mounted;
#ifdef MOTA_BOOT_SLOT_UPLOAD_SUPPORTED
uint32_t mountGeneration;
#endif

struct FsLock {
  FsLock() { QSPIFlash._lockFS(); }
  ~FsLock() { QSPIFlash._unlockFS(); }
};
uint32_t maxSlot() {
  const uint32_t ceiling = mota_nrf52_layout_stage_ceiling(), base = mota_nrf52_app_base();
  return ceiling > base + page ? ceiling - base - page : 0;
}
bool usable() {
  if (!mounted || !QSPIFlash.isReady()) return false;
#ifdef MOTA_CUSTOM_LFS_SLOTS
  const uint32_t bytes = QSPIFlash.getFlashSize();
  if (bytes != 0x200000 && bytes != 0x400000 && bytes != 0x800000) return false;
  blocks = bytes / page;
#else
  if (strcmp(QSPIFlash.getChipName(), "GD25Q64C") != 0) return false;
#endif
  const auto cfg = QSPIFlash._getFS()->cfg;
  return cfg && QSPIFlash.getFlashSize() == page * blocks && cfg->block_size == page && cfg->block_count == blocks;
}
int readClaim(lfs_t* fs, const char* path, Claim& c) {
  lfs_file_t f{};
  int rc = lfs_file_open(fs, &f, path, LFS_O_RDONLY);
  if (rc) return rc;
  bool ok = f.size == sizeof(c) && lfs_file_read(fs, &f, &c, sizeof(c)) == sizeof(c);
  if (lfs_file_close(fs, &f)) return LFS_ERR_IO;
  return ok && !memcmp(c.tag, signature, sizeof(signature)) && c.size > 0 && c.size <= maxSlot() &&
         c.complement == ~c.size ? 0 : LFS_ERR_CORRUPT;
}
// Never adopt a populated directory without our claim record. An empty directory
// or an empty initial record can be left behind by interrupted first setup.
bool emptyClaimDirectory(lfs_t* fs) {
  lfs_dir_t d{};
  if (lfs_dir_open(fs, &d, dir) != 0) return false;
  lfs_info entry{};
  int rc;
  while ((rc = lfs_dir_read(fs, &d, &entry)) > 0) {
    if (!strcmp(entry.name, ".") || !strcmp(entry.name, "..") ||
        (!strcmp(entry.name, "claim") && entry.type == LFS_TYPE_REG && !entry.size)) continue;
    break;
  }
  int closed = lfs_dir_close(fs, &d);
  return rc == 0 && closed == 0;
}
bool startClaim(lfs_t* fs, uint32_t size) {
  int rc = lfs_mkdir(fs, dir);
  if (rc && (rc != LFS_ERR_EXIST || !emptyClaimDirectory(fs))) return false;
  Claim c{{signature[0], signature[1]}, size, ~size};
  lfs_file_t f{};
  if (lfs_file_open(fs, &f, init, LFS_O_WRONLY | LFS_O_CREAT)) return false;
  bool ok = lfs_file_write(fs, &f, &c, sizeof(c)) == sizeof(c);
  return lfs_file_close(fs, &f) == 0 && ok;
}
int countBlock(void* used, lfs_block_t b) {
  uint32_t& count = *static_cast<uint32_t*>(used);
  if (b >= blocks || count >= blocks) return LFS_ERR_CORRUPT;
  ++count;
  if (NRF_WDT->RUNSTATUS) mesh::nrf52_reload_watchdog();
  return 0;
}
uint32_t fileBlocks(uint32_t size) {
  // Upper bound on CTZ pointer overhead for a file on this 2048-block volume.
  constexpr uint32_t payload = page - 12 * sizeof(uint32_t);
  return (size + payload - 1) / payload;
}
bool fillFile(lfs_t* fs, const char* path, const uint8_t* image, uint32_t size, uint32_t reserved) {
  lfs_file_t f{};
  if (lfs_file_open(fs, &f, path, LFS_O_WRONLY | LFS_O_CREAT | LFS_O_TRUNC)) return false;
  static const uint8_t zeros[256] = {};
  // The caller proved this file is unpublished. Commit the truncation before
  // filling it, so even a nearly full disk can reuse the reserved blocks.
  bool ok = lfs_file_sync(fs, &f) == 0;
  for (uint32_t pos = 0; pos < reserved && ok;) {
    uint32_t n = pos < size ? size - pos : reserved - pos;
    if (n > sizeof(zeros)) n = sizeof(zeros);
    ok = lfs_file_write(fs, &f, pos < size ? image + pos : zeros, n) == int32_t(n);
    pos += n;
    if (NRF_WDT->RUNSTATUS) mesh::nrf52_reload_watchdog();
  }
  return lfs_file_close(fs, &f) == 0 && ok;
}
TrackerSlotReport inspect(lfs_t* fs, bool scan) {
  TrackerSlotReport r{TrackerSlotState::Unavailable, page * blocks, 0, maxSlot()};
  Claim c{};
  int published = readClaim(fs, ready, c);
  if (!published) { r.state = TrackerSlotState::Owned; r.slotBytes = c.size; }
  else if (published != LFS_ERR_NOENT) { r.state = TrackerSlotState::Occupied; return r; }
  else if (!scan) { r.state = TrackerSlotState::Unchecked; return r; }
  if (!scan) return r;
  uint32_t used = 0;
  if (lfs_traverse(fs, countBlock, &used)) { r.state = TrackerSlotState::Unavailable; return r; }
  r.free = (blocks - used) * page;
  if (!published) return r;
  int pending = readClaim(fs, init, c);
  if (!pending) r.slotBytes = c.size;
  else {
    lfs_info info{};
    int rc = lfs_stat(fs, dir, &info);
    if (rc != LFS_ERR_NOENT && (rc || !emptyClaimDirectory(fs))) { r.state = TrackerSlotState::Occupied; return r; }
  }
  uint32_t required = 8; // Allow directory metadata, file commits and room to maintain radio data.
  for (unsigned i = 0; i < 2; ++i) {
    lfs_info f{};
    int rc = pending == 0 ? lfs_stat(fs, files[i], &f) : LFS_ERR_NOENT;
    if (rc == LFS_ERR_NOENT) required += fileBlocks(r.slotBytes);
    else if (!rc && f.type == LFS_TYPE_REG && f.size < r.slotBytes) {
      const uint32_t reclaimable = (f.size + page - 1) / page;
      required += fileBlocks(r.slotBytes) - reclaimable;
    }
    else if (!rc && f.size > r.slotBytes) { r.state = TrackerSlotState::Occupied; return r; }
    else if (rc || f.type != LFS_TYPE_REG) { r.state = TrackerSlotState::Occupied; return r; }
  }
  r.state = required <= blocks - used ? TrackerSlotState::Ready : TrackerSlotState::NoRoom;
  return r;
}
// A file is padded to its reserved length. LittleFS's CTZ pointers run backwards.
// The block containing its final firmware byte is therefore the CTZ head of the
// unpadded image, regardless of fragmentation or any trailing reservation bytes.
bool headAt(lfs_t* fs, lfs_file_t& f, uint32_t size, uint32_t& head) {
  uint8_t byte;
  if (!size || size > f.size || lfs_file_seek(fs, &f, size - 1, LFS_SEEK_SET) != int32_t(size - 1) ||
      lfs_file_read(fs, &f, &byte, 1) != 1 || f.block < 2 || f.block >= blocks) return false;
  head = f.block;
  return true;
}
bool descriptor(const OtaBootSlot& slot) {
  if (slot.size < 8 || slot.size > maxSlot()) return false;
  if (slot.media == MOTA_SLOT_MEDIA_X1) return slot.offset >= 2 && slot.offset < blocks;
  const uint32_t stored = slot.offset >> 11;
  return slot.media == MOTA_SLOT_MEDIA_X1_DEFLATE && (slot.offset & 0x7ffu) >= 2 &&
         (slot.offset & 0x7ffu) < blocks &&
         stored >= 3 && stored < slot.size;
}
// Map each catalog entry to its privately owned file. Any unreadable file is
// ambiguous, so callers must leave all three files untouched on error.
bool mapFiles(lfs_t* fs, const OtaBootSlot slots[2], int indices[2]) {
  indices[0] = indices[1] = -1;
  for (int i = 0; i < 3; ++i) {
    lfs_file_t f{};
    int rc = lfs_file_open(fs, &f, files[i], LFS_O_RDONLY);
    if (rc == LFS_ERR_NOENT) continue;
    if (rc) return false;
    bool ok = true;
    for (int j = 0; j < 2 && ok; ++j) {
      if (!slots[j].size) continue;
      if (!descriptor(slots[j])) { ok = false; break; }
      const bool compressed = slots[j].media == MOTA_SLOT_MEDIA_X1_DEFLATE;
      const uint32_t bytes = compressed ? slots[j].offset >> 11 : slots[j].size;
      if (bytes > f.size || (compressed && bytes != f.size)) continue;
      uint32_t head = 0;
      ok = headAt(fs, f, bytes, head);
      if (ok && head == (slots[j].offset & 0x7ffu)) {
        if (indices[j] >= 0) ok = false;
        else indices[j] = i;
      }
    }
    if (lfs_file_close(fs, &f) || !ok) return false;
  }
  return true;
}
struct BlockBuffer {
  explicit BlockBuffer(size_t bytes) : data(static_cast<uint8_t*>(malloc(bytes))) {}
  ~BlockBuffer() { free(data); }
  uint8_t* data;
};
enum class PackedWrite { Written, UseRaw, Failed };
PackedWrite writePacked(lfs_t* fs, int i, const uint8_t* image, uint32_t size) {
  BlockBuffer scratch(MOTA_SLOT_BLOCK_BYTES);
  if (!scratch.data) return PackedWrite::UseRaw;
  lfs_file_t f{};
  if (lfs_file_open(fs, &f, files[i], LFS_O_WRONLY | LFS_O_CREAT | LFS_O_TRUNC)) return PackedWrite::Failed;
  bool ok = lfs_file_sync(fs, &f) == 0;
  uint32_t total = 0;
  for (uint32_t pos = 0; ok && pos < size;) {
    uint16_t plain = uint16_t(size - pos < MOTA_SLOT_BLOCK_BYTES ? size - pos : MOTA_SLOT_BLOCK_BYTES);
    uint16_t header = encode_slot_block(image + pos, plain, scratch.data);
    uint16_t n = header & 0x7fff;
    const uint8_t le[] = {uint8_t(header), uint8_t(header >> 8)};
    if (!n || n > plain) { ok = false; break; }
    total += 2u + n;
    if (total >= size) break;
    ok = lfs_file_write(fs, &f, le, 2) == 2 && lfs_file_write(fs, &f, scratch.data, n) == n;
    pos += plain;
    if (NRF_WDT->RUNSTATUS) mesh::nrf52_reload_watchdog();
  }
  if (lfs_file_close(fs, &f) || !ok) return PackedWrite::Failed;
  return total < size ? PackedWrite::Written : PackedWrite::UseRaw;
}
bool verifyPacked(lfs_t* fs, lfs_file_t& f, uint32_t size, const uint8_t* image, uint8_t digest[32]) {
  if (f.size >= size) return false;
  BlockBuffer scratch(2 * MOTA_SLOT_BLOCK_BYTES);
  if (!scratch.data) return false;
  auto plain = scratch.data + MOTA_SLOT_BLOCK_BYTES;
  SHA256 sha;
  for (uint32_t pos = 0; pos < size;) {
    uint8_t le[2];
    if (lfs_file_read(fs, &f, le, 2) != 2) return false;
    const uint16_t header = le[0] | (uint16_t(le[1]) << 8);
    const uint16_t n = header & 0x7fff;
    const uint16_t expected = uint16_t(size - pos < MOTA_SLOT_BLOCK_BYTES ? size - pos : MOTA_SLOT_BLOCK_BYTES);
    if (!n || n > expected || lfs_file_read(fs, &f, scratch.data, n) != n ||
        !decode_slot_block(header, scratch.data, expected, plain) ||
        (image && memcmp(plain, image + pos, expected))) return false;
    sha.update(plain, expected);
    pos += expected;
    if (NRF_WDT->RUNSTATUS) mesh::nrf52_reload_watchdog();
  }
  if (f.pos != f.size) return false;
  sha.finalize(digest, 32);
  return true;
}
bool readImage(lfs_t* fs, int i, bool compressed, uint32_t size, const uint8_t* image, OtaBootSlot& out) {
  lfs_file_t f{};
  if (lfs_file_open(fs, &f, files[i], LFS_O_RDONLY)) return false;
  uint32_t head = 0;
  bool ok = compressed ? verifyPacked(fs, f, size, image, out.sha256) :
      size >= 8 && size <= f.size && hash_boot_slot(size, [&](uint32_t, uint8_t* b, uint32_t n) {
    return lfs_file_read(fs, &f, b, n) == int32_t(n);
  }, image, out.sha256);
  const uint32_t stored = compressed ? f.size : size;
  ok = ok && headAt(fs, f, stored, head);
  if (lfs_file_close(fs, &f) || !ok) return false;
  out.media = compressed ? MOTA_SLOT_MEDIA_X1_DEFLATE : MOTA_SLOT_MEDIA_X1;
  out.offset = compressed ? ((stored << 11) | head) : head;
  out.size = size;
  return true;
}
#ifdef MOTA_BOOT_SLOT_UPLOAD_SUPPORTED
class X1Upload final : public OtaSlotUpload {
  lfs_file_t file{};
  int index = -1;
  bool opened = false;
  bool& busy;
  const uint32_t generation = mountGeneration;
  ExternalSlotEncoder encoder;
  bool writeChunk(uint32_t pos, const uint8_t* data, uint32_t len) override {
    if (generation != mountGeneration || !usable()) return false;
    FsLock lock;
    return encoder.append(data, len, pos + len == size, [&](uint32_t, const uint8_t* b, uint32_t n) {
      return lfs_file_write(QSPIFlash._getFS(), &file, b, n) == int32_t(n);
    });
  }
  bool seal(OtaBootSlot& out) override {
    if (generation != mountGeneration || !usable()) return false;
    FsLock lock;
    auto fs = QSPIFlash._getFS();
    opened = false;
    const bool compressed = encoder.framed();
    return lfs_file_close(fs, &file) == 0 && encoder.finish(size) &&
           readImage(fs, index, compressed, size, nullptr, out);
  }
public:
  X1Upload(uint32_t size, bool& flag) : OtaSlotUpload(size), busy(flag) { busy = true; }
  ~X1Upload() override {
    if (opened && mounted && generation == mountGeneration) {
      FsLock lock;
      lfs_file_close(QSPIFlash._getFS(), &file);
    }
    busy = false;
  }
  bool open(const OtaBootSlot slots[2]) {
#ifndef MOTA_CUSTOM_LFS_SLOTS
    if (ota_x1_legacy_journal() && size > MOTA_NRF52_STAGE_CEILING_LEGACY - page - mota_nrf52_app_base())
      return false;
#endif
    if (!usable() || !slots || size < 8 ||
        !encoder.prepare(size, nullptr, size, ota_x1_slot_deflate_supported())) return false;
    FsLock lock;
    auto fs = QSPIFlash._getFS();
    Claim c{};
    int indices[2];
    if (readClaim(fs, ready, c) || size > c.size || !mapFiles(fs, slots, indices) ||
        (slots[0].size && indices[0] < 0) || (slots[1].size && indices[1] < 0) ||
        (indices[0] >= 0 && indices[0] == indices[1])) return false;
    for (index = 0; index == indices[0] || index == indices[1]; ++index) {}
    opened = lfs_file_open(fs, &file, files[index], LFS_O_WRONLY | LFS_O_CREAT | LFS_O_TRUNC) == 0;
    // Forget only the unpublished scratch file before streaming. Otherwise
    // LittleFS keeps its old blocks pinned for the entire retry.
    return opened && lfs_file_sync(fs, &file) == 0;
  }
};
#endif
class X1Slots final : public OtaStore {
#ifdef MOTA_BOOT_SLOT_UPLOAD_SUPPORTED
  bool uploading = false;
#else
  static constexpr bool uploading = false;
#endif
public:
  // This volume is exclusively a mounted filesystem, never a raw OTA staging area.
  bool begin(uint32_t) override { return false; }
  bool write(uint32_t, const uint8_t*, uint32_t) override { return false; }
  bool read(uint32_t, uint8_t*, uint32_t) const override { return false; }
  void clear() override {}
  uint32_t capacity() const override { return 0; }
  uint32_t staged_size() const override { return 0; }
  uint32_t bootSlotCapacity() override {
    auto r = x1_boot_slot_probe(false);
    return r.state == TrackerSlotState::Owned ? r.slotBytes : 0;
  }
  bool bootSlotPresent(const OtaBootSlot& slot) override { return check(slot, false); }
  bool verifyBootSlot(const OtaBootSlot& slot) override { return check(slot, true); }
#ifdef MOTA_BOOT_SLOT_UPLOAD_SUPPORTED
  bool supportsBootSlotUpload() const override { return true; }
  OtaSlotUpload* beginBootSlotUpload(uint32_t size, const OtaBootSlot slots[2]) override {
    if (uploading) return nullptr;
    auto* writer = new (std::nothrow) X1Upload(size, uploading);
    if (writer && writer->open(slots)) return writer;
    delete writer;
    return nullptr;
  }
#endif
  bool saveBootSlot(const uint8_t* image, uint32_t size, const OtaBootSlot slots[2], OtaBootSlot& out) override {
    if (uploading || !usable() || !image || !slots || size < 8 || !boot_slot_vectors(image, size)) return false;
    FsLock lock;
    auto fs = QSPIFlash._getFS();
    Claim c{};
    int indices[2];
    if (readClaim(fs, ready, c) || size > c.size || !mapFiles(fs, slots, indices) ||
        (slots[0].size && indices[0] < 0) || (slots[1].size && indices[1] < 0) ||
        (indices[0] >= 0 && indices[0] == indices[1])) return false;
    for (int i = 0; i < 3; ++i) {
      if (i == indices[0] || i == indices[1]) continue;
      const PackedWrite packed = ota_x1_slot_deflate_supported() ? writePacked(fs, i, image, size) : PackedWrite::UseRaw;
      if (packed == PackedWrite::Failed ||
          (packed == PackedWrite::UseRaw && !fillFile(fs, files[i], image, size, c.size))) return false;
      return readImage(fs, i, packed == PackedWrite::Written, size, image, out);
    }
    return false;
  }
private:
  bool check(const OtaBootSlot& slot, bool verify) {
    if (!usable() || !descriptor(slot)) return false;
    FsLock lock;
    auto fs = QSPIFlash._getFS();
    Claim c{};
    OtaBootSlot pair[2] = {slot, {}}, actual{};
    int indices[2];
    if (readClaim(fs, ready, c) || slot.size > c.size || !mapFiles(fs, pair, indices) || indices[0] < 0) return false;
    return !verify || (readImage(fs, indices[0], slot.media == MOTA_SLOT_MEDIA_X1_DEFLATE, slot.size, nullptr, actual) &&
                       !memcmp(actual.sha256, slot.sha256, sizeof(slot.sha256)));
  }
};
}
void x1_boot_slot_filesystem_mounted(bool ok) {
#ifdef MOTA_BOOT_SLOT_UPLOAD_SUPPORTED
  ++mountGeneration;
#endif
  mounted = ok;
}
TrackerSlotReport x1_boot_slot_probe(bool scan) {
  if (!usable()) return {TrackerSlotState::Unavailable, 0, 0, 0};
  FsLock lock;
  return inspect(QSPIFlash._getFS(), scan);
}
bool x1_boot_slot_claim(uint32_t slotBytes) {
  if (!usable() || !slotBytes || slotBytes != maxSlot()) return false;
  FsLock lock;
  auto fs = QSPIFlash._getFS();
  auto r = inspect(fs, true);
  if (r.state == TrackerSlotState::Owned) return r.slotBytes == slotBytes;
  if (r.state != TrackerSlotState::Ready || r.slotBytes != slotBytes) return false;
  Claim c{};
  if (readClaim(fs, init, c) && !startClaim(fs, slotBytes)) return false;
  if (readClaim(fs, init, c) || c.size != slotBytes) return false;
  for (unsigned i = 0; i < 2; ++i) {
    lfs_info f{};
    int rc = lfs_stat(fs, files[i], &f);
    if (!rc && f.type == LFS_TYPE_REG && f.size == slotBytes) continue;
    if ((rc && rc != LFS_ERR_NOENT) || (!rc && f.type != LFS_TYPE_REG) ||
        !fillFile(fs, files[i], nullptr, 0, slotBytes)) return false;
  }
  return lfs_rename(fs, init, ready) == 0;
}
OtaStore* x1_boot_slot_store() {
  static X1Slots store;
  if (!usable()) return nullptr;
  if (!ota_x1_slot_deflate_supported()) {
    OtaBootSlot slots[2];
    if (!ota_read_boot_slots(slots) || slots[0].media == MOTA_SLOT_MEDIA_X1_DEFLATE ||
        slots[1].media == MOTA_SLOT_MEDIA_X1_DEFLATE) return nullptr;
  }
  return &store;
}
bool x1_owned_slots_need_deflate() {
  OtaBootSlot slots[2];
  return ota_read_boot_slots(slots) && (slots[0].media == MOTA_SLOT_MEDIA_X1_DEFLATE ||
                                        slots[1].media == MOTA_SLOT_MEDIA_X1_DEFLATE);
}
void x1_boot_slot_saved(const OtaBootSlot slots[2]) {
  if (!usable() || !slots || !slots[0].size || !slots[1].size) return;
  FsLock lock;
  auto fs = QSPIFlash._getFS();
  Claim c{};
  int indices[2];
  if (readClaim(fs, ready, c) || !mapFiles(fs, slots, indices) ||
      indices[0] < 0 || indices[1] < 0 || indices[0] == indices[1]) return;
  for (int i = 0; i < 3; ++i)
    if (i != indices[0] && i != indices[1]) lfs_remove(fs, files[i]);
}
#ifdef MESHCORE_WHOLE_BANKS
// Each file is exactly one CTZ data block, so it has no predecessor
// pointers. Never rewrite, truncate or unlink an existing reservation.
bool bank_lfs_block(unsigned index, const wb_block& block, uint32_t& sector) {
  if (!usable()) return false;
  FsLock lock;
  auto fs = QSPIFlash._getFS();
  if (index == 1) {
    uint32_t used = 0;
    if (lfs_traverse(fs, countBlock, &used) || used + WB_BLOCKS * 2 + 16 > blocks ||
        lfs_mkdir(fs, "/mc_fw_slots")) return false;
  }
  char path[24];
  snprintf(path, sizeof path, "/mc_fw_slots/%03u", index);
  lfs_file_t f{};
  if (lfs_file_open(fs, &f, path, LFS_O_CREAT | LFS_O_EXCL | LFS_O_RDWR)) return false;
  uint32_t head;
  bool ok = lfs_file_write(fs, &f, &block, page) == page && !lfs_file_sync(fs, &f) &&
            headAt(fs, f, page, head);
  if (lfs_file_close(fs, &f) || !ok) return false;
  sector = head * 8;
  return true;
}
#endif
} }
#endif
