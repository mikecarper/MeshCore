#pragma once
#if defined(WITH_BLE_BRIDGE)

#include "BridgeBase.h"
#include "BleBridgeRadio.h"
#include <helpers/IdentityStore.h>

class BleBridge final : public BridgeBase {
  struct Config {
    uint8_t key[mesh::blebridge::KeySize] = {};
    bool enabled = false;
    bool coded = false;
    bool provisioned() const {
      uint8_t bits = 0;
      for (auto v : key) bits |= v;
      return bits != 0;
    }
  } config;
  FILESYSTEM* fs = nullptr;
  mesh::MainBoard& board;
  mesh::blebridge::Receiver receiver;
  uint8_t session[8] = {};
  uint32_t sequence = 0;
  static constexpr unsigned Depth = 4;
  mesh::blebridge::Payload queue[Depth];
  unsigned first = 0, count = 0, fragment = 0;
  uint32_t retryAt = 0, sendAt = 0;
  uint32_t tx = 0, rx = 0, rejected = 0, drops = 0, auth = 0, probes = 0;
  uint32_t queued = 0, duplicates = 0;
  void onIngressResult(IngressResult result) override;
  void enqueue();
  bool paused = false;
  bool save(const Config& candidate);
  bool eligible() const;
public:
  BleBridge(NodePrefs* prefs, mesh::PacketManager* mgr, mesh::RTCClock* rtc, mesh::MainBoard& b)
      : BridgeBase(prefs, mgr, rtc), board(b) {}
  void load(FILESYSTEM* storage);
  void begin() override;
  void end() override;
  void loop() override;
  void sendPacket(mesh::Packet* packet) override;
  void onPacketReceived(mesh::Packet* packet) override { handleReceivedPacket(packet); }
  bool command(const char* cmd, char* reply, bool usb);
  bool enabled() const { return config.enabled; }
  bool saveEnabled(bool on);
  bool setRadio(bool on);
  bool pauseForOta();
};
#endif
