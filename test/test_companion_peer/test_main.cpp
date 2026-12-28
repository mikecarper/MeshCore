#include <gtest/gtest.h>
#define COMPANION_EXCLUSIVE_SESSION
#include "helpers/CompanionPeerFrames.h"

TEST(CompanionPeer, TransitionDiscardsInputOutputAndPartialWrites) {
  CompanionPeerFrames<4> peer;
  uint8_t data[] = {1, 2, 3};
  uint8_t out[MAX_FRAME_SIZE];
  peer.transition();
  ASSERT_TRUE(peer.receive.push(data, 1));
  ASSERT_EQ(peer.read(out), 1u);
  ASSERT_TRUE(peer.write(data, 2));
  ASSERT_TRUE(peer.receive.push(data, 2));
  ASSERT_TRUE(peer.append(data, 3));
  const auto generation = peer.generation;
  peer.transition();
  EXPECT_EQ(peer.generation, generation + 1);
  EXPECT_FALSE(peer.finish());
  EXPECT_EQ(peer.read(out), 0u);
  EXPECT_FALSE(peer.write(data, 1));
  EXPECT_EQ(peer.send.size(), 0u);
  peer.transition();
  EXPECT_EQ(peer.generation, generation + 2);
  ASSERT_TRUE(peer.append(data, 1));
  ASSERT_TRUE(peer.append(data + 1, 2));
  ASSERT_TRUE(peer.finish());
  EXPECT_FALSE(peer.write(data, 1));
  ASSERT_EQ(peer.read(out), 3u);
  EXPECT_EQ(memcmp(out, data, 3), 0);
  EXPECT_TRUE(peer.write(data, 1));
}

TEST(CompanionPeer, CancelAndBoundPartialWrites) {
  CompanionPeerFrames<4> peer;
  uint8_t data[MAX_FRAME_SIZE] = {};
  EXPECT_TRUE(peer.append(data, MAX_FRAME_SIZE));
  EXPECT_FALSE(peer.append(data, 1));
  peer.cancel();
  EXPECT_FALSE(peer.finish());
  EXPECT_EQ(peer.receive.size(), 0u);
}

// Cascade TCP replacement, stale-queue and malformed-header cases run
// against the production listener in test/test_serial_wifi_sessions.py.
int main(int argc, char** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
