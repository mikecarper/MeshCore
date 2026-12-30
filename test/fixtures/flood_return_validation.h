// Exercise the real RF dispatch path, exact history and retry queues. The
// synthetic TX hook also lets the cache boundary tests avoid airtime delays.
#if MESH_ENABLE_FLOOD_RETURN_FILTER
#include <helpers/SimpleMeshTables.h>

class FloodReturnMesh : public DualProfileTestMesh {
 public:
  using DualProfileTestMesh::DualProfileTestMesh;
  using DualProfileTestMesh::onFloodTransmitted;
  using DualProfileTestMesh::shouldSuppressFloodReturn;
  using DualProfileTestMesh::verifyFloodReturnChannel;
  int calcRxDelayForPacket(const mesh::Packet*, float, uint32_t) override { return 0; }
  uint8_t getFloodRetryMaxPathLength(const mesh::Packet*) const override { return 8; }
  int searchPeersByHash(const uint8_t* hash) override { return hash[0] == 0x33 ? 1 : 0; }
  void getPeerSharedSecret(uint8_t* secret, int) override { memset(secret, 7, PUB_KEY_SIZE); }
  int searchChannelsByHash(const uint8_t* hash, mesh::GroupChannel channels[], int max_matches) override {
    if (hash[0] != 0x4b || max_matches < 2) return 0;
    // Simulate a channel ID collision. Only the second key authenticates the fixture.
    memset(channels[0].secret, 8, PUB_KEY_SIZE);
    memset(channels[1].secret, 7, PUB_KEY_SIZE);
    return 2;
  }
};

class FloodReturn : public testing::Test {
 protected:
  TraceTestClock clock;
  TraceTestRTC rtc;
  TraceTestRNG rng;
  DualProfileTestRadio radio;
  SimpleMeshTables tables;
  StaticPoolPacketManager manager{16};
  FloodReturnMesh node{radio, clock, rng, rtc, manager, tables};

  void SetUp() override {
    clock.now = 100;
    node.begin();
    node.forwardFloods = true;
    node.flood_attempts = 0;
    radio.config.cross = mesh::RadioCrossMode::Off;
    memset(node.self_id.pub_key, 0x42, PUB_KEY_SIZE);
  }

  mesh::Packet sent(uint8_t tag = 1, uint8_t type = PAYLOAD_TYPE_GRP_TXT,
                    uint8_t profile = 0, uint8_t width = 2) {
    auto p = makeFloodPacket(type);
    p.radio_profile = p.radio_origin = profile;
    p.radio_generation = p.radio_origin_generation = radio.config.generation[profile];
    p.forwarded = p.radio_bound = true;
    p.radio_local = false;
    p.setPathHashSizeAndCount(width, 2);
    memset(p.path, 0x11, width);
    memset(p.path + width, 0x42, width);
    p.payload_len = type == PAYLOAD_TYPE_ANON_REQ ? 51 :
        (type == PAYLOAD_TYPE_GRP_TXT || type == PAYLOAD_TYPE_GRP_DATA ? 19 : 20);
    memset(p.payload, 0x33, p.payload_len);
    p.payload[5] = tag;
    p.payload[p.payload_len - 1] = 0xa5;
    return p;
  }

  static mesh::Packet echo(mesh::Packet p) {
    p.radio_bound = p.forwarded = false;
    memset(p.path + p.getPathByteLen(), 0x77, p.getPathHashSize());
    p.setPathHashCount(p.getPathHashCount() + 1);
    p.payload[p.payload_len - 1] ^= 1;
    return p;
  }

  void receive(const mesh::Packet& packet) {
    uint8_t raw[MAX_TRANS_UNIT];
    const int n = packet.writeTo(raw);
    radio.selected = packet.radio_profile;
    radio.incoming.assign(raw, raw + n);
    ++clock.now;
    node.loop();
    ASSERT_TRUE(radio.incoming.empty());
  }
};

TEST_F(FloodReturn, OnlyActualTxArmsWatchAndOnlyExactEchoClearsRetry) {
  node.flood_attempts = 1;
  auto original = sent();
  auto incoming = original;
  incoming.setPathHashCount(1);
  receive(incoming);
  ++clock.now;
  node.loop();
  ASSERT_TRUE(radio.sending);
  auto altered = echo(original);
  EXPECT_FALSE(node.shouldSuppressFloodReturn(&altered));
  radio.complete = true;
  ++clock.now;
  node.loop();
  ASSERT_EQ(1, manager.getOutboundTotal());
  receive(altered);
  EXPECT_EQ(1u, node.getNumCorruptFloodReturns());
  EXPECT_FALSE(tables.wasSeen(&altered));
  EXPECT_EQ(0u, node.flood_successes);
  EXPECT_EQ(1, manager.getOutboundTotal());
  auto exact = altered;
  exact.payload[exact.payload_len - 1] ^= 1;
  receive(exact);
  EXPECT_EQ(1u, node.flood_successes);
  EXPECT_EQ(0, manager.getOutboundTotal());
  EXPECT_EQ(1u, node.getNumCorruptFloodReturns());
  // The rejected bytes can still arrive independently via another branch.
  altered.path[0] ^= 1;
  receive(altered);
  EXPECT_TRUE(tables.wasSeen(&altered));
  EXPECT_EQ(1u, node.getNumCorruptFloodReturns());
  node.resetStats();
  EXPECT_EQ(0u, node.getNumCorruptFloodReturns());
  altered.path[0] ^= 1;
  EXPECT_TRUE(node.shouldSuppressFloodReturn(&altered));
}

TEST_F(FloodReturn, RequiresWholeSentPathAndMatchingPayloadContext) {
  for (uint8_t type : {PAYLOAD_TYPE_GRP_TXT, PAYLOAD_TYPE_GRP_DATA, PAYLOAD_TYPE_TXT_MSG,
                       PAYLOAD_TYPE_REQ, PAYLOAD_TYPE_RESPONSE, PAYLOAD_TYPE_ANON_REQ, PAYLOAD_TYPE_PATH}) {
    auto p = sent(type, type, 0, 1 + type % 3);
    p.header = (type << PH_TYPE_SHIFT) | ROUTE_TYPE_TRANSPORT_FLOOD;
    p.transport_codes[0] = 0x1234;
    p.transport_codes[1] = 0;
    node.onFloodTransmitted(&p);
    auto r = echo(p);
    EXPECT_TRUE(node.shouldSuppressFloodReturn(&r));
    r.payload[r.payload_len - 2] ^= 0x91;
    EXPECT_TRUE(node.shouldSuppressFloodReturn(&r));
    r.payload[r.payload_len - 1] ^= 1;
    EXPECT_TRUE(node.shouldSuppressFloodReturn(&r));
    r.path[0] ^= 1;
    EXPECT_FALSE(node.shouldSuppressFloodReturn(&r));
    r = echo(p);
    r.setPathHashCount(2);
    EXPECT_FALSE(node.shouldSuppressFloodReturn(&r));
    r = echo(p);
    ++r.transport_codes[0];
    EXPECT_FALSE(node.shouldSuppressFloodReturn(&r));
    r = echo(p);
    r.payload[r.payload_len - 3] ^= 1;
    EXPECT_FALSE(node.shouldSuppressFloodReturn(&r));
    r = echo(p);
    r.header = (type << PH_TYPE_SHIFT) | ROUTE_TYPE_TRANSPORT_DIRECT;
    EXPECT_FALSE(node.shouldSuppressFloodReturn(&r));
  }
}

TEST_F(FloodReturn, VerifiedPublicChannelCopyWinsInEitherOrder) {
  // Fixed independent HMAC-SHA256 vectors for the two 16-byte ciphertexts
  // built by sent(). Both the channel prefix and the actual MAC must match.
  for (uint8_t type : {PAYLOAD_TYPE_GRP_TXT, PAYLOAD_TYPE_GRP_DATA}) {
    auto good = sent(1, type);
    good.payload[0] = 0x11;
    good.payload[1] = 0x17;
    good.payload[2] = 0xd1;
    ASSERT_TRUE(node.verifyFloodReturnChannel(&good));
    node.onFloodTransmitted(&good);
    auto damaged = echo(good);
    ASSERT_FALSE(node.verifyFloodReturnChannel(&damaged));
    damaged.path[0] ^= 1;
    EXPECT_TRUE(node.shouldSuppressFloodReturn(&damaged));
    auto bad_first = sent(2, type);
    bad_first.payload[0] = 0x11;
    bad_first.payload[1] = 0x7b;
    bad_first.payload[2] = 0x49;
    bad_first.payload[bad_first.payload_len - 1] ^= 1;
    node.onFloodTransmitted(&bad_first);
    auto valid_return = echo(bad_first);
    ASSERT_TRUE(node.verifyFloodReturnChannel(&valid_return));
    EXPECT_FALSE(node.shouldSuppressFloodReturn(&valid_return));
  }
}

TEST_F(FloodReturn, VerifiedConfiguredChannelCatchesIndependentDamagedCopyOnRadio2) {
  auto p = sent(1, PAYLOAD_TYPE_GRP_TXT, 1);
  p.payload[0] = 0x4b;
  p.payload[1] = 0x47;
  p.payload[2] = 0x5a;
  ASSERT_TRUE(node.verifyFloodReturnChannel(&p));
  node.onFloodTransmitted(&p);
  auto r = echo(p);
  r.path[0] ^= 1;
  receive(r);
  EXPECT_EQ(1u, node.getNumCorruptFloodReturns());
  EXPECT_FALSE(tables.wasSeen(&r));
}

TEST_F(FloodReturn, SpecialPayloadsAndPlaintextManagementStayOutsideWatch) {
  for (uint8_t type : {PAYLOAD_TYPE_ACK, PAYLOAD_TYPE_ADVERT, PAYLOAD_TYPE_MULTIPART,
                       PAYLOAD_TYPE_RAW_CUSTOM, PAYLOAD_TYPE_OTA, PAYLOAD_TYPE_CONTROL, PAYLOAD_TYPE_TRACE}) {
    auto p = sent(1, type);
    node.onFloodTransmitted(&p);
    auto r = echo(p);
    EXPECT_FALSE(node.shouldSuppressFloodReturn(&r));
  }
  for (const char* magic : {"MGR1", "MGR2"}) {
    auto p = sent(1, PAYLOAD_TYPE_GRP_DATA);
    memset(p.payload, 0, sizeof(p.payload));
    memcpy(p.payload, magic, 4);
    p.payload[79] = 1;
    p.payload_len = mesh::management::floodSize(
        mesh::management::headerSize(p.payload) + mesh::management::TAG);
    ASSERT_TRUE(mesh::management::validPage(p.payload, p.payload_len, true));
    node.onFloodTransmitted(&p);
    auto r = echo(p);
    EXPECT_FALSE(node.shouldSuppressFloodReturn(&r));
  }
}

TEST_F(FloodReturn, ValidMessageAddressedToUsSurvivesDamagedFirstCopy) {
  auto damaged = sent(1, PAYLOAD_TYPE_TXT_MSG);
  damaged.payload[0] = 0x42;
  damaged.payload[2] = 0xc7;  // MAC for the good copy with the fixture's peer secret
  damaged.payload[3] = 0x75;
  damaged.payload[damaged.payload_len - 1] ^= 1;
  node.onFloodTransmitted(&damaged);
  auto valid = echo(damaged);
  EXPECT_FALSE(node.shouldSuppressFloodReturn(&valid));
  valid.payload[valid.payload_len - 1] ^= 2;
  EXPECT_TRUE(node.shouldSuppressFloodReturn(&valid));
}

TEST_F(FloodReturn, ThirdVariantCanReturnAlongSecondVariantsPath) {
  auto a = sent();
  node.onFloodTransmitted(&a);
  auto b = a;
  b.path[0] ^= 1;
  b.payload[b.payload_len - 1] ^= 2;
  node.onFloodTransmitted(&b);
  auto c = echo(b);
  EXPECT_TRUE(node.shouldSuppressFloodReturn(&c));
  // Even if the first record suggests damage, an exact match later in the
  // watch must be left to the existing duplicate and retry handling.
  auto exact = echo(a);
  exact.payload[exact.payload_len - 1] = b.payload[b.payload_len - 1];
  EXPECT_FALSE(node.shouldSuppressFloodReturn(&exact));
}

TEST_F(FloodReturn, SixteenEntriesAndNoRetryRefreshAcrossClockWrap) {
  clock.now = UINT32_MAX - 500;
  for (uint8_t i = 0; i < 16; ++i) {
    auto p = sent(i);
    node.onFloodTransmitted(&p);
  }
  auto oldest = echo(sent(0));
  EXPECT_TRUE(node.shouldSuppressFloodReturn(&oldest));
  auto extra = sent(16);
  node.onFloodTransmitted(&extra);
  EXPECT_FALSE(node.shouldSuppressFloodReturn(&oldest));
  auto repeated = sent(1);
  auto r = echo(repeated);
  clock.now += 29999;
  node.onFloodTransmitted(&repeated);
  EXPECT_TRUE(node.shouldSuppressFloodReturn(&r));
  ++clock.now;
  EXPECT_FALSE(node.shouldSuppressFloodReturn(&r));
}

TEST_F(FloodReturn, CrossForwardWatchesOnlyCompletedEgressProfiles) {
  radio.config.cross = mesh::RadioCrossMode::On;
  auto incoming = sent();
  incoming.setPathHashCount(1);
  receive(incoming);
  ++clock.now;
  node.loop();
  ASSERT_TRUE(radio.sending);
  ASSERT_EQ(0u, radio.selected);
  radio.complete = true;
  ++clock.now;
  node.loop();
  auto first = echo(sent());
  auto second = echo(sent(1, PAYLOAD_TYPE_GRP_TXT, 1));
  EXPECT_TRUE(node.shouldSuppressFloodReturn(&first));
  EXPECT_FALSE(node.shouldSuppressFloodReturn(&second));
  ++clock.now;
  node.loop();
  ASSERT_TRUE(radio.sending);
  ASSERT_EQ(1u, radio.selected);
  radio.complete = true;
  ++clock.now;
  node.loop();
  EXPECT_TRUE(node.shouldSuppressFloodReturn(&first));
  EXPECT_TRUE(node.shouldSuppressFloodReturn(&second));
}

TEST_F(FloodReturn, ExpiringOnlyRadio2PreservesRadioHistoryAndTheFirstWatch) {
  radio.config.cross = mesh::RadioCrossMode::On;
  radio.hold_prepare_busy = true;
  auto incoming = sent();
  incoming.setPathHashCount(1);
  receive(incoming);
  ASSERT_EQ(2, manager.getOutboundTotal());
  // Deliberately postpone the primary TX so its 30 s return watch is
  // still active when the second copy reaches the 60 s expiry.
  clock.now += 45000;
  radio.hold_prepare_busy = false;
  node.loop();
  ASSERT_TRUE(radio.sending);
  ASSERT_EQ(0u, radio.selected);
  radio.complete = true;
  ++clock.now;
  node.loop();
  ASSERT_EQ(1, manager.getOutboundTotal());
  auto sibling = *manager.getOutboundByIdx(0);
  ASSERT_EQ(1u, sibling.radio_profile);
  clock.now += 16000;
  node.loop();
  EXPECT_EQ(1u, node.getNumExpired());
  EXPECT_EQ(1u, node.send_failures);
  EXPECT_EQ(1u, radio.transmissions.size());
  EXPECT_TRUE(tables.wasSeen(&sibling));
  auto first = echo(sent());
  auto second = echo(sibling);
  EXPECT_TRUE(node.shouldSuppressFloodReturn(&first));
  EXPECT_FALSE(node.shouldSuppressFloodReturn(&second));
}

TEST_F(FloodReturn, RadioAndRadio2WatchOnlyTheirOwnTemporaryOrNormalGeneration) {
  for (uint8_t profile : {0, 1}) {
    auto p = sent(profile, PAYLOAD_TYPE_TXT_MSG, profile);
    node.onFloodTransmitted(&p);
    auto r = echo(p);
    EXPECT_TRUE(node.shouldSuppressFloodReturn(&r));
    r.radio_profile ^= 1;
    EXPECT_FALSE(node.shouldSuppressFloodReturn(&r));
    if (profile) radio.config.setSecondary(radio.config.secondary, true);
    else radio.config.setPrimary(radio.config.primary, true);
    auto temporary = sent(profile, PAYLOAD_TYPE_TXT_MSG, profile);
    r = echo(temporary);
    EXPECT_FALSE(node.shouldSuppressFloodReturn(&r));
    node.onFloodTransmitted(&temporary);
    EXPECT_TRUE(node.shouldSuppressFloodReturn(&r));
    if (profile) radio.config.setSecondary(radio.config.secondary, false);
    else radio.config.setPrimary(radio.config.primary, false);
    r = echo(sent(profile, PAYLOAD_TYPE_TXT_MSG, profile));
    EXPECT_FALSE(node.shouldSuppressFloodReturn(&r));
  }
}

#if MESH_ENABLE_FHSS
TEST_F(FloodReturn, HoppingFrequencyChangesKeepTheSameWatch) {
  auto& hop = radio.config.hopping;
  hop.start({}, mesh::FrequencyHopping::Mode::Leader, clock.now);
  const auto frequency = hop.targetHz();
  auto p = sent();
  node.onFloodTransmitted(&p);
  clock.now += mesh::FrequencyHopping::SlotMs;
  hop.tick(clock.now);
  ASSERT_NE(frequency, hop.targetHz());
  auto r = echo(p);
  receive(r);
  EXPECT_EQ(1u, node.getNumCorruptFloodReturns());
  EXPECT_FALSE(tables.wasSeen(&r));
}
#endif
#endif
