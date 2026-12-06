#if defined(NRF52_PLATFORM) && defined(ENABLE_OTA) && defined(MOTA_T1000_MANUAL_SLOTS)

#include "OtaTrackerSlots.h"
#include "OtaT1000SlotLayout.h"
#include "OtaBootSlotHash.h"
#include "OtaDualBoot.h"
#include "OtaSelf.h"
#include "OtaSlotDeflate.h"
#include "OtaStore.h"
#include <stdlib.h>
#include <Arduino.h>
#include <helpers/nrf52/QspiFlashWake.h>
#include <hal/nrf_gpio.h>
#include <hal/nrf_qspi.h>

namespace mesh { namespace ota {
namespace {

constexpr uint32_t powerPin = 45; // T1000-E P1.13, active high
const nrf_qspi_pins_t pins = {19, 20, 21, 22, 23, 32};

// This peripheral is separate from the LR1110 SPI bus and both serial ports.
// Leave the chip in standard single-line SPI mode, including during probing.
class Flash {
  bool active = false;
  bool idle = false;
  alignas(4) uint8_t page[256];

  bool waitEvent(uint32_t timeout) {
    const uint32_t start = millis();
    while (!nrf_qspi_event_check(NRF_QSPI, NRF_QSPI_EVENT_READY)) {
      if (millis() - start >= timeout) return false;
      if (millis() != start) delay(1);
    }
    nrf_qspi_event_clear(NRF_QSPI, NRF_QSPI_EVENT_READY);
    return true;
  }
  bool instruction(uint8_t cmd, nrf_qspi_cinstr_len_t length, uint8_t* out) {
    nrf_qspi_cinstr_conf_t conf{};
    conf.opcode = cmd; conf.length = length;
    conf.io2_level = conf.io3_level = true;
    nrf_qspi_event_clear(NRF_QSPI, NRF_QSPI_EVENT_READY);
    nrf_qspi_cinstr_transfer_start(NRF_QSPI, &conf);
    if (!waitEvent(100)) return false;
    nrf_qspi_cinstrdata_get(NRF_QSPI, length, out);
    return true;
  }
  bool waitIdle(uint32_t timeout) {
    const uint32_t start = millis();
    uint8_t status;
    do {
      if (!instruction(0x05, NRF_QSPI_CINSTR_LEN_2B, &status)) return false;
      if (!(status & 1)) { idle = true; return true; }
      delay(1);
    } while (millis() - start < timeout);
    return false;
  }
  bool run(nrf_qspi_task_t task, uint32_t timeout) {
    nrf_qspi_event_clear(NRF_QSPI, NRF_QSPI_EVENT_READY);
    nrf_qspi_task_trigger(NRF_QSPI, task);
    return waitEvent(timeout);
  }
public:
  bool open() {
    if (NRF_QSPI->ENABLE) return false;
    nrf_gpio_pin_set(powerPin);
    nrf_gpio_cfg_output(powerPin);
    delay(3);
    mesh::nrf52::wakeQspiFlashBeforeActivate(pins);
    const uint32_t pads[] = {pins.sck_pin, pins.csn_pin, pins.io0_pin, pins.io1_pin, pins.io2_pin, pins.io3_pin};
    for (uint32_t pin : pads) {
      nrf_gpio_cfg(pin, NRF_GPIO_PIN_DIR_INPUT, NRF_GPIO_PIN_INPUT_DISCONNECT,
                   NRF_GPIO_PIN_NOPULL, NRF_GPIO_PIN_H0H1, NRF_GPIO_PIN_NOSENSE);
    }
    nrf_qspi_pins_set(NRF_QSPI, &pins);
    nrf_qspi_prot_conf_t prot{};
    prot.readoc = NRF_QSPI_READOC_FASTREAD; prot.writeoc = NRF_QSPI_WRITEOC_PP;
    prot.addrmode = NRF_QSPI_ADDRMODE_24BIT;
    nrf_qspi_ifconfig0_set(NRF_QSPI, &prot);
    nrf_qspi_phy_conf_t phy{};
    phy.sck_delay = 5; phy.spi_mode = NRF_QSPI_MODE_0; phy.sck_freq = NRF_QSPI_FREQ_32MDIV4;
    nrf_qspi_ifconfig1_set(NRF_QSPI, &phy);
    nrf_qspi_enable(NRF_QSPI);
    active = true;
    return run(NRF_QSPI_TASK_ACTIVATE, 3000) && waitIdle(3000) && identified();
  }
  ~Flash() {
    if (!active) return;
    nrf_gpio_pin_set(pins.csn_pin);
    nrf_gpio_cfg_output(pins.csn_pin);
    nrf_qspi_task_trigger(NRF_QSPI, NRF_QSPI_TASK_DEACTIVATE);
    nrf_qspi_disable(NRF_QSPI);
    const uint8_t nc = NRF_QSPI_PIN_NOT_CONNECTED;
    const nrf_qspi_pins_t disconnected = {nc, nc, nc, nc, nc, nc};
    nrf_qspi_pins_set(NRF_QSPI, &disconnected);
    const uint32_t pads[] = {pins.sck_pin, pins.io0_pin, pins.io1_pin, pins.io2_pin, pins.io3_pin};
    for (uint32_t p : pads) nrf_gpio_cfg_default(p);
    // An interrupted/busy program must retain power and a high CS until done.
    if (idle) {
      nrf_gpio_pin_clear(powerPin);
      nrf_gpio_cfg_default(pins.csn_pin);
    }
  }
  bool identified() {
    uint8_t id[3];
    return instruction(0x9f, NRF_QSPI_CINSTR_LEN_4B, id) &&
           (((uint32_t(id[0]) << 16) | (uint32_t(id[1]) << 8) | id[2]) == t1000_slots::jedec);
  }
  bool read(uint32_t p, uint8_t* out, uint32_t n) {
    if (!n || p >= t1000_slots::capacity || n > t1000_slots::capacity - p) return false;
    while (n) {
      const uint32_t skip = p & 3u;
      const uint32_t len = n > sizeof(page) - skip ? sizeof(page) - skip : n;
      nrf_qspi_read_buffer_set(NRF_QSPI, page, (skip + len + 3) & ~3u, p - skip);
      if (!run(NRF_QSPI_TASK_READSTART, 200)) return false;
      memcpy(out, page + skip, len);
      n -= len; p += len; out += len;
    }
    if (NRF_WDT->RUNSTATUS) mesh::nrf52_reload_watchdog();
    return true;
  }
  bool program(uint32_t p, const uint8_t* data, uint32_t n) {
    if (p % 4 || !n || n > 256 - p % 256 || p >= t1000_slots::capacity) return false;
    const uint32_t padded = (n + 3) & ~3u;
    memset(page, 0xff, padded);
    memcpy(page, data, n);
    nrf_qspi_write_buffer_set(NRF_QSPI, page, padded, p);
    idle = false;
    return run(NRF_QSPI_TASK_WRITESTART, 1000) && waitIdle(1000);
  }
  bool erase(uint32_t p) {
    if (p < t1000_slots::first || p >= t1000_slots::capacity || p % 4096) return false;
    nrf_qspi_erase_ptr_set(NRF_QSPI, p, NRF_QSPI_ERASE_LEN_4KB);
    idle = false;
    return run(NRF_QSPI_TASK_ERASESTART, 3000) && waitIdle(3000);
  }
};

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

} }
#endif
