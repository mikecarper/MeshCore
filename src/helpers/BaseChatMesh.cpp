#include <helpers/BaseChatMesh.h>
#include <helpers/ContactListOrder.h>
#include <helpers/SmallTableSort.h>
#include <helpers/RemoteCliTimeout.h>
#include <Utils.h>
#if COMPANION_CHANNELS_RTC_STORAGE
#include <esp_attr.h>
namespace {
RTC_SLOW_ATTR mesh::companion::ChannelArray companion_channels = {};
bool companion_channels_initialized = false;
}

mesh::companion::ChannelArray& mesh::companion::rtcChannels() {
  if (!companion_channels_initialized) {
    // RTC bytes survive deep sleep; disk remains the authority on each boot.
    memset(companion_channels, 0, sizeof(companion_channels));
    companion_channels_initialized = true;
  }
  return companion_channels;
}
#endif
#if defined(ESP32_PLATFORM) && defined(BOARD_HAS_PSRAM)
#include <esp_heap_caps.h>
#endif

#ifndef SERVER_RESPONSE_DELAY
  #define SERVER_RESPONSE_DELAY   300
#endif

#ifndef TXT_ACK_DELAY
  #define TXT_ACK_DELAY     200
#endif

#define CLI_REPLY_DELAY_MILLIS      600

#if MESH_ENABLE_ZERO_HOP_CLI_RETRY
static constexpr int32_t ZERO_HOP_CLI_MIDPOINT_MS = 2500;
static constexpr int32_t ZERO_HOP_CLI_MIN_REPLY_WAIT_MS = 1000;
static constexpr uint32_t ZERO_HOP_CLI_BUDGET_MS = 5000;

static bool hasCliReplyPrefix(const char* text) {
  return mesh::Utils::isHexChar(text[0]) && mesh::Utils::isHexChar(text[1])
      && text[2] == '|';
}

bool BaseChatMesh::armZeroHopCliRetry(const ContactInfo& recipient, mesh::Packet* first,
                                    const char* text, const uint8_t* data, size_t data_len) {
  auto& pending = zero_hop_cli_retry;
  if (pending.retry || _mgr->getFreeCount() <= _mgr->getRetryPacketReserve()) return false;

  auto* retry = createDatagram(PAYLOAD_TYPE_TXT_MSG, recipient.id,
                               recipient.getSharedSecret(self_id), data, data_len);
  if (!retry) return false;
  retry->radio_profile = first->radio_profile;
  retry->radio_origin = first->radio_origin;
  retry->radio_generation = first->radio_generation;
  retry->radio_origin_generation = first->radio_origin_generation;
  retry->radio_bound = first->radio_bound;
  retry->tx_radio = first->radio_profile == 0 ? mesh::RADIO_TX_PRIMARY : mesh::RADIO_TX_SECONDARY;
  pending.first = first;
  pending.retry = retry;
  pending.queued = false;
  pending.cancelled = false;
  pending.deadline = _ms->getMillis() + ZERO_HOP_CLI_BUDGET_MS;
  memcpy(pending.peer, recipient.id.pub_key, PUB_KEY_SIZE);
  memcpy(pending.prefix, text, sizeof(pending.prefix));
  return true;
}

void BaseChatMesh::cancelZeroHopCliRetry() {
  auto& pending = zero_hop_cli_retry;
  if (!pending.retry) return;
  if (pending.queued) {
    if (getOutboundInFlight() == pending.retry) {
      pending.cancelled = true;
      cancelOutboundRadioRetry(pending.retry);
      return;
    }
    for (int i = _mgr->getOutboundTotal() - 1; i >= 0; --i) {
      if (_mgr->getOutboundByIdx(i) == pending.retry) {
        releasePacket(_mgr->removeOutboundByIdx(i));
        break;
      }
    }
  } else {
    releasePacket(pending.retry);
  }
  pending.retry = nullptr;
}

void BaseChatMesh::onSendComplete(mesh::Packet* packet) {
  mesh::Mesh::onSendComplete(packet);
  auto& pending = zero_hop_cli_retry;
  if (!pending.retry) return;
  if (packet == pending.retry) {
    pending.retry = nullptr;
  } else if (packet == pending.first) {
    const int32_t remaining = static_cast<int32_t>(pending.deadline - _ms->getMillis());
    const int32_t until_midpoint = remaining - ZERO_HOP_CLI_MIDPOINT_MS;
    const int32_t wait = until_midpoint > ZERO_HOP_CLI_MIN_REPLY_WAIT_MS
        ? until_midpoint : ZERO_HOP_CLI_MIN_REPLY_WAIT_MS;
    if (remaining <= wait + CLI_REPLY_DELAY_MILLIS) {
      cancelZeroHopCliRetry();
      return;
    }
    pending.first = nullptr;
    pending.queued = true;
    sendDirect(pending.retry, nullptr, packet->path_len, wait);
  }
}

void BaseChatMesh::onSendFail(mesh::Packet* packet) {
  mesh::Mesh::onSendFail(packet);
  auto& pending = zero_hop_cli_retry;
  if (!pending.retry) return;
  if (packet == pending.retry) pending.retry = nullptr;
  else if (packet == pending.first) cancelZeroHopCliRetry();
}

bool BaseChatMesh::allowPacketTransmit(const mesh::Packet* packet) const {
  const auto& pending = zero_hop_cli_retry;
  if (packet != nullptr && packet == pending.retry) {
    const int32_t remaining = static_cast<int32_t>(pending.deadline - _ms->getMillis());
    if (pending.cancelled || remaining <= CLI_REPLY_DELAY_MILLIS) return false;
    if (static_cast<uint32_t>(remaining - CLI_REPLY_DELAY_MILLIS)
        <= _radio->getProfileAirtime(packet->radio_profile, packet->getRawLength(), packet->tx_cr)) {
      return false;
    }
  }
  return mesh::Mesh::allowPacketTransmit(packet);
}
#endif

bool BaseChatMesh::sendFloodScoped(const ContactInfo& recipient, mesh::Packet* pkt, uint32_t delay_millis) {
  return sendFlood(pkt, delay_millis);
}
bool BaseChatMesh::sendFloodScoped(const mesh::GroupChannel& channel, mesh::Packet* pkt, uint32_t delay_millis) {
  return sendFlood(pkt, delay_millis);
}

// Share the value reset without replacing ContactInfo's assignment/RAII rules.
__attribute__((noinline))
void BaseChatMesh::resetContactValue(ContactInfo& contact) {
  contact = ContactInfo();
}

bool BaseChatMesh::initializeContactStorage() {
#if defined(ESP32_PLATFORM) && defined(BOARD_HAS_PSRAM)
  const int requested_capacity = MAX_CONTACTS + MAX_ANON_CONTACTS;
  if (contact_capacity >= requested_capacity) return true;

  ContactInfo* expanded_contacts = static_cast<ContactInfo*>(
      heap_caps_calloc(requested_capacity, sizeof(ContactInfo),
                       MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  ContactIndex* expanded_sort_array = static_cast<ContactIndex*>(
      heap_caps_calloc(requested_capacity, sizeof(ContactIndex),
                       MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  if (expanded_contacts == NULL || expanded_sort_array == NULL) {
    if (expanded_contacts != NULL) heap_caps_free(expanded_contacts);
    if (expanded_sort_array != NULL) heap_caps_free(expanded_sort_array);
    MESH_DEBUG_PRINTLN(
        "BaseChatMesh: PSRAM contact allocation failed; using %d slots",
        contact_capacity - MAX_ANON_CONTACTS);
    return false;
  }

#if MESH_CONTACT_CACHE
  for (int i = 0; i < requested_capacity; ++i) new (&expanded_contacts[i]) ContactInfo();
  for (int i = 0; i < num_contacts; ++i) {
    expanded_contacts[i] = contacts[i];
    onContactReferenceChanged(&contacts[i], &expanded_contacts[i]);
    resetContactValue(contacts[i]);
  }
#else
  memcpy(expanded_contacts, contacts, sizeof(ContactInfo) * num_contacts);
  for (int i = 0; i < num_contacts; ++i) {
    onContactReferenceChanged(&contacts[i], &expanded_contacts[i]);
  }
#endif
  contacts = expanded_contacts;
  sort_array = expanded_sort_array;
  contact_capacity = requested_capacity;
  MESH_DEBUG_PRINTLN("BaseChatMesh: allocated %d contact slots in PSRAM",
                     MAX_CONTACTS);
#endif
  return true;
}

mesh::Packet* BaseChatMesh::createSelfAdvert(const char* name) {
  uint8_t app_data[MAX_ADVERT_DATA_SIZE];
  uint8_t app_data_len;
  {
    AdvertDataBuilder builder(ADV_TYPE_CHAT, name);
    app_data_len = builder.encodeTo(app_data);
  }

  return createAdvert(self_id, app_data, app_data_len);
}

mesh::Packet* BaseChatMesh::createSelfAdvert(const char* name, double lat, double lon) {
  uint8_t app_data[MAX_ADVERT_DATA_SIZE];
  uint8_t app_data_len;
  {
    AdvertDataBuilder builder(ADV_TYPE_CHAT, name, lat, lon);
    app_data_len = builder.encodeTo(app_data);
  }

  return createAdvert(self_id, app_data, app_data_len);
}

uint8_t BaseChatMesh::getContactTxRadio(const mesh::Identity& peer) const {
  for (int i = MAX_ANON_CONTACTS; i < num_contacts; ++i) {
    if (peer.matches(contacts[i].id)) return contacts[i].tx_radio;
  }
  return mesh::RADIO_TX_AUTO;
}

bool BaseChatMesh::sendAckTo(const ContactInfo& dest, const uint8_t* ack_hash, uint8_t ack_len) {
  mesh::Packet* ack = createAck(ack_hash, ack_len);
  if (!ack) return false;
  ack->tx_radio = getContactTxRadio(dest.id);
  if (dest.out_path_len == OUT_PATH_UNKNOWN) {
    return sendFloodScoped(dest, ack, TXT_ACK_DELAY);
  }
  uint32_t delay = TXT_ACK_DELAY;
  if (getExtraAckTransmitCount() > 0) {
    mesh::Packet* extra = createMultiAck(ack_hash, ack_len, 1);
    if (extra) {
      extra->tx_radio = ack->tx_radio;
      if (sendDirect(extra, dest.getPath(), dest.out_path_len, delay)) delay += 300;
    }
  }
  return sendDirect(ack, dest.getPath(), dest.out_path_len, delay);
}

void BaseChatMesh::rememberDirectTextAck(const mesh::Packet& packet, const ContactInfo& sender,
                                         const uint8_t ack[6]) {
  auto& entry = recent_direct_acks[next_direct_ack];
  next_direct_ack = (next_direct_ack + 1) % (sizeof(recent_direct_acks) / sizeof(entry));
  packet.calculatePacketHash(entry.packet_hash);
  memcpy(entry.sender_prefix, sender.id.pub_key, sizeof(entry.sender_prefix));
  memcpy(entry.payload, ack, sizeof(entry.payload));
  // A relay that heard the original ACK must see the repeat as a fresh ACK.
  entry.payload[5] ^= 1;
  entry.expires_at = static_cast<uint32_t>(futureMillis(30000)) | 1U;
}

void BaseChatMesh::onDuplicateDirectText(const mesh::Packet& packet) {
  uint8_t hash[MAX_HASH_SIZE];
  packet.calculatePacketHash(hash);
  const uint32_t now = _ms->getMillis();
  for (auto& entry : recent_direct_acks) {
    if (!entry.expires_at || static_cast<int32_t>(entry.expires_at - now) <= 0
        || memcmp(entry.packet_hash, hash, sizeof(hash)) != 0) continue;
    auto* sender = lookupPersistentContactByPubKey(entry.sender_prefix, sizeof(entry.sender_prefix));
    if (sender && sender->type != ADV_TYPE_NONE
        && sendAckTo(*sender, entry.payload, sizeof(entry.payload))) {
      entry.expires_at = 0;  // At most one extra ACK per authenticated text.
    }
    return;
  }
}

static uint32_t contactClockBootstrapLimit(uint32_t current_time) {
  // A corrupt contact must not permanently move the clock into the far future.
  // Use the build year while the RTC is unset, and a rolling bound when a
  // long-lived installation already has a clock beyond that build horizon.
  constexpr const char* date = __DATE__;
  constexpr unsigned year = (date[7] - '0') * 1000 + (date[8] - '0') * 100
                          + (date[9] - '0') * 10 + (date[10] - '0') + 4;
  constexpr unsigned previous_year = year - 1;
  // Gregorian leap days before this year, minus the 477 before 1970.
  // Fold the build horizon at compile time instead of linking a calendar loop.
  constexpr uint64_t days = 365ULL * (year - 1970)
      + previous_year / 4 - previous_year / 100 + previous_year / 400 - 477;
  constexpr uint64_t build_limit = days * 86400ULL;
  constexpr uint32_t build_bound = build_limit < UINT32_MAX
      ? uint32_t(build_limit) : UINT32_MAX;
  constexpr uint32_t clock_window = 366UL * 86400UL;
  const uint32_t clock_bound = current_time > UINT32_MAX - clock_window
      ? UINT32_MAX : current_time + clock_window;
  return clock_bound > build_bound ? clock_bound : build_bound;
}

void BaseChatMesh::bootstrapRTCfromContacts() {
  const uint32_t current_time = getRTCClock()->getCurrentTime();
  const uint32_t max_time = contactClockBootstrapLimit(current_time);
  uint32_t latest = 0;
  for (int i = 0; i < num_contacts; i++) {
    if (contacts[i].lastmod > latest && contacts[i].lastmod < max_time) {
      latest = contacts[i].lastmod;
    }
  }
  if (latest != 0 && latest != UINT32_MAX) {
    const uint32_t contact_floor = latest + 1;
    if (contact_floor > current_time) {
      getRTCClock()->setCurrentTime(contact_floor);
    }
  }
}

ContactInfo* BaseChatMesh::allocateContactSlot(bool transient_only) {
  int oldest_idx = -1;
  uint32_t oldest_lastmod = 0xFFFFFFFF;
  if (transient_only) {
    // only allocate from first N
    for (int i = 0; i < MAX_ANON_CONTACTS; i++) {
      if (contacts[i].type == ADV_TYPE_NONE && contacts[i].lastmod < oldest_lastmod) {
        oldest_lastmod = contacts[i].lastmod;
        oldest_idx = i;
      }
    }
    if (oldest_idx >= 0) {
      // NOTE: do NOT call onContactOverwrite()
      onContactReferenceChanged(&contacts[oldest_idx], NULL);
      return &contacts[oldest_idx];
    }
  } else {
#if defined(ESP32_PLATFORM) && defined(BOARD_HAS_PSRAM)
    if (num_contacts < contact_capacity) {
#else
    if (num_contacts < MAX_ANON_CONTACTS+MAX_CONTACTS) {
#endif
      ContactInfo* allocated = &contacts[num_contacts++];
      contact_table_revision++;
      return allocated;
    } else if (shouldOverwriteWhenFull()) {
      // Find oldest non-favourite contact by oldest lastmod timestamp
      for (int i = MAX_ANON_CONTACTS; i < num_contacts; i++) {
        bool is_favourite = mesh::isFavoriteContact(contacts[i].flags);
        if (!is_favourite && contacts[i].lastmod < oldest_lastmod) {
          oldest_lastmod = contacts[i].lastmod;
          oldest_idx = i;
        }
      }
      if (oldest_idx >= 0) {
        if (!onContactOverwrite(contacts[oldest_idx])) {
          return NULL;
        }
        onContactReferenceChanged(&contacts[oldest_idx], NULL);
        contact_table_revision++;
        return &contacts[oldest_idx];
      }
    }
  }
  return NULL; // no space, no overwrite or all contacts are all favourites
}

void BaseChatMesh::populateContactFromAdvert(ContactInfo& ci, const mesh::Identity& id, const AdvertDataParser& parser, uint32_t timestamp) {
  resetContactValue(ci);
#if defined(NRF52_PLATFORM)
  ci.storage_slot = mesh::storage::CONTACT_SLOT_NONE;
#endif
  ci.id = id;
  ci.out_path_len = OUT_PATH_UNKNOWN;
  StrHelper::strncpy(ci.name, parser.getName(), sizeof(ci.name));
  ci.type = parser.getType();
  if (parser.hasLatLon()) {
    ci.gps_lat = parser.getIntLat();
    ci.gps_lon = parser.getIntLon();
  }
  ci.last_advert_timestamp = timestamp;
  ci.lastmod = getRTCClock()->getCurrentTime();
}

void BaseChatMesh::onAdvertRecv(mesh::Packet* packet, const mesh::Identity& id, uint32_t timestamp, const uint8_t* app_data, size_t app_data_len) {
  AdvertDataParser parser(app_data, app_data_len);
  if (!(parser.isValid() && parser.hasName())) {
    MESH_DEBUG_PRINTLN("onAdvertRecv: invalid app_data, or name is missing: len=%d", app_data_len);
    return;
  }
  if (parser.getType() == ADV_TYPE_NONE) {
    // This type is reserved for local temporary contacts.
    MESH_DEBUG_PRINTLN("onAdvertRecv: ignoring advert with type NONE");
    return;
  }
  if (!canMutateContacts()) {
    MESH_DEBUG_PRINTLN(
        "onAdvertRecv: contact store incomplete; ignoring contact mutation");
    return;
  }

  ContactInfo* from = lookupContactByPubKey(id.pub_key, PUB_KEY_SIZE);
  if (from && timestamp <= from->last_advert_timestamp) {
    MESH_DEBUG_PRINTLN("onAdvertRecv: Possible replay attack, name: %s", from->name);
    return;
  }

  // save a copy of raw advert packet (to support "Share..." function)
  int plen;
  {
    uint8_t save = packet->header;
    packet->header &= ~PH_ROUTE_MASK;
    packet->header |= ROUTE_TYPE_FLOOD;   // make sure transport codes are NOT saved
    plen = packet->writeTo(temp_buf);
    packet->header = save;
  }

  ContactInfo* transient = NULL;
  if (from && from->type == ADV_TYPE_NONE) {   // already in contacts, but from a temporary ANON_REQ ?
    transient = from; // preserve its references if filters/allocation refuse promotion
    from = NULL;  // do normal 'add' flow
  }

  bool is_new = false; // true = not in contacts[], false = exists in contacts[]
  if (from == NULL) {
    // An explicit local import already passed the normal advert signature
    // check. Discovery filters apply only to packets received over the air.
    const bool explicit_import = packet == _pendingLoopback;
    if (!explicit_import && !shouldAutoAddContactType(parser.getType())) {
      ContactInfo ci;
      populateContactFromAdvert(ci, id, parser, timestamp);
      onDiscoveredContact(ci, true, packet->path_len, packet->path);       // let UI know
      return;
    }

    // check hop limit for new contacts (0 = no limit, 1 = direct (0 hops), N = up to N-1 hops)
    uint8_t max_hops = getAutoAddMaxHops();
    if (!explicit_import && max_hops > 0 && packet->getPathHashCount() >= max_hops) {
      ContactInfo ci;
      populateContactFromAdvert(ci, id, parser, timestamp);
      onDiscoveredContact(ci, true, packet->path_len, packet->path);       // let UI know
      return;
    }

    from = allocateContactSlot();
    if (from == NULL) {
      ContactInfo ci;
      populateContactFromAdvert(ci, id, parser, timestamp);
      onDiscoveredContact(ci, true, packet->path_len, packet->path);
      onContactsFull();
      MESH_DEBUG_PRINTLN("onAdvertRecv: unable to allocate contact slot for new contact");
      return;
    }
    
    populateContactFromAdvert(*from, id, parser, timestamp);
    from->sync_since = 0;
    from->shared_secret_valid = false;
    is_new = true;
  }

  // update
  putBlobByKey(id.pub_key, PUB_KEY_SIZE, temp_buf, plen);
  StrHelper::strncpy(from->name, parser.getName(), sizeof(from->name));
  from->type = parser.getType();
  if (parser.hasLatLon()) {
    from->gps_lat = parser.getIntLat();
    from->gps_lon = parser.getIntLon();
  }
  from->last_advert_timestamp = timestamp;
  from->lastmod = getRTCClock()->getCurrentTime();
  if (transient != NULL) clearTransientContact(*transient, from);

  onDiscoveredContact(*from, is_new, packet->path_len, packet->path);       // let UI know
}

int BaseChatMesh::searchPeersByHash(const uint8_t* hash) {
  int n = 0;
  // A matching transient slot may have the same identity as an accepted contact.
  // Try persistent contacts first so the transient slot cannot swallow their DMs.
  int i = MAX_ANON_CONTACTS;
  for (int left = num_contacts; left > 0 && n < MAX_SEARCH_RESULTS; --left) {
    if (i >= num_contacts) i = 0;
    const ContactInfo& contact = contacts[i];
    // Empty anonymous slots must not consume matches or derive a null key.
    if (contact.id.isHashMatch(hash) && !contact.isEmptySlot()) {
      matching_peer_indexes[n++] = i;
    }
    ++i;
  }
  return n;
}

void BaseChatMesh::getPeerSharedSecret(uint8_t* dest_secret, int peer_idx) {
  int i = matching_peer_indexes[peer_idx];
  if (i >= 0 && i < num_contacts) {
    memcpy(dest_secret, contacts[i].getSharedSecret(self_id), PUB_KEY_SIZE);
  } else {
    MESH_DEBUG_PRINTLN("getPeerSharedSecret: Invalid peer idx: %d", i);
  }
}

void BaseChatMesh::onPeerDataRecv(mesh::Packet* packet, uint8_t type, int sender_idx, const uint8_t* secret, uint8_t* data, size_t len) {
  int i = matching_peer_indexes[sender_idx];
  if (i < 0 || i >= num_contacts) {
    MESH_DEBUG_PRINTLN("onPeerDataRecv: Invalid sender idx: %d", i);
    return;
  }

  ContactInfo& from = contacts[i];

  // A transient service peer is not an accepted chat contact.
  if (type == PAYLOAD_TYPE_TXT_MSG && from.type == ADV_TYPE_NONE) return;

  if (type == PAYLOAD_TYPE_TXT_MSG && len > 5) {
    uint32_t sender_timestamp;
    memcpy(&sender_timestamp, data, 4);  // timestamp (by sender's RTC clock - which could be wrong)
    uint8_t flags = data[4] >> 2;   // message attempt number, and other flags

    // len can be > original length, but 'text' will be padded with zeroes
    data[len] = 0; // need to make a C string again, with null terminator

    if (flags == TXT_TYPE_PLAIN) {
      if (canMutateContacts()) {
        from.lastmod = getRTCClock()->getCurrentTime(); // update last heard time
      }
      onMessageRecv(from, packet, sender_timestamp, (const char *) &data[5]);  // let UI know

      int text_len = strlen((char *)&data[5]);
      uint8_t ack_hash[6];    // calc truncated hash of the message timestamp + text + sender pub_key, to prove to sender that we got it
      mesh::Utils::sha256(ack_hash, 4, data, 5 + text_len, from.id.pub_key, PUB_KEY_SIZE);
      // NEW: append (potential) extended attempt byte (to make packethash unique)
      const size_t attempt_offset = 5 + text_len + 1;
      ack_hash[4] = attempt_offset < len ? data[attempt_offset] : 0;
      getRNG()->random(&ack_hash[5], 1);  // make 6th byte random

      if (packet->isRouteFlood()) {
        // let this sender know path TO here, so they can use sendDirect(), and ALSO encode the ACK
        mesh::Packet* path = createPathReturn(from.id, secret, packet->path, packet->path_len,
                                                PAYLOAD_TYPE_ACK, (uint8_t *) &ack_hash, 6);
        if (path) sendFloodScoped(from, path, TXT_ACK_DELAY);
      } else {
        rememberDirectTextAck(*packet, from, ack_hash);
        sendAckTo(from, ack_hash, 6);
      }
    } else if (flags == TXT_TYPE_CLI_DATA) {
      char *text = (char *)&data[5];
#if MESH_ENABLE_ZERO_HOP_CLI_RETRY
      const auto& pending = zero_hop_cli_retry;
      if (pending.retry && !pending.cancelled && len >= 8 && text[2] == '|'
          && memcmp(pending.prefix, text, sizeof(pending.prefix)) == 0
          && from.id.matches(pending.peer)) {
        cancelZeroHopCliRetry();
      }
#endif
      onCommandDataRecv(from, packet, sender_timestamp, text);  // let UI know
      // NOTE: no ack expected for CLI_DATA replies

      if (packet->isRouteFlood()) {
        // Let this sender learn a direct path without adding an ACK.
        mesh::Packet* path = createPathReturn(from.id, secret, packet->path,
                                              packet->path_len, 0, NULL, 0);
        if (path) sendFloodScoped(from, path);
      }
    } else if (flags == TXT_TYPE_CLI_COMMAND) {
      // Header, reflected CLI prefix, 160-byte reply text and terminator.
      uint8_t temp[169];
      char *command = (char *)&data[5];
      char *reply = (char *)&temp[5];
      *reply = 0;

      onCLICommandRecv(from, packet, sender_timestamp, command, reply);  // let UI know
      // NOTE: no ack expected for CLI_COMMAND replies

      int text_len = strlen(reply);
      if (text_len > 0) {
        uint32_t timestamp = getRTCClock()->getCurrentTimeUnique();
        if (timestamp == sender_timestamp) {
          // WORKAROUND: the two timestamps need to be different, in the CLI view
          timestamp++;
        }
        memcpy(temp, &timestamp, 4);
        temp[4] = (TXT_TYPE_CLI_DATA << 2);

        auto reply_pkt = createDatagram(PAYLOAD_TYPE_TXT_MSG, from.id, secret, temp, 5 + text_len);
        onCLIReplyPrepared(from, reply_pkt);
        bool queued = false;
        if (reply_pkt) {
          if (from.out_path_len == OUT_PATH_UNKNOWN) {
            queued = sendFloodScoped(from, reply_pkt, CLI_REPLY_DELAY_MILLIS);
          } else {
            queued = sendDirect(reply_pkt, from.getPath(), from.out_path_len, CLI_REPLY_DELAY_MILLIS);
          }
        }
        onCLIReplyQueued(from, reply_pkt, queued);
      } else onCLIReplyQueued(from, nullptr, false);
    } else if (flags == TXT_TYPE_SIGNED_PLAIN) {
      if (len < 9) return; // timestamp, flags and complete author prefix
      const uint32_t previous_sync_since = from.sync_since;
      const uint32_t previous_lastmod = from.lastmod;
      const bool mutate_contact = canMutateContacts();
      if (mutate_contact) {
        if (sender_timestamp > from.sync_since) {  // make sure 'sync_since' is up-to-date
          from.sync_since = sender_timestamp;
        }
        from.lastmod = getRTCClock()->getCurrentTime(); // update last heard time
      }
      // The accepted callback can persist the updated live contact. Rejected
      // admission must not persist it or report delivery; restore its cursor
      // so a subsequent keep-alive still requests this post.
      if (!onSignedMessageRecv(from, packet, sender_timestamp, &data[5], (const char *) &data[9])) {
        if (mutate_contact) {
          from.sync_since = previous_sync_since;
          from.lastmod = previous_lastmod;
        }
        return;
      }

      uint32_t ack_hash;    // calc truncated hash of the message timestamp + text + OUR pub_key, to prove to sender that we got it
      mesh::Utils::sha256((uint8_t *) &ack_hash, 4, data, 9 + strlen((char *)&data[9]), self_id.pub_key, PUB_KEY_SIZE);

      if (packet->isRouteFlood()) {
        // let this sender know path TO here, so they can use sendDirect(), and ALSO encode the ACK
        mesh::Packet* path = createPathReturn(from.id, secret, packet->path, packet->path_len,
                                                PAYLOAD_TYPE_ACK, (uint8_t *) &ack_hash, 4);
        if (path) sendFloodScoped(from, path, TXT_ACK_DELAY);
      } else {
        sendAckTo(from, (uint8_t *) &ack_hash);
      }
    } else {
      MESH_DEBUG_PRINTLN("onPeerDataRecv: unsupported message type: %u", (uint32_t) flags);
    }
  } else if (type == PAYLOAD_TYPE_REQ && len > 4) {
    uint32_t sender_timestamp;
    memcpy(&sender_timestamp, data, 4);
    uint8_t reply_len = onContactRequest(from, sender_timestamp, &data[4], len - 4, temp_buf);
    if (reply_len > 0) {
      if (packet->isRouteFlood()) {
        // let this sender know path TO here, so they can use sendDirect(), and ALSO encode the response
        mesh::Packet* path = createPathReturn(from.id, secret, packet->path, packet->path_len,
                                              PAYLOAD_TYPE_RESPONSE, temp_buf, reply_len);
        if (path) sendFloodScoped(from, path, SERVER_RESPONSE_DELAY);
      } else {
        mesh::Packet* reply = createDatagram(PAYLOAD_TYPE_RESPONSE, from.id, secret, temp_buf, reply_len);
        if (reply) {
          if (from.out_path_len != OUT_PATH_UNKNOWN) {  // we have an out_path, so send DIRECT
            sendDirect(reply, from.getPath(), from.out_path_len, SERVER_RESPONSE_DELAY);
          } else {
            sendFloodScoped(from, reply, SERVER_RESPONSE_DELAY);
          }
        }
      }
    }
  } else if (type == PAYLOAD_TYPE_RESPONSE && len > 0) {
    onContactResponse(from, data, len);
    if (packet->isRouteFlood() && from.out_path_len != OUT_PATH_UNKNOWN) {
      // we have direct path, but other node is still sending flood response, so maybe they didn't receive reciprocal path properly(?)
      handleReturnPathRetry(from, packet->path, packet->path_len);
    }
  }
}

bool BaseChatMesh::onPeerPathRecv(mesh::Packet* packet, int sender_idx, const uint8_t* secret, uint8_t* path, uint8_t path_len, uint8_t extra_type, uint8_t* extra, uint8_t extra_len) {
  int i = matching_peer_indexes[sender_idx];
  if (i < 0 || i >= num_contacts) {
    MESH_DEBUG_PRINTLN("onPeerPathRecv: Invalid sender idx: %d", i);
    return false;
  }

  ContactInfo& from = contacts[i];

  return onContactPathRecv(from, packet->path, packet->path_len, path, path_len, extra_type, extra, extra_len);
}

bool BaseChatMesh::onContactPathRecv(ContactInfo& from, uint8_t* in_path, uint8_t in_path_len, uint8_t* out_path, uint8_t out_path_len, uint8_t extra_type, uint8_t* extra, uint8_t extra_len) {
  // NOTE: default impl, we just replace the current 'out_path' regardless, whenever sender sends us a new out_path.
  // FUTURE: could store multiple out_paths per contact, and try to find which is the 'best'(?)
  if (canMutateContacts()) {
    if (!from.setPath(out_path, out_path_len)) return false;
    from.lastmod = getRTCClock()->getCurrentTime();

    onContactPathUpdated(from);
  }

  if (extra_type == PAYLOAD_TYPE_ACK && extra_len >= 4) {
    // also got an encoded ACK!
    ContactInfo* peer;
    if (processAck(extra, peer)) {
      txt_send_timeout = 0;   // matched one we're waiting for, cancel timeout timer
    }
  } else if (extra_type == PAYLOAD_TYPE_RESPONSE && extra_len > 0) {
    onContactResponse(from, extra, extra_len);
  }
  return true;  // send reciprocal path if necessary
}

void BaseChatMesh::onAckRecv(mesh::Packet* packet, uint32_t ack_crc) {
  ContactInfo* from;
  if (processAck((uint8_t *)&ack_crc, from)) {
    txt_send_timeout = 0;   // matched one we're waiting for, cancel timeout timer

    if (from != NULL && packet->isRouteFlood() && from->out_path_len != OUT_PATH_UNKNOWN) {
      // we have direct path, but other node is still sending flood, so maybe they didn't receive reciprocal path properly(?)
      handleReturnPathRetry(*from, packet->path, packet->path_len);
    }
    // Check the received route before marking, which replaces the header.
    packet->markDoNotRetransmit();   // ACK was for this node, so don't retransmit
  }
}

void BaseChatMesh::handleReturnPathRetry(const ContactInfo& contact, const uint8_t* path, uint8_t path_len) {
  // NOTE: simplest impl is just to re-send a reciprocal return path to sender (DIRECTLY)
  //        override this method in various firmwares, if there's a better strategy
  mesh::Packet* rpath = createPathReturn(contact.id, contact.getSharedSecret(self_id), path, path_len, 0, NULL, 0);
  if (rpath) sendDirect(rpath, contact.getPath(), contact.out_path_len, 3000);   // 3 second delay
}

#ifdef MAX_GROUP_CHANNELS
int BaseChatMesh::searchChannelsByHash(const uint8_t* hash, mesh::GroupChannel dest[], int max_matches) {
  int n = 0;
  for (int i = 0; i < MAX_GROUP_CHANNELS && n < max_matches; i++) {
    // Empty slots have an all-zero secret and can otherwise validate null-key
    // traffic as if it belonged to a configured local channel.
    if (channels[i].name[0] == 0) continue;
    if (channels[i].channel.hash[0] == hash[0]) {
      dest[n++] = channels[i].channel;
    }
  }
  return n;
}
#endif

void BaseChatMesh::onGroupDataRecv(mesh::Packet* packet, uint8_t type, const mesh::GroupChannel& channel, uint8_t* data, size_t len) {
  if (type == PAYLOAD_TYPE_GRP_TXT) {
    if (len < 5) {
      MESH_DEBUG_PRINTLN("onGroupDataRecv: dropping short group text payload len=%d", (uint32_t)len);
      return;
    }

    uint8_t txt_type = data[4];
    if ((txt_type >> 2) != 0) {
      MESH_DEBUG_PRINTLN("onGroupDataRecv: dropping unsupported group text type=%d", (uint32_t)txt_type);
      return;
    }

    uint32_t timestamp;
    memcpy(&timestamp, data, 4);

    // len can be > original length, but 'text' will be padded with zeroes
    data[len] = 0; // need to make a C string again, with null terminator

    // notify UI  of this new message
    onChannelMessageRecv(channel, packet, timestamp, (const char *) &data[5]);  // let UI know
  } else if (type == PAYLOAD_TYPE_GRP_DATA) {
    if (len < 3) {
      MESH_DEBUG_PRINTLN("onGroupDataRecv: dropping short group data payload len=%d", (uint32_t)len);
      return;
    }

    uint16_t data_type = ((uint16_t)data[0]) | (((uint16_t)data[1]) << 8);
    uint8_t data_len = data[2];
    size_t available_len = len - 3;

    if (data_len > available_len) {
      MESH_DEBUG_PRINTLN("onGroupDataRecv: dropping malformed group data type=%d len=%d available=%d",
                         (uint32_t)data_type, (uint32_t)data_len, (uint32_t)available_len);
      return;
    }

    onChannelDataRecv(channel, packet, data_type, &data[3], data_len);
  }
}

mesh::Packet* BaseChatMesh::composeMsgPacket(const ContactInfo& recipient, uint32_t timestamp, uint8_t attempt, const char *text, uint32_t& expected_ack) {
  int text_len = strlen(text);
  if (text_len > MAX_TEXT_LEN) return NULL;
  if (attempt > 3 && text_len > MAX_TEXT_LEN-2) return NULL;

  uint8_t temp[5+MAX_TEXT_LEN+1];
  memcpy(temp, &timestamp, 4);   // mostly an extra blob to help make packet_hash unique
  temp[4] = (attempt & 3);
  memcpy(&temp[5], text, text_len + 1);

  // calc expected ACK reply
  mesh::Utils::sha256((uint8_t *)&expected_ack, 4, temp, 5 + text_len, self_id.pub_key, PUB_KEY_SIZE);

  int len = 5 + text_len;
  if (attempt > 3) {
    temp[len++] = 0;  // null terminator
    temp[len++] = attempt;  // hide attempt number at tail end of payload
  }

  return createDatagram(PAYLOAD_TYPE_TXT_MSG, recipient.id, recipient.getSharedSecret(self_id), temp, len);
}

int BaseChatMesh::sendMessage(const ContactInfo& recipient, uint32_t timestamp, uint8_t attempt, const char* text,
                              uint32_t& expected_ack, uint32_t& est_timeout, uint8_t* packet_hash,
                              const uint8_t* replace_retry_key,
                              const uint8_t* message_retry_key,
                              uint32_t delay_millis) {
  mesh::Packet* pkt = composeMsgPacket(recipient, timestamp, attempt, text, expected_ack);
  if (pkt == NULL) return MSG_SEND_FAILED;
  if (packet_hash != NULL) {
    pkt->calculatePacketHash(packet_hash);
  }
  if (recipient.out_path_len != OUT_PATH_UNKNOWN
      && !mesh::Packet::isValidPathLen(recipient.out_path_len)) {
    releasePacket(pkt);
    expected_ack = 0;
    est_timeout = 0;
    return MSG_SEND_FAILED;
  }
  uint32_t t = getTransmitAirtime(pkt);

  int rc;
  bool sent;
  if (recipient.out_path_len == OUT_PATH_UNKNOWN) {
    sent = sendFloodScoped(recipient, pkt, delay_millis);
    est_timeout = delay_millis + calcFloodTimeoutMillisFor(t);
    rc = MSG_SEND_SENT_FLOOD;
  } else {
    sent = sendDirect(pkt, recipient.getPath(), recipient.out_path_len, delay_millis);
    est_timeout = delay_millis + calcDirectTimeoutMillisFor(t, recipient.out_path_len);
    rc = MSG_SEND_SENT_DIRECT;
  }
  if (!sent) {
    expected_ack = 0;
    est_timeout = 0;
    return MSG_SEND_FAILED;
  }
  if (replace_retry_key != NULL) {
    replaceActiveRetries(pkt, replace_retry_key);
  }
  if (message_retry_key != NULL) {
    replaceActiveMessageRetries(pkt, message_retry_key, timestamp);
  }
  txt_send_timeout = futureMillis(est_timeout);
  return rc;
}

int BaseChatMesh::sendMessageDetached(const ContactInfo& recipient,
                                     uint32_t timestamp, const char* text,
                                     uint32_t& expected_ack,
                                     uint32_t& est_timeout,
                                     uint8_t* packet_hash) {
  const unsigned long previous_timeout = txt_send_timeout;
  const int result = sendMessage(recipient, timestamp, 0, text, expected_ack,
                                 est_timeout, packet_hash);
  txt_send_timeout = previous_timeout;
  return result;
}

int BaseChatMesh::sendCommandData(const ContactInfo& recipient,
                                  uint32_t timestamp, uint8_t attempt,
                                  uint8_t txt_type, const char* text,
                                  uint32_t& est_timeout) {
  est_timeout = 0;
  int text_len = strlen(text);
  if (text_len > MAX_TEXT_LEN) return MSG_SEND_FAILED;

  uint8_t temp[5 + MAX_TEXT_LEN];
  memcpy(temp, &timestamp, 4);   // mostly an extra blob to help make packet_hash unique
  temp[4] = (attempt & 3) | (txt_type << 2);
  memcpy(&temp[5], text, text_len);

  // Observer repeaters validate all bytes after the command as text padding.
  auto pkt = createDatagram(PAYLOAD_TYPE_TXT_MSG, recipient.id,
                            recipient.getSharedSecret(self_id), temp, 5 + text_len);
  if (pkt == NULL) return MSG_SEND_FAILED;
  if (recipient.out_path_len != OUT_PATH_UNKNOWN
      && !mesh::Packet::isValidPathLen(recipient.out_path_len)) {
    releasePacket(pkt);
    return MSG_SEND_FAILED;
  }

  uint32_t t = getTransmitAirtime(pkt);
  const uint32_t base_timeout = recipient.out_path_len == OUT_PATH_UNKNOWN
      ? calcFloodTimeoutMillisFor(t)
      : calcDirectTimeoutMillisFor(t, recipient.out_path_len);
  if (!mesh::calculateRemoteCliTimeoutMillis(base_timeout, est_timeout)) {
    releasePacket(pkt);
    return MSG_SEND_FAILED;
  }

  int rc;
  bool sent;
  if (recipient.out_path_len == OUT_PATH_UNKNOWN) {
    sent = sendFloodScoped(recipient, pkt);
    rc = MSG_SEND_SENT_FLOOD;
  } else {
    sent = sendDirect(pkt, recipient.getPath(), recipient.out_path_len);
    rc = MSG_SEND_SENT_DIRECT;
  }
  if (!sent) {
    est_timeout = 0;
    return MSG_SEND_FAILED;
  }
#if MESH_ENABLE_ZERO_HOP_CLI_RETRY
  if (attempt == 0
      && (txt_type == TXT_TYPE_CLI_DATA || txt_type == TXT_TYPE_CLI_COMMAND)
      && !isAnyTempRadioActive() && recipient.type == ADV_TYPE_REPEATER
      && (recipient.out_path_len & 63) == 0 && text_len > 3
      && hasCliReplyPrefix(text)
      && (strncmp(text + 3, "get ", 4) == 0 || strcmp(text + 3, "ver") == 0)) {
    // Change the attempt without changing the cached request identity.
    temp[4] |= 1;
    if (armZeroHopCliRetry(recipient, pkt, text, temp, 5 + text_len)) {
      est_timeout = ZERO_HOP_CLI_BUDGET_MS;
    }
  }
#endif
  txt_send_timeout = futureMillis(est_timeout);
  return rc;
}

bool BaseChatMesh::sendGroupMessage(uint32_t timestamp, mesh::GroupChannel& channel, const char* sender_name, const char* text, int text_len) {
  if (text_len < 0) {
    MESH_DEBUG_PRINTLN("sendGroupMessage: invalid negative text_len=%d", text_len);
    return false;
  }

  uint8_t temp[5+MAX_TEXT_LEN+32];
  memcpy(temp, &timestamp, 4);   // mostly an extra blob to help make packet_hash unique
  temp[4] = 0;  // TXT_TYPE_PLAIN

  int prefix_len = sprintf((char *) &temp[5], "%s: ", sender_name);  // <sender>: <msg>
  char *ep = (char *) &temp[5] + prefix_len;

  if (text_len + prefix_len > MAX_TEXT_LEN) text_len = MAX_TEXT_LEN - prefix_len;
  memcpy(ep, text, text_len);
  ep[text_len] = 0;  // null terminator

  auto pkt = createGroupDatagram(PAYLOAD_TYPE_GRP_TXT, channel, temp, 5 + prefix_len + text_len);
  if (pkt) {
    return sendFloodScoped(channel, pkt);
  }
  return false;
}

bool BaseChatMesh::sendGroupData(mesh::GroupChannel& channel, uint8_t* path, uint8_t path_len, uint16_t data_type, const uint8_t* data, int data_len) {
  if (data_len < 0) {
    MESH_DEBUG_PRINTLN("sendGroupData: invalid negative data_len=%d", data_len);
    return false;
  }
  if (data_len > MAX_GROUP_DATA_LENGTH) {
    MESH_DEBUG_PRINTLN("sendGroupData: data_len=%d exceeds max=%d", data_len, MAX_GROUP_DATA_LENGTH);
    return false;
  }

  uint8_t temp[3 + MAX_GROUP_DATA_LENGTH];
  temp[0] = (uint8_t)(data_type & 0xFF);
  temp[1] = (uint8_t)(data_type >> 8);
  temp[2] = (uint8_t)data_len;
  if (data_len > 0) memcpy(&temp[3], data, data_len);

  auto pkt = createGroupDatagram(PAYLOAD_TYPE_GRP_DATA, channel, temp, 3 + data_len);
  if (pkt == NULL) {
    MESH_DEBUG_PRINTLN("sendGroupData: unable to create group datagram, data_len=%d", data_len);
    return false;
  }

  if (path_len == OUT_PATH_UNKNOWN) {
    return sendFloodScoped(channel, pkt);
  } else {
    return sendDirect(pkt, path, path_len);
  }
}

bool BaseChatMesh::shareContactZeroHop(const ContactInfo& contact) {
  int plen = getBlobByKey(contact.id.pub_key, PUB_KEY_SIZE, temp_buf);  // retrieve last raw advert packet
  if (plen == 0) return false;  // not found

  auto packet = obtainNewPacket();
  if (packet == NULL) return false;  // no Packets available

  // A cache read may be short or corrupt. Never share a partial packet or a
  // different identity that happens to occupy the same cache-key prefix.
  if (!packet->readFrom(temp_buf, plen)
      || packet->getPayloadType() != PAYLOAD_TYPE_ADVERT
      || packet->payload_len < PUB_KEY_SIZE + 4 + SIGNATURE_SIZE
      || packet->payload_len > PUB_KEY_SIZE + 4 + SIGNATURE_SIZE + MAX_ADVERT_DATA_SIZE
      || memcmp(packet->payload, contact.id.pub_key, PUB_KEY_SIZE) != 0) {
    releasePacket(packet);
    return false;
  }
  uint16_t codes[2];
  codes[0] = codes[1] = 0;   // { 0, 0 } means 'send this nowhere'
  sendZeroHop(packet, codes);
  return true;  // success
}

uint8_t BaseChatMesh::exportContact(const ContactInfo& contact, uint8_t dest_buf[]) {
  return getBlobByKey(contact.id.pub_key, PUB_KEY_SIZE, dest_buf);  // retrieve last raw advert packet
}

bool BaseChatMesh::importContact(const uint8_t src_buf[], uint8_t len) {
  // Do not replace an import awaiting validation or lose its packet allocation.
  if (_pendingLoopback != NULL || !canMutateContacts()) return false;
  auto pkt = obtainNewPacket();
  if (pkt) {
    if (pkt->readFrom(src_buf, len) && pkt->getPayloadType() == PAYLOAD_TYPE_ADVERT) {
      pkt->header &= ~PH_ROUTE_MASK;
      pkt->header |= ROUTE_TYPE_FLOOD;   // simulate it being received flood-mode
      getTables()->clear(pkt);  // remove packet hash from table, so we can receive/process it again
      _pendingLoopback = pkt;  // loop-back, as if received over radio
      return true;  // success
    } else {
      releasePacket(pkt);   // undo the obtainNewPacket()
    }
  }
  return false; // error
}

// Keep the identical request/login routing tail shared on flash-limited nodes.
__attribute__((noinline))
int BaseChatMesh::sendContactPacket(const ContactInfo& recipient, mesh::Packet* pkt, uint32_t& est_timeout) {
  if (pkt) {
    uint32_t t = getTransmitAirtime(pkt);
    if (recipient.out_path_len == OUT_PATH_UNKNOWN) {
      if (!sendFloodScoped(recipient, pkt)) return MSG_SEND_FAILED;
      est_timeout = calcFloodTimeoutMillisFor(t);
      return MSG_SEND_SENT_FLOOD;
    } else {
      if (!sendDirect(pkt, recipient.getPath(), recipient.out_path_len)) return MSG_SEND_FAILED;
      est_timeout = calcDirectTimeoutMillisFor(t, recipient.out_path_len);
      return MSG_SEND_SENT_DIRECT;
    }
  }
  return MSG_SEND_FAILED;
}

int BaseChatMesh::sendLogin(const ContactInfo& recipient, const char* password, uint32_t& est_timeout) {
  mesh::Packet* pkt;
  {
    int tlen;
    uint8_t temp[24];
    uint32_t now = getRTCClock()->getCurrentTimeUnique();
    memcpy(temp, &now, 4);   // mostly an extra blob to help make packet_hash unique
    if (recipient.type == ADV_TYPE_ROOM) {
      memcpy(&temp[4], &recipient.sync_since, 4);
      int len = strlen(password); if (len > 15) len = 15;  // max 15 chars currently
      memcpy(&temp[8], password, len);
      tlen = 8 + len;
    } else {
      int len = strlen(password); if (len > 15) len = 15;  // max 15 chars currently
      memcpy(&temp[4], password, len);
      tlen = 4 + len;
    }

    pkt = createAnonDatagram(PAYLOAD_TYPE_ANON_REQ, self_id, recipient.id, recipient.getSharedSecret(self_id), temp, tlen);
  }
  const int result = sendContactPacket(recipient, pkt, est_timeout);
  // A pending ACL save and the login timestamp write can take over 8 s
  // on SPIFFS, even on a zero-hop link. Keep longer radio estimates.
  if (result != MSG_SEND_FAILED && est_timeout < 10000U) est_timeout = 10000U;
  return result;
}

bool BaseChatMesh::allocateRequestTag(uint32_t& tag) {
  tag = getRTCClock()->getCurrentTimeUnique();
  return allowRequestTag(tag);
}

int BaseChatMesh::sendAnonReq(const ContactInfo& recipient, const uint8_t* data, uint8_t len, uint32_t& tag, uint32_t& est_timeout) {
  mesh::Packet* pkt;
  {
    uint8_t temp[MAX_PACKET_PAYLOAD];
    if (!allocateRequestTag(tag)) return MSG_SEND_FAILED;
    memcpy(temp, &tag, 4);   // tag to match later (also extra blob to help make packet_hash unique)
    memcpy(&temp[4], data, len);

    pkt = createAnonDatagram(PAYLOAD_TYPE_ANON_REQ, self_id, recipient.id, recipient.getSharedSecret(self_id), temp, 4 + len);
  }
  return sendContactPacket(recipient, pkt, est_timeout);
}

int  BaseChatMesh::sendRequest(const ContactInfo& recipient, const uint8_t* req_data, uint8_t data_len, uint32_t& tag, uint32_t& est_timeout) {
  if (data_len > MAX_PACKET_PAYLOAD - 16) return MSG_SEND_FAILED;

  mesh::Packet* pkt;
  {
    uint8_t temp[MAX_PACKET_PAYLOAD];
    if (!allocateRequestTag(tag)) return MSG_SEND_FAILED;
    memcpy(temp, &tag, 4);   // mostly an extra blob to help make packet_hash unique
    memcpy(&temp[4], req_data, data_len);

    pkt = createDatagram(PAYLOAD_TYPE_REQ, recipient.id, recipient.getSharedSecret(self_id), temp, 4 + data_len);
  }
  return sendContactPacket(recipient, pkt, est_timeout);
}

int  BaseChatMesh::sendRequest(const ContactInfo& recipient, uint8_t req_type, uint32_t& tag, uint32_t& est_timeout) {
  mesh::Packet* pkt;
  {
    uint8_t temp[13];
    if (!allocateRequestTag(tag)) return MSG_SEND_FAILED;
    memcpy(temp, &tag, 4);   // mostly an extra blob to help make packet_hash unique
    temp[4] = req_type;
    memset(&temp[5], 0, 4);  // reserved (possibly for 'since' param)
    getRNG()->random(&temp[9], 4);   // random blob to help make packet-hash unique

    pkt = createDatagram(PAYLOAD_TYPE_REQ, recipient.id, recipient.getSharedSecret(self_id), temp, sizeof(temp));
  }
  return sendContactPacket(recipient, pkt, est_timeout);
}

bool BaseChatMesh::startConnection(const ContactInfo& contact, uint16_t keep_alive_secs) {
  int use_idx = -1;
  for (int i = 0; i < MAX_CONNECTIONS; i++) {
    if (connections[i].keep_alive_millis == 0) {  // free slot?
      use_idx = i;
    } else if (connections[i].server_id.matches(contact.id)) {  // already in table?
      use_idx = i;
      break;
    }
  }
  if (use_idx < 0) {
    return false;   // table is full
  }
  connections[use_idx].server_id = contact.id;
  uint32_t interval = connections[use_idx].keep_alive_millis = ((uint32_t)keep_alive_secs)*1000;
  connections[use_idx].next_ping = futureMillis(interval);
  connections[use_idx].expected_ack = 0;
  connections[use_idx].last_activity = getRTCClock()->getCurrentTime();
  return true;  // success
}

void BaseChatMesh::stopConnection(const uint8_t* pub_key) {
  for (int i = 0; i < MAX_CONNECTIONS; i++) {
    if (connections[i].server_id.matches(pub_key)) {
      connections[i].keep_alive_millis = 0;  // mark slot as now free
      connections[i].next_ping = 0;
      connections[i].expected_ack = 0;
      connections[i].last_activity = 0;
      break;
    }
  }
}

bool BaseChatMesh::hasConnectionTo(const uint8_t* pub_key) {
  for (int i = 0; i < MAX_CONNECTIONS; i++) {
    if (connections[i].keep_alive_millis > 0 && connections[i].server_id.matches(pub_key)) return true;
  }
  return false;
}

void BaseChatMesh::markConnectionActive(const ContactInfo& contact) {
  for (int i = 0; i < MAX_CONNECTIONS; i++) {
    if (connections[i].keep_alive_millis > 0 && connections[i].server_id.matches(contact.id)) {
      connections[i].last_activity = getRTCClock()->getCurrentTime();

      // re-schedule next KEEP_ALIVE, now that we have heard from server
      connections[i].next_ping = futureMillis(connections[i].keep_alive_millis);
      break;
    }
  }
}

bool BaseChatMesh::checkConnectionsAck(const uint8_t* data, ContactInfo*& peer) {
  peer = NULL;
  for (int i = 0; i < MAX_CONNECTIONS; i++) {
    if (connections[i].keep_alive_millis > 0 && connections[i].expected_ack != 0
        && memcmp(&connections[i].expected_ack, data, 4) == 0) {
      // yes, got an ack for our keep_alive request!
      connections[i].expected_ack = 0;
      connections[i].last_activity = getRTCClock()->getCurrentTime();

      // re-schedule next KEEP_ALIVE, now that we have heard from server
      connections[i].next_ping = futureMillis(connections[i].keep_alive_millis);

      auto id = &connections[i].server_id;
      peer = lookupContactByPubKey(id->pub_key, PUB_KEY_SIZE);
      return true; // owned even if its contact was removed
    }
  }
  return false;  /// no match
}

void BaseChatMesh::checkConnections() {
  // scan connections[] table, send KEEP_ALIVE requests
  for (int i = 0; i < MAX_CONNECTIONS; i++) {
    if (connections[i].keep_alive_millis == 0) continue;  // unused slot

    uint32_t now = getRTCClock()->getCurrentTime();
    uint32_t expire_secs = (connections[i].keep_alive_millis / 1000) * 5 / 2;   // 2.5 x keep_alive interval
    if (now >= connections[i].last_activity + expire_secs) {
      // connection now lost
      connections[i].keep_alive_millis = 0;
      connections[i].next_ping = 0;
      connections[i].expected_ack = 0;
      connections[i].last_activity = 0;
      continue;
    }

    if (millisHasNowPassed(connections[i].next_ping)) {
      auto contact = lookupContactByPubKey(connections[i].server_id.pub_key, PUB_KEY_SIZE);
      if (contact == NULL) {
        MESH_DEBUG_PRINTLN("checkConnections(): Keep_alive contact not found!");
        continue;
      }
      if (contact->out_path_len == OUT_PATH_UNKNOWN) {
        MESH_DEBUG_PRINTLN("checkConnections(): Keep_alive contact, no out_path!");
        continue;
      }

      // send KEEP_ALIVE request
      uint8_t data[9];
      uint32_t now = getRTCClock()->getCurrentTimeUnique();
      memcpy(data, &now, 4);
      data[4] = REQ_TYPE_KEEP_ALIVE;
      memcpy(&data[5], &contact->sync_since, 4);
    
      // calc expected ACK reply
      mesh::Utils::sha256((uint8_t *)&connections[i].expected_ack, 4, data, 9, self_id.pub_key, PUB_KEY_SIZE);

      auto pkt = createDatagram(PAYLOAD_TYPE_REQ, contact->id, contact->getSharedSecret(self_id), data, 9);
      if (pkt) {
        sendDirect(pkt, contact->getPath(), contact->out_path_len);
      }
    
      // schedule next KEEP_ALIVE
      connections[i].next_ping = futureMillis(connections[i].keep_alive_millis);
    }
  }
}

void BaseChatMesh::resetPathTo(ContactInfo& recipient) {
  recipient.out_path_len = OUT_PATH_UNKNOWN;
}

static ContactInfo* table;  // pass via global :-(

static int cmp_contact_list_order(const void *a, const void *b) {
  int a_idx = *static_cast<const ContactIndex*>(a);
  int b_idx = *static_cast<const ContactIndex*>(b);
  return mesh::compareContactListOrder(
      table[a_idx].flags, table[a_idx].last_advert_timestamp,
      table[b_idx].flags, table[b_idx].last_advert_timestamp);
}

void BaseChatMesh::scanRecentContacts(int last_n, ContactVisitor* visitor) {
  for (int i = 0; i < num_contacts; i++) {  // sort the INDEXES into contacts[]
    sort_array[i] = i;
  }
  table = contacts; // pass via global *sigh* :-(
  mesh::sortSmallTable(sort_array, num_contacts, sizeof(sort_array[0]),
                       cmp_contact_list_order);

  if (last_n == 0) {
    last_n = num_contacts;   // scan ALL
  } else {
    if (last_n > num_contacts) last_n = num_contacts;
  }
  for (int i = 0; i < last_n; i++) {
    visitor->onContactVisit(contacts[sort_array[i]]);
  }
}

ContactInfo* BaseChatMesh::searchContactsByPrefix(const char* name_prefix) {
  int len = strlen(name_prefix);
  for (int i = 0; i < num_contacts; i++) {
    auto c = &contacts[i];
    if (c->name[0] != 0 && memcmp(c->name, name_prefix, len) == 0
        && !c->isEmptySlot()) return c;
  }
  return NULL;  // not found
}

// Keep the same empty-slot screening in each lookup without emitting three
// copies of the scan in flash-constrained Companion builds.
#if defined(__GNUC__) && !defined(__clang__)
__attribute__((noinline, noclone))
#else
__attribute__((noinline))
#endif
static ContactInfo* findContactByPubKey(ContactInfo* first, int count,
                                        const uint8_t* pub_key, int prefix_len) {
  for (; count-- > 0; ++first) {
    if (!first->isEmptySlot() && memcmp(first->id.pub_key, pub_key, prefix_len) == 0) {
      return first;
    }
  }
  return NULL;  // not found
}

ContactInfo* BaseChatMesh::lookupContactByPubKey(const uint8_t* pub_key, int prefix_len) {
  return findContactByPubKey(contacts, num_contacts, pub_key, prefix_len);
}

ContactInfo* BaseChatMesh::lookupTransientContactByPubKey(const uint8_t* pub_key, int prefix_len) {
  return findContactByPubKey(contacts, MAX_ANON_CONTACTS, pub_key, prefix_len);
}

ContactInfo* BaseChatMesh::lookupPersistentContactByPubKey(const uint8_t* pub_key, int prefix_len) {
  if (num_contacts <= MAX_ANON_CONTACTS) return NULL;
  return findContactByPubKey(contacts + MAX_ANON_CONTACTS,
                           num_contacts - MAX_ANON_CONTACTS, pub_key, prefix_len);
}

bool BaseChatMesh::isTransientContact(const ContactInfo& contact) const {
  for (int i = 0; i < MAX_ANON_CONTACTS; i++) {
    if (&contacts[i] == &contact) return true;
  }
  return false;
}

bool BaseChatMesh::clearTransientContact(ContactInfo& contact, ContactInfo* replacement) {
  if (!isTransientContact(contact)) return false;
  onContactReferenceChanged(&contact, replacement);
  resetContactValue(contact);
#if defined(NRF52_PLATFORM)
  contact.storage_slot = mesh::storage::CONTACT_SLOT_NONE;
#endif
  return true;
}

bool BaseChatMesh::addContact(const ContactInfo& contact) {
  ContactInfo* dest = allocateContactSlot(contact.type == ADV_TYPE_NONE);
  if (dest) {
    *dest = contact;
    dest->shared_secret_valid = false; // mark shared_secret as needing calculation
    return true;  // success
  }
  return false;
}

bool BaseChatMesh::removeContact(ContactInfo& contact) {
  // removeContact() is for stored contacts only. Match the exact live object so
  // duplicate keys cannot remove a transient prefix slot or a different record.
  int idx = MAX_ANON_CONTACTS;
  while (idx < num_contacts && &contacts[idx] != &contact) {
    idx++;
  }
  if (idx >= num_contacts) return false;   // not found

  // remove from contacts array
  onContactReferenceChanged(&contacts[idx], NULL);
  num_contacts--;
  while (idx < num_contacts) {
    contacts[idx] = contacts[idx + 1];
    onContactReferenceChanged(&contacts[idx + 1], &contacts[idx]);
    idx++;
  }
  resetContactValue(contacts[num_contacts]); // release the retired tail path
  contact_table_revision++;
  return true;  // Success
}

#ifdef MAX_GROUP_CHANNELS
#include <base64.hpp>

ChannelDetails* BaseChatMesh::addChannel(const char* name, const char* psk_base64) {
  if (num_channels < MAX_GROUP_CHANNELS) {
    auto dest = &channels[num_channels];

    memset(dest->channel.secret, 0, sizeof(dest->channel.secret));
    int len = decode_base64((unsigned char *) psk_base64, strlen(psk_base64), dest->channel.secret);
    if (len == 32 || len == 16) {
      mesh::Utils::sha256(dest->channel.hash, sizeof(dest->channel.hash), dest->channel.secret, len);
      StrHelper::strncpy(dest->name, name, sizeof(dest->name));
      num_channels++;
      return dest;
    }
  }
  return NULL;
}
bool BaseChatMesh::getChannel(int idx, ChannelDetails& dest) {
  if (idx >= 0 && idx < MAX_GROUP_CHANNELS) {
    dest = channels[idx];
    return true;
  }
  return false;
}
bool BaseChatMesh::setChannel(int idx, const ChannelDetails& src) {
  static uint8_t zeroes[] = { 0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0 };

  if (idx >= 0 && idx < MAX_GROUP_CHANNELS) {
    channels[idx] = src;
    if (memcmp(&src.channel.secret[16], zeroes, 16) == 0) {
      mesh::Utils::sha256(channels[idx].channel.hash, sizeof(channels[idx].channel.hash), src.channel.secret, 16);  // 128-bit key
    } else {
      mesh::Utils::sha256(channels[idx].channel.hash, sizeof(channels[idx].channel.hash), src.channel.secret, 32);  // 256-bit key
    }
    return true;
  }
  return false;
}
int BaseChatMesh::findChannelIdx(const mesh::GroupChannel& ch) {
  for (int i = 0; i < MAX_GROUP_CHANNELS; i++) {
    if (memcmp(ch.secret, channels[i].channel.secret, sizeof(ch.secret)) == 0) return i;
  }
  return -1;  // not found
}
#else
ChannelDetails* BaseChatMesh::addChannel(const char* name, const char* psk_base64) {
  return NULL;  // not supported
}
bool BaseChatMesh::getChannel(int idx, ChannelDetails& dest) {
  return false;
}
bool BaseChatMesh::setChannel(int idx, const ChannelDetails& src) {
  return false;
}
int BaseChatMesh::findChannelIdx(const mesh::GroupChannel& ch) {
  return -1;  // not found
}
#endif

bool BaseChatMesh::getContactByIdx(uint32_t idx, ContactInfo& contact) {
  if (idx >= num_contacts) return false;

  contact = contacts[idx];
  return true;
}

ContactsIterator BaseChatMesh::startContactsIterator() {
  return ContactsIterator(MAX_ANON_CONTACTS);   // start at offset, skip the anon entries
}

bool ContactsIterator::hasNext(const BaseChatMesh* mesh, ContactInfo& dest) {
  if (next_idx >= mesh->getTotalContactSlots()) return false;

  dest = mesh->contacts[next_idx++];
  return true;
}

void BaseChatMesh::loop() {
  Mesh::loop();

#if MESH_ENABLE_ZERO_HOP_CLI_RETRY
  const auto& pending = zero_hop_cli_retry;
  if (pending.retry && !pending.cancelled
      && static_cast<int32_t>(pending.deadline - _ms->getMillis()) <= 0) {
    cancelZeroHopCliRetry();
  }
#endif

  if (txt_send_timeout && millisHasNowPassed(txt_send_timeout)) {
    // failed to get an ACK
    onSendTimeout();
    txt_send_timeout = 0;
  }

  if (_pendingLoopback) {
    onRecvPacket(_pendingLoopback);  // loop-back, as if received over radio
    releasePacket(_pendingLoopback);   // undo the obtainNewPacket()
    _pendingLoopback = NULL;
  }
}
