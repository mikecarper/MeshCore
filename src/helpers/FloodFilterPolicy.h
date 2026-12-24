#pragma once

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include <Packet.h>
#include "FloodRuleExtensions.h"
#include "RegionNameUtils.h"

namespace FloodFilterPolicy {

static constexpr uint8_t BLACKLIST_ID_SIZE = 3;
static constexpr uint8_t SCOPE_PATH_LOW_MASK = 0x0C;
static constexpr uint8_t SCOPE_PATH_HIGH_FLAG = 0x40;
static constexpr uint8_t SCOPE_PATH_MASK =
    SCOPE_PATH_LOW_MASK | SCOPE_PATH_HIGH_FLAG;
static constexpr uint8_t SLOW_SCOPE_FLAG = 0x80;
static constexpr uint8_t SLOW_SCOPE_TX_DELAY_FACTOR = 2;
static constexpr float SLOW_SCOPE_RX_DELAY_MIN = 2.0f;
static constexpr uint32_t MAX_DISPATCH_DELAY = 0xFFFFFF;
static constexpr uint8_t SCOPE_PATH_NONE = 0;
static constexpr uint8_t SCOPE_PATH_BLACKLIST = 1;
static constexpr uint8_t SCOPE_PATH_BRIDGE_BUCKET_BASE = 2;
static constexpr uint8_t SCOPE_PATH_BRIDGE_BUCKET_COUNT = 6;
static constexpr uint8_t SCOPE_PATH_INVALID_BUCKET = 0xFF;
// FPF7 reserves the high bit of its stored channel-length byte for rule
// actions. The low six bits retain the channel matcher representation, so the
// row stays byte-compatible between generalized repeater and room engines.
static constexpr uint8_t STORED_RULE_RETRY_FLAG = 0x80;
static constexpr uint8_t STORED_RULE_RESERVED_FLAG = 0x40;
static constexpr uint8_t STORED_RULE_CHANNEL_LEN_MASK = 0x3F;
static constexpr uint8_t CHANNEL_HASH_ONLY_LEN = 1;
static constexpr uint8_t CHANNEL_KEY_128_LEN = 16;
static constexpr uint8_t CHANNEL_KEY_256_LEN = 32;

enum RuleIncomingScope : uint8_t {
  RULE_IN_ANY = 0,
  RULE_IN_NONE = 1,
  RULE_IN_SCOPED = 2,
  RULE_IN_ALLOWED = 3,
  RULE_IN_UNKNOWN = 4,
  RULE_IN_SCOPE = 5,
  RULE_IN_REGION = 6,
  RULE_IN_NOT_REGION = 7,
};

inline bool ruleUsesRegionList(uint8_t kind) {
  return kind == RULE_IN_REGION || kind == RULE_IN_NOT_REGION;
}

inline bool ruleRegionListContains(const char* list, const char* region_name) {
  if (!region_name) return false;
  const char* name = RegionNameUtils::canonical(region_name);
  const size_t name_len = strlen(name);
  for (const char* start = list; *start;) {
    const char* canonical = RegionNameUtils::canonical(start);
    const size_t len = strcspn(canonical, ",");
    if (len == name_len && memcmp(canonical, name, len) == 0) return true;
    const char* end = canonical + len;
    if (!*end) break;
    start = end + 1;
  }
  return false;
}

inline bool validRuleRegionList(const char* list, bool (*is_name_char)(uint8_t)) {
  for (const char* start = list;;) {
    const char* end = start;
    while (*end && *end != ',') {
      if (!is_name_char(static_cast<uint8_t>(*end))) return false;
      ++end;
    }
    if (end == RegionNameUtils::canonical(start)) return false;
    if (!*end) return true;
    start = end + 1;
  }
}

template <typename RegionMap, size_t Size>
bool parseRuleRegionList(RegionMap& regions, const char* list, char (&dest)[Size]) {
  dest[0] = 0;
  size_t used = 0;
  for (const char* start = list;;) {
    const size_t len = strcspn(start, ",");
    if (len == 0 || len >= Size) return false;
    char name[Size];
    memcpy(name, start, len);
    name[len] = 0;
    const auto* region = regions.findByNamePrefix(name);
    if (!region || region->isWildcard() || ruleRegionListContains(dest, region->name)) return false;
    const size_t region_len = strlen(region->name);
    if (used + (used != 0) + region_len >= Size) return false;
    if (used) dest[used++] = ',';
    memcpy(dest + used, region->name, region_len + 1);
    used += region_len;
    if (!start[len]) return true;
    start += len + 1;
  }
}

enum ChannelScopeGate {
  CHANNEL_SCOPE_USE_GLOBAL,
  CHANNEL_SCOPE_BYPASS,
  CHANNEL_SCOPE_REQUIRED_ALLOWED,
  CHANNEL_SCOPE_REQUIRED_REJECTED,
};

// Rules can be reordered/compacted in RAM without changing their identity.
// Compare configured fields explicitly: padding and live rate-window state
// must never decide whether an unnumbered setter reuses an existing slot.
template<typename Entry>
auto sameRuleExtras(const Entry& left, const Entry& right, int)
    -> decltype(left.extra, right.extra, bool()) {
  return FloodRuleExtensions::sameFields(left.extra, right.extra);
}
template<typename Entry>
bool sameRuleExtras(const Entry&, const Entry&, long) { return true; }

template<typename Entry>
bool sameRuleConfiguration(const Entry& left, const Entry& right) {
  return left.active == right.active
      && left.payload_type == right.payload_type
      && left.min_hops == right.min_hops
      && left.max_hops == right.max_hops
      && left.suspend_on_temp_radio == right.suspend_on_temp_radio
      && memcmp(FloodRuleTargets::scopeName(left), FloodRuleTargets::scopeName(right), sizeof(FloodRuleTargets::scopeName(left))) == 0
      && left.match_blacklisted_path == right.match_blacklisted_path
      && left.scope_uses_slow_timing == right.scope_uses_slow_timing
      && left.incoming_scope_kind == right.incoming_scope_kind
      && memcmp(left.incoming_scope_name, right.incoming_scope_name,
                sizeof(left.incoming_scope_name)) == 0
      && left.channel_key_len == right.channel_key_len
      && left.channel_hash == right.channel_hash
      && memcmp(left.channel_secret, right.channel_secret,
                sizeof(left.channel_secret)) == 0
      && memcmp(left.channel_name, right.channel_name, sizeof(left.channel_name)) == 0
      && left.path_hash_size == right.path_hash_size
      && left.path_hops == right.path_hops
      && memcmp(left.path, right.path, sizeof(left.path)) == 0
      && memcmp(FloodRuleTargets::regionName(left), FloodRuleTargets::regionName(right),
                sizeof(FloodRuleTargets::regionName(left))) == 0
      && left.drop_on_match == right.drop_on_match
      && left.rate_limit_enabled == right.rate_limit_enabled
      && left.rate_per_minute == right.rate_per_minute
      && left.priority == right.priority
      && left.stop_on_match == right.stop_on_match
      && left.retry_on_match == right.retry_on_match
      && left.transport_modes == right.transport_modes
      && sameRuleExtras(left, right, 0);
}

inline bool channelKeyLengthSupported(uint8_t key_len) {
  return key_len == 0 || key_len == CHANNEL_HASH_ONLY_LEN
      || key_len == CHANNEL_KEY_128_LEN
      || key_len == CHANNEL_KEY_256_LEN;
}

inline bool channelHashOnly(uint8_t key_len) {
  return key_len == CHANNEL_HASH_ONLY_LEN;
}

inline bool channelRequiresAuthentication(uint8_t key_len) {
  return key_len == CHANNEL_KEY_128_LEN
      || key_len == CHANNEL_KEY_256_LEN;
}

// First 16 bytes of SHA256("MeshMapper/GRP_DATA/v1"). This is a separate
// public channel from either #meshmapper or #wardriving.
static constexpr uint8_t MESH_MAPPER_KEY[] = {
    0x30, 0x1b, 0xb0, 0xcf, 0x9a, 0x14, 0x50, 0xc2,
    0xe8, 0x1c, 0x43, 0xcc, 0x66, 0xa7, 0x5f, 0x93};

// Numeric rule priority remains the primary ordering control. At an equal
// priority, prefer a narrower channel identity so an authenticated exception
// can stop a colliding raw-hash rule regardless of their slot order.
inline uint8_t channelMatcherSpecificity(uint8_t key_len) {
  if (channelRequiresAuthentication(key_len)) return 2;
  if (channelHashOnly(key_len)) return 1;
  return 0;
}

inline uint8_t encodeStoredRuleChannel(uint8_t key_len,
                                       bool retry_on_match) {
  return (uint8_t)(key_len
      | (retry_on_match ? STORED_RULE_RETRY_FLAG : 0));
}

inline bool decodeStoredRuleChannel(uint8_t stored, uint8_t& key_len,
                                    bool& retry_on_match) {
  if ((stored & STORED_RULE_RESERVED_FLAG) != 0) return false;
  key_len = stored & STORED_RULE_CHANNEL_LEN_MASK;
  retry_on_match = (stored & STORED_RULE_RETRY_FLAG) != 0;
  return channelKeyLengthSupported(key_len);
}

// FPF7's active byte keeps bit 0 as the active flag. Bits 1/2 select bridge
// and radio crossover admission. A zero mode retains legacy radio forwarding.
// Row length and all channel-key encodings remain unchanged.
enum RuleMode : uint8_t {
  RULE_MODE_RADIO = 0,
  RULE_MODE_BRIDGE = 2,
  RULE_MODE_CROSS = 4,
};

inline uint8_t encodeStoredRuleActive(bool active, uint8_t modes) {
  return active ? (uint8_t)(1 | modes) : 0;
}

inline bool decodeStoredRuleActive(uint8_t stored, bool& active, uint8_t& modes) {
  if ((stored & ~7U) != 0 || (stored != 0 && (stored & 1U) == 0)) return false;
  active = (stored & 1U) != 0;
  modes = stored & 6U;
  return true;
}

inline const char* ruleModeName(uint8_t modes) {
  switch (modes) {
    case RULE_MODE_RADIO: return "radio";
    case RULE_MODE_BRIDGE: return "bridge";
    case RULE_MODE_CROSS: return "cross";
    default: return "bridge,cross";
  }
}

inline const char* compactRuleModeName(uint8_t modes) {
  switch (modes) {
    case RULE_MODE_RADIO: return "r";
    case RULE_MODE_BRIDGE: return "b";
    case RULE_MODE_CROSS: return "c";
    default: return "bc";
  }
}

inline bool parseRuleModes(const char* text, uint8_t& modes) {
  if (!text) return false;
  // Fold only the bounded selector, leaving public channel names untouched.
  char value[16];
  size_t len = strlen(text);
  if (len >= sizeof(value)) return false;
  for (size_t i = 0; i <= len; i++) {
    char c = text[i];
    value[i] = c >= 'A' && c <= 'Z' ? c + ('a' - 'A') : c;
  }
  if (strcmp(value, "radio") == 0 || strcmp(value, "r") == 0) modes = RULE_MODE_RADIO;
  else if (strcmp(value, "bridge") == 0 || strcmp(value, "b") == 0) modes = RULE_MODE_BRIDGE;
  else if (strcmp(value, "cross") == 0 || strcmp(value, "c") == 0) modes = RULE_MODE_CROSS;
  else if (strcmp(value, "bridge,cross") == 0 || strcmp(value, "cross,bridge") == 0
      || strcmp(value, "bc") == 0 || strcmp(value, "cb") == 0
      || strcmp(value, "b,c") == 0 || strcmp(value, "c,b") == 0)
    modes = RULE_MODE_BRIDGE | RULE_MODE_CROSS;
  else return false;
  return true;
}

// These are separate admission phases. A transport rule cannot suppress
// ordinary LoRa forwarding, nor can a radio stop rule bypass a transport deny.
inline bool ruleModeMatches(uint8_t modes, uint8_t context,
                            const mesh::Packet* packet, uint8_t route = 0) {
  return packet && (modes == RULE_MODE_RADIO ? context == RULE_MODE_RADIO
      : (modes & context) != 0)
      && (route != 0 || context != RULE_MODE_RADIO || packet->isRouteFlood());
}

inline bool transportActionsSupported(uint8_t modes, bool scope_action,
                                      bool retry_action, bool slow_timing) {
  return modes == RULE_MODE_RADIO || (!scope_action && !retry_action && !slow_timing);
}

inline int channelHashNibble(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

inline bool channelHashPrefixEqual(const char* text, const char* prefix) {
  if (text == NULL || prefix == NULL) return false;
  while (*prefix != 0) {
    char left = *text++;
    char right = *prefix++;
    if (left >= 'A' && left <= 'Z') left += 'a' - 'A';
    if (right >= 'A' && right <= 'Z') right += 'a' - 'A';
    if (left != right) return false;
  }
  return true;
}

// Accept an explicit hash:XX spelling, the short:XX alias, or a bare byte.
// Callers always format the canonical spelling as hash:XX.
inline bool parseChannelHashMatcher(const char* text, uint8_t& channel_hash) {
  if (text == NULL) return false;
  const char* hex = text;
  if (channelHashPrefixEqual(text, "hash:")) {
    hex += 5;
  } else if (channelHashPrefixEqual(text, "short:")) {
    hex += 6;
  }
  if (hex[0] == 0 || hex[1] == 0 || hex[2] != 0) return false;
  int high = channelHashNibble(hex[0]);
  int low = channelHashNibble(hex[1]);
  if (high < 0 || low < 0) return false;
  channel_hash = (uint8_t)((high << 4) | low);
  return true;
}

// Persist only through the highest occupied forward-rule slot.  The on-disk
// formats are dense, so inactive holes before that slot must remain present,
// while the usually-large inactive tail need not consume LittleFS space.
// `empty_forward_phase` deliberately wins over the live table for atomic
// phase-clearing transactions.
template<typename Entry>
inline uint8_t forwardPersistenceCount(const Entry entries[],
                                       uint8_t slot_count,
                                       bool empty_forward_phase) {
  if (empty_forward_phase || entries == NULL) return 0;
  while (slot_count > 0 && !entries[slot_count - 1].active) slot_count--;
  return slot_count;
}

inline bool forwardPersistenceCountSupported(uint8_t count,
                                             uint8_t slot_count) {
  return count <= slot_count;
}

inline ChannelScopeGate channelScopeGate(bool table_active,
                                         bool is_group_channel_packet,
                                         bool channel_requires_scope,
                                         bool incoming_is_scoped,
                                         bool incoming_region_allowed) {
  if (!table_active || !is_group_channel_packet) {
    return CHANNEL_SCOPE_USE_GLOBAL;
  }
  if (!channel_requires_scope) return CHANNEL_SCOPE_BYPASS;
  return incoming_is_scoped && incoming_region_allowed
      ? CHANNEL_SCOPE_REQUIRED_ALLOWED
      : CHANNEL_SCOPE_REQUIRED_REJECTED;
}

inline uint8_t encodeScopeSelector(uint8_t selector, bool slow,
                                   uint8_t path_selector = SCOPE_PATH_NONE) {
  uint8_t stored = selector;
  if (slow) stored |= SLOW_SCOPE_FLAG;
  if (path_selector == SCOPE_PATH_BLACKLIST) {
    stored |= SCOPE_PATH_HIGH_FLAG;
  } else if (path_selector >= SCOPE_PATH_BRIDGE_BUCKET_BASE
      && path_selector < SCOPE_PATH_BRIDGE_BUCKET_BASE
          + SCOPE_PATH_BRIDGE_BUCKET_COUNT) {
    uint8_t bucket =
        (uint8_t)(path_selector - SCOPE_PATH_BRIDGE_BUCKET_BASE);
    stored |= (uint8_t)(((bucket % 3U) + 1U) << 2);
    if (bucket >= 3U) stored |= SCOPE_PATH_HIGH_FLAG;
  }
  return stored;
}

inline uint8_t scopeSelectorValue(uint8_t stored_selector) {
  return stored_selector
      & (uint8_t)~(SLOW_SCOPE_FLAG | SCOPE_PATH_MASK);
}

// Regionless channel-scope rows use alternate base selector values so the
// existing 16-bit target field can hold a one-based direct-scope table index.
// Region-backed rows retain their original on-disk selector values.
static constexpr uint8_t CHANNEL_SCOPE_DIRECT_KEY_128 = 17;
static constexpr uint8_t CHANNEL_SCOPE_DIRECT_KEY_256 = 18;
static constexpr uint8_t CHANNEL_SCOPE_DIRECT_TXT_ANY = 33;
static constexpr uint8_t CHANNEL_SCOPE_DIRECT_LOGIN_ANY = 34;
static constexpr uint8_t CHANNEL_SCOPE_DIRECT_OTHER_ANY = 35;
static constexpr uint8_t CHANNEL_SCOPE_INVALID_SELECTOR = 0xFF;

inline uint8_t encodeChannelScopeTargetSelector(uint8_t match_selector,
                                                bool direct_target) {
  if (!direct_target) return match_selector;
  if (match_selector <= 2) {
    return (uint8_t)(CHANNEL_SCOPE_DIRECT_TXT_ANY + match_selector);
  }
  if (match_selector == 16 || match_selector == 32) {
    return (uint8_t)(16 + match_selector / 16);
  }
  return CHANNEL_SCOPE_INVALID_SELECTOR;
}

inline bool channelScopeUsesDirectTarget(uint8_t stored_selector) {
  uint8_t selector = scopeSelectorValue(stored_selector);
  return (selector >= CHANNEL_SCOPE_DIRECT_KEY_128
          && selector <= CHANNEL_SCOPE_DIRECT_KEY_256)
      || (selector >= CHANNEL_SCOPE_DIRECT_TXT_ANY
          && selector <= CHANNEL_SCOPE_DIRECT_OTHER_ANY);
}

inline uint8_t channelScopeMatchSelectorValue(uint8_t stored_selector) {
  uint8_t selector = scopeSelectorValue(stored_selector);
  if (selector >= CHANNEL_SCOPE_DIRECT_KEY_128
      && selector <= CHANNEL_SCOPE_DIRECT_KEY_256) {
    return (uint8_t)((selector - 16) * 16);
  }
  if (selector >= CHANNEL_SCOPE_DIRECT_TXT_ANY
      && selector <= CHANNEL_SCOPE_DIRECT_OTHER_ANY) {
    return (uint8_t)(selector - CHANNEL_SCOPE_DIRECT_TXT_ANY);
  }
  return selector;
}

inline bool scopeUsesSlowTiming(uint8_t stored_selector) {
  return (stored_selector & SLOW_SCOPE_FLAG) != 0;
}

inline uint8_t scopePathSelectorValue(uint8_t stored_selector) {
  uint8_t low = (uint8_t)((stored_selector & SCOPE_PATH_LOW_MASK) >> 2);
  bool high = (stored_selector & SCOPE_PATH_HIGH_FLAG) != 0;
  if (low == 0) return high ? SCOPE_PATH_BLACKLIST : SCOPE_PATH_NONE;
  uint8_t bucket = (uint8_t)(low - 1U + (high ? 3U : 0U));
  return (uint8_t)(SCOPE_PATH_BRIDGE_BUCKET_BASE + bucket);
}

inline bool scopeRequiresPath(uint8_t stored_selector) {
  return scopePathSelectorValue(stored_selector) != SCOPE_PATH_NONE;
}

inline bool scopeRequiresBlacklistPath(uint8_t stored_selector) {
  return scopePathSelectorValue(stored_selector) == SCOPE_PATH_BLACKLIST;
}

inline uint8_t scopeBridgeBucketIndex(uint8_t stored_selector) {
  uint8_t path_selector = scopePathSelectorValue(stored_selector);
  if (path_selector < SCOPE_PATH_BRIDGE_BUCKET_BASE
      || path_selector >= SCOPE_PATH_BRIDGE_BUCKET_BASE
          + SCOPE_PATH_BRIDGE_BUCKET_COUNT) {
    return SCOPE_PATH_INVALID_BUCKET;
  }
  return (uint8_t)(path_selector - SCOPE_PATH_BRIDGE_BUCKET_BASE);
}

inline bool scopePathQualifierMatches(uint8_t stored_selector,
                                      bool path_matches) {
  return !scopeRequiresPath(stored_selector)
      || path_matches;
}

inline bool scopePathPassMatches(uint8_t stored_selector,
                                 bool qualified_pass,
                                 bool path_matches) {
  return scopeRequiresPath(stored_selector) == qualified_pass
      && scopePathQualifierMatches(stored_selector, path_matches);
}

inline bool fastTrackScopeChange(bool scope_changed, bool slow) {
  return scope_changed && !slow;
}

inline float slowScopeRxDelayBase(float configured_base) {
  float doubled = configured_base * 2.0f;
  return doubled < SLOW_SCOPE_RX_DELAY_MIN
      ? SLOW_SCOPE_RX_DELAY_MIN : doubled;
}

inline uint32_t slowScopeMaxDelay(uint32_t airtime_millis) {
  const uint64_t delay = (uint64_t)airtime_millis
      * SLOW_SCOPE_TX_DELAY_FACTOR * 5U;
  return delay > MAX_DISPATCH_DELAY
      ? MAX_DISPATCH_DELAY : (uint32_t)delay;
}

inline uint8_t blacklistMatchThreshold(uint8_t path_hash_size) {
  if (path_hash_size == BLACKLIST_ID_SIZE) return 1;
  if (path_hash_size == 2) return 2;
  return 0;
}

inline uint8_t configuredIdCount(const uint8_t* ids,
                                 uint8_t maximum_count) {
  if (ids == NULL) return 0;
  uint8_t count = 0;
  while (count < maximum_count) {
    const uint8_t* id = &ids[count * BLACKLIST_ID_SIZE];
    if (id[0] == 0 && id[1] == 0 && id[2] == 0) break;
    count++;
  }
  return count;
}

inline bool pathMatchesBlacklist(const mesh::Packet* packet,
                                 const uint8_t* blacklist,
                                 uint8_t blacklist_count) {
  if (packet == NULL || blacklist == NULL || blacklist_count == 0) return false;

  const uint8_t hash_size = packet->getPathHashSize();
  const uint8_t required = blacklistMatchThreshold(hash_size);
  if (required == 0) return false;

  uint8_t matches = 0;
  const uint8_t path_hops = packet->getPathHashCount();
  for (uint8_t hop = 0; hop < path_hops; hop++) {
    const uint8_t* path_id = &packet->path[hop * hash_size];
    for (uint8_t i = 0; i < blacklist_count; i++) {
      const uint8_t* listed_id = &blacklist[i * BLACKLIST_ID_SIZE];
      if (memcmp(path_id, listed_id, hash_size) == 0) {
        matches++;
        if (matches >= required) return true;
        break;
      }
    }
  }
  return false;
}

inline bool pathMatchesConfiguredIds(const mesh::Packet* packet,
                                     const uint8_t* ids,
                                     uint8_t maximum_count) {
  return pathMatchesBlacklist(
      packet, ids, configuredIdCount(ids, maximum_count));
}

// A nonzero width with no prefix hops is a width-only matcher. Reuse the
// existing FPF7 fields so runtime RAM and serialized row sizes stay fixed.
// The high-bit selector is a rule-storage value, never a packet hash width.
static constexpr uint8_t RULE_HASH_BYTES_TWO_PLUS = 0x82;

inline const char* pathHashBytesName(uint8_t width) {
  switch (width) {
    case 1: return "1";
    case 2: return "2";
    case 3: return "3";
    case RULE_HASH_BYTES_TWO_PLUS: return "2+";
    default: return "any";
  }
}

inline bool pathHashBytesMatch(uint8_t selector, uint8_t actual_width) {
  return actual_width >= 1 && actual_width <= 3
      && (selector == 0 || selector == actual_width
          || (selector == RULE_HASH_BYTES_TWO_PLUS && actual_width >= 2));
}

inline bool parsePathHashBytes(const char* text, uint8_t& width) {
  if (text == NULL) return false;
  if (strcmp(text, "*") == 0
      || (strlen(text) == 3 && channelHashPrefixEqual(text, "any"))) {
    width = 0;
    return true;
  }
  if (strcmp(text, "2+") == 0) {
    width = RULE_HASH_BYTES_TWO_PLUS;
    return true;
  }
  if (text[0] >= '1' && text[0] <= '3' && text[1] == 0) {
    width = (uint8_t)(text[0] - '0');
    return true;
  }
  return false;
}

inline bool pathMatcherValid(uint8_t width, uint8_t prefix_hops,
                             bool blacklist) {
  return (width == 0 && prefix_hops == 0)
      || (width == RULE_HASH_BYTES_TWO_PLUS && prefix_hops == 0)
      || (width >= 1 && width <= 3 && prefix_hops <= 3
          && (prefix_hops == 0 || !blacklist));
}

inline bool pathStartsWith(const mesh::Packet* packet,
                           uint8_t hash_size,
                           uint8_t prefix_hops,
                           const uint8_t* prefix) {
  if (hash_size == 0 && prefix_hops == 0) return true;
  if (packet == NULL
      || (prefix_hops != 0 && (hash_size < 1 || hash_size > 3))
      || !pathHashBytesMatch(hash_size, packet->getPathHashSize())
      || packet->getPathHashCount() < prefix_hops) {
    return false;
  }
  return prefix_hops == 0
      || (prefix != NULL
          && memcmp(packet->path, prefix, hash_size * prefix_hops) == 0);
}

inline bool ruleIncomingScopeMatches(uint8_t kind,
                                     bool incoming_is_scoped,
                                     uint16_t incoming_transport_code,
                                     bool incoming_region_allowed,
                                     uint16_t wanted_transport_code) {
  switch (kind) {
    case RULE_IN_ANY:
      return true;
    case RULE_IN_NONE:
      return !incoming_is_scoped;
    case RULE_IN_SCOPED:
      return incoming_is_scoped;
    case RULE_IN_ALLOWED:
      return incoming_region_allowed;
    case RULE_IN_UNKNOWN:
      return incoming_is_scoped && !incoming_region_allowed;
    case RULE_IN_SCOPE:
      return incoming_is_scoped
          && incoming_transport_code == wanted_transport_code;
    case RULE_IN_REGION:
    case RULE_IN_NOT_REGION:
      // Region lists are name-bound and must be evaluated by the caller with
      // RegionNameUtils. Numeric region IDs are deliberately not rule identity.
      return false;
    default:
      return false;
  }
}

inline bool rateLimitReached(bool window_active, uint32_t now,
                             uint32_t window_started, uint16_t window_count,
                             uint16_t rate_per_minute) {
  uint16_t effective_count = (!window_active
          || now - window_started >= 60000UL)
      ? 0 : window_count;
  return effective_count >= rate_per_minute;
}

// Peer packets start with [destination, source]. For ANON_REQ the source
// byte is the first byte of the transmitted public key. Groups start with a
// channel hash instead. Single-byte rules have 256 four-bit counts per window.
// The first pair occupies the unused shared count. The other 127 pairs fit
// after the NULs in the two mutually exclusive, empty pattern strings.
// Comparisons, CLI output and FPF8 writes see only empty strings.
template<typename Fields>
inline auto packedRateCounts(Fields& fields, unsigned pair) -> decltype((fields.sender[0])) {
  static_assert(sizeof(fields.sender) == 64 && sizeof(fields.text) == 65,
                "Review the 127 address counter pairs");
  return pair < 64 ? fields.sender[pair] : fields.text[pair - 63];
}

// A pair rule uses the same storage for two banks of 21 [dst, src, count]
// records. A zero count marks the first free slot, leaving 00->00 usable.
// Once full, additional pairs share rate_window_count until the next window.
// Never evict a live pair or allocate a slot for a rejected packet.
template<typename Fields>
inline auto findRatePair(Fields& fields, const mesh::Packet* packet) -> decltype(&fields.sender[0]) {
  for (unsigned bank = 0; bank < 2; ++bank) {
    auto records = bank ? fields.text : fields.sender;
    for (unsigned offset = 1; offset + 2 < sizeof(fields.sender); offset += 3) {
      auto record = records + offset;
      if (!record[2] || (uint8_t(record[0]) == packet->payload[0]
          && uint8_t(record[1]) == packet->payload[1])) return record;
    }
  }
  return nullptr;
}

template<typename Entry>
inline bool rateLimitReached(const Entry& entry, const mesh::Packet* packet, uint32_t now) {
  if (!entry.rate_limit_enabled) return false;
  uint16_t count = entry.rate_window_count;
  const uint8_t key = entry.extra.rate_key;
  if (key && !FloodRuleExtensions::hasRateKey(key, packet)) return false;
  if (key == FloodRuleExtensions::AddressPair) {
    const auto record = findRatePair(entry.extra, packet);
    if (record) count = uint8_t(record[2]);
  } else if (key) {
    const uint8_t id = packet->payload[key == FloodRuleExtensions::Source ? 1 : 0];
    const unsigned pair = id >> 1;
    if (pair) count = uint8_t(packedRateCounts(entry.extra, pair));
    count = (count >> ((id & 1) * 4)) & 15;
  }
  return rateLimitReached(entry.rate_window_active, now, entry.rate_window_started,
                          count, entry.rate_per_minute);
}

template<typename Entry>
inline void commitRate(Entry& entry, const mesh::Packet* packet, uint32_t now) {
  const uint8_t key = entry.extra.rate_key;
  if (!entry.rate_limit_enabled || (key && !FloodRuleExtensions::hasRateKey(key, packet))) return;
  if (!entry.rate_window_active || now - entry.rate_window_started >= 60000UL) {
    entry.rate_window_active = true;
    entry.rate_window_started = now;
    entry.rate_window_count = 0;
    if (key) {
      memset(entry.extra.sender, 0, sizeof(entry.extra.sender));
      memset(entry.extra.text, 0, sizeof(entry.extra.text));
    }
  }
  if (!key || key == FloodRuleExtensions::AddressPair) {
    auto record = key ? findRatePair(entry.extra, packet) : nullptr;
    if (record) {
      record[0] = char(packet->payload[0]);
      record[1] = char(packet->payload[1]);
      if (record[2] < FloodRuleExtensions::MAX_BYTE_RATE) ++record[2];
    } else if (entry.rate_window_count < UINT16_MAX) ++entry.rate_window_count;
    return;
  }
  const uint8_t id = packet->payload[key == FloodRuleExtensions::Source ? 1 : 0];
  const unsigned pair = id >> 1;
  const unsigned shift = (id & 1) * 4;
  uint8_t value = pair ? uint8_t(packedRateCounts(entry.extra, pair)) : entry.rate_window_count;
  if (((value >> shift) & 15) == 15) return;
  value += 1U << shift;
  if (pair) packedRateCounts(entry.extra, pair) = char(value);
  else entry.rate_window_count = value;
}

inline bool sameChannelKey(uint8_t left_len, const uint8_t left[],
                           uint8_t right_len, const uint8_t right[]) {
  return left != NULL && right != NULL && left_len != 0
      && left_len == right_len && memcmp(left, right, left_len) == 0;
}

// Per packet and key, cache the decoded ID, never a particular rule's verdict.
// Keep the two wire bytes separate to use only three bytes per slot.
struct ChannelAuth {
  enum State : uint8_t { Unchecked, Failed, Authenticated, GroupData } state;
  uint8_t low, high;

  bool matches(const FloodRuleExtensions::Fields& fields) const {
    if (!fields.app_id_set) return state >= Authenticated;
    return state == GroupData && fields.app_id == (low | (uint16_t(high) << 8));
  }
};

// Called after the cheap packet type, hash, length and alignment checks.
template<typename Entry, typename Crypto = mesh::Utils>
inline bool matchesChannel(const Entry* entries, unsigned i, const mesh::Packet* packet,
                           ChannelAuth cache[]) {
  const auto& entry = entries[i];
  if (!channelRequiresAuthentication(entry.channel_key_len)) return !entry.extra.app_id_set;
  for (unsigned j = 0; j < i; ++j) {
    if (cache[j].state != ChannelAuth::Unchecked && sameChannelKey(
            entries[j].channel_key_len, entries[j].channel_secret,
            entry.channel_key_len, entry.channel_secret))
      return cache[j].matches(entry.extra);
  }
  if (packet->payload_len > MAX_PACKET_PAYLOAD) return false;
  uint8_t data[MAX_PACKET_PAYLOAD];
  const int len = Crypto::MACThenDecrypt(entry.channel_secret, data,
      packet->payload + PATH_HASH_SIZE, packet->payload_len - PATH_HASH_SIZE);
  auto& auth = cache[i];
  auth.state = len > 0 ? ChannelAuth::Authenticated : ChannelAuth::Failed;
  // Same header and length validation as BaseChatMesh::onGroupDataRecv.
  if (packet->getPayloadType() == PAYLOAD_TYPE_GRP_DATA && len >= 3 && data[2] <= len - 3) {
    auth.state = ChannelAuth::GroupData;
    auth.low = data[0];
    auth.high = data[1];
  }
  return auth.matches(entry.extra);
}

template<typename RuleMask>
inline int nextOrderedRule(RuleMask match_mask, RuleMask visited_mask,
                           const uint8_t priorities[],
                           const uint8_t specificities[], uint8_t count) {
  if (priorities == NULL || count > sizeof(RuleMask) * 8U) return -1;
  int best = -1;
  for (uint8_t i = 0; i < count; i++) {
    RuleMask bit = (RuleMask)1U << i;
    if ((match_mask & bit) == 0 || (visited_mask & bit) != 0) continue;
    if (best < 0 || priorities[i] > priorities[best]
        || (priorities[i] == priorities[best]
            && specificities != NULL
            && specificities[i] > specificities[best])) {
      best = i;
    }
  }
  return best;
}

template<typename RuleMask>
inline int nextOrderedRule(RuleMask match_mask, RuleMask visited_mask,
                           const uint8_t priorities[], uint8_t count) {
  return nextOrderedRule(match_mask, visited_mask, priorities, NULL, count);
}

template<typename RuleMask>
inline RuleMask truncateRulesAtStop(RuleMask match_mask,
                                    const uint8_t priorities[],
                                    const uint8_t specificities[],
                                    const uint8_t stop_flags[],
                                    uint8_t count,
                                    RuleMask* actions = nullptr) {
  if (stop_flags == NULL) return match_mask;
  RuleMask effective = 0;
  RuleMask visited = 0;
  while (true) {
    int index = nextOrderedRule(
        match_mask, visited, priorities, specificities, count);
    if (index < 0) break;
    RuleMask bit = (RuleMask)1U << index;
    visited |= bit;
    effective |= bit;
    if (stop_flags[index] != 0) {
      if (actions && effective != match_mask) *actions |= bit;
      break;
    }
  }
  return effective;
}

template<typename RuleMask>
inline RuleMask truncateRulesAtStop(RuleMask match_mask,
                                    const uint8_t priorities[],
                                    const uint8_t stop_flags[],
                                    uint8_t count) {
  return truncateRulesAtStop(
      match_mask, priorities, NULL, stop_flags, count);
}

inline bool stopActionApplies(bool stop_on_match, bool has_region_target,
                              bool region_target_usable) {
  // A direct scope= target is derived from its public name and is always
  // usable. A region= target is configuration-backed; if it disappeared or
  // can no longer carry floods, its rewrite and its terminal stop are inert.
  return stop_on_match
      && (!has_region_target || region_target_usable);
}

inline bool scopeRuleAllowed(bool requires_region_match,
                             bool incoming_region_allowed) {
  return !requires_region_match || incoming_region_allowed;
}

inline bool setTransportScope(mesh::Packet* packet, uint16_t transport_code) {
  if (packet == NULL || !packet->isRouteFlood()) return false;

  const bool changed = packet->getRouteType() != ROUTE_TYPE_TRANSPORT_FLOOD
      || packet->transport_codes[0] != transport_code
      || packet->transport_codes[1] != 0;
  if (!changed) return false;

  packet->header =
      (packet->header & (uint8_t)~PH_ROUTE_MASK) | ROUTE_TYPE_TRANSPORT_FLOOD;
  packet->transport_codes[0] = transport_code;
  packet->transport_codes[1] = 0;
  return true;
}

}  // namespace FloodFilterPolicy
