#pragma once

#include "OtaBootSlot.h"
#include <SHA256.h>
#include <string.h>
#include <helpers/nrf52/WatchdogReload.h>

namespace mesh {
namespace ota {

// A slot can be selected only after checking all persisted bytes. On save,
// also compare against the running image before returning a publishable record.
template <typename Read>
bool hash_boot_slot(uint32_t size, Read read, const uint8_t* image, uint8_t digest[32]) {
  SHA256 sha;
  uint8_t buffer[256];
  for (uint32_t pos = 0; pos < size;) {
    uint32_t n = size - pos;
    if (n > sizeof(buffer)) n = sizeof(buffer);
    if (!read(pos, buffer, n) || (image && memcmp(image + pos, buffer, n))) return false;
    sha.update(buffer, n);
    pos += n;
    if (NRF_WDT->RUNSTATUS) mesh::nrf52_reload_watchdog();
  }
  sha.finalize(digest, 32);
  return size != 0;
}

} // namespace ota
} // namespace mesh
