#pragma once

#include <atomic>
#include <stdint.h>

// Pure timing and state-transition policy used by MQTTBridge's connection
// maintenance loop. Keeping these decisions independent of Arduino, WiFi, and
// the MQTT client lets host tests exercise the exact production policy with a
// deterministic clock.
namespace MQTTConnectionPolicy {

// esp-mqtt uses one timeout for TLS/WebSocket connection setup, CONNACK, and
// network reads/writes. Keep the SDK's ten-second connection budget; shortening
// it to bound synchronous publishes also cuts off slow TLS handshakes.
static const uint32_t kNetworkTimeoutMs = 10000UL;
static const uint32_t kReconnectGuardMs = 15000UL;
// Shortest gap between two first-time slot setups, even when one finishes instantly.
static const uint32_t kFirstSetupMinGapMs = 2000UL;
static const uint32_t kStableResetMs = 120000UL;
// Breaker probe interval in minutes (mqtt.breaker.interval). The floor stays
// above the 5-minute top backoff rung so a tripped slot still retries less often.
static const uint8_t kBreakerProbeMinMinutes = 10;
static const uint8_t kBreakerProbeMaxMinutes = 30;
static const uint8_t kBreakerProbeDefaultMinutes = 30;
static const uint32_t kCircuitBreakerProbeMs = kBreakerProbeDefaultMinutes * 60000UL;
static const uint32_t kRenewalThrottleMs = 60000UL;
static const uint32_t kSlotStaggerMs = 3000UL;
static const uint32_t kNtpRefreshIntervalMs = 86400000UL; // 24 hours
static const uint32_t kNtpRetryMs = 5000UL;
static const uint8_t kMaxFailuresAtMaxBackoff = 3;
static const uint32_t kDefaultJwtLifetimeSecs = 86400UL;
static const uint32_t kMaxJwtStaggerSecs = 300UL;
static const uint32_t kMinimumValidEpoch = 1000000000UL;
static const uint32_t kJwtReconnectSafetyMarginSecs = 60UL;
static const uint32_t kJwtClockThreshold = 1735689600UL; // 2025-01-01 UTC
// A wall clock at or past this instant was set from a real source (NTP or an
// admin); anything earlier is the firmware's unset-clock default (1715770351,
// 15 May 2024), so a delta spanning the sync is meaningless.
static const uint32_t kSyncedClockEpoch = kJwtClockThreshold;

// Unsigned subtraction is intentionally used: it is the standard millis()
// idiom and remains correct across a single 32-bit counter rollover.
static inline uint32_t elapsedMs(uint32_t now, uint32_t then) {
  return now - then;
}

// A pending short retry takes precedence over the normal daily schedule. The
// signed deadline comparison is safe because the retry is only five seconds
// away; the daily path uses unsigned elapsed time and therefore survives one
// millis() rollover as well.
static inline bool ntpRefreshDue(uint32_t now, uint32_t last_sync,
                                 uint32_t retry_at) {
  if (retry_at != 0) {
    return static_cast<int32_t>(now - retry_at) >= 0;
  }
  return elapsedMs(now, last_sync) >= kNtpRefreshIntervalMs;
}

static inline uint32_t ntpRetryAt(uint32_t now) {
  const uint32_t retry_at = now + kNtpRetryMs;
  // Zero is the "no retry scheduled" sentinel, so move that one rollover
  // collision forward by one millisecond.
  return retry_at == 0 ? 1 : retry_at;
}

// WiFi events can run on a different task from MQTT maintenance. Keep the
// callback to a single atomic edge latch: the MQTT task consumes the edge only
// after WiFi is connected and makes every clock/scheduler decision itself.
// Coalescing multiple GOT_IP events is intentional. Once the boot sync has
// succeeded, reconnects leave the explicit 24-hour deadline unchanged.
class NtpReconnectLatch {
public:
  NtpReconnectLatch() : _pending(false) {}

  void noteGotIp() {
    _pending.store(true, std::memory_order_release);
  }

  bool consumeIfConnected(bool wifi_connected) {
    if (!wifi_connected) return false;
    return _pending.exchange(false, std::memory_order_acq_rel);
  }

private:
  std::atomic<bool> _pending;
};

static inline bool reconnectGuardActive(uint32_t now, uint32_t last_reconnect) {
  return elapsedMs(now, last_reconnect) < kReconnectGuardMs;
}

// First setup (last_attempt == 0) is due immediately. A stamped failure waits
// retry_interval_ms. last_cross_slot_ms == 0 means no handshake was armed, so
// it does not borrow reconnectGuardActive's epoch rule and hold the first slot
// for 15 s of uptime. already_attempted_this_pass is the one-setup budget.
// guard_released lets a first setup past the guard early (firstSetupGuardReleased).
static inline bool deferredSlotSetupDue(uint32_t now, uint32_t last_attempt,
                                        uint32_t retry_interval_ms,
                                        uint32_t last_cross_slot_ms,
                                        bool already_attempted_this_pass,
                                        bool guard_released = false) {
  if (already_attempted_this_pass) return false;
  if (last_cross_slot_ms != 0 && !guard_released &&
      reconnectGuardActive(now, last_cross_slot_ms)) {
    return false;
  }
  if (last_attempt == 0) return true;
  return elapsedMs(now, last_attempt) >= retry_interval_ms;
}

// The armer's handshake is over: it connected or failed and its on-connect work
// ran, or the slot was disabled or lost its client.
static inline bool firstSetupHandshakeDone(bool armer_enabled, bool armer_has_client,
                                           bool armer_attempt_pending,
                                           bool armer_completion_pending) {
  if (!armer_enabled || !armer_has_client) return true;
  return !armer_attempt_pending && !armer_completion_pending;
}

// A first setup may start before the 15 s guard expires when the guard was armed
// by another first setup whose handshake is done, but not within kFirstSetupMinGapMs.
// A first setup never follows a reconnect, renewal, probe or reconfigure early.
static inline bool firstSetupGuardReleased(uint32_t now, uint32_t last_cross_slot_ms,
                                           bool first_attempt, bool armed_by_first_setup,
                                           bool armer_handshake_done) {
  if (!first_attempt || !armed_by_first_setup || !armer_handshake_done) return false;
  return elapsedMs(now, last_cross_slot_ms) >= kFirstSetupMinGapMs;
}

// A reconnect may start before the 15 s guard expires when the handshake that armed it
// (a first setup or another reconnect) is over, but not within kFirstSetupMinGapMs.
// Renewals, reconfigures and breaker probes keep the full guard.
static inline bool reconnectGuardReleased(uint32_t now, uint32_t last_cross_slot_ms,
                                          bool armed_by_handshake, bool armer_handshake_done) {
  if (!armed_by_handshake || !armer_handshake_done) return false;
  return elapsedMs(now, last_cross_slot_ms) >= kFirstSetupMinGapMs;
}

// A reconnect may arm that early release only when the next outcome event is its own:
// no older attempt in flight and no DISCONNECTED still owed by a session closed before it.
static inline bool reconnectArmsEarlyRelease(bool attempt_pending, bool disconnect_owed) {
  return !attempt_pending && !disconnect_owed;
}

// One reconfigure per pass. A request that does not open a connection is not
// held for the handshake guard; a connecting one is, so the caller can arm
// that guard and the next request waits its turn.
static inline bool slotReconfigureDue(bool pending, bool opens_connection,
                                     uint32_t now_ms, uint32_t last_connect_attempt_ms,
                                     bool already_applied_this_pass) {
  if (!pending || already_applied_this_pass) return false;
  if (!opens_connection) return true;
  return !reconnectGuardActive(now_ms, last_connect_attempt_ms);
}

static inline bool stableConnection(uint32_t now, uint32_t connected_at) {
  return connected_at != 0 && elapsedMs(now, connected_at) >= kStableResetMs;
}

static inline uint32_t reconnectBackoffMs(uint8_t reconnect_backoff) {
  static const uint32_t kBackoffMs[] = {
    10000UL, 30000UL, 60000UL, 120000UL, 300000UL
  };
  const uint8_t index = reconnect_backoff < 5 ? reconnect_backoff : 4;
  return kBackoffMs[index];
}

static inline uint32_t reconnectDelayMs(uint8_t reconnect_backoff, uint8_t slot_index) {
  return reconnectBackoffMs(reconnect_backoff) +
         static_cast<uint32_t>(slot_index) * kSlotStaggerMs;
}

static inline bool reconnectDue(uint32_t now, uint32_t last_attempt,
                                uint8_t reconnect_backoff, uint8_t slot_index) {
  return elapsedMs(now, last_attempt) >= reconnectDelayMs(reconnect_backoff, slot_index);
}

struct BackoffAdvance {
  uint8_t reconnect_backoff;
  uint8_t max_backoff_failures;
  bool circuit_breaker_tripped;
  bool should_reconnect;
};

// Allow for a delayed Wi-Fi status poll when attributing a failed session.
// Only a stable link earns a retry without advancing the broker's backoff.
static inline bool outageCausedByStableLink(uint32_t now, uint32_t link_up_ms,
                                            bool connected, uint32_t outage_ms) {
  constexpr uint32_t attribution_ms = 20000;
  constexpr uint32_t stable_link_ms = 30000;
  constexpr uint32_t poll_slack_ms = 10000;
  const bool saw_session_end = !connected && outage_ms != 0 && link_up_ms != 0
      && elapsedMs(outage_ms, link_up_ms) <= elapsedMs(now, link_up_ms);
  const uint32_t link_end = saw_session_end ? outage_ms : now;
  if (link_up_ms != 0
      && elapsedMs(link_end, link_up_ms) < stable_link_ms + (saw_session_end ? 0 : poll_slack_ms)) {
    return false;
  }
  return connected || (outage_ms != 0 &&
      (elapsedMs(now, outage_ms) <= attribution_ms || elapsedMs(outage_ms, now) <= attribution_ms));
}

// Advance the ladder immediately before a due reconnect. The first visit to
// the 300-second rung changes level 4 to the saturated marker 5. Three later
// failures at that rung trip the breaker; the third does not launch another
// connection attempt.
static inline BackoffAdvance advanceBackoff(uint8_t reconnect_backoff,
                                            uint8_t max_backoff_failures) {
  BackoffAdvance result = {
    reconnect_backoff, max_backoff_failures, false, true
  };
  if (result.reconnect_backoff < 5) {
    result.reconnect_backoff++;
    return result;
  }

  if (result.max_backoff_failures < UINT8_MAX) {
    result.max_backoff_failures++;
  }
  if (result.max_backoff_failures >= kMaxFailuresAtMaxBackoff) {
    result.circuit_breaker_tripped = true;
    result.should_reconnect = false;
  }
  return result;
}

static inline bool breakerProbeMinutesValid(int32_t minutes) {
  return minutes >= kBreakerProbeMinMinutes && minutes <= kBreakerProbeMaxMinutes;
}

// Parses CLI minutes; rejects non-digits and anything over three digits so a
// huge value cannot wrap into range.
static inline bool parseBreakerProbeMinutes(const char* text, uint8_t* out) {
  if (text == nullptr || out == nullptr || *text == '\0') return false;
  uint32_t value = 0;
  int digits = 0;
  for (const char* p = text; *p; ++p) {
    if (*p < '0' || *p > '9' || ++digits > 3) return false;
    value = value * 10U + static_cast<uint32_t>(*p - '0');
  }
  if (!breakerProbeMinutesValid(static_cast<int32_t>(value))) return false;
  *out = static_cast<uint8_t>(value);
  return true;
}

// Out-of-range stored values fall back to the default interval.
static inline uint32_t breakerProbeMs(uint8_t minutes) {
  return breakerProbeMinutesValid(minutes) ? minutes * 60000UL : kCircuitBreakerProbeMs;
}

static inline bool circuitBreakerProbeDue(uint32_t now, uint32_t last_attempt,
                                          uint32_t probe_ms) {
  return elapsedMs(now, last_attempt) >= probe_ms;
}

// A session lost this close to a link-down edge, on either side, is blamed on the link.
// It covers the 10 s Wi-Fi status poll that delays the edge after the socket has failed.
static const uint32_t kLinkDropAttributionMs = 20000UL;
// A link that stayed up for less than this is flapping, and its drops climb the ladder.
static const uint32_t kLinkFlapFloorMs = 30000UL;
// The link-down edge is polled, so it can trail the real drop by this much.
static const uint32_t kLinkPollSlackMs = 10000UL;

// Decided at the link-down edge, before the bridge closes live clients. A slot whose
// session was up, or ended within kLinkDropAttributionMs of the edge, lost it to the
// link. A slot already down before that (broker trouble) is not excused, and neither
// is any slot when the link itself held for under kLinkFlapFloorMs. The floor is
// measured to the session's end when the slot stamps one; without a usable stamp it
// is measured to the polled edge, which trails the real drop, so slack is added.
// link_up_ms = 0 means the bridge never saw the up edge (link was up at start) and
// counts as held.
static inline bool outageCausedByLink(uint32_t now, uint32_t link_up_ms, bool slot_connected,
                                      uint32_t outage_started_ms) {
  // Trust the outage stamp only inside the current link-up period, at or before now.
  uint32_t link_end = now;
  bool stamped_end = false;
  if (!slot_connected && outage_started_ms != 0 && link_up_ms != 0 &&
      elapsedMs(outage_started_ms, link_up_ms) <= elapsedMs(now, link_up_ms)) {
    link_end = outage_started_ms;
    stamped_end = true;
  }
  const uint32_t required = kLinkFlapFloorMs + (stamped_end ? 0U : kLinkPollSlackMs);
  if (link_up_ms != 0 && elapsedMs(link_end, link_up_ms) < required) return false;
  if (slot_connected) return true;
  if (outage_started_ms == 0) return false;
  // The event task may stamp the disconnect a moment after the bridge read its clock.
  return elapsedMs(now, outage_started_ms) <= kLinkDropAttributionMs ||
         elapsedMs(outage_started_ms, now) <= kLinkDropAttributionMs;
}

// The first reconnect after the link returns always makes a real attempt. An outage
// the link caused holds the ladder where it was; any other outage advances it, but
// the attempt cannot trip the breaker (the next ordinary due attempt can).
static inline BackoffAdvance advanceBackoffForLinkRecovery(uint8_t reconnect_backoff,
                                                           uint8_t max_backoff_failures,
                                                           bool outage_caused_by_link = false) {
  if (outage_caused_by_link) {
    BackoffAdvance held = {reconnect_backoff, max_backoff_failures, false, true};
    return held;
  }
  BackoffAdvance result = advanceBackoff(reconnect_backoff, max_backoff_failures);
  result.circuit_breaker_tripped = false;
  result.should_reconnect = true;
  return result;
}

// WiFi station reconnect backoff. The bridge drives its own STA reconnect loop
// separate from the per-slot MQTT reconnects, with a slightly longer first rung
// (15 s vs the slot ladder's 10 s). Extracted from handleWiFiConnection() so the
// ladder and its wrap-safe timing are exercised by host tests instead of a
// second inline copy of the backoff math.
static inline uint32_t wifiReconnectBackoffMs(uint8_t attempt) {
  static const uint32_t kBackoffMs[] = {
    15000UL, 30000UL, 60000UL, 120000UL, 300000UL
  };
  const uint8_t index = attempt < 5 ? attempt : 4;
  return kBackoffMs[index];
}

// A reconnect is due only once the link has been down for the current rung AND
// no attempt has been made within that rung (both measured wrap-safely). This
// mirrors the two-part guard the bridge applied inline.
static inline bool wifiReconnectDue(uint32_t now, uint32_t disconnected_since,
                                    uint32_t last_attempt, uint8_t attempt) {
  uint32_t delay = wifiReconnectBackoffMs(attempt);
#if defined(MESH_WIFI_RECOVERY) && MESH_WIFI_RECOVERY
  // The driver may still be authenticating or performing its own AP retry.
  // Do not abort that work with the shorter ordinary MQTT reconnect rungs.
  if (delay < 60000UL) delay = 60000UL;
#endif
  return elapsedMs(now, disconnected_since) >= delay &&
         elapsedMs(now, last_attempt) >= delay;
}

// The attempt counter climbs to 5 and then saturates; the index clamp in
// wifiReconnectBackoffMs() holds it at the 300 s rung.
static inline uint8_t nextWifiBackoffAttempt(uint8_t attempt) {
  return attempt < 5 ? static_cast<uint8_t>(attempt + 1) : attempt;
}

// Each later slot expires up to five percent of the base lifetime earlier,
// capped at five minutes per slot. Runtime slot indexes are bounded by the
// persisted MQTT slot count; the final clamp also prevents underflow if this
// helper is used with unexpected input.
static inline uint32_t jwtLifetimeSecs(uint32_t base_lifetime, uint8_t slot_index) {
  uint32_t per_slot_stagger = base_lifetime / 20UL;
  if (per_slot_stagger > kMaxJwtStaggerSecs) {
    per_slot_stagger = kMaxJwtStaggerSecs;
  }
  uint64_t stagger = static_cast<uint64_t>(slot_index) * per_slot_stagger;
  if (stagger > base_lifetime) {
    stagger = base_lifetime;
  }
  return base_lifetime - static_cast<uint32_t>(stagger);
}

static inline uint32_t renewalBufferSecs(uint32_t lifetime_secs) {
  uint32_t buffer = lifetime_secs / 10UL;
  if (buffer < 60UL) buffer = 60UL;
  if (buffer > 300UL) buffer = 300UL;
  return buffer;
}

static inline bool tokenNeedsRenewal(bool time_synced, uint32_t current_time,
                                     uint32_t token_expires_at,
                                     uint32_t renewal_buffer_secs) {
  if (!time_synced) {
    return token_expires_at == 0;
  }
  if (token_expires_at < kMinimumValidEpoch) {
    return true;
  }
  if (current_time >= token_expires_at) {
    return true;
  }
  return current_time >= token_expires_at - renewal_buffer_secs;
}

// Reuse credentials only when their validity is known to outlast the next
// handshake. Uncertain credentials are refreshed before reconnecting.
static inline bool canReuseJwtForReconnect(bool time_synced, bool has_token,
                                           bool force_mint,
                                           uint32_t current_time,
                                           uint32_t token_expires_at,
                                           uint32_t renewal_buffer_secs) {
  const uint32_t floor_secs =
      renewal_buffer_secs > UINT32_MAX - kJwtReconnectSafetyMarginSecs
          ? UINT32_MAX
          : renewal_buffer_secs + kJwtReconnectSafetyMarginSecs;
  return time_synced && has_token && !force_mint &&
         token_expires_at >= kMinimumValidEpoch &&
         current_time < token_expires_at &&
         (token_expires_at - current_time) > floor_secs;
}

static inline bool renewalAttemptAllowed(uint32_t now, uint32_t last_attempt) {
  return elapsedMs(now, last_attempt) >= kRenewalThrottleMs;
}

static inline bool jwtClockAvailable(bool ntp_synced, uint32_t current_time) {
  return ntp_synced || current_time >= kJwtClockThreshold;
}

// How a given MQTT slot fares at bridge setup on this hardware. MQTTBridge's
// setup loop iterates runtime slots in index order and connects the first
// `max_active` *enabled* slots, skipping the rest (each WSS/TLS link needs
// ~40 KB internal heap, so non-PSRAM caps at 2 concurrent, PSRAM at 5). Slots at
// or beyond the runtime array size (`slot_count`, e.g. 3 on non-PSRAM) are never
// iterated at all. Extracted so the CLI can tell the operator, at
// `set mqttN.preset` time, whether a slot will actually come up -- and so the
// exact rule is host-tested rather than hand-reasoned (it is easy to conflate
// slot_count with max_active).
enum class SlotActivation : uint8_t {
  Connects,       // enabled and within the concurrent-connection budget
  Disabled,       // slot has no preset ("none") -- not attempted
  BeyondArray,    // index >= slot_count: outside the runtime slot array here
  OverActiveCap,  // enabled, but lower-numbered slots already fill the budget
};

// `enabled` must have at least `slot_count` entries; `slot` is 0-based. Mirrors
// the bridge's first-come-by-index activation order exactly.
static inline SlotActivation classifySlotActivation(int slot, const bool* enabled,
                                                    int slot_count, int max_active) {
  if (slot < 0) return SlotActivation::Disabled;
  if (slot >= slot_count) return SlotActivation::BeyondArray;
  if (enabled == nullptr || !enabled[slot]) return SlotActivation::Disabled;
  int rank = 0;  // this slot's position among enabled slots, counting by index
  for (int i = 0; i <= slot; i++) {
    if (enabled[i]) rank++;
  }
  return (rank <= max_active) ? SlotActivation::Connects
                              : SlotActivation::OverActiveCap;
}

enum class StaleTokenAction : uint8_t {
  Defer,
  Reconnect,
  Bounce,
  KeepAlive,
};

// A failed mint must not reconnect with credentials that a clock correction
// just invalidated. A live session only needs a bounce when its broker enforces
// token expiration on the existing connection.
static inline StaleTokenAction classifyStaleToken(bool minted, bool connected,
                                                  bool broker_enforces_exp) {
  if (!minted) return StaleTokenAction::Defer;
  if (!connected) return StaleTokenAction::Reconnect;
  return broker_enforces_exp ? StaleTokenAction::Bounce
                             : StaleTokenAction::KeepAlive;
}

// A renewal or corrected-clock bounce consumes one guarded handshake.
static inline bool bounceHandshakeAllowed(bool handshake_this_pass, uint32_t now,
                                          uint32_t last_cross_slot_ms) {
  return !handshake_this_pass && !reconnectGuardActive(now, last_cross_slot_ms);
}

static inline bool renewalBounceNeeded(bool old_token_imminent, bool broker_enforces_exp,
                                       bool connected) {
  return (old_token_imminent && broker_enforces_exp) || !connected;
}

enum class RenewalStep : uint8_t { None, Wait, Renew, Bounce };

static inline RenewalStep renewalStep(bool due, bool attempt_allowed, bool bounce_needed,
                                      bool handshake_allowed) {
  if (!due || !attempt_allowed) return RenewalStep::None;
  if (!bounce_needed) return RenewalStep::Renew;
  return handshake_allowed ? RenewalStep::Bounce : RenewalStep::Wait;
}

static inline bool yieldsToWaitingBounce(uint8_t waiting_mask, int slot_index) {
  return (waiting_mask & ~(1U << slot_index)) != 0;
}

static inline bool owedDispatchNeedsMint(bool time_synced, bool has_token, uint32_t current_time,
                                         uint32_t staged_expires_at,
                                         uint32_t renewal_buffer_secs) {
  return !canReuseJwtForReconnect(time_synced, has_token, false, current_time,
                                  staged_expires_at, renewal_buffer_secs);
}

enum class OwedBounceStep : uint8_t { Settled, Wait, Reconnect, Bounce };

static inline OwedBounceStep owedBounceStep(bool fresh_token_applied, bool connected,
                                            bool broker_enforces_exp, bool handshake_allowed) {
  if (fresh_token_applied) return OwedBounceStep::Settled;
  const StaleTokenAction action = classifyStaleToken(true, connected, broker_enforces_exp);
  if (action == StaleTokenAction::KeepAlive) return OwedBounceStep::Settled;
  if (!handshake_allowed) return OwedBounceStep::Wait;
  return action == StaleTokenAction::Reconnect ? OwedBounceStep::Reconnect
                                               : OwedBounceStep::Bounce;
}

enum class ClockSource : uint8_t {
  None,
  System,
  Rtc,
};

// RTCClock carries Unix seconds in a uint32_t. Validate the signed system
// time before converting it: time(nullptr) uses -1 for failure, which would
// otherwise become UINT32_MAX and look newer than every minimum-epoch check.
// Reject values beyond the RTC wire/storage range as well instead of wrapping
// them into an apparently plausible earlier date.
static inline bool checkedRtcEpoch(int64_t candidate,
                                   uint32_t min_valid_epoch,
                                   uint32_t& accepted) {
  accepted = 0;
  if (candidate < 0
      || static_cast<uint64_t>(candidate) > UINT32_MAX) {
    return false;
  }
  const uint32_t converted = static_cast<uint32_t>(candidate);
  if (converted < min_valid_epoch) return false;
  accepted = converted;
  return true;
}

// Prefer a plausible system clock, then an RTC. Server validation may not use
// a local clock as evidence that the requested NTP host answered.
static inline ClockSource chooseFallbackClock(bool validating_server,
                                              uint32_t system_time,
                                              uint32_t rtc_time,
                                              uint32_t min_valid_epoch) {
  if (validating_server) return ClockSource::None;
  if (system_time >= min_valid_epoch) return ClockSource::System;
  if (rtc_time >= min_valid_epoch) return ClockSource::Rtc;
  return ClockSource::None;
}

} // namespace MQTTConnectionPolicy
