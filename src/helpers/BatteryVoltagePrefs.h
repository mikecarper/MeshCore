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

  static bool encode(uint16_t suspend, uint16_t resume, uint8_t (&record)[RecordSize]) {
    if (!valid(suspend, resume)) return false;
    memcpy(record, "BFV\1", 4);
    record[4] = uint8_t(suspend >> 8);
    record[5] = uint8_t(suspend);
    record[6] = uint8_t(resume >> 8);
    record[7] = uint8_t(resume);
    const uint16_t crc = discovery::checksum(record, RecordSize - 2);
    record[8] = uint8_t(crc >> 8);
    record[9] = uint8_t(crc);
    return true;
  }

  template <class File>
  static size_t read(File& file, size_t offset, uint16_t& suspend, uint16_t& resume) {
    suspend = resume = 0;
    uint8_t record[RecordSize];
    if (file.size() < offset + RecordSize || !file.seek(offset)
        || file.read(record, RecordSize) != RecordSize || memcmp(record, "BFV\1", 4)) return offset;
    const uint16_t low = uint16_t(record[4] << 8 | record[5]);
    const uint16_t high = uint16_t(record[6] << 8 | record[7]);
    if (valid(low, high) && discovery::checksum(record, RecordSize - 2) ==
        uint16_t(record[8] << 8 | record[9])) {
      suspend = low;
      resume = high;
    }
    return offset + RecordSize;
  }
};

} // namespace mesh
