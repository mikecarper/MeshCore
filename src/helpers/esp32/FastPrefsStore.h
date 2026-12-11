#pragma once

#include <stddef.h>
#include <stdint.h>

#if defined(ESP_PLATFORM)
#include <nvs.h>

namespace mesh {
namespace esp32 {
namespace fastprefs {

// These versioned NVS blobs commit full preference images before CLI replies.
// Boot replays each blob through its existing verified filesystem transaction.
static constexpr size_t MaxCommonImageSize = 1536;
static constexpr size_t MinCommonImageSize = 290;
static constexpr size_t MaxObserverImageSize = 3072;
static constexpr size_t MinObserverImageSize = 2700;
static constexpr const char* CommonNamespace = "mesh-com-prefs";
static constexpr const char* ObserverNamespace = "mesh-obs-prefs";
static constexpr const char* Key = "image-v1";

inline bool saveRecord(const char* space, const uint8_t* image, size_t size,
                       size_t minimum, size_t maximum) {
  if (!image || size < minimum || size > maximum) return false;
  nvs_handle_t handle;
  if (nvs_open(space, NVS_READWRITE, &handle) != ESP_OK) return false;
  const bool saved = nvs_set_blob(handle, Key, image, size) == ESP_OK
      && nvs_commit(handle) == ESP_OK;
  nvs_close(handle);
  return saved;
}

// A zero length means no valid image. NVS verifies its stored entry checksum;
// a failed or oversized read leaves the existing SPIFFS image untouched.
inline size_t readRecord(const char* space, uint8_t* image, size_t capacity,
                         size_t minimum) {
  if (!image || capacity < minimum) return 0;
  nvs_handle_t handle;
  if (nvs_open(space, NVS_READONLY, &handle) != ESP_OK) return 0;
  size_t size = 0;
  const esp_err_t sized = nvs_get_blob(handle, Key, nullptr, &size);
  if (sized != ESP_OK || size < minimum || size > capacity) {
    nvs_close(handle);
    return 0;
  }
  size_t loaded = size;
  const esp_err_t result = nvs_get_blob(handle, Key, image, &loaded);
  nvs_close(handle);
  return result == ESP_OK && loaded == size ? loaded : 0;
}

inline bool eraseRecord(const char* space) {
  nvs_handle_t handle;
  const esp_err_t opened = nvs_open(space, NVS_READWRITE, &handle);
  if (opened == ESP_ERR_NVS_NOT_FOUND) return true;
  if (opened != ESP_OK) return false;
  const esp_err_t erased = nvs_erase_key(handle, Key);
  const bool ok = erased == ESP_ERR_NVS_NOT_FOUND
      || (erased == ESP_OK && nvs_commit(handle) == ESP_OK);
  nvs_close(handle);
  return ok;
}

inline bool saveCommon(const uint8_t* image, size_t size) {
  return saveRecord(CommonNamespace, image, size,
                    MinCommonImageSize, MaxCommonImageSize);
}
inline size_t readCommon(uint8_t* image, size_t capacity) {
  return readRecord(CommonNamespace, image, capacity, MinCommonImageSize);
}
inline bool eraseCommon() { return eraseRecord(CommonNamespace); }

inline bool saveObserver(const uint8_t* image, size_t size) {
  return saveRecord(ObserverNamespace, image, size,
                    MinObserverImageSize, MaxObserverImageSize);
}
inline size_t readObserver(uint8_t* image, size_t capacity) {
  return readRecord(ObserverNamespace, image, capacity, MinObserverImageSize);
}
inline bool eraseObserver() { return eraseRecord(ObserverNamespace); }

}  // namespace fastprefs
}  // namespace esp32
}  // namespace mesh
#endif
