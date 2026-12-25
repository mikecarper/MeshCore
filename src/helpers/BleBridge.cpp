#if defined(WITH_BLE_BRIDGE)
#include "bridges/BleBridge.h"
#include "CheckedSettingsFile.h"
#include "FilePresence.h"
#include "PersistentStoreFormat.h"
#include "WirelessControl.h"
#if defined(ESP32_PLATFORM)
#include "ContactFileTransaction.h"
#include <esp_system.h>
#else
#include <nrf_soc.h>
#if defined(MESH_GP37_BLE_RECOVERY)
#include "nrf52/SoftDeviceState.h"
#endif
#endif

using namespace mesh::blebridge;
static_assert(MAX_TRANS_UNIT == PacketMax, "Review BLE packet size");
namespace {
constexpr char Path[] = "/ble_bridge";
constexpr size_t RecordSize = 6 + KeySize + 4;
}

void BleBridge::load(FILESYSTEM* storage) {
  fs = storage;
  if (!fs) return;
#if defined(ESP32_PLATFORM)
  if (!mesh::ContactFileTransaction::recover(fs, Path, mesh::filePresence<FILESYSTEM>)) {
    fs = nullptr;
    return;
  }
#endif
  bool exists = false;
  if (!mesh::filePresence(fs, Path, exists)) { fs = nullptr; return; }
  if (!exists) return;
  uint8_t data[RecordSize];
  using namespace mesh::storage;
  auto rc = readFixedSettingsFileResult(fs, Path, data, sizeof(data));
  if (rc == FixedSettingsRead::Unreadable) fs = nullptr;
  if (rc != FixedSettingsRead::Complete || memcmp(data, "BLB1", 4) ||
      data[4] > 1 || data[5] > 1 ||
      readLE32(data+RecordSize-4) != updateCRC32(0xffffffff, data, RecordSize-4)) return;
  memcpy(config.key, data+6, KeySize);
  config.coded = data[5];
  config.enabled = data[4] && config.provisioned();
}

bool BleBridge::save(const Config& candidate) {
  if (!fs || (candidate.enabled && !candidate.provisioned())) return false;
  uint8_t data[RecordSize] = {'B','L','B','1',uint8_t(candidate.enabled),uint8_t(candidate.coded)};
  memcpy(data+6, candidate.key, KeySize);
  using namespace mesh::storage;
  writeLE32(data+RecordSize-4, updateCRC32(0xffffffff, data, RecordSize-4));
#if defined(NRF52_PLATFORM)
  mesh::AtomicFileWriter writer(fs, Path);
#else
  mesh::ContactFileTransaction writer(fs, Path, mesh::filePresence<FILESYSTEM>);
#endif
  if (writer && writer.write(data, sizeof(data)) == sizeof(data)) writer.commit();
  auto outcome = writer.outcome();
  using Outcome = decltype(outcome);
  if (outcome == Outcome::Pending || outcome == Outcome::NotCommitted) return false;
  uint8_t check[RecordSize];
  if (outcome != Outcome::Committed || !readFixedSettingsFile(fs, Path, check, sizeof(check))
      || memcmp(check, data, sizeof(data))) {
    fs = nullptr;
    config.enabled = false;
    end();
    return false;
  }
  config = candidate;
  return true;
}

bool BleBridge::saveEnabled(bool on) {
  // The group "on all" command may include an unconfigured bridge.
  if (config.enabled == on || (on && !config.provisioned())) return true;
  Config next = config;
  next.enabled = on;
  return save(next);
}

bool BleBridge::eligible() const {
#if defined(MESH_GP37_BLE_RECOVERY)
  if (!mesh_nrf52_has_s140()) return false;
#endif
  const auto& control = mesh::wireless::control();
  return config.enabled && !paused && !board.isOTAUpdateRunning() && !radio::otaActive()
      && !control.backgroundBlocked(mesh::wireless::Bluetooth)
      && !control.pendingDisable(mesh::wireless::Bluetooth);
}

void BleBridge::begin() {
  if (_initialized || !eligible()) return;
  retryAt = millis() + 5000;
  if (!radio::start(config.coded)) { radio::stop(); return; }
  if (!sequence) {
#if defined(ESP32_PLATFORM)
    esp_fill_random(session, sizeof(session));
#else
    // S140 may still be filling its pool immediately after enable.
    if (sd_rand_application_vector_get(session, sizeof(session)) != NRF_SUCCESS) {
      radio::stop();
      retryAt = millis() + 200;
      return;
    }
#endif
    sequence = 1;
  }
  _initialized = true;
}

bool BleBridge::pauseForOta() {
  // Never reuse an on-air packet ID for a different second fragment.
  if (fragment) ++sequence;
  first = count = fragment = 0;
  receiver.discardPartial();
  retryAt = 0;
  _initialized = false;
  return radio::stop();
}

void BleBridge::end() { pauseForOta(); }

bool BleBridge::setRadio(bool on) {
  paused = !on;
  if (!on) return pauseForOta();
  if (!config.enabled) return true;
  begin();
  return _initialized || !eligible() || retryAt != 0;
}

void BleBridge::sendPacket(mesh::Packet* packet) {
  if (!_initialized || !eligible() || !allowsPacket(packet)) return;
  const bool ota = packet->getPayloadType() == PAYLOAD_TYPE_OTA;
  if (!ota && _seen_packets.wasSeen(packet)) return;
  const int len = packet->getRawLength();
  if (count == Depth || len < 1 || len > MAX_TRANS_UNIT) { ++drops; return; }
  auto& item = queue[(first + count) % Depth];
  if (packet->writeTo(item.data) != len) { ++drops; return; }
  item.size = len;
  enqueue();
  if (!ota) _seen_packets.markSeen(packet);
}

void BleBridge::enqueue() {
  // Receivers hearing the same LoRa packet finish together. Stagger their
  // first broadcasts using their independent random session identifiers.
  if (!count) sendAt = millis() + (session[sequence % sizeof(session)] & 63);
  ++count;
}

void BleBridge::loop() {
  if (!eligible()) {
    if (_initialized) end();
    return;
  }
  if (!_initialized) {
    if (!retryAt || int32_t(millis() - retryAt) >= 0) begin();
    return;
  }
  if (!radio::running()) {
    end();
    retryAt = millis() + 5000;
    ++drops;
    return;
  }
  Frame frame{};
  for (unsigned i = 0; i < 3 && radio::receive(frame); ++i) {
    Payload p{};
    const auto result = receiver.receive(config.key, session, frame, millis(), p);
    if (result == Result::AuthFailed) ++auth;
    if (result == Result::Invalid) ++rejected;
    if (result != Result::Complete) continue;
    // Valid MeshCore packets always have at least a header and path length.
    // A one-byte zero is an authenticated BLE-only connectivity probe.
    if (p.size == 1 && p.data[0] == 0) { ++probes; continue; }
    auto* packet = _mgr->allocNew();
    if (!packet) { ++drops; continue; }
    if (!packet->readFrom(p.data, p.size)) {
      _mgr->free(packet);
      ++rejected;
      continue;
    }
    ++rx;
    onPacketReceived(packet);
  }
  if (radio::busy() || !count || int32_t(millis() - sendAt) < 0) return;
  const auto& next = queue[first];
  if (!encode(config.key, session, sequence, next, fragment, frame) || !radio::send(frame)) {
    ++drops;
    end();
    retryAt = millis() + 5000;
    return;
  }
  if (!fragment && next.size > Chunk) { fragment = 1; return; }
  if (next.size > 1) ++tx;
  first = (first + 1) % Depth;
  --count;
  fragment = 0;
  if (!++sequence) end(); // draw a new session before reusing counters
}

void BleBridge::onIngressResult(IngressResult result) {
  if (result == IngressResult::Queued) ++queued;
  if (result == IngressResult::Duplicate) ++duplicates;
}

bool BleBridge::command(const char* cmd, char* reply, bool usb) {
  constexpr unsigned cap = 157;
#ifndef WITH_BRIDGE
  // Match the generic CLI on images whose only bridge is BLE.
  if (!strcmp(cmd, "get bridge.running")) cmd = "get blebridge.running";
  if (!strcmp(cmd, "get bridge.enabled")) cmd = "get blebridge.enabled";
  if (!strcmp(cmd, "set bridge.enabled on")) cmd = "set blebridge.enabled on";
  if (!strcmp(cmd, "set bridge.enabled off")) cmd = "set blebridge.enabled off";
#endif
  const char* phy = config.coded ? "longrange" : "1m";
  if (!strcmp(cmd, "get blebridge.status")) {
    const char* state = !config.enabled ? "off" : !eligible() ? "paused" :
        _initialized && radio::running() ? "running" : "retrying";
    snprintf(reply, cap, "> %s phy=%s key=%s source=%s queue=%u peers5m=%u", state, phy,
        config.provisioned() ? "set" : "unset", _prefs->bridge_pkt_src ? "rx" : "tx", count, receiver.recentPeers(millis()));
  } else if (!strcmp(cmd, "get blebridge.stats")) {
    snprintf(reply, cap, "> tx=%lu rx=%lu authfail=%lu invalid=%lu drops=%lu tests=%lu queued=%lu dup=%lu",
        (unsigned long)tx, (unsigned long)rx, (unsigned long)auth,
        (unsigned long)rejected, (unsigned long)(drops + radio::dropped()), (unsigned long)probes,
        (unsigned long)queued, (unsigned long)duplicates);
  } else if (!strcmp(cmd, "blebridge.test")) {
    if (!eligible() || !_initialized || !radio::running()) strcpy(reply, "ERR bridge not running");
    else if (count == Depth) strcpy(reply, "ERR queue full");
    else {
      auto& probe = queue[(first + count) % Depth];
      probe.size = 1;
      probe.data[0] = 0;
      enqueue();
      strcpy(reply, "OK - BLE test queued");
    }
  } else if (!strcmp(cmd, "get blebridge.phy")) {
    snprintf(reply, cap, "> %s", phy);
  } else if (!strcmp(cmd, "get blebridge.enabled")) {
    strcpy(reply, enabled() ? "> on" : "> off");
  } else if (!strcmp(cmd, "get blebridge.running")) {
    strcpy(reply, _initialized && radio::running() ? "> on" : "> off");
  } else if (!strcmp(cmd, "get blebridge.secret")) {
    strcpy(reply, config.provisioned() ? "> set" : "> unset");
  } else if (!strncmp(cmd, "set blebridge.", 14)) {
    Config next = config;
    const char* arg = cmd+14;
    if (!strncmp(arg, "secret ", 7)) {
      if (!usb) { strcpy(reply, "ERR requires physical USB"); return true; }
      arg += 7;
      const size_t len = strlen(arg);
      if (len < 16 || len > 64) { strcpy(reply, "ERR use 16-64 random characters"); return true; }
      SHA256 sha;
      sha.update(arg, len);
      sha.finalize(next.key, KeySize);
    } else if (!strcmp(arg, "phy longrange") || !strcmp(arg, "phy 1m")) {
      next.coded = !strcmp(arg, "phy longrange");
    } else if (!strcmp(arg, "enabled on") || !strcmp(arg, "enabled off")) {
      next.enabled = !strcmp(arg, "enabled on");
      if (next.enabled && !next.provisioned()) {
        strcpy(reply, "ERR set blebridge.secret over USB first");
        return true;
      }
      if (next.enabled && !mesh::wireless::control().allowService(mesh::wireless::Bluetooth)) {
        strcpy(reply, "ERR check get 2.4ghz and enable it first");
        return true;
      }
    } else {
      strcpy(reply, "ERR use blebridge.enabled on|off, blebridge.phy 1m|longrange or blebridge.secret <key>");
      return true;
    }
    const bool newKey = memcmp(config.key, next.key, KeySize) != 0;
    if (!save(next)) { strcpy(reply, "ERR bridge settings save failed"); return true; }
    if (newKey) receiver.reset();
    if (!pauseForOta()) { strcpy(reply, "ERR saved, radio stop failed"); return true; }
    if (!strcmp(arg, "enabled on")) paused = false;
    begin();
    strcpy(reply, !enabled() || _initialized ? "OK" :
        eligible() ? "OK - saved, retrying radio" : "OK - saved, paused");
  } else return false;
  return true;
}
#endif
