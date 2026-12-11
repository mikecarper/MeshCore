#pragma once

#include <stdint.h>

namespace mesh { namespace ui {

class CompanionInputWake {
  uint32_t last_activity = 0;
  bool active = false;

public:
  // Leave margin beyond the default 15-second display timeout so its power
  // service runs even when the configured idle poll is several seconds.
  static constexpr uint32_t holdMillis = 20000;

  void noteActivity(uint32_t now) {
    last_activity = now;
    active = true;
  }

  bool keepsAwake(uint32_t now) {
    active = active && uint32_t(now - last_activity) < holdMillis;
    return active;
  }
};

inline CompanionInputWake& companionInputWake() {
  static CompanionInputWake wake;
  return wake;
}

// Set by a GPIO ISR. Debounce and the wake timer are serviced in the main loop.
inline volatile bool& companionInputEdge() {
  static volatile bool pending = false;
  return pending;
}

inline void signalCompanionInputEdge() { companionInputEdge() = true; }

} }
