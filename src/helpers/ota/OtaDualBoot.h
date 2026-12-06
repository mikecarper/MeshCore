#pragma once

#include "OtaBootSlot.h"


namespace mesh {
namespace ota {

// Storage writes complete and verify before save publishes a descriptor.
// A missing descriptor succeeds with size zero. An unreadable catalog fails.
bool ota_dual_boot_available();
bool ota_dual_boot_catalog_incompatible();
bool ota_dual_boot_load(char slot, OtaBootSlot& out);
bool ota_dual_boot_live(uint32_t& size, uint8_t hash[32]);
bool ota_dual_boot_save(char slot, const OtaBootSlot& value);
bool ota_dual_boot_arm(const OtaBootSlot& target, uint32_t live_size, const uint8_t live_hash[32]);

} // namespace ota
} // namespace mesh
