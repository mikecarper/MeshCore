#pragma once

#include <stddef.h>
#include <stdint.h>

namespace mesh::stm32 {

struct CommonPrefField {
  uint16_t offset;
  uint16_t size;
};

constexpr uint16_t CommonPrefPadding = UINT16_MAX;

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Winvalid-offsetof"
#define COMMON_PREF_FIELD(field) {offsetof(NodePrefs, field), sizeof(((NodePrefs*)nullptr)->field)}

// Fixed /com_prefs offsets 0-289. Object offsets are independent of the wire
// order and include the locations used to read the two legacy marker bytes.
constexpr CommonPrefField CommonPrefsCore[] = {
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
    {CommonPrefPadding, 4},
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
    {CommonPrefPadding, 2},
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

constexpr uint16_t commonPrefsCoreSize() {
  uint16_t size = 0;
  for (auto field : CommonPrefsCore) size += field.size;
  return size;
}
static_assert(commonPrefsCoreSize() == 290, "Common preferences core wire length changed");

template <typename Reader>
void readCommonPrefsCore(Reader& file, NodePrefs& prefs) {
  uint8_t padding[4];
  auto* bytes = reinterpret_cast<uint8_t*>(&prefs);
  prefs.radio2_flood_advert_disabled = 0xFF;
  prefs.usb_logging_always = 0;
  for (auto field : CommonPrefsCore) {
    file.read(field.offset == CommonPrefPadding ? padding : bytes + field.offset, field.size);
  }

  const auto size = file.size();
  if (size == 290 && prefs.radio2_flood_advert_disabled == 1) prefs.rx_boosted_gain = 1;
  prefs.radio2_flood_advert_disabled = size > 290 && prefs.radio2_flood_advert_disabled == 0xA5 ? 0xA5 : 0;
  prefs.usb_logging_always = prefs.usb_logging_always == 0xA1 ? 1 : 0;
}

template <typename Writer>
void writeCommonPrefsCore(Writer& file, const NodePrefs& prefs) {
  const uint8_t padding[4] = {};
  const uint8_t usb_logging_policy = prefs.usb_logging_always == 1 ? 0xA1 : 0;
  const auto* bytes = reinterpret_cast<const uint8_t*>(&prefs);
  for (auto field : CommonPrefsCore) {
    const auto* data = field.offset == CommonPrefPadding ? padding : bytes + field.offset;
    if (field.offset == UsbLoggingAlwaysOffset) data = &usb_logging_policy;
    file.write(data, field.size);
  }
}

}  // namespace mesh::stm32
