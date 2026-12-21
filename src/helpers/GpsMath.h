#pragma once

#include <math.h>

#ifndef MESH_COMPACT_GPS_MATH
#define MESH_COMPACT_GPS_MATH 0
#endif

namespace mesh {
namespace gpsmath {

// GPS angles have known bounds. On tight OTA profiles this avoids linking
// the general double-precision argument reduction code for arbitrary angles.
// For |x| <= 2.5 the next term after x^27 is below 4e-20.
inline double boundedSine(double x) {
  const double square = x * x;
  double factor = 1.0;
  for (int n = 27; n >= 3; n -= 2) factor = 1.0 - square * factor / (n * (n - 1));
  return x * factor;
}

// Split pi/2 so subtraction retains precision close to the poles.
inline double boundedLatitudeCosine(double radians) {
  return boundedSine((1.5707963267948966 - fabs(radians)) + 6.123233995736766e-17);
}

inline double latitudeCosine(double radians) {
#if MESH_COMPACT_GPS_MATH
  return boundedLatitudeCosine(radians);
#else
  return cos(radians);
#endif
}

// A half-difference of validated longitudes is in [-pi, pi]. Fold the
// outer quadrants so even a short hop across the date line stays precise.
inline double halfDeltaSine(double radians) {
#if MESH_COMPACT_GPS_MATH
  const double angle = fabs(radians);
  if (angle <= 1.5707963267948966) return boundedSine(radians);
  const double folded = (3.141592653589793 - angle) + 1.2246467991473532e-16;
  return boundedSine(radians < 0 ? -folded : folded);
#else
  return sin(radians);
#endif
}

}  // namespace gpsmath
}  // namespace mesh
