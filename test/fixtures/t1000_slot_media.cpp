#include "OtaTrackerSlots.h"
#include "OtaT1000SlotLayout.h"
#include "OtaBootSlotHash.h"
#include "OtaStore.h"
#include "slot_upload_checks.h"
#include "OtaSelf.h"
#include "OtaSlotDeflate.h"
#include "OtaTrackerSlotSetup.h"
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <cassert>
#include <algorithm>
#include <vector>

namespace mesh { namespace ota {
static std::vector<uint8_t> bytes(t1000_slots::capacity, 0xff);
static OtaBootSlot catalog[2]{};
static bool present = true;
static bool packedLoader = true;
static uint32_t fullScans = 0, measured = 0, labelsWritten = 0, failReadAt = UINT32_MAX;
static std::vector<uint8_t> image(8225, 0x38);
bool ota_self_firmware(SelfFwInfo& fw) { ++measured; fw.valid = true; fw.image_len = image.size(); return true; }
bool ota_tracker_bootloader_ready() { return true; }
bool ota_t1000_slot_deflate_supported() { return packedLoader; }
static int pagesBeforeFailure = -1;
static unsigned erases = 0;
bool ota_read_boot_slots(OtaBootSlot slots[2]) { memcpy(slots, catalog, sizeof catalog); return true; }
namespace {
struct Flash {
  inline static bool occupied = false;
  bool opened = false;
  bool open() {
    if (occupied || !present) return false;
    occupied = opened = true;
    return true;
  }
  ~Flash() { if (opened) occupied = false; }
  bool identified() const { return present; }
  bool read(uint32_t p, uint8_t* data, uint32_t n) const {
    assert(n && n <= bytes.size() && p <= bytes.size() - n);
    if (p == failReadAt) return false;
    if (p + n == bytes.size()) ++fullScans;
    memcpy(data, &bytes.at(p), n);
    return present;
  }
  bool program(uint32_t p, const uint8_t* data, uint32_t n) {
    if (!present || pagesBeforeFailure == 0) return false;
    if (pagesBeforeFailure > 0) --pagesBeforeFailure;
    if (p == 0) ++labelsWritten;
    assert(n <= 256 && p % 256 + n <= 256);
    for (unsigned i = 0; i < n; ++i) {
      assert((bytes.at(p+i) & data[i]) == data[i]);
      bytes[p+i] = data[i];
    }
    return true;
  }
  bool erase(uint32_t p) {
    assert(p % 4096 == 0 && p >= t1000_slots::first && p <= bytes.size() - 4096);
    ++erases;
    std::fill_n(bytes.begin() + p, 4096, 0xff);
    return present;
  }
};
const uint8_t* runningImage() { return image.data(); }
// Includes production storage selection, saving, validation, and reporting.
#include "t1000_store.inc"

int main(int argc, char** argv) {
  using namespace mesh::ota;
  const uint32_t vectors[] = {0x20010000, mota_nrf52_app_base()+9};
  memcpy(image.data(), vectors, sizeof vectors);
  if (argc == 3) {
    std::ifstream firmware(argv[1], std::ios::binary);
    assert(firmware.is_open());
    image.assign(std::istreambuf_iterator<char>(firmware), {});
    assert(!image.empty());
    assert(t1000_boot_slot_setup().state == TrackerSlotState::Owned);
    OtaBootSlot saved{};
    assert(t1000_boot_slot_store().saveBootSlot(image.data(), image.size(), catalog, saved));
    assert(t1000_boot_slot_store().verifyBootSlot(saved));
    std::ofstream nor(argv[2], std::ios::binary);
    nor.write(reinterpret_cast<const char*>(bytes.data()), bytes.size());
    catalog[0] = saved;
    // Exercise compressed streaming with the entire linked release image and
    // verify that the old image survives every candidate attempt.
    assert(t1000_boot_slot_store().saveBootSlot(image.data(), image.size(), catalog, catalog[1]));
    checkSlotUpload(t1000_boot_slot_store(), catalog, image);
    return nor ? 0 : 1;
  }
  OtaStore& store = t1000_boot_slot_store();
  assert(!store.bootSlotCapacity() && !erases);
  const auto check = t1000_boot_slot_probe(true);
  assert(check.state == TrackerSlotState::Ready && !labelsWritten);
  const uint32_t span = check.slotBytes;
  const uint32_t first = t1000_slots::capacity - 3 * span;
  char reply[160];
  bytes.back() = 0;
  measured = 0;
  assert(handle_tracker_slot_setup("slots setup", reply) && strstr(reply, "state=occupied"));
  bytes.back() = 0xff;
  failReadAt = t1000_slots::capacity - 512;
  assert(handle_tracker_slot_setup("slots setup", reply) && strstr(reply, "state=unavailable"));
  assert(!labelsWritten && !measured);
  failReadAt = UINT32_MAX;
  fullScans = 0;
  assert(handle_tracker_slot_setup("slots setup", reply) && strstr(reply, "state=owned"));
  assert(fullScans == 1 && measured == 1 && labelsWritten == 1);
  assert(handle_tracker_slot_setup("slots setup", reply) && strstr(reply, "state=owned"));
  assert(fullScans == 1 && measured == 1 && labelsWritten == 1);
  assert(span == 65536 && t1000_owned_slots_need_deflate() && store.bootSlotCapacity());
  // Keep the last blocks incompressible to exercise compressed and raw frames,
  // NOR sector boundaries and interruption during a multi-page write.
  uint32_t x = 0x4d75a2e1;
  auto noise = [&]() { x ^= x << 13; x ^= x >> 17; x ^= x << 5; return uint8_t(x); };
  std::generate(image.begin()+2048, image.end(), noise);
  OtaBootSlot next{};
  assert(store.saveBootSlot(image.data(), image.size(), catalog, next));
  catalog[0] = next;
  assert(store.verifyBootSlot(catalog[0]) && next.offset == first && next.media == MOTA_SLOT_MEDIA_T1000_DEFLATE);
  const auto packedBytes = t1000_slots::read32(bytes.data() + first);
  assert(packedBytes < image.size());
  image.back()++;
  assert(store.saveBootSlot(image.data(), image.size(), catalog, next));
  catalog[1] = next;
  assert(t1000_boot_slot_probe(false).free == span);
  assert(store.verifyBootSlot(catalog[1]) && next.offset == first + span);
  checkSlotUpload(store, catalog, image);
  image.back()++;
  pagesBeforeFailure = 1;
  next = {};
  assert(!store.saveBootSlot(image.data(), image.size(), catalog, next) && !next.size);
  assert(store.verifyBootSlot(catalog[0]) && store.verifyBootSlot(catalog[1]));
  pagesBeforeFailure = -1;
  assert(store.saveBootSlot(image.data(), image.size(), catalog, next));
  assert(next.offset == first + 2 * span);
  const uint32_t n = t1000_slots::read32(bytes.data() + next.offset);
  t1000_slots::put32(bytes.data() + next.offset, n + 1); // trailing data inside the declared stream
  assert(!store.verifyBootSlot(next));
  t1000_slots::put32(bytes.data() + next.offset, n);
  bytes[next.offset + 4 + n - 1] ^= 1;
  assert(!store.verifyBootSlot(next));
  const auto writes = erases;
  std::vector<uint8_t> tooLarge(81920);
  std::generate(tooLarge.begin(), tooLarge.end(), noise);
  memcpy(tooLarge.data(), vectors, sizeof vectors);
  assert(!store.saveBootSlot(tooLarge.data(), tooLarge.size(), catalog, next) && erases == writes);
  assert(store.verifyBootSlot(catalog[0]) && store.verifyBootSlot(catalog[1]));
  packedLoader = false;
  assert(!store.bootSlotCapacity() && !store.saveBootSlot(image.data(), image.size(), catalog, next));
  assert(t1000_boot_slot_probe(false).state == TrackerSlotState::Owned);
  packedLoader = true;
  bytes[4096] = 0x24; // foreign filesystem superblock
  assert(!store.saveBootSlot(image.data(), image.size(), catalog, next) && !store.verifyBootSlot(catalog[0]));
  assert(erases == writes);
  present = false;
  assert(!store.bootSlotCapacity() && t1000_boot_slot_setup().state == TrackerSlotState::Unavailable && erases == writes);
  present = true;
  packedLoader = false;
  std::fill(bytes.begin(), bytes.end(), 0xff);
  memcpy(bytes.data(), t1000_slots::owner, 16);
  memset(catalog, 0, sizeof catalog);
  assert(t1000_boot_slot_setup().state == TrackerSlotState::Owned && !t1000_owned_slots_need_deflate());
  assert(store.saveBootSlot(image.data(), image.size(), catalog, next));
  assert(next.offset == t1000_slots::first && next.media == MOTA_SLOT_MEDIA_T1000 && store.verifyBootSlot(next));
  assert(!memcmp(bytes.data() + next.offset, image.data(), image.size()));
}
