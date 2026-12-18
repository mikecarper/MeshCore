#pragma once
#include <cassert>
#include <cstdint>

using lfs_block_t = uint32_t;
using lfs_off_t = uint32_t;
using lfs_size_t = uint32_t;
enum { LFS_ERR_CORRUPT = -84, LFS_ERR_NOSPC = -28, LFS_O_WRONLY = 2,
       LFS_F_DIRTY = 0x10000, LFS_F_WRITING = 0x20000 };

struct lfs_config {
  uint32_t block_size = 128, block_count = 224;
  int (*prog)(const lfs_config*, lfs_block_t, lfs_off_t, const void*, lfs_size_t) = nullptr;
  int (*erase)(const lfs_config*, lfs_block_t) = nullptr;
};
struct lfs_file_t { unsigned flags; lfs_file_t* next; };
struct lfs_t {
  const lfs_config* cfg;
  lfs_block_t root[2] = {2, 3};
  lfs_file_t* files = nullptr;
};
struct MockInternalFS {
  lfs_config original;
  lfs_t fs{&original};
  bool locked = false, flush_ok = true;
  unsigned used = 3;
  void _lockFS() { assert(!locked); locked = true; }
  void _unlockFS() { assert(locked); locked = false; }
  lfs_t* _getFS() { return &fs; }
};
static MockInternalFS InternalFS;

static int lfs_traverse(lfs_t*, int (*visit)(void*, lfs_block_t), void* context) {
  assert(InternalFS.locked);
  for (unsigned i = 0; i < 8; ++i)
    if (InternalFS.used & (1u << i))
      if (const int rc = visit(context, i * 32 + 31)) return rc;
  return 0;
}
extern "C" bool mesh_flash_nrf5x_flush_checked() { return InternalFS.flush_ok; }
