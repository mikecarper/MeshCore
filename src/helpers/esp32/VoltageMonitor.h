#pragma once

#include <stddef.h>
#include <stdint.h>

namespace mesh { namespace esp32 { namespace voltage {

// Called before releasing deep-sleep holds, and while the application is idle.
void checkWake();
void service(bool busy, bool (*ready)() = nullptr);
bool command(const char* text, char* reply, size_t capacity);

// Scope recovery strictly to a low-battery UI shutdown. Shutdown can return
// (e.g. a pending filesystem flush), so never latch a later manual power-off.
class AutomaticShutdown {
public:
  explicit AutomaticShutdown(uint16_t cutoff);
  ~AutomaticShutdown();
};

void armRecovery();

}}} // namespace mesh::esp32::voltage
