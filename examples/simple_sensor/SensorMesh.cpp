#include "SensorMesh.h"
#if defined(NRF52_PLATFORM) && defined(ENABLE_OTA)
#include <Adafruit_LittleFS.h>
#include <helpers/nrf52/BootStorageGuard.h>
#endif
#if defined(ESP32_PLATFORM) && MESH_ENABLE_FHSS
#include <helpers/esp32/ScanWorker.h>
#endif
#include <helpers/BatteryCutoff.h>
#include <helpers/HardwareCommand.h>
#if defined(USE_LR2021) && defined(MESHNOLOGY_W12) && defined(MESH_ENABLE_LR2021_AUTO_XTRIM) && MESH_ENABLE_LR2021_AUTO_XTRIM
#include <helpers/radiolib/LR2021CalibrationSettings.h>
#endif
#include <helpers/ui/DisplayNightLocation.h>
#if defined(USE_LR2021)
#include <helpers/radiolib/LR2021SideDetectorConfig.h>
#endif
#include <helpers/CLICommandUtils.h>
#include <helpers/ClientACLCLI.h>
#include <helpers/ClientACLResponse.h>
#include <helpers/ClientLoginPersistence.h>
#include <helpers/ClientPathPersistence.h>
#include <helpers/LazyPersistence.h>
#include <helpers/PowerManagementUtils.h>
#include <helpers/RoutingPolicy.h>
#include <helpers/radiolib/RXPowerSaving.h>
#include <helpers/sensors/LPPDataHelpers.h>
#include <helpers/MorseLoopPolicy.h>
#include <helpers/UsbLogging.h>
#include <helpers/UTF8Helpers.h>
#if defined(ENABLE_OTA)
#include <helpers/ota/OtaContext.h>
#endif

static uint32_t nextRadioApplyRetryDelay(uint8_t& failure_count) {
  uint8_t shift = failure_count < 5 ? failure_count : 5;
  if (failure_count < 6) failure_count++;
  uint32_t delay_ms = 1000UL << shift;
  return delay_ms > 30000UL ? 30000UL : delay_ms;
}

/* ------------------------------ Config -------------------------------- */

#ifndef LORA_FREQ
  #define LORA_FREQ   915.0
#endif
#ifndef LORA_BW
  #define LORA_BW     250
#endif
#ifndef LORA_SF
  #define LORA_SF     10
#endif
#ifndef LORA_CR
  #define LORA_CR      5
#endif
#ifndef LORA_TX_POWER
  #define LORA_TX_POWER  20
#endif

#ifndef ADVERT_NAME
  #define  ADVERT_NAME   "sensor"
#endif
#ifndef ADVERT_LAT
  #define  ADVERT_LAT  0.0
#endif
#ifndef ADVERT_LON
  #define  ADVERT_LON  0.0
#endif

#ifndef ADMIN_PASSWORD
  #define  ADMIN_PASSWORD  "password"
#endif

#ifndef SERVER_RESPONSE_DELAY
  #define SERVER_RESPONSE_DELAY   300
#endif

#ifndef TXT_ACK_DELAY
  #define TXT_ACK_DELAY     200
#endif

#ifndef SENSOR_READ_INTERVAL_SECS
  #define SENSOR_READ_INTERVAL_SECS  60
#endif

// Minimum interval between telemetry-triggered time acquisitions, not the
// persisted gps_interval which controls position update cadence.
#ifndef GPS_READ_INTERVAL_SECS
  #define GPS_READ_INTERVAL_SECS 60
#endif

/* ------------------------------ Code -------------------------------- */

#define FIRMWARE_VER_LEVEL       1

#define REQ_TYPE_LOGIN               0x00
#define REQ_TYPE_GET_STATUS          0x01
#define REQ_TYPE_KEEP_ALIVE          0x02
#define REQ_TYPE_GET_TELEMETRY_DATA  0x03
#define REQ_TYPE_GET_AVG_MIN_MAX     0x04
#define REQ_TYPE_GET_ACCESS_LIST     0x05
#define REQ_TYPE_GET_NEIGHBOURS      0x06  // repeater only (at present)

static constexpr uint32_t SENSOR_READ_INTERVAL_MS = SENSOR_READ_INTERVAL_SECS * 1000UL;

#define REQ_TYPE_SUBSCRIBE           0x08
#define REQ_TYPE_UNSUBSCRIBE         0x09

#define RESP_SERVER_LOGIN_OK      0   // response to ANON_REQ

#define CLI_REPLY_DELAY_MILLIS  1000

#define LAZY_CONTACTS_WRITE_DELAY       5000

#define ALERT_ACK_EXPIRY_MILLIS         8000   // wait 8 secs for ACKs to alert messages

static File openAppend(FILESYSTEM* _fs, const char* fname) {
  #if defined(NRF52_PLATFORM) || defined(STM32_PLATFORM)
    return _fs->open(fname, FILE_O_WRITE);
  #elif defined(RP2040_PLATFORM)
    return _fs->open(fname, "a");
  #else
    return _fs->open(fname, "a", true);
  #endif
}

/* --------------------- Cayenne LPP helpers ----------------------------*/

static const uint8_t* findTelemData(const uint8_t* buf, uint8_t size, uint8_t channel, uint8_t type) {
  uint8_t i = 0;

  while (i + 2 < size) {
    uint8_t ch = buf[i++];  // Get channel #
    uint8_t t = buf[i++];  // Get data type
    uint8_t sz = LPPData::getDataSize(t);
    if (sz > size - i) break;

    if (ch == channel && t == type) {
      return &buf[i];
    }
    i += sz;  // skip
  }
  return nullptr;   // not found
}

static float findTelemValue(const uint8_t* buf, uint8_t size, uint8_t channel, uint8_t type, float def_value) {
  const uint8_t* data = findTelemData(buf, size, channel, type);
  return data ? LPPData::getFloat(data, LPPData::getDataSize(type),
      LPPData::getMultiplier(type), LPPData::isSigned(type)) : def_value;
}

static int64_t readTelemRawValue(const uint8_t* data, uint8_t size, bool is_signed) {
  if (!data || size == 0 || size > sizeof(uint32_t)) return 0;
  int64_t value = 0;
  for (uint8_t i = 0; i < size; ++i) value = (value << 8) | data[i];
  if (is_signed && (value & (int64_t(1) << (size * 8 - 1)))) {
    value -= int64_t(1) << (size * 8);
  }
  return value;
}

/* ------------------ end Cayenne LPP helpers ----------------------*/

#include <helpers/GPSLocHelper.h>

bool SensorMesh::telemHasChanged(ClientInfo* c) {
  auto buf = telemetry.getBuffer();
  uint8_t size = telemetry.getSize();
  uint8_t i = 0;
  bool changed = false;

  while (i + 2 < c->extra.sensor.min_deltas_len) {
    uint8_t ch = c->extra.sensor.min_deltas[i];    // Get channel #
    uint8_t t = c->extra.sensor.min_deltas[i + 1];     // Get data type
    uint8_t sz = LPPData::getDataSize(t);
    if (!LPPData::isScalarType(t)
        || sz > c->extra.sensor.min_deltas_len - i - 2) return false;

    const bool is_signed = LPPData::isSigned(t);
    const int64_t min_delta = readTelemRawValue(&c->extra.sensor.min_deltas[i + 2], sz, is_signed);
    const int64_t pv = readTelemRawValue(&c->extra.sensor.prev_telem[i + 2], sz, is_signed);
    const int64_t v = readTelemRawValue(findTelemData(buf, size, ch, t), sz, is_signed);
    // The common LPP multiplier cancels. Compare raw units so float rounding
    // cannot hide a one-LSB change or push an equal delta over the threshold.
    const int64_t difference = v >= pv ? v - pv : pv - v;
    if (difference > min_delta) changed = true;

    i += 2 + sz;  // skip
  }
  return changed;
}

void SensorMesh::snapshotTelemetry(ClientInfo* c) {
  // Only advance thresholds after the corresponding push is queued.
  auto buf = telemetry.getBuffer();
  uint8_t size = telemetry.getSize();
  uint8_t i = 0;
  while (i + 2 < c->extra.sensor.min_deltas_len) {
    uint8_t ch = c->extra.sensor.min_deltas[i];
    uint8_t t = c->extra.sensor.min_deltas[i + 1];
    uint8_t sz = LPPData::getDataSize(t);
    if (!LPPData::isScalarType(t)
        || sz > c->extra.sensor.min_deltas_len - i - 2) return;

    c->extra.sensor.prev_telem[i] = ch;
    c->extra.sensor.prev_telem[i + 1] = t;
    // Retain exactly what was delivered; a float round trip can lose one LSB
    // and repeatedly report the same unchanged reading as a new delta.
    const uint8_t* value = findTelemData(buf, size, ch, t);
    if (value) memcpy(&c->extra.sensor.prev_telem[i + 2], value, sz);
    else memset(&c->extra.sensor.prev_telem[i + 2], 0, sz);
    i += 2 + sz;
  }
}

static uint8_t getTelemetryPermissions(uint8_t acl_perms, uint8_t telemetry_access) {
  if (telemetry_access == TELEMETRY_ACCESS_ALL) {
    return TELEM_PERM_BASE | TELEM_PERM_LOCATION | TELEM_PERM_ENVIRONMENT;
  }

  uint8_t role = acl_perms & PERM_ACL_ROLE_MASK;
  if (role >= PERM_ACL_READ_ONLY) {
    return TELEM_PERM_BASE | TELEM_PERM_LOCATION | TELEM_PERM_ENVIRONMENT;
  }
  return 0;
}

bool SensorMesh::hasLocationTelemetryClient() {
  for (int i = 0; i < acl.getNumClients(); i++) {
    ClientInfo* c = acl.getClientByIdx(i);
    if (!c->shared_login && (_prefs.telemetry_access == TELEMETRY_ACCESS_ALL
        || (c->permissions & PERM_ACL_ROLE_MASK) >= PERM_ACL_READ_ONLY)) {
      return true;
    }
  }
  return false;
}

void SensorMesh::updateGpsTelemetryPolicy() {
  sensors.setTelemetryLocationAccessAvailable(hasLocationTelemetryClient());
}

uint8_t SensorMesh::handleRequest(ClientInfo* from, uint32_t sender_timestamp,
                                  uint8_t req_type, uint8_t* payload,
                                  size_t payload_len, size_t reply_capacity) {
  if (from == NULL || (payload == NULL && payload_len != 0) || reply_capacity < 4) return 0;
  if (reply_capacity > mesh::CLIENT_ACL_DIRECT_REPLY_CAPACITY) {
    reply_capacity = mesh::CLIENT_ACL_DIRECT_REPLY_CAPACITY;
  }
  const uint8_t perms = from->isAdmin() ? 0xFF : from->permissions;

  memcpy(reply_data, &sender_timestamp, 4);   // reflect sender_timestamp back in response packet (kind of like a 'tag')

  if (req_type == REQ_TYPE_GET_TELEMETRY_DATA && payload_len >= 1) {
    uint8_t perm_mask = ~(payload[0]);    // NEW: first reserved byte (of 4), is now inverse mask to apply to permissions
    uint8_t telemetry_permissions = getTelemetryPermissions(perms, _prefs.telemetry_access);
    if (from->shared_login) {
      telemetry_permissions &= (perms & PERM_ACL_ROLE_MASK) == PERM_ACL_GUEST
          ? TELEM_PERM_BASE : (TELEM_PERM_BASE | TELEM_PERM_ENVIRONMENT);
    }
    telemetry_permissions &= perm_mask;

    telemetry.reset();
    if (telemetry_permissions & TELEM_PERM_BASE) {
      telemetry.addVoltage(TELEM_CHANNEL_SELF, mesh::power::reportBatteryReading(board.getBattMilliVolts(), millis()) / 1000.0f);
    }
    if (telemetry_permissions & TELEM_PERM_BASE) {
      const float temperature = board.getMCUTemperature();
      if (!isnan(temperature)) {
        telemetry.addTemperature(TELEM_CHANNEL_SELF, temperature);
      }
    }
    // query other sensors -- target specific
    if (telemetry_permissions & TELEM_PERM_LOCATION) {
      sensors.requestGpsTelemetryTimeSync(GPS_READ_INTERVAL_SECS);
    }
    sensors.querySensors(telemetry_permissions, telemetry);
    // TODO: let requester know permissions they have:  telemetry.addPresence(TELEM_CHANNEL_SELF, perms);
    const uint8_t* tbuf = telemetry.getBuffer();
    const size_t tlen = LPPData::boundedPrefix(tbuf, telemetry.getSize(), reply_capacity - 4);
    memcpy(&reply_data[4], tbuf, tlen);
    return 4 + tlen;  // reply_len
  }
  if (req_type == REQ_TYPE_GET_AVG_MIN_MAX && payload_len >= 10
      && (perms & PERM_ACL_ROLE_MASK) >= PERM_ACL_READ_ONLY) {
    if (reply_capacity < 8) return 0;  // tag and current timestamp
    uint32_t start_secs_ago, end_secs_ago;
    memcpy(&start_secs_ago, &payload[0], 4);
    memcpy(&end_secs_ago, &payload[4], 4);
    uint8_t res1 = payload[8];   // reserved for future  (extra query params)
    uint8_t res2 = payload[9];

    MinMaxAvg data[8];
    int n;
    if (res1 == 0 && res2 == 0) {
      n = querySeriesData(start_secs_ago, end_secs_ago, data, 8);
    } else {
      n = 0;
    }

    if (n < 0 || n > int(sizeof(data) / sizeof(data[0]))) return 0;
    size_t ofs = 4;
    {
      uint32_t now = getRTCClock()->getCurrentTime();
      memcpy(&reply_data[ofs], &now, 4); ofs += 4;
    }

    for (int i = 0; i < n; i++) {
      auto d = &data[i];
      if (!LPPData::isScalarType(d->_lpp_type)
          || !isfinite(d->_min) || !isfinite(d->_max) || !isfinite(d->_avg)) continue;
      const uint8_t sz = LPPData::getDataSize(d->_lpp_type);
      const size_t item_len = 2 + 3 * sz;
      if (item_len > reply_capacity - ofs) break;
      reply_data[ofs++] = d->_channel;
      reply_data[ofs++] = d->_lpp_type;
      uint32_t mult = LPPData::getMultiplier(d->_lpp_type);
      bool is_signed = LPPData::isSigned(d->_lpp_type);
      ofs += LPPData::putFloat(&reply_data[ofs], d->_min, sz, mult, is_signed);
      ofs += LPPData::putFloat(&reply_data[ofs], d->_max, sz, mult, is_signed);
      ofs += LPPData::putFloat(&reply_data[ofs], d->_avg, sz, mult, is_signed);
    }
    return ofs;
  }
  if (req_type == REQ_TYPE_GET_ACCESS_LIST && payload_len >= 2
      && from->isAdmin()) {
    uint8_t res1 = payload[0];   // reserved for future  (extra query params)
    uint8_t res2 = payload[1];
    if (res1 == 0 && res2 == 0) {
      size_t ofs = 4;
      // Preserve the legacy seven-byte entries within the encrypted route budget.
      for (int i = 0; i < acl.getNumClients() && ofs + 7 <= reply_capacity; i++) {
        auto c = acl.getClientByIdx(i);
        if (c->permissions == 0) continue;  // skip deleted entries
        memcpy(&reply_data[ofs], c->id.pub_key, 6); ofs += 6;  // just 6-byte pub_key prefix
        reply_data[ofs++] = c->permissions;
      }
      return ofs;
    }
  }
  if (req_type == REQ_TYPE_SUBSCRIBE && payload_len >= 8 && (perms & PERM_ACL_ROLE_MASK) >= PERM_ACL_READ_ONLY) {
    uint16_t timeout_secs;
    memcpy(&timeout_secs, &payload[4], 2);
    const uint8_t min_deltas_len = payload[7];
    RegionEntry* r;
    if (recv_pkt_region && !recv_pkt_region->isWildcard()) {   // use request scope
      r = recv_pkt_region;
    } else {   // use default scope
      r = region_map.getDefaultRegion();
    }
    uint8_t reply_len;
    bool valid_deltas = min_deltas_len >= 3
        && min_deltas_len <= sizeof(from->extra.sensor.min_deltas)
        && min_deltas_len <= payload_len - 8;
    for (size_t i = 0; valid_deltas && i < min_deltas_len;) {
      if (i + 2 > min_deltas_len) {
        valid_deltas = false;
        break;
      }
      const uint8_t type = payload[8 + i + 1];
      const size_t item_len = 2 + LPPData::getDataSize(type);
      valid_deltas = LPPData::isScalarType(type)
          && item_len <= min_deltas_len - i;
      i += item_len;
    }
    if (r && valid_deltas) {
      memcpy(&from->extra.sensor.push_tag, &payload[0], 4);
      from->extra.sensor.scope_region_id = r->id;
      from->extra.sensor.expiry_timestamp = getRTCClock()->getCurrentTime() + timeout_secs;
      from->extra.sensor.min_deltas_len = min_deltas_len;
      memcpy(from->extra.sensor.min_deltas, &payload[8], min_deltas_len);
      // reply with actual expiry seconds (we could modify/impose restriction)
      memcpy(&reply_data[4], &timeout_secs, 2);
      memset(&reply_data[6], 0, 2);  // reserved
      strcpy((char *)&reply_data[8], r ? r->name : "");  // reply with name of scope that will be used
      reply_len = 8 + strlen((char *)&reply_data[8]);
    } else {
      memset(&reply_data[4], 0, 4);  // expiry secs (0 for error)
      reply_len = 8;
    }
    return reply_len;
  }
  if (req_type == REQ_TYPE_UNSUBSCRIBE && (perms & PERM_ACL_ROLE_MASK) >= PERM_ACL_READ_ONLY) {
    from->extra.sensor.scope_region_id = 0;
    from->extra.sensor.push_tag = 0;
    from->extra.sensor.expiry_timestamp = 0;
    from->extra.sensor.min_deltas_len = 0;
    // REVISIT: maybe return some stats, eg total number of telemetry pushes since SUBSCRIBE?
    memset(&reply_data[4], 0, 8);  // success
    getRNG()->random(&reply_data[12], 2);   // just some entropy for better packet-hash uniqueness
    return 12 + 2;
  }
  return 0;  // unknown command
}

mesh::Packet* SensorMesh::createSelfAdvert() {
  uint8_t app_data[MAX_ADVERT_DATA_SIZE];
  uint8_t app_data_len = _cli.buildAdvertData(ADV_TYPE_SENSOR, app_data);

  return createAdvert(self_id, app_data, app_data_len);
}

void SensorMesh::sendAlert(const ClientInfo* c, Trigger* t) {
  int text_len = strlen(t->text);

  uint8_t data[MAX_PACKET_PAYLOAD];
  memcpy(data, &t->timestamp, 4);
  data[4] = (TXT_TYPE_PLAIN << 2) | t->attempt;  // attempt and flags
  memcpy(&data[5], t->text, text_len);

  // calc expected ACK reply
  mesh::Utils::sha256((uint8_t *)&t->expected_acks[t->attempt], 4, data, 5 + text_len, self_id.pub_key, PUB_KEY_SIZE);
  t->attempt++;

  auto pkt = createDatagram(PAYLOAD_TYPE_TXT_MSG, c->id, c->shared_secret, data, 5 + text_len);
  if (pkt) {
    if (mesh::Packet::isValidPathLen(c->out_path_len)) {  // we have an out_path, so send DIRECT
      sendDirect(pkt, c->out_path, c->out_path_len);
    } else {
      unsigned long delay_millis = 0;
      sendFloodScoped(default_scope, pkt, delay_millis, _prefs.path_hash_mode + 1);
    }
  }
  t->send_expiry = futureMillis(ALERT_ACK_EXPIRY_MILLIS);
}

void SensorMesh::alertIf(bool condition, Trigger& t, AlertPriority pri, const char* text) {
  if (isTrackerModeEnabled()) return;
  if (condition) {
    if (!t.isTriggered() && num_alert_tasks < MAX_CONCURRENT_ALERTS) {
      StrHelper::strncpy(t.text, text, sizeof(t.text));
      t.pri = pri;
      t.send_expiry = 0;  // signal that initial send is needed
      t.attempt = 4;
      t.curr_contact_idx = -1;  // start iterating thru contacts[]

      alert_tasks[num_alert_tasks++] = &t;  // add to queue
    }
  } else {
    if (t.isTriggered()) {
      t.text[0] = 0;
      // remove 't' from alert queue
      int i = 0;
      while (i < num_alert_tasks && alert_tasks[i] != &t) i++;

      if (i < num_alert_tasks) {  // found,  now delete from array
        num_alert_tasks--;
        while (i < num_alert_tasks) {
          alert_tasks[i] = alert_tasks[i + 1];
          i++;
        }
      }
    }
  }
}

float SensorMesh::getAirtimeBudgetFactor() const {
  return _prefs.airtime_factor;
}

bool SensorMesh::getCADEnabled() const {
  return _prefs.cad_enabled;
}

bool SensorMesh::allowPacketForward(const mesh::Packet* packet) {
  if (!_cli.batteryAllowsForward(packet)) return false;
  if (isTrackerModeEnabled()) return false;
  if (_prefs.disable_fwd) return false;
  if (packet->isRouteFlood() && packet->getPathHashCount() >= _prefs.flood_max) return false;
  if (packet->isRouteFlood() && !recv_pkt_region && !_cli.allowsUnmatchedFlood(packet)) return false;
  _clock_sync.observeAcceptedFlood(packet);
  return true;
}

bool SensorMesh::allowPacketTransmit(const mesh::Packet* packet) const {
  return _cli.batteryAllowsTransmit(packet)
      && mesh::Mesh::allowPacketTransmit(packet);
}

int SensorMesh::calcRxDelay(float score, uint32_t air_time) const {
  if (_prefs.rx_delay_base <= 0.0f) return 0;
  return (int) ((powf(_prefs.rx_delay_base, 0.85f - score) - 1.0f) * air_time);
}

uint32_t SensorMesh::getRetransmitDelay(const mesh::Packet* packet) {
  uint32_t t = (_radio->getProfileAirtime(packet->radio_profile,
      packet->getRawLength(), packet->tx_cr) * _prefs.tx_delay_factor);
  return getRNG()->nextInt(0, 6)*t;
}
uint32_t SensorMesh::getDirectRetransmitDelay(const mesh::Packet* packet) {
  uint32_t t = (_radio->getProfileAirtime(packet->radio_profile,
      packet->getRawLength(), packet->tx_cr) * _prefs.direct_tx_delay_factor);
  return getRNG()->nextInt(0, 6)*t;
}

bool SensorMesh::allowDirectRetry(const mesh::Packet* packet, const uint8_t* next_hop_hash,
                                  uint8_t next_hop_hash_len) const {
  if (!_cli.batteryAllowsTransmit(packet)) return false;
  if (_cli.morseReply().ownsReply(packet)) return false;
#if MESH_ENABLE_SENSOR_TRACKER
  if (tracker_pending && packet != NULL) {
    uint8_t hash[MAX_HASH_SIZE];
    packet->calculatePacketHash(hash);
    if (memcmp(hash, tracker_packet_hash, sizeof(hash)) == 0) return false;
  }
#endif
  (void)packet;
  (void)next_hop_hash;
  (void)next_hop_hash_len;
  return _prefs.direct_retry_enabled != 0;
}

void SensorMesh::configureDirectRetryPacket(mesh::Packet* retry, const mesh::Packet* original,
                                            uint8_t retry_attempt) {
  if (!_prefs.direct_retry_cr_enabled) {
    if (retry != NULL) retry->tx_cr = 0;
    return;
  }
  mesh::Mesh::configureDirectRetryPacket(retry, original, retry_attempt);
}

uint32_t SensorMesh::getDirectRetryEchoDelay(const mesh::Packet* packet) const {
  uint32_t base_ms = constrain((uint32_t)_prefs.direct_retry_base_ms, (uint32_t)10, (uint32_t)5000);
  return base_ms + getDirectRetryPacketAirtimeDelay(packet);
}

uint8_t SensorMesh::getDirectRetryMaxAttempts(const mesh::Packet* packet) const {
  if (packet != NULL && packet->getPayloadType() == PAYLOAD_TYPE_TXT_MSG) return 21;
  return constrain(_prefs.direct_retry_attempts, 1, 15);
}

uint32_t SensorMesh::getDirectRetryAttemptDelay(const mesh::Packet* packet, uint8_t attempt_idx) {
  uint32_t step_ms = constrain((uint32_t)_prefs.direct_retry_step_ms, (uint32_t)0, (uint32_t)5000);
  return getDirectRetransmitDelay(packet) + getDirectRetryEchoDelay(packet)
      + ((uint32_t)attempt_idx * step_ms);
}

bool SensorMesh::allowFloodRetry(const mesh::Packet* packet) const {
  if (!_cli.batteryAllowsTransmit(packet)) return false;
  if (_cli.morseReply().ownsReply(packet)) return false;
  if (packet != NULL && packet->flood_retry_policy == mesh::FLOOD_RETRY_POLICY_DENY) return false;
  if (_prefs.disable_fwd || _prefs.flood_retry_attempts == 0) return false;
  return packet == NULL || packet->getPayloadType() != PAYLOAD_TYPE_ADVERT
      || _prefs.flood_retry_advert_enabled;
}

uint8_t SensorMesh::getFloodRetryMaxPathLength(const mesh::Packet* packet) const {
  uint8_t general_gate = _prefs.flood_retry_max_path == FLOOD_RETRY_PATH_GATE_DISABLED
      ? FLOOD_RETRY_PATH_GATE_DISABLED
      : constrain(_prefs.flood_retry_max_path, 0, 63);
  uint8_t group_data_gate = _prefs.flood_retry_group_max_path == FLOOD_RETRY_PATH_GATE_DISABLED
      ? FLOOD_RETRY_PATH_GATE_DISABLED
      : constrain(_prefs.flood_retry_group_max_path, 0, 63);
  return applyGroupDataFloodRetryPathGate(packet, general_gate, group_data_gate);
}

uint8_t SensorMesh::getFloodRetryMaxAttempts(const mesh::Packet* packet) const {
  if (!_cli.batteryAllowsTransmit(packet)) return 0;
  if (_prefs.disable_fwd) return 0;

  uint8_t attempts = constrain(_prefs.flood_retry_attempts, 0, 15);
  uint16_t scaled_attempts = attempts;
  uint8_t hops = packet != NULL ? packet->getPathHashCount() : 0;
  if (hops == 0) {
    scaled_attempts = (uint16_t)attempts * 2U;
  } else if (hops == 1) {
    scaled_attempts = (((uint16_t)attempts * 3U) + 1U) / 2U;
  }
  return scaled_attempts > 15 ? 15 : (uint8_t)scaled_attempts;
}

void SensorMesh::onRetryConfigChanged() {
  if (!_prefs.direct_retry_enabled) cancelAllDirectRetries();
  if (_prefs.disable_fwd || _prefs.flood_retry_attempts == 0) cancelAllFloodRetries();
}

int SensorMesh::getInterferenceThreshold() const {
  return _prefs.interference_threshold;
}
int SensorMesh::getAGCResetInterval() const {
  return ((int)_prefs.agc_reset_interval) * 4000;   // milliseconds
}

void SensorMesh::startRegionsLoad() {
  temp_map.resetFrom(region_map);   // rebuild regions in a temp instance
  memset(load_stack, 0, sizeof(load_stack));
  load_stack[0] = &temp_map.getWildcard();
  region_load_active = true;
}

bool SensorMesh::saveRegions() {
  return region_map.save(_fs);
}

void SensorMesh::onDefaultRegionChanged(const RegionEntry* r) {
  if (r) {
    region_map.getTransportKeysFor(*r, &default_scope, 1);
  } else {
    memset(default_scope.key, 0, sizeof(default_scope.key));
  }
}

uint8_t SensorMesh::handleLoginReq(const mesh::Identity& sender, const uint8_t* secret, uint32_t sender_timestamp, const uint8_t* data, bool is_flood) {
  ClientInfo* existing_client = acl.getClient(sender.pub_key, PUB_KEY_SIZE);
  ClientInfo* client = existing_client;
  const char* password = (const char*)data;
  const bool admin_password = *password && strcmp(password, _prefs.password) == 0;
  const bool stored_role = client && !client->shared_login
      && (client->permissions != 0 || client->permissions_are_explicit);
  bool shared_login = false;
  uint8_t role_permissions;
  if (admin_password) {
    role_permissions = PERM_ACL_ADMIN;
  } else if (*password == 0) {
    if (!stored_role) return 0;
    role_permissions = client->permissions & PERM_ACL_ROLE_MASK;
  } else {
    if (_prefs.ro_password[0] && strcmp(password, _prefs.ro_password) == 0) {
      role_permissions = PERM_ACL_READ_ONLY;
    } else if (_prefs.guest_password[0] && strcmp(password, _prefs.guest_password) == 0) {
      role_permissions = PERM_ACL_GUEST;
    } else {
      return 0;
    }
    shared_login = !stored_role;
    if (stored_role) role_permissions = client->permissions & PERM_ACL_ROLE_MASK;
  }

  const bool client_existed = existing_client != NULL;
  const uint32_t previous_timestamp =
      client_existed ? existing_client->last_timestamp : 0;
  if (!acl.authorizeLoginTimestamp(
          sender.pub_key, sender_timestamp, previous_timestamp,
          role_permissions)) {
    MESH_DEBUG_PRINTLN(
        "Login rejected: replayed timestamp or replay state unavailable");
    return 0;
  }

  if (client == NULL) {
    client = acl.putClient(sender, 0, shared_login);
    if (client == NULL) {
      MESH_DEBUG_PRINTLN("Login rejected: ACL is full of protected contacts");
      return 0;
    }
  }
  client->last_activity = getRTCClock()->getCurrentTime();

  MESH_DEBUG_PRINTLN("Login success!");
  const uint8_t previous_permissions = client->permissions;
  const bool previously_shared = client->shared_login;
  client->shared_login = shared_login;
  if (admin_password && !stored_role) {
    client->permissions |= PERM_RECV_ALERTS_HI | PERM_RECV_ALERTS_LO;
  }
  const bool reset_out_path = is_flood
      && client->out_path_len != OUT_PATH_FORCE_FLOOD;
  const bool persisted_changed = mesh::applySuccessfulClientLogin(
      *client, client_existed, role_permissions, PERM_ACL_ROLE_MASK,
      secret, sender_timestamp, getRTCClock()->getCurrentTime(),
      reset_out_path, OUT_PATH_UNKNOWN);
  const bool persistence_needed = mesh::successfulClientLoginNeedsPersistence(
      client_existed, previous_permissions, client->permissions,
      PERM_ACL_ROLE_MASK, PERM_ACL_GUEST, persisted_changed);
  if (!shared_login && (previously_shared || persistence_needed)) {
    mesh::scheduleLazyPersistenceMutation(
        dirty_contacts_expiry, contacts_save_failures,
        futureMillis(LAZY_CONTACTS_WRITE_DELAY));
  }
  updateGpsTelemetryPolicy();

  uint32_t now = getRTCClock()->getCurrentTimeUnique();
  memcpy(reply_data, &now, 4);   // response packets always prefixed with timestamp
  reply_data[4] = RESP_SERVER_LOGIN_OK;
  reply_data[5] = 0;
  reply_data[6] = client->isAdmin() ? 1 : 0;
  reply_data[7] = client->permissions;
  getRNG()->random(&reply_data[8], 4);   // random blob to help packet-hash uniqueness
  reply_data[12] = FIRMWARE_VER_LEVEL;

#if MESH_ENABLE_RADIO_PRESETS
  // A fresh strict-admin login keeps a remotely loaded radio preset.
  if (client->isAdmin()) _cli.radioPresets().onAdminLogin();
#endif
  return 13;  // reply length
}

#if defined(ESP32_PLATFORM) || defined(USER_GPIO_CONTROL)
void SensorMesh::onUserGpioTimerCompleted(uint8_t pin, uint8_t state,
                                          uint32_t request_id) {
  int client_index;
  uint8_t path_hash_size;
  uint8_t client_tag[UserGpioReplyTracker::CLIENT_TAG_SIZE];
  if (!_gpio_reply_tracker.takeRoute(pin, request_id, client_index,
                                     path_hash_size, client_tag)) {
    MESH_DEBUG_PRINTLN("GPIO %u timer complete: %s", pin,
                       UserGpio::stateName((UserGpio::State)state));
    return;
  }
  ClientInfo* client = NULL;
  if (client_index >= 0 && client_index < acl.getNumClients()) {
    ClientInfo* indexed = acl.getClientByIdx(client_index);
    if (UserGpioReplyTracker::matchesClient(indexed->id.pub_key, client_tag)) {
      client = indexed;
    }
  }
  if (client == NULL) {
    for (int i = 0; i < acl.getNumClients(); i++) {
      ClientInfo* candidate = acl.getClientByIdx(i);
      if (UserGpioReplyTracker::matchesClient(candidate->id.pub_key, client_tag)) {
        client = candidate;
        break;
      }
    }
  }
  if (client == NULL || !client->isAdmin()) return;

  uint8_t data[72];
  uint32_t timestamp = getRTCClock()->getCurrentTimeUnique();
  if (timestamp == request_id) timestamp++;
  memcpy(data, &timestamp, 4);
  data[4] = (TXT_TYPE_CLI_DATA << 2);
  const int text_len = snprintf((char*)&data[5], sizeof(data) - 5,
                                "> GPIO %u timer complete: %s", pin,
                                UserGpio::stateName((UserGpio::State)state));
  if (text_len <= 0) return;

  mesh::Packet* packet = createDatagram(PAYLOAD_TYPE_TXT_MSG, client->id,
                                        client->shared_secret, data,
                                        5 + (size_t)text_len);
  if (!packet) return;
  packet->radio_reply = true;  // delayed admin GPIO command completion
  if (!mesh::Packet::isValidPathLen(client->out_path_len)) {
    sendFlood(packet, CLI_REPLY_DELAY_MILLIS, path_hash_size);
  } else {
    sendDirect(packet, client->out_path, client->out_path_len,
               CLI_REPLY_DELAY_MILLIS);
  }
}
#endif

void SensorMesh::handleCommand(uint32_t sender_timestamp, char* command, char* reply,
                               int gpio_client_index,
                               uint8_t gpio_path_hash_size) {
  if (gpio_client_index >= 0 && sender_timestamp == 0) sender_timestamp = 1;
#if defined(ESP32_PLATFORM) || defined(USER_GPIO_CONTROL)
  const uint8_t* gpio_client_key = gpio_client_index >= 0 &&
      gpio_client_index < acl.getNumClients()
      ? acl.getClientByIdx(gpio_client_index)->id.pub_key : NULL;
  _gpio_reply_tracker.beginCommand(gpio_client_index, gpio_path_hash_size,
                                   gpio_client_key);
#endif
  if (region_load_active) {
    if (StrHelper::isBlank(command)) {
      region_map = temp_map;
      region_load_active = false;
      onDefaultRegionChanged(region_map.getDefaultRegion());
      sprintf(reply, "OK - loaded %d regions", region_map.getCount());
    } else {
      char* name = command;
      while (*name == ' ') name++;
      const int indent = name - command;
      char* end = name;
      while (RegionMap::is_name_char(*end)) end++;
      if (*end) *end++ = 0;
      while (*end && *end != 'F') end++;
      if (indent > 0 && indent < 8 && *name) {
        RegionEntry* parent = load_stack[indent - 1];
        if (parent) {
          RegionEntry* old = region_map.findByName(name);
          RegionEntry* next = temp_map.putRegion(
              name, parent->id, old ? old->id : 0);
          if (next) {
            next->flags = old ? old->flags
                              : (*end == 'F' ? 0 : REGION_DENY_FLOOD);
            load_stack[indent] = next;
          }
        }
      }
      reply[0] = 0;
    }
    return;
  }
  while (*command == ' ') command++;   // skip leading spaces

  if (strlen(command) > 4 && command[2] == '|') {  // optional prefix (for companion radio CLI)
    memcpy(reply, command, 3);  // reflect the prefix back
    reply += 3;
    command += 3;
  }

#if MESH_ENABLE_FLEET_CONTROL
  const char* hardware_command = command;
  if (mesh::hardwareCommand::apply(hardware_command,
          mesh::hardwareCommand::hardware(_cli.getBoard()->getManufacturerName()),
          "sensor", reply, 157)) return;
  command += hardware_command - command;
#endif
  mesh::cli::normalizeCommandVerb(command);

#if MESH_ENABLE_SENSOR_TRACKER
  if (sender_timestamp == 0 && tracker.enabled) {
    wakeTrackerRadio();
    tracker_awake_until = futureMillis(120000);
  }
  if (handleTrackerCommand(sender_timestamp, command, reply)) return;
#else
  if (strncmp(command, "get tracker", 11) == 0
      || strncmp(command, "set tracker.", 12) == 0) {
    strcpy(reply, "ERR: tracker unavailable on this build");
    return;
  }
#endif

  // first, see if this is a custom-handled CLI command (ie. in main.cpp)
  if (handleCustomCommand(sender_timestamp, command, reply)) {
    return;   // command has been handled
  }

  // handle sensor-specific CLI commands
  if (memcmp(command, "setperm ", 8) == 0) {   // format:  setperm {pubkey-hex} {permissions-int8}
    char* hex = &command[8];
    char* sp = strchr(hex, ' ');   // look for separator char
    if (sp == NULL) {
      strcpy(reply, "Err - bad params");
    } else {
      size_t hex_len = (size_t)(sp - hex);
      *sp++ = 0;   // replace space with null terminator

      uint8_t pubkey[PUB_KEY_SIZE];
      if (hex_len > 0 && hex_len <= PUB_KEY_SIZE * 2 && (hex_len & 1) == 0
          && mesh::Utils::fromHex(pubkey, (int)(hex_len / 2), hex)) {
        uint32_t perms;
        if (!mesh::cli::parseUnsignedIntegerStrict(sp, perms) || perms > UINT8_MAX) {
          strcpy(reply, "Err - permissions must be 0-255");
        } else if (acl.applyPermissions(self_id, pubkey, (int)(hex_len / 2), static_cast<uint8_t>(perms))) {
          mesh::scheduleLazyPersistenceMutation(
              dirty_contacts_expiry, contacts_save_failures,
              futureMillis(LAZY_CONTACTS_WRITE_DELAY));
          updateGpsTelemetryPolicy();
          strcpy(reply, "OK");
        } else {
          strcpy(reply, "Err - invalid params");
        }
      } else {
        strcpy(reply, "Err - bad pubkey");
      }
    }
  } else if (mesh::cli::handleACLGet(acl, command, reply, 160 - 3,
                                    sender_timestamp == 0)) {
    // The page fits one LoRa reply, including an optional CLI prefix.
  } else if (sender_timestamp == 0 && strcmp(command, "get acl") == 0) {
    Stream& console = mesh::usbConsolePort();
    console.println("ACL:");
    for (int i = 0; i < acl.getNumClients(); i++) {
      auto c = acl.getClientByIdx(i);
      if (c->permissions == 0) continue;  // skip deleted entries

      console.printf("%02X ", c->permissions);
      mesh::Utils::printHex(console, c->id.pub_key, PUB_KEY_SIZE);
      console.print('\n');
    }
    reply[0] = 0;
  } else if (strcmp(command, "io") == 0 || memcmp(command, "io ", 3) == 0) { // io {value}: write, io: read
    if (command[2] == ' ') { // it's a write
      uint32_t val = 0;
      uint32_t g = board.getGpio();
      bool ok;
      if (command[3] == 'r') { // reset bits
        ok = sscanf(&command[4], "%x", &val) == 1;
        val = g & ~val;
      } else if (command[3] == 's') { // set bits
        ok = sscanf(&command[4], "%x", &val) == 1;
        val |= g;
      } else if (command[3] == 't') { // toggle bits
        ok = sscanf(&command[4], "%x", &val) == 1;
        val ^= g;
      } else { // set value
        ok = sscanf(&command[3], "%x", &val) == 1;
      }
      if (!ok) {
        strcpy(reply, "Err - bad params");
        return;
      }
      board.setGpio(val);
    }
    sprintf(reply, "%x", board.getGpio());
  } else if (_clock_sync.handleCommand(command, reply)) {
    // handled by the role-independent mesh clock synchronizer
  } else{
    _cli.handleCommand(sender_timestamp, command, reply);  // common CLI commands
    updateGpsTelemetryPolicy();
#if MESH_ENABLE_SENSOR_TRACKER
    if (tracker.enabled) configureTrackerRuntime();
#endif
  }
}

void SensorMesh::onAdvertRecv(mesh::Packet* packet, const mesh::Identity& id,
                              uint32_t timestamp, const uint8_t* app_data,
                              size_t app_data_len) {
#if defined(USE_LR2021) && defined(MESHNOLOGY_W12) && defined(MESH_ENABLE_LR2021_AUTO_XTRIM) && MESH_ENABLE_LR2021_AUTO_XTRIM
  mesh::lr2021::observeLR2021AutoTrimAdvert(id.pub_key, timestamp,
      getRTCClock()->getCurrentTime(), packet->lr2021_frequency,
      !packet->radio_local && !packet->forwarded && packet->getPathHashCount() == 0);
#endif

#if defined(MESHCORE_HAS_COLOR_DISPLAY)
  mesh::ui::observeDisplayNightAdvert(packet, id, self_id, app_data,
                                     app_data_len, millis());
#endif
  mesh::Mesh::onAdvertRecv(packet, id, timestamp, app_data, app_data_len);
  _clock_sync.observeVerifiedAdvert(packet, id, timestamp);
#if MESH_ENABLE_SENSOR_TRACKER
  AdvertDataParser advert(app_data, app_data_len);
  if (tracker.enabled && !tracker_storage_fault && advert.isValid()
      && advert.getType() == ADV_TYPE_REPEATER && packet->getPathHashCount() == 0) {
    // RF activity can postpone recovery, never clear an outage or its cutoff.
    mesh::tracker::RouteState proposed;
    mesh::tracker::noteRepeater(tracker.route, getRTCClock()->getCurrentTime(), proposed);
    if (proposed.flags != tracker.route.flags) {
      mesh::tracker::TrackerRecord candidate = tracker;
      candidate.route = proposed;
      saveTrackerRecord(candidate);
    } else tracker.route = proposed;
  }
#endif
}

void SensorMesh::onGroupPacketRecv(mesh::Packet* packet) {
  _clock_sync.observeGroupPacket(packet);
}

mesh::DispatcherAction SensorMesh::onRecvPacket(mesh::Packet* packet) {
  recv_pkt_region = packet->isRouteFlood() ? region_map.findMatch(packet, REGION_DENY_FLOOD) : nullptr;
  return mesh::Mesh::onRecvPacket(packet);
}

void SensorMesh::onAnonDataRecv(mesh::Packet* packet, const uint8_t* secret, const mesh::Identity& sender, uint8_t* data, size_t len) {
  if (packet->getPayloadType() == PAYLOAD_TYPE_ANON_REQ) {  // received an initial request by a possible admin client (unknown at this stage)
    if (len < 4) {
      MESH_DEBUG_PRINTLN("Rejected incomplete anonymous request");
      return;
    }
    uint32_t timestamp;
    memcpy(&timestamp, data, 4);

    data[len] = 0;  // ensure null terminator
    uint8_t reply_len;
    if (data[4] == 0 || data[4] >= ' ') {   // is password, ie. a login request
      reply_len = handleLoginReq(sender, secret, timestamp, &data[4], packet->isRouteFlood());
    //} else if (data[4] == ANON_REQ_TYPE_*) {   // future type codes
      // TODO
    } else {
      reply_len = 0;  // unknown request type
    }

    if (reply_len == 0) return;   // invalid request

    if (packet->isRouteFlood()) {
      // let this sender know path TO here, so they can use sendDirect(), and ALSO encode the response
      mesh::Packet* path = createPathReturn(sender, secret, packet->path, packet->path_len,
                                            PAYLOAD_TYPE_RESPONSE, reply_data, reply_len);
      if (path) sendFloodReply(path, SERVER_RESPONSE_DELAY, packet->getPathHashSize());
    } else {
      mesh::Packet* reply = createDatagram(PAYLOAD_TYPE_RESPONSE, sender, secret, reply_data, reply_len);
      if (reply) sendFloodReply(reply, SERVER_RESPONSE_DELAY, packet->getPathHashSize());
    }
  }
}

int SensorMesh::searchPeersByHash(const uint8_t* hash) {
  int n = 0;
#if MESH_ENABLE_SENSOR_TRACKER
  // Give the full configured owner its own receive slot, independent of ACL
  // privilege. A public-key prefix match alone never authenticates a response.
  if (tracker.enabled && memcmp(tracker.owner, hash, PATH_HASH_SIZE) == 0) {
    matching_peer_indexes[n++] = -2;
  }
#endif
  for (int i = 0; i < acl.getNumClients() && n < MAX_SEARCH_RESULTS; i++) {
    if (acl.getClientByIdx(i)->id.isHashMatch(hash)) {
      matching_peer_indexes[n++] = i;  // store the INDEXES of matching contacts (for subsequent 'peer' methods)
    }
  }
  return n;
}

void SensorMesh::getPeerSharedSecret(uint8_t* dest_secret, int peer_idx) {
  if (peer_idx < 0 || peer_idx >= MAX_SEARCH_RESULTS) {
    memset(dest_secret, 0, PUB_KEY_SIZE);
    return;
  }
  int i = matching_peer_indexes[peer_idx];
#if MESH_ENABLE_SENSOR_TRACKER
  if (i == -2) { memcpy(dest_secret, tracker_secret, PUB_KEY_SIZE); return; }
#endif
  if (i >= 0 && i < acl.getNumClients()) {
    // lookup pre-calculated shared_secret
    memcpy(dest_secret, acl.getClientByIdx(i)->shared_secret, PUB_KEY_SIZE);
  } else {
    MESH_DEBUG_PRINTLN("getPeerSharedSecret: Invalid peer idx: %d", i);
  }
}

void SensorMesh::sendAckTo(const ClientInfo& dest, uint32_t ack_hash, uint8_t path_hash_size) {
  if (!mesh::Packet::isValidPathLen(dest.out_path_len)) {
    mesh::Packet* ack = createAck(ack_hash);
    if (ack) sendFloodScoped(default_scope, ack, TXT_ACK_DELAY, path_hash_size);
  } else {
    uint32_t d = TXT_ACK_DELAY;
    if (getExtraAckTransmitCount() > 0) {
      mesh::Packet* a1 = createMultiAck(ack_hash, 1);
      if (a1) sendDirect(a1, dest.out_path, dest.out_path_len, d);
      d += 300;
    }

    mesh::Packet* a2 = createAck(ack_hash);
    if (a2) sendDirect(a2, dest.out_path, dest.out_path_len, d);
  }
}

void SensorMesh::onPeerDataRecv(mesh::Packet* packet, uint8_t type, int sender_idx, const uint8_t* secret, uint8_t* data, size_t len) {
  if (sender_idx < 0 || sender_idx >= MAX_SEARCH_RESULTS) return;
  int i = matching_peer_indexes[sender_idx];
#if MESH_ENABLE_SENSOR_TRACKER
  if (i == -2) {
    if (handleTrackerResponse(packet, type, data, len)) return;
    i = -1;
    for (int index = 0; index < acl.getNumClients(); ++index) {
      if (acl.getClientByIdx(index)->id.matches(tracker.owner)) { i = index; break; }
    }
  }
#endif
  if (i < 0 || i >= acl.getNumClients()) {
    MESH_DEBUG_PRINTLN("onPeerDataRecv: Invalid sender idx: %d", i);
    return;
  }

  ClientInfo* from = acl.getClientByIdx(i);

  if (type == PAYLOAD_TYPE_REQ) {  // request (from a known contact)
    if (len < 5) return;  // timestamp plus request type must be present
    uint32_t timestamp;
    memcpy(&timestamp, data, 4);

    if (timestamp > from->last_timestamp) {  // prevent replay attacks
      const size_t reply_capacity =
          mesh::clientACLReplyCapacity(packet->isRouteFlood(), packet->path_len);
      uint8_t reply_len = handleRequest(from, timestamp, data[4], &data[5], len - 5, reply_capacity);
      if (reply_len == 0) return;  // invalid command

      bool reply_queued = false;
      if (packet->isRouteFlood()) {
        // let this sender know path TO here, so they can use sendDirect(), and ALSO encode the response
        mesh::Packet* path = createPathReturn(from->id, secret, packet->path, packet->path_len,
                                              PAYLOAD_TYPE_RESPONSE, reply_data, reply_len);
        if (path) reply_queued = sendFloodReply(path, SERVER_RESPONSE_DELAY, packet->getPathHashSize());
      } else {
        mesh::Packet* reply = createDatagram(PAYLOAD_TYPE_RESPONSE, from->id, secret, reply_data, reply_len);
        if (reply) {
          if (mesh::Packet::isValidPathLen(from->out_path_len)) {  // we have an out_path, so send DIRECT
            reply_queued = sendDirect(reply, from->out_path, from->out_path_len, SERVER_RESPONSE_DELAY);
          } else {
            reply_queued = sendFloodReply(reply, SERVER_RESPONSE_DELAY, packet->getPathHashSize());
          }
        }
      }
      if (reply_queued) {
        from->last_timestamp = timestamp;
        from->last_activity = getRTCClock()->getCurrentTime();
      }
    } else {
      MESH_DEBUG_PRINTLN("onPeerDataRecv: possible replay attack detected");
    }
  } else if (type == PAYLOAD_TYPE_TXT_MSG && len > 5 && from->isAdmin()) {   // a CLI command
    uint32_t sender_timestamp;
    memcpy(&sender_timestamp, data, 4);  // timestamp (by sender's RTC clock - which could be wrong)
    uint8_t flags = (data[4] >> 2);   // message attempt number, and other flags

    if (!mesh::isValidUtf8TextAndPadding(&data[5], len - 5)) {
      MESH_DEBUG_PRINTLN("onPeerDataRecv: invalid text payload! (id prefix: %02X:%02X)", from->id.pub_key[0], from->id.pub_key[1]);
      _err_flags |= ERR_EVENT_DIAG1;   // report in next Get Stats
    } else if (_reply_echo.matches(data, 5 + strnlen((const char *)&data[5], len - 5))) {
      MESH_DEBUG_PRINTLN("onPeerDataRecv: text is our own CLI reply");
    } else if (sender_timestamp > from->last_timestamp) {  // prevent replay attacks
      if (flags == TXT_TYPE_PLAIN) {
        bool handled = handleIncomingMsg(*from, sender_timestamp, &data[5], flags, len - 5);
        if (handled) { // if msg was handled then send an ack
          uint32_t ack_hash;    // calc truncated hash of the message timestamp + text + sender pub_key, to prove to sender that we got it
          mesh::Utils::sha256((uint8_t *) &ack_hash, 4, data, 5 + strlen((char *)&data[5]), from->id.pub_key, PUB_KEY_SIZE);

          if (packet->isRouteFlood()) {
            // let this sender know path TO here, so they can use sendDirect(), and ALSO encode the ACK
            mesh::Packet* path = createPathReturn(from->id, secret, packet->path, packet->path_len,
                                                  PAYLOAD_TYPE_ACK, (uint8_t *) &ack_hash, 4);
            if (path) sendFloodReply(path, TXT_ACK_DELAY, packet->getPathHashSize());
          } else {
            sendAckTo(*from, ack_hash, packet->getPathHashSize());
          }
        }
      } else if (flags == TXT_TYPE_CLI_DATA || flags == TXT_TYPE_CLI_COMMAND) {
        from->last_timestamp = sender_timestamp;
        from->last_activity = getRTCClock()->getCurrentTime();

        // len can be > original length, but 'text' will be padded with zeroes
        data[len] = 0; // need to make a C string again, with null terminator

        // Header, reflected CLI prefix, 160-byte reply text and terminator.
        uint8_t temp[169];
        char *command = (char *) &data[5];
        char *reply = (char *) &temp[5];
        *reply = 0;
        const uint32_t morse_mutation_before = _cli.morseReply().generation();
        _cli.morseReply().beginCommand(from->id.pub_key);
        handleCommand(sender_timestamp, command, reply, i,
                      packet->getPathHashSize());
        _cli.morseReply().endCommand();

        int text_len = strlen(reply);
        if (text_len > 0) {
          uint32_t timestamp = getRTCClock()->getCurrentTimeUnique();
          if (timestamp == sender_timestamp) {
            // WORKAROUND: the two timestamps need to be different, in the CLI view
            timestamp++;
          }
          memcpy(temp, &timestamp, 4);   // mostly an extra blob to help make packet_hash unique
          temp[4] = (TXT_TYPE_CLI_DATA << 2);
          _reply_echo.note(temp, 5 + text_len);

          auto reply = createDatagram(PAYLOAD_TYPE_TXT_MSG, from->id, secret, temp, 5 + text_len);
          if (reply) reply->radio_reply = true;  // authenticated admin CLI result
          const bool arms_morse = _cli.morseReply().generation() != morse_mutation_before;
          if (arms_morse) {
            _cli.morseReply().prepareReply(reply);
          }
          bool queued = false;
          if (reply) {
            if (!mesh::Packet::isValidPathLen(from->out_path_len)) {
              queued = sendFloodReply(reply, CLI_REPLY_DELAY_MILLIS, packet->getPathHashSize());
            } else {
              queued = sendDirect(reply, from->out_path, from->out_path_len, CLI_REPLY_DELAY_MILLIS);
            }
          }
          if (arms_morse) _cli.morseReply().armReply(reply, queued);
        }
      } else {
        MESH_DEBUG_PRINTLN("onPeerDataRecv: unsupported text type received: flags=%02x", (uint32_t)flags);
      }
    } else {
      MESH_DEBUG_PRINTLN("onPeerDataRecv: possible replay attack detected");
    }
  }
}

bool SensorMesh::handleIncomingMsg(ClientInfo& from, uint32_t timestamp, uint8_t* data, uint8_t flags, size_t len) {
  MESH_DEBUG_PRINT("handleIncomingMsg: unhandled msg from ");
  #ifdef MESH_DEBUG
  if (mesh::isUsbDebugLoggingEnabled()) {
    Stream& logging_port = mesh::usbLoggingPort();
    mesh::Utils::printHex(logging_port, from.id.pub_key, PUB_KEY_SIZE);
    logging_port.printf(": %s\n", data);
  }
  #endif
  return false;
}

void SensorMesh::servicePendingPrimaryRadioSettings(bool tx_gap) {
  if (!_cli.primaryRadioApplyReady(!hasOutbound() && _mgr->getOutboundTotal() == 0)) return;
  const bool revert_radio_due = revert_radio_at && millisHasNowPassed(revert_radio_at);
  const bool radio_apply_ready = !radio_apply_retry_at || millisHasNowPassed(radio_apply_retry_at);
  bool radio_apply_failed = false;
  if (revert_radio_due && !temp_radio_applied) {
    // Never apply a temporary channel after its window has already ended.
    set_radio_at = revert_radio_at = 0;
    radio_apply_retry_at = 0;
    radio_apply_failures = 0;
    MESH_DEBUG_PRINTLN("Temp radio params expired before apply");
  } else if (revert_radio_due && !hasOutbound() && radio_apply_ready) {
    if (applySavedRadioParams()) {
      set_radio_at = revert_radio_at = 0;
      temp_radio_applied = false;
      saved_radio_apply_pending = false;
      radio_apply_retry_at = 0;
      radio_apply_failures = 0;
      MESH_DEBUG_PRINTLN("Radio params restored");
    } else {
      radio_apply_failed = true;
    }
  } else if (set_radio_at && millisHasNowPassed(set_radio_at) && !hasOutbound()
             && radio_apply_ready) {
    uint32_t rx_us = _prefs.rx_ps_rx_us;
    uint32_t sleep_us = _prefs.rx_ps_sleep_us;
    bool timing_ok = true;
    const bool apply_rxps = _prefs.rx_powersaving_enabled && radio_driver.supportsRxPowerSaving();
    if (apply_rxps && _prefs.rx_ps_level != 0) {
      uint32_t preamble = _prefs.rx_ps_preamble ? _prefs.rx_ps_preamble
                                                : rxPowerSavingPreambleForParams(pending_sf, pending_bw);
      timing_ok = CommonCLI::calculateRxPowerSavingLevel(
          _prefs.rx_ps_level, pending_sf, pending_bw, preamble, &rx_us, &sleep_us, pending_preamble);
    }
    uint32_t timings[2] = {rx_us, sleep_us};
    const uint32_t* applied_timings = apply_rxps ? timings : NULL;
    if (timing_ok && _cli.radioProfiles().applyPrimary(
          pending_freq, pending_bw, pending_sf, pending_cr, true, pending_preamble, applied_timings) == mesh::RadioParamApplyResult::APPLIED) {
      set_radio_at = 0;
      active_cr = pending_cr;
      temp_radio_applied = true;
      radio_apply_retry_at = 0;
      radio_apply_failures = 0;
      MESH_DEBUG_PRINTLN("Temp radio params");
    } else {
      // A failed setParams() may have applied only a prefix of the tuple.
      // Ensure expiry restores the complete saved configuration.
      saved_radio_apply_pending = true;
      radio_apply_failed = true;
    }
  }

  if (saved_radio_apply_pending && !temp_radio_applied && (tx_gap || !hasOutbound())
      && radio_apply_ready && !radio_apply_failed) {
    if (applySavedRadioParams()) {
      saved_radio_apply_pending = false;
      radio_apply_retry_at = 0;
      radio_apply_failures = 0;
    } else {
      radio_apply_failed = true;
    }
  }
  if (radio_apply_failed) {
    radio_apply_retry_at = futureMillis(nextRadioApplyRetryDelay(radio_apply_failures));
  }
}

#if !MESH_ENABLE_SENSOR_TRACKER
void SensorMesh::onSendComplete(mesh::Packet* packet) {
  mesh::Mesh::onSendComplete(packet);
  _cli.servicePendingTxPower();
  _cli.morseReply().complete(packet);
  _cli.servicePendingRxSettings();
  _cli.radioProfiles().servicePendingTuning();
  servicePendingPrimaryRadioSettings(true);
}

void SensorMesh::onSendFail(mesh::Packet* packet) {
  mesh::Mesh::onSendFail(packet);
  _cli.morseReply().fail(packet);
}
#endif

void SensorMesh::onRadioProfileCopyQueued(mesh::Packet* packet,
                                         const mesh::Packet* original, uint8_t priority) {
  _cli.morseReply().copy(original, packet);
  mesh::Mesh::onRadioProfileCopyQueued(packet, original, priority);
}

#define CTL_TYPE_NODE_DISCOVER_REQ   0x80
#define CTL_TYPE_NODE_DISCOVER_RESP  0x90

void SensorMesh::onControlDataRecv(mesh::Packet* packet) {
  uint8_t type = packet->payload[0] & 0xF0;    // just test upper 4 bits
  if (type == CTL_TYPE_NODE_DISCOVER_REQ && packet->payload_len >= 6) {
    // TODO: apply rate limiting to these!
    int i = 1;
    uint8_t  filter = packet->payload[i++];
    uint32_t tag;
    memcpy(&tag, &packet->payload[i], 4); i += 4;
    uint32_t since;
    if (packet->payload_len >= i+4) {   // optional since field
      memcpy(&since, &packet->payload[i], 4); i += 4;
    } else {
      since = 0;
    }

    if ((filter & (1 << ADV_TYPE_SENSOR)) != 0 && _prefs.discovery_mod_timestamp >= since) {
      bool prefix_only = packet->payload[0] & 1;
      uint8_t data[6 + PUB_KEY_SIZE];
      data[0] = CTL_TYPE_NODE_DISCOVER_RESP | ADV_TYPE_SENSOR;   // low 4-bits for node type
      data[1] = packet->_snr;   // let sender know the inbound SNR ( x 4)
      memcpy(&data[2], &tag, 4);     // include tag from request, for client to match to
      memcpy(&data[6], self_id.pub_key, PUB_KEY_SIZE);
      auto resp = createControlData(data,  prefix_only ? 6 + 8 : 6 + PUB_KEY_SIZE);
      if (resp) {
        sendZeroHop(resp, getRetransmitDelay(resp)*4);  // apply random delay (widened x4), as multiple nodes can respond to this
      }
    }
  }
}

bool SensorMesh::onPeerPathRecv(mesh::Packet* packet, int sender_idx, const uint8_t* secret, uint8_t* path, uint8_t path_len, uint8_t extra_type, uint8_t* extra, uint8_t extra_len) {
  if (sender_idx < 0 || sender_idx >= MAX_SEARCH_RESULTS) return false;
  int i = matching_peer_indexes[sender_idx];
#if MESH_ENABLE_SENSOR_TRACKER
  if (i == -2) {
    if (handleTrackerPath(packet, path, path_len, extra_type, extra, extra_len)) return false;
    i = -1;
    for (int index = 0; index < acl.getNumClients(); ++index) {
      if (acl.getClientByIdx(index)->id.matches(tracker.owner)) { i = index; break; }
    }
  }
#endif
  if (i < 0 || i >= acl.getNumClients()) {
    MESH_DEBUG_PRINTLN("onPeerPathRecv: Invalid sender idx: %d", i);
    return false;
  }

  ClientInfo* from = acl.getClientByIdx(i);

  MESH_DEBUG_PRINTLN("PATH to contact, path_len=%d", (uint32_t) path_len);
  // PATH has an authenticated sender but no timestamp/request nonce. Keep the
  // learned route in RAM only so an old replay cannot become durable.
  const bool persistence_allowed = mesh::clientPathPersistenceAllowed(
      from->permissions != 0, false /* no durable replay proof */);
  const mesh::ClientPathUpdateResult path_update =
      mesh::applyReceivedClientPath(
          *from, path, path_len, persistence_allowed, OUT_PATH_FORCE_FLOOD);
  (void)path_update;
  from->last_activity = getRTCClock()->getCurrentTime();

  // NOTE: no reciprocal path send!!
  return false;
}

void SensorMesh::onAckRecv(mesh::Packet* packet, uint32_t ack_crc) {
  if (num_alert_tasks > 0) {
    auto t = alert_tasks[0];   // check current alert task
    for (int i = 0; i < t->attempt; i++) {
      if (ack_crc == t->expected_acks[i]) {   // matching ACK!
        t->attempt = 4;  // signal to move to next contact
        t->send_expiry = 0;
        packet->markDoNotRetransmit();   // ACK was for this node, so don't retransmit
        return;
      }
    }
  }
}

SensorMesh::SensorMesh(mesh::MainBoard& board, mesh::Radio& radio, mesh::MillisecondClock& ms, mesh::RNG& rng, mesh::RTCClock& rtc, mesh::MeshTables& tables)
     : mesh::Mesh(radio, ms, rng, rtc, *new StaticPoolPacketManager(32, 48), tables),
      region_map(key_store), temp_map(key_store),
      _cli(board, rtc, sensors, region_map, acl, &_prefs, this),
      _clock_sync(radio, ms, rtc, acl, sensors, _prefs.tx_delay_factor, this),
      telemetry(mesh::CLIENT_ACL_DIRECT_REPLY_CAPACITY - 8)
{
  next_local_advert = next_flood_advert = 0;
  dirty_contacts_expiry = 0;
  contacts_save_failures = 0;
  last_read_time = 0U - SENSOR_READ_INTERVAL_MS;  // The first sensor read is due at boot.
  num_alert_tasks = 0;
  set_radio_at = revert_radio_at = 0;
  active_cr = LORA_CR;
  temp_radio_applied = false;
  saved_radio_apply_pending = false;
  radio_apply_retry_at = 0;
  radio_apply_failures = 0;
  recv_pkt_region = nullptr;
  region_load_active = false;

  // defaults
  _prefs.airtime_factor = 1.0;    // one half
  _prefs.rx_delay_base =   0.0f;  // turn off by default, was 10.0;
  _prefs.tx_delay_factor = 0.5f;   // was 0.25f
  _prefs.direct_tx_delay_factor = 0.2f; // was zero
  StrHelper::strncpy(_prefs.node_name, ADVERT_NAME, sizeof(_prefs.node_name));
  _prefs.node_lat = ADVERT_LAT;
  _prefs.node_lon = ADVERT_LON;
  StrHelper::strncpy(_prefs.password, ADMIN_PASSWORD, sizeof(_prefs.password));
  _prefs.freq = LORA_FREQ;
  _prefs.sf = LORA_SF;
  _prefs.bw = LORA_BW;
  _prefs.cr = LORA_CR;
  _prefs.tx_power_dbm = LORA_TX_POWER;
  _prefs.advert_interval = 1;  // default to 2 minutes for NEW installs
  _prefs.flood_advert_interval = 0;   // disabled
  _prefs.disable_fwd = true;
  _prefs.flood_max = 64;
  _prefs.flood_channel_data_enabled = 1;
  _prefs.flood_retry_group_max_path = FLOOD_RETRY_GROUP_MAX_PATH_DEFAULT;
  _prefs.interference_threshold = 0;  // disabled
  _prefs.radio_fem_rxgain = 0;        // LoRa FEM RX gain off by default (FEM boards)
  _prefs.cad_enabled = DEFAULT_CAD_ENABLED;
  _prefs.powersaving_enabled = DEFAULT_POWERSAVING_ENABLED ? 1 : 0;
  _prefs.rx_powersaving_enabled = DEFAULT_RXPS_ENABLED ? 1 : 0;
  _prefs.rx_ps_level = DEFAULT_RXPS_LEVEL;
  _prefs.rx_ps_preamble = DEFAULT_RXPS_PREAMBLE;
  _prefs.rx_ps_rx_us = RX_POWERSAVING_DEFAULT_RX_US;
  _prefs.rx_ps_sleep_us = RX_POWERSAVING_DEFAULT_SLEEP_US;

  // GPS defaults
  _prefs.gps_enabled = 0;
  _prefs.gps_interval = 0;
  _prefs.advert_loc_policy = DEFAULT_ADVERT_LOC_POLICY;
  _prefs.radio_fem_rxgain = 0;
  _prefs.radio_fem_txgain = 0;

  memset(default_scope.key, 0, sizeof(default_scope.key));
}

void SensorMesh::begin(FILESYSTEM* fs) {
  // RXPS timing uses floating point. On ESP32 the global constructor
  // can run before the FPU is available. Set defaults before loading prefs.
  recalcRxPowerSavingFromLevel(_prefs.rx_ps_level, _prefs.sf, _prefs.bw,
                               _prefs.rx_ps_preamble, _prefs.primary_radio_preamble, &_prefs.rx_ps_rx_us,
                               &_prefs.rx_ps_sleep_us);
  mesh::Mesh::begin();
  _fs = fs;
  // load persisted prefs
  _cli.loadPrefs(_fs);
  _cli.beginManagement(*this, _fs);

  acl.load(_fs, self_id);
  const bool regions_loaded = region_map.load(_fs);
  _cli.onRegionsLoaded(_fs, regions_loaded);
  _clock_sync.begin(_fs);
  updateGpsTelemetryPolicy();

  // establish default-scope
  {
    RegionEntry* r = region_map.getDefaultRegion();
    if (r) {
      region_map.getTransportKeysFor(*r, &default_scope, 1);
    } else {
#ifdef DEFAULT_FLOOD_SCOPE_NAME
      r = region_map.findByName(DEFAULT_FLOOD_SCOPE_NAME);
      if (r == NULL) {
        r = region_map.putRegion(DEFAULT_FLOOD_SCOPE_NAME, 0);  // auto-create the default scope region
        if (r) { r->flags = 0; }   // Allow-flood
      }
      if (r) {
        region_map.setDefaultRegion(r);
        region_map.getTransportKeysFor(*r, &default_scope, 1);
      }
#endif
    }
  }

  saved_radio_apply_pending = !applySavedRadioParams();
  const bool fem_gain_changed = board.canControlLoRaFemLna()
      && board.isLoRaFemLnaEnabled() != (_prefs.radio_fem_rxgain != 0);
  if (board.setLoRaFemLnaEnabled(_prefs.radio_fem_rxgain) && fem_gain_changed) {
    _radio->recalibrateNoiseFloor();
  }
  board.setLoRaFemPaGainEnabled(_prefs.radio_fem_txgain);
  setRxPowerSaving(_prefs.rx_powersaving_enabled, _prefs.rx_ps_rx_us, _prefs.rx_ps_sleep_us);

  board.attachDynamicPrefs(_prefs.getCustom());

  updateAdvertTimer();
  updateFloodAdvertTimer();


#if ENV_INCLUDE_GPS == 1
  applyGpsPrefs();
#endif
#if MESH_ENABLE_SENSOR_TRACKER
  const auto tracker_load = tracker_storage_available
      ? mesh::tracker::loadTracker(_fs, tracker)
      : mesh::tracker::StoreResult::Unavailable;
  tracker_storage_fault = tracker_load != mesh::tracker::StoreResult::Success
      && tracker_load != mesh::tracker::StoreResult::NotFound;
  if (tracker_storage_fault) tracker.enabled = false;
  tracker_boot_anchor = getRTCClock()->getCurrentTime();
  configureTrackerRuntime();
#endif
}

bool SensorMesh::applySavedRadioParams() {
#if defined(USE_LR2021)
  uint8_t extra_sf_count = 0;
  const auto* profiles = radio_driver.profiles();
  const bool side_detectors_allowed = !profiles || !profiles->enabled();
  if (!mesh::lr2021::storedSideDetectorCount(_prefs.extra_sf, extra_sf_count)
      || !mesh::lr2021::validateSideDetectorSFs(
          _prefs.extra_sf, extra_sf_count, _prefs.sf, _prefs.bw)) {
    // Clear the wrapper's cached list even during radio2 scanning; otherwise
    // disabling radio2 could restore this now-invalid list from RAM.
    if (!radio_driver.configSideDetectors(nullptr, 0, _prefs.bw)) return false;
    memset(_prefs.extra_sf, 0, sizeof(_prefs.extra_sf));
    extra_sf_count = 0;
    savePrefs();
  }
#endif
  // A busy radio can accept the tuple before deferring TX power. Recovery
  // is complete only after both saved settings have been accepted.
#if !defined(USE_LR2021)
  if (radio_driver.supportsRxBoostedGainMode()
      && !radio_driver.setRxBoostedGainMode(_prefs.rx_boosted_gain)) return false;
#endif
  uint32_t timings[2] = {_prefs.rx_ps_rx_us, _prefs.rx_ps_sleep_us};
  const uint32_t* applied_timings = _prefs.rx_powersaving_enabled
      && radio_driver.supportsRxPowerSaving() ? timings : NULL;
  if (_cli.radioProfiles().applyPrimary(
        _prefs.freq, _prefs.bw, _prefs.sf, _prefs.cr, false,
        _cli.radioProfiles().primaryPreamble(), applied_timings) != mesh::RadioParamApplyResult::APPLIED) {
    return false;
  }
  active_cr = _prefs.cr;
#if defined(USE_LR2021)
  // Primary admission owns the bounded unfinished-RX handoff. Applying gain
  // first could keep that accepted command from ever reaching admission.
  if (radio_driver.supportsRxBoostedGainMode()
      && !radio_driver.setRxBoostedGainMode(_prefs.rx_boosted_gain)) return false;
#endif
#if defined(USE_LR2021)
  if ((side_detectors_allowed || extra_sf_count > 0)
      && !radio_driver.configSideDetectors(_prefs.extra_sf, extra_sf_count, _prefs.bw)) return false;
#endif
  return radio_driver.setTxPower(_prefs.tx_power_dbm);
}

bool SensorMesh::formatFileSystem() {
#if defined(NRF52_PLATFORM) || defined(STM32_PLATFORM)
#if defined(NRF52_PLATFORM) && defined(ENABLE_OTA)
  if (!mesh::storage::bootStorageEmpty(&InternalFS)) return false;
#endif
    return InternalFS.format();
#elif defined(RP2040_PLATFORM)
    return LittleFS.format();
#elif defined(ESP32)
    return SPIFFS.format();
#else
    #error "need to implement file system erase"
    return false;
#endif
}

bool SensorMesh::saveIdentity(const mesh::LocalIdentity& new_id) {
#if defined(NRF52_PLATFORM) || defined(STM32_PLATFORM)
  IdentityStore store(*_fs, "");
#elif defined(ESP32)
  IdentityStore store(*_fs, "/identity");
#elif defined(RP2040_PLATFORM)
  IdentityStore store(*_fs, "/identity");
#else
  #error "need to define saveIdentity()"
#endif
  return store.saveWithRetry("_main", new_id);
}

void SensorMesh::applyTempRadioParams(float freq, float bw, uint8_t sf, uint8_t cr, int timeout_mins, uint16_t preamble) {
  pending_preamble = preamble;
  radio_apply_retry_at = 0;
  radio_apply_failures = 0;
  set_radio_at = futureMillis(2000);   // give CLI reply some time to be sent back, before applying temp radio params
  pending_freq = freq;
  pending_bw = bw;
  pending_sf = sf;
  pending_cr = cr;

  revert_radio_at = futureMillis(2000 + timeout_mins*60*1000);   // schedule when to revert radio params
}

bool SensorMesh::scheduleNormalRadio() {
  // Keep the reply on the current tuple, then let the existing safe restore
  // path wait for an idle outbound queue before touching the radio.
  set_radio_at = 0;
  revert_radio_at = futureMillis(1);
  saved_radio_apply_pending = true;
  radio_apply_retry_at = 0;
  radio_apply_failures = 0;
  return true;
}

bool SensorMesh::sendFloodScoped(const TransportKey& scope, mesh::Packet* packet,
                                 uint32_t delay_millis, uint8_t path_hash_size) {
  if (scope.isNull()) {
    return sendFlood(packet, delay_millis, path_hash_size);
  } else {
    uint16_t codes[2] = {scope.calcTransportCode(packet), 0};
    return sendFlood(packet, codes, delay_millis, path_hash_size);
  }
}

bool SensorMesh::sendFloodReply(mesh::Packet* packet,
                                unsigned long delay_millis,
                                uint8_t path_hash_size) {
  TransportKey request_scope;
  const bool wildcard = recv_pkt_region && recv_pkt_region->isWildcard();
  const bool request_scope_known = recv_pkt_region && !wildcard
      && region_map.getTransportKeysFor(*recv_pkt_region, &request_scope, 1) > 0;
  switch (mesh::chooseReplyScope(request_scope_known, wildcard,
                                 !default_scope.isNull())) {
    case mesh::REPLY_SCOPE_REQUEST:
      return sendFloodScoped(request_scope, packet, delay_millis, path_hash_size);
    case mesh::REPLY_SCOPE_DEFAULT:
      return sendFloodScoped(default_scope, packet, delay_millis, path_hash_size);
    case mesh::REPLY_SCOPE_NONE:
      return sendFlood(packet, delay_millis, path_hash_size);
  }
  return false;
}

void SensorMesh::sendSelfAdvertisement(int delay_millis, bool flood) {
  if (isTrackerModeEnabled()) return;
  mesh::Packet* pkt = createSelfAdvert();
  if (pkt) {
    if (flood) {
      sendFloodScoped(default_scope, pkt, delay_millis, _prefs.path_hash_mode + 1);
    } else {
      sendZeroHop(pkt, delay_millis);
    }
  } else {
    MESH_DEBUG_PRINTLN("ERROR: unable to create advertisement packet!");
  }
}

void SensorMesh::updateAdvertTimer() {
  if (isTrackerModeEnabled()) { next_local_advert = 0; return; }
  if (_prefs.advert_interval > 0) {  // schedule local advert timer
    next_local_advert = futureMillis((int)((uint32_t)_prefs.advert_interval * 2 * 60 * 1000));
  } else {
    next_local_advert = 0;  // stop the timer
  }
}
bool SensorMesh::canSendSecondaryFloodAdvert() const {
  return !_prefs.radio2_flood_advert_disabled && !isTrackerModeEnabled()
      && mesh::radio2FloodAdvertEligible(_radio->profiles());
}

void SensorMesh::updateFloodAdvertTimer() {
  if (isTrackerModeEnabled()) {
    next_flood_advert = 0;
    secondary_flood_advert.schedule(millis(), 0, false);
    return;
  }
  if (_prefs.flood_advert_interval > 0) {  // schedule flood advert timer
    const uint32_t interval = ((uint32_t)_prefs.flood_advert_interval) * 60UL * 60UL * 1000UL;
    next_flood_advert = futureMillis(interval);
    secondary_flood_advert.schedule(millis(), interval, canSendSecondaryFloodAdvert());
  } else {
    next_flood_advert = 0;  // stop the timer
    secondary_flood_advert.schedule(millis(), 0, false);
  }
}

bool SensorMesh::setTxPower(int8_t power_dbm) {
  return radio_driver.setTxPower(power_dbm);
}

mesh::RadioParamApplyResult SensorMesh::trySetTxPower(int8_t power_dbm) {
  return radio_driver.trySetTxPower(power_dbm);
}

#if defined(MESH_HIL_TX_FREQ_MHZ)
bool SensorMesh::isTxPowerApplied(int8_t power_dbm) const {
  return radio_driver.isTxPowerApplied(power_dbm);
}
#endif

bool SensorMesh::setRxPowerSaving(bool enable, uint32_t rx_us, uint32_t sleep_us) {
  return radio_driver.setRxPowerSaving(enable, rx_us, sleep_us);
}

bool SensorMesh::supportsRxPowerSaving() const {
  return radio_driver.supportsRxPowerSaving();
}

mesh::RadioParamApplyResult SensorMesh::trySetRxPowerSaving(bool enable, uint32_t rx_us, uint32_t sleep_us) {
  return radio_driver.trySetRxPowerSaving(enable, rx_us, sleep_us);
}

bool SensorMesh::supportsRxPowerSavingRfRxDisable() const {
  return radio_driver.supportsRxPowerSavingRfRxDisable();
}

mesh::RadioParamApplyResult SensorMesh::trySetRxPowerSavingRfRxDisabled(bool disabled) {
  return radio_driver.trySetRxPowerSavingRfRxDisabled(disabled);
}

bool SensorMesh::isRxPowerSavingRfRxDisabled() const {
  return radio_driver.isRxPowerSavingRfRxDisabled();
}

bool SensorMesh::supportsRxBoostedGain() const {
  return radio_driver.supportsRxBoostedGainMode();
}

mesh::RadioParamApplyResult SensorMesh::trySetRxBoostedGain(bool enable) {
  return radio_driver.trySetRxBoostedGainMode(enable);
}

#if defined(USE_LR2021)
mesh::RadioParamApplyResult SensorMesh::tryConfigSideDetectors(const uint8_t sideDetSFs[], uint8_t num, float bw) {
  return radio_driver.tryConfigSideDetectors(sideDetSFs, num, bw);
}
#endif
void SensorMesh::getRxPsWatchdogCounts(uint32_t* soft, uint32_t* hard) {
  *soft = radio_driver.getRxPsWatchdogSoftCount();
  *hard = radio_driver.getRxPsWatchdogHardCount();
}


void SensorMesh::formatStatsReply(char *reply) {
  StatsFormatHelper::formatCoreStats(reply, board, *_ms, _err_flags, _mgr);
}

void SensorMesh::formatRadioStatsReply(char *reply) {
  StatsFormatHelper::formatRadioStats(reply, _radio, radio_driver, getTotalAirTime(), getReceiveAirTime());
}

void SensorMesh::formatPacketStatsReply(char *reply) {
  StatsFormatHelper::formatPacketStats(reply, radio_driver, getNumSentFlood(), getNumSentDirect(), 
                                       getNumRecvFlood(), getNumRecvDirect());
}

float SensorMesh::getTelemValue(uint8_t channel, uint8_t type) {
  return findTelemValue(telemetry.getBuffer(), telemetry.getSize(), channel, type, 0.0f);
}

bool  SensorMesh::getGPS(uint8_t channel, float& lat, float& lon, float& alt) {
  if (channel == TELEM_CHANNEL_SELF) {
    lat = sensors.node_lat;
    lon = sensors.node_lon;
    alt = sensors.node_altitude;
    return true;
  }
  // REVISIT: custom GPS channels??
  return false;
}

void SensorMesh::loop() {
#if MESH_ENABLE_FHSS
  if (!saved_radio_apply_pending) _cli.radioProfiles().restoreHopping();
#endif
#if MESH_WARM_RX_REFRESH
  if (_radio && _radio->serviceAGCMaintenanceFastLane()) return;
#endif
#if MESH_ENABLE_SENSOR_TRACKER
  // Retire observed expiry even during Morse deferral. A retained deadline
  // otherwise looks future again after half the 32-bit millis range.
  if (tracker_awake_until && millisHasNowPassed(tracker_awake_until)) {
    tracker_awake_until = 0;
  }
  if (!mesh::morseTimingActive(_radio) && tracker.enabled && trackerNeedsRadio()) wakeTrackerRadio();
#endif
  _cli.loop();
  mesh::Mesh::loop();
#if MESH_WARM_RX_REFRESH
  if (_radio && _radio->isAGCMaintenanceActive()) return;
#endif
#if defined(MESHCORE_HAS_COLOR_DISPLAY)
  if (!mesh::morseTimingActive(_radio)) {
    mesh::ui::refreshDisplayNightLocation(sensors, getRTCClock()->getCurrentTime(), millis());
  }
#endif
  // Do not consume sensor/advert/write deadlines during timed Morse capture.
  // USB command service and the physical radio continue on every pass.
  if (mesh::morseTimingActive(_radio)) return;
  _clock_sync.loop();
#if MESH_ENABLE_SENSOR_TRACKER
  serviceTracker();
#endif

  if (next_flood_advert && millisHasNowPassed(next_flood_advert)) {
    mesh::Packet* pkt = createSelfAdvert();
    unsigned long delay_millis = 0;
    if (pkt) {
      if (!_prefs.radio2_flood_advert_disabled) pkt->tx_radio = mesh::RADIO_TX_PRIMARY;
      sendFloodScoped(default_scope, pkt, delay_millis, _prefs.path_hash_mode + 1);
    }

    updateFloodAdvertTimer();   // schedule next flood advert
    updateAdvertTimer();   // also schedule local advert (so they don't overlap)
  } else if (next_local_advert && millisHasNowPassed(next_local_advert)) {
    mesh::Packet* pkt = createSelfAdvert();
    if (pkt) sendZeroHop(pkt);

    updateAdvertTimer();   // schedule next local advert
  }

  if (secondary_flood_advert.service(millis(), canSendSecondaryFloodAdvert())) {
    mesh::Packet* pkt = createSelfAdvert();
    if (pkt) {
      mesh::targetRadio2FloodAdvert(*pkt);
      sendFloodScoped(default_scope, pkt, 0, _prefs.path_hash_mode + 1);
    }
  }

  servicePendingPrimaryRadioSettings();

  uint32_t curr = getRTCClock()->getCurrentTime();
  if (static_cast<uint32_t>(millis() - last_read_time) >= SENSOR_READ_INTERVAL_MS) {
    telemetry.reset();
    telemetry.addVoltage(TELEM_CHANNEL_SELF, mesh::power::reportBatteryReading(board.getBattMilliVolts(), millis()) / 1000.0f);
    // query other sensors -- target specific
    sensors.querySensors(TELEM_PERM_BASE | TELEM_PERM_ENVIRONMENT, telemetry);
    const float temperature = board.getMCUTemperature();
    if (!isnan(temperature)) {
      telemetry.addTemperature(TELEM_CHANNEL_SELF, temperature);
    }

    for (int i = 0; i < acl.getNumClients(); i++) {
      if (isTrackerModeEnabled()) break; // Check-in replaces background pushes.
      ClientInfo* client = acl.getClientByIdx(i);
      if ((client->permissions & PERM_ACL_ROLE_MASK) < PERM_ACL_READ_ONLY
          || client->extra.sensor.scope_region_id == 0
          || client->extra.sensor.min_deltas_len == 0
          || curr > client->extra.sensor.expiry_timestamp) {
        continue;
      }
      RegionEntry* region =
          region_map.findById(client->extra.sensor.scope_region_id);
      if (!region || !telemHasChanged(client)) continue;
      TransportKey scope;
      if (region_map.getTransportKeysFor(*region, &scope, 1) == 0) continue;
      const uint8_t telemetry_len = telemetry.getSize();
      if (telemetry_len > mesh::CLIENT_ACL_DIRECT_REPLY_CAPACITY - 8) continue;
      memcpy(reply_data, &client->extra.sensor.push_tag, 4);
      const uint32_t timestamp = getRTCClock()->getCurrentTimeUnique();
      memcpy(&reply_data[4], &timestamp, 4);
      memcpy(&reply_data[8], telemetry.getBuffer(), telemetry_len);
      mesh::Packet* reply = createDatagram(
          PAYLOAD_TYPE_RESPONSE, client->id, client->shared_secret,
          reply_data, 8 + telemetry_len);
      if (reply) {
        const bool queued = mesh::Packet::isValidPathLen(client->out_path_len)
            ? sendDirect(reply, client->out_path, client->out_path_len, 0)
            : sendFloodScoped(scope, reply, 0, _prefs.path_hash_mode + 1);
        if (queued) snapshotTelemetry(client);
      }
    }

    onSensorDataRead();

    last_read_time = millis();
  }

  // check the alert send queue
  if (num_alert_tasks > 0 && !isTrackerModeEnabled()) {
    auto t = alert_tasks[0];   // process head of queue

    if (millisHasNowPassed(t->send_expiry)) {  // next send needed?
      if (t->attempt >= 4) {  // max attempts reached, try next contact
        t->curr_contact_idx++;
        if (t->curr_contact_idx >= acl.getNumClients()) {  // no more contacts to try?
          num_alert_tasks--;   // remove t from queue
          for (int i = 0; i < num_alert_tasks; i++) {
            alert_tasks[i] = alert_tasks[i + 1];
          }
        } else {
          auto c = acl.getClientByIdx(t->curr_contact_idx);
          uint16_t pri_mask = (t->pri == HIGH_PRI_ALERT) ? PERM_RECV_ALERTS_HI : PERM_RECV_ALERTS_LO;

          if (c->permissions & pri_mask) {   // contact wants alert
            // reset attempts
            t->attempt = (t->pri == LOW_PRI_ALERT) ? 3 : 0;   // Low pri alerts, start at attempt #3 (ie. only make ONE attempt)
            t->timestamp = getRTCClock()->getCurrentTimeUnique();   // need unique timestamp per contact

            sendAlert(c, t);  // NOTE: modifies attempt, expected_acks[] and send_expiry
          } else {
            // next contact tested in next ::loop()
          }
        }
      } else if (t->curr_contact_idx < acl.getNumClients()) {
        auto c = acl.getClientByIdx(t->curr_contact_idx);   // send next attempt
        sendAlert(c, t);  // NOTE: modifies attempt, expected_acks[] and send_expiry
      } else {
        // contact list has likely been modified while waiting for alert ACK, cancel this task
        t->attempt = 4;   // next ::loop() will remove t from queue
      }
    }
  }

  // pending dirty contacts write needed?
  if (dirty_contacts_expiry && millisHasNowPassed(dirty_contacts_expiry)) {
#if defined(ESP32_PLATFORM) && MESH_ENABLE_FHSS
    const bool saved = mesh::esp32::saveWhileHopping(_radio, [this]() {
      return acl.save(_fs);
    });
#else
    const bool saved = acl.save(_fs);
#endif
    if (saved) {
      mesh::resetLazyPersistenceAfterSuccess(
          dirty_contacts_expiry, contacts_save_failures);
    } else {
      const uint32_t retry_delay =
          mesh::recordLazyPersistenceSaveFailure(
              contacts_save_failures, LAZY_CONTACTS_WRITE_DELAY,
              mesh::LAZY_PERSISTENCE_MAX_RETRY_DELAY_MILLIS);
      mesh::completeLazyPersistenceSave(
          dirty_contacts_expiry, false, futureMillis(retry_delay));
      MESH_DEBUG_PRINTLN(
          "ERROR: contacts save failed; retry in %lu ms",
          (unsigned long)retry_delay);
    }
  }
#if defined(ENABLE_OTA) && OTA_DYNAMIC_CONTEXT
  mesh::ota::ota_service_temp_radio_context(isAnyTempRadioActive());
#endif
}

bool SensorMesh::isMillisTimerDue(unsigned long timestamp) const {
  return timestamp && millisHasNowPassed(timestamp);
}

uint32_t SensorMesh::limitSleepToMillisTimer(unsigned long timestamp,
                                            uint32_t sleep_ms) const {
  if (!timestamp || sleep_ms == 0) return sleep_ms;

  const uint32_t now = millis();
  if ((int32_t)(now - (uint32_t)timestamp) >= 0) return 0;

  // Keep the millis arithmetic 32-bit, including on native test hosts.
  const uint32_t remaining_ms = (uint32_t)timestamp - now;
  return remaining_ms < sleep_ms ? remaining_ms : sleep_ms;
}

bool SensorMesh::hasPendingWork() const {
  return pendingWorkReason() != 0;
}

mesh::powerdiag::Mask SensorMesh::pendingWorkReason() const {
  using mesh::powerdiag::mask;
  using mesh::powerdiag::Reason;
#if MESH_ENABLE_SENSOR_TRACKER
  if (tracker.enabled && (tracker_pending || tracker_acquiring
      || (tracker_awake_until && !millisHasNowPassed(tracker_awake_until))
      || (!tracker_storage_fault && getRTCClock()->getCurrentTime() >= tracker_next_check))) return mask(Reason::Tracker);
#endif
  if (!canIdleDualRadio()) return mask(Reason::DualRadio);
  if (hasPendingOtaApply()) return mask(Reason::Ota);
  if (_cli.hasActiveUserGpioTimer() || _cli.hasPendingRadioSettings()) return mask(Reason::Scheduled);
  if (radio_driver.isWatchdogObserving()) return mask(Reason::RadioWatchdog);
  uint32_t noise_floor_delay_ms;
  if (getNextNoiseFloorWakeDelay(noise_floor_delay_ms) && noise_floor_delay_ms == 0)
    return mask(Reason::Calibration);
  if (hasQueuedWorkDue()) return mask(Reason::Queue);
  if (hasRetryWorkDue()) return mask(Reason::Retry);
  if (isMillisTimerDue(next_flood_advert)
      || isMillisTimerDue(next_local_advert)
      || isMillisTimerDue(secondary_flood_advert.sleepDeadline(canSendSecondaryFloodAdvert()))
      || isMillisTimerDue(dirty_contacts_expiry)) return mask(Reason::Scheduled);
  if (num_alert_tasks > 0
      && isMillisTimerDue(alert_tasks[0]->send_expiry)) return mask(Reason::Scheduled);

  const bool radio_apply_backoff = radio_apply_retry_at
      && !millisHasNowPassed(radio_apply_retry_at);
  if (!radio_apply_backoff
      && (isMillisTimerDue(set_radio_at) || isMillisTimerDue(revert_radio_at)
          || (saved_radio_apply_pending && !temp_radio_applied))) return mask(Reason::Scheduled);

  return static_cast<uint32_t>(millis() - last_read_time) >= SENSOR_READ_INTERVAL_MS
      ? mask(Reason::Scheduled) : 0;
}

uint32_t SensorMesh::getPowerSaveSleepSeconds(uint32_t max_secs) const {
  return mesh::power::powerSaveSleepSeconds(getPowerSaveSleepMilliseconds(
      mesh::power::secondsToSleepMilliseconds(max_secs)));
}

uint32_t SensorMesh::getPowerSaveSleepMilliseconds(uint32_t max_ms) const {
  using mesh::powerdiag::mask;
  using mesh::powerdiag::Reason;
  const mesh::powerdiag::Mask pending = max_ms ? pendingWorkReason() : mask(Reason::NoWake);
  if (pending) {
    if (mesh::powerdiag::enabled()) mesh::powerdiag::decision(pending, millis());
    return 0;
  }

  mesh::powerdiag::Mask blocked = 0;
  uint32_t sleep_ms = max_ms;
#if MESH_ENABLE_SENSOR_TRACKER
  if (tracker.enabled && !tracker_storage_fault) {
    const uint32_t now = getRTCClock()->getCurrentTime();
    if (now >= tracker_next_check) {
      if (mesh::powerdiag::enabled()) mesh::powerdiag::decision(mask(Reason::Tracker), millis());
      return 0;
    }
    const uint32_t until_check = mesh::power::secondsToSleepMilliseconds(tracker_next_check - now);
    if (until_check < sleep_ms) sleep_ms = until_check;
  }
#endif
  uint32_t wake_delay_ms;
  if (getNextQueueWakeDelay(wake_delay_ms)) {
    if (wake_delay_ms < sleep_ms) sleep_ms = wake_delay_ms;
    if (wake_delay_ms == 0) blocked |= mask(Reason::Queue);
  }
#if MESH_ENABLE_SENSOR_TRACKER && MESH_ENABLE_TX_BEACONS
  // The normal queue query omits RF maintenance while radio_available is
  // false. A tracker's deliberate RF sleep must not hide its next beacon.
  if (tracker.enabled && getNextBeaconWakeDelay(wake_delay_ms)) {
    if (wake_delay_ms < sleep_ms) sleep_ms = wake_delay_ms;
    if (wake_delay_ms == 0) blocked |= mask(Reason::Queue);
  }
#endif
  if (getNextRetryWakeDelay(wake_delay_ms)) {
    if (wake_delay_ms < sleep_ms) sleep_ms = wake_delay_ms;
    if (wake_delay_ms == 0) blocked |= mask(Reason::Retry);
  }

  const uint32_t before_scheduled = sleep_ms;
  sleep_ms = limitSleepToMillisTimer(next_flood_advert, sleep_ms);
  sleep_ms = limitSleepToMillisTimer(secondary_flood_advert.sleepDeadline(canSendSecondaryFloodAdvert()), sleep_ms);
  sleep_ms = limitSleepToMillisTimer(next_local_advert, sleep_ms);
  sleep_ms = limitSleepToMillisTimer(dirty_contacts_expiry, sleep_ms);
  if (num_alert_tasks > 0) {
    sleep_ms = limitSleepToMillisTimer(alert_tasks[0]->send_expiry,
                                       sleep_ms);
  }

  const bool radio_apply_backoff = radio_apply_retry_at
      && !millisHasNowPassed(radio_apply_retry_at);
  if (radio_apply_backoff) {
    sleep_ms = limitSleepToMillisTimer(radio_apply_retry_at, sleep_ms);
  } else {
    sleep_ms = limitSleepToMillisTimer(set_radio_at, sleep_ms);
    sleep_ms = limitSleepToMillisTimer(revert_radio_at, sleep_ms);
  }

  const uint32_t sensor_elapsed = millis() - last_read_time;
  const uint32_t sensor_delay = sensor_elapsed < SENSOR_READ_INTERVAL_MS
      ? SENSOR_READ_INTERVAL_MS - sensor_elapsed : 0;
  if (sensor_delay < sleep_ms) sleep_ms = sensor_delay;
  if (before_scheduled > 0 && sleep_ms == 0) blocked |= mask(Reason::Scheduled);
  if (blocked && mesh::powerdiag::enabled()) mesh::powerdiag::decision(blocked, millis());
  return sleep_ms;
}
