#pragma once

#include "DiscoveryResponsePrefs.h"
#include <string.h>

namespace mesh {

struct ReadOnlyPasswordPrefs {
  using Password = char[16];
  static constexpr size_t RecordSize = 4 + sizeof(Password) + 2;

  static bool valid(const char* value) {
    return strlen(value) < sizeof(Password) && strpbrk(value, "\r\n") == nullptr;
  }

  static bool encode(const Password& password, uint8_t (&record)[RecordSize]) {
    if (!password[0] || !memchr(password, 0, sizeof(password)) || !valid(password)) return false;
    memcpy(record, "ROP\1", 4);
    memset(record + 4, 0, sizeof(Password));
    memcpy(record + 4, password, strlen(password));
    const uint16_t crc = discovery::checksum(record, RecordSize - 2);
    record[RecordSize - 2] = crc >> 8;
    record[RecordSize - 1] = uint8_t(crc);
    return true;
  }

  template <class File>
  static size_t read(File& file, size_t offset, Password& password) {
    memset(password, 0, sizeof(password));
    uint8_t record[RecordSize];
    if (file.size() < offset + RecordSize || !file.seek(offset)
        || file.read(record, RecordSize) != RecordSize || memcmp(record, "ROP\1", 4)
        || discovery::checksum(record, RecordSize - 2) !=
            uint16_t(record[RecordSize - 2] << 8 | record[RecordSize - 1])) return offset;
    const char* stored = reinterpret_cast<const char*>(record + 4);
    if (memchr(stored, 0, sizeof(password)) && valid(stored)) strcpy(password, stored);
    return offset + RecordSize;
  }
};

} // namespace mesh
