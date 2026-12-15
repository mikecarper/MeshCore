#include "OtaExternalSlot.h"
#include "OtaStore.h"
#include "slot_upload_checks.h"
#include "SdFat.h"
#include <cassert>
#include <algorithm>
#include <fstream>
#include <iterator>
#include <vector>

namespace mesh { namespace ota {
static OtaBootSlot journal[2] = {};
static bool journal_ok = true;
static bool compression = false;
bool ota_external_slot_deflate_supported() { return compression; }
bool ota_read_boot_slots(OtaBootSlot slots[2]) {
  memcpy(slots, journal, sizeof journal);
  return journal_ok;
}

struct OtaStoreQspiNrf52 {
  class SlotWriter;
  uint32_t uploadFloor = 0;
  OtaSlotUpload* beginBootSlotUpload(uint32_t, const OtaBootSlot[2]);
  static const uint32_t PAGE = 4096;
  uint32_t _flash_size = 2 * 1024 * 1024, floor = _flash_size / 4u;
  int writes_left = 10000;
  std::vector<uint8_t> bytes = std::vector<uint8_t>(_flash_size, 0xFF);
  bool ensureFlash() { return true; }
  void releaseFlash() {}
  uint32_t bootSlotFloor() const { return floor; }
  uint32_t qspiBootMedia() const { return GPREGRET2_OTA_STAGE_QSPI; }
  bool rawErasePage(uint32_t p) { assert(!(p%PAGE)); std::fill_n(&bytes.at(p), PAGE, 0xFF); return true; }
  bool rawWrite(uint32_t p, const uint8_t* image, uint32_t n) {
    if (!writes_left--) return false;
    std::copy_n(image, n, &bytes.at(p)); return true;
  }
  bool rawRead(uint32_t p, uint8_t* b, uint32_t n) { std::copy_n(&bytes.at(p), n, b); return true; }
  uint32_t stagingLimit();
  bool _data_dirty = false;
  uint32_t _data_page_index = 1;
  static constexpr uint32_t INVALID_PAGE = 0xffffffffu;
  uint8_t _data_page[PAGE + 2]{};
  ExternalSlotBuffers* slotScratch();
  bool rawSlotAreaAvailable();
  bool claimSlot(uint32_t base, uint32_t bytes);
  bool writeSlotBytes(uint32_t base, uint32_t pos, const uint8_t* data, uint32_t len);
  bool bootSlotPresent(const OtaBootSlot&);
  uint32_t bootSlotCapacity();
  bool saveBootSlot(const uint8_t*, uint32_t, const OtaBootSlot[2], OtaBootSlot&);
  bool verifyBootSlot(const OtaBootSlot&);
};
using OtaSdFile = FsFile;
struct OtaStoreSdNrf52 {
  class SlotWriter;
  ExternalSlotBuffers* _slot_scratch = nullptr;
  bool uploading = false;
  bool allocateSlotFile(OtaSdFile&, const char*, uint32_t, const OtaBootSlot[2], uint32_t&);
  OtaSlotUpload* beginBootSlotUpload(uint32_t, const OtaBootSlot[2]);
  SdFs card;
  SdFs* _sd = &card;
  uint32_t _first_sector = 0, _allocated_sectors = 0;
  bool mount() { return sd_test::medium.connected; }
  bool busAccessAllowed() { return mount(); }
  bool bootSlotPresent(const OtaBootSlot&);
  bool checkBootSlot(const OtaBootSlot&, bool);
  uint32_t bootSlotCapacity();
  bool saveBootSlot(const uint8_t*, uint32_t, const OtaBootSlot[2], OtaBootSlot&);
  bool verifyBootSlot(const OtaBootSlot&);
};
#include "media.inc"
}}

int main(int argc, char** argv) {
  using namespace mesh::ota;
  OtaStoreQspiNrf52 nor;
  std::vector<uint8_t> image(10003, 0xAB);
  uint32_t vectors[] = {0x2003FFF8u, mota_nrf52_app_base() + 0x101u};
  memcpy(image.data(), vectors, sizeof(vectors));
  OtaBootSlot scratch = {};
  for (const auto pos : {40u, 4096u + 40u}) {
    memcpy(&nor.bytes[pos], "littlefs", 8);
    assert(!nor.stagingLimit());
    assert(!nor.saveBootSlot(image.data(), image.size(), journal, scratch));
    assert(nor.writes_left == 10000);
    memset(&nor.bytes[pos], 0xff, 8);
  }
  assert(nor.stagingLimit() == nor._flash_size);
  nor._data_page_index = 1;
  nor._data_dirty = true;
  assert(!nor.saveBootSlot(image.data(), image.size(), journal, scratch));
  assert(nor._data_page_index == 1);
  nor._data_dirty = false;
  assert(nor.saveBootSlot(image.data(), image.size(), journal, journal[0]));
  assert(nor._data_page_index == nor.INVALID_PAGE);
  image.back()++;
  assert(nor.saveBootSlot(image.data(), image.size(), journal, journal[1]));
  assert(nor.stagingLimit() == journal[1].offset - 4096);
  nor.writes_left = 1;
  assert(!nor.saveBootSlot(image.data(), image.size(), journal, scratch));
  assert(!scratch.size && nor.verifyBootSlot(journal[0]) && nor.verifyBootSlot(journal[1]));
  nor.writes_left = 500;
  checkSlotUpload(nor, journal, image);
  {
    std::unique_ptr<OtaSlotUpload> writer(nor.beginBootSlotUpload(image.size(), journal));
    assert(writer && writer->append(image.data(), image.size()));
    assert(nor.stagingLimit() == nor.uploadFloor - 4096 && nor.uploadFloor < journal[1].offset);
    nor.bytes[nor.uploadFloor + 4070] ^= 1; // persisted data differs from what arrived over BLE
    assert(!writer->finish(journal[1].sha256, scratch) && !scratch.size);
    assert(nor.verifyBootSlot(journal[0]) && nor.verifyBootSlot(journal[1]));
  }
  nor.writes_left = 100;
  assert(nor.saveBootSlot(image.data(), image.size(), journal, scratch));
  assert(scratch.offset < journal[1].offset);
  nor.bytes[scratch.offset + scratch.size - 1] ^= 1;
  assert(nor.bootSlotPresent(scratch));
  assert(!nor.verifyBootSlot(scratch));
  journal[1].media = GPREGRET2_OTA_STAGE_HEADER_W25;
  assert(!nor.verifyBootSlot(journal[1]) && nor.stagingLimit() == journal[1].offset - 4096);
  journal_ok = false;
  assert(!nor.stagingLimit());
  journal_ok = true;
  nor.floor = journal[1].offset;
  assert(!nor.saveBootSlot(image.data(), image.size(), journal, scratch));
  memset(journal, 0, sizeof journal);

  nor.floor = nor._flash_size / 4;
  std::fill(nor.bytes.begin(), nor.bytes.end(), 0xff);
  nor.bytes.back() = 0x35; // Unclaimed data on another card.
  assert(!nor.saveBootSlot(image.data(), image.size(), journal, scratch));
  assert(nor.bytes.back() == 0x35);
  nor.bytes.back() = 0xff;
  nor.writes_left = 10000;
  assert(nor.saveBootSlot(image.data(), image.size(), journal, journal[0]));
  compression = true;
  assert(nor.saveBootSlot(image.data(), image.size(), journal, journal[1]));
  assert(boot_slot_storage_bytes(journal[1]) < image.size());
  assert(journal[1].offset + 8192 == journal[0].offset);
  assert(!memcmp(journal[1].sha256, journal[0].sha256, 32));
  checkSlotUpload(nor, journal, image);
  scratch = journal[1];
  scratch.media -= 256;
  assert(!nor.verifyBootSlot(scratch));
  scratch.media += 512;
  assert(!nor.verifyBootSlot(scratch));
  // Set aside a clean spare run after exercising a larger streamed allocation.
  std::fill(nor.bytes.begin(), nor.bytes.begin() + journal[1].offset - 4096, 0xff);
  nor.floor = journal[1].offset - 12288;
  // Only one page left. Compressed snapshots and streams can still fit.
  assert(nor.saveBootSlot(image.data(), image.size(), journal, scratch));
  checkSlotUpload(nor, journal, image);
  nor.bytes[journal[1].offset] = nor.bytes[journal[1].offset + 1] = 0;
  assert(!nor.verifyBootSlot(journal[1]) && nor.verifyBootSlot(journal[0]));
  compression = false;
  memset(journal, 0, sizeof journal);

  OtaStoreSdNrf52 sd;
  if (argc == 2) {
    std::ifstream firmware(argv[1], std::ios::binary);
    assert(firmware.is_open());
    image.assign(std::istreambuf_iterator<char>(firmware), {});
    assert(!image.empty());
  }
  assert(sd.saveBootSlot(image.data(), image.size(), journal, journal[0]));
  image.back()++;
  assert(sd.saveBootSlot(image.data(), image.size(), journal, journal[1]));
  assert(sd.verifyBootSlot(journal[0]) && sd.verifyBootSlot(journal[1]));
  checkSlotUpload(sd, journal, image);
  {
    std::unique_ptr<OtaSlotUpload> writer(sd.beginBootSlotUpload(image.size(), journal));
    assert(writer);
    ++sd_test::medium.card_id;
    assert(!writer->append(image.data(), 2048));
    --sd_test::medium.card_id;
    assert(sd.verifyBootSlot(journal[0]) && sd.verifyBootSlot(journal[1]));
  }
  sd_test::medium.file_sync_ok = false;
  scratch = {};
  assert(!sd.saveBootSlot(image.data(), image.size(), journal, scratch) && !scratch.size);
  assert(sd.verifyBootSlot(journal[0]) && sd.verifyBootSlot(journal[1]));
  sd_test::medium.file_sync_ok = true;
  assert(sd.saveBootSlot(image.data(), image.size(), journal, scratch));
  assert(scratch.offset != journal[0].offset && scratch.offset != journal[1].offset);
  sd_test::medium.nodes.at("/meshcore-boot/image2.bin").bytes.back() ^= 1;
  assert(sd.bootSlotPresent(scratch));
  assert(!sd.verifyBootSlot(scratch));
  compression = true;
  ExternalSlotBuffers sd_scratch;
  sd._slot_scratch = &sd_scratch;
  const size_t last = (image.size() - 1) % MOTA_SLOT_BLOCK_BYTES + 1;
  memset(sd_scratch.plain, ~image.back(), sizeof(sd_scratch.plain));
  assert(sd.saveBootSlot(image.data(), image.size(), journal, scratch));
  assert(boot_slot_storage_bytes(scratch) < image.size());
  assert(sd_test::medium.nodes.at("/meshcore-boot/image2.bin").bytes.size() == boot_slot_storage_bytes(scratch));
  assert(!memcmp(sd_scratch.plain, image.data() + image.size() - last, last));
  memset(sd_scratch.plain, ~image.back(), sizeof(sd_scratch.plain));
  assert(sd.verifyBootSlot(scratch));
  assert(!memcmp(sd_scratch.plain, image.data() + image.size() - last, last));
  sd._slot_scratch = nullptr; // Standalone SD and streaming operations use the heap.
  journal[1] = scratch;
  checkSlotUpload(sd, journal, image);
  assert(sd_test::medium.nodes.at("/meshcore-boot/image1.bin").bytes.size() == boot_slot_storage_bytes(scratch));
  compression = false;
  assert(!sd.verifyBootSlot(scratch) && sd.verifyBootSlot(journal[0]));
  compression = true;
  sd_test::medium.nodes.at("/meshcore-boot/image0.bin").first_sector++;
  assert(!sd.verifyBootSlot(journal[0]));
  sd_test::medium.connected = false;
  assert(!sd.bootSlotCapacity() && !sd.verifyBootSlot(journal[1]));
}
