#pragma once

#if defined(ARDUINO_ARCH_ESP32)
#include <WiFi.h>
#include <esp_arduino_version.h>
#endif

namespace mesh {
namespace wifi {

inline wl_status_t stationStatus() {
  const wl_status_t status = WiFi.status();
#if defined(ESP_ARDUINO_VERSION_MAJOR) && ESP_ARDUINO_VERSION_MAJOR == 2
  // Arduino-ESP32 2.0.17 can leave WL_CONNECTED cached on AUTH_EXPIRE.
  // The same event clears both bits. Trust a connected status again only
  // when the event task has published the association and IPv4 address.
  constexpr int required = STA_CONNECTED_BIT | STA_HAS_IP_BIT;
  if (status == WL_CONNECTED && (WiFi.getStatusBits() & required) != required)
    return WL_DISCONNECTED;
#endif
  return status;
}

} // namespace wifi
} // namespace mesh
