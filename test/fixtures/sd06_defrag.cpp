#include <initializer_list>
#include <cassert>
#include <cstdio>
#include <cstring>
#include <cstdint>
#include <cstdlib>
extern "C" void* pvPortMalloc(size_t n) { return malloc(n); }
extern "C" void vPortFree(void* p) { free(p); }
#include <SHA256.h>
#include <lfs.h>
#include <helpers/ota/SettingsCompaction.h>

using namespace mesh::ota::compact;
static Image volume, plan;
static auto* const disk = reinterpret_cast<uint8_t*>(volume.data);
static uint8_t original[SIZE], scratch[PAGE], tree[SIZE];
static lfs_t fs{};
static lfs_config cfg{};
static uint8_t used, nextMask;
static unsigned backup;

static int visit(void* ctx, lfs_block_t block) {
  assert(block < 224);
  *static_cast<uint8_t*>(ctx) |= 1 << (block / 32);
  return 0;
}
static uint8_t pages() {
  uint8_t mask = 0;
  assert(!lfs_traverse(&fs, visit, &mask));
  return mask;
}

static void put(const char* name, int size, unsigned start) {
  fs.free.size = fs.free.i = 0;
  fs.free.off = start;
  fs.free.ack = 224;
  lfs_file_t f{};
  assert(!lfs_file_open(&fs, &f, name, LFS_O_CREAT|LFS_O_WRONLY|LFS_O_TRUNC));
  for (int i = 0; i < size; ++i) {
    uint8_t value = i * 7 + size;
    assert(lfs_file_write(&fs, &f, &value, 1) == 1);
  }
  assert(!lfs_file_close(&fs, &f));
}
static void check(const char* name, int size) {
  lfs_file_t f{};
  assert(!lfs_file_open(&fs, &f, name, LFS_O_RDONLY));
  assert(f.size == unsigned(size));
  for (int i = 0; i < size; ++i) {
    uint8_t value;
    assert(lfs_file_read(&fs, &f, &value, 1) == 1);
    assert(value == uint8_t(i * 7 + size));
  }
  assert(!lfs_file_close(&fs, &f));
}
static bool writePage(unsigned page, const uint8_t* data) {
  assert(page < PAGES);
  memcpy(volume.data[page], data, PAGE);
  return true;
}
static bool arm(unsigned offset, uint32_t word) {
  assert(offset == INTENT || offset == backup * PAGE + READY);
  memcpy(disk + offset, &word, sizeof(word));
  return true;
}
static void verify(bool updated) {
  assert(!lfs_mount(&fs, &cfg));
  check("/identity", 63);
  check("/prefs", 77);
  check("/dir/a", 421);
  check("/dir/sub/slots", 4123);
  check("/empty", 0);
  assert(pages() == (updated ? nextMask : used));
  assert(!lfs_unmount(&fs));
}
int main() {
  volume.allowed = 0x7f;
  memset(disk, 255, SIZE);
  cfg.context = &volume;
  cfg.read = Image::read; cfg.prog = Image::prog;
  cfg.erase = Image::erase; cfg.sync = Image::sync;
  cfg.read_size = cfg.prog_size = cfg.block_size = BLOCK;
  cfg.block_count = 224;
  cfg.lookahead = 128;
  assert(!lfs_format(&fs, &cfg) && !lfs_mount(&fs, &cfg));
  assert(!lfs_mkdir(&fs, "/dir") && !lfs_mkdir(&fs, "/dir/sub"));
  put("/identity", 63, 35);
  put("/prefs", 77, 68);
  put("/dir/a", 421, 74);
  put("/dir/sub/slots", 4123, 99);
  put("/empty", 0, 10);
  used = pages();
  memcpy(original, disk, SIZE);
  uint8_t free = 0x7e & ~used;
  assert(__builtin_popcount(free) == 2);
  backup = __builtin_ctz(free);
  assert(!plan.make(&fs, 1u << backup, backup, nextMask));
  assert(plan.make(&fs, free, backup, nextMask));
  assert(__builtin_popcount(nextMask) == 2 && (used & nextMask) == 1);
  assert(!memcmp(original, disk, SIZE) && !fs.files && !fs.dirs);
  assert(!lfs_unmount(&fs));
  memcpy(tree, plan.data, SIZE);

  // Abort every physical write, including the backup and final cleanup.
  for (int fail = 0; fail < 4; ++fail) for (unsigned cut : {0u, 40u, 100u, 511u, 2048u, PAGE}) {
    memcpy(disk, original, SIZE);
    memcpy(plan.data, tree, SIZE);
    int calls = 0;
    auto torn = [&](unsigned i, const uint8_t* src) {
      assert(!i || !(used & (1u << i)));
      if (calls++ != fail) return writePage(i, src);
      memset(volume.data[i], 255, PAGE);
      memcpy(volume.data[i], src, cut);
      return false;
    };
    assert(!commit(plan, nextMask, backup, disk, torn, arm));
    assert(recover(disk, scratch, writePage));
    verify(fail >= 2);
    assert(recover(disk, scratch, writePage));
    verify(fail >= 2);
  }

  memcpy(disk, original, SIZE);
  memcpy(plan.data, tree, SIZE);
  assert(standard(disk) && standard(disk + BLOCK));
  disk[4] += 12;
  assert(!commit(plan, nextMask, backup, disk, writePage, arm));
  memcpy(disk, original, SIZE);
  memcpy(disk+52, "MCULOCK1", 8);
  assert(!commit(plan, nextMask, backup, disk, writePage, arm));
  assert(locked(disk));
  memcpy(disk, original, SIZE);
  assert(!commit(plan, nextMask, backup, disk, writePage, [](unsigned, uint32_t){return false;}));
  assert(recover(disk, scratch, writePage));
  verify(false);
  // A valid older shadow never overrides a surviving live mirror.
  arm(backup * PAGE + READY, ARMED | backup);
  memset(disk, 255, BLOCK);
  assert(recover(disk, scratch, writePage));
  verify(false);
  // Loss of both mirrors and the intent during erase, with the old
  // page's trailing file data still in place.
  memset(disk, 255, 2 * BLOCK);
  assert(recover(disk, scratch, writePage));
  verify(true);
  memcpy(disk, original, SIZE);
  memcpy(plan.data, tree, SIZE);
  assert(!commit(plan, nextMask, backup, disk, writePage, [](unsigned offset, uint32_t word){
    return offset != INTENT && arm(offset, word);
  }));
  arm(INTENT, ARMED | backup);
  volume.data[backup][230] ^= 1;
  assert(!recover(disk, scratch, writePage));

  // A small tree can reclaim every data page even with only one
  // completely free page for the recovery copy.
  memset(disk, 255, SIZE);
  assert(!lfs_format(&fs, &cfg) && !lfs_mount(&fs, &cfg));
  put("/identity", 63, 34);
  put("/prefs", 77, 66);
  put("/a", 20, 98);
  put("/b", 20, 130);
  put("/c", 20, 162);
  assert(pages() == 0x3f);
  backup = 6;
  assert(plan.make(&fs, 1u << backup, backup, nextMask) && nextMask == 1);
  assert(!lfs_unmount(&fs));
  assert(commit(plan, nextMask, backup, disk, writePage, arm));
  assert(!lfs_mount(&fs, &cfg) && pages() == 1);
  check("/identity", 63);
  check("/prefs", 77);
  for (const char* name : {"/a", "/b", "/c"}) check(name, 20);
  // Reuse the former shadow for new settings. Boot must leave them alone.
  put("/prefs", 205, 193);
  assert(!lfs_unmount(&fs));
  assert(recover(disk, scratch, [](unsigned, const uint8_t*){assert(false);return false;}));
  assert(!lfs_mount(&fs, &cfg));
  check("/identity", 63);
  check("/prefs", 205);
  assert(!lfs_unmount(&fs));
}
