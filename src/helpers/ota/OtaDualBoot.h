#pragma once

#include "OtaBootSlot.h"


namespace mesh {
namespace ota {

// Storage writes complete and verify before save publishes a descriptor.
// A missing descriptor succeeds with size zero. An unreadable catalog fails.
bool ota_dual_boot_available();
#ifdef MESHCORE_DUAL_SETTINGS
bool ota_paired_slots();
bool ota_pair_supported();
bool ota_pair_slots(const OtaBootSlot& app);
bool ota_unpair_slots(const uint8_t expected[8]);
#endif
// Explicit slot setup only. Discovery must be read-only.
bool ota_dual_boot_prepare_journal();
uint32_t ota_dual_boot_inplace_limit();
#ifdef MOTA_TRACKER_SLOTS
bool ota_tracker_bootloader_ready();
#ifdef MOTA_T1000_MANUAL_SLOTS
bool ota_t1000_slot_deflate_supported();
#endif
#ifdef MOTA_X1_LFS_SLOTS
bool ota_x1_slot_deflate_supported();
#ifndef MOTA_CUSTOM_LFS_SLOTS
bool ota_x1_legacy_journal();
#endif
#endif
#endif
bool ota_dual_boot_catalog_incompatible();
bool ota_dual_boot_load(char slot, OtaBootSlot& out);
bool ota_dual_boot_live(uint32_t& size, uint8_t hash[32]);
bool ota_dual_boot_save(char slot, const OtaBootSlot& value);
#if defined(MOTA_BOOT_SLOTS_SUPPORTED) && defined(COMPANION_RADIO_FULL)
bool ota_slot_upload_busy();
#else
inline bool ota_slot_upload_busy() { return false; }
#endif
bool ota_slot_trial_supported();
bool ota_slot_trial_arm(const OtaBootSlot slots[2]);
bool ota_dual_boot_exchange(const OtaBootSlot expected[2]);
bool ota_dual_boot_arm(const OtaBootSlot& target, uint32_t live_size, const uint8_t live_hash[32]);
// next is 'A', 'B', or zero when the running application will boot again.
bool ota_dual_boot_next(char& next);
bool ota_dual_boot_selection_pending();
bool ota_dual_boot_set_next(char slot, uint32_t live_size, const uint8_t live_hash[32]);

} // namespace ota
} // namespace mesh
