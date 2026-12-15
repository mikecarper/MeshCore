#pragma once

#include <IPAddress.h>

// A single ESP-IDF Ethernet netif shared by all IP services on this board.
// Only the main task starts or restarts the driver.
namespace mesh { namespace lan {
bool begin(const char* hostname = nullptr);
bool restart();
bool connected();
IPAddress localIP();
IPAddress gatewayIP();
IPAddress subnetMask();
} }
