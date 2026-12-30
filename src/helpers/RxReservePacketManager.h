#pragma once

#include <MeshCore.h>
#include <helpers/StaticPoolPacketManager.h>

// Fork-owned (not upstream-tracked). Observer builds capture every received packet
// to MQTT, but RX processing needs a free pool packet first - Dispatcher::checkRecv()
// discards the received bytes before logRx() when allocNew() fails. Under duty-cycle
// throttling the outbound queue can park the entire pool waiting on TX budget, which
// starves RX allocation and silently caps MQTT capture at the TX rate (each completed
// TX frees exactly one packet for exactly one more RX). Parked retransmissions also
// absorb every budget refill, starving the node's own CLI responses/ACKs and making
// a heavily-throttled node un-administrable over the mesh.
//
// This manager reserves RX slots and uses a shorter outbound lifetime.
//
// 1. Priority-aware shedding. Below the RX reserve, only low-priority outbound
//    (priority > 1: multi-hop flood repeats, adverts, trace) is refused; the node's
//    own responses/ACKs (pri 0) and login/PATH replies (pri 1) still queue. Below the
//    smaller emergency floor everything is shed to keep capture alive.
// 2. Stale-packet expiry. A queued packet still untransmitted STALE_OUTBOUND_MS past
//    its scheduled time is dropped on the next sweep - a repeat delayed that long is
//    noise (the flood has long since propagated), and a CLI response that old has
//    already timed out at the client. Under normal load the queue drains in
//    milliseconds and this never triggers; under throttle it frees the pool and lets
//    fresh traffic (including admin responses) compete for the trickle of TX budget.
class RxReservePacketManager : public StaticPoolPacketManager {
  int _rx_reserve, _emergency_floor;
  static const uint32_t STALE_OUTBOUND_MS = 30000;
  static const uint8_t MAX_PROTECTED_PRI = 1;  // pri 0-1 = own responses/ACKs/replies

#if MESH_EXPAND_ESP32_PACKET_POOL
protected:
  void expandAdditionalQueues(int capacity, uint8_t*) override {
    if (_rx_reserve < capacity / 4) _rx_reserve = capacity / 4;
    _emergency_floor = _rx_reserve / 2;
  }
#endif

public:
  RxReservePacketManager(int pool_size, int rx_reserve, int expanded_size = 0)
    : StaticPoolPacketManager(pool_size, expanded_size), _rx_reserve(rx_reserve),
      _emergency_floor(rx_reserve / 2) {}

  int getRetryPacketReserve() const override {
    return _rx_reserve;
  }

  bool queueOutbound(mesh::Packet* packet, uint8_t priority, uint32_t scheduled_for) override {
    int free_count = getFreeCount();
    if (free_count < _emergency_floor
        || (free_count < _rx_reserve && priority > MAX_PROTECTED_PRI)) {
      MESH_DEBUG_PRINTLN("RxReservePacketManager: pool below RX reserve, shedding outbound (pri %d)", (int)priority);
      // queueOutbound() follows the PacketManager ownership contract: a false
      // return leaves the packet with the caller, which will release it once.
      return false;
    }
    return queueWithTimeout(packet, priority, scheduled_for, STALE_OUTBOUND_MS);
  }
};

// Keep the qualified startup capacity. ESP32 infrastructure can grow to 48
// packets when PSRAM or the internal wireless reserve allows it.
inline mesh::PacketManager* createInfrastructurePacketManager(int heltec_v4_pool_size) {
#if defined(HELTEC_LORA_V4)
  const int pool_size = heltec_v4_pool_size;
#else
  (void)heltec_v4_pool_size;
  constexpr int pool_size = 32;
#endif
#ifdef WITH_MQTT_BRIDGE
  return new RxReservePacketManager(pool_size, pool_size / 4, 48);
#else
  return new StaticPoolPacketManager(pool_size, 48);
#endif
}
