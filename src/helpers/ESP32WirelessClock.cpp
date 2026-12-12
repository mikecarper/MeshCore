#if defined(ESP_PLATFORM) && defined(MESH_ESP32_WIRELESS_CLOCK)
#include <Arduino.h>
#include <esp_wifi.h>
#include <esp_bt.h>
#include "esp32/WirelessClock.h"

#if MESH_ESP32_ADAPTIVE_CLOCK
using mesh::esp32::cpuclock::startWireless;
#else
template <typename Start>
static esp_err_t startWireless(Start start) { return start(); }
#endif

// Re-enabling an initialized controller may skip init. Guard both entry
// points for each stack, including ESP-NOW's direct calls to the Wi-Fi SDK.
extern "C" {
esp_err_t __real_esp_wifi_init(const wifi_init_config_t*);
esp_err_t __real_esp_wifi_start();
esp_err_t __wrap_esp_wifi_init(const wifi_init_config_t* config) {
  return startWireless([&]() { return __real_esp_wifi_init(config); });
}
esp_err_t __wrap_esp_wifi_start() {
  return startWireless(__real_esp_wifi_start);
}

#if CONFIG_BT_ENABLED
esp_err_t __real_esp_bt_controller_init(esp_bt_controller_config_t*);
esp_err_t __real_esp_bt_controller_enable(esp_bt_mode_t);
esp_err_t __wrap_esp_bt_controller_init(esp_bt_controller_config_t* config) {
  return startWireless([&]() { return __real_esp_bt_controller_init(config); });
}
esp_err_t __wrap_esp_bt_controller_enable(esp_bt_mode_t mode) {
  return startWireless([&]() { return __real_esp_bt_controller_enable(mode); });
}
#endif
}
#endif
