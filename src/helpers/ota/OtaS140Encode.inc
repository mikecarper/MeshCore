// Called before the scheduler, with S140 still intact and BLE disabled.
#define SDPACK_FEED feed_inherited_watchdog
#include "ota_s140_encoder.h"

static bool encode_s140_upper(const uint8_t* stack, uint8_t* out) {
  static const uint16_t lengths[] = {11017, 10836, 11457, 11123, 11540, 10926, 11024, 10330, 11268, 2442};
  _Static_assert(MOTA_PREAPP_END == 0x26000 && sizeof(sdpack_model_t) + 12288 <= 65536,
                 "Unexpected receiver encoder geometry");
  uint32_t pos = 0xD4000u;
  for (uint32_t addr = pos; addr < 0xED000; addr += 4096) {
    feed_inherited_watchdog();
    if (!mesh_nvmc_erase(addr)) return false;
  }
  for (unsigned off = 0; off < MOTA_PREAPP_BYTES; off += SDPACK_BLOCK) {
    unsigned n = MOTA_PREAPP_BYTES - off;
    if (n > SDPACK_BLOCK) n = SDPACK_BLOCK;
    memcpy(sdpack_block, stack + off, n);
    uint16_t *code = (uint16_t*)sdpack_block;
    for (unsigned i = 0; i + 1 < n / 2; ++i) {
      if (code[i] >> 11 != 0x1e || code[i + 1] >> 11 != 0x1f) continue;
      unsigned target = ((code[i] & 2047u) << 11) | (code[i + 1] & 2047u);
      target += i + 2;
      code[i] = 0xf000u | ((target >> 11) & 2047u);
      code[i + 1] = 0xf800u | (target & 2047u);
      ++i;
    }
    const unsigned stored = lengths[off / SDPACK_BLOCK];
    const unsigned aligned = (stored + 3u) & ~3u;
    if (pos + aligned > 0xED000u || aligned > 12288) return false;
    memset(out + aligned - 4, 0xff, 4);
    if (sdpack_pack(out, out + stored, n) != out) return false;
    for (unsigned i = 0; i < aligned;) {
      unsigned count = 4096 - (pos & 4095);
      if (count > aligned - i) count = aligned - i;
      feed_inherited_watchdog();
      if (!mesh_nvmc_write(pos, (const uint32_t*)(out + i), count / 4)) return false;
      i += count;
      pos += count;
    }
  }
  return true;
}
