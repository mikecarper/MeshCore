#pragma once
#include <stdint.h>

namespace sx1262profile {
// SX126x ROM V2D 2D02 only. The ROM calls six-word slots, with entry
// points at 6 (activate), 12 (0x9A), 18 (unused 0x9B) and 24 (0x9C).
// Header derived from the original sxplug dispatch/return stubs. Install
// a 'P' tag, route the two commands to words 44 and 63 and reject 0x9B.
constexpr uint32_t dispatch[] = {
  0x337fe6, 0x337fe6, 0x337fe6, 0x337fe6, 0x3a7fe0, 0x3f3fff, 0x337fdb, 0x3fffff,
  0x3fffff, 0x3fffff, 0x3fffff, 0x3fffff, 0x337fd3, 0x3fffff, 0x3fffff, 0x3fffff,
  0x3fffff, 0x3fffff, 0x337fe3, 0x3fffff, 0x3fffff, 0x3fffff, 0x3fffff, 0x3fffff,
  0x337fc0, 0x0eacff, 0x0eabff, 0x23ffff, 0x0eacf7, 0x0eabff, 0x23ffff, 0x0ea0d1,
  0x0ea1fc, 0x0eafaf, 0x02cf00, 0x23ffff, 0x0378ff, 0x0379ff, 0x3a7fe0, 0x16a901,
  0x16a801, 0x0eacfd, 0x0eabff, 0x23ffff,
};
constexpr unsigned Header = sizeof(dispatch) / sizeof(dispatch[0]);
constexpr unsigned Handler = 19;
constexpr unsigned ImageBytes = (Header + 2 * Handler) * 4;

// Encode only literal bytes into the two handlers. No host-supplied opcode
// or address. The low byte commits the new synthesizer word. Compare all
// four registers before returning success in the next command's status.
inline uint32_t instruction(unsigned index, uint32_t primary, uint32_t secondary) {
  if (index < Header) return dispatch[index];
  index -= Header;
  const uint32_t freq = index < Handler ? primary : secondary;
  if (index >= Handler) index -= Handler;
  if (index >= 16) return dispatch[41 + index - 16];  // success and return
  const unsigned byte = index < 4 ? index : (index - 4) / 3;
  const uint8_t value = uint8_t(freq >> (24 - 8 * byte)), addr = 0x6B + byte;
  if (index < 4) return uint16_t(~((uint16_t(value) << 8) | addr)); // move [addr], #value
  switch ((index - 4) % 3) {
    case 0: return 0x04ab00 | (addr ^ 0xff);  // move r3, [addr]
    case 1: return 0x0e1b00 | (value ^ 0xff); // compare r3, #value
    default: return 0x327fe3;                  // mismatch -> command error at word 28
  }
}

inline void makeImage(uint8_t* image, uint32_t primary, uint32_t secondary) {
  for (unsigned i = 0; i < ImageBytes / 4; ++i) {
    const uint32_t word = instruction(i, primary, secondary);
    for (unsigned j = 0; j < 4; ++j) image[4*i+j] = uint8_t(word >> (24-8*j));
  }
}
} // namespace sx1262profile
