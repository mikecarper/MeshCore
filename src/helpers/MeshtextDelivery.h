#pragma once

#include "MeshtextChat.h"
#include <string.h>

namespace mesh { namespace mt {

static constexpr uint32_t RelayExpiryMs = 60000;

inline bool relayableTextHeader(const uint8_t* bytes, size_t length) {
  return bytes && length > HeaderSize && length <= MaxFrameSize && (bytes[12] & 7)
      && (bytes[12] >> 5) >= (bytes[12] & 7) && bytes[14] == 0;
}

// Three retained chats and one metadata slot. Optional relays reuse a retained
// frame; no heap, packet-pool entry, key or additional payload buffer is needed.
struct PendingFrame {
  uint8_t bytes[MaxFrameSize] = {};
  uint8_t fingerprint[8] = {};
  bool relayed = false; // Occupies the existing padding before generation.
  uint32_t generation = 0, due = 0;
  uint16_t length = 0;
  uint8_t channel = 0, retries = 0;
  bool nodeinfo = false, sent = false, heard = false, cancelled = false;

  void clear() { length = 0; }
  // The caller has decoded public or configured channel text and checked the
  // header. Keep ciphertext and all other wire fields intact.
  void stageRelay(const uint8_t* raw, size_t size, uint8_t relay, uint32_t profile_generation,
                  uint32_t now, uint64_t airtime, uint32_t jitter_percent) {
    memcpy(bytes, raw, size);
    bytes[12] = (raw[12] & 0xf8) | ((raw[12] & 7) - 1);
    bytes[15] = relay;
    length = size;
    relayed = true;
    generation = profile_generation;
    const uint64_t delay = 5 * airtime + airtime * jitter_percent / 100;
    due = now + static_cast<uint32_t>(delay > 0x7fffffffULL ? 0x7fffffffULL : delay);
  }
  bool matchesEcho(const uint8_t* raw, size_t size) const {
    // The sender/id/channel/ciphertext are immutable. Only remaining hops
    // and next-hop/relay bytes may change. A copy at the original hop limit
    // is not evidence that another node forwarded the transmission.
    return !relayed && length && sent && raw && size == length && size > HeaderSize
        && memcmp(raw, bytes, 12) == 0 && raw[13] == bytes[13]
        && (raw[12] & 0xf8) == (bytes[12] & 0xf8)
        && (raw[12] & 7) < (bytes[12] & 7)
        && memcmp(raw + HeaderSize, bytes + HeaderSize, size - HeaderSize) == 0;
  }
  bool matchesRelayCopy(const uint8_t* raw, size_t size) const {
    // A planned relay already decremented remaining hops. Another relay at
    // that same or a lower remaining hop count makes ours redundant, even
    // before we transmit. Original-sender retries retain more hops and must
    // not cancel it. Preserve/check all immutable flags and ciphertext.
    return relayed && raw && length > HeaderSize && length <= sizeof(bytes)
        && size == length && memcmp(raw, bytes, 12) == 0 && raw[13] == bytes[13]
        && (raw[12] & 0xf8) == (bytes[12] & 0xf8)
        && (raw[12] & 7) <= (bytes[12] & 7)
        && memcmp(raw + HeaderSize, bytes + HeaderSize, size - HeaderSize) == 0;
  }
};

static constexpr unsigned DeliverySlots = 4;
static constexpr unsigned ChatDeliverySlots = DeliverySlots - 1;

// Text messages get at most 15 transmissions, including the original send.
// Lower saved flood retry counts still mean additional transmissions.
static constexpr uint8_t MaxMessageAttempts = 15;
constexpr uint8_t messageRetryLimit(uint8_t count) {
  return count < MaxMessageAttempts ? count : MaxMessageAttempts - 1;
}

} } // namespace mesh::mt
