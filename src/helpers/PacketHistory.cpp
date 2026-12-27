#if MESH_PACKET_HISTORY_IRAM
#include "PacketHistory.h"

namespace mesh {

// One table for the mesh plus one per enabled BridgeBase subclass. MQTT
// inherits AbstractBridge directly. A bridge can be destroyed and restarted
// while the other histories stay live. Only the mesh task changes owners.
static constexpr size_t HistoryCount = 1
#ifdef WITH_ESPNOW_BRIDGE
    + 1
#endif
#ifdef WITH_UDP_BRIDGE
    + 1
#endif
#ifdef WITH_RS232_BRIDGE
    + 1
#endif
#ifdef WITH_BLE_BRIDGE
    + 1
#endif
    ;

static const PacketHistory* owners[HistoryCount];

PacketHistory::PacketHistory() {
  static Bank banks[HistoryCount] __attribute__((section(".iram.bss.mesh_packet_history")));
  for (size_t i = 0; i < HistoryCount; ++i) {
    if (owners[i]) continue;
    owners[i] = this;
    bank = &banks[i];
    clear();  // NOLOAD memory can contain stale data on startup and reuse.
    return;
  }
  abort(); // An unaccounted table must never alias another owner's history.
}

PacketHistory::~PacketHistory() {
  for (auto& owner : owners) {
    if (owner == this) {
      owner = nullptr;
      return;
    }
  }
  abort();
}

}  // namespace mesh
#endif
