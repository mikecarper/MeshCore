#pragma once

#include <MeshCore.h>
#include <helpers/StaticPoolPacketManager.h>
#if MESH_EXPAND_ESP32_PACKET_POOL
#include <new>
#endif

// Fork-owned (not upstream-tracked). Observer builds capture every received packet
// to MQTT, but RX processing needs a free pool packet first - Dispatcher::checkRecv()
// discards the received bytes before logRx() when allocNew() fails. Under duty-cycle
// throttling the outbound queue can park the entire pool waiting on TX budget, which
// starves RX allocation and silently caps MQTT capture at the TX rate (each completed
// TX frees exactly one packet for exactly one more RX). Parked retransmissions also
// absorb every budget refill, starving the node's own CLI responses/ACKs and making
// a heavily-throttled node un-administrable over the mesh.
//
// Two policies fix this, both confined to this manager:
//
// 1. Priority-aware shedding. Below the RX reserve, only low-priority outbound
//    (priority > 1: multi-hop flood repeats, adverts, trace) is refused; the node's
//    own responses/ACKs (pri 0) and login/PATH replies (pri 1) still queue. Below the
//    smaller emergency floor everything is shed to keep capture alive.
// 2. Stale-packet expiry. A queued packet still untransmitted STALE_OUTBOUND_MS past
//    its scheduled time is dropped at the next dequeue - a repeat delayed that long is
//    noise (the flood has long since propagated), and a CLI response that old has
//    already timed out at the client. Under normal load the queue drains in
//    milliseconds and this never triggers; under throttle it frees the pool and lets
//    fresh traffic (including admin responses) compete for the trickle of TX budget.
class RxReservePacketManager : public StaticPoolPacketManager {
  int _rx_reserve, _emergency_floor;
  int _cap;
  PacketQueue _dropped;
  // One schedule per allocated packet, keyed by its stable address.
  struct AgeEntry { mesh::Packet* pkt; uint32_t scheduled_for; };
  AgeEntry* _ages;

  static const uint32_t STALE_OUTBOUND_MS = 30000;
  static const uint8_t MAX_PROTECTED_PRI = 1;  // pri 0-1 = own responses/ACKs/replies

  void recordAge(mesh::Packet* packet, uint32_t scheduled_for) {
    int empty = -1;
    for (int i = 0; i < _cap; i++) {
      if (_ages[i].pkt == packet) { _ages[i].scheduled_for = scheduled_for; return; }
      if (empty < 0 && _ages[i].pkt == NULL) empty = i;
    }
    if (empty >= 0) { _ages[empty].pkt = packet; _ages[empty].scheduled_for = scheduled_for; }
  }

  bool lookupAge(const mesh::Packet* packet, uint32_t* scheduled_for) const {
    for (int i = 0; i < _cap; i++) {
      if (_ages[i].pkt == packet) { *scheduled_for = _ages[i].scheduled_for; return true; }
    }
    return false;
  }

  void expireStaleOutbound(uint32_t now) {
    for (int i = getOutboundTotal() - 1; i >= 0; i--) {
      mesh::Packet* pkt = getOutboundByIdx(i);
      uint32_t scheduled_for;
      if (pkt && lookupAge(pkt, &scheduled_for)
          && (int32_t)(now - scheduled_for) > (int32_t)STALE_OUTBOUND_MS) {
        MESH_DEBUG_PRINTLN("RxReservePacketManager: dropping stale queued outbound");
        mesh::Packet* dropped = removeOutboundByIdx(i);
        if (dropped != NULL) {
          // Keep ownership until Dispatcher can notify retry/application state.
          // The dropped queue cannot overflow: every entry is one of the same
          // fixed _cap pool packets and is no longer in another manager queue.
          _dropped.add(dropped, 0, 0);
        }
      }
    }
  }

#if MESH_EXPAND_ESP32_PACKET_POOL
protected:
  size_t additionalQueueStorageSize(int capacity) const override {
    return PacketQueue::storageSize(capacity) + capacity * sizeof(AgeEntry);
  }

  void expandAdditionalQueues(int capacity, uint8_t* storage) override {
    _dropped.expand(capacity, storage);
    auto* ages = reinterpret_cast<AgeEntry*>(storage + PacketQueue::storageSize(capacity));
    for (int i = 0; i < capacity; ++i) {
      new (&ages[i]) AgeEntry(i < _cap ? _ages[i] : AgeEntry{nullptr, 0});
    }
    delete[] _ages;
    _ages = ages;
    _cap = capacity;
    if (_rx_reserve < capacity / 4) _rx_reserve = capacity / 4;
    _emergency_floor = _rx_reserve / 2;
  }
#endif

public:
  RxReservePacketManager(int pool_size, int rx_reserve, int expanded_size = 0)
    : StaticPoolPacketManager(pool_size, expanded_size), _rx_reserve(rx_reserve),
      _emergency_floor(rx_reserve / 2), _cap(pool_size), _dropped(pool_size) {
    _ages = new AgeEntry[pool_size];
    for (int i = 0; i < pool_size; i++) { _ages[i].pkt = NULL; _ages[i].scheduled_for = 0; }
  }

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
    recordAge(packet, scheduled_for);
    return StaticPoolPacketManager::queueOutbound(packet, priority, scheduled_for);
  }

  mesh::Packet* getNextOutbound(uint32_t now) override {
    expireStaleOutbound(now);
    return StaticPoolPacketManager::getNextOutbound(now);
  }


#if defined(MESH_W12_PRAM_SEQ_TX_LAB) && MESH_W12_PRAM_SEQ_TX_LAB
  bool reserveNextOutbound(uint32_t now, mesh::OutboundReservation& reservation) override {
    // Match get/peek expiry and preserve the existing age record on defer.
    expireStaleOutbound(now);
    return StaticPoolPacketManager::reserveNextOutbound(now, reservation);
  }

#endif
  mesh::Packet* peekNextOutbound(uint32_t now) override {
    // Dispatcher chooses active/passive channel sensing from this pointer, so
    // apply the same expiry policy as getNextOutbound() before exposing it.
    expireStaleOutbound(now);
    return StaticPoolPacketManager::peekNextOutbound(now);
  }

  bool deferOutboundForPacing(mesh::Packet* packet, uint32_t now, uint32_t scheduled_for) override {
    if (!StaticPoolPacketManager::deferOutbound(packet, scheduled_for)) return false;
    uint32_t previous;
    if ((int32_t)(scheduled_for - now) > 0 && lookupAge(packet, &previous)) {
      recordAge(packet, previous + (scheduled_for - now));
    }
    return true;
  }

  mesh::Packet* getNextDroppedOutbound() override {
    return _dropped.removeByIdx(0);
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
