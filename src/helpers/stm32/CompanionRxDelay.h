#pragma once

#include <math.h>
#include <stdint.h>
#include <string.h>

namespace mesh {
namespace stm32 {

// The RX delay base is finite and positive here. Reduce its binary mantissa
// to [sqrt(1/2), sqrt(2)] so a short log series stays within float precision.
// Keep even subnormal bases supported by normalizing them before extracting
// the exponent. FHSS and tight fixed-channel builds share the exponential.
inline float rxDelayLog(float base) {
  int exponent = 0;
  if (base < 0x1p-126f) {
    base *= 0x1p24f;
    exponent = -24;
  }
  uint32_t bits;
  memcpy(&bits, &base, sizeof(bits));
  exponent += static_cast<int>(bits >> 23) - 127;
  bits = (bits & 0x007fffff) | 0x3f800000;
  float mantissa;
  memcpy(&mantissa, &bits, sizeof(mantissa));
  if (mantissa > 1.414213562f) {
    mantissa *= 0.5f;
    ++exponent;
  }
  const float ratio = (mantissa - 1.0f) / (mantissa + 1.0f);
  const float square = ratio * ratio;
  const float logarithm = 2.0f * ratio *
      (1.0f + square * (1.0f / 3 + square * (1.0f / 5 + square * (1.0f / 7 + square * (1.0f / 9)))));
  return static_cast<float>(exponent) * 0.693147181f + logarithm;
}

#if MESH_FHSS_ONLY || MESH_COMPACT_RX_EXP
// Split x = k*ln(2) + r with |r| < ln(2). The ten-term expansion
// on that interval has less error than one float ulp before rounding.
// Two exact powers of two also cover the subnormal and overflow edges.
inline float rxDelayExp(float x) {
  if (x != x) return x;
  if (x <= -104) return 0;
  if (x >= 89) return INFINITY;
  const int k = static_cast<int>(x * 1.442695041f);
  const float r = (x - k * 0.693145751953125f) - k * 0.00000142860677f;
  float y = 1;
  for (int i = 10; i; --i) y = 1 + (r * y) / i;
  const uint32_t hi = uint32_t(127 + k / 2) << 23;
  const uint32_t lo = uint32_t(127 + k - k / 2) << 23;
  float a, b;
  memcpy(&a, &hi, sizeof(a));
  memcpy(&b, &lo, sizeof(b));
  return (y * a) * b;
}
#else
inline float rxDelayExp(float x) { return expf(x); }
#endif

}  // namespace stm32
}  // namespace mesh
