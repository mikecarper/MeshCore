#pragma once

#include <stdint.h>

namespace mesh { namespace tcxo {

constexpr uint16_t normalUs = MC_SX1262_NORMAL_TCXO_US;
constexpr uint16_t defaultUs = SX1262_TCXO_DELAY_US;
constexpr uint16_t minimumUs = 800;

// Radio1 and Radio2 share one physical oscillator. Only the native RX duty
// cycle sequencer uses the short delay. Keep saved intent separate from the
// delay admitted by the receiver, which may still own an unread packet.
struct Policy {
  uint16_t requested = defaultUs;
  uint16_t admitted = defaultUs;
  uint32_t faults = 0;
  uint32_t wakeFlags = 0;
  bool identified = false;
  bool present = false;
  bool checked = false;
  bool blocked = false;
  bool pending = false;
  bool restore = false;

  uint32_t transitionUs() const { return present ? requested + 1000UL : 1000UL; }
  uint32_t activeTransitionUs() const { return present ? admitted + 1000UL : 1000UL; }

  void initialize(bool has_tcxo) {
    identified = true;
    present = has_tcxo;
    checked = restore = false;
    // A watchdog recovery must not re-enable an already failed fast start.
  }

  void admit() {
    if (!pending) return;
    admitted = requested;
    checked = blocked = pending = false;
  }

  void fault() {
    if (!blocked) ++faults;
    blocked = true;
    checked = false;
  }
};

inline Policy& state() {
  static Policy policy;
  return policy;
}

}} // namespace mesh::tcxo
