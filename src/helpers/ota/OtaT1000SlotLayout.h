#pragma once

#include "OtaTrackerSlotReport.h"
#include <stdint.h>
#include <string.h>

namespace mesh { namespace ota { namespace t1000_slots {

constexpr uint32_t jedec = 0xc84017;
constexpr uint32_t capacity = 8u << 20;
constexpr uint32_t extent = 1u << 20;
constexpr uint32_t first = capacity - 3u * extent;
constexpr uint32_t headerGuard = 8192;
constexpr char owner[] = "MCT1SLOT1GD25Q64";
constexpr char packedOwner[] = "MCT1SLOT2GD25Q64";
static_assert(sizeof(owner) == 17, "T1000-E slot format must match the bootloader");

inline bool validSpan(uint32_t span) {
  return span >= 65536u && span <= extent && !(span % 4096);
}
struct Layout {
  uint32_t span = extent;
  bool packed = false;
  uint32_t start() const { return capacity - 3u * span; }
  bool fits(uint32_t offset, uint32_t bytes) const {
    return validSpan(span) && bytes && bytes <= span && offset >= start() &&
           offset < capacity && (offset - start()) % span == 0;
  }
};
inline uint32_t read32(const uint8_t* b) {
  return uint32_t(b[0]) | (uint32_t(b[1]) << 8) | (uint32_t(b[2]) << 16) | (uint32_t(b[3]) << 24);
}
inline void put32(uint8_t* b, uint32_t n) {
  for (unsigned i = 0; i < 4; ++i) b[i] = uint8_t(n >> (8*i));
}
inline uint32_t spanForStream(uint32_t bytes) {
  if (!bytes || bytes > extent - 4) return 0;
  const uint32_t need = bytes + 4;
  uint32_t span = (need + need / 8 + 4095u) & ~4095u;
  return span < 65536u ? 65536u : span > extent ? extent : span;
}

// Probe and claim share this read-only path. The transfer layer must supply a
// fresh hardware ID at both ends so a disconnected NOR cannot look erased.
template<class Flash>
TrackerSlotState inspect(Flash& flash, bool scan, Layout* layout = nullptr) {
  if (!flash.identified()) return TrackerSlotState::Unavailable;
  bool owned = false;
  alignas(4) uint8_t buffer[512];
  uint32_t end = scan ? capacity : headerGuard;
  Layout found;
  for (uint32_t p = 0; p < end; p += sizeof buffer) {
    if (!flash.read(p, buffer, sizeof buffer)) return TrackerSlotState::Unavailable;
    size_t prefix = 0;
    if (p == 0) {
      if (!memcmp(buffer, packedOwner, 16)) {
        found.span = read32(buffer + 16);
        if (!validSpan(found.span) || read32(buffer + 20) != ~found.span) return TrackerSlotState::Occupied;
        found.packed = owned = true;
        prefix = 24;
      } else if (!memcmp(buffer, owner, 16)) {
        owned = true;
        prefix = 16;
      }
      if (owned) end = headerGuard;
    }
    for (size_t i = prefix; i < sizeof buffer; ++i) {
      if (buffer[i] != 0xff) return TrackerSlotState::Occupied;
    }
  }
  if (!flash.identified()) return TrackerSlotState::Unavailable;
  if (owned && layout) *layout = found;
  return owned ? TrackerSlotState::Owned : scan ? TrackerSlotState::Ready : TrackerSlotState::Unchecked;
}

// Caller must have verified the entire fixed chip erased, either in the
// synchronous slot command or across the Reader's bounded USB idle passes.
template<class Flash>
TrackerSlotState sealBlank(Flash& flash, Layout& layout, uint32_t span) {
  if (!validSpan(span) || !flash.identified()) return TrackerSlotState::Unavailable;
  // Program into verified erased storage. Never erase to create/repair a label.
  uint8_t label[24];
  memcpy(label, packedOwner, 16);
  put32(label + 16, span);
  put32(label + 20, ~span);
  if (!flash.program(0, label, sizeof label)) return TrackerSlotState::Unavailable;
  const auto checked = inspect(flash, false, &layout);
  if (checked == TrackerSlotState::Occupied || checked == TrackerSlotState::Unavailable) return checked;
  return checked == TrackerSlotState::Owned && layout.packed && layout.span == span
      ? TrackerSlotState::Owned : TrackerSlotState::Unavailable;
}

template<class Flash, class Measure>
TrackerSlotState claim(Flash& flash, Layout& layout, Measure measureSpan) {
  const auto state = inspect(flash, true, &layout);
  if (state != TrackerSlotState::Ready) return state;
  return sealBlank(flash, layout, measureSpan());
}

} } }
