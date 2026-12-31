#pragma once

#include <stdint.h>

namespace mesh {

// The built-in MeshCore Public channel uses a fixed 16-byte key and zero
// padding. The name-derived hashtag channel "#public" has a different key.
static constexpr uint8_t FLOOD_PUBLIC_CHANNEL_SECRET[32] = {
  0x8b, 0x33, 0x87, 0xe9, 0xc5, 0xcd, 0xea, 0x6a,
  0xc9, 0xe5, 0xed, 0xba, 0xa1, 0x15, 0xcd, 0x72
};

}  // namespace mesh
