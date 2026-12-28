#pragma once

#include <RadioLib.h>
#include "SX1262AgcPatch.h"

// SX1261/2 retention memory holds at most four register addresses. Keep the
// existing entries: replacing this list drops unrelated radio workarounds.
// Configuration/recovery only: share these routines instead of inlining their
// SPI/error paths into each initializer, gain setter and reset on small images.
__attribute__((noinline)) inline int16_t sx126xRetainAgcRegisters(SX126x* radio, bool retain_gain) {
  const uint16_t required[] = {sx126xAgcPatchAddress(), 0x08AC};
  if (!required[0] && !retain_gain) return RADIOLIB_ERR_NONE;
  constexpr uint16_t list_address = 0x029F;
  constexpr uint8_t capacity = 4;
  uint8_t list[1 + 2 * capacity] = {};
  int16_t status = radio->readRegister(list_address, list, sizeof(list));
  if (status != RADIOLIB_ERR_NONE) return status;
  if (list[0] > capacity) return RADIOLIB_ERR_UNKNOWN;

  bool changed = false;
  for (uint8_t i = 0; i < (retain_gain ? 2 : 1); ++i) {
    if (!required[i]) continue;
    bool found = false;
    for (uint8_t j = 0; j < list[0]; ++j) {
      if (list[1 + 2 * j] == uint8_t(required[i] >> 8)
          && list[2 + 2 * j] == uint8_t(required[i])) found = true;
    }
    if (found) continue;
    if (list[0] == capacity) return RADIOLIB_ERR_UNKNOWN;
    list[1 + 2 * list[0]] = uint8_t(required[i] >> 8);
    list[2 + 2 * list[0]] = uint8_t(required[i]);
    ++list[0];
    changed = true;
  }
  if (!changed) return RADIOLIB_ERR_NONE;

  const uint8_t length = 1 + 2 * list[0];
  status = radio->writeRegister(list_address, list, length);
  if (status != RADIOLIB_ERR_NONE) return status;
  uint8_t actual[sizeof(list)] = {};
  status = radio->readRegister(list_address, actual, length);
  if (status != RADIOLIB_ERR_NONE) return status;
  for (uint8_t i = 0; i < length; ++i) {
    if (actual[i] != list[i]) return RADIOLIB_ERR_UNKNOWN;
  }
  return RADIOLIB_ERR_NONE;
}

inline int16_t sx126xReadAgcPatch(SX126x* radio, uint8_t& value) {
  const uint16_t address = sx126xAgcPatchAddress();
  return address ? radio->readRegister(address, &value, 1) : RADIOLIB_ERR_NONE;
}

__attribute__((noinline)) inline int16_t sx126xWriteRetainedAgcPatch(SX126x* radio, uint8_t value, bool retain_gain = true) {
  int16_t status = sx126xRetainAgcRegisters(radio, retain_gain);
  const uint16_t address = sx126xAgcPatchAddress();
  if (status != RADIOLIB_ERR_NONE || !address) return status;
  // ST's SUBGHZ_AGCCFG workaround preserves bit 0 and clears bits 7..1.
  // The legacy patch sets bit 0 of a different register (MeshCore #4172).
  value = sx126xAgcPatchMode() == 2 ? (value & 0x01) : (value | 0x01);
  status = radio->writeRegister(address, &value, 1);
  if (status != RADIOLIB_ERR_NONE) return status;
  // Zero is a normal ST value. An untouched buffer must fail readback.
  uint8_t actual = uint8_t(~value);
  status = radio->readRegister(address, &actual, 1);
  if (status != RADIOLIB_ERR_NONE) return status;
  return actual == value ? RADIOLIB_ERR_NONE : RADIOLIB_ERR_UNKNOWN;
}

__attribute__((noinline)) inline int16_t sx126xApplyRetainedAgcPatch(SX126x* radio, bool retain_gain = true) {
  uint8_t value = 0;
  const int16_t status = sx126xReadAgcPatch(radio, value);
  if (status != RADIOLIB_ERR_NONE) return status;
  return sx126xWriteRetainedAgcPatch(radio, value, retain_gain);
}
