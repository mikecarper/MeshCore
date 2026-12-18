#include "FleetChannel.h"
#include "FilePresence.h"
#include "FileRead.h"
#include "PersistentStoreFormat.h"
#include <Arduino.h>
#include <stdio.h>
#include <stdlib.h>
#if defined(NRF52_PLATFORM) || defined(STM32_PLATFORM)
#include "AtomicFileWriter.h"
#else
#include "ContactFileTransaction.h"
#endif

namespace mesh {
namespace {
constexpr char Path[] = "/fleet_channel";
constexpr size_t ImageSize = 64;
bool zero(const uint8_t* p, size_t length) {
  uint8_t value = 0;
  while (length--) value |= *p++;
  return value == 0;
}
}

bool FleetChannel::load() {
  if (!fs_) return false;
#if defined(ESP32_PLATFORM) || defined(RP2040_PLATFORM)
  if (!ContactFileTransaction::recover(fs_, Path, filePresence<FILESYSTEM>)) return false;
#endif
  bool present = false;
  if (!filePresence(fs_, Path, present)) return false;
  if (!present) return true;
  auto file = openFileRead(fs_, Path);
  const bool legacy = file && file.size() == ImageSize;
  const uint8_t count = legacy ? 1 : SlotCount;
  if (!file || file.size() != count * ImageSize) { file.close(); return false; }
  for (uint8_t i = 0; i < count; ++i) {
    uint8_t image[ImageSize];
    if (file.read(image, ImageSize) != ImageSize
        || memcmp(image, legacy ? "FCS1" : "FCS2", 4) || image[4] > 1
        || image[6] != i || image[7]
        || (legacy ? image[5] != 0 : !*FleetCommand::modeName(Mode(image[5])))
        || storage::readLE32(image + 60) != storage::updateCRC32(0xffffffff, image, 60)
        || (image[4] ? !FleetCommand::privateKeyAllowed(image + 8) : !zero(image + 8, 16))) {
      file.close(); return false;
    }
    Slot& slot = slots_[i];
    slot.mode = legacy ? Mode::Full : Mode(image[5]);
    slot.configured = image[4];
    memcpy(slot.channel.secret, image + 8, 16);
    for (uint8_t j = 0; j < i; ++j) {
      if (slot.configured && !memcmp(slots_[j].channel.secret, slot.channel.secret, 16)) {
        file.close(); return false;
      }
    }
    Utils::sha256(slot.channel.hash, sizeof(slot.channel.hash), slot.channel.secret, 16);
    memcpy(slot.controller.pub_key, image + 24, 32);
    slot.controller_set = !zero(slot.controller.pub_key, 32);
    slot.last = storage::readLE32(image + 56);
  }
  file.close();
  return true;
}

bool FleetChannel::save(uint8_t index, const Slot& candidate) {
  if (!healthy_ || !fs_) return false;
  // Keep the legacy byte layout until a second subscription or a narrower
  // mode is requested. Commit the complete set in one filesystem transaction.
  bool legacy = index == 0 && candidate.mode == Mode::Full;
  for (uint8_t i = 1; legacy && i < SlotCount; ++i) {
    const Slot& s = slots_[i];
    legacy = !s.configured && !s.controller_set && !s.last && s.mode == Mode::Off;
  }
  const uint8_t count = legacy ? 1 : SlotCount;
  uint8_t bytes[SlotCount * ImageSize] = {};
  const size_t length = count * ImageSize;
  for (uint8_t i = 0; i < count; ++i) {
    const Slot& s = index == i ? candidate : slots_[i];
    uint8_t* image = bytes + ImageSize * i;
    memcpy(image, legacy ? "FCS1" : "FCS2", 4);
    image[4] = s.configured;
    image[5] = legacy ? 0 : uint8_t(s.mode);
    image[6] = i;
    memcpy(image + 8, s.channel.secret, 16);
    memcpy(image + 24, s.controller.pub_key, 32);
    storage::writeLE32(image + 56, s.last);
    storage::writeLE32(image + 60, storage::updateCRC32(0xffffffff, image, 60));
  }
#if defined(NRF52_PLATFORM) || defined(STM32_PLATFORM)
  AtomicFileWriter writer(fs_, Path);
  const bool wrote = writer && writer.write(bytes, length) == length;
  const bool saved = writer.commit(wrote);
  if (writer.outcome() == AtomicFileWriter::Outcome::Indeterminate) healthy_ = false;
  return saved;
#else
  ContactFileTransaction writer(fs_, Path, filePresence<FILESYSTEM>);
  if (!writer || writer.write(bytes, length) != length) {
    if (writer.outcome() == ContactFileTransaction::Outcome::Indeterminate)
      healthy_ = false;
    return false;
  }
  writer.commit();
  if (writer.outcome() == ContactFileTransaction::Outcome::NotCommitted) return false;
  // Namespace checks establish the move of the prevalidated stage, but do not
  // establish a fresh public-byte readback. Reconcile uncertain moves too.
  // Confirm exact public bytes before accepting new authority or using old RAM.
  auto file = openFileRead(fs_, Path);
  uint8_t verified[ImageSize];
  healthy_ = file && !file.isDirectory() && file.size() == length;
  for (size_t offset = 0; healthy_ && offset < length; offset += ImageSize)
    healthy_ = file.read(verified, ImageSize) == ImageSize && !memcmp(bytes + offset, verified, ImageSize);
  file.close();
  return healthy_;
#endif
}

// Called after the role's hardware guard and only active during a verified
// command. The signed sequence is reserved before dispatch and never rebased.
bool FleetChannel::handleClock(const char* command, char* reply, size_t capacity) {
  if (!dispatch_sequence_) return false;
  uint32_t epoch;
  if (!strcmp(command, "clock sync")) {
    epoch = dispatch_sequence_ == UINT32_MAX ? 0 : dispatch_sequence_ + 1;
  } else if (!strncmp(command, "time ", 5)) {
    // FleetCommand already requires an exact unsigned decimal uint32_t.
    epoch = uint32_t(strtoul(command + 5, nullptr, 10));
  } else return false;
  if (epoch && hooks_ && hooks_->setFleetClock(epoch))
    snprintf(reply, capacity, "OK - clock set: %lu UTC", (unsigned long)epoch);
  else
    snprintf(reply, capacity, "Err - clock outside sync range");
  return true;
}

bool FleetChannel::handleConfig(const char* command, char* reply, size_t capacity) {
  const bool set = !strncmp(command, "set fleet.", 10);
  if (!set && strncmp(command, "get fleet.", 10)) return false;
  const char* field = command + 10;
  const char* cursor = field + strcspn(field, ". ");
  const size_t n = cursor - field;
  uint8_t index = 0;
  if (*cursor == '.') {
    ++cursor;
    if (*cursor < '1' || *cursor > '0' + SlotCount) return false;
    index = *cursor++ - '1';
  }
  if (set ? (*cursor != ' ' || !cursor[1]) : *cursor != 0) return false;
  Slot& s = slots_[index];
  const bool channel = n == 7 && !memcmp(field, "channel", 7);
  const bool controller = n == 10 && !memcmp(field, "controller", 10);
  const bool mode = n == 4 && !memcmp(field, "mode", 4);
  if (!set) {
    if (channel) {
      char fingerprint[3];
      Utils::toHex(fingerprint, s.channel.hash, 1);
      snprintf(reply, capacity, "> %s,controller=%s,store=%s,hash=%s,last=%lu,mode=%s",
               s.configured ? "on" : "off", s.controller_set ? "set" : "unset",
               healthy_ ? "ok" : "error", fingerprint, (unsigned long)s.last, FleetCommand::modeName(s.mode));
    } else if (controller) {
      char key[65];
      if (s.controller_set) Utils::toHex(key, s.controller.pub_key, 32);
      snprintf(reply, capacity, "> %s", s.controller_set ? key : "unset");
    } else if (mode) {
      snprintf(reply, capacity, "> %s", FleetCommand::modeName(s.mode));
    } else if (n == 5 && !memcmp(field, "stats", 5)) {
      snprintf(reply, capacity, "> accepted=%lu rejected=%lu busy=%lu pending=%u ack=%u parts=%u",
               (unsigned long)s.accepted, (unsigned long)s.rejected, (unsigned long)s.busy,
               unsigned(pending_ && matches(index, incoming_[0])),
               unsigned(barrier_.waiting() && selected_ == index), assemblyPartCount(index));
    } else return false;
    return true;
  }
  if (!channel && !controller && !mode) return false;
  if (pending_ || barrier_.waiting()) {
    snprintf(reply, capacity, "Err - fleet command pending; retry later"); return true;
  }
  const char* value = cursor + 1;
  Slot candidate = s;
  if (mode) {
    uint8_t m = 0;
    while (m < uint8_t(Mode::Count) && strcmp(value, FleetCommand::modeName(Mode(m)))) ++m;
    if (m == uint8_t(Mode::Count)) {
      snprintf(reply, capacity, "Err - use off|full|filters|tempradio|status|clock"); return true;
    }
    candidate.mode = Mode(m);
  } else if (channel) {
    candidate.configured = strcmp(value, "off") != 0;
    uint8_t* key = candidate.channel.secret;
    memset(key, 0, sizeof(candidate.channel.secret));
    if (candidate.configured && (strlen(value) != 32 || !Utils::fromHex(key, 16, value)
                                || !FleetCommand::privateKeyAllowed(key))) {
      snprintf(reply, capacity, "Err - use a private random 128-bit key or off"); return true;
    }
    for (uint8_t i = 0; candidate.configured && i < SlotCount; ++i) {
      if (i != index && !memcmp(key, slots_[i].channel.secret, 16)) {
        snprintf(reply, capacity, "Err - fleet channel already enrolled"); return true;
      }
    }
    Utils::sha256(candidate.channel.hash, sizeof(candidate.channel.hash), key, 16);
  } else {
    candidate.controller_set = strcmp(value, "off") != 0;
    uint8_t* key = candidate.controller.pub_key;
    memset(key, 0, 32);
    if (candidate.controller_set && (strlen(value) != 64 || !Utils::fromHex(key, 32, value) || zero(key, 32))) {
      snprintf(reply, capacity, "Err - use publisher public key (64 hex) or off"); return true;
    }
  }
  if (!save(index, candidate)) {
    snprintf(reply, capacity, "Err - fleet settings %s", healthy_
        ? "not saved; retry later" : "unconfirmed; restart required"); return true;
  }
  s = candidate;
  clearAssembly(index);
  if (channel) snprintf(reply, capacity, "OK - fleet channel %s; publisher signature required",
                        s.configured ? "on" : "off");
  else if (controller) snprintf(reply, capacity, "OK - fleet publisher %s", s.controller_set ? "set" : "off");
  else snprintf(reply, capacity, "OK - fleet mode %s", value);
  return true;
}

bool FleetChannel::matches(uint8_t index, uint8_t hash) const {
  const Slot& s = slots_[index];
  return s.configured && s.controller_set && s.mode != Mode::Off && hash == s.channel.hash[0];
}

void FleetChannel::receive(Packet* packet, Mesh& mesh, const TransportKey* scope) {
  if (!healthy_ || !packet
      || packet->getPayloadType() != PAYLOAD_TYPE_GRP_DATA
      || packet->payload_len < 1 + CIPHER_MAC_SIZE + CIPHER_BLOCK_SIZE
      || packet->payload_len > sizeof(incoming_)) return;
  uint8_t index = 0;
  while (index < SlotCount && !matches(index, packet->payload[0])) ++index;
  if (index == SlotCount) return;
  if (pending_ || barrier_.waiting()) { ++slots_[index].busy; return; }
  selected_ = index;
  // Do no decryption, signature verification, or writes on the receive stack.
  memcpy(incoming_, packet->payload, packet->payload_len);
  incoming_len_ = packet->payload_len;
  rx_profile_ = packet->radio_profile;
  rx_generation_ = packet->radio_generation;
  path_hash_size_ = packet->getPathHashSize();
  reply_scoped_ = packet->hasTransportCodes();
  reply_scope_known_ = scope != nullptr && !scope->isNull();
  if (reply_scope_known_) reply_scope_ = *scope;
  pending_ = true;
  (void)mesh;
}

void FleetChannel::clearAssembly(Assembly& assembly) {
  memset(assembly.data, 0, sizeof(assembly.data));
  assembly.sequence = assembly.deadline = 0;
  assembly.length = 0;
  assembly.parts = 0;
}

void FleetChannel::clearAssembly(uint8_t owner) {
  for (auto& assembly : assemblies_) if (assembly.owner == owner) clearAssembly(assembly);
}

unsigned FleetChannel::assemblyPartCount(uint8_t owner) const {
  unsigned count = 0;
  for (const auto& assembly : assemblies_) if (assembly.owner == owner)
    count += unsigned(bool(assembly.parts & 1)) + unsigned(bool(assembly.parts & 2));
  return count;
}

void FleetChannel::serviceAssemblyDeadline() {
  for (auto& assembly : assemblies_) {
    if (assembly.parts && int32_t(uint32_t(millis()) - assembly.deadline) >= 0)
      clearAssembly(assembly);
  }
}

FleetChannel::DecodeResult FleetChannel::decode(Mesh& mesh, FleetCommand::Decoded& command) {
  const uint32_t now_ms = millis();
  if (uint32_t(now_ms - verify_window_) >= 1000) {
    verify_window_ = now_ms; verify_attempts_ = 0;
  }
  uint8_t data[MAX_PACKET_PAYLOAD];
  int length = 0;
  for (uint8_t i = selected_; i < SlotCount; ++i) {
    if (!matches(i, incoming_[0])) continue;
    length = Utils::MACThenDecrypt(slots_[i].channel.secret, data, incoming_ + 1, incoming_len_ - 1);
    if (length > 0) { selected_ = i; break; }
  }
  const Slot& subscription = slots_[selected_];
  if (length < 3 || data[0] != uint8_t(FleetCommand::DataType)
      || data[1] != uint8_t(FleetCommand::DataType >> 8)) return DecodeResult::Rejected;
  const size_t payload_length = data[2];
  const size_t unpadded = 3 + payload_length;
  if (payload_length > FleetCommand::MaxPayloadLength || unpadded > (size_t)length
      || (unpadded + 15) / 16 * 16 != (size_t)length
      || !zero(data + unpadded, length - unpadded)) return DecodeResult::Rejected;
  const uint8_t* envelope = data + 3;
  size_t envelope_length = payload_length;
  Assembly* assembled = nullptr;
  if (payload_length >= 4 && !memcmp(envelope, "FMP1", 4)) {
    FleetCommand::Fragment fragment;
    if (!FleetCommand::parseFragment(envelope, payload_length, fragment)
        || fragment.sequence <= subscription.last) return DecodeResult::Rejected;
    const uint32_t now = mesh.getRTCClock()->getCurrentTime();
    if (fragment.sequence < FleetCommand::MinEpoch
        || (fragment.sequence > now && fragment.sequence - now > FleetCommand::MaxClockLead)
        || (now > fragment.sequence && now - fragment.sequence > FleetCommand::MaxLifetime))
      return DecodeResult::Rejected;
    Assembly* slot = nullptr;
    for (auto& candidate : assemblies_) {
      if (candidate.parts && candidate.owner == selected_ && candidate.sequence == fragment.sequence) {
        // Conflicting metadata cannot replace a live transfer with this
        // sequence. Its identity remains untrusted until the full signature.
        if (candidate.length != fragment.total_length) return DecodeResult::Rejected;
        slot = &candidate;
        break;
      }
    }
    if (!slot) {
      for (auto& candidate : assemblies_) {
        if (!candidate.parts) { slot = &candidate; break; }
      }
      if (!slot) {
        // Evict the oldest collection by monotonic age, never by an unsigned
        // advertised sequence. A forged now+60 fragment cannot reserve the
        // receiver against a legitimate current command for five minutes.
        slot = &assemblies_[0];
        for (auto& candidate : assemblies_) {
          if (int32_t(candidate.deadline - slot->deadline) < 0) slot = &candidate;
        }
        clearAssembly(*slot);
      }
      slot->owner = selected_;
      slot->sequence = fragment.sequence;
      slot->length = fragment.total_length;
      // Fixed five-minute lifetime: duplicates never extend ownership.
      slot->deadline = now_ms + AssemblyLifetimeMillis;
    }
    const size_t offset = fragment.index * FleetCommand::FragmentDataLength;
    const uint8_t mask = uint8_t(1U << fragment.index);
    if (slot->parts & mask) {
      return !memcmp(slot->data + offset, fragment.data, fragment.length)
          ? DecodeResult::Partial : DecodeResult::Rejected;
    }
    memcpy(slot->data + offset, fragment.data, fragment.length);
    slot->parts |= mask;
    if (slot->parts != 3) return DecodeResult::Partial;
    envelope = slot->data;
    envelope_length = slot->length;
    assembled = slot;
  }
  // The visible channel hash is only a routing hint. Charge the expensive
  // verification budget only at Ed25519 verification, after private-key MAC,
  // framing, replay, target, time and command checks. Keyless junk, recorded
  // old requests and incomplete transfers cannot consume those slots.
  const bool valid = envelope_length >= FleetCommand::MinHeaderSize + FleetCommand::SignatureSize
      && storage::readLE32(envelope + 4) > subscription.last
      && (!assembled || storage::readLE32(envelope + 4) == assembled->sequence)
      && FleetCommand::decode(subscription.controller, subscription.channel.secret, envelope, envelope_length,
                             mesh.getRTCClock()->getCurrentTime(), mesh.self_id.pub_key, command,
                             matchesFleetRegion, regions_, matchesFleetLocation, hooks_,
                             [](void* context) {
                               auto* receiver = static_cast<FleetChannel*>(context);
                               if (receiver->verify_attempts_ >= 4) return false;
                               ++receiver->verify_attempts_;
                               return true;
                             }, this);
  if (valid) clearAssembly(selected_);
  else if (assembled) clearAssembly(*assembled);
  if (!valid) return DecodeResult::Rejected;
  broadcast_ = command.broadcast;
  return DecodeResult::Accepted;
}

bool FleetChannel::acknowledge(Mesh& mesh, const char* name, uint32_t sequence,
                               const char* reply, bool radio_mutation) {
  // Mesh::createGroupDatagram reserves one channel byte and a full block's
  // padding allowance, so at most 168 plaintext bytes fit a 184-byte payload.
  uint8_t data[MAX_PACKET_PAYLOAD - CIPHER_BLOCK_SIZE] = {};
  const uint32_t time = mesh.getRTCClock()->getCurrentTime();
  memcpy(data, &time, sizeof(time));
  data[4] = 0;  // TXT_TYPE_PLAIN
  char identity[13];
  Utils::toHex(identity, mesh.self_id.pub_key, 6);
  // Keep names bounded and remove ':' so ordinary app channel parsers agree.
  char sender[17];
  snprintf(sender, sizeof(sender), "%.16s", name ? name : "node");
  for (char* p = sender; *p; ++p) if (*p == ':') *p = ';';
  const int count = snprintf((char*)data + 5, sizeof(data) - 5,
                            "%s: fleet %lu %s: %s", sender,
                            (unsigned long)sequence, identity, reply);
  if (count < 0) return false;
  const size_t length = count >= int(sizeof(data) - 5) ? sizeof(data) - 6 : size_t(count);
  Packet* packet = mesh.createGroupDatagram(PAYLOAD_TYPE_GRP_TXT, slots_[selected_].channel, data, 5 + length);
  if (!packet) return false;
  packet->flood_retry_policy = FLOOD_RETRY_POLICY_DENY;
  // Acknowledgements have one tracked physical attempt per profile. A later
  // untracked retry must never trigger a completed radio transition twice.
  packet->radio_bound = false;
  if (radio_mutation) barrier_.prepare(packet);
  // Keep short temporary leases useful: their clock started at admission and
  // may not be extended by waiting for a fleet acknowledgement.
  const uint32_t maximum_delay = broadcast_ ? 10000 : 1500;
  const uint32_t delay = mesh.getRNG()->nextInt(500, maximum_delay);
  bool queued = false;
  if (reply_scoped_) {
    if (!reply_scope_known_) {
      mesh.releasePacket(packet);
      if (radio_mutation) barrier_.clear();
      return false;
    }
    uint16_t codes[2] = {reply_scope_.calcTransportCode(packet), 0};
    queued = mesh.sendFlood(packet, codes, delay, path_hash_size_);
  } else queued = mesh.sendFlood(packet, delay, path_hash_size_);
  if (!queued) { if (radio_mutation) barrier_.clear(); return false; }
  if (radio_mutation) {
    barrier_.arm(packet);
    ack_deadline_ = millis() + 300000UL;
  }
  return true;
}

void FleetChannel::finish(RadioProfileCLI& profiles, bool delivered) {
  barrier_.clear(); ack_deadline_ = 0;
  if (ack_profile_mutation_
      && profiles.replyMutationGeneration() == ack_profile_generation_)
    profiles.finishReplyMutation(delivered);
  ack_profile_mutation_ = false;
  if (hooks_) hooks_->finishFleetReplyMutation(delivered);
}
void FleetChannel::complete(Packet* packet, RadioProfileCLI& profiles) {
  if (barrier_.complete(packet) && !barrier_.waiting()) finish(profiles, true);
}
void FleetChannel::fail(Packet* packet, RadioProfileCLI& profiles) {
  if (barrier_.fail(packet)) finish(profiles, false);
  else if (!barrier_.waiting() && barrier_.succeeded()) finish(profiles, true);
}
void FleetChannel::serviceDeadline(Mesh& mesh, RadioProfileCLI& profiles) {
  if (!barrier_.waiting() || int32_t(uint32_t(millis()) - ack_deadline_) < 0) return;
  if (barrier_.contains(mesh.getOutboundInFlight())) mesh.cancelOutboundRadioRetry(mesh.getOutboundInFlight());
  for (int i = mesh._mgr->getOutboundTotal() - 1; i >= 0; --i) {
    if (!barrier_.contains(mesh._mgr->getOutboundByIdx(i))) continue;
    Packet* packet = mesh._mgr->removeOutboundByIdx(i);
    static_cast<Dispatcher&>(mesh).onSendFail(packet);
    mesh.releasePacket(packet);
  }
}
}  // namespace mesh
