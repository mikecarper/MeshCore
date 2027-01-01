#include <cassert>
#include <cstdio>
#include <cstring>
#include "OtaDualBoot.h"
#if defined(MOTA_BOOT_SLOTS_SUPPORTED) != EXPECT_SLOTS
#error Incorrect capability for the selected board configuration
#endif

namespace mesh {
struct MainBoard { bool busy = false; bool isOTAUpdateRunning() const { return busy; } };
struct Utils {
  static void toHex(char* out, const uint8_t* bytes, size_t n) {
    for (size_t i = 0; i < n; ++i) std::sprintf(out + 2*i, "%02X", bytes[i]);
  }
  static bool fromHex(uint8_t* out, size_t n, const char* s) {
    for (size_t i = 0; i < n; ++i) {
      unsigned val;
      if (std::sscanf(s + 2*i, "%2x", &val) != 1) return false;
      out[i] = val;
    }
    return true;
  }
};
namespace ota {
enum { OTA_BL_STORAGE_QSPI = 1, OTA_BL_STORAGE_SD = 2 };
struct Caps { bool present = true; int storage_flags = 3; };
struct OtaManager {
  enum State { IDLE, COMPLETE, FAILED, FETCHING } state = IDLE;
  State fetchState() const { return state; }
  bool pendingServeJobs() const { return false; }
  bool pendingManifestJobs() const { return false; }
};
static bool eligible = true, journal_ok = true, incompatible = false, publish_ok = true, arm_ok = true;
static unsigned writes, arms, verifies;
static char next_slot;
static constexpr size_t bytes = 256;
static uint8_t running = 0x12;
static OtaBootSlot slots[2] = {};
static unsigned setups;
bool ota_dual_boot_prepare_journal() { ++setups; return eligible && journal_ok; }
bool ota_dual_boot_available() { return eligible && !next_slot; }
bool ota_dual_boot_catalog_incompatible() { return incompatible; }
bool ota_read_boot_slots(OtaBootSlot out[2]) {
  memcpy(out, slots, sizeof(slots)); return journal_ok;
}
bool ota_dual_boot_next(char& next) {
  next = next_slot;
  return eligible && journal_ok;
}
bool ota_dual_boot_set_next(char slot, uint32_t size, const uint8_t hash[32]) {
  assert(size == bytes && hash[0] == running);
  if (!arm_ok) return false;
  next_slot = slots[slot - 'A'].sha256[0] == running ? 0 : slot;
  return true;
}
bool ota_dual_boot_load(char id, OtaBootSlot& out) {
  out = slots[id - 'A']; return journal_ok;
}
bool ota_dual_boot_live(uint32_t& size, uint8_t hash[32]) {
  size = bytes; memset(hash, running, 32); return true;
}
bool ota_dual_boot_save(char id, const OtaBootSlot& value) {
  if (!publish_ok) return false;
  slots[id - 'A'] = value;
  return true;
}
bool ota_dual_boot_arm(const OtaBootSlot& slot, uint32_t size, const uint8_t hash[32]) {
  assert(size == bytes && hash[0] == running && slot.sha256[0] != running);
  ++arms; return arm_ok;
}
struct OtaStore {
  int media = OTA_BL_STORAGE_QSPI;
  unsigned staged = 0, corrupt = 0, capacity = bytes;
  bool present = true;
  unsigned staged_size() const { return staged; }
  bool selectStorage() const { return media != 0; }
  bool usesExternalStore() const { return media == OTA_BL_STORAGE_SD; }
  bool usesQspi() const { return media == OTA_BL_STORAGE_QSPI; }
  bool usesSd() const { return media == OTA_BL_STORAGE_SD; }
  OtaStore& externalStore() { return *this; }
  OtaStore& sdStore() { return *this; }
  unsigned bootSlotCapacity() { return media ? capacity : 0; }
  bool bootSlotPresent(const OtaBootSlot& slot) { return present && slot.media == (unsigned)media; }
  bool verifyBootSlot(const OtaBootSlot& slot) {
    ++verifies; return slot.media == (unsigned)media && corrupt != slot.sha256[0];
  }
  bool saveBootSlot(const uint8_t* image, uint32_t size, const OtaBootSlot[2], OtaBootSlot& out) {
    assert(image == reinterpret_cast<const uint8_t*>(uintptr_t(mota_nrf52_app_base())) && size == bytes);
    ++writes; out.size = bytes; out.media = media; memset(out.sha256, running, 32); return true;
  }
};
struct OtaContext {
  OtaManager manager;
  OtaStore fetch_store, sd_archive_store;
  OtaStore& sdStagingStore() {
#ifdef OTA_SEEDER_ONLY
    return sd_archive_store;
#else
    return fetch_store;
#endif
  }
  Caps caps;
  bool apply_pending = false, bootloader_apply_pending = false, folder_active = false;
  unsigned apply_at = 0, apply_hard = 0, serve_expected = 0;
  Caps bootloaderAppCaps() const { return caps; }
  bool sdCacheFetching() const { return false; }
  void prepareTowerStorage() {}
};
static OtaContext context;
static unsigned acquires;
bool ota_acquire_context(char*, size_t) { ++acquires; return true; }
OtaContext& ota_ctx() { return context; }
#ifdef MOTA_TRACKER_SLOTS
enum class TrackerSlotState { Owned };
struct TrackerReport { TrackerSlotState state; };
TrackerReport tracker_slot_report(bool) { return {TrackerSlotState::Owned}; }
bool handle_tracker_slot_setup(const char*, char*) { return false; }
OtaStore* x1_boot_slot_store() { return &context.fetch_store; }
OtaStore& t1000_boot_slot_store() { return context.fetch_store; }
bool t1000_owned_slots_need_deflate() { return true; }
bool ota_t1000_slot_deflate_supported() { return true; }
#endif
// PRODUCTION
} }
using namespace mesh::ota;
int main() {
#ifdef MOTA_BOOT_SLOTS_SUPPORTED
  OtaContext& c = context;
  mesh::MainBoard board;
  char reply[160];
  auto check = [&](const char* command, const char* expected) {
    handle_boot_slots(command, reply, c, board); assert(!strcmp(reply, expected));
  };
  auto setting = [&](const char* command, const char* expected) {
    assert(handle_boot_slot_setting(command, board, reply, sizeof(reply), true, false));
    assert(!strcmp(reply, expected));
  };
#if defined(OTA_SD_STORE)
  OtaStore& medium = c.sdStagingStore();
  medium.media = OTA_BL_STORAGE_SD;
#else
  OtaStore& medium = c.fetch_store;
#endif
  assert(is_manual_boot_slot_command("ota  slots"));
  assert(is_manual_boot_slot_command("ota slot save A"));
  assert(is_manual_boot_slot_command("ota boot A 12121212"));
  assert(!is_manual_boot_slot_command("ota bootloader status"));
  assert(!is_manual_boot_slot_command("ota ls"));
  assert(!handle_boot_slot_setting("get boot.slotting", board, reply, sizeof(reply), true, false));
  setting("get boot.slot", "> running=unknown next=unknown app0=missing app1=missing");
  setting("get boot.slot A", "Error: use get boot.slot");
  setting("set boot.slot", "Error: use set boot.slot app0|app1");
  setting("set boot.slot app2", "Error: use set boot.slot app0|app1");
  setting("set boot.slot app0 extra", "Error: use set boot.slot app0|app1");
  assert(handle_boot_slot_setting("set boot.slot B", board, reply, sizeof(reply), false, false));
  assert(!strcmp(reply, "ERR local transport only") && !acquires);
  assert(handle_boot_slot_setting("set boot.slot B", board, reply, sizeof(reply), true, true));
  assert(!strcmp(reply, "ERR OTA busy or staged") && !acquires);
  check("slots", "DUALBOOT1 active=- a=- b=-");
  assert(!setups);
#ifndef MOTA_TRACKER_SLOTS
  check("slots setup", "OK journal ready");
#endif
  eligible = false;
#ifndef MOTA_TRACKER_SLOTS
  check("slots setup", "ERR boot journal unavailable");
#endif
  check("slots", "DUALBOOT1 unavailable");
  eligible = true;
  journal_ok = false;
  check("slots", "DUALBOOT1 unavailable");
  incompatible = true;
  check("slots", "DUALBOOT1 unavailable layout");
  incompatible = false;
  journal_ok = true;
  board.busy = true;
  check("slots setup", "ERR OTA busy or staged");
#ifndef MOTA_TRACKER_SLOTS
  assert(setups == 2);
#endif
  check("slot save A", "ERR OTA busy or staged");
  board.busy = false;
  c.fetch_store.staged = 8;
  check("slot save A", "ERR OTA busy or staged");
  c.fetch_store.staged = 0;
  check("boot A 01234xyz", "ERR use ota slots, ota slot save A|B, or ota boot A|B <8-hex hash>");
  assert(!writes && !arms);
  check("slot save A", "OK saved");
  check("slot save A", "OK saved");
  setting("set boot.slot app1", "ERR slot changed or empty");
  assert(writes == 1);
  check("slots", "DUALBOOT1 active=A a=12121212 b=-");
  running = 0x34;
  check("boot A 12121212", "ERR save the running firmware to the other slot first");
  publish_ok = false;
  check("slot save B", "ERR could not save and verify firmware");
  check("slots", "DUALBOOT1 active=- a=12121212 b=-");
  publish_ok = true;
  check("slot save B", "OK saved");
  check("slots", "DUALBOOT1 active=B a=12121212 b=34343434");
  setting("get boot.slot", "> running=app1 next=app1 app0=0K app1=0K");
  medium.corrupt = 0x12;
  setting("set boot.slot app0", "ERR could not verify or select saved firmware");
  assert(!next_slot);
  medium.corrupt = running;
  setting("set boot.slot app0", "ERR save the running firmware to the other slot first");
  medium.corrupt = 0;
  arm_ok = false;
  setting("set boot.slot app0", "ERR could not verify or select saved firmware");
  arm_ok = true;
  setting("set boot.slot\tapp0", "OK - boot.slot app0; reboot to apply");
  assert(next_slot == 'A' && !ota_dual_boot_available() && !arms && !c.apply_pending);
  setting("set boot.slot A", "OK - boot.slot app0; reboot to apply");
  c.fetch_store.staged = 8;
  board.busy = true;
  setting("get boot.slot", "> running=app1 next=app0 app0=0K app1=0K");
  setting("set boot.slot B", "ERR OTA busy or staged");
  check("slot save A", "ERR OTA busy or staged");
  c.fetch_store.staged = 0;
  board.busy = false;
  setting("set boot.slot B", "OK - boot.slot app1; reboot to apply");
  assert(!next_slot && !c.apply_pending && !arms);
  setting("set boot.slot app1", "OK - boot.slot app1; reboot to apply");
  journal_ok = false;
  setting("get boot.slot", "> running=unknown next=unknown app0=unknown app1=unknown");
  setting("set boot.slot app0", "ERR boot selection unavailable");
  journal_ok = true;
  medium.present = false;
  check("slots", "DUALBOOT1 active=- a=- b=-");
  medium.present = true;
  medium.capacity = 0;
  check("slots", "DUALBOOT1 active=B a=12121212 b=34343434");
  check("boot A 12345678", "ERR slot changed or empty");
  medium.corrupt = running;
  check("boot A 12121212", "ERR save the running firmware to the other slot first");
  check("slots", "DUALBOOT1 active=- a=12121212 b=-");
  medium.corrupt = 0x12;
  check("boot A 12121212", "ERR could not verify or select saved firmware");
  check("slots", "DUALBOOT1 active=B a=- b=34343434");
  assert(!arms && !c.apply_pending);
  medium.corrupt = 0;
  check("boot A 12121212", "OK rebooting");
  assert(arms == 1 && c.apply_pending && !c.bootloader_apply_pending);
  check("boot A 12121212", "ERR OTA busy or staged");
  c.apply_pending = false; running = 0x12;
  check("boot B 34343434", "OK rebooting");
#endif
}
