#pragma once

#include <cstddef>
#include <cstdint>
#include <helpers/IdentityStore.h>

namespace mesh { namespace power {

constexpr uint16_t infrastructureIdlePollMs = 64;
constexpr uint16_t polledCompanionIdlePollMs = 12;
constexpr uint16_t gpioCompanionIdlePollMs = 32;
constexpr uint16_t noInputCompanionIdlePollMs = 64;
constexpr uint16_t headlessCompanionBleIntervalMs = 1000;
constexpr uint16_t maximumIdlePollMs = 4096;

void beginIdlePollSettings(FILESYSTEM* fs, uint16_t default_ms);
uint16_t idlePollMillis();
#if defined(ESP32_PLATFORM)
bool eraseIdlePollSetting();
#endif
bool handleIdlePollCommand(const char* command, char* reply, size_t capacity);
bool handleIdlePollCommand(const char* command, char* reply, size_t capacity,
                          uint16_t& milliseconds, bool (*save)(void*), void* context);

}} // namespace mesh::power
