#pragma once
#include <RadioLib.h>
#include <string.h>
#include "SX1262ProfileFrequencyImage.h"

namespace sx1262profile {

inline int16_t write(Module& mod, uint16_t addr, const uint8_t* data, size_t size) {
  const uint8_t cmd[] = {RADIOLIB_SX126X_CMD_WRITE_REGISTER, uint8_t(addr >> 8), uint8_t(addr)};
  return mod.SPIwriteStream(cmd, sizeof(cmd), data, size, true, false);
}

inline int16_t read(Module& mod, uint16_t addr, uint8_t* data, size_t size) {
  const uint8_t cmd[] = {RADIOLIB_SX126X_CMD_READ_REGISTER, uint8_t(addr >> 8), uint8_t(addr)};
  return mod.SPIreadStream(cmd, sizeof(cmd), data, size, true, false);
}

inline char version(Module& mod) {
  uint8_t tag[16];
  if (read(mod, RADIOLIB_SX126X_REG_VERSION_STRING, tag, sizeof(tag))) return 0;
  if (memcmp(tag, "SX1261 V2D 2D0", 14) || tag[15]) return '?';
  return char(tag[14]);
}

inline bool install(Module& mod, uint32_t primary, uint32_t secondary) {
  // Fit RadioLib's static buffers and the nRF52 SPIM frame limit including
  // command, address and status. Normal builds transfer two 164-byte blocks.
  constexpr size_t Block = ImageBytes / 2;
#if RADIOLIB_STATIC_ONLY
  static_assert(Block + 4 <= RADIOLIB_STATIC_SPI_ARRAY_SIZE, "SX1262 patch SPI frame too large");
#endif
  uint8_t image[ImageBytes], actual[Block];
  makeImage(image, primary, secondary);
  const uint8_t enable = RADIOLIB_SX126X_PATCH_UPDATE_ENABLED;
  const uint8_t disable = RADIOLIB_SX126X_PATCH_UPDATE_DISABLED;
  bool ok = !write(mod, RADIOLIB_SX126X_REG_PATCH_UPDATE_ENABLE, &enable, 1);
  for (unsigned i = 0; ok && i < ImageBytes; i += Block)
    ok = !write(mod, RADIOLIB_SX126X_REG_PATCH_MEMORY_BASE + i, image + i, Block);
  for (unsigned i = 0; ok && i < ImageBytes; i += Block)
    ok = !read(mod, RADIOLIB_SX126X_REG_PATCH_MEMORY_BASE + i, actual, Block)
        && !memcmp(image + i, actual, Block);
  // Always close the RAM write gate. Never run a partially verified image.
  if (write(mod, RADIOLIB_SX126X_REG_PATCH_UPDATE_ENABLE, &disable, 1) || !ok) return false;
  return !mod.SPIwriteStream(RADIOLIB_SX126X_CMD_PRAM_UPDATE, nullptr, 0) && version(mod) == 'P';
}

// Per physical radio. Keep the pair across a possible sleep so an interrupted
// duty cycle can reuse a known live image. Never overwrite a running patch.
class Presets {
  enum class State : uint8_t { Probe, Ready, Retry, Native };
  State state = State::Probe;
  float first = 0, second = 0;
  uint32_t failedAt = 0;
  static constexpr uint32_t RetryMs = 5000;

  bool matches(float a, float b) const {
    return (a == first && b == second) || (a == second && b == first);
  }

  static uint32_t word(float mhz) {
    return uint32_t(mhz * (uint32_t(1) << RADIOLIB_SX126X_DIV_EXPONENT)
                    / RADIOLIB_SX126X_CRYSTAL_FREQ);
  }
 public:
  void reset() { first = second = 0; state = State::Probe; }
  void sleep() { if (state != State::Retry) state = State::Probe; }
  void failed() {
    if (state == State::Native) return;
    failedAt = millis();
    state = State::Retry;
  }
  bool needsProbe(float a, float b) const {
    if (state == State::Ready) return !matches(a, b);
    if (state == State::Retry) return uint32_t(millis() - failedAt) >= RetryMs;
    return state == State::Probe;
  }

  template<typename ClearImage>
  int16_t restore(Module& mod, float a, float b, ClearImage clearImage) {
    char tag = version(mod);
    if (tag == 'P' && first && second) {
      if (state != State::Retry && matches(a, b)) {
        state = State::Ready;
        return RADIOLIB_ERR_NONE;
      }
      // Never edit live instructions. Retained sleep clears our stale or
      // suspect image. Require the stock ROM tag before writing again.
      const int16_t rc = clearImage();
      if (rc != RADIOLIB_ERR_NONE) {
        failed();
        return rc;
      }
      tag = version(mod);
      if (tag == 'P') {
        failed();
        return RADIOLIB_ERR_NONE;
      }
    }
    if (tag == '2') {
      // Keep ownership even if the final activation acknowledgement is
      // lost. Retry will clear a live image before trying another upload.
      first = a;
      second = b;
      if (install(mod, word(a), word(b))) state = State::Ready;
      else failed();
    } else if (!tag) {
      failed();
    } else {
      state = State::Native;  // Unsupported ROM or an unowned patch.
    }
    return RADIOLIB_ERR_NONE;
  }

  bool tune(Module& mod, float freq) {
    if (state != State::Ready || (freq != first && freq != second)) return false;
    if (!mod.SPIwriteStream(freq == first ? 0x9A : 0x9C, nullptr, 0)) return true;
    failed();
    return false;
  }
};
} // namespace sx1262profile
