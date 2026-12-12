#pragma once

#include <cstddef>
#include <cstdint>
#include <helpers/IdentityStore.h>
#include <helpers/PowerSavingMode.h>

namespace mesh { namespace power {

constexpr uint16_t infrastructureIdlePollMs = 64;
constexpr uint16_t polledCompanionIdlePollMs = 12;
constexpr uint16_t gpioCompanionIdlePollMs = 32;
constexpr uint16_t noInputCompanionIdlePollMs = 64;
constexpr uint16_t headlessCompanionBleIntervalMs = 1000;
constexpr uint16_t maximumIdlePollMs = 4096;

constexpr uint16_t maxInfrastructurePollMs = 512;
constexpr uint16_t maxCompanionPollMs(uint16_t default_ms) {
  return default_ms == noInputCompanionIdlePollMs ? 128 : default_ms;
}

// The mode belongs to the role's lifetime-stable node preferences.
void beginIdlePollSettings(FILESYSTEM* fs, uint16_t default_ms,
                           const uint8_t* mode, uint16_t max_mode_ms);
uint16_t idlePollMillis();
#if defined(ESP32_PLATFORM)
bool eraseIdlePollSetting();
#endif
bool handleIdlePollCommand(const char* command, char* reply, size_t capacity);
bool handleIdlePollCommand(const char* command, char* reply, size_t capacity,
                          uint16_t& milliseconds, bool (*save)(void*), void* context);

}} // namespace mesh::power
