#pragma once

#include "OtaBootSlotHash.h"
#include "OtaSlotDeflate.h"
#include <memory>
#include <new>

namespace mesh { namespace ota {

// Reserve a separately erasable ownership page below each image. Legacy
// snapshots get the same conservative guard without modifying their bytes.
inline uint32_t external_slot_allocate(uint32_t media, uint32_t capacity, uint32_t floor,
                                       const OtaBootSlot slots[2], uint32_t bytes) {
  constexpr uint32_t page = 4096;
  OtaBootSlot pinned[2] = {slots[0], slots[1]};
  for (auto& s : pinned) {
    if (!s.size || !boot_slot_is_nor(s.media)) continue;
    if (!boot_slot_storage_valid(s) || s.offset < 2 * page ||
        s.offset >= capacity || boot_slot_storage_bytes(s) > capacity - s.offset) return 0;
    s.offset -= page;
    s.size = boot_slot_storage_bytes(s) + page;
    s.media &= 0xffu;
  }
  const auto p = boot_slot_nor_allocate(media, capacity, floor, pinned, bytes + page);
  return p ? p + page : 0;
}

// Keep the codec off the radio task stack. A streaming upload may end in
// the middle of a block. Each block is independent, even across SD sectors.
struct ExternalSlotBuffers {
  uint8_t plain[MOTA_SLOT_BLOCK_BYTES];
  uint8_t frame[2 + MOTA_SLOT_BLOCK_BYTES];
};

class ExternalSlotEncoder {
  std::unique_ptr<ExternalSlotBuffers> owned;
  ExternalSlotBuffers* buffers = nullptr;
  uint32_t stored = 0;
  uint16_t fill = 0;
public:
  uint32_t limit = 0;

  // Pre-measure snapshots so the allocator can use small free gaps. Uploads
  // are single-pass and bounded by the actual space reserved by the caller.
  bool prepare(uint32_t size, const uint8_t* image, uint32_t capacity,
               bool compress = ota_external_slot_deflate_supported(), ExternalSlotBuffers* scratch = nullptr) {
    if (!capacity || size < 8 || size > mota_nrf52_application_ceiling() - mota_nrf52_app_base()) return false;
    limit = size;
    if (compress) {
      if (!scratch) owned.reset(new (std::nothrow) ExternalSlotBuffers);
      buffers = scratch ? scratch : owned.get();
    }
    if (buffers && !image) {
      limit = slot_frame_bound(size);
      if (limit > capacity) limit = capacity;
    } else if (buffers) {
      uint32_t bytes = 0;
      for (uint32_t pos = 0; pos < size;) {
        const uint16_t n = size - pos < MOTA_SLOT_BLOCK_BYTES ? size - pos : MOTA_SLOT_BLOCK_BYTES;
        const uint16_t h = encode_slot_block(image + pos, n, buffers->frame + 2);
        if (!h) return false;
        bytes += 2 + (h & ~MOTA_SLOT_BLOCK_RAW);
        pos += n;
        if (NRF_WDT->RUNSTATUS) mesh::nrf52_reload_watchdog();
      }
      if (bytes < size) limit = bytes;
      else { owned.reset(); buffers = nullptr; }
    }
    return limit <= capacity;
  }

  bool framed() const { return buffers != nullptr; }

  template<class Write>
  bool append(const uint8_t* data, uint32_t len, bool final, Write write) {
    if (!buffers) {
      if (len > limit - stored || !write(stored, data, len)) return false;
      stored += len;
      return true;
    }
    while (len) {
      uint32_t n = MOTA_SLOT_BLOCK_BYTES - fill;
      if (n > len) n = len;
      memcpy(buffers->plain + fill, data, n);
      fill += n;
      len -= n;
      data += n;
      if (fill == MOTA_SLOT_BLOCK_BYTES || (final && !len)) {
        uint8_t* frame = buffers->frame;
        const uint16_t h = encode_slot_block(buffers->plain, fill, frame + 2);
        const uint32_t bytes = 2u + (h & ~MOTA_SLOT_BLOCK_RAW);
        memcpy(frame, &h, 2);
        if (!h || bytes > limit - stored || !write(stored, frame, bytes)) return false;
        stored += bytes;
        fill = 0;
        if (NRF_WDT->RUNSTATUS) mesh::nrf52_reload_watchdog();
      }
    }
    return true;
  }

  bool finish(uint32_t size) {
    const bool complete = stored && !fill && (buffers || stored == size);
    owned.reset();
    buffers = nullptr;
    return complete;
  }

  bool seal(OtaBootSlot& slot) {
    if (buffers) slot.media |= stored << 8;
    return finish(slot.size) && boot_slot_storage_valid(slot);
  }
};

// With no digest only inspect the vectors. Otherwise authenticate every
// decoded byte, compare snapshots to live flash and reject trailing data.
template<class Read>
bool read_external_slot(const OtaBootSlot& slot, Read read, uint8_t* digest, const uint8_t* image = nullptr,
                        ExternalSlotBuffers* b = nullptr) {
  if (slot.size < 8 || !boot_slot_storage_valid(slot)) return false;
  if (!(slot.media >> 8)) {
    if (digest) return hash_boot_slot(slot.size, read, image, digest);
    uint8_t vectors[8];
    return read(0, vectors, sizeof vectors) && boot_slot_vectors(vectors, slot.size);
  }
  if (!ota_external_slot_deflate_supported()) return false;
  std::unique_ptr<ExternalSlotBuffers> owned;
  if (!b) {
    owned.reset(new (std::nothrow) ExternalSlotBuffers);
    b = owned.get();
  }
  if (!b) return false;
  SHA256 sha;
  const uint32_t stored = boot_slot_storage_bytes(slot);
  uint32_t offset = 0;
  for (uint32_t pos = 0; pos < slot.size;) {
    const uint16_t plain = slot.size - pos < MOTA_SLOT_BLOCK_BYTES ? slot.size - pos : MOTA_SLOT_BLOCK_BYTES;
    uint16_t header;
    if (stored - offset < 2 || !read(offset, reinterpret_cast<uint8_t*>(&header), 2)) return false;
    const uint16_t n = header & ~MOTA_SLOT_BLOCK_RAW;
    offset += 2;
    if (!n || n > plain || n > stored - offset || !read(offset, b->frame, n) ||
        !decode_slot_block(header, b->frame, plain, b->plain)) return false;
    if (!digest) return boot_slot_vectors(b->plain, slot.size);
    if (image && memcmp(image + pos, b->plain, plain)) return false;
    sha.update(b->plain, plain);
    offset += n;
    pos += plain;
    if (NRF_WDT->RUNSTATUS) mesh::nrf52_reload_watchdog();
  }
  sha.finalize(digest, 32);
  return offset == stored;
}

} }
