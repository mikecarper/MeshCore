#include "MyMesh.h"
#if defined(NRF52_PLATFORM) && defined(ENABLE_OTA)
#include <Adafruit_LittleFS.h>
#include <helpers/nrf52/BootStorageGuard.h>
#endif
#include <helpers/ArduinoHelpers.h>
#if defined(ESP32_PLATFORM) && MESH_ENABLE_FHSS
#include <helpers/esp32/ScanWorker.h>
#endif
#if defined(ESP32_PLATFORM) && (defined(WITH_MQTT_BRIDGE) || defined(NETWORK_PREFER_ETHERNET))
#include <helpers/esp32/ObserverHostname.h>
#endif
#include <helpers/BatteryCutoff.h>
#if ROOM_GAMES_PSRAM_STORAGE
#include <esp_heap_caps.h>
#endif
#if ROOM_GAMES_PSRAM_STORAGE || ROOM_GAMES_RTC_SLOW_STORAGE
#include <new>
#endif
#include <helpers/HardwareCommand.h>
#if defined(USE_LR2021) && defined(MESHNOLOGY_W12) && defined(MESH_ENABLE_LR2021_AUTO_XTRIM) && MESH_ENABLE_LR2021_AUTO_XTRIM
#include <helpers/radiolib/LR2021CalibrationSettings.h>
#endif
#include <helpers/ui/DisplayNightLocation.h>
#if defined(USE_LR2021)
#include <helpers/radiolib/LR2021SideDetectorConfig.h>
#endif
#include <helpers/DefaultPasswordWarning.h>
#if defined(HELTEC_V4_R8_TFT) && defined(HELTEC_TFT_RUNTIME_ROTATION) \
    && HELTEC_TFT_RUNTIME_ROTATION == 1
#include <helpers/ui/DisplayRotationSettings.h>
#endif
#if defined(ESP32_PLATFORM)
#include <helpers/esp32/BootFileSystem.h>
#include <helpers/esp32/CpuClockPolicy.h>
#include <helpers/esp32/WiFiCoordinator.h>
#if defined(NETWORK_PREFER_ETHERNET)
#include <helpers/NetworkLink.h>
#endif
#include <helpers/esp32/InfrastructureBridgeCoordinator.h>
#include <esp_random.h>
#include <nvs.h>
#if defined(WITH_WEBCONFIG) || defined(WITH_MQTT_BRIDGE) || defined(WITH_ESPNOW_BRIDGE) \
    || defined(LIGHTWEIGHT_WIFI_OTA) || (defined(ADMIN_PASSWORD) && !defined(DISABLE_WIFI_OTA))
#include <WiFi.h>
#include <esp_wifi.h>
#endif
#endif
#include <helpers/UsbLogging.h>
#if defined(ENABLE_OTA)
#include <helpers/ota/OtaContext.h>
#endif
#include <helpers/FileRead.h>
#if MESH_ENABLE_TELEMETRY_HISTORY
#include <helpers/TelemetryDailyExtremaCLI.h>
#endif
#if MESH_ENABLE_FLEET_CONTROL
#include <helpers/FleetLocation.h>
#endif
#include <helpers/radiolib/RxBoostedGainDefaults.h>
#include <helpers/CLICommandUtils.h>
#include <helpers/ClientACLCLI.h>
#include <helpers/ClientACLResponse.h>
#include <helpers/sensors/LPPDataHelpers.h>
#include <helpers/MorseLoopPolicy.h>
#include <helpers/ClientLoginPersistence.h>
#include <helpers/RoomLoginAuthorization.h>
#include <helpers/RoomTopicStore.h>
#include <helpers/RoomBoardProtocol.h>
#include <helpers/RoomMailProtocol.h>
#include <helpers/ClientPathPersistence.h>
#include <helpers/ClientPathObservation.h>
#include <helpers/RoomClientPathCommand.h>
#include <helpers/RoomCatchUp.h>
#include <helpers/LazyPersistence.h>
#include <helpers/PowerManagementUtils.h>
#if MESH_PACKET_LOGGING
#include <helpers/SerialPacketLog.h>
#endif
#if MESH_ENABLE_ROOM_FLOOD_RULE_ENGINE
#include <helpers/FloodFilterPolicy.h>
#endif
#include <helpers/radiolib/RXPowerSaving.h>
#include <algorithm>
#include <helpers/RxReservePacketManager.h>
#ifdef WITH_WEBCONFIG
#include <WiFi.h>
#include <Preferences.h>
#include <ArduinoJson.h>
#include <memory>
#include <helpers/RoomWebJson.h>
#include <helpers/RoomMailWeb.h>
#include <helpers/esp32/RoomWebHtmlGzip.h>
#endif
#include <helpers/OtaChannel.h>

static uint32_t nextRadioApplyRetryDelay(uint8_t& failure_count) {
  uint8_t shift = failure_count < 5 ? failure_count : 5;
  if (failure_count < 6) failure_count++;
  uint32_t delay_ms = 1000UL << shift;
  return delay_ms > 30000UL ? 30000UL : delay_ms;
}
#if defined(WITH_MQTT_NEIGHBORS)
#include <helpers/MQTTConnectionPolicy.h>  // kSyncedClockEpoch
#include <helpers/MQTTNeighborsPolicy.h>
#endif

#define ANON_REQ_TYPE_REGIONS       0x01   // client side of the anon-regions scope query (neighbors feature)

#define REPLY_DELAY_MILLIS          1500
#define PUSH_NOTIFY_DELAY_MILLIS    2000
#define SYNC_PUSH_INTERVAL          1200

#define PUSH_ACK_TIMEOUT_FLOOD      12000
#define PUSH_TIMEOUT_BASE           4000
#define PUSH_ACK_TIMEOUT_FACTOR     2000

#define POST_SYNC_DELAY_SECS        6

#define FIRMWARE_VER_LEVEL       1

#define REQ_TYPE_GET_STATUS         0x01 // same as _GET_STATS
#define REQ_TYPE_KEEP_ALIVE         0x02
#define REQ_TYPE_GET_TELEMETRY_DATA 0x03
#define REQ_TYPE_GET_ACCESS_LIST    0x05

#define RESP_SERVER_LOGIN_OK        0 // response to ANON_REQ

// Best-effort bound for the queued CLI reply before OTA blocks the loop and
// reboots.  Do not let a busy or duty-limited channel stall the update forever.
#define OTA_TX_DRAIN_TIMEOUT_MS     5000

// MQTT stop acknowledgment precedes final FreeRTOS task reclamation. Leave the
// same proven settle used by the repeater before OTA allocates its worker.
#define OTA_MQTT_STOP_SETTLE_MS      100

#define LAZY_CONTACTS_WRITE_DELAY    5000

struct ServerStats {
  uint16_t batt_milli_volts;
  uint16_t curr_tx_queue_len;
  int16_t noise_floor;
  int16_t last_rssi;
  uint32_t n_packets_recv;
  uint32_t n_packets_sent;
  uint32_t total_air_time_secs;
  uint32_t total_up_time_secs;
  uint32_t n_sent_flood, n_sent_direct;
  uint32_t n_recv_flood, n_recv_direct;
  uint16_t err_events; // was 'n_full_events'
  int16_t last_snr;    // x 4
  uint16_t n_direct_dups, n_flood_dups;
  uint16_t n_posted, n_post_push;
};

bool MyMesh::addPost(ClientInfo *client, const char *postData) {
  return storePost(client->id, postData);
}

bool MyMesh::addSystemPost(const char *postData) {
  if (!postData || postData[0] == 0) return false;

  MESH_DEBUG_PRINTLN("room.post: addSystemPost: %s", postData);

  return storePost(self_id, postData);
}

bool MyMesh::storePost(const mesh::Identity &author, const char *postData) {
  if (!postData || !postData[0] || strlen(postData) > MAX_POST_TEXT_LEN
      || !room_history_available || last_room_timestamp == UINT32_MAX) return false;
  uint32_t timestamp = getRTCClock()->getCurrentTimeUnique();
  // Keep catch-up cursors increasing after reboot and backward RTC corrections,
  // without setting the radio's wall clock from archived messages.
  if (timestamp <= last_room_timestamp) timestamp = last_room_timestamp + 1;
  if (timestamp == 0) return false;
  if (room_history_enabled) {
    auto persist = [&]() {
      if ((room_history_state.needs_repair
            || room_history_state.total_records >= mesh::ROOM_HISTORY_JOURNAL_RECORDS)
          && !snapshotRoomHistory()) return false;
      return mesh::appendRoomHistory(_fs, room_history_state, author.pub_key,
                                     timestamp, postData);
    };
#if defined(ESP32_PLATFORM) && MESH_ENABLE_FHSS
    if (!mesh::esp32::saveWhileHopping(_radio, persist)) return false;
#else
    if (!persist()) return false;
#endif
  }
  int idx = next_post_idx;
  // TODO: suggested postData format: <title>/<descrption>
  posts[idx].author = author; // add to cyclic queue
  StrHelper::strncpy(posts[idx].text, postData, sizeof(posts[idx].text));

  posts[idx].post_timestamp = timestamp;
  last_room_timestamp = timestamp;
  post_ready_at[idx] = futureMillis(POST_SYNC_DELAY_SECS * 1000UL);
  post_ready_mask &= ~(UINT32_C(1) << idx);
  MESH_DEBUG_PRINTLN("room.post: storePost idx=%d text=%s", idx, posts[idx].text);
  MESH_DEBUG_PRINTLN("room.post: timestamp=%u", posts[idx].post_timestamp);
  next_post_idx = (next_post_idx + 1) % MAX_UNSYNCED_POSTS;

  next_push = futureMillis(PUSH_NOTIFY_DELAY_MILLIS);
  _num_posted++; // stats
  MESH_DEBUG_PRINTLN("room.post: next_post_idx=%d num_posted=%d push scheduled", next_post_idx, _num_posted);
  return true;
}

bool MyMesh::snapshotRoomHistory() {
  uint8_t count = 0;
  for (const auto& post : posts) if (post.post_timestamp != 0) ++count;
  return mesh::saveRoomHistorySnapshot(_fs, room_history_state, count,
      [this](uint8_t ordinal, mesh::RoomHistoryRecord& record) {
        for (int k = 0, idx = next_post_idx; k < MAX_UNSYNCED_POSTS; ++k,
             idx = (idx + 1) % MAX_UNSYNCED_POSTS) {
          if (posts[idx].post_timestamp == 0) continue;
          if (ordinal-- != 0) continue;
          memcpy(record.author, posts[idx].author.pub_key, PUB_KEY_SIZE);
          record.timestamp = posts[idx].post_timestamp;
          memcpy(record.text, posts[idx].text, sizeof(record.text));
          return true;
        }
        return false;
      });
}

void MyMesh::loadRoomHistory() {
  room_history_available = mesh::loadRoomHistoryConfig(_fs, room_history_enabled);
  if (!room_history_available || !room_history_enabled) return;
  room_history_available = mesh::loadRoomHistory(_fs, room_history_state,
      [this](uint8_t ordinal, const mesh::RoomHistoryRecord& record) {
        if (ordinal >= MAX_UNSYNCED_POSTS || record.timestamp <= last_room_timestamp) return false;
        auto& post = posts[ordinal];
        memcpy(post.author.pub_key, record.author, PUB_KEY_SIZE);
        post.post_timestamp = record.timestamp;
        memcpy(post.text, record.text, sizeof(post.text));
        last_room_timestamp = record.timestamp;
        next_post_idx = (ordinal + 1) % MAX_UNSYNCED_POSTS;
        return true;
      });
  if (!room_history_available) {
    for (auto& post : posts) post.post_timestamp = 0;
    next_post_idx = 0;
    last_room_timestamp = 0;
    MESH_DEBUG_PRINTLN("Room history unavailable; stored journal preserved");
  }
}

#if defined(ESP32_PLATFORM)
bool MyMesh::handleRoomGamesCommand(const char* command, char* reply) {
  auto* games = roomGameServer();
  if (strcmp(command, "get room.games") == 0) {
    strcpy(reply, games && games->enabled() ? "> on" : "> off");
    return true;
  }
  constexpr char prefix[] = "set room.games ";
  if (strncmp(command, prefix, sizeof(prefix) - 1) != 0) return false;
  const char* value = command + sizeof(prefix) - 1;
  const bool enabled = strcmp(value, "on") == 0;
  if (!enabled && strcmp(value, "off") != 0) {
    strcpy(reply, "Err - room.games requires on/off");
    return true;
  }
  if (enabled && !games) {
    strcpy(reply, "Err - room games PSRAM unavailable");
    return true;
  }
  nvs_handle_t settings;
  esp_err_t result = nvs_open("mesh-room", NVS_READWRITE, &settings);
  if (result == ESP_OK) {
    result = nvs_set_u8(settings, "games", enabled);
    if (result == ESP_OK) result = nvs_commit(settings);
    nvs_close(settings);
  }
  if (result != ESP_OK) {
    strcpy(reply, "Err - room.games was not saved");
  } else {
    if (games) games->setEnabled(enabled);
    strcpy(reply, enabled ? "OK - room games on" : "OK - room games off");
  }
  return true;
}
#endif

bool MyMesh::handleRoomHistoryCommand(const char* command, char* reply) {
  if (strcmp(command, "get room.history") == 0) {
    snprintf(reply, 157, "> %s; storage %s; retained %u/32",
        room_history_enabled ? "on" : "off", room_history_available ? "ready" : "unavailable",
        unsigned(room_history_state.count));
    return true;
  }
  if (strcmp(command, "room.history.clear") == 0) {
    if (!room_history_available || !mesh::clearRoomHistory(_fs, room_history_state)) {
      strcpy(reply, "Err - history clear failed; previous history retained"); return true;
    }
    for (auto& post : posts) post.post_timestamp = 0;
    next_post_idx = 0;
    // Do not lower cursors already sent to companions in this boot.
    recent_room_posts.clear();
    strcpy(reply, "OK - room history cleared");
    return true;
  }
  if (strncmp(command, "set room.history ", 17) != 0) return false;
  const char* value = command + 17;
  bool enabled = strcmp(value, "on") == 0 || strcmp(value, "1") == 0;
  if (!enabled && strcmp(value, "off") != 0 && strcmp(value, "0") != 0) {
    strcpy(reply, "Err - room.history requires on/off"); return true;
  }
  if (!room_history_available || (enabled && !snapshotRoomHistory())
      || !mesh::saveRoomHistoryConfig(_fs, enabled)) {
    strcpy(reply, "Err - history save failed; previous setting retained"); return true;
  }
  room_history_enabled = enabled;
  strcpy(reply, enabled ? "OK - persistent room history enabled (32 posts)"
                       : "OK - persistent room history disabled; archive retained");
  return true;
}

void MyMesh::serviceRoomQuotas() {
  room_access.serviceQuotaWindow(millis(), [this]() {
    for (int i = 0; i < acl.getNumClients(); ++i) {
      auto client = acl.getClientByIdx(i);
      client->extra.room.post_quota_used = 0;
      client->extra.room.poll_quota_used = 0;
    }
#ifdef WITH_WEBCONFIG
    for (auto& user : room_web_users) { user.posts = 0; user.polls = 0; }
#endif
  });
}

bool MyMesh::pushPostToClient(ClientInfo *client, PostInfo &post) {
  MESH_DEBUG_PRINTLN("room.post: pushPostToClient text=%s", post.text);
  return pushRoomTextToClient(client, post.post_timestamp, post.author, post.text);
}

bool MyMesh::roomClientChatEnabled(ClientInfo* client) {
  bool mailbox_only = false;
  // An unreadable saved policy must never turn a private-only subscriber back
  // into a public chat subscriber. Existing users without a mailbox keep chat.
  return mesh::getRoomMailboxOnly(_fs, client->id.pub_key, mailbox_only)
      == mesh::RoomMailResult::Success && !mailbox_only;
}

bool MyMesh::handleRoomMailClientCommand(ClientInfo* client, const char* text,
                                        uint64_t request_id, char* reply, size_t capacity) {
  char command[mesh::RemoteCliReplyCache::MAX_REPLY_TEXT + 1];
  if (strlen(text) >= sizeof(command)) {
    snprintf(reply, capacity, "Error command too long"); return true;
  }
  StrHelper::strncpy(command, text, sizeof(command));
  char prefix[4] = {};
  const char* body = mesh::normalizeRoomClientPathCommand(command, prefix);
  const uint8_t role = client->permissions & PERM_ACL_ROLE_MASK;
  if (role != PERM_ACL_READ_ONLY && role != PERM_ACL_READ_WRITE && role != PERM_ACL_ADMIN
      && !(role == PERM_ACL_GUEST && client->last_activity != 0)) return false;
  if (prefix[0]) {
    if (capacity < 4) return true;
    memcpy(reply, prefix, 3); reply += 3; capacity -= 3;
  }
  const char* action = mesh::room_mail_protocol_detail::prefix(body, "mail")
      ? mesh::room_mail_protocol_detail::spaces(body + 4) : "";
  const char* target_text = mesh::room_mail_protocol_detail::prefix(action, "send")
      ? mesh::room_mail_protocol_detail::spaces(action + 4) : "";
  if (strlen(target_text) >= 64) {
    char target[65]; memcpy(target, target_text, 64); target[64] = 0;
    uint8_t key[32];
    if (mesh::room_mail_protocol_detail::key(target, key)
        && !room_access.allowsIdentity(key)) {
      snprintf(reply, capacity, "Err - recipient is blocked"); return true;
    }
  }
  const bool can_send = role == PERM_ACL_READ_WRITE || role == PERM_ACL_ADMIN;
  if (mesh::handleRoomMailCommand(_fs, client->id.pub_key, can_send, request_id,
                                  body, reply, capacity, getRTCClock()->getCurrentTime())) return true;
  if (strncmp(body, "get room.board", 14) == 0) {
    return mesh::handleRoomBoardCommand(_fs, body, reply, capacity);
  }
  return false;
}

bool MyMesh::handleRoomMailText(ClientInfo* client, mesh::Packet* packet,
                               const uint8_t* secret, uint8_t* data, size_t len) {
  const char* text = reinterpret_cast<const char*>(data + 5);
  if (strncmp(text, "!mail", 5) != 0 || (text[5] != 0 && text[5] != ' ')) return false;
  const uint8_t role = client->permissions & PERM_ACL_ROLE_MASK;
  if (role != PERM_ACL_READ_ONLY && role != PERM_ACL_READ_WRITE && role != PERM_ACL_ADMIN
      && !(role == PERM_ACL_GUEST && client->last_activity != 0)) return true;
  uint32_t timestamp; memcpy(&timestamp, data, 4);
  const uint32_t fingerprint = mesh::RemoteCliReplyCache::fingerprint(text, strlen(text));
  const char* cached = nullptr;
  const bool retry = remote_cli_reply_cache.lookup(client->id.pub_key, timestamp, fingerprint, &cached);
  if (!retry && timestamp <= client->last_timestamp) return true;
  serviceRoomQuotas();
  if (!retry && !room_access.consumeKeepAlive(client->extra.room.poll_quota_used)) return true;
  char reply[160] = {};
  const size_t route_capacity = mesh::clientACLReplyCapacity(packet->isRouteFlood(), packet->path_len);
  const size_t capacity = route_capacity > 5 ? std::min(sizeof(reply), route_capacity - 5) : 0;
  if (!capacity) return true;
  if (retry) StrHelper::strncpy(reply, cached, capacity);
  else {
    client->last_timestamp = timestamp;
    if (!handleRoomMailClientCommand(client, text + 1, timestamp, reply, capacity)) {
      snprintf(reply, capacity, "Err - use !mail settings, mode, allow, deny, delivery, send, list, read, ack or delete");
    }
    remote_cli_reply_cache.remember(client->id.pub_key, timestamp, fingerprint, reply);
  }
  client->last_activity = getRTCClock()->getCurrentTime();
  uint32_t ack_hash;
  mesh::Utils::sha256(reinterpret_cast<uint8_t*>(&ack_hash), sizeof(ack_hash), data,
                      5 + strlen(text), client->id.pub_key, PUB_KEY_SIZE);
  auto ack = createAck(ack_hash);
  if (ack) sendClientReply(client, ack, TXT_ACK_DELAY, packet->getPathHashSize());
  uint8_t output[165];
  const uint32_t now = getRTCClock()->getCurrentTimeUnique();
  memcpy(output, &now, 4); output[4] = TXT_TYPE_PLAIN << 2;
  const size_t length = strlen(reply); memcpy(output + 5, reply, length);
  auto response = createDatagram(PAYLOAD_TYPE_TXT_MSG, client->id, secret, output, 5 + length);
  if (response) sendClientReply(client, response, TXT_ACK_DELAY + REPLY_DELAY_MILLIS,
                                packet->getPathHashSize());
  (void)len;
  return true;
}

#ifdef WITH_WEBCONFIG
bool MyMesh::handleRoomWebCommand(const char* command, char* reply) {
  if (strcmp(command, "get room.web") == 0) {
    snprintf(reply, 157, "> %s; browser path /room", room_web_enabled ? "on" : "off");
    return true;
  }
  if (strncmp(command, "set room.web ", 13) != 0) return false;
  const char* value = command + 13;
  const bool enabled = strcmp(value, "on") == 0 || strcmp(value, "1") == 0;
  if (!enabled && strcmp(value, "off") != 0 && strcmp(value, "0") != 0) {
    strcpy(reply, "Err - room.web requires on/off"); return true;
  }
  Preferences settings;
  if (!settings.begin("mesh-room", false)) {
    strcpy(reply, "Err - room browser setting unavailable"); return true;
  }
  const bool saved = settings.putBool("web", enabled) == sizeof(bool)
      && settings.getBool("web", !enabled) == enabled;
  settings.end();
  if (!saved) { strcpy(reply, "Err - room browser setting save failed"); return true; }
  room_web_enabled = enabled;
  strcpy(reply, enabled ? "OK - room browser enabled; start webconfig, then open /room"
                       : "OK - room browser disabled");
  return true;
}

void MyMesh::writeRoomClientJson(mesh::RoomJsonWriter& json, ClientInfo* client, bool detail) {
  char key[PUB_KEY_SIZE * 2 + 1];
  mesh::Utils::toHex(key, client->id.pub_key, PUB_KEY_SIZE);
  const bool active = client->last_activity != 0 && room_access.allowsIdentity(client->id.pub_key);
  const uint32_t clock = getRTCClock()->getCurrentTime();
  const char* delivery = client->extra.room.pending_ack == 0 ? "idle"
      : client->extra.room.pending_topic_revision != 0 ? "topic" : "post";
  json.raw("{\"key\":"); json.string(key);
  json.raw(",\"role\":"); json.number(client->permissions & PERM_ACL_ROLE_MASK);
  json.raw(",\"retained\":"); json.raw(saveFilter(client) ? "true" : "false");
  json.raw(",\"active\":"); json.raw(active ? "true" : "false");
  json.raw(",\"banned\":"); json.raw(room_access.isBanned(client->id.pub_key) ? "true" : "false");
  json.raw(",\"heard_ago\":");
  if (client->last_activity == 0 || clock < client->last_activity) json.raw("null");
  else json.number(clock - client->last_activity);
  json.raw(",\"pending_count\":"); json.number(getUnsyncedCount(client));
  json.raw(",\"delivery\":"); json.string(delivery);
  json.raw(",\"failures\":"); json.number(std::max(client->extra.room.push_failures,
      client->extra.room.topic_failures));
  if (detail) {
    char route[157];
    mesh::formatRoomClientPathReply(client->out_path, client->out_path_len, route, sizeof(route));
    json.raw(",\"outpath\":"); json.string(route + 2);
    mesh::formatRoomClientPathReply(client->alt_path, client->alt_path_len, route, sizeof(route));
    json.raw(",\"altpath\":"); json.string(route + 2);
    mesh::formatRoomClientPathReply(client->observed_path, client->observed_path_len, route, sizeof(route));
    json.raw(",\"observed\":"); json.string(route + 2);
    json.raw(",\"observed_pending\":");
    json.raw(mesh::isObservedClientPathPending(*client, futureMillis(0)) ? "true" : "false");
    json.raw(",\"sync_since\":"); json.number(client->extra.room.sync_since);
    json.raw(",\"pending_post\":"); json.number(client->extra.room.pending_ack != 0
        && client->extra.room.pending_topic_revision == 0 ? client->extra.room.push_post_timestamp : 0);
    json.raw(",\"topic_pending\":"); json.number(client->extra.room.pending_topic_revision);
    json.raw(",\"topic_seen\":"); json.number(client->extra.room.topic_seen_revision);
    json.raw(",\"ack_wait_ms\":");
    if (client->extra.room.pending_ack == 0) json.raw("null");
    else {
      const int32_t remaining = int32_t(client->extra.room.ack_timeout - futureMillis(0));
      json.number(remaining > 0 ? uint32_t(remaining) : 0);
    }
    json.raw(",\"boot\":"); json.number(room_web_boot_id);
  }
  json.raw("}");
}

static const char* roomWebString(JsonVariantConst value, size_t maximum) {
  if (!value.is<const char*>()) return nullptr;
  const JsonString text = value.as<JsonString>();
  if (text.size() > maximum || strlen(text.c_str()) != text.size()) return nullptr;
  return text.c_str();
}

// Keep operation-specific arrays and store call chains out of the common
// callback's frame. The ESP32 loop task has an 8 KB stack, including printf
// and filesystem frames; these private handlers must remain separate calls.
bool MyMesh::processRoomWebMail(const mesh::Identity& author, uint8_t role,
                                uint32_t sequence, JsonObjectConst input,
                                mesh::RoomJsonWriter& json) {
  return mesh::handleRoomMailWeb(_fs, author.pub_key,
      role == PERM_ACL_READ_WRITE || role == PERM_ACL_ADMIN, role == PERM_ACL_ADMIN,
      sequence, getRTCClock()->getCurrentTime(), input, json,
      [this](const uint8_t* identity) { return room_access.allowsIdentity(identity); });
}

void MyMesh::processRoomWebAdmin(const char* operation, JsonObjectConst input,
                                 mesh::RoomJsonWriter& json) {
  auto error = [&json](const char* message) {
    json.reset();
    json.raw("{\"error\":"); json.string(message); json.raw("}"); json.finish();
  };
  if (strcmp(operation, "admin.settings") == 0) {
    json.raw("{\"topic\":"); json.string(room_topic);
    json.raw(",\"persistent_history\":"); json.raw(room_history_enabled ? "true" : "false");
    json.raw(",\"post_rate\":"); json.number(room_access.postRate());
    json.raw(",\"poll_rate\":"); json.number(room_access.pollRate());
    json.raw(",\"boot\":"); json.number(room_web_boot_id);
    json.raw("}"); json.finish(); return;
  }
  if (strcmp(operation, "admin.users") == 0) {
    if (!input["cursor"].is<uint16_t>() || input["cursor"].as<uint16_t>() > acl.getNumClients()) {
      error("invalid user cursor; reload users"); return;
    }
    const uint16_t cursor = input["cursor"].as<uint16_t>();
    uint16_t active = 0, pending = 0, failed = 0;
    uint32_t backlog = 0;
    for (int i = 0; i < acl.getNumClients(); ++i) {
      ClientInfo* client = acl.getClientByIdx(i);
      active += client->last_activity != 0 && room_access.allowsIdentity(client->id.pub_key);
      backlog += getUnsyncedCount(client);
      pending += client->extra.room.pending_ack != 0;
      failed += client->extra.room.push_failures != 0 || client->extra.room.topic_failures != 0;
    }
    json.raw("{\"users\":[");
    uint16_t next = cursor;
    for (; next < acl.getNumClients() && next < cursor + 2; ++next) {
      if (next != cursor) json.raw(",");
      writeRoomClientJson(json, acl.getClientByIdx(next), false);
    }
    json.raw("],\"next\":");
    if (next < acl.getNumClients()) json.number(next); else json.raw("null");
    json.raw(",\"total\":"); json.number(acl.getNumClients());
    json.raw(",\"active\":"); json.number(active);
    json.raw(",\"backlog\":"); json.number(backlog);
    json.raw(",\"pending\":"); json.number(pending);
    json.raw(",\"failed\":"); json.number(failed);
    json.raw(",\"boot\":"); json.number(room_web_boot_id);
    json.raw("}"); json.finish(); return;
  }
  char reply[157] = {};
  if (strcmp(operation, "admin.topic") == 0) {
    const char* value = roomWebString(input["value"], MAX_POST_TEXT_LEN);
    const char* expected = roomWebString(input["expected"], MAX_POST_TEXT_LEN);
    if (!value || !expected) { error("topic and expected topic required"); return; }
    if (strcmp(expected, room_topic) != 0) { error("topic changed; refresh before editing"); return; }
    char command[MAX_POST_TEXT_LEN + 11];
    snprintf(command, sizeof(command), "set topic %s", value);
    if (strcmp(value, room_topic) != 0) handleRoomTopicCommand(command, reply);
  } else if (strcmp(operation, "admin.history") == 0) {
    if (!input["enabled"].is<bool>() || !input["expected"].is<bool>()) {
      error("history setting and expected setting required"); return;
    }
    if (input["expected"].as<bool>() != room_history_enabled) {
      error("history setting changed; refresh before editing"); return;
    }
    if (input["enabled"].as<bool>() != room_history_enabled) {
      handleRoomHistoryCommand(input["enabled"].as<bool>() ? "set room.history on"
                                                          : "set room.history off", reply);
    }
  } else if (strcmp(operation, "admin.rates") == 0) {
    if (!input["post_rate"].is<uint16_t>() || !input["poll_rate"].is<uint16_t>()) {
      error("rates must be 0-65535"); return;
    }
    if (!room_access.setRates(_fs, input["post_rate"].as<uint16_t>(), input["poll_rate"].as<uint16_t>())) {
      error("rate save failed; unchanged"); return;
    }
  } else {
    const char* target = roomWebString(input["key"], PUB_KEY_SIZE * 2);
    uint8_t decoded[PUB_KEY_SIZE];
    if (!target || strlen(target) != PUB_KEY_SIZE * 2
        || !mesh::Utils::fromHex(decoded, sizeof(decoded), target)) {
      error("complete 64-hex public key required"); return;
    }
    ClientInfo* client = acl.getClient(decoded, sizeof(decoded));
    if (strcmp(operation, "admin.ban") == 0) {
      if (!input["banned"].is<bool>()) { error("ban setting required"); return; }
      const bool banned = input["banned"].as<bool>();
      const auto result = banned ? room_access.addBan(_fs, decoded) : room_access.removeBan(_fs, decoded);
      if (result != mesh::RoomAccessPolicy::BanResult::Saved
          && result != mesh::RoomAccessPolicy::BanResult::Unchanged) {
        error("ban save failed or ban list full; unchanged"); return;
      }
    } else {
      if (!client) { error("unknown room user; reload users"); return; }
      if (strcmp(operation, "admin.user") == 0) {
        json.raw("{\"user\":"); writeRoomClientJson(json, client, true);
        json.raw(",\"boot\":"); json.number(room_web_boot_id);
        json.raw("}"); json.finish(); return;
      }
      if (strcmp(operation, "admin.route") == 0) {
        const char* which = roomWebString(input["which"], 7);
        const char* value = roomWebString(input["value"], 191);
        const char* expected = roomWebString(input["expected"], 154);
        if (!which || !value || !expected
            || (strcmp(which, "outpath") != 0 && strcmp(which, "altpath") != 0)) {
          error("path selection, value and expected path required"); return;
        }
        const bool alternate = strcmp(which, "altpath") == 0;
        char current[157];
        mesh::formatRoomClientPathReply(alternate ? client->alt_path : client->out_path,
            alternate ? client->alt_path_len : client->out_path_len, current, sizeof(current));
        if (strcmp(expected, current + 2) != 0) { error("path changed; refresh before editing"); return; }
        setRoomClientPath(client, which, value, reply);
      } else if (strcmp(operation, "admin.catchup") == 0) {
        const char* mode = roomWebString(input["mode"], 6);
        if (!input["expected_sync"].is<uint32_t>()
            || input["expected_sync"].as<uint32_t>() != client->extra.room.sync_since) {
          error("catch-up position changed; refresh before editing"); return;
        }
        if (!mode || (strcmp(mode, "before") != 0 && strcmp(mode, "keep") != 0)
            || (strcmp(mode, "before") == 0 ? !input["before"].is<uint32_t>()
                                           : !input["count"].is<uint16_t>())) {
          error("use before timestamp or keep count"); return;
        }
        applyRoomCatchUpCommand(client, mode, strcmp(mode, "before") == 0
            ? input["before"].as<uint32_t>() : input["count"].as<uint16_t>(), reply);
      } else if (strcmp(operation, "admin.access") == 0) {
        if (!input["role"].is<uint8_t>() || input["role"].as<uint8_t>() > PERM_ACL_ADMIN
            || !input["expected_role"].is<uint8_t>()
            || input["expected_role"].as<uint8_t>() != (client->permissions & PERM_ACL_ROLE_MASK)) {
          error("invalid role or access changed; refresh before editing"); return;
        }
        const uint8_t selected = input["role"].as<uint8_t>();
        if (selected != (client->permissions & PERM_ACL_ROLE_MASK)
            || !client->permissions_are_explicit || selected == PERM_ACL_GUEST) {
          const uint8_t permissions = selected == PERM_ACL_GUEST ? 0
              : (client->permissions & ~PERM_ACL_ROLE_MASK) | selected;
          if (!acl.applyPermissions(self_id, decoded, sizeof(decoded), permissions)) {
            error("access change failed; unchanged"); return;
          }
          mesh::scheduleLazyPersistenceMutation(dirty_contacts_expiry, contacts_save_failures,
              futureMillis(LAZY_CONTACTS_WRITE_DELAY));
        }
        json.raw("{\"ok\":true,\"pending_save\":");
        json.raw(dirty_contacts_expiry != 0 ? "true" : "false");
        json.raw("}"); json.finish(); return;
      }
    }
  }
  if (strncmp(reply, "Err", 3) == 0) { error(reply); return; }
  json.raw("{\"ok\":true}"); json.finish(); return;
}

void MyMesh::processRoomWebBoard(const char* operation, JsonObjectConst input,
                                 mesh::RoomJsonWriter& json) {
  auto error = [&json](const char* message) {
    json.reset();
    json.raw("{\"error\":"); json.string(message); json.raw("}"); json.finish();
  };
  // Metadata remains live through filesystem calls. Keep it off the 8 KiB
  // loop task stack and fail before storage access if scratch allocation fails.
  std::unique_ptr<mesh::RoomBoardIndex> scratch(new (std::nothrow) mesh::RoomBoardIndex);
  if (!scratch) { error("insufficient memory; information board retained"); return; }
  mesh::RoomBoardIndex& board = *scratch;
  if (!mesh::loadRoomBoard(_fs, board)) { error("information board storage unavailable"); return; }
  if (strcmp(operation, "board.index") == 0) {
    if (!input["revision"].is<uint32_t>() || !input["cursor"].is<uint8_t>()) { error("invalid board cursor"); return; }
    const uint32_t revision = input["revision"].as<uint32_t>();
    const uint8_t cursor = input["cursor"].as<uint8_t>();
    if (cursor > board.count || (revision != board.revision && (revision != 0 || cursor != 0))) {
      error("board changed; reload index"); return;
    }
    json.raw("{\"revision\":"); json.number(board.revision);
    json.raw(",\"articles\":[");
    uint8_t next = cursor;
    for (; next < board.count && next < cursor + 2; ++next) {
      if (next != cursor) json.raw(",");
      const auto& article = board.articles[next];
      json.raw("{\"id\":"); json.number(article.id);
      json.raw(",\"version\":"); json.number(article.version);
      json.raw(",\"length\":"); json.number(article.body_length);
      json.raw(",\"title\":"); json.string(article.title); json.raw("}");
    }
    json.raw("],\"next\":"); json.number(next < board.count ? next : 255);
    json.raw("}"); json.finish(); return;
  }
  if (strcmp(operation, "board.read") == 0) {
    processRoomWebBoardRead(input, board, json); return;
  }
  processRoomWebBoardWrite(operation, input, board, json);
}

void MyMesh::processRoomWebBoardRead(JsonObjectConst input, const mesh::RoomBoardIndex& board,
                                     mesh::RoomJsonWriter& json) {
  auto error = [&json](const char* message) {
    json.reset();
    json.raw("{\"error\":"); json.string(message); json.raw("}"); json.finish();
  };
  if (!input["id"].is<uint8_t>() || !input["version"].is<uint32_t>()) { error("invalid article identity/version"); return; }
  const uint8_t id = input["id"].as<uint8_t>();
  const uint32_t version = input["version"].as<uint32_t>();
  const mesh::RoomBoardArticle* article = nullptr;
  for (uint8_t i = 0; i < board.count; ++i) if (board.articles[i].id == id) article = &board.articles[i];
  if (!input["offset"].is<uint16_t>()) { error("invalid article offset"); return; }
  const uint16_t offset = input["offset"].as<uint16_t>();
  uint8_t chunk[mesh::ROOM_BOARD_READ_MAX_CHUNK];
  size_t length = 0;
  const auto result = mesh::readRoomBoardArticle(_fs, id, version, offset, chunk, sizeof(chunk), length);
  if (result != mesh::RoomBoardResult::Success || !article) { error("article changed or unavailable; reload index"); return; }
  char encoded[4 * ((sizeof(chunk) + 2) / 3) + 1]; mesh::roomEncodeBase64(chunk, length, encoded);
  json.raw("{\"version\":"); json.number(version);
  json.raw(",\"offset\":"); json.number(offset);
  json.raw(",\"next\":"); json.number(uint32_t(offset) + length);
  json.raw(",\"total\":"); json.number(article->body_length);
  json.raw(",\"data64\":"); json.string(encoded); json.raw("}"); json.finish();
}

void MyMesh::processRoomWebBoardWrite(const char* operation, JsonObjectConst input,
                                      const mesh::RoomBoardIndex& board,
                                      mesh::RoomJsonWriter& json) {
  auto error = [&json](const char* message) {
    json.reset();
    json.raw("{\"error\":"); json.string(message); json.raw("}"); json.finish();
  };
  if (!input["id"].is<uint8_t>() || !input["version"].is<uint32_t>()) { error("invalid article identity/version"); return; }
  const uint8_t id = input["id"].as<uint8_t>();
  const uint32_t version = input["version"].as<uint32_t>();
  const mesh::RoomBoardArticle* article = nullptr;
  for (uint8_t i = 0; i < board.count; ++i) if (board.articles[i].id == id) article = &board.articles[i];
  mesh::RoomBoardResult result;
  if (strcmp(operation, "board.delete") == 0) {
    if (version == 0) { error("deletion requires the current article version"); return; }
    result = mesh::deleteRoomBoardArticle(_fs, id, version);
  } else {
    const char* title = roomWebString(input["title"], 63);
    const char* encoded = roomWebString(input["body64"], 2732);
    if (!title || !encoded || (article ? article->version != version : version != 0)) {
      error("article changed; reload index before editing"); return;
    }
    auto* body = new (std::nothrow) uint8_t[mesh::ROOM_BOARD_MAX_BODY_LENGTH];
    if (!body) { error("insufficient memory; article retained"); return; }
    size_t length = 0;
    if (!mesh::roomDecodeBase64(encoded, body, mesh::ROOM_BOARD_MAX_BODY_LENGTH, length)) {
      delete[] body; error("invalid article encoding"); return;
    }
    result = mesh::saveRoomBoardArticle(_fs, id, title, length,
        [body](size_t offset, uint8_t* out, size_t count) {
          memcpy(out, body + offset, count); return count;
        }, version);
    delete[] body;
  }
  if (result != mesh::RoomBoardResult::Success) { error("article save failed or version changed; previous article retained"); return; }
  json.raw("{\"ok\":true,\"version\":"); json.number(board.revision + 1);
  json.raw("}"); json.finish();
}

const uint8_t* MyMesh::roomPageGzip(size_t& length) const {
  length = sizeof(ROOM_WEB_HTML_GZ);
  return ROOM_WEB_HTML_GZ;
}

void MyMesh::processRoomRequest(const uint8_t* token, uint32_t sequence, char* request,
                               char* response, size_t capacity) {
  room_web_request_authenticated = false;
  auto error = [response, capacity](const char* message) {
    mesh::RoomJsonWriter json(response, capacity);
    json.raw("{\"error\":"); json.string(message); json.raw("}"); json.finish();
  };
  if (!room_web_enabled) { error("room browser disabled; use set room.web on"); return; }
  if (!token || !sequence || !request || strlen(request) > 4096) { error("invalid request"); return; }
  uint8_t nonzero = 0;
  for (size_t i = 0; i < 32; ++i) nonzero |= token[i];
  if (!nonzero) { error("invalid browser identity"); return; }
  mesh::RoomJsonAllocator allocator;
  JsonDocument input(&allocator);
  if (deserializeJson(input, request, DeserializationOption::NestingLimit(4))
      != DeserializationError::Ok || !input.is<JsonObject>()) { error("invalid JSON"); return; }
  const char* operation = roomWebString(input["op"], 20);
  const char* password = roomWebString(input["password"], 64);
  if (!operation || !password) { error("missing operation or password"); return; }

  // A browser proves possession of its own random web token. It cannot claim
  // a radio public key or inherit that key's ACL permission without its secret.
  mesh::Identity author;
  mesh::Utils::sha256(author.pub_key, PUB_KEY_SIZE, token, 32, self_id.pub_key, PUB_KEY_SIZE);
  if (!room_access.allowsIdentity(author.pub_key)) { error("room access denied"); return; }
  // Every request carries the password and a browser may send a new token each
  // time, so one budget covers all tokens, with /api/login's numbers: five
  // wrong passwords per thirty seconds. An empty password tests nothing and
  // keeps public read-only access.
  auto& limit = room_web_password_limit;
  const uint32_t now = millis();
  const bool window_open = uint32_t(now - limit.window) < 30000UL;
  if (password[0] && limit.failures >= 5 && window_open) {
    error("too many wrong room passwords; wait 30 seconds"); return;
  }
  const auto authorization = mesh::authorizeRoomLogin(password, _prefs.password,
      _prefs.guest_password, _prefs.ro_password, false, 0, _prefs.allow_read_only,
      PERM_ACL_ROLE_MASK, PERM_ACL_GUEST, PERM_ACL_READ_ONLY, PERM_ACL_READ_WRITE,
      PERM_ACL_ADMIN);
  // Read-only rooms admit a wrong password as a guest; it still failed. A
  // password that already failed reveals nothing new, so a tab still polling
  // with an old or mistyped one is counted once, not on every request.
  if (password[0] && authorization.role == PERM_ACL_GUEST) {
    uint8_t digest[8];
    mesh::Utils::sha256(digest, sizeof(digest), (const uint8_t*)password, strlen(password));
    digest[0] |= 1; // never matches an unused, all-zero slot
    bool repeated = false;
    for (const auto& recent : limit.recent) repeated |= memcmp(recent, digest, sizeof(digest)) == 0;
    if (!repeated) {
      memcpy(limit.recent[limit.recent_next], digest, sizeof(digest));
      limit.recent_next = (limit.recent_next + 1) % 4;
      if (!limit.failures || !window_open) { limit.window = now; limit.failures = 0; }
      ++limit.failures;
    }
  }
  if (!authorization.accepted) { error("incorrect room password"); return; }
  room_web_request_authenticated = true;
  const uint8_t role = authorization.role & PERM_ACL_ROLE_MASK;
  const bool admin_operation = strncmp(operation, "admin.", 6) == 0;
  if (admin_operation && role != PERM_ACL_ADMIN) {
    error("admin permission required"); return;
  }
  const bool admin_read = strcmp(operation, "admin.users") == 0
      || strcmp(operation, "admin.user") == 0 || strcmp(operation, "admin.settings") == 0
      || strcmp(operation, "admin.mail.list") == 0 || strcmp(operation, "admin.mail.settings") == 0;
  const bool admin_write = strcmp(operation, "admin.route") == 0
      || strcmp(operation, "admin.catchup") == 0 || strcmp(operation, "admin.access") == 0
      || strcmp(operation, "admin.ban") == 0 || strcmp(operation, "admin.topic") == 0
      || strcmp(operation, "admin.history") == 0 || strcmp(operation, "admin.rates") == 0
      || strcmp(operation, "admin.mail.policy") == 0 || strcmp(operation, "admin.mail.delete") == 0;
  const bool mail_read = strcmp(operation, "mail.settings") == 0 || strcmp(operation, "mail.check") == 0
      || strcmp(operation, "mail.list") == 0 || strcmp(operation, "mail.read") == 0;
  const bool mail_write = strcmp(operation, "mail.policy") == 0 || strcmp(operation, "mail.send") == 0
      || strcmp(operation, "mail.ack") == 0 || strcmp(operation, "mail.delete") == 0;
  const bool writing = strcmp(operation, "post") == 0
      || strcmp(operation, "board.save") == 0 || strcmp(operation, "board.delete") == 0
      || admin_write || mail_write;
  if (writing && (!input["boot"].is<uint32_t>()
      || input["boot"].as<uint32_t>() != room_web_boot_id)) {
    error("radio restarted; refresh before sending"); return;
  }
  if (strcmp(operation, "post") == 0 && role != PERM_ACL_READ_WRITE && role != PERM_ACL_ADMIN) {
    error("read-only room access"); return;
  }
  if ((strcmp(operation, "board.save") == 0 || strcmp(operation, "board.delete") == 0)
      && role != PERM_ACL_ADMIN) { error("admin permission required"); return; }
  if (strcmp(operation, "status") != 0 && strcmp(operation, "posts") != 0
      && strcmp(operation, "post") != 0 && strcmp(operation, "board.index") != 0
      && strcmp(operation, "board.read") != 0 && strcmp(operation, "board.save") != 0
      && strcmp(operation, "board.delete") != 0 && !admin_read && !admin_write
      && !mail_read && !mail_write) {
    error("unknown room operation"); return;
  }

  RoomWebUser* user = nullptr;
  RoomWebUser* available = nullptr;
  for (auto& entry : room_web_users) {
    if (entry.id.matches(author) && entry.last_sequence != 0) user = &entry;
    if (entry.last_sequence == 0 || uint32_t(now - entry.last_seen) >= 1200000UL) available = &entry;
  }
  if (!user) {
    if (!available) { error("room browser busy; try later"); return; }
    user = available; *user = RoomWebUser{}; user->id = author;
  } else if (sequence <= user->last_sequence) { error("request already completed; refresh to check its result"); return; }
  // Preserve the floor even if WebConfig is stopped and restarted. Failed
  // requests also have a result; a retry must reuse the mailbox's cached result.
  user->last_sequence = sequence; user->last_seen = now;
  serviceRoomQuotas();
  const uint16_t prior_posts = user->posts;
  if (!(strcmp(operation, "post") == 0 ? room_access.consumePost(user->posts)
                                      : room_access.consumeKeepAlive(user->polls))) {
    error("room rate limit reached; try after the next minute"); return;
  }
  char key[65]; mesh::Utils::toHex(key, author.pub_key, PUB_KEY_SIZE);
  mesh::RoomJsonWriter json(response, capacity);
  if ((mail_read || mail_write || strncmp(operation, "admin.mail.", 11) == 0)
      && processRoomWebMail(author, role, sequence, input.as<JsonObjectConst>(), json)) return;
  if (admin_operation) {
    processRoomWebAdmin(operation, input.as<JsonObjectConst>(), json); return;
  }
  if (strcmp(operation, "status") == 0) {
    bool mailbox_only = false;
    if (mesh::getRoomMailboxOnly(_fs, author.pub_key, mailbox_only) != mesh::RoomMailResult::Success) {
      mailbox_only = true;
    }
    json.raw("{\"name\":"); json.string(_prefs.node_name);
    json.raw(",\"topic\":"); json.string(room_topic);
    json.raw(",\"boot\":"); json.number(room_web_boot_id);
    json.raw(",\"role\":"); json.number(role);
    json.raw(",\"web_key\":"); json.string(key);
    json.raw(",\"persistent_history\":"); json.raw(room_history_enabled ? "true" : "false");
    json.raw(",\"mailbox_only\":"); json.raw(mailbox_only ? "true" : "false");
    json.raw("}"); json.finish(); return;
  }
  if (strcmp(operation, "post") == 0) {
    const char* name = roomWebString(input["name"], 24);
    const char* text = roomWebString(input["text"], MAX_POST_TEXT_LEN);
    if (!name || !*name || !text || !*text) { user->posts = prior_posts; error("name and message required"); return; }
    for (const unsigned char* p = (const unsigned char*)name; *p; ++p) {
      if (*p < 0x20 || *p == 0x7f || *p == ':') { user->posts = prior_posts; error("invalid display name"); return; }
    }
    char post[MAX_POST_TEXT_LEN + 1];
    const int length = snprintf(post, sizeof(post), "%s: %s", name, text);
    if (length < 0 || size_t(length) >= sizeof(post)) { user->posts = prior_posts; error("message with name exceeds 151 UTF-8 bytes"); return; }
    if (!storePost(author, post)) { user->posts = prior_posts; error("post not retained; storage unavailable"); return; }
    json.raw("{\"ok\":true,\"timestamp\":"); json.number(last_room_timestamp);
    json.raw("}"); json.finish(); return;
  }
  if (strcmp(operation, "posts") == 0) {
    if (!input["after"].is<uint32_t>()) { error("invalid message cursor"); return; }
    const uint32_t after = input["after"].as<uint32_t>();
    const PostInfo* selected = nullptr;
    for (int k = 0, idx = next_post_idx; k < MAX_UNSYNCED_POSTS; ++k, idx = (idx + 1) % MAX_UNSYNCED_POSTS) {
      if (posts[idx].post_timestamp > after) { selected = &posts[idx]; break; }
    }
    json.raw("{\"post\":");
    if (!selected) json.raw("null");
    else {
      mesh::Utils::toHex(key, selected->author.pub_key, PUB_KEY_SIZE);
      json.raw("{\"timestamp\":"); json.number(selected->post_timestamp);
      json.raw(",\"author\":"); json.string(key);
      json.raw(",\"text\":"); json.string(selected->text); json.raw("}");
    }
    json.raw("}"); json.finish(); return;
  }

  processRoomWebBoard(operation, input.as<JsonObjectConst>(), json);
}
#endif

bool MyMesh::sendClientReply(ClientInfo* client, mesh::Packet* packet,
                              unsigned long delay_millis, uint8_t path_hash_size) {
  if (packet == NULL) return false;
  if (client == NULL || !mesh::Packet::isValidPathLen(client->out_path_len)) {
    return sendFloodReply(packet, delay_millis, path_hash_size);
  }

  mesh::Packet* alternate = NULL;
  if (mesh::Packet::isValidPathLen(client->alt_path_len)
      && (client->alt_path_len != client->out_path_len
          || memcmp(client->alt_path, client->out_path,
                    mesh::encodedClientPathByteLength(client->out_path_len)) != 0)) {
    alternate = obtainNewPacket();
    if (alternate != NULL) *alternate = *packet;
  }
  const bool sent = sendDirect(packet, client->out_path, client->out_path_len,
                               delay_millis);
  if (alternate != NULL) {
    if (sent) {
      // The primary owns retry and delivery state; the extra route is one copy.
      const uint8_t retries = _prefs.direct_retry_enabled;
      _prefs.direct_retry_enabled = 0;
      sendDirect(alternate, client->alt_path, client->alt_path_len, delay_millis);
      _prefs.direct_retry_enabled = retries;
    } else {
      releasePacket(alternate);
    }
  }
  return sent;
}

bool MyMesh::handleClientPathCommand(ClientInfo* client, char* command, char* reply) {
  char* body = mesh::normalizeRoomClientPathCommand(command, reply);
  const mesh::RoomClientPathCommand operation = mesh::classifyRoomClientPathCommand(body);
  if (operation == mesh::RoomClientPathCommand::None) return false;
  if (strlen(command) > 4 && command[2] == '|') reply += 3;
  // Leading whitespace can precede the same single Companion prefix.
  else {
    const char* start = command;
    while (*start == ' ' || *start == '\t') start++;
    if (strlen(start) > 4 && start[2] == '|') reply += 3;
  }
  if (client == NULL) {
    strcpy(reply, "Err - command needs remote client context");
    return true;
  }
  const uint8_t role = client->permissions & PERM_ACL_ROLE_MASK;
  if (!(role == PERM_ACL_READ_ONLY || role == PERM_ACL_READ_WRITE
      || role == PERM_ACL_ADMIN
      || (role == PERM_ACL_GUEST && client->last_activity != 0))) {
    strcpy(reply, "Err - room user permission required");
    return true;
  }
  return executeClientPathCommand(client, operation, body, reply);
}

bool MyMesh::executeClientPathCommand(ClientInfo* client,
                                     mesh::RoomClientPathCommand operation,
                                     const char* body, char* reply) {
  const bool alternate = operation == mesh::RoomClientPathCommand::GetAlt
      || operation == mesh::RoomClientPathCommand::SetAlt;
  const bool observed = operation == mesh::RoomClientPathCommand::GetObserved
      || operation == mesh::RoomClientPathCommand::SetObserved;
  const bool setting = operation == mesh::RoomClientPathCommand::SetOut
      || operation == mesh::RoomClientPathCommand::SetObserved
      || operation == mesh::RoomClientPathCommand::SetAlt;
  uint8_t* selected = alternate ? client->alt_path : client->out_path;
  uint8_t* selected_length = alternate ? &client->alt_path_len : &client->out_path_len;
  if (observed && mesh::isObservedClientPathPending(*client, futureMillis(0))) {
    strcpy(reply, setting ? "Err - path pending" : "> path pending");
    return true;
  }
  if (!setting) {
    mesh::formatRoomClientPathReply(observed ? client->observed_path : selected,
        observed ? client->observed_path_len : *selected_length, reply, 157);
    return true;
  }

  uint8_t path[MAX_PATH_SIZE] = {};
  uint8_t length = OUT_PATH_UNKNOWN;
  if (observed) {
    length = client->observed_path_len;
    if (!mesh::isValidObservedClientPathLength(length, sizeof(path))) {
      strcpy(reply, "Err - no path received");
      return true;
    }
    memcpy(path, client->observed_path, mesh::observedClientPathByteLength(length));
  } else {
    const char* spec = mesh::cli::skipRecentRepeaterSpaces(body + 11);
    if (mesh::cli::terminalPathKeywordMatches(spec, "flood")) length = OUT_PATH_FORCE_FLOOD;
    else if (mesh::cli::terminalPathKeywordMatches(spec, "none")
        || mesh::cli::terminalPathKeywordMatches(spec, "-")) length = OUT_PATH_UNKNOWN;
    else {
      mesh::cli::TerminalPath parsed;
      if (mesh::cli::parseTerminalPath(spec, path, sizeof(path), 63, parsed)
          != mesh::cli::TerminalPathParseResult::Valid) {
        strcpy(reply, "Err - invalid path");
        return true;
      }
      length = parsed.mode == mesh::cli::TerminalPathMode::Clear
          ? OUT_PATH_UNKNOWN : parsed.encoded_len;
    }
  }
  const size_t path_bytes = mesh::Packet::isValidPathLen(length)
      ? mesh::encodedClientPathByteLength(length) : 0;
  const bool same = length == *selected_length
      && (path_bytes == 0 || memcmp(path, selected, path_bytes) == 0)
      && (alternate || client->out_path_is_persistable);
  if (!same) {
    const uint8_t previous_length = *selected_length;
    uint8_t previous[MAX_PATH_SIZE];
    memcpy(previous, selected, sizeof(previous));
    const bool was_persistable = client->out_path_is_persistable;
    memcpy(selected, path, sizeof(path));
    *selected_length = length;
    if (!alternate) client->out_path_is_persistable = true;
    // A route never promotes a password-derived session into a saved ACL role.
    // Only already-retained entries write through the room's existing filter.
    if (saveFilter(client)) {
      if (!acl.save(_fs, MyMesh::saveFilter)) {
        memcpy(selected, previous, sizeof(previous));
        *selected_length = previous_length;
        client->out_path_is_persistable = was_persistable;
        strcpy(reply, "Err - path save failed");
        return true;
      }
      mesh::resetLazyPersistenceAfterSuccess(dirty_contacts_expiry, contacts_save_failures);
    }
  }
  if (!alternate && length == OUT_PATH_UNKNOWN) strcpy(reply, "> outpath cleared");
  else mesh::formatRoomClientPathReply(selected, *selected_length, reply, 157);
  return true;
}

bool MyMesh::setRoomClientPath(ClientInfo* client, const char* which,
                               const char* value, char* reply) {
  if (client == NULL || which == NULL || value == NULL
      || (strcmp(which, "outpath") != 0 && strcmp(which, "altpath") != 0)) {
    strcpy(reply, "Err - invalid client or path selection"); return false;
  }
  char command[224];
  const int length = snprintf(command, sizeof(command), "set %s %s", which, value);
  if (length < 0 || size_t(length) >= sizeof(command)) {
    strcpy(reply, "Err - path too long"); return false;
  }
  executeClientPathCommand(client, mesh::classifyRoomClientPathCommand(command), command, reply);
  return strncmp(reply, "Err", 3) != 0;
}

bool MyMesh::applyRoomCatchUpCommand(ClientInfo* client, const char* mode,
                                     uint32_t value, char* reply) {
  if (client == NULL || mode == NULL
      || (strcmp(mode, "before") != 0 && strcmp(mode, "keep") != 0)) {
    strcpy(reply, "Err - use before <UTC date> or keep <count>"); return false;
  }
  const auto plan = mesh::planRoomCatchUp(*client, posts, MAX_UNSYNCED_POSTS,
      strcmp(mode, "before") == 0 ? mesh::RoomCatchUpMode::Before
                                   : mesh::RoomCatchUpMode::KeepNewest, value);
  const auto previous = client->extra.room;
  if (mesh::applyRoomCatchUpPlan(*client, plan) && saveFilter(client)) {
    if (!acl.save(_fs, MyMesh::saveFilter)) {
      client->extra.room = previous;
      strcpy(reply, "Err - catch-up save failed; unchanged"); return false;
    }
    mesh::resetLazyPersistenceAfterSuccess(dirty_contacts_expiry, contacts_save_failures);
  }
  if (plan.pending_post_cancelled) {
    uint8_t key[MAX_HASH_SIZE];
    mesh::roomDeliveryRetryKey(key, sizeof(key), self_id.pub_key, client->id.pub_key,
        false, [](uint8_t* out, size_t size, const uint8_t* bytes, size_t length) {
          mesh::Utils::sha256(out, size, bytes, length);
        });
    cancelActiveMessageRetries(key, previous.push_post_timestamp);
  }
  snprintf(reply, 157, "OK - skipped=%u unread=%u since=%lu", unsigned(plan.skipped),
      unsigned(plan.backlog_remaining), (unsigned long)plan.candidate_cursor);
  return true;
}

bool MyMesh::handleRoomCatchUpCommand(ClientInfo* client, char* command, char* reply) {
  char* start = command;
  while (*start == ' ' || *start == '\t') start++;
  const bool prefix = strlen(start) > 4 && start[2] == '|';
  char* body = mesh::normalizeRoomClientPathCommand(command, reply);
  if (strcmp(body, "get room.catchup") != 0
      && strncmp(body, "room.catchup ", 13) != 0) return false;
  if (prefix) reply += 3;
  if (client == NULL) { strcpy(reply, "Err - command needs remote client context"); return true; }
  const uint8_t role = client->permissions & PERM_ACL_ROLE_MASK;
  if (!(role == PERM_ACL_READ_ONLY || role == PERM_ACL_READ_WRITE
      || role == PERM_ACL_ADMIN || (role == PERM_ACL_GUEST && client->last_activity != 0))) {
    strcpy(reply, "Err - room user permission required"); return true;
  }
  if (strcmp(body, "get room.catchup") == 0) {
    snprintf(reply, 157, "> since=%lu unread=%u", (unsigned long)client->extra.room.sync_since,
        unsigned(getUnsyncedCount(client))); return true;
  }
  char* mode = body + 13;
  char* value = strchr(mode, ' ');
  uint32_t parsed = 0;
  if (value == NULL) { strcpy(reply, "Err - use before <UTC date> or keep <count>"); return true; }
  *value++ = 0;
  if (!(strcmp(mode, "before") == 0 ? mesh::parseRoomCatchUpBefore(value, parsed)
                                    : mesh::parseRoomCatchUpCount(value, parsed))) {
    strcpy(reply, "Err - invalid date or count"); return true;
  }
  applyRoomCatchUpCommand(client, mode, parsed, reply);
  return true;
}

bool MyMesh::handleRoomManagementCommand(char* command, char* reply) {
  if (strncmp(command, "room.user ", 10) != 0) return false;
  char* key = command + 10;
  char* operation = strchr(key, ' ');
  if (operation == NULL || size_t(operation - key) != PUB_KEY_SIZE * 2) {
    strcpy(reply, "Err - complete 64-hex public key required"); return true;
  }
  *operation++ = 0;
  uint8_t decoded[PUB_KEY_SIZE];
  if (!mesh::Utils::fromHex(decoded, sizeof(decoded), key)) {
    strcpy(reply, "Err - invalid public key"); return true;
  }
  ClientInfo* client = acl.getClient(decoded, sizeof(decoded));
  if (client == NULL) { strcpy(reply, "Err - unknown room user"); return true; }
  char* value = strchr(operation, ' ');
  if (value == NULL) { strcpy(reply, "Err - route or catch-up value required"); return true; }
  *value++ = 0;
  if (strcmp(operation, "outpath") == 0 || strcmp(operation, "altpath") == 0) {
    setRoomClientPath(client, operation, value, reply);
  } else if (strcmp(operation, "before") == 0 || strcmp(operation, "keep") == 0) {
    uint32_t parsed = 0;
    if (!(strcmp(operation, "before") == 0 ? mesh::parseRoomCatchUpBefore(value, parsed)
                                            : mesh::parseRoomCatchUpCount(value, parsed))) {
      strcpy(reply, "Err - invalid date or count");
    } else applyRoomCatchUpCommand(client, operation, parsed, reply);
  } else strcpy(reply, "Err - use outpath, altpath, before or keep");
  return true;
}

bool MyMesh::pushRoomTextToClient(ClientInfo *client, uint32_t timestamp,
                                 const mesh::Identity& author, const char* text,
                                 uint32_t topic_revision) {
  int len = 0;
  memcpy(&reply_data[len], &timestamp, 4);
  len += 4; // this is a PAST timestamp... but should be accepted by client

  uint8_t attempt;
  getRNG()->random(&attempt, 1); // need this for re-tries, so packet hash (and ACK) will be different
  reply_data[len++] = (TXT_TYPE_SIGNED_PLAIN << 2) | (attempt & 3); // 'signed' plain text

  // encode prefix of post.author.pub_key
  memcpy(&reply_data[len], author.pub_key, 4);
  len += 4; // just first 4 bytes

  int text_len = strlen(text);
  memcpy(&reply_data[len], text, text_len);
  len += text_len;

  uint8_t message_retry_key[MAX_HASH_SIZE];
  mesh::roomDeliveryRetryKey(message_retry_key, sizeof(message_retry_key),
      self_id.pub_key, client->id.pub_key, topic_revision != 0,
      [](uint8_t* out, size_t size, const uint8_t* bytes, size_t length) {
        mesh::Utils::sha256(out, size, bytes, length);
      });

  // calc expected ACK reply
  mesh::Utils::sha256((uint8_t *)&client->extra.room.pending_ack, 4, reply_data, len, client->id.pub_key, PUB_KEY_SIZE);
  client->extra.room.pending_topic_revision = 0;

  auto reply = createDatagram(PAYLOAD_TYPE_TXT_MSG, client->id, client->shared_secret, reply_data, len);
  bool sent = false;
  if (reply) {
    if (!mesh::Packet::isValidPathLen(client->out_path_len)) {
      unsigned long delay_millis = 0;
      sent = sendFloodScoped(default_scope, reply, delay_millis,
                             _prefs.path_hash_mode + 1); // REVISIT
      if (sent) {
        client->extra.room.ack_timeout = futureMillis(PUSH_ACK_TIMEOUT_FLOOD);
      }
    } else {
      sent = sendClientReply(client, reply, 0, _prefs.path_hash_mode + 1);

      if (sent) {
        uint8_t path_hash_count = client->out_path_len & 63;
        client->extra.room.ack_timeout = futureMillis(
            PUSH_TIMEOUT_BASE + PUSH_ACK_TIMEOUT_FACTOR * (path_hash_count + 1));
      }
    }
    if (sent) {
      client->extra.room.push_post_timestamp = timestamp;
      client->extra.room.pending_topic_revision = topic_revision;
      replaceActiveMessageRetries(reply, message_retry_key, timestamp);
      _num_post_pushes++; // stats
    }
  }
  if (!sent) {
    client->extra.room.pending_ack = 0;
    MESH_DEBUG_PRINTLN("Unable to push post to client");
  }
  return sent;
}

uint8_t MyMesh::getUnsyncedCount(ClientInfo *client) {
  if (!roomClientChatEnabled(client)) return 0;
  uint8_t count = 0;
  for (int k = 0; k < MAX_UNSYNCED_POSTS; k++) {
    if (posts[k].post_timestamp > client->extra.room.sync_since // is new post for this Client?
        && !posts[k].author.matches(client->id)) {   // don't push posts to the author
      count++;
    }
  }
  return count;
}

bool MyMesh::processAck(const uint8_t *data) {
  for (int i = 0; i < acl.getNumClients(); i++) {
    auto client = acl.getClientByIdx(i);
    if (!room_access.allowsIdentity(client->id.pub_key)) continue;
    if (client->extra.room.pending_ack && memcmp(data, &client->extra.room.pending_ack, 4) == 0) { // got an ACK from Client!
      client->extra.room.pending_ack = 0; // clear this, so next push can happen
      if (client->extra.room.pending_topic_revision != 0) {
        client->extra.room.topic_seen_revision = client->extra.room.pending_topic_revision;
        client->extra.room.pending_topic_revision = 0;
        client->extra.room.topic_failures = 0;
      } else {
        client->extra.room.push_failures = 0;
        client->extra.room.sync_since = client->extra.room.push_post_timestamp; // advance only the post cursor
      }
      return true;
    }
  }
  return false;
}

void MyMesh::activateRoomTopic() {
  // A revision identifies ACK state independently of wall-clock corrections.
  if (++room_topic_revision == 0) ++room_topic_revision;
  room_topic_timestamp = getRTCClock()->getCurrentTimeUnique();
  room_topic_ready_at = futureMillis(POST_SYNC_DELAY_SECS * 1000UL);
  room_topic_ready = false;
  for (int i = 0; i < acl.getNumClients(); ++i) {
    auto client = acl.getClientByIdx(i);
    client->extra.room.topic_seen_revision = 0;
    client->extra.room.topic_failures = 0;
    // An outstanding topic ACK still belongs to its captured old revision.
  }
}

bool MyMesh::handleRoomTopicCommand(const char* command, char* reply) {
  if (strcmp(command, "get topic") == 0) {
    // 151 bytes + "> " + NUL fits even after the reflected three-byte prefix.
    snprintf(reply, 160 - 3, "> %s", room_topic);
    return true;
  }
  if (strncmp(command, "set topic", 9) != 0
      || (command[9] != 0 && command[9] != ' ')) return false;

  const char* text = command + 9;
  while (*text == ' ') ++text;
  if (strlen(text) > MAX_POST_TEXT_LEN) {
    strcpy(reply, "Err - topic exceeds 151 bytes");
    return true;
  }
  if (!mesh::saveRoomTopic(_fs, text)) {
    strcpy(reply, "Err - topic save failed; previous topic retained");
    return true;
  }
  if (strcmp(room_topic, text) != 0) {
    memcpy(room_topic, text, strlen(text) + 1);
    activateRoomTopic();
    next_push = futureMillis(PUSH_NOTIFY_DELAY_MILLIS);
  }
  strcpy(reply, room_topic[0] ? "OK - room topic saved" : "OK - room topic cleared");
  return true;
}

void MyMesh::serviceRoomPush() {
  for (int idx = 0; idx < MAX_UNSYNCED_POSTS; ++idx) {
    if (!(post_ready_mask & (UINT32_C(1) << idx))
        && millisHasNowPassed(post_ready_at[idx])) post_ready_mask |= UINT32_C(1) << idx;
  }
  // Latch this even without subscribers. An unchanged topic remains ready
  // beyond the signed timer comparison's half-range (~25 days).
  if (!room_topic_ready && millisHasNowPassed(room_topic_ready_at)) room_topic_ready = true;
  if (!millisHasNowPassed(next_push) || acl.getNumClients() == 0) return;

  for (int i = 0; i < acl.getNumClients(); ++i) {
    auto client = acl.getClientByIdx(i);
    if (client->extra.room.pending_ack && !roomClientChatEnabled(client)) {
      uint8_t retry_key[MAX_HASH_SIZE];
      mesh::roomDeliveryRetryKey(retry_key, sizeof(retry_key), self_id.pub_key,
          client->id.pub_key, client->extra.room.pending_topic_revision != 0,
          [](uint8_t* out, size_t size, const uint8_t* bytes, size_t length) {
            mesh::Utils::sha256(out, size, bytes, length);
          });
      cancelActiveMessageRetries(retry_key, client->extra.room.push_post_timestamp);
      client->extra.room.pending_ack = 0;
      client->extra.room.pending_topic_revision = 0;
      continue;
    }
    if (client->extra.room.pending_ack
        && millisHasNowPassed(client->extra.room.ack_timeout)) {
      const uint32_t topic_revision = client->extra.room.pending_topic_revision;
      if (topic_revision != 0) {
        if (topic_revision == room_topic_revision
            && ++client->extra.room.topic_failures >= 3) {
          // A lost announcement must not suspend delivery of ordinary posts.
          // Re-login or a new topic gives this client another retry budget.
          client->extra.room.topic_seen_revision = topic_revision;
        }
      } else {
        client->extra.room.push_failures++;
      }
      client->extra.room.pending_ack = 0;
      client->extra.room.pending_topic_revision = 0;
    }
  }

  // ACL removals can shorten the table between scheduler visits.
  next_client_idx %= acl.getNumClients();
  auto client = acl.getClientByIdx(next_client_idx);
  bool did_push = false;
  if (client->extra.room.pending_ack == 0 && client->last_activity != 0
      && client->extra.room.push_failures < 3
      && room_access.allowsIdentity(client->id.pub_key) && roomClientChatEnabled(client)) {
    const uint32_t now = getRTCClock()->getCurrentTime();
    if (room_topic[0] != 0 && room_topic_ready
        && client->extra.room.topic_seen_revision != room_topic_revision
        && room_topic_timestamp > now) {
      // A clock correction can reset its unique-time floor after activation.
      // Never newly push the old future epoch into a companion's catch-up cursor.
      room_topic_timestamp = now;
    }
    PostInfo* next_post = NULL;
    bool has_older_topic_posts = false;
    for (int k = 0, idx = next_post_idx; k < MAX_UNSYNCED_POSTS; ++k) {
      auto post = &posts[idx];
      if (post->post_timestamp > client->extra.room.sync_since
          && !post->author.matches(client->id)) {
        // Companions echo the latest received timestamp as keep-alive forceSince.
        // Even an unaged older post must precede the topic on the wire.
        if (post->post_timestamp <= room_topic_timestamp) has_older_topic_posts = true;
        if (next_post == NULL && (post_ready_mask & (UINT32_C(1) << idx))) next_post = post;
      }
      idx = (idx + 1) % MAX_UNSYNCED_POSTS;
    }
    if (room_topic[0] != 0
        && client->extra.room.topic_seen_revision != room_topic_revision
        && room_topic_ready && !has_older_topic_posts) {
      did_push = pushRoomTextToClient(client, room_topic_timestamp, self_id,
                                      room_topic, room_topic_revision);
    } else if (next_post != NULL) {
      did_push = pushPostToClient(client, *next_post);
    }
  }
  next_client_idx = (next_client_idx + 1) % acl.getNumClients();
  next_push = futureMillis(did_push ? SYNC_PUSH_INTERVAL : SYNC_PUSH_INTERVAL / 8);
}

mesh::Packet *MyMesh::createSelfAdvert() {
  uint8_t app_data[MAX_ADVERT_DATA_SIZE];
  uint8_t app_data_len = _cli.buildAdvertData(ADV_TYPE_ROOM, app_data);

  return createAdvert(self_id, app_data, app_data_len);
}

File MyMesh::openAppend(const char *fname) {
#if defined(NRF52_PLATFORM) || defined(STM32_PLATFORM)
  return _fs->open(fname, FILE_O_WRITE);
#elif defined(RP2040_PLATFORM)
  return _fs->open(fname, "a");
#else
  return _fs->open(fname, "a", true);
#endif
}

int MyMesh::handleRequest(ClientInfo *sender, uint32_t sender_timestamp, uint8_t *payload,
                          size_t payload_len, size_t reply_capacity) {
  if (sender == NULL || payload == NULL || payload_len == 0 || reply_capacity < 4) return 0;
  if (reply_capacity > mesh::CLIENT_ACL_DIRECT_REPLY_CAPACITY) {
    reply_capacity = mesh::CLIENT_ACL_DIRECT_REPLY_CAPACITY;
  }
  // uint32_t now = getRTCClock()->getCurrentTimeUnique();
  // memcpy(reply_data, &now, 4);   // response packets always prefixed with timestamp
  memcpy(reply_data, &sender_timestamp, 4); // reflect sender_timestamp back in response packet (kind of like a 'tag')
#if defined(ESP32_PLATFORM)
  if (payload[0] == mesh::games::Request) {
    const uint8_t role = sender->permissions & PERM_ACL_ROLE_MASK;
    const bool can_play = role == PERM_ACL_READ_WRITE || role == PERM_ACL_ADMIN;
    if (!can_play && role != PERM_ACL_READ_ONLY
        && !(role == PERM_ACL_GUEST && sender->last_activity != 0)) return 0;
    mesh::games::Frame frame;
    if (!mesh::games::decode(payload + 1, payload_len - 1, frame, true)) return 0;
    auto* games = roomGameServer();
    if (!games) return 0;
    const size_t length = games->request(sender->id.pub_key, can_play, _ms->getMillis(),
        frame, reply_data + 4, reply_capacity - 4,
        [](uint32_t limit) {
          const uint32_t threshold = (0u - limit) % limit;
          uint32_t value;
          do { value = esp_random(); } while (value < threshold);
          return value % limit;
        });
    return length ? 4 + length : 0;
  }
#endif
  if (payload[0] == mesh::ROOM_MAIL_REQUEST_SUBTYPE) {
    const uint8_t role = sender->permissions & PERM_ACL_ROLE_MASK;
    if (role != PERM_ACL_READ_ONLY && role != PERM_ACL_READ_WRITE && role != PERM_ACL_ADMIN
        && !(role == PERM_ACL_GUEST && sender->last_activity != 0)) return 0;
    if (payload_len >= 34 && payload[1] == 3 && !room_access.allowsIdentity(payload + 2)) {
      const size_t length = mesh::room_mail_protocol_detail::header(payload[1],
          mesh::RoomMailResult::Forbidden, reply_data + 4, reply_capacity - 4);
      return length ? 4 + length : 0;
    }
    const size_t length = mesh::handleRoomMailRequest(_fs, sender->id.pub_key,
        role == PERM_ACL_READ_WRITE || role == PERM_ACL_ADMIN, sender_timestamp,
        payload, payload_len, reply_data + 4, reply_capacity - 4,
        getRTCClock()->getCurrentTime());
    return length ? 4 + length : 0;
  }
  if (payload[0] == mesh::ROOM_BOARD_REQUEST_SUBTYPE) {
    const size_t length = mesh::handleRoomBoardRequest(_fs, payload, payload_len,
                                                       reply_data + 4, reply_capacity - 4);
    return length ? 4 + length : 0;
  }

  if (payload[0] == REQ_TYPE_GET_STATUS) {
    ServerStats stats;
    stats.batt_milli_volts = mesh::power::reportBatteryReading(board.getBattMilliVolts(), millis());
    stats.curr_tx_queue_len = _mgr->getOutboundCount(0xFFFFFFFF);
    stats.noise_floor = (int16_t)_radio->getNoiseFloor();
    stats.last_rssi = (int16_t)radio_driver.getLastRSSI();
    stats.n_packets_recv = radio_driver.getPacketsRecv();
    stats.n_packets_sent = radio_driver.getPacketsSent();
    stats.total_air_time_secs = getTotalAirTime() / 1000;
    stats.total_up_time_secs = uptime_millis / 1000;
    stats.n_sent_flood = getNumSentFlood();
    stats.n_sent_direct = getNumSentDirect();
    stats.n_recv_flood = getNumRecvFlood();
    stats.n_recv_direct = getNumRecvDirect();
    stats.err_events = _err_flags;
#ifdef NRF52_PLATFORM
    if (board.getResetReason() & POWER_RESETREAS_DOG_Msk) {
      stats.err_events |= ERR_EVENT_WATCHDOG_RESET;
    }
#endif
    stats.last_snr = (int16_t)(radio_driver.getLastSNR() * 4);
    stats.n_direct_dups = std::min<uint32_t>(((SimpleMeshTables *)getTables())->getNumDirectDups(), 0xFFFF);
    stats.n_flood_dups = std::min<uint32_t>(((SimpleMeshTables *)getTables())->getNumFloodDups(), 0xFFFF);
    stats.n_posted = _num_posted;
    stats.n_post_push = _num_post_pushes;

    memcpy(&reply_data[4], &stats, sizeof(stats));
    return 4 + sizeof(stats);
  }
  if (payload[0] == REQ_TYPE_GET_TELEMETRY_DATA) {
    if (payload_len < 2) return 0;
    const bool guest = (sender->permissions & PERM_ACL_ROLE_MASK) == PERM_ACL_GUEST;
    if (guest && _prefs.telemetry_access == TELEMETRY_ACCESS_ACL) return 4;
    uint8_t perm_mask = ~(payload[1]); // NEW: first reserved byte (of 4), is now inverse mask to apply to permissions

    telemetry.reset();
    telemetry.addVoltage(TELEM_CHANNEL_SELF, mesh::power::reportBatteryReading(board.getBattMilliVolts(), millis()) / 1000.0f);
    // query other sensors -- target specific
    if (guest) {
      perm_mask = 0x00;  // just base telemetry allowed
    }
    sensors.querySensors(perm_mask, telemetry);

    // This default temperature will be overridden by external sensors (if any)
    float temperature = board.getMCUTemperature();
    if(!isnan(temperature)) { // Supported boards with built-in temperature sensor. ESP32-C3 may return NAN
      telemetry.addTemperature(TELEM_CHANNEL_SELF, temperature); // Built-in MCU Temperature
    }

    const uint8_t* tbuf = telemetry.getBuffer();
    const size_t tlen = LPPData::boundedPrefix(tbuf, telemetry.getSize(), reply_capacity - 4);
    memcpy(&reply_data[4], tbuf, tlen);
    return 4 + tlen; // reply_len
  }
  if (payload[0] == REQ_TYPE_GET_ACCESS_LIST && sender->isAdmin()) {
    if (payload_len < 3) return 0;
    uint8_t res1 = payload[1];   // reserved for future  (extra query params)
    uint8_t res2 = payload[2];
    if (res1 == 0 && res2 == 0) {
      size_t ofs = 4;
      // Preserve the legacy seven-byte entries within the encrypted route budget.
      for (int i = 0; i < acl.getNumClients() && ofs + 7 <= reply_capacity; i++) {
        auto c = acl.getClientByIdx(i);
        if (!saveFilter(c)) continue;  // operator assignments plus password-created Admins
        memcpy(&reply_data[ofs], c->id.pub_key, 6); ofs += 6;  // just 6-byte pub_key prefix
        reply_data[ofs++] = c->permissions;
      }
      return ofs;
    }
  }
  return 0; // unknown command
}

#if MESH_ENABLE_ROOM_FLOOD_RULE_ENGINE
bool MyMesh::allowTransportPacket(const mesh::Packet* packet, uint8_t context) {
  if (!packet) return false;
  auto* matched_region = region_map.findMatch(packet, REGION_DENY_FLOOD);
  const bool incoming_allowed = matched_region != NULL;
  RegionEntry* incoming_region = packet->hasTransportCodes() ? matched_region : NULL;
  // Use a local mask: bridge RX/TX callbacks can run inside mesh dispatch,
  // where recv_pkt_* still belongs to the ordinary radio forwarding phase.
  uint32_t actions = 0;
  uint32_t matches = flood_rules.evaluate(packet, isAnyTempRadioActive(),
      incoming_allowed, incoming_region, context, &actions);
  const bool blocked = flood_rules.shouldBlock(packet, matches, _ms->getMillis(), &actions);
  flood_rules.recordActivity(getRTCClock()->getCurrentTime(), actions);
  if (blocked) return false;
  flood_rules.commitRates(packet, matches, _ms->getMillis());
  return true;
}
#endif

#if MESH_PACKET_LOGGING && !MESH_PACKET_LOGGING_COMPACT
// The frame as sent, ahead of the Dispatcher's TX line, like logRxRaw does for
// RX: RAW, then the radio2 marker when the packet goes out on radio2. Without
// the RAW line meshcoretomqtt publishes a TX with the last received frame.
void mesh::usbLogTxFrame(const char* log_time, const mesh::Packet* packet, const uint8_t raw[], int len) {
  mesh::SerialLogLine<> line;
  line.printf("%s RAW: ", log_time);
  line.hex(raw, len);
  line.flush(mesh::usbLoggingPort());
  if (packet->radio_profile == 1) {
    mesh::SerialLogLine<64> radio_line;
    radio_line.printf("%s RADIO: radio2", log_time);
    radio_line.flush(mesh::usbLoggingPort());
  }
}
#endif

void MyMesh::logRxRaw(float snr, float rssi, const uint8_t raw[], int len) {
#if MESH_PACKET_LOGGING
  if (mesh::isUsbPacketLoggingAllowed()) {
    mesh::SerialLogLine<> line;
    line.printf("%s RAW: ", getLogDateTime());
    line.hex(raw, len);
    line.flush(mesh::usbLoggingPort());
#if !MESH_PACKET_LOGGING_COMPACT
    // radio2 (MediaMesh): a line of its own after RAW and before the RX
    // line, which stays unchanged for meshcoretomqtt (its pattern is anchored
    // to the end of the line). See MQTT_IMPLEMENTATION.md, "radio2".
    if (_radio->receiveProfile() == 1) {
      mesh::SerialLogLine<64> radio_line;
      radio_line.printf("%s RADIO: radio2", getLogDateTime());
      radio_line.flush(mesh::usbLoggingPort());
    }
#endif
  }
#endif

#ifdef WITH_MQTT_BRIDGE
  if (_prefs.bridge_enabled) {
    // Store raw radio data for MQTT messages (same as repeater)
    if (bridge) bridge->storeRawRadioData(raw, len, snr, rssi);
  }
#endif
}

void MyMesh::logRx(mesh::Packet *pkt, int len, float score) {
#ifdef DISPLAY_ACTIVITY_DASHBOARD
  // Count valid, parsed RF packets before role-level filtering. The dashboard
  // intentionally reflects radio activity, including packets this role later
  // decides not to process.
  _activity.recordPacket(millis(), (uint16_t)len,
                         _radio->getEstAirtimeFor(len),
                         (int8_t)(pkt->getSNR() * 4.0f), pkt->getRSSI());
#endif
#ifdef WITH_MQTT_BRIDGE
  // MQTT bridge: always feed RX packets - bridge decides based on mqtt.rx setting
  if (_prefs.bridge_enabled && bridge && bridge->isRunning()) bridge->onPacketReceived(pkt, score);
#endif
#ifdef WITH_ESPNOW_BRIDGE
  if (_prefs.bridge_pkt_src == 1 && espnow_bridge.isRunning()) {
    espnow_bridge.sendPacket(pkt);
  }
#endif

  if (_logging) {
    File f = openAppend(PACKET_LOG_FILE);
    if (f) {
      f.print(getLogDateTime());
      f.printf(": RX, len=%d (type=%d, route=%s, payload_len=%d) SNR=%d RSSI=%d score=%d", len,
               pkt->getPayloadType(), pkt->isRouteDirect() ? "D" : "F", pkt->payload_len,
               (int)_radio->getLastSNR(), (int)_radio->getLastRSSI(), (int)(score * 1000));

      if (pkt->getPayloadType() == PAYLOAD_TYPE_PATH || pkt->getPayloadType() == PAYLOAD_TYPE_REQ ||
          pkt->getPayloadType() == PAYLOAD_TYPE_RESPONSE || pkt->getPayloadType() == PAYLOAD_TYPE_TXT_MSG) {
        f.printf(" [%02X -> %02X]\n", (uint32_t)pkt->payload[1], (uint32_t)pkt->payload[0]);
      } else {
        f.printf("\n");
      }
      f.close();
    }
  }
}
void MyMesh::logTx(mesh::Packet *pkt, int len) {
#if defined(WITH_MQTT_NEIGHBORS)
  if (neighbor_discover_active && pkt == neighbor_discover_request
      && neighbor_discover_next < neighbor_discover_count
      && (size_t)neighbor_discover_next < NEIGHBOR_SCOPE_RESULTS) {
    auto& entry = neighbor_discover_metadata[neighbor_discover_next];
    if (entry.status == ND_QUEUED) {
      entry.status = ND_PENDING;
      neighbor_discover_queried_count++;
      neighbor_discover_request = NULL;
      neighbor_discover_until = futureMillis(neighborDiscoverQueryTimeoutMs(pkt->radio_profile));
    }
  }
#endif

#ifdef WITH_MQTT_BRIDGE
  // MQTT bridge: always feed TX packets - bridge decides based on mqtt.tx setting
  if (_prefs.bridge_enabled && bridge && bridge->isRunning()) bridge->sendPacket(pkt);
#endif
#ifdef WITH_ESPNOW_BRIDGE
  if (_prefs.bridge_pkt_src == 0 && espnow_bridge.isRunning()) {
    espnow_bridge.sendPacket(pkt);
  }
#endif

  if (_logging) {
    File f = openAppend(PACKET_LOG_FILE);
    if (f) {
      f.print(getLogDateTime());
      f.printf(": TX, len=%d (type=%d, route=%s, payload_len=%d)", len, pkt->getPayloadType(),
               pkt->isRouteDirect() ? "D" : "F", pkt->payload_len);

      if (pkt->getPayloadType() == PAYLOAD_TYPE_PATH || pkt->getPayloadType() == PAYLOAD_TYPE_REQ ||
          pkt->getPayloadType() == PAYLOAD_TYPE_RESPONSE || pkt->getPayloadType() == PAYLOAD_TYPE_TXT_MSG) {
        f.printf(" [%02X -> %02X]\n", (uint32_t)pkt->payload[1], (uint32_t)pkt->payload[0]);
      } else {
        f.printf("\n");
      }
      f.close();
    }
  }
}
void MyMesh::logTxFail(mesh::Packet *pkt, int len) {
#if defined(WITH_MQTT_NEIGHBORS)
  if (neighbor_discover_active && pkt == neighbor_discover_request
      && neighbor_discover_next < neighbor_discover_count
      && (size_t)neighbor_discover_next < NEIGHBOR_SCOPE_RESULTS) {
    auto& entry = neighbor_discover_metadata[neighbor_discover_next];
    if (entry.status == ND_QUEUED) {
      entry.status = ND_SEND_FAILED;
      neighbor_discover_request = NULL;
      neighbor_discover_until = 0;
    }
  }
#endif

  if (_logging) {
    File f = openAppend(PACKET_LOG_FILE);
    if (f) {
      f.print(getLogDateTime());
      f.printf(": TX FAIL!, len=%d (type=%d, route=%s, payload_len=%d)\n", len, pkt->getPayloadType(),
               pkt->isRouteDirect() ? "D" : "F", pkt->payload_len);
      f.close();
    }
  }
}

int MyMesh::calcRxDelay(float score, uint32_t air_time) const {
  if (_prefs.rx_delay_base <= 0.0f) return 0;
  return (int)((powf(_prefs.rx_delay_base, 0.85f - score) - 1.0f) * air_time);
}

#if MESH_ENABLE_ROOM_FLOOD_RULE_ENGINE
bool MyMesh::evaluateFloodRuleTiming(const mesh::Packet* packet,
                                     bool& fast_track) {
  fast_track = false;
  if (packet == NULL || !packet->isRouteFlood()) return false;

  auto* matched_region = region_map.findMatch(packet, REGION_DENY_FLOOD);
  const bool incoming_region_allowed = matched_region != NULL;
  RegionEntry* incoming_region = packet->hasTransportCodes() ? matched_region : NULL;

  mesh::Packet candidate = *packet;
  uint32_t match_mask = flood_rules.evaluate(
      packet, isAnyTempRadioActive(), incoming_region_allowed, incoming_region);
  bool scope_set = false;
  return flood_rules.applyScope(&candidate, match_mask, scope_set,
                                fast_track, false);
}

static const uint8_t ROOM_MAX_LOOP_MINIMAL[] = { 0, 4, 2, 1 };
static const uint8_t ROOM_MAX_LOOP_MODERATE[] = { 0, 2, 1, 1 };
static const uint8_t ROOM_MAX_LOOP_STRICT[] = { 0, 1, 1, 1 };

bool MyMesh::isLooped(const mesh::Packet* packet,
                      const uint8_t max_counters[]) const {
  uint8_t hash_size = packet->getPathHashSize();
  uint8_t hash_count = packet->getPathHashCount();
  uint8_t occurrences = 0;
  const uint8_t* path = packet->path;
  while (hash_count > 0) {
    if (self_id.isHashMatch(path, hash_size)) occurrences++;
    hash_count--;
    path += hash_size;
  }
  return occurrences >= max_counters[hash_size];
}

int MyMesh::calcRxDelayForPacket(const mesh::Packet* packet, float score,
                                 uint32_t air_time) {
  if (packet != NULL && packet->getPayloadType() == PAYLOAD_TYPE_OTA
      && isPacketOnTempRadio(packet)) return 0;
  bool fast_track = false;
  if (!evaluateFloodRuleTiming(packet, fast_track)) {
    return calcRxDelay(score, air_time);
  }
  if (fast_track) return 0;
  float slow_base =
      FloodFilterPolicy::slowScopeRxDelayBase(_prefs.rx_delay_base);
  return (int)((powf(slow_base, 0.85f - score) - 1.0f) * air_time);
}

uint32_t MyMesh::getSlowFloodRuleRetransmitDelay(
    const mesh::Packet* packet) {
  uint32_t airtime = _radio->getProfileAirtime(
      packet->radio_profile, packet->getRawLength(), packet->tx_cr);
  uint32_t max_delay = FloodFilterPolicy::slowScopeMaxDelay(airtime);
  return getRNG()->nextInt(0, max_delay + 1);
}
#endif

const char *MyMesh::getLogDateTime() {
  static char tmp[32];
  uint32_t now = getRTCClock()->getCurrentTime();
  DateTime dt = DateTime(now);
  sprintf(tmp, "%02d:%02d:%02d - %d/%d/%d U", dt.hour(), dt.minute(), dt.second(), dt.day(), dt.month(),
          dt.year());
  return tmp;
}

uint32_t MyMesh::getRetransmitDelay(const mesh::Packet *packet) {
  uint32_t t = (_radio->getProfileAirtime(packet->radio_profile,
      packet->getRawLength(), packet->tx_cr) * _prefs.tx_delay_factor);
  return getRNG()->nextInt(0, 5*t + 1);
}
uint32_t MyMesh::getDirectRetransmitDelay(const mesh::Packet *packet) {
  uint32_t t = (_radio->getProfileAirtime(packet->radio_profile,
      packet->getRawLength(), packet->tx_cr) * _prefs.direct_tx_delay_factor);
  return getRNG()->nextInt(0, 5*t + 1);
}

bool MyMesh::allowDirectRetry(const mesh::Packet* packet, const uint8_t* next_hop_hash,
                              uint8_t next_hop_hash_len) const {
  if (!_cli.batteryAllowsTransmit(packet)) return false;
  if (_cli.morseReply().ownsReply(packet)) return false;
#if defined(ESP32_PLATFORM)
  if (_prefs.disable_fwd && _prefs.trace_when_repeat_off != 1 && packet
      && packet->isRouteDirect() && packet->getPayloadType() == PAYLOAD_TYPE_TRACE
      && packet->path_len > 0) return false;
#endif
  (void)packet;
  (void)next_hop_hash;
  (void)next_hop_hash_len;
  return _prefs.direct_retry_enabled != 0;
}

void MyMesh::configureDirectRetryPacket(mesh::Packet* retry, const mesh::Packet* original,
                                        uint8_t retry_attempt) {
  if (!_prefs.direct_retry_cr_enabled) {
    if (retry != NULL) retry->tx_cr = 0;
    return;
  }
  mesh::Mesh::configureDirectRetryPacket(retry, original, retry_attempt);
}

uint32_t MyMesh::getDirectRetryEchoDelay(const mesh::Packet* packet) const {
  uint32_t base_ms = constrain((uint32_t)_prefs.direct_retry_base_ms, (uint32_t)10, (uint32_t)5000);
  return base_ms + getDirectRetryPacketAirtimeDelay(packet);
}

uint8_t MyMesh::getDirectRetryMaxAttempts(const mesh::Packet* packet) const {
  if (packet != NULL && packet->getPayloadType() == PAYLOAD_TYPE_TXT_MSG) return 21;
  return constrain(_prefs.direct_retry_attempts, 1, 15);
}

uint32_t MyMesh::getDirectRetryAttemptDelay(const mesh::Packet* packet, uint8_t attempt_idx) {
  uint32_t step_ms = constrain((uint32_t)_prefs.direct_retry_step_ms, (uint32_t)0, (uint32_t)5000);
  return getDirectRetransmitDelay(packet) + getDirectRetryEchoDelay(packet)
      + ((uint32_t)attempt_idx * step_ms);
}

bool MyMesh::allowFloodRetry(const mesh::Packet* packet) const {
  if (!_cli.batteryAllowsTransmit(packet)) return false;
  if (_cli.morseReply().ownsReply(packet)) return false;
  if (_prefs.disable_fwd || _prefs.flood_retry_attempts == 0) return false;
  if (packet != NULL
      && packet->flood_retry_policy == mesh::FLOOD_RETRY_POLICY_DENY) {
    return false;
  }
  return packet == NULL || packet->getPayloadType() != PAYLOAD_TYPE_ADVERT
      || _prefs.flood_retry_advert_enabled;
}

uint8_t MyMesh::getFloodRetryMaxPathLength(const mesh::Packet* packet) const {
  uint8_t general_gate = _prefs.flood_retry_max_path == FLOOD_RETRY_PATH_GATE_DISABLED
      ? FLOOD_RETRY_PATH_GATE_DISABLED
      : constrain(_prefs.flood_retry_max_path, 0, 63);
  uint8_t group_data_gate = _prefs.flood_retry_group_max_path == FLOOD_RETRY_PATH_GATE_DISABLED
      ? FLOOD_RETRY_PATH_GATE_DISABLED
      : constrain(_prefs.flood_retry_group_max_path, 0, 63);
  return applyGroupDataFloodRetryPathGate(packet, general_gate, group_data_gate);
}

uint8_t MyMesh::getFloodRetryMaxAttempts(const mesh::Packet* packet) const {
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

void MyMesh::onRetryConfigChanged() {
  if (!_prefs.direct_retry_enabled) cancelAllDirectRetries();
  if (_prefs.disable_fwd || _prefs.flood_retry_attempts == 0) cancelAllFloodRetries();
}

bool MyMesh::allowPacketForward(const mesh::Packet *packet) {
  if (!_cli.batteryAllowsForward(packet)) return false;
#if defined(ESP32_PLATFORM)
  if (_prefs.disable_fwd && !(_prefs.trace_when_repeat_off == 1
      && packet->isRouteDirect() && packet->getPayloadType() == PAYLOAD_TYPE_TRACE)) return false;
#if MESH_ENABLE_FLOOD_PROFILE_POLICY
  if (!mesh::flood_profiles::allowIngress(packet, _cli.radioProfiles())) {
    if (packet->getPayloadType() != PAYLOAD_TYPE_OTA) {
      if (!deferred_floods) deferred_floods = new (std::nothrow) mesh::flood_profiles::DeferredFloods;
      if (deferred_floods) deferred_floods->remember(packet, _cli.radioProfiles(), millis());
    }
    return false;
  }
#endif
#else
  if (_prefs.disable_fwd) return false;
#endif
  const bool flood = packet->isRouteFlood();
  if (flood && mesh::isFloodHopLimitExceeded(packet, _prefs.flood_max,
                                            _prefs.flood_max_unscoped,
                                            _prefs.flood_max_advert, _prefs.unscoped_limits)) {
    return false;
  }
#if defined(ESP32_PLATFORM)
  if (flood && packet->getPayloadType() == PAYLOAD_TYPE_GRP_DATA
      && !_prefs.flood_channel_data_enabled
      && (_prefs.flood_channel_data_max_hops == FLOOD_CHANNEL_HOPS_ALL
          || packet->getPathHashCount() > _prefs.flood_channel_data_max_hops)) return false;
#endif
#if MESH_ENABLE_ROOM_FLOOD_RULE_ENGINE
  if (flood_rules.shouldBlock(packet, recv_pkt_rule_match_mask,
                              _ms->getMillis(), recv_pkt_rule_actions)) return false;
#endif
  if (flood) {
    bool scope_allowed = recv_pkt_region != NULL;
#if MESH_ENABLE_ROOM_FLOOD_RULE_ENGINE
    scope_allowed = scope_allowed || recv_pkt_regionless_scope_set;
#endif
    if (!scope_allowed && !_cli.allowsUnmatchedFlood(packet)) {
      MESH_DEBUG_PRINTLN(
          "allowPacketForward: unknown transport code, or wildcard not allowed for FLOOD packet");
      return false;
    }
#if MESH_ENABLE_ROOM_FLOOD_RULE_ENGINE
    if (_prefs.loop_detect != LOOP_DETECT_OFF) {
      const uint8_t* maximums = _prefs.loop_detect == LOOP_DETECT_MINIMAL
          ? ROOM_MAX_LOOP_MINIMAL
          : (_prefs.loop_detect == LOOP_DETECT_MODERATE
              ? ROOM_MAX_LOOP_MODERATE : ROOM_MAX_LOOP_STRICT);
      if (isLooped(packet, maximums)) {
        MESH_DEBUG_PRINTLN(
            "allowPacketForward: FLOOD packet loop detected!");
        return false;
      }
    }
#endif
  }
#if MESH_ENABLE_ROOM_FLOOD_RULE_ENGINE
  flood_rules.commitRates(packet, recv_pkt_rule_match_mask,
                          _ms->getMillis());
#endif
  _clock_sync.observeAcceptedFlood(packet);
  return true;
}

bool MyMesh::allowPacketTransmit(const mesh::Packet* packet) const {
#if defined(ESP32_PLATFORM)
  if (!mesh::flood_profiles::allowEgress(packet, _cli.radioProfiles())) return false;
  // A relayed trace already has an SNR path; a local trace does not.
  if (_prefs.disable_fwd && _prefs.trace_when_repeat_off != 1 && packet
      && packet->isRouteDirect() && packet->getPayloadType() == PAYLOAD_TYPE_TRACE
      && packet->path_len > 0) return false;
#endif
  return _cli.batteryAllowsTransmit(packet)
      && mesh::Mesh::allowPacketTransmit(packet);
}

#if defined(ESP32_PLATFORM) && MESH_ENABLE_FLOOD_PROFILE_POLICY
bool MyMesh::deferredFloodCandidate(const mesh::Packet* packet, uint8_t ingress, bool consume) {
  return deferred_floods
      && deferred_floods->match(packet, _cli.radioProfiles(), millis(), ingress, consume);
}
#endif

mesh::DispatcherAction MyMesh::onRecvPacket(mesh::Packet* pkt) {
#if MESH_ENABLE_ROOM_FLOOD_RULE_ENGINE
  bool scope_changed = false;
  bool fast_track_scope_change = false;
  uint32_t actions = 0;
  auto* previous_actions = recv_pkt_rule_actions;
  recv_pkt_rule_actions = &actions;
  recv_pkt_regionless_scope_set = false;
  recv_pkt_rule_match_mask = 0;
  pkt->flood_retry_policy = mesh::FLOOD_RETRY_POLICY_DEFAULT;
  {
    auto* matched_region = region_map.findMatch(pkt, REGION_DENY_FLOOD);
    const bool incoming_region_allowed = matched_region != NULL;
    RegionEntry* incoming_region = pkt->hasTransportCodes() ? matched_region : NULL;
    recv_pkt_rule_match_mask = flood_rules.evaluate(
        pkt, isAnyTempRadioActive(), incoming_region_allowed, incoming_region, 0, &actions);
    if (pkt->isRouteFlood() && flood_rules.hasRetryRules()) {
      pkt->flood_retry_policy = flood_rules.allowsRetry(
          recv_pkt_rule_match_mask, &actions)
          ? mesh::FLOOD_RETRY_POLICY_ALLOW
          : mesh::FLOOD_RETRY_POLICY_DENY;
    }
    bool scope_set = false;
    scope_changed = flood_rules.applyScope(
        pkt, recv_pkt_rule_match_mask, scope_set, fast_track_scope_change, true, &actions);
    recv_pkt_regionless_scope_set = scope_set;
  }
#endif
  recv_pkt_region = pkt->isRouteFlood() ? region_map.findMatch(pkt, REGION_DENY_FLOOD) : NULL;
  mesh::DispatcherAction action = Mesh::onRecvPacket(pkt);
#if MESH_ENABLE_ROOM_FLOOD_RULE_ENGINE
  recv_pkt_rule_actions = previous_actions;
  flood_rules.recordActivity(getRTCClock()->getCurrentTime(), actions);
  if (scope_changed && action != ACTION_RELEASE
      && action != ACTION_MANUAL_HOLD) {
    if (fast_track_scope_change) {
      action = ACTION_RETRANSMIT(0);
    } else {
      uint8_t priority = (action >> 24) - 1;
      action = ACTION_RETRANSMIT_DELAYED(
          priority, getSlowFloodRuleRetransmitDelay(pkt));
    }
  }
#endif
  return action;
}

void MyMesh::sendDefaultPasswordWarning(ClientInfo* client,
                                        uint32_t sender_timestamp,
                                        uint8_t path_hash_size) {
  if (client == NULL || !client->isAdmin()
      || !mesh::defaultAdminPasswordUnchanged(
          _prefs.password, ADMIN_PASSWORD, sizeof(_prefs.password))) return;
  uint8_t data[5 + sizeof(mesh::DEFAULT_PASSWORD_LOGIN_WARNING) - 1];
  uint32_t timestamp = getRTCClock()->getCurrentTimeUnique();
  if (timestamp == sender_timestamp) timestamp++;
  memcpy(data, &timestamp, 4);
  data[4] = TXT_TYPE_CLI_DATA << 2;
  memcpy(data + 5, mesh::DEFAULT_PASSWORD_LOGIN_WARNING, sizeof(data) - 5);
  mesh::Packet* warning = createDatagram(PAYLOAD_TYPE_TXT_MSG, client->id,
                                        client->shared_secret, data, sizeof(data));
  if (warning == NULL) return;
  sendClientReply(client, warning, SERVER_RESPONSE_DELAY + 2000UL, path_hash_size);
}

void MyMesh::onAnonDataRecv(mesh::Packet *packet, const uint8_t *secret, const mesh::Identity &sender,
                            uint8_t *data, size_t len) {
  if (!room_access.allowsIdentity(sender.pub_key)) return;
  if (packet->getPayloadType() == PAYLOAD_TYPE_ANON_REQ) { // received an initial request by a possible admin
                                                           // client (unknown at this stage)
    if (len < 8) {
      MESH_DEBUG_PRINTLN("Rejected incomplete anonymous request");
      return;
    }
    uint32_t sender_timestamp, sender_sync_since;
    memcpy(&sender_timestamp, data, 4);
    memcpy(&sender_sync_since, &data[4], 4); // sender's "sync messags SINCE x" timestamp

    data[len] = 0;                                        // ensure null terminator

    ClientInfo* existing_client =
        acl.getClient(sender.pub_key, PUB_KEY_SIZE);
    ClientInfo* client = existing_client;
    const bool previously_shared = client != NULL && client->shared_login;
    const auto authorization = mesh::authorizeRoomLogin(
        (const char*)&data[8], _prefs.password, _prefs.guest_password, _prefs.ro_password,
        existing_client != NULL && !previously_shared,
        existing_client ? existing_client->permissions : 0,
        _prefs.allow_read_only, PERM_ACL_ROLE_MASK, PERM_ACL_GUEST, PERM_ACL_READ_ONLY,
        PERM_ACL_READ_WRITE, PERM_ACL_ADMIN);
    if (!authorization.accepted) {
      MESH_DEBUG_PRINTLN("Incorrect room password");
      return;
    }
    const uint8_t perm = authorization.role;

    const bool client_existed = existing_client != NULL;
    const uint32_t previous_timestamp =
        client_existed ? existing_client->last_timestamp : 0;
    // Shared credentials use the public reader's replay policy. Existing
    // replay records still apply without allocating a durable slot for every
    // password-granted session.
    const bool guest_password_session = perm == PERM_ACL_READ_WRITE
        && (existing_client == NULL || !existing_client->permissions_are_explicit);
    if (!acl.authorizeLoginTimestamp(
            sender.pub_key, sender_timestamp, previous_timestamp,
            (guest_password_session || authorization.shared_reader) ? PERM_ACL_GUEST : perm)) {
      MESH_DEBUG_PRINTLN(
          "Login rejected: replayed timestamp or replay state unavailable");
      return;
    }

    if (client == NULL) {
      // Room ACL allocation already protects saved roles and can evict other
      // transient sessions when the table is full.
      client = acl.putClient(sender, 0);
      if (client == NULL) {
        MESH_DEBUG_PRINTLN("Login rejected: ACL is full of protected contacts");
        return;
      }
    }
    const uint32_t activity_time = getRTCClock()->getCurrentTime();
    client->last_activity = activity_time;

    MESH_DEBUG_PRINTLN("Login success!");
    const uint8_t previous_permissions = client->permissions;
    const uint32_t previous_sync_since = client->extra.room.sync_since;
    client->shared_login = authorization.shared_reader;
    const bool reset_out_path = packet->isRouteFlood()
        && client->out_path_len != OUT_PATH_FORCE_FLOOD;
    bool persisted_changed = mesh::applySuccessfulClientLogin(
        *client, client_existed, perm, PERM_ACL_ROLE_MASK,
        secret, sender_timestamp, activity_time,
        reset_out_path, OUT_PATH_UNKNOWN);
    mesh::clearObservedClientPath(*client, OUT_PATH_UNKNOWN);
    // A normal reconnect still advertises the companion's last received post.
    // Preserve a server-side skip, including one restored from saved contacts.
    client->extra.room.sync_since = std::max(previous_sync_since, sender_sync_since);
    client->extra.room.pending_ack = 0;
    client->extra.room.push_failures = 0;
    client->extra.room.topic_seen_revision = 0;
    client->extra.room.pending_topic_revision = 0;
    client->extra.room.topic_failures = 0;
    persisted_changed = persisted_changed
        || previous_sync_since != client->extra.room.sync_since;
    if (!authorization.shared_reader && mesh::successfulClientLoginNeedsPersistence(
            client_existed && !previously_shared, previous_permissions, client->permissions,
            PERM_ACL_ROLE_MASK, PERM_ACL_GUEST, persisted_changed)) {
      mesh::scheduleLazyPersistenceMutation(
          dirty_contacts_expiry, contacts_save_failures,
          futureMillis(LAZY_CONTACTS_WRITE_DELAY));
    }

    uint32_t now = getRTCClock()->getCurrentTimeUnique();
    memcpy(reply_data, &now, 4); // response packets always prefixed with timestamp
    // TODO: maybe reply with count of messages waiting to be synced for THIS client?
    reply_data[4] = RESP_SERVER_LOGIN_OK;
    reply_data[5] = 0; // Legacy: was recommended keep-alive interval (secs / 16)
    reply_data[6] = (client->isAdmin() ? 1
        : ((client->permissions & PERM_ACL_ROLE_MASK) == PERM_ACL_GUEST
            ? 2 : 0));
    // LEGACY: reply_data[7] = getUnsyncedCount(client);
    reply_data[7] = client->permissions; // NEW
    getRNG()->random(&reply_data[8], 4);   // random blob to help packet-hash uniqueness
    reply_data[12] = FIRMWARE_VER_LEVEL;  // New field
#if MESH_ENABLE_RADIO_PRESETS
    // A fresh strict-admin login keeps a remotely loaded radio preset.
    if (client->isAdmin()) _cli.radioPresets().onAdminLogin();
#endif

    next_push = futureMillis(PUSH_NOTIFY_DELAY_MILLIS); // delay next push, give RESPONSE packet time to arrive first

    bool login_reply_queued = false;
    if (packet->isRouteFlood()) {
      // let this sender know path TO here, so they can use sendDirect(), and ALSO encode the response
      mesh::Packet *path = createPathReturn(sender, client->shared_secret, packet->path, packet->path_len,
                                            PAYLOAD_TYPE_RESPONSE, reply_data, 13);
      if (path && (login_reply_queued = sendFloodReply(
          path, SERVER_RESPONSE_DELAY, packet->getPathHashSize()))) {
        mesh::beginObservedClientPath(*client, OUT_PATH_UNKNOWN, futureMillis(60000));
      }
    } else {
      mesh::Packet *reply = createDatagram(PAYLOAD_TYPE_RESPONSE, sender, client->shared_secret, reply_data, 13);
      if (reply) {
        if (mesh::Packet::isValidPathLen(client->out_path_len)) { // we have an out_path, so send DIRECT
          login_reply_queued = sendDirect(reply, client->out_path, client->out_path_len, SERVER_RESPONSE_DELAY);
        } else {
          login_reply_queued = sendFloodReply(reply, SERVER_RESPONSE_DELAY, packet->getPathHashSize());
        }
      }
    }
    if (login_reply_queued)
      sendDefaultPasswordWarning(client, sender_timestamp, packet->getPathHashSize());
  }
}

int MyMesh::searchPeersByHash(const uint8_t *hash) {
  int n = 0;
#if defined(WITH_MQTT_NEIGHBORS)
  if (neighbor_discover_active) {
    for (int i = 0; i < neighbor_discover_count && n < MAX_CLIENTS; i++) {
      auto& entry = neighbor_discover[i];
      // ACL clients already have a matching peer entry and shared secret. Adding
      // a second overlay entry would decrypt first and intercept their normal
      // CLI/request traffic for the duration of discovery.
      if (acl.getClient(entry.id.pub_key, PUB_KEY_SIZE) != nullptr) continue;
      // Every counted snapshot key was admitted with a positive heard time.
      if (entry.id.isHashMatch(hash)) {
        matching_peer_indexes[n++] = NEIGHBOR_DISCOVER_PEER_BASE + i;
      }
    }
  }
#endif
  for (int i = 0; i < acl.getNumClients() && n < MAX_CLIENTS; i++) {
    if (acl.getClientByIdx(i)->id.isHashMatch(hash)) {
      matching_peer_indexes[n++] = i; // store the INDEXES of matching contacts (for subsequent 'peer' methods)
    }
  }
  return n;
}

void MyMesh::getPeerSharedSecret(uint8_t *dest_secret, int peer_idx) {
  int i = matching_peer_indexes[peer_idx];
#if defined(WITH_MQTT_NEIGHBORS)
  if (neighbor_discover_active && i >= NEIGHBOR_DISCOVER_PEER_BASE) {
    int oi = i - NEIGHBOR_DISCOVER_PEER_BASE;
    if (oi >= 0 && oi < neighbor_discover_count) {
      self_id.calcSharedSecret(dest_secret, neighbor_discover[oi].id);
      return;
    }
  }
#endif
  if (i >= 0 && i < acl.getNumClients()) {
    // lookup pre-calculated shared_secret
    memcpy(dest_secret, acl.getClientByIdx(i)->shared_secret, PUB_KEY_SIZE);
  } else {
    MESH_DEBUG_PRINTLN("getPeerSharedSecret: Invalid peer idx: %d", i);
  }
}

void MyMesh::onPeerDataRecv(mesh::Packet *packet, uint8_t type, int sender_idx, const uint8_t *secret,
                            uint8_t *data, size_t len) {
  int i = matching_peer_indexes[sender_idx];
#if defined(WITH_MQTT_NEIGHBORS)
  // Overlay response: a heard neighbour (not an ACL client) answering our
  // anon-regions scope query. Consume it and stop -- it is not a client packet.
  if (neighbor_discover_active && i >= NEIGHBOR_DISCOVER_PEER_BASE) {
    int oi = i - NEIGHBOR_DISCOVER_PEER_BASE;
    if (type == PAYLOAD_TYPE_RESPONSE && oi >= 0 && oi < neighbor_discover_count) {
      handleNeighborDiscoverResponse(
          oi, data, len, packet->getSNR(), packet->getRSSI());
    }
    return;
  }
#endif
  if (i < 0 || i >= acl.getNumClients()) { // get from our known_clients table (sender SHOULD already be known in this context)
    MESH_DEBUG_PRINTLN("onPeerDataRecv: invalid peer idx: %d", i);
    return;
  }
  auto client = acl.getClientByIdx(i);
  if (!room_access.allowsIdentity(client->id.pub_key)) return;
#if defined(WITH_MQTT_NEIGHBORS)
  // A neighbour that IS an ACL client resolves to a normal index above, so a
  // scope-query response from it lands here -- match it against the overlay.
  if (neighbor_discover_active && type == PAYLOAD_TYPE_RESPONSE) {
    for (int oi = 0; oi < neighbor_discover_count; oi++) {
      if (client->id.matches(neighbor_discover[oi].id)
          && handleNeighborDiscoverResponse(
                 oi, data, len, packet->getSNR(), packet->getRSSI())) {
        return;
      }
    }
  }
#endif
  if (type == PAYLOAD_TYPE_TXT_MSG && len > 5) { // a CLI command or new Post
    // An inactive unassigned entry cannot create a reader session by sending
    // rejected commands that would otherwise refresh last_activity below.
    if ((client->permissions & PERM_ACL_ROLE_MASK) == PERM_ACL_GUEST
        && client->last_activity == 0) return;
    uint32_t sender_timestamp;
    memcpy(&sender_timestamp, data, 4); // timestamp (by sender's RTC clock - which could be wrong)
    uint8_t flags = (data[4] >> 2);        // message attempt number, and other flags
    const bool admin_cli_reply = flags != TXT_TYPE_PLAIN && client->isAdmin();

    if (!(flags == TXT_TYPE_PLAIN || flags == TXT_TYPE_CLI_DATA || flags == TXT_TYPE_CLI_COMMAND)) {
      MESH_DEBUG_PRINTLN("onPeerDataRecv: unsupported command flags received: flags=%02x", (uint32_t)flags);
      return;
    }

    // len can be > original length, but 'text' will be padded with zeroes
    data[len] = 0; // need to make a C string again, with null terminator
    const char* text = (const char*)&data[5];
    const size_t text_len = strlen(text);
    if (flags == TXT_TYPE_PLAIN && handleRoomMailText(client, packet, secret, data, len)) return;

    uint8_t temp[5 + mesh::RemoteCliReplyCache::MAX_REPLY_TEXT + 1];
    temp[5] = 0;
    bool send_ack = false;
    const uint32_t morse_mutation_before = _cli.morseReply().generation();

    if (flags == TXT_TYPE_PLAIN) {
      const uint8_t role = client->permissions & PERM_ACL_ROLE_MASK;
      // Management roles grant their specific CLI permissions, not room posting.
      if (role != PERM_ACL_READ_WRITE && role != PERM_ACL_ADMIN) return;

      uint8_t message_fingerprint[MAX_HASH_SIZE];
      mesh::Utils::sha256(message_fingerprint, sizeof(message_fingerprint),
                          client->id.pub_key, PUB_KEY_SIZE,
                          (const uint8_t*)text, text_len);
      if (!recent_room_posts.find(message_fingerprint, sender_timestamp)) {
        if (sender_timestamp <= client->extra.room.last_post_timestamp) return;
        serviceRoomQuotas();
        const uint16_t prior_quota = client->extra.room.post_quota_used;
        if (!room_access.consumePost(client->extra.room.post_quota_used)) return;
        if (!addPost(client, text)) {
          client->extra.room.post_quota_used = prior_quota;
          return;
        }
        client->extra.room.last_post_timestamp = sender_timestamp;
        recent_room_posts.remember(message_fingerprint, sender_timestamp);
      }
      // Exact retries are ACKed again regardless of whether newer posts have
      // advanced this client's room-post replay timestamp.
      send_ack = true;
    } else { // TXT_TYPE_CLI_DATA or TXT_TYPE_CLI_COMMAND
      uint32_t request_id = sender_timestamp;
      mesh::RemoteCliRequest::parse(data, len, 5, request_id);
      const uint32_t command_fingerprint =
          mesh::RemoteCliReplyCache::fingerprint(text, text_len);
      const char* cached_response = NULL;
      bool cached_authoritative_reply = false;
      const bool cached_retry = remote_cli_reply_cache.lookup(
          client->id.pub_key, request_id, command_fingerprint,
          &cached_response, &cached_authoritative_reply);

      if (sender_timestamp < client->last_timestamp && !cached_retry) {
        MESH_DEBUG_PRINTLN("onPeerDataRecv: possible replay attack detected");
        return;
      }

      const bool repeated_timestamp = sender_timestamp == client->last_timestamp;
      if (sender_timestamp > client->last_timestamp) {
        client->last_timestamp = sender_timestamp;
      }

      // Cached results must obey current permissions too. A former admin may
      // recover an own-route reply, but cannot replay cached privileged output.
      char normalized[mesh::RemoteCliReplyCache::MAX_REPLY_TEXT + 1];
      StrHelper::strncpy(normalized, text, sizeof(normalized));
      char prefix[4] = {};
      const char* body = mesh::normalizeRoomClientPathCommand(normalized, prefix);
      const uint8_t role = client->permissions & PERM_ACL_ROLE_MASK;
      const bool own_path_allowed =
          (mesh::classifyRoomClientPathCommand(body) != mesh::RoomClientPathCommand::None
              || strcmp(body, "get room.catchup") == 0 || strncmp(body, "room.catchup ", 13) == 0
              || strncmp(body, "mail ", 5) == 0 || strcmp(body, "mail") == 0
              || strncmp(body, "get room.board", 14) == 0)
          && (role == PERM_ACL_READ_ONLY || role == PERM_ACL_READ_WRITE
              || role == PERM_ACL_ADMIN
              || (role == PERM_ACL_GUEST && client->last_activity != 0));
      if (cached_retry && !client->isAdmin() && !own_path_allowed) {
        strcpy((char*)&temp[5], "Err - admin permission required");
        temp[4] = (TXT_TYPE_CLI_DATA << 2);
      } else if (cached_retry && cached_authoritative_reply) {
        // Only the original exact response owns the listen barrier. Do not
        // replay a success-looking handoff reply after failure/cancellation.
        return;
      } else if (cached_retry) {
        MESH_DEBUG_PRINTLN("onPeerDataRecv: replaying cached remote CLI reply");
        size_t cached_len = strlen(cached_response);
        if (cached_len > mesh::RemoteCliReplyCache::MAX_REPLY_TEXT) {
          cached_len = mesh::RemoteCliReplyCache::MAX_REPLY_TEXT;
        }
        memcpy(&temp[5], cached_response, cached_len);
        temp[5 + cached_len] = 0;
        temp[4] = (TXT_TYPE_CLI_DATA << 2);
      } else if (repeated_timestamp) {
        MESH_DEBUG_PRINTLN("onPeerDataRecv: duplicate remote CLI request has no cached reply");
        return;
      } else {
        if (!handleClientPathCommand(client, (char*)text, (char*)&temp[5])
            && !handleRoomCatchUpCommand(client, (char*)text, (char*)&temp[5])
            && !handleRoomMailClientCommand(client, text, request_id, (char*)&temp[5],
                                            mesh::RemoteCliReplyCache::MAX_REPLY_TEXT + 1)) {
          if (client->isAdmin()) {
            _cli.morseReply().beginCommand(client->id.pub_key);
            handleCommand(sender_timestamp, (char*)text, (char*)&temp[5],
                          i, packet->getPathHashSize());
            _cli.morseReply().endCommand();
          } else {
            strcpy((char*)&temp[5], "Err - admin permission required");
          }
        }
        temp[5 + mesh::RemoteCliReplyCache::MAX_REPLY_TEXT] = 0;
        if (temp[5] == 0) strcpy((char*)&temp[5], "OK");
        remote_cli_reply_cache.remember(client->id.pub_key, request_id,
                                        command_fingerprint,
                                        (char*)&temp[5],
                                        _cli.morseReply().generation() != morse_mutation_before);
        temp[4] = (TXT_TYPE_CLI_DATA << 2);
      }
      // CLI_DATA replies are the result signal; no separate ACK is expected.
    }

    uint32_t now = getRTCClock()->getCurrentTimeUnique();
    client->last_activity = now;
    client->extra.room.push_failures = 0; // reset so push can resume (if prev failed)

    uint32_t delay_millis;
    if (send_ack) {
      uint32_t ack_hash; // prove receipt of this timestamp, attempt, text, and sender
      mesh::Utils::sha256((uint8_t*)&ack_hash, 4, data, 5 + text_len,
                          client->id.pub_key, PUB_KEY_SIZE);

      if (!mesh::Packet::isValidPathLen(client->out_path_len)) {
        mesh::Packet *ack = createAck(ack_hash);
        if (ack) sendFloodReply(ack, TXT_ACK_DELAY, packet->getPathHashSize());
        delay_millis = TXT_ACK_DELAY + REPLY_DELAY_MILLIS;
      } else {
        uint32_t d = TXT_ACK_DELAY;
        if (getExtraAckTransmitCount() > 0) {
          mesh::Packet *a1 = createMultiAck(ack_hash, 1);
          if (a1) sendDirect(a1, client->out_path, client->out_path_len, d);
          d += 300;
        }

        mesh::Packet *a2 = createAck(ack_hash);
        if (a2) sendDirect(a2, client->out_path, client->out_path_len, d);
        delay_millis = d + REPLY_DELAY_MILLIS;
      }
    } else {
      delay_millis = 0;
    }

    int reply_text_len = strlen((char*)&temp[5]);
    if (reply_text_len > 0) {
      if (now == sender_timestamp) {
        // WORKAROUND: the two timestamps need to be different, in the CLI view
        now++;
      }
      memcpy(temp, &now, 4); // mostly an extra blob to help make packet_hash unique

      // calc expected ACK reply
      // mesh::Utils::sha256((uint8_t *)&expected_ack_crc, 4, temp, 5 + reply_text_len, self_id.pub_key,
      // PUB_KEY_SIZE);

      auto reply = createDatagram(PAYLOAD_TYPE_TXT_MSG, client->id, secret,
                                  temp, 5 + reply_text_len);
      if (reply) reply->radio_reply = admin_cli_reply;
      if (_cli.morseReply().generation() != morse_mutation_before) {
        // One first copy per radio profile, without alternate paths/retries
        // that could remain queued after the listen handoff.
        _cli.morseReply().prepareReply(reply);
        const bool queued = reply && (!mesh::Packet::isValidPathLen(client->out_path_len)
            ? sendFloodReply(reply, delay_millis + SERVER_RESPONSE_DELAY, packet->getPathHashSize())
            : sendDirect(reply, client->out_path, client->out_path_len, delay_millis + SERVER_RESPONSE_DELAY));
        _cli.morseReply().armReply(reply, queued);
      } else if (reply) {
        sendClientReply(client, reply, delay_millis + SERVER_RESPONSE_DELAY,
                         packet->getPathHashSize());
      }
    }
  } else if (type == PAYLOAD_TYPE_REQ && len >= 5) {
    uint32_t sender_timestamp;
    memcpy(&sender_timestamp, data, 4); // timestamp (by sender's RTC clock - which could be wrong)
    const bool keep_alive = data[4] == REQ_TYPE_KEEP_ALIVE;
    uint32_t since = 0;
    uint8_t canonical_poll[5];
    const uint8_t* request_bytes = data + 4;
    size_t request_length = len - 4;
    if (keep_alive) {
      if (!packet->isRouteDirect()) return;
      if (len >= 9) memcpy(&since, data + 5, 4);
      canonical_poll[0] = data[4]; memcpy(canonical_poll + 1, &since, 4);
      request_bytes = canonical_poll; request_length = sizeof(canonical_poll);
    }
    uint8_t fingerprint[MAX_HASH_SIZE];
    mesh::Utils::sha256(fingerprint, sizeof(fingerprint), client->id.pub_key, PUB_KEY_SIZE,
                        request_bytes, request_length);
    const bool request_retry = recent_room_polls.find(fingerprint, sender_timestamp);
    if (sender_timestamp < client->last_timestamp && !request_retry) return;
    serviceRoomQuotas();
    if (!request_retry && !room_access.consumeKeepAlive(client->extra.room.poll_quota_used)) return;
    recent_room_polls.remember(fingerprint, sender_timestamp);
    // All accepted keep-alive retries get an ACK without rewinding catch-up or
    // cancelling a newer pending delivery, even if no new request advanced RTC.
    if (keep_alive && request_retry) {
        uint32_t ack_hash;
        uint8_t ack_data[9];
        memcpy(ack_data, data, 5); memcpy(ack_data + 5, &since, 4);
        mesh::Utils::sha256((uint8_t*)&ack_hash, 4, ack_data, 9, client->id.pub_key, PUB_KEY_SIZE);
        if (mesh::Packet::isValidPathLen(client->out_path_len)) {
          auto reply = createAck(ack_hash);
          if (reply) {
            reply->payload[reply->payload_len++] = getUnsyncedCount(client);
            sendDirect(reply, client->out_path, client->out_path_len, SERVER_RESPONSE_DELAY);
          }
        }
        return;
    }
    if (sender_timestamp < client->last_timestamp && !request_retry) { // prevent replay attacks
      MESH_DEBUG_PRINTLN("onPeerDataRecv: possible replay attack detected");
    } else {
      if (sender_timestamp > client->last_timestamp) client->last_timestamp = sender_timestamp;

      uint32_t now = getRTCClock()->getCurrentTime();
      client->last_activity = now; // <-- THIS will keep client connection alive
      client->extra.room.push_failures = 0;   // reset so push can resume (if prev failed)

      if (data[4] == REQ_TYPE_KEEP_ALIVE && packet->isRouteDirect()) { // request type
        uint32_t forceSince = 0;
        if (len >= 9) {                     // optional - last post_timestamp client received
          memcpy(&forceSince, &data[5], 4); // NOTE: this may be 0, if part of decrypted PADDING!
        } else {
          memcpy(&data[5], &forceSince, 4); // make sure there are zeroes in payload (for ack_hash calc below)
        }
        if (forceSince > client->extra.room.sync_since) {
          // The companion may still report its older received timestamp after
          // a user/admin skip. A routine poll must not restore that backlog.
          client->extra.room.sync_since = forceSince;
        }

        client->extra.room.pending_ack = 0;
        client->extra.room.pending_topic_revision = 0;

        // RULE: only send keep_alive response DIRECT!
        if (mesh::Packet::isValidPathLen(client->out_path_len)) {
          uint32_t ack_hash; // calc ACK to prove to sender that we got request
          mesh::Utils::sha256((uint8_t *)&ack_hash, 4, data, 9, client->id.pub_key, PUB_KEY_SIZE);

          auto reply = createAck(ack_hash);
          if (reply) {
            reply->payload[reply->payload_len++] = getUnsyncedCount(client); // NEW: add unsynced counter to end of ACK packet
            sendDirect(reply, client->out_path, client->out_path_len, SERVER_RESPONSE_DELAY);
          }
        }
      } else {
        const size_t reply_capacity =
            mesh::clientACLReplyCapacity(packet->isRouteFlood(), packet->path_len);
        int reply_len = handleRequest(client, sender_timestamp, &data[4], len - 4, reply_capacity);
        if (reply_len > 0) { // valid command
          if (packet->isRouteFlood()) {
            // let this sender know path TO here, so they can use sendDirect(), and ALSO encode the response
            mesh::Packet *path = createPathReturn(client->id, secret, packet->path, packet->path_len,
                                                  PAYLOAD_TYPE_RESPONSE, reply_data, reply_len);
            if (path) sendFloodReply(path, SERVER_RESPONSE_DELAY, packet->getPathHashSize());
          } else {
            mesh::Packet *reply = createDatagram(PAYLOAD_TYPE_RESPONSE, client->id, secret, reply_data, reply_len);
            if (reply) {
              sendClientReply(client, reply, SERVER_RESPONSE_DELAY,
                               packet->getPathHashSize());
            }
          }
        }
      }
    }
  }
}

bool MyMesh::onPeerPathRecv(mesh::Packet *packet, int sender_idx, const uint8_t *secret, uint8_t *path,
                            uint8_t path_len, uint8_t extra_type, uint8_t *extra, uint8_t extra_len) {
  // TODO: prevent replay attacks
  int i = matching_peer_indexes[sender_idx];

  if (i >= 0 && i < acl.getNumClients()) { // get from our known_clients table (sender SHOULD already be known in this context)
    MESH_DEBUG_PRINTLN("PATH to client, path_len=%d", (uint32_t)path_len);
    auto client = acl.getClientByIdx(i);
    if (!room_access.allowsIdentity(client->id.pub_key)) return false;
    const bool captured_login_path = packet->isRouteDirect() && extra_type == 0x0F
        && mesh::captureObservedClientPath(*client, path, path_len, futureMillis(0));
    // PATH has no durable replay freshness signal. Keep it RAM-only and do not
    // let a replay replace an operator-selected force-flood route.
    // Preserve normal room-app discovery, but do not let the delayed login
    // PATH overwrite a route the user explicitly selected in the meantime.
    if (!captured_login_path || !client->out_path_is_persistable
        || !mesh::Packet::isValidPathLen(client->out_path_len)) {
      const bool persistence_allowed = mesh::clientPathPersistenceAllowed(
          MyMesh::saveFilter(client), false /* no durable replay proof */);
      const mesh::ClientPathUpdateResult path_update =
          mesh::applyReceivedClientPath(
              *client, path, path_len, persistence_allowed,
              OUT_PATH_FORCE_FLOOD);
      (void)path_update;
    }
    client->last_activity = getRTCClock()->getCurrentTime();
  } else {
    MESH_DEBUG_PRINTLN("onPeerPathRecv: invalid peer idx: %d", i);
  }

  if (extra_type == PAYLOAD_TYPE_ACK && extra_len >= 4) {
    // also got an encoded ACK!
    processAck(extra);
  }

  // NOTE: no reciprocal path send!!
  return false;
}

void MyMesh::onAckRecv(mesh::Packet *packet, uint32_t ack_crc) {
  if (processAck((uint8_t *)&ack_crc)) {
    packet->markDoNotRetransmit(); // ACK was for this node, so don't retransmit
  }
}

void MyMesh::onAdvertRecv(mesh::Packet* packet, const mesh::Identity& id,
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

#if defined(WITH_MQTT_NEIGHBORS)
  bool is_share = packet->hasTransportCodes()
      && packet->transport_codes[0] == 0 && packet->transport_codes[1] == 0;
  if (packet->getPathHashCount() == 0 && !is_share) {
    AdvertDataParser parser(app_data, app_data_len);
    if (parser.isValid() && parser.getType() == ADV_TYPE_REPEATER) {
      putNeighbour(id, timestamp, packet->getSNR(), packet->getRSSI());
    }
  }
#endif
}

void MyMesh::onGroupPacketRecv(mesh::Packet* packet) {
#if MESH_ENABLE_FLEET_CONTROL
  if (_cli.fleetChannel()) {
    TransportKey scope;
    const bool known = mesh::captureFleetReplyScope(region_map, recv_pkt_region, packet, scope);
    _cli.fleetChannel()->receive(packet, *this, known ? &scope : nullptr);
  }
#endif
  _clock_sync.observeGroupPacket(packet);
}

void MyMesh::servicePendingPrimaryRadioSettings(bool tx_gap) {
  if (!_cli.primaryRadioApplyReady(!hasOutbound() && _mgr->getOutboundTotal() == 0)) return;
  const bool revert_radio_due = revert_radio_at && millisHasNowPassed(revert_radio_at);
  const bool radio_apply_ready = !radio_apply_retry_at || millisHasNowPassed(radio_apply_retry_at);
  bool radio_apply_failed = false;
  if (revert_radio_due && !temp_radio_applied) {
    // The temporary window ended before it could be applied. Drop both timers
    // so a previously busy radio cannot switch to the expired channel later.
    set_radio_at = revert_radio_at = 0;
    radio_apply_retry_at = 0;
    radio_apply_failures = 0;
    MESH_DEBUG_PRINTLN("Temp radio params expired before apply");
  } else if (revert_radio_due && !hasOutbound() && radio_apply_ready) {
    if (applySavedRadioParams()) {
      set_radio_at = revert_radio_at = 0;
      temp_radio_applied = false;
#if defined(ESP32_PLATFORM)
      rx_watchdog_timing.setTempDuration(0);
      rx_inactivity_watchdog.reset();
#endif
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
#if defined(ESP32_PLATFORM)
      rx_watchdog_timing.setTempDuration(uint32_t(revert_radio_at - set_radio_at) / 1000);
      rx_inactivity_watchdog.reset();
#endif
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

#if defined(ESP32_PLATFORM)
const char* MyMesh::rxWatchdogPauseReason() const {
  if (_prefs.disable_fwd) return "repeat off";
#if defined(MESH_PRIMARY_ESPNOW) && MESH_PRIMARY_ESPNOW
  if (mesh::wireless::control().blocked(mesh::wireless::EspNow)) return "espnow off";
#endif
  // An expired or canceled temporary session may still be waiting for a TX gap.
  if (temp_radio_applied && revert_radio_at
      && int32_t(uint32_t(futureMillis(0) - revert_radio_at)) >= 0) return "restoring radio";
  return nullptr;
}

void MyMesh::checkRxInactivityWatchdog() {
  if (rxWatchdogPauseReason()) {
    rx_inactivity_watchdog.reset();
    return;
  }
  const uint32_t interval = rx_watchdog_timing.watchdogMillis(_prefs.rx_watchdog_enabled);
  if (rx_inactivity_watchdog.expired(millis(), getLastMeshCoreRecvMillis(), interval)) {
    MESH_DEBUG_PRINTLN("RX watchdog: no MeshCore packet received, rebooting");
    rx_inactivity_watchdog.reset();
    _cli.getBoard()->reboot();
  }
}

bool MyMesh::handleRxWatchdogCommand(const char* command, char* reply) {
  if (strcmp(command, "get rx.watchdog") == 0) {
    if (const char* reason = rxWatchdogPauseReason()) {
      snprintf(reply, 160, "> off; rx.watchdog=off (%s)", reason);
    } else {
      snprintf(reply, 160, "> %s; rx.watchdog=%s%s",
               rx_watchdog_timing.watchdogMillis(_prefs.rx_watchdog_enabled) ? "on" : "off",
               rx_watchdog_timing.watchdogLabel(_prefs.rx_watchdog_enabled),
               rx_watchdog_timing.isTemporary() ? " (tempradio)" : "");
    }
    return true;
  }
  if (strncmp(command, "set rx.watchdog ", 16) != 0) return false;
  const char* value = command + 16;
  if (strcmp(value, "on") != 0 && strcmp(value, "off") != 0) {
    strcpy(reply, "Err - usage: set rx.watchdog <on|off>");
    return true;
  }
  const uint8_t previous = _prefs.rx_watchdog_enabled;
  _prefs.rx_watchdog_enabled = strcmp(value, "on") == 0;
  if (!_cli.saveCommonPrefs()) {
    _prefs.rx_watchdog_enabled = previous;
    strcpy(reply, "Error: save unconfirmed; reboot may differ");
    return true;
  }
  rx_inactivity_watchdog.reset();
  snprintf(reply, 160, "OK - saved %s", value);
  return true;
}
#endif

void MyMesh::onSendComplete(mesh::Packet* packet) {
  mesh::Mesh::onSendComplete(packet);
  _cli.servicePendingTxPower();
  _cli.morseReply().complete(packet);
#if MESH_ENABLE_FLEET_CONTROL
  if (_cli.fleetChannel()) _cli.fleetChannel()->complete(packet, _cli.radioProfiles());
#endif
  _cli.servicePendingRxSettings();
  _cli.radioProfiles().servicePendingTuning();
  servicePendingPrimaryRadioSettings(true);
}

void MyMesh::onSendFail(mesh::Packet* packet) {
  mesh::Mesh::onSendFail(packet);
  _cli.morseReply().fail(packet);
#if MESH_ENABLE_FLEET_CONTROL
  if (_cli.fleetChannel()) _cli.fleetChannel()->fail(packet, _cli.radioProfiles());
#endif
}

void MyMesh::onRadioProfileCopyQueued(mesh::Packet* packet,
                                     const mesh::Packet* original,
                                     uint8_t priority) {
  mesh::Mesh::onRadioProfileCopyQueued(packet, original, priority);
  _cli.morseReply().copy(original, packet);
#if MESH_ENABLE_FLEET_CONTROL
  if (_cli.fleetChannel()) _cli.fleetChannel()->copy(packet, original);
#endif
}

#if defined(WITH_MQTT_NEIGHBORS)

#define CTL_TYPE_NODE_DISCOVER_REQ   0x80
#define CTL_TYPE_NODE_DISCOVER_RESP  0x90

void MyMesh::putNeighbour(const mesh::Identity &id, uint32_t /*timestamp*/, float snr,
                          int16_t rssi) {
  // find existing neighbour, else use least recently updated
  uint32_t oldest_timestamp = 0xFFFFFFFF;
  NeighbourInfo *neighbour = &neighbours[0];
  for (int i = 0; i < MAX_NEIGHBOURS; i++) {
    // if neighbour already known, we should update it
    if (id.matches(neighbours[i].id)) {
      neighbour = &neighbours[i];
      break;
    }

    // otherwise we should update the least recently updated neighbour
    if (neighbours[i].heard_timestamp < oldest_timestamp) {
      neighbour = &neighbours[i];
      oldest_timestamp = neighbour->heard_timestamp;
    }
  }

  // update neighbour info
  // A slot taken over by another identity forgets the old one's radio2.
  if (!id.matches(neighbour->id)) neighbour->radio2 = Radio2DiscoverTrailer::unknown();
  neighbour->id = id;
  neighbour->heard_timestamp = getRTCClock()->getCurrentTime();
  neighbour->snr = (int8_t)(snr * 4);
  neighbour->rssi = rssi;
}

void MyMesh::onControlDataRecv(mesh::Packet* packet) {
  uint8_t type = packet->payload[0] & 0xF0;    // just test upper 4 bits
  // A room server is ADV_TYPE_ROOM, so it does NOT answer node-discover requests
  // (those filter for repeaters). It only records repeater responses to its own
  // discovery, to build the neighbour table.
  if (type == CTL_TYPE_NODE_DISCOVER_RESP && packet->payload_len >= 6) {
    uint8_t node_type = packet->payload[0] & 0x0F;
    if (node_type != ADV_TYPE_REPEATER) {
      return;
    }
    if (packet->payload_len < 6 + PUB_KEY_SIZE) {
      MESH_DEBUG_PRINTLN("onControlDataRecv: DISCOVER_RESP pubkey too short: %d", (uint32_t)packet->payload_len);
      return;
    }

    if (pending_discover_tag == 0 || millisHasNowPassed(pending_discover_until)) {
      pending_discover_tag = 0;
      return;
    }
    uint32_t tag;
    memcpy(&tag, &packet->payload[2], 4);
    if (tag != pending_discover_tag) {
      return;
    }

    mesh::Identity id(&packet->payload[6]);
    if (id.matches(self_id)) {
      return;
    }
    putNeighbour(id, getRTCClock()->getCurrentTime(), packet->getSNR(),
                 packet->getRSSI());
    // Its radio2 (MediaMesh) profile, when the reply carries one after the
    // full key; no trailer (older firmware) is unknown, not off.
    noteNeighbourRadio2(id, Radio2DiscoverTrailer::parse(
        &packet->payload[6 + PUB_KEY_SIZE], packet->payload_len - (6 + PUB_KEY_SIZE)));
  }
}

void MyMesh::sendNodeDiscoverReq() {
  uint8_t data[10];
  // Bit 1: "add your radio2 profile" (docs/radio_profiles.md). Stock firmware
  // ignores it; the reply limit is unchanged. Published per neighbour as `radio2`.
  data[0] = CTL_TYPE_NODE_DISCOVER_REQ | 0x02; // prefix_only=0
  data[1] = (1 << ADV_TYPE_REPEATER);
  getRNG()->random(&data[2], 4); // tag
  memcpy(&pending_discover_tag, &data[2], 4);
  pending_discover_until = futureMillis(60000);
  uint32_t since = 0;
  memcpy(&data[6], &since, 4);

  auto pkt = createControlData(data, sizeof(data));
  if (pkt) {
    sendZeroHop(pkt);
  }
}

#endif // WITH_MQTT_NEIGHBORS

#if ROOM_POSTS_RTC_SLOW_STORAGE
#include <esp_attr.h>
#include <sdkconfig.h>
#include <stdlib.h>
#if !defined(CONFIG_IDF_TARGET_ESP32)
#error "Qualified RTC slow Room posts require classic ESP32"
#endif
static_assert(MAX_UNSYNCED_POSTS == 32 && sizeof(PostInfo) == 188,
              "Keep the complete qualified Room post capacity and geometry");
#if ROOM_GAMES_RTC_SLOW_STORAGE
static_assert(sizeof(PostInfo) * MAX_UNSYNCED_POSTS + sizeof(mesh::games::RoomGameServer) <= 7600,
              "Leave RTC SLOW bank space for the SDK and retained board state");
RTC_SLOW_ATTR mesh::games::RoomGameServer MyMesh::room_games;
#endif
#if ROOM_REPLAY_CACHE_RTC_SLOW_STORAGE
static_assert(sizeof(mesh::LogicalMessageCache<ROOM_MESSAGE_CACHE_SIZE>) <= 1024,
              "Keep the Room replay cache within the retained RAM budget");
RTC_SLOW_ATTR mesh::LogicalMessageCache<ROOM_MESSAGE_CACHE_SIZE> MyMesh::recent_room_posts;
#endif
namespace {
const void* room_rtc_posts_owner = nullptr;

PostInfo (&acquireRoomRtcPosts(const void* owner))[MAX_UNSYNCED_POSTS] {
  // This bank belongs to one mesh object. NDEBUG cannot permit aliases.
  if (!owner || room_rtc_posts_owner) abort();
  // A concrete non-template local static honors RTC placement and constructs
  // Identity before MyMesh's reference is initialized, across translation units.
  alignas(4) static RTC_SLOW_ATTR PostInfo storage[MAX_UNSYNCED_POSTS];
  room_rtc_posts_owner = owner;
  return storage;
}

void releaseRoomRtcPosts(const void* owner) {
  if (!owner || room_rtc_posts_owner != owner) abort();
  room_rtc_posts_owner = nullptr;
}
} // namespace
#endif

MyMesh::MyMesh(mesh::MainBoard &board, mesh::Radio &radio, mesh::MillisecondClock &ms, mesh::RNG &rng,
               mesh::RTCClock &rtc, mesh::MeshTables &tables)
    : mesh::Mesh(radio, ms, rng, rtc, *createInfrastructurePacketManager(36), tables),
      region_map(key_store), temp_map(key_store),
      _cli(board, rtc, sensors, region_map, acl, &_prefs, this),
      _clock_sync(radio, ms, rtc, acl, sensors, _prefs.tx_delay_factor, this),
#if ROOM_POSTS_RTC_SLOW_STORAGE
      posts(acquireRoomRtcPosts(this)),
#endif
      telemetry(MAX_PACKET_PAYLOAD - 4)
#ifdef WITH_MQTT_BRIDGE
      , bridge(nullptr)
  #if defined(WITH_ESPNOW_BRIDGE)
      , espnow_bridge(&_prefs, _mgr, &rtc)
      , shared_espnow_retry_at(0)
  #endif
#endif
{
  last_millis = 0;
  uptime_millis = 0;
  next_local_advert = next_flood_advert = 0;
  dirty_contacts_expiry = 0;
  contacts_save_failures = 0;
  _logging = false;
  region_load_active = false;
  set_radio_at = revert_radio_at = 0;
  active_cr = LORA_CR;
  temp_radio_applied = false;
  saved_radio_apply_pending = false;
  radio_apply_retry_at = 0;
  radio_apply_failures = 0;
  recv_pkt_region = NULL;
#if MESH_ENABLE_ROOM_FLOOD_RULE_ENGINE
  recv_pkt_rule_match_mask = 0;
  recv_pkt_regionless_scope_set = false;
#endif

  // defaults
  _prefs.airtime_factor = 1.0;   // one half
  _prefs.rx_delay_base = 0.0f;   // off by default, was 10.0
  _prefs.tx_delay_factor = 0.5f; // was 0.25f;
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
  _prefs.disable_fwd = 1;
  _prefs.advert_interval = 1;        // default to 2 minutes for NEW installs
  _prefs.flood_advert_interval = 47; // 47 hours
  _prefs.flood_max = 64;
  _prefs.flood_max_unscoped = 64;
  _prefs.flood_max_advert = 8;
  _prefs.flood_channel_data_enabled = 1;
  _prefs.flood_retry_group_max_path = FLOOD_RETRY_GROUP_MAX_PATH_DEFAULT;
  _prefs.interference_threshold = 0; // disabled
  _prefs.radio_fem_rxgain = 0;       // LoRa FEM RX gain off by default (FEM boards)
  _prefs.cad_enabled = DEFAULT_CAD_ENABLED;
  _prefs.powersaving_enabled = DEFAULT_POWERSAVING_ENABLED ? 1 : 0;
  _prefs.rx_powersaving_enabled = DEFAULT_RXPS_ENABLED ? 1 : 0;
  _prefs.rx_ps_level = DEFAULT_RXPS_LEVEL;
  _prefs.rx_ps_preamble = DEFAULT_RXPS_PREAMBLE;
  _prefs.rx_ps_rx_us = RX_POWERSAVING_DEFAULT_RX_US;
  _prefs.rx_ps_sleep_us = RX_POWERSAVING_DEFAULT_SLEEP_US;
#ifdef ROOM_PASSWORD
  StrHelper::strncpy(_prefs.guest_password, ROOM_PASSWORD, sizeof(_prefs.guest_password));
#endif

  // GPS defaults
  _prefs.gps_enabled = 0;
  _prefs.gps_interval = 0;
  _prefs.advert_loc_policy = DEFAULT_ADVERT_LOC_POLICY;

#if defined(USE_SX1262) || defined(USE_SX1268) || defined(USE_LR1110) \
    || defined(USE_LR2021) || defined(SX126X_RX_BOOSTED_GAIN) \
    || defined(RX_BOOSTED_GAIN)
  _prefs.rx_boosted_gain = mesh::radio::configuredRxBoostedGainDefault();
#endif
  _prefs.radio_fem_rxgain = 0;
  _prefs.radio_fem_txgain = 0;
  // Observer defaults (alert.*, etc.) moved to applyMQTTDefaults() - they live
  // in /mqtt_prefs now, not NodePrefs.

  // bridge defaults (same as repeater)
  _prefs.bridge_enabled = 1;    // enabled
  _prefs.espnow_bridge_enabled = 1;  // preserves the Full image's former combined default
  _prefs.bridge_delay   = 500;  // milliseconds
  _prefs.bridge_pkt_src = 1;    // logRx (RX packets)
  _prefs.bridge_baud = 115200;  // baud rate
  _prefs.bridge_channel = 1;    // channel 1
  _prefs.bridge_format = mesh::bridge::ESPNOW_FORMAT_WRAPPED;

  // MQTT/WiFi/timezone defaults live in /mqtt_prefs now (see applyMQTTDefaults).

  next_post_idx = 0;
  next_client_idx = 0;
  next_push = 0;
  memset(posts, 0, sizeof(posts));
  _num_posted = _num_post_pushes = 0;

#if defined(WITH_MQTT_NEIGHBORS)
  pending_discover_tag = 0;
  pending_discover_until = 0;
  neighbor_discover_count = 0;
  neighbor_discover_next = 0;
  neighbor_discover_publish_count = 0;
  neighbor_discover_queried_count = 0;
  neighbor_discover_json_size = 0;
  neighbor_discover_truncated = false;
  neighbor_discover_active = false;
  neighbor_table_refresh_active = false;
  neighbor_table_refresh_periodic = false;
  neighbor_discover_periodic = false;
  neighbor_discover_until = 0;
  neighbor_discover_request = NULL;
  next_neighbors_publish = 0;
  self_scopes_buf[0] = 0;
  self_default_scope_buf[0] = 0;
  neighbor_discover_origin[0] = 0;
  memset(neighbours, 0, sizeof(neighbours));
#endif

  memset(default_scope.key, 0, sizeof(default_scope.key));
}

#if ROOM_POSTS_RTC_SLOW_STORAGE
MyMesh::~MyMesh() {
#if ROOM_GAMES_PSRAM_STORAGE
  if (room_games) {
    room_games->~RoomGameServer();
    heap_caps_free(room_games);
  }
#endif
#if defined(ESP32_PLATFORM) && MESH_ENABLE_FLOOD_PROFILE_POLICY
  delete deferred_floods;
#endif
  releaseRoomRtcPosts(this);
}
#endif

#ifdef WITH_MQTT_BRIDGE
// Bridge metadata applied before every begin(); SNMP is attached on a start, not a restart.
void MyMesh::prepareBridgeStart(MQTTBridge* b, bool restart) {
  char device_id[65];
  mesh::Utils::toHex(device_id, self_id.pub_key, PUB_KEY_SIZE);
  MESH_DEBUG_PRINTLN("Setting device ID: %s", device_id);
  b->setDeviceID(device_id);
  b->setFirmwareVersion(getFirmwareVer());
  b->setBoardModel(_cli.getBoard()->getManufacturerName());
  b->setBuildDate(getBuildDate());
  b->setStatsSources(this, _radio, _cli.getBoard(), _ms);
#ifdef WITH_SNMP
  if (!restart && _cli.getObserverPrefs()->snmp_enabled) {
    _snmp_agent.setNodeName(_prefs.node_name);
    _snmp_agent.setFirmwareVersion(getFirmwareVer());
    b->setSNMPAgent(&_snmp_agent);
  }
#else
  (void)restart;
#endif
}

bool MyMesh::flashFromManifest(char* reply) {
  return _cli.getBoard()->otaFromManifest(ota_resolve_base(_ota_update_channel), getFirmwareVer(), false, reply);
}
#endif

void MyMesh::begin(FILESYSTEM *fs) {
  // RXPS timing uses floating point. On ESP32 the global constructor
  // can run before the FPU is available. Set defaults before loading prefs.
  recalcRxPowerSavingFromLevel(_prefs.rx_ps_level, _prefs.sf, _prefs.bw,
                               _prefs.rx_ps_preamble, _prefs.primary_radio_preamble, &_prefs.rx_ps_rx_us,
                               &_prefs.rx_ps_sleep_us);
#if ROOM_REPLAY_CACHE_RTC_SLOW_STORAGE
  recent_room_posts.clear();
#endif
#if ROOM_GAMES_RTC_SLOW_STORAGE
  // Do not adopt a retained match or player hand after a restart.
  new (&room_games) mesh::games::RoomGameServer{};
#endif
  mesh::Mesh::begin();
  _fs = fs;
  // load persisted prefs
  _cli.loadPrefs(_fs);
#if defined(ESP32_PLATFORM)
  _cli.radioProfiles().beginRepeaterFloodPolicy();
#endif
  _cli.beginManagement(*this, _fs);

  acl.load(_fs, self_id);
  acl.protectExplicitPermissions();
  room_access.load(_fs);
  loadRoomHistory();
#if defined(ESP32_PLATFORM)
#if ROOM_GAMES_PSRAM_STORAGE
  // Room games are CPU-owned state. Preserve the radio and network DRAM reserve.
  if (!room_games) {
    void* storage = heap_caps_malloc(sizeof(mesh::games::RoomGameServer), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (storage) room_games = new (storage) mesh::games::RoomGameServer();
  }
#endif
  if (auto* games = roomGameServer()) {
    nvs_handle_t game_settings;
    if (nvs_open("mesh-room", NVS_READONLY, &game_settings) == ESP_OK) {
      uint8_t enabled = 0;
      const esp_err_t result = nvs_get_u8(game_settings, "games", &enabled);
      nvs_close(game_settings);
      games->setEnabled(result == ESP_OK && enabled == 1);
    }
  }
#endif
#ifdef WITH_WEBCONFIG
  // The namespace is created by the first successful "set room.web".
  nvs_handle_t room_settings;
  uint8_t web = 0;
  esp_err_t err = nvs_open("mesh-room", NVS_READONLY, &room_settings);
  if (err == ESP_OK) {
    err = nvs_get_u8(room_settings, "web", &web);
    nvs_close(room_settings);
  }
  room_web_enabled = err == ESP_OK && web == 1;
  if (err != ESP_OK && err != ESP_ERR_NVS_NOT_FOUND) {
    log_e("Cannot read room.web: %s", esp_err_to_name(err));
  }
  getRNG()->random((uint8_t*)&room_web_boot_id, sizeof(room_web_boot_id));
  if (room_web_boot_id == 0) room_web_boot_id = 1;
#endif
  const bool regions_loaded = region_map.load(_fs);
  _cli.onRegionsLoaded(_fs, regions_loaded);
  _clock_sync.begin(_fs);
  if (mesh::loadRoomTopic(_fs, room_topic)) {
    if (room_topic[0] != 0) activateRoomTopic();
  } else {
    MESH_DEBUG_PRINTLN("Room topic unavailable; stored image preserved");
  }
#if MESH_ENABLE_ROOM_FLOOD_RULE_ENGINE
  flood_rules.begin(_fs, &region_map, getRNG(),
      [](const void* context) { return static_cast<const CommonCLI*>(context)->forwardingBatteryPercent(); }, &_cli);
#endif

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
#if defined(ESP32_PLATFORM)
  // MQTT/WebConfig startup below may create tasks that access persisted state.
  mesh::endEsp32BootFileInventory();
#if defined(WITH_MQTT_BRIDGE) || defined(NETWORK_PREFER_ETHERNET)
  NetworkHostname::configureObserver(_prefs.node_name, self_id.pub_key, PUB_KEY_SIZE);
#endif
#if defined(NETWORK_PREFER_ETHERNET)
  beginInfrastructureLan();
#endif
#endif
#ifdef WITH_MQTT_BRIDGE
  if (_prefs.bridge_enabled
#if !defined(NETWORK_PREFER_ETHERNET)
      && !mesh::wireless::control().backgroundBlocked(mesh::wireless::WiFi)
#endif
      ) {
    // Defer construction to avoid static init crashes on ESP32 classic
    MQTTNodeInfo node_info;
    node_info.node_name = _prefs.node_name;
    node_info.freq = &_prefs.freq;
    node_info.bw = &_prefs.bw;
    node_info.sf = &_prefs.sf;
    node_info.cr = &_prefs.cr;
    node_info.repeat_flag = &_prefs.disable_fwd;
    node_info.repeat_when_nonzero = false;
#ifdef WITH_WEBCONFIG
    node_info.canonical_wifi = true;
#endif
    bridge = new MQTTBridge(node_info, _cli.getObserverPrefs(),
                            getRTCClock(), &self_id);
    if (bridge) {
      // Set device public key for MQTT topics
      char device_id[65];
      mesh::LocalIdentity self_id = getSelfId();
      mesh::Utils::toHex(device_id, self_id.pub_key, PUB_KEY_SIZE);
      MESH_DEBUG_PRINTLN("Setting device ID: %s", device_id);
      bridge->setDeviceID(device_id);

      // Set firmware version
      bridge->setFirmwareVersion(getFirmwareVer());

      // Set board model
      bridge->setBoardModel(_cli.getBoard()->getManufacturerName());

      // Set build date
      bridge->setBuildDate(getBuildDate());

      // Set stats sources for automatic stats collection
      bridge->setStatsSources(this, _radio, _cli.getBoard(), _ms);

      configureBridgeFilter(bridge);
      bridge->begin();
#if defined(WITH_ESPNOW_BRIDGE)
      startSharedEspNowBridgeIfReady();
#endif
    }
  }
#endif

#if defined(WITH_MQTT_BRIDGE) && defined(WITH_ESPNOW_BRIDGE)
  if (_prefs.espnow_bridge_enabled) setEspNowBridgeState(true);
#endif

  // Wire fault-alert reporter. begin() is safe regardless of bridge state.
  // Passing `this` as the callbacks lets the reporter resolve a TransportKey
  // scope (alert.region override, falling back to default_scope) so alert
  // floods ride the same scope as adverts/channel messages.
#ifdef WITH_MQTT_BRIDGE
  _alerter.begin(&_prefs, _cli.getObserverPrefs(), this, this);
  _alerter.setBridge(bridge);
#endif

#if defined(WITH_WEBCONFIG) && !defined(WEBCONFIG_NO_AUTO_AP)
#if defined(NETWORK_PREFER_ETHERNET)
  const bool start_webui = WebConfigServer::loadEnabled(false);
#else
  const bool start_webui = WebConfigServer::loadEnabled(false)
      && !mesh::wireless::control().backgroundBlocked(mesh::wireless::WiFi);
#endif
#if defined(WITH_MQTT_BRIDGE) && !defined(NETWORK_PREFER_ETHERNET)
  if (start_webui && !WebConfigServer::hasConfiguredWiFi(_cli.getObserverPrefs())) {
#if defined(WITH_ESPNOW_BRIDGE)
    if (espnow_bridge.isRunning()) espnow_bridge.end();
#endif
    if (bridge && bridge->isRunning()) bridge->end();
  }
#endif
  if (start_webui) {
    char wc_reply[160];
    startWebConfigImpl(false, wc_reply, true);
    mesh::usbConsolePort().printf("%s\r\n", wc_reply);
  }
#endif

#if MESH_ENABLE_TELEMETRY_HISTORY
  uint8_t voltage_channels[mesh::ExternalVoltageHistory::MAX_CHANNELS];
  const uint8_t voltage_channel_count = sensors.getVoltageSensorChannels(
      voltage_channels, mesh::ExternalVoltageHistory::MAX_CHANNELS);
  if (!external_voltage_history.configure(voltage_channels,
                                          voltage_channel_count)) {
    MESH_DEBUG_PRINTLN("I2C voltage history allocation failed");
  } else if (voltage_channel_count != 0) {
    MESH_DEBUG_PRINTLN("I2C voltage history: %u channels, %u bytes",
                       (unsigned)external_voltage_history.channelCount(),
                       (unsigned)external_voltage_history.storageBytes());
  }
#endif
}

bool MyMesh::applySavedRadioParams() {
#if MESH_OTA_GFSK_ENABLED && defined(ENABLE_OTA)
  const bool restoring_gfsk = radio_driver.isOtaGfskActive();
#endif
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
  // Each setter can defer while the radio is busy. Keep recovery pending
  // until the complete saved configuration has been accepted.
#if !defined(USE_LR2021)
  if (radio_driver.supportsRxBoostedGainMode()
#if MESH_OTA_GFSK_ENABLED && defined(ENABLE_OTA)
      && !restoring_gfsk
#endif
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
#if !defined(USE_LR2021) && MESH_OTA_GFSK_ENABLED && defined(ENABLE_OTA)
  if (restoring_gfsk && radio_driver.supportsRxBoostedGainMode()
      && !radio_driver.setRxBoostedGainMode(_prefs.rx_boosted_gain)) return false;
#endif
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

bool MyMesh::sendFloodScoped(const TransportKey& scope, mesh::Packet* pkt,
                             uint32_t delay_millis, uint8_t path_hash_size) {
  if (scope.isNull()) {
    return sendFlood(pkt, delay_millis, path_hash_size);
  } else {
    uint16_t codes[2];
    codes[0] = scope.calcTransportCode(pkt);
    codes[1] = 0;  // REVISIT: set to 'home' Region, for sender/return region?
    return sendFlood(pkt, codes, delay_millis, path_hash_size);
  }
}

bool MyMesh::resolveAlertScope(TransportKey& dest) {
  // Same resolution policy as simple_repeater: alert.region > default_scope.
#ifdef WITH_MQTT_BRIDGE
  const char* alert_region = _cli.getObserverPrefs()->alert_region;
  if (alert_region[0]) {
    auto r = region_map.findByNamePrefix(alert_region);
    if (r && region_map.getTransportKeysFor(*r, &dest, 1) > 0 && !dest.isNull()) {
      return true;
    }
  }
#endif
  if (!default_scope.isNull()) {
    dest = default_scope;
    return true;
  }
  return false;
}

bool MyMesh::sendFloodReply(mesh::Packet* packet, unsigned long delay_millis, uint8_t path_hash_size) {
  TransportKey req_scope;
  bool is_wildcard = recv_pkt_region != NULL && recv_pkt_region->isWildcard();
  bool req_scope_known = recv_pkt_region != NULL && !is_wildcard
                      && region_map.getTransportKeysFor(*recv_pkt_region, &req_scope, 1) > 0;

  switch (mesh::chooseReplyScope(req_scope_known, is_wildcard, !default_scope.isNull())) {
    case mesh::REPLY_SCOPE_REQUEST:
      return sendFloodScoped(req_scope, packet, delay_millis, path_hash_size);   // reply with same scope as request
    case mesh::REPLY_SCOPE_DEFAULT:
      // requester's scope is unknown: DIRECT request (no transport codes), or code matched no Region.
      // un-scoped would be dropped at hop 0 by repeaters running flood.max.unscoped=0
      return sendFloodScoped(default_scope, packet, delay_millis, path_hash_size);
    case mesh::REPLY_SCOPE_NONE:
      return sendFlood(packet, delay_millis, path_hash_size);   // send un-scoped
  }
  return false;
}

void MyMesh::applyTempRadioParams(float freq, float bw, uint8_t sf, uint8_t cr, int timeout_mins, uint16_t preamble) {
  pending_preamble = preamble;
  radio_apply_retry_at = 0;
  radio_apply_failures = 0;
  set_radio_at = futureMillis(2000); // give CLI reply some time to be sent back, before applying temp radio params
  pending_freq = freq;
  pending_bw = bw;
  pending_sf = sf;
  pending_cr = cr;

  revert_radio_at = futureMillis(2000 + timeout_mins * 60 * 1000); // schedule when to revert radio params
}

bool MyMesh::scheduleNormalRadio() {
  // A one-tick deadline cancels a not-yet-applied window or restores an active
  // one as soon as the command reply has drained from the outbound queue.
  set_radio_at = 0;
  revert_radio_at = futureMillis(1);
  saved_radio_apply_pending = true;
  radio_apply_retry_at = 0;
  radio_apply_failures = 0;
  return true;
}

bool MyMesh::formatFileSystem() {
#if defined(WITH_WEBCONFIG) || defined(ETHERNET_ENABLED)
  _local_cli_output.cancel();
#endif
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

void MyMesh::sendSelfAdvertisement(int delay_millis, bool flood) {
  mesh::Packet *pkt = createSelfAdvert();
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

void MyMesh::updateAdvertTimer() {
  if (_prefs.advert_interval > 0) { // schedule local advert timer
    next_local_advert = futureMillis((int)((uint32_t)_prefs.advert_interval * 2 * 60 * 1000));
  } else {
    next_local_advert = 0; // stop the timer
  }
}
bool MyMesh::canSendSecondaryFloodAdvert() const {
  return !_prefs.radio2_flood_advert_disabled && mesh::radio2FloodAdvertEligible(_radio->profiles());
}

void MyMesh::updateFloodAdvertTimer() {
  if (_prefs.flood_advert_interval > 0) { // schedule flood advert timer
    const uint32_t interval = ((uint32_t)_prefs.flood_advert_interval) * 60UL * 60UL * 1000UL;
    next_flood_advert = futureMillis(interval);
    secondary_flood_advert.schedule(millis(), interval, canSendSecondaryFloodAdvert());
  } else {
    next_flood_advert = 0; // stop the timer
    secondary_flood_advert.schedule(millis(), 0, false);
  }
}

void MyMesh::dumpLogFile() {
#if defined(WITH_WEBCONFIG) || defined(ETHERNET_ENABLED)
  if (_command_output) {
    _local_cli_output.startFile(*_command_output,
                                mesh::openFileRead(_fs, PACKET_LOG_FILE));
    return;
  }
#endif
#if MESH_USB_CONSOLE_COOPERATIVE
  if (hasPendingSerialOutput()) {
    mesh::usbConsolePort().printf("Err - USB output busy\r\n");
    return;
  }
  serial_log_dump = mesh::openFileRead(_fs, PACKET_LOG_FILE);
  serial_log_active = static_cast<bool>(serial_log_dump);
  serial_log_remaining = serial_log_active ? serial_log_dump.size() : 0;
  serial_log_pending_size = 0;
  serial_log_eof_pending = true;
  serial_log_skip_line = false;
#else
  File f = mesh::openFileRead(_fs, PACKET_LOG_FILE);
  if (f) {
    while (f.available()) {
      int c = f.read();
      if (c < 0) break;
      mesh::usbConsolePort().print((char)c);
    }
    f.close();
  }
#endif
}

void MyMesh::printAclSerial() {
#if MESH_USB_CONSOLE_COOPERATIVE
  if (hasPendingSerialOutput()) {
    mesh::usbConsolePort().printf("Err - USB output busy\r\n");
    return;
  }
  // Reuse the bounded file-output buffer. Command admission prevents overlapping
  // USB jobs, and session reset cancels the retained row before a new host reads.
  serial_acl_next = 0;
  serial_acl_count = acl.getNumClients();
  serial_acl_header = true;
  serial_log_pending_size = 0;
#else
  mesh::usbConsolePort().printf("ACL:\r\n");
  for (int i = 0; i < acl.getNumClients(); i++) {
    auto c = acl.getClientByIdx(i);
    if (c->permissions == 0) continue;
    char public_key[PUB_KEY_SIZE * 2 + 1];
    mesh::Utils::toHex(public_key, c->id.pub_key, PUB_KEY_SIZE);
    mesh::usbConsolePort().printf("%02X %s\n", c->permissions, public_key);
  }
#endif
}

#if MESH_USB_CONSOLE_COOPERATIVE
bool MyMesh::hasPendingSerialOutput() const {
  return serial_log_active || serial_log_eof_pending || serial_acl_next >= 0;
}

void MyMesh::cancelPendingSerialOutput() {
  if (serial_log_active) serial_log_dump.close();
  serial_log_active = false;
  serial_log_eof_pending = false;
  serial_log_skip_line = false;
  serial_log_remaining = 0;
  serial_log_pending_size = 0;
  serial_acl_next = -1;
  serial_acl_count = 0;
  serial_acl_header = false;
}

void MyMesh::servicePendingSerialOutput() {
  Stream& console = mesh::usbConsolePort();
  const auto write_pending = [&]() {
    const int available = console.availableForWrite();
    if (available <= 0 || serial_log_pending_size == 0) return;
    // Retain a larger stored line across low-memory 256/512-byte HWCDC rings.
    const size_t attempt = serial_log_pending_size < static_cast<size_t>(available)
        ? serial_log_pending_size : static_cast<size_t>(available);
    size_t written = console.write(
        reinterpret_cast<const uint8_t*>(serial_log_pending), attempt);
    if (written > attempt) written = attempt;
    serial_log_pending_size -= written;
    if (written > 0 && serial_log_pending_size > 0) {
      memmove(serial_log_pending, serial_log_pending + written, serial_log_pending_size);
    }
  };
  if (serial_acl_next >= 0) {
    if (serial_log_pending_size == 0) {
      if (serial_acl_header) {
        static const char header[] = "ACL:\r\n";
        memcpy(serial_log_pending, header, sizeof(header) - 1);
        serial_log_pending_size = sizeof(header) - 1;
        serial_acl_header = false;
      } else {
        // At most one row per pass; deleted entries can be skipped without
        // allocating a table-sized response or waiting for USB FIFO space.
        while (serial_acl_next < serial_acl_count
            && serial_acl_next < acl.getNumClients()) {
          auto* client = acl.getClientByIdx(serial_acl_next++);
          if (!client->permissions) continue;
          char key[PUB_KEY_SIZE * 2 + 1];
          mesh::Utils::toHex(key, client->id.pub_key, PUB_KEY_SIZE);
          serial_log_pending_size = snprintf(serial_log_pending,
              sizeof(serial_log_pending), "%02X %s\n", client->permissions, key);
          break;
        }
        if (serial_log_pending_size == 0) {
          serial_acl_next = -1;
          return;
        }
      }
    }
    write_pending();
    return;
  }
  if (!serial_log_active) {
    // CommonCLI's synchronous EOF is suppressed until the queued dump ends.
    static const char eof[] = "  ->    EOF\r\n";
    if (serial_log_eof_pending) {
      if (serial_log_pending_size == 0) {
        memcpy(serial_log_pending, eof, sizeof(eof) - 1);
        serial_log_pending_size = sizeof(eof) - 1;
      }
      write_pending();
      if (serial_log_pending_size == 0) serial_log_eof_pending = false;
    }
    return;
  }

  // Read at most one bounded record per mesh pass. Snapshotting the original
  // file size prevents a busy radio's newly appended log from extending this
  // command forever. A retained suffix survives temporary USB backpressure.
  if (serial_log_skip_line) {
    // Do not split a malformed overlong stored line around live packet logs.
    // Skip it in bounded passes and substitute one explicit complete record.
    size_t budget = sizeof(serial_log_pending);
    while (budget-- > 0 && serial_log_remaining > 0) {
      const int value = serial_log_dump.read();
      if (value < 0) {
        serial_log_remaining = 0;
        break;
      }
      --serial_log_remaining;
      if (value == '\n') {
        serial_log_skip_line = false;
        break;
      }
    }
    if (serial_log_remaining == 0) serial_log_skip_line = false;
    if (serial_log_skip_line) return;
    static const char omitted[] = "[USB log line omitted: exceeds 640 bytes]\r\n";
    memcpy(serial_log_pending, omitted, sizeof(omitted) - 1);
    serial_log_pending_size = sizeof(omitted) - 1;
  } else if (serial_log_pending_size == 0) {
    while (serial_log_remaining > 0
        && serial_log_pending_size < sizeof(serial_log_pending)) {
      const int value = serial_log_dump.read();
      if (value < 0) {
        serial_log_remaining = 0;
        break;
      }
      --serial_log_remaining;
      serial_log_pending[serial_log_pending_size++] = static_cast<char>(value);
      if (value == '\n') break;
    }
    if (serial_log_pending_size == sizeof(serial_log_pending)
        && serial_log_pending[serial_log_pending_size - 1] != '\n') {
      serial_log_pending_size = 0;
      serial_log_skip_line = true;
      return;
    }
    if (serial_log_remaining == 0 && serial_log_pending_size > 0
        && serial_log_pending[serial_log_pending_size - 1] != '\n') {
      serial_log_pending[serial_log_pending_size++] = '\n';
    }
  }
  write_pending();
  if (serial_log_remaining == 0 && serial_log_pending_size == 0) {
    serial_log_dump.close();
    serial_log_active = false;
  }
}
#endif


bool MyMesh::setTxPower(int8_t power_dbm) {
  return radio_driver.setTxPower(power_dbm);
}

mesh::RadioParamApplyResult MyMesh::trySetTxPower(int8_t power_dbm) {
  return radio_driver.trySetTxPower(power_dbm);
}

#if defined(MESH_HIL_TX_FREQ_MHZ)
bool MyMesh::isTxPowerApplied(int8_t power_dbm) const {
  return radio_driver.isTxPowerApplied(power_dbm);
}
#endif

bool MyMesh::setRxPowerSaving(bool enable, uint32_t rx_us, uint32_t sleep_us) {
  return radio_driver.setRxPowerSaving(enable, rx_us, sleep_us);
}

bool MyMesh::supportsRxPowerSaving() const {
  return radio_driver.supportsRxPowerSaving();
}

mesh::RadioParamApplyResult MyMesh::trySetRxPowerSaving(bool enable, uint32_t rx_us, uint32_t sleep_us) {
  return radio_driver.trySetRxPowerSaving(enable, rx_us, sleep_us);
}

bool MyMesh::supportsRxPowerSavingRfRxDisable() const {
  return radio_driver.supportsRxPowerSavingRfRxDisable();
}

mesh::RadioParamApplyResult MyMesh::trySetRxPowerSavingRfRxDisabled(bool disabled) {
  return radio_driver.trySetRxPowerSavingRfRxDisabled(disabled);
}

bool MyMesh::isRxPowerSavingRfRxDisabled() const {
  return radio_driver.isRxPowerSavingRfRxDisabled();
}
void MyMesh::getRxPsWatchdogCounts(uint32_t* soft, uint32_t* hard) {
  *soft = radio_driver.getRxPsWatchdogSoftCount();
  *hard = radio_driver.getRxPsWatchdogHardCount();
}

bool MyMesh::setRxBoostedGain(bool enable) {
  return radio_driver.setRxBoostedGainMode(enable);
}

bool MyMesh::supportsRxBoostedGain() const {
  return radio_driver.supportsRxBoostedGainMode();
}

mesh::RadioParamApplyResult MyMesh::trySetRxBoostedGain(bool enable) {
  return radio_driver.trySetRxBoostedGainMode(enable);
}

#if defined(USE_LR2021)
mesh::RadioParamApplyResult MyMesh::tryConfigSideDetectors(const uint8_t sideDetSFs[], uint8_t num, float bw) {
  return radio_driver.tryConfigSideDetectors(sideDetSFs, num, bw);
}
#endif

bool MyMesh::saveIdentity(const mesh::LocalIdentity &new_id) {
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

void MyMesh::startRegionsLoad() {
  temp_map.resetFrom(region_map);   // rebuild regions in a temp instance
  memset(load_stack, 0, sizeof(load_stack));
  load_stack[0] = &temp_map.getWildcard();
  region_load_active = true;
}

#if MESH_ENABLE_FLEET_CONTROL
bool MyMesh::getFleetLocation(int32_t& latitude_e6, int32_t& longitude_e6) const {
  return mesh::readFleetLocation(_prefs, sensors, latitude_e6, longitude_e6);
}
#endif

bool MyMesh::saveRegions() {
  return region_map.save(_fs);
}

void MyMesh::onDefaultRegionChanged(const RegionEntry* r) {
  if (r) {
    region_map.getTransportKeysFor(*r, &default_scope, 1);
  } else {
    memset(default_scope.key, 0, sizeof(default_scope.key));
  }
}

void MyMesh::clearStats() {
  radio_driver.resetStats();
  resetStats();
  ((SimpleMeshTables *)getTables())->resetStats();
}

#ifdef WITH_WEBCONFIG
void MyMesh::getNodeSnapshot(WebConfigServer::NodeSnapshot& s) {
  memset(&s, 0, sizeof(s));
#if defined(HELTEC_V4_R8_TFT) && defined(HELTEC_TFT_RUNTIME_ROTATION) \
    && HELTEC_TFT_RUNTIME_ROTATION == 1
  s.display_rotation_supported = true;
  s.display_rotation_degrees = mesh::ui::displayRotationDegrees();
#endif
  StrHelper::strncpy(s.name, _prefs.node_name, sizeof(s.name));
  StrHelper::strncpy(s.admin_password, _prefs.password, sizeof(s.admin_password));
  s.lat = _prefs.node_lat;
  s.lon = _prefs.node_lon;
  s.freq = _prefs.freq;
  s.bw = _prefs.bw;
  s.sf = _prefs.sf;
  s.cr = _prefs.cr;
  s.tx_power = _prefs.tx_power_dbm;
  s.airtime_factor = _prefs.airtime_factor;
  s.rx_delay = _prefs.rx_delay_base;
  s.tx_delay = _prefs.tx_delay_factor;
  s.cad = _prefs.cad_enabled;
  s.rx_gain = _prefs.rx_boosted_gain;
  s.fem_rx_gain = board.isLoRaFemLnaEnabled();
  s.rx_ps_enabled = _prefs.rx_powersaving_enabled;
  s.rx_ps_level = _prefs.rx_ps_level;
  s.rx_ps_preamble = _prefs.rx_ps_preamble;
  s.rx_ps_rx_us = _prefs.rx_ps_rx_us;
  s.rx_ps_sleep_us = _prefs.rx_ps_sleep_us;
  s.power_saving = _prefs.powersaving_enabled;
#if defined(ESP32_PLATFORM)
  s.cpu_freq_mhz = mesh::esp32::cpuclock::effectiveSelection(
      board, _prefs.cpu_freq_mhz, _prefs.powersaving_enabled);
  s.cpu_actual_mhz = board.getCpuFrequencyMHz();
  s.cpu_supported_mask = mesh::esp32::cpuclock::supportedMask(board);
#endif
  s.mqtt_enabled = _prefs.bridge_enabled != 0;
  s.repeat = !_prefs.disable_fwd;
  s.advert_interval = _prefs.advert_interval * 2;
  s.flood_advert_interval = _prefs.flood_advert_interval;
  s.flood_max = _prefs.flood_max;
  s.flood_max_advert = _prefs.flood_max_advert;
  s.flood_max_unscoped = _prefs.flood_max_unscoped;
  s.loop_detect = _prefs.loop_detect;
  s.capabilities = WebConfigServer::CAP_LOCATION | WebConfigServer::CAP_AIRTIME
      | WebConfigServer::CAP_DELAYS | WebConfigServer::CAP_CAD
      | WebConfigServer::CAP_RX_GAIN | WebConfigServer::CAP_REPEAT
      | WebConfigServer::CAP_ADVERT | WebConfigServer::CAP_FLOOD
      | WebConfigServer::CAP_LOOP | WebConfigServer::CAP_WIFI_POWER_SAVE
      | WebConfigServer::CAP_POWER_SAVING;
#if defined(MESH_PRIMARY_ESPNOW) && MESH_PRIMARY_ESPNOW
  s.capabilities |= WebConfigServer::CAP_ESPNOW_CHANNEL;
#endif
  if (board.canControlLoRaFemLna()) {
    s.capabilities |= WebConfigServer::CAP_FEM_RX_GAIN;
  }
  if (radio_driver.supportsRxPowerSaving()) {
    s.capabilities |= WebConfigServer::CAP_RX_POWER_SAVING;
  }
}

void MyMesh::suspendUnconfiguredSetupBridges() {
#if defined(MESHCORE_EXPANDED_PARTITION_PROFILE)
#ifdef WITH_MQTT_BRIDGE
  if (WebConfigServer::hasConfiguredWiFi(_cli.getObserverPrefs())) return;
#else
  char ssid[33] = {};
  WebConfigServer::loadStandaloneWiFi(ssid, sizeof(ssid), nullptr, 0);
  if (ssid[0]) return;
#endif
  _unconfigured_setup_espnow_suspended = true;
#ifdef WITH_ESPNOW_BRIDGE
  if (espnow_bridge.isRunning()) espnow_bridge.end();
#endif
#ifdef WITH_MQTT_BRIDGE
  if (bridge && bridge->isRunning()) bridge->end();
#endif
#endif
}

bool MyMesh::startWebConfig(bool force_ap, char* reply, SetupWiFiAccess access) {
  return startWebConfigImpl(force_ap, reply, false, access);
}

bool MyMesh::startWebConfigImpl(bool force_ap, char* reply, bool automatic_setup, SetupWiFiAccess access) {
  if (_cli.getBoard()->isOTAUpdateRunning()) {
    strcpy(reply, "Err: OTA server is running - 'stop ota' first");
    return true;
  }
  if (_webconfig && _webconfig->isRunning() && access == SetupWiFiAccess::Configured) {
    if (!automatic_setup && !_webconfig->isStopping()) {
      _webconfig->requestNetworkAccess();
    }
    getWebUIStatus(reply);
    return true;
  }
  if (
#if defined(NETWORK_PREFER_ETHERNET)
      force_ap &&
#endif
      mesh::wireless::control().backgroundBlocked(mesh::wireless::WiFi)) {
    strcpy(reply, "Error: WiFi disabled; use set wifi on or set 2.4ghz on");
    return true;
  }
#ifdef WITH_MQTT_BRIDGE
  if ((isMqttBridgeRunning() || isMqttBridgeStopping()) && (force_ap
#if defined(MESHCORE_EXPANDED_PARTITION_PROFILE) && !defined(NETWORK_PREFER_ETHERNET)
      || !WebConfigServer::hasConfiguredWiFi(_cli.getObserverPrefs())
#endif
     )) {
    strcpy(reply, isMqttBridgeStopping() ? "Err: MQTT bridge is stopping - retry shortly"
        : "Err: MQTT bridge is running - 'set bridge off' first");
    return true;
  }
#endif
  if (!_webconfig) {
    void* mqtt_prefs = nullptr;
    bool owns_wifi = true;
#ifdef WITH_MQTT_BRIDGE
    mqtt_prefs = _cli.getObserverPrefs();
    owns_wifi = !bridge || (!bridge->isRunning() && !bridge->isStopping());
#endif
    _webconfig = new WebConfigServer(this, mqtt_prefs, owns_wifi,
                                     self_id.pub_key, getFirmwareVer(), getBuildDate(), getRole(),
                                     _cli.getBoard()->getManufacturerName(), true);
    if (!_webconfig) {
      strcpy(reply, "Err: not enough memory for webconfig");
      return true;
    }
  }

  if (!automatic_setup) _webconfig->requestNetworkAccess();
  const bool setup_was_suspended = _unconfigured_setup_espnow_suspended;
#ifdef WITH_ESPNOW_BRIDGE
  const bool espnow_was_running = isEspNowBridgeRunning();
#endif
  // Only automatic first-boot setup parks the saved default bridges. A manual
  // WiFi start (including master-radio restoration) must retain explicit ESP-NOW.
#if !defined(NETWORK_PREFER_ETHERNET)
  if (automatic_setup) suspendUnconfiguredSetupBridges();
#endif

#ifdef WITH_MQTT_BRIDGE
  _webconfig->updateWiFiOwnership(!bridge
      || (!bridge->isRunning() && !bridge->isStopping()));
#endif

  const bool started = _webconfig->requestStart(force_ap, reply, access);
  if (!started) {
    _unconfigured_setup_espnow_suspended = setup_was_suspended;
    bool restored = true;
#ifdef WITH_ESPNOW_BRIDGE
    if (espnow_was_running && !isEspNowBridgeRunning()) {
      restored = setEspNowBridgeState(true) && restored;
    }
#endif
    _unconfigured_setup_espnow_suspended = setup_was_suspended;
    if (!restored) {
      const size_t used = strlen(reply);
      snprintf(reply + used, 160 - used, "; bridge resume failed");
    }
  }
  return true;
}

bool MyMesh::setWebUIEnabled(bool enabled, char* reply) {
  if (!WebConfigServer::saveEnabled(enabled)) {
    strcpy(reply, "Error: failed to save webui setting");
    return true;
  }
  if (enabled) {
#if !defined(NETWORK_PREFER_ETHERNET)
    if (mesh::wireless::control().backgroundBlocked(mesh::wireless::WiFi)
        || mesh::wireless::control().pendingDisable(mesh::wireless::WiFi)) {
      strcpy(reply, "OK - webui on saved; WiFi is off");
      return true;
    }
#endif
    if (_webconfig && _webconfig->isRunning()) {
      strcpy(reply, "OK - webui on (already active)");
    } else {
      startWebConfig(false, reply);
      if (strncmp(reply, "WebConfig", 9) == 0) {
        char tmp[160];
        StrHelper::strncpy(tmp, reply, sizeof(tmp));
        snprintf(reply, 160, "OK - webui on; %s", tmp);
      }
    }
  } else {
    if (_webconfig) _webconfig->requestStop();
    strcpy(reply, "OK - webui off");
  }
  return true;
}

bool MyMesh::getWebUIStatus(char* reply) const {
  return WebConfigServer::formatWebUIStatus(reply, 160,
      WebConfigServer::loadEnabled(false), _webconfig);
}

bool MyMesh::getWiFiSSID(char* reply) const {
  return WebConfigServer::formatWiFiSSID(reply, 160, canonicalWiFiLegacyPrefs());
}

bool MyMesh::getWiFiStatus(char* reply) const {
  return WebConfigServer::formatWiFiStatus(reply, 160, nullptr, canonicalWiFiLegacyPrefs(),
                                          _webconfig);
}

bool MyMesh::getWiFiPowerSave(char* reply) const {
  return WebConfigServer::formatWiFiPowerSave(reply, 160, canonicalWiFiLegacyPrefs());
}

bool MyMesh::getWiFiCLI(char* reply) const {
  return WebConfigServer::formatWiFiCliStatus(reply, 160);
}

bool MyMesh::setWiFiSSID(const char* value, char* reply) {
  if (WebConfigServer::setStandaloneWiFiSSID(value, reply, 160, canonicalWiFiLegacyPrefs())) {
    if (_webconfig) {
      _webconfig->reloadStandaloneWiFi();
      _webconfig->requestRestart();
    }
#ifdef WITH_MQTT_BRIDGE
    if (_prefs.bridge_enabled && bridge
        && !_cli.getBoard()->isOTAUpdateRunning()) bridge->requestRestart();
#endif
    strcpy(reply, "OK - WiFi SSID saved; reconnect scheduled");
  }
  return true;
}

bool MyMesh::setWiFiPassword(const char* value, char* reply) {
  if (WebConfigServer::setStandaloneWiFiPassword(value, reply, 160, canonicalWiFiLegacyPrefs())) {
    if (_webconfig) {
      _webconfig->reloadStandaloneWiFi();
      _webconfig->requestRestart();
    }
#ifdef WITH_MQTT_BRIDGE
    if (_prefs.bridge_enabled && bridge
        && !_cli.getBoard()->isOTAUpdateRunning()) bridge->requestRestart();
#endif
    strcpy(reply, "OK - WiFi password saved; reconnect scheduled");
  }
  return true;
}

bool MyMesh::setWiFiPowerSave(const char* value, char* reply) {
  if (WebConfigServer::setStandaloneWiFiPowerSave(value, reply, 160, canonicalWiFiLegacyPrefs())
      && _webconfig) {
    _webconfig->reloadStandaloneWiFi();
  }
  return true;
}

bool MyMesh::setWiFiCLI(const char* value, char* reply) {
  WebConfigServer::setWiFiCliEnabled(value, reply, 160);
  return true;
}

#ifdef WITH_MQTT_BRIDGE
void MyMesh::maybeAutostartWebConfig() {
  const MQTTPrefs* obs = _cli.getObserverPrefs();
  if (!obs || !obs->webconfig_autostart || !WebConfigAutostartPolicy::boardSupported()
      || _wc_operator_stopped || _webconfig || _cli.getBoard()->isOTAUpdateRunning()
      || WebConfigServer::isRebootPending()) return;
  WebConfigAutostartPolicy::Input in = {};
  in.enabled = true;
  in.setup_complete = mqttNetworkSetupComplete(obs);
  in.link_connected = mesh::lan::available();
  in.retry_armed = _wc_autostart_retry;
  in.last_attempt = _wc_autostart_last_attempt;
  const uint32_t now = millis();
  if (!WebConfigAutostartPolicy::shouldStart(in, now)) return;
  _wc_autostart_last_attempt = now;
  _wc_autostart_retry = true;
  // Autostart only on an existing link. Never fall back to opening a setup AP.
  _webconfig = new WebConfigServer(this, _cli.getObserverPrefs(), false,
      self_id.pub_key, getFirmwareVer(), getBuildDate(), getRole(),
      _cli.getBoard()->getManufacturerName(), true);
  char reply[160];
  if (_webconfig && _webconfig->startLanMode(reply)) _wc_autostart_retry = false;
}
#endif

bool MyMesh::stopWebConfig(char* reply) {
#ifdef WITH_MQTT_BRIDGE
  _wc_operator_stopped = true;
#endif
  if (!_webconfig || (!_webconfig->isRunning() && !_webconfig->isStopping()
                      && !_webconfig->isStartPending())) {
    strcpy(reply, "Err: webconfig not running");
    return true;
  }
  _webconfig->requestStop();
  strcpy(reply, "OK - webconfig stopping");
  return true;
}

void MyMesh::onConfigBatchEnd() {
  _wc_batch_active = false;
#ifdef WITH_MQTT_BRIDGE
  if (_wc_restart_pending) {
    _wc_restart_pending = false;
    _wc_slot_restart_mask = 0;
    if (_prefs.bridge_enabled) restartMqttBridge();
    return;
  }
  const uint8_t mask = _wc_slot_restart_mask;
  _wc_slot_restart_mask = 0;
  for (int i = 0; i < RUNTIME_MQTT_SLOTS; i++) {
    if (mask & (1U << i)) restartBridgeSlot(i);
  }
#else
  _wc_restart_pending = false;
  _wc_slot_restart_mask = 0;
#endif
}

void MyMesh::buildStatsJson(char* buf, size_t buf_size) {
  char ip[20] = "";
  int wifi_rssi = 0;
#if defined(NETWORK_PREFER_ETHERNET)
  if (wiredLanReady()) {
    strlcpy(ip, activeNetworkLink().localIP().toString().c_str(), sizeof(ip));
  } else
#endif
  if (WiFi.status() == WL_CONNECTED) {
    strncpy(ip, WiFi.localIP().toString().c_str(), sizeof(ip) - 1);
    wifi_rssi = WiFi.RSSI();
  } else if (_webconfig && _webconfig->mode() == WebConfigServer::MODE_SETUP) {
    strncpy(ip, WiFi.softAPIP().toString().c_str(), sizeof(ip) - 1);
  }
  char snr_text[16];
  StrHelper::ftoaFixed(snr_text, sizeof(snr_text), radio_driver.getLastSNR(), 1);
  int pos = snprintf(buf, buf_size,
      "{\"uptime_s\":%lu,\"batt_mv\":%u,"
      "\"heap_free\":%lu,\"heap_min\":%lu,\"heap_max_alloc\":%lu,"
      "\"noise\":%d,\"rssi\":%d,\"snr\":%s,"
      "\"airtime_s\":%lu,\"rx_airtime_s\":%lu,"
      "\"recv\":%lu,\"sent\":%lu,\"rx_err\":%lu,"
      "\"sent_flood\":%lu,\"sent_direct\":%lu,\"recv_flood\":%lu,\"recv_direct\":%lu,"
      "\"tx_queue\":%d,\"wifi_rssi\":%d,\"ip\":\"%s\",\"mqtt_queue\":%d,\"slots\":[",
      (unsigned long)(uptime_millis / 1000), (unsigned)board.getBattMilliVolts(),
      (unsigned long)ESP.getFreeHeap(), (unsigned long)ESP.getMinFreeHeap(),
      (unsigned long)ESP.getMaxAllocHeap(),
      (int)_radio->getNoiseFloor(), (int)radio_driver.getLastRSSI(),
      snr_text,
      (unsigned long)(getTotalAirTime() / 1000), (unsigned long)(getReceiveAirTime() / 1000),
      (unsigned long)radio_driver.getPacketsRecv(), (unsigned long)radio_driver.getPacketsSent(),
      (unsigned long)radio_driver.getPacketsRecvErrors(),
      (unsigned long)getNumSentFlood(), (unsigned long)getNumSentDirect(),
      (unsigned long)getNumRecvFlood(), (unsigned long)getNumRecvDirect(),
      (int)_mgr->getOutboundCount(0xFFFFFFFF), wifi_rssi, ip,
#ifdef WITH_MQTT_BRIDGE
      bridge ? bridge->getQueueSize() : 0);
#else
      0);
#endif
  if (pos < 0 || pos >= static_cast<int>(buf_size) - 3) return;

  bool first = true;
#ifdef WITH_MQTT_BRIDGE
  for (int i = 0; i < RUNTIME_MQTT_SLOTS; i++) {
    MQTTBridge::SlotStatusSnapshot status;
    if (!MQTTBridge::getSlotStatusSnapshot(i, &status)) continue;
    int written;
    if (status.has_publish_counts) {
      written = snprintf(buf + pos, buf_size - pos,
          "%s{\"n\":%d,\"name\":\"%s\",\"state\":\"%s\",\"ok\":%lu,\"err\":%lu}",
          first ? "" : ",", i + 1, status.name, status.state,
          status.publish_ok, status.publish_err);
    } else {
      written = snprintf(buf + pos, buf_size - pos,
          "%s{\"n\":%d,\"name\":\"%s\",\"state\":\"%s\"}",
          first ? "" : ",", i + 1, status.name, status.state);
    }
    if (written < 0 || written >= static_cast<int>(buf_size - pos)) break;
    pos += written;
    first = false;
  }
#else
  (void)first;
#endif
  snprintf(buf + pos, buf_size - pos, "]}");
}
#endif

void MyMesh::formatNeighborsReply(char *reply) {
#if defined(WITH_MQTT_NEIGHBORS)
  char *dp = reply;

  // create copy of neighbours list, skipping empty entries so we can sort it separately from main list
  int16_t neighbours_count = 0;
  NeighbourInfo* sorted_neighbours[MAX_NEIGHBOURS];
  for (int i = 0; i < MAX_NEIGHBOURS; i++) {
    auto neighbour = &neighbours[i];
    if (neighbour->heard_timestamp > 0) {
      sorted_neighbours[neighbours_count] = neighbour;
      neighbours_count++;
    }
  }

  // sort neighbours newest to oldest
  std::sort(sorted_neighbours, sorted_neighbours + neighbours_count, [](const NeighbourInfo* a, const NeighbourInfo* b) {
    return a->heard_timestamp > b->heard_timestamp; // desc
  });

  for (int i = 0; i < neighbours_count && dp - reply < 134; i++) {
    NeighbourInfo *neighbour = sorted_neighbours[i];

    // add new line if not first item
    if (i > 0) *dp++ = '\n';

    char hex[10];
    // get 4 bytes of neighbour id as hex
    mesh::Utils::toHex(hex, neighbour->id.pub_key, 4);

    // add next neighbour
    uint32_t secs_ago = getRTCClock()->getCurrentTime() - neighbour->heard_timestamp;
    sprintf(dp, "%s:%d:%d", hex, secs_ago, neighbour->snr);
    while (*dp)
      dp++; // find end of string
  }
  if (dp == reply) { // no neighbours, need empty response
    strcpy(dp, "-none-");
    dp += 6;
  }
  *dp = 0; // null terminator
#else
  strcpy(reply, "not supported");
#endif
}

void MyMesh::removeNeighbor(const uint8_t *pubkey, int key_len) {
#if defined(WITH_MQTT_NEIGHBORS)
  if (key_len < 0 || key_len > PUB_KEY_SIZE || (key_len > 0 && pubkey == NULL)) return;
  for (int i = 0; i < MAX_NEIGHBOURS; i++) {
    NeighbourInfo *neighbour = &neighbours[i];
    if (key_len == 0 || memcmp(neighbour->id.pub_key, pubkey, key_len) == 0) {
      neighbours[i] = NeighbourInfo(); // clear neighbour entry
    }
  }
#else
  (void)pubkey; (void)key_len;
#endif
}

void MyMesh::formatStatsReply(char *reply) {
  StatsFormatHelper::formatCoreStats(reply, board, *_ms, _err_flags, _mgr);
}

void MyMesh::formatRadioStatsReply(char *reply) {
  StatsFormatHelper::formatRadioStats(reply, _radio, radio_driver, getTotalAirTime(), getReceiveAirTime());
}

void MyMesh::formatRadioDiagReply(char *reply) {
  StatsFormatHelper::formatRadioDiag(reply, _radio, radio_driver, *_ms, _err_flags, hasOutbound());
}

void MyMesh::formatPacketStatsReply(char *reply) {
  StatsFormatHelper::formatPacketStats(reply, radio_driver, getNumSentFlood(), getNumSentDirect(), 
                                       getNumRecvFlood(), getNumRecvDirect());
}

#if defined(ESP32_PLATFORM) || defined(USER_GPIO_CONTROL)
void MyMesh::onUserGpioTimerCompleted(uint8_t pin, uint8_t state,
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
    sendFlood(packet, SERVER_RESPONSE_DELAY, path_hash_size);
  } else {
    sendDirect(packet, client->out_path, client->out_path_len,
               SERVER_RESPONSE_DELAY);
  }
}
#endif

#if MESH_ENABLE_TELEMETRY_HISTORY
bool MyMesh::handleTelemetryHistoryCommand(const char* command, char* reply,
                                          size_t reply_capacity, bool include_prompt) {
  if (mesh::telemetry_daily_cli::handle(command, telemetry_history, reply, reply_capacity,
          include_prompt, true)) return true;
  const char* noise_commands[] = {"get telemetry.noise", "get telemetry.noise2"};
  for (uint8_t profile = 0; profile < 2; ++profile) {
    const size_t length = strlen(noise_commands[profile]);
    if (strncmp(command, noise_commands[profile], length) == 0
        && (command[length] == 0 || command[length] == ' ')) {
      noise_floor_history.formatPageReply(profile, command + length, reply,
                                          reply_capacity, include_prompt);
      return true;
    }
  }
  static const char temperature_command[] = "get telemetry.temp";
  static const char battery_command[] = "get telemetry.volt";
  static const char external_voltage_command[] =
      "get telemetry.volt.i2c";
#if MESH_ENABLE_TELEMETRY_GPS_HISTORY
  static const char gps_command[] = "get telemetry.gps";
#endif

  if (strncmp(command, external_voltage_command,
              sizeof(external_voltage_command) - 1U) == 0
      && (command[sizeof(external_voltage_command) - 1U] == 0
          || command[sizeof(external_voltage_command) - 1U] == ' ')) {
    external_voltage_history.formatPageReply(
        command + sizeof(external_voltage_command) - 1U, reply, reply_capacity);
    return true;
  }

  const char* args = NULL;
  mesh::TelemetryHistory::Series series =
      mesh::TelemetryHistory::SERIES_TEMPERATURE;
  if (strncmp(command, temperature_command,
              sizeof(temperature_command) - 1U) == 0
      && (command[sizeof(temperature_command) - 1U] == 0
          || command[sizeof(temperature_command) - 1U] == ' ')) {
    args = command + sizeof(temperature_command) - 1U;
  } else if (strncmp(command, battery_command,
                     sizeof(battery_command) - 1U) == 0
      && (command[sizeof(battery_command) - 1U] == 0
          || command[sizeof(battery_command) - 1U] == ' ')) {
    series = mesh::TelemetryHistory::SERIES_VOLTAGE;
    args = command + sizeof(battery_command) - 1U;
#if MESH_ENABLE_TELEMETRY_GPS_HISTORY
  } else if (strncmp(command, gps_command, sizeof(gps_command) - 1U) == 0
      && (command[sizeof(gps_command) - 1U] == 0
          || command[sizeof(gps_command) - 1U] == ' ')) {
    series = mesh::TelemetryHistory::SERIES_GPS;
    args = command + sizeof(gps_command) - 1U;
#endif
  }

  if (args == NULL) return false;
  telemetry_history.formatPageReply(series, args, reply, reply_capacity);
  return true;
}

void MyMesh::sampleNoiseFloorHistory() {
  noise_floor_sampler.poll(*_radio, noise_floor_history,
                          getRTCClock()->getCurrentTime(), millis());
}

void MyMesh::sampleTelemetryHistory(bool emergency_only) {
  const uint32_t now = getRTCClock()->getCurrentTime();
  // Leave the external I2C sensors alone during a low-battery wake.
  if (!emergency_only) external_voltage_history.sample(now, sensors, _prefs.voltage_history_intervals);
  if (!telemetry_history.sampleDue(now)) return;

  int32_t latitude_e7 = 0;
  int32_t longitude_e7 = 0;
  bool gps_valid = false;
#if ENV_INCLUDE_GPS == 1
  LocationProvider* location = emergency_only ? NULL : sensors.getLocationProvider();
  if (location != NULL && location->isEnabled() && location->isValid()) {
    const long latitude_e6 = location->getLatitude();
    const long longitude_e6 = location->getLongitude();
    if (latitude_e6 >= -90000000L && latitude_e6 <= 90000000L
        && longitude_e6 >= -180000000L
        && longitude_e6 <= 180000000L) {
      latitude_e7 = (int32_t)((int64_t)latitude_e6 * 10);
      longitude_e7 = (int32_t)((int64_t)longitude_e6 * 10);
      gps_valid = latitude_e7 != 0 || longitude_e7 != 0;
    }
  }
#endif

  const float measured_temperature = _cli.getBoard()->getMCUTemperature();
  const bool temperature_valid = isfinite(measured_temperature);
  int16_t temperature_c = 0;
  if (temperature_valid) {
    if (measured_temperature < -32768.0f) temperature_c = INT16_MIN;
    else if (measured_temperature > 32767.0f) temperature_c = INT16_MAX;
    else temperature_c = (int16_t)lroundf(measured_temperature);
  }

  telemetry_history.record(now, temperature_c, temperature_valid,
                           _cli.getBoard()->getBattMilliVolts(),
                           latitude_e7, longitude_e7, gps_valid);
}
#endif


void MyMesh::handleCommand(uint32_t sender_timestamp, char *command, char *reply,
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
    if (StrHelper::isBlank(command)) {  // empty/blank line, signal to terminate 'load' operation
      region_load_active = false;
      // resetFrom() preserves the selected IDs. Reject a replacement that
      // omitted either selected region instead of leaving a dangling ID.
      bool missing_default = region_map.getDefaultRegion() != NULL
          && temp_map.getDefaultRegion() == NULL;
      bool missing_home = region_map.getHomeRegion() != NULL
          && temp_map.getHomeRegion() == NULL;
      if (!missing_default && !missing_home) {
        region_map = temp_map;
        sprintf(reply, "OK - loaded %d regions", region_map.getCount());
      } else {
        strcpy(reply, "Err - invalid region map; previous map retained");
      }
    } else {
      char *np = command;
      while (*np == ' ') np++;   // skip indent
      int indent = np - command;

      char *ep = np;
      while (RegionMap::is_name_char(*ep)) ep++;
      if (*ep) { *ep++ = 0; }  // set null terminator for end of name

      while (*ep && *ep != 'F') ep++;  // look for (optional) flags

      if (indent > 0 && indent < 8 && strlen(np) > 0) {
        auto parent = load_stack[indent - 1];
        if (parent) {
          auto old = region_map.findByName(np);
          auto nw = temp_map.putRegion(np, parent->id, old ? old->id : 0);  // carry-over the current ID (if name already exists)
          if (nw) {
            nw->flags = old ? old->flags : (*ep == 'F' ? 0 : REGION_DENY_FLOOD);   // carry-over flags from curr

            load_stack[indent] = nw;  // keep pointers to parent regions, to resolve parent_id's
          }
        }
      }
      reply[0] = 0;
    }
    return;
  }

  while (*command == ' ')
    command++; // skip leading spaces

#if MESH_ENABLE_TELEMETRY_HISTORY
  const bool prefixed_reply = strlen(command) > 4 && command[2] == '|';
#endif
  if (strlen(command) > 4 && command[2] == '|') { // optional prefix (for companion radio CLI)
    memcpy(reply, command, 3);                    // reflect the prefix back
    reply += 3;
    command += 3;
  }

#if MESH_ENABLE_FLEET_CONTROL
  const char* hardware_command = command;
  if (mesh::hardwareCommand::apply(hardware_command,
          mesh::hardwareCommand::hardware(_cli.getBoard()->getManufacturerName()),
          FIRMWARE_ROLE, reply, 157)) return;
  command += hardware_command - command;
#endif
  mesh::cli::normalizeCommandVerb(command);

  if (mesh::room_mail_protocol_detail::prefix(command, "mail")) {
    uint64_t mail_request_id = sender_timestamp;
    if (!mail_request_id) {
      getRNG()->random(reinterpret_cast<uint8_t*>(&mail_request_id), sizeof(mail_request_id));
      if (!mail_request_id) { strcpy(reply, "Err - mail request ID unavailable"); return; }
    }
    const char* mail_action = mesh::room_mail_protocol_detail::spaces(command + 4);
    const char* mail_target = mesh::room_mail_protocol_detail::prefix(mail_action, "send")
        ? mesh::room_mail_protocol_detail::spaces(mail_action + 4) : "";
    if (strlen(mail_target) >= 64) {
      char target[65]; memcpy(target, mail_target, 64); target[64] = 0;
      uint8_t key[32];
      if (mesh::room_mail_protocol_detail::key(target, key) && !room_access.allowsIdentity(key)) {
        strcpy(reply, "Err - recipient is blocked"); return;
      }
    }
    if (mesh::handleRoomMailCommand(_fs, self_id.pub_key, true, mail_request_id,
                                    command, reply, 157, getRTCClock()->getCurrentTime())) return;
  }
  if (handleRoomManagementCommand(command, reply)) return;
  if (handleRoomTopicCommand(command, reply)) return;
  if (handleRoomHistoryCommand(command, reply)) return;
#if defined(ESP32_PLATFORM)
  if (handleRoomGamesCommand(command, reply)) return;
#endif
  if (room_access.handleConfig(_fs, command, reply, 157)) return;
  if (mesh::handleRoomBoardCommand(_fs, command, reply, 157)) return;
#ifdef WITH_WEBCONFIG
  if (handleRoomWebCommand(command, reply)) return;
#endif

#if MESH_ENABLE_TELEMETRY_HISTORY
  if (handleTelemetryHistoryCommand(command, reply,
                                    prefixed_reply ? 157 : 160, !prefixed_reply)) return;
#endif

  // handle ACL related commands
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
#if defined(WITH_WEBCONFIG) || defined(ETHERNET_ENABLED)
    if (_command_output) {
      _local_cli_output.startRows(*_command_output,
          [](void* context, size_t& row, char* out, size_t capacity) -> size_t {
            auto& owner = *static_cast<MyMesh*>(context);
            while (row < static_cast<size_t>(owner.acl.getNumClients())) {
              auto* client = owner.acl.getClientByIdx(row++);
              if (!client->permissions) continue;
              char key[PUB_KEY_SIZE * 2 + 1];
              mesh::Utils::toHex(key, client->id.pub_key, PUB_KEY_SIZE);
              return snprintf(out, capacity, "%02X %s\r\n", client->permissions, key);
            }
            return 0;
          }, this, "ACL:\r\n");
      reply[0] = 0;
      return;
    }
#endif
    printAclSerial();
    reply[0] = 0;
#if defined(WITH_MQTT_NEIGHBORS)
  } else if (memcmp(command, "discover.neighbors", 18) == 0) {
    const char* sub = command + 18;
    while (*sub == ' ') sub++;
    if (*sub != 0) {
      strcpy(reply, "Err - discover.neighbors has no options");
    } else {
      sendNodeDiscoverReq();
      strcpy(reply, "OK - Discover sent");
    }
  } else if (memcmp(command, "discover.scopes", 15) == 0) {
    const char* sub = command + 15;
    while (*sub == ' ') sub++;
    if (*sub != 0) {
      strcpy(reply, "Err - discover.scopes has no options");
    } else if (pending_discover_tag != 0 &&
               !millisHasNowPassed(pending_discover_until) &&
               !neighbor_discover_active) {
      // A zero-hop table refresh is already collecting; queue the scope pass
      // behind it (as a manual, non-periodic request) rather than starting a
      // second refresh.
      if (!neighborDiscoverReady(reply)) {
        // reply already set by neighborDiscoverReady
      } else {
        neighbor_table_refresh_active = true;
        neighbor_table_refresh_periodic = false;
        long remaining_ms = (long)(pending_discover_until - futureMillis(0));
        unsigned remaining_secs = remaining_ms > 0
          ? (unsigned)(((unsigned long)remaining_ms + 999UL) / 1000UL) : 0;
        sprintf(reply, "OK - scopes queued (%us discovery remaining)", remaining_secs);
        MESH_DEBUG_PRINTLN("Neighbor scopes queued behind active discovery (%us remaining)", remaining_secs);
      }
    } else if (!startNeighborDiscover(reply, false)) {
      // reply already set by startNeighborDiscover
    }
#elif defined(WITH_MQTT_BRIDGE)
  } else if (memcmp(command, "discover.scopes", 15) == 0) {
    strcpy(reply, "Err - neighbors not enabled in this build");
#endif
  } else if (strncmp(command, "room.post", 9) == 0) {
    char* msg = command + 9;
    while (*msg == ' ') msg++;
    if (*msg == 0) {
      snprintf(reply, MAX_POST_TEXT_LEN, "ERR empty message");
    } else {
      snprintf(reply, MAX_POST_TEXT_LEN, addSystemPost(msg) ? "OK" : "Err - post not retained");
    }
  }
#if MESH_ENABLE_ROOM_FLOOD_RULE_ENGINE
  else if (flood_rules.handleCommand(command, reply, getRTCClock()->getCurrentTime())) {
    // Handled by the persistent flood rule engine.
  }
#endif
#if defined(ESP32_PLATFORM)
  else if (handleRxWatchdogCommand(command, reply)) {
    // Handled by the RX inactivity watchdog.
  }
#endif
  else if (_clock_sync.handleCommand(command, reply)) {
    // handled by the role-independent mesh clock synchronizer
  } else {
#if defined(HELTEC_MESH_SOLAR)
    const ClientInfo* sender = gpio_client_index >= 0 && gpio_client_index < acl.getNumClients()
        ? acl.getClientByIdx(gpio_client_index) : nullptr;
    _cli.handleCommand(sender_timestamp, command, reply, sender);
#else
    _cli.handleCommand(sender_timestamp, command, reply);
#endif
#if defined(WITH_WEBCONFIG) || defined(ETHERNET_ENABLED)
    if (_command_output && _local_cli_output.owns(*_command_output)) reply[0] = 0;
#endif
#if MESH_USB_CONSOLE_COOPERATIVE
    if (sender_timestamp == 0 && serial_log_eof_pending
        && strcmp(reply, "   EOF") == 0) reply[0] = 0;
#endif
  }
}

bool MyMesh::saveFilter(ClientInfo* client) {
  return mesh::roomAclShouldPersist(client->permissions, client->permissions_are_explicit,
                                   PERM_ACL_ROLE_MASK, PERM_ACL_ADMIN);
}

void MyMesh::loop() {
#if MESH_ENABLE_FHSS
  if (!saved_radio_apply_pending) _cli.radioProfiles().restoreHopping();
#endif
#if defined(NETWORK_PREFER_ETHERNET)
  serviceInfrastructureLan();
#endif
#if MESH_WARM_RX_REFRESH
  if (_radio && _radio->serviceAGCMaintenanceFastLane()) return;
#endif
#if defined(WITH_WEBCONFIG) || defined(ETHERNET_ENABLED)
  _local_cli_output.service();
#endif
#ifdef WITH_MQTT_BRIDGE
  if (bridge) bridge->servicePendingClockCorrection();
#endif
  // Check radio FIRST to ensure we don't miss incoming packets
  // MQTT processing can take time, so we prioritize radio reception
  mesh::Mesh::loop();
#if MESH_WARM_RX_REFRESH
  if (_radio && _radio->isAGCMaintenanceActive()) return;
#endif
#if defined(MESHCORE_HAS_COLOR_DISPLAY)
  if (!mesh::morseTimingActive(_radio)) {
    mesh::ui::refreshDisplayNightLocation(sensors, getRTCClock()->getCurrentTime(), millis());
  }
#endif
#if MESH_USB_CONSOLE_COOPERATIVE
  servicePendingSerialOutput();
#endif
  _cli.loop();
  // Keep the radio and command/reply queues responsive while a Morse session
  // owns RF. Deferred periodic work retains its deadlines and resumes after.
  if (mesh::morseTimingActive(_radio)) return;
#if MESH_ENABLE_FLEET_CONTROL
  if (_cli.fleetChannel()) {
    _cli.fleetChannel()->service(*this, _cli.radioProfiles(), _prefs.node_name,
        [this](uint32_t sequence, char* command, char* reply) {
          if (region_load_active) {
            strcpy(reply, "Err - region load active; retry later");
            return;
          }
          handleCommand(sequence, command, reply);
        });
  }
#endif
  _clock_sync.loop();
#if MESH_ENABLE_TELEMETRY_HISTORY
  sampleNoiseFloorHistory();
  sampleTelemetryHistory();
#endif
#ifdef WITH_MQTT_BRIDGE
  // TLS runs on Core 0; the radio loop reaps only an acknowledged CLI stop.
  if (bridge) bridge->loop();
#endif
#ifdef WITH_ESPNOW_BRIDGE
  if (espnow_bridge.isRunning()) espnow_bridge.loop();
  else startSharedEspNowBridgeIfReady();
#endif

  serviceRoomPush();

  if (next_flood_advert && millisHasNowPassed(next_flood_advert)) {
    mesh::Packet *pkt = createSelfAdvert();
    uint32_t delay_millis = 0;
    if (pkt) {
      if (!_prefs.radio2_flood_advert_disabled) pkt->tx_radio = mesh::RADIO_TX_PRIMARY;
      sendFloodScoped(default_scope, pkt, delay_millis, _prefs.path_hash_mode + 1);
    }

    updateFloodAdvertTimer(); // schedule next flood advert
    updateAdvertTimer();      // also schedule local advert (so they don't overlap)
  } else if (next_local_advert && millisHasNowPassed(next_local_advert)) {
    mesh::Packet *pkt = createSelfAdvert();
    if (pkt) sendZeroHop(pkt);

    updateAdvertTimer(); // schedule next local advert
  }

  if (secondary_flood_advert.service(millis(), canSendSecondaryFloodAdvert())) {
    mesh::Packet *pkt = createSelfAdvert();
    if (pkt) {
      // The local packet originates on radio2, so crossover filtering does
      // not suppress its explicit secondary-only transmission.
      mesh::targetRadio2FloodAdvert(*pkt);
      sendFloodScoped(default_scope, pkt, 0, _prefs.path_hash_mode + 1);
    }
  }

  servicePendingPrimaryRadioSettings();
#if defined(ESP32_PLATFORM)
  checkRxInactivityWatchdog();
#endif

#ifdef WITH_WEBCONFIG
  if (_webconfig) {
#ifdef WITH_MQTT_BRIDGE
    _webconfig->updateWiFiOwnership(!bridge
        || (!bridge->isRunning() && !bridge->isStopping()));
#endif
    _webconfig->tick(millis());
    if (!_webconfig->isRunning() && !_webconfig->isStopping()
        && !_webconfig->isStartPending()) {
      delete _webconfig;
      _webconfig = nullptr;
    }
  }
#ifdef WITH_MQTT_BRIDGE
  maybeAutostartWebConfig();
#endif
#endif

#if defined(WITH_MQTT_BRIDGE) && defined(OTA_MANIFEST_BASE)
  if (_ota_update_at && millisHasNowPassed(_ota_update_at)) { // deferred `ota update`
    _ota_update_at = 0;                                       // clear timer
    // The "Beginning update..." reply has now been queued.  Flush it before OTA
    // blocks the loop until reboot, then free a running bridge for heap headroom.
    // Remember its state: an OTA request must not enable MQTT that an operator
    // had deliberately stopped.
    mesh::usbConsolePort().printf("OTA: starting update\r\n");
    const bool bridge_was_running = bridge && bridge->isRunning();
#ifdef WITH_ESPNOW_BRIDGE
    const bool espnow_was_running = espnow_bridge.isRunning();
#endif
    drainOutbound(OTA_TX_DRAIN_TIMEOUT_MS);

    // A previously timed-out stop leaves the lifecycle dirty even though the
    // bridge is no longer running. Honor that latch on every OTA attempt; a
    // later request must not bypass the teardown barrier merely because there
    // is no active task left to stop this time.
    bool may_flash = !bridge || bridge->canFlashAfterStop();
    if (bridge_was_running
#ifdef WITH_ESPNOW_BRIDGE
        || espnow_was_running
#endif
       ) {
      setBridgeState(false);
      // OTA must not write after a forced/timed-out MQTT shutdown: its TLS/heap
      // ownership is uncertain until a subsequent clean start/stop cycle.
      may_flash = !bridge || bridge->canFlashAfterStop();
      if (!may_flash) {
        mesh::usbConsolePort().printf("OTA: aborted, MQTT stop did not complete cleanly\r\n");
      } else {
        // TODO: Replace this mitigation with a real MQTT task-exit/join barrier.
        delay(OTA_MQTT_STOP_SETTLE_MS);
      }
    } else if (!may_flash) {
      mesh::usbConsolePort().printf("OTA: aborted, prior MQTT stop did not complete cleanly\r\n");
    }

    char ota_reply[160];
    if (may_flash && !_cli.getBoard()->otaFromManifest(ota_resolve_base(_ota_update_channel), getFirmwareVer(), false, ota_reply)) {
      mesh::usbConsolePort().printf("OTA: aborted - %s\r\n", ota_reply);
      may_flash = false;
    }

    // Successful otaFromManifest() reboots and never returns.  Restore only a
    // bridge that was running before this attempt; leave an intentionally
    // stopped bridge stopped after any OTA refusal or download failure.
    if (!may_flash) {
      mesh::usbConsolePort().printf("OTA: resuming bridge\r\n");
      if (bridge_was_running) setMqttBridgeState(true);
#ifdef WITH_ESPNOW_BRIDGE
      if (espnow_was_running) setEspNowBridgeState(true);
#endif
    }
  }
#endif

  // is pending dirty contacts write needed?
  if (dirty_contacts_expiry && millisHasNowPassed(dirty_contacts_expiry)) {
#if defined(ESP32_PLATFORM) && MESH_ENABLE_FHSS
    const bool saved = mesh::esp32::saveWhileHopping(_radio, [this]() {
      return acl.save(_fs, MyMesh::saveFilter);
    });
#else
    const bool saved = acl.save(_fs, MyMesh::saveFilter);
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

#if defined(ESP32_PLATFORM)
  serviceIdleWiFi();
#endif

  // TODO: periodically check for OLD/inactive entries in known_clients[], and evict

  // update uptime
  uint32_t now = millis();
  uptime_millis += uptimeDeltaMillis(now, last_millis);
  last_millis = now;

#ifdef WITH_MQTT_BRIDGE
  _alerter.onLoop(now);
#endif

#if defined(WITH_MQTT_NEIGHBORS)
  // Two-stage periodic neighbors publication:
  //   stage 1 - zero-hop node-discover refreshes the neighbour table (60s window)
  //   stage 2 - anon-regions scope query per neighbour (startNeighborDiscover)
  // then the table JSON is published and the next cycle is rescheduled.
  bool periodic_neighbors_enabled =
      mqttNeighborsCollectionEnabled(_cli.getObserverPrefs(), RUNTIME_MQTT_SLOTS);
  if (neighbor_discover_active) {
    if (neighbor_discover_periodic && !periodic_neighbors_enabled) {
      abortNeighborDiscover();
      MESH_DEBUG_PRINTLN("MQTT periodic neighbor scope pass cancelled");
    } else {
      loopNeighborDiscover();
    }
  } else if (neighbor_table_refresh_active) {
    if (neighbor_table_refresh_periodic && !periodic_neighbors_enabled) {
      // periodic switched off mid-refresh -> cancel (leave pending_discover_tag alone)
      neighbor_table_refresh_active = false;
      neighbor_table_refresh_periodic = false;
      next_neighbors_publish = 0;
    } else if (pending_discover_tag == 0 || millisHasNowPassed(pending_discover_until)) {
      // 60s zero-hop window done -> begin the per-neighbour scope queries
      bool was_periodic = neighbor_table_refresh_periodic;
      pending_discover_tag = 0;
      neighbor_table_refresh_active = false;
      neighbor_table_refresh_periodic = false;
      char tmp_reply[80];
      const char* origin_str = was_periodic ? "periodic" : "manual";
      if (startNeighborDiscover(tmp_reply, was_periodic)) {
        MESH_DEBUG_PRINTLN("MQTT %s %s", origin_str, tmp_reply);
      } else {
        if (periodic_neighbors_enabled) {
          next_neighbors_publish = futureMillis(_cli.getObserverPrefs()->mqtt_neighbors_interval);
        }
        MESH_DEBUG_PRINTLN("MQTT %s neighbor scope discovery failed: %s", origin_str, tmp_reply);
      }
    }
  } else if (periodic_neighbors_enabled && bridge && bridge->isRunning()) {
    if (next_neighbors_publish == 0 ||
        (next_neighbors_publish != 0 && millisHasNowPassed(next_neighbors_publish))) {
      if (pending_discover_tag == 0 || millisHasNowPassed(pending_discover_until)) {
        pending_discover_tag = 0;
        sendNodeDiscoverReq();
        MESH_DEBUG_PRINTLN("MQTT periodic neighbor table refresh started");
      } else {
        MESH_DEBUG_PRINTLN("MQTT periodic refresh joined active neighbor discovery");
      }
      neighbor_table_refresh_active = true;
      neighbor_table_refresh_periodic = true;
    }
  }

  // Report the schedule state back to the bridge for `get mqtt.status`.
  if (bridge) {
    if (neighbor_discover_active || neighbor_table_refresh_active) {
      bridge->setNeighborsSchedule(MQTTBridge::NBR_ACTIVE, 0);
    } else if (next_neighbors_publish == 0 || millisHasNowPassed(next_neighbors_publish)) {
      bridge->setNeighborsSchedule(MQTTBridge::NBR_DUE, 0);
    } else {
      long remaining_ms = (long)(next_neighbors_publish - futureMillis(0));
      uint32_t remaining_secs = remaining_ms > 0 ? (uint32_t)(remaining_ms / 1000) : 0;
      bridge->setNeighborsSchedule(MQTTBridge::NBR_SCHEDULED, remaining_secs);
    }
  }
#endif

#ifdef WITH_SNMP
  // Push radio stats to SNMP agent every 2 seconds
  if (_snmp_agent.isRunning()) {
    static unsigned long last_snmp_stats = 0;
    if (now - last_snmp_stats >= 2000) {
      last_snmp_stats = now;
      _snmp_agent.updateRadioStats(
        radio_driver.getPacketsRecv(), radio_driver.getPacketsSent(),
        radio_driver.getPacketsRecvErrors(),
        (int16_t)_radio->getNoiseFloor(),
        (int16_t)radio_driver.getLastRSSI(),
        (int16_t)(radio_driver.getLastSNR() * 4),
        getNumSentFlood(), getNumSentDirect(),
        getNumRecvFlood(), getNumRecvDirect(),
        getTotalAirTime() / 1000, uptime_millis / 1000);
    }
  }
#endif
#if defined(ENABLE_OTA) && OTA_DYNAMIC_CONTEXT
  mesh::ota::ota_service_temp_radio_context(isAnyTempRadioActive());
#endif
}

bool MyMesh::isMillisTimerDue(unsigned long timestamp) const {
  return timestamp && millisHasNowPassed(timestamp);
}

uint32_t MyMesh::limitSleepToMillisTimer(unsigned long timestamp, uint32_t sleep_ms) const {
  if (!timestamp || sleep_ms == 0) {
    return sleep_ms;
  }
  const uint32_t now = millis();
  if ((int32_t)(now - (uint32_t)timestamp) >= 0) {
    return 0;
  }
  const uint32_t remaining_ms = (uint32_t)timestamp - now;
  return remaining_ms < sleep_ms ? remaining_ms : sleep_ms;
}

uint32_t MyMesh::getPowerSaveSleepSeconds(uint32_t max_secs) const {
  return mesh::power::powerSaveSleepSeconds(getPowerSaveSleepMilliseconds(
      mesh::power::secondsToSleepMilliseconds(max_secs)));
}

uint32_t MyMesh::getPowerSaveSleepMilliseconds(uint32_t max_ms) const {
  using mesh::powerdiag::mask;
  using mesh::powerdiag::Reason;
  const mesh::powerdiag::Mask pending = max_ms ? pendingWorkReason() : mask(Reason::NoWake);
  if (pending) {
    if (mesh::powerdiag::enabled()) mesh::powerdiag::decision(pending, millis());
    return 0;
  }

  mesh::powerdiag::Mask blocked = 0;
  uint32_t sleep_ms = max_ms;
  uint32_t queue_delay_ms;
  if (getNextQueueWakeDelay(queue_delay_ms)) {
    if (queue_delay_ms < sleep_ms) sleep_ms = queue_delay_ms;
    if (queue_delay_ms == 0) blocked |= mask(Reason::Queue);
  }
  uint32_t retry_delay_ms;
  if (getNextRetryWakeDelay(retry_delay_ms)) {
    if (retry_delay_ms < sleep_ms) sleep_ms = retry_delay_ms;
    if (retry_delay_ms == 0) blocked |= mask(Reason::Retry);
  }
  const uint32_t before_scheduled = sleep_ms;
  if (acl.getNumClients() > 0) {
    sleep_ms = limitSleepToMillisTimer(next_push, sleep_ms);
  }
  sleep_ms = limitSleepToMillisTimer(next_flood_advert, sleep_ms);
  sleep_ms = limitSleepToMillisTimer(next_local_advert, sleep_ms);
  sleep_ms = limitSleepToMillisTimer(
      secondary_flood_advert.sleepDeadline(canSendSecondaryFloodAdvert()), sleep_ms);
  const bool radio_apply_backoff = radio_apply_retry_at && !millisHasNowPassed(radio_apply_retry_at);
  if (radio_apply_backoff) {
    sleep_ms = limitSleepToMillisTimer(radio_apply_retry_at, sleep_ms);
  } else {
    sleep_ms = limitSleepToMillisTimer(set_radio_at, sleep_ms);
    sleep_ms = limitSleepToMillisTimer(revert_radio_at, sleep_ms);
  }
  sleep_ms = limitSleepToMillisTimer(dirty_contacts_expiry, sleep_ms);
  if (before_scheduled > 0 && sleep_ms == 0) blocked |= mask(Reason::Scheduled);
  if (blocked && mesh::powerdiag::enabled()) mesh::powerdiag::decision(blocked, millis());
  return sleep_ms;
}

// To check if there is pending work
#if defined(ESP32_PLATFORM)
void MyMesh::serviceIdleWiFi() {
#if (defined(WITH_WEBCONFIG) || defined(WITH_MQTT_BRIDGE) || defined(WITH_ESPNOW_BRIDGE) \
    || defined(LIGHTWEIGHT_WIFI_OTA) || (defined(ADMIN_PASSWORD) && !defined(DISABLE_WIFI_OTA))) \
    && (!defined(MESH_PRIMARY_ESPNOW) || !MESH_PRIMARY_ESPNOW) \
    && (!defined(MESH_ESPNOW_RADIO) || !MESH_ESPNOW_RADIO)
  if (_cli.getBoard()->isOTAUpdateRunning()) return;
  if (mesh::wifi::coordinator().hasStationLease(mesh::wifi::StationOwner::Ota)) return;
#ifdef WITH_WEBCONFIG
  if (isWebConfigActive()) return;
#endif
#ifdef WITH_MQTT_BRIDGE
  if (_ota_update_at) return;
  // Core 1 must not race the worker's shutdown on Core 0.
  if (bridge && (bridge->isRunning() || bridge->isStopping())) return;
#endif
#ifdef WITH_ESPNOW_BRIDGE
  if (isEspNowBridgeRunning()) return;
#endif
  if (WiFi.getMode() == WIFI_OFF && WiFi.channel() > 0
      && !WiFi.mode(WIFI_STA)) return;
  wifi_mode_t sdk_mode = WIFI_MODE_NULL;
  if (WiFi.getMode() == WIFI_OFF && esp_wifi_get_mode(&sdk_mode) != ESP_OK) return;
  WiFi.setAutoReconnect(false);
  WiFi.disconnect(false, false);
  if (!WiFi.mode(WIFI_OFF)) return;
  if (esp_wifi_get_mode(&sdk_mode) == ESP_OK) {
    esp_wifi_stop();
    esp_wifi_deinit();
  }
#endif
}
#endif

bool MyMesh::hasPendingWork() const {
  return pendingWorkReason() != 0;
}

mesh::powerdiag::Mask MyMesh::pendingWorkReason() const {
  using mesh::powerdiag::mask;
  using mesh::powerdiag::Reason;
  if (!canIdleDualRadio()) return mask(Reason::DualRadio);
  if (hasPendingOtaApply()) return mask(Reason::Ota);
  if (_cli.hasPendingRadioSettings()) return mask(Reason::Scheduled);
#if defined(ESP32_PLATFORM)
  if (mesh::wifi::coordinator().hasStationLease(mesh::wifi::StationOwner::Ota)) return mask(Reason::Network);
#endif
#ifdef WITH_WEBCONFIG
  if (isWebConfigActive()) return mask(Reason::Network);
#endif
#if defined(ESP32_PLATFORM) \
    && (defined(WITH_WEBCONFIG) || defined(WITH_MQTT_BRIDGE) || defined(WITH_ESPNOW_BRIDGE) \
        || defined(LIGHTWEIGHT_WIFI_OTA) || (defined(ADMIN_PASSWORD) && !defined(DISABLE_WIFI_OTA))) \
    && (!defined(MESH_PRIMARY_ESPNOW) || !MESH_PRIMARY_ESPNOW) \
    && (!defined(MESH_ESPNOW_RADIO) || !MESH_ESPNOW_RADIO)
  // Never sleep over an unowned driver whose cleanup failed or whose Arduino
  // facade no longer reflects the live SDK state.
  wifi_mode_t sdk_mode = WIFI_MODE_NULL;
  if (esp_wifi_get_mode(&sdk_mode) != ESP_ERR_WIFI_NOT_INIT) return mask(Reason::Network);
#endif
#if defined(WITH_WEBCONFIG) || defined(ETHERNET_ENABLED)
  if (_local_cli_output.busy()) return mask(Reason::SerialIO);
#endif
#if defined(WITH_BRIDGE)
  if (bridge && bridge->isRunning()) return mask(Reason::Bridge);
#ifdef WITH_MQTT_BRIDGE
  if (bridge && bridge->isStopping()) return mask(Reason::BridgeCleanup);
#endif
#if defined(WITH_ESPNOW_BRIDGE)
  if (espnow_bridge.isRunning()) return mask(Reason::Bridge);
#endif
#endif
  if (radio_driver.isWatchdogObserving()) return mask(Reason::RadioWatchdog);
  uint32_t noise_floor_delay_ms;
  if (getNextNoiseFloorWakeDelay(noise_floor_delay_ms) && noise_floor_delay_ms == 0)
    return mask(Reason::Calibration);
  if (hasQueuedWorkDue()) return mask(Reason::Queue);
  if (hasRetryWorkDue()) return mask(Reason::Retry);
  if (acl.getNumClients() > 0 && isMillisTimerDue(next_push)) return mask(Reason::Scheduled);
  if (isMillisTimerDue(next_flood_advert) || isMillisTimerDue(next_local_advert)
      || isMillisTimerDue(secondary_flood_advert.sleepDeadline(canSendSecondaryFloodAdvert())))
    return mask(Reason::Scheduled);
  const bool radio_apply_backoff = radio_apply_retry_at && !isMillisTimerDue(radio_apply_retry_at);
  if (!radio_apply_backoff
      && (isMillisTimerDue(set_radio_at) || isMillisTimerDue(revert_radio_at)
          || (saved_radio_apply_pending && !temp_radio_applied))) return mask(Reason::Scheduled);
  return isMillisTimerDue(dirty_contacts_expiry) ? mask(Reason::Scheduled) : 0;
}
#if defined(WITH_MQTT_NEIGHBORS)
#include "helpers/MQTTMessageBuilder.h"
#if defined(ESP_PLATFORM)
#include <esp_heap_caps.h>
#endif

// This node's own non-flood scope names, same source the anon-regions server
// reply uses. Empty string when the node has no scoped regions.
void MyMesh::getLocalScopes(char* buf, size_t len) {
  if (!buf || len == 0) return;
  buf[0] = 0;
  region_map.exportNamesTo(buf, (int)len, REGION_DENY_FLOOD);
}

// Client side of the anon-regions request (the server side is handleAnonRegionsReq).
// Inner payload: {tag(4)}{ANON_REQ_TYPE_REGIONS}{0x00 = zero-hop reply path}.
mesh::Packet* MyMesh::sendAnonRegionsReq(const mesh::Identity& target, uint32_t& tag) {
  // RxReservePacketManager keeps a four-packet emergency floor. Preflight one
  // extra free packet so its void queue API cannot silently shed this request.
  if (_mgr->getFreeCount() < NEIGHBOR_DISCOVER_MIN_FREE_PACKETS) return NULL;

  uint8_t secret[PUB_KEY_SIZE];
  self_id.calcSharedSecret(secret, target);

  tag = getRTCClock()->getCurrentTimeUnique();
  uint8_t inner[6];
  memcpy(inner, &tag, 4);
  inner[4] = ANON_REQ_TYPE_REGIONS;
  inner[5] = 0x00; // request a zero-hop reply path

  mesh::Packet* pkt = createAnonDatagram(PAYLOAD_TYPE_ANON_REQ, self_id, target, secret, inner, sizeof(inner));
  if (!pkt) return NULL;
  sendDirect(pkt, NULL, 0, 0);
  return pkt;
}

bool MyMesh::cancelNeighborDiscoverRequest() {
  if (!neighbor_discover_request) return false;
  for (int i = _mgr->getOutboundTotal() - 1; i >= 0; i--) {
    if (_mgr->getOutboundByIdx(i) == neighbor_discover_request) {
      mesh::Packet* pkt = _mgr->removeOutboundByIdx(i);
      if (pkt) releasePacket(pkt);
      neighbor_discover_request = NULL;
      return true;
    }
  }
  return false;
}

// This timer starts after the request finishes transmitting. Allow the server
// delay, the responder's full CAD deferral window plus one maximum retry
// overshoot, and airtime for one priority-0 packet ahead of the response plus
// the response itself. RX scanning can already have resumed on another
// profile when logTx runs. The peer replies on the request's profile.
uint32_t MyMesh::neighborDiscoverQueryTimeoutMs(uint8_t request_profile) const {
  const uint32_t response_airtime = _radio->getProfileAirtime(request_profile, MAX_PACKET_PAYLOAD + 2);
  return SERVER_RESPONSE_DELAY + getCADFailMaxDuration() + 360UL
    + response_airtime * 2UL;
}

void MyMesh::resetNeighborDiscoverJsonBudget() {
  getLocalScopes(self_scopes_buf, sizeof(self_scopes_buf));
  {
    // No default region means this node floods unscoped, i.e. the wildcard.
    RegionEntry* def = region_map.getDefaultRegion();
    const char* def_name = (def && def->name[0]) ? def->name : "*";
    if (*def_name == '#') def_name++;  // match how self.scopes renders names
    strncpy(self_default_scope_buf, def_name, sizeof(self_default_scope_buf) - 1);
    self_default_scope_buf[sizeof(self_default_scope_buf) - 1] = 0;
  }
  MQTTBridge::getEffectiveMqttOrigin(
    _prefs.node_name, _cli.getObserverPrefs(),
    neighbor_discover_origin, sizeof(neighbor_discover_origin));

  char self_pubkey_hex[65];
  mesh::Utils::toHex(self_pubkey_hex, self_id.pub_key, PUB_KEY_SIZE);
  char timestamp[40];
  MQTTMessageBuilder::formatIsoTimestampForMqtt(
    getRTCClock()->getCurrentTime(), 0, nullptr, timestamp, sizeof(timestamp));

  neighbor_discover_publish_count = 0;
  neighbor_discover_queried_count = 0;
  neighbor_discover_truncated = false;
  MQTTRadio2Info self_radio2;
  char self_radio2_text[48];
  neighbor_discover_json_size = MQTTMessageBuilder::measureNeighborsMessageBase(
    neighbor_discover_origin, self_pubkey_hex, timestamp, self_scopes_buf,
    self_default_scope_buf, neighbor_discover_count,
    selfRadio2(self_radio2, self_radio2_text, sizeof(self_radio2_text)));
}

// Account for one terminal result. The base measurement reserves maximum-width
// progress metadata; UINT32_MAX likewise reserves the widest heard-age value.
// If this result cannot fit, stop before transmitting another scope request.
bool MyMesh::completeNeighborDiscoverEntry() {
  if ((size_t)neighbor_discover_next >= NEIGHBOR_SCOPE_RESULTS) {
    neighbor_discover_truncated = true;
    finishNeighborDiscover();
    return false;
  }
  auto& entry = neighbor_discover_metadata[neighbor_discover_next];
  char pubkey_hex[65];
  mesh::Utils::toHex(pubkey_hex,
                    neighbor_discover[neighbor_discover_next].id.pub_key, PUB_KEY_SIZE);

  MQTTMessageBuilder::NeighborsMessageEntry measured = {
    pubkey_hex,
    entry.snr / 4.0f,
    UINT32_MAX,
    neighbor_discover_scopes[neighbor_discover_next],
    entry.status == ND_RESPONDED ? "responded"
      : (entry.status == ND_SEND_FAILED ? "send_failed" : "timeout")
  };
  measured.rssi = entry.rssi;
  MQTTRadio2Info measured_radio2;
  char measured_radio2_text[48];
  measured.radio2 = radio2InfoFor(neighbor_discover_radio2[neighbor_discover_next],
                                  measured_radio2, measured_radio2_text,
                                  sizeof(measured_radio2_text));
  size_t added = MQTTMessageBuilder::measureNeighborsMessageEntry(measured);
  if (neighbor_discover_publish_count > 0) added++;  // array comma

  if (neighbor_discover_json_size + added >= MQTTBridge::NEIGHBORS_JSON_BUFFER_SIZE ||
      neighbor_discover_publish_count >= MQTTBridge::NEIGHBORS_MAX_PUBLISH_ENTRIES) {
    neighbor_discover_truncated = true;
    finishNeighborDiscover();
    return false;
  }

  neighbor_discover_json_size += added;
  neighbor_discover_publish_count++;
  neighbor_discover_next++;
  return true;
}

// Match a RESPONSE against the pending overlay entry by tag; copy its scope
// string (payload after the 8-byte {tag}{clock} header) into the entry.
bool MyMesh::handleNeighborDiscoverResponse(int overlay_idx,
                                            const uint8_t* data, size_t len,
                                            float snr, int16_t rssi) {
  if (overlay_idx < 0 || overlay_idx >= neighbor_discover_count
      || (size_t)overlay_idx >= NEIGHBOR_SCOPE_RESULTS) return false;
  auto& entry = neighbor_discover_metadata[overlay_idx];
  if (entry.status != ND_PENDING || len < 8) return false;

  uint32_t tag;
  memcpy(&tag, data, 4);
  if (tag != entry.tag) return false;

  size_t scope_len = len - 8;
  auto& scopes = neighbor_discover_scopes[overlay_idx];
  if (scope_len >= sizeof(scopes)) {
    scope_len = sizeof(scopes) - 1;
  }
  memcpy(scopes, &data[8], scope_len);
  scopes[scope_len] = 0;
  entry.status = ND_RESPONDED;
  // A zero-hop reply is proof we heard this neighbour now, so re-stamp both the
  // snapshot and live table with this packet's measurements. A stamp taken
  // before time sync also heals here.
  entry.heard_timestamp = getRTCClock()->getCurrentTime();
  entry.snr = (int8_t)(snr * 4);
  entry.rssi = rssi;
  touchNeighbourHeard(neighbor_discover[overlay_idx].id, entry.heard_timestamp, snr, rssi);
  return true;
}

void MyMesh::noteNeighbourRadio2(const mesh::Identity& id,
                                 const Radio2DiscoverTrailer& radio2) {
  for (int i = 0; i < MAX_NEIGHBOURS; i++) {
    if (id.matches(neighbours[i].id)) {
      neighbours[i].radio2 = radio2;
      return;
    }
  }
}

const MQTTRadio2Info* MyMesh::selfRadio2(MQTTRadio2Info& out, char* radio, size_t radio_size) {
  const mesh::RadioProfiles* profiles = _radio->profiles();
  if (!profiles || !profiles->enabled()
      || profiles->secondary.params.protocol != mesh::RadioProfileProtocol::MeshCore) {
    return nullptr;
  }
  const mesh::RadioProfileParams& p2 = profiles->secondary.params;
  MQTTMessageBuilder::formatRadioProfile(p2.freq, p2.bw, p2.sf, p2.cr, radio, radio_size);
  out.radio = radio;
  out.mode = profiles->secondary.mode == mesh::RadioProfileMode::RxTx ? "rxtx" : "rx";
  out.temporary = profiles->secondary_temporary;
  return &out;
}

void MyMesh::touchNeighbourHeard(const mesh::Identity& id,
                                 uint32_t heard_timestamp, float snr,
                                 int16_t rssi) {
  for (int i = 0; i < MAX_NEIGHBOURS; i++) {
    if (id.matches(neighbours[i].id)) {
      neighbours[i].heard_timestamp = heard_timestamp;
      neighbours[i].snr = (int8_t)(snr * 4);
      neighbours[i].rssi = rssi;
      return;
    }
  }
}

// A heard age is a wall-clock delta, so it only means something when both stamps
// share a clock epoch. An entry heard before the clock was set holds the unset
// default, which a synced clock turns into a ~2-year age; report those as
// unknown instead. See UPSTREAM_BUGS.md for the monotonic fix.
static bool neighborHeardAgeUsable(uint32_t heard_timestamp, uint32_t now_secs) {
  if (heard_timestamp == 0 || now_secs < heard_timestamp) return false;
  // Never synced: the stamp shares this clock's boot epoch, so the delta holds.
  if (now_secs < MQTTConnectionPolicy::kSyncedClockEpoch) return true;
  return heard_timestamp >= MQTTConnectionPolicy::kSyncedClockEpoch;
}

// Publish-ordering: usable ages first, then most recently heard, then stronger
// SNR, then pubkey. The JSON builder drops the tail if the buffer fills, so the
// head must be the most useful entries.
static bool neighborPublishEntryComesBefore(
    const MQTTMessageBuilder::NeighborsMessageEntry& lhs,
    const MQTTMessageBuilder::NeighborsMessageEntry& rhs) {
  if (lhs.heard_unknown != rhs.heard_unknown) {
    return !lhs.heard_unknown;
  }
  if (lhs.heard_secs_ago != rhs.heard_secs_ago) {
    return lhs.heard_secs_ago < rhs.heard_secs_ago;  // newer first
  }
  if (lhs.snr != rhs.snr) {
    return lhs.snr > rhs.snr;  // stronger first when equally recent
  }
  return strcmp(lhs.pubkey_hex, rhs.pubkey_hex) < 0;
}

#if defined(ESP_PLATFORM)
// Neighbors allocations prefer PSRAM where it exists and otherwise come from
// internal DRAM, so MQTT_NEIGHBORS_WITHOUT_PSRAM boards can build the table too.
#if defined(BOARD_HAS_PSRAM)
static const uint32_t kNeighborsAllocCaps = MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT;
#else
static const uint32_t kNeighborsAllocCaps = MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT;
#endif

static void* neighborsAlloc(size_t size) {
  if (size == 0) return nullptr;
  void* p = heap_caps_malloc(size, kNeighborsAllocCaps);
#if defined(BOARD_HAS_PSRAM)
  if (!p) p = heap_caps_malloc(size, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
#endif
  return p;
}

static void neighborsFree(void* ptr) {
  if (ptr) heap_caps_free(ptr);
}

// ArduinoJson v7 JsonDocument has no real capacity cap (DynamicJsonDocument(N)
// is a no-op shim). Keep the pool off internal DRAM and soft-cap peak growth to
// the publish buffer size. used only rises on allocate -- conservative for this
// single-shot doc (overflow path removes+breaks, so no further growth after free).
struct NeighborsDocAllocator : ArduinoJson::Allocator {
  size_t used = 0;
  static const size_t kBudget = MQTTBridge::NEIGHBORS_DOC_POOL_BUDGET;

  void* allocate(size_t size) override {
    if (used >= kBudget || size > kBudget - used) return nullptr;
    void* p = neighborsAlloc(size);
    if (p) used += size;
    return p;
  }

  void deallocate(void* ptr) override {
    neighborsFree(ptr);
  }

  void* reallocate(void* ptr, size_t new_size) override {
    size_t old_size = ptr ? heap_caps_get_allocated_size(ptr) : 0;
    size_t next_used = (used >= old_size) ? (used - old_size) : 0;
    if (next_used >= kBudget || new_size > kBudget - next_used) return nullptr;
    void* p = heap_caps_realloc(ptr, new_size, kNeighborsAllocCaps);
#if defined(BOARD_HAS_PSRAM)
    if (!p) p = heap_caps_realloc(ptr, new_size, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
#endif
    if (p) used = next_used + new_size;
    return p;
  }
};
#else
static void* neighborsAlloc(size_t size) { return size ? malloc(size) : nullptr; }
static void neighborsFree(void* ptr) { free(ptr); }
#endif

// Build the neighbors-table JSON and hand it to the bridge, then reschedule.
void MyMesh::finishNeighborDiscover() {
  char self_pubkey_hex[65];
  mesh::Utils::toHex(self_pubkey_hex, self_id.pub_key, PUB_KEY_SIZE);

  char timestamp[40];
  MQTTMessageBuilder::formatIsoTimestampForMqtt(getRTCClock()->getCurrentTime(), 0, nullptr, timestamp, sizeof(timestamp));

  // The entry table plus one hex string each reaches ~4.5 KB at MAX_NEIGHBOURS,
  // which does not fit the mesh loop task's 8 KB stack, so both share a single
  // heap block sized to this pass. Publishing is skipped if either alloc fails.
  const int publish_count = neighbor_discover_publish_count;
  const size_t hex_size = PUB_KEY_SIZE * 2 + 1;
  const size_t entries_bytes =
    sizeof(MQTTMessageBuilder::NeighborsMessageEntry) * publish_count;
  // Each entry's radio2 (MediaMesh) report and its "MHz,kHz,SF,CR" text.
  const size_t radio2_text_size = 48;
  const size_t radio2_bytes = sizeof(MQTTRadio2Info) * publish_count;
  void* scratch = neighborsAlloc(entries_bytes + radio2_bytes
                                 + (hex_size + radio2_text_size) * publish_count);
  char* json_buf = (char*)neighborsAlloc(MQTTBridge::NEIGHBORS_JSON_BUFFER_SIZE);

  if (json_buf && (scratch || publish_count == 0)) {
    auto* entries = (MQTTMessageBuilder::NeighborsMessageEntry*)scratch;
    auto* radio2_infos = (MQTTRadio2Info*)((char*)scratch + entries_bytes);
    char* pubkey_hex = (char*)scratch + entries_bytes + radio2_bytes;
    char* radio2_text = pubkey_hex + hex_size * publish_count;
    uint32_t now_secs = getRTCClock()->getCurrentTime();

    for (int i = 0; i < publish_count; i++) {
      auto& entry = neighbor_discover_metadata[i];
      char* hex = &pubkey_hex[i * hex_size];
      mesh::Utils::toHex(hex, neighbor_discover[i].id.pub_key, PUB_KEY_SIZE);
      entries[i].pubkey_hex = hex;
      entries[i].snr = entry.snr / 4.0f;
      entries[i].rssi = entry.rssi;
      bool heard_known = neighborHeardAgeUsable(entry.heard_timestamp, now_secs);
      entries[i].heard_unknown = !heard_known;
      entries[i].heard_secs_ago = heard_known ? (now_secs - entry.heard_timestamp) : 0;
      entries[i].scopes = neighbor_discover_scopes[i];
      entries[i].radio2 = radio2InfoFor(neighbor_discover_radio2[i], radio2_infos[i],
                                        &radio2_text[i * radio2_text_size], radio2_text_size);
      switch (entry.status) {
        case ND_RESPONDED:   entries[i].status = "responded"; break;
        case ND_SEND_FAILED: entries[i].status = "send_failed"; break;
        default:             entries[i].status = "timeout"; break;
      }
    }

    // insertion sort: most useful first (JSON builder drops the tail on overflow)
    for (int i = 1; i < publish_count; i++) {
      MQTTMessageBuilder::NeighborsMessageEntry entry = entries[i];
      int j = i;
      while (j > 0 && neighborPublishEntryComesBefore(entry, entries[j - 1])) {
        entries[j] = entries[j - 1];
        j--;
      }
      entries[j] = entry;
    }

#if defined(ESP_PLATFORM)
    NeighborsDocAllocator doc_alloc;
    JsonDocument doc(&doc_alloc);
#else
    JsonDocument doc;
#endif
    MQTTRadio2Info self_radio2;
    char self_radio2_text[48];
    int json_len = MQTTMessageBuilder::buildNeighborsMessage(
      doc, neighbor_discover_origin, self_pubkey_hex, timestamp, self_scopes_buf,
      self_default_scope_buf, entries, publish_count,
      json_buf, MQTTBridge::NEIGHBORS_JSON_BUFFER_SIZE,
      neighbor_discover_count, neighbor_discover_queried_count,
      neighbor_discover_truncated,
      selfRadio2(self_radio2, self_radio2_text, sizeof(self_radio2_text)));

    if (json_len > 0 && bridge) {
      uint8_t slots = mqttNeighborsSlotMask(_cli.getObserverPrefs(), RUNTIME_MQTT_SLOTS,
                                            neighbor_discover_periodic);
      bridge->requestPublishNeighbors(json_buf, (size_t)json_len, slots);
    }
  }

  neighborsFree(scratch);
  neighborsFree(json_buf);

  clearNeighborDiscoverState();
  if (mqttNeighborsCollectionEnabled(_cli.getObserverPrefs(), RUNTIME_MQTT_SLOTS)) {
    next_neighbors_publish = futureMillis(_cli.getObserverPrefs()->mqtt_neighbors_interval);
  }
}

void MyMesh::clearNeighborDiscoverState() {
  neighbor_discover_active = false;
  neighbor_discover_count = 0;
  neighbor_discover_next = 0;
  neighbor_discover_publish_count = 0;
  neighbor_discover_queried_count = 0;
  neighbor_discover_json_size = 0;
  neighbor_discover_truncated = false;
  neighbor_discover_until = 0;
  neighbor_discover_request = NULL;
}

// Drop a periodic scope pass whose collection was switched off mid-run, so it
// stops spending airtime on a snapshot no slot would receive. A request already
// on air is left to finish; with the pass inactive its callbacks ignore it.
void MyMesh::abortNeighborDiscover() {
  cancelNeighborDiscoverRequest();
  clearNeighborDiscoverState();
  next_neighbors_publish = 0;
}

// Advance the newest-first scope-query phase. Keep only one request in flight so
// its responder gets a clear reply opportunity and the packet pool stays free.
void MyMesh::loopNeighborDiscover() {
  if (!neighbor_discover_active) return;

  if (neighbor_discover_next >= neighbor_discover_count) {
    finishNeighborDiscover();
    return;
  }
  if ((size_t)neighbor_discover_next >= NEIGHBOR_SCOPE_RESULTS) {
    neighbor_discover_truncated = true;
    finishNeighborDiscover();
    return;
  }

  auto& entry = neighbor_discover_metadata[neighbor_discover_next];
  if (entry.status == ND_QUEUED) {
    if (!millisHasNowPassed(neighbor_discover_until)) return;
    if (cancelNeighborDiscoverRequest()) {
      entry.status = ND_SEND_FAILED;
      completeNeighborDiscoverEntry();
      return;
    }
    if (neighbor_discover_request && isCurrentOutbound(neighbor_discover_request)) {
      neighbor_discover_until = futureMillis(neighborDiscoverQueryTimeoutMs(neighbor_discover_request->radio_profile));
      return;
    }
    neighbor_discover_request = NULL;  // packet manager already shed it
    entry.status = ND_SEND_FAILED;
    completeNeighborDiscoverEntry();
    return;
  }
  if (entry.status == ND_PENDING) {
    if (!millisHasNowPassed(neighbor_discover_until)) return;
    entry.status = ND_TIMEOUT;
    completeNeighborDiscoverEntry();
    return;
  }
  if (entry.status == ND_RESPONDED || entry.status == ND_SEND_FAILED
      || entry.status == ND_TIMEOUT) {
    completeNeighborDiscoverEntry();
    return;
  }
  if (entry.status != ND_UNSENT) {
    neighbor_discover_next++;
    return;
  }

  uint32_t tag;
  mesh::Packet* request = sendAnonRegionsReq(
      neighbor_discover[neighbor_discover_next].id, tag);
  if (request) {
    entry.tag = tag;
    entry.status = ND_QUEUED;
    neighbor_discover_request = request;
    neighbor_discover_until = futureMillis(NEIGHBOR_DISCOVER_QUEUE_TIMEOUT_MS);
  } else {
    entry.status = ND_SEND_FAILED;
    completeNeighborDiscoverEntry();
  }
}

// Shared precondition for starting a discovery: usable buffers + bridge running.
// PSRAM builds size their neighbors buffers for PSRAM, so a board whose PSRAM
// failed to init must not silently spend that much internal DRAM here.
// MQTT_NEIGHBORS_WITHOUT_PSRAM builds are already sized for internal DRAM.
bool MyMesh::neighborDiscoverReady(char* reply) {
#if defined(ESP_PLATFORM) && defined(BOARD_HAS_PSRAM)
  if (!psramFound()) { strcpy(reply, "Err - PSRAM not available"); return false; }
#endif
  if (!bridge || !bridge->isRunning()) { strcpy(reply, "Err - MQTT bridge not running"); return false; }
  return true;
}

// Snapshot the neighbor table newest-first. loopNeighborDiscover() emits one
// anon-regions query at a time so hidden responders do not reply as a burst.
bool MyMesh::startNeighborDiscover(char* reply, bool periodic) {
  if (neighbor_discover_active) {
    strcpy(reply, "Err - neighbor discover already active");
    return false;
  }
  if (!neighborDiscoverReady(reply)) {
    return false;  // reply already set
  }

  // Select in the exact original stable order without putting another full
  // 254-entry table on the loop stack. The live cache is only mutated on this
  // mesh task, so it remains stable during this synchronous snapshot step.
  static_assert(MAX_NEIGHBOURS <= 255, "Snapshot indexes and count must fit one byte");
  uint8_t order[MAX_NEIGHBOURS];
  neighbor_discover_count = 0;
  for (int i = 0; i < MAX_NEIGHBOURS; i++) {
    if (neighbours[i].heard_timestamp > 0) {
      order[neighbor_discover_count++] = (uint8_t)i;
    }
  }

  for (int i = 1; i < neighbor_discover_count; i++) {
    const uint8_t entry_index = order[i];
    const auto& entry = neighbours[entry_index];
    int j = i;
    while (j > 0) {
      const auto& rhs = neighbours[order[j - 1]];
      bool before = entry.heard_timestamp > rhs.heard_timestamp
        || (entry.heard_timestamp == rhs.heard_timestamp && entry.snr > rhs.snr)
        || (entry.heard_timestamp == rhs.heard_timestamp && entry.snr == rhs.snr
            && memcmp(entry.id.pub_key, rhs.id.pub_key, PUB_KEY_SIZE) < 0);
      if (!before) break;
      order[j] = order[j - 1];
      j--;
    }
    order[j] = entry_index;
  }

  memset(neighbor_discover_metadata, 0, sizeof(neighbor_discover_metadata));
  memset(neighbor_discover_radio2, 0, sizeof(neighbor_discover_radio2));  // Unknown
  for (int i = 0; i < neighbor_discover_count; i++) {
    const auto& source = neighbours[order[i]];
    neighbor_discover[i].id = source.id;
    if ((size_t)i < NEIGHBOR_SCOPE_RESULTS) {
      auto& metadata = neighbor_discover_metadata[i];
      metadata.heard_timestamp = source.heard_timestamp;
      metadata.snr = source.snr;
      metadata.rssi = source.rssi;
      metadata.status = ND_UNSENT;
      neighbor_discover_radio2[i] = source.radio2;
    }
  }

  memset(neighbor_discover_scopes, 0, sizeof(neighbor_discover_scopes));
  neighbor_discover_next = 0;
  resetNeighborDiscoverJsonBudget();
  neighbor_discover_periodic = periodic;
  neighbor_discover_active = true;
  neighbor_discover_until = 0;
  neighbor_discover_request = NULL;

  if (neighbor_discover_count == 0) {
    finishNeighborDiscover();
    strcpy(reply, "OK - neighbor discover started (0 neighbors, self only)");
  } else {
    loopNeighborDiscover();  // queue the first request now
    sprintf(reply, "OK - neighbor discover started (%u neighbors)", (unsigned)neighbor_discover_count);
  }
  return true;
}
#endif // WITH_MQTT_NEIGHBORS
