#include <Dispatcher.h>
#include <helpers/StaticPoolPacketManager.h>
#include <cassert>
#include <cstring>
#include <vector>

namespace mesh { namespace radioDirection {
Mode current = Mode::Both;
Mode mode() { return current; }
}}

using Watchdog = mesh::RxDegradationWatchdog;
struct Clock : mesh::MillisecondClock {
  uint32_t now = 0;
  unsigned long getMillis() override { return now; }
};

struct Radio : mesh::Radio {
  mesh::RadioProfiles p;
  Watchdog rx_degradation;
  Watchdog* rxDegradation() override { return &rx_degradation; }
  std::vector<bool> actions;
  unsigned recoveries = 0;
  int next = -1;
  uint8_t last = 0;
  unsigned attempts = 0;
  bool pending = false, fail = false, carrier = false, rxps = false, stale = false;
  mesh::RadioProfiles* profiles() override { return &p; }
  const mesh::RadioProfiles* profiles() const override { return &p; }
  uint8_t receiveProfile() const override { return last; }
  uint32_t receiveProfileGeneration() const override { return p.generation[last] - stale; }
  int recvRaw(uint8_t* data, int) override {
    if (next < 0) return 0;
    last = uint8_t(next);
    next = -1;
    // A raw packet with no valid MeshCore payload still proves reception.
    data[0] = 0;
    return 1;
  }
  uint32_t getEstAirtimeFor(int) override { return 1; }
  float packetScore(float, int) override { return 0; }
  bool startSendRaw(const uint8_t*, int) override { return false; }
  bool isSendComplete() override { return false; }
  void onSendFinished() override {}
  bool isInRecvMode() const override { return true; }
  bool isCarrierWaveActive() const override { return carrier; }
  bool isRxPowerSavingEnabled() const override { return rxps; }
  bool tryResetAGC() override {
    ++attempts;
    if (pending) return false;
    actions.push_back(false);
    return true;
  }
  bool recoverRadio(bool hard) override {
    ++attempts;
    if (pending) return false;
    ++recoveries;
    actions.push_back(hard);
    return !fail;
  }
  uint32_t getRecoveryCount() const override { return recoveries; }
};

struct Node : mesh::Dispatcher {
  Node(Radio& r, Clock& c, StaticPoolPacketManager& m) : Dispatcher(r, c, m) {}
  mesh::DispatcherAction onRecvPacket(mesh::Packet*) override { return ACTION_RELEASE; }
  using Dispatcher::setRadioAvailable;
};

struct Fixture {
  Clock clock;
  Radio radio;
  StaticPoolPacketManager pool{4};
  Node node{radio, clock, pool};
  char reply[157];
  Fixture(bool dual = false, uint32_t start = 0) {
    clock.now = start;
    if (dual) radio.p.secondary.mode = mesh::RadioProfileMode::Rx;
    node.begin();
    node.loop();
  }
  void tick(uint32_t ms) { clock.now += ms; node.loop(); }
  void window(unsigned primary, unsigned secondary = 0, uint32_t ms = Watchdog::Window) {
    clock.now += ms / 2;
    for (unsigned i = 0; i < primary + secondary; ++i) {
      radio.next = i < primary ? 0 : 1;
      node.loop();
    }
    tick(ms - ms / 2);
  }
  void train(unsigned secondary = 0) {
    for (int i = 0; i < 6; ++i) window(50, secondary);
  }
  void expect(const char* text, const char* command = "get rx.degradation") {
    assert(radio.rx_degradation.handleCommand(command, reply, sizeof(reply)));
    assert(strstr(reply, text));
  }
};

static void sustainedDrop(uint32_t start) {
  Fixture f(false, start);
  f.train();
  f.expect("armed,r1=50/50");
  f.window(5);
  assert(f.radio.actions.empty());
  f.window(5);
  assert(f.radio.actions == std::vector<bool>{false});
  assert(f.radio.recoveries == 0); // Only the short AGC path.
  f.expect("post-agc,r1=5/50");
  f.window(5);
  f.window(5);
  assert(f.radio.actions.size() == 1);
  f.window(5);
  assert(f.radio.actions == std::vector<bool>({false, true}));
  assert(f.radio.recoveries == 1);
  f.expect("agc=1,hard=1,failed=0,cooldown=1");
  assert(f.node.getErrFlags() & ERR_EVENT_RADIO_WATCHDOG);
  assert(f.node.getLastMeshCoreRecvMillis() == 0);
  // A second drop after retraining cannot reset the chip again during cooldown.
  f.train();
  for (int i = 0; i < 10; ++i) f.window(5);
  assert(f.radio.actions == std::vector<bool>({false, true, false}));
  for (int i = 0; i < 9; ++i) f.window(5);
  f.expect("cooldown=0");
}

static void heavyTx() {
  Watchdog w;
  uint32_t generation[2] = {1, 1};
  uint32_t now = 0, tx = UINT32_MAX - 20000;
  auto sample = [&]() {
    assert(w.poll(now, tx, 0, generation, 0) == Watchdog::Action::None);
    now += Watchdog::Window;
  };
  sample();
  for (int i = 0; i < 6; ++i) {
    for (int j = 0; j < 50; ++j) w.noteReceive(0);
    sample();
  }
  sample();
  tx += Watchdog::Window / 4 + 1;
  sample(); // This second drop overlaps heavy TX, even across counter wrap.
  sample();
}

int main() {
  heavyTx();
  sustainedDrop(0);
  sustainedDrop(UINT32_MAX - 8 * Watchdog::Window);
  {
    Fixture f;
    for (int i = 0; i < 28; ++i) f.window(i % 5 ? 3 : 200);
    assert(f.radio.actions.empty());
    f.train();
    f.window(3);
    f.window(48);
    f.window(3);
    assert(f.radio.actions.empty());
    f.window(3);
    f.window(50);
    for (int i = 0; i < 8; ++i) f.window(5);
    assert(f.radio.actions == std::vector<bool>{false});
  }
  {
    Fixture f;
    f.train();
    for (int i = 0; i < 18; ++i) f.window(15);
    assert(f.radio.actions == std::vector<bool>{false}); // moderate, stable drop
  }
  {
    Fixture f(true);
    f.train(40);
    for (int i = 0; i < 9; ++i) f.window(5, 40);
    assert(f.radio.actions == std::vector<bool>{false}); // healthy Radio2 vetoes hard
  }
  {
    Fixture f(true);
    f.train(40);
    for (int i = 0; i < 5; ++i) f.window(5, 2);
    assert(f.radio.actions == std::vector<bool>({false, true})); // shared reset
  }
  {
    Fixture f(true);
    f.train(40);
    f.window(50, 1);
    f.window(50, 1);
    f.expect("post-agc,r1=50/50,r2=1/40");
    assert(f.radio.actions == std::vector<bool>{false});
  }
  for (int change = 0; change < 9; ++change) {
    Fixture f;
    f.train();
    f.window(3);
    switch (change) {
      case 0: ++f.radio.p.generation[0]; break;
      case 1: ++f.radio.p.generation[1]; break;
      case 2: f.radio.rxps = true; break;
      case 3: f.node.setRadioAvailable(false); f.node.setRadioAvailable(true); break;
      case 4: f.radio.carrier = true; f.tick(1000); f.radio.carrier = false; break;
      case 5: f.tick(2 * Watchdog::Window); break;
      case 6:
        mesh::radioDirection::current = mesh::radioDirection::Mode::Tx;
        f.tick(1000);
        mesh::radioDirection::current = mesh::radioDirection::Mode::Both;
        break;
      case 7: f.radio.p.primary_temporary = true; break;
      case 8: ++f.radio.recoveries; break; // a different watchdog intervened
    }
    f.window(3);
    f.window(3);
    assert(f.radio.actions.empty());
  }
  {
    Fixture f;
    f.train();
    f.window(5);
    f.radio.pending = true;
    f.window(5);
    f.tick(60000);
    f.radio.pending = false;
    f.tick(1000);
    f.expect("learning");
    assert(f.radio.attempts == 1 && f.radio.actions.empty());
  }
  {
    Fixture f;
    f.train();
    for (int i = 0; i < 4; ++i) f.window(5);
    f.radio.pending = true;
    f.window(5);
    f.expect("hard-pending");
    f.window(10, 0, 10000); // traffic returns before deferred hard recovery
    f.radio.pending = false;
    f.tick(1000);
    f.expect("learning");
    assert(f.radio.actions == std::vector<bool>{false});
  }
  {
    Fixture f;
    f.train();
    f.window(5);
    f.radio.pending = true;
    f.window(5);
    f.expect("agc-pending");
    f.tick(999);
    assert(f.radio.attempts == 1 && f.radio.actions.empty());
    f.radio.pending = false;
    f.tick(1);
    assert(f.radio.actions == std::vector<bool>{false});
    f.window(3);
    f.window(3);
    f.radio.fail = true;
    f.window(3);
    f.expect("hard=1,failed=1,cooldown=1");
    f.tick(1000);
    assert(f.radio.actions.size() == 2);
  }
  {
    Fixture f;
    f.train();
    f.window(5);
    f.expect("until reboot", "set rx.degradation off");
    for (int i = 0; i < 8; ++i) f.window(5);
    f.expect("> off");
    f.expect("until reboot", "set rx.degradation on");
    f.tick(1);
    f.radio.stale = true;
    f.train();
    f.expect("learning,r1=0/0");
    assert(f.radio.actions.empty());
  }
  {
    // A long delay is one elapsed-time-normalized sample, not missed buckets.
    Fixture f;
    for (int i = 0; i < 6; ++i) f.window(75, 0, 450000);
    f.expect("armed,r1=50/50");
    f.window(0);
    f.window(0);
    f.window(0);
    f.window(0);
    f.window(0);
    assert(f.radio.actions == std::vector<bool>({false, true}));
    f.tick(30UL * 60000);
    assert(f.radio.actions == std::vector<bool>({false, true, false})); // silence watchdog remains live
  }
}
