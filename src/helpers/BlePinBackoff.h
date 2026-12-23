#pragma once

#include <atomic>
#include <stdint.h>

namespace mesh { namespace ble {

// One counter per radio. Only the BLE host changes the level after startup.
// Bond re-encryption, link loss and requests rejected during a delay leave
// both the level and deadline alone. Never sleep on a Bluetooth callback.
class PinBackoff {
  std::atomic<uint32_t> deadline_{0};
  std::atomic<uint8_t> failures_{0};

  void set(uint8_t count, uint32_t now) {
    const uint32_t delay = waitSeconds(count) * 1000u;
    const uint32_t end = now + delay;
    // Reserve zero for idle, including across the millis() rollover.
    deadline_.store(delay ? (end ? end : 1u) : 0u);
    failures_.store(count);
  }

 public:
  static constexpr uint8_t maxFailures = 79;
  static uint32_t waitSeconds(unsigned count) {
    if (count <= 20) return 0;
    if (count <= 50) return (count - 20u) * 2u;
    if (count >= maxFailures) return 1800;
    return (count - 49u) * 60u;
  }

  uint8_t failures() const { return failures_.load(); }
  bool blocked(uint32_t now) {
    uint32_t end = deadline_.load();
    while (end) {
      if (static_cast<int32_t>(now - end) < 0) return true;
      if (deadline_.compare_exchange_strong(end, 0)) break;
    }
    return false;
  }

  void restore(uint8_t count, uint32_t now) {
    if (count <= maxFailures) set(count, now);
  }

  // Bluetooth SMP Confirm Value Failed and DHKey Check Failed. Do not
  // count a dismissed prompt, stale bond, timeout or Repeated Attempts.
  static bool pinMismatch(uint8_t reason) {
    return reason == 0x04 || reason == 0x0b;
  }
  void rejected(uint8_t reason, uint32_t now) {
    if (pinMismatch(reason)) failedExchange(now);
  }

  void failedExchange(uint32_t now) {
    if (blocked(now)) return;
    const uint8_t count = failures();
    set(count < maxFailures ? count + 1u : maxFailures, now);
  }

  void paired() { set(0, 0); }
};

inline PinBackoff& pinBackoff() {
  static PinBackoff state;
  return state;
}

}}  // namespace mesh::ble
