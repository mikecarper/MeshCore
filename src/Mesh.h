#pragma once
#include "helpers/ColdBoot.h"

#include <Dispatcher.h>
#include <helpers/ota/OtaTiming.h>
#include <helpers/FloodAdvertLimiter.h>
#include <helpers/PublicChannel.h>

// OTA-over-LoRa transport is understood by every Mesh role even when the OTA manager/installer is not
// compiled in. Repeaters can therefore relay PAYLOAD_TYPE_OTA opaquely while they are on TempRadio.
// Periodic OTA discovery stays at the lowest priority. Once an image transfer starts, its manifest,
// block, and proof exchange is a primary operation at every origin and relay hop.
#ifndef OTA_TX_PRIORITY
#define OTA_TX_PRIORITY 250
#endif
#ifndef OTA_TRANSFER_TX_PRIORITY
#define OTA_TRANSFER_TX_PRIORITY 0
#endif
// Keep this many pool slots free while relaying background OTA discovery. An explicitly requested transfer
// is primary and bypasses this discovery-only reserve gate.
#ifndef OTA_FWD_MIN_FREE
#define OTA_FWD_MIN_FREE 4
#endif
// The OTA manager emits one retained response at a time, and this adapter keeps only a small number of OTA
// responses queued behind the packet currently on air. Unrelated queued traffic does not block the primary
// transfer. The free-pool floor preserves RX capacity and gives private-network relays a chance to forward
// each fragment before the origin fills the channel again.
#ifndef OTA_EGRESS_QUEUE_CREDIT
#define OTA_EGRESS_QUEUE_CREDIT 2
#endif
#ifndef OTA_EGRESS_MIN_FREE
#define OTA_EGRESS_MIN_FREE 4
#endif
#ifndef OTA_RETRY_TICK_MS
#define OTA_RETRY_TICK_MS 1000
#endif

namespace mesh {

namespace ota { class OtaManager; }

static_assert(sizeof(FLOOD_PUBLIC_CHANNEL_SECRET) == PUB_KEY_SIZE, "Public channel secret size");

#ifndef MAX_DIRECT_RETRY_SLOTS
  #define MAX_DIRECT_RETRY_SLOTS  6
#endif

#ifndef MAX_FLOOD_RETRY_SLOTS
  #define MAX_FLOOD_RETRY_SLOTS   6
#endif

#define TOTAL_DIRECT_RETRY_SLOTS (2 * MAX_DIRECT_RETRY_SLOTS)
#define TOTAL_FLOOD_RETRY_SLOTS (2 * MAX_FLOOD_RETRY_SLOTS)

#ifndef MAX_RECENT_ADVERT_ECHOS
  #define MAX_RECENT_ADVERT_ECHOS  8
#endif
#if MAX_RECENT_ADVERT_ECHOS < 1
  #error "MAX_RECENT_ADVERT_ECHOS must be at least 1"
#endif

#ifndef FLOOD_RETRY_PATH_GATE_DISABLED
  #define FLOOD_RETRY_PATH_GATE_DISABLED  0xFF
#endif

class GroupChannel {
public:
  uint8_t hash[PATH_HASH_SIZE];
  uint8_t secret[PUB_KEY_SIZE];
  uint8_t tx_radio = RADIO_TX_AUTO;  // local setting, not part of the channel key
};

/**
 * An abstraction of the data tables needed to be maintained
*/
class MeshTables {
public:
  virtual bool wasSeen(const Packet* packet) = 0;
  virtual void markSeen(const Packet* packet) = 0;
  virtual void markSent(const Packet* packet) = 0;
  virtual void clear(const Packet* packet) = 0;    // remove this packet hash from table
};

/**
 * \brief  The next layer in the basic Dispatcher task, Mesh recognises the particular Payload TYPES,
 *     and provides virtual methods for sub-classes on handling incoming, and also preparing outbound Packets.
*/
class Mesh : public Dispatcher {
  static constexpr uint32_t REPEAT_STARTUP_MS = 45000;
  bool canForwardPacket(const Packet* packet) {
    return packet && !_cold_boot_repeat_hold && !packet->received_in_sink_scope && allowPacketForward(packet);
  }
  struct DirectRetryEntry {
    Packet* packet;
    Packet* trigger_packet;
    unsigned long retry_started_at;
    unsigned long echo_wait_started_at;
    unsigned long retry_at;
    uint32_t retry_delay;
    // Text replacements and TRACE replacements are mutually exclusive.
    union {
      uint32_t message_timestamp;
      uint8_t trace_replacement_key[MAX_HASH_SIZE];
    };
    uint8_t retry_attempts_sent;
    uint8_t retry_key[MAX_HASH_SIZE];
    // Text replacement, TRACE prefix, and ACK path checks use disjoint types.
    // Keep the echo keys after the last packet is freed without growing a slot.
    union {
      uint8_t message_replacement_key[MAX_HASH_SIZE];
      uint8_t trace_prefix_key[MAX_HASH_SIZE];
      uint8_t ack_echo_path_key[MAX_HASH_SIZE];
    };
    uint8_t next_hop_hash[MAX_HASH_SIZE];
    uint8_t next_hop_hash_len;
    uint8_t payload_type;
    uint8_t priority;
    uint8_t progress_marker;
#if (defined(NRF52_PLATFORM) && MESH_CLIENT_REPEATER_ONLY) || (defined(ESP32_PLATFORM) && defined(COMPANION_RADIO_FULL))
    // Loop-owned flags are never serialized or passed by reference. Pack
    // these on RAM-constrained roles while retaining the same retry counts.
    bool expect_path_growth : 1;
    bool final_hop_retry : 1;
    bool waiting_final_echo : 1;
    bool queued : 1;
    bool has_message_replacement_key : 1;
    bool active : 1;
#else
    bool expect_path_growth;
    bool final_hop_retry;
    bool waiting_final_echo;
    bool queued;
    bool has_message_replacement_key;
    bool active;
#endif
  };

  struct FloodRetryEntry {
    Packet* packet;
    Packet* trigger_packet;
    unsigned long retry_started_at;
    unsigned long retry_at;
    uint32_t retry_delay;
    uint32_t message_timestamp;
    uint8_t retry_attempts_sent;
    uint8_t retry_key[MAX_HASH_SIZE];
    uint8_t message_replacement_key[MAX_HASH_SIZE];
    uint8_t priority;
    uint8_t progress_marker;
#if (defined(NRF52_PLATFORM) && MESH_CLIENT_REPEATER_ONLY) || (defined(ESP32_PLATFORM) && defined(COMPANION_RADIO_FULL))
    bool self_advert : 1;
    bool waiting_final_echo : 1;
    bool queued : 1;
    bool has_message_replacement_key : 1;
    bool active : 1;
#else
    bool self_advert;
    bool waiting_final_echo;
    bool queued;
    bool has_message_replacement_key;
    bool active;
#endif
  };
#if (defined(NRF52_PLATFORM) && MESH_CLIENT_REPEATER_ONLY) || (defined(ESP32_PLATFORM) && defined(COMPANION_RADIO_FULL))
  static_assert(sizeof(void*) != 4 || sizeof(DirectRetryEntry) <= 64,
                "Direct retry flags must not add per-slot alignment padding");
  static_assert(sizeof(void*) != 4 || sizeof(FloodRetryEntry) <= 44,
                "Flood retry flags must not add per-slot alignment padding");
#endif

  struct RecentAdvertEchoEntry {
    uint8_t packet_hash[MAX_HASH_SIZE];
    uint32_t advert_timestamp;
    uint32_t watch_started_at;
    uint8_t progress_marker;
    bool confirmed;
    bool valid;
    uint8_t radio_profile;
    uint32_t radio_generation;
  };

  static const uint8_t OTA_REQUEST_TRACK_SLOTS = 4;
  struct OtaRequestTrackEntry {
    uint8_t key[7];                    // message type + manifest_id + block_idx
    uint8_t min_path_hops : 7;         // getPathHashCount() is six bits
    uint8_t valid : 1;
    uint32_t last_request_ms;
  };

  // OTA retries deliberately reuse their payload/hash. Keep a small, timed
  // forwarding cache instead of letting the ordinary FIFO suppress them for
  // an entire transfer. 16 * 16 bytes; no per-packet allocation.
  struct OtaForwardEntry {
    uint8_t hash[MAX_HASH_SIZE];
    uint32_t forwarded_at;
    uint8_t min_hops;
    uint8_t profile;
    bool valid;
  };
  OtaForwardEntry _ota_forwarded[16] = {};
  uint8_t _ota_forward_next = 0;
  bool _cold_boot_repeat_hold = false;
  bool allowOtaForwardRetry(const Packet* packet);
  OtaForwardEntry* findOtaForwardEntry(const uint8_t* hash, uint8_t profile);
  void rememberOtaForward(const Packet* packet);
  void resetOtaForwardCache();

  RTCClock* _rtc;
  RNG* _rng;
  MeshTables* _tables;
#if MESH_ENABLE_FLOOD_RETURN_FILTER
  // One FIFO shared by the two physical profiles. Generation changes retire
  // only the affected profile. Individual FHSS hops keep the same generation.
  struct FloodReturnEntry {
    uint32_t sent_at;
    uint8_t prefix[6], tail[2], path_hash[6];
    uint8_t path_len;  // packed width/count, zero for an unused entry
    uint8_t type : 4;
    uint8_t profile : 1;
    uint8_t verified : 1;
  };
  static constexpr uint8_t FLOOD_RETURN_SLOTS = 16;
  static constexpr uint32_t FLOOD_RETURN_MS = 30000;
  FloodReturnEntry _flood_returns[FLOOD_RETURN_SLOTS] = {};
  uint32_t _flood_return_generation[2] = {};
  uint8_t _next_flood_return = 0;
#endif
  DirectRetryEntry _direct_retries[TOTAL_DIRECT_RETRY_SLOTS];
  FloodRetryEntry _flood_retries[TOTAL_FLOOD_RETRY_SLOTS];
  RecentAdvertEchoEntry _recent_advert_echoes[MAX_RECENT_ADVERT_ECHOS];
  OtaRequestTrackEntry _ota_request_track[OTA_REQUEST_TRACK_SLOTS] = {};
  uint32_t _ota_relay_decay_at = 0;
  uint8_t _ota_relay_backoff_level = 0;
  uint8_t _active_direct_retry_count;
  uint8_t _active_flood_retry_count;
  uint8_t _waiting_direct_retry_count;
  uint8_t _waiting_flood_retry_count;
  uint8_t _next_recent_advert_echo;
  unsigned long _next_direct_retry_timeout;
  unsigned long _next_flood_retry_timeout;
  uint32_t _retry_radio_generations[2] = {};
  RadioCrossMode _retry_cross_mode = RadioCrossMode::Auto;

  void removePathPrefix(Packet* packet, uint8_t prefix_count);
  bool routeDirectRecvAcks(Packet* packet, uint32_t delay_millis);
  void rebuildNextDirectRetryTimeout();
  void rebuildNextFloodRetryTimeout();
  void clearDirectRetrySlot(int idx);
  void retireDirectRetrySlot(int idx, bool delivered = false);
  void calculateDirectRetryKey(const Packet* packet, uint8_t* dest_key) const;
  bool calculateTraceReplacementKey(const Packet* packet, uint8_t* dest_key) const;
  void replaceQueuedTraceRetries(const Packet* packet);
  bool cancelDirectRetryOnEcho(const Packet* packet);
  void armDirectRetryOnSendComplete(const Packet* packet);
  Packet* obtainRetryPacket();
  void clearPendingDirectRetryOnSendFail(const Packet* packet);
  bool getDirectRetryTarget(const Packet* packet, const uint8_t*& next_hop_hash, uint8_t& next_hop_hash_len,
                            uint8_t& progress_marker, bool& expect_path_growth) const;
  bool canDecodeDirectPayloadForSelf(const Packet* packet);
  bool hasValidPersonalMAC(const Packet* packet);
  void maybeScheduleDirectRetry(const Packet* packet, uint8_t priority, bool final_hop_retry = false);
  void clearFloodRetrySlot(int idx);
  void retireFloodRetrySlot(int idx, bool delivered = false);
  void replaceQueuedSelfAdvertRetries(const Packet* packet);
  bool cancelFloodRetryOnEcho(const Packet* packet);
  bool getRecentAdvertTimestamp(const Packet* packet, uint32_t& timestamp) const;
  bool isRecentAdvertTimestamp(uint32_t timestamp) const;
  void watchForwardedAdvertEcho(const Packet* packet);
  void observeForwardedAdvertEcho(const Packet* packet);
  bool shouldSuppressEchoedAdvertForward(const Packet* packet) const;
  uint8_t getEffectiveFloodRetryMaxAttempts(const Packet* packet) const;
  uint8_t getEligibleFloodRetryMaxAttempts(const Packet* packet) const;
  void armFloodRetryOnSendComplete(const Packet* packet);
  void clearPendingFloodRetryOnSendFail(const Packet* packet);
  void maybeScheduleFloodRetry(const Packet* packet, uint8_t priority);
  void resetOtaRelayBackoff();
  void observeOtaRequestPressure(const Packet* packet);
  void decayOtaRelayBackoff();
  void serviceLoopMaintenance();
  //void routeRecvAcks(Packet* packet, uint32_t delay_millis);
  DispatcherAction forwardMultipartDirect(Packet* pkt, uint32_t delay_millis);

protected:
  bool waitingToRepeatAfterColdBoot() const { return _cold_boot_repeat_hold; }
  static bool isTelemetryHistoryPayload(const Packet* packet);

  // Roles with lazily persisted state can veto an OTA reset until that state
  // is durable. The OTA apply remains armed and is retried later.
  virtual bool prepareForOtaReboot() { return true; }
  // Power-saving roles must stay runnable while the deferred OTA reboot grace
  // period (or a persistence retry) is pending. On nRF52, board.sleep() has no
  // timer wake and could otherwise strand an already-approved update.
  bool hasPendingOtaApply() const;
  DispatcherAction onRecvPacket(Packet* pkt) override;
#if MESH_ENABLE_FLOOD_RETURN_FILTER
  void onFloodTransmitted(const Packet* packet) override;
  bool shouldSuppressFloodReturn(const Packet* packet) override;
  // Called only for a structurally valid, encrypted group packet.
  virtual bool verifyFloodReturnChannel(const Packet* packet);
#endif
  void onTracePacketQueuedForSend(Packet* packet) override;
  void onSendComplete(Packet* packet) override;
  void onRadioProfileCopyQueued(Packet* packet, const Packet* original, uint8_t priority) override;
  void onSendFail(Packet* packet) override;
  bool allowPacketTransmit(const Packet* packet) const override;
  bool usePassiveChannelCheck(const Packet* packet) const override;
  bool getNextRetryWakeDelay(uint32_t& delay_millis) const;
  bool hasRetryWorkDue() const {
    uint32_t delay_millis;
    return getNextRetryWakeDelay(delay_millis) && delay_millis == 0;
  }

  virtual uint32_t getCADFailRetryDelay() const override;

  /**
   * \brief  Decide what to do with received packet, ie. discard, forward, or hold
   */
  DispatcherAction routeRecvPacket(Packet* packet);

  /**
   * \brief    Called _before_ the packet is dispatched to the on..Recv() methods.
   * \returns  true, if given packet should NOT be processed.
   */
  virtual bool filterRecvFloodPacket(Packet* packet) { return false; }

  /**
   * \brief  Check whether this packet should be forwarded (re-transmitted) or not.
   *     Is sub-classes responsibility to make sure given packet is only transmitted ONCE (by this node)
   */
  virtual bool allowPacketForward(const Packet* packet);

  // A role can retain a blocked flood as a forwarding-only candidate for a
  // different radio, without repeating local delivery of the seen packet.
#if !defined(COMPANION_RADIO_FULL) && !MESH_ROLE_COMPANION && MESH_ENABLE_FLOOD_PROFILE_POLICY
  virtual bool deferredFloodCandidate(const Packet*, uint8_t, bool) { return false; }
  void onForwardPacketQueued(Packet* packet, uint8_t ingress) override {
    deferredFloodCandidate(packet, ingress, true);
  }
#endif

  // Forwarding roles own the RAM; companions need no advert-limiter table.
  virtual FloodAdvertLimiter* getFloodAdvertLimiter() { return nullptr; }

  /**
   * \returns  number of milliseconds delay to apply to retransmitting the given packet.
   */
  virtual uint32_t getRetransmitDelay(const Packet* packet);

  /**
   * \returns  TempRadio OTA relay delay. Primary transfer packets use the role's configured flood delay;
   *           discovery uses its adaptive request-pressure window.
   */
  virtual uint32_t getOtaRetransmitDelay(const Packet* packet);

  // Private TempRadio traffic has one intended path, so do not pay the public-flood receive holdoff. Keep
  // CAD enabled, but retry it at radio-time scale instead of the ordinary 200 ms control-traffic cadence.
  int calcRxDelayForPacket(const Packet* packet, float score, uint32_t air_time) override;

  /**
   * \returns  number of milliseconds delay to apply to retransmitting the given packet, for DIRECT mode.
   */
  virtual uint32_t getDirectRetransmitDelay(const Packet* packet);

  /**
   * \brief  Decide whether a DIRECT packet should retry if the next hop echo is not overheard.
   *         Sub-classes can use recent repeater or other link-quality data to opt in selectively.
   */
  virtual bool allowDirectRetry(const Packet* packet, const uint8_t* next_hop_hash, uint8_t next_hop_hash_len) const;

  /**
   * \brief  Allow subclasses to rewrite a non-TRACE DIRECT packet path when this node can safely skip ahead.
   */
  virtual bool maybeShortCircuitDirect(Packet* packet) { return false; }

  /**
   * \returns  milliseconds to wait for the next-hop echo before queueing a retry of the DIRECT packet.
   */
  virtual uint32_t getDirectRetryEchoDelay(const Packet* packet) const;

  /**
   * \returns  packet-airtime multiplier used by the direct-retry echo window.
   */
  uint8_t getDirectRetryPacketAirtimeFactor(const Packet* packet) const;

  /**
   * \returns  packet-airtime add-on used by the direct-retry echo window.
   */
  uint32_t getDirectRetryPacketAirtimeDelay(const Packet* packet) const;

  /**
   * \returns  maximum number of retry transmissions after the initial direct TX.
   */
  virtual uint8_t getDirectRetryMaxAttempts(const Packet* packet) const;

  /**
   * \returns  delay before a specific retry attempt, where attempt_idx=0 is the first retry.
   */
  virtual uint32_t getDirectRetryAttemptDelay(const Packet* packet, uint8_t attempt_idx);

  /**
   * \brief  Cancel queued or future direct/flood retries for a packet payload hash.
   *         The original transmission and any retry already in progress are allowed to finish.
   * \returns true if at least one active retry sequence was cancelled.
   */
  bool cancelActiveRetries(const uint8_t retry_key[MAX_HASH_SIZE]);
  // Cancel one locally identified message delivery across both radio profiles.
  // This does not rely on the retained text or a short destination path hash.
  bool cancelActiveMessageRetries(const uint8_t message_key[MAX_HASH_SIZE],
                                  uint32_t message_timestamp);

  /**
   * \brief  After a replacement packet is queued, retire the prior retry
   *         sequence and ensure the queued packet owns the retry slot.
   */
  void replaceActiveRetries(const Packet* replacement_packet,
                            const uint8_t retry_key[MAX_HASH_SIZE]);

  /**
   * \brief  Mark a successfully queued text message as the current retry owner.
   *         Older retries with the same caller-defined message key and a
   *         different timestamp are retired across both direct and flood routes.
   */
  void replaceActiveMessageRetries(
      const Packet* replacement_packet,
      const uint8_t message_key[MAX_HASH_SIZE], uint32_t message_timestamp);

  // Cancel every queued/future retry of one route type. A packet already on
  // air is allowed to finish, but no later retry is armed from it.
  void cancelAllDirectRetries();
  void cancelAllFloodRetries();

  /**
   * \returns true while a direct or flood retry sequence owns this packet payload hash.
   */
  bool hasActiveRetries(const uint8_t retry_key[MAX_HASH_SIZE]) const;

  /**
   * \brief  Decide whether a FLOOD packet should retry when no downstream echo is overheard.
   */
  virtual bool allowFloodRetry(const Packet* packet) const;

  /**
   * \brief  Reserve any role-specific state after a free flood retry slot is found.
   * \returns false if role-specific state could not be reserved.
   */
  virtual bool prepareFloodRetry(const Packet* packet) const {
    (void)packet;
    return true;
  }

  /**
   * \returns true only for a zero-hop advert carrying this node's public key.
   */
  bool isSelfOriginAdvert(const Packet* packet) const;

  /**
   * \brief  Return true when this FLOOD packet already carries an application-defined target prefix.
   */
  virtual bool hasFloodRetryTargetPrefix(const Packet* packet) const;

  /**
   * \returns  maximum flood path hash count eligible for retry, or FLOOD_RETRY_PATH_GATE_DISABLED.
   */
  virtual uint8_t getFloodRetryMaxPathLength(const Packet* packet) const;

  /**
   * \returns  the stricter of the general flood retry gate and the group-data-specific gate.
   */
  static uint8_t applyGroupDataFloodRetryPathGate(const Packet* packet,
                                                  uint8_t general_gate,
                                                  uint8_t group_data_gate);

  /**
   * \returns  the shared payload/path cap applied after a role chooses its flood retry count.
   */
  static uint8_t applyFloodRetryAttemptPolicy(const Packet* packet,
                                               uint8_t role_max_attempts);

  /**
   * \returns  maximum number of FLOOD retry transmissions after the initial TX.
   */
  virtual uint8_t getFloodRetryMaxAttempts(const Packet* packet) const;

  /**
   * \brief  Return true when a received FLOOD echo is enough to cancel a pending retry.
   */
  virtual bool isFloodRetryEchoTarget(const Packet* packet, uint8_t progress_marker) const;

  /**
   * \returns  delay before a specific flood retry attempt, where attempt_idx=0 is the first retry.
   */
  virtual uint32_t getFloodRetryAttemptDelay(const Packet* packet, uint8_t attempt_idx);

  /**
   * \brief  Optional hook for logging flood-retry lifecycle events.
   *         packet is null when the retained packet has already been released.
   */
  virtual void onFloodRetryEvent(const char* event, const Packet* packet, uint32_t delay_millis, uint8_t retry_attempt) { }

  /**
   * \brief  Called exactly once whenever an active flood-retry slot is released.
   */
  virtual void onFloodRetrySlotReleased(const uint8_t* retry_key, uint8_t radio_profile) { }
  // Resolve local TX routing while the complete peer identity is available.
  // Packet destination hashes are too short to identify a contact safely.
  virtual uint8_t getContactTxRadio(const Identity& peer) const { return RADIO_TX_AUTO; }

  /**
   * \returns  number of extra (Direct) ACK transmissions wanted.
   */
  virtual uint8_t getExtraAckTransmitCount() const;

  /**
   * \brief  Optional hook for logging direct-retry lifecycle events.
   */
  virtual void onDirectRetryEvent(const char* event, const Packet* packet, uint32_t delay_millis, uint8_t retry_attempt,
                                  const uint8_t* target_hash = NULL, uint8_t target_hash_len = 0,
                                  int16_t payload_type = -1) { }

  /**
   * \brief  Optional hook for link-quality feedback when all direct-retry attempts fail.
   */
  virtual void onDirectRetryFailed(const uint8_t* next_hop_hash, uint8_t next_hop_hash_len) { }

  /**
   * \brief  Optional hook for link-quality feedback when a direct-retry echo is heard.
   */
  virtual void onDirectRetrySucceeded(const uint8_t* next_hop_hash, uint8_t next_hop_hash_len, int8_t snr_x4) { }

  /**
   * \returns  Coding rate to use for a retry attempt, starting from the current/adaptive CR.
   */
  static uint8_t getDirectRetryCodingRateForAttempt(uint8_t start_cr, uint8_t retry_attempt);

  /**
   * \brief  Apply the direct-retry CR ladder to hop-zero flood retries, starting
   *         from the active radio CR. Forwarded floods keep the active CR.
   */
  void configureFloodRetryPacket(Packet* retry, const Packet* original, uint8_t retry_attempt);

  /**
   * \brief  Optional hook to set local-only transmit options on a retry packet before it is queued.
   */
  virtual void configureDirectRetryPacket(Packet* retry, const Packet* original, uint8_t retry_attempt);

  /**
   * \brief  Perform search of local DB of peers/contacts.
   * \returns  Number of peers with matching hash
   */
  virtual int searchPeersByHash(const uint8_t* hash);

  /**
   * \brief  lookup the ECDH shared-secret between this node and peer by idx (calculate if necessary)
   * \param  dest_secret  destination array to copy the secret (must be PUB_KEY_SIZE bytes)
   * \param  peer_idx  index of peer, [0..n) where n is what searchPeersByHash() returned
   */
  virtual void getPeerSharedSecret(uint8_t* dest_secret, int peer_idx) { }

  /**
   * \brief  A (now decrypted) data packet has been received (by a known peer).
   *         NOTE: these can be received multiple times (per sender/msg-id), via different routes
   * \param  type  one of: PAYLOAD_TYPE_TXT_MSG, PAYLOAD_TYPE_REQ, PAYLOAD_TYPE_RESPONSE
   * \param  sender_idx  index of peer, [0..n) where n is what searchPeersByHash() returned
   * \param  secret   the pre-calculated shared-secret (handy for sending response packet)
   * \param  data   decrypted data from payload
  */
  virtual void onPeerDataRecv(Packet* packet, uint8_t type, int sender_idx, const uint8_t* secret, uint8_t* data, size_t len) { }

  /**
   * \brief  A TRACE packet has been received. (and has reached the end of its given path)
   *         NOTE: this may have been initiated by another node.
   * \param  tag         a random (unique-ish) tag set by initiator
   * \param  auth_code   a code to authenticate the packet
   * \param  flags       zero for now
   * \param  path_snrs   single byte SNR*4 for each hop in the path
   * \param  path_hashes hashes of each repeater in the path
   * \param  path_len    length of the path_snrs[] and path_hashes[] arrays
  */
  virtual void onTraceRecv(Packet* packet, uint32_t tag, uint32_t auth_code, uint8_t flags, const uint8_t* path_snrs, const uint8_t* path_hashes, uint8_t path_len) { }

  /**
   * \brief  A path TO peer (sender_idx) has been received. (also with optional 'extra' data encoded)
   *         NOTE: these can be received multiple times (per sender), via different routes
   * \param  sender_idx  index of peer, [0..n) where n is what searchPeersByHash() returned
   * \param  secret   the pre-calculated shared-secret (handy for sending response packet)
   * \returns   true, if path was accepted and that reciprocal path should be sent
  */
  virtual bool onPeerPathRecv(Packet* packet, int sender_idx, const uint8_t* secret, uint8_t* path, uint8_t path_len, uint8_t extra_type, uint8_t* extra, uint8_t extra_len) { return false; }

  /**
   * \brief  A new incoming Advertisement has been received.
   *         NOTE: these can be received multiple times (per id/timestamp), via different routes
  */
  virtual void onAdvertRecv(Packet* packet, const Identity& id, uint32_t timestamp, const uint8_t* app_data, size_t app_data_len) { }

  /**
   * \brief  A (now decrypted) data packet has been received.
   *         NOTE: these can be received multiple times (per sender/contents), via different routes
   * \param  secret  ECDH shared secret
   * \param  sender  public key provided by sender
  */
  virtual void onAnonDataRecv(Packet* packet, const uint8_t* secret, const Identity& sender, uint8_t* data, size_t len) { }

  // Called only for a locally addressed, MAC-verified anonymous request.
  // A role can leave this copy undelivered for a later eligible radio profile.
  virtual bool deferLocalAnonRequest(const Packet& packet, const uint8_t* data, size_t len) { return false; }

  // Gives an application a chance to retain addressed text from a verified
  // sender that is not yet in the persistent peer table.
  virtual bool onAddressedTextPacket(Packet* packet, uint8_t src_hash,
                                     const uint8_t* mac_and_data, size_t len) { return false; }

  // Called for addressed direct text already seen. A role may repeat a
  // previously authorized ACK without running the message handler again.
  virtual void onDuplicateDirectText(const Packet& packet) { }

  /**
   * \brief  A path TO 'sender' has been received. (also with optional 'extra' data encoded)
   *         NOTE: these can be received multiple times (per sender), via different routes
  */
  virtual void onPathRecv(Packet* packet, Identity& sender, uint8_t* path, uint8_t path_len, uint8_t extra_type, uint8_t* extra, uint8_t extra_len) { }

  /**
   * \brief  A control packet has been received.
  */
  virtual void onControlDataRecv(Packet* packet) { }

  /**
   * \brief  A packet with PAYLOAD_TYPE_RAW_CUSTOM has been received.
  */
  virtual void onRawDataRecv(Packet* packet) { }

  /** True only while the role has actually switched into a temporary-radio window. */
  virtual bool isTempRadioActive() const { return false; }

#if defined(ENABLE_OTA)
  /**
   * \brief  An OTA-over-LoRa packet (PAYLOAD_TYPE_OTA) has been received. Subclasses forward the
   *         payload bytes to their OtaManager. See docs/ota_protocol.md.
   */
  virtual void onOtaRecv(Packet* packet) { }

  /** \returns  max OTA flood reach in hops - accept up to N, relay while < N (0=direct). `ota config hops`. */
  virtual uint8_t getOtaHopLimit() const;

  // OTA mesh-integration is centralized in Mesh::begin()/loop()/dispatch, so every role (repeater,
  // companion, room, sensor, ...) gets fetch/serve/apply without per-example wiring.
  static bool otaSendAdapter(void* ctx, const uint8_t* msg, uint16_t len, bool flood);
#if MESH_ENABLE_OTA_KISS_DIRECT
  bool allowDirectOtaTransmit(uint8_t profile, uint32_t generation) const override;
  uint32_t directOtaEpoch() const override;
  bool onDirectOtaRadioFrame(const uint8_t* bytes, size_t length, uint8_t profile,
                            uint32_t generation) override;
  void onDirectOtaRadioSendComplete(const uint8_t* bytes, size_t length, uint8_t profile,
                                    uint32_t generation, bool success) override;
#endif
  void syncOtaTiming(ota::OtaManager& manager);
  unsigned long _next_ota_tick = 0;
  ota::LongTimer _ota_announce_timer;     // supports long scaled intervals across millis rollovers
  float _ota_timer_speed = ota::OTA_SPEED_DEFAULT;
  uint8_t       _ota_announce_count = 0;  // adverts sent so far (boot burst before settling to daily)
  bool          _ota_resumed = false;     // one-shot: resumed an interrupted fetch staged in flash on boot
  bool          _ota_autoinstall_tried = false;  // attempted auto-install for the current COMPLETE fetch
  bool          _ota_temp_was_active = false;    // detects entry into a temporary-radio window
#endif
  float getOtaSpeedFactor() const override;
  float getOtaPacketSpeedFactor() const override;
  float getOtaPacketSpeedFactor(uint8_t profile, uint32_t generation) const override;
  uint32_t getOtaPacketAirtime() const;

  /**
   * \brief  Perform search of local DB of matching GroupChannels.
   * \param  channels  OUT - store matching channels in this array, up to max_matches
   * \returns  Number of channels with matching hash
   */
  virtual int searchChannelsByHash(const uint8_t* hash, GroupChannel channels[], int max_matches);

  // Use captured RX origin: queued packets can outlive a transceiver retune.
  virtual int searchChannelsForPacket(const Packet* packet, const uint8_t* hash,
                                     GroupChannel channels[], int max_matches) {
    return searchChannelsByHash(hash, channels, max_matches);
  }
  // Known wrong-profile traffic must not poison global receive deduplication.
  virtual bool allowGroupPacketOnRadio(Packet* packet) {
#if MESH_ENABLE_FHSS
    // Only roles with explicit sync-channel subscriptions admit these groups.
    return packet->tx_radio != RADIO_TX_FHSS_SYNC;
#else
    (void)packet;
    return true;
#endif
  }

  /**
   * \brief  A structurally valid encrypted group packet has been observed.
   *         Called once for each unseen packet before local channel matching and
   *         independently of whether the packet will be forwarded.
   */
  virtual void onGroupPacketRecv(Packet* packet) { }

  /**
   * \brief  An encrypted group data packet has been received.
   *         NOTE: the same payload can be received multiple times, via different routes
   * \param  type  one of: PAYLOAD_TYPE_GRP_TXT, PAYLOAD_TYPE_GRP_DATA
   * \param  channel  the matching GroupChannel
  */
  virtual void onGroupDataRecv(Packet* packet, uint8_t type, const GroupChannel& channel, uint8_t* data, size_t len) { }

  /**
   * \brief  A simple ACK packet has been received.
   *         NOTE: same ACK can be received multiple times, via different routes
  */
  virtual void onAckRecv(Packet* packet, uint32_t ack_crc) { }

  Mesh(Radio& radio, MillisecondClock& ms, RNG& rng, RTCClock& rtc, PacketManager& mgr, MeshTables& tables)
    : Dispatcher(radio, ms, mgr), _rng(&rng), _rtc(&rtc), _tables(&tables)
  {
  }

  MeshTables* getTables() const { return _tables; }

public:
  void begin(bool cold_boot = wasColdBoot());
  void loop();

#if MESH_ENABLE_TX_BEACONS
  bool validateTextBeacon(const BeaconSlot& slot) const;
  bool queueTextBeacon(const BeaconSlot& slot, const char* node_name,
                       uint32_t mt_from, uint32_t mt_id);
  uint32_t beaconNodeId() const;
#endif

  LocalIdentity self_id;

  RNG* getRNG() const { return _rng; }
  RTCClock* getRTCClock() const { return _rtc; }
#if MESH_ENABLE_FHSS
  // Only infrastructure with a confirmed time source gets early replies.
  virtual FrequencyHopping::Clock hoppingClock() const { return FrequencyHopping::Clock::Local; }
#endif
  bool isAnyTempRadioActive() const {
    return isTempRadioActive() || (_radio->profiles() && _radio->profiles()->secondary_temporary);
  }
  bool isPacketOnTempRadio(const Packet* packet) const {
    const auto* p = _radio->profiles();
    if (!p || !packet) return isTempRadioActive();
    return packet->radio_profile == 1 ? p->secondary_temporary : p->primary_temporary;
  }

  Packet* createAdvert(const LocalIdentity& id, const uint8_t* app_data=NULL, size_t app_data_len=0);
  Packet* createDatagram(uint8_t type, const Identity& dest, const uint8_t* secret, const uint8_t* data, size_t len);
  Packet* createAnonDatagram(uint8_t type, const LocalIdentity& sender, const Identity& dest, const uint8_t* secret, const uint8_t* data, size_t data_len);
  Packet* createGroupDatagram(uint8_t type, const GroupChannel& channel, const uint8_t* data, size_t data_len);
  Packet* createAck(const uint8_t* ack_hash, uint8_t ack_len);
  Packet* createAck(uint32_t ack_crc);
  Packet* createMultiAck(const uint8_t* ack_hash, uint8_t ack_len, uint8_t remaining);
  Packet* createMultiAck(uint32_t ack_crc, uint8_t remaining);
  Packet* createPathReturn(const uint8_t* dest_hash, const uint8_t* secret, const uint8_t* path, uint8_t path_len, uint8_t extra_type, const uint8_t*extra, size_t extra_len);
  Packet* createPathReturn(const Identity& dest, const uint8_t* secret, const uint8_t* path, uint8_t path_len, uint8_t extra_type, const uint8_t*extra, size_t extra_len);
  Packet* createRawData(const uint8_t* data, size_t len);
  // Background management traffic, without direct/flood automatic retries.
  // Takes ownership on success AND failure, like sendDirect/sendFlood.
  bool sendManagementData(Packet* packet, bool flood, const uint8_t* path,
                          uint8_t path_len, uint8_t flood_hash_size = 1,
                          const uint8_t* scope_key = nullptr);

#if defined(ENABLE_OTA)
  // Build a PAYLOAD_TYPE_OTA packet from raw OTA message bytes (route set by sendOtaFlood).
  Packet* createOtaPacket(const uint8_t* data, size_t len);
  // The flood-shaped header is only the bounded multi-hop/dedup envelope inside TempRadio. Active transfer
  // packets are primary and do not use generic flood retries or public-network relay backoff.
  bool sendOtaFlood(Packet* packet, uint32_t delay_millis = 0);
#endif
  Packet* createTrace(uint32_t tag, uint32_t auth_code, uint8_t flags = 0);
  Packet* createControlData(const uint8_t* data, size_t len);

  /**
   * \brief  send a locally-generated Packet with flood routing
  */
  bool sendFlood(Packet* packet, uint32_t delay_millis=0, uint8_t path_hash_size=1);

  /**
   * \brief  send a locally-generated Packet with flood routing
   * \param transport_codes   array of 2 codes to attach to packet
  */
  bool sendFlood(Packet* packet, uint16_t* transport_codes, uint32_t delay_millis=0, uint8_t path_hash_size=1);

  /**
   * \brief  send a locally-generated Packet with Direct routing
  */
  bool sendDirect(Packet* packet, const uint8_t* path, uint8_t path_len, uint32_t delay_millis=0);

  /**
   * \brief  send a locally-generated Packet to just neighbor nodes (zero hops)
  */
  void sendZeroHop(Packet* packet, uint32_t delay_millis=0);

  /**
   * \brief  send a locally-generated Packet to just neighbor nodes (zero hops), with specific transport codes
   * \param transport_codes   array of 2 codes to attach to packet
  */
  void sendZeroHop(Packet* packet, uint16_t* transport_codes, uint32_t delay_millis=0);

};

}
