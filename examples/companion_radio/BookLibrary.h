#pragma once

#include <helpers/CompanionReaderConfig.h>
#if COMPANION_FEATURE_BOOKS
#include <helpers/IdentityStore.h>
#include "BookPack.h"
#include "ExternalBooks.h"

class DataStore;

namespace mesh {
namespace books {

class Library {
  File* _upload = nullptr;
  FILESYSTEM* _upload_fs = nullptr;
  uint32_t _size = 0, _offset = 0, _crc = 0, _last = 0;
  unsigned _slot = kSlots;
  FILESYSTEM* _catalog_fs = nullptr;
  uint32_t _occupied = 0, _readable = 0, _unread = 0;
  uint32_t _catalog_version = 0, _catalog_retry_at = 0;
#if MESH_EXTERNAL_BOOKS
  media::Handle _writer;
  uint32_t _external = 0, _local = 0;
  bool _mounted = false;
  bool externalSlot(unsigned slot) const {
    return slot < kSlots && (_external & (uint32_t(1) << slot));
  }
  bool selectMedia(bool probe, bool create, uint32_t& potential);
#else
  static bool externalSlot(unsigned) { return false; }
#endif

  void closeUpload();
  void expireUpload();
  bool index(DataStore& store, FILESYSTEM* fs);
  bool removeSlot(FILESYSTEM* fs, unsigned slot);

public:
  bool uploadActive() const { return _upload_fs != nullptr; }
  void abort();
  void invalidateCatalog();
  uint32_t bookSlots(DataStore& store) const;
  uint32_t catalogVersion() const { return _catalog_version; }
  bool book(DataStore& store, unsigned slot, Book& result, bool read_section_titles = false);
  bool chapter(DataStore& store, unsigned slot, unsigned index, Chapter& result);
  bool sectionTitle(DataStore& store, unsigned slot, const Book& book, unsigned index,
                    char (&title)[kSectionTitle]);
  bool passage(DataStore& store, unsigned slot, unsigned index, char (&out)[kPlain + 1]);
  bool command(DataStore& store, const char* input, char* reply, size_t cap);
  void poll(DataStore& store);
};

extern Library library;

}  // namespace books
}  // namespace mesh
#endif
