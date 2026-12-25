#pragma once

#include "../companion/mc_ble.h"
#include <errno.h>
#include <stdio.h>

// Zephyr requests the normal GAP range automatically on connection. The
// Companion can ask for an extended interval only while idle. A peer may
// decline the request, so always query the controller for the live value.
class BluetoothTiming {
  uint16_t preferred_ = 0;
  uint16_t requested_ = 0;
  uint32_t generation_ = 0;
  uint32_t active_ = 0;
  uint32_t retry_at_ = 0;
  bool retry_ = false;
 public:
  void setPreferredInterval(uint16_t units) { preferred_ = units; }

  void service(uint32_t now, bool busy, bool saving) {
    const uint32_t session = mc_ble_generation();
    if (generation_ != session) {
      generation_ = session;
      active_ = now;
      requested_ = 0;
      retry_ = false;
    }
    if (busy) active_ = now;
    const uint16_t target = saving && now - active_ >= 3000 ? preferred_ : 0;
    if (target == requested_ || (retry_ && now - retry_at_ < 250)) return;
    const int rc = mc_ble_request_interval(session, target);
    retry_ = rc == -EBUSY || rc == -EAGAIN || rc == -ENOMEM;
    if (retry_) retry_at_ = now;
    else requested_ = target;
  }

  void formatConnectionTiming(char *reply, size_t size) const {
    struct mc_ble_timing live = {};
    mc_ble_get_timing(&live);
    const unsigned wanted = preferred_ ? preferred_ : CONFIG_BT_PERIPHERAL_PREF_MAX_INT;
    snprintf(reply, size, live.interval ? "Req %s%u.%02u ms, live %u.%02u ms L%u T%u ms"
                                        : "Req %s%u.%02u ms, link down",
             preferred_ ? "" : "auto 15-", wanted * 5 / 4, wanted % 4 * 25,
             live.interval * 5u / 4, live.interval % 4u * 25,
             unsigned(live.latency), live.timeout * 10u);
  }
};
