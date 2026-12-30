#pragma once

#include <Dispatcher.h>

#if defined(ESP32_PLATFORM) && defined(ARDUINO_ARCH_ESP32)
#define MESH_EXPAND_ESP32_PACKET_POOL 1
#else
#define MESH_EXPAND_ESP32_PACKET_POOL 0
#endif

// Zero rejects a candidate as unknown/denied; positive values rank eligible
// scopes, with larger values preferred when received path lengths are equal.
typedef uint8_t (*FloodScopePreference)(const mesh::Packet* packet, void* context);

class PacketQueue {
  mesh::Packet** _table;
  uint8_t* _pri_table;
  uint32_t* _schedule_table;
  int _size, _num;
  int _dropped = 0;
  uint32_t _next_schedule;
#if MESH_EXPAND_ESP32_PACKET_POOL
  bool _owns_tables = true;
#endif

  void rebuildNextTime();
  void applyBestFloodTransportScope(mesh::Packet* packet,
                                    FloodScopePreference scope_preference,
                                    void* scope_preference_context) const;

public:
  PacketQueue(int max_entries);
#if MESH_EXPAND_ESP32_PACKET_POOL
  ~PacketQueue();
  PacketQueue(const PacketQueue&) = delete;
  PacketQueue& operator=(const PacketQueue&) = delete;
  static size_t storageSize(int capacity);
  void expand(int capacity, uint8_t* storage);
#endif
  mesh::Packet* get(uint32_t now, bool resolve_flood_scope = false,
                    FloodScopePreference scope_preference = NULL,
                    void* scope_preference_context = NULL
#if defined(MESH_W12_PRAM_SEQ_TX_LAB) && MESH_W12_PRAM_SEQ_TX_LAB
                    , uint8_t* reserved_priority = NULL, uint32_t* reserved_schedule = NULL
#endif
                    );
  mesh::Packet* peek(uint32_t now) const;
  bool add(mesh::Packet* packet, uint8_t priority, uint32_t scheduled_for);
  int count() const { return _num; }
  int available() const { return _size - _num - _dropped; }
  int capacity() const { return _size; }
  int countBefore(uint32_t now) const;
  bool getNextTime(uint32_t now, uint32_t& scheduled_for) const;
  mesh::Packet* itemAt(int i) const {
    if (i < 0 || i >= _num) return NULL;
    return _table[i];
  }
  mesh::Packet* removeByIdx(int i);
  void dropByIdx(int i);
  mesh::Packet* takeDropped();
  bool reschedule(mesh::Packet* packet, uint32_t scheduled_for);
};

class StaticPoolPacketManager : public mesh::PacketManager {
  PacketQueue unused, send_queue, rx_queue;
  // A removed or postponed entry can leave an early hint. The next sweep
  // recomputes it, so idle loops never need to walk the whole TX queue.
  uint32_t next_expiry = 0;
  void noteDeadline(uint32_t deadline);
  FloodScopePreference flood_scope_preference;
  void* flood_scope_preference_context;
#if MESH_EXPAND_ESP32_PACKET_POOL
  int expansion_limit;
  uint8_t* expansion_storage = nullptr;
  bool expansion_attempted = false;
  void expandIfNeeded();
#endif
#if defined(MESH_W12_PRAM_SEQ_TX_LAB) && MESH_W12_PRAM_SEQ_TX_LAB
  mesh::Packet* reserved_outbound = nullptr;
  uint32_t reservation_generation = 0;
  uint32_t reserved_schedule = 0;
  uint8_t reserved_priority = 0;
  bool reservationMatches(const mesh::OutboundReservation& reservation) const;
#endif

protected:
  bool queueWithTimeout(mesh::Packet* packet, uint8_t priority, uint32_t scheduled_for, uint32_t timeout);
#if MESH_EXPAND_ESP32_PACKET_POOL
  virtual size_t additionalQueueStorageSize(int capacity) const { (void)capacity; return 0; }
  virtual void expandAdditionalQueues(int capacity, uint8_t* storage) {
    (void)capacity; (void)storage;
  }
#endif

public:
  StaticPoolPacketManager(int pool_size, int expanded_size = 0);
#if MESH_EXPAND_ESP32_PACKET_POOL
  ~StaticPoolPacketManager();
  StaticPoolPacketManager(const StaticPoolPacketManager&) = delete;
  StaticPoolPacketManager& operator=(const StaticPoolPacketManager&) = delete;
#endif

  void setFloodScopePreference(FloodScopePreference preference, void* context) {
    flood_scope_preference = preference;
    flood_scope_preference_context = context;
  }

  mesh::Packet* allocNew() override;
  void free(mesh::Packet* packet) override;
  bool queueOutbound(mesh::Packet* packet, uint8_t priority, uint32_t scheduled_for) override;
  mesh::Packet* getNextOutbound(uint32_t now) override;
#if defined(MESH_W12_PRAM_SEQ_TX_LAB) && MESH_W12_PRAM_SEQ_TX_LAB
  bool supportsOutboundReservation() const override { return true; }
  bool reserveNextOutbound(uint32_t now, mesh::OutboundReservation& reservation) override;
  bool deferReservedOutbound(mesh::OutboundReservation& reservation, uint32_t retry_at) override;
  bool releaseOutboundReservation(mesh::OutboundReservation& reservation) override;
#endif
  mesh::Packet* peekNextOutbound(uint32_t now) override;
  void expireOutbound(uint32_t now) override;
  bool getNextOutboundExpiry(uint32_t& deadline) const override {
    deadline = next_expiry;
    return send_queue.count() != 0;
  }
  mesh::Packet* getNextDroppedOutbound() override { return send_queue.takeDropped(); }
  bool deferOutboundForPacing(mesh::Packet* packet, uint32_t now, uint32_t scheduled_for) override;
  bool deferOutbound(mesh::Packet* packet, uint32_t scheduled_for) override {
    return send_queue.reschedule(packet, scheduled_for);
  }
  int getOutboundCount(uint32_t now) const override;
  int getOutboundTotal() const override;
  bool getNextOutboundTime(uint32_t now, uint32_t& scheduled_for) const override;
  int getFreeCount() const override;
  int getRetryPacketReserve() const override;
  mesh::Packet* getOutboundByIdx(int i) override;
  mesh::Packet* removeOutboundByIdx(int i) override;
  void queueInbound(mesh::Packet* packet, uint32_t scheduled_for) override;
  mesh::Packet* getNextInbound(uint32_t now) override;
  bool getNextInboundTime(uint32_t now, uint32_t& scheduled_for) const override;
};
