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
// FHS8 uses 11 reserved bytes for the network and seven additional skips.
// FHS9 is FHS8 with strict data airtime enabled. Older readers reject
// the record rather than transmitting without the requested limit.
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
    if (!radio.validateProfile(params) || !RadioProfiles::safePreamble(params, params.preamble)) return false;
  }
  return true;
}

inline void apply(RadioProfiles& profiles, const HopPlan& p, Mode mode, uint32_t now) {
  if (profiles.configuredHopMode() == mode && profiles.hopping.plan == p) return;
  profiles.resume_mode = Mode::Off;
  profiles.hopping.start(p, mode, now, RadioProfiles::hopListenUs(p));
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
      || memcmp(bytes, "FHS", 3) || bytes[3] < '1' || bytes[3] > '9' || bytes[4] > uint8_t(Mode::Leader)
      || (bytes[3] < '3' && bytes[OptionsOffset]) || bytes[ScanOffset - 1] != 0
      || storage::readLE32(bytes + RecordSize - 4)
          != storage::updateCRC32(0xffffffffUL, bytes, RecordSize - 4)) return false;
  if (bytes[3] >= '7') {
    const uint8_t* data = bytes + MixedPlanOffset;
    p.count = data[0];
    // FHS8/9 pack a distinct sync SF in the unused high nibble. Old
    // readers see SF > 12 and reject the plan instead of mistuning sync.
    p.sf = data[1] & 15;
    p.sync_sf = data[1] >> 4;
    if (p.sync_sf && (bytes[3] == '7' || p.sync_sf < 5 || p.sync_sf > 12 || p.sync_sf == p.sf)) return false;
    p.cr = data[2];
    p.grid = data[3];
    p.low_khz = storage::readLE32(data + 4);
    p.high_khz = storage::readLE32(data + 8);
    p.bw_hz = storage::readLE32(data + 12);
    p.sync_khz = storage::readLE32(data + 16);
    p.sync_channel = bytes[OptionsOffset] & 0x7f;
    p.overlap = bytes[OptionsOffset] & 0x80;
    if (bytes[3] >= '8') {
      p.network = storage::readLE32(data + 20);
      memcpy(p.more_skips, data + 24, sizeof p.more_skips);
    }
    if ((bytes[3] == '7' && !p.grid && !p.sync_khz) || p.count < 2 || p.count > HopPlan::MaxChannels || p.sync_channel >= p.count
        || p.sf < 5 || p.sf > 12 || p.cr < 4 || p.cr > 8 || !p.bw_hz
        || p.low_khz < 137000 || p.high_khz > 2500000 || p.low_khz >= p.high_khz) return false;
  } else {
    const size_t offset = bytes[3] == '6' ? MixedPlanOffset : bytes[3] == '5' ? PreamblePlanOffset
        : bytes[3] == '4' ? PulsePlanOffset : bytes[3] == '1' ? 5 : 9;
    if (!HopPlan::parseFields(reinterpret_cast<const char*>(bytes + offset), p, bytes[OptionsOffset], false)
        || p.sync_bw_hz || p.sync_sf || p.grid || p.sync_khz || p.network) return false;
  }
  if (bytes[3] >= '6') {
    p.sync_bw_hz = storage::readLE32(bytes + PreamblePlanOffset);
    if ((!p.sync_bw_hz && bytes[3] == '6') || p.sync_bw_hz == p.bw_hz) return false;
  }
  if (bytes[3] >= '5') {
    p.preamble = storage::readLE16(bytes + PulsePlanOffset);
    if (p.preamble < 8 || p.preamble > RadioProfiles::MaxPreamble) return false;
  } else {
    // FHS1-FHS4 implicitly used 32, including fast modems. Preserve the
    // original wire length and plan tag when loading an existing network.
    p.preamble = HopPlan::DefaultPreamble;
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
  radio.profiles()->hopping.strict = bytes[3] == '9';
  apply(*radio.profiles(), p, Mode(bytes[4]), now);
  return true;
}

inline bool save(FILESYSTEM* fs, HopPlan p, Mode mode, uint16_t scan_seconds, uint16_t pulse_seconds, bool strict) {
  if (!fs) return false;
  uint8_t bytes[RecordSize] = {'F', 'H', 'S', '1', uint8_t(mode)};
  // Keep the original record size and CRC. FHS2 stores the extra 32 bits
  // separately so maximum-length decimal plans still fit without truncation.
#if defined(STM32_PLATFORM) && MESH_FHSS_ONLY
  // A single writer keeps the small STM32 images within the original
  // app slot. The reader accepts all earlier settings versions.
  const bool extended = true;
#else
  const bool extended = strict || p.sync_sf || p.network || p.more_skips[0];
#endif
  const bool binary = extended || p.grid || p.sync_khz;
  const bool symbols = binary || p.sync_bw_hz || p.preamble != HopPlan::DefaultPreamble;
  const bool custom = symbols || pulse_seconds != FrequencyHopping::DefaultPulseSeconds;
  if (custom || p.spacing_seed || p.options()) {
    bytes[3] = strict ? '9' : extended ? '8' : binary ? '7' : p.sync_bw_hz ? '6' : symbols ? '5' : custom ? '4' : p.options() ? '3' : '2';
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
    data[1] = p.packedSF();
    data[2] = p.cr;
    data[3] = p.grid;
    storage::writeLE32(data + 4, p.low_khz);
    storage::writeLE32(data + 8, p.high_khz);
    storage::writeLE32(data + 12, p.bw_hz);
    storage::writeLE32(data + 16, p.sync_khz);
    static_assert(MixedPlanOffset + 24 + sizeof p.more_skips < ScanOffset, "FHSS record too long");
    storage::writeLE32(data + 20, p.network);
    memcpy(data + 24, p.more_skips, sizeof p.more_skips);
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

enum class Command : uint8_t { Unknown, Get, Request, Status, Network, Stats, Scan, Pulse, Strict,
                               SetNetwork, SetScan, SetPulse, SetStrict, Set };

inline Command match(const char* text) {
  // Exact read commands followed by write prefixes (including their space).
  static const char names[] = "get fhss\0fhss.sync\0get fhss.sync\0get fhss.network\0"
      "get fhss.stats\0get fhss.scan\0get fhss.pulse\0get fhss.strict\0"
      "set fhss.network \0set fhss.scan \0set fhss.pulse \0set fhss.strict \0set fhss ";
  if (*text != 'g' && *text != 's' && *text != 'f') return Command::Unknown;
  const char* name = names;
  for (uint8_t i = 1; i <= uint8_t(Command::Set); ++i) {
    const size_t len = strlen(name);
    if (!strncmp(text, name, len) && (i >= uint8_t(Command::SetNetwork) || !text[len])) return Command(i);
    name += len + 1;
  }
  return Command::Unknown;
}

inline bool changesRadio(const char* command) {
  return match(command) >= Command::SetNetwork && strcmp(command, "set fhss off");
}

inline bool handle(Radio& radio, FILESYSTEM* fs, const char* command, char* reply, size_t size) {
  const Command key = match(command);
  if (key == Command::Unknown) return false;
  // Reuse short replies on the Mini to keep the 240 KiB app slot.
  // The corresponding get commands still return the configured values.
  auto error = [&](const char* detail, const char* compact) {
    snprintf(reply, size, "Err - %s", MESH_MINI_FHSS_REPEATER ? compact : detail);
    return true;
  };
  const bool set_scan = key == Command::SetScan;
  const bool set_pulse = key == Command::SetPulse;
  auto* profiles = radio.profiles();
  if (!profiles) return error("FHSS unsupported", "radio");
  auto& hop = profiles->hopping;
  if (key == Command::Strict || key == Command::SetStrict) {
    if (key == Command::SetStrict) {
      const char* value = command + sizeof("set fhss.strict ") - 1;
      const bool strict = !strcmp(value, "on");
      if (!strict && strcmp(value, "off")) return error("fhss.strict on/off", "value");
      if (!save(fs, hop.plan, profiles->configuredHopMode(), hop.scan_seconds, hop.pulse_seconds, strict))
        return error("FHSS save unconfirmed", "save");
      hop.strict = strict;
    }
    snprintf(reply, size, "%s %s", key == Command::Strict ? ">" : "OK", hop.strict ? "on" : "off");
    return true;
  }
  if (key == Command::Network || key == Command::Scan || key == Command::Pulse) {
    const uint32_t value = key == Command::Network ? hop.plan.network :
        key == Command::Scan ? hop.scan_seconds : hop.pulse_seconds;
    snprintf(reply, size, "> %lu", (unsigned long)value);
    return true;
  }
  if (key == Command::Stats) {
    hop.formatStats(reply, size, millis());
    return true;
  }
  if (set_scan || set_pulse) {
    const char* value = command + (set_scan ? 14 : 15);
    const char* name = set_scan ? "scan" : "pulse";
    const unsigned limit = set_scan ? FrequencyHopping::MaxScanSeconds : FrequencyHopping::MaxPulseSeconds;
    uint32_t seconds = set_scan ? FrequencyHopping::DefaultScanSeconds : FrequencyHopping::DefaultPulseSeconds;
    if (strcmp(value, "default") && (!HopPlan::number(value, seconds, false, 0)
        || seconds > limit)) {
      if (MESH_MINI_FHSS_REPEATER) return error("timer", "value");
      snprintf(reply, size, "Err - fhss.%s 0-%u or default", name, limit);
    } else if (!save(fs, hop.plan, profiles->configuredHopMode(), set_scan ? seconds : hop.scan_seconds,
                     set_pulse ? seconds : hop.pulse_seconds, hop.strict)) {
      return error("FHSS save unconfirmed", "save");
    } else {
      (set_scan ? hop.scan_seconds : hop.pulse_seconds) = uint16_t(seconds);
      if (MESH_MINI_FHSS_REPEATER) snprintf(reply, size, "OK");
      else snprintf(reply, size, "OK - FHSS %s %u s", name, unsigned(seconds));
    }
    return true;
  }
  if (key == Command::Status) {
#if MESH_MINI_FHSS_REPEATER
    // Fit the Mini repeater's status in one bounded write. See get fhss
    // for the bandwidth and get fhss.stats for lock and rejection counters.
    snprintf(reply, size, "> %s hz=%lu cycle=%lums channel=%u slot=%u",
        hop.active() ? hop.syncStatus() : "off", (unsigned long)hop.plan.centerHz(hop.plan.sync_channel),
        (unsigned long)hop.cycleMs(), unsigned(hop.plan.sync_channel), unsigned(hop.syncSlot()));
#else
    char width[26] = {};
    if (hop.plan.sync_bw_hz)
      snprintf(width, sizeof width, " bw=%lu.%03lu", (unsigned long)(hop.plan.sync_bw_hz / 1000),
               (unsigned long)(hop.plan.sync_bw_hz % 1000));
    if (hop.plan.sync_sf)
      snprintf(width + strlen(width), sizeof width - strlen(width), " sf=%u", unsigned(hop.plan.sync_sf));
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
#endif
    return true;
  }
  if (key == Command::Request) {
    if (!hop.active()) return error("FHSS off", "mode");
    if (hop.mode == Mode::Follow) return error("passive follower", "mode");
    const char* pending = MESH_MINI_FHSS_REPEATER ? "OK" : "OK - FHSS request pending";
    snprintf(reply, size, "%s", hop.requestTime(millis()) ? pending : "OK - already pending");
    return true;
  }
  if (key == Command::Get) {
    char plan[144];
    hop.plan.format(plan, sizeof plan);
#if MESH_MINI_FHSS_REPEATER
    snprintf(reply, size, "> %s %s %s slot=%u hz=%lu tx_starts=%lu tune_fail=%lu", plan,
        modeName(profiles->configuredHopMode()), profiles->hoppingPaused() ? "paused" : hop.status(),
        unsigned(hop.slot()), (unsigned long)hop.targetHz(), (unsigned long)hop.dataStarts(),
        (unsigned long)hop.tuneFailures());
#else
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
#endif
    return true;
  }
  const char* value = command + 9;
  HopPlan p = hop.plan;
  Mode mode = Mode::Auto;
  if (key == Command::SetNetwork) {
    value = command + 17;
    if (!HopPlan::number(value, p.network, false, 0)) {
      return error("network 0-4294967295", "value");
    }
    mode = profiles->configuredHopMode();
  } else if (!strcmp(value, "off")) mode = Mode::Off;
  else if (!strcmp(value, "leader")) mode = Mode::Leader;
  else if (!strcmp(value, "follow")) mode = Mode::Follow;
  else if (!strcmp(value, "default")) p = HopPlan{};
  else if (strcmp(value, "on") && strcmp(value, "auto") &&
           !HopPlan::parse(!strcmp(value, "usa") ? "51,122525,0,16,0,902.275,927.775,125/62.5,7,5" : value, p)) {
    return error("invalid FHSS plan or mode", "value");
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
    return error("requires normal MeshCore radio", "radio");
  }
  if (mode != Mode::Off && !valid(radio, p)) {
    return error("unsupported radio plan", "radio");
  }
  if (!save(fs, p, mode, hop.scan_seconds, hop.pulse_seconds, hop.strict)) {
    return error("FHSS save unconfirmed", "save");
  }
  apply(*profiles, p, mode, millis());
  if (MESH_MINI_FHSS_REPEATER) snprintf(reply, size, "OK");
  else snprintf(reply, size, "OK - FHSS %s%s", modeName(mode),
      RadioProfiles::SupportsSecondary && hop.active() ? ", radio2 suspended" : "");
  return true;
}
} } // namespace mesh::fhss
