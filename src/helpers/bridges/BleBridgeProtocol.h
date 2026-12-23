#pragma once

#include <Crypto.h>
#include <SHA256.h>
#include <stdint.h>
#include <string.h>

namespace mesh { namespace blebridge {

// One AD structure per transmission. Service Data - 128-bit UUID, in BLE byte
// order. This UUID identifies wire version 1. No company ID is borrowed.
constexpr uint8_t Service[] = {0x21, 0xe6, 0xd1, 0xb2, 0xbe, 0x18, 0x70, 0x56, 0x81,
                              0x23, 0x40, 0x7d, 0x2b, 0xd8, 0x7e, 0x19, 0xe9};
constexpr unsigned KeySize = 32;
constexpr unsigned TagSize = 16;
constexpr unsigned Chunk = 192;
constexpr unsigned Header = 1 + sizeof(Service) + 8 + 4 + 2;
constexpr unsigned FrameMax = Header + Chunk + TagSize;
constexpr unsigned PacketMax = 255;
static_assert(FrameMax <= 251 && PacketMax <= 2 * Chunk, "BLE extended advertising limits");

struct Frame {
  uint8_t size;
  uint8_t data[FrameMax];
};
struct Payload {
  uint8_t size;
  uint8_t data[PacketMax];
};

inline bool matches(const uint8_t* data, size_t len) {
  return data && len > Header + TagSize && len <= FrameMax &&
         data[0] == len - 1 && !memcmp(data + 1, Service, sizeof(Service));
}

inline void tag(const uint8_t* key, const uint8_t* data, size_t len, uint8_t* out) {
  SHA256 sha;
  sha.resetHMAC(key, KeySize);
  sha.update(data, len);
  sha.finalizeHMAC(key, KeySize, out, TagSize);
}

inline bool encode(const uint8_t* key, const uint8_t* session, uint32_t seq,
                   const Payload& p, unsigned part, Frame& out) {
  if (!seq || !p.size || part > 1 || part * Chunk >= p.size) return false;
  unsigned count = p.size - part * Chunk;
  if (count > Chunk) count = Chunk;
  uint8_t* d = out.data;
  out.size = Header + count + TagSize;
  d[0] = out.size - 1;
  memcpy(d + 1, Service, sizeof(Service));
  memcpy(d + 18, session, 8);
  for (unsigned i = 0; i < 4; ++i) d[26+i] = uint8_t(seq >> (8*i));
  d[30] = p.size;
  d[31] = part;
  memcpy(d + Header, p.data + part * Chunk, count);
  tag(key, d, Header + count, d + Header + count);
  return true;
}

enum class Result { Invalid, AuthFailed, Repeat, Partial, Complete };

// The radio serializes a sender's packets. Only authenticated frames can
// claim reassembly space. Keep a high-water mark across brief OTA pauses.
// The bounded replay window is in RAM and expires on eviction or reset.
class Receiver {
  struct Sender {
    uint8_t session[8];
    uint32_t high, used;
  } senders[12] = {};
  struct Pending {
    uint8_t id[12], mask;
    uint32_t when;
    Payload p;
  } pending[3] = {};

public:
  void discardPartial() { for (auto& entry : pending) entry.mask = 0; }

  void reset() {
    discardPartial();
    for (auto& sender : senders) sender.high = 0;
  }

  unsigned recentPeers(uint32_t now) const {
    unsigned count = 0;
    for (const auto& s : senders)
      if (s.high && now - s.used < 300000) ++count;
    return count;
  }

  Result receive(const uint8_t* key, const uint8_t* own, const Frame& f, uint32_t now, Payload& out) {
    const uint8_t* d = f.data;
    if (!matches(d, f.size)) return Result::Invalid;
    const unsigned total = d[30], part = d[31];
    if (part > 1 || total <= part * Chunk) return Result::Invalid;
    unsigned n = total - part * Chunk;
    if (n > Chunk) n = Chunk;
    if (f.size != Header + n + TagSize) return Result::Invalid;
    uint32_t seq = 0;
    for (unsigned i = 0; i < 4; ++i) seq |= uint32_t(d[26+i]) << (8*i);
    if (!seq) return Result::Invalid;
    uint8_t expected[TagSize];
    tag(key, d, Header + n, expected);
    if (!secure_compare(expected, d + Header + n, TagSize)) return Result::AuthFailed;
    if (!memcmp(own, d+18, 8)) return Result::Repeat;

    Sender* sender = nullptr;
    Sender* oldest = senders;
    for (auto& s : senders) {
      if (s.high && !memcmp(s.session, d+18, 8)) { sender = &s; break; }
      if (!s.high || (oldest->high && now-s.used > now-oldest->used)) oldest = &s;
    }
    if (sender && seq <= sender->high) return Result::Repeat;
    if (total > Chunk) {
      Pending* slot = nullptr;
      for (auto& entry : pending) {
        if (now - entry.when > 2000) entry.mask = 0;
        if (entry.mask && !memcmp(entry.id, d+18, 12)) { slot = &entry; break; }
        if (!entry.mask) slot = &entry;
      }
      if (!slot) return Result::Invalid;
      if (!slot->mask) {
        memcpy(slot->id, d+18, 12);
        slot->when = now;
        slot->p.size = total;
      }
      if (slot->p.size != total) return Result::Invalid;
      if (slot->mask & (1u << part)) return Result::Repeat;
      memcpy(slot->p.data + part * Chunk, d + Header, n);
      slot->mask |= 1u << part;
      if (slot->mask != 3) return Result::Partial;
      slot->mask = 0;
      out = slot->p;
    } else {
      out.size = total;
      memcpy(out.data, d + Header, total);
    }
    if (!sender) sender = oldest;
    memcpy(sender->session, d+18, 8);
    sender->high = seq;
    sender->used = now;
    return Result::Complete;
  }
};

}} // namespace mesh::blebridge
