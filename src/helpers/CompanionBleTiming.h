#pragma once

#include <stdint.h>

namespace mesh { namespace ble {

// BLE connection intervals use 1.25 ms units. Keep a 15 ms range for iOS.
// The central chooses the actual interval.
constexpr uint16_t minInterval = 12;  // 15 ms
constexpr uint16_t maxInterval = 24;  // 30 ms

} }  // namespace mesh::ble
