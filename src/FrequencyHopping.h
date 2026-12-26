#pragma once

#include <stdint.h>
#include <stdio.h>
#include <string.h>

namespace mesh {

// Each equal-width bin contains one frequency. Order and within-bin
// placement are independent so changing one seed never changes the other.
// Keep parsing and channel arithmetic independent of libc float conversion.
struct HopPlan {
  static constexpr uint8_t MaxChannels = 128;
  static constexpr uint16_t Preamble = 32;
  uint32_t seed = 1;
  uint32_t spacing_seed = 0;
  uint32_t low_khz = 902000, high_khz = 928000;
  uint32_t bw_hz = 125000;
  uint8_t count = 64, sf = 7, cr = 5;

  uint32_t maxOffsetKHz() const {
    const uint32_t width = (high_khz - low_khz) * 1000U / count;
    // Use whole kHz offsets and leave at least 1 kHz for tuning quantization.
    return width > bw_hz + 1000U ? (width - bw_hz - 1000U) / 2000U : 0;
  }
  uint32_t centerHz(uint8_t channel) const {
    const uint32_t center = low_khz * 1000U + uint32_t((uint64_t(high_khz - low_khz) * 500U
        * (2U * channel + 1U) + count / 2U) / count);
    if (!spacing_seed || !channel) return center;
    // Deterministic per-channel integer mixing, with no state shared with
    // Fisher-Yates. Lookup stays constant time even for a late RX interrupt.
    uint32_t v = spacing_seed + 0x9e3779b9U * channel;
    v = (v ^ (v >> 16)) * 0x85ebca6bU;
    v = (v ^ (v >> 13)) * 0xc2b2ae35U;
    v ^= v >> 16;
    const uint32_t limit = maxOffsetKHz();
    return center - limit * 1000U + (v % (2U * limit + 1U)) * 1000U;
  }
  float bandwidth() const { return bw_hz / 1000.0f; }
  bool operator==(const HopPlan& other) const {
    return count == other.count && seed == other.seed && spacing_seed == other.spacing_seed && low_khz == other.low_khz
        && high_khz == other.high_khz && bw_hz == other.bw_hz && sf == other.sf && cr == other.cr;
  }
  // Stable across machines. This is a network discriminator, not authentication.
  uint32_t tag() const {
    uint32_t h = 2166136261U;
    const uint32_t fields[] = {seed, spacing_seed, low_khz, high_khz, bw_hz, count, sf, cr};
    for (uint32_t value : fields) h = (h ^ value) * 16777619U;
    return h;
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
    // The last five fields are always low, high, bandwidth, SF, CR.
    // Count delimiters so a frequency can never be mistaken for a seed.
    unsigned commas = 0;
    for (const char* q = s; *q; ++q) if (*q == ',') ++commas;
    if (commas < 4 || commas > 6) return false;
    for (unsigned i = 0; i < commas - 4; ++i) {
      if (*s == ',') ++s;
      else if (!strncmp(s, "default,", 8)) s += 8;
      else if (!number(s, i == 0 ? p.seed : p.spacing_seed, false, ',')) return false;
    }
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
    if (p.spacing_seed && !p.maxOffsetKHz()) return false;
    out = p;
    return true;
  }
  void format(char* out, size_t capacity, bool include_spacing = true) const {
    char spacing[12] = {};
    if (include_spacing && spacing_seed)
      snprintf(spacing, sizeof spacing, "%lu,", (unsigned long)spacing_seed);
    snprintf(out, capacity, "%u,%lu,%s%lu.%03lu,%lu.%03lu,%lu.%03lu,%u,%u",
        unsigned(count), (unsigned long)seed, spacing,
        (unsigned long)(low_khz / 1000), (unsigned long)(low_khz % 1000),
        (unsigned long)(high_khz / 1000), (unsigned long)(high_khz % 1000),
        (unsigned long)(bw_hz / 1000), (unsigned long)(bw_hz % 1000), unsigned(sf), unsigned(cr));
  }
};

class FrequencyHopping {
 public:
  enum class Mode : uint8_t { Off, Auto, Follow, Leader };
  enum class Clock : uint8_t { None, GPS, USB, MQTT, Local };
  static constexpr uint8_t RequestBytes = 8, TimeBytes = 14;
  static constexpr uint32_t SlotMs = 400;
  static constexpr uint32_t TxOpen = 10, TxClose = 20, TxMid = (TxOpen + TxClose) / 2;
  static constexpr uint32_t HoldMs = 90000;
  static constexpr uint32_t RecoveryMs = 10000;
  static constexpr int32_t HalfSlot = SlotMs / 2, TrackMs = 16;
  static constexpr uint16_t DefaultScanSeconds = 60, MaxScanSeconds = 3600;
  // Local acquisition policy. Never include this in the on-air plan tag.
  uint16_t scan_seconds = DefaultScanSeconds;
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
  uint8_t lastTxSlot() const { return last_tx_slot_; }
  uint32_t dataStarts() const { return data_starts_; }
  uint32_t frequencyHz(uint8_t index) const { return plan.centerHz(order_[index]); }
  uint32_t cycleMs() const { return SlotMs * plan.count; }
  uint32_t targetHz() const { return frequencyHz(watch_ == Scheduled ? index_ : watch_); }
  float targetMHz() const { return targetHz() / 1000000.0f; }
  bool scanning() const {
    return sync_.enabled && !tracking_ && !sync_.pending && !sync_.listening;
  }
  // As in Radio2, start the RX visit after a successful hardware retune.
  void tuned(uint32_t now) { if (scanning()) visit_ = now; }
  void start(const HopPlan& p, Mode m, uint32_t now, uint32_t minimum_listen_us = 0) {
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
    // Pin the rendezvous channel without changing the other shuffled positions.
    for (uint8_t i = 1; i < p.count; ++i) {
      if (order_[i] == 0) { order_[i] = order_[0]; order_[0] = 0; break; }
    }
    sync_ = Sync{};
    watch_ = Scheduled;
    candidate_ms_ = last_adjust_ms_ = 0;
    recoveries_ = data_starts_ = 0;
    last_tx_slot_ = 0;
    tracking_ = locked_ = m == Mode::Leader;
    sent_ = heard_ = sample_valid_ = originating_ = requested_ = false;
    index_ = pair_ = resume_index_ = 0;
    boundary_ = visit_ = last_sync_ = last_sample_boundary_ = now;
    const uint32_t symbol_us = ((1000000ULL << p.sf) + p.bw_hz - 1) / p.bw_hz;
    listen_until_ = TxClose + TrackMs + (12U * symbol_us + 999) / 1000;
    // Leave one extra millisecond for the resolution of millis().
    dwell_ = ((minimum_listen_us ? minimum_listen_us : 5U * symbol_us) + 999) / 1000 + 1;
  }

  bool needsStart() const { return !sync_.enabled && mode == Mode::Auto && !tracking_ && !requested_; }
  bool acquiring() const { return sync_.enabled && mode == Mode::Auto && !tracking_; }
  void requestStart(uint32_t now, uint32_t jitter) {
    if (!needsStart()) return;
    requested_ = true;
    start_at_ = now + 50U + jitter % SlotMs;
  }
  bool startDue(uint32_t now) const {
    return (requested_ && due(now, start_at_)) ||
        (!tracking_ && sync_.pending && !sync_.ask && sync_.source == Clock::None
         && due(now, sync_.fallback + SlotMs));
  }
  void tick(uint32_t now, bool mayOriginate = true, bool onChannel = true) {
    if (!active()) return;
    watch_ = Scheduled;
    if (candidate_ms_ && now - candidate_at_ >= HoldMs) candidate_ms_ = 0;
    if (tracking_ && mode != Mode::Leader && now - last_sync_ >= HoldMs) {
      tracking_ = locked_ = originating_ = false;
      candidate_ms_ = 0;
      pair_ = index_ = 0;
      boundary_ = visit_ = now;
    }
    if (!tracking_) {
      // Start a fresh scan after loss of lock. Queued data cannot skip it.
      if (mayOriginate && acquiring() && !sync_.pending && now - boundary_ >= 1000UL * scan_seconds)
        requestTime(now);
      if (sync_.listening) {
        if (!due(now, sync_.fallback)) { index_ = 0; return; }
        sync_.listening = false;
      }
      if (sync_.pending) {
        // Stay on the rendezvous channel through the entire reply window.
        index_ = 0;
        if (startDue(now) && mayOriginate) {
          // A node without a usable clock may start data, never invent UTC.
          originate(now);
        }
        return;
      }
      if (mayOriginate && startDue(now)) {
        requested_ = sent_ = heard_ = false;
        tracking_ = locked_ = originating_ = true;
        index_ = resume_index_;
        boundary_ = last_sync_ = now;
        return;
      }
      // Return to slot zero between data channels. Give the modem time to
      // retune and detect a preamble. Advance by visits, even on a slow loop.
      const uint32_t dwell = sync_.enabled && !index_ && dwell_ < TxClose ? TxClose : dwell_;
      if (onChannel && now - visit_ >= dwell) {
        if (!index_) {
          index_ = ++pair_;
          if (pair_ == plan.count - 1U) pair_ = 0;
        } else index_ = 0;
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
    if (sync_.enabled) {
      if (sync_.pending && !sync_.ask && sync_.source == Clock::None && due(now, sync_.fallback))
        sync_.pending = false;
      // Never cut the normal preamble window or shorten slot zero. The
      // driver defers a change of target while RX/TX owns the modem.
      const uint32_t offset = now - boundary_;
      if (index_ && offset >= listen_until_) {
        if (offset >= SlotMs - TrackMs) {
          // A peer up to TrackMs ahead can start before our boundary.
          // Tune early so it still has TxOpen ms for the RF switch.
          // Keep the logical slot (and both TX gates) on local time.
          watch_ = (index_ + 1U) % plan.count;
        } else if (sync_.pending || !recovering(now) || listen_until_ >= HalfSlot) {
          watch_ = 0;
        } else if (preferLate(now)) {
          // A peer 200 ms late still starts 10-19 ms AFTER the split.
          // Periodically cover that edge, then listen for unslotted joins.
          if (offset >= HalfSlot + listen_until_) watch_ = 0;
        } else if (offset >= HalfSlot) {
          // Hear late starts on this hop and early starts on the next.
          watch_ = (index_ + 1U) % plan.count;
        } else if (candidate_ms_ < 0 && favorCandidate(now)) {
          // Expect an early peer. Leave room for joins before the split.
          watch_ = 0;
        }
      }
    }
  }
  bool canStart(uint32_t now, bool preparingCad = false) const {
    if (!active()) return true;
    if (sync_.sending) return controlDue(now);
    if (sync_.enabled && (!index_ || watch_ != Scheduled)) return false;
    // Slow CAD can start early. Only the final check permits actual TX.
    return locked_ && !sent_ && !heard_ && (preparingCad || now - boundary_ >= TxOpen)
        && now - boundary_ < TxClose && (mode == Mode::Leader || now - last_sync_ < HoldMs);
  }
  void sent() {
    if (sync_.sending) return; // Dispatcher commits the control only after TX starts.
    sent_ = true;
    last_tx_slot_ = index_;
    ++data_starts_;
    // A one-way sender must keep running through full permutations. After
    // a long silence resume at the next position, not always channel zero.
    if (originating_) last_sync_ = boundary_;
    resume_index_ = (index_ + 1U) % plan.count;
  }

  // Snapshot the actual RX channel before dispatch. A pending FIFO can
  // keep hardware on the previous channel after the target has advanced.
  void capture(float mhz, uint32_t done, uint32_t airtime) {
    sample_valid_ = false;
    if (!active() || !airtime) return;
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
  bool acceptSample(uint32_t now, bool timestamp = false) {
    if (!sample_valid_ || mode == Mode::Leader) return false;
    sample_valid_ = false;
    if (sync_.enabled && !sample_index_ && !timestamp) return false;
    // Bound processing latency, not the time spent receiving the packet.
    if (now - sample_done_ >= SlotMs) return false;
    tick(now, false);
    uint32_t elapsed_slots;
    const int32_t error = tracking_ ? samplePhaseMs() : 0;
    if (tracking_ && !originating_ &&
        int32_t(sample_boundary_ - last_sample_boundary_) <= TrackMs) return false;
    const bool correcting = error < -TrackMs || error > TrackMs;
    if (correcting && !confirmDrift(now, error, timestamp)) return false;
    if (!tracking_ || correcting) {
      if (!tracking_ && sync_.ask) sync_.pending = false;
      sync_.listening = false;
      tracking_ = true;
      locked_ = correcting || mode == Mode::Auto;
      requested_ = false;
      elapsed_slots = (now - sample_boundary_) / SlotMs;
      index_ = (sample_index_ + elapsed_slots) % plan.count;
      boundary_ = sample_boundary_ + elapsed_slots * SlotMs;
      watch_ = Scheduled;
      sent_ = correcting; // Wait for a fresh slot before resuming TX.
    } else {
      // The modem may have stayed on the start frequency for many slots.
      elapsed_slots = (boundary_ + error - sample_boundary_) / SlotMs;
      locked_ = true;
      // Never move the current boundary into the future on a late RX.
      if (error <= 0 || uint32_t(error / 4) <= now - boundary_) boundary_ += error / 4;
    }
    candidate_ms_ = 0;
    originating_ = false;
    last_sample_boundary_ = sample_boundary_;
    last_sync_ = now;
    heard_ = elapsed_slots == 0;
    return true;
  }

  // Sync frames are local DIRECT CONTROL broadcasts. UTC is informational.
  // Use the actual TX phase and RX interrupt time for sub-second alignment.
  static bool isSync(const uint8_t* data, size_t len) {
    return len >= 3 && data[0] == 0xf7 && data[1] == 'H' && data[2] == 1;
  }
  static const char* clockName(Clock source) {
    switch (source) {
      case Clock::GPS: return "gps";
      case Clock::USB: return "usb";
      case Clock::MQTT: return "mqtt";
      case Clock::Local: return "local";
      default: return "none";
    }
  }
  Clock source() const { return sync_.source; }
  Clock lastSource() const { return sync_.peer; }
  uint32_t lastEpoch() const { return sync_.peer_epoch; }
  int16_t lastPeerPhaseMs() const { return sync_.peer_phase_ms; }
  uint32_t recoveries() const { return recoveries_; }
  int16_t lastAdjustmentMs() const { return last_adjust_ms_; }
  bool syncEnabled() const { return sync_.enabled; }
  const char* syncStatus() const {
    if (sync_.listening) return "listening";
    if (acquiring() && !sync_.pending) return "scanning";
    return !sync_.pending ? "idle" : sync_.ask ? "request" : "waiting";
  }
  void beginSync(uint32_t now, uint32_t random) {
    if (!active() || sync_.enabled) return;
    sync_.enabled = true;
    sync_.jitter = random;
    if (!tracking_) {
      boundary_ = visit_ = now;
      requested_ = false;
      if (mode == Mode::Auto && !scan_seconds) requestTime(now);
    }
  }
  bool clockDue(uint32_t now) const {
    // Some boards read the RTC over I2C. Keep that out of the hot RX path.
    return !sync_.sampled || now - sync_.sampled_at >= 1000U ||
        (!sync_.ask && controlDue(now) && now - sync_.sampled_at >= 100U);
  }
  void setClock(Clock source, uint32_t epoch, uint32_t now) {
    sync_.sampled = true;
    sync_.sampled_at = now;
    sync_.epoch = epoch;
    sync_.source = validEpoch(epoch) ? source : Clock::None;
  }
  bool requestTime(uint32_t now) {
    if (!active() || mode == Mode::Follow || sync_.pending) return false;
    if (!tracking_) index_ = 0;
    sync_.pending = sync_.ask = true;
    sync_.earliest = now + 50 + sync_.jitter % 300;
    return true;
  }
  bool controlDue(uint32_t now) const {
    if (!active() || !sync_.enabled || !sync_.pending || mode == Mode::Follow
        || index_ || !due(now, sync_.earliest)) return false;
    if (tracking_) {
      // Requests heard during an idle data slot converge on the next slot
      // zero. Stagger answers there too, even if the initial delay elapsed.
      const uint32_t open = sync_.ask ? TxOpen :
          (sync_.source == Clock::Local ? 140U : TxOpen) + sync_.jitter % 100;
      if (!locked_ || sent_ || now - boundary_ < open || now - boundary_ >= SlotMs - 10) return false;
    }
    if (sync_.ask) return true;
    if (sync_.source == Clock::None) return false;
    return (sync_.received && sync_.source != Clock::Local) || due(now, sync_.fallback);
  }
  uint8_t controlSize() const { return sync_.ask ? RequestBytes : TimeBytes; }
  uint8_t writeControl(uint8_t* data, uint32_t now) const {
    if (!controlDue(now)) return 0;
    data[0] = 0xf7; data[1] = 'H'; data[2] = 1;
    data[3] = sync_.ask ? 0 : uint8_t(sync_.source);
    put32(data + 4, plan.tag());
    if (!sync_.ask) {
      put32(data + 8, sync_.epoch);
      const uint16_t offset = tracking_ ? uint16_t(now - boundary_) : TxMid;
      data[12] = uint8_t(offset); data[13] = uint8_t(offset >> 8);
    }
    return controlSize();
  }
  void sendingControl(bool value) { sync_.sending = value; }
  void deferControl(uint32_t now, uint32_t delay) {
    sync_.earliest = now + (delay ? delay : 25);
  }
  void controlSent(uint32_t now, uint32_t airtime) {
    if (sync_.ask) {
      waitForReply(now + airtime, false);
    } else {
      sync_.pending = false;
      if (!tracking_) originate(now - TxMid);
      if (originating_) last_sync_ = now;
      sync_.answered = true;
      sync_.answer_at = now;
    }
    sent_ = true;
  }
  void receiveControl(const uint8_t* data, size_t len, uint32_t now) {
    const bool fresh = sample_valid_ && !sample_index_ && now - sample_done_ < SlotMs;
    sample_valid_ = false;
    if (!fresh || !sync_.enabled || !isSync(data, len) || len < RequestBytes
        || get32(data + 4) != plan.tag()) return;
    if (data[3] == 0) {
      if (len != RequestBytes) return;
      if (mode == Mode::Follow) {
        // A request carries no phase. Listen through the next rendezvous
        // without originating a schedule or extending the wait on repeats.
        if (!tracking_ && !sync_.listening) {
          sync_.listening = true;
          sync_.fallback = sample_done_ + cycleMs() + SlotMs;
          index_ = 0;
        }
        return;
      }
      if (sync_.answered && now - sync_.answer_at < cycleMs()) return;
      // Coalesce requests. Repeated joins must never keep moving the deadline.
      if (!sync_.pending || sync_.ask) waitForReply(sample_done_, true);
      else sync_.received = true;
      return;
    }
    if (len != TimeBytes || data[3] > uint8_t(Clock::Local) || !validEpoch(get32(data + 8))) return;
    const uint16_t offset = uint16_t(data[12]) | (uint16_t(data[13]) << 8);
    if (offset >= SlotMs) return;
    sample_boundary_ += TxMid - offset;
    if (mode == Mode::Leader) {
      // A fixed leader can still hear slot-zero replies long after it stops
      // hearing data. Compare slot starts, never the peers' wall clocks.
      sync_.peer_phase_ms = samplePhaseMs();
    } else {
      sample_valid_ = true;
      if (!acceptSample(now, true)) return;
    }
    sync_.peer = Clock(data[3]);
    sync_.peer_epoch = get32(data + 8);
    sync_.pending = false;
  }

 private:
  bool recovering(uint32_t now) const {
    return sync_.enabled && mode != Mode::Leader && locked_
        && (originating_ || now - last_sync_ >= RecoveryMs);
  }
  bool favorCandidate(uint32_t now) const {
    return candidate_ms_ && now - candidate_at_ < cycleMs() + SlotMs;
  }
  bool preferLate(uint32_t now) const {
    // A periodic sender can hit the same hop every cycle. Alternate the
    // window on successive visits, then favor a candidate for one cycle.
    if (favorCandidate(now)) return candidate_ms_ > 0;
    return (index_ + (boundary_ - last_sample_boundary_) / cycleMs()) & 1U;
  }
  bool confirmDrift(uint32_t now, int32_t error, bool timestamp) {
    if (!recovering(now)) return false;
    // A data frame only narrows the peer's TX start to [TxOpen, TxClose).
    // Its midpoint estimate can be 5 ms early or 4 ms late at the split.
    // Time replies carry their exact offset, so give them no extra margin.
    const int32_t early = timestamp ? 0 : TxMid - TxOpen;
    const int32_t late = timestamp ? 0 : TxClose - 1 - TxMid;
    if (error < -HalfSlot - early || error > HalfSlot + late) return false;
    // A validated time reply settles the exchange even if its phase
    // still needs confirmation. Waiting for our own fallback would park
    // the receiver on slot zero during the next peer's data preamble.
    if (timestamp) sync_.pending = false;
    // Require two distinct slots on the same shifted schedule. A
    // duplicate or isolated outlier must not move or renew our lock.
    const int32_t delta = error - candidate_ms_;
    if (!candidate_ms_ || delta < -TrackMs || delta > TrackMs) {
      candidate_ms_ = int16_t(error);
      candidate_at_ = sample_boundary_;
      return false;
    }
    if (int32_t(sample_boundary_ - candidate_at_) < int32_t(SlotMs) - TrackMs) return false;
    // Compare unmodified samples above. Bound the actual phase change,
    // including the boundary used for the next TX window.
    const int32_t adjust = error < -HalfSlot ? -HalfSlot : error > HalfSlot ? HalfSlot : error;
    sample_boundary_ += adjust - error;
    last_adjust_ms_ = int16_t(adjust);
    ++recoveries_;
    return true;
  }
  int16_t samplePhaseMs() const {
    // Compare the same position in the shuffled sequence, even when RX
    // began on the next hop early or finished after millis() wrapped.
    const uint32_t local_zero = boundary_ - index_ * SlotMs;
    const uint32_t peer_zero = sample_boundary_ - sample_index_ * SlotMs;
    const int32_t cycle = int32_t(cycleMs());
    int32_t phase = int32_t(peer_zero - local_zero) % cycle;
    if (phase > cycle / 2) phase -= cycle;
    if (phase < -cycle / 2) phase += cycle;
    return int16_t(phase); // Half the longest cycle is 25,600 ms.
  }
  struct Sync {
    uint32_t jitter = 0, epoch = 0, peer_epoch = 0, earliest = 0, fallback = 0, answer_at = 0;
    uint32_t sampled_at = 0;
    int16_t peer_phase_ms = 0;
    Clock source = Clock::None, peer = Clock::None;
    bool enabled = false, pending = false, ask = false, received = false;
    bool sending = false, answered = false, sampled = false, listening = false;
  } sync_;
  static bool validEpoch(uint32_t t) { return t >= 1704067200U && t < 4102444800U; }
  static bool due(uint32_t now, uint32_t deadline) { return int32_t(now - deadline) >= 0; }
  static uint32_t get32(const uint8_t* p) {
    return uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 | uint32_t(p[3]) << 24;
  }
  static void put32(uint8_t* p, uint32_t v) {
    for (unsigned i = 0; i < 4; ++i) p[i] = uint8_t(v >> (8 * i));
  }
  void waitForReply(uint32_t end, bool received) {
    sync_.pending = true;
    sync_.ask = false;
    sync_.received = received;
    sync_.earliest = end + 15 + sync_.jitter % 110;
    sync_.fallback = end + cycleMs() + 30 + sync_.jitter % 180;
  }
  void originate(uint32_t now) {
    sync_.pending = requested_ = sent_ = heard_ = false;
    tracking_ = locked_ = originating_ = true;
    index_ = 0;
    boundary_ = last_sync_ = last_sample_boundary_ = now;
  }
  uint32_t listen_until_ = 0;
  static constexpr uint8_t Scheduled = HopPlan::MaxChannels;
  uint8_t watch_ = Scheduled, last_tx_slot_ = 0;
  uint32_t candidate_at_ = 0, recoveries_ = 0, data_starts_ = 0;
  int16_t candidate_ms_ = 0, last_adjust_ms_ = 0;
  uint8_t order_[HopPlan::MaxChannels] = {};
  uint8_t index_ = 0, pair_ = 0, sample_index_ = 0, resume_index_ = 0;
  uint32_t boundary_ = 0, visit_ = 0, last_sync_ = 0, dwell_ = 0, sample_boundary_ = 0;
  uint32_t sample_done_ = 0, last_sample_boundary_ = 0;
  uint32_t start_at_ = 0;
  bool originating_ = false, requested_ = false;
  bool tracking_ = false, locked_ = false, sent_ = false, heard_ = false, sample_valid_ = false;
};
} // namespace mesh
