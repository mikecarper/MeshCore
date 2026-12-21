#include "CommonCLI.h"
#include <helpers/BatteryCutoff.h>
#if MESH_ENABLE_BATTERY_FORWARDING
#include "CheckedSettingsFile.h"
#endif
#include <MeshCore.h>
#if defined(NRF52_PLATFORM) && defined(NRF52_POWER_MANAGEMENT)
#include "NRF52VoltagePolicy.h"
#endif
#if MESH_ENABLE_BATTERY_FORWARDING
#if defined(NRF52_PLATFORM) || defined(STM32_PLATFORM)
#include "AtomicFileWriter.h"
#else
#include "ContactFileTransaction.h"
#endif

namespace {
const char* const BATTERY_FORWARD_PATH = "/battery_forward";
const char* const FORWARD_HOPS_PATH = "/forward_hops";

bool readBatteryForwarding(FILESYSTEM* fs, const char* path,
                          mesh::batteryforward::Settings& settings) {
  uint8_t bytes[mesh::batteryforward::RecordSize];
  return mesh::storage::readFixedSettingsFile(fs, path, bytes, sizeof(bytes))
      && mesh::batteryforward::decode(bytes, sizeof(bytes), settings);
}

bool readForwardingHops(FILESYSTEM* fs, const char* path, mesh::batteryforward::HopExceptions& limits) {
  uint8_t bytes[mesh::batteryforward::HopRecordSize];
  return mesh::storage::readFixedSettingsFile(fs, path, bytes, sizeof(bytes))
      && mesh::batteryforward::decode(bytes, sizeof(bytes), limits);
}

bool writeForwardingRecord(FILESYSTEM* fs, const char* path, const uint8_t* bytes, size_t size) {
  if (!fs) return false;
#if defined(NRF52_PLATFORM)
  return mesh::storage::writeCheckedSettingsFile(fs, path, bytes, size)
      == mesh::AtomicFileWriter::Outcome::Committed;
#else
#if defined(STM32_PLATFORM)
  mesh::AtomicFileWriter writer(fs, path);
#else
  mesh::ContactFileTransaction writer(fs, path);
#endif
  if (!writer || writer.write(bytes, size) != size || !writer.commit()) return false;
  uint8_t verified[mesh::batteryforward::RecordSize];
  return mesh::storage::readFixedSettingsFile(fs, path, verified, size)
      && memcmp(bytes, verified, size) == 0;
#endif
}
}

void CommonCLI::loadBatteryForwarding(FILESYSTEM* fs) {
#if MESH_ENABLE_RELAY_DAYLIGHT
  loadRelayDaylight(fs);
#endif
  _forward_hops_fs = fs;
  _forward_hops = mesh::batteryforward::HopExceptions{};
#if defined(ESP32_PLATFORM) || defined(RP2040_PLATFORM)
  if (!mesh::ContactFileTransaction::recover(fs, FORWARD_HOPS_PATH)) _forward_hops_fs = nullptr;
#endif
  if (_forward_hops_fs && !readForwardingHops(fs, FORWARD_HOPS_PATH, _forward_hops))
    readForwardingHops(fs, "/forward_hops.bak", _forward_hops);

  _battery_forward_fs = fs;
  _battery_forward_settings = mesh::batteryforward::Settings{};
  _battery_forward_state = mesh::batteryforward::State{};
#if defined(ESP32_PLATFORM) || defined(RP2040_PLATFORM)
  if (!mesh::ContactFileTransaction::recover(fs, BATTERY_FORWARD_PATH)) {
    _battery_forward_fs = nullptr;
    return;
  }
#endif
  mesh::batteryforward::Settings loaded;
  if (readBatteryForwarding(fs, BATTERY_FORWARD_PATH, loaded)
      || readBatteryForwarding(fs, "/battery_forward.bak", loaded))
    _battery_forward_settings = loaded;
}

bool CommonCLI::saveBatteryForwarding(const mesh::batteryforward::Settings& settings) {
  if (!_battery_forward_fs || !mesh::batteryforward::validSettings(settings)) return false;
  uint8_t bytes[mesh::batteryforward::RecordSize];
  mesh::batteryforward::encode(bytes, settings);
  return writeForwardingRecord(_battery_forward_fs, BATTERY_FORWARD_PATH, bytes, sizeof(bytes));
}

bool CommonCLI::saveForwardingHops(const mesh::batteryforward::HopExceptions& limits) {
  uint8_t bytes[mesh::batteryforward::HopRecordSize];
  mesh::batteryforward::encode(bytes, limits);
  return writeForwardingRecord(_forward_hops_fs, FORWARD_HOPS_PATH, bytes, sizeof(bytes));
}
#endif  // MESH_ENABLE_BATTERY_FORWARDING

uint16_t CommonCLI::batteryEmptyMv() const {
#if defined(NRF52_PLATFORM) && defined(NRF52_POWER_MANAGEMENT)
  return mesh::power::configuredEmpty();
#else
#ifdef BATT_MIN_MILLIVOLTS
  const uint16_t compiled = BATT_MIN_MILLIVOLTS;
#else
  const uint16_t compiled = 3000;
#endif
#if MESH_ENABLE_BATTERY_FORWARDING
  if (_battery_forward_settings.emptyMv) return _battery_forward_settings.emptyMv;
#endif
  return compiled;
#endif
}

uint16_t CommonCLI::batteryFullMv() const {
#if defined(NRF52_PLATFORM) && defined(NRF52_POWER_MANAGEMENT)
  return mesh::power::configuredFull();
#else
#ifdef BATT_MAX_MILLIVOLTS
  const uint16_t compiled = BATT_MAX_MILLIVOLTS;
#else
  const uint16_t compiled = 4200;
#endif
#if MESH_ENABLE_BATTERY_FORWARDING
  if (_battery_forward_settings.fullMv) return _battery_forward_settings.fullMv;
#endif
  return compiled;
#endif
}

uint8_t CommonCLI::batteryPercent(uint16_t mv) const {
  return mesh::batteryforward::percent(mv, batteryEmptyMv(), batteryFullMv());
}

#if MESH_ENABLE_BATTERY_FORWARDING
bool CommonCLI::batteryAllowsTransmit(const mesh::Packet* packet) const {
  // Explicit relay ownership survives path stripping and retry clones. Own
  // replies and OTA session traffic are not inferred from radio routing flags.
  return !packet || !packet->forwarded
      || batteryAllowsForward(packet->isRouteFlood(), packet->relay_received_hops,
                              packet->getPayloadType(), packet->radio_profile, packet->radio_origin);
}

bool CommonCLI::batteryAllowsForward(bool flood, uint8_t incomingFloodHops,
                                    uint8_t payloadType, uint8_t profile, uint8_t origin) const {
  const bool repeatException = flood
      && mesh::batteryforward::matchesHopException(_forward_hops.repeat, incomingFloodHops);
  const bool floodException = flood
      && mesh::batteryforward::matchesHopException(_forward_hops.flood, incomingFloodHops);
#if MESH_ENABLE_RELAY_DAYLIGHT
  if (!relayDaylightAllowsForward(flood, repeatException, floodException, payloadType, profile, origin))
    return false;
#else
  (void)payloadType; (void)profile; (void)origin;
#endif
  // Receive/transmit admission can run before CommonCLI::loop(), including
  // the first packet after boot or a long MCU sleep. Never use a stale gate.
  loopBatteryForwarding();
  return (repeatException || !_battery_forward_state.repeatBlocked)
      && (!flood || floodException || !_battery_forward_state.floodBlocked);
}

void CommonCLI::loopBatteryForwarding(bool force, bool sampleWhenOff) const {
  if (!force && !sampleWhenOff && !_battery_forward_settings.enabled) return;
  const uint32_t now = millis();
  if (!force && !_battery_forward_state.due(now)) return;
  const uint16_t mv = _board->getBattMilliVolts();
  mesh::power::reportBatteryReading(mv, now);
  _battery_forward_state.update(now, mv, batteryPercent(mv),
      mesh::batteryforward::validEndpoints(batteryEmptyMv(), batteryFullMv()),
      _battery_forward_settings);
}

bool CommonCLI::handleBatteryForwardingCommand(const char* command, char* reply) {
#if MESH_ENABLE_RELAY_DAYLIGHT
  if (handleRelayDaylightCommand(command, reply)) return true;
#endif
  if (mesh::batteryforward::handleHopCommand(_forward_hops, command, reply, 157,
      [this](const mesh::batteryforward::HopExceptions& limits) { return saveForwardingHops(limits); }))
    return true;
  if (strncmp(command, "get battery.forward", 19) == 0) {
    const char* tail = command + 19;
    while (*tail == ' ' || *tail == '\t') ++tail;
    if (!*tail) loopBatteryForwarding(true);
  }
  bool saved = false;
  const bool handled = mesh::batteryforward::handleCommand(_battery_forward_settings,
      _battery_forward_state, batteryEmptyMv(), batteryFullMv(),
#if defined(NRF52_PLATFORM) && defined(NRF52_POWER_MANAGEMENT)
      true,
#else
      false,
#endif
      command, reply, 157, [this, &saved](const mesh::batteryforward::Settings& candidate) {
        return saved = saveBatteryForwarding(candidate);
      });
  if (saved) loopBatteryForwarding(true);
  return handled;
}
#endif  // MESH_ENABLE_BATTERY_FORWARDING
