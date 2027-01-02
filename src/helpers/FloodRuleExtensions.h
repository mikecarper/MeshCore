#pragma once

#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <Packet.h>
#include "AdvertDataLayout.h"
#include "AdvertSignature.h"
#include "FloodRuleTargets.h"
#include "TxtDataHelpers.h"
#include "FloodTextPattern.h"
#include "FloodGroupPlainText.h"

namespace mesh { class Utils; }

namespace FloodRuleExtensions {

enum Route : uint8_t { LegacyRoute, FloodRoute, DirectRoute, AnyRoute };
enum PathPosition : uint8_t { Prefix, Anywhere, Suffix, Exact };
// Values occupy FPF8 flag bits 6:4. Preserve existing src=0x20 and dst=0x40.
enum RateKey : uint8_t { Shared = 0, PerChannel = 1, Source = 2, AddressPair = 3, Destination = 4 };
static constexpr uint8_t MAX_BYTE_RATE = 15;
static constexpr char RATE_KEY_ERROR[] =
    "Err - rate=0-15/min, by=src|dst|pair for req/anon_req/response/path/txt_msg or by=channel for groups";
static constexpr char APP_ID_ERROR[] = "Err - appid needs type=grp_data and a channel key";

// Zero initialization retains every FPF7 default. Keep the old path's first
// nine bytes in its established field; only a fourth 3-byte ID needs a tail.
struct Fields {
  // RAM needs only one byte per bound. FPF7 still stores two-byte values;
  // decode and validate those before narrowing so corrupt high bytes fail.
  uint8_t min_payload;
  uint8_t max_payload;
  uint8_t route;
  uint8_t probability;
  uint8_t path_position : 5;
  uint8_t rate_key : 3;
  uint8_t disabled : 1;
  uint8_t advert : 1;
  uint8_t payload_set : 1;
  uint8_t fleet_owner : 3;  // 0 = local, 1..4 = numbered filter subscription
  uint8_t advtype_set : 1;  // Adverts and application IDs use disjoint payload types.
  uint8_t app_id_set : 1;  // Zero is a valid application ID.
  uint8_t path_tail[3];
  // Mutually exclusive with group content. Advert rows store the name and
  // uppercase origin key here, with space for a complete 32-byte key in hex.
  char sender[64];
  char text[2 * PUB_KEY_SIZE + 1];
  uint8_t battery_min;
  uint8_t battery_max_plus_one;  // Zero means no condition, including for legacy rows.
  uint16_t app_id;  // Holds the low advert type nibble when advtype_set.
};
static_assert(MAX_PACKET_PAYLOAD <= UINT8_MAX, "Extended rule payload bounds need one byte");
static_assert(sizeof(Fields) == 142, "Update the extended filter RAM budget");

template<typename Entry>
inline bool allowFleetRow(const Entry* entries, unsigned count, uint8_t row, uint8_t owner) {
  if (!entries || !row || row > count || !owner || owner > 4) return false;
  const auto& entry = entries[row - 1];
  return !entry.active || entry.extra.fleet_owner == owner;
}

inline bool hasFields(const Fields& fields) {
  return fields.fleet_owner || fields.min_payload || fields.max_payload || fields.route
      || fields.probability || fields.path_position || fields.disabled || fields.payload_set || fields.rate_key
      || fields.path_tail[0] || fields.path_tail[1] || fields.path_tail[2]
      || fields.sender[0] || fields.text[0] || fields.battery_max_plus_one || fields.app_id_set || fields.advtype_set;
}

inline bool sameFields(const Fields& left, const Fields& right) {
  return left.fleet_owner == right.fleet_owner && left.min_payload == right.min_payload && left.max_payload == right.max_payload
      && left.route == right.route && left.probability == right.probability
      && left.path_position == right.path_position && left.disabled == right.disabled
      && left.payload_set == right.payload_set && left.advert == right.advert && left.rate_key == right.rate_key
      && left.battery_min == right.battery_min && left.battery_max_plus_one == right.battery_max_plus_one
      && left.advtype_set == right.advtype_set && left.app_id_set == right.app_id_set && left.app_id == right.app_id
      && !memcmp(left.path_tail, right.path_tail, sizeof(left.path_tail))
      && !strcmp(left.sender, right.sender) && !strcmp(left.text, right.text);
}

template<typename Entry>
inline bool tableUsesExtensions(const Entry* entries, unsigned count) {
  for (unsigned i = 0; i < count; ++i)
    if (entries[i].active && (hasFields(entries[i].extra) || entries[i].path_hops > 3)) return true;
  return false;
}

inline bool contentRequested(const Fields& fields) {
  return !fields.advert && (fields.sender[0] || fields.text[0]);
}

inline const char* advertTypeName(unsigned type) {
  static const char* const names[] = {"none", "chat", "repeater", "room", "sensor"};
  return type <= ADV_TYPE_SENSOR ? names[type] : "?";
}

template <typename Equal>
inline void formatSelector(const Fields& fields, const char* field, Equal equal,
                           char* reply, size_t size) {
  if (fields.app_id_set && equal(field, "appid")) {
    snprintf(reply, size, "> 0x%04X", unsigned(fields.app_id));
    return;
  }
  const char* value = nullptr;
  if (fields.advert) {
    if (fields.advtype_set && equal(field, "advtype")) value = advertTypeName(fields.app_id);
    else if (equal(field, "name")) value = fields.sender;
    else if (equal(field, "pubkey")) value = fields.text;
  } else {
    if (equal(field, "n") || equal(field, "sender")) value = fields.sender;
    else if (equal(field, "x") || equal(field, "text")) value = fields.text;
  }
  if (value) snprintf(reply, size, "> %s", value);
  else snprintf(reply, size, "Err - field: %s", fields.advert ? "name|pubkey|advtype" : "sender/n|text/x");
}

inline int hexValue(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

inline bool advertPattern(const char* name) {
  return name[0] == '^' || !strncmp(name, "(?i)", 4);
}

inline bool validAdvertName(const char* name) {
  const size_t len = strlen(name);
  return advertPattern(name) ? strcmp(name, "(?i)") && mesh::flood::textPatternValid(name, len)
                             : len < MAX_ADVERT_DATA_SIZE;
}

inline bool validAdvertKey(const char* key) {
  const size_t len = strlen(key);
  if (!len || len > 2 * PUB_KEY_SIZE || (len & 1)) return false;
  for (size_t i = 0; i < len; ++i)
    if (hexValue(key[i]) < 0) return false;
  return true;
}

inline bool validFields(const Fields& fields) {
  if (!memchr(fields.sender, 0, sizeof(fields.sender))
      || !memchr(fields.text, 0, sizeof(fields.text))) return false;
  const bool selectors = fields.advert
      ? (fields.advtype_set || fields.sender[0] || fields.text[0]) && validAdvertName(fields.sender)
          && (!fields.text[0] || validAdvertKey(fields.text))
      : mesh::flood::textPatternValid(fields.sender, strlen(fields.sender))
          && mesh::flood::textPatternValid(fields.text, strlen(fields.text));
  return selectors && fields.fleet_owner <= 4 && fields.route <= AnyRoute && fields.probability <= 100
      && fields.path_position <= Exact && fields.rate_key <= Destination
      && (fields.advtype_set ? (fields.advert && !fields.app_id_set && fields.app_id <= ADV_TYPE_SENSOR)
          : fields.app_id_set ? !fields.advert && !contentRequested(fields) : !fields.app_id)
      && (!fields.rate_key || (!fields.advert && !fields.sender[0] && !fields.text[0]))
      && fields.battery_max_plus_one <= 101
      && (fields.battery_max_plus_one ? fields.battery_min < fields.battery_max_plus_one : !fields.battery_min)
      && fields.min_payload <= MAX_PACKET_PAYLOAD
      && fields.max_payload <= MAX_PACKET_PAYLOAD
      && (!fields.payload_set || fields.min_payload <= fields.max_payload);
}

template<typename Entry>
inline bool validRateKey(const Entry& entry) {
  if (!entry.extra.rate_key) return true;
  if (!entry.rate_limit_enabled || entry.rate_per_minute > MAX_BYTE_RATE) return false;
  const uint8_t type = entry.payload_type;
  if (entry.extra.rate_key == PerChannel)
    return type == PAYLOAD_TYPE_GRP_TXT || type == PAYLOAD_TYPE_GRP_DATA || type == 0xff;
  return type == PAYLOAD_TYPE_REQ || type == PAYLOAD_TYPE_ANON_REQ || type == PAYLOAD_TYPE_RESPONSE
      || type == PAYLOAD_TYPE_PATH || type == PAYLOAD_TYPE_TXT_MSG;
}

template<typename Entry>
inline bool validAppId(const Entry& entry) {
  return !entry.extra.app_id_set
      || (entry.payload_type == PAYLOAD_TYPE_GRP_DATA
          && (entry.channel_key_len == 16 || entry.channel_key_len == 32));
}

template<typename Entry>
inline bool validRuleFields(const Entry& entry) {
  if (!validFields(entry.extra) || !validRateKey(entry) || !validAppId(entry)) return false;
  if (entry.extra.advert && (entry.payload_type != PAYLOAD_TYPE_ADVERT || entry.channel_key_len)) return false;
  const bool path_valid = entry.path_hops == 0
      ? entry.path_hash_size <= 3 || entry.path_hash_size == 0x82
      : entry.path_hash_size >= 1 && entry.path_hash_size <= 3
          && entry.path_hops <= 4 && !entry.match_blacklisted_path;
  const bool content_valid = !contentRequested(entry.extra)
      || ((entry.channel_key_len == 16 || entry.channel_key_len == 32)
          && (entry.payload_type == 0xFF || entry.payload_type == PAYLOAD_TYPE_GRP_TXT));
  const bool flood_actions = FloodRuleTargets::scopeName(entry)[0] || FloodRuleTargets::regionName(entry)[0]
      || entry.retry_on_match || entry.scope_uses_slow_timing;
  return path_valid && content_valid && (!flood_actions
      || entry.extra.route == LegacyRoute || entry.extra.route == FloodRoute);
}

// Strip grouping quotes, preserving regex escapes and all quoted whitespace.
// Token pointers borrow this buffer; malformed input never reaches a setter.
inline int tokenize(char* buffer, char* tokens[], unsigned capacity) {
  char* read = buffer;
  char* write = buffer;
  unsigned count = 0;
  while (*read) {
    while (*read == ' ' || *read == '\t') ++read;
    if (!*read) break;
    if (count == capacity) return -1;
    tokens[count++] = write;
    char quote = 0;
    while (*read) {
      char c = *read++;
      if (c == '\\' && *read) {
        if (quote && (*read == quote || *read == '\\')) *write++ = *read++;
        else { *write++ = c; *write++ = *read++; }
      } else if (quote && c == quote) {
        quote = 0;
      } else if (!quote && (c == '"' || c == '\'')) {
        quote = c;
      } else if (!quote && (c == ' ' || c == '\t')) {
        break;
      } else {
        *write++ = c;
      }
    }
    if (quote) return -1;
    *write++ = 0;
  }
  return int(count);
}

inline bool unsignedValue(const char* text, uint16_t maximum, uint16_t& value) {
  if (!text || !*text) return false;
  uint32_t parsed = 0;
  do {
    if (*text < '0' || *text > '9') return false;
    parsed = parsed * 10U + uint8_t(*text++ - '0');
    if (parsed > maximum) return false;
  } while (*text);
  value = uint16_t(parsed);
  return true;
}

inline bool enabledValue(const char* value, uint8_t& disabled) {
  if (!strcmp(value, "on") || !strcmp(value, "1")) disabled = 0;
  else if (!strcmp(value, "off") || !strcmp(value, "0")) disabled = 1;
  else return false;
  return true;
}

inline bool parseRange(const char* value, uint16_t limit, uint16_t& minimum, uint16_t& maximum) {
  char range[20];
  if (strlen(value) >= sizeof(range)) return false;
  strcpy(range, value);
  char* separator = strchr(range, '-');
  char* plus = strchr(range, '+');
  if (separator) *separator++ = 0;
  if (plus) *plus = 0;
  if (!unsignedValue(range, limit, minimum)) return false;
  if (separator) return !plus && unsignedValue(separator, limit, maximum) && minimum <= maximum;
  maximum = plus ? limit : minimum;
  return !plus || !plus[1];
}

inline bool parseAppId(const char* value, uint16_t& id) {
  if (value[0] != '0' || (value[1] != 'x' && value[1] != 'X'))
    return unsignedValue(value, UINT16_MAX, id);
  value += 2;
  if (!*value || strlen(value) > 4) return false;
  uint16_t parsed = 0;
  while (*value) {
    const int digit = hexValue(*value++);
    if (digit < 0) return false;
    parsed = uint16_t((parsed << 4) | digit);
  }
  id = parsed;
  return true;
}

// Return 0 for an existing-parser token, 1 when handled, -1 on invalid input.
inline int parseToken(const char* token, Fields& fields, uint8_t& seen, char* reply) {
  const char* value = strchr(token, '=');
  if (!value) return 0;
  const size_t length = size_t(value++ - token);
  if (length == 7 && !strncmp(token, "advtype", 7)) {
    if (!fields.advtype_set && !fields.app_id_set && !(seen & 3)) {
      for (uint8_t i = 0; i <= ADV_TYPE_SENSOR; ++i) {
        if (!strcmp(value, advertTypeName(i))) {
          fields.advtype_set = fields.advert = 1;
          fields.app_id = i;
          return 1;
        }
      }
    }
    strcpy(reply, "Err - use advtype=none|chat|repeater|room|sensor once on adverts");
    return -1;
  }
  if (length == 5 && !strncmp(token, "appid", 5)) {
    if (fields.advtype_set || fields.app_id_set || !parseAppId(value, fields.app_id)) {
      strcpy(reply, "Err - use appid=0-65535 or 0x0000-0xFFFF once");
      return -1;
    }
    fields.app_id_set = 1;
    return 1;
  }
  if (length == 7 && !strncmp(token, "battery", 7)) {
    uint16_t minimum, maximum;
    if (fields.battery_max_plus_one || !parseRange(value, 100, minimum, maximum)) {
      strcpy(reply, "Err - use battery=N, N+, or N-M (0-100 percent) once");
      return -1;
    }
    fields.battery_min = uint8_t(minimum);
    fields.battery_max_plus_one = uint8_t(maximum + 1);
    return 1;
  }
  // Every explicit key is nonzero, so the value itself detects a duplicate.
  if (length == 2 && !strncmp(token, "by", 2)) {
    const RateKey key = !strcmp(value, "src") ? Source : !strcmp(value, "dst") ? Destination
        : !strcmp(value, "pair") ? AddressPair : !strcmp(value, "channel") ? PerChannel : Shared;
    if (fields.rate_key || !key) {
      strcpy(reply, "Err - use by=src|dst|pair|channel once");
      return -1;
    }
    fields.rate_key = key;
    return 1;
  }
  unsigned bit;
  if ((length == 6 && !strncmp(token, "sender", 6)) || (length == 1 && *token == 'n')) bit = 0;
  else if ((length == 4 && !strncmp(token, "text", 4)) || (length == 1 && *token == 'x')) bit = 1;
  else if ((length == 3 && !strncmp(token, "len", 3)) || (length == 1 && *token == 'l')) bit = 2;
  else if ((length == 5 && !strncmp(token, "route", 5)) || (length == 2 && !strncmp(token, "rt", 2))) bit = 3;
  else if ((length == 4 && !strncmp(token, "prob", 4)) || (length == 2 && !strncmp(token, "pr", 2))) bit = 4;
  else if ((length == 7 && !strncmp(token, "enabled", 7)) || (length == 1 && *token == 'e')) bit = 5;
  else if (length == 4 && !strncmp(token, "name", 4)) bit = 6;
  else if (length == 6 && !strncmp(token, "pubkey", 6)) bit = 7;
  else return 0;
  if ((bit >= 6 && (seen & 3)) || (bit <= 1 && fields.advert)) {
    strcpy(reply, "Err - name/pubkey cannot mix with sender/text");
    return -1;
  }
  if (seen & (1U << bit)) {
    strcpy(reply, "Err - duplicate rule parameter");
    return -1;
  }
  seen |= uint8_t(1U << bit);
  bool valid = true;
  if (bit <= 1) {
    valid = *value && strlen(value) < sizeof(fields.sender)
        && mesh::flood::textPatternValid(value, strlen(value));
    if (valid) strcpy(bit == 0 ? fields.sender : fields.text, value);
    else strcpy(reply, "Err - invalid pattern (maximum 63 bytes)");
  } else if (bit == 2) {
    uint16_t minimum, maximum;
    valid = parseRange(value, MAX_PACKET_PAYLOAD, minimum, maximum);
    if (valid) {
      fields.min_payload = uint8_t(minimum);
      fields.max_payload = uint8_t(maximum);
      fields.payload_set = 1;
    }
    if (!valid) strcpy(reply, "Err - len is N, N+, or N-M payload bytes");
  } else if (bit == 3) {
    if (!strcmp(value, "flood") || !strcmp(value, "f")) fields.route = FloodRoute;
    else if (!strcmp(value, "direct") || !strcmp(value, "d")) fields.route = DirectRoute;
    else if (!strcmp(value, "any") || !strcmp(value, "a")) fields.route = AnyRoute;
    else { valid = false; strcpy(reply, "Err - route is flood, direct, or any"); }
  } else if (bit == 4) {
    uint16_t probability;
    valid = unsignedValue(value, 100, probability) && probability != 0;
    if (valid) fields.probability = probability == 100 ? 0 : uint8_t(probability);
    else strcpy(reply, "Err - prob must be 1-100");
  } else if (bit == 5) {
    uint8_t disabled;
    valid = enabledValue(value, disabled);
    if (valid) fields.disabled = disabled;
    else strcpy(reply, "Err - enabled is on or off");
  } else if (bit == 6) {
    valid = *value && validAdvertName(value);
    if (valid) {
      fields.advert = 1;
      strcpy(fields.sender, value);
    } else strcpy(reply, "Err - invalid advert name or pattern");
  } else {
    valid = validAdvertKey(value);
    if (valid) {
      fields.advert = 1;
      size_t i = 0;
      for (; value[i]; ++i) fields.text[i] = "0123456789ABCDEF"[hexValue(value[i])];
      fields.text[i] = 0;
    } else strcpy(reply, "Err - pubkey needs 1-32 hex bytes");
  }
  return valid ? 1 : -1;
}

inline bool routeMatches(const Fields& fields, const mesh::Packet* packet, uint8_t context) {
  if (!packet) return false;
  if (fields.route == LegacyRoute) return context != 0 || packet->isRouteFlood();
  return fields.route == AnyRoute || (fields.route == FloodRoute ? packet->isRouteFlood() : packet->isRouteDirect());
}

inline bool hasRateKey(uint8_t key, const mesh::Packet* packet) {
  if (!packet) return false;
  const uint8_t type = packet->getPayloadType();
  // Even "any by=channel" must never treat a peer address as a channel hash.
  if (key == PerChannel)
    return (type == PAYLOAD_TYPE_GRP_TXT || type == PAYLOAD_TYPE_GRP_DATA)
        && packet->payload_len >= 1 + CIPHER_MAC_SIZE + CIPHER_BLOCK_SIZE;
  // ANON_REQ carries the whole sender key after the destination byte.
  return packet->payload_len >= (type == PAYLOAD_TYPE_ANON_REQ ? 1 + PUB_KEY_SIZE : 2);
}

inline bool matchesEnvelope(const Fields& fields, const mesh::Packet* packet, uint8_t context) {
  return packet && !fields.disabled && routeMatches(fields, packet, context)
      && (!fields.rate_key || hasRateKey(fields.rate_key, packet))
      && (!fields.payload_set || (packet->payload_len >= fields.min_payload
          && packet->payload_len <= fields.max_payload));
}

inline bool matchesProbability(const Fields& fields, uint32_t roll) {
  return fields.probability == 0 || fields.probability == 100
      || roll % 100U < fields.probability;
}

inline bool matchesBattery(const Fields& fields, uint8_t percentage) {
  return !fields.battery_max_plus_one
      || (percentage >= fields.battery_min && percentage < fields.battery_max_plus_one);
}

// A received packet can be evaluated during both timing and forwarding.
// Use one boot-randomized decision per payload/rule/admission phase, stable
// across path growth and scope rewrites. Repeated evaluation cannot reroll it.
template <typename PacketType>
inline uint32_t probabilityRoll(const PacketType* packet, uint32_t seed,
                                unsigned slot, uint8_t context) {
  uint32_t hash = 2166136261UL;
  const auto add = [&hash](uint8_t byte) { hash = (hash ^ byte) * 16777619UL; };
  for (unsigned i = 0; i < 4; ++i) add(uint8_t(seed >> (8 * i)));
  add(uint8_t(slot)); add(context);
  if (packet) {
    add(packet->getPayloadType());
    add(uint8_t(packet->payload_len)); add(uint8_t(packet->payload_len >> 8));
    const unsigned length = packet->payload_len <= MAX_PACKET_PAYLOAD
        ? packet->payload_len : MAX_PACKET_PAYLOAD;
    for (unsigned i = 0; i < length; ++i) add(packet->payload[i]);
  }
  hash ^= hash >> 16;
  hash *= 0x85ebca6bUL;
  hash ^= hash >> 13;
  hash *= 0xc2b2ae35UL;
  return hash ^ (hash >> 16);
}

inline bool parsePath(const char* value, uint8_t& width, uint8_t& hops,
                      uint8_t first[9], Fields& fields, bool prefix_legacy) {
  memset(first, 0, 9);
  memset(fields.path_tail, 0, sizeof(fields.path_tail));
  width = hops = 0;
  fields.path_position = prefix_legacy ? Prefix : Anywhere;
  if (!strcmp(value, "*")) { fields.path_position = Prefix; return true; }
  bool start = *value == '^';
  if (start) ++value;
  const size_t size = strlen(value);
  bool end = size && value[size - 1] == '$';
  const char* finish = value + size - (end ? 1 : 0);
  if (start || end) fields.path_position = start ? (end ? Exact : Prefix) : Suffix;
  uint8_t bytes[12] = {};
  while (value < finish) {
    const char* next = value;
    while (next < finish && *next != '>' && *next != ',') ++next;
    const size_t digits = size_t(next - value);
    if ((digits != 2 && digits != 4 && digits != 6) || hops >= 4
        || (width && digits != size_t(width) * 2)) return false;
    width = uint8_t(digits / 2);
    for (unsigned i = 0; i < width; ++i) {
      const int high = hexValue(value[i * 2]), low = hexValue(value[i * 2 + 1]);
      if (high < 0 || low < 0) return false;
      bytes[hops * width + i] = uint8_t((high << 4) | low);
    }
    ++hops;
    if (next == finish) break;
    value = next + 1;
    if (value == finish) return false;
  }
  if (!hops) return false;
  memcpy(first, bytes, 9);
  memcpy(fields.path_tail, bytes + 9, 3);
  return true;
}

inline bool pathMatches(const Fields& fields, const mesh::Packet* packet,
                        uint8_t width, uint8_t hops, const uint8_t first[9]) {
  if (!hops) return true; // Existing hash-width-only condition is checked separately.
  if (!packet || !packet->isRouteFlood() || packet->getPayloadType() == 9
      || width < 1 || width > 3 || width != packet->getPathHashSize()
      || hops > 4 || packet->getPathHashCount() < hops
      || unsigned(packet->getPathHashCount()) * width > MAX_PATH_SIZE) return false;
  const unsigned count = packet->getPathHashCount();
  if (fields.path_position == Exact && count != hops) return false;
  uint8_t wanted[12];
  memcpy(wanted, first, 9);
  memcpy(wanted + 9, fields.path_tail, 3);
  unsigned begin = fields.path_position == Suffix ? count - hops : 0;
  unsigned last = fields.path_position == Anywhere ? count - hops : begin;
  for (unsigned at = begin; at <= last; ++at)
    if (!memcmp(packet->path + at * width, wanted, hops * width)) return true;
  return false;
}

// Match only origin metadata, never the relay path or signature bytes.
// Normal mesh admission remains responsible for signature verification.
template <typename PacketType>
inline bool matchesAdvert(const Fields& fields, const PacketType* packet, uint32_t* work,
                          bool conservative, bool* budget_exceeded) {
  if (!packet || packet->getPayloadType() != PAYLOAD_TYPE_ADVERT
      || packet->payload_len < AdvertSignature::kHeaderLen
      || packet->payload_len > AdvertSignature::kHeaderLen + MAX_ADVERT_DATA_SIZE) return false;
  const uint8_t* app = packet->payload + AdvertSignature::kHeaderLen;
  const size_t size = packet->payload_len - AdvertSignature::kHeaderLen;
  if (!AdvertDataLayout::hasCompletePrefix(app, size)) return false;
  if (fields.advtype_set && (!size || (app[0] & 0x0F) != fields.app_id)) return false;
  for (size_t i = 0; fields.text[i]; i += 2) {
    if (packet->payload[i / 2] != hexValue(fields.text[i]) * 16 + hexValue(fields.text[i + 1]))
      return false;
  }
  if (!fields.sender[0]) return true;
  if (!size || !(app[0] & ADV_NAME_MASK)) return false;
  const size_t offset = AdvertDataLayout::prefixLength(app[0]);
  const uint8_t* name = app + offset;
  // AdvertDataParser exposes a C string, including for zero-padded names.
  size_t len = 0;
  while (len < size - offset && name[len]) ++len;
  if (!len) return false;
  if (!advertPattern(fields.sender))
    return len == strlen(fields.sender) && !memcmp(name, fields.sender, len);
  const auto result = mesh::flood::matchTextPattern(fields.sender, strlen(fields.sender),
      name, len, false, work);
  if (result == mesh::flood::PatternMatchResult::BudgetExceeded) {
    if (budget_exceeded) *budget_exceeded = true;
    return conservative;
  }
  return result == mesh::flood::PatternMatchResult::Match;
}

template <typename PacketType, typename Crypto = mesh::Utils>
inline bool matchesContent(const Fields& fields, const PacketType* packet,
                           const uint8_t* secret, uint8_t key_len,
                           uint32_t* work = nullptr, bool conservative = false,
                           bool* budget_exceeded = nullptr) {
  if (budget_exceeded) *budget_exceeded = false;
  if (fields.advert) return matchesAdvert(fields, packet, work, conservative, budget_exceeded);
  if (!contentRequested(fields)) return true;
  if (!packet || !secret || (key_len != 16 && key_len != 32)
      || packet->getPayloadType() != PAYLOAD_TYPE_GRP_TXT
      || packet->payload_len <= PATH_HASH_SIZE + CIPHER_MAC_SIZE) return false;
  uint8_t plain[MAX_PACKET_PAYLOAD];
  int size = Crypto::MACThenDecrypt(secret, plain,
      packet->payload + PATH_HASH_SIZE, packet->payload_len - PATH_HASH_SIZE);
  mesh::FloodGroupPlainText::View view;
  if (size <= 0 || !mesh::FloodGroupPlainText::parse(
          plain, size_t(size), TXT_TYPE_PLAIN, view)) return false;
  using mesh::flood::PatternMatchResult;
  if (fields.sender[0]) {
    if (!view.has_sender) return false;
    const auto result = mesh::flood::matchTextPattern(fields.sender, strlen(fields.sender),
        view.sender.data, view.sender.size, false, work);
    if (result == PatternMatchResult::BudgetExceeded) {
      if (budget_exceeded) *budget_exceeded = true;
      return conservative;
    }
    if (result != PatternMatchResult::Match) return false;
  }
  if (!fields.text[0]) return true;
  const auto result = mesh::flood::matchTextPattern(fields.text, strlen(fields.text),
      view.text.data, view.text.size, false, work);
  if (result == PatternMatchResult::BudgetExceeded && budget_exceeded)
    *budget_exceeded = true;
  return result == PatternMatchResult::Match
      || (result == PatternMatchResult::BudgetExceeded && conservative);
}

template <typename File>
bool readFields(File& file, Fields& fields) {
  memset(&fields, 0, sizeof(fields));
  auto read = [&file](void* out, size_t size) {
    return file.read(static_cast<uint8_t*>(out), size) == size;
  };
  uint16_t minimum = 0, maximum = 0;
  if (!read(&minimum, 2) || !read(&maximum, 2)
      || minimum > MAX_PACKET_PAYLOAD || maximum > MAX_PACKET_PAYLOAD) return false;
  fields.min_payload = uint8_t(minimum);
  fields.max_payload = uint8_t(maximum);
  // FPF8 flags: bit 7 tags adverts, bits 6:4 select the rate key, bit 3 tags advert type, bit 2
  // adds an application ID, bit 1 adds battery bounds and bit 0 disables a row.
  uint8_t payload_flag = 0, flags = 0, position = 0;
  uint8_t sender_size = 0, text_size = 0;
  if (!read(&fields.route, 1) || !read(&fields.probability, 1)
      || !read(&position, 1) || position > Exact || !read(&flags, 1) || ((flags & 8) && !(flags & 0x80))
      || !read(&payload_flag, 1)) return false;
  fields.path_position = position;
  fields.disabled = flags & 1;
  fields.advtype_set = (flags >> 3) & 1;
  fields.app_id_set = (flags >> 2) & 1;
  fields.advert = flags >> 7;
  fields.rate_key = (flags >> 4) & 7;
  if (payload_flag > 1) {
    if (payload_flag < 0xA2 || payload_flag > 0xA9) return false;
    fields.fleet_owner = (payload_flag - 0xA0) >> 1;
  }
  fields.payload_set = payload_flag & 1;
  return read(fields.path_tail, 3)
      && read(&sender_size, 1) && sender_size < sizeof(fields.sender)
      && read(fields.sender, sender_size) && !memchr(fields.sender, 0, sender_size)
      && read(&text_size, 1) && text_size < sizeof(fields.text)
      && read(fields.text, text_size) && !memchr(fields.text, 0, text_size)
      && (!(flags & 2) || (read(&fields.battery_min, 1) && read(&fields.battery_max_plus_one, 1)
                           && fields.battery_max_plus_one))
      && (!(fields.app_id_set || fields.advtype_set) || read(&fields.app_id, 2))
      && validFields(fields);
}

template <typename Writer>
bool writeFields(Writer& write, const Fields& fields) {
  const uint16_t minimum = fields.min_payload, maximum = fields.max_payload;
  const uint8_t position = fields.path_position;
  const uint8_t flags = fields.disabled | (fields.battery_max_plus_one ? 2 : 0)
      | (fields.app_id_set << 2) | (fields.advtype_set << 3) | (fields.rate_key << 4) | (fields.advert << 7);
  const uint8_t payload_flag = fields.payload_set | (fields.fleet_owner ? 0xA0 | (fields.fleet_owner << 1) : 0);
  uint8_t sender_size = uint8_t(strlen(fields.sender));
  uint8_t text_size = uint8_t(strlen(fields.text));
  return write(&minimum, 2) && write(&maximum, 2)
      && write(&fields.route, 1) && write(&fields.probability, 1)
      && write(&position, 1) && write(&flags, 1)
      && write(&payload_flag, 1)
      && write(fields.path_tail, 3)
      && write(&sender_size, 1) && write(fields.sender, sender_size)
      && write(&text_size, 1) && write(fields.text, text_size)
      && (!(flags & 2) || (write(&fields.battery_min, 1) && write(&fields.battery_max_plus_one, 1)))
      && (!(fields.app_id_set || fields.advtype_set) || write(&fields.app_id, 2));
}

template <typename Writer>
void appendQuoted(Writer& writer, const char* key, const char* value) {
  writer.append(" %s=\"", key);
  for (const char* p = value; *p; ++p) {
    if (*p == '"' || *p == '\\') writer.append("\\");
    writer.append("%c", *p);
  }
  writer.append("\"");
}

template <typename Writer>
void appendFields(Writer& writer, const Fields& fields, bool compact) {
  if (fields.advtype_set) writer.append(" advtype=%s", advertTypeName(fields.app_id));
  if (fields.app_id_set) writer.append(" appid=0x%04X", unsigned(fields.app_id));
  if (fields.rate_key) writer.append(" by=%s", fields.rate_key == Source ? "src"
      : fields.rate_key == Destination ? "dst" : fields.rate_key == AddressPair ? "pair" : "channel");
  if (fields.advert) {
    if (fields.sender[0]) appendQuoted(writer, "name", fields.sender);
    if (fields.text[0]) writer.append(" pubkey=%s", fields.text);
  } else {
    if (fields.sender[0]) appendQuoted(writer, compact ? "n" : "sender", fields.sender);
    if (fields.text[0]) appendQuoted(writer, compact ? "x" : "text", fields.text);
  }
  if (fields.payload_set) {
    const char* key = compact ? "l" : "len";
    if (fields.max_payload == fields.min_payload) writer.append(" %s=%u", key, unsigned(fields.min_payload));
    else if (fields.max_payload == MAX_PACKET_PAYLOAD) writer.append(" %s=%u+", key, unsigned(fields.min_payload));
    else writer.append(" %s=%u-%u", key, unsigned(fields.min_payload), unsigned(fields.max_payload));
  }
  if (fields.route) writer.append(" %s=%s", compact ? "rt" : "route",
      fields.route == FloodRoute ? (compact ? "f" : "flood")
      : fields.route == DirectRoute ? (compact ? "d" : "direct") : (compact ? "a" : "any"));
  if (fields.probability)
    writer.append(" %s=%u", compact ? "pr" : "prob", unsigned(fields.probability));
  if (fields.battery_max_plus_one)
    writer.append(" battery=%u-%u", unsigned(fields.battery_min), unsigned(fields.battery_max_plus_one - 1));
  if (fields.disabled) writer.append(" %s=off", compact ? "e" : "enabled");
}

template <typename Writer>
void appendPath(Writer& writer, const Fields& fields, uint8_t width,
                uint8_t hops, const uint8_t first[9], bool compact) {
  if (!hops) return;
  const bool legacy = fields.path_position == Prefix && hops <= 3;
  writer.append(" %s=", legacy ? (compact ? "p" : "prefix") : (compact ? "pa" : "path"));
  if (!legacy && (fields.path_position == Prefix || fields.path_position == Exact)) writer.append("^");
  uint8_t path[12];
  memcpy(path, first, 9); memcpy(path + 9, fields.path_tail, 3);
  for (unsigned i = 0; i < hops; ++i) {
    if (i) writer.append(legacy ? "," : ">");
    for (unsigned j = 0; j < width; ++j) writer.append("%02X", unsigned(path[i * width + j]));
  }
  if (fields.path_position == Suffix || fields.path_position == Exact) writer.append("$");
}

} // namespace FloodRuleExtensions
