#include "StaticPoolPacketManager.h"
#ifndef MAX_PACKET_QUEUE_AGE_MS
#define MAX_PACKET_QUEUE_AGE_MS 60000UL
#endif
#if MESH_EXPAND_ESP32_PACKET_POOL
#include <esp_heap_caps.h>
#include <new>
#include <helpers/MQTTConnectionAdmission.h>
static_assert(alignof(mesh::Packet) <= alignof(mesh::Packet*),
              "Align the packet expansion block for Packet");
#endif

#if defined(MESH_W12_PRAM_EXPERIMENT) && MESH_W12_PRAM_EXPERIMENT
// The scanner packet pool runtime reservations assume this ceiling.
// Keep it linked to the real packet type as local metadata evolves.
static_assert(sizeof(mesh::Packet) <= 336,
              "Update the LR2021 scanner packet pool RAM budget");
#endif

#if defined(HELTEC_LORA_V4)
static_assert(sizeof(mesh::Packet) <= 304, "Update the Heltec V4 packet pool RAM budget");
#endif

PacketQueue::PacketQueue(int max_entries) {
  _table = new mesh::Packet*[max_entries];
  _pri_table = new uint8_t[max_entries];
  _schedule_table = new uint32_t[max_entries];
  _size = max_entries;
  _num = 0;
  _next_schedule = 0;
}

#if MESH_EXPAND_ESP32_PACKET_POOL
PacketQueue::~PacketQueue() {
  if (_owns_tables) {
    delete[] _table;
    delete[] _pri_table;
    delete[] _schedule_table;
  }
}

size_t PacketQueue::storageSize(int capacity) {
  const size_t bytes = capacity * (sizeof(mesh::Packet*) + sizeof(uint32_t) + sizeof(uint8_t));
  const size_t alignment = alignof(mesh::Packet*);
  return (bytes + alignment - 1) & ~(alignment - 1);
}

void PacketQueue::expand(int capacity, uint8_t* storage) {
  auto** table = reinterpret_cast<mesh::Packet**>(storage);
  auto* schedules = reinterpret_cast<uint32_t*>(table + capacity);
  auto* priorities = reinterpret_cast<uint8_t*>(schedules + capacity);
  memcpy(table, _table, _num * sizeof(*table));
  if (_dropped) memcpy(table + capacity - _dropped, _table + _size - _dropped,
                       _dropped * sizeof(*table));
  memcpy(priorities, _pri_table, _num * sizeof(*priorities));
  memcpy(schedules, _schedule_table, _num * sizeof(*schedules));
  if (_owns_tables) {
    delete[] _table;
    delete[] _pri_table;
    delete[] _schedule_table;
  }
  _table = table;
  _pri_table = priorities;
  _schedule_table = schedules;
  _size = capacity;
  _owns_tables = false;
}
#endif

int PacketQueue::countBefore(uint32_t now) const {
  if (now == 0xFFFFFFFF) return _num;  // sentinel: count all entries regardless of schedule

  int n = 0;
  for (int j = 0; j < _num; j++) {
    if ((int32_t)(_schedule_table[j] - now) > 0) continue;   // scheduled for future... ignore for now
    n++;
  }
  return n;
}

bool PacketQueue::getNextTime(uint32_t now, uint32_t& scheduled_for) const {
  if (_num == 0) return false;
  scheduled_for = (int32_t)(_next_schedule - now) <= 0 ? now : _next_schedule;
  return true;
}

void PacketQueue::rebuildNextTime() {
  if (_num == 0) {
    _next_schedule = 0;
    return;
  }
  _next_schedule = _schedule_table[0];
  for (int i = 1; i < _num; i++) {
    if ((int32_t)(_schedule_table[i] - _next_schedule) < 0) {
      _next_schedule = _schedule_table[i];
    }
  }
}

mesh::Packet* PacketQueue::get(uint32_t now, bool resolve_flood_scope,
                               FloodScopePreference scope_preference,
                               void* scope_preference_context
#if defined(MESH_W12_PRAM_SEQ_TX_LAB) && MESH_W12_PRAM_SEQ_TX_LAB
                               , uint8_t* reserved_priority, uint32_t* reserved_schedule
#endif
                               ) {
  uint8_t min_pri = 0xFF;
  int best_idx = -1;
  for (int j = 0; j < _num; j++) {
    if ((int32_t)(_schedule_table[j] - now) > 0) continue;   // scheduled for future... ignore for now
    if (_pri_table[j] < min_pri) {  // select most important priority amongst non-future entries
      min_pri = _pri_table[j];
      best_idx = j;
    }
  }
  if (best_idx < 0) return NULL;   // empty, or all items are still in the future

#if defined(MESH_W12_PRAM_SEQ_TX_LAB) && MESH_W12_PRAM_SEQ_TX_LAB
  if (reserved_priority) *reserved_priority = _pri_table[best_idx];
  if (reserved_schedule) *reserved_schedule = _schedule_table[best_idx];
#endif
  if (resolve_flood_scope) {
    applyBestFloodTransportScope(_table[best_idx], scope_preference,
                                 scope_preference_context);
  }
  return removeByIdx(best_idx);
}

mesh::Packet* PacketQueue::peek(uint32_t now) const {
  uint8_t min_pri = 0xFF;
  int best_idx = -1;
  for (int j = 0; j < _num; j++) {
    if ((int32_t)(_schedule_table[j] - now) > 0) continue;
    if (_pri_table[j] < min_pri) {
      min_pri = _pri_table[j];
      best_idx = j;
    }
  }
  return best_idx < 0 ? NULL : _table[best_idx];
}

mesh::Packet* PacketQueue::removeByIdx(int i) {
  if (i < 0 || i >= _num) return NULL;  // invalid index

  mesh::Packet* item = _table[i];
  uint32_t removed_schedule = _schedule_table[i];
  _num--;
  while (i < _num) {
    _table[i] = _table[i+1];
    _pri_table[i] = _pri_table[i+1];
    _schedule_table[i] = _schedule_table[i+1];
    i++;
  }
  if (_num == 0 || removed_schedule == _next_schedule) rebuildNextTime();
  return item;
}

// Hold expired packets at the other end of the existing pointer array until
// Dispatcher has notified their owners. No second queue or allocation needed.
void PacketQueue::dropByIdx(int i) {
  if (auto* packet = removeByIdx(i)) {
    ++_dropped;
    _table[_size - _dropped] = packet;
  }
}

mesh::Packet* PacketQueue::takeDropped() {
  if (!_dropped) return nullptr;
  auto* packet = _table[_size - _dropped];
  --_dropped;
  return packet;
}

bool PacketQueue::reschedule(mesh::Packet* packet, uint32_t scheduled_for) {
  for (int i = 0; i < _num; ++i) {
    if (_table[i] != packet) continue;
    _schedule_table[i] = scheduled_for;
    rebuildNextTime();
    return true;
  }
  return false;
}

bool PacketQueue::add(mesh::Packet* packet, uint8_t priority, uint32_t scheduled_for) {
  if (!available()) {
    return false;
  }
  _table[_num] = packet;
  _pri_table[_num] = priority;
  _schedule_table[_num] = scheduled_for;
  if (_num == 0 || (int32_t)(scheduled_for - _next_schedule) < 0) {
    _next_schedule = scheduled_for;
  }
  _num++;
  return true;
}

void PacketQueue::applyBestFloodTransportScope(mesh::Packet* packet,
                                               FloodScopePreference scope_preference,
                                               void* scope_preference_context) const {
  // Scope validity is application-specific. Without a validator there is no
  // safe way to distinguish a locally-allowed scope from arbitrary codes.
  if (packet == NULL || !packet->isRouteFlood()
      || packet->getPayloadType() == PAYLOAD_TYPE_TRACE
      || scope_preference == NULL) return;

  uint8_t packet_hash[MAX_HASH_SIZE];
  packet->calculatePacketHash(packet_hash);

  const mesh::Packet* best = NULL;
  uint8_t best_hops = 0xFF;
  uint8_t best_preference = 0;
  for (int i = 0; i < _num; i++) {
    const mesh::Packet* candidate = _table[i];
    if (candidate == NULL || candidate->getRouteType() != ROUTE_TYPE_TRANSPORT_FLOOD
        || candidate->radio_profile != packet->radio_profile
        || candidate->radio_generation != packet->radio_generation) continue;
    uint8_t candidate_hash[MAX_HASH_SIZE];
    candidate->calculatePacketHash(candidate_hash);
    if (memcmp(packet_hash, candidate_hash, sizeof(packet_hash)) != 0) continue;

    uint8_t hops = candidate->getPathHashCount();
    uint8_t preference = scope_preference(candidate, scope_preference_context);
    if (preference == 0) continue;  // unknown, denied, or otherwise unusable here
    if (best == NULL || hops < best_hops
        || (hops == best_hops && preference > best_preference)) {
      best = candidate;
      best_hops = hops;
      best_preference = preference;
    }
  }
  if (best == NULL) return;

  // Keep the receive-quality winner's path, SNR, and schedule, but give it the
  // scope carried by the shortest equivalent scoped copy. Equal paths prefer
  // the most specific locally-recognized scope supplied by the application.
  packet->header = (packet->header & (uint8_t)~PH_ROUTE_MASK) | ROUTE_TYPE_TRANSPORT_FLOOD;
  if (packet != best) {
    memcpy(packet->transport_codes, best->transport_codes, sizeof(packet->transport_codes));
  }
}

StaticPoolPacketManager::StaticPoolPacketManager(int pool_size, int expanded_size)
    : unused(pool_size), send_queue(pool_size), rx_queue(pool_size),
      flood_scope_preference(NULL), flood_scope_preference_context(NULL)
#if MESH_EXPAND_ESP32_PACKET_POOL
      , expansion_limit(expanded_size)
#endif
{
#if !MESH_EXPAND_ESP32_PACKET_POOL
  (void)expanded_size;
#endif
  // load up our unusued Packet pool
  for (int i = 0; i < pool_size; i++) {
    unused.add(new mesh::Packet(), 0, 0);
  }
}

#if MESH_EXPAND_ESP32_PACKET_POOL
StaticPoolPacketManager::~StaticPoolPacketManager() {
  if (expansion_storage) heap_caps_free(expansion_storage);
}

void StaticPoolPacketManager::expandIfNeeded() {
  const int current = unused.capacity();
  if (expansion_limit <= current) return;
  if (unused.count() > getRetryPacketReserve() + 1) {
    expansion_attempted = false;
    return;
  }
  // Try once per period of low free capacity. Avoid retrying a heap allocation
  // on every received frame while wireless or OTA owns the available memory.
  if (expansion_attempted) return;
  expansion_attempted = true;

  auto bytesFor = [this, current](int capacity) {
    return 3 * PacketQueue::storageSize(capacity) + additionalQueueStorageSize(capacity)
        + (capacity - current) * sizeof(mesh::Packet);
  };
  int capacity = expansion_limit;
  auto* storage = static_cast<uint8_t*>(heap_caps_malloc(bytesFor(capacity),
      MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  if (!storage) {
    // Leave the established wireless cold-start reserve in internal DMA RAM.
    constexpr uint32_t caps = MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA;
    constexpr size_t reserve = MQTTConnectionAdmission::kDmaReserveBytes
        + MQTTConnectionAdmission::kColdStartAllowanceBytes;
    const size_t free = heap_caps_get_free_size(caps);
    const size_t largest = heap_caps_get_largest_free_block(caps);
    while (capacity > current && (free < bytesFor(capacity) + reserve
        || largest < bytesFor(capacity) + MQTTConnectionAdmission::kColdStartLargestBytes)) {
      --capacity;
    }
    if (capacity == current) return;
    storage = static_cast<uint8_t*>(heap_caps_malloc(bytesFor(capacity), caps));
    if (!storage) return;
  }

  // All storage is available before moving any queue tables. Existing Packet
  // addresses are stable so retry, ACK and in-flight references still work.
  const size_t queue_size = PacketQueue::storageSize(capacity);
  const size_t additional_queue_size = additionalQueueStorageSize(capacity);
  unused.expand(capacity, storage);
  send_queue.expand(capacity, storage + queue_size);
  rx_queue.expand(capacity, storage + 2 * queue_size);
  uint8_t* extra = storage + 3 * queue_size;
  expandAdditionalQueues(capacity, extra);
  extra += additional_queue_size;
  for (int i = current; i < capacity; ++i, extra += sizeof(mesh::Packet)) {
    unused.add(new (extra) mesh::Packet(), 0, 0);
  }
  expansion_storage = storage;
  expansion_limit = capacity;
}
#endif

mesh::Packet* StaticPoolPacketManager::allocNew() {
#if MESH_EXPAND_ESP32_PACKET_POOL
  expandIfNeeded();
#endif
  auto* packet = unused.removeByIdx(0);  // NULL if empty.
#if defined(MESH_W12_PRAM_SEQ_TX_LAB) && MESH_W12_PRAM_SEQ_TX_LAB
  if (packet) { packet->w12_pre_tx_deadline=0; packet->w12_post_tx_retry_used=false; }
#endif
#if MESH_ENABLE_LR2021_AUTO_XTRIM
  if (packet) packet->lr2021_frequency = {};
#endif
#if defined(WITH_UDP_BRIDGE)
  if (packet) packet->udp_bridge_ingress = false;
#endif
  if (packet) {
    packet->received_in_sink_scope = false;
    packet->channel_busy_waiting = mesh::Packet::ChannelClear;
  }
  return packet;
}

int StaticPoolPacketManager::getRetryPacketReserve() const {
  const int reserve = unused.capacity() / 5;
  return reserve < 6 ? reserve : 6;
}

void StaticPoolPacketManager::free(mesh::Packet* packet) {
  if (packet == NULL) return;
#if defined(MESH_W12_PRAM_SEQ_TX_LAB) && MESH_W12_PRAM_SEQ_TX_LAB
  // Do not let an abandoned token requeue a packet that was already freed.
  if (reserved_outbound == packet) reserved_outbound = nullptr;
#endif
  if (!unused.add(packet, 0, 0)) {
    MESH_DEBUG_PRINTLN("free: unused queue full, possible double-free detected");
  }
}

bool StaticPoolPacketManager::queueOutbound(mesh::Packet* packet, uint8_t priority, uint32_t scheduled_for) {
  return queueWithTimeout(packet, priority, scheduled_for, MAX_PACKET_QUEUE_AGE_MS);
}

void StaticPoolPacketManager::noteDeadline(uint32_t deadline) {
  if (send_queue.count() == 1 || int32_t(deadline - next_expiry) < 0) next_expiry = deadline;
}

bool StaticPoolPacketManager::queueWithTimeout(mesh::Packet* packet, uint8_t priority,
                                               uint32_t scheduled_for, uint32_t timeout) {
  if (packet == NULL) return false;
#if defined(MESH_W12_PRAM_SEQ_TX_LAB) && MESH_W12_PRAM_SEQ_TX_LAB
  if (packet == reserved_outbound) return false;
  // Keep the removed packet's exact queue slot available for rollback, even
  // when a caller queues a packet that does not belong to our fixed pool.
  if (reserved_outbound && send_queue.available() <= 1) return false;
#endif
  if (!send_queue.add(packet, priority, scheduled_for)) {
    MESH_DEBUG_PRINTLN("queueOutbound: send queue full, dropping packet");
    return false;
  }
  packet->tx_queue_deadline = scheduled_for + timeout;
  packet->waited_tx_budget = false;
  noteDeadline(packet->tx_queue_deadline);
  return true;
}

void StaticPoolPacketManager::expireOutbound(uint32_t now) {
  if (!send_queue.count() || int32_t(now - next_expiry) <= 0) return;
  bool found = false;
  for (int i = send_queue.count() - 1; i >= 0; --i) {
    const uint32_t deadline = send_queue.itemAt(i)->tx_queue_deadline;
    if (int32_t(now - deadline) > 0) {
      send_queue.dropByIdx(i);
    } else if (!found || int32_t(deadline - next_expiry) < 0) {
      next_expiry = deadline;
      found = true;
    }
  }
}

bool StaticPoolPacketManager::deferOutboundForPacing(mesh::Packet* packet, uint32_t now,
                                                     uint32_t scheduled_for) {
  if (!deferOutbound(packet, scheduled_for)) return false;
  // Only deliberate quiet time pauses the clock. Ordinary CAD and profile
  // deferrals leave the original deadline intact.
  if (int32_t(scheduled_for - now) > 0) packet->tx_queue_deadline += scheduled_for - now;
  return true;
}

mesh::Packet* StaticPoolPacketManager::getNextOutbound(uint32_t now) {
  expireOutbound(now);
  //send_queue.sort();   // sort by scheduled_for/priority first
  return send_queue.get(now);
}

#if defined(MESH_W12_PRAM_SEQ_TX_LAB) && MESH_W12_PRAM_SEQ_TX_LAB
bool StaticPoolPacketManager::reservationMatches(const mesh::OutboundReservation& r) const {
  return r.packet && r.packet == reserved_outbound && r.owner == this
      && r.generation && r.generation == reservation_generation
      && r.priority == reserved_priority && r.scheduled_for == reserved_schedule;
}

bool StaticPoolPacketManager::reserveNextOutbound(uint32_t now, mesh::OutboundReservation& r) {
  // Refuse to overwrite the caller's outstanding token or another lease.
  if (r.packet || r.owner || reserved_outbound) return false;
  expireOutbound(now);
  uint8_t priority = 0;
  uint32_t scheduled_for = 0;
  auto* packet = send_queue.get(now, false, nullptr, nullptr, &priority, &scheduled_for);
  if (!packet) return false;
  if (++reservation_generation == 0) ++reservation_generation;
  reserved_outbound = packet;
  reserved_priority = priority; reserved_schedule = scheduled_for;
  r.packet = packet; r.owner = this; r.priority = priority;
  r.scheduled_for = scheduled_for; r.generation = reservation_generation;
  return true;
}

bool StaticPoolPacketManager::deferReservedOutbound(mesh::OutboundReservation& r, uint32_t retry_at) {
  if (!reservationMatches(r) || !send_queue.add(r.packet, reserved_priority, retry_at)) return false;
  noteDeadline(r.packet->tx_queue_deadline);
  reserved_outbound = nullptr;
  r = {};
  return true;
}

bool StaticPoolPacketManager::releaseOutboundReservation(mesh::OutboundReservation& r) {
  if (!reservationMatches(r)) return false;
  reserved_outbound = nullptr;
  r = {};
  return true;
}

#endif
mesh::Packet* StaticPoolPacketManager::peekNextOutbound(uint32_t now) {
  expireOutbound(now);
  return send_queue.peek(now);
}

int  StaticPoolPacketManager::getOutboundCount(uint32_t now) const {
  return send_queue.countBefore(now);
}

int  StaticPoolPacketManager::getOutboundTotal() const {
  return send_queue.count();
}

bool StaticPoolPacketManager::getNextOutboundTime(uint32_t now, uint32_t& scheduled_for) const {
  return send_queue.getNextTime(now, scheduled_for);
}

int StaticPoolPacketManager::getFreeCount() const {
  return unused.count();
}

mesh::Packet* StaticPoolPacketManager::getOutboundByIdx(int i) {
  return send_queue.itemAt(i);
}
mesh::Packet* StaticPoolPacketManager::removeOutboundByIdx(int i) {
  return send_queue.removeByIdx(i);
}

void StaticPoolPacketManager::queueInbound(mesh::Packet* packet, uint32_t scheduled_for) {
  if (packet == NULL) return;
  if (!rx_queue.add(packet, 0, scheduled_for)) {
    MESH_DEBUG_PRINTLN("queueInbound: rx queue full, dropping packet");
    free(packet);
  }
}
mesh::Packet* StaticPoolPacketManager::getNextInbound(uint32_t now) {
  return rx_queue.get(now, true, flood_scope_preference,
                      flood_scope_preference_context);
}

bool StaticPoolPacketManager::getNextInboundTime(uint32_t now, uint32_t& scheduled_for) const {
  return rx_queue.getNextTime(now, scheduled_for);
}
