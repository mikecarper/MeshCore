#pragma once

// Internal Companion ExtraFS only. Requires LittleFS v1, the filesystem and
// flash locks, a clean cache, and the identity (no retired pages) page map.
#include <littlefs/lfs.h>
#include <littlefs/lfs_util.h>
#include <string.h>

namespace mesh { namespace storage {

// The bootloader needs ten consecutive erased pages. Build a second, ordinary
// LittleFS tree using only whole unused pages. Keep the source readable until
// the new tree has been remounted and every file compared. Only the first
// physical page (both superblocks and the root) needs a recoverable switch.
template<class Flash>
class DfuExtraFs {
  static constexpr uint32_t pages = 25, blocks = 800, pageSize = 4096;
  static constexpr uint32_t all = (1u << pages) - 1, window = 0x3ff;
  static_assert(LFS_DISK_VERSION == 0x00010001 && LFS_VERSION == 0x00010007, "Review LittleFS superblock and allocator");
  static constexpr uint32_t tag = 0x31554644; // DFU1
  // Unused bytes following the first 52-byte LittleFS v1 superblock.
  static constexpr unsigned marker = 64;
  struct Record {
    uint32_t commit, check, inverse;
  };
  uint8_t* root;
  alignas(4) uint8_t buffer[pageSize];
  uint32_t writable = 0, cached = 0, touched = 0;
  uint32_t used[pages] = {};
  lfs_block_t newRoot[2] = {};
  // Preallocate before writing. In v1 lfs_init can otherwise run out of
  // memory partway through allocating its three buffers.
  struct Buffers {
    uint8_t read[128], prog[128], file[128];
    uint32_t lookahead[pages];
    void bind(lfs_config& cfg) {
      cfg.read_buffer = read;
      cfg.prog_buffer = prog;
      cfg.file_buffer = file;
      cfg.lookahead_buffer = lookahead;
    }
  } source, target;

  static uint32_t checksum(const uint8_t* image, unsigned spare) {
    // Bind the pending root to this exact set of data pages. A stale
    // descriptor from an old volume cannot replace the current root.
    uint32_t crc = ~spare;
    lfs_crc(&crc, image, marker);
    lfs_crc(&crc, image + marker + sizeof(Record), pageSize - marker - sizeof(Record));
    for (unsigned p = 1; p < pages; ++p)
      if (p != spare) lfs_crc(&crc, Flash::read(p), pageSize);
    return crc;
  }

  static int visit(void* ctx, lfs_block_t b) {
    auto& self = *static_cast<DfuExtraFs*>(ctx);
    if (b >= blocks) return LFS_ERR_CORRUPT;
    const uint32_t bit = 1u << (b % 32);
    if (self.used[b/32] & bit) return LFS_ERR_CORRUPT;
    self.used[b/32] |= bit;
    return 0;
  }

  bool flush() {
    if (cached && !Flash::write(cached, buffer)) return false;
    cached = 0;
    return true;
  }

  // Both filesystems use the same logical addresses. The source is always
  // read-only. The shadow root lives in RAM until the final switch.
  static int read(const lfs_config* c, lfs_block_t b, lfs_off_t off, void* out, lfs_size_t len) {
    if (b >= blocks || off > 128 || len > 128 - off) return LFS_ERR_CORRUPT;
    auto& self = *static_cast<DfuExtraFs*>(c->context);
    const unsigned p = b / 32;
    const uint8_t* src = Flash::read(p);
    if (!c->prog) self.touched |= 1u << p;
    else if (!p) src = self.root;
    else if (p == self.cached) src = self.buffer;
    memcpy(out, src + (b % 32) * 128 + off, len);
    return 0;
  }

  static int program(const lfs_config* c, lfs_block_t b, lfs_off_t off,
                     const void* data, lfs_size_t len) {
    auto& self = *static_cast<DfuExtraFs*>(c->context);
    const unsigned p = b / 32;
    if (b >= blocks || off || len != 128) return LFS_ERR_IO;
    if (p) {
      // The allocator hint is an optimization, never authorization to write.
      if (!(self.writable & (1u << p))) return LFS_ERR_NOSPC;
      if (p != self.cached) {
        if (!self.flush()) return LFS_ERR_IO;
        memcpy(self.buffer, Flash::read(p), pageSize);
        self.cached = p;
      }
    }
    uint8_t* dest = (p ? self.buffer : self.root) + (b % 32) * 128;
    if (data) memcpy(dest, data, 128);
    else memset(dest, 0xff, 128);
    return 0;
  }

  // Walk the flat Companion store. A dry run counts how many file blocks
  // would have to move for each possible slot. Unaffected immutable chains
  // can be shared by the two trees until the switch.
  bool files(lfs_t& src, lfs_t* dst, uint32_t slot, uint16_t* cost) {
    lfs_dir_t dir;
    if (lfs_dir_open(&src, &dir, "/")) return false;
    lfs_info info;
    int next;
    while ((next = lfs_dir_read(&src, &dir, &info)) > 0) {
      if (!strcmp(info.name, ".") || !strcmp(info.name, "..")) continue;
      if (info.type != LFS_TYPE_REG || info.size > 15 * pageSize ||
          !info.name[0] || strchr(info.name, '/')) break;
      lfs_file_t in, out;
      if (lfs_file_open(&src, &in, info.name, LFS_O_RDONLY)) break;
      uint8_t data[128], other[128];
      bool ok = in.size == info.size;
      touched = 0;
      // The read callback records every physical page in this file's CTZ
      // chain. Verification below reads both versions in lockstep instead.
      while (ok && (cost || slot) && in.pos < in.size)
        ok = lfs_file_read(&src, &in, data, sizeof(data)) > 0;
      if (ok && cost) {
        // v1 CTZ blocks carry about 120 bytes after skip pointers.
        for (unsigned i = 1; i <= 15; ++i)
          if (touched & ((window << i) | 1u)) cost[i] += (info.size + 119) / 120;
      } else if (ok) {
        const int mode = slot ? (LFS_O_WRONLY | LFS_O_CREAT | LFS_O_EXCL) : LFS_O_RDONLY;
        ok = lfs_file_open(dst, &out, info.name, mode) == 0;
        if (ok) {
          if (slot && !(touched & (slot | 1u))) {
            out.head = in.head;
            out.size = in.size;
            out.flags |= LFS_F_DIRTY;
          } else {
            ok = (slot || out.size == in.size) && !lfs_file_rewind(&src, &in);
            while (ok && in.pos < in.size) {
              int n = lfs_file_read(&src, &in, data, sizeof(data));
              ok = n > 0 && (slot ? lfs_file_write(dst, &out, data, n) == n :
                    lfs_file_read(dst, &out, other, n) == n && !memcmp(data, other, n));
            }
          }
          if (lfs_file_close(dst, &out)) ok = false;
        }
      }
      if (lfs_file_close(&src, &in) || !ok) break;
    }
    lfs_dir_close(&src, &dir);
    return next == 0;
  }

  bool build(lfs_t& src, lfs_config cfg, uint32_t live, unsigned& spare, uint32_t& slot) {
    uint16_t cost[16] = {};
    if (!files(src, nullptr, 0, cost)) return false;
    int best = -1;
    for (unsigned i = 1; i <= 15; ++i) {
      uint32_t band = window << i;
      uint32_t free = all & ~live;
      uint32_t journal = free & band;
      if (!journal) journal = free;
      if (!journal) continue;
      unsigned p = __builtin_ctz(journal);
      uint32_t dest = free & ~(band | (1u << p));
      int margin = 28 + 32 * __builtin_popcount(dest) - cost[i];
      if (margin > best) {
        best = margin;
        writable = dest;
        spare = p;
        slot = band;
      }
    }
    if (best < 0) return false;

    target.bind(cfg);
    cfg.prog = program;
    cfg.erase = [](const lfs_config* c, lfs_block_t b) { return program(c, b, 0, nullptr, 128); };
    cfg.sync = [](const lfs_config*) { return 0; }; // private cache, flushed before verify
    cfg.lookahead = blocks;
    memset(root, 0xff, pageSize);
    lfs_t dst = {};
    if (lfs_format(&dst, &cfg) || lfs_mount(&dst, &cfg)) return false;
    // Seed a single full-volume lookahead. 0..3 are the new superblocks and
    // root pair. Block all old pages even if an individual block looks blank.
    for (unsigned p = 0; p < pages; ++p)
      dst.free.buffer[p] = p == 0 ? 15u : (writable & (1u << p)) ? 0u : ~0u;
    dst.free.size = blocks;
    bool ok = files(src, &dst, slot, nullptr);
    lfs_unmount(&dst);
    if (!ok || !flush() || lfs_mount(&dst, &cfg)) return false;
    memset(used, 0, sizeof(used));
    memcpy(newRoot, dst.root, sizeof(newRoot));
    ok = !lfs_traverse(&dst, visit, this) && files(src, &dst, 0, nullptr);
    lfs_unmount(&dst);
    for (unsigned p = 1; p < pages; ++p)
      if (used[p] && ((slot | (1u << spare)) & (1u << p))) return false;
    return ok;
  }

public:
  explicit DfuExtraFs(uint8_t* first) : root(first) {}

  static bool finish(uint8_t* first, unsigned p) {
    const uint8_t* saved = Flash::read(p);
    Record record;
    memcpy(&record, saved + marker, sizeof(record));
    if (record.commit != tag || record.inverse != ~tag ||
        record.check != checksum(saved, p)) return false;
    memcpy(first, saved, pageSize);
    memset(first + marker, 0xff, sizeof(record));
    if (memcmp(first, Flash::read(0), pageSize) && !Flash::write(0, first)) return false;
    if (!Flash::word(p, marker, 0)) return false;
    return Flash::erase(p);
  }

  // Runs under the flash lock before mounting. The commit word is programmed
  // last, after readback. Keep it until page zero is completely verified.
  static bool recover(uint8_t* first) {
    for (unsigned p = 1; p < pages; ++p) {
      const uint8_t* saved = Flash::read(p);
      Record record;
      memcpy(&record, saved + marker, sizeof(record));
      if (record.commit == tag && record.inverse == ~tag &&
          !memcmp(saved + 40, "littlefs", 8)) return finish(first, p);
    }
    return true;
  }

  // False means the pending switch must be recovered before entering DFU.
  // Insufficient room or an unsupported layout is an ordinary no-op.
  bool compact(lfs_t& mounted, uint32_t live) {
    if (!(live & 1) || live == all) return true;
    for (unsigned i = 1; i <= 15; ++i) if (!(live & (window << i))) return true;
    lfs_config cfg = {};
    source.bind(cfg);
    cfg.context = this;
    cfg.read = read;
    cfg.read_size = cfg.prog_size = cfg.block_size = 128;
    cfg.block_count = blocks;
    cfg.lookahead = 128;
    lfs_t src = {};
    if (lfs_mount(&src, &cfg)) return true;
    uint32_t slot = 0;
    unsigned spare = 0;
    bool ok = !lfs_traverse(&src, visit, this);
    unsigned count = 0;
    for (unsigned p = 0; p < pages; ++p) {
      if (bool(used[p]) != bool(live & (1u << p))) ok = false;
      count += __builtin_popcount(used[p]);
    }
    ok = ok && count <= 15 * 32 && build(src, cfg, live, spare, slot);
    lfs_unmount(&src);
    if (!ok) return true;
    // Require the v1 superblock and its erased padding before borrowing it.
    if (memcmp(root + 40, "littlefs", 8)) return true;
    for (unsigned i = 0; i < sizeof(Record); ++i)
      if (root[marker + i] != 0xff) return true;
    const Record record = {~0u, checksum(root, spare), ~tag};
    memcpy(root + marker, &record, sizeof(record));
    if (!Flash::write(spare, root)) return true;
    if (!Flash::word(spare, marker, tag) || !finish(root, spare)) return false;
    // No live handles. Invalidate the mounted instance's old read cache and
    // allocation lookahead before any subsequent LittleFS operation.
    memcpy(mounted.root, newRoot, sizeof(newRoot));
    mounted.rcache.block = ~0u;
    mounted.free.off = mounted.free.size = mounted.free.i = 0;
    mounted.free.ack = blocks;
    mounted.deorphaned = false;
    for (unsigned p = 1; p < pages; ++p)
      if ((slot & (1u << p)) && !Flash::erase(p)) break;
    return true;
  }
};

}} // namespace mesh::storage
