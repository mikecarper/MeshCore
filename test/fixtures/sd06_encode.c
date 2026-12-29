#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define OTA_DELTA_HOST_TEST 1
#define MOTA_PREAPP_END 0x26000u
#define MOTA_PREAPP_BYTES (37 * 4096)
#define START 0xD4000u
static uint8_t upper[25 * 4096], stack[MOTA_PREAPP_BYTES];
static uint32_t scratch[12288 / 4];
static unsigned feeds;
static bool fail_write;
static void feed_inherited_watchdog(void) { ++feeds; }
static bool mesh_nvmc_erase(uint32_t addr) {
  assert(addr >= START && addr <= 0xEC000 && !(addr & 4095));
  memset(upper + (addr - START), 0xff, 4096);
  return true;
}
static bool mesh_nvmc_write(uint32_t addr, const uint32_t* words, uint32_t count) {
  assert(addr >= START && addr < 0xED000 && (addr & 4095) + count * 4 <= 4096);
  assert(!((addr | (uintptr_t)words) & 3));
  if (fail_write) return false;
  memcpy(upper + (addr - START), words, count * 4);
  return true;
}
#include "helpers/ota/OtaS140Encode.inc"

int main(void) {
  assert(fread(stack, 1, sizeof(stack), stdin) == sizeof(stack));
  fail_write = true;
  assert(!encode_s140_upper(stack, (uint8_t*)scratch));
  fail_write = false;
  assert(encode_s140_upper(stack, (uint8_t*)scratch) && feeds > 25);
  return fwrite(upper, 1, sizeof(upper), stdout) != sizeof(upper);
}
