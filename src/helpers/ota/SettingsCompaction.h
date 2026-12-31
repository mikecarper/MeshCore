#pragma once
#include <SHA256.h>
#include <stdint.h>
#include <string.h>

extern "C" void lfs_crc(uint32_t*, const void*, size_t);

// LittleFS v1 on Adafruit nRF52840. The caller supplies an idle, locked
// filesystem, the hybrid RAM arena, and a verified physical page writer.
namespace mesh { namespace ota { namespace compact {

constexpr unsigned PAGE = 4096, PAGES = 7, BLOCK = 128, SIZE = PAGE * PAGES;
constexpr unsigned TAG = 64; // after the v1 superblock, optional USB entry and CRC
constexpr uint8_t MAGIC[8] = {'M','C','D','E','F','R','0','1'};
constexpr unsigned DIGEST = TAG + 12;
constexpr unsigned READY = DIGEST + 32; // one-way word only on the recovery copy

struct Image {
  uint8_t data[PAGES][PAGE];
  uint8_t allowed;
  lfs_dir_t dirs[10];
  lfs_info entry;
  char path[256];
  uint8_t a[BLOCK], b[BLOCK], rd[BLOCK], wr[BLOCK];
  uint32_t lookahead[PAGES];

  static bool valid(const lfs_config* c, unsigned block, unsigned off, unsigned n) {
    return block < SIZE / BLOCK && off <= BLOCK && n <= BLOCK - off &&
           (static_cast<Image*>(c->context)->allowed & (1u << (block / 32)));
  }
  static uint8_t* blockAt(const lfs_config* c, unsigned block, unsigned off) {
    return static_cast<Image*>(c->context)->data[block / 32] + (block % 32) * BLOCK + off;
  }
  static int read(const lfs_config* c, lfs_block_t block, lfs_off_t off, void* p, lfs_size_t n) {
    if (!valid(c, block, off, n)) return LFS_ERR_IO;
    memcpy(p, blockAt(c, block, off), n);
    return 0;
  }
  static int prog(const lfs_config* c, lfs_block_t block, lfs_off_t off, const void* p, lfs_size_t n) {
    if (!valid(c, block, off, n)) return LFS_ERR_IO;
    memcpy(blockAt(c, block, off), p, n);
    return 0;
  }
  static int erase(const lfs_config* c, lfs_block_t block) {
    if (!valid(c, block, 0, BLOCK)) return LFS_ERR_IO;
    memset(blockAt(c, block, 0), 255, BLOCK);
    return 0;
  }
  static int sync(const lfs_config*) { return 0; }

  bool file(lfs_t* src, lfs_t* dst, bool check) {
    lfs_file_t in{}, out{};
    if (lfs_file_open(src, &in, path, LFS_O_RDONLY)) return false;
    bool ok = !lfs_file_open(dst, &out, path, check ? LFS_O_RDONLY :
                             LFS_O_WRONLY | LFS_O_EXCL | LFS_O_CREAT);
    if (ok) {
      if (check && out.size != in.size) ok = false;
      for (unsigned left = in.size; ok && left;) {
        const int n = left < BLOCK ? left : BLOCK;
        ok = lfs_file_read(src, &in, a, n) == n &&
             (check ? lfs_file_read(dst, &out, b, n) == n && !memcmp(a, b, n)
                    : lfs_file_write(dst, &out, a, n) == n);
        left -= n;
      }
      if (lfs_file_close(dst, &out)) ok = false;
    }
    return !lfs_file_close(src, &in) && ok;
  }

  // Walk iteratively so nesting cannot exhaust the repeater task stack.
  bool walk(lfs_t* src, lfs_t* dst, bool check) {
    strcpy(path, "/");
    unsigned depth = 0, count = 0;
    if (lfs_dir_open(src, dirs, path)) return false;
    bool ok = true;
    while (ok) {
      int rc = lfs_dir_read(src, dirs + depth, &entry);
      if (rc < 0 || ++count > 1024) break;
      if (!rc) {
        if (lfs_dir_close(src, dirs + depth)) return false;
        if (!depth) return true;
        --depth;
        path[strlen(path)-1] = 0;
        strrchr(path, '/')[1] = 0;
        continue;
      }
      if (!strcmp(entry.name, ".") || !strcmp(entry.name, "..")) continue;
      const size_t pos = strlen(path);
      if (!entry.name[0] || strchr(entry.name, '/') || pos + strlen(entry.name) + 2 > sizeof(path)) break;
      strcpy(path + pos, entry.name);
      if (entry.type == LFS_TYPE_REG) {
        ok = file(src, dst, check);
        path[pos] = 0;
      } else if (entry.type == LFS_TYPE_DIR && depth + 1 < sizeof(dirs)/sizeof(*dirs)) {
        if (check ? (lfs_stat(dst, path, &entry) || entry.type != LFS_TYPE_DIR) : lfs_mkdir(dst, path)) break;
        strcat(path, "/");
        if (lfs_dir_open(src, dirs + depth + 1, path)) break;
        ++depth;
      } else break;
    }
    do { lfs_dir_close(src, dirs + depth); } while (depth--);
    return false;
  }

  // Format only the RAM copy. The real volume is never formatted. Allocate
  // densely in page zero and wholly free pages. Keep one free page aside
  // to hold a verified replacement for page zero across a power loss.
  bool make(lfs_t* src, uint8_t free, unsigned backup, uint8_t& used) {
    allowed = (free & ~(1u << backup)) | 1u;
    memset(data, 255, sizeof(data));
    lfs_config cfg = {};
    cfg.context = this;
    cfg.read = read;
    cfg.prog = prog;
    cfg.erase = erase;
    cfg.sync = sync;
    cfg.read_size = cfg.prog_size = cfg.block_size = BLOCK;
    cfg.block_count = SIZE / BLOCK;
    cfg.lookahead = cfg.block_count;
    cfg.read_buffer = rd;
    cfg.prog_buffer = wr;
    cfg.lookahead_buffer = lookahead;
    lfs_t dst{};
    if (lfs_format(&dst, &cfg) || lfs_mount(&dst, &cfg)) return false;
    // Preload the single v1 lookahead window. The RAM backend also rejects
    // every access outside the allowed pages if the window is exhausted.
    dst.free.size = cfg.block_count;
    for (unsigned i = 0; i < PAGES; ++i)
      dst.free.buffer[i] = (allowed & (1u << i)) ? 0 : UINT32_MAX;
    auto mark = [](void* ctx, lfs_block_t block) -> int {
      if (block >= SIZE/BLOCK) return LFS_ERR_CORRUPT;
      static_cast<uint32_t*>(ctx)[block/32] |= 1u << (block%32);
      return 0;
    };
    bool ok = !lfs_traverse(&dst, mark, dst.free.buffer) && walk(src, &dst, false);
    if (lfs_unmount(&dst) || !ok || lfs_mount(&dst, &cfg)) return false;
    uint32_t blocks[PAGES] = {};
    ok = !lfs_traverse(&dst, mark, blocks) && walk(src, &dst, true);
    used = 0;
    for (unsigned i = 0; i < PAGES; ++i) if (blocks[i]) used |= 1u << i;
    return !lfs_unmount(&dst) && ok && (used & 1) && !(used & ~allowed);
  }
};
static_assert(sizeof(Image) <= 65536, "defrag exceeds hybrid arena");

inline bool locked(const uint8_t* page) {
  return !memcmp(page + 52, "MCULOCK1", 8) || !memcmp(page + BLOCK + 52, "MCULOCK1", 8);
}

// Only the standard v1 layout leaves the transaction offsets unused.
// Require both mirrors before starting. Never discard unknown extensions.
inline bool validMirror(const uint8_t* block, bool requireStandard = false) {
  uint32_t size, crc = UINT32_MAX;
  memcpy(&size, block + 4, 4);
  if (requireStandard && size != 52) return false;
  size &= 0x7fffffff;
  if (size < 52 || size > BLOCK || memcmp(block + 40, "littlefs", 8)) return false;
  lfs_crc(&crc, block, size);
  return crc == 0;
}
inline bool standard(const uint8_t* block) { return validMirror(block, true); }

// Only the two v1 superblocks share the page being switched. Place the
// transaction digest outside their CRCs. Cover the complete new tree.
inline void hash(uint8_t out[32], const uint8_t* first, const uint8_t* disk) {
  SHA256 sha;
  sha.reset();
  sha.update(first, DIGEST);
  sha.update(first + READY + 4, PAGE - READY - 4);
  for (unsigned i = 1; i < PAGES; ++i)
    if (first[TAG+8] & (1u << i)) sha.update(disk + i * PAGE, PAGE);
  sha.finalize(out, 32);
}

constexpr unsigned INTENT = BLOCK + TAG;
constexpr uint32_t ARMED = 0x36464400;

template<typename Write, typename Arm>
bool commit(Image& image, uint8_t used, unsigned backup, const uint8_t* disk, Write write, Arm arm) {
  auto* first = image.data[0];
  if (!backup || backup >= PAGES || !(used & 1) || (used & ~image.allowed) ||
      (used & (1u << backup)) || !standard(disk) || !standard(disk + BLOCK) ||
      !standard(first) || !standard(first + BLOCK) || locked(disk) || locked(first)) return false;
  memcpy(first + TAG, MAGIC, sizeof(MAGIC));
  first[TAG+8] = used;
  first[TAG+9] = backup;
  hash(first + DIGEST, first, reinterpret_cast<const uint8_t*>(image.data));
  for (unsigned i = 1; i < PAGES; ++i)
    if ((used & (1u << i)) && !write(i, image.data[i])) return false;
  if (!write(backup, first)) return false;
  uint8_t digest[32];
  hash(digest, disk + backup * PAGE, disk);
  if (memcmp(digest, first + DIGEST, 32) || memcmp(disk + backup * PAGE, first, PAGE)) return false;
  // Mark the verified recovery copy first. A reset during the primary
  // erase may destroy the second word before it clears the full page.
  if (!arm(backup * PAGE + READY, ARMED | backup) ||
      !arm(INTENT, ARMED | backup) || !write(0, first)) return false;
  memset(first, 255, PAGE);
  return write(backup, first);
}

// Finish an interrupted page-zero switch before any filesystem mount.
// A stale copy in a borrowed OTA page must never replace a healthy volume.
template<typename Write>
bool recover(const uint8_t* disk, uint8_t* scratch, Write write) {
  uint32_t intent;
  memcpy(&intent, disk + INTENT, sizeof(intent));
  const bool armed = (intent & ~7u) == ARMED && (intent & 7);
  const bool stamped = !memcmp(disk + TAG, MAGIC, sizeof(MAGIC));
  if (locked(disk)) return !armed;
  // During programming the first block may be only partially present.
  // A missing secondary superblock alone is insufficient evidence of a
  // switch. A healthy root and any live files must remain untouched.
  bool erased = true;
  for (unsigned i = BLOCK; i < PAGE && erased; ++i) erased = disk[i] == 255;
  // An interrupted erase can remove the intent word before it clears
  // the rest of the page. Neither mirror may be valid in that case.
  const bool tornErase = !armed && !erased && !stamped &&
                         !validMirror(disk) && !validMirror(disk + BLOCK);
  if (!armed && !erased && !stamped && !tornErase) return true;
  unsigned found = 0;
  for (unsigned i = 1; i < PAGES; ++i) {
    const auto* copy = disk + i*PAGE;
    uint32_t ready;
    memcpy(&ready, copy + READY, 4);
    if (ready != (ARMED | i)) continue;
    if (memcmp(copy + TAG, MAGIC, sizeof(MAGIC)) || copy[TAG+9] != i ||
        !(copy[TAG+8] & 1) || (copy[TAG+8] & (128u | (1u << i))) || locked(copy)) continue;
    if (armed ? (intent & 7u) != i :
        !erased && !tornErase && memcmp(disk + TAG, copy + TAG, DIGEST + 32 - TAG)) continue;
    // After the erase, a torn program can only be missing cleared bits.
    // Reject stale backups once any settings have changed.
    if (!armed && !tornErase) {
      unsigned n = 0;
      while (n < PAGE && (disk[n] & copy[n]) == copy[n]) ++n;
      if (n != PAGE) continue;
    }
    uint8_t digest[32];
    hash(digest, copy, disk);
    if (!standard(copy) || !standard(copy + BLOCK) || memcmp(digest, copy + DIGEST, 32)) {
      if (erased || armed || tornErase) return false;
      continue;
    }
    if (found) return false;
    found = i;
  }
  if (!found) return !armed;
  memcpy(scratch, disk + found * PAGE, PAGE);
  memset(scratch + READY, 255, 4);
  if (memcmp(scratch, disk, PAGE) && !write(0, scratch)) return false;
  memset(scratch, 255, PAGE);
  return write(found, scratch);
}

} } }
