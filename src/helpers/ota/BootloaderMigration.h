#pragma once

#if defined(OTA_BOOTLOADER_MIGRATION)
#include <stddef.h>
#include "BootloaderMigrationStore.h"

namespace mesh {
namespace ota {
void bootloader_migration_begin(FILESYSTEM *fs);
bool bootloader_migration_pending();
#if defined(MESH_GP37_STANDARD_PACK)
bool bootloader_migration_can_pack();
bool bootloader_migration_legacy_s140();
#endif
bool bootloader_migration_service_due();
// nullptr selects the pinned embedded image; a supplied hash must match exactly.
bool bootloader_migration_request(const char *confirmation, char *reply, size_t capacity);
void bootloader_migration_status(char *reply, size_t capacity);
void bootloader_migration_audit(char *reply, size_t capacity);
void bootloader_migration_tick(bool outbound_idle, bool ota_idle);
} // namespace ota
} // namespace mesh
#endif
