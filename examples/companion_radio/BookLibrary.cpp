#include "BookLibrary.h"
#if COMPANION_FEATURE_BOOKS
#include "DataStore.h"
#include <helpers/FileRead.h>
#include <helpers/ota/tinf/tinf.h>
#include <new>

namespace mesh {
namespace books {

Library library;
static constexpr const char* kStage = "/rdb-stage";

static void pathFor(unsigned slot, char (&path)[9]) {
  snprintf(path, sizeof(path), "/rdb-%02u", slot % kSlots);
}

static File openBook(DataStore& store, unsigned slot) {
  char path[9];
  pathFor(slot, path);
  FILESYSTEM* fs = store.readerFS();
  if (!fs || slot >= kSlots) return emptyFile(fs);
  // A missing SPIFFS path can open as a virtual directory.
  File file = fs->open(path);
  if (file && file.isDirectory()) file.close();
  return file;
}

// Own exactly one file. Pack helpers borrow this object by reference.
struct ReadFile {
#if MESH_EXTERNAL_BOOKS
  media::Access access;
  media::Handle external;
#endif
  mutable File file;
  ReadFile(DataStore& store, unsigned slot, bool useExternal, bool staged = false)
      : file(useExternal ? emptyFile(store.readerFS()) :
             staged ? openFileRead(store.readerFS(), kStage) : openBook(store, slot)) {
#if MESH_EXTERNAL_BOOKS
    if (useExternal) external.open(staged ? media::stage : slot);
#endif
  }
  ReadFile(const ReadFile&) = delete;
  ReadFile& operator=(const ReadFile&) = delete;
  ~ReadFile() { close(); }
  bool close() {
#if MESH_EXTERNAL_BOOKS
    if (external.file) return external.close();
#endif
    if (file) file.close();
    return true;
  }
  explicit operator bool() const {
#if MESH_EXTERNAL_BOOKS
    if (external.file) return true;
#endif
    return bool(file);
  }
  uint32_t size() const {
#if MESH_EXTERNAL_BOOKS
    if (external.file) return external.size();
#endif
    return file.size();
  }
  bool operator()(uint32_t offset, uint8_t* out, size_t n) const {
#if MESH_EXTERNAL_BOOKS
    if (external.file) return external.read(offset, out, n);
#endif
    return file.seek(offset) && file.read(out, n) == int(n);
  }
};

#if MESH_EXTERNAL_BOOKS
// Keep the original slot numbers. A book already in internal storage takes
// precedence over a card inserted later with the same slot occupied.
bool Library::selectMedia(bool probe, bool create, uint32_t& potential) {
  if (_mounted && !create) return true;
  const bool connected = media::mount(probe, create, potential);
  if (connected != _mounted) {
    _mounted = connected;
    _external = connected ? media::slots() & ~_local : 0;
    _occupied = _local | _external;
    _readable &= _local;
    _unread = _occupied & ~_readable;
    ++_catalog_version;
  }
  return connected;
}
#endif

bool Library::book(DataStore& store, unsigned slot, Book& result, bool read_section_titles) {
  ReadFile read(store, slot, externalSlot(slot));
  if (!read) return false;
  const bool ok = header(read, read.size(), result);
  if (ok && read_section_titles) result.section_titles = sectionTitlesStart(read, result);
  return ok;
}

bool Library::chapter(DataStore& store, unsigned slot, unsigned index, Chapter& result) {
  ReadFile read(store, slot, externalSlot(slot));
  Book book;
  if (!read) return false;
  const bool ok = header(read, read.size(), book) && chapterAt(read, book, index, result);
  return ok;
}

bool Library::sectionTitle(DataStore& store, unsigned slot, const Book& book, unsigned index,
                           char (&title)[kSectionTitle]) {
  if (!book.section_titles || index >= book.passages) return false;
  ReadFile read(store, slot, externalSlot(slot));
  if (!read) return false;
  const bool ok = sectionTitleAt(read, book, index, title);
  return ok;
}

bool Library::passage(DataStore& store, unsigned slot, unsigned index, char (&out)[kPlain + 1]) {
  ReadFile read(store, slot, externalSlot(slot));
  Book book;
  Passage passage;
  uint8_t compressed[kPacked];
  if (!read) return false;
  const bool ok = header(read, read.size(), book) && passageAt(read, book, index, passage)
      && read(passage.offset, compressed, passage.packed);
  read.close();
  if (!ok) return false;
  unsigned plain = passage.plain;
  if (tinf_uncompress_exact(out, &plain, compressed, passage.packed) != TINF_OK
      || plain != passage.plain || out[plain - 1] != 0
      || (passage.start && out[passage.start - 1] != 0) || !out[passage.start]) return false;
  if (passage.start) memmove(out, out + passage.start, strlen(out + passage.start) + 1);
  return true;
}

void Library::closeUpload() {
  if (_upload) { _upload->close(); delete _upload; _upload = nullptr; }
}

void Library::abort() {
#if MESH_EXTERNAL_BOOKS
  media::Access access;
  if (_writer.file) {
    _writer.close();
    media::remove(media::stage);
    _upload_fs = nullptr;
    return;
  }
#endif
  closeUpload();
  if (_upload_fs) _upload_fs->remove(kStage);
  _upload_fs = nullptr;
}

void Library::expireUpload() {
  if (_upload_fs && uint32_t(millis() - _last) >= 20000) abort();
}

static uint32_t slotBit(const char* name) {
  if (*name == '/') ++name;
  if (strncmp(name, "rdb-", 4) || name[4] < '0' || name[4] > '9'
      || name[5] < '0' || name[5] > '9' || (name[6] && name[6] != '/')) return 0;
  const unsigned slot = (name[4] - '0') * 10 + name[5] - '0';
  return slot < kSlots ? uint32_t(1) << slot : 0;
}

void Library::invalidateCatalog() {
#if MESH_EXTERNAL_BOOKS
  _external = _local = 0;
  _mounted = false;
#endif
  _catalog_fs = nullptr;
  _occupied = _readable = _unread = 0;
  _catalog_retry_at = 0;
  ++_catalog_version;
}

bool Library::index(DataStore& store, FILESYSTEM* fs) {
  if (!fs) return false;
  if (fs == _catalog_fs) return true;
  File root = store.openDirectory(fs, "/");
  if (!root) return false;

  // Each lookup of a missing SPIFFS file can scan the partition. Walk the
  // directory once and leave the individual header reads to poll().
  uint32_t occupied = 0;
#if defined(ESP32_PLATFORM)
  for (String name = root.getNextFileName(); name.length();
       name = root.getNextFileName()) {
    occupied |= slotBit(name.c_str());
  }
#else
  for (File file = root.openNextFile(); file; file = root.openNextFile()) {
    occupied |= slotBit(file.name());
    file.close();
  }
#endif
  root.close();
  _catalog_fs = fs;
  _occupied = _unread = occupied;
  _readable = 0;
  _catalog_retry_at = 0;
#if MESH_EXTERNAL_BOOKS
  media::Access access;
  _mounted = false;
  _local = occupied;
  _external = 0;
  uint32_t unused = 0;
  selectMedia(false, false, unused);
#endif
  ++_catalog_version;
  return true;
}

void Library::poll(DataStore& store) {
  expireUpload();
#if MESH_EXTERNAL_BOOKS && MESH_READER_NOR
  ota::book_nor::poll();
#endif
  FILESYSTEM* fs = store.readerFS();
  if (!fs) return;
  if (fs != _catalog_fs) {
    const uint32_t now = millis();
    if (_catalog_retry_at && int32_t(now - _catalog_retry_at) < 0) return;
    if (!index(store, fs)) {
      _catalog_retry_at = now + 1000;
      return;
    }
  }
  if (!_unread) return;
  const unsigned slot = __builtin_ctz(_unread);
  const uint32_t bit = uint32_t(1) << slot;
  _unread &= ~bit;
  Book entry;
  if (book(store, slot, entry)) {
    _readable |= bit;
    ++_catalog_version;
  }
}

uint32_t Library::bookSlots(DataStore& store) const {
  return store.readerFS() == _catalog_fs ? _readable : 0;
}

bool Library::removeSlot(FILESYSTEM* fs, unsigned slot) {
#if MESH_EXTERNAL_BOOKS
  if (externalSlot(slot)) {
    if (!media::remove(slot)) return false;
    invalidateCatalog();
    return true;
  }
#endif
  char path[9];
  pathFor(slot, path);
  if (!fs->remove(path)) return false;
#if MESH_EXTERNAL_BOOKS
  invalidateCatalog();
  return true;
#endif
  const uint32_t bit = uint32_t(1) << slot;
  _occupied &= ~bit;
  _readable &= ~bit;
  _unread &= ~bit;
  ++_catalog_version;
  return true;
}

static bool number(const char*& input, uint32_t& value) {
  if (*input < '0' || *input > '9') return false;
  value = 0;
  do {
    const unsigned digit = *input++ - '0';
    if (value > (UINT32_MAX - digit) / 10) return false;
    value = value * 10 + digit;
  } while (*input >= '0' && *input <= '9');
  return true;
}

static int hex(char c) {
  return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
}

bool Library::command(DataStore& store, const char* input, char* reply, size_t cap) {
  if (strncmp(input, "rdb ", 4)) return false;
  input += 4;
  expireUpload();
  auto status = [&](const char* text) { snprintf(reply, cap, "RDB %s", text); return true; };
  FILESYSTEM* fs = store.readerFS();
  if (_upload_fs && fs != _upload_fs) abort();
  if (!fs) return status("ERR No persistent book storage");
#if MESH_EXTERNAL_BOOKS
  media::Access access;
  if (!index(store, fs)) return status("ERR Cannot read book storage");
#if MESH_READER_NOR
  if (ota::book_nor::checking() && (!strcmp(input, "info") || !strncmp(input, "begin ", 6))) {
    uint32_t unused = 0;
    selectMedia(true, false, unused);
    return status("ERR Checking external flash, retry shortly");
  }
#endif
#endif
  if (!strcmp(input, "info")) {
    if (!index(store, fs)) return status("ERR Cannot read book storage");
    if (!_upload && fs->exists(kStage)) fs->remove(kStage);
    uint32_t available = 0;
#if MESH_EXTERNAL_BOOKS
    if (selectMedia(true, false, available)) available = media::freeBytes(_writer.file != nullptr);
    else if (!available)
#endif
      available = store.readerFreeBytes(fs);
    snprintf(reply, cap, "RDB INFO 1 %lu %lu", (unsigned long)available, (unsigned long)_occupied);
    return true;
  }
  if (!strcmp(input, "abort")) { abort(); return status("OK"); }
  if (!strncmp(input, "commit ", 7)) {
    const char* arg = input + 7;
    uint32_t expected;
    if (!_upload_fs || _offset != _size) return status("ERR Incomplete upload");
    if (!number(arg, expected) || *arg || expected != ~_crc) {
      abort();
      return status("ERR Upload checksum mismatch");
    }
    closeUpload();
#if MESH_EXTERNAL_BOOKS
    const bool external = _writer.file != nullptr;
    if (external) {
      _upload_fs = nullptr;
      if (!_writer.close()) return status("ERR Storage write failed");
    }
#else
    const bool external = false;
#endif
    ReadFile read(store, _slot, external, true);
    Book book;
    Chapter chapter;
    Passage passage;
    const bool valid = read && header(read, read.size(), book) && book.bytes == _size
        && chapterAt(read, book, 0, chapter) && chapter.first == 0
        && chapterAt(read, book, book.chapters - 1, chapter)
        && uint32_t(chapter.first) + chapter.count == book.passages
        && passageAt(read, book, 0, passage) && passageAt(read, book, book.passages - 1, passage)
        && passage.offset + passage.packed == book.bytes;
    const bool closed = read.close();
    char path[9];
    pathFor(_slot, path);
#if MESH_EXTERNAL_BOOKS
    if (external) {
      if (!closed || !valid || !media::publish(_slot)) {
        media::remove(media::stage);
        return status("ERR Invalid pack or storage write failed");
      }
      _external |= uint32_t(1) << _slot;
    } else
#endif
    if (!closed || !valid || fs->exists(path) || !fs->rename(kStage, path)) {
      abort();
      return status("ERR Invalid pack or storage write failed");
    }
    _upload_fs = nullptr;
    const uint32_t bit = uint32_t(1) << _slot;
#if MESH_EXTERNAL_BOOKS
    if (!external) _local |= bit;
#endif
    _occupied |= bit;
    _readable |= bit;
    _unread &= ~bit;
    ++_catalog_version;
    snprintf(reply, cap, "RDB ADDED %u %lu", _slot, (unsigned long)~_crc);
    return true;
  }
  const char* arg = strchr(input, ' ');
  if (!arg) return status("ERR Unknown command");
  const size_t verb = arg - input;
  ++arg;
  auto is = [&](const char* name) { return strlen(name) == verb && !memcmp(input, name, verb); };
  uint32_t value;
  if (!number(arg, value)) return status("ERR Invalid argument");
  if (is("begin") && !*arg) {
    abort();
    if (!index(store, fs)) return status("ERR Cannot read book storage");
    if (value <= kHeader || value > kMaxBytes)
      return status("ERR Not enough book storage");
    if (_occupied == UINT32_MAX) return status("ERR Library is full");
#if MESH_EXTERNAL_BOOKS
    const bool hadExternal = _mounted;
    uint32_t potential = 0;
    if (selectMedia(false, true, potential)) {
      if (_occupied == UINT32_MAX) return status("ERR Library is full");
      if (value > media::freeBytes()) return status("ERR Not enough book storage");
      if (!_writer.open(media::stage, true)) return status("ERR Cannot open book storage");
    } else if (hadExternal || potential) return status("ERR Book storage unavailable");
    else
#endif
    {
      if (fs->exists(kStage) && !fs->remove(kStage)) return status("ERR Staging unavailable");
      if (value > store.readerFreeBytes(fs)) return status("ERR Not enough book storage");
#if defined(NRF52_PLATFORM)
      _upload = new (std::nothrow) File(fs->open(kStage, FILE_O_WRITE));
#else
      _upload = new (std::nothrow) File(fs->open(kStage, "w", true));
#endif
      if (!_upload || !*_upload) { closeUpload(); return status("ERR Cannot open book storage"); }
    }
    _slot = __builtin_ctz(~_occupied);
    _upload_fs = fs;
    _size = value;
    _crc = UINT32_MAX;
    _offset = 0;
    _last = millis();
    return status("OK");
  }
  if (is("data") && *arg == ' ') {
    const char* bytes = arg + 1;
    const size_t digits = strlen(bytes), count = digits / 2;
    uint8_t data[76];
    if (!_upload_fs || value != _offset || !count || digits % 2 || count > sizeof(data)
        || count > _size - _offset) return status("ERR Invalid upload offset or length");
    for (size_t i = 0; i < count; ++i) {
      const int hi = hex(bytes[i * 2]), lo = hex(bytes[i * 2 + 1]);
      if (hi < 0 || lo < 0) return status("ERR Invalid upload bytes");
      data[i] = (hi << 4) | lo;
    }
#if MESH_EXTERNAL_BOOKS
    const bool ok = _writer.file ? _writer.append(data, count) : _upload->write(data, count) == count;
#else
    const bool ok = _upload->write(data, count) == count;
#endif
    if (!ok) { abort(); return status("ERR Storage write failed"); }
    _crc = crcStep(_crc, data, count);
    _offset += count;
    _last = millis();
    snprintf(reply, cap, "RDB AT %lu", (unsigned long)_offset);
    return true;
  }
  if (is("book") && !*arg && value < kSlots) {
    Book book;
    if (!this->book(store, value, book)) {
      snprintf(reply, cap, "RDB BAD %lu", (unsigned long)value);
      return true;
    }
    snprintf(reply, cap, "RDB BOOK %lu %u %lu %s", (unsigned long)value,
             book.chapters, (unsigned long)book.bytes, book.title);
    return true;
  }
  if (is("remove") && *arg == ' ' && value < kSlots) {
    const unsigned slot = value;
    ++arg;
    Book book;
    if (!number(arg, value) || *arg++ != ' ' || !this->book(store, slot, book)
        || book.bytes != value || strcmp(book.title, arg)) return status("ERR Book changed; refresh library");
    return removeSlot(fs, slot) ? status("OK") : status("ERR Remove failed");
  }
  if (is("remove-bad") && !*arg && value < kSlots) {
    Book book;
    if (this->book(store, value, book)) return status("ERR Book changed; refresh library");
    return removeSlot(fs, value) ? status("OK") : status("ERR Remove failed");
  }
  return status("ERR Invalid book command");
}

}  // namespace books
}  // namespace mesh
#endif
