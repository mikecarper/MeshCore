#pragma once
#include <cassert>
namespace mesh { namespace ota { namespace nor {
constexpr uint32_t capacity = 8u << 20;
uint8_t bytes[capacity];
bool present = true;
struct Flash {
  bool open() { return present; }
  void close() {}
  bool identified() { return present; }
  bool read(uint32_t off, uint8_t* dst, uint32_t n) {
    assert(off < capacity && n <= capacity - off);
    memcpy(dst, bytes + off, n);
    return present;
  }
  bool program(uint32_t off, const uint8_t* src, uint32_t n) {
    assert(off < capacity && n <= 256 - off % 256);
    for (unsigned i = 0; i < n; ++i) bytes[off+i] &= src[i];
    return present;
  }
  bool eraseVolume(uint32_t off) {
    assert(!(off % 4096) && off < capacity);
    memset(bytes + off, 255, 4096);
    return present;
  }
};
} } }
