#pragma once

#include <WiFi.h>
#include "WiFiStationStatus.h"
#include "../NetworkLink.h"

// Only use these for IP services. AP provisioning, scans, power settings and
// saved-SSID validation must continue to inspect the actual Wi-Fi station.
namespace mesh { namespace lan {
inline bool wired() {
#if defined(NETWORK_PREFER_ETHERNET)
  return wiredLanReady();
#else
  return false;
#endif
}
inline bool available() {
  return wired() || mesh::wifi::stationStatus() == WL_CONNECTED;
}
inline IPAddress address() {
#if defined(NETWORK_PREFER_ETHERNET)
  if (wired()) return activeNetworkLink().localIP();
#endif
  return WiFi.localIP();
}

// Opt-in modem listeners must bind a specific LAN address, never the setup AP.
inline uint32_t listenerAddress() {
#if defined(NETWORK_PREFER_ETHERNET)
  if (wired()) return static_cast<uint32_t>(activeNetworkLink().localIP());
#endif
  return (WiFi.getMode() & WIFI_STA) && mesh::wifi::stationStatus() == WL_CONNECTED
      ? static_cast<uint32_t>(WiFi.localIP()) : 0;
}
} }
