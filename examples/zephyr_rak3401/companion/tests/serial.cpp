// Host check for the real Zephyr Companion adapter and shared admission policy.
#include "../McBleSerial.h"
#define CONFIG_BT_PERIPHERAL_PREF_MAX_INT 24
#include "../../native/BluetoothTiming.h"

#include <assert.h>
#include <vector>

static uint32_t generation = 1;
static bool enabled, connected, pending, pairing, blocked, reconnect_in_send;
static size_t capacity = 182;
static unsigned disconnects;
static std::vector<std::vector<uint8_t>> sent;

int mc_ble_set_enabled(bool on) {
  enabled = on;
  if (!on) {
    connected = pending = false;
    ++generation;
  }
  return 0;
}
bool mc_ble_connected() { return connected; }
uint32_t mc_ble_generation() { return generation; }
bool mc_ble_rx_pending() { return pending; }
bool mc_ble_pairing_requested() {
  bool result = pairing;
  pairing = false;
  return result;
}
int mc_ble_disconnect_session(uint32_t session) {
  assert(session == generation);
  ++disconnects;
  return -1;  // Retry until the stack actually disconnects.
}
int mc_ble_receive(uint8_t *dest, size_t cap, uint32_t *source) {
  if (!pending || !connected) return 0;
  assert(cap == MAX_FRAME_SIZE);
  *source = generation;
  pending = false;
  dest[0] = 1;
  return 1;
}
size_t mc_ble_tx_capacity(uint32_t session) {
  return generation == session ? capacity : 0;
}
int mc_ble_send(uint32_t session, const uint8_t *src, size_t len) {
  assert(enabled && connected && session == generation);
  if (reconnect_in_send) {
    reconnect_in_send = false;
    ++generation;
    return -1;
  }
  if (blocked || len > capacity) return -1;
  sent.emplace_back(src, src + len);
  return static_cast<int>(len);
}

static std::vector<uint16_t> requests;
static int next_error;
int mc_ble_request_interval(uint32_t session, uint16_t units) {
  assert(session == generation);
  requests.push_back(units);
  return next_error;
}
int mc_ble_get_timing(mc_ble_timing *timing) {
  if (!connected) return -ENOTCONN;
  *timing = {24, 4, 200};
  return 0;
}

static void test_timing() {
  BluetoothTiming timing;
  char text[90];
  timing.formatConnectionTiming(text, sizeof(text));
  assert(!strcmp(text, "Req auto 15-30.00 ms, link down"));
  connected = true;
  timing.setPreferredInterval(800);
  const uint32_t start = UINT32_MAX - 100;
  timing.service(start, false, true);
  timing.service(start + 2999, false, true);
  assert(requests.empty());
  next_error = -EBUSY;
  timing.service(start + 3000, false, true);
  timing.service(start + 3249, false, true);
  assert(requests.size() == 1 && requests.back() == 800);
  next_error = 0;
  timing.service(start + 3250, false, true);
  timing.service(start + 3550, false, true);
  assert(requests.size() == 2 && requests.back() == 800);
  // The central is allowed to retain its own interval.
  timing.formatConnectionTiming(text, sizeof(text));
  assert(!strcmp(text, "Req 1000.00 ms, live 30.00 ms L4 T2000 ms"));
  timing.service(start + 3551, true, true);
  assert(requests.size() == 3 && requests.back() == 0);
  timing.service(start + 8000, false, false);
  ++generation;
  timing.service(start + 8001, false, true);
  assert(requests.size() == 3);
  connected = false;
}

int main() {
  test_timing();
  McBleSerial serial;
  uint8_t rx[MAX_FRAME_SIZE];
  const uint8_t reply[] = {0x02, 0xa0};
  const uint8_t push[] = {0x83};
  const uint8_t log[] = {0x88, 1};
  const uint8_t radio2[] = {0x92, 1, 2, 3};
  auto drain = [&]() {
    pending = true;
    assert(serial.checkRecvFrame(rx, sizeof(rx)) == 1 && rx[0] == 1);
  };
  assert(!serial.isEnabled() && !serial.writeFrame(reply, 2));
  serial.enable();
  assert(enabled);
  connected = pairing = true;
  assert(serial.takePairingRequest() && !serial.takePairingRequest());
  assert(!serial.writeFrame(reply, MAX_FRAME_SIZE + 1));
  assert(serial.writeFrame(log, 2) == 2);
  serial.loop();
  assert(sent.empty());  // No push before this client's first request.
  drain();
  assert(serial.writeFrame(push, 1) == 1 && serial.writeFrame(push, 1) == 1);
  assert(serial.writeFrame(reply, 2) == 2);
  for (int i = 0; i < 3; ++i) serial.loop();
  assert(sent.size() == 3 && sent[0][0] == 2 && sent[1][0] == 0x83 && sent[2][0] == 0x88);
  assert(!serial.hasPendingIO());

  capacity = 3;
  assert(serial.writeFrame(radio2, 4) == 4);
  serial.loop();
  assert(sent.size() == 3);  // No orphaned marker for an oversized log.
  capacity = 182;
  delay(25);
  serial.loop();
  assert(serial.writeFrame(reply, 2) == 2);
  serial.loop();
  serial.loop();
  assert(sent.size() == 6);
  assert(sent[3] == std::vector<uint8_t>({0x92, 0xa1}));
  assert(sent[4] == std::vector<uint8_t>({0x88, 1, 2, 3}) && sent[5][0] == 2);

  blocked = true;
  for (unsigned i = 0; i < 11; ++i) assert(serial.writeFrame(log, 2) == 2);
  assert(!serial.writeFrame(log, 2));
  for (unsigned i = 0; i < 12; ++i) assert(serial.writeFrame(reply, 2) == 2);
  assert(serial.isWriteBusy() && !serial.writeFrame(reply, 2));
  pending = true;
  g_mock_millis = UINT32_MAX - 100;
  assert(!serial.checkRecvFrame(rx) && serial.isReadBusy());
  delay(10000);
  serial.loop();
  assert(disconnects == 1 && !serial.isConnected());
  delay(1000);
  serial.loop();
  assert(disconnects == 2);
  ++generation;
  pending = blocked = false;
  assert(!serial.writeFrame(reply, 2));
  serial.loop();
  assert(!serial.hasPendingIO() && serial.isConnected() && sent.size() == 6);
  drain();
  assert(serial.writeFrame(reply, 2) == 2);
  reconnect_in_send = true;
  serial.loop();
  assert(!serial.hasPendingIO() && sent.size() == 6);

  drain();
  assert(serial.writeFrame(log, 2) == 2);
  blocked = true;
  serial.loop();
  delay(11000);
  serial.loop();
  assert(disconnects == 2);  // Slow best-effort logs do not reset a session.
  serial.disable();
  assert(!enabled && !serial.isConnected() && !serial.hasPendingIO());
  serial.enable();
  connected = true;
  drain();
  serial.loop();
  assert(sent.size() == 6);
}
