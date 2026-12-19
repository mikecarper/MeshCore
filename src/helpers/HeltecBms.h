#pragma once

#if defined(HELTEC_MESH_SOLAR)
#include <stddef.h>
#include <stdint.h>

class CayenneLPP;
namespace mesh {
class MainBoard;
namespace power {

enum class BmsAccess : uint8_t { Local, RemoteReadOnly, RemoteAdmin };

inline BmsAccess bmsAccess(uint32_t senderTimestamp) {
  return senderTimestamp ? BmsAccess::RemoteReadOnly : BmsAccess::Local;
}

// Only a client authenticated by the server can confer remote admin access.
// A remote client with a zero timestamp is still remote.
template <class Client>
BmsAccess bmsAccess(uint32_t senderTimestamp, const Client *client) {
  if (!client) return bmsAccess(senderTimestamp);
  return client->isAdmin() ? BmsAccess::RemoteAdmin : BmsAccess::RemoteReadOnly;
}

bool handleHeltecBmsCommand(MainBoard &board, const char *command, char *reply, size_t capacity, BmsAccess access);

void beginSolarBms();
uint16_t solarBatteryMv();
void addSolarBmsTelemetry(CayenneLPP &telemetry);

} // namespace power
} // namespace mesh
#endif
