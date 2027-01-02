#pragma once
#include <helpers/AGCDefaults.h>

#include "Mesh.h"
#include <helpers/IdentityStore.h>
#include <helpers/SensorManager.h>
#include <helpers/ClientACL.h>
#include <helpers/MQTTPresets.h>  // For MAX_MQTT_SLOTS (used in NodePrefs struct layout)
#include <helpers/MQTTPrefs.h>
#include <helpers/PrefsSaveRouting.h>
#include <helpers/RegionMap.h>
#include <helpers/ConfigSerializer.h>
#include <helpers/bridges/ESPNowBridgeFormat.h>
#include <helpers/CommonRadioPrefs.h>
#include <helpers/DynamicConfigSerializer.h>
#include <helpers/RepeaterRadioTiming.h>
#include <helpers/DiscoveryResponsePrefs.h>
#include <helpers/UnscopedFloodLimits.h>
#include <helpers/TelemetryHistoryConfig.h>
#if MESH_ENABLE_TELEMETRY_HISTORY
#include <helpers/VoltageHistoryIntervals.h>
#endif
#include <helpers/RadioProfileCLI.h>
#include <helpers/RadioPresetConfig.h>
#if MESH_ENABLE_RADIO_PRESETS
#include <helpers/RadioPresetCLI.h>
#endif
#include <helpers/MorseReplyHandoff.h>
#include <helpers/WirelessControl.h>
#include <helpers/esp32/SetupWiFiAccess.h>
#include <helpers/FleetCommand.h>
#include <helpers/BatteryForwarding.h>
#include <helpers/EmergencyPowerConfig.h>
#include <helpers/EmergencyPowerPolicy.h>
#if MESH_ENABLE_EMERGENCY_POWER || MESH_ENABLE_RELAY_DAYLIGHT
#include <helpers/OperatingSchedule.h>
#endif
#if defined(NRF52_PLATFORM) && defined(OTA_SD_STORE)
#include <helpers/SdCardCLI.h>
#endif
#if defined(WITH_UDP_BRIDGE)
#include <helpers/UDPBridgePrefs.h>
#endif
#if MESH_ENABLE_FLEET_CONTROL
#include <helpers/FleetChannel.h>
#endif

#ifndef DEFAULT_CAD_ENABLED
  #define DEFAULT_CAD_ENABLED 0
#endif
#ifndef DEFAULT_POWERSAVING_ENABLED
  #define DEFAULT_POWERSAVING_ENABLED 1
#endif

#if defined(ESP32_PLATFORM) || defined(USER_GPIO_CONTROL)
#include <helpers/UserGpio.h>
#endif

#if defined(WITH_RS232_BRIDGE) || defined(WITH_ESPNOW_BRIDGE) || defined(WITH_MQTT_BRIDGE) || defined(WITH_UDP_BRIDGE) || defined(WITH_NRF52_WIRELESS_BRIDGE)
#define WITH_BRIDGE
#endif

#if defined(WITH_RS232_BRIDGE) && !defined(WITH_RS232_BRIDGE_UART)
#define WITH_RS232_BRIDGE_UART 1
#endif

#define ADVERT_LOC_NONE       0
#define ADVERT_LOC_SHARE      1
#define ADVERT_LOC_PREFS      2

static constexpr uint8_t DEFAULT_ADVERT_LOC_POLICY = ADVERT_LOC_PREFS;

#define LOOP_DETECT_OFF       0
#define LOOP_DETECT_MINIMAL   1
#define LOOP_DETECT_MODERATE  2
#define LOOP_DETECT_STRICT    3

#define RETRY_PRESET_INFRA    0
#define RETRY_PRESET_ROOFTOP  1
#define RETRY_PRESET_MOBILE   2
#define RETRY_PRESET_CUSTOM   0xFF

#define DIRECT_RETRY_INFRA_BASE_MS      275
#define DIRECT_RETRY_INFRA_COUNT          4
#define DIRECT_RETRY_INFRA_STEP_MS      150
#define DIRECT_RETRY_INFRA_MARGIN_X4     60

#define DIRECT_RETRY_ROOFTOP_BASE_MS    175
#define DIRECT_RETRY_ROOFTOP_COUNT       15
#define DIRECT_RETRY_ROOFTOP_STEP_MS    100
#define DIRECT_RETRY_ROOFTOP_MARGIN_X4   20

#define DIRECT_RETRY_MOBILE_BASE_MS     175
#define DIRECT_RETRY_MOBILE_COUNT        15
#define DIRECT_RETRY_MOBILE_STEP_MS      50
#define DIRECT_RETRY_MOBILE_MARGIN_X4     0
#define DIRECT_RETRY_RECENT_DEFAULT       1

#define FLOOD_RETRY_INFRA_COUNT           1
#define FLOOD_RETRY_INFRA_MAX_PATH        1

#define FLOOD_RETRY_ROOFTOP_COUNT         3
#define FLOOD_RETRY_ROOFTOP_MAX_PATH      2

#define FLOOD_RETRY_MOBILE_COUNT         15
#define FLOOD_RETRY_MOBILE_MAX_PATH       1
#define FLOOD_RETRY_ADVERT_DEFAULT        0
#define FLOOD_RETRY_GROUP_MAX_PATH_DEFAULT 1

#define BATTERY_ALERT_LOW_PERCENT_DEFAULT       25
#define BATTERY_ALERT_CRITICAL_PERCENT_DEFAULT  15

#ifndef FLOOD_RETRY_PREFIX_SLOTS
  #define FLOOD_RETRY_PREFIX_SLOTS        8
#endif
#ifndef FLOOD_RETRY_PREFIX_LEN
  #define FLOOD_RETRY_PREFIX_LEN          3
#endif
#ifndef FLOOD_RETRY_BRIDGE_BUCKETS
  #define FLOOD_RETRY_BRIDGE_BUCKETS      6
#endif
#ifndef FLOOD_RETRY_BUCKET_PREFIXES
  #define FLOOD_RETRY_BUCKET_PREFIXES     17
#endif
#ifndef FLOOD_RETRY_IGNORE_PREFIXES
  #define FLOOD_RETRY_IGNORE_PREFIXES     8
#endif
#ifndef FLOOD_RETRY_LIST_PREFIXES
  #define FLOOD_RETRY_LIST_PREFIXES       ((FLOOD_RETRY_IGNORE_PREFIXES > FLOOD_RETRY_BUCKET_PREFIXES) ? FLOOD_RETRY_IGNORE_PREFIXES : FLOOD_RETRY_BUCKET_PREFIXES)
#endif
#ifndef FLOOD_RETRY_LIST_TEXT_MAX
  #define FLOOD_RETRY_LIST_TEXT_MAX       (FLOOD_RETRY_LIST_PREFIXES * FLOOD_RETRY_PREFIX_LEN * 2 + FLOOD_RETRY_LIST_PREFIXES)
#endif
#ifndef COMMON_CLI_TMP_LEN
  #define COMMON_CLI_TMP_LEN              ((FLOOD_RETRY_LIST_TEXT_MAX > (PRV_KEY_SIZE * 2 + 4)) ? FLOOD_RETRY_LIST_TEXT_MAX : (PRV_KEY_SIZE * 2 + 4))
#endif

#ifndef FLOOD_CHANNEL_KEY_PREFIX_LEN
  #define FLOOD_CHANNEL_KEY_PREFIX_LEN    4
#endif
#define FLOOD_CHANNEL_HOPS_ALL            0xFF

#define DIRECT_RETRY_CR4_MIN_SNR_X4_DEFAULT  40
#define DIRECT_RETRY_CR5_MIN_SNR_X4_DEFAULT  30
#define DIRECT_RETRY_CR7_MIN_SNR_X4_DEFAULT  10
#define DIRECT_RETRY_CR8_MAX_SNR_X4_DEFAULT  10

#define DIRECT_RETRY_PREFS_MAGIC_0  0xD1
#define DIRECT_RETRY_PREFS_MAGIC_1  0x52

#define TELEMETRY_ACCESS_ALL  0
#define TELEMETRY_ACCESS_ACL  1

class NodePrefs : public ConfigSerializer { // persisted to file
public:
  float airtime_factor = 0;
  char node_name[32] = {};
  double node_lat = 0, node_lon = 0;
  char password[16] = {};
  float freq = 0;
  int8_t tx_power_dbm = 0;
  uint8_t disable_fwd = 0;
  uint16_t batt_fwd_suspend_mv = 0;
  uint16_t batt_fwd_resume_mv = 0;
  uint16_t batt_hibernate_mv = 0;
  uint8_t advert_interval = 0;       // minutes / 2
  uint8_t flood_advert_interval = 0; // hours
  float rx_delay_base = 0;
  float tx_delay_factor = 0;
  char guest_password[16] = {};
  char ro_password[16] = {};
  float direct_tx_delay_factor = 0;
  uint32_t guard = 0;
  uint8_t sf = 0;
  uint8_t cr = 0;
  uint8_t allow_read_only = 0;
  uint8_t multi_acks = 0;
  float bw = 0;
  uint8_t flood_max = 0;
  uint8_t flood_max_unscoped = 0;
  uint8_t flood_max_advert = 0;
  uint8_t unscoped_limits[17] = {};  // wire types plus the shared text override
  uint8_t interference_threshold = 0;
  uint8_t agc_reset_interval = mesh::agcDefaults::sx1262() ? 0 : 4;  // seconds / 4
  // Bridge settings
  uint8_t bridge_enabled = 0; // boolean
  uint16_t bridge_delay = 0;  // milliseconds (default 500 ms)
  uint8_t bridge_pkt_src = 0; // 0 = logTx, 1 = logRx (default logRx)
  uint32_t bridge_baud = 0;   // 9600, 19200, 38400, 57600, 115200 (default 115200)
  uint8_t bridge_channel = 0; // 1-13 for ESP-NOW or 1-3 for nRF52
#ifdef WITH_NRF52_WIRELESS_BRIDGE
  int8_t bridge_tx_power = 4;
#endif
#ifdef WITH_MQTT_BRIDGE
  uint8_t webconfig_autostart = 0;
#endif
  char bridge_secret[16] = {}; // for XOR encryption of bridge packets (ESP-NOW only)
  // Power setting
  uint8_t powersaving_enabled = DEFAULT_POWERSAVING_ENABLED ? 1 : 0; // 0 off, 1 on, 2 max
#if defined(ESP32_PLATFORM)
  uint16_t cpu_freq_mhz = 0; // 0=Auto; checked ESP32-only append-only footer
#endif
  uint8_t reboot_interval = 0; // hours, 0-255 (default 0=disable)
  // Gps settings
  uint8_t gps_enabled = 0;
  uint32_t gps_interval = 0; // seconds; 0 uses the 1-second default
  uint8_t advert_loc_policy = DEFAULT_ADVERT_LOC_POLICY;
  uint32_t discovery_mod_timestamp = 0;
  float adc_multiplier = 0;
  char owner_info[120] = {};
  // NOTE: member order below matches mcarper/keymindCascade (upstream/dev order).
  // It is in-memory only - /com_prefs is read/written field-by-field in loadPrefsInt/
  // savePrefs, whose canonical file order (identical to the flex fleet's through
  // offset 294, keymind retry tail at 295+) is what devices actually persist.
  uint8_t rx_boosted_gain = 0; // power settings
  uint8_t radio_fem_rxgain = 0; // LoRa FEM RX gain setting
  uint8_t path_hash_mode = 0;   // which path mode to use when sending
  uint8_t loop_detect = 0;
  uint8_t cad_enabled = 0;      // hardware Channel Activity Detection before TX (boolean)
  // LR2021 side-detector SFs are appended at /com_prefs offset 856. Their
  // in-memory placement here does not shift the established binary layout.
  uint8_t extra_sf[4] = {};
  uint8_t radio_fem_txgain = 0; // LoRa FEM TX gain; persisted at /com_prefs offset 860
  // Runtime USB packet output gate. Appended at /com_prefs offset 861 so
  // older images remain readable and merged standard builds keep the former
  // logging artifact's enabled-at-first-boot behavior.
  uint8_t usb_logging_enabled = 1;
  // USB diagnostics are opt-in independently of the packet output gate.
  // Appended after GPS sync cadence in /com_prefs, not beside usb_log.
  uint8_t usb_debug_enabled = 0;
  // Reuses reserved /com_prefs byte 123; 0xA1 on disk means enabled.
  uint8_t usb_logging_always = 0;
  // Repeater-only opt-in for routed trace diagnostics while repeat is off.
  // Appended after usb_debug in /com_prefs; existing images stay disabled.
  uint8_t trace_when_repeat_off = 0;
  // Independent repeater reply gates: bit 0=node, bit 1=anonymous regions.
  // Stored in a checked extension before the platform-specific EOF footer.
  uint8_t discovery_responses = 3;
#if MESH_ENABLE_TELEMETRY_HISTORY
  mesh::VoltageHistoryIntervals voltage_history_intervals;
#endif
  // Zero preserves the default automatic radio2 flood advert. The exact 0xA5
  // marker at legacy padding byte 79 disables it.
  uint8_t radio2_flood_advert_disabled = 0;
  // Runtime UART choice for merged RS-232 repeater artifacts. Appended at
  // /com_prefs offset 862; single-UART builds keep their compiled port here.
  uint8_t bridge_uart = 0;
  // ESP-NOW bridge wire format. Appended at /com_prefs offset 863; zero keeps
  // existing installations on the original wrapped/checksummed/XOR format.
  uint8_t bridge_format = mesh::bridge::ESPNOW_FORMAT_WRAPPED;
  // Appended after the existing /com_prefs tail. Keep the preamble in the same
  // transaction as frequency/modulation; old images adopt /radio_profiles.
  uint16_t primary_radio_preamble = 0;
  // Full ESP32 images can carry another bridge and ESP-NOW simultaneously. Keep
  // ESP-NOW intent separately so either transport can be selected at runtime.
  // Sole merged ESP-NOW profiles also use this intent and mirror bridge_enabled
  // for their legacy single-bridge lifecycle and CLI alias.
  // Old preference images did not have this byte; they default to enabled to
  // retain the previous MQTT combined-Full behavior after an upgrade. Merged
  // default-off profiles require their appended profile marker instead.
  uint8_t espnow_bridge_enabled = 1;
  // Independent UART intent in MQTT-combined profiles. Non-MQTT UART roles
  // retain bridge_enabled as their legacy alias and mirror it on save.
  // Appended after the profile markers, never beside the legacy bridge byte.
  uint8_t rs232_bridge_enabled = 0;
  // Default standby is negotiated by a valid heartbeat reply. Stock peers
  // never arm it. Explicit force (2) also permits unconfirmed-link standby.
  // Stored in a checked append-only tail, never in the legacy bridge layout.
  uint8_t rs232_autosleep = 1;
  uint8_t rs232_heartbeat = 1;
  uint16_t rs232_idle_seconds = 300;
  // Appended after the ESP-NOW intent. Zero keeps the board's legacy cadence.
  uint16_t gps_sync_interval_hours = 0;
  uint8_t retry_preset = 0;
  uint8_t direct_retry_attempts = 0;
  uint16_t direct_retry_base_ms = 0;
  uint16_t direct_retry_step_ms = 0;
  uint16_t direct_retry_snr_margin_x4 = 0;
  int8_t direct_retry_cr4_snr_x4 = 0;
  int8_t direct_retry_cr5_snr_x4 = 0;
  int8_t direct_retry_cr7_snr_x4 = 0;
  int8_t direct_retry_cr8_snr_x4 = 0;
  uint8_t direct_retry_enabled = 0;
  uint8_t direct_retry_cr_enabled = 0;
  uint8_t direct_retry_prefs_magic[2] = {};
  uint8_t flood_retry_attempts = 0;
  uint8_t flood_retry_max_path = 0;
  uint8_t flood_retry_prefixes[FLOOD_RETRY_PREFIX_SLOTS][FLOOD_RETRY_PREFIX_LEN] = {};
  uint8_t flood_retry_bridge_enabled = 0;
  uint8_t flood_retry_bridge_buckets[FLOOD_RETRY_BRIDGE_BUCKETS][FLOOD_RETRY_BUCKET_PREFIXES][FLOOD_RETRY_PREFIX_LEN] = {};
  uint8_t flood_retry_ignore_prefixes[FLOOD_RETRY_IGNORE_PREFIXES][FLOOD_RETRY_PREFIX_LEN] = {};
  uint8_t flood_retry_advert_enabled = 0;
  uint8_t battery_alert_enabled = 0;
  uint8_t battery_alert_low_percent = 0;
  uint8_t battery_alert_critical_percent = 0;
  uint8_t direct_retry_recent_enabled = 0;
  uint8_t flood_channel_data_enabled = 0;
  // Retains the removed flood.channel.block byte at its established file
  // offset so every following preference remains upgrade-compatible.
  uint8_t legacy_flood_channel_block_max_hops = 0;
  uint8_t flood_channel_data_max_hops = 0;
  uint8_t telemetry_access = 0;
  uint8_t ota_channel = 0;      // WiFi OTA release channel: 0=native, 1=prod, 2=beta

  // NOTE: observer settings (MQTT/WiFi/timezone/SNMP/alert) were moved out of
  // NodePrefs into MQTTPrefs (persisted to /mqtt_prefs) so this struct stays
  // aligned with upstream (plus the keymind retry/flood/telemetry tail above). See
  // helpers/MQTTPrefs.h.

#if defined(ENABLE_OTA)
  // OTA config (persisted; synced to OtaContext on load, written on change). 0 = conservative defaults.
  uint8_t ota_autofetch = 0;        // OtaManager AUTOFETCH_* (0=off, 1=any-compatible, 2=signed-only)
  uint8_t ota_autoinstall = 0;      // OtaContext AUTOINSTALL_* (0=off, 1=trusted-only)
  uint8_t ota_signer_count = 0;     // # of allowlisted signer pubkeys below
  uint8_t ota_signers[4][32] = {};  // trusted Ed25519 signer pubkeys (== MAX_OTA_SIGNERS)
  uint16_t ota_checkpoint_blocks = 0; // resume checkpoint cadence (blocks); 0=never. Default 4 (runtime-tunable)
  uint16_t ota_advert_interval = 0;   // OTA beacon re-advertise cadence (mins); 0=off. Default 1440 (24h, tunable)
  uint8_t ota_max_hops = 0;           // OTA flood reach in hops; 0=direct only. Default 3 (runtime-tunable)
#endif

  uint8_t rx_powersaving_enabled = 0; // boolean
  uint32_t rx_ps_rx_us = 0;
  uint32_t rx_ps_sleep_us = 0;
  uint8_t rx_ps_level = 0;      // 0 manual, 1..10 timed levels, 11 CAD where available, 12 optimized
  uint8_t rx_ps_preamble = 0;   // 0 = auto (derive from SF); else 16 or 32 = explicit override for level calc
  char battery_alert_region[31] = {}; // named scope for low-battery floods; empty = no alert scope
  uint8_t flood_retry_group_max_path = 0; // PAYLOAD_TYPE_GRP_DATA retry path gate; 0xFF = use only the general gate
  uint8_t rx_watchdog_enabled = mesh::RepeaterRadioTiming::DEFAULT_RX_WATCHDOG_ENABLED;
  uint8_t system_watchdog_enabled = 0; // nRF52 main-loop hardware watchdog (boolean; default on)
#if defined(RAK_4631) || (defined(RAK_3401) && GPS_RAIL_POWER_CONTROL)
  // Checked append-only file footer; never shifts existing preference offsets.
  uint8_t peripherals_shared = 0; // 0=GPS-only, 1=shared; applied only at boot
#endif

private:
  class RadioPrefs : public CommonRadioPrefs {
    NodePrefs* _parent;

  protected:
    void structure() override {
      def("freq", _parent->freq);
      def("bw", _parent->bw);
      def("sf", _parent->sf);
      def("cr", _parent->cr);
      def("cad", _parent->cad_enabled);
      def("int_thr", _parent->interference_threshold);
      def("rxgain", _parent->rx_boosted_gain);
      def("fem_rxgain", _parent->radio_fem_rxgain);
      def("fem_txgain", _parent->radio_fem_txgain);
      def("tx", _parent->tx_power_dbm);
      def("af", _parent->airtime_factor);
      def("rxdelay", _parent->rx_delay_base);
      def("f_txdelay", _parent->tx_delay_factor);
      def("d_txdelay", _parent->direct_tx_delay_factor);
      def("agc_int", _parent->agc_reset_interval);
      def("hash_mode", _parent->path_hash_mode);
      def("multi_ack", _parent->multi_acks);
      def("rxps_en", _parent->rx_powersaving_enabled);
      def("rxps_rx_us", _parent->rx_ps_rx_us);
      def("rxps_sleep_us", _parent->rx_ps_sleep_us);
      def("rxps_level", _parent->rx_ps_level);
      def("rxps_preamble", _parent->rx_ps_preamble);
    }

  public:
    explicit RadioPrefs(NodePrefs* parent) : _parent(parent) { }
#if defined(ENABLE_FEM_RXPS_GATE)
    bool getByKey(const char* key, char* value, size_t max_len) override {
      if (key && value && max_len >= 2 && strcmp(key, "pwr_sav_en") == 0) {
        value[0] = _parent->powersaving_enabled ? '1' : '0';
        value[1] = 0;
        return true;
      }
      return CommonRadioPrefs::getByKey(key, value, max_len);
    }
#endif
    RxPowerSavingConfig readRxPowerSavingConfig() const override {
      return {_parent->rx_powersaving_enabled, _parent->rx_ps_rx_us,
              _parent->rx_ps_sleep_us, _parent->rx_ps_level, _parent->rx_ps_preamble};
    }
    // CommonRadioPrefs interface
    float getFreq() const override { return _parent->freq; }
    void setFreq(float f) override { _parent->freq = f; markDirty(); }
    float getBandwidth() const override { return _parent->bw; }
    void setBandwidth(float bw) override { _parent->bw = bw; markDirty(); }
    uint8_t getSpreadFactor() const override { return _parent->sf; }
    void setSpreadFactor(uint8_t sf) override { _parent->sf = sf; markDirty(); }
    uint8_t getCodingRate() const override { return _parent->cr; }
    void setCodingRate(uint8_t cr) override { _parent->cr = cr; markDirty(); }
    float getAirtimeFactor() const override { return _parent->airtime_factor; }
    void setAirtimeFactor(float af) override { _parent->airtime_factor = af; markDirty(); }
    bool isCadEnabled() const override { return _parent->cad_enabled; }
    void setCadEnabled(bool en) override { _parent->cad_enabled = en; markDirty(); }
    uint8_t getIntThresh() const override { return _parent->interference_threshold; }
    void setIntThresh(uint8_t t) override { _parent->interference_threshold = t; markDirty(); }
    uint8_t getRxGain() const override { return _parent->rx_boosted_gain; }
    void setRxGain(uint8_t g) override { _parent->rx_boosted_gain = g; markDirty(); }
    int8_t getTxPower() const override { return _parent->tx_power_dbm; }
    void setTxPower(int8_t dbm) override { _parent->tx_power_dbm = dbm; markDirty(); }
    float getRxDelay() const override { return _parent->rx_delay_base; }
    void setRxDelay(float d) override { _parent->rx_delay_base = d; markDirty(); }
    uint16_t getAgcResetInt() const override { return _parent->agc_reset_interval * 4; }
    void setAgcResetInt(uint16_t secs) override { _parent->agc_reset_interval = secs / 4; markDirty(); }
    uint8_t getHashMode() const override { return _parent->path_hash_mode; }
    void setHashMode(uint8_t m) override { _parent->path_hash_mode = m; markDirty(); }
    uint8_t getMultiAcks() const override { return _parent->multi_acks; }
    void setMultiAcks(uint8_t m) override { _parent->multi_acks = m; markDirty(); }
    float getFloodTxDelay() const override { return _parent->tx_delay_factor; }
    void setFloodTxDelay(float d) override { _parent->tx_delay_factor = d; markDirty(); }
    float getDirectTxDelay() const override { return _parent->direct_tx_delay_factor; }
    void setDirectTxDelay(float d) override { _parent->direct_tx_delay_factor = d; markDirty(); }
    uint8_t getFEMRxGain() const override { return _parent->radio_fem_rxgain; }
    void setFEMRxGain(uint8_t g) override { _parent->radio_fem_rxgain = g; markDirty(); }
    uint8_t getFEMTxGain() const override { return _parent->radio_fem_txgain; }
    void setFEMTxGain(uint8_t g) override { _parent->radio_fem_txgain = g; markDirty(); }
  };
  RadioPrefs radio;

  class BridgePrefs : public ConfigSerializer {
    NodePrefs* _parent;

  protected:
    void structure() override {
      def("en", _parent->bridge_enabled);
      def("delay", _parent->bridge_delay);
      def("src", _parent->bridge_pkt_src);
      def("baud", _parent->bridge_baud);
      def("uart", _parent->bridge_uart);
      def("ch", _parent->bridge_channel);
#ifdef WITH_NRF52_WIRELESS_BRIDGE
      def("txpwr", _parent->bridge_tx_power);
#endif
      def("secret", _parent->bridge_secret, sizeof(_parent->bridge_secret));
#ifdef WITH_MQTT_BRIDGE
      def("wc_auto", _parent->webconfig_autostart);
#endif
      def("format", _parent->bridge_format);
      def("usb_log", _parent->usb_logging_enabled);
      def("usb_dbg", _parent->usb_debug_enabled);
      def("usb_always", _parent->usb_logging_always);
#ifdef WITH_RS232_BRIDGE
      def("rs232_heartbeat", _parent->rs232_heartbeat);
      def("rs232_autosleep", _parent->rs232_autosleep);
      def("rs232_idle", _parent->rs232_idle_seconds);
#endif
    }

  public:
    explicit BridgePrefs(NodePrefs* parent) : _parent(parent) { }
  };
  BridgePrefs bridge;

  class GPSPrefs : public ConfigSerializer {
    NodePrefs* _parent;

  protected:
    void structure() override {
      def("en", _parent->gps_enabled);
      def("int", _parent->gps_interval);
      def("sync_hours", _parent->gps_sync_interval_hours);
      def("adv_loc", _parent->advert_loc_policy);
    }

  public:
    explicit GPSPrefs(NodePrefs* parent) : _parent(parent) { }
  };
  GPSPrefs gps;

  class PowerPrefs : public ConfigSerializer {
    NodePrefs* _parent;

  protected:
    void structure() override {
      def("adc_mult", _parent->adc_multiplier);
      def("pwr_sav_en", _parent->powersaving_enabled);
      def("pwr_reboot_int", _parent->reboot_interval);
#if defined(ESP32_PLATFORM)
      def("cpu_freq", _parent->cpu_freq_mhz);
#endif
    }

  public:
    explicit PowerPrefs(NodePrefs* parent) : _parent(parent) { }
  };
  PowerPrefs power;

  class RepeatPrefs : public ConfigSerializer {
    NodePrefs* _parent;

  protected:
    void structure() override {
      def("disable", _parent->disable_fwd);
      def("trace_off", _parent->trace_when_repeat_off);
      def("f_max", _parent->flood_max);
      def("f_max_uns", _parent->flood_max_unscoped);
      def("f_max_adv", _parent->flood_max_advert);
      def("f_max_types", _parent->unscoped_limits, sizeof(_parent->unscoped_limits));
      def("loop", _parent->loop_detect);
      def("batt_susp", _parent->batt_fwd_suspend_mv);
      def("batt_res", _parent->batt_fwd_resume_mv);
      def("batt_hib", _parent->batt_hibernate_mv);
    }

  public:
    explicit RepeatPrefs(NodePrefs* parent) : _parent(parent) { }
  };
  RepeatPrefs repeat;

  class RoomPrefs : public ConfigSerializer {
    NodePrefs* _parent;

  protected:
    void structure() override {
      def("rd_only", _parent->allow_read_only);
    }

  public:
    explicit RoomPrefs(NodePrefs* parent) : _parent(parent) { }
  };
  RoomPrefs room;

  DynamicConfigSerializer custom;

protected:
  void structure() override {
    def("name", node_name, sizeof(node_name));
    def("pass", password, sizeof(password));
    def("guest", guest_password, sizeof(guest_password));
    def("ro_pass", ro_password, sizeof(ro_password));
    def("owner", owner_info, sizeof(owner_info));
    def("adv_int", advert_interval);
    def("f_adv_int", flood_advert_interval);
    def("lat", node_lat);
    def("lon", node_lon);
    def("disc_mod", discovery_mod_timestamp);
    def("disc_responses", discovery_responses);
    def("ota_ch", ota_channel);   // WiFi OTA release channel selector
    def("radio", radio);
    def("bridge", bridge);
    def("gps", gps);
    def("repeat", repeat);
    def("room", room);
    def("power", power);
    def("custom", custom);
  }

public:
  NodePrefs()
      : ConfigSerializer(), radio(this), bridge(this), gps(this), power(this),
        repeat(this), room(this), custom(&radio) { }

  CommonRadioPrefs* getRadioPrefs() { return &radio; }
  const CommonRadioPrefs* getRadioPrefs() const { return &radio; }
  KeyValueStore* getCustom() { return &custom; }

  bool isDirty() const override { return ConfigSerializer::isDirty() || radio.isDirty() || custom.isDirty(); }
  void clearDirty() override { ConfigSerializer::clearDirty(); radio.clearDirty(); custom.clearDirty(); }
  void markUnsaved() { markDirty(); }
};

#ifdef WITH_MQTT_BRIDGE
static_assert(MQTT_PREFS_SLOT_COUNT == MAX_MQTT_SLOTS,
              "MQTT prefs layout and slot count must change together");

// Observer settings captured from the trailing block of an old-format /com_prefs
// (fork firmware that predates the NodePrefs -> MQTTPrefs split). loadPrefsInt()
// fills this in when it detects the old file layout; loadMQTTPrefs() then applies
// the values one-time if the loaded /mqtt_prefs predates the appended observer
// fields, so SNMP/watchdog/alert config survives the firmware upgrade.
struct LegacyObserverTail {
  bool valid = false;
  uint8_t snmp_enabled;
  char snmp_community[24];
  uint8_t radio_watchdog_minutes;
  uint8_t alert_enabled;
  char alert_psk_hex[33];
  uint16_t alert_wifi_minutes;
  uint16_t alert_mqtt_minutes;
  uint16_t alert_min_interval_min;
  char alert_hashtag[24];
  char alert_region[31];
};
#endif

namespace mesh { namespace config { class Page; } }

class CommonCLICallbacks
#if MESH_ENABLE_FLEET_CONTROL
  : public mesh::FleetReplyHooks
#endif
{
public:
  virtual bool supportsFleetControl() const { return false; }
  virtual bool supportsReadOnlyPassword() const { return false; }
  // True only after an actual NTP response this boot, not a plausible RTC.
  virtual bool managementNtpSynced() const { return false; }
  virtual mesh::Radio* getProfileRadio() { return nullptr; }
  virtual mesh::FloodAdvertLimiter* getFloodAdvertLimiter() { return nullptr; }
  // Ordinary CommonCLI setters mutate NodePrefs and therefore save only the
  // common image. Observer setters explicitly request Observer; only
  // cross-file migration and mixed-owner setters request Both.
  virtual void savePrefs(
      PrefsSaveRouting::Scope scope = PrefsSaveRouting::Scope::Common) = 0;
  // Called only after a CLI command successfully changes the RTC. Roles that
  // derive time from untrusted radio traffic can use this to prefer the manual
  // value for the remainder of the boot.
  virtual void onManualClockSet() { }
  // GPIO timers use the active authenticated CLI client as a deduplication
  // source and to route the asynchronous final-transition report. Local CLI
  // commands keep the default source of zero and do not get a network report.
  virtual uint32_t getUserGpioRequestSource() const { return 0; }
  virtual void onUserGpioTimerScheduled(uint8_t /*pin*/, uint32_t /*request_id*/) { }
  virtual void onUserGpioTimerCancelled(uint8_t /*pin*/) { }
  virtual void onUserGpioTimerCompleted(uint8_t /*pin*/, uint8_t /*state*/,
                                        uint32_t /*request_id*/) { }
  virtual const char* getFirmwareVer() = 0;
  virtual bool exportConfigRules(mesh::config::Page&) const { return true; }
  virtual const char* getBuildDate() = 0;
  virtual const char* getRole() = 0;
  virtual bool formatFileSystem() = 0;
  virtual void sendSelfAdvertisement(int delay_millis, bool flood) = 0;
#if defined(MESH_ESPNOW_TXSYNC_LAB)
  virtual bool sendBenchRawProbe(uint32_t) { return false; }
#endif
  virtual void updateAdvertTimer() = 0;
  virtual void updateFloodAdvertTimer() = 0;
  virtual void onRadio2FloodAdvertChanged(bool /*enabled*/) { }
  // CLI edits to the node name or position, including gps setloc.
  virtual void onNodeConfigChanged() { }
  virtual void setLoggingOn(bool enable) = 0;
  virtual void eraseLogFile() = 0;
  virtual void dumpLogFile() = 0;
  virtual bool setTxPower(int8_t power_dbm) = 0;
  virtual mesh::RadioParamApplyResult trySetTxPower(int8_t power_dbm) {
    return setTxPower(power_dbm) ? mesh::RadioParamApplyResult::APPLIED
                               : mesh::RadioParamApplyResult::FAILED;
  }
#if defined(MESH_HIL_TX_FREQ_MHZ)
  virtual bool isTxPowerApplied(int8_t) const { return false; }
#endif
  virtual void formatNeighborsReply(char *reply) = 0;
  // A zero-length prefix clears the whole table; pubkey may be null then.
  // Nonempty prefixes must contain 1..PUB_KEY_SIZE bytes.
  virtual void removeNeighbor(const uint8_t* pubkey, int key_len) {
    // no op by default
  };
  virtual void formatStatsReply(char *reply) = 0;
  virtual void formatRadioStatsReply(char *reply) = 0;
  virtual void formatRadioDiagReply(char *reply) { strcpy(reply, "Not supported"); }
  virtual void formatPacketStatsReply(char *reply) = 0;
  virtual void formatRecentRepeatersReply(char *reply, int page,
                                          const uint8_t* search_prefix = NULL,
                                          uint8_t search_prefix_len = 0) {
    (void)page;
    (void)search_prefix;
    (void)search_prefix_len;
    if (reply != NULL) reply[0] = 0;
  }
  virtual bool setRecentRepeater(const uint8_t* prefix, uint8_t prefix_len, int8_t snr_x4) {
    (void)prefix;
    (void)prefix_len;
    (void)snr_x4;
    return false;
  }
  virtual void clearRecentRepeaters() {
  }
  // Basic retry controls are portable across roles (enable/count/timing,
  // flood count/path/advert, and the current-CR retry progression). Advanced
  // controls require the repeater's recent-SNR and bridge-routing tables.
  virtual bool supportsBasicRetryConfig() const { return false; }
  virtual bool supportsAdvancedRetryConfig() const { return false; }
  virtual void onRetryConfigChanged() { }
  virtual mesh::LocalIdentity& getSelfId() = 0;
  virtual bool saveIdentity(const mesh::LocalIdentity& new_id) = 0;
  virtual void clearStats() = 0;
  virtual void applyTempRadioParams(float freq, float bw, uint8_t sf, uint8_t cr, int timeout_mins, uint16_t preamble = 0) = 0;
#if defined(NRF52_PLATFORM)
  // Atomically check for conflicting state and schedule a temporary profile.
  // Roles without a suitable scheduler fail closed.
  virtual bool tryApplyIdleTempRadioParams(float, float, uint8_t, uint8_t, int, uint16_t) { return false; }
#endif
  // Status is pending only when no temporary primary tuple is already running.
  virtual bool isTempRadioPending() const { return false; }
  virtual uint32_t getTempRadioDurationSeconds() const { return 0; }
  virtual void appendTempRadioTimingNote(char* reply, size_t size, uint32_t seconds) const { }
  // Cancel pending/active temporary-radio windows and restore the saved tuple
  // after the command reply has drained on the current channel.
  virtual bool scheduleNormalRadio() { return false; }
#if defined(ENABLE_OTA) || MESH_ENABLE_RADIO_PRESETS
  // OTA and radio presets (remote loads refused while a temporary radio is
  // active) query this; other builds keep the vtable slot out.
  virtual bool isTempRadioActive() const { return false; }
#endif
  virtual void addScheduledRadioParams(bool temporary, float freq, float bw, uint8_t sf, uint8_t cr,
                                       uint32_t start_time, uint32_t end_time, char* reply, uint16_t preamble = 0) {
    (void)preamble;
    (void)temporary;
    (void)freq;
    (void)bw;
    (void)sf;
    (void)cr;
    (void)start_time;
    (void)end_time;
    strcpy(reply, "Error: unsupported");
  }
  virtual void formatScheduledRadioParams(bool temporary, const char* selector, char* reply) {
    (void)temporary;
    (void)selector;
    strcpy(reply, "Error: unsupported");
  }
  virtual void deleteScheduledRadioParams(bool temporary, const char* selector, char* reply) {
    (void)temporary;
    (void)selector;
    strcpy(reply, "Error: unsupported");
  }
  virtual void startRegionsLoad() {
    // no op by default
  }
  virtual bool saveRegions() {
    return false;
  }
  virtual void onDefaultRegionChanged(const RegionEntry* r) {
    // no op by default
  }

  virtual bool setBridgeState(bool enable) {
    // no op by default
    (void)enable;
    return false;
  };

  virtual bool restartBridge() {
    // no op by default
    return false;
  };

  virtual bool isBridgeRunning() const { return false; }
#ifdef WITH_BLE_BRIDGE
  virtual bool pauseBleBridgeForOTA() { return true; }
#endif

  // Most roles have one bridge, so the transport-specific methods retain the
  // legacy bridge behavior by default. Combined bridge roles override
  // them to let each transport be started, stopped, and queried independently.
  virtual bool setMqttBridgeState(bool enable) { return setBridgeState(enable); }
  // CLI disable may acknowledge before worker-owned TLS teardown finishes.
  // Ownership barriers continue to use the synchronous state setter.
  virtual bool requestMqttBridgeStop() { return setMqttBridgeState(false); }
  virtual bool isMqttBridgeStopping() { return false; }
#ifdef WITH_MQTT_BRIDGE
  virtual bool isMqttBridgeStartPending() { return false; }
#endif
  virtual bool setEspNowBridgeState(bool enable) { return setBridgeState(enable); }
  virtual bool setRs232BridgeState(bool enable) { return setBridgeState(enable); }
  virtual bool restartMqttBridge() { return restartBridge(); }
  virtual bool restartEspNowBridge() { return restartBridge(); }
  virtual bool restartRs232Bridge() { return restartBridge(); }
  virtual bool isEspNowBridgeRunning() { return isBridgeRunning(); }
  virtual bool isRs232BridgeRunning() const { return isBridgeRunning(); }
#if defined(WITH_UDP_BRIDGE)
  virtual const mesh::bridge::udp::Prefs* getUDPBridgePrefs() const { return nullptr; }
  virtual bool setUDPBridgePrefs(const mesh::bridge::udp::Prefs& prefs) {
    (void)prefs; return false;
  }
  virtual void formatUDPBridgeStatus(char* reply, size_t capacity) {
    snprintf(reply, capacity, "Error: UDP bridge unavailable");
  }
  virtual void formatUDPBridgeStats(const char* page, char* reply, size_t capacity) {
    (void)page;
    snprintf(reply, capacity, "Error: UDP bridge unavailable");
  }
  virtual bool sendUDPBridgeTest(uint8_t peer_index, uint32_t nonce) {
    (void)peer_index; (void)nonce; return false;
  }
  virtual bool resetUDPBridgeStats() { return false; }
  virtual bool setUDPBridgeNetworkState(bool enabled) { (void)enabled; return false; }
  virtual bool isUDPBridgeNetworkEnabled() const { return false; }
#endif
  virtual void formatRs232Status(char* reply) { strcpy(reply, "RS232 unavailable"); }
#if defined(WITH_RS232_BRIDGE)
  virtual void formatRs232Transport(char* reply, size_t capacity) {
    snprintf(reply, capacity, "Error: RS232 diagnostics unavailable");
  }
  virtual void formatRs232Stats(const char* page, char* reply, size_t capacity) {
    (void)page;
    snprintf(reply, capacity, "Error: RS232 diagnostics unavailable");
  }
  virtual bool sendRs232Test(uint32_t nonce) { (void)nonce; return false; }
  virtual bool resetRs232Stats() { return false; }
#endif
#if defined(WITH_ESPNOW_BRIDGE)
  virtual void formatEspNowStatus(char* reply, size_t capacity) {
    snprintf(reply, capacity, "Error: ESP-NOW diagnostics unavailable");
  }
  virtual void formatEspNowStats(const char* page, char* reply, size_t capacity) {
    (void)page;
    snprintf(reply, capacity, "Error: ESP-NOW diagnostics unavailable");
  }
  virtual bool sendEspNowTest(uint32_t nonce) { (void)nonce; return false; }
  virtual bool resetEspNowStats() { return false; }
#endif

  virtual void restartBridgeSlot(int slot) {
    // Default: fall back to full restart
    restartBridge();
  };

  // Schedule a pull-OTA firmware update to run shortly (from the app loop), after
  // the "Beginning update..." CLI reply has been transmitted. Deferred because the
  // flash blocks the loop and then reboots, so it can't run inline with the reply.
  // Returns true if scheduled. Default: not supported.
  virtual bool beginDeferredOtaUpdate() {
    return false;
  };
#if defined(ESP32_PLATFORM) || (defined(NRF52_PLATFORM) && defined(ENABLE_OTA))
  virtual bool isDeferredOtaUpdatePending() const { return false; }
#endif

  // Browser-based configuration portal. ESP32 infrastructure roles override
  // these; force_ap=true asks for the captive SoftAP even when WiFi is set.
  virtual bool startWebConfig(bool force_ap, char* reply, SetupWiFiAccess access = SetupWiFiAccess::Configured) {
    (void)access;
    (void)force_ap;
    (void)reply;
    return false;
  };
  virtual bool stopWebConfig(char* reply) {
    (void)reply;
    return false;
  };
  virtual bool stopWebConfigForOTA(char* reply) {
    (void)reply;
    return false;
  };
  virtual bool isWebConfigActive() const {
    return false;
  };
  virtual bool setWebUIEnabled(bool enabled, char* reply) {
    (void)enabled;
    (void)reply;
    return false;
  };
  virtual bool getWebUIStatus(char* reply) const {
    (void)reply;
    return false;
  };
  virtual bool usesCanonicalWiFi() const { return false; }
  virtual bool getWiFiSSID(char* reply) const {
    (void)reply;
    return false;
  };
  virtual uint8_t wirelessCommandSource(uint32_t sender_timestamp) const {
    if (!sender_timestamp) return 0;
#if defined(MESH_PRIMARY_ESPNOW) && MESH_PRIMARY_ESPNOW
    return mesh::wireless::EspNow;
#else
    return mesh::wireless::Independent; // Authenticated remote CLI over LoRa.
#endif
  }
  virtual bool getWiFiPassword(char* reply) const {
    (void)reply;
    return false;
  };
  virtual bool getWiFiStatus(char* reply) const {
    (void)reply;
    return false;
  };
  virtual bool getWiFiPowerSave(char* reply) const {
    (void)reply;
    return false;
  };
  virtual bool getWiFiCLI(char* reply) const {
    (void)reply;
    return false;
  };
  virtual bool setWiFiSSID(const char* value, char* reply) {
    (void)value;
    (void)reply;
    return false;
  };
  virtual bool setWiFiPassword(const char* value, char* reply) {
    (void)value;
    (void)reply;
    return false;
  };
  virtual bool setWiFiPowerSave(const char* value, char* reply) {
    (void)value;
    (void)reply;
    return false;
  };
  virtual bool setWiFiCLI(const char* value, char* reply) {
    (void)value;
    (void)reply;
    return false;
  };

  virtual int getQueueSize() {
    return 0; // no op by default
  };

  virtual bool syncMqttNtp() {
    return false; // WITH_MQTT_BRIDGE builds override
  };

  virtual bool isMqttBridgeRunning() {
    return false;
  };

  // Probe all configured NTP servers for connectivity (verbose=serial console gets a
  // detailed table; otherwise reply gets a compact "<server> ok|fail" list).
  virtual bool runMqttNtpDiag(char* reply, size_t reply_size, bool verbose) {
    return false; // WITH_MQTT_BRIDGE builds override
  };

  virtual bool setRxBoostedGain(bool enable) {
    return false; // CommonCLI reports unsupported if not overridden by wrapper
  };
  virtual bool supportsRxBoostedGain() const { return false; }
  virtual mesh::RadioParamApplyResult trySetRxBoostedGain(bool enable) {
    return setRxBoostedGain(enable) ? mesh::RadioParamApplyResult::APPLIED
                                  : mesh::RadioParamApplyResult::FAILED;
  }

  #if defined(USE_LR2021)
  virtual bool configSideDetectors(const uint8_t sideDetSFs[], uint8_t num, float bw) {
    return false; // Override in wrapper
  }
  virtual mesh::RadioParamApplyResult tryConfigSideDetectors(
      const uint8_t sideDetSFs[], uint8_t num, float bw) {
    return configSideDetectors(sideDetSFs, num, bw) ? mesh::RadioParamApplyResult::APPLIED
                                                 : mesh::RadioParamApplyResult::FAILED;
  }
  #endif

  virtual void recalibrateNoiseFloor() {
    // no op by default for radios without a noise-floor estimator
  };

  // Fault-alert channel hooks (see NodePrefs::alert_*). The default no-op
  // implementations keep CLI commands harmless on builds that don't wire up
  // an AlertReporter.
  virtual void onAlertConfigChanged() {
    // no op by default
  }
  virtual bool sendAlertText(const char* /*text*/) {
    return false; // no op by default
  }
  // Resolve the TransportKey scope to use for outgoing fault-alert floods.
  // Implementations should consult NodePrefs::alert_region first (look up via
  // RegionMap), then fall back to the repeater's default_scope, then return
  // false if neither yields a usable key. AlertReporter falls back to an
  // unscoped flood when this returns false.
  virtual bool resolveAlertScope(TransportKey& /*dest*/) {
    return false; // no op by default
  }

  virtual bool setRxPowerSaving(bool enable, uint32_t rx_us, uint32_t sleep_us) {
    return !enable;
  };
  virtual bool supportsRxPowerSaving() const { return false; }
  virtual mesh::RadioParamApplyResult trySetRxPowerSaving(
      bool enable, uint32_t rx_us, uint32_t sleep_us) {
    return setRxPowerSaving(enable, rx_us, sleep_us) ? mesh::RadioParamApplyResult::APPLIED
                                                  : mesh::RadioParamApplyResult::FAILED;
  }

  virtual bool supportsRxPowerSavingRfRxDisable() const { return false; }
  virtual bool setRxPowerSavingRfRxDisabled(bool disabled) {
    (void)disabled;
    return false;
  }
  virtual mesh::RadioParamApplyResult trySetRxPowerSavingRfRxDisabled(bool disabled) {
    return setRxPowerSavingRfRxDisabled(disabled) ? mesh::RadioParamApplyResult::APPLIED
                                               : mesh::RadioParamApplyResult::FAILED;
  }
  virtual bool isRxPowerSavingRfRxDisabled() const { return false; }

  virtual void getRxPsWatchdogCounts(uint32_t* soft, uint32_t* hard) {
    *soft = 0; *hard = 0;
  };
};

#ifdef WITH_MQTT_BRIDGE
namespace MQTTPrefsAtomicStore {
class LegacyUpgradeGate;
}
#endif

namespace mesh {
class ManagementReporter;
struct DataRouteState;
class BeaconManager;
}
class CommonCLI {
  mesh::ManagementReporter* _management = nullptr;
  mesh::DataRouteState* _data_route = nullptr;
  mesh::Mesh* _management_mesh = nullptr;
  FILESYSTEM* _management_fs = nullptr;
  uint64_t _management_uptime_ms = 0;
  uint32_t _management_last_ms = 0;
  bool handleManagementCommand(char* command, char* reply);
  bool handleDataTxCommand(char* command, char* reply);
  mesh::RTCClock* _rtc;
  NodePrefs* _prefs;
  CommonCLICallbacks* _callbacks;
  mesh::MainBoard* _board;
#if MESH_ENABLE_BATTERY_FORWARDING
  FILESYSTEM* _battery_forward_fs = nullptr;
  FILESYSTEM* _forward_hops_fs = nullptr;
  mesh::batteryforward::Settings _battery_forward_settings;
  mesh::batteryforward::HopExceptions _forward_hops;
  mutable mesh::batteryforward::State _battery_forward_state;
  void loadBatteryForwarding(FILESYSTEM* fs);
  bool saveBatteryForwarding(const mesh::batteryforward::Settings& settings);
  bool saveForwardingHops(const mesh::batteryforward::HopExceptions& limits);
  void loopBatteryForwarding(bool force = false, bool sampleWhenOff = false) const;
  bool handleBatteryForwardingCommand(const char* command, char* reply);
#else
  void loadBatteryForwarding(FILESYSTEM*) {}
  void loopBatteryForwarding(bool = false) const {}
  bool handleBatteryForwardingCommand(const char*, char*) { return false; }
#endif
#if MESH_ENABLE_EMERGENCY_POWER
  FILESYSTEM* _emergency_power_fs = nullptr;
  mesh::emergencypower::State _emergency_power;
  mesh::emergencypower::Hibernate _hibernate;
  void loadEmergencyPower(FILESYSTEM* fs);
  bool saveEmergencyPower(const mesh::emergencypower::Settings& settings);
  void loopEmergencyPower();
  bool handleEmergencyPowerCommand(const char* command, char* reply);
  mesh::powerschedule::State _power_schedule;
  void loadPowerSchedule(FILESYSTEM* fs);
  bool savePowerSchedule(const mesh::powerschedule::Settings& settings);
  bool handlePowerScheduleCommand(const char* command, char* reply);
  uint32_t powerScheduleSleepMilliseconds(uint32_t epoch);
#endif
#if MESH_ENABLE_RELAY_DAYLIGHT
  mutable mesh::powerschedule::RelayDaylightState _relay_daylight;
  FILESYSTEM* _relay_daylight_fs = nullptr;
  uint16_t _relay_daylight_blocked = 0;
  void loadRelayDaylight(FILESYSTEM* fs);
  bool handleRelayDaylightCommand(const char* command, char* reply);
  void updateRelayDaylight(bool force = false) const;
  bool relayDaylightBlocks(uint16_t scopes) const;
  void serviceRadio2Daylight();
  bool relayDaylightAllowsForward(bool flood, bool repeatException, bool floodException,
                                 uint8_t payloadType, uint8_t profile, uint8_t origin) const;
#endif
  uint16_t batteryEmptyMv() const;
  uint16_t batteryFullMv() const;
#if defined(WITH_ESPNOW_BRIDGE) \
    || (defined(WITH_MQTT_BRIDGE) && defined(LIGHTWEIGHT_WIFI_OTA))
  // Browser OTA restores only transports it actually paused, not saved
  // defaults suspended by an unconfigured first-boot setup session.
  bool _wifi_ota_resume_mqtt = false;
  bool _wifi_ota_resume_espnow = false;
#endif
#if defined(WITH_UDP_BRIDGE)
  bool _wifi_ota_resume_udp = false;
#endif
#if defined(ESP32_PLATFORM) || defined(USER_GPIO_CONTROL)
  UserGpio _user_gpio;
#endif
  SensorManager* _sensors;
  RegionMap* _region_map;
  uint32_t _media_regions_retry_ms = 0;
  static bool mediaMeshRegionStoreMissing(FILESYSTEM* fs);
  void recoverMediaMeshRegions();
  static bool updateMediaMeshScope(void* context, bool enable, bool commit);
  ClientACL* _acl;
  char tmp[COMMON_CLI_TMP_LEN];
#if defined(NRF52_PLATFORM) && defined(OTA_SD_STORE)
  mesh::cli::SdCardCLIState _sdcard_cli;
#endif
#ifdef WITH_MQTT_BRIDGE
  MQTTPrefs _mqtt_prefs;
  LegacyObserverTail _legacy_tail;
  // /mqtt_prefs is newer, corrupt, or temporarily unreadable. The in-memory prefs
  // run on defaults and saveMQTTPrefs() must not overwrite the source file.
  bool _mqtt_prefs_hold = false;
  // CommonCLICallbacks::savePrefs() has a stable void ABI. Observer setters use
  // these synchronous result latches to learn whether the callback's nested
  // CommonCLI::savePrefs(fs, Observer) transaction actually committed.
  bool _observer_save_result_known = false;
  bool _observer_save_succeeded = false;
#endif
  // Runtime flags share padding; persisted NodePrefs retains its own layout.
  bool _media_regions_ready = false;
#if MESH_ENABLE_EMERGENCY_POWER
  bool _emergency_radio_sleeping = false;
  // Share the filesystem, but a failed recovery blocks only that record.
  uint8_t _power_settings_blocked = 0;
#endif
  uint8_t _rx_settings_pending = 0;
  bool _com_prefs_needs_upgrade = false;  // old-format legacy prefs detected; rewrite once after load
  bool _common_save_result_known = false;
  bool _common_save_succeeded = false;
#if defined(ESP_PLATFORM)
  bool _fast_common_prefs_ready = false;
  bool _fast_common_prefs_replay_ok = true;
#if defined(WITH_MQTT_BRIDGE)
  bool _fast_observer_prefs_ready = false;
  bool _fast_observer_prefs_replay_ok = true;
#endif
#endif
  bool _tx_power_pending = false;
  uint32_t _tx_power_retry_at = 0;
  uint32_t _primary_radio_apply_at = 0;
  // Keep shared validation/save paths out of the large CLI dispatch on small MCUs.
  bool acceptsPrimaryRadioParams(float freq, float bw, uint8_t sf, uint8_t cr,
                                uint16_t preamble) __attribute__((noinline));
  bool applyAndSavePrimaryRadioParams(float freq, float bw, uint8_t sf, uint8_t cr,
                                    uint16_t preamble, char* reply) __attribute__((noinline));
  void handleScheduledRadio(const char* args, bool temporary, char* reply)
      __attribute__((noinline));
  enum RxSetting : uint8_t {
    RxGain = 1, RxPowerSaving = 2, RxSideDetectors = 4, RxRfRx = 8,
    RxPendingMask = 15, RxRfRxDisabled = 128
  };
  uint32_t _rx_settings_retry_at = 0;
  uint32_t _prefs_save_failures = 0;
  mesh::RadioProfileCLI _radio_profiles;
#if MESH_ENABLE_RADIO_PRESETS
  // Named primary-radio presets. Hooks are captureless trampolines with this
  // CommonCLI as ctx; storage uses the filesystem handed to loadPrefs().
  mesh::RadioPresetCLI _radio_presets;
  FILESYSTEM* _presets_fs = nullptr;
  static bool presetLoad(void* ctx, uint8_t* buf, size_t cap, size_t& len);
  static bool presetSave(void* ctx, const uint8_t* buf, size_t len);
  static bool presetCurrent(void* ctx, mesh::RadioPreset& out);
  static bool presetAccepts(void* ctx, float freq, float bw, uint8_t sf, uint8_t cr,
                            uint16_t preamble);
  static bool presetApply(void* ctx, const mesh::RadioPreset& p, char* reply, size_t cap);
  static bool presetTempRadioActive(void* ctx);
#endif
#if MESH_ENABLE_TX_BEACONS
  mesh::BeaconManager* _beacons = nullptr;
  void beginBeacons();
  void loopBeacons();
  void suspendBeacons();
  bool handleBeaconCommand(const char* command, char* reply, size_t capacity);
#endif
  mesh::MorseReplyHandoff _morse_reply;
#if MESH_ENABLE_FLEET_CONTROL
  mesh::FleetChannel* _fleet_channel = nullptr;  // allocate only when enrolled
  bool handleFleetCommand(const char* command, char* reply);
#endif

  mesh::RTCClock* getRTCClock() { return _rtc; }
  void savePrefs(
      PrefsSaveRouting::Scope scope = PrefsSaveRouting::Scope::Common);
  bool trySavePrefs(
      PrefsSaveRouting::Scope scope = PrefsSaveRouting::Scope::Common);
  void applyAndSaveTxPower(int8_t power, char* reply);
  mesh::RadioParamApplyResult applyRxSetting(uint8_t setting);
  bool saveRxSetting(uint8_t setting, mesh::RadioParamApplyResult result, char* reply);
  void restoreRxSetting(uint8_t setting, mesh::RadioParamApplyResult result,
                        uint8_t previous_pending, uint32_t previous_retry_at);
  bool applyAndSaveAdcMultiplier(float multiplier, char* reply, size_t capacity);
  bool saveObserverPrefs();
  bool persistObserverPrefs(char* reply);
  void loadPrefsInt(FILESYSTEM* _fs, const char* filename);
#ifdef WITH_MQTT_BRIDGE
  bool recoverCommonPrefsFiles(FILESYSTEM* fs);
  bool saveCommonPrefsImageAtomically(FILESYSTEM* fs);
#endif
#if defined(ESP_PLATFORM)
  bool saveFastCommonPrefs();
  void replayFastCommonPrefs(FILESYSTEM* fs);
#if defined(WITH_MQTT_BRIDGE)
  bool saveFastObserverPrefs();
  void replayFastObserverPrefs(FILESYSTEM* fs);
#endif
#endif
#ifdef WITH_MQTT_BRIDGE
  void loadMQTTPrefs(FILESYSTEM* fs, MQTTPrefsAtomicStore::LegacyUpgradeGate* legacy_upgrade);
  bool saveMQTTPrefs(FILESYSTEM* fs);
#endif
#if defined(ENABLE_OTA)
  void syncOtaConfigFromPrefs();   // persisted OTA policy + signer allowlist -> idle/active OtaContext
#endif

  void handleRegionCmd(char* command, char* reply);
  void handleUnscopedFloodLimit(const char* config, bool set, char* reply);
#if MESH_ENABLE_TELEMETRY_HISTORY
  bool handleVoltageHistoryIntervalCommand(const char* command, char* reply);
#endif
  void handleGetCmd(uint32_t sender_timestamp, char* command, char* reply);
  void handleConfigPage(uint32_t sender_timestamp, const char* number, char* reply);
  bool appendConfigSettings(uint32_t sender_timestamp, mesh::config::Page& page, char* value);
  void handleSetCmd(uint32_t sender_timestamp, char* command, char* reply);
#if ENV_INCLUDE_GPS == 1
  bool saveGpsMode(uint8_t mode);
  void setGpsModeCommand(const char* value, char* reply);
#endif
#if defined(WITH_RS232_BRIDGE)
  bool handleRs232DiagnosticCommand(uint32_t sender_timestamp, const char* command, char* reply);
#endif
#if defined(WITH_ESPNOW_BRIDGE)
  bool handleEspNowDiagnosticCommand(uint32_t sender_timestamp, const char* command, char* reply);
  bool handleEspNowPeerCommand(const char* command, char* reply);
#endif
#if defined(WITH_UDP_BRIDGE)
  bool handleUDPBridgeCommand(uint32_t sender_timestamp, const char* command, char* reply);
#endif
  void handleDelCmd(char* command, char* reply);
#if defined(NRF52_PLATFORM) && defined(OTA_SD_STORE)
  bool handleSdCardGetCmd(const char* config, char* reply);
  bool handleSdCardSetCmd(const char* config, char* reply);
#endif

  // Observer/MQTT/WiFi/timezone/alert/SNMP CLI handling lives in the fork-owned
  // CommonCLI_Observer.cpp to keep these branches out of the upstream-tracked
  // CommonCLI.cpp. Each returns true if it recognized (handled) the command, or
  // false to fall through to the base get/set parsing.
  bool handleObserverSetCmd(uint32_t sender_timestamp, const char* config, char* reply);
  bool handleObserverGetCmd(uint32_t sender_timestamp, const char* config, char* reply);
  // Observer-only top-level commands (ota check/update, tls.bundletest, alert test)
  // also live in CommonCLI_Observer.cpp; returns true if it handled the command.
  bool handleObserverCommand(uint32_t sender_timestamp, char* command, char* reply);

public:
  void beginManagement(mesh::Mesh& mesh, FILESYSTEM* fs);
  void loopManagement();
  // Shared delivery configuration for scheduled/background data producers.
  // Fresh installs use a zero-hop direct path and automatic region scope;
  // producers retain independent disabled-by-default schedules.
  bool getDataTxPath(const uint8_t*& path, uint8_t& path_len) const;
  bool resolveDataTxScope(TransportKey& scope, char* resolved_name = nullptr,
                          size_t resolved_name_size = 0,
                          bool* ambiguous = nullptr) const;
  // True if a saved shared route already takes precedence or the legacy path
  // was committed. False means migration failed and reporting must stop.
  bool adoptLegacyDataTxPath(const uint8_t* path, uint8_t path_len);
  bool setDataTxPath(const char* spec, char* reply, size_t reply_size);
  bool saveCommonPrefs();
  bool savePrimaryRadioParams(float freq, float bw, uint8_t sf, uint8_t cr,
                              uint16_t preamble);
  mesh::RadioProfileCLI& radioProfiles() { return _radio_profiles; }
  const mesh::RadioProfileCLI& radioProfiles() const { return _radio_profiles; }
#if MESH_ENABLE_RADIO_PRESETS
  mesh::RadioPresetCLI& radioPresets() { return _radio_presets; }
  const mesh::RadioPresetCLI& radioPresets() const { return _radio_presets; }
#endif
  // Bind only after the role has loaded its saved regions, so boot-time
  // radio2 scope reconciliation does not get replaced by the region image.
  void onRegionsLoaded(FILESYSTEM* fs, bool loaded);
  bool allowsUnmatchedFlood(const mesh::Packet* packet) const {
    // A temporarily unreadable region file must not look like an empty table.
    return _media_regions_ready && _region_map->allowsUnmatchedFlood(packet);
  }
  mesh::MorseReplyHandoff& morseReply() { return _morse_reply; }
  const mesh::MorseReplyHandoff& morseReply() const { return _morse_reply; }
#if MESH_ENABLE_FLEET_CONTROL
  mesh::FleetChannel* fleetChannel() { return _fleet_channel; }
#endif
  static bool calculateRxPowerSavingLevel(uint32_t level, uint8_t sf, float bw, uint32_t preamble,
                                          uint32_t* rx_us, uint32_t* sleep_us, uint16_t radio_preamble);
  static bool recalculateRxPowerSavingFromLevel(NodePrefs* prefs);

  CommonCLI(mesh::MainBoard& board, mesh::RTCClock& rtc, SensorManager& sensors, RegionMap& region_map, ClientACL& acl, NodePrefs* prefs, CommonCLICallbacks* callbacks)
      : _rtc(&rtc), _prefs(prefs), _callbacks(callbacks), _board(&board),
#if defined(ESP32_PLATFORM) || defined(USER_GPIO_CONTROL)
        _user_gpio(board),
#endif
        _sensors(&sensors), _region_map(&region_map), _acl(&acl) { }

  void loadPrefs(FILESYSTEM* _fs);
  void savePrefs(
      FILESYSTEM* _fs,
      PrefsSaveRouting::Scope scope = PrefsSaveRouting::Scope::Both);
  void loop();
#if MESH_ENABLE_BATTERY_FORWARDING
  bool batteryAllowsForward(bool flood, uint8_t incomingFloodHops = UINT8_MAX,
                            uint8_t payloadType = UINT8_MAX, uint8_t profile = UINT8_MAX,
                            uint8_t origin = UINT8_MAX) const;
  bool batteryAllowsTransmit(const mesh::Packet* packet) const;
  uint8_t forwardingBatteryPercent() const {
    loopBatteryForwarding(false, true);
    return _battery_forward_state.valid ? _battery_forward_state.percentage : UINT8_MAX;
  }
#else
  bool batteryAllowsForward(bool, uint8_t = UINT8_MAX, uint8_t = UINT8_MAX,
                            uint8_t = UINT8_MAX, uint8_t = UINT8_MAX) const { return true; }
  bool batteryAllowsTransmit(const mesh::Packet*) const { return true; }
  uint8_t forwardingBatteryPercent() const { return UINT8_MAX; }
#endif
  bool batteryAllowsForward(const mesh::Packet* packet) const {
    return packet && batteryAllowsForward(packet->isRouteFlood(), packet->getPathHashCount(),
        packet->getPayloadType(), packet->radio_profile, packet->radio_origin);
  }
#if MESH_ENABLE_EMERGENCY_POWER
  uint32_t emergencySleepMilliseconds();
  void resetBatteryHibernate() { _hibernate = {}; }
  bool emergencyActive() const { return _emergency_power.active() || _hibernate.lows >= 3; }
  void setEmergencyRadioSleeping(bool sleeping) { _emergency_radio_sleeping = sleeping; }
#else
  uint32_t emergencySleepMilliseconds() { return 0; }
  bool emergencyActive() const { return false; }
  void setEmergencyRadioSleeping(bool) {}
#endif
  uint8_t batteryPercent(uint16_t mv) const;
  bool hasActiveUserGpioTimer() const;
  bool hasPendingTxPower() const { return _tx_power_pending; }
  void servicePendingTxPower();
  bool hasPendingRadioSettings() const {
    return _primary_radio_apply_at || _tx_power_pending || (_rx_settings_pending & RxPendingMask) != 0
        || _radio_profiles.hasPendingTuning();
  }
  bool primaryRadioApplyReady(bool reply_idle = true);
  void servicePendingRxSettings();
  void handleCommand(uint32_t sender_timestamp, char* command, char* reply,
                     const ClientInfo* remote_client = nullptr);
  mesh::MainBoard* getBoard() { return _board; }
  uint8_t buildAdvertData(uint8_t node_type, uint8_t* app_data);
#ifdef WITH_MQTT_BRIDGE
  // Observer config (MQTT/WiFi/timezone/SNMP/alert), persisted to /mqtt_prefs.
  // Exposed so the app can hand it to MQTTBridge/AlertReporter, which read these
  // fields directly (they no longer live in NodePrefs).
  MQTTPrefs* getObserverPrefs() const { return const_cast<MQTTPrefs*>(&_mqtt_prefs); }
#endif
};
