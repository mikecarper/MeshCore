#if defined(NRF52_PLATFORM) && defined(ENABLE_OTA) && defined(MOTA_T1000_MANUAL_SLOTS)

#include "OtaTrackerSlots.h"
#ifdef MESHCORE_WHOLE_BANKS
#include "whole_bank.h"
#endif
#include "OtaT1000SlotLayout.h"
#include "OtaBootSlotHash.h"
#include "OtaDualBoot.h"
#include "OtaSelf.h"
#include "OtaSlotDeflate.h"
#include "OtaStore.h"
#include <stdlib.h>
#include <Arduino.h>
#include "CompanionNorFlash.h"

namespace mesh { namespace ota {
namespace {
using nor::Flash;

const uint8_t* runningImage() {
  return reinterpret_cast<const uint8_t*>(uintptr_t(mota_nrf52_app_base()));
}

using t1000_slots::Layout;

bool valid(const OtaBootSlot& s, const Layout& layout) {
  return s.size >= 8 && s.size <= mota_nrf52_application_ceiling() - mota_nrf52_app_base() &&
         (layout.packed ? s.media == MOTA_SLOT_MEDIA_T1000_DEFLATE && layout.fits(s.offset, 1) :
                          s.media == MOTA_SLOT_MEDIA_T1000 && layout.fits(s.offset, s.size));
}

bool unusedSlot(const Layout& layout, uint32_t size, const OtaBootSlot slots[2], OtaBootSlot& next) {
  if (!slots) return false;
  for (unsigned i = 0; i < 2; ++i) if (slots[i].size && !valid(slots[i], layout)) return false;
  if (slots[0].size && slots[1].size && slots[0].offset == slots[1].offset) return false;
  next = {layout.packed ? MOTA_SLOT_MEDIA_T1000_DEFLATE : MOTA_SLOT_MEDIA_T1000, layout.start(), size, {}};
  while (next.offset == slots[0].offset || next.offset == slots[1].offset) next.offset += layout.span;
  return valid(next, layout);
}

struct Scratch {
  uint8_t* p;
  explicit Scratch(uint32_t bytes) : p(static_cast<uint8_t*>(malloc(bytes))) {}
  ~Scratch() { free(p); }
};

template<class Append>
uint32_t pack(const uint8_t* image, uint32_t size, Append append) {
  Scratch scratch(MOTA_SLOT_BLOCK_BYTES);
  if (!scratch.p) return 0;
  uint32_t bytes = 0;
  for (uint32_t pos = 0; pos < size;) {
    const uint16_t plain = size - pos < MOTA_SLOT_BLOCK_BYTES ? size - pos : MOTA_SLOT_BLOCK_BYTES;
    const uint16_t h = encode_slot_block(image + pos, plain, scratch.p);
    const uint8_t le[] = {uint8_t(h), uint8_t(h >> 8)};
    const uint16_t n = h & ~MOTA_SLOT_BLOCK_RAW;
    if (!n || !append(le, 2) || !append(scratch.p, n)) return 0;
    bytes += 2 + n;
    pos += plain;
    if (NRF_WDT->RUNSTATUS) mesh::nrf52_reload_watchdog();
  }
  return bytes;
}

uint32_t measure(const uint8_t* image, uint32_t size) {
  return pack(image, size, [](const uint8_t*, uint32_t) { return true; });
}

uint32_t runningSpan() {
  SelfFwInfo info;
  const uint32_t base = mota_nrf52_app_base();
  if (!ota_self_firmware(info) || !info.valid || !info.image_len ||
      info.image_len > mota_nrf52_application_ceiling() - base) return 0;
  return t1000_slots::spanForStream(measure(runningImage(), info.image_len));
}

bool owned(Flash& io, Layout& layout) {
  return io.open() && t1000_slots::inspect(io, false, &layout) == TrackerSlotState::Owned &&
         (!layout.packed || ota_t1000_slot_deflate_supported());
}

// NOR programs cannot straddle a page. Pack the byte stream once and write
// arbitrary-sized frame headers/payloads through one bounded page buffer.
class Writer {
  Flash& io;
  const uint32_t start, bound;
  uint32_t written = 0, fill = 0;
  uint8_t bytes[256];
public:
  Writer(Flash& f, uint32_t offset, uint32_t limit) : io(f), start(offset), bound(limit) {}
  bool flush() {
    if (!fill) return true;
    if (!(written % 4096) && !io.erase(start + written)) return false;
    if (!io.program(start + written, bytes, fill)) return false;
    written += fill;
    fill = 0;
    return true;
  }
  bool append(const uint8_t* src, uint32_t len) {
    if (len > bound - written - fill) return false;
    while (len) {
      uint32_t n = sizeof bytes - fill;
      if (n > len) n = len;
      memcpy(bytes + fill, src, n);
      fill += n; src += n; len -= n;
      if (fill == sizeof bytes && !flush()) return false;
    }
    return true;
  }
};

// Fingerprint and compare the uncompressed application exactly as for a raw
// slot. On discovery, only the first decoded block is needed for vector checks.
bool verifyPacked(Flash& io, const OtaBootSlot& s, const Layout& layout,
                  const uint8_t* image, uint8_t* digest) {
  uint8_t le[4];
  if (!io.read(s.offset, le, 4)) return false;
  const uint32_t length = t1000_slots::read32(le);
  if (length < 3 || length > layout.span - 4) return false;
  Scratch scratch(2 * MOTA_SLOT_BLOCK_BYTES);
  if (!scratch.p) return false;
  auto* plain = scratch.p + MOTA_SLOT_BLOCK_BYTES;
  SHA256 sha;
  uint32_t read = 0;
  for (uint32_t pos = 0; pos < s.size;) {
    if (length - read < 2 || !io.read(s.offset + 4 + read, le, 2)) return false;
    read += 2;
    const uint16_t h = uint16_t(le[1]) << 8 | le[0];
    const uint16_t n = h & ~MOTA_SLOT_BLOCK_RAW;
    const uint16_t expected = s.size - pos < MOTA_SLOT_BLOCK_BYTES ? s.size - pos : MOTA_SLOT_BLOCK_BYTES;
    if (!n || n > expected || n > length - read || !io.read(s.offset + 4 + read, scratch.p, n) ||
        !decode_slot_block(h, scratch.p, expected, plain) ||
        (pos == 0 && !boot_slot_vectors(plain, s.size)) ||
        (image && memcmp(image + pos, plain, expected))) return false;
    if (!digest) return true;
    sha.update(plain, expected);
    read += n;
    pos += expected;
    if (NRF_WDT->RUNSTATUS) mesh::nrf52_reload_watchdog();
  }
  if (read != length) return false;
  sha.finalize(digest, 32);
  return true;
}

#ifdef MOTA_BOOT_SLOT_UPLOAD_SUPPORTED
class TrackerUpload final : public OtaSlotUpload {
  Flash io;
  Layout layout;
  OtaBootSlot next{};
  Writer* writer = nullptr;
  uint8_t* block = nullptr;
  uint16_t fill = 0;
  uint32_t encoded = 0;
  bool flushBlock() {
    if (!fill) return true;
    uint8_t* packed = block + MOTA_SLOT_BLOCK_BYTES;
    uint16_t h = encode_slot_block(block, fill, packed);
    uint16_t n = h & ~MOTA_SLOT_BLOCK_RAW;
    uint8_t header[] = {uint8_t(h), uint8_t(h >> 8)};
    if (!n || !writer->append(header, 2) || !writer->append(packed, n)) return false;
    fill = 0;
    encoded += 2u + n;
    return true;
  }
  bool writeChunk(uint32_t, const uint8_t* data, uint32_t len) override {
    if (!layout.packed) return writer->append(data, len);
    while (len) {
      uint32_t n = MOTA_SLOT_BLOCK_BYTES - fill;
      if (n > len) n = len;
      memcpy(block + fill, data, n);
      data += n; len -= n; fill += n;
      if (fill == MOTA_SLOT_BLOCK_BYTES && !flushBlock()) return false;
    }
    return true;
  }
  bool seal(OtaBootSlot& out) override {
    if (!flushBlock() || !writer->flush()) return false;
    if (layout.packed) {
      // The encoded length becomes known only after receiving the last block.
      // The erased header is programmable exactly once without erasing its page.
      free(block); block = nullptr;
      uint8_t length[4];
      t1000_slots::put32(length, encoded);
      if (!io.program(next.offset, length, sizeof length) ||
          !verifyPacked(io, next, layout, nullptr, next.sha256)) return false;
    } else if (!hash_boot_slot(size, [&](uint32_t p, uint8_t* b, uint32_t n) {
      return io.read(next.offset + p, b, n);
    }, nullptr, next.sha256)) return false;
    out = next;
    return true;
  }
public:
  explicit TrackerUpload(uint32_t size) : OtaSlotUpload(size) {}
  ~TrackerUpload() override { free(block); delete writer; }
  bool open(const OtaBootSlot slots[2]) {
    if (!owned(io, layout) || !unusedSlot(layout, size, slots, next)) return false;
    writer = new (std::nothrow) Writer(io, next.offset, layout.span);
    if (!writer || !layout.packed) return writer != nullptr;
    block = static_cast<uint8_t*>(malloc(2 * MOTA_SLOT_BLOCK_BYTES));
    const uint8_t erased[] = {255,255,255,255};
    return block && writer->append(erased, sizeof erased);
  }
};
#endif

class T1000Store : public OtaStore {
  // No mOTA package operations are permitted on this medium.
  bool begin(uint32_t) override { return false; }
  bool write(uint32_t, const uint8_t*, uint32_t) override { return false; }
  bool read(uint32_t, uint8_t*, uint32_t) const override { return false; }
  uint32_t capacity() const override { return 0; }
  uint32_t staged_size() const override { return 0; }
  void clear() override {}
#ifdef MOTA_BOOT_SLOT_UPLOAD_SUPPORTED
  bool supportsBootSlotUpload() const override { return true; }
  OtaSlotUpload* beginBootSlotUpload(uint32_t size, const OtaBootSlot slots[2]) override {
    auto* writer = new (std::nothrow) TrackerUpload(size);
    if (writer && writer->open(slots)) return writer;
    delete writer;
    return nullptr;
  }
#endif
  uint32_t bootSlotCapacity() override {
    Flash io;
    Layout layout;
    // Discovery compares logical image sizes. Saving separately checks the
    // measured encoded stream against the actual reserved extent.
    return owned(io, layout) ? mota_nrf52_application_ceiling() - mota_nrf52_app_base() : 0;
  }
  bool bootSlotPresent(const OtaBootSlot& s) override {
    Flash io;
    uint8_t vectors[8];
    Layout layout;
    if (!owned(io, layout) || !valid(s, layout)) return false;
    return layout.packed ? verifyPacked(io, s, layout, nullptr, nullptr) :
           io.read(s.offset, vectors, sizeof vectors) && boot_slot_vectors(vectors, s.size);
  }
  bool verifyBootSlot(const OtaBootSlot& s) override {
    Flash io;
    uint8_t sha[32], vectors[8];
    Layout layout;
    if (!owned(io, layout) || !valid(s, layout)) return false;
    if (layout.packed) return verifyPacked(io, s, layout, nullptr, sha) && !memcmp(sha, s.sha256, sizeof sha);
    return io.read(s.offset, vectors, sizeof vectors) && boot_slot_vectors(vectors, s.size) &&
           hash_boot_slot(s.size, [&](uint32_t p, uint8_t* b, uint32_t n) {
      return io.read(s.offset + p, b, n);
    }, nullptr, sha) && !memcmp(sha, s.sha256, sizeof sha);
  }
  bool saveBootSlot(const uint8_t* image, uint32_t size, const OtaBootSlot slots[2], OtaBootSlot& saved) override {
    Flash io;
    Layout layout;
    if (!image || !slots || size < 8 || !boot_slot_vectors(image, size) || !owned(io, layout)) return false;
    OtaBootSlot next{};
    if (!unusedSlot(layout, size, slots, next)) return false;
    if (layout.packed) {
      const uint32_t bytes = measure(image, size);
      if (!bytes || bytes > layout.span - 4) return false;
      Writer writer(io, next.offset, bytes + 4);
      uint8_t le[4];
      t1000_slots::put32(le, bytes);
      if (!writer.append(le, 4) ||
          pack(image, size, [&](const uint8_t* buf, uint32_t n) { return writer.append(buf, n); }) != bytes ||
          !writer.flush() || !verifyPacked(io, next, layout, image, next.sha256)) return false;
      saved = next;
      return true;
    }
    for (uint32_t p = 0; p < size; p += 256) {
      if (!(p % 4096) && !io.erase(next.offset + p)) return false;
      if (!io.program(next.offset + p, image + p, size - p > 256 ? 256 : size - p)) return false;
      if (NRF_WDT->RUNSTATUS) mesh::nrf52_reload_watchdog();
    }
    if (!hash_boot_slot(size, [&](uint32_t p, uint8_t* b, uint32_t n) {
      return io.read(next.offset + p, b, n);
    }, image, next.sha256)) return false;
    saved = next;
    return true;
  }
};
TrackerSlotReport inspectSlots(bool scan, bool setup) {
  Flash io;
  Layout layout;
  TrackerSlotReport result{TrackerSlotState::Unavailable, 0, 0, 0};
  if (!io.open()) return result;
  result.state = setup ? t1000_slots::claim(io, layout, runningSpan) :
                         t1000_slots::inspect(io, scan, &layout);
  result.capacity = t1000_slots::capacity;
  if (result.state == TrackerSlotState::Ready) {
    result.free = t1000_slots::capacity;
    result.slotBytes = runningSpan();
    if (!result.slotBytes) result.state = TrackerSlotState::Unavailable;
  }
  if (result.state == TrackerSlotState::Owned) {
    result.slotBytes = layout.span;
    OtaBootSlot slots[2];
    if (ota_read_boot_slots(slots)) {
      result.free = 3u * layout.span;
      for (const auto& s : slots) {
        if (!s.size) continue;
        if (!valid(s, layout)) { result.free = 0; break; }
        result.free -= layout.span;
      }
    }
  }
  return result;
}
} // namespace

#if MESH_READER_NOR
uint32_t measureBookSlotBlock(uint32_t offset, uint32_t size) {
  return measure(runningImage() + offset, size);
}
#endif

TrackerSlotReport t1000_boot_slot_probe(bool scan) {
  return inspectSlots(scan, false);
}

TrackerSlotReport t1000_boot_slot_setup() {
  return inspectSlots(true, true);
}

bool t1000_owned_slots_need_deflate() {
  Flash io;
  Layout layout;
  return io.open() && t1000_slots::inspect(io, false, &layout) == TrackerSlotState::Owned && layout.packed;
}
OtaStore& t1000_boot_slot_store() {
  static T1000Store store;
  return store;
}

#ifdef MESHCORE_WHOLE_BANKS
bool bank_t1000_block(unsigned index, const wb_block& block, uint32_t& sector) {
  Flash io;
  Layout layout;
  if (!io.open() || index >= 2 * WB_BLOCKS) return false;
  auto state = t1000_slots::inspect(io, index == 1, &layout);
  if (index == 1 && state == TrackerSlotState::Ready)
    state = t1000_slots::sealBlank(io, layout, t1000_slots::extent);
  const uint32_t start = t1000_slots::capacity - 2 * WB_BLOCKS * WB_PAGE;
  if (state != TrackerSlotState::Owned || layout.start() > start) return false;
  if (index == 1) {
    uint8_t buf[256];
    for (uint32_t p = start; p < t1000_slots::capacity; p += sizeof buf) {
      if (!io.read(p, buf, sizeof buf)) return false;
      for (uint8_t b : buf) if (b != 255) return false;
      if (NRF_WDT->RUNSTATUS) mesh::nrf52_reload_watchdog();
    }
  }
  sector = (start + index * WB_PAGE) / 512;
  const auto* bytes = reinterpret_cast<const uint8_t*>(&block);
  for (unsigned n = 0; n < WB_PAGE; n += 256)
    if (!io.program(sector * 512 + n, bytes + n, 256)) return false;
  return io.identified();
}
#endif
} }
#endif
