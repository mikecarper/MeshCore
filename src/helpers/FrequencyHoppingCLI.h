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
// FHS1 and FHS2 left bytes 57-58 zero-filled after the NUL-terminated
// plan. Zero means the default, other values store seconds + 1.
// FHS3 uses the previously reserved byte 59 for channel (0-127) and
// the overlap bit. Older readers reject FHS3 instead of joining the wrong plan.
constexpr size_t ScanOffset = RecordSize - 7;
constexpr size_t OptionsOffset = RecordSize - 5;

inline bool valid(Radio& radio, const HopPlan& p) {
  // Reject even if the endpoints pass but a channel falls in a chip's band gap.
  auto params = RadioProfiles::hopParams(p, 0);
  for (uint8_t i = 0; i < p.count; ++i) {
    const float mhz = p.centerHz(i) / 1000000.0f;
    if (mhz <= params.freq) return false; // Includes centers rounded to the same float.
    params.freq = mhz;
    if (!radio.validateProfile(params)) return false;
  }
  return RadioProfiles::safePreamble(params, HopPlan::Preamble);
}

inline void apply(RadioProfiles& profiles, const HopPlan& p, Mode mode, uint32_t now) {
  if (profiles.hopping.mode == mode && profiles.hopping.plan == p) return;
  profiles.hopping.start(p, mode, now, RadioProfiles::minimumListenUs(RadioProfiles::hopParams(p, 0)));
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
      || memcmp(bytes, "FHS", 3) || bytes[3] < '1' || bytes[3] > '3' || bytes[4] > uint8_t(Mode::Leader)
      || (bytes[3] != '3' && bytes[OptionsOffset]) || bytes[ScanOffset - 1] != 0
      || storage::readLE32(bytes + RecordSize - 4)
          != storage::updateCRC32(0xffffffffUL, bytes, RecordSize - 4)
      || !HopPlan::parse(reinterpret_cast<const char*>(bytes + (bytes[3] == '1' ? 5 : 9)), p, bytes[OptionsOffset])) return false;
  if (bytes[3] != '1') p.spacing_seed = storage::readLE32(bytes + 5);
  if (!p.validSpacing()) return false;
  if (bytes[4] != uint8_t(Mode::Off) && (!valid(radio, p)
          || radio.profiles()->primary.protocol != RadioProfileProtocol::MeshCore)) return false;
  const uint16_t scan = storage::readLE16(bytes + ScanOffset);
  if (scan > FrequencyHopping::MaxScanSeconds + 1) return false;
  radio.profiles()->hopping.scan_seconds = scan ? scan - 1 : FrequencyHopping::DefaultScanSeconds;
  apply(*radio.profiles(), p, Mode(bytes[4]), now);
  return true;
}

inline bool save(FILESYSTEM* fs, const HopPlan& p, Mode mode, uint16_t scan_seconds) {
  if (!fs) return false;
  uint8_t bytes[RecordSize] = {'F', 'H', 'S', '1', uint8_t(mode)};
  // Keep the original record size and CRC. FHS2 stores the extra 32 bits
  // separately so maximum-length decimal plans still fit without truncation.
  if (p.spacing_seed || p.options()) {
    bytes[3] = p.options() ? '3' : '2';
    bytes[OptionsOffset] = p.options();
    storage::writeLE32(bytes + 5, p.spacing_seed);
  }
  const unsigned offset = bytes[3] == '1' ? 5 : 9;
  p.format(reinterpret_cast<char*>(bytes + offset), ScanOffset - offset, false);
  if (scan_seconds != FrequencyHopping::DefaultScanSeconds)
    storage::writeLE16(bytes + ScanOffset, scan_seconds + 1);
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
  const bool sync = !strcmp(command, "fhss.sync");
  const bool status = !strcmp(command, "get fhss.sync");
  const bool get_scan = !strcmp(command, "get fhss.scan");
  const bool set_scan = !strncmp(command, "set fhss.scan ", 14);
  if (!get && !sync && !status && !get_scan && !set_scan && strncmp(command, "set fhss ", 9)) return false;
  auto* profiles = radio.profiles();
  if (!profiles) {
    snprintf(reply, size, "Err - FHSS unsupported");
    return true;
  }
  auto& hop = profiles->hopping;
  if (get_scan) {
    snprintf(reply, size, "> %u", unsigned(hop.scan_seconds));
    return true;
  }
  if (set_scan) {
    const char* value = command + 14;
    uint32_t seconds = FrequencyHopping::DefaultScanSeconds;
    if (strcmp(value, "default") && (!HopPlan::number(value, seconds, false, 0)
        || seconds > FrequencyHopping::MaxScanSeconds)) {
      snprintf(reply, size, "Err - set fhss.scan 0-%u seconds or default", unsigned(FrequencyHopping::MaxScanSeconds));
    } else if (!save(fs, hop.plan, hop.mode, uint16_t(seconds))) {
      snprintf(reply, size, "Err - FHSS save unconfirmed");
    } else {
      hop.scan_seconds = uint16_t(seconds);
      snprintf(reply, size, "OK - FHSS scan %u s", unsigned(seconds));
    }
    return true;
  }
  if (status) {
    int used = snprintf(reply, size, "> %s hz=%lu cycle=%lums channel=%u slot=%u clock=%s last=%s utc=%lu%s",
        hop.active() ? hop.syncStatus() : "off", (unsigned long)hop.plan.centerHz(hop.plan.sync_channel),
        (unsigned long)hop.cycleMs(), unsigned(hop.plan.sync_channel), unsigned(hop.syncSlot()), hop.clockName(hop.source()),
        hop.clockName(hop.lastSource()), (unsigned long)hop.lastEpoch(), hop.usingDataPhase() ? " phase=data" : "");
    if (hop.lockHoldMs() && used >= 0 && size_t(used) < size)
      used += snprintf(reply + used, size - used, " hold_s=%lu", (unsigned long)(hop.lockHoldMs() / 1000));
    if (used >= 0 && size_t(used) < size) {
      if (hop.mode == Mode::Leader && hop.lastSource() != FrequencyHopping::Clock::None)
        snprintf(reply + used, size - used, " peer_phase_ms=%d", int(hop.lastPeerPhaseMs()));
      else if (hop.recoveries())
        snprintf(reply + used, size - used, " recoveries=%lu adjust_ms=%d",
            (unsigned long)hop.recoveries(), int(hop.lastAdjustmentMs()));
    }
    return true;
  }
  if (sync) {
    snprintf(reply, size, "%s", !hop.active() ? "Err - FHSS off" :
        hop.mode == Mode::Follow ? "Err - passive follower" :
        hop.requestTime(millis()) ? "OK - FHSS time request pending" : "OK - already pending");
    return true;
  }
  if (get) {
    char plan[64];
    hop.plan.format(plan, sizeof plan);
    if (hop.active()) {
      const int used = snprintf(reply, size, "> %s %s %s slot=%u hz=%lu radio2=off", plan, modeName(hop.mode),
          hop.status(), unsigned(hop.slot()), (unsigned long)hop.targetHz());
      if (hop.dataStarts() && used >= 0 && size_t(used) < size)
        snprintf(reply + used, size - used, " tx_slot=%u tx_starts=%lu",
            unsigned(hop.lastTxSlot()), (unsigned long)hop.dataStarts());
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
    snprintf(reply, size, "Err - set fhss count,[orderSeed,[spacingSeed,[syncChannel,[overlap,]]]]lowMHz,highMHz,bwKHz,sf,cr or default|auto|leader|follow|off");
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
  if (!save(fs, p, mode, hop.scan_seconds)) {
    snprintf(reply, size, "Err - FHSS save unconfirmed");
    return true;
  }
  apply(*profiles, p, mode, millis());
  snprintf(reply, size, "OK - FHSS %s%s", modeName(mode), hop.active() ? ", radio2 suspended" : "");
  return true;
}
} } // namespace mesh::fhss
