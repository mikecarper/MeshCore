#pragma once

#include <math.h>
#include <stdint.h>

namespace mesh {

// Use one pressure sample and the BME680's float altitude formula. Calling
// the three Adafruit readAltitude methods reads the sensor again and links
// a second, double-precision power function on Cortex-M4.
template <typename Output, typename Pressure>
inline void addBarometerSample(Output& output, uint8_t channel, Pressure pa, float sea_level_hpa) {
  // Keep the original pressure field's integer division for the BMP085.
  output.addBarometricPressure(channel, pa / 100);
  const float ratio = (pa / 100.0f) / sea_level_hpa;
  output.addAltitude(channel, 44330.0f * (1.0f - powf(ratio, 0.1903f)));
}

}  // namespace mesh
