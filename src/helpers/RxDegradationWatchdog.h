#pragma once

#include <stddef.h>
#include <stdint.h>

namespace mesh {

// A rate drop is evidence, not a measurement of sensitivity. Learn separately
// for the two profiles, but admit at most one recovery on their shared radio.
// All times are elapsed millis(), including across wrap. No wake timer or I/O.
class RxDegradationWatchdog {
 public:
  enum class Action : uint8_t { None, Agc, Hard };
  static constexpr uint32_t Window = 5UL * 60000;
  static constexpr uint32_t Cooldown = 2UL * 3600000;
  static constexpr uint8_t Training = 6, MinRate = 15;
  static constexpr uint8_t LowPercent = 35, SeverePercent = 15;

 private:
  struct Profile {
    uint16_t packets = 0, rate = 0, baseline = 0;
    uint8_t learned = 0, low = 0;

    void sample(uint32_t elapsed) {
      rate = uint16_t((uint64_t(packets) * Window + elapsed / 2) / elapsed);
      packets = 0;
      if (learned < Training) {
        // A burst followed by the usual quiet mesh must not arm recovery.
        if (rate < MinRate) { learned = 0; baseline = 0; return; }
        if (!learned || rate < baseline) baseline = rate;
        ++learned;
      } else if (rate * 100UL <= baseline * LowPercent) {
        if (low < 2) ++low;
      } else {
        low = 0;
        // Cap the influence of bursts. Let ordinary day/night changes move
        // the baseline, but freeze it while investigating a sudden drop.
        const uint32_t capped = rate > 2UL * baseline ? 2UL * baseline : rate;
        baseline = uint16_t((7UL * baseline + capped + 3) / 8);
        if (baseline < MinRate) { learned = 0; baseline = 0; }
      }
    }
    bool severe() const { return learned == Training && rate * 100UL <= baseline * SeverePercent; }
  };

  Profile profile[2];
  uint32_t generation[2] = {};
  uint32_t started = 0, tx_start = 0, recoveries = 0, last_try = 0, hard_at = 0;
  uint16_t agc_count = 0, hard_count = 0, failed = 0;
  uint8_t mode = 0, watching = 0, severe = 0;
  Action pending = Action::None;
  bool enabled = true, running = false, cooling = false;

  void restart(uint32_t now, uint32_t tx, uint32_t recovery_count) {
    profile[0] = profile[1] = {};
    watching = severe = 0;
    pending = Action::None;
    started = now;
    tx_start = tx;
    recoveries = recovery_count;
    running = true;
  }

 public:
  void invalidate() { running = false; }
  void noteReceive(uint8_t index) {
    if (running && index < 2 && profile[index].packets != UINT16_MAX)
      ++profile[index].packets;
  }
  bool due(uint32_t now) const {
    return enabled && (!running || (pending == Action::None
        ? now - started >= Window : now - last_try >= 1000));
  }

  // Called after RX delivery, before the next TX. Configuration changes
  // discard the entire mixed window, including any pending escalation.
  Action poll(uint32_t now, uint32_t tx, uint32_t recovery_count,
              const uint32_t generations[2], uint8_t current_mode) {
    if (!due(now)) return Action::None;
    if (cooling && now - hard_at >= Cooldown) cooling = false;
    const uint32_t elapsed = now - started;
    const uint32_t transmitting = tx - tx_start;
    if (!running || mode != current_mode || generation[0] != generations[0]
        || generation[1] != generations[1] || recovery_count != recoveries
        || elapsed >= 2 * Window || transmitting > elapsed / 4
        || (pending != Action::None && elapsed >= 60000)) {
      generation[0] = generations[0];
      generation[1] = generations[1];
      mode = current_mode;
      restart(now, tx, recovery_count);
      return Action::None;
    }
    last_try = now;
    if (pending != Action::None) {
      // Cancel a deferred action if the new packets alone already exceed
      // the full-window threshold. A busy guard may have hidden a rebound.
      const uint8_t threshold = pending == Action::Hard ? SeverePercent : LowPercent;
      for (const auto& p : profile) {
        if (p.low >= 2 && p.packets * 100UL > p.baseline * uint32_t(threshold)) {
          restart(now, tx, recovery_count);
          return Action::None;
        }
      }
      return pending;
    }
    started = now;
    tx_start = tx;
    bool low = false, all_severe = true;
    for (auto& p : profile) {
      p.sample(elapsed);
      if (p.low >= 2) low = true;
      if (p.learned == Training && !p.severe()) all_severe = false;
    }
    if (!watching) {
      if (low) pending = Action::Agc;
    } else {
      // Require three complete *post-AGC* windows with no healthy trained
      // profile. A moderate, lasting change should instead be relearned.
      severe = low && all_severe ? severe + 1 : 0;
      if (severe >= 3 && !cooling) pending = Action::Hard;
      else if (!low || --watching == 0) restart(now, tx, recovery_count);
    }
    return pending;
  }

  // No admission (busy/unread packet) is different from a failed hardware
  // reset. Only the former can retry, at most once per second for one minute.
  void attempted(uint32_t now, uint32_t tx, uint32_t recovery_count, bool ok) {
    if (pending == Action::None || (!ok && recovery_count == recoveries)) return;
    if (!ok && failed != UINT16_MAX) ++failed;
    if (pending == Action::Hard) {
      if (hard_count != UINT16_MAX) ++hard_count;
      hard_at = now;
      cooling = true;
      restart(now, tx, recovery_count);
    } else if (!ok) {
      restart(now, tx, recovery_count);
    } else {
      if (agc_count != UINT16_MAX) ++agc_count;
      profile[0].packets = profile[1].packets = 0;
      watching = Training;
      started = now;
      tx_start = tx;
      recoveries = recovery_count;
      pending = Action::None;
    }
  }

  bool handleCommand(const char* command, char* reply, size_t capacity);
};

} // namespace mesh
