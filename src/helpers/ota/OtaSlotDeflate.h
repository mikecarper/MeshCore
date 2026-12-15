#pragma once

#include <stdint.h>
#include <string.h>
#include "tinydeflate/deflate.h"
#include "tinf/tinf.h"

namespace mesh { namespace ota {

constexpr uint16_t MOTA_SLOT_BLOCK_BYTES = 2048;
constexpr uint16_t MOTA_SLOT_BLOCK_RAW = 0x8000;

// Keep the codec off the radio task stack. A streaming upload may end in
// the middle of a block. Each block is independent, even across SD sectors.
struct ExternalSlotBuffers {
  uint8_t plain[MOTA_SLOT_BLOCK_BYTES];
  uint8_t frame[2 + MOTA_SLOT_BLOCK_BYTES];
};

// The caller supplies distinct buffers. Write the returned header in little
// endian followed by its low 15 bits' worth of bytes from stored.
inline uint16_t encode_slot_block(const uint8_t* input, uint16_t plainSize, uint8_t* stored) {
  if (!input || !stored || !plainSize || plainSize > MOTA_SLOT_BLOCK_BYTES) return 0;
  const uint16_t n = meshcore_deflate_raw(input, plainSize, stored, plainSize - 1);
  if (n && n < plainSize) return n;
  memcpy(stored, input, plainSize);
  return MOTA_SLOT_BLOCK_RAW | plainSize;
}

inline bool decode_slot_block(uint16_t header, const uint8_t* stored, uint16_t expected, uint8_t* out) {
  const uint16_t n = header & ~MOTA_SLOT_BLOCK_RAW;
  if (!stored || !out || !n || !expected || expected > MOTA_SLOT_BLOCK_BYTES) return false;
  if (header & MOTA_SLOT_BLOCK_RAW) {
    if (n != expected) return false;
    memcpy(out, stored, n);
    return true;
  }
  if (n >= expected) return false;
  unsigned int decoded = expected;
  return tinf_uncompress_exact(out, &decoded, stored, n) == TINF_OK && decoded == expected;
}

} }
