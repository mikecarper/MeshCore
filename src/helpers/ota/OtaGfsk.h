#pragma once

#include <stdint.h>
#include <string.h>

#ifndef MESH_OTA_GFSK_EU_QUALIFIED
#define MESH_OTA_GFSK_EU_QUALIFIED 0
#endif
#ifndef MESH_OTA_GFSK_QUALIFIED_PR_PROFILES
#define MESH_OTA_GFSK_QUALIFIED_PR_PROFILES 0
#endif
#define MESH_OTA_GFSK_ENABLED (MESH_OTA_GFSK_EU_QUALIFIED || MESH_OTA_GFSK_QUALIFIED_PR_PROFILES)

namespace mesh { namespace ota { namespace gfsk {

// EU band O (869.400-869.650 MHz). The receive filter does not determine
// occupied transmit bandwidth. Qualify the complete radio and antenna path.
constexpr float FrequencyMHz = 869.525f;
constexpr float ReceiveBandwidthKHz = 234.3f;
constexpr uint32_t BitRate = MESH_OTA_GFSK_EU_QUALIFIED ? MESH_OTA_GFSK_EU_QUALIFIED : 150000;
static_assert(BitRate == 80000 || BitRate == 125000 || BitRate == 150000,
              "qualify an EU GFSK profile at 80000, 125000 or 150000 bit/s");
constexpr float DeviationKHz = BitRate == 80000 ? 28.0f : BitRate / 4000.0f;
constexpr uint16_t PreambleBits = 32;
constexpr uint32_t HourMs = 3600000;
constexpr uint32_t AirtimeLimitMs = 360000;
constexpr uint32_t CreditLifetimeMs = 300000;
constexpr uint32_t CreditMs = 5000;
static_assert((MESH_OTA_GFSK_QUALIFIED_PR_PROFILES & ~7) == 0, "GFSK PR profile mask is 0-7");

struct Profile {
  uint8_t id;
  const char* name;
  float frequency, bandwidth, deviation;
  uint32_t bitRate;
  float low, high;
  uint32_t airtimeLimit;
  bool qualified;
};

// Preserve profile 0 and its saved accounting records. The other IDs match
// GDFU's regional RF presets. A zero limit denotes the FCC 15.249 profile.
constexpr Profile Profiles[] = {
  {0, "EU", FrequencyMHz, ReceiveBandwidthKHz, DeviationKHz, BitRate,
    869.400f, 869.650f, AirtimeLimitMs, MESH_OTA_GFSK_EU_QUALIFIED != 0},
  {1, "433", 433.175f, 187.2f, 28.0f, 80000, 433.050f, 434.790f, 360000,
    (MESH_OTA_GFSK_QUALIFIED_PR_PROFILES & 1) != 0},
  {2, "864", 864.100f, 187.2f, 28.0f, 80000, 863.000f, 865.000f, 3600,
    (MESH_OTA_GFSK_QUALIFIED_PR_PROFILES & 2) != 0},
  {3, "915", 915.000f, 187.2f, 28.0f, 80000, 902.000f, 928.000f, 0,
    (MESH_OTA_GFSK_QUALIFIED_PR_PROFILES & 4) != 0},
};
constexpr unsigned DutyProfileCount = 3;

static inline const Profile* findProfile(float freq, float bw, uint8_t sf, uint8_t cr) {
  if (sf || cr) return nullptr;
  for (const auto& profile : Profiles) {
    if (freq == profile.frequency && bw == profile.bandwidth) return &profile;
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
    if (Profiles[i].qualified && overlapsBand(freq, bandwidth, Profiles[i])) return &Profiles[i];
  }
  return nullptr;
}

static inline uint32_t airtimeMs(unsigned bytes, const Profile& profile = Profiles[0]) {
  // 4 preamble bytes, 2 sync bytes, length byte and 2 PHY CRC bytes.
  return ((bytes + 9) * 8000 + profile.bitRate - 1) / profile.bitRate;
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
