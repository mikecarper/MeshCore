#pragma once
#include <stdint.h>
#include <string.h>

namespace mesh {
namespace config {

// C2 retains the C1 prefix through Rule. Ordinals are stable across builds.
enum : uint8_t {
  Version = 3, Board = 4, Region = 24, Default = 25, Rule = 28,
  RepeatBattery, RepeatDay, RepeatHops, FloodBattery, FloodDay, FloodHops, Radio2, Cross, Advert,
  Preset, Direct, Heard, Margin, DirectCount, Base, Step, Cr, FloodCount, Path, GroupPath,
  RetryAdvert, Prefixes, Ignore, BridgeRetry, Bucket, Cpu, Gps, Sync, Watchdog, Bridge, Enabled,
  Delay, Source, Rs232, Baud, Uart, Channel, Ingress, Route, Profile, Empty, Full, Cutoff, Boot,
  Alert, Low, Critical, AlertRegion, Mqtt, Iata, MqttTx, MqttRx, Raw, Interval, Slot, Ssid,
  PowerSave, Tx, WifiCli, Eth, Link, Timing,
  DirectDay, DmDay, RadioRepeatDay, Radio2RepeatDay, RadioFloodDay, Radio2FloodDay, Radio2Day,
  FieldCount
};
static constexpr const char* fields[] = {
  "name", "lat", "lon", "ver", "board", "radio", "tx", "radio.rxgain",
  "radio.fem.rxgain", "radio.rxps", "agc.reset.interval", "rxdelay", "txdelay",
  "direct.txdelay", "dutycycle", "multi.acks", "path.hash.mode", "loop.detect",
  "flood.max", "flood.max.unscoped", "flood.max.advert", "repeat",
  "advert.interval", "flood.advert.interval", "region", "region.default",
  "powersaving", "adc.multiplier", "fr",
  "repeat.battery", "repeat.daylight", "repeat.hops", "flood.battery", "flood.daylight",
  "flood.hops", "radio2", "radio2.cross", "radio2.advert", "retry.preset", "direct.retry",
  "direct.retry.heard", "direct.retry.margin", "direct.retry.count", "direct.retry.base",
  "direct.retry.step", "direct.retry.cr", "flood.retry.count", "flood.retry.path",
  "flood.retry.group.path", "flood.retry.advert", "flood.retry.prefixes", "flood.retry.ignore",
  "flood.retry.bridge", "flood.retry.bucket", "cpu.freq", "gps", "gps.sync.interval",
  "radio.watchdog", "bridge.type", "bridge.enabled", "bridge.delay", "bridge.source",
  "rs232.enabled", "bridge.baud", "bridge.uart", "bridge.channel", "bridge.ingress",
  "bridge.route", "battery.profile", "battery.empty", "battery.full", "pwrmgt.cutoff",
  "pwrmgt.bootlock", "battery.alert", "battery.alert.low", "battery.alert.critical",
  "battery.alert.region", "mqtt.enabled", "mqtt.iata", "mqtt.tx", "mqtt.rx", "mqtt.raw",
  "mqtt.interval", "mqtt.slot", "wifi.ssid", "wifi.powersave", "wifi.tx", "wifi.cli",
  "eth.mode", "link.status", "radio2.timing",
  "direct.daylight", "dm.daylight", "radio.repeat.daylight", "radio2.repeat.daylight",
  "radio.flood.daylight", "radio2.flood.daylight", "radio2.daylight"
};
static_assert(sizeof(fields) / sizeof(*fields) == FieldCount && FieldCount < 100, "C2 schema changed");

// The client needs every label. Senders only need the keys they actually
// query. Slice the shared schema at compile time for the small STM32 image.
#if defined(MESH_STM32_MINI_CLI_PACKING)
template<unsigned First, unsigned Last>
struct Keys {
  const char* names[Last - First + 1]{};
  constexpr Keys() {
    for (unsigned i = First; i <= Last; ++i) names[i - First] = fields[i];
  }
};
inline const char* queryKey(unsigned field) {
  static constexpr Keys<0, Rule - 1> core;
  static constexpr Keys<Radio2, Bucket> retry;
  if (field < Rule) return core.names[field];
  if (field >= Radio2 && field <= Bucket) return retry.names[field - Radio2];
  if (field == Bridge || field == Timing) return field == Bridge ? fields[Bridge] : fields[Timing];
  return nullptr;
}
#else
inline const char* queryKey(unsigned field) { return fields[field]; }
#endif

inline bool repeated(unsigned field) {
  return field == Region || field == Rule || field == Bucket || field == Route || field == Slot;
}

inline unsigned pageNumber(const char* text) {
  unsigned n = 0;
  while (*text >= '0' && *text <= '9') {
    n = n * 10 + (*text++ - '0');
    if (n > 999) return 0;
  }
  return *text ? 0 : n;
}

} // namespace config
} // namespace mesh
