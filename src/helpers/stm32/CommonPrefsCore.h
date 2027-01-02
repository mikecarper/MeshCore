#pragma once

#include <stddef.h>
#include <stdint.h>
#include <helpers/AGCDefaults.h>

namespace mesh::stm32 {

// The core and radio fields fit in one-byte lengths. Retry lists can span
// more than 255 bytes, so their descriptors retain the full length below.
struct __attribute__((packed)) SmallPrefField {
  uint16_t offset;
  uint8_t size;
};

struct CommonPrefField {
  uint16_t offset;
  uint16_t size;
};

constexpr uint16_t CommonPrefPadding = UINT16_MAX;
#ifdef WITH_MQTT_BRIDGE
constexpr uint16_t BridgeOptions = UINT16_MAX - 2;
#else
constexpr uint16_t BridgeOptions = CommonPrefPadding;
#endif
#if defined(MESH_RXPS_FIXED_SX1262) || MESH_RADIO_AUTO_FAMILY || MESH_RADIO_AUTO_LR1121
constexpr uint16_t AgcPadding = UINT16_MAX - 1;
#else
constexpr uint16_t AgcPadding = CommonPrefPadding;
#endif

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Winvalid-offsetof"
#define COMMON_PREF_FIELD(field) {offsetof(NodePrefs, field), sizeof(((NodePrefs*)nullptr)->field)}

// Fixed /com_prefs offsets 0-289. Object offsets are independent of the wire
// order and include the locations used to read the two legacy marker bytes.
constexpr SmallPrefField CommonPrefsCore[] = {
    COMMON_PREF_FIELD(airtime_factor),
    COMMON_PREF_FIELD(node_name),
    {CommonPrefPadding, 4},
    COMMON_PREF_FIELD(node_lat),
    COMMON_PREF_FIELD(node_lon),
    COMMON_PREF_FIELD(password),
    COMMON_PREF_FIELD(freq),
    COMMON_PREF_FIELD(tx_power_dbm),
    COMMON_PREF_FIELD(disable_fwd),
    COMMON_PREF_FIELD(advert_interval),
    COMMON_PREF_FIELD(radio2_flood_advert_disabled),  // 79
    COMMON_PREF_FIELD(rx_delay_base),
    COMMON_PREF_FIELD(tx_delay_factor),
    COMMON_PREF_FIELD(guest_password),
    COMMON_PREF_FIELD(direct_tx_delay_factor),
    {AgcPadding, 4},  // 108-111, including the SX1262 migration marker
    COMMON_PREF_FIELD(sf),
    COMMON_PREF_FIELD(cr),
    COMMON_PREF_FIELD(allow_read_only),
    COMMON_PREF_FIELD(multi_acks),
    COMMON_PREF_FIELD(bw),
    COMMON_PREF_FIELD(agc_reset_interval),
    COMMON_PREF_FIELD(path_hash_mode),
    COMMON_PREF_FIELD(loop_detect),
    COMMON_PREF_FIELD(usb_logging_always),  // 123
    COMMON_PREF_FIELD(flood_max),
    COMMON_PREF_FIELD(flood_advert_interval),
    COMMON_PREF_FIELD(interference_threshold),
    COMMON_PREF_FIELD(bridge_enabled),
    COMMON_PREF_FIELD(bridge_delay),
    COMMON_PREF_FIELD(bridge_pkt_src),
    COMMON_PREF_FIELD(bridge_baud),
    COMMON_PREF_FIELD(bridge_channel),
    COMMON_PREF_FIELD(bridge_secret),
    COMMON_PREF_FIELD(powersaving_enabled),
    COMMON_PREF_FIELD(reboot_interval),
    {BridgeOptions, 2},  // 154-155: MQTT WebConfig autostart marker
    COMMON_PREF_FIELD(gps_enabled),
    COMMON_PREF_FIELD(gps_interval),
    COMMON_PREF_FIELD(advert_loc_policy),
    COMMON_PREF_FIELD(discovery_mod_timestamp),
    COMMON_PREF_FIELD(adc_multiplier),
    COMMON_PREF_FIELD(owner_info),
};

constexpr uint16_t UsbLoggingAlwaysOffset = offsetof(NodePrefs, usb_logging_always);
#undef COMMON_PREF_FIELD
#pragma GCC diagnostic pop

// The nRF52 core still uses C++11 constexpr rules.
constexpr uint16_t commonPrefsCoreSize(size_t count = sizeof(CommonPrefsCore) / sizeof(CommonPrefsCore[0])) {
  return count ? CommonPrefsCore[count - 1].size + commonPrefsCoreSize(count - 1) : 0;
}
static_assert(commonPrefsCoreSize() == 290, "Common preferences core wire length changed");

template <typename Reader>
void readCommonPrefsCore(Reader& file, NodePrefs& prefs) {
  uint8_t padding[4];
  uint8_t agc[4] = {};
  auto* bytes = reinterpret_cast<uint8_t*>(&prefs);
  prefs.radio2_flood_advert_disabled = 0xFF;
  prefs.usb_logging_always = 0;
  for (auto field : CommonPrefsCore) {
#ifdef WITH_MQTT_BRIDGE
    if (field.offset == BridgeOptions) {
      if (file.read(padding, 2) == 2)
        prefs.webconfig_autostart = padding[0] == 0x57 && padding[1] == 0x43;
      continue;
    }
#endif
    auto* data = field.offset >= AgcPadding ? padding : bytes + field.offset;
    if (field.offset == AgcPadding && agcDefaults::sx1262()) data = agc;
    file.read(data, field.size);
  }

  const auto size = file.size();
  prefs.agc_reset_interval = agcDefaults::primary(prefs.agc_reset_interval, agc[3]);
  if (size == 290 && prefs.radio2_flood_advert_disabled == 1) prefs.rx_boosted_gain = 1;
  prefs.radio2_flood_advert_disabled = size > 290 && prefs.radio2_flood_advert_disabled == 0xA5 ? 0xA5 : 0;
  prefs.usb_logging_always = prefs.usb_logging_always == 0xA1 ? 1 : 0;
}

template <typename Writer>
void writeCommonPrefsCore(Writer& file, const NodePrefs& prefs) {
  const uint8_t padding[4] = {};
  const uint8_t agc[4] = {0, 0, 0, agcDefaults::marker()};
  const uint8_t usb_logging_policy = prefs.usb_logging_always == 1 ? 0xA1 : 0;
  const auto* bytes = reinterpret_cast<const uint8_t*>(&prefs);
  for (auto field : CommonPrefsCore) {
#ifdef WITH_MQTT_BRIDGE
    if (field.offset == BridgeOptions) {
      const uint8_t enabled[] = {0x57, 0x43};
      file.write(prefs.webconfig_autostart == 1 ? enabled : padding, 2);
      continue;
    }
#endif
    const auto* data = field.offset >= AgcPadding ? padding : bytes + field.offset;
    if (field.offset == AgcPadding && agc[3]) data = agc;
    if (field.offset == UsbLoggingAlwaysOffset) data = &usb_logging_policy;
    file.write(data, field.size);
  }
}

}  // namespace mesh::stm32
