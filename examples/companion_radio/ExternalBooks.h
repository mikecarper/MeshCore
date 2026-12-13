#pragma once
#include <helpers/CompanionReaderConfig.h>
#include <stdint.h>
#include <stddef.h>

#if defined(ESP32_PLATFORM) && (defined(TBEAM_1W) || defined(TBEAM_SUPREME_SX1262) || \
    defined(LILYGO_T3S3) || defined(LILYGO_TDECK) || defined(LILYGO_TLORA_PAGER) || \
    defined(THINKNODE_M9) || defined(SEEED_WIO_TRACKER_L2) || defined(HELTEC_V4_R8_TFT))
#define MESH_READER_SD 1
#endif

// Ordinary nRF52 QSPI targets already mount their external user volume as
// readerFS(). Only boards with a separate book medium need a second catalog.
#if COMPANION_FEATURE_BOOKS && ((defined(NRF52_PLATFORM) && \
    (MESH_READER_NOR || \
     defined(OTA_SD_STORE) || defined(HELTEC_TOWER_V2))) || \
    (defined(ESP32_PLATFORM) && (defined(MESH_READER_SD) || CARDPUTER_ADV_UI)))
#define MESH_EXTERNAL_BOOKS 1

#if MESH_READER_NOR
class Adafruit_LittleFS;
namespace mesh { namespace ota { namespace book_nor {
Adafruit_LittleFS* storage(bool probe, bool createVolume, uint32_t& potential);
bool checking();
void poll();
void sleep();
} } }
#endif

namespace mesh { namespace books { namespace media {

struct Access {
#if MESH_READER_NOR
  ~Access() { ota::book_nor::sleep(); }
#else
  ~Access() {}
#endif
};

bool mount(bool probe, bool createVolume, uint32_t& potential);
uint32_t slots();
uint32_t freeBytes(bool uploading = false);
bool remove(unsigned slot);
constexpr unsigned stage = 32;

struct Handle {
  void* file = nullptr;
  bool open(unsigned slot, bool write = false);
  uint32_t size() const;
  bool read(uint32_t offset, uint8_t* out, size_t n) const;
  bool append(const uint8_t* data, size_t n);
  bool close();
};
bool publish(unsigned slot);

} } }
#else
#define MESH_EXTERNAL_BOOKS 0
#endif
