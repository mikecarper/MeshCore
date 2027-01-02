#pragma once

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

// Only the STM32WL repeater has the single-profile, headless FHSS image.
// It runs the full sync service from Mesh::loop before the dispatcher.
#if defined(STM32_PLATFORM) && MESH_FHSS_ONLY && !MESH_ROLE_COMPANION && defined(WIO_E5_MINI_NO_EXTERNAL_SENSORS)
#define MESH_MINI_FHSS_REPEATER 1
#else
#define MESH_MINI_FHSS_REPEATER 0
#endif

namespace mesh {

// Channel placement and hop order use independent seeds.
// Keep parsing and channel arithmetic independent of libc float conversion.
struct HopPlan {
  static constexpr uint8_t MaxChannels = 128;
  static constexpr uint16_t DefaultPreamble = 32;
  static constexpr uint8_t MaxSkips = 8;
  uint32_t network = 0;
  uint32_t seed = 1;
  uint32_t spacing_seed = 0;
  uint32_t low_khz = 902000, high_khz = 928000;
  uint32_t bw_hz = 125000;
  uint32_t sync_bw_hz = 0;  // Zero inherits the data bandwidth.
  uint32_t sync_khz = 0;    // Zero uses the calculated sync center.
  uint8_t count = 64, sf = 7, cr = 5, sync_channel = 0;
  bool overlap = false;
  // Low seven bits omit the first interior grid position (zero disables).
  // Bit 7 puts sync midway across two bins, still using a single slot.
  uint8_t grid = 0;
  uint8_t more_skips[MaxSkips - 1] = {}; // Sorted raw bin indices, then zeros.
  uint8_t sync_sf = 0;  // Zero inherits the data SF.
  uint16_t preamble = DefaultPreamble;

  // The static channel also carries ordinary MeshCore frames. Keep its
  // preamble fixed even when the data hops use a different modem.
  uint16_t preambleSymbols(bool sync) const { return sync ? DefaultPreamble : preamble; }
  uint16_t automaticDataPreamble() const {
    // ceil(8192 us / (8 * symbol_us)). Use integer arithmetic so all
    // boards derive the same preamble and plan tag.
    if (sf < 5 || sf > 12 || !bw_hz || bw_hz > UINT32_MAX / 1024U) return DefaultPreamble;
    const uint32_t groups = (1024U * bw_hz - 1) / (1000000U << sf) + 1;
    return groups > 4 ? uint16_t(groups * 8) : DefaultPreamble;
  }
  uint8_t options() const { return sync_channel | (overlap ? 0x80 : 0); }
  uint8_t skip() const { return grid & 0x7f; }
  bool pairedSync() const { return grid & 0x80; }
  uint8_t skipped(uint8_t i) const { return i ? more_skips[i - 1] : skip(); }
  uint32_t bins() const {
    uint8_t n = 0;
    while (n < MaxSkips && skipped(n)) ++n;
    return count + n + pairedSync();
  }
  uint32_t binFor(uint8_t channel) const {
    uint32_t bin = channel + (pairedSync() && channel > sync_channel);
    for (uint8_t i = 0; i < MaxSkips && skipped(i) && skipped(i) <= bin; ++i) ++bin;
    return bin;
  }
  uint32_t spanHz() const { return (high_khz - low_khz) * 1000U; }
  bool needsOverlap() const { return uint64_t(bw_hz) * bins() > spanHz(); }
  bool validSpacing() const {
    if (sync_khz && (sync_khz < low_khz || sync_khz > high_khz || pairedSync())) return false;
    if (grid && (bins() > MaxChannels || needsOverlap())) return false;
    for (uint8_t i = 0; i < MaxSkips; ++i) {
      const uint8_t pos = skipped(i);
      if (!pos) continue;
      if (pos + 1U >= bins() || (i && (!skipped(i - 1) || skipped(i - 1) >= pos))
          || (pairedSync() && pos == binFor(sync_channel) + 1U)) return false;
    }
    if (needsOverlap() && (!overlap || spanHz() <= bw_hz
        || spanHz() - bw_hz - (bw_hz & 1U) < count - 1U)) return false;
    if (spacing_seed && !maxOffsetKHz()) return false;
    if (!sync_bw_hz && !sync_khz) return true;
    const uint32_t width = sync_bw_hz ? sync_bw_hz : bw_hz;
    if (width > spanHz()) return false;
    // Preserve the data grid. Check the actual shifted sync center and
    // its neighbors, including an outermost sync channel.
    const uint32_t center = centerHz(sync_channel);
    const uint32_t half = (width + 1U) / 2U;
    if (center - low_khz * 1000U < half || high_khz * 1000U - center < half) return false;
    const uint32_t separation = overlap ? 1U : (uint64_t(width) + bw_hz + 1U) / 2U;
    return (!sync_channel || center >= centerHz(sync_channel - 1) + uint64_t(separation))
        && (sync_channel + 1 == count || centerHz(sync_channel + 1) >= center + uint64_t(separation));
  }

  uint32_t maxOffsetKHz() const {
    const uint32_t width = needsOverlap() ? (spanHz() - bw_hz - (bw_hz & 1U)) / (count - 1U) : spanHz() / bins();
    // Use whole kHz offsets and leave at least 1 kHz for tuning quantization.
    const uint32_t guard = overlap ? 1000U : bw_hz + 1000U;
    return width > guard ? (width - guard) / 2000U : 0;
  }
  uint32_t centerHz(uint8_t channel) const {
    if (sync_khz && channel == sync_channel) return sync_khz * 1000U;
    // On a dense grid, put the outer centers half a bandwidth inside
    // the selected edges. Keep legacy bin centers on all wider grids.
    uint32_t center;
    if (needsOverlap()) {
      const uint32_t steps = count - 1U;
      const uint32_t margin = (bw_hz + 1U) / 2U;
      center = low_khz * 1000U + margin
          + uint32_t((uint64_t(spanHz() - 2U * margin) * channel + steps / 2U) / steps);
    } else {
      const uint32_t bin = binFor(channel);
      const uint32_t pos = 2U * bin + 1U + (pairedSync() && channel == sync_channel);
      center = low_khz * 1000U + uint32_t((uint64_t(spanHz()) * pos + bins()) / (2U * bins()));
    }
    if (!spacing_seed || !channel) return center;
    // Deterministic per-channel integer mixing, with no state shared with
    // Fisher-Yates. Lookup stays constant time even for a late RX interrupt.
    uint32_t v = spacing_seed + 0x9e3779b9U * channel;
    v = (v ^ (v >> 16)) * 0x85ebca6bU;
    v = (v ^ (v >> 13)) * 0xc2b2ae35U;
    v ^= v >> 16;
    const uint32_t limit = maxOffsetKHz();
    const uint32_t shifted = center - limit * 1000U + (v % (2U * limit + 1U)) * 1000U;
    const uint32_t upper = high_khz * 1000U - (bw_hz + 1U) / 2U;
    return overlap && shifted > upper ? upper : shifted;
  }
  float bandwidth(bool sync = false) const { return (sync && sync_bw_hz ? sync_bw_hz : bw_hz) / 1000.0f; }
  uint8_t spreadingFactor(bool sync) const { return sync && sync_sf ? sync_sf : sf; }
  uint8_t packedSF() const { return sf | (sync_sf << 4); }
  bool operator==(const HopPlan& other) const {
    // The sync SF occupies the former padding byte before the preamble.
    static_assert(sizeof(HopPlan) == 8 * sizeof(uint32_t) + 7 + MaxSkips - 1 + sizeof preamble,
                  "HopPlan comparison requires a layout without padding");
    return !memcmp(this, &other, sizeof *this);
  }
  // Stable across machines. This is a network discriminator, not authentication.
  uint32_t tag() const {
    uint32_t h = 2166136261U;
    const uint32_t fields[] = {seed, spacing_seed, low_khz, high_khz, bw_hz, count, packedSF(), cr};
    for (uint32_t value : fields) h = (h ^ value) * 16777619U;
    // Preserve the deployed plan tag and packet size on default plans.
    if (options()) h = (h ^ options()) * 16777619U;
    if (preamble != DefaultPreamble) h = (h ^ (0x10000U | preamble)) * 16777619U;
    if (sync_bw_hz) h = (h ^ (0x80000000U | sync_bw_hz)) * 16777619U;
    if (grid) h = (h ^ (0x40000000U | grid)) * 16777619U;
    if (sync_khz) h = (h ^ (0x20000000U | sync_khz)) * 16777619U;
    for (uint8_t pos : more_skips) {
      if (!pos) break;
      h = (h ^ (0x10000000U | pos)) * 16777619U;
    }
    if (network) h = ((h ^ 0x08000000U) * 16777619U ^ network) * 16777619U;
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
  // Read one comma-terminated field. A slash in a later field must not
  // make a single bandwidth look like a pair (e.g. 125,6/7,5).
  static bool pair(const char*& s, uint32_t& data, uint32_t& sync, bool decimal) {
    const char* end = strpbrk(s, "/,");
    sync = 0;
    if (!end || !number(s, data, decimal, *end) || !data) return false;
    if (*end == '/' && (!number(s, sync, decimal, ',') || !sync)) return false;
    if (sync == data) sync = 0;
    return true;
  }
  static bool parse(const char* s, HopPlan& out, uint8_t saved_options = 0) {
    // A final 8 can be CR or preamble. The alternative would put the
    // old bandwidth in the integer SF field. No supported BW is 5..12
    // whole kHz, so the trailing form cannot consume a valid old plan.
    return parseFields(s, out, saved_options, true) || parseFields(s, out, saved_options, false);
  }
  static bool parseFields(const char* s, HopPlan& out, uint8_t saved_options, bool trailing) {
    HopPlan p;
    p.sync_channel = saved_options & 0x7f;
    p.overlap = saved_options & 0x80;
    uint32_t n, spreading, sync_spreading, coding;
    // count[:bin...][@network]. The separate sync field may also use @.
    for (uint8_t i = 0; ; ++i) {
      const char* end = strpbrk(s, ":@,");
      uint32_t value;
      if (!end || !number(s, value, false, *end)) return false;
      if (!i) {
        if (value < 2 || value > MaxChannels) return false;
        n = value;
      } else {
        if (i > MaxSkips || !value || value >= MaxChannels) return false;
        if (i == 1) p.grid = uint8_t(value);
        else p.more_skips[i - 2] = uint8_t(value);
      }
      if (*end == ':') continue;
      if (*end == '@' && !number(s, p.network, false, ',')) return false;
      break;
    }
    // The radio tuple is low, high, dataBW[/syncBW], dataSF[/syncSF], CR[, preamble].
    // Count delimiters so a frequency can never be mistaken for a seed.
    unsigned commas = 0;
    for (const char* q = s; *q; ++q) if (*q == ',') ++commas;
    if (trailing && commas) --commas;
    if (commas < 4 || commas > 8) return false;
    for (unsigned i = 0; i < commas - 4; ++i) {
      if (*s == ',') ++s;
      else if (!strncmp(s, "default,", 8)) s += 8;
      else {
        uint32_t value;
        const bool fixed = i == 2 && strchr(s, '@');
        const bool paired = i == 2 && strchr(s, '+');
        if (!number(s, value, false, fixed ? '@' : paired ? '+' : ',')) return false;
        if (fixed) {
          if (!number(s, p.sync_khz, true, ',') || !p.sync_khz) return false;
        } else if (paired) {
          if (*s++ != ',') return false;
          p.grid |= 0x80;
        }
        if (i == 0) p.seed = value;
        else if (i == 1) p.spacing_seed = value;
        else if (i == 2 && value < n) p.sync_channel = uint8_t(value);
        else if (i == 3 && value <= 1) p.overlap = value;
        else return false;
      }
    }
    if (!number(s, p.low_khz, true, ',') || !number(s, p.high_khz, true, ',')
        || !pair(s, p.bw_hz, p.sync_bw_hz, true)
        || !pair(s, spreading, sync_spreading, false) || spreading < 5 || spreading > 12
        || (sync_spreading && (sync_spreading < 5 || sync_spreading > 12))
        || !number(s, coding, false, trailing ? ',' : 0) || coding < 4 || coding > 8
        || p.low_khz < 137000 || p.high_khz > 2500000 || p.high_khz <= p.low_khz)
      return false;
    p.sf = uint8_t(spreading);
    if (trailing && strcmp(s, "default") && strcmp(s, "auto") && strcmp(s, "0")) {
      uint32_t symbols;
      if (!number(s, symbols, false, 0) || symbols < 8 || symbols > 65528) return false;
      p.preamble = uint16_t(symbols);
    } else p.preamble = p.automaticDataPreamble();
    p.count = uint8_t(n);
    p.sync_sf = uint8_t(sync_spreading);
    p.cr = uint8_t(coding);
    if (p.sync_channel >= p.count || !p.validSpacing()) return false;
    out = p;
    return true;
  }
  void format(char* out, size_t capacity, bool include_options = true) const {
    char syncSF[5] = {};
    if (sync_sf) snprintf(syncSF, sizeof syncSF, "/%u", unsigned(sync_sf));
#if MESH_MINI_FHSS_REPEATER
    // This image always stores binary plans. Print all options in one pass.
    char pin[16] = {};
    if (sync_khz) snprintf(pin, sizeof pin, "@%lu.%03lu", (unsigned long)(sync_khz / 1000),
        (unsigned long)(sync_khz % 1000));
    else if (pairedSync()) pin[0] = '+';
#else
    char extra[44] = {};
    if (include_options && sync_khz)
      snprintf(extra, sizeof extra, "%lu,%lu,%u@%lu.%03lu,%u,", (unsigned long)seed, (unsigned long)spacing_seed,
          unsigned(sync_channel), (unsigned long)(sync_khz / 1000), (unsigned long)(sync_khz % 1000), unsigned(overlap));
    else if (include_options && (options() || pairedSync()))
      snprintf(extra, sizeof extra, "%lu,%lu,%u%s,%u,", (unsigned long)seed, (unsigned long)spacing_seed,
          unsigned(sync_channel), pairedSync() ? "+" : "", unsigned(overlap));
    else if (include_options && spacing_seed)
      snprintf(extra, sizeof extra, "%lu,%lu,", (unsigned long)seed, (unsigned long)spacing_seed);
    else if (include_options || !sync_bw_hz)
      snprintf(extra, sizeof extra, "%lu,", (unsigned long)seed);
#endif
    // FHS6 stores both seeds and the sync width outside the text field.
    char suffix[4 * MaxSkips + 12] = {};
    if (include_options) {
      size_t at = 0;
      for (uint8_t i = 0; i < MaxSkips && skipped(i); ++i)
        at += snprintf(suffix + at, sizeof suffix - at, ":%u", unsigned(skipped(i)));
      if (network) snprintf(suffix + at, sizeof suffix - at, "@%lu", (unsigned long)network);
    }
#if MESH_MINI_FHSS_REPEATER
    const uint32_t width = sync_bw_hz ? sync_bw_hz : bw_hz;
    snprintf(out, capacity, "%u%s,%lu,%lu,%u%s,%u,%lu.%03lu,%lu.%03lu,%lu.%03lu/%lu.%03lu,%u%s,%u,%u",
        unsigned(count), suffix, (unsigned long)seed, (unsigned long)spacing_seed,
        unsigned(sync_channel), pin, unsigned(overlap), (unsigned long)(low_khz / 1000),
        (unsigned long)(low_khz % 1000), (unsigned long)(high_khz / 1000),
        (unsigned long)(high_khz % 1000), (unsigned long)(bw_hz / 1000),
        (unsigned long)(bw_hz % 1000), (unsigned long)(width / 1000),
        (unsigned long)(width % 1000), unsigned(sf), syncSF, unsigned(cr), unsigned(preamble));
#else
    char sync[14] = {};
    if (include_options && sync_bw_hz)
      snprintf(sync, sizeof sync, "/%lu.%03lu", (unsigned long)(sync_bw_hz / 1000), (unsigned long)(sync_bw_hz % 1000));
    int used = snprintf(out, capacity, "%u%s,%s%lu.%03lu,%lu.%03lu,%lu.%03lu%s,%u%s,%u",
        unsigned(count), suffix, extra,
        (unsigned long)(low_khz / 1000), (unsigned long)(low_khz % 1000),
        (unsigned long)(high_khz / 1000), (unsigned long)(high_khz % 1000),
        (unsigned long)(bw_hz / 1000), (unsigned long)(bw_hz % 1000), sync, unsigned(sf), syncSF, unsigned(cr));
    if (include_options && (preamble != DefaultPreamble || automaticDataPreamble() != DefaultPreamble)
        && used >= 0 && size_t(used) < capacity)
      snprintf(out + used, capacity - used, ",%u", unsigned(preamble));
#endif
  }
};

class FrequencyHopping {
 public:
  enum class Mode : uint8_t { Off, Auto, Follow, Leader };
  enum class Clock : uint8_t { None, GPS, USB, MQTT, Local };
  static constexpr uint8_t RequestBytes = 8, TimeBytes = 14;
  static constexpr uint32_t SlotMs = 400;
  static constexpr uint32_t TxOpen = 10, TxClose = 20, TxMid = (TxOpen + TxClose) / 2;
  // Allow the peer to rearm RX between packets. Leave the last TrackMs
  // for the usual early tuning of the next hop.
  static constexpr uint32_t BurstGapMs = 5;
  static constexpr uint32_t AcquisitionMs = 90000;
  static constexpr uint32_t MinHoldMs = 180000, MaxHoldMs = 900000;
  static constexpr uint32_t RecoveryMs = 10000;
  static constexpr int32_t HalfSlot = SlotMs / 2, TrackMs = 16;
  static constexpr uint16_t DefaultScanSeconds = 60, MaxScanSeconds = 3600;
  static constexpr uint16_t DefaultPulseSeconds = 60, MaxPulseSeconds = 3600;
  // Local timing policies. Never include these in the on-air plan tag.
  uint16_t scan_seconds = DefaultScanSeconds;
  uint16_t pulse_seconds = DefaultPulseSeconds;
  HopPlan plan;
  Mode mode = Mode::Off;
  bool strict = false;

  bool active() const { return mode != Mode::Off; }
  const char* status() const {
    if (!active()) return "off";
    if (mode == Mode::Leader) return "leader";
    if (originating_) return "originating";
    return !tracking_ ? "search" : locked_ ? "locked" : "tentative";
  }
  uint8_t slot() const { return index_; }
  uint8_t syncSlot() const { return sync_slot_; }
  uint8_t lastTxSlot() const { return last_tx_slot_; }
  uint32_t dataStarts() const { return data_starts_; }
  uint32_t rejected() const { return rejected_; }
  uint32_t locks() const { return locks_; }
  uint32_t losses() const { return losses_; }
  uint32_t airtimeBlocks() const { return airtime_blocks_; }
  void formatStats(char* out, size_t size, uint32_t now) const {
    snprintf(out, size, "> net=%lu tag=%08lX reject=%lu untagged=%lu locks=%lu losses=%lu age_s=%lu air_block=%lu",
        (unsigned long)plan.network, (unsigned long)plan.tag(), (unsigned long)rejected_,
        (unsigned long)untagged_, (unsigned long)locks_, (unsigned long)losses_,
        (unsigned long)(tracking_ ? (now - last_sync_) / 1000 : 0), (unsigned long)airtime_blocks_);
  }
  uint32_t tuneFailures() const { return tune_failures_; }
  void noteTuneFailure() { ++tune_failures_; }
  uint32_t lockHoldMs() const {
    return locked_ && !originating_ && mode != Mode::Leader ? hold_ms_ : 0;
  }
  uint32_t frequencyHz(uint8_t index) const { return plan.centerHz(order_[index]); }
  uint32_t cycleMs() const { return SlotMs * plan.count; }
  uint32_t nextBoundary() const { return boundary_ + SlotMs; }
  uint32_t targetHz() const { return frequencyHz(watch_ == Scheduled ? index_ : watch_); }
  bool targetingSync() const { return (watch_ == Scheduled ? index_ : watch_) == sync_slot_; }
  float targetMHz() const { return targetHz() / 1000000.0f; }
  bool scanning() const {
    return sync_.enabled && !tracking_ && !sync_.pending && !sync_.listening;
  }
  // As in Radio2, start the RX visit after a successful hardware retune.
  void tuned(uint32_t now, uint32_t settle_ms = 0) {
    if (!scanning()) return;
    visit_ = now;
    // Allow one extra millisecond for a settled RSSI sample (6 -> 7 ms
    // on SX126x at SF7/BW125). Never stretch a fast sweep to a long settle.
    if (settle_ms == dwell_ + 1) dwell_ = settle_ms;
  }
  bool scanSampleDue(uint32_t now, uint32_t settle_ms) const {
    return scanning() && index_ != sync_slot_ && now - visit_ >= dwell_
        && now - visit_ >= settle_ms;
  }
  // A late arrival may see energy without a decodable preamble. Compare
  // the same frequency between visits so a steady carrier cannot pin RX.
  // The hint only changes which data frequency to try after visiting sync.
  void scanSignal(uint32_t now, float dbm) {
    if (!scanSampleDue(now, 0) || !(dbm >= -155 && dbm <= -1)) return;
    ++scan_samples_;
    const uint8_t previous = scan_rssi_[index_];
    const uint8_t current = uint8_t(-dbm);
    scan_rssi_[index_] = current;
    if (previous < current + HintRiseDb || hintActive(now)) return;
    hint_slot_ = index_;
    hint_at_ = now;
    try_hint_ = true;
    ++hints_;
  }
  uint32_t scanHints() const { return hints_; }
  uint32_t scanSamples() const { return scan_samples_; }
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
    // Keep the legacy permutation even when another channel carries sync.
    for (uint8_t i = 1; i < p.count; ++i) {
      if (order_[i] == 0) { order_[i] = order_[0]; order_[0] = 0; break; }
    }
    sync_slot_ = 0;
    for (uint8_t i = 1; i < p.count; ++i) {
      if (order_[i] == p.sync_channel) { sync_slot_ = i; break; }
    }
    sync_ = Sync{};
    memset(scan_rssi_, 0, sizeof scan_rssi_);
    hint_slot_ = Scheduled;
    scan_samples_ = hints_ = 0;
    noteActivity(now);
    watch_ = Scheduled;
    candidate_ms_ = last_adjust_ms_ = 0;
    recoveries_ = data_starts_ = tune_failures_ = 0;
    locks_ = losses_ = rejected_ = untagged_ = airtime_blocks_ = 0;
    last_tx_slot_ = 0;
    burst_end_ = 0;
    tracking_ = locked_ = m == Mode::Leader;
    sent_ = heard_ = sample_valid_ = originating_ = requested_ = false;
    sample_index_ = Scheduled;
    last_sample_valid_ = false;
    index_ = pair_ = resume_index_ = sync_slot_;
    boundary_ = visit_ = last_sync_ = last_sample_boundary_ = now;
    hold_ms_ = AcquisitionMs;
    // SF12 fits in 32 bits. Subtract before division to round up safely.
    const uint32_t symbol_us = ((1000000U << p.sf) - 1) / p.bw_hz + 1;
    listen_until_ = TxClose + TrackMs + (12U * symbol_us + 999) / 1000;
    // Leave one extra millisecond for the resolution of millis().
    dwell_ = ((minimum_listen_us ? minimum_listen_us : 5U * symbol_us) + 999) / 1000 + 1;
    sync_dwell_ = 0;
    if (p.sync_bw_hz || p.sync_sf) {
      const uint32_t width = p.sync_bw_hz ? p.sync_bw_hz : p.bw_hz;
      const uint32_t sync_us = ((1000000U << p.spreadingFactor(true)) - 1) / width + 1;
      sync_dwell_ = (5U * sync_us + 999) / 1000 + 1;
    }
  }

  bool needsStart() const { return !MESH_MINI_FHSS_REPEATER && !sync_.enabled && mode == Mode::Auto && !tracking_ && !requested_; }
  bool acquiring() const { return sync_.enabled && mode == Mode::Auto && !tracking_; }
  bool awaitingLock() const { return active() && !locked_; }
  bool usingDataPhase() const { return tracking_ && sync_.data_phase; }
  void requestStart(uint32_t now, uint32_t jitter) {
    if (!needsStart()) return;
    requested_ = true;
    start_at_ = now + 50U + jitter % SlotMs;
  }
  bool startDue(uint32_t now) const {
    return (!MESH_MINI_FHSS_REPEATER && requested_ && due(now, start_at_)) ||
        (!tracking_ && sync_.pending && !sync_.ask && sync_.source == Clock::None
         && due(now, sync_.fallback + SlotMs));
  }
  void tick(uint32_t now, bool mayOriginate = true, bool onChannel = true) {
    if (!active()) return;
    watch_ = Scheduled;
    if (candidate_ms_ && now - candidate_at_ >= AcquisitionMs) candidate_ms_ = 0;
    if (tracking_ && mode != Mode::Leader && now - last_sync_ >= hold_ms_) {
      hint_slot_ = Scheduled;
      memset(scan_rssi_, 0, sizeof scan_rssi_);
      if (locked_) ++losses_;
      tracking_ = locked_ = originating_ = false;
      burst_end_ = 0;
      last_sample_valid_ = false;
      hold_ms_ = AcquisitionMs;
      sync_.data_phase = false;
      candidate_ms_ = 0;
      pair_ = index_ = sync_slot_;
      boundary_ = visit_ = now;
    }
    if (!tracking_) {
      // Start a fresh scan after loss of lock. Queued data cannot skip it.
      if (mayOriginate && acquiring() && !sync_.pending && now - boundary_ >= 1000UL * scan_seconds)
        requestTime(now);
      if (sync_.listening) {
        if (!due(now, sync_.fallback)) { index_ = sync_slot_; return; }
        sync_.listening = false;
      }
      if (sync_.pending) {
        // Stay on the rendezvous channel through the entire reply window.
        index_ = sync_slot_;
        if (startDue(now) && mayOriginate) {
          // A node without a usable clock may start data, never invent UTC.
          originate(now);
        }
        return;
      }
      if (!MESH_MINI_FHSS_REPEATER && mayOriginate && startDue(now)) {
        requested_ = sent_ = heard_ = false;
        tracking_ = locked_ = originating_ = true;
        index_ = resume_index_;
        boundary_ = last_sync_ = now;
        return;
      }
      // Return to sync between data channels. Give the modem time to
      // retune and detect a preamble. Advance by visits, even on a slow loop.
      uint32_t dwell = dwell_;
      if (sync_.enabled && index_ == sync_slot_) {
        if (sync_dwell_) dwell = sync_dwell_;
        if (dwell < TxClose) dwell = TxClose;
      }
      if (onChannel && now - visit_ >= dwell) {
        if (index_ == sync_slot_) {
          index_ = nextScanSlot(now);
        } else index_ = sync_slot_;
        visit_ = now;
      }
      return;
    }
    const uint32_t slots = (now - boundary_) / SlotMs;
    if (slots) {
      boundary_ += slots * SlotMs;
      index_ = (index_ + slots) % plan.count;
      sent_ = heard_ = sync_.skip_pulse = false;
      burst_end_ = 0;
    }
    if (sync_.enabled) {
      if (sync_.pending && !sync_.ask && sync_.source == Clock::None && due(now, sync_.fallback))
        sync_.pending = false;
      // Give the first data hop the same tuning lead as later hops.
      // A pending exchange owns the sync slot through its end. The driver
      // also defers retuning on preamble, pending RX or active TX.
      const uint32_t offset = now - boundary_;
      // Keep listening through a follow-up's latest start and preamble.
      // An idle hop still returns to sync after the normal opening window.
      if (burst_end_ && offset < SlotMs - TrackMs &&
          offset < burst_end_ + (sent_ ? TxClose : listen_until_)) return;
      if (offset >= listen_until_ && (index_ != sync_slot_ || !sync_.pending)) {
        if (offset >= SlotMs - TrackMs) {
          // A peer up to TrackMs ahead can start before our boundary.
          // Tune early so it still has TxOpen ms for the RF switch.
          // Keep the logical slot (and both TX gates) on local time.
          watch_ = (index_ + 1U) % plan.count;
        } else if (index_ == sync_slot_) {
          return; // No half-slot drift search during the sync window.
        } else if (sync_.pending || !recovering(now) || listen_until_ >= HalfSlot) {
          watch_ = sync_slot_;
        } else if (preferLate(now)) {
          // A peer 200 ms late still starts 10-19 ms AFTER the split.
          // Periodically cover that edge, then listen for unslotted joins.
          if (offset >= HalfSlot + listen_until_) watch_ = sync_slot_;
        } else if (offset >= HalfSlot) {
          // Hear late starts on this hop and early starts on the next.
          watch_ = (index_ + 1U) % plan.count;
        } else if (candidate_ms_ < 0 && favorCandidate(now)) {
          // Expect an early peer. Leave room for joins before the split.
          watch_ = sync_slot_;
        }
      }
    }
  }
  bool inBurst() const { return sent_ && burst_end_; }
  bool strictData() const {
    return strict && active() && !(sync_.enabled && targetingSync());
  }
  // Keep the full preamble when testing a follow-up. A shorter one is a
  // last resort for a frame that needs an entire unused 400 ms allowance.
  // A zero result means that even eight symbols cannot fit.
  uint16_t dataPreamble(int bytes) const {
    if (targetingSync()) return HopPlan::DefaultPreamble;
    if (!strictData() || sent_) return plan.preamble;
    const unsigned sf = plan.sf;
    const int de = (1000U << sf) >= 16U * plan.bw_hz || (plan.low_khz > 1000000 && sf > 10);
    const int blocks = (2 * bytes + (sf <= 6 ? 8 : 10) - 2 * de) / (sf - 2 * de);
    // Quarter symbols in 2/5 second, minus LoRa's fixed 4.25/6.25
    // symbols and the explicit-header, CRC-enabled payload.
    const int quarters = (8U * plan.bw_hz) / (5U << sf);
    const int room = (quarters - (sf <= 6 ? 25 : 17)) / 4 - 8 - blocks * plan.cr;
    if (room >= plan.preamble) return plan.preamble;
    if (room < 8) return 0;
    return room > HopPlan::DefaultPreamble ? HopPlan::DefaultPreamble : room;
  }
  bool canStart(uint32_t now, bool preparingCad = false, bool syncGroup = false,
                uint32_t airtime = 0) const {
    if (syncGroup || sync_.sending_group) {
      // The target also visits sync between data windows. Keep the entire
      // request/reply exchange and any due pulse ahead of local group traffic.
      return active() && sync_.enabled && !sync_.pending && !sync_.listening
          && targetingSync()
          && (!tracking_ || now - boundary_ < SlotMs - TrackMs) && !controlDue(now);
    }
    if (!active()) return true;
    if (sync_.sending) return controlDue(now);
    if (sync_.enabled && (index_ == sync_slot_ || watch_ != Scheduled)) return false;
    if (!locked_ || heard_ || (mode != Mode::Leader && now - last_sync_ >= hold_ms_)) return false;
    const uint32_t offset = now - boundary_;
    // Only the first packet supplies phase or may span a slot boundary.
    if (!sent_) return (preparingCad || offset >= TxOpen) && offset < TxClose;
    return burst_end_ && offset >= burst_end_ + BurstGapMs && offset < burst_end_ + TxClose
        && offset < SlotMs - TrackMs && airtime <= SlotMs - TrackMs - offset;
  }
  // The fixed rendezvous frequency has separate operating requirements.
  // Charge 902-928 MHz data by physical center, even after a plan change.
  // Keep each full charge until one window past its estimated end.
  bool limited() const {
    if (!active() || (sync_.enabled && targetingSync())) return false;
    const uint32_t center = targetHz();
    return center >= 902000000U && center <= 928000000U;
  }
  bool permitsAirtime(uint32_t now, uint32_t ms) {
    if (strictData() && (!ms || ms > SlotMs)) return false;
    if (!limited()) return true;
    if (ms && ms <= UINT32_MAX / 1000U) {
      const auto key = airKey();
      // A long packet can occupy an unused center for multiple slots.
      // It takes the whole allowance until one window after its estimated
      // end. Short packets still share the allowance as before.
      uint32_t used = airtimeCost(ms);
      // Reuse one entry per slot. Select a free entry during admission
      // but only charge it if the modem actually starts transmitting.
      if (!inBurst()) charge_ = ChargeCount;
      for (unsigned i = 0; i < ChargeCount; ++i) {
        auto& tx = charges_[i];
        if (tx.expired(now)) {
          tx.cost = 0;
          if (charge_ == ChargeCount) charge_ = i;
        } else if (tx.khz == key) used += tx.cost;
      }
      if (charge_ < ChargeCount && used <= SlotMs) return true;
    }
    if (!airtime_blocks_ || blocked_boundary_ != boundary_) {
      ++airtime_blocks_;
      blocked_boundary_ = boundary_;
    }
    return false;
  }
  void sent(uint32_t now, uint32_t ms = 0, bool tagged = true) {
    if (sync_.sending || sync_.sending_group) return;
    if (ms && limited() && charge_ < ChargeCount) {
      auto& tx = charges_[charge_];
      tx.khz = airKey();
      tx.cost += airtimeCost(ms);
      tx.expires = now + ms + (plan.bw_hz < 250000 ? 20000U : 10000U);
    }
    const uint32_t end = now - boundary_ + ms;
    burst_end_ = tagged && ms && end < SlotMs - TrackMs ? end : 0;
    noteActivity(now);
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
    continuation_ = false;
    sample_index_ = Scheduled;
    if (!active()) return;
    for (uint8_t i = 0; i < plan.count; ++i) {
      if (mhz == frequencyHz(i) / 1000000.0f) {
        sample_index_ = i;
        sample_done_ = done;
        sample_boundary_ = done - airtime - TxMid;
        sample_valid_ = airtime != 0;
        break;
      }
    }
  }
  bool consumeSyncReception() {
    // Classify the actual RX frequency, even with an unavailable airtime
    // estimate or a pending FIFO that outlives the scheduled visit.
    if (!sync_.enabled || sample_index_ != sync_slot_) return false;
    sample_valid_ = false;
    sample_index_ = Scheduled;
    return true;
  }
  // Reserved MeshCore version. Only hopped data carries this outer header.
  // Leave full-size frames intact and ineligible for timing.
  static constexpr uint8_t DataMarker = 0xfd, ContinuationMarker = 0xfc, DataBytes = 5;
  static bool dataMarker(uint8_t b) { return b == DataMarker || b == ContinuationMarker; }
  static int wireSize(int len) { return len <= 255 - DataBytes ? len + DataBytes : len; }
  bool sendingTiming() const { return sync_.sending; }
  void wrapData(uint8_t* raw, int len) const {
    memmove(raw + DataBytes, raw, len);
    // A legacy receiver backdates the start using the plan preamble.
    // Reuse the non-timing marker so a shorter TX cannot shift its clock.
    raw[0] = inBurst() || dataPreamble(len + DataBytes) != plan.preamble
        ? ContinuationMarker : DataMarker;
    put32(raw + 1, plan.tag());
  }
  bool unwrapData(uint8_t* raw, int len) {
    if (len < DataBytes + 2 || sample_index_ == Scheduled || sample_index_ == sync_slot_
        || get32(raw + 1) != plan.tag()) {
      ++rejected_;
      sample_valid_ = false;
      return false;
    }
    continuation_ = raw[0] == ContinuationMarker;
    memmove(raw, raw + DataBytes, len - DataBytes);
    return true;
  }
  void untaggedData() {
    ++untagged_;
    sample_valid_ = false;
  }
  // Call only after validating the outer tag and parsing the inner frame.
  bool acceptTaggedData(uint32_t now) {
    if (sync_.enabled && sample_index_ == sync_slot_) return false;
    if (!sample_valid_) return false;
    const bool timing = !continuation_ && mode != Mode::Leader;
    if (timing && !acceptSample(now, false)) { ++rejected_; return false; }
    sample_valid_ = false;
    // A continuation can extend a receive visit, never establish or
    // correct phase, even when the receiver missed the first packet.
    if (tracking_ && sample_index_ == index_ && sample_done_ - boundary_ < SlotMs - TrackMs) {
      heard_ = true;
      burst_end_ = sample_done_ - boundary_;
      watch_ = Scheduled;
    }
    noteActivity(now);
    return timing;
  }
 private:
  bool acceptSample(uint32_t now, bool timestamp) {
    if (!sample_valid_ || mode == Mode::Leader) return false;
    const bool was_locked = locked_ && !originating_;
    sample_valid_ = false;
    // Bound processing latency, not the time spent receiving the packet.
    if (now - sample_done_ >= SlotMs) return false;
    tick(now, false);
    uint32_t elapsed_slots;
    const int32_t error = tracking_ ? samplePhaseMs() : 0;
    if (last_sample_valid_ && int32_t(sample_boundary_ - last_sample_boundary_) <= TrackMs) return false;
    const bool correcting = error < -TrackMs || error > TrackMs;
    // A follower's first sample can be data or a reply from a peer still
    // finding the schedule. A conflicting tagged reply replaces that sample
    // but needs independent confirmation before the follower can transmit.
    const bool refine = timestamp && tracking_ && !locked_;
    if (correcting && !refine && !confirmDrift(now, error, timestamp)) return false;
    const bool stable = locked_ && !originating_ && !correcting;
    if (timestamp || !tracking_ || originating_) sync_.data_phase = !timestamp;
    if (!tracking_ || correcting || refine) {
      if (!tracking_ && sync_.ask) sync_.pending = false;
      sync_.listening = false;
      tracking_ = true;
      locked_ = refine ? !correcting : (correcting || mode == Mode::Auto);
      requested_ = false;
      elapsed_slots = (now - sample_boundary_) / SlotMs;
      index_ = (sample_index_ + elapsed_slots) % plan.count;
      boundary_ = sample_boundary_ + elapsed_slots * SlotMs;
      watch_ = Scheduled;
      burst_end_ = 0;
      sent_ = correcting; // Wait for a fresh slot before resuming TX.
    } else {
      // The modem may have stayed on the start frequency for many slots.
      elapsed_slots = (boundary_ + error - sample_boundary_) / SlotMs;
      locked_ = true;
      // Never move the current boundary into the future on a late RX.
      if (error <= 0 || uint32_t(error / 4) <= now - boundary_) boundary_ += error / 4;
    }
    if (locked_ && !was_locked) ++locks_;
    // Extend the silence budget only when another in-phase packet confirms
    // the elapsed time. A new lock or a drift correction starts at the floor.
    if (locked_) {
      const uint32_t hold = stable ? hold_ms_ + (now - last_sync_) : MinHoldMs;
      hold_ms_ = hold < MaxHoldMs ? hold : MaxHoldMs;
    } else if (timestamp) hold_ms_ = MinHoldMs; // Allow a second pulse on long cycles.
    candidate_ms_ = 0;
    originating_ = false;
    last_sample_boundary_ = sample_boundary_;
    last_sample_valid_ = true;
    last_sync_ = now;
    heard_ = elapsed_slots == 0;
    return true;
  }

 public:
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
  bool exchangePending() const { return sync_.pending || sync_.listening; }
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
        (!asking() && controlDue(now) && now - sync_.sampled_at >= 100U);
  }
  void setClock(Clock source, uint32_t epoch, uint32_t now) {
    sync_.sampled = true;
    sync_.sampled_at = now;
    sync_.epoch = epoch;
    sync_.source = validEpoch(epoch) ? source : Clock::None;
  }
  bool requestTime(uint32_t now) {
    if (!active() || mode == Mode::Follow || sync_.pending) return false;
    if (!tracking_) index_ = sync_slot_;
    sync_.pending = sync_.ask = true;
    sync_.earliest = now + 50 + sync_.jitter % 300;
    return true;
  }
  bool controlDue(uint32_t now) const {
    if (!active() || !sync_.enabled || mode == Mode::Follow
        || index_ != sync_slot_ || watch_ != Scheduled) return false;
    if (!sync_.pending) {
      // A pulse is never queued. Recheck silence, source and slot after
      // CAD, so a received packet or a real exchange always takes priority.
      const uint32_t stagger = sync_.jitter % 250;
      // Stagger both the first eligible slot and a quiet deadline that
      // falls inside it. Never accumulate this delay on our own pulses.
      const uint32_t quiet = 1000UL * pulse_seconds + (sync_.last_was_pulse ? 0U : stagger);
      return pulse_seconds && locked_ && !sent_ && !sync_.skip_pulse
          && trustedClock() && now - sync_.sampled_at < 1000U
          && now - sync_.activity >= quiet
          && now - boundary_ >= TxOpen + stagger && now - boundary_ < SlotMs - TrackMs;
    }
    if (!due(now, sync_.earliest)) return false;
    if (tracking_) {
      // Stagger replies in the next sync slot even if the initial delay elapsed.
      const uint32_t open = sync_.ask ? TxOpen :
          (sync_.source == Clock::Local ? LocalReplyDelay : TxOpen) + sync_.jitter % 100;
      if (!locked_ || sent_ || now - boundary_ < open || now - boundary_ >= SlotMs - 10) return false;
    }
    if (sync_.ask) return true;
    if (sync_.source == Clock::None) return false;
    // UTC alone says nothing about the hop phase. Let a scheduled responder
    // (including one with a local clock) use its next sync slot first.
    if (sync_.received && tracking_) return true;
    const uint32_t extra = sync_.received && trustedClock() ? 0U : LocalReplyDelay;
    return due(now, sync_.fallback + extra);
  }
  uint8_t controlSize() const { return asking() ? RequestBytes : TimeBytes; }
  uint8_t writeControl(uint8_t* data, uint32_t now) const {
    if (!controlDue(now)) return 0;
    data[0] = 0xf7; data[1] = 'H'; data[2] = 1;
    data[3] = asking() ? 0 : uint8_t(sync_.source);
    put32(data + 4, plan.tag());
    if (!asking()) {
      put32(data + 8, sync_.epoch);
      const uint16_t offset = tracking_ ? uint16_t(now - boundary_) : TxMid;
      data[12] = uint8_t(offset); data[13] = uint8_t(offset >> 8);
    }
    return controlSize();
  }
  void sendingControl(bool value) { sync_.sending = value; }
  void sendingSyncGroup(bool value) { sync_.sending_group = value; }
  void deferControl(uint32_t now, uint32_t delay) {
    if (!sync_.pending) { sync_.skip_pulse = true; return; }
    sync_.earliest = now + (delay ? delay : 25);
  }
  void controlSent(uint32_t now, uint32_t airtime) {
    noteActivity(now, !sync_.pending);
    if (!sync_.pending) {
      // Keep serving passive peers on the same schedule. A pulse earns
      // no extra hold time and cannot count as a peer timing sample.
      last_sync_ = now;
      // After a full quiet interval no old RX can still be pending. Pulses
      // can keep a lock alive past the signed millis() half-range.
      last_sample_valid_ = false;
    } else if (sync_.ask) {
      waitForReply(now + airtime, false);
    } else {
      sync_.pending = false;
      if (!tracking_) originate(now - TxMid);
      if (originating_) {
        last_sync_ = now;
        if (trustedClock()) hold_ms_ = MinHoldMs;
      }
      sync_.answered = true;
      sync_.answer_at = now;
    }
    sent_ = true;
  }
  void receiveControl(const uint8_t* data, size_t len, uint32_t now) {
    const bool fresh = sample_valid_ && sample_index_ == sync_slot_ && now - sample_done_ < SlotMs;
    sample_valid_ = false;
    if (!fresh || !sync_.enabled || !isSync(data, len) || len < RequestBytes
        || get32(data + 4) != plan.tag()) { ++rejected_; return; }
    if (data[3] == 0) {
      if (len != RequestBytes) { ++rejected_; return; }
      noteActivity(now);
      if (mode == Mode::Follow) {
        // A request carries no phase. Listen through the next rendezvous
        // without originating a schedule or extending the wait on repeats.
        if (!tracking_ && !sync_.listening) {
          sync_.listening = true;
          sync_.fallback = sample_done_ + cycleMs() + SlotMs;
          index_ = sync_slot_;
        }
        return;
      }
      if (sync_.answered && now - sync_.answer_at < cycleMs()) return;
      // Coalesce requests. Repeated joins must never keep moving the deadline.
      if (!sync_.pending || sync_.ask) waitForReply(sample_done_, true);
      else sync_.received = true;
      return;
    }
    if (len != TimeBytes || data[3] > uint8_t(Clock::Local) || !validEpoch(get32(data + 8))) { ++rejected_; return; }
    const uint16_t offset = uint16_t(data[12]) | (uint16_t(data[13]) << 8);
    if (offset >= SlotMs) { ++rejected_; return; }
    sample_boundary_ += TxMid - offset;
    if (mode == Mode::Leader) {
      // A fixed leader can still hear sync replies long after it stops
      // hearing data. Compare slot starts, never the peers' wall clocks.
      sync_.peer_phase_ms = samplePhaseMs();
    } else {
      sample_valid_ = true;
      if (!acceptSample(now, true)) { ++rejected_; return; }
    }
    noteActivity(now);
    sync_.peer = Clock(data[3]);
    sync_.peer_epoch = get32(data + 8);
    // A reply on a different schedule must not silence the fixed leader
    // when it owes a response to a joining radio.
    if (mode == Mode::Leader && sync_.received && !sync_.ask &&
        (sync_.peer_phase_ms < -TrackMs || sync_.peer_phase_ms > TrackMs)) return;
    sync_.pending = false;
  }

 private:
  static constexpr uint8_t HintRiseDb = 8;
  static constexpr uint32_t LocalReplyDelay = 140;
  bool hintActive(uint32_t now) const {
    // Cover a sparse sender returning one permutation later, then
    // discard the estimate even if this frequency is still busy.
    return hint_slot_ != Scheduled && now - hint_at_ < cycleMs() + 3 * SlotMs;
  }
  uint8_t nextScanSlot(uint32_t now) {
    // If the burst started in this slot, the next start is somewhere
    // in the following 400 ms. Advance by elapsed slots, not scan visits.
    // hint_slot_ is already a position in the configured permutation.
    if (!hintActive(now)) hint_slot_ = Scheduled;
    // The next preamble can begin at any point in the first slot.
    // Keep visiting sync, but try the prediction on every data visit
    // until that first opportunity has passed.
    if (hint_slot_ != Scheduled && (try_hint_ || now - hint_at_ < SlotMs)) {
      const uint8_t next = (hint_slot_ + 1 + (now - hint_at_) / SlotMs) % plan.count;
      if (next != sync_slot_) {
        try_hint_ = false;
        return next;
      }
    }
    // After the first slot, alternate with the normal sweep. A rise
    // cannot renew the prediction until its original deadline expires.
    try_hint_ = true;
    do {
      if (++pair_ == plan.count) pair_ = 0;
    } while (pair_ == sync_slot_);
    return pair_;
  }
  void noteActivity(uint32_t now, bool pulse = false) {
    sync_.activity = now;
    sync_.last_was_pulse = pulse;
  }
  bool asking() const { return sync_.pending && sync_.ask; }
  bool trustedClock() const {
    return sync_.source == Clock::GPS || sync_.source == Clock::USB || sync_.source == Clock::MQTT;
  }
  bool recovering(uint32_t now) const {
    // A tentative follower can also recover from a bad first sample using
    // two independent data hops, without waiting for another time reply.
    return sync_.enabled && mode != Mode::Leader && tracking_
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
    // the receiver on the sync channel during the next peer's data preamble.
    if (timestamp) sync_.pending = false;
    // Require two distinct slots on the same shifted schedule. A
    // duplicate or isolated outlier must not move or renew our lock.
    const int32_t delta = error - candidate_ms_;
    if (!candidate_ms_ || delta < -TrackMs || delta > TrackMs) {
      candidate_ms_ = int16_t(error);
      candidate_at_ = sample_boundary_;
      candidate_index_ = sample_index_;
      return false;
    }
    if (int32_t(sample_boundary_ - candidate_at_) < int32_t(SlotMs) - TrackMs) return false;
    // A fixed-frequency MeshCore sender can repeat on the same hop each
    // cycle. Require another frequency or a plan-tagged sync reply.
    if (!timestamp && sample_index_ == candidate_index_) return false;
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
    uint32_t sampled_at = 0, activity = 0;
    int16_t peer_phase_ms = 0;
    Clock source = Clock::None, peer = Clock::None;
    bool enabled = false, pending = false, ask = false, received = false;
    bool sending = false, answered = false, sampled = false, listening = false;
    bool data_phase = false, skip_pulse = false, last_was_pulse = false, sending_group = false;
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
    // Leave room for a later local-clock fallback inside the extra slot
    // that passive followers spend listening after one complete cycle.
    sync_.fallback = end + cycleMs() + 30 + sync_.jitter % 100;
  }
  void originate(uint32_t now) {
    sync_.pending = requested_ = sent_ = heard_ = false;
    tracking_ = locked_ = originating_ = true;
    index_ = sync_slot_;
    boundary_ = last_sync_ = last_sample_boundary_ = now;
  }
  static uint16_t airtimeCost(uint32_t ms) { return ms < SlotMs ? ms : SlotMs; }
  // A full ledger fails closed. Do not clear it on start(), pause or retune.
  // 52 entries cover continuous 400 ms slots plus the two window edges.
  struct Charge {
    uint32_t expires;
    uint16_t khz;
    uint16_t cost;
    bool expired(uint32_t now) const { return !cost || due(now, expires); }
  };
  static constexpr uint8_t ChargeCount = 52;
  Charge charges_[ChargeCount] = {};
  uint16_t burst_end_ = 0;
  uint8_t charge_ = ChargeCount;
  bool continuation_ = false;
  uint16_t airKey() const { return uint16_t((targetHz() - 902000000U + 500U) / 1000U); }
  uint32_t blocked_boundary_ = 0, airtime_blocks_ = 0;
  uint32_t rejected_ = 0, untagged_ = 0, locks_ = 0, losses_ = 0;
  uint32_t listen_until_ = 0;
  static constexpr uint8_t Scheduled = HopPlan::MaxChannels;
  uint8_t scan_rssi_[HopPlan::MaxChannels] = {};
  uint32_t hint_at_ = 0, hints_ = 0, scan_samples_ = 0;
  uint8_t hint_slot_ = Scheduled;
  bool try_hint_ = false;
  uint8_t watch_ = Scheduled, last_tx_slot_ = 0;
  uint32_t candidate_at_ = 0, recoveries_ = 0, data_starts_ = 0, tune_failures_ = 0;
  int16_t candidate_ms_ = 0, last_adjust_ms_ = 0;
  uint8_t order_[HopPlan::MaxChannels] = {};
  uint8_t index_ = 0, pair_ = 0, sample_index_ = 0, resume_index_ = 0, sync_slot_ = 0;
  uint8_t candidate_index_ = 0;
  uint32_t boundary_ = 0, visit_ = 0, last_sync_ = 0, dwell_ = 0, sample_boundary_ = 0;
  uint32_t sync_dwell_ = 0;
  uint32_t sample_done_ = 0, last_sample_boundary_ = 0;
  uint32_t start_at_ = 0, hold_ms_ = AcquisitionMs;
  bool originating_ = false, requested_ = false, last_sample_valid_ = false;
  bool tracking_ = false, locked_ = false, sent_ = false, heard_ = false, sample_valid_ = false;
};
} // namespace mesh
