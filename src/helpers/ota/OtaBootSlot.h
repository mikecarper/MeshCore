#pragma once

#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include "OtaFlashLayout_nrf52.h"

#if defined(MOTA_T1000_MANUAL_SLOTS) || defined(MOTA_X1_LFS_SLOTS)
#define MOTA_TRACKER_SLOTS 1
#endif

#if defined(NRF52_PLATFORM) && defined(ENABLE_OTA) && (!defined(OTA_SEEDER_ONLY) || defined(MOTA_MANUAL_COMPANION_SLOTS)) && \
    (defined(OTA_QSPI_STORE) || defined(OTA_SD_STORE) || defined(MOTA_TRACKER_SLOTS) || defined(MOTA_MANUAL_NOR))
#define MOTA_BOOT_SLOTS_SUPPORTED 1
#endif

namespace mesh {
namespace ota {

inline bool is_boot_slot_setting(const char* command) {
  return (!strncmp(command, "get boot.slot", 13) || !strncmp(command, "set boot.slot", 13)) &&
         (!command[13] || command[13] == ' ' || command[13] == '\t');
}

// Match the OTA dispatcher's command token after the optional client prefix
// has been consumed. Remotely received CLI commands cannot select a boot image.
inline bool is_manual_boot_slot_command(const char* command) {
  if (is_boot_slot_setting(command)) return true;
  if (strncmp(command, "ota ", 4)) return false;
  const char* token = command + 4;
  while (*token == ' ') ++token;
  const size_t n = strcspn(token, " ");
  return (n == 5 && !memcmp(token, "slots", 5)) ||
         (n == 4 && (!memcmp(token, "slot", 4) || !memcmp(token, "boot", 4)));
}

struct OtaBootSlot {
  uint32_t media;  // MBS2 external slots use bits 8..31 for their stored length
  uint32_t offset; // NOR byte address or first SD sector
  uint32_t size;   // zero denotes an empty slot
  uint8_t sha256[32];
};
static_assert(sizeof(OtaBootSlot) == 44 && offsetof(OtaBootSlot, sha256) == 12,
              "boot slot record layout changed");

// Internal storage is authoritative. A cleanly absent file yields two empty
// slots. An I/O or integrity failure refuses writes to potentially owned media.
bool ota_read_boot_slots(OtaBootSlot slots[2]);

inline bool sd_boot_storage_clear() {
  OtaBootSlot slots[2];
  if (!ota_read_boot_slots(slots)) return false;
  for (const auto& slot : slots)
    if (slot.size && uint8_t(slot.media) == GPREGRET2_OTA_STAGE_SD) return false;
  return true;
}

bool ota_external_slot_deflate_supported();

inline uint32_t boot_slot_storage_bytes(const OtaBootSlot& slot) {
  return slot.media >> 8 ? slot.media >> 8 : slot.size;
}

inline uint32_t slot_frame_bound(uint32_t bytes) {
  return bytes + 2u * ((bytes + 2047u) / 2048u);
}

inline bool boot_slot_storage_valid(const OtaBootSlot& slot) {
  const uint32_t stored = slot.media >> 8;
  return !stored || (slot.size <= 0x100000u && stored >= 3u && stored <= slot_frame_bound(slot.size) &&
                     uint8_t(slot.media) >= 0x51 && uint8_t(slot.media) <= 0x54);
}

inline bool boot_slot_ranges_overlap(uint32_t a, uint32_t a_length,
                                     uint32_t b, uint32_t b_length) {
  return a_length && b_length && (a <= b ? b - a < a_length : a - b < b_length);
}

inline uint32_t boot_slot_sector_count(uint32_t bytes) {
  return bytes / 512u + (bytes % 512u != 0);
}

inline bool boot_slot_vectors(const uint8_t bytes[8], uint32_t size) {
  uint32_t stack, reset;
  memcpy(&stack, bytes, sizeof(stack));
  memcpy(&reset, bytes + sizeof(stack), sizeof(reset));
  const uint32_t base = mota_nrf52_app_base(), entry = reset & ~1u;
  return size >= 8 && !(stack % 8u) && stack > 0x20000000u && stack <= 0x20040000u &&
         (reset & 1u) && entry >= base && entry - base < size;
}

// A new bootloader can report a different wiring selector for the same flash.
// Protect its published extents across that change. Reading for installation
// still requires the exact current selector.
inline bool boot_slot_is_nor(uint32_t media) {
  media &= 0xffu;
  return media == GPREGRET2_OTA_STAGE_QSPI || media == GPREGRET2_OTA_STAGE_RAK15001 ||
         media == GPREGRET2_OTA_STAGE_HEADER_W25;
}

// Find an erased-page-aligned allocation above the normal staging workspace.
// Try the end of the NOR first, then immediately below either published slot.
inline uint32_t boot_slot_nor_allocate(uint32_t media, uint32_t capacity, uint32_t floor,
                                       const OtaBootSlot slots[2], uint32_t bytes) {
  const uint32_t page = 4096;
  if (!boot_slot_is_nor(media) || !slots || !bytes || bytes > capacity || floor > capacity) return 0;
  uint32_t top = capacity;
  for (unsigned attempt = 0; attempt < 3; ++attempt) {
    if (bytes > top) return 0;
    const uint32_t start = (top - bytes) & ~(page - 1u);
    if (!start || start < floor) return 0;
    uint32_t next = top;
    for (unsigned i = 0; i < 2; ++i) {
      const OtaBootSlot& s = slots[i];
      if (!s.size || !boot_slot_is_nor(s.media)) continue;
      if (!s.offset || (s.offset % page) || s.offset >= capacity || !boot_slot_storage_valid(s) ||
          boot_slot_storage_bytes(s) > capacity - s.offset) return 0;
      if (boot_slot_ranges_overlap(start, top - start, s.offset, boot_slot_storage_bytes(s)) && s.offset < next)
        next = s.offset;
    }
    if (next == top) return start;
    top = next;
  }
  return 0;
}

} // namespace ota
} // namespace mesh
