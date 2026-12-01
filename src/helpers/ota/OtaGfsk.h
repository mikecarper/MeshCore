#pragma once

#include <stdint.h>

#ifndef MESH_OTA_GFSK_EU_QUALIFIED
#define MESH_OTA_GFSK_EU_QUALIFIED 0
#endif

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

inline bool isProfile(float freq, float bw, uint8_t sf, uint8_t cr) {
  return freq == FrequencyMHz && bw == ReceiveBandwidthKHz && sf == 0 && cr == 0;
}

inline bool overlapsBand(float freq, float bandwidth) {
  const float halfWidth = bandwidth / 2000;
  return freq + halfWidth > 869.400f && freq - halfWidth < 869.650f;
}

inline uint32_t airtimeMs(unsigned bytes) {
  // 4 preamble bytes, 2 sync bytes, length byte and 2 PHY CRC bytes.
  return ((bytes + 9) * 8000 + BitRate - 1) / BitRate;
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

  bool restore(const Snapshot& source, uint32_t now) {
    uint64_t total = 0;
    for (const auto bin : source.bins) total += bin;
    if (source.current >= Bins || source.withinMinute >= MinuteMs || total > AirtimeLimitMs) return false;
    saved_ = source;
    previousMs_ = now;
    used_ = total;
    return true;
  }

  bool reserve(uint32_t now, uint32_t duration, bool charge, uint32_t hold = 0) {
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
    if (!duration || duration > AirtimeLimitMs - used_ || hold > CreditLifetimeMs) return false;
    if (charge) {
      const unsigned end = (saved_.current + (saved_.withinMinute + duration + hold) / MinuteMs) % Bins;
      saved_.bins[end] += duration;
      used_ += duration;
    }
    return true;
  }
};

}}} // namespace mesh::ota::gfsk
