#pragma once

#include <stdint.h>
#include <string.h>

#ifndef MESH_OTA_GFSK_EU_QUALIFIED
#define MESH_OTA_GFSK_EU_QUALIFIED 0
#endif
#ifndef MESH_OTA_GFSK_QUALIFIED_PR_PROFILES
#define MESH_OTA_GFSK_QUALIFIED_PR_PROFILES 0
#endif
#ifndef MESH_OTA_GFSK_QUALIFIED_LEVEL2_PROFILES
#define MESH_OTA_GFSK_QUALIFIED_LEVEL2_PROFILES 0
#endif
#ifndef MESH_OTA_GFSK_QUALIFIED_915_300
#define MESH_OTA_GFSK_QUALIFIED_915_300 0
#endif
#define MESH_OTA_GFSK_ENABLED (MESH_OTA_GFSK_EU_QUALIFIED || MESH_OTA_GFSK_QUALIFIED_PR_PROFILES \
    || MESH_OTA_GFSK_QUALIFIED_LEVEL2_PROFILES || MESH_OTA_GFSK_QUALIFIED_915_300)

namespace mesh { namespace ota { namespace gfsk {

// EU band O (869.400-869.650 MHz). The receive filter does not determine
// occupied transmit bandwidth. Qualify the complete radio and antenna path.
static_assert(MESH_OTA_GFSK_EU_QUALIFIED == 0 || MESH_OTA_GFSK_EU_QUALIFIED == 80000
              || MESH_OTA_GFSK_EU_QUALIFIED == 150000, "qualify EU GFSK at 80000 or 150000 bit/s");
constexpr uint16_t PreambleBits = 32;
constexpr uint32_t HourMs = 3600000;
constexpr uint32_t AirtimeLimitMs = 360000;
constexpr uint32_t CreditLifetimeMs = 300000;
constexpr uint32_t CreditMs = 5000;
static_assert((MESH_OTA_GFSK_QUALIFIED_PR_PROFILES & ~7) == 0, "GFSK PR profile mask is 0-7");
static_assert((MESH_OTA_GFSK_QUALIFIED_LEVEL2_PROFILES & ~15) == 0, "GFSK level 2 profile mask is 0-15");
static_assert(MESH_OTA_GFSK_QUALIFIED_915_300 == 0 || MESH_OTA_GFSK_QUALIFIED_915_300 == 1,
              "GFSK 915 MHz level 3 qualification is 0 or 1");

struct Speed {
  uint8_t level;
  uint32_t bitRate;
  float bandwidth, deviation;
};

constexpr Speed Speeds[] = {
  {1, 80000, 187.2f, 28.0f},
  {2, 150000, 234.3f, 37.5f},
  {3, 300000, 467.0f, 75.0f},
};

constexpr uint8_t levelBit(uint8_t level) {
  return level >= 1 && level <= 3 ? (1u << (level - 1)) : 0;
}

struct Profile {
  uint8_t id;
  const char* name;
  float frequency;
  float low, high;
  uint32_t airtimeLimit;
  uint8_t levels;
};

// Preserve profile 0 and its saved accounting records. The other IDs match
// GDFU's regional RF presets. A zero limit denotes the FCC 15.249 profile.
constexpr Profile Profiles[] = {
  {0, "EU", 869.525f, 869.400f, 869.650f, AirtimeLimitMs,
    (MESH_OTA_GFSK_EU_QUALIFIED == 80000 ? 1 : 0)
      | (MESH_OTA_GFSK_EU_QUALIFIED == 150000 || (MESH_OTA_GFSK_QUALIFIED_LEVEL2_PROFILES & 8) ? 2 : 0)},
  {1, "433", 433.175f, 433.050f, 434.790f, 360000,
    ((MESH_OTA_GFSK_QUALIFIED_PR_PROFILES & 1) ? 1 : 0) | ((MESH_OTA_GFSK_QUALIFIED_LEVEL2_PROFILES & 1) ? 2 : 0)},
  {2, "864", 864.100f, 863.000f, 865.000f, 3600,
    ((MESH_OTA_GFSK_QUALIFIED_PR_PROFILES & 2) ? 1 : 0) | ((MESH_OTA_GFSK_QUALIFIED_LEVEL2_PROFILES & 2) ? 2 : 0)},
  {3, "915", 915.000f, 902.000f, 928.000f, 0,
    ((MESH_OTA_GFSK_QUALIFIED_PR_PROFILES & 4) ? 1 : 0) | ((MESH_OTA_GFSK_QUALIFIED_LEVEL2_PROFILES & 4) ? 2 : 0)
      | (MESH_OTA_GFSK_QUALIFIED_915_300 ? 4 : 0)},
};
constexpr unsigned DutyProfileCount = 3;

static inline const Speed* findSpeed(float bandwidth) {
  for (const auto& speed : Speeds) {
    if (bandwidth == speed.bandwidth) return &speed;
  }
  return nullptr;
}

static inline const Speed* fastestSpeed(uint8_t levels) {
  for (unsigned i = 3; i; --i) {
    if (levels & levelBit(i)) return &Speeds[i - 1];
  }
  return nullptr;
}

static inline const Speed* fastestSpeed(const Profile& profile) {
  return fastestSpeed(profile.levels);
}

static inline bool qualifiedSpeed(uint8_t levels, float bandwidth) {
  const auto* speed = findSpeed(bandwidth);
  return speed && (levels & levelBit(speed->level));
}

static inline const Profile* findProfile(float freq, float bw, uint8_t sf, uint8_t cr) {
  if (sf || cr) return nullptr;
  const auto* speed = findSpeed(bw);
  if (!speed) return nullptr;
  for (const auto& profile : Profiles) {
    if (freq == profile.frequency && (speed->level <= 2 || profile.id == 3)) return &profile;
  }
  return nullptr;
}

static inline bool isProfile(float freq, float bw, uint8_t sf, uint8_t cr) {
  return findProfile(freq, bw, sf, cr) != nullptr;
}

static inline const Profile* statusProfile(const char* command) {
  if (strcmp(command, "get ota.gfsk") == 0) return &Profiles[0];
  if (strncmp(command, "get ota.gfsk ", 13) != 0) return nullptr;
  for (const auto& profile : Profiles) {
    if (strcmp(command + 13, profile.name) == 0) return &profile;
  }
  return nullptr;
}

static inline bool overlapsBand(float freq, float bandwidth, const Profile& profile = Profiles[0]) {
  const float halfWidth = bandwidth / 2000;
  return freq + halfWidth > profile.low && freq - halfWidth < profile.high;
}

static inline const Profile* trackedBand(float freq, float bandwidth) {
  for (unsigned i = 0; i < DutyProfileCount; ++i) {
    if (Profiles[i].levels && overlapsBand(freq, bandwidth, Profiles[i])) return &Profiles[i];
  }
  return nullptr;
}

static inline uint32_t airtimeMs(unsigned bytes, const Speed& speed) {
  // 4 preamble bytes, 2 sync bytes, length byte and 2 PHY CRC bytes.
  return ((bytes + 9) * 8000 + speed.bitRate - 1) / speed.bitRate;
}

// Charge the bin containing the end of each packet. Keep the partial oldest
// minute as well, so no packet is released early near an hourly boundary.
class Airtime {
  static constexpr uint32_t MinuteMs = 60000;
  static constexpr unsigned PastBins = HourMs / MinuteMs + 1;
  static constexpr unsigned Bins = PastBins + (AirtimeLimitMs + CreditLifetimeMs) / MinuteMs + 1;
public:
  struct Snapshot {
    uint32_t bins[Bins];
    uint32_t withinMinute, current;
  };

private:
  Snapshot saved_ = {};
  uint32_t previousMs_ = 0;
  uint32_t used_ = 0;

public:
  const Snapshot& snapshot() const { return saved_; }

  bool restore(const Snapshot& source, uint32_t now, uint32_t limit = AirtimeLimitMs) {
    uint64_t total = 0;
    for (const auto bin : source.bins) total += bin;
    if (source.current >= Bins || source.withinMinute >= MinuteMs || total > limit) return false;
    saved_ = source;
    previousMs_ = now;
    used_ = total;
    return true;
  }

  bool reserve(uint32_t now, uint32_t duration, bool charge, uint32_t hold = 0,
      uint32_t limit = AirtimeLimitMs) {
    const uint64_t elapsed = uint32_t(now - previousMs_) + uint64_t(saved_.withinMinute);
    previousMs_ = now;
    saved_.withinMinute = elapsed % MinuteMs;
    const uint32_t minutes = elapsed / MinuteMs;
    const uint32_t clear = minutes < Bins ? minutes : Bins;
    for (uint32_t i = 0; i < clear; ++i) {
      saved_.current = (saved_.current + 1) % Bins;
      const unsigned expired = (saved_.current + Bins - PastBins) % Bins;
      used_ -= saved_.bins[expired];
      saved_.bins[expired] = 0;
    }
    if (!duration || used_ > limit || duration > limit - used_ || hold > CreditLifetimeMs) return false;
    if (charge) {
      const unsigned end = (saved_.current + (saved_.withinMinute + duration + hold) / MinuteMs) % Bins;
      saved_.bins[end] += duration;
      used_ += duration;
    }
    return true;
  }
};

}}} // namespace mesh::ota::gfsk
