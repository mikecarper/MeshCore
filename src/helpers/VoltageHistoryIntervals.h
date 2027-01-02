#pragma once

#include "DiscoveryResponsePrefs.h"
#include <string.h>

namespace mesh {

class VoltageHistoryIntervals {
public:
  static constexpr uint8_t Capacity = 16;
  static constexpr uint16_t DefaultSeconds = 120;
  static constexpr uint16_t MinSeconds = 1;
  static constexpr uint16_t MaxSeconds = 900;
  static constexpr uint8_t FirstChannel = 2;
  static constexpr size_t RecordSize = 4 + Capacity * 3U + 2;

  uint16_t seconds(uint8_t channel) const {
    for (uint8_t i = 0; i < Capacity; i++) {
      if (_channels[i] == channel && channel != 0) return _seconds[i];
    }
    return DefaultSeconds;
  }

  bool set(uint8_t channel, uint16_t interval) {
    if (channel < FirstChannel || interval < MinSeconds || interval > MaxSeconds) return false;
    int slot = -1;
    for (uint8_t i = 0; i < Capacity; i++) {
      if (_channels[i] == channel) {
        slot = i;
        break;
      }
      if (_channels[i] == 0 && slot < 0) slot = i;
    }
    if (interval == DefaultSeconds) {
      if (slot >= 0) _channels[slot] = 0;
      return true;
    }
    if (slot < 0) return false;
    _channels[slot] = channel;
    _seconds[slot] = interval;
    return true;
  }

  bool encode(uint8_t (&record)[RecordSize]) const {
    bool used = false;
    memcpy(record, "VHI\1", 4);
    for (uint8_t i = 0; i < Capacity; i++) {
      uint8_t* entry = record + 4 + i * 3U;
      const uint16_t interval = _channels[i] != 0 ? _seconds[i] : 0;
      entry[0] = _channels[i];
      entry[1] = uint8_t(interval);
      entry[2] = uint8_t(interval >> 8);
      used |= interval != 0;
    }
    if (!used) return false;
    const uint16_t crc = discovery::checksum(record, RecordSize - 2);
    record[RecordSize - 2] = uint8_t(crc >> 8);
    record[RecordSize - 1] = uint8_t(crc);
    return true;
  }

  template <class File>
  size_t read(File& file, size_t offset) {
    *this = VoltageHistoryIntervals{};
    uint8_t record[RecordSize];
    if (file.size() < offset + RecordSize || !file.seek(offset)
        || file.read(record, RecordSize) != RecordSize || memcmp(record, "VHI\1", 4)
        || discovery::checksum(record, RecordSize - 2) !=
            uint16_t(record[RecordSize - 2] << 8 | record[RecordSize - 1])) return offset;
    for (uint8_t i = 0; i < Capacity; i++) {
      const uint8_t* entry = record + 4 + i * 3U;
      if (entry[0] != 0) set(entry[0], uint16_t(entry[2] << 8 | entry[1]));
    }
    return offset + RecordSize;
  }

private:
  uint8_t _channels[Capacity] = {};
  uint16_t _seconds[Capacity] = {};
};

}  // namespace mesh
