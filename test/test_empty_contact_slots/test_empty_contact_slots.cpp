#include <gtest/gtest.h>
#include <cstring>
#include <ed_25519.h>
#include <helpers/SimpleMeshTables.h>
#include <helpers/StaticPoolPacketManager.h>

#include "helpers/AdvertDataHelpers.cpp"
#include "helpers/BaseChatMesh.cpp"

namespace {

class DummyRadio : public mesh::Radio {
public:
  unsigned transmissions = 0;
  mesh::Packet sent;
  int recvRaw(uint8_t*, int) override { return 0; }
  uint32_t getEstAirtimeFor(int) override { return 10; }
  float packetScore(float, int) override { return 1.0f; }
  bool startSendRaw(const uint8_t* bytes, int len) override {
    ++transmissions;
    return sent.readFrom(bytes, len);
  }
  bool isSendComplete() override { return true; }
  void onSendFinished() override {}
  bool isInRecvMode() const override { return true; }
};

class DummyMillisecondClock : public mesh::MillisecondClock {
public:
  unsigned long now = 1000;
  unsigned long getMillis() override { return now; }
};

class DummyRNG : public mesh::RNG {
public:
  void random(uint8_t* dest, size_t len) override { memset(dest, 0x42, len); }
};

class DummyRTCClock : public mesh::RTCClock {
  uint32_t _now = 1700000000;
public:
  uint32_t getCurrentTime() override { return _now; }
  void setCurrentTime(uint32_t time) override { _now = time; }
};

class DummyPacketManager : public mesh::PacketManager {
public:
  unsigned allocations = 0;
  mesh::Packet* allocNew() override { ++allocations; return nullptr; }
  void free(mesh::Packet*) override {}
  bool queueOutbound(mesh::Packet*, uint8_t, uint32_t) override { return false; }
  mesh::Packet* getNextOutbound(uint32_t) override { return nullptr; }
  int getOutboundCount(uint32_t) const override { return 0; }
  int getOutboundTotal() const override { return 0; }
  int getFreeCount() const override { return 16; }
  mesh::Packet* getOutboundByIdx(int) override { return nullptr; }
  mesh::Packet* removeOutboundByIdx(int) override { return nullptr; }
  void queueInbound(mesh::Packet*, uint32_t) override {}
  mesh::Packet* getNextInbound(uint32_t) override { return nullptr; }
};

class DummyMeshTables : public mesh::MeshTables {
public:
  bool wasSeen(const mesh::Packet*) override { return false; }
  void markSeen(const mesh::Packet*) override {}
  void markSent(const mesh::Packet*) override {}
  void clear(const mesh::Packet*) override {}
};

class TestChatMesh : public BaseChatMesh {
public:
  int messages_received = 0;

  TestChatMesh(mesh::Radio& radio, mesh::MillisecondClock& ms, mesh::RNG& rng,
               mesh::RTCClock& rtc, mesh::PacketManager& mgr, mesh::MeshTables& tables)
      : BaseChatMesh(radio, ms, rng, rtc, mgr, tables) {}

  void onDiscoveredContact(ContactInfo&, bool, uint8_t, const uint8_t*) override {}
  bool processAck(const uint8_t*, ContactInfo*& peer) override {
    peer = nullptr;
    return false;
  }
  void onContactPathUpdated(const ContactInfo&) override {}
  void onMessageRecv(const ContactInfo&, mesh::Packet*, uint32_t, const char*) override {
    messages_received++;
  }
  void onCommandDataRecv(const ContactInfo&, mesh::Packet*, uint32_t, const char*) override {}
  void onCLICommandRecv(const ContactInfo&, mesh::Packet*, uint32_t, const char*, char*) override {}
  bool onSignedMessageRecv(const ContactInfo&, mesh::Packet*, uint32_t, const uint8_t*, const char*) override { return true; }
  void onChannelMessageRecv(const mesh::GroupChannel&, mesh::Packet*, uint32_t, const char*) override {}
  uint8_t onContactRequest(const ContactInfo&, uint32_t, const uint8_t*, uint8_t, uint8_t*) override { return 0; }
  void onContactResponse(const ContactInfo&, const uint8_t*, uint8_t) override {}
  uint32_t calcFloodTimeoutMillisFor(uint32_t) const override { return 1000; }
  uint32_t calcDirectTimeoutMillisFor(uint32_t, uint8_t) const override { return 1000; }
  void onSendTimeout() override {}

  using BaseChatMesh::resetContacts;
  using BaseChatMesh::searchPeersByHash;
  using BaseChatMesh::getPeerSharedSecret;
  using BaseChatMesh::onPeerDataRecv;
  using mesh::Mesh::onRecvPacket;
};

struct MeshFixture {
  DummyRadio radio;
  DummyMillisecondClock ms;
  DummyRNG rng;
  DummyRTCClock rtc;
  DummyPacketManager mgr;
  DummyMeshTables tables;
  TestChatMesh chat{radio, ms, rng, rtc, mgr, tables};
};

}  // namespace

TEST(EmptyContactSlots, ZeroPubKeyProducesAllZeroSharedSecretForAnyPrivateKey) {
  ContactInfo empty_slot;
  EXPECT_TRUE(empty_slot.isEmptySlot());

  uint8_t raw_prv[PRV_KEY_SIZE];
  for (int i = 0; i < PRV_KEY_SIZE; i++) {
    raw_prv[i] = static_cast<uint8_t>(0xA5 ^ (i * 13 + 7));
  }
  uint8_t secret[PUB_KEY_SIZE];
  ed25519_key_exchange(secret, empty_slot.id.pub_key, raw_prv);

  uint8_t expected_zeroes[PUB_KEY_SIZE] = { 0 };
  EXPECT_EQ(0, memcmp(secret, expected_zeroes, PUB_KEY_SIZE));
}

TEST(EmptyContactSlots, NullKeyPeerPacketIsRejectedWhenAnonSlotsAreEmpty) {
  MeshFixture fx;
  fx.chat.self_id.pub_key[0] = 0x42;

  // Craft a PAYLOAD_TYPE_TXT_MSG addressed to self_id (dest_hash=0x42) with src_hash=0x00,
  // encrypted and MAC'd under the all-zero 32-byte key that an empty ContactInfo slot derives.
  uint8_t zero_secret[PUB_KEY_SIZE] = { 0 };
  uint8_t plaintext[16] = { 0 };
  uint32_t ts = 1700000001;
  memcpy(plaintext, &ts, 4);
  plaintext[4] = (TXT_TYPE_PLAIN << 2);
  strcpy(reinterpret_cast<char*>(&plaintext[5]), "forged");

  mesh::Packet pkt;
  pkt.header = ROUTE_TYPE_FLOOD | (PAYLOAD_TYPE_TXT_MSG << PH_TYPE_SHIFT);
  pkt.path_len = 0;
  pkt.payload[0] = 0x42;  // dest_hash (matches fx.chat.self_id)
  pkt.payload[1] = 0x00;  // src_hash (matches all-zero pub_key if empty slots are not skipped)
  int enc_len = mesh::Utils::encryptThenMAC(zero_secret, &pkt.payload[2], plaintext, 12);
  pkt.payload_len = static_cast<uint8_t>(2 + enc_len);

  fx.chat.onRecvPacket(&pkt);
  EXPECT_EQ(0, fx.chat.messages_received);
}

TEST(EmptyContactSlots, SearchPeersByHashSkipsEmptyAnonSlotsAndFindsRealZeroPrefixPeer) {
  MeshFixture fx;
  const uint8_t zero_hash = 0x00;

  // Freshly reset contacts has MAX_ANON_CONTACTS (8) zeroed transient slots.
  EXPECT_EQ(0, fx.chat.searchPeersByHash(&zero_hash));

  // Add a legitimate permanent contact whose public key starts with 0x00.
  ContactInfo peer;
  peer.type = ADV_TYPE_CHAT;
  peer.lastmod = 1700000100;
  strcpy(peer.name, "Alice");
  peer.id.pub_key[0] = 0x00;
  for (int i = 1; i < PUB_KEY_SIZE; i++) {
    peer.id.pub_key[i] = static_cast<uint8_t>(i);
  }
  ASSERT_TRUE(fx.chat.addContact(peer));

  // Only the populated contact at index MAX_ANON_CONTACTS should match.
  EXPECT_EQ(1, fx.chat.searchPeersByHash(&zero_hash));

  // Lookup by pubkey and name prefix must also skip the empty transient slots.
  uint8_t zero_prefix[6] = { 0 };
  EXPECT_EQ(nullptr, fx.chat.lookupContactByPubKey(zero_prefix, sizeof(zero_prefix)));
  EXPECT_EQ(nullptr, fx.chat.lookupTransientContactByPubKey(zero_prefix, sizeof(zero_prefix)));
  EXPECT_EQ(nullptr, fx.chat.lookupPersistentContactByPubKey(zero_prefix, sizeof(zero_prefix)));

  ContactInfo* found = fx.chat.lookupContactByPubKey(peer.id.pub_key, 6);
  ASSERT_NE(nullptr, found);
  EXPECT_STREQ("Alice", found->name);

  ContactInfo* by_name = fx.chat.searchContactsByPrefix("");
  ASSERT_NE(nullptr, by_name);
  EXPECT_STREQ("Alice", by_name->name);
}

TEST(EmptyContactSlots, PopulatedTransientAnonSlotStillMatchesEvenWhenLastmodIsZero) {
  MeshFixture fx;
  const uint8_t zero_hash = 0x00;

  ContactInfo anon;
  anon.type = ADV_TYPE_NONE;
  anon.lastmod = 0;  // e.g. RTC not yet initialised on nRF52
  anon.id.pub_key[0] = 0x00;
  anon.id.pub_key[1] = 0x7F;
  ASSERT_TRUE(fx.chat.addContact(anon));

  EXPECT_FALSE(anon.isEmptySlot());
  EXPECT_EQ(1, fx.chat.searchPeersByHash(&zero_hash));
  EXPECT_NE(nullptr, fx.chat.lookupContactByPubKey(anon.id.pub_key, PUB_KEY_SIZE));
}

TEST(EmptyContactSlots, AcceptedContactKeepsPriorityOverMatchingTransientPeer) {
  MeshFixture fx;
  ContactInfo anon;
  anon.id.pub_key[1] = 0x7F;
  ASSERT_TRUE(fx.chat.addContact(anon));
  ContactInfo accepted = anon;
  accepted.type = ADV_TYPE_CHAT;
  accepted.out_path_len = OUT_PATH_UNKNOWN;
  strcpy(accepted.name, "Alice");
  ASSERT_TRUE(fx.chat.addContact(accepted));
  const uint8_t zero_hash = 0;
  ASSERT_EQ(2, fx.chat.searchPeersByHash(&zero_hash));

  mesh::Packet packet;
  packet.header = ROUTE_TYPE_FLOOD | (PAYLOAD_TYPE_TXT_MSG << PH_TYPE_SHIFT);
  packet.path_len = 0;
  uint8_t secret[PUB_KEY_SIZE] = {};
  uint8_t text[16] = {};
  text[4] = TXT_TYPE_PLAIN << 2;
  strcpy(reinterpret_cast<char*>(text + 5), "hello");
  fx.chat.onPeerDataRecv(&packet, PAYLOAD_TYPE_TXT_MSG, 0, secret, text, 11);
  EXPECT_EQ(1, fx.chat.messages_received);
}

TEST(EmptyContactSlots, NegativeGroupTextLengthFailsBeforeReadingInputOrAllocating) {
  MeshFixture fx;
  mesh::GroupChannel channel;
  EXPECT_FALSE(fx.chat.sendGroupMessage(1, channel, nullptr, nullptr, -1));
  EXPECT_EQ(0u, fx.mgr.allocations);
}

TEST(DirectTextAck, LostAckIsSentAgainOnceWithoutRedeliveringTheMessage) {
  DummyRadio radio;
  DummyMillisecondClock clock;
  DummyRNG rng;
  DummyRTCClock rtc;
  StaticPoolPacketManager manager(8);
  SimpleMeshTables tables;
  TestChatMesh chat(radio, clock, rng, rtc, manager, tables);
  chat.begin(false);
  mesh::LocalIdentity sender(&rng);
  chat.self_id = mesh::LocalIdentity(&rng);
  ContactInfo peer;
  peer.id = sender;
  peer.type = ADV_TYPE_CHAT;
  peer.out_path_len = 0;
  ASSERT_TRUE(chat.addContact(peer));

  const uint8_t secret[PUB_KEY_SIZE] = {};
  uint8_t text[CIPHER_BLOCK_SIZE + 1] = {1, 2, 3, 4, TXT_TYPE_PLAIN << 2, 'h', 'i'};
  mesh::Packet message;
  message.header = ROUTE_TYPE_DIRECT | (PAYLOAD_TYPE_TXT_MSG << PH_TYPE_SHIFT);
  message.payload_len = 2 + CIPHER_MAC_SIZE + CIPHER_BLOCK_SIZE;
  memset(message.payload, 0, message.payload_len);
  message.payload[0] = chat.self_id.pub_key[0];
  message.payload[1] = sender.pub_key[0];
  auto receive = [&] {
    mesh::Packet incoming = message;
    chat.onRecvPacket(&incoming);
  };
  auto transmit = [&] {
    clock.now += 400;
    chat.loop();
    ++clock.now;
    chat.loop();
  };
  // The native AES mock does not decrypt. Supply authenticated plaintext at
  // the same handoff as Mesh and feed the duplicate through its normal entry.
  ASSERT_EQ(1, chat.searchPeersByHash(&message.payload[1]));
  tables.markSeen(&message);
  chat.onPeerDataRecv(&message, PAYLOAD_TYPE_TXT_MSG, 0, secret, text, CIPHER_BLOCK_SIZE);
  ASSERT_EQ(1, chat.messages_received);
  transmit();
  ASSERT_EQ(1u, radio.transmissions);
  ASSERT_EQ(PAYLOAD_TYPE_ACK, radio.sent.getPayloadType());
  ASSERT_EQ(6, radio.sent.payload_len);
  const auto first = radio.sent;
  EXPECT_EQ(0, first.getPathHashCount());

  receive();
  EXPECT_EQ(1, chat.messages_received);
  transmit();
  ASSERT_EQ(2u, radio.transmissions);
  EXPECT_EQ(PAYLOAD_TYPE_ACK, radio.sent.getPayloadType());
  EXPECT_EQ(0, memcmp(first.payload, radio.sent.payload, 5));
  EXPECT_NE(first.payload[5], radio.sent.payload[5]);
  receive();
  transmit();
  EXPECT_EQ(2u, radio.transmissions);
  EXPECT_EQ(1, chat.messages_received);
}

int main(int argc, char** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
