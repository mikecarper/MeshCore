#pragma once

#include <string.h>
#include <helpers/FilePresence.h>

namespace mesh { namespace storage {

// Also check from builds that cannot decode a newer catalog. Absence is the
// only safe result. A failed stat, an interrupted update or a damaged record
// must not grant permission to erase the only index of the saved images.
template<class FS>
bool bootStorageEmpty(FS* primary) {
  bool present;
  return mesh::filePresence(primary, "/boot_slots", present) && !present &&
         mesh::filePresence(primary, "/boot_slot_txn", present) && !present;
}

// LittleFS resolves alternate spellings such as "//./mc_fw_slots/0".
inline bool reservedBootPath(const char* path) {
  if (!path) return true;
  while (*path) {
    path += strspn(path, "/");
    const size_t length = strcspn(path, "/");
    if ((length == 10 && !memcmp(path, "boot_slots", 10)) ||
        (length == 13 && !memcmp(path, "boot_slot_txn", 13)) ||
        (length == 11 && !memcmp(path, "mc_fw_slots", 11)) ||
        (length == 21 && !memcmp(path, ".meshcore-update.mota", 21))) return true;
    path += length;
  }
  return false;
}

}} // mesh::storage
