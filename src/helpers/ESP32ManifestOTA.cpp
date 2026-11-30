#ifdef ESP_PLATFORM

#include "ESP32Board.h"
#include "NetworkLink.h"

// ---------------------------------------------------------------------------
// Manifest-driven pull OTA (observer / MQTT-bridge builds only)
//
// The observer already holds a live WiFi station connection (for the MQTT
// bridge) and embeds a root-CA bundle, so it can fetch its own firmware. The
// caller (CommonCLI) stops the MQTT bridge first to free heap/TLS, then calls
// this. We read the web-flasher manifest (config.json), find the `flash-update`
// (app-only) build for our own variant, refuse partition-change releases (OTA
// can't rewrite the partition table), skip if already up to date, then stream
// the .bin straight into the inactive OTA slot via HTTPUpdate.
// ---------------------------------------------------------------------------
#if defined(WITH_MQTT_BRIDGE)
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <HTTPUpdate.h>
#include <ArduinoJson.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <esp_partition.h>
#include <esp_ota_ops.h>
#include <esp_image_format.h>
#include "OtaChannel.h"
#include "OtaCheckPolicy.h"
#include <atomic>

static portMUX_TYPE ota_check_mux = portMUX_INITIALIZER_UNLOCKED;
static struct {
  OtaCheckPolicy::State state;
  ESP32Board* board;
  const char* version;
  uint8_t channel;
  char reply[160];
} ota_check;

static void ota_check_entry(void*) {
  char reply[160] = {};
  portENTER_CRITICAL(&ota_check_mux);
  ESP32Board* board = ota_check.board;
  const char* version = ota_check.version;
  const uint8_t channel = ota_check.channel;
  portEXIT_CRITICAL(&ota_check_mux);
  NetworkLink& network = activeNetworkLink();
  network.lockSwitching();
  board->otaFromManifestImpl(ota_resolve_base(channel), version, true, reply);
  network.unlockSwitching();
  const uint32_t now = millis();
  portENTER_CRITICAL(&ota_check_mux);
  memcpy(ota_check.reply, reply, sizeof(reply));
  OtaCheckPolicy::complete(ota_check.state, now, channel);
  portEXIT_CRITICAL(&ota_check_mux);
  vTaskDelete(nullptr);
}

void ESP32Board::otaCheck(uint8_t channel, const char* current_ver, char reply[]) {
  char snapshot[160] = {};
  portENTER_CRITICAL(&ota_check_mux);
  const auto read = OtaCheckPolicy::read(ota_check.state, millis(), channel);
  if (read.reply == OtaCheckPolicy::Reply::Cached) {
    memcpy(snapshot, ota_check.reply, sizeof(snapshot));
  }
  if (read.start) {
    ota_check.board = this;
    ota_check.version = current_ver;
    ota_check.channel = channel;
  }
  portEXIT_CRITICAL(&ota_check_mux);

  // Core 0's idle task frees the finished worker's stack and TCB.
  if (read.start && xTaskCreatePinnedToCore(ota_check_entry, "ota-check", 8192,
                                           nullptr, 1, nullptr, 0) != pdPASS) {
    strcpy(snapshot, "ERR: OTA task spawn failed");
    portENTER_CRITICAL(&ota_check_mux);
    memcpy(ota_check.reply, snapshot, sizeof(snapshot));
    OtaCheckPolicy::complete(ota_check.state, millis(), channel);
    portEXIT_CRITICAL(&ota_check_mux);
    strcpy(reply, snapshot);
    return;
  }
  switch (read.reply) {
    case OtaCheckPolicy::Reply::Cached:
      snprintf(reply, 160, "[%lus ago] %s", (unsigned long)(read.age_ms / 1000), snapshot);
      break;
    case OtaCheckPolicy::Reply::Started:
      strcpy(reply, "OTA check started; read again in a few seconds");
      break;
    case OtaCheckPolicy::Reply::Running:
      strcpy(reply, "OTA check running; read again in a few seconds");
      break;
    case OtaCheckPolicy::Reply::Busy:
      strcpy(reply, "ERR: OTA update busy; retry check later");
      break;
  }
}

#else
void ESP32Board::otaCheck(uint8_t, const char*, char reply[]) {
  strcpy(reply, "ERR: not supported");
}
#endif  // WITH_MQTT_BRIDGE

#endif  // ESP_PLATFORM
