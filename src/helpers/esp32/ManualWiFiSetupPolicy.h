#pragma once

#include "../WirelessControl.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

namespace mesh { namespace wifi {

enum class ManualSetupPermission { Ready, Pending, Failed };

// A physical WiFi Setup request is an explicit choice to enable the radio.
// Use the same saved policy and deferred transition as the CLI, then start
// the AP only after the transition has completed in the normal main loop.
inline ManualSetupPermission prepareManualSetup(char* reply, size_t size,
                                                 uint32_t now) {
  auto& wireless = mesh::wireless::control();
  if (wireless.pending()) {
    snprintf(reply, size, "WiFi radio transition pending");
    return ManualSetupPermission::Pending;
  }
  const char* command = wireless.masterOff() ? "set 2.4ghz on"
      : !wireless.wifiPreference() ? "set wifi on" : nullptr;
  if (command) {
    if (!wireless.handle(command, reply, size, now, mesh::wireless::Independent)
        || strncmp(reply, "OK", 2) != 0) return ManualSetupPermission::Failed;
    snprintf(reply, size, "Enabling WiFi for setup...");
    return ManualSetupPermission::Pending;
  }
  if (wireless.backgroundBlocked(mesh::wireless::WiFi)) {
    snprintf(reply, size, "Error: WiFi radio unavailable");
    return ManualSetupPermission::Failed;
  }
  return ManualSetupPermission::Ready;
}

}} // namespace mesh::wifi
