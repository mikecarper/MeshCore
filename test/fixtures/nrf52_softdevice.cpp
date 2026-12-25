#include <cassert>
#include "helpers/ota/OtaRawBootStage.h"
#include "helpers/ota/OtaBootloaderUpdate.h"
using namespace mesh::ota;

int main() {
#ifdef MESH_NRF52_S113
  constexpr uint32_t base = 0x1c000, other = 0x26000;
  static_assert(OTA_BOOT_CONTINUITY_FAMILY == 113);
#else
  constexpr uint32_t base = 0x26000, other = 0x1c000;
  static_assert(OTA_BOOT_CONTINUITY_FAMILY == 140);
#endif
  constexpr uint32_t size = 696 * 1024;
  constexpr auto layout = OtaRawBootLayout::SharedInternal;
  assert(ota_raw_boot_layout_fits(layout, base, size, 0xed000));
  assert(!ota_raw_boot_layout_fits(layout, other, size, 0xed000));
  uint32_t start, flash, ram;
  assert(mota_nrf52_hybrid_stage_plan(150 * 1024, base, base + size, 0xed000,
                                        start, flash, ram));
  assert(!mota_nrf52_hybrid_stage_plan(150 * 1024, other, other + size, 0xed000,
                                        start, flash, ram));
}
