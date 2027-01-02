#include <helpers/FloodProfilePolicy.h>
#if defined(NRF52_PLATFORM) && defined(ENABLE_OTA)
#include <Adafruit_LittleFS.h>
#include <helpers/nrf52/BootStorageGuard.h>
#endif
#if defined(ESP32_PLATFORM) && MESH_ENABLE_FHSS
#include <helpers/esp32/ScanWorker.h>
#endif
#include <helpers/CLIReplyText.h>
#include "MyMesh.h"
#include <helpers/ArduinoHelpers.h>
#if MESH_ENABLE_FHSS
#include <helpers/FrequencyHoppingCLI.h>
#endif
#if defined(ESP32_PLATFORM) && (defined(WITH_MQTT_BRIDGE) || defined(NETWORK_PREFER_ETHERNET))
#include <helpers/esp32/ObserverHostname.h>
#endif
#include <helpers/BatteryCutoff.h>
#include <helpers/HardwareCommand.h>
#include <helpers/ui/DisplayNightLocation.h>
#if MESH_FLOOD_RULE_ACTIVITY_RTC
using RepeaterActivity = mesh::flood_activity::Week<FLOOD_PACKET_FILTER_SLOTS, uint64_t>;
extern "C" {
RTC_SLOW_ATTR __attribute__((used)) RepeaterActivity::Storage mesh_flood_rule_activity_rtc = {};
}
void* mesh::flood_activity::rtcHistory() { return mesh_flood_rule_activity_rtc; }
#endif
#if MESH_STM32_COMPACT_RX_DELAY
#include <helpers/stm32/CompanionRxDelay.h>
#endif

#if FLOOD_ADVERT_RTC_FAST_SLOTS
alignas(4) RTC_FAST_ATTR static mesh::FloodAdvertLimiter::Entry
    repeater_rtc_advert_fast[FLOOD_ADVERT_RTC_FAST_SLOTS];
#endif
#if FLOOD_ADVERT_RTC_SLOW_SLOTS
alignas(4) RTC_SLOW_ATTR static mesh::FloodAdvertLimiter::Entry
    repeater_rtc_advert_slow[FLOOD_ADVERT_RTC_SLOW_SLOTS];
#endif
#if FLOOD_ADVERT_RTC_FAST_SLOTS || FLOOD_ADVERT_RTC_SLOW_SLOTS
mesh::FloodAdvertLimiter::Entry* repeaterRtcAdvertFastBank() {
#if FLOOD_ADVERT_RTC_FAST_SLOTS
  return repeater_rtc_advert_fast;
#else
  return nullptr;
#endif
}
mesh::FloodAdvertLimiter::Entry* repeaterRtcAdvertSlowBank() {
#if FLOOD_ADVERT_RTC_SLOW_SLOTS
  return repeater_rtc_advert_slow;
#else
  return nullptr;
#endif
}
#endif
#include <helpers/DefaultPasswordWarning.h>
#if defined(HELTEC_V4_R8_TFT) && defined(HELTEC_TFT_RUNTIME_ROTATION) \
    && HELTEC_TFT_RUNTIME_ROTATION == 1
#include <helpers/ui/DisplayRotationSettings.h>
#endif
#if defined(ESP32_PLATFORM)
#include <helpers/esp32/BootFileSystem.h>
#include <helpers/esp32/CpuClockPolicy.h>
#include <helpers/esp32/WiFiCoordinator.h>
#if defined(NETWORK_PREFER_ETHERNET)
#include <helpers/NetworkLink.h>
#include <helpers/Esp32SpiEthernet.h>
#endif
#include <helpers/esp32/InfrastructureBridgeCoordinator.h>
#if defined(WITH_WEBCONFIG) || defined(WITH_MQTT_BRIDGE) || defined(WITH_ESPNOW_BRIDGE) || defined(WITH_UDP_BRIDGE) \
    || defined(LIGHTWEIGHT_WIFI_OTA) || (defined(ADMIN_PASSWORD) && !defined(DISABLE_WIFI_OTA))
#include <WiFi.h>
#include <esp_wifi.h>
#endif
#endif
#if defined(WITH_UDP_BRIDGE)
#include <helpers/esp32/WiFiCredentials.h>
#include <helpers/esp32/WiFiStationPolicy.h>
#include <helpers/esp32/WiFiStationPower.h>
#endif
#include <helpers/UsbLogging.h>
#include <helpers/MorseLoopPolicy.h>
#include <helpers/HilStartupTrace.h>
#include <helpers/FileRead.h>
#if MESH_ENABLE_FLEET_CONTROL
#include <helpers/FleetLocation.h>
#endif
#if MESH_ENABLE_TELEMETRY_HISTORY || defined(ESP32_PLATFORM)
#include <helpers/FilePresence.h>
#if defined(NRF52_PLATFORM) || defined(STM32_PLATFORM)
#include <helpers/AtomicFileWriter.h>
#else
#include <helpers/ContactFileTransaction.h>
#endif
#endif
#if MESH_ENABLE_TELEMETRY_HISTORY
#include <helpers/TelemetryDailyExtremaCLI.h>
#endif
#include <helpers/radiolib/RadioPowerLimits.h>
#include <helpers/radiolib/RxBoostedGainDefaults.h>
#include <helpers/SmallTableSort.h>
#include <algorithm>
#include <new>       // std::nothrow (heap-allocated flood rule table)
#include <stdlib.h>
#include <helpers/CLICommandUtils.h>
#include <helpers/FloodCommandAliases.h>
#if defined(NRF52_POWER_MANAGEMENT)
#include <helpers/NRF52VoltagePolicy.h>
#endif
#include <helpers/ClientACLCLI.h>
#include <helpers/GuestCLI.h>
#include <helpers/ReadOnlyTelemetryQuery.h>
#include <helpers/ClientACLResponse.h>
#include <helpers/sensors/LPPDataHelpers.h>
#include <helpers/ClockSyncUtils.h>
#include <helpers/ClientLoginPersistence.h>
#include <helpers/ClientPathObservation.h>
#include <helpers/ClientPathPersistence.h>
#include <helpers/DatagramPayloadLimits.h>
#include <helpers/FloodFilterPolicy.h>
#include <helpers/FloodRuleCLI.h>
#include <helpers/ConfigRules.h>
#include <helpers/LazyPersistence.h>
#include <helpers/PowerManagementUtils.h>
#include <helpers/RegionNameUtils.h>
#if MESH_PACKET_LOGGING
#include <helpers/SerialPacketLog.h>
#endif
#if defined(USE_LR2021)
#include <helpers/radiolib/LR2021SideDetectorConfig.h>
#if defined(USE_LR2021) && defined(MESHNOLOGY_W12) && defined(MESH_ENABLE_LR2021_AUTO_XTRIM) && MESH_ENABLE_LR2021_AUTO_XTRIM
#include <helpers/radiolib/LR2021CalibrationSettings.h>
#endif
#endif
#include <helpers/radiolib/RXPowerSaving.h>
#include <helpers/RxReservePacketManager.h>
#ifdef WITH_WEBCONFIG
#include <WiFi.h>
#endif
#include <helpers/OtaChannel.h>
#if MESH_ENABLE_TELEMETRY_HISTORY && defined(STM32_PLATFORM)
#include <sys/types.h>
extern "C" caddr_t _sbrk(int increment);
#endif
#if defined(WITH_MQTT_NEIGHBORS)
#include <helpers/MQTTConnectionPolicy.h>  // kSyncedClockEpoch
#include <helpers/MQTTNeighborsPolicy.h>
#endif

/* ------------------------------ Config -------------------------------- */

#ifndef LORA_FREQ
  #define LORA_FREQ 915.0
#endif
#ifndef LORA_BW
  #define LORA_BW 250
#endif
#ifndef LORA_SF
  #define LORA_SF 10
#endif
#ifndef LORA_CR
  #define LORA_CR 5
#endif
#ifndef LORA_TX_POWER
  #define LORA_TX_POWER 20
#endif

#ifndef DEFAULT_ADVERT_INTERVAL_MINUTES
  #define DEFAULT_ADVERT_INTERVAL_MINUTES 2
#endif
#ifndef DEFAULT_FLOOD_ADVERT_INTERVAL_HOURS
  #define DEFAULT_FLOOD_ADVERT_INTERVAL_HOURS 47
#endif
#ifndef DEFAULT_RX_DELAY_BASE
  #define DEFAULT_RX_DELAY_BASE 0.0f
#endif
#ifndef DEFAULT_MULTI_ACKS
  #define DEFAULT_MULTI_ACKS 0
#endif
#ifndef DEFAULT_PATH_HASH_MODE
  #define DEFAULT_PATH_HASH_MODE 0
#endif
#ifndef DEFAULT_LOOP_DETECT
  #define DEFAULT_LOOP_DETECT LOOP_DETECT_MINIMAL
#endif

#ifndef ADVERT_NAME
  #define ADVERT_NAME "repeater"
#endif
#ifndef ADVERT_LAT
  #define ADVERT_LAT 0.0
#endif
#ifndef ADVERT_LON
  #define ADVERT_LON 0.0
#endif

#ifndef ADMIN_PASSWORD
  #define ADMIN_PASSWORD "password"
#endif

#ifndef SERVER_RESPONSE_DELAY
  #define SERVER_RESPONSE_DELAY 300
#endif

#ifndef TXT_ACK_DELAY
  #define TXT_ACK_DELAY 200
#endif

#define FIRMWARE_VER_LEVEL       2

static constexpr uint32_t LOGIN_PATH_OBSERVATION_TIMEOUT_MS = 60000UL;

#define REQ_TYPE_GET_STATUS         0x01 // same as _GET_STATS
#define REQ_TYPE_KEEP_ALIVE         0x02
#define REQ_TYPE_GET_TELEMETRY_DATA 0x03
#define REQ_TYPE_GET_ACCESS_LIST    0x05
#define REQ_TYPE_GET_NEIGHBOURS     0x06
#define REQ_TYPE_GET_OWNER_INFO     0x07     // FIRMWARE_VER_LEVEL >= 2

#define RESP_SERVER_LOGIN_OK        0 // response to ANON_REQ

// createDatagram() rejects a reply beyond this plaintext limit after the MAC
// and worst-case cipher padding are added. Exporters must stay within it or no
// reply is transmitted.
static constexpr size_t MAX_ANON_REPLY_LEN =
    DatagramPayloadLimits::maxPlaintext(
        MAX_PACKET_PAYLOAD, CIPHER_MAC_SIZE, CIPHER_BLOCK_SIZE);
static_assert(MAX_ANON_REPLY_LEN >= 8, "anonymous reply prefix must fit");

#define ANON_REQ_TYPE_REGIONS      0x01
#define ANON_REQ_TYPE_OWNER        0x02
#define ANON_REQ_TYPE_BASIC        0x03   // just remote clock

#define CLI_REPLY_DELAY_MILLIS      600
#define ZERO_HOP_CLI_REPLY_DELAY_MILLIS 300

#if MESH_ENABLE_HOST_CLI
static_assert(mesh::HostCliBridge::REMOTE_REPLY_MAX
                  == mesh::RemoteCliReplyCache::MAX_REPLY_TEXT,
              "host CLI and remote CLI reply limits must stay aligned");
#endif

// Max time to flush the outbound queue (START alert + CLI reply) before the OTA
// teardown blocks the loop until reboot. Best-effort: exits early once the queue
// drains (immediate on a healthy node), caps the wait on a jammed/duty-limited
// channel so an update is never stalled indefinitely.
#define OTA_TX_DRAIN_TIMEOUT_MS     5000

// Bench mitigation for a residual ThinkNode M7 race after a clean MQTT stop:
// the bridge task acknowledges after client teardown but before its own
// FreeRTOS stack/TCB has necessarily been reclaimed. OTA allocates a large task
// immediately afterward; 25 ms still failed intermittently and 100 ms passed
// five consecutive one-slot update cycles in observer-firmware-dev.
#define OTA_MQTT_STOP_SETTLE_MS      100

#define LAZY_CONTACTS_WRITE_DELAY    5000

#define LEGACY_FLOOD_CHANNEL_BLOCK_FILE "/flood_ch_block"
#define LEGACY_FLOOD_CHANNEL_BLOCK_SLOTS 15
#define LEGACY_FLOOD_CHANNEL_BLOCK_NAME_LEN 32
#define LEGACY_FLOOD_CHANNEL_BLOCK_HOPS_INHERIT 0xFE
#define FLOOD_PACKET_FILTER_FILE      "/flood_filter"
#define FLOOD_PACKET_FILTER_TEMP_FILE "/flood_filter.tmp"
#define FLOOD_PACKET_FILTER_BACKUP_FILE "/flood_filter.bak"
#define FLOOD_WARDRIVING_DEFAULTS_FILE  "/flood_wd2"
#define FLOOD_UNSCOPED_DEFAULTS_FILE   "/flood_h10"
#define FLOOD_BYTE_DEFAULTS_FILE       "/flood_by"
#define FLOOD_ANON_DEFAULTS_FILE       "/flood_anon"
#define FLOOD_PACKET_FILTER_BLACKLIST_FILE "/flood_filter_bl"
#define FLOOD_CHANNEL_SCOPE_FILE      "/flood_ch_scope"
#define FLOOD_CHANNEL_SCOPE_TEMP_FILE "/flood_ch_scope.tmp"
#define FLOOD_POLICY_SECTION_MAGIC    "FPS1"
#define FLOOD_CHANNEL_SCOPE_REQUIRE_FILE "/flood_ch_req"
#define FLOOD_CHANNEL_SCOPE_REQUIRE_TEMP_FILE "/flood_ch_req.tmp"
#define FLOOD_GROUP_MODERATION_FILE   "/flood_grp_mod"
#define FLOOD_GROUP_MODERATION_TEMP_FILE "/flood_grp_mod.tmp"
#define FLOOD_GROUP_MODERATION_BACKUP_FILE "/flood_grp_mod.bak"
#define CLOCK_SYNC_PREFS_FILE         "/clock_sync"
#define DEFAULT_WARDRIVING_CHANNEL       "#wardriving"
static const char FLOOD_PACKET_FILTER_USAGE[] =
#if MESH_ENABLE_FLOOD_RULE_ENGINE
    "Err - use: set flood.rule[.n] type=<type> [hops=<range>] [...]";
#else
    MESH_CLI_REPLY_TEXT("Err - use: set flood.filter[.n] <type> [hops] [path=blacklist] [scope=<name>] [require=region] [tx=slow] [suspend=tempradio]", "Err - set flood.filter[.n] <type> [hops] [path=blacklist] [scope=<name>] [require=region] [tx=slow] [suspend=tempradio]");
#endif
static const char FLOOD_PACKET_FILTER_DUPLICATE[] =
    "Err - duplicate filter option";
static const char FLOOD_CHANNEL_SCOPE_USAGE[] =
#if defined(STM32_PLATFORM)
    "Err - bad scope matcher";
#else
    "Err - use: set flood.channel.scope[.n] <match> <region|scope=name> [...]";
#endif
#ifndef DEFAULT_WARDRIVING_MAX_HOPS
  #define DEFAULT_WARDRIVING_MAX_HOPS 2
#endif

#ifndef REPEATERS_CHANNEL_KEY_HEX
  #define REPEATERS_CHANNEL_KEY_HEX "89db441e2814dccf0dbd2e8cc5f501a3"
#endif
#ifndef BATT_MIN_MILLIVOLTS
  #define BATT_MIN_MILLIVOLTS 3000
#endif
#ifndef BATT_MAX_MILLIVOLTS
  #define BATT_MAX_MILLIVOLTS 4200
#endif

#define LOW_BATTERY_MIN_VALID_MV       1000
#define LOW_BATTERY_STARTUP_DELAY      (30ULL * 60ULL * 1000ULL)
#define LOW_BATTERY_CHECK_INTERVAL     (30UL * 60UL * 1000UL)
#define LOW_BATTERY_ALERT_INTERVAL     (12UL * 60UL * 60UL * 1000UL)
#if MESH_ENABLE_TELEMETRY_HISTORY
#define TELEMETRY_GPS_HEAP_RESERVE_BYTES 2048U
#define TELEMETRY_HISTORY_TX_PREFS_FILE "/telemetry_tx"
static const uint64_t TELEMETRY_HISTORY_TX_RETRY_MILLIS =
    30ULL * 60ULL * 1000ULL;
static const uint64_t TELEMETRY_HISTORY_TX_PACKET_SPACING_MILLIS = 90000ULL;
static const uint8_t TELEMETRY_HISTORY_TX_DEFAULT_DAYS = 2U;
static const uint8_t TELEMETRY_HISTORY_TX_MAX_DAYS = 30U;
static const uint8_t TELEMETRY_HISTORY_TX_TEMPERATURE = 1U;
static const uint8_t TELEMETRY_HISTORY_TX_VOLTAGE = 2U;
static const uint8_t TELEMETRY_HISTORY_TX_EXTERNAL_VOLTAGE = 4U;
static const uint8_t TELEMETRY_HISTORY_TX_NOISE = 8U;
static const uint8_t TELEMETRY_HISTORY_TX_NOISE2 = 16U;
static const uint8_t TELEMETRY_HISTORY_TX_ALL_TYPES = 31U;
#endif

#define CLOCK_SYNC_VALID_YEARS 10

#if MESH_ENABLE_TELEMETRY_HISTORY
static size_t telemetryFreeHeapBytes() {
#if defined(ESP_PLATFORM)
  return (size_t)ESP.getFreeHeap();
#elif defined(NRF52_PLATFORM)
  const int free_bytes = dbgHeapFree();
  return free_bytes > 0 ? (size_t)free_bytes : 0;
#elif defined(RP2040_PLATFORM)
  const int free_bytes = rp2040.getFreeHeap();
  return free_bytes > 0 ? (size_t)free_bytes : 0;
#elif defined(STM32_PLATFORM)
  uint8_t stack_marker;
  const caddr_t heap_end = _sbrk(0);
  if (heap_end == (caddr_t)-1) return 0;
  const uintptr_t stack_address = (uintptr_t)&stack_marker;
  const uintptr_t heap_address = (uintptr_t)heap_end;
  return stack_address > heap_address ? stack_address - heap_address : 0;
#else
  return 0;
#endif
}

static bool parseTelemetryGpsDays(const char* args, uint8_t& days) {
  while (*args == ' ') args++;
  if (*args < '0' || *args > '9') return false;

  unsigned parsed = 0;
  while (*args >= '0' && *args <= '9') {
    parsed = parsed * 10U + (unsigned)(*args++ - '0');
    if (parsed > mesh::TelemetryHistory::GPS_MAX_RETENTION_DAYS) return false;
  }
  while (*args == ' ') args++;
  if (*args != 0 || parsed < 1U) return false;
  days = (uint8_t)parsed;
  return true;
}
#endif

enum ClockSyncSource : uint8_t {
  CLOCK_SYNC_SOURCE_NONE = 0,
  CLOCK_SYNC_SOURCE_MESH = 1,
  CLOCK_SYNC_SOURCE_INTERNET = 2
};

enum ClockSyncResult : uint8_t {
  CLOCK_SYNC_RESULT_WAITING = 0,
  CLOCK_SYNC_RESULT_COLLECTING = 1,
  CLOCK_SYNC_RESULT_INTERNET_PENDING = 2,
  CLOCK_SYNC_RESULT_NO_CONSENSUS = 3,
  CLOCK_SYNC_RESULT_INTERNET_UNAVAILABLE = 4,
  CLOCK_SYNC_RESULT_WITHIN_DRIFT = 5,
  CLOCK_SYNC_RESULT_CORRECTED_FORWARD = 6,
  CLOCK_SYNC_RESULT_CORRECTED_BACKWARD = 7
};

static constexpr bool clockSyncLeapYear(uint16_t year) {
  return (year % 4U == 0 && year % 100U != 0) || year % 400U == 0;
}

// RTClib represents dates as an offset from 2000 and counts a leap day every
// four years. Evaluate that same arithmetic at compile time for build epochs;
// the small scheduler must not retain runtime calendar conversion just to
// compare its clock with a constant boundary.
static constexpr uint32_t clockSyncDaysBeforeYear(uint16_t year_offset) {
  return 365UL * year_offset + (year_offset + 3U) / 4U;
}

static constexpr uint16_t clockSyncYearFromDays(uint16_t days) {
  return (days / 1461U) * 4U
      + (days % 1461U == 0 ? 0 : (days % 1461U - 1U) / 365U);
}

static constexpr uint8_t clockSyncMonthFromDays(uint16_t year_offset, uint16_t days) {
  return days < 31 ? 1 : days < 59U + (year_offset % 4U == 0) ? 2
      : 3U + (5U * (days - 59U - (year_offset % 4U == 0)) + 2U) / 153U;
}

static constexpr uint16_t clockSyncDaysBeforeMonth(uint16_t year_offset, uint8_t month) {
  return month <= 2 ? (month - 1U) * 31U
      : 59U + (year_offset % 4U == 0) + (153U * (month - 3U) + 2U) / 5U;
}

struct ClockSyncBuildDate {
  uint16_t year_offset;
  uint8_t month, day;
  uint32_t second_of_day;
  constexpr explicit ClockSyncBuildDate(uint32_t epoch)
      : year_offset(clockSyncYearFromDays(uint16_t((epoch - 946684800UL) / 86400UL))),
        month(clockSyncMonthFromDays(year_offset,
            uint16_t((epoch - 946684800UL) / 86400UL) - clockSyncDaysBeforeYear(year_offset))),
        day(uint16_t((epoch - 946684800UL) / 86400UL)
            - clockSyncDaysBeforeYear(year_offset) - clockSyncDaysBeforeMonth(year_offset, month) + 1U),
        second_of_day((epoch - 946684800UL) % 86400UL) {}
};

static constexpr uint8_t clockSyncYearOffset(uint16_t year) {
  return year >= 2000 ? year - 2000 : year;
}

static constexpr uint32_t clockSyncUpperEpoch(ClockSyncBuildDate built, uint16_t upper_year) {
  return 946684800UL + built.second_of_day + 86400UL * uint16_t(
      clockSyncDaysBeforeYear(clockSyncYearOffset(upper_year))
      + clockSyncDaysBeforeMonth(clockSyncYearOffset(upper_year), built.month)
      + (built.month == 2 && built.day == 29 && !clockSyncLeapYear(upper_year) ? 28 : built.day) - 1U);
}

static constexpr uint32_t clockSyncBuildMaximum(uint32_t epoch, uint16_t years) {
  return clockSyncUpperEpoch(ClockSyncBuildDate(epoch),
      uint16_t(2000U + ClockSyncBuildDate(epoch).year_offset + years));
}

static uint32_t clockSyncMinimumValidEpoch() {
#if FIRMWARE_BUILD_EPOCH > 0
  return (uint32_t)FIRMWARE_BUILD_EPOCH;
#else
  static uint32_t minimum = 0;
  if (minimum == 0) minimum = DateTime(__DATE__, __TIME__).unixtime();
  return minimum;
#endif
}

static uint32_t clockSyncMaximumValidEpoch() {
#if FIRMWARE_BUILD_EPOCH > 0
  static constexpr uint32_t maximum =
      clockSyncBuildMaximum(uint32_t(FIRMWARE_BUILD_EPOCH), CLOCK_SYNC_VALID_YEARS);
  return maximum;
#else
  static uint32_t maximum = 0;
  if (maximum == 0) {
    DateTime built(clockSyncMinimumValidEpoch());
    uint16_t upper_year = built.year() + CLOCK_SYNC_VALID_YEARS;
    uint8_t upper_day = built.day();
    if (built.month() == 2 && upper_day == 29 && !clockSyncLeapYear(upper_year)) upper_day = 28;
    maximum = DateTime(upper_year, built.month(), upper_day,
                       built.hour(), built.minute(), built.second()).unixtime();
  }
  return maximum;
#endif
}

static bool clockSyncEpochIsValid(uint32_t epoch) {
  return epoch >= clockSyncMinimumValidEpoch() && epoch <= clockSyncMaximumValidEpoch();
}

using mesh::FLOOD_PUBLIC_CHANNEL_SECRET;

static uint32_t nextRadioApplyRetryDelay(uint8_t& failure_count) {
  uint8_t shift = failure_count < 5 ? failure_count : 5;
  if (failure_count < 6) failure_count++;
  uint32_t delay_ms = 1000UL << shift;
  return delay_ms > 30000UL ? 30000UL : delay_ms;
}

static const char* skipLocalSpaces(const char* text) {
  while (text != NULL && *text == ' ') text++;
  return text;
}

static bool selectorIsEmpty(const char* text) {
  text = skipLocalSpaces(text);
  return text == NULL || *text == 0;
}

static bool selectorIsAll(const char* text) {
  text = skipLocalSpaces(text);
  if (text == NULL || strncmp(text, "all", 3) != 0) {
    return false;
  }
  text += 3;
  while (*text == ' ') text++;
  return *text == 0;
}

static bool parsePositiveSelector(const char* text, int& value) {
  text = skipLocalSpaces(text);
  if (text == NULL || *text == 0) {
    return false;
  }

  uint32_t n = 0;
  bool saw_digit = false;
  while (*text >= '0' && *text <= '9') {
    saw_digit = true;
    n = (n * 10) + (uint32_t)(*text - '0');
    if (n > 32767) {
      return false;
    }
    text++;
  }
  while (*text == ' ') text++;
  if (!saw_digit || n == 0 || *text != 0) {
    return false;
  }
  value = (int)n;
  return true;
}

static bool bwMatches(float bw, float allowed) {
  float diff = bw - allowed;
  if (diff < 0.0f) diff = -diff;
  return diff <= 0.001f;
}

static bool isValidLoRaBandwidth(float bw) {
#if defined(USE_LR1110)
  return bwMatches(bw, 62.5f)
      || bwMatches(bw, 125.0f)
      || bwMatches(bw, 250.0f)
      || bwMatches(bw, 500.0f);
#elif defined(USE_LLCC68) || defined(USE_SX1272)
  return bwMatches(bw, 125.0f)
      || bwMatches(bw, 250.0f)
      || bwMatches(bw, 500.0f);
#else
  return bwMatches(bw, 7.8f)
      || bwMatches(bw, 10.4f)
      || bwMatches(bw, 15.6f)
      || bwMatches(bw, 20.8f)
      || bwMatches(bw, 31.25f)
      || bwMatches(bw, 41.7f)
      || bwMatches(bw, 62.5f)
      || bwMatches(bw, 125.0f)
      || bwMatches(bw, 250.0f)
      || bwMatches(bw, 500.0f);
#endif
}

static bool isValidScheduledRadioParams(float freq, float bw, uint8_t sf, uint8_t cr) {
  return freq >= 150.0f && freq <= 2500.0f
      && isValidLoRaBandwidth(bw)
      && sf >= 5 && sf <= 12
      && cr >= 4 && cr <= 8;
}

static bool buildRepeatersChannel(mesh::GroupChannel& channel) {
  const char* hex = REPEATERS_CHANNEL_KEY_HEX;
  size_t hex_len = strlen(hex);
  if (!(hex_len == 32 || hex_len == 64)) return false;
  for (size_t i = 0; i < hex_len; i++) {
    if (!mesh::Utils::isHexChar(hex[i])) return false;
  }

  memset(channel.secret, 0, sizeof(channel.secret));
  size_t key_len = hex_len / 2;
  if (!mesh::Utils::fromHex(channel.secret, key_len, hex)) return false;

  mesh::Utils::sha256(channel.hash, sizeof(channel.hash), channel.secret, key_len);
  return true;
}

static File openFloodSettingsRead(FILESYSTEM* fs, const char* filename) {
  return mesh::openFileRead(fs, filename);
}

static File openFloodSettingsWrite(FILESYSTEM* fs, const char* filename) {
#if defined(NRF52_PLATFORM) || defined(STM32_PLATFORM)
  fs->remove(filename);
  return fs->open(filename, FILE_O_WRITE);
#elif defined(RP2040_PLATFORM)
  return fs->open(filename, "w");
#else
  return fs->open(filename, "w", true);
#endif
}

static uint32_t updateFloodSettingsHash(uint32_t hash,
                                        const uint8_t* data, size_t len) {
  while (len-- > 0) {
    hash ^= *data++;
    hash *= 16777619UL;
  }
  return hash;
}

static bool verifyFloodSettingsWrite(FILESYSTEM* fs, const char* filename,
                                     size_t expected_size,
                                     uint32_t expected_hash) {
  File file = openFloodSettingsRead(fs, filename);
  if (!file || file.size() != expected_size) {
    if (file) file.close();
    return false;
  }
  uint32_t hash = 2166136261UL;
  uint8_t buffer[64];
  size_t remaining = expected_size;
  while (remaining > 0) {
    size_t amount = remaining < sizeof(buffer) ? remaining : sizeof(buffer);
    if (file.read(buffer, amount) != amount) {
      file.close();
      return false;
    }
    hash = updateFloodSettingsHash(hash, buffer, amount);
    remaining -= amount;
  }
  file.close();
  return hash == expected_hash;
}

static bool parseBatteryAlertPercent(const char* value, uint8_t min_value, uint8_t max_value, uint8_t& result) {
  if (value == NULL || *value == 0) {
    return false;
  }

  uint16_t parsed = 0;
  while (*value) {
    if (*value < '0' || *value > '9') {
      return false;
    }
    parsed = (uint16_t)(parsed * 10 + (*value - '0'));
    if (parsed > max_value) {
      return false;
    }
    value++;
  }
  if (parsed < min_value) {
    return false;
  }

  result = (uint8_t)parsed;
  return true;
}

static void formatFixed3(char* dest, size_t dest_len, float value) {
  long scaled = (long)(value * 1000.0f + (value >= 0.0f ? 0.5f : -0.5f));
  long whole = scaled / 1000;
  long decimals = scaled % 1000;
  if (decimals < 0) decimals = -decimals;
  snprintf(dest, dest_len, "%ld.%03ld", whole, decimals);
}

void MyMesh::putNeighbour(const mesh::Identity &id, uint32_t /*timestamp*/, float snr,
                          int16_t rssi) {
#if MAX_NEIGHBOURS // check if neighbours enabled
  // find existing neighbour, else use least recently updated
  uint32_t oldest_timestamp = 0xFFFFFFFF;
  NeighbourInfo *neighbour = &neighbours[0];
  for (int i = 0; i < MAX_NEIGHBOURS; i++) {
    // if neighbour already known, we should update it
    if (id.matches(neighbours[i].id)) {
      neighbour = &neighbours[i];
      break;
    }

    // otherwise we should update the least recently updated neighbour
    if (neighbours[i].heard_timestamp < oldest_timestamp) {
      neighbour = &neighbours[i];
      oldest_timestamp = neighbour->heard_timestamp;
    }
  }

  // update neighbour info
  neighbour->id = id;
  neighbour->heard_timestamp = getRTCClock()->getCurrentTime();
  neighbour->snr = (int8_t)(snr * 4);
#if defined(WITH_MQTT_NEIGHBORS)
  neighbour->rssi = rssi;
#else
  (void)rssi;
#endif
#endif
}

uint8_t MyMesh::handleLoginReq(const mesh::Identity& sender, const uint8_t* secret, uint32_t sender_timestamp, const uint8_t* data, bool is_flood) {
  using LoginResult = mesh::LoginHistory::Result;
#if MESH_ENABLE_RADIO_PRESETS
  login_full_admin = false;
#endif
  const uint32_t attempt_time = getRTCClock()->getCurrentTime();
  ClientInfo* existing_client =
      acl.getClient(sender.pub_key, PUB_KEY_SIZE);
  const bool admin_password =
      _prefs.password[0] != 0 && strcmp((char *)data, _prefs.password) == 0;
  // Only explicitly authorized roles may reconnect without a password.
  // A cached guest identity must still pass the current guest-login policy.
  ClientInfo* client = !admin_password && existing_client != NULL
          && !existing_client->shared_login
          && (existing_client->permissions & PERM_ACL_ROLE_MASK) != PERM_ACL_GUEST
      ? existing_client : NULL;
  const bool shared_login = !admin_password && client == NULL;
  uint8_t perms;
  if (client != NULL) {
    // A preauthorized ACL identity is authenticated by the anonymous packet's
    // ECDH MAC and does not need to repeat a password. Preserve its role.
    perms = client->permissions & PERM_ACL_ROLE_MASK;
  } else {
    if (!admin_password && existing_client == NULL) {
    #if MESH_DEBUG
      MESH_DEBUG_PRINTLN("Login, sender not in ACL");
    #endif
    }
    if (admin_password) { // valid admin password bypasses ACL (allows upgrade)
      perms = PERM_ACL_ADMIN;
    } else if (_prefs.ro_password[0] && strcmp((const char*)data, _prefs.ro_password) == 0) {
      perms = PERM_ACL_READ_ONLY;
    } else if (guest_login.enabled()
        && strcmp((char *)data, _prefs.guest_password) == 0) {
      perms = PERM_ACL_GUEST;
    } else {
#if MESH_DEBUG
      MESH_DEBUG_PRINTLN("Login rejected: credentials or guest policy");
#endif
      login_history.record(sender.pub_key, attempt_time, guest_login.enabled()
          ? LoginResult::WrongPassword : LoginResult::GuestsDisabled);
      return 0;
    }
  }

  const bool client_existed = existing_client != NULL;
  const uint32_t previous_timestamp =
      client_existed ? existing_client->last_timestamp : 0;
  if (!acl.authorizeLoginTimestamp(
          sender.pub_key, sender_timestamp, previous_timestamp, perms)) {
    MESH_DEBUG_PRINTLN(
        "Login rejected: replayed timestamp or replay state unavailable");
    login_history.record(sender.pub_key, attempt_time, LoginResult::ReplayOrStateRejected);
    return 0;
  }

  if (client == NULL) {
    client = acl.putClient(sender, 0, shared_login);
    if (client == NULL) {
      MESH_DEBUG_PRINTLN("Login rejected: ACL is full of protected contacts");
      login_history.record(sender.pub_key, attempt_time, LoginResult::ACLUnavailable);
      return 0;
    }
  }

  MESH_DEBUG_PRINTLN("Login success!");
  login_history.record(sender.pub_key, attempt_time, LoginResult::Accepted);
  const uint8_t previous_permissions = client->permissions;
  const bool previously_shared = client->shared_login;
  client->shared_login = shared_login;
  const bool reset_out_path = is_flood
      && client->out_path_len != OUT_PATH_FORCE_FLOOD;
  const bool persisted_changed = mesh::applySuccessfulClientLogin(
      *client, client_existed, perms, PERM_ACL_ROLE_MASK,
      secret, sender_timestamp,
      getRTCClock()->getCurrentTime(), reset_out_path, OUT_PATH_UNKNOWN);
  // A flood login arms observation only after its PATH reply is successfully
  // allocated below. Clear any result from an earlier login in either case.
  mesh::clearObservedClientPath(*client, OUT_PATH_UNKNOWN);

  const bool persistence_needed =
      mesh::successfulClientLoginNeedsPersistence(
          client_existed, previous_permissions, client->permissions,
          PERM_ACL_ROLE_MASK, PERM_ACL_GUEST,
          persisted_changed);
  if (!shared_login && (previously_shared || persistence_needed)) {
    // Keep writes bounded: replay/activity timestamps are transient, so an
    // unchanged preauthorized/admin login does not rewrite the complete ACL.
    mesh::scheduleLazyPersistenceMutation(
        dirty_contacts_expiry, contacts_save_failures,
        futureMillis(LAZY_CONTACTS_WRITE_DELAY));
  }
  // A flood login arms observation only after its PATH reply is successfully
  // queued below. Clear any result from an earlier login in either case.
  mesh::clearObservedClientPath(*client, OUT_PATH_UNKNOWN);

  uint32_t now = getRTCClock()->getCurrentTimeUnique();
  memcpy(reply_data, &now, 4);   // response packets always prefixed with timestamp
  reply_data[4] = RESP_SERVER_LOGIN_OK;
  reply_data[5] = 0;  // Legacy: was recommended keep-alive interval (secs / 16)
  reply_data[6] = (client->isAdmin() || client->isRegionMgr() || client->isFilterMgr()) ? 1 : 0;
  reply_data[7] = client->permissions;
  getRNG()->random(&reply_data[8], 4);   // random blob to help packet-hash uniqueness
  reply_data[12] = FIRMWARE_VER_LEVEL;  // New field

#if MESH_ENABLE_RADIO_PRESETS
  // Strict admin only: region/filter managers never commit a radio preset.
  login_full_admin = client->isAdmin();
#endif
  return 13;  // reply length
}

void MyMesh::sendDefaultPasswordWarning(ClientInfo* client,
                                        uint32_t sender_timestamp,
                                        uint8_t path_hash_size) {
  if (client == NULL || !client->isAdmin()
      || !mesh::defaultAdminPasswordUnchanged(
          _prefs.password, ADMIN_PASSWORD, sizeof(_prefs.password))) return;
  uint8_t data[5 + sizeof(mesh::DEFAULT_PASSWORD_LOGIN_WARNING) - 1];
  uint32_t timestamp = getRTCClock()->getCurrentTimeUnique();
  if (timestamp == sender_timestamp) timestamp++;
  memcpy(data, &timestamp, 4);
  data[4] = TXT_TYPE_CLI_DATA << 2;
  memcpy(data + 5, mesh::DEFAULT_PASSWORD_LOGIN_WARNING, sizeof(data) - 5);
  mesh::Packet* warning = createDatagram(PAYLOAD_TYPE_TXT_MSG, client->id,
                                        client->shared_secret, data, sizeof(data));
  if (warning == NULL) return;
  if (mesh::Packet::isValidPathLen(client->out_path_len)) {
    sendClientReply(client, warning, SERVER_RESPONSE_DELAY + 2000UL, path_hash_size);
  } else {
    sendFloodReply(warning, SERVER_RESPONSE_DELAY + 2000UL, path_hash_size);
  }
}

// Shared neighbour ordering; equally ranked entries have no guaranteed tie order.
static int cmp_neighbours_newest_to_oldest(const void* a, const void* b) {
  const NeighbourInfo* na = *(const NeighbourInfo**)a;
  const NeighbourInfo* nb = *(const NeighbourInfo**)b;
  if (nb->heard_timestamp > na->heard_timestamp) return 1;
  if (nb->heard_timestamp < na->heard_timestamp) return -1;
  return 0;
}

static int cmp_neighbours_oldest_to_newest(const void* a, const void* b) {
  const NeighbourInfo* na = *(const NeighbourInfo**)a;
  const NeighbourInfo* nb = *(const NeighbourInfo**)b;
  if (na->heard_timestamp > nb->heard_timestamp) return 1;
  if (na->heard_timestamp < nb->heard_timestamp) return -1;
  return 0;
}

static int cmp_neighbours_strongest_to_weakest(const void* a, const void* b) {
  const NeighbourInfo* na = *(const NeighbourInfo**)a;
  const NeighbourInfo* nb = *(const NeighbourInfo**)b;
  if (nb->snr > na->snr) return 1;
  if (nb->snr < na->snr) return -1;
  return 0;
}

static int cmp_neighbours_weakest_to_strongest(const void* a, const void* b) {
  const NeighbourInfo* na = *(const NeighbourInfo**)a;
  const NeighbourInfo* nb = *(const NeighbourInfo**)b;
  if (na->snr > nb->snr) return 1;
  if (na->snr < nb->snr) return -1;
  return 0;
}

static bool hasCompleteAnonReplyPath(const uint8_t* data, size_t data_len) {
  if (data == nullptr || data_len == 0 || !mesh::Packet::isValidPathLen(data[0])) return false;
  const size_t path_bytes = (data[0] & 63U) * ((data[0] >> 6) + 1U);
  return path_bytes <= data_len - 1;
}

uint8_t MyMesh::handleAnonRegionsReq(const mesh::Identity& sender, uint32_t sender_timestamp,
                                    const uint8_t* data, size_t data_len) {
  if (!(_prefs.discovery_responses & mesh::discovery::REGION_RESPONSES)) return 0;
  if (!hasCompleteAnonReplyPath(data, data_len)) return 0;
  if (anon_limiter.allow(rtc_clock.getCurrentTime())) {
    // request data has: {reply-path-len}{reply-path}
    reply_path_len = *data++;
    mesh::Packet::writePath(reply_path, data, reply_path_len);
    // data += (uint8_t)reply_path_len * reply_path_hash_size;

    memcpy(reply_data, &sender_timestamp, 4);   // prefix with sender_timestamp, like a tag
    uint32_t now = getRTCClock()->getCurrentTime();
    memcpy(&reply_data[4], &now, 4);     // include our clock (for easy clock sync, and packet hash uniqueness)

    return 8 + region_map.exportNamesTo(
                   (char *)&reply_data[8], MAX_ANON_REPLY_LEN - 8,
                   REGION_DENY_FLOOD);  // reply length
  }
  return 0;
}

uint8_t MyMesh::handleAnonOwnerReq(const mesh::Identity& sender, uint32_t sender_timestamp,
                                  const uint8_t* data, size_t data_len) {
  if (!hasCompleteAnonReplyPath(data, data_len)) return 0;
  if (anon_limiter.allow(rtc_clock.getCurrentTime())) {
    // request data has: {reply-path-len}{reply-path}
    reply_path_len = *data++;
    mesh::Packet::writePath(reply_path, data, reply_path_len);
    // data += (uint8_t)reply_path_len * reply_path_hash_size;

    memcpy(reply_data, &sender_timestamp, 4);   // prefix with sender_timestamp, like a tag
    uint32_t now = getRTCClock()->getCurrentTime();
    memcpy(&reply_data[4], &now, 4);     // include our clock (for easy clock sync, and packet hash uniqueness)
    sprintf((char *) &reply_data[8], "%s\n%s", _prefs.node_name, _prefs.owner_info);

    return 8 + strlen((char *) &reply_data[8]);   // reply length
  }
  return 0;
}

uint8_t MyMesh::handleAnonClockReq(const mesh::Identity& sender, uint32_t sender_timestamp,
                                  const uint8_t* data, size_t data_len) {
  if (!hasCompleteAnonReplyPath(data, data_len)) return 0;
  if (anon_limiter.allow(rtc_clock.getCurrentTime())) {
    // request data has: {reply-path-len}{reply-path}
    reply_path_len = *data++;
    mesh::Packet::writePath(reply_path, data, reply_path_len);
    // data += (uint8_t)reply_path_len * reply_path_hash_size;

    memcpy(reply_data, &sender_timestamp, 4);   // prefix with sender_timestamp, like a tag
    uint32_t now = getRTCClock()->getCurrentTime();
    memcpy(&reply_data[4], &now, 4);     // include our clock (for easy clock sync, and packet hash uniqueness)
    reply_data[8] = 0;  // features
#ifdef WITH_RS232_BRIDGE
    if (isRs232BridgeRunning()) reply_data[8] |= 0x01;  // is bridge, type UART
#ifdef WITH_ESPNOW_BRIDGE
    if (isEspNowBridgeRunning()) reply_data[8] |= 0x03;  // ESP-NOW may run alongside UART
#endif
#elif WITH_ESPNOW_BRIDGE
    if (isEspNowBridgeRunning()) reply_data[8] |= 0x03;  // is bridge, type ESP-NOW
#elif defined(WITH_NRF52_WIRELESS_BRIDGE)
    if (bridge.isRunning()) reply_data[8] |= 0x05;
#endif
    if (isForwardDisabled()) {   // is this repeater currently disabled (manually or by low battery)
      reply_data[8] |= 0x80;  // is disabled
    }
    // TODO:  add some kind of moving-window utilisation metric, so can query 'how busy' is this repeater
    return 9;   // reply length
  }
  return 0;
}

static bool isTelemetryCliReader(const ClientInfo& client) {
  const uint8_t role = client.permissions & PERM_ACL_ROLE_MASK;
  return role == PERM_ACL_READ_ONLY || role == PERM_ACL_READ_WRITE;
}

int MyMesh::handleRequest(ClientInfo *sender, uint32_t sender_timestamp, uint8_t *payload, size_t payload_len,
                          size_t reply_capacity) {
  if (sender == NULL || payload == NULL || payload_len == 0 || reply_capacity < 4) return 0;
  if (!guest_login.enabled()
      && (sender->permissions & PERM_ACL_ROLE_MASK) == PERM_ACL_GUEST) return 0;
  if (reply_capacity > mesh::CLIENT_ACL_DIRECT_REPLY_CAPACITY) {
    reply_capacity = mesh::CLIENT_ACL_DIRECT_REPLY_CAPACITY;
  }
  // uint32_t now = getRTCClock()->getCurrentTimeUnique();
  // memcpy(reply_data, &now, 4);   // response packets always prefixed with timestamp
  memcpy(reply_data, &sender_timestamp, 4); // reflect sender_timestamp back in response packet (kind of like a 'tag')

  if (payload[0] == REQ_TYPE_GET_STATUS) {  // guests can also access this now
    RepeaterStats stats;
    stats.batt_milli_volts = mesh::power::reportBatteryReading(board.getBattMilliVolts(), millis());
    stats.curr_tx_queue_len = _mgr->getOutboundCount(0xFFFFFFFF);
    stats.noise_floor = (int16_t)_radio->getNoiseFloor();
    stats.last_rssi = (int16_t)radio_driver.getLastRSSI();
    stats.n_packets_recv = radio_driver.getPacketsRecv();
    stats.n_packets_sent = radio_driver.getPacketsSent();
    stats.total_air_time_secs = getTotalAirTime() / 1000;
    stats.total_up_time_secs = uptime_millis / 1000;
    stats.n_sent_flood = getNumSentFlood();
    stats.n_sent_direct = getNumSentDirect();
    stats.n_recv_flood = getNumRecvFlood();
    stats.n_recv_direct = getNumRecvDirect();
    stats.err_events = _err_flags;
#ifdef NRF52_PLATFORM
    if (board.getResetReason() & POWER_RESETREAS_DOG_Msk) {
      stats.err_events |= ERR_EVENT_WATCHDOG_RESET;
    }
#endif
    stats.last_snr = (int16_t)(radio_driver.getLastSNR() * 4);
    stats.n_direct_dups = std::min<uint32_t>(((SimpleMeshTables *)getTables())->getNumDirectDups(), 0xFFFF);
    stats.n_flood_dups = std::min<uint32_t>(((SimpleMeshTables *)getTables())->getNumFloodDups(), 0xFFFF);
    stats.total_rx_air_time_secs = getReceiveAirTime() / 1000;
    stats.n_recv_errors = radio_driver.getPacketsRecvErrors();
    memcpy(&reply_data[4], &stats, sizeof(stats));

    return 4 + sizeof(stats); //  reply_len
  }
  if (payload[0] == REQ_TYPE_GET_TELEMETRY_DATA) {
    if (payload_len < 2) return 0;
    const bool guest = (sender->permissions & PERM_ACL_ROLE_MASK) == PERM_ACL_GUEST;
    if (guest && _prefs.telemetry_access == TELEMETRY_ACCESS_ACL) return 4;
    uint8_t perm_mask = ~(payload[1]); // NEW: first reserved byte (of 4), is now inverse mask to apply to permissions

    telemetry.reset();
    telemetry.addVoltage(TELEM_CHANNEL_SELF, mesh::power::reportBatteryReading(board.getBattMilliVolts(), millis()) / 1000.0f);

    // query other sensors -- target specific
    if (guest) {
      perm_mask = 0x00;  // just base telemetry allowed
    }
    sensors.querySensors(perm_mask, telemetry);

	// This default temperature will be overridden by external sensors (if any)
    float temperature = board.getMCUTemperature();
    if(!isnan(temperature)) { // Supported boards with built-in temperature sensor. ESP32-C3 may return NAN
      telemetry.addTemperature(TELEM_CHANNEL_SELF, temperature); // Built-in MCU Temperature
    }

    const uint8_t* tbuf = telemetry.getBuffer();
    const size_t tlen = LPPData::boundedPrefix(tbuf, telemetry.getSize(), reply_capacity - 4);
    memcpy(&reply_data[4], tbuf, tlen);
    return 4 + tlen; // reply_len
  }
  if (payload[0] == REQ_TYPE_GET_ACCESS_LIST) {
    if (!sender->isAdmin() || payload_len < 3) return 0;
    uint8_t res1 = payload[1];   // reserved for future  (extra query params)
    uint8_t res2 = payload[2];
    if (res1 == 0 && res2 == 0) {
      size_t ofs = 4;
      // Legacy ACL replies contain no pagination or total-count field. Keep
      // the same bounded prefix, but fit the actual encrypted reply route.
      for (int i = 0; i < acl.getNumClients() && ofs + 7 <= reply_capacity; i++) {
        auto c = acl.getClientByIdx(i);
        if (c->permissions == 0) continue;  // skip deleted entries
        memcpy(&reply_data[ofs], c->id.pub_key, 6); ofs += 6;  // just 6-byte pub_key prefix
        reply_data[ofs++] = c->permissions;
      }
      return ofs;
    }
  }
  if (payload[0] == REQ_TYPE_GET_NEIGHBOURS) {
    uint8_t request_version = payload[1];
    if (request_version == 0) {

      // reply data offset (after response sender_timestamp/tag)
      int reply_offset = 4;

      // get request params
      uint8_t count = payload[2]; // how many neighbours to fetch (0-255)
      uint16_t offset;
      memcpy(&offset, &payload[3], 2); // offset from start of neighbours list (0-65535)
      uint8_t order_by = payload[5]; // how to order neighbours. 0=newest_to_oldest, 1=oldest_to_newest, 2=strongest_to_weakest, 3=weakest_to_strongest
      uint8_t pubkey_prefix_length = payload[6]; // how many bytes of neighbour pub key we want
      // we also send a 4 byte random blob in payload[7...10] to help packet uniqueness

      MESH_DEBUG_PRINTLN("REQ_TYPE_GET_NEIGHBOURS count=%d, offset=%d, order_by=%d, pubkey_prefix_length=%d", count, offset, order_by, pubkey_prefix_length);

      // clamp pub key prefix length to max pub key length
      if(pubkey_prefix_length > PUB_KEY_SIZE){
        pubkey_prefix_length = PUB_KEY_SIZE;
        MESH_DEBUG_PRINTLN("REQ_TYPE_GET_NEIGHBOURS invalid pubkey_prefix_length=%d clamping to %d", pubkey_prefix_length, PUB_KEY_SIZE);
      }

      // Early exit if no neighbours to avoid unnecessary processing
      int16_t neighbours_count = 0;
#if MAX_NEIGHBOURS
      NeighbourInfo* sorted_neighbours[MAX_NEIGHBOURS];
#endif
      for (int i = 0; i < MAX_NEIGHBOURS; i++) {
        if (neighbours[i].heard_timestamp > 0) {
          neighbours_count++;
        }
      }
      
      if (neighbours_count == 0) {
        // No neighbours - return minimal response
        memcpy(&reply_data[reply_offset], &neighbours_count, 2); reply_offset += 2;
        uint16_t zero = 0;
        memcpy(&reply_data[reply_offset], &zero, 2); reply_offset += 2; // results_count = 0
        return reply_offset;
      }

      // create copy of neighbours list, skipping empty entries so we can sort it separately from main list
      int16_t sorted_idx = 0;
      for (int i = 0; i < MAX_NEIGHBOURS; i++) {
        auto neighbour = &neighbours[i];
        if (neighbour->heard_timestamp > 0) {
          sorted_neighbours[sorted_idx++] = neighbour;
        }
      }

      // Share the bounded O(n log n) sorter instead of retaining separate C
      // and C++ sort implementations on flash-constrained boards.
      if (order_by == 0) {
        // sort by newest to oldest
        mesh::sortSmallTable(sorted_neighbours, neighbours_count, sizeof(NeighbourInfo*), cmp_neighbours_newest_to_oldest);
      } else if (order_by == 1) {
        // sort by oldest to newest
        mesh::sortSmallTable(sorted_neighbours, neighbours_count, sizeof(NeighbourInfo*), cmp_neighbours_oldest_to_newest);
      } else if (order_by == 2) {
        // sort by strongest to weakest
        mesh::sortSmallTable(sorted_neighbours, neighbours_count, sizeof(NeighbourInfo*), cmp_neighbours_strongest_to_weakest);
      } else if (order_by == 3) {
        // sort by weakest to strongest
        mesh::sortSmallTable(sorted_neighbours, neighbours_count, sizeof(NeighbourInfo*), cmp_neighbours_weakest_to_strongest);
      }

      // build results buffer
      int results_count = 0;
      int results_offset = 0;
      uint8_t results_buffer[130];
      for(int index = 0; index < count && index + offset < neighbours_count; index++){

        // stop if we can't fit another entry in results
        int entry_size = pubkey_prefix_length + 4 + 1;
        if(results_offset + entry_size > sizeof(results_buffer)){
          MESH_DEBUG_PRINTLN("REQ_TYPE_GET_NEIGHBOURS no more entries can fit in results buffer");
          break;
        }

#if MAX_NEIGHBOURS
        // add next neighbour to results
        auto neighbour = sorted_neighbours[index + offset];
        uint32_t heard_seconds_ago = getRTCClock()->getCurrentTime() - neighbour->heard_timestamp;
        memcpy(&results_buffer[results_offset], neighbour->id.pub_key, pubkey_prefix_length); results_offset += pubkey_prefix_length;
        memcpy(&results_buffer[results_offset], &heard_seconds_ago, 4); results_offset += 4;
        memcpy(&results_buffer[results_offset], &neighbour->snr, 1); results_offset += 1;
        results_count++;
#endif

      }

      // build reply
      MESH_DEBUG_PRINTLN("REQ_TYPE_GET_NEIGHBOURS neighbours_count=%d results_count=%d", neighbours_count, results_count);
      memcpy(&reply_data[reply_offset], &neighbours_count, 2); reply_offset += 2;
      memcpy(&reply_data[reply_offset], &results_count, 2); reply_offset += 2;
      memcpy(&reply_data[reply_offset], &results_buffer, results_offset); reply_offset += results_offset;

      return reply_offset;
    }
  } else if (payload[0] == REQ_TYPE_GET_OWNER_INFO) {
    sprintf((char *) &reply_data[4], "%s\n%s\n%s", FIRMWARE_VERSION, _prefs.node_name, _prefs.owner_info);
    return 4 + strlen((char *) &reply_data[4]);
  }
  return 0; // unknown command
}

mesh::Packet *MyMesh::createSelfAdvert() {
  uint8_t app_data[MAX_ADVERT_DATA_SIZE];
  uint8_t app_data_len = _cli.buildAdvertData(ADV_TYPE_REPEATER, app_data);

  return createAdvert(self_id, app_data, app_data_len);
}

#if MESH_ENABLE_PACKET_FILE_LOGGING
File MyMesh::openAppend(const char *fname) {
#if defined(NRF52_PLATFORM) || defined(STM32_PLATFORM)
  return _fs->open(fname, FILE_O_WRITE);
#elif defined(RP2040_PLATFORM)
  return _fs->open(fname, "a");
#else
  return _fs->open(fname, "a", true);
#endif
}
#endif

static uint8_t max_loop_minimal[] =  { 0, /* 1-byte */  4, /* 2-byte */  2, /* 3-byte */  1 };
static uint8_t max_loop_moderate[] = { 0, /* 1-byte */  2, /* 2-byte */  1, /* 3-byte */  1 };
static uint8_t max_loop_strict[] =   { 0, /* 1-byte */  1, /* 2-byte */  1, /* 3-byte */  1 };

bool MyMesh::isLooped(const mesh::Packet* packet, const uint8_t max_counters[]) {
  uint8_t hash_size = packet->getPathHashSize();
  uint8_t hash_count = packet->getPathHashCount();
  uint8_t n = 0;
  const uint8_t* path = packet->path;
  while (hash_count > 0) {      // count how many times this node is already in the path
    if (self_id.isHashMatch(path, hash_size)) n++;
    hash_count--;
    path += hash_size;
  }
  return n >= max_counters[hash_size];
}

bool MyMesh::sendFloodReply(mesh::Packet* packet, unsigned long delay_millis, uint8_t path_hash_size) {
  TransportKey req_scope;
  bool is_wildcard = recv_pkt_region != NULL && recv_pkt_region->isWildcard();
  bool req_scope_known = recv_pkt_region != NULL && !is_wildcard
                      && region_map.getTransportKeysFor(*recv_pkt_region, &req_scope, 1) > 0;
  const int queued_before = _mgr->getOutboundTotal();

  switch (mesh::chooseReplyScope(req_scope_known, is_wildcard, !default_scope.isNull())) {
    case mesh::REPLY_SCOPE_REQUEST:
      return sendFloodScoped(req_scope, packet, delay_millis, path_hash_size);   // reply with same scope as request
    case mesh::REPLY_SCOPE_DEFAULT:
      // requester's scope is unknown: DIRECT request (no transport codes), or code matched no Region.
      // un-scoped would be dropped at hop 0 by repeaters running flood.max.unscoped=0
      return sendFloodScoped(default_scope, packet, delay_millis, path_hash_size);
    case mesh::REPLY_SCOPE_NONE:
      return sendFlood(packet, delay_millis, path_hash_size);  // send un-scoped
  }
  return false;
}

static bool directPathsEqual(const uint8_t* a_path, uint8_t a_len, const uint8_t* b_path, uint8_t b_len) {
  if (!mesh::Packet::isValidPathLen(a_len) || !mesh::Packet::isValidPathLen(b_len) || a_len != b_len) {
    return false;
  }
  uint8_t hash_count = a_len & 63;
  uint8_t hash_size = (a_len >> 6) + 1;
  uint8_t byte_len = hash_count * hash_size;
  return byte_len == 0 || memcmp(a_path, b_path, byte_len) == 0;
}

bool MyMesh::sendClientReply(ClientInfo* client, mesh::Packet* packet, unsigned long delay_millis, uint8_t path_hash_size) {
  TransportKey fallback_scope;
  const TransportKey* fallback_scope_ptr = NULL;
  if (recv_pkt_region != NULL && !recv_pkt_region->isWildcard()
      && region_map.getTransportKeysFor(*recv_pkt_region, &fallback_scope, 1) > 0) {
    fallback_scope_ptr = &fallback_scope;
  }
  return sendClientReplyWithFallbackScope(client, packet, delay_millis, path_hash_size,
                                          fallback_scope_ptr);
}

bool MyMesh::sendClientReplyWithFallbackScope(ClientInfo* client, mesh::Packet* packet,
                                              unsigned long delay_millis, uint8_t path_hash_size,
                                              const TransportKey* fallback_scope,
                                              bool allow_redundant_copies) {
  if (packet == NULL) {
    return false;
  }
  if (client == NULL || !mesh::Packet::isValidPathLen(client->out_path_len)) {
    const uint8_t flood_retry_attempts = _prefs.flood_retry_attempts;
    if (!allow_redundant_copies) _prefs.flood_retry_attempts = 0;
    bool queued;
    if (fallback_scope != NULL) {
      queued = sendFloodScoped(*fallback_scope, packet, delay_millis,
                               path_hash_size);
    } else {
      queued = sendFlood(packet, delay_millis, path_hash_size);
    }
    _prefs.flood_retry_attempts = flood_retry_attempts;
    return queued;
  }

  mesh::Packet* alt = NULL;
  if (allow_redundant_copies
      && mesh::Packet::isValidPathLen(client->alt_path_len)
      && !directPathsEqual(client->out_path, client->out_path_len, client->alt_path, client->alt_path_len)) {
    alt = obtainNewPacket();
    if (alt != NULL) {
      *alt = *packet;
    } else {
      MESH_DEBUG_PRINTLN("sendClientReply: altpath packet pool empty");
    }
  }

  const uint8_t direct_retry_enabled = _prefs.direct_retry_enabled;
  if (!allow_redundant_copies) _prefs.direct_retry_enabled = 0;
  const bool primary_queued =
      sendDirect(packet, client->out_path, client->out_path_len, delay_millis);
  _prefs.direct_retry_enabled = direct_retry_enabled;
  if (alt != NULL) {
    _prefs.direct_retry_enabled = 0;
    sendDirect(alt, client->alt_path, client->alt_path_len, delay_millis);
    _prefs.direct_retry_enabled = direct_retry_enabled;
  }
  return primary_queued;
}

bool MyMesh::floodChannelDataHopApplies(const mesh::Packet* packet) const {
  if (packet == NULL) {
    return false;
  }
  uint8_t max_hops = _prefs.flood_channel_data_max_hops;
  return max_hops == FLOOD_CHANNEL_HOPS_ALL || packet->getPathHashCount() > max_hops;
}

bool MyMesh::allowPacketForward(const mesh::Packet *packet) {
  if (!packet || batt_fwd_suspended) return false;
  if (!_cli.batteryAllowsForward(packet)) return false;
#if PACKET_FILTER
  // A PowerSaving allow can never bypass Cascade limits or local access control.
  if (_filter.evaluate(packet, (int16_t)_radio->getLastRSSI(), &region_map)) return false;
#endif
  if (_prefs.disable_fwd && !(_prefs.trace_when_repeat_off == 1 && packet
      && packet->isRouteDirect() && packet->getPayloadType() == PAYLOAD_TYPE_TRACE)) return false;
#if MESH_ENABLE_FLOOD_PROFILE_POLICY
  if (!mesh::flood_profiles::allowIngress(packet, _cli.radioProfiles())) {
    if (packet->getPayloadType() != PAYLOAD_TYPE_OTA) {
      if (!deferred_floods_) deferred_floods_ = new (std::nothrow) mesh::flood_profiles::DeferredFloods;
      if (deferred_floods_) deferred_floods_->remember(packet, _cli.radioProfiles(), millis());
    }
    return false;
  }
#endif
#if !defined(PORTABLE_MQTT_OBSERVER) && MESH_ENABLE_FLOOD_RULE_ENGINE
  uint64_t matches = recv_pkt_filter_match_mask;
  if (packet->isRouteDirect()) {
    auto* matched_region = region_map.findMatch(packet, REGION_DENY_FLOOD);
    const bool incoming_allowed = matched_region != NULL;
    RegionEntry* incoming_region = packet->hasTransportCodes() ? matched_region : NULL;
    uint64_t actions = 0;
    matches = evaluateFloodPacketFilterMatches(packet, incoming_allowed, incoming_region, 0, &actions);
    const bool blocked = shouldBlockFloodPacketForward(packet, matches, &actions);
    if (recv_pkt_filter_sample) {
      recv_pkt_filter_sample->evaluated = true;
      recv_pkt_filter_sample->actions |= actions;
    } else {
      flood_rule_activity.record(getRTCClock()->getCurrentTime(), actions);
    }
    if (blocked) return false;
  }
#endif
  if (packet->isRouteFlood()) {
    if (mesh::isFloodHopLimitExceeded(packet, _prefs.flood_max,
                                      _prefs.flood_max_unscoped,
                                      _prefs.flood_max_advert, _prefs.unscoped_limits)) {
      return false;
    }
#if !defined(PORTABLE_MQTT_OBSERVER) && !MESH_ENABLE_FLOOD_RULE_ENGINE
    if (!_prefs.flood_channel_data_enabled
        && packet->getPayloadType() == PAYLOAD_TYPE_GRP_DATA
        && floodChannelDataHopApplies(packet)) {
      MESH_DEBUG_PRINTLN("allowPacketForward: flood.channel.data off, blocking GRP_DATA hops=%d",
                         packet->getPathHashCount());
      return false;
    }
#endif
#if !defined(PORTABLE_MQTT_OBSERVER)
    auto* sample = recv_pkt_filter_sample;
    if (shouldBlockFloodPacketForward(packet, recv_pkt_filter_match_mask,
                                      sample ? &sample->actions : nullptr)) return false;
#endif
  }
  if (packet->isRouteFlood() && recv_pkt_channel_scope_rejected) {
    MESH_DEBUG_PRINTLN(
        "allowPacketForward: flood.channel.scope.require rejected incoming scope");
    return false;
  }
  if (packet->isRouteFlood() && recv_pkt_region == NULL
      && !recv_pkt_regionless_scope_set
      && !recv_pkt_channel_scope_bypass && !_cli.allowsUnmatchedFlood(packet)) {
    MESH_DEBUG_PRINTLN("allowPacketForward: unknown transport code, or wildcard not allowed for FLOOD packet");
    return false;
  }
  if (packet->isRouteFlood() && _prefs.loop_detect != LOOP_DETECT_OFF) {
    const uint8_t* maximums;
    if (_prefs.loop_detect == LOOP_DETECT_MINIMAL) {
      maximums = max_loop_minimal;
    } else if (_prefs.loop_detect == LOOP_DETECT_MODERATE) {
      maximums = max_loop_moderate;
    } else {
      maximums = max_loop_strict;
    }
    if (isLooped(packet, maximums)) {
      MESH_DEBUG_PRINTLN("allowPacketForward: FLOOD packet loop detected!");
      return false;
    }
  }
  // Moderation has rate-counter side effects, so evaluate it only after every
  // other forwarding gate has accepted the packet. Quota is then spent only
  // for a message this repeater will actually retransmit.
#if !defined(PORTABLE_MQTT_OBSERVER)
#if MESH_ENABLE_FLOOD_GROUP_MODERATION
  if (packet->isRouteFlood() && shouldBlockFloodGroupTextForward(packet)) return false;
#endif
#if MESH_ENABLE_FLOOD_RULE_ENGINE
  commitFloodPacketFilterRates(packet, matches);
#else
  if (packet->isRouteFlood()) commitFloodPacketFilterRates(packet, recv_pkt_filter_match_mask);
#endif
  // Normal path mode accepts clock evidence only from packets this node would
  // forward. Edge mode observes verified evidence on the receive path instead,
  // so repeat off and other forwarding filters do not hide a single upstream
  // path from a node at the edge of the network.
#if !defined(PORTABLE_MQTT_OBSERVER) && MESH_ENABLE_CLOCK_SYNC
  if (!clock_sync_mesh_edge_enabled) recordAcceptedFloodClockSample(packet);
#endif
#endif
  return true;
}

#if MESH_ENABLE_FLOOD_PROFILE_POLICY
bool MyMesh::deferredFloodCandidate(const mesh::Packet* packet, uint8_t ingress, bool consume) {
  return deferred_floods_ && deferred_floods_->match(packet, _cli.radioProfiles(), millis(), ingress, consume);
}
#endif

bool MyMesh::batteryAllowsTransmit(const mesh::Packet* packet) const {
  // Recheck voltage at egress for queued relays and retries. The local
  // management path must still work while forwarding is suspended.
  if (batt_fwd_suspended && packet && packet->forwarded) return false;
  return _cli.batteryAllowsTransmit(packet);
}

bool MyMesh::allowPacketTransmit(const mesh::Packet* packet) const {
  if (!batteryAllowsTransmit(packet)) return false;
  // Enforce on the final transmit profile too, including cross-profile copies
  // already queued before a setting changed. Local replies stay available.
  if (!mesh::flood_profiles::allowEgress(packet, _cli.radioProfiles())) return false;
  // Forwarded traces have already appended this node's SNR. A locally
  // originated trace starts with an empty SNR path and is not a relay.
  // Recheck at egress so a queued relay/retry cannot outlive this opt-in.
  if (_prefs.disable_fwd && _prefs.trace_when_repeat_off != 1 && packet
      && packet->isRouteDirect() && packet->getPayloadType() == PAYLOAD_TYPE_TRACE
      && packet->path_len > 0) return false;
  return mesh::Mesh::allowPacketTransmit(packet);
}

#if MESH_DEBUG || MESH_ENABLE_PACKET_FILE_LOGGING \
    || (MESH_PACKET_LOGGING && !MESH_PACKET_LOGGING_COMPACT)
const char *MyMesh::getLogDateTime() {
  static char tmp[32];
  uint32_t now = getRTCClock()->getCurrentTime();
  DateTime dt = DateTime(now);
  sprintf(tmp, "%02d:%02d:%02d - %d/%d/%d U", dt.hour(), dt.minute(), dt.second(), dt.day(), dt.month(),
          dt.year());
  return tmp;
}
#endif

#if MESH_ENABLE_FLOOD_RULE_ENGINE
bool MyMesh::allowTransportPacket(const mesh::Packet* packet, uint8_t context) {
  if (!packet) return false;
  auto* matched_region = region_map.findMatch(packet, REGION_DENY_FLOOD);
  const bool incoming_allowed = matched_region != NULL;
  RegionEntry* incoming_region = packet->hasTransportCodes() ? matched_region : NULL;
  // Use a local mask: bridge RX/TX callbacks can run inside mesh dispatch,
  // where recv_pkt_* still belongs to the ordinary radio forwarding phase.
  uint64_t actions = 0;
  uint64_t matches = evaluateFloodPacketFilterMatches(
      packet, incoming_allowed, incoming_region, context, &actions);
  const bool blocked = shouldBlockFloodPacketForward(packet, matches, &actions);
  flood_rule_activity.record(getRTCClock()->getCurrentTime(), actions);
  if (blocked) return false;
  commitFloodPacketFilterRates(packet, matches);
  return true;
}
#endif

#if MESH_PACKET_LOGGING && !MESH_PACKET_LOGGING_COMPACT
// The frame as sent, ahead of the Dispatcher's TX line, like logRxRaw does for
// RX: RAW, then the radio2 marker when the packet goes out on radio2. Without
// the RAW line meshcoretomqtt publishes a TX with the last received frame.
void mesh::usbLogTxFrame(const char* log_time, const mesh::Packet* packet, const uint8_t raw[], int len) {
  mesh::SerialLogLine<> line;
  line.printf("%s RAW: ", log_time);
  line.hex(raw, len);
  line.flush(mesh::usbLoggingPort());
  if (packet->radio_profile == 1) {
    mesh::SerialLogLine<64> radio_line;
    radio_line.printf("%s RADIO: radio2", log_time);
    radio_line.flush(mesh::usbLoggingPort());
  }
}
#endif

void MyMesh::logRxRaw(float snr, float rssi, const uint8_t raw[], int len) {
#if MESH_PACKET_LOGGING
  if (mesh::isUsbPacketLoggingAllowed()) {
#if MESH_PACKET_LOGGING_COMPACT
    mesh::serialLogCompactPacket(mesh::usbLoggingPort(), 'R', raw, len);
#else
    mesh::SerialLogLine<> line;
    line.printf("%s RAW: ", getLogDateTime());
    line.hex(raw, len);
    line.flush(mesh::usbLoggingPort());
    // radio2 (MediaMesh): a line of its own after RAW and before the RX
    // line, which stays unchanged for meshcoretomqtt (its pattern is anchored
    // to the end of the line). See MQTT_IMPLEMENTATION.md, "radio2".
    if (_radio->receiveProfile() == 1) {
      mesh::SerialLogLine<64> radio_line;
      radio_line.printf("%s RADIO: radio2", getLogDateTime());
      radio_line.flush(mesh::usbLoggingPort());
    }
#endif
  }
#endif

#ifdef WITH_MQTT_BRIDGE
  if (mqtt_bridge && mqtt_bridge->isRunning()) {
    mqtt_bridge->storeRawRadioData(raw, len, snr, rssi);
  }
#endif
}

void MyMesh::logRx(mesh::Packet *pkt, int len, float score) {
#ifdef WITH_BLE_BRIDGE
  if (_prefs.bridge_pkt_src == 1) ble_bridge.sendPacket(pkt);
#endif
#ifdef WITH_UDP_BRIDGE
  if (_prefs.bridge_pkt_src == 1 && isUDPBridgeRunning()) udp_bridge->sendPacket(pkt);
#endif
#ifdef DISPLAY_ACTIVITY_DASHBOARD
  // Count valid, parsed RF packets before role-level filtering. The dashboard
  // intentionally reflects radio activity, including packets this role later
  // decides not to process or forward.
  _activity.recordPacket(millis(), (uint16_t)len,
                         _radio->getEstAirtimeFor(len),
                         (int8_t)(pkt->getSNR() * 4.0f), pkt->getRSSI());
#endif
#ifdef WITH_MQTT_BRIDGE
  // MQTT bridge: always feed RX packets - bridge decides based on mqtt.rx setting
  if (mqtt_bridge && mqtt_bridge->isRunning()) mqtt_bridge->onPacketReceived(pkt, score);
#elif defined(WITH_BRIDGE)
  // Non-MQTT bridge: use bridge.source setting
  AbstractBridge* active_bridge = activeBridge();
  if (_prefs.bridge_pkt_src == 1 && active_bridge
      && active_bridge->isRunning()) {
    active_bridge->sendPacket(pkt);
  }
#endif
#if defined(WITH_MQTT_BRIDGE) && defined(WITH_RS232_BRIDGE)
  // UART output remains independent of MQTT's RX/TX and enabled settings.
  if (_prefs.bridge_pkt_src == 1 && isRs232BridgeRunning()) {
    bridge->sendPacket(pkt);
  }
#endif
#if defined(WITH_ESPNOW_BRIDGE) \
    && (defined(WITH_MQTT_BRIDGE) || defined(WITH_RS232_BRIDGE))
  // ESP-NOW follows bridge.source independently of the other transport's state.
  if (_prefs.bridge_pkt_src == 1 && espnow_bridge.isRunning()) {
    espnow_bridge.sendPacket(pkt);
  }
#endif

#if MESH_ENABLE_PACKET_FILE_LOGGING
  if (_logging) {
    File f = openAppend(PACKET_LOG_FILE);
    if (f) {
      f.print(getLogDateTime());
      f.printf(": RX, len=%d (type=%d, route=%s, payload_len=%d) SNR=%d RSSI=%d score=%d", len,
               pkt->getPayloadType(), pkt->isRouteDirect() ? "D" : "F", pkt->payload_len,
               (int)_radio->getLastSNR(), (int)_radio->getLastRSSI(), (int)(score * 1000));

      if (pkt->getPayloadType() == PAYLOAD_TYPE_PATH || pkt->getPayloadType() == PAYLOAD_TYPE_REQ ||
          pkt->getPayloadType() == PAYLOAD_TYPE_RESPONSE || pkt->getPayloadType() == PAYLOAD_TYPE_TXT_MSG) {
        f.printf(" [%02X -> %02X]\n", (uint32_t)pkt->payload[1], (uint32_t)pkt->payload[0]);
      } else {
        f.printf("\n");
      }
      f.close();
    }
  }
#endif
}

void MyMesh::logTx(mesh::Packet *pkt, int len) {
#if MESH_ENABLE_TELEMETRY_HISTORY
  recordTelemetryHistoryTx(pkt);
#endif
#ifdef WITH_BLE_BRIDGE
  if (_prefs.bridge_pkt_src == 0) ble_bridge.sendPacket(pkt);
#endif
#ifdef WITH_UDP_BRIDGE
  if (_prefs.bridge_pkt_src == 0 && isUDPBridgeRunning()) udp_bridge->sendPacket(pkt);
#endif
#if defined(WITH_MQTT_NEIGHBORS)
  if (neighbor_discover_active && pkt == neighbor_discover_request
      && neighbor_discover_next < neighbor_discover_count
      && (size_t)neighbor_discover_next < NEIGHBOR_SCOPE_RESULTS) {
    auto& entry = neighbor_discover_metadata[neighbor_discover_next];
    if (entry.status == ND_QUEUED) {
      entry.status = ND_PENDING;
      neighbor_discover_queried_count++;
      neighbor_discover_request = NULL;
      neighbor_discover_until = futureMillis(neighborDiscoverQueryTimeoutMs(pkt->radio_profile));
    }
  }
#endif

#ifdef WITH_MQTT_BRIDGE
  // MQTT bridge: always feed TX packets - bridge decides based on mqtt.tx setting
  if (mqtt_bridge && mqtt_bridge->isRunning()) mqtt_bridge->sendPacket(pkt);
#elif defined(WITH_BRIDGE)
  // Non-MQTT bridge: use bridge.source setting
  AbstractBridge* active_bridge = activeBridge();
  if (_prefs.bridge_pkt_src == 0 && active_bridge
      && active_bridge->isRunning()) {
    active_bridge->sendPacket(pkt);
  }
#endif
#if defined(WITH_MQTT_BRIDGE) && defined(WITH_RS232_BRIDGE)
  if (_prefs.bridge_pkt_src == 0 && isRs232BridgeRunning()) {
    bridge->sendPacket(pkt);
  }
#endif
#if defined(WITH_ESPNOW_BRIDGE) \
    && (defined(WITH_MQTT_BRIDGE) || defined(WITH_RS232_BRIDGE))
  if (_prefs.bridge_pkt_src == 0 && espnow_bridge.isRunning()) {
    espnow_bridge.sendPacket(pkt);
  }
#endif

#if MESH_ENABLE_PACKET_FILE_LOGGING
  if (_logging) {
    File f = openAppend(PACKET_LOG_FILE);
    if (f) {
      f.print(getLogDateTime());
      f.printf(": TX, len=%d (type=%d, route=%s, payload_len=%d)", len, pkt->getPayloadType(),
               pkt->isRouteDirect() ? "D" : "F", pkt->payload_len);

      if (pkt->getPayloadType() == PAYLOAD_TYPE_PATH || pkt->getPayloadType() == PAYLOAD_TYPE_REQ ||
          pkt->getPayloadType() == PAYLOAD_TYPE_RESPONSE || pkt->getPayloadType() == PAYLOAD_TYPE_TXT_MSG) {
        f.printf(" [%02X -> %02X]\n", (uint32_t)pkt->payload[1], (uint32_t)pkt->payload[0]);
      } else {
        f.printf("\n");
      }
      f.close();
    }
  }
#endif
}

void MyMesh::logTxFail(mesh::Packet *pkt, int len) {
#if defined(WITH_MQTT_NEIGHBORS)
  if (neighbor_discover_active && pkt == neighbor_discover_request
      && neighbor_discover_next < neighbor_discover_count
      && (size_t)neighbor_discover_next < NEIGHBOR_SCOPE_RESULTS) {
    auto& entry = neighbor_discover_metadata[neighbor_discover_next];
    if (entry.status == ND_QUEUED) {
      entry.status = ND_SEND_FAILED;
      neighbor_discover_request = NULL;
      neighbor_discover_until = 0;
    }
  }
#endif

#if MESH_ENABLE_PACKET_FILE_LOGGING
  if (_logging) {
    File f = openAppend(PACKET_LOG_FILE);
    if (f) {
      f.print(getLogDateTime());
      f.printf(": TX FAIL!, len=%d (type=%d, route=%s, payload_len=%d)\n", len, pkt->getPayloadType(),
               pkt->isRouteDirect() ? "D" : "F", pkt->payload_len);
      f.close();
    }
  }
#endif
}

static int repeaterRxDelay(float base, float score, uint32_t air_time) {
#if MESH_STM32_COMPACT_RX_DELAY
  const float factor = mesh::stm32::rxDelayExp(mesh::stm32::rxDelayLog(base) * (0.85f - score));
#else
  const float factor = powf(base, 0.85f - score);
#endif
  return (int)((factor - 1.0f) * air_time);
}

int MyMesh::calcRxDelay(float score, uint32_t air_time) const {
  if (_prefs.rx_delay_base <= 0.0f) return 0;
  return repeaterRxDelay(_prefs.rx_delay_base, score, air_time);
}

bool MyMesh::evaluateScopeRewriteTiming(const mesh::Packet* packet,
                                        bool& fast_track) {
  fast_track = false;
#if defined(PORTABLE_MQTT_OBSERVER)
  (void)packet;
  return false;
#else
  if (packet == NULL || !packet->isRouteFlood()) return false;

  auto* matched_region = region_map.findMatch(packet, REGION_DENY_FLOOD);
  const bool incoming_region_allowed = matched_region != NULL;
  RegionEntry* incoming_region = packet->hasTransportCodes() ? matched_region : NULL;

  bool requirement_table_active = false;
  bool channel_requires_scope = findFloodChannelScopeRequirementMatch(
      packet, requirement_table_active);
  bool is_group_channel_packet =
      packet->getPayloadType() == PAYLOAD_TYPE_GRP_TXT
      || packet->getPayloadType() == PAYLOAD_TYPE_GRP_DATA;
  FloodFilterPolicy::ChannelScopeGate channel_scope_gate =
      FloodFilterPolicy::channelScopeGate(
          requirement_table_active, is_group_channel_packet,
          channel_requires_scope,
          packet->getRouteType() == ROUTE_TYPE_TRANSPORT_FLOOD,
          incoming_region_allowed);
  if (channel_scope_gate
      == FloodFilterPolicy::CHANNEL_SCOPE_REQUIRED_REJECTED) {
    return false;
  }

  mesh::Packet candidate = *packet;
  uint64_t filter_match_mask = evaluateFloodPacketFilterMatches(
      packet, incoming_region_allowed, incoming_region);
  bool channel_regionless_scope_set = false;
  bool scope_changed = applyFloodChannelScope(
      &candidate, fast_track, channel_regionless_scope_set, false);
  bool filter_scope_set = false;
  bool filter_fast_track = false;
  if (applyFloodPacketFilterScope(&candidate, filter_match_mask,
                                  filter_scope_set, filter_fast_track, false)) {
    scope_changed = true;
    fast_track = filter_fast_track;
  }
  return scope_changed;
#endif
}

bool MyMesh::shouldBypassRxDelay(const mesh::Packet* packet) {
  if (packet != NULL && packet->getPayloadType() == PAYLOAD_TYPE_OTA
      && isPacketOnTempRadio(packet)) return true;
  bool fast_track = false;
  return evaluateScopeRewriteTiming(packet, fast_track) && fast_track;
}

int MyMesh::calcRxDelayForPacket(const mesh::Packet* packet, float score,
                                 uint32_t air_time) {
  if (packet != NULL && packet->getPayloadType() == PAYLOAD_TYPE_OTA
      && isPacketOnTempRadio(packet)) return 0;
  bool fast_track = false;
  if (!evaluateScopeRewriteTiming(packet, fast_track)) {
    return calcRxDelay(score, air_time);
  }
  if (fast_track) return 0;

  float slow_base =
      FloodFilterPolicy::slowScopeRxDelayBase(_prefs.rx_delay_base);
  return repeaterRxDelay(slow_base, score, air_time);
}

uint32_t MyMesh::getRetransmitDelay(const mesh::Packet *packet) {
  uint32_t t = (_radio->getProfileAirtime(packet->radio_profile,
      packet->getRawLength(), packet->tx_cr) * _prefs.tx_delay_factor);
  return getRNG()->nextInt(0, 5*t + 1);
}
uint32_t MyMesh::getSlowScopeRetransmitDelay(const mesh::Packet* packet) {
  uint32_t airtime =
      _radio->getProfileAirtime(packet->radio_profile, packet->getRawLength(), packet->tx_cr);
  uint32_t max_delay = FloodFilterPolicy::slowScopeMaxDelay(airtime);
  return getRNG()->nextInt(0, max_delay + 1);
}
uint32_t MyMesh::getDirectRetransmitDelay(const mesh::Packet *packet) {
  uint32_t t = (_radio->getProfileAirtime(packet->radio_profile,
      packet->getRawLength(), packet->tx_cr) * _prefs.direct_tx_delay_factor);
  return getRNG()->nextInt(0, 5*t + 1);
}

void MyMesh::onRetryConfigChanged() {
  if (!_prefs.direct_retry_enabled) cancelAllDirectRetries();
  if (_prefs.disable_fwd || _prefs.flood_retry_attempts == 0) cancelAllFloodRetries();
}

bool MyMesh::extractDirectRetryPrefix(const mesh::Packet* packet, uint8_t* prefix, uint8_t& prefix_len) const {
  if (packet == NULL || !packet->isRouteDirect() || packet->getPathHashCount() == 0) {
    return false;
  }
  prefix_len = packet->getPathHashSize();
  memcpy(prefix, packet->path, prefix_len);
  return true;
}

static bool isDirectShortcutPayload(const mesh::Packet* packet) {
  if (packet == NULL || !packet->isRouteDirect()) {
    return false;
  }

  switch (packet->getPayloadType()) {
    case PAYLOAD_TYPE_PATH:
    case PAYLOAD_TYPE_REQ:
    case PAYLOAD_TYPE_RESPONSE:
    case PAYLOAD_TYPE_TXT_MSG:
    case PAYLOAD_TYPE_ANON_REQ:
      return true;
    default:
      return false;
  }
}

bool MyMesh::maybeShortCircuitDirect(mesh::Packet* packet) {
  if (!isDirectShortcutPayload(packet)) {
    return false;
  }

  uint8_t hash_size = packet->getPathHashSize();
  uint8_t hash_count = packet->getPathHashCount();
  if (hash_size == 0 || hash_size > MAX_ROUTE_HASH_BYTES || hash_count < 3) {
    return false;
  }

  int self_idx = -1;
  for (uint8_t i = 1; i + 1 < hash_count; i++) {
    if (self_id.isHashMatch(&packet->path[i * hash_size], hash_size)) {
      self_idx = i;
      break;
    }
  }
  if (self_idx < 1) {
    return false;
  }

  const SimpleMeshTables* tables = static_cast<const SimpleMeshTables*>(getTables());
  if (tables == NULL) {
    return false;
  }

  const uint8_t* previous_hop = &packet->path[(self_idx - 1) * hash_size];
  const uint8_t* next_hop = &packet->path[(self_idx + 1) * hash_size];
  if (tables->findRecentRepeaterByHash(previous_hop, hash_size) == NULL
      || tables->findRecentRepeaterByHash(next_hop, hash_size) == NULL) {
    return false;
  }

  uint8_t remaining_count = hash_count - (uint8_t)self_idx;
  memmove(packet->path, &packet->path[self_idx * hash_size], remaining_count * hash_size);
  packet->setPathHashCount(remaining_count);
  MESH_DEBUG_PRINTLN("direct shortcut: skipped %u planned hop(s), remaining=%u",
                     (uint32_t)self_idx,
                     (uint32_t)remaining_count);
  return true;
}

uint8_t MyMesh::getDirectRetryCodingRateForSNR(int8_t snr_x4) const {
  if (!_prefs.direct_retry_cr_enabled) return 0;
  if (snr_x4 >= _prefs.direct_retry_cr4_snr_x4) return 4;
  if (snr_x4 >= _prefs.direct_retry_cr5_snr_x4) return 5;
  if (snr_x4 <= _prefs.direct_retry_cr8_snr_x4) return 8;
  if (snr_x4 >= _prefs.direct_retry_cr7_snr_x4) return 7;
  return 7;
}

uint8_t MyMesh::getDirectRetryConfiguredMaxAttempts() const {
  return constrain(_prefs.direct_retry_attempts, 1, 15);
}

uint32_t MyMesh::getDirectRetryAttemptStepMillis() const {
  return _prefs.direct_retry_step_ms;
}

bool MyMesh::allowDirectRetry(const mesh::Packet* packet, const uint8_t* next_hop_hash, uint8_t next_hop_hash_len) const {
  if (!batteryAllowsTransmit(packet)) return false;
  if (_cli.morseReply().ownsReply(packet)) return false;
  if (_prefs.disable_fwd && _prefs.trace_when_repeat_off != 1 && packet
      && packet->isRouteDirect() && packet->getPayloadType() == PAYLOAD_TYPE_TRACE
      && packet->path_len > 0) return false;
  if (!_prefs.direct_retry_enabled) {
    return false;
  }
  if (!_prefs.direct_retry_recent_enabled) {
    return true;
  }
  if (next_hop_hash == NULL || next_hop_hash_len == 0) {
    return true;
  }
  const SimpleMeshTables* tables = static_cast<const SimpleMeshTables*>(getTables());
  const SimpleMeshTables::RecentRepeaterInfo* repeater = tables != NULL
      ? tables->findRecentRepeaterByHash(next_hop_hash, next_hop_hash_len)
      : NULL;

  if (repeater == NULL) {
    // Retry unknown repeaters too. If they fail, onDirectRetryFailed() seeds the
    // recent-repeater table below the +3.00 dB starting point.
    return true;
  }
  const auto* profiles = packet && packet->radio_profile == 1 ? _radio->profiles() : nullptr;
  const uint8_t sf = profiles ? profiles->secondary.params.sf : active_sf;
  const int16_t retry_floor_x4 = mesh::RadioProfiles::estimatedMinSnrX4(sf >= 5 && sf <= 12 ? sf : 10)
      + _prefs.direct_retry_snr_margin_x4;
  return (int16_t)repeater->snr_x4 >= retry_floor_x4;
}

void MyMesh::configureDirectRetryPacket(mesh::Packet* retry, const mesh::Packet* original, uint8_t retry_attempt) {
  int8_t snr_x4 = 12;  // unknown repeaters start at +3.00 dB
  const SimpleMeshTables* tables = static_cast<const SimpleMeshTables*>(getTables());
  if (tables != NULL) {
    uint8_t prefix[MAX_HASH_SIZE];
    uint8_t prefix_len = 0;
    if (extractDirectRetryPrefix(original, prefix, prefix_len)) {
      const SimpleMeshTables::RecentRepeaterInfo* repeater = tables->findRecentRepeaterByHash(prefix, prefix_len);
      if (repeater != NULL) {
        snr_x4 = repeater->snr_x4;
      }
    }
  }

  retry->tx_cr = getDirectRetryCodingRateForAttempt(getDirectRetryCodingRateForSNR(snr_x4), retry_attempt);
}

uint32_t MyMesh::getDirectRetryEchoDelay(const mesh::Packet* packet) const {
  uint32_t base_wait_millis = constrain((uint32_t)_prefs.direct_retry_base_ms, (uint32_t)10, (uint32_t)5000);
  if (packet == NULL) {
    return base_wait_millis;
  }

  // Use the driver's LoRa airtime calculation for the echo window.
  return base_wait_millis + getDirectRetryPacketAirtimeDelay(packet);
}

static uint8_t decodeDirectRetryTraceHashSize(uint8_t flags, uint8_t route_bytes) {
  uint8_t code = flags & 0x03;
  uint8_t size_pow2 = (uint8_t)(1U << code);
  uint8_t size_linear = (uint8_t)(code + 1U);

  bool pow2_ok = size_pow2 > 0 && (route_bytes % size_pow2) == 0;
  bool linear_ok = size_linear > 0 && (route_bytes % size_linear) == 0;

  if (pow2_ok && !linear_ok) return size_pow2;
  if (linear_ok && !pow2_ok) return size_linear;
  if (pow2_ok) return size_pow2;
  return size_linear;
}

uint8_t MyMesh::getDirectRetryMaxAttempts(const mesh::Packet* packet) const {
  if (packet != NULL && packet->getPayloadType() == PAYLOAD_TYPE_TXT_MSG) {
    return 21;
  }

  uint8_t configured_attempts = getDirectRetryConfiguredMaxAttempts();
  uint8_t total_hops = 0;

  if (packet != NULL) {
    if (packet->isRouteDirect() && packet->getPayloadType() == PAYLOAD_TYPE_TRACE && packet->payload_len >= 9) {
      uint8_t route_bytes = packet->payload_len - 9;
      uint8_t hash_size = decodeDirectRetryTraceHashSize(packet->payload[8], route_bytes);
      if (hash_size > 0) {
        total_hops = (uint8_t)(route_bytes / hash_size);
      }
    } else {
      total_hops = packet->getPathHashCount();
    }
  }

  uint8_t path_cap = 15;
  if (total_hops <= 3) {
    path_cap = 8;
  } else if (total_hops == 4) {
    path_cap = 12;
  }

  return configured_attempts < path_cap ? configured_attempts : path_cap;
}

uint32_t MyMesh::getDirectRetryAttemptDelay(const mesh::Packet* packet, uint8_t attempt_idx) {
  uint32_t retry_delay = getDirectRetryEchoDelay(packet) + ((uint32_t)attempt_idx * getDirectRetryAttemptStepMillis());
  if (packet == NULL) {
    return retry_delay;
  }
  return getDirectRetransmitDelay(packet) + retry_delay;
}

static void formatDirectRetryTarget(char* dest, size_t dest_len, const uint8_t* target_hash, uint8_t target_hash_len) {
  if (dest == NULL || dest_len == 0) {
    return;
  }
  if (target_hash == NULL || target_hash_len == 0 || target_hash_len > MAX_HASH_SIZE) {
    StrHelper::strncpy(dest, "-", dest_len);
    return;
  }

  size_t hex_len = (size_t)target_hash_len * 2;
  if (dest_len <= hex_len) {
    StrHelper::strncpy(dest, "-", dest_len);
    return;
  }

  mesh::Utils::toHex(dest, target_hash, target_hash_len);
  dest[hex_len] = 0;
}

static uint8_t getRetryLogCodingRate(const mesh::Packet* packet, uint8_t default_cr) {
  if (packet != NULL && packet->tx_cr >= 4 && packet->tx_cr <= 8) {
    return packet->tx_cr;
  }
  return default_cr;
}

void MyMesh::onDirectRetryEvent(const char* event, const mesh::Packet* packet, uint32_t delay_millis, uint8_t retry_attempt,
                                const uint8_t* target_hash, uint8_t target_hash_len, int16_t payload_type) {
#if defined(PORTABLE_MQTT_OBSERVER) \
    || (!MESH_DEBUG && !MESH_ENABLE_PACKET_FILE_LOGGING)
  (void)event; (void)packet; (void)delay_millis; (void)retry_attempt;
  (void)target_hash; (void)target_hash_len; (void)payload_type;
#else
  char type_label[8];
  char target_label[(MAX_HASH_SIZE * 2) + 1];
  const char* route_label = packet != NULL ? (packet->isRouteDirect() ? "D" : "F") : "D";
  if (packet != NULL) {
    snprintf(type_label, sizeof(type_label), "%u", (uint32_t)packet->getPayloadType());
  } else if (payload_type >= 0) {
    snprintf(type_label, sizeof(type_label), "%u", (uint32_t)payload_type);
  } else {
    strcpy(type_label, "?");
  }
  formatDirectRetryTarget(target_label, sizeof(target_label), target_hash, target_hash_len);
  uint8_t log_cr = getRetryLogCodingRate(packet, getDefaultTxCodingRate());
  uint16_t log_preamble_len = rxPowerSavingPreambleForParams(active_sf, active_bw);

#if MESH_DEBUG
  MESH_DEBUG_PRINTLN("direct retry %s attempt=%u delay=%lu type=%s route=%s target=%s cr=%u preamble_len=%u",
                     event ? event : "?",
                     (uint32_t)retry_attempt,
                     (unsigned long)delay_millis,
                     type_label,
                     route_label,
                     target_label,
                     (uint32_t)log_cr,
                     (uint32_t)log_preamble_len);
#endif
#if MESH_ENABLE_PACKET_FILE_LOGGING
  if (_logging) {
    File f = openAppend(PACKET_LOG_FILE);
    if (f) {
      f.print(getLogDateTime());
      f.printf(": direct retry %s attempt=%u delay=%lu type=%s route=%s target=%s cr=%u preamble_len=%u\n",
               event ? event : "?",
               (uint32_t)retry_attempt,
               (unsigned long)delay_millis,
               type_label,
               route_label,
               target_label,
               (uint32_t)log_cr,
               (uint32_t)log_preamble_len);
      f.close();
    }
  }
#endif
#endif
}

void MyMesh::onDirectRetryFailed(const uint8_t* next_hop_hash, uint8_t next_hop_hash_len) {
  if (next_hop_hash == NULL || next_hop_hash_len == 0) {
    return;
  }

  SimpleMeshTables* tables = static_cast<SimpleMeshTables*>(getTables());
  if (tables != NULL) {
    if (!tables->decrementRecentRepeaterSnrX4(next_hop_hash, next_hop_hash_len, 1)) {
      tables->setRecentRepeater(next_hop_hash, next_hop_hash_len, 11);
    }
  }
}

void MyMesh::onDirectRetrySucceeded(const uint8_t* next_hop_hash, uint8_t next_hop_hash_len, int8_t snr_x4) {
  if (next_hop_hash == NULL || next_hop_hash_len == 0) {
    return;
  }

  SimpleMeshTables* tables = static_cast<SimpleMeshTables*>(getTables());
  if (tables != NULL) {
    tables->setRecentRepeater(next_hop_hash, next_hop_hash_len, snr_x4);
  }
}

bool MyMesh::hasFloodRetryPrefixes() const {
  for (int i = 0; i < FLOOD_RETRY_PREFIX_SLOTS; i++) {
    const uint8_t* configured = _prefs.flood_retry_prefixes[i];
    if (configured[0] != 0 || configured[1] != 0 || configured[2] != 0) {
      return true;
    }
  }
  return false;
}

static bool configuredFloodRetryPrefixMatches(const uint8_t* configured,
                                              const uint8_t* observed,
                                              uint8_t observed_len) {
  return (configured[0] != 0 || configured[1] != 0 || configured[2] != 0)
      && routeHashPrefixesOverlap(configured, FLOOD_RETRY_PREFIX_LEN, observed, observed_len);
}

bool MyMesh::floodRetryLastHopMatches(const mesh::Packet* packet) const {
  if (packet == NULL || packet->getPathHashCount() == 0) {
    return false;
  }

  uint8_t hash_size = packet->getPathHashSize();
  if (hash_size == 0 || hash_size > MAX_ROUTE_HASH_BYTES) {
    return false;
  }

  const uint8_t* heard_prefix = &packet->path[(packet->getPathHashCount() - 1) * hash_size];
  for (int i = 0; i < FLOOD_RETRY_PREFIX_SLOTS; i++) {
    const uint8_t* configured = _prefs.flood_retry_prefixes[i];
    if (configuredFloodRetryPrefixMatches(configured, heard_prefix, hash_size)) {
      return true;
    }
  }

  return false;
}

bool MyMesh::floodRetryPrefixMatches(const mesh::Packet* packet) const {
  if (packet == NULL || packet->getPathHashCount() == 0) {
    return false;
  }

  uint8_t hash_size = packet->getPathHashSize();
  if (hash_size == 0 || hash_size > MAX_ROUTE_HASH_BYTES) {
    return false;
  }

  const uint8_t* path = packet->path;
  for (int hop = 0; hop < packet->getPathHashCount(); hop++) {
    for (int i = 0; i < FLOOD_RETRY_PREFIX_SLOTS; i++) {
      const uint8_t* configured = _prefs.flood_retry_prefixes[i];
      if (configuredFloodRetryPrefixMatches(configured, path, hash_size)) {
        return true;
      }
    }
    path += hash_size;
  }

  return false;
}

bool MyMesh::floodRetryPrefixIgnored(const uint8_t* prefix, uint8_t prefix_len) const {
  if (prefix == NULL || prefix_len == 0 || prefix_len > MAX_ROUTE_HASH_BYTES) {
    return false;
  }
  for (int i = 0; i < FLOOD_RETRY_IGNORE_PREFIXES; i++) {
    const uint8_t* ignored = _prefs.flood_retry_ignore_prefixes[i];
    if (configuredFloodRetryPrefixMatches(ignored, prefix, prefix_len)) {
      return true;
    }
  }
  return false;
}

uint8_t MyMesh::floodRetryEffectivePathLength(const mesh::Packet* packet, uint8_t max_hops) const {
  if (packet == NULL || !packet->isRouteFlood() || packet->getPathHashCount() == 0) {
    return 0;
  }

  uint8_t hash_size = packet->getPathHashSize();
  if (hash_size == 0 || hash_size > MAX_ROUTE_HASH_BYTES) {
    return packet->getPathHashCount();
  }

  uint8_t hop_count = packet->getPathHashCount();
  if (max_hops < hop_count) {
    hop_count = max_hops;
  }

  uint8_t effective_len = 0;
  const uint8_t* path = packet->path;
  for (uint8_t hop = 0; hop < hop_count; hop++) {
    if (!floodRetryPrefixIgnored(path, hash_size)) {
      effective_len++;
    }
    path += hash_size;
  }
  return effective_len;
}

bool MyMesh::floodRetryPrefixFresh(const uint8_t* prefix, uint8_t prefix_len) const {
  const SimpleMeshTables* tables = static_cast<const SimpleMeshTables*>(getTables());
  if (tables == NULL) {
    return false;
  }
  const auto* recent = tables->findRecentRepeaterByHash(prefix, prefix_len);
  if (recent == NULL || recent->last_heard_millis == 0) {
    return false;
  }
  return (uint32_t)(millis() - recent->last_heard_millis) <= 3600000UL;
}

static const uint8_t FLOOD_RETRY_BRIDGE_OTHER_BUCKET = FLOOD_RETRY_BRIDGE_BUCKETS;

static uint8_t floodRetryBucketMask(uint8_t bucket) {
  if (bucket >= 8) {
    return 0;
  }
  return (uint8_t)(1U << bucket);
}

uint8_t MyMesh::floodRetryBucketMaskForPrefix(const uint8_t* prefix, uint8_t prefix_len, bool require_fresh) const {
  if (prefix == NULL || prefix_len == 0 || prefix_len > MAX_ROUTE_HASH_BYTES) {
    return 0;
  }
  if (floodRetryPrefixIgnored(prefix, prefix_len)) {
    return 0;
  }
  if (require_fresh && !floodRetryPrefixFresh(prefix, prefix_len)) {
    return 0;
  }
  uint8_t mask = 0;
  for (int bucket = 0; bucket < FLOOD_RETRY_BRIDGE_BUCKETS; bucket++) {
    for (int i = 0; i < FLOOD_RETRY_BUCKET_PREFIXES; i++) {
      const uint8_t* configured = _prefs.flood_retry_bridge_buckets[bucket][i];
      if (configuredFloodRetryPrefixMatches(configured, prefix, prefix_len)) {
        mask |= floodRetryBucketMask((uint8_t)bucket);
        break;
      }
    }
  }
  for (int i = 0; i < FLOOD_RETRY_PREFIX_SLOTS; i++) {
    if (configuredFloodRetryPrefixMatches(_prefs.flood_retry_prefixes[i], prefix, prefix_len)) {
      mask |= floodRetryBucketMask(FLOOD_RETRY_BRIDGE_OTHER_BUCKET);
      break;
    }
  }
  return mask;
}

uint8_t MyMesh::floodRetryBucketMaskForPathHop(const uint8_t* prefix, uint8_t prefix_len, uint8_t hop,
                                               uint8_t progress_marker) const {
  return floodRetryBucketMaskForPrefix(prefix, prefix_len, hop < progress_marker);
}

uint8_t MyMesh::floodRetrySourceMask(const mesh::Packet* packet) const {
  if (packet == NULL) {
    return 0;
  }
  uint8_t hash_size = packet->getPathHashSize();
  if (hash_size == 0 || hash_size > MAX_ROUTE_HASH_BYTES) {
    return 0;
  }
  if (packet->getPathHashCount() < 2) {
    return floodRetryBucketMask(FLOOD_RETRY_BRIDGE_OTHER_BUCKET);
  }
  const uint8_t* source_prefix = &packet->path[(packet->getPathHashCount() - 2) * hash_size];
  return floodRetryBucketMaskForPrefix(source_prefix, hash_size, true);
}

bool MyMesh::floodRetryBridgeBucketFresh(uint8_t bucket) const {
  if (bucket > FLOOD_RETRY_BRIDGE_OTHER_BUCKET) {
    return false;
  }

  const uint8_t (*prefixes)[FLOOD_RETRY_PREFIX_LEN];
  uint8_t prefix_count;
  if (bucket == FLOOD_RETRY_BRIDGE_OTHER_BUCKET) {
    prefixes = _prefs.flood_retry_prefixes;
    prefix_count = FLOOD_RETRY_PREFIX_SLOTS;
  } else {
    prefixes = _prefs.flood_retry_bridge_buckets[bucket];
    prefix_count = FLOOD_RETRY_BUCKET_PREFIXES;
  }

  for (uint8_t i = 0; i < prefix_count; i++) {
    const uint8_t* configured = prefixes[i];
    if ((configured[0] != 0 || configured[1] != 0 || configured[2] != 0)
        && !floodRetryPrefixIgnored(configured, FLOOD_RETRY_PREFIX_LEN)
        && floodRetryPrefixFresh(configured, FLOOD_RETRY_PREFIX_LEN)) {
      return true;
    }
  }

  const FloodRetryBridgeReachability& reachable = flood_retry_bridge_reachability[bucket];
  if (reachable.prefix_len == 0 || reachable.last_heard_millis == 0
      || (uint32_t)(millis() - reachable.last_heard_millis) > 3600000UL) {
    return false;
  }
  return (floodRetryBucketMaskForPrefix(reachable.prefix, reachable.prefix_len, false)
          & floodRetryBucketMask(bucket)) != 0;
}

void MyMesh::recordFloodRetryBridgeReachability(const uint8_t* prefix, uint8_t prefix_len,
                                                uint8_t bucket_mask) {
  if (prefix == NULL || prefix_len == 0 || prefix_len > MAX_ROUTE_HASH_BYTES) {
    return;
  }

  uint32_t now = millis();
  if (now == 0) {
    now = 1;  // zero means unused
  }
  for (uint8_t bucket = 0; bucket <= FLOOD_RETRY_BRIDGE_OTHER_BUCKET; bucket++) {
    if ((bucket_mask & floodRetryBucketMask(bucket)) == 0) {
      continue;
    }
    FloodRetryBridgeReachability& reachable = flood_retry_bridge_reachability[bucket];
    memset(reachable.prefix, 0, sizeof(reachable.prefix));
    memcpy(reachable.prefix, prefix, prefix_len);
    reachable.prefix_len = prefix_len;
    reachable.last_heard_millis = now;
  }
}

uint8_t MyMesh::floodRetryBridgeTargetMask(uint8_t source_mask) const {
  uint8_t mask = 0;
  for (int bucket = 0; bucket < FLOOD_RETRY_BRIDGE_BUCKETS; bucket++) {
    uint8_t bucket_mask = floodRetryBucketMask((uint8_t)bucket);
    if ((source_mask & bucket_mask) != 0) {
      continue;
    }
    if (floodRetryBridgeBucketFresh((uint8_t)bucket)) {
      mask |= bucket_mask;
    }
  }
  uint8_t other_mask = floodRetryBucketMask(FLOOD_RETRY_BRIDGE_OTHER_BUCKET);
  if ((source_mask & other_mask) == 0
      && floodRetryBridgeBucketFresh(FLOOD_RETRY_BRIDGE_OTHER_BUCKET)) {
    mask |= other_mask;
  }
  return mask;
}

uint8_t MyMesh::floodRetryBridgeHeardMask(const mesh::Packet* packet, uint8_t source_mask,
                                          uint8_t progress_marker) const {
  if (packet == NULL || packet->getPathHashCount() == 0) {
    return 0;
  }
  uint8_t hash_size = packet->getPathHashSize();
  if (hash_size == 0 || hash_size > MAX_ROUTE_HASH_BYTES) {
    return 0;
  }

  uint8_t mask = 0;
  const uint8_t* path = packet->path;
  for (int hop = 0; hop < packet->getPathHashCount(); hop++) {
    if (progress_marker > 0 && hop == progress_marker - 1) {
      path += hash_size;
      continue;
    }
    uint8_t bucket_mask = floodRetryBucketMaskForPathHop(path, hash_size, (uint8_t)hop, progress_marker);
    mask |= bucket_mask & (uint8_t)~source_mask;
    path += hash_size;
  }
  return mask;
}

bool MyMesh::floodRetryBridgeEligible(const mesh::Packet* packet) const {
  FloodRetryBridgeState* state = floodRetryBridgeStateFor(packet, false);
  if (state != NULL) {
    return (state->heard_mask & state->target_mask) != state->target_mask;
  }

  uint8_t source_mask = floodRetrySourceMask(packet);
  if (source_mask == 0) {
    return false;
  }
  uint8_t target_mask = floodRetryBridgeTargetMask(source_mask);
  if (target_mask == 0) {
    return false;
  }
  uint8_t progress_marker = packet->getPathHashCount();
  uint8_t heard_mask = floodRetryBridgeHeardMask(packet, source_mask, progress_marker) & target_mask;
  return (heard_mask & target_mask) != target_mask;
}

MyMesh::FloodRetryBridgeState* MyMesh::floodRetryBridgeStateFor(const mesh::Packet* packet, bool create) const {
  if (packet == NULL) {
    return NULL;
  }

  uint8_t key[MAX_HASH_SIZE];
  packet->calculatePacketHash(key);
  FloodRetryBridgeState* free_slot = NULL;
  for (int i = 0; i < TOTAL_FLOOD_RETRY_SLOTS; i++) {
    if (i / MAX_FLOOD_RETRY_SLOTS != packet->radio_profile) continue;
    if (flood_retry_bridge_states[i].active
        && memcmp(flood_retry_bridge_states[i].key, key, MAX_HASH_SIZE) == 0) {
      return &flood_retry_bridge_states[i];
    }
    if (!flood_retry_bridge_states[i].active && free_slot == NULL) {
      free_slot = &flood_retry_bridge_states[i];
    }
  }
  if (!create || free_slot == NULL) {
    return NULL;
  }

  uint8_t source_mask = floodRetrySourceMask(packet);
  if (source_mask == 0) {
    return NULL;
  }

  uint8_t target_mask = floodRetryBridgeTargetMask(source_mask);
  if (target_mask == 0) {
    return NULL;
  }

  uint8_t progress_marker = packet->getPathHashCount();
  uint8_t heard_mask = floodRetryBridgeHeardMask(packet, source_mask, progress_marker) & target_mask;
  if ((heard_mask & target_mask) == target_mask) {
    return NULL;
  }

  memset(free_slot, 0, sizeof(*free_slot));
  memcpy(free_slot->key, key, sizeof(free_slot->key));
  free_slot->source_mask = source_mask;
  free_slot->target_mask = target_mask;
  free_slot->heard_mask = heard_mask;
  free_slot->progress_marker = progress_marker;
  free_slot->active = true;
  return free_slot;
}

bool MyMesh::allowFloodRetry(const mesh::Packet* packet) const {
  if (!batteryAllowsTransmit(packet)) return false;
  if (_cli.morseReply().ownsReply(packet)) return false;
  if (_prefs.disable_fwd || constrain(_prefs.flood_retry_attempts, 0, 15) == 0) {
    return false;
  }
  if (packet != NULL
      && packet->flood_retry_policy == mesh::FLOOD_RETRY_POLICY_DENY) {
    return false;
  }
  if (packet != NULL && packet->getPayloadType() == PAYLOAD_TYPE_ADVERT && !_prefs.flood_retry_advert_enabled) {
    return false;
  }
  if (!_prefs.flood_retry_bridge_enabled) {
    return true;
  }
  return floodRetryBridgeEligible(packet);
}

bool MyMesh::prepareFloodRetry(const mesh::Packet* packet) const {
  if (!_prefs.flood_retry_bridge_enabled) {
    return true;
  }
  return floodRetryBridgeStateFor(packet, true) != NULL;
}

void MyMesh::clearFloodRetryBridgeStateByKey(const uint8_t* retry_key, uint8_t radio_profile) {
  if (retry_key == NULL) {
    return;
  }
  for (int i = 0; i < TOTAL_FLOOD_RETRY_SLOTS; i++) {
    if (i / MAX_FLOOD_RETRY_SLOTS != radio_profile) continue;
    if (flood_retry_bridge_states[i].active
        && memcmp(flood_retry_bridge_states[i].key, retry_key, MAX_HASH_SIZE) == 0) {
      flood_retry_bridge_states[i].active = false;
      return;
    }
  }
}

void MyMesh::refreshFloodRetryReachability(const mesh::Packet* packet) {
  if (packet == NULL || !packet->isRouteFlood() || packet->getPathHashCount() == 0) {
    return;
  }

  uint8_t hash_size = packet->getPathHashSize();
  if (hash_size == 0 || hash_size > MAX_ROUTE_HASH_BYTES) {
    return;
  }

  SimpleMeshTables* tables = static_cast<SimpleMeshTables*>(getTables());
  if (tables == NULL) {
    return;
  }

  uint8_t path_count = packet->getPathHashCount();
  const uint8_t* last_hop = &packet->path[(path_count - 1) * hash_size];
  tables->setRecentRepeater(last_hop, hash_size, packet->_snr, false, true);

  const uint8_t* path = packet->path;
  if (_prefs.flood_retry_bridge_enabled) {
    FloodRetryBridgeState* state = floodRetryBridgeStateFor(packet, false);
    if (state != NULL) {
      for (uint8_t hop = 0; hop < path_count; hop++) {
        if (state->progress_marker > 0 && hop == state->progress_marker - 1) {
          path += hash_size;
          continue;
        }
        uint8_t bucket_mask = floodRetryBucketMaskForPathHop(path, hash_size, (uint8_t)hop,
                                                             state->progress_marker);
        bucket_mask &= state->target_mask & (uint8_t)~state->source_mask;
        if (bucket_mask != 0 && hop != path_count - 1) {
          recordFloodRetryBridgeReachability(path, hash_size, bucket_mask);
        }
        path += hash_size;
      }
    }
  }
}

void MyMesh::formatFloodRetryPath(char* dest, size_t dest_len, const mesh::Packet* packet) const {
  if (dest == NULL || dest_len == 0) {
    return;
  }
  dest[0] = 0;

  if (packet == NULL || packet->getPathHashCount() == 0) {
    StrHelper::strncpy(dest, "-", dest_len);
    return;
  }

  uint8_t hash_size = packet->getPathHashSize();
  if (hash_size == 0 || hash_size > MAX_ROUTE_HASH_BYTES) {
    StrHelper::strncpy(dest, "invalid", dest_len);
    return;
  }

  char* out = dest;
  size_t remaining = dest_len;
  const uint8_t* path = packet->path;
  for (int hop = 0; hop < packet->getPathHashCount(); hop++) {
    size_t needed = (hop > 0 ? 1 : 0) + ((size_t)hash_size * 2) + 1;
    if (remaining < needed) {
      if (remaining > 4) {
        strcpy(out, "...");
      }
      return;
    }
    if (hop > 0) {
      *out++ = '>';
      remaining--;
    }
    mesh::Utils::toHex(out, path, hash_size);
    out += (size_t)hash_size * 2;
    remaining -= (size_t)hash_size * 2;
    path += hash_size;
  }
}

bool MyMesh::hasFloodRetryHeard(const mesh::Packet* packet) const {
  if (packet == NULL || packet->getPathHashCount() == 0) return false;
  const uint8_t hash_size = packet->getPathHashSize();
  if (hash_size == 0 || hash_size > MAX_ROUTE_HASH_BYTES) return false;
  if (!_prefs.flood_retry_bridge_enabled) return true;
  FloodRetryBridgeState* state = floodRetryBridgeStateFor(packet, false);
  return state != NULL && (floodRetryBridgeHeardMask(packet, state->source_mask,
      state->progress_marker) & state->target_mask) != 0;
}

bool MyMesh::formatFloodRetryHeard(char* dest, size_t dest_len, const mesh::Packet* packet) const {
  if (dest == NULL || dest_len == 0 || packet == NULL || packet->getPathHashCount() == 0) {
    return false;
  }
  dest[0] = 0;

  uint8_t hash_size = packet->getPathHashSize();
  if (hash_size == 0 || hash_size > MAX_ROUTE_HASH_BYTES) {
    return false;
  }

  char* out = dest;
  size_t remaining = dest_len;
  bool first = true;

  if (_prefs.flood_retry_bridge_enabled) {
    FloodRetryBridgeState* state = floodRetryBridgeStateFor(packet, false);
    if (state == NULL) {
      return false;
    }
    const uint8_t* path = packet->path;
    for (int hop = 0; hop < packet->getPathHashCount(); hop++) {
      if (state->progress_marker > 0 && hop == state->progress_marker - 1) {
        path += hash_size;
        continue;
      }
      uint8_t matching_mask = floodRetryBucketMaskForPathHop(path, hash_size, (uint8_t)hop,
                                                              state->progress_marker);
      matching_mask &= state->target_mask & (uint8_t)~state->source_mask;
      for (uint8_t bucket = 0; bucket <= FLOOD_RETRY_BRIDGE_OTHER_BUCKET; bucket++) {
        uint8_t bucket_mask = floodRetryBucketMask(bucket);
        if ((matching_mask & bucket_mask) == 0) {
          continue;
        }
        char bucket_label[8];
        if (bucket == FLOOD_RETRY_BRIDGE_OTHER_BUCKET) {
          strcpy(bucket_label, "other");
        } else {
          snprintf(bucket_label, sizeof(bucket_label), "b%d", bucket + 1);
        }
        size_t needed = (first ? 0 : 1) + strlen(bucket_label) + 1 + ((size_t)hash_size * 2) + 1;
        if (remaining < needed) {
          if (remaining > 4) {
            strcpy(out, "...");
          }
          return dest[0] != 0;
        }
        if (!first) {
          *out++ = ',';
          remaining--;
        }
        int n = snprintf(out, remaining, "%s:", bucket_label);
        if (n < 0 || (size_t)n >= remaining) {
          return dest[0] != 0;
        }
        out += n;
        remaining -= n;
        mesh::Utils::toHex(out, path, hash_size);
        out += (size_t)hash_size * 2;
        remaining -= (size_t)hash_size * 2;
        first = false;
      }
      path += hash_size;
    }
    return dest[0] != 0;
  }

  const uint8_t* heard_prefix = &packet->path[(packet->getPathHashCount() - 1) * hash_size];
  if (remaining < ((size_t)hash_size * 2) + 1) {
    return false;
  }
  mesh::Utils::toHex(out, heard_prefix, hash_size);
  return true;
}

void MyMesh::onFloodRetryEvent(const char* event, const mesh::Packet* packet, uint32_t delay_millis, uint8_t retry_attempt) {
#if defined(PORTABLE_MQTT_OBSERVER)
  (void)event; (void)packet; (void)delay_millis; (void)retry_attempt;
  return;
#endif
  if (event == NULL) {
    return;
  }

  if (strcmp(event, "failure") == 0) {
    return;
  }

  if (packet == NULL) {
    MESH_DEBUG_PRINTLN("flood retry %s (retry=%u, elapsed_ms=%lu, packet=released)",
                       event, (unsigned int)retry_attempt, (unsigned long)delay_millis);
#if MESH_ENABLE_PACKET_FILE_LOGGING
    if (_logging) {
      File f = openAppend(PACKET_LOG_FILE);
      if (f) {
        f.print(getLogDateTime());
        f.printf(": FLOOD RETRY %s (retry=%u, elapsed_ms=%lu, packet=released)\n",
                 event, (unsigned int)retry_attempt, (unsigned long)delay_millis);
        f.close();
      }
    }
#endif
    return;
  }

#if MESH_DEBUG || MESH_ENABLE_PACKET_FILE_LOGGING
  const char* time_label = "time_ms";
  if (strcmp(event, "queued") == 0 || strcmp(event, "dropped_queue_full") == 0) {
    time_label = "wait_ms";
  } else if (strcmp(event, "resent") == 0 || strcmp(event, "failed_all_tries") == 0
      || strcmp(event, "failure") == 0 || strncmp(event, "dropped_", 8) == 0) {
    time_label = "elapsed_ms";
  } else if (strcmp(event, "good") == 0) {
    time_label = "echo_ms";
  }

  char path_log[208];
  char heard_log[96];
  char heard_suffix[112];
  formatFloodRetryPath(path_log, sizeof(path_log), packet);
  heard_suffix[0] = 0;
  if (strcmp(event, "good") == 0 && formatFloodRetryHeard(heard_log, sizeof(heard_log), packet)) {
    refreshFloodRetryReachability(packet);
    snprintf(heard_suffix, sizeof(heard_suffix), ", heard=%s", heard_log);
  }
  uint8_t log_cr = getRetryLogCodingRate(packet, getDefaultTxCodingRate());
  uint16_t log_preamble_len = rxPowerSavingPreambleForParams(active_sf, active_bw);

  MESH_DEBUG_PRINTLN("flood retry %s (retry=%u, type=%d, route=%s, payload_len=%d, hop=%u, path=%s%s, %s=%lu, cr=%u, preamble_len=%u)",
                     event,
                     (unsigned int)retry_attempt,
                     (uint32_t)packet->getPayloadType(),
                     packet->isRouteDirect() ? "D" : "F",
                     (uint32_t)packet->payload_len,
                     (unsigned int)packet->getPathHashCount(),
                     path_log,
                     heard_suffix,
                     time_label,
                     (unsigned long)delay_millis,
                     (uint32_t)log_cr,
                     (uint32_t)log_preamble_len);

#if MESH_ENABLE_PACKET_FILE_LOGGING
  if (_logging) {
    File f = openAppend(PACKET_LOG_FILE);
    if (f) {
      f.print(getLogDateTime());
      f.printf(": FLOOD RETRY %s (retry=%u, type=%d, route=%s, payload_len=%d, hop=%u, path=%s%s, %s=%lu, cr=%u, preamble_len=%u)\n",
               event,
               (unsigned int)retry_attempt,
               (uint32_t)packet->getPayloadType(),
               packet->isRouteDirect() ? "D" : "F",
               (uint32_t)packet->payload_len,
               (unsigned int)packet->getPathHashCount(),
               path_log,
               heard_suffix,
               time_label,
               (unsigned long)delay_millis,
               (uint32_t)log_cr,
               (uint32_t)log_preamble_len);
      f.close();
    }
  }
#endif
#else
  // Routing must not depend on formatting a discarded diagnostic string.
  if (strcmp(event, "good") == 0 && hasFloodRetryHeard(packet))
    refreshFloodRetryReachability(packet);
#endif
}

void MyMesh::onFloodRetrySlotReleased(const uint8_t* retry_key, uint8_t radio_profile) {
  clearFloodRetryBridgeStateByKey(retry_key, radio_profile);
}

bool MyMesh::hasFloodRetryTargetPrefix(const mesh::Packet* packet) const {
  if (_prefs.flood_retry_bridge_enabled) {
    return false;
  }
  return floodRetryPrefixMatches(packet);
}

uint8_t MyMesh::getFloodRetryMaxPathLength(const mesh::Packet* packet) const {
  uint8_t gate = _prefs.flood_retry_max_path;
  if (gate != FLOOD_RETRY_PATH_GATE_DISABLED) {
    if (gate > 63) {
      gate = FLOOD_RETRY_ROOFTOP_MAX_PATH;
    }

    uint8_t raw_hops = packet != NULL ? packet->getPathHashCount() : 0;
    uint8_t effective_hops = floodRetryEffectivePathLength(packet);
    uint8_t ignored_hops = raw_hops > effective_hops ? raw_hops - effective_hops : 0;
    uint16_t adjusted_gate = (uint16_t)gate + ignored_hops;
    gate = adjusted_gate > 63 ? 63 : (uint8_t)adjusted_gate;
  }

  uint8_t group_data_gate = _prefs.flood_retry_group_max_path == FLOOD_RETRY_PATH_GATE_DISABLED
      ? FLOOD_RETRY_PATH_GATE_DISABLED
      : constrain(_prefs.flood_retry_group_max_path, 0, 63);
  return applyGroupDataFloodRetryPathGate(packet, gate, group_data_gate);
}

uint8_t MyMesh::getFloodRetryMaxAttempts(const mesh::Packet* packet) const {
  if (!batteryAllowsTransmit(packet)) return 0;
  if (_prefs.disable_fwd) {
    return 0;
  }

  uint8_t attempts = constrain(_prefs.flood_retry_attempts, 0, 15);
  uint16_t scaled_attempts = attempts;
  uint8_t hops = packet != NULL ? packet->getPathHashCount() : 0;
  if (hops == 0) {
    scaled_attempts = (uint16_t)attempts * 2U;
  } else if (hops == 1) {
    scaled_attempts = (((uint16_t)attempts * 3U) + 1U) / 2U;
  }
  return scaled_attempts > 15 ? 15 : (uint8_t)scaled_attempts;
}

bool MyMesh::isFloodRetryEchoTarget(const mesh::Packet* packet, uint8_t progress_marker) const {
  if (packet == NULL || !packet->isRouteFlood()) {
    return false;
  }
  if (packet->getPathHashCount() == 0) {
    return false;
  }
  uint8_t hash_size = packet->getPathHashSize();
  if (hash_size == 0 || hash_size > MAX_ROUTE_HASH_BYTES) {
    return false;
  }
  const uint8_t* heard_prefix = &packet->path[(packet->getPathHashCount() - 1) * hash_size];
  if (floodRetryPrefixIgnored(heard_prefix, hash_size)) {
    return false;
  }
  if (_prefs.flood_retry_bridge_enabled) {
    FloodRetryBridgeState* state = floodRetryBridgeStateFor(packet, false);
    if (state == NULL) {
      return false;
    }
    state->heard_mask |= floodRetryBridgeHeardMask(packet, state->source_mask, state->progress_marker) & state->target_mask;
    return (state->heard_mask & state->target_mask) == state->target_mask;
  }
  if (hasFloodRetryPrefixes()) {
    return floodRetryLastHopMatches(packet);
  }
  return true;
}

static void formatLocalSnrX4(char* dest, size_t dest_len, int16_t snr_x4) {
  int16_t v = snr_x4;
  const char* sign = "";
  if (v < 0) {
    sign = "-";
    v = -v;
  }
  snprintf(dest, dest_len, "%s%d.%02d", sign, v / 4, (v % 4) * 25);
  size_t len = strlen(dest);
  if (len > 3 && dest[len - 1] == '0') {
    dest[len - 1] = 0;
  }
}

void MyMesh::formatRecentRepeatersReply(char *reply, int page,
                                        const uint8_t* search_prefix,
                                        uint8_t search_prefix_len) {
  const SimpleMeshTables* tables = static_cast<const SimpleMeshTables*>(getTables());
  if (tables == NULL) {
    strcpy(reply, "Error: unsupported");
    return;
  }
  const bool is_search = search_prefix != NULL && search_prefix_len > 0;
  int count = is_search
      ? tables->getRecentRepeaterMatchingCount(search_prefix, search_prefix_len)
      : tables->getRecentRepeaterCount();
  if (count <= 0) {
    if (is_search) {
      char search_hex[MAX_ROUTE_HASH_BYTES * 2 + 1];
      mesh::Utils::toHex(search_hex, search_prefix, search_prefix_len);
      search_hex[search_prefix_len * 2] = 0;
      snprintf(reply, 160, "> %s -none-", search_hex);
    } else {
      strcpy(reply, "> -none-");
    }
    return;
  }

  // Search rows include their compact recorded age. Six worst-case rows plus the
  // page header still fit the 160-byte remote CLI reply buffer.
  const int page_size = is_search ? 6 : 10;
  int pages = (count + page_size - 1) / page_size;
  if (page < 1) page = 1;
  if (page > pages) page = pages;

  int len;
  if (is_search) {
    char search_hex[MAX_ROUTE_HASH_BYTES * 2 + 1];
    mesh::Utils::toHex(search_hex, search_prefix, search_prefix_len);
    search_hex[search_prefix_len * 2] = 0;
    len = snprintf(reply, 160, "> %s %d/%d (%d matches)",
                   search_hex, page, pages, count);
  } else {
    len = snprintf(reply, 160, "> %d/%d", page, pages);
  }
  int start = (page - 1) * page_size;
  for (int i = 0; i < page_size && len < 150; i++) {
    const SimpleMeshTables::RecentRepeaterInfo* info = is_search
        ? tables->getRecentRepeaterMatchingBySortedIdx(
              search_prefix, search_prefix_len, start + i)
        : tables->getRecentRepeaterBySortedIdx(start + i);
    if (info == NULL) break;
    char prefix[MAX_ROUTE_HASH_BYTES * 2 + 1];
    char snr[12];
    alignas(uint32_t) uint8_t recorded_prefix[MAX_ROUTE_HASH_BYTES];
    SimpleMeshTables::copyRecentRepeaterPrefix(recorded_prefix, *info);
    mesh::Utils::toHex(prefix, recorded_prefix, info->prefix_len);
    prefix[info->prefix_len * 2] = 0;
    formatLocalSnrX4(snr, sizeof(snr), info->snr_x4);
    if (is_search) {
      const uint32_t age_seconds =
          (uint32_t)(millis() - info->last_heard_millis) / 1000UL;
      char age[12];
      mesh::cli::formatRecentRepeaterAge(age, sizeof(age), age_seconds);
      len += snprintf(&reply[len], 160 - len, "\n%s,%s%s,%s",
                      prefix,
                      snr[0] == '-' ? "" : " ",
                      snr,
                      age);
    } else {
      len += snprintf(&reply[len], 160 - len, "\n%s,%s%s",
                      prefix,
                      snr[0] == '-' ? "" : " ",
                      snr);
    }
  }
}

void MyMesh::printRecentRepeatersSerial() {
#if defined(WITH_WEBCONFIG) || defined(ETHERNET_ENABLED)
  if (_command_output) {
    _local_cli_output.startRows(*_command_output,
        [](void* context, size_t& row, char* out, size_t capacity) -> size_t {
          auto& owner = *static_cast<MyMesh*>(context);
          const auto* tables = static_cast<const SimpleMeshTables*>(owner.getTables());
          const auto* info = tables ? tables->getRecentRepeaterBySortedIdx(row++) : nullptr;
          if (!info) return 0;
          char prefix[MAX_ROUTE_HASH_BYTES * 2 + 1], snr[12];
          alignas(uint32_t) uint8_t recorded_prefix[MAX_ROUTE_HASH_BYTES];
          SimpleMeshTables::copyRecentRepeaterPrefix(recorded_prefix, *info);
          mesh::Utils::toHex(prefix, recorded_prefix, info->prefix_len);
          formatLocalSnrX4(snr, sizeof(snr), info->snr_x4);
          return snprintf(out, capacity, "%s,%s%s\r\n", prefix, snr[0] == '-' ? "" : " ", snr);
        }, this, "Recent repeaters:\r\n");
    return;
  }
#endif
  const SimpleMeshTables* tables = static_cast<const SimpleMeshTables*>(getTables());
  if (tables == NULL) {
    mesh::usbConsolePort().printf("Error: unsupported\r\n");
    return;
  }

#if MESH_USB_CONSOLE_COOPERATIVE
  if (hasPendingSerialOutput()) {
    mesh::usbConsolePort().printf("Err - USB output busy\r\n");
    return;
  }
  serial_recent_count = tables->getRecentRepeaterCount();
  serial_recent_next = 0;
  serial_recent_header = true;
  serial_recent_has_cursor = false;
  servicePendingSerialOutput();
#else
  int count = tables->getRecentRepeaterCount();
  mesh::usbConsolePort().printf("Recent repeaters (%d):\n", count);
  if (count <= 0) {
    mesh::usbConsolePort().printf("-none-\r\n");
    return;
  }

  for (int i = 0; i < count; i++) {
    const SimpleMeshTables::RecentRepeaterInfo* info = tables->getRecentRepeaterBySortedIdx(i);
    if (info == NULL) break;
    char prefix[MAX_ROUTE_HASH_BYTES * 2 + 1];
    char snr[12];
    alignas(uint32_t) uint8_t recorded_prefix[MAX_ROUTE_HASH_BYTES];
    SimpleMeshTables::copyRecentRepeaterPrefix(recorded_prefix, *info);
    mesh::Utils::toHex(prefix, recorded_prefix, info->prefix_len);
    prefix[info->prefix_len * 2] = 0;
    formatLocalSnrX4(snr, sizeof(snr), info->snr_x4);
    mesh::usbConsolePort().printf("%s,%s%s\n", prefix, snr[0] == '-' ? "" : " ", snr);
  }
#endif
}

bool MyMesh::setRecentRepeater(const uint8_t* prefix, uint8_t prefix_len, int8_t snr_x4) {
  SimpleMeshTables* tables = static_cast<SimpleMeshTables*>(getTables());
  return tables != NULL && tables->setRecentRepeater(prefix, prefix_len, snr_x4);
}

void MyMesh::clearRecentRepeaters() {
  SimpleMeshTables* tables = static_cast<SimpleMeshTables*>(getTables());
  if (tables != NULL) {
    tables->clearRecentRepeaters();
  }
}

void MyMesh::expireRecentRepeatersIfDue() {
  if (!next_recent_repeater_sweep || !millisHasNowPassed(next_recent_repeater_sweep)) {
    return;
  }

  SimpleMeshTables* tables = static_cast<SimpleMeshTables*>(getTables());
  if (tables != NULL) {
    int expired = tables->expireRecentRepeaters(_ms->getMillis(), RECENT_REPEATER_MAX_AGE_MILLIS);
    if (expired > 0) {
      MESH_DEBUG_PRINTLN("Recent repeaters: expired %d entries", expired);
    }
  }
  next_recent_repeater_sweep = futureMillis(RECENT_REPEATER_SWEEP_INTERVAL_MILLIS);
}

bool MyMesh::isolatedRxOnlyIngress(const mesh::Packet& packet) const {
  if (packet.radio_profile != 1 || packet.radio_local) return false;
  const auto* profiles = _radio->profiles();
  return profiles && profiles->secondary.mode == mesh::RadioProfileMode::Rx
      && profiles->transmitMask(1) == 0;
}

bool MyMesh::silentAdminTextIngress(const mesh::Packet& packet) const {
  if (region_load_active || packet.radio_local || packet.radio_profile != 1 || !packet.isRouteDirect()) return false;
  const auto* profiles = _radio->profiles();
  return profiles && profiles->adminReplyTxPolicy(1, false) == mesh::RADIO_TX_OFF;
}

static bool isFastZeroHopCliQuery(const mesh::Packet& packet, const ClientInfo& client,
                                 uint8_t flags) {
#if MESH_DISABLE_FAST_ZERO_HOP_CLI_REPLY
  return false;
#else
  return flags != TXT_TYPE_PLAIN && client.isAdmin() && packet.isRouteDirect()
      && packet.getPathHashCount() == 0;
#endif
}

#if !MESH_DISABLE_FAST_ZERO_HOP_CLI_REPLY
__attribute__((noinline))
#endif
static bool isFastCliRead(const char* command) {
#if MESH_DISABLE_FAST_ZERO_HOP_CLI_REPLY
  return false;
#else
  if (mesh::Utils::isHexChar(command[0]) && mesh::Utils::isHexChar(command[1])
      && command[2] == '|') {
    command += 3;
  }
  if (strcmp(command, "ver") == 0 || strcmp(command, "version") == 0
      || strcmp(command, "board") == 0 || strcmp(command, "powersaving") == 0
      || strcmp(command, "tempradio") == 0) return true;
  if (strncmp(command, "get ", 4) != 0) return false;

  // These exact forms produce one bounded reply from retained state. Keep
  // storage, live hardware, bulk reports, and command aliases with write
  // arguments on the ordinary reply schedule.
  static constexpr const char* keys[] = {
    // Identity and basic preferences.
    "af", "allow.read.only", "config.cap", "dutycycle", "hardware", "int.thresh", "lat",
    "lon", "loop.detect", "multi.acks", "name", "path.hash.mode", "peripherals.mode",
    "powersaving", "powersaving.poll.ms", "public.key", "repeat", "repeat.trace",
    "retry.preset", "role", "rxdelay", "txdelay",

    // Advertisements, discovery, routing, and retries.
    "advert.interval", "altpath", "direct.retry", "direct.retry.base", "direct.retry.count",
    "direct.retry.cr", "direct.retry.heard", "direct.retry.margin", "direct.retry.step",
    "direct.txdelay", "discovery.node.responses", "discovery.region.responses",
    "flood.advert.interval", "flood.channel.data", "flood.channel.data.hops", "flood.max",
    "flood.max.advert", "flood.max.unscoped", "flood.retry.advert", "flood.retry.bridge",
    "flood.retry.count", "flood.retry.group.path", "flood.retry.ignore", "flood.retry.path",
    "flood.retry.prefixes", "guest", "outpath",

    // Cached primary and secondary radio state.
    "agc", "agc.old", "agc.reset.interval", "cad", "extra.sf", "freq", "radio",
    "radio.apply", "radio.chip", "radio.fast", "radio.fast.batch", "radio.fast.buffer",
    "radio.fast.caps", "radio.fast.fs", "radio.fast.iq", "radio.fast.modem",
    "radio.fast.packet", "radio.fast.spi", "radio.fast.warm", "radio.fem.rxgain",
    "radio.fem.txgain", "radio.flood", "radio.mode", "radio.multisf", "radio.preamble",
    "radio.regulator", "radio.rxgain", "radio.rxps.rfrx_disabled", "radio.rxps.status",
    "radio.rxquiet.sleep", "radio.safe", "radio.timing", "radio.watchdog", "radio2",
    "radio2.advert", "radio2.cross", "radio2.flood", "radio2.health", "radio2.scan",
    "radio2.status", "radio2.timing", "rx.degradation", "rx.watchdog", "rxps.wd", "tempradio", "tempradio2",
    "tx", "tx.reply", "tx.status",

    // Schedule summaries and cached profile details.
    "radioat", "radioat2", "tempradioat", "tempradioat2",

    // Bridge and host settings.
    "bridge.baud", "bridge.channel", "bridge.delay", "bridge.enabled", "bridge.format",
    "bridge.ingress", "bridge.route", "bridge.running", "bridge.source", "bridge.type",
    "bridge.uart", "bridge.txpower", "espnow.enabled", "espnow.peer", "espnow.running", "host", "kiss",
    "kiss.transport", "rs232.autosleep", "rs232.enabled", "rs232.heartbeat", "rs232.idle",
    "rs232.running", "rs232.status", "udp.enabled", "udp.port", "usb.debug", "usb.logging",
    "usb.logging.always", "usb.mode",

    // Clock, battery, and telemetry preferences.
    "adc.multiplier", "battery.alert", "battery.alert.critical", "battery.alert.low",
    "battery.alert.region", "battery.empty", "battery.full", "battery.profile",
    "charge.voltage.options", "clock.sync", "clock.sync.drift", "clock.sync.internet",
    "clock.sync.mesh", "clock.sync.mesh.edge", "clock.sync.samples", "clock.sync.status",
    "gps.sync.interval", "mcu.regulator", "power.hours", "power.hours.offset",
    "pwrmgt.bootlock", "pwrmgt.bootmv", "pwrmgt.cutoff", "pwrmgt.support",
    "reboot.interval", "system.watchdog", "telemetry.access", "telemetry.tx.noise",
    "telemetry.tx.noise2", "telemetry.tx.temp", "telemetry.tx.types", "telemetry.tx.volt",
    "telemetry.tx.volt.i2c", "timezone", "timezone.offset",

    // Display, logging, notifications, and OTA settings.
    "alert", "alert.hashtag", "alert.interval", "alert.mqtt", "alert.region", "alert.wifi",
    "display.flip", "display.inbox", "display.mode", "display.night", "display.night.delay",
    "display.rotation", "display.timeout", "display.usb.mode", "display.usb.timeout",
    "logging.output", "mqtt.advert.verify", "mqtt.analyzer.eu", "mqtt.analyzer.us",
    "mqtt.breaker.interval", "mqtt.config.valid", "mqtt.enabled", "mqtt.iata",
    "mqtt.interval", "mqtt.neighbors", "mqtt.neighbors.interval", "mqtt.origin",
    "mqtt.packets", "mqtt.raw", "mqtt.running", "mqtt.rx", "mqtt.stopping", "mqtt.tx",
    "ota.speed", "snmp",

    // Exact parameterized reads.
    "radio2.health radio", "radio2.health radio2", "radioat all", "tempradioat all",
    "radioat2 all", "radioat2 1", "radioat2 2", "radioat2 3", "radioat2 4",
    "tempradioat2 all", "tempradioat2 1", "tempradioat2 2", "tempradioat2 3",
    "tempradioat2 4", "bridge.route.1", "bridge.route.2", "bridge.route.3",
    "bridge.route.4", "bridge.route.5", "bridge.route.6", "bridge.route.7",
    "bridge.route.8", "udp.peer.1", "udp.peer.2", "udp.peer.3", "udp.peer.4", "udp.peer.5",
    "udp.peer.6", "udp.peer.7", "udp.peer.8", "flood.retry.bucket.1",
    "flood.retry.bucket.2", "flood.retry.bucket.3", "flood.retry.bucket.4",
    "flood.retry.bucket.5", "flood.retry.bucket.6", "flood.max.unscoped.ack",
    "flood.max.unscoped.advert", "flood.max.unscoped.anon_req",
    "flood.max.unscoped.control", "flood.max.unscoped.data", "flood.max.unscoped.grp_data",
    "flood.max.unscoped.grp_txt", "flood.max.unscoped.multipart", "flood.max.unscoped.ota",
    "flood.max.unscoped.path", "flood.max.unscoped.raw", "flood.max.unscoped.raw_custom",
    "flood.max.unscoped.req", "flood.max.unscoped.response", "flood.max.unscoped.text",
    "flood.max.unscoped.trace", "flood.max.unscoped.txt_msg",
  };
  for (const char* key : keys) {
    if (strcmp(command + 4, key) == 0) return true;
  }
  return false;
#endif
}

bool MyMesh::deferAdminQuery(const mesh::Packet& packet, const char* command) {
  if (!silentAdminTextIngress(packet)) return false;
  while (*command == ' ') ++command;
  if (strlen(command) > 4 && command[2] == '|') command += 3;
  size_t length = strlen(command);
  while (length && strchr(" \t\r\n", command[length - 1])) --length;
  // Only defer known read-only queries. Other commands (including start ota)
  // can have useful effects even when their acknowledgement is disabled.
  if (!((length == 3 && memcmp(command, "ver", 3) == 0)
      || (length == 8 && memcmp(command, "get name", 8) == 0)
      || (length == 9 && memcmp(command, "get radio", 9) == 0))) return false;
  // Mesh marked the authenticated packet seen before calling onPeerDataRecv.
  // Leave an identical copy heard on Radio1 eligible for its normal processing.
  getTables()->clear(&packet);
  packet.calculatePacketHash(deferred_admin_hash);
  have_deferred_admin_request = true;
  return true;
}

bool MyMesh::deferLocalAnonRequest(const mesh::Packet& packet, const uint8_t* data, size_t len) {
  // Repeater logins contain a timestamp followed by an optional password.
  // Leave the replay floor and global seen table untouched when this copy
  // cannot be answered. The normal login handler owns the first usable copy.
  if (len < 4 || len >= MAX_PACKET_PAYLOAD || (len > 4 && data[4] != 0 && data[4] < ' ')
      || !isolatedRxOnlyIngress(packet)) return false;
  packet.calculatePacketHash(deferred_admin_hash);
  have_deferred_admin_request = true;
  return true;
}

mesh::DispatcherAction MyMesh::onRecvPacket(mesh::Packet* pkt) {
  // Skip repeat decryptions on a profile that cannot answer this request.
  // Always recheck its current policy in case the operator enabled replies.
  if (have_deferred_admin_request && pkt->payload_len <= MAX_PACKET_PAYLOAD
      && ((pkt->getPayloadType() == PAYLOAD_TYPE_ANON_REQ && isolatedRxOnlyIngress(*pkt))
          || (pkt->getPayloadType() == PAYLOAD_TYPE_TXT_MSG && silentAdminTextIngress(*pkt)))) {
    uint8_t hash[MAX_HASH_SIZE];
    pkt->calculatePacketHash(hash);
    if (memcmp(hash, deferred_admin_hash, sizeof(hash)) == 0) return ACTION_RELEASE;
  }
  bool scope_changed = false;
  bool fast_track_scope_change = false;
  recv_pkt_regionless_scope_set = false;
  recv_pkt_channel_scope_bypass = false;
  recv_pkt_channel_scope_rejected = false;
  recv_pkt_filter_match_mask = 0;
  pkt->flood_retry_policy = mesh::FLOOD_RETRY_POLICY_DEFAULT;
#if !defined(PORTABLE_MQTT_OBSERVER)
  FloodRuleSample sample;
  auto* previous_sample = recv_pkt_filter_sample;
  recv_pkt_filter_sample = &sample;
  if (pkt->isRouteFlood()) {
    auto* matched_region = region_map.findMatch(pkt, REGION_DENY_FLOOD);
    const bool incoming_region_allowed = matched_region != NULL;
    RegionEntry* incoming_region = pkt->hasTransportCodes() ? matched_region : NULL;

    bool requirement_table_active = false;
    bool channel_requires_scope = findFloodChannelScopeRequirementMatch(
        pkt, requirement_table_active);
    bool is_group_channel_packet =
        pkt->getPayloadType() == PAYLOAD_TYPE_GRP_TXT
        || pkt->getPayloadType() == PAYLOAD_TYPE_GRP_DATA;
    FloodFilterPolicy::ChannelScopeGate channel_scope_gate =
        FloodFilterPolicy::channelScopeGate(
            requirement_table_active, is_group_channel_packet,
            channel_requires_scope,
            pkt->getRouteType() == ROUTE_TYPE_TRANSPORT_FLOOD,
            incoming_region_allowed);
    recv_pkt_channel_scope_bypass =
        channel_scope_gate == FloodFilterPolicy::CHANNEL_SCOPE_BYPASS;
    recv_pkt_channel_scope_rejected =
        channel_scope_gate
        == FloodFilterPolicy::CHANNEL_SCOPE_REQUIRED_REJECTED;

    if (!recv_pkt_channel_scope_rejected) {
      sample.evaluated = true;
      recv_pkt_filter_match_mask = evaluateFloodPacketFilterMatches(
          pkt, incoming_region_allowed, incoming_region, 0, &sample.actions);
#if MESH_ENABLE_FLOOD_RULE_ENGINE
      if (hasFloodPacketFilterRetryRules()) {
        pkt->flood_retry_policy = floodPacketFilterAllowsRetry(
            recv_pkt_filter_match_mask, &sample.actions)
            ? mesh::FLOOD_RETRY_POLICY_ALLOW
            : mesh::FLOOD_RETRY_POLICY_DENY;
      }
#endif
      bool channel_regionless_scope_set = false;
      scope_changed =
          applyFloodChannelScope(pkt, fast_track_scope_change,
                                 channel_regionless_scope_set);
      bool filter_scope_set = false;
      bool filter_fast_track = false;
      if (applyFloodPacketFilterScope(pkt, recv_pkt_filter_match_mask,
                                      filter_scope_set, filter_fast_track,
                                      true, &sample.actions)) {
        scope_changed = true;
        fast_track_scope_change = filter_fast_track;
      }
      recv_pkt_regionless_scope_set =
          channel_regionless_scope_set || filter_scope_set;
    }
  }
#endif
  recv_pkt_region = pkt->isRouteFlood() ? region_map.findMatch(pkt, REGION_DENY_FLOOD) : NULL;
  mesh::DispatcherAction action = Mesh::onRecvPacket(pkt);
#if !defined(PORTABLE_MQTT_OBSERVER)
  recv_pkt_filter_sample = previous_sample;
  if (sample.evaluated) flood_rule_activity.record(getRTCClock()->getCurrentTime(), sample.actions);
#endif
  if (scope_changed && action != ACTION_RELEASE && action != ACTION_MANUAL_HOLD) {
    if (fast_track_scope_change) {
      // This repeater changed the scope, so forward it at the highest queue
      // priority with no txdelay and let the selected scope win downstream.
      action = ACTION_RETRANSMIT(0);
    } else {
      uint8_t priority = (action >> 24) - 1;
      action = ACTION_RETRANSMIT_DELAYED(
          priority, getSlowScopeRetransmitDelay(pkt));
    }
  }
  return action;
}

void MyMesh::onAnonDataRecv(mesh::Packet *packet, const uint8_t *secret, const mesh::Identity &sender,
                            uint8_t *data, size_t len) {
  if (packet == nullptr) return;
  if (packet->getPayloadType() == PAYLOAD_TYPE_ANON_REQ) { // received an initial request by a possible admin
                                                           // client (unknown at this stage)
    // A timestamp-only request is a valid empty-password login. The bounded
    // terminator below supplies data[4]; typed requests still need their path.
    if (data == nullptr || len < 4 || len >= MAX_PACKET_PAYLOAD) {
      MESH_DEBUG_PRINTLN("Rejected incomplete anonymous request");
      return;
    }
    uint32_t timestamp;
    memcpy(&timestamp, data, 4);

    data[len] = 0;  // ensure null terminator
    if (data[4] == ANON_REQ_TYPE_REGIONS
        && !(_prefs.discovery_responses & mesh::discovery::REGION_RESPONSES)) return;
    const bool login_request = data[4] == 0 || data[4] >= ' ';
    uint8_t reply_len;

    reply_path_len = 0xFF;
    if (data[4] == 0 || data[4] >= ' ') {   // is password, ie. a login request
      reply_len = handleLoginReq(sender, secret, timestamp, &data[4], packet->isRouteFlood());
#if MESH_ENABLE_RADIO_PRESETS
      // A fresh full-admin login (LoRa or ESP-NOW bridge) proves the operator
      // can still reach this node: keep a remotely loaded preset.
      if (reply_len > 4 && reply_data[4] == RESP_SERVER_LOGIN_OK && login_full_admin)
        _cli.radioPresets().onAdminLogin();
#endif
    } else if (data[4] == ANON_REQ_TYPE_REGIONS && packet->isRouteDirect()) {
      reply_len = handleAnonRegionsReq(sender, timestamp, &data[5], len - 5);
    } else if (data[4] == ANON_REQ_TYPE_OWNER && packet->isRouteDirect()) {
      reply_len = handleAnonOwnerReq(sender, timestamp, &data[5], len - 5);
    } else if (data[4] == ANON_REQ_TYPE_BASIC && packet->isRouteDirect()) {
      reply_len = handleAnonClockReq(sender, timestamp, &data[5], len - 5);
    } else {
      reply_len = 0;  // unknown/invalid request type
    }

    if (reply_len == 0) return;   // invalid request

    // a DIRECT login can reply via the stored out_path, as onPeerDataRecv() does for REQ
    ClientInfo* client = acl.getClient(sender.pub_key, PUB_KEY_SIZE);
    const bool have_out_path = client != NULL && mesh::Packet::isValidPathLen(client->out_path_len);

    auto route = mesh::chooseReplyRoute(packet->isRouteFlood(), reply_path_len != 0xFF, have_out_path);

    if (route == mesh::REPLY_ROUTE_PATH_RETURN) {
      // let this sender know path TO here, so they can use sendDirect(), and ALSO encode the response
      mesh::Packet* path = createPathReturn(sender, secret, packet->path, packet->path_len,
                                            PAYLOAD_TYPE_RESPONSE, reply_data, reply_len);
      if (path) {
        const bool login_path_sent = sendFloodReply(
            path, SERVER_RESPONSE_DELAY, packet->getPathHashSize());
        if (client != NULL && login_path_sent) {
          mesh::beginObservedClientPath(
              *client, OUT_PATH_UNKNOWN,
              futureMillis(LOGIN_PATH_OBSERVATION_TIMEOUT_MS));
        }
        if (login_request && login_path_sent)
          sendDefaultPasswordWarning(client, timestamp, packet->getPathHashSize());
      }
      return;
    }

    mesh::Packet* reply = createDatagram(PAYLOAD_TYPE_RESPONSE, sender, secret, reply_data, reply_len);
    if (reply == NULL) return;

    bool reply_queued;
    if (route == mesh::REPLY_ROUTE_DIRECT_SUPPLIED) {
      reply_queued = sendDirect(reply, reply_path, reply_path_len, SERVER_RESPONSE_DELAY);
    } else if (route == mesh::REPLY_ROUTE_DIRECT_OUT_PATH) {
      reply_queued = sendDirect(reply, client->out_path, client->out_path_len, SERVER_RESPONSE_DELAY);
    } else {
      reply_queued = sendFloodReply(reply, SERVER_RESPONSE_DELAY, packet->getPathHashSize());
    }
    if (login_request && reply_queued)
      sendDefaultPasswordWarning(client, timestamp, packet->getPathHashSize());
  }
}

int MyMesh::searchPeersByHash(const uint8_t *hash) {
  int n = 0;
#if MESH_ENABLE_DIRECT_OTA_ADMIN
  direct_ota_admin.tick(millis());
  if (direct_ota_admin.matchesHash(hash))
    matching_peer_indexes[n++] = mesh::DirectOtaAdminClient::PEER_INDEX;
#endif
#if defined(WITH_MQTT_NEIGHBORS)
  // While a neighbor-scope discovery is active, overlay the heard neighbours
  // that are NOT already ACL clients so their RESPONSE packets can be decoded.
  // Overlay indices are offset by NEIGHBOR_DISCOVER_PEER_BASE to keep them
  // distinct from real ACL indices.
  if (neighbor_discover_active) {
    for (int i = 0; i < neighbor_discover_count && n < MAX_CLIENTS; i++) {
      auto& entry = neighbor_discover[i];
      if (acl.getClient(entry.id.pub_key, PUB_KEY_SIZE) != nullptr) continue;
      // Every counted snapshot key was admitted with a positive heard time.
      if (entry.id.isHashMatch(hash)) {
        matching_peer_indexes[n++] = NEIGHBOR_DISCOVER_PEER_BASE + i;
      }
    }
  }
#endif
  for (int i = 0; i < acl.getNumClients() && n < MAX_CLIENTS; i++) {
    const auto* client = acl.getClientByIdx(i);
#if MESH_ENABLE_DIRECT_OTA_ADMIN
    if (direct_ota_admin.matchesTarget(client->id)) continue;
#endif
    if (!guest_login.enabled()
        && (client->permissions & PERM_ACL_ROLE_MASK) == PERM_ACL_GUEST) continue;
    if (client->id.isHashMatch(hash)) {
      matching_peer_indexes[n++] = i; // store the INDEXES of matching contacts (for subsequent 'peer' methods)
    }
  }
  return n;
}

void MyMesh::getPeerSharedSecret(uint8_t *dest_secret, int peer_idx) {
  int i = matching_peer_indexes[peer_idx];
#if MESH_ENABLE_DIRECT_OTA_ADMIN
  if (i == mesh::DirectOtaAdminClient::PEER_INDEX) {
    direct_ota_admin.sharedSecret(dest_secret);
    return;
  }
#endif
#if defined(WITH_MQTT_NEIGHBORS)
  // Overlay entries have no precomputed shared secret; derive it on the fly.
  if (neighbor_discover_active && i >= NEIGHBOR_DISCOVER_PEER_BASE) {
    int oi = i - NEIGHBOR_DISCOVER_PEER_BASE;
    if (oi >= 0 && oi < neighbor_discover_count) {
      self_id.calcSharedSecret(dest_secret, neighbor_discover[oi].id);
      return;
    }
  }
#endif
  if (i >= 0 && i < acl.getNumClients()) {
    // lookup pre-calculated shared_secret
    memcpy(dest_secret, acl.getClientByIdx(i)->shared_secret, PUB_KEY_SIZE);
  } else {
    MESH_DEBUG_PRINTLN("getPeerSharedSecret: Invalid peer idx: %d", i);
  }
}

static bool isShare(const mesh::Packet *packet) {
  if (packet->hasTransportCodes()) {
    return packet->transport_codes[0] == 0 && packet->transport_codes[1] == 0;  // codes { 0, 0 } means 'send to nowhere'
  }
  return false;
}

void MyMesh::onAdvertRecv(mesh::Packet *packet, const mesh::Identity &id, uint32_t timestamp,
                          const uint8_t *app_data, size_t app_data_len) {
#if defined(USE_LR2021) && defined(MESHNOLOGY_W12) && defined(MESH_ENABLE_LR2021_AUTO_XTRIM) && MESH_ENABLE_LR2021_AUTO_XTRIM
  mesh::lr2021::observeLR2021AutoTrimAdvert(id.pub_key, timestamp,
      getRTCClock()->getCurrentTime(), packet->lr2021_frequency,
      !packet->radio_local && !packet->forwarded && packet->getPathHashCount() == 0);
#endif
#if defined(MESHCORE_HAS_COLOR_DISPLAY)
  mesh::ui::observeDisplayNightAdvert(packet, id, self_id, app_data,
                                     app_data_len, millis());
#endif
  mesh::Mesh::onAdvertRecv(packet, id, timestamp, app_data, app_data_len); // chain to super impl

  // Mesh calls this hook only after verifying the advert's Ed25519 signature.
  // Edge mode observes it here rather than in allowPacketForward(), because
  // forwarding can be disabled on a receive-only edge node.
#if !defined(PORTABLE_MQTT_OBSERVER) && MESH_ENABLE_CLOCK_SYNC
  if (clock_sync_mesh_edge_enabled && isClockSyncCollectionActive()) {
    uint8_t source_id[4];
    mesh::Utils::sha256(source_id, sizeof(source_id), id.pub_key, PUB_KEY_SIZE);
    recordClockSyncSample(mesh::CLOCK_SYNC_SAMPLE_SOURCE_SIGNED_ADVERT,
                          source_id, timestamp, packet);
  }
#endif

  // if this a zero hop advert (and not via 'Share'), add it to neighbours
  if (packet->getPathHashCount() == 0 && !isShare(packet)) {
    AdvertDataParser parser(app_data, app_data_len);
    if (parser.isValid() && parser.getType() == ADV_TYPE_REPEATER) { // just keep neigbouring Repeaters
      putNeighbour(id, timestamp, packet->getSNR(), packet->getRSSI());
    }
  }
}

void MyMesh::onGroupPacketRecv(mesh::Packet* packet) {
#if MESH_ENABLE_FLEET_CONTROL
  if (_cli.fleetChannel()) {
    TransportKey scope;
    const bool known = mesh::captureFleetReplyScope(region_map, recv_pkt_region, packet, scope);
    _cli.fleetChannel()->receive(packet, *this, known ? &scope : nullptr);
  }
#endif
#if !defined(PORTABLE_MQTT_OBSERVER) && MESH_ENABLE_CLOCK_SYNC
  // The base Mesh calls this for every unseen, structurally valid group packet
  // before the forwarding decision. Public-channel decryption below also
  // verifies its MAC, so unrelated or forged channel packets are ignored.
  if (clock_sync_mesh_edge_enabled && packet != NULL
      && packet->getPayloadType() == PAYLOAD_TYPE_GRP_TXT) {
    recordPublicChannelClockSample(packet);
  }
#else
  (void)packet;
#endif
}

void MyMesh::onPeerDataRecv(mesh::Packet *packet, uint8_t type, int sender_idx, const uint8_t *secret,
                            uint8_t *data, size_t len) {
  int i = matching_peer_indexes[sender_idx];
#if MESH_ENABLE_DIRECT_OTA_ADMIN
  if (i == mesh::DirectOtaAdminClient::PEER_INDEX) {
    direct_ota_admin.onData(*this, packet, type, data, len, millis());
    return;
  }
#endif
#if defined(WITH_MQTT_NEIGHBORS)
  // Overlay response: a heard neighbour (not an ACL client) answering our
  // anon-regions scope query. Consume it and stop -- it is not a client packet.
  if (neighbor_discover_active && i >= NEIGHBOR_DISCOVER_PEER_BASE) {
    int oi = i - NEIGHBOR_DISCOVER_PEER_BASE;
    if (type == PAYLOAD_TYPE_RESPONSE && oi >= 0 && oi < neighbor_discover_count) {
      handleNeighborDiscoverResponse(
          oi, data, len, packet->getSNR(), packet->getRSSI());
    }
    return;
  }
#endif
  if (i < 0 || i >= acl.getNumClients()) { // get from our known_clients table (sender SHOULD already be known in this context)
    MESH_DEBUG_PRINTLN("onPeerDataRecv: invalid peer idx: %d", i);
    return;
  }
  ClientInfo* client = acl.getClientByIdx(i);
  if (!guest_login.enabled()
      && (client->permissions & PERM_ACL_ROLE_MASK) == PERM_ACL_GUEST) return;
#if defined(WITH_MQTT_NEIGHBORS)
  // A neighbour that IS an ACL client resolves to a normal index above, so a
  // scope-query response from it lands here -- match it against the overlay.
  if (neighbor_discover_active && type == PAYLOAD_TYPE_RESPONSE) {
    for (int oi = 0; oi < neighbor_discover_count; oi++) {
      if (client->id.matches(neighbor_discover[oi].id)
          && handleNeighborDiscoverResponse(
                 oi, data, len, packet->getSNR(), packet->getRSSI())) {
        return;
      }
    }
  }
#endif

  if (type == PAYLOAD_TYPE_REQ) { // request (from a Known admin client!)
    if (len < 5) return; // timestamp plus request type must be present
    uint32_t timestamp;
    memcpy(&timestamp, data, 4);

    if (timestamp > client->last_timestamp) { // prevent replay attacks
      const size_t reply_capacity =
          mesh::clientACLReplyCapacity(packet->isRouteFlood(), packet->path_len);
      int reply_len = handleRequest(client, timestamp, &data[4], len - 4, reply_capacity);
      if (reply_len == 0) return; // invalid command

      bool reply_queued = false;
      if (packet->isRouteFlood()) {
        // let this sender know path TO here, so they can use sendDirect(), and ALSO encode the response
        mesh::Packet *path = createPathReturn(client->id, secret, packet->path, packet->path_len,
                                              PAYLOAD_TYPE_RESPONSE, reply_data, reply_len);
        if (path) reply_queued = sendFloodReply(path, SERVER_RESPONSE_DELAY, packet->getPathHashSize());
      } else {
        mesh::Packet *reply =
            createDatagram(PAYLOAD_TYPE_RESPONSE, client->id, secret, reply_data, reply_len);
        reply_queued = sendClientReply(client, reply, SERVER_RESPONSE_DELAY, packet->getPathHashSize());
      }
      if (reply_queued) {
        client->last_timestamp = timestamp;
        client->last_activity = getRTCClock()->getCurrentTime();
      }
    } else {
      MESH_DEBUG_PRINTLN("onPeerDataRecv: possible replay attack detected");
    }
  } else if (type == PAYLOAD_TYPE_TXT_MSG && len > 5
      && (client->isAdmin() || client->isRegionMgr() || client->isFilterMgr()
          || isTelemetryCliReader(*client))) { // a CLI command
    uint32_t sender_timestamp;
    memcpy(&sender_timestamp, data, 4); // timestamp (by sender's RTC clock - which could be wrong)
    uint8_t flags = (data[4] >> 2);        // message attempt number, and other flags

    if (!(flags == TXT_TYPE_PLAIN || flags == TXT_TYPE_CLI_DATA || flags == TXT_TYPE_CLI_COMMAND)) {
      MESH_DEBUG_PRINTLN("onPeerDataRecv: unsupported text type received: flags=%02x", (uint32_t)flags);
    } else {
      // len can be > original length, but 'text' will be padded with zeroes
      data[len] = 0; // need to make a C string again, with null terminator

      char *command = (char *)&data[5];
      // Check the current role before acknowledging or replaying a cached CLI reply.
      if (isTelemetryCliReader(*client) && !mesh::cli::isReadOnlyTelemetryQuery(command)) return;
      size_t command_len = strlen(command);
      mesh::ReplayResetRequest replay_request;
      const bool replay_command = mesh::parseReplayResetCommand(command, replay_request)
          != mesh::ReplayResetKind::NotReplay;
      const bool replay_prepare = replay_request.kind == mesh::ReplayResetKind::ExactKey;
      uint32_t request_id = sender_timestamp;
      mesh::RemoteCliRequest::parse(data, len, 5, request_id);
      uint32_t command_fingerprint =
          mesh::RemoteCliReplyCache::fingerprint(command, command_len);
      const char* cached_response = NULL;
      bool cached_authoritative_reply = false;
      bool cached_fast_cli_read = false;
      // A cached challenge response can outlive its disclosure window or name
      // a token from an earlier attempt. Re-evaluate preparation against the
      // live nonce policy instead; confirmation results remain cacheable.
      const bool cached_retry = !replay_prepare && remote_cli_reply_cache.lookup(
          client->id.pub_key, request_id, command_fingerprint,
          &cached_response, &cached_authoritative_reply, &cached_fast_cli_read);

      // An old exact match may only replay its stored response. Any stale
      // mismatch remains blocked by the normal timestamp replay guard.
      if (sender_timestamp < client->last_timestamp && !cached_retry) {
        MESH_DEBUG_PRINTLN("onPeerDataRecv: possible replay attack detected");
      } else {
        const bool repeated_timestamp = sender_timestamp == client->last_timestamp;
        if (flags != TXT_TYPE_PLAIN && client->isAdmin() && deferAdminQuery(*packet, command)) return;
        // Recovery uses a one-time challenge, not its packet's future clock.
        // Never let a consumed/malformed/cached recovery packet re-poison the
        // sender's floor after their own entry was clamped. Normal admission
        // and current-role authentication still apply above and in the handler.
        if (!replay_command && sender_timestamp > client->last_timestamp) {
          client->last_timestamp = sender_timestamp;
        }
        client->last_activity = getRTCClock()->getCurrentTime();

        if (flags == TXT_TYPE_PLAIN) { // for legacy CLI, send Acks
          uint32_t ack_hash; // calc truncated hash of the message timestamp + text + sender pub_key, to prove
                             // to sender that we got it
          mesh::Utils::sha256((uint8_t *)&ack_hash, 4, data, 5 + command_len,
                              client->id.pub_key, PUB_KEY_SIZE);

          mesh::Packet *ack = createAck(ack_hash);
          sendClientReply(client, ack, TXT_ACK_DELAY, packet->getPathHashSize());
        }

        TransportKey reply_scope;
        const bool reply_scoped =
            recv_pkt_region != NULL && !recv_pkt_region->isWildcard()
            && region_map.getTransportKeysFor(*recv_pkt_region, &reply_scope, 1) > 0;

        if (cached_retry) {
          if (cached_authoritative_reply) {
            // The original acknowledgement is the only packet allowed to
            // release its radio-mutation barrier. Replaying this success would
            // create another untracked copy, including after a TX failure
            // cancelled the handoff.
            MESH_DEBUG_PRINTLN(
                "onPeerDataRecv: TempRadio acknowledgement is already authoritative");
          } else {
            MESH_DEBUG_PRINTLN("onPeerDataRecv: replaying cached remote CLI reply");
            sendRemoteCliReply(client, secret, packet->getPathHashSize(),
                               sender_timestamp, cached_response,
                               reply_scoped ? &reply_scope : NULL, NULL,
                               cached_fast_cli_read && isFastZeroHopCliQuery(*packet, *client, flags));
          }
        } else if (deferred_cli_command.matches(client->id.pub_key, request_id, command,
                                                command_len)) {
          // The original request is already queued. Let it produce the one
          // authoritative result instead of turning an in-flight retry into a
          // spurious busy error.
          MESH_DEBUG_PRINTLN("onPeerDataRecv: remote CLI request is already pending");
        } else if (repeated_timestamp) {
          MESH_DEBUG_PRINTLN("onPeerDataRecv: duplicate remote CLI request has no cached reply");
        } else if (!deferred_cli_command.enqueue(client->id.pub_key, sender_timestamp,
                                                 packet->getPathHashSize(), secret,
                                                 command, command_len,
                                                 request_id, packet->radio_profile,
                                                 packet->radio_generation)) {
          const char* error = deferred_cli_command.pending
              ? MESH_CLI_REPLY_TEXT("Err - another remote command is still running", "Err - remote command busy")
              : MESH_CLI_REPLY_TEXT("Err - remote command is too long", "Err - remote command too long");
          remote_cli_reply_cache.remember(client->id.pub_key, request_id,
                                          command_fingerprint, error);
          sendRemoteCliReply(client, secret, packet->getPathHashSize(),
                             sender_timestamp, error,
                             reply_scoped ? &reply_scope : NULL);
        } else {
          deferred_cli_command.fast_zero_hop_reply =
              isFastZeroHopCliQuery(*packet, *client, flags);
          deferred_cli_reply_scoped = reply_scoped;
          if (reply_scoped) {
            deferred_cli_reply_scope = reply_scope;
          } else {
            memset(deferred_cli_reply_scope.key, 0, sizeof(deferred_cli_reply_scope.key));
          }
        }
      }
    }
  }
}

bool MyMesh::sendRemoteCliReply(ClientInfo* client, const uint8_t* secret,
                                uint8_t path_hash_size, uint32_t sender_timestamp,
                                const char* reply, const TransportKey* fallback_scope,
                                mesh::Packet** queued_packet, bool fast_zero_hop_reply) {
  if (queued_packet != NULL) *queued_packet = NULL;
  if (client == NULL || secret == NULL || reply == NULL) return false;
  if (reply[0] == 0) reply = "OK";

  size_t text_len = strlen(reply);
  const size_t max_text_len =
      MAX_PACKET_PAYLOAD - CIPHER_MAC_SIZE - (CIPHER_BLOCK_SIZE - 1) - 5;
  if (text_len > max_text_len) text_len = max_text_len;

  uint32_t timestamp = getRTCClock()->getCurrentTimeUnique();
  if (timestamp == sender_timestamp) {
    // The app needs a different timestamp from its command. Reserve this
    // value too, or the next identical CLI reply can have the same wire hash.
    timestamp = getRTCClock()->getCurrentTimeUnique();
  }
  memcpy(reply_data, &timestamp, sizeof(timestamp));
  reply_data[4] = (TXT_TYPE_CLI_DATA << 2);
  if (reply != (const char*)&reply_data[5]) {
    memmove(&reply_data[5], reply, text_len);
  }

  mesh::Packet* packet = createDatagram(PAYLOAD_TYPE_TXT_MSG, client->id, secret,
                                        reply_data, 5 + text_len);
  if (packet) packet->radio_reply = client->isAdmin();  // includes delayed admin GPIO completion
  // A state-changing reply tracks its first copy on each selected profile.
  // Suppress alternate paths and retries, which could outlive the handoff.
  // Prepare before admission so Dispatcher can register its second copy;
  // the caller arms the barrier only after admission succeeds.
  const bool allow_redundant_copies = queued_packet == NULL;
  if (!allow_redundant_copies) {
    if (_cli.morseReply().pending()) _cli.morseReply().prepareReply(packet);
    else temp_radio_reply_barrier.prepare(packet);
  }
  // The reply can use a different route from the incoming request. A shared
  // delay also applies to any alternate path that can carry this reply.
  const bool fast_reply = fast_zero_hop_reply && allow_redundant_copies && client->isAdmin()
      && (client->out_path_len & 63) == 0 && mesh::Packet::isValidPathLen(client->out_path_len)
      && ((client->alt_path_len & 63) == 0 || !mesh::Packet::isValidPathLen(client->alt_path_len));
  const unsigned long delay = fast_reply ? ZERO_HOP_CLI_REPLY_DELAY_MILLIS : CLI_REPLY_DELAY_MILLIS;
  const bool queued = sendClientReplyWithFallbackScope(
      client, packet, delay, path_hash_size, fallback_scope,
      allow_redundant_copies);
  if (!queued && !allow_redundant_copies) temp_radio_reply_barrier.clear();
  if (queued && queued_packet != NULL) *queued_packet = packet;
  return queued;
}

#if defined(ESP32_PLATFORM) || defined(USER_GPIO_CONTROL)
void MyMesh::onUserGpioTimerCompleted(uint8_t pin, uint8_t state,
                                      uint32_t request_id) {
  int client_index;
  uint8_t path_hash_size;
  uint8_t client_tag[UserGpioReplyTracker::CLIENT_TAG_SIZE];
  if (!_gpio_reply_tracker.takeRoute(pin, request_id, client_index,
                                     path_hash_size, client_tag)) {
    MESH_DEBUG_PRINTLN("GPIO %u timer complete: %s", pin,
                       UserGpio::stateName((UserGpio::State)state));
    return;
  }
  ClientInfo* client = NULL;
  if (client_index >= 0 && client_index < acl.getNumClients()) {
    ClientInfo* indexed = acl.getClientByIdx(client_index);
    if (UserGpioReplyTracker::matchesClient(indexed->id.pub_key, client_tag)) {
      client = indexed;
    }
  }
  if (client == NULL) {
    for (int i = 0; i < acl.getNumClients(); i++) {
      ClientInfo* candidate = acl.getClientByIdx(i);
      if (UserGpioReplyTracker::matchesClient(candidate->id.pub_key, client_tag)) {
        client = candidate;
        break;
      }
    }
  }
  if (client == NULL || !client->isAdmin()) return;

  char reply[64];
  snprintf(reply, sizeof(reply), "> GPIO %u timer complete: %s", pin,
           UserGpio::stateName((UserGpio::State)state));
  sendRemoteCliReply(client, client->shared_secret, path_hash_size, request_id,
                     reply, NULL);
}
#endif

void MyMesh::clearDeferredCliCommand() {
  deferred_cli_command.clear();
  deferred_cli_reply_scoped = false;
  memset(deferred_cli_reply_scope.key, 0, sizeof(deferred_cli_reply_scope.key));
#if MESH_ENABLE_HOST_CLI
  host_cli_waiting = false;
  host_cli_claimed = false;
  host_cli_claim_emit = false;
  host_cli_deadline = 0;
  host_cli_claim_emit_at = 0;
  host_cli_nonce = 0;
  host_cli_claim_challenge = 0;
#endif
}

#if MESH_ENABLE_HOST_CLI
bool MyMesh::completeHostCliRequest(const char* service_reply) {
  if (!deferred_cli_command.pending || !host_cli_waiting
      || service_reply == NULL) {
    return false;
  }

  const int client_index = deferred_cli_command.findClientIndex(acl);
  if (client_index < 0 || !acl.getClientByIdx(client_index)->isAdmin()) {
    MESH_DEBUG_PRINTLN("completeHostCliRequest: requester removed or no longer admin");
    clearDeferredCliCommand();
    return false;
  }

  ClientInfo* client = acl.getClientByIdx(client_index);
  char* reply = (char*)&reply_data[5];
  mesh::HostCliBridge::formatRemoteReply(
      reply, mesh::HostCliBridge::REMOTE_REPLY_MAX + 1U,
      deferred_cli_command.command, service_reply);

  ReceiveProfileScope radio_scope(*this, deferred_cli_command.radio_profile,
                                  deferred_cli_command.radio_generation);

  const uint32_t command_fingerprint =
      deferred_cli_command.command_fingerprint;
  remote_cli_reply_cache.remember(client->id.pub_key,
                                  deferred_cli_command.request_id,
                                  command_fingerprint, reply);
  sendRemoteCliReply(client, deferred_cli_command.secret,
                     deferred_cli_command.path_hash_size,
                     deferred_cli_command.sender_timestamp, reply,
                     deferred_cli_reply_scoped ? &deferred_cli_reply_scope : NULL);
  clearDeferredCliCommand();
  return true;
}
bool MyMesh::handleHostCliSerialReply(const char* command, char* reply) {
  mesh::HostCliBridge::ReplyView parsed;
  const mesh::HostCliBridge::ParseResult result =
      mesh::HostCliBridge::parseReply(command, parsed);
  if (result == mesh::HostCliBridge::NOT_HOST_COMMAND) return false;
  if (reply == NULL) return true;

  if (result != mesh::HostCliBridge::VALID_HOST_COMMAND) {
    strcpy(reply, "Err - invalid host.reply format");
  } else if (!deferred_cli_command.pending || !host_cli_waiting) {
    strcpy(reply, "Err - no host request is pending");
  } else if (parsed.request_id != deferred_cli_command.request_id
             || parsed.request_nonce != host_cli_nonce) {
    strcpy(reply, "Err - host request token mismatch");
  } else if (millisHasNowPassed(host_cli_deadline)) {
    completeHostCliRequest("Err - host service timeout");
    strcpy(reply, "Err - host request expired");
  } else {
    uint64_t claim_challenge = 0;
    const bool is_claim = mesh::HostCliBridge::parseServiceClaim(
        parsed.text, parsed.text_len, claim_challenge);
    if (is_claim && (host_cli_claimed || host_cli_claim_emit)) {
      strcpy(reply, "Err - host request already claimed");
    } else if (is_claim) {
      host_cli_claim_challenge = claim_challenge;
      host_cli_claim_emit = true;
      host_cli_claim_emit_at = futureMillis(
          mesh::HostCliBridge::SERVICE_CLAIM_EMIT_DELAY_MILLIS);
      host_cli_deadline = futureMillis(
          mesh::HostCliBridge::SERVICE_REPLY_TIMEOUT_MILLIS);
      strcpy(reply, "OK - host claim accepted");
    } else if (!host_cli_claimed) {
      strcpy(reply, "Err - host request not claimed");
    } else if (!completeHostCliRequest(parsed.text)) {
      strcpy(reply, "Err - host requester is unavailable");
    } else {
      strcpy(reply, "OK - host reply accepted");
    }
  }
  return true;
}
#endif

void __attribute__((noinline)) MyMesh::processDeferredCliCommand() {
  if (!deferred_cli_command.pending) return;
  ReceiveProfileScope radio_scope(*this, deferred_cli_command.radio_profile,
                                  deferred_cli_command.radio_generation);

  const int client_index = deferred_cli_command.findClientIndex(acl);
  if (client_index < 0) {
    MESH_DEBUG_PRINTLN("processDeferredCliCommand: requester no longer exists");
    clearDeferredCliCommand();
    return;
  }
  ClientInfo* client = acl.getClientByIdx(client_index);
  const bool telemetry_query = isTelemetryCliReader(*client)
      && mesh::cli::isReadOnlyTelemetryQuery(deferred_cli_command.command);
  if (!(client->isAdmin() || client->isRegionMgr() || client->isFilterMgr() || telemetry_query)) {
    clearDeferredCliCommand();
    return;
  }

#if MESH_ENABLE_HOST_CLI
  if (host_cli_waiting) {
    if (!client->isAdmin()) {
      clearDeferredCliCommand();
      return;
    }
    if (millisHasNowPassed(host_cli_deadline)) {
      completeHostCliRequest("Err - host service timeout");
      return;
    }
    if (host_cli_claim_emit
        && millisHasNowPassed(host_cli_claim_emit_at)) {
      char record[mesh::HostCliBridge::CLAIMED_USB_RECORD_MAX + 1U];
      memcpy(record, "DEBUG ", 6);
      char* signed_content = record + 6;
      if (!mesh::HostCliBridge::formatUsbClaim(
              signed_content,
              mesh::HostCliBridge::CLAIMED_SIGNED_CONTENT_MAX + 1U,
              deferred_cli_command.request_id, host_cli_nonce,
              host_cli_claim_challenge)) {
        completeHostCliRequest("Err - could not confirm host service");
        return;
      }
      const size_t signed_content_len = strlen(signed_content);
      uint8_t signature[SIGNATURE_SIZE];
      self_id.sign(signature, (const uint8_t*)signed_content,
                   signed_content_len);
      record[6U + signed_content_len] = ' ';
      mesh::Utils::toHex(record + 6U + signed_content_len + 1U,
                         signature, sizeof(signature));
      mesh::usbConsolePort().printf("%s\r\n", record);
      host_cli_claim_emit = false;
      host_cli_claim_emit_at = 0;
      host_cli_claimed = true;
    }
    return;
  }
#endif

  char* reply = (char*)&reply_data[5];
  reply[0] = 0;

  if (temp_radio_reply_barrier.waiting() || _cli.radioProfiles().hasReplyMutation()) {
    // A second command must not replace the callback ownership of an
    // unconfirmed mutation. Local/USB recovery remains available.
    strcpy(reply, MESH_CLI_REPLY_TEXT("Err - radio acknowledgement/storage commit pending; retry later", "Err - radio ack/storage commit pending; retry later"));
    remote_cli_reply_cache.remember(client->id.pub_key, deferred_cli_command.request_id,
        deferred_cli_command.command_fingerprint, reply);
    sendRemoteCliReply(client, deferred_cli_command.secret, deferred_cli_command.path_hash_size,
        deferred_cli_command.sender_timestamp, reply,
        deferred_cli_reply_scoped ? &deferred_cli_reply_scope : NULL);
    clearDeferredCliCommand();
    return;
  }
  const uint32_t primary_mutation_before = primary_radio_mutation_generation;
  const uint32_t secondary_mutation_before = _cli.radioProfiles().replyMutationGeneration();
  const uint32_t morse_mutation_before = _cli.morseReply().generation();
  // setperm may compact the ACL, including removal of this sender. Keep the
  // authenticated pre-command destination/path as a fallback if it is removed.
  // Command permission checks still use the live ACL entry below.
  ClientInfo reply_client = *client;
  bool fast_cli_read = false;

#if MESH_ENABLE_HOST_CLI
  mesh::HostCliBridge::RequestView host_request;
  const mesh::HostCliBridge::ParseResult host_result =
      mesh::HostCliBridge::parseRequest(deferred_cli_command.command,
                                        host_request);
  if (host_result != mesh::HostCliBridge::NOT_HOST_COMMAND) {
    if (!client->isAdmin()) {
      mesh::HostCliBridge::formatRemoteReply(
          reply, mesh::HostCliBridge::REMOTE_REPLY_MAX + 1U,
          deferred_cli_command.command, "Err - not permitted");
    } else if (host_result != mesh::HostCliBridge::VALID_HOST_COMMAND) {
      mesh::HostCliBridge::formatRemoteReply(
          reply, mesh::HostCliBridge::REMOTE_REPLY_MAX + 1U,
          deferred_cli_command.command,
          "Err - use: host <text up to 155 bytes>");
    } else {
      uint64_t request_nonce = 0;
      getRNG()->random((uint8_t*)&request_nonce, sizeof(request_nonce));
      if (request_nonce == 0) request_nonce = 1;

      char record[mesh::HostCliBridge::USB_RECORD_MAX + 1U];
      memcpy(record, "DEBUG ", 6);
      char* signed_content = record + 6;
      if (mesh::HostCliBridge::formatUsbRequest(
              signed_content,
              mesh::HostCliBridge::USB_SIGNED_CONTENT_MAX + 1U,
              deferred_cli_command.request_id, request_nonce,
              host_request.text, host_request.text_len)) {
        const size_t signed_content_len = strlen(signed_content);
        uint8_t signature[SIGNATURE_SIZE];
        self_id.sign(signature, (const uint8_t*)signed_content,
                     signed_content_len);
        record[6U + signed_content_len] = ' ';
        mesh::Utils::toHex(record + 6U + signed_content_len + 1U,
                           signature, sizeof(signature));
        mesh::usbConsolePort().printf("%s\r\n", record);
        host_cli_waiting = true;
        host_cli_claimed = false;
        host_cli_claim_emit = false;
        host_cli_claim_emit_at = 0;
        host_cli_nonce = request_nonce;
        host_cli_claim_challenge = 0;
        host_cli_deadline = futureMillis(
            mesh::HostCliBridge::SERVICE_CLAIM_TIMEOUT_MILLIS);
        return;
      }
      mesh::HostCliBridge::formatRemoteReply(
          reply, mesh::HostCliBridge::REMOTE_REPLY_MAX + 1U,
          deferred_cli_command.command,
          "Err - could not encode host request");
    }
  } else {
#endif
    // While loading regions, even a getter is consumed as import data.
    fast_cli_read = !region_load_active && client->isAdmin()
        && isFastCliRead(deferred_cli_command.command);
    _cli.radioProfiles().beginReplyCommand();
    _cli.morseReply().beginCommand(client->id.pub_key);
    handleCommand(deferred_cli_command.sender_timestamp, client,
                  deferred_cli_command.command, reply, client_index,
                  deferred_cli_command.path_hash_size);
    _cli.radioProfiles().endReplyCommand();
    _cli.morseReply().endCommand();
#if MESH_ENABLE_HOST_CLI
  }
#endif

  const uint32_t command_fingerprint =
      deferred_cli_command.command_fingerprint;
  // Detect the operation actually accepted by the parsed command, rather than
  // spelling/capitalization, optional `set`, whitespace, or request prefixes.
  const bool arms_primary_radio = primary_radio_mutation_generation != primary_mutation_before;
  const bool arms_secondary_radio = _cli.radioProfiles().replyMutationGeneration() != secondary_mutation_before;
  const bool arms_temp_radio = arms_primary_radio || arms_secondary_radio;
  const bool arms_morse = _cli.morseReply().generation() != morse_mutation_before;
  const char* parsed_command = deferred_cli_command.command;
  if (strlen(parsed_command) > 3 && parsed_command[2] == '|') parsed_command += 3;
  const bool private_key_backup = strncmp(parsed_command, "backup prv.key ", 15) == 0;
  // A private identity must never be retained in the retry cache. A retry
  // re-runs the admin/identity checks and creates a fresh encrypted reply.
  if (!private_key_backup) {
    remote_cli_reply_cache.remember(deferred_cli_command.client_pub_key,
                                    deferred_cli_command.request_id,
                                    command_fingerprint, reply, arms_temp_radio || arms_morse,
                                    fast_cli_read);
  }
  // Route changes made by this command must apply to its acknowledgement too.
  // Resolve the full authenticated key again: compaction may have moved it or
  // reused its old slot. Only a removed sender needs the pre-command fallback.
  const int reply_client_index = deferred_cli_command.findClientIndex(acl);
  ClientInfo* reply_destination = reply_client_index >= 0
      ? acl.getClientByIdx(reply_client_index) : &reply_client;
  mesh::Packet* queued_reply = NULL;
  const bool reply_queued = sendRemoteCliReply(
      reply_destination, deferred_cli_command.secret,
      deferred_cli_command.path_hash_size,
      deferred_cli_command.sender_timestamp, reply,
      deferred_cli_reply_scoped ? &deferred_cli_reply_scope : NULL,
      (arms_temp_radio || arms_morse) ? &queued_reply : NULL,
      deferred_cli_command.fast_zero_hop_reply && fast_cli_read);
  if (arms_morse) _cli.morseReply().armReply(queued_reply, reply_queued);
  if (arms_temp_radio) {
    radio_reply_secondary = arms_secondary_radio;
    if (reply_queued && queued_reply != NULL) {
      // A fixed delay can expire while either copy is parked behind queue
      // work. Wait for both to drain and at least one to physically transmit.
      temp_radio_reply_barrier.arm(queued_reply);
      radio_reply_deadline = millis() + 300000UL;
    } else {
      // A command which cannot queue its acknowledgement must never strand
      // the administrator on an unconfirmed tuple.
      finishRadioReply(false);
    }
  }
  if (private_key_backup) memset(reply, 0, MAX_PACKET_PAYLOAD - 5);
  clearDeferredCliCommand();
}

bool MyMesh::onPeerPathRecv(mesh::Packet *packet, int sender_idx, const uint8_t *secret, uint8_t *path,
                            uint8_t path_len, uint8_t extra_type, uint8_t *extra, uint8_t extra_len) {
  // TODO: prevent replay attacks
  int i = matching_peer_indexes[sender_idx];

  if (i >= 0 && i < acl.getNumClients()) { // get from our known_clients table (sender SHOULD already be known in this context)
    MESH_DEBUG_PRINTLN("PATH to client, path_len=%d", (uint32_t)path_len);
    auto client = acl.getClientByIdx(i);
    if (!guest_login.enabled()
        && (client->permissions & PERM_ACL_ROLE_MASK) == PERM_ACL_GUEST) return false;

    // A flood login's reciprocal PATH is direct and has no embedded payload
    // (decoded as the reserved 0x0F extra type). Retain that one independently
    // so the operator can inspect or explicitly select it.
    const bool captured_login_path = packet->isRouteDirect()
        && extra_type == 0x0F
        && mesh::captureObservedClientPath(
            *client, path, path_len, futureMillis(0));

    // PATH packets authenticate the sender and are de-duplicated in RAM, but
    // the protocol carries no timestamp or request nonce. Keep a learned route
    // useful for this boot without making an arbitrarily old replay durable.
    if (!captured_login_path) {
      const bool persistence_allowed = mesh::clientPathPersistenceAllowed(
          client->permissions != 0, false /* no durable replay proof */);
      const mesh::ClientPathUpdateResult path_update =
          mesh::applyReceivedClientPath(
              *client, path, path_len, persistence_allowed,
              OUT_PATH_FORCE_FLOOD);
      (void)path_update;
    }
    client->last_activity = getRTCClock()->getCurrentTime();
  } else {
    MESH_DEBUG_PRINTLN("onPeerPathRecv: invalid peer idx: %d", i);
  }

  // NOTE: no reciprocal path send!!
  return false;
}

#define CTL_TYPE_NODE_DISCOVER_REQ   0x80
#define CTL_TYPE_NODE_DISCOVER_RESP  0x90

void MyMesh::onControlDataRecv(mesh::Packet* packet) {
#if MESH_ENABLE_DIRECT_OTA_ADMIN
  direct_ota_admin.onDiscovery(packet, millis());
#endif
  uint8_t type = packet->payload[0] & 0xF0;    // just test upper 4 bits
  if (type == CTL_TYPE_NODE_DISCOVER_REQ && packet->payload_len >= 6
      && !batt_fwd_suspended
      && (_prefs.discovery_responses & mesh::discovery::NODE_RESPONSES)
      && !isHiddenNode()   // this node wishes to NOT be discoverable
      && discover_limiter.allow(rtc_clock.getCurrentTime())
  ) {
    int i = 1;
    uint8_t  filter = packet->payload[i++];
    uint32_t tag;
    memcpy(&tag, &packet->payload[i], 4); i += 4;
    uint32_t since;
    if (packet->payload_len >= i+4) {   // optional since field
      memcpy(&since, &packet->payload[i], 4); i += 4;
    } else {
      since = 0;
    }

    if ((filter & (1 << ADV_TYPE_REPEATER)) != 0 && _prefs.discovery_mod_timestamp >= since) {
      bool prefix_only = packet->payload[0] & 1;
      uint8_t data[6 + PUB_KEY_SIZE + 12];
      size_t length = 6 + (prefix_only ? 8 : PUB_KEY_SIZE);
      data[0] = CTL_TYPE_NODE_DISCOVER_RESP | ADV_TYPE_REPEATER;   // low 4-bits for node type
      data[1] = packet->_snr;   // let sender know the inbound SNR ( x 4)
      memcpy(&data[2], &tag, 4);     // include tag from request, for client to match to
      memcpy(&data[6], self_id.pub_key, length - 6);
      if (packet->payload[0] & 0x02) {  // optional radio2 profile, version 1
        data[length++] = 1;
        data[length++] = 0;
        const auto* profiles = _radio->profiles();
        // V1 describes a usable MeshCore profile, not a foreign radio2 owner.
        if (profiles && (profiles->secondary.mode == mesh::RadioProfileMode::Rx
                || profiles->secondary.mode == mesh::RadioProfileMode::RxTx)
            && profiles->secondary.params.protocol == mesh::RadioProfileProtocol::MeshCore) {
          const auto& secondary = profiles->secondary;
          data[length - 1] = 1 | (static_cast<uint8_t>(secondary.mode) << 1)
              | (profiles->secondary_temporary ? 0x08 : 0);
          const uint32_t frequency = static_cast<uint32_t>(secondary.params.freq * 1000.0f + 0.5f);
          const uint32_t bandwidth = static_cast<uint32_t>(secondary.params.bw * 1000.0f + 0.5f);
          for (unsigned shift = 0; shift < 32; shift += 8) data[length++] = frequency >> shift;
          for (unsigned shift = 0; shift < 32; shift += 8) data[length++] = bandwidth >> shift;
          data[length++] = secondary.params.sf;
          data[length++] = secondary.params.cr;
        }
      }
      auto resp = createControlData(data, length);
      if (resp) {
        resp->tx_radio = mesh::RADIO_TX_PRIMARY;
        sendZeroHop(resp, getRetransmitDelay(resp)*4);  // apply random delay (widened x4), as multiple nodes can respond to this
      }
    }
  } else if (type == CTL_TYPE_NODE_DISCOVER_RESP && packet->payload_len >= 6) {
    uint8_t node_type = packet->payload[0] & 0x0F;
    if (node_type != ADV_TYPE_REPEATER) {
      return;
    }
    if (packet->payload_len < 6 + PUB_KEY_SIZE) {
      MESH_DEBUG_PRINTLN("onControlDataRecv: DISCOVER_RESP pubkey too short: %d", (uint32_t)packet->payload_len);
      return;
    }

    if (pending_discover_tag == 0 || millisHasNowPassed(pending_discover_until)) {
      pending_discover_tag = 0;
      return;
    }
    uint32_t tag;
    memcpy(&tag, &packet->payload[2], 4);
    if (tag != pending_discover_tag) {
      return;
    }

    mesh::Identity id(&packet->payload[6]);
    if (id.matches(self_id)) {
      return;
    }
    putNeighbour(id, rtc_clock.getCurrentTime(), packet->getSNR(),
                 packet->getRSSI());
#if defined(WITH_MQTT_NEIGHBORS)
    // Its radio2 (MediaMesh) profile, when the reply carries one after the
    // full key; no trailer (older firmware) is unknown, not off.
    noteNeighbourRadio2(id, Radio2DiscoverTrailer::parse(
        &packet->payload[6 + PUB_KEY_SIZE], packet->payload_len - (6 + PUB_KEY_SIZE)));
#endif
  }
}

void MyMesh::sendNodeDiscoverReq() {
  uint8_t data[10];
  data[0] = CTL_TYPE_NODE_DISCOVER_REQ; // prefix_only=0
#if defined(WITH_MQTT_NEIGHBORS)
  // Bit 1: "add your radio2 profile" (docs/radio_profiles.md). Stock firmware
  // ignores it; the reply limit is unchanged. Published per neighbour as `radio2`.
  data[0] |= 0x02;
#endif
  data[1] = (1 << ADV_TYPE_REPEATER);
  getRNG()->random(&data[2], 4); // tag
  memcpy(&pending_discover_tag, &data[2], 4);
  pending_discover_until = futureMillis(60000);
  uint32_t since = 0;
  memcpy(&data[6], &since, 4);

  auto pkt = createControlData(data, sizeof(data));
  if (pkt) {
    sendZeroHop(pkt);
  }
}

MyMesh::MyMesh(mesh::MainBoard &board, mesh::Radio &radio, mesh::MillisecondClock &ms, mesh::RNG &rng,
               mesh::RTCClock &rtc, mesh::MeshTables &tables)
    : mesh::Mesh(radio, ms, rng, rtc, *createInfrastructurePacketManager(48), tables),
      region_map(key_store), temp_map(key_store),
      _cli(board, rtc, sensors, region_map, acl, &_prefs, this),
      telemetry(MAX_PACKET_PAYLOAD - 4),
      discover_limiter(4, 120),  // max 4 every 2 minutes
      anon_limiter(4, 180)   // max 4 every 3 minutes
#if defined(WITH_MQTT_BRIDGE)
      , mqtt_bridge(nullptr)
  #if defined(WITH_ESPNOW_BRIDGE)
      , espnow_bridge(&_prefs, _mgr, &rtc)
      , shared_espnow_retry_at(0)
  #endif
#endif
#if defined(WITH_RS232_BRIDGE)
      , bridge(nullptr)
  #if defined(WITH_ESPNOW_BRIDGE) && !defined(WITH_MQTT_BRIDGE)
      , espnow_bridge(&_prefs, _mgr, &rtc)
      , shared_espnow_retry_at(0)
  #endif
#elif defined(WITH_ESPNOW_BRIDGE) && !defined(WITH_MQTT_BRIDGE)
      , bridge(&_prefs, _mgr, &rtc)
      , shared_espnow_retry_at(0)
#elif defined(WITH_NRF52_WIRELESS_BRIDGE)
      , bridge(&_prefs, _mgr, &rtc)
#endif
#ifdef WITH_BLE_BRIDGE
      , ble_bridge(&_prefs, _mgr, &rtc, board)
#endif
{
  // Global constructors run before setup(), while the heap is still
  // unfragmented. A failed allocation leaves flood_packet_filter_slots at 0:
  // every rule loop is bounded by it, so the node forwards unfiltered instead
  // of dereferencing a null table. saveFloodPacketFilters() refuses to write
  // in that state so a stored ruleset is never overwritten with an empty one.
  flood_packet_filters =
      new (std::nothrow) FloodPacketFilterEntry[FLOOD_PACKET_FILTER_SLOTS];
  flood_packet_filter_slots = flood_packet_filters ? FLOOD_PACKET_FILTER_SLOTS : 0;

  static_cast<StaticPoolPacketManager*>(_mgr)->setFloodScopePreference(
      scoreFloodTransportScope, this);
  last_millis = 0;
  uptime_millis = 0;
  next_local_advert = next_flood_advert = 0;
  deferred_cli_reply_scoped = false;
  memset(deferred_cli_reply_scope.key, 0, sizeof(deferred_cli_reply_scope.key));
#if MESH_ENABLE_HOST_CLI
  host_cli_waiting = false;
  host_cli_claimed = false;
  host_cli_claim_emit = false;
  host_cli_deadline = 0;
  host_cli_claim_emit_at = 0;
  host_cli_nonce = 0;
  host_cli_claim_challenge = 0;
#endif
  pending_self_advert_delay = 0;
  pending_self_advert = false;
  pending_self_advert_flood = false;
  next_battery_alert_check = 0;
  next_recent_repeater_sweep = 0;
  last_battery_alert_sent = 0;
  pending_battery_alert_packet = NULL;
  battery_alert_sent = false;
  dirty_contacts_expiry = 0;
  contacts_save_failures = 0;
  active_bw = 0.0f;
  active_sf = 0;
  active_cr = 0;
  saved_radio_apply_pending = false;
  temp_radio_handoff_pending = false;
  temp_radio_applied = false;
  scheduled_temp_radio_started = false;
  next_scheduled_radio_time = 0;
  next_scheduled_radio_check_at = 0;
  scheduled_temp_radio_end_time = 0;
  scheduled_temp_radio_end_check_at = 0;
  scheduled_temp_radio_end_check_final = false;
  scheduled_radio_retry_at = 0;
  scheduled_radio_save_retry_at = 0;
  scheduled_radio_retry_failures = 0;
  memset(scheduled_radio_settings, 0, sizeof(scheduled_radio_settings));
  _logging = false;
  region_load_active = false;
  memset(flood_retry_bridge_states, 0, sizeof(flood_retry_bridge_states));
  memset(flood_retry_bridge_reachability, 0, sizeof(flood_retry_bridge_reachability));
  recv_pkt_region = NULL;
  recv_pkt_regionless_scope_set = false;
  recv_pkt_channel_scope_bypass = false;
  recv_pkt_channel_scope_rejected = false;
  recv_pkt_filter_match_mask = 0;
  if (flood_packet_filters) memset(flood_packet_filters, 0, sizeof(FloodPacketFilterEntry) * flood_packet_filter_slots);
  flood_packet_filter_blacklist_count = 0;
  memset(flood_packet_filter_blacklist, 0, sizeof(flood_packet_filter_blacklist));
#if !MESH_REPEATER_PSRAM_TABLES
  memset(flood_channel_scopes, 0, sizeof(flood_channel_scopes));
  memset(flood_channel_direct_scopes, 0,
         sizeof(flood_channel_direct_scopes));
  memset(flood_channel_scope_requirements, 0,
         sizeof(flood_channel_scope_requirements));
#endif
#if MESH_ENABLE_FLOOD_GROUP_MODERATION
  memset(flood_group_moderation, 0, sizeof(flood_group_moderation));
#endif
#if MESH_ENABLE_FLOOD_RULE_ENGINE
  flood_policy_has_embedded_sections = false;
  flood_policy_capacity_limited = false;
  flood_channel_data_rule_slot = 0xFF;
  flood_channel_data_rule_max_hops = FLOOD_CHANNEL_HOPS_ALL;
#endif
  memset(clock_sync_samples, 0, sizeof(clock_sync_samples));
  clock_sync_mesh_enabled = CLOCK_SYNC_MESH_DEFAULT_ENABLED != 0;
  clock_sync_mesh_edge_enabled = CLOCK_SYNC_MESH_EDGE_DEFAULT_ENABLED != 0;
  clock_sync_internet_enabled = false;
  clock_sync_complete = false;
  clock_sync_internet_pending = false;
  clock_sync_force_mesh_pending = false;
  clock_sync_mesh_suppressed_by = CLOCK_SYNC_MESH_SUPPRESS_NONE;
  clock_sync_last_result = CLOCK_SYNC_RESULT_WAITING;
  clock_sync_last_source = CLOCK_SYNC_SOURCE_NONE;
  clock_sync_last_sample_count = 0;
  clock_sync_last_fresh_count = 0;
  clock_sync_last_required_count = CLOCK_SYNC_REQUIRED_SAMPLES_DEFAULT;
  clock_sync_required_samples = CLOCK_SYNC_REQUIRED_SAMPLES_DEFAULT;
  clock_sync_drift_seconds = mesh::CLOCK_SYNC_DRIFT_DEFAULT_SECONDS;
  clock_sync_last_estimate = 0;
  clock_sync_last_abs_drift = 0;
  clock_sync_internet_requested_millis = 0;
  clock_sync_next_attempt_uptime = CLOCK_SYNC_STARTUP_DELAY_MILLIS;

#if MESH_ENABLE_TELEMETRY_HISTORY
  telemetry_history_tx_prefs_healthy = false;
  telemetry_history_tx_enabled = false;
  telemetry_history_tx_interval_days = TELEMETRY_HISTORY_TX_DEFAULT_DAYS;
  telemetry_history_tx_pending = 0;
  telemetry_history_tx_manual = false;
  telemetry_history_tx_external_channel = 0;
  telemetry_history_tx_external_chunk = 0;
  telemetry_history_tx_types = TELEMETRY_HISTORY_TX_ALL_TYPES;
  telemetry_history_next_tx_uptime = 0;
  telemetry_history_tx_resume_uptime = 0;
  telemetry_history_last_tx_uptime = UINT64_MAX;
#endif

#if MAX_NEIGHBOURS
  memset(neighbours, 0, sizeof(neighbours));
#endif
#if defined(WITH_MQTT_NEIGHBORS)
  memset(radio2_cache, 0, sizeof(radio2_cache));   // all Unknown
  radio2_cache_next = 0;
#endif

  // defaults
  _prefs.airtime_factor = 1.0;
  _prefs.rx_delay_base = DEFAULT_RX_DELAY_BASE;   // fork kept this off by default (macro defaults 0.0f)
  _prefs.tx_delay_factor = 0.5f; // was 0.25f
  _prefs.direct_tx_delay_factor = 0.3f; // was 0.2
  StrHelper::strncpy(_prefs.node_name, ADVERT_NAME, sizeof(_prefs.node_name));
  _prefs.node_lat = ADVERT_LAT;
  _prefs.node_lon = ADVERT_LON;
  StrHelper::strncpy(_prefs.password, ADMIN_PASSWORD, sizeof(_prefs.password));
  _prefs.freq = LORA_FREQ;
  _prefs.sf = LORA_SF;
  _prefs.bw = LORA_BW;
  _prefs.cr = LORA_CR;
  _prefs.tx_power_dbm = LORA_TX_POWER;
  _prefs.advert_interval = DEFAULT_ADVERT_INTERVAL_MINUTES / 2;
  _prefs.flood_advert_interval = DEFAULT_FLOOD_ADVERT_INTERVAL_HOURS;
  _prefs.flood_max = 64;
  _prefs.flood_max_unscoped = 64;
  _prefs.flood_max_advert = 8;
  _prefs.interference_threshold = 0; // disabled
  _prefs.cad_enabled = DEFAULT_CAD_ENABLED;
#ifdef DEFAULT_AGC_RESET_INTERVAL_SECONDS
  _prefs.agc_reset_interval = DEFAULT_AGC_RESET_INTERVAL_SECONDS / 4;
#endif
  _prefs.multi_acks = DEFAULT_MULTI_ACKS;
  _prefs.path_hash_mode = DEFAULT_PATH_HASH_MODE;
  _prefs.loop_detect = DEFAULT_LOOP_DETECT;
  _prefs.retry_preset = RETRY_PRESET_ROOFTOP;
  _prefs.direct_retry_attempts = DIRECT_RETRY_ROOFTOP_COUNT;
  _prefs.direct_retry_base_ms = DIRECT_RETRY_ROOFTOP_BASE_MS;
  _prefs.direct_retry_step_ms = DIRECT_RETRY_ROOFTOP_STEP_MS;
  _prefs.direct_retry_snr_margin_x4 = DIRECT_RETRY_ROOFTOP_MARGIN_X4;
  _prefs.direct_retry_cr4_snr_x4 = DIRECT_RETRY_CR4_MIN_SNR_X4_DEFAULT;
  _prefs.direct_retry_cr5_snr_x4 = DIRECT_RETRY_CR5_MIN_SNR_X4_DEFAULT;
  _prefs.direct_retry_cr7_snr_x4 = DIRECT_RETRY_CR7_MIN_SNR_X4_DEFAULT;
  _prefs.direct_retry_cr8_snr_x4 = DIRECT_RETRY_CR8_MAX_SNR_X4_DEFAULT;
  _prefs.direct_retry_enabled = 1;
  _prefs.direct_retry_cr_enabled = 1;
  _prefs.direct_retry_prefs_magic[0] = DIRECT_RETRY_PREFS_MAGIC_0;
  _prefs.direct_retry_prefs_magic[1] = DIRECT_RETRY_PREFS_MAGIC_1;
  _prefs.direct_retry_recent_enabled = DIRECT_RETRY_RECENT_DEFAULT;
  _prefs.flood_retry_attempts = FLOOD_RETRY_ROOFTOP_COUNT;
  _prefs.flood_retry_max_path = FLOOD_RETRY_ROOFTOP_MAX_PATH;
  _prefs.flood_retry_group_max_path = FLOOD_RETRY_GROUP_MAX_PATH_DEFAULT;
  _prefs.flood_retry_bridge_enabled = 0;
  _prefs.flood_retry_advert_enabled = FLOOD_RETRY_ADVERT_DEFAULT;
  _prefs.flood_channel_data_enabled = 1;
  _prefs.legacy_flood_channel_block_max_hops = FLOOD_CHANNEL_HOPS_ALL;
  _prefs.flood_channel_data_max_hops = FLOOD_CHANNEL_HOPS_ALL;
  _prefs.battery_alert_enabled = 0;
  _prefs.battery_alert_low_percent = BATTERY_ALERT_LOW_PERCENT_DEFAULT;
  _prefs.battery_alert_critical_percent = BATTERY_ALERT_CRITICAL_PERCENT_DEFAULT;
  _prefs.powersaving_enabled = DEFAULT_POWERSAVING_ENABLED ? 1 : 0;
  // Observer defaults (radio_watchdog, alert.*, snmp.*) moved to applyMQTTDefaults()
  // in MQTTDefaults.h - they live in /mqtt_prefs now, not NodePrefs.
  _prefs.rx_powersaving_enabled = DEFAULT_RXPS_ENABLED ? 1 : 0;
  _prefs.rx_ps_level = DEFAULT_RXPS_LEVEL;
  _prefs.rx_ps_preamble = DEFAULT_RXPS_PREAMBLE;
  _prefs.rx_ps_rx_us = RX_POWERSAVING_DEFAULT_RX_US;
  _prefs.rx_ps_sleep_us = RX_POWERSAVING_DEFAULT_SLEEP_US;

  // bridge defaults
#if defined(WITH_RS232_BRIDGE) && defined(RS232_BRIDGE_MERGED) \
    && !defined(RS232_BRIDGE_DEFAULT_ON) && !defined(WITH_MQTT_BRIDGE)
  _prefs.bridge_enabled = 0;    // normal repeater until explicitly enabled
#else
  _prefs.bridge_enabled = 1;    // enabled
#endif
#if defined(WITH_RS232_BRIDGE) && defined(RS232_BRIDGE_MERGED) \
    && !defined(RS232_BRIDGE_DEFAULT_ON)
  _prefs.rs232_bridge_enabled = 0;
#elif defined(WITH_RS232_BRIDGE)
  _prefs.rs232_bridge_enabled = 1;
#endif
#if defined(ESPNOW_BRIDGE_MERGED) && !defined(ESPNOW_BRIDGE_DEFAULT_ON)
  _prefs.espnow_bridge_enabled = 0;  // merged normal repeater until explicitly enabled
#else
  _prefs.espnow_bridge_enabled = 1;  // preserves the Full image's former combined default
#endif
#if defined(WITH_ESPNOW_BRIDGE) && defined(ESPNOW_BRIDGE_MERGED) \
    && !defined(WITH_MQTT_BRIDGE) && !defined(WITH_RS232_BRIDGE)
  // The sole transport keeps its legacy primary lifecycle, while merged
  // profiles persist the same explicit ESP-NOW intent as combined profiles.
  _prefs.bridge_enabled = _prefs.espnow_bridge_enabled;
#endif
  _prefs.bridge_delay   = 500;  // milliseconds
  _prefs.bridge_pkt_src = 1;    // logRx (RX packets)
  _prefs.bridge_baud = 115200;  // baud rate
  _prefs.bridge_channel = 1;    // channel 1
  _prefs.bridge_format = mesh::bridge::ESPNOW_FORMAT_WRAPPED;
#ifdef WITH_RS232_BRIDGE
  _prefs.bridge_uart = WITH_RS232_BRIDGE_UART;
#else
  _prefs.bridge_uart = 0;
#endif

  StrHelper::strncpy(_prefs.bridge_secret, "LVSITANOS", sizeof(_prefs.bridge_secret));

  // GPS defaults
  _prefs.gps_enabled = 0;
  _prefs.gps_interval = 0;
  _prefs.advert_loc_policy = DEFAULT_ADVERT_LOC_POLICY;

  // MQTT/WiFi/timezone/radio_watchdog defaults live in /mqtt_prefs now (see applyMQTTDefaults).

  _prefs.adc_multiplier = 0.0f; // 0.0f means use default board multiplier

#if defined(USE_SX1262) || defined(USE_SX1268) || defined(USE_LR1110) \
    || defined(USE_LR2021) || defined(SX126X_RX_BOOSTED_GAIN) \
    || defined(RX_BOOSTED_GAIN)
  _prefs.rx_boosted_gain = mesh::radio::configuredRxBoostedGainDefault();
#endif
  _prefs.radio_fem_rxgain = 0;      // LoRa FEM RX gain off by default (FEM boards)
  _prefs.radio_fem_txgain = 0;      // LoRa FEM TX gain off by default (FEM boards)

  pending_discover_tag = 0;
  pending_discover_until = 0;

#if defined(WITH_MQTT_NEIGHBORS)
  neighbor_discover_count = 0;
  neighbor_discover_next = 0;
  neighbor_discover_publish_count = 0;
  neighbor_discover_queried_count = 0;
  neighbor_discover_json_size = 0;
  neighbor_discover_truncated = false;
  neighbor_discover_active = false;
  neighbor_table_refresh_active = false;
  neighbor_table_refresh_periodic = false;
  neighbor_discover_periodic = false;
  neighbor_discover_until = 0;
  neighbor_discover_request = NULL;
  next_neighbors_publish = 0;
  self_scopes_buf[0] = 0;
  self_default_scope_buf[0] = 0;
  neighbor_discover_origin[0] = 0;
#endif

  memset(default_scope.key, 0, sizeof(default_scope.key));
}

// OTA mesh-integration (receive/begin/loop) is centralized in mesh::Mesh - no per-example wiring.

bool MyMesh::prepareStartupStorage() {
#if MESH_REPEATER_PSRAM_TABLES
  // initArduino() has now initialized either QSPI or OPI PSRAM. Allocate
  // complete tables before any routing or persistence can obtain an address.
  if (!flood_channel_storage.begin("channel scope tables")) return false;
#ifndef PORTABLE_MQTT_OBSERVER
  if (!flood_advert_limiter.begin()) return false;
#endif
#endif
  return true;
}

void MyMesh::begin(FILESYSTEM *fs, bool durable) {
  // RXPS timing uses floating point. On ESP32 the global constructor
  // can run before the FPU is available. Set defaults before loading prefs.
#ifdef WRAPPER_CLASS
  if (WRAPPER_CLASS::SupportsRxPowerSaving) {
    recalcRxPowerSavingFromLevel(_prefs.rx_ps_level, _prefs.sf, _prefs.bw,
                                 _prefs.rx_ps_preamble, _prefs.primary_radio_preamble, &_prefs.rx_ps_rx_us,
                                 &_prefs.rx_ps_sleep_us);
  }
#endif
#if MESH_REPEATER_PSRAM_TABLES
  if (!prepareStartupStorage()) abort();
#endif
#if MESH_ENABLE_FLOOD_RULE_ENGINE
  flood_filter_probability_seed = getRNG()->nextInt(0, UINT32_MAX);
#endif
  mesh::hilStartupTrace("mesh_dispatcher_begin");
  mesh::Mesh::begin();   // also starts OTA (ota_ctx().begin) for all roles
  mesh::hilStartupTrace("mesh_dispatcher_ready");
  _fs = fs;
#if MESH_OTA_GFSK_ENABLED && defined(ENABLE_OTA)
  _radio->beginOtaGfskStorage(durable ? _fs : nullptr);
#endif
  // load persisted prefs
  mesh::hilStartupTrace("mesh_prefs_begin");
  _cli.loadPrefs(_fs);
#ifdef WITH_BLE_BRIDGE
  ble_bridge.load(durable ? _fs : nullptr);
  configureBridgeFilter(&ble_bridge);
#endif
  scheduled_radio_store.begin(durable ? _fs : nullptr, scheduled_radio_settings);
  refreshScheduledRadioState();
  _cli.radioProfiles().beginRepeaterFloodPolicy();
#ifdef WITH_UDP_BRIDGE
  udp_bridge_settings.begin(_fs);
#endif
  mesh::hilStartupTrace("mesh_prefs_ready");
  mesh::hilStartupTrace("mesh_management_begin");
  _cli.beginManagement(*this, _fs);
#if MESH_ENABLE_MESHTEXT_REPEATER
  beginMeshtextRelay(durable ? _fs : nullptr);
#endif
#if MESH_ENABLE_TELEMETRY_HISTORY
  loadTelemetryHistoryTxPrefs();
#endif
  mesh::hilStartupTrace("mesh_management_ready");

#if defined(SIM_WIFI_SSID) && defined(WITH_MQTT_BRIDGE)
  // Emulator builds (Wokwi) boot with fresh NVS every run. Seed WiFi so the
  // observer auto-joins the simulator's network and brings the MQTT bridge up
  // (WiFi is driven by the bridge task), instead of raising the setup AP that
  // the emulator can't model. No-op for real firmware (flag never defined).
  {
    MQTTPrefs* obs = _cli.getObserverPrefs();
    if (obs->wifi_ssid[0] == 0) {
      strncpy(obs->wifi_ssid, SIM_WIFI_SSID, sizeof(obs->wifi_ssid) - 1);
      obs->wifi_ssid[sizeof(obs->wifi_ssid) - 1] = 0;
  #ifdef SIM_WIFI_PWD
      strncpy(obs->wifi_password, SIM_WIFI_PWD, sizeof(obs->wifi_password) - 1);
      obs->wifi_password[sizeof(obs->wifi_password) - 1] = 0;
  #endif
      _prefs.bridge_enabled = 1;   // WiFi comes up via the MQTT bridge task
    }
  }
#endif

  mesh::hilStartupTrace("mesh_acl_begin");
  acl.load(_fs, self_id);
  guest_login.begin(_fs);
  if (!guest_login.enabled()) acl.removeGuestClients();
  mesh::hilStartupTrace("mesh_acl_ready");
  // TODO: key_store.begin();
  const bool regions_loaded = region_map.load(_fs);
  _cli.onRegionsLoaded(_fs, regions_loaded);
  mesh::hilStartupTrace("mesh_regions_ready");
#if !defined(PORTABLE_MQTT_OBSERVER)
#if MESH_ENABLE_FLOOD_RULE_ENGINE
  bool flood_filters_loaded = loadFloodPacketFilters();
  if (flood_filters_loaded && importLegacyFloodPolicySections()) {
    if (migrateDefaultWardrivingFilter()) migrateDefaultFloodLimits();
  }
#else
  loadFloodPacketFilterBlacklist();
  bool flood_filters_loaded = loadFloodPacketFilters();
  (void)flood_filters_loaded;
  loadFloodChannelScopes();
#endif
  loadFloodChannelScopeRequirements();
#if MESH_ENABLE_FLOOD_GROUP_MODERATION
  loadFloodGroupModeration();
#endif
#if MESH_ENABLE_CLOCK_SYNC
  loadClockSyncPrefs();
#endif
#endif
  mesh::hilStartupTrace("mesh_filters_ready");

  // PowerSaving variant
#if PACKET_FILTER
  _filter.load(*_fs);   // packet filter rules
#endif

  // establish default-scope
  {
    RegionEntry* r = region_map.getDefaultRegion();
    if (r) {
      region_map.getTransportKeysFor(*r, &default_scope, 1);
    } else {
#ifdef DEFAULT_FLOOD_SCOPE_NAME
      r = region_map.findByName(DEFAULT_FLOOD_SCOPE_NAME);
      if (r == NULL) {
        r = region_map.putRegion(DEFAULT_FLOOD_SCOPE_NAME, 0);  // auto-create the default scope region
        if (r) { r->flags = 0; }   // Allow-flood
      }
      if (r) {
        region_map.setDefaultRegion(r);
        region_map.getTransportKeysFor(*r, &default_scope, 1);
      }
#endif
    }
  }

#if defined(ESP32_PLATFORM)
  // Bridge/WebConfig startup can create tasks that read or write this FS.
  mesh::endEsp32BootFileInventory();
#if defined(WITH_MQTT_BRIDGE) || defined(NETWORK_PREFER_ETHERNET)
  NetworkHostname::configureObserver(_prefs.node_name, self_id.pub_key, PUB_KEY_SIZE);
#endif
#if defined(NETWORK_PREFER_ETHERNET)
  beginInfrastructureLan();
#endif
#endif
  mesh::hilStartupTrace("mesh_bridge_begin");
#if defined(WITH_BRIDGE)
  if (_prefs.bridge_enabled
#if defined(WITH_MQTT_BRIDGE) && !defined(NETWORK_PREFER_ETHERNET)
      && !mesh::wireless::control().backgroundBlocked(mesh::wireless::WiFi)
#endif
      ) {
#ifdef WITH_MQTT_BRIDGE
    // Defer construction to avoid static init crashes on ESP32 classic
    MQTTNodeInfo node_info;
    node_info.node_name = _prefs.node_name;
    node_info.freq = &_prefs.freq;
    node_info.bw = &_prefs.bw;
    node_info.sf = &_prefs.sf;
    node_info.cr = &_prefs.cr;
    node_info.repeat_flag = &_prefs.disable_fwd;
    node_info.repeat_when_nonzero = false;
#ifdef WITH_WEBCONFIG
    node_info.canonical_wifi = true;
#endif
    mqtt_bridge = new MQTTBridge(node_info, _cli.getObserverPrefs(),
                                 getRTCClock(), &self_id);
#endif
#if defined(WITH_RS232_BRIDGE) && !defined(WITH_MQTT_BRIDGE)
    if (!bridge) {
      bridge = createRS232Bridge();
    }
    if (!bridge || !beginRS232Bridge()) {
      // Keep configured intent for a later explicit retry, but clean any
      // partial object/GPS ownership. Advertisements and bridge.running report
      // the actual stopped state rather than the saved preference.
      MESH_DEBUG_PRINTLN("RS232 bridge configured on but failed to start");
      if (!setRs232BridgeState(false)) {
        MESH_DEBUG_PRINTLN(
            "RS232 bridge cleanup failed; UART/GPS ownership remains tracked");
      }
    }
#else
    AbstractBridge* active_bridge = activeBridge();
    if (active_bridge) {
#ifdef WITH_MQTT_BRIDGE
      // Set device public key for MQTT topics
      char device_id[65];
      mesh::LocalIdentity self_id = getSelfId();
      mesh::Utils::toHex(device_id, self_id.pub_key, PUB_KEY_SIZE);
      MESH_DEBUG_PRINTLN("Setting device ID: %s", device_id);
      mqtt_bridge->setDeviceID(device_id);

      // Set firmware version
      mqtt_bridge->setFirmwareVersion(getFirmwareVer());

      // Set board model
      mqtt_bridge->setBoardModel(_cli.getBoard()->getManufacturerName());

      // Set build date
      mqtt_bridge->setBuildDate(getBuildDate());

      // Set stats sources for automatic stats collection
      mqtt_bridge->setStatsSources(this, _radio, _cli.getBoard(), _ms);
#ifdef WITH_SNMP
      if (_cli.getObserverPrefs()->snmp_enabled) {
        _snmp_agent.setNodeName(_prefs.node_name);
        _snmp_agent.setFirmwareVersion(getFirmwareVer());
        mqtt_bridge->setSNMPAgent(&_snmp_agent);
      }
#endif
#endif

      configureBridgeFilter(active_bridge);
      active_bridge->begin();
#if defined(WITH_MQTT_BRIDGE) && defined(WITH_ESPNOW_BRIDGE)
      startSharedEspNowBridgeIfReady();
#endif
    }
#endif
  }
#endif

#if defined(WITH_MQTT_BRIDGE) && defined(WITH_RS232_BRIDGE)
  if (rs232BridgeEnabled() && !setRs232BridgeState(true)) {
    MESH_DEBUG_PRINTLN("RS232 bridge configured on but failed to start");
    if (!setRs232BridgeState(false)) {
      MESH_DEBUG_PRINTLN("RS232 bridge cleanup failed; UART/GPS ownership remains tracked");
    }
  }
#endif
#if defined(WITH_ESPNOW_BRIDGE) \
    && (defined(WITH_MQTT_BRIDGE) || defined(WITH_RS232_BRIDGE))
  if (_prefs.espnow_bridge_enabled) setEspNowBridgeState(true);
#endif
#ifdef WITH_UDP_BRIDGE
  serviceUDPBridge();
#endif
  mesh::hilStartupTrace("mesh_bridge_ready");

  // Wire fault-alert reporter. begin() is safe regardless of bridge state.
  // Passing `this` as the callbacks lets the reporter resolve a TransportKey
  // scope (alert.region override, falling back to default_scope) so alert
  // floods ride the same scope as adverts/channel messages.
#ifdef WITH_MQTT_BRIDGE
  _alerter.begin(&_prefs, _cli.getObserverPrefs(), this, this);
  _alerter.setBridge(mqtt_bridge);
#endif

  mesh::hilStartupTrace("mesh_webconfig_begin");
#if defined(WITH_WEBCONFIG) && !defined(WEBCONFIG_NO_AUTO_AP)
#if defined(NETWORK_PREFER_ETHERNET)
  const bool start_webui = WebConfigServer::loadEnabled(false);
#else
  const bool start_webui = WebConfigServer::loadEnabled(false)
      && !mesh::wireless::control().backgroundBlocked(mesh::wireless::WiFi);
#endif
#if defined(WITH_MQTT_BRIDGE) && !defined(NETWORK_PREFER_ETHERNET)
  if (start_webui && !WebConfigServer::hasConfiguredWiFi(_cli.getObserverPrefs())) {
  #if defined(WITH_ESPNOW_BRIDGE)
    if (espnow_bridge.isRunning()) espnow_bridge.end();
  #endif
    if (mqtt_bridge && mqtt_bridge->isRunning()) mqtt_bridge->end();
  }
#endif
  if (start_webui) {
    char wc_reply[160];
    startWebConfigImpl(false, wc_reply, true);
    mesh::usbConsolePort().printf("%s\r\n", wc_reply);
  }
#endif

  mesh::hilStartupTrace("mesh_webconfig_ready");
  mesh::hilStartupTrace("mesh_radio_begin");
  saved_radio_apply_pending = !applySavedRadioParams();
  MESH_DEBUG_PRINTLN("RX Boosted Gain Mode: %s",
                     radio_driver.getRxBoostedGainMode() ? "Enabled" : "Disabled");
  const bool fem_gain_changed = board.canControlLoRaFemLna()
      && board.isLoRaFemLnaEnabled() != (_prefs.radio_fem_rxgain != 0);
  if (board.setLoRaFemLnaEnabled(_prefs.radio_fem_rxgain) && fem_gain_changed) {
    _radio->recalibrateNoiseFloor();
  }
  board.setLoRaFemPaGainEnabled(_prefs.radio_fem_txgain);
  setRxPowerSaving(_prefs.rx_powersaving_enabled, _prefs.rx_ps_rx_us, _prefs.rx_ps_sleep_us);
#if MESH_ENABLE_FHSS
  if (!saved_radio_apply_pending) refreshHoppingParams();
#endif
  mesh::hilStartupTrace("mesh_radio_ready");

  board.attachDynamicPrefs(_prefs.getCustom());

  updateAdvertTimer();
  updateFloodAdvertTimer();
  next_recent_repeater_sweep = futureMillis(RECENT_REPEATER_SWEEP_INTERVAL_MILLIS);

  board.setAdcMultiplier(_prefs.adc_multiplier);

#if ENV_INCLUDE_GPS == 1
  mesh::hilStartupTrace("mesh_gps_begin");
  applyGpsPrefs();
#if MESH_ENABLE_TELEMETRY_HISTORY
  if (sensors.getLocationProvider() != NULL) {
    const uint8_t gps_days = resizeTelemetryGpsDays(scheduled_radio_store.days());
    MESH_DEBUG_PRINTLN("Telemetry GPS retention: %u days", (unsigned)gps_days);
  }
#endif
  mesh::hilStartupTrace("mesh_gps_ready");
#endif

#if MESH_ENABLE_TELEMETRY_HISTORY
  uint8_t voltage_channels[mesh::ExternalVoltageHistory::MAX_CHANNELS];
  const uint8_t voltage_channel_count = sensors.getVoltageSensorChannels(
      voltage_channels, mesh::ExternalVoltageHistory::MAX_CHANNELS);
  if (!external_voltage_history.configure(voltage_channels,
                                          voltage_channel_count)) {
    MESH_DEBUG_PRINTLN("I2C voltage history allocation failed");
  } else if (voltage_channel_count != 0) {
    MESH_DEBUG_PRINTLN("I2C voltage history: %u channels, %u bytes",
                       (unsigned)external_voltage_history.channelCount(),
                       (unsigned)external_voltage_history.storageBytes());
  }
#endif
  mesh::hilStartupTrace("mesh_history_ready");
}

bool MyMesh::sendFloodScoped(const TransportKey& scope, mesh::Packet* pkt, uint32_t delay_millis, uint8_t path_hash_size) {
  if (scope.isNull()) {
    return sendFlood(pkt, delay_millis, path_hash_size);
  } else {
    uint16_t codes[2];
    codes[0] = scope.calcTransportCode(pkt);
    codes[1] = 0;  // REVISIT: set to 'home' Region, for sender/return region?
    return sendFlood(pkt, codes, delay_millis, path_hash_size);
  }
}

bool MyMesh::resolveAlertScope(TransportKey& dest) {
  // Prefer an explicit alert.region override; look it up lazily via
  // RegionMap so the operator can name a region that doesn't exist yet
  // without polluting region_map state - we just silently fall through
  // to default_scope on miss.
#ifdef WITH_MQTT_BRIDGE
  const char* alert_region = _cli.getObserverPrefs()->alert_region;
  if (alert_region[0]) {
    auto r = region_map.findByNamePrefix(alert_region);
    if (r && region_map.getTransportKeysFor(*r, &dest, 1) > 0 && !dest.isNull()) {
      return true;
    }
  }
#endif
  if (!default_scope.isNull()) {
    dest = default_scope;
    return true;
  }
  return false;
}

uint8_t MyMesh::getRegionDepth(const RegionEntry* region) {
  if (region == NULL || region->isWildcard()) return 0;
  uint8_t depth = 1;
  uint16_t parent_id = region->parent;
  const int region_count = region_map.getCount();
  for (int hops = 0; parent_id != 0; hops++) {
    if (hops >= region_count) return 0;
    const RegionEntry* parent = region_map.findById(parent_id);
    if (parent == NULL || parent->isWildcard()) return 0;
    depth++;
    parent_id = parent->parent;
  }
  return depth;
}

const RegionEntry* MyMesh::findNarrowestBatteryAlertRegion(bool& ambiguous) {
  ambiguous = false;
  const RegionEntry* narrowest = NULL;
  uint8_t narrowest_depth = 0;
  const int region_count = region_map.getCount();

  for (int i = 0; i < region_count; i++) {
    const RegionEntry* candidate = region_map.getByIdx(i);
    // Bound the shared hierarchy walk so an unsaved temporary cycle cannot
    // hang either alert selection or rxdelay scope arbitration.
    uint8_t depth = getRegionDepth(candidate);
    if (depth == 0) continue;

    // A named region is not necessarily a usable transport scope. In
    // particular, private regions need a stored key; do not select one merely
    // because it happens to be the deepest entry in the hierarchy.
    TransportKey candidate_scope;
    if (!getBatteryAlertScopeForRegion(*candidate, candidate_scope)) continue;

    if (depth > narrowest_depth) {
      narrowest = candidate;
      narrowest_depth = depth;
      ambiguous = false;
    } else if (depth == narrowest_depth) {
      ambiguous = true;
    }
  }
  return narrowest;
}

bool MyMesh::getBatteryAlertScopeForRegion(const RegionEntry& region, TransportKey& scope) {
  if (region.isWildcard()) return false;
  return region_map.getTransportKeysFor(region, &scope, 1) > 0 && !scope.isNull();
}

bool MyMesh::resolveBatteryAlertScope(TransportKey& scope) {
  if (_prefs.battery_alert_region[0] == 0) return false;

  const RegionEntry* region = region_map.findByName(_prefs.battery_alert_region);
  return region != NULL && getBatteryAlertScopeForRegion(*region, scope);
}

bool MyMesh::sendRepeatersFloodText(const char* text, const TransportKey* scope,
                                    mesh::Packet** queued_packet) {
  if (queued_packet != NULL) *queued_packet = NULL;
  if (text == NULL || *text == 0) return false;

  mesh::GroupChannel channel;
  if (!buildRepeatersChannel(channel)) {
    return false;
  }

  uint8_t temp[MAX_PACKET_PAYLOAD];
  uint32_t timestamp = getRTCClock()->getCurrentTimeUnique();
  memcpy(temp, &timestamp, 4);
  temp[4] = (TXT_TYPE_PLAIN << 2);

  const size_t max_data_len = MAX_PACKET_PAYLOAD - CIPHER_BLOCK_SIZE;
  const size_t prefix_cap = max_data_len > 5 ? max_data_len - 5 + 1 : 0;
  char node_name[sizeof(_prefs.node_name)];
  StrHelper::strncpy(node_name, _prefs.node_name, sizeof(node_name));
  for (char* p = node_name; *p; p++) {
    if (*p == ':') *p = ';';
  }
  int prefix_written = prefix_cap > 0
      ? snprintf((char*)&temp[5], prefix_cap, "%s: ", node_name)
      : -1;
  if (prefix_written < 0) {
    return false;
  }

  size_t prefix_len = (size_t)prefix_written;
  if (prefix_len >= prefix_cap) {
    prefix_len = prefix_cap - 1;
  }

  size_t text_len = strlen(text);
  size_t max_text_len = max_data_len - 5 - prefix_len;
  if (text_len > max_text_len) {
    text_len = max_text_len;
  }
  memcpy(&temp[5 + prefix_len], text, text_len);

  auto pkt = createGroupDatagram(PAYLOAD_TYPE_GRP_TXT, channel, temp, 5 + prefix_len + text_len);
  if (pkt == NULL) {
    return false;
  }

  const TransportKey& send_scope = scope == NULL ? default_scope : *scope;
  if (!sendFloodScoped(send_scope, pkt, 0, _prefs.path_hash_mode + 1)) {
    return false;
  }
  if (queued_packet != NULL) *queued_packet = pkt;
  return true;
}

void MyMesh::onSendComplete(mesh::Packet* packet) {
  mesh::Mesh::onSendComplete(packet);
#if MESH_ENABLE_DIRECT_OTA_ADMIN
  direct_ota_admin.onSendComplete(packet);
#endif
  _cli.servicePendingTxPower();
  _cli.morseReply().complete(packet);
#if MESH_ENABLE_FLEET_CONTROL
  if (_cli.fleetChannel()) _cli.fleetChannel()->complete(packet, _cli.radioProfiles());
#endif
  if (temp_radio_reply_barrier.complete(packet) && !temp_radio_reply_barrier.waiting()) finishRadioReply(true);
  _cli.servicePendingRxSettings();
  _cli.radioProfiles().servicePendingTuning();
  processScheduledRadioSettings(true);
  if (packet == pending_battery_alert_packet) {
    pending_battery_alert_packet = NULL;
    battery_alert_sent = true;
    last_battery_alert_sent = uptime_millis + uptimeDeltaMillis(millis(), last_millis);
  }
}

void MyMesh::onRadioProfileCopyQueued(mesh::Packet* packet, const mesh::Packet* original,
                                     uint8_t priority) {
#if MESH_ENABLE_DIRECT_OTA_ADMIN
  direct_ota_admin.onRadioProfileCopyQueued(packet, original);
#endif
#if MESH_ENABLE_FLEET_CONTROL
  if (_cli.fleetChannel()) _cli.fleetChannel()->copy(packet, original);
#endif
  temp_radio_reply_barrier.trackCopy(original, packet);
  _cli.morseReply().copy(original, packet);
  mesh::Mesh::onRadioProfileCopyQueued(packet, original, priority);
}

void MyMesh::onSendFail(mesh::Packet* packet) {
  mesh::Mesh::onSendFail(packet);
#if MESH_ENABLE_DIRECT_OTA_ADMIN
  direct_ota_admin.onSendFail(packet);
#endif
  _cli.morseReply().fail(packet);
#if MESH_ENABLE_FLEET_CONTROL
  if (_cli.fleetChannel()) _cli.fleetChannel()->fail(packet, _cli.radioProfiles());
#endif
  if (temp_radio_reply_barrier.fail(packet)) {
    // Failure of every acknowledgement copy cancels the unconfirmed
    // handoff. A later cached-command retry may replay the reply, but it does
    // not re-run the mutation.
    finishRadioReply(false);
  } else if (!temp_radio_reply_barrier.waiting() && temp_radio_reply_barrier.succeeded()) {
    finishRadioReply(true);
  }
  if (packet == pending_battery_alert_packet) {
    pending_battery_alert_packet = NULL;
  }
}

void MyMesh::finishRadioReply(bool delivered) {
  temp_radio_reply_barrier.clear();
  radio_reply_deadline = 0;
  if (radio_reply_secondary) {
    _cli.radioProfiles().finishReplyMutation(delivered);
  } else if (!delivered && primary_radio_mutation_starts_temp) {
    scheduleNormalRadio();
  }
  radio_reply_secondary = false;
}

void MyMesh::serviceRadioReplyDeadline() {
  if (!temp_radio_reply_barrier.waiting()
      || (int32_t)((uint32_t)millis() - radio_reply_deadline) < 0) return;
  // Retire parked copies through their ordinary failure hooks. An on-air
  // copy completes (or hits Dispatcher's airtime watchdog); it cannot retry.
  if (temp_radio_reply_barrier.contains(getOutboundInFlight())) {
    cancelOutboundRadioRetry(getOutboundInFlight());
  }
  for (int i = _mgr->getOutboundTotal() - 1; i >= 0; --i) {
    if (!temp_radio_reply_barrier.contains(_mgr->getOutboundByIdx(i))) continue;
    auto* packet = _mgr->removeOutboundByIdx(i);
    onSendFail(packet);
    releasePacket(packet);
  }
}

void MyMesh::checkBatteryAlert() {
  if (!_prefs.battery_alert_enabled) {
    return;
  }

  if (next_battery_alert_check && !millisHasNowPassed(next_battery_alert_check)) {
    return;
  }

  const uint64_t current_uptime_millis =
      uptime_millis + uptimeDeltaMillis(millis(), last_millis);

  // Ignore startup voltage sag and give solar/charger hardware time to settle.
  // uptime_millis is 64-bit and includes time spent in the platform's light or
  // event sleep, so this guard remains reliable across millis() wraparound.
  // Arm the remaining startup delay once so subsequent loops use the cheaper
  // 32-bit deadline check above and powersaving can include it as a wake limit.
  if (current_uptime_millis < LOW_BATTERY_STARTUP_DELAY) {
    next_battery_alert_check = futureMillis(
        (unsigned long)(LOW_BATTERY_STARTUP_DELAY - current_uptime_millis));
    return;
  }

  next_battery_alert_check = futureMillis(LOW_BATTERY_CHECK_INTERVAL);

  // Only a completed over-the-air transmission starts the fixed cooldown.
  // A queued packet remains tracked until Dispatcher reports success/failure.
  if (pending_battery_alert_packet != NULL) {
    return;
  }

  // Do this before region resolution and ADC sampling so repeat checks during
  // the cooldown stay cheap. Battery recovery and alert toggles must not bypass
  // the cooldown within this boot.
  if (battery_alert_sent) {
    if (current_uptime_millis - last_battery_alert_sent < LOW_BATTERY_ALERT_INTERVAL) {
      return;
    }
    battery_alert_sent = false;
  }

  // Check the cheap configuration path first. This avoids powering the ADC or
  // battery-divider circuitry when the selected region has been removed or no
  // longer has a usable transport key.
  TransportKey alert_scope;
  if (!resolveBatteryAlertScope(alert_scope)) {
    return;  // low-battery alerts are never sent as an unscoped flood
  }

  uint16_t batt_mv = board.getBattMilliVolts();
  uint8_t batt_pct = _cli.batteryPercent(batt_mv);
  if (batt_mv <= LOW_BATTERY_MIN_VALID_MV || batt_pct >= _prefs.battery_alert_low_percent) {
    return;
  }

  char text[96];
  const char* severity = batt_pct <= _prefs.battery_alert_critical_percent
    ? "CRITICAL BATTERY"
    : "LOW BATTERY";
  snprintf(text, sizeof(text), "%s %u%% (%u mV)", severity, (uint32_t)batt_pct, (uint32_t)batt_mv);
  mesh::Packet* queued_packet = NULL;
  if (sendRepeatersFloodText(text, &alert_scope, &queued_packet)) {
    pending_battery_alert_packet = queued_packet;
  }
}

void MyMesh::checkRxInactivityWatchdog() {
#if defined(MESH_PRIMARY_ESPNOW) && MESH_PRIMARY_ESPNOW
  if (mesh::wireless::control().blocked(mesh::wireless::EspNow)) {
    rx_inactivity_watchdog.reset();
    return;
  }
#endif
  const uint32_t interval = radio_timing.watchdogMillis(_prefs.rx_watchdog_enabled);
  if (rx_inactivity_watchdog.expired(millis(), getLastMeshCoreRecvMillis(), interval)) {
    MESH_DEBUG_PRINTLN("RX watchdog: no MeshCore packet received in %lu hours, rebooting",
                       (unsigned long)(interval / mesh::RepeaterRadioTiming::HOUR_MS));
    rx_inactivity_watchdog.reset();
    _cli.getBoard()->reboot();
  }
}

void MyMesh::setTempRadioTiming(uint32_t duration_seconds) {
  radio_timing.setTempDuration(duration_seconds);
  rx_inactivity_watchdog.reset();
  updateAdvertTimer();
  updateFloodAdvertTimer();
}

bool MyMesh::applyRadioParams(float freq, float bw, uint8_t sf, uint8_t cr, uint16_t preamble, bool temporary) {
#if MESH_OTA_GFSK_ENABLED && defined(ENABLE_OTA)
  if (temporary && mesh::ota::gfsk::isProfile(freq, bw, sf, cr)) {
    return _cli.radioProfiles().applyPrimary(freq, bw, sf, cr, true, preamble)
        == mesh::RadioParamApplyResult::APPLIED;
  }
#endif
  const bool apply_rxps = _prefs.rx_powersaving_enabled && radio_driver.supportsRxPowerSaving();
  uint32_t rx_us = _prefs.rx_ps_rx_us;
  uint32_t sleep_us = _prefs.rx_ps_sleep_us;
  if (apply_rxps && _prefs.rx_ps_level != 0) {
    const uint8_t timing_preamble = _prefs.rx_ps_preamble
        ? _prefs.rx_ps_preamble : rxPowerSavingPreambleForParams(sf, bw);
    if (!CommonCLI::calculateRxPowerSavingLevel(
          _prefs.rx_ps_level, sf, bw, timing_preamble, &rx_us, &sleep_us, preamble)) return false;
  }
  uint32_t timings[2] = {rx_us, sleep_us};
  const uint32_t* applied_timings = apply_rxps ? timings : NULL;
  if (_cli.radioProfiles().applyPrimary(freq, bw, sf, cr, temporary, preamble,
                              applied_timings) != mesh::RadioParamApplyResult::APPLIED) {
    MESH_DEBUG_PRINTLN("Radio schedule: radio busy or parameter apply failed");
    return false;
  }
  active_bw = bw;
  active_sf = sf;
  active_cr = cr;
  return true;
}

#if MESH_ENABLE_FHSS
void MyMesh::refreshHoppingParams() {
  if (hop_load_pending) {
    hop_load_pending = false;
    _cli.radioProfiles().restoreHopping();
  }
  auto* profiles = _radio->profiles();
  if (!profiles) return;
  const auto p = profiles->physicalParams(0);
  active_bw = p.bw;
  active_sf = p.sf;
  active_cr = p.cr;
}

bool MyMesh::handleHoppingCommand(const char* command, char* reply) {
  auto* profiles = _radio->profiles();
  if (profiles && profiles->hoppingConfigured() && (!strncmp(command, "set radio ", 10)
      || !strcmp(command, "set radio.mode tx"))) {
    strcpy(reply, "Err - use set fhss off before changing radio");
    return true;
  }
  if (mesh::fhss::changesRadio(command)
      && (hop_load_pending || saved_radio_apply_pending || _cli.hasPendingRadioSettings()
          || _cli.radioProfiles().hasReplyMutation())) {
    strcpy(reply, "Err - radio change pending");
    return true;
  }
  if (!mesh::fhss::handle(*_radio, _fs, command, reply, 157)) return false;
  if (!strncmp(reply, "OK", 2)) refreshHoppingParams();
  return true;
}
#endif

bool MyMesh::applySavedRadioParams() {
#if MESH_OTA_GFSK_ENABLED && defined(ENABLE_OTA)
  const bool restoring_gfsk = radio_driver.isOtaGfskActive();
#endif
#if defined(USE_LR2021)
  uint8_t extra_sf_count = 0;
  const bool extra_sf_valid = mesh::lr2021::storedSideDetectorCount(
      _prefs.extra_sf, extra_sf_count)
      && mesh::lr2021::validateSideDetectorSFs(
          _prefs.extra_sf, extra_sf_count, _prefs.sf, _prefs.bw);
  if (!extra_sf_valid) {
    // A permanent radio-profile change can make the old detector list invalid.
    // Clear the live/cache state before applying the new primary modulation so
    // the radio is not trapped retrying an impossible combination forever.
    if (!radio_driver.configSideDetectors(nullptr, 0, _prefs.bw)) return false;
    memset(_prefs.extra_sf, 0, sizeof(_prefs.extra_sf));
    extra_sf_count = 0;
    savePrefs();
  }
#endif

  // Each setter may independently defer while a packet is being received.
  // Only complete recovery when the whole saved configuration was accepted.
#if !defined(USE_LR2021)
  if (radio_driver.supportsRxBoostedGainMode()
#if MESH_OTA_GFSK_ENABLED && defined(ENABLE_OTA)
      && !restoring_gfsk
#endif
      && !radio_driver.setRxBoostedGainMode(_prefs.rx_boosted_gain)) return false;
#endif
  if (!applyRadioParams(_prefs.freq, _prefs.bw, _prefs.sf, _prefs.cr, _cli.radioProfiles().primaryPreamble())) return false;

#if !defined(USE_LR2021) && MESH_OTA_GFSK_ENABLED && defined(ENABLE_OTA)
  // GFSK owns the modem until the primary apply restores LoRa. A gain
  // change before that apply can keep the temporary session active.
  if (restoring_gfsk && radio_driver.supportsRxBoostedGainMode()
      && !radio_driver.setRxBoostedGainMode(_prefs.rx_boosted_gain)) return false;
#endif
#if defined(USE_LR2021)
  // Primary admission owns the bounded unfinished-RX handoff. Applying gain
  // first could keep that accepted command from ever reaching admission.
  if (radio_driver.supportsRxBoostedGainMode()
      && !radio_driver.setRxBoostedGainMode(_prefs.rx_boosted_gain)) return false;
#endif
#if defined(USE_LR2021)
  if (!radio_driver.configSideDetectors(_prefs.extra_sf, extra_sf_count, _prefs.bw)) return false;
#endif
  return radio_driver.setTxPower(_prefs.tx_power_dbm);
}

void MyMesh::queueSavedRadioApply() {
  ++primary_radio_mutation_generation;
  primary_radio_mutation_starts_temp = false;
  saved_radio_apply_pending = true;
  scheduled_radio_retry_at = 0;
  scheduled_radio_retry_failures = 0;
}

bool MyMesh::saveScheduledRadioSettings(int replacement_slot,
    const ScheduledRadioSetting* replacement, const uint8_t* deleted) {
  return scheduled_radio_store.save(scheduled_radio_settings,
      MAX_SCHEDULED_RADIO_SETTINGS, scheduled_radio_store.days(),
      replacement_slot, replacement, deleted);
}

bool MyMesh::scheduledRadioClockReady() const {
  // Default software-clock seeds are not UTC. Retained/external RTC time or
  // a later manual/GPS/mesh/network correction must pass the normal bounds.
  return clockSyncEpochIsValid(getRTCClock()->getCurrentTime());
}

void MyMesh::refreshScheduledRadioState() {
  next_scheduled_radio_time = 0;
  scheduled_temp_radio_started = false;
  scheduled_temp_radio_end_time = 0;
  bool has_permanent_schedule = false;
  for (int i = 0; i < MAX_SCHEDULED_RADIO_SETTINGS; i++) {
    const ScheduledRadioSetting& setting = scheduled_radio_settings[i];
    if (!setting.active) continue;
    if (!setting.temporary) has_permanent_schedule = true;

    uint32_t deadline = setting.start_time;
    if (setting.temporary && setting.started) {
      scheduled_temp_radio_started = true;
      if (scheduled_temp_radio_end_time == 0 || setting.end_time < scheduled_temp_radio_end_time) {
        scheduled_temp_radio_end_time = setting.end_time;
      }
      deadline = setting.end_time;
    }
    if (next_scheduled_radio_time == 0 || deadline < next_scheduled_radio_time) {
      next_scheduled_radio_time = deadline;
    }
  }
  const uint32_t now = (next_scheduled_radio_time != 0 || scheduled_temp_radio_end_time != 0)
      ? getRTCClock()->getCurrentTime()
      : 0;
  if (!has_permanent_schedule) scheduled_radio_save_retry_at = 0;
  if (next_scheduled_radio_time != 0) {
    // Storage retries delay only permanent saves. Cache the first actionable
    // deadline so a failed save neither spins the main loop nor blocks a
    // temporary window. Keep the minute checkpoints for RTC corrections.
    uint32_t delay_ms = SCHEDULED_RADIO_CLOCK_CHECKPOINT_SECS * 1000UL;
    const int32_t save_remaining_ms = (int32_t)(scheduled_radio_save_retry_at - millis());
    const uint32_t save_wait_ms = scheduled_radio_save_retry_at && save_remaining_ms > 0
        ? (uint32_t)save_remaining_ms : 0;
    for (const auto& setting : scheduled_radio_settings) {
      if (!setting.active) continue;
      if (!setting.temporary && !scheduledRadioClockReady()) continue;
      const uint32_t deadline = setting.temporary && setting.started ? setting.end_time : setting.start_time;
      uint32_t seconds = deadline > now ? deadline - now : 0;
      if (seconds > SCHEDULED_RADIO_CLOCK_CHECKPOINT_SECS) seconds = SCHEDULED_RADIO_CLOCK_CHECKPOINT_SECS;
      uint32_t candidate_ms = seconds * 1000UL;
      if (!setting.temporary && save_wait_ms > candidate_ms) candidate_ms = save_wait_ms;
      if (candidate_ms < delay_ms) delay_ms = candidate_ms;
    }
    next_scheduled_radio_check_at = futureMillis(delay_ms);
  } else {
    next_scheduled_radio_check_at = 0;
  }
  if (scheduled_temp_radio_end_time != 0) {
    uint32_t delay_ms = 0;
    scheduled_temp_radio_end_check_final = true;
    if (scheduled_temp_radio_end_time > now) {
      uint32_t delay_secs = scheduled_temp_radio_end_time - now;
      if (delay_secs > SCHEDULED_RADIO_CLOCK_CHECKPOINT_SECS) {
        delay_secs = SCHEDULED_RADIO_CLOCK_CHECKPOINT_SECS;
        scheduled_temp_radio_end_check_final = false;
      }
      delay_ms = delay_secs * 1000UL;
    }
    scheduled_temp_radio_end_check_at = futureMillis(delay_ms);
  } else {
    scheduled_temp_radio_end_check_at = 0;
    scheduled_temp_radio_end_check_final = false;
  }
  if (next_scheduled_radio_time == 0 && !saved_radio_apply_pending) {
    scheduled_radio_retry_at = 0;
    scheduled_radio_retry_failures = 0;
  }
  // A cancelled/expired lease releases its timing overrides even if restoring
  // the saved modulation tuple needs another attempt. A replacement TempRadio
  // handoff keeps the old overrides until the new tuple is actually applied.
  if (radio_timing.isTemporary() && !scheduled_temp_radio_started
      && !temp_radio_handoff_pending) {
    setTempRadioTiming(0);
  }
}

bool MyMesh::hasStartedScheduledTempRadio() const {
  return scheduled_temp_radio_started;
}

bool MyMesh::isTempRadioActive() const {
  return temp_radio_applied;
}

bool MyMesh::isTempRadioPending() const {
  if (temp_radio_applied) return false;
  for (const auto& setting : scheduled_radio_settings) {
    if (setting.active && setting.temporary && !setting.started) return true;
  }
  return false;
}

int MyMesh::findFreeScheduledRadioSlot() const {
  for (int i = 0; i < MAX_SCHEDULED_RADIO_SETTINGS; i++) {
    if (!scheduled_radio_settings[i].active) {
      return i;
    }
  }
  return -1;
}

int MyMesh::countScheduledRadioSettings(bool temporary) const {
  int count = 0;
  for (int i = 0; i < MAX_SCHEDULED_RADIO_SETTINGS; i++) {
    const ScheduledRadioSetting& setting = scheduled_radio_settings[i];
    if (setting.active && setting.temporary == temporary) {
      count++;
    }
  }
  return count;
}

int MyMesh::findScheduledRadioSettingByIndex(bool temporary, int wanted) const {
  bool used[MAX_SCHEDULED_RADIO_SETTINGS] = {};
  for (int rank = 1; rank <= wanted; rank++) {
    int best = -1;
    for (int i = 0; i < MAX_SCHEDULED_RADIO_SETTINGS; i++) {
      const ScheduledRadioSetting& setting = scheduled_radio_settings[i];
      if (!setting.active || setting.temporary != temporary || used[i]) {
        continue;
      }
      if (best < 0 || setting.start_time < scheduled_radio_settings[best].start_time
          || (setting.start_time == scheduled_radio_settings[best].start_time && i < best)) {
        best = i;
      }
    }
    if (best < 0) {
      return -1;
    }
    used[best] = true;
    if (rank == wanted) {
      return best;
    }
  }
  return -1;
}

int MyMesh::getScheduledRadioSettingIndex(bool temporary, int slot_idx) const {
  int count = countScheduledRadioSettings(temporary);
  for (int i = 1; i <= count; i++) {
    if (findScheduledRadioSettingByIndex(temporary, i) == slot_idx) {
      return i;
    }
  }
  return -1;
}

bool MyMesh::scheduledRadioConflicts(bool temporary, uint32_t start_time, uint32_t end_time) const {
  for (int i = 0; i < MAX_SCHEDULED_RADIO_SETTINGS; i++) {
    const ScheduledRadioSetting& setting = scheduled_radio_settings[i];
    if (!setting.active) {
      continue;
    }
    if (temporary) {
      if (setting.temporary && start_time < setting.end_time && end_time > setting.start_time) {
        return true;
      }
      if (!setting.temporary && setting.start_time >= start_time && setting.start_time < end_time) {
        return true;
      }
    } else {
      if (!setting.temporary && setting.start_time == start_time) {
        return true;
      }
      if (setting.temporary && start_time >= setting.start_time && start_time < setting.end_time) {
        return true;
      }
    }
  }
  return false;
}

void MyMesh::clearScheduledRadioSetting(int idx, bool restore_if_started) {
  if (idx < 0 || idx >= MAX_SCHEDULED_RADIO_SETTINGS) {
    return;
  }
  bool restore_radio = restore_if_started
      && scheduled_radio_settings[idx].active
      && scheduled_radio_settings[idx].temporary
      && scheduled_radio_settings[idx].started;
  if (!scheduled_radio_settings[idx].temporary) scheduled_radio_save_retry_at = 0;
  scheduled_radio_settings[idx].active = false;
  scheduled_radio_settings[idx].started = false;
  scheduled_radio_settings[idx].hard_end_uptime_millis = 0;
  refreshScheduledRadioState();
  if (scheduled_radio_settings[idx].temporary && temp_radio_handoff_pending
      && countScheduledRadioSettings(true) == 0) {
    temp_radio_handoff_pending = false;
    queueSavedRadioApply();
  }
  if ((restore_radio || saved_radio_apply_pending) && !hasStartedScheduledTempRadio()) {
    queueSavedRadioApply();
  }
}

void MyMesh::formatScheduledRadioDuration(char* dest, size_t dest_len, uint32_t target_time) const {
  uint32_t now = getRTCClock()->getCurrentTime();
  if (target_time <= now) {
    StrHelper::strncpy(dest, "now", dest_len);
    return;
  }

  uint32_t seconds = target_time - now;
  uint32_t days = seconds / 86400;
  seconds %= 86400;
  uint32_t hours = seconds / 3600;
  seconds %= 3600;
  uint32_t minutes = seconds / 60;
  seconds %= 60;

  if (days > 0) {
    snprintf(dest, dest_len, "%lud%luh", (unsigned long)days, (unsigned long)hours);
  } else if (hours > 0) {
    snprintf(dest, dest_len, "%luh%lum", (unsigned long)hours, (unsigned long)minutes);
  } else if (minutes > 0) {
    snprintf(dest, dest_len, "%lum%lus", (unsigned long)minutes, (unsigned long)seconds);
  } else {
    snprintf(dest, dest_len, "%lus", (unsigned long)seconds);
  }
}

void MyMesh::formatRadioParamTuple(char* dest, size_t dest_len, const ScheduledRadioSetting& setting) const {
  char freq[16];
  char bw[16];
  formatFixed3(freq, sizeof(freq), setting.freq);
  StrHelper::strncpy(bw, StrHelper::ftoa3(setting.bw), sizeof(bw));
  mesh::RadioProfiles preview;
  if (_radio->profiles()) preview = *_radio->profiles();
  preview.primary.freq = setting.freq; preview.primary.bw = setting.bw;
  preview.primary.sf = setting.sf; preview.primary.cr = setting.cr;
  preview.primary.preamble = setting.preamble;
  snprintf(dest, dest_len, "%s,%s,%u,%u,%u", freq, bw, (uint32_t)setting.sf, (uint32_t)setting.cr,
           preview.preamble(0, rxPowerSavingPreambleForParams(setting.sf, setting.bw)));
}

void MyMesh::formatScheduledRadioSetting(char* reply, int setting_idx, int display_idx) const {
  const ScheduledRadioSetting& setting = scheduled_radio_settings[setting_idx];
  char params[40];
  char delay[16];
  formatRadioParamTuple(params, sizeof(params), setting);

  if (setting.temporary) {
    if (setting.started) {
      formatScheduledRadioDuration(delay, sizeof(delay), setting.end_time);
      snprintf(reply, 160, "> %d:%s@%lu-%lu active ends in %s",
               display_idx,
               params,
               (unsigned long)setting.start_time,
               (unsigned long)setting.end_time,
               delay);
    } else {
      formatScheduledRadioDuration(delay, sizeof(delay), setting.start_time);
      snprintf(reply, 160, "> %d:%s@%lu-%lu starts in %s",
               display_idx,
               params,
               (unsigned long)setting.start_time,
               (unsigned long)setting.end_time,
               delay);
    }
  } else {
    formatScheduledRadioDuration(delay, sizeof(delay), setting.start_time);
    snprintf(reply, 160, "> %d:%s@%lu in %s",
             display_idx,
             params,
             (unsigned long)setting.start_time,
             delay);
  }
}

void MyMesh::addScheduledRadioParams(bool temporary, float freq, float bw, uint8_t sf, uint8_t cr,
                                     uint32_t start_time, uint32_t end_time, char* reply, uint16_t preamble) {
#if MESH_ENABLE_FLEET_CONTROL
  if (fleet_schedule_pending_) {
    strcpy(reply, "Error: fleet schedule acknowledgement pending"); return;
  }
#endif
  uint32_t now = getRTCClock()->getCurrentTime();
  if (!temporary && !scheduledRadioClockReady()) {
    strcpy(reply, MESH_CLI_REPLY_TEXT("Error: set or sync clock before radioat", "Error: set/sync clock")); return;
  }
  if (!isValidScheduledRadioParams(freq, bw, sf, cr)) {
    strcpy(reply, "Error, invalid radio params");
    return;
  }
  if (start_time <= now) {
    strcpy(reply, MESH_CLI_REPLY_TEXT("Error: start is in the past", "Error: start in past"));
    return;
  }
  if (temporary && end_time <= now) {
    strcpy(reply, MESH_CLI_REPLY_TEXT("Error: end is in the past", "Error: end in past"));
    return;
  }
  if (temporary && end_time <= start_time) {
    strcpy(reply, MESH_CLI_REPLY_TEXT("Error: end must be after start", "Error: end must follow start"));
    return;
  }
  if (countScheduledRadioSettings(temporary) >= MAX_SCHEDULED_RADIO_SETTINGS_PER_TYPE) {
    snprintf(reply, 160, "Error: max %d queued", MAX_SCHEDULED_RADIO_SETTINGS_PER_TYPE);
    return;
  }
  if (scheduledRadioConflicts(temporary, start_time, end_time)) {
    strcpy(reply, "Error: schedule conflict");
    return;
  }

  int slot = findFreeScheduledRadioSlot();
  if (slot < 0) {
    strcpy(reply, "Error: queue full");
    return;
  }

  ScheduledRadioSetting* accepted = &scheduled_radio_settings[slot];
#if MESH_ENABLE_FLEET_CONTROL
  if (fleet_command_) accepted = &fleet_schedule_setting_;
#endif
  accepted->active = true;
  accepted->temporary = temporary;
  accepted->started = false;
  accepted->freq = freq;
  accepted->bw = bw;
  accepted->sf = sf;
  accepted->cr = cr;
  accepted->preamble = preamble;
  accepted->start_time = start_time;
  accepted->end_time = temporary ? end_time : 0;
  const uint64_t current_uptime_millis =
      uptime_millis + uptimeDeltaMillis(millis(), last_millis);
  accepted->hard_end_uptime_millis = temporary
      ? mesh::TempRadioLeaseDeadline::fromEpochEnd(
            current_uptime_millis, now, end_time)
      : 0;
  if (!temporary && !saveScheduledRadioSettings(slot, accepted)) {
    *accepted = {};
    strcpy(reply, MESH_CLI_REPLY_TEXT("Error: radioat save unconfirmed; live queue unchanged", "Error: save unconfirmed")); return;
  }
  // A newly requested schedule must not inherit the backoff of an older radio
  // apply failure, especially when its deadline is sooner than that retry.
  scheduled_radio_retry_at = 0;
  scheduled_radio_retry_failures = 0;
#if MESH_ENABLE_FLEET_CONTROL
  if (fleet_command_) {
    fleet_schedule_slot_ = slot;
    fleet_schedule_pending_ = true;
    fleet_schedule_delivered_ = false;
    fleet_schedule_persisted_ = !temporary;
    fleet_schedule_cancelled_ = false;
    fleet_schedule_delete_all_temp_ = false;
    memset(fleet_schedule_delete_mask_, 0, sizeof(fleet_schedule_delete_mask_));
  }
#endif
  refreshScheduledRadioState();

  char delay[16];
  formatScheduledRadioDuration(delay, sizeof(delay), start_time);
  int accepted_index = getScheduledRadioSettingIndex(temporary, slot);
  if (accepted != &scheduled_radio_settings[slot]) {
    accepted_index = 1;
    for (int i = 0; i < MAX_SCHEDULED_RADIO_SETTINGS; ++i) {
      const auto& previous = scheduled_radio_settings[i];
      if (previous.active && previous.temporary == temporary
          && (previous.start_time < start_time || (previous.start_time == start_time && i < slot)))
        ++accepted_index;
    }
  }
  snprintf(reply, 160, "OK - %s %d in %s",
           temporary ? "tempradioat" : "radioat",
           accepted_index,
           delay);
  if (temporary) {
    char duration[64];
    mesh::RepeaterRadioTiming::formatDuration(duration, sizeof(duration), end_time - start_time);
    const size_t used = strlen(reply);
    snprintf(reply + used, 160 - used, "; for %s", duration);
    appendTempRadioTimingNote(reply, 160, end_time - start_time);
  }
}

void MyMesh::formatScheduledRadioParams(bool temporary, const char* selector, char* reply) {
  if (selectorIsEmpty(selector) || selectorIsAll(selector)) {
    int count = countScheduledRadioSettings(temporary);
    if (count == 0) {
      strcpy(reply, "> -none-");
      return;
    }

    int len = snprintf(reply, 160, "> ");
    for (int display_idx = 1; display_idx <= count && len < 159; display_idx++) {
      int idx = findScheduledRadioSettingByIndex(temporary, display_idx);
      if (idx < 0) {
        break;
      }
      char params[40];
      formatRadioParamTuple(params, sizeof(params), scheduled_radio_settings[idx]);
      int written;
      if (temporary) {
        written = snprintf(&reply[len], 160 - len, "%s%d:%s@%lu-%lu",
                           display_idx == 1 ? "" : " ",
                           display_idx,
                           params,
                           (unsigned long)scheduled_radio_settings[idx].start_time,
                           (unsigned long)scheduled_radio_settings[idx].end_time);
      } else {
        written = snprintf(&reply[len], 160 - len, "%s%d:%s@%lu",
                           display_idx == 1 ? "" : " ",
                           display_idx,
                           params,
                           (unsigned long)scheduled_radio_settings[idx].start_time);
      }
      if (written < 0 || written >= 160 - len) {
        reply[159] = 0;
        break;
      }
      len += written;
    }
    return;
  }

  int wanted = 0;
  if (!parsePositiveSelector(selector, wanted)) {
    strcpy(reply, temporary ? MESH_CLI_REPLY_TEXT("Error, use: get tempradioat [n]", "Error, get tempradioat [n]") : MESH_CLI_REPLY_TEXT("Error, use: get radioat [n]", "Error, get radioat [n]"));
    return;
  }

  int idx = findScheduledRadioSettingByIndex(temporary, wanted);
  if (idx < 0) {
    strcpy(reply, "Error: not found");
    return;
  }
  formatScheduledRadioSetting(reply, idx, wanted);
}

void MyMesh::deleteScheduledRadioParams(bool temporary, const char* selector, char* reply) {
#if MESH_ENABLE_FLEET_CONTROL
  if (fleet_schedule_pending_) {
    strcpy(reply, "Error: fleet schedule acknowledgement pending"); return;
  }
  if (fleet_command_) {
    const bool all = selectorIsEmpty(selector) || selectorIsAll(selector);
    int idx = -1;
    if (!all) {
      int wanted = 0;
      if (!parsePositiveSelector(selector, wanted)) {
        strcpy(reply, temporary ? MESH_CLI_REPLY_TEXT("Error, use: del tempradioat [n]", "Error, del tempradioat [n]") : MESH_CLI_REPLY_TEXT("Error, use: del radioat [n]", "Error, del radioat [n]")); return;
      }
      idx = findScheduledRadioSettingByIndex(temporary, wanted);
      if (idx < 0) { strcpy(reply, "Error: not found"); return; }
    }
    memset(fleet_schedule_delete_mask_, 0, sizeof(fleet_schedule_delete_mask_));
    for (int i = 0; i < MAX_SCHEDULED_RADIO_SETTINGS; ++i) {
      if (scheduled_radio_settings[i].active && scheduled_radio_settings[i].temporary == temporary
          && (all || idx == i)) fleet_schedule_delete_mask_[i / 8] |= uint8_t(1U << (i % 8));
    }
    fleet_schedule_slot_ = -1;
    if (!temporary && !saveScheduledRadioSettings(-1, nullptr, fleet_schedule_delete_mask_)) {
      strcpy(reply, MESH_CLI_REPLY_TEXT("Error: radioat deletion not saved", "Error: save unconfirmed")); return;
    }
    fleet_schedule_delete_all_temp_ = all && temporary;
    fleet_schedule_pending_ = true;
    fleet_schedule_delivered_ = false;
    fleet_schedule_persisted_ = !temporary;
    fleet_schedule_cancelled_ = false;
    strcpy(reply, "OK - schedule deletion after reply");
    return;
  }
#endif
  if (selectorIsEmpty(selector) || selectorIsAll(selector)) {
    if (!temporary) {
      uint8_t deleted[(MAX_SCHEDULED_RADIO_SETTINGS + 7) / 8];
      memset(deleted, 0xff, sizeof(deleted));
      if (!saveScheduledRadioSettings(-1, nullptr, deleted)) {
        strcpy(reply, MESH_CLI_REPLY_TEXT("Error: radioat deletion not saved", "Error: save unconfirmed")); return;
      }
    }
    int deleted = 0;
    bool restore_radio = false;
    for (int i = 0; i < MAX_SCHEDULED_RADIO_SETTINGS; i++) {
      ScheduledRadioSetting& setting = scheduled_radio_settings[i];
      if (setting.active && setting.temporary == temporary) {
        restore_radio = restore_radio || (setting.temporary && setting.started);
        setting.active = false;
        setting.started = false;
        setting.hard_end_uptime_millis = 0;
        deleted++;
      }
    }
    refreshScheduledRadioState();
    if ((restore_radio || saved_radio_apply_pending) && !hasStartedScheduledTempRadio()) {
      queueSavedRadioApply();
    }
    if (temporary && temp_radio_handoff_pending) {
      temp_radio_handoff_pending = false;
      queueSavedRadioApply();
    }
    snprintf(reply, 160, "OK - deleted %d", deleted);
    return;
  }

  int wanted = 0;
  if (!parsePositiveSelector(selector, wanted)) {
    strcpy(reply, temporary ? MESH_CLI_REPLY_TEXT("Error, use: del tempradioat [n]", "Error, del tempradioat [n]") : MESH_CLI_REPLY_TEXT("Error, use: del radioat [n]", "Error, del radioat [n]"));
    return;
  }

  int idx = findScheduledRadioSettingByIndex(temporary, wanted);
  if (idx < 0) {
    strcpy(reply, "Error: not found");
    return;
  }
  if (!temporary) {
    ScheduledRadioSetting removed = {};
    if (!saveScheduledRadioSettings(idx, &removed)) {
      strcpy(reply, MESH_CLI_REPLY_TEXT("Error: radioat deletion not saved", "Error: save unconfirmed")); return;
    }
  }
  clearScheduledRadioSetting(idx, true);
  strcpy(reply, "OK");
}

#if MESH_ENABLE_FLEET_CONTROL
bool MyMesh::getFleetLocation(int32_t& latitude_e6, int32_t& longitude_e6) const {
  return mesh::readFleetLocation(_prefs, sensors, latitude_e6, longitude_e6);
}

void MyMesh::finishFleetReplyMutation(bool delivered) {
  if (!fleet_schedule_pending_) return;
  fleet_schedule_delivered_ = delivered;
  if (!delivered) {
    if (fleet_schedule_persisted_) {
      // Roll back from the main loop, never from Dispatcher completion hooks.
      fleet_schedule_cancelled_ = fleet_schedule_delivered_ = true;
      return;
    }
    fleet_schedule_pending_ = false;
    fleet_schedule_setting_ = {};
    memset(fleet_schedule_delete_mask_, 0, sizeof(fleet_schedule_delete_mask_));
  }
}

void MyMesh::serviceFleetScheduleReply() {
  if (!fleet_schedule_pending_ || !fleet_schedule_delivered_) return;
  if (fleet_schedule_cancelled_) {
    if (scheduled_radio_save_retry_at && !millisHasNowPassed(scheduled_radio_save_retry_at)) return;
    if (!saveScheduledRadioSettings()) {
      scheduled_radio_save_retry_at = futureMillis(60000);
      if (!scheduled_radio_save_retry_at) scheduled_radio_save_retry_at = 1;
      return;
    }
  }
  // Dispatcher completion hooks only mark delivery. All schedule/radio work
  // runs here, with the original UTC endpoints and monotonic lease bound.
  fleet_schedule_pending_ = fleet_schedule_delivered_ = false;
  if (fleet_schedule_cancelled_) {
    // The durable candidate was cancelled before it could become live.
  } else if (fleet_schedule_slot_ >= 0) {
    const uint64_t uptime = uptime_millis + uptimeDeltaMillis(millis(), last_millis);
    const bool expired = fleet_schedule_setting_.temporary
        && (getRTCClock()->getCurrentTime() >= fleet_schedule_setting_.end_time
            || mesh::TempRadioLeaseDeadline::expired(uptime, fleet_schedule_setting_.hard_end_uptime_millis));
    // A local recovery may have reused the slot while this reply was pending.
    if (!expired && !scheduled_radio_settings[fleet_schedule_slot_].active)
      scheduled_radio_settings[fleet_schedule_slot_] = fleet_schedule_setting_;
  } else {
    for (int i = 0; i < MAX_SCHEDULED_RADIO_SETTINGS; ++i) {
      if (fleet_schedule_delete_mask_[i / 8] & uint8_t(1U << (i % 8)))
        clearScheduledRadioSetting(i, true);
    }
    if (fleet_schedule_delete_all_temp_ && temp_radio_handoff_pending) {
      temp_radio_handoff_pending = false;
      queueSavedRadioApply();
    }
  }
  fleet_schedule_setting_ = {};
  fleet_schedule_persisted_ = fleet_schedule_cancelled_ = false;
  memset(fleet_schedule_delete_mask_, 0, sizeof(fleet_schedule_delete_mask_));
  scheduled_radio_retry_at = 0;
  scheduled_radio_retry_failures = 0;
  refreshScheduledRadioState();
}
#endif

void MyMesh::processScheduledRadioSettings(bool tx_gap) {
  if (!_cli.primaryRadioApplyReady()) return;
#if MESH_ENABLE_FLEET_CONTROL
  if (!tx_gap) serviceFleetScheduleReply();
#endif
  const uint64_t current_uptime_millis =
      uptime_millis + uptimeDeltaMillis(millis(), last_millis);
  bool hard_temp_end_due = false;
  for (int i = 0; i < MAX_SCHEDULED_RADIO_SETTINGS; i++) {
    const ScheduledRadioSetting& setting = scheduled_radio_settings[i];
    if (setting.active && setting.temporary
        && mesh::TempRadioLeaseDeadline::expired(
            current_uptime_millis, setting.hard_end_uptime_millis)) {
      hard_temp_end_due = true;
      break;
    }
  }

  if ((temp_radio_reply_barrier.waiting()
#if MESH_ENABLE_FLEET_CONTROL
       || fleet_schedule_pending_
#endif
      ) && !hard_temp_end_due) {
    // A parameterized-TempRadio reply copy is queued or on air. Unlike a
    // fixed RTC delay, this remains correct under CAD, duty throttling, and
    // unrelated queue pressure.  TX completion/failure releases the barrier.
    scheduled_radio_retry_at = futureMillis(RADIO_APPLY_RETRY_INTERVAL_MILLIS);
    return;
  }
  if (hard_temp_end_due) {
    // Expiry is stronger than reply delivery.  This matters when a new
    // immediate TempRadio command arrives while an older temporary tuple is
    // already active: a permanently queued acknowledgement must not preserve
    // that old tuple beyond the newly accepted hard lease.  The late reply can
    // still leave on the restored channel, but it can no longer cause a switch.
    if (!radio_reply_secondary) {
      // Expiring a scheduled lease must not cancel other future temporary
      // entries. The scheduler below retires only the expired entry itself.
      temp_radio_reply_barrier.clear();
      radio_reply_deadline = 0;
    }
  }
  // A radio-apply backoff must not turn into a lease extension.  Bypass it
  // only for an expired temporary window; ordinary starts and permanent
  // changes retain their existing bounded retry behavior.
  if (scheduled_radio_retry_at
      && !millisHasNowPassed(scheduled_radio_retry_at)
      && !hard_temp_end_due
      && !(tx_gap && scheduled_radio_retry_failures == 0)) return;

  const bool schedule_check_due = next_scheduled_radio_time != 0
      && (next_scheduled_radio_check_at == 0
          || millisHasNowPassed(next_scheduled_radio_check_at));
  uint32_t now = 0;
  bool schedule_due = false;
  if (schedule_check_due) {
    now = getRTCClock()->getCurrentTime();
    schedule_due = now >= next_scheduled_radio_time;
    if (!schedule_due || !scheduledRadioClockReady()) refreshScheduledRadioState();
  }
  bool saved_apply_due = saved_radio_apply_pending && !temp_radio_handoff_pending
      && !scheduled_temp_radio_started;
  if (!schedule_due && !saved_apply_due && !hard_temp_end_due) return;

  // Never touch modulation registers while a packet is still on air. Back off
  // this check too; a long packet should not make the scheduler poll every loop.
  if (!tx_gap && hasOutbound()) {
    scheduled_radio_retry_at = futureMillis(RADIO_APPLY_RETRY_INTERVAL_MILLIS);
    return;
  }

  bool apply_failed = false;
  bool saved_params_changed = false;

  if (hard_temp_end_due) {
    // This applies to pending as well as active windows.  A backward wall-clock
    // correction can therefore neither postpone activation into the future nor
    // keep an already-active node on the temporary tuple past the accepted
    // monotonic lease bound.
    for (int i = 0; i < MAX_SCHEDULED_RADIO_SETTINGS; i++) {
      ScheduledRadioSetting& setting = scheduled_radio_settings[i];
      if (setting.active && setting.temporary
          && mesh::TempRadioLeaseDeadline::expired(
              current_uptime_millis, setting.hard_end_uptime_millis)) {
        const bool was_started = setting.started;
        setting.active = false;
        setting.started = false;
        setting.hard_end_uptime_millis = 0;
        if (was_started || temp_radio_handoff_pending) {
          temp_radio_handoff_pending = false;
          queueSavedRadioApply();
        }
      }
    }
  }

  while (schedule_due
#if MESH_ENABLE_FLEET_CONTROL
      && !fleet_schedule_pending_
#endif
      && (!scheduled_radio_save_retry_at || millisHasNowPassed(scheduled_radio_save_retry_at))) {
    int due_idx = -1;
    for (int i = 0; i < MAX_SCHEDULED_RADIO_SETTINGS; i++) {
      const ScheduledRadioSetting& setting = scheduled_radio_settings[i];
      if (!setting.active || setting.temporary || now < setting.start_time
          || !scheduledRadioClockReady()) {
        continue;
      }
      if (due_idx < 0 || setting.start_time < scheduled_radio_settings[due_idx].start_time
          || (setting.start_time == scheduled_radio_settings[due_idx].start_time && i < due_idx)) {
        due_idx = i;
      }
    }
    if (due_idx < 0) {
      break;
    }

    ScheduledRadioSetting& setting = scheduled_radio_settings[due_idx];
    if (!_cli.savePrimaryRadioParams(setting.freq, setting.bw, setting.sf,
                                     setting.cr, setting.preamble)) {
      scheduled_radio_save_retry_at = futureMillis(60000);
      if (!scheduled_radio_save_retry_at) scheduled_radio_save_retry_at = 1;
      break;
    }
    scheduled_radio_save_retry_at = 0;
    setting.active = false;
    setting.started = false;
    saved_params_changed = true;
    if (!saveScheduledRadioSettings()) {
      setting.active = true;
      scheduled_radio_save_retry_at = futureMillis(60000);
      if (!scheduled_radio_save_retry_at) scheduled_radio_save_retry_at = 1;
      break;
    }
  }

  if (saved_params_changed) {
    // Only move the live radio after the complete tuple has committed. Failed
    // entries remain queued and retain their previous durable configuration.
    queueSavedRadioApply();
  }

  if (schedule_due) {
    for (int i = 0; i < MAX_SCHEDULED_RADIO_SETTINGS; i++) {
      ScheduledRadioSetting& setting = scheduled_radio_settings[i];
      if (setting.active && setting.temporary && setting.started && now >= setting.end_time) {
        setting.active = false;
        setting.started = false;
        setting.hard_end_uptime_millis = 0;
        queueSavedRadioApply();
      }
    }

    for (int i = 0; i < MAX_SCHEDULED_RADIO_SETTINGS; i++) {
      ScheduledRadioSetting& setting = scheduled_radio_settings[i];
      if (setting.active && setting.temporary && !setting.started && now >= setting.start_time) {
        if (now >= setting.end_time) {
          setting.active = false;
          setting.hard_end_uptime_millis = 0;
          if (temp_radio_handoff_pending) {
            temp_radio_handoff_pending = false;
            queueSavedRadioApply();
          }
        } else if (applyRadioParams(setting.freq, setting.bw, setting.sf, setting.cr, setting.preamble, true)) {
          setting.started = true;
          temp_radio_applied = true;
          temp_radio_handoff_pending = false;
          setTempRadioTiming(setting.end_time - setting.start_time);
        } else {
          // setParams() can fail after changing only part of the modulation
          // tuple. Restore the saved tuple if this temporary window expires
          // before a later retry succeeds.
          saved_radio_apply_pending = true;
          apply_failed = true;
          break;
        }
      }
    }
  }

  refreshScheduledRadioState();
  if (saved_radio_apply_pending && !temp_radio_handoff_pending
      && !scheduled_temp_radio_started && !apply_failed) {
    if (applySavedRadioParams()) {
      saved_radio_apply_pending = false;
#if MESH_ENABLE_FHSS
      // A completed TempRadio can resume a hop plan with different BW/SF/CR.
      refreshHoppingParams();
#endif
      temp_radio_applied = false;
      if (radio_timing.isTemporary()) setTempRadioTiming(0);
    } else {
      apply_failed = true;
    }
  }
  if (apply_failed) {
    scheduled_radio_retry_at = futureMillis(nextRadioApplyRetryDelay(scheduled_radio_retry_failures));
  } else {
    scheduled_radio_retry_at = 0;
    scheduled_radio_retry_failures = 0;
  }
}

bool MyMesh::isMillisTimerDue(unsigned long timestamp) const {
  return timestamp && millisHasNowPassed(timestamp);
}

bool MyMesh::hasScheduledRadioWorkDue() const {
  const uint64_t current_uptime_millis =
      uptime_millis + uptimeDeltaMillis(millis(), last_millis);
  for (int i = 0; i < MAX_SCHEDULED_RADIO_SETTINGS; i++) {
    const ScheduledRadioSetting& setting = scheduled_radio_settings[i];
    if (setting.active && setting.temporary
        && mesh::TempRadioLeaseDeadline::expired(
            current_uptime_millis, setting.hard_end_uptime_millis)) return true;
  }
  // The monotonic lease end above is authoritative even while an ordinary
  // radio-apply retry is backed off.  Checking the retry first could let the
  // power manager sleep through the hard end and extend TempRadio by up to a
  // complete retry interval.
  if (scheduled_radio_retry_at && !millisHasNowPassed(scheduled_radio_retry_at)) return false;
  if (saved_radio_apply_pending && !temp_radio_handoff_pending
      && !scheduled_temp_radio_started) return true;
  return next_scheduled_radio_time != 0
      && (next_scheduled_radio_check_at == 0
          || millisHasNowPassed(next_scheduled_radio_check_at));
}

uint32_t MyMesh::limitSleepToMillisTimer(unsigned long timestamp, uint32_t sleep_ms) const {
  if (!timestamp || sleep_ms == 0) {
    return sleep_ms;
  }
  const uint32_t now = millis();
  if ((int32_t)(now - (uint32_t)timestamp) >= 0) {
    return 0;
  }
  const uint32_t remaining_ms = (uint32_t)timestamp - now;
  return remaining_ms < sleep_ms ? remaining_ms : sleep_ms;
}

uint32_t MyMesh::limitSleepToScheduledRadioWork(uint32_t sleep_ms) const {
  sleep_ms = limitSleepToMillisTimer(next_scheduled_radio_check_at, sleep_ms);
  const uint64_t current_uptime_millis =
      uptime_millis + uptimeDeltaMillis(millis(), last_millis);
  for (int i = 0; i < MAX_SCHEDULED_RADIO_SETTINGS; i++) {
    const ScheduledRadioSetting& setting = scheduled_radio_settings[i];
    if (!setting.active || !setting.temporary) continue;
    const uint32_t hard_end_ms =
        mesh::TempRadioLeaseDeadline::millisecondsUntil(
            current_uptime_millis, setting.hard_end_uptime_millis);
    if (hard_end_ms < sleep_ms) sleep_ms = hard_end_ms;
  }
  if (scheduled_radio_retry_at && !millisHasNowPassed(scheduled_radio_retry_at)) {
    sleep_ms = limitSleepToMillisTimer(scheduled_radio_retry_at, sleep_ms);
  }
  return sleep_ms;
}

uint32_t MyMesh::getPowerSaveSleepSeconds(uint32_t max_secs) const {
  return mesh::power::powerSaveSleepSeconds(getPowerSaveSleepMilliseconds(
      mesh::power::secondsToSleepMilliseconds(max_secs)));
}

uint32_t MyMesh::getPowerSaveSleepMilliseconds(uint32_t max_ms, bool allow_rs232_cpu_idle) const {
#if MESH_ENABLE_FHSS
  if (_radio->profiles() && _radio->profiles()->hoppingActive()) return 0;
#endif
  using mesh::powerdiag::mask;
  using mesh::powerdiag::Reason;
  const mesh::powerdiag::Mask pending = max_ms ? pendingWorkReason(allow_rs232_cpu_idle) : mask(Reason::NoWake);
  if (pending) {
    if (mesh::powerdiag::enabled()) mesh::powerdiag::decision(pending, millis());
    return 0;
  }

  mesh::powerdiag::Mask blocked = 0;
  uint32_t sleep_ms = max_ms;
  uint32_t queue_delay_ms;
  if (getNextQueueWakeDelay(queue_delay_ms)) {
    if (queue_delay_ms < sleep_ms) sleep_ms = queue_delay_ms;
    if (queue_delay_ms == 0) blocked |= mask(Reason::Queue);
  }
  uint32_t retry_delay_ms;
  if (getNextRetryWakeDelay(retry_delay_ms)) {
    if (retry_delay_ms < sleep_ms) sleep_ms = retry_delay_ms;
    if (retry_delay_ms == 0) blocked |= mask(Reason::Retry);
  }
  const uint32_t before_scheduled = sleep_ms;
  sleep_ms = limitSleepToMillisTimer(next_flood_advert, sleep_ms);
  sleep_ms = limitSleepToMillisTimer(radio2_flood_advert.sleepDeadline(radio2FloodAdvertEligible()), sleep_ms);
  sleep_ms = limitSleepToMillisTimer(next_local_advert, sleep_ms);
  sleep_ms = limitSleepToMillisTimer(dirty_contacts_expiry, sleep_ms);
  sleep_ms = limitSleepToMillisTimer(next_recent_repeater_sweep, sleep_ms);
  if (_prefs.battery_alert_enabled) {
    sleep_ms = limitSleepToMillisTimer(next_battery_alert_check, sleep_ms);
  }
  sleep_ms = limitSleepToScheduledRadioWork(sleep_ms);
#if MESH_ENABLE_MESHTEXT_REPEATER
  if (mt_relay_pending_.length && !mt_relay_queued_)
    sleep_ms = limitSleepToMillisTimer(mt_relay_pending_.due, sleep_ms);
#endif
  if (before_scheduled > 0 && sleep_ms == 0) blocked |= mask(Reason::Scheduled);
#if defined(WITH_RS232_BRIDGE)
  if (bridge && rs232BridgeEnabled()) {
    // Preserve the exact rendezvous deadline; the board selects timed sleep
    // or interrupt idle without rounding away its sub-second remainder.
    const uint32_t bridge_sleep_ms = bridge->powerWakeDelayMs(millis());
    if (bridge_sleep_ms < sleep_ms) sleep_ms = bridge_sleep_ms;
    if (bridge_sleep_ms == 0) blocked |= mask(Reason::BridgeWake);
  }
#endif
  if (blocked && mesh::powerdiag::enabled()) mesh::powerdiag::decision(blocked, millis());
  return sleep_ms;
}

#if defined(NRF52_PLATFORM)
bool MyMesh::tryApplyIdleTempRadioParams(float freq, float bw, uint8_t sf, uint8_t cr, int timeout_mins, uint16_t preamble) {
  // This check and the insertion below run together in the mesh command loop.
  // In particular, applyTempRadioParams ordinarily cancels existing leases.
  if (temp_radio_applied || temp_radio_handoff_pending || saved_radio_apply_pending ||
      temp_radio_reply_barrier.waiting() || _cli.hasPendingRadioSettings() ||
      !_cli.radioProfiles().secondaryRuntimeAvailable() ||
      hasPendingOtaApply() || _ota_update_at != 0) return false;
#if MESH_ENABLE_FLEET_CONTROL
  if (fleet_schedule_pending_) return false;
#endif
#if defined(ENABLE_OTA)
  const auto* ota = mesh::ota::ota_context_if_active();
  if (ota && ota->manager.fetchState() != mesh::ota::OtaManager::IDLE) return false;
#endif
  for (const auto& setting : scheduled_radio_settings) if (setting.active) return false;
  if (findFreeScheduledRadioSlot() < 0 || !_radio || !_radio->profiles() || _radio->profiles()->enabled()) return false;
  // Do not move a target from a different permanent channel after the browser's
  // earlier read; tolerate only representation rounding at CLI precision.
  const float fd = _prefs.freq - freq, bd = _prefs.bw - bw;
  if (fd < -0.0005f || fd > 0.0005f || bd < -0.001f || bd > 0.001f ||
      _prefs.sf != sf || _prefs.cr != cr) return false;
  applyTempRadioParams(freq, bw, sf, cr, timeout_mins, preamble);
  return true;
}

#endif

void MyMesh::applyTempRadioParams(float freq, float bw, uint8_t sf, uint8_t cr, int timeout_mins, uint16_t preamble) {
#if MESH_ENABLE_FLEET_CONTROL
  // Direct administration supersedes an earlier unconfirmed fleet intent.
  finishFleetReplyMutation(false);
#endif
  ++primary_radio_mutation_generation;
  primary_radio_mutation_starts_temp = true;
  if (_cli.radioProfiles().hasReplyMutation()) {
    _cli.radioProfiles().finishReplyMutation(false);
    radio_reply_secondary = false;
  }
  // A newer TempRadio command supersedes the reply barrier belonging to the
  // old schedule. processDeferredCliCommand() arms the new exact reply after
  // it has been composed and successfully queued.
  temp_radio_reply_barrier.clear();
  scheduled_radio_retry_at = 0;
  scheduled_radio_retry_failures = 0;
  bool cancelled_started_temp = false;
  for (int i = 0; i < MAX_SCHEDULED_RADIO_SETTINGS; i++) {
    if (scheduled_radio_settings[i].active && scheduled_radio_settings[i].temporary) {
      cancelled_started_temp = cancelled_started_temp || scheduled_radio_settings[i].started;
      scheduled_radio_settings[i].active = false;
      scheduled_radio_settings[i].started = false;
      scheduled_radio_settings[i].hard_end_uptime_millis = 0;
    }
  }
  if (cancelled_started_temp) {
    // Keep the currently-active channel long enough for the CLI reply and use
    // the new temporary entry as an explicit handoff. If that entry expires or
    // is deleted before applying, the scheduler restores saved parameters.
    temp_radio_handoff_pending = true;
  }

  int slot = findFreeScheduledRadioSlot();
  if (slot < 0) {
    if (temp_radio_handoff_pending) {
      temp_radio_handoff_pending = false;
      queueSavedRadioApply();
    }
    refreshScheduledRadioState();
    return;
  }

  uint32_t start_time = getRTCClock()->getCurrentTime() + 2; // give CLI reply time to be sent first
  scheduled_radio_settings[slot].active = true;
  scheduled_radio_settings[slot].temporary = true;
  scheduled_radio_settings[slot].started = false;
  scheduled_radio_settings[slot].freq = freq;
  scheduled_radio_settings[slot].bw = bw;
  scheduled_radio_settings[slot].sf = sf;
  scheduled_radio_settings[slot].cr = cr;
  scheduled_radio_settings[slot].preamble = preamble;
  scheduled_radio_settings[slot].start_time = start_time;
  scheduled_radio_settings[slot].end_time = start_time + ((uint32_t)timeout_mins * 60);
  const uint64_t current_uptime_millis =
      uptime_millis + uptimeDeltaMillis(millis(), last_millis);
  scheduled_radio_settings[slot].hard_end_uptime_millis =
      mesh::TempRadioLeaseDeadline::fromEpochEnd(
          current_uptime_millis, getRTCClock()->getCurrentTime(),
          scheduled_radio_settings[slot].end_time);
  refreshScheduledRadioState();
}

bool MyMesh::scheduleNormalRadio() {
#if MESH_ENABLE_FLEET_CONTROL
  finishFleetReplyMutation(false);
#endif
  ++primary_radio_mutation_generation;
  if (_cli.radioProfiles().hasReplyMutation()) {
    _cli.radioProfiles().finishReplyMutation(false);
    radio_reply_secondary = false;
  }
  // Cancel every pending/active temporary entry, but leave permanent radioat
  // changes intact. The saved apply waits for the CLI reply to leave the
  // outbound queue before changing modulation parameters.
  temp_radio_reply_barrier.clear();
  for (int i = 0; i < MAX_SCHEDULED_RADIO_SETTINGS; i++) {
    if (!scheduled_radio_settings[i].temporary) continue;
    scheduled_radio_settings[i].active = false;
    scheduled_radio_settings[i].started = false;
    scheduled_radio_settings[i].hard_end_uptime_millis = 0;
  }
  temp_radio_handoff_pending = false;
  refreshScheduledRadioState();
  queueSavedRadioApply();
  return true;
}

bool MyMesh::formatFileSystem() {
#if defined(WITH_WEBCONFIG) || defined(ETHERNET_ENABLED)
  _local_cli_output.cancel();
#endif
#if defined(NRF52_PLATFORM) || defined(STM32_PLATFORM)
#if defined(NRF52_PLATFORM) && defined(ENABLE_OTA)
  if (!mesh::storage::bootStorageEmpty(&InternalFS)) return false;
#endif
  return InternalFS.format();
#elif defined(RP2040_PLATFORM)
  return LittleFS.format();
#elif defined(ESP32)
  return SPIFFS.format();
#else
#error "need to implement file system erase"
  return false;
#endif
}

void MyMesh::sendSelfAdvertisement(int delay_millis, bool flood) {
  // Keep signing outside command handlers and other callers. This is a second
  // stack boundary in addition to deferred remote-command dispatch.
  pending_self_advert_delay = delay_millis > 0 ? (uint32_t)delay_millis : 0;
  pending_self_advert_flood = flood;
  pending_self_advert = true;
}

void MyMesh::sendSelfAdvertisementNow(uint32_t delay_millis, bool flood) {
  mesh::Packet *pkt = createSelfAdvert();
  if (pkt) {
    if (flood) {
      sendFloodScoped(default_scope, pkt, delay_millis, _prefs.path_hash_mode + 1);
    } else {
      sendZeroHop(pkt, delay_millis);
    }
  } else {
    MESH_DEBUG_PRINTLN("ERROR: unable to create advertisement packet!");
  }
}

#if defined(MESH_ESPNOW_TXSYNC_LAB)
bool MyMesh::sendBenchRawProbe(uint32_t length) {
  uint8_t payload[sizeof(mesh::Packet::payload)] = {};
  if (length < PUB_KEY_SIZE + sizeof(uint32_t) || length > sizeof(payload)) return false;
  memcpy(payload, self_id.pub_key, PUB_KEY_SIZE);
  const uint32_t nonce = micros();
  memcpy(payload + PUB_KEY_SIZE, &nonce, sizeof(nonce));
  auto* packet = createRawData(payload, length);
  if (!packet) return false;
  sendZeroHop(packet, 0U);
  return true;
}
#endif

void MyMesh::updateAdvertTimer() {
  const uint32_t minutes = radio_timing.localAdvertMinutes((uint32_t)_prefs.advert_interval * 2);
  if (minutes > 0) {
    next_local_advert = futureMillis(minutes * 60UL * 1000UL);
  } else {
    next_local_advert = 0; // stop the timer
  }
}

void MyMesh::updateFloodAdvertTimer() {
  const uint32_t hours = radio_timing.floodAdvertHours(_prefs.flood_advert_interval);
  if (hours > 0) {
    next_flood_advert = futureMillis(hours * mesh::RepeaterRadioTiming::HOUR_MS);
  } else {
    next_flood_advert = 0; // stop the timer
  }
  radio2_flood_advert.schedule(millis(), hours * mesh::RepeaterRadioTiming::HOUR_MS,
                               radio2FloodAdvertEligible());
}

bool MyMesh::radio2FloodAdvertEligible() const {
  return !_prefs.radio2_flood_advert_disabled && mesh::radio2FloodAdvertEligible(_radio->profiles());
}

#if MESH_ENABLE_PACKET_FILE_LOGGING
void MyMesh::dumpLogFile() {
#if defined(WITH_WEBCONFIG) || defined(ETHERNET_ENABLED)
  if (_command_output) {
    _local_cli_output.startFile(*_command_output,
                                mesh::openFileRead(_fs, PACKET_LOG_FILE));
    return;
  }
#endif
#if MESH_USB_CONSOLE_COOPERATIVE
  if (hasPendingSerialOutput()) {
    mesh::usbConsolePort().printf("Err - USB output busy\r\n");
    return;
  }
  serial_log_dump = mesh::openFileRead(_fs, PACKET_LOG_FILE);
  serial_log_active = static_cast<bool>(serial_log_dump);
  serial_log_remaining = serial_log_active ? serial_log_dump.size() : 0;
  serial_log_pending_size = 0;
  serial_log_eof_pending = true;
  serial_log_skip_line = false;
#else
  File f = mesh::openFileRead(_fs, PACKET_LOG_FILE);
  if (f) {
    while (f.available()) {
      int c = f.read();
      if (c < 0) break;
      mesh::usbConsolePort().print((char)c);
    }
    f.close();
  }
#endif
}
#else
void MyMesh::dumpLogFile() { }
#endif

bool MyMesh::handleDiscoveryResponseCommand(const char* command, char* reply, size_t capacity) {
  const bool get = strncmp(command, "get ", 4) == 0;
  const bool set = strncmp(command, "set ", 4) == 0;
  if (!get && !set) return false;
  const char* name = command + 4;
  const char* setting;
  uint8_t flag;
  if (strncmp(name, "discovery.node.responses", 24) == 0) {
    setting = "discovery.node.responses";
    flag = mesh::discovery::NODE_RESPONSES;
  } else if (strncmp(name, "discovery.region.responses", 26) == 0) {
    setting = "discovery.region.responses";
    flag = mesh::discovery::REGION_RESPONSES;
  } else {
    return false;
  }
  const char* value = name + strlen(setting);
  if (*value && *value != ' ' && *value != '\t') return false;
  while (*value == ' ' || *value == '\t') ++value;
  if ((get && *value) || (set && strcmp(value, "on") && strcmp(value, "off"))) {
    snprintf(reply, capacity, "Err - use get %s or set %s on|off", setting, setting);
  } else if (get) {
    snprintf(reply, capacity, "> %s", (_prefs.discovery_responses & flag) ? "on" : "off");
  } else {
    const uint8_t previous = _prefs.discovery_responses;
    if (strcmp(value, "on") == 0) _prefs.discovery_responses |= flag;
    else _prefs.discovery_responses &= ~flag;
    if (_cli.saveCommonPrefs()) {
      snprintf(reply, capacity, "OK - %s %s", setting, value);
    } else {
      _prefs.discovery_responses = previous;
      snprintf(reply, capacity, "Err - save unconfirmed; reboot may differ");
    }
  }
  return true;
}

bool MyMesh::handleGuestCommand(const char* command, char* reply, size_t capacity) {
  const bool get = strncmp(command, "get guest", 9) == 0;
  const bool set = strncmp(command, "set guest", 9) == 0;
  if ((!get && !set) || (command[9] && command[9] != ' ' && command[9] != '\t')) return false;
  const char* value = command + 9;
  while (*value == ' ' || *value == '\t') ++value;
  if ((get && *value) || (set && strcmp(value, "on") && strcmp(value, "off"))) {
    snprintf(reply, capacity, MESH_CLI_REPLY_TEXT("Err - use get guest or set guest on|off", "Err - get guest / set guest on|off"));
  } else if (get) {
    snprintf(reply, capacity, "> %s%s", guest_login.enabled() ? "on" : "off",
        guest_login.healthy() ? "" : " (settings unavailable)");
  } else {
    const bool saved = guest_login.setEnabled(strcmp(value, "on") == 0);
    if (!guest_login.enabled()) acl.removeGuestClients();
    if (saved) snprintf(reply, capacity, "OK - guest %s", guest_login.enabled() ? "on" : "off");
    else snprintf(reply, capacity, "Err - guest setting save unconfirmed; reboot may differ");
  }
  return true;
}

void MyMesh::printAclSerial() {
#if MESH_USB_CONSOLE_COOPERATIVE
  if (hasPendingSerialOutput()) {
    mesh::usbConsolePort().printf("Err - USB output busy\r\n");
    return;
  }
  // Reuse the bounded file-output buffer. Command admission prevents overlapping
  // USB jobs, and session reset cancels the retained row before a new host reads.
  serial_acl_next = 0;
  serial_acl_count = acl.getNumClients();
  serial_acl_header = true;
  serial_log_pending_size = 0;
#else
  mesh::usbConsolePort().printf("ACL:\r\n");
  for (int i = 0; i < acl.getNumClients(); i++) {
    auto c = acl.getClientByIdx(i);
    if (c->permissions == 0) continue;
    char public_key[PUB_KEY_SIZE * 2 + 1];
    mesh::Utils::toHex(public_key, c->id.pub_key, PUB_KEY_SIZE);
    mesh::usbConsolePort().printf("%02X %s\n", c->permissions, public_key);
  }
#endif
}

#if MESH_USB_CONSOLE_COOPERATIVE
bool MyMesh::hasPendingSerialOutput() const {
  return
#if MESH_ENABLE_PACKET_FILE_LOGGING
      serial_log_active || serial_log_eof_pending ||
#endif
      serial_recent_next >= 0
      || serial_acl_next >= 0;
}

void MyMesh::cancelPendingSerialOutput() {
#if MESH_ENABLE_PACKET_FILE_LOGGING
  if (serial_log_active) serial_log_dump.close();
  serial_log_active = false;
  serial_log_eof_pending = false;
  serial_log_skip_line = false;
  serial_log_remaining = 0;
#endif
  serial_log_pending_size = 0;
  serial_acl_next = -1;
  serial_acl_count = 0;
  serial_acl_header = false;
  serial_recent_next = -1;
  serial_recent_count = 0;
  serial_recent_header = false;
  serial_recent_has_cursor = false;
  serial_recent_cursor_index = -1;
}

void MyMesh::servicePendingSerialOutput() {
  Stream& console = mesh::usbConsolePort();
  const auto write_pending = [&]() {
    const int available = console.availableForWrite();
    if (available <= 0 || serial_log_pending_size == 0) return;
    // A low-memory HWCDC setup can have a 256/512-byte ring. Never require a
    // whole 640-byte stored line to fit that ring: retain and retry its suffix.
    const size_t attempt = serial_log_pending_size < static_cast<size_t>(available)
        ? serial_log_pending_size : static_cast<size_t>(available);
    size_t written = console.write(
        reinterpret_cast<const uint8_t*>(serial_log_pending), attempt);
    if (written > attempt) written = attempt;
    serial_log_pending_size -= written;
    if (written > 0 && serial_log_pending_size > 0) {
      memmove(serial_log_pending, serial_log_pending + written, serial_log_pending_size);
    }
  };

  if (serial_acl_next >= 0) {
    if (serial_log_pending_size == 0) {
      if (serial_acl_header) {
        static const char header[] = "ACL:\r\n";
        memcpy(serial_log_pending, header, sizeof(header) - 1);
        serial_log_pending_size = sizeof(header) - 1;
        serial_acl_header = false;
      } else {
        // At most one row per pass; deleted entries can be skipped without
        // allocating a table-sized response or waiting for USB FIFO space.
        while (serial_acl_next < serial_acl_count
            && serial_acl_next < acl.getNumClients()) {
          auto* client = acl.getClientByIdx(serial_acl_next++);
          if (!client->permissions) continue;
          char key[PUB_KEY_SIZE * 2 + 1];
          mesh::Utils::toHex(key, client->id.pub_key, PUB_KEY_SIZE);
          serial_log_pending_size = snprintf(serial_log_pending,
              sizeof(serial_log_pending), "%02X %s\n", client->permissions, key);
          break;
        }
        if (serial_log_pending_size == 0) {
          serial_acl_next = -1;
          return;
        }
      }
    }
    write_pending();
    return;
  }

  if (serial_recent_next >= 0) {
    if (serial_log_pending_size == 0) {
      char record[64];
      int length = 0;
      int next_index = -1;
      if (serial_recent_header) {
        length = snprintf(record, sizeof(record), "Recent repeaters (%d):\n",
                          serial_recent_count);
      } else if (serial_recent_count == 0) {
        length = snprintf(record, sizeof(record), "-none-\r\n");
      } else if (serial_recent_next < serial_recent_count) {
        const auto* tables = static_cast<const SimpleMeshTables*>(getTables());
        const auto* info = tables ? tables->getNextRecentRepeaterBySortKey(
            serial_recent_has_cursor ? &serial_recent_cursor : nullptr,
            serial_recent_cursor_index, next_index) : nullptr;
        if (info == nullptr) {
          serial_recent_next = -1;
          return;
        }
        char prefix[MAX_ROUTE_HASH_BYTES * 2 + 1];
        char snr[12];
        alignas(uint32_t) uint8_t recorded_prefix[MAX_ROUTE_HASH_BYTES];
        SimpleMeshTables::copyRecentRepeaterPrefix(recorded_prefix, *info);
        mesh::Utils::toHex(prefix, recorded_prefix, info->prefix_len);
        formatLocalSnrX4(snr, sizeof(snr), info->snr_x4);
        length = snprintf(record, sizeof(record), "%s,%s%s\n", prefix,
                          snr[0] == '-' ? "" : " ", snr);
        // Snapshot the row before a short write. Its next pass must retry only
        // the retained suffix, even if the live recent-repeater table changes.
        SimpleMeshTables::copyRecentRepeaterInfo(serial_recent_cursor, *info);
        serial_recent_cursor_index = next_index;
        serial_recent_has_cursor = true;
      } else {
        serial_recent_next = -1;
        return;
      }
      // One bounded row per pass. HWCDC can return a short write even after a
      // capacity preflight because another diagnostic task shares its TX ring.
      if (length <= 0 || static_cast<size_t>(length) >= sizeof(record)) {
        serial_recent_next = -1;
        return;
      }
      memcpy(serial_log_pending, record, length);
      serial_log_pending_size = static_cast<size_t>(length);
    }
    write_pending();
    if (serial_log_pending_size != 0) return;
    if (serial_recent_header) {
      serial_recent_header = false;
    } else {
      if (serial_recent_count == 0 || ++serial_recent_next >= serial_recent_count) {
        serial_recent_next = -1;
      }
    }
    return;
  }
#if MESH_ENABLE_PACKET_FILE_LOGGING
  if (!serial_log_active) {
    // CommonCLI's synchronous EOF is suppressed until the queued dump ends.
    static const char eof[] = "  ->    EOF\r\n";
    if (serial_log_eof_pending) {
      if (serial_log_pending_size == 0) {
        memcpy(serial_log_pending, eof, sizeof(eof) - 1);
        serial_log_pending_size = sizeof(eof) - 1;
      }
      write_pending();
      if (serial_log_pending_size == 0) serial_log_eof_pending = false;
    }
    return;
  }

  // Read at most one bounded record per mesh pass. Snapshotting the original
  // file size prevents a busy radio's newly appended log from extending this
  // command forever. A retained suffix survives temporary USB backpressure.
  if (serial_log_skip_line) {
    // Do not split a malformed overlong stored line around live packet logs.
    // Skip it in bounded passes and substitute one explicit complete record.
    size_t budget = sizeof(serial_log_pending);
    while (budget-- > 0 && serial_log_remaining > 0) {
      const int value = serial_log_dump.read();
      if (value < 0) {
        serial_log_remaining = 0;
        break;
      }
      --serial_log_remaining;
      if (value == '\n') {
        serial_log_skip_line = false;
        break;
      }
    }
    if (serial_log_remaining == 0) serial_log_skip_line = false;
    if (serial_log_skip_line) return;
    static const char omitted[] = "[USB log line omitted: exceeds 640 bytes]\r\n";
    memcpy(serial_log_pending, omitted, sizeof(omitted) - 1);
    serial_log_pending_size = sizeof(omitted) - 1;
  } else if (serial_log_pending_size == 0) {
    while (serial_log_remaining > 0
        && serial_log_pending_size < sizeof(serial_log_pending)) {
      const int value = serial_log_dump.read();
      if (value < 0) {
        serial_log_remaining = 0;
        break;
      }
      --serial_log_remaining;
      serial_log_pending[serial_log_pending_size++] = static_cast<char>(value);
      if (value == '\n') break;
    }
    if (serial_log_pending_size == sizeof(serial_log_pending)
        && serial_log_pending[serial_log_pending_size - 1] != '\n') {
      serial_log_pending_size = 0;
      serial_log_skip_line = true;
      return;
    }
    if (serial_log_remaining == 0 && serial_log_pending_size > 0
        && serial_log_pending[serial_log_pending_size - 1] != '\n') {
      serial_log_pending[serial_log_pending_size++] = '\n';
    }
  }
  write_pending();
  if (serial_log_remaining == 0 && serial_log_pending_size == 0) {
    serial_log_dump.close();
    serial_log_active = false;
  }
#endif
}
#endif


bool MyMesh::setTxPower(int8_t power_dbm) {
  return radio_driver.setTxPower(power_dbm);
}

mesh::RadioParamApplyResult MyMesh::trySetTxPower(int8_t power_dbm) {
  return radio_driver.trySetTxPower(power_dbm);
}

#if defined(MESH_HIL_TX_FREQ_MHZ)
bool MyMesh::isTxPowerApplied(int8_t power_dbm) const {
  return radio_driver.isTxPowerApplied(power_dbm);
}
#endif

bool MyMesh::setRxPowerSaving(bool enable, uint32_t rx_us, uint32_t sleep_us) {
  bool ok = radio_driver.setRxPowerSaving(enable, rx_us, sleep_us);
  MESH_DEBUG_PRINTLN("RX Power Saving: %s (%lu/%lu us)%s",
                     enable ? "Enabled" : "Disabled",
                     (unsigned long)rx_us,
                     (unsigned long)sleep_us,
                     ok ? "" : " unsupported");
  return ok;
}

bool MyMesh::supportsRxPowerSaving() const {
  return radio_driver.supportsRxPowerSaving();
}

mesh::RadioParamApplyResult MyMesh::trySetRxPowerSaving(bool enable, uint32_t rx_us, uint32_t sleep_us) {
  return radio_driver.trySetRxPowerSaving(enable, rx_us, sleep_us);
}

bool MyMesh::supportsRxPowerSavingRfRxDisable() const {
  return radio_driver.supportsRxPowerSavingRfRxDisable();
}

bool MyMesh::setRxPowerSavingRfRxDisabled(bool disabled) {
  bool ok = radio_driver.setRxPowerSavingRfRxDisabled(disabled);
  MESH_DEBUG_PRINTLN("RX Power Saving RF_RX control: %s, %s",
                     disabled ? "disabled" : "enabled",
                     ok ? "accepted" : "unsupported");
  return ok;
}

bool MyMesh::isRxPowerSavingRfRxDisabled() const {
  return radio_driver.isRxPowerSavingRfRxDisabled();
}

mesh::RadioParamApplyResult MyMesh::trySetRxPowerSavingRfRxDisabled(bool disabled) {
  return radio_driver.trySetRxPowerSavingRfRxDisabled(disabled);
}

void MyMesh::getRxPsWatchdogCounts(uint32_t* soft, uint32_t* hard) {
  *soft = radio_driver.getRxPsWatchdogSoftCount();
  *hard = radio_driver.getRxPsWatchdogHardCount();
}

bool MyMesh::setRxBoostedGain(bool enable) {
  return radio_driver.setRxBoostedGainMode(enable);
}

bool MyMesh::supportsRxBoostedGain() const {
  return radio_driver.supportsRxBoostedGainMode();
}

mesh::RadioParamApplyResult MyMesh::trySetRxBoostedGain(bool enable) {
  return radio_driver.trySetRxBoostedGainMode(enable);
}

#if defined(USE_LR2021)
bool MyMesh::configSideDetectors(const uint8_t sideDetSFs[], uint8_t num, float bw) {
  return radio_driver.configSideDetectors(sideDetSFs, num, bw);
}

mesh::RadioParamApplyResult MyMesh::tryConfigSideDetectors(const uint8_t sideDetSFs[], uint8_t num, float bw) {
  return radio_driver.tryConfigSideDetectors(sideDetSFs, num, bw);
}
#endif

void MyMesh::formatNeighborsReply(char *reply) {
  char *dp = reply;

#if MAX_NEIGHBOURS
  // create copy of neighbours list, skipping empty entries so we can sort it separately from main list
  int16_t neighbours_count = 0;
  NeighbourInfo* sorted_neighbours[MAX_NEIGHBOURS];
  for (int i = 0; i < MAX_NEIGHBOURS; i++) {
    auto neighbour = &neighbours[i];
    if (neighbour->heard_timestamp > 0) {
      sorted_neighbours[neighbours_count] = neighbour;
      neighbours_count++;
    }
  }

  // sort neighbours newest to oldest
  mesh::sortSmallTable(sorted_neighbours, neighbours_count, sizeof(NeighbourInfo*),
                       cmp_neighbours_newest_to_oldest);

  for (int i = 0; i < neighbours_count && dp - reply < 134; i++) {
    NeighbourInfo *neighbour = sorted_neighbours[i];

    // add new line if not first item
    if (i > 0) *dp++ = '\n';

    char hex[10];
    // get 4 bytes of neighbour id as hex
    mesh::Utils::toHex(hex, neighbour->id.pub_key, 4);

    // add next neighbour
    uint32_t secs_ago = getRTCClock()->getCurrentTime() - neighbour->heard_timestamp;
    sprintf(dp, "%s:%d:%d", hex, secs_ago, neighbour->snr);
    while (*dp)
      dp++; // find end of string
  }
#endif
  if (dp == reply) { // no neighbours, need empty response
    strcpy(dp, "-none-");
    dp += 6;
  }
  *dp = 0; // null terminator
}

void MyMesh::removeNeighbor(const uint8_t *pubkey, int key_len) {
#if MAX_NEIGHBOURS
  if (key_len < 0 || key_len > PUB_KEY_SIZE || (key_len > 0 && pubkey == NULL)) return;
  for (int i = 0; i < MAX_NEIGHBOURS; i++) {
    NeighbourInfo *neighbour = &neighbours[i];
    if (key_len == 0 || memcmp(neighbour->id.pub_key, pubkey, key_len) == 0) {
      neighbours[i] = NeighbourInfo(); // clear neighbour entry
    }
  }
#endif
}

void MyMesh::startRegionsLoad() {
  temp_map.resetFrom(region_map);   // rebuild regions in a temp instance
  memset(load_stack, 0, sizeof(load_stack));
  load_stack[0] = &temp_map.getWildcard();
  region_load_active = true;
}

bool MyMesh::saveRegions() {
  return region_map.save(_fs);
}

void MyMesh::onDefaultRegionChanged(const RegionEntry* r) {
  if (r) {
    region_map.getTransportKeysFor(*r, &default_scope, 1);
  } else {
    memset(default_scope.key, 0, sizeof(default_scope.key));
  }
}

static const char* skipFloodFilterSpaces(const char* text) {
  while (text != NULL && *text == ' ') text++;
  return text == NULL ? "" : text;
}

static bool floodFilterAsciiEqual(const char* left, const char* right) {
  if (left == NULL || right == NULL) return false;
  while (*left && *right) {
    char a = *left++;
    char b = *right++;
    if (a >= 'A' && a <= 'Z') a = (char)(a - 'A' + 'a');
    if (b >= 'A' && b <= 'Z') b = (char)(b - 'A' + 'a');
    if (a != b) return false;
  }
  return *left == 0 && *right == 0;
}

static bool floodFilterAsciiStartsWith(const char* text, const char* prefix) {
  if (text == NULL || prefix == NULL) return false;
  while (*prefix) {
    char a = *text++;
    char b = *prefix++;
    if (a >= 'A' && a <= 'Z') a = (char)(a - 'A' + 'a');
    if (b >= 'A' && b <= 'Z') b = (char)(b - 'A' + 'a');
    if (a != b) return false;
  }
  return true;
}

static bool parseFloodFilterUnsigned(const char* text, uint8_t maximum, uint8_t& value) {
  if (text == NULL || *text == 0) return false;
  uint16_t parsed = 0;
  for (const char* p = text; *p; p++) {
    if (*p < '0' || *p > '9') return false;
    uint16_t digit = (uint16_t)(*p - '0');
    if (digit > maximum || parsed > (uint16_t)(maximum - digit) / 10U) return false;
    parsed = (uint16_t)(parsed * 10U + digit);
  }
  value = (uint8_t)parsed;
  return true;
}

static const char* floodFilterPayloadTypeName(uint8_t type) {
  switch (type) {
    case PAYLOAD_TYPE_REQ: return "req";
    case PAYLOAD_TYPE_RESPONSE: return "response";
    case PAYLOAD_TYPE_TXT_MSG: return "txt_msg";
    case PAYLOAD_TYPE_ACK: return "ack";
    case PAYLOAD_TYPE_ADVERT: return "advert";
    case PAYLOAD_TYPE_GRP_TXT: return "grp_txt";
    case PAYLOAD_TYPE_GRP_DATA: return "grp_data";
    case PAYLOAD_TYPE_ANON_REQ: return "anon_req";
    case PAYLOAD_TYPE_PATH: return "path";
    case PAYLOAD_TYPE_TRACE: return "trace";
    case PAYLOAD_TYPE_MULTIPART: return "multipart";
    case PAYLOAD_TYPE_CONTROL: return "control";
    case PAYLOAD_TYPE_OTA: return "ota";
    case 0x0D: return "reserved13";
    case 0x0E: return "reserved14";
    case PAYLOAD_TYPE_RAW_CUSTOM: return "raw_custom";
    case FLOOD_PACKET_FILTER_ANY_TYPE: return "any";
    default: return "invalid";
  }
}

static bool parseFloodFilterPayloadType(const char* text, uint8_t& type) {
  uint8_t numeric;
  if (parseFloodFilterUnsigned(text, PH_TYPE_MASK, numeric)) {
    type = numeric;
    return true;
  }
  if (text != NULL && text[0] == '0' && (text[1] == 'x' || text[1] == 'X') && text[2] != 0) {
    uint8_t parsed = 0;
    for (const char* p = text + 2; *p; p++) {
      uint8_t digit;
      if (*p >= '0' && *p <= '9') digit = (uint8_t)(*p - '0');
      else if (*p >= 'a' && *p <= 'f') digit = (uint8_t)(*p - 'a' + 10);
      else if (*p >= 'A' && *p <= 'F') digit = (uint8_t)(*p - 'A' + 10);
      else return false;
      if (parsed > (PH_TYPE_MASK - digit) / 16U) return false;
      parsed = (uint8_t)(parsed * 16U + digit);
    }
    type = parsed;
    return true;
  }
  if (floodFilterAsciiStartsWith(text, "payload_type_")) text += strlen("payload_type_");
  if (floodFilterAsciiEqual(text, "any") || floodFilterAsciiEqual(text, "*")) type = FLOOD_PACKET_FILTER_ANY_TYPE;
  else if (floodFilterAsciiEqual(text, "req")) type = PAYLOAD_TYPE_REQ;
  else if (floodFilterAsciiEqual(text, "response") || floodFilterAsciiEqual(text, "resp")) type = PAYLOAD_TYPE_RESPONSE;
  else if (floodFilterAsciiEqual(text, "txt_msg") || floodFilterAsciiEqual(text, "txt")) type = PAYLOAD_TYPE_TXT_MSG;
  else if (floodFilterAsciiEqual(text, "ack")) type = PAYLOAD_TYPE_ACK;
  else if (floodFilterAsciiEqual(text, "advert")) type = PAYLOAD_TYPE_ADVERT;
  else if (floodFilterAsciiEqual(text, "grp_txt") || floodFilterAsciiEqual(text, "group_text")) type = PAYLOAD_TYPE_GRP_TXT;
  else if (floodFilterAsciiEqual(text, "grp_data") || floodFilterAsciiEqual(text, "group_data")) type = PAYLOAD_TYPE_GRP_DATA;
  else if (floodFilterAsciiEqual(text, "anon_req")) type = PAYLOAD_TYPE_ANON_REQ;
  else if (floodFilterAsciiEqual(text, "path")) type = PAYLOAD_TYPE_PATH;
  else if (floodFilterAsciiEqual(text, "trace")) type = PAYLOAD_TYPE_TRACE;
  else if (floodFilterAsciiEqual(text, "multipart")) type = PAYLOAD_TYPE_MULTIPART;
  else if (floodFilterAsciiEqual(text, "control")) type = PAYLOAD_TYPE_CONTROL;
  else if (floodFilterAsciiEqual(text, "ota")) type = PAYLOAD_TYPE_OTA;
  else if (floodFilterAsciiEqual(text, "raw") || floodFilterAsciiEqual(text, "raw_custom")) type = PAYLOAD_TYPE_RAW_CUSTOM;
  else return false;
  return true;
}

static bool parseFloodFilterHopSpec(const char* text, uint8_t& min_hops, uint8_t& max_hops) {
  if (text == NULL || *text == 0) return false;
  if (floodFilterAsciiEqual(text, "all") || floodFilterAsciiEqual(text, "*")) {
    min_hops = 0;
    max_hops = FLOOD_PACKET_FILTER_MAX_HOPS;
    return true;
  }

  char spec[12];
  if (strlen(text) >= sizeof(spec)) return false;
  strcpy(spec, text);
  size_t len = strlen(spec);
  if (len > 1 && spec[len - 1] == '+') {
    spec[len - 1] = 0;
    if (!parseFloodFilterUnsigned(spec, FLOOD_PACKET_FILTER_MAX_HOPS, min_hops)) return false;
    max_hops = FLOOD_PACKET_FILTER_MAX_HOPS;
    return true;
  }

  char* dash = strchr(spec, '-');
  if (dash != NULL) {
    *dash++ = 0;
    if (!parseFloodFilterUnsigned(spec, FLOOD_PACKET_FILTER_MAX_HOPS, min_hops)
        || !parseFloodFilterUnsigned(dash, FLOOD_PACKET_FILTER_MAX_HOPS, max_hops)) {
      return false;
    }
    return min_hops <= max_hops;
  }

  if (!parseFloodFilterUnsigned(spec, FLOOD_PACKET_FILTER_MAX_HOPS, min_hops)) return false;
  max_hops = min_hops;
  return true;
}

static void formatFloodFilterHopSpec(char* dest, size_t dest_len, uint8_t min_hops, uint8_t max_hops) {
  if (min_hops == 0 && max_hops == FLOOD_PACKET_FILTER_MAX_HOPS) {
    snprintf(dest, dest_len, "all");
  } else if (max_hops == FLOOD_PACKET_FILTER_MAX_HOPS) {
    snprintf(dest, dest_len, "%u+", (uint32_t)min_hops);
  } else if (min_hops == max_hops) {
    snprintf(dest, dest_len, "%u", (uint32_t)min_hops);
  } else {
    snprintf(dest, dest_len, "%u-%u", (uint32_t)min_hops, (uint32_t)max_hops);
  }
}

static bool normalizeFloodFilterScopeName(const char* text, char* dest, size_t dest_len) {
  if (text == NULL || dest == NULL || dest_len < 3) return false;
  if (*text == '#') text++;
  if (*text == 0 || *text == '$') return false;

  size_t name_len = 0;
  while (text[name_len]) {
    if (!RegionMap::is_name_char((uint8_t)text[name_len])
        || text[name_len] == '#' || text[name_len] == '$') {
      return false;
    }
    name_len++;
  }
  if (name_len + 2 > dest_len) return false;

  dest[0] = '#';
  memcpy(&dest[1], text, name_len + 1);
  return true;
}

static bool isValidStoredFloodFilterScopeName(const char* text) {
  if (text[0] != '#' || text[1] == 0) return false;
  for (size_t i = 1; i < FLOOD_PACKET_FILTER_SCOPE_NAME_LEN; i++) {
    uint8_t c = (uint8_t)text[i];
    if (c == 0) return true;
    if (!RegionMap::is_name_char(c) || c == '#' || c == '$') return false;
  }
  return false;
}

static bool isValidStoredFloodRuleRegionName(const char* text) {
  if (text == NULL || text[0] == 0 || strcmp(text, "*") == 0) return false;
  for (size_t i = 0; i < FLOOD_PACKET_FILTER_SCOPE_NAME_LEN; i++) {
    uint8_t c = (uint8_t)text[i];
    if (c == 0) return true;
    if (!RegionMap::is_name_char(c)) return false;
  }
  return false;
}

static void deriveFloodFilterScopeKey(const char* scope_name, TransportKey& scope) {
  mesh::Utils::sha256(scope.key, sizeof(scope.key),
                      (const uint8_t*)scope_name, strlen(scope_name));
}

static bool parseFloodPacketFilterBlacklist(
    const char* text,
    uint8_t ids[FLOOD_PACKET_FILTER_BLACKLIST_REPLACE_MAX]
               [FLOOD_PACKET_FILTER_PATH_ID_SIZE],
    uint8_t& count) {
  count = 0;
  memset(ids, 0, FLOOD_PACKET_FILTER_BLACKLIST_REPLACE_MAX
      * FLOOD_PACKET_FILTER_PATH_ID_SIZE);
  if (text == NULL || *text == 0
      || strlen(text) >= FLOOD_PACKET_FILTER_BLACKLIST_REPLACE_MAX * 7U) {
    return false;
  }

  char input[FLOOD_PACKET_FILTER_BLACKLIST_REPLACE_MAX * 7];
  strcpy(input, text);
  char* token = input;
  while (token != NULL) {
    char* comma = strchr(token, ',');
    if (comma != NULL) *comma = 0;
    if (strlen(token) != FLOOD_PACKET_FILTER_PATH_ID_SIZE * 2U
        || count >= FLOOD_PACKET_FILTER_BLACKLIST_REPLACE_MAX) {
      return false;
    }
    for (const char* p = token; *p; p++) {
      if (!mesh::Utils::isHexChar(*p)) return false;
    }
    if (!mesh::Utils::fromHex(ids[count], FLOOD_PACKET_FILTER_PATH_ID_SIZE, token)) {
      return false;
    }
    for (uint8_t i = 0; i < count; i++) {
      if (memcmp(ids[i], ids[count], FLOOD_PACKET_FILTER_PATH_ID_SIZE) == 0) {
        return false;
      }
    }
    count++;
    token = comma != NULL ? comma + 1 : NULL;
    if (token != NULL && *token == 0) return false;
  }
  return count > 0;
}

bool MyMesh::loadFloodPacketFilterBlacklist() {
  flood_packet_filter_blacklist_count = 0;
  memset(flood_packet_filter_blacklist, 0, sizeof(flood_packet_filter_blacklist));
  if (_fs == NULL || !_fs->exists(FLOOD_PACKET_FILTER_BLACKLIST_FILE)) return true;

  File file = openFloodSettingsRead(_fs, FLOOD_PACKET_FILTER_BLACKLIST_FILE);
  if (!file) return false;

  uint8_t magic[4];
  uint8_t count = 0;
  uint8_t loaded[FLOOD_PACKET_FILTER_BLACKLIST_MAX][FLOOD_PACKET_FILTER_PATH_ID_SIZE];
  memset(loaded, 0, sizeof(loaded));
  bool success = file.read(magic, sizeof(magic)) == sizeof(magic)
      && memcmp(magic, "FBL1", sizeof(magic)) == 0
      && file.read(&count, sizeof(count)) == sizeof(count)
      && count <= FLOOD_PACKET_FILTER_BLACKLIST_MAX
      && file.read((uint8_t*)loaded, count * FLOOD_PACKET_FILTER_PATH_ID_SIZE)
          == count * FLOOD_PACKET_FILTER_PATH_ID_SIZE;
  for (uint8_t i = 0; success && i < count; i++) {
    for (uint8_t j = 0; j < i; j++) {
      if (memcmp(loaded[i], loaded[j], FLOOD_PACKET_FILTER_PATH_ID_SIZE) == 0) {
        success = false;
        break;
      }
    }
  }
  file.close();

  if (success) {
    flood_packet_filter_blacklist_count = count;
    memcpy(flood_packet_filter_blacklist, loaded, sizeof(loaded));
  }
  return success;
}

bool MyMesh::saveFloodPacketFilterBlacklist() {
#if MESH_ENABLE_FLOOD_RULE_ENGINE
  return saveFloodPacketFilters();
#else
  if (_fs == NULL) return false;
  File file = openFloodSettingsWrite(_fs, FLOOD_PACKET_FILTER_BLACKLIST_FILE);
  if (!file) return false;

  const uint8_t magic[4] = {'F', 'B', 'L', '1'};
  bool success = file.write(magic, sizeof(magic)) == sizeof(magic)
      && file.write(&flood_packet_filter_blacklist_count,
                    sizeof(flood_packet_filter_blacklist_count))
          == sizeof(flood_packet_filter_blacklist_count)
      && file.write((const uint8_t*)flood_packet_filter_blacklist,
                    flood_packet_filter_blacklist_count * FLOOD_PACKET_FILTER_PATH_ID_SIZE)
          == flood_packet_filter_blacklist_count * FLOOD_PACKET_FILTER_PATH_ID_SIZE;
  file.close();
  return success;
#endif
}

void MyMesh::formatFloodPacketFilterBlacklist(const char* args, char* reply) const {
  const char* selector = skipFloodFilterSpaces(args);
  if (*selector == '.') selector = skipFloodFilterSpaces(selector + 1);
  if (*selector != 0) {
    uint8_t slot = 0;
    if (!parseFloodFilterUnsigned(selector, FLOOD_PACKET_FILTER_BLACKLIST_MAX, slot)
        || slot == 0 || slot > flood_packet_filter_blacklist_count) {
      snprintf(reply, 160, MESH_CLI_REPLY_TEXT("Err - blacklist slot must be 1-%u", "Err - blacklist slot: 1-%u"),
               (uint32_t)flood_packet_filter_blacklist_count);
      return;
    }
    char id[FLOOD_PACKET_FILTER_PATH_ID_SIZE * 2 + 1];
    mesh::Utils::toHex(id, flood_packet_filter_blacklist[slot - 1],
                       FLOOD_PACKET_FILTER_PATH_ID_SIZE);
    snprintf(reply, 160, "> %u=%s", (uint32_t)slot, id);
    return;
  }
  if (flood_packet_filter_blacklist_count == 0) {
    strcpy(reply, "> off");
    return;
  }

  size_t used = (size_t)snprintf(reply, 160, "> count=%u ",
                                 (uint32_t)flood_packet_filter_blacklist_count);
  bool truncated = false;
  for (uint8_t i = 0; i < flood_packet_filter_blacklist_count; i++) {
    char id[FLOOD_PACKET_FILTER_PATH_ID_SIZE * 2 + 1];
    mesh::Utils::toHex(id, flood_packet_filter_blacklist[i],
                       FLOOD_PACKET_FILTER_PATH_ID_SIZE);
    size_t needed = strlen(id) + (i == 0 ? 0 : 1);
    if (used + needed >= 155) {
      truncated = true;
      break;
    }
    int written = snprintf(&reply[used], 160 - used, "%s%s", i == 0 ? "" : ",", id);
    if (written < 0) break;
    used += (size_t)written;
  }
  if (truncated) {
    StrHelper::strncpy(&reply[used], " ...", 160 - used);
  }
}

void MyMesh::setFloodPacketFilterBlacklist(const char* args, char* reply) {
  const char* cursor = skipFloodFilterSpaces(args);
  int requested_slot = -1;
  if (*cursor == '.') {
    cursor++;
    const char* slot_start = cursor;
    while (*cursor >= '0' && *cursor <= '9') cursor++;
    size_t slot_len = (size_t)(cursor - slot_start);
    char slot_text[8];
    if (slot_len == 0 || slot_len >= sizeof(slot_text)) {
      snprintf(reply, 160, MESH_CLI_REPLY_TEXT("Err - blacklist slot must be 1-%u", "Err - blacklist slot: 1-%u"),
               (uint32_t)FLOOD_PACKET_FILTER_BLACKLIST_MAX);
      return;
    }
    memcpy(slot_text, slot_start, slot_len);
    slot_text[slot_len] = 0;
    uint8_t slot = 0;
    if (!parseFloodFilterUnsigned(slot_text, FLOOD_PACKET_FILTER_BLACKLIST_MAX, slot)
        || slot == 0) {
      snprintf(reply, 160, MESH_CLI_REPLY_TEXT("Err - blacklist slot must be 1-%u", "Err - blacklist slot: 1-%u"),
               (uint32_t)FLOOD_PACKET_FILTER_BLACKLIST_MAX);
      return;
    }
    requested_slot = slot - 1;
    if (*cursor != ' ') {
      strcpy(reply, MESH_CLI_REPLY_TEXT("Err - expected six-digit repeater ID", "Err - repeater ID: six hex digits"));
      return;
    }
  }
  cursor = skipFloodFilterSpaces(cursor);

  uint8_t parsed[FLOOD_PACKET_FILTER_BLACKLIST_REPLACE_MAX]
                [FLOOD_PACKET_FILTER_PATH_ID_SIZE];
  uint8_t count = 0;
  if (!parseFloodPacketFilterBlacklist(cursor, parsed, count)) {
    if (requested_slot >= 0) {
      snprintf(reply, 160, MESH_CLI_REPLY_TEXT("Err - use 1-%d unique six-digit hex IDs separated by commas", "Err - use 1-%d unique six-digit hex IDs, comma-separated"),
               FLOOD_PACKET_FILTER_BLACKLIST_REPLACE_MAX);
    } else {
      snprintf(reply, 160, MESH_CLI_REPLY_TEXT("Err - use 1-%d unique six-digit hex IDs separated by commas", "Err - use 1-%d unique six-digit hex IDs, comma-separated"),
               FLOOD_PACKET_FILTER_BLACKLIST_REPLACE_MAX);
    }
    return;
  }

  uint8_t previous_count = flood_packet_filter_blacklist_count;
  uint8_t previous[FLOOD_PACKET_FILTER_BLACKLIST_MAX][FLOOD_PACKET_FILTER_PATH_ID_SIZE];
  memcpy(previous, flood_packet_filter_blacklist, sizeof(previous));

  if (requested_slot >= 0) {
    if (requested_slot > flood_packet_filter_blacklist_count) {
      snprintf(reply, 160, MESH_CLI_REPLY_TEXT("Err - next blacklist slot is %u", "Err - next blacklist slot: %u"),
               (uint32_t)flood_packet_filter_blacklist_count + 1U);
      return;
    }
    if ((uint16_t)requested_slot + count > FLOOD_PACKET_FILTER_BLACKLIST_MAX) {
      snprintf(reply, 160, MESH_CLI_REPLY_TEXT("Err - blacklist range exceeds slot %u", "Err - blacklist range past slot %u"),
               (uint32_t)FLOOD_PACKET_FILTER_BLACKLIST_MAX);
      return;
    }
    for (uint8_t i = 0; i < flood_packet_filter_blacklist_count; i++) {
      if (i >= requested_slot && i < requested_slot + count) continue;
      for (uint8_t j = 0; j < count; j++) {
        if (memcmp(flood_packet_filter_blacklist[i], parsed[j],
                   FLOOD_PACKET_FILTER_PATH_ID_SIZE) == 0) {
          strcpy(reply, "Err - duplicate blacklist ID");
          return;
        }
      }
    }
    memcpy(flood_packet_filter_blacklist[requested_slot], parsed,
           count * FLOOD_PACKET_FILTER_PATH_ID_SIZE);
    uint16_t new_count = (uint16_t)requested_slot + count;
    if (new_count > flood_packet_filter_blacklist_count) {
      flood_packet_filter_blacklist_count = (uint8_t)new_count;
    }
  } else {
    flood_packet_filter_blacklist_count = count;
    memset(flood_packet_filter_blacklist, 0, sizeof(flood_packet_filter_blacklist));
    memcpy(flood_packet_filter_blacklist, parsed,
           count * FLOOD_PACKET_FILTER_PATH_ID_SIZE);
  }

  if (!saveFloodPacketFilterBlacklist()) {
    flood_packet_filter_blacklist_count = previous_count;
    memcpy(flood_packet_filter_blacklist, previous, sizeof(previous));
    strcpy(reply, MESH_CLI_REPLY_TEXT("Err - unable to save flood filter blacklist", "Err - flood filter blacklist not saved"));
    return;
  }
  if (requested_slot >= 0) {
    if (count == 1) {
      snprintf(reply, 160, "OK - blacklist slot %u",
               (uint32_t)requested_slot + 1U);
    } else {
      snprintf(reply, 160, "OK - blacklist slots %u-%u",
               (uint32_t)requested_slot + 1U,
               (uint32_t)requested_slot + count);
    }
  } else {
    snprintf(reply, 160, "OK - %u blacklist IDs", (uint32_t)count);
  }
}

void MyMesh::deleteFloodPacketFilterBlacklist(const char* args, char* reply) {
  const char* selector = skipFloodFilterSpaces(args);
  if (*selector == '.') selector = skipFloodFilterSpaces(selector + 1);
  bool delete_all = *selector == 0 || floodFilterAsciiEqual(selector, "all");
  uint8_t slot = 0;
  if (!delete_all
      && (!parseFloodFilterUnsigned(selector, FLOOD_PACKET_FILTER_BLACKLIST_MAX, slot)
          || slot == 0 || slot > flood_packet_filter_blacklist_count)) {
    snprintf(reply, 160, MESH_CLI_REPLY_TEXT("Err - use: del flood.filter.blacklist[.<1-%u>| all]", "Err - del flood.filter.blacklist[.<1-%u>| all]"),
             (uint32_t)FLOOD_PACKET_FILTER_BLACKLIST_MAX);
    return;
  }

  uint8_t previous_count = flood_packet_filter_blacklist_count;
  uint8_t previous[FLOOD_PACKET_FILTER_BLACKLIST_MAX][FLOOD_PACKET_FILTER_PATH_ID_SIZE];
  memcpy(previous, flood_packet_filter_blacklist, sizeof(previous));
  if (delete_all) {
    flood_packet_filter_blacklist_count = 0;
    memset(flood_packet_filter_blacklist, 0, sizeof(flood_packet_filter_blacklist));
  } else {
    uint8_t index = slot - 1;
    if (index + 1 < flood_packet_filter_blacklist_count) {
      memmove(flood_packet_filter_blacklist[index],
              flood_packet_filter_blacklist[index + 1],
              (flood_packet_filter_blacklist_count - index - 1)
                  * FLOOD_PACKET_FILTER_PATH_ID_SIZE);
    }
    flood_packet_filter_blacklist_count--;
    memset(flood_packet_filter_blacklist[flood_packet_filter_blacklist_count], 0,
           FLOOD_PACKET_FILTER_PATH_ID_SIZE);
  }
  if (!saveFloodPacketFilterBlacklist()) {
    flood_packet_filter_blacklist_count = previous_count;
    memcpy(flood_packet_filter_blacklist, previous, sizeof(previous));
    strcpy(reply, MESH_CLI_REPLY_TEXT("Err - unable to save flood filter blacklist", "Err - flood filter blacklist not saved"));
    return;
  }
  if (delete_all) {
    strcpy(reply, "OK - flood filter blacklist removed");
  } else {
    snprintf(reply, 160, "OK - blacklist slot %u removed", (uint32_t)slot);
  }
}

static bool parseFloodModerationUnsigned(const char* text, uint32_t maximum,
                                         uint32_t& value);
static bool parseFloodModerationChannel(
    const char* text, uint8_t secret[PUB_KEY_SIZE], uint8_t& key_len,
    uint8_t hash_prefix[FLOOD_CHANNEL_KEY_PREFIX_LEN], char* name,
    size_t name_len);
static bool parseFloodRuleChannel(
    const char* text, uint8_t secret[PUB_KEY_SIZE], uint8_t& key_len,
    uint8_t hash_prefix[FLOOD_CHANNEL_KEY_PREFIX_LEN], char* name,
    size_t name_len);
static bool parseFloodModerationPath(
    const char* text, uint8_t& hash_size, uint8_t& path_hops,
    uint8_t path[FLOOD_GROUP_MODERATION_PATH_BYTES_MAX]);
static void formatFloodModerationPath(
    char* dest, size_t dest_len, uint8_t hash_size, uint8_t path_hops,
    const uint8_t path[FLOOD_GROUP_MODERATION_PATH_BYTES_MAX]);

#if MESH_ENABLE_FLOOD_RULE_ENGINE
template<typename Entry>
static void seedWardrivingFloodPacketFilter(Entry& entry, uint8_t min_hops) {
  memset(&entry, 0, sizeof(entry));
  entry.active = true;
  entry.payload_type = FLOOD_PACKET_FILTER_ANY_TYPE;
  entry.min_hops = min_hops;
  entry.max_hops = FLOOD_PACKET_FILTER_MAX_HOPS;
  entry.channel_key_len = CIPHER_KEY_SIZE;
  mesh::Utils::sha256(
      entry.channel_secret, CIPHER_KEY_SIZE,
      (const uint8_t*)DEFAULT_WARDRIVING_CHANNEL,
      strlen(DEFAULT_WARDRIVING_CHANNEL));
  mesh::Utils::sha256(
      &entry.channel_hash, sizeof(entry.channel_hash),
      entry.channel_secret, entry.channel_key_len);
  StrHelper::strncpy(entry.channel_name, DEFAULT_WARDRIVING_CHANNEL,
                     sizeof(entry.channel_name));
  entry.drop_on_match = true;
}
#endif

template<typename Entry>
static void seedOtaFloodPacketFilter(Entry& entry) {
  memset(&entry, 0, sizeof(entry));
  entry.active = true;
  entry.payload_type = PAYLOAD_TYPE_OTA;
  entry.min_hops = 0;
  entry.max_hops = FLOOD_PACKET_FILTER_MAX_HOPS;
  entry.suspend_on_temp_radio = true;
#if MESH_ENABLE_FLOOD_RULE_ENGINE
  entry.drop_on_match = true;
#endif
}

#if MESH_ENABLE_FLOOD_RULE_ENGINE
template<typename Entry>
static void seedDefaultFloodLimit(Entry& entry, uint8_t slot) {
  memset(&entry, 0, sizeof(entry));
  entry.active = true;
  entry.max_hops = FLOOD_PACKET_FILTER_MAX_HOPS;
  if (slot <= 5) {
    entry.payload_type = slot == 4 ? PAYLOAD_TYPE_REQ : PAYLOAD_TYPE_GRP_DATA;
    entry.min_hops = 10;
    entry.incoming_scope_kind = FloodFilterPolicy::RULE_IN_NONE;
    entry.drop_on_match = true;
  } else {
    entry.payload_type = slot == 6 ? PAYLOAD_TYPE_REQ
        : slot == 7 ? PAYLOAD_TYPE_PATH : PAYLOAD_TYPE_ANON_REQ;
    entry.rate_limit_enabled = true;
    entry.rate_per_minute = 6;
    entry.extra.rate_key = FloodRuleExtensions::Source;
  }
}

// These tables load separately. Preserve them even if recovery is pending.
bool MyMesh::hasSeparateFloodFilters() const {
  return _fs && (_fs->exists(FLOOD_CHANNEL_SCOPE_REQUIRE_FILE)
      || _fs->exists(FLOOD_CHANNEL_SCOPE_REQUIRE_TEMP_FILE)
      || _fs->exists(FLOOD_CHANNEL_SCOPE_REQUIRE_FILE ".bak")
      || _fs->exists(FLOOD_GROUP_MODERATION_FILE)
      || _fs->exists(FLOOD_GROUP_MODERATION_TEMP_FILE)
      || _fs->exists(FLOOD_GROUP_MODERATION_BACKUP_FILE));
}
#endif

void MyMesh::seedDefaultFloodPacketFilters() {
  if (flood_packet_filter_slots == 0) return;
  seedOtaFloodPacketFilter(flood_packet_filters[0]);
#if MESH_ENABLE_FLOOD_RULE_ENGINE

  // Preserve the former channel-block default as a normal FPF7 rule. Channel
  // authentication limits this any-type row to GRP_TXT and GRP_DATA packets.
  if (flood_packet_filter_slots < 2) return;
  auto& wardriving = flood_packet_filters[1];
  seedWardrivingFloodPacketFilter(wardriving, DEFAULT_WARDRIVING_MAX_HOPS + 1);

  // Bridge admission is independent of the ordinary LoRa hop limit. Use the
  // same authenticated channel identity, including zero-hop/local messages.
  if (flood_packet_filter_slots < 3) return;
  auto& bridge_wardriving = flood_packet_filters[2];
  bridge_wardriving = wardriving;
  bridge_wardriving.min_hops = 0;
  bridge_wardriving.transport_modes = FloodFilterPolicy::RULE_MODE_BRIDGE
      | FloodFilterPolicy::RULE_MODE_CROSS;

  // Leave room for legacy settings until they have been imported. A fresh
  // install can commit all defaults in its first policy write.
  if (flood_packet_filter_slots < 5 || hasSeparateFloodFilters()) return;
  if (_fs && (!_prefs.flood_channel_data_enabled
      || _prefs.flood_channel_data_max_hops != FLOOD_CHANNEL_HOPS_ALL
      || _fs->exists(LEGACY_FLOOD_CHANNEL_BLOCK_FILE)
      || _fs->exists(FLOOD_PACKET_FILTER_BLACKLIST_FILE)
      || _fs->exists(FLOOD_CHANNEL_SCOPE_FILE)
      || _fs->exists(FLOOD_CHANNEL_SCOPE_TEMP_FILE))) return;
  const uint8_t last = flood_packet_filter_slots >= 8 ? 8 : flood_packet_filter_slots >= 7 ? 7 : 5;
  for (uint8_t slot = 4; slot <= last; ++slot)
    seedDefaultFloodLimit(flood_packet_filters[slot - 1], slot);
#endif
}

#if MESH_ENABLE_FLOOD_RULE_ENGINE
static_assert(CIPHER_KEY_SIZE == FloodFilterPolicy::CHANNEL_KEY_128_LEN,
              "flood rule 128-bit key encoding changed");
static_assert(PUB_KEY_SIZE == FloodFilterPolicy::CHANNEL_KEY_256_LEN,
              "flood rule 256-bit key encoding changed");

bool MyMesh::migrateDefaultWardrivingFilter() {
#if DEFAULT_WARDRIVING_MAX_HOPS == 2
  // Wait until legacy policy sections have joined the authoritative image.
  // Saving here before that import could hide an operator's older settings.
  if (_fs == NULL || !flood_policy_has_embedded_sections
      || flood_packet_filter_slots == 0) return true;
  // This is an upgrade, not a permanent rewrite rule. An operator can choose
  // the old 5+ limit again after this device has completed the migration.
  if (_fs->exists(FLOOD_WARDRIVING_DEFAULTS_FILE)) return true;

  FloodPacketFilterEntry previous_default;
  seedWardrivingFloodPacketFilter(previous_default, 5);
  uint64_t changed_slots = 0;
  for (uint8_t i = 0; i < flood_packet_filter_slots; i++) {
    auto& entry = flood_packet_filters[i];
    // Include every configured field, including channel identity, extensions
    // and transport. Runtime counters and struct padding are not settings.
    if (FloodFilterPolicy::sameRuleConfiguration(entry, previous_default)) {
      entry.min_hops = DEFAULT_WARDRIVING_MAX_HOPS + 1;
      changed_slots |= uint64_t(1) << i;
    }
  }
  if (changed_slots != 0 && !saveFloodPacketFilters()) {
    for (uint8_t i = 0; i < flood_packet_filter_slots; i++) {
      if (changed_slots & (uint64_t(1) << i)) {
        flood_packet_filters[i].min_hops = previous_default.min_hops;
      }
    }
    MESH_DEBUG_PRINTLN("default wardriving hop migration save failed");
    return false;
  }
  // Only presence is recorded; an empty file is intentional. Create it after
  // the policy commit, including when the table was already customized, so a
  // later explicit 5+ choice survives reboot. A reset before this point is
  // harmless: the next boot rechecks the committed policy before marking it.
  File marker = openFloodSettingsWrite(_fs, FLOOD_WARDRIVING_DEFAULTS_FILE);
  if (!marker) {
    MESH_DEBUG_PRINTLN("default wardriving hop migration marker failed");
    return false;
  }
  marker.close();
  if (!_fs->exists(FLOOD_WARDRIVING_DEFAULTS_FILE)) return false;
#endif
  return true;
}

bool MyMesh::migrateDefaultFloodLimits() {
  if (!_fs || !flood_policy_has_embedded_sections || flood_policy_capacity_limited
      || flood_packet_filter_slots < 5) return true;

  // Upgrade only an exact factory table. Even disabled rows occupy slots.
  // Compare one entry at a time to bound stack usage.
  auto original_defaults = [this](uint8_t count) {
    for (uint8_t i = count; i < flood_packet_filter_slots; ++i) {
      if (flood_packet_filters[i].active) return false;
    }
    if (flood_packet_filter_blacklist_count || flood_channel_data_rule_slot != 0xff
        || flood_channel_data_rule_max_hops != FLOOD_CHANNEL_HOPS_ALL
        || hasSeparateFloodFilters()) return false;
    for (const auto& scope : floodChannelScopes()) {
      if (scope.target_id) return false;
    }
    FloodPacketFilterEntry expected;
    seedOtaFloodPacketFilter(expected);
    if (!FloodFilterPolicy::sameRuleConfiguration(flood_packet_filters[0], expected)) return false;
    seedWardrivingFloodPacketFilter(expected, DEFAULT_WARDRIVING_MAX_HOPS + 1);
    if (!FloodFilterPolicy::sameRuleConfiguration(flood_packet_filters[1], expected)) return false;
    expected.min_hops = 0;
    expected.transport_modes = FloodFilterPolicy::RULE_MODE_BRIDGE | FloodFilterPolicy::RULE_MODE_CROSS;
    if (!FloodFilterPolicy::sameRuleConfiguration(flood_packet_filters[2], expected)) return false;
    for (uint8_t slot = 4; slot <= count; ++slot) {
      seedDefaultFloodLimit(expected, slot);
      if (!FloodFilterPolicy::sameRuleConfiguration(flood_packet_filters[slot - 1], expected)) return false;
    }
    return true;
  };

  // Each upgrade has a one-time marker, including on custom policies. A later
  // deletion must survive reboot. Write the marker only after a valid save.
  static const struct {
    uint8_t previous, total;
    const char* marker;
  } upgrades[] = {
    {3, 5, FLOOD_UNSCOPED_DEFAULTS_FILE},
    {5, 7, FLOOD_BYTE_DEFAULTS_FILE},
    {7, 8, FLOOD_ANON_DEFAULTS_FILE},
  };
  for (const auto& upgrade : upgrades) {
    if (upgrade.total > flood_packet_filter_slots) break;
    const char* path = upgrade.marker;
    if (_fs->exists(path)) continue;
    if (original_defaults(upgrade.previous)) {
      for (uint8_t i = upgrade.previous; i < upgrade.total; ++i)
        seedDefaultFloodLimit(flood_packet_filters[i], i + 1);
      if (!saveFloodPacketFilters()) {
        memset(flood_packet_filters + upgrade.previous, 0,
               (upgrade.total - upgrade.previous) * sizeof(FloodPacketFilterEntry));
        return false;
      }
    }
    File marker = openFloodSettingsWrite(_fs, path);
    if (!marker) return false;
    marker.close();
    if (!_fs->exists(path)) return false;
  }
  return true;
}

bool MyMesh::loadFloodPacketFilters() {
  if (flood_packet_filter_slots == 0) return false;
  flood_policy_capacity_limited = false;
  if (_fs == NULL) {
    seedDefaultFloodPacketFilters();
    return true;
  }

  enum class FileState : uint8_t { Missing, Valid, Invalid, Unreadable, CapacityExceeded };
  auto loadFile = [this](const char* filename) -> FileState {
    if (flood_packet_filters) memset(flood_packet_filters, 0, sizeof(FloodPacketFilterEntry) * flood_packet_filter_slots);
    flood_channel_data_rule_slot = 0xFF;
    flood_channel_data_rule_max_hops = FLOOD_CHANNEL_HOPS_ALL;
    memset(floodChannelScopes(), 0, sizeof(floodChannelScopes()));
    memset(floodChannelDirectScopes(), 0,
           sizeof(floodChannelDirectScopes()));
    flood_packet_filter_blacklist_count = 0;
    memset(flood_packet_filter_blacklist, 0,
           sizeof(flood_packet_filter_blacklist));
    flood_policy_has_embedded_sections = false;
    if (!_fs->exists(filename)) return FileState::Missing;

    File file = openFloodSettingsRead(_fs, filename);
    if (!file) return FileState::Unreadable;

    FloodPacketFilterEntry* loaded = flood_packet_filters;
  uint8_t magic[4];
  uint8_t count = 0;
  bool success = file.read(magic, sizeof(magic)) == sizeof(magic);
  bool version_6 = success && memcmp(magic, "FPF6", sizeof(magic)) == 0;
  bool version_8 = success && memcmp(magic, "FPF8", sizeof(magic)) == 0;
  bool version_7 = version_8 || (success && memcmp(magic, "FPF7", sizeof(magic)) == 0);
  success = (version_6 || version_7)
      && file.read(&count, sizeof(count)) == sizeof(count);
  // A wider firmware image can write inactive trailing slots. Decode them
  // through one bounded scratch entry so harmless padding remains compatible.
  // Counts beyond the rule engine's mask may belong to newer firmware; retain
  // that file instead of treating an unsupported capacity as corrupt bytes.
  if (success && !FloodFilterPolicy::forwardPersistenceCountSupported(count, 64)) {
    file.close();
    flood_policy_capacity_limited = true;
    return FileState::CapacityExceeded;
  }
  FloodPacketFilterEntry overflow_entry;
  bool active_overflow = false;

  for (int i = 0; success && i < count; i++) {
    auto& entry = i < flood_packet_filter_slots ? loaded[i] : overflow_entry;
    if (i >= flood_packet_filter_slots) memset(&entry, 0, sizeof(entry));
    char stored_scope_name[FLOOD_PACKET_FILTER_SCOPE_NAME_LEN] = {};
    char stored_region_name[FLOOD_PACKET_FILTER_SCOPE_NAME_LEN] = {};
    uint8_t active = 0;
    uint8_t suspend_on_temp_radio = 0;
    uint8_t match_blacklisted_path = 0;
    uint8_t scope_requires_region_match = 0;
    uint8_t scope_uses_slow_timing = 0;
    uint8_t drop_on_match = 0;
    uint8_t rate_limit_enabled = 0;
    uint8_t stop_on_match = 0;
    uint8_t stored_rule_channel = 0;
    success = file.read(&active, sizeof(active)) == sizeof(active);
    success = success && file.read(&entry.payload_type, sizeof(entry.payload_type)) == sizeof(entry.payload_type);
    success = success && file.read(&entry.min_hops, sizeof(entry.min_hops)) == sizeof(entry.min_hops);
    success = success && file.read(&entry.max_hops, sizeof(entry.max_hops)) == sizeof(entry.max_hops);
    success = success && file.read(&suspend_on_temp_radio,
                                    sizeof(suspend_on_temp_radio))
        == sizeof(suspend_on_temp_radio);
    success = success && file.read((uint8_t*)stored_scope_name,
                                    sizeof(stored_scope_name))
        == sizeof(stored_scope_name);
    success = success
        && memchr(stored_scope_name, 0, sizeof(stored_scope_name)) != NULL;
    success = success && file.read(&match_blacklisted_path,
                                    sizeof(match_blacklisted_path))
        == sizeof(match_blacklisted_path);
    success = success && file.read(&scope_requires_region_match,
                                    sizeof(scope_requires_region_match))
        == sizeof(scope_requires_region_match);
    success = success && file.read(&scope_uses_slow_timing,
                                    sizeof(scope_uses_slow_timing))
        == sizeof(scope_uses_slow_timing);
    if (success && version_7) {
      success = file.read(&entry.incoming_scope_kind,
                          sizeof(entry.incoming_scope_kind))
          == sizeof(entry.incoming_scope_kind);
      success = success
          && file.read((uint8_t*)entry.incoming_scope_name,
                       sizeof(entry.incoming_scope_name))
              == sizeof(entry.incoming_scope_name);
      success = success
          && file.read(&stored_rule_channel,
                       sizeof(stored_rule_channel))
              == sizeof(stored_rule_channel);
      success = success
          && file.read(entry.channel_secret,
                       sizeof(entry.channel_secret))
              == sizeof(entry.channel_secret);
      success = success
          && file.read((uint8_t*)entry.channel_name,
                       sizeof(entry.channel_name))
              == sizeof(entry.channel_name);
      success = success
          && file.read(&entry.path_hash_size,
                       sizeof(entry.path_hash_size))
              == sizeof(entry.path_hash_size);
      success = success
          && file.read(&entry.path_hops,
                       sizeof(entry.path_hops))
              == sizeof(entry.path_hops);
      success = success
          && file.read(entry.path, sizeof(entry.path))
              == sizeof(entry.path);
      success = success
          && file.read(&drop_on_match, sizeof(drop_on_match))
              == sizeof(drop_on_match);
      success = success
          && file.read(&rate_limit_enabled, sizeof(rate_limit_enabled))
              == sizeof(rate_limit_enabled);
      success = success
          && file.read((uint8_t*)&entry.rate_per_minute,
                       sizeof(entry.rate_per_minute))
              == sizeof(entry.rate_per_minute);
      success = success
          && file.read((uint8_t*)stored_region_name,
                       sizeof(stored_region_name))
              == sizeof(stored_region_name);
      success = success
          && file.read(&entry.priority, sizeof(entry.priority))
              == sizeof(entry.priority);
      success = success
          && file.read(&stop_on_match, sizeof(stop_on_match))
              == sizeof(stop_on_match);
      if (success && version_8) {
        success = FloodRuleExtensions::readFields(file, entry.extra);
      }
    } else {
      entry.incoming_scope_kind = scope_requires_region_match
          ? FloodFilterPolicy::RULE_IN_ALLOWED
          : FloodFilterPolicy::RULE_IN_ANY;
      drop_on_match = stored_scope_name[0] == 0 ? 1 : 0;
    }
    if (success && version_7) {
      success = FloodFilterPolicy::decodeStoredRuleChannel(
          stored_rule_channel, entry.channel_key_len,
          entry.retry_on_match);
    } else {
      entry.retry_on_match = false;
    }
    if (version_7) {
      success = success && FloodFilterPolicy::decodeStoredRuleActive(
          active, entry.active, entry.transport_modes);
    } else {
      entry.active = active != 0;
      success = success && active <= 1;
    }
    entry.suspend_on_temp_radio = suspend_on_temp_radio != 0;
    entry.match_blacklisted_path = match_blacklisted_path != 0;
    entry.scope_uses_slow_timing = scope_uses_slow_timing != 0;
    entry.drop_on_match = drop_on_match != 0;
    entry.rate_limit_enabled = rate_limit_enabled != 0;
    entry.stop_on_match = stop_on_match != 0;
    if (success && (suspend_on_temp_radio > 1
        || match_blacklisted_path > 1 || scope_requires_region_match > 1
        || scope_uses_slow_timing > 1 || drop_on_match > 1
        || rate_limit_enabled > 1 || stop_on_match > 1)) {
      success = false;
    }
    success = success && FloodFilterPolicy::transportActionsSupported(
        entry.transport_modes, stored_scope_name[0] != 0
            || stored_region_name[0] != 0,
        entry.retry_on_match, entry.scope_uses_slow_timing);
    if (!success) break;
    if (!entry.active) {
      memset(&entry, 0, sizeof(entry));
      continue;
    }

    bool direct_target = stored_scope_name[0] != 0;
    bool target_name_terminated = memchr(
        stored_region_name, 0,
        sizeof(stored_region_name)) != NULL;
    bool region_target = target_name_terminated
        && stored_region_name[0] != 0;
    bool input_name_terminated = memchr(
        entry.incoming_scope_name, 0,
        sizeof(entry.incoming_scope_name)) != NULL;
    bool channel_name_terminated = memchr(
        entry.channel_name, 0, sizeof(entry.channel_name)) != NULL;
    bool incoming_valid = entry.incoming_scope_kind
        <= FloodFilterPolicy::RULE_IN_NOT_REGION;
    if (incoming_valid
        && entry.incoming_scope_kind == FloodFilterPolicy::RULE_IN_SCOPE) {
      incoming_valid = input_name_terminated
          && isValidStoredFloodFilterScopeName(
              entry.incoming_scope_name);
    } else if (incoming_valid
        && FloodFilterPolicy::ruleUsesRegionList(entry.incoming_scope_kind)) {
      incoming_valid = input_name_terminated
          && FloodFilterPolicy::validRuleRegionList(
              entry.incoming_scope_name, RegionMap::is_name_char);
    } else if (incoming_valid) {
      incoming_valid = input_name_terminated
          && entry.incoming_scope_name[0] == 0;
    }

    bool channel_valid = FloodFilterPolicy::channelKeyLengthSupported(
        entry.channel_key_len);
    if (channel_valid && entry.channel_key_len == 0) {
      channel_valid = channel_name_terminated
          && entry.channel_name[0] == 0;
    } else if (channel_valid
        && FloodFilterPolicy::channelHashOnly(
            entry.channel_key_len)) {
      channel_valid = channel_name_terminated;
      if (channel_valid) {
        entry.channel_hash = entry.channel_secret[0];
        memset(&entry.channel_secret[1], 0,
               sizeof(entry.channel_secret) - 1);
        snprintf(entry.channel_name,
                 sizeof(entry.channel_name), "hash:%02X",
                 entry.channel_hash);
      }
    } else if (channel_valid) {
      channel_valid = channel_name_terminated
          && entry.channel_name[0] != 0;
      if (channel_valid) {
        mesh::Utils::sha256(&entry.channel_hash,
                            sizeof(entry.channel_hash),
                            entry.channel_secret,
                            entry.channel_key_len);
      }
    }
    if (channel_valid && entry.channel_key_len != 0) {
      channel_valid = entry.payload_type == FLOOD_PACKET_FILTER_ANY_TYPE
          || entry.payload_type == PAYLOAD_TYPE_GRP_TXT
          || entry.payload_type == PAYLOAD_TYPE_GRP_DATA;
    }

    // Keep malformed two-target records invalid; never silently select one.
    if (target_name_terminated && !(direct_target && region_target)) {
      entry.target_is_region = region_target;
      memcpy(entry.target_name, region_target ? stored_region_name : stored_scope_name,
             sizeof(entry.target_name));
    }
    bool path_valid = FloodRuleExtensions::validRuleFields(entry);
    bool action_valid = entry.drop_on_match || direct_target
        || region_target || entry.rate_limit_enabled
        || entry.stop_on_match || entry.retry_on_match;
    if (!((entry.payload_type <= PH_TYPE_MASK
              || entry.payload_type == FLOOD_PACKET_FILTER_ANY_TYPE)
          && entry.min_hops <= entry.max_hops
          && entry.max_hops <= FLOOD_PACKET_FILTER_MAX_HOPS
          && (!direct_target
              || isValidStoredFloodFilterScopeName(stored_scope_name))
          && target_name_terminated
          && (!region_target
              || isValidStoredFloodRuleRegionName(
                  stored_region_name))
          && !(direct_target && region_target)
          && !(entry.drop_on_match && (direct_target || region_target))
          && !(entry.drop_on_match && entry.rate_limit_enabled)
          && !(entry.drop_on_match && entry.retry_on_match)
          && (!entry.rate_limit_enabled
              || entry.rate_per_minute
                  < FLOOD_GROUP_MODERATION_RATE_UNLIMITED)
          && (!entry.scope_uses_slow_timing
              || direct_target || region_target)
          && incoming_valid && channel_valid && path_valid
          && action_valid)) {
      success = false;
    }
    if (success) {
      entry.target_is_region = region_target;
      memcpy(entry.target_name, region_target ? stored_region_name : stored_scope_name,
             sizeof(entry.target_name));
    }
    if (success && i >= flood_packet_filter_slots) active_overflow = true;
  }

  if (success && active_overflow) {
    // Do not activate only part of an operator's policy or discard the stored
    // transaction. A larger-capacity image can read it without data loss.
    memset(flood_packet_filters, 0,
           sizeof(FloodPacketFilterEntry) * flood_packet_filter_slots);
    file.close();
    flood_policy_capacity_limited = true;
    return FileState::CapacityExceeded;
  }

  // FPF7 keeps the forwarding rows byte-compatible with the room-server
  // engine. Repeater-only policy phases follow in a tagged extension so an
  // older FPF7 image can still be upgraded in place.
  if (success && version_7 && file.available() > 0) {
    static_assert(sizeof(FloodChannelScopeEntry) == 36,
                  "channel scope persistence requires 36-byte entries");
    uint8_t section_magic[4];
    uint8_t compatibility_slot = 0xFF;
    uint8_t compatibility_max_hops = FLOOD_CHANNEL_HOPS_ALL;
    uint8_t scope_count = 0;
    success = file.read(section_magic, sizeof(section_magic))
            == sizeof(section_magic)
        && memcmp(section_magic, FLOOD_POLICY_SECTION_MAGIC,
                  sizeof(section_magic)) == 0
        && file.read(&compatibility_slot, sizeof(compatibility_slot))
            == sizeof(compatibility_slot)
        && file.read(&compatibility_max_hops,
                     sizeof(compatibility_max_hops))
            == sizeof(compatibility_max_hops)
        && (compatibility_max_hops == FLOOD_CHANNEL_HOPS_ALL
            || (compatibility_max_hops >= 1
                && compatibility_max_hops <= 7))
        && file.read(&scope_count, sizeof(scope_count))
            == sizeof(scope_count);

    uint8_t retained_scope = scope_count < FLOOD_CHANNEL_SCOPE_SLOTS
        ? scope_count : FLOOD_CHANNEL_SCOPE_SLOTS;
    size_t retained_scope_bytes = (size_t)retained_scope
        * sizeof(FloodChannelScopeEntry);
    success = success
        && file.read((uint8_t*)floodChannelScopes(), retained_scope_bytes)
            == retained_scope_bytes;
    FloodChannelScopeEntry discarded_scope;
    for (uint16_t i = retained_scope; success && i < scope_count; i++) {
      success = file.read((uint8_t*)&discarded_scope,
                          sizeof(discarded_scope))
          == sizeof(discarded_scope);
    }

    uint8_t direct_count = 0;
    success = success
        && file.read(&direct_count, sizeof(direct_count))
            == sizeof(direct_count);
    uint8_t retained_direct = direct_count < FLOOD_CHANNEL_DIRECT_SCOPE_SLOTS
        ? direct_count : FLOOD_CHANNEL_DIRECT_SCOPE_SLOTS;
    for (uint16_t i = 0; success && i < direct_count; i++) {
      char direct_name[FLOOD_PACKET_FILTER_SCOPE_NAME_LEN];
      success = file.read((uint8_t*)direct_name, sizeof(direct_name))
          == sizeof(direct_name);
      if (success && direct_name[0] != 0
          && !isValidStoredFloodFilterScopeName(direct_name)) {
        success = false;
      }
      if (success && i < retained_direct) {
        memcpy(floodChannelDirectScopes()[i], direct_name,
               sizeof(direct_name));
      }
    }

    for (uint16_t i = 0; success && i < retained_scope; i++) {
      auto& entry = floodChannelScopes()[i];
      uint8_t selector =
          FloodFilterPolicy::channelScopeMatchSelectorValue(entry.selector);
      bool direct_target =
          FloodFilterPolicy::channelScopeUsesDirectTarget(entry.selector);
      if (entry.target_id == 0) {
        memset(&entry, 0, sizeof(entry));
      } else if (direct_target
          && (entry.target_id > retained_direct
              || floodChannelDirectScopes()[entry.target_id - 1][0] == 0)) {
        success = false;
      } else if (selector <= FLOOD_CHANNEL_SCOPE_OTHER_ANY) {
        entry.channel_hash = 0;
        memset(entry.secret, 0, sizeof(entry.secret));
      } else if (selector == CIPHER_KEY_SIZE || selector == PUB_KEY_SIZE) {
        mesh::Utils::sha256(&entry.channel_hash,
                            sizeof(entry.channel_hash), entry.secret,
                            selector);
        if (selector == CIPHER_KEY_SIZE) {
          memset(&entry.secret[CIPHER_KEY_SIZE], 0,
                 PUB_KEY_SIZE - CIPHER_KEY_SIZE);
        }
      } else {
        success = false;
      }
    }

    uint8_t blacklist_count = 0;
    success = success
        && file.read(&blacklist_count, sizeof(blacklist_count))
            == sizeof(blacklist_count)
        && blacklist_count <= FLOOD_PACKET_FILTER_BLACKLIST_MAX
        && file.read((uint8_t*)flood_packet_filter_blacklist,
                     blacklist_count * FLOOD_PACKET_FILTER_PATH_ID_SIZE)
            == blacklist_count * FLOOD_PACKET_FILTER_PATH_ID_SIZE;
    for (uint16_t i = 0; success && i < blacklist_count; i++) {
      for (uint16_t j = 0; j < i; j++) {
        if (memcmp(flood_packet_filter_blacklist[i],
                   flood_packet_filter_blacklist[j],
                   FLOOD_PACKET_FILTER_PATH_ID_SIZE) == 0) {
          success = false;
          break;
        }
      }
    }
    if (success && file.available() != 0) success = false;
    if (success && compatibility_slot != 0xFF) {
      success = compatibility_slot < count
          && compatibility_slot < flood_packet_filter_slots
          && isFloodChannelDataRule(loaded[compatibility_slot])
          && loaded[compatibility_slot].min_hops
              == (compatibility_max_hops == FLOOD_CHANNEL_HOPS_ALL
                  ? 0 : compatibility_max_hops + 1);
    }
    if (success) {
      flood_packet_filter_blacklist_count = blacklist_count;
      flood_channel_data_rule_slot = compatibility_slot;
      flood_channel_data_rule_max_hops = compatibility_max_hops;
      flood_policy_has_embedded_sections = true;
    }
  }
    file.close();
    if (!success) {
      if (flood_packet_filters) memset(flood_packet_filters, 0, sizeof(FloodPacketFilterEntry) * flood_packet_filter_slots);
      memset(floodChannelScopes(), 0, sizeof(floodChannelScopes()));
      memset(floodChannelDirectScopes(), 0,
             sizeof(floodChannelDirectScopes()));
      flood_packet_filter_blacklist_count = 0;
      memset(flood_packet_filter_blacklist, 0,
             sizeof(flood_packet_filter_blacklist));
      flood_channel_data_rule_slot = 0xFF;
      flood_channel_data_rule_max_hops = FLOOD_CHANNEL_HOPS_ALL;
      flood_policy_has_embedded_sections = false;
    }
    return success ? FileState::Valid : FileState::Invalid;
  };

  FileState primary = loadFile(FLOOD_PACKET_FILTER_FILE);
  if (primary == FileState::CapacityExceeded) return false;
  if (primary == FileState::Valid) {
    // A valid primary is already committed. Transaction remnants are stale.
    if (_fs->exists(FLOOD_PACKET_FILTER_TEMP_FILE))
      _fs->remove(FLOOD_PACKET_FILTER_TEMP_FILE);
    if (_fs->exists(FLOOD_PACKET_FILTER_BACKUP_FILE))
      _fs->remove(FLOOD_PACKET_FILTER_BACKUP_FILE);
    return true;
  }
  if (primary == FileState::Unreadable) {
    // The primary name is authoritative. Do not replace a file that the
    // filesystem reported but could not open.
    return false;
  }

  FileState temp = loadFile(FLOOD_PACKET_FILTER_TEMP_FILE);
  if (temp == FileState::CapacityExceeded) return false;
  if (temp == FileState::Valid) {
    // A complete temp is the newest transaction image. Never destroy an
    // unreadable primary, but still use the verified temp in RAM this boot.
    if (primary != FileState::Unreadable) {
      if (primary == FileState::Invalid)
        _fs->remove(FLOOD_PACKET_FILTER_FILE);
      if (!_fs->exists(FLOOD_PACKET_FILTER_FILE)
          && _fs->rename(FLOOD_PACKET_FILTER_TEMP_FILE,
                         FLOOD_PACKET_FILTER_FILE)) {
        if (_fs->exists(FLOOD_PACKET_FILTER_BACKUP_FILE))
          _fs->remove(FLOOD_PACKET_FILTER_BACKUP_FILE);
      }
    }
    return true;
  }

  FileState backup = loadFile(FLOOD_PACKET_FILTER_BACKUP_FILE);
  if (backup == FileState::CapacityExceeded) return false;
  if (backup == FileState::Valid) {
    if (primary != FileState::Unreadable) {
      if (primary == FileState::Invalid)
        _fs->remove(FLOOD_PACKET_FILTER_FILE);
      if (!_fs->exists(FLOOD_PACKET_FILTER_FILE)
          && _fs->rename(FLOOD_PACKET_FILTER_BACKUP_FILE,
                         FLOOD_PACKET_FILTER_FILE)) {
        if (temp != FileState::Unreadable
            && _fs->exists(FLOOD_PACKET_FILTER_TEMP_FILE))
          _fs->remove(FLOOD_PACKET_FILTER_TEMP_FILE);
      }
    }
    return true;
  }

  // No complete image survived. Install the normal safe defaults in RAM and
  // replace only files proven malformed; unreadable files are preserved.
  seedDefaultFloodPacketFilters();
  if (primary == FileState::Invalid) _fs->remove(FLOOD_PACKET_FILTER_FILE);
  if (temp == FileState::Invalid) _fs->remove(FLOOD_PACKET_FILTER_TEMP_FILE);
  if (backup == FileState::Invalid)
    _fs->remove(FLOOD_PACKET_FILTER_BACKUP_FILE);
  if (primary == FileState::Unreadable || temp == FileState::Unreadable
      || backup == FileState::Unreadable) {
    return false;
  }
  // Defer the first FPF7 write until legacy scope, blacklist, channel-data,
  // and channel-block settings have been imported into the same transaction.
  return true;
}

bool MyMesh::isFloodChannelDataRule(
    const FloodPacketFilterEntry& entry) const {
  bool valid_hops = entry.min_hops == 0
      || (entry.min_hops >= 2 && entry.min_hops <= 8);
  return entry.active
      && entry.transport_modes == FloodFilterPolicy::RULE_MODE_RADIO
      && entry.payload_type == PAYLOAD_TYPE_GRP_DATA
      && valid_hops
      && entry.max_hops == FLOOD_PACKET_FILTER_MAX_HOPS
      && !entry.suspend_on_temp_radio
      && entry.scopeName()[0] == 0
      && !entry.match_blacklisted_path
      && !entry.scope_uses_slow_timing
      && entry.incoming_scope_kind == FloodFilterPolicy::RULE_IN_ANY
      && entry.incoming_scope_name[0] == 0
      && entry.channel_key_len == 0
      && entry.channel_name[0] == 0
      && entry.path_hash_size == 0
      && entry.path_hops == 0
      && entry.regionName()[0] == 0
      && entry.drop_on_match
      && !entry.rate_limit_enabled
      && entry.priority == 0
      && !entry.stop_on_match
      && !entry.retry_on_match
      && !FloodRuleExtensions::hasFields(entry.extra);
}

int MyMesh::findFloodChannelDataRule() const {
  if (flood_channel_data_rule_slot >= flood_packet_filter_slots) return -1;
  return isFloodChannelDataRule(
      flood_packet_filters[flood_channel_data_rule_slot])
      ? flood_channel_data_rule_slot : -1;
}

static bool parseFloodChannelDataHopsValue(const char* value,
                                           uint8_t& max_hops) {
  value = skipFloodFilterSpaces(value);
  if (strcmp(value, "all") == 0) {
    max_hops = FLOOD_CHANNEL_HOPS_ALL;
    return true;
  }
  uint8_t parsed = 0;
  if (!parseFloodFilterUnsigned(value, 7, parsed)
      || parsed < 1 || parsed > 7) {
    return false;
  }
  max_hops = parsed;
  return true;
}

void MyMesh::formatFloodChannelDataHops(char* reply) const {
  if (flood_channel_data_rule_max_hops == FLOOD_CHANNEL_HOPS_ALL) {
    strcpy(reply, "> h=all");
  } else {
    snprintf(reply, 160, "> h>%u",
             (uint32_t)flood_channel_data_rule_max_hops);
  }
}

void MyMesh::formatFloodChannelData(char* reply) const {
  const char* state = findFloodChannelDataRule() >= 0 ? "off" : "on";
  if (flood_channel_data_rule_max_hops == FLOOD_CHANNEL_HOPS_ALL) {
    snprintf(reply, 160, "> %s h=all", state);
  } else {
    snprintf(reply, 160, "> %s h>%u", state,
             (uint32_t)flood_channel_data_rule_max_hops);
  }
}

void MyMesh::setFloodChannelData(const char* value, char* reply) {
  value = skipFloodFilterSpaces(value);
  bool enable = strcmp(value, "on") == 0;
  if (!enable && strcmp(value, "off") != 0) {
    strcpy(reply, "Error, must be on or off");
    return;
  }

  uint8_t previous_slot = flood_channel_data_rule_slot;
  int current = findFloodChannelDataRule();
  int slot = current;
  if (!enable && slot < 0) {
    for (int i = 0; i < flood_packet_filter_slots; i++) {
      if (!flood_packet_filters[i].active) {
        slot = i;
        break;
      }
    }
    if (slot < 0) {
      strcpy(reply, "Err - filter table full");
      return;
    }
  }

  FloodPacketFilterEntry previous;
  memset(&previous, 0, sizeof(previous));
  if (slot >= 0) previous = flood_packet_filters[slot];
  if (enable) {
    if (current >= 0) {
      memset(&flood_packet_filters[current], 0,
             sizeof(flood_packet_filters[current]));
    }
    flood_channel_data_rule_slot = 0xFF;
  } else {
    auto& entry = flood_packet_filters[slot];
    memset(&entry, 0, sizeof(entry));
    entry.active = true;
    entry.payload_type = PAYLOAD_TYPE_GRP_DATA;
    entry.min_hops = flood_channel_data_rule_max_hops
            == FLOOD_CHANNEL_HOPS_ALL
        ? 0 : flood_channel_data_rule_max_hops + 1;
    entry.max_hops = FLOOD_PACKET_FILTER_MAX_HOPS;
    entry.incoming_scope_kind = FloodFilterPolicy::RULE_IN_ANY;
    entry.drop_on_match = true;
    flood_channel_data_rule_slot = (uint8_t)slot;
  }

  if (!saveFloodPacketFilters()) {
    flood_channel_data_rule_slot = previous_slot;
    if (slot >= 0) flood_packet_filters[slot] = previous;
    strcpy(reply, "Err - unable to save flood.channel.data rule");
    return;
  }
  if (slot >= 0 && !FloodFilterPolicy::sameRuleConfiguration(previous, flood_packet_filters[slot]))
    flood_rule_activity.clearRule(slot);
  _prefs.flood_channel_data_enabled = enable ? 1 : 0;
  _prefs.flood_channel_data_max_hops = flood_channel_data_rule_max_hops;
  _cli.savePrefs(_fs, PrefsSaveRouting::Scope::Common);
  strcpy(reply, "OK");
}

void MyMesh::setFloodChannelDataHops(const char* value, char* reply) {
  uint8_t max_hops = FLOOD_CHANNEL_HOPS_ALL;
  if (!parseFloodChannelDataHopsValue(value, max_hops)) {
    strcpy(reply, "Error, must be all or 1-7");
    return;
  }

  uint8_t previous_max_hops = flood_channel_data_rule_max_hops;
  int slot = findFloodChannelDataRule();
  uint8_t previous_min_hops = slot >= 0
      ? flood_packet_filters[slot].min_hops : 0;
  flood_channel_data_rule_max_hops = max_hops;
  if (slot >= 0) {
    flood_packet_filters[slot].min_hops = max_hops
            == FLOOD_CHANNEL_HOPS_ALL
        ? 0 : max_hops + 1;
  }
  if (!saveFloodPacketFilters()) {
    flood_channel_data_rule_max_hops = previous_max_hops;
    if (slot >= 0) flood_packet_filters[slot].min_hops = previous_min_hops;
    strcpy(reply, "Err - unable to save flood.channel.data rule");
    return;
  }
  if (slot >= 0 && flood_packet_filters[slot].min_hops != previous_min_hops)
    flood_rule_activity.clearRule(slot);
  _prefs.flood_channel_data_max_hops = max_hops;
  _cli.savePrefs(_fs, PrefsSaveRouting::Scope::Common);
  strcpy(reply, "OK");
}

bool MyMesh::migrateLegacyFloodChannelData() {
  flood_channel_data_rule_slot = 0xFF;
  flood_channel_data_rule_max_hops = _prefs.flood_channel_data_max_hops;
  if (_prefs.flood_channel_data_enabled) return true;

  int slot = -1;
  for (int i = 0; i < flood_packet_filter_slots; i++) {
    if (!flood_packet_filters[i].active) {
      slot = i;
      break;
    }
  }
  if (slot < 0) {
    MESH_DEBUG_PRINTLN(
        "legacy flood.channel.data migration skipped: FPF7 table full");
    return false;
  }

  auto& entry = flood_packet_filters[slot];
  memset(&entry, 0, sizeof(entry));
  entry.active = true;
  entry.payload_type = PAYLOAD_TYPE_GRP_DATA;
  entry.min_hops = flood_channel_data_rule_max_hops
          == FLOOD_CHANNEL_HOPS_ALL
      ? 0 : flood_channel_data_rule_max_hops + 1;
  entry.max_hops = FLOOD_PACKET_FILTER_MAX_HOPS;
  entry.incoming_scope_kind = FloodFilterPolicy::RULE_IN_ANY;
  entry.drop_on_match = true;
  flood_channel_data_rule_slot = (uint8_t)slot;
  return true;
}

bool MyMesh::importLegacyFloodPolicySections() {
  if (flood_policy_has_embedded_sections) return true;
  if (_fs == NULL
      || !loadFloodPacketFilterBlacklist()
      || !loadFloodChannelScopes()
      || !migrateLegacyFloodChannelData()
      || !migrateLegacyFloodChannelBlocks()) {
    MESH_DEBUG_PRINTLN("FPF7 legacy policy import deferred");
    return false;
  }
  if (!saveFloodPacketFilters()) {
    MESH_DEBUG_PRINTLN("FPF7 legacy policy import save failed");
    return false;
  }

  // The FPF7 image is now authoritative. Failed removals are harmless: the
  // embedded-section marker prevents importing stale files again.
  if (_fs->exists(FLOOD_PACKET_FILTER_BLACKLIST_FILE))
    _fs->remove(FLOOD_PACKET_FILTER_BLACKLIST_FILE);
  if (_fs->exists(FLOOD_CHANNEL_SCOPE_FILE))
    _fs->remove(FLOOD_CHANNEL_SCOPE_FILE);
  if (_fs->exists(FLOOD_CHANNEL_SCOPE_TEMP_FILE))
    _fs->remove(FLOOD_CHANNEL_SCOPE_TEMP_FILE);
  if (_fs->exists(LEGACY_FLOOD_CHANNEL_BLOCK_FILE))
    _fs->remove(LEGACY_FLOOD_CHANNEL_BLOCK_FILE);
  return true;
}

bool MyMesh::migrateLegacyFloodChannelBlocks() {
  if (_fs == NULL || !_fs->exists(LEGACY_FLOOD_CHANNEL_BLOCK_FILE)) {
    return true;
  }

  struct LegacyRow {
    uint8_t active;
    uint8_t key_len;
    uint8_t max_hops;
    uint8_t secret[PUB_KEY_SIZE];
    char name[LEGACY_FLOOD_CHANNEL_BLOCK_NAME_LEN];
  };
  LegacyRow rows[LEGACY_FLOOD_CHANNEL_BLOCK_SLOTS];
  memset(rows, 0, sizeof(rows));

  File file = openFloodSettingsRead(_fs, LEGACY_FLOOD_CHANNEL_BLOCK_FILE);
  if (!file) return false;

  uint8_t magic[4];
  uint8_t count = 0;
  bool success = file.read(magic, sizeof(magic)) == sizeof(magic)
      && memcmp(magic, "FCB2", sizeof(magic)) == 0
      && file.read(&count, sizeof(count)) == sizeof(count)
      && count <= LEGACY_FLOOD_CHANNEL_BLOCK_SLOTS;
  for (int i = 0; success && i < count; i++) {
    uint8_t ignored_hash_prefix[FLOOD_CHANNEL_KEY_PREFIX_LEN];
    success = file.read(&rows[i].active, sizeof(rows[i].active))
            == sizeof(rows[i].active)
        && file.read(&rows[i].key_len, sizeof(rows[i].key_len))
            == sizeof(rows[i].key_len)
        && file.read(&rows[i].max_hops, sizeof(rows[i].max_hops))
            == sizeof(rows[i].max_hops)
        && file.read(ignored_hash_prefix, sizeof(ignored_hash_prefix))
            == sizeof(ignored_hash_prefix)
        && file.read(rows[i].secret, sizeof(rows[i].secret))
            == sizeof(rows[i].secret)
        && file.read((uint8_t*)rows[i].name, sizeof(rows[i].name))
            == sizeof(rows[i].name);
    if (!success || rows[i].active > 1) break;
    if (rows[i].active
        && !((rows[i].key_len == CIPHER_KEY_SIZE
                || rows[i].key_len == PUB_KEY_SIZE)
            && memchr(rows[i].name, 0, sizeof(rows[i].name)) != NULL
            && rows[i].name[0] != 0
            && (rows[i].max_hops == FLOOD_CHANNEL_HOPS_ALL
                || rows[i].max_hops
                    == LEGACY_FLOOD_CHANNEL_BLOCK_HOPS_INHERIT
                || (rows[i].max_hops >= 1 && rows[i].max_hops <= 7)))) {
      success = false;
    }
  }
  file.close();
  if (!success) {
    MESH_DEBUG_PRINTLN("legacy channel-block migration skipped: invalid file");
    return false;
  }

  uint8_t append_slots[LEGACY_FLOOD_CHANNEL_BLOCK_SLOTS];
  uint8_t append_count = 0;
  for (int row_index = 0; row_index < count; row_index++) {
    const LegacyRow& row = rows[row_index];
    if (!row.active) continue;

    uint8_t effective_max_hops = row.max_hops;
    if (effective_max_hops == LEGACY_FLOOD_CHANNEL_BLOCK_HOPS_INHERIT) {
      effective_max_hops = _prefs.legacy_flood_channel_block_max_hops;
    }
    uint8_t min_hops = effective_max_hops == FLOOD_CHANNEL_HOPS_ALL
        ? 0 : effective_max_hops + 1;

    bool duplicate = false;
    int free_slot = -1;
    for (int i = 0; i < flood_packet_filter_slots; i++) {
      const auto& entry = flood_packet_filters[i];
      if (!entry.active) {
        if (free_slot < 0) free_slot = i;
        continue;
      }
      duplicate = entry.payload_type == FLOOD_PACKET_FILTER_ANY_TYPE
          && entry.transport_modes == FloodFilterPolicy::RULE_MODE_RADIO
          && entry.min_hops == min_hops
          && entry.max_hops == FLOOD_PACKET_FILTER_MAX_HOPS
          && !entry.suspend_on_temp_radio
          && entry.scopeName()[0] == 0
          && !entry.match_blacklisted_path
          && !entry.scope_uses_slow_timing
          && entry.incoming_scope_kind == FloodFilterPolicy::RULE_IN_ANY
          && entry.incoming_scope_name[0] == 0
          && entry.channel_key_len == row.key_len
          && memcmp(entry.channel_secret, row.secret, row.key_len) == 0
          && entry.path_hash_size == 0 && entry.path_hops == 0
          && entry.regionName()[0] == 0
          && entry.drop_on_match && !entry.rate_limit_enabled
          && !entry.stop_on_match;
      if (duplicate) break;
    }
    if (duplicate) continue;
    if (free_slot < 0) {
      for (int i = 0; i < append_count; i++) {
        memset(&flood_packet_filters[append_slots[i]], 0,
               sizeof(flood_packet_filters[append_slots[i]]));
      }
      MESH_DEBUG_PRINTLN(
          "legacy channel-block migration skipped: FPF7 table full");
      return false;
    }

    auto& entry = flood_packet_filters[free_slot];
    memset(&entry, 0, sizeof(entry));
    entry.active = true;
    entry.payload_type = FLOOD_PACKET_FILTER_ANY_TYPE;
    entry.min_hops = min_hops;
    entry.max_hops = FLOOD_PACKET_FILTER_MAX_HOPS;
    entry.incoming_scope_kind = FloodFilterPolicy::RULE_IN_ANY;
    entry.channel_key_len = row.key_len;
    memcpy(entry.channel_secret, row.secret, sizeof(entry.channel_secret));
    if (entry.channel_key_len == CIPHER_KEY_SIZE) {
      memset(&entry.channel_secret[CIPHER_KEY_SIZE], 0,
             PUB_KEY_SIZE - CIPHER_KEY_SIZE);
    }
    mesh::Utils::sha256(&entry.channel_hash, sizeof(entry.channel_hash),
                        entry.channel_secret, entry.channel_key_len);
    StrHelper::strncpy(entry.channel_name, row.name,
                       sizeof(entry.channel_name));
    entry.drop_on_match = true;
    append_slots[append_count++] = (uint8_t)free_slot;
  }

  return true;
}

bool MyMesh::saveFloodPacketFilters(bool empty_scope_phase,
                                    bool empty_forward_phase) {
  if (_fs == NULL) return false;
  if (flood_policy_capacity_limited) return false;
  // Without a rule table there is nothing to persist. Writing the file anyway
  // would replace the operator's stored ruleset with an empty one.
  if (flood_packet_filter_slots == 0) return false;
  // Recovery owns transaction remnants; overwriting one could erase the only
  // complete image after a failed publish boundary.
  if (_fs->exists(FLOOD_PACKET_FILTER_TEMP_FILE)
      || _fs->exists(FLOOD_PACKET_FILTER_BACKUP_FILE)) {
    return false;
  }
  File file = openFloodSettingsWrite(_fs, FLOOD_PACKET_FILTER_TEMP_FILE);
  if (!file) return false;

  size_t bytes_written = 0;
  uint32_t write_hash = 2166136261UL;
  auto writeExact = [&file, &bytes_written, &write_hash](
      const void* source, size_t len) {
    const uint8_t* data = (const uint8_t*)source;
    if (file.write(data, len) != len) return false;
    bytes_written += len;
    write_hash = updateFloodSettingsHash(write_hash, data, len);
    return true;
  };

  const uint8_t count = FloodFilterPolicy::forwardPersistenceCount(
      flood_packet_filters, flood_packet_filter_slots,
      empty_forward_phase);
  const bool version_8 = FloodRuleExtensions::tableUsesExtensions(
      flood_packet_filters, count);
  const uint8_t magic[4] = {'F', 'P', 'F', version_8 ? uint8_t('8') : uint8_t('7')};
  bool success = writeExact(magic, sizeof(magic))
      && writeExact(&count, sizeof(count));
  for (int i = 0; success && i < count; i++) {
    const auto& entry = flood_packet_filters[i];
    uint8_t active = FloodFilterPolicy::encodeStoredRuleActive(
        entry.active, entry.transport_modes);
    uint8_t suspend_on_temp_radio = entry.suspend_on_temp_radio ? 1 : 0;
    uint8_t match_blacklisted_path = entry.match_blacklisted_path ? 1 : 0;
    uint8_t scope_requires_region_match =
        entry.incoming_scope_kind == FloodFilterPolicy::RULE_IN_ALLOWED
            ? 1 : 0;
    uint8_t scope_uses_slow_timing =
        entry.scope_uses_slow_timing ? 1 : 0;
    uint8_t drop_on_match = entry.drop_on_match ? 1 : 0;
    uint8_t rate_limit_enabled = entry.rate_limit_enabled ? 1 : 0;
    uint8_t stop_on_match = entry.stop_on_match ? 1 : 0;
    uint8_t stored_rule_channel =
        FloodFilterPolicy::encodeStoredRuleChannel(
            entry.channel_key_len, entry.retry_on_match);
    success = writeExact(&active, sizeof(active))
        && writeExact(&entry.payload_type, sizeof(entry.payload_type))
        && writeExact(&entry.min_hops, sizeof(entry.min_hops))
        && writeExact(&entry.max_hops, sizeof(entry.max_hops))
        && writeExact(&suspend_on_temp_radio, sizeof(suspend_on_temp_radio))
        && writeExact(entry.scopeName(), sizeof(entry.scopeName()))
        && writeExact(&match_blacklisted_path,
                      sizeof(match_blacklisted_path))
        && writeExact(&scope_requires_region_match,
                      sizeof(scope_requires_region_match))
        && writeExact(&scope_uses_slow_timing,
                      sizeof(scope_uses_slow_timing))
        && writeExact(&entry.incoming_scope_kind,
                      sizeof(entry.incoming_scope_kind))
        && writeExact(entry.incoming_scope_name,
                      sizeof(entry.incoming_scope_name))
        && writeExact(&stored_rule_channel, sizeof(stored_rule_channel))
        && writeExact(entry.channel_secret, sizeof(entry.channel_secret))
        && writeExact(entry.channel_name, sizeof(entry.channel_name))
        && writeExact(&entry.path_hash_size, sizeof(entry.path_hash_size))
        && writeExact(&entry.path_hops, sizeof(entry.path_hops))
        && writeExact(entry.path, sizeof(entry.path))
        && writeExact(&drop_on_match, sizeof(drop_on_match))
        && writeExact(&rate_limit_enabled, sizeof(rate_limit_enabled))
        && writeExact(&entry.rate_per_minute, sizeof(entry.rate_per_minute))
        && writeExact(entry.regionName(),
                      sizeof(entry.regionName()))
        && writeExact(&entry.priority, sizeof(entry.priority))
        && writeExact(&stop_on_match, sizeof(stop_on_match));
    if (success && version_8) {
      success = FloodRuleExtensions::writeFields(writeExact, entry.extra);
    }
  }
  static_assert(FLOOD_CHANNEL_SCOPE_SLOTS <= 255,
                "FPF7 scope phase count is one byte");
  static_assert(FLOOD_CHANNEL_DIRECT_SCOPE_SLOTS <= 255,
                "FPF7 direct-scope count is one byte");
  static_assert(sizeof(FloodChannelScopeEntry) == 36,
                "channel scope persistence requires 36-byte entries");
  const uint8_t section_magic[4] = {'F', 'P', 'S', '1'};
  const uint8_t channel_data_slot = empty_forward_phase
      ? 0xFF : flood_channel_data_rule_slot;
  uint8_t scope_count = 0;
  uint8_t direct_count = 0;
  if (!empty_scope_phase) {
    for (uint16_t i = 0; i < FLOOD_CHANNEL_SCOPE_SLOTS; i++) {
      if (floodChannelScopes()[i].target_id != 0) {
        scope_count = (uint8_t)(i + 1U);
      }
    }
    for (uint16_t i = 0; i < FLOOD_CHANNEL_DIRECT_SCOPE_SLOTS; i++) {
      if (floodChannelDirectScopes()[i][0] != 0) {
        direct_count = (uint8_t)(i + 1U);
      }
    }
  }
  success = success
      && writeExact(section_magic, sizeof(section_magic))
      && writeExact(&channel_data_slot, sizeof(channel_data_slot))
      && writeExact(&flood_channel_data_rule_max_hops,
                    sizeof(flood_channel_data_rule_max_hops))
      && writeExact(&scope_count, sizeof(scope_count));
  if (success && scope_count != 0) {
    success = writeExact(floodChannelScopes(),
                         scope_count * sizeof(FloodChannelScopeEntry));
  }
  success = success && writeExact(&direct_count, sizeof(direct_count));
  if (success && direct_count != 0) {
    success = writeExact(floodChannelDirectScopes(),
                         direct_count
                             * FLOOD_PACKET_FILTER_SCOPE_NAME_LEN);
  }
  success = success
      && writeExact(&flood_packet_filter_blacklist_count,
                    sizeof(flood_packet_filter_blacklist_count));
  if (success && flood_packet_filter_blacklist_count != 0) {
    success = writeExact(
        flood_packet_filter_blacklist,
        flood_packet_filter_blacklist_count
            * FLOOD_PACKET_FILTER_PATH_ID_SIZE);
  }
  file.close();
  if (!success || !verifyFloodSettingsWrite(
          _fs, FLOOD_PACKET_FILTER_TEMP_FILE, bytes_written, write_hash)) {
    _fs->remove(FLOOD_PACKET_FILTER_TEMP_FILE);
    return false;
  }

  if (_fs->exists(FLOOD_PACKET_FILTER_FILE)
      && !_fs->rename(FLOOD_PACKET_FILTER_FILE,
                      FLOOD_PACKET_FILTER_BACKUP_FILE)) {
    _fs->remove(FLOOD_PACKET_FILTER_TEMP_FILE);
    return false;
  }
  if (!_fs->rename(FLOOD_PACKET_FILTER_TEMP_FILE,
                   FLOOD_PACKET_FILTER_FILE)) {
    // Keep both the verified new image and the old backup for boot recovery.
    return false;
  }
  if (_fs->exists(FLOOD_PACKET_FILTER_BACKUP_FILE))
    _fs->remove(FLOOD_PACKET_FILTER_BACKUP_FILE);
  flood_policy_has_embedded_sections = true;
  return true;
}
#else
bool MyMesh::loadFloodPacketFilters() {
  if (flood_packet_filter_slots == 0) return false;
  if (flood_packet_filters) memset(flood_packet_filters, 0, sizeof(FloodPacketFilterEntry) * flood_packet_filter_slots);
  if (_fs == NULL) {
    seedDefaultFloodPacketFilters();
    return true;
  }
  if (!_fs->exists(FLOOD_PACKET_FILTER_FILE)) {
    seedDefaultFloodPacketFilters();
    return saveFloodPacketFilters();
  }

  File file = openFloodSettingsRead(_fs, FLOOD_PACKET_FILTER_FILE);
  if (!file) return false;

  FloodPacketFilterEntry* loaded = flood_packet_filters;
  uint8_t magic[4];
  uint8_t count = 0;
  bool success = file.read(magic, sizeof(magic)) == sizeof(magic);
  bool version_6 = success && memcmp(magic, "FPF6", sizeof(magic)) == 0;
  success = version_6
      && file.read(&count, sizeof(count)) == sizeof(count)
      && count <= flood_packet_filter_slots;

  for (int i = 0; success && i < count; i++) {
    uint8_t active = 0;
    uint8_t suspend_on_temp_radio = 0;
    uint8_t match_blacklisted_path = 0;
    uint8_t scope_requires_region_match = 0;
    uint8_t scope_uses_slow_timing = 0;
    success = file.read(&active, sizeof(active)) == sizeof(active);
    success = success && file.read(&loaded[i].payload_type, sizeof(loaded[i].payload_type)) == sizeof(loaded[i].payload_type);
    success = success && file.read(&loaded[i].min_hops, sizeof(loaded[i].min_hops)) == sizeof(loaded[i].min_hops);
    success = success && file.read(&loaded[i].max_hops, sizeof(loaded[i].max_hops)) == sizeof(loaded[i].max_hops);
    success = success && file.read(&suspend_on_temp_radio,
                                    sizeof(suspend_on_temp_radio))
        == sizeof(suspend_on_temp_radio);
    success = success && file.read((uint8_t*)loaded[i].scopeName(),
                                    sizeof(loaded[i].scopeName()))
        == sizeof(loaded[i].scopeName());
    success = success
        && memchr(loaded[i].scopeName(), 0, sizeof(loaded[i].scopeName())) != NULL;
    success = success && file.read(&match_blacklisted_path,
                                    sizeof(match_blacklisted_path))
        == sizeof(match_blacklisted_path);
    success = success && file.read(&scope_requires_region_match,
                                    sizeof(scope_requires_region_match))
        == sizeof(scope_requires_region_match);
    success = success && file.read(&scope_uses_slow_timing,
                                    sizeof(scope_uses_slow_timing))
        == sizeof(scope_uses_slow_timing);
    loaded[i].active = active != 0;
    loaded[i].suspend_on_temp_radio = suspend_on_temp_radio != 0;
    loaded[i].match_blacklisted_path = match_blacklisted_path != 0;
    loaded[i].scope_requires_region_match = scope_requires_region_match != 0;
    loaded[i].scope_uses_slow_timing = scope_uses_slow_timing != 0;
    if (success && (active > 1 || suspend_on_temp_radio > 1
        || match_blacklisted_path > 1 || scope_requires_region_match > 1
        || scope_uses_slow_timing > 1
        || (!loaded[i].active
            && (loaded[i].suspend_on_temp_radio || loaded[i].scopeName()[0] != 0
                || loaded[i].match_blacklisted_path
                || loaded[i].scope_requires_region_match
                || loaded[i].scope_uses_slow_timing)))) {
      success = false;
    }
    if (success && loaded[i].active
        && !((loaded[i].payload_type <= PH_TYPE_MASK
                || loaded[i].payload_type == FLOOD_PACKET_FILTER_ANY_TYPE)
            && loaded[i].min_hops <= loaded[i].max_hops
            && loaded[i].max_hops <= FLOOD_PACKET_FILTER_MAX_HOPS
            && (loaded[i].scopeName()[0] == 0
                || isValidStoredFloodFilterScopeName(loaded[i].scopeName()))
            && (!loaded[i].scope_requires_region_match
                || loaded[i].scopeName()[0] != 0)
            && (!loaded[i].scope_uses_slow_timing
                || loaded[i].scopeName()[0] != 0))) {
      success = false;
    }
    if (success && loaded[i].scopeName()[0] != 0) {
      StrHelper::strzcpy(loaded[i].scopeName(), loaded[i].scopeName(),
                         sizeof(loaded[i].scopeName()));
    }
  }
  file.close();

  // A truncated or invalid file fails open; filtering must never be enabled by corrupt bytes.
  if (!success && flood_packet_filters) memset(flood_packet_filters, 0, sizeof(FloodPacketFilterEntry) * flood_packet_filter_slots);
  return success;
}

bool MyMesh::saveFloodPacketFilters(bool empty_scope_phase,
                                    bool empty_forward_phase) {
  (void)empty_scope_phase;
  if (_fs == NULL) return false;
  // As above: never replace a stored ruleset with an empty file.
  if (flood_packet_filter_slots == 0) return false;
  File file = openFloodSettingsWrite(_fs, FLOOD_PACKET_FILTER_FILE);
  if (!file) return false;

  const uint8_t magic[4] = {'F', 'P', 'F', '6'};
  uint8_t count = flood_packet_filter_slots;
  bool success = file.write(magic, sizeof(magic)) == sizeof(magic)
      && file.write(&count, sizeof(count)) == sizeof(count);
  FloodPacketFilterEntry empty_entry;
  memset(&empty_entry, 0, sizeof(empty_entry));
  for (int i = 0; success && i < flood_packet_filter_slots; i++) {
    const auto& entry = empty_forward_phase
        ? empty_entry : flood_packet_filters[i];
    uint8_t active = entry.active ? 1 : 0;
    uint8_t suspend_on_temp_radio = entry.suspend_on_temp_radio ? 1 : 0;
    uint8_t match_blacklisted_path = entry.match_blacklisted_path ? 1 : 0;
    uint8_t scope_requires_region_match =
        entry.scope_requires_region_match ? 1 : 0;
    uint8_t scope_uses_slow_timing =
        entry.scope_uses_slow_timing ? 1 : 0;
    success = file.write(&active, sizeof(active)) == sizeof(active);
    success = success && file.write(&entry.payload_type, sizeof(entry.payload_type)) == sizeof(entry.payload_type);
    success = success && file.write(&entry.min_hops, sizeof(entry.min_hops)) == sizeof(entry.min_hops);
    success = success && file.write(&entry.max_hops, sizeof(entry.max_hops)) == sizeof(entry.max_hops);
    success = success && file.write(&suspend_on_temp_radio, sizeof(suspend_on_temp_radio)) == sizeof(suspend_on_temp_radio);
    success = success && file.write((const uint8_t*)entry.scopeName(),
                                    sizeof(entry.scopeName())) == sizeof(entry.scopeName());
    success = success && file.write(&match_blacklisted_path,
                                    sizeof(match_blacklisted_path))
        == sizeof(match_blacklisted_path);
    success = success && file.write(&scope_requires_region_match,
                                    sizeof(scope_requires_region_match))
        == sizeof(scope_requires_region_match);
    success = success && file.write(&scope_uses_slow_timing,
                                    sizeof(scope_uses_slow_timing))
        == sizeof(scope_uses_slow_timing);
  }
  file.close();
  return success;
}
#endif

bool MyMesh::floodPacketFilterBlacklistMatches(const mesh::Packet* packet) const {
  static_assert(FLOOD_PACKET_FILTER_PATH_ID_SIZE
                    == FloodFilterPolicy::BLACKLIST_ID_SIZE,
                "flood filter blacklist ID sizes must agree");
  return FloodFilterPolicy::pathMatchesBlacklist(
      packet, (const uint8_t*)flood_packet_filter_blacklist,
      flood_packet_filter_blacklist_count);
}

#if MESH_ENABLE_FLOOD_RULE_ENGINE
bool MyMesh::floodPacketFilterFieldsMatch(
    const FloodPacketFilterEntry& entry, const mesh::Packet* packet,
    bool incoming_is_scoped, uint16_t incoming_transport_code,
    bool incoming_region_allowed,
    const RegionEntry* incoming_region, uint8_t context) const {
  if (!entry.active || !FloodFilterPolicy::ruleModeMatches(
          entry.transport_modes, context, packet, entry.extra.route)
      || !FloodRuleExtensions::matchesEnvelope(entry.extra, packet, context)) return false;
  if (!FloodFilterPolicy::channelKeyLengthSupported(
          entry.channel_key_len)) return false;
  if (entry.suspend_on_temp_radio && isAnyTempRadioActive()) return false;
  if (entry.match_blacklisted_path && !floodPacketFilterBlacklistMatches(packet)) {
    return false;
  }
  if (!FloodFilterPolicy::pathHashBytesMatch(entry.path_hash_size, packet->getPathHashSize())
      || !FloodRuleExtensions::pathMatches(entry.extra,
          packet, entry.path_hash_size, entry.path_hops, entry.path)) {
    return false;
  }

  uint8_t type = packet->getPayloadType();
  uint8_t hops = packet->getPathHashCount();
  if ((entry.payload_type != FLOOD_PACKET_FILTER_ANY_TYPE && entry.payload_type != type)
      || (packet->isRouteFlood() ? hops < entry.min_hops || hops > entry.max_hops
          : entry.min_hops != 0 || entry.max_hops != FLOOD_PACKET_FILTER_MAX_HOPS)) {
    return false;
  }

  if (FloodFilterPolicy::ruleUsesRegionList(entry.incoming_scope_kind)) {
    const bool listed = FloodFilterPolicy::ruleRegionListContains(
        entry.incoming_scope_name, incoming_region ? incoming_region->name : nullptr);
    if (listed == (entry.incoming_scope_kind == FloodFilterPolicy::RULE_IN_NOT_REGION)) return false;
  } else {
    uint16_t wanted_transport_code = 0;
    if (entry.incoming_scope_kind == FloodFilterPolicy::RULE_IN_SCOPE) {
      TransportKey incoming_scope;
      deriveFloodFilterScopeKey(entry.incoming_scope_name, incoming_scope);
      wanted_transport_code = incoming_scope.calcTransportCode(packet);
    }
    if (!FloodFilterPolicy::ruleIncomingScopeMatches(
            entry.incoming_scope_kind, incoming_is_scoped,
            incoming_transport_code, incoming_region_allowed,
            wanted_transport_code)) {
      return false;
    }
  }

  if (entry.channel_key_len != 0) {
    if ((type != PAYLOAD_TYPE_GRP_TXT && type != PAYLOAD_TYPE_GRP_DATA)
        || packet->payload_len
            < PATH_HASH_SIZE + CIPHER_MAC_SIZE + CIPHER_BLOCK_SIZE
        || ((packet->payload_len - PATH_HASH_SIZE - CIPHER_MAC_SIZE)
            % CIPHER_BLOCK_SIZE) != 0
        || packet->payload[0] != entry.channel_hash) {
      return false;
    }
  }

  return true;
}

bool MyMesh::hasFloodPacketFilterRetryRules() const {
  for (int i = 0; i < flood_packet_filter_slots; i++) {
    if (flood_packet_filters[i].active && !flood_packet_filters[i].extra.disabled
        && flood_packet_filters[i].retry_on_match) return true;
  }
  return false;
}

bool MyMesh::floodPacketFilterAllowsRetry(uint64_t match_mask, uint64_t* actions) const {
  for (int i = 0; i < flood_packet_filter_slots; i++) {
    if ((match_mask & ((uint64_t)1U << i)) != 0
        && flood_packet_filters[i].retry_on_match) {
      mesh::flood_activity::mark(actions, i);
      return true;
    }
  }
  return false;
}

int MyMesh::nextFloodPacketFilterMatch(uint64_t match_mask,
                                       uint64_t visited_mask) const {
  uint8_t priorities[FLOOD_PACKET_FILTER_SLOTS];
  uint8_t specificities[FLOOD_PACKET_FILTER_SLOTS];
  for (int i = 0; i < flood_packet_filter_slots; i++) {
    priorities[i] = flood_packet_filters[i].priority;
    specificities[i] = FloodFilterPolicy::channelMatcherSpecificity(
        flood_packet_filters[i].channel_key_len);
  }
  return FloodFilterPolicy::nextOrderedRule(
      match_mask, visited_mask, priorities, specificities,
      flood_packet_filter_slots);
}

bool MyMesh::resolveFloodPacketFilterTargetRegion(
    const char* name, TransportKey& scope,
    const char*& canonical_name) {
  if (name == NULL || name[0] == 0) return false;
  RegionEntry* region = region_map.findByName(name);
  if (region == NULL || region->isWildcard()
      || (region->flags & REGION_DENY_FLOOD) != 0
      || region_map.getTransportKeysFor(*region, &scope, 1) <= 0
      || scope.isNull()) {
    return false;
  }
  canonical_name = region->name;
  return true;
}

uint64_t MyMesh::applyFloodPacketFilterStop(uint64_t match_mask, uint64_t* actions) {
  uint8_t priorities[FLOOD_PACKET_FILTER_SLOTS];
  uint8_t specificities[FLOOD_PACKET_FILTER_SLOTS];
  uint8_t stop_flags[FLOOD_PACKET_FILTER_SLOTS];
  for (int i = 0; i < flood_packet_filter_slots; i++) {
    priorities[i] = flood_packet_filters[i].priority;
    const auto& entry = flood_packet_filters[i];
    specificities[i] = FloodFilterPolicy::channelMatcherSpecificity(
        entry.channel_key_len);
    bool region_usable = true;
    if (entry.regionName()[0] != 0) {
      TransportKey scope;
      const char* canonical_name = NULL;
      region_usable = resolveFloodPacketFilterTargetRegion(
          entry.regionName(), scope, canonical_name);
    }
    stop_flags[i] = FloodFilterPolicy::stopActionApplies(
        entry.stop_on_match, entry.regionName()[0] != 0,
        region_usable) ? 1 : 0;
  }
  return FloodFilterPolicy::truncateRulesAtStop(
      match_mask, priorities, specificities, stop_flags,
      flood_packet_filter_slots, actions);
}

uint64_t MyMesh::evaluateFloodPacketFilterMatches(
    const mesh::Packet* packet, bool incoming_region_allowed,
    const RegionEntry* incoming_region, uint8_t context, uint64_t* actions) {
  static_assert(FLOOD_PACKET_FILTER_SLOTS < 64,
                "flood filter mask reserves bit 63 for exhausted pattern work");
  if (packet == NULL) return 0;
  bool incoming_is_scoped =
      packet->getRouteType() == ROUTE_TYPE_TRANSPORT_FLOOD
      || packet->getRouteType() == ROUTE_TYPE_TRANSPORT_DIRECT;
  uint16_t incoming_transport_code = incoming_is_scoped
      ? packet->transport_codes[0] : 0;
  FloodFilterPolicy::ChannelAuth channel_auth[FLOOD_PACKET_FILTER_SLOTS] = {};
  uint32_t pattern_work = 131072;
  uint64_t matches = 0;
  for (int i = 0; i < flood_packet_filter_slots; i++) {
    const auto& entry = flood_packet_filters[i];
    if (!floodPacketFilterFieldsMatch(
            entry, packet, incoming_is_scoped, incoming_transport_code,
            incoming_region_allowed, incoming_region, context)) {
      continue;
    }
    if (entry.extra.battery_max_plus_one
        && !FloodRuleExtensions::matchesBattery(entry.extra, _cli.forwardingBatteryPercent())) continue;
    if (!FloodFilterPolicy::matchesChannel(flood_packet_filters, i, packet, channel_auth)) continue;
    bool budget_exceeded = false;
    const bool content_matched = FloodRuleExtensions::matchesContent(
        entry.extra, packet, entry.channel_secret, entry.channel_key_len,
        &pattern_work, false, &budget_exceeded);
    if (budget_exceeded) return uint64_t(1) << 63;
    if (content_matched
        && (entry.extra.probability == 0 || entry.extra.probability == 100
            || FloodRuleExtensions::matchesProbability(
                entry.extra, FloodRuleExtensions::probabilityRoll(
                    packet, flood_filter_probability_seed, i, context))))
      matches |= (uint64_t)1U << i;
  }
  return applyFloodPacketFilterStop(matches, actions);
}

bool MyMesh::applyFloodPacketFilterScope(mesh::Packet* packet,
                                         uint64_t match_mask,
                                         bool& scope_set,
                                         bool& fast_track,
                                         bool log_change, uint64_t* actions) {
  scope_set = false;
  fast_track = false;
  if (packet == NULL || !packet->isRouteFlood()) return false;

  uint64_t visited = 0;
  while (true) {
    int i = nextFloodPacketFilterMatch(match_mask, visited);
    if (i < 0) break;
    visited |= (uint64_t)1U << i;
    const auto& entry = flood_packet_filters[i];
    if (entry.scopeName()[0] == 0
        && entry.regionName()[0] == 0) {
      continue;
    }

    TransportKey scope;
    const char* target_name = entry.scopeName();
    if (entry.scopeName()[0] != 0) {
      deriveFloodFilterScopeKey(entry.scopeName(), scope);
    } else {
      if (!resolveFloodPacketFilterTargetRegion(
              entry.regionName(), scope, target_name)) {
        continue;
      }
    }
    uint16_t transport_code = scope.calcTransportCode(packet);
    bool scope_changed =
        FloodFilterPolicy::setTransportScope(packet, transport_code);

    scope_set = true;
    fast_track = FloodFilterPolicy::fastTrackScopeChange(
        scope_changed, entry.scope_uses_slow_timing);
    if (scope_changed) mesh::flood_activity::mark(actions, i);
    if (scope_changed && log_change) {
      MESH_DEBUG_PRINTLN("flood.filter set scope slot=%d type=%d hops=%d scope=%s tx=%s",
                         i + 1, packet->getPayloadType(), packet->getPathHashCount(),
                         target_name,
                         entry.scope_uses_slow_timing ? "slow" : "fast");
    }
    return scope_changed;
  }
  return false;
}

bool MyMesh::shouldBlockFloodPacketForward(const mesh::Packet* packet,
                                            uint64_t match_mask, uint64_t* actions) const {
  if (packet == NULL) return false;
  if (match_mask & (uint64_t(1) << 63)) return true;
  uint8_t type = packet->getPayloadType();
  uint8_t hops = packet->getPathHashCount();

  uint64_t visited = 0;
  while (true) {
    int i = nextFloodPacketFilterMatch(match_mask, visited);
    if (i < 0) break;
    visited |= (uint64_t)1U << i;
    const auto& entry = flood_packet_filters[i];
    if (entry.drop_on_match
        || (entry.rate_limit_enabled && FloodFilterPolicy::rateLimitReached(entry, packet, _ms->getMillis()))) {
      mesh::flood_activity::mark(actions, i);
      MESH_DEBUG_PRINTLN("allowPacketForward: flood.filter matched slot=%d type=%d hops=%d",
                         i + 1, type, hops);
      return true;
    }
  }
  return false;
}

void MyMesh::commitFloodPacketFilterRates(const mesh::Packet* packet,
                                          uint64_t match_mask) {
  if (packet == NULL) return;
  uint32_t now = _ms->getMillis();
  for (int i = 0; i < flood_packet_filter_slots; i++) {
    auto& entry = flood_packet_filters[i];
    if (match_mask & (uint64_t(1) << i))
      FloodFilterPolicy::commitRate(entry, packet, now);
  }
}
#else
bool MyMesh::floodPacketFilterFieldsMatch(
    const FloodPacketFilterEntry& entry, const mesh::Packet* packet,
    bool incoming_is_scoped, uint16_t incoming_transport_code,
    bool incoming_region_allowed,
    const RegionEntry* incoming_region, uint8_t context) const {
  (void)context;
  (void)incoming_is_scoped;
  (void)incoming_transport_code;
  (void)incoming_region_allowed;
  (void)incoming_region;
  if (!entry.active || packet == NULL || !packet->isRouteFlood()) return false;
  if (entry.suspend_on_temp_radio && isAnyTempRadioActive()) return false;
  if (entry.match_blacklisted_path
      && !floodPacketFilterBlacklistMatches(packet)) return false;

  uint8_t type = packet->getPayloadType();
  uint8_t hops = packet->getPathHashCount();
  return (entry.payload_type == FLOOD_PACKET_FILTER_ANY_TYPE
          || entry.payload_type == type)
      && hops >= entry.min_hops && hops <= entry.max_hops;
}

uint64_t MyMesh::evaluateFloodPacketFilterMatches(
    const mesh::Packet* packet, bool incoming_region_allowed,
    const RegionEntry* incoming_region, uint8_t context, uint64_t*) {
  (void)context;
  (void)incoming_region;
  uint64_t matches = 0;
  for (int i = 0; i < flood_packet_filter_slots; i++) {
    const auto& entry = flood_packet_filters[i];
    if (floodPacketFilterFieldsMatch(entry, packet, false, 0,
                                     incoming_region_allowed, NULL)
        && (!entry.scope_requires_region_match
            || incoming_region_allowed)) {
      matches |= (uint64_t)1U << i;
    }
  }
  return matches;
}

bool MyMesh::applyFloodPacketFilterScope(mesh::Packet* packet,
                                         uint64_t match_mask,
                                         bool& scope_set,
                                         bool& fast_track,
                                         bool log_change, uint64_t* actions) {
  scope_set = false;
  fast_track = false;
  if (packet == NULL || !packet->isRouteFlood()) return false;
  for (int i = 0; i < flood_packet_filter_slots; i++) {
    const auto& entry = flood_packet_filters[i];
    if ((match_mask & ((uint64_t)1U << i)) == 0
        || entry.scopeName()[0] == 0) continue;

    TransportKey scope;
    deriveFloodFilterScopeKey(entry.scopeName(), scope);
    bool scope_changed = FloodFilterPolicy::setTransportScope(
        packet, scope.calcTransportCode(packet));
    scope_set = true;
    fast_track = FloodFilterPolicy::fastTrackScopeChange(
        scope_changed, entry.scope_uses_slow_timing);
    if (scope_changed) mesh::flood_activity::mark(actions, i);
    if (scope_changed && log_change) {
      MESH_DEBUG_PRINTLN("flood.filter set scope slot=%d type=%d hops=%d scope=%s tx=%s",
                         i + 1, packet->getPayloadType(),
                         packet->getPathHashCount(), entry.scopeName(),
                         entry.scope_uses_slow_timing ? "slow" : "fast");
    }
    return scope_changed;
  }
  return false;
}

bool MyMesh::shouldBlockFloodPacketForward(const mesh::Packet* packet,
                                            uint64_t match_mask, uint64_t* actions) const {
  if (packet == NULL || !packet->isRouteFlood()) return false;
  uint8_t type = packet->getPayloadType();
  uint8_t hops = packet->getPathHashCount();
  for (int i = 0; i < flood_packet_filter_slots; i++) {
    const auto& entry = flood_packet_filters[i];
    if ((match_mask & ((uint64_t)1U << i)) != 0
        && entry.scopeName()[0] == 0) {
      mesh::flood_activity::mark(actions, i);
      MESH_DEBUG_PRINTLN("allowPacketForward: flood.filter matched slot=%d type=%d hops=%d range=%d-%d",
                         i + 1, type, hops, entry.min_hops,
                         entry.max_hops);
      return true;
    }
  }
  return false;
}

void MyMesh::commitFloodPacketFilterRates(const mesh::Packet* packet,
                                          uint64_t match_mask) {
  (void)match_mask;
  (void)packet;
}
#endif

#if MESH_ENABLE_FLOOD_RULE_ENGINE
static bool floodRuleRegionNamePresent(const RegionMap& map,
                                       const char* name) {
  for (int i = 0; i < map.getCount(); i++) {
    const RegionEntry* region = map.getByIdx(i);
    if (region != NULL
        && RegionNameUtils::equivalent(region->name, name)) return true;
  }
  return false;
}

void MyMesh::formatFloodPacketFilterDetail(int index, char* reply, size_t reply_len, bool compact) const {
  if (index < 0 || index >= flood_packet_filter_slots || !flood_packet_filters[index].active) {
    snprintf(reply, reply_len, "Err - empty filter slot");
    return;
  }
  const auto& entry = flood_packet_filters[index];
  if (compact || FloodRuleExtensions::hasFields(entry.extra) || entry.path_hops > 3) {
    FloodRuleCLI::formatCompact(reply, reply_len, index + 1, entry);
    return;
  }
  char hops[12];
  char prefix[32];
  char incoming[48];
  char action[64];
  char rate[24];
  char retry[10];
  char hashbytes[16] = {};
  if (entry.path_hops == 0 && entry.path_hash_size != 0)
    snprintf(hashbytes, sizeof(hashbytes), " hashbytes=%s",
             FloodFilterPolicy::pathHashBytesName(entry.path_hash_size));
  formatFloodFilterHopSpec(hops, sizeof(hops), entry.min_hops, entry.max_hops);
  if (entry.match_blacklisted_path) {
    strcpy(prefix, "blacklist");
  } else {
    formatFloodModerationPath(prefix, sizeof(prefix), entry.path_hash_size,
                              entry.path_hops, entry.path);
  }

  switch (entry.incoming_scope_kind) {
    case FloodFilterPolicy::RULE_IN_NONE:
      strcpy(incoming, "none");
      break;
    case FloodFilterPolicy::RULE_IN_SCOPED:
      strcpy(incoming, "scoped");
      break;
    case FloodFilterPolicy::RULE_IN_ALLOWED:
      strcpy(incoming, "allowed");
      break;
    case FloodFilterPolicy::RULE_IN_UNKNOWN:
      strcpy(incoming, "unknown");
      break;
    case FloodFilterPolicy::RULE_IN_SCOPE:
      snprintf(incoming, sizeof(incoming), "scope:%s",
               entry.incoming_scope_name);
      break;
    case FloodFilterPolicy::RULE_IN_REGION: {
      snprintf(incoming, sizeof(incoming), "region:%s%s",
               entry.incoming_scope_name,
               strchr(entry.incoming_scope_name, ',') || floodRuleRegionNamePresent(
                   region_map, entry.incoming_scope_name) ? "" : "?");
      break;
    }
    case FloodFilterPolicy::RULE_IN_NOT_REGION:
      snprintf(incoming, sizeof(incoming), "!region:%s", entry.incoming_scope_name);
      break;
    default:
      strcpy(incoming, "any");
      break;
  }

  action[0] = 0;
  if (entry.drop_on_match) {
    strcpy(action, "drop");
  } else if (entry.scopeName()[0] != 0) {
    snprintf(action, sizeof(action), "scope=%s", entry.scopeName());
  } else if (entry.regionName()[0] != 0) {
    snprintf(action, sizeof(action), "region=%s%s",
             entry.regionName(),
             floodRuleRegionNamePresent(
                 region_map, entry.regionName()) ? "" : "?");
  }
  rate[0] = 0;
  if (entry.rate_limit_enabled) {
    snprintf(rate, sizeof(rate), "%srate=%u/min",
             action[0] == 0 ? "" : " ",
             (unsigned int)entry.rate_per_minute);
  }
  retry[0] = 0;
  if (entry.retry_on_match) {
    snprintf(retry, sizeof(retry), "%sretry",
             action[0] == 0 && rate[0] == 0 ? "" : " ");
  }
  int written = snprintf(
      reply, reply_len,
      "> %d type=%s mode=%s hops=%s channel=%s prefix=%s%s in=%s %s%s%s priority=%u%s%s%s",
      index + 1, floodFilterPayloadTypeName(entry.payload_type),
      FloodFilterPolicy::ruleModeName(entry.transport_modes), hops,
      entry.channel_key_len == 0 ? "*" : entry.channel_name,
      prefix, hashbytes, incoming, action, rate, retry,
      (unsigned int)entry.priority,
      entry.stop_on_match ? " stop" : "",
      entry.scope_uses_slow_timing ? " tx=slow" : "",
      entry.suspend_on_temp_radio ? " suspend=tempradio" : "");
  if (written >= 0 && (size_t)written < reply_len) return;

  FloodRuleCLI::formatCompact(reply, reply_len, index + 1, entry);
}

void MyMesh::formatFloodPacketFilters(const char* args, char* reply, bool compact) const {
  if (flood_policy_capacity_limited) {
    snprintf(reply, 160,
             "Err - saved rules exceed this image's %u slots; install an image with more rule slots",
             (unsigned)flood_packet_filter_slots);
    return;
  }
  const char* selector = skipFloodFilterSpaces(args);
  if (*selector == '.') selector = skipFloodFilterSpaces(selector + 1);
  if (*selector != 0) {
    const char* field = strchr(selector, ' ');
    if (field) {
      char slot_text[4];
      const size_t length = size_t(field - selector);
      uint8_t slot = 0;
      if (!length || length >= sizeof(slot_text)) {
        strcpy(reply, "Err - invalid rule slot"); return;
      }
      memcpy(slot_text, selector, length); slot_text[length] = 0;
      field = skipFloodFilterSpaces(field);
      if (!parseFloodFilterUnsigned(slot_text, flood_packet_filter_slots, slot)
          || !slot || !flood_packet_filters[slot - 1].active) {
        strcpy(reply, MESH_CLI_REPLY_TEXT("Err - rule slot is empty", "Err - empty rule slot"));
      } else {
        FloodRuleExtensions::formatSelector(flood_packet_filters[slot - 1].extra, field,
                                            floodFilterAsciiEqual, reply, 160);
      }
      return;
    }
    uint8_t slot;
    if (!parseFloodFilterUnsigned(selector, flood_packet_filter_slots, slot) || slot == 0) {
      snprintf(reply, 160, MESH_CLI_REPLY_TEXT("Err - filter slot must be 1-%d", "Err - filter slot: 1-%d"), flood_packet_filter_slots);
      return;
    }
    formatFloodPacketFilterDetail(slot - 1, reply, 160, compact);
    return;
  }

  size_t used = (size_t)snprintf(reply, 160, ">");
  int active_count = 0;
  bool truncated = false;
  for (int i = 0; i < flood_packet_filter_slots; i++) {
    const auto& entry = flood_packet_filters[i];
    if (!entry.active) continue;
    active_count++;
    char hops[12];
    char item[120];
    char target[44];
    char priority[8];
    formatFloodFilterHopSpec(hops, sizeof(hops), entry.min_hops, entry.max_hops);
    if (entry.drop_on_match) {
      strcpy(target, "!drop");
    } else if (entry.scopeName()[0] != 0) {
      snprintf(target, sizeof(target), ">%s", entry.scopeName());
    } else if (entry.regionName()[0] != 0) {
      snprintf(target, sizeof(target), ">r:%s",
               entry.regionName());
    } else {
      target[0] = 0;
    }
    priority[0] = 0;
    if (entry.priority != 0) {
      snprintf(priority, sizeof(priority), "^%u",
               (unsigned int)entry.priority);
    }
    snprintf(item, sizeof(item), " %d=%s~%s@%s%s%s%s%s%s%s%s%s%s%s",
             i + 1, floodFilterPayloadTypeName(entry.payload_type),
             FloodFilterPolicy::ruleModeName(entry.transport_modes), hops,
             entry.match_blacklisted_path ? "?blacklist" : "",
             target, priority,
             entry.stop_on_match ? "~stop" : "",
             entry.rate_limit_enabled ? "~rate" : "",
             entry.retry_on_match ? "~retry" : "",
             entry.scope_uses_slow_timing ? "~slow" : "",
             entry.suspend_on_temp_radio ? "~tempradio" : "",
             i == findFloodChannelDataRule() ? "~data" : "",
             entry.extra.disabled ? "~off" : "");
    size_t item_len = strlen(item);
    if (used + item_len >= 156) {
      truncated = true;
      break;
    }
    memcpy(&reply[used], item, item_len + 1);
    used += item_len;
  }
  if (active_count == 0) {
    strcpy(reply, "> off");
  } else if (truncated) {
    StrHelper::strncpy(&reply[used], " ...", 160 - used);
  }
}

void MyMesh::setFloodPacketFilter(const char* args, char* reply,
                                  bool require_explicit_action) {
  const char* cursor = skipFloodFilterSpaces(args);
  int requested_slot = -1;
  if (*cursor == '.') {
    cursor++;
    const char* slot_start = cursor;
    while (*cursor >= '0' && *cursor <= '9') cursor++;
    size_t slot_len = (size_t)(cursor - slot_start);
    char slot_text[8];
    if (slot_len == 0 || slot_len >= sizeof(slot_text)) {
      snprintf(reply, 160, MESH_CLI_REPLY_TEXT("Err - filter slot must be 1-%d", "Err - filter slot: 1-%d"), flood_packet_filter_slots);
      return;
    }
    memcpy(slot_text, slot_start, slot_len);
    slot_text[slot_len] = 0;
    uint8_t slot;
    if (!parseFloodFilterUnsigned(slot_text, flood_packet_filter_slots, slot) || slot == 0) {
      snprintf(reply, 160, MESH_CLI_REPLY_TEXT("Err - filter slot must be 1-%d", "Err - filter slot: 1-%d"), flood_packet_filter_slots);
      return;
    }
    requested_slot = slot - 1;
    if (*cursor != ' ') {
      strcpy(reply, FLOOD_PACKET_FILTER_USAGE);
      return;
    }
  }
  cursor = skipFloodFilterSpaces(cursor);
  if (requested_slot >= 0) {
    const char* state = cursor;
    if (!strncmp(state, "enabled=", 8)) state += 8;
    else if (!strncmp(state, "e=", 2)) state += 2;
    if (state != cursor || !strcmp(state, "on") || !strcmp(state, "off")) {
      uint8_t disabled;
      if (!FloodRuleExtensions::enabledValue(state, disabled)) {
        strcpy(reply, MESH_CLI_REPLY_TEXT("Err - enabled is on or off", "Err - enabled: on|off")); return;
      }
      auto& entry = flood_packet_filters[requested_slot];
      if (!entry.active) { strcpy(reply, "Err - empty filter slot"); return; }
      const uint8_t previous = entry.extra.disabled;
      const uint8_t previous_channel_data_slot = flood_channel_data_rule_slot;
      entry.extra.disabled = disabled;
      // Editing the compatibility row through fr gives it the same ordinary
      // rule ownership as replacing that row through the full setter.
      if (previous != disabled && requested_slot == flood_channel_data_rule_slot)
        flood_channel_data_rule_slot = 0xFF;
      if (previous != disabled && !saveFloodPacketFilters()) {
        entry.extra.disabled = previous;
        flood_channel_data_rule_slot = previous_channel_data_slot;
        strcpy(reply, "Err - filter save unconfirmed; reboot may differ"); return;
      }
      strcpy(reply, disabled ? "OK - rule disabled" : "OK - rule enabled"); return;
    }
  }
  char params[256];
  if (strlen(cursor) >= sizeof(params)) {
    strcpy(reply, MESH_CLI_REPLY_TEXT("Err - rule parameters too long", "Err - rule params too long"));
    return;
  }

  strcpy(params, cursor);
  char* tokens[26];
  const int token_count = FloodRuleExtensions::tokenize(params, tokens, 26);
  if (token_count <= 0) {
    strcpy(reply, FLOOD_PACKET_FILTER_USAGE);
    return;
  }

  uint8_t payload_type;
  const char* type_text = floodFilterAsciiStartsWith(tokens[0], "type=")
      ? tokens[0] + strlen("type=")
      : floodFilterAsciiStartsWith(tokens[0], "t=") ? tokens[0] + 2 : tokens[0];
  if (!parseFloodFilterPayloadType(type_text, payload_type)) {
    strcpy(reply, MESH_CLI_REPLY_TEXT("Err - packet type must be name, any, 0-15, or 0x00-0x0F", "Err - type: name|any|0-15|0x00-0x0F"));
    return;
  }

  uint8_t min_hops = 0;
  uint8_t max_hops = FLOOD_PACKET_FILTER_MAX_HOPS;
  bool hops_set = false;
  bool suspend_on_temp_radio = false;
  bool match_blacklisted_path = false;
  bool path_set = false;
  uint8_t path_hash_size = 0;
  bool hashbytes_set = false;
  uint8_t hashbytes = 0;
  uint8_t path_hops = 0;
  uint8_t path[FLOOD_PACKET_FILTER_PATH_PREFIX_BYTES_MAX];
  memset(path, 0, sizeof(path));
  uint8_t incoming_scope_kind = FloodFilterPolicy::RULE_IN_ANY;
  char incoming_scope_name[FLOOD_PACKET_FILTER_SCOPE_NAME_LEN];
  memset(incoming_scope_name, 0, sizeof(incoming_scope_name));
  bool incoming_set = false;
  uint8_t channel_key_len = 0;
  uint8_t channel_hash = 0;
  uint8_t channel_secret[PUB_KEY_SIZE];
  memset(channel_secret, 0, sizeof(channel_secret));
  char channel_name[FLOOD_GROUP_MODERATION_NAME_LEN];
  memset(channel_name, 0, sizeof(channel_name));
  bool channel_set = false;
  bool scope_timing_set = false;
  bool scope_uses_slow_timing = false;
  char scope_name[FLOOD_PACKET_FILTER_SCOPE_NAME_LEN];
  memset(scope_name, 0, sizeof(scope_name));
  char target_region_name[FLOOD_PACKET_FILTER_SCOPE_NAME_LEN];
  memset(target_region_name, 0, sizeof(target_region_name));
  bool target_set = false;
  bool drop_on_match = false;
  bool drop_set = false;
  bool rate_limit_enabled = false;
  uint16_t rate_per_minute = 0;
  uint8_t priority = 0;
  bool priority_set = false;
  bool stop_on_match = false;
  bool retry_on_match = false;
  uint8_t transport_modes = FloodFilterPolicy::RULE_MODE_RADIO;
  bool mode_set = false;
  FloodRuleExtensions::Fields extra{};
  uint8_t extra_seen = 0;
  for (int i = 1; i < token_count; i++) {
    const int extended = FloodRuleExtensions::parseToken(tokens[i], extra, extra_seen, reply);
    if (extended < 0) return;
    if (extended > 0) continue;
    if (floodFilterAsciiStartsWith(tokens[i], "mode=")
        || floodFilterAsciiStartsWith(tokens[i], "m=")) {
      if (mode_set) {
        strcpy(reply, FLOOD_PACKET_FILTER_DUPLICATE);
        return;
      }
      const char* value = strchr(tokens[i], '=') + 1;
      if (!FloodFilterPolicy::parseRuleModes(value, transport_modes)) {
        strcpy(reply, MESH_CLI_REPLY_TEXT("Err - mode is radio, bridge, cross, or bridge,cross", "Err - mode: radio|bridge|cross|bridge,cross"));
        return;
      }
      mode_set = true;
    } else if (floodFilterAsciiEqual(tokens[i], "suspend=tempradio")) {
      if (suspend_on_temp_radio) {
        strcpy(reply, FLOOD_PACKET_FILTER_DUPLICATE);
        return;
      }
      suspend_on_temp_radio = true;
    } else if (floodFilterAsciiStartsWith(tokens[i], "f=")) {
      const char* flags = tokens[i] + 2;
      if (*flags == 0) {
        strcpy(reply, MESH_CLI_REPLY_TEXT("Err - compact flags are s, t, and/or r", "Err - flags: s|t|r (combinable)"));
        return;
      }
      while (*flags != 0) {
        if (*flags == 's' || *flags == 'S') {
          if (scope_timing_set) {
            strcpy(reply, FLOOD_PACKET_FILTER_DUPLICATE);
            return;
          }
          scope_timing_set = true;
          scope_uses_slow_timing = true;
        } else if (*flags == 't' || *flags == 'T') {
          if (suspend_on_temp_radio) {
            strcpy(reply, FLOOD_PACKET_FILTER_DUPLICATE);
            return;
          }
          suspend_on_temp_radio = true;
        } else if (*flags == 'r' || *flags == 'R') {
          if (retry_on_match) {
            strcpy(reply, FLOOD_PACKET_FILTER_DUPLICATE);
            return;
          }
          retry_on_match = true;
        } else {
          strcpy(reply, MESH_CLI_REPLY_TEXT("Err - compact flags are s, t, and/or r", "Err - flags: s|t|r (combinable)"));
          return;
        }
        flags++;
      }
    } else if (floodFilterAsciiEqual(tokens[i], "path=blacklist")
        || floodFilterAsciiEqual(tokens[i], "p=blacklist")
        || floodFilterAsciiEqual(tokens[i], "p=bl")) {
      if (path_set) {
        strcpy(reply, FLOOD_PACKET_FILTER_DUPLICATE);
        return;
      }
      path_set = true;
      match_blacklisted_path = true;
    } else if (floodFilterAsciiEqual(tokens[i], "require=region")) {
      if (incoming_set) {
        strcpy(reply, FLOOD_PACKET_FILTER_DUPLICATE);
        return;
      }
      incoming_set = true;
      incoming_scope_kind = FloodFilterPolicy::RULE_IN_ALLOWED;
    } else if (floodFilterAsciiStartsWith(tokens[i], "in=")
        || floodFilterAsciiStartsWith(tokens[i], "i=")) {
      if (incoming_set) {
        strcpy(reply, FLOOD_PACKET_FILTER_DUPLICATE);
        return;
      }
      incoming_set = true;
      const bool compact = floodFilterAsciiStartsWith(tokens[i], "i=");
      const char* value = tokens[i] + (compact ? 2 : strlen("in="));
      const bool negate_region = *value == '!';
      const char* region_value = value + negate_region;
      if (floodFilterAsciiEqual(value, "any")
          || (compact && floodFilterAsciiEqual(value, "*"))) {
        incoming_scope_kind = FloodFilterPolicy::RULE_IN_ANY;
      } else if (floodFilterAsciiEqual(value, "none")
          || floodFilterAsciiEqual(value, "unscoped")
          || (compact && floodFilterAsciiEqual(value, "n"))) {
        incoming_scope_kind = FloodFilterPolicy::RULE_IN_NONE;
      } else if (floodFilterAsciiEqual(value, "scoped")) {
        incoming_scope_kind = FloodFilterPolicy::RULE_IN_SCOPED;
      } else if (compact && floodFilterAsciiEqual(value, "s")) {
        incoming_scope_kind = FloodFilterPolicy::RULE_IN_SCOPED;
      } else if (floodFilterAsciiEqual(value, "allowed")
          || floodFilterAsciiEqual(value, "known")
          || (compact && floodFilterAsciiEqual(value, "a"))) {
        incoming_scope_kind = FloodFilterPolicy::RULE_IN_ALLOWED;
      } else if (floodFilterAsciiEqual(value, "unknown")
          || (compact && floodFilterAsciiEqual(value, "u"))) {
        incoming_scope_kind = FloodFilterPolicy::RULE_IN_UNKNOWN;
      } else if (floodFilterAsciiStartsWith(value, "scope:")
          || (compact && floodFilterAsciiStartsWith(value, "s:"))) {
        incoming_scope_kind = FloodFilterPolicy::RULE_IN_SCOPE;
        if (!normalizeFloodFilterScopeName(
                value + (floodFilterAsciiStartsWith(value, "scope:")
                    ? strlen("scope:") : 2), incoming_scope_name,
                sizeof(incoming_scope_name))) {
          strcpy(reply, "Err - bad incoming scope name");
          return;
        }
      } else if (floodFilterAsciiStartsWith(region_value, "region:")
          || (compact && floodFilterAsciiStartsWith(region_value, "r:"))) {
        const char* names = region_value + (floodFilterAsciiStartsWith(region_value, "region:")
            ? strlen("region:") : 2);
        if (!FloodFilterPolicy::parseRuleRegionList(region_map, names, incoming_scope_name)) {
          strcpy(reply, "Err - invalid incoming region list (max 31 bytes)");
          return;
        }
        incoming_scope_kind = negate_region ? FloodFilterPolicy::RULE_IN_NOT_REGION
                                            : FloodFilterPolicy::RULE_IN_REGION;
      } else {
        strcpy(reply, "Err - in=any|none|scoped|allowed|unknown|scope:name|[!]region:name[,name...]");
        return;
      }
    } else if (floodFilterAsciiStartsWith(tokens[i], "priority=")
        || floodFilterAsciiStartsWith(tokens[i], "pri=")) {
      if (priority_set) {
        strcpy(reply, FLOOD_PACKET_FILTER_DUPLICATE);
        return;
      }
      const char* value = strchr(tokens[i], '=') + 1;
      uint32_t parsed = 0;
      if (!parseFloodModerationUnsigned(value, 255, parsed)) {
        strcpy(reply, "Err - priority must be 0-255");
        return;
      }
      priority = (uint8_t)parsed;
      priority_set = true;
    } else if (floodFilterAsciiEqual(tokens[i], "stop")
        || floodFilterAsciiEqual(tokens[i], "s")
        || floodFilterAsciiEqual(tokens[i], "action=stop")) {
      if (stop_on_match) {
        strcpy(reply, FLOOD_PACKET_FILTER_DUPLICATE);
        return;
      }
      stop_on_match = true;
    } else if (floodFilterAsciiEqual(tokens[i], "retry")
        || floodFilterAsciiEqual(tokens[i], "r")
        || floodFilterAsciiEqual(tokens[i], "retry=on")
        || floodFilterAsciiEqual(tokens[i], "retry=allow")
        || floodFilterAsciiEqual(tokens[i], "action=retry")) {
      if (retry_on_match) {
        strcpy(reply, FLOOD_PACKET_FILTER_DUPLICATE);
        return;
      }
      retry_on_match = true;
    } else if (floodFilterAsciiStartsWith(tokens[i], "tx=")) {
      if (scope_timing_set) {
        strcpy(reply, FLOOD_PACKET_FILTER_DUPLICATE);
        return;
      }
      if (floodFilterAsciiEqual(tokens[i], "tx=slow")) {
        scope_uses_slow_timing = true;
      } else if (!floodFilterAsciiEqual(tokens[i], "tx=fast")) {
        strcpy(reply, MESH_CLI_REPLY_TEXT("Err - tx timing must be fast or slow", "Err - tx: fast|slow"));
        return;
      }
      scope_timing_set = true;
    } else if (floodFilterAsciiStartsWith(tokens[i], "scope=")
        || floodFilterAsciiStartsWith(tokens[i], "s=")) {
      if (target_set || drop_set) {
        strcpy(reply, FLOOD_PACKET_FILTER_DUPLICATE);
        return;
      }
      if (!normalizeFloodFilterScopeName(strchr(tokens[i], '=') + 1,
                                         scope_name, sizeof(scope_name))) {
        strcpy(reply, MESH_CLI_REPLY_TEXT("Err - scope must be a public name of at most 30 characters", "Err - scope: public name, max 30 chars"));
        return;
      }
      target_set = true;
    } else if (floodFilterAsciiStartsWith(tokens[i], "region=")
        || floodFilterAsciiStartsWith(tokens[i], "r=")) {
      if (target_set || drop_set) {
        strcpy(reply, FLOOD_PACKET_FILTER_DUPLICATE);
        return;
      }
      RegionEntry* region = region_map.findByNamePrefix(
          strchr(tokens[i], '=') + 1);
      TransportKey target_scope;
      if (region == NULL || region->isWildcard()
          || (region->flags & REGION_DENY_FLOOD) != 0
          || region_map.getTransportKeysFor(*region, &target_scope, 1) <= 0
          || target_scope.isNull()) {
        strcpy(reply, "Err - bad target region");
        return;
      }
      StrHelper::strzcpy(target_region_name, region->name,
                         sizeof(target_region_name));
      target_set = true;
    } else if (floodFilterAsciiEqual(tokens[i], "allow")
        || floodFilterAsciiEqual(tokens[i], "forward")
        || floodFilterAsciiEqual(tokens[i], "a")
        || floodFilterAsciiEqual(tokens[i], "action=allow")
        || floodFilterAsciiEqual(tokens[i], "action=forward")) {
      if (stop_on_match) {
        strcpy(reply, FLOOD_PACKET_FILTER_DUPLICATE); return;
      }
      stop_on_match = true;
    } else if (floodFilterAsciiEqual(tokens[i], "drop")
        || floodFilterAsciiEqual(tokens[i], "d")
        || floodFilterAsciiEqual(tokens[i], "action=drop")) {
      if (drop_set || target_set) {
        strcpy(reply, FLOOD_PACKET_FILTER_DUPLICATE);
        return;
      }
      drop_on_match = true;
      drop_set = true;
    } else if (floodFilterAsciiStartsWith(tokens[i], "rate=")
        || floodFilterAsciiStartsWith(tokens[i], "q=")) {
      if (rate_limit_enabled) {
        strcpy(reply, FLOOD_PACKET_FILTER_DUPLICATE);
        return;
      }
      char rate_text[24];
      const bool compact = floodFilterAsciiStartsWith(tokens[i], "q=");
      const char* value = tokens[i] + (compact ? 2 : strlen("rate="));
      if (strlen(value) >= sizeof(rate_text)) {
        strcpy(reply, "Err - rate value too long");
        return;
      }
      StrHelper::strncpy(rate_text, value, sizeof(rate_text));
      char* slash = strchr(rate_text, '/');
      if ((!compact && slash == NULL)
          || (slash != NULL && !(strcmp(slash, "/min") == 0
              || strcmp(slash, "/m") == 0))) {
        strcpy(reply, "Err - rate format is X/min");
        return;
      }
      if (slash != NULL) *slash = 0;
      uint32_t parsed = 0;
      if (!parseFloodModerationUnsigned(
              rate_text, FLOOD_GROUP_MODERATION_RATE_UNLIMITED - 1,
              parsed)) {
        strcpy(reply, "Err - rate must be 0-65534/min");
        return;
      }
      rate_per_minute = (uint16_t)parsed;
      rate_limit_enabled = true;
    } else if (floodFilterAsciiStartsWith(tokens[i], "channel=")
        || floodFilterAsciiStartsWith(tokens[i], "c=")) {
      if (channel_set) {
        strcpy(reply, FLOOD_PACKET_FILTER_DUPLICATE);
        return;
      }
      channel_set = true;
      const char* value = tokens[i]
          + (floodFilterAsciiStartsWith(tokens[i], "c=")
              ? 2 : strlen("channel="));
      if (FloodRuleCLI::isChannelReference(value)) {
        if (!FloodRuleCLI::copyChannelReference(value, flood_packet_filters,
                flood_packet_filter_slots, channel_key_len, channel_hash,
                channel_secret, channel_name, sizeof(channel_name))) {
          strcpy(reply, MESH_CLI_REPLY_TEXT("Err - unknown or ambiguous channel key reference; use the original key", "Err - ambiguous/unknown channel key reference; use original key"));
          return;
        }
      } else if (!floodFilterAsciiEqual(value, "*")) {
        if (value[0] == '#'
            && strlen(value) >= sizeof(channel_name)) {
          strcpy(reply, "Err - channel name is too long");
          return;
        }
        uint8_t hash_prefix[FLOOD_CHANNEL_KEY_PREFIX_LEN];
        if (!parseFloodRuleChannel(
                value, channel_secret, channel_key_len, hash_prefix,
                channel_name, sizeof(channel_name))) {
          strcpy(reply, MESH_CLI_REPLY_TEXT("Err - channel must be *, public, meshmapper, #channel, hash:XX, or a key", "Err - channel: *|public|meshmapper|#channel|hash:XX|key"));
          return;
        }
        channel_hash = hash_prefix[0];
      }
    } else if (floodFilterAsciiStartsWith(tokens[i], "hashbytes=")
        || floodFilterAsciiStartsWith(tokens[i], "pb=")) {
      if (hashbytes_set) {
        strcpy(reply, FLOOD_PACKET_FILTER_DUPLICATE);
        return;
      }
      if (!FloodFilterPolicy::parsePathHashBytes(
              strchr(tokens[i], '=') + 1, hashbytes)) {
        strcpy(reply, MESH_CLI_REPLY_TEXT("Err - hashbytes must be any, 1, 2, 2+, or 3", "Err - hashbytes: any|1|2|2+|3"));
        return;
      }
      hashbytes_set = true;
    } else if (floodFilterAsciiStartsWith(tokens[i], "prefix=")
        || floodFilterAsciiStartsWith(tokens[i], "p=")
        || floodFilterAsciiStartsWith(tokens[i], "pa=")
        || (floodFilterAsciiStartsWith(tokens[i], "path=")
            && !floodFilterAsciiEqual(tokens[i], "path=blacklist"))) {
      if (path_set) {
        strcpy(reply, FLOOD_PACKET_FILTER_DUPLICATE);
        return;
      }
      const char* value = strchr(tokens[i], '=') + 1;
      const bool legacy_prefix = floodFilterAsciiStartsWith(tokens[i], "prefix=")
          || floodFilterAsciiStartsWith(tokens[i], "p=");
      if (!FloodRuleExtensions::parsePath(value, path_hash_size, path_hops,
                                    path, extra, legacy_prefix)) {
        strcpy(reply, MESH_CLI_REPLY_TEXT("Err - path is [^]ID>...[$], up to four 1/2/3-byte IDs", "Err - path: [^]ID>...[$], max four 1/2/3-byte IDs"));
        return;
      }
      path_set = true;
    } else if (floodFilterAsciiStartsWith(tokens[i], "hops=")
        || floodFilterAsciiStartsWith(tokens[i], "h=")) {
      if (hops_set || !parseFloodFilterHopSpec(
              strchr(tokens[i], '=') + 1, min_hops, max_hops)) {
        strcpy(reply, MESH_CLI_REPLY_TEXT("Err - hops must be all, N, N+, or N-M (0-63)", "Err - hops: all|N|N+|N-M (0-63)"));
        return;
      }
      hops_set = true;
    } else if (!hops_set
        && parseFloodFilterHopSpec(tokens[i], min_hops, max_hops)) {
      hops_set = true;
    } else {
      strcpy(reply, FLOOD_PACKET_FILTER_USAGE);
      return;
    }
  }
  if (hashbytes != 0) {
    if (path_hash_size != 0
        && !FloodFilterPolicy::pathHashBytesMatch(hashbytes, path_hash_size)) {
      strcpy(reply, "Err - hashbytes conflicts with prefix width");
      return;
    }
    // An explicit prefix already narrows 2+ to its exact 2- or 3-byte width.
    if (path_hash_size == 0) path_hash_size = hashbytes;
  }
  if (scope_timing_set && !target_set) {
    strcpy(reply, MESH_CLI_REPLY_TEXT("Err - tx timing requires scope= or region=", "Err - tx needs scope=|region="));
    return;
  }
  if (drop_on_match && rate_limit_enabled) {
    strcpy(reply, MESH_CLI_REPLY_TEXT("Err - drop cannot be combined with rate", "Err - drop conflicts with rate"));
    return;
  }
  if (drop_on_match && retry_on_match) {
    strcpy(reply, MESH_CLI_REPLY_TEXT("Err - drop cannot be combined with retry", "Err - drop conflicts with retry"));
    return;
  }
  if (channel_key_len != 0 && payload_type != FLOOD_PACKET_FILTER_ANY_TYPE
      && payload_type != PAYLOAD_TYPE_GRP_TXT
      && payload_type != PAYLOAD_TYPE_GRP_DATA) {
    strcpy(reply, MESH_CLI_REPLY_TEXT("Err - channel matcher requires type=any|grp_txt|grp_data", "Err - channel needs type=any|grp_txt|grp_data"));
    return;
  }
  if (!FloodFilterPolicy::transportActionsSupported(
          transport_modes, target_set, retry_on_match, scope_uses_slow_timing)) {
    strcpy(reply, MESH_CLI_REPLY_TEXT("Err - bridge/cross supports drop, rate=, priority=, stop only", "Err - bridge/cross: drop|rate=|priority=|stop only"));
    return;
  }
  bool action_set = drop_set || target_set || rate_limit_enabled
      || stop_on_match || retry_on_match;
  if (require_explicit_action && !action_set) {
    strcpy(reply,
           MESH_CLI_REPLY_TEXT("Err - flood.rule requires drop, scope=, region=, rate=, retry, or stop", "Err - flood.rule: drop|scope=|region=|rate=|retry|stop"));
    return;
  }
  // Preserve the positional flood.filter behavior. The flood.rule alias is
  // strict so an omitted action cannot silently install a deny rule.
  if (!action_set) drop_on_match = true;

  FloodPacketFilterEntry candidate;
  memset(&candidate, 0, sizeof(candidate));
  candidate.active = true;
  candidate.payload_type = payload_type;
  candidate.min_hops = min_hops;
  candidate.max_hops = max_hops;
  candidate.suspend_on_temp_radio = suspend_on_temp_radio;
  candidate.match_blacklisted_path = match_blacklisted_path;
  candidate.scope_uses_slow_timing = scope_uses_slow_timing;
  candidate.incoming_scope_kind = incoming_scope_kind;
  StrHelper::strzcpy(candidate.incoming_scope_name, incoming_scope_name,
                     sizeof(candidate.incoming_scope_name));
  candidate.channel_key_len = channel_key_len;
  candidate.channel_hash = channel_hash;
  memcpy(candidate.channel_secret, channel_secret,
         sizeof(candidate.channel_secret));
  StrHelper::strzcpy(candidate.channel_name, channel_name,
                     sizeof(candidate.channel_name));
  candidate.path_hash_size = path_hash_size;
  candidate.path_hops = path_hops;
  memcpy(candidate.path, path, sizeof(candidate.path));
  candidate.target_is_region = target_region_name[0] != 0;
  StrHelper::strzcpy(candidate.target_name,
                     candidate.target_is_region ? target_region_name : scope_name,
                     sizeof(candidate.target_name));
  candidate.drop_on_match = drop_on_match;
  candidate.rate_limit_enabled = rate_limit_enabled;
  candidate.rate_per_minute = rate_per_minute;
  candidate.priority = priority;
  candidate.stop_on_match = stop_on_match;
  candidate.retry_on_match = retry_on_match;
  candidate.transport_modes = transport_modes;
  candidate.extra = extra;
#if MESH_ENABLE_FLEET_CONTROL
  candidate.extra.fleet_owner = fleet_filter_owner_;
#endif
  if (extra.advert && payload_type != PAYLOAD_TYPE_ADVERT) {
    strcpy(reply, "Err - name/pubkey requires type=advert");
    return;
  }
  if (!FloodRuleExtensions::validRateKey(candidate)) {
    strcpy(reply, FloodRuleExtensions::RATE_KEY_ERROR);
    return;
  }
  if (!FloodRuleExtensions::validAppId(candidate)) {
    strcpy(reply, FloodRuleExtensions::APP_ID_ERROR);
    return;
  }
  if (!FloodRuleExtensions::validRuleFields(candidate)) {
    strcpy(reply, MESH_CLI_REPLY_TEXT("Err - content needs a keyed group-text channel; scope/retry needs flood route", "Err - content needs keyed group-text channel; flood scope/retry only"));
    return;
  }

  int slot = requested_slot;
  if (slot < 0) {
    for (int i = 0; i < flood_packet_filter_slots; i++) {
      // Keep the compatibility-owned row distinct from an ordinary rule with
      // identical match/action fields. Otherwise a generic, unnumbered set
      // would silently detach flood.channel.data from its own row.
      if (i == flood_channel_data_rule_slot) continue;
      const auto& entry = flood_packet_filters[i];
      if (entry.active
          && FloodFilterPolicy::sameRuleConfiguration(entry, candidate)) {
        slot = i;
        break;
      }
    }
  }
  if (slot < 0) {
    for (int i = 0; i < flood_packet_filter_slots; i++) {
      if (!flood_packet_filters[i].active) {
        slot = i;
        break;
      }
    }
  }
  if (slot < 0) {
    strcpy(reply, "Err - filter table full");
    return;
  }

  FloodPacketFilterEntry previous = flood_packet_filters[slot];
  uint8_t previous_channel_data_slot = flood_channel_data_rule_slot;
  if (slot == flood_channel_data_rule_slot) {
    flood_channel_data_rule_slot = 0xFF;
  }
  flood_packet_filters[slot] = candidate;
  if (!saveFloodPacketFilters()) {
    flood_packet_filters[slot] = previous;
    flood_channel_data_rule_slot = previous_channel_data_slot;
    strcpy(reply, MESH_CLI_REPLY_TEXT("Err - unable to save flood filter", "Err - flood filter not saved"));
    return;
  }
  if (!FloodFilterPolicy::sameRuleConfiguration(previous, candidate))
    flood_rule_activity.clearRule(slot);

  char detail[160];
  formatFloodPacketFilterDetail(slot, detail, sizeof(detail));
  if (strncmp(detail, "Err - compact", 13) == 0) {
    snprintf(reply, 160, "OK - rule %d saved (details exceed reply size)", slot + 1);
    return;
  }
  snprintf(reply, 160, "OK - %.154s", detail[0] == '>' ? skipFloodFilterSpaces(detail + 1) : detail);
}
#else
void MyMesh::formatFloodPacketFilterDetail(int index, char* reply, size_t reply_len, bool compact) const {
  (void)compact;
  if (index < 0 || index >= flood_packet_filter_slots || !flood_packet_filters[index].active) {
    snprintf(reply, reply_len, "Err - empty filter slot");
    return;
  }
  const auto& entry = flood_packet_filters[index];
  char hops[12];
  formatFloodFilterHopSpec(hops, sizeof(hops), entry.min_hops, entry.max_hops);
  const char* suspension = entry.suspend_on_temp_radio ? " suspend=tempradio" : "";
  const char* scope_prefix = entry.scopeName()[0] ? " scope=" : "";
  const char* scope_name = entry.scopeName()[0] ? entry.scopeName() : "";
  const char* path_match = entry.match_blacklisted_path ? " path=blacklist" : "";
  const char* region_requirement =
      entry.scope_requires_region_match ? " require=region" : "";
  const char* scope_timing =
      entry.scope_uses_slow_timing ? " tx=slow" : "";
  if (entry.payload_type == FLOOD_PACKET_FILTER_ANY_TYPE) {
    snprintf(reply, reply_len, "> %d type=any hops=%s route=flood%s%s%s%s%s%s",
             index + 1, hops, path_match, scope_prefix, scope_name,
             region_requirement, scope_timing, suspension);
  } else {
    snprintf(reply, reply_len, "> %d type=%s(%u) hops=%s route=flood%s%s%s%s%s%s",
             index + 1, floodFilterPayloadTypeName(entry.payload_type),
             (uint32_t)entry.payload_type, hops, path_match,
             scope_prefix, scope_name, region_requirement, scope_timing,
             suspension);
  }
}

void MyMesh::formatFloodPacketFilters(const char* args, char* reply, bool compact) const {
  (void)compact;
  const char* selector = skipFloodFilterSpaces(args);
  if (*selector == '.') selector = skipFloodFilterSpaces(selector + 1);
  if (*selector != 0) {
    uint8_t slot;
    if (!parseFloodFilterUnsigned(selector, flood_packet_filter_slots, slot) || slot == 0) {
      snprintf(reply, 160, MESH_CLI_REPLY_TEXT("Err - filter slot must be 1-%d", "Err - filter slot: 1-%d"), flood_packet_filter_slots);
      return;
    }
    formatFloodPacketFilterDetail(slot - 1, reply, 160);
    return;
  }

  size_t used = (size_t)snprintf(reply, 160, ">");
  int active_count = 0;
  bool truncated = false;
  for (int i = 0; i < flood_packet_filter_slots; i++) {
    const auto& entry = flood_packet_filters[i];
    if (!entry.active) continue;
    active_count++;
    char hops[12];
    char item[112];
    formatFloodFilterHopSpec(hops, sizeof(hops), entry.min_hops, entry.max_hops);
    snprintf(item, sizeof(item), " %d=%s@%s%s%s%s%s%s%s",
             i + 1, floodFilterPayloadTypeName(entry.payload_type), hops,
             entry.match_blacklisted_path ? "?blacklist" : "",
             entry.scopeName()[0] ? ">" : "",
             entry.scopeName(),
             entry.scope_requires_region_match ? "!region" : "",
             entry.scope_uses_slow_timing ? "~slow" : "",
             entry.suspend_on_temp_radio ? "~tempradio" : "");
    size_t item_len = strlen(item);
    if (used + item_len >= 156) {
      truncated = true;
      break;
    }
    memcpy(&reply[used], item, item_len + 1);
    used += item_len;
  }
  if (active_count == 0) {
    strcpy(reply, "> off");
  } else if (truncated) {
    StrHelper::strncpy(&reply[used], " ...", 160 - used);
  }
}

void MyMesh::setFloodPacketFilter(const char* args, char* reply,
                                  bool require_explicit_action) {
  (void)require_explicit_action;
  const char* cursor = skipFloodFilterSpaces(args);
  int requested_slot = -1;
  if (*cursor == '.') {
    cursor++;
    const char* slot_start = cursor;
    while (*cursor >= '0' && *cursor <= '9') cursor++;
    size_t slot_len = (size_t)(cursor - slot_start);
    char slot_text[8];
    if (slot_len == 0 || slot_len >= sizeof(slot_text)) {
      snprintf(reply, 160, MESH_CLI_REPLY_TEXT("Err - filter slot must be 1-%d", "Err - filter slot: 1-%d"), flood_packet_filter_slots);
      return;
    }
    memcpy(slot_text, slot_start, slot_len);
    slot_text[slot_len] = 0;
    uint8_t slot;
    if (!parseFloodFilterUnsigned(slot_text, flood_packet_filter_slots, slot) || slot == 0) {
      snprintf(reply, 160, MESH_CLI_REPLY_TEXT("Err - filter slot must be 1-%d", "Err - filter slot: 1-%d"), flood_packet_filter_slots);
      return;
    }
    requested_slot = slot - 1;
    if (*cursor != ' ') {
      strcpy(reply, MESH_CLI_REPLY_TEXT("Err - packet type must be name, any, 0-15, or 0x00-0x0F", "Err - type: name|any|0-15|0x00-0x0F"));
      return;
    }
  }
  cursor = skipFloodFilterSpaces(cursor);
#if MESH_ENABLE_FLEET_CONTROL
  char params[256];
#else
  char params[140];
#endif
  if (strlen(cursor) >= sizeof(params)) {
    strcpy(reply, MESH_CLI_REPLY_TEXT("Err - filter parameters too long", "Err - filter params too long"));
    return;
  }

  strcpy(params, cursor);
  char* tokens[7];
  int token_count = 0;
  char* token = params;
  while (*token != 0) {
    if (token_count >= 7) {
      strcpy(reply, MESH_CLI_REPLY_TEXT("Err - too many flood filter parameters", "Err - extra flood filter args"));
      return;
    }
    tokens[token_count++] = token;
    char* separator = strchr(token, ' ');
    if (separator == NULL) break;
    *separator++ = 0;
    while (*separator == ' ') separator++;
    token = separator;
  }
  if (token_count == 0) {
    strcpy(reply, FLOOD_PACKET_FILTER_USAGE);
    return;
  }

  uint8_t payload_type;
  if (!parseFloodFilterPayloadType(tokens[0], payload_type)) {
    strcpy(reply, MESH_CLI_REPLY_TEXT("Err - packet type must be name, any, 0-15, or 0x00-0x0F", "Err - type: name|any|0-15|0x00-0x0F"));
    return;
  }

  uint8_t min_hops = 0;
  uint8_t max_hops = FLOOD_PACKET_FILTER_MAX_HOPS;
  bool hops_set = false;
  bool suspend_on_temp_radio = false;
  bool match_blacklisted_path = false;
  bool scope_requires_region_match = false;
  bool scope_timing_set = false;
  bool scope_uses_slow_timing = false;
  char scope_name[FLOOD_PACKET_FILTER_SCOPE_NAME_LEN];
  memset(scope_name, 0, sizeof(scope_name));
  for (int i = 1; i < token_count; i++) {
    if (floodFilterAsciiEqual(tokens[i], "suspend=tempradio")) {
      if (suspend_on_temp_radio) {
        strcpy(reply, FLOOD_PACKET_FILTER_DUPLICATE);
        return;
      }
      suspend_on_temp_radio = true;
    } else if (floodFilterAsciiEqual(tokens[i], "path=blacklist")) {
      if (match_blacklisted_path) {
        strcpy(reply, FLOOD_PACKET_FILTER_DUPLICATE);
        return;
      }
      match_blacklisted_path = true;
    } else if (floodFilterAsciiEqual(tokens[i], "require=region")) {
      if (scope_requires_region_match) {
        strcpy(reply, FLOOD_PACKET_FILTER_DUPLICATE);
        return;
      }
      scope_requires_region_match = true;
    } else if (floodFilterAsciiStartsWith(tokens[i], "tx=")) {
      if (scope_timing_set) {
        strcpy(reply, FLOOD_PACKET_FILTER_DUPLICATE);
        return;
      }
      if (floodFilterAsciiEqual(tokens[i], "tx=slow")) {
        scope_uses_slow_timing = true;
      } else if (!floodFilterAsciiEqual(tokens[i], "tx=fast")) {
        strcpy(reply, MESH_CLI_REPLY_TEXT("Err - tx timing must be fast or slow", "Err - tx: fast|slow"));
        return;
      }
      scope_timing_set = true;
    } else if (floodFilterAsciiStartsWith(tokens[i], "scope=")) {
      if (scope_name[0] != 0) {
        strcpy(reply, FLOOD_PACKET_FILTER_DUPLICATE);
        return;
      }
      if (!normalizeFloodFilterScopeName(tokens[i] + strlen("scope="),
                                         scope_name, sizeof(scope_name))) {
        strcpy(reply, MESH_CLI_REPLY_TEXT("Err - scope must be a public name of at most 30 characters", "Err - scope: public name, max 30 chars"));
        return;
      }
    } else if (!hops_set && parseFloodFilterHopSpec(tokens[i], min_hops, max_hops)) {
      hops_set = true;
    } else {
      strcpy(reply, FLOOD_PACKET_FILTER_USAGE);
      return;
    }
  }
  if (scope_requires_region_match && scope_name[0] == 0) {
    strcpy(reply, MESH_CLI_REPLY_TEXT("Err - require=region requires scope=<name>", "Err - require=region needs scope=<name>"));
    return;
  }
  if (scope_timing_set && scope_name[0] == 0) {
    strcpy(reply, MESH_CLI_REPLY_TEXT("Err - tx timing requires scope=<name>", "Err - tx needs scope=<name>"));
    return;
  }

  int slot = requested_slot;
  if (slot < 0) {
    for (int i = 0; i < flood_packet_filter_slots; i++) {
      const auto& entry = flood_packet_filters[i];
      if (entry.active && entry.payload_type == payload_type
          && entry.min_hops == min_hops && entry.max_hops == max_hops
          && entry.suspend_on_temp_radio == suspend_on_temp_radio
          && entry.match_blacklisted_path == match_blacklisted_path
          && entry.scope_requires_region_match == scope_requires_region_match
          && strcmp(entry.scopeName(), scope_name) == 0) {
        slot = i;
        break;
      }
    }
  }
  if (slot < 0) {
    for (int i = 0; i < flood_packet_filter_slots; i++) {
      if (!flood_packet_filters[i].active) {
        slot = i;
        break;
      }
    }
  }
  if (slot < 0) {
    strcpy(reply, "Err - filter table full");
    return;
  }

  FloodPacketFilterEntry previous = flood_packet_filters[slot];
  auto& entry = flood_packet_filters[slot];
  entry.active = true;
  entry.payload_type = payload_type;
  entry.min_hops = min_hops;
  entry.max_hops = max_hops;
  entry.suspend_on_temp_radio = suspend_on_temp_radio;
  entry.match_blacklisted_path = match_blacklisted_path;
  entry.scope_requires_region_match = scope_requires_region_match;
  entry.scope_uses_slow_timing = scope_uses_slow_timing;
  StrHelper::strzcpy(entry.scopeName(), scope_name, sizeof(entry.scopeName()));
  if (!saveFloodPacketFilters()) {
    entry = previous;
    strcpy(reply, MESH_CLI_REPLY_TEXT("Err - unable to save flood filter", "Err - flood filter not saved"));
    return;
  }
  if (!previous.active || previous.payload_type != entry.payload_type
      || previous.min_hops != entry.min_hops || previous.max_hops != entry.max_hops
      || previous.suspend_on_temp_radio != entry.suspend_on_temp_radio
      || previous.match_blacklisted_path != entry.match_blacklisted_path
      || previous.scope_requires_region_match != entry.scope_requires_region_match
      || previous.scope_uses_slow_timing != entry.scope_uses_slow_timing
      || strcmp(previous.scopeName(), entry.scopeName()) != 0)
    flood_rule_activity.clearRule(slot);

  char detail[160];
  formatFloodPacketFilterDetail(slot, detail, sizeof(detail));
  snprintf(reply, 160, "OK - %.154s", detail[0] == '>' ? skipFloodFilterSpaces(detail + 1) : detail);
}
#endif

void MyMesh::deleteFloodPacketFilter(const char* args, char* reply) {
  const char* selector = skipFloodFilterSpaces(args);
  if (*selector == '.') selector = skipFloodFilterSpaces(selector + 1);
  if (floodFilterAsciiEqual(selector, "all")) {
    if (!saveFloodPacketFilters(false, true)) {
      strcpy(reply, MESH_CLI_REPLY_TEXT("Err - unable to save flood filter", "Err - flood filter not saved"));
    } else {
      if (flood_packet_filters) memset(flood_packet_filters, 0, sizeof(FloodPacketFilterEntry) * flood_packet_filter_slots);
      flood_rule_activity.clearRules();
#if MESH_ENABLE_FLOOD_RULE_ENGINE
      flood_channel_data_rule_slot = 0xFF;
#endif
      strcpy(reply, MESH_CLI_REPLY_TEXT("OK - all flood filters removed", "OK - flood filters cleared"));
    }
    return;
  }

  uint8_t slot;
  if (!parseFloodFilterUnsigned(selector, flood_packet_filter_slots, slot) || slot == 0) {
    snprintf(reply, 160, MESH_CLI_REPLY_TEXT("Err - use: del flood.filter.<1-%d>|all", "Err - del flood.filter.<1-%d>|all"), flood_packet_filter_slots);
    return;
  }
  int index = slot - 1;
  if (!flood_packet_filters[index].active) {
    strcpy(reply, "Err - empty filter slot");
    return;
  }
  FloodPacketFilterEntry previous = flood_packet_filters[index];
#if MESH_ENABLE_FLOOD_RULE_ENGINE
  uint8_t previous_channel_data_slot = flood_channel_data_rule_slot;
  if (index == flood_channel_data_rule_slot) {
    flood_channel_data_rule_slot = 0xFF;
  }
#endif
  memset(&flood_packet_filters[index], 0, sizeof(flood_packet_filters[index]));
  if (!saveFloodPacketFilters()) {
    flood_packet_filters[index] = previous;
#if MESH_ENABLE_FLOOD_RULE_ENGINE
    flood_channel_data_rule_slot = previous_channel_data_slot;
#endif
    strcpy(reply, MESH_CLI_REPLY_TEXT("Err - unable to save flood filter", "Err - flood filter not saved"));
  } else {
    flood_rule_activity.clearRule(index);
    strcpy(reply, "OK");
  }
}

static bool isExactFloodChannelScopeSelector(uint8_t selector) {
  selector = FloodFilterPolicy::channelScopeMatchSelectorValue(selector);
  return selector == CIPHER_KEY_SIZE || selector == PUB_KEY_SIZE;
}

#if MESH_ENABLE_FLOOD_RETURN_FILTER
bool MyMesh::verifyFloodReturnChannel(const mesh::Packet* packet) {
  if (mesh::Mesh::verifyFloodReturnChannel(packet)) return true;

  // Inspect the configured keys without running rules, changing scopes or
  // consuming moderation quotas. A one-byte channel ID only narrows the search.
  const uint8_t id = packet->payload[0];
  const uint8_t* previous = nullptr;
  auto verifies = [&](const uint8_t* secret) {
    // Several consecutive rules may use the same zero-padded key.
    if (previous && memcmp(previous, secret, PUB_KEY_SIZE) == 0) return false;
    previous = secret;
    return mesh::Utils::verifyMAC(secret, packet->payload + PATH_HASH_SIZE,
                                  packet->payload_len - PATH_HASH_SIZE);
  };
#if MESH_ENABLE_FLOOD_RULE_ENGINE
  for (unsigned i = 0; i < flood_packet_filter_slots; ++i) {
    const auto& row = flood_packet_filters[i];
    if (row.active && !row.extra.disabled && row.channel_hash == id
        && FloodFilterPolicy::channelRequiresAuthentication(row.channel_key_len)
        && verifies(row.channel_secret)) return true;
  }
#endif
  for (const auto& row : floodChannelScopes()) {
    if (row.target_id && row.channel_hash == id && isExactFloodChannelScopeSelector(row.selector)
        && verifies(row.secret)) return true;
  }
  for (const auto& row : floodChannelScopeRequirements()) {
    if (row.channel_hash == id && FloodFilterPolicy::channelRequiresAuthentication(row.key_len)
        && verifies(row.secret)) return true;
  }
#if MESH_ENABLE_FLOOD_GROUP_MODERATION
  for (const auto& row : flood_group_moderation) {
    if (row.active && row.hash_prefix[0] == id && FloodFilterPolicy::channelRequiresAuthentication(row.key_len)
        && verifies(row.secret)) return true;
  }
#endif
  return false;
}
#endif

static bool isLoginFloodPayloadType(uint8_t type) {
  switch (type) {
    case PAYLOAD_TYPE_REQ:
    case PAYLOAD_TYPE_RESPONSE:
    case PAYLOAD_TYPE_TXT_MSG:
    case PAYLOAD_TYPE_ANON_REQ:
    case PAYLOAD_TYPE_PATH:
      return true;
    default:
      return false;
  }
}

static uint8_t wildcardFloodChannelScopeSelector(uint8_t type) {
  if (type == PAYLOAD_TYPE_GRP_TXT || type == PAYLOAD_TYPE_GRP_DATA) {
    return FLOOD_CHANNEL_SCOPE_TXT_ANY;
  }
  if (isLoginFloodPayloadType(type)) return FLOOD_CHANNEL_SCOPE_LOGIN_ANY;
  return FLOOD_CHANNEL_SCOPE_OTHER_ANY;
}

static const char* wildcardFloodChannelScopeName(uint8_t selector) {
  selector = FloodFilterPolicy::channelScopeMatchSelectorValue(selector);
  if (selector == FLOOD_CHANNEL_SCOPE_TXT_ANY) return "txt:*";
  if (selector == FLOOD_CHANNEL_SCOPE_LOGIN_ANY) return "login:*";
  if (selector == FLOOD_CHANNEL_SCOPE_OTHER_ANY) return "other:*";
  return NULL;
}

bool MyMesh::loadFloodChannelScopes() {
  static_assert(sizeof(FloodChannelScopeEntry) == 36,
                "channel scope persistence requires 36-byte entries");
  memset(floodChannelScopes(), 0, sizeof(floodChannelScopes()));
  memset(floodChannelDirectScopes(), 0,
         sizeof(floodChannelDirectScopes()));
  if (_fs == NULL || !_fs->exists(FLOOD_CHANNEL_SCOPE_FILE)) return true;
  File file = openFloodSettingsRead(_fs, FLOOD_CHANNEL_SCOPE_FILE);
  if (!file) return false;

  uint8_t magic[4];
  uint8_t count = 0;
  bool success = file.read(magic, sizeof(magic)) == sizeof(magic);
  bool version_1 = success && memcmp(magic, "FCS1", sizeof(magic)) == 0;
  bool version_2 = success && memcmp(magic, "FCS2", sizeof(magic)) == 0;
  bool version_3 = success && memcmp(magic, "FCS3", sizeof(magic)) == 0;
  bool version_4 = success && memcmp(magic, "FCS4", sizeof(magic)) == 0;
  bool version_5 = success && memcmp(magic, "FCS5", sizeof(magic)) == 0;
  success = (version_1 || version_2 || version_3 || version_4 || version_5)
      && file.read(&count, sizeof(count)) == sizeof(count);
  uint8_t retained = count < FLOOD_CHANNEL_SCOPE_SLOTS ? count : FLOOD_CHANNEL_SCOPE_SLOTS;
  size_t retained_bytes = (size_t)retained * sizeof(FloodChannelScopeEntry);
  success = success && file.read((uint8_t*)floodChannelScopes(), retained_bytes) == retained_bytes;
  FloodChannelScopeEntry discarded;
  for (int i = retained; success && i < count; i++) {
    success = file.read((uint8_t*)&discarded, sizeof(discarded)) == sizeof(discarded);
  }

  if (success && version_5) {
    uint8_t direct_count = 0;
    success = file.read(&direct_count, sizeof(direct_count))
        == sizeof(direct_count);
    uint8_t retained_direct = direct_count < FLOOD_CHANNEL_DIRECT_SCOPE_SLOTS
        ? direct_count : FLOOD_CHANNEL_DIRECT_SCOPE_SLOTS;
    size_t retained_direct_bytes = (size_t)retained_direct
        * FLOOD_PACKET_FILTER_SCOPE_NAME_LEN;
    success = success
        && file.read((uint8_t*)floodChannelDirectScopes(),
                     retained_direct_bytes) == retained_direct_bytes;
    for (int i = 0; success && i < retained_direct; i++) {
      char* name = floodChannelDirectScopes()[i];
      if (name[0] != 0 && !isValidStoredFloodFilterScopeName(name)) {
        success = false;
      }
    }
  }

  for (int i = 0; success && i < retained; i++) {
    auto& entry = floodChannelScopes()[i];
    if ((version_1
         && (FloodFilterPolicy::scopeUsesSlowTiming(entry.selector)
             || FloodFilterPolicy::scopeRequiresPath(entry.selector)))
        || (version_2
            && FloodFilterPolicy::scopeRequiresPath(entry.selector))
        || (version_3
            && FloodFilterPolicy::scopePathSelectorValue(entry.selector)
                > FloodFilterPolicy::SCOPE_PATH_BLACKLIST)) {
      success = false;
      break;
    }
    bool direct_target =
        FloodFilterPolicy::channelScopeUsesDirectTarget(entry.selector);
    uint8_t selector =
        FloodFilterPolicy::channelScopeMatchSelectorValue(entry.selector);
    if (entry.target_id == 0) {
      memset(&entry, 0, sizeof(entry));
    } else if (direct_target
        && (!version_5
            || entry.target_id > FLOOD_CHANNEL_DIRECT_SCOPE_SLOTS
            || floodChannelDirectScopes()[entry.target_id - 1][0] == 0)) {
      success = false;
      break;
    } else if (selector <= FLOOD_CHANNEL_SCOPE_OTHER_ANY) {
      entry.channel_hash = 0;
      memset(entry.secret, 0, sizeof(entry.secret));
    } else if (isExactFloodChannelScopeSelector(selector)) {
      mesh::Utils::sha256(&entry.channel_hash, sizeof(entry.channel_hash),
                          entry.secret, selector);
      if (selector == CIPHER_KEY_SIZE) {
        memset(&entry.secret[CIPHER_KEY_SIZE], 0, PUB_KEY_SIZE - CIPHER_KEY_SIZE);
      }
    } else {
      success = false;
    }
  }
  file.close();

  // A malformed table is inert; corrupt storage must never assign a scope.
  if (!success) {
    memset(floodChannelScopes(), 0, sizeof(floodChannelScopes()));
    memset(floodChannelDirectScopes(), 0,
           sizeof(floodChannelDirectScopes()));
  }
  return success;
}

bool MyMesh::saveFloodChannelScopes(bool empty_table) {
#if MESH_ENABLE_FLOOD_RULE_ENGINE
  return saveFloodPacketFilters(empty_table);
#else
  if (_fs == NULL) return false;
  File file = openFloodSettingsWrite(_fs, FLOOD_CHANNEL_SCOPE_TEMP_FILE);
  if (!file) return false;

  const uint8_t magic[4] = {'F', 'C', 'S', '5'};
  uint8_t count = empty_table ? 0 : FLOOD_CHANNEL_SCOPE_SLOTS;
  bool success = file.write(magic, sizeof(magic)) == sizeof(magic)
      && file.write(&count, sizeof(count)) == sizeof(count);
  if (success && count != 0) {
    success = file.write((const uint8_t*)floodChannelScopes(),
                         sizeof(floodChannelScopes())) == sizeof(floodChannelScopes());
  }
  uint8_t direct_count = empty_table ? 0 : FLOOD_CHANNEL_DIRECT_SCOPE_SLOTS;
  success = success
      && file.write(&direct_count, sizeof(direct_count))
          == sizeof(direct_count);
  if (success && direct_count != 0) {
    success = file.write((const uint8_t*)floodChannelDirectScopes(),
                         sizeof(floodChannelDirectScopes()))
        == sizeof(floodChannelDirectScopes());
  }
  file.close();
  if (!success || !_fs->rename(FLOOD_CHANNEL_SCOPE_TEMP_FILE, FLOOD_CHANNEL_SCOPE_FILE)) {
    _fs->remove(FLOOD_CHANNEL_SCOPE_TEMP_FILE);
    return false;
  }
  return true;
#endif
}

void MyMesh::loadFloodChannelScopeRequirements() {
  memset(floodChannelScopeRequirements(), 0,
         sizeof(floodChannelScopeRequirements()));
  if (_fs == NULL) return;
  const char* path = FLOOD_CHANNEL_SCOPE_REQUIRE_FILE;
#if defined(ESP32_PLATFORM)
  // A reset between SPIFFS renames leaves the last committed list in .bak.
  // Use it in place if the filesystem cannot restore its name yet.
  if (!mesh::ContactFileTransaction::recover(_fs, path, mesh::filePresence<FILESYSTEM>)
      && !_fs->exists(path)) {
    path = FLOOD_CHANNEL_SCOPE_REQUIRE_FILE ".bak";
  }
#endif
  if (!_fs->exists(path)) return;

  File file = openFloodSettingsRead(_fs, path);
  if (!file) return;

  uint8_t magic[4];
  uint8_t count = 0;
  bool success = file.read(magic, sizeof(magic)) == sizeof(magic)
      && memcmp(magic, "FCR1", sizeof(magic)) == 0
      && file.read(&count, sizeof(count)) == sizeof(count);
  uint8_t retained = count < FLOOD_CHANNEL_SCOPE_REQUIRE_SLOTS
      ? count : FLOOD_CHANNEL_SCOPE_REQUIRE_SLOTS;
  size_t retained_bytes =
      (size_t)retained * sizeof(FloodChannelScopeRequireEntry);
  if (success && retained_bytes) {
    success = file.read((uint8_t*)floodChannelScopeRequirements(), retained_bytes)
        == retained_bytes;
  }
  FloodChannelScopeRequireEntry discarded;
  for (int i = retained; success && i < count; i++) {
    success = file.read((uint8_t*)&discarded, sizeof(discarded))
        == sizeof(discarded);
  }
  for (int i = 0; success && i < retained; i++) {
    auto& entry = floodChannelScopeRequirements()[i];
    if (entry.key_len == 0) {
      memset(&entry, 0, sizeof(entry));
    } else if (entry.key_len == CIPHER_KEY_SIZE
        || entry.key_len == PUB_KEY_SIZE) {
      mesh::Utils::sha256(&entry.channel_hash, sizeof(entry.channel_hash),
                          entry.secret, entry.key_len);
      if (entry.key_len == CIPHER_KEY_SIZE) {
        memset(&entry.secret[CIPHER_KEY_SIZE], 0,
               PUB_KEY_SIZE - CIPHER_KEY_SIZE);
      }
    } else {
      success = false;
    }
  }
  file.close();

  if (!success) {
    memset(floodChannelScopeRequirements(), 0,
           sizeof(floodChannelScopeRequirements()));
  }
}

bool MyMesh::saveFloodChannelScopeRequirements(bool empty_table) {
  if (_fs == NULL) return false;
#if defined(ESP32_PLATFORM)
  // SPIFFS cannot rename over a live file. Verify the staged list and keep
  // the previous one recoverable until the new file has its final name.
  mesh::ContactFileTransaction file(
      _fs, FLOOD_CHANNEL_SCOPE_REQUIRE_FILE, mesh::filePresence<FILESYSTEM>);
#else
  File file = openFloodSettingsWrite(
      _fs, FLOOD_CHANNEL_SCOPE_REQUIRE_TEMP_FILE);
#endif
  if (!file) return false;

  // Keep FCR1 slot numbers, including holes, but omit unused trailing slots.
  const auto& rows = floodChannelScopeRequirements();
  uint8_t count = empty_table ? 0 : FLOOD_CHANNEL_SCOPE_REQUIRE_SLOTS;
  while (count && rows[count - 1].key_len == 0) --count;
  const uint8_t header[] = {'F', 'C', 'R', '1', count};
  const size_t bytes = count * sizeof(rows[0]);
  bool success = file.write(header, sizeof(header)) == sizeof(header);
  if (success && bytes) {
    success = file.write((const uint8_t*)rows, bytes) == bytes;
  }
#if defined(ESP32_PLATFORM)
  return file.commit(success);
#else
  file.close();
  if (!success || !_fs->rename(FLOOD_CHANNEL_SCOPE_REQUIRE_TEMP_FILE,
                               FLOOD_CHANNEL_SCOPE_REQUIRE_FILE)) {
    _fs->remove(FLOOD_CHANNEL_SCOPE_REQUIRE_TEMP_FILE);
    return false;
  }
  return true;
#endif
}

bool MyMesh::findFloodChannelScopeRequirementMatch(
    const mesh::Packet* packet, bool& table_active) const {
  table_active = false;
  if (packet == NULL || !packet->isRouteFlood()) return false;

  uint8_t type = packet->getPayloadType();
  if (type != PAYLOAD_TYPE_GRP_TXT && type != PAYLOAD_TYPE_GRP_DATA) {
    return false;
  }
  bool valid_layout =
      packet->payload_len >= PATH_HASH_SIZE + CIPHER_MAC_SIZE + CIPHER_BLOCK_SIZE
      && ((packet->payload_len - PATH_HASH_SIZE - CIPHER_MAC_SIZE)
          % CIPHER_BLOCK_SIZE) == 0;

  for (int i = 0; i < FLOOD_CHANNEL_SCOPE_REQUIRE_SLOTS; i++) {
    const auto& entry = floodChannelScopeRequirements()[i];
    if (entry.key_len == 0) continue;
    table_active = true;
    if (!valid_layout || packet->payload[0] != entry.channel_hash) continue;

    uint8_t data[MAX_PACKET_PAYLOAD];
    if (mesh::Utils::MACThenDecrypt(
            entry.secret, data, &packet->payload[PATH_HASH_SIZE],
            packet->payload_len - PATH_HASH_SIZE) > 0) {
      return true;
    }
  }
  return false;
}

bool MyMesh::applyFloodChannelScopeTarget(mesh::Packet* packet,
                                          const FloodChannelScopeEntry& entry,
                                          bool& scope_changed,
                                          bool& fast_track,
                                          bool& regionless_scope_set,
                                          bool log_change) {
  scope_changed = false;
  fast_track = false;
  regionless_scope_set = false;
  TransportKey scope;
  RegionEntry* region = NULL;
  const char* target_name = NULL;
  bool direct_target =
      FloodFilterPolicy::channelScopeUsesDirectTarget(entry.selector);
  if (direct_target) {
    target_name = floodChannelDirectScopes()[entry.target_id - 1];
    deriveFloodFilterScopeKey(target_name, scope);
    regionless_scope_set = true;
  } else {
    region = region_map.findById(entry.target_id);
    if (region == NULL || region->isWildcard()
        || (region->flags & REGION_DENY_FLOOD) != 0
        || region_map.getTransportKeysFor(*region, &scope, 1) <= 0
        || scope.isNull()) {
      return false;
    }
    target_name = region->name;
  }

  uint16_t transport_code = scope.calcTransportCode(packet);
  scope_changed =
      FloodFilterPolicy::setTransportScope(packet, transport_code);
  if (!scope_changed) return true;
  fast_track = FloodFilterPolicy::fastTrackScopeChange(
      scope_changed, FloodFilterPolicy::scopeUsesSlowTiming(entry.selector));

  if (log_change) {
#if defined(STM32_PLATFORM)
    MESH_DEBUG_PRINTLN("s %u %s %s",
#else
    MESH_DEBUG_PRINTLN("force-scoped flood type=%u scope=%s tx=%s",
#endif
                       (unsigned int)packet->getPayloadType(), target_name,
                       FloodFilterPolicy::scopeUsesSlowTiming(entry.selector)
                           ? "slow" : "fast");
  }
  return true;
}

bool MyMesh::applyFloodChannelScope(mesh::Packet* packet, bool& fast_track,
                                    bool& regionless_scope_set,
                                    bool log_change) {
  static_assert(FLOOD_RETRY_BRIDGE_BUCKETS
                    == FloodFilterPolicy::SCOPE_PATH_BRIDGE_BUCKET_COUNT,
                "channel scope and bridge bucket counts must agree");
  static_assert(FLOOD_RETRY_PREFIX_LEN
                    == FloodFilterPolicy::BLACKLIST_ID_SIZE,
                "channel scope and bridge bucket ID sizes must agree");
  fast_track = false;
  regionless_scope_set = false;
  if (packet == NULL || !packet->isRouteFlood()) return false;
  uint8_t type = packet->getPayloadType();
  bool valid_channel_layout = (type == PAYLOAD_TYPE_GRP_TXT || type == PAYLOAD_TYPE_GRP_DATA)
      && packet->payload_len >= PATH_HASH_SIZE + CIPHER_MAC_SIZE + CIPHER_BLOCK_SIZE
      && ((packet->payload_len - PATH_HASH_SIZE - CIPHER_MAC_SIZE) % CIPHER_BLOCK_SIZE) == 0;
  uint8_t path_match_checked = 0;
  uint8_t path_match_results = 0;
  auto path_selector_matches = [&](uint8_t path_selector) {
    if (path_selector == FloodFilterPolicy::SCOPE_PATH_NONE) return true;
    uint8_t match_bit = (uint8_t)(1U << (path_selector - 1U));
    if ((path_match_checked & match_bit) == 0) {
      bool matches = false;
      if (path_selector == FloodFilterPolicy::SCOPE_PATH_BLACKLIST) {
        matches = floodPacketFilterBlacklistMatches(packet);
      } else {
        uint8_t bucket = (uint8_t)(
            path_selector - FloodFilterPolicy::SCOPE_PATH_BRIDGE_BUCKET_BASE);
        if (bucket < FLOOD_RETRY_BRIDGE_BUCKETS) {
          matches = FloodFilterPolicy::pathMatchesConfiguredIds(
              packet,
              (const uint8_t*)_prefs.flood_retry_bridge_buckets[bucket],
              FLOOD_RETRY_BUCKET_PREFIXES);
        }
      }
      path_match_checked |= match_bit;
      if (matches) path_match_results |= match_bit;
    }
    return (path_match_results & match_bit) != 0;
  };
  auto matches_path_pass = [&](uint8_t selector, bool qualified_pass) {
    uint8_t path_selector =
        FloodFilterPolicy::scopePathSelectorValue(selector);
    bool path_matches = path_selector_matches(path_selector);
    return FloodFilterPolicy::scopePathPassMatches(
        selector, qualified_pass, path_matches);
  };

  if (valid_channel_layout) {
    uint8_t data[MAX_PACKET_PAYLOAD];
    for (int path_pass = 1; path_pass >= 0; path_pass--) {
      for (int i = 0; i < FLOOD_CHANNEL_SCOPE_SLOTS; i++) {
        const auto& entry = floodChannelScopes()[i];
        if (entry.target_id == 0 || !isExactFloodChannelScopeSelector(entry.selector)
            || packet->payload[0] != entry.channel_hash
            || !matches_path_pass(entry.selector, path_pass != 0)) {
          continue;
        }
        if (mesh::Utils::MACThenDecrypt(entry.secret, data, &packet->payload[PATH_HASH_SIZE],
                                        packet->payload_len - PATH_HASH_SIZE) > 0) {
          bool scope_changed;
          if (applyFloodChannelScopeTarget(packet, entry, scope_changed,
                                           fast_track, regionless_scope_set,
                                           log_change)) {
            return scope_changed;
          }
        }
      }
    }
  }
  uint8_t wildcard = wildcardFloodChannelScopeSelector(type);
  for (int path_pass = 1; path_pass >= 0; path_pass--) {
    for (int i = 0; i < FLOOD_CHANNEL_SCOPE_SLOTS; i++) {
      const auto& entry = floodChannelScopes()[i];
      if (entry.target_id != 0
          && FloodFilterPolicy::channelScopeMatchSelectorValue(entry.selector)
              == wildcard
          && matches_path_pass(entry.selector, path_pass != 0)) {
        bool scope_changed;
        if (applyFloodChannelScopeTarget(packet, entry, scope_changed,
                                         fast_track, regionless_scope_set,
                                         log_change)) {
          return scope_changed;
        }
      }
    }
  }
  return false;
}

uint8_t MyMesh::scoreFloodTransportScope(const mesh::Packet* packet, void* context) {
  return static_cast<MyMesh*>(context)->getFloodTransportScopeDepth(packet);
}

uint8_t MyMesh::getFloodTransportScopeDepth(const mesh::Packet* packet) {
  if (packet == NULL || packet->getRouteType() != ROUTE_TYPE_TRANSPORT_FLOOD) return 0;
  uint8_t best_depth = 0;
  const int region_count = region_map.getCount();
  for (int i = 0; i < region_count; i++) {
    const RegionEntry* region = region_map.getByIdx(i);
    if ((region->flags & REGION_DENY_FLOOD) != 0) continue;
    uint8_t depth = getRegionDepth(region);
    if (depth <= best_depth) continue;

    TransportKey keys[4];
    int key_count = region_map.getTransportKeysFor(*region, keys, 4);
    for (int key_idx = 0; key_idx < key_count; key_idx++) {
      if (keys[key_idx].calcTransportCode(packet) == packet->transport_codes[0]) {
        best_depth = depth;
        break;
      }
    }
  }
  return best_depth;
}

static bool parseFloodModerationUnsigned(const char* text, uint32_t maximum, uint32_t& value) {
  if (text == NULL || *text == 0) return false;
  uint32_t parsed = 0;
  for (const char* p = text; *p; p++) {
    if (*p < '0' || *p > '9') return false;
    uint32_t digit = (uint32_t)(*p - '0');
    if (digit > maximum || parsed > (maximum - digit) / 10U) return false;
    parsed = parsed * 10U + digit;
  }
  value = parsed;
  return true;
}

// Returns 1 for a token, 0 at end of input, and -1 for malformed/oversize input.
static int takeFloodModerationToken(const char*& cursor, char* dest, size_t dest_len) {
  cursor = skipFloodFilterSpaces(cursor);
  if (*cursor == 0) return 0;
  char quote = 0;
  if (*cursor == '\'' || *cursor == '"') quote = *cursor++;
  const char* start = cursor;
  if (quote) {
    while (*cursor && *cursor != quote) cursor++;
    if (*cursor != quote) return -1;
  } else {
    while (*cursor && *cursor != ' ') cursor++;
  }
  size_t len = (size_t)(cursor - start);
  if (len >= dest_len) return -1;
  memcpy(dest, start, len);
  dest[len] = 0;
  if (quote) {
    cursor++;
    if (*cursor != 0 && *cursor != ' ') return -1;
  }
  return 1;
}

static bool parseFloodModerationChannel(const char* text, uint8_t secret[PUB_KEY_SIZE],
                                        uint8_t& key_len, uint8_t hash_prefix[FLOOD_CHANNEL_KEY_PREFIX_LEN],
                                        char* name, size_t name_len) {
  if (text == NULL || *text == 0) return false;
  memset(secret, 0, PUB_KEY_SIZE);
  if (floodFilterAsciiEqual(text, "public")) {
    key_len = CIPHER_KEY_SIZE;
    memcpy(secret, FLOOD_PUBLIC_CHANNEL_SECRET, sizeof(FLOOD_PUBLIC_CHANNEL_SECRET));
    StrHelper::strncpy(name, "public", name_len);
  } else if (text[0] == '#' && text[1] != 0) {
    key_len = CIPHER_KEY_SIZE;
    mesh::Utils::sha256(secret, key_len, (const uint8_t*)text, strlen(text));
    StrHelper::strncpy(name, text, name_len);
  } else {
    size_t hex_len = strlen(text);
    if (hex_len != CIPHER_KEY_SIZE * 2 && hex_len != PUB_KEY_SIZE * 2) return false;
    for (size_t i = 0; i < hex_len; i++) {
      if (!mesh::Utils::isHexChar(text[i])) return false;
    }
    key_len = (uint8_t)(hex_len / 2);
    if (!mesh::Utils::fromHex(secret, key_len, text)) return false;
    mesh::Utils::sha256(hash_prefix, FLOOD_CHANNEL_KEY_PREFIX_LEN, secret, key_len);
    char prefix_hex[FLOOD_CHANNEL_KEY_PREFIX_LEN * 2 + 1];
    mesh::Utils::toHex(prefix_hex, hash_prefix, FLOOD_CHANNEL_KEY_PREFIX_LEN);
    snprintf(name, name_len, "key:%s", prefix_hex);
  }
  mesh::Utils::sha256(hash_prefix, FLOOD_CHANNEL_KEY_PREFIX_LEN, secret, key_len);
  return true;
}

static bool parseFloodRuleChannel(
    const char* text, uint8_t secret[PUB_KEY_SIZE], uint8_t& key_len,
    uint8_t hash_prefix[FLOOD_CHANNEL_KEY_PREFIX_LEN], char* name,
    size_t name_len) {
  if (text && floodFilterAsciiEqual(text, "meshmapper")) {
    memset(secret, 0, PUB_KEY_SIZE);
    key_len = sizeof(FloodFilterPolicy::MESH_MAPPER_KEY);
    memcpy(secret, FloodFilterPolicy::MESH_MAPPER_KEY, key_len);
    mesh::Utils::sha256(hash_prefix, FLOOD_CHANNEL_KEY_PREFIX_LEN, secret, key_len);
    StrHelper::strncpy(name, "meshmapper", name_len);
    return true;
  }
  uint8_t channel_hash = 0;
  if (!FloodFilterPolicy::parseChannelHashMatcher(text, channel_hash)) {
    return parseFloodModerationChannel(
        text, secret, key_len, hash_prefix, name, name_len);
  }

  memset(secret, 0, PUB_KEY_SIZE);
  memset(hash_prefix, 0, FLOOD_CHANNEL_KEY_PREFIX_LEN);
  key_len = FloodFilterPolicy::CHANNEL_HASH_ONLY_LEN;
  secret[0] = channel_hash;
  hash_prefix[0] = channel_hash;
  int written = snprintf(name, name_len, "hash:%02X", channel_hash);
  return written >= 0 && (size_t)written < name_len;
}

static bool parseFloodChannelScopeIndex(const char*& cursor, int& index) {
  cursor = skipFloodFilterSpaces(cursor);
  index = -1;
  if (*cursor != '.') return true;
  cursor++;
  const char* start = cursor;
  while (*cursor >= '0' && *cursor <= '9') cursor++;
  size_t len = (size_t)(cursor - start);
  char text[4];
  if (len == 0 || len >= sizeof(text)) return false;
  memcpy(text, start, len);
  text[len] = 0;
  uint8_t slot = 0;
  if (!parseFloodFilterUnsigned(text, FLOOD_CHANNEL_SCOPE_SLOTS, slot) || slot == 0) return false;
  if (*cursor != 0 && *cursor != ' ') return false;
  cursor = skipFloodFilterSpaces(cursor);
  index = slot - 1;
  return true;
}

void MyMesh::formatFloodChannelScopeDetail(int index, char* reply, size_t reply_len) {
  if (index < 0 || index >= FLOOD_CHANNEL_SCOPE_SLOTS) {
    snprintf(reply, reply_len, MESH_CLI_REPLY_TEXT("Err - scope slot must be 1-%d", "Err - scope slot: 1-%d"), FLOOD_CHANNEL_SCOPE_SLOTS);
    return;
  }
  const auto& entry = floodChannelScopes()[index];
  if (entry.target_id == 0) {
    snprintf(reply, reply_len, "> %d empty", index + 1);
    return;
  }

  char channel[12];
  uint8_t selector =
      FloodFilterPolicy::channelScopeMatchSelectorValue(entry.selector);
  const char* wildcard = wildcardFloodChannelScopeName(selector);
  if (wildcard != NULL) {
    strcpy(channel, wildcard);
  } else {
    uint8_t prefix[FLOOD_CHANNEL_KEY_PREFIX_LEN];
    mesh::Utils::sha256(prefix, sizeof(prefix), entry.secret, selector);
    mesh::Utils::toHex(channel, prefix, sizeof(prefix));
  }
  char path[24];
  uint8_t path_selector =
      FloodFilterPolicy::scopePathSelectorValue(entry.selector);
  if (path_selector == FloodFilterPolicy::SCOPE_PATH_BLACKLIST) {
    strcpy(path, " path=blacklist");
  } else {
    uint8_t bucket =
        FloodFilterPolicy::scopeBridgeBucketIndex(entry.selector);
    if (bucket != FloodFilterPolicy::SCOPE_PATH_INVALID_BUCKET) {
      snprintf(path, sizeof(path), " path=bucket:%u",
               (unsigned int)bucket + 1U);
    } else {
      path[0] = 0;
    }
  }
  const char* timing =
      FloodFilterPolicy::scopeUsesSlowTiming(entry.selector) ? " tx=slow" : "";
  if (FloodFilterPolicy::channelScopeUsesDirectTarget(entry.selector)) {
    snprintf(reply, reply_len, "> %d match=%s%s scope=%s%s",
             index + 1, channel, path,
             floodChannelDirectScopes()[entry.target_id - 1], timing);
    return;
  }

  RegionEntry* region = region_map.findById(entry.target_id);
  if (region != NULL) {
    snprintf(reply, reply_len, "> %d match=%s%s scope=%s%s",
             index + 1, channel, path, region->name, timing);
  } else {
    snprintf(reply, reply_len, "> %d match=%s%s scope=id:%u?%s", index + 1,
             channel, path, (unsigned int)entry.target_id, timing);
  }
}

void MyMesh::formatFloodChannelScopes(const char* args, char* reply) {
  const char* cursor = args;
  int index = -1;
  if (!parseFloodChannelScopeIndex(cursor, index)) {
    snprintf(reply, 160, MESH_CLI_REPLY_TEXT("Err - scope slot must be 1-%d", "Err - scope slot: 1-%d"), FLOOD_CHANNEL_SCOPE_SLOTS);
    return;
  }
  if (*cursor != 0) {
    strcpy(reply, MESH_CLI_REPLY_TEXT("Err - use get flood.channel.scope[.n]", "Err - get flood.channel.scope[.n]"));
    return;
  }
  if (index >= 0) {
    formatFloodChannelScopeDetail(index, reply, 160);
    return;
  }

  int active = 0;
  for (int i = 0; i < FLOOD_CHANNEL_SCOPE_SLOTS; i++) {
    if (floodChannelScopes()[i].target_id != 0) active++;
  }
#if defined(STM32_PLATFORM)
  snprintf(reply, 160, "> %d/%d",
#else
  snprintf(reply, 160, "> %d/%d active; use get flood.channel.scope.<n>",
#endif
           active, FLOOD_CHANNEL_SCOPE_SLOTS);
}

void MyMesh::setFloodChannelScope(const char* args, char* reply) {
  const char* cursor = args;
  int requested_slot = -1;
  if (!parseFloodChannelScopeIndex(cursor, requested_slot)) {
    strcpy(reply, "Err - bad scope slot");
    return;
  }

  char channel_text[80];
  char target_text[40];
  if (takeFloodModerationToken(cursor, channel_text, sizeof(channel_text)) != 1
      || takeFloodModerationToken(cursor, target_text, sizeof(target_text)) != 1) {
    strcpy(reply, FLOOD_CHANNEL_SCOPE_USAGE);
    return;
  }
  bool slow_timing = false;
  uint8_t path_selector = FloodFilterPolicy::SCOPE_PATH_NONE;
  bool timing_set = false;
  bool path_set = false;
  char option[20];
  int option_result;
  while ((option_result =
              takeFloodModerationToken(cursor, option, sizeof(option))) == 1) {
    if (floodFilterAsciiEqual(option, "tx=slow")
        || floodFilterAsciiEqual(option, "tx=fast")
        || floodFilterAsciiEqual(option, "tx=s")
        || floodFilterAsciiEqual(option, "tx=f")) {
      if (timing_set) {
        strcpy(reply, "Err - duplicate tx timing");
        return;
      }
      timing_set = true;
      slow_timing = floodFilterAsciiEqual(option, "tx=slow")
          || floodFilterAsciiEqual(option, "tx=s");
    } else if (floodFilterAsciiEqual(option, "path=blacklist")
        || floodFilterAsciiEqual(option, "p=bl")) {
      if (path_set) {
        strcpy(reply, "Err - duplicate path matcher");
        return;
      }
      path_set = true;
      path_selector = FloodFilterPolicy::SCOPE_PATH_BLACKLIST;
    } else if (strncmp(option, "path=bucket:", 12) == 0
        || strncmp(option, "p=b", 3) == 0) {
      if (path_set) {
        strcpy(reply, "Err - duplicate path matcher");
        return;
      }
      uint8_t bucket = 0;
      if (!parseFloodFilterUnsigned(
              option + (option[0] == 'p' && option[1] == '=' ? 3 : 12),
              FLOOD_RETRY_BRIDGE_BUCKETS, bucket)
          || bucket == 0) {
        strcpy(reply, MESH_CLI_REPLY_TEXT("Err - path bucket must be 1-6", "Err - path bucket: 1-6"));
        return;
      }
      path_set = true;
      path_selector = (uint8_t)(
          FloodFilterPolicy::SCOPE_PATH_BRIDGE_BUCKET_BASE + bucket - 1U);
    } else {
      strcpy(reply, FLOOD_CHANNEL_SCOPE_USAGE);
      return;
    }
  }
  if (option_result < 0) {
    strcpy(reply, FLOOD_CHANNEL_SCOPE_USAGE);
    return;
  }

  bool direct_target = floodFilterAsciiStartsWith(target_text, "scope=");
  char direct_scope_name[FLOOD_PACKET_FILTER_SCOPE_NAME_LEN];
  memset(direct_scope_name, 0, sizeof(direct_scope_name));
  RegionEntry* region = NULL;
  if (direct_target) {
    if (!normalizeFloodFilterScopeName(
            target_text + strlen("scope="), direct_scope_name,
            sizeof(direct_scope_name))) {
      strcpy(reply,
             MESH_CLI_REPLY_TEXT("Err - scope must be a public name of at most 30 characters", "Err - scope: public name, max 30 chars"));
      return;
    }
  } else {
    region = region_map.findByNamePrefix(target_text);
    TransportKey scope;
    if (region == NULL || region->isWildcard()
        || (region->flags & REGION_DENY_FLOOD) != 0
        || region_map.getTransportKeysFor(*region, &scope, 1) <= 0
        || scope.isNull()) {
      strcpy(reply, "Err - bad scope region");
      return;
    }
  }

  uint8_t secret[PUB_KEY_SIZE];
  memset(secret, 0, sizeof(secret));
  uint8_t selector = FLOOD_CHANNEL_SCOPE_TXT_ANY;
  uint8_t key_len = 0;
  uint8_t hash_prefix[FLOOD_CHANNEL_KEY_PREFIX_LEN];
  memset(hash_prefix, 0, sizeof(hash_prefix));
  if (strcmp(channel_text, "*") == 0 || floodFilterAsciiEqual(channel_text, "txt:*")) {
    selector = FLOOD_CHANNEL_SCOPE_TXT_ANY;
  } else if (floodFilterAsciiEqual(channel_text, "login:*")) {
    selector = FLOOD_CHANNEL_SCOPE_LOGIN_ANY;
  } else if (floodFilterAsciiEqual(channel_text, "other:*")) {
    selector = FLOOD_CHANNEL_SCOPE_OTHER_ANY;
  } else {
    char ignored_name[FLOOD_GROUP_MODERATION_NAME_LEN];
    if (!parseFloodModerationChannel(channel_text, secret, key_len, hash_prefix,
                                     ignored_name, sizeof(ignored_name))) {
      strcpy(reply, "Err - bad scope matcher");
      return;
    }
    selector = key_len;
  }

  int matching_slot = -1;
  int free_slot = -1;
  for (int i = 0; i < FLOOD_CHANNEL_SCOPE_SLOTS; i++) {
    const auto& entry = floodChannelScopes()[i];
    if (entry.target_id == 0) {
      if (free_slot < 0) free_slot = i;
    } else if (FloodFilterPolicy::channelScopeMatchSelectorValue(
                   entry.selector) == selector
        && FloodFilterPolicy::scopePathSelectorValue(entry.selector)
            == path_selector
        && (!isExactFloodChannelScopeSelector(selector)
            || memcmp(entry.secret, secret, PUB_KEY_SIZE) == 0)) {
      matching_slot = i;
      break;
    }
  }
  int slot = requested_slot >= 0 ? requested_slot : (matching_slot >= 0 ? matching_slot : free_slot);
  if (slot < 0) {
    strcpy(reply, "Err - scope table full");
    return;
  }

  int direct_scope_slot = -1;
  int changed_direct_scope_slot = -1;
  char previous_direct_scope[FLOOD_PACKET_FILTER_SCOPE_NAME_LEN];
  memset(previous_direct_scope, 0, sizeof(previous_direct_scope));
  if (direct_target) {
    int reusable_direct_scope_slot = -1;
    for (int i = 0; i < FLOOD_CHANNEL_DIRECT_SCOPE_SLOTS; i++) {
      if (strcmp(floodChannelDirectScopes()[i], direct_scope_name) == 0) {
        direct_scope_slot = i;
        break;
      }
      if (reusable_direct_scope_slot < 0) {
        bool referenced = false;
        for (int row = 0; row < FLOOD_CHANNEL_SCOPE_SLOTS; row++) {
          if (row == slot) continue;
          const auto& entry = floodChannelScopes()[row];
          if (entry.target_id == i + 1
              && FloodFilterPolicy::channelScopeUsesDirectTarget(
                  entry.selector)) {
            referenced = true;
            break;
          }
        }
        if (!referenced) {
          reusable_direct_scope_slot = i;
        }
      }
    }
    if (direct_scope_slot < 0) {
      direct_scope_slot = reusable_direct_scope_slot;
    }
    if (direct_scope_slot < 0) {
      strcpy(reply, "Err - scope table full");
      return;
    }
    if (strcmp(floodChannelDirectScopes()[direct_scope_slot],
               direct_scope_name) != 0) {
      changed_direct_scope_slot = direct_scope_slot;
      memcpy(previous_direct_scope,
             floodChannelDirectScopes()[direct_scope_slot],
             sizeof(previous_direct_scope));
      StrHelper::strzcpy(floodChannelDirectScopes()[direct_scope_slot],
                         direct_scope_name,
                         sizeof(floodChannelDirectScopes()[direct_scope_slot]));
    }
  }

  uint8_t target_selector =
      FloodFilterPolicy::encodeChannelScopeTargetSelector(selector,
                                                          direct_target);

  FloodChannelScopeEntry previous = floodChannelScopes()[slot];
  auto& entry = floodChannelScopes()[slot];
  memset(&entry, 0, sizeof(entry));
  entry.target_id = direct_target ? direct_scope_slot + 1 : region->id;
  entry.selector =
      FloodFilterPolicy::encodeScopeSelector(
          target_selector, slow_timing, path_selector);
  if (isExactFloodChannelScopeSelector(selector)) {
    entry.channel_hash = hash_prefix[0];
    memcpy(entry.secret, secret, sizeof(entry.secret));
  }
  if (!saveFloodChannelScopes()) {
    entry = previous;
    if (changed_direct_scope_slot >= 0) {
      memcpy(floodChannelDirectScopes()[changed_direct_scope_slot],
             previous_direct_scope, sizeof(previous_direct_scope));
    }
    strcpy(reply, "Err - save failed");
    return;
  }
  formatFloodChannelScopeDetail(slot, reply, 160);
}

void MyMesh::deleteFloodChannelScope(const char* args, char* reply) {
  const char* cursor = skipFloodFilterSpaces(args);
  if (floodFilterAsciiEqual(cursor, "all")) {
    if (!saveFloodChannelScopes(true)) {
      strcpy(reply, "Err - save failed");
    } else {
      memset(floodChannelScopes(), 0, sizeof(floodChannelScopes()));
      memset(floodChannelDirectScopes(), 0,
             sizeof(floodChannelDirectScopes()));
      strcpy(reply, "OK");
    }
    return;
  }

  int index = -1;
  if (!parseFloodChannelScopeIndex(cursor, index)) index = -1;
  if (index < 0 || *cursor != 0) {
    strcpy(reply, MESH_CLI_REPLY_TEXT("Err - use: del flood.channel.scope.<n>|all", "Err - del flood.channel.scope.<n>|all"));
    return;
  }
  if (floodChannelScopes()[index].target_id == 0) {
    strcpy(reply, "Err - empty scope slot");
    return;
  }
  FloodChannelScopeEntry previous = floodChannelScopes()[index];
  memset(&floodChannelScopes()[index], 0, sizeof(floodChannelScopes()[index]));
  if (!saveFloodChannelScopes()) {
    floodChannelScopes()[index] = previous;
    strcpy(reply, "Err - save failed");
  } else {
    strcpy(reply, "OK");
  }
}

void MyMesh::formatFloodChannelScopeRequirementDetail(
    int index, char* reply, size_t reply_len) const {
  if (index < 0 || index >= FLOOD_CHANNEL_SCOPE_REQUIRE_SLOTS) {
    snprintf(reply, reply_len, MESH_CLI_REPLY_TEXT("Err - require slot must be 1-%d", "Err - require slot: 1-%d"),
             FLOOD_CHANNEL_SCOPE_REQUIRE_SLOTS);
    return;
  }
  const auto& entry = floodChannelScopeRequirements()[index];
  if (entry.key_len == 0) {
    snprintf(reply, reply_len, "> %d empty", index + 1);
    return;
  }

  uint8_t prefix[FLOOD_CHANNEL_KEY_PREFIX_LEN];
  char prefix_text[FLOOD_CHANNEL_KEY_PREFIX_LEN * 2 + 1];
  mesh::Utils::sha256(prefix, sizeof(prefix), entry.secret, entry.key_len);
  mesh::Utils::toHex(prefix_text, prefix, sizeof(prefix));
  snprintf(reply, reply_len, "> %d match=%s key=%u require=scope",
           index + 1, prefix_text, (unsigned int)entry.key_len * 8U);
}

void MyMesh::formatFloodChannelScopeRequirements(const char* args,
                                                 char* reply) {
  const char* cursor = args;
  int index = -1;
  if (!parseFloodChannelScopeIndex(cursor, index)) {
    snprintf(reply, 160, MESH_CLI_REPLY_TEXT("Err - require slot must be 1-%d", "Err - require slot: 1-%d"),
             FLOOD_CHANNEL_SCOPE_REQUIRE_SLOTS);
    return;
  }
  if (*cursor != 0) {
    strcpy(reply, MESH_CLI_REPLY_TEXT("Err - use get flood.channel.scope.require[.n]", "Err - get flood.channel.scope.require[.n]"));
    return;
  }
  if (index >= 0) {
    formatFloodChannelScopeRequirementDetail(index, reply, 160);
    return;
  }

  int active = 0;
  for (int i = 0; i < FLOOD_CHANNEL_SCOPE_REQUIRE_SLOTS; i++) {
    if (floodChannelScopeRequirements()[i].key_len != 0) active++;
  }
  snprintf(reply, 160,
           "> %d/%d active; listed=require allowed scope, others=bypass",
           active, FLOOD_CHANNEL_SCOPE_REQUIRE_SLOTS);
}

void MyMesh::setFloodChannelScopeRequirement(const char* args, char* reply) {
  const char* cursor = args;
  int requested_slot = -1;
  if (!parseFloodChannelScopeIndex(cursor, requested_slot)) {
    strcpy(reply, "Err - bad require slot");
    return;
  }

  char channel_text[80];
  char extra[2];
  if (takeFloodModerationToken(cursor, channel_text, sizeof(channel_text)) != 1
      || takeFloodModerationToken(cursor, extra, sizeof(extra)) != 0) {
    strcpy(reply,
           MESH_CLI_REPLY_TEXT("Err - use: set flood.channel.scope.require[.n] <channel>", "Err - set flood.channel.scope.require[.n] <channel>"));
    return;
  }

  uint8_t secret[PUB_KEY_SIZE];
  uint8_t key_len = 0;
  uint8_t hash_prefix[FLOOD_CHANNEL_KEY_PREFIX_LEN];
  char ignored_name[FLOOD_GROUP_MODERATION_NAME_LEN];
  if (!parseFloodModerationChannel(channel_text, secret, key_len, hash_prefix,
                                   ignored_name, sizeof(ignored_name))) {
    strcpy(reply, MESH_CLI_REPLY_TEXT("Err - channel must be public, #name, or 128/256-bit key", "Err - channel: public|#name|128/256-bit key"));
    return;
  }

  int matching_slot = -1;
  int free_slot = -1;
  for (int i = 0; i < FLOOD_CHANNEL_SCOPE_REQUIRE_SLOTS; i++) {
    const auto& entry = floodChannelScopeRequirements()[i];
    if (entry.key_len == 0) {
      if (free_slot < 0) free_slot = i;
    } else if (entry.key_len == key_len
        && memcmp(entry.secret, secret, PUB_KEY_SIZE) == 0) {
      matching_slot = i;
      break;
    }
  }
  int slot = requested_slot >= 0
      ? requested_slot
      : (matching_slot >= 0 ? matching_slot : free_slot);
  if (slot < 0) {
    strcpy(reply, "Err - scope require table full");
    return;
  }

  FloodChannelScopeRequireEntry previous =
      floodChannelScopeRequirements()[slot];
  auto& entry = floodChannelScopeRequirements()[slot];
  memset(&entry, 0, sizeof(entry));
  entry.key_len = key_len;
  entry.channel_hash = hash_prefix[0];
  memcpy(entry.secret, secret, sizeof(entry.secret));
  if (entry.key_len == CIPHER_KEY_SIZE) {
    memset(&entry.secret[CIPHER_KEY_SIZE], 0,
           PUB_KEY_SIZE - CIPHER_KEY_SIZE);
  }

  if (!saveFloodChannelScopeRequirements()) {
    entry = previous;
    strcpy(reply, "Err - save failed");
    return;
  }
  formatFloodChannelScopeRequirementDetail(slot, reply, 160);
}

void MyMesh::deleteFloodChannelScopeRequirement(const char* args,
                                                char* reply) {
  const char* cursor = skipFloodFilterSpaces(args);
  if (floodFilterAsciiEqual(cursor, "all")) {
    if (!saveFloodChannelScopeRequirements(true)) {
      strcpy(reply, "Err - save failed");
    } else {
      memset(floodChannelScopeRequirements(), 0,
             sizeof(floodChannelScopeRequirements()));
      strcpy(reply, "OK");
    }
    return;
  }

  int index = -1;
  if (!parseFloodChannelScopeIndex(cursor, index)) index = -1;
  if (index < 0 || *cursor != 0) {
    strcpy(reply, MESH_CLI_REPLY_TEXT("Err - use: del flood.channel.scope.require.<n>|all", "Err - del flood.channel.scope.require.<n>|all"));
    return;
  }
  if (floodChannelScopeRequirements()[index].key_len == 0) {
    strcpy(reply, "Err - empty require slot");
    return;
  }

  FloodChannelScopeRequireEntry previous =
      floodChannelScopeRequirements()[index];
  memset(&floodChannelScopeRequirements()[index], 0,
         sizeof(floodChannelScopeRequirements()[index]));
  if (!saveFloodChannelScopeRequirements()) {
    floodChannelScopeRequirements()[index] = previous;
    strcpy(reply, "Err - save failed");
  } else {
    strcpy(reply, "OK");
  }
}

#if MESH_ENABLE_FLOOD_GROUP_MODERATION

static bool parseFloodModerationPath(const char* text, uint8_t& hash_size, uint8_t& path_hops,
                                     uint8_t path[FLOOD_GROUP_MODERATION_PATH_BYTES_MAX]) {
  memset(path, 0, FLOOD_GROUP_MODERATION_PATH_BYTES_MAX);
  if (text == NULL || *text == 0 || strcmp(text, "*") == 0) {
    hash_size = 0;
    path_hops = 0;
    return text != NULL && *text != 0;
  }
  if (strlen(text) >= 32) return false;
  char input[32];
  strcpy(input, text);
  char* token = input;
  uint8_t parsed_size = 0;
  uint8_t count = 0;
  while (token != NULL) {
    char* comma = strchr(token, ',');
    if (comma) *comma = 0;
    size_t hex_len = strlen(token);
    if (hex_len != 2 && hex_len != 4 && hex_len != 6) return false;
    uint8_t token_size = (uint8_t)(hex_len / 2);
    if ((parsed_size != 0 && parsed_size != token_size)
        || count >= FLOOD_GROUP_MODERATION_PATH_HOPS_MAX) return false;
    for (size_t i = 0; i < hex_len; i++) {
      if (!mesh::Utils::isHexChar(token[i])) return false;
    }
    parsed_size = token_size;
    if (!mesh::Utils::fromHex(&path[count * parsed_size], parsed_size, token)) return false;
    count++;
    token = comma ? comma + 1 : NULL;
  }
  if (count == 0) return false;
  hash_size = parsed_size;
  path_hops = count;
  return true;
}

static void formatFloodModerationPath(char* dest, size_t dest_len, uint8_t hash_size, uint8_t path_hops,
                                      const uint8_t path[FLOOD_GROUP_MODERATION_PATH_BYTES_MAX]) {
  if (hash_size == 0 || path_hops == 0) {
    StrHelper::strncpy(dest, "*", dest_len);
    return;
  }
  size_t used = 0;
  dest[0] = 0;
  for (uint8_t i = 0; i < path_hops; i++) {
    char hop[7];
    mesh::Utils::toHex(hop, &path[i * hash_size], hash_size);
    int written = snprintf(&dest[used], dest_len - used, "%s%s", i == 0 ? "" : ",", hop);
    if (written < 0 || (size_t)written >= dest_len - used) {
      dest[dest_len - 1] = 0;
      return;
    }
    used += (size_t)written;
  }
}

static bool floodModerationSenderNameValid(const char* sender) {
  if (sender == NULL || *sender == 0 || strlen(sender) >= FLOOD_GROUP_MODERATION_NAME_LEN) return false;
  if (strcmp(sender, "*") == 0) return true;
  for (const char* p = sender; *p; p++) {
    if (*p == ':' || *p == '\r' || *p == '\n' || (uint8_t)*p < 0x20) return false;
  }
  return true;
}

static bool floodModerationPathMatches(const mesh::Packet* packet, uint8_t hash_size, uint8_t path_hops,
                                       const uint8_t path[FLOOD_GROUP_MODERATION_PATH_BYTES_MAX]) {
  if (path_hops == 0) return true;
  if (packet == NULL || packet->getPathHashSize() != hash_size
      || packet->getPathHashCount() < path_hops) return false;
  return memcmp(packet->path, path, path_hops * hash_size) == 0;
}

bool MyMesh::readFloodGroupModerationFile(
    const char* path, FloodGroupModerationEntry* entries, bool* readable) const {
  if (readable) *readable = false;
  if (_fs == NULL) return false;
  if (!_fs->exists(path)) {
    if (readable) *readable = true;
    return false;
  }
  File file = openFloodSettingsRead(_fs, path);
  if (!file) return false;
  if (entries) memset(entries, 0, sizeof(FloodGroupModerationEntry) * FLOOD_GROUP_MODERATION_SLOTS);
  uint8_t magic[4];
  uint8_t count = 0;
  bool complete = file.size() < 5
      || (file.read(magic, sizeof(magic)) == sizeof(magic)
          && file.read(&count, sizeof(count)) == sizeof(count));
  bool success = file.size() >= 5 && complete
      && memcmp(magic, "FGM1", sizeof(magic)) == 0
      && count <= FLOOD_GROUP_MODERATION_SLOTS
      && file.size() == 5U + count * (2U + PUB_KEY_SIZE
          + 2U * FLOOD_GROUP_MODERATION_NAME_LEN + 3U
          + FLOOD_GROUP_MODERATION_PATH_BYTES_MAX + sizeof(uint16_t));
  FloodGroupModerationEntry scratch;
  for (int i = 0; success && i < count; i++) {
    auto& entry = entries ? entries[i] : scratch;
    memset(&entry, 0, sizeof(entry));
    uint8_t active = 0;
    complete = file.read(&active, sizeof(active)) == sizeof(active)
        && file.read(&entry.key_len, sizeof(entry.key_len)) == sizeof(entry.key_len)
        && file.read(entry.secret, sizeof(entry.secret)) == sizeof(entry.secret)
        && file.read((uint8_t*)entry.channel_name, sizeof(entry.channel_name)) == sizeof(entry.channel_name)
        && file.read((uint8_t*)entry.sender, sizeof(entry.sender)) == sizeof(entry.sender)
        && file.read(&entry.path_hash_size, sizeof(entry.path_hash_size)) == sizeof(entry.path_hash_size)
        && file.read(&entry.path_hops, sizeof(entry.path_hops)) == sizeof(entry.path_hops)
        && file.read(entry.path, sizeof(entry.path)) == sizeof(entry.path)
        && file.read(&entry.max_hops, sizeof(entry.max_hops)) == sizeof(entry.max_hops)
        && file.read((uint8_t*)&entry.rate_per_minute, sizeof(entry.rate_per_minute)) == sizeof(entry.rate_per_minute);
    entry.active = active != 0;
    success = complete && active <= 1;
    if (success && entry.active) {
      bool path_valid = (entry.path_hops == 0 && entry.path_hash_size == 0)
          || (entry.path_hops >= 1 && entry.path_hops <= FLOOD_GROUP_MODERATION_PATH_HOPS_MAX
              && entry.path_hash_size >= 1 && entry.path_hash_size <= 3);
      bool hops_valid = entry.max_hops == FLOOD_GROUP_MODERATION_HOPS_ALL
          || entry.max_hops <= FLOOD_PACKET_FILTER_MAX_HOPS;
      success = (entry.key_len == CIPHER_KEY_SIZE || entry.key_len == PUB_KEY_SIZE)
          && memchr(entry.channel_name, 0, sizeof(entry.channel_name)) != NULL
          && memchr(entry.sender, 0, sizeof(entry.sender)) != NULL
          && entry.channel_name[0] != 0 && floodModerationSenderNameValid(entry.sender)
          && path_valid && hops_valid;
      if (success) {
        mesh::Utils::sha256(entry.hash_prefix, sizeof(entry.hash_prefix), entry.secret, entry.key_len);
      }
    }
  }
  file.close();
  if (readable) *readable = complete;
  return success;
}

bool MyMesh::recoverFloodGroupModeration() {
  if (_fs == NULL) return false;
  bool readable = false;
  if (readFloodGroupModerationFile(FLOOD_GROUP_MODERATION_FILE, NULL, &readable)) {
    // A complete public image wins over uncommitted scratch and an old backup.
    if (_fs->exists(FLOOD_GROUP_MODERATION_TEMP_FILE)
        && !_fs->remove(FLOOD_GROUP_MODERATION_TEMP_FILE)) return false;
    if (_fs->exists(FLOOD_GROUP_MODERATION_BACKUP_FILE)
        && !_fs->remove(FLOOD_GROUP_MODERATION_BACKUP_FILE)) return false;
    return true;
  }
  if (!readable) return false;
  const char* candidate = NULL;
  if (readFloodGroupModerationFile(FLOOD_GROUP_MODERATION_BACKUP_FILE, NULL, &readable)) {
    candidate = FLOOD_GROUP_MODERATION_BACKUP_FILE;
  } else {
    if (!readable) return false;
    if (readFloodGroupModerationFile(FLOOD_GROUP_MODERATION_TEMP_FILE, NULL, &readable))
      candidate = FLOOD_GROUP_MODERATION_TEMP_FILE;
    else if (!readable) return false;
  }
  if (candidate) {
    if (_fs->exists(FLOOD_GROUP_MODERATION_FILE)
        && !_fs->remove(FLOOD_GROUP_MODERATION_FILE)) return false;
    _fs->rename(candidate, FLOOD_GROUP_MODERATION_FILE);
    if (!readFloodGroupModerationFile(FLOOD_GROUP_MODERATION_FILE, NULL)) return false;
  }
  // Invalid files fail open, but must not prevent an administrator repairing
  // the table. Never discard a complete candidate after failed promotion.
  if (_fs->exists(FLOOD_GROUP_MODERATION_TEMP_FILE)
      && !_fs->remove(FLOOD_GROUP_MODERATION_TEMP_FILE)) return false;
  if (_fs->exists(FLOOD_GROUP_MODERATION_BACKUP_FILE)
      && !_fs->remove(FLOOD_GROUP_MODERATION_BACKUP_FILE)) return false;
  if (!candidate && _fs->exists(FLOOD_GROUP_MODERATION_FILE)
      && !_fs->remove(FLOOD_GROUP_MODERATION_FILE)) return false;
  return true;
}

void MyMesh::loadFloodGroupModeration() {
  memset(flood_group_moderation, 0, sizeof(flood_group_moderation));
  if (_fs == NULL) return;
  recoverFloodGroupModeration();
  // A recovery failure can still leave a valid public or backup image. Use
  // it for this boot without replacing the sole durable recovery source.
  if (!readFloodGroupModerationFile(FLOOD_GROUP_MODERATION_FILE, flood_group_moderation)
      && !readFloodGroupModerationFile(FLOOD_GROUP_MODERATION_BACKUP_FILE, flood_group_moderation)) {
    memset(flood_group_moderation, 0, sizeof(flood_group_moderation));
  }
}

bool MyMesh::saveFloodGroupModeration() {
  if (!recoverFloodGroupModeration()) return false;
  File file = openFloodSettingsWrite(_fs, FLOOD_GROUP_MODERATION_TEMP_FILE);
  if (!file) return false;
  size_t size = 0;
  uint32_t hash = 2166136261UL;
  auto writeExact = [&file, &size, &hash](const void* data, size_t length) {
    if (file.write((const uint8_t*)data, length) != length) return false;
    hash = updateFloodSettingsHash(hash, (const uint8_t*)data, length);
    size += length;
    return true;
  };
  const uint8_t magic[4] = {'F', 'G', 'M', '1'};
  uint8_t count = FLOOD_GROUP_MODERATION_SLOTS;
  bool success = writeExact(magic, sizeof(magic)) && writeExact(&count, sizeof(count));
  for (int i = 0; success && i < FLOOD_GROUP_MODERATION_SLOTS; i++) {
    const auto& entry = flood_group_moderation[i];
    uint8_t active = entry.active ? 1 : 0;
    success = writeExact(&active, sizeof(active))
        && writeExact(&entry.key_len, sizeof(entry.key_len))
        && writeExact(entry.secret, sizeof(entry.secret))
        && writeExact(entry.channel_name, sizeof(entry.channel_name))
        && writeExact(entry.sender, sizeof(entry.sender))
        && writeExact(&entry.path_hash_size, sizeof(entry.path_hash_size))
        && writeExact(&entry.path_hops, sizeof(entry.path_hops))
        && writeExact(entry.path, sizeof(entry.path))
        && writeExact(&entry.max_hops, sizeof(entry.max_hops))
        && writeExact(&entry.rate_per_minute, sizeof(entry.rate_per_minute));
  }
  file.flush();
  file.close();
  if (!success || !verifyFloodSettingsWrite(_fs, FLOOD_GROUP_MODERATION_TEMP_FILE, size, hash)
      || !readFloodGroupModerationFile(FLOOD_GROUP_MODERATION_TEMP_FILE, NULL)) {
    _fs->remove(FLOOD_GROUP_MODERATION_TEMP_FILE);
    return false;
  }
  if (_fs->exists(FLOOD_GROUP_MODERATION_FILE)) {
    _fs->rename(FLOOD_GROUP_MODERATION_FILE, FLOOD_GROUP_MODERATION_BACKUP_FILE);
    if (_fs->exists(FLOOD_GROUP_MODERATION_FILE)
        || !readFloodGroupModerationFile(FLOOD_GROUP_MODERATION_BACKUP_FILE, NULL)) {
      _fs->remove(FLOOD_GROUP_MODERATION_TEMP_FILE);
      return false;
    }
  }
  _fs->rename(FLOOD_GROUP_MODERATION_TEMP_FILE, FLOOD_GROUP_MODERATION_FILE);
  if (!verifyFloodSettingsWrite(_fs, FLOOD_GROUP_MODERATION_FILE, size, hash)
      || !readFloodGroupModerationFile(FLOOD_GROUP_MODERATION_FILE, NULL)) {
    // Preserve both candidates when publication cannot be confirmed. Recovery
    // selects the complete public image, otherwise the previous backup.
    return false;
  }
  if (_fs->exists(FLOOD_GROUP_MODERATION_BACKUP_FILE))
    _fs->remove(FLOOD_GROUP_MODERATION_BACKUP_FILE);
  return true;
}

#endif

bool MyMesh::decodeFloodGroupPlainText(const mesh::Packet* packet, const uint8_t* secret, uint8_t key_len,
                                       uint32_t& timestamp, char* sender, size_t sender_len) const {
  if (sender != NULL && sender_len > 0) sender[0] = 0;
  if (sender == NULL || sender_len < 2) return false;
  uint8_t data[MAX_PACKET_PAYLOAD];
  mesh::FloodGroupPlainText::View view;
  if (!decodeFloodGroupPlainTextSpan(packet, secret, key_len, data, sizeof(data), view)
      || !view.has_sender || view.sender.size >= sender_len) return false;
  timestamp = view.timestamp;
  memcpy(sender, view.sender.data, view.sender.size);
  sender[view.sender.size] = 0;
  return true;
}

bool MyMesh::decodeFloodGroupPlainTextSpan(
    const mesh::Packet* packet, const uint8_t* secret, uint8_t key_len,
    uint8_t* buffer, size_t capacity, mesh::FloodGroupPlainText::View& view) const {
  view = mesh::FloodGroupPlainText::View{};
  if (packet == NULL || secret == NULL || buffer == NULL
      || !packet->isRouteFlood() || packet->getPayloadType() != PAYLOAD_TYPE_GRP_TXT
      || (key_len != CIPHER_KEY_SIZE && key_len != PUB_KEY_SIZE)
      || packet->payload_len < PATH_HASH_SIZE + CIPHER_MAC_SIZE + CIPHER_BLOCK_SIZE
      || ((packet->payload_len - PATH_HASH_SIZE - CIPHER_MAC_SIZE) % CIPHER_BLOCK_SIZE) != 0
      || capacity < size_t(packet->payload_len - PATH_HASH_SIZE - CIPHER_MAC_SIZE)) return false;

  uint8_t channel_hash = 0;
  mesh::Utils::sha256(&channel_hash, sizeof(channel_hash), secret, key_len);
  if (packet->payload[0] != channel_hash) return false;

  int len = mesh::Utils::MACThenDecrypt(secret, buffer, &packet->payload[PATH_HASH_SIZE],
                                        packet->payload_len - PATH_HASH_SIZE);
  return len > 0 && size_t(len) <= capacity
      && mesh::FloodGroupPlainText::parse(buffer, size_t(len), TXT_TYPE_PLAIN, view);
}

#if MESH_ENABLE_FLOOD_GROUP_MODERATION

bool MyMesh::shouldBlockFloodGroupTextForward(const mesh::Packet* packet) {
  if (packet == NULL || !packet->isRouteFlood() || packet->getPayloadType() != PAYLOAD_TYPE_GRP_TXT
      || packet->payload_len <= PATH_HASH_SIZE + CIPHER_MAC_SIZE) return false;

  uint8_t cached_secret[PUB_KEY_SIZE];
  uint8_t cached_key_len = 0;
  bool cache_present = false;
  bool cache_valid = false;
  uint8_t decrypted[MAX_PACKET_PAYLOAD];
  mesh::FloodGroupPlainText::View decoded;
  uint8_t hops = packet->getPathHashCount();
  uint8_t rate_slots[FLOOD_GROUP_MODERATION_SLOTS];
  uint8_t rate_slot_count = 0;
  uint32_t now = _ms->getMillis();

  for (int i = 0; i < FLOOD_GROUP_MODERATION_SLOTS; i++) {
    auto& entry = flood_group_moderation[i];
    if (!entry.active || packet->payload[0] != entry.hash_prefix[0]
        || !floodModerationPathMatches(packet, entry.path_hash_size, entry.path_hops, entry.path)) continue;

    bool same_cached_key = cache_present && cached_key_len == entry.key_len
        && memcmp(cached_secret, entry.secret, entry.key_len) == 0;
    if (!same_cached_key) {
      cache_present = true;
      cached_key_len = entry.key_len;
      memcpy(cached_secret, entry.secret, entry.key_len);
      cache_valid = false;
      cache_valid = decodeFloodGroupPlainTextSpan(packet, entry.secret, entry.key_len,
                                                  decrypted, sizeof(decrypted), decoded);
    }
    if (!cache_valid || !decoded.has_sender
        || (strcmp(entry.sender, "*") != 0
            && !mesh::FloodGroupPlainText::senderEquals(decoded, entry.sender))) continue;

    bool rule_blocked = entry.max_hops != FLOOD_GROUP_MODERATION_HOPS_ALL && hops >= entry.max_hops;
    if (entry.rate_per_minute != FLOOD_GROUP_MODERATION_RATE_UNLIMITED) {
      uint16_t effective_count = (!entry.rate_window_active
              || now - entry.rate_window_started >= 60000UL)
          ? 0 : entry.rate_window_count;
      if (entry.rate_per_minute == 0 || effective_count >= entry.rate_per_minute) {
        rule_blocked = true;
      }
    }
    if (rule_blocked) {
      MESH_DEBUG_PRINTLN("allowPacketForward: flood.moderation slot=%d channel=%s sender=%.*s hops=%d rate=%d",
                         i + 1, entry.channel_name, int(decoded.sender.size),
                         (const char*)decoded.sender.data, hops, entry.rate_per_minute);
      return true;
    }
    if (entry.rate_per_minute != FLOOD_GROUP_MODERATION_RATE_UNLIMITED) {
      rate_slots[rate_slot_count++] = (uint8_t)i;
    }
  }

  // All matching deny rules accepted the packet. Only now spend the quota for
  // each applicable rate rule, so hop-blocked or otherwise denied packets do
  // not reduce the number of messages this repeater may actually forward.
  for (uint8_t i = 0; i < rate_slot_count; i++) {
    auto& entry = flood_group_moderation[rate_slots[i]];
    if (!entry.rate_window_active || now - entry.rate_window_started >= 60000UL) {
      entry.rate_window_active = true;
      entry.rate_window_started = now;
      entry.rate_window_count = 0;
    }
    entry.rate_window_count++;
  }
  return false;
}

void MyMesh::formatFloodGroupModerationDetail(int index, char* reply, size_t reply_len) const {
  if (index < 0 || index >= FLOOD_GROUP_MODERATION_SLOTS || !flood_group_moderation[index].active) {
    snprintf(reply, reply_len, "Err - empty moderation slot");
    return;
  }
  const auto& entry = flood_group_moderation[index];
  char path[32];
  char rate[24];
  char hops[12];
  formatFloodModerationPath(path, sizeof(path), entry.path_hash_size, entry.path_hops, entry.path);
  if (entry.rate_per_minute == FLOOD_GROUP_MODERATION_RATE_UNLIMITED) strcpy(rate, "unlimited");
  else snprintf(rate, sizeof(rate), "%u/min", (uint32_t)entry.rate_per_minute);
  if (entry.max_hops == FLOOD_GROUP_MODERATION_HOPS_ALL) strcpy(hops, "all");
  else snprintf(hops, sizeof(hops), "%u", (uint32_t)entry.max_hops);
  snprintf(reply, reply_len, "> %d channel=%s sender=\"%s\" path=%s rate=%s hops=%s",
           index + 1, entry.channel_name, entry.sender, path, rate, hops);
}

void MyMesh::formatFloodGroupModeration(const char* args, char* reply) const {
  const char* selector = skipFloodFilterSpaces(args);
  if (*selector == '.') selector = skipFloodFilterSpaces(selector + 1);
  if (*selector != 0) {
    uint8_t slot;
    if (!parseFloodFilterUnsigned(selector, FLOOD_GROUP_MODERATION_SLOTS, slot) || slot == 0) {
      snprintf(reply, 160, "Err - moderation slot must be 1-%d", FLOOD_GROUP_MODERATION_SLOTS);
      return;
    }
    formatFloodGroupModerationDetail(slot - 1, reply, 160);
    return;
  }

  size_t used = (size_t)snprintf(reply, 160, ">");
  int active_count = 0;
  bool truncated = false;
  for (int i = 0; i < FLOOD_GROUP_MODERATION_SLOTS; i++) {
    const auto& entry = flood_group_moderation[i];
    if (!entry.active) continue;
    active_count++;
    char action[20];
    if (entry.rate_per_minute == 0) strcpy(action, "drop");
    else if (entry.rate_per_minute != FLOOD_GROUP_MODERATION_RATE_UNLIMITED) {
      snprintf(action, sizeof(action), "r%u", (uint32_t)entry.rate_per_minute);
    } else if (entry.max_hops != FLOOD_GROUP_MODERATION_HOPS_ALL) {
      snprintf(action, sizeof(action), "h%u", (uint32_t)entry.max_hops);
    } else {
      strcpy(action, "off");
    }
    char item[72];
    snprintf(item, sizeof(item), " %d=%s/%s@%s", i + 1, entry.channel_name, entry.sender, action);
    size_t item_len = strlen(item);
    if (used + item_len >= 156) {
      truncated = true;
      break;
    }
    memcpy(&reply[used], item, item_len + 1);
    used += item_len;
  }
  if (active_count == 0) strcpy(reply, "> off");
  else if (truncated) StrHelper::strncpy(&reply[used], " ...", 160 - used);
}

void MyMesh::setFloodGroupModeration(const char* args, char* reply) {
  const char* cursor = skipFloodFilterSpaces(args);
  int requested_slot = -1;
  if (*cursor == '.') {
    cursor++;
    const char* slot_start = cursor;
    while (*cursor >= '0' && *cursor <= '9') cursor++;
    size_t slot_len = (size_t)(cursor - slot_start);
    char slot_text[8];
    if (slot_len == 0 || slot_len >= sizeof(slot_text)) {
      snprintf(reply, 160, "Err - moderation slot must be 1-%d", FLOOD_GROUP_MODERATION_SLOTS);
      return;
    }
    memcpy(slot_text, slot_start, slot_len);
    slot_text[slot_len] = 0;
    uint8_t slot;
    if (!parseFloodFilterUnsigned(slot_text, FLOOD_GROUP_MODERATION_SLOTS, slot) || slot == 0) {
      snprintf(reply, 160, "Err - moderation slot must be 1-%d", FLOOD_GROUP_MODERATION_SLOTS);
      return;
    }
    requested_slot = slot - 1;
    if (*cursor != ' ') {
      strcpy(reply, "Err - expected channel, sender, and action");
      return;
    }
  }

  char channel_text[80];
  char sender[FLOOD_GROUP_MODERATION_NAME_LEN];
  int token_result = takeFloodModerationToken(cursor, channel_text, sizeof(channel_text));
  if (token_result != 1 || takeFloodModerationToken(cursor, sender, sizeof(sender)) != 1) {
    strcpy(reply, "Err - use: set flood.moderation[.n] <channel> <sender> <action>");
    return;
  }
  if (!floodModerationSenderNameValid(sender)) {
    strcpy(reply, "Err - sender must be 1-31 chars; quote names with spaces");
    return;
  }

  uint8_t path_hash_size = 0;
  uint8_t path_hops = 0;
  uint8_t path[FLOOD_GROUP_MODERATION_PATH_BYTES_MAX];
  memset(path, 0, sizeof(path));
  uint8_t max_hops = FLOOD_GROUP_MODERATION_HOPS_ALL;
  uint16_t rate_per_minute = FLOOD_GROUP_MODERATION_RATE_UNLIMITED;
  bool action_set = false;
  bool rate_set = false;
  char option[48];
  while ((token_result = takeFloodModerationToken(cursor, option, sizeof(option))) == 1) {
    if (strcmp(option, "drop") == 0 || strcmp(option, "d") == 0) {
      if (rate_set) {
        strcpy(reply, "Err - use only one rate/drop option");
        return;
      }
      rate_per_minute = 0;
      rate_set = true;
      action_set = true;
    } else if (strncmp(option, "rate=", 5) == 0 || strncmp(option, "q=", 2) == 0) {
      if (rate_set) {
        strcpy(reply, "Err - use only one rate/drop option");
        return;
      }
      char rate_text[24];
      const bool compact_rate = option[0] == 'q';
      const char* value = option + (compact_rate ? 2 : 5);
      if (strlen(value) >= sizeof(rate_text)) {
        strcpy(reply, "Err - rate value too long");
        return;
      }
      StrHelper::strncpy(rate_text, value, sizeof(rate_text));
      char* slash = strchr(rate_text, '/');
      if ((!slash && !compact_rate)
          || (slash && !(strcmp(slash, "/min") == 0 || strcmp(slash, "/m") == 0))) {
        strcpy(reply, "Err - rate format is X/min");
        return;
      }
      if (slash) *slash = 0;
      uint32_t parsed;
      if (!parseFloodModerationUnsigned(rate_text, FLOOD_GROUP_MODERATION_RATE_UNLIMITED - 1, parsed)) {
        strcpy(reply, "Err - rate must be 0-65534/min");
        return;
      }
      rate_per_minute = (uint16_t)parsed;
      rate_set = true;
      action_set = true;
    } else if (strncmp(option, "hops=", 5) == 0 || strncmp(option, "h=", 2) == 0) {
      const char* value = option + (option[1] == '=' ? 2 : 5);
      if (strcmp(value, "all") == 0) {
        max_hops = FLOOD_GROUP_MODERATION_HOPS_ALL;
      } else {
        uint32_t parsed;
        if (!parseFloodModerationUnsigned(value, FLOOD_PACKET_FILTER_MAX_HOPS, parsed)) {
          strcpy(reply, "Err - hops must be all or 0-63");
          return;
        }
        max_hops = (uint8_t)parsed;
        action_set = true;
      }
    } else if (strncmp(option, "path=", 5) == 0 || strncmp(option, "p=", 2) == 0) {
      if (!parseFloodModerationPath(option + (option[1] == '=' ? 2 : 5),
                                     path_hash_size, path_hops, path)) {
        strcpy(reply, "Err - path is * or 1-3 comma-separated 1/2/3-byte hashes");
        return;
      }
    } else {
      strcpy(reply, "Err - options: drop rate=X/min hops=N|all path=H1[,H2,H3]");
      return;
    }
  }
  if (token_result < 0) {
    strcpy(reply, "Err - malformed or overlong moderation option");
    return;
  }
  if (!action_set) {
    strcpy(reply, "Err - set drop, rate=X/min, or hops=N");
    return;
  }
  if (strcmp(sender, "*") == 0 && rate_per_minute != FLOOD_GROUP_MODERATION_RATE_UNLIMITED) {
    strcpy(reply, "Err - rate limiting requires an exact sender name");
    return;
  }

  uint8_t secret[PUB_KEY_SIZE];
  uint8_t key_len = 0;
  uint8_t hash_prefix[FLOOD_CHANNEL_KEY_PREFIX_LEN];
  char channel_name[FLOOD_GROUP_MODERATION_NAME_LEN];
  if (!parseFloodModerationChannel(channel_text, secret, key_len, hash_prefix,
                                   channel_name, sizeof(channel_name))) {
    strcpy(reply, "Err - channel must be public, #channel, or 128/256-bit hex key");
    return;
  }

  int slot = requested_slot;
  if (slot < 0) {
    for (int i = 0; i < FLOOD_GROUP_MODERATION_SLOTS; i++) {
      const auto& entry = flood_group_moderation[i];
      if (entry.active && entry.key_len == key_len && memcmp(entry.secret, secret, key_len) == 0
          && floodFilterAsciiEqual(entry.sender, sender)
          && entry.path_hash_size == path_hash_size && entry.path_hops == path_hops
          && memcmp(entry.path, path, sizeof(path)) == 0) {
        slot = i;
        break;
      }
    }
  }
  if (slot < 0) {
    for (int i = 0; i < FLOOD_GROUP_MODERATION_SLOTS; i++) {
      if (!flood_group_moderation[i].active) {
        slot = i;
        break;
      }
    }
  }
  if (slot < 0) {
    strcpy(reply, "Err - moderation table full");
    return;
  }

  FloodGroupModerationEntry previous = flood_group_moderation[slot];
  auto& entry = flood_group_moderation[slot];
  memset(&entry, 0, sizeof(entry));
  entry.active = true;
  entry.key_len = key_len;
  memcpy(entry.hash_prefix, hash_prefix, sizeof(entry.hash_prefix));
  memcpy(entry.secret, secret, sizeof(entry.secret));
  StrHelper::strncpy(entry.channel_name, channel_name, sizeof(entry.channel_name));
  StrHelper::strncpy(entry.sender, sender, sizeof(entry.sender));
  entry.path_hash_size = path_hash_size;
  entry.path_hops = path_hops;
  memcpy(entry.path, path, sizeof(entry.path));
  entry.max_hops = max_hops;
  entry.rate_per_minute = rate_per_minute;
  if (!saveFloodGroupModeration()) {
    entry = previous;
    strcpy(reply, "Err - moderation save unconfirmed; reboot may differ");
    return;
  }
  char detail[160];
  formatFloodGroupModerationDetail(slot, detail, sizeof(detail));
  snprintf(reply, 160, "OK - %.154s", detail[0] == '>' ? skipFloodFilterSpaces(detail + 1) : detail);
}

void MyMesh::deleteFloodGroupModeration(const char* args, char* reply) {
  const char* selector = skipFloodFilterSpaces(args);
  if (*selector == '.') selector = skipFloodFilterSpaces(selector + 1);
  if (floodFilterAsciiEqual(selector, "all")) {
    FloodGroupModerationEntry previous[FLOOD_GROUP_MODERATION_SLOTS];
    memcpy(previous, flood_group_moderation, sizeof(previous));
    memset(flood_group_moderation, 0, sizeof(flood_group_moderation));
    if (!saveFloodGroupModeration()) {
      memcpy(flood_group_moderation, previous, sizeof(flood_group_moderation));
      strcpy(reply, "Err - moderation save unconfirmed; reboot may differ");
    } else {
      strcpy(reply, "OK - all moderation rules removed");
    }
    return;
  }
  uint8_t slot;
  if (!parseFloodFilterUnsigned(selector, FLOOD_GROUP_MODERATION_SLOTS, slot) || slot == 0) {
    snprintf(reply, 160, "Err - use: del flood.moderation.<1-%d>|all", FLOOD_GROUP_MODERATION_SLOTS);
    return;
  }
  int index = slot - 1;
  if (!flood_group_moderation[index].active) {
    strcpy(reply, "Err - empty moderation slot");
    return;
  }
  FloodGroupModerationEntry previous = flood_group_moderation[index];
  memset(&flood_group_moderation[index], 0, sizeof(flood_group_moderation[index]));
  if (!saveFloodGroupModeration()) {
    flood_group_moderation[index] = previous;
    strcpy(reply, "Err - moderation save unconfirmed; reboot may differ");
  } else {
    strcpy(reply, "OK");
  }
}

#endif

#if !defined(PORTABLE_MQTT_OBSERVER) && MESH_ENABLE_CLOCK_SYNC

void MyMesh::loadClockSyncPrefs() {
  clock_sync_mesh_enabled = CLOCK_SYNC_MESH_DEFAULT_ENABLED != 0;
  clock_sync_mesh_edge_enabled = CLOCK_SYNC_MESH_EDGE_DEFAULT_ENABLED != 0;
  clock_sync_internet_enabled = false;
  clock_sync_drift_seconds = mesh::CLOCK_SYNC_DRIFT_DEFAULT_SECONDS;
  clock_sync_required_samples = CLOCK_SYNC_REQUIRED_SAMPLES_DEFAULT;

  if (_fs != NULL && _fs->exists(CLOCK_SYNC_PREFS_FILE)) {
    File file = openFloodSettingsRead(_fs, CLOCK_SYNC_PREFS_FILE);
    if (file) {
      uint8_t magic[4];
      uint8_t mesh_enabled = 0;
      uint8_t mesh_edge_enabled = CLOCK_SYNC_MESH_EDGE_DEFAULT_ENABLED != 0 ? 1 : 0;
      uint8_t internet_enabled = 0;
      uint8_t required_samples = CLOCK_SYNC_REQUIRED_SAMPLES_DEFAULT;
      uint32_t drift_seconds = 0;
      bool valid = file.read(magic, sizeof(magic)) == sizeof(magic);
      bool version3 = valid && memcmp(magic, "CTS3", sizeof(magic)) == 0;
      bool version4 = valid && memcmp(magic, "CTS4", sizeof(magic)) == 0;
      valid = valid && (version3 || version4)
          && file.read(&mesh_enabled, sizeof(mesh_enabled)) == sizeof(mesh_enabled)
          && file.read(&internet_enabled, sizeof(internet_enabled)) == sizeof(internet_enabled)
          && file.read((uint8_t*)&drift_seconds, sizeof(drift_seconds)) == sizeof(drift_seconds)
          && file.read(&required_samples, sizeof(required_samples)) == sizeof(required_samples);
      if (valid && version4) {
        valid = file.read(&mesh_edge_enabled, sizeof(mesh_edge_enabled)) == sizeof(mesh_edge_enabled);
      }
      valid = valid && mesh_enabled <= 1 && mesh_edge_enabled <= 1 && internet_enabled <= 1
          && drift_seconds >= CLOCK_SYNC_DRIFT_MIN_SECONDS
          && drift_seconds <= CLOCK_SYNC_DRIFT_MAX_SECONDS
          && required_samples >= CLOCK_SYNC_REQUIRED_SAMPLES_MIN
          && required_samples <= CLOCK_SYNC_REQUIRED_SAMPLES_MAX;
      file.close();
      if (valid) {
        clock_sync_mesh_enabled = mesh_enabled != 0;
        clock_sync_mesh_edge_enabled = mesh_edge_enabled != 0;
        clock_sync_internet_enabled = internet_enabled != 0;
        clock_sync_drift_seconds = drift_seconds;
        clock_sync_required_samples = required_samples;
      }
    }
  }
  resetClockSyncAttempt();
}

bool MyMesh::saveClockSyncPrefs() {
  if (_fs == NULL) return false;
  File file = openFloodSettingsWrite(_fs, CLOCK_SYNC_PREFS_FILE);
  if (!file) return false;
  const uint8_t magic[4] = {'C', 'T', 'S', '4'};
  const uint8_t mesh_enabled = clock_sync_mesh_enabled ? 1 : 0;
  const uint8_t mesh_edge_enabled = clock_sync_mesh_edge_enabled ? 1 : 0;
  const uint8_t internet_enabled = clock_sync_internet_enabled ? 1 : 0;
  bool success = file.write(magic, sizeof(magic)) == sizeof(magic)
      && file.write(&mesh_enabled, sizeof(mesh_enabled)) == sizeof(mesh_enabled)
      && file.write(&internet_enabled, sizeof(internet_enabled)) == sizeof(internet_enabled)
      && file.write((const uint8_t*)&clock_sync_drift_seconds,
                    sizeof(clock_sync_drift_seconds)) == sizeof(clock_sync_drift_seconds)
      && file.write(&clock_sync_required_samples,
                    sizeof(clock_sync_required_samples)) == sizeof(clock_sync_required_samples)
      && file.write(&mesh_edge_enabled, sizeof(mesh_edge_enabled)) == sizeof(mesh_edge_enabled);
  file.close();
  return success;
}

void MyMesh::resetClockSyncAttempt() {
  clock_sync_complete = false;
  clock_sync_internet_pending = false;
  clock_sync_force_mesh_pending = false;
  clock_sync_last_result = CLOCK_SYNC_RESULT_WAITING;
  clock_sync_last_source = CLOCK_SYNC_SOURCE_NONE;
  clock_sync_last_sample_count = 0;
  clock_sync_last_fresh_count = 0;
  clock_sync_last_required_count = clock_sync_required_samples;
  clock_sync_last_estimate = 0;
  clock_sync_last_abs_drift = 0;
  clock_sync_internet_requested_millis = 0;
  clock_sync_next_attempt_uptime = uptime_millis < CLOCK_SYNC_STARTUP_DELAY_MILLIS
      ? CLOCK_SYNC_STARTUP_DELAY_MILLIS : uptime_millis;
}

static const char* clockSyncMeshSuppressionName(uint8_t source) {
  switch (source) {
    case CLOCK_SYNC_MESH_SUPPRESS_CLI: return "cli";
    case CLOCK_SYNC_MESH_SUPPRESS_GPS: return "gps";
    case CLOCK_SYNC_MESH_SUPPRESS_INTERNET: return "internet";
    default: return "none";
  }
}

void MyMesh::suppressMeshClockSyncForBoot(uint8_t source) {
  if (source == CLOCK_SYNC_MESH_SUPPRESS_NONE
      || clock_sync_mesh_suppressed_by != CLOCK_SYNC_MESH_SUPPRESS_NONE) return;

  clock_sync_mesh_suppressed_by = source;
  clock_sync_force_mesh_pending = false;
  memset(clock_sync_samples, 0, sizeof(clock_sync_samples));
  MESH_DEBUG_PRINTLN("Clock sync: LoRa estimate suppressed by %s until reboot",
                     clockSyncMeshSuppressionName(source));
}

void MyMesh::onManualClockSet() {
#if MESH_ENABLE_FHSS
  hop_clock = _wireless_usb_command ? HopClock::USB : HopClock::None;
#endif
  replay_clock_set = true;
  replay_reset_nonce.clear();
  suppressMeshClockSyncForBoot(CLOCK_SYNC_MESH_SUPPRESS_CLI);
}

void MyMesh::checkGpsClockSyncOverride() {
  LocationProvider* location = sensors.getLocationProvider();
  if (location != NULL && location->consumeTimeSyncApplied()) {
#if MESH_ENABLE_FHSS
    hop_clock = HopClock::GPS;
#endif
    suppressMeshClockSyncForBoot(CLOCK_SYNC_MESH_SUPPRESS_GPS);
  }
}

uint64_t MyMesh::nextClockSyncAttemptUptime() const {
  return mesh::clockSyncEffectiveDeadline(clock_sync_next_attempt_uptime,
      clock_sync_complete && clock_sync_last_source == CLOCK_SYNC_SOURCE_MESH
          && clock_sync_mesh_enabled
          && clock_sync_mesh_suppressed_by == CLOCK_SYNC_MESH_SUPPRESS_NONE,
      _cli.emergencyActive());
}

bool MyMesh::isClockSyncCollectionActive() const {
  if (!clock_sync_mesh_enabled
      || clock_sync_mesh_suppressed_by != CLOCK_SYNC_MESH_SUPPRESS_NONE) return false;
  if (!clock_sync_complete) return true;
  const uint64_t next_attempt = nextClockSyncAttemptUptime();
  if (next_attempt == 0) return false;
  if (uptime_millis >= next_attempt) return true;

  // Keep only the evidence that could still be fresh at the next scheduled
  // evaluation. This opens a two-hour rolling collection window before each
  // re-sync without decrypting Public traffic throughout the waiting period.
  return next_attempt - uptime_millis
      <= (uint64_t)CLOCK_SYNC_SAMPLE_MAX_AGE_MILLIS;
}

static void deriveClockSyncPathId(const mesh::Packet* packet,
                                  uint8_t path_id[CLOCK_SYNC_PATH_ID_SIZE]) {
  uint8_t material[2 + MAX_PATH_SIZE];
  uint8_t count = packet->getPathHashCount();
  uint8_t path_bytes = packet->getPathByteLen();
  // All zero-hop receptions represent the same empty route, regardless of the
  // otherwise-unused hash-size bits in path_len.
  material[0] = count == 0 ? 0 : packet->getPathHashSize();
  material[1] = count;
  if (path_bytes > 0) memcpy(&material[2], packet->path, path_bytes);
  mesh::Utils::sha256(path_id, CLOCK_SYNC_PATH_ID_SIZE, material, 2 + path_bytes);
}

uint32_t MyMesh::estimateClockTransitMillis(const mesh::Packet* packet) const {
  if (packet == NULL || _radio == NULL) return 0;

  uint8_t hops = packet->getPathHashCount();
  uint8_t hash_size = packet->getPathHashSize();
  int base_length = packet->getRawLength() - packet->getPathByteLen();
  if (base_length < 2) return 0;

  // The origin sends the packet without a path entry. Each relay then appends
  // one entry, waits for its flood jitter, and transmits the longer packet.
  uint64_t total = _radio->getProfileAirtime(packet->radio_profile,
      base_length, packet->tx_cr);
  const uint64_t maximum = (uint64_t)CLOCK_SYNC_CONSENSUS_WINDOW_SECONDS * 1000ULL;
  for (uint8_t relay = 1; relay <= hops; relay++) {
    uint32_t airtime = _radio->getProfileAirtime(packet->radio_profile,
        base_length + relay * hash_size, packet->tx_cr);
    if (_prefs.tx_delay_factor > 0.0f) {
      // Flood forwarding selects uniformly from 0..5*t, where
      // t=airtime*tx_delay_factor. Use its midpoint as the best expectation.
      float expected_delay = (float)airtime * _prefs.tx_delay_factor * 2.5f;
      if (expected_delay > 0.0f) total += (uint32_t)(expected_delay + 0.5f);
    }
    total += airtime;
    if (total >= maximum) return (uint32_t)maximum;
  }
  return (uint32_t)total;
}

void MyMesh::recordClockSyncSample(uint8_t source_kind, const uint8_t source_id[4], uint32_t epoch,
                                   const mesh::Packet* packet) {
  if (!isClockSyncCollectionActive() || source_id == NULL
      || packet == NULL || !packet->isRouteFlood() || !clockSyncEpochIsValid(epoch)) return;

  uint32_t transit_millis = estimateClockTransitMillis(packet);
  uint32_t transit_seconds = (transit_millis + 500UL) / 1000UL;
  uint32_t maximum = clockSyncMaximumValidEpoch();
  if (epoch > maximum - transit_seconds) return;
  epoch += transit_seconds;

  uint8_t path_id[CLOCK_SYNC_PATH_ID_SIZE];
  deriveClockSyncPathId(packet, path_id);
  uint32_t now = _ms->getMillis();
  uint32_t received_millis = _radio == NULL ? 0 : _radio->getLastRecvMillis();
  // RadioLib records this immediately after reading the packet. Starting age
  // there also accounts for signature/decryption/filter processing before this
  // function runs. Fall back for radio backends that do not expose RX time.
  if (received_millis == 0 || now - received_millis > 60000UL) received_millis = now;

  int source_slot = -1;
  for (int i = 0; i < CLOCK_SYNC_SAMPLE_SLOTS; i++) {
    const ClockSyncSample& sample = clock_sync_samples[i];
    if (sample.active && sample.source_kind == source_kind
        && memcmp(sample.source_id, source_id, sizeof(sample.source_id)) == 0) {
      source_slot = i;
      break;
    }
  }

  if (source_slot >= 0) {
    const ClockSyncSample& prior = clock_sync_samples[source_slot];
    // An identical reception must not make old evidence look fresh.
    if (prior.epoch == epoch
        && memcmp(prior.path_id, path_id, sizeof(prior.path_id)) == 0) return;
  }

  if (mesh::clockSyncRequiresUniquePath(clock_sync_mesh_edge_enabled)) {
    // In normal mode every fresh vote must arrive through a distinct full
    // received path. This also means only one zero-hop vote can be present.
    for (int i = 0; i < CLOCK_SYNC_SAMPLE_SLOTS; i++) {
      const ClockSyncSample& sample = clock_sync_samples[i];
      if (i == source_slot || !sample.active
          || now - sample.received_millis > CLOCK_SYNC_SAMPLE_MAX_AGE_MILLIS) continue;
      if (memcmp(sample.path_id, path_id, sizeof(sample.path_id)) == 0) return;
    }
  }

  int slot = source_slot;
  int reusable = -1;
  int oldest = 0;
  uint32_t oldest_age = 0;
  for (int i = 0; slot < 0 && i < CLOCK_SYNC_SAMPLE_SLOTS; i++) {
    const ClockSyncSample& sample = clock_sync_samples[i];
    uint32_t age = sample.active ? now - sample.received_millis : 0;
    if ((!sample.active || age > CLOCK_SYNC_SAMPLE_MAX_AGE_MILLIS) && reusable < 0) reusable = i;
    if (sample.active && age >= oldest_age) {
      oldest_age = age;
      oldest = i;
    }
  }
  if (slot < 0) slot = reusable >= 0 ? reusable : oldest;

  ClockSyncSample& sample = clock_sync_samples[slot];
  sample.active = true;
  sample.source_kind = source_kind;
  memcpy(sample.source_id, source_id, sizeof(sample.source_id));
  memcpy(sample.path_id, path_id, sizeof(sample.path_id));
  sample.epoch = epoch;
  sample.received_millis = received_millis;

  // Do not leave a complete quorum waiting behind the startup or retry timer.
  // Evaluate on the next normal loop once enough fresh evidence exists. This
  // also refreshes a prior no-consensus result whenever a source changes.
  if (!clock_sync_complete) {
    uint32_t estimate = 0;
    uint8_t fresh = 0;
    uint8_t agreeing = 0;
    uint8_t required = clock_sync_required_samples;
    estimateMeshClock(estimate, fresh, agreeing, required);
    if (fresh >= clock_sync_required_samples) {
      clock_sync_last_fresh_count = fresh;
      clock_sync_last_sample_count = agreeing;
      clock_sync_last_required_count = required;
      clock_sync_next_attempt_uptime = uptime_millis;
    }
  }
}

void MyMesh::recordAcceptedFloodClockSample(const mesh::Packet* packet) {
  if (!isClockSyncCollectionActive() || packet == NULL) return;

  if (packet->getPayloadType() == PAYLOAD_TYPE_GRP_TXT) {
    recordPublicChannelClockSample(packet);
  } else if (packet->getPayloadType() == PAYLOAD_TYPE_ADVERT) {
    // Mesh::onRecvPacket reaches allowPacketForward() for adverts only after
    // verifying the Ed25519 signature over this identity and timestamp.
    const size_t minimum = PUB_KEY_SIZE + sizeof(uint32_t) + SIGNATURE_SIZE;
    if (packet->payload_len < minimum) return;
    uint8_t source_id[4];
    mesh::Utils::sha256(source_id, sizeof(source_id), packet->payload, PUB_KEY_SIZE);
    uint32_t timestamp = 0;
    memcpy(&timestamp, &packet->payload[PUB_KEY_SIZE], sizeof(timestamp));
    recordClockSyncSample(mesh::CLOCK_SYNC_SAMPLE_SOURCE_SIGNED_ADVERT,
                          source_id, timestamp, packet);
  }
}

void MyMesh::recordPublicChannelClockSample(const mesh::Packet* packet) {
  if (!isClockSyncCollectionActive()) return;
  uint32_t timestamp = 0;
  char sender[FLOOD_GROUP_MODERATION_NAME_LEN];
  if (!decodeFloodGroupPlainText(packet, FLOOD_PUBLIC_CHANNEL_SECRET, CIPHER_KEY_SIZE,
                                 timestamp, sender, sizeof(sender))) return;

  // Treat ASCII case variants of the same display name as one (unverified) source.
  for (char* p = sender; *p; p++) {
    if (*p >= 'A' && *p <= 'Z') *p = (char)(*p - 'A' + 'a');
  }
  uint8_t source_id[4];
  mesh::Utils::sha256(source_id, sizeof(source_id), (const uint8_t*)sender, strlen(sender));
  recordClockSyncSample(mesh::CLOCK_SYNC_SAMPLE_SOURCE_PUBLIC_CHANNEL,
                        source_id, timestamp, packet);
}

bool MyMesh::estimateMeshClock(uint32_t& estimate, uint8_t& fresh_count,
                               uint8_t& agreeing_count, uint8_t& required_count) const {
  uint32_t values[CLOCK_SYNC_SAMPLE_SLOTS];
  uint8_t count = 0;
  uint32_t now = _ms->getMillis();
  uint32_t maximum = clockSyncMaximumValidEpoch();
  for (int i = 0; i < CLOCK_SYNC_SAMPLE_SLOTS; i++) {
    const ClockSyncSample& sample = clock_sync_samples[i];
    if (!sample.active) continue;
    uint32_t age_millis = now - sample.received_millis;
    if (age_millis > CLOCK_SYNC_SAMPLE_MAX_AGE_MILLIS) continue;
    uint32_t age_seconds = age_millis / 1000UL;
    if (sample.epoch > maximum - age_seconds) continue;
    values[count++] = sample.epoch + age_seconds;
  }
  mesh::ClockSyncConsensusResult result = mesh::evaluateClockSyncConsensus(
      values, count, clock_sync_required_samples, CLOCK_SYNC_CONSENSUS_WINDOW_SECONDS);
  fresh_count = result.fresh_count;
  agreeing_count = result.agreeing_count;
  required_count = result.required_count;
  estimate = result.estimate;
  return result.consensus;
}

bool MyMesh::applyClockEstimate(uint32_t estimate, uint8_t source, uint8_t sample_count) {
  if (!clockSyncEpochIsValid(estimate)) return false;
#ifdef WITH_MQTT_BRIDGE
  // Close the normal cross-core race where NTP can finish after checkClockSync()
  // selected mesh fallback but before that estimate reaches the RTC.
  if (source == CLOCK_SYNC_SOURCE_MESH && mqtt_bridge != NULL
      && mqtt_bridge->hasFreshNtpThisBoot()) {
    suppressMeshClockSyncForBoot(CLOCK_SYNC_MESH_SUPPRESS_INTERNET);
    return true;
  }
#endif
  uint32_t old_now = getRTCClock()->getCurrentTime();
  int64_t delta = (int64_t)estimate - (int64_t)old_now;
  uint64_t magnitude = delta < 0 ? (uint64_t)(-delta) : (uint64_t)delta;

  clock_sync_last_source = source;
  clock_sync_last_sample_count = sample_count;
  clock_sync_last_estimate = estimate;
  clock_sync_last_abs_drift = magnitude > UINT32_MAX ? UINT32_MAX : (uint32_t)magnitude;
  clock_sync_complete = true;
  clock_sync_next_attempt_uptime = uptime_millis + mesh::CLOCK_SYNC_NORMAL_RESYNC_MILLIS;

  if (magnitude <= clock_sync_drift_seconds) {
    clock_sync_last_result = CLOCK_SYNC_RESULT_WITHIN_DRIFT;
    MESH_DEBUG_PRINTLN("Clock sync: within drift (%lu seconds, source=%u)",
                       (unsigned long)clock_sync_last_abs_drift, (unsigned int)source);
    return true;
  }

  adjustClock(old_now, estimate);
  clock_sync_last_result = delta > 0
      ? CLOCK_SYNC_RESULT_CORRECTED_FORWARD : CLOCK_SYNC_RESULT_CORRECTED_BACKWARD;

  MESH_DEBUG_PRINTLN("Clock sync: corrected %s by %lu seconds (source=%u samples=%u)",
                     delta > 0 ? "forward" : "backward",
                     (unsigned long)clock_sync_last_abs_drift,
                     (unsigned int)source, (unsigned int)sample_count);
  return true;
}

void MyMesh::checkClockSync() {
#ifdef WITH_MQTT_BRIDGE
  // MQTT/WiFi builds already set the RTC as soon as an NTP server answers.
  // Once that authoritative source succeeds, LoRa remains only a next-boot
  // fallback and must not replace internet time later in this boot.
  if (mqtt_bridge != NULL && mqtt_bridge->hasFreshNtpThisBoot()) {
    suppressMeshClockSyncForBoot(CLOCK_SYNC_MESH_SUPPRESS_INTERNET);
  }
#endif

  bool mesh_available = clock_sync_mesh_enabled
      && clock_sync_mesh_suppressed_by == CLOCK_SYNC_MESH_SUPPRESS_NONE;
  bool force_mesh = clock_sync_force_mesh_pending && mesh_available;
  if ((!mesh_available && !clock_sync_internet_enabled)
      || (!force_mesh && uptime_millis < nextClockSyncAttemptUptime())) return;

  // A manual mesh request bypasses both the normal deadline and the optional
  // internet-first probe once. It never bypasses the source safety latch.
  if (force_mesh) clock_sync_force_mesh_pending = false;

  // A successful estimate closes the current attempt until the normal or
  // emergency deadline. Reopen the attempt when it arrives; failures
  // below retain the existing 30-minute retry cadence until the next success.
  if (clock_sync_complete) {
    clock_sync_complete = false;
    // Internet estimates can finish on a later loop. Keep an early emergency
    // attempt eligible after its successful-wait deadline stops being used.
    clock_sync_next_attempt_uptime = uptime_millis;
  }

  if (!force_mesh) {
#ifdef WITH_MQTT_BRIDGE
    if (clock_sync_internet_enabled && mqtt_bridge != NULL && mqtt_bridge->isRunning()) {
      if (clock_sync_internet_pending) {
        uint32_t estimate = 0;
        bool finished = false;
        bool success = mqtt_bridge->takeNtpTimeEstimate(estimate, finished);
        if (!finished && _ms->getMillis() - clock_sync_internet_requested_millis < 30000UL) return;
        clock_sync_internet_pending = false;
        if (success && applyClockEstimate(estimate, CLOCK_SYNC_SOURCE_INTERNET, 1)) return;
        clock_sync_last_result = CLOCK_SYNC_RESULT_INTERNET_UNAVAILABLE;
      } else if (mqtt_bridge->requestNtpTimeEstimate()) {
        clock_sync_internet_pending = true;
        clock_sync_internet_requested_millis = _ms->getMillis();
        clock_sync_last_result = CLOCK_SYNC_RESULT_INTERNET_PENDING;
        return;
      } else {
        clock_sync_last_result = CLOCK_SYNC_RESULT_INTERNET_UNAVAILABLE;
      }
    } else if (clock_sync_internet_enabled) {
      clock_sync_internet_pending = false;
      clock_sync_last_result = CLOCK_SYNC_RESULT_INTERNET_UNAVAILABLE;
    }
#else
    if (clock_sync_internet_enabled) {
      clock_sync_internet_pending = false;
      clock_sync_last_result = CLOCK_SYNC_RESULT_INTERNET_UNAVAILABLE;
    }
#endif
  }

  if (mesh_available) {
    uint32_t estimate = 0;
    uint8_t fresh = 0;
    uint8_t agreeing = 0;
    uint8_t required = clock_sync_required_samples;
    bool consensus = estimateMeshClock(estimate, fresh, agreeing, required);
    clock_sync_last_fresh_count = fresh;
    clock_sync_last_sample_count = agreeing;
    clock_sync_last_required_count = required;
    if (consensus && applyClockEstimate(estimate, CLOCK_SYNC_SOURCE_MESH, agreeing)) return;
    clock_sync_last_result = fresh < clock_sync_required_samples
        ? CLOCK_SYNC_RESULT_COLLECTING : CLOCK_SYNC_RESULT_NO_CONSENSUS;
  }
  clock_sync_next_attempt_uptime = uptime_millis + CLOCK_SYNC_RETRY_INTERVAL_MILLIS;
}

static const char* clockSyncSampleKindName(uint8_t source_kind) {
  if (source_kind == mesh::CLOCK_SYNC_SAMPLE_SOURCE_SIGNED_ADVERT) return "advert";
  if (source_kind == mesh::CLOCK_SYNC_SAMPLE_SOURCE_PUBLIC_CHANNEL) return "public";
  return "unknown";
}

static char clockSyncSampleKindCode(uint8_t source_kind) {
  if (source_kind == mesh::CLOCK_SYNC_SAMPLE_SOURCE_SIGNED_ADVERT) return 'A';
  if (source_kind == mesh::CLOCK_SYNC_SAMPLE_SOURCE_PUBLIC_CHANNEL) return 'P';
  return '?';
}

void MyMesh::formatClockSyncSampleDetail(int index, char* reply, size_t reply_len) const {
  if (index < 0 || index >= CLOCK_SYNC_SAMPLE_SLOTS) {
    snprintf(reply, reply_len, "Err - clock sample slot must be 1-%d", CLOCK_SYNC_SAMPLE_SLOTS);
    return;
  }
  const ClockSyncSample& sample = clock_sync_samples[index];
  if (!sample.active) {
    snprintf(reply, reply_len, "> %d empty", index + 1);
    return;
  }

  uint32_t age_seconds = (_ms->getMillis() - sample.received_millis) / 1000UL;
  bool fresh = age_seconds <= CLOCK_SYNC_SAMPLE_MAX_AGE_MILLIS / 1000UL;
  uint32_t current_epoch = sample.epoch;
  if (age_seconds <= UINT32_MAX - current_epoch) current_epoch += age_seconds;
  uint32_t local_epoch = getRTCClock()->getCurrentTime();
  char delta_sign = current_epoch >= local_epoch ? '+' : '-';
  uint32_t delta = current_epoch >= local_epoch
      ? current_epoch - local_epoch : local_epoch - current_epoch;
  char source_id[sizeof(sample.source_id) * 2 + 1];
  char path_id[sizeof(sample.path_id) * 2 + 1];
  mesh::Utils::toHex(source_id, sample.source_id, sizeof(sample.source_id));
  mesh::Utils::toHex(path_id, sample.path_id, sizeof(sample.path_id));
  snprintf(reply, reply_len,
           "> %d %s id=%s path=%s age=%lus epoch=%lu delta=%c%lus fresh=%s",
           index + 1, clockSyncSampleKindName(sample.source_kind), source_id, path_id,
           (unsigned long)age_seconds, (unsigned long)current_epoch, delta_sign,
           (unsigned long)delta, fresh ? "yes" : "no");
}

void MyMesh::formatClockSyncTable(char* reply, size_t reply_len) const {
  uint32_t now = _ms->getMillis();
  uint8_t fresh = 0;
  uint8_t active = 0;
  for (int i = 0; i < CLOCK_SYNC_SAMPLE_SLOTS; i++) {
    if (!clock_sync_samples[i].active) continue;
    active++;
    if (now - clock_sync_samples[i].received_millis <= CLOCK_SYNC_SAMPLE_MAX_AGE_MILLIS) fresh++;
  }

  const char* mode = clock_sync_mesh_edge_enabled ? "edge" : "paths";
  size_t used = (size_t)snprintf(reply, reply_len, "> %s collect=%s fresh=%u/%u",
                                 mode, isClockSyncCollectionActive() ? "active" : "inactive",
                                 (unsigned int)fresh,
                                 (unsigned int)clock_sync_required_samples);
  if (active == 0 || used >= reply_len) {
    if (active == 0 && used + 5 < reply_len) StrHelper::strncpy(&reply[used], " none", reply_len - used);
    return;
  }

  for (int i = 0; i < CLOCK_SYNC_SAMPLE_SLOTS && used + 1 < reply_len; i++) {
    const ClockSyncSample& sample = clock_sync_samples[i];
    if (!sample.active) continue;
    uint32_t age_seconds = (now - sample.received_millis) / 1000UL;
    unsigned long age_value = age_seconds < 120UL
        ? (unsigned long)age_seconds : (unsigned long)(age_seconds / 60UL);
    char age_unit = age_seconds < 120UL ? 's' : 'm';
    bool sample_fresh = age_seconds <= CLOCK_SYNC_SAMPLE_MAX_AGE_MILLIS / 1000UL;
    char item[24];
    snprintf(item, sizeof(item), " %d:%c:%02X%02X:%lu%c%s", i + 1,
             clockSyncSampleKindCode(sample.source_kind), sample.source_id[0],
             sample.source_id[1], age_value, age_unit, sample_fresh ? "" : "!");
    size_t item_len = strlen(item);
    if (used + item_len >= reply_len - 4) {
      StrHelper::strncpy(&reply[used], " ...", reply_len - used);
      return;
    }
    memcpy(&reply[used], item, item_len + 1);
    used += item_len;
  }
}

void MyMesh::formatClockSyncStatus(const char* args, char* reply, size_t reply_len) const {
  if (reply == NULL || reply_len == 0) return;
  const char* selector = skipLocalSpaces(args);
  if (selector != NULL && *selector == '.') selector = skipLocalSpaces(selector + 1);
  if (selector != NULL && *selector != 0) {
    if (strcmp(selector, "table") == 0) {
      formatClockSyncTable(reply, reply_len);
      return;
    }
    int slot = 0;
    if (parsePositiveSelector(selector, slot) && slot <= CLOCK_SYNC_SAMPLE_SLOTS) {
      formatClockSyncSampleDetail(slot - 1, reply, reply_len);
      return;
    }
    snprintf(reply, reply_len, "Err - use get clock.sync.status[.table|.1-.%d]",
             CLOCK_SYNC_SAMPLE_SLOTS);
    return;
  }

  uint8_t active = 0;
  for (int i = 0; i < CLOCK_SYNC_SAMPLE_SLOTS; i++) {
    if (!clock_sync_samples[i].active) continue;
    active++;
  }
  uint32_t live_estimate = 0;
  uint8_t fresh = 0;
  uint8_t live_agreeing = 0;
  uint8_t live_required = clock_sync_required_samples;
  bool live_consensus = estimateMeshClock(live_estimate, fresh, live_agreeing, live_required);
  bool mesh_available = clock_sync_mesh_enabled
      && clock_sync_mesh_suppressed_by == CLOCK_SYNC_MESH_SUPPRESS_NONE;
  const char* mesh_state = !clock_sync_mesh_enabled ? "off"
      : (mesh_available ? "on"
          : (clock_sync_mesh_suppressed_by == CLOCK_SYNC_MESH_SUPPRESS_CLI
              ? "suppressed-cli"
              : (clock_sync_mesh_suppressed_by == CLOCK_SYNC_MESH_SUPPRESS_GPS
                  ? "suppressed-gps" : "suppressed-internet")));
  const char* mesh_mode = clock_sync_mesh_edge_enabled ? "edge" : "paths";
  const char* evidence_name = clock_sync_mesh_edge_enabled ? "sources" : "paths";
  bool collection_active = isClockSyncCollectionActive();
  const uint64_t next_attempt = nextClockSyncAttemptUptime();
  uint64_t remaining_ms = next_attempt > uptime_millis
      ? next_attempt - uptime_millis : 0;
  unsigned long next_seconds = (unsigned long)((remaining_ms + 999ULL) / 1000ULL);
  if (!mesh_available && !clock_sync_internet_enabled) {
    const char* reason = clock_sync_mesh_enabled ? mesh_state : "mesh-off";
    snprintf(reply, reply_len,
             "> not-set reason=%s collect=inactive mode=%s %s=%u/%u table=%u",
             reason, mesh_mode, evidence_name, (unsigned int)fresh,
             (unsigned int)clock_sync_required_samples, (unsigned int)active);
    return;
  }

  const char* result = "waiting";
  switch (clock_sync_last_result) {
    case CLOCK_SYNC_RESULT_COLLECTING: result = "collecting"; break;
    case CLOCK_SYNC_RESULT_INTERNET_PENDING: result = "internet-pending"; break;
    case CLOCK_SYNC_RESULT_NO_CONSENSUS: result = "no-consensus"; break;
    case CLOCK_SYNC_RESULT_INTERNET_UNAVAILABLE: result = "internet-unavailable"; break;
    case CLOCK_SYNC_RESULT_WITHIN_DRIFT: result = "within-drift"; break;
    case CLOCK_SYNC_RESULT_CORRECTED_FORWARD: result = "corrected-forward"; break;
    case CLOCK_SYNC_RESULT_CORRECTED_BACKWARD: result = "corrected-backward"; break;
    default: break;
  }
  const char* source = clock_sync_last_source == CLOCK_SYNC_SOURCE_INTERNET ? "internet"
      : (clock_sync_last_source == CLOCK_SYNC_SOURCE_MESH ? "mesh" : "none");
  if (clock_sync_complete) {
    bool clock_was_set = clock_sync_last_result == CLOCK_SYNC_RESULT_CORRECTED_FORWARD
        || clock_sync_last_result == CLOCK_SYNC_RESULT_CORRECTED_BACKWARD;
    snprintf(reply, reply_len,
             "> %s reason=%s difference=%lus threshold=%lus via=%s collect=%s mode=%s table=%u next=%lus",
             clock_was_set ? "set" : "not-set", result,
             (unsigned long)clock_sync_last_abs_drift,
             (unsigned long)clock_sync_drift_seconds, source,
             collection_active ? "active" : "inactive", mesh_mode,
             (unsigned int)active, next_seconds);
  } else {
    if (clock_sync_last_result == CLOCK_SYNC_RESULT_NO_CONSENSUS
        || (fresh >= clock_sync_required_samples && !live_consensus)) {
      snprintf(reply, reply_len,
               "> not-set reason=no-consensus collect=%s mode=%s %s=%u agree=%u/%u table=%u next=%lus",
               collection_active ? "active" : "inactive", mesh_mode, evidence_name,
               (unsigned int)fresh,
               (unsigned int)live_agreeing,
               (unsigned int)live_required,
               (unsigned int)active, next_seconds);
    } else if (live_consensus) {
      snprintf(reply, reply_len,
               "> not-set reason=ready collect=%s mode=%s %s=%u agree=%u/%u table=%u next=%lus",
               collection_active ? "active" : "inactive", mesh_mode, evidence_name,
               (unsigned int)fresh, (unsigned int)live_agreeing,
               (unsigned int)live_required, (unsigned int)active, next_seconds);
    } else {
      const char* reason = result;
      if (clock_sync_last_result == CLOCK_SYNC_RESULT_WAITING) reason = "waiting-deadline";
      else if (clock_sync_last_result == CLOCK_SYNC_RESULT_COLLECTING) {
        reason = clock_sync_mesh_edge_enabled ? "need-more-sources" : "need-more-paths";
      }
      snprintf(reply, reply_len,
               "> not-set reason=%s collect=%s mesh=%s mode=%s %s=%u/%u table=%u next=%lus",
               reason, collection_active ? "active" : "inactive", mesh_state, mesh_mode,
               evidence_name, (unsigned int)fresh,
               (unsigned int)clock_sync_required_samples, (unsigned int)active, next_seconds);
    }
  }
}

#else

// Builds without mesh consensus retain manual clock setting and scheduled
// radio changes. MQTT observers use their bridge's NTP source.
static const char* clockSyncMeshSuppressionName(uint8_t source) {
  (void)source;
  return "unavailable";
}

void MyMesh::onManualClockSet() {
#if MESH_ENABLE_FHSS
  hop_clock = _wireless_usb_command ? HopClock::USB : HopClock::None;
#endif
  replay_clock_set = true;
  replay_reset_nonce.clear();
}

#endif

static uint32_t rebaseClockTimestamp(uint32_t timestamp, uint32_t old_now, uint32_t new_now) {
  if (timestamp == 0) return 0;
  uint32_t age = old_now >= timestamp ? old_now - timestamp : 0;
  return new_now > age ? new_now - age : 1;
}

void MyMesh::adjustClock(uint32_t old_now, uint32_t estimate) {
  getRTCClock()->setCurrentTime(estimate);
  getRTCClock()->resetUniqueTime(estimate);
#if MAX_NEIGHBOURS
  for (int i = 0; i < MAX_NEIGHBOURS; i++) {
    neighbours[i].heard_timestamp = rebaseClockTimestamp(neighbours[i].heard_timestamp,
                                                         old_now, estimate);
  }
#endif
  for (int i = 0; i < acl.getNumClients(); i++) {
    ClientInfo* client = acl.getClientByIdx(i);
    client->last_activity = rebaseClockTimestamp(client->last_activity, old_now, estimate);
  }
  discover_limiter.reset();
  anon_limiter.reset();
  refreshScheduledRadioState();
}

#if MESH_ENABLE_FLEET_CONTROL
bool MyMesh::setFleetClock(uint32_t epoch) {
  if (!clockSyncEpochIsValid(epoch)) return false;
  const uint32_t now = getRTCClock()->getCurrentTime();
  if (epoch != now) {
    adjustClock(now, epoch);
    onManualClockSet();
#if MESH_ENABLE_FHSS
    hop_clock = HopClock::None;  // Fleet time is not a physical USB time set.
#endif
  }
  return true;
}
#endif

void MyMesh::formatStatsReply(char *reply) {
  StatsFormatHelper::formatCoreStats(reply, board, *_ms, _err_flags, _mgr);
}

void MyMesh::formatRadioStatsReply(char *reply) {
  StatsFormatHelper::formatRadioStats(reply, _radio, radio_driver, getTotalAirTime(), getReceiveAirTime());
}

void MyMesh::formatRadioDiagReply(char *reply) {
  StatsFormatHelper::formatRadioDiag(reply, _radio, radio_driver, *_ms, _err_flags, hasOutbound());
}

void MyMesh::formatPacketStatsReply(char *reply) {
  StatsFormatHelper::formatPacketStats(reply, radio_driver, getNumSentFlood(), getNumSentDirect(),
                                       getNumRecvFlood(), getNumRecvDirect());
}

bool MyMesh::saveIdentity(const mesh::LocalIdentity &new_id) {
#if defined(NRF52_PLATFORM) || defined(STM32_PLATFORM)
  IdentityStore store(*_fs, "");
#elif defined(ESP32)
  IdentityStore store(*_fs, "/identity");
#elif defined(RP2040_PLATFORM)
  IdentityStore store(*_fs, "/identity");
#else
#error "need to define saveIdentity()"
#endif
  return store.saveWithRetry("_main", new_id);
}

void MyMesh::clearStats() {
  radio_driver.resetStats();
  resetStats();
  ((SimpleMeshTables *)getTables())->resetStats();
}

#ifdef WITH_WEBCONFIG
void MyMesh::getNodeSnapshot(WebConfigServer::NodeSnapshot& s) {
  memset(&s, 0, sizeof(s));
#if defined(HELTEC_V4_R8_TFT) && defined(HELTEC_TFT_RUNTIME_ROTATION) \
    && HELTEC_TFT_RUNTIME_ROTATION == 1
  s.display_rotation_supported = true;
  s.display_rotation_degrees = mesh::ui::displayRotationDegrees();
#endif
  StrHelper::strncpy(s.name, _prefs.node_name, sizeof(s.name));
  StrHelper::strncpy(s.admin_password, _prefs.password, sizeof(s.admin_password));
  s.lat = _prefs.node_lat;
  s.lon = _prefs.node_lon;
  s.freq = _prefs.freq;
  s.bw = _prefs.bw;
  s.sf = _prefs.sf;
  s.cr = _prefs.cr;
  s.tx_power = _prefs.tx_power_dbm;
  s.airtime_factor = _prefs.airtime_factor;
  s.rx_delay = _prefs.rx_delay_base;
  s.tx_delay = _prefs.tx_delay_factor;
  s.cad = _prefs.cad_enabled;
  s.rx_gain = _prefs.rx_boosted_gain;
  s.fem_rx_gain = board.isLoRaFemLnaEnabled();
  s.rx_ps_enabled = _prefs.rx_powersaving_enabled;
  s.rx_ps_level = _prefs.rx_ps_level;
  s.rx_ps_preamble = _prefs.rx_ps_preamble;
  s.rx_ps_rx_us = _prefs.rx_ps_rx_us;
  s.rx_ps_sleep_us = _prefs.rx_ps_sleep_us;
  s.power_saving = _prefs.powersaving_enabled;
#if defined(ESP32_PLATFORM)
  s.cpu_freq_mhz = mesh::esp32::cpuclock::effectiveSelection(
      board, _prefs.cpu_freq_mhz, _prefs.powersaving_enabled);
  s.cpu_actual_mhz = board.getCpuFrequencyMHz();
  s.cpu_supported_mask = mesh::esp32::cpuclock::supportedMask(board);
#endif
  s.mqtt_enabled = _prefs.bridge_enabled != 0;
  s.repeat = !_prefs.disable_fwd;
  // Editable web configuration must retain the saved intervals during tempradio.
  s.advert_interval = _prefs.advert_interval * 2;
  s.flood_advert_interval = _prefs.flood_advert_interval;
  s.flood_max = _prefs.flood_max;
  s.flood_max_advert = _prefs.flood_max_advert;
  s.flood_max_unscoped = _prefs.flood_max_unscoped;
  s.loop_detect = _prefs.loop_detect;
  s.capabilities = WebConfigServer::CAP_LOCATION | WebConfigServer::CAP_AIRTIME
      | WebConfigServer::CAP_DELAYS | WebConfigServer::CAP_CAD
      | WebConfigServer::CAP_RX_GAIN | WebConfigServer::CAP_REPEAT
      | WebConfigServer::CAP_ADVERT | WebConfigServer::CAP_FLOOD
      | WebConfigServer::CAP_LOOP | WebConfigServer::CAP_WIFI_POWER_SAVE
      | WebConfigServer::CAP_POWER_SAVING;
#if defined(MESH_PRIMARY_ESPNOW) && MESH_PRIMARY_ESPNOW
  s.capabilities |= WebConfigServer::CAP_ESPNOW_CHANNEL;
#endif
  if (board.canControlLoRaFemLna()) {
    s.capabilities |= WebConfigServer::CAP_FEM_RX_GAIN;
  }
  if (radio_driver.supportsRxPowerSaving()) {
    s.capabilities |= WebConfigServer::CAP_RX_POWER_SAVING;
  }
}

void MyMesh::suspendUnconfiguredSetupBridges() {
#if defined(MESHCORE_EXPANDED_PARTITION_PROFILE)
#ifdef WITH_MQTT_BRIDGE
  if (WebConfigServer::hasConfiguredWiFi(_cli.getObserverPrefs())) return;
#else
  char ssid[33] = {};
  WebConfigServer::loadStandaloneWiFi(ssid, sizeof(ssid), nullptr, 0);
  if (ssid[0]) return;
#endif
  _unconfigured_setup_espnow_suspended = true;
#ifdef WITH_ESPNOW_BRIDGE
#if defined(WITH_MQTT_BRIDGE) || defined(WITH_RS232_BRIDGE)
  if (espnow_bridge.isRunning()) espnow_bridge.end();
#else
  if (bridge.isRunning()) bridge.end();
#endif
#endif
#ifdef WITH_MQTT_BRIDGE
  if (mqtt_bridge && mqtt_bridge->isRunning()) mqtt_bridge->end();
#endif
#endif
}

bool MyMesh::startWebConfig(bool force_ap, char* reply, SetupWiFiAccess access) {
  return startWebConfigImpl(force_ap, reply, false, access);
}

bool MyMesh::webConfigOwnsWiFi() const {
  bool mqtt_running = false;
  bool mqtt_stopping = false;
#ifdef WITH_MQTT_BRIDGE
  mqtt_running = mqtt_bridge && mqtt_bridge->isRunning();
  mqtt_stopping = mqtt_bridge && mqtt_bridge->isStopping();
#endif
  bool udp_enabled = false;
#ifdef WITH_UDP_BRIDGE
  udp_enabled = isUDPBridgeNetworkEnabled();
#endif
  return mesh::wifi::infrastructureWebConfigOwnsStation(
      mqtt_running, mqtt_stopping, udp_enabled);
}

bool MyMesh::startWebConfigImpl(bool force_ap, char* reply, bool automatic_setup, SetupWiFiAccess access) {
  if (_cli.getBoard()->isOTAUpdateRunning()) {
    strcpy(reply, "Err: OTA server is running - 'stop ota' first");
    return true;
  }
  if (_webconfig && _webconfig->isRunning()) {
    if (access == SetupWiFiAccess::Configured && (!force_ap || !_webconfig->waitingForStation())) {
      if (!automatic_setup && !_webconfig->isStopping()) {
        _webconfig->requestNetworkAccess();
      }
      getWebUIStatus(reply);
      return true;
    }
  }
  if (
#if defined(NETWORK_PREFER_ETHERNET)
      force_ap &&
#endif
      mesh::wireless::control().backgroundBlocked(mesh::wireless::WiFi)) {
    strcpy(reply, "Error: WiFi disabled; use set wifi on or set 2.4ghz on");
    return true;
  }
#ifdef WITH_MQTT_BRIDGE
  // A live MQTT worker cannot be rolled back immediately if its stop times
  // out. Require an explicit stop before a portal that would take its radio.
  if ((isMqttBridgeRunning() || isMqttBridgeStopping()) && (force_ap
#if defined(MESHCORE_EXPANDED_PARTITION_PROFILE) && !defined(NETWORK_PREFER_ETHERNET)
      || !WebConfigServer::hasConfiguredWiFi(_cli.getObserverPrefs())
#endif
     )) {
    strcpy(reply, isMqttBridgeStopping() ? "Err: MQTT bridge is stopping - retry shortly"
        : "Err: MQTT bridge is running - 'set bridge off' first");
    return true;
  }
#endif
  if (!_webconfig) {
    void* mqtt_prefs = nullptr;
    const bool owns_wifi = webConfigOwnsWiFi();
#ifdef WITH_MQTT_BRIDGE
    mqtt_prefs = _cli.getObserverPrefs();
#endif
    _webconfig = new WebConfigServer(this, mqtt_prefs, owns_wifi,
                                     self_id.pub_key, getFirmwareVer(), getBuildDate(), getRole(),
                                     _cli.getBoard()->getManufacturerName(), true);
    if (!_webconfig) {
      strcpy(reply, "Err: not enough memory for webconfig");
      return true;
    }
  }

  if (!automatic_setup) _webconfig->requestNetworkAccess();
  const bool setup_was_suspended = _unconfigured_setup_espnow_suspended;
#ifdef WITH_ESPNOW_BRIDGE
  const bool espnow_was_running = isEspNowBridgeRunning();
#endif
  // Only automatic first-boot setup parks the saved default bridges. A manual
  // WiFi start (including master-radio restoration) must retain explicit ESP-NOW.
#if !defined(NETWORK_PREFER_ETHERNET)
  if (automatic_setup) suspendUnconfiguredSetupBridges();
#endif

  _webconfig->updateWiFiOwnership(webConfigOwnsWiFi());

#ifdef WITH_UDP_BRIDGE
  // The portal may switch to AP/setup mode synchronously. Close the station
  // socket before that transition; saved UDP intent resumes in a later STA loop.
  if (udp_bridge) udp_bridge->serviceNetwork(false);
#endif
  const bool started = _webconfig->requestStart(force_ap, reply, access);
  if (!started) {
    // A failed portal must not consume a live operator-started transport.
    // Restore actual pre-start state, never the saved first-boot defaults.
    _unconfigured_setup_espnow_suspended = setup_was_suspended;
    bool restored = true;
#ifdef WITH_ESPNOW_BRIDGE
    if (espnow_was_running && !isEspNowBridgeRunning()) {
      restored = setEspNowBridgeState(true) && restored;
    }
#endif
    _unconfigured_setup_espnow_suspended = setup_was_suspended;
    if (!restored) {
      const size_t used = strlen(reply);
      snprintf(reply + used, 160 - used, "; bridge resume failed");
    }
  }
  return true;
}

#ifdef WITH_MQTT_BRIDGE
void MyMesh::maybeAutostartWebConfig() {
  const MQTTPrefs* obs = _cli.getObserverPrefs();
  if (!obs || !obs->webconfig_autostart || !WebConfigAutostartPolicy::boardSupported()
      || _wc_operator_stopped || _webconfig || _cli.getBoard()->isOTAUpdateRunning()
      || WebConfigServer::isRebootPending()) return;
  WebConfigAutostartPolicy::Input in = {};
  in.enabled = true;
  in.setup_complete = mqttNetworkSetupComplete(obs);
  in.link_connected = mesh::lan::available();
  in.retry_armed = _wc_autostart_retry;
  in.last_attempt = _wc_autostart_last_attempt;
  const uint32_t now = millis();
  if (!WebConfigAutostartPolicy::shouldStart(in, now)) return;
  _wc_autostart_last_attempt = now;
  _wc_autostart_retry = true;
  // Autostart only on an existing link. Never fall back to opening a setup AP.
  _webconfig = new WebConfigServer(this, _cli.getObserverPrefs(), false,
      self_id.pub_key, getFirmwareVer(), getBuildDate(), getRole(),
      _cli.getBoard()->getManufacturerName(), true);
  char reply[160];
  if (_webconfig && _webconfig->startLanMode(reply)) _wc_autostart_retry = false;
}
#endif

bool MyMesh::stopWebConfig(char* reply) {
#ifdef WITH_MQTT_BRIDGE
  _wc_operator_stopped = true;
#endif
  if (!_webconfig || (!_webconfig->isRunning() && !_webconfig->isStopping()
                      && !_webconfig->isStartPending())) {
    strcpy(reply, "Err: webconfig not running");
    return true;
  }
  _webconfig->requestStop();
  strcpy(reply, "OK - webconfig stopping");
  return true;
}

bool MyMesh::setWebUIEnabled(bool enabled, char* reply) {
  if (!WebConfigServer::saveEnabled(enabled)) {
    strcpy(reply, "Error: failed to save webui setting");
    return true;
  }
  if (enabled) {
#if !defined(NETWORK_PREFER_ETHERNET)
    if (mesh::wireless::control().backgroundBlocked(mesh::wireless::WiFi)
        || mesh::wireless::control().pendingDisable(mesh::wireless::WiFi)) {
      strcpy(reply, "OK - webui on saved; WiFi is off");
      return true;
    }
#endif
    if (_webconfig && _webconfig->isRunning()) {
      strcpy(reply, "OK - webui on (already active)");
    } else {
      startWebConfig(false, reply);
      if (strncmp(reply, "WebConfig", 9) == 0) {
        char tmp[160];
        StrHelper::strncpy(tmp, reply, sizeof(tmp));
        snprintf(reply, 160, "OK - webui on; %s", tmp);
      }
    }
  } else {
    if (_webconfig) _webconfig->requestStop();
    strcpy(reply, "OK - webui off");
  }
  return true;
}

bool MyMesh::getWebUIStatus(char* reply) const {
  return WebConfigServer::formatWebUIStatus(reply, 160,
      WebConfigServer::loadEnabled(false), _webconfig);
}

bool MyMesh::getWiFiSSID(char* reply) const {
  return WebConfigServer::formatWiFiSSID(reply, 160, canonicalWiFiLegacyPrefs());
}

bool MyMesh::getWiFiStatus(char* reply) const {
  return WebConfigServer::formatWiFiStatus(reply, 160, nullptr, canonicalWiFiLegacyPrefs(),
                                          _webconfig);
}

bool MyMesh::getWiFiPowerSave(char* reply) const {
  return WebConfigServer::formatWiFiPowerSave(reply, 160, canonicalWiFiLegacyPrefs());
}

bool MyMesh::getWiFiCLI(char* reply) const {
  return WebConfigServer::formatWiFiCliStatus(reply, 160);
}

bool MyMesh::setWiFiSSID(const char* value, char* reply) {
  if (WebConfigServer::setStandaloneWiFiSSID(value, reply, 160, canonicalWiFiLegacyPrefs())) {
    if (_webconfig) {
      _webconfig->reloadStandaloneWiFi();
      _webconfig->requestRestart();
    }
#ifdef WITH_MQTT_BRIDGE
    if (_prefs.bridge_enabled && mqtt_bridge
        && !_cli.getBoard()->isOTAUpdateRunning()) mqtt_bridge->requestRestart();
#endif
    strcpy(reply, "OK - WiFi SSID saved; reconnect scheduled");
  }
  return true;
}

bool MyMesh::setWiFiPassword(const char* value, char* reply) {
  if (WebConfigServer::setStandaloneWiFiPassword(value, reply, 160, canonicalWiFiLegacyPrefs())) {
    if (_webconfig) {
      _webconfig->reloadStandaloneWiFi();
      _webconfig->requestRestart();
    }
#ifdef WITH_MQTT_BRIDGE
    if (_prefs.bridge_enabled && mqtt_bridge
        && !_cli.getBoard()->isOTAUpdateRunning()) mqtt_bridge->requestRestart();
#endif
    strcpy(reply, "OK - WiFi password saved; reconnect scheduled");
  }
  return true;
}

bool MyMesh::setWiFiPowerSave(const char* value, char* reply) {
  if (WebConfigServer::setStandaloneWiFiPowerSave(value, reply, 160, canonicalWiFiLegacyPrefs())
      && _webconfig) {
    _webconfig->reloadStandaloneWiFi();
  }
  return true;
}

bool MyMesh::setWiFiCLI(const char* value, char* reply) {
  WebConfigServer::setWiFiCliEnabled(value, reply, 160);
  return true;
}

void MyMesh::onConfigBatchEnd() {
  _wc_batch_active = false;
#ifdef WITH_BRIDGE
  if (_wc_restart_pending) {
    _wc_restart_pending = false;
    _wc_slot_restart_mask = 0;
    if (_prefs.bridge_enabled) restartMqttBridge();
    return;
  }
#endif

#ifdef WITH_MQTT_BRIDGE
  const uint8_t mask = _wc_slot_restart_mask;
  _wc_slot_restart_mask = 0;
  for (int i = 0; i < RUNTIME_MQTT_SLOTS; i++) {
    if (mask & (1U << i)) restartBridgeSlot(i);
  }
#else
  _wc_restart_pending = false;
  _wc_slot_restart_mask = 0;
#endif
}

void MyMesh::buildStatsJson(char* buf, size_t buf_size) {
  char ip[20] = "";
  int wifi_rssi = 0;
#if defined(NETWORK_PREFER_ETHERNET)
  if (wiredLanReady()) {
    strlcpy(ip, activeNetworkLink().localIP().toString().c_str(), sizeof(ip));
  } else
#endif
  if (WiFi.status() == WL_CONNECTED) {
    strncpy(ip, WiFi.localIP().toString().c_str(), sizeof(ip) - 1);
    wifi_rssi = WiFi.RSSI();
  } else if (_webconfig && _webconfig->mode() == WebConfigServer::MODE_SETUP) {
    strncpy(ip, WiFi.softAPIP().toString().c_str(), sizeof(ip) - 1);
  }
  char snr_text[16];
  StrHelper::ftoaFixed(snr_text, sizeof(snr_text), radio_driver.getLastSNR(), 1);
  int pos = snprintf(buf, buf_size,
      "{\"uptime_s\":%lu,\"batt_mv\":%u,"
      "\"heap_free\":%lu,\"heap_min\":%lu,\"heap_max_alloc\":%lu,"
      "\"noise\":%d,\"rssi\":%d,\"snr\":%s,"
      "\"airtime_s\":%lu,\"rx_airtime_s\":%lu,"
      "\"recv\":%lu,\"sent\":%lu,\"rx_err\":%lu,"
      "\"sent_flood\":%lu,\"sent_direct\":%lu,\"recv_flood\":%lu,\"recv_direct\":%lu,"
      "\"tx_queue\":%d,\"wifi_rssi\":%d,\"ip\":\"%s\",\"mqtt_queue\":%d,\"slots\":[",
      (unsigned long)(uptime_millis / 1000), (unsigned)board.getBattMilliVolts(),
      (unsigned long)ESP.getFreeHeap(), (unsigned long)ESP.getMinFreeHeap(),
      (unsigned long)ESP.getMaxAllocHeap(),
      (int)_radio->getNoiseFloor(), (int)radio_driver.getLastRSSI(),
      snr_text,
      (unsigned long)(getTotalAirTime() / 1000), (unsigned long)(getReceiveAirTime() / 1000),
      (unsigned long)radio_driver.getPacketsRecv(), (unsigned long)radio_driver.getPacketsSent(),
      (unsigned long)radio_driver.getPacketsRecvErrors(),
      (unsigned long)getNumSentFlood(), (unsigned long)getNumSentDirect(),
      (unsigned long)getNumRecvFlood(), (unsigned long)getNumRecvDirect(),
      (int)_mgr->getOutboundCount(0xFFFFFFFF), wifi_rssi, ip,
#ifdef WITH_MQTT_BRIDGE
      mqtt_bridge ? mqtt_bridge->getQueueSize() : 0);
#else
      0);
#endif
  if (pos < 0 || pos >= static_cast<int>(buf_size) - 3) return;

  bool first = true;
#ifdef WITH_MQTT_BRIDGE
  for (int i = 0; i < RUNTIME_MQTT_SLOTS; i++) {
    MQTTBridge::SlotStatusSnapshot status;
    if (!MQTTBridge::getSlotStatusSnapshot(i, &status)) continue;
    char filter[24] = "";
    if (status.filter_mask != MQTTPacketFilter::kAllPacketTypes) {
      snprintf(filter, sizeof(filter), ",\"filt\":%u",
               (unsigned)status.filter_mask);
    }
    int written;
    if (status.has_publish_counts) {
      written = snprintf(buf + pos, buf_size - pos,
          "%s{\"n\":%d,\"name\":\"%s\",\"state\":\"%s\",\"ok\":%lu,\"err\":%lu%s}",
          first ? "" : ",", i + 1, status.name, status.state,
          status.publish_ok, status.publish_err, filter);
    } else {
      written = snprintf(buf + pos, buf_size - pos,
          "%s{\"n\":%d,\"name\":\"%s\",\"state\":\"%s\"%s}",
          first ? "" : ",", i + 1, status.name, status.state, filter);
    }
    if (written < 0 || written >= static_cast<int>(buf_size - pos)) break;
    pos += written;
    first = false;
  }
#else
  (void)first;
#endif
  snprintf(buf + pos, buf_size - pos, "]}");
}
#endif

static char* trimSpaces(char* s) {
  while (*s == ' ') s++;
  char* end = s + strlen(s);
  while (end > s && end[-1] == ' ') end--;
  *end = 0;
  return s;
}

static bool parsePathCommand(char* raw, uint8_t* out_path, uint8_t& out_path_len, const char*& err) {
  if (raw == NULL || out_path == NULL) {
    err = "Err - bad params";
    return false;
  }

  char* spec = trimSpaces(raw);
  if (*spec == 0) {
    err = "Err - missing path";
    return false;
  }
  if (strcmp(spec, "clear") == 0 || strcmp(spec, "-") == 0 || strcmp(spec, "none") == 0) {
    out_path_len = OUT_PATH_UNKNOWN;
    return true;
  }
  if (strcmp(spec, "flood") == 0) {
    out_path_len = OUT_PATH_FORCE_FLOOD;
    return true;
  }
  if (strcmp(spec, "direct") == 0) {
    out_path_len = 0;
    return true;
  }

  uint8_t hash_size = 0;
  uint8_t hop_count = 0;
  char* token = spec;
  while (token && *token) {
    char* comma = strchr(token, ',');
    if (comma) *comma = 0;
    token = trimSpaces(token);

    int hex_len = strlen(token);
    if (!(hex_len == 2 || hex_len == 4 || hex_len == 6)) {
      err = "Err - bad params";
      return false;
    }

    uint8_t hop_hash_size = (uint8_t)(hex_len / 2);
    if (hash_size == 0) {
      hash_size = hop_hash_size;
    } else if (hash_size != hop_hash_size) {
      err = "Err - bad params";
      return false;
    }

    if (hop_count >= 63 || (hop_count + 1) * hash_size > MAX_PATH_SIZE) {
      err = "Err - bad params";
      return false;
    }
    if (!mesh::Utils::fromHex(&out_path[hop_count * hash_size], hash_size, token)) {
      err = "Err - bad hex";
      return false;
    }

    hop_count++;
    token = comma ? comma + 1 : NULL;
  }

  if (hash_size == 0 || hop_count == 0) {
    err = "Err - missing path";
    return false;
  }
  out_path_len = ((hash_size - 1) << 6) | (hop_count & 63);
  return true;
}

static void formatPathReply(const uint8_t* path, uint8_t path_len, char* out, size_t out_len) {
  if (path_len == OUT_PATH_FORCE_FLOOD) {
    snprintf(out, out_len, "> flood");
    return;
  }
  if (path_len == OUT_PATH_UNKNOWN) {
    snprintf(out, out_len, "> unknown");
    return;
  }
  if (!mesh::Packet::isValidPathLen(path_len)) {
    snprintf(out, out_len, "> invalid");
    return;
  }
  if ((path_len & 63) == 0) {
    snprintf(out, out_len, "> direct");
    return;
  }

  uint8_t hash_size = (path_len >> 6) + 1;
  uint8_t hop_count = path_len & 63;
  size_t path_text_len = (size_t)hop_count * hash_size * 2 + (hop_count - 1);

  // Every path that fits in the 160-byte CLI command buffer also fits this
  // shorter reply form. Retain a compact, complete fallback for a path learned
  // from an unusually long over-the-air route rather than truncating it.
  if (path_text_len + 3 > out_len) {
    out[0] = '>';
    out[1] = ' ';
    mesh::Utils::toHex(out + 2, path, (size_t)hop_count * hash_size);
    return;
  }

  size_t pos = 0;
  out[pos++] = '>';
  out[pos++] = ' ';
  for (uint8_t hop = 0; hop < hop_count; hop++) {
    mesh::Utils::toHex(out + pos, path + ((size_t)hop * hash_size), hash_size);
    pos += hash_size * 2;
    if (hop + 1 < hop_count) out[pos++] = ',';
  }
  out[pos] = 0;
}

enum ClientPathCommand : uint8_t {
  CLIENT_PATH_NONE = 0,
  CLIENT_PATH_VALID = 1,
  CLIENT_PATH_SET = 2,
  CLIENT_PATH_ALT = 4,
};

static __attribute__((always_inline)) ClientPathCommand classifyClientPathCommand(const char* command) {
  uint8_t result = CLIENT_PATH_VALID;
  bool is_get = strncmp(command, "get ", 4) == 0;
  if (!is_get) {
    if (strncmp(command, "set ", 4) != 0) return CLIENT_PATH_NONE;
    result |= CLIENT_PATH_SET;
  }

  const char* path = command + 4;
  if (strncmp(path, "outpath", 7) != 0) {
    if (strncmp(path, "altpath", 7) != 0) return CLIENT_PATH_NONE;
    result |= CLIENT_PATH_ALT;
  }

  if (is_get) {
    if (path[7] != 0
        && ((result & CLIENT_PATH_ALT) != 0
            || strcmp(path + 7, " path") != 0)) {
      return CLIENT_PATH_NONE;
    }
  } else if (path[7] != 0 && path[7] != ' ') {
    return CLIENT_PATH_NONE;
  }
  return (ClientPathCommand)result;
}

bool MyMesh::handleClientPathCommand(ClientInfo* sender, char* command, char* reply) {
  const ClientPathCommand path_command = classifyClientPathCommand(command);
  if (path_command == CLIENT_PATH_NONE) return false;

  bool is_get = (path_command & CLIENT_PATH_SET) == 0;
  bool is_alt = (path_command & CLIENT_PATH_ALT) != 0;
  bool use_observed_path = !is_alt
      && (strcmp(command, "get outpath path") == 0
          || strcmp(command, "set outpath path") == 0);
  if (sender == NULL) {
    strcpy(reply, "Err - command needs remote client context");
    return true;
  }

  uint8_t* stored_path = is_alt ? sender->alt_path : sender->out_path;
  uint8_t* stored_path_len = is_alt ? &sender->alt_path_len : &sender->out_path_len;
  if (is_get) {
    if (use_observed_path
        && mesh::isObservedClientPathPending(*sender, futureMillis(0))) {
      strcpy(reply, "> path pending");
    } else if (use_observed_path) {
      formatPathReply(sender->observed_path, sender->observed_path_len, reply, 160);
    } else {
      formatPathReply(stored_path, *stored_path_len, reply, 160);
    }
    return true;
  }

  char* spec = command + 11;  // length of "set outpath" or "set altpath"
  if (*spec == ' ') spec++;

  uint8_t path[MAX_PATH_SIZE];
  uint8_t path_len = OUT_PATH_UNKNOWN;
  const char* err = NULL;
  if (use_observed_path
      && mesh::isObservedClientPathPending(*sender, futureMillis(0))) {
    strcpy(reply, "Err - path pending");
    return true;
  }
  if (use_observed_path) {
    if (!mesh::isValidObservedClientPathLength(
            sender->observed_path_len, sizeof(sender->observed_path))) {
      strcpy(reply, "Err - no path received");
      return true;
    }
    path_len = sender->observed_path_len;
    const size_t path_bytes = mesh::observedClientPathByteLength(path_len);
    if (path_bytes != 0) memcpy(path, sender->observed_path, path_bytes);
  } else if (!parsePathCommand(spec, path, path_len, err)) {
    strcpy(reply, err ? err : "Err - invalid path");
    return true;
  }

  const uint8_t previous_path_len = *stored_path_len;
  uint8_t previous_path[MAX_PATH_SIZE];
  memcpy(previous_path, stored_path, sizeof(previous_path));
  const bool previous_out_path_persistable =
      sender->out_path_is_persistable;
  if (path_len == OUT_PATH_UNKNOWN || path_len == OUT_PATH_FORCE_FLOOD) {
    memset(stored_path, 0, MAX_PATH_SIZE);
    *stored_path_len = path_len;
  } else {
    *stored_path_len = mesh::Packet::copyPath(stored_path, path, path_len);
  }
  if (!is_alt) sender->out_path_is_persistable = true;

  // Explicit operator routes are rare and must become durable before the CLI
  // acknowledges them.  Otherwise a replay-unproven PATH arriving during the
  // lazy-write window could replace the only RAM copy.  ClientACL::save also
  // preserves durable routes for any *other* client currently using a newer
  // transient route.
  if (!acl.save(_fs)) {
    *stored_path_len = previous_path_len;
    memcpy(stored_path, previous_path, sizeof(previous_path));
    sender->out_path_is_persistable = previous_out_path_persistable;
    strcpy(reply, "Err - path save failed");
    return true;
  }
  mesh::resetLazyPersistenceAfterSuccess(
      dirty_contacts_expiry, contacts_save_failures);
  if (!is_alt && path_len == OUT_PATH_UNKNOWN) {
    strcpy(reply, "> outpath cleared");
  } else {
    formatPathReply(stored_path, *stored_path_len, reply, 160);
  }
  return true;
}

static bool commandFamilyMatches(const char* command, const char* family) {
  return mesh::cli::floodCommandArguments(command, family) != nullptr;
}

// Keep delegated namespaces explicit while sharing the matcher loop. The
// generic get namespace includes credentials and must never be granted whole.
static bool commandListMatches(const char* command, const char* const* families) {
  for (; *families; ++families) {
    if (commandFamilyMatches(command, *families)) return true;
  }
  return false;
}

static bool isCommonManagerReadOnlyAllowed(const char* cmd) {
  while (*cmd == ' ') cmd++;
  static const char* const families[] = {
    "ver", "board", "neighbors", "sensor get", "sensor list", "get role",
    "get public.key", "get clock.sync", "get battery.alert", "get rx.watchdog",
    "get recent.repeater", "get recent.repeaters", "get outpath", "get altpath", nullptr
  };
  return strcmp(cmd, "clock") == 0 || commandListMatches(cmd, families);
}

// Whitelist helpers for delegated manager roles. Admins bypass both lists.
static bool isRegionMgrAllowed(const char* cmd) {
  while (*cmd == ' ') cmd++;
  static const char* const families[] = {
    "region", "get flood.channel.scope", "set flood.channel.scope", "del flood.channel.scope",
    "get flood.channel.scope.require", "set flood.channel.scope.require",
    "del flood.channel.scope.require", nullptr
  };
  return commandListMatches(cmd, families) || isCommonManagerReadOnlyAllowed(cmd);
}

static bool isFilterMgrAllowed(const char* cmd) {
  while (*cmd == ' ') cmd++;
  static const char* const families[] = {
    "get repeat", "get loop.detect", "get flood.max", "get flood.channel.data",
    "get flood.advert", "get flood.filter", "get flood.filter.blacklist",
#if MESH_ENABLE_FLOOD_RULE_ENGINE
    "get flood.rule", "get fr",
#endif
    "get flood.moderation", "set flood.filter", "del flood.filter",
    "set flood.filter.blacklist", "del flood.filter.blacklist",
#if MESH_ENABLE_FLOOD_RULE_ENGINE
    "set flood.rule", "set fr", "del flood.rule", "del fr",
#endif
    "set flood.moderation", "del flood.moderation", "clear flood.advert",
    "set flood.channel.data", "set flood.max", "set loop.detect", "set repeat", nullptr
  };
  return isCommonManagerReadOnlyAllowed(cmd) || commandListMatches(cmd, families);
}

bool MyMesh::handleReplayResetCommand(ClientInfo* sender, const char* command,
                                      char* reply, bool usb_origin) {
  mesh::ReplayResetRequest request;
  const mesh::ReplayResetKind kind = mesh::parseReplayResetCommand(command, request);
  if (kind == mesh::ReplayResetKind::NotReplay) return false;
  const char* prefix = mesh::replay_reset_detail::skipSpace(command);
  if (prefix[0] != 0 && prefix[1] != 0 && prefix[2] == '|') {
    memcpy(reply, prefix, 3);
    reply += 3;
  }

  // A null sender also identifies web/Ethernet/internal callbacks: it is not
  // proof of physical-console access. Non-admin authenticated peers cannot
  // mint or consume a recovery challenge, including for their own identity.
  if ((!usb_origin && sender == NULL) || (sender != NULL && !sender->isAdmin())) {
    strcpy(reply, "Err - replay recovery requires USB or LoRa admin");
    return true;
  }
  if (kind == mesh::ReplayResetKind::Invalid) {
    strcpy(reply, "Err - use: replay reset <64-hex-public-key> [token]; USB: replay reset all CONFIRM");
    return true;
  }
  const bool all = kind == mesh::ReplayResetKind::AllConfirm;
  if (all && !usb_origin) {
    strcpy(reply, "Err - replay reset all is USB-only");
    return true;
  }

  const uint32_t now = getRTCClock()->getCurrentTime();
  const bool clock_observed = replay_clock_set
      || clock_sync_mesh_suppressed_by != CLOCK_SYNC_MESH_SUPPRESS_NONE
      || (clock_sync_last_result >= CLOCK_SYNC_RESULT_WITHIN_DRIFT
          && clock_sync_last_result <= CLOCK_SYNC_RESULT_CORRECTED_BACKWARD);
  if (!clock_observed || !clockSyncEpochIsValid(now)) {
#if defined(STM32_PLATFORM) && defined(WIO_E5_MINI_NO_EXTERNAL_SENSORS)
    strcpy(reply, "Err - verify/sync clock before replay reset");
#else
    strcpy(reply, "Err - set/sync and verify the repeater clock before replay recovery");
#endif
    return true;
  }

  if (!usb_origin) {
    const uint32_t now_ms = millis();
    if (kind == mesh::ReplayResetKind::ExactKey) {
      uint8_t random_token[16];
      getRNG()->random(random_token, sizeof(random_token));
      const auto issued = replay_reset_nonce.issue(
          sender->id.pub_key, request.key, random_token, now_ms, now);
      if (issued == mesh::ReplayResetNonce::IssueResult::Busy) {
#if defined(STM32_PLATFORM) && defined(WIO_E5_MINI_NO_EXTERNAL_SENSORS)
        strcpy(reply, "Err - replay confirmation pending (up to 300s)");
#else
        strcpy(reply, "Err - another replay confirmation is pending (up to 300 seconds)");
#endif
      } else if (issued == mesh::ReplayResetNonce::IssueResult::AwaitingConfirmation) {
        snprintf(reply, 156, "Err - token is confirmation-only; use earlier reply or wait %lus for expiry",
                 (unsigned long)replay_reset_nonce.remainingSeconds(now_ms, now));
      } else if (issued == mesh::ReplayResetNonce::IssueResult::Invalid) {
        strcpy(reply, "Err - could not create replay confirmation");
      } else {
        char key_hex[65], token_hex[33];
        mesh::Utils::toHex(key_hex, request.key, sizeof(request.key));
        mesh::Utils::toHex(token_hex, replay_reset_nonce.token(), sizeof(random_token));
        snprintf(reply, 156, "now=%lu ttl=%lus; confirm: replay reset %s %s",
                 (unsigned long)now,
                 (unsigned long)replay_reset_nonce.remainingSeconds(now_ms, now),
                 key_hex, token_hex);
      }
      return true;
    }
    // Consume before writing. A failed write needs a new challenge, and a
    // reboot forgets all challenges, so no durable replay-command exception
    // or growing nonce history is necessary.
    if (!replay_reset_nonce.consume(sender->id.pub_key, request.key,
                                    request.token, now_ms, now)) {
#if defined(STM32_PLATFORM) && defined(WIO_E5_MINI_NO_EXTERNAL_SENSORS)
      strcpy(reply, "Err - token expired/used or clock changed; reset again");
#else
      strcpy(reply, "Err - expired/used replay token or clock changed; request a new reset");
#endif
      return true;
    }
  } else if (kind == mesh::ReplayResetKind::ExactKeyConfirm) {
    strcpy(reply, "Err - USB uses: replay reset <64-hex-public-key> (no token)");
    return true;
  }

  ClientLoginReplayClampResult result;
  const uint8_t* target = all ? NULL : request.key;
  if (!acl.clampLoginReplayTimestamps(target, now, result)) {
    strcpy(reply, "Err - replay storage unavailable; no live timestamps changed");
    return true;
  }
  replay_reset_nonce.clear();
  // A USB recovery may interrupt a previously admitted host/remote command
  // for the affected identity. Do not execute that stale mailbox afterwards.
  // The executing LoRa reset owns the mailbox until its reply is sent.
  if (usb_origin && deferred_cli_command.pending) {
    if (all || memcmp(deferred_cli_command.client_pub_key, target, PUB_KEY_SIZE) == 0) {
      clearDeferredCliCommand();
    }
  }
  for (int index = 0; index < acl.getNumClients(); ++index) {
    ClientInfo* client = acl.getClientByIdx(index);
    if (all || memcmp(client->id.pub_key, target, PUB_KEY_SIZE) == 0) {
      client->observed_path_pending = false;
    }
  }
  // Preserve the response cache: exact cached retries may resend their result
  // but must not execute again. The receive path never advances replay-command
  // timestamps, even if a reset reply survives in this cache.
  if (result.stored_matched == 0 && result.live_matched == 0) {
    strcpy(reply, "Err - no matching replay entries; nothing created");
  } else {
    snprintf(reply, 156, "OK - clamped to %lu: stored=%u live=%u; records retained",
             (unsigned long)now, (unsigned)result.stored_changed,
             (unsigned)result.live_changed);
  }
  return true;
}

bool MyMesh::exportConfigRules(mesh::config::Page& page) const {
#if MESH_ENABLE_FLOOD_RULE_ENGINE
  return !flood_policy_capacity_limited
      && mesh::config::exportRules(page, flood_packet_filters, flood_packet_filter_slots);
#else
  if (!flood_packet_filter_slots) return false;
  for (unsigned i = 0; i < flood_packet_filter_slots && !page.done(); ++i) {
    if (!flood_packet_filters[i].active) continue;
    char row[192];
    formatFloodPacketFilterDetail(i, row, sizeof(row));
    page.add(mesh::config::Rule, row + 2);
  }
  return true;
#endif
}

void MyMesh::handleCommand(uint32_t sender_timestamp, ClientInfo* sender, char *command,
                           char *reply, int gpio_client_index,
                           uint8_t gpio_path_hash_size, bool usb_origin) {
  const bool telemetry_reader = sender != NULL && isTelemetryCliReader(*sender);
  if (telemetry_reader && !mesh::cli::isReadOnlyTelemetryQuery(command)) {
    strcpy(reply, "Err - not permitted");
    return;
  }
  _wireless_usb_command = usb_origin;
#if MESH_ENABLE_DIRECT_OTA_ADMIN
  if (mesh::DirectOtaAdminClient::isCommand(command)) {
    if (!usb_origin || sender_timestamp || sender != nullptr)
      strcpy(reply, "ERR ota.peer requires physical USB");
    else direct_ota_admin.handleCommand(*this, command, reply, 160, millis());
    return;
  }
#endif
#if defined(ESP32_PLATFORM) || defined(USER_GPIO_CONTROL)
  _gpio_reply_tracker.beginCommand(gpio_client_index, gpio_path_hash_size,
                                   sender == NULL ? NULL : sender->id.pub_key);
#endif
  if (sender != nullptr && sender_timestamp == 0) sender_timestamp = 1;
  char* reply_start = reply;
  // Parse the original wire text exactly once, also before region-load mode.
  // Parsing again after stripping a prefix would let nested prefixes bypass
  // the receive path's recovery-family timestamp guard.
  if (handleReplayResetCommand(sender, command, reply, usb_origin)) return;

  // Remote admin clients may include a line ending in the command payload.
  // Normalize it here so exact-match commands such as `get outpath` behave the
  // same over LoRa and serial. Keep leading whitespace intact until after the
  // region-load handler because it encodes region hierarchy indentation.
  char* command_end = command + strlen(command);
#ifdef ESP_PLATFORM
  // Password bytes are significant, including spaces and invalid line breaks
  // that the ESP32 setter must reject rather than silently remove.
  const char* password_command = command;
  while (*password_command == ' ') password_command++;
  if (strlen(password_command) > 4 && password_command[2] == '|') {
    password_command += 3;
  }
  char command_verb[10];
  strncpy(command_verb, password_command, sizeof(command_verb) - 1);
  command_verb[sizeof(command_verb) - 1] = 0;
  mesh::cli::normalizeCommandVerb(command_verb);
  if (strcmp(command_verb, "password ") != 0)
#endif
  while (command_end > command
      && (command_end[-1] == ' ' || command_end[-1] == '\t'
          || command_end[-1] == '\r' || command_end[-1] == '\n')) {
    *--command_end = 0;
  }

  if (region_load_active && sender && !sender->isAdmin() && !sender->isRegionMgr()) {
    strcpy(reply, MESH_CLI_REPLY_TEXT("Err - region load owned by admin/region manager", "Err - region load: admin/region manager only"));
    return;
  }

  if (region_load_active) {
    if (StrHelper::isBlank(command)) {  // empty/blank line, signal to terminate 'load' operation
      region_load_active = false;
      // resetFrom() preserves the selected IDs. Reject a replacement that
      // omitted either selected region instead of leaving a dangling ID.
      bool missing_default = region_map.getDefaultRegion() != NULL
          && temp_map.getDefaultRegion() == NULL;
      bool missing_home = region_map.getHomeRegion() != NULL
          && temp_map.getHomeRegion() == NULL;
      if (!missing_default && !missing_home) {
        region_map = temp_map;
        sprintf(reply, "OK - loaded %d regions", region_map.getCount());
      } else {
        strcpy(reply, "Err - invalid region map; previous map retained");
      }
    } else {
      char *np = command;
      while (*np == ' ') np++;   // skip indent
      int indent = np - command;

      char *ep = np;
      while (RegionMap::is_name_char(*ep)) ep++;
      if (*ep) { *ep++ = 0; }  // set null terminator for end of name

      while (*ep && *ep != 'F') ep++;  // look for (optional) flags

      if (indent > 0 && indent < 8 && strlen(np) > 0) {
        auto parent = load_stack[indent - 1];
        if (parent) {
          auto old = region_map.findByName(np);
          auto nw = temp_map.putRegion(np, parent->id, old ? old->id : 0);  // carry-over the current ID (if name already exists)
          if (nw) {
            nw->flags = old ? old->flags : (*ep == 'F' ? 0 : REGION_DENY_FLOOD);   // carry-over flags from curr

            load_stack[indent] = nw;  // keep pointers to parent regions, to resolve parent_id's
          }
        }
      }
      reply[0] = 0;
    }
    return;
  }

  while (*command == ' ') command++; // skip leading spaces

#if MESH_ENABLE_TELEMETRY_HISTORY
  const bool prefixed_reply = strlen(command) > 4 && command[2] == '|';
#endif
  if (strlen(command) > 4 && command[2] == '|') { // optional prefix (for companion radio CLI)
    memcpy(reply, command, 3);                    // reflect the prefix back
    reply += 3;
    command += 3;
  }

#if MESH_ENABLE_FLEET_CONTROL
  const char* hardware_command = command;
  if (mesh::hardwareCommand::apply(hardware_command,
          mesh::hardwareCommand::hardware(_cli.getBoard()->getManufacturerName()),
          FIRMWARE_ROLE, reply, 157)) return;
  command += hardware_command - command;
#endif
  mesh::cli::normalizeCommandVerb(command);
  const mesh::cli::NoArgCommandMatch discover_neighbors_match =
      mesh::cli::matchNoArgCommand(command, "discover.neighbors");

#if MESH_ENABLE_HOST_CLI
  if (strcmp(command, "get host") == 0) {
    if (host_cli_waiting && deferred_cli_command.pending) {
      snprintf(reply, 160,
               "> waiting,%s,id=%08lX,request_max=%u,reply_max=%u,"
               "claim=%lus,reply=%lus",
               (host_cli_claimed || host_cli_claim_emit) ? "reply" : "claim",
               (unsigned long)deferred_cli_command.request_id,
               (unsigned)mesh::HostCliBridge::REQUEST_TEXT_MAX,
               (unsigned)mesh::HostCliBridge::REMOTE_REPLY_MAX,
               (unsigned long)(
                   mesh::HostCliBridge::SERVICE_CLAIM_TIMEOUT_MILLIS / 1000UL),
               (unsigned long)(
                   mesh::HostCliBridge::SERVICE_REPLY_TIMEOUT_MILLIS / 1000UL));
    } else {
      snprintf(reply, 160,
               "> ready,idle,request_max=%u,reply_max=%u,claim=%lus,reply=%lus",
               (unsigned)mesh::HostCliBridge::REQUEST_TEXT_MAX,
               (unsigned)mesh::HostCliBridge::REMOTE_REPLY_MAX,
               (unsigned long)(
                   mesh::HostCliBridge::SERVICE_CLAIM_TIMEOUT_MILLIS / 1000UL),
               (unsigned long)(
                   mesh::HostCliBridge::SERVICE_REPLY_TIMEOUT_MILLIS / 1000UL));
    }
    return;
  }
#endif

#if MESH_ENABLE_TELEMETRY_HISTORY
  const bool can_query_telemetry = telemetry_reader || sender == NULL || sender->isAdmin();
  if (mesh::telemetry_daily_cli::handle(command, telemetry_history, reply,
          prefixed_reply ? 157 : 160, !prefixed_reply, can_query_telemetry)) return;
  const char* noise_commands[] = {"get telemetry.noise", "get telemetry.noise2"};
  for (uint8_t profile = 0; profile < 2; ++profile) {
    const size_t length = strlen(noise_commands[profile]);
    if (strncmp(command, noise_commands[profile], length) == 0
        && (command[length] == 0 || command[length] == ' ')) {
      if (!can_query_telemetry) strcpy(reply, "Err - not permitted");
      else noise_floor_history.formatPageReply(profile, command + length, reply,
                                                prefixed_reply ? 157 : 160, !prefixed_reply);
      return;
    }
  }
  const char* telemetry_args = NULL;
  mesh::TelemetryHistory::Series telemetry_series =
      mesh::TelemetryHistory::SERIES_TEMPERATURE;
  static const char telemetry_temp_command[] = "get telemetry.temp";
  static const char telemetry_volt_command[] = "get telemetry.volt";
  static const char telemetry_i2c_volt_command[] =
      "get telemetry.volt.i2c";
#if MESH_ENABLE_TELEMETRY_GPS_HISTORY
  static const char telemetry_gps_command[] = "get telemetry.gps";
  static const char telemetry_gps_set_command[] = "set telemetry.gps";
#endif
  static const char telemetry_tx_get_command[] = "get telemetry.tx";
  static const char telemetry_tx_set_command[] = "set telemetry.tx";
  static const char telemetry_tx_schedule_command[] =
      "set telemetry.tx schedule";
  static const char telemetry_tx_send_now_command[] = "send telemetry.tx now";

  if (handleTelemetryHistoryTxTypesCommand(command, reply,
          sender == NULL || sender->isAdmin()
          || (telemetry_reader && strncmp(command, "get ", 4) == 0))) return;

  if (strcmp(command, telemetry_tx_send_now_command) == 0) {
    if (sender != NULL && !sender->isAdmin()) {
      strcpy(reply, "Err - not permitted");
      return;
    }
    if (!telemetry_history_tx_prefs_healthy) {
      strcpy(reply, "Err - telemetry.tx prefs unavailable");
      return;
    }
    const uint8_t* data_path = NULL;
    uint8_t data_path_len = OUT_PATH_UNKNOWN;
    if (!_cli.getDataTxPath(data_path, data_path_len)) {
      strcpy(reply, "Err - configure data.tx path first");
      return;
    }
    if (telemetry_history_tx_pending != 0) {
      strcpy(reply, "OK - telemetry.tx already queued");
      return;
    }
    if (telemetry_history_tx_types == 0) {
      strcpy(reply, "Err - no telemetry packet types enabled");
      return;
    }
    const uint8_t pending = availableTelemetryHistoryTxTypes();
    if (pending == 0) {
      strcpy(reply, "Err - no enabled telemetry data available");
      return;
    }
    telemetry_history_tx_pending = pending;
    const uint8_t external_channels =
        pending & TELEMETRY_HISTORY_TX_EXTERNAL_VOLTAGE
            ? external_voltage_history.populatedChannelCount() : 0;
    if (!telemetry_history_tx_manual) {
      telemetry_history_tx_resume_uptime = telemetry_history_next_tx_uptime;
    }
    telemetry_history_tx_manual = true;
    telemetry_history_tx_external_channel = 0;
    telemetry_history_tx_external_chunk = 0;
    telemetry_history_next_tx_uptime = 0;

    const uint16_t available = telemetry_history.voltageSampleCount();
    const unsigned sent = available < mesh::TelemetryHistory::BINARY_MAX_SAMPLES
        ? (unsigned)available
        : (unsigned)mesh::TelemetryHistory::BINARY_MAX_SAMPLES;
    const unsigned external_packets = (unsigned)external_channels
        * external_voltage_history.binaryChunkCount();
    snprintf(reply, 160,
             "OK - telemetry.tx queued temp=%u volt=%u i2c=%u/%u noise=%u/%u",
             pending & TELEMETRY_HISTORY_TX_TEMPERATURE ? sent : 0U,
             pending & TELEMETRY_HISTORY_TX_VOLTAGE ? sent : 0U,
             (unsigned)external_channels, external_packets,
             (telemetry_history_tx_pending & TELEMETRY_HISTORY_TX_NOISE) != 0,
             (telemetry_history_tx_pending & TELEMETRY_HISTORY_TX_NOISE2) != 0);
    return;
  }

  if (strcmp(command, telemetry_tx_get_command) == 0) {
    if (!can_query_telemetry) {
      strcpy(reply, "Err - not permitted");
    } else {
      formatTelemetryHistoryTxStatus(reply, prefixed_reply ? 157 : 160);
    }
    return;
  }

  if (strncmp(command, telemetry_tx_schedule_command,
              sizeof(telemetry_tx_schedule_command) - 1U) == 0
      && (command[sizeof(telemetry_tx_schedule_command) - 1U] == 0
          || command[sizeof(telemetry_tx_schedule_command) - 1U] == ' ')) {
    if (sender != NULL && !sender->isAdmin()) {
      strcpy(reply, "Err - not permitted");
      return;
    }
    char* spec = trimSpaces(
        command + sizeof(telemetry_tx_schedule_command) - 1U);
    bool enable = false;
    unsigned long days = telemetry_history_tx_interval_days;
    if (strcmp(spec, "off") == 0) {
      enable = false;
    } else {
      // strtoul accepts a minus sign and negates modulo unsigned-long width;
      // a large negative input can otherwise wrap into a valid day count.
      if (*spec < '0' || *spec > '9') {
        strcpy(reply, "Err - use: set telemetry.tx schedule <off|1-30d>");
        return;
      }
      char* end = NULL;
      days = strtoul(spec, &end, 10);
      if (end == spec) days = 0;
      if (*end == 'd') end++;
      end = trimSpaces(end);
      if (*end != 0 || days < 1U
          || days > TELEMETRY_HISTORY_TX_MAX_DAYS) {
        strcpy(reply, "Err - use: set telemetry.tx schedule <off|1-30d>");
        return;
      }
      const uint8_t* data_path = NULL;
      uint8_t data_path_len = OUT_PATH_UNKNOWN;
      if (!_cli.getDataTxPath(data_path, data_path_len)) {
        strcpy(reply, "Err - configure data.tx path first");
        return;
      }
      enable = true;
    }

    const bool previous_enabled = telemetry_history_tx_enabled;
    const uint8_t previous_days = telemetry_history_tx_interval_days;
    const uint8_t previous_pending = telemetry_history_tx_pending;
    const bool previous_manual = telemetry_history_tx_manual;
    const uint8_t previous_external_channel =
        telemetry_history_tx_external_channel;
    const uint8_t previous_external_chunk =
        telemetry_history_tx_external_chunk;
    const uint64_t previous_next_tx = telemetry_history_next_tx_uptime;
    const uint64_t previous_resume_tx = telemetry_history_tx_resume_uptime;
    telemetry_history_tx_enabled = enable;
    if (enable) telemetry_history_tx_interval_days = (uint8_t)days;
    telemetry_history_tx_pending = 0;
    telemetry_history_tx_manual = false;
    telemetry_history_tx_external_channel = 0;
    telemetry_history_tx_external_chunk = 0;
    telemetry_history_next_tx_uptime = 0;
    telemetry_history_tx_resume_uptime = 0;
    if (!saveTelemetryHistoryTxPrefs()) {
      telemetry_history_tx_enabled = previous_enabled;
      telemetry_history_tx_interval_days = previous_days;
      telemetry_history_tx_pending = previous_pending;
      telemetry_history_tx_manual = previous_manual;
      telemetry_history_tx_external_channel = previous_external_channel;
      telemetry_history_tx_external_chunk = previous_external_chunk;
      telemetry_history_next_tx_uptime = previous_next_tx;
      telemetry_history_tx_resume_uptime = previous_resume_tx;
      strcpy(reply, "Err - unable to save telemetry.tx schedule");
    } else if (enable) {
      snprintf(reply, 160, "OK - telemetry.tx schedule=%ud", (unsigned)days);
    } else {
      strcpy(reply, "OK - telemetry.tx schedule=off");
    }
    return;
  }

  if (strncmp(command, telemetry_tx_set_command,
              sizeof(telemetry_tx_set_command) - 1U) == 0
      && (command[sizeof(telemetry_tx_set_command) - 1U] == 0
          || command[sizeof(telemetry_tx_set_command) - 1U] == ' ')) {
    if (sender != NULL && !sender->isAdmin()) {
      strcpy(reply, "Err - not permitted");
      return;
    }

    char* spec = trimSpaces(
        command + sizeof(telemetry_tx_set_command) - 1U);
    if (*spec == 0) {
      strcpy(reply,
             "Err - use: set telemetry.tx <off|direct|path>");
      return;
    }

    const bool previous_enabled = telemetry_history_tx_enabled;
    const uint8_t previous_pending = telemetry_history_tx_pending;
    const bool previous_manual = telemetry_history_tx_manual;
    const uint8_t previous_external_channel =
        telemetry_history_tx_external_channel;
    const uint8_t previous_external_chunk =
        telemetry_history_tx_external_chunk;
    const uint64_t previous_next_tx = telemetry_history_next_tx_uptime;
    const uint64_t previous_resume_tx = telemetry_history_tx_resume_uptime;
    if (strcmp(spec, "off") == 0) {
      telemetry_history_tx_enabled = false;
      telemetry_history_tx_pending = 0;
      telemetry_history_tx_manual = false;
      telemetry_history_tx_external_channel = 0;
      telemetry_history_tx_external_chunk = 0;
      telemetry_history_next_tx_uptime = 0;
      telemetry_history_tx_resume_uptime = 0;
    } else {
      if (!_cli.setDataTxPath(spec, reply, 160)) return;
      telemetry_history_tx_enabled = true;
      telemetry_history_tx_pending = 0;
      telemetry_history_tx_manual = false;
      telemetry_history_tx_external_channel = 0;
      telemetry_history_tx_external_chunk = 0;
      telemetry_history_next_tx_uptime = 0;
      telemetry_history_tx_resume_uptime = 0;
    }

    if (!saveTelemetryHistoryTxPrefs()) {
      telemetry_history_tx_enabled = previous_enabled;
      telemetry_history_tx_pending = previous_pending;
      telemetry_history_tx_manual = previous_manual;
      telemetry_history_tx_external_channel = previous_external_channel;
      telemetry_history_tx_external_chunk = previous_external_chunk;
      telemetry_history_next_tx_uptime = previous_next_tx;
      telemetry_history_tx_resume_uptime = previous_resume_tx;
      strcpy(reply, "Err - unable to save telemetry.tx");
    } else if (telemetry_history_tx_enabled) {
      snprintf(reply, 160, "OK - telemetry.tx schedule=%ud",
               (unsigned)telemetry_history_tx_interval_days);
    } else {
      strcpy(reply, "OK - telemetry.tx off");
    }
    return;
  }

#if MESH_ENABLE_TELEMETRY_GPS_HISTORY
  if (strncmp(command, telemetry_gps_set_command,
              sizeof(telemetry_gps_set_command) - 1U) == 0
      && (command[sizeof(telemetry_gps_set_command) - 1U] == 0
          || command[sizeof(telemetry_gps_set_command) - 1U] == ' ')) {
    if (sender != NULL && !sender->isAdmin()) {
      strcpy(reply, "Err - not permitted");
      return;
    }
    uint8_t requested_days = 0;
    if (!parseTelemetryGpsDays(
            command + sizeof(telemetry_gps_set_command) - 1U,
            requested_days)) {
      strcpy(reply, "Err - use: set telemetry.gps <1-30>");
      return;
    }
#if MESH_ENABLE_FLEET_CONTROL
    if (fleet_schedule_pending_) {
      strcpy(reply, "Err - fleet schedule acknowledgement pending"); return;
    }
#endif
    if (!scheduled_radio_store.save(scheduled_radio_settings,
            MAX_SCHEDULED_RADIO_SETTINGS, requested_days)) {
      strcpy(reply, MESH_CLI_REPLY_TEXT("Err - GPS retention save unconfirmed; active setting unchanged", "Err - save unconfirmed")); return;
    }
    const uint8_t actual_days = resizeTelemetryGpsDays(requested_days);
    snprintf(reply, 160,
             "OK - telemetry.gps days=%u pages=%u requested=%u",
             (unsigned)actual_days,
             (unsigned)telemetry_history.gpsPageCount(),
             (unsigned)requested_days);
    return;
  }
#endif

  if (strncmp(command, telemetry_i2c_volt_command,
              sizeof(telemetry_i2c_volt_command) - 1U) == 0
      && (command[sizeof(telemetry_i2c_volt_command) - 1U] == 0
          || command[sizeof(telemetry_i2c_volt_command) - 1U] == ' ')) {
    if (!can_query_telemetry) {
      strcpy(reply, "Err - not permitted");
    } else {
      external_voltage_history.formatPageReply(
          command + sizeof(telemetry_i2c_volt_command) - 1U,
          reply, 160);
    }
    return;
  }

  if (strncmp(command, telemetry_temp_command,
              sizeof(telemetry_temp_command) - 1U) == 0
      && (command[sizeof(telemetry_temp_command) - 1U] == 0
          || command[sizeof(telemetry_temp_command) - 1U] == ' ')) {
    telemetry_args = command + sizeof(telemetry_temp_command) - 1U;
  } else if (strncmp(command, telemetry_volt_command,
                     sizeof(telemetry_volt_command) - 1U) == 0
      && (command[sizeof(telemetry_volt_command) - 1U] == 0
          || command[sizeof(telemetry_volt_command) - 1U] == ' ')) {
    telemetry_series = mesh::TelemetryHistory::SERIES_VOLTAGE;
    telemetry_args = command + sizeof(telemetry_volt_command) - 1U;
#if MESH_ENABLE_TELEMETRY_GPS_HISTORY
  } else if (strncmp(command, telemetry_gps_command,
                     sizeof(telemetry_gps_command) - 1U) == 0
      && (command[sizeof(telemetry_gps_command) - 1U] == 0
          || command[sizeof(telemetry_gps_command) - 1U] == ' ')) {
    telemetry_series = mesh::TelemetryHistory::SERIES_GPS;
    telemetry_args = command + sizeof(telemetry_gps_command) - 1U;
#endif
  }

  if (telemetry_args != NULL) {
    if (!can_query_telemetry) {
      strcpy(reply, "Err - not permitted");
    } else {
      telemetry_history.formatPageReply(telemetry_series, telemetry_args,
                                        reply, 160);
    }
    return;
  }
#endif

  if (telemetry_reader) {
    if (strcmp(command, "get telemetry.access") == 0) {
      _cli.handleCommand(sender_timestamp, command, reply);
    } else {
      strcpy(reply, "Err - telemetry query unavailable");
    }
    return;
  }

#if PACKET_FILTER
  if (!strncmp(command, "filter ", 7)) {
    if (sender && !sender->isAdmin()) {
      strcpy(reply, "Err - not permitted");
      return;
    }
    _filter.handleCommand(command + 7, reply, *_fs, sender);
    return;
  }
#endif

  if (strncmp(command, "batcontrol", 10) == 0 && (command[10] == 0 || command[10] == ' ')) {
    if (sender && !sender->isAdmin()) {
      strcpy(reply, "Err - not permitted");
    } else {
      handleBatteryCmd(command + 10, reply);
    }
    return;
  }

#if defined(PORTABLE_MQTT_OBSERVER)
  // Legacy PORTABLE_MQTT_OBSERVER builds kept neighbor refresh ahead of their
  // reduced role handoff. Current build.sh profiles never define this macro.
  if (discover_neighbors_match != mesh::cli::NoArgCommandMatch::NoMatch) {
    if (discover_neighbors_match ==
        mesh::cli::NoArgCommandMatch::HasArguments) {
      strcpy(reply, "Err - discover.neighbors has no options");
    } else {
      sendNodeDiscoverReq();
      strcpy(reply, "OK - Discover sent");
    }
    return;
  }

  // Legacy PORTABLE_MQTT_OBSERVER builds kept reply-path overrides ahead of
  // their reduced role handoff. Current build.sh profiles use FULL instead.
  if (classifyClientPathCommand(command) != CLIENT_PATH_NONE) {
    if (sender && !sender->isAdmin()) {
      bool allowed = (sender->isRegionMgr() || sender->isFilterMgr())
          && isCommonManagerReadOnlyAllowed(command);
      if (!allowed) {
        strcpy(reply, "Err - not permitted");
        return;
      }
    }
    handleClientPathCommand(sender, command, reply);
    return;
  }

  // Compatibility path for manually defined legacy portable builds. Current
  // release builds use FULL and do not enter this branch.
  // Keep the same permissions as the normal handoff below. In particular,
  // RF test/Morse commands must never bypass admin checks in a legacy build.
  if (sender && !sender->isAdmin()) {
    bool allowed = (sender->isRegionMgr() && isRegionMgrAllowed(command))
        || (sender->isFilterMgr() && isFilterMgrAllowed(command));
    if (!allowed) {
      strcpy(reply, "Err - not permitted");
      return;
    }
  }
#if MESH_ENABLE_FHSS
  if (handleHoppingCommand(command, reply)) return;
#endif
  if (handleDiscoveryResponseCommand(command, reply, 157)
      || handleGuestCommand(command, reply, 157)
      || mesh::cli::handleGuestsGet(acl, command, reply, 157)
      || mesh::cli::handleLoginsGet(login_history, command, reply, 157)) return;
#ifdef WITH_BLE_BRIDGE
  if (ble_bridge.command(command, reply, usb_origin && !sender && !sender_timestamp)) return;
#endif
  _cli.handleCommand(sender_timestamp, command, reply);
#if defined(WITH_WEBCONFIG) || defined(ETHERNET_ENABLED)
  if (_command_output && _local_cli_output.owns(*_command_output)) reply[0] = 0;
#endif
#if MESH_USB_CONSOLE_COOPERATIVE && MESH_ENABLE_PACKET_FILE_LOGGING
  if (sender_timestamp == 0 && serial_log_eof_pending
      && strcmp(reply, "   EOF") == 0) reply[0] = 0;
#endif
  return;
#endif

  if (sender && !sender->isAdmin()) {
    bool allowed = (sender->isRegionMgr() && isRegionMgrAllowed(command))
        || (sender->isFilterMgr() && isFilterMgrAllowed(command));
    if (!allowed) {
      strcpy(reply, "Err - not permitted");
      return;
    }
  }

#if MESH_ENABLE_FHSS
  if (handleHoppingCommand(command, reply)) return;
#endif
  if (handleDiscoveryResponseCommand(command, reply, 157)
      || handleGuestCommand(command, reply, 157)
      || mesh::cli::handleGuestsGet(acl, command, reply, 157)
      || mesh::cli::handleLoginsGet(login_history, command, reply, 157)) return;
#ifdef WITH_BLE_BRIDGE
  if (ble_bridge.command(command, reply, usb_origin && !sender && !sender_timestamp)) return;
#endif

#if MESH_ENABLE_MESHTEXT_REPEATER
  if (handleMeshtextRelayCommand(command, reply)) return;
#endif
  if (strncmp(command, "backup prv.key", 14) == 0
      && (command[14] == 0 || command[14] == ' ')) {
#if ENABLE_PRIVATE_KEY_EXPORT
    // Remote backup is deliberately a separate admin-only command. The
    // ordinary `get prv.key` remains local-only. The CLI reply is a direct
    // end-to-end encrypted packet addressed to the authenticated admin.
    const char* nonce = command + 14;
    while (*nonce == ' ') nonce++;
    bool valid_nonce = strlen(nonce) == 16;
    for (size_t i = 0; valid_nonce && i < 16; ++i) {
      valid_nonce = isxdigit((unsigned char)nonce[i]) != 0;
    }
    if (sender == NULL || sender_timestamp == 0 || !sender->isAdmin()) {
      strcpy(reply, "Err - remote admin required");
    } else if (!valid_nonce) {
      strcpy(reply, "Err - use: backup prv.key <16-hex-nonce>");
    } else {
      uint8_t key[PRV_KEY_SIZE];
      char hex[PRV_KEY_SIZE * 2 + 1];
      const int length = self_id.writeTo(key, sizeof(key));
      if (length == PRV_KEY_SIZE) {
        mesh::Utils::toHex(hex, key, length);
        snprintf(reply, 160, "KEYBACKUP %.16s %s", nonce, hex);
      } else {
        strcpy(reply, "Err - identity export failed");
      }
      memset(key, 0, sizeof(key));
      memset(hex, 0, sizeof(hex));
    }
#else
    strcpy(reply, "Err - private key export disabled in this build");
#endif
    return;
  }

  // handle ACL related commands
#if MESH_ENABLE_FLOOD_RULE_ENGINE
  if (strcmp(command, "get flood.channel.data.hops") == 0) {
    formatFloodChannelDataHops(reply);
  } else if (strcmp(command, "get flood.channel.data") == 0) {
    formatFloodChannelData(reply);
  } else if (commandFamilyMatches(command, "set flood.channel.data.hops")) {
    setFloodChannelDataHops(
        command + strlen("set flood.channel.data.hops"), reply);
  } else if (commandFamilyMatches(command, "set flood.channel.data")) {
    setFloodChannelData(command + strlen("set flood.channel.data"), reply);
  } else
#endif
  if (commandFamilyMatches(command, "get flood.channel.scope.require")) {
    formatFloodChannelScopeRequirements(
        mesh::cli::floodCommandArguments(command, "get flood.channel.scope.require"), reply);
  } else if (commandFamilyMatches(command, "set flood.channel.scope.require")) {
    setFloodChannelScopeRequirement(
        mesh::cli::floodCommandArguments(command, "set flood.channel.scope.require"), reply);
  } else if (commandFamilyMatches(command, "del flood.channel.scope.require")) {
    deleteFloodChannelScopeRequirement(
        mesh::cli::floodCommandArguments(command, "del flood.channel.scope.require"), reply);
  } else if (commandFamilyMatches(command, "get flood.channel.scope")) {
    formatFloodChannelScopes(mesh::cli::floodCommandArguments(command, "get flood.channel.scope"), reply);
  } else if (commandFamilyMatches(command, "set flood.channel.scope")) {
    setFloodChannelScope(mesh::cli::floodCommandArguments(command, "set flood.channel.scope"), reply);
  } else if (commandFamilyMatches(command, "del flood.channel.scope")) {
    deleteFloodChannelScope(mesh::cli::floodCommandArguments(command, "del flood.channel.scope"), reply);
  } else if (commandFamilyMatches(command, "get flood.filter.blacklist")) {
    formatFloodPacketFilterBlacklist(
        mesh::cli::floodCommandArguments(command, "get flood.filter.blacklist"), reply);
  } else if (commandFamilyMatches(command, "set flood.filter.blacklist")) {
    setFloodPacketFilterBlacklist(
        mesh::cli::floodCommandArguments(command, "set flood.filter.blacklist"), reply);
  } else if (commandFamilyMatches(command, "del flood.filter.blacklist")) {
    deleteFloodPacketFilterBlacklist(
        mesh::cli::floodCommandArguments(command, "del flood.filter.blacklist"), reply);
  } else if (flood_rule_activity.handleGet(command, reply, 157, getRTCClock()->getCurrentTime(),
             flood_packet_filter_slots, MESH_ENABLE_FLOOD_RULE_ENGINE != 0,
             [this](unsigned slot) { return flood_packet_filters[slot].active; })) {
    return;
  } else if (commandFamilyMatches(command, "get flood.filter")) {
    formatFloodPacketFilters(command + strlen("get flood.filter"), reply);
  } else if (commandFamilyMatches(command, "set flood.filter")) {
    setFloodPacketFilter(command + strlen("set flood.filter"), reply, false);
  } else if (commandFamilyMatches(command, "del flood.filter")) {
    deleteFloodPacketFilter(command + strlen("del flood.filter"), reply);
#if MESH_ENABLE_FLOOD_RULE_ENGINE
  } else if (commandFamilyMatches(command, "get fr")) {
    formatFloodPacketFilters(command + strlen("get fr"), reply, true);
  } else if (commandFamilyMatches(command, "set fr")) {
    setFloodPacketFilter(command + strlen("set fr"), reply, true);
  } else if (commandFamilyMatches(command, "del fr")) {
    deleteFloodPacketFilter(command + strlen("del fr"), reply);
  } else if (commandFamilyMatches(command, "get flood.rule")) {
    formatFloodPacketFilters(mesh::cli::floodCommandArguments(command, "get flood.rule"), reply);
  } else if (commandFamilyMatches(command, "set flood.rule")) {
    setFloodPacketFilter(mesh::cli::floodCommandArguments(command, "set flood.rule"), reply, true);
  } else if (commandFamilyMatches(command, "del flood.rule")) {
    deleteFloodPacketFilter(mesh::cli::floodCommandArguments(command, "del flood.rule"), reply);
#endif
  }
#if MESH_ENABLE_FLOOD_GROUP_MODERATION
  else if (commandFamilyMatches(command, "get flood.moderation")) {
    formatFloodGroupModeration(mesh::cli::floodCommandArguments(command, "get flood.moderation"), reply);
  } else if (commandFamilyMatches(command, "set flood.moderation")) {
    setFloodGroupModeration(mesh::cli::floodCommandArguments(command, "set flood.moderation"), reply);
  } else if (commandFamilyMatches(command, "del flood.moderation")) {
    deleteFloodGroupModeration(mesh::cli::floodCommandArguments(command, "del flood.moderation"), reply);
  }
#endif
#if MESH_ENABLE_CLOCK_SYNC
  else if (commandFamilyMatches(command, "get clock.sync.status")) {
    formatClockSyncStatus(command + strlen("get clock.sync.status"), reply, 160);
  } else if (strcmp(command, "get clock.sync") == 0) {
    formatClockSyncStatus("", reply, 160);
  } else if (strcmp(command, "get clock.sync.mesh") == 0) {
    if (clock_sync_mesh_enabled
        && clock_sync_mesh_suppressed_by != CLOCK_SYNC_MESH_SUPPRESS_NONE) {
      sprintf(reply, "> on (suppressed by %s until reboot)",
              clockSyncMeshSuppressionName(clock_sync_mesh_suppressed_by));
    } else {
      sprintf(reply, "> %s", clock_sync_mesh_enabled ? "on" : "off");
    }
  } else if (strcmp(command, "get clock.sync.mesh.edge") == 0) {
    sprintf(reply, "> %s", clock_sync_mesh_edge_enabled ? "on" : "off");
  } else if (strcmp(command, "get clock.sync.internet") == 0) {
#ifdef WITH_MQTT_BRIDGE
    sprintf(reply, "> %s", clock_sync_internet_enabled ? "on" : "off");
#else
    sprintf(reply, "> %s (unavailable on this build)", clock_sync_internet_enabled ? "on" : "off");
#endif
  } else if (strcmp(command, "get clock.sync.drift") == 0) {
    sprintf(reply, "> %lu", (unsigned long)clock_sync_drift_seconds);
  } else if (strcmp(command, "get clock.sync.samples") == 0) {
    sprintf(reply, "> %u", (unsigned int)clock_sync_required_samples);
  } else if (strcmp(command, "clock.sync.mesh now") == 0) {
    if (!clock_sync_mesh_enabled) {
      strcpy(reply, "Err - mesh clock sync is off");
    } else if (clock_sync_mesh_suppressed_by != CLOCK_SYNC_MESH_SUPPRESS_NONE) {
      sprintf(reply, "Err - mesh sync suppressed by %s until reboot",
              clockSyncMeshSuppressionName(clock_sync_mesh_suppressed_by));
    } else {
      resetClockSyncAttempt();
      clock_sync_force_mesh_pending = true;
      clock_sync_next_attempt_uptime = uptime_millis;
      strcpy(reply, "OK - mesh clock sync queued");
    }
  } else if (strncmp(command, "set clock.sync.mesh ", 20) == 0) {
    const char* value = command + 20;
    bool enabled;
    if (strcmp(value, "on") == 0) enabled = true;
    else if (strcmp(value, "off") == 0) enabled = false;
    else {
      strcpy(reply, "Err - usage: set clock.sync.mesh <on|off>");
      return;
    }
    bool previous = clock_sync_mesh_enabled;
    clock_sync_mesh_enabled = enabled;
    if (!saveClockSyncPrefs()) {
      clock_sync_mesh_enabled = previous;
      strcpy(reply, "Err - unable to save clock sync settings");
    } else {
      if (enabled && !previous) memset(clock_sync_samples, 0, sizeof(clock_sync_samples));
      resetClockSyncAttempt();
      if (enabled && clock_sync_mesh_suppressed_by != CLOCK_SYNC_MESH_SUPPRESS_NONE) {
        sprintf(reply, "OK - enabled; suppressed by %s until reboot",
                clockSyncMeshSuppressionName(clock_sync_mesh_suppressed_by));
      } else {
        strcpy(reply, enabled ? "OK - mesh clock sync enabled" : "OK - mesh clock sync disabled");
      }
    }
  } else if (strncmp(command, "set clock.sync.mesh.edge ", 25) == 0) {
    const char* value = command + 25;
    bool enabled;
    if (strcmp(value, "on") == 0) enabled = true;
    else if (strcmp(value, "off") == 0) enabled = false;
    else {
      strcpy(reply, "Err - usage: set clock.sync.mesh.edge <on|off>");
      return;
    }
    bool previous = clock_sync_mesh_edge_enabled;
    clock_sync_mesh_edge_enabled = enabled;
    if (!saveClockSyncPrefs()) {
      clock_sync_mesh_edge_enabled = previous;
      strcpy(reply, "Err - unable to save clock sync settings");
    } else {
      if (enabled != previous) memset(clock_sync_samples, 0, sizeof(clock_sync_samples));
      resetClockSyncAttempt();
      strcpy(reply, enabled ? "OK - edge clock sync enabled" : "OK - edge clock sync disabled");
    }
  } else if (strncmp(command, "set clock.sync.internet ", 24) == 0) {
    const char* value = command + 24;
    bool enabled;
    if (strcmp(value, "on") == 0) enabled = true;
    else if (strcmp(value, "off") == 0) enabled = false;
    else {
      strcpy(reply, "Err - usage: set clock.sync.internet <on|off>");
      return;
    }
    bool previous = clock_sync_internet_enabled;
    clock_sync_internet_enabled = enabled;
    if (!saveClockSyncPrefs()) {
      clock_sync_internet_enabled = previous;
      strcpy(reply, "Err - unable to save clock sync settings");
    } else {
      resetClockSyncAttempt();
#ifdef WITH_MQTT_BRIDGE
      strcpy(reply, enabled ? "OK - internet clock sync enabled" : "OK - internet clock sync disabled");
#else
      strcpy(reply, enabled ? "OK - enabled (internet unavailable on this build)" : "OK - internet clock sync disabled");
#endif
    }
  } else if (strncmp(command, "set clock.sync.drift ", 21) == 0) {
    uint32_t drift = 0;
    if (!parseFloodModerationUnsigned(command + 21, CLOCK_SYNC_DRIFT_MAX_SECONDS, drift)
        || drift < CLOCK_SYNC_DRIFT_MIN_SECONDS) {
      strcpy(reply, "Err - drift must be 30-86400 seconds");
    } else {
      uint32_t previous = clock_sync_drift_seconds;
      clock_sync_drift_seconds = drift;
      if (!saveClockSyncPrefs()) {
        clock_sync_drift_seconds = previous;
        strcpy(reply, "Err - unable to save clock sync settings");
      } else {
        resetClockSyncAttempt();
        sprintf(reply, "OK - clock drift threshold %lu seconds", (unsigned long)drift);
      }
    }
  } else if (strncmp(command, "set clock.sync.samples ", 23) == 0) {
    uint32_t required = 0;
    if (!parseFloodModerationUnsigned(command + 23, CLOCK_SYNC_REQUIRED_SAMPLES_MAX, required)
        || required < CLOCK_SYNC_REQUIRED_SAMPLES_MIN) {
      strcpy(reply, "Err - samples must be 3-16");
    } else {
      uint8_t previous = clock_sync_required_samples;
      clock_sync_required_samples = (uint8_t)required;
      if (!saveClockSyncPrefs()) {
        clock_sync_required_samples = previous;
        strcpy(reply, "Err - unable to save clock sync settings");
      } else {
        resetClockSyncAttempt();
        sprintf(reply, "OK - clock sync requires %u samples", (unsigned int)required);
      }
    }
  }
#endif
  else if (memcmp(command, "setperm ", 8) == 0) {   // format:  setperm {pubkey-hex} {permissions-int8}
    char* hex = &command[8];
    char* sp = strchr(hex, ' ');   // look for separator char
    if (sp == NULL) {
      strcpy(reply, "Err - bad params");
    } else {
      size_t hex_len = (size_t)(sp - hex);
      *sp++ = 0;   // replace space with null terminator

      uint8_t pubkey[PUB_KEY_SIZE];
      if (hex_len > 0 && hex_len <= PUB_KEY_SIZE * 2 && (hex_len & 1) == 0
          && mesh::Utils::fromHex(pubkey, (int)(hex_len / 2), hex)) {
        uint32_t perms;
        if (!mesh::cli::parseUnsignedIntegerStrict(sp, perms) || perms > UINT8_MAX) {
          strcpy(reply, MESH_CLI_REPLY_TEXT("Err - permissions must be 0-255", "Err - permissions: 0-255"));
        } else if (acl.applyPermissions(self_id, pubkey, (int)(hex_len / 2), static_cast<uint8_t>(perms))) {
          mesh::scheduleLazyPersistenceMutation(
              dirty_contacts_expiry, contacts_save_failures,
              futureMillis(LAZY_CONTACTS_WRITE_DELAY));
          strcpy(reply, "OK");
        } else {
          strcpy(reply, "Err - invalid params");
        }
      } else {
        strcpy(reply, "Err - bad pubkey");
      }
    }
  } else if (sender_timestamp == 0 && sender == NULL
      && (strcmp(command, "get recent.repeater") == 0 || strcmp(command, "get recent.repeaters") == 0)) {
    printRecentRepeatersSerial();
    reply_start[0] = 0;
  } else if (mesh::cli::handleACLGet(acl, command, reply, 160 - 3,
                                    sender_timestamp == 0)) {
    // The page fits one LoRa reply, including an optional CLI prefix.
  } else if (sender_timestamp == 0 && strcmp(command, "get acl") == 0) {
#if defined(WITH_WEBCONFIG) || defined(ETHERNET_ENABLED)
    if (_command_output) {
      _local_cli_output.startRows(*_command_output,
          [](void* context, size_t& row, char* out, size_t capacity) -> size_t {
            auto& owner = *static_cast<MyMesh*>(context);
            while (row < static_cast<size_t>(owner.acl.getNumClients())) {
              auto* client = owner.acl.getClientByIdx(row++);
              if (!client->permissions) continue;
              char key[PUB_KEY_SIZE * 2 + 1];
              mesh::Utils::toHex(key, client->id.pub_key, PUB_KEY_SIZE);
              return snprintf(out, capacity, "%02X %s\r\n", client->permissions, key);
            }
            return 0;
          }, this, "ACL:\r\n");
      reply[0] = 0;
      return;
    }
#endif
    printAclSerial();
    reply[0] = 0;
  } else if (handleClientPathCommand(sender, command, reply)) {
    return;
  } else if (strncmp(command, "send text.flood ", 16) == 0) {
    char* text = trimSpaces(command + 16);
    if (*text == 0) {
      strcpy(reply, MESH_CLI_REPLY_TEXT("Err - usage: send text.flood <message>", "Err - send text.flood <message>"));
    } else if (sendRepeatersFloodText(text)) {
      strcpy(reply, "OK");
    } else {
      strcpy(reply, "Err - unable to create packet");
    }
  } else if (strcmp(command, "get battery.alert") == 0) {
    sprintf(reply, "> %s", _prefs.battery_alert_enabled ? "on" : "off");
  } else if (strcmp(command, "get battery.alert.region") == 0) {
    sprintf(reply, "> %s", _prefs.battery_alert_region[0]
            ? _prefs.battery_alert_region : "<unset>");
  } else if (strcmp(command, "get battery.alert.low") == 0) {
    sprintf(reply, "> %u", (uint32_t)_prefs.battery_alert_low_percent);
  } else if (strcmp(command, "get battery.alert.critical") == 0) {
    sprintf(reply, "> %u", (uint32_t)_prefs.battery_alert_critical_percent);
  } else if (strcmp(command, "get rx.watchdog") == 0) {
    snprintf(reply, 160, "> %s; rx.watchdog=%s%s",
             radio_timing.watchdogMillis(_prefs.rx_watchdog_enabled) ? "on" : "off",
             radio_timing.watchdogLabel(_prefs.rx_watchdog_enabled),
             radio_timing.isTemporary() ? " (tempradio)" : "");
  } else if (strncmp(command, "set rx.watchdog ", 16) == 0) {
    const char* value = command + 16;
    if (strcmp(value, "on") == 0) {
      _prefs.rx_watchdog_enabled = 1;
      rx_inactivity_watchdog.reset();
      savePrefs();
      snprintf(reply, 160, "OK - saved on; rx.watchdog=%s",
               radio_timing.watchdogLabel(_prefs.rx_watchdog_enabled));
    } else if (strcmp(value, "off") == 0) {
      _prefs.rx_watchdog_enabled = 0;
      rx_inactivity_watchdog.reset();
      savePrefs();
      snprintf(reply, 160, "OK - saved off; rx.watchdog=%s",
               radio_timing.watchdogLabel(_prefs.rx_watchdog_enabled));
    } else {
      strcpy(reply, MESH_CLI_REPLY_TEXT("Err - usage: set rx.watchdog <on|off>", "Err - set rx.watchdog <on|off>"));
    }
  } else if (strncmp(command, "set battery.alert ", 18) == 0) {
    const char* value = command + 18;
    if (strncmp(value, "on", 2) == 0 && (value[2] == 0 || value[2] == ' ')) {
      const char* region_name = skipLocalSpaces(value + 2);
      const RegionEntry* region = NULL;
      bool ambiguous = false;

      if (*region_name) {
        if (strchr(region_name, ' ') != NULL) {
          strcpy(reply, MESH_CLI_REPLY_TEXT("Err - region names cannot contain spaces", "Err - region name: no spaces"));
          return;
        }
        region = region_map.findByName(region_name);
        if (region == NULL || region->isWildcard()) {
          strcpy(reply, MESH_CLI_REPLY_TEXT("Err - unknown or invalid alert region", "Err - invalid alert region"));
          return;
        }
      } else {
        region = findNarrowestBatteryAlertRegion(ambiguous);
        if (region == NULL) {
          strcpy(reply, MESH_CLI_REPLY_TEXT("Err - define a usable region before enabling battery alerts", "Err - battery alerts need usable region"));
          return;
        }
        if (ambiguous) {
          strcpy(reply, MESH_CLI_REPLY_TEXT("Err - multiple narrowest regions; specify one", "Err - choose a narrowest region"));
          return;
        }
      }

      TransportKey region_scope;
      if (!getBatteryAlertScopeForRegion(*region, region_scope)) {
        strcpy(reply, "Err - alert region has no usable transport key");
        return;
      }

      StrHelper::strncpy(_prefs.battery_alert_region, region->name,
                         sizeof(_prefs.battery_alert_region));
      _prefs.battery_alert_enabled = 1;
      next_battery_alert_check = 0;
      savePrefs();
      sprintf(reply, "OK - battery alerts scoped to %s", _prefs.battery_alert_region);
    } else if (strcmp(value, "off") == 0) {
      _prefs.battery_alert_enabled = 0;
      next_battery_alert_check = 0;
      savePrefs();
      strcpy(reply, "OK");
    } else {
      strcpy(reply, MESH_CLI_REPLY_TEXT("Err - usage: set battery.alert <on [region]|off>", "Err - set battery.alert <on [region]|off>"));
    }
  } else if (strncmp(command, "set battery.alert.low ", 22) == 0) {
    uint8_t percent;
    if (!parseBatteryAlertPercent(command + 22, 1, 100, percent)) {
      strcpy(reply, MESH_CLI_REPLY_TEXT("Err - usage: set battery.alert.low <1-100>", "Err - set battery.alert.low <1-100>"));
    } else if (percent <= _prefs.battery_alert_critical_percent) {
      strcpy(reply, MESH_CLI_REPLY_TEXT("Err - low must be greater than critical", "Err - low must exceed critical"));
    } else {
      _prefs.battery_alert_low_percent = percent;
      next_battery_alert_check = 0;
      savePrefs();
      strcpy(reply, "OK");
    }
  } else if (strncmp(command, "set battery.alert.critical ", 27) == 0) {
    uint8_t percent;
    if (!parseBatteryAlertPercent(command + 27, 0, 99, percent)) {
      strcpy(reply, MESH_CLI_REPLY_TEXT("Err - usage: set battery.alert.critical <0-99>", "Err - set battery.alert.critical <0-99>"));
    } else if (percent >= _prefs.battery_alert_low_percent) {
      strcpy(reply, MESH_CLI_REPLY_TEXT("Err - critical must be less than low", "Err - critical must be below low"));
    } else {
      _prefs.battery_alert_critical_percent = percent;
      next_battery_alert_check = 0;
      savePrefs();
      strcpy(reply, "OK");
    }
  } else if (discover_neighbors_match !=
             mesh::cli::NoArgCommandMatch::NoMatch) {
    if (discover_neighbors_match ==
        mesh::cli::NoArgCommandMatch::HasArguments) {
      strcpy(reply, "Err - discover.neighbors has no options");
    } else {
      sendNodeDiscoverReq();
      strcpy(reply, "OK - Discover sent");
    }
#if defined(WITH_MQTT_NEIGHBORS)
  } else if (memcmp(command, "discover.scopes", 15) == 0) {
    const char* sub = command + 15;
    while (*sub == ' ') sub++;
    if (*sub != 0) {
      strcpy(reply, "Err - discover.scopes has no options");
    } else if (pending_discover_tag != 0 &&
               !millisHasNowPassed(pending_discover_until) &&
               !neighbor_discover_active) {
      // A zero-hop table refresh is already collecting; queue the scope pass
      // behind it (as a manual, non-periodic request) rather than starting a
      // second refresh.
      if (!neighborDiscoverReady(reply)) {
        // reply already set by neighborDiscoverReady
      } else {
        neighbor_table_refresh_active = true;
        neighbor_table_refresh_periodic = false;
        long remaining_ms = (long)(pending_discover_until - futureMillis(0));
        unsigned remaining_secs = remaining_ms > 0
          ? (unsigned)(((unsigned long)remaining_ms + 999UL) / 1000UL) : 0;
        sprintf(reply, "OK - scopes queued (%us discovery remaining)", remaining_secs);
        MESH_DEBUG_PRINTLN("Neighbor scopes queued behind active discovery (%us remaining)", remaining_secs);
      }
    } else if (!startNeighborDiscover(reply, false)) {
      // reply already set by startNeighborDiscover
    }
#elif defined(WITH_MQTT_BRIDGE)
  } else if (memcmp(command, "discover.scopes", 15) == 0) {
    strcpy(reply, "Err - neighbors not enabled in this build");
#endif
  } else{
    _cli.handleCommand(sender_timestamp, command, reply, sender);
#if defined(WITH_WEBCONFIG) || defined(ETHERNET_ENABLED)
    if (_command_output && _local_cli_output.owns(*_command_output)) reply[0] = 0;
#endif
#if MESH_USB_CONSOLE_COOPERATIVE && MESH_ENABLE_PACKET_FILE_LOGGING
    if (sender_timestamp == 0 && serial_log_eof_pending
        && strcmp(reply, "   EOF") == 0) reply[0] = 0;
#endif
  }
}

#ifndef BATT_FWD_CHECK_INTERVAL_MS
  #define BATT_FWD_CHECK_INTERVAL_MS  30000   // how often battery is sampled
#endif
#ifndef BATT_FWD_CONFIRM_COUNT
  #define BATT_FWD_CONFIRM_COUNT      3       // consecutive readings needed before switching state
#endif
#define BATT_FWD_MIN_MV   1000
#define BATT_FWD_MAX_MV   30000

void MyMesh::checkBattForwarding() {
  if (!isBattFwdEnabled()) {
    batt_fwd_suspended = false;
    batt_fwd_count = 0;
    return;
  }

  uint16_t mv = board.getBattMilliVolts();
  if (mv == 0) {   // no valid reading (board can't measure) - never suspend on that
    batt_fwd_count = 0;
    return;
  }

  // Hysteresis: suspend below suspend_mv, resume at/above resume_mv.
  // Require several consecutive readings so TX voltage sag / ADC noise doesn't toggle the state.
  bool want_change = batt_fwd_suspended ? (mv >= _prefs.batt_fwd_resume_mv)
                                        : (mv <  _prefs.batt_fwd_suspend_mv);
  if (!want_change) {
    batt_fwd_count = 0;
    return;
  }
  if (++batt_fwd_count < BATT_FWD_CONFIRM_COUNT) return;

  batt_fwd_count = 0;
  batt_fwd_suspended = !batt_fwd_suspended;
  MESH_DEBUG_PRINTLN("Battery %u mV: forwarding %s", (unsigned)mv, batt_fwd_suspended ? "SUSPENDED" : "RESUMED");
}

void MyMesh::handleBatteryCmd(const char* args, char* reply) {
  while (*args == ' ') args++;

  if (*args == 0) {   // 'batcontrol' -> status
    uint16_t mv = board.getBattMilliVolts();
    if (!isBattFwdEnabled()) {
      sprintf(reply, "batt:%u mV, fwd control: off", (unsigned)mv);
    } else {
      sprintf(reply, "batt:%u mV, fwd:%s (suspend <%u, resume >=%u mV)%s",
              (unsigned)mv,
              batt_fwd_suspended ? "SUSPENDED" : "on",
              (unsigned)_prefs.batt_fwd_suspend_mv,
              (unsigned)_prefs.batt_fwd_resume_mv,
              _prefs.disable_fwd ? ", repeat off" : "");
#if MESH_ENABLE_EMERGENCY_POWER
      if (_prefs.batt_hibernate_mv)
        sprintf(reply + strlen(reply), ", hibernate <%u mV", unsigned(_prefs.batt_hibernate_mv));
#endif
    }
    return;
  }

  long hibernate = 0;
  auto saveLimits = [&](uint16_t suspend, uint16_t resume) {
    const uint16_t old_hibernate = _prefs.batt_hibernate_mv;
    _prefs.batt_hibernate_mv = uint16_t(hibernate);
    const uint16_t old_suspend = _prefs.batt_fwd_suspend_mv;
    const uint16_t old_resume = _prefs.batt_fwd_resume_mv;
    _prefs.batt_fwd_suspend_mv = suspend;
    _prefs.batt_fwd_resume_mv = resume;
    if (_cli.saveCommonPrefs()) {
#if MESH_ENABLE_EMERGENCY_POWER
      _cli.resetBatteryHibernate();
#endif
      return true;
    }
    _prefs.batt_hibernate_mv = old_hibernate;
    _prefs.batt_fwd_suspend_mv = old_suspend;
    _prefs.batt_fwd_resume_mv = old_resume;
    strcpy(reply, "Err - save unconfirmed, reboot may differ");
    return false;
  };

  if (strcmp(args, "off") == 0) {
    if (!saveLimits(0, 0)) return;
    batt_fwd_suspended = false;
    batt_fwd_count = 0;
    strcpy(reply, "OK - battery fwd control off");
    return;
  }

  // 'batcontrol [<hibernate-mV>] <suspend-mV> <resume-mV>'
  char* ep;
  long susp = strtol(args, &ep, 10);
  bool ok = ep != args && *ep == ' ';
  const char* sp = ep;
  long res = ok ? strtol(sp, &ep, 10) : 0;
  ok = ok && ep != sp;
#if MESH_ENABLE_EMERGENCY_POWER
  if (ok && *ep == ' ') {
    while (*ep == ' ') ++ep;
    if (*ep) {
      hibernate = susp;
      susp = res;
      sp = ep;
      res = strtol(sp, &ep, 10);
      ok = ep != sp && hibernate >= BATT_FWD_MIN_MV && hibernate < susp;
      if (!board.supportsEmergencySleep()) {
        strcpy(reply, "Err - hibernate unsupported");
        return;
      }
    }
  }
#endif
  while (ok && *ep == ' ') ep++;
  if (!ok || *ep != 0) {
#if MESH_ENABLE_EMERGENCY_POWER
    strcpy(reply, "Err - batcontrol [off | [hibernate-mV] suspend-mV resume-mV] in increasing order");
#else
    strcpy(reply, "Err - usage: batcontrol [off | <suspend-mV> <resume-mV>]");
#endif
    return;
  }
  if (susp < BATT_FWD_MIN_MV || res > BATT_FWD_MAX_MV) {
    sprintf(reply, "Err - range %d-%d mV", BATT_FWD_MIN_MV, BATT_FWD_MAX_MV);
    return;
  }
  if (res <= susp) {
    strcpy(reply, "Err - resume-mV must be > suspend-mV");
    return;
  }

  if (!saveLimits(uint16_t(susp), uint16_t(res))) return;

  // Apply immediately based on current reading (user-initiated, no debounce)
  uint16_t mv = board.getBattMilliVolts();
  batt_fwd_count = 0;
  batt_fwd_suspended = (mv > 0 && mv < _prefs.batt_fwd_suspend_mv);
  next_batt_check = futureMillis(BATT_FWD_CHECK_INTERVAL_MS);

  sprintf(reply, "OK - suspend <%u, resume >=%u mV (now %u mV, fwd:%s)",
          (unsigned)_prefs.batt_fwd_suspend_mv, (unsigned)_prefs.batt_fwd_resume_mv,
          (unsigned)mv, batt_fwd_suspended ? "SUSPENDED" : "on");
  if (hibernate) sprintf(reply + strlen(reply), ", hibernate <%ld mV", hibernate);
}

void MyMesh::loop() {
#if defined(NETWORK_PREFER_ETHERNET)
  serviceInfrastructureLan();
#endif
#if MESH_WARM_RX_REFRESH
  if (_radio && _radio->serviceAGCMaintenanceFastLane()) return;
#endif
#if MESH_ENABLE_DIRECT_OTA_ADMIN
  direct_ota_admin.service(*this, millis());
#endif
#if defined(WITH_WEBCONFIG) || defined(ETHERNET_ENABLED)
  _local_cli_output.service();
#endif
#ifdef WITH_MQTT_BRIDGE
  if (mqtt_bridge) mqtt_bridge->servicePendingClockCorrection();
#if MESH_ENABLE_FHSS
  if (!hop_ntp_seen && managementNtpSynced()) {
    hop_ntp_seen = true;
    hop_clock = HopClock::MQTT;
  }
#endif
#endif
  // Check radio FIRST to ensure we don't miss incoming packets
  // MQTT processing runs in a separate FreeRTOS task on Core 0, so we don't call bridge.loop() here
#if PACKET_FILTER
  _filter.loop(*_fs);
#endif
  mesh::Mesh::loop();
#if MESH_WARM_RX_REFRESH
  if (_radio && _radio->isAGCMaintenanceActive()) return;
#endif
#if defined(MESHCORE_HAS_COLOR_DISPLAY)
  if (!mesh::morseTimingActive(_radio)) {
    mesh::ui::refreshDisplayNightLocation(sensors, getRTCClock()->getCurrentTime(), millis());
  }
#endif
#if MESH_USB_CONSOLE_COOPERATIVE
  servicePendingSerialOutput();
#endif
  _cli.loop();
#if MESH_ENABLE_MESHTEXT_REPEATER
  serviceMeshtextRelay();
#endif
  serviceRadioReplyDeadline();
  processDeferredCliCommand();
#if MESH_ENABLE_FLEET_CONTROL
  if (_cli.fleetChannel()) {
    _cli.fleetChannel()->service(*this, _cli.radioProfiles(), _prefs.node_name,
        [this](uint32_t sequence, char* command, char* reply) {
          if (region_load_active) {
            strcpy(reply, "Err - region load active; retry later"); return;
          }
          // Signature and a strict command allowlist are checked before this
          // dispatch. Fleet capability never grants unrestricted admin CLI.
          handleCommand(sequence, nullptr, command, reply);
        });
  }
#endif
  servicePostMeshLoop();
#if defined(ENABLE_OTA) && OTA_DYNAMIC_CONTEXT
  mesh::ota::ota_service_temp_radio_context(isAnyTempRadioActive());
#endif
}

#if MESH_ENABLE_TELEMETRY_HISTORY
#if MESH_ENABLE_TELEMETRY_GPS_HISTORY
uint8_t MyMesh::resizeTelemetryGpsDays(uint8_t requested_days) {
  size_t free_bytes = telemetryFreeHeapBytes();
  const size_t allocation_budget = free_bytes > TELEMETRY_GPS_HEAP_RESERVE_BYTES
      ? free_bytes - TELEMETRY_GPS_HEAP_RESERVE_BYTES : 0;
  uint8_t actual_days = telemetry_history.resizeGpsDays(
      requested_days, allocation_budget);

  free_bytes = telemetryFreeHeapBytes();
  while (actual_days > mesh::TelemetryHistory::GPS_DEFAULT_RETENTION_DAYS
         && free_bytes < TELEMETRY_GPS_HEAP_RESERVE_BYTES) {
    const size_t deficit = TELEMETRY_GPS_HEAP_RESERVE_BYTES - free_bytes;
    size_t days_to_release =
        (deficit + mesh::TelemetryHistory::GPS_HEAP_BYTES_PER_DAY - 1U)
        / mesh::TelemetryHistory::GPS_HEAP_BYTES_PER_DAY;
    if (days_to_release == 0) days_to_release = 1;
    const uint8_t target_days = days_to_release
            < actual_days - mesh::TelemetryHistory::GPS_DEFAULT_RETENTION_DAYS
        ? (uint8_t)(actual_days - days_to_release)
        : mesh::TelemetryHistory::GPS_DEFAULT_RETENTION_DAYS;
    const uint8_t reduced_days = telemetry_history.resizeGpsDays(target_days, 0);
    if (reduced_days >= actual_days) {
      actual_days = telemetry_history.resizeGpsDays(
          mesh::TelemetryHistory::GPS_DEFAULT_RETENTION_DAYS, 0);
    } else {
      actual_days = reduced_days;
    }
    free_bytes = telemetryFreeHeapBytes();
  }
  return actual_days;
}
#endif

uint8_t MyMesh::availableTelemetryHistoryTxTypes() const {
  uint8_t available = 0;
  if (telemetry_history.voltageSampleCount() != 0)
    available |= TELEMETRY_HISTORY_TX_TEMPERATURE | TELEMETRY_HISTORY_TX_VOLTAGE;
  if (external_voltage_history.populatedChannelCount() != 0)
    available |= TELEMETRY_HISTORY_TX_EXTERNAL_VOLTAGE;
  if (noise_floor_history.sampleCount(0) != 0)
    available |= TELEMETRY_HISTORY_TX_NOISE;
  if (isDualRadioActive() && noise_floor_history.sampleCount(1) != 0)
    available |= TELEMETRY_HISTORY_TX_NOISE2;
  return available & telemetry_history_tx_types;
}

void MyMesh::finishTelemetryHistoryTxBatch(uint64_t now) {
  if (telemetry_history_tx_manual) {
    telemetry_history_next_tx_uptime = telemetry_history_tx_resume_uptime;
    telemetry_history_tx_manual = false;
    telemetry_history_tx_resume_uptime = 0;
  } else {
    telemetry_history_next_tx_uptime = telemetry_history_tx_enabled
        ? now + (uint64_t)telemetry_history_tx_interval_days
            * 24ULL * 60ULL * 60ULL * 1000ULL
        : 0;
  }
}

bool MyMesh::handleTelemetryHistoryTxTypesCommand(char* command, char* reply,
                                                  bool permitted) {
  const bool get = strncmp(command, "get telemetry.tx.", 17) == 0;
  const bool set = strncmp(command, "set telemetry.tx.", 17) == 0;
  if (!get && !set) return false;
  if (!permitted) { strcpy(reply, "Err - not permitted"); return true; }

  static const char* const names[] = {
      "temp", "volt", "volt.i2c", "noise", "noise2", "types"};
  char* key = command + 17;
  char* value = strchr(key, ' ');
  const size_t length = value ? (size_t)(value - key) : strlen(key);
  unsigned index = 0;
  while (index < sizeof(names) / sizeof(names[0])
      && (strlen(names[index]) != length || memcmp(key, names[index], length))) ++index;
  if (index == sizeof(names) / sizeof(names[0])) {
    strcpy(reply, "Err - unknown telemetry packet type");
    return true;
  }
  const uint8_t bit = index == 5 ? TELEMETRY_HISTORY_TX_ALL_TYPES : uint8_t(1U << index);
  if (get && value) { strcpy(reply, "Err - unexpected arguments"); return true; }
  if (set) {
    value = value ? trimSpaces(value) : NULL;
    if (!value || (strcmp(value, "on") && strcmp(value, "off"))) {
      strcpy(reply, "Err - use on or off");
      return true;
    }
  }
  if (!telemetry_history_tx_prefs_healthy) {
    strcpy(reply, "Err - telemetry.tx prefs unavailable");
    return true;
  }
  if (get) {
    if (index == 5) {
      snprintf(reply, 160, "> temp=%s volt=%s volt.i2c=%s noise=%s noise2=%s",
          telemetry_history_tx_types & TELEMETRY_HISTORY_TX_TEMPERATURE ? "on" : "off",
          telemetry_history_tx_types & TELEMETRY_HISTORY_TX_VOLTAGE ? "on" : "off",
          telemetry_history_tx_types & TELEMETRY_HISTORY_TX_EXTERNAL_VOLTAGE ? "on" : "off",
          telemetry_history_tx_types & TELEMETRY_HISTORY_TX_NOISE ? "on" : "off",
          telemetry_history_tx_types & TELEMETRY_HISTORY_TX_NOISE2 ? "on" : "off");
    } else {
      snprintf(reply, 160, "> %s", telemetry_history_tx_types & bit ? "on" : "off");
    }
    return true;
  }
  const uint8_t previous = telemetry_history_tx_types;
  telemetry_history_tx_types = !strcmp(value, "on") ? previous | bit : previous & ~bit;
  if (telemetry_history_tx_types != previous && !saveTelemetryHistoryTxPrefs()) {
    telemetry_history_tx_types = previous;
    strcpy(reply, "Err - unable to save telemetry.tx types");
    return true;
  }
  // Already admitted radio packets belong to the TX queue. Only future batch
  // work can be cancelled, and newly enabled types join the next batch.
  const uint8_t pending = telemetry_history_tx_pending;
  telemetry_history_tx_pending &= telemetry_history_tx_types;
  if (!(telemetry_history_tx_types & TELEMETRY_HISTORY_TX_EXTERNAL_VOLTAGE)) {
    telemetry_history_tx_external_channel = 0;
    telemetry_history_tx_external_chunk = 0;
  }
  if (pending && !telemetry_history_tx_pending)
    finishTelemetryHistoryTxBatch(uptime_millis + uptimeDeltaMillis(millis(), last_millis));
  snprintf(reply, 160, "OK - telemetry.tx.%s=%s", names[index], value);
  return true;
}

static bool recoverTelemetryHistoryTxPrefs(FILESYSTEM* fs) {
  if (fs == NULL) return false;
#if defined(ESP32_PLATFORM) || defined(RP2040_PLATFORM)
  return mesh::ContactFileTransaction::recover(
      fs, TELEMETRY_HISTORY_TX_PREFS_FILE, mesh::filePresence<FILESYSTEM>);
#else
  return true;
#endif
}

static bool readTelemetryHistoryTxPrefsImage(FILESYSTEM* fs,
                                            uint8_t image[7 + MAX_PATH_SIZE],
                                            size_t& size) {
  File file = openFloodSettingsRead(fs, TELEMETRY_HISTORY_TX_PREFS_FILE);
  if (!file) return false;
  size = file.size();
  const bool complete = (size == 6 || size == 7 || size == 7 + MAX_PATH_SIZE)
      && file.read(image, size) == size;
  file.close();
  if (!complete) return false;
  const bool legacy = size == 7 + MAX_PATH_SIZE && !memcmp(image, "THT2", 4);
  const bool previous = size == 6 && !memcmp(image, "THT3", 4);
  const bool selective = size == 7 && !memcmp(image, "THT4", 4);
  if ((!legacy && !previous && !selective) || image[4] > 1
      || (selective && (image[6] & ~TELEMETRY_HISTORY_TX_ALL_TYPES))) return false;
  const uint8_t days = image[legacy ? 6 : 5];
  if (days < 1 || days > TELEMETRY_HISTORY_TX_MAX_DAYS) return false;
  return !legacy || (image[5] == OUT_PATH_UNKNOWN ? image[4] == 0
      : image[5] != OUT_PATH_FORCE_FLOOD && mesh::Packet::isValidPathLen(image[5]));
}

void MyMesh::loadTelemetryHistoryTxPrefs() {
  telemetry_history_tx_prefs_healthy = false;
  telemetry_history_tx_enabled = false;
  telemetry_history_tx_interval_days = TELEMETRY_HISTORY_TX_DEFAULT_DAYS;
  telemetry_history_tx_pending = 0;
  telemetry_history_tx_manual = false;
  telemetry_history_tx_external_channel = 0;
  telemetry_history_tx_external_chunk = 0;
  telemetry_history_tx_types = TELEMETRY_HISTORY_TX_ALL_TYPES;
  telemetry_history_next_tx_uptime = 0;
  telemetry_history_tx_resume_uptime = 0;

  if (!recoverTelemetryHistoryTxPrefs(_fs)) return;
  bool present = false;
  if (!mesh::filePresence(_fs, TELEMETRY_HISTORY_TX_PREFS_FILE, present)) return;
  if (!present) { telemetry_history_tx_prefs_healthy = true; return; }
  uint8_t image[7 + MAX_PATH_SIZE]; size_t size = 0;
  if (!readTelemetryHistoryTxPrefsImage(_fs, image, size)) return;
  const bool legacy = !memcmp(image, "THT2", 4);
  // Preserve the only durable old route until shared-route adoption succeeds.
  // Otherwise an enabled legacy producer would silently use fresh zero-hop.
  if (legacy && image[5] != OUT_PATH_UNKNOWN
      && !_cli.adoptLegacyDataTxPath(image + 7, image[5])) return;
  telemetry_history_tx_enabled = image[4] != 0;
  telemetry_history_tx_interval_days = image[legacy ? 6 : 5];
  if (!memcmp(image, "THT4", 4)) telemetry_history_tx_types = image[6];
  telemetry_history_tx_prefs_healthy = true;
}

bool MyMesh::saveTelemetryHistoryTxPrefs() {
  if (!telemetry_history_tx_prefs_healthy) return false;
  bool previous_present = false;
  uint8_t previous[7 + MAX_PATH_SIZE]; size_t previous_size = 0;
  if (!recoverTelemetryHistoryTxPrefs(_fs)
      || !mesh::filePresence(_fs, TELEMETRY_HISTORY_TX_PREFS_FILE, previous_present)
      || (previous_present && !readTelemetryHistoryTxPrefsImage(_fs, previous, previous_size))) {
    telemetry_history_tx_prefs_healthy = false; return false;
  }
  const uint8_t image[] = {'T', 'H', 'T', '4', uint8_t(telemetry_history_tx_enabled),
                           telemetry_history_tx_interval_days,
                           telemetry_history_tx_types};
  bool success;
  {
#if defined(NRF52_PLATFORM) || defined(STM32_PLATFORM)
    mesh::AtomicFileWriter writer(_fs, TELEMETRY_HISTORY_TX_PREFS_FILE);
#else
    mesh::ContactFileTransaction writer(
        _fs, TELEMETRY_HISTORY_TX_PREFS_FILE, mesh::filePresence<FILESYSTEM>);
#endif
    success = writer && writer.write(image, sizeof(image)) == sizeof(image) && writer.commit();
  }
  uint8_t verify[7 + MAX_PATH_SIZE]; size_t verify_size = 0;
  if (success) {
    success = readTelemetryHistoryTxPrefsImage(_fs, verify, verify_size)
        && verify_size == sizeof(image) && !memcmp(verify, image, sizeof(image));
    telemetry_history_tx_prefs_healthy = success;
  } else {
    // Permit an administrator retry only when the old durable state is
    // demonstrably intact/recoverable. An ambiguous publish/readback must not
    // keep a producer running or overwrite an unmigrated/corrupt statefile.
    bool present = false;
    telemetry_history_tx_prefs_healthy = recoverTelemetryHistoryTxPrefs(_fs)
        && mesh::filePresence(_fs, TELEMETRY_HISTORY_TX_PREFS_FILE, present)
        && present == previous_present
        && (!present || (readTelemetryHistoryTxPrefsImage(_fs, verify, verify_size)
            && verify_size == previous_size && !memcmp(verify, previous, previous_size)));
  }
  return success;
}

void MyMesh::recordTelemetryHistoryTx(const mesh::Packet* packet) {
  if (packet->getPayloadType() != PAYLOAD_TYPE_RAW_CUSTOM || packet->forwarded
      || !isTelemetryHistoryPayload(packet)
      || memcmp(packet->payload + 4, self_id.pub_key,
                mesh::TelemetryHistory::BINARY_SOURCE_ID_SIZE) != 0) return;
  telemetry_history_last_tx_uptime =
      uptime_millis + uptimeDeltaMillis(millis(), last_millis);
}

void MyMesh::formatTelemetryHistoryTxStatus(char* reply,
                                            size_t reply_size) const {
  char source_id[mesh::TelemetryHistory::BINARY_SOURCE_ID_SIZE * 2U + 1U];
  mesh::Utils::toHex(source_id, self_id.pub_key,
                     mesh::TelemetryHistory::BINARY_SOURCE_ID_SIZE);
  const uint8_t* data_path = NULL;
  uint8_t data_path_len = OUT_PATH_UNKNOWN;
  const bool have_path = _cli.getDataTxPath(data_path, data_path_len);
  char path_reply[132];
  formatPathReply(data_path, have_path ? data_path_len : OUT_PATH_UNKNOWN,
                  path_reply, sizeof(path_reply));
  char last[16] = "never";
  if (telemetry_history_last_tx_uptime != UINT64_MAX) {
    const uint64_t now = uptime_millis + uptimeDeltaMillis(millis(), last_millis);
    mesh::cli::formatRecentRepeaterAge(last, sizeof(last),
        (uint32_t)((now - telemetry_history_last_tx_uptime) / 1000U));
  }
  snprintf(reply, reply_size, "> %s%ud id=%s i2c=%u last=%s%s p=%s",
           telemetry_history_tx_enabled ? "on " : "off ",
           (unsigned)telemetry_history_tx_interval_days,
           source_id,
           (unsigned)external_voltage_history.populatedChannelCount(),
           last,
           telemetry_history_tx_prefs_healthy ? "" : " fault=prefs",
           path_reply[0] == '>' && path_reply[1] == ' '
               ? path_reply + 2 : path_reply);
}

bool MyMesh::sendTelemetryHistorySnapshot(
    mesh::TelemetryHistory::Series series) {
  const uint8_t* data_path = NULL;
  uint8_t data_path_len = OUT_PATH_UNKNOWN;
  if (!_cli.getDataTxPath(data_path, data_path_len)) return false;
  uint8_t payload[mesh::TelemetryHistory::BINARY_PAYLOAD_SIZE];
  const size_t payload_len = series == mesh::TelemetryHistory::SERIES_VOLTAGE
      ? telemetry_history.formatVoltageBinarySnapshot(
            self_id.pub_key, payload, sizeof(payload))
      : telemetry_history.formatTemperatureBinarySnapshot(
            self_id.pub_key, payload, sizeof(payload));
  if (payload_len <= mesh::TelemetryHistory::BINARY_HEADER_SIZE) return false;

  mesh::Packet* packet = createRawData(payload, payload_len);
  if (packet == NULL) return false;
  return sendDirect(packet, data_path, data_path_len);
}

bool MyMesh::sendNoiseFloorHistorySnapshot(uint8_t profile) {
  const uint8_t* data_path = NULL;
  uint8_t data_path_len = OUT_PATH_UNKNOWN;
  if (!_cli.getDataTxPath(data_path, data_path_len)) return false;
  uint8_t payload[mesh::NoiseFloorHistory::BINARY_PAYLOAD_SIZE];
  const size_t length = noise_floor_history.formatBinarySnapshot(
      profile, self_id.pub_key, payload, sizeof(payload));
  if (length <= mesh::NoiseFloorHistory::BINARY_HEADER_SIZE) return false;
  mesh::Packet* packet = createRawData(payload, length);
  return packet != NULL && sendDirect(packet, data_path, data_path_len);
}

bool MyMesh::sendExternalVoltageHistorySnapshot(uint8_t channel_index,
                                                uint8_t chunk_index) {
  const uint8_t* data_path = NULL;
  uint8_t data_path_len = OUT_PATH_UNKNOWN;
  if (!_cli.getDataTxPath(data_path, data_path_len)) return false;
  const uint8_t channel =
      external_voltage_history.populatedChannelAt(channel_index);
  if (channel == 0) return false;

  uint8_t payload[mesh::ExternalVoltageHistory::BINARY_PAYLOAD_SIZE];
  const size_t payload_len = external_voltage_history.formatBinarySnapshot(
      self_id.pub_key, channel, chunk_index, payload, sizeof(payload));
  if (payload_len <= mesh::ExternalVoltageHistory::BINARY_HEADER_SIZE) {
    return false;
  }

  mesh::Packet* packet = createRawData(payload, payload_len);
  if (packet == NULL) return false;
  return sendDirect(packet, data_path, data_path_len);
}

void MyMesh::serviceTelemetryHistoryTx() {
  if (!telemetry_history_tx_prefs_healthy) return;
  const uint64_t current_uptime_millis =
      uptime_millis + uptimeDeltaMillis(millis(), last_millis);
  if (telemetry_history_tx_pending != 0) {
    telemetry_history_tx_pending &= telemetry_history_tx_types;
    if (telemetry_history_tx_pending == 0) {
      finishTelemetryHistoryTxBatch(current_uptime_millis);
      return;
    }
  }
  if (telemetry_history_tx_types == 0) return;
  if (telemetry_history_next_tx_uptime != 0
      && current_uptime_millis < telemetry_history_next_tx_uptime) {
    return;
  }

  if (telemetry_history_tx_pending == 0) {
    if (!telemetry_history_tx_enabled
        || telemetry_history.voltageSampleCount()
               < mesh::TelemetryHistory::BINARY_MAX_SAMPLES) {
      return;
    }
    const uint8_t available = availableTelemetryHistoryTxTypes();
    if (available == 0) return;
    const uint8_t* data_path = NULL;
    uint8_t data_path_len = OUT_PATH_UNKNOWN;
    if (!_cli.getDataTxPath(data_path, data_path_len)) return;
    telemetry_history_tx_manual = false;
    telemetry_history_tx_resume_uptime = 0;
    telemetry_history_tx_pending = available;
    telemetry_history_tx_external_channel = 0;
    telemetry_history_tx_external_chunk = 0;
  }

  bool sent = false;
  if ((telemetry_history_tx_pending & TELEMETRY_HISTORY_TX_TEMPERATURE) != 0) {
    sent = sendTelemetryHistorySnapshot(
        mesh::TelemetryHistory::SERIES_TEMPERATURE);
    if (sent) {
      telemetry_history_tx_pending &=
          (uint8_t)~TELEMETRY_HISTORY_TX_TEMPERATURE;
    }
  } else if ((telemetry_history_tx_pending
              & TELEMETRY_HISTORY_TX_VOLTAGE) != 0) {
    sent = sendTelemetryHistorySnapshot(
        mesh::TelemetryHistory::SERIES_VOLTAGE);
    if (sent) {
      telemetry_history_tx_pending &=
          (uint8_t)~TELEMETRY_HISTORY_TX_VOLTAGE;
    }
  } else if ((telemetry_history_tx_pending & TELEMETRY_HISTORY_TX_NOISE) != 0) {
    sent = noise_floor_history.sampleCount(0) == 0
        || sendNoiseFloorHistorySnapshot(0);
    if (sent) telemetry_history_tx_pending &= (uint8_t)~TELEMETRY_HISTORY_TX_NOISE;
  } else if ((telemetry_history_tx_pending & TELEMETRY_HISTORY_TX_NOISE2) != 0) {
    sent = !isDualRadioActive() || noise_floor_history.sampleCount(1) == 0
        || sendNoiseFloorHistorySnapshot(1);
    if (sent) telemetry_history_tx_pending &= (uint8_t)~TELEMETRY_HISTORY_TX_NOISE2;
  } else if ((telemetry_history_tx_pending
              & TELEMETRY_HISTORY_TX_EXTERNAL_VOLTAGE) != 0) {
    const uint8_t channel_count =
        external_voltage_history.populatedChannelCount();
    const uint8_t chunk_count = external_voltage_history.binaryChunkCount();
    if (telemetry_history_tx_external_channel >= channel_count
        || chunk_count == 0) {
      telemetry_history_tx_pending &=
          (uint8_t)~TELEMETRY_HISTORY_TX_EXTERNAL_VOLTAGE;
    } else {
      sent = sendExternalVoltageHistorySnapshot(
          telemetry_history_tx_external_channel,
          telemetry_history_tx_external_chunk);
      if (sent) {
        telemetry_history_tx_external_chunk++;
        if (telemetry_history_tx_external_chunk >= chunk_count) {
          telemetry_history_tx_external_chunk = 0;
          telemetry_history_tx_external_channel++;
        }
        if (telemetry_history_tx_external_channel >= channel_count) {
          telemetry_history_tx_pending &=
              (uint8_t)~TELEMETRY_HISTORY_TX_EXTERNAL_VOLTAGE;
        }
      }
    }
  }

  if (!sent && telemetry_history_tx_pending != 0) {
    telemetry_history_next_tx_uptime =
        current_uptime_millis + TELEMETRY_HISTORY_TX_RETRY_MILLIS;
    return;
  }

  if (telemetry_history_tx_pending == 0) {
    finishTelemetryHistoryTxBatch(current_uptime_millis);
  } else {
    telemetry_history_next_tx_uptime =
        current_uptime_millis + TELEMETRY_HISTORY_TX_PACKET_SPACING_MILLIS;
  }
}

void MyMesh::sampleNoiseFloorHistory() {
  noise_floor_sampler.poll(*_radio, noise_floor_history,
                          rtc_clock.getCurrentTime(), millis());
}

void MyMesh::sampleTelemetryHistory(bool emergency_only) {
  const uint32_t now = rtc_clock.getCurrentTime();
  // Leave the external I2C sensors alone during a low-battery wake.
  if (!emergency_only) external_voltage_history.sample(now, sensors, _prefs.voltage_history_intervals);
  if (!telemetry_history.sampleDue(now)) return;

  int32_t latitude_e7 = 0;
  int32_t longitude_e7 = 0;
  bool gps_valid = false;
#if ENV_INCLUDE_GPS == 1
  LocationProvider* location = emergency_only ? NULL : sensors.getLocationProvider();
  if (location != NULL && location->isEnabled() && location->isValid()) {
    const long latitude_e6 = location->getLatitude();
    const long longitude_e6 = location->getLongitude();
    if (latitude_e6 >= -90000000L && latitude_e6 <= 90000000L
        && longitude_e6 >= -180000000L && longitude_e6 <= 180000000L) {
      latitude_e7 = (int32_t)((int64_t)latitude_e6 * 10);
      longitude_e7 = (int32_t)((int64_t)longitude_e6 * 10);
      gps_valid = latitude_e7 != 0 || longitude_e7 != 0;
    }
  }
#endif

  const float measured_temperature = _cli.getBoard()->getMCUTemperature();
  const bool temperature_valid = isfinite(measured_temperature);
  int16_t temperature_c = 0;
  if (temperature_valid) {
    if (measured_temperature < -32768.0f) temperature_c = INT16_MIN;
    else if (measured_temperature > 32767.0f) temperature_c = INT16_MAX;
    else temperature_c = (int16_t)lroundf(measured_temperature);
  }

  telemetry_history.record(now, temperature_c, temperature_valid,
                           _cli.getBoard()->getBattMilliVolts(),
                           latitude_e7, longitude_e7, gps_valid);
}
#endif

void __attribute__((noinline)) MyMesh::servicePostMeshLoop() {
#ifdef WITH_BLE_BRIDGE
  ble_bridge.loop();
#endif
  if (mesh::morseTimingActive(_radio)) {
    // RS232 heartbeat/wake servicing remains live; only optional periodic,
    // sensor, filesystem and UI/network background work is deferred.
#if defined(WITH_RS232_BRIDGE)
    serviceRs232BridgePower();
#endif
    const uint32_t now = millis();
    uptime_millis += uptimeDeltaMillis(now, last_millis);
    last_millis = now;
    return;
  }
  if (pending_self_advert) {
    const uint32_t delay_millis = pending_self_advert_delay;
    const bool flood = pending_self_advert_flood;
    pending_self_advert = false;
    sendSelfAdvertisementNow(delay_millis, flood);
  }
#if !defined(PORTABLE_MQTT_OBSERVER)
  // Apply starts/expiries before checking temporary watchdog/advert deadlines.
  processScheduledRadioSettings();
#endif
  checkRxInactivityWatchdog();
#if MESH_ENABLE_TELEMETRY_HISTORY
  sampleNoiseFloorHistory();
  sampleTelemetryHistory();
  serviceTelemetryHistoryTx();
#endif
#if !defined(PORTABLE_MQTT_OBSERVER)
  checkBatteryAlert();
  expireRecentRepeatersIfDue();
#endif

#ifdef WITH_UDP_BRIDGE
  // The UDP socket belongs to this loop and follows station/OTA ownership.
  serviceUDPBridge();
#endif
#if defined(WITH_MQTT_BRIDGE)
  // MQTT owns TLS on Core 0; the radio loop only reaps an acknowledged stop.
  if (mqtt_bridge) mqtt_bridge->loop();
#endif
#if defined(WITH_ESPNOW_BRIDGE)
  // ESP-NOW remains cooperative, including in the
  // combined Full image where both transports share the WiFi station radio.
  #if defined(WITH_MQTT_BRIDGE) || defined(WITH_RS232_BRIDGE)
  if (espnow_bridge.isRunning()) espnow_bridge.loop();
  else startSharedEspNowBridgeIfReady();
  #else
  if (bridge.isRunning()) bridge.loop();
  else startSharedEspNowBridgeIfReady();
  #endif
#endif
#if defined(WITH_RS232_BRIDGE)
  serviceRs232BridgePower();
#elif defined(WITH_BRIDGE) && !defined(WITH_MQTT_BRIDGE) \
        && !defined(WITH_ESPNOW_BRIDGE)
  AbstractBridge* active_bridge = activeBridge();
  if (active_bridge && active_bridge->isRunning()) active_bridge->loop();
#endif

  const bool primary_flood_due = next_flood_advert && millisHasNowPassed(next_flood_advert);
  // A due primary advert starts a new cycle, so discard an overdue midpoint
  // instead of emitting both adverts together after a long sleep.
  const bool secondary_flood_due = !primary_flood_due
      && radio2_flood_advert.service(millis(), radio2FloodAdvertEligible());
  if (primary_flood_due || secondary_flood_due) {
    mesh::Packet *pkt = createSelfAdvert();
    if (pkt) {
      // A separately scheduled radio2 advert replaces automatic cross-profile
      // fan-out for this periodic packet; manual adverts retain their policy.
      if (secondary_flood_due) mesh::targetRadio2FloodAdvert(*pkt);
      else if (!_prefs.radio2_flood_advert_disabled) pkt->tx_radio = mesh::RADIO_TX_PRIMARY;
      sendFloodScoped(default_scope, pkt, 0, _prefs.path_hash_mode + 1);
    }
  }
  if (primary_flood_due) {
    updateFloodAdvertTimer(); // schedule next flood advert
    if (!radio_timing.isTemporary()) updateAdvertTimer();
  }
  // During TempRadio the hourly direct advert remains independent, including
  // hours at which a three-hour flood advert is also due.
  if (next_local_advert && millisHasNowPassed(next_local_advert)) {
    mesh::Packet *pkt = createSelfAdvert();
    if (pkt) sendZeroHop(pkt);

    updateAdvertTimer(); // schedule next local advert
  }

#if defined(WITH_MQTT_BRIDGE) && defined(OTA_MANIFEST_BASE)
  if (_ota_update_at && millisHasNowPassed(_ota_update_at)) { // deferred `ota update`
    _ota_update_at = 0;                                       // clear timer
    // The "Beginning update..." reply has now gone out. Free the bridge for heap
    // headroom, then flash: otaFromManifest reboots into the new image on success
    // (so this never returns); on any abort (already up to date, partition change,
    // download error) it returns and we resume the bridge.
    mesh::usbConsolePort().printf("OTA: starting update\r\n");
    // Flush the START alert (and CLI reply) out the radio BEFORE teardown blocks
    // the loop until reboot - otherwise a packet still queued here (busy /
    // duty-limited channel) is lost when the flash spins the loop and reboots.
    drainOutbound(OTA_TX_DRAIN_TIMEOUT_MS);
    const bool mqtt_was_running = mqtt_bridge && mqtt_bridge->isRunning();
#ifdef WITH_UDP_BRIDGE
    const bool udp_was_enabled = isUDPBridgeNetworkEnabled();
    setUDPBridgeNetworkState(false);
#endif
#ifdef WITH_ESPNOW_BRIDGE
    const bool espnow_was_running = espnow_bridge.isRunning();
#endif
    auto resume_paused_bridges = [&]() {
      if (mqtt_was_running) setMqttBridgeState(true);
#ifdef WITH_UDP_BRIDGE
      if (udp_was_enabled) setUDPBridgeNetworkState(true);
#endif
#ifdef WITH_ESPNOW_BRIDGE
      if (espnow_was_running) setEspNowBridgeState(true);
#endif
    };
    setBridgeState(false);
    // TODO: Replace this timed settle with a task-exit/join barrier once MQTT
    // teardown can prove that the idle task has reclaimed the worker resources.
    delay(OTA_MQTT_STOP_SETTLE_MS);
    char ota_reply[160];
    // OTA teardown barrier (Phase 5): only flash after a CLEAN MQTT shutdown.
    // A timed-out/forced stop leaves mbedTLS/heap ownership uncertain - writing
    // firmware then is the observed teardown heap-panic path - so abort and
    // resume the bridge instead of flashing under uncertain ownership.
    if (mqtt_bridge && !mqtt_bridge->canFlashAfterStop()) {
      mesh::usbConsolePort().printf("OTA: aborted, MQTT stop did not complete cleanly - resuming bridge\r\n");
      otaAlert("OTA aborted: MQTT stop unclean, bridge resumed");
      resume_paused_bridges();
    } else if (!_cli.getBoard()->otaFromManifest(ota_resolve_base(_ota_update_channel), getFirmwareVer(), false, ota_reply)) {
      mesh::usbConsolePort().printf("OTA: aborted, resuming bridge - %s\r\n", ota_reply);
      char ota_alert_msg[160];
      snprintf(ota_alert_msg, sizeof(ota_alert_msg), "OTA aborted: %s", ota_reply);
      otaAlert(ota_alert_msg);
      resume_paused_bridges();
    }
    // Success path: otaFromManifest() flashes and reboots into the new image
    // (never returns), so there is no in-boot "success" alert - the START alert
    // plus the node returning on the new version is the success signal.
  }
#endif

#ifdef WITH_WEBCONFIG
  if (WebConfigServer::takeButtonToggleRequest()) {
    char wc_reply[160];
#if defined(NETWORK_PREFER_ETHERNET)
    setWebUIEnabled(!WebConfigServer::loadEnabled(false), wc_reply);
#else
    const bool enable = !WebConfigServer::loadEnabled(false)
        || mesh::wireless::control().backgroundBlocked(mesh::wireless::WiFi);
    setWebUIEnabled(enable, wc_reply);
    if (enable && strncmp(wc_reply, "OK", 2) == 0
        && mesh::wireless::control().backgroundBlocked(mesh::wireless::WiFi)) {
      mesh::wireless::control().handle("set wifi on", wc_reply, sizeof(wc_reply),
                                      millis(), mesh::wireless::Independent);
    }
#endif
    mesh::usbConsolePort().printf("%s\r\n", wc_reply);
  }
  if (_webconfig) {
    _webconfig->updateWiFiOwnership(webConfigOwnsWiFi());
    _webconfig->tick(millis());
    if (!_webconfig->isRunning() && !_webconfig->isStopping()
        && !_webconfig->isStartPending()) {
      delete _webconfig;
      _webconfig = nullptr;
    }
  }
#ifdef WITH_MQTT_BRIDGE
  maybeAutostartWebConfig();
#endif
#endif

  if (millisHasNowPassed(next_batt_check)) {
    next_batt_check = futureMillis(BATT_FWD_CHECK_INTERVAL_MS);
    checkBattForwarding();
  }

  // is pending dirty contacts write needed?
#if defined(ESP32_PLATFORM)
  serviceIdleWiFi();
#endif
  if (dirty_contacts_expiry && millisHasNowPassed(dirty_contacts_expiry)) {
#if defined(ESP32_PLATFORM) && MESH_ENABLE_FHSS
    const bool saved = mesh::esp32::saveWhileHopping(_radio, [this]() {
      return acl.save(_fs);
    });
#else
    const bool saved = acl.save(_fs);
#endif
    if (saved) {
      mesh::resetLazyPersistenceAfterSuccess(
          dirty_contacts_expiry, contacts_save_failures);
    } else {
      const uint32_t retry_delay =
          mesh::recordLazyPersistenceSaveFailure(
              contacts_save_failures, LAZY_CONTACTS_WRITE_DELAY,
              mesh::LAZY_PERSISTENCE_MAX_RETRY_DELAY_MILLIS);
      mesh::completeLazyPersistenceSave(
          dirty_contacts_expiry, false, futureMillis(retry_delay));
      MESH_DEBUG_PRINTLN(
          "ERROR: contacts save failed; retry in %lu ms",
          (unsigned long)retry_delay);
    }
  }

  // update uptime
  uint32_t now = millis();
  uptime_millis += uptimeDeltaMillis(now, last_millis);
  last_millis = now;
#if !defined(PORTABLE_MQTT_OBSERVER) && MESH_ENABLE_CLOCK_SYNC
  checkGpsClockSyncOverride();
  checkClockSync();
#elif MESH_ENABLE_FHSS
  if (auto* gps = sensors.getLocationProvider()) {
    if (gps->consumeTimeSyncApplied()) hop_clock = HopClock::GPS;
  }
#endif

#ifdef WITH_MQTT_BRIDGE
  _alerter.onLoop(now);
#endif

#if defined(WITH_MQTT_NEIGHBORS)
  // Two-stage periodic neighbors publication:
  //   stage 1 - zero-hop node-discover refreshes the neighbour table (60s window)
  //   stage 2 - anon-regions scope query per neighbour (startNeighborDiscover)
  // then the table JSON is published and the next cycle is rescheduled.
  bool periodic_neighbors_enabled =
      mqttNeighborsCollectionEnabled(_cli.getObserverPrefs(), RUNTIME_MQTT_SLOTS);
  if (neighbor_discover_active) {
    if (neighbor_discover_periodic && !periodic_neighbors_enabled) {
      abortNeighborDiscover();
      MESH_DEBUG_PRINTLN("MQTT periodic neighbor scope pass cancelled");
    } else {
      loopNeighborDiscover();
    }
  } else if (neighbor_table_refresh_active) {
    if (neighbor_table_refresh_periodic && !periodic_neighbors_enabled) {
      // periodic switched off mid-refresh -> cancel (leave pending_discover_tag alone)
      neighbor_table_refresh_active = false;
      neighbor_table_refresh_periodic = false;
      next_neighbors_publish = 0;
    } else if (pending_discover_tag == 0 || millisHasNowPassed(pending_discover_until)) {
      // 60s zero-hop window done -> begin the per-neighbour scope queries
      bool was_periodic = neighbor_table_refresh_periodic;
      pending_discover_tag = 0;
      neighbor_table_refresh_active = false;
      neighbor_table_refresh_periodic = false;
      char tmp_reply[80];
      const char* origin_str = was_periodic ? "periodic" : "manual";
      if (startNeighborDiscover(tmp_reply, was_periodic)) {
        MESH_DEBUG_PRINTLN("MQTT %s %s", origin_str, tmp_reply);
      } else {
        if (periodic_neighbors_enabled) {
          next_neighbors_publish = futureMillis(_cli.getObserverPrefs()->mqtt_neighbors_interval);
        }
        MESH_DEBUG_PRINTLN("MQTT %s neighbor scope discovery failed: %s", origin_str, tmp_reply);
      }
    }
  } else if (periodic_neighbors_enabled && mqtt_bridge && mqtt_bridge->isRunning()) {
    if (next_neighbors_publish == 0 ||
        (next_neighbors_publish != 0 && millisHasNowPassed(next_neighbors_publish))) {
      if (pending_discover_tag == 0 || millisHasNowPassed(pending_discover_until)) {
        pending_discover_tag = 0;
        sendNodeDiscoverReq();
        MESH_DEBUG_PRINTLN("MQTT periodic neighbor table refresh started");
      } else {
        MESH_DEBUG_PRINTLN("MQTT periodic refresh joined active neighbor discovery");
      }
      neighbor_table_refresh_active = true;
      neighbor_table_refresh_periodic = true;
    }
  }

  // Report the schedule state back to the bridge for `get mqtt.status`.
  if (mqtt_bridge) {
    if (neighbor_discover_active || neighbor_table_refresh_active) {
      mqtt_bridge->setNeighborsSchedule(MQTTBridge::NBR_ACTIVE, 0);
    } else if (next_neighbors_publish == 0 || millisHasNowPassed(next_neighbors_publish)) {
      mqtt_bridge->setNeighborsSchedule(MQTTBridge::NBR_DUE, 0);
    } else {
      long remaining_ms = (long)(next_neighbors_publish - futureMillis(0));
      uint32_t remaining_secs = remaining_ms > 0 ? (uint32_t)(remaining_ms / 1000) : 0;
      mqtt_bridge->setNeighborsSchedule(MQTTBridge::NBR_SCHEDULED, remaining_secs);
    }
  }
#endif

#ifdef WITH_SNMP
  // Push radio stats to SNMP agent every 2 seconds
  if (_snmp_agent.isRunning()) {
    static unsigned long last_snmp_stats = 0;
    if (now - last_snmp_stats >= 2000) {
      last_snmp_stats = now;
      _snmp_agent.updateRadioStats(
        radio_driver.getPacketsRecv(), radio_driver.getPacketsSent(),
        radio_driver.getPacketsRecvErrors(),
        (int16_t)_radio->getNoiseFloor(),
        (int16_t)radio_driver.getLastRSSI(),
        (int16_t)(radio_driver.getLastSNR() * 4),
        getNumSentFlood(), getNumSentDirect(),
        getNumRecvFlood(), getNumRecvDirect(),
        getTotalAirTime() / 1000, uptime_millis / 1000);
    }
  }
#endif
}

#if defined(WITH_MQTT_NEIGHBORS)
#include "helpers/MQTTMessageBuilder.h"
#if defined(ESP_PLATFORM)
#include <esp_heap_caps.h>
#endif

// This node's own non-flood scope names, same source the anon-regions server
// reply uses. Empty string when the node has no scoped regions.
void MyMesh::getLocalScopes(char* buf, size_t len) {
  if (!buf || len == 0) return;
  buf[0] = 0;
  region_map.exportNamesTo(buf, (int)len, REGION_DENY_FLOOD);
}

// Client side of the anon-regions request (the server side is handleAnonRegionsReq).
// Inner payload: {tag(4)}{ANON_REQ_TYPE_REGIONS}{0x00 = zero-hop reply path}.
mesh::Packet* MyMesh::sendAnonRegionsReq(const mesh::Identity& target, uint32_t& tag) {
  // RxReservePacketManager keeps a four-packet emergency floor. Preflight one
  // extra free packet so its void queue API cannot silently shed this request.
  if (_mgr->getFreeCount() < NEIGHBOR_DISCOVER_MIN_FREE_PACKETS) return NULL;

  uint8_t secret[PUB_KEY_SIZE];
  self_id.calcSharedSecret(secret, target);

  tag = getRTCClock()->getCurrentTimeUnique();
  uint8_t inner[6];
  memcpy(inner, &tag, 4);
  inner[4] = ANON_REQ_TYPE_REGIONS;
  inner[5] = 0x00; // request a zero-hop reply path

  mesh::Packet* pkt = createAnonDatagram(PAYLOAD_TYPE_ANON_REQ, self_id, target, secret, inner, sizeof(inner));
  if (!pkt) return NULL;
  sendDirect(pkt, NULL, 0, 0);
  return pkt;
}

bool MyMesh::cancelNeighborDiscoverRequest() {
  if (!neighbor_discover_request) return false;
  for (int i = _mgr->getOutboundTotal() - 1; i >= 0; i--) {
    if (_mgr->getOutboundByIdx(i) == neighbor_discover_request) {
      mesh::Packet* pkt = _mgr->removeOutboundByIdx(i);
      if (pkt) releasePacket(pkt);
      neighbor_discover_request = NULL;
      return true;
    }
  }
  return false;
}

// This timer starts after the request finishes transmitting. Allow the server
// delay, the responder's full CAD deferral window plus one maximum retry
// overshoot, and airtime for one priority-0 packet ahead of the response plus
// the response itself. RX scanning can already have resumed on another
// profile when logTx runs. The peer replies on the request's profile.
uint32_t MyMesh::neighborDiscoverQueryTimeoutMs(uint8_t request_profile) const {
  const uint32_t response_airtime = _radio->getProfileAirtime(request_profile, MAX_PACKET_PAYLOAD + 2);
  return SERVER_RESPONSE_DELAY + getCADFailMaxDuration() + 360UL
    + response_airtime * 2UL;
}

void MyMesh::resetNeighborDiscoverJsonBudget() {
  getLocalScopes(self_scopes_buf, sizeof(self_scopes_buf));
  {
    // No default region means this node floods unscoped, i.e. the wildcard.
    RegionEntry* def = region_map.getDefaultRegion();
    const char* def_name = (def && def->name[0]) ? def->name : "*";
    if (*def_name == '#') def_name++;  // match how self.scopes renders names
    strncpy(self_default_scope_buf, def_name, sizeof(self_default_scope_buf) - 1);
    self_default_scope_buf[sizeof(self_default_scope_buf) - 1] = 0;
  }
  MQTTBridge::getEffectiveMqttOrigin(
    _prefs.node_name, _cli.getObserverPrefs(),
    neighbor_discover_origin, sizeof(neighbor_discover_origin));

  char self_pubkey_hex[65];
  mesh::Utils::toHex(self_pubkey_hex, self_id.pub_key, PUB_KEY_SIZE);
  char timestamp[40];
  MQTTMessageBuilder::formatIsoTimestampForMqtt(
    getRTCClock()->getCurrentTime(), 0, nullptr, timestamp, sizeof(timestamp));

  neighbor_discover_publish_count = 0;
  neighbor_discover_queried_count = 0;
  neighbor_discover_truncated = false;
  MQTTRadio2Info self_radio2;
  char self_radio2_text[48];
  neighbor_discover_json_size = MQTTMessageBuilder::measureNeighborsMessageBase(
    neighbor_discover_origin, self_pubkey_hex, timestamp, self_scopes_buf,
    self_default_scope_buf, neighbor_discover_count,
    selfRadio2(self_radio2, self_radio2_text, sizeof(self_radio2_text)));
}

// Account for one terminal result. The base measurement reserves maximum-width
// progress metadata; UINT32_MAX likewise reserves the widest heard-age value.
// If this result cannot fit, stop before transmitting another scope request.
bool MyMesh::completeNeighborDiscoverEntry() {
  if ((size_t)neighbor_discover_next >= NEIGHBOR_SCOPE_RESULTS) {
    neighbor_discover_truncated = true;
    finishNeighborDiscover();
    return false;
  }
  auto& entry = neighbor_discover_metadata[neighbor_discover_next];
  char pubkey_hex[65];
  mesh::Utils::toHex(pubkey_hex,
                    neighbor_discover[neighbor_discover_next].id.pub_key, PUB_KEY_SIZE);

  MQTTMessageBuilder::NeighborsMessageEntry measured = {
    pubkey_hex,
    entry.snr / 4.0f,
    UINT32_MAX,
    neighbor_discover_scopes[neighbor_discover_next],
    entry.status == ND_RESPONDED ? "responded"
      : (entry.status == ND_SEND_FAILED ? "send_failed" : "timeout")
  };
  measured.rssi = entry.rssi;
  MQTTRadio2Info measured_radio2;
  char measured_radio2_text[48];
  measured.radio2 = radio2InfoFor(neighbor_discover_radio2[neighbor_discover_next],
                                  measured_radio2, measured_radio2_text,
                                  sizeof(measured_radio2_text));
  size_t added = MQTTMessageBuilder::measureNeighborsMessageEntry(measured);
  if (neighbor_discover_publish_count > 0) added++;  // array comma

  if (neighbor_discover_json_size + added >= MQTTBridge::NEIGHBORS_JSON_BUFFER_SIZE ||
      neighbor_discover_publish_count >= MQTTBridge::NEIGHBORS_MAX_PUBLISH_ENTRIES) {
    neighbor_discover_truncated = true;
    finishNeighborDiscover();
    return false;
  }

  neighbor_discover_json_size += added;
  neighbor_discover_publish_count++;
  neighbor_discover_next++;
  return true;
}

// Match a RESPONSE against the pending overlay entry by tag; copy its scope
// string (payload after the 8-byte {tag}{clock} header) into the entry.
bool MyMesh::handleNeighborDiscoverResponse(int overlay_idx,
                                            const uint8_t* data, size_t len,
                                            float snr, int16_t rssi) {
  if (overlay_idx < 0 || overlay_idx >= neighbor_discover_count
      || (size_t)overlay_idx >= NEIGHBOR_SCOPE_RESULTS) return false;
  auto& entry = neighbor_discover_metadata[overlay_idx];
  if (entry.status != ND_PENDING || len < 8) return false;

  uint32_t tag;
  memcpy(&tag, data, 4);
  if (tag != entry.tag) return false;

  size_t scope_len = len - 8;
  auto& scopes = neighbor_discover_scopes[overlay_idx];
  if (scope_len >= sizeof(scopes)) {
    scope_len = sizeof(scopes) - 1;
  }
  memcpy(scopes, &data[8], scope_len);
  scopes[scope_len] = 0;
  entry.status = ND_RESPONDED;
  // A zero-hop reply is proof we heard this neighbour now, so re-stamp both the
  // snapshot and live table with this packet's measurements. A stamp taken
  // before time sync also heals here.
  entry.heard_timestamp = getRTCClock()->getCurrentTime();
  entry.snr = (int8_t)(snr * 4);
  entry.rssi = rssi;
  touchNeighbourHeard(neighbor_discover[overlay_idx].id, entry.heard_timestamp, snr, rssi);
  return true;
}

void MyMesh::noteNeighbourRadio2(const mesh::Identity& id,
                                 const Radio2DiscoverTrailer& radio2) {
  if (radio2.state == Radio2DiscoverTrailer::Unknown) return;  // no trailer: keep what we knew
  int slot = -1, empty = -1, off = -1;
  for (int i = 0; i < RADIO2_CACHE_SIZE; i++) {
    const Radio2CacheEntry& e = radio2_cache[i];
    if (e.radio2.state == Radio2DiscoverTrailer::Unknown) {
      if (empty < 0) empty = i;
    } else if (memcmp(e.prefix, id.pub_key, sizeof(e.prefix)) == 0) {
      slot = i;
      break;
    } else if (e.radio2.state == Radio2DiscoverTrailer::Off && off < 0) {
      off = i;
    }
  }
  if (slot < 0) slot = empty;
  if (slot < 0 && radio2.state == Radio2DiscoverTrailer::On) {
    // A full cache keeps MediaMesh nodes: an On report replaces an Off one,
    // else the oldest slot in turn. An Off report is dropped.
    if (off >= 0) {
      slot = off;
    } else {
      slot = radio2_cache_next;
      radio2_cache_next = (uint8_t)((radio2_cache_next + 1) % RADIO2_CACHE_SIZE);
    }
  }
  if (slot < 0) return;
  memcpy(radio2_cache[slot].prefix, id.pub_key, sizeof(radio2_cache[slot].prefix));
  radio2_cache[slot].radio2 = radio2;
}

Radio2DiscoverTrailer MyMesh::neighbourRadio2(const mesh::Identity& id) const {
  for (int i = 0; i < RADIO2_CACHE_SIZE; i++) {
    const Radio2CacheEntry& e = radio2_cache[i];
    if (e.radio2.state != Radio2DiscoverTrailer::Unknown
        && memcmp(e.prefix, id.pub_key, sizeof(e.prefix)) == 0) {
      return e.radio2;
    }
  }
  return Radio2DiscoverTrailer::unknown();
}

const MQTTRadio2Info* MyMesh::selfRadio2(MQTTRadio2Info& out, char* radio, size_t radio_size) {
  const mesh::RadioProfiles* profiles = _radio->profiles();
  if (!profiles || !profiles->enabled()
      || profiles->secondary.params.protocol != mesh::RadioProfileProtocol::MeshCore) {
    return nullptr;
  }
  const mesh::RadioProfileParams& p2 = profiles->secondary.params;
  MQTTMessageBuilder::formatRadioProfile(p2.freq, p2.bw, p2.sf, p2.cr, radio, radio_size);
  out.radio = radio;
  out.mode = profiles->secondary.mode == mesh::RadioProfileMode::RxTx ? "rxtx" : "rx";
  out.temporary = profiles->secondary_temporary;
  return &out;
}

void MyMesh::touchNeighbourHeard(const mesh::Identity& id,
                                 uint32_t heard_timestamp, float snr,
                                 int16_t rssi) {
#if MAX_NEIGHBOURS
  for (int i = 0; i < MAX_NEIGHBOURS; i++) {
    if (id.matches(neighbours[i].id)) {
      neighbours[i].heard_timestamp = heard_timestamp;
      neighbours[i].snr = (int8_t)(snr * 4);
      neighbours[i].rssi = rssi;
      return;
    }
  }
#endif
}

// A heard age is a wall-clock delta, so it only means something when both stamps
// share a clock epoch. An entry heard before the clock was set holds the unset
// default, which a synced clock turns into a ~2-year age; report those as
// unknown instead. See UPSTREAM_BUGS.md for the monotonic fix.
static bool neighborHeardAgeUsable(uint32_t heard_timestamp, uint32_t now_secs) {
  if (heard_timestamp == 0 || now_secs < heard_timestamp) return false;
  // Never synced: the stamp shares this clock's boot epoch, so the delta holds.
  if (now_secs < MQTTConnectionPolicy::kSyncedClockEpoch) return true;
  return heard_timestamp >= MQTTConnectionPolicy::kSyncedClockEpoch;
}

// Publish-ordering: usable ages first, then most recently heard, then stronger
// SNR, then pubkey. The JSON builder drops the tail if the buffer fills, so the
// head must be the most useful entries.
static bool neighborPublishEntryComesBefore(
    const MQTTMessageBuilder::NeighborsMessageEntry& lhs,
    const MQTTMessageBuilder::NeighborsMessageEntry& rhs) {
  if (lhs.heard_unknown != rhs.heard_unknown) {
    return !lhs.heard_unknown;
  }
  if (lhs.heard_secs_ago != rhs.heard_secs_ago) {
    return lhs.heard_secs_ago < rhs.heard_secs_ago;  // newer first
  }
  if (lhs.snr != rhs.snr) {
    return lhs.snr > rhs.snr;  // stronger first when equally recent
  }
  return strcmp(lhs.pubkey_hex, rhs.pubkey_hex) < 0;
}

#if defined(ESP_PLATFORM)
// Neighbors allocations prefer PSRAM where it exists and otherwise come from
// internal DRAM, so MQTT_NEIGHBORS_WITHOUT_PSRAM boards can build the table too.
#if defined(BOARD_HAS_PSRAM)
static const uint32_t kNeighborsAllocCaps = MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT;
#else
static const uint32_t kNeighborsAllocCaps = MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT;
#endif

static void* neighborsAlloc(size_t size) {
  if (size == 0) return nullptr;
  void* p = heap_caps_malloc(size, kNeighborsAllocCaps);
#if defined(BOARD_HAS_PSRAM)
  if (!p) p = heap_caps_malloc(size, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
#endif
  return p;
}

static void neighborsFree(void* ptr) {
  if (ptr) heap_caps_free(ptr);
}

// ArduinoJson v7 JsonDocument has no real capacity cap (DynamicJsonDocument(N)
// is a no-op shim), so soft-cap peak pool growth to NEIGHBORS_DOC_POOL_BUDGET.
// used only rises on allocate - conservative for this single-shot doc (overflow
// path removes+breaks, so no further growth after free).
struct NeighborsDocAllocator : ArduinoJson::Allocator {
  size_t used = 0;
  static const size_t kBudget = MQTTBridge::NEIGHBORS_DOC_POOL_BUDGET;

  void* allocate(size_t size) override {
    if (used >= kBudget || size > kBudget - used) return nullptr;
    void* p = neighborsAlloc(size);
    if (p) used += size;
    return p;
  }

  void deallocate(void* ptr) override {
    neighborsFree(ptr);
  }

  void* reallocate(void* ptr, size_t new_size) override {
    size_t old_size = ptr ? heap_caps_get_allocated_size(ptr) : 0;
    size_t next_used = (used >= old_size) ? (used - old_size) : 0;
    if (next_used >= kBudget || new_size > kBudget - next_used) return nullptr;
    void* p = heap_caps_realloc(ptr, new_size, kNeighborsAllocCaps);
#if defined(BOARD_HAS_PSRAM)
    if (!p) p = heap_caps_realloc(ptr, new_size, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
#endif
    if (p) used = next_used + new_size;
    return p;
  }
};
#else
static void* neighborsAlloc(size_t size) { return size ? malloc(size) : nullptr; }
static void neighborsFree(void* ptr) { free(ptr); }
#endif

// Build the neighbors-table JSON and hand it to the bridge, then reschedule.
void MyMesh::finishNeighborDiscover() {
  char self_pubkey_hex[65];
  mesh::Utils::toHex(self_pubkey_hex, self_id.pub_key, PUB_KEY_SIZE);

  char timestamp[40];
  MQTTMessageBuilder::formatIsoTimestampForMqtt(getRTCClock()->getCurrentTime(), 0, nullptr, timestamp, sizeof(timestamp));

  // The entry table plus one hex string each reaches ~4.5 KB at MAX_NEIGHBOURS,
  // which does not fit the mesh loop task's 8 KB stack, so both share a single
  // heap block sized to this pass. Publishing is skipped if either alloc fails.
  const int publish_count = neighbor_discover_publish_count;
  const size_t hex_size = PUB_KEY_SIZE * 2 + 1;
  const size_t entries_bytes =
    sizeof(MQTTMessageBuilder::NeighborsMessageEntry) * publish_count;
  // Each entry's radio2 (MediaMesh) report and its "MHz,kHz,SF,CR" text.
  const size_t radio2_text_size = 48;
  const size_t radio2_bytes = sizeof(MQTTRadio2Info) * publish_count;
  void* scratch = neighborsAlloc(entries_bytes + radio2_bytes
                                 + (hex_size + radio2_text_size) * publish_count);
  char* json_buf = (char*)neighborsAlloc(MQTTBridge::NEIGHBORS_JSON_BUFFER_SIZE);

  if (json_buf && (scratch || publish_count == 0)) {
    auto* entries = (MQTTMessageBuilder::NeighborsMessageEntry*)scratch;
    auto* radio2_infos = (MQTTRadio2Info*)((char*)scratch + entries_bytes);
    char* pubkey_hex = (char*)scratch + entries_bytes + radio2_bytes;
    char* radio2_text = pubkey_hex + hex_size * publish_count;
    uint32_t now_secs = getRTCClock()->getCurrentTime();

    for (int i = 0; i < publish_count; i++) {
      auto& entry = neighbor_discover_metadata[i];
      char* hex = &pubkey_hex[i * hex_size];
      mesh::Utils::toHex(hex, neighbor_discover[i].id.pub_key, PUB_KEY_SIZE);
      entries[i].pubkey_hex = hex;
      entries[i].snr = entry.snr / 4.0f;
      entries[i].rssi = entry.rssi;
      bool heard_known = neighborHeardAgeUsable(entry.heard_timestamp, now_secs);
      entries[i].heard_unknown = !heard_known;
      entries[i].heard_secs_ago = heard_known ? (now_secs - entry.heard_timestamp) : 0;
      entries[i].scopes = neighbor_discover_scopes[i];
      entries[i].radio2 = radio2InfoFor(neighbor_discover_radio2[i], radio2_infos[i],
                                        &radio2_text[i * radio2_text_size], radio2_text_size);
      switch (entry.status) {
        case ND_RESPONDED:   entries[i].status = "responded"; break;
        case ND_SEND_FAILED: entries[i].status = "send_failed"; break;
        default:             entries[i].status = "timeout"; break;
      }
    }

    // insertion sort: most useful first (JSON builder drops the tail on overflow)
    for (int i = 1; i < publish_count; i++) {
      MQTTMessageBuilder::NeighborsMessageEntry entry = entries[i];
      int j = i;
      while (j > 0 && neighborPublishEntryComesBefore(entry, entries[j - 1])) {
        entries[j] = entries[j - 1];
        j--;
      }
      entries[j] = entry;
    }

#if defined(ESP_PLATFORM)
    NeighborsDocAllocator doc_alloc;
    JsonDocument doc(&doc_alloc);
#else
    JsonDocument doc;
#endif
    MQTTRadio2Info self_radio2;
    char self_radio2_text[48];
    int json_len = MQTTMessageBuilder::buildNeighborsMessage(
      doc, neighbor_discover_origin, self_pubkey_hex, timestamp, self_scopes_buf,
      self_default_scope_buf, entries, publish_count,
      json_buf, MQTTBridge::NEIGHBORS_JSON_BUFFER_SIZE,
      neighbor_discover_count, neighbor_discover_queried_count,
      neighbor_discover_truncated,
      selfRadio2(self_radio2, self_radio2_text, sizeof(self_radio2_text)));

    if (json_len > 0 && mqtt_bridge) {
      const uint8_t slots = mqttNeighborsSlotMask(
          _cli.getObserverPrefs(), RUNTIME_MQTT_SLOTS, neighbor_discover_periodic);
      mqtt_bridge->requestPublishNeighbors(json_buf, (size_t)json_len, slots);
    }
  }

  neighborsFree(scratch);
  neighborsFree(json_buf);

  clearNeighborDiscoverState();
  if (mqttNeighborsCollectionEnabled(_cli.getObserverPrefs(), RUNTIME_MQTT_SLOTS)) {
    next_neighbors_publish = futureMillis(_cli.getObserverPrefs()->mqtt_neighbors_interval);
  }
}

void MyMesh::clearNeighborDiscoverState() {
  neighbor_discover_active = false;
  neighbor_discover_count = 0;
  neighbor_discover_next = 0;
  neighbor_discover_publish_count = 0;
  neighbor_discover_queried_count = 0;
  neighbor_discover_json_size = 0;
  neighbor_discover_truncated = false;
  neighbor_discover_until = 0;
  neighbor_discover_request = NULL;
}

// Drop a periodic scope pass whose collection was switched off mid-run, so it
// stops spending airtime on a snapshot no slot would receive. A request already
// on air is left to finish; with the pass inactive its callbacks ignore it.
void MyMesh::abortNeighborDiscover() {
  cancelNeighborDiscoverRequest();
  clearNeighborDiscoverState();
  next_neighbors_publish = 0;
}

// Advance the newest-first scope-query phase. Keep only one request in flight so
// its responder gets a clear reply opportunity and the packet pool stays free.
void MyMesh::loopNeighborDiscover() {
  if (!neighbor_discover_active) return;

  if (neighbor_discover_next >= neighbor_discover_count) {
    finishNeighborDiscover();
    return;
  }
  if ((size_t)neighbor_discover_next >= NEIGHBOR_SCOPE_RESULTS) {
    neighbor_discover_truncated = true;
    finishNeighborDiscover();
    return;
  }

  auto& entry = neighbor_discover_metadata[neighbor_discover_next];
  if (entry.status == ND_QUEUED) {
    if (!millisHasNowPassed(neighbor_discover_until)) return;
    if (cancelNeighborDiscoverRequest()) {
      entry.status = ND_SEND_FAILED;
      completeNeighborDiscoverEntry();
      return;
    }
    if (neighbor_discover_request && isCurrentOutbound(neighbor_discover_request)) {
      neighbor_discover_until = futureMillis(neighborDiscoverQueryTimeoutMs(neighbor_discover_request->radio_profile));
      return;
    }
    neighbor_discover_request = NULL;  // packet manager already shed it
    entry.status = ND_SEND_FAILED;
    completeNeighborDiscoverEntry();
    return;
  }
  if (entry.status == ND_PENDING) {
    if (!millisHasNowPassed(neighbor_discover_until)) return;
    entry.status = ND_TIMEOUT;
    completeNeighborDiscoverEntry();
    return;
  }
  if (entry.status == ND_RESPONDED || entry.status == ND_SEND_FAILED
      || entry.status == ND_TIMEOUT) {
    completeNeighborDiscoverEntry();
    return;
  }
  if (entry.status != ND_UNSENT) {
    neighbor_discover_next++;
    return;
  }

  uint32_t tag;
  mesh::Packet* request = sendAnonRegionsReq(
      neighbor_discover[neighbor_discover_next].id, tag);
  if (request) {
    entry.tag = tag;
    entry.status = ND_QUEUED;
    neighbor_discover_request = request;
    neighbor_discover_until = futureMillis(NEIGHBOR_DISCOVER_QUEUE_TIMEOUT_MS);
  } else {
    entry.status = ND_SEND_FAILED;
    completeNeighborDiscoverEntry();
  }
}

// Shared precondition for starting a discovery: usable buffers + bridge running.
// PSRAM builds size their neighbors buffers for PSRAM, so a board whose PSRAM
// failed to init must not silently spend that much internal DRAM here.
// MQTT_NEIGHBORS_WITHOUT_PSRAM builds are already sized for internal DRAM.
bool MyMesh::neighborDiscoverReady(char* reply) {
#if defined(ESP_PLATFORM) && defined(BOARD_HAS_PSRAM)
  if (!psramFound()) { strcpy(reply, "Err - PSRAM not available"); return false; }
#endif
  if (!mqtt_bridge || !mqtt_bridge->isRunning()) { strcpy(reply, "Err - MQTT bridge not running"); return false; }
  return true;
}

// Snapshot the neighbor table newest-first. loopNeighborDiscover() emits one
// anon-regions query at a time so hidden responders do not reply as a burst.
bool MyMesh::startNeighborDiscover(char* reply, bool periodic) {
  if (neighbor_discover_active) {
    strcpy(reply, "Err - neighbor discover already active");
    return false;
  }
  if (!neighborDiscoverReady(reply)) {
    return false;  // reply already set
  }

  // Select in the exact original stable order without putting another full
  // 254-entry table on the loop stack. The live cache is only mutated on this
  // mesh task, so it remains stable during this synchronous snapshot step.
  static_assert(MAX_NEIGHBOURS <= 255, "Snapshot indexes and count must fit one byte");
  uint8_t order[MAX_NEIGHBOURS];
  neighbor_discover_count = 0;
  for (int i = 0; i < MAX_NEIGHBOURS; i++) {
    if (neighbours[i].heard_timestamp > 0) {
      order[neighbor_discover_count++] = (uint8_t)i;
    }
  }

  for (int i = 1; i < neighbor_discover_count; i++) {
    const uint8_t entry_index = order[i];
    const auto& entry = neighbours[entry_index];
    int j = i;
    while (j > 0) {
      const auto& rhs = neighbours[order[j - 1]];
      bool before = entry.heard_timestamp > rhs.heard_timestamp
        || (entry.heard_timestamp == rhs.heard_timestamp && entry.snr > rhs.snr)
        || (entry.heard_timestamp == rhs.heard_timestamp && entry.snr == rhs.snr
            && memcmp(entry.id.pub_key, rhs.id.pub_key, PUB_KEY_SIZE) < 0);
      if (!before) break;
      order[j] = order[j - 1];
      j--;
    }
    order[j] = entry_index;
  }

  memset(neighbor_discover_metadata, 0, sizeof(neighbor_discover_metadata));
  memset(neighbor_discover_radio2, 0, sizeof(neighbor_discover_radio2));  // Unknown
  for (int i = 0; i < neighbor_discover_count; i++) {
    const auto& source = neighbours[order[i]];
    neighbor_discover[i].id = source.id;
    if ((size_t)i < NEIGHBOR_SCOPE_RESULTS) {
      auto& metadata = neighbor_discover_metadata[i];
      metadata.heard_timestamp = source.heard_timestamp;
      metadata.snr = source.snr;
      metadata.rssi = source.rssi;
      metadata.status = ND_UNSENT;
      neighbor_discover_radio2[i] = neighbourRadio2(source.id);
    }
  }

  memset(neighbor_discover_scopes, 0, sizeof(neighbor_discover_scopes));
  neighbor_discover_next = 0;
  resetNeighborDiscoverJsonBudget();
  neighbor_discover_periodic = periodic;
  neighbor_discover_active = true;
  neighbor_discover_until = 0;
  neighbor_discover_request = NULL;

  if (neighbor_discover_count == 0) {
    finishNeighborDiscover();
    strcpy(reply, "OK - neighbor discover started (0 neighbors, self only)");
  } else {
    loopNeighborDiscover();  // queue the first request now
    sprintf(reply, "OK - neighbor discover started (%u neighbors)", (unsigned)neighbor_discover_count);
  }
  return true;
}
#endif // WITH_MQTT_NEIGHBORS

#ifdef WITH_UDP_BRIDGE
bool MyMesh::ensureUDPBridge() {
  if (!udp_bridge) {
    udp_bridge = new (std::nothrow) UDPBridge(
        &_prefs, _mgr, getRTCClock(), &udp_bridge_settings.prefs());
    if (!udp_bridge) return false;
    configureBridgeFilter(udp_bridge);
  }
  return true;
}

bool MyMesh::isUDPBridgeNetworkEnabled() const {
  if (!udp_bridge_settings.healthy() || !udp_bridge_settings.prefs().enabled
      || udp_network_paused) return false;
#if defined(NETWORK_PREFER_ETHERNET)
  const bool wired = wiredLanReady();
#else
  constexpr bool wired = false;
#endif
  if (!wired && (mesh::wireless::control().masterOff()
      || mesh::wireless::control().pendingDisable(mesh::wireless::WiFi)
      || mesh::wireless::control().backgroundBlocked(mesh::wireless::WiFi))) return false;
  const size_t secret_length = strnlen(_prefs.bridge_secret, sizeof(_prefs.bridge_secret));
  if (secret_length == 0 || secret_length >= sizeof(_prefs.bridge_secret)) return false;
  for (const auto& peer : udp_bridge_settings.prefs().peers) {
    if (peer.enabled()) return true;
  }
  return false;
}

bool MyMesh::setUDPBridgeNetworkState(bool enabled) {
  udp_network_paused = !enabled;
  udp_station_retry_at = 0;
  if (!enabled) {
    if (udp_bridge) udp_bridge->serviceNetwork(false);
    mesh::wifi::coordinator().setStationLease(mesh::wifi::StationOwner::UdpBridge, false);
  } else {
    serviceUDPBridge();
  }
  return true;  // Saved intent may wait for WiFi, credentials or OTA ownership.
}

bool MyMesh::setUDPBridgePrefs(const mesh::bridge::udp::Prefs& value) {
  if (!mesh::bridge::udp::validPrefs(value)) return false;
  // Allocate before committing enabled intent. A failed allocation must not
  // report a working saved change or disturb the old socket and preferences.
  const bool had_transport = udp_bridge != nullptr;
  if (value.enabled && !ensureUDPBridge()) return false;
  if (!udp_bridge_settings.setPrefs(value)) {
    if (!udp_bridge_settings.healthy()) setUDPBridgeNetworkState(false);
    if (!had_transport) { delete udp_bridge; udp_bridge = nullptr; }
    return false;
  }
  if (udp_bridge) udp_bridge->end();
  if (!value.enabled) {
    delete udp_bridge;
    udp_bridge = nullptr;
  }
  udp_station_retry_at = 0;
  udp_network_paused = false;
  serviceUDPBridge();
  return true;
}

void MyMesh::formatUDPBridgeStatus(char* reply, size_t capacity) {
  if (!reply || !capacity) return;
  const auto& prefs = udp_bridge_settings.prefs();
  uint8_t peers = 0;
  for (const auto& peer : prefs.peers) if (peer.enabled()) ++peers;
  const size_t secret_length = strnlen(_prefs.bridge_secret, sizeof(_prefs.bridge_secret));
  const auto& control = mesh::wireless::control();
#if defined(NETWORK_PREFER_ETHERNET)
  const bool wired = wiredLanReady();
  const auto ip = wired ? mesh::lan::localIP() : WiFi.localIP();
#else
  constexpr bool wired = false;
  const auto ip = WiFi.localIP();
#endif
  const char* reason = !udp_bridge_settings.healthy() ? "prefs-error"
      : !prefs.enabled ? "off"
      : !wired && (control.masterOff() || control.pendingDisable(mesh::wireless::WiFi)
          || control.blocked(mesh::wireless::WiFi)) ? "wifi-paused"
      : _cli.getBoard()->isOTAUpdateRunning() ? "ota-paused"
      : udp_network_paused ? "paused"
      : !secret_length || secret_length >= sizeof(_prefs.bridge_secret) ? "no-secret"
      : !peers ? "no-peers"
      : wired ? (udp_bridge ? nullptr : "no-memory")
      : (WiFi.getMode() & WIFI_AP) ? "ap-mode"
      : WiFi.getMode() != WIFI_STA || WiFi.status() != WL_CONNECTED
          || static_cast<uint32_t>(WiFi.localIP()) == 0 ? "disconnected"
      : !udp_bridge ? "no-memory" : nullptr;
  const uint32_t address = static_cast<uint32_t>(ip);
  const auto* octets = reinterpret_cast<const uint8_t*>(&address);
  if (reason) {
    snprintf(reply, capacity, "> %s ip=%u.%u.%u.%u port=%u peers=%u", reason,
        octets[0], octets[1], octets[2], octets[3], unsigned(prefs.port), unsigned(peers));
  } else {
    udp_bridge->formatStatus(reply, capacity);
  }
}

void MyMesh::formatUDPBridgeStats(const char* page, char* reply, size_t capacity) {
  if (udp_bridge) udp_bridge->formatStats(page, reply, capacity);
  else snprintf(reply, capacity, "> off; no UDP bridge counters allocated");
}

bool MyMesh::sendUDPBridgeTest(uint8_t peer_index, uint32_t nonce) {
  serviceUDPBridge();
  return udp_bridge && udp_bridge->sendTest(peer_index, nonce);
}

bool MyMesh::resetUDPBridgeStats() {
  if (udp_bridge) udp_bridge->resetStats();
  return true;
}

void MyMesh::serviceUDPBridge() {
  const bool requested = isUDPBridgeNetworkEnabled()
      && !_cli.getBoard()->isOTAUpdateRunning();
#if defined(NETWORK_PREFER_ETHERNET)
  if (requested && wiredLanReady()) {
    mesh::wifi::coordinator().setStationLease(mesh::wifi::StationOwner::UdpBridge, false);
    if (!ensureUDPBridge()) return;
    udp_bridge->serviceNetwork(true, static_cast<uint32_t>(mesh::lan::localIP()),
        static_cast<uint32_t>(mesh::lan::subnetMask()));
    udp_bridge->loop();
    return;
  }
#endif
  mesh::wifi::coordinator().setStationLease(mesh::wifi::StationOwner::UdpBridge, requested);
  if (!requested) {
    if (udp_bridge) udp_bridge->serviceNetwork(false);
    return;
  }
  if (!ensureUDPBridge()) return;
  wifi_mode_t sdk_mode = WIFI_MODE_NULL;
  const bool station_ready = WiFi.getMode() == WIFI_STA
      && esp_wifi_get_mode(&sdk_mode) == ESP_OK && sdk_mode == WIFI_MODE_STA
      && WiFi.status() == WL_CONNECTED && static_cast<uint32_t>(WiFi.localIP()) != 0;
  udp_bridge->serviceNetwork(station_ready, static_cast<uint32_t>(WiFi.localIP()),
      static_cast<uint32_t>(WiFi.subnetMask()));
  if (station_ready) {
    udp_bridge->loop();
    return;
  }
  // An AP, setup portal, OTA uploader or MQTT worker owns its WiFi lifecycle.
  // UDP may share its connected station, but never reconnects underneath it.
#ifdef WITH_MQTT_BRIDGE
  if (mqtt_bridge && (mqtt_bridge->isRunning() || mqtt_bridge->isStopping())) return;
#endif
#ifdef WITH_WEBCONFIG
  // A LAN/connecting listener follows this station owner. An explicit setup
  // AP, active recovery browser or draining request retains its own link.
  if (_webconfig && !_webconfig->prepareStationOwner()) return;
#endif
  if (!mesh::wifi::stationMutationAllowed()) return;
  if (!millisHasNowPassed(udp_station_retry_at)) return;
  udp_station_retry_at = millis() + 15000U;
  mesh::wifi::Credentials credentials;
#ifdef WITH_MQTT_BRIDGE
  const auto* legacy = _cli.getObserverPrefs();
  const auto state = mesh::wifi::resolveCredentials(credentials,
      legacy ? legacy->wifi_ssid : nullptr, legacy ? legacy->wifi_password : nullptr,
      legacy ? legacy->wifi_power_save : mesh::wifi::kDefaultPowerSave);
#else
  const auto state = mesh::wifi::resolveCredentials(credentials);
#endif
  if (state != mesh::wifi::CredentialState::Ready) return;
  WiFi.persistent(false);
  if (!WiFi.mode(WIFI_STA) || mesh::wifi::applyProtocolMask(WIFI_IF_STA) != ESP_OK) return;
  mesh::wifi::setStationAutoReconnect(true);
  const uint8_t power_save = mesh::wifi::effectivePowerSave(credentials.power_save, false,
      mesh::wifi::espNowChannelConstrained());
  const wifi_ps_type_t mode = power_save == mesh::wifi::kPowerSaveNone ? WIFI_PS_NONE
      : power_save == mesh::wifi::kPowerSaveMax ? WIFI_PS_MAX_MODEM : WIFI_PS_MIN_MODEM;
  (void)WiFi.setSleep(mode);
  mesh::wifi::applyStationPowerSave(mode);
  mesh::wifi::beginStation(credentials.ssid, credentials.password);
}
#endif

// To check if there is pending work
#if defined(ESP32_PLATFORM)
void MyMesh::serviceIdleWiFi() {
#if (defined(WITH_WEBCONFIG) || defined(WITH_MQTT_BRIDGE) || defined(WITH_ESPNOW_BRIDGE) || defined(WITH_UDP_BRIDGE) \
    || defined(LIGHTWEIGHT_WIFI_OTA) || (defined(ADMIN_PASSWORD) && !defined(DISABLE_WIFI_OTA))) \
    && (!defined(MESH_PRIMARY_ESPNOW) || !MESH_PRIMARY_ESPNOW) \
    && (!defined(MESH_ESPNOW_RADIO) || !MESH_ESPNOW_RADIO)
  if (_cli.getBoard()->isOTAUpdateRunning()) return;
#ifdef WITH_UDP_BRIDGE
  if (isUDPBridgeNetworkEnabled()) return;
#endif
  if (mesh::wifi::coordinator().hasStationLease(mesh::wifi::StationOwner::Ota)) return;
#ifdef WITH_WEBCONFIG
  if (isWebConfigActive()) return;
#endif
#ifdef WITH_MQTT_BRIDGE
  if (_ota_update_at) return;
  // The MQTT worker owns physical shutdown and resume.
  // Never race its Core 0 Arduino/SDK interface transition from this loop.
  if (mqtt_bridge && (mqtt_bridge->isRunning() || mqtt_bridge->isStopping())) return;
#endif
#ifdef WITH_ESPNOW_BRIDGE
  if (isEspNowBridgeRunning()) return;
#endif
  // MQTT shutdown and WebConfig-to-OTA handoff retain STA intentionally.
  // Reclaim it only after the last live owner is gone, using Arduino first
  // so its private initialized/started cache agrees with the SDK driver.
  if (WiFi.getMode() == WIFI_OFF && WiFi.channel() > 0
      && !WiFi.mode(WIFI_STA)) return;
  wifi_mode_t sdk_mode = WIFI_MODE_NULL;
  if (WiFi.getMode() == WIFI_OFF && esp_wifi_get_mode(&sdk_mode) != ESP_OK) return;
  WiFi.setAutoReconnect(false);
  WiFi.disconnect(false, false);
  if (!WiFi.mode(WIFI_OFF)) return;
  // A pure IDF ESP-NOW owner never created an Arduino facade, making OFF a
  // no-op there. The ownership checks above also protect that startup path.
  if (esp_wifi_get_mode(&sdk_mode) == ESP_OK) {
    esp_wifi_stop();
    esp_wifi_deinit();
  }
#endif
}
#endif

bool MyMesh::hasPendingWork() const {
  return pendingWorkReason() != 0;
}

#if defined(ESP32_PLATFORM) && defined(HELTEC_LORA_V4)
bool MyMesh::hasV4RepeaterWorkDue() const {
  if (hasOutbound() || hasQueuedWorkDue() || hasRetryWorkDue()
      || pending_self_advert || deferred_cli_command.pending
      || _cli.hasPendingRadioSettings() || hasPendingOtaApply()) return true;
#ifdef WITH_BLE_BRIDGE
  if (ble_bridge.isRunning()) return true;
#endif
#if defined(WITH_BRIDGE) || defined(WITH_UDP_BRIDGE)
  if (isBridgeRunning()) return true;
#endif
#if MESH_USB_CONSOLE_COOPERATIVE
  if (hasPendingSerialOutput()) return true;
#endif
  return false;
}
#endif

mesh::powerdiag::Mask MyMesh::pendingWorkReason(bool allow_rs232_cpu_idle) const {
  using mesh::powerdiag::mask;
  using mesh::powerdiag::Reason;
  // Keep the original guard order and short circuit: diagnostics must not
  // probe additional hardware or change which work keeps the MCU awake.
  if (!canIdleDualRadio()) return mask(Reason::DualRadio);
  if (hasPendingOtaApply()) return mask(Reason::Ota);
#ifdef WITH_BLE_BRIDGE
  if (ble_bridge.isRunning()) return mask(Reason::Bridge);
#endif
#ifdef WITH_UDP_BRIDGE
  if (isUDPBridgeRunning()) return mask(Reason::Bridge);
#endif
#if defined(ESP32_PLATFORM)
  if (mesh::wifi::coordinator().hasStationLease(mesh::wifi::StationOwner::Ota)) return mask(Reason::Network);
#endif
#ifdef WITH_WEBCONFIG
  if (isWebConfigActive() && (webConfigOwnsWiFi()
      || _webconfig->isNetworkForegroundActive(millis()))) return mask(Reason::Network);
#endif
#if defined(ESP32_PLATFORM) \
    && (defined(WITH_WEBCONFIG) || defined(WITH_MQTT_BRIDGE) || defined(WITH_ESPNOW_BRIDGE) || defined(WITH_UDP_BRIDGE) \
        || defined(LIGHTWEIGHT_WIFI_OTA) || (defined(ADMIN_PASSWORD) && !defined(DISABLE_WIFI_OTA))) \
    && (!defined(MESH_PRIMARY_ESPNOW) || !MESH_PRIMARY_ESPNOW) \
    && (!defined(MESH_ESPNOW_RADIO) || !MESH_ESPNOW_RADIO)
  // Cleanup may fail while the Arduino facade already reports OFF. Require
  // the live SDK driver to be gone before permitting manual light sleep.
  wifi_mode_t sdk_mode = WIFI_MODE_NULL;
  if (esp_wifi_get_mode(&sdk_mode) != ESP_ERR_WIFI_NOT_INIT) return mask(Reason::Network);
#endif
#if defined(WITH_WEBCONFIG) || defined(ETHERNET_ENABLED)
  if (_local_cli_output.busy()) return mask(Reason::SerialIO);
#endif
  if (deferred_cli_command.pending || pending_self_advert || _cli.hasActiveUserGpioTimer()
      || _cli.hasPendingRadioSettings()) return mask(Reason::Scheduled);
#if defined(WITH_BRIDGE)
  const AbstractBridge* active_bridge = activeBridge();
  if (active_bridge && active_bridge->isRunning()) {
#if defined(WITH_RS232_BRIDGE)
    if (!allow_rs232_cpu_idle || active_bridge != bridge) return mask(Reason::Bridge);
#else
    return mask(Reason::Bridge);
#endif
  }
#ifdef WITH_MQTT_BRIDGE
  if (mqtt_bridge && mqtt_bridge->isStopping()) return mask(Reason::BridgeCleanup);
#endif
#if defined(WITH_MQTT_BRIDGE) && defined(WITH_RS232_BRIDGE)
  if (!allow_rs232_cpu_idle && isRs232BridgeRunning()) return mask(Reason::Bridge);
#endif
#if defined(WITH_RS232_BRIDGE)
  // A partial GPS release/claim is not a completed standby. Never allow MCU
  // sleep while its UART ownership remains unresolved, even if end stopped RX.
  if (!allow_rs232_cpu_idle && active_rs232_bridge_uart != 0) return mask(Reason::BridgeCleanup);
  if (bridge && rs232BridgeEnabled() && bridge->powerWakeDelayMs(millis()) == 0) return mask(Reason::BridgeWake);
#endif
#if defined(WITH_ESPNOW_BRIDGE) \
    && (defined(WITH_MQTT_BRIDGE) || defined(WITH_RS232_BRIDGE))
  if (espnow_bridge.isRunning()) return mask(Reason::Bridge);
#endif
#endif
#if !defined(WITH_RS232_BRIDGE)
  (void)allow_rs232_cpu_idle;
#endif
  if (radio_driver.isWatchdogObserving()) return mask(Reason::RadioWatchdog);
  uint32_t noise_floor_delay_ms;
  if (getNextNoiseFloorWakeDelay(noise_floor_delay_ms) && noise_floor_delay_ms == 0)
    return mask(Reason::Calibration);
  if (hasQueuedWorkDue()) return mask(Reason::Queue);
  if (hasRetryWorkDue()) return mask(Reason::Retry);
  if (isMillisTimerDue(next_flood_advert) || isMillisTimerDue(next_local_advert)
      || isMillisTimerDue(radio2_flood_advert.sleepDeadline(radio2FloodAdvertEligible())))
    return mask(Reason::Scheduled);
  if (isMillisTimerDue(dirty_contacts_expiry)) return mask(Reason::Scheduled);
  if (isMillisTimerDue(next_recent_repeater_sweep)) return mask(Reason::Scheduled);
  if (_prefs.battery_alert_enabled && isMillisTimerDue(next_battery_alert_check)) return mask(Reason::Scheduled);
  return hasScheduledRadioWorkDue() ? mask(Reason::Scheduled) : 0;
}
