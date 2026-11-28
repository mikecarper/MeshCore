#if defined(MC_V4_RF24_HARD_OFF)

#include "V4RfOffLab.h"
#include <atomic>
#include <cstdio>
#include <cstring>
#include <esp_attr.h>
#include <esp_bt.h>
#include <esp_now.h>
#include <esp_wifi.h>
#include <soc/extmem_reg.h>
#include <soc/soc.h>

namespace {

constexpr bool disabled = MC_V4_RF24_HARD_OFF != 0;
std::atomic<unsigned> wifiInitCalls{0};
std::atomic<unsigned> wifiStartCalls{0};
std::atomic<unsigned> espNowInitCalls{0};
std::atomic<bool> espNowInitialized{false};
std::atomic<unsigned> btInitCalls{0};
std::atomic<unsigned> btEnableCalls{0};

}  // namespace

extern "C" {
esp_err_t __real_esp_wifi_init(const wifi_init_config_t*);
esp_err_t __real_esp_wifi_start();
esp_err_t __real_esp_now_init();
esp_err_t __real_esp_now_deinit();
esp_err_t __real_esp_bt_controller_init(esp_bt_controller_config_t*);
esp_err_t __real_esp_bt_controller_enable(esp_bt_mode_t);

esp_err_t __wrap_esp_wifi_init(const wifi_init_config_t* config) {
  wifiInitCalls.fetch_add(1, std::memory_order_relaxed);
  return disabled ? ESP_ERR_WIFI_NOT_INIT : __real_esp_wifi_init(config);
}

esp_err_t __wrap_esp_wifi_start() {
  wifiStartCalls.fetch_add(1, std::memory_order_relaxed);
  return disabled ? ESP_ERR_WIFI_NOT_INIT : __real_esp_wifi_start();
}

esp_err_t __wrap_esp_now_init() {
  espNowInitCalls.fetch_add(1, std::memory_order_relaxed);
  if (disabled) return ESP_ERR_ESPNOW_NOT_INIT;
  const esp_err_t status = __real_esp_now_init();
  if (status == ESP_OK) espNowInitialized.store(true, std::memory_order_relaxed);
  return status;
}

esp_err_t __wrap_esp_now_deinit() {
  const esp_err_t status = __real_esp_now_deinit();
  if (status == ESP_OK) espNowInitialized.store(false, std::memory_order_relaxed);
  return status;
}

esp_err_t __wrap_esp_bt_controller_init(esp_bt_controller_config_t* config) {
  btInitCalls.fetch_add(1, std::memory_order_relaxed);
  return disabled ? ESP_ERR_NOT_SUPPORTED : __real_esp_bt_controller_init(config);
}

esp_err_t __wrap_esp_bt_controller_enable(esp_bt_mode_t mode) {
  btEnableCalls.fetch_add(1, std::memory_order_relaxed);
  return disabled ? ESP_ERR_NOT_SUPPORTED : __real_esp_bt_controller_enable(mode);
}
}

void v4rf24::shutDown() {
  if (!disabled) return;
  if (espNowInitialized.load(std::memory_order_relaxed)) esp_now_deinit();
  wifi_mode_t mode = WIFI_MODE_NULL;
  if (esp_wifi_get_mode(&mode) == ESP_OK) {
    esp_wifi_stop();
    esp_wifi_deinit();
  }
  if (esp_bt_controller_get_status() == ESP_BT_CONTROLLER_STATUS_ENABLED)
    esp_bt_controller_disable();
  if (esp_bt_controller_get_status() == ESP_BT_CONTROLLER_STATUS_INITED)
    esp_bt_controller_deinit();
}

void v4rf24::printStatus(char* reply, size_t size) {
  wifi_mode_t wifiMode = WIFI_MODE_NULL;
  const esp_err_t wifiResult = esp_wifi_get_mode(&wifiMode);
  const bool espNow = espNowInitialized.load(std::memory_order_relaxed);
  snprintf(reply, size, "> hard=%u wifi=%d mode=%d now=%d bt=%d wi=%u ws=%u ni=%u bi=%u be=%u",
           static_cast<unsigned>(disabled), static_cast<int>(wifiResult),
           static_cast<int>(wifiMode), static_cast<int>(espNow),
           static_cast<int>(esp_bt_controller_get_status()),
           wifiInitCalls.load(std::memory_order_relaxed),
           wifiStartCalls.load(std::memory_order_relaxed),
           espNowInitCalls.load(std::memory_order_relaxed),
           btInitCalls.load(std::memory_order_relaxed),
           btEnableCalls.load(std::memory_order_relaxed));
}

namespace {

constexpr uint32_t normalPacingMs = 96;
uint32_t cachePacingMs = normalPacingMs;
bool pacedIdlePoll = false;
uint32_t skippedIdlePolls;
bool collectCache;
v4rf24::CacheStage cacheStage = v4rf24::CacheStage::Loop;
uint32_t lastCacheCounter;
uint32_t cacheTotals[static_cast<unsigned>(v4rf24::CacheStage::Count)];

}  // namespace

uint32_t v4rf24::cachePacingIntervalMs() {
  return disabled ? cachePacingMs : 0;
}

bool v4rf24::deferIdlePoll() {
  if (!cachePacingIntervalMs() || !pacedIdlePoll) return false;
  ++skippedIdlePolls;
  return true;
}

void IRAM_ATTR v4rf24::profileCache(CacheStage next) {
  if (!collectCache) return;
  const uint32_t count = REG_READ(EXTMEM_IBUS_ACS_MISS_CNT_REG);
  cacheTotals[static_cast<unsigned>(cacheStage)] += count - lastCacheCounter;
  lastCacheCounter = count;
  cacheStage = next;
}

bool v4rf24::handleCachePacing(const char* command, char* reply, size_t size) {
  if (strcmp(command, "get rxlab.pacing.interval") == 0) {
    snprintf(reply, size, "> ms=%lu", static_cast<unsigned long>(cachePacingIntervalMs()));
    return true;
  }
  const bool idlePollOn = strcmp(command, "set rxlab.idle-poll paced") == 0;
  const bool idlePollOff = strcmp(command, "set rxlab.idle-poll normal") == 0;
  if (idlePollOn || idlePollOff || strcmp(command, "get rxlab.idle-poll") == 0) {
    if (idlePollOn || idlePollOff) pacedIdlePoll = idlePollOn;
    snprintf(reply, size, "> idle=%s skips=%lu", pacedIdlePoll ? "paced" : "normal",
             static_cast<unsigned long>(skippedIdlePolls));
    return true;
  }
  if (strcmp(command, "set rxlab.pacing on") == 0) cachePacingMs = normalPacingMs;
  else if (strcmp(command, "set rxlab.pacing off") == 0) cachePacingMs = 0;
  else if (strcmp(command, "set rxlab.cacheprofile on") == 0) {
    memset(cacheTotals, 0, sizeof(cacheTotals));
    cacheStage = CacheStage::Commands;
    lastCacheCounter = REG_READ(EXTMEM_IBUS_ACS_MISS_CNT_REG);
    collectCache = true;
  } else if (strcmp(command, "set rxlab.cacheprofile off") == 0) {
    profileCache(CacheStage::Commands);
    collectCache = false;
  } else if (strcmp(command, "get rxlab.cacheprofile") != 0) {
    return false;
  }
  snprintf(reply, size, "> pace=%u prof=%u base=%u usb=%u net=%u cli=%u radio=%u mesh=%u house=%u wait=%u",
           static_cast<unsigned>(cachePacingMs != 0), static_cast<unsigned>(collectCache),
           static_cast<unsigned>(cacheTotals[0]), static_cast<unsigned>(cacheTotals[1]),
           static_cast<unsigned>(cacheTotals[2]), static_cast<unsigned>(cacheTotals[3]),
           static_cast<unsigned>(cacheTotals[4]), static_cast<unsigned>(cacheTotals[5]),
           static_cast<unsigned>(cacheTotals[6]), static_cast<unsigned>(cacheTotals[7]));
  return true;
}

#endif
