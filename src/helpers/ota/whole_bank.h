// Shared with the MeshCore installer. All fields are little endian.
// One 16-byte allocation cookie per physical block, including unused blocks.
#ifndef MC_WHOLE_BANK_H
#define MC_WHOLE_BANK_H
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#define WB_PAGE 4096u
#define WB_END 0xf4000u
#define WB_MAX_PAGES 206u
#define WB_BLOCKS 208u
#define WB_PLAN 0x314e4257u
#define WB_HEADER 0x31484257u
#define WB_SETUP 0xd3000u
#define WB_CONTROL 0xff100u
#define WB_NEXT 0xff840u
#define WB_SD 0x53u
// A tagged offset can only name the payload of one of the two fixed
// raw-NOR reservations. Normal staging offsets are below 16 MiB.
#define WB_ROLLBACK_BASE(slot) (0x80000000u | ((uint32_t)(slot) << 24))
#define WB_RAW_RESERVE ((2 * WB_BLOCKS + 1) * WB_PAGE)
typedef struct {
  uint32_t magic, base, medium, owner[2], sector[2][WB_BLOCKS];
} wb_map;
typedef struct {
  uint32_t owner[2], map_crc, index;
} wb_cookie;
typedef struct {
  uint32_t magic, size;
  uint16_t lengths[WB_MAX_PAGES]; // 0 erased, 4096 literal, otherwise PackBits
  uint8_t digest[32]; // expanded bank
  uint32_t crc;
} wb_header;
typedef struct {
  wb_map map;
  uint32_t slot;
  uint8_t seal[2][32]; // SHA-256 of the two complete headers
  uint32_t crc, done;
} wb_record;
typedef struct {
  wb_cookie cookie;
  uint8_t data[WB_PAGE - sizeof(wb_cookie)];
} wb_block;
static inline uint32_t wb_raw_page(uint32_t bytes, unsigned slot, unsigned index) {
  return bytes - ((2u - slot) * WB_BLOCKS - index) * WB_PAGE;
}
static inline uint32_t wb_crc(const void *p, size_t bytes) {
  const uint8_t *s = (const uint8_t *)p;
  uint32_t crc = ~0u;
  while (bytes--) {
    crc ^= *s++;
    for (int bit = 0; bit < 8; ++bit) crc = (crc >> 1) ^ (0xedb88320u & -(crc & 1u));
  }
  return ~crc;
}
static inline wb_cookie wb_tag(const wb_map *m, uint32_t slot, uint32_t block) {
  wb_cookie tag = {{m->owner[0], m->owner[1]}, wb_crc(m, offsetof(wb_map, sector)), slot * WB_BLOCKS + block};
  return tag;
}
#endif
