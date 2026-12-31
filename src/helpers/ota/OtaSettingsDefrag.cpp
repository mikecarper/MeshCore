#include "OtaSettingsDefrag.h"
#if MOTA_SETTINGS_DEFRAG
#include "OtaBlInfo.h"
#include "OtaResident.h"
#include "OtaRollback.h"
#include <SHA256.h>
#include <flash/flash_nrf5x.h>
#include "SettingsCompaction.h"
#include <new>
#include <stdio.h>

extern "C" bool mesh_flash_nrf5x_program_word(uint32_t addr, uint32_t value);

namespace mesh { namespace ota {
namespace {
using namespace compact;
const auto* const disk = reinterpret_cast<const uint8_t*>(MOTA_NRF52_APP_END);
auto* const arena = reinterpret_cast<uint8_t*>(MOTA_NRF52_HYBRID_RAM_START);
static_assert(SIZE + MOTA_NRF52_APP_END == MOTA_NRF52_BL_START, "unexpected InternalFS");
bool writePage(unsigned i, const uint8_t* data) {
  if (i >= PAGES) return false;
  const uint32_t addr = MOTA_NRF52_APP_END + i * PAGE;
  const int n = flash_nrf5x_write(addr, data, PAGE);
  if (!mesh_flash_nrf5x_flush_checked() || n != PAGE) return false;
  const auto* actual = reinterpret_cast<const volatile uint8_t*>(addr);
  for (unsigned j = 0; j < PAGE; ++j) if (data[j] != actual[j]) return false;
  return true;
}
void wipe(unsigned n) {
  volatile uint8_t* p = arena;
  while (n--) *p++ = 0;
}

void run(lfs_t* fs, bool apply, unsigned expected, char* reply) {
  strcpy(reply, "ERR settings unavailable or busy");
  if (!fs->cfg || fs->cfg->block_size != BLOCK || fs->cfg->block_count != SIZE/BLOCK ||
      fs->root[0] >= SIZE/BLOCK || fs->root[1] >= SIZE/BLOCK ||
      fs->dirs || fs->files || ota_settings().owner || locked(disk) ||
      !standard(disk) || !standard(disk + BLOCK)) return;
  uint8_t used = 1;
  uint32_t word;
  memcpy(&word, disk + INTENT, 4);
  if (word != UINT32_MAX || lfs_traverse(fs, OtaSettingsReservation::visit, &used)) return;
  SettingsPages free;
  free.mask = 0x7e & ~used;
  unsigned before = MOTA_NRF52_WORK_SPILL + free.bytes();
  unsigned after = before;
  // Touch the staging arena only after establishing exclusive use. Clear
  // any copies of the identity and preferences on every normal exit.
  struct ClearImage { ~ClearImage() { wipe(sizeof(Image)); } } clear;
  auto* image = new (arena) Image;
  uint8_t planned = 0;
  const unsigned backup = free.mask ? __builtin_ctz(free.mask) : 0;
  if (backup && used != 1 && image->make(fs, free.mask, backup, planned)) {
    SettingsPages available;
    available.mask = 0x7e & ~planned;
    after = MOTA_NRF52_WORK_SPILL + available.bytes();
  }
  if (!apply) {
    snprintf(reply, 160, "defrag spill=%u after=%u", before, after > before ? after : before);
    return;
  }
  if (after <= before || (expected && expected != after)) {
    strcpy(reply, "ERR no gain or plan changed");
    return;
  }
  if (!mesh_flash_nrf5x_flush_checked()) return;
  bool switching = false;
  const bool ok = commit(*image, planned, backup, disk, writePage, [&](unsigned offset, uint32_t value) {
    switching = offset == INTENT;
    return mesh_flash_nrf5x_program_word(MOTA_NRF52_APP_END + offset, value);
  });
  if (!switching) {
    strcpy(reply, "ERR could not verify settings recovery copy");
    return;
  }
  // Reuse the existing v1 cache allocations. Once the switch starts,
  // never resume with directory entries from the old tree.
  if (!ok) NVIC_SystemReset();
  const auto* cfg = fs->cfg;
  lfs_config reuse = *cfg;
  reuse.read_buffer = fs->rcache.buffer;
  reuse.prog_buffer = fs->pcache.buffer;
  reuse.lookahead_buffer = fs->free.buffer;
  if (lfs_mount(fs, &reuse)) NVIC_SystemReset();
  fs->cfg = cfg;
  uint8_t actual = 1;
  if (lfs_traverse(fs, OtaSettingsReservation::visit, &actual) || actual != planned) NVIC_SystemReset();
  snprintf(reply, 160, "OK defrag spill=%u after=%u", before, after);
}
} // namespace

bool recoverSettingsDefrag() {
  const bool ok = compact::recover(disk, arena, writePage);
  wipe(compact::PAGE);
  return ok;
}

void settingsDefrag(const char* args, char* reply) {
  const bool apply = !strcmp(args, "apply") || !strncmp(args, "apply ", 6);
  unsigned expected = 0;
  if (apply && args[5]) {
    for (const char* p = args + 6; *p; ++p) {
      if (*p < '0' || *p > '9' || expected > 3276) { expected = 0; break; }
      expected = expected * 10 + *p - '0';
    }
  }
  if ((!apply && *args && strcmp(args, "preview")) || (apply && args[5] && !expected)) {
    strcpy(reply, "ERR ota defrag [preview|apply [bytes]]");
    return;
  }
  const auto caps = ota_bootloader_ram_caps();
  if (!ota_bootloader_supports_hybrid(caps) || !caps.settings_spill ||
      ota_nrf52_effective_stage_ceiling() != MOTA_NRF52_STAGE_CEILING_EXPANDED ||
      ota_nrf52_trial_pending()) {
    strcpy(reply, "ERR settings spill unavailable");
    return;
  }
#if defined(MESH_NRF52_RESIDENT_UPDATE)
  if (!mesh_nrf52_has_s140()
#if MOTA_PREAPP_PAGES >= 37
      || ota_s140_loan || !ota_s140_intact()
#endif
#if defined(MESH_GP37_STANDARD_PACK)
      || ota_full_loan
#endif
     ) {
    strcpy(reply, "ERR restore S140 first");
    return;
  }
#endif
  InternalFS._lockFS();
  run(InternalFS._getFS(), apply, expected, reply);
  InternalFS._unlockFS();
}
} }
#endif
