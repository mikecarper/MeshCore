#include "WebConfigServer.h"
#include "../NetworkLink.h"
#include <helpers/WirelessControl.h>

#ifdef WITH_WEBCONFIG
#include "CpuClockPolicy.h"

static_assert(sizeof(WEBCONFIG_AP_PREFIX) <= 28,
              "WEBCONFIG_AP_PREFIX must be at most 27 bytes");

#include <WiFi.h>
#include "LanAccess.h"
#include <AsyncTCP.h>
#include <ESPAsyncWebServer.h>
#include <DNSServer.h>
#include <ArduinoJson.h>
#include <helpers/ui/DisplayPowerSettings.h>
#include <helpers/ui/DisplayBuildFlags.h>
#include <helpers/ui/DisplayNightMode.h>
#include <helpers/RegulatorSettings.h>
#include <Preferences.h>
#include <esp_wifi.h>
#include <esp_netif.h>
#include <esp_arduino_version.h>
#include <esp_system.h>
#include <esp_heap_caps.h>

#if defined(ESP32_PLATFORM) && defined(ENABLE_OTA) && \
    (defined(WIFI_OTA_SEEDER) || defined(WIFI_SSID) || defined(ENABLE_WIFI_INTERFACE))
  #include <helpers/esp32/WiFiOtaSeeder.h>
#endif

#ifdef WITH_MQTT_BRIDGE
  #include <helpers/MQTTPrefs.h>
  #include <helpers/MQTTPresets.h>
  #include <helpers/MQTTPacketFilter.h>
  #include <helpers/bridges/MQTTBridge.h>
#endif

#include "WebConfigHtml.h"
#include <Utils.h>
#include <helpers/HttpContentEncoding.h>
#include "WebTerminalStream.h"
#include <helpers/CLICommandUtils.h>
#include <new>
#include <algorithm>
#include <iterator>
#include "helpers/CLICommandUtils.h"
#include "helpers/UsbLogging.h"
#include "helpers/WebConfigKeys.h"
#include "helpers/WiFiPowerSave.h"
#include "helpers/esp32/WiFiRadioPolicy.h"
#include "helpers/esp32/WiFiAccessPointPolicy.h"
#include "helpers/esp32/WiFiStationPolicy.h"
#include "helpers/esp32/WiFiStationPower.h"
#include "helpers/esp32/ManagementPassword.h"

// ESPAsyncWebServer closes every ordinary response, so splitting the UI into
// many HTTP requests exhausts a lossy link's TCP/WiFi resources. Its ordinary
// PROGMEM response also fills the whole TCP send window at once. Keep one
// response open and queue only 512 body bytes after the preceding bytes have
// actually been acknowledged.
class WebConfigPacedProgmemResponse final : public AsyncWebServerResponse {
  static constexpr size_t kBodyChunk = 512;

  const uint8_t* _content;
  String _assembled_headers;
  size_t _written_headers = 0;
  size_t _in_flight = 0;
  size_t _space_before_batch = 0;

  size_t queueNext(AsyncWebServerRequest* request) {
    AsyncClient* client = request ? request->client() : nullptr;
    if (!client) {
      _state = RESPONSE_FAILED;
      return 0;
    }

    // This response has exactly one writer and never queues another batch
    // until the current one is acknowledged. Remembering the send-buffer space
    // here lets _ack() recover if AsyncTCP cannot allocate its SENT event: lwIP
    // has already restored tcp_sndbuf by then, but that event is not replayed.
    const size_t space_before_batch = client->space();
    size_t queued = 0;
    if (_state == RESPONSE_HEADERS) {
      const size_t added = client->add(
          _assembled_headers.c_str() + _written_headers,
          _assembled_headers.length() - _written_headers);
      _written_headers += added;
      _writtenLength += added;
      queued += added;
      if (_written_headers < _assembled_headers.length()) {
        if (queued && client->send()) {
          _in_flight += queued;
          _space_before_batch = space_before_batch;
        } else if (queued) {
          _state = RESPONSE_FAILED;
          client->close();
        }
        return queued;
      }
      _assembled_headers = String();
      _state = RESPONSE_CONTENT;
    }

    if (_state == RESPONSE_CONTENT && _sentLength < _contentLength) {
      size_t amount = _contentLength - _sentLength;
      if (amount > kBodyChunk) amount = kBodyChunk;
      const size_t room = client->space();
      if (amount > room) amount = room;
      if (amount) {
        const size_t added = client->add(
            reinterpret_cast<const char*>(_content + _sentLength), amount);
        _sentLength += added;
        _writtenLength += added;
        queued += added;
      }
      if (_sentLength == _contentLength) _state = RESPONSE_WAIT_ACK;
    }

    if (queued) {
      if (client->send()) {
        _in_flight += queued;
        _space_before_batch = space_before_batch;
      } else {
        _state = RESPONSE_FAILED;
        client->close();
      }
    }
    return queued;
  }

public:
  WebConfigPacedProgmemResponse(const char* content_type,
                               const uint8_t* content, size_t length)
      : _content(content) {
    _code = 200;
    _contentType = content_type;
    _contentLength = length;
  }

  bool _sourceValid() const override {
    return _content != nullptr && _contentLength != 0;
  }

  void _respond(AsyncWebServerRequest* request) override {
    addHeader("Connection", "close", false);
    _assembleHead(_assembled_headers, request->version());
    _state = RESPONSE_HEADERS;
    queueNext(request);
  }

  size_t _ack(AsyncWebServerRequest* request, size_t len,
              uint32_t time) override {
    (void)time;
    AsyncClient* client = request ? request->client() : nullptr;
    if (len == 0 && _in_flight != 0 && client
        && client->space() >= _space_before_batch) {
      // AsyncTCP reports polls as zero-length ACKs. A restored send buffer is
      // unambiguous here because this response has only one batch in flight.
      // Account for an ACK whose AsyncTCP event allocation failed under low
      // internal heap, otherwise the response would remain stuck forever.
      len = _in_flight;
    }
    _ackedLength += len;
    if (len >= _in_flight) _in_flight = 0;
    else _in_flight -= len;
    if (_in_flight != 0) return 0;
    if (_state == RESPONSE_WAIT_ACK) {
      // The full Content-Length has now been acknowledged. ESPAsyncWebServer
      // otherwise performs a graceful active close for every response. Keep
      // the graceful close here too: browsers can report a complete,
      // Content-Length-delimited response as a failed transfer when the peer
      // force-aborts the TCP PCB immediately after the final ACK.
      if (client) client->close();
      return 0;
    }
    return queueNext(request);
  }
};

static bool bluetoothWiFiCoexistenceRequired() {
#if defined(COMPANION_EXCLUSIVE_WIFI_BLE)
  // This server is never constructed on the exclusive profile's BLE boot.
  // Any running WebConfig instance therefore has no active Bluetooth stack.
  return false;
#elif defined(BLE_PIN_CODE) && (defined(WIFI_SSID) || defined(ENABLE_WIFI_INTERFACE))
  return mesh::wifi::activeCompanionMode()
      != mesh::wifi::CompanionMode::WiFiOnly;
#else
  return false;
#endif
}

static uint8_t effectiveWiFiPowerSave(uint8_t configured) {
  return mesh::wifi::effectivePowerSave(
      configured, bluetoothWiFiCoexistenceRequired(),
      mesh::wifi::kPrimaryEspNowRadio);
}

static void stopOwnedWiFiRadio() {
  mesh::wifi::noteStationDiagnosticPhase(mesh::wifi::ConnectionPhase::Stopped);
  if (mesh::wifi::espNowChannelConstrained()) {
    // Keep a primary ESP-NOW radio or running bridge on its mesh channel.
    WiFi.setAutoReconnect(false);
    WiFi.disconnect(false, false);
    WiFi.mode(WIFI_STA);
    mesh::wifi::applyProtocolMask(WIFI_IF_STA);
    mesh::wifi::restoreEspNowChannel();
  } else {
    WiFi.disconnect(true);
    WiFi.mode(WIFI_OFF);
  }
}

// Placeholder sent instead of stored secrets; POSTs carrying it are dropped
// so an untouched password field never overwrites the stored value.
static const char SECRET_SENTINEL[] = "********";

static bool isAllowedSetKey(const char* key, bool has_mqtt) {
  if (!key || !wcIsAllowedSetKey(key)) return false;
#if !defined(MESH_PRIMARY_ESPNOW) || !MESH_PRIMARY_ESPNOW
  // The shared source-level allowlist is host-tested, but only a target whose
  // mesh transport is ESP-NOW has a meaningful primary-radio channel to set.
  if (wcIsEspNowChannelKey(key)) return false;
#endif
  const bool mqtt_only = strncmp(key, "mqtt.", 5) == 0
                      || strncmp(key, "mqtt", 4) == 0
                      || strncmp(key, "timezone", 8) == 0
                      || strncmp(key, "snmp", 4) == 0;
  return has_mqtt || !mqtt_only;
}

static bool isSecretKey(const char* key) {
  return key && wcIsSecretKey(key);
}

// Commands whose CLI handler never returns would take the node down mid-drain,
// before the client could read a single result. `reboot` is deferred instead:
// it is not passed to the CLI at all, and the batch arms the ordinary reboot
// path once the operator has read the results. The rest (clkreboot, poweroff,
// ota update) do real work on the way down and cannot be faked, so they run
// normally and the connection drops -- the UI warns before sending them.
// CommonCLI dispatches on a 6-byte PREFIX (memcmp(command, "reboot", 6)), so
// `reboot now` and `rebooted` reach Board::reboot() too. Matching exactly here
// let those through to the CLI, which took the node down mid-drain with no
// results and no deferral -- the precise failure the deferral exists to avoid.
// Whatever CommonCLI would treat as a reboot, this must intercept.
static inline bool wcIsDeferredReboot(const char* cmd) {
  return strncmp(cmd, "reboot", 6) == 0;
}

static const char* const WC_BOARD_CMDS[] = {
  "radio.fem.rxgain", "radio.fem.txgain", "fan",
};
static const size_t WC_BOARD_CMD_COUNT = sizeof(WC_BOARD_CMDS) / sizeof(WC_BOARD_CMDS[0]);
static_assert(WC_BOARD_CMD_COUNT <= 8, "board command mask must fit uint8_t");

// Commands the CLI reaches but the portal cannot honestly serve. Rejected at
// POST so nothing in the sequence runs, rather than failing halfway with a
// reply that does not explain itself. Returns the reason, or NULL if fine.
static const char* wcCliUnavailable(const char* cmd, bool streamed = false) {
  // OTA stops this portal, including the session carrying this command. It
  // needs an independent reply route so the user receives the upload URL.
  if (strncmp(cmd, "start ota", 9) == 0) {
    return "start ota stops WebConfig. Run it from USB/Bluetooth or LoRa "
           "to receive the upload URL, or use `ota update`.";
  }
  // The portal is already running; `stop webconfig` is checked per position in handleCli.
  if (strncmp(cmd, "start webconfig", 15) == 0) {
    return "this portal is already running.";
  }
  // `clock sync` sets the clock from the CALLER's timestamp. Web requests carry
  // none (execCommand passes 0), so CommonCLI always rejects it as moving the
  // clock backwards. `time <epoch>` is the one that works over this transport.
  if (strncmp(cmd, "clock sync", 10) == 0) {
    return "clock sync takes its time from the caller, which a web request has "
           "no way to supply. Use `time <epoch-seconds>` instead.";
  }
  // The bounded batch reply cannot hold these listings. The browser terminal
  // uses /api/terminal, which streams them back to the requesting connection.
  if (!streamed && (strcmp(cmd, "log") == 0 || strcmp(cmd, "get acl") == 0)) {
    return "Use /api/terminal for streamed listings.";
  }
  return NULL;
}
// The `password` command echoes the new password back in its reply, and replies
// are served to the client over the open setup AP. The config path overwrites it
// by key; a CLI entry has no key, so match on the command itself.
static inline bool wcCliEchoesSecret(const char* cmd) {
  static const char verb[] = "password ";
  if (!cmd) return false;
  for (size_t i = 0; i < sizeof(verb) - 1; ++i) {
    char c = cmd[i];
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    if (c != verb[i]) return false;
  }
  return true;
}

// CLI requests require LAN mode and authentication. Explicit getters have
// local-connection privileges, including secret reads. The configuration API
// still masks secrets, and the open setup AP has no CLI endpoint.
// Reply classification lives in WebConfigBatch.h with the rest of the decisions
// (WebConfigBatch::cliReplyIsFailure / cliReplyGatesReboot / cliWriteSucceeded),
// so the shapes CommonCLI actually emits are enumerated in one host-tested place.

// Constant-time-ish comparison so login timing doesn't leak a prefix match.
static bool fixedTimeEquals(const char* a, const char* b, size_t max_len) {
  size_t la = strnlen(a, max_len), lb = strnlen(b, max_len);
  uint8_t diff = (la == lb) ? 0 : 1;
  for (size_t i = 0; i < max_len; i++) {
    char ca = (i < la) ? a[i] : 0;
    char cb = (i < lb) ? b[i] : 0;
    diff |= (uint8_t)(ca ^ cb);
  }
  return diff == 0;
}

static void appendOtaSeederStatus(char* reply, size_t reply_len, const char* ssid) {
#if defined(ESP32_PLATFORM) && defined(ENABLE_OTA) && \
    (defined(WIFI_OTA_SEEDER) || defined(WIFI_SSID) || defined(ENABLE_WIFI_INTERFACE))
  mesh::ota::WiFiOtaSeeder::appendStatus(reply, reply_len);
#else
  (void)reply;
  (void)reply_len;
#endif
  mesh::wifi::appendStationDiagnosticsHint(reply, reply_len, ssid);
}

// RAII lock; tolerates a null mutex (allocation failure) by not locking.
struct WCLock {
  SemaphoreHandle_t h;
  explicit WCLock(SemaphoreHandle_t s) : h(s) { if (h) xSemaphoreTake(h, portMAX_DELAY); }
  ~WCLock() { if (h) xSemaphoreGive(h); }
};

WebConfigServer* WebConfigServer::_active = NULL;
AsyncWebServer* WebConfigServer::_host = NULL;
static volatile bool webconfig_button_toggle_requested = false;

// Out-of-line definitions for the in-class-initialised constants. An in-class
// initialiser is only a declaration under C++11 (what the xtensa-esp32
// toolchain builds with), so any use that binds a reference rather than reading
// the value -- ArduinoJson takes its argument as `const T&` -- needs the symbol to
// exist. Comparisons like `count >= MAX_BATCH` never did, which is why this only
// surfaced when MAX_BATCH started being reported in JSON, and then only on the
// targets where the compiler happened not to fold it.
const int WebConfigServer::MAX_BATCH;
const size_t WebConfigServer::MAX_BODY;
const uint32_t WebConfigServer::STOP_WARN_MS;

// Protects the permanent route host's active-session pointer and handler
// references across the loop and async_tcp cores. The critical sections only
// copy a pointer/update a counter; handlers themselves never run under it.
static portMUX_TYPE s_wc_route_mux = portMUX_INITIALIZER_UNLOCKED;

WebConfigServer::WebConfigServer(Callbacks* callbacks, void* mqtt_prefs, bool owns_wifi,
                                 const uint8_t* pub_key, const char* fw_ver,
                                 const char* build_date,
                                 const char* role, const char* board_name,
                                 bool standalone_wifi)
    : _cb(callbacks), _mqtt_prefs(mqtt_prefs), _owns_wifi(owns_wifi),
      _standalone_wifi(standalone_wifi || mqtt_prefs == nullptr || !owns_wifi), _pub_key(pub_key),
      _fw_ver(fw_ver), _build_date(build_date), _role(role), _board_name(board_name) {
  _mux = xSemaphoreCreateMutex();
  if (_mux && _cb && _cb->supportsRoomService()) {
    _room_mailbox = new (std::nothrow) mesh::RoomWebMailbox;
  }
  _cli_enabled = loadCliEnabled(true);

#ifdef WITH_MQTT_BRIDGE
  MQTTPrefs* obs = static_cast<MQTTPrefs*>(_mqtt_prefs);
  if (obs && !_standalone_wifi) {
    strncpy(_wifi_ssid, obs->wifi_ssid, sizeof(_wifi_ssid) - 1);
    strncpy(_wifi_password, obs->wifi_password, sizeof(_wifi_password) - 1);
    _wifi_power_save = obs->wifi_power_save <= mesh::wifi::kPowerSaveMax
        ? obs->wifi_power_save : mesh::wifi::kDefaultPowerSave;
  } else
#endif
  {
    // Companion and standalone FULL builds keep their canonical connection
    // credentials in mesh-wifi NVS. Do not round-trip a 64-hex raw PSK through
    // the fixed-layout MQTTPrefs wifi_password[64] field.
    loadStandaloneWiFi(_wifi_ssid, sizeof(_wifi_ssid),
                       _wifi_password, sizeof(_wifi_password), &_wifi_power_save,
                       _mqtt_prefs);
  }
  _wifi_power_save = effectiveWiFiPowerSave(_wifi_power_save);
}

WebConfigServer::~WebConfigServer() {
  detachRoutes();
  mesh::wifi::coordinator().setStationLease(
      mesh::wifi::StationOwner::WebConfig, false);
  mesh::wifi::coordinator().setAccessPointLease(
      mesh::wifi::AccessPointOwner::WebConfigSetup, false);
  closeTerminal();
  delete _room_mailbox;
  if (_mux) vSemaphoreDelete(_mux);
}

bool WebConfigServer::loadEnabled(bool default_value) {
  Preferences nvs;
  // A missing namespace is the normal erased-device state. Read-write creates
  // it once instead of making Arduino Preferences log NOT_FOUND to Serial.
  if (!nvs.begin("mesh-webui", false)) return default_value;
  bool enabled = nvs.isKey("enabled")
      ? nvs.getBool("enabled", default_value) : default_value;
  nvs.end();
  return enabled;
}

bool WebConfigServer::saveEnabled(bool enabled) {
  Preferences nvs;
  if (!nvs.begin("mesh-webui", false)) return false;
  size_t written = nvs.putBool("enabled", enabled);
  nvs.end();
  return written == sizeof(uint8_t);
}

bool WebConfigServer::loadCliEnabled(bool default_value) {
  Preferences nvs;
  if (!nvs.begin("mesh-webui", false)) return default_value;
  bool enabled = nvs.isKey("cli")
      ? nvs.getBool("cli", default_value) : default_value;
  nvs.end();
  return enabled;
}

bool WebConfigServer::saveCliEnabled(bool enabled) {
  Preferences nvs;
  if (!nvs.begin("mesh-webui", false)) return false;
  size_t written = nvs.putBool("cli", enabled);
  nvs.end();
  return written == sizeof(uint8_t);
}

mesh::wifi::CredentialState WebConfigServer::resolveWiFi(
    mesh::wifi::Credentials& out, const void* legacy_prefs) {
#ifdef WITH_MQTT_BRIDGE
  const MQTTPrefs* obs = static_cast<const MQTTPrefs*>(legacy_prefs);
  return mesh::wifi::resolveCredentials(out, obs ? obs->wifi_ssid : nullptr,
      obs ? obs->wifi_password : nullptr,
      obs ? obs->wifi_power_save : mesh::wifi::kDefaultPowerSave);
#else
  (void)legacy_prefs;
  return mesh::wifi::resolveCredentials(out);
#endif
}

bool WebConfigServer::hasConfiguredWiFi(const void* legacy_prefs) {
  mesh::wifi::Credentials credentials;
  return resolveWiFi(credentials, legacy_prefs) == mesh::wifi::CredentialState::Ready;
}

bool WebConfigServer::loadStandaloneWiFi(char* ssid, size_t ssid_len,
                                         char* password, size_t password_len,
                                         uint8_t* power_save, const void* legacy_prefs) {
  if (!ssid || !ssid_len || (password && !password_len)) return false;
  ssid[0] = 0;
  if (password) password[0] = 0;
  mesh::wifi::Credentials credentials;
  const auto state = resolveWiFi(credentials, legacy_prefs);
  if (state == mesh::wifi::CredentialState::Invalid
      || state == mesh::wifi::CredentialState::Unavailable
      || strlen(credentials.ssid) >= ssid_len
      || (password && strlen(credentials.password) >= password_len)) return false;
  memcpy(ssid, credentials.ssid, strlen(credentials.ssid) + 1);
  if (password) memcpy(password, credentials.password, strlen(credentials.password) + 1);
  if (power_save) *power_save = effectiveWiFiPowerSave(credentials.power_save);
  return state == mesh::wifi::CredentialState::Ready;
}

bool WebConfigServer::saveStandaloneWiFi(const char* ssid, const char* password,
                                         uint8_t power_save) {
  if (!mesh::cli::standaloneWiFiSSIDValid(ssid)
      || !mesh::cli::standaloneWiFiPasswordValid(password ? password : "")) return false;
  mesh::wifi::Credentials credentials;
  strcpy(credentials.ssid, ssid);
  strcpy(credentials.password, password ? password : "");
  credentials.power_save = effectiveWiFiPowerSave(power_save);
  return mesh::wifi::writeCredentials(credentials);
}

static bool loadWiFiEdit(mesh::wifi::Credentials& credentials,
                         const void* legacy_prefs, char* reply, size_t reply_len) {
  const auto state = WebConfigServer::resolveWiFi(credentials, legacy_prefs);
  if (state == mesh::wifi::CredentialState::Invalid
      || state == mesh::wifi::CredentialState::Unavailable) {
    snprintf(reply, reply_len, "Error: WiFi settings unreadable; use WebConfig to save a complete pair");
    return false;
  }
  return true;
}

bool WebConfigServer::setStandaloneWiFiSSID(const char* value, char* reply,
                                             size_t reply_len, const void* legacy_prefs) {
  if (!reply || !reply_len) return false;
  // MQTT infrastructure historically allows clearing its SSID from the CLI.
  // Persist the complete empty canonical pair; never fall back to the old store.
  const bool clearing = legacy_prefs && value && !value[0];
  if (!clearing && !mesh::cli::standaloneWiFiSSIDValid(value)) {
    snprintf(reply, reply_len, "Error: WiFi SSID must be 1-31 characters");
    return false;
  }
  mesh::wifi::Credentials credentials;
  if (!loadWiFiEdit(credentials, legacy_prefs, reply, reply_len)) return false;
  strcpy(credentials.ssid, value);
  const bool ok = mesh::wifi::writeCredentials(credentials);
  snprintf(reply, reply_len, ok ? "OK - WiFi SSID saved; reboot to apply"
                                : "Error: failed to save WiFi SSID");
  return ok;
}

bool WebConfigServer::setStandaloneWiFiPassword(const char* value, char* reply,
                                                 size_t reply_len, const void* legacy_prefs) {
  if (!reply || !reply_len) return false;
  if (!mesh::cli::standaloneWiFiPasswordValid(value)) {
    snprintf(reply, reply_len, "Error: WiFi password must be 0-63 characters or 64 hex characters");
    return false;
  }
  mesh::wifi::Credentials credentials;
  if (!loadWiFiEdit(credentials, legacy_prefs, reply, reply_len)) return false;
  strcpy(credentials.password, value);
  const bool ok = mesh::wifi::writeCredentials(credentials);
  snprintf(reply, reply_len, ok ? "OK - WiFi password saved; reboot to apply"
                                : "Error: failed to save WiFi password");
  return ok;
}

bool WebConfigServer::setStandaloneWiFiPowerSave(const char* value, char* reply,
                                                  size_t reply_len, const void* legacy_prefs) {
  if (!reply || !reply_len) return false;
  uint8_t power_save = mesh::wifi::kDefaultPowerSave;
  if (!mesh::cli::parseStandaloneWiFiPowerSave(value, power_save)) {
    snprintf(reply, reply_len, "Error: power save must be none, min, or max");
    return false;
  }
  if (mesh::wifi::kPrimaryEspNowRadio && power_save == mesh::wifi::kPowerSaveMax) {
    snprintf(reply, reply_len, "Error: power save max is unavailable while ESP-NOW is the primary radio");
    return false;
  }
  if (effectiveWiFiPowerSave(power_save) != power_save) {
    snprintf(reply, reply_len, "Error: power save none is unavailable while Bluetooth is active");
    return false;
  }
  mesh::wifi::Credentials credentials;
  if (!loadWiFiEdit(credentials, legacy_prefs, reply, reply_len)) return false;
  credentials.power_save = power_save;
  if (!mesh::wifi::writeCredentials(credentials)) {
    snprintf(reply, reply_len, "Error: failed to save WiFi power save");
    return false;
  }
  const wifi_ps_type_t mode = power_save == mesh::wifi::kPowerSaveNone ? WIFI_PS_NONE
      : power_save == mesh::wifi::kPowerSaveMax ? WIFI_PS_MAX_MODEM : WIFI_PS_MIN_MODEM;
  // STA_START reapplies Arduino's cache, including after a later radio restart.
  (void)WiFi.setSleep(mode);
  if (WiFi.getMode() != WIFI_OFF) {
    mesh::wifi::applyStationPowerSave(mode);
  }
  snprintf(reply, reply_len, "OK - WiFi power save saved; reboot to apply");
  return true;
}

bool WebConfigServer::setWiFiCliEnabled(const char* value, char* reply,
                                        size_t reply_len) {
  if (!reply || reply_len == 0) return false;
  if (!value || (strcmp(value, "on") != 0 && strcmp(value, "off") != 0)) {
    snprintf(reply, reply_len, "Error: use set wifi.cli on|off");
    return false;
  }
  const bool enabled = strcmp(value, "on") == 0;
  if (!saveCliEnabled(enabled)) {
    snprintf(reply, reply_len, "Error: failed to save WiFi CLI setting");
    return false;
  }
  WebConfigServer* active = _active;
  if (active) active->_cli_enabled = enabled;
  snprintf(reply, reply_len,
           enabled ? "OK - WiFi CLI on; active with WiFi client"
                   : "OK - WiFi CLI off");
  return true;
}

bool WebConfigServer::reloadStandaloneWiFi() {
  return loadStandaloneWiFi(
      _wifi_ssid, sizeof(_wifi_ssid),
      _wifi_password, sizeof(_wifi_password), &_wifi_power_save, _mqtt_prefs);
}

bool WebConfigServer::formatWiFiSSID(char* reply, size_t reply_len, const void* legacy_prefs) {
  if (!reply || reply_len == 0) return false;

  char ssid[32] = "";
  char password[65] = "";
  uint8_t power_save = mesh::wifi::kDefaultPowerSave;
  bool configured = loadStandaloneWiFi(
      ssid, sizeof(ssid), password, sizeof(password), &power_save, legacy_prefs);
  if (!legacy_prefs && _active && _active->_wifi_ssid[0]) {
    mesh::wifi::Credentials canonical;
    if (mesh::wifi::readCredentials(canonical) == mesh::wifi::CredentialState::Absent) {
      strlcpy(ssid, _active->_wifi_ssid, sizeof(ssid));
      configured = true;
    }
  }

  snprintf(reply, reply_len, configured ? "> %s" : "> (not configured)", ssid);
  return true;
}

bool WebConfigServer::formatWiFiPassword(char* reply, size_t reply_len, const void* legacy_prefs) {
  if (!reply || !reply_len) return false;
  char password[65] = {};
  mesh::wifi::Credentials credentials;
  const auto state = resolveWiFi(credentials, legacy_prefs);
  memcpy(password, credentials.password, sizeof(password));
  if (!legacy_prefs && state == mesh::wifi::CredentialState::Absent) {
    if (_active) strlcpy(password, _active->_wifi_password, sizeof(password));
#ifdef WIFI_PWD
    else strlcpy(password, WIFI_PWD, sizeof(password));
#endif
  }
  snprintf(reply, reply_len, "> %s", password);
  memset(password, 0, sizeof(password));
  return true;
}

bool WebConfigServer::formatWiFiPowerSave(char* reply, size_t reply_len, const void* legacy_prefs) {
  if (!reply || !reply_len) return false;
  mesh::wifi::Credentials credentials;
  resolveWiFi(credentials, legacy_prefs);
  const uint8_t power_save = effectiveWiFiPowerSave(credentials.power_save);
  const char* name = power_save == mesh::wifi::kPowerSaveMin ? "min"
      : power_save == mesh::wifi::kPowerSaveMax ? "max" : "none";
  snprintf(reply, reply_len, "> %s", name);
  return true;
}

bool WebConfigServer::formatWiFiCliStatus(char* reply, size_t reply_len) {
  if (!reply || reply_len == 0) return false;
  WebConfigServer* active = _active;
  const bool enabled = active ? active->_cli_enabled : loadCliEnabled(true);
  const bool available = active && active->_cb->supportsCliTerminal();
  const bool running = enabled && available && active->_mode == MODE_LAN
      && mesh::lan::available();
  if (!enabled) {
    snprintf(reply, reply_len, "> off");
  } else if (running) {
    snprintf(reply, reply_len, "> on, active");
  } else {
    snprintf(reply, reply_len, "> on, waiting for WiFi client");
  }
  return true;
}

bool WebConfigServer::formatWebUIStatus(char* reply, size_t reply_len, bool enabled,
                                       const WebConfigServer* runtime) {
  if (!reply || reply_len == 0) return false;
  const char* auto_start = enabled ? "on" : "off";
  if (runtime && runtime->isStopping()) {
    snprintf(reply, reply_len, "> Web UI: stopping; auto-start: %s", auto_start);
  } else if (!runtime || !runtime->isRunning()) {
    snprintf(reply, reply_len, "> Web UI: %s; auto-start: %s",
             runtime && runtime->isStartPending() ? "starting" : "stopped", auto_start);
  } else if (runtime->mode() == MODE_SETUP) {
    char ssid[33] = {}, ip[16] = {};
    getSetupInfo(ssid, sizeof(ssid), ip, sizeof(ip));
    snprintf(reply, reply_len,
             "> Web UI: setup hotspot '%s' at http://%s/; auto-start: %s",
             ssid, ip, auto_start);
  } else if (runtime->mode() == MODE_CONNECTING) {
#if defined(NETWORK_PREFER_ETHERNET)
    snprintf(reply, reply_len, "> Web UI: waiting for Ethernet or WiFi; auto-start: %s", auto_start);
#else
    snprintf(reply, reply_len, "> Web UI: connecting to WiFi; auto-start: %s", auto_start);
#endif
  } else {
    char ip[16] = {};
    strlcpy(ip, mesh::lan::address().toString().c_str(), sizeof(ip));
    if (mesh::lan::available() && strcmp(ip, "0.0.0.0") != 0) {
      snprintf(reply, reply_len, "> Web UI: running at http://%s/; auto-start: %s",
               ip, auto_start);
    } else {
#if defined(NETWORK_PREFER_ETHERNET)
      snprintf(reply, reply_len, "> Web UI: waiting for Ethernet or WiFi; auto-start: %s", auto_start);
#else
      snprintf(reply, reply_len, "> Web UI: waiting for WiFi; auto-start: %s", auto_start);
#endif
    }
  }
  return true;
}

bool WebConfigServer::formatWiFiStatus(
    char* reply, size_t reply_len,
    const mesh::wifi::CompanionWiFiRuntimeState* companion_runtime,
    const void* legacy_prefs, const WebConfigServer* runtime) {
  if (!reply || reply_len == 0) return false;

  char ssid[32] = "";
  char password[65] = "";
  uint8_t power_save = mesh::wifi::kDefaultPowerSave;
  bool configured = loadStandaloneWiFi(
      ssid, sizeof(ssid), password, sizeof(password), &power_save, legacy_prefs);
  const WebConfigServer* active = runtime ? runtime : _active;
  if (!legacy_prefs && active && active->_wifi_ssid[0]) {
    mesh::wifi::Credentials canonical;
    if (mesh::wifi::readCredentials(canonical) == mesh::wifi::CredentialState::Absent) {
      strlcpy(ssid, active->_wifi_ssid, sizeof(ssid));
      configured = true;
    }
  }

  if (active && active->_mode == MODE_SETUP) {
    char ap_ssid[33] = "";
    char ip[16] = "";
    getSetupInfo(ap_ssid, sizeof(ap_ssid), ip, sizeof(ip));
    if (mesh::wifi::stationStatus() == WL_CONNECTED) {
      snprintf(reply, reply_len,
               "> WiFi: connected to '%s'; setup hotspot '%s' at http://%s/",
               WiFi.SSID().c_str(), ap_ssid, ip);
    } else if (configured && active->_retry_saved_wifi_in_setup) {
      snprintf(reply, reply_len,
               "> WiFi: could not connect to '%s'; setup hotspot '%s' at http://%s/",
               ssid, ap_ssid, ip);
    } else {
      snprintf(reply, reply_len,
               "> WiFi: setup hotspot '%s'; open http://%s/ to configure WiFi",
               ap_ssid, ip);
    }
    appendOtaSeederStatus(reply, reply_len, ssid);
    return true;
  }
  if (active && active->_mode == MODE_CONNECTING) {
    snprintf(reply, reply_len, "> WiFi: connecting to '%s'",
             configured ? ssid : "(not configured)");
    appendOtaSeederStatus(reply, reply_len, ssid);
    return true;
  }

  const wl_status_t status = mesh::wifi::stationStatus();
  if (status == WL_CONNECTED) {
    snprintf(reply, reply_len, "> WiFi: connected to '%s'; IP: %s; signal: %d dBm",
             WiFi.SSID().c_str(),
             WiFi.localIP().toString().c_str(), WiFi.RSSI());
    appendOtaSeederStatus(reply, reply_len, ssid);
    return true;
  }
  if (!configured) {
    snprintf(reply, reply_len, "> WiFi: no saved network; run 'start webconfig' to set up");
    appendOtaSeederStatus(reply, reply_len, ssid);
    return true;
  }

  // Companion owns its station independently of the WebConfig lifecycle. Once
  // WebConfig stops, MODE_OFF cannot distinguish a disabled radio from a
  // deferred or active Companion reconnect.
  if (companion_runtime) {
    switch (mesh::wifi::classifyCompanionWiFiFallback(*companion_runtime)) {
      case mesh::wifi::CompanionWiFiFallbackState::OffDisabled:
        snprintf(reply, reply_len,
                 "> WiFi: off; saved network: '%s'", ssid);
        appendOtaSeederStatus(reply, reply_len, ssid);
        return true;
      case mesh::wifi::CompanionWiFiFallbackState::Inactive:
        snprintf(reply, reply_len,
                 "> WiFi: enabled, not connecting; saved network: '%s'",
                 ssid);
        appendOtaSeederStatus(reply, reply_len, ssid);
        return true;
      case mesh::wifi::CompanionWiFiFallbackState::ReconnectScheduled:
        snprintf(reply, reply_len, "> WiFi: reconnect scheduled for '%s'", ssid);
        appendOtaSeederStatus(reply, reply_len, ssid);
        return true;
      case mesh::wifi::CompanionWiFiFallbackState::ConnectingOrRetrying:
        break;
    }
  }

  switch (status) {
    case WL_NO_SSID_AVAIL:
      snprintf(reply, reply_len, "> WiFi: network '%s' not found", ssid);
      break;
    case WL_CONNECT_FAILED:
      snprintf(reply, reply_len,
               "> WiFi: could not connect to '%s'; check network and password", ssid);
      break;
    case WL_CONNECTION_LOST:
      snprintf(reply, reply_len, "> WiFi: connection to '%s' lost", ssid);
      break;
    default:
      if (active && active->_mode == MODE_LAN) {
        snprintf(reply, reply_len, "> WiFi: disconnected from '%s'", ssid);
      } else if (companion_runtime) {
        snprintf(reply, reply_len, "> WiFi: connecting or retrying '%s'", ssid);
      } else {
        snprintf(reply, reply_len,
                 "> WiFi: idle; saved network: '%s'; run 'start webconfig' to connect", ssid);
      }
      break;
  }
  appendOtaSeederStatus(reply, reply_len, ssid);
  return true;
}

void WebConfigServer::requestToggleFromButton() {
  webconfig_button_toggle_requested = true;
}

bool WebConfigServer::takeButtonToggleRequest() {
  if (!webconfig_button_toggle_requested) return false;
  webconfig_button_toggle_requested = false;
  return true;
}

bool WebConfigServer::isRebootPending() {
  WebConfigServer* w = _active;
  return w != NULL && WebConfigBatch::isConfigRebootPending(
                          w->_reboot_at, w->_batch_reboot,
                          toSpecState(w->_batch_state));
}

void WebConfigServer::formatSetupSsid(char* ssid, size_t size, const uint8_t* pub_key, bool open_choice) {
  const char* suffix = open_choice ? "-Open" : "";
  if (strcmp(WEBCONFIG_AP_PREFIX, "MC") == 0) {
    snprintf(ssid, size, "MC-%02X%s", pub_key[0], suffix);
  } else {
    snprintf(ssid, size, "%.*s-%02X%02X%s", open_choice ? 22 : 27, WEBCONFIG_AP_PREFIX,
             pub_key[0], pub_key[1], suffix);
  }
}

bool WebConfigServer::getSetupInfo(char* ssid, size_t ssid_len, char* ip, size_t ip_len) {
  WebConfigServer* w = _active;
  if (w == NULL || w->_mode != MODE_SETUP || w->_stopping) return false;
  if (ssid && ssid_len > 0) {
    strncpy(ssid, w->_ap_ssid, ssid_len - 1);
    ssid[ssid_len - 1] = 0;
  }
  if (ip && ip_len > 0) {
    snprintf(ip, ip_len, "%s", WiFi.softAPIP().toString().c_str());
  }
  return true;
}

void WebConfigServer::noteNetworkActivity() {
  // This is separate from _last_activity, which also tracks boot and captive
  // portal events. Those events must not renew an idle LAN listener's lease.
  _network_activity_until = WebConfigBatch::scheduleAt(millis(), 120000UL);
}

void WebConfigServer::requestNetworkAccess() {
  noteNetworkActivity();
}

bool WebConfigServer::isNetworkForegroundActive(uint32_t now) const {
  if (_mode == MODE_OFF && !_stopping) return false;
  if (_mode == MODE_SETUP || _stopping || handlerRefCount() != 0) return true;
  WCLock lock(_mux);
  if (_batch_state == BATCH_PENDING || _setup_wifi_handoff_pending) return true;
  if (_terminal && (_terminal->running || _terminal->queue.pending)) return true;
  if (_room_mailbox && (_room_mailbox->state() == mesh::RoomWebMailbox::State::Pending
      || _room_mailbox->state() == mesh::RoomWebMailbox::State::Running)) return true;
  return _network_activity_until
      && !WebConfigBatch::deadlineReached(now, _network_activity_until);
}

// ---------------------------------------------------------------------------
// Lifecycle
// ---------------------------------------------------------------------------

static bool setupAccessPointStarted() {
#if ESP_ARDUINO_VERSION_MAJOR >= 3
  return WiFi.AP.started();
#else
  return (WiFi.getStatusBits() & AP_STARTED_BIT) != 0;
#endif
}

static bool setupAccessPointReady(const char* ssid, int channel, const char* password) {
  wifi_mode_t mode = WIFI_MODE_NULL;
  wifi_config_t config = {};
  uint8_t protocol = 0;
  const size_t ssid_len = strlen(ssid);
  const wifi_auth_mode_t auth = password && password[0]
      ? WIFI_AUTH_WPA2_PSK : WIFI_AUTH_OPEN;
  esp_netif_t* ap = esp_netif_get_handle_from_ifkey("WIFI_AP_DEF");
  esp_netif_dhcp_status_t dhcp;
  return setupAccessPointStarted()
      && esp_wifi_get_mode(&mode) == ESP_OK && (mode & WIFI_MODE_AP)
      && esp_wifi_get_config(WIFI_IF_AP, &config) == ESP_OK
      && config.ap.ssid_len == ssid_len
      && memcmp(config.ap.ssid, ssid, ssid_len) == 0
      && config.ap.ssid_hidden == 0 && config.ap.authmode == auth
      && (!password || !password[0]
          || strncmp(reinterpret_cast<const char*>(config.ap.password), password,
                     sizeof(config.ap.password)) == 0)
      && config.ap.channel == channel
      && esp_wifi_get_protocol(WIFI_IF_AP, &protocol) == ESP_OK
      && protocol == mesh::wifi::kAccessPointProtocolMask
      && static_cast<uint32_t>(WiFi.softAPIP()) != 0
      && ap && esp_netif_dhcps_get_status(ap, &dhcp) == ESP_OK && dhcp == ESP_NETIF_DHCP_STARTED
      && mesh::wifi::stationStatus() != WL_CONNECTED;
}

static bool scanSetupNetworks() {
  // Populate the picker before the AP starts, while off-channel scanning
  // cannot interrupt discovery or a client's first connection.
  const uint8_t channel = mesh::wifi::stationScanChannel();
  const uint32_t scan_started = millis();
  const bool prepared = mesh::wifi::scanBeforeAccessPoint();
  mesh::usbDebugPort().printf(
      "WebConfig pre-AP scan: channel=%u result=%d elapsed=%u\n",
      (unsigned)channel, (int)WiFi.scanComplete(),
      (unsigned)(millis() - scan_started));
  return prepared;
}

bool WebConfigServer::waitingForStation() const {
  return (_mode == MODE_CONNECTING || _mode == MODE_LAN) && !mesh::lan::available();
}

bool WebConfigServer::startSetupMode(char reply[], SetupWiFiAccess access) {
  _start_retryable = false;
  if (mesh::wireless::control().backgroundBlocked(mesh::wireless::WiFi)) {
    strcpy(reply, "Error: WiFi disabled; use set wifi on or set 2.4ghz on");
    return false;
  }
  if (!mesh::wifi::accessPointCompatibleWithLongRange()) {
    strcpy(reply, "Error: stop ESP-NOW before starting a setup AP");
    return false;
  }
  // An expired recovery hotspot leaves the listener waiting for the router.
  // Reuse that listener when the operator explicitly brings setup back.
  const bool waiting = waitingForStation();
  const bool promote_lan = _mode == MODE_LAN && (!_owns_wifi || waiting);
  initializeManagementPassword();
  mesh::esp32::managementPassword::Snapshot credential;
  if (!mesh::esp32::managementPassword::snapshot(credential)) {
    strcpy(reply, "Err: administrator credentials unavailable");
    return false;
  }
  const bool open_choice = access == SetupWiFiAccess::Open;
  const bool eligible = mesh::esp32::managementPassword::apPasswordEligible(credential.password);
  if (access == SetupWiFiAccess::Protected && !eligible) {
    strcpy(reply, "Admin password needs 8-15 printable ASCII characters for WPA2");
    return false;
  }
  if (open_choice && !credential.password[0]) {
    strcpy(reply, "Set an admin password before starting open setup");
    return false;
  }
  if (!_stopping && _mode != MODE_OFF && access != SetupWiFiAccess::Configured) {
    if (_mode == MODE_SETUP && access == _setup_access) {
      snprintf(reply, 160, "WebConfig AP: already running '%s'", _ap_ssid);
      return true;
    }
    // Drain the old listener before changing the hotspot. requestStart queues
    // this exact security choice for the loop to start after teardown.
    requestStop();
    _start_retryable = true;
    return false;
  }
  if ((_mode != MODE_OFF && !promote_lan && !waiting) || _stopping) {
    strcpy(reply, "Err: webconfig busy");
    return false;
  }
  const char* ap_password = !open_choice && eligible ? credential.password : nullptr;
  // Publish the foreground owner before changing interfaces. The background
  // worker must not power down the station underneath this AP startup.
  requestNetworkAccess();
  _retry_saved_wifi_in_setup = false;
  _setup_reconnect_in_progress = false;
  _setup_reconnect_deadline = 0;
  _setup_started_at = 0;
  // Remove any previous setup/OTA AP before replacing its configuration.
  // Keep STA and the driver alive so an ESP-NOW owner is not torn down.
  // softAPConfig() adds AP to this STA interface for the SSID picker below.
  bool mode_ok = WiFi.mode(WIFI_STA);
  if (mode_ok) (void)mesh::wifi::applyStationTxPower();
  // Drop any STA association so setup/recovery stays on the physical AP.
  // A saved-network recovery AP still requires the existing admin login.
  WiFi.setAutoReconnect(false);
  bool disconnect_ok = WiFi.disconnect(false, true);
  delay(100);
  formatSetupSsid(_ap_ssid, sizeof(_ap_ssid), _pub_key, open_choice);
  const int ap_channel = mesh::wifi::accessPointChannel();
  const IPAddress ap_ip(192, 168, 4, 1);
  const IPAddress ap_mask(255, 255, 255, 0);
  bool ap_ok = false;
  bool scan_prepared = false;
  const uint32_t startup_started = millis();
  // Keep failed startup below the console's five-second reply deadline even
  // when both AP_STOP and AP_START are slow on every retry.
  for (uint8_t attempt = 1; attempt <= 6 && !ap_ok
       && millis() - startup_started < 3000; ++attempt) {
    // AP_STOP is delivered asynchronously. Consume the previous start state
    // before accepting the new AP_START, including on retries.
    const uint32_t stop_started = millis();
    while (setupAccessPointStarted() && millis() - stop_started < 300) delay(20);
    const bool station_ok = mode_ok && !setupAccessPointStarted()
        && mesh::wifi::applyProtocolMask(WIFI_IF_STA) == ESP_OK;
    if (!scan_prepared && station_ok) {
      scan_prepared = scanSetupNetworks();
      if (!scan_prepared) break;
    }
    const bool configured = scan_prepared && station_ok
        && WiFi.softAPConfig(ap_ip, ap_ip, ap_mask);
    ap_ok = configured && WiFi.softAP(_ap_ssid, ap_password, ap_channel);
    if (ap_ok) {
      const esp_err_t power_result = mesh::wifi::applyStationTxPower();
      if (power_result != ESP_OK) {
        mesh::usbDebugPort().printf("WebConfig: WiFi TX power limit could not be applied\n");
      }
      // ESP-NOW can leave the persistent AP protocol mask with the proprietary
      // LR bit set. The driver then reports a healthy SoftAP, but ordinary
      // phones and laptops cannot discover its beacon. A WiFi companion must
      // advertise using the interoperable 2.4 GHz protocol set.
      const esp_err_t ap_protocol_result =
          mesh::wifi::applyAccessPointProtocolMask();
      ap_ok = false;
      if (ap_protocol_result == ESP_OK) {
        const uint32_t start_started = millis();
        do {
          ap_ok = setupAccessPointReady(_ap_ssid, ap_channel, ap_password);
          if (!ap_ok) delay(20);
        } while (!ap_ok && millis() - start_started < 300);
      }
      if (ap_ok) {
        _dns = new (std::nothrow) DNSServer();
        if (_dns && _dns->start(53, "*", ap_ip)) break;
        delete _dns;
        _dns = nullptr;
        ap_ok = false;
        mesh::usbDebugPort().println("WebConfig: captive DNS failed to start");
      }
    }

    mesh::usbDebugPort().printf(
        "WebConfig AP attempt %u failed: mode_ok=%d disconnect_ok=%d mode=%d heap=%u largest=%u\n",
        (unsigned)attempt, mode_ok, disconnect_ok, (int)WiFi.getMode(),
        (unsigned)ESP.getFreeHeap(),
        (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL));
    WiFi.softAPdisconnect(true);
    delay(250);
    mode_ok = WiFi.mode(WIFI_STA);
  }
  if (!ap_ok) {
    if (!promote_lan) stopOwnedWiFiRadio();
    mesh::wifi::coordinator().setAccessPointLease(
        mesh::wifi::AccessPointOwner::WebConfigSetup, false);
    strcpy(reply, "Err: failed to start AP");
    _start_retryable = true;
    return false;
  }
  activeNetworkLink().reapplyWifiTxPower();
  delay(100);  // let the AP netif settle before reading its IP
  IPAddress ip = WiFi.softAPIP();

  {
    WCLock lock(_mux);
    memset(_captive_released, 0, sizeof(_captive_released));
    _next_captive_release = 0;
  }
  _setup_access = access;
  _mode = MODE_SETUP;
  _was_setup_ap = true;
  mesh::wifi::coordinator().setAccessPointLease(
      mesh::wifi::AccessPointOwner::WebConfigSetup, true);
  mesh::wifi::coordinator().setStationLease(
      mesh::wifi::StationOwner::WebConfig, _owns_wifi);
  _initial_setup = _wifi_ssid[0] == 0 && credential.password[0] != 0;
  _setup_provisioning_privilege = _initial_setup && ap_password != nullptr;
  _ap_auth_generation = credential.generation;
  _ap_rekey_generation = _ap_rekey_after = _ap_rekey_deadline = 0;
  _setup_started_at = millis();
  _last_activity = _setup_started_at;
  if (!promote_lan && !createServer()) {
    requestStop();
    strcpy(reply, "Err: HTTP listener unavailable");
    return false;
  }
  // Keep the pre-AP scan results for the picker. Only an explicit browser
  // rescan needs to leave the AP's home channel after clients have joined.

  snprintf(reply, 160, "WebConfig AP: join '%s', http://%s/ (%s)", _ap_ssid,
      ip.toString().c_str(), ap_password ? "WiFi: admin password"
      : credential.password[0] ? "open WiFi; admin login required"
      : "open WiFi; no admin password");
  return true;
}

bool WebConfigServer::startLanMode(char reply[]) {
  if (_mode != MODE_OFF || _stopping) {
    strcpy(reply, "Err: webconfig busy");
    return false;
  }
  if (!mesh::lan::available()) {
    strcpy(reply, "Err: network not connected");
    return false;
  }
  initializeManagementPassword();
  _mode = MODE_LAN;
  _setup_started_at = 0;
  _wifi_reconnect_tracker.noteConnected();
  _retry_saved_wifi_in_setup = false;
  _setup_reconnect_in_progress = false;
  _setup_reconnect_deadline = 0;
  if (!createServer()) {
    requestStop();
    strcpy(reply, "Err: HTTP listener unavailable");
    return false;
  }
  _last_activity = millis();

  NodeSnapshot node = {};
  _cb->getNodeSnapshot(node);
  int pos = snprintf(reply, 160, "WebConfig started: http://%s/%s",
                     mesh::lan::address().toString().c_str(),
                     node.admin_password[0] ? " (admin password login)" : "");
  if (heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL) < 60 * 1024) {
    sprintf(reply + pos, " WARN: low heap");
  }
  return true;
}

bool WebConfigServer::beginSavedStation(uint32_t now) {
  _wifi_power_save = effectiveWiFiPowerSave(_wifi_power_save);
  const wifi_ps_type_t ps_mode =
      _wifi_power_save == mesh::wifi::kPowerSaveNone ? WIFI_PS_NONE
      : _wifi_power_save == mesh::wifi::kPowerSaveMax ? WIFI_PS_MAX_MODEM
                                                       : WIFI_PS_MIN_MODEM;
  // Prepare the cache before starting STA: its delayed event can otherwise
  // overwrite the SDK policy below. False also means the cache was correct.
  (void)WiFi.setSleep(ps_mode);
  WiFi.mode(WIFI_STA);
  if (mesh::wifi::applyProtocolMask(WIFI_IF_STA) != ESP_OK) {
    return false;
  }
  mesh::wifi::setStationAutoReconnect(true);
  _retry_saved_wifi_in_setup = false;
  _setup_reconnect_in_progress = false;
  _setup_reconnect_deadline = 0;
  _setup_started_at = 0;
  _wifi_reconnect_tracker.noteDisconnected(now);
  mesh::wifi::applyStationPowerSave(ps_mode);
  mesh::wifi::beginStation(_wifi_ssid, _wifi_password);
#if defined(WIFI_TX_POWER_DBM)
  // The driver may quantize the requested limit. Distinguish an explicit
  // user setting from the W12 automatic default in the diagnostic output.
  uint8_t preference = mesh::wifi::kWifiTxPowerAuto;
  const bool have_preference = mesh::wifi::readStationTxPower(preference);
  int8_t applied = 0;
  const esp_err_t ceiling_state = esp_wifi_get_max_tx_power(&applied);
  if (ceiling_state == ESP_OK && have_preference && preference) {
    mesh::usbDebugPort().printf(
        "WiFi TX limit: %d.%02d dBm (manual setting %u.%02u dBm)\n",
        applied / 4, (applied % 4) * 25, unsigned(preference / 4),
        unsigned(preference % 4) * 25);
  } else if (ceiling_state == ESP_OK && have_preference &&
             applied > mesh::wifi::configuredTxPowerUnits()) {
    mesh::usbDebugPort().printf(
        "WiFi TX limit: %d.%02d dBm (automatic cap %d dBm was not applied)\n",
        applied / 4, (applied % 4) * 25, WIFI_TX_POWER_DBM);
  } else if (ceiling_state == ESP_OK && have_preference) {
    mesh::usbDebugPort().printf(
        "WiFi TX limit: %d.%02d dBm (automatic profile cap %d dBm)\n",
        applied / 4, (applied % 4) * 25, WIFI_TX_POWER_DBM);
  } else if (ceiling_state == ESP_ERR_WIFI_NOT_STARTED) {
    mesh::usbDebugPort().println("WiFi TX limit: driver not started yet");
  } else {
    mesh::usbDebugPort().println("WiFi TX limit: unavailable");
  }
#endif
  _connect_deadline = WebConfigBatch::scheduleAt(
      now, WebConfigBatch::kInitialWiFiConnectTimeoutMs);
  return true;
}

bool WebConfigServer::startAutoMode(char reply[]) {
  _start_retryable = false;
#if defined(NETWORK_PREFER_ETHERNET)
  if (wiredLanReady()) return startLanMode(reply);
  if (!_wifi_ssid[0] || mesh::wireless::control().backgroundBlocked(mesh::wireless::WiFi)) {
    if (_mode != MODE_OFF || _stopping) {
      strcpy(reply, "Err: webconfig busy");
      return false;
    }
    // Wait for the cable without requiring credentials or raising a setup
    // hotspot on an Ethernet-only site. Explicit AP requests still work.
    _mode = MODE_CONNECTING;
    _connect_deadline = 0;
    strcpy(reply, "WebConfig waiting for Ethernet DHCP; use 'get webui' for its IP");
    return true;
  }
#endif
  if (mesh::wireless::control().backgroundBlocked(mesh::wireless::WiFi)) {
    strcpy(reply, "Error: WiFi disabled; use set wifi on or set 2.4ghz on");
    return false;
  }
  if (_wifi_ssid[0] == 0) return startSetupMode(reply);
  if (mesh::wifi::stationStatus() == WL_CONNECTED) return startLanMode(reply);
  if (_mode != MODE_OFF || _stopping) {
    strcpy(reply, "Err: webconfig busy");
    return false;
  }
  _connect_deadline = 0;
  const bool manages_station = _owns_wifi || !_runtime_wifi_ownership_managed;
  if (manages_station && !beginSavedStation(millis())) {
    strcpy(reply, "Err: failed to reset WiFi station protocol");
    _start_retryable = true;
    return false;
  }
  _mode = MODE_CONNECTING;
  if (!manages_station) {
    strcpy(reply, "WebConfig waiting for WiFi owner; use 'get webui' for its IP");
    return true;
  }
  snprintf(reply, 160, "WebConfig connecting to '%s'; use 'get webui' for its IP", _wifi_ssid);
  return true;
}

bool WebConfigServer::requestStart(bool force_ap, char reply[], SetupWiFiAccess access) {
  _start_retryable = false;
  if (
#if defined(NETWORK_PREFER_ETHERNET)
      force_ap &&
#endif
      mesh::wireless::control().backgroundBlocked(mesh::wireless::WiFi)) {
    _start_mode = MODE_OFF;
    strcpy(reply, "Error: WiFi disabled; use set wifi on or set 2.4ghz on");
    return false;
  }
  if ((force_ap
#if !defined(NETWORK_PREFER_ETHERNET)
       || !_wifi_ssid[0]
#endif
      )
      && !mesh::wifi::accessPointCompatibleWithLongRange()) {
    _start_mode = MODE_OFF;
    strcpy(reply, "Error: stop ESP-NOW before starting a setup AP");
    return false;
  }
  const Mode requested = force_ap ? MODE_SETUP : MODE_CONNECTING;
  if (!_stopping) {
    if (force_ap ? startSetupMode(reply, access) : startAutoMode(reply)) {
      _start_mode = MODE_OFF;
      _start_retry_at = 0;
      _start_retry_delay = 5000;
      return true;
    }
    if (!_start_retryable) {
      _start_mode = MODE_OFF;
      return false;
    }
  }
  _start_mode = requested;
  _start_access = access;
  _start_retry_at = WebConfigBatch::scheduleAt(millis(), _start_retry_delay);
  if (_start_retry_delay < 60000) _start_retry_delay *= 2;
  if (_start_retry_delay > 60000) _start_retry_delay = 60000;
  strcpy(reply, "OK - WebConfig start pending; retrying automatically");
  return true;
}

void WebConfigServer::requestRestart() {
  if (!isRunning() && !isStartPending()) return;
  requestStop();
  _start_mode = MODE_CONNECTING;
  _start_retry_delay = 5000;
  _start_retry_at = WebConfigBatch::scheduleAt(millis(), 1000);
}

void WebConfigServer::serviceStartRetry(uint32_t now) {
  if (!isStartPending() || _stopping
      || !WebConfigBatch::deadlineReached(now, _start_retry_at)) return;
  char reply[160];
  requestStart(_start_mode == MODE_SETUP, reply, _start_access);
  mesh::usbDebugPort().println(reply);
}

bool WebConfigServer::prepareStationOwner() {
  if (_stopping) return false;
  updateWiFiOwnership(false);
  if (_mode != MODE_SETUP) return true;
  // Only startAutoMode's saved-network fallback is relinquished. A manual
  // setup AP never sets this flag, even when saved credentials exist.
  if (!_retry_saved_wifi_in_setup || WiFi.softAPgetStationNum() != 0) return false;
  const auto busy = [this]() {
    WCLock lock(_mux);
    return handlerRefCount() != 0 || _batch_state == BATCH_PENDING
        || _setup_wifi_handoff_pending || _reboot_at
        || (_terminal && (_terminal->running || _terminal->queue.pending))
        || (_room_mailbox && (_room_mailbox->state() == mesh::RoomWebMailbox::State::Pending
            || _room_mailbox->state() == mesh::RoomWebMailbox::State::Running));
  };
  if (busy()) return false;
  // Prevent an accepted OTA upload from racing the AP-to-STA transition.
  mesh::esp32::managementPassword::ChangeGuard handoff;
  if (!handoff.acquired()) return false;
  detachRoutes();
  if (busy()) {
    attachRoutes();
    return false;
  }
  WiFi.softAPdisconnect(true);
  if ((WiFi.getMode() & WIFI_AP) || !WiFi.mode(WIFI_STA)
      || mesh::wifi::applyProtocolMask(WIFI_IF_STA) != ESP_OK) {
    attachRoutes();
    return false;
  }
  if (_dns) {
    _dns->stop();
    delete _dns;
    _dns = NULL;
  }
  _was_setup_ap = false;
  _initial_setup = false;
  _setup_provisioning_privilege = false;
  _setup_started_at = 0;
  _retry_saved_wifi_in_setup = false;
  _mode = MODE_CONNECTING;
  attachRoutes();
  mesh::usbDebugPort().println("WebConfig: station owner resumed; waiting for saved WiFi");
  return true;
}

bool WebConfigServer::createServer() {
  // Delayed saved-network joins reach here without startLanMode(). Publish
  // the committed admin credential before HTTP handlers can accept logins.
  initializeManagementPassword();
  if (_host == NULL) {
    _host = new AsyncWebServer(80);
    _server = _host;
    registerRoutes();
  } else {
    _server = _host;
  }
  // iOS caches plain-HTTP GETs aggressively (keyed by URL, surviving even a
  // device reflash behind the same IP), which poisons /api/config/result and
  // friends with stale responses from earlier sessions. Forbid caching on
  // every response; the HTML is small enough to refetch per visit.
  static bool cache_header_added = false;
  if (!cache_header_added) {
    DefaultHeaders::Instance().addHeader("Cache-Control", "no-store");
    cache_header_added = true;
  }
  attachRoutes();
  _server->begin();
  if (_server->state() == LISTEN) return true;
  // bind/listen failed: AsyncTCP's begin() gives no other signal.
  detachRoutes();
  _server->end();
  return false;
}

void WebConfigServer::requestStop() {
  _start_mode = MODE_OFF;
  _start_retry_at = 0;
  _start_retry_delay = 5000;
  if (_mode == MODE_OFF && !_stopping) return;
  detachRoutes();
  if (_server) _server->end();
  if (_dns) _dns->stop();
  _mode = MODE_OFF;
  _stopping = true;
  _stop_warn_at = WebConfigBatch::scheduleAt(millis(), STOP_WARN_MS);
  _stop_warned = false;
}

bool WebConfigServer::stopForOTA(char reply[]) {
  _start_mode = MODE_OFF;
  _start_retry_at = 0;
  if (!isRunning() && !isStopping()) return true;
  // Keep a STA interface alive while removing our setup AP. Switching the
  // last interface off and immediately creating the OTA AP races ESP32 netif
  // teardown. A connected station keeps its address throughout the handoff.
  if (_was_setup_ap && !WiFi.enableSTA(true)) {
    strcpy(reply, "ERR: could not prepare WiFi for OTA");
    return false;
  }
  _keep_wifi_on_stop = true;
  requestStop(); // Detaches routes and releases port 80 synchronously.
  if (_was_setup_ap) {
    WiFi.softAPdisconnect(true);
    // Arduino 2.x can return false even when enableAP(false) succeeded.
    // Check the resulting mode instead of that return value.
    if (WiFi.getMode() & WIFI_AP) {
      strcpy(reply, "ERR: WebConfig stopped; WiFi AP handoff failed");
      return false;
    }
    _was_setup_ap = false;
  }
  strcpy(reply, "WebConfig stopped");
  return true;
}

void WebConfigServer::finalizeTeardown() {
  closeTerminal();
  delete _room_mailbox;
  _room_mailbox = nullptr;
  // Async requests keep a pointer to their server until disconnect. Retain the
  // listener and route table for the firmware lifetime; only detach and reclaim
  // the per-session state.
  _server = NULL;
  delete _dns;
  _dns = NULL;
  const bool was_setup_ap = _was_setup_ap;
  if (was_setup_ap && !_keep_wifi_on_stop) {
    WiFi.softAPdisconnect(true);
    // Nothing else owns WiFi when we raised the AP: either the node is
    // unconfigured, or `start webconfig ap` required the bridge stopped.
    if (_wifi_ssid[0] == 0 || _owns_wifi) {
      stopOwnedWiFiRadio();
    } else {
      WiFi.mode(WIFI_STA);
    }
  }
  if (_owns_wifi && !was_setup_ap && !_keep_wifi_on_stop) {
    stopOwnedWiFiRadio();
  }
  _was_setup_ap = false;
  _keep_wifi_on_stop = false;
  _initial_setup = false;
  _setup_provisioning_privilege = false;
  _ap_auth_generation = _ap_rekey_generation = _ap_rekey_after = _ap_rekey_deadline = 0;
  _setup_started_at = 0;
  _stopping = false;
  _stop_warn_at = 0;
  _stop_warned = false;
  _connect_deadline = 0;
  _retry_saved_wifi_in_setup = false;
  _setup_reconnect_in_progress = false;
  _setup_reconnect_deadline = 0;
  _reboot_at = 0;
  _batch_state = BATCH_IDLE;
  _batch_next = 0;
  _batch_reboot_armed = false;
  _setup_wifi_handoff_pending = false;
  _setup_wifi_handoff_deadline = 0;
  _setup_wifi_handoff_ip[0] = 0;
  _batch_kind = BATCH_CONFIG;
  _admin_pwd_set = false;
  {
    WCLock lock(_mux);
    clearSessionLocked();
    _login.clear();
    memset(_batch_owner_token, 0, sizeof(_batch_owner_token));
    _batch_reauth_required = false;
    _batch_reauth_delivered = false;
    _batch_reauth_until = 0;
  }
  _stats_json[0] = 0;
  _board_cmds = 0;
  _board_cmds_probed = false;
  _network_activity_until = 0;
  mesh::wifi::coordinator().setStationLease(
      mesh::wifi::StationOwner::WebConfig, false);
  mesh::wifi::coordinator().setAccessPointLease(
      mesh::wifi::AccessPointOwner::WebConfigSetup, false);
  if (_cb) _cb->onWebConfigStopped();
}

void WebConfigServer::probeBoardCommands() {
  char command[48], reply[160];
  uint8_t mask = 0;
  for (size_t i = 0; i < WC_BOARD_CMD_COUNT; ++i) {
    snprintf(command, sizeof(command), "get %s", WC_BOARD_CMDS[i]);
    reply[0] = 0;
    _cb->execCommand(command, reply);
    if (reply[0] == '>') mask |= static_cast<uint8_t>(1U << i);
  }
  WCLock lock(_mux);
  _board_cmds = mask;
  _board_cmds_probed = true;
}

void WebConfigServer::serviceSetupPassword(uint32_t now) {
  if (_mode != MODE_SETUP || _stopping) return;
  mesh::esp32::managementPassword::Snapshot credential;
  if (!mesh::esp32::managementPassword::snapshot(credential)) return;
  {
    WCLock lock(_mux);
    if (credential.generation == _ap_auth_generation || _reboot_at) return;
    if (_ap_rekey_generation != credential.generation) {
      _ap_rekey_generation = credential.generation;
      _ap_rekey_after = WebConfigBatch::scheduleAt(now, 3000);
      _ap_rekey_deadline = WebConfigBatch::scheduleAt(now, 30000);
    }
    if (_batch_state == BATCH_PENDING || handlerRefCount() != 0) return;
    if (_batch_reauth_required && !_batch_reauth_delivered
        && !WebConfigBatch::deadlineReached(now, _ap_rekey_deadline)) return;
    if (!WebConfigBatch::deadlineReached(now, _ap_rekey_after)) return;
  }
  // Reserve outside the password callback: it already owns a ChangeGuard.
  // AP restart and an accepted OTA upload must never race one another.
  mesh::esp32::managementPassword::ChangeGuard rekey;
  if (!rekey.acquired()
      || !mesh::esp32::managementPassword::snapshot(credential)) return;
  const bool eligible = mesh::esp32::managementPassword::apPasswordEligible(credential.password);
  if ((_setup_access == SetupWiFiAccess::Protected && !eligible)
      || (_setup_access == SetupWiFiAccess::Open && !credential.password[0])) {
    requestStop();
    return;
  }
  const char* password = _setup_access != SetupWiFiAccess::Open && eligible ? credential.password : nullptr;
  const bool ready = mesh::wifi::startAccessPoint(_ap_ssid, true, password);
  WCLock lock(_mux);
  if (ready) {
    _ap_auth_generation = credential.generation;
    _ap_rekey_generation = _ap_rekey_after = _ap_rekey_deadline = 0;
    if (!password) _setup_provisioning_privilege = false;
  } else {
    // An early SDK failure can leave the previous AP and its obsolete key live.
    // Fail closed while retaining STA/the shared radio for the bounded retry.
    WiFi.softAPdisconnect(true);
    _ap_rekey_after = WebConfigBatch::scheduleAt(now, 5000);
    mesh::usbDebugPort().println("WebConfig: AP password restart failed; retrying");
  }
}

void WebConfigServer::tick(uint32_t now) {
  mesh::wifi::coordinator().setStationLease(
      mesh::wifi::StationOwner::WebConfig,
      (_mode != MODE_OFF || _stopping) && _owns_wifi);
  mesh::wifi::coordinator().setAccessPointLease(
      mesh::wifi::AccessPointOwner::WebConfigSetup,
      _mode == MODE_SETUP && !_stopping);
  serviceSetupPassword(now);
  if (_stopping) {
    uint32_t refs = handlerRefCount();
    switch (WebConfigBatch::stopStep(refs, _stop_warned, _stop_warn_at, now)) {
      case WebConfigBatch::StopAction::Finalize:
        finalizeTeardown();
        break;
      case WebConfigBatch::StopAction::Warn:
        _stop_warned = true;
        mesh::usbDebugPort().printf(
            "WC: stop waiting for %lu handler(s); retaining session safely\n",
            (unsigned long)refs);
        break;
      case WebConfigBatch::StopAction::Wait:
        break;
    }
    return;
  }
  serviceStartRetry(now);
  if (_mode == MODE_OFF) return;
  {
    WCLock lock(_mux);
    // A challenge can be issued by the HTTP task after tick() sampled now.
    _login.expire(millis());
  }

  if (!_board_cmds_probed) probeBoardCommands();

  serviceTerminal(now);
  serviceRoom(now);

  // A primary ESP-NOW radio and its WiFi station cannot remain on different
  // channels. Reject a router-driven channel move (for example a CSA) and put
  // the mesh radio back on its boot channel before any reconnect work runs.
  if (!mesh::wifi::enforceStationChannel()) {
    _wifi_reconnect_tracker.noteDisconnected(now);
  }

  if (_mode == MODE_CONNECTING) {
    // A previously active MQTT worker may have stopped while the portal was
    // waiting for its link. Acquire the station with a fresh bounded attempt.
    if (_owns_wifi && !_connect_deadline && !mesh::lan::available()
#if defined(NETWORK_PREFER_ETHERNET)
        && _wifi_ssid[0] && !mesh::wireless::control().backgroundBlocked(mesh::wireless::WiFi)
#endif
        ) {
      if (!beginSavedStation(now)) {
        _connect_deadline = WebConfigBatch::scheduleAt(
            now, WebConfigBatch::kInitialWiFiConnectTimeoutMs);
      }
    }
    if (mesh::lan::available()) {
      _wifi_reconnect_tracker.noteConnected();
      _mode = MODE_LAN;
      if (!createServer()) {
        requestStop();
        return;
      }
      _connect_deadline = 0;
      _last_activity = now;
      mesh::usbDebugPort().printf(
          "WebConfig ready: http://%s/\n",
          mesh::lan::address().toString().c_str());
    } else if ((_owns_wifi || !_runtime_wifi_ownership_managed) && _connect_deadline
               && (int32_t)(now - _connect_deadline) >= 0) {
      mesh::wifi::noteStationDiagnosticPhase(mesh::wifi::ConnectionPhase::TimedOut);
      mesh::usbDebugPort().printf(
          "WebConfig: WiFi '%s' unavailable; opening setup AP\n", _wifi_ssid);
      const bool retry_saved_wifi = _wifi_ssid[0] != 0;
      // Keep the WiFi driver running while changing from STA to AP+STA.
      // Powering it off here and starting an AP immediately can race the
      // asynchronous ESP32-S3 netif teardown and make softAP() return false.
      WiFi.disconnect(false, false);
      delay(50);
      _mode = MODE_OFF;
      _connect_deadline = 0;
      char ignored[160];
      if (startSetupMode(ignored)) {
        _retry_saved_wifi_in_setup = retry_saved_wifi;
      } else if (_start_retryable) {
        // Keep automatic recovery alive if the AP netif was temporarily busy.
        _mode = MODE_CONNECTING;
        _connect_deadline = WebConfigBatch::scheduleAt(millis(), 30000);
      }
      mesh::usbDebugPort().println(ignored);
    }
    return;
  }

#if defined(NETWORK_PREFER_ETHERNET)
  // The first loss of a wired route may be the first time STA is needed.
  if (_mode == MODE_LAN && _was_wired && !mesh::lan::available() && _owns_wifi
      && _wifi_ssid[0] && !mesh::wireless::control().backgroundBlocked(mesh::wireless::WiFi)) {
    beginSavedStation(now);
  }
  _was_wired = mesh::lan::wired();
#endif
  // MQTT and companion runtimes manage their own station connection. For
  // standalone WiFi/WebUI builds, do not rely solely on ESP auto-reconnect:
  // after five minutes offline, explicitly reassert the saved credentials and
  // repeat at that interval until the router returns.
  if (_mode == MODE_LAN && _owns_wifi && _wifi_ssid[0]
#if defined(NETWORK_PREFER_ETHERNET)
      && !mesh::wireless::control().backgroundBlocked(mesh::wireless::WiFi)
#endif
      ) {
    if (mesh::lan::available()) {
      _wifi_reconnect_tracker.noteConnected();
    } else {
      _wifi_reconnect_tracker.noteDisconnected(now);
      if (_wifi_reconnect_tracker.retryDue(now)) {
        _wifi_reconnect_tracker.noteAttempt(now);
        mesh::usbDebugPort().printf(
            "WebConfig: WiFi still unavailable; retrying '%s'\n",
            _wifi_ssid);
        WiFi.mode(WIFI_STA);
        mesh::wifi::setStationAutoReconnect(true);
        WiFi.disconnect(false, false);
        mesh::wifi::beginStation(_wifi_ssid, _wifi_password);
      }
    }
  }

  // If boot occurred while the configured router was down, startAutoMode()
  // leaves a setup AP available instead of going dark. Keep that AP running,
  // but retry the saved station credentials on the same five-minute cadence.
  // A manually requested setup AP does not set this flag and is never closed
  // by a background reconnect.
  if (_mode == MODE_SETUP && _retry_saved_wifi_in_setup && _wifi_ssid[0]) {
    // An external owner (MQTT or the companion runtime) can restore the link
    // too. Promote as soon as any owner succeeds; only initiate retries here
    // when WebConfig itself owns WiFi.
    if (mesh::lan::available()) {
      if (_dns) {
        _dns->stop();
        delete _dns;
        _dns = NULL;
      }
      WiFi.softAPdisconnect(true);
      if (!WiFi.mode(WIFI_STA)
          || mesh::wifi::applyProtocolMask(WIFI_IF_STA) != ESP_OK) return;
      mesh::wifi::setStationAutoReconnect(true);
      _was_setup_ap = false;
      _initial_setup = false;
      _setup_started_at = 0;
      _retry_saved_wifi_in_setup = false;
      _setup_reconnect_in_progress = false;
      _setup_reconnect_deadline = 0;
      _wifi_reconnect_tracker.noteConnected();
      _mode = MODE_LAN;
      _last_activity = now;
      mesh::usbDebugPort().printf(
          "WebConfig: LAN recovered; ready at http://%s/\n",
          mesh::lan::address().toString().c_str());
    } else if (_owns_wifi && _setup_reconnect_in_progress
               && (int32_t)(now - _setup_reconnect_deadline) >= 0) {
      mesh::wifi::noteStationDiagnosticPhase(mesh::wifi::ConnectionPhase::TimedOut);
      WiFi.disconnect(false, false);
      _setup_reconnect_in_progress = false;
      _setup_reconnect_deadline = 0;
      mesh::usbDebugPort().println(
          "WebConfig: saved WiFi still unavailable; setup AP remains active");
    } else if (_owns_wifi && !_setup_reconnect_in_progress
               && _wifi_reconnect_tracker.retryDue(now)) {
      _wifi_reconnect_tracker.noteAttempt(now);
      _setup_reconnect_in_progress = true;
      _setup_reconnect_deadline = WebConfigBatch::setupWiFiConnectDeadline(now);
      mesh::usbDebugPort().printf(
          "WebConfig: retrying saved WiFi '%s'\n", _wifi_ssid);
      mesh::wifi::beginStation(_wifi_ssid, _wifi_password);
    }
  }

  if (_dns) _dns->processNextRequest();

  if (_setup_wifi_handoff_pending) serviceSetupWiFiHandoff(now);
  if (_batch_state == BATCH_PENDING && !_setup_wifi_handoff_pending) {
    drainBatch(now);
  }

  if (WebConfigBatch::rebootDue(_reboot_at, now)) {
    // rebootNow() can return when its pre-reboot persistence flush fails.
    // Consume this request first so a full filesystem cannot turn tick() into
    // a tight loop of repeated flush attempts.
    _reboot_at = 0;
    mesh::usbDebugPort().printf(
        "WC: rebooting now (%s)\n",
        _batch_reboot_armed ? "confirmed" : "fallback");
    _cb->rebootNow();
  }

  if ((int32_t)(_diag_until - now) > 0 && (now - _diag_last) >= 1000) {
    _diag_last = now;
    mesh::usbDebugPort().printf(
        "WC: diag sta=%d heap=%u batch=%d/%d state=%d\n",
        (int)WiFi.softAPgetStationNum(), (unsigned)ESP.getFreeHeap(),
        (int)_batch_next, (int)_batch_count, (int)_batch_state);
  }

  // Refresh the stats snapshot only while a client is actually polling.
  if (_stats_wanted_until && (int32_t)(_stats_wanted_until - now) > 0 &&
      (now - _stats_built_at) >= 2000) {
    WCLock lock(_mux);
    _cb->buildStatsJson(_stats_json, sizeof(_stats_json));
    _stats_built_at = now;
  }

  // A FULL image with no saved SSID gets one absolute setup window per boot.
  // Browser activity and an attached station cannot extend it. requestStop()
  // tears down the AP and finalizeTeardown() powers WiFi fully off; the saved
  // bridge/output preference is deliberately left unchanged for the next boot.
  // A retry can finish starting the AP after this tick's timestamp.
  if (WebConfigBatch::unconfiguredSetupWindowExpired(
          _mode == MODE_SETUP, _wifi_ssid[0] != 0, millis(),
          _setup_started_at,
          (uint32_t)WEBCONFIG_UNCONFIGURED_SETUP_TIMEOUT_MS)) {
    mesh::usbDebugPort().printf(
        "WebConfig: WiFi still unconfigured after %lu minutes; powering off until reboot or explicit restart\n",
        (unsigned long)((uint32_t)WEBCONFIG_UNCONFIGURED_SETUP_TIMEOUT_MS / 60000UL));
    requestStop();
    return;
  }

  // Idle timeout: only the setup AP auto-stops (a deployed node must not be
  // left broadcasting an open AP). LAN mode runs until `stop webconfig`.
  if (_mode == MODE_SETUP && WiFi.softAPgetStationNum() == 0) {
    // The HTTP task can record activity during this tick. Read its timestamp
    // first so a fresh request cannot look like a full millis() rollover.
    const uint32_t last_activity = _last_activity;
    if (millis() - last_activity <= WEBCONFIG_AP_IDLE_TIMEOUT_MS) return;
    if (_retry_saved_wifi_in_setup && _wifi_ssid[0]) {
      // Close the open AP, but keep the WebConfig object alive in LAN mode so
      // its (or an external owner's) saved-network retries continue forever.
      // The listener becomes reachable again as soon as the router returns.
      if (_dns) {
        _dns->stop();
        delete _dns;
        _dns = NULL;
      }
      WiFi.softAPdisconnect(true);
      if (!WiFi.mode(WIFI_STA)
          || mesh::wifi::applyProtocolMask(WIFI_IF_STA) != ESP_OK) return;
      mesh::wifi::setStationAutoReconnect(true);
      _was_setup_ap = false;
      _initial_setup = false;
      _setup_started_at = 0;
      _retry_saved_wifi_in_setup = false;
      _setup_reconnect_in_progress = false;
      _setup_reconnect_deadline = 0;
      _mode = MODE_LAN;
      _last_activity = now;
      mesh::usbDebugPort().println(
          "WebConfig: setup AP idle; saved WiFi recovery continues");
    } else {
      requestStop();
    }
  }
}

void WebConfigServer::finishBatch(uint32_t now) {
  WCLock lock(_mux);
  _batch_state = BATCH_DONE;
  if (_batch_reauth_required) {
    _batch_reauth_until = WebConfigBatch::scheduleAt(
        now, WebConfigBatch::kReauthReceiptMs);
  }
  const uint32_t reboot_at =
      WebConfigBatch::finishRebootAt(_batch_reboot, _batch_all_ok, now);
  if (reboot_at != 0) {
    // Fallback only: a successful result read replaces this with the shorter
    // confirmation delay. Failed batches remain available for correction.
    _reboot_at = reboot_at;
  }
}

void WebConfigServer::serviceSetupWiFiHandoff(uint32_t now) {
  if (!_setup_wifi_handoff_pending) return;

  IPAddress station_ip = WiFi.localIP();
  if (mesh::wifi::stationStatus() == WL_CONNECTED && static_cast<uint32_t>(station_ip) != 0) {
    char ip[16];
    snprintf(ip, sizeof(ip), "%s", station_ip.toString().c_str());
    {
      WCLock lock(_mux);
      if (!_setup_wifi_handoff_pending) return;
      strncpy(_setup_wifi_handoff_ip, ip,
              sizeof(_setup_wifi_handoff_ip) - 1);
      _setup_wifi_handoff_ip[sizeof(_setup_wifi_handoff_ip) - 1] = 0;
      _setup_wifi_handoff_pending = false;
      _setup_wifi_handoff_deadline = 0;
    }
    mesh::usbDebugPort().printf(
        "WebConfig: joined '%s' at %s; waiting for browser handoff\n",
        _wifi_ssid, ip);
    finishBatch(now);
    return;
  }

  if (!WebConfigBatch::deadlineReached(now, _setup_wifi_handoff_deadline)) {
    return;
  }

  mesh::wifi::noteStationDiagnosticPhase(mesh::wifi::ConnectionPhase::TimedOut);
  WiFi.disconnect(false, false);  // stop STA attempt; leave the setup AP up
  {
    WCLock lock(_mux);
    if (!_setup_wifi_handoff_pending) return;
    for (int i = _batch_count - 1; i >= 0; i--) {
      if (strcmp(_batch[i].key, "wifi.ssid") == 0
          || strcmp(_batch[i].key, "wifi.pwd") == 0) {
        snprintf(_batch[i].reply, sizeof(_batch[i].reply),
                 "Error: could not join WiFi '%s'; setup AP remains active",
                 _wifi_ssid);
        break;
      }
    }
    _batch_all_ok = false;
    _setup_wifi_handoff_pending = false;
    _setup_wifi_handoff_deadline = 0;
    _setup_wifi_handoff_ip[0] = 0;
  }
  mesh::usbDebugPort().printf(
      "WebConfig: could not join '%s'; setup AP remains active\n",
      _wifi_ssid);
  finishBatch(now);
}

void WebConfigServer::drainBatch(uint32_t now) {
  // One command per call, spaced out. Each `set` persists prefs with a flash
  // write, and flash writes stall the WiFi task (flash cache off); running a
  // whole batch back-to-back starves the softAP of beacons long enough for
  // clients (iPhones especially) to drop off mid-save.
  if (_batch_next == 0) {
    WCLock prefs_lock(_mux);
    mesh::esp32::managementPassword::Snapshot credential;
    if (!mesh::esp32::managementPassword::snapshot(credential)
        || credential.generation != _batch_auth_generation) {
      cancelStaleBatchLocked(now);
      return;
    }
    _cb->onConfigBatchStart();
    _batch_started = true;
  } else if (WebConfigBatch::drainMustWait(_batch_next, _batch_count,
                                            now, _batch_last_cmd)) {
    return;  // let the WiFi task breathe between flash writes
  }
  if (_batch_next < _batch_count) {
    WCLock prefs_lock(_mux);
    mesh::esp32::managementPassword::Snapshot credential;
    if (!mesh::esp32::managementPassword::snapshot(credential)
        || credential.generation != _batch_auth_generation) {
      cancelStaleBatchLocked(now);
      return;
    }
    BatchEntry& e = _batch[_batch_next++];
    const bool password_command = _batch_kind == BATCH_CLI
        ? wcCliEchoesSecret(e.cmd) : wcIsAdminPasswordKey(e.key);
    char requested_password[16] = {};
    if (password_command) {
      strncpy(requested_password, e.cmd + strlen("password "),
              sizeof(requested_password) - 1);
    }
    e.reply[0] = 0;
    uint32_t t0 = millis();
    if (_batch_kind == BATCH_CLI) {
      if (wcIsDeferredReboot(e.cmd)) {
        strcpy(e.reply, "OK - reboot queued");
      } else {
        _cb->execAdminCommand(e.cmd, e.reply);
      }
      if (e.reply[0] == 0) strcpy(e.reply, "(no reply)");
      const bool set_admin_pwd = wcCliEchoesSecret(e.cmd);
      if (set_admin_pwd && WebConfigBatch::cliPasswordChanged(e.reply)) {
        strcpy(e.reply, "OK");
        _admin_pwd_set = true;
      }
      if (WebConfigBatch::cliReplyGatesReboot(e.cmd)) {
        _batch_all_ok = WebConfigBatch::nextAllOk(
            _batch_all_ok, WebConfigBatch::cliWriteSucceeded(e.reply));
      }
    } else {
      const bool admin_pwd = wcIsAdminPasswordKey(e.key);
      const char* value = admin_pwd ? e.cmd + strlen("password ")
                                    : e.cmd + strlen("set ") + strlen(e.key) + 1;
      if (_standalone_wifi && strcmp(e.key, "wifi.ssid") == 0) {
      if (!value[0] || strlen(value) >= sizeof(_wifi_ssid)) {
        strcpy(e.reply, "Error: WiFi SSID must be 1-31 characters");
      } else {
        strncpy(_wifi_ssid, value, sizeof(_wifi_ssid) - 1);
        _wifi_ssid[sizeof(_wifi_ssid) - 1] = 0;
        _standalone_wifi_dirty = true;
        strcpy(e.reply, "OK");
      }
    } else if (_standalone_wifi && strcmp(e.key, "wifi.pwd") == 0) {
      if (!mesh::cli::standaloneWiFiPasswordValid(value)) {
        strcpy(e.reply,
               "Error: WiFi password must be 0-63 characters or 64 hex characters");
      } else {
        strncpy(_wifi_password, value, sizeof(_wifi_password) - 1);
        _wifi_password[sizeof(_wifi_password) - 1] = 0;
        _standalone_wifi_dirty = true;
        strcpy(e.reply, "OK");
      }
    } else if (_standalone_wifi && strcmp(e.key, "wifi.powersave") == 0) {
      if (strcmp(value, "min") == 0) _wifi_power_save = 0;
      else if (strcmp(value, "none") == 0
               && bluetoothWiFiCoexistenceRequired()) {
        strcpy(e.reply,
               "Error: power save none is unavailable while Bluetooth is active");
      } else if (strcmp(value, "none") == 0) _wifi_power_save = 1;
      else if (strcmp(value, "max") == 0
               && mesh::wifi::kPrimaryEspNowRadio) {
        strcpy(e.reply,
               "Error: power save max is unavailable while ESP-NOW is the primary radio");
      } else if (strcmp(value, "max") == 0) _wifi_power_save = 2;
      else strcpy(e.reply, "Error: must be none, min, or max");
      if (e.reply[0] == 0) {
        _standalone_wifi_dirty = true;
        strcpy(e.reply, "OK");
      }
    } else {
      _cb->execCommand(e.cmd, e.reply);
      // Mask only a confirmed save. An error must remain visible and prevent
      // the batch from rebooting into settings that may not have persisted.
      if (admin_pwd && WebConfigBatch::cliPasswordChanged(e.reply)) {
        strcpy(e.reply, "OK");
        _admin_pwd_set = true;
      } else if (admin_pwd && e.reply[0] == 0) {
        strcpy(e.reply, "Error: password save was not confirmed");
      }
      // Keep the response snapshot current after MQTT/companion CLI handlers
      // persist a WiFi field. The browser can then soft-reload without a stale
      // value even before the requested reboot happens.
      if (strncmp(e.reply, "OK", 2) == 0 && strcmp(e.key, "wifi.ssid") == 0) {
        strncpy(_wifi_ssid, value, sizeof(_wifi_ssid) - 1);
        _wifi_ssid[sizeof(_wifi_ssid) - 1] = 0;
      } else if (strncmp(e.reply, "OK", 2) == 0 && strcmp(e.key, "wifi.pwd") == 0) {
        strncpy(_wifi_password, value, sizeof(_wifi_password) - 1);
        _wifi_password[sizeof(_wifi_password) - 1] = 0;
      } else if (strncmp(e.reply, "OK", 2) == 0 && strcmp(e.key, "wifi.powersave") == 0) {
        _wifi_power_save = strcmp(value, "max") == 0 ? 2 : strcmp(value, "min") == 0 ? 0 : 1;
      }
      }
      if (e.reply[0] == 0) strcpy(e.reply, "OK");
      _batch_all_ok = WebConfigBatch::nextAllOk(
          _batch_all_ok, strncmp(e.reply, "OK", 2) == 0);
    }
    mesh::esp32::managementPassword::Snapshot committed;
    const bool have_committed = mesh::esp32::managementPassword::snapshot(committed);
    if (!have_committed
        || committed.generation != _batch_auth_generation) {
      if (have_committed && password_command && WebConfigBatch::cliPasswordChanged(e.reply)
          && fixedTimeEquals(committed.password, requested_password,
                             sizeof(committed.password))) {
        // This accepted batch changed its own credential. Keep only a scoped
        // receipt capability; the old cookie no longer authorizes any API.
        _batch_auth_generation = committed.generation;
        _batch_reauth_required = true;
        _batch_reauth_until = WebConfigBatch::scheduleAt(
            millis(), WebConfigBatch::kReauthReceiptMs);
        clearSessionLocked();
      } else {
        memset(requested_password, 0, sizeof(requested_password));
        cancelStaleBatchLocked(now);
        return;
      }
    }
    memset(requested_password, 0, sizeof(requested_password));
    _batch_last_cmd = millis();
    // Config entries are named by their (non-secret) key. A CLI command is
    // deliberately not logged: the operator can see what they typed, and a
    // `set wifi.pwd` or `password` from the terminal must not reach the serial
    // log, which is a different audience from the browser session.
    if (_batch_kind == BATCH_CLI) {
      mesh::usbDebugPort().printf(
          "WC: cli %d/%d took %lums\n", (int)_batch_next,
          (int)_batch_count, (unsigned long)(_batch_last_cmd - t0));
    } else {
      mesh::usbDebugPort().printf(
          "WC: cmd %d/%d '%s' took %lums\n", (int)_batch_next,
          (int)_batch_count, e.key,
          (unsigned long)(_batch_last_cmd - t0));
    }
    if (!WebConfigBatch::drainFinished(_batch_next, _batch_count)) {
      return;  // more commands next tick
    }
  }
  if (_standalone_wifi_dirty) {
    _standalone_wifi_dirty = false;
    if (!saveStandaloneWiFi(_wifi_ssid, _wifi_password, _wifi_power_save)) {
      // Cached edits must not be used by a later portal station attempt after
      // a failed save. Reload the committed pair, or clear a blocked partial one.
      reloadStandaloneWiFi();
      // Attribute the persistence failure to the last WiFi field so it is
      // visible beside a concrete input in the UI.
      for (int i = _batch_count - 1; i >= 0; i--) {
        if (strncmp(_batch[i].key, "wifi.", 5) == 0) {
          strcpy(_batch[i].reply, "Error: failed to save WiFi settings");
          break;
        }
      }
      _batch_all_ok = false;
    }
  }
  {
    WCLock prefs_lock(_mux);
    _cb->onConfigBatchEnd();
    _batch_started = false;
  }

  bool wifi_credentials_changed = false;
  bool espnow_channel_changed = false;
  for (int i = 0; i < _batch_count; i++) {
    if (strcmp(_batch[i].key, "wifi.ssid") == 0
        || strcmp(_batch[i].key, "wifi.pwd") == 0) {
      wifi_credentials_changed = true;
    } else if (wcIsEspNowChannelKey(_batch[i].key)) {
      espnow_channel_changed = true;
    }
  }
  if (WebConfigBatch::shouldStartSetupWiFiHandoff(
          _mode == MODE_SETUP, _batch_reboot, _batch_all_ok,
          wifi_credentials_changed, _wifi_ssid[0] != 0,
          espnow_channel_changed)) {
    {
      WCLock lock(_mux);
      _setup_wifi_handoff_pending = true;
      _setup_wifi_handoff_deadline =
          WebConfigBatch::setupWiFiConnectDeadline(now);
      _setup_wifi_handoff_ip[0] = 0;
    }
    // AP+STA keeps the captive page reachable while DHCP assigns the address
    // that will be shown to the operator before the setup AP is shut down.
    WiFi.mode(WIFI_AP_STA);
    WiFi.setAutoReconnect(false);
    mesh::usbDebugPort().printf(
        "WebConfig: testing saved WiFi '%s' before reboot\n", _wifi_ssid);
    mesh::wifi::beginStation(_wifi_ssid, _wifi_password);
    return;
  }
  finishBatch(now);
}

// ---------------------------------------------------------------------------
// Routes / auth
// ---------------------------------------------------------------------------

// Diagnostic trace of every request that reaches the server (async_tcp task).
// Distinguishes "client stopped sending" from "server stopped accepting" when
// a save's confirmation polls go missing on hardware.
static void wcLogReq(AsyncWebServerRequest* r) {
  mesh::usbDebugPort().printf(
      "WC: http %s %s\n", r->methodToString(), r->url().c_str());
}

void WebConfigServer::attachRoutes() {
  portENTER_CRITICAL(&s_wc_route_mux);
  _active = this;
  portEXIT_CRITICAL(&s_wc_route_mux);
}

void WebConfigServer::detachRoutes() {
  portENTER_CRITICAL(&s_wc_route_mux);
  if (_active == this) _active = NULL;
  portEXIT_CRITICAL(&s_wc_route_mux);
}

uint32_t WebConfigServer::handlerRefCount() const {
  portENTER_CRITICAL(&s_wc_route_mux);
  uint32_t refs = _handler_refs;
  portEXIT_CRITICAL(&s_wc_route_mux);
  return refs;
}

void WebConfigServer::dispatchRequest(AsyncWebServerRequest* req,
                                      RequestHandler handler) {
  wcLogReq(req);
  WebConfigServer* target = NULL;
  portENTER_CRITICAL(&s_wc_route_mux);
  if (_active != NULL) {
    target = _active;
    target->_handler_refs++;
  }
  portEXIT_CRITICAL(&s_wc_route_mux);

  if (target == NULL) {
    req->send(503, "application/json", "{\"error\":\"webconfig stopped\"}");
    return;
  }

  (target->*handler)(req);

  portENTER_CRITICAL(&s_wc_route_mux);
  if (target->_handler_refs > 0) target->_handler_refs--;
  portEXIT_CRITICAL(&s_wc_route_mux);
}

void WebConfigServer::registerRoutes() {
  _server->on("/room", HTTP_GET, [](AsyncWebServerRequest* r) {
    dispatchRequest(r, &WebConfigServer::handleRoomPage);
  });
  _server->on("/api/room/result", HTTP_POST, [](AsyncWebServerRequest* r) {
    dispatchRequest(r, &WebConfigServer::handleRoomResult);
  });
  _server->on("/api/room", HTTP_POST, [](AsyncWebServerRequest* r) {
    dispatchRequest(r, &WebConfigServer::handleRoomPost);
  }, NULL, collectBody);
  _server->on("/ui", HTTP_GET, [](AsyncWebServerRequest* r) {
    dispatchRequest(r, &WebConfigServer::handleUi);
  });
  _server->on("/", HTTP_GET, [](AsyncWebServerRequest* r) {
    dispatchRequest(r, &WebConfigServer::handleRoot);
  });
  _server->on("/api/status", HTTP_GET, [](AsyncWebServerRequest* r) {
    dispatchRequest(r, &WebConfigServer::handleStatus);
  });
  _server->on("/api/presets", HTTP_GET, [](AsyncWebServerRequest* r) {
    dispatchRequest(r, &WebConfigServer::handlePresets);
  });
  _server->on("/api/login", HTTP_GET | HTTP_POST, [](AsyncWebServerRequest* r) {
    dispatchRequest(r, &WebConfigServer::handleLogin);
  },
              NULL, collectBody);
  _server->on("/api/admin-password/reveal", HTTP_GET, [](AsyncWebServerRequest* r) {
    dispatchRequest(r, &WebConfigServer::handleAdminPasswordReveal);
  });
  _server->on("/api/logout", HTTP_POST, [](AsyncWebServerRequest* r) {
    dispatchRequest(r, &WebConfigServer::handleLogout);
  });
  // NB: plain-string routes match sub-paths too ("/api/config" matches
  // "/api/config/result") and handlers run in registration order, so the more
  // specific route MUST be registered first or it never fires. This was why
  // save confirmations were lost: result polls were answered with config JSON.
  _server->on("/api/config/result", HTTP_GET, [](AsyncWebServerRequest* r) {
    dispatchRequest(r, &WebConfigServer::handleConfigResult);
  });
  _server->on("/api/config", HTTP_GET, [](AsyncWebServerRequest* r) {
    dispatchRequest(r, &WebConfigServer::handleConfigGet);
  });
  _server->on("/api/config", HTTP_POST, [](AsyncWebServerRequest* r) {
    dispatchRequest(r, &WebConfigServer::handleConfigPost);
  },
              NULL, collectBody);
  _server->on("/api/cli/result", HTTP_GET, [](AsyncWebServerRequest* r) {
    dispatchRequest(r, &WebConfigServer::handleCliResult);
  });
  _server->on("/api/cli", HTTP_POST, [](AsyncWebServerRequest* r) {
    dispatchRequest(r, &WebConfigServer::handleCliPost);
  },
              NULL, collectBody);
  _server->on("/api/terminal", HTTP_GET, [](AsyncWebServerRequest* r) {
    dispatchRequest(r, &WebConfigServer::handleTerminalOutput);
  });
  _server->on("/api/terminal", HTTP_POST, [](AsyncWebServerRequest* r) {
    dispatchRequest(r, &WebConfigServer::handleTerminalPost);
  }, NULL, collectBody);
  _server->on("/api/stats", HTTP_GET, [](AsyncWebServerRequest* r) {
    dispatchRequest(r, &WebConfigServer::handleStats);
  });
  _server->on("/api/scan", HTTP_GET, [](AsyncWebServerRequest* r) {
    dispatchRequest(r, &WebConfigServer::handleScan);
  });
  _server->on("/api/reboot", HTTP_POST, [](AsyncWebServerRequest* r) {
    dispatchRequest(r, &WebConfigServer::handleReboot);
  });
  _server->on("/api/portal/exit", HTTP_POST, [](AsyncWebServerRequest* r) {
    dispatchRequest(r, &WebConfigServer::handlePortalExit);
  });
  _server->onNotFound([](AsyncWebServerRequest* r) {
    dispatchRequest(r, &WebConfigServer::handleNotFound);
  });
}

void WebConfigServer::serviceRoom(uint32_t now) {
  if (!_room_mailbox && _mux && _cb && _cb->supportsRoomService()) {
    WCLock lock(_mux);
    _room_mailbox = new (std::nothrow) mesh::RoomWebMailbox;
  }
  mesh::RoomWebMailbox* operation = nullptr;
  {
    WCLock lock(_mux);
    if (_room_mailbox && _room_mailbox->begin()) operation = _room_mailbox;
  }
  if (!operation) return;
  // Async submit/read may run here, but cannot recycle a Running operation.
  // No filesystem, room client or radio mutation runs on async_tcp.
  _cb->processRoomRequest(operation->token(), operation->sequence(), operation->input(),
                          operation->output(), mesh::RoomWebMailbox::OUTPUT_CAPACITY);
  {
    WCLock lock(_mux);
    operation->finish(now, _cb->roomRequestAuthenticated());
  }
}

static bool roomRequestIdentity(AsyncWebServerRequest* req, uint8_t (&token)[32], uint32_t& sequence) {
  if (!req || !req->hasHeader("X-Room-Token") || !req->hasHeader("X-Room-Seq")) return false;
  if (req->hasHeader("Origin")) {
    if (!req->hasHeader("Host") || req->getHeader("Origin")->value()
        != String("http://") + req->getHeader("Host")->value()) return false;
  }
  return mesh::RoomWebMailbox::decodeToken(req->getHeader("X-Room-Token")->value().c_str(), token)
      && mesh::cli::parseUnsignedIntegerStrict(req->getHeader("X-Room-Seq")->value().c_str(), sequence)
      && sequence != 0;
}

static bool webConfigClientAcceptsGzip(AsyncWebServerRequest* req) {
  return req && mesh::http::acceptsGzip(req->hasHeader("Accept-Encoding")
      ? req->getHeader("Accept-Encoding")->value().c_str() : nullptr);
}

static void webConfigRejectEncoding(AsyncWebServerRequest* req) {
  AsyncWebServerResponse* res = req->beginResponse(
      406, "text/plain", "WebConfig requires gzip support");
  res->addHeader("Vary", "Accept-Encoding");
  res->addHeader("Cache-Control", "no-store");
  req->send(res);
}

void WebConfigServer::handleRoomPage(AsyncWebServerRequest* req) {
  if (_mode == MODE_OFF || !_cb || !_cb->supportsRoomService()) { req->send(404); return; }
  _last_activity = millis();
  noteNetworkActivity();
  if (!webConfigClientAcceptsGzip(req)) { webConfigRejectEncoding(req); return; }
  size_t page_length = 0;
  const uint8_t* page = _cb->roomPageGzip(page_length);
  if (!page || !page_length) { req->send(503); return; }
  auto* response = new (std::nothrow) WebConfigPacedProgmemResponse(
      "text/html; charset=utf-8", page, page_length);
  if (!response) { req->send(503); return; }
  response->addHeader("Cache-Control", "no-store");
  response->addHeader("X-Content-Type-Options", "nosniff");
  response->addHeader("Referrer-Policy", "no-referrer");
  response->addHeader("Content-Encoding", "gzip");
  response->addHeader("Vary", "Accept-Encoding");
  req->send(response);
}

void WebConfigServer::handleRoomPost(AsyncWebServerRequest* req) {
  uint8_t token[32]; uint32_t sequence;
  if (!roomRequestIdentity(req, token, sequence)) {
    req->send(400, "application/json", "{\"error\":\"invalid room identity\"}"); return;
  }
  if (req->contentType() != "application/json" || !req->_tempObject
      || req->contentLength() == 0 || req->contentLength() > MAX_BODY) {
    req->send(400, "application/json", "{\"error\":\"invalid room body\"}"); return;
  }
  uint8_t digest[32];
  mesh::Utils::sha256(digest, sizeof(digest), (const uint8_t*)req->_tempObject, req->contentLength());
  mesh::RoomWebMailbox::Result result;
  {
    WCLock lock(_mux);
    if (!_room_mailbox || _stopping || _mode == MODE_OFF) {
      req->send(503, "application/json", "{\"error\":\"room service unavailable\"}"); return;
    }
    result = _room_mailbox->submit(token, sequence, digest, (const char*)req->_tempObject,
                                   req->contentLength(), millis());
    // Do not keep a second password/article buffer while tick parses the
    // accepted copy. The request destructor tolerates a null temporary object.
    memset(req->_tempObject, 0, req->contentLength());
    free(req->_tempObject);
    req->_tempObject = nullptr;
  }
  if (result == mesh::RoomWebMailbox::Result::Accepted) {
    _last_activity = millis();
    noteNetworkActivity();
    req->send(202, "application/json", "{\"accepted\":true}");
  } else if (result == mesh::RoomWebMailbox::Result::Busy) {
    req->send(429, "application/json", "{\"error\":\"room service busy\"}");
  } else {
    req->send(409, "application/json", "{\"error\":\"request already completed or changed; refresh to check\"}");
  }
}

void WebConfigServer::handleRoomResult(AsyncWebServerRequest* req) {
  uint8_t token[32]; uint32_t sequence;
  if (!roomRequestIdentity(req, token, sequence)) { req->send(400); return; }
  WCLock lock(_mux);
  if (!_room_mailbox || _stopping || _mode == MODE_OFF) { req->send(503); return; }
  bool pending;
  const char* result = _room_mailbox->read(token, sequence, pending);
  if (pending) req->send(202, "application/json", "{\"pending\":true}");
  else if (!result) req->send(404, "application/json", "{\"error\":\"room result unavailable; refresh to check\"}");
  else {
    String body(result);
    if (body.length() != strlen(result)) { req->send(503); return; }
    auto* response = req->beginResponse(200, "application/json", body);
    if (!response) { req->send(503); return; }
    response->addHeader("Cache-Control", "no-store");
    req->send(response);
    _room_mailbox->delivered(token, sequence);
  }
}

// Accumulate a small JSON body into request->_tempObject (freed automatically
// by the request destructor). Oversized bodies are left unbuffered and
// rejected in the completion handler.
void WebConfigServer::collectBody(AsyncWebServerRequest* req, uint8_t* data, size_t len,
                                  size_t index, size_t total) {
  if (total == 0 || total > MAX_BODY) return;
  if (index == 0) {
    req->_tempObject = malloc(total + 1);
    if (req->_tempObject) ((char*)req->_tempObject)[total] = 0;
  }
  if (req->_tempObject) memcpy((uint8_t*)req->_tempObject + index, data, len);
}

void WebConfigServer::initializeManagementPassword() {
  // Called only by loop-owned startup, after preferences have loaded. HTTP
  // authentication must never read a setter's temporary, uncommitted RAM.
  mesh::esp32::managementPassword::Snapshot current;
  if (mesh::esp32::managementPassword::snapshot(current)) return;
  NodeSnapshot node = {};
  _cb->getNodeSnapshot(node);
  mesh::esp32::managementPassword::initialize(node.admin_password);
}

void WebConfigServer::clearSessionLocked() {
  memset(_session_token, 0, sizeof(_session_token));
  _session_generation = 0;
  _session_last_seen = 0;
}

static bool webConfigCookieMatches(AsyncWebServerRequest* req, const char* expected) {
  if (!req || !expected || !expected[0] || !req->hasHeader("Cookie")) return false;
  const String& cookies = req->getHeader("Cookie")->value();
  const int idx = cookies.indexOf("wcs=");
  if (idx < 0 || (int)cookies.length() < idx + 4 + 32) return false;
  const String token = cookies.substring(idx + 4, idx + 4 + 32);
  return fixedTimeEquals(token.c_str(), expected, 32);
}

bool WebConfigServer::checkAuthLocked(AsyncWebServerRequest* req, uint32_t* generation) {
  if (_mode == MODE_SETUP) {
    // AP+STA is used for scans and saved-network recovery. A first-time setup
    // may provision a new password from the physical AP. Losing access to a
    // saved WiFi network must not grant that same password-reset privilege.
    if (!req || !req->client()
        || req->client()->localIP() != WiFi.softAPIP()) return false;
  } else if (_mode != MODE_LAN) {
    return false;
  }
  mesh::esp32::managementPassword::Snapshot current;
  if (!mesh::esp32::managementPassword::snapshot(current)) return false;
  if (generation) *generation = current.generation;
  if (_session_generation != current.generation) clearSessionLocked();
  if ((_mode == MODE_SETUP && _setup_provisioning_privilege
       && _ap_auth_generation == current.generation
       && mesh::esp32::managementPassword::apPasswordEligible(current.password))
      || current.password[0] == 0) {
    noteNetworkActivity();
    return true;
  }
  const uint32_t now = millis();
  if ((uint32_t)(now - _session_last_seen) > WEBCONFIG_SESSION_TTL_MS) {
    clearSessionLocked();
    return false;
  }
  if (!webConfigCookieMatches(req, _session_token)) return false;
  _session_last_seen = now;  // sliding expiry
  noteNetworkActivity();
  return true;
}

bool WebConfigServer::checkAuth(AsyncWebServerRequest* req) {
  _last_activity = millis();
  WCLock lock(_mux);
  return checkAuthLocked(req);
}

void WebConfigServer::beginBatchAuthorizationLocked(uint32_t generation) {
  _batch_auth_generation = generation;
  memcpy(_batch_owner_token, _session_token, sizeof(_batch_owner_token));
  _batch_reauth_required = false;
  _batch_reauth_delivered = false;
  _batch_reauth_until = 0;
  _batch_started = false;
}

void WebConfigServer::cancelStaleBatchLocked(uint32_t now) {
  while (_batch_next < _batch_count) {
    strcpy(_batch[_batch_next++].reply,
           "Error: administrator password changed; sign in again");
  }
  _batch_all_ok = false;
  _batch_reauth_required = false;
  _batch_reauth_delivered = false;
  _batch_reauth_until = 0;
  memset(_batch_owner_token, 0, sizeof(_batch_owner_token));
  if (_standalone_wifi_dirty) {
    _standalone_wifi_dirty = false;
    reloadStandaloneWiFi();
  }
  if (_batch_started) _cb->onConfigBatchEnd();
  _batch_started = false;
  _batch_state = BATCH_DONE;
  (void)now;
}

bool WebConfigServer::resultReceiptAllowedLocked(AsyncWebServerRequest* req,
    const char* reqid, BatchKind kind, uint32_t now) {
  if (_mode != MODE_SETUP && _mode != MODE_LAN) return false;
  if (!_batch_reauth_required || _batch_kind != kind || !reqid
      || strcmp(reqid, _batch_reqid) != 0 || !_batch_reauth_until
      || WebConfigBatch::deadlineReached(now, _batch_reauth_until)
      || !webConfigCookieMatches(req, _batch_owner_token)) return false;
  if (_mode == MODE_SETUP && (!req->client()
      || req->client()->localIP() != WiFi.softAPIP())) return false;
  mesh::esp32::managementPassword::Snapshot current;
  return mesh::esp32::managementPassword::snapshot(current)
      && current.generation == _batch_auth_generation;
}

// ---------------------------------------------------------------------------
// Handlers (async_tcp task - no CLI/prefs writes, no radio access)
// ---------------------------------------------------------------------------

void WebConfigServer::handleRoot(AsyncWebServerRequest* req) {
  if (_mode == MODE_OFF) { req->send(503); return; }
  _last_activity = millis();
  noteNetworkActivity();
  if (!webConfigClientAcceptsGzip(req)) { webConfigRejectEncoding(req); return; }
  if (req->hasHeader("If-None-Match") &&
      req->getHeader("If-None-Match")->value() == WEBCONFIG_HTML_ETAG) {
    req->send(304);
    return;
  }
  AsyncWebServerResponse* res =
      req->beginResponse(200, "text/html; charset=utf-8", WEBCONFIG_HTML_LOADER,
                         WEBCONFIG_HTML_LOADER_LEN);
  res->addHeader("ETag", WEBCONFIG_HTML_ETAG);
  res->addHeader("Content-Encoding", "gzip");
  res->addHeader("Vary", "Accept-Encoding");
  req->send(res);
}


void WebConfigServer::handleUi(AsyncWebServerRequest* req) {
  if (_mode == MODE_OFF) { req->send(503); return; }
  _last_activity = millis();
  noteNetworkActivity();
  if (!req->hasParam("v") ||
      req->getParam("v")->value() != WEBCONFIG_HTML_VERSION) {
    // Part URLs are immutable. Never serve a new layout under an old loader's
    // cache key; a 409 tells the loader to refresh itself first.
    AsyncWebServerResponse* res =
        req->beginResponse(409, "text/plain", "WebConfig version changed");
    res->addHeader("Cache-Control", "no-store");
    req->send(res);
    return;
  }
  if (!webConfigClientAcceptsGzip(req)) { webConfigRejectEncoding(req); return; }
  AsyncWebServerResponse* res = new WebConfigPacedProgmemResponse(
      "text/html; charset=utf-8", WEBCONFIG_HTML_GZ, WEBCONFIG_HTML_GZ_LEN);
  res->addHeader("Content-Encoding", "gzip");
  res->addHeader("Vary", "Accept-Encoding");
  res->addHeader("Cache-Control", "public, max-age=31536000, immutable");
  req->send(res);
}

void WebConfigServer::handleStatus(AsyncWebServerRequest* req) {
  if (_mode == MODE_OFF) { req->send(503); return; }
  bool authed = checkAuth(req);

  NodeSnapshot node = {};
  {
    WCLock lock(_mux);
    _cb->getNodeSnapshot(node);
  }
  const bool has_mqtt = _mqtt_prefs != NULL;

  DynamicJsonDocument doc(1024);
  doc["mode"] = (_mode == MODE_SETUP) ? "setup" : "lan";
  doc["auth"] = authed;
  doc["needs_setup"] = (_wifi_ssid[0] == 0) && !(_mode == MODE_LAN && mesh::lan::wired());
#if defined(NETWORK_PREFER_ETHERNET)
  doc["ethernet"] = _mode == MODE_LAN && wiredLanReady();
#endif
  doc["needs_password"] = _initial_setup;
  mesh::esp32::managementPassword::Snapshot credential;
  const bool have_credential = mesh::esp32::managementPassword::snapshot(credential);
  doc["password_supported"] = have_credential && credential.password[0] != 0;
  if (_mode == MODE_SETUP) {
    char joined_password[65] = {};
    const bool known = mesh::wifi::accessPointJoinPassword(
        _ap_ssid, joined_password, sizeof(joined_password));
    doc["ap_security"] = !known ? "unavailable" : joined_password[0]
        ? "admin_password" : have_credential && credential.password[0]
        ? "open_admin_login" : "open_no_password";
    memset(joined_password, 0, sizeof(joined_password));
    WCLock lock(_mux);
    doc["ap_restart_pending"] = _ap_rekey_generation != 0 && !_reboot_at;
    if (_ap_rekey_generation && !_reboot_at && _ap_rekey_after) {
      doc["ap_restart_in_ms"] = WebConfigBatch::deadlineReached(millis(), _ap_rekey_after)
          ? 1u : _ap_rekey_after - millis();
    }
  }
  doc["name"] = (const char*)node.name;
  char node_id[17];
  for (int i = 0; i < 8; i++) sprintf(&node_id[i * 2], "%02x", _pub_key[i]);
  doc["node_id"] = node_id;
  doc["fw"] = _fw_ver;
  // The page shows a trimmed version -- base + build number + channel -- and
  // pairs it with this, the way `ver` does. Both come from the same defines.
  doc["build_date"] = _build_date;
  doc["role"] = _role;
  doc["board"] = _board_name;
  uint8_t board_mask = 0;
  bool board_probed = false;
  {
    WCLock lock(_mux);
    board_mask = _board_cmds;
    board_probed = _board_cmds_probed;
  }
  if (board_probed) {
    char board_cmds[80] = {0};
    size_t used = 0;
    for (size_t i = 0; i < WC_BOARD_CMD_COUNT; ++i) {
      if ((board_mask & (1U << i)) == 0) continue;
      const int written = snprintf(board_cmds + used, sizeof(board_cmds) - used,
                                   "%s%s", used ? "," : "", WC_BOARD_CMDS[i]);
      if (written < 0 || static_cast<size_t>(written) >= sizeof(board_cmds) - used) break;
      used += static_cast<size_t>(written);
    }
    doc["board_cmds"] = board_cmds;
  }
  doc["uptime_s"] = millis() / 1000;
#ifdef WITH_MQTT_BRIDGE
  doc["runtime_slots"] = has_mqtt ? RUNTIME_MQTT_SLOTS : 0;
  doc["max_slots"] = has_mqtt ? MAX_MQTT_SLOTS : 0;
  const int active_slots = MQTTBridge::getMaxActiveSlots();
  doc["active_slots"] = has_mqtt
      ? (active_slots < RUNTIME_MQTT_SLOTS ? active_slots : RUNTIME_MQTT_SLOTS) : 0;
#else
  doc["runtime_slots"] = 0;
  doc["max_slots"] = 0;
  doc["active_slots"] = 0;
#endif
  doc["mqtt"] = has_mqtt;
#ifdef MESHCORE_USA_RADIO_PRESET
  // USA-targeted images already carry the intended regional radio defaults,
  // so first-boot setup may preserve them without forcing another selection.
  doc["radio_optional"] = true;
#else
  doc["radio_optional"] = false;
#endif
  // The fixed-layout MQTTPrefs path remains limited to 63 characters.
  // Standalone mesh-wifi NVS can also hold a standards-defined 64-hex PSK.
  doc["wifi_psk64"] = _standalone_wifi;
  doc["cli"] = _cli_enabled && _mode == MODE_LAN
      && mesh::lan::available() && _cb->supportsCliTerminal();
  doc["terminal_stream"] = _cb->supportsStreamTerminal();
  doc["terminal_max_command"] = mesh::kTerminalCommandCapacity - 1;
  doc["capabilities"] = node.capabilities
      | (mesh::radio24::wifiReducesLoRaSensitivity() ? uint32_t(CAP_WIFI_LORA_RX_WARNING) : 0u);
  // Commands the terminal may submit at once. The CLI shares the config
  // batch's fixed slot, so the cap is MAX_BATCH -- reported rather than
  // duplicated in the page, which cannot know how this build was sized.
  doc["max_cmds"] = MAX_BATCH;

  if (doc.overflowed()) {
    req->send(503, "application/json", "{\"error\":\"not enough memory\"}");
    return;
  }
  AsyncResponseStream* res = req->beginResponseStream("application/json");
  if (!res) { req->send(503); return; }
  serializeJson(doc, *res);
  req->send(res);
}

void WebConfigServer::handleLogin(AsyncWebServerRequest* req) {
  if (_mode == MODE_OFF) { req->send(503); return; }
  _last_activity = millis();
  if (_mode == MODE_SETUP) {
    if (!req->client() || req->client()->localIP() != WiFi.softAPIP()) {
      req->send(401, "application/json", "{\"error\":\"auth\"}");
      return;
    }
  }
  WCLock lock(_mux);
  mesh::esp32::managementPassword::Snapshot credential;
  if (!mesh::esp32::managementPassword::snapshot(credential)) {
    req->send(503, "application/json", "{\"error\":\"credentials unavailable\"}");
    return;
  }
  // Provisioning retains its historical no-password bypass. A caller that
  // explicitly asks to authenticate must prove the password and get a cookie.
  const bool explicit_login = req->hasHeader("X-WebConfig-Explicit-Login")
      && req->getHeader("X-WebConfig-Explicit-Login")->value() == "1";
  if (credential.password[0] == 0 || (!explicit_login && _mode == MODE_SETUP
      && _setup_provisioning_privilege
      && _ap_auth_generation == credential.generation
      && mesh::esp32::managementPassword::apPasswordEligible(credential.password))) {
    noteNetworkActivity();
    req->send(200, "application/json", "{\"ok\":true}");
    return;
  }
  uint32_t now = millis();
  // Failures lock the failing address, not every client; a shared budget in
  // WebConfigLoginThrottle still caps guesses across addresses.
  const uint32_t client = req->client() ? req->client()->getRemoteAddress() : 0;
  const WebConfigLoginThrottle::Verdict verdict = _login_throttle.check(client, now);
  if (verdict == WebConfigLoginThrottle::CLIENT_LOCKED) {
    req->send(429, "application/json", "{\"error\":\"locked, retry in 30s\"}");
    return;
  }
  if (verdict == WebConfigLoginThrottle::SHARED_LOCKED) {
    req->send(429, "application/json", "{\"error\":\"too many failed logins, retry shortly\"}");
    return;
  }
  if (req->method() == HTTP_GET) {
    // Every issuance has fresh entropy. Keep the two live slots independent
    // of the cookie and of credentials being staged by the mesh task.
    uint32_t entropy[8];
    for (auto& word : entropy) word = esp_random();
    char json[48];
    snprintf(json, sizeof(json), "{\"nonce\":\"%s\"}",
             _login.issue(millis(), reinterpret_cast<const uint8_t*>(entropy), credential.generation));
    memset(entropy, 0, sizeof(entropy));
    auto* res = req->beginResponse(200, "application/json", json);
    if (!res) { req->send(503); return; }
    res->addHeader("Cache-Control", "no-store");
    req->send(res);
    return;
  }
  const char* body = (const char*)req->_tempObject;
  DynamicJsonDocument doc(256);
  const auto json_error = body ? deserializeJson(doc, body)
      : DeserializationError(DeserializationError::InvalidInput);
  if (json_error == DeserializationError::NoMemory) {
    req->send(503, "application/json", "{\"error\":\"not enough memory\"}");
    return;
  }
  if (json_error != DeserializationError::Ok) {
    req->send(400, "application/json", "{\"error\":\"bad request\"}");
    return;
  }
  if (doc["password"].is<const char*>()) {
    req->send(400, "application/json", "{\"error\":\"reload the page to log in\"}");
    return;
  }
  // Only the committed mirror can authenticate a request. A save in flight
  // must neither grant access nor spend the caller's failure budget.
  if (!mesh::esp32::managementPassword::snapshot(credential)) {
    req->send(503, "application/json", "{\"error\":\"credentials unavailable\"}");
    return;
  }
  now = millis();
  const auto result = _login.verify(now, doc["nonce"] | "", doc["proof"] | "",
                                    credential.password, sizeof(credential.password), false,
                                    credential.generation);
  if (result == WebConfigLogin::Stale) {
    req->send(409, "application/json", "{\"error\":\"login expired, try again\",\"retry\":true}");
    return;
  }
  if (result != WebConfigLogin::Ok) {
    _login_throttle.noteFailure(client, now);
    req->send(401, "application/json", "{\"error\":\"wrong password\"}");
    return;
  }
  _login_throttle.noteSuccess(client);
  char token[33] = {};
  for (int i = 0; i < 4; i++) sprintf(&token[i * 8], "%08lx", (unsigned long)esp_random());
  mesh::esp32::managementPassword::Snapshot latest;
  if (!mesh::esp32::managementPassword::snapshot(latest)
      || latest.generation != credential.generation) {
    req->send(401, "application/json", "{\"error\":\"password changed; sign in again\"}");
    return;
  }
  static constexpr char response_body[] = "{\"ok\":true}";
  AsyncResponseStream* res = req->beginResponseStream("application/json", sizeof(response_body) - 1);
  if (!res) { req->send(503); return; }
  res->write(reinterpret_cast<const uint8_t*>(response_body), sizeof(response_body) - 1);
  char cookie[80];
  sprintf(cookie, "wcs=%s; HttpOnly; SameSite=Lax; Path=/", token);
  res->addHeader("Set-Cookie", cookie);
  // Header insertion can succeed even if its String storage was truncated.
  const AsyncWebHeader* retained_cookie = res->getHeader("Set-Cookie");
  if (res->available() != sizeof(response_body) - 1
      || !retained_cookie || retained_cookie->value() != cookie) {
    delete res;
    req->send(503, "application/json", "{\"error\":\"not enough memory\"}");
    return;
  }
  memcpy(_session_token, token, sizeof(_session_token));
  _session_last_seen = now;
  _session_generation = credential.generation;
  noteNetworkActivity();
  req->send(res);
}

void WebConfigServer::handleAdminPasswordReveal(AsyncWebServerRequest* req) {
  if (_mode == MODE_OFF) { req->send(503); return; }
  // The non-simple header forces CORS preflight for cross-origin fetches and
  // ensures a browser only requests the secret in response to an explicit UI action.
  if (!req->hasHeader("X-WebConfig-Reveal")
      || req->getHeader("X-WebConfig-Reveal")->value() != "1"
      || (req->hasHeader("Origin")
          && (!req->hasHeader("Host") || req->getHeader("Origin")->value()
              != String("http://") + req->getHeader("Host")->value()))
      || (req->hasHeader("Sec-Fetch-Site")
          && req->getHeader("Sec-Fetch-Site")->value() != "same-origin"
          && req->getHeader("Sec-Fetch-Site")->value() != "none")) {
    req->send(403, "application/json", "{\"error\":\"origin\"}");
    return;
  }
  WCLock lock(_mux);
  uint32_t generation = 0;
  // checkAuthLocked alone also accepts initial AP provisioning and legacy
  // passwordless nodes. A current explicit login cookie is mandatory here.
  if (!checkAuthLocked(req, &generation) || !_session_token[0]
      || _session_generation != generation
      || (uint32_t)(millis() - _session_last_seen) > WEBCONFIG_SESSION_TTL_MS
      || !webConfigCookieMatches(req, _session_token)) {
    req->send(401, "application/json", "{\"error\":\"sign in required\"}");
    return;
  }
  // Serialize against setters in other tasks until the response is queued.
  // This guard reserves a flag; it does not hold the shared state mutex.
  mesh::esp32::managementPassword::ChangeGuard reveal_guard;
  if (!reveal_guard.acquired()) {
    req->send(503, "application/json", "{\"error\":\"credentials busy\"}");
    return;
  }
  mesh::esp32::managementPassword::Snapshot credential;
  if (!mesh::esp32::managementPassword::snapshot(credential)
      || credential.generation != generation || !credential.password[0]) {
    req->send(401, "application/json", "{\"error\":\"sign in required\"}");
    return;
  }
  StaticJsonDocument<128> doc;
  doc["password"] = credential.password;
  const size_t length = measureJson(doc);
  AsyncResponseStream* res = doc.overflowed() ? nullptr
      : req->beginResponseStream("application/json", length);
  bool complete = res && serializeJson(doc, *res) == length
      && res->available() == length
      && res->addHeader("Cache-Control", "no-store")
      && res->addHeader("X-Content-Type-Options", "nosniff");
  if (complete) {
    const AsyncWebHeader* header = res->getHeader("Cache-Control");
    complete = header && header->value() == "no-store";
    header = res->getHeader("X-Content-Type-Options");
    complete = complete && header && header->value() == "nosniff";
  }
  doc.clear();
  memset(credential.password, 0, sizeof(credential.password));
  if (!complete) {
    delete res;
    req->send(503, "application/json", "{\"error\":\"not enough memory\"}");
    return;
  }
  // A USB/LoRa setter can rotate the committed credential while JSON is
  // produced. Do not return it to a session of a different generation.
  mesh::esp32::managementPassword::Snapshot latest;
  const bool current = mesh::esp32::managementPassword::snapshot(latest)
      && latest.generation == generation;
  memset(latest.password, 0, sizeof(latest.password));
  if (!current) {
    delete res;
    clearSessionLocked();
    req->send(401, "application/json", "{\"error\":\"sign in required\"}");
    return;
  }
  req->send(res);
}

void WebConfigServer::handleLogout(AsyncWebServerRequest* req) {
  if (_mode == MODE_OFF) { req->send(503); return; }
  WCLock lock(_mux);
  if (!checkAuthLocked(req)) { req->send(401, "application/json", "{\"error\":\"auth\"}"); return; }
  clearSessionLocked();
  AsyncWebServerResponse* res = req->beginResponse(200, "application/json", "{\"ok\":true}");
  res->addHeader("Set-Cookie", "wcs=; Max-Age=0; Path=/");
  req->send(res);
}

static void webConfigRegulatorsSnapshot(JsonObject regulators) {
  regulators["recovery"] = mesh::power::regulatorRecoveryAvailable();
  for (uint8_t domain = 0; domain < 2; ++domain) {
    const bool mcu = domain == 0;
    JsonObject entry = regulators.createNestedObject(mcu ? "mcu" : "radio");
    entry["modes"] = mesh::power::configuredRegulatorModes(mcu);
    entry["requested"] = mesh::power::regulatorModeName(mesh::power::requestedRegulatorMode(mcu));
    entry["active"] = mesh::power::activeRegulatorModeName(mcu);
    entry["fallback"] = mesh::power::regulatorFallbackActive(mcu);
  }
}

void WebConfigServer::handleConfigGet(AsyncWebServerRequest* req) {
  if (_mode == MODE_OFF) { req->send(503); return; }
  if (!checkAuth(req)) { req->send(401, "application/json", "{\"error\":\"auth\"}"); return; }

  DynamicJsonDocument doc(6656);
  {
    WCLock lock(_mux);
    NodeSnapshot node = {};
    _cb->getNodeSnapshot(node);

    JsonObject radio = doc.createNestedObject("radio");
    // round via double so float error doesn't leak into the JSON
    // (910.525f would otherwise serialize as 910.5250244)
    radio["freq"] = (double)roundf(node.freq * 1000.0f) / 1000.0;
    radio["bw"] = (double)roundf(node.bw * 100.0f) / 100.0;
    radio["sf"] = node.sf;
    radio["cr"] = node.cr;
    radio["tx"] = node.tx_power;
    radio["af"] = node.airtime_factor;
    radio["rxdelay"] = node.rx_delay;
    radio["txdelay"] = node.tx_delay;
    radio["cad"] = (bool)node.cad;
    radio["rxgain"] = (bool)node.rx_gain;
    radio["fem_rxgain"] = (bool)node.fem_rx_gain;
    radio["rxps_enabled"] = (bool)node.rx_ps_enabled;
    radio["rxps_level"] = node.rx_ps_level;
    radio["rxps_preamble"] = node.rx_ps_preamble;
    radio["rxps_rx_us"] = node.rx_ps_rx_us;
    radio["rxps_sleep_us"] = node.rx_ps_sleep_us;
    radio["powersaving"] = (bool)node.power_saving;
    radio["powersaving_mode"] = mesh::power::modeName(node.power_saving);
    if (node.cpu_supported_mask) {
      JsonObject cpu = doc.createNestedObject("cpu");
      cpu["selected_mhz"] = node.cpu_freq_mhz;
      cpu["actual_mhz"] = node.cpu_actual_mhz;
      JsonArray supported = cpu.createNestedArray("supported_mhz");
      for (unsigned i = 0; i < sizeof(mesh::esp32::cpuclock::choiceBits); ++i) {
        if (node.cpu_supported_mask & mesh::esp32::cpuclock::choiceBits[i])
          supported.add(mesh::esp32::cpuclock::choices[i]);
      }
    }
#ifdef MESHCORE_HAS_REAL_DISPLAY
    JsonObject screen = doc["display"].to<JsonObject>();
    const auto& display_prefs = mesh::ui::displayPowerPrefs();
    screen["mode"] = mesh::ui::displayModeName(display_prefs.battery.mode);
    screen["timeout"] = display_prefs.battery.seconds;
    screen["usb_mode"] = mesh::ui::displayModeName(display_prefs.usb.mode);
    screen["usb_timeout"] = display_prefs.usb.seconds;
    screen["pairing"] = mesh::ui::displayPairingSupported();
#ifdef MESHCORE_HAS_COLOR_DISPLAY
    screen["night_supported"] = true;
    const uint8_t night_mode = mesh::ui::displayNightMode();
    screen["night"] = night_mode == 0 ? "off" : night_mode == 1 ? "on" : "auto";
    screen["night_delay"] = mesh::ui::displayNightDelayMinutes();
    screen["night_active"] = mesh::ui::displayNightActive();
#endif
    screen["rotation_supported"] = node.display_rotation_supported;
    if (node.display_rotation_supported) {
      screen["rotation"] = node.display_rotation_degrees;
    }
#endif
    radio["repeat"] = (bool)node.repeat;
    radio["flood_max"] = node.flood_max;
    radio["flood_max_advert"] = node.flood_max_advert;
    radio["flood_max_unscoped"] = node.flood_max_unscoped;
    static const char* const LOOP_MODES[] = { "off", "minimal", "moderate", "strict" };
    radio["loop_detect"] = LOOP_MODES[node.loop_detect <= 3 ? node.loop_detect : 0];
    radio["name"] = (const char*)node.name;
    radio["bluetooth_name"] = (const char*)node.bluetooth_name;
    radio["bluetooth_mac"] = (const char*)node.bluetooth_mac;
    radio["bluetooth_stealth"] = node.bluetooth_stealth;
    static const char* const LOST_REPLY_MODES[] = { "off", "no", "yes" };
    radio["lost_reply"] = LOST_REPLY_MODES[node.lost_reply <= 2 ? node.lost_reply : 0];
    radio["lat"] = node.lat;
    radio["lon"] = node.lon;
    radio["advert_interval"] = node.advert_interval;
    radio["flood_advert_interval"] = node.flood_advert_interval;
    radio["capabilities"] = node.capabilities;

    JsonObject wifi = doc.createNestedObject("wifi");
    wifi["ssid"] = (const char*)_wifi_ssid;
    wifi["pwd"] = _wifi_password[0] ? SECRET_SENTINEL : "";
    wifi["powersave"] = _wifi_power_save == 0 ? "min"
                        : _wifi_power_save == 2 ? "max" : "none";
#if defined(MESH_PRIMARY_ESPNOW) && MESH_PRIMARY_ESPNOW
    wifi["espnow_channel"] = mesh::wifi::loadConfiguredEspNowChannel();
#endif
    webConfigRegulatorsSnapshot(doc.createNestedObject("regulators"));

#ifdef WITH_MQTT_BRIDGE
    MQTTPrefs* obs = static_cast<MQTTPrefs*>(_mqtt_prefs);
    if (obs) {
    JsonObject mqtt = doc.createNestedObject("mqtt");
    mqtt["enabled"] = node.mqtt_enabled;
    mqtt["origin"] = (const char*)obs->mqtt_origin;
    mqtt["iata"] = (const char*)obs->mqtt_iata;
    mqtt["status"] = (bool)obs->mqtt_status_enabled;
    mqtt["packets"] = (bool)obs->mqtt_packets_enabled;
    mqtt["raw"] = (bool)obs->mqtt_raw_enabled;
    mqtt["tx"] = obs->mqtt_tx_enabled == 2 ? "advert"
                 : obs->mqtt_tx_enabled == 1 ? "on" : "off";
    mqtt["rx"] = (bool)obs->mqtt_rx_enabled;
    mqtt["advert_verify"] = (bool)obs->mqtt_advert_verify;
    mqtt["interval"] = obs->mqtt_status_interval / 60000;
    mqtt["neighbors"] = (bool)obs->mqtt_neighbors_enabled;
    mqtt["neighbors_interval"] = obs->mqtt_neighbors_interval / 3600000UL;
    mqtt["timezone"] = (const char*)obs->timezone_string;
    mqtt["timezone_offset"] = obs->timezone_offset;
    mqtt["ntp"] = (const char*)obs->mqtt_ntp_server;
    mqtt["owner"] = (const char*)obs->mqtt_owner_public_key;
    mqtt["email"] = (const char*)obs->mqtt_email;
    mqtt["snmp"] = (bool)obs->snmp_enabled;
    mqtt["snmp_community"] = (const char*)obs->snmp_community;

    JsonArray slots = mqtt.createNestedArray("slots");
    for (int i = 0; i < MAX_MQTT_SLOTS; i++) {
      JsonObject s = slots.createNestedObject();
      s["preset"] = (const char*)obs->mqtt_slot_preset[i];
      s["server"] = (const char*)obs->mqtt_slot_host[i];
      s["port"] = obs->mqtt_slot_port[i];
      s["username"] = (const char*)obs->mqtt_slot_username[i];
      s["password"] = obs->mqtt_slot_password[i][0] ? SECRET_SENTINEL : "";
      s["token"] = obs->mqtt_slot_token[i][0] ? SECRET_SENTINEL : "";
      s["topic"] = (const char*)obs->mqtt_slot_topic[i];
      s["audience"] = (const char*)obs->mqtt_slot_audience[i];
      char filter_text[MQTTPacketFilter::kFilterTextSize];
      if (MQTTPacketFilter::format(obs->mqtt_slot_packet_filter[i],
                                   filter_text, sizeof(filter_text))) {
        // Mutable char input is copied into the ArduinoJson document; the
        // stack buffer is reused on the next slot.
        s["filter"] = filter_text;
      } else {
        s["filter"] = "all";
      }
    }
    }
#endif
  }

  if (doc.overflowed()) {
    req->send(503, "application/json", "{\"error\":\"not enough memory\"}");
    return;
  }
  AsyncResponseStream* res = req->beginResponseStream("application/json");
  if (!res) { req->send(503); return; }
  serializeJson(doc, *res);
  req->send(res);
}

void WebConfigServer::handleConfigPost(AsyncWebServerRequest* req) {
  if (_mode == MODE_OFF) { req->send(503); return; }
  if (!checkAuth(req)) { req->send(401, "application/json", "{\"error\":\"auth\"}"); return; }
  if (req->contentLength() > MAX_BODY) {
    req->send(413, "application/json", "{\"error\":\"body too large\"}");
    return;
  }
  const char* body = (const char*)req->_tempObject;
  DynamicJsonDocument doc(6144);
  const auto json_error = body ? deserializeJson(doc, body)
      : DeserializationError(DeserializationError::InvalidInput);
  if (json_error == DeserializationError::NoMemory) {
    req->send(503, "application/json", "{\"error\":\"not enough memory\"}");
    return;
  }
  if (json_error != DeserializationError::Ok) {
    req->send(400, "application/json", "{\"error\":\"bad json\"}");
    return;
  }
  bool reboot_after = doc["reboot"] | false;
  const char* reqid = doc["reqid"] | "";
  if (!wcIsValidReqId(reqid)) {
    req->send(400, "application/json", "{\"error\":\"bad reqid\"}");
    return;
  }
  JsonObject set = doc["set"];
  for (JsonPair kv : set) {
    if (wcSetKeyRequiresReboot(kv.key().c_str())) {
      // The configured value is intentionally not activated until boot, so a
      // client cannot leave persisted and live ESP-NOW channels disagreeing.
      reboot_after = true;
    }
  }

  WCLock lock(_mux);
  uint32_t auth_generation = 0;
  if (!checkAuthLocked(req, &auth_generation)) {
    req->send(401, "application/json", "{\"error\":\"auth\"}");
    return;
  }
  const WebConfigBatch::State bstate = toSpecState(_batch_state);
  const bool reqid_matches = _batch_kind == BATCH_CONFIG
      && strcmp(reqid, _batch_reqid) == 0;
  const WebConfigBatch::PostOutcome pre =
      WebConfigBatch::classifyPost(bstate, reqid_matches, 1, reboot_after);
  if (pre == WebConfigBatch::PostOutcome::Replay) {
    StaticJsonDocument<96> ack;
    ack["state"] = WebConfigBatch::replayStateName(bstate);
    ack["count"] = _batch_count;
    ack["reqid"] = (const char*)_batch_reqid;
    if (ack.overflowed()) {
      req->send(503, "application/json", "{\"error\":\"not enough memory\"}");
      return;
    }
    String out;
    serializeJson(ack, out);
    req->send(202, "application/json", out);
    return;
  }
  if (pre == WebConfigBatch::PostOutcome::Busy) {
    StaticJsonDocument<96> busy;
    busy["error"] = "busy";
    busy["reqid"] = (const char*)_batch_reqid;
    if (busy.overflowed()) {
      req->send(503, "application/json", "{\"error\":\"not enough memory\"}");
      return;
    }
    String out;
    serializeJson(busy, out);
    req->send(409, "application/json", out);
    return;
  }

  if (set.containsKey("lost.reply")) {
    NodeSnapshot node = {};
    _cb->getNodeSnapshot(node);
    if (!(node.capabilities & CAP_LOST_REPLY)) {
      req->send(400, "application/json", "{\"error\":\"setting unavailable\",\"key\":\"lost.reply\"}");
      return;
    }
    const char* value = set["lost.reply"];
    if (!value || (strcmp(value, "off") != 0 && strcmp(value, "no") != 0
                  && strcmp(value, "yes") != 0)) {
      req->send(400, "application/json", "{\"error\":\"expected off, no or yes\",\"key\":\"lost.reply\"}");
      return;
    }
  }

  if (_mode == MODE_SETUP && _initial_setup && !set.containsKey("password")
      && (reboot_after || set.containsKey("wifi.ssid"))) {
    req->send(400, "application/json",
              "{\"error\":\"admin password required for initial setup\"}");
    return;
  }

  int count = 0;
  for (JsonPair kv : set) {
    const char* key = kv.key().c_str();
    const char* val = kv.value().as<const char*>();
    const bool admin_pwd = wcIsAdminPasswordKey(key);
    if (!val || (!isAllowedSetKey(key, _mqtt_prefs != NULL) && !admin_pwd)) {
      char safe_key[33];
      strncpy(safe_key, key, sizeof(safe_key) - 1);
      safe_key[sizeof(safe_key) - 1] = 0;
      StaticJsonDocument<128> err;
      err["error"] = "bad key";
      err["key"] = safe_key;
      if (err.overflowed()) {
        req->send(503, "application/json", "{\"error\":\"not enough memory\"}");
        return;
      }
      String out;
      serializeJson(err, out);
      req->send(400, "application/json", out);
      return;
    }
    if (wcIsEspNowChannelKey(key)) {
      uint8_t channel = 0;
      if (!mesh::wifi::parseEspNowChannel(val, channel)) {
        StaticJsonDocument<128> err;
        err["error"] = "ESP-NOW channel must be 1-13";
        err["key"] = key;
        if (err.overflowed()) {
          req->send(503, "application/json", "{\"error\":\"not enough memory\"}");
          return;
        }
        String out;
        serializeJson(err, out);
        req->send(400, "application/json", out);
        return;
      }
    }
    if (admin_pwd && !wcIsValidAdminPassword(val)) {
      req->send(400, "application/json",
                "{\"error\":\"admin password must be 1-15 characters with no line breaks\"}");
      return;
    }
    if (isSecretKey(key) && strcmp(val, SECRET_SENTINEL) == 0) continue;  // unchanged
    if (count >= MAX_BATCH) {
      req->send(400, "application/json", "{\"error\":\"too many changes\"}");
      return;
    }
    BatchEntry& e = _batch[count];
    strncpy(e.key, key, sizeof(e.key) - 1);
    e.key[sizeof(e.key) - 1] = 0;
    // Build the allowlisted CLI command, stripping CR/LF so a value cannot
    // smuggle in a second command. Admin password uses the top-level command.
    int pos = admin_pwd ? snprintf(e.cmd, sizeof(e.cmd), "password ")
                        : snprintf(e.cmd, sizeof(e.cmd), "set %s ", key);
    bool overflow = false;
    for (const char* p = val; *p; p++) {
      if (*p == '\r' || *p == '\n') continue;
      if (pos >= (int)sizeof(e.cmd) - 1) { overflow = true; break; }
      e.cmd[pos++] = *p;
    }
    e.cmd[pos] = 0;
    // A value that doesn't fit used to be truncated here and applied anyway.
    // For length-checked keys the CLI would reject the remainder, but a key
    // whose grammar stays valid when clipped (mqttN.filter: "advert,2" cut to
    // "advert") would silently persist a *different* setting and still answer
    // OK. Refuse the batch instead -- the caller can shorten and retry.
    if (overflow) {
      // Name the key, like the "bad key" rejection above: a 20-field batch is
      // rejected whole, so without it the operator has nothing to correct.
      char safe_key[33];
      strncpy(safe_key, key, sizeof(safe_key) - 1);
      safe_key[sizeof(safe_key) - 1] = 0;
      StaticJsonDocument<128> ed;
      ed["error"] = "value too long";
      ed["key"] = safe_key;
      if (ed.overflowed()) {
        req->send(503, "application/json", "{\"error\":\"not enough memory\"}");
        return;
      }
      String out;
      serializeJson(ed, out);
      req->send(400, "application/json", out);
      return;
    }
    count++;
  }
  if (WebConfigBatch::classifyPost(bstate, reqid_matches, count, reboot_after) ==
      WebConfigBatch::PostOutcome::NoChanges) {
    req->send(400, "application/json", "{\"error\":\"no changes\"}");
    return;
  }
  StaticJsonDocument<96> ack;
  ack["state"] = "pending";
  ack["count"] = count;
  ack["reqid"] = reqid;
  if (ack.overflowed()) {
    req->send(503, "application/json", "{\"error\":\"not enough memory\"}");
    return;
  }
  const size_t response_length = measureJson(ack);
  // A stream can exist with an incomplete buffer. Build the receipt before
  // admitting work, so allocation failure cannot enqueue an unseen change.
  AsyncResponseStream* res = req->beginResponseStream("application/json", response_length);
  if (!res) { req->send(503); return; }
  serializeJson(ack, *res);
  if (res->available() != response_length) {
    delete res;
    req->send(503, "application/json", "{\"error\":\"not enough memory\"}");
    return;
  }
  res->setCode(202);

  _batch_kind = BATCH_CONFIG;
  _batch_count = count;
  _batch_next = 0;
  _batch_reboot = reboot_after;
  _batch_reboot_armed = false;
  _batch_all_ok = true;
  beginBatchAuthorizationLocked(auth_generation);
  strncpy(_batch_reqid, reqid, sizeof(_batch_reqid) - 1);
  _batch_reqid[sizeof(_batch_reqid) - 1] = 0;
  _standalone_wifi_dirty = false;
  _setup_wifi_handoff_pending = false;
  _setup_wifi_handoff_deadline = 0;
  _setup_wifi_handoff_ip[0] = 0;
  _batch_state = BATCH_PENDING;  // tick() picks it up on the loop task
  uint32_t du = millis() + 60000;
  if (du == 0) du = 1;
  _diag_until = du;
  mesh::usbDebugPort().printf(
      "WC: config POST accepted, %d cmds, reboot=%d\n",
      count, (int)reboot_after);

  req->send(res);
}

void WebConfigServer::handleConfigResult(AsyncWebServerRequest* req) {
  if (_mode == MODE_OFF) {
    mesh::usbDebugPort().println("WC: result read -> 503 (mode off)");
    req->send(503);
    return;
  }
  if (!req->hasParam("reqid")) {
    req->send(400, "application/json", "{\"error\":\"bad reqid\"}");
    return;
  }
  String requested_reqid = req->getParam("reqid")->value();
  if (!wcIsValidReqId(requested_reqid.c_str())) {
    req->send(400, "application/json", "{\"error\":\"bad reqid\"}");
    return;
  }

  // Entry print BEFORE the lock (racy state read is fine for diag): if this
  // fires but no branch print follows, the handler is blocked on _mux.
  mesh::usbDebugPort().printf(
      "WC: result entry mode=%d state=%d\n",
      (int)_mode, (int)_batch_state);
  WCLock lock(_mux);
  const bool authenticated = checkAuthLocked(req);
  if (!authenticated && !resultReceiptAllowedLocked(
          req, requested_reqid.c_str(), BATCH_CONFIG, millis())) {
    req->send(401, "application/json", "{\"error\":\"auth\"}");
    return;
  }
  // A CLI sequence occupying the shared slot is not a config save, whatever the
  // reqid says: its entries have no `key` and its results belong to the
  // terminal's reader. Treat it as unknown here (and vice versa there).
  const bool mine = (_batch_kind == BATCH_CONFIG) &&
                    (strcmp(requested_reqid.c_str(), _batch_reqid) == 0);
  const WebConfigBatch::ResultOutcome outcome =
      WebConfigBatch::classifyResult(toSpecState(_batch_state), mine);
  if (outcome == WebConfigBatch::ResultOutcome::Idle) {
    mesh::usbDebugPort().println("WC: result read -> idle");
    StaticJsonDocument<64> idle;
    idle["state"] = "idle";
    idle["reqid"] = requested_reqid;
    if (idle.overflowed()) {
      req->send(503, "application/json", "{\"error\":\"not enough memory\"}");
      return;
    }
    String out;
    serializeJson(idle, out);
    req->send(200, "application/json", out);
    return;
  }
  if (outcome == WebConfigBatch::ResultOutcome::Unknown) {
    req->send(404, "application/json", "{\"error\":\"unknown request\"}");
    return;
  }
  if (outcome == WebConfigBatch::ResultOutcome::Pending) {
    StaticJsonDocument<96> pending;
    pending["state"] = "pending";
    pending["reqid"] = (const char*)_batch_reqid;
    pending["reauth_required"] = _batch_reauth_required && !authenticated;
    if (pending.overflowed()) {
      req->send(503, "application/json", "{\"error\":\"not enough memory\"}");
      return;
    }
    String out;
    serializeJson(pending, out);
    req->send(200, "application/json", out);
    return;
  }
  mesh::usbDebugPort().printf(
      "WC: result read -> done (reboot=%d armed=%d all_ok=%d)\n",
      (int)_batch_reboot, (int)_batch_reboot_armed,
      (int)_batch_all_ok);
  DynamicJsonDocument doc(6144);
  doc["state"] = "done";
  doc["reboot"] =
      WebConfigBatch::doneReportsReboot(_batch_reboot, _batch_all_ok);
  doc["all_ok"] = _batch_all_ok;
  doc["reauth_required"] = _batch_reauth_required && !authenticated;
  doc["reqid"] = (const char*)_batch_reqid;
  if (_setup_wifi_handoff_ip[0]) {
    doc["wifi_ip"] = (const char*)_setup_wifi_handoff_ip;
  }
  JsonArray results = doc.createNestedArray("results");
  for (int i = 0; i < _batch_count; i++) {
    JsonObject r = results.createNestedObject();
    r["key"] = (const char*)_batch[i].key;
    r["reply"] = authenticated ? (const char*)_batch[i].reply
        : WebConfigBatch::cliWriteSucceeded(_batch[i].reply) ? "OK"
        : "Error: setting failed; sign in again for details";
  }
  // State stays DONE (re-readable) until the next POST claims the slot.
  const uint32_t result_now = millis();
  const bool arm_reboot = WebConfigBatch::shouldArmConfirmReboot(
          toSpecState(_batch_state), _batch_reboot,
          _batch_all_ok, _batch_reboot_armed);
  uint32_t confirmed_reboot_at = 0;
  if (arm_reboot) {
    // Confirmation delivered. The handoff page remains rendered in the
    // browser after the AP disappears, so it only needs a one-second response
    // flush before reboot. Armed once; re-reads cannot push the deadline out.
    const bool setup_handoff = _setup_wifi_handoff_ip[0] != 0;
    const uint32_t reboot_delay = setup_handoff
        ? WebConfigBatch::kSetupHandoffRebootConfirmMs
        : WebConfigBatch::kRebootConfirmMs;
    doc["reboot_in_ms"] = reboot_delay;
    confirmed_reboot_at = setup_handoff
        ? WebConfigBatch::confirmSetupHandoffRebootAt(result_now)
        : WebConfigBatch::confirmRebootAt(result_now);
  } else if (WebConfigBatch::doneReportsReboot(
                 _batch_reboot, _batch_all_ok) && _reboot_at != 0) {
    // A retry after a lost HTTP response gets the same IP plus an accurate
    // remaining countdown; reading again never postpones the reboot.
    doc["reboot_in_ms"] = WebConfigBatch::deadlineReached(
        result_now, _reboot_at) ? 1u : _reboot_at - result_now;
  }

  if (doc.overflowed()) {
    req->send(503, "application/json", "{\"error\":\"not enough memory\"}");
    return;
  }
  AsyncResponseStream* res = req->beginResponseStream("application/json");
  if (!res) { req->send(503); return; }
  const size_t response_length = measureJson(doc);
  serializeJson(doc, *res);
  if (res->available() != response_length) {
    delete res;
    req->send(503, "application/json", "{\"error\":\"not enough memory\"}");
    return;
  }
  if (_batch_reauth_required && !_batch_reauth_delivered) {
    _batch_reauth_delivered = true;
    if (_ap_rekey_generation)
      _ap_rekey_after = WebConfigBatch::scheduleAt(millis(), 3000);
  }
  if (arm_reboot) {
    _batch_reboot_armed = true;
    _reboot_at = confirmed_reboot_at;
  }
  req->send(res);
}

// ---------------------------------------------------------------------------
// CLI terminal (/api/cli). Same 202 + reqid + poll contract as a config save,
// and for the same reason: CommonCLI touches prefs, the radio and the
// filesystem, none of which may be reached from the async_tcp task. The
// commands go into the shared deferred slot and tick() drains them.
//
// Unlike a save this is not allowlisted. It is restricted to authenticated LAN
// mode. Commands use local-connection privileges, just like the USB terminal.
// ---------------------------------------------------------------------------

// Commands whose CLI handler never returns would take the node down mid-drain,
// before the client could read a single result. `reboot` is deferred instead:
// it is not passed to the CLI at all, and the batch arms the ordinary reboot
// path once the operator has read the results. The rest (clkreboot, poweroff,
// ota update) do real work on the way down and cannot be faked, so they run
// normally and the connection drops -- the UI warns before sending them.
void WebConfigServer::closeTerminal() {
  if (!_terminal) return;
  if (_terminal->attached) _cb->endStreamTerminal(*_terminal);
  delete _terminal;
  _terminal = NULL;
}

void WebConfigServer::serviceTerminal(uint32_t now) {
  WCLock lock(_mux);
  if (!_terminal) return;
  mesh::esp32::managementPassword::Snapshot credential;
  if (!mesh::esp32::managementPassword::snapshot(credential)
      || credential.generation != _terminal_auth_generation) {
    closeTerminal();
    return;
  }
  if (now - _terminal->last_seen > (_terminal->closed ? 5000UL : 60000UL)) {
    closeTerminal();
    return;
  }
  if (_terminal->closed) return;
  if (_mode != MODE_LAN || !_cli_enabled || !mesh::lan::available()
      || (_terminal->attached && !_cb->ownsStreamTerminal(*_terminal))) {
    _terminal->println("\r\nERROR: terminal disconnected");
    if (_terminal->attached) _cb->endStreamTerminal(*_terminal);
    _terminal->attached = false;
    _terminal->closed = true;
    _terminal->queue.finish();
    return;
  }
  if (_terminal->running) {
    if (_cb->streamTerminalBusy()) return;
    if (_terminal->availableForWrite() < 2) return;
    _terminal->print("> ");
    _terminal->queue.finish();
    _terminal->running = false;
  }
  if (!_terminal->queue.pending || _batch_state == BATCH_PENDING) return;
  if (!_terminal->attached) {
    if (!_cb->beginStreamTerminal(*_terminal)) {
      _terminal->println("ERROR: another USB or TCP client owns the terminal; close it and retry");
      _terminal->closed = true;
      _terminal->queue.finish();
      return;
    }
    _terminal->attached = true;
  }
  char* command = _terminal->queue.command;
  while (*command == ' ' || *command == '\t') ++command;
  mesh::cli::normalizeCommandVerb(command);
  if (strcmp(command, "disconnect") == 0) {
    _terminal->println("  OK - disconnecting");
    _cb->endStreamTerminal(*_terminal);
    _terminal->attached = false;
    _terminal->closed = true;
  } else {
    const char* unavailable = wcCliUnavailable(command, true);
    if (unavailable) {
      _terminal->print("Error: ");
      _terminal->println(unavailable);
    } else {
      _cb->runStreamTerminal(command);
    }
    if (_cb->streamTerminalBusy()) {
      _terminal->running = true;
      return;
    }
    _terminal->print("> ");
  }
  _terminal->queue.finish();
}

bool WebConfigServer::checkTerminalAccess(AsyncWebServerRequest* req) {
  if (_mode != MODE_LAN || !_cli_enabled) {
    req->send(403, "application/json", "{\"error\":\"terminal requires LAN mode and wifi.cli on\"}");
    return false;
  }
  if (!_cb->supportsStreamTerminal()) {
    req->send(404, "application/json", "{\"error\":\"stream terminal unavailable\"}");
    return false;
  }
  if (!checkAuth(req)) {
    req->send(401, "application/json", "{\"error\":\"auth\"}");
    return false;
  }
  return true;
}

void WebConfigServer::handleTerminalPost(AsyncWebServerRequest* req) {
  if (!checkTerminalAccess(req)) return;
  if (!req->_tempObject || req->contentLength() > MAX_BODY) {
    req->send(413, "application/json", "{\"error\":\"body too large\"}");
    return;
  }
  DynamicJsonDocument doc(2048);
  const auto json_error = deserializeJson(doc, static_cast<const char*>(req->_tempObject));
  if (json_error == DeserializationError::NoMemory) {
    req->send(503, "application/json", "{\"error\":\"not enough memory\"}");
    return;
  }
  if (json_error) {
    req->send(400, "application/json", "{\"error\":\"bad json\"}");
    return;
  }
  const char* session = doc["session"] | "";
  JsonString command = doc["command"].as<JsonString>();
  if (!wcIsValidReqId(session) || !doc["seq"].is<uint32_t>() || command.isNull()) {
    req->send(400, "application/json", "{\"error\":\"invalid session or command\"}");
    return;
  }
  const uint32_t sequence = doc["seq"].as<uint32_t>();
  if (!sequence || !mesh::TerminalCommandQueue::valid(command.c_str(), command.size())) {
    req->send(400, "application/json", "{\"error\":\"command must be one line, at most 541 bytes\"}");
    return;
  }
  WCLock lock(_mux);
  uint32_t auth_generation = 0;
  if (!checkAuthLocked(req, &auth_generation)) {
    req->send(401, "application/json", "{\"error\":\"auth\"}");
    return;
  }
  if (_terminal && _terminal_auth_generation != auth_generation) {
    req->send(409, "application/json", "{\"error\":\"terminal session expired after password change\"}");
    return;
  }
  if (_terminal && strcmp(session, _terminal->session) != 0) {
    if (!_terminal->closed || _terminal->attached) {
      req->send(409, "application/json", "{\"error\":\"another browser owns the terminal\"}");
      return;
    }
    delete _terminal;
    _terminal = NULL;
  }
  if (!_terminal) {
    // A vanished session must never silently start over and resend a message.
    if (sequence != 1) {
      req->send(409, "application/json", "{\"error\":\"terminal session expired\"}");
      return;
    }
    _terminal = new (std::nothrow) WebTerminalStream;
    if (!_terminal || !_terminal->ready()) {
      delete _terminal;
      _terminal = NULL;
      req->send(503, "application/json", "{\"error\":\"not enough free memory for terminal\"}");
      return;
    }
    strlcpy(_terminal->session, session, sizeof(_terminal->session));
    _terminal_auth_generation = auth_generation;
  }
  if (_terminal->closed) {
    req->send(409, "application/json", "{\"error\":\"terminal session closed\"}");
    return;
  }
  const auto result = _terminal->queue.submit(sequence, command.c_str(), command.size());
  if (result != mesh::TerminalCommandQueue::Accepted
      && result != mesh::TerminalCommandQueue::Replay) {
    const bool invalid = result == mesh::TerminalCommandQueue::Invalid;
    req->send(invalid ? 400 : 409, "application/json", invalid
        ? "{\"error\":\"command must be one line, at most 541 bytes\"}"
        : "{\"error\":\"terminal busy or command out of order\"}");
    return;
  }
  _terminal->last_seen = millis();
  req->send(202, "application/json", "{\"accepted\":true}");
}

void WebConfigServer::handleTerminalOutput(AsyncWebServerRequest* req) {
  if (!checkTerminalAccess(req)) return;
  const String session = req->hasParam("session") ? req->getParam("session")->value() : "";
  const String after = req->hasParam("after") ? req->getParam("after")->value() : "0";
  if (!wcIsValidReqId(session.c_str()) || !after.length() || after.length() > 16
      || strspn(after.c_str(), "0123456789") != after.length()) {
    req->send(400, "application/json", "{\"error\":\"invalid session or cursor\"}");
    return;
  }
  WCLock lock(_mux);
  if (!_terminal || session != _terminal->session) {
    req->send(404, "application/json", "{\"error\":\"terminal session expired\"}");
    return;
  }
  uint64_t cursor = strtoull(after.c_str(), NULL, 10);
  char output[1025];
  bool lost = false;
  const size_t n = _terminal->readOutput(cursor, output, sizeof(output), lost);
  _terminal->last_seen = millis();
  DynamicJsonDocument doc(1536);
  doc["output"] = output;
  doc["cursor"] = cursor;
  doc["lost"] = lost;
  // A page may end a few bytes early to keep UTF-8 intact.
  doc["more"] = n >= sizeof(output) - 4;
  doc["seq"] = _terminal->queue.sequence;
  doc["done"] = !_terminal->queue.pending;
  doc["closed"] = _terminal->closed;
  if (doc.overflowed()) {
    req->send(503, "application/json", "{\"error\":\"not enough memory\"}");
    return;
  }
  AsyncResponseStream* response = req->beginResponseStream("application/json");
  if (!response) { req->send(503); return; }
  response->addHeader("Cache-Control", "no-store");
  serializeJson(doc, *response);
  req->send(response);
}

void WebConfigServer::handleCliPost(AsyncWebServerRequest* req) {
  if (_mode != MODE_LAN) {
    req->send(403, "application/json",
              "{\"error\":\"terminal requires LAN mode\"}");
    return;
  }
  if (!_cb->supportsCliTerminal()) {
    req->send(404, "application/json",
              "{\"error\":\"terminal unavailable on this role\"}");
    return;
  }
  if (!_cli_enabled) {
    req->send(403, "application/json",
              "{\"error\":\"terminal disabled; set wifi.cli on\"}");
    return;
  }
  if (!checkAuth(req)) { req->send(401, "application/json", "{\"error\":\"auth\"}"); return; }
  if (req->contentLength() > MAX_BODY || req->_tempObject == NULL) {
    req->send(413, "application/json", "{\"error\":\"body too large\"}");
    return;
  }
  const char* body = (const char*)req->_tempObject;
  DynamicJsonDocument doc(6144);
  const auto json_error = body ? deserializeJson(doc, body)
      : DeserializationError(DeserializationError::InvalidInput);
  if (json_error == DeserializationError::NoMemory) {
    req->send(503, "application/json", "{\"error\":\"not enough memory\"}");
    return;
  }
  if (json_error != DeserializationError::Ok) {
    req->send(400, "application/json", "{\"error\":\"bad json\"}");
    return;
  }
  const char* reqid = doc["reqid"] | "";
  if (!wcIsValidReqId(reqid)) {
    req->send(400, "application/json", "{\"error\":\"bad reqid\"}");
    return;
  }
  JsonArray cmds = doc["cmds"];
  if (cmds.isNull()) {
    req->send(400, "application/json", "{\"error\":\"no commands\"}");
    return;
  }

  WCLock lock(_mux);
  uint32_t auth_generation = 0;
  if (!checkAuthLocked(req, &auth_generation)) {
    req->send(401, "application/json", "{\"error\":\"auth\"}");
    return;
  }
  // Replay/Busy exactly as a config save classifies them: a repeated POST is
  // acknowledged rather than executed twice, and a different sequence while one
  // is still draining is refused.
  const WebConfigBatch::State bstate = toSpecState(_batch_state);
  const bool reqid_matches = _batch_kind == BATCH_CLI
      && strcmp(reqid, _batch_reqid) == 0;
  const WebConfigBatch::PostOutcome pre =
      WebConfigBatch::classifyPost(bstate, reqid_matches, 1 /* count unknown yet */, false);
  if (pre == WebConfigBatch::PostOutcome::Replay) {
    StaticJsonDocument<96> ack;
    ack["state"] = (bstate == WebConfigBatch::State::Done) ? "done" : "running";
    ack["total"] = _batch_count;
    ack["reqid"] = (const char*)_batch_reqid;
    if (ack.overflowed()) {
      req->send(503, "application/json", "{\"error\":\"not enough memory\"}");
      return;
    }
    String out;
    serializeJson(ack, out);
    req->send(202, "application/json", out);
    return;
  }
  if (pre == WebConfigBatch::PostOutcome::Busy) {
    StaticJsonDocument<96> bd;
    bd["error"] = "busy";
    bd["reqid"] = (const char*)_batch_reqid;
    if (bd.overflowed()) {
      req->send(503, "application/json", "{\"error\":\"not enough memory\"}");
      return;
    }
    String out;
    serializeJson(bd, out);
    req->send(409, "application/json", out);
    return;
  }

  int count = 0;
  bool defer_reboot = false, seq_sets_pwd = false, seq_sets_ssid = false;
  for (JsonVariant v : cmds) {
    const char* raw = v.as<const char*>();
    if (!raw) continue;
    if (count >= MAX_BATCH) {
      StaticJsonDocument<96> ed;
      ed["error"] = "too many commands";
      ed["max"] = MAX_BATCH;
      if (ed.overflowed()) {
        req->send(503, "application/json", "{\"error\":\"not enough memory\"}");
        return;
      }
      String out;
      serializeJson(ed, out);
      req->send(413, "application/json", out);
      return;
    }
    // Keep ordinary command normalization compatible, but a password is an
    // exact value: preserve its suffix and reject line breaks, never strip them.
    BatchEntry& e = _batch[count];
    int pos = 0;
    bool line_break = false;
    for (const char* p = raw; *p; p++) {
      if (*p == '\r' || *p == '\n') { line_break = true; continue; }
      if (pos == 0 && (*p == ' ' || *p == '\t')) continue;   // leading space
      if (pos >= (int)sizeof(e.cmd) - 1) {
        req->send(400, "application/json", "{\"error\":\"command too long\"}");
        return;
      }
      e.cmd[pos++] = *p;
    }
    e.cmd[pos] = 0;
    if (wcCliEchoesSecret(e.cmd)) {
      if (line_break) {
        req->send(400, "application/json", "{\"error\":\"admin password must not contain line breaks\"}");
        return;
      }
      mesh::cli::normalizeCommandVerb(e.cmd);
    } else {
      while (pos > 0 && (e.cmd[pos - 1] == ' ' || e.cmd[pos - 1] == '\t')) pos--;
      e.cmd[pos] = 0;
    }
    if (pos == 0) continue;
    // Reject before anything runs, so a sequence never half-applies and then
    // stops on a command that was never going to work here.
    const char* why = wcCliUnavailable(e.cmd);
    if (why) {
      StaticJsonDocument<256> ed;
      ed["error"] = why;
      if (ed.overflowed()) {
        req->send(503, "application/json", "{\"error\":\"not enough memory\"}");
        return;
      }
      String out;
      serializeJson(ed, out);
      req->send(400, "application/json", out);
      return;
    }
    e.key[0] = 0;                       // CLI entries have no config key
    if (wcIsDeferredReboot(e.cmd)) defer_reboot = true;
    if (wcCliEchoesSecret(e.cmd)) seq_sets_pwd = true;
    if (strncmp(e.cmd, "set wifi.ssid ", 14) == 0) seq_sets_ssid = true;
    count++;
  }
  if (count == 0) {
    req->send(400, "application/json", "{\"error\":\"no commands\"}");
    return;
  }
  // Stopping the portal ends the batch, so it may only be the last command.
  for (int i = 0; i + 1 < count; i++) {
    if (strcmp(_batch[i].cmd, "stop webconfig") == 0) {
      req->send(400, "application/json",
                "{\"error\":\"stop webconfig must be the last command\"}");
      return;
    }
  }

  // The same invariant handleConfigPost enforces, and for the same reason: the
  // reboot is what commits first onboarding, and a node that reboots onto the
  // LAN still holding the factory password is a known credential on someone
  // else's network. The terminal warned about this client-side, which is a
  // reminder, not a rule -- a pasted script or a direct POST ignored it.
  if (_mode == MODE_SETUP && _initial_setup && !seq_sets_pwd && !_admin_pwd_set &&
      (defer_reboot || seq_sets_ssid)) {
    req->send(400, "application/json",
              "{\"error\":\"admin password required for initial setup -- "
              "run `password <new-password>` first\"}");
    return;
  }

  StaticJsonDocument<96> ack;
  ack["state"] = "running";
  ack["total"] = count;
  ack["reqid"] = reqid;
  if (ack.overflowed()) {
    req->send(503, "application/json", "{\"error\":\"not enough memory\"}");
    return;
  }
  const size_t response_length = measureJson(ack);
  AsyncResponseStream* res = req->beginResponseStream("application/json", response_length);
  if (!res) { req->send(503); return; }
  serializeJson(ack, *res);
  if (res->available() != response_length) {
    delete res;
    req->send(503, "application/json", "{\"error\":\"not enough memory\"}");
    return;
  }
  res->setCode(202);

  _batch_kind = BATCH_CLI;
  _batch_count = count;
  _batch_next = 0;
  _batch_reboot = defer_reboot;
  _batch_reboot_armed = false;
  _batch_all_ok = true;
  beginBatchAuthorizationLocked(auth_generation);
  strncpy(_batch_reqid, reqid, sizeof(_batch_reqid) - 1);
  _batch_reqid[sizeof(_batch_reqid) - 1] = 0;
  _batch_state = BATCH_PENDING;         // tick() picks it up on the loop task
  mesh::usbDebugPort().printf(
      "WC: cli POST accepted, %d cmds, reboot=%d\n",
      count, (int)defer_reboot);

  req->send(res);
}

void WebConfigServer::handleCliResult(AsyncWebServerRequest* req) {
  if (_mode != MODE_LAN) {
    req->send(403, "application/json",
              "{\"error\":\"terminal requires LAN mode\"}");
    return;
  }
  if (!_cb->supportsCliTerminal()) {
    req->send(404, "application/json",
              "{\"error\":\"terminal unavailable on this role\"}");
    return;
  }
  if (!_cli_enabled) {
    req->send(403, "application/json",
              "{\"error\":\"terminal disabled; set wifi.cli on\"}");
    return;
  }
  if (!req->hasParam("reqid")) {
    req->send(400, "application/json", "{\"error\":\"bad reqid\"}");
    return;
  }
  String requested_reqid = req->getParam("reqid")->value();
  if (!wcIsValidReqId(requested_reqid.c_str())) {
    req->send(400, "application/json", "{\"error\":\"bad reqid\"}");
    return;
  }
  int from = 0;
  if (req->hasParam("from")) {
    from = req->getParam("from")->value().toInt();
    if (from < 0) from = 0;
  }

  WCLock lock(_mux);
  const bool authenticated = checkAuthLocked(req);
  const bool receipt_only = !authenticated && resultReceiptAllowedLocked(
      req, requested_reqid.c_str(), BATCH_CLI, millis());
  if (!authenticated && !receipt_only) {
    req->send(401, "application/json", "{\"error\":\"auth\"}");
    return;
  }
  // A config save occupying the slot is not this client's sequence, whatever
  // the reqid says; treat it as unknown rather than serving `set` results
  // through the terminal's reader.
  const bool mine = (_batch_kind == BATCH_CLI) &&
                    (strcmp(requested_reqid.c_str(), _batch_reqid) == 0);
  const WebConfigBatch::ResultOutcome outcome =
      WebConfigBatch::classifyResult(toSpecState(_batch_state), mine);
  if (outcome == WebConfigBatch::ResultOutcome::Idle) {
    StaticJsonDocument<64> idle;
    idle["state"] = "idle";
    idle["reqid"] = requested_reqid;
    if (idle.overflowed()) {
      req->send(503, "application/json", "{\"error\":\"not enough memory\"}");
      return;
    }
    String out;
    serializeJson(idle, out);
    req->send(200, "application/json", out);
    return;
  }
  if (outcome == WebConfigBatch::ResultOutcome::Unknown) {
    req->send(404, "application/json", "{\"error\":\"unknown request\"}");
    return;
  }

  // Results stream: hand back whatever has drained since the client's cursor,
  // capped so the document stays small on the async_tcp task.
  const int produced = _batch_next;
  const int page = WebConfigBatch::cliPageCount(from, produced, WebConfigBatch::kCliResultPage);
  const bool final_read = WebConfigBatch::cliReadIsFinal(toSpecState(_batch_state),
                                                         from, page, _batch_count);
  DynamicJsonDocument doc(4096);
  doc["state"] = final_read ? "done" : "running";
  doc["reqid"] = (const char*)_batch_reqid;
  doc["total"] = _batch_count;
  doc["from"] = from;
  doc["reauth_required"] = _batch_reauth_required && !authenticated;
  JsonArray results = doc.createNestedArray("results");
  for (int i = from; i < from + page; i++) {
    JsonObject r = results.createNestedObject();
    // The command is deliberately NOT echoed: it may hold a password or token,
    // and the client already has the sequence it sent. It matches by index.
    const bool failed = WebConfigBatch::cliReplyIsFailure(_batch[i].reply);
    r["ok"] = !failed;
    // Receipt authority is deliberately weaker than an authenticated terminal.
    // Do not rely on a growing list of secret getters or echoing commands.
    r["reply"] = !receipt_only ? (const char*)_batch[i].reply
        : failed ? "Error: command failed; sign in again for details"
        : WebConfigBatch::cliWriteSucceeded(_batch[i].reply) ? "OK"
        : "Sign in again to read this result";
  }
  const bool arm_reboot = final_read && WebConfigBatch::shouldArmConfirmReboot(
      toSpecState(_batch_state), _batch_reboot, _batch_all_ok, _batch_reboot_armed);
  if (final_read) {
    doc["all_ok"] = _batch_all_ok;
    const bool rebooting = WebConfigBatch::cliRebootAllowed(_batch_reboot, _batch_all_ok);
    doc["reboot"] = rebooting;
    // Tell the operator why a `reboot` they asked for is not happening.
    if (_batch_reboot && !_batch_all_ok) doc["reboot_withheld"] = true;
  }
  if (doc.overflowed()) {
    req->send(503, "application/json", "{\"error\":\"not enough memory\"}");
    return;
  }
  AsyncResponseStream* res = req->beginResponseStream("application/json");
  if (!res) { req->send(503); return; }
  const size_t response_length = measureJson(doc);
  serializeJson(doc, *res);
  if (res->available() != response_length) {
    delete res;
    req->send(503, "application/json", "{\"error\":\"not enough memory\"}");
    return;
  }
  if (final_read && _batch_reauth_required && !_batch_reauth_delivered) {
    _batch_reauth_delivered = true;
    if (_ap_rekey_generation)
      _ap_rekey_after = WebConfigBatch::scheduleAt(millis(), 3000);
  }
  if (arm_reboot) {
    _batch_reboot_armed = true;
    _reboot_at = WebConfigBatch::confirmRebootAt(millis());
  }
  req->send(res);
}

void WebConfigServer::handleStats(AsyncWebServerRequest* req) {
  if (_mode == MODE_OFF) { req->send(503); return; }
  if (!checkAuth(req)) { req->send(401, "application/json", "{\"error\":\"auth\"}"); return; }
  uint32_t until = millis() + 15000;
  if (until == 0) until = 1;
  _stats_wanted_until = until;  // tick() refreshes the snapshot while polled

  WCLock lock(_mux);
  if (_stats_json[0] == 0) {
    req->send(200, "application/json", "{\"state\":\"pending\"}");
    return;
  }
  req->send(200, "application/json", _stats_json);
}

void WebConfigServer::handleScan(AsyncWebServerRequest* req) {
  if (_mode == MODE_OFF) { req->send(503); return; }
  if (!checkAuth(req)) { req->send(401, "application/json", "{\"error\":\"auth\"}"); return; }

  int n = WiFi.scanComplete();
  if (req->hasParam("rescan") && n >= 0) {
    WiFi.scanDelete();
    n = WIFI_SCAN_FAILED;
  }
  if (_mode == MODE_SETUP && n == WIFI_SCAN_FAILED && !req->hasParam("rescan")) {
    // A failed pre-AP scan still permits manual SSID entry. Leave the AP on
    // its home channel until the operator explicitly requests another scan.
    req->send(200, "application/json",
              "{\"state\":\"done\",\"networks\":[],\"scan_failed\":true}");
    return;
  }
  if (n == WIFI_SCAN_FAILED) {
    WiFi.scanNetworks(true, false, false, 300,
                      mesh::wifi::stationScanChannel());
    req->send(200, "application/json", "{\"state\":\"scanning\"}");
    return;
  }
  if (n < 0) {  // WIFI_SCAN_RUNNING
    req->send(200, "application/json", "{\"state\":\"scanning\"}");
    return;
  }
  DynamicJsonDocument doc(3072);
  doc["state"] = "done";
  JsonArray nets = doc.createNestedArray("networks");
  for (int i = 0; i < n && i < 20; i++) {
    JsonObject net = nets.createNestedObject();
    net["ssid"] = WiFi.SSID(i);
    net["rssi"] = WiFi.RSSI(i);
    net["enc"] = WiFi.encryptionType(i) != WIFI_AUTH_OPEN;
    net["channel"] = WiFi.channel(i);
  }
  if (doc.overflowed()) {
    req->send(503, "application/json", "{\"error\":\"not enough memory\"}");
    return;
  }
  AsyncResponseStream* res = req->beginResponseStream("application/json");
  if (!res) { req->send(503); return; }
  serializeJson(doc, *res);
  req->send(res);
}

void WebConfigServer::handlePresets(AsyncWebServerRequest* req) {
  if (_mode == MODE_OFF) { req->send(503); return; }
  _last_activity = millis();
  noteNetworkActivity();
#ifdef WITH_MQTT_BRIDGE
  if (_mqtt_prefs == NULL) {
    req->send(200, "application/json", "{\"presets\":[]}");
    return;
  }
  DynamicJsonDocument doc(3072);
  JsonArray arr = doc.createNestedArray("presets");
  for (int i = 0; i < MQTT_PRESET_COUNT; i++) {
    const MQTTPresetDef& p = MQTT_PRESETS[i];
    JsonObject o = arr.createNestedObject();
    o["name"] = p.name;
    // What the UI must collect for this preset to connect
    if (p.topic_style == MQTT_TOPIC_MESHRANK) {
      o["needs"] = "token";
    } else if (mqttPresetNeedsSlotUsername(&p) && mqttPresetNeedsSlotPassword(&p)) {
      o["needs"] = "userpass";
    } else if (mqttPresetNeedsSlotPassword(&p)) {
      o["needs"] = "password";
    } else if (mqttPresetNeedsSlotUsername(&p)) {
      o["needs"] = "userpass";
    } else {
      o["needs"] = "none";
    }
  }
  if (doc.overflowed()) {
    req->send(503, "application/json", "{\"error\":\"not enough memory\"}");
    return;
  }
  AsyncResponseStream* res = req->beginResponseStream("application/json");
  if (!res) { req->send(503); return; }
  serializeJson(doc, *res);
  req->send(res);
#else
  req->send(200, "application/json", "{\"presets\":[]}");
#endif
}

void WebConfigServer::handleReboot(AsyncWebServerRequest* req) {
  if (_mode == MODE_OFF) { req->send(503); return; }
  if (!checkAuth(req)) { req->send(401, "application/json", "{\"error\":\"auth\"}"); return; }
  _reboot_at = millis() + 1500;
  if (_reboot_at == 0) _reboot_at = 1;
  req->send(200, "application/json", "{\"ok\":true}");
}

void WebConfigServer::handlePortalExit(AsyncWebServerRequest* req) {
  // Setup mode only: switch captive probes to native "success" replies so the
  // OS sign-in sheet can be dismissed (iOS: "Done") without dropping the WiFi;
  // the user then continues at http://<softAP IP>/ in their real browser,
  // which survives the phone sleeping (the captive sheet does not).
  if (_mode != MODE_SETUP || !req->client() || req->client()->localIP() != WiFi.softAPIP()) {
    req->send(404); return;
  }
  const uint32_t client = req->client()->getRemoteAddress();
  {
    WCLock lock(_mux);
    if (client && std::find(std::begin(_captive_released), std::end(_captive_released), client)
                      == std::end(_captive_released)) {
      _captive_released[_next_captive_release++ % 4] = client;
    }
  }
  _last_activity = millis();
  char body[64];
  snprintf(body, sizeof(body), "{\"ok\":true,\"url\":\"http://%s/\"}",
           WiFi.softAPIP().toString().c_str());
  req->send(200, "application/json", body);
}

void WebConfigServer::handleNotFound(AsyncWebServerRequest* req) {
  // Captive-portal probes (/generate_204, /hotspot-detect.html, /ncsi.txt,
  // /connecttest.txt, ...) all land here; a redirect to the portal makes the
  // phone pop its sign-in sheet.
  if (_mode == MODE_SETUP && req->method() == HTTP_GET) {
    const uint32_t client = req->client() ? req->client()->getRemoteAddress() : 0;
    bool released;
    {
      WCLock lock(_mux);
      released = client && std::find(std::begin(_captive_released), std::end(_captive_released), client)
                               != std::end(_captive_released);
    }
    if (released) {
      // Answer each OS's connectivity check natively so the sheet reports
      // success and can be closed. Deliberately does NOT bump _last_activity:
      // background probes must not hold the portal open past the idle timeout.
      const String& url = req->url();
      if (url.indexOf("generate_204") >= 0 || url.indexOf("gen_204") >= 0) {
        req->send(204);                                       // Android
      } else if (url.indexOf("hotspot-detect") >= 0 || url.indexOf("success") >= 0) {
        if (!webConfigClientAcceptsGzip(req)) { webConfigRejectEncoding(req); return; }
        AsyncWebServerResponse* res = req->beginResponse(
            200, "text/html; charset=utf-8", WEBCONFIG_HTML_SUCCESS,
            WEBCONFIG_HTML_SUCCESS_LEN);
        res->addHeader("Content-Encoding", "gzip");
        res->addHeader("Vary", "Accept-Encoding");
        res->addHeader("Cache-Control", "no-store");
        req->send(res);                                      // Apple CNA
      } else if (url.indexOf("ncsi.txt") >= 0) {
        req->send(200, "text/plain", "Microsoft NCSI");        // Windows
      } else if (url.indexOf("connecttest.txt") >= 0) {
        req->send(200, "text/plain", "Microsoft Connect Test");
      } else {
        req->send(404);
      }
      return;
    }
    _last_activity = millis();
    req->redirect(String("http://") + WiFi.softAPIP().toString() + "/");
    return;
  }
  req->send(404);
}

#endif  // WITH_WEBCONFIG
