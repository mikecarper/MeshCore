#pragma once

#include "CommonPrefsCore.h"

namespace mesh::stm32 {

// Wire order from offset 811 to the byte before the bridge profile marker.
// Never copy NodePrefs padding or assume its members are adjacent in memory.
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Winvalid-offsetof"
#define RADIO_PREF_FIELD(name) {offsetof(NodePrefs, name), sizeof(((NodePrefs*)nullptr)->name)}
constexpr SmallPrefField RadioPrefFields[] = {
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
constexpr unsigned DetectorField = 9;
constexpr unsigned PreambleField = 14;
constexpr unsigned GpsHoursField = 16;
static_assert(RadioPrefFields[DetectorField].offset == offsetof(NodePrefs, extra_sf)
    && RadioPrefFields[PreambleField].offset == offsetof(NodePrefs, primary_radio_preamble)
    && RadioPrefFields[GpsHoursField].offset == offsetof(NodePrefs, gps_sync_interval_hours),
    "Radio preference wire order changed");
#pragma GCC diagnostic pop

template <typename Reader>
void readRadioPrefs(Reader& file, NodePrefs& prefs, bool has_rxps) {
  auto* bytes = reinterpret_cast<uint8_t*>(&prefs);
  // RXPS is a single optional group. Check each subsequent field separately
  // so short legacy files consume exactly the same bytes as the full loader.
  constexpr unsigned region = 5;
  for (unsigned i = has_rxps ? 0 : region; i < DetectorField; ++i) {
    auto field = RadioPrefFields[i];
    if (i >= region && file.available() < field.size) continue;
    file.read(bytes + field.offset, field.size);
    if (i == region) prefs.battery_alert_region[sizeof(prefs.battery_alert_region) - 1] = 0;
  }
  // The caller handles the detector list, preamble checks and bridge markers.
}

// The Mini has no live bridge to configure. Consume its reserved bridge
// bytes in wire order, including the saved RS232 intent on complete files.
template <typename Reader>
void readRadioTail(Reader& file, NodePrefs& prefs, uint16_t maxPreamble, bool& needsUpgrade) {
  auto* bytes = reinterpret_cast<uint8_t*>(&prefs);
  for (unsigned i = DetectorField; i < sizeof(RadioPrefFields) / sizeof(RadioPrefFields[0]); ++i) {
    const auto field = RadioPrefFields[i];
    if (file.available() < field.size) {
      if (i == DetectorField && file.available() > 0) needsUpgrade = true;
      return;
    }
    if (i == PreambleField || i == GpsHoursField) {
      uint16_t value;
      const bool complete = file.read(reinterpret_cast<uint8_t*>(&value), sizeof(value)) == sizeof(value);
      if (i == GpsHoursField) {
        if (!complete) return;
        prefs.gps_sync_interval_hours = value;
      } else if (complete && (!value || (value >= 8 && value <= maxPreamble))) {
        prefs.primary_radio_preamble = value;
      }
    } else {
      file.read(bytes + field.offset, field.size);
    }
  }
  uint8_t marker, intent = 0;
  if (file.read(&marker, 1) == 1 && file.available() >= 2) {
    file.read(&intent, 1);
    file.read(&marker, 1);
    prefs.rs232_bridge_enabled = intent;
  }
}

template <typename Writer>
void writeRadioPrefs(Writer& file, const NodePrefs& prefs) {
  const auto* bytes = reinterpret_cast<const uint8_t*>(&prefs);
  for (auto field : RadioPrefFields) file.write(bytes + field.offset, field.size);
}

}  // namespace mesh::stm32
