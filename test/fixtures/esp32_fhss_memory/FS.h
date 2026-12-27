#pragma once
#include <stdint.h>
#include <string.h>
struct File {
  uint8_t* data;
  size_t capacity, pos = 0;
  size_t read(uint8_t* dest, size_t n) {
    if (n > capacity - pos) return 0;
    memcpy(dest, data + pos, n);
    pos += n;
    return n;
  }
  size_t write(const uint8_t* src, size_t n) {
    if (n > capacity - pos) return 0;
    memcpy(data + pos, src, n);
    pos += n;
    return n;
  }
};
