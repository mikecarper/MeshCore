#include "OtaT1000BookLayout.h"
#include <cassert>
#include <algorithm>
#include <vector>
using namespace mesh::ota;

struct Flash {
  std::vector<uint8_t> data = std::vector<uint8_t>(t1000_slots::capacity, 0xff);
  uint32_t failAt = UINT32_MAX, last = 0, writes = 0, limit = UINT32_MAX;
  bool allowBook = false, id = true, disconnectAtEnd = false;
  bool identified() { return id && !(disconnectAtEnd && last == data.size()); }
  bool read(uint32_t offset, uint8_t* buf, uint32_t n) {
    if (offset == failAt) return false;
    assert(n && offset <= data.size() && n <= data.size() - offset);
    memcpy(buf, data.data() + offset, n);
    last = offset + n;
    return true;
  }
  bool program(uint32_t off, const uint8_t* buf, uint32_t n) {
    assert(n == 24 && (off == 0 || off == book_nor::label));
    assert(last == data.size() || (allowBook && last <= t1000_slots::headerGuard + 24));
    writes++;
    memcpy(data.data() + off, buf, std::min(limit, n));
    return limit >= n;
  }
};

static void checkBooks() {
  using namespace book_nor;
  using t1000_slots::capacity;
  using namespace t1000_slots;
  Flash flash;
  flash.allowBook = true;
  BlankScan scan;
  Region region;
  region.end = capacity - 3 * 655360;
  uint32_t addr = 0;
  const uint32_t blocks = (region.end - base) / sector;
  assert(region.address(0, 0, sector, addr) && addr == base);
  assert(region.address(blocks - 1, sector - 1, 1, addr) && addr == region.end - 1);
  assert(!region.address(blocks, 0, 1, addr) && !region.address(UINT32_MAX, 0, 1, addr));
  assert(!region.address(0, sector - 1, 2, addr) && !region.address(0, 0, UINT32_MAX, addr));
  assert(!Region{}.address(0, 0, 1, addr));
  auto run = [&](bool owned) {
    scan.start(region, owned);
    while (scan.pending()) {
      auto cursor = scan.cursor;
      scan.step(flash);
      assert(scan.cursor - cursor <= 8192);
    }
  };
  unsigned formats = 0;
  auto format = [&]() { ++formats; flash.data[base] = 1; return true; };
  flash.data.back() = 0;
  run(false);
  assert(!create(flash, scan, region, format) && !formats && !flash.writes);
  flash.data.back() = 0xff;
  flash.failAt = first;
  run(false);
  assert(!scan.complete() && !create(flash, scan, region, format) && !formats && !flash.writes);
  flash.failAt = UINT32_MAX;
  run(false);
  assert(scan.complete() && !flash.writes);
  assert(create(flash, scan, region, format) && formats == 1 && flash.writes == 2);
  assert(inspect(flash, region) == State::Formatted);
  Layout readBack;
  assert(inspect(flash, false, &readBack) == TrackerSlotState::Owned && readBack.start() == region.end);
  assert(!create(flash, scan, region, format) && formats == 1);
  for (unsigned i = 0; i < 3; ++i) flash.data[region.end + i * readBack.span] = uint8_t(i);
  std::fill(flash.data.begin() + label, flash.data.begin() + region.end, 0xff);
  flash.data[region.end - 1] = 0;
  run(true);
  assert(!create(flash, scan, region, format) && formats == 1);
  flash.data[region.end - 1] = 0xff;
  run(true);
  flash.limit = 8; // power interrupted before the book label was complete
  assert(!create(flash, scan, region, format) && formats == 2);
  assert(inspect(flash, region) == State::Unavailable);
  run(true);
  assert(!create(flash, scan, region, format) && formats == 2);
  for (unsigned i = 0; i < 3; ++i) assert(flash.data[region.end + i * readBack.span] == i);
  // OTA claimed the chip between scan and first upload.
  flash = Flash();
  run(false);
  memcpy(flash.data.data(), owner, 16);
  assert(!create(flash, scan, region, format) && formats == 2 && flash.writes == 0);
}

int main() {
  checkBooks();
  using namespace t1000_slots;
  Flash flash;
  Layout layout;
  auto claimBlank = [&]() { return claim(flash, layout, []() { return 102400u; }) == TrackerSlotState::Owned; };
  assert(inspect(flash, false) == TrackerSlotState::Unchecked && flash.last == headerGuard && flash.writes == 0);
  // An unknown format can have blank superblocks and programming at the very end.
  flash.data.back() = 0xfe;
  assert(inspect(flash, true) == TrackerSlotState::Occupied && !claimBlank() && !flash.writes);
  flash.data.back() = 0xff;
  flash.id = false;
  assert(inspect(flash, false) == TrackerSlotState::Unavailable && !claimBlank() && !flash.writes);
  flash.id = true;
  flash.failAt = first;
  assert(inspect(flash, true) == TrackerSlotState::Unavailable && !claimBlank() && !flash.writes);
  flash.failAt = UINT32_MAX;
  flash.disconnectAtEnd = true;
  assert(!claimBlank() && !flash.writes);
  flash.disconnectAtEnd = false;
  assert(inspect(flash, true) == TrackerSlotState::Ready && flash.last == capacity && !flash.writes);
  assert(claimBlank() && flash.writes == 1);

  assert(inspect(flash, false, &layout) == TrackerSlotState::Owned && layout.packed && layout.span == 102400);
  assert(layout.fits(capacity - layout.span * 3, layout.span));
  assert(!layout.fits(layout.start()-1, 1) && !layout.fits(layout.start(), layout.span+1));
  flash.data[first] = 0x42; // owned snapshot content must survive a repeated claim
  assert(claimBlank() && flash.writes == 1 && flash.data[first] == 0x42);
  flash.data[510] = 0x55; flash.data[511] = 0xaa;
  assert(inspect(flash, false) == TrackerSlotState::Occupied && !claimBlank() && flash.writes == 1);
  flash.data[510] = flash.data[511] = 0xff;
  flash.data[4096] = 0;
  assert(!claimBlank() && flash.writes == 1);
  flash = Flash();
  flash.limit = 8; // cut power while publishing the ownership marker
  assert(!claimBlank() && flash.writes == 1);
  assert(inspect(flash, false) == TrackerSlotState::Occupied && !claimBlank() && flash.writes == 1);
  assert(Layout{}.fits(first, extent) && Layout{}.fits(first + extent, 1) && Layout{}.fits(first + 2 * extent, extent));
  assert(!Layout{}.fits(first + 1, 16) && !Layout{}.fits(first - extent, extent) && !Layout{}.fits(capacity, 4));
  assert(!Layout{}.fits(first, 0) && !Layout{}.fits(first, extent + 1));
  for (uint32_t invalid : {4096u, 65537u, extent + 4096}) {
    flash = Flash();
    memcpy(flash.data.data(), packedOwner, 16);
    put32(flash.data.data()+16, invalid);
    put32(flash.data.data()+20, ~invalid);
    assert(inspect(flash, true) == TrackerSlotState::Occupied && !claimBlank() && !flash.writes);
  }
  put32(flash.data.data()+16, 102400);
  assert(inspect(flash, false) == TrackerSlotState::Occupied);
  flash = Flash();
  memcpy(flash.data.data(), owner, 16);
  assert(inspect(flash, true, &layout) == TrackerSlotState::Owned && !layout.packed && layout.span == extent);
  assert(claimBlank() && !flash.writes);
  assert(spanForStream(0) == 0 && spanForStream(1234) == 65536 && spanForStream(extent-4) == extent);
  assert(spanForStream(91111) == 102400 + 4096 && spanForStream(extent-3) == 0);
}
