#include <cassert>
#include <Packet.h>
#include <helpers/AdvertDataLayout.h>
#include <helpers/LogicalMessageCache.h>
#include <helpers/RemoteCliRequest.h>
#include <helpers/TxtDataHelpers.h>
#include <helpers/UTF8Helpers.h>

constexpr auto MAX_TEXT_LEN = 10 * CIPHER_BLOCK_SIZE;
constexpr uint8_t OUT_PATH_UNKNOWN = 0xff;
constexpr uint8_t ERR_CODE_TABLE_FULL = 5;
constexpr int MSG_SEND_FAILED = 0;
constexpr int MSG_SEND_SENT_FLOOD = 1;
constexpr int MSG_SEND_SENT_DIRECT = 2;

namespace mesh {
Packet::Packet() {}
bool Packet::isValidPathLen(uint8_t) { return true; }

struct Utils {
  static bool isHexChar(char c) {
    return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'F') || (c >= 'a' && c <= 'f');
  }
  // A deterministic test fingerprint retains both input fragments.
  static void sha256(uint8_t* out, size_t len, const uint8_t* a, size_t a_len,
                     const uint8_t* b, size_t b_len) {
    uint64_t hash = 14695981039346656037ULL;
    for (size_t i = 0; i < a_len; ++i) hash = (hash ^ a[i]) * 1099511628211ULL;
    for (size_t i = 0; i < b_len; ++i) hash = (hash ^ b[i]) * 1099511628211ULL;
    memcpy(out, &hash, len);
  }
};

bool calculateRemoteCliTimeoutMillis(uint32_t timeout, uint32_t& result) {
  result = timeout;
  return true;
}
}

struct ContactInfo {
  struct Id { uint8_t pub_key[PUB_KEY_SIZE] = {}; } id;
  uint8_t type = ADV_TYPE_REPEATER;
  uint8_t out_path_len = OUT_PATH_UNKNOWN;
  const uint8_t* getPath() const { return nullptr; }
  const uint8_t* getSharedSecret(int) const { return nullptr; }
};

class BaseChatMesh {
public:
  uint8_t payload[MAX_PACKET_PAYLOAD] = {};
  uint8_t retry_payload[MAX_PACKET_PAYLOAD] = {};
  size_t payload_size = 0;
  bool sent = true;

  int sendCommandData(const ContactInfo&, uint32_t, uint8_t, uint8_t, const char*, uint32_t&);

  uint32_t wireTimestamp() const {
    uint32_t timestamp;
    memcpy(&timestamp, payload, sizeof(timestamp));
    return timestamp;
  }

private:
  mesh::Packet packet;
  int self_id = 0;
  uint32_t txt_send_timeout = 0;
  mesh::Packet* createDatagram(uint8_t type, ContactInfo::Id, const uint8_t*,
                               const uint8_t* data, size_t len) {
    assert(type == PAYLOAD_TYPE_TXT_MSG);
    memset(payload, 0, sizeof(payload));
    memcpy(payload, data, len);
    payload_size = len;
    return &packet;
  }
  void releasePacket(mesh::Packet*) {}
  uint32_t getTransmitAirtime(mesh::Packet*) { return 5; }
  uint32_t calcFloodTimeoutMillisFor(uint32_t) { return 900; }
  uint32_t calcDirectTimeoutMillisFor(uint32_t, uint8_t) { return 400; }
  bool sendFloodScoped(const ContactInfo&, mesh::Packet*) { return sent; }
  bool sendDirect(mesh::Packet*, const uint8_t*, uint8_t) { return sent; }
  bool isAnyTempRadioActive() const { return false; }
  bool armZeroHopCliRetry(const ContactInfo&, mesh::Packet*, const char*,
                           const uint8_t* data, size_t length) {
    assert(payload_size == length);
    memcpy(retry_payload, data, length);
    return true;
  }
  uint32_t futureMillis(uint32_t delay) { return delay; }
};

#include "command_wire.inc"

class Companion : public BaseChatMesh {
public:
  int sendApp(ContactInfo* recipient, uint32_t msg_timestamp, uint8_t txt_type,
              uint8_t attempt, const char* text) {
    uint8_t text_fingerprint[MAX_HASH_SIZE] = {};
    uint8_t packet_retry_key[MAX_HASH_SIZE] = {};
    uint32_t est_timeout;
    AckTableEntry* replacement_entry;
#include "app_routing.inc"
  }

private:
  struct AckTableEntry {};
  struct RTCClock {
    uint32_t now = 1000;
    uint32_t getCurrentTimeUnique() { return ++now; }
  } clock;

  mesh::LogicalMessageCache<16> app_message_timestamps;
  RTCClock* getRTCClock() { return &clock; }
  AckTableEntry* findPendingTextMessage(const uint8_t*, uint32_t) { return nullptr; }
  int sendMessage(const ContactInfo&, uint32_t timestamp, uint8_t, const char*,
                  uint32_t& ack, uint32_t&, uint8_t*, const uint8_t*, const uint8_t*, uint32_t) {
    ack = 0;
    memcpy(payload, &timestamp, sizeof(timestamp));
    return MSG_SEND_SENT_FLOOD;
  }
  void writeErrFrame(uint8_t) {}
};

int main() {
  Companion radio;
  ContactInfo observer, another, room;
  another.id.pub_key[0] = 1;
  room.type = ADV_TYPE_ROOM;
  const char* command = "get name";
  assert(radio.sendApp(&observer, 17, TXT_TYPE_CLI_DATA, 0, command) == MSG_SEND_SENT_FLOOD);
  const auto original_timestamp = radio.wireTimestamp();
  assert(original_timestamp == 1001 && radio.payload_size == 5 + strlen(command));
  const auto padded_size = (radio.payload_size + CIPHER_BLOCK_SIZE - 1) / CIPHER_BLOCK_SIZE * CIPHER_BLOCK_SIZE;
  assert(mesh::isValidUtf8TextAndPadding(radio.payload + 5, padded_size - 5));
  const size_t with_extension = mesh::RemoteCliRequest::append(
      radio.payload, sizeof(radio.payload), 5, strlen(command), 17);
  assert(!mesh::isValidUtf8TextAndPadding(radio.payload + 5, with_extension - 5));
  assert(radio.sendApp(&observer, 18, TXT_TYPE_CLI_DATA, 0, command) == MSG_SEND_SENT_FLOOD);
  assert(radio.wireTimestamp() > original_timestamp);
  assert(radio.sendApp(&observer, 17, TXT_TYPE_CLI_DATA, 1, command) == MSG_SEND_SENT_FLOOD);
  assert(radio.wireTimestamp() == original_timestamp && (radio.payload[4] & 3) == 1);
  assert(radio.sendApp(&another, 17, TXT_TYPE_CLI_DATA, 0, command) == MSG_SEND_SENT_FLOOD);
  assert(radio.wireTimestamp() != original_timestamp);
  assert(radio.sendApp(&observer, 17, TXT_TYPE_CLI_COMMAND, 0, command) == MSG_SEND_SENT_FLOOD);
  assert(radio.wireTimestamp() != original_timestamp);
  assert(radio.sendApp(&room, 17, TXT_TYPE_PLAIN, 0, command) == MSG_SEND_SENT_FLOOD);
  const auto room_timestamp = radio.wireTimestamp();
  assert(room_timestamp != original_timestamp);
  assert(radio.sendApp(&room, 17, TXT_TYPE_PLAIN, 1, command) == MSG_SEND_SENT_FLOOD);
  assert(radio.wireTimestamp() == room_timestamp);
  assert(radio.sendApp(&observer, 0, TXT_TYPE_CLI_DATA, 0, command) == MSG_SEND_SENT_FLOOD);
  const auto uncorrelated_timestamp = radio.wireTimestamp();
  assert(radio.sendApp(&observer, 0, TXT_TYPE_CLI_DATA, 0, command) == MSG_SEND_SENT_FLOOD);
  assert(radio.wireTimestamp() > uncorrelated_timestamp);
  radio.sent = false;
  assert(radio.sendApp(&observer, 19, TXT_TYPE_CLI_DATA, 0, command) == MSG_SEND_FAILED);
  const auto failed_timestamp = radio.wireTimestamp();
  radio.sent = true;
  assert(radio.sendApp(&observer, 19, TXT_TYPE_CLI_DATA, 1, command) == MSG_SEND_SENT_FLOOD);
  assert(radio.wireTimestamp() > failed_timestamp);
  observer.out_path_len = 0;
  assert(radio.sendApp(&observer, 20, TXT_TYPE_CLI_DATA, 0, "4A|get tx") == MSG_SEND_SENT_DIRECT);
#if MESH_ENABLE_ZERO_HOP_CLI_RETRY
  assert(radio.retry_payload[4] == (radio.payload[4] | 1));
  radio.retry_payload[4] = radio.payload[4];
  assert(memcmp(radio.retry_payload, radio.payload, radio.payload_size) == 0);
#else
  const uint8_t empty_retry[MAX_PACKET_PAYLOAD] = {};
  assert(memcmp(radio.retry_payload, empty_retry, sizeof(empty_retry)) == 0);
#endif
}
