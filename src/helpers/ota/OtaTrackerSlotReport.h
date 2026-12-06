#pragma once

#include <stdint.h>

namespace mesh { namespace ota {

enum class TrackerSlotState { Unavailable, Unchecked, Ready, Owned, Occupied, NoRoom };

struct TrackerSlotReport {
  TrackerSlotState state;
  uint32_t capacity;   // bytes on the identified external device
  uint32_t free;       // bytes established by the scan or filesystem
  uint32_t slotBytes;  // reserved bytes per firmware image
};

} }
