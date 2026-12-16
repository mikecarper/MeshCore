#pragma once

#include "CommonPrefsCore.h"

namespace mesh::stm32 {

// Wio-E5 Mini uses the same field reads as the ordinary loader, including
// the per-field availability tests on older /com_prefs images.
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Winvalid-offsetof"
#define RETRY_FIELD(name) {offsetof(NodePrefs, name), sizeof(((NodePrefs*)nullptr)->name)}

constexpr CommonPrefField DirectRetryFields[] = {
    RETRY_FIELD(retry_preset),
    RETRY_FIELD(direct_retry_attempts),
    RETRY_FIELD(direct_retry_base_ms),
    RETRY_FIELD(direct_retry_step_ms),
    RETRY_FIELD(direct_retry_snr_margin_x4),
    RETRY_FIELD(direct_retry_cr4_snr_x4),
    RETRY_FIELD(direct_retry_cr5_snr_x4),
    RETRY_FIELD(direct_retry_cr7_snr_x4),
    RETRY_FIELD(direct_retry_cr8_snr_x4),
    RETRY_FIELD(direct_retry_enabled),
    RETRY_FIELD(direct_retry_cr_enabled),
    RETRY_FIELD(direct_retry_prefs_magic),
};

constexpr CommonPrefField FloodRetryFields[] = {
    RETRY_FIELD(flood_retry_prefixes),
    RETRY_FIELD(flood_retry_bridge_enabled),
    RETRY_FIELD(flood_retry_bridge_buckets),
    RETRY_FIELD(flood_retry_ignore_prefixes),
    RETRY_FIELD(flood_retry_advert_enabled),
    RETRY_FIELD(battery_alert_enabled),
    RETRY_FIELD(battery_alert_low_percent),
    RETRY_FIELD(battery_alert_critical_percent),
    RETRY_FIELD(direct_retry_recent_enabled),
    RETRY_FIELD(flood_channel_data_enabled),
    RETRY_FIELD(legacy_flood_channel_block_max_hops),
    RETRY_FIELD(flood_channel_data_max_hops),
    RETRY_FIELD(telemetry_access),
};

#undef RETRY_FIELD
#pragma GCC diagnostic pop

template <typename Reader, size_t N>
void readRetryFields(Reader& file, NodePrefs& prefs, const CommonPrefField (&fields)[N], bool optional) {
  auto* bytes = reinterpret_cast<uint8_t*>(&prefs);
  for (auto field : fields) {
    if (!optional || file.available() >= field.size) file.read(bytes + field.offset, field.size);
  }
}

}  // namespace mesh::stm32
