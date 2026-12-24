// Model the pinned LittleFS wrapper. Closing is explicit and commits writes.
// A destructor that automatically flushed would hide the cold reconnect bug.
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <string>
#include <vector>
using Bytes = std::vector<uint8_t>;
struct Store {
  std::map<std::string, Bytes> files;
  int open = 0;
  bool begin() { return true; }
  bool exists(const char* p) { return files.count(p); }
  bool mkdir(const char* p) { files[p] = {}; return true; }
  bool rmdir_r(const char*) { files.clear(); return true; }
  bool remove(const char* p) { return files.erase(p); }
  bool rename(const char* p, const char* q) {
    assert(!open);
    files[q] = files.at(p);
    return remove(p);
  }
} InternalFS;

namespace Adafruit_LittleFS_Namespace {
enum { FILE_O_READ, FILE_O_WRITE };
struct File {
  std::string path;
  size_t offset = 0;
  Bytes bytes;
  bool writing = false;
  File(Store&) {}
  File(const char* p, int mode, Store& s) {
    if (!mode && !s.exists(p)) return;
    ++s.open;
    path = p;
    bytes = s.files[p];
    writing = mode;
    if (mode) offset = bytes.size();
  }
  void close() {
    if (path.empty()) return;
    if (writing) InternalFS.files[path] = bytes;
    path.clear();
    --InternalFS.open;
  }
  operator bool() const { return !path.empty(); }
  File openNextFile(int) { return File(InternalFS); }
  size_t position() const { return offset; }
  bool seek(size_t n) { if (n > bytes.size()) return false; offset = n; return true; }
  int read() { return offset < bytes.size() ? bytes[offset++] : -1; }
  int read(uint8_t* out, size_t n) {
    if (offset + n > bytes.size()) return 0;
    memcpy(out, bytes.data() + offset, n);
    offset += n;
    return n;
  }
  size_t write(uint8_t v) { return write(&v, 1); }
  size_t write(const uint8_t* p, size_t n) {
    assert(writing);
    if (offset+n > bytes.size()) bytes.resize(offset+n);
    memcpy(bytes.data()+offset, p, n);
    offset += n;
    return n;
  }
};
}
