#pragma once

#include <stdint.h>
#include <stdio.h>
#include <string.h>

namespace mesh {

// The on-air convention is a repeating permutation of equal-width bins.
// Keep parsing and channel arithmetic independent of libc float conversion.
struct HopPlan {
  static constexpr uint8_t MaxChannels = 128;
  static constexpr uint16_t Preamble = 32;
  uint32_t seed = 1;
  uint32_t low_khz = 902000, high_khz = 928000;
  uint32_t bw_hz = 125000;
  uint8_t count = 64, sf = 7, cr = 5;

  uint32_t centerHz(uint8_t channel) const {
    return low_khz * 1000U + uint32_t((uint64_t(high_khz - low_khz) * 500U
        * (2U * channel + 1U) + count / 2U) / count);
  }
  float bandwidth() const { return bw_hz / 1000.0f; }
  bool operator==(const HopPlan& other) const {
    return count == other.count && seed == other.seed && low_khz == other.low_khz
        && high_khz == other.high_khz && bw_hz == other.bw_hz && sf == other.sf && cr == other.cr;
  }
  static bool number(const char*& s, uint32_t& out, bool decimal, char end) {
    if (*s < '0' || *s > '9') return false;
    uint64_t value = 0;
    while (*s >= '0' && *s <= '9') {
      value = value * 10 + (*s++ - '0');
      if (value > UINT32_MAX) return false;
    }
    if (decimal) {
      unsigned digits = 0;
      if (*s == '.') {
        ++s;
        while (*s >= '0' && *s <= '9') {
          if (++digits > 3) return false;
          value = value * 10 + (*s++ - '0');
        }
        if (!digits) return false;
      }
      while (digits++ < 3) value *= 10;
    }
    if (*s != end || value > UINT32_MAX) return false;
    if (end) ++s;
    out = uint32_t(value);
    return true;
  }
  static bool parse(const char* s, HopPlan& out) {
    HopPlan p;
    uint32_t n, spreading, coding;
    if (!number(s, n, false, ',') || n < 2 || n > MaxChannels) return false;
    if (*s == ',') ++s;
    else if (!strncmp(s, "default,", 8)) s += 8;
    else if (!number(s, p.seed, false, ',')) return false;
    if (!number(s, p.low_khz, true, ',') || !number(s, p.high_khz, true, ',')
        || !number(s, p.bw_hz, true, ',')
        || !number(s, spreading, false, ',') || spreading < 5 || spreading > 12
        || !number(s, coding, false, 0) || coding < 4 || coding > 8
        || p.low_khz < 137000 || p.high_khz > 2500000 || p.high_khz <= p.low_khz
        || !p.bw_hz || uint64_t(p.bw_hz) * n > (p.high_khz - p.low_khz) * 1000U)
      return false;
    p.count = uint8_t(n);
    p.sf = uint8_t(spreading);
    p.cr = uint8_t(coding);
    out = p;
    return true;
  }
  void format(char* out, size_t capacity) const {
    snprintf(out, capacity, "%u,%lu,%lu.%03lu,%lu.%03lu,%lu.%03lu,%u,%u",
        unsigned(count), (unsigned long)seed,
        (unsigned long)(low_khz / 1000), (unsigned long)(low_khz % 1000),
        (unsigned long)(high_khz / 1000), (unsigned long)(high_khz % 1000),
        (unsigned long)(bw_hz / 1000), (unsigned long)(bw_hz % 1000), unsigned(sf), unsigned(cr));
  }
};

class FrequencyHopping {
 public:
  enum class Mode : uint8_t { Off, Auto, Follow, Leader };
  static constexpr uint32_t SlotMs = 400;
  static constexpr uint32_t TxOpen = 10, TxClose = 20, TxMid = (TxOpen + TxClose) / 2;
  static constexpr uint32_t HoldMs = 90000;
  HopPlan plan;
  Mode mode = Mode::Off;

  bool active() const { return mode != Mode::Off; }
  const char* status() const {
    if (!active()) return "off";
    if (mode == Mode::Leader) return "leader";
    if (originating_) return "originating";
    return !tracking_ ? "search" : locked_ ? "locked" : "tentative";
  }
  uint8_t slot() const { return index_; }
  uint32_t frequencyHz(uint8_t index) const { return plan.centerHz(order_[index]); }
  float targetMHz() const { return frequencyHz(index_) / 1000000.0f; }
  void start(const HopPlan& p, Mode m, uint32_t now) {
    plan = p;
    mode = m;
    // Fisher-Yates using an explicitly sized local PRNG. Seed zero is valid.
    uint32_t state = p.seed;
    for (uint8_t i = 0; i < p.count; ++i) order_[i] = i;
    for (uint8_t i = p.count - 1; i; --i) {
      state = state * 1664525U + 1013904223U;
      const uint8_t j = uint8_t((uint64_t(state) * (i + 1U)) >> 32);
      const uint8_t tmp = order_[i];
      order_[i] = order_[j];
      order_[j] = tmp;
    }
    tracking_ = locked_ = m == Mode::Leader;
    sent_ = heard_ = sample_valid_ = originating_ = requested_ = false;
    index_ = pair_ = resume_index_ = 0;
    boundary_ = visit_ = last_sync_ = now;
    // Alternate two acquisition frequencies when the 32-symbol preamble
    // leaves time for two five-symbol visits and switching overhead.
    const uint32_t symbol_us = ((1000000ULL << p.sf) + p.bw_hz - 1) / p.bw_hz;
    dwell_ = (5U * symbol_us + 999) / 1000 + 1;
    if ((2 * dwell_ + 4) * 1000U > symbol_us * 24) dwell_ = 0;
  }

  // Auto nodes listen first. Only an ordinary queued packet can originate
  // a schedule. A received frame during the randomized wait wins instead.
  bool needsStart() const { return mode == Mode::Auto && !tracking_ && !requested_; }
  void requestStart(uint32_t now, uint32_t jitter) {
    if (!needsStart()) return;
    requested_ = true;
    start_at_ = now + 50U + jitter % SlotMs;
  }
  bool startDue(uint32_t now) const { return requested_ && int32_t(now - start_at_) >= 0; }
  void tick(uint32_t now, bool mayOriginate = true) {
    if (!active()) return;
    if (tracking_ && mode != Mode::Leader && now - last_sync_ >= HoldMs) {
      tracking_ = locked_ = originating_ = false;
      pair_ = index_ = 0;
      boundary_ = visit_ = now;
    }
    if (!tracking_) {
      if (mayOriginate && startDue(now)) {
        requested_ = sent_ = heard_ = false;
        tracking_ = locked_ = originating_ = true;
        index_ = resume_index_;
        boundary_ = last_sync_ = now;
        return;
      }
      // Keep slot zero available to hear new networks even after a long
      // idle. Rotate the second candidate once per permutation.
      const uint32_t cycle = SlotMs * plan.count;
      const uint32_t cycles = (now - boundary_) / cycle;
      if (cycles) {
        boundary_ += cycles * cycle;
        if (dwell_) {
          pair_ = (pair_ + cycles) % (plan.count - 1U);
          index_ = 0;
        } else {
          index_ = (index_ + cycles) % plan.count;
        }
        visit_ = now;
      } else if (dwell_ && now - visit_ >= dwell_) {
        index_ = index_ == 0 ? pair_ + 1U : 0;
        visit_ = now;
      }
      return;
    }
    const uint32_t slots = (now - boundary_) / SlotMs;
    if (slots) {
      boundary_ += slots * SlotMs;
      index_ = (index_ + slots) % plan.count;
      sent_ = heard_ = false;
    }
  }
  bool canStart(uint32_t now, bool preparingCad = false) const {
    if (!active()) return true;
    // Slow CAD can start early. Only the final check permits actual TX.
    return locked_ && !sent_ && !heard_ && (preparingCad || now - boundary_ >= TxOpen)
        && now - boundary_ < TxClose && (mode == Mode::Leader || now - last_sync_ < HoldMs);
  }
  void sent() {
    sent_ = true;
    // A one-way sender must keep running through full permutations. After
    // a long silence resume at the next position, not always channel zero.
    if (originating_) last_sync_ = boundary_;
    resume_index_ = (index_ + 1U) % plan.count;
  }

  // Snapshot the actual RX channel before dispatch. A pending FIFO can
  // keep hardware on the previous channel after the target has advanced.
  void capture(float mhz, uint32_t done, uint32_t airtime) {
    sample_valid_ = false;
    if (!active() || mode == Mode::Leader || !airtime) return;
    for (uint8_t i = 0; i < plan.count; ++i) {
      if (mhz == frequencyHz(i) / 1000000.0f) {
        sample_index_ = i;
        sample_done_ = done;
        sample_boundary_ = done - airtime - TxMid;
        sample_valid_ = true;
        break;
      }
    }
  }
  // Only a CRC-good frame that also parsed as MeshCore is a timing sample.
  void acceptSample(uint32_t now) {
    if (!sample_valid_) return;
    sample_valid_ = false;
    // Bound processing latency, not the time spent receiving the packet.
    if (now - sample_done_ >= SlotMs) return;
    tick(now, false);
    uint32_t elapsed_slots;
    if (!tracking_) {
      tracking_ = true;
      locked_ = mode == Mode::Auto;
      requested_ = false;
      elapsed_slots = (now - sample_boundary_) / SlotMs;
      index_ = (sample_index_ + elapsed_slots) % plan.count;
      boundary_ = sample_boundary_ + elapsed_slots * SlotMs;
      sent_ = false;
    } else {
      // The modem stayed on the start frequency while the schedule ran on.
      // Compare against the closest local slot, including near a boundary.
      const int32_t age = int32_t(boundary_ - sample_boundary_);
      if (age < -16 || (!originating_ && int32_t(sample_boundary_ - last_sample_boundary_) <= 16)) return;
      elapsed_slots = (uint32_t(age) + 16U) / SlotMs;
      const int32_t error = int32_t(sample_boundary_ + elapsed_slots * SlotMs - boundary_);
      if (index_ != (sample_index_ + elapsed_slots) % plan.count || error < -16 || error > 16) return;
      locked_ = true;
      // Never move the current boundary into the future on a late RX.
      if (error <= 0 || uint32_t(error / 4) <= now - boundary_) boundary_ += error / 4;
    }
    originating_ = false;
    last_sample_boundary_ = sample_boundary_;
    last_sync_ = now;
    heard_ = elapsed_slots == 0;
  }

 private:
  uint8_t order_[HopPlan::MaxChannels] = {};
  uint8_t index_ = 0, pair_ = 0, sample_index_ = 0, resume_index_ = 0;
  uint32_t boundary_ = 0, visit_ = 0, last_sync_ = 0, dwell_ = 0, sample_boundary_ = 0;
  uint32_t sample_done_ = 0, last_sample_boundary_ = 0;
  uint32_t start_at_ = 0;
  bool originating_ = false, requested_ = false;
  bool tracking_ = false, locked_ = false, sent_ = false, heard_ = false, sample_valid_ = false;
};
} // namespace mesh
