#include <cassert>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#include <helpers/CLICommandUtils.h>
#include <helpers/DeferredCliCommand.h>
#include <helpers/RemoteCliReplyCache.h>
#include <helpers/RemoteCliRequest.h>
#include <helpers/ReadOnlyTelemetryQuery.h>
#include <helpers/ReplayResetCommand.h>
#include <helpers/TempRadioReplyBarrier.h>
#include <helpers/HostCliBridge.h>
#include <helpers/ClientACLResponse.h>
#include <array>
#include "production_morse.inc"

#undef MESH_DEBUG_PRINTLN
#define MESH_DEBUG_PRINTLN(...) ((void)0)
#ifndef MESH_ENABLE_HOST_CLI
#define MESH_ENABLE_HOST_CLI 0
#endif
#define TXT_TYPE_PLAIN 0
#define TXT_TYPE_CLI_DATA 1
#define TXT_TYPE_CLI_COMMAND 2
#define SERVER_RESPONSE_DELAY 1
#define TXT_ACK_DELAY 1
#define PERM_ACL_ROLE_MASK 7
#define PERM_ACL_GUEST 0
#define PERM_ACL_READ_ONLY 1
#define PERM_ACL_READ_WRITE 2
#define PERM_ACL_ADMIN 3

namespace mesh {
void Packet::calculatePacketHash(uint8_t* out) const { memset(out, 0x42, MAX_HASH_SIZE); }
struct Utils {
  static bool isHexChar(char c) { return std::isxdigit(static_cast<unsigned char>(c)) != 0; }
  template <typename... Args>
  static void sha256(uint8_t* dest, size_t size, Args...) { memset(dest, 0, size); }
  static void toHex(char* dest, const uint8_t* bytes, size_t size) {
    for (size_t i = 0; i < size; ++i) snprintf(dest + i * 2, 3, "%02x", bytes[i]);
  }
};
struct Console {
  std::vector<std::string> records;
  void printf(const char*, const char* record) { records.emplace_back(record); }
};
static Console console;
inline Console& usbConsolePort() { return console; }
}
struct TransportKey { uint8_t key[32] = {}; };
struct Region { bool isWildcard() const { return true; } };
struct ClientInfo {
  struct { uint8_t pub_key[PUB_KEY_SIZE] = {}; } id;
  uint8_t permissions = PERM_ACL_ADMIN;
  uint32_t last_timestamp = 0, last_activity = 0;
  uint8_t out_path_len = 1, alt_path_len = 0xff;
  uint8_t out_path[MAX_PATH_SIZE] = {}, alt_path[MAX_PATH_SIZE] = {};
  bool admin = true;
  bool region_mgr = false;
  bool isAdmin() const { return admin; }
  bool isRegionMgr() const { return region_mgr; }
  bool isFilterMgr() const { return false; }
};
struct Clock {
  uint32_t getCurrentTime() const { return 1700000000; }
  uint32_t getCurrentTimeUnique() { return next_timestamp++; }
  uint32_t next_timestamp = 1700000000;
};
struct ReceiveProfileScope {
  template <typename Mesh> ReceiveProfileScope(Mesh&, uint8_t, uint32_t) {}
};
static uint32_t now_millis = 100;
static uint32_t millis() { return now_millis; }

class MyMesh {
public:
  struct { bool enabled() const { return false; } } guest_login;
  struct {
    ClientInfo clients[3];
    int num_clients = 3;
    int getNumClients() const { return num_clients; }
    ClientInfo* getClientByIdx(int i) { return &clients[i]; }
    const ClientInfo* getClientByIdx(int i) const { return &clients[i]; }
    void remove(int index) {
      ClientInfo* c = &clients[index];
      #include "acl_delete.inc"
    }
  } acl;
  struct {
    int getTransportKeysFor(const Region&, TransportKey*, int) { return 0; }
  } region_map;
  Region* recv_pkt_region = nullptr;
  mesh::DeferredCliCommand deferred_cli_command;
  mesh::RemoteCliReplyCache remote_cli_reply_cache;
  mesh::TempRadioReplyBarrier temp_radio_reply_barrier;
  struct {
    struct Profiles {
      bool pending = false;
      uint32_t generation = 0;
      uint32_t replyMutationGeneration() const { return generation; }
      bool hasReplyMutation() const { return pending; }
      void beginReplyCommand() {}
      void endReplyCommand() {}
    } profiles;
    mesh::MorseReplyHandoff morse;
    mesh::MorseReplyHandoff& morseReply() { return morse; }
    Profiles& radioProfiles() { return profiles; }
  } _cli;
  uint32_t primary_radio_mutation_generation = 0, radio_reply_deadline = 0;
  bool radio_reply_secondary = false;
  bool region_load_active = false;
  bool deferred_cli_reply_scoped = false;
  TransportKey deferred_cli_reply_scope;
  int matching_peer_indexes[3] = {0, 1, 2};
  uint8_t reply_data[MAX_PACKET_PAYLOAD + 1] = {};
  Clock clock;
  struct Tables { unsigned clears = 0; void clear(const mesh::Packet*) { ++clears; } } tables;
  Tables* getTables() { return &tables; }
  bool have_deferred_admin_request = false;
  uint8_t deferred_admin_hash[MAX_HASH_SIZE]{};
  bool secondary_admin_reply_enabled = false;
  bool silentAdminTextIngress(const mesh::Packet& p) const {
    return p.radio_profile == 1 && !region_load_active && !secondary_admin_reply_enabled;
  }
  bool deferAdminQuery(const mesh::Packet&, const char*);
  int executions = 0, acknowledgements = 0;
  bool fail_command = false;
  bool host_cli_waiting = false;
  bool host_cli_claimed = false, host_cli_claim_emit = false;
  uint32_t host_cli_deadline = 0, host_cli_claim_emit_at = 0;
  uint64_t host_cli_nonce = 0, host_cli_claim_challenge = 0;
  struct {
    void sign(uint8_t* signature, const uint8_t*, size_t) {
      memset(signature, 0x5a, SIGNATURE_SIZE);
    }
  } self_id;
  struct RNG {
    void random(uint8_t* bytes, size_t count) { memset(bytes, 0x42, count); }
  } rng;
  int delete_during_command = -1;
  // The hardware-side parser callback is replaced by this accepted-operation
  // seam. Receive normalization, fingerprinting, dispatch, cache admission and
  // exact reply-barrier ownership below remain production code.
  enum class Mutation { None, Primary, Secondary } accepted_mutation = Mutation::None;
  bool queue_accepts = true;
  bool morse_mode = false;
  TestRadio morse_radio;
  int cancellations = 0;
  mesh::Packet queued_ack;
  std::array<uint8_t, PUB_KEY_SIZE> reply_secret{};
  std::vector<std::string> replies;
  std::vector<unsigned long> reply_delays;
  std::vector<std::array<uint8_t, PUB_KEY_SIZE>> recipients;
  std::vector<std::array<uint8_t, PUB_KEY_SIZE>> secrets;
  std::vector<ClientInfo> reply_destinations;

  MyMesh() { now_millis = 100;mesh::console.records.clear();
             queued_ack.header = ROUTE_TYPE_DIRECT; queued_ack.radio_generation = 1;
             acl.clients[0].id.pub_key[0] = 0x12; acl.clients[1].id.pub_key[0] = 0x77;
             acl.clients[2].id.pub_key[0] = 0x88; }
  Clock* getRTCClock() { return &clock; }
  RNG* getRNG() { return &rng; }
  uint32_t futureMillis(uint32_t delay) const { return millis() + delay; }
  bool millisHasNowPassed(uint32_t deadline) const { return int32_t(millis() - deadline) >= 0; }
  int handleRequest(ClientInfo*, uint32_t, uint8_t*, size_t, size_t) { return 0; }
  template <typename... Args> mesh::Packet* createPathReturn(Args...) { return nullptr; }
  template <typename Identity>
  mesh::Packet* createDatagram(uint8_t type, const Identity&, const uint8_t* secret,
                               const uint8_t* data, size_t length) {
    if (type != PAYLOAD_TYPE_TXT_MSG) return nullptr;
    assert(length <= sizeof(queued_ack.payload));
    memcpy(queued_ack.payload, data, length);
    queued_ack.payload_len = length;
    memcpy(reply_secret.data(), secret, reply_secret.size());
    return &queued_ack;
  }
  template <typename... Args> bool sendFloodReply(Args...) { return queue_accepts; }
  mesh::Packet* createAck(uint32_t) { return nullptr; }
  template <typename... Args> bool sendClientReply(Args...) {
    ++acknowledgements; return queue_accepts;
  }
  bool sendRemoteCliReply(ClientInfo*, const uint8_t*, uint8_t, uint32_t, const char*,
                         const TransportKey*, mesh::Packet** queued = nullptr,
                         bool fast_zero_hop_reply = false);
  bool sendClientReplyWithFallbackScope(ClientInfo* client, mesh::Packet* packet,
                                        unsigned long delay, uint8_t, const TransportKey*, bool) {
    if (!queue_accepts || !packet) return false;
    std::array<uint8_t, PUB_KEY_SIZE> key{};
    memcpy(key.data(), client->id.pub_key, key.size());
    recipients.push_back(key);
    secrets.push_back(reply_secret);
    reply_destinations.push_back(*client);
    reply_delays.push_back(delay);
    replies.emplace_back(reinterpret_cast<const char*>(packet->payload + 5), packet->payload_len - 5);
    return true;
  }
  void scheduleNormalRadio() {}
  void finishRadioReply(bool delivered) {
    if (!delivered) ++cancellations;
    _cli.radioProfiles().pending = false;
    temp_radio_reply_barrier.clear();
    radio_reply_deadline = 0;
    radio_reply_secondary = false;
  }
  void clearDeferredCliCommand();
  bool completeHostCliRequest(const char*);
  bool handleHostCliSerialReply(const char*, char*);
  void handleCommand(uint32_t, ClientInfo* sender, char* command, char* reply, int, uint8_t) {
    ++executions;
    #include "normalization.inc"
    if (morse_mode && (mesh::handleMorseReplyCommand(_cli.morseReply(), &morse_radio, command, reply, 157, millis())
        || mesh::handleMorseCommand(&morse_radio, command, reply, 157))) return;
    if (!fail_command) {
      // Accepted route changes mirror handleClientPathCommand's live ACL edits.
      if (strcmp(command, "set outpath flood") == 0) sender->out_path_len = 0xfe;
      else if (strcmp(command, "set outpath direct") == 0) sender->out_path_len = 0;
      else if (strcmp(command, "set outpath ab") == 0) {
        sender->out_path_len = 1;
        sender->out_path[0] = 0xab;
      } else if (strcmp(command, "set altpath cd") == 0) {
        sender->alt_path_len = 1;
        sender->alt_path[0] = 0xcd;
      }
    }
    if (delete_during_command >= 0) acl.remove(delete_during_command);
    if (!fail_command) {
      if (accepted_mutation == Mutation::Primary) ++primary_radio_mutation_generation;
      else if (accepted_mutation == Mutation::Secondary) {
        ++_cli.radioProfiles().generation;
        _cli.radioProfiles().pending = true;
      }
    }
    strcpy(reply, fail_command ? "Err - simulated failure" : "OK");
  }
  void onPeerDataRecv(mesh::Packet*, uint8_t, int, const uint8_t*, uint8_t*, size_t);
  void processDeferredCliCommand();

  void receive(const char* text, uint32_t timestamp, uint32_t logical_id = 99,
               int sender = 0, bool process = true, uint8_t profile = 0,
               uint8_t route = ROUTE_TYPE_DIRECT, uint8_t path_len = 0,
               uint8_t text_type = TXT_TYPE_CLI_COMMAND) {
    uint8_t wire[MAX_PACKET_PAYLOAD + 1] = {};
    uint8_t secret[PUB_KEY_SIZE] = {};
    memcpy(secret, acl.clients[sender].id.pub_key, sizeof(secret));
    memcpy(wire, &timestamp, sizeof(timestamp));
    wire[4] = text_type << 2;
    memcpy(wire + 5, text, strlen(text));
    const size_t size = mesh::RemoteCliRequest::append(wire, sizeof(wire) - 1,
                                                      5, strlen(text), logical_id);
    assert(size != 0);
    mesh::Packet packet;
    packet.header = route;
    packet.path_len = path_len;
    packet.radio_profile = profile;
    packet.radio_generation = 1;
    onPeerDataRecv(&packet, PAYLOAD_TYPE_TXT_MSG, sender, secret, wire, size);
    if (process) processDeferredCliCommand();
  }
};

#include "production.inc"

static void zeroHopAdminReplyDelays() {
  struct Case {
    const char* command;
    unsigned long delay;
    uint8_t route = ROUTE_TYPE_DIRECT;
    uint8_t request_path = 0;
    uint8_t reply_path = 0;
    uint8_t alt_path = 0xff;
    uint8_t text_type = TXT_TYPE_CLI_COMMAND;
    bool admin = true;
  };
  const Case cases[] = {
    {"get tx", 300},
    {"aB|get name", 300, ROUTE_TYPE_TRANSPORT_DIRECT, 0x40, 0x80},
    {"ver", 300, ROUTE_TYPE_DIRECT, 0, 0, 0xff, TXT_TYPE_CLI_DATA},
    {"get radio", 300},
    {"get radio2", 300},
    {"get tx.reply", 300},
    {"get repeat", 300},
    {"get hardware", 300},
    {"get clock.sync.status", 300},
    {"get rs232.status", 300},
    {"get sdcard free", 600},
    {"get clock.sync.status.table", 600},
    {"get telemetry.temp", 600},
    {"get radio2 extra", 600},
    {"get radio.rxps", 600},
    {"zz|get tx", 600},
    {"get tx extra", 600},
    {"set tx 12", 600},
    {"tempradio 910.525,62.5,7,5,10", 600},
    {"get tx", 600, ROUTE_TYPE_FLOOD},
    {"get tx", 600, ROUTE_TYPE_DIRECT, 1},
    {"get tx", 600, ROUTE_TYPE_DIRECT, 0, 1},
    {"get tx", 600, ROUTE_TYPE_DIRECT, 0, 0xff},
    {"get tx", 600, ROUTE_TYPE_DIRECT, 0, 0, 1},
    {"get tx", 600, ROUTE_TYPE_DIRECT, 0, 0, 0xff, TXT_TYPE_PLAIN},
    {"get tx", 600, ROUTE_TYPE_DIRECT, 0, 0, 0xff, TXT_TYPE_CLI_COMMAND, false},
  };
  for (const auto& test : cases) {
    MyMesh value;
    auto& client = value.acl.clients[0];
    client.admin = test.admin;
    client.region_mgr = !test.admin;
    client.out_path_len = test.reply_path;
    client.alt_path_len = test.alt_path;
    value.receive(test.command, 101, 99, 0, true, 0, test.route,
                  test.request_path, test.text_type);
    value.receive(test.command, 102, 99, 0, true, 0, test.route,
                  test.request_path, test.text_type);
    assert(value.executions == 1);
    assert((value.reply_delays == std::vector<unsigned long>{test.delay, test.delay}));
    assert(value.replies.size() == 2 && value.replies[0] == value.replies[1]);
  }
  {
    MyMesh value;
    value.acl.clients[0].out_path_len = 0;
    value.receive("get tx", 101);
    value.acl.clients[0].out_path_len = 1;
    value.receive("get tx", 102);
    assert(value.executions == 1);
    assert((value.reply_delays == std::vector<unsigned long>{300, 600}));
  }
  for (const bool flood_first : {false, true}) {
    MyMesh value;
    value.acl.clients[0].out_path_len = 0;
    value.receive("get tx", 101, 99, 0, true, 0, flood_first ? ROUTE_TYPE_FLOOD : ROUTE_TYPE_DIRECT);
    value.receive("get tx", 102, 99, 0, true, 0, flood_first ? ROUTE_TYPE_DIRECT : ROUTE_TYPE_FLOOD);
    assert(value.executions == 1);
    const auto expected_delays = flood_first ? std::vector<unsigned long>{600, 300}
                                             : std::vector<unsigned long>{300, 600};
    assert(value.reply_delays == expected_delays);
  }
  {
    MyMesh value;
    value.acl.clients[0].out_path_len = 0;
    value.receive("get tx", 101, 99, 0, false);
    value.acl.clients[0].out_path_len = 1;
    value.processDeferredCliCommand();
    assert((value.reply_delays == std::vector<unsigned long>{600}));
  }
  // Region loading can interpret CLI text as a map entry. Classify at
  // dispatch, then reuse that classification when replaying its result.
  for (const bool loading_at_dispatch : {false, true}) {
    MyMesh value;
    value.acl.clients[0].out_path_len = 0;
    value.region_load_active = !loading_at_dispatch;
    value.receive("get radio", 101, 99, 0, false);
    value.region_load_active = loading_at_dispatch;
    value.processDeferredCliCommand();
    value.region_load_active = !loading_at_dispatch;
    value.receive("get radio", 102);
    const unsigned long delay = loading_at_dispatch ? 600 : 300;
    assert(value.executions == 1);
    assert((value.reply_delays == std::vector<unsigned long>{delay, delay}));
  }
  {
    MyMesh value;
    value.acl.clients[0].out_path_len = 0;
    value.secondary_admin_reply_enabled = true;
    value.receive("get radio", 101, 99, 0, true, 1);
    value.receive("get radio", 102, 99, 0, true, 1);
    assert(value.executions == 1);
    assert((value.reply_delays == std::vector<unsigned long>{300, 300}));
  }
}

#if MESH_ENABLE_HOST_CLI
static void changeHostRequester(MyMesh& value, int change) {
  if (change == 0) value.acl.remove(0);
  if (change == 1) value.acl.remove(1);
  if (change == 2) value.acl.clients[1].id.pub_key[31] = 1;
  if (change == 3) {
    value.acl.clients[1].admin = false;
    value.acl.clients[1].region_mgr = true;
  }
}
static void hostReply(MyMesh& value, const char* text, char* reply) {
  char command[160];
  snprintf(command, sizeof(command), "host.reply %08X %016llX %s",
      unsigned(value.deferred_cli_command.request_id),
      static_cast<unsigned long long>(value.host_cli_nonce), text);
  assert(value.handleHostCliSerialReply(command, reply));
}
static void hostIdentityLifecycle() {
  for (int change : {0, 1, 2, 3}) {
    // Authorization must still be live when an admitted command reaches USB.
    MyMesh value;value.receive("ab|host test", 101, 99, 1, false);
    changeHostRequester(value, change);value.processDeferredCliCommand();
    assert(value.executions == 0);
    assert(mesh::console.records.size() == (change == 0 ? 1U : 0U));
    assert(value.host_cli_waiting == (change == 0));
    if (change == 3) assert(value.replies[0] == "ab|Err - not permitted");
  }
  for (bool change_after_claim_request : {false, true}) for (int change : {0, 1, 2, 3}) {
    MyMesh value;value.receive("ab|host test", 101, 99, 1);
    assert(value.executions == 0 && value.host_cli_waiting);
    assert(mesh::console.records.size() == 1 && value.host_cli_nonce != 0);
    if (!change_after_claim_request) changeHostRequester(value, change);
    char reply[160] = {};
    hostReply(value, "@claim=0000000000000123", reply);
    assert(!strcmp(reply, "OK - host claim accepted"));
    if (change_after_claim_request) changeHostRequester(value, change);
    now_millis += mesh::HostCliBridge::SERVICE_CLAIM_EMIT_DELAY_MILLIS;
    value.processDeferredCliCommand();
    // Provisional serial acceptance is not permission to execute: no signed
    // CLAIMED record may escape after removal or admin-to-manager downgrade.
    assert(mesh::console.records.size() == (change == 0 ? 2U : 1U));
    assert(value.host_cli_claimed == (change == 0));
    if (change != 0) {
      assert(!value.deferred_cli_command.pending && !value.host_cli_waiting);
      assert(!value.host_cli_claim_emit && value.host_cli_nonce == 0);
      assert(value.replies.empty());
    } else {
      assert(mesh::console.records.back().find("HOSTCLI/1 CLAIMED") != std::string::npos);
      hostReply(value, "OK - service reply", reply);
      assert(!strcmp(reply, "OK - host reply accepted"));
      assert(value.replies.size() == 1 && value.replies[0] == "ab|OK - service reply");
      assert(value.recipients[0][0] == 0x77 && value.secrets[0][0] == 0x77);
      assert(!value.deferred_cli_command.pending && !value.host_cli_waiting);
      value.receive("ab|host test", 102, 99, 0);
      assert(mesh::console.records.size() == 2 && value.replies.size() == 2);
    }
  }
  for (int change : {0, 1, 2, 3}) {
    MyMesh value;value.receive("host test", 101, 99, 1);
    char reply[160] = {};
    hostReply(value, "@claim=0000000000000123", reply);
    now_millis += mesh::HostCliBridge::SERVICE_CLAIM_EMIT_DELAY_MILLIS;
    value.processDeferredCliCommand();assert(value.host_cli_claimed);
    changeHostRequester(value, change);
    hostReply(value, "OK - service reply", reply);
    assert(!strcmp(reply, change == 0 ? "OK - host reply accepted" : "Err - host requester is unavailable"));
    assert(value.replies.size() == (change == 0 ? 1U : 0U));
    if (change == 0) assert(value.recipients[0][0] == 0x77 && value.secrets[0][0] == 0x77);
    assert(!value.deferred_cli_command.pending && !value.host_cli_waiting);
    assert(value.host_cli_nonce == 0);
  }
}
#endif

static void morseRemoteDispatchCases() {
  for (const char* stop : {"morse stop ", "morse  stop  ", "morse\tstop", "AA|morse\t\tstop\t "}) {
    MyMesh value; value.morse_mode=true; value.morse_radio.rx_supported=true;
    value.receive("morse listen 1",101,1);
    assert(value._cli.morseReply().pending() && value._cli.morseReply().contains(&value.queued_ack));
    assert(value.executions==1 && !value.morse_radio.rx_starts && value.replies.size()==1);
    value.receive("morse listen 1",102,1);
    assert(value.executions==1 && value.replies.size()==1); // authoritative cached ACK is not duplicated
    value.receive("get morse",103,2);
    assert(value.replies.back().find("waiting for command reply")!=std::string::npos);
    value.receive("morse read",104,3);
    assert(value.replies.back().find("> 0000/0000")!=std::string::npos);
    value.receive("morse stats",105,4);
    assert(value.replies.back().find("no Morse RX statistics")!=std::string::npos);
    assert(value._cli.morseReply().pending() && !value.morse_radio.rx_starts);
    value.receive(stop,106,5);
    assert(!value._cli.morseReply().pending() && !value.morse_radio.rx_starts);
    assert(value.replies.back().find("pending Morse RX cancelled")!=std::string::npos);
  }
  {
    MyMesh value; value.morse_mode=true; value.morse_radio.rx_supported=true;
    value.receive("morse listen .5",101,1);
    mesh::Packet copy;
    value._cli.morseReply().copy(&value.queued_ack,&copy);
    value._cli.morseReply().complete(&value.queued_ack);
    assert(!value._cli.morseReply().service(&value.morse_radio,millis(),true,true,902100,25));
    value._cli.morseReply().complete(&copy);
    assert(value._cli.morseReply().service(&value.morse_radio,millis(),true,true,902100,25));
    assert(value.morse_radio.rx_starts==1 && value.morse_radio.rx_duration==30000);
  }
  {
    MyMesh value; value.morse_mode=true; value.morse_radio.rx_supported=true; value.queue_accepts=false;
    value.receive("morse listen 1",101,1);
    assert(!value._cli.morseReply().pending() && !value.morse_radio.rx_starts);
  }
  for (const char* mutation : {"set morse.freq 903", "set morse.wpm 30", "morse send E", "cw on", "set radio2 off"}) {
    MyMesh value; value.morse_mode=true; value.morse_radio.rx_supported=true;
    value.receive("morse listen 1",101,1);
    const auto generation=value._cli.morseReply().generation();
    value.receive(mutation,102,2);
    assert(value.replies.back().find("handoff pending")!=std::string::npos);
    assert(value._cli.morseReply().pending() && value._cli.morseReply().generation()==generation);
    assert(!value.morse_radio.rx_starts);
  }
}

int main() {
  zeroHopAdminReplyDelays();
  for (bool drain_first : {false, true}) {
    MyMesh value;
    value.receive("qQ|get radio", 101, 99, 0, drain_first, 1);
    assert(value.tables.clears == 1 && value.acl.clients[0].last_timestamp == 0);
    assert(!value.deferred_cli_command.pending && value.replies.empty() && value.executions == 0);
    value.receive("qQ|get radio", 101, 99);
    assert(value.executions == 1 && value.replies.size() == 1);
    value.receive("start ota", 102, 100, 0, true, 1);
    assert(value.executions == 2 && value.tables.clears == 1);
  }
  morseRemoteDispatchCases();
#if MESH_ENABLE_HOST_CLI
  hostIdentityLifecycle();
#endif
  // Dispatch must follow full identity across ACL movement before execution,
  // and snapshot the reply destination before a handler compacts the ACL.
  for (const int deleted : {0, 1}) {
    MyMesh value;
    value.delete_during_command = deleted;
    value.acl.clients[1].out_path[0] = 0x31;
    value.acl.clients[1].alt_path_len = 1;
    value.acl.clients[1].alt_path[0] = 0x32;
    // A reused slot with the same prefix must not supply the final reply route.
    value.acl.clients[2].id.pub_key[0] = 0x77;
    value.acl.clients[2].id.pub_key[PUB_KEY_SIZE - 1] = 1;
    value.acl.clients[2].out_path[0] = 0x99;
    const char* command = "setperm 12 0";
    value.receive(command, 101, 99, 1);
    assert(value.executions == 1 && value.replies.size() == 1);
    assert(value.recipients[0][0] == 0x77 && value.secrets[0][0] == 0x77);
    assert(value.recipients[0][PUB_KEY_SIZE - 1] == 0);
    assert(value.reply_destinations[0].out_path[0] == 0x31);
    assert(value.reply_destinations[0].alt_path_len == 1);
    assert(value.reply_destinations[0].alt_path[0] == 0x32);
    const auto fp = mesh::RemoteCliReplyCache::fingerprint(command, strlen(command));
    assert(value.remote_cli_reply_cache.matches(value.recipients[0].data(), 99, fp));
    assert(!value.remote_cli_reply_cache.matches(value.acl.clients[1].id.pub_key, 99, fp));
    if (deleted == 0) {
      value.receive(command, 102, 99, 0);
      assert(value.executions == 1 && value.recipients.back()[0] == 0x77);
    }
  }
  // Successful path updates affect the first acknowledgement as well as any
  // cached retry, including when the original sender moves to another slot.
  for (const char* command : {"set outpath flood", "set outpath direct",
                              "set outpath ab", "set altpath cd"}) {
    for (const int deleted : {-1, 0}) {
      MyMesh value;
      value.delete_during_command = deleted;
      value.acl.clients[1].out_path[0] = 0x31;
      value.receive(command, 101, 99, 1);
      const int index = deleted == 0 ? 0 : 1;
      assert(value.executions == 1 && value.reply_destinations.size() == 1);
      value.receive(command, 102, 99, index);
      assert(value.executions == 1 && value.reply_destinations.size() == 2);
      const ClientInfo& live = value.acl.clients[index];
      for (const ClientInfo& sent : value.reply_destinations) {
        assert(memcmp(sent.id.pub_key, live.id.pub_key, PUB_KEY_SIZE) == 0);
        assert(sent.out_path_len == live.out_path_len);
        assert(memcmp(sent.out_path, live.out_path, MAX_PATH_SIZE) == 0);
        assert(sent.alt_path_len == live.alt_path_len);
        assert(memcmp(sent.alt_path, live.alt_path, MAX_PATH_SIZE) == 0);
      }
    }
  }
  for (const bool host_completion : {false, true}) {
    for (const int change : {0, 1, 2, 3}) {
      MyMesh value;
      value.receive("get name", 101, 99, 1, false);
      if (change == 0) value.acl.remove(0);  // same key, different index
      if (change == 1) value.acl.remove(1);  // sender deleted, slot reused
      if (change == 2) value.acl.clients[1].id.pub_key[31] = 1; // prefix collision
      if (change == 3) value.acl.clients[1].admin = false; // role revoked
      if (host_completion) {
        value.host_cli_waiting = true;
        assert(value.completeHostCliRequest("OK - service reply") == (change == 0));
        assert(value.executions == 0);
      } else {
        value.processDeferredCliCommand();
        assert(value.executions == (change == 0 ? 1 : 0));
      }
      assert(value.replies.size() == (change == 0 ? 1U : 0U));
      if (change == 0) {
        assert(value.recipients[0][0] == 0x77 && value.secrets[0][0] == 0x77);
      }
      assert(!value.deferred_cli_command.pending);
    }
  }
  const char* commands[] = {
      "advert", "ADVERT", "advert\r\n", "  ab|ADVERT \t\r\n",
      "setperm 1212121212121212121212121212121212121212121212121212121212121212 3",
      "Ab|Setperm 1212121212121212121212121212121212121212121212121212121212121212 3\n",
  };
  for (const auto command : commands) {
    for (const bool fail : {false, true}) {
      MyMesh value;
      value.fail_command = fail;
      value.receive(command, 101);
      assert(value.executions == 1 && value.replies.size() == 1);
      const auto expected = value.replies.front();
      value.receive(command, 101);  // exact same-timestamp retry
      value.receive(command, 102);  // fresh timestamp, same logical request
      value.receive(command, 100);  // delayed retry may replay result only
      assert(value.executions == 1 && value.replies.size() == 4);
      for (const auto& reply : value.replies) assert(reply == expected);
      assert(value.acl.clients[0].last_timestamp == 102);
      value.receive("reboot", 100);  // uncached stale text remains blocked
      value.receive("reboot", 102);  // equal timestamp cannot run new text
      assert(value.executions == 1 && value.replies.size() == 4);
      value.receive(command, 103, 100);  // genuinely new request
      assert(value.executions == 2 && value.replies.size() == 5);
    }
  }
  {
    MyMesh value;
    value.receive("ADVERT\n", 101, 99, 0, false);
    value.receive("ADVERT\n", 102, 99, 0, false);
    assert(value.executions == 0 && value.replies.empty());
    value.processDeferredCliCommand();
    assert(value.executions == 1 && value.replies.size() == 1);
    value.receive("ADVERT\n", 103);
    assert(value.executions == 1 && value.replies.size() == 2);
  }
  {
    MyMesh value;
    value.receive("ADVERT", 101);
    value.receive("ADVERT", 101, 99, 1); // another authenticated identity
    assert(value.executions == 2 && value.replies.size() == 2);
    value.acl.clients[0].admin = false;
    value.receive("ADVERT", 102); // revoked role cannot recover cached replies
    assert(value.executions == 2 && value.replies.size() == 2);
  }
  // Every accepted primary operation owns its ACK irrespective of the user's
  // spelling. These used to be detected by a literal "tempradio " prefix.
  for (const char* command : {"tempradio 910.525,62.5,7,5,10",
                             "set tempradio 910.525,62.5,7,5,10",
                             "A7|set tempradio 910.525,62.5,7,5,10",
                             "  A7|TEMPRADIO 910.525,62.5,7,5,10\r\n"}) {
    for (const auto mutation : {MyMesh::Mutation::Primary, MyMesh::Mutation::Secondary}) {
      MyMesh value;value.accepted_mutation = mutation;
      value.receive(command, 101);
      assert(value.executions == 1 && value.replies.size() == 1);
      assert(value.temp_radio_reply_barrier.waiting());
      assert(value.temp_radio_reply_barrier.contains(&value.queued_ack));
      assert(value.radio_reply_deadline == millis() + 300000UL);
      assert(value.radio_reply_secondary == (mutation == MyMesh::Mutation::Secondary));
      value.receive(command, 101);value.receive(command, 102);
      assert(value.executions == 1 && value.replies.size() == 1); // no untracked success copy
      value.receive("advert", 103, 100);
      assert(value.executions == 1 && value.replies.size() == 2);
      assert(value.replies.back().find("pending") != std::string::npos);
      assert(value.temp_radio_reply_barrier.contains(&value.queued_ack));
      value.finishRadioReply(true);
      value.receive(command, 104);
      assert(value.executions == 1 && value.replies.size() == 2); // no post-completion replay
    }
  }
  for (const auto mutation : {MyMesh::Mutation::Primary, MyMesh::Mutation::Secondary}) {
    MyMesh value;value.accepted_mutation = mutation;value.queue_accepts = false;
    const char* command = "A7|set tempradio 910.525,62.5,7,5,10";
    value.receive(command, 101);
    assert(value.executions == 1 && value.replies.empty() && value.cancellations == 1);
    assert(!value.temp_radio_reply_barrier.waiting() && !value._cli.radioProfiles().pending);
    value.queue_accepts = true;
    value.receive(command, 102);
    assert(value.executions == 1 && value.replies.empty()); // canceled success is not replayable
  }
  {
    MyMesh value;value._cli.radioProfiles().pending = true;
    value.receive("set tempradio 910.525,62.5,7,5,10", 101);
    assert(value.executions == 0 && value.replies.size() == 1);
    assert(value.replies.back().find("pending") != std::string::npos);
    assert(value._cli.radioProfiles().pending); // do not replace the old accepted operation
  }
  {
    MyMesh value;value.accepted_mutation = MyMesh::Mutation::Primary;value.fail_command = true;
    value.receive("set tempradio invalid", 101);
    value.receive("set tempradio invalid", 102);
    assert(value.executions == 1 && value.replies.size() == 2);
    assert(!value.temp_radio_reply_barrier.waiting()); // validation errors remain recoverable
  }
  puts("CLI wire identity checks passed");
}
