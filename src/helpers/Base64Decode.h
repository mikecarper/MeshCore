#pragma once

#include <stddef.h>
#include <stdint.h>
#include <string.h>

namespace mesh {

inline bool decodePaddedBase64(const char* text, uint8_t* bytes, size_t capacity, size_t& length) {
  length = 0;
  const size_t encoded = strlen(text);
  if (encoded % 4 != 0 || encoded > ((capacity + 2) / 3) * 4) return false;
  auto digit = [](char c) -> int {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
  };
  for (size_t i = 0; i < encoded; i += 4) {
    int values[4];
    for (size_t j = 0; j < 4; ++j) values[j] = text[i + j] == '=' ? 0 : digit(text[i + j]);
    if (values[0] < 0 || values[1] < 0 || values[2] < 0 || values[3] < 0
        || text[i] == '=' || text[i + 1] == '='
        || (text[i + 2] == '=' && text[i + 3] != '=')
        || (i + 4 != encoded && (text[i + 2] == '=' || text[i + 3] == '='))) return false;
    const size_t n = text[i + 2] == '=' ? 1 : (text[i + 3] == '=' ? 2 : 3);
    if (length + n > capacity || (n == 1 && (values[1] & 15)) || (n == 2 && (values[2] & 3))) return false;
    const uint32_t value = (uint32_t(values[0]) << 18) | (uint32_t(values[1]) << 12)
        | (uint32_t(values[2]) << 6) | uint32_t(values[3]);
    for (size_t j = 0; j < n; ++j) bytes[length++] = uint8_t(value >> (16 - 8 * j));
  }
  return true;
}
} // namespace mesh
