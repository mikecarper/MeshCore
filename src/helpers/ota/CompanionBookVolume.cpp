#include <helpers/CompanionReaderConfig.h>
#if MESH_READER_NOR
#include "CompanionNorFlash.h"
#include <Adafruit_LittleFS.h>
#if defined(USE_TINYUSB)
#include <Adafruit_TinyUSB.h>
#endif
#if defined(MOTA_T1000_MANUAL_SLOTS)
#include "OtaSelf.h"
#include "OtaSlotDeflate.h"
#include "OtaFlashLayout_nrf52.h"
#endif

namespace mesh { namespace ota {
#if defined(MOTA_T1000_MANUAL_SLOTS)
uint32_t measureBookSlotBlock(uint32_t offset, uint32_t size);
#endif
namespace book_nor {
namespace {
nor::Flash reader;
Region region;
BlankScan scan;
bool checked = false, requested = false;
lfs_config config{};
Adafruit_LittleFS volume(&config);
bool mounted = false;

// A Reader operation owns the peripheral only until the USB command or
// local lookup returns. Never retain QSPI across a firmware slot operation.
bool activate() {
  if (reader.isOpen()) return true;
  if (reader.open()) return true;
  reader.close();
  return false;
}
int readBlock(const lfs_config*, lfs_block_t block, lfs_off_t off, void* bytes, lfs_size_t n) {
  uint32_t p;
  return region.address(block, off, n, p) && activate() &&
         reader.read(p, static_cast<uint8_t*>(bytes), n) ? 0 : LFS_ERR_IO;
}
int writeBlock(const lfs_config*, lfs_block_t block, lfs_off_t off, const void* bytes, lfs_size_t n) {
  uint32_t p;
  if (!region.address(block, off, n, p) || !activate()) return LFS_ERR_IO;
  auto* data = static_cast<const uint8_t*>(bytes);
  while (n) {
    const uint32_t count = n < 256 ? n : 256;
    if (!reader.program(p, data, count)) return LFS_ERR_IO;
    n -= count;
    p += count;
    data += count;
  }
  return 0;
}
int eraseBlock(const lfs_config*, lfs_block_t block) {
  return activate() && reader.eraseBook(region, block) ? 0 : LFS_ERR_IO;
}
int syncBlock(const lfs_config*) { return 0; } // program and erase both wait for idle
} // namespace

void sleep() { reader.close(); }

bool checking() {
  return scan.pending() || (scan.complete() && !region.valid());
}

void poll() {
  if (!checking()) return;
#if defined(USE_TINYUSB)
  if (!requested && !tud_mounted()) return;
#else
  if (!requested) return;
#endif
  if (scan.pending()) {
    if (activate()) scan.step(reader);
    else scan.cancel();
    sleep();
    return;
  }
#if !MESH_READER_NOR_2M
  // On an unclaimed chip, size slots using exactly the same block stream
  // as the OTA command, one block per pass, without writing the chip.
  static uint32_t size = 0, offset = 0, packed = 0;
  if (!size) {
    SelfFwInfo info;
    if (!ota_self_firmware(info) || !info.valid || !info.image_len ||
        info.image_len > mota_nrf52_application_ceiling() - mota_nrf52_app_base()) {
      scan.cancel();
      return;
    }
    size = info.image_len;
  }
  uint32_t n = size - offset;
  if (n > MOTA_SLOT_BLOCK_BYTES) n = MOTA_SLOT_BLOCK_BYTES;
  const uint32_t bytes = measureBookSlotBlock(offset, n);
  if (!bytes) { scan.cancel(); return; }
  packed += bytes;
  offset += n;
  if (offset == size) {
    const uint32_t span = t1000_slots::spanForStream(packed);
    if (!span) scan.cancel();
    else region.end = t1000_slots::capacity - 3 * span;
  }
#endif
}

Adafruit_LittleFS* storage(bool probe, bool createVolume, uint32_t& potential) {
  if (mounted) return &volume;
  requested |= probe || createVolume;
  if (!checked) {
    if (!activate()) return nullptr;
    checked = true;
#if MESH_READER_NOR_2M
    region.end = capacity;
    const auto found = inspect(reader, region);
    if (found == State::Unmarked) scan.start(region, false);
#else
    t1000_slots::Layout layout;
    auto state = t1000_slots::inspect(reader, false, &layout);
    if (state == TrackerSlotState::Unchecked) {
      scan.start(region, false);
      return nullptr;
    }
    if (state != TrackerSlotState::Owned) return nullptr;
    region.end = layout.start();
    const auto found = inspect(reader, region);
    if (found == State::Unmarked) scan.start(region, true);
#endif
    if (found != State::Formatted) return nullptr;
  } else {
    if (!scan.complete() || !region.valid()) return nullptr;
    potential = region.end - base - 20 * sector; // include initial LittleFS directory pairs
    if (!createVolume || !activate()) return nullptr;
  }
  config.read = readBlock;
  config.prog = writeBlock;
  config.erase = eraseBlock;
  config.sync = syncBlock;
  config.read_size = config.prog_size = 256;
  config.block_size = sector;
  config.block_count = (region.end - base) / sector;
  config.lookahead = 128;
  if (scan.complete() &&
      !create(reader, scan, region, [] { return volume.format(); })) return nullptr;
  // Failed mounts, including an unreadable directory, are never reformatted.
  mounted = volume.begin();
  return mounted ? &volume : nullptr;
}
} // namespace book_nor
} }
#endif
