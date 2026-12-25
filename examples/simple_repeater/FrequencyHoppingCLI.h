#pragma once

#include <Dispatcher.h>
#include <helpers/CheckedSettingsFile.h>
#include <helpers/PersistentStoreFormat.h>
#if defined(NRF52_PLATFORM) || defined(STM32_PLATFORM)
#include <helpers/AtomicFileWriter.h>
#else
#include <helpers/ContactFileTransaction.h>
#endif

namespace mesh { namespace fhss {
using Mode = FrequencyHopping::Mode;
constexpr const char* Path = "/fhss";
constexpr size_t RecordSize = 64;

inline bool valid(Radio& radio, const HopPlan& p) {
  // Reject even if the endpoints pass but a channel falls in a chip's band gap.
  auto params = RadioProfiles::hopParams(p, 0);
  for (uint8_t i = 0; i < p.count; ++i) {
    params.freq = p.centerHz(i) / 1000000.0f;
    if (!radio.validateProfile(params)) return false;
  }
  return RadioProfiles::safePreamble(params, HopPlan::Preamble);
}

inline void apply(RadioProfiles& profiles, const HopPlan& p, Mode mode, uint32_t now) {
  if (profiles.hopping.mode == mode && profiles.hopping.plan == p) return;
  profiles.hopping.start(p, mode, now);
  // Invalidate queued traffic once at a network change, never on each hop.
  ++profiles.generation[0];
  // Leave secondary generation intact for automatic profile ownership.
  profiles.resetSwitchTest();
}

inline bool load(Radio& radio, FILESYSTEM* fs, uint32_t now) {
  if (!fs || !radio.profiles()) return false;
#if defined(ESP32_PLATFORM) || defined(RP2040_PLATFORM)
  if (!ContactFileTransaction::recover(fs, Path)) return false;
#endif
  if (!fs->exists(Path)) return true;
  uint8_t bytes[RecordSize];
  HopPlan p;
  if (!storage::readFixedSettingsFile(fs, Path, bytes, sizeof bytes)
      || memcmp(bytes, "FHS1", 4) || bytes[4] > uint8_t(Mode::Leader)
      || bytes[RecordSize - 5] != 0
      || storage::readLE32(bytes + RecordSize - 4)
          != storage::updateCRC32(0xffffffffUL, bytes, RecordSize - 4)
      || !HopPlan::parse(reinterpret_cast<const char*>(bytes + 5), p)
      || (bytes[4] != uint8_t(Mode::Off) && (!valid(radio, p)
          || radio.profiles()->primary.protocol != RadioProfileProtocol::MeshCore))) return false;
  apply(*radio.profiles(), p, Mode(bytes[4]), now);
  return true;
}

inline bool save(FILESYSTEM* fs, const HopPlan& p, Mode mode) {
  if (!fs) return false;
  uint8_t bytes[RecordSize] = {'F', 'H', 'S', '1', uint8_t(mode)};
  p.format(reinterpret_cast<char*>(bytes + 5), RecordSize - 9);
  storage::writeLE32(bytes + RecordSize - 4, storage::updateCRC32(0xffffffffUL, bytes, RecordSize - 4));
  uint8_t verified[RecordSize];
  if (storage::readFixedSettingsFile(fs, Path, verified, sizeof verified)
      && !memcmp(bytes, verified, sizeof bytes)) return true;
#if defined(NRF52_PLATFORM) || defined(STM32_PLATFORM)
  AtomicFileWriter file(fs, Path);
#else
  ContactFileTransaction file(fs, Path);
#endif
  return file && file.write(bytes, sizeof bytes) == sizeof bytes && file.commit()
      && storage::readFixedSettingsFile(fs, Path, verified, sizeof verified)
      && !memcmp(bytes, verified, sizeof bytes);
}

inline const char* modeName(Mode m) {
  return m == Mode::Auto ? "auto" : m == Mode::Follow ? "follow" : m == Mode::Leader ? "leader" : "off";
}

inline bool handle(Radio& radio, FILESYSTEM* fs, const char* command, char* reply, size_t size) {
  const bool get = !strcmp(command, "get fhss");
  if (!get && strncmp(command, "set fhss ", 9)) return false;
  auto* profiles = radio.profiles();
  if (!profiles) {
    snprintf(reply, size, "Err - FHSS unsupported");
    return true;
  }
  auto& hop = profiles->hopping;
  if (get) {
    char plan[56];
    hop.plan.format(plan, sizeof plan);
    if (hop.active()) {
      snprintf(reply, size, "> %s %s %s slot=%u hz=%lu radio2=off", plan, modeName(hop.mode),
          hop.status(), unsigned(hop.slot()), (unsigned long)hop.frequencyHz(hop.slot()));
    } else snprintf(reply, size, "> %s off", plan);
    return true;
  }
  const char* value = command + 9;
  HopPlan p = hop.plan;
  Mode mode = Mode::Auto;
  if (!strcmp(value, "off")) mode = Mode::Off;
  else if (!strcmp(value, "leader")) mode = Mode::Leader;
  else if (!strcmp(value, "follow")) mode = Mode::Follow;
  else if (!strcmp(value, "default")) p = HopPlan{};
  else if (strcmp(value, "on") && strcmp(value, "auto") && !HopPlan::parse(value, p)) {
    snprintf(reply, size, "Err - set fhss count,seed,lowMHz,highMHz,bwKHz,sf,cr or default|auto|leader|follow|off");
    return true;
  }
  if (mode != Mode::Off && (profiles->primary_temporary || profiles->secondary_temporary
      || profiles->primary.protocol != RadioProfileProtocol::MeshCore
#if MESH_ENABLE_RADIO_DIRECTION
      || !radioDirection::radioReceiveAllowed()
#endif
      || radio.isCarrierWaveActive() || radio.isMorseTxActive() || radio.isMorseRxActive()
#if MESH_ENABLE_TX_BEACONS
      || radio.isBeaconRadioOwned()
#endif
#if MESH_OTA_GFSK_ENABLED && defined(ENABLE_OTA)
      || radio.isOtaGfskActive()
#endif
      )) {
    snprintf(reply, size, "Err - requires normal MeshCore radio");
    return true;
  }
  if (mode != Mode::Off && !valid(radio, p)) {
    snprintf(reply, size, "Err - unsupported radio plan");
    return true;
  }
  if (!save(fs, p, mode)) {
    snprintf(reply, size, "Err - FHSS save unconfirmed");
    return true;
  }
  apply(*profiles, p, mode, millis());
  snprintf(reply, size, "OK - FHSS %s%s", modeName(mode), hop.active() ? ", radio2 suspended" : "");
  return true;
}
} } // namespace mesh::fhss
