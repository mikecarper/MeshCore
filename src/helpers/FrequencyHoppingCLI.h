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
// FHS4 stores a custom pulse interval and both seeds in binary, leaving
// 42 bytes for the CSV with a one-digit placeholder for the order seed.
constexpr size_t PulseOffset = 9;
constexpr size_t OrderOffset = 11;
constexpr size_t PulsePlanOffset = 15;
// FHS5 adds the preamble after the two binary seeds and pulse interval.
constexpr size_t PreamblePlanOffset = PulsePlanOffset + 2;
// FHS6 adds the sync bandwidth in Hz. Both seeds are binary, so the
// remaining 36 bytes fit "128,2499.999,2500.000,1625.000,12,8" and NUL.
// FHS7 replaces the text area with a binary grid plan. Keep the original
// record size, timers, seeds, preamble, sync bandwidth and checksum offsets.
constexpr size_t MixedPlanOffset = PreamblePlanOffset + 4;
constexpr size_t ScanOffset = RecordSize - 7;
constexpr size_t OptionsOffset = RecordSize - 5;

inline bool valid(Radio& radio, const HopPlan& p) {
  // Reject even if the endpoints pass but a channel falls in a chip's band gap.
  float previous = 0;
  for (uint8_t i = 0; i < p.count; ++i) {
    const float mhz = p.centerHz(i) / 1000000.0f;
    if (mhz <= previous) return false; // Includes centers rounded to the same float.
    previous = mhz;
    const auto params = RadioProfiles::hopParams(p, mhz, i == p.sync_channel);
    if (!radio.validateProfile(params) || !RadioProfiles::safePreamble(params, p.preamble)) return false;
  }
  return true;
}

inline void apply(RadioProfiles& profiles, const HopPlan& p, Mode mode, uint32_t now) {
  if (profiles.configuredHopMode() == mode && profiles.hopping.plan == p) return;
  profiles.resume_mode = Mode::Off;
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
      || memcmp(bytes, "FHS", 3) || bytes[3] < '1' || bytes[3] > '7' || bytes[4] > uint8_t(Mode::Leader)
      || (bytes[3] < '3' && bytes[OptionsOffset]) || bytes[ScanOffset - 1] != 0
      || storage::readLE32(bytes + RecordSize - 4)
          != storage::updateCRC32(0xffffffffUL, bytes, RecordSize - 4)) return false;
  if (bytes[3] == '7') {
    const uint8_t* data = bytes + MixedPlanOffset;
    p.count = data[0];
    p.sf = data[1];
    p.cr = data[2];
    p.grid = data[3];
    p.low_khz = storage::readLE32(data + 4);
    p.high_khz = storage::readLE32(data + 8);
    p.bw_hz = storage::readLE32(data + 12);
    p.sync_khz = storage::readLE32(data + 16);
    p.sync_channel = bytes[OptionsOffset] & 0x7f;
    p.overlap = bytes[OptionsOffset] & 0x80;
    if ((!p.grid && !p.sync_khz) || p.count < 2 || p.count > HopPlan::MaxChannels || p.sync_channel >= p.count
        || p.sf < 5 || p.sf > 12 || p.cr < 4 || p.cr > 8 || !p.bw_hz
        || p.low_khz < 137000 || p.high_khz > 2500000 || p.low_khz >= p.high_khz) return false;
  } else {
    const size_t offset = bytes[3] == '6' ? MixedPlanOffset : bytes[3] == '5' ? PreamblePlanOffset
        : bytes[3] == '4' ? PulsePlanOffset : bytes[3] == '1' ? 5 : 9;
    if (!HopPlan::parseFields(reinterpret_cast<const char*>(bytes + offset), p, bytes[OptionsOffset], false)
        || p.sync_bw_hz || p.grid || p.sync_khz) return false;
  }
  if (bytes[3] >= '6') {
    p.sync_bw_hz = storage::readLE32(bytes + PreamblePlanOffset);
    if ((!p.sync_bw_hz && bytes[3] == '6') || p.sync_bw_hz == p.bw_hz) return false;
  }
  if (bytes[3] >= '5') {
    p.preamble = storage::readLE16(bytes + PulsePlanOffset);
    if (p.preamble < 8 || p.preamble > RadioProfiles::MaxPreamble) return false;
  }
  if (bytes[3] != '1') p.spacing_seed = storage::readLE32(bytes + 5);
  uint16_t pulse = FrequencyHopping::DefaultPulseSeconds;
  if (bytes[3] >= '4') {
    p.seed = storage::readLE32(bytes + OrderOffset);
    pulse = storage::readLE16(bytes + PulseOffset);
    if (pulse > FrequencyHopping::MaxPulseSeconds) return false;
  }
  if (!p.validSpacing()) return false;
  if (bytes[4] != uint8_t(Mode::Off) && (!valid(radio, p)
          || radio.profiles()->primary.protocol != RadioProfileProtocol::MeshCore)) return false;
  const uint16_t scan = storage::readLE16(bytes + ScanOffset);
  if (scan > FrequencyHopping::MaxScanSeconds + 1) return false;
  radio.profiles()->hopping.scan_seconds = scan ? scan - 1 : FrequencyHopping::DefaultScanSeconds;
  radio.profiles()->hopping.pulse_seconds = pulse;
  apply(*radio.profiles(), p, Mode(bytes[4]), now);
  return true;
}

inline bool save(FILESYSTEM* fs, HopPlan p, Mode mode, uint16_t scan_seconds, uint16_t pulse_seconds) {
  if (!fs) return false;
  uint8_t bytes[RecordSize] = {'F', 'H', 'S', '1', uint8_t(mode)};
  // Keep the original record size and CRC. FHS2 stores the extra 32 bits
  // separately so maximum-length decimal plans still fit without truncation.
  const bool binary = p.grid || p.sync_khz;
  const bool symbols = binary || p.sync_bw_hz || p.preamble != HopPlan::DefaultPreamble;
  const bool custom = symbols || pulse_seconds != FrequencyHopping::DefaultPulseSeconds;
  if (custom || p.spacing_seed || p.options()) {
    bytes[3] = binary ? '7' : p.sync_bw_hz ? '6' : symbols ? '5' : custom ? '4' : p.options() ? '3' : '2';
    bytes[OptionsOffset] = p.options();
    storage::writeLE32(bytes + 5, p.spacing_seed);
  }
  if (custom) {
    storage::writeLE16(bytes + PulseOffset, pulse_seconds);
    storage::writeLE32(bytes + OrderOffset, p.seed);
    p.seed = 1;
  }
  if (symbols) storage::writeLE16(bytes + PulsePlanOffset, p.preamble);
  if (p.sync_bw_hz) storage::writeLE32(bytes + PreamblePlanOffset, p.sync_bw_hz);
  if (binary) {
    uint8_t* data = bytes + MixedPlanOffset;
    data[0] = p.count;
    data[1] = p.sf;
    data[2] = p.cr;
    data[3] = p.grid;
    storage::writeLE32(data + 4, p.low_khz);
    storage::writeLE32(data + 8, p.high_khz);
    storage::writeLE32(data + 12, p.bw_hz);
    storage::writeLE32(data + 16, p.sync_khz);
  } else {
    const size_t offset = p.sync_bw_hz ? MixedPlanOffset : symbols ? PreamblePlanOffset
        : custom ? PulsePlanOffset : bytes[3] == '1' ? 5 : 9;
    p.format(reinterpret_cast<char*>(bytes + offset), ScanOffset - offset, false);
  }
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

inline bool changesRadio(const char* command) {
  return !strncmp(command, "set fhss.scan ", 14) || !strncmp(command, "set fhss.pulse ", 15)
      || (!strncmp(command, "set fhss ", 9) && strcmp(command + 9, "off"));
}

inline bool handle(Radio& radio, FILESYSTEM* fs, const char* command, char* reply, size_t size) {
  const bool get = !strcmp(command, "get fhss");
  const bool sync = !strcmp(command, "fhss.sync");
  const bool status = !strcmp(command, "get fhss.sync");
  const bool get_scan = !strcmp(command, "get fhss.scan");
  const bool set_scan = !strncmp(command, "set fhss.scan ", 14);
  const bool get_pulse = !strcmp(command, "get fhss.pulse");
  const bool set_pulse = !strncmp(command, "set fhss.pulse ", 15);
  if (!get && !sync && !status && !get_scan && !set_scan && !get_pulse && !set_pulse
      && strncmp(command, "set fhss ", 9)) return false;
  auto* profiles = radio.profiles();
  if (!profiles) {
    snprintf(reply, size, "Err - FHSS unsupported");
    return true;
  }
  auto& hop = profiles->hopping;
  if (get_scan || get_pulse) {
    snprintf(reply, size, "> %u", unsigned(get_scan ? hop.scan_seconds : hop.pulse_seconds));
    return true;
  }
  if (set_scan || set_pulse) {
    const char* value = command + (set_scan ? 14 : 15);
    const char* name = set_scan ? "scan" : "pulse";
    const unsigned limit = set_scan ? FrequencyHopping::MaxScanSeconds : FrequencyHopping::MaxPulseSeconds;
    uint32_t seconds = set_scan ? FrequencyHopping::DefaultScanSeconds : FrequencyHopping::DefaultPulseSeconds;
    if (strcmp(value, "default") && (!HopPlan::number(value, seconds, false, 0)
        || seconds > limit)) {
      snprintf(reply, size, "Err - set fhss.%s 0-%u seconds or default", name, limit);
    } else if (!save(fs, hop.plan, profiles->configuredHopMode(), set_scan ? seconds : hop.scan_seconds,
                     set_pulse ? seconds : hop.pulse_seconds)) {
      snprintf(reply, size, "Err - FHSS save unconfirmed");
    } else {
      (set_scan ? hop.scan_seconds : hop.pulse_seconds) = uint16_t(seconds);
      snprintf(reply, size, "OK - FHSS %s %u s", name, unsigned(seconds));
    }
    return true;
  }
  if (status) {
    char width[18] = {};
    if (hop.plan.sync_bw_hz)
      snprintf(width, sizeof width, " bw=%lu.%03lu", (unsigned long)(hop.plan.sync_bw_hz / 1000),
               (unsigned long)(hop.plan.sync_bw_hz % 1000));
    int used = snprintf(reply, size, "> %s hz=%lu cycle=%lums channel=%u slot=%u%s clock=%s last=%s utc=%lu%s",
        hop.active() ? hop.syncStatus() : "off", (unsigned long)hop.plan.centerHz(hop.plan.sync_channel),
        (unsigned long)hop.cycleMs(), unsigned(hop.plan.sync_channel), unsigned(hop.syncSlot()), width, hop.clockName(hop.source()),
        hop.clockName(hop.lastSource()), (unsigned long)hop.lastEpoch(), hop.usingDataPhase() ? " phase=data" : "");
    if (hop.lockHoldMs() && used >= 0 && size_t(used) < size)
      used += snprintf(reply + used, size - used, " hold_s=%lu", (unsigned long)(hop.lockHoldMs() / 1000));
    if (hop.scanning() && hop.scanSamples() && used >= 0 && size_t(used) < size)
      used += snprintf(reply + used, size - used, " samples=%lu hints=%lu",
          (unsigned long)hop.scanSamples(), (unsigned long)hop.scanHints());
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
    char plan[96];
    hop.plan.format(plan, sizeof plan);
    if (hop.active()) {
      int used = snprintf(reply, size, "> %s %s %s slot=%u hz=%lu radio2=off", plan, modeName(hop.mode),
          hop.status(), unsigned(hop.slot()), (unsigned long)hop.targetHz());
      if (hop.dataStarts() && used >= 0 && size_t(used) < size)
        used += snprintf(reply + used, size - used, " tx_slot=%u tx_starts=%lu",
            unsigned(hop.lastTxSlot()), (unsigned long)hop.dataStarts());
      if (hop.tuneFailures() && used >= 0 && size_t(used) < size)
        snprintf(reply + used, size - used, " tune_fail=%lu", (unsigned long)hop.tuneFailures());
    } else if (profiles->hoppingPaused()) {
      snprintf(reply, size, "> %s %s paused tempradio radio2=off", plan, modeName(profiles->resume_mode));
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
    snprintf(reply, size, "Err - set fhss count[:skip],[order,[spacing,[sync[+|@MHz],[overlap,]]]]lowMHz,highMHz,bwKHz[/syncKHz],sf,cr[,preamble] or default|auto|leader|follow|off");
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
  if (!save(fs, p, mode, hop.scan_seconds, hop.pulse_seconds)) {
    snprintf(reply, size, "Err - FHSS save unconfirmed");
    return true;
  }
  apply(*profiles, p, mode, millis());
  snprintf(reply, size, "OK - FHSS %s%s", modeName(mode), RadioProfiles::SupportsSecondary && hop.active() ? ", radio2 suspended" : "");
  return true;
}
} } // namespace mesh::fhss
