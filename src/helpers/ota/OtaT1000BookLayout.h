#pragma once

#include "OtaT1000SlotLayout.h"

namespace mesh { namespace ota { namespace book_nor {

// The bootloader checks both header sectors. Keep a separate owner record
// after them and stop before *all three* firmware extents, including staging.
constexpr uint32_t sector = 4096, label = t1000_slots::headerGuard, base = label + sector;
#if MESH_READER_NOR_2M
constexpr uint32_t capacity = 2u << 20;
constexpr char signature[] = "MCREADER1NOR2MiB";
#else
constexpr uint32_t capacity = t1000_slots::capacity;
constexpr char signature[] = "MCT1BOOK1GD25Q64";
#endif
static_assert(sizeof(signature) == 17, "Book label length");

struct Region {
  uint32_t end = 0;
  bool valid() const {
#if MESH_READER_NOR_2M
    return end == capacity;
#else
    return end < t1000_slots::capacity && (t1000_slots::capacity - end) % 3 == 0 &&
           t1000_slots::validSpan((t1000_slots::capacity - end) / 3);
#endif
  }
  bool address(uint32_t block, uint32_t offset, uint32_t n, uint32_t& absolute) const {
    if (!valid() || block >= (end - base) / sector || !n || offset >= sector ||
        n > sector - offset) return false;
    absolute = base + block * sector + offset;
    return true;
  }
};

// Only the first upload can initialize the fixed NOR. Until that point,
// verify a bounded range per poll and never keep the peripheral between
// polls. A fresh device needs verification through the last byte, including
// the future slot space. An owned device only needs the unclaimed middle.
struct BlankScan {
  uint32_t cursor = 0, end = 0;
  void start(const Region& region, bool owned) {
    cursor = owned ? label : 0;
    end = owned ? region.end : capacity;
  }
  bool pending() const { return cursor < end; }
  bool complete() const { return end && cursor == end; }
  void cancel() { end = 0; }
  template<class Flash>
  void step(Flash& io) {
    if (!pending()) return;
    uint8_t buf[512];
    if (!io.identified()) { cancel(); return; }
    for (unsigned pass = 0; pass < 16 && cursor < end; ++pass) {
      if (!io.read(cursor, buf, sizeof(buf))) { cancel(); return; }
      for (auto b : buf) if (b != 0xff) { cancel(); return; }
      cursor += sizeof(buf);
    }
    if (complete() && !io.identified()) cancel();
  }
};

enum class State { Unavailable, Unmarked, Formatted };

template<class Flash>
State inspect(Flash& io, const Region& region) {
#if MESH_READER_NOR_2M
  // A different role can have reused the beginning of the chip for an OTA
  // image. Never mount an old Reader label in that case.
  if (t1000_slots::inspect(io, false) != TrackerSlotState::Unchecked) return State::Unavailable;
#endif
  uint8_t buf[24];
  if (!region.valid() || !io.identified() || !io.read(label, buf, sizeof(buf)) ||
      !io.identified()) return State::Unavailable;
  if (!memcmp(buf, signature, 16) && t1000_slots::read32(buf + 16) == region.end &&
      t1000_slots::read32(buf + 20) == ~region.end) return State::Formatted;
  for (auto b : buf) if (b != 0xff) return State::Unavailable;
  return State::Unmarked;
}

// Recheck the slot owner and bounds just before writing. Only the OTA slot
// code can write to this soldered chip between scan passes. A change to
// ownership invalidates the scan, even if the new layout has the same size.
template<class Flash, class Format>
bool create(Flash& io, BlankScan& scan, const Region& region, Format format) {
  if (!region.valid() || !scan.complete()) return false;
  const uint32_t checkedEnd = scan.end;
  scan.cancel();
#if MESH_READER_NOR_2M
  if (checkedEnd != capacity) return false;
#else
  t1000_slots::Layout layout;
  auto state = t1000_slots::inspect(io, false, &layout);
  if (checkedEnd == t1000_slots::capacity) {
    if (state != TrackerSlotState::Unchecked) return false;
    state = t1000_slots::sealBlank(io, layout, (t1000_slots::capacity - region.end) / 3);
  } else if (checkedEnd != region.end) return false;
  if (state != TrackerSlotState::Owned || layout.start() != region.end) return false;
#endif
  if (inspect(io, region) != State::Unmarked || !format()) return false;
  // Publish last. An interruption leaves nonblank media which cannot be
  // automatically formatted a second time.
  uint8_t bytes[24];
  memcpy(bytes, signature, 16);
  t1000_slots::put32(bytes + 16, region.end);
  t1000_slots::put32(bytes + 20, ~region.end);
  return io.program(label, bytes, sizeof(bytes)) && inspect(io, region) == State::Formatted;
}

} } }
