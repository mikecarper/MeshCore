#pragma once

#include <WiFi.h>
#include <esp_netif.h>
#include <helpers/NetworkHostname.h>
#if defined(NETWORK_PREFER_ETHERNET)
#include <helpers/NetworkLink.h>
#endif

namespace NetworkHostname {

// Call at boot after identity and preferences load, before starting either
// interface. Keep the local mDNS name independent from the DHCP suffix.
inline void configureObserver(const char* name, const uint8_t* id, size_t id_size) {
  char hostname[kBufferSize];
  if (!build(hostname, sizeof(hostname), name, id, id_size, true)) return;
#if defined(NETWORK_PREFER_ETHERNET)
  activeNetworkLink().setHostname(hostname);
#endif
  // Cascade also starts WiFi directly, outside the Ethernet selector.
  WiFi.setHostname(hostname);
  if (WiFi.getMode() & WIFI_MODE_STA) {
    // The cached name only takes effect at STA start. A setup AP may
    // already have brought up this interface.
    auto* sta = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
    if (sta) esp_netif_set_hostname(sta, hostname);
  }
}

}  // namespace NetworkHostname
