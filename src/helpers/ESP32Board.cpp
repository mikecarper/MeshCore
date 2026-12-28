#ifdef ESP_PLATFORM
#include <helpers/ESP32GpioHold.h>

#include "ESP32Board.h"
#include "ui/OtaDisplayStatus.h"
#include "WirelessControl.h"
#include <target.h>
#include "UsbLogging.h"
#include "FileRead.h"
#include "PeripheralPinPolicy.h"
#include "RuntimePinClaims.h"
#include "RotarySettings.h"
#include "PeripheralOutputs.h"
#include "I2cExpander.h"
#include <helpers/esp32/ManagementPassword.h>
#if MESH_ENABLE_EMERGENCY_POWER
#include <esp_task_wdt.h>
#endif

namespace mesh {
namespace esp32_clock {
RTC_NOINIT_ATTR uint32_t rtc_backup_time;
RTC_NOINIT_ATTR uint32_t rtc_backup_magic;
}  // namespace esp32_clock
}  // namespace mesh

bool ESP32Board::isUserGpioAvailable(uint8_t pin) const {
  return isPeripheralOutputAvailable(pin)
      && !mesh::pins::claimedByOther(peripheralPinIdentity(pin), mesh::pins::Owner::UserGpio);
}

bool ESP32Board::isPeripheralOutputAvailable(uint8_t pin) const {
  return PeripheralPinPolicy::available(pin, PeripheralPinPolicy::Use::Output);
}

bool ESP32Board::isPeripheralPinAvailable(uint8_t pin, bool pullup) const {
  return PeripheralPinPolicy::available(pin, pullup ? PeripheralPinPolicy::Use::InputPullup
                                                 : PeripheralPinPolicy::Use::Input);
}

bool ESP32Board::isPeripheralButtonAvailable(uint8_t pin, bool pullup) const {
  return PeripheralPinPolicy::availableButton(pin, pullup);
}

#if defined(LIGHTWEIGHT_WIFI_OTA) && \
    (defined(ADMIN_PASSWORD) || defined(COMPANION_RADIO_FULL))
#include <WiFi.h>
#include "esp32/LanAccess.h"
#include <helpers/esp32/WiFiRadioPolicy.h>
#include <helpers/esp32/WiFiAccessPointPolicy.h>
#include <helpers/esp32/StaticHtml.h>
#include <Update.h>
#include <esp_app_format.h>
#include <esp_ota_ops.h>
#if __has_include(<esp_mac.h>)
#include <esp_mac.h>
#endif
#if __has_include(<esp_random.h>)
#include <esp_random.h>
#endif
#include <helpers/ota/OtaSelf.h>
#include <helpers/esp32/WiFiOtaStreamValidator.h>
#include <SHA256.h>
#include <SPIFFS.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <strings.h>

// Full Companion retains its established uploader URL on port 8080.
// Infrastructure uses port 80; CLI startup hands WebConfig's WiFi to OTA.
#if defined(COMPANION_RADIO_FULL)
static constexpr uint16_t LIGHTWEIGHT_OTA_PORT = 8080;
#else
static constexpr uint16_t LIGHTWEIGHT_OTA_PORT = 80;
#endif

class LightweightOTAServer {
  WiFiServer server{LIGHTWEIGHT_OTA_PORT};
  TaskHandle_t task = nullptr;
  volatile bool running = false;
  ESP32Board* board = nullptr;
  mesh::wifi::OtaSessionIdentity identity;

  static constexpr const char* kFlasherOrigin = "https://mikecarper.github.io";
  static void sendBrowserOrigin(WiFiClient& client) {
    client.printf("Access-Control-Allow-Origin: %s\r\nVary: Origin\r\n", kFlasherOrigin);
  }

  static void sendResponse(WiFiClient& client, int code, const char* reason,
                           const char* content_type, const char* body, size_t length,
                           bool browser_upload = false) {
    client.printf("HTTP/1.1 %d %s\r\nContent-Type: %s\r\nContent-Length: %u\r\n"
                  "Connection: close\r\nCache-Control: no-store\r\n",
                  code, reason, content_type, static_cast<unsigned>(length));
    if (browser_upload) sendBrowserOrigin(client);
    client.printf("\r\n");
    if (length) client.write(reinterpret_cast<const uint8_t*>(body), length);
  }

  bool readLine(WiFiClient& client, char* line, size_t capacity, uint32_t deadline) {
    size_t length = 0;
    while (running && client.connected()) {
      if (static_cast<int32_t>(millis() - deadline) >= 0) return false;
      while (client.available()) {
        int c = client.read();
        if (c < 0) break;
        if (c == '\n') {
          if (!length || line[length - 1] != '\r') return false;
          line[length - 1] = 0;
          return true;
        }
        if ((length && line[length - 1] == '\r') || length + 1 >= capacity
            || (c < 32 && c != '\r' && c != '\t') || c > 126) return false;
        line[length++] = static_cast<char>(c);
      }
      delay(1);
    }
    return false;
  }

  void sendPage(WiFiClient& client) {
    client.printf("HTTP/1.1 200 OK\r\nContent-Type: text/html; charset=utf-8\r\n"
                  "Content-Encoding: gzip\r\nContent-Length: %u\r\n"
                  "Connection: close\r\nCache-Control: no-store\r\nReferrer-Policy: no-referrer\r\n\r\n",
                  static_cast<unsigned>(MESH_HTML_LIGHTWEIGHT_OTA_LEN));
    client.write(MESH_HTML_LIGHTWEIGHT_OTA, MESH_HTML_LIGHTWEIGHT_OTA_LEN);
  }

  void sendLog(WiFiClient& client) {
    File log = mesh::openFileRead(&SPIFFS, "/packet_log");
    if (!log) {
      static const char missing[] = "packet log not found";
      sendResponse(client, 404, "Not Found", "text/plain", missing, sizeof(missing) - 1);
      return;
    }

    client.printf("HTTP/1.1 200 OK\r\nContent-Type: text/plain\r\nContent-Length: %u\r\n"
                  "Connection: close\r\nCache-Control: no-store\r\n\r\n",
                  static_cast<unsigned>(log.size()));
    uint8_t buf[1024];
    while (running && log.available() && client.connected()) {
      size_t count = log.read(buf, sizeof(buf));
      if (!count || client.write(buf, count) != count) break;
    }
    log.close();
  }

  void sendInfo(WiFiClient& client) {
    char json[192];
    if (!identity.writeJson(json, sizeof(json))) {
      static const char unavailable[] = "OTA identity unavailable";
      sendResponse(client, 503, "Service Unavailable", "text/plain", unavailable, sizeof(unavailable) - 1);
      return;
    }
    sendResponse(client, 200, "OK", "application/json", json, strlen(json));
  }

  void sendBrowserProof(WiFiClient& client) {
    // The browser learns the nonce from the paired radio. Prove the local
    // endpoint knows it before the browser sends its admin password.
    SHA256 sha;
    sha.update(identity.session, strlen(identity.session));
    uint8_t digest[32];
    sha.finalize(digest, sizeof(digest));
    char proof[65];
    mesh::wifi::OtaSessionIdentity::hex(proof, digest, sizeof(digest));
    sendResponse(client, 200, "OK", "text/plain", proof, sizeof(proof) - 1, true);
  }

  void sendUpdateError(WiFiClient& client, int code, const char* reason, bool browser_upload) {
    char error[96];
    snprintf(error, sizeof(error), "OTA error: %s", Update.errorString());
    sendResponse(client, code, reason, "text/plain", error, strlen(error), browser_upload);
  }

  void receiveUpdate(WiFiClient& client, size_t total, uint32_t auth_generation, bool browser_upload) {
    mesh::esp32::managementPassword::UploadGuard upload(auth_generation);
    if (!upload.acquired() || !running) {
      static const char busy[] = "password change or OTA upload in progress; retry";
      sendResponse(client, 409, "Conflict", "text/plain", busy, sizeof(busy) - 1, browser_upload);
      return;
    }
    mesh::wifi::OtaStreamValidator<SHA256> validator(identity, total);
    static const char invalid[] = "Invalid firmware image or EndF hardware identity. Select the exact board's application .bin.";
    if (!validator.valid()) {
      sendResponse(client, 400, "Bad Request", "text/plain", invalid, sizeof(invalid) - 1, browser_upload);
      return;
    }

    board->setInhibitSleep(true);
    if (!Update.begin(total, U_FLASH)) {
      sendUpdateError(client, 400, "Bad Request", browser_upload);
      return;
    }

    uint8_t buf[1024];
    size_t received_total = 0;
#if OTA_DISPLAY_FEEDBACK
    OtaDisplay::begin(OtaDisplay::Source::Upload);
    struct UploadDisplayGuard {
      ~UploadDisplayGuard() {
        OtaDisplay::finish(OtaDisplay::Source::Upload, OtaDisplay::Error::Upload);
      }
    } upload_display;
#endif
    uint32_t deadline = millis() + 15000;
    while (running && received_total < total && client.connected()) {
      int available = client.available();
      if (available <= 0) {
        if (static_cast<int32_t>(millis() - deadline) >= 0) break;
        delay(1);
        continue;
      }
      size_t wanted = total - received_total;
      if (wanted > sizeof(buf)) wanted = sizeof(buf);
      if (wanted > static_cast<size_t>(available)) wanted = static_cast<size_t>(available);
      int received = client.read(buf, wanted);
      if (received <= 0) break;
      deadline = millis() + 15000;
      if (!validator.update(buf, static_cast<size_t>(received))) {
        Update.abort();
        sendResponse(client, 400, "Bad Request", "text/plain", invalid, sizeof(invalid) - 1, browser_upload);
        return;
      }
      if (Update.write(buf, static_cast<size_t>(received)) != static_cast<size_t>(received)) {
        sendUpdateError(client, 500, "Internal Server Error", browser_upload);
        Update.abort();
        return;
      }
      received_total += static_cast<size_t>(received);
#if OTA_DISPLAY_FEEDBACK
      OtaDisplay::progress(OtaDisplay::Source::Upload, received_total, total);
#endif
    }

    if (!running || received_total != total) {
      Update.abort();
      static const char incomplete[] = "firmware upload incomplete";
      sendResponse(client, 408, "Request Timeout", "text/plain", incomplete, sizeof(incomplete) - 1, browser_upload);
      return;
    }
    if (client.available() > 0 || !validator.finish()) {
      Update.abort();
      sendResponse(client, 400, "Bad Request", "text/plain", invalid, sizeof(invalid) - 1, browser_upload);
      return;
    }
    if (!Update.end()) {
      sendUpdateError(client, 500, "Internal Server Error", browser_upload);
      Update.abort();
      return;
    }

    static const char success[] = "OK - firmware installed; rebooting";
#if OTA_DISPLAY_FEEDBACK
    OtaDisplay::finish(OtaDisplay::Source::Upload);
#endif
    sendResponse(client, 200, "OK", "text/plain", success, sizeof(success) - 1, browser_upload);
    delay(500);
    client.stop();
    esp_restart();
  }

  void handleClient(WiFiClient& client) {
    char line[256];
    const uint32_t deadline = millis() + 5000;
    static const char malformed[] = "Invalid OTA HTTP request.";
    if (!readLine(client, line, sizeof(line), deadline)) {
      sendResponse(client, 400, "Bad Request", "text/plain", malformed, sizeof(malformed) - 1);
      return;
    }
    const auto requestIs = [&](const char* prefix) {
      const size_t length = strlen(prefix);
      return strncmp(line, prefix, length) == 0 &&
          (strcmp(line + length, "HTTP/1.1") == 0 || strcmp(line + length, "HTTP/1.0") == 0);
    };
    const bool get_page = requestIs("GET / ") || requestIs("GET /update ");
    const bool get_log = requestIs("GET /log ");
    const bool get_info = requestIs("GET /ota/info ");
    const bool post_update = requestIs("POST /update ");
    const bool browser_proof = LIGHTWEIGHT_OTA_PORT == 8080 && requestIs("GET /ota/browser ");
    const bool browser_preflight = LIGHTWEIGHT_OTA_PORT == 8080 && requestIs("OPTIONS /ota/browser/update ");
    const bool browser_upload = LIGHTWEIGHT_OTA_PORT == 8080 && requestIs("POST /ota/browser/update ");

    mesh::wifi::OtaRequestHeaders headers;
    char authorization[96] = {};
    bool duplicate_authorization = false, have_authorization = false;
    bool flasher_origin = false, preflight_post = false;
    do {
      if (!readLine(client, line, sizeof(line), deadline) || (line[0] && !headers.add(line))) {
        sendResponse(client, 400, "Bad Request", "text/plain", malformed, sizeof(malformed) - 1);
        return;
      }
      if (strncasecmp(line, "Authorization:", 14) == 0) {
        if (have_authorization) duplicate_authorization = true;
        have_authorization = true;
        const char* value = line + 14;
        while (*value == ' ' || *value == '\t') ++value;
        if (strlen(value) >= sizeof(authorization)) duplicate_authorization = true;
        else memcpy(authorization, value, strlen(value) + 1);
      } else if (strncasecmp(line, "Origin:", 7) == 0) {
        const char* value = line + 7;
        flasher_origin = strcmp(value + strspn(value, " \t"), kFlasherOrigin) == 0;
      } else if (strncasecmp(line, "Access-Control-Request-Method:", 30) == 0) {
        const char* value = line + 30;
        preflight_post = strcmp(value + strspn(value, " \t"), "POST") == 0;
      }
    } while (line[0]);

    if (!running) return;
    if (browser_proof || browser_preflight || browser_upload) {
      if (!flasher_origin || (browser_preflight && !preflight_post)) {
        static const char forbidden[] = "This endpoint is reserved for the Mesh Firmware flasher.";
        sendResponse(client, 403, "Forbidden", "text/plain", forbidden, sizeof(forbidden) - 1);
        return;
      }
      if (browser_preflight) {
        client.printf("HTTP/1.1 204 No Content\r\nConnection: close\r\nCache-Control: no-store\r\n"
                      "Access-Control-Allow-Methods: POST\r\n"
                      "Access-Control-Allow-Headers: Authorization, Content-Type, X-MeshCore-OTA-Session\r\n");
        sendBrowserOrigin(client);
        client.printf("\r\n");
        return;
      }
      if (browser_proof) {
        sendBrowserProof(client);
        return;
      }
    }
    uint32_t generation = 0;
    const auto auth = mesh::esp32::managementPassword::authenticateBasic(
        duplicate_authorization ? "invalid" : authorization, millis(), &generation);
    memset(authorization, 0, sizeof(authorization));
    if (auth != mesh::esp32::managementPassword::AuthResult::Authorized) {
      if (auth == mesh::esp32::managementPassword::AuthResult::Unavailable) {
        static const char unavailable[] = "saved admin password unavailable";
        sendResponse(client, 503, "Service Unavailable", "text/plain", unavailable, sizeof(unavailable) - 1, browser_upload);
      } else if (auth == mesh::esp32::managementPassword::AuthResult::Throttled) {
        static const char throttled[] = "too many failed logins; wait 30 seconds";
        sendResponse(client, 429, "Too Many Requests", "text/plain", throttled, sizeof(throttled) - 1, browser_upload);
      } else if (browser_upload) {
        static const char denied[] = "The node admin password was not accepted.";
        sendResponse(client, 401, "Unauthorized", "text/plain", denied, sizeof(denied) - 1, true);
      } else {
        static const char login_help[] = "Sign in with username admin and this node's admin password.";
        client.printf("HTTP/1.1 401 Unauthorized\r\nWWW-Authenticate: Basic realm=\"MeshCore (username: admin)\", charset=\"UTF-8\"\r\n"
                      "Content-Type: text/plain; charset=utf-8\r\nContent-Length: %u\r\n"
                      "Connection: close\r\nCache-Control: no-store\r\n\r\n%s",
                      static_cast<unsigned>(sizeof(login_help) - 1), login_help);
      }
      return;
    }
    if (get_page) sendPage(client);
    else if (get_log) sendLog(client);
    else if (get_info) sendInfo(client);
    else if (post_update || browser_upload) {
      const int buffered = client.available();
      if (!headers.allowsUpdate(identity, buffered > 0 ? static_cast<size_t>(buffered) : 0)) {
        static const char rejected[] = "OTA session, upload size or content type did not match. Reload the update page.";
        sendResponse(client, 403, "Forbidden", "text/plain", rejected, sizeof(rejected) - 1, browser_upload);
        return;
      }
      receiveUpdate(client, headers.content_length, generation, browser_upload);
    }
    else {
      static const char missing[] = "not found";
      sendResponse(client, 404, "Not Found", "text/plain", missing, sizeof(missing) - 1);
    }
  }

  static void taskEntry(void* arg) {
    LightweightOTAServer* self = static_cast<LightweightOTAServer*>(arg);
    while (self->running) {
      WiFiClient client = self->server.available();
      if (client) {
        client.setTimeout(15000);
        self->handleClient(client);
        client.stop();
      } else {
        delay(10);
      }
    }
    self->task = nullptr;
    vTaskDelete(nullptr);
  }

public:
  bool begin(ESP32Board* owner) {
    if (running) return true;
    if (task != nullptr || !owner || !owner->ota_identity.prepared()) return false;
    identity = owner->ota_identity;
    board = owner;
    server.begin();
    server.setNoDelay(true);
    running = true;
    if (xTaskCreate(taskEntry, "ota-http", 6144, this, 4, &task) != pdPASS) {
      running = false;
      server.stop();
      task = nullptr;
      board = nullptr;
      identity.clear();
      return false;
    }
    return true;
  }

  bool isRunning() const { return running; }

  bool end() {
    running = false;
    server.stop();
    for (unsigned i = 0; task != nullptr && i < 100; i++) delay(10);
    // A slow client can still be returning from a socket write. Keep its
    // board/session alive until the task exits; a retry can finish cleanup.
    if (task != nullptr) return false;
    board = nullptr;
    identity.clear();
    return true;
  }
};

static LightweightOTAServer lightweight_ota_server;

bool ESP32Board::getOTAIdentity(char reply[], size_t capacity) {
  if (!reply || capacity == 0) return false;
  if (ota_server != nullptr && !lightweight_ota_server.isRunning()) {
    snprintf(reply, capacity, "ERR: OTA stopping; retry stop ota first");
    return false;
  }
  const esp_partition_t* active = esp_ota_get_running_partition();
  const esp_partition_t* next = esp_ota_get_next_update_partition(nullptr);
  if (!active || !next || active->address == next->address || !next->size) {
    snprintf(reply, capacity, "ERR: this partition layout requires a USB firmware update");
    return false;
  }
  mesh::ota::SelfFwInfo self;
  esp_image_header_t header{};
  uint8_t mac[6];
  if (!mesh::ota::ota_self_firmware(self) || !self.valid
      || esp_partition_read(active, 0, &header, sizeof(header)) != ESP_OK
      || header.magic != ESP_IMAGE_HEADER_MAGIC || esp_efuse_mac_get_default(mac) != ESP_OK) {
    snprintf(reply, capacity, "ERR: canonical OTA identity unavailable; use USB");
    return false;
  }
  uint8_t nonce[16] = {};
  if (!ota_identity.prepared()) esp_fill_random(nonce, sizeof(nonce));
  if (!ota_identity.prepare(nonce, mac, header.chip_id, next->size, self.hw_id)
      || !ota_identity.writeCli(reply, capacity)) {
    snprintf(reply, capacity, "ERR: OTA identity unavailable; retry after stop ota");
    return false;
  }
  return true;
}

bool ESP32Board::startOTAUpdate(const char* id, char reply[], bool force_ap) {
  (void)id;
  mesh::esp32::managementPassword::Snapshot credential;
  if (!mesh::esp32::managementPassword::snapshot(credential) || !credential.password[0]) {
    strcpy(reply, "ERR: saved admin password required for WiFi OTA");
    return false;
  }
  if (ota_server != nullptr && !lightweight_ota_server.isRunning()) {
    strcpy(reply, "ERR: OTA stopping; retry stop ota first");
    return false;
  }
  // Make identity and slot checks before stopping or starting Wi-Fi services.
  if (!getOTAIdentity(reply, 160)) return false;
  if ((force_ap || !mesh::lan::wired()) && !mesh::wireless::control().allowWiFiForOTA()) {
    strcpy(reply, "ERR: wireless change pending; retry start ota");
    return false;
  }
  struct WiFiOTAAttempt {
    ESP32Board* owner;
    ~WiFiOTAAttempt() {
      if (!owner->ota_server || !lightweight_ota_server.isRunning()) {
        mesh::wifi::setWiFiOtaPower(mesh::wifi::OtaServerPower, false);
        mesh::wireless::control().finishWiFiForOTA();
      }
    }
  } attempt{this};
  if (force_ap || !mesh::lan::wired()) mesh::wifi::setWiFiOtaPower(mesh::wifi::OtaServerPower, true);
  inhibit_sleep = true;

  IPAddress ip;
  const bool use_ap = force_ap || !mesh::lan::available()
      || static_cast<uint32_t>(mesh::lan::address()) == 0;
  if (!use_ap) {
    ip = mesh::lan::address();
  } else {
    if (!mesh::wifi::accessPointCompatibleWithLongRange()) {
      inhibit_sleep = ota_server != nullptr;
      strcpy(reply, "ERR: stop ESP-NOW before starting an OTA AP");
      return false;
    }
    ota_started_radio = ota_started_radio || WiFi.getMode() == WIFI_OFF;
    ota_started_ap = mesh::wifi::startManagementAccessPoint("MeshCore-OTA", ota_started_ap);
    if (!ota_started_ap) {
      inhibit_sleep = ota_server != nullptr;
      if (!inhibit_sleep) {
        mesh::wifi::stopTemporaryAccessPointRadio(ota_started_radio);
        ota_started_radio = false;
      }
      strcpy(reply, "ERR: OTA WiFi failed");
      return false;
    }
    ip = WiFi.softAPIP();
  }
  if ((use_ap || !mesh::lan::wired()) && mesh::wifi::applyStationTxPower() != ESP_OK) {
    MESH_DEBUG_PRINTLN("WiFi OTA: could not set the configured TX limit");
  }

  if (ota_server == nullptr) {
    if (!lightweight_ota_server.begin(this)) {
      if (ota_started_ap) WiFi.softAPdisconnect(true);
      ota_started_ap = false;
      mesh::wifi::stopTemporaryAccessPointRadio(ota_started_radio);
      ota_started_radio = false;
      inhibit_sleep = false;
      strcpy(reply, "ERR: OTA server failed");
      return false;
    }
    ota_server = &lightweight_ota_server;
  }

  if (ota_started_ap) mesh::esp32::managementPassword::watchOtaAccessPoint(
      this, rotateOTAAccessPoint, credential.generation);
  const char* network = !use_ap ? "Use same WiFi/LAN"
      : mesh::esp32::managementPassword::apPasswordEligible(credential.password)
          ? "Join WiFi MeshCore-OTA (admin password)"
          : "Join WiFi MeshCore-OTA (OPEN compatibility)";
  if (LIGHTWEIGHT_OTA_PORT == 80) {
    snprintf(reply, 160, "Started: http://%s/update; %s; Login: admin / node admin password", ip.toString().c_str(), network);
  } else {
    snprintf(reply, 160, "Started: http://%s:%u/update; %s; Login: admin / node admin password", ip.toString().c_str(),
             static_cast<unsigned>(LIGHTWEIGHT_OTA_PORT), network);
  }
  MESH_DEBUG_PRINTLN("startOTAUpdate: %s", reply);
  return true;
}

bool ESP32Board::stopOTAUpdate(char reply[]) {
  if (mesh::esp32::managementPassword::uploadActive()) {
    strcpy(reply, "ERR: OTA upload active; retry stop ota after it finishes");
    return false;
  }
  if (ota_server == nullptr) {
    ota_identity.clear();
    if (ota_started_ap) WiFi.softAPdisconnect(true);
    ota_started_ap = false;
    mesh::wifi::stopTemporaryAccessPointRadio(ota_started_radio);
    ota_started_radio = false;
    inhibit_sleep = false;
    mesh::wifi::setWiFiOtaPower(mesh::wifi::OtaServerPower, false);
    mesh::wireless::control().finishWiFiForOTA();
    strcpy(reply, "OK - OTA not running");
    return true;
  }

  if (!lightweight_ota_server.end()) {
    strcpy(reply, "ERR: OTA stopping; retry stop ota");
    return false;
  }
  ota_server = nullptr;
  ota_identity.clear();
  mesh::esp32::managementPassword::forgetOtaAccessPoint(this);
  if (ota_started_ap) WiFi.softAPdisconnect(true);
  ota_started_ap = false;
  mesh::wifi::stopTemporaryAccessPointRadio(ota_started_radio);
  ota_started_radio = false;
  inhibit_sleep = false;
  mesh::wifi::setWiFiOtaPower(mesh::wifi::OtaServerPower, false);
  mesh::wireless::control().finishWiFiForOTA();
  strcpy(reply, "OK - OTA stopped");
  MESH_DEBUG_PRINTLN("stopOTAUpdate: %s", reply);
  return true;
}

#elif defined(ADMIN_PASSWORD) && !defined(DISABLE_WIFI_OTA)   // Repeater or Room Server only
#include <WiFi.h>
#include "esp32/LanAccess.h"
#include <helpers/esp32/WiFiRadioPolicy.h>
#include <helpers/esp32/WiFiAccessPointPolicy.h>
#include <AsyncTCP.h>
#include <ESPAsyncWebServer.h>
#include "../../arch/esp32/AsyncElegantOTA/src/AsyncElegantOTA.h"
#include <new>

#include <SPIFFS.h>

// Requests retain raw pointers to the AsyncWebServer and its route handlers.
// Keep this one host alive across stops; end() only closes its listener.
static AsyncWebServer* async_ota_host = nullptr;

bool ESP32Board::startOTAUpdate(const char* id, char reply[], bool force_ap) {
  mesh::esp32::managementPassword::Snapshot credential;
  if (!mesh::esp32::managementPassword::snapshot(credential) || !credential.password[0]) {
    strcpy(reply, "ERR: saved admin password required for WiFi OTA");
    return false;
  }
  if ((force_ap || !mesh::lan::wired()) && !mesh::wireless::control().allowWiFiForOTA()) {
    strcpy(reply, "ERR: wireless change pending; retry start ota");
    return false;
  }
  struct WiFiOTAAttempt {
    ESP32Board* owner;
    ~WiFiOTAAttempt() {
      if (!owner->ota_server || owner->ota_server->state() != LISTEN) {
        mesh::wifi::setWiFiOtaPower(mesh::wifi::OtaServerPower, false);
        mesh::wireless::control().finishWiFiForOTA();
      }
    }
  } attempt{this};
  if (force_ap || !mesh::lan::wired()) mesh::wifi::setWiFiOtaPower(mesh::wifi::OtaServerPower, true);
  inhibit_sleep = true;   // prevent sleep during OTA

  // If the device is already on a WiFi network (e.g. an observer joined in STA
  // mode), serve ElegantOTA on the station IP so it's reachable from the LAN
  // without joining a separate AP. Otherwise raise the MeshCore-OTA SoftAP.
  // force_ap ("start ota ap") always raises the SoftAP, so the OTA UI stays
  // reachable even when the joined network applies client isolation and the
  // station IP can't be reached.
  IPAddress ip;
  const bool use_ap = force_ap || !mesh::lan::available()
      || static_cast<uint32_t>(mesh::lan::address()) == 0;
  if (!use_ap) {
    ip = mesh::lan::address();
  } else {
    if (!mesh::wifi::accessPointCompatibleWithLongRange()) {
      inhibit_sleep = ota_server != nullptr;
      strcpy(reply, "ERR: stop ESP-NOW before starting an OTA AP");
      return false;
    }
    ota_started_radio = ota_started_radio || WiFi.getMode() == WIFI_OFF;
    ota_started_ap = mesh::wifi::startManagementAccessPoint("MeshCore-OTA", ota_started_ap);
    if (!ota_started_ap) {
      inhibit_sleep = ota_server != nullptr;
      if (!inhibit_sleep) {
        mesh::wifi::stopTemporaryAccessPointRadio(ota_started_radio);
        ota_started_radio = false;
      }
      strcpy(reply, "ERR: OTA WiFi failed");
      return false;
    }
    ip = WiFi.softAPIP();
  }
  if ((use_ap || !mesh::lan::wired()) && mesh::wifi::applyStationTxPower() != ESP_OK) {
    MESH_DEBUG_PRINTLN("WiFi OTA: could not set the configured TX limit");
  }

  const char* network = !use_ap ? "Use same WiFi/LAN"
      : mesh::esp32::managementPassword::apPasswordEligible(credential.password)
          ? "Join WiFi MeshCore-OTA (admin password)"
          : "Join WiFi MeshCore-OTA (OPEN compatibility)";
  snprintf(reply, 160, "Started: http://%s/update; %s; Login: admin / node admin password", ip.toString().c_str(), network);
  MESH_DEBUG_PRINTLN("startOTAUpdate: %s", reply);

  // Select the requested network even when the HTTP listener already exists.
  // In particular, `start ota ap` must work after an earlier LAN-mode start.
  if (ota_server != nullptr) {
    if (ota_server->state() != LISTEN) ota_server->begin();
    if (ota_server->state() != LISTEN) {
      strcpy(reply, "ERR: OTA server failed; retry start ota");
      return false;
    }
    if (ota_started_ap) mesh::esp32::managementPassword::watchOtaAccessPoint(
        this, rotateOTAAccessPoint, credential.generation);
    return true;
  }

  static char id_buf[60];
  snprintf(id_buf, sizeof(id_buf), "%s (%s)", id, getManufacturerName());
  static char home_buf[90];
  snprintf(home_buf, sizeof(home_buf), "<H2>Hi! I am a MeshCore Repeater. ID: %s</H2>", id);

  if (async_ota_host == nullptr) {
    async_ota_host = new (std::nothrow) AsyncWebServer(80);
    if (async_ota_host == nullptr) {
      if (ota_started_ap) WiFi.softAPdisconnect(true);
      ota_started_ap = false;
      mesh::wifi::stopTemporaryAccessPointRadio(ota_started_radio);
      ota_started_radio = false;
      inhibit_sleep = false;
      strcpy(reply, "ERR: OTA server allocation failed");
      return false;
    }
    async_ota_host->on("/", HTTP_GET, [](AsyncWebServerRequest *request) {
      if (!AsyncElegantOTA.authenticateRequest(request)) return;
      request->send(200, "text/html", home_buf);
    });
    async_ota_host->on("/log", HTTP_GET, [](AsyncWebServerRequest *request) {
      if (!AsyncElegantOTA.authenticateRequest(request)) return;
      request->send(SPIFFS, "/packet_log", "text/plain");
    });
    AsyncElegantOTA.useManagementPassword();
    AsyncElegantOTA.begin(async_ota_host);
  }
  ota_server = async_ota_host;
  AsyncElegantOTA.setID(id_buf);
  AsyncElegantOTA.setEnabled(true);
  ota_server->begin();
  if (ota_server->state() != LISTEN) {
    // begin() returns void even when the port could not be bound.
    AsyncElegantOTA.setEnabled(false);
    ota_server->end();
    ota_server = nullptr;
    if (ota_started_ap) WiFi.softAPdisconnect(true);
    ota_started_ap = false;
    mesh::wifi::stopTemporaryAccessPointRadio(ota_started_radio);
    ota_started_radio = false;
    inhibit_sleep = false;
    strcpy(reply, "ERR: OTA server failed; retry start ota");
    return false;
  }

  if (ota_started_ap) mesh::esp32::managementPassword::watchOtaAccessPoint(
      this, rotateOTAAccessPoint, credential.generation);
  return true;
}

bool ESP32Board::stopOTAUpdate(char reply[]) {
  if (mesh::esp32::managementPassword::uploadActive()) {
    strcpy(reply, "ERR: OTA upload active; retry stop ota after it finishes");
    return false;
  }
  if (ota_server == nullptr) {
    if (ota_started_ap) WiFi.softAPdisconnect(true);
    ota_started_ap = false;
    mesh::wifi::stopTemporaryAccessPointRadio(ota_started_radio);
    ota_started_radio = false;
    inhibit_sleep = false;
    mesh::wifi::setWiFiOtaPower(mesh::wifi::OtaServerPower, false);
    mesh::wireless::control().finishWiFiForOTA();
    strcpy(reply, "OK - OTA not running");
    return true;
  }

  if (!AsyncElegantOTA.setEnabled(false)) {
    strcpy(reply, "ERR: OTA upload active; retry stop ota after it finishes");
    return false;
  }
  ota_server->end();
  ota_server = nullptr;
  mesh::esp32::managementPassword::forgetOtaAccessPoint(this);
  if (ota_started_ap) WiFi.softAPdisconnect(true);
  ota_started_ap = false;
  mesh::wifi::stopTemporaryAccessPointRadio(ota_started_radio);
  ota_started_radio = false;
  inhibit_sleep = false;
  mesh::wifi::setWiFiOtaPower(mesh::wifi::OtaServerPower, false);
  mesh::wireless::control().finishWiFiForOTA();

  strcpy(reply, "OK - OTA stopped");
  MESH_DEBUG_PRINTLN("stopOTAUpdate: %s", reply);

  return true;
}

#else
bool ESP32Board::startOTAUpdate(const char* id, char reply[], bool force_ap) {
  return false; // not supported
}

bool ESP32Board::stopOTAUpdate(char reply[]) {
  return false; // not supported
}
#endif

#if (defined(LIGHTWEIGHT_WIFI_OTA) && (defined(ADMIN_PASSWORD) || defined(COMPANION_RADIO_FULL))) \
    || (defined(ADMIN_PASSWORD) && !defined(DISABLE_WIFI_OTA))
bool ESP32Board::rotateOTAAccessPoint(void* context) {
  auto* owner = static_cast<ESP32Board*>(context);
  if (!owner->ota_server || !owner->ota_started_ap) {
    mesh::esp32::managementPassword::forgetOtaAccessPoint(owner);
    return true;
  }
  if (!mesh::wifi::startManagementAccessPoint("MeshCore-OTA", false)) {
    // A failed rekey must not leave an AP accepting the previous secret.
    WiFi.softAPdisconnect(true);
    owner->ota_started_ap = false;
    char reply[160];
    owner->stopOTAUpdate(reply);
    mesh::esp32::managementPassword::forgetOtaAccessPoint(owner);
  }
  return true;
}
#endif

// ---------------------------------------------------------------------------
// Manifest-driven pull OTA (observer / MQTT-bridge builds only)
//
// The observer already holds a live WiFi station connection (for the MQTT
// bridge) and embeds a root-CA bundle, so it can fetch its own firmware. The
// caller (CommonCLI) stops the MQTT bridge first to free heap/TLS, then calls
// this. We read the web-flasher manifest (config.json), find the `flash-update`
// (app-only) build for our own variant, refuse partition-change releases (OTA
// can't rewrite the partition table), skip if already up to date, then stream
// the .bin straight into the inactive OTA slot.
// ---------------------------------------------------------------------------
#if defined(WITH_MQTT_BRIDGE)
#include <WiFi.h>
#include "esp32/LanAccess.h"
#include <WiFiClientSecure.h>
#include <Update.h>
#include <ArduinoJson.h>
#include <atomic>
#include <helpers/esp32/SntpOperationCoordinator.h>
#include <helpers/esp32/WiFiStationPower.h>
#include <helpers/esp32/TlsClockValidity.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <esp_partition.h>
#include <esp_sntp.h>
#include <strings.h>
#include <time.h>
#include "NetworkLink.h"
#include "OtaChannel.h"

// Embedded CA bundle (produced by board_build.embed_files). Weak so non-bundle
// builds still link; we check for presence at runtime.
extern const uint8_t rootca_crt_bundle_start[] asm("_binary_src_certs_x509_crt_bundle_bin_start") __attribute__((weak));
extern const uint8_t rootca_crt_bundle_end[] asm("_binary_src_certs_x509_crt_bundle_bin_end") __attribute__((weak));

static constexpr uint32_t OTA_NTP_SYNC_WAIT_MS = 15000UL;
static constexpr uint32_t OTA_TLS_PROOF_MAX_AGE_MS = 300000UL;
static std::atomic<bool> ota_tls_fresh_ntp_received{false};
static std::atomic<uint32_t> ota_tls_proof_millis{0};
static std::atomic<uint32_t> ota_tls_proof_generation{0};
static std::atomic<uint32_t> ota_tls_expected_generation{0};
static std::atomic<uint32_t> ota_sntp_operation_generation{0};

static void ota_clearNtpCallback() {
  // OperationLease invokes this before publishing the global coordinator as
  // free, so a stale OTA teardown cannot erase another service's callback.
  ota_sntp_operation_generation.store(0, std::memory_order_release);
  sntp_set_time_sync_notification_cb(nullptr);
}

static void ota_noteNtpTime(struct timeval* value) {
  const uint32_t generation =
      ota_sntp_operation_generation.load(std::memory_order_acquire);
  if (!mesh::sntp_coord::processWideCoordinator().owns(generation)) return;
  if (value != nullptr && mesh::tls_clock::timeIsValid(value->tv_sec)) {
    ota_tls_proof_millis.store(millis(), std::memory_order_release);
    ota_tls_proof_generation.store(generation, std::memory_order_release);
    ota_tls_fresh_ntp_received.store(true, std::memory_order_release);
  }
}

static bool ota_tlsClockProofValid() {
  const bool fresh = ota_tls_fresh_ntp_received.load(std::memory_order_acquire);
  const uint32_t proven_at =
      ota_tls_proof_millis.load(std::memory_order_acquire);
  const uint32_t proof_generation =
      ota_tls_proof_generation.load(std::memory_order_acquire);
  const uint32_t expected_generation =
      ota_tls_expected_generation.load(std::memory_order_acquire);
  return mesh::tls_clock::proofGenerationIsValid(
             fresh, proof_generation, expected_generation)
      && mesh::tls_clock::proofIsValid(
             fresh, mesh::lan::available(), time(nullptr))
      && mesh::tls_clock::proofAgeIsValid(
             fresh, millis(), proven_at, OTA_TLS_PROOF_MAX_AGE_MS);
}

static bool ota_prepareTlsClock(char reply[]) {
  if (!mesh::lan::available()) {
    strcpy(reply, "ERR: network disconnected before NTP");
    return false;
  }

  mesh::sntp_coord::OperationLease sntp_operation(
      mesh::sntp_coord::processWideCoordinator(), ota_clearNtpCallback);
  if (!sntp_operation.tryAcquire()) {
    strcpy(reply, "ERR: NTP busy in another firmware service");
    return false;
  }

  // The MQTT bridge has stopped for an actual update, but other firmware
  // services can still need SNTP. The process-wide lease makes this callback
  // and configTime() sequence exclusive. A plausible retained RTC is
  // intentionally not enough: observe a response during this operation.
  ota_tls_fresh_ntp_received.store(false, std::memory_order_release);
  ota_tls_proof_millis.store(0, std::memory_order_release);
  ota_tls_proof_generation.store(0, std::memory_order_release);
  ota_tls_expected_generation.store(
      sntp_operation.generation(), std::memory_order_release);
  ota_sntp_operation_generation.store(
      sntp_operation.generation(), std::memory_order_release);
  sntp_set_time_sync_notification_cb(ota_noteNtpTime);
  sntp_set_sync_status(SNTP_SYNC_STATUS_RESET);
  mesh::usbLoggingPort().println(
      "OTA: requesting fresh NTP time before HTTPS");
  configTime(0, 0, "time.cloudflare.com", "time.google.com", "pool.ntp.org");

  const uint32_t started = millis();
  while (millis() - started < OTA_NTP_SYNC_WAIT_MS) {
    if (!mesh::lan::available()) {
      strcpy(reply, "ERR: network disconnected during NTP");
      return false;
    }
    const time_t now = time(nullptr);
    if (ota_tlsClockProofValid()) {
      mesh::usbLoggingPort().printf(
          "OTA: fresh NTP time %lld received in %lu ms\n",
          (long long)now, (unsigned long)(millis() - started));
      return true;
    }
    delay(100);
  }

  strcpy(reply, "ERR: fresh NTP time unavailable");
  return false;
}

struct OtaHttpResponse {
  int status;
  size_t content_length;
  bool has_content_length;
};

static bool ota_parseHttpUrl(const char* url, bool require_tls,
                             char* host, size_t host_size,
                             char* path, size_t path_size,
                             uint16_t& port) {
  const char* cursor;
  bool tls;
  if (strncmp(url, "https://", 8) == 0) {
    cursor = url + 8;
    tls = true;
    port = 443;
  } else if (strncmp(url, "http://", 7) == 0) {
    cursor = url + 7;
    tls = false;
    port = 80;
  } else {
    return false;
  }
  if (tls != require_tls) return false;

  const char* slash = strchr(cursor, '/');
  const char* authority_end = slash ? slash : cursor + strlen(cursor);
  const char* colon = nullptr;
  for (const char* p = cursor; p < authority_end; p++) {
    if (*p == ':') colon = p;
  }
  const char* host_end = colon ? colon : authority_end;
  size_t host_len = (size_t)(host_end - cursor);
  if (host_len == 0 || host_len >= host_size) return false;
  memcpy(host, cursor, host_len);
  host[host_len] = 0;

  if (colon) {
    uint32_t parsed_port = 0;
    const char* p = colon + 1;
    if (p == authority_end) return false;
    while (p < authority_end) {
      if (*p < '0' || *p > '9') return false;
      parsed_port = parsed_port * 10U + (uint32_t)(*p++ - '0');
      if (parsed_port > 65535U) return false;
    }
    if (parsed_port == 0) return false;
    port = (uint16_t)parsed_port;
  }

  const char* source_path = slash ? slash : "/";
  size_t path_len = strlen(source_path);
  if (path_len >= path_size) return false;
  memcpy(path, source_path, path_len + 1);
  return true;
}

static bool ota_readHttpLine(Client& client, char* line, size_t line_size) {
  size_t length = 0;
  uint32_t deadline = millis() + 20000;
  while (client.connected() || client.available()) {
    while (client.available()) {
      int c = client.read();
      if (c < 0) break;
      if (c == '\n') {
        if (length && line[length - 1] == '\r') length--;
        line[length] = 0;
        return true;
      }
      if (length + 1 < line_size) line[length++] = (char)c;
    }
    if ((int32_t)(millis() - deadline) >= 0) break;
    delay(1);
  }
  return false;
}

static bool ota_openHttp(Client& client, const char* url, bool require_tls,
                         OtaHttpResponse& response, char reply[]) {
  char host[96];
  char path[224];
  uint16_t port;
  if (!ota_parseHttpUrl(url, require_tls, host, sizeof(host),
                        path, sizeof(path), port)) {
    strcpy(reply, require_tls ? "ERR: invalid HTTPS URL" : "ERR: invalid HTTP URL");
    return false;
  }

  client.setTimeout(20000);
  if (require_tls && !ota_tlsClockProofValid()) {
    strcpy(reply, "ERR: TLS clock proof invalid");
    return false;
  }
  if (!client.connect(host, port)) {
    strcpy(reply, "ERR: HTTP connect failed");
    return false;
  }
  client.printf("GET %s HTTP/1.0\r\nHost: %s\r\nUser-Agent: MeshCore-OTA\r\n"
                "Accept: */*\r\nAccept-Encoding: identity\r\n"
                "Cache-Control: no-cache\r\nConnection: close\r\n\r\n",
                path, host);

  char line[192];
  if (!ota_readHttpLine(client, line, sizeof(line))) {
    strcpy(reply, "ERR: HTTP response timeout");
    client.stop();
    return false;
  }
  char* status_text = strchr(line, ' ');
  if (strncmp(line, "HTTP/", 5) != 0 || status_text == nullptr) {
    strcpy(reply, "ERR: invalid HTTP response");
    client.stop();
    return false;
  }

  response.status = atoi(status_text + 1);
  response.content_length = 0;
  response.has_content_length = false;
  bool chunked = false;
  bool headers_complete = false;
  while (ota_readHttpLine(client, line, sizeof(line))) {
    if (line[0] == 0) {
      headers_complete = true;
      break;
    }
    if (strncasecmp(line, "Content-Length:", 15) == 0) {
      const char* value = line + 15;
      while (*value == ' ') value++;
      char* end = nullptr;
      unsigned long parsed = strtoul(value, &end, 10);
      while (end != nullptr && *end == ' ') end++;
      if (value == end || end == nullptr || *end != 0) {
        strcpy(reply, "ERR: invalid HTTP length");
        client.stop();
        return false;
      }
      response.content_length = (size_t)parsed;
      response.has_content_length = true;
    } else if (strncasecmp(line, "Transfer-Encoding:", 18) == 0) {
      const char* value = line + 18;
      while (*value == ' ') value++;
      chunked = strncasecmp(value, "chunked", 7) == 0;
    }
  }
  if (!headers_complete) {
    strcpy(reply, "ERR: incomplete HTTP headers");
    client.stop();
    return false;
  }
  if (chunked) {
    strcpy(reply, "ERR: chunked HTTP unsupported");
    client.stop();
    return false;
  }
  return true;
}

static bool ota_fetchManifest(Client& client, const char* url, bool require_tls,
                              JsonDocument& doc, char reply[]) {
  OtaHttpResponse response;
  if (!ota_openHttp(client, url, require_tls, response, reply)) return false;
  if (response.status != 200) {
    snprintf(reply, 160, "ERR: manifest HTTP %d", response.status);
    client.stop();
    return false;
  }
  if (response.has_content_length && response.content_length > 2048) {
    strcpy(reply, "ERR: manifest too large");
    client.stop();
    return false;
  }

  DeserializationError err = deserializeJson(doc, client);
  client.stop();
  if (err) {
    snprintf(reply, 160, "ERR: manifest parse (%s)", err.c_str());
    return false;
  }
  return true;
}

static bool ota_streamFirmware(Client& client, size_t content_length, char reply[]) {
  if (content_length == 0) {
    strcpy(reply, "ERR: empty firmware image");
    return false;
  }
  if (!Update.begin(content_length, U_FLASH)) {
    snprintf(reply, 160, "ERR: OTA begin: %s", Update.errorString());
    return false;
  }

  uint8_t buffer[2048];
  OtaCompatScanner compat;
  size_t received_total = 0;
  int progress_decile = -1;
  uint32_t deadline = millis() + 20000;
  while (received_total < content_length) {
    int available = client.available();
    if (available <= 0) {
      if (!client.connected()) {
        strcpy(reply, "ERR: firmware download incomplete");
        Update.abort();
        return false;
      }
      if ((int32_t)(millis() - deadline) >= 0) {
        strcpy(reply, "ERR: firmware download timeout");
        Update.abort();
        return false;
      }
      delay(1);
      continue;
    }

    size_t wanted = content_length - received_total;
    if (wanted > sizeof(buffer)) wanted = sizeof(buffer);
    if (wanted > (size_t)available) wanted = (size_t)available;
    int received = client.read(buffer, wanted);
    if (received <= 0) {
      if (!client.connected()) {
        strcpy(reply, "ERR: firmware download incomplete");
        Update.abort();
        return false;
      }
      if ((int32_t)(millis() - deadline) >= 0) {
        strcpy(reply, "ERR: firmware download timeout");
        Update.abort();
        return false;
      }
      delay(1);
      continue;
    }
    deadline = millis() + 20000;
    compat.consume(buffer, (size_t)received);
    if (Update.write(buffer, (size_t)received) != (size_t)received) {
      snprintf(reply, 160, "ERR: OTA write: %s", Update.errorString());
      Update.abort();
      return false;
    }
    received_total += (size_t)received;
#if OTA_DISPLAY_FEEDBACK
    OtaDisplay::progress(OtaDisplay::Source::Manifest, received_total, content_length);
#endif
    int decile = (int)((received_total * 10U) / content_length);
    if (decile != progress_decile) {
      progress_decile = decile;
      mesh::usbLoggingPort().printf("OTA: %d%%\n", decile * 10);
    }
  }

  {
    OtaCompat own = {0, 0}, target = {0, 0};
    const char* volatile own_tag = ota_compat_tag;  // retain the tag in the linked image
    const bool own_valid = ota_compat_parse(own_tag + sizeof(OTA_COMPAT_TAG) - 1, &own);
    const bool tagged = compat.finish(&target);
    if (!own_valid || !tagged || !ota_compat_ok(own, target)) {
      // Update.end() validates the image and selects its boot slot. Refuse before
      // that commit, so even a reset or power loss cannot boot an unsafe target.
      Update.abort();
      if (!own_valid || !tagged) {
        strcpy(reply, "ERR: OTA refused: invalid or missing compatibility tag; cable flash");
      } else {
        snprintf(reply, 160, "ERR: OTA refused: target compat %d/%x cannot preserve node %d/%x; cable flash",
                 target.gen, (unsigned)target.caps, own.gen, (unsigned)own.caps);
      }
      return false;
    }
  }

  if (!Update.end()) {
    snprintf(reply, 160, "ERR: OTA finish: %s", Update.errorString());
    return false;
  }
  return true;
}

// Extract the trailing build hash. For a filename we first drop a ".bin"
// suffix, then take the token after the last '-'. Works for both the manifest
// asset name ("...-v1.16.0-8b084d5.bin" -> "8b084d5") and the embedded
// FIRMWARE_VERSION ("v1.16.0-observer-8b084d5" -> "8b084d5").
static void ota_extractHash(const char* s, char* out, size_t out_sz) {
  if (!s) { if (out_sz) out[0] = 0; return; }
  size_t len = strlen(s);
  if (len > 4 && strcmp(s + len - 4, ".bin") == 0) len -= 4;
  size_t i = len;
  while (i > 0 && s[i - 1] != '-') i--;
  size_t n = len - i;
  if (n >= out_sz) n = out_sz - 1;
  memcpy(out, s + i, n);
  out[n] = 0;
}

// Split a version token "vMAJOR.MINOR.PATCH[.BUILD]" into its base
// ("vMAJOR.MINOR.PATCH") and build number (BUILD, or -1 if there's no 4th
// component). The base has exactly two dots; a third dot introduces the build.
static void ota_parseVersion(const char* ver, char* base_out, size_t base_sz, int* build_out) {
  *build_out = -1;
  if (base_sz) base_out[0] = 0;
  if (!ver) return;
  int dots = 0, third_dot = -1;
  for (int j = 0; ver[j]; j++) {
    if (ver[j] == '.' && ++dots == 3) { third_dot = j; break; }
  }
  if (third_dot >= 0) {
    size_t n = (size_t)third_dot;
    if (n >= base_sz) n = base_sz - 1;
    memcpy(base_out, ver, n);
    base_out[n] = 0;
    *build_out = atoi(ver + third_dot + 1);
  } else {
    strncpy(base_out, ver, base_sz - 1);
    base_out[base_sz - 1] = 0;
  }
}

// Canonical signature of the FLASHED partition table - MUST match
// scripts/partition_signature.py: each entry "type:subtype:offset:size" in
// lowercase hex, sorted by offset, joined by ','. Lets `ota update` compare the
// target build's partition layout (carried in the manifest as partSig) against
// what's actually on this device, instead of a blanket per-variant flag.
static void ota_partitionSignature(char* out, size_t out_sz) {
  struct PE { uint8_t type, subtype; uint32_t off, size; } e[24];
  int n = 0;
  esp_partition_iterator_t it =
      esp_partition_find(ESP_PARTITION_TYPE_ANY, ESP_PARTITION_SUBTYPE_ANY, nullptr);
  while (it != nullptr && n < (int)(sizeof(e) / sizeof(e[0]))) {
    const esp_partition_t* p = esp_partition_get(it);
    e[n].type = (uint8_t)p->type;
    e[n].subtype = (uint8_t)p->subtype;
    e[n].off = p->address;
    e[n].size = p->size;
    n++;
    it = esp_partition_next(it);
  }
  esp_partition_iterator_release(it);  // safe on NULL (loop exhausted)
  // insertion sort by offset (matches the script's sort key)
  for (int i = 1; i < n; i++) {
    PE k = e[i];
    int j = i - 1;
    while (j >= 0 && e[j].off > k.off) { e[j + 1] = e[j]; j--; }
    e[j + 1] = k;
  }
  size_t pos = 0;
  if (out_sz) out[0] = 0;
  for (int i = 0; i < n && pos + 1 < out_sz; i++) {
    pos += snprintf(out + pos, out_sz - pos, "%s%x:%x:%x:%x",
                    i ? "," : "", e[i].type, e[i].subtype, (unsigned)e[i].off, (unsigned)e[i].size);
  }
}

// Parameters handed to the worker task; lives on otaFromManifest()'s stack,
// which stays valid because that function blocks until the worker signals done.
struct OtaTaskArgs {
  ESP32Board* self;
  const char* manifest_base;
  const char* current_ver;
  bool dry_run;
  char* reply;
  volatile bool result;
  volatile bool done;
};

static void ota_task_entry(void* param) {
  OtaTaskArgs* a = static_cast<OtaTaskArgs*>(param);
  a->result = a->self->otaFromManifestImpl(a->manifest_base, a->current_ver, a->dry_run, a->reply);
  a->done = true;        // on a successful `ota update` we reboot before reaching here
  vTaskDelete(nullptr);
}

bool ESP32Board::otaFromManifest(const char* manifest_base, const char* current_ver, bool dry_run, char reply[]) {
  // The TLS handshake (cert-bundle verify), JSON parse, and flash stream use far more
  // stack than the ~8 KB loop task offers - especially when reached via the deep
  // mesh-receive call chain (it overflows the loopTask canary). Run the work in a
  // dedicated 24 KB-stack task and block here until it finishes. The big stack is
  // freed when the task exits; on a successful update the chip reboots inside it.
  struct NetworkSwitchGuard {
    NetworkLink& link;
    NetworkSwitchGuard() : link(activeNetworkLink()) { link.lockSwitching(); }
    ~NetworkSwitchGuard() { link.unlockSwitching(); }
  } network_guard;
  OtaTaskArgs args = { this, manifest_base, current_ver, dry_run, reply, false, false };
  TaskHandle_t handle = nullptr;
  BaseType_t ok = xTaskCreatePinnedToCore(ota_task_entry, "ota", 24576, &args, 5, &handle, 1);
  if (ok != pdPASS) {
    strcpy(reply, "ERR: OTA task spawn failed");
    return false;
  }
  while (!args.done) {
#if OTA_DISPLAY_FEEDBACK
    if (!dry_run) OtaDisplay::pump();
#endif
    delay(50);  // Arduino delay() yields to other tasks
  }
  return args.result;
}

bool ESP32Board::otaFromManifestImpl(const char* manifest_base, const char* current_ver, bool dry_run, char reply[]) {
#if !defined(OTA_MANIFEST_BASE) || !defined(OTA_VARIANT)
  strcpy(reply, "ERR: OTA not configured (build via build.sh)");
  return false;
#else
  if (manifest_base == nullptr || *manifest_base == 0) {
    strcpy(reply, "ERR: OTA manifest base missing");
    return false;
  }
  if (!mesh::lan::available()) {
    strcpy(reply, "ERR: network not connected");
    return false;
  }

  struct DownloadPower {
    bool active;
    ~DownloadPower() {
      if (active) mesh::wifi::setWiFiOtaPower(mesh::wifi::OtaDownloadPower, false);
    }
  } download_power{!dry_run && !mesh::lan::wired()};
  if (download_power.active) {
    mesh::wifi::setWiFiOtaPower(mesh::wifi::OtaDownloadPower, true);
    if (mesh::wifi::applyStationTxPower() != ESP_OK) {
      strcpy(reply, "ERR: WiFi OTA TX power could not be applied");
      return false;
    }
  }

  size_t bundle_len = 0;
  if (rootca_crt_bundle_start != nullptr && rootca_crt_bundle_end != nullptr &&
      rootca_crt_bundle_end > rootca_crt_bundle_start) {
    bundle_len = (size_t)(rootca_crt_bundle_end - rootca_crt_bundle_start);
  }
  if (!dry_run && bundle_len == 0) {
    strcpy(reply, "ERR: no embedded cert bundle");
    return false;
  }
  if (!dry_run && !ota_prepareTlsClock(reply)) {
    return false;
  }

  // --- Fetch this variant's slim manifest ----------------------------------
  // <OTA_MANIFEST_BASE>/<OTA_VARIANT>.json - a ~180 byte per-variant file, not the
  // full config.json.
  char murl[200];
  JsonDocument doc;

  if (dry_run) {
    // `ota check`: fetch over PLAIN HTTP. With no TLS handshake the fetch costs
    // negligible heap, so the check runs with the MQTT bridge UP even on no-PSRAM
    // - where the cert-bundle TLS verify would otherwise exhaust internal heap
    // alongside the two live MQTT TLS sessions (free heap collapses to a few KB
    // and the handshake + the bridge both fail). This only reads version info; the
    // firmware download below (ota update) is always TLS-verified. Requires the
    // manifest host to serve /v over HTTP (no forced HTTPS redirect).
    int url_len;
    if (strncmp(manifest_base, "https://", 8) == 0) {
      url_len = snprintf(murl, sizeof(murl), "http://%s/%s.json", manifest_base + 8, OTA_VARIANT);
    } else {
      url_len = snprintf(murl, sizeof(murl), "%s/%s.json", manifest_base, OTA_VARIANT);
    }
    if (url_len < 0 || (size_t)url_len >= sizeof(murl)) {
      strcpy(reply, "ERR: manifest URL too long");
      return false;
    }
    WiFiClient mclient;
    if (!ota_fetchManifest(mclient, murl, false, doc, reply)) {
      return false;
    }
  } else {
    // `ota update`: HTTPS. The bridge is torn down for an update so heap is free,
    // and integrity matters because we're about to flash.
    WiFiClientSecure mclient;
#if ESP_ARDUINO_VERSION_MAJOR >= 3
    mclient.setCACertBundle(rootca_crt_bundle_start, bundle_len);
#else
    mclient.setCACertBundle(rootca_crt_bundle_start);
#endif
    const int url_len = snprintf(murl, sizeof(murl), "%s/%s.json", manifest_base, OTA_VARIANT);
    if (url_len < 0 || (size_t)url_len >= sizeof(murl)) {
      strcpy(reply, "ERR: manifest URL too long");
      return false;
    }
    mesh::usbLoggingPort().printf("OTA: downloading manifest %s\n", murl);
    if (!ota_fetchManifest(mclient, murl, true, doc, reply)) {
      return false;
    }
  }

  // Copy fields out before the document is reused/cleared.
  char file_url[200] = {0}, avail_version[40] = {0}, avail_base[40] = {0}, avail_hash[24] = {0};
  const char* manifest_file = doc["file"] | "";
  if (strlen(manifest_file) >= sizeof(file_url)) {
    strcpy(reply, "ERR: firmware URL too long");
    return false;
  }
  strncpy(file_url, manifest_file, sizeof(file_url) - 1);
  strncpy(avail_version, doc["version"] | "", sizeof(avail_version) - 1);
  strncpy(avail_base, doc["baseVersion"] | "", sizeof(avail_base) - 1);
  strncpy(avail_hash, doc["hash"] | "", sizeof(avail_hash) - 1);
  int avail_build = doc["build"] | -1;
  bool legacy_partition_change = doc["partitionChange"] | false;
  char manifest_partsig[256] = {0};
  strncpy(manifest_partsig, doc["partSig"] | "", sizeof(manifest_partsig) - 1);
  doc.clear();

  if (!file_url[0]) {
    strcpy(reply, "ERR: manifest missing file");
    return false;
  }

  // Partition compatibility: prefer the precise per-build signature - compare the
  // target build's partition layout (manifest partSig) to what's actually flashed
  // on THIS device. Refuse only on a real mismatch (OTA can't rewrite the table).
  // Fall back to the legacy bool for manifests that predate partSig.
  bool partition_change;
  if (manifest_partsig[0]) {
    char dev_partsig[256];
    ota_partitionSignature(dev_partsig, sizeof(dev_partsig));
    partition_change = (strcmp(dev_partsig, manifest_partsig) != 0);
  } else {
    partition_change = legacy_partition_change;
  }

  // --- Determine current-vs-available --------------------------------------
  // Our running version token (e.g. "v1.16.0.5"), i.e. current_ver up to the
  // first '-' (which precedes "-observer-<hash>").
  char own_version[40] = {0};
  for (size_t i = 0; current_ver && current_ver[i] && current_ver[i] != '-' && i < sizeof(own_version) - 1; i++) {
    own_version[i] = current_ver[i];
  }
  char own_base[40];
  int own_build;
  ota_parseVersion(own_version, own_base, sizeof(own_base), &own_build);

  // Fallback identity by commit hash (handles pre-build-number / local images that
  // carry no 4th version component). Shared-prefix compare absorbs the 7- vs 8-char
  // git abbreviation difference.
  char cur_hash[24];
  ota_extractHash(current_ver, cur_hash, sizeof(cur_hash));
  size_t lh = strlen(avail_hash), lc = strlen(cur_hash);
  size_t m = (lh < lc) ? lh : lc;
  bool hash_equal = (m >= 7 && strncmp(avail_hash, cur_hash, m) == 0);

  bool same_base = (own_base[0] && avail_base[0] && strcmp(own_base, avail_base) == 0);
  bool have_builds = (own_build >= 0 && avail_build >= 0);
  bool diff_base = (own_base[0] && avail_base[0] && !same_base);
  // Another channel's image always differs (its native base does), even from the same
  // commit; build counters are per channel, so build numbers only compare natively.
  bool cross_channel = (strcmp(manifest_base, OTA_MANIFEST_BASE) != 0);

  int behind = 0;
  bool up_to_date;
  if (cross_channel) {
    up_to_date = false;
  } else if (same_base && have_builds) {
    behind = avail_build - own_build;
    up_to_date = (behind <= 0);
  } else if (diff_base) {
    up_to_date = false;  // different base version is always an update
  } else {
    up_to_date = hash_equal;  // unknown build numbers -> fall back to hash
  }

  // Display strings carry the short commit hash in the same form as the asset
  // filename, e.g. "v1.16.0.2 (5acfdd7)" (or just the hash if there's no version).
  char avail_disp[72], own_disp[72];
  if (avail_version[0]) snprintf(avail_disp, sizeof(avail_disp), "%s (%s)", avail_version, avail_hash);
  else                  snprintf(avail_disp, sizeof(avail_disp), "%s", avail_hash);
  if (own_version[0])   snprintf(own_disp, sizeof(own_disp), "%s (%s)", own_version, cur_hash);
  else                  snprintf(own_disp, sizeof(own_disp), "%s", cur_hash);
  const char* pc_note = partition_change ? " [partition change: cable flash]" : "";

  // --- Report (dry run / `ota check`) --------------------------------------
  // Returns true iff an OTA-applicable update is available (not up-to-date and not
  // a partition-change build). `ota check` ignores the return and just shows the
  // reply; `ota update` uses it to decide whether to actually schedule the flash.
  if (dry_run) {
    if (up_to_date) {
      snprintf(reply, 160, "up to date: %s", avail_disp);
    } else if (cross_channel) {
      snprintf(reply, 160, "update available: %s -> %s (channel switch)%s", own_disp, avail_disp, pc_note);
    } else if (same_base && have_builds) {
      snprintf(reply, 160, "update available: %s -> %s (%d behind)%s", own_disp, avail_disp, behind, pc_note);
    } else if (diff_base) {
      snprintf(reply, 160, "update available: %s -> %s (new base)%s", own_disp, avail_disp, pc_note);
    } else {
      snprintf(reply, 160, "update available: %s -> %s%s", own_disp, avail_disp, pc_note);
    }
    return (!up_to_date && !partition_change);
  }

  // --- Gates (real `ota update`) -------------------------------------------
  if (partition_change) {
    snprintf(reply, 160, "ERR: %s needs cable flash (partition change)", avail_disp);
    return false;
  }
  if (up_to_date) {
    snprintf(reply, 160, "OK: already up to date: %s", avail_disp);
    return false;
  }

  // --- Stream the .bin (the manifest's full URL) into the inactive OTA slot -
  mesh::usbLoggingPort().printf(
      "OTA: update %s -> %s\n", own_disp, avail_disp);
  mesh::usbLoggingPort().printf("OTA: downloading %s\n", file_url);
  inhibit_sleep = true;  // keep awake through the flash

  WiFiClientSecure uclient;
#if ESP_ARDUINO_VERSION_MAJOR >= 3
  uclient.setCACertBundle(rootca_crt_bundle_start, bundle_len);
#else
  uclient.setCACertBundle(rootca_crt_bundle_start);
#endif

  OtaHttpResponse response;
  if (!ota_openHttp(uclient, file_url, true, response, reply)) {
    inhibit_sleep = false;
    mesh::usbLoggingPort().printf("OTA: FAILED - %s\n", reply);
    return false;
  }
  if (response.status != 200) {
    inhibit_sleep = false;
    snprintf(reply, 160, "ERR: firmware HTTP %d", response.status);
    uclient.stop();
    mesh::usbLoggingPort().printf("OTA: FAILED - %s\n", reply);
    return false;
  }
  if (!response.has_content_length) {
    inhibit_sleep = false;
    strcpy(reply, "ERR: firmware size missing");
    uclient.stop();
    mesh::usbLoggingPort().printf("OTA: FAILED - %s\n", reply);
    return false;
  }
  if (!ota_streamFirmware(uclient, response.content_length, reply)) {
    inhibit_sleep = false;
    uclient.stop();
    mesh::usbLoggingPort().printf("OTA: FAILED - %s\n", reply);
    return false;
  }

  uclient.stop();
  mesh::usbLoggingPort().println("OTA: write complete, rebooting...");
#if OTA_DISPLAY_FEEDBACK
  OtaDisplay::finish(OtaDisplay::Source::Manifest);
  const uint32_t started = millis();
  while (!OtaDisplay::restartReady(OtaDisplay::Source::Manifest, started)) delay(20);
#endif
  delay(250);
  esp_restart();
  return true;  // unreachable
#endif  // OTA_MANIFEST_BASE && OTA_VARIANT
}
#else
bool ESP32Board::otaFromManifest(const char* manifest_base, const char* current_ver, bool dry_run, char reply[]) {
  strcpy(reply, "ERR: not supported");
  return false;
}
#endif  // WITH_MQTT_BRIDGE

void ESP32Board::shutdownPeripherals() {
#if MESH_CUSTOM_PERIPHERALS
#ifdef PIN_USER_BTN
  const bool rotary_user_button = mesh::ui::rotaryOwnsButtonPin(PIN_USER_BTN);
#endif
  mesh::ui::setRotaryUiSupported(false);
#ifdef PIN_USER_BTN
  // Stop custom wake IRQs without leaving the original button floating.
  if (rotary_user_button) {
#if defined(USER_BTN_PRESSED) && USER_BTN_PRESSED == HIGH
    pinMode(PIN_USER_BTN, INPUT_PULLDOWN);
#else
    pinMode(PIN_USER_BTN, INPUT_PULLUP);
#endif
  }
#endif
  mesh::peripherals::shutdown();
  mesh::expander::shutdown();
#endif
  // Power off the display if any
#ifdef DISPLAY_CLASS
  display.turnOff();
#endif

  // Power off LoRa
  radio_driver.powerOff();

  #if defined(STATION_G3_ESP32)
  mesh::esp32::holdOutputForDeepSleep(
      (gpio_num_t)station_g3::activePins().nss, HIGH);
  #elif defined(P_LORA_NSS)
  // Keep LoRa deselected even when NSS is not an RTC pad (classic GPIO18,
  // Station G3 slot2 GPIO43). Configure OUTPUT even after partial radio init.
  mesh::esp32::holdOutputForDeepSleep((gpio_num_t)P_LORA_NSS, HIGH);
  #endif

  // Power off GPS if any
  if (sensors.getLocationProvider() != NULL) {
    sensors.getLocationProvider()->stop();
  }
  // A stopped receiver may already have lost its rail. Avoid latching an
  // idle-high UART output into it when digital deep-sleep auto-hold is armed.
  sensors.shutdownGpsTransportForDeepSleep();

  // Native USB must not wait for a host which has stopped reading.
  // Keep the original flush behavior for UART targets.
#if MESH_ESP32_USB_CONSOLE_COOPERATIVE
  mesh::serviceUsbTerminalPort();
#else
  Serial.flush();
#endif
  delay(100);
}

void ESP32Board::powerOff() {
  enterDeepSleep(0); // Do not wakeup
}

#if MESH_ENABLE_EMERGENCY_POWER
bool ESP32Board::emergencySleepMilliseconds(uint32_t millisecs) {
  if (millisecs == 0 || isRadioTestActive() || xPortInIsrContext()
      || xTaskGetSchedulerState() != taskSCHEDULER_RUNNING) return false;
  // Native USB loses its connection in light sleep, even without an open CDC
  // reader. Retain the ordinary physical-host/loss-grace policy here too.
  // RF remains suspended, but an attached host gets frequent command service.
  const bool usb_held = isUsbSleepHeld();
  if (!usb_held && !mesh::esp32::manualLightSleepReady()) return false;
  if (millisecs > 10000UL) millisecs = 10000UL;
  if (usb_held && millisecs > 100UL) millisecs = 100UL;
  const esp_err_t watchdog_status = esp_task_wdt_status(nullptr);
  const bool watched = watchdog_status == ESP_OK;
  if (!watched && watchdog_status != ESP_ERR_NOT_FOUND
      && watchdog_status != ESP_ERR_INVALID_STATE) return false;
#if defined(CONFIG_ESP_TASK_WDT_TIMEOUT_S) && CONFIG_ESP_TASK_WDT_TIMEOUT_S > 0
  if (watched && millisecs > uint32_t(CONFIG_ESP_TASK_WDT_TIMEOUT_S) * 500UL)
    millisecs = uint32_t(CONFIG_ESP_TASK_WDT_TIMEOUT_S) * 500UL;
#endif
  const TickType_t usb_ticks = usb_held ? pdMS_TO_TICKS(millisecs) : 0;
  if (usb_held && usb_ticks == 0) return false;
  TickType_t usb_service_ticks = 0;
#if MESH_ESP32_USB_CONSOLE_COOPERATIVE
  if (!usb_held) {
    // SOF/connection state is sampled by RTOS hooks. Reserve awake service
    // time after a timer wake so a newly attached host can become visible
    // before the next sleep attempt. Keep the whole wait within this budget.
    const uint32_t service_ms = millisecs > 100UL ? 100UL : millisecs;
    usb_service_ticks = pdMS_TO_TICKS(service_ms);
    if (usb_service_ticks == 0) return false;
    millisecs -= service_ms;
  }
#endif
  if (watched && esp_task_wdt_reset() != ESP_OK) return false;
  if (usb_held || millisecs == 0) {
    // This also remains safe during asynchronous wireless teardown. Do not
    // arm or clear wake sources while yielding with the USB peripheral live.
    vTaskDelay(usb_held ? usb_ticks : usb_service_ticks);
    return !watched || esp_task_wdt_reset() == ESP_OK;
  }
  if (esp_sleep_enable_timer_wakeup(uint64_t(millisecs) * 1000ULL) != ESP_OK)
    return false;
  // Add no radio/GPIO wake. Existing button sources remain untouched. The
  // normal sleep path installs its own next timer; never leave ours armed.
  const esp_err_t slept = esp_light_sleep_start();
  const esp_err_t cleared = esp_sleep_disable_wakeup_source(ESP_SLEEP_WAKEUP_TIMER);
  if (slept == ESP_OK && cleared == ESP_OK && usb_service_ticks != 0)
    vTaskDelay(usb_service_ticks);
  const bool watchdog_ok = !watched || esp_task_wdt_reset() == ESP_OK;
  return slept == ESP_OK && cleared == ESP_OK && watchdog_ok;
}
#endif

void ESP32Board::enterDeepSleep(uint32_t secs) {
  shutdownPeripherals();

  // Clear stale wakeup sources to avoid ghost wakeup
  // This is required when Power Management and automatic lightsleep are enabled
  esp_sleep_disable_wakeup_source(ESP_SLEEP_WAKEUP_ALL);

  if (secs > 0) {
    esp_sleep_enable_timer_wakeup(secs * 1000000ULL);
  } else {
    mesh::esp32::voltage::armRecovery();
  }

  // Finally set ESP32 into deepsleep
  mesh::esp32::commitTerminalDeepSleepHolds();
  esp_deep_sleep_start(); // CPU halts here and never returns!
}
#endif
