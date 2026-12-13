#include "ExternalBooks.h"
#if MESH_EXTERNAL_BOOKS
#include <Arduino.h>
#include <new>

#if defined(OTA_SD_STORE) && defined(NRF52_PLATFORM)
#include <SdFat.h>
#include <helpers/ota/OtaStoreSdNrf52.h>
#define BOOKS_SDFAT 1
#elif defined(HELTEC_TOWER_V2)
#include <SdFat.h>
#include <helpers/ota/OtaSdSpiBusNrf52.h>
#define BOOKS_SDFAT 1
#elif MESH_READER_NOR
#include <Adafruit_LittleFS.h>
#elif defined(SEEED_WIO_TRACKER_L2)
#include <SD_MMC.h>
#else
#include <SD.h>
#if defined(TBEAM_1W) || defined(LILYGO_TDECK)
extern SPIClass& readerCardBus();
#elif defined(TBEAM_SUPREME_SX1262)
#include <helpers/esp32/TBeamBoard.h>
#elif defined(HELTEC_V4_R8_TFT)
#include "target.h"
#endif
#endif

namespace mesh { namespace books { namespace media {
namespace {
#if defined(HELTEC_TOWER_V2) && !defined(OTA_SD_STORE)
using BookFile = FsFile;
SdFs* fs = nullptr;
#elif BOOKS_SDFAT
using BookFile = ota::OtaSdFile;
ota::OtaSdFs* fs = nullptr;
#elif MESH_READER_NOR
using BookFile = Adafruit_LittleFS_Namespace::File;
Adafruit_LittleFS* fs = nullptr;
#elif defined(SEEED_WIO_TRACKER_L2)
using BookFile = fs::File;
fs::SDMMCFS* fs = nullptr;
#else
using BookFile = fs::File;
fs::SDFS* fs = nullptr;

bool mountReaderCard() {
  // Never reassign the radio or display bus. A missing card is optional,
  // and a mount failure must never format it.
#if CARDPUTER_ADV_UI
  return SD.cardType() != CARD_NONE; // initialized by the history store
#elif defined(TBEAM_1W)
  return readerCardBus().bus() && SD.begin(10, readerCardBus());
#elif defined(LILYGO_TDECK)
  return readerCardBus().bus() && SD.begin(39, readerCardBus());
#elif defined(LILYGO_TLORA_PAGER)
  return SPI.bus() && SD.begin(21, SPI);
#elif defined(THINKNODE_M9)
  return SPI.bus() && SD.begin(48, SPI);
#elif defined(HELTEC_V4_R8_TFT)
  return display.readerCardBus().bus() && SD.begin(SDCARD_CS, display.readerCardBus());
#elif defined(TBEAM_SUPREME_SX1262)
  digitalWrite(P_BOARD_IMU_CS, HIGH);
  pinMode(P_BOARD_IMU_CS, OUTPUT);
  SPI.begin(P_BOARD_SPI_SCK, P_BOARD_SPI_MISO, P_BOARD_SPI_MOSI, P_BPARD_SPI_CS);
  return SPI.bus() && SD.begin(P_BPARD_SPI_CS, SPI);
#elif defined(LILYGO_T3S3)
  SPI.begin(14, 2, 11, 13);
  return SPI.bus() && SD.begin(13, SPI);
#else
  return false;
#endif
}
#endif

constexpr char folder[] = "/MCBOOKS";
struct Path {
  char name[20];
  explicit Path(unsigned slot) {
    if (slot == stage) strcpy(name, "/MCBOOKS/ADD.TMP");
    else snprintf(name, sizeof(name), "/MCBOOKS/B%02u.MRB", slot);
  }
};

bool online() {
#if BOOKS_SDFAT && defined(OTA_SD_STORE)
  return fs && ota::companionCard().readerOnline();
#else
  return fs != nullptr;
#endif
}
} // namespace

bool mount(bool probe, bool createVolume, uint32_t& potential) {
  (void)probe; (void)potential;
#if defined(HELTEC_TOWER_V2) && !defined(OTA_SD_STORE)
  if (!fs) {
    static SdFs card;
    ota::ota_sd_prepare_chip_select();
    if (card.begin(SdSpiConfig(OTA_SD_CS_PIN, DEDICATED_SPI, SD_SCK_MHZ(8),
                               &ota::ota_sd_spi_bus()))) fs = &card;
  }
#elif BOOKS_SDFAT
  fs = ota::companionCard().readerVolume();
#elif MESH_READER_NOR
  fs = ota::book_nor::storage(probe, createVolume, potential);
#elif defined(SEEED_WIO_TRACKER_L2)
  if (!fs && SD_MMC.setPins(2, 3, 1) && SD_MMC.begin("/sdcard", true, false)) fs = &SD_MMC;
#else
  if (!fs && mountReaderCard()) fs = &SD;
#endif
  return online() && (!createVolume || fs->exists(folder) || fs->mkdir(folder));
}

uint32_t slots() {
  uint32_t result = 0;
  if (online() && fs->exists(folder)) {
    for (unsigned i = 0; i < stage; ++i)
      if (fs->exists(Path(i).name)) result |= uint32_t(1) << i;
  }
  return result;
}

uint32_t freeBytes(bool uploading) {
  if (!online()) return 0;
#if BOOKS_SDFAT
  const int32_t clusters = fs->vol()->freeClusterCount();
  if (clusters <= 0) return 0;
  const uint64_t free = uint64_t(clusters) * fs->vol()->sectorsPerCluster() * 512;
#elif MESH_READER_NOR
  auto* lfs = fs->_getFS();
  const auto* cfg = lfs->cfg;
  uint32_t used = 0;
  fs->_lockFS();
  const int rc = lfs_traverse(lfs, [](void* n, lfs_block_t) {
    ++*static_cast<uint32_t*>(n);
    return 0;
  }, &used);
  fs->_unlockFS();
  if (rc || !cfg || used >= cfg->block_count) return 0;
  const uint64_t free = (cfg->block_count - used) * cfg->block_size;
#else
  const uint64_t total = fs->totalBytes(), used = fs->usedBytes();
  const uint64_t free = total > used ? total - used : 0;
#endif
  // A power cut may have left most of a large book in the staging file.
  // Inventory is read-only. The next begin replaces that file, so count
  // its bytes as reclaimable unless it belongs to a live upload.
  uint64_t available = free;
  if (!uploading && fs->exists(Path(stage).name)) {
    Handle partial;
    if (partial.open(stage)) {
      available += partial.size();
      partial.close();
    }
  }
  // Leave room for allocation, the directory and filesystem metadata.
  const uint32_t reserve = 64 * 1024;
  if (available <= reserve) return 0;
  return available - reserve > UINT32_MAX ? UINT32_MAX : uint32_t(available - reserve);
}

bool remove(unsigned slot) {
  return online() && slot <= stage && fs->remove(Path(slot).name);
}

bool publish(unsigned slot) {
  if (!online() || slot >= stage) return false;
  Path dest(slot);
  return !fs->exists(dest.name) && fs->rename(Path(stage).name, dest.name);
}

bool Handle::open(unsigned slot, bool write) {
  if (file || !online() || slot > stage || (write && slot != stage)) return false;
  Path path(slot);
  if (write && fs->exists(path.name) && !remove(stage)) return false;
#if BOOKS_SDFAT
  auto* f = new (std::nothrow) BookFile();
  if (!f || !f->open(fs->vol(), path.name, write ? (O_RDWR | O_CREAT | O_EXCL) : O_RDONLY)
      || f->isDir()) {
    if (f) { f->close(); delete f; }
    return false;
  }
#else
#if MESH_READER_NOR
  auto mode = write ? Adafruit_LittleFS_Namespace::FILE_O_WRITE : Adafruit_LittleFS_Namespace::FILE_O_READ;
#else
  auto mode = write ? "w" : "r";
#endif
  auto* f = new (std::nothrow) BookFile(fs->open(path.name, mode));
  if (!f || !*f || f->isDirectory()) {
    if (f) { f->close(); delete f; }
    return false;
  }
#endif
  file = f;
  return true;
}

uint32_t Handle::size() const {
#if BOOKS_SDFAT
  return file && online() ? static_cast<BookFile*>(file)->fileSize() : 0;
#else
  return file && online() ? static_cast<BookFile*>(file)->size() : 0;
#endif
}

bool Handle::read(uint32_t offset, uint8_t* out, size_t n) const {
  auto* f = static_cast<BookFile*>(file);
  if (!f || !online()) return false;
#if BOOKS_SDFAT
  return f->seekSet(offset) && f->read(out, n) == int(n);
#else
  return f->seek(offset) && f->read(out, n) == int(n);
#endif
}

bool Handle::append(const uint8_t* data, size_t n) {
  return file && online() && static_cast<BookFile*>(file)->write(data, n) == n;
}

bool Handle::close() {
  auto* f = static_cast<BookFile*>(file);
  file = nullptr;
  if (!f) return true;
  bool ok = online();
#if BOOKS_SDFAT
  if (ok) ok = f->close();
#else
  f->close();
#endif
  delete f;
  return ok;
}

} } }
#endif
