#include "Mesh.h"
#include <helpers/AdvertDataLayout.h>
#include <helpers/AdvertSignature.h>
#include <helpers/AdvertVerificationTask.h>
#include <helpers/ManagementReport.h>
#include <SHA256.h>
#ifdef ESP_PLATFORM
#include <helpers/esp32/ManagementPassword.h>
#endif
#include "helpers/ota/OtaFormat.h"   // request types used by TempRadio relay-pressure tracking
//#include <Arduino.h>
#if defined(ENABLE_OTA)
#include "helpers/ota/OtaContext.h"   // OTA mesh-integration is centralized here so every role gets it
#include "helpers/ota/OtaSpeedConfig.h"
#include "helpers/ota/OtaProtocol.h"  // decode_adv -> the `ota neighbors` discovery table
#if defined(OTA_BOOTLOADER_MIGRATION)
#include "helpers/ota/BootloaderMigration.h"
#endif
#if MESH_ENABLE_OTA_KISS_DIRECT
#include "helpers/ota/OtaDirectWire.h"
#endif
#if !defined(OTA_SEEDER_ONLY)
#include "helpers/ota/OtaSelf.h"      // ota_self_firmware -> auto-advertise our own image
#endif
#if defined(ESP32_PLATFORM) && (defined(WIFI_OTA_SEEDER) || defined(WIFI_SSID))
#include "helpers/esp32/WiFiOtaSeeder.h"
#endif
#ifndef OTA_ANNOUNCE_BOOT_MS
#define OTA_ANNOUNCE_BOOT_MS      8000UL      // first self-advert ~8 s after boot (settled, but quick to discover)
#endif
#ifndef OTA_ANNOUNCE_BURST
#define OTA_ANNOUNCE_BURST        4           // a few closely-spaced boot adverts so co-booting peers catch one
#endif
#ifndef OTA_ANNOUNCE_BURST_MS
#define OTA_ANNOUNCE_BURST_MS     20000UL     // spacing during the boot burst (~1 min total), then ...
#endif
// ... then re-announce at a FIXED cadence so a long-running node stays discoverable (a fresh `ota ls`
// neighbour eventually sees it, not at boot only). The cadence is OtaManager::advert_mins() minutes (default
// 24h, runtime-tunable via `ota config advert` + persisted; 0 = disabled = boot burst only). The beacon is
// tiny + lowest-priority + duty-gated, so even a frequent cadence is cheap.
#ifndef OTA_ANNOUNCE_DISABLED_POLL_MS
#define OTA_ANNOUNCE_DISABLED_POLL_MS  600000UL  // when periodic advert is off, re-check config every 10 min
#endif
#endif

namespace mesh {

static const uint8_t DIRECT_RETRY_MAX_ATTEMPTS_DEFAULT = 15;
static const uint8_t DIRECT_RETRY_MAX_ATTEMPTS_HARD_MAX = 21;
static const uint8_t FLOOD_RETRY_MAX_ATTEMPTS_DEFAULT = 15;
static const uint8_t FLOOD_RETRY_MAX_ATTEMPTS_HARD_MAX = 15;
static const uint8_t FLOOD_RETRY_MAX_PATH_DEFAULT = 1;
static const uint32_t ORIGIN_ADVERT_RETRY_EXTRA_DELAY_MS = 60UL * 1000UL;
static const uint32_t RECENT_ADVERT_MAX_AGE_SECONDS = 6UL * 60UL * 60UL;
static const uint32_t FORWARDED_ADVERT_ECHO_WATCH_MS = 5UL * 60UL * 1000UL;
static const uint32_t OTA_RETRY_OBSERVE_MIN_MS = 750UL;
static const uint32_t OTA_RETRY_OBSERVE_MAX_MS = 30000UL;
static const uint32_t OTA_RETRY_ESCALATE_MS = 6000UL;
static const uint32_t OTA_RELAY_DECAY_MS = 30000UL;

static bool hasValidEncryptedPayloadLength(uint16_t payload_len, uint16_t clear_prefix_len) {
  const uint16_t overhead = clear_prefix_len + CIPHER_MAC_SIZE;
  if (payload_len < overhead + CIPHER_BLOCK_SIZE) return false;
  return ((payload_len - overhead) % CIPHER_BLOCK_SIZE) == 0;
}

#if MESH_ENABLE_FLOOD_RETURN_FILTER
static bool eligibleFloodReturn(const Packet* p) {
  if (!p || !p->isRouteFlood() || p->getPayloadVer() != PAYLOAD_VER_1 ||
      p->radio_profile > 1 || p->path_len > UINT8_MAX || !Packet::isValidPathLen(p->path_len) ||
      p->payload_len > sizeof(p->payload)) return false;
  switch (p->getPayloadType()) {
    case PAYLOAD_TYPE_REQ:
    case PAYLOAD_TYPE_RESPONSE:
    case PAYLOAD_TYPE_TXT_MSG:
    case PAYLOAD_TYPE_PATH:
      return hasValidEncryptedPayloadLength(p->payload_len, 2);
    case PAYLOAD_TYPE_ANON_REQ:
      return hasValidEncryptedPayloadLength(p->payload_len, 1 + PUB_KEY_SIZE);
    case PAYLOAD_TYPE_GRP_DATA:
      if (management::validPage(p->payload, p->payload_len, true)) return false;
      // fall through
    case PAYLOAD_TYPE_GRP_TXT:
      return hasValidEncryptedPayloadLength(p->payload_len, 1);
    default:
      return false;
  }
}

static void floodReturnPrefix(const Packet* p, uint8_t (&prefix)[6]) {
  // Include version, route, type, length and original scope. Keep the MAC in
  // the fingerprint and check the mutable relay path separately.
  uint8_t metadata[2 + sizeof(p->transport_codes)] = {p->header, uint8_t(p->payload_len)};
  if (p->hasTransportCodes()) memcpy(metadata + 2, p->transport_codes, sizeof(p->transport_codes));
  Utils::sha256(prefix, sizeof(prefix), metadata, p->hasTransportCodes() ? sizeof(metadata) : 2,
                p->payload, p->payload_len - 2);
}

static bool isFloodGroup(const Packet* p) {
  return p->getPayloadType() == PAYLOAD_TYPE_GRP_TXT || p->getPayloadType() == PAYLOAD_TYPE_GRP_DATA;
}

bool Mesh::verifyFloodReturnChannel(const Packet* p) {
  // 0x11 is the first byte of SHA256 of the 16-byte Public channel key.
  const uint8_t* data = p->payload + PATH_HASH_SIZE;
  const int len = p->payload_len - PATH_HASH_SIZE;
  if (p->payload[0] == 0x11 && Utils::verifyMAC(FLOOD_PUBLIC_CHANNEL_SECRET, data, len)) return true;
  GroupChannel channels[4];
  const int count = searchChannelsForPacket(p, p->payload, channels, 4);
  for (int i = 0; i < count; ++i) {
    if (Utils::verifyMAC(channels[i].secret, data, len)) return true;
  }
  return false;
}

void Mesh::onFloodTransmitted(const Packet* p) {
  if (!eligibleFloodReturn(p) || !p->forwarded || !p->getPathHashCount()) return;
  const uint8_t profile = p->radio_profile;
  if (_flood_return_generation[profile] != p->radio_generation) {
    for (auto& row : _flood_returns) {
      if (row.profile == profile) row.path_len = 0;
    }
    _flood_return_generation[profile] = p->radio_generation;
  }
  const uint32_t now = _ms->getMillis();
  uint8_t prefix[6];
  floodReturnPrefix(p, prefix);
  const uint8_t* tail = p->payload + p->payload_len - 2;
  for (const auto& row : _flood_returns) {
    if (row.path_len && row.profile == profile && now - row.sent_at < FLOOD_RETURN_MS &&
        !memcmp(row.prefix, prefix, sizeof(prefix)) && !memcmp(row.tail, tail, 2)) {
      return;  // A retry must not refresh or displace a record.
    }
  }
  auto& row = _flood_returns[_next_flood_return];
  _next_flood_return = (_next_flood_return + 1) % FLOOD_RETURN_SLOTS;
  row.sent_at = now;
  row.type = p->getPayloadType();
  row.profile = profile;
  row.path_len = p->path_len;
  memcpy(row.prefix, prefix, sizeof(prefix));
  memcpy(row.tail, tail, sizeof(row.tail));
  Utils::sha256(row.path_hash, sizeof(row.path_hash), p->path, p->getPathByteLen());
  row.verified = isFloodGroup(p) && verifyFloodReturnChannel(p);
}

bool Mesh::shouldSuppressFloodReturn(const Packet* p) {
  if (!eligibleFloodReturn(p) || _flood_return_generation[p->radio_profile] != p->radio_generation)
    return false;
  const uint32_t now = _ms->getMillis();
  bool have_prefix = false;
  uint8_t prefix[6];
  // Check all variants. Exact matches take precedence so normal retry/echo
  // processing stays intact even after forwarding more than one variant.
  bool suspect = false;
  for (auto& row : _flood_returns) {
    if (!row.path_len) continue;
    if (now - row.sent_at >= FLOOD_RETURN_MS) {
      row.path_len = 0;
      continue;
    }
    if (row.profile != p->radio_profile || row.type != p->getPayloadType()) continue;
    if (!have_prefix) {
      floodReturnPrefix(p, prefix);
      have_prefix = true;
    }
    if (memcmp(row.prefix, prefix, sizeof(prefix))) continue;
    if (!memcmp(row.tail, p->payload + p->payload_len - 2, sizeof(row.tail))) return false;
    if (row.verified) suspect = true;
    if (!suspect && (p->path_len >> 6) == (row.path_len >> 6) &&
        p->getPathHashCount() > (row.path_len & 63)) {
      uint8_t digest[sizeof(row.path_hash)];
      Utils::sha256(digest, sizeof(digest), p->path, (row.path_len & 63) * p->getPathHashSize());
      suspect = !memcmp(row.path_hash, digest, sizeof(digest));
    }
  }
  if (!suspect) return false;
  // A damaged copy might arrive first. Protect valid later messages even on
  // a matching return path, including messages addressed to this node.
  if (isFloodGroup(p) ? verifyFloodReturnChannel(p) : hasValidPersonalMAC(p)) return false;
  return true;
}
#endif

static bool verifyAdvertSignature(const Packet* packet, const Identity& identity, Radio* radio = nullptr) {
  uint8_t message[AdvertSignature::kMaxMessageLen];
  const uint8_t* signature;
  const int message_len = AdvertSignature::buildMessage(
      packet->payload, packet->payload_len, message, &signature);
  if (message_len < 0) return false;
#if defined(ESP32_PLATFORM) || defined(NRF52_PLATFORM)
  if (radio) return verifyAdvertWhileScanning(*radio, identity, signature, message, message_len);
#else
  (void)radio;
#endif
  return identity.verify(signature, message, message_len);
}

bool Mesh::isTelemetryHistoryPayload(const Packet* packet) {
  const uint8_t* data = packet->payload;
  const uint16_t length = packet->payload_len;
  if ((uint16_t)(length - 20U) > MAX_PACKET_PAYLOAD - 20U
      || data[2] != 'B' || data[3] != '1'
      || (data[16] | data[17]) == 0 || data[18] == 0) return false;

  // Recognize complete B1 history envelopes, not arbitrary custom traffic
  // which happens to begin with a telemetry tag.
  const uint16_t count = data[18];
  if (data[0] == 'T' && (data[1] == 'T' || data[1] == 'V')) {
    // The payload-size bound also caps these one-byte samples at 165.
    return length == 19U + count;
  }
  if (data[0] == 'I' && data[1] == 'V') {
    const uint16_t samples = data[19];
    return samples != 0 && samples <= 64
        && length == 20U + (samples * 15U + 7U) / 8U;
  }
  return data[0] == 'N' && (uint8_t)(data[1] - '1') <= 1
      && length == 19U + (count * 5U + 7U) / 8U;
}

static uint8_t decodeTraceHashSize(uint8_t flags, uint8_t route_bytes) {
  uint8_t code = flags & 0x03;
  uint8_t size_pow2 = (uint8_t)(1U << code);   // legacy TRACE interpretation
  uint8_t size_linear = (uint8_t)(code + 1U);  // packed-size interpretation (1..4)

  bool pow2_ok = size_pow2 > 0 && (route_bytes % size_pow2) == 0;
  bool linear_ok = size_linear > 0 && (route_bytes % size_linear) == 0;

  if (pow2_ok && !linear_ok) {
    return size_pow2;
  }
  if (linear_ok && !pow2_ok) {
    return size_linear;
  }
  if (pow2_ok) {
    return size_pow2;
  }
  return size_linear;
}

static bool getTraceLayout(const Packet* packet, uint8_t& hash_size, uint8_t& route_hops) {
  if (packet == NULL || packet->payload_len < 9
      || packet->payload_len > sizeof(packet->payload)) return false;

  const uint8_t route_bytes = packet->payload_len - 9;
  hash_size = decodeTraceHashSize(packet->payload[8], route_bytes);
  if (hash_size == 0 || route_bytes % hash_size != 0) return false;

  route_hops = route_bytes / hash_size;
  // TRACE uses a plain SNR count, not the packed hash-size/count encoding.
  // Every route must be able to append its last SNR without setting size bits.
  return route_hops <= 63 && route_hops <= sizeof(packet->path)
      && packet->path_len <= route_hops;
}

static void calculateTracePrefixKey(const Packet* packet, uint8_t prefix_len, uint8_t* key) {
  Utils::sha256(key, MAX_HASH_SIZE, &prefix_len, sizeof(prefix_len), packet->path, prefix_len);
}

static uint8_t getTraceRemainingHops(const Packet* packet) {
  uint8_t hash_size, route_hops;
  if (!getTraceLayout(packet, hash_size, route_hops)) return 0;
  return route_hops - packet->path_len;
}

static uint8_t getTraceDirectPriority(const Packet* packet) {
  uint8_t remaining_hops = getTraceRemainingHops(packet);
  if (remaining_hops == 0) {
    return 5;
  }
  if (remaining_hops <= 4) {
    return 1;
  }
  if (remaining_hops <= 8) {
    return 2;
  }
  if (remaining_hops <= 12) {
    return 3;
  }
  return 5;
}

uint8_t Mesh::getDirectRetryCodingRateForAttempt(uint8_t start_cr, uint8_t retry_attempt) {
  if (start_cr < 4 || start_cr > 8) {
    return start_cr;
  }

  if (retry_attempt < 1) {
    retry_attempt = 1;
  }

  if (start_cr >= 8) {
    return 8;
  }
  if (start_cr >= 7) {
    return retry_attempt <= 2 ? 7 : 8;
  }
  if (start_cr <= 4) {
    if (retry_attempt == 1) return 4;
    if (retry_attempt == 2) return 5;
    if (retry_attempt <= 4) return 7;
    return 8;
  }

  if (retry_attempt == 1) return start_cr;
  if (retry_attempt <= 3) return 7;
  return 8;
}

void Mesh::configureDirectRetryPacket(Packet* retry, const Packet* original, uint8_t retry_attempt) {
  (void)original;
  if (retry == NULL) {
    return;
  }

  uint8_t default_cr = getDefaultTxCodingRate();
  if (original && _radio->profiles()) default_cr = _radio->profiles()->params(original->radio_profile).cr;
  if (default_cr < 4 || default_cr > 8) {
    return;
  }

  retry->tx_cr = getDirectRetryCodingRateForAttempt(default_cr, retry_attempt);
}

void Mesh::configureFloodRetryPacket(Packet* retry, const Packet* original, uint8_t retry_attempt) {
  if (retry == NULL) return;

  // Always start from the active radio setting, not the previous retry's
  // override. Only the originating sender has no hops recorded yet; bridge
  // path adjustments must not make a forwarded packet eligible for this.
  const uint8_t default_cr = original && _radio->profiles()
      ? _radio->profiles()->params(original->radio_profile).cr : getDefaultTxCodingRate();
  retry->tx_cr = original != NULL && original->isRouteFlood()
      && original->getPathHashCount() == 0
      ? getDirectRetryCodingRateForAttempt(default_cr, retry_attempt)
      : default_cr;
}

static bool isPrimaryOtaTraffic(const uint8_t* msg, uint16_t len) {
  return msg && len && ota::ota_is_transfer_message(msg[0]);
}

static uint8_t otaTrafficPriority(const uint8_t* msg, uint16_t len) {
  return isPrimaryOtaTraffic(msg, len) ? OTA_TRANSFER_TX_PRIORITY : OTA_TX_PRIORITY;
}

static bool isPacedOtaResponse(const uint8_t* msg, uint16_t len) {
  if (!msg || len == 0) return false;
  return msg[0] == ota::OTA_DATA || msg[0] == ota::OTA_PROOF
      || msg[0] == ota::OTA_LEAVES || msg[0] == ota::OTA_MANIFEST;
}

#if defined(ENABLE_OTA)
static int queuedPacedOtaResponses(PacketManager* manager) {
  int paced = 0;
  const int total = manager->getOutboundTotal();
  for (int i = 0; i < total; i++) {
    Packet* packet = manager->getOutboundByIdx(i);
    if (packet != NULL && packet->getPayloadType() == PAYLOAD_TYPE_OTA
        && isPacedOtaResponse(packet->payload, packet->payload_len)) {
      paced++;
    }
  }
  return paced;
}

// Adapter so the portable OtaManager can emit packets through the mesh (message-priority, hop-capped).
// Transfer response admission is credit-limited; false retains the response descriptor.
bool Mesh::otaSendAdapter(void* ctx, const uint8_t* msg, uint16_t len, bool /*flood*/) {
  Mesh* m = (Mesh*)ctx;
  if (!m->isAnyTempRadioActive()) return false;
  const auto* context = ota::ota_context_if_active();
  const auto route = context ? context->manager.replyRoute() : ota::OtaReplyRoute{};
#if MESH_ENABLE_OTA_KISS_DIRECT
  if (route.direct) {
    // KISS/raw frames bypass the routed Packet pool and retain exact profile
    // affinity until actual TxDone.
    return m->queueDirectOtaRadioFrame(msg, len, route.profile, route.generation);
  }
#endif
  const bool paced = isPacedOtaResponse(msg, len);
  const int queued = paced ? queuedPacedOtaResponses(m->_mgr) : 0;
  // Routine OTA backpressure must not attempt an allocation, which would
  // otherwise report a packet-pool error when the receive reserve is in use.
  if (paced && (queued >= OTA_EGRESS_QUEUE_CREDIT
      || m->_mgr->getFreeCount() <= OTA_EGRESS_MIN_FREE)) return false;
  Packet* p = m->createOtaPacket(msg, len);
  if (!p) return false;
  p->radio_reply = false;  // OTA follows normal crossing, not admin CLI policy.
  if (route.profile < 2) {
    // DATA, PROOF and MANIFEST are emitted after the RX call stack ends.
    // Restore origin only; normal crossing still decides one/both TX.
    p->radio_profile = p->radio_origin = route.profile;
    p->radio_generation = p->radio_origin_generation = route.generation;
    p->radio_local = false;
    // A direct negotiation fallback stays on its original physical
    // session instead of silently moving onto a replacement profile.
    if (!(len && ota::ota_is_response_message(msg[0]))) {
      p->radio_bound = true;
      p->tx_radio = route.profile == 0 ? RADIO_TX_PRIMARY : RADIO_TX_SECONDARY;
    }
  }
  const uint8_t mask = m->getTransmitProfileMask(p);
  const int copies = (mask & 1 ? 1 : 0) + (mask & 2 ? 1 : 0);
  // p already occupies one slot. Reserve the other copy as well, keeping the
  // receive reserve and OTA credit intact when replies use both profiles.
  if (!copies || (paced
      && (queued + copies > OTA_EGRESS_QUEUE_CREDIT
          || m->_mgr->getFreeCount() < OTA_EGRESS_MIN_FREE + copies - 1))) {
    m->releasePacket(p);
    return false;
  }
  return m->sendOtaFlood(p);
}

// Runtime OTA flood reach (`ota config hops`, persisted in NodePrefs): accept packets up to N hops away and
// relay those still under N hops. 0 = direct only. Overridable per-role by subclassing.
uint8_t Mesh::getOtaHopLimit() const { return ota::ota_hop_limit(); }

#if MESH_ENABLE_OTA_KISS_DIRECT
uint32_t Mesh::directOtaEpoch() const {
  const auto* context = ota::ota_context_if_active();
  return context ? context->manager.directTransportEpoch() : 0;
}

bool Mesh::allowDirectOtaTransmit(uint8_t profile, uint32_t generation) const {
  if (!isAnyTempRadioActive() || !allowPacketTransmit(nullptr)) return false;
  const auto* profiles = _radio->profiles();
  if (!profiles || profile >= 2 || generation != profiles->generation[profile]
      || profiles->params(profile).protocol != RadioProfileProtocol::MeshCore
      || !profiles->canTransmit(profile)) return false;
  // Never infer a normal-channel TX opportunity from a temporary window on
  // the other tuple. Explicit cross policy retains its existing meaning.
  return (profile == 0 ? (isTempRadioActive() || profiles->primary_temporary)
                       : profiles->secondary_temporary)
      || profiles->cross == RadioCrossMode::On;
}

bool Mesh::onDirectOtaRadioFrame(const uint8_t* bytes, size_t length,
                                uint8_t profile, uint32_t generation) {
  const uint8_t* message;
  uint16_t message_len;
  if (!allowDirectOtaTransmit(profile, generation)
      || !ota::ota_direct_wire_decode(bytes, length, message, message_len)) return false;
  auto* context = ota::ota_context_if_active();
  if (!context) return false; // unsolicited bytes cannot allocate an OTA arena
  syncOtaTiming(context->manager);
  context->manager.set_direct_transport_enabled(true);
  context->manager.note_rx_path_hops(0);
  ota::OtaReplyRoute route;
  route.profile = profile;
  route.generation = generation;
  route.direct = true;
  context->manager.on_message(message, message_len, route);
  context->track_session(context->manager.fetchState(), _ms->getMillis());
  return true;
}

void Mesh::onDirectOtaRadioSendComplete(const uint8_t* bytes, size_t length,
                                       uint8_t profile, uint32_t generation,
                                       bool success) {
  auto* context = ota::ota_context_if_active();
  const uint8_t* message = nullptr;
  uint16_t message_len = 0;
  if (!context || !ota::ota_direct_wire_decode(bytes, length, message, message_len)) return;
  ota::OtaReplyRoute route;
  route.profile = profile;
  route.generation = generation;
  route.direct = true;
  if (success) context->manager.noteResponseTransmitted(message, message_len, route, _ms->getMillis());
  else context->manager.noteResponseFailed(message, message_len, route, _ms->getMillis());
}
#endif
#endif

void Mesh::begin(bool cold_boot) {
#if MESH_ENABLE_FLOOD_RETURN_FILTER
  for (auto& row : _flood_returns) row.path_len = 0;
  _next_flood_return = 0;
#endif
  _cold_boot_repeat_hold = cold_boot && _ms->getMillis() < REPEAT_STARTUP_MS;
  resetOtaForwardCache();
  if (auto* limiter = getFloodAdvertLimiter()) limiter->reset();
  _active_direct_retry_count = 0;
  _active_flood_retry_count = 0;
  _waiting_direct_retry_count = 0;
  _waiting_flood_retry_count = 0;
  _next_recent_advert_echo = 0;
  _next_direct_retry_timeout = 0;
  _next_flood_retry_timeout = 0;
  memset(_direct_retries, 0, sizeof(_direct_retries));
  memset(_flood_retries, 0, sizeof(_flood_retries));
  for (int i = 0; i < MAX_RECENT_ADVERT_ECHOS; i++) {
    memset(_recent_advert_echoes[i].packet_hash, 0,
           sizeof(_recent_advert_echoes[i].packet_hash));
    _recent_advert_echoes[i].advert_timestamp = 0;
    _recent_advert_echoes[i].watch_started_at = 0;
    _recent_advert_echoes[i].progress_marker = 0;
    _recent_advert_echoes[i].confirmed = false;
    _recent_advert_echoes[i].valid = false;
  }
  resetOtaRelayBackoff();
  Dispatcher::begin();
#if defined(ENABLE_OTA)
  uint32_t my_tid = 0;
  #ifdef MOTA_TARGET_ID
    my_tid = (uint32_t)(MOTA_TARGET_ID);   // sha2-256:4(env name), injected by build.sh
  #endif
  const char* my_hw = "";
  #ifdef MOTA_HW_ID
    my_hw = MOTA_HW_ID;                     // human-readable hardware tag (per-variant), for the apply hw gate
  #endif
  ota::ota_begin_context(my_tid, Mesh::otaSendAdapter, this, my_hw, self_id.pub_key);
#endif
}

void Mesh::loop() {
#if MESH_ENABLE_FHSS
  if (auto* profiles = _radio->profiles()) {
    auto& hop = profiles->hopping;
    if (hop.active()) {
      const uint32_t now = _ms->getMillis();
      if (!hop.syncEnabled()) hop.beginSync(now, _rng->nextInt(0, 65536));
      if (hop.clockDue(now)) hop.setClock(hoppingClock(), _rtc->getCurrentTime(), now);
    }
  }
#endif
  // Clear once, even on a quiet mesh, so millis() wrapping cannot rearm it.
  if (_cold_boot_repeat_hold && _ms->getMillis() >= REPEAT_STARTUP_MS) _cold_boot_repeat_hold = false;
  const auto* p = _radio->profiles();
  if (p && (_retry_radio_generations[0] != p->generation[0]
      || _retry_radio_generations[1] != p->generation[1] || _retry_cross_mode != p->cross)) {
    resetOtaForwardCache();
    // A changed session is not a failed radio link. Retire its ownership
    // without recording a failed final echo, and promptly return queued storage.
    for (int i = 0; i < TOTAL_DIRECT_RETRY_SLOTS; ++i) {
      if (!_direct_retries[i].active) continue;
      const auto* packet = _direct_retries[i].queued ? _direct_retries[i].packet : _direct_retries[i].trigger_packet;
      // Final direct echoes retain metadata only. Their slot still identifies
      // the profile, so changing the other channel must not cancel the wait.
      const uint8_t profile = i / MAX_DIRECT_RETRY_SLOTS;
      if ((_direct_retries[i].waiting_final_echo
              && _retry_radio_generations[profile] != p->generation[profile])
          || (packet && !isPacketRadioCurrent(packet))) retireDirectRetrySlot(i);
    }
    for (int i = 0; i < TOTAL_FLOOD_RETRY_SLOTS; ++i) {
      if (!_flood_retries[i].active) continue;
      const auto* packet = _flood_retries[i].queued ? _flood_retries[i].packet : _flood_retries[i].trigger_packet;
      // Final flood echoes also retain metadata only. Release the old
      // session's retry key even though there is no packet left to inspect.
      const uint8_t profile = i / MAX_FLOOD_RETRY_SLOTS;
      if ((_flood_retries[i].waiting_final_echo
              && _retry_radio_generations[profile] != p->generation[profile])
          || (packet && !isPacketRadioCurrent(packet))) retireFloodRetrySlot(i);
    }
    for (int i = _mgr->getOutboundTotal() - 1; i >= 0; --i) {
      if (isPacketRadioCurrent(_mgr->getOutboundByIdx(i))) continue;
      auto* stale = _mgr->removeOutboundByIdx(i);
      onSendFail(stale);
      releasePacket(stale);
    }
    _retry_radio_generations[0] = p->generation[0];
    _retry_radio_generations[1] = p->generation[1];
    _retry_cross_mode = p->cross;
  }
  // Slot zero is filled first after each reset and remains valid until reset.
  if (_ota_forwarded[0].valid && !isAnyTempRadioActive()) resetOtaForwardCache();
  Dispatcher::loop();
  serviceLoopMaintenance();
#ifdef ESP_PLATFORM
  esp32::managementPassword::service(millis());
#endif
#if defined(ENABLE_OTA) && defined(ESP32_PLATFORM) && \
    (defined(WIFI_OTA_SEEDER) || defined(WIFI_SSID))
  ota::WiFiOtaSeeder::loop();
#endif
}

bool Mesh::hasPendingOtaApply() const {
#if defined(OTA_BOOTLOADER_MIGRATION)
  if (ota::bootloader_migration_pending()) return true;
#endif
#if defined(ENABLE_OTA) && !defined(OTA_SEEDER_ONLY)
  // A released dynamic context cannot hold a pending apply: the context is only
  // handed back once apply_pending is clear.
  const ota::OtaContext* oc = ota::ota_context_if_active();
  return oc && oc->apply_pending;
#else
  return false;
#endif
}

void __attribute__((noinline)) Mesh::serviceLoopMaintenance() {
  if (auto* limiter = getFloodAdvertLimiter()) limiter->tick(_ms->getMillis());
  if (_waiting_direct_retry_count != 0
      && millisHasNowPassed(_next_direct_retry_timeout)) {
    for (int i = 0; i < TOTAL_DIRECT_RETRY_SLOTS; i++) {
      if (!_direct_retries[i].active || !_direct_retries[i].waiting_final_echo) {
        continue;
      }
      if (!millisHasNowPassed(_direct_retries[i].retry_at)) {
        continue;
      }

      uint32_t elapsed_millis = _direct_retries[i].retry_started_at == 0
        ? 0
        : (uint32_t)(_ms->getMillis() - _direct_retries[i].retry_started_at);
      onDirectRetryEvent("failed_all_tries", _direct_retries[i].packet, elapsed_millis, _direct_retries[i].retry_attempts_sent,
                         _direct_retries[i].next_hop_hash, _direct_retries[i].next_hop_hash_len,
                         _direct_retries[i].payload_type);
      onDirectRetryEvent("failure", _direct_retries[i].packet, elapsed_millis, _direct_retries[i].retry_attempts_sent,
                         _direct_retries[i].next_hop_hash, _direct_retries[i].next_hop_hash_len,
                         _direct_retries[i].payload_type);
      onDirectRetryFailed(_direct_retries[i].next_hop_hash, _direct_retries[i].next_hop_hash_len);
      clearDirectRetrySlot(i);
    }
  }

  if (_waiting_flood_retry_count != 0
      && millisHasNowPassed(_next_flood_retry_timeout)) {
    for (int i = 0; i < TOTAL_FLOOD_RETRY_SLOTS; i++) {
      if (!_flood_retries[i].active || !_flood_retries[i].waiting_final_echo) {
        continue;
      }
      if (!millisHasNowPassed(_flood_retries[i].retry_at)) {
        continue;
      }

      uint32_t elapsed_millis = _flood_retries[i].retry_started_at == 0
        ? 0
        : (uint32_t)(_ms->getMillis() - _flood_retries[i].retry_started_at);
      onFloodRetryEvent("failed_all_tries", _flood_retries[i].packet, elapsed_millis, _flood_retries[i].retry_attempts_sent);
      onFloodRetryEvent("failure", _flood_retries[i].packet, elapsed_millis, _flood_retries[i].retry_attempts_sent);
      clearFloodRetrySlot(i);
    }
  }
#if defined(ENABLE_OTA)
#if defined(OTA_BOOTLOADER_MIGRATION)
  if (ota::bootloader_migration_service_due()) {
    // This bridge owns no OTA workspace. Service it even after a dynamic
    // context has been released, and never allocate one just to poll it.
    const ota::OtaContext* context = ota::ota_context_if_active();
    bool ota_idle = !context || context->embeddedBootloaderIdle();
#ifdef MOTA_BOOT_SLOTS_SUPPORTED
    // The flash journal outlives the optional RAM context.
    if (!context && ota::ota_dual_boot_selection_pending()) ota_idle = false;
#endif
    const bool outbound_idle = !hasPendingRadioWork();
    const bool ready = outbound_idle && ota_idle &&
        (!ota::bootloader_migration_pending() || prepareForOtaReboot());
    ota::bootloader_migration_tick(ready, ota_idle);
  }
#endif
#if OTA_DYNAMIC_CONTEXT
  // Nothing below can run without storage, and a released context holds no
  // pending apply or egress. Bail before any ota_ctx() dereference.
  if (!ota::ota_context_if_active()) {
    _ota_temp_was_active = false;
#if !defined(OTA_SEEDER_ONLY)
    // A later workspace has a fresh manager. Resume its persistent staging
    // store again, and let that manager evaluate automatic installation.
    _ota_resumed = false;
    _ota_autoinstall_tried = false;
#endif
    return;
  }
#endif
#if !defined(OTA_SEEDER_ONLY) || defined(MOTA_MANUAL_COMPANION_SLOTS)
  // Deferred apply-reboot: a verified `ota applydelta` approves the update but does NOT reboot inline,
  // so its "verified; applying" reply can be delivered first (over LoRa that reply is the operator's
  // only confirmation the apply started). Reboot once that reply has actually been transmitted (the
  // outbound queue drains) after a short grace to let it be queued, with a hard cap for a busy node
  // whose queue never idles.
  {
    ota::OtaContext& oc = ota::ota_ctx();
    if (oc.apply_pending) {
      if (oc.apply_at == 0) {
        oc.apply_at = ota::armedDeadline(_ms->getMillis(), 1500);
        oc.apply_hard = ota::armedDeadline(_ms->getMillis(), 15000);
      } else if (!hasOutbound() && millisHasNowPassed(oc.apply_at) &&
                 (_mgr->getOutboundTotal() == 0 || millisHasNowPassed(oc.apply_hard))) {
        if (!prepareForOtaReboot()) {
          // A role-specific persistence flush failed or is in bounded
          // backoff. Keep the verified apply armed without hammering storage
          // on every pass through the event loop.
          oc.apply_at = ota::armedDeadline(_ms->getMillis(), 1000);
          oc.apply_hard = ota::armedDeadline(_ms->getMillis(), 15000);
        } else if (oc.bootloader_apply_pending) {
          ota::ota_reboot_to_bootloader_update();
        } else {
          ota::ota_reboot_to_apply();
        }
      }
    }
  }
#endif
#if defined(OTA_RAK15002_SD_STORE) && !defined(OTA_SEEDER_ONLY)
  // Finish NOR selection after startup, even when no temporary radio window
  // opens. Keep removable media discovery on the explicit OTA path.
  if (ota::ota_ctx().fetch_store.bootNorPending() && !hasPendingRadioWork() &&
      !hasPendingOtaApply() && !ota::ota_rak15002_sd_card_present()) {
    ota::ota_ctx().prepareRakStorage();
  }
#endif
  const bool ota_active = isAnyTempRadioActive();
  if (!ota_active) {
    if (_ota_temp_was_active) {
#if MESH_OTA_GFSK_ENABLED
      ota::ota_ctx().manager.set_gfsk_recovery(false);
#endif
      ota::ota_ctx().manager.clearPendingEgress();
#if MESH_ENABLE_OTA_KISS_DIRECT
      discardQueuedForeignRadioFrame(RadioProfileProtocol::MeshCore);
#endif
      resetOtaRelayBackoff();
    }
    _ota_temp_was_active = false;
    return;
  }
  if (!_ota_temp_was_active) {
    _ota_temp_was_active = true;
    _next_ota_tick = _ms->getMillis();
    _ota_announce_timer.arm(_ms->getMillis(), 0, 1.0f);
    _ota_announce_count = 0;
  }
  const float ota_speed = getOtaSpeedFactor();
  if (ota::ota_ctx().manager.takeSourceReadyAnnouncement()) {
    // COUNT/DESCRIBE completed over the existing host data session. Reuse the
    // bounded discovery burst even when host preparation outlasted boot.
    _ota_announce_count = 0;
    _ota_announce_timer.arm(_ms->getMillis(), 0, 1.0f);
  }
  if (_ota_timer_speed != ota_speed) {
    _ota_announce_timer.rescale(_ms->getMillis(), _ota_timer_speed, ota_speed);
    _ota_timer_speed = ota_speed;
    // Re-arm from now; changing speed must not immediately issue a retry
    // for a response that is still queued at the previous pace.
    _next_ota_tick = futureMillis(ota::scaleDelay(OTA_RETRY_TICK_MS, ota_speed < 1.0f ? ota_speed : 1.0f));
  }
  syncOtaTiming(ota::ota_ctx().manager);
  bool allow_ota_source_reads = true;
#if MESH_ENABLE_OTA_KISS_DIRECT && MESH_OTA_GFSK_ENABLED
  allow_ota_source_reads = !isTransmittingDirectGfskOta();
#endif
  ota::ota_ctx().manager.serviceEgress([](void* ctx, const ota::OtaReplyRoute& route) {
    if (route.profile == 0xFF) return true;
    const auto* mesh = static_cast<Mesh*>(ctx);
    const auto* profiles = mesh->_radio->profiles();
#if MESH_ENABLE_OTA_KISS_DIRECT
    if (route.direct) return mesh->allowDirectOtaTransmit(route.profile, route.generation);
#endif
    // A completed/reconfigured temp session must not leak its retained replies
    // onto the replacement channel, or pin a stale descriptor behind backpressure.
    return route.profile < 2 && (!profiles ? route.profile == 0
        : (route.profile == 0 || profiles->enabled())
            && route.generation == profiles->generation[route.profile]);
  }, this, allow_ota_source_reads);
  const uint32_t ota_loop_interval = ota::ota_ctx().manager.loopIntervalMs(OTA_RETRY_TICK_MS);
  if ((int32_t)(_next_ota_tick - _ms->getMillis()) > (int32_t)ota_loop_interval) {
    // Entering local verification must not inherit a long radio retry wait.
    _next_ota_tick = futureMillis(ota_loop_interval);
  }
  if (millisHasNowPassed(_next_ota_tick)) {
#if defined(NRF52_PLATFORM) && defined(OTA_TOWER_AUTO_STORE)
    // Establish storage policy before resume and codec selection. Startup
    // deliberately performs no SD mount so the USB console is ready first.
    ota::ota_ctx().prepareTowerStorage();
#endif
    // one-shot on first tick: resume an interrupted fetch left staged in flash before a reboot. Only adopt
    // a PARTIAL container (continue fetching the holes); a COMPLETE one is left for manual/auto-install,
    // not re-adopted at boot. requestMissing() (inside resumeStaged) drives the rest via REQ/DATA.
#if !defined(OTA_SEEDER_ONLY)
    if (!_ota_resumed) {
      _ota_resumed = true;
      ota::OtaContext& oc = ota::ota_ctx();
      if (oc.manager.fetchState() == ota::OtaManager::IDLE && oc.manager.resumeStaged(nullptr)
          && oc.manager.fetchState() == ota::OtaManager::COMPLETE) {
        oc.manager.reset_session();        // don't auto-adopt a complete staged container on boot
      }
    }
#endif
    ota::ota_ctx().manager.loop();         // re-request still-missing OTA blocks + fire scheduled queries
#if MOTA_PREAPP_PAGES >= 37
    // This path is gated by the existing TempRadio window. Never request
    // recovery traffic on the public channel after a reset.
    ota::ota_s140_recovery_tick(ota::ota_ctx());
#endif
#if defined(NRF52_PLATFORM) && defined(OTA_SD_STORE)
    ota::ota_ctx().serviceSdCache(_ms->getMillis());  // archive unseen mOTAs only while the receive slot is idle
#endif
    _next_ota_tick = futureMillis(ota::ota_ctx().manager.loopIntervalMs(OTA_RETRY_TICK_MS));
  }
  if (_ota_announce_timer.ready(_ms->getMillis())) {   // auto-advertise so peers discover us (tiny beacon)
    ota::OtaContext& oc = ota::ota_ctx();
#if defined(NRF52_PLATFORM) && defined(OTA_TOWER_AUTO_STORE)
    oc.prepareTowerStorage();
#endif
    bool in_burst = _ota_announce_count < OTA_ANNOUNCE_BURST;
    uint32_t mins = oc.manager.advert_mins();     // periodic cadence in minutes; 0 = disabled (boot burst only)
    if (in_burst || mins != 0) {
      // Full-image platforms offer the running app directly from flash. Keep a
      // manually staged primary source intact; host folder entries coexist.
      // Internal-only nRF52 diagnostic exports remain explicitly selectable.
#if !defined(OTA_SEEDER_ONLY)
      if (oc.self_serve_supported && !oc.serving) oc.serving = ota::ota_serve_self(oc, 0);
#endif
      if (oc.manager.sourceCatalogComplete() && oc.manager.servedCount())
        oc.manager.announce();
      if (_ota_announce_count < 250) _ota_announce_count++;
    }
    // Re-arm: tight spacing during the boot burst; afterwards the fixed cadence (default 24h). When periodic
    // advert is disabled (0), re-check on a slow timer so a later `ota config advert <mins>` takes effect live.
    uint32_t gap = _ota_announce_count < OTA_ANNOUNCE_BURST ? OTA_ANNOUNCE_BURST_MS
                 : (mins != 0)    ? mins * 60000UL
                                  : OTA_ANNOUNCE_DISABLED_POLL_MS;
    _ota_announce_timer.arm(_ms->getMillis(), gap, ota_speed);
  }
#if !defined(OTA_SEEDER_ONLY)
  {   // auto-install (once per COMPLETE fetch): only signed images, and apply_fetched enforces trust
    ota::OtaContext& oc = ota::ota_ctx();
    if (oc.manager.fetchState() != ota::OtaManager::COMPLETE) {
      _ota_autoinstall_tried = false;
    } else if (!_ota_autoinstall_tried && !oc.apply_pending
               && oc.autoinstall == ota::OtaContext::AUTOINSTALL_TRUSTED
               && oc.manager.fetched_is_signed()
               && !oc.manager.fetched_is_bootloader()) {
      _ota_autoinstall_tried = true;
      char msg[100];
      oc.apply_fetched_trusted_auto(msg); // signed/trusted and strictly newer; manual install may override
    }
  }
#endif
#endif
}

bool Mesh::allowPacketTransmit(const Packet* packet) const {
  if (_cold_boot_repeat_hold && packet && packet->forwarded) return false;
#if defined(ENABLE_OTA) && !defined(OTA_SEEDER_ONLY)
  // Once the apply drain limit expires, let the active TX finish but decline
  // new work. Otherwise a continuous queue can either prevent reboot forever
  // or make the hard deadline cut off a packet that is still on air.
  const ota::OtaContext* oc = ota::ota_context_if_active();
  if (oc && oc->apply_pending && oc->apply_at != 0 && millisHasNowPassed(oc->apply_hard)) return false;
#endif
  // This is an egress guard, separate from the receive-side TempRadio check below. A relay can queue an OTA
  // packet just before its temporary window closes; never let that delayed packet leak onto the normal channel.
  if (packet != NULL && packet->getPayloadType() == PAYLOAD_TYPE_OTA
      && !isAnyTempRadioActive()) {
    return false;
  }
  if (packet != NULL && _active_flood_retry_count != 0) {
    for (int i = 0; i < TOTAL_FLOOD_RETRY_SLOTS; i++) {
      if (!_flood_retries[i].active || !_flood_retries[i].queued
          || _flood_retries[i].packet != packet) {
        continue;
      }
      uint8_t max_attempts = getEligibleFloodRetryMaxAttempts(packet);
      return max_attempts > _flood_retries[i].retry_attempts_sent;
    }
  }
  return true;
}

bool Mesh::allowPacketForward(const mesh::Packet* packet) { 
  return false;  // by default, Transport NOT enabled
}
uint32_t Mesh::getRetransmitDelay(const mesh::Packet* packet) { 
  uint32_t t = (_radio->getProfileAirtime(packet->radio_profile, packet->getRawLength(), packet->tx_cr) * 52 / 50) / 2;

  return _rng->nextInt(0, 5)*t;
}
void Mesh::resetOtaRelayBackoff() {
  for (uint8_t i = 0; i < OTA_REQUEST_TRACK_SLOTS; i++) {
    memset(_ota_request_track[i].key, 0, sizeof(_ota_request_track[i].key));
    _ota_request_track[i].last_request_ms = 0;
    _ota_request_track[i].min_path_hops = 0;
    _ota_request_track[i].valid = false;
  }
  _ota_relay_decay_at = 0;
  _ota_relay_backoff_level = 0;
}

void Mesh::resetOtaForwardCache() {
  memset(_ota_forwarded, 0, sizeof(_ota_forwarded));
  _ota_forward_next = 0;
}

Mesh::OtaForwardEntry* Mesh::findOtaForwardEntry(const uint8_t* hash, uint8_t profile) {
  for (auto& entry : _ota_forwarded) {
    if (entry.valid && entry.profile == profile
        && memcmp(entry.hash, hash, sizeof(entry.hash)) == 0) return &entry;
  }
  return nullptr;
}

bool Mesh::allowOtaForwardRetry(const Packet* packet) {
  // A deferred copy already owns the retry. Never fill the queue with more
  // identical copies while CAD, airtime limits or relay timing delay it.
  for (int i = 0; i < _mgr->getOutboundTotal(); ++i) {
    const Packet* pending = _mgr->getOutboundByIdx(i);
    if (pending && pending->getPayloadType() == PAYLOAD_TYPE_OTA
        && pending->radio_profile == packet->radio_profile
        && pending->payload_len == packet->payload_len
        && memcmp(pending->payload, packet->payload, packet->payload_len) == 0) return false;
  }
  uint8_t hash[MAX_HASH_SIZE];
  packet->calculatePacketHash(hash);
  const uint32_t airtime = _radio->getProfileAirtime(
      packet->radio_profile, packet->getRawLength(), packet->tx_cr);
  const uint32_t quiet = airtime > 500 ? airtime * 2 : 1000;
  const auto* entry = findOtaForwardEntry(hash, packet->radio_profile);
  if (entry) {
    // Age out route history as well, so a genuinely changed (longer) route
    // cannot be pinned forever. Normal hop limits still bound old echoes.
    const uint32_t age = _ms->getMillis() - entry->forwarded_at;
    if (age >= 30000 && age >= quiet * 4) return true;
    // A longer path within this window is a downstream echo. Suppressed
    // echoes must not refresh the timer and starve the next genuine retry.
    if (packet->getPathHashCount() > entry->min_hops) return false;
    return age >= quiet;
  }
  return true;
}

void Mesh::rememberOtaForward(const Packet* packet) {
  uint8_t hash[MAX_HASH_SIZE];
  packet->calculatePacketHash(hash);
  OtaForwardEntry* entry = findOtaForwardEntry(hash, packet->radio_profile);
  if (!entry) {
    entry = &_ota_forwarded[_ota_forward_next];
    _ota_forward_next = (_ota_forward_next + 1) % 16;
  }
  memcpy(entry->hash, hash, sizeof(hash));
  entry->forwarded_at = _ms->getMillis();
  entry->min_hops = packet->getPathHashCount();
  entry->profile = packet->radio_profile;
  entry->valid = true;
}

void Mesh::observeOtaRequestPressure(const mesh::Packet* packet) {
  if (packet == NULL || packet->payload_len < 7) return;
  const uint8_t type = packet->payload[0];
  if (type != ota::OTA_REQ && type != ota::OTA_REQ_PROOF) return;

  const uint32_t now = _ms->getMillis();
  int match = -1;
  int replacement = 0;
  uint32_t oldest_age = 0;
  for (uint8_t i = 0; i < OTA_REQUEST_TRACK_SLOTS; i++) {
    OtaRequestTrackEntry& entry = _ota_request_track[i];
    if (entry.valid && memcmp(entry.key, packet->payload, sizeof(entry.key)) == 0) {
      match = i;
      break;
    }
    uint32_t age = entry.valid ? now - entry.last_request_ms : UINT32_MAX;
    if (i == 0 || age > oldest_age) {
      oldest_age = age;
      replacement = i;
    }
  }

  if (match < 0) {
    OtaRequestTrackEntry& entry = _ota_request_track[replacement];
    memcpy(entry.key, packet->payload, sizeof(entry.key));
    entry.last_request_ms = now;
    entry.min_path_hops = packet->getPathHashCount();
    entry.valid = true;
    return;
  }

  OtaRequestTrackEntry& entry = _ota_request_track[match];
  const uint32_t elapsed = now - entry.last_request_ms;
  const uint8_t path_hops = packet->getPathHashCount();
  // A longer-path copy shortly after the first is a downstream forwarding echo, not client retry pressure.
  if (path_hops > entry.min_path_hops && elapsed <= OTA_RETRY_OBSERVE_MAX_MS) return;

  if (elapsed >= OTA_RETRY_OBSERVE_MIN_MS && elapsed <= OTA_RETRY_OBSERVE_MAX_MS) {
    if (elapsed <= OTA_RETRY_ESCALATE_MS) {
      if (_ota_relay_backoff_level < 3) _ota_relay_backoff_level++;
    } else if (_ota_relay_backoff_level == 0) {
      _ota_relay_backoff_level = 1;
    }
    _ota_relay_decay_at = now + OTA_RELAY_DECAY_MS;
  }
  entry.last_request_ms = now;
  if (path_hops < entry.min_path_hops) entry.min_path_hops = path_hops;
}

void Mesh::decayOtaRelayBackoff() {
  if (_ota_relay_backoff_level == 0 || _ota_relay_decay_at == 0) return;
  const uint32_t now = _ms->getMillis();
  while (_ota_relay_backoff_level > 0 && (int32_t)(now - _ota_relay_decay_at) >= 0) {
    _ota_relay_backoff_level--;
    _ota_relay_decay_at += OTA_RELAY_DECAY_MS;
  }
  if (_ota_relay_backoff_level == 0) _ota_relay_decay_at = 0;
}

float Mesh::getOtaSpeedFactor() const {
#if defined(ENABLE_OTA)
  return ota::speedFactor();
#else
  return ota::OTA_SPEED_DEFAULT;
#endif
}

float Mesh::getOtaPacketSpeedFactor() const {
  const float configured = getOtaSpeedFactor();
#if defined(ENABLE_OTA)
  const float adaptive = ota::ota_ctx().manager.adaptivePacketSpeed();
  return configured < adaptive ? configured : adaptive;
#else
  return configured;
#endif
}

float Mesh::getOtaPacketSpeedFactor(uint8_t profile, uint32_t generation) const {
  const float configured = getOtaSpeedFactor();
#if defined(ENABLE_OTA)
  const auto* context = ota::ota_context_if_active();
  const float adaptive = context ? context->manager.adaptivePacketSpeed(profile, generation) : 1.0f;
  return configured < adaptive ? configured : adaptive;
#else
  (void)profile;
  (void)generation;
  return configured;
#endif
}

uint32_t Mesh::getOtaPacketAirtime() const {
  const auto* profiles = _radio->profiles();
  if (!profiles || !profiles->enabled()) return _radio->getProfileAirtime(0, MAX_TRANS_UNIT);
  // Use the participating profiles, never the scanner's instantaneous visit.
  // OTA uses normal crossing; admin CLI reply overrides do not apply here.
  uint8_t mask = (profiles->primary_temporary ? 1 : 0) | (profiles->secondary_temporary ? 2 : 0);
  if (!mask) mask = 1;
  // Each temporary origin can cross independently. In particular, an RX-only
  // secondary can still send requests over the primary when crossing is on.
  for (uint8_t origin = 0; origin < 2; ++origin) {
    if (mask & (1U << origin)) mask |= profiles->transmitMask(origin);
  }
  uint32_t airtime = 0;
  for (uint8_t profile = 0; profile < 2; ++profile) {
    if (mask & (1U << profile)) airtime += _radio->getProfileAirtime(profile, MAX_TRANS_UNIT);
  }
  return airtime;
}

#if defined(ENABLE_OTA)
void Mesh::syncOtaTiming(ota::OtaManager& manager) {
  manager.set_clock(_ms->getMillis());
  float spacing = 1.0f + getAirtimeBudgetFactor();
  if (spacing < 1.0f) spacing = 1.0f;
  if (spacing > 10.0f) spacing = 10.0f;
  manager.set_link_timing(getOtaPacketAirtime(), (uint16_t)(spacing * 1000.0f + 0.5f));
#if MESH_OTA_GFSK_ENABLED
  const auto* gfsk = _radio->activeOtaGfskProfile();
  const auto* rate = _radio->activeOtaGfskSpeed();
  // An exhausted hourly airtime ledger is expected to remain quiet past the
  // link retry window. Keep the existing waiting policy on those profiles.
  manager.set_gfsk_recovery(gfsk && gfsk->airtimeLimit == 0, rate && rate->bitRate == 300000);
#endif
  manager.set_speed(getOtaSpeedFactor());
}
#endif

uint32_t Mesh::getOtaRetransmitDelay(const mesh::Packet* packet) {
  if (packet == NULL) return 0;
  // Active transfer packets use the role's configured flood collision window.
  // Deployment tooling can temporarily select txdelay 0.3 on managed relays;
  // the value is airtime-scaled by the role and therefore follows SF/BW.
  if (isPrimaryOtaTraffic(packet->payload, packet->payload_len)) {
    return ota::relayDelay(getRetransmitDelay(packet), getOtaSpeedFactor());
  }
  decayOtaRelayBackoff();
  uint32_t airtime = _radio->getProfileAirtime(packet->radio_profile, packet->getRawLength(), packet->tx_cr);
  if (airtime == 0) return 0;
  // Quarter-airtime units by pressure level: 0.25-0.5, 0.5-1.0, 0.75-2.0, 1.0-3.0.
  // The maximum uses floor division, so level 3 can never exceed exactly three measured airtimes.
  static const uint8_t min_quarters[4] = {1, 2, 3, 4};
  static const uint8_t max_quarters[4] = {2, 4, 8, 12};
  const uint8_t level = _ota_relay_backoff_level > 3 ? 3 : _ota_relay_backoff_level;
  uint32_t min_delay = (airtime * min_quarters[level] + 3) / 4;
  uint32_t max_delay = (airtime * max_quarters[level]) / 4;
  if (max_delay < min_delay) max_delay = min_delay;
  return ota::relayDelay(_rng->nextInt(min_delay, max_delay + 1), getOtaSpeedFactor());
}

int Mesh::calcRxDelayForPacket(const Packet* packet, float score, uint32_t air_time) {
  if (packet != NULL && packet->getPayloadType() == PAYLOAD_TYPE_OTA
      && isAnyTempRadioActive()) {
    return 0;
  }
  return Dispatcher::calcRxDelayForPacket(packet, score, air_time);
}

uint32_t Mesh::getCADFailRetryDelay() const {
  if (!isAnyTempRadioActive()) return _rng->nextInt(1, 4) * 120;
  uint32_t airtime = _radio->getEstAirtimeFor(MAX_TRANS_UNIT);
  uint32_t retry = airtime / 4;
  if (retry < 5) retry = 5;
  if (retry > 50) retry = 50;
  return retry;
}
uint32_t Mesh::getDirectRetransmitDelay(const Packet* packet) {
  return 0;  // by default, no delay
}
bool Mesh::allowDirectRetry(const Packet* packet, const uint8_t* next_hop_hash, uint8_t next_hop_hash_len) const {
  (void)packet;
  (void)next_hop_hash;
  (void)next_hop_hash_len;
  return true;
}
uint8_t Mesh::getDirectRetryPacketAirtimeFactor(const Packet* packet) const {
  if (packet == NULL) {
    return 6;
  }

  uint8_t payload_type = packet->getPayloadType();
  if (payload_type == PAYLOAD_TYPE_TRACE || payload_type == PAYLOAD_TYPE_ANON_REQ) {
    return 3;
  }
  if (payload_type == PAYLOAD_TYPE_TXT_MSG) {
    return 7;
  }
  return 6;
}
uint32_t Mesh::getDirectRetryPacketAirtimeDelay(const Packet* packet) const {
  if (packet == NULL || _radio == NULL) {
    return 0;
  }

  return _radio->getProfileAirtime(packet->radio_profile, packet->getRawLength(), packet->tx_cr) * (uint32_t)getDirectRetryPacketAirtimeFactor(packet);
}
uint32_t Mesh::getDirectRetryEchoDelay(const Packet* packet) const {
  return 200 + getDirectRetryPacketAirtimeDelay(packet);
}
uint8_t Mesh::getDirectRetryMaxAttempts(const Packet* packet) const {
  if (packet != NULL && packet->getPayloadType() == PAYLOAD_TYPE_TXT_MSG) {
    return 21;
  }
  return DIRECT_RETRY_MAX_ATTEMPTS_DEFAULT;
}
uint32_t Mesh::getDirectRetryAttemptDelay(const Packet* packet, uint8_t attempt_idx) {
  uint32_t base = getDirectRetryEchoDelay(packet);
  // Keep the historical linear spacing while allowing the base wait to vary by platform/profile.
  return base + ((uint32_t)attempt_idx * 100UL);
}
bool Mesh::allowFloodRetry(const Packet* packet) const {
  (void)packet;
  return true;
}
bool Mesh::isSelfOriginAdvert(const Packet* packet) const {
  return packet != NULL && packet->getPayloadType() == PAYLOAD_TYPE_ADVERT
      && packet->getPathHashCount() == 0 && packet->payload_len >= PUB_KEY_SIZE
      && self_id.matches(packet->payload);
}
bool Mesh::hasFloodRetryTargetPrefix(const Packet* packet) const {
  (void)packet;
  return false;
}
uint8_t Mesh::getFloodRetryMaxPathLength(const Packet* packet) const {
  (void)packet;
  return FLOOD_RETRY_MAX_PATH_DEFAULT;
}
uint8_t Mesh::applyGroupDataFloodRetryPathGate(const Packet* packet,
                                               uint8_t general_gate,
                                               uint8_t group_data_gate) {
  if (packet == NULL || packet->getPayloadType() != PAYLOAD_TYPE_GRP_DATA
      || group_data_gate == FLOOD_RETRY_PATH_GATE_DISABLED) {
    return general_gate;
  }
  if (general_gate == FLOOD_RETRY_PATH_GATE_DISABLED || group_data_gate < general_gate) {
    return group_data_gate;
  }
  return general_gate;
}
uint8_t Mesh::applyFloodRetryAttemptPolicy(const Packet* packet,
                                           uint8_t role_max_attempts) {
  uint8_t attempts = role_max_attempts > FLOOD_RETRY_MAX_ATTEMPTS_HARD_MAX
      ? FLOOD_RETRY_MAX_ATTEMPTS_HARD_MAX
      : role_max_attempts;
  if (attempts == 0 || packet == NULL) {
    return attempts;
  }

  switch (packet->getPayloadType()) {
    case PAYLOAD_TYPE_REQ:
    case PAYLOAD_TYPE_OTA:
      return 0;
    case PAYLOAD_TYPE_GRP_TXT:
      return attempts;
    case PAYLOAD_TYPE_RESPONSE:
    case PAYLOAD_TYPE_TXT_MSG:
    case PAYLOAD_TYPE_ANON_REQ:
    case PAYLOAD_TYPE_PATH:
      return packet->getPathHashCount() == 0 || attempts <= 2 ? attempts : 2;
    default:
      return attempts > 1 ? 1 : attempts;
  }
}
uint8_t Mesh::getFloodRetryMaxAttempts(const Packet* packet) const {
  (void)packet;
  return FLOOD_RETRY_MAX_ATTEMPTS_DEFAULT;
}
uint8_t Mesh::getEffectiveFloodRetryMaxAttempts(const Packet* packet) const {
  return applyFloodRetryAttemptPolicy(packet, getFloodRetryMaxAttempts(packet));
}
uint8_t Mesh::getEligibleFloodRetryMaxAttempts(const Packet* packet) const {
  if (packet == NULL || !packet->isRouteFlood()) {
    return 0;
  }

  uint8_t max_attempts = getEffectiveFloodRetryMaxAttempts(packet);
  if (max_attempts == 0 || !allowFloodRetry(packet)
      || hasFloodRetryTargetPrefix(packet)) {
    return 0;
  }

  uint8_t max_path_len = getFloodRetryMaxPathLength(packet);
  if (max_path_len != FLOOD_RETRY_PATH_GATE_DISABLED
      && packet->getPathHashCount() > max_path_len) {
    return 0;
  }
  return max_attempts;
}
uint32_t Mesh::getFloodRetryAttemptDelay(const Packet* packet, uint8_t attempt_idx) {
  (void)attempt_idx;
  if (packet == NULL) {
    return _radio->getEstAirtimeFor(MAX_TRANS_UNIT);
  }

  uint32_t max_packet_airtime = _radio->getProfileAirtime(packet->radio_profile, MAX_TRANS_UNIT);
  uint32_t packet_airtime = _radio->getProfileAirtime(packet->radio_profile, packet->getRawLength(), packet->tx_cr);
  uint32_t jitter_percent = _rng->nextInt(0, 201);
  uint32_t jitter = (packet_airtime * jitter_percent) / 100UL;
  uint32_t delay = max_packet_airtime + (20UL * packet_airtime) + jitter;
  if (isSelfOriginAdvert(packet)) {
    delay += ORIGIN_ADVERT_RETRY_EXTRA_DELAY_MS;
  }
  return delay;
}
uint8_t Mesh::getExtraAckTransmitCount() const {
  return 0;
}

void Mesh::onSendComplete(Packet* packet) {
#if defined(ENABLE_OTA)
  if (packet && !packet->forwarded && packet->getPayloadType() == PAYLOAD_TYPE_OTA
      && packet->getPathHashCount() == 0) {
    if (auto* context = ota::ota_context_if_active()) {
      ota::OtaReplyRoute route;
      route.profile = packet->radio_profile;
      route.generation = packet->radio_generation;
      context->manager.noteResponseTransmitted(packet->payload, packet->payload_len,
          route, _ms->getMillis());
    }
  }
#endif
  // Profile selection/copying happens after sendOtaFlood(). Remember the
  // actual transmitting profile as well, including locally injected OTA.
  if (packet && packet->getPayloadType() == PAYLOAD_TYPE_OTA
      && packet->isRouteFlood() && packet->getPathHashCount() == 0) {
    rememberOtaForward(packet);
  }
  watchForwardedAdvertEcho(packet);
  armDirectRetryOnSendComplete(packet);
  armFloodRetryOnSendComplete(packet);
}

void Mesh::onRadioProfileCopyQueued(Packet* packet, const Packet* original, uint8_t priority) {
  if (packet->isRouteFlood()) {
    maybeScheduleFloodRetry(packet, priority);
    replaceQueuedSelfAdvertRetries(packet);
  } else {
    bool final_hop = false;
    if (original) {
      for (int i = 0; i < TOTAL_DIRECT_RETRY_SLOTS; ++i) {
        if (_direct_retries[i].active && _direct_retries[i].trigger_packet == original) {
          final_hop = _direct_retries[i].final_hop_retry;
          break;
        }
      }
    }
    maybeScheduleDirectRetry(packet, priority, final_hop);
  }
}

void Mesh::onTracePacketQueuedForSend(Packet* packet) {
  replaceQueuedTraceRetries(packet);
}

void Mesh::onSendFail(Packet* packet) {
#if defined(ENABLE_OTA)
  if (packet && !packet->forwarded && packet->getPayloadType() == PAYLOAD_TYPE_OTA
      && packet->getPathHashCount() == 0) {
    if (auto* context = ota::ota_context_if_active()) {
      ota::OtaReplyRoute route;
      route.profile = packet->radio_profile;
      route.generation = packet->radio_generation;
      context->manager.noteResponseFailed(packet->payload, packet->payload_len,
          route, _ms->getMillis());
    }
  }
#endif
  clearPendingDirectRetryOnSendFail(packet);
  clearPendingFloodRetryOnSendFail(packet);
}

int Mesh::searchPeersByHash(const uint8_t* hash) {
  return 0;  // not found
}

int Mesh::searchChannelsByHash(const uint8_t* hash, GroupChannel channels[], int max_matches) {
  return 0;  // not found
}

DispatcherAction Mesh::onRecvPacket(Packet* pkt) {
  const bool is_advert = pkt->getPayloadType() == PAYLOAD_TYPE_ADVERT;
  // Reject malformed adverts before direct forwarding or retry/echo observers.
  if (is_advert) {
    if (pkt->payload_len < AdvertSignature::kHeaderLen) {
      MESH_DEBUG_PRINTLN("%s Mesh::onRecvPacket(): incomplete advertisement packet", getLogDateTime());
      return ACTION_RELEASE;
    }
    // Every application byte must fit in the complete signed message.
    if (pkt->payload_len > AdvertSignature::kHeaderLen + MAX_ADVERT_DATA_SIZE) {
      MESH_DEBUG_PRINTLN("%s Mesh::onRecvPacket(): oversized advertisement packet", getLogDateTime());
      return ACTION_RELEASE;
    }
    if (!AdvertDataLayout::hasCompletePrefix(
            pkt->payload + AdvertSignature::kHeaderLen,
            pkt->payload_len - AdvertSignature::kHeaderLen)) {
      MESH_DEBUG_PRINTLN("%s Mesh::onRecvPacket(): truncated advertisement fields", getLogDateTime());
      return ACTION_RELEASE;
    }
  }

  // Trace and control payloads are direct-only.  Dispatcher enforces this for
  // RF input before any logging/bridge hook; retain the core check for packets
  // arriving through another transport implementation.
  if (pkt->violatesRoutePolicy()) return ACTION_RELEASE;

  if (pkt->getPayloadType() == PAYLOAD_TYPE_TRACE) {
    uint8_t hash_size, route_hops;
    if (!getTraceLayout(pkt, hash_size, route_hops)) {
      MESH_DEBUG_PRINTLN("%s Mesh::onRecvPacket(): invalid TRACE layout", getLogDateTime());
      return ACTION_RELEASE;
    }
  }

  observeForwardedAdvertEcho(pkt);
  if (pkt->isRouteDirect()) {
    cancelDirectRetryOnEcho(pkt);
  } else if (pkt->isRouteFlood()) {
    cancelFloodRetryOnEcho(pkt);
  }

  if (pkt->isRouteDirect() && pkt->getPayloadType() == PAYLOAD_TYPE_TRACE) {
    // The layout gate above already checked the header, route and SNR count.
    if (pkt->path_len < MAX_PATH_SIZE) {
      uint8_t i = 0;
      uint32_t trace_tag;
      memcpy(&trace_tag, &pkt->payload[i], 4); i += 4;
      uint32_t auth_code;
      memcpy(&auth_code, &pkt->payload[i], 4); i += 4;
      uint8_t flags = pkt->payload[i++];
      uint8_t len = pkt->payload_len - i;
      uint8_t hash_size = decodeTraceHashSize(flags, len);
      // path_len*entry_size can exceed 255 (path_len up to 63, entry_size up to 8);
      // a uint8_t offset would wrap and steer the isHashMatch() read to the wrong place.
      uint16_t offset = (uint16_t)pkt->path_len * (uint16_t)hash_size;
      if (offset >= len) {   // TRACE has reached end of given path
        onTraceRecv(pkt, trace_tag, auth_code, flags, pkt->path, &pkt->payload[i], len);
      } else if (hash_size > 0 && offset + hash_size <= len
          && self_id.isHashMatch(&pkt->payload[i + offset], hash_size)
          && canForwardPacket(pkt) && !_tables->wasSeen(pkt)) {
        _tables->markSeen(pkt);
        pkt->forwarded = true;
        // append SNR (Not hash!)
        pkt->path[pkt->path_len++] = (int8_t) (pkt->getSNR()*4);

        uint8_t pri = getTraceDirectPriority(pkt);
        uint32_t d = getDirectRetransmitDelay(pkt);
        maybeScheduleDirectRetry(pkt, pri);
        return ACTION_RETRANSMIT_DELAYED(pri, d);
      }
    }
    return ACTION_RELEASE;
  }

  if (pkt->isRouteDirect() && pkt->getPayloadType() == PAYLOAD_TYPE_CONTROL
      && pkt->payload_len >= 1 && (pkt->payload[0] & 0x80) != 0) {
    if (pkt->getPathHashCount() == 0) {
      onControlDataRecv(pkt);
    }
    // just zero-hop control packets allowed (for this subset of payloads)
    return ACTION_RELEASE;
  }

  if ((pkt->getPayloadType() == PAYLOAD_TYPE_GRP_TXT
       || pkt->getPayloadType() == PAYLOAD_TYPE_GRP_DATA)
      && !allowGroupPacketOnRadio(pkt)) return ACTION_RELEASE;

  if (pkt->isRouteDirect() && pkt->getPathHashCount() > 0) {
    // check for 'early received' ACK
    if (pkt->getPayloadType() == PAYLOAD_TYPE_ACK) {
      if (pkt->payload_len >= sizeof(uint32_t)) {
        uint32_t ack_crc;
        memcpy(&ack_crc, pkt->payload, sizeof(ack_crc));
        onAckRecv(pkt, ack_crc);
        if (pkt->isMarkedDoNotRetransmit()) return ACTION_RELEASE;
      } else {
        MESH_DEBUG_PRINTLN("%s Mesh::onRecvPacket(): incomplete early ACK packet", getLogDateTime());
        return ACTION_RELEASE;
      }
    }

    if (canDecodeDirectPayloadForSelf(pkt)) {
      // Some path sources include the final node hash, and some packets are
      // heard before all planned hops are consumed. Only stop forwarding once
      // this node proves it can decrypt the payload.
      removePathPrefix(pkt, pkt->getPathHashCount());
    } else if (self_id.isHashMatch(pkt->path, pkt->getPathHashSize())
        || (!is_advert && maybeShortCircuitDirect(pkt))) {
      if (is_advert) {
        // Adverts do not use path shortcuts. Only the intended next hop pays
        // for signature verification, and known duplicates remain cheap.
        if (_tables->wasSeen(pkt)) return ACTION_RELEASE;
        const Identity id(pkt->payload);
        if (!verifyAdvertSignature(pkt, id, _radio)) {
          MESH_DEBUG_PRINTLN("%s Mesh::onRecvPacket(): forged routed advertisement", getLogDateTime());
          return ACTION_RELEASE;
        }
      }
      if (canForwardPacket(pkt)) {
        pkt->forwarded = true;
        const uint32_t d = getDirectRetransmitDelay(pkt);
        if (pkt->getPayloadType() == PAYLOAD_TYPE_MULTIPART) {
          return forwardMultipartDirect(pkt, d);
        } else if (pkt->getPayloadType() == PAYLOAD_TYPE_ACK) {
          if (!_tables->wasSeen(pkt)) {
            removePathPrefix(pkt, 1);
            if (routeDirectRecvAcks(pkt, d)) _tables->markSeen(pkt);
          }
          return ACTION_RELEASE;
        }

        if (is_advert || !_tables->wasSeen(pkt)) {
          _tables->markSeen(pkt);
          bool final_hop_retry = pkt->getPathHashCount() == 1
              && pkt->getPayloadType() == PAYLOAD_TYPE_TXT_MSG
              && hasValidEncryptedPayloadLength(pkt->payload_len, 2);
          removePathPrefix(pkt, 1);

          maybeScheduleDirectRetry(pkt, 0, final_hop_retry);
          return ACTION_RETRANSMIT_DELAYED(0, d);  // Routed traffic is HIGHEST priority
        }
      }
    }
    if (pkt->getPathHashCount() > 0) {
      return ACTION_RELEASE;   // this node is NOT the next hop (OR this packet has already been forwarded), so discard.
    }
  }

  if (pkt->isRouteFlood() && filterRecvFloodPacket(pkt)) return ACTION_RELEASE;

  // The first copy may have been delivered locally but rejected at the
  // forwarding gate solely due to its radio profile. Re-run current routing
  // policy on an eligible copy, without delivering the message a second time.
  // OTA handles duplicates and retry admission separately below.
#if !defined(COMPANION_RADIO_FULL) && !MESH_ROLE_COMPANION && MESH_ENABLE_FLOOD_PROFILE_POLICY
  if (pkt->isRouteFlood() && pkt->getPayloadType() != PAYLOAD_TYPE_OTA &&
      deferredFloodCandidate(pkt, pkt->radio_profile, false) && _tables->wasSeen(pkt))
    return routeRecvPacket(pkt);
#endif

  DispatcherAction action = ACTION_RELEASE;

  switch (pkt->getPayloadType()) {
    case PAYLOAD_TYPE_ACK: {
      if (pkt->payload_len < sizeof(uint32_t)) {
        MESH_DEBUG_PRINTLN("%s Mesh::onRecvPacket(): incomplete ACK packet", getLogDateTime());
      } else if (!_tables->wasSeen(pkt)) {
        uint32_t ack_crc;
        memcpy(&ack_crc, pkt->payload, sizeof(ack_crc));
        _tables->markSeen(pkt);
        onAckRecv(pkt, ack_crc);
        action = routeRecvPacket(pkt);
      }
      break;
    }
    case PAYLOAD_TYPE_PATH:
    case PAYLOAD_TYPE_REQ:
    case PAYLOAD_TYPE_RESPONSE:
    case PAYLOAD_TYPE_TXT_MSG: {
      if (!hasValidEncryptedPayloadLength(pkt->payload_len, 2)) {
        MESH_DEBUG_PRINTLN("%s Mesh::onRecvPacket(): incomplete data packet", getLogDateTime());
        break;
      }

      int i = 0;
      uint8_t dest_hash = pkt->payload[i++];
      uint8_t src_hash = pkt->payload[i++];

      uint8_t* macAndData = &pkt->payload[i];   // MAC + encrypted data 
      if (!_tables->wasSeen(pkt)) {
        _tables->markSeen(pkt);
        // NOTE: this is a 'first packet wins' impl. When receiving from multiple paths, the first to arrive wins.
        //       For flood mode, the path may not be the 'best' in terms of hops.
        // FUTURE: could send back multiple paths, using createPathReturn(), and let sender choose which to use(?)

        if (self_id.isHashMatch(&dest_hash)) {
          // scan contacts DB, for all matching hashes of 'src_hash' (max 4 matches supported ATM)
          int num = searchPeersByHash(&src_hash);
          // for each matching contact, try to decrypt data
          bool found = pkt->getPayloadType() == PAYLOAD_TYPE_TXT_MSG &&
              onAddressedTextPacket(pkt, src_hash, macAndData, pkt->payload_len - i);
          for (int j = 0; j < num && !found; j++) {
            uint8_t secret[PUB_KEY_SIZE];
            getPeerSharedSecret(secret, j);

            // decrypt, checking MAC is valid
            uint8_t data[MAX_PACKET_PAYLOAD];
            int len = Utils::MACThenDecrypt(secret, data, macAndData, pkt->payload_len - i);
            if (len > 0) {  // success!
              if (pkt->getPayloadType() == PAYLOAD_TYPE_PATH) {
                int k = 0;
                uint8_t path_len = data[k++];
                if (!Packet::isValidPathLen(path_len)) {
                  MESH_DEBUG_PRINTLN("%s PAYLOAD_TYPE_PATH, bad path_len: %u", getLogDateTime(), (uint32_t)path_len);
                  break;   // reject bad encoding
                }
                uint8_t hash_size = (path_len >> 6) + 1;
                uint8_t hash_count = path_len & 63;
                uint16_t path_bytes = (uint16_t)hash_size * hash_count;
                if ((uint16_t)k + path_bytes + 1 > (uint16_t)len) {
                  MESH_DEBUG_PRINTLN("%s PAYLOAD_TYPE_PATH, incomplete path data", getLogDateTime());
                  break;
                }
                uint8_t* path = &data[k]; k += path_bytes;
                uint8_t extra_type = data[k++] & 0x0F;   // upper 4 bits reserved for future use
                uint8_t* extra = &data[k];
                uint8_t extra_len = len - k;   // remainder of packet (may be padded with zeroes!)
                if (onPeerPathRecv(pkt, j, secret, path, path_len, extra_type, extra, extra_len)) {
                  if (pkt->isRouteFlood()) {
                    // send a reciprocal return path to sender, but send DIRECTLY!
                    mesh::Packet* rpath = createPathReturn(&src_hash, secret, pkt->path, pkt->path_len, 0, NULL, 0);
                    if (rpath) sendDirect(rpath, path, path_len, 500);
                  }
                }
              } else {
                onPeerDataRecv(pkt, pkt->getPayloadType(), j, secret, data, len);
              }
              found = true;
              break;
            }
          }
          if (found) {
            pkt->markDoNotRetransmit();  // packet was for this node, so don't retransmit
          } else {
            MESH_DEBUG_PRINTLN("%s recv matches no peers, src_hash=%02X", getLogDateTime(), (uint32_t)src_hash);
          }
        }
        action = routeRecvPacket(pkt);
      } else if (pkt->isRouteDirect() && pkt->getPayloadType() == PAYLOAD_TYPE_TXT_MSG
                 && self_id.isHashMatch(&dest_hash)) {
        onDuplicateDirectText(*pkt);
      }
      break;
    }
    case PAYLOAD_TYPE_ANON_REQ: {
      if (!hasValidEncryptedPayloadLength(pkt->payload_len, 1 + PUB_KEY_SIZE)) {
        MESH_DEBUG_PRINTLN("%s Mesh::onRecvPacket(): incomplete anonymous request", getLogDateTime());
        break;
      }

      int i = 0;
      uint8_t dest_hash = pkt->payload[i++];
      uint8_t* sender_pub_key = &pkt->payload[i]; i += PUB_KEY_SIZE;

      uint8_t* macAndData = &pkt->payload[i];   // MAC + encrypted data 
      if (!_tables->wasSeen(pkt)) {
        if (self_id.isHashMatch(&dest_hash)) {
          Identity sender(sender_pub_key);

          uint8_t secret[PUB_KEY_SIZE];
          self_id.calcSharedSecret(secret, sender);

          // decrypt, checking MAC is valid
          uint8_t data[MAX_PACKET_PAYLOAD];
          int len = Utils::MACThenDecrypt(secret, data, macAndData, pkt->payload_len - i);
          if (len > 0) {  // success!
            if (deferLocalAnonRequest(*pkt, data, len)) return ACTION_RELEASE;
            _tables->markSeen(pkt);
            onAnonDataRecv(pkt, secret, sender, data, len);
            pkt->markDoNotRetransmit();
            return routeRecvPacket(pkt);
          }
        }
        _tables->markSeen(pkt);
        action = routeRecvPacket(pkt);
      }
      break;
    }
    case PAYLOAD_TYPE_GRP_DATA: 
    case PAYLOAD_TYPE_GRP_TXT: {
      if (!hasValidEncryptedPayloadLength(pkt->payload_len, 1)) {
        MESH_DEBUG_PRINTLN("%s Mesh::onRecvPacket(): incomplete group packet", getLogDateTime());
        break;
      }

      // MGR1/MGR2 are plaintext management extensions, not encrypted channel
      // datagram. Keep the legacy group payload length shape for opaque relay
      // compatibility. Recognize it before any channel decryption/delivery.
      if (pkt->getPayloadType() == PAYLOAD_TYPE_GRP_DATA &&
          management::validPage(pkt->payload, pkt->payload_len, true)) {
        if (!_tables->wasSeen(pkt)) {
          _tables->markSeen(pkt);
          action = routeRecvPacket(pkt);
        }
        break;
      }

      int i = 0;
      uint8_t channel_hash = pkt->payload[i++];

      uint8_t* macAndData = &pkt->payload[i];   // MAC + encrypted data 
      if (!_tables->wasSeen(pkt)) {
        _tables->markSeen(pkt);
        onGroupPacketRecv(pkt);
        // scan channels DB, for all matching hashes of 'channel_hash' (max 4 matches supported ATM)
        GroupChannel channels[4];
        int num = searchChannelsForPacket(pkt, &channel_hash, channels, 4);
        // for each matching channel, try to decrypt data
        for (int j = 0; j < num; j++) {
          // decrypt, checking MAC is valid
          uint8_t data[MAX_PACKET_PAYLOAD];
          int len = Utils::MACThenDecrypt(channels[j].secret, data, macAndData, pkt->payload_len - i);
          if (len > 0) {  // success!
            onGroupDataRecv(pkt, pkt->getPayloadType(), channels[j], data, len);
            break;
          }
        }
        action = routeRecvPacket(pkt);
      }
      break;
    }
    case PAYLOAD_TYPE_ADVERT: {
      const Identity id(pkt->payload);
      int i = PUB_KEY_SIZE;

      uint32_t timestamp;
      memcpy(&timestamp, &pkt->payload[i], 4); i += 4;
      i += SIGNATURE_SIZE;

      if (self_id.matches(id.pub_key)) {
        MESH_DEBUG_PRINTLN("%s Mesh::onRecvPacket(): receiving SELF advert packet", getLogDateTime());
      } else {
        const bool seen = _tables->wasSeen(pkt);
        auto* limiter = pkt->isRouteFlood() ? getFloodAdvertLimiter() : nullptr;
        const uint32_t now = _ms->getMillis();
        if (seen && limiter) {
          uint8_t hash[MAX_HASH_SIZE];
          pkt->calculatePacketHash(hash);
          limiter->noteKnownCopy(id.pub_key, hash, now);
        }
        // Even a duplicate can reveal a shorter route. Re-verify its signature
        // before using that evidence, without delivering or relaying it twice.
        if (seen && !(limiter && limiter->needsShorterPath(id.pub_key, pkt->getPathHashCount(), now))) break;
        if (!seen) _tables->markSeen(pkt);
        uint8_t* app_data = &pkt->payload[i];
        int app_data_len = pkt->payload_len - i;

        if (verifyAdvertSignature(pkt, id, _radio)) {
          MESH_DEBUG_PRINTLN("%s Mesh::onRecvPacket(): valid advertisement received!", getLogDateTime());
          if (limiter) {
            uint8_t hash[MAX_HASH_SIZE];
            pkt->calculatePacketHash(hash);
            limiter->observe(id.pub_key, hash, pkt->getPathHashCount(), now, seen);
          }
          if (!seen) {
            onAdvertRecv(pkt, id, timestamp, app_data, app_data_len);
            action = routeRecvPacket(pkt);
          }
        } else {
          MESH_DEBUG_PRINTLN("%s Mesh::onRecvPacket(): received advertisement with forged signature! (app_data_len=%d)", getLogDateTime(), app_data_len);
        }
      }
      break;
    }
    case PAYLOAD_TYPE_RAW_CUSTOM: {
      if (!_tables->wasSeen(pkt)) {
        _tables->markSeen(pkt);
        if (pkt->isRouteDirect()) onRawDataRecv(pkt);
        // Repeaters transport opaque custom floods without needing to understand their application payload.
        action = routeRecvPacket(pkt);
      }
      break;
    }
    case PAYLOAD_TYPE_MULTIPART:
      if (pkt->payload_len > 2 && !_tables->wasSeen(pkt)) {
        _tables->markSeen(pkt);
        uint8_t remaining = pkt->payload[0] >> 4;  // num of packets in this multipart sequence still to be sent
        uint8_t type = pkt->payload[0] & 0x0F;

        if (type == PAYLOAD_TYPE_ACK && pkt->payload_len >= 5) {    // a multipart ACK
          Packet tmp;
          tmp.header = (pkt->header & ~(PH_TYPE_MASK << PH_TYPE_SHIFT)) | (PAYLOAD_TYPE_ACK << PH_TYPE_SHIFT); // hash as the logical ACK
          tmp.path_len = Packet::copyPath(tmp.path, pkt->path, pkt->path_len);
          tmp.payload_len = pkt->payload_len - 1;
          memcpy(tmp.payload, &pkt->payload[1], tmp.payload_len);
          uint32_t ack_crc;
          memcpy(&ack_crc, tmp.payload, 4);

          onAckRecv(&tmp, ack_crc);
        } else {
          // FUTURE: other multipart types??
        }
        // Multipart contents are application semantics. A repeater still transports a valid framed flood.
        action = routeRecvPacket(pkt);
      }
      break;

    case PAYLOAD_TYPE_OTA: {
      // OTA is invisible outside an actually-running temporary-radio window. In particular, do not add it
      // to the seen table: a copy heard on the normal channel must not suppress one received after temp radio starts.
      if (!isAnyTempRadioActive() || (_radio->profiles()
          && !(_radio->profiles()->primary_temporary && pkt->radio_profile == 0)
          && !(_radio->profiles()->secondary_temporary && pkt->radio_profile == 1)
          && _radio->profiles()->cross != RadioCrossMode::On)) break;
      observeOtaRequestPressure(pkt);
      uint8_t n = pkt->getPathHashCount();   // hops travelled to reach us (flood path-hash count)
#if defined(ENABLE_OTA)
      // Accept-gate (duty-cycle horizon): ignore OTA from further than our hop limit - neither process nor
      // relay it. 0 = only directly-received OTA. Runtime-tunable via `ota config hops`.
      if (n > getOtaHopLimit()) break;
#endif
      // ALWAYS process accepted copies locally. The ordinary seen FIFO has no
      // expiry, so forwarding uses the bounded OTA retry cache below instead.
      // Otherwise identical manifest/data requests AND replies can get stuck
      // at a relay forever after just one lost transmission.
      bool seen = _tables->wasSeen(pkt);
      if (!seen) _tables->markSeen(pkt);
      const bool primary_ota = isPrimaryOtaTraffic(pkt->payload, pkt->payload_len);
      const uint8_t ota_priority = otaTrafficPriority(pkt->payload, pkt->payload_len);
      bool terminal_ota = false;
#if defined(ENABLE_OTA)
      if (ota::OtaContext* context = ota::ota_context_if_active()) {
        syncOtaTiming(context->manager);
        context->manager.note_rx_path_hops(n);
        ota::OtaReplyRoute route;
        route.profile = pkt->radio_profile;
        route.generation = pkt->radio_generation;
#if MESH_ENABLE_OTA_KISS_DIRECT
        if (!context->manager.directFetchActive()) {
          context->manager.set_direct_transport_enabled(
              allowDirectOtaTransmit(route.profile, route.generation));
        }
#endif
        terminal_ota = context->manager.on_message(pkt->payload, pkt->payload_len, route);
        context->track_session(context->manager.fetchState(), _ms->getMillis());
        onOtaRecv(pkt);
      }
#endif
      // Re-flood discovery at background priority, but keep an active transfer primary at every relay hop.
      // The free-pool reserve still sheds periodic discovery under pressure; requested transfer packets are
      // protected from that background-only gate. Ordinary hop and forwarding policy remain authoritative.
      if (!terminal_ota && pkt->isRouteFlood() && !pkt->isMarkedDoNotRetransmit()
#if defined(ENABLE_OTA)
          && n < getOtaHopLimit()
#endif
          && (n + 1) * pkt->getPathHashSize() <= MAX_PATH_SIZE
          && (primary_ota || _mgr->getFreeCount() > OTA_FWD_MIN_FREE)
          && canForwardPacket(pkt) && allowOtaForwardRetry(pkt)) {
        pkt->recordRelayHopCount();
        pkt->forwarded = true;
        rememberOtaForward(pkt);  // record incoming hop count, before appending ourselves
        self_id.copyHashTo(&pkt->path[n * pkt->getPathHashSize()], pkt->getPathHashSize());
        pkt->setPathHashCount(n + 1);
        action = ACTION_RETRANSMIT_DELAYED(ota_priority, getOtaRetransmitDelay(pkt));
      }
      break;
    }
    default:
      // Payload interpretation and mesh transport are separate concerns. A repeater must carry a future or
      // application-defined flood type even when this firmware has no local handler for it. Framing validation,
      // filterRecvFloodPacket(), duplicate detection, route limits, and allowPacketForward() remain the rejection
      // gates. Unknown direct packets have no generic destination semantics and are still released.
      if (pkt->isRouteFlood() && !_tables->wasSeen(pkt)) {
        _tables->markSeen(pkt);
        action = routeRecvPacket(pkt);
      } else {
        MESH_DEBUG_PRINTLN("%s Mesh::onRecvPacket(): unhandled payload type, header: %d", getLogDateTime(), (int) pkt->header);
      }
      break;
  }
  return action;
}

void Mesh::removePathPrefix(Packet* pkt, uint8_t prefix_count) {
  uint8_t hash_count = pkt->getPathHashCount();
  if (prefix_count == 0 || hash_count == 0) return;
  if (prefix_count > hash_count) prefix_count = hash_count;

  pkt->setPathHashCount(hash_count - prefix_count);
  uint8_t sz = pkt->getPathHashSize();
  uint8_t prefix_bytes = prefix_count * sz;
  for (int k = 0; k < pkt->getPathHashCount()*sz; k += sz) {
    memmove(&pkt->path[k], &pkt->path[k + prefix_bytes], sz);
  }
}

DispatcherAction Mesh::routeRecvPacket(Packet* packet) {
  if (shouldSuppressEchoedAdvertForward(packet)) {
    return ACTION_RELEASE;
  }

  uint8_t n = packet->getPathHashCount();
  if (packet->isRouteFlood() && !packet->isMarkedDoNotRetransmit()
    && n < 63 && (n + 1)*packet->getPathHashSize() <= MAX_PATH_SIZE) {
    auto* limiter = packet->getPayloadType() == PAYLOAD_TYPE_ADVERT ? getFloodAdvertLimiter() : nullptr;
    uint8_t hash[MAX_HASH_SIZE];
    const uint32_t now = _ms->getMillis();
    if (limiter) {
      packet->calculatePacketHash(hash);
      auto decision = limiter->check(packet->payload, hash, now);
      if (decision != FloodAdvertLimiter::Decision::Allow) {
        MESH_DEBUG_PRINTLN("%s Mesh::routeRecvPacket(): advert limited (reason=%u)", getLogDateTime(), unsigned(decision));
        return ACTION_RELEASE;
      }
    }
    if (!canForwardPacket(packet)) return ACTION_RELEASE;
    packet->recordRelayHopCount();
    packet->forwarded = true;
    if (limiter) limiter->commit(packet->payload, hash, now);
    // append this node's hash to 'path'
    self_id.copyHashTo(&packet->path[n * packet->getPathHashSize()], packet->getPathHashSize());
    packet->setPathHashCount(n + 1);

    uint32_t d = getRetransmitDelay(packet);
    uint8_t priority = packet->getPathHashCount();
    maybeScheduleFloodRetry(packet, priority);
    // as this propagates outwards, give it lower and lower priority
    return ACTION_RETRANSMIT_DELAYED(priority, d);   // give priority to closer sources, than ones further away
  }
  return ACTION_RELEASE;
}

DispatcherAction Mesh::forwardMultipartDirect(Packet* pkt, uint32_t delay_millis) {
  if (pkt == NULL || pkt->payload_len < 1) {
    return ACTION_RELEASE;
  }

  uint8_t remaining = pkt->payload[0] >> 4;  // num of packets in this multipart sequence still to be sent
  uint8_t type = pkt->payload[0] & 0x0F;

  if (type == PAYLOAD_TYPE_ACK && pkt->payload_len >= 5) {    // a multipart ACK
    if (!_tables->wasSeen(pkt)) {   // don't retransmit this multipart transmission!
      Packet tmp;
      tmp.header = (pkt->header & ~(PH_TYPE_MASK << PH_TYPE_SHIFT)) | (PAYLOAD_TYPE_ACK << PH_TYPE_SHIFT);
      tmp.tx_radio = pkt->tx_radio;
      tmp.path_len = Packet::copyPath(tmp.path, pkt->path, pkt->path_len);
      tmp.payload_len = pkt->payload_len - 1;
      memcpy(tmp.payload, &pkt->payload[1], tmp.payload_len);
      removePathPrefix(&tmp, 1);
      if (routeDirectRecvAcks(&tmp, delay_millis + ((uint32_t)remaining + 1) * 300)) {
        _tables->markSeen(pkt);
      }
    }
  }
  return ACTION_RELEASE;
}

bool Mesh::routeDirectRecvAcks(Packet* packet, uint32_t delay_millis) {
  if (packet->isMarkedDoNotRetransmit()) return false;
  // Reserve the standalone ACK before allocating optional multipart copies.
  auto* standalone = createAck(packet->payload, packet->payload_len);
  if (!standalone) return false;
  bool queued = false;
  for (uint8_t extra = getExtraAckTransmitCount(); ; --extra) {
    auto* ack = extra ? createMultiAck(packet->payload, packet->payload_len, extra) : standalone;
    if (ack) {
      ack->radio_reply = false;
      ack->forwarded = true;
      ack->tx_radio = packet->tx_radio;
      ack->path_len = Packet::copyPath(ack->path, packet->path, packet->path_len);
      ack->header = (ack->header & ~PH_ROUTE_MASK) | ROUTE_TYPE_DIRECT;
      maybeScheduleDirectRetry(ack, 0);
      if (sendPacket(ack, 0, delay_millis)) {
        queued = true;
        delay_millis += 300;
      }
    }
    if (extra == 0) break;
  }
  return queued;
}

void Mesh::clearDirectRetrySlot(int idx) {
  const bool rebuild_timeout = _direct_retries[idx].active
      && _direct_retries[idx].waiting_final_echo
      && _direct_retries[idx].retry_at == _next_direct_retry_timeout;
  if (_direct_retries[idx].active && _direct_retries[idx].waiting_final_echo
      && _waiting_direct_retry_count > 0) {
    _waiting_direct_retry_count--;
  }
  if (_direct_retries[idx].active && _active_direct_retry_count > 0) {
    _active_direct_retry_count--;
  }
  memset(&_direct_retries[idx], 0, sizeof(_direct_retries[idx]));
  if (rebuild_timeout) rebuildNextDirectRetryTimeout();
}

void Mesh::retireDirectRetrySlot(int idx, bool delivered) {
  if (idx < 0 || idx >= TOTAL_DIRECT_RETRY_SLOTS || !_direct_retries[idx].active) {
    return;
  }

  Packet* retry = _direct_retries[idx].queued ? _direct_retries[idx].packet : NULL;
  cancelOutboundRadioRetry(retry ? retry : _direct_retries[idx].trigger_packet, delivered);
  if (retry != NULL && retry != getOutboundInFlight()) {
    for (int j = 0; j < _mgr->getOutboundTotal(); j++) {
      if (_mgr->getOutboundByIdx(j) != retry) continue;
      Packet* pending = _mgr->removeOutboundByIdx(j);
      if (pending != NULL) {
        _direct_retries[idx].packet = NULL;
        releasePacket(pending);
      }
      break;
    }
  }
  clearDirectRetrySlot(idx);
}

void Mesh::rebuildNextDirectRetryTimeout() {
  bool found = false;
  uint32_t shortest_delay = 0;
  const uint32_t now = _ms->getMillis();
  for (int i = 0; i < TOTAL_DIRECT_RETRY_SLOTS; i++) {
    if (!_direct_retries[i].active || !_direct_retries[i].waiting_final_echo) continue;
    int32_t signed_delay = (int32_t)(_direct_retries[i].retry_at - now);
    uint32_t delay = signed_delay > 0 ? (uint32_t)signed_delay : 0;
    if (!found || delay < shortest_delay) {
      shortest_delay = delay;
      _next_direct_retry_timeout = _direct_retries[i].retry_at;
      found = true;
    }
  }
  if (!found) _next_direct_retry_timeout = 0;
}

bool Mesh::usePassiveChannelCheck(const Packet* packet) const {
  if (_active_direct_retry_count != 0) {
    for (int i = 0; i < TOTAL_DIRECT_RETRY_SLOTS; i++) {
      if (_direct_retries[i].active && _direct_retries[i].queued
          && _direct_retries[i].packet == packet) {
        return true;
      }
    }
  }

  // Flood retries use the same receive-side cancellation as direct retries:
  // an overheard downstream forwarding echo removes the queued retry. Avoid
  // CAD here too, since restarting RX can hide that echo. The initial flood
  // has trigger_packet set but queued=false, so ordinary flood forwarding
  // continues to use the normal CAD check.
  if (_active_flood_retry_count != 0) {
    for (int i = 0; i < TOTAL_FLOOD_RETRY_SLOTS; i++) {
      if (_flood_retries[i].active && _flood_retries[i].queued
          && _flood_retries[i].packet == packet) {
        return true;
      }
    }
  }

  return false;
}

bool Mesh::getNextRetryWakeDelay(uint32_t& delay_millis) const {
  const uint32_t now = _ms->getMillis();
  bool found = false;
  uint32_t shortest_delay = 0;

  if (_waiting_direct_retry_count != 0) {
    int32_t signed_delay = (int32_t)(_next_direct_retry_timeout - now);
    shortest_delay = signed_delay > 0 ? (uint32_t)signed_delay : 0;
    found = true;
  }
  if (_waiting_flood_retry_count != 0) {
    int32_t signed_delay = (int32_t)(_next_flood_retry_timeout - now);
    uint32_t flood_delay = signed_delay > 0 ? (uint32_t)signed_delay : 0;
    if (!found || flood_delay < shortest_delay) shortest_delay = flood_delay;
    found = true;
  }

  if (found) delay_millis = shortest_delay;
  return found;
}

void Mesh::calculateDirectRetryKey(const Packet* packet, uint8_t* dest_key) const {
  uint8_t type = packet->getPayloadType();
  Utils::sha256(dest_key, MAX_HASH_SIZE, &type, 1, packet->payload, packet->payload_len);
}

bool Mesh::calculateTraceReplacementKey(const Packet* packet, uint8_t* dest_key) const {
  uint8_t hash_size, route_hops;
  if (packet == NULL || dest_key == NULL || !packet->isRouteDirect()
      || packet->getPayloadType() != PAYLOAD_TYPE_TRACE
      || !getTraceLayout(packet, hash_size, route_hops)) {
    return false;
  }

  uint8_t prefix[3] = {
    PAYLOAD_TYPE_TRACE,
    (uint8_t)(packet->path_len & 0xFF),
    (uint8_t)(packet->path_len >> 8)
  };
  // Ignore tag/auth (payload bytes 0..7), which change for a new request.
  // Keep flags, route, and current progress so an older trace that has already
  // advanced is not mistaken for the stale retry being replaced.
  Utils::sha256(dest_key, MAX_HASH_SIZE, prefix, sizeof(prefix),
                &packet->payload[8], packet->payload_len - 8);
  return true;
}

void Mesh::replaceQueuedTraceRetries(const Packet* packet) {
  uint8_t replacement_key[MAX_HASH_SIZE];
  if (!calculateTraceReplacementKey(packet, replacement_key)) return;

  int replacement_slot = -1;
  bool found_prior = false;
  for (int i = 0; i < TOTAL_DIRECT_RETRY_SLOTS; i++) {
    if (i / MAX_DIRECT_RETRY_SLOTS != packet->radio_profile) continue;
    if (!_direct_retries[i].active || _direct_retries[i].payload_type != PAYLOAD_TYPE_TRACE
        || memcmp(replacement_key, _direct_retries[i].trace_replacement_key, MAX_HASH_SIZE) != 0) {
      continue;
    }
    if (_direct_retries[i].trigger_packet == packet) {
      replacement_slot = i;
    } else {
      found_prior = true;
    }
  }

  if (!found_prior) return;

  for (int i = 0; i < TOTAL_DIRECT_RETRY_SLOTS; i++) {
    if (i / MAX_DIRECT_RETRY_SLOTS != packet->radio_profile) continue;
    if (i == replacement_slot || !_direct_retries[i].active
        || _direct_retries[i].payload_type != PAYLOAD_TYPE_TRACE
        || memcmp(replacement_key, _direct_retries[i].trace_replacement_key, MAX_HASH_SIZE) != 0) {
      continue;
    }
    retireDirectRetrySlot(i);
  }

  // An exact duplicate retry key, or a full retry table, can prevent the new
  // packet from reserving its slot before it is queued. The prior slots are now
  // gone, so register the successfully queued packet as the retry owner.
  if (replacement_slot < 0) {
    maybeScheduleDirectRetry(packet, getTraceDirectPriority(packet));
  }
}

bool Mesh::cancelDirectRetryOnEcho(const Packet* packet) {
  if (_active_direct_retry_count == 0) return false;

  uint8_t recv_key[MAX_HASH_SIZE];
  calculateDirectRetryKey(packet, recv_key);

  bool cleared = false;
  for (int i = 0; i < TOTAL_DIRECT_RETRY_SLOTS; i++) {
    if (i / MAX_DIRECT_RETRY_SLOTS != packet->radio_profile) continue;
    if (!_direct_retries[i].active || memcmp(recv_key, _direct_retries[i].retry_key, MAX_HASH_SIZE) != 0) {
      continue;
    }

    bool is_echo = _direct_retries[i].expect_path_growth
      ? packet->path_len > _direct_retries[i].progress_marker
      : packet->getPathHashCount() < _direct_retries[i].progress_marker;
    if (!is_echo) {
      continue;
    }

    if (_direct_retries[i].expect_path_growth) {
      uint8_t prefix_key[MAX_HASH_SIZE];
      calculateTracePrefixKey(packet, _direct_retries[i].progress_marker, prefix_key);
      if (memcmp(prefix_key, _direct_retries[i].trace_prefix_key, sizeof(prefix_key)) != 0) continue;
    } else if (_direct_retries[i].payload_type == PAYLOAD_TYPE_ACK
               || _direct_retries[i].payload_type == PAYLOAD_TYPE_MULTIPART) {
      const DirectRetryEntry& entry = _direct_retries[i];
      // ACKs can use different return routes. Only the next hop's exact
      // suffix confirms this send, and only after its first TX completed.
      if ((!entry.queued && !entry.waiting_final_echo)
          || packet->getPathHashSize() != entry.next_hop_hash_len
          || packet->getPathHashCount() + 1 != entry.progress_marker) continue;
      uint8_t suffix_key[MAX_HASH_SIZE];
      Utils::sha256(suffix_key, sizeof(suffix_key), packet->path, packet->getPathByteLen());
      if (memcmp(suffix_key, entry.ack_echo_path_key, sizeof(suffix_key)) != 0) continue;
    }

    int8_t echo_snr_x4 = packet->_snr;
    onDirectRetrySucceeded(_direct_retries[i].next_hop_hash, _direct_retries[i].next_hop_hash_len, echo_snr_x4);
    if (_direct_retries[i].queued || _direct_retries[i].waiting_final_echo) {
      if (_direct_retries[i].packet != NULL) {
        // Success quality comes from the received downstream echo, not the original upstream RX.
        _direct_retries[i].packet->_snr = echo_snr_x4;
      }
      uint32_t echo_millis = _direct_retries[i].echo_wait_started_at == 0
        ? 0
        : (uint32_t)(_ms->getMillis() - _direct_retries[i].echo_wait_started_at);
      uint8_t retry_attempt = _direct_retries[i].waiting_final_echo
        ? _direct_retries[i].retry_attempts_sent
        : _direct_retries[i].retry_attempts_sent + 1;
      onDirectRetryEvent("good", _direct_retries[i].packet, echo_millis, retry_attempt,
                         _direct_retries[i].next_hop_hash, _direct_retries[i].next_hop_hash_len,
                         _direct_retries[i].payload_type);
    } else {
      if (_direct_retries[i].trigger_packet != NULL) {
        _direct_retries[i].trigger_packet->_snr = echo_snr_x4;
      }
      uint32_t echo_millis = _direct_retries[i].echo_wait_started_at == 0
        ? 0
        : (uint32_t)(_ms->getMillis() - _direct_retries[i].echo_wait_started_at);
      onDirectRetryEvent("good", _direct_retries[i].trigger_packet, echo_millis, _direct_retries[i].retry_attempts_sent + 1,
                         _direct_retries[i].next_hop_hash, _direct_retries[i].next_hop_hash_len);
    }
    retireDirectRetrySlot(i, true);
    cleared = true;
  }

  return cleared;
}

Packet* Mesh::obtainRetryPacket() {
  // Leave room for RX and its ACK/reply even when outbound retries have high priority.
  return _mgr->getFreeCount() > _mgr->getRetryPacketReserve() ? obtainNewPacket() : nullptr;
}

void Mesh::armDirectRetryOnSendComplete(const Packet* packet) {
  if (_active_direct_retry_count == 0) return;

  for (int i = 0; i < TOTAL_DIRECT_RETRY_SLOTS; i++) {
    if (!_direct_retries[i].active) {
      continue;
    }

    if (_direct_retries[i].queued) {
      if (_direct_retries[i].packet == packet) {
        // The retry packet itself just finished transmitting; Dispatcher will release it after this hook.
        uint32_t elapsed_millis = _direct_retries[i].retry_started_at == 0
          ? 0
          : (uint32_t)(_ms->getMillis() - _direct_retries[i].retry_started_at);
        onDirectRetryEvent("resent", packet, elapsed_millis, _direct_retries[i].retry_attempts_sent + 1,
                           _direct_retries[i].next_hop_hash, _direct_retries[i].next_hop_hash_len);
        _direct_retries[i].echo_wait_started_at = _ms->getMillis();
        _direct_retries[i].retry_attempts_sent++;
        if (_direct_retries[i].final_hop_retry) {
          // The destination does not forward the packet, so no downstream echo
          // can confirm this hop. Send exactly one duplicate and finish without
          // treating the lack of an echo as a link failure.
          clearDirectRetrySlot(i);
          continue;
        }
        uint8_t max_attempts = getDirectRetryMaxAttempts(packet);
        if (max_attempts < 1) {
          max_attempts = 1;
        } else if (max_attempts > DIRECT_RETRY_MAX_ATTEMPTS_HARD_MAX) {
          max_attempts = DIRECT_RETRY_MAX_ATTEMPTS_HARD_MAX;
        }
        if (_direct_retries[i].retry_attempts_sent >= max_attempts) {
          // Dispatcher releases the retry packet after this hook. Keep only retry metadata
          // for the final echo window so pool exhaustion cannot force a premature failure.
          _direct_retries[i].packet = NULL;
          _direct_retries[i].retry_at = futureMillis(_direct_retries[i].retry_delay);
          _direct_retries[i].waiting_final_echo = true;
          if (_waiting_direct_retry_count == 0
              || (int32_t)(_direct_retries[i].retry_at - _next_direct_retry_timeout) < 0) {
            _next_direct_retry_timeout = _direct_retries[i].retry_at;
          }
          _waiting_direct_retry_count++;
          _direct_retries[i].queued = false;
          continue;
        }

        Packet* retry = obtainRetryPacket();
        if (retry == NULL) {
          onDirectRetryEvent("dropped_no_packet", packet, elapsed_millis, _direct_retries[i].retry_attempts_sent + 1,
                             _direct_retries[i].next_hop_hash, _direct_retries[i].next_hop_hash_len);
          onDirectRetryEvent("failure", packet, elapsed_millis, _direct_retries[i].retry_attempts_sent + 1,
                             _direct_retries[i].next_hop_hash, _direct_retries[i].next_hop_hash_len);
          clearDirectRetrySlot(i);
          continue;
        }

        *retry = *packet;
        retry->tx_cr = 0;
        uint8_t retry_attempt = _direct_retries[i].retry_attempts_sent + 1;
        configureDirectRetryPacket(retry, packet, retry_attempt);
        uint32_t retry_delay = getDirectRetryAttemptDelay(packet, _direct_retries[i].retry_attempts_sent);
        if (queueOutboundPacket(retry, _direct_retries[i].priority, retry_delay)) {
          _direct_retries[i].packet = retry;
          _direct_retries[i].retry_delay = retry_delay;
          _direct_retries[i].retry_at = futureMillis(retry_delay);
          _direct_retries[i].waiting_final_echo = false;
          onDirectRetryEvent("queued", retry, retry_delay, retry_attempt,
                             _direct_retries[i].next_hop_hash, _direct_retries[i].next_hop_hash_len);
        } else {
          onDirectRetryEvent("dropped_queue_full", retry, retry_delay, retry_attempt,
                             _direct_retries[i].next_hop_hash, _direct_retries[i].next_hop_hash_len);
          onDirectRetryEvent("failure", retry, elapsed_millis, retry_attempt,
                             _direct_retries[i].next_hop_hash, _direct_retries[i].next_hop_hash_len);
          releasePacket(retry);
          clearDirectRetrySlot(i);
        }
      }
      continue;
    }

    if (_direct_retries[i].trigger_packet != packet) {
      continue;
    }

    // Allocate the retry packet only after TX-complete so busy repeaters do not reserve pool slots early.
    Packet* retry = obtainRetryPacket();
    if (retry == NULL) {
      onDirectRetryEvent("dropped_no_packet", packet, _direct_retries[i].retry_delay, 1,
                         _direct_retries[i].next_hop_hash, _direct_retries[i].next_hop_hash_len);
      onDirectRetryEvent("failure", packet, 0, 1,
                         _direct_retries[i].next_hop_hash, _direct_retries[i].next_hop_hash_len);
      clearDirectRetrySlot(i);
      continue;
    }

    *retry = *packet;
    retry->tx_cr = 0;
    configureDirectRetryPacket(retry, packet, 1);

    // Start the echo wait only after the initial direct transmission actually completed.
    if (queueOutboundPacket(retry, _direct_retries[i].priority, _direct_retries[i].retry_delay)) {
      unsigned long now = _ms->getMillis();
      _direct_retries[i].packet = retry;
      _direct_retries[i].trigger_packet = NULL;
      _direct_retries[i].queued = true;
      _direct_retries[i].waiting_final_echo = false;
      _direct_retries[i].retry_at = futureMillis(_direct_retries[i].retry_delay);
      _direct_retries[i].retry_started_at = now;
      _direct_retries[i].echo_wait_started_at = now;
      onDirectRetryEvent("queued", retry, _direct_retries[i].retry_delay, 1,
                         _direct_retries[i].next_hop_hash, _direct_retries[i].next_hop_hash_len);
    } else {
      onDirectRetryEvent("dropped_queue_full", retry, _direct_retries[i].retry_delay, 1,
                         _direct_retries[i].next_hop_hash, _direct_retries[i].next_hop_hash_len);
      onDirectRetryEvent("failure", retry, 0, 1,
                         _direct_retries[i].next_hop_hash, _direct_retries[i].next_hop_hash_len);
      releasePacket(retry);
      clearDirectRetrySlot(i);
    }
  }
}

void Mesh::clearPendingDirectRetryOnSendFail(const Packet* packet) {
  if (_active_direct_retry_count == 0) return;

  for (int i = 0; i < TOTAL_DIRECT_RETRY_SLOTS; i++) {
    if (!_direct_retries[i].active) {
      continue;
    }

    if (_direct_retries[i].queued) {
      if (_direct_retries[i].packet == packet) {
        // The queued retry itself failed; Dispatcher will release it after this hook.
        onDirectRetryEvent("dropped_send_fail", packet, 0, _direct_retries[i].retry_attempts_sent + 1,
                           _direct_retries[i].next_hop_hash, _direct_retries[i].next_hop_hash_len);
        onDirectRetryEvent("failure", packet, 0, _direct_retries[i].retry_attempts_sent + 1,
                           _direct_retries[i].next_hop_hash, _direct_retries[i].next_hop_hash_len);
        clearDirectRetrySlot(i);
      }
      continue;
    }

    if (_direct_retries[i].trigger_packet == packet) {
      onDirectRetryEvent("dropped_send_fail", packet, 0, 1,
                         _direct_retries[i].next_hop_hash, _direct_retries[i].next_hop_hash_len);
      onDirectRetryEvent("failure", packet, 0, 1,
                         _direct_retries[i].next_hop_hash, _direct_retries[i].next_hop_hash_len);
      clearDirectRetrySlot(i);
    }
  }
}

bool Mesh::getDirectRetryTarget(const Packet* packet, const uint8_t*& next_hop_hash, uint8_t& next_hop_hash_len,
                                uint8_t& progress_marker, bool& expect_path_growth) const {
  switch (packet->getPayloadType()) {
    case PAYLOAD_TYPE_RAW_CUSTOM:
      if (!isTelemetryHistoryPayload(packet)) return false;
      // Telemetry uses the same shrinking-path echo as other direct packets.
      // Zero-hop sends have no forwarding echo and remain excluded below.
      // fall through
    case PAYLOAD_TYPE_ACK:
    case PAYLOAD_TYPE_PATH:
    case PAYLOAD_TYPE_REQ:
    case PAYLOAD_TYPE_RESPONSE:
    case PAYLOAD_TYPE_TXT_MSG:
    case PAYLOAD_TYPE_ANON_REQ:
      // Allow retries even when only one downstream hop remains so fixed direct paths
      // (e.g. remote admin/login over 2-hop chains) use the same retry policy.
      break;

    case PAYLOAD_TYPE_MULTIPART:
      if (packet->payload_len < 1 || (packet->payload[0] & 0x0F) != PAYLOAD_TYPE_ACK) {
        return false;
      }
      break;

    case PAYLOAD_TYPE_TRACE: {
      uint8_t hash_size, route_hops;
      if (!getTraceLayout(packet, hash_size, route_hops) || packet->path_len >= route_hops) {
        return false;
      }

      uint16_t offset = (uint16_t)packet->path_len * (uint16_t)hash_size;
      next_hop_hash = &packet->payload[9 + offset];
      next_hop_hash_len = hash_size;
      progress_marker = packet->path_len;
      expect_path_growth = true;
      return true;
    }

    default:
      return false;
  }

  if (packet->getPathHashCount() == 0) return false;
  next_hop_hash = packet->path;
  next_hop_hash_len = packet->getPathHashSize();
  progress_marker = packet->getPathHashCount();
  expect_path_growth = false;
  return true;
}

bool Mesh::canDecodeDirectPayloadForSelf(const Packet* packet) {
  if (packet == NULL || !packet->isRouteDirect() || packet->getPathHashCount() == 0 || packet->payload_len < 1) {
    return false;
  }
  return hasValidPersonalMAC(packet);
}

bool Mesh::hasValidPersonalMAC(const Packet* packet) {
  switch (packet->getPayloadType()) {
    case PAYLOAD_TYPE_PATH:
    case PAYLOAD_TYPE_REQ:
    case PAYLOAD_TYPE_RESPONSE:
    case PAYLOAD_TYPE_TXT_MSG: {
      if (!hasValidEncryptedPayloadLength(packet->payload_len, 2)) {
        return false;
      }

      int i = 0;
      uint8_t dest_hash = packet->payload[i++];
      uint8_t src_hash = packet->payload[i++];
      if (!self_id.isHashMatch(&dest_hash)) {
        return false;
      }

      int num = searchPeersByHash(&src_hash);
      for (int j = 0; j < num; j++) {
        uint8_t secret[PUB_KEY_SIZE];
        getPeerSharedSecret(secret, j);

        if (Utils::verifyMAC(secret, &packet->payload[i], packet->payload_len - i)) {
          return true;
        }
      }
      return false;
    }

    case PAYLOAD_TYPE_ANON_REQ: {
      if (!hasValidEncryptedPayloadLength(packet->payload_len, 1 + PUB_KEY_SIZE)) {
        return false;
      }

      int i = 0;
      uint8_t dest_hash = packet->payload[i++];
      if (!self_id.isHashMatch(&dest_hash)) {
        return false;
      }

      Identity sender(&packet->payload[i]);
      i += PUB_KEY_SIZE;

      uint8_t secret[PUB_KEY_SIZE];
      self_id.calcSharedSecret(secret, sender);

      return Utils::verifyMAC(secret, &packet->payload[i], packet->payload_len - i);
    }

    default:
      return false;
  }
}

void Mesh::maybeScheduleDirectRetry(const Packet* packet, uint8_t priority, bool final_hop_retry) {
  const uint8_t* next_hop_hash = NULL;
  uint8_t next_hop_hash_len = 0;
  uint8_t progress_marker = 0;
  bool expect_path_growth = false;
  if (final_hop_retry) {
    if (packet == NULL || !packet->isRouteDirect()
        || packet->getPayloadType() != PAYLOAD_TYPE_TXT_MSG
        || packet->getPathHashCount() != 0 || packet->payload_len < 2 + CIPHER_MAC_SIZE
        || !allowDirectRetry(packet, NULL, 0)) {
      return;
    }
    // The encrypted payload exposes only the destination hash to a relay. Keep
    // it for diagnostics, but do not apply recent-repeater/SNR eligibility to
    // the destination itself.
    next_hop_hash = packet->payload;
    next_hop_hash_len = 1;
  } else if (!getDirectRetryTarget(packet, next_hop_hash, next_hop_hash_len,
                                   progress_marker, expect_path_growth)
             || !allowDirectRetry(packet, next_hop_hash, next_hop_hash_len)) {
    return;
  }

  uint8_t retry_key[MAX_HASH_SIZE];
  calculateDirectRetryKey(packet, retry_key);
  uint8_t trace_replacement_key[MAX_HASH_SIZE] = { 0 };
  bool has_trace_replacement_key = calculateTraceReplacementKey(packet, trace_replacement_key);
  for (int i = 0; i < TOTAL_DIRECT_RETRY_SLOTS; i++) {
    if (i / MAX_DIRECT_RETRY_SLOTS != packet->radio_profile) continue;
    if (_direct_retries[i].active
        && memcmp(retry_key, _direct_retries[i].retry_key, MAX_HASH_SIZE) == 0) {
      return;  // the normal direct send still happens, but only one retry sequence owns this logical packet
    }
  }

  int slot_idx = -1;
  for (int i = 0; i < TOTAL_DIRECT_RETRY_SLOTS; i++) {
    if (i / MAX_DIRECT_RETRY_SLOTS != packet->radio_profile) continue;
    if (!_direct_retries[i].active) {
      slot_idx = i;
      break;
    }
  }
  if (slot_idx < 0) {
    if (has_trace_replacement_key) {
      for (int i = 0; i < TOTAL_DIRECT_RETRY_SLOTS; i++) {
        if (i / MAX_DIRECT_RETRY_SLOTS != packet->radio_profile) continue;
        if (_direct_retries[i].active && _direct_retries[i].payload_type == PAYLOAD_TYPE_TRACE
            && memcmp(trace_replacement_key, _direct_retries[i].trace_replacement_key,
                      MAX_HASH_SIZE) == 0) {
          // The post-queue hook will retire this older matching TRACE and use
          // the slot for the successfully queued replacement.
          return;
        }
      }
    }
    onDirectRetryEvent("dropped_no_slot", packet, 0, 0, next_hop_hash, next_hop_hash_len);
    onDirectRetryEvent("failure", packet, 0, 0, next_hop_hash, next_hop_hash_len);
    return;
  }

  // Only store retry metadata here; allocate the retry packet after the initial TX really completes.
  uint32_t retry_delay = getDirectRetryAttemptDelay(packet, 0);
  DirectRetryEntry& entry = _direct_retries[slot_idx];
  memset(&entry, 0, sizeof(entry));
  memcpy(entry.retry_key, retry_key, sizeof(retry_key));
  memcpy(entry.trace_replacement_key, trace_replacement_key,
         sizeof(trace_replacement_key));
  entry.trigger_packet = const_cast<Packet*>(packet);
  entry.retry_delay = retry_delay;
  memcpy(entry.next_hop_hash, next_hop_hash, next_hop_hash_len);
  entry.next_hop_hash_len = next_hop_hash_len;
  entry.payload_type = packet->getPayloadType();
  entry.priority = priority;
  entry.progress_marker = progress_marker;
  entry.expect_path_growth = expect_path_growth;
  if (expect_path_growth) {
    calculateTracePrefixKey(packet, progress_marker, entry.trace_prefix_key);
  } else if (entry.payload_type == PAYLOAD_TYPE_ACK || entry.payload_type == PAYLOAD_TYPE_MULTIPART) {
    Utils::sha256(entry.ack_echo_path_key, MAX_HASH_SIZE, packet->path + next_hop_hash_len,
                  packet->getPathByteLen() - next_hop_hash_len);
  }
  entry.final_hop_retry = final_hop_retry;
  entry.active = true;
  _active_direct_retry_count++;
}

void Mesh::clearFloodRetrySlot(int idx) {
  const bool rebuild_timeout = _flood_retries[idx].active
      && _flood_retries[idx].waiting_final_echo
      && _flood_retries[idx].retry_at == _next_flood_retry_timeout;
  if (_flood_retries[idx].active) {
    if (_active_flood_retry_count > 0) {
      _active_flood_retry_count--;
    }
    if (_flood_retries[idx].waiting_final_echo && _waiting_flood_retry_count > 0) {
      _waiting_flood_retry_count--;
    }
    onFloodRetrySlotReleased(_flood_retries[idx].retry_key, idx / MAX_FLOOD_RETRY_SLOTS);
  }
  if (_flood_retries[idx].waiting_final_echo && _flood_retries[idx].packet != NULL) {
    releasePacket(_flood_retries[idx].packet);
  }
  memset(&_flood_retries[idx], 0, sizeof(_flood_retries[idx]));
  if (rebuild_timeout) rebuildNextFloodRetryTimeout();
}

void Mesh::retireFloodRetrySlot(int idx, bool delivered) {
  if (idx < 0 || idx >= TOTAL_FLOOD_RETRY_SLOTS || !_flood_retries[idx].active) {
    return;
  }

  Packet* retry = _flood_retries[idx].queued ? _flood_retries[idx].packet : NULL;
  cancelOutboundRadioRetry(retry ? retry : _flood_retries[idx].trigger_packet, delivered);
  if (retry != NULL && retry != getOutboundInFlight()) {
    for (int j = 0; j < _mgr->getOutboundTotal(); j++) {
      if (_mgr->getOutboundByIdx(j) != retry) continue;
      Packet* pending = _mgr->removeOutboundByIdx(j);
      if (pending != NULL) {
        _flood_retries[idx].packet = NULL;
        releasePacket(pending);
      }
      break;
    }
  }
  clearFloodRetrySlot(idx);
}

void Mesh::replaceQueuedSelfAdvertRetries(const Packet* packet) {
  if (packet == NULL || !packet->isRouteFlood() || !isSelfOriginAdvert(packet)) {
    return;
  }

  int replacement_slot = -1;
  bool found_prior = false;
  for (int i = 0; i < TOTAL_FLOOD_RETRY_SLOTS; i++) {
    if (i / MAX_FLOOD_RETRY_SLOTS != packet->radio_profile) continue;
    if (!_flood_retries[i].active
        || !_flood_retries[i].self_advert) {
      continue;
    }
    if (_flood_retries[i].trigger_packet == packet) {
      replacement_slot = i;
    } else {
      found_prior = true;
    }
  }

  if (!found_prior) return;

  for (int i = 0; i < TOTAL_FLOOD_RETRY_SLOTS; i++) {
    if (i / MAX_FLOOD_RETRY_SLOTS != packet->radio_profile) continue;
    if (i == replacement_slot || !_flood_retries[i].active
        || !_flood_retries[i].self_advert) {
      continue;
    }
    retireFloodRetrySlot(i);
  }

  // A full retry table or an identical retry key can prevent the new advert
  // from reserving a slot before it enters the outbound queue. Older advert
  // retries are gone now, so let the successfully queued advert take over.
  if (replacement_slot < 0) {
    maybeScheduleFloodRetry(packet, 3);
  }
}

void Mesh::rebuildNextFloodRetryTimeout() {
  bool found = false;
  uint32_t shortest_delay = 0;
  const uint32_t now = _ms->getMillis();
  for (int i = 0; i < TOTAL_FLOOD_RETRY_SLOTS; i++) {
    if (!_flood_retries[i].active || !_flood_retries[i].waiting_final_echo) continue;
    int32_t signed_delay = (int32_t)(_flood_retries[i].retry_at - now);
    uint32_t delay = signed_delay > 0 ? (uint32_t)signed_delay : 0;
    if (!found || delay < shortest_delay) {
      shortest_delay = delay;
      _next_flood_retry_timeout = _flood_retries[i].retry_at;
      found = true;
    }
  }
  if (!found) _next_flood_retry_timeout = 0;
}

void Mesh::cancelAllDirectRetries() {
  if (_active_direct_retry_count == 0) return;

  for (int i = 0; i < TOTAL_DIRECT_RETRY_SLOTS; i++) {
    if (!_direct_retries[i].active) continue;
    retireDirectRetrySlot(i);
  }
}

void Mesh::cancelAllFloodRetries() {
  if (_active_flood_retry_count == 0) return;

  for (int i = 0; i < TOTAL_FLOOD_RETRY_SLOTS; i++) {
    if (!_flood_retries[i].active) continue;
    retireFloodRetrySlot(i);
  }
}

bool Mesh::cancelActiveRetries(const uint8_t retry_key[MAX_HASH_SIZE]) {
  if (retry_key == NULL || (_active_direct_retry_count == 0 && _active_flood_retry_count == 0)) {
    return false;
  }

  uint8_t key[MAX_HASH_SIZE];
  memcpy(key, retry_key, sizeof(key));  // tolerate callers passing storage owned by a retry slot
  bool cancelled = false;
  for (int i = 0; i < TOTAL_DIRECT_RETRY_SLOTS; i++) {
    if (!_direct_retries[i].active
        || memcmp(key, _direct_retries[i].retry_key, MAX_HASH_SIZE) != 0) {
      continue;
    }

    retireDirectRetrySlot(i);
    cancelled = true;
  }

  for (int i = 0; i < TOTAL_FLOOD_RETRY_SLOTS; i++) {
    if (!_flood_retries[i].active
        || memcmp(key, _flood_retries[i].retry_key, MAX_HASH_SIZE) != 0) {
      continue;
    }

    retireFloodRetrySlot(i);
    cancelled = true;
  }

  return cancelled;
}

bool Mesh::cancelActiveMessageRetries(const uint8_t message_key[MAX_HASH_SIZE],
                                      uint32_t message_timestamp) {
  if (message_key == NULL) return false;
  uint8_t key[MAX_HASH_SIZE];
  memcpy(key, message_key, sizeof(key));
  bool cancelled = false;
  for (int i = 0; i < TOTAL_DIRECT_RETRY_SLOTS; i++) {
    if (_direct_retries[i].active && _direct_retries[i].has_message_replacement_key
        && _direct_retries[i].message_timestamp == message_timestamp
        && memcmp(key, _direct_retries[i].message_replacement_key, sizeof(key)) == 0) {
      retireDirectRetrySlot(i); cancelled = true;
    }
  }
  for (int i = 0; i < TOTAL_FLOOD_RETRY_SLOTS; i++) {
    if (_flood_retries[i].active && _flood_retries[i].has_message_replacement_key
        && _flood_retries[i].message_timestamp == message_timestamp
        && memcmp(key, _flood_retries[i].message_replacement_key, sizeof(key)) == 0) {
      retireFloodRetrySlot(i); cancelled = true;
    }
  }
  return cancelled;
}

void Mesh::replaceActiveRetries(const Packet* replacement_packet,
                                const uint8_t retry_key[MAX_HASH_SIZE]) {
  cancelActiveRetries(retry_key);
  if (replacement_packet == NULL) return;

  if (replacement_packet->isRouteDirect()) {
    uint8_t priority;
    if (replacement_packet->getPayloadType() == PAYLOAD_TYPE_TRACE) {
      priority = getTraceDirectPriority(replacement_packet);
    } else {
      priority = replacement_packet->getPayloadType() == PAYLOAD_TYPE_PATH ? 1 : 0;
    }
    maybeScheduleDirectRetry(replacement_packet, priority);
  } else if (replacement_packet->isRouteFlood()) {
    uint8_t priority;
    if (replacement_packet->getPayloadType() == PAYLOAD_TYPE_PATH) {
      priority = 2;
    } else if (replacement_packet->getPayloadType() == PAYLOAD_TYPE_ADVERT) {
      priority = 3;
    } else {
      priority = 1;
    }
    maybeScheduleFloodRetry(replacement_packet, priority);
  }
}

void Mesh::replaceActiveMessageRetries(
    const Packet* replacement_packet,
    const uint8_t message_key[MAX_HASH_SIZE], uint32_t message_timestamp) {
  if (replacement_packet == NULL || message_key == NULL
      || replacement_packet->getPayloadType() != PAYLOAD_TYPE_TXT_MSG) {
    return;
  }

  int replacement_direct_slot = -1;
  int replacement_flood_slot = -1;
  bool found_prior = false;

  for (int i = 0; i < TOTAL_DIRECT_RETRY_SLOTS; i++) {
    if (i / MAX_DIRECT_RETRY_SLOTS != replacement_packet->radio_profile) continue;
    if (!_direct_retries[i].active) continue;
    if (_direct_retries[i].trigger_packet == replacement_packet) {
      replacement_direct_slot = i;
      continue;
    }
    if (_direct_retries[i].has_message_replacement_key
        && _direct_retries[i].message_timestamp != message_timestamp
        && memcmp(_direct_retries[i].message_replacement_key, message_key,
                  MAX_HASH_SIZE) == 0) {
      found_prior = true;
    }
  }
  for (int i = 0; i < TOTAL_FLOOD_RETRY_SLOTS; i++) {
    if (i / MAX_FLOOD_RETRY_SLOTS != replacement_packet->radio_profile) continue;
    if (!_flood_retries[i].active) continue;
    if (_flood_retries[i].trigger_packet == replacement_packet) {
      replacement_flood_slot = i;
      continue;
    }
    if (_flood_retries[i].has_message_replacement_key
        && _flood_retries[i].message_timestamp != message_timestamp
        && memcmp(_flood_retries[i].message_replacement_key, message_key,
                  MAX_HASH_SIZE) == 0) {
      found_prior = true;
    }
  }

  if (found_prior) {
    for (int i = 0; i < TOTAL_DIRECT_RETRY_SLOTS; i++) {
    if (i / MAX_DIRECT_RETRY_SLOTS != replacement_packet->radio_profile) continue;
      if (i == replacement_direct_slot || !_direct_retries[i].active
          || !_direct_retries[i].has_message_replacement_key
          || _direct_retries[i].message_timestamp == message_timestamp
          || memcmp(_direct_retries[i].message_replacement_key, message_key,
                    MAX_HASH_SIZE) != 0) {
        continue;
      }
      retireDirectRetrySlot(i);
    }
    for (int i = 0; i < TOTAL_FLOOD_RETRY_SLOTS; i++) {
    if (i / MAX_FLOOD_RETRY_SLOTS != replacement_packet->radio_profile) continue;
      if (i == replacement_flood_slot || !_flood_retries[i].active
          || !_flood_retries[i].has_message_replacement_key
          || _flood_retries[i].message_timestamp == message_timestamp
          || memcmp(_flood_retries[i].message_replacement_key, message_key,
                    MAX_HASH_SIZE) != 0) {
        continue;
      }
      retireFloodRetrySlot(i);
    }

    // A full retry table may have prevented the replacement from reserving a
    // slot before it was queued. The matching stale slots are free now.
    if (replacement_direct_slot < 0 && replacement_flood_slot < 0) {
      if (replacement_packet->isRouteDirect()) {
        maybeScheduleDirectRetry(replacement_packet, 0);
      } else if (replacement_packet->isRouteFlood()) {
        maybeScheduleFloodRetry(replacement_packet, 1);
      }
    }
  }

  // Locate a slot registered above when a full table initially rejected the
  // new packet. If no slot exists, the role's ordinary retry policy declined
  // this message and there is no retry state to tag.
  if (replacement_direct_slot < 0 && replacement_flood_slot < 0) {
    for (int i = 0; i < TOTAL_DIRECT_RETRY_SLOTS; i++) {
    if (i / MAX_DIRECT_RETRY_SLOTS != replacement_packet->radio_profile) continue;
      if (_direct_retries[i].active
          && _direct_retries[i].trigger_packet == replacement_packet) {
        replacement_direct_slot = i;
        break;
      }
    }
    if (replacement_direct_slot < 0) {
      for (int i = 0; i < TOTAL_FLOOD_RETRY_SLOTS; i++) {
    if (i / MAX_FLOOD_RETRY_SLOTS != replacement_packet->radio_profile) continue;
        if (_flood_retries[i].active
            && _flood_retries[i].trigger_packet == replacement_packet) {
          replacement_flood_slot = i;
          break;
        }
      }
    }
  }

  if (replacement_direct_slot >= 0) {
    DirectRetryEntry& entry = _direct_retries[replacement_direct_slot];
    memcpy(entry.message_replacement_key, message_key, MAX_HASH_SIZE);
    entry.message_timestamp = message_timestamp;
    entry.has_message_replacement_key = true;
  } else if (replacement_flood_slot >= 0) {
    FloodRetryEntry& entry = _flood_retries[replacement_flood_slot];
    memcpy(entry.message_replacement_key, message_key, MAX_HASH_SIZE);
    entry.message_timestamp = message_timestamp;
    entry.has_message_replacement_key = true;
  }
}

bool Mesh::hasActiveRetries(const uint8_t retry_key[MAX_HASH_SIZE]) const {
  if (retry_key == NULL || (_active_direct_retry_count == 0 && _active_flood_retry_count == 0)) {
    return false;
  }

  for (int i = 0; i < TOTAL_DIRECT_RETRY_SLOTS; i++) {
    if (_direct_retries[i].active
        && memcmp(retry_key, _direct_retries[i].retry_key, MAX_HASH_SIZE) == 0) {
      return true;
    }
  }
  for (int i = 0; i < TOTAL_FLOOD_RETRY_SLOTS; i++) {
    if (_flood_retries[i].active
        && memcmp(retry_key, _flood_retries[i].retry_key, MAX_HASH_SIZE) == 0) {
      return true;
    }
  }
  return false;
}

bool Mesh::isFloodRetryEchoTarget(const Packet* packet, uint8_t progress_marker) const {
  return packet->isRouteFlood() && packet->getPathHashCount() > progress_marker;
}

bool Mesh::getRecentAdvertTimestamp(const Packet* packet, uint32_t& timestamp) const {
  if (packet == NULL || packet->getPayloadType() != PAYLOAD_TYPE_ADVERT
      || packet->payload_len < PUB_KEY_SIZE + sizeof(timestamp) + SIGNATURE_SIZE) {
    return false;
  }
  memcpy(&timestamp, &packet->payload[PUB_KEY_SIZE], sizeof(timestamp));
  return isRecentAdvertTimestamp(timestamp);
}

bool Mesh::isRecentAdvertTimestamp(uint32_t timestamp) const {
  uint32_t now = _rtc->getCurrentTime();
  return now >= timestamp && now - timestamp < RECENT_ADVERT_MAX_AGE_SECONDS;
}

void Mesh::watchForwardedAdvertEcho(const Packet* packet) {
  if (packet == NULL || !packet->isRouteFlood() || packet->getPathHashCount() == 0) {
    return;
  }

  uint32_t advert_timestamp;
  if (!getRecentAdvertTimestamp(packet, advert_timestamp)) {
    return;
  }

  uint8_t packet_hash[MAX_HASH_SIZE];
  packet->calculatePacketHash(packet_hash);
  uint32_t now_millis = _ms->getMillis();
  int slot_idx = -1;
  for (int i = 0; i < MAX_RECENT_ADVERT_ECHOS; i++) {
    RecentAdvertEchoEntry& entry = _recent_advert_echoes[i];
    if (entry.valid && entry.radio_profile == packet->radio_profile
        && entry.radio_generation == packet->radio_generation
        && memcmp(entry.packet_hash, packet_hash, MAX_HASH_SIZE) == 0) {
      if (entry.confirmed) {
        return;
      }
      slot_idx = i;
      break;
    }
    bool expired = entry.valid
        && ((entry.confirmed && !isRecentAdvertTimestamp(entry.advert_timestamp))
            || (!entry.confirmed
                && (uint32_t)(now_millis - entry.watch_started_at)
                    > FORWARDED_ADVERT_ECHO_WATCH_MS));
    if (slot_idx < 0 && (!entry.valid || expired)) {
      slot_idx = i;
    }
  }
  if (slot_idx < 0) {
    slot_idx = _next_recent_advert_echo;
  }
  _next_recent_advert_echo = (slot_idx + 1) % MAX_RECENT_ADVERT_ECHOS;

  RecentAdvertEchoEntry& entry = _recent_advert_echoes[slot_idx];
  memcpy(entry.packet_hash, packet_hash, sizeof(entry.packet_hash));
  entry.advert_timestamp = advert_timestamp;
  entry.watch_started_at = now_millis;
  entry.progress_marker = packet->getPathHashCount();
  entry.radio_profile = packet->radio_profile;
  entry.radio_generation = packet->radio_generation;
  entry.confirmed = false;
  entry.valid = true;
}

void Mesh::observeForwardedAdvertEcho(const Packet* packet) {
  if (packet == NULL || !packet->isRouteFlood()) {
    return;
  }

  uint32_t advert_timestamp;
  if (!getRecentAdvertTimestamp(packet, advert_timestamp)) {
    return;
  }

  uint8_t packet_hash[MAX_HASH_SIZE];
  packet->calculatePacketHash(packet_hash);
  uint32_t now_millis = _ms->getMillis();
  for (int i = 0; i < MAX_RECENT_ADVERT_ECHOS; i++) {
    RecentAdvertEchoEntry& entry = _recent_advert_echoes[i];
    if (!entry.valid || entry.confirmed || entry.radio_profile != packet->radio_profile
        || entry.radio_generation != packet->radio_generation
        || memcmp(entry.packet_hash, packet_hash, MAX_HASH_SIZE) != 0) {
      continue;
    }
    if ((uint32_t)(now_millis - entry.watch_started_at) > FORWARDED_ADVERT_ECHO_WATCH_MS) {
      entry.valid = false;
      continue;
    }
    // The exact advert payload is the identity. It may return through a
    // different branch; a longer path still proves a downstream copy exists.
    if (entry.advert_timestamp == advert_timestamp
        && packet->getPathHashCount() > entry.progress_marker) {
      entry.confirmed = true;
      return;
    }
  }
}

bool Mesh::shouldSuppressEchoedAdvertForward(const Packet* packet) const {
  if (packet == NULL || !packet->isRouteFlood()) {
    return false;
  }

  uint32_t advert_timestamp;
  if (!getRecentAdvertTimestamp(packet, advert_timestamp)) {
    return false;
  }

  uint8_t packet_hash[MAX_HASH_SIZE];
  packet->calculatePacketHash(packet_hash);
  for (int i = 0; i < MAX_RECENT_ADVERT_ECHOS; i++) {
    const RecentAdvertEchoEntry& entry = _recent_advert_echoes[i];
    if (entry.valid && entry.confirmed && entry.advert_timestamp == advert_timestamp
        && entry.radio_profile == packet->radio_profile
        && entry.radio_generation == packet->radio_generation
        && memcmp(entry.packet_hash, packet_hash, MAX_HASH_SIZE) == 0) {
      return true;
    }
  }
  return false;
}

bool Mesh::cancelFloodRetryOnEcho(const Packet* packet) {
  if (_active_flood_retry_count == 0) return false;

  uint8_t recv_key[MAX_HASH_SIZE];
  packet->calculatePacketHash(recv_key);

  bool cleared = false;
  for (int i = 0; i < TOTAL_FLOOD_RETRY_SLOTS; i++) {
    if (i / MAX_FLOOD_RETRY_SLOTS != packet->radio_profile) continue;
    if (!_flood_retries[i].active || memcmp(recv_key, _flood_retries[i].retry_key, MAX_HASH_SIZE) != 0) {
      continue;
    }
    if (!isFloodRetryEchoTarget(packet, _flood_retries[i].progress_marker)) {
      continue;
    }

    uint32_t echo_millis = _flood_retries[i].retry_started_at == 0
      ? 0
      : (uint32_t)(_ms->getMillis() - _flood_retries[i].retry_started_at);
    uint8_t retry_attempt = _flood_retries[i].waiting_final_echo
      ? _flood_retries[i].retry_attempts_sent
      : _flood_retries[i].retry_attempts_sent + 1;
    onFloodRetryEvent("good", packet, echo_millis, retry_attempt);

    retireFloodRetrySlot(i, true);
    cleared = true;
  }

  return cleared;
}

void Mesh::armFloodRetryOnSendComplete(const Packet* packet) {
  if (_active_flood_retry_count == 0) return;

  for (int i = 0; i < TOTAL_FLOOD_RETRY_SLOTS; i++) {
    if (!_flood_retries[i].active) {
      continue;
    }

    if (_flood_retries[i].queued) {
      if (_flood_retries[i].packet != packet) {
        continue;
      }

      uint32_t elapsed_millis = _flood_retries[i].retry_started_at == 0
        ? 0
        : (uint32_t)(_ms->getMillis() - _flood_retries[i].retry_started_at);
      onFloodRetryEvent("resent", packet, elapsed_millis, _flood_retries[i].retry_attempts_sent + 1);
      _flood_retries[i].retry_attempts_sent++;

      uint8_t max_attempts = getEligibleFloodRetryMaxAttempts(packet);
      if (max_attempts == 0) {
        clearFloodRetrySlot(i);
        continue;
      }
      if (_flood_retries[i].retry_attempts_sent >= max_attempts) {
        // Dispatcher releases the transmitted packet after this hook. Keep only
        // retry metadata during the final echo window so RX retains the pool slot.
        _flood_retries[i].packet = NULL;
        _flood_retries[i].retry_at = futureMillis(_flood_retries[i].retry_delay);
        _flood_retries[i].waiting_final_echo = true;
        if (_waiting_flood_retry_count == 0
            || (int32_t)(_flood_retries[i].retry_at - _next_flood_retry_timeout) < 0) {
          _next_flood_retry_timeout = _flood_retries[i].retry_at;
        }
        _waiting_flood_retry_count++;
        _flood_retries[i].queued = false;
        continue;
      }

      Packet* retry = obtainRetryPacket();
      if (retry == NULL) {
        onFloodRetryEvent("dropped_no_packet", packet, elapsed_millis, _flood_retries[i].retry_attempts_sent + 1);
        onFloodRetryEvent("failure", packet, elapsed_millis, _flood_retries[i].retry_attempts_sent + 1);
        clearFloodRetrySlot(i);
        continue;
      }

      *retry = *packet;
      configureFloodRetryPacket(retry, packet, _flood_retries[i].retry_attempts_sent + 1);
      uint32_t retry_delay = getFloodRetryAttemptDelay(packet, _flood_retries[i].retry_attempts_sent);
      if (queueOutboundPacket(retry, _flood_retries[i].priority, retry_delay)) {
        _flood_retries[i].packet = retry;
        _flood_retries[i].retry_delay = retry_delay;
        _flood_retries[i].retry_at = futureMillis(retry_delay);
        _flood_retries[i].retry_started_at = _ms->getMillis();
        _flood_retries[i].waiting_final_echo = false;
        onFloodRetryEvent("queued", retry, retry_delay, _flood_retries[i].retry_attempts_sent + 1);
      } else {
        onFloodRetryEvent("dropped_queue_full", retry, retry_delay, _flood_retries[i].retry_attempts_sent + 1);
        onFloodRetryEvent("failure", retry, elapsed_millis, _flood_retries[i].retry_attempts_sent + 1);
        releasePacket(retry);
        clearFloodRetrySlot(i);
      }
      continue;
    }

    if (_flood_retries[i].trigger_packet != packet) {
      continue;
    }

    if (getEligibleFloodRetryMaxAttempts(packet) == 0) {
      clearFloodRetrySlot(i);
      continue;
    }

    Packet* retry = obtainRetryPacket();
    if (retry == NULL) {
      onFloodRetryEvent("dropped_no_packet", packet, _flood_retries[i].retry_delay, 1);
      onFloodRetryEvent("failure", packet, 0, 1);
      clearFloodRetrySlot(i);
      continue;
    }

    *retry = *packet;
    configureFloodRetryPacket(retry, packet, 1);
    if (queueOutboundPacket(retry, _flood_retries[i].priority, _flood_retries[i].retry_delay)) {
      unsigned long now = _ms->getMillis();
      _flood_retries[i].packet = retry;
      _flood_retries[i].trigger_packet = NULL;
      _flood_retries[i].queued = true;
      _flood_retries[i].waiting_final_echo = false;
      _flood_retries[i].retry_at = futureMillis(_flood_retries[i].retry_delay);
      _flood_retries[i].retry_started_at = now;
      onFloodRetryEvent("queued", retry, _flood_retries[i].retry_delay, 1);
    } else {
      onFloodRetryEvent("dropped_queue_full", retry, _flood_retries[i].retry_delay, 1);
      onFloodRetryEvent("failure", retry, 0, 1);
      releasePacket(retry);
      clearFloodRetrySlot(i);
    }
  }
}

void Mesh::clearPendingFloodRetryOnSendFail(const Packet* packet) {
  if (_active_flood_retry_count == 0) return;

  for (int i = 0; i < TOTAL_FLOOD_RETRY_SLOTS; i++) {
    if (!_flood_retries[i].active) {
      continue;
    }

    if (_flood_retries[i].queued) {
      if (_flood_retries[i].packet == packet) {
        onFloodRetryEvent("dropped_send_fail", packet, 0, _flood_retries[i].retry_attempts_sent + 1);
        onFloodRetryEvent("failure", packet, 0, _flood_retries[i].retry_attempts_sent + 1);
        clearFloodRetrySlot(i);
      }
      continue;
    }

    if (_flood_retries[i].trigger_packet == packet) {
      onFloodRetryEvent("dropped_send_fail", packet, 0, 1);
      onFloodRetryEvent("failure", packet, 0, 1);
      clearFloodRetrySlot(i);
    }
  }
}

void Mesh::maybeScheduleFloodRetry(const Packet* packet, uint8_t priority) {
  if (packet == NULL || !packet->isRouteFlood()) {
    return;
  }

  // Keep all count/type/path gates in one check, which is also reused when a
  // delayed retry reaches the radio so a newly disabled retry stays disabled.
  if (getEligibleFloodRetryMaxAttempts(packet) == 0) {
    return;
  }

  uint8_t retry_key[MAX_HASH_SIZE];
  packet->calculatePacketHash(retry_key);
  for (int i = 0; i < TOTAL_FLOOD_RETRY_SLOTS; i++) {
    if (i / MAX_FLOOD_RETRY_SLOTS != packet->radio_profile) continue;
    if (_flood_retries[i].active
        && memcmp(retry_key, _flood_retries[i].retry_key, MAX_HASH_SIZE) == 0) {
      return;  // the normal flood still sends, but only one retry sequence owns this logical packet
    }
  }

  int slot_idx = -1;
  for (int i = 0; i < TOTAL_FLOOD_RETRY_SLOTS; i++) {
    if (i / MAX_FLOOD_RETRY_SLOTS != packet->radio_profile) continue;
    if (!_flood_retries[i].active) {
      slot_idx = i;
      break;
    }
  }
  if (slot_idx < 0) {
    onFloodRetryEvent("dropped_no_slot", packet, 0, 0);
    onFloodRetryEvent("failure", packet, 0, 0);
    return;
  }

  if (!prepareFloodRetry(packet)) {
    return;
  }

  uint32_t retry_delay = getFloodRetryAttemptDelay(packet, 0);
  memcpy(_flood_retries[slot_idx].retry_key, retry_key, sizeof(retry_key));
  _flood_retries[slot_idx].packet = NULL;
  _flood_retries[slot_idx].trigger_packet = const_cast<Packet*>(packet);
  _flood_retries[slot_idx].retry_started_at = 0;
  _flood_retries[slot_idx].retry_at = 0;
  _flood_retries[slot_idx].retry_delay = retry_delay;
  _flood_retries[slot_idx].retry_attempts_sent = 0;
  _flood_retries[slot_idx].priority = priority;
  _flood_retries[slot_idx].progress_marker = packet->getPathHashCount();
  _flood_retries[slot_idx].self_advert = isSelfOriginAdvert(packet);
  _flood_retries[slot_idx].waiting_final_echo = false;
  _flood_retries[slot_idx].queued = false;
  _flood_retries[slot_idx].active = true;
  _active_flood_retry_count++;
}

Packet* Mesh::createAdvert(const LocalIdentity& id, const uint8_t* app_data, size_t app_data_len) {
  if (app_data_len > MAX_ADVERT_DATA_SIZE) return NULL;

  Packet* packet = obtainNewPacket();
  if (packet == NULL) {
    MESH_DEBUG_PRINTLN("%s Mesh::createAdvert(): error, packet pool empty", getLogDateTime());
    return NULL;
  }

  packet->header = (PAYLOAD_TYPE_ADVERT << PH_TYPE_SHIFT);  // ROUTE_TYPE_* is set later

  int len = 0;
  memcpy(&packet->payload[len], id.pub_key, PUB_KEY_SIZE); len += PUB_KEY_SIZE;

  uint32_t emitted_timestamp = _rtc->getCurrentTime();
  memcpy(&packet->payload[len], &emitted_timestamp, 4); len += 4;

  uint8_t* signature = &packet->payload[len]; len += SIGNATURE_SIZE;  // will fill this in later

  memcpy(&packet->payload[len], app_data, app_data_len); len += app_data_len;

  packet->payload_len = len;

  {
    uint8_t message[PUB_KEY_SIZE + 4 + MAX_ADVERT_DATA_SIZE];
    int msg_len = 0;
    memcpy(&message[msg_len], id.pub_key, PUB_KEY_SIZE); msg_len += PUB_KEY_SIZE;
    memcpy(&message[msg_len], &emitted_timestamp, 4); msg_len += 4;
    memcpy(&message[msg_len], app_data, app_data_len); msg_len += app_data_len;

    id.sign(signature, message, msg_len);
  }

  return packet;
}

#define MAX_COMBINED_PATH  (MAX_PACKET_PAYLOAD - 2 - CIPHER_BLOCK_SIZE)

Packet* Mesh::createPathReturn(const Identity& dest, const uint8_t* secret, const uint8_t* path, uint8_t path_len, uint8_t extra_type, const uint8_t*extra, size_t extra_len) {
  uint8_t dest_hash[PATH_HASH_SIZE];
  dest.copyHashTo(dest_hash);
  Packet* packet = createPathReturn(dest_hash, secret, path, path_len, extra_type, extra, extra_len);
  if (packet) packet->tx_radio = getContactTxRadio(dest);
  return packet;
}

Packet* Mesh::createPathReturn(const uint8_t* dest_hash, const uint8_t* secret, const uint8_t* path, uint8_t path_len, uint8_t extra_type, const uint8_t*extra, size_t extra_len) {
  uint8_t path_hash_size = (path_len >> 6) + 1;
  uint8_t path_hash_count = path_len & 63;

  if (path_hash_count*path_hash_size + extra_len + 5 > MAX_COMBINED_PATH) return NULL;  // too long!!

  Packet* packet = obtainNewPacket();
  if (packet == NULL) {
    MESH_DEBUG_PRINTLN("%s Mesh::createPathReturn(): error, packet pool empty", getLogDateTime());
    return NULL;
  }
  packet->header = (PAYLOAD_TYPE_PATH << PH_TYPE_SHIFT);  // ROUTE_TYPE_* set later

  int len = 0;
  memcpy(&packet->payload[len], dest_hash, PATH_HASH_SIZE); len += PATH_HASH_SIZE;  // dest hash
  len += self_id.copyHashTo(&packet->payload[len]);  // src hash

  {
    int data_len = 0;
    uint8_t data[MAX_PACKET_PAYLOAD];

    data[data_len++] = path_len;
    memcpy(&data[data_len], path, path_hash_count*path_hash_size); data_len += path_hash_count*path_hash_size;
    if (extra_len > 0) {
      data[data_len++] = extra_type;
      memcpy(&data[data_len], extra, extra_len); data_len += extra_len;
    } else {
      // append a timestamp, or random blob (to make packet_hash unique)
      data[data_len++] = 0xFF;  // dummy payload type
      getRNG()->random(&data[data_len], 4); data_len += 4;
    }

    len += Utils::encryptThenMAC(secret, &packet->payload[len], data, data_len);
  }

  packet->payload_len = len;

  return packet;
}

Packet* Mesh::createDatagram(uint8_t type, const Identity& dest, const uint8_t* secret, const uint8_t* data, size_t data_len) {
  if (type == PAYLOAD_TYPE_TXT_MSG || type == PAYLOAD_TYPE_REQ || type == PAYLOAD_TYPE_RESPONSE) {
    if (data_len + CIPHER_MAC_SIZE + CIPHER_BLOCK_SIZE-1 > MAX_PACKET_PAYLOAD) return NULL;
  } else {
    return NULL;  // invalid type
  }

  Packet* packet = obtainNewPacket();
  if (packet == NULL) {
    MESH_DEBUG_PRINTLN("%s Mesh::createDatagram(): error, packet pool empty", getLogDateTime());
    return NULL;
  }
  packet->header = (type << PH_TYPE_SHIFT);  // ROUTE_TYPE_* set later
  packet->tx_radio = getContactTxRadio(dest);

  int len = 0;
  len += dest.copyHashTo(&packet->payload[len]);  // dest hash
  len += self_id.copyHashTo(&packet->payload[len]);  // src hash
  len += Utils::encryptThenMAC(secret, &packet->payload[len], data, data_len);

  packet->payload_len = len;

  return packet;
}

Packet* Mesh::createAnonDatagram(uint8_t type, const LocalIdentity& sender, const Identity& dest, const uint8_t* secret, const uint8_t* data, size_t data_len) {
  if (type == PAYLOAD_TYPE_ANON_REQ) {
    if (data_len + 1 + PUB_KEY_SIZE + CIPHER_BLOCK_SIZE-1 > MAX_PACKET_PAYLOAD) return NULL;
  } else {
    return NULL;  // invalid type
  }

  Packet* packet = obtainNewPacket();
  if (packet == NULL) {
    MESH_DEBUG_PRINTLN("%s Mesh::createAnonDatagram(): error, packet pool empty", getLogDateTime());
    return NULL;
  }
  packet->header = (type << PH_TYPE_SHIFT);  // ROUTE_TYPE_* set later
  packet->tx_radio = getContactTxRadio(dest);

  int len = 0;
  if (type == PAYLOAD_TYPE_ANON_REQ) {
    len += dest.copyHashTo(&packet->payload[len]);  // dest hash
    memcpy(&packet->payload[len], sender.pub_key, PUB_KEY_SIZE); len += PUB_KEY_SIZE;  // sender pub_key
  } else {
    // FUTURE:
  }
  len += Utils::encryptThenMAC(secret, &packet->payload[len], data, data_len);

  packet->payload_len = len;

  return packet;
}

Packet* Mesh::createGroupDatagram(uint8_t type, const GroupChannel& channel, const uint8_t* data, size_t data_len) {
  if (!(type == PAYLOAD_TYPE_GRP_TXT || type == PAYLOAD_TYPE_GRP_DATA)) return NULL;   // invalid type
  if (data_len + 1 + CIPHER_BLOCK_SIZE-1 > MAX_PACKET_PAYLOAD) return NULL; // too long

  Packet* packet = obtainNewPacket();
  if (packet == NULL) {
    MESH_DEBUG_PRINTLN("%s Mesh::createGroupDatagram(): error, packet pool empty", getLogDateTime());
    return NULL;
  }
  packet->header = (type << PH_TYPE_SHIFT);  // ROUTE_TYPE_* set later
  packet->tx_radio = channel.tx_radio;

  int len = 0;
  memcpy(&packet->payload[len], channel.hash, PATH_HASH_SIZE); len += PATH_HASH_SIZE;
  len += Utils::encryptThenMAC(channel.secret, &packet->payload[len], data, data_len);

  packet->payload_len = len;

  return packet;
}

Packet* Mesh::createAck(const uint8_t* ack_hash, uint8_t ack_len) {
  if (ack_len > sizeof(Packet::payload)) return NULL;

  Packet* packet = obtainNewPacket();
  if (packet == NULL) {
    MESH_DEBUG_PRINTLN("%s Mesh::createAck(): error, packet pool empty", getLogDateTime());
    return NULL;
  }
  packet->header = (PAYLOAD_TYPE_ACK << PH_TYPE_SHIFT);  // ROUTE_TYPE_* set later

  memcpy(packet->payload, ack_hash, ack_len);
  packet->payload_len = ack_len;

  return packet;
}

Packet* Mesh::createAck(uint32_t ack_crc) {
  return createAck((const uint8_t*)&ack_crc, 4);
}

Packet* Mesh::createMultiAck(const uint8_t* ack_hash, uint8_t ack_len, uint8_t remaining) {
  if (ack_len + 1 > sizeof(Packet::payload)) return NULL;

  Packet* packet = obtainNewPacket();
  if (packet == NULL) {
    MESH_DEBUG_PRINTLN("%s Mesh::createMultiAck(): error, packet pool empty", getLogDateTime());
    return NULL;
  }
  packet->header = (PAYLOAD_TYPE_MULTIPART << PH_TYPE_SHIFT);  // ROUTE_TYPE_* set later

  packet->payload[0] = (remaining << 4) | PAYLOAD_TYPE_ACK;
  memcpy(&packet->payload[1], ack_hash, ack_len);
  packet->payload_len = 1 + ack_len;

  return packet;
}

Packet* Mesh::createMultiAck(uint32_t ack_crc, uint8_t remaining) {
  return createMultiAck((const uint8_t*)&ack_crc, 4, remaining);
}

Packet* Mesh::createRawData(const uint8_t* data, size_t len) {
  if (len > sizeof(Packet::payload)) return NULL;  // invalid arg

  Packet* packet = obtainNewPacket();
  if (packet == NULL) {
    MESH_DEBUG_PRINTLN("%s Mesh::createRawData(): error, packet pool empty", getLogDateTime());
    return NULL;
  }
  packet->header = (PAYLOAD_TYPE_RAW_CUSTOM << PH_TYPE_SHIFT);  // ROUTE_TYPE_* set later

  memcpy(packet->payload, data, len);
  packet->payload_len = len;

  return packet;
}

Packet* Mesh::createTrace(uint32_t tag, uint32_t auth_code, uint8_t flags) {
  Packet* packet = obtainNewPacket();
  if (packet == NULL) {
    MESH_DEBUG_PRINTLN("%s Mesh::createTrace(): error, packet pool empty", getLogDateTime());
    return NULL;
  }
  packet->header = (PAYLOAD_TYPE_TRACE << PH_TYPE_SHIFT);  // ROUTE_TYPE_* set later

  memcpy(packet->payload, &tag, 4);
  memcpy(&packet->payload[4], &auth_code, 4);
  packet->payload[8] = flags;
  packet->payload_len = 9;  // NOTE: path will be appended to payload[] later

  return packet;
}

Packet* Mesh::createControlData(const uint8_t* data, size_t len) {
  if (len > sizeof(Packet::payload)) return NULL;  // invalid arg

  Packet* packet = obtainNewPacket();
  if (packet == NULL) {
    MESH_DEBUG_PRINTLN("%s Mesh::createControlData(): error, packet pool empty", getLogDateTime());
    return NULL;
  }
  packet->header = (PAYLOAD_TYPE_CONTROL << PH_TYPE_SHIFT);  // ROUTE_TYPE_* set later

  memcpy(packet->payload, data, len);
  packet->payload_len = len;

  return packet;
}

#if defined(ENABLE_OTA)
Packet* Mesh::createOtaPacket(const uint8_t* data, size_t len) {
  if (len > sizeof(Packet::payload)) return NULL;
  Packet* packet = obtainNewPacket();
  if (packet == NULL) {
    MESH_DEBUG_PRINTLN("%s Mesh::createOtaPacket(): error, packet pool empty", getLogDateTime());
    return NULL;
  }
  packet->header = (PAYLOAD_TYPE_OTA << PH_TYPE_SHIFT);  // ROUTE_TYPE_* set by sendOtaFlood
  memcpy(packet->payload, data, len);
  packet->payload_len = len;
  return packet;
}

bool Mesh::sendOtaFlood(Packet* packet, uint32_t delay_millis) {
  packet->header &= ~PH_ROUTE_MASK;
  // A local hop cap cannot constrain other repeaters' forwarding policy.
  // DIRECT0 prevents them relaying a zero-hop update at all.
  packet->header |= getOtaHopLimit() == 0 ? ROUTE_TYPE_DIRECT : ROUTE_TYPE_FLOOD;
  packet->setPathHashSizeAndCount(1, 0);
  rememberOtaForward(packet);  // downstream echoes of our own OTA must not be relayed
  _tables->markSeen(packet);   // mark as sent, in case it floods back to us
  return sendPacket(packet, otaTrafficPriority(packet->payload, packet->payload_len), delay_millis);
}
#endif

bool Mesh::sendManagementData(Packet* packet, bool flood, const uint8_t* path,
                               uint8_t path_len, uint8_t flood_hash_size,
                               const uint8_t* scope_key) {
  if (!packet) return false;
  bool scope_valid = false;
  if (scope_key) {
    for (unsigned i = 0; i < 16; ++i) scope_valid |= scope_key[i] != 0;
  }
  if (isAnyTempRadioActive() || packet->getPayloadType() != PAYLOAD_TYPE_RAW_CUSTOM ||
      !management::validPage(packet->payload, packet->payload_len) ||
      (flood && !scope_valid) ||
      (!flood && (!Packet::isValidPathLen(path_len) || ((path_len & 63) && !path)))) {
    releasePacket(packet); return false;
  }
  packet->header = (PAYLOAD_TYPE_GRP_DATA << PH_TYPE_SHIFT)
      | (flood ? ROUTE_TYPE_TRANSPORT_FLOOD : ROUTE_TYPE_DIRECT);
  const size_t padded = management::floodSize(packet->payload_len);
  memset(packet->payload + packet->payload_len, 0, padded - packet->payload_len);
  packet->payload_len = padded;
  if (flood) {
    SHA256 sha;
    sha.resetHMAC(scope_key, 16);
    const uint8_t type = packet->getPayloadType();
    sha.update(&type, 1); sha.update(packet->payload, packet->payload_len);
    sha.finalizeHMAC(scope_key, 16,
                     reinterpret_cast<uint8_t*>(&packet->transport_codes[0]), 2);
    if (packet->transport_codes[0] == 0) ++packet->transport_codes[0];
    else if (packet->transport_codes[0] == 0xffff) --packet->transport_codes[0];
    packet->transport_codes[1] = 0;
    packet->setPathHashSizeAndCount(flood_hash_size >= 1 && flood_hash_size <= 3 ? flood_hash_size : 1, 0);
  }
  else packet->path_len = Packet::copyPath(packet->path, path, path_len);
  _tables->markSent(packet);
  return sendPacket(packet, 3, 1000);
}

bool Mesh::sendFlood(Packet* packet, uint32_t delay_millis, uint8_t path_hash_size) {
  if (packet == NULL) return false;
  if (Packet::isDirectOnlyPayloadType(packet->getPayloadType())) {
    releasePacket(packet);
    return false;
  }
  if (path_hash_size == 0 || path_hash_size > 3) {
    MESH_DEBUG_PRINTLN("%s Mesh::sendFlood(): invalid path_hash_size", getLogDateTime());
    releasePacket(packet);
    return false;
  }

  packet->header &= ~PH_ROUTE_MASK;
  packet->header |= ROUTE_TYPE_FLOOD;
  packet->setPathHashSizeAndCount(path_hash_size, 0);

  _tables->markSent(packet); // mark this packet as already sent in case it is rebroadcast back to us

  uint8_t pri;
  if (packet->getPayloadType() == PAYLOAD_TYPE_PATH) {
    pri = 2;
  } else if (packet->getPayloadType() == PAYLOAD_TYPE_ADVERT) {
    pri = 3;   // de-prioritie these
  } else {
    pri = 1;
  }
  maybeScheduleFloodRetry(packet, pri);
  bool queued = sendPacket(packet, pri, delay_millis);
  if (queued) replaceQueuedSelfAdvertRetries(packet);
  return queued;
}

bool Mesh::sendFlood(Packet* packet, uint16_t* transport_codes, uint32_t delay_millis, uint8_t path_hash_size) {
  if (packet == NULL) return false;
  if (Packet::isDirectOnlyPayloadType(packet->getPayloadType())) {
    releasePacket(packet);
    return false;
  }
  if (path_hash_size == 0 || path_hash_size > 3) {
    MESH_DEBUG_PRINTLN("%s Mesh::sendFlood(): invalid path_hash_size", getLogDateTime());
    releasePacket(packet);
    return false;
  }

  packet->header &= ~PH_ROUTE_MASK;
  packet->header |= ROUTE_TYPE_TRANSPORT_FLOOD;
  packet->transport_codes[0] = transport_codes[0];
  packet->transport_codes[1] = transport_codes[1];
  packet->setPathHashSizeAndCount(path_hash_size, 0);

  _tables->markSent(packet); // mark this packet as already sent in case it is rebroadcast back to us

  uint8_t pri;
  if (packet->getPayloadType() == PAYLOAD_TYPE_PATH) {
    pri = 2;
  } else if (packet->getPayloadType() == PAYLOAD_TYPE_ADVERT) {
    pri = 3;   // de-prioritie these
  } else {
    pri = 1;
  }
  maybeScheduleFloodRetry(packet, pri);
  bool queued = sendPacket(packet, pri, delay_millis);
  if (queued) replaceQueuedSelfAdvertRetries(packet);
  return queued;
}

bool Mesh::sendDirect(Packet* packet, const uint8_t* path, uint8_t path_len, uint32_t delay_millis) {
  if (packet == NULL) return false;

  packet->header &= ~PH_ROUTE_MASK;
  packet->header |= ROUTE_TYPE_DIRECT;

  uint8_t pri;
  if (packet->getPayloadType() == PAYLOAD_TYPE_TRACE) {   // TRACE packets are different
    if ((path_len > 0 && path == NULL)
        || packet->payload_len > sizeof(packet->payload)
        || path_len > sizeof(packet->payload) - packet->payload_len) {
      MESH_DEBUG_PRINTLN("%s Mesh::sendDirect(): TRACE path is too long", getLogDateTime());
      releasePacket(packet);
      return false;
    }
    // for TRACE packets, path is appended to end of PAYLOAD. (path is used for SNR's)
    if (path_len > 0) {
      memcpy(&packet->payload[packet->payload_len], path, path_len);  // path_len can be > 64 (TRACE raw route bytes)
    }
    packet->payload_len += path_len;

    packet->path_len = 0;
    pri = getTraceDirectPriority(packet);
  } else {
    uint8_t path_bytes = (path_len & 63) * ((path_len >> 6) + 1);
    if (!Packet::isValidPathLen(path_len) || (path_bytes > 0 && path == NULL)) {
      MESH_DEBUG_PRINTLN("%s Mesh::sendDirect(): invalid path_len=%u", getLogDateTime(), (uint32_t)path_len);
      releasePacket(packet);
      return false;
    }
    packet->path_len = path_bytes > 0 ? Packet::copyPath(packet->path, path, path_len) : path_len;
    if (packet->getPayloadType() == PAYLOAD_TYPE_PATH) {
      pri = 1;   // slightly less priority
    } else {
      pri = 0;
    }
  }
  _tables->markSent(packet); // mark this packet as already sent in case it is rebroadcast back to us
  maybeScheduleDirectRetry(packet, pri);
  return sendPacket(packet, pri, delay_millis);
}

void Mesh::sendZeroHop(Packet* packet, uint32_t delay_millis) {
  packet->header &= ~PH_ROUTE_MASK;
  packet->header |= ROUTE_TYPE_DIRECT;

  packet->path_len = 0;  // path_len of zero means Zero Hop

  _tables->markSent(packet); // mark this packet as already sent in case it is rebroadcast back to us

  sendPacket(packet, 0, delay_millis);
}

void Mesh::sendZeroHop(Packet* packet, uint16_t* transport_codes, uint32_t delay_millis) {
  packet->header &= ~PH_ROUTE_MASK;
  packet->header |= ROUTE_TYPE_TRANSPORT_DIRECT;
  packet->transport_codes[0] = transport_codes[0];
  packet->transport_codes[1] = transport_codes[1];

  packet->path_len = 0;  // path_len of zero means Zero Hop

  _tables->markSent(packet); // mark this packet as already sent in case it is rebroadcast back to us

  sendPacket(packet, 0, delay_millis);
}

}
