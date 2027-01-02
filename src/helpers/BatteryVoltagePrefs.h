#pragma once

#include "DiscoveryResponsePrefs.h"
#include <string.h>

namespace mesh {

// Optional repeater cutoff record. Absence leaves existing images unchanged.
struct BatteryVoltagePrefs {
  static constexpr size_t RecordSize = 10;

  static bool valid(uint16_t suspend, uint16_t resume) {
    return suspend >= 1000 && resume <= 30000 && suspend < resume;
  }

  static bool encode(uint16_t suspend, uint16_t resume, uint8_t (&record)[RecordSize],
                     const char* tag = "BFV\1") {
    if (!valid(suspend, resume)) return false;
    memcpy(record, tag, 4);
    record[4] = uint8_t(suspend >> 8);
    record[5] = uint8_t(suspend);
    record[6] = uint8_t(resume >> 8);
    record[7] = uint8_t(resume);
    const uint16_t crc = discovery::checksum(record, RecordSize - 2);
    record[8] = uint8_t(crc >> 8);
    record[9] = uint8_t(crc);
    return true;
  }

  // An optional extension after the existing records. Keep the BFV bytes
  // and the voltage history offsets readable by older firmware.
  static bool encodeHibernate(uint16_t hibernate, uint16_t suspend, uint8_t (&record)[RecordSize]) {
    return encode(hibernate, suspend, record, "BFH\1");
  }

  template <class File>
  static size_t read(File& file, size_t offset, uint16_t& suspend, uint16_t& resume,
                     const char* tag = "BFV\1") {
    suspend = resume = 0;
    uint8_t record[RecordSize];
    if (file.size() < offset + RecordSize || !file.seek(offset)
        || file.read(record, RecordSize) != RecordSize || memcmp(record, tag, 4)) return offset;
    const uint16_t low = uint16_t(record[4] << 8 | record[5]);
    const uint16_t high = uint16_t(record[6] << 8 | record[7]);
    if (valid(low, high) && discovery::checksum(record, RecordSize - 2) ==
        uint16_t(record[8] << 8 | record[9])) {
      suspend = low;
      resume = high;
    }
    return offset + RecordSize;
  }

  template <class File>
  static uint16_t readHibernate(File& file, size_t offset, uint16_t suspend) {
    if (!suspend) return 0;
    uint16_t low, high;
    read(file, offset, low, high, "BFH\1");
    return high == suspend ? low : 0;
  }
};

} // namespace mesh
