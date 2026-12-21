#include <helpers/MeshtextConfig.h>

#if MESH_ENABLE_MESHTEXT_REPEATER

#include "MyMesh.h"
#include <helpers/CheckedSettingsFile.h>
#include <helpers/CLICommandUtils.h>
#include <helpers/CompanionMeshtextChannel.h>
#include <helpers/ContactFileTransaction.h>
#include <helpers/FilePresence.h>
#include <helpers/PersistentStoreFormat.h>

namespace {
using mesh::RadioProfileConfig;
using mesh::RadioProfileMode;
using mesh::RadioProfileProtocol;
using mesh::mt::Preset;
using mesh::mt::Region;

constexpr char RelayPath[] = "/mt_relay";
constexpr size_t RelayImageSize = 12;

bool relayProfile(Region region, Preset preset, uint16_t slot, RadioProfileConfig& config) {
  if (!mesh::mt::modemConfig(region, preset, config.params, slot)) return false;
  config.mode = RadioProfileMode::RxTx;
  return true;
}

uint32_t relayChecksum(const uint8_t* image) {
  return ~mesh::storage::updateCRC32(0xffffffff, image, RelayImageSize - 4);
}

template <size_t Size>
bool readRelayArgument(const char*& args, char (&token)[Size]) {
  if (!args) return false;
  const size_t length = strcspn(args, " \t");
  if (!length || length >= Size) return false;
  memcpy(token, args, length);
  token[length] = 0;
  args = mesh::cli::skipRecentRepeaterSpaces(args + length);
  return true;
}
}

void MyMesh::beginMeshtextRelay(FILESYSTEM* fs) {
  if (!fs) return;
#if !defined(NRF52_PLATFORM)
  if (!mesh::ContactFileTransaction::recover(fs, RelayPath, mesh::filePresence<FILESYSTEM>)) return;
#endif
  bool present;
  if (!mesh::filePresence(fs, RelayPath, present)) return;
  mt_relay_store_ready_ = true;
  if (present) {
    uint8_t image[RelayImageSize];
    const auto read = mesh::storage::readFixedSettingsFileResult(fs, RelayPath, image, sizeof(image));
    if (read == mesh::storage::FixedSettingsRead::Unreadable) mt_relay_store_ready_ = false;
    if (read == mesh::storage::FixedSettingsRead::Complete && memcmp(image, "MTR1", 4) == 0
        && mesh::storage::readLE32(image + 8) == relayChecksum(image)
        && image[4] <= uint8_t(Region::ANZ) && image[5] <= uint8_t(Preset::LongSlow)) {
      const auto region = Region(image[4]);
      const auto preset = Preset(image[5]);
      const uint16_t slot = mesh::storage::readLE16(image + 6);
      RadioProfileConfig config;
      if (region != Region::Unset && relayProfile(region, preset, slot, config)) {
        mt_relay_region_ = region;
        mt_relay_preset_ = preset;
        mt_relay_slot_ = slot;
      }
    }
  }
  uint8_t digest[4];
  mesh::Utils::sha256(digest, sizeof(digest), self_id.pub_key, PUB_KEY_SIZE);
  mt_relay_node_ = mesh::storage::readLE32(digest);
  if (mt_relay_node_ < 4 || mt_relay_node_ == UINT32_MAX) mt_relay_node_ = 0x0badf00d;
}

bool MyMesh::saveMeshtextRelay(Region region, Preset preset, uint16_t slot) {
  if (!mt_relay_store_ready_) return false;
  uint8_t image[RelayImageSize] = {'M', 'T', 'R', '1', uint8_t(region), uint8_t(preset)};
  mesh::storage::writeLE16(image + 6, slot);
  mesh::storage::writeLE32(image + 8, relayChecksum(image));
#if defined(NRF52_PLATFORM)
  using Outcome = mesh::AtomicFileWriter::Outcome;
  const auto outcome = mesh::storage::writeCheckedSettingsFile(_fs, RelayPath, image, sizeof(image));
  if (outcome == Outcome::Indeterminate) mt_relay_store_ready_ = false;
  return outcome == Outcome::Committed;
#else
  using Outcome = mesh::ContactFileTransaction::Outcome;
  mesh::ContactFileTransaction writer(_fs, RelayPath, mesh::filePresence<FILESYSTEM>);
  if (!writer || writer.write(image, sizeof(image)) != sizeof(image)) return false;
  writer.commit();
  if (writer.outcome() == Outcome::NotCommitted) return false;
  uint8_t verify[RelayImageSize];
  mt_relay_store_ready_ = mesh::storage::readFixedSettingsFile(_fs, RelayPath, verify, sizeof(verify))
      && memcmp(verify, image, sizeof(verify)) == 0;
  return mt_relay_store_ready_;
#endif
}

bool MyMesh::meshtextRelayActive() const {
  const auto* profiles = _radio->profiles();
  return mt_relay_region_ != Region::Unset && !mt_relay_release_
      && profiles && profiles->canTransmit(1)
      && profiles->secondary.params.protocol == RadioProfileProtocol::Meshtext
      && _cli.radioProfiles().autoSecondaryActive();
}

bool MyMesh::meshtextRelayAllowed() const {
  return mt_relay_store_ready_ && meshtextRelayActive() && !isForwardDisabled()
      && _cli.batteryAllowsForward(true, UINT8_MAX, UINT8_MAX, 1) && !waitingToRepeatAfterColdBoot()
      && !isAnyTempRadioActive() && !hasPendingOtaApply();
}

bool MyMesh::handleMeshtextRelayCommand(const char* command, char* reply) {
  if (!strcmp(command, "get mt.status") || !strcmp(command, "get mt.rebroadcast")) {
    const char* state = !mt_relay_store_ready_ ? "storage unavailable"
        : mt_relay_region_ == Region::Unset ? "off"
        : meshtextRelayAllowed() ? "active"
        : meshtextRelayActive() ? "paused" : "waiting for radio2";
    snprintf(reply, 160, "> rebroadcast=%s; %s; %s %s slot=%u; RX=%lu TX=%lu fail=%lu",
             mt_relay_region_ == Region::Unset ? "off" : "on", state,
             mesh::mt::regionName(mt_relay_region_), mesh::mt::presetName(mt_relay_preset_),
             unsigned(mt_relay_slot_),
             (unsigned long)mt_relay_rx_, (unsigned long)mt_relay_tx_, (unsigned long)mt_relay_failed_);
    return true;
  }
  const char* args;
  const auto match = mesh::cli::parseTerminalArgumentCommand(command, "set mt.rebroadcast", args);
  if (match == mesh::cli::TerminalArgumentCommandMatch::NoMatch) return false;

  Region region = Region::Unset;
  Preset preset = Preset::LongFast;
  uint32_t slot = 0;
  RadioProfileConfig candidate;
  if (!args || strcmp(args, "off")) {
    char action[4], region_name[8], preset_name[24];
    if (!readRelayArgument(args, action) || strcmp(action, "on")
        || !readRelayArgument(args, region_name) || !readRelayArgument(args, preset_name)
        || (*args && (!mesh::cli::parseUnsignedIntegerStrict(args, slot) || slot > 1024))
        || !mesh::mt::parseRegion(region_name, region)
        || !mesh::mt::parsePreset(preset_name, preset) || !relayProfile(region, preset, slot, candidate)) {
      strcpy(reply, "Err - use set mt.rebroadcast on <region> <preset> [slot] or off");
      return true;
    }
    const auto* profiles = _radio->profiles();
    if (!profiles || !_radio->supportsMeshtext() || !_radio->validateProfile(candidate.params)) {
      strcpy(reply, "Err - unsupported Meshtext radio or preset");
      return true;
    }
    if (!_cli.radioProfiles().canAutoSecondary()) {
      strcpy(reply, "Err - radio2 unavailable; check get radio2");
      return true;
    }
    auto preview = *profiles;
    preview.setSecondary(candidate, false);
    if (!preview.automaticPreambleFits()) {
      strcpy(reply, "Err - radio2 scan timing incompatible with primary preamble");
      return true;
    }
  }
  const bool changed = region != mt_relay_region_ || preset != mt_relay_preset_ || slot != mt_relay_slot_;
  if (!mt_relay_store_ready_ || (changed && !saveMeshtextRelay(region, preset, slot))) {
    strcpy(reply, "Err - Meshtext relay settings not saved");
    return true;
  }
  if (changed) {
    mt_relay_release_ = true;
    mt_relay_region_ = region;
    mt_relay_preset_ = preset;
    mt_relay_slot_ = slot;
    mt_relay_retry_at_ = 0;
    mt_relay_seen_.clear();
  }
  strcpy(reply, region == Region::Unset ? "OK - rebroadcast=off" : "OK - rebroadcast=on; check get mt.status");
  return true;
}

bool MyMesh::onForeignRadioFrame(const uint8_t* bytes, size_t length, uint8_t profile,
                                uint32_t generation, float, float) {
  if (profile != 1 || !meshtextRelayAllowed()) return false;
  auto& frame = mt_relay_pending_;
  if (frame.generation == generation && frame.matchesRelayCopy(bytes, length)) {
    if (mt_relay_queued_) discardQueuedForeignRadioFrame(RadioProfileProtocol::Meshtext);
    else frame.clear();
    return true;
  }
  if (frame.length || !mesh::mt::relayableTextHeader(bytes, length)) return false;

  mesh::mt::DecodedText decoded;
  if (!mesh::mt::decodeText(bytes, length, mesh::mt::presetName(mt_relay_preset_),
      mesh::mt::DefaultPsk, sizeof(mesh::mt::DefaultPsk), mt_relay_node_, decoded)) return false;
  const uint64_t airtime = _radio->getProfileAirtime(1, length);
  if (!airtime || !mt_relay_seen_.remember(decoded.from, decoded.id)) return false;
  frame.stageRelay(bytes, length, static_cast<uint8_t>(mt_relay_node_), generation,
                   millis(), airtime, getRNG()->nextInt(0, 201));
  if (!frame.due) frame.due = 1;
  ++mt_relay_rx_;
  return true;
}

bool MyMesh::allowForeignRadioTransmit() const {
  return !mt_relay_queued_ || (meshtextRelayAllowed()
      && int32_t(millis() - mt_relay_pending_.due) <= int32_t(mesh::mt::RelayExpiryMs));
}

void MyMesh::onForeignRadioSendComplete(bool success) {
  if (!mt_relay_queued_ || queuedForeignRadioProtocol() != RadioProfileProtocol::Meshtext) return;
  mt_relay_queued_ = false;
  mt_relay_pending_.clear();
  if (success) ++mt_relay_tx_;
  else ++mt_relay_failed_;
}

void MyMesh::serviceMeshtextRelay() {
  const bool enabled = mt_relay_store_ready_ && mt_relay_region_ != Region::Unset
      && !isForwardDisabled() && _cli.batteryAllowsForward(true, UINT8_MAX, UINT8_MAX, 1);
  auto& radio_profiles = _cli.radioProfiles();
  if ((!enabled || mt_relay_release_) && !mt_relay_queued_) {
    if (mt_relay_release_ || radio_profiles.autoSecondaryActive()) radio_profiles.clearAutoSecondary();
    mt_relay_release_ = false;
  }
  const uint32_t now = millis();
  if (enabled && !mt_relay_release_ && !radio_profiles.autoSecondaryActive()
      && (!mt_relay_retry_at_ || int32_t(now - mt_relay_retry_at_) >= 0)) {
    mt_relay_retry_at_ = now + 1000;
    RadioProfileConfig config;
    if (_radio->supportsMeshtext() && relayProfile(mt_relay_region_, mt_relay_preset_, mt_relay_slot_, config)) {
      radio_profiles.requestAutoSecondary(config, false);
    }
  }
  auto& frame = mt_relay_pending_;
  if (!frame.length || mt_relay_queued_) return;
  if (!meshtextRelayAllowed() || frame.generation != _radio->profiles()->generation[1]
      || int32_t(now - frame.due) > int32_t(mesh::mt::RelayExpiryMs)) {
    frame.clear();
    return;
  }
  if (int32_t(now - frame.due) < 0 || hasForeignRadioFrame()) return;
  mt_relay_queued_ = true;
  if (!queueForeignRadioFrame(frame.bytes, frame.length, 1, frame.generation)) mt_relay_queued_ = false;
}

#endif
