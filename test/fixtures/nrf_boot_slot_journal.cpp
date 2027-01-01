#include "OtaDualBoot.h"
#include "OtaRollbackRecord.h"
#include "helpers/PersistentStoreFormat.h"
#include <algorithm>
#include <cassert>
#include <cstring>
#include <map>
#include <string>
#include <vector>

struct Adafruit_LittleFS {
  bool ready = true;
  bool begin() const { return ready; }
};
struct Fs : Adafruit_LittleFS {
  std::map<std::string, std::vector<uint8_t>> files;
  bool write_ok = true;
  bool remove(const char* p) { return files.erase(p) != 0; }
} InternalFS;
enum {FILE_O_READ};
class File {
  const std::vector<uint8_t>* bytes = nullptr;
public:
  explicit File(Fs&) {}
  bool open(const char* p, int) {
    auto i = InternalFS.files.find(p);
    if (i == InternalFS.files.end()) return false;
    bytes = &i->second; return true;
  }
  size_t size() const { return bytes->size(); }
  size_t read(uint8_t* p, size_t n) const {
    n = std::min(n, size()); memcpy(p, bytes->data(), n); return n;
  }
};
namespace mesh {
bool filePresence(Fs* fs, const char* path, bool& present) {
  present = fs->files.count(path) > 0; return fs->ready;
}
class AtomicFileWriter {
  std::string path;
  std::vector<uint8_t> bytes;
public:
  AtomicFileWriter(Fs*, const char* p) : path(p) {}
  explicit operator bool() const { return InternalFS.write_ok; }
  size_t write(const uint8_t* p, size_t n) { bytes.assign(p, p+n); return n; }
  bool commit() { if (!InternalFS.write_ok) return false; InternalFS.files[path] = bytes; return true; }
};
namespace ota {
static constexpr size_t page_size = 4096;
static uint32_t words[page_size/4];
#ifdef MESHCORE_DUAL_SETTINGS
static uint32_t reserved[11 * page_size/4];
#endif
static int write_bytes = page_size;
static unsigned flash_writes;
static bool program_magic = true, report_timeout = false, covering_crc_bank = false, dual_boot_armed = false;
static uint32_t self_size = 46017;
static uint8_t self_hash[32];
static bool allow_phase = true;
#ifdef MOTA_X1_LFS_SLOTS
static uint32_t expanded[page_size/4];
static bool occupied;
void x1_boot_slot_saved(const OtaBootSlot[2]) {}
#endif
static const uint32_t* flash_words(uint32_t p) {
#ifdef MESHCORE_DUAL_SETTINGS
  if (p == MOTA_ROLLBACK_EXPANDED_PAGE) return reserved + 10*page_size/4;
  if (p == MOTA_ROLLBACK_LEGACY_PAGE) return words;
#endif
#ifdef MOTA_X1_LFS_SLOTS
  if (occupied) {
    if (p == MOTA_ROLLBACK_EXPANDED_PAGE) return expanded;
    assert(p == MOTA_ROLLBACK_LEGACY_PAGE);
    return words;
  }
#endif
  assert(p == mota_nrf52_layout_stage_ceiling() - page_size);
  return words;
}
mota_rollback_record_t read_rollback_page(uint32_t p) {
  mota_rollback_record_t r; memcpy(&r, flash_words(p), sizeof r); return r;
}
int flash_nrf5x_write(uint32_t p, const void* body, size_t n) {
#ifdef MESHCORE_DUAL_SETTINGS
  if (p == MOTA_ROLLBACK_LEGACY_PAGE + sizeof(mota_rollback_record_t)) {
    assert(n == MOTA_SETTINGS_SWAP_STEPS*4);
    memcpy(words + sizeof(mota_rollback_record_t)/4, body, n);
    return int(n);
  }
#endif
  flash_words(p); ++flash_writes;
  memset(words, 0xFF, sizeof words);
  size_t count = std::min(n, size_t(write_bytes));
  memcpy(words, body, count); return int(count);
}
bool mesh_flash_nrf5x_flush_checked() { return true; }
bool mesh_flash_nrf5x_program_word(uint32_t p, uint32_t v) {
  if (p % page_size == offsetof(mota_rollback_record_t, phase)) {
    if (!allow_phase) return false;
    auto& phase = words[offsetof(mota_rollback_record_t, phase) / 4];
    phase &= v;
    return phase == v;
  }
  flash_words(p);
  if (!program_magic) { words[0] &= v | 0xFFFF0000u; return false; }
  words[0] &= v;
  return !report_timeout && words[0] == v;
}
struct SelfFwInfo {bool valid; uint32_t image_len;};
bool ota_self_firmware(SelfFwInfo& s) { s = {true, self_size}; return true; }
bool ota_self_firmware_for_display(SelfFwInfo& s) { return ota_self_firmware(s); }
bool ota_bootloader_live_bank_preserves_scratch(uint32_t b, uint32_t n, uint32_t p) {
  return !covering_crc_bank && n && p > b && n <= p - b;
}
static bool externalCompression = true;
bool bootloader_has_marker(const char* tag) { return externalCompression || strcmp(tag, "MC2EXTZ1"); }
static uint32_t trial;
uint32_t running_trial_page() { return trial; }
static uint8_t loader[MOTA_NRF52_BL_END - MOTA_NRF52_BL_START];
static const uint8_t* loader_bytes(uint32_t p) {
  assert(p >= MOTA_NRF52_BL_START && p + 88 <= MOTA_NRF52_BL_END);
  return loader + p - MOTA_NRF52_BL_START;
}
static int journal_erases;
static bool erase_ok;
bool flash_nrf5x_erase(uint32_t p) {
#ifdef MESHCORE_DUAL_SETTINGS
  if (p >= 0xE2000 && p < 0xED000) {
    if (!erase_ok) return false;
    memset(reserved + (p-0xE2000)/4,0xff,page_size);
    return true;
  }
#endif
  assert(flash_words(p) == words);
  if (!erase_ok) return false;
  ++journal_erases;
  memset(words, 0xff, sizeof words);
  return true;
}
struct Utils { static void sha256(uint8_t* out, size_t n, const uint8_t* data, size_t len) {
  const uintptr_t a = reinterpret_cast<uintptr_t>(data);
  const uint32_t base = mota_nrf52_app_base();
  if (a == 0x1000) {
    assert(len == base - 0x1000);
    memset(out, 0x12, n);
    return;
  }
  if (a == 0xd3000 || a == 0xd4000) {
    assert(len == MOTA_NRF52_APP_END - a && a == (base == 0x27000 ? 0xd3000u : 0xd4000u));
    memset(out, 0x34, n);
    return;
  }
  memcpy(out, self_hash, n);
} };
#include "journal.inc"
}}

static void test_restored_stack() {
  using namespace mesh::ota;
  const bool v7 = mota_nrf52_app_base() == 0x27000;
  words[150] = 0;  // The journal contains data, not an empty page.
  assert(!ota_dual_boot_prepare_journal());
  memcpy(loader, v7 ? "MOTAFS01MOTAGP38MOTASD06" : "MOTAFS01MOTAGP37MOTASD06", 24);
  memset(loader + 24, 0x12, 32);
  memset(loader + 56, 0x34, 32);
  erase_ok = true;
  for (unsigned byte : {15u, 55u, 87u}) {
    loader[byte] ^= 1;
    assert(!ota_dual_boot_prepare_journal());
    loader[byte] ^= 1;
  }
  memcpy(loader + 200, loader, 88);
  assert(!ota_dual_boot_prepare_journal());
  memset(loader + 200, 0, 88);
  trial = dual_boot_page();
  assert(!ota_dual_boot_prepare_journal());
  trial = 0;
  covering_crc_bank = true;
  assert(!ota_dual_boot_prepare_journal());
  covering_crc_bank = false;
  erase_ok = false;
  assert(!ota_dual_boot_prepare_journal());
  assert(!ota_dual_boot_available() && !journal_erases && words[150] == 0);
  erase_ok = true;
  if (dual_boot_page() >= (v7 ? 0xd3000u : 0xd4000u)) {
    assert(ota_dual_boot_prepare_journal() && journal_erases == 1);
    assert(ota_dual_boot_prepare_journal() && journal_erases == 1);
  } else {
    assert(!ota_dual_boot_prepare_journal() && !journal_erases);
    words[150] = UINT32_MAX;
  }
  memset(loader, 0, sizeof loader);
  erase_ok = false;
}

int main() {
  using namespace mesh::ota;
  memset(words, 0xFF, sizeof words);
  OtaBootSlot read[2] = {}, a = {GPREGRET2_OTA_STAGE_QSPI, 900000, 46101, {1}},
      b = {GPREGRET2_OTA_STAGE_QSPI, 1500000, self_size, {2}};
#ifdef MOTA_X1_LFS_SLOTS
  // The X1 fixture has unrelated bytes in the first part of the expanded page.
  occupied = true;
  memset(expanded, 0xff, sizeof expanded);
  for (uint32_t word : {UINT32_MAX, MOTA_ROLLBACK_MAGIC, MOTA_SLOT_TRIAL_MAGIC,
                        MOTA_SLOT_TRIAL_MAGIC | 0xffff0000u}) {
    expanded[0] = word;
    assert(dual_boot_page() == MOTA_ROLLBACK_EXPANDED_PAGE);
  }
  expanded[0] = 0x17171717;
  assert(dual_boot_page() == MOTA_ROLLBACK_LEGACY_PAGE && ota_dual_boot_available());
  test_restored_stack();
  words[150] = 0;
  assert(!ota_dual_boot_available());
  words[150] = UINT32_MAX;
  auto oversized = a;
  oversized.size = dual_boot_page() - mota_nrf52_app_base() + 1;
  assert(!ota_dual_boot_save('A', oversized));
  assert(ota_dual_boot_save('A', a) && ota_dual_boot_save('B', b));
  BootSlotCatalog catalog;
  memcpy(&catalog, InternalFS.files.at("/boot_slots").data(), sizeof catalog);
  assert(catalog.ceiling == MOTA_NRF52_STAGE_CEILING_LEGACY);
  assert(ota_dual_boot_arm(a, b.size, b.sha256));
  assert(words[0] == MOTA_ROLLBACK_MAGIC && expanded[0] == 0x17171717);
  for (unsigned i = 1; i < page_size/4; ++i) assert(expanded[i] == UINT32_MAX);
  return 0;
#endif
#ifdef MESHCORE_DUAL_SETTINGS
  memset(reserved, 0xff, sizeof reserved);
  assert(dual_boot_page()==MOTA_ROLLBACK_LEGACY_PAGE);
  assert(ota_dual_boot_save('B', b));
  // Reject an unknown volume, an incomplete upper journal and an invalid CRC.
  reserved[1]=0;
  assert(!ota_pair_supported() && !ota_pair_slots(a) && !reserved[1]);
  reserved[1]=UINT32_MAX;
  mota_rollback_record_t prior{};
  prior.magic=MOTA_ROLLBACK_MAGIC;
  prior.offset=a.offset; prior.previous_size=a.size; prior.next_size=b.size;
  prior.crc32=mota_rollback_crc(&prior);
  prior.phase=MOTA_SLOT_ARMED;
  auto* upper=reserved+10*page_size/4;
  memcpy(upper,&prior,sizeof prior);
  assert(!ota_pair_supported() && !ota_pair_slots(a));
  prior.phase=MOTA_ROLLBACK_DONE;
  prior.crc32^=1;
  memcpy(upper,&prior,sizeof prior);
  assert(!ota_pair_supported() && !ota_pair_slots(a));
  prior.crc32^=1;
  memcpy(upper,&prior,sizeof prior);
  assert(ota_pair_supported() && *upper==prior.magic);
  erase_ok=false;
  assert(!ota_pair_slots(a) && !ota_paired_slots() && *upper==prior.magic);
  erase_ok=true;
  assert(ota_pair_slots(a) && *upper==UINT32_MAX && ota_paired_slots());
  assert(ota_dual_boot_arm(a, b.size, b.sha256) && words[0]==MOTA_SETTINGS_SWAP_MAGIC);
  assert(!ota_dual_boot_available());
  words[offsetof(mota_rollback_record_t,phase)/4]=MOTA_ROLLBACK_DONE;
  for (unsigned step=0;step<MOTA_SETTINGS_SWAP_STEPS;++step) {
    assert(!ota_dual_boot_available());
    words[sizeof(mota_rollback_record_t)/4+step]=0;
  }
  assert(ota_dual_boot_available());
  uint8_t prefixes[8]={};
  reserved[1]=0;
  assert(!ota_unpair_slots(prefixes) && !reserved[1] && ota_paired_slots());
  memcpy(prefixes,a.sha256,4);
  memcpy(prefixes+4,b.sha256,4);
  assert(ota_unpair_slots(prefixes) && reserved[1]==UINT32_MAX && !ota_paired_slots());
  assert(ota_dual_boot_prepare_journal());
  assert(ota_read_boot_slots(read) && !read[0].size && read[1].size==b.size);
  return 0;
#endif
  test_restored_stack();
  assert(ota_read_boot_slots(read) && !read[0].size && ota_dual_boot_available());
  assert(!ota_dual_boot_inplace_limit()); // Normal staging on an erased journal.
  std::fill(std::begin(words), std::end(words), 0x17171717u);
  assert(ota_dual_boot_inplace_limit() == dual_boot_page() - mota_nrf52_app_base());
  assert(!flash_writes && InternalFS.files.empty());
  for (uint32_t word : words) assert(word == 0x17171717u);
  trial = dual_boot_page(); assert(!ota_dual_boot_inplace_limit()); trial = 0;
  InternalFS.files[SLOT_INTENT_PATH] = {1}; assert(!ota_dual_boot_inplace_limit());
  InternalFS.files.clear();
  for (uint32_t magic : {MOTA_SLOT_TRIAL_MAGIC, MOTA_ROLLBACK_MAGIC}) {
    words[0] = magic;
    assert(!ota_dual_boot_inplace_limit());
  }
  words[0] = 0x17171717u;
  InternalFS.ready = false; assert(!ota_dual_boot_inplace_limit());
  memset(words, 0xFF, sizeof words);
  InternalFS.ready = false; assert(!ota_read_boot_slots(read) && !ota_dual_boot_available());
  InternalFS.ready = true;
  assert(ota_dual_boot_save('A', a) && ota_dual_boot_save('B', b));
  const auto clean = InternalFS.files;
  auto packed = a;
  packed.media |= 30000u << 8;
  assert(ota_dual_boot_save('A', packed));
  assert(ota_read_boot_slots(read) && read[0].media == packed.media);
  externalCompression = false;
  assert(!ota_read_boot_slots(read) && !ota_dual_boot_available());
  InternalFS.files = clean;
  assert(ota_read_boot_slots(read) && !ota_dual_boot_save('A', packed));
  externalCompression = true;
  words[100] = 0;
  assert(!ota_dual_boot_inplace_limit()); // Existing snapshots must stay recoverable.
  words[100] = UINT32_MAX;
  InternalFS.files["/boot_slots"].back() ^= 1;
  assert(!ota_read_boot_slots(read) && !ota_dual_boot_available());
  InternalFS.files = clean;
  BootSlotCatalog c; memcpy(&c, clean.at("/boot_slots").data(), sizeof c);
  c.ceiling ^= 0x39000; c.crc = slot_record_crc(c);
  memcpy(InternalFS.files["/boot_slots"].data(), &c, sizeof c);
  assert(!ota_read_boot_slots(read) && ota_dual_boot_catalog_incompatible());
  InternalFS.files = clean;
  words[2] = 0x12345678;
  assert(!ota_dual_boot_arm(a, b.size, b.sha256) && !flash_writes);
  memset(words, 0xFF, sizeof words);
  self_size = dual_boot_page() - mota_nrf52_app_base() + 1;
  assert(!ota_dual_boot_arm(a, b.size, b.sha256) && !flash_writes);
  self_size = b.size; covering_crc_bank = true;
  assert(!ota_dual_boot_arm(a, b.size, b.sha256) && !flash_writes);
  covering_crc_bank = false; InternalFS.write_ok = false;
  assert(!ota_dual_boot_arm(a, b.size, b.sha256) && !flash_writes);
  InternalFS.write_ok = true;
  for (size_t cut = 0; cut <= sizeof(mota_rollback_record_t); ++cut) {
    InternalFS.files = clean;
    memset(words, 0xFF, sizeof words);
    write_bytes = int(cut); program_magic = false;
    assert(!ota_dual_boot_arm(a, b.size, b.sha256));
    // A restarted application sees the intent persisted by the previous run.
    if (cut >= 8) {
      auto intent = InternalFS.files["/boot_slot_txn"];
      InternalFS.files.erase("/boot_slot_txn");
      assert(!ota_dual_boot_available());
      InternalFS.files["/boot_slot_txn"] = intent;
      words[50] = 0;
      assert(!ota_dual_boot_available());
      words[50] = UINT32_MAX;
    }
    write_bytes = page_size; program_magic = true; report_timeout = (cut % 2u) != 0;
    assert(ota_dual_boot_available() && ota_dual_boot_arm(a, b.size, b.sha256));
    auto result = read_rollback_page(dual_boot_page());
    assert(mota_rollback_valid(&result, mota_nrf52_app_base(), dual_boot_page()));
    assert(result.phase == MOTA_SLOT_ARMED && dual_boot_armed && !InternalFS.files.count("/boot_slot_txn"));
    assert(!ota_dual_boot_available());
  }
  char next;
  assert(ota_dual_boot_next(next) && next == 'A');
  assert(ota_dual_boot_selection_pending());
  const unsigned writes_before = flash_writes;
  assert(ota_dual_boot_set_next('A', b.size, b.sha256) && flash_writes == writes_before);
  assert(!ota_dual_boot_set_next('A', b.size, a.sha256));
  assert(!ota_dual_boot_set_next('C', b.size, b.sha256));
  assert(ota_dual_boot_set_next('B', b.size, b.sha256));
  assert(ota_dual_boot_next(next) && !next && ota_dual_boot_available() && !dual_boot_armed);
  assert(!ota_dual_boot_selection_pending());
  assert(ota_dual_boot_set_next('B', b.size, b.sha256)); // already running
  assert(ota_dual_boot_set_next('A', b.size, b.sha256));
  assert(ota_dual_boot_next(next) && next == 'A');
  InternalFS.files.erase("/boot_slots");
  assert(!ota_dual_boot_next(next) && !ota_dual_boot_set_next('B', b.size, b.sha256));
  InternalFS.files = clean;
  // Lose power while cancelling a pending change. Nothing can start copying
  // from an unsealed cancellation; a retry can select either slot again.
  for (size_t cut = 0; cut <= sizeof(mota_rollback_record_t); ++cut) {
    write_bytes = int(cut); program_magic = false;
    assert(!ota_dual_boot_set_next('B', b.size, b.sha256));
    const auto partial = read_rollback_page(dual_boot_page());
    assert(!mota_rollback_valid(&partial, mota_nrf52_app_base(), dual_boot_page()));
    assert(!ota_dual_boot_selection_pending());
    write_bytes = page_size; program_magic = true;
    assert(ota_dual_boot_next(next) && !next);
    assert(ota_dual_boot_set_next('A', b.size, b.sha256));
    assert(ota_dual_boot_next(next) && next == 'A');
  }
  InternalFS.files = clean;
  memset(words, 0xFF, sizeof(words));
  self_size = a.size;
  memcpy(self_hash, a.sha256, 32);
  assert(ota_read_boot_slots(read));
  read[1].size++; assert(!ota_slot_trial_arm(read)); read[1].size--;
  assert(ota_slot_trial_arm(read) && dual_boot_armed && ota_dual_boot_selection_pending());
  const auto ready = read_rollback_page(dual_boot_page());
  assert(ready.magic == MOTA_SLOT_TRIAL_MAGIC && ready.phase == MOTA_ROLLBACK_READY);
  assert(matches_trial(a,b,ready) && !matches_trial(b,a,ready));
  auto& phase = words[offsetof(mota_rollback_record_t, phase)/4];
  phase = MOTA_ROLLBACK_RUNNING;
  bool services_ready = true;
  const auto confirm = [&]() { return confirm_slot_trial(dual_boot_page(), read_rollback_page(dual_boot_page()), services_ready); };
  assert(!confirm() && phase == MOTA_ROLLBACK_RUNNING);  // old app cannot confirm B
  self_size = b.size;
  memcpy(self_hash, b.sha256, 32);
  services_ready = false;
  assert(!confirm() && phase == MOTA_ROLLBACK_RUNNING && mota_rollback_watchdog_wait(phase));
  assert(ota_read_boot_slots(read) && matches_trial(read[0],read[1],ready));
  services_ready = true;
  InternalFS.write_ok = false;
  for (unsigned tries = 0; tries < 3; ++tries) assert(!confirm());
  assert(phase == MOTA_ROLLBACK_RUNNING && mota_rollback_watchdog_wait(phase));
  assert(ota_read_boot_slots(read) && matches_trial(read[0],read[1],ready));
  // Bootloader restores pinned A after watchdog expiry. Its watchdog can be
  // serviced even if the catalog remains read-only.
  phase = MOTA_ROLLBACK_FAILED;
  services_ready = false; // Catalog repair after rollback must still run.
  assert(confirm() && !mota_rollback_watchdog_wait(phase));
  auto restored = read_rollback_page(dual_boot_page());
  assert(mota_slot_trial_terminal(&restored));

  InternalFS.write_ok = true;
  services_ready = true;
  phase = MOTA_ROLLBACK_RUNNING;
  allow_phase = false;
  assert(!confirm() && phase == MOTA_ROLLBACK_RUNNING);
  assert(ota_read_boot_slots(read) && matches_trial(read[1],read[0],ready));
  phase = MOTA_ROLLBACK_FAILED; // reboot after rename but before health confirmation
  assert(confirm() && ota_read_boot_slots(read) && matches_trial(read[0],read[1],ready));

  phase = MOTA_ROLLBACK_RUNNING;
  allow_phase = true;
  assert(confirm() && phase == MOTA_SLOT_PROMOTED && ota_dual_boot_available());
  assert(ota_read_boot_slots(read) && matches_trial(read[1],read[0],ready));
  // The phase word reached flash, but the caller missed completion. Rechecking
  // the durable catalog must finish the same trial without another flash write.
  allow_phase = false;
  assert(confirm() && phase == MOTA_SLOT_PROMOTED);
  const auto promoted = InternalFS.files;
  InternalFS.files = clean;
  assert(!confirm());  // An unpromoted catalog must not satisfy that retry.
  InternalFS.files = promoted;
  allow_phase = true;
  phase = MOTA_ROLLBACK_DONE; // reset after health confirmation but before terminal bit
  assert(!mota_rollback_watchdog_wait(phase) && confirm() && phase == MOTA_SLOT_PROMOTED);
  assert(ota_read_boot_slots(read) && matches_trial(read[1],read[0],ready));
}
