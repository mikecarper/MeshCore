#pragma once

#include <stddef.h>
#include <stdint.h>
#include <string.h>

namespace mesh::games {

constexpr uint8_t Request = 0x0d;
constexpr uint8_t SendChannel = 0x43;
constexpr uint8_t PollInbox = 0x44;
constexpr uint8_t InboxEvent = 0x1e;
constexpr uint16_t ChannelDataType = 0xff47;  // Experimental application namespace.
constexpr uint8_t Version = 1;
constexpr size_t HeaderSize = 11;
constexpr size_t MaxBody = 48;
constexpr size_t MaxRegion = 30;
constexpr size_t MaxChannelFrame = 1 + MaxRegion + HeaderSize + MaxBody;

enum class Operation : uint8_t { Event, List, Create, Join, Start, State, Move, Draw, Hand, Close };
enum class Status : uint8_t { Ok, Invalid, Disabled, Forbidden, Missing, Full, Stale, WrongTurn };

struct Frame {
  Operation op;
  uint32_t match;
  uint32_t revision;
  const uint8_t* body;
  uint8_t size;
};

inline uint32_t get32(const uint8_t* data) {
  return uint32_t(data[0]) | (uint32_t(data[1]) << 8) | (uint32_t(data[2]) << 16)
      | (uint32_t(data[3]) << 24);
}

inline void put32(uint8_t* data, uint32_t value) {
  for (unsigned i = 0; i < 4; ++i) data[i] = uint8_t(value >> (8 * i));
}

inline bool decode(const uint8_t* data, size_t length, Frame& frame, bool padded = false) {
  if (!data || length < HeaderSize || data[0] != Version
      || data[1] > uint8_t(Operation::Close) || data[2] > MaxBody) return false;
  const size_t used = HeaderSize + data[2];
  if (length < used || length - used > (padded ? 15 : 0)) return false;
  for (size_t i = used; i < length; ++i) {
    if (data[i] != 0) return false;
  }
  frame = {Operation(data[1]), get32(data + 3), get32(data + 7), data + HeaderSize, data[2]};
  return (frame.op == Operation::List) == (frame.match == 0);
}

inline bool isEvent(const Frame& frame) {
  return frame.op == Operation::Event && frame.size > 0 && frame.body[0] != 0;
}

// The public named-region spelling is the same string RegionMap hashes.
// An empty name, the unscoped wildcard, and a private scope key are invalid.
inline bool decodeChannel(const uint8_t* data, size_t length, Frame& frame) {
  if (!data || length < 1 + 2 + HeaderSize || data[0] < 2 || data[0] > MaxRegion
      || length < 1 + size_t(data[0]) + HeaderSize || data[1] != '#') return false;
  for (size_t i = 2; i <= data[0]; ++i) {
    const uint8_t c = data[i];
    if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')
        || c == '-' || c == '_' || c == '.')) return false;
  }
  const size_t prefix = 1 + data[0];
  return decode(data + prefix, length - prefix, frame) && isEvent(frame);
}

// Kept apart from the normal message queue so an older chat client never
// consumes a game event and game traffic cannot evict chat messages.
template<size_t Capacity = 4>
class Inbox {
  static constexpr size_t MaxFrame = 2 + 32 + HeaderSize + MaxBody;
  static_assert(MaxFrame >= 3 + MaxChannelFrame);
  static_assert(MaxFrame <= UINT8_MAX && Capacity > 0 && Capacity <= UINT8_MAX);
  struct Entry {
    uint8_t length;
    uint8_t data[MaxFrame];
  };
  Entry entries[Capacity]{};
  uint8_t head = 0, count = 0;

public:
  void clear() { head = count = 0; }

  bool push(bool channel, const uint8_t* source, size_t source_length,
            const uint8_t* data, size_t length) {
    if (count == Capacity || 2 + source_length + length > MaxFrame) return false;
    auto& entry = entries[(head + count) % Capacity];
    entry.data[0] = InboxEvent;
    entry.data[1] = channel;
    memcpy(entry.data + 2, source, source_length);
    memcpy(entry.data + 2 + source_length, data, length);
    entry.length = 2 + source_length + length;
    ++count;
    return true;
  }

  size_t peek(uint8_t* data) const {
    if (!count) return 0;
    memcpy(data, entries[head].data, entries[head].length);
    return entries[head].length;
  }

  void pop() {
    if (count) {
      head = (head + 1) % Capacity;
      --count;
    }
  }
};

}  // namespace mesh::games
