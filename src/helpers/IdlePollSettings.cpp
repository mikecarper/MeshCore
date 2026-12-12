#include "IdlePollSettings.h"

#include "CheckedSettingsFile.h"
#if defined(ESP32_PLATFORM)
#include <nvs.h>
#elif defined(NRF52_PLATFORM) || defined(STM32_PLATFORM)
#include "AtomicFileWriter.h"
#else
#include "ContactFileTransaction.h"
#endif
#include <stdio.h>
#include <string.h>

namespace mesh { namespace power {
namespace {
constexpr char path[] = "/idle_poll_v1";
#if !defined(NRF52_PLATFORM) && !defined(STM32_PLATFORM)
constexpr char backup[] = "/idle_poll_v1.bak";
#endif
FILESYSTEM* settings_fs = nullptr;
uint16_t active_ms = infrastructureIdlePollMs;
const uint8_t* power_mode = nullptr;
uint16_t max_poll_ms = 0;

#if defined(ESP32_PLATFORM)
constexpr char storage_namespace[] = "mesh-power";
constexpr char storage_key[] = "idle-poll-ms";

uint16_t readNvsSetting() {
  nvs_handle_t handle;
  if (nvs_open(storage_namespace, NVS_READONLY, &handle) != ESP_OK) return 0;
  uint16_t ms = 0;
  const esp_err_t status = nvs_get_u16(handle, storage_key, &ms);
  nvs_close(handle);
  return status == ESP_OK && ms <= maximumIdlePollMs ? ms : 0;
}
#endif

uint16_t readSetting(const char* name) {
  uint8_t data[4];
  if (!storage::readFixedSettingsFile(settings_fs, name, data, sizeof(data))) return 0;
  const uint16_t ms = uint16_t(data[0]) | (uint16_t(data[1]) << 8);
  const uint16_t check = uint16_t(data[2]) | (uint16_t(data[3]) << 8);
  return (ms ^ check) == UINT16_MAX && ms <= maximumIdlePollMs ? ms : 0;
}

bool writeSetting(uint16_t ms) {
#if defined(ESP32_PLATFORM)
  // A small NVS record avoids synchronous file publication on large SPIFFS volumes.
  nvs_handle_t handle;
  if (nvs_open(storage_namespace, NVS_READWRITE, &handle) != ESP_OK) return false;
  const bool saved = nvs_set_u16(handle, storage_key, ms) == ESP_OK
      && nvs_commit(handle) == ESP_OK;
  nvs_close(handle);
  return saved;
#else
  if (!settings_fs) return false;
  const auto low = static_cast<uint8_t>(ms);
  const auto high = static_cast<uint8_t>(ms >> 8);
  const uint8_t data[] = {low, high, uint8_t(~low), uint8_t(~high)};
#if defined(NRF52_PLATFORM)
  return storage::writeCheckedSettingsFile(settings_fs, path, data, sizeof(data))
      == AtomicFileWriter::Outcome::Committed;
#elif defined(STM32_PLATFORM)
  AtomicFileWriter file(settings_fs, path);
  return file.commit(file.write(data, sizeof(data)) == sizeof(data));
#else
  ContactFileTransaction file(settings_fs, path);
  return file && file.write(data, sizeof(data)) == sizeof(data)
      && file.commit() && readSetting(path) == ms;
#endif
#endif
}

uint16_t parseInterval(const char* text) {
  while (*text == ' ' || *text == '\t') ++text;
  if (*text == '+') ++text;
  unsigned value = 0;
  while (*text >= '0' && *text <= '9') {
    value = value * 10 + (*text++ - '0');
    if (value > maximumIdlePollMs) return 0;
  }
  while (*text == ' ' || *text == '\t') ++text;
  return *text == 0 ? value : 0;
}
} // namespace

void beginIdlePollSettings(FILESYSTEM* fs, uint16_t default_ms,
                           const uint8_t* mode, uint16_t max_mode_ms) {
  settings_fs = fs;
  power_mode = mode;
  max_poll_ms = max_mode_ms;
  uint16_t saved = 0;
#if defined(ESP32_PLATFORM)
  saved = readNvsSetting();
#endif
  if (!saved) saved = readSetting(path);
#if !defined(NRF52_PLATFORM) && !defined(STM32_PLATFORM)
  if (!saved) saved = readSetting(backup);
#endif
  active_ms = saved ? saved : default_ms;
}

static bool usingMaxMode() { return power_mode && *power_mode == maxMode; }

uint16_t idlePollMillis() { return usingMaxMode() ? max_poll_ms : active_ms; }

#if defined(ESP32_PLATFORM)
bool eraseIdlePollSetting() {
  nvs_handle_t handle;
  const esp_err_t opened = nvs_open(storage_namespace, NVS_READONLY, &handle);
  if (opened != ESP_OK) return opened == ESP_ERR_NVS_NOT_FOUND;
  nvs_close(handle);
  if (nvs_open(storage_namespace, NVS_READWRITE, &handle) != ESP_OK) return false;
  const esp_err_t status = nvs_erase_key(handle, storage_key);
  const bool erased = status == ESP_ERR_NVS_NOT_FOUND
      || (status == ESP_OK && nvs_commit(handle) == ESP_OK);
  nvs_close(handle);
  return erased;
}
#endif

__attribute__((noinline))
bool handleIdlePollCommand(const char* command, char* reply, size_t capacity,
                          uint16_t& milliseconds, bool (*save)(void*), void* context) {
  const bool set = command[0] == 's';
  if (!set && command[0] != 'g') return false;
  constexpr char suffix[] = "et powersaving.poll.ms";
  if (strncmp(command + 1, suffix, sizeof(suffix) - 1) != 0) return false;
  const char* arg = command + sizeof(suffix);
  if (!set) {
    if (*arg) return false;
    snprintf(reply, capacity, "> %u", unsigned(milliseconds));
    return true;
  }
  if (*arg && *arg != ' ' && *arg != '\t') return false;
  const uint16_t ms = parseInterval(arg);
  const char* result = "OK";
  if (ms == 0) {
    result = "Error: 1-4096 ms";
  } else if (!save) {
    result = "Error: set powersaving on before editing the poll interval";
  } else if (ms != milliseconds) {
    const uint16_t before = milliseconds;
    milliseconds = ms;
    if (!save(context)) {
      milliseconds = before;
      result = "Error: save failed";
    }
  }
  snprintf(reply, capacity, "%s", result);
  return true;
}

bool handleIdlePollCommand(const char* command, char* reply, size_t capacity) {
  if (usingMaxMode()) {
    // Use the same parser but never overwrite the user's regular poll setting.
    uint16_t effective = max_poll_ms;
    return handleIdlePollCommand(command, reply, capacity, effective, nullptr, nullptr);
  }
  return handleIdlePollCommand(command, reply, capacity, active_ms,
      [](void*) { return writeSetting(active_ms); }, nullptr);
}

}} // namespace mesh::power
