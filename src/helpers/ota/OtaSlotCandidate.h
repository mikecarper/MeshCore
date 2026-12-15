#pragma once

#include "OtaByteIO.h"
#include "OtaRollbackRecord.h"
#include "OtaDualBoot.h"
#include <SHA256.h>
#include <string.h>

namespace mesh { namespace ota {

// The application body ends in its 24-byte linked flash layout, followed by
// the 56-byte EndF identity. Only this suffix and a streaming digest are held.
class OtaSlotCandidate {
  uint8_t tail[80] = {};
  SHA256 body;
  uint8_t matched = 0;
  bool has_health_hook = false;
#if defined(MOTA_X1_LFS_SLOTS) && !defined(MOTA_CUSTOM_LFS_SLOTS)
  // A previous X1 build cannot confirm a trial on the alternate page.
  const uint8_t marker_len = ota_x1_legacy_journal() ? sizeof(MOTA_X1_SLOT_TRIAL_APP) - 1 : 8;
  static constexpr const char* marker = MOTA_X1_SLOT_TRIAL_APP;
#else
  static constexpr uint8_t marker_len = 8;
  static constexpr const char* marker = MOTA_SLOT_TRIAL_APP;
#endif

public:
  void append(uint32_t pos, uint32_t size, const uint8_t* bytes, uint32_t n) {
    const uint32_t end = pos + n;
    const uint32_t body_end = size - 56;
    if (pos < body_end) {
      const uint32_t count = n < body_end - pos ? n : body_end - pos;
      body.update(bytes, count);
      for (uint32_t i = 0; i < count && !has_health_hook; ++i) {
        if (!matched && (pos + i) % 4) continue;
        if (bytes[i] == marker[matched]) {
          has_health_hook = ++matched == marker_len;
        } else {
          matched = ((pos + i) % 4 == 0 && bytes[i] == marker[0]) ? 1 : 0;
        }
      }
    }
    const uint32_t start = size - sizeof(tail);
    if (end > start) {
      const uint32_t overlap = pos > start ? pos : start;
      memcpy(tail + overlap - start, bytes + overlap - pos, end - overlap);
    }
  }

  bool matches(uint32_t size, const uint8_t* running_tail) {
    uint8_t digest[8];
    body.finalize(digest, sizeof(digest));
    const uint8_t* endf = tail + 24;
    return has_health_hook && !memcmp(tail, "mOTALay1", 8) &&
        !memcmp(tail, running_tail, 24) && !memcmp(endf, "EndF", 4) &&
        rd_u32le(endf + 4) == size - 56 && !memcmp(endf + 8, digest, sizeof(digest)) &&
        // Full Companions intentionally use target zero. Match the exact
        // target (including zero), nonempty physical board ID and linked layout.
        endf[24] && !memcmp(endf + 20, running_tail + 44, 36);
  }
};

} } // namespace mesh::ota
