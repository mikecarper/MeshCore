#pragma once

#include <stdint.h>
#include <string.h>
#include "OtaByteIO.h"
#include "Multihash.h"

namespace mesh {
namespace ota {
namespace installer {

// OTAFIX 2.4.18 src/bootloader_tail.h. The first EndF belongs to the
// application and is always the delta base. The second covers the installer.
constexpr uint32_t PACKAGE_SIZE = 41330;
constexpr uint32_t TAIL_SIZE = 3 + PACKAGE_SIZE + 3 + 24 + ENDF_LEN;
constexpr uint32_t IMAGE_OFFSET = 3 + 365;
constexpr uint32_t SETTINGS = 0xFF000;

inline bool recorded(const uint8_t *app, uint32_t n, const volatile uint32_t *settings) {
  // A normal reflash can leave valid-looking data in the unused pages.
  // Only a DFU bank that actually includes the tail may activate it.
  return n >= 96 && n <= 0x100000 - TAIL_SIZE && !((n + TAIL_SIZE) & 255u) &&
         (settings[0] & 0xFFFFu) == 1 && settings[2] == n + TAIL_SIZE &&
         memcmp(app + n - 88, "MCTail18", 8) == 0;
}

inline uint32_t protected_size(const uint8_t *app, uint32_t n, const volatile uint32_t *settings) {
  if (!recorded(app, n, settings)) return n;
  // The bootloader checks the prefix CRC before jumping. With no seal (or
  // a torn seal), the full bank CRC still covers the disposable bytes.
  const uint32_t seal = settings[64 / 4];
  return uint16_t(seal ^ (seal >> 16)) == 0xffff ? n : n + TAIL_SIZE;
}

// Called only with the permanent length from a hash-verified EndF.
inline const uint8_t *candidate(const uint8_t *app, uint32_t n, uint32_t limit,
                                const volatile uint32_t *settings, const uint8_t expected[32]) {
  if (n > limit || TAIL_SIZE > limit - n || !recorded(app, n, settings)) return nullptr;
  const uint8_t *end = app + n + TAIL_SIZE;
  const uint8_t *trailer = end - ENDF_LEN;
  if (memcmp(trailer, "EndF", 4) || rd_u32le(trailer + 4) != n + TAIL_SIZE - ENDF_LEN ||
      memcmp(end - 80, app + n - 80, 24) || memcmp(end - 40, app + n - 40, 40)) return nullptr;
  uint8_t digest[32];
  mh32(digest, app + n + 3, PACKAGE_SIZE);
  if (memcmp(digest, expected, 32)) return nullptr;
  mh8(digest, app, n + TAIL_SIZE - ENDF_LEN);
  return memcmp(digest, trailer + 8, 8) ? nullptr : app + n + IMAGE_OFFSET;
}

} // namespace installer
} // namespace ota
} // namespace mesh
