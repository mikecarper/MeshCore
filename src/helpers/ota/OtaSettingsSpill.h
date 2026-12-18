#pragma once
#include "OtaFlashLayout_nrf52.h"

#if MOTA_SETTINGS_ENABLED
#include <InternalFileSystem.h>
#endif

namespace mesh {
namespace ota {

// InternalFS consists of 224 logical 128-byte blocks in seven physical erase
// pages. An erased block can still belong to a file. Use LittleFS's allocator
// traversal, including metadata pairs and in-flight files, never a 0xff test.
// Compact the free space logically. The mask is also the mapping read by
// OTAFIX. Moving or erasing live files would require a second, crash-safe
// filesystem and would put the settings at risk during a brownout.
struct SettingsPages {
  uint8_t mask = 0;
  uint32_t bytes() const {
    uint32_t size = 0;
    for (unsigned m = mask; m; m &= m - 1u) size += MOTA_NRF52_FLASH_PAGE;
    return size;
  }
  uint32_t address(uint32_t offset) const {
    for (unsigned i = 1; i < 7; ++i) {
      if (!(mask & (1u << i))) continue;
      if (offset < MOTA_NRF52_FLASH_PAGE)
        return MOTA_NRF52_APP_END + i * MOTA_NRF52_FLASH_PAGE + offset;
      offset -= MOTA_NRF52_FLASH_PAGE;
    }
    return 0;
  }
};

#if MOTA_SETTINGS_ENABLED
extern "C" bool mesh_flash_nrf5x_flush_checked(void);

// Switch just InternalFS to a read-only block device while its free pages
// hold the end of the transfer. Never hold the filesystem mutex across packets.
// Reset drops the reservation automatically. All borrowed bytes were outside
// the filesystem's allocation graph and remain ordinary free blocks.
struct OtaSettingsReservation {
  const lfs_config* original = nullptr;
  lfs_config readonly = {};
  const void* owner = nullptr;
  SettingsPages held;

  static int visit(void* context, lfs_block_t block) {
    if (block >= 224) return LFS_ERR_CORRUPT;
    *static_cast<uint8_t*>(context) |= 1u << (block / 32u);
    return 0;
  }
  SettingsPages inspect(const void* claimant = nullptr, uint32_t need = 0) {
    SettingsPages pages;
    lfs_t* fs = InternalFS._getFS();
    if (!fs->cfg) return pages;
    InternalFS._lockFS();
    if (owner) {
      if (owner == claimant) pages = held;
    } else if (fs->cfg && fs->cfg->block_size == 128 && fs->cfg->block_count == 224 &&
               fs->root[0] < 224 && fs->root[1] < 224) {
      uint8_t used = 1;
      bool busy = false;
      for (lfs_file_t* f = fs->files; f; f = f->next)
        if (f->flags & (LFS_O_WRONLY | LFS_F_DIRTY | LFS_F_WRITING)) busy = true;
      if (!busy && !lfs_traverse(fs, visit, &used)) {
        for (unsigned i = 1; i < 7; ++i) {
          if (!(used & (1u << i))) pages.mask |= 1u << i;
          if (need && pages.bytes() >= need) break;
        }
      }
      if (claimant && need && need <= pages.bytes()) {
        if (mesh_flash_nrf5x_flush_checked()) {
          original = fs->cfg;
          readonly = *original;
          readonly.prog = [](const lfs_config*, lfs_block_t, lfs_off_t, const void*, lfs_size_t) -> int {
            return LFS_ERR_NOSPC;
          };
          readonly.erase = [](const lfs_config*, lfs_block_t) -> int { return LFS_ERR_NOSPC; };
          fs->cfg = &readonly;
          owner = claimant;
          held = pages;
        } else pages = {};
      }
    }
    InternalFS._unlockFS();
    return pages;
  }
  void release(const void* claimant) {
    if (!owner || claimant != owner) return;
    InternalFS._lockFS();
    InternalFS._getFS()->cfg = original;
    owner = nullptr;
    original = nullptr;
    held = {};
    InternalFS._unlockFS();
  }
};
#else
struct OtaSettingsReservation {
  static constexpr const void* owner = nullptr;
  SettingsPages inspect(const void* = nullptr, uint32_t = 0) { return {}; }
  void release(const void*) {}
};
#endif
inline OtaSettingsReservation& ota_settings() {
  static OtaSettingsReservation instance;
  return instance;
}

} // namespace ota
} // namespace mesh
