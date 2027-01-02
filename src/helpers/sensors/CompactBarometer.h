#pragma once

#include <math.h>
#include <stdint.h>
#if MESH_COMPACT_RX_EXP
#include "../stm32/CompanionRxDelay.h"
#endif

namespace mesh {

inline float barometerAltitude(float ratio) {
#if MESH_COMPACT_RX_EXP
  // Share the repeater's log and exp. Preserve powf's zero, invalid and
  // infinite inputs outside the positive finite domain of rxDelayLog.
  if (ratio == 0) return 44330.0f;
  if (!(ratio > 0)) return NAN;
  if (isinf(ratio)) return -INFINITY;
  const float factor = stm32::rxDelayExp(0.1903f * stm32::rxDelayLog(ratio));
#else
  const float factor = powf(ratio, 0.1903f);
#endif
  return 44330.0f * (1.0f - factor);
}

// Use one pressure sample and the BME680's float altitude formula. Calling
// the three Adafruit readAltitude methods reads the sensor again and links
// a second, double-precision power function on Cortex-M4.
template <typename Output, typename Pressure>
inline void addBarometerSample(Output& output, uint8_t channel, Pressure pa, float sea_level_hpa) {
  // Keep the original pressure field's integer division for the BMP085.
  output.addBarometricPressure(channel, pa / 100);
  const float ratio = (pa / 100.0f) / sea_level_hpa;
  output.addAltitude(channel, barometerAltitude(ratio));
}

}  // namespace mesh
