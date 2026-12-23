// Production packet format, settings, bridge admission and packet manager.
// Only the GAP radio, board and backing store are simulated.
#include "BleBridge.cpp"
#include <helpers/CLICommandUtils.h>
#include "bridges/BridgeBase.cpp"
#include "RadioDirectionSettings.cpp"
#include <helpers/StaticPoolPacketManager.h>
#include <cassert>
#include <deque>
#include <string>

using namespace mesh::blebridge;
static uint32_t now;
uint32_t millis() { return now; }
static uint8_t nextSession;
static void randomBytes(uint8_t* dst, size_t n) { memset(dst, ++nextSession, n); }
#ifdef NRF52_PLATFORM
int sd_rand_application_vector_get(uint8_t* dst, uint8_t n) { randomBytes(dst, n); return 0; }
#else
void esp_fill_random(void* dst, size_t n) { randomBytes(static_cast<uint8_t*>(dst), n); }
#endif

namespace mesh { namespace blebridge { namespace radio {
std::deque<Frame> input, output;
bool active, ota, coded;
bool start(bool phy) { coded = phy; return active = !ota; }
bool stop() { active = false; input.clear(); return true; }
bool otaActive() { return ota; }
bool running() { return active; }
bool busy() { return false; }
uint32_t dropped() { return 0; }
bool send(const Frame& f) { output.push_back(f); return active; }
bool receive(Frame& f) {
  if (input.empty()) return false;
  f = input.front();
  input.pop_front();
  return true;
}
}}}
namespace mesh { namespace bridge {
IngressRoute ingressRoute(const IngressSource*) { return {IngressProfile::Radio, false}; }
}}
struct Board : mesh::MainBoard {
  uint16_t getBattMilliVolts() override { return 3700; }
  const char* getManufacturerName() const override { return "Test"; }
  void reboot() override { assert(false); }
  uint8_t getStartupReason() const override { return 0; }
  bool updating = false;
  bool isOTAUpdateRunning() const override { return updating; }
};

struct Wireless : mesh::wireless::Backend {
  BleBridge& bridge;
  explicit Wireless(BleBridge& b) : bridge(b) {}
  uint8_t available() const override { return mesh::wireless::Bluetooth; }
  uint8_t enabled() const override { return bridge.isRunning() ? available() : 0; }
  uint8_t clients() const override { return mesh::wireless::Independent; }
  bool hasBluetoothPreference() const override { return true; }
  bool bluetoothPreference() const override { return bridge.enabled(); }
  bool saveBluetoothPreference(bool on) override { return bridge.saveEnabled(on); }
  bool hasGroupPreference() const override { return true; }
  bool saveGroupPreference(bool, uint8_t) override { return true; }
  mesh::wireless::Result set(uint8_t service, bool on) override {
    assert(service == mesh::wireless::Bluetooth);
    return bridge.setRadio(on) ? mesh::wireless::Result::Done : mesh::wireless::Result::Failed;
  }
};

static void protocol() {
  Receiver receiver;
  uint8_t key[32] = {1}, bad[32] = {2}, session[8] = {3}, own[8] = {4};
  Payload p{}, out{};
  Frame a{}, b{};
  assert(!encode(key, session, 1, p, 0, a));
  for (unsigned size = 1; size <= 255; ++size) {
    p.size = size;
    for (unsigned i = 0; i < size; ++i) p.data[i] = size + i;
    assert(!encode(key, session, 0, p, 0, a));
    assert(!encode(key, session, size, p, 2, a));
    assert(encode(key, session, size, p, 0, a));
    assert(encode(key, session, size, p, 1, b) == (size > Chunk));
    assert(receiver.receive(key, session, a, size, out) == Result::Repeat);
    assert(receiver.receive(bad, own, a, size, out) == Result::AuthFailed);
    auto damaged = a;
    damaged.data[Header] ^= 1;
    assert(receiver.receive(key, own, damaged, size, out) == Result::AuthFailed);
    damaged = a;
    damaged.data[31] = 3;
    assert(receiver.receive(key, own, damaged, size, out) == Result::Invalid);
    damaged = a;
    damaged.size--;
    assert(receiver.receive(key, own, damaged, size, out) == Result::Invalid);
    if (size > Chunk) {
      assert(receiver.receive(key, own, b, size, out) == Result::Partial);
      assert(receiver.receive(key, own, b, size, out) == Result::Repeat);
    }
    assert(receiver.receive(key, own, a, size, out) == Result::Complete);
    assert(out.size == size && !memcmp(out.data, p.data, size));
    assert(receiver.receive(key, own, a, size, out) == Result::Repeat);
  }
  for (unsigned i = 0; i < a.size; ++i) printf("%02x", a.data[i]);
  puts("");
  // Three independently interleaved senders, all using the same counter.
  Receiver hub;
  Frame first[4]{}, last[4]{};
  for (unsigned i = 0; i < 4; ++i) {
    session[0] = i+10;
    p.data[0] = p.data[254] = i;
    assert(encode(key, session, 9, p, 0, first[i]));
    assert(encode(key, session, 9, p, 1, last[i]));
    assert(hub.receive(key, own, first[i], 20, out) == (i < 3 ? Result::Partial : Result::Invalid));
  }
  for (int i = 2; i >= 0; --i) {
    assert(hub.receive(key, own, last[i], 22, out) == Result::Complete);
    assert(out.data[0] == i && out.data[254] == i);
  }
  assert(hub.recentPeers(23) == 3 && hub.recentPeers(300023) == 0);
  assert(hub.receive(key, own, first[3], UINT32_MAX - 9, out) == Result::Partial);
  assert(hub.receive(key, own, last[3], 2100, out) == Result::Partial);
  hub.discardPartial();
  assert(hub.receive(key, own, first[3], 2200, out) == Result::Partial);
  assert(hub.receive(key, own, last[3], 2210, out) == Result::Complete);
}

static std::string cmd(BleBridge& bridge, const char* command, bool local = true) {
  char reply[160]{};
  assert(bridge.command(command, reply, local));
  return reply;
}

int main() {
  protocol();
  Board board;
  MemoryFS fs;
  fs.rename_replaces = true;
  NodePrefs prefs{10, 1};
  StaticPoolPacketManager pool(12);
  BleBridge bridge(&prefs, &pool, nullptr, board);
  bridge.load(&fs);
  assert(!bridge.enabled());
  const char* keyCommand = "set blebridge.secret 0123456789abcdef";
  assert(mesh::cli::shouldMaskTerminalInput(keyCommand));
  assert(strcmp(mesh::cli::terminalPasswordInput(keyCommand), "0123456789abcdef") == 0);
  assert(!mesh::cli::shouldMaskTerminalInput("get blebridge.secret"));
  assert(cmd(bridge, "set blebridge.enabled on").find("ERR") == 0);
  assert(cmd(bridge, keyCommand, false).find("ERR") == 0);
  assert(cmd(bridge, "set blebridge.secret short").find("ERR") == 0);
  assert(cmd(bridge, keyCommand) == "OK");
  assert(cmd(bridge, "get blebridge.secret") == "> set");
  assert(cmd(bridge, "set blebridge.enabled on") == "OK");
  assert(cmd(bridge, "set blebridge.phy longrange") == "OK" && radio::coded);
  assert(fs.files.at("/ble_bridge").size() == 42);
  const auto saved = fs.files.at("/ble_bridge");
  fs.fail_write = true;
  assert(cmd(bridge, "set blebridge.enabled off").find("ERR") == 0);
  fs.fail_write = false;
  assert(fs.files.at("/ble_bridge") == saved);
  assert(bridge.isRunning() && bridge.enabled());
  bridge.end();
  BleBridge hub(&prefs, &pool, nullptr, board);
  hub.load(&fs);
  hub.loop();
  assert(hub.isRunning() && radio::coded);
  Wireless backend(hub);
  auto& control = mesh::wireless::control();
  control.begin(backend);
  char status[160]{};
  assert(control.handle("set 2.4ghz off", status, sizeof(status), now, mesh::wireless::Independent));
  control.service(now += 300);
  hub.loop();
  assert(!hub.isRunning() && hub.enabled());
  assert(cmd(hub, "set blebridge.enabled on").find("ERR") == 0);
  assert(control.handle("set 2.4ghz on", status, sizeof(status), now, mesh::wireless::Independent));
  control.service(now += 300);
  hub.loop();
  assert(hub.isRunning());
  assert(cmd(hub, "get bridge.running") == "> on");
  assert(cmd(hub, "blebridge.test").find("OK") == 0);
  now += 100;
  hub.loop();
  assert(radio::output.size() == 1);
  Frame probe = radio::output.front();
  radio::output.clear();
  // Two listeners hear the exact same 214-byte MeshCore packet.
  mesh::Packet packet;
  packet.header = (PAYLOAD_TYPE_TXT_MSG << 2) | ROUTE_TYPE_FLOOD;
  packet.path_len = 32;
  packet.payload_len = 180;
  memset(packet.payload, 27, packet.payload_len);
  memset(packet.path, 2, packet.path_len);
  Payload payload{};
  payload.size = packet.writeTo(payload.data);
  uint8_t key[32];
  memcpy(key, saved.data()+6, sizeof(key));
  Frame a{}, b{}, c{}, d{};
  uint8_t left[8] = {41}, right[8] = {42};
  assert(encode(key, left, 1, payload, 0, a) && encode(key, left, 1, payload, 1, b));
  assert(encode(key, right, 1, payload, 0, c) && encode(key, right, 1, payload, 1, d));
  radio::input = {a, c, a, d, b, d};
  hub.loop();
  hub.loop();
  assert(cmd(hub, "get blebridge.status").find("peers5m=2") != std::string::npos);
  assert(pool.getFreeCount() == 11);
  assert(cmd(hub, "get blebridge.stats").find("queued=1 dup=1") != std::string::npos);
  assert(!pool.getNextInbound(now));
  auto accepted = pool.getNextInbound(now + prefs.bridge_delay);
  assert(accepted && accepted->forwarded && accepted->payload_len == 180);
  hub.sendPacket(accepted);
  pool.free(accepted);
  now += 100;
  hub.loop();
  assert(radio::output.empty() && pool.getFreeCount() == 12);
  // A probe and its retransmissions never use the LoRa packet pool.
  Payload test{};
  test.size = 1;
  assert(encode(key, left, 2, test, 0, a));
  radio::input = {probe, a, a};
  hub.loop();
  assert(cmd(hub, "get blebridge.stats").find("tests=1") != std::string::npos);
  assert(pool.getFreeCount() == 12);
  packet.payload[0]++;
  hub.sendPacket(&packet);
  now += 100;
  hub.loop();
  hub.loop();
  assert(radio::output.size() == 2);
  radio::output.clear();
  packet.payload[0]++;
  hub.sendPacket(&packet);
  now += 100;
  hub.loop();
  assert(radio::output.size() == 1);
  const auto cancelled = radio::output.front();
  radio::output.clear();
  radio::ota = true;
  hub.loop();
  assert(!hub.isRunning() && !radio::active);
  radio::ota = false;
  hub.loop();
  assert(hub.isRunning());
  packet.payload[0]++;
  hub.sendPacket(&packet);
  now += 100;
  hub.loop();
  assert(radio::output.size() == 1);
  assert(memcmp(cancelled.data + 18, radio::output.front().data + 18, 12) != 0);
  board.updating = true;
  hub.loop();
  assert(!hub.isRunning());
  board.updating = false;
  hub.loop();
  assert(hub.isRunning());
  assert(cmd(hub, "set blebridge.enabled off") == "OK" && !hub.isRunning());
  fs.files["/ble_bridge"] = saved;
  fs.files["/ble_bridge"][6] ^= 1;
  BleBridge broken(&prefs, &pool, nullptr, board);
  broken.load(&fs);
  assert(!broken.enabled());
  using namespace mesh::radioDirection;
  loadDirectionSettings(&fs);
  char reply[160];
  assert(handleDirectionCommand("set radio.mode rx", reply, sizeof(reply)));
  loadDirectionSettings(&fs);
  assert(radioReceiveAllowed() && !radioTransmitAllowed());
  assert(handleDirectionCommand("set radio.mode tx", reply, sizeof(reply)));
  loadDirectionSettings(&fs);
  assert(!radioReceiveAllowed() && radioTransmitAllowed());
  fs.files["/radio_mode"][5] ^= 1;
  loadDirectionSettings(&fs);
  assert(!radioReceiveAllowed() && !radioTransmitAllowed());
}
