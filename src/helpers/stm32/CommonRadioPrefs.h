#pragma once

#include "CommonPrefsCore.h"

namespace mesh::stm32 {

// Wire order from offset 811 to the byte before the bridge profile marker.
// Never copy NodePrefs padding or assume its members are adjacent in memory.
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Winvalid-offsetof"
#define RADIO_PREF_FIELD(name) {offsetof(NodePrefs, name), sizeof(((NodePrefs*)nullptr)->name)}
constexpr CommonPrefField RadioPrefFields[] = {
    RADIO_PREF_FIELD(rx_powersaving_enabled),
    RADIO_PREF_FIELD(rx_ps_rx_us),
    RADIO_PREF_FIELD(rx_ps_sleep_us),
    RADIO_PREF_FIELD(rx_ps_level),
    RADIO_PREF_FIELD(rx_ps_preamble),
    RADIO_PREF_FIELD(battery_alert_region),
    RADIO_PREF_FIELD(flood_retry_group_max_path),
    RADIO_PREF_FIELD(rx_watchdog_enabled),
    RADIO_PREF_FIELD(system_watchdog_enabled),
    RADIO_PREF_FIELD(extra_sf),
    RADIO_PREF_FIELD(radio_fem_txgain),
    RADIO_PREF_FIELD(usb_logging_enabled),
    RADIO_PREF_FIELD(bridge_uart),
    RADIO_PREF_FIELD(bridge_format),
    RADIO_PREF_FIELD(primary_radio_preamble),
    RADIO_PREF_FIELD(espnow_bridge_enabled),
    RADIO_PREF_FIELD(gps_sync_interval_hours),
    RADIO_PREF_FIELD(usb_debug_enabled),
    RADIO_PREF_FIELD(trace_when_repeat_off),
    RADIO_PREF_FIELD(ota_channel),
};
#undef RADIO_PREF_FIELD
#pragma GCC diagnostic pop

template <typename Reader>
void readRadioPrefs(Reader& file, NodePrefs& prefs, bool has_rxps) {
  auto* bytes = reinterpret_cast<uint8_t*>(&prefs);
  // RXPS is a single optional group. Check each subsequent field separately
  // so short legacy files consume exactly the same bytes as the full loader.
  constexpr unsigned region = 5;
  constexpr unsigned detectors = 9;
  for (unsigned i = has_rxps ? 0 : region; i < detectors; ++i) {
    auto field = RadioPrefFields[i];
    if (i >= region && file.available() < field.size) continue;
    file.read(bytes + field.offset, field.size);
    if (i == region) prefs.battery_alert_region[sizeof(prefs.battery_alert_region) - 1] = 0;
  }
  // The caller handles the detector list, preamble checks and bridge markers.
}

template <typename Writer>
void writeRadioPrefs(Writer& file, const NodePrefs& prefs) {
  const auto* bytes = reinterpret_cast<const uint8_t*>(&prefs);
  for (auto field : RadioPrefFields) file.write(bytes + field.offset, field.size);
}

}  // namespace mesh::stm32
