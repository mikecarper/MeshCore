#include "OtaTrackerStage.h"

#ifdef MOTA_TRACKER_STAGE
#include "OtaBlInfo.h"
#include "OtaT1000BookLayout.h"
#include "CompanionNorFlash.h"
#include <Adafruit_LittleFS.h>

namespace mesh { namespace ota { namespace tracker_stage {
namespace {
static_assert(LFS_DISK_VERSION == 0x00010001, "OTAFIX reads only LittleFS v1 CTZ chains");
constexpr uint32_t sector = 4096;
constexpr char path[] = "/.meshcore-update.mota";
#if defined(T1000_E)
constexpr uint32_t start = book_nor::base;
#else
constexpr uint32_t start = 0;
#endif
// Receiver roles own this mount. Full Companion builds retain their normal
// mounted filesystems. Only one transfer may use the file at a time.
nor::Flash io;
lfs_config cfg{};
lfs_t fs{};
lfs_file_t file{};
const void* owner;

bool address(uint32_t block, uint32_t off, uint32_t len, uint32_t& pos) {
  if (block >= cfg.block_count || off >= sector || !len || len > sector - off) return false;
  pos = start + block * sector + off;
  return true;
}
int readBlock(const lfs_config*, lfs_block_t b, lfs_off_t off, void* dst, lfs_size_t n) {
  uint32_t p;
  return address(b, off, n, p) && io.read(p, (uint8_t*)dst, n) ? 0 : LFS_ERR_IO;
}
int writeBlock(const lfs_config*, lfs_block_t b, lfs_off_t off, const void* src, lfs_size_t n) {
  uint32_t p;
  if (!address(b, off, n, p)) return LFS_ERR_IO;
  while (n) {
    const unsigned take = n < 256 ? n : 256;
    if (!io.program(p, (const uint8_t*)src, take)) return LFS_ERR_IO;
    p += take;
    src = (const uint8_t*)src + take;
    n -= take;
  }
  return 0;
}
int eraseBlock(const lfs_config*, lfs_block_t b) {
  uint32_t p;
  return address(b, 0, sector, p) && io.eraseVolume(p) ? 0 : LFS_ERR_IO;
}
int syncBlock(const lfs_config*) { return 0; } // Programs and erases already wait for idle.

bool mountVolume(bool create) {
  if (!io.open()) return false;
  cfg.read = readBlock;
  cfg.prog = writeBlock;
  cfg.erase = eraseBlock;
  cfg.sync = syncBlock;
  cfg.read_size = cfg.prog_size = 256;
  cfg.block_size = sector;
  cfg.lookahead = 128;
#if defined(T1000_E)
  // Use the Reader partition, which stops before all three firmware extents.
  t1000_slots::Layout layout;
  const auto state = t1000_slots::inspect(io, false, &layout);
  const bool owned = state == TrackerSlotState::Owned;
  if (!owned && state != TrackerSlotState::Unchecked) return false;
  book_nor::Region region;
  region.end = layout.start();
  cfg.block_count = (region.end - start) / sector;
  const auto label = book_nor::inspect(io, region);
  if (!owned || label != book_nor::State::Formatted) {
    if (!create || label != book_nor::State::Unmarked) return false;
    book_nor::BlankScan scan;
    scan.start(region, owned);
    while (scan.pending()) scan.step(io);
    if (!book_nor::create(io, scan, region, [] { return lfs_format(&fs, &cfg) == 0; })) return false;
  }
#else
  cfg.block_count = nor::capacity / sector;
  if (lfs_mount(&fs, &cfg) == 0) return true;
  // CustomLFS.begin() formats on a failed mount. Only initialize a chip
  // after positively identifying it and checking every byte for erasure.
  if (!create || t1000_slots::inspect(io, true) != TrackerSlotState::Ready ||
      lfs_format(&fs, &cfg) != 0) return false;
#endif
  return lfs_mount(&fs, &cfg) == 0;
}

bool openFile(const void* who, bool create) {
  if (!who || owner || !supported()) return false;
  if (!mountVolume(create)) {
    io.close();
    return false;
  }
  const int flags = LFS_O_RDWR | (create ? LFS_O_CREAT | LFS_O_TRUNC : 0);
  if (lfs_file_open(&fs, &file, path, flags) == 0) {
    owner = who;
    return true;
  }
  lfs_unmount(&fs);
  io.close();
  return false;
}
bool seek(const void* who, uint32_t pos, uint32_t len) {
  return owner && owner == who && pos <= maxBytes && len <= maxBytes - pos &&
         lfs_file_seek(&fs, &file, pos, LFS_SEEK_SET) == (int32_t)pos;
}
} // namespace

bool supported() {
#ifdef MOTA_SD06_BOARD
  if (mota_s140_storage_available()) return false;
#endif
  if (!ota_bootloader_supports_hybrid(ota_bootloader_ram_caps()) || !ota_bootloader_app_caps().present)
    return false;
  for (uint32_t p = MOTA_NRF52_BL_START; p <= MOTA_NRF52_BL_END - 8; p += 4)
    if (!memcmp((const void*)(uintptr_t)p, MOTA_TRACKER_STAGE_MARKER, 8)) return true;
  return false;
}
bool begin(const void* who) { return openFile(who, true); }
bool reopen(const void* who) { return openFile(who, false); }
void close(const void* who) {
  if (!owner || who != owner) return;
  lfs_file_close(&fs, &file);
  lfs_unmount(&fs);
  io.close();
  owner = nullptr;
}
bool discard(const void* who) {
  if (owner && owner != who) return false;
  if (!owner && !reopen(who)) return false;
  const bool closed = lfs_file_close(&fs, &file) == 0;
  const bool removed = closed && lfs_remove(&fs, path) == 0;
  lfs_unmount(&fs);
  io.close();
  owner = nullptr;
  return removed;
}
bool read(const void* who, uint32_t pos, uint8_t* dst, uint32_t len) {
  return seek(who, pos, len) && lfs_file_read(&fs, &file, dst, len) == (int32_t)len;
}
bool write(const void* who, uint32_t pos, const uint8_t* src, uint32_t len) {
  return seek(who, pos, len) && lfs_file_write(&fs, &file, src, len) == (int32_t)len;
}
bool sync(const void* who) {
  return owner && owner == who && lfs_file_sync(&fs, &file) == 0 && io.identified();
}
bool head(const void* who, uint32_t size, uint32_t& block) {
  uint8_t last;
  if (!sync(who) || !size || file.size != size || !read(who, size - 1, &last, 1) ||
      file.block < 2 || file.block >= cfg.block_count) return false;
  block = file.block;
  return true;
}
} } }
#endif
