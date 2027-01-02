#pragma once

#include <stdint.h>
#include <stddef.h>
#include <math.h>
#include <string.h>
#include "RadioTxPolicy.h"
#include "helpers/RadioProfileScanHealth.h"
#if MESH_ENABLE_FHSS
#include "FrequencyHopping.h"
#endif

namespace mesh {

enum class RadioProfileMode : uint8_t { Off = 0, Rx = 1, RxTx = 2 };
enum class RadioCrossMode : uint8_t { Auto = 0, On = 1, Off = 2 };
enum class RadioProfileProtocol : uint8_t { MeshCore = 0, Meshtext = 1, Ethernet = 2, Kiss = 3 };

// These are modulation profiles of ONE transceiver, never additional radios.
struct RadioProfileParams {
  float freq = 0;
  float bw = 0;
  uint16_t preamble = 0;  // 0 = automatic, otherwise symbols
  uint8_t sf = 0;
  uint8_t cr = 0;
  RadioProfileProtocol protocol = RadioProfileProtocol::MeshCore;

  bool operator==(const RadioProfileParams& other) const {
    return freq == other.freq && bw == other.bw && sf == other.sf
        && cr == other.cr && preamble == other.preamble && protocol == other.protocol;
  }
  bool operator!=(const RadioProfileParams& other) const { return !(*this == other); }
};

struct RadioProfileConfig {
  RadioProfileParams params;
  RadioProfileMode mode = RadioProfileMode::Off;
};

// Portable timing/routing model, also used by the native tests. Hardware access
// remains in RadioLibWrapper; timers and persisted settings remain in the CLI.
class RadioProfiles {
 public:
#if MESH_FHSS_ONLY
  #if !MESH_ENABLE_FHSS || !(defined(STM32_PLATFORM) || defined(ESP32_PLATFORM))
    #error "FHSS-only requires an STM32 or ESP32 build with FHSS enabled"
  #endif
  static constexpr bool SupportsSecondary = false;
#else
  static constexpr bool SupportsSecondary = true;
#endif
  // Normal RX uses a microsecond window, so fractional symbols are supported.
  static constexpr double MinListenSymbols = 6;
  static constexpr double PreferredListenSymbols = 8;
  // Common peer allowance per direction. Never size MeshCore Radio2 TX
  // from this board's own retune time or its choice of host vs PRAM RX.
  static constexpr uint32_t PeerSwitchUs = 8192;
  static constexpr double SlowListenSymbols = MinListenSymbols;
  static constexpr double MinFastListenSymbols = MinListenSymbols;
#if defined(MESH_HIL_MESHTEXT_LISTEN_SYMBOLS)
  // Opt-in RF experiment only: no production dwell/default changes. Compare
  // foreign-network acquisition independently from normal MeshCore scanning.
  static_assert(MESH_HIL_MESHTEXT_LISTEN_SYMBOLS > 0
      && MESH_HIL_MESHTEXT_LISTEN_SYMBOLS <= 64,
      "MESH_HIL_MESHTEXT_LISTEN_SYMBOLS must be greater than 0 and at most 64");
#endif
  static constexpr uint8_t AcquisitionSymbols = 8;
  static constexpr uint16_t MaxPreamble = 65528;
  static constexpr uint16_t MaxAutomaticPreamble = 512;
  // Successful RX-to-RX hops self-test the board-specific switch allowance.
  // Packet receptions can extend a visit. No fixed loop allowance is added to
  // the self-tested, guarded switch time in the idle-scan timing model.
  static constexpr uint32_t LoopBudgetUs = 0;
  static constexpr uint8_t SwitchTestSamplesPerDirection = 4;
  static constexpr uint8_t PrimaryReturnFailureLimit = 3;
  static constexpr uint32_t SwitchRecommendationWindowMs = 120000;

  struct ChirpTiming {
    bool valid = false;
    uint8_t slow = 0;
    double symbol_us[2] = {};
    uint32_t listen_us[2] = {};
    double preamble[2] = {}; // Rounded recommendations, not silently capped.
    double cycle_us = 0;
    uint32_t switch_us = 0, loop_us = 0;
  };

  RadioProfileParams primary;
  RadioProfileConfig secondary;
#if MESH_ENABLE_FHSS
  FrequencyHopping hopping;
  // A primary TempRadio lease parks FHSS in RAM. Keep Radio2 suspended
  // until the lease ends, even when a secondary profile is saved.
  FrequencyHopping::Mode resume_mode = FrequencyHopping::Mode::Off;
  bool hoppingPaused() const { return resume_mode != FrequencyHopping::Mode::Off; }
  FrequencyHopping::Mode configuredHopMode() const { return hoppingPaused() ? resume_mode : hopping.mode; }
  // FHSS acquisition keeps its own sweep dwell, separate from Radio2.
  static uint32_t hopListenUs(const HopPlan& plan) {
    // Data dwell is ceil(4.6 * 2^SF * 1,000,000 / BW_Hz). The plan
    // already stores integer Hz, so no temporary profile is necessary.
    if (plan.sf < 5 || plan.sf > 12 || !plan.bw_hz) return 0;
    return uint32_t(((4600000ULL << plan.sf) - 1) / plan.bw_hz + 1);
  }
  static RadioProfileParams hopParams(const HopPlan& plan, float frequency, bool sync = false) {
    RadioProfileParams p;
    p.freq = frequency;
    p.bw = plan.bandwidth(sync);
    p.preamble = plan.preambleSymbols(sync);
    p.sf = plan.spreadingFactor(sync);
    p.cr = plan.cr;
    return p;
  }
  RadioProfileParams physicalParams(uint8_t profile) const {
    if (profile || !hopping.active()) return params(profile);
    return hopParams(hopping.plan, hopping.targetMHz(), hopping.targetingSync());
  }
#endif
  bool hoppingActive() const {
#if MESH_ENABLE_FHSS
    return hopping.active();
#else
    return false;
#endif
  }
  bool hoppingConfigured() const {
#if MESH_ENABLE_FHSS
    return hoppingActive() || hoppingPaused();
#else
    return false;
#endif
  }
  bool primary_temporary = false;
  bool secondary_temporary = false;
  RadioCrossMode cross = RadioCrossMode::Off;
  // Infrastructure opts into BOTH at startup; Companions keep their own
  // contact/channel policy. Force applies only to authenticated admin CLI replies.
  bool infrastructure_replies = false;
  uint8_t reply_tx = RADIO_TX_AUTO;  // authenticated admin CLI replies only
  bool reply_force = false;
  // Runtime only, shared by both profiles. Drivers with a sampler opt in at 0 (automatic).
  int16_t noise_floor_interval_s = -1;
  uint32_t noise_floor_next_ms = 0;
  void setNoiseFloorInterval(uint16_t seconds, uint32_t now) {
    if (noise_floor_interval_s == seconds) return;
    noise_floor_interval_s = seconds;
    noise_floor_next_ms = now;  // Start the new cadence on the next receive loop.
  }
  uint8_t adminReplyTxPolicy(uint8_t origin, bool local) const {
    if (local) return reply_tx;
    // Keep a reply on the primary channel that received the command.
    // The configured policy still governs any copy on the second profile.
    if (origin == 0) {
      if (reply_tx == RADIO_TX_OFF) return RADIO_TX_PRIMARY;
      if (reply_tx == RADIO_TX_SECONDARY) return RADIO_TX_BOTH;
    }
    // An RX-only MeshCore profile can receive an admin command. Route its
    // reply through the primary unless the operator requested forced TX.
    if (infrastructure_replies && origin == 1 && secondary.mode == RadioProfileMode::Rx
        && secondary.params.protocol == RadioProfileProtocol::MeshCore
        && !reply_force && (reply_tx == RADIO_TX_AUTO || reply_tx == RADIO_TX_SECONDARY))
      return RADIO_TX_PRIMARY;
    return reply_tx;
  }
  uint32_t generation[2] = {1, 1};
  // Volatile ownership, tied to the exact temporary secondary profile.
  char secondary_only_owner[17] = {};
  uint32_t secondary_only_generation = 0;
  bool secondaryOnly() const {
    return SupportsSecondary && !hoppingConfigured() && secondary_only_owner[0] && secondary_temporary && !primary_temporary
        && secondary.mode == RadioProfileMode::RxTx
        && secondary.params.protocol == RadioProfileProtocol::MeshCore
        && secondary_only_generation == generation[1];
  }
  void clearSecondaryOnly() { secondary_only_owner[0] = 0; secondary_only_generation = 0; }
  void setSecondaryOnly(const char* owner) {
    memcpy(secondary_only_owner, owner, 17); secondary_only_generation = generation[1];
  }
  uint32_t switches = 0;
  uint32_t rx_packets[2] = {};
  uint32_t tx_packets[2] = {};
  uint32_t switch_failures = 0;
  uint32_t longest_switch_us = 0;
  uint8_t primary_return_failures = 0;
  bool primaryRecoveryPending() const { return primary_return_failures >= PrimaryReturnFailureLimit; }
  RadioProfileScanHealth scan_health;
  uint32_t switch_test_max_us[2] = {};
  uint8_t switch_test_samples[2] = {};
  uint32_t switch_runtime_started_ms = 0;
  bool switch_runtime_started = false;
  bool switch_runtime_ready = false;
  // A one-off firmware load still counts toward longest_switch_us, but is
  // not the time the scanner needs on each leg of a repeating pair.
  bool switch_maintenance = false;

  void resetSwitchTest() {
    scan_health = {};
    switch_test_max_us[0] = switch_test_max_us[1] = 0;
    switch_test_samples[0] = switch_test_samples[1] = 0;
    switch_runtime_started_ms = 0;
    switch_runtime_started = switch_runtime_ready = switch_maintenance = false;
  }
  void sampleSwitch(uint8_t from, uint8_t to, uint32_t elapsed_us, uint32_t now_ms = 0) {
    if (switch_maintenance || !enabled() || from > 1 || to > 1 || from == to || !elapsed_us) return;
    if (switch_test_samples[from] < SwitchTestSamplesPerDirection) ++switch_test_samples[from];
    if (elapsed_us > switch_test_max_us[from]) switch_test_max_us[from] = elapsed_us;
    // Delay only the displayed recommendation. Startup readiness, guarded
    // maxima, automatic preambles and scanner behavior remain unchanged.
    if (!switch_runtime_started) {
      switch_runtime_started = true;
      switch_runtime_started_ms = now_ms;
    }
    updateRecommendation(now_ms);
  }
  void updateRecommendation(uint32_t now_ms) {
    if (!switch_runtime_ready && switch_runtime_started && switchTestReady()
        && uint32_t(now_ms - switch_runtime_started_ms) >= SwitchRecommendationWindowMs)
      switch_runtime_ready = true;
  }
  bool switchTestReady() const {
    return switch_test_samples[0] >= SwitchTestSamplesPerDirection
        && switch_test_samples[1] >= SwitchTestSamplesPerDirection;
  }
  bool recommendationReady() const { return switch_runtime_ready; }
  uint32_t recommendationRemainingMs(uint32_t now_ms) const {
    if (recommendationReady()) return 0;
    if (!switch_runtime_started) return SwitchRecommendationWindowMs;
    const uint32_t elapsed = now_ms - switch_runtime_started_ms;
    return elapsed < SwitchRecommendationWindowMs ? SwitchRecommendationWindowMs - elapsed : 0;
  }
  uint32_t switchBudgetUs() const {
    const uint32_t observed = switch_test_max_us[0] > switch_test_max_us[1]
        ? switch_test_max_us[0] : switch_test_max_us[1];
    if (!observed) return 0;
    const uint64_t guarded = (uint64_t(observed) * 11 + 9) / 10;
    return guarded > UINT32_MAX ? UINT32_MAX : uint32_t(guarded);
  }

  bool enabled() const { return SupportsSecondary && !hoppingConfigured() && secondary.mode != RadioProfileMode::Off; }
  // Both scanners need time between display transfers. FHSS owns the
  // primary profile and deliberately disables dual-profile operation.
  bool needsScanService() const { return hoppingActive() || enabled(); }
  bool canTransmit(uint8_t profile, bool reply_rx_override = false) const {
    if (!SupportsSecondary || hoppingConfigured()) return profile == 0;
    return (profile == 0 && !secondaryOnly()) || (profile == 1
        && (!primaryRecoveryPending() || secondaryOnly()) && (secondary.mode == RadioProfileMode::RxTx
        || (reply_rx_override && secondary.mode == RadioProfileMode::Rx)));
  }
  bool canCross() const {
    return SupportsSecondary && !hoppingConfigured() && !secondaryOnly() && primary.protocol == secondary.params.protocol
        && (cross == RadioCrossMode::On || (cross == RadioCrossMode::Auto
        && primary_temporary == secondary_temporary));
  }
  uint8_t transmitMask(uint8_t origin) const {
    if (origin > 1) origin = 0;
    uint8_t result = canTransmit(origin) ? (1U << origin) : 0;
    if (enabled() && canCross() && canTransmit(origin ^ 1)) result |= 1U << (origin ^ 1);
    return result;
  }
  const RadioProfileParams& params(uint8_t profile) const {
    return profile == 1 ? secondary.params : primary;
  }
  static bool valid(const RadioProfileParams& p, bool extended_bandwidths = true) {
    if (!(p.freq >= 137 && p.freq <= 2500)
        || p.sf < 5 || p.sf > 12 || p.cr < 4 || p.cr > 8
        || (p.protocol != RadioProfileProtocol::MeshCore && p.protocol != RadioProfileProtocol::Meshtext
            && p.protocol != RadioProfileProtocol::Ethernet && p.protocol != RadioProfileProtocol::Kiss)
        || (p.preamble != 0 && (p.preamble < 8 || p.preamble > MaxPreamble))) return false;
    // The first ten entries are the shared SX126x/SX127x bandwidth subset.
    static constexpr float bandwidths[] = {7.8f, 10.4f, 15.6f, 20.8f, 31.25f, 41.7f,
                               62.5f, 125, 250, 500, 41.67f, 83.34f, 101.56f, 203.125f,
                               406.25f, 812.5f, 1000, 1625};
    const size_t count = extended_bandwidths ? sizeof(bandwidths) / sizeof(bandwidths[0]) : 10;
    for (size_t i = 0; i < count; ++i) if (fabsf(p.bw - bandwidths[i]) < 0.01f) return true;
    return false;
  }
  // Approximate LoRa demodulation threshold in quarter dB for SF5-SF12.
  static constexpr int8_t estimatedMinSnrX4(uint8_t sf) { return 40 - 10 * sf; }

  static double symbolUs(const RadioProfileParams& p) {
    return p.bw > 0 && p.sf <= 12 ? (double)(1U << p.sf) * 1000.0 / p.bw : 0;
  }
#if defined(STM32_PLATFORM) && defined(__GNUC__) && !defined(__clang__)
  // Share the complete validation on flash-constrained STM32 targets.
  __attribute__((noinline, noclone))
#endif
  static bool safePreamble(const RadioProfileParams& p, uint16_t symbols) {
    const double symbol = symbolUs(p);
    if (symbol <= 0) return false;
    const int de = symbol >= 16000 ? 1 : 0;
    const int denominator = p.sf - 2 * de;
    // The payload expression is integral apart from this small rational
    // ceiling. Preserve even invalid-SF behavior: a zero denominator was
    // infinite (and failed the limit), while signed division rounds a
    // negative quotient toward zero, exactly its mathematical ceiling.
    if (!denominator) return false;
    const int numerator = 2 * 255 - p.sf + (p.sf <= 6 ? 9 : 11);
    const double payload = 8 + (denominator > 0
        ? (numerator + denominator - 1) / denominator : numerator / denominator) * 8;
    // RadioLib's microsecond airtime calculation multiplies by four before
    // dividing. Reject settings that overflow that intermediate for a full
    // packet, including a retry using coding rate 4/8.
    return (symbols + (p.sf <= 6 ? 6.25 : 4.25) + payload) * symbol * 4 <= UINT32_MAX;
  }
  uint8_t slowerProfile() const {
    return symbolUs(primary) >= symbolUs(secondary.params) ? 0 : 1;
  }
  static double roundPreamble(double symbols) {
    return ceil((symbols < 32 ? 32 : symbols) / 8.0) * 8.0;
  }
  static uint32_t listenDurationUs(const RadioProfileParams& p, double symbols) {
    const double symbol = symbolUs(p);
    return isfinite(symbol) && symbol > 0 && symbols > 0 && symbol <= UINT32_MAX / symbols
        ? (uint32_t)ceil(symbols * symbol) : 0;
  }
  static uint32_t minimumListenUs(const RadioProfileParams& p, bool slow = false) {
    const double baseline = p.protocol == RadioProfileProtocol::MeshCore
        ? (slow ? SlowListenSymbols : MinFastListenSymbols) : 4.6;
#if defined(MESH_HIL_MESHTEXT_LISTEN_SYMBOLS)
    if (p.protocol == RadioProfileProtocol::Meshtext && MESH_HIL_MESHTEXT_LISTEN_SYMBOLS > baseline)
      return listenDurationUs(p, MESH_HIL_MESHTEXT_LISTEN_SYMBOLS);
#endif
    return listenDurationUs(p, baseline);
  }
  static double preambleForVisits(const RadioProfileParams& p, bool slow,
      double own_us, double other_us, double overhead_us) {
    const double symbol = symbolUs(p);
    if (symbol <= 0) return 32;
    return slow ? roundPreamble(2.0 * (own_us + other_us + overhead_us) / symbol)
        : roundPreamble((other_us + overhead_us) / symbol + 2 * AcquisitionSymbols);
  }
  // These are local recommendations. Include the actual idle visits and
  // both retunes. A fast receiver reserves two acquisition windows so a
  // packet starting partway through one visit can be caught on the next.
  static ChirpTiming calculateChirpTiming(const RadioProfileParams& a, const RadioProfileParams& b,
      uint32_t visit_a_us = 0, uint32_t visit_b_us = 0,
      uint32_t switch_us = 0, uint32_t loop_us = LoopBudgetUs) {
    ChirpTiming t;
    if (!valid(a) || !valid(b)) return t;
    t.symbol_us[0] = symbolUs(a); t.symbol_us[1] = symbolUs(b);
    t.slow = t.symbol_us[0] >= t.symbol_us[1] ? 0 : 1;
    const uint32_t minimum_a = minimumListenUs(a, t.slow == 0);
    const uint32_t minimum_b = minimumListenUs(b, t.slow == 1);
    t.listen_us[0] = visit_a_us > minimum_a ? visit_a_us : minimum_a;
    t.listen_us[1] = visit_b_us > minimum_b ? visit_b_us : minimum_b;
    t.switch_us = switch_us; t.loop_us = loop_us;
    const double overhead = 2.0 * switch_us + loop_us;
    t.cycle_us = double(t.listen_us[0]) + t.listen_us[1] + overhead;
    t.preamble[0] = preambleForVisits(a, t.slow == 0, t.listen_us[0], t.listen_us[1], overhead);
    t.preamble[1] = preambleForVisits(b, t.slow == 1, t.listen_us[1], t.listen_us[0], overhead);
    t.valid = true;
    return t;
  }
  bool meshCorePair() const {
    return primary.protocol == RadioProfileProtocol::MeshCore
        && secondary.params.protocol == RadioProfileProtocol::MeshCore;
  }
  double automaticPreamble(uint8_t profile) const {
    if (profile > 1) return 32;
    const uint8_t slow = slowerProfile();
    const uint32_t allowance = profile == 1 && meshCorePair() ? PeerSwitchUs : switchBudgetUs();
    return preambleForVisits(params(profile), profile == slow,
        minimumListenUs(params(profile), profile == slow), minimumListenUs(params(profile ^ 1), (profile ^ 1) == slow),
        2.0 * allowance + LoopBudgetUs);
  }
  uint32_t listenUs(uint8_t profile, uint16_t slow_preamble = 0) const {
    const uint8_t slow = slowerProfile();
    const uint32_t minimum = minimumListenUs(params(profile), enabled() && profile == slow);
    if (!enabled()) return minimum;
    if (!slow_preamble) slow_preamble = preamble(slow, 32);
    const double slow_us = symbolUs(params(slow));
    const double budget = double(slow_preamble) * slow_us / 2.0
        - 2.0 * switchBudgetUs() - LoopBudgetUs;
    if (!meshCorePair()) {
      if (profile == slow) return minimum;
      const double available = budget - minimumListenUs(params(slow), true);
      return available > UINT32_MAX ? UINT32_MAX
          : available > minimum ? (uint32_t)available : minimum;
    }
    // Prefer eight on each. Remove spare slow symbols first, then fast
    // symbols. If six each cannot fit, report the longer cycle honestly.
    const double fast_goal = ceil(PreferredListenSymbols * symbolUs(params(slow ^ 1)));
    const double goal = profile == slow ? ceil(PreferredListenSymbols * slow_us) : fast_goal;
    const double available = budget - (profile == slow ? fast_goal : minimumListenUs(params(slow), true));
    const double visit = available < goal ? available : goal;
    return visit > UINT32_MAX ? UINT32_MAX : visit > minimum ? (uint32_t)visit : minimum;
  }
  ChirpTiming chirpTiming() const {
    if (!enabled()) return {};
    return calculateChirpTiming(primary, secondary.params, listenUs(0), listenUs(1), switchBudgetUs());
  }
  uint16_t preamble(uint8_t profile, uint16_t single_profile_default) const {
#if MESH_ENABLE_FHSS
    if (!profile && hoppingActive()) return hopping.plan.preambleSymbols(hopping.targetingSync());
#endif
    const auto& p = params(profile);
    // The foreign network's wire format has a fixed 16-symbol preamble;
    // MeshCore's scan recommendations must never silently lengthen it.
    if (p.protocol == RadioProfileProtocol::Meshtext) return 16;
    if (p.preamble) return p.preamble;
#if defined(MESH_PRIMARY_AUTO_PREAMBLE)
    // Keep the primary network's wire preamble stable through radio2 startup
    // and calibration. Timing diagnostics still report the measured need.
    if (profile == 0 && p.protocol == RadioProfileProtocol::MeshCore)
      return MESH_PRIMARY_AUTO_PREAMBLE;
#endif
    if (!enabled()) return single_profile_default;
    // A local scan must not lengthen primary MeshCore transmissions, even
    // during calibration. Keep reporting the full scan need in chirpTiming().
    if (profile == 0 && p.protocol == RadioProfileProtocol::MeshCore) return 32;
    // Mixed protocols keep the prior measured startup policy.
    if (!meshCorePair() && !switchTestReady()) return MaxAutomaticPreamble;
    double symbols = automaticPreamble(profile);
    if (symbols < single_profile_default) symbols = single_profile_default;
    symbols = roundPreamble(symbols);
    if (symbols > MaxAutomaticPreamble) symbols = MaxAutomaticPreamble;
    return (uint16_t)symbols;
  }
  // Add at least 15 ms after preamble detection on either automatic
  // MeshCore scan profile. Wire preambles and idle visit times stay separate.
  // A sequential PRAM slot can use a different SF from its logical profile.
  static constexpr uint16_t RxPreambleBufferMs = 15;
  uint16_t rxPreambleExtra(uint8_t profile, uint8_t receive_sf = 0) const {
    const auto& p = params(profile);
    if (profile > 1 || !enabled() || p.preamble || p.protocol != RadioProfileProtocol::MeshCore)
      return 0;
    const uint8_t sf = receive_sf ? receive_sf : p.sf;
    if (sf < 5 || sf > 12 || !(p.bw > 0 && p.bw <= 1625)) return 0;
    // One symbol takes 2^SF / BW(kHz) ms. Round the extra time up in eights.
    return uint16_t(ceilf(RxPreambleBufferMs * p.bw / (8U << sf))) * 8;
  }
  bool automaticPreambleFits() const {
    for (uint8_t i = 0; i < (enabled() ? 2 : 1); ++i) {
      if (!valid(params(i)) || !safePreamble(params(i), preamble(i, 32))) return false;
    }
    // Recommendations above the automatic cap remain visible, but the profile can
    // still run at the cap when its physical preamble is legal.
    // A foreign network fixes its own preamble and cannot advertise our scan
    // cycle. Accept safe wire settings, but do not claim loss-free scanning.
    if (enabled() && primary.protocol != secondary.params.protocol) return true;
    if (enabled()) {
      const uint8_t slow = slowerProfile();
      const double available = double(preamble(slow, 32)) / 2.0 * symbolUs(params(slow))
          - minimumListenUs(params(slow), true) - 2.0 * switchBudgetUs() - LoopBudgetUs;
      if (available < minimumListenUs(params(slow ^ 1))
          && params(slow).preamble) return false;
    }
    return true;
  }
  void setPrimary(const RadioProfileParams& p, bool temporary) {
    if (temporary || primary != p || primary_temporary != temporary) clearSecondaryOnly();
    if (primary != p || primary_temporary != temporary) { ++generation[0]; resetSwitchTest(); }
    primary = p;
    primary_temporary = temporary;
  }
  void setSecondary(const RadioProfileConfig& p, bool temporary) {
    if (!SupportsSecondary) return;
    if (secondary.params != p.params || secondary.mode != p.mode
        || secondary_temporary != temporary) { clearSecondaryOnly(); ++generation[1]; resetSwitchTest(); }
    secondary = p;
    secondary_temporary = temporary;
  }
};

}  // namespace mesh
