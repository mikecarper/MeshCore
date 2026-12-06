#!/usr/bin/env python3
"""Exercise the firmware game frames, private inbox and room state machine."""

from pathlib import Path
import os
import subprocess
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[1]

SOURCE = r"""
#include <assert.h>
#include <helpers/RoomGameServer.h>
#include <initializer_list>
#include <random>
#include <vector>

using namespace mesh::games;

static std::vector<uint8_t> frame(Operation operation, uint32_t match, uint32_t revision,
                                  std::initializer_list<uint8_t> body = {}) {
  std::vector<uint8_t> data{Version, uint8_t(operation), uint8_t(body.size())};
  data.resize(HeaderSize);
  put32(data.data() + 3, match);
  put32(data.data() + 7, revision);
  data.insert(data.end(), body);
  return data;
}

static void framesAndInbox() {
  auto move = frame(Operation::Event, 42, 7, {1, 2});
  Frame parsed;
  assert(decode(move.data(), move.size(), parsed) && parsed.revision == 7 && parsed.size == 2);
  auto padded = move;
  padded.resize(move.size() + 15);
  assert(decode(padded.data(), padded.size(), parsed, true));
  assert(!decode(padded.data(), padded.size(), parsed));
  padded.back() = 1;
  assert(!decode(padded.data(), padded.size(), parsed, true));
  std::vector<uint8_t> group{4, '#', 'p', 'n', 'w'};
  group.insert(group.end(), move.begin(), move.end());
  assert(decodeChannel(group.data(), group.size(), parsed));
  assert(!decodeChannel(move.data(), move.size(), parsed));
  group[2] = '*';
  assert(!decodeChannel(group.data(), group.size(), parsed));
  group[2] = 'p';
  assert(!decodeChannel(group.data(), group.size() - 1, parsed));

  auto other = group;
  put32(other.data() + 5 + 3, 99);
  put32(other.data() + 5 + 7, 2);
  assert(decodeChannel(other.data(), other.size(), parsed) && parsed.match == 99);
  auto different = group;
  put32(different.data() + 5 + 3, 123);
  different[5 + HeaderSize] = 2;
  assert(decodeChannel(different.data(), different.size(), parsed) && parsed.body[0] == 2);
  Inbox inbox;
  uint8_t sender[32] = {5};
  const uint8_t channel = 1;
  assert(inbox.push(false, sender, sizeof(sender), move.data(), move.size()));
  uint8_t reply[128];
  assert(inbox.peek(reply) == 34 + move.size());
  assert(reply[0] == InboxEvent && reply[1] == 0 && reply[2] == 5);
  inbox.pop();
  assert(inbox.push(true, &channel, 1, group.data(), group.size()));
  assert(inbox.push(true, &channel, 1, other.data(), other.size()));
  assert(inbox.push(true, &channel, 1, different.data(), different.size()));
  put32(group.data() + 5 + 7, 8);
  assert(inbox.push(true, &channel, 1, group.data(), group.size()));
  assert(!inbox.push(true, &channel, 1, group.data(), group.size()));
  const uint32_t matches[] = {42, 99, 123, 42};
  const uint32_t revisions[] = {7, 2, 7, 8};
  const uint8_t games[] = {1, 1, 2, 1};
  for (unsigned i = 0; i < 4; ++i) {
    size_t size = inbox.peek(reply);
    assert(size == 3 + group.size() && reply[1] == 1 && reply[2] == channel);
    assert(decodeChannel(reply + 3, size - 3, parsed));
    assert(parsed.match == matches[i] && parsed.revision == revisions[i] && parsed.body[0] == games[i]);
    inbox.pop();
  }
  assert(inbox.push(true, &channel, 1, group.data(), group.size()));
  inbox.clear();
  assert(inbox.peek(reply) == 0);
  Inbox<2> compact_inbox;
  assert(compact_inbox.push(true, &channel, 1, group.data(), group.size()));
  assert(compact_inbox.push(false, sender, sizeof(sender), move.data(), move.size()));
  assert(!compact_inbox.push(true, &channel, 1, group.data(), group.size()));
  assert(compact_inbox.peek(reply) == 3 + group.size());
  compact_inbox.pop();
  assert(compact_inbox.peek(reply) == 34 + move.size());
}

static void kingsCornerRoom() {
  RoomGameServer room;
  room.setEnabled(true);
  uint8_t keys[3][32] = {{1}, {2}, {3}};
  constexpr uint32_t match = 77;
  uint8_t reply[100];
  const auto send = [&](unsigned seat, Operation op, uint32_t revision,
                        std::initializer_list<uint8_t> body = {}, Status expected = Status::Ok) {
    const auto data = frame(op, op == Operation::List ? 0 : match, revision, body);
    Frame decoded;
    assert(decode(data.data(), data.size(), decoded));
    const size_t length = room.request(keys[seat], true, 1, decoded, reply, sizeof(reply),
        [](unsigned limit) { return limit - 1; });
    assert(length >= 11 && reply[2] == uint8_t(expected));
    return get32(reply + 7);
  };
  const uint8_t game = RoomGameServer::KingsCornerGame;
  assert(send(0, Operation::Create, 0, {game}) == 1);
  send(1, Operation::List, 0, {game});
  assert(reply[11] == 1 && reply[16] == game);
  assert(send(1, Operation::Join, 1) == 2);
  assert(send(0, Operation::Start, 2) == 3);
  constexpr unsigned piles = 31, counts = piles + 17, seat = counts + 2, bitmap = seat + 1;
  assert(reply[14] == 1 && reply[15] == 33 && reply[18] == 27);
  assert(reply[counts] == 7 && reply[counts + 1] == 8 && reply[seat] == 0);
  const auto has = [&](unsigned card) { return (reply[bitmap + card / 8] & (1u << (card % 8))) != 0; };
  assert(has(51) && !has(50));
  send(1, Operation::State, 0);
  assert(reply[seat] == 1 && has(50) && !has(51));
  send(2, Operation::State, 0, {}, Status::Forbidden);
  send(0, Operation::Move, 3, {2}, Status::WrongTurn);
  send(1, Operation::Draw, 3, {}, Status::Invalid);
  send(1, Operation::Move, 3, {0, 48, 4}, Status::Invalid);  // Jack cannot open the corner.
  assert(send(1, Operation::Move, 3, {0, 50, 4}) == 4);
  assert(send(1, Operation::Move, 4, {0, 48, 1}) == 5);  // Black jack on red queen.
  assert(send(1, Operation::Move, 5, {1, 1, 4}) == 6);  // Move both onto the black king.
  assert(reply[piles + 2] == 255 && reply[piles + 8] == 48 && reply[piles + 9] == 50);
  assert(reply[counts + 1] == 6 && !has(48));
  send(1, Operation::Move, 6, {0, 51, 1}, Status::Invalid);  // Other player's card.
  assert(send(1, Operation::Move, 6, {2}) == 7);
  send(1, Operation::Move, 6, {2}, Status::Stale);
  send(0, Operation::State, 0);
  assert(reply[14] == 0 && reply[15] == 32 && has(32) && has(51));
  for (uint32_t revision = 7; revision < 41; ++revision)
    assert(send((revision - 7) % 2, Operation::Move, revision, {2}) == revision + 1);
  assert(reply[14] == 255 && reply[15] == 0 && reply[piles + 16] == 254);
}

static void room() {
  RoomGameServer room;
  uint8_t players[3][32] = {{11}, {22}, {33}};
  uint32_t now = 10;
  const auto send = [&](unsigned seat, const std::vector<uint8_t>& data, Status expected,
                        bool permitted = true, size_t capacity = 100) {
    Frame decoded;
    assert(decode(data.data(), data.size(), decoded));
    std::vector<uint8_t> buffer(capacity + 2, 0xcd);
    const size_t length = room.request(players[seat], permitted, now, decoded,
        buffer.data() + 1, capacity, [](unsigned limit) { return limit - 1; });
    assert(length >= 11 && length <= capacity && buffer.front() == 0xcd && buffer.back() == 0xcd);
    assert(buffer[3] == uint8_t(expected));
    return std::vector<uint8_t>(buffer.begin() + 1, buffer.begin() + 1 + length);
  };
  const auto create = frame(Operation::Create, 42, 0, {1});
  send(0, create, Status::Disabled);
  room.setEnabled(true);
  send(0, create, Status::Forbidden, false);
  send(0, create, Status::Invalid, true, 12);
  auto state = send(0, create, Status::Ok);
  assert(get32(state.data() + 7) == 1);
  state = send(0, create, Status::Ok);
  assert(get32(state.data() + 7) == 1);
  assert(send(2, frame(Operation::List, 0, 0), Status::Ok, false)[11] == 1);
  send(2, frame(Operation::Create, 99, 0, {2}), Status::Ok);
  assert(send(2, frame(Operation::List, 0, 0), Status::Ok, false)[11] == 2);
  send(1, frame(Operation::Join, 42, 1), Status::Ok);
  send(1, frame(Operation::Start, 42, 2, {7}), Status::Forbidden);
  state = send(0, frame(Operation::Start, 42, 2, {7, 1}), Status::Ok);
  assert(state.size() == 31 && state[12] == 1 && state[13] == 2 && state[15] == 37);
  assert(state[16] == 1 && state[17] < RoomGameServer::DeckSize);
  auto hand0 = send(0, frame(Operation::Hand, 42, 0), Status::Ok);
  auto hand1 = send(1, frame(Operation::Hand, 42, 0), Status::Ok);
  assert(hand0[11] == 7 && hand1[11] == 7 && hand0[12] != hand1[12]);
  send(2, frame(Operation::Hand, 42, 0), Status::Forbidden);
  send(1, frame(Operation::Draw, 42, 3), Status::WrongTurn);
  auto drawn = send(0, frame(Operation::Draw, 42, 3), Status::Ok);
  assert(drawn[11] == 8 && get32(drawn.data() + 7) == 4);
  send(0, frame(Operation::Draw, 42, 3), Status::Stale);
  send(0, frame(Operation::Move, 42, 4, {1, hand1[12]}), Status::Invalid);
  const uint8_t discarded = hand0[12];
  auto move = frame(Operation::Move, 42, 4, {3, discarded, 12, 34});
  state = send(0, move, Status::Ok);
  assert(state[14] == 1 && state[16] == 2 && state[17] == discarded);
  assert(state[18] == 2 && state[31] == 12 && state[32] == 34);
  const auto later = send(2, frame(Operation::State, 99, 0), Status::Ok);
  assert(get32(later.data() + 7) == 1 && later[11] == 2 && later[12] == 0);
  send(0, move, Status::Stale);
  hand0 = send(0, frame(Operation::Hand, 42, 0), Status::Ok);
  assert(hand0[11] == 7);
  send(0, frame(Operation::Move, 42, 5, {1, 0xff}), Status::WrongTurn);
  hand1 = send(1, frame(Operation::Draw, 42, 5, {1}), Status::Ok);
  assert(hand1[11] == 8 && hand1.back() == discarded);
  send(1, frame(Operation::Close, 42, 6), Status::Forbidden);
  send(0, frame(Operation::Close, 42, 6), Status::Ok);
  send(0, create, Status::Stale);
  send(0, frame(Operation::Create, 43, 0, {1}), Status::Ok);
  now += 2 * 60 * 60 * 1000;
  send(0, frame(Operation::State, 43, 0), Status::Missing);
  send(0, frame(Operation::Create, 44, 0, {1}), Status::Ok);
  room.setEnabled(false);
  room.setEnabled(true);
  assert(send(0, frame(Operation::List, 0, 0), Status::Ok)[11] == 0);
}

static void holdemRoom() {
  RoomGameServer room;
  room.setEnabled(true);
  uint8_t keys[4][32] = {{11}, {22}, {33}, {44}};
  const auto send = [&](unsigned seat, Operation op, uint32_t id, uint32_t revision,
                        std::initializer_list<uint8_t> body, Status status = Status::Ok) {
    const auto message = frame(op, id, revision, body);
    Frame decoded;
    assert(decode(message.data(), message.size(), decoded));
    uint8_t out[100];
    const size_t size = room.request(keys[seat], true, 0, decoded, out, sizeof(out),
                                     [](unsigned limit) { return limit - 1; });
    assert(size >= 11 && out[2] == uint8_t(status));
    return std::vector<uint8_t>(out, out + size);
  };
  constexpr auto poker = RoomHoldem::GameId;
  constexpr auto hidden = RoomHoldem::NoCard;
  send(0, Operation::Create, 10, 0, {poker});
  send(0, Operation::Create, 20, 0, {poker});
  send(0, Operation::Create, 21, 0, {3});
  assert(send(1, Operation::List, 0, 0, {poker})[11] == 2);
  send(1, Operation::Join, 10, 1, {});
  send(2, Operation::State, 10, 0, {}, Status::Forbidden);
  send(1, Operation::Start, 10, 2, {}, Status::Forbidden);
  auto first = send(0, Operation::Start, 10, 2, {});
  auto second = send(1, Operation::State, 10, 0, {});
  assert(first[14] == 0 && first[18] == 26);
  constexpr unsigned data = 19 + 2 * 6;
  assert(first[data] == RoomHoldem::Preflop && first[data + 5] == hidden);
  assert(first[data + 13] == 0 && second[data + 13] == 1);
  assert(first[data + 14] == 50 && first[data + 15] == 48);
  assert(second[data + 14] == 51 && second[data + 15] == 49);
  for (unsigned seat = 0; seat < 2; ++seat) {
    for (unsigned card = 0; card < 2; ++card) {
      assert(first[data + 19 + seat * 5 + card] == hidden);
      assert(second[data + 19 + seat * 5 + card] == hidden);
    }
  }
  send(0, Operation::Hand, 10, 0, {}, Status::Invalid);
  send(0, Operation::Draw, 10, 3, {}, Status::Invalid);
  send(1, Operation::Move, 10, 3, {1}, Status::WrongTurn);
  send(0, Operation::Move, 10, 3, {2, 3}, Status::Invalid);
  send(0, Operation::Move, 10, 3, {1});
  send(0, Operation::Move, 10, 3, {1}, Status::Stale);
  first = send(1, Operation::Move, 10, 4, {1});
  assert(first[data] == RoomHoldem::Flop && first[14] == 1);
  assert(first[data + 7] < 52 && first[data + 8] == hidden);
  first = send(1, Operation::Move, 10, 5, {0});
  assert(first[data] == RoomHoldem::Complete && first[data + 4] == 0);
  assert(first[data + 16] == 52 && first[data + 21] == 48);
  first = send(0, Operation::Start, 10, 6, {});
  assert(first[data + 1] == 1 && first[14] == 1);
  assert(send(0, Operation::State, 20, 0, {})[25] == RoomHoldem::Lobby);
}

static void holdemSidePots() {
  RoomHoldem table;
  // Three players check down a hand to give the dealer 54 chips. The two
  // blind seats carry 48 each into the next hand. Player 2 wins the main
  // pot on that hand, while player 0 wins the side pot.
  const auto start = [&](std::initializer_list<uint8_t> cards) {
    std::vector<uint8_t> targets(cards);
    uint8_t deck[52];
    for (unsigned i = 0; i < 52; ++i) deck[i] = i;
    assert(table.start(3, [&](unsigned limit) {
      const unsigned at = 52 - limit;
      unsigned index = limit - 1;
      if (at < targets.size()) {
        for (index = 0; index < limit && deck[index] != targets[at]; ++index) {}
        assert(index < limit);
      }
      std::swap(deck[index], deck[limit - 1]);
      return index;
    }));
  };
  uint8_t state[RoomHoldem::SnapshotHeader + 3 * RoomHoldem::SnapshotSeat];
  start({10, 8, 12, 23, 21, 25, 51, 2, 17, 32, 50, 20, 49, 42});
  while (table.turn() != RoomHoldem::NoCard)
    assert(table.move(table.turn(), RoomHoldem::CheckCall, 0));
  table.snapshot(state, 3, 0);
  assert(state[16] == 54 && state[21] == 48 && state[26] == 48);
  // The button moves to seat 1. Seat 2 has aces, seat 0 kings, seat 1 queens.
  start({12, 11, 10, 25, 24, 23, 51, 2, 17, 32, 50, 20, 49, 42});
  assert(table.turn() == 1 && table.move(1, RoomHoldem::CheckCall, 0));
  assert(table.turn() == 2 && table.move(2, RoomHoldem::RaiseTo, 47));
  assert(table.turn() == 0 && table.move(0, RoomHoldem::RaiseTo, 54));
  assert(table.turn() == 1 && table.move(1, RoomHoldem::CheckCall, 0));
  assert(table.turn() == 2 && table.move(2, RoomHoldem::CheckCall, 0));
  table.snapshot(state, 3, 1);
  assert(state[0] == RoomHoldem::Complete && state[4] == 7 && state[9] < 52 && state[10] == 0);
  assert(state[16] == 6 && state[21] == 0 && state[26] == 144);

  RoomHoldem shortRaise;
  const auto ordered = [](unsigned limit) { return limit - 1; };
  assert(shortRaise.start(3, ordered));
  assert(shortRaise.move(0, RoomHoldem::RaiseTo, 25));
  assert(shortRaise.move(1, RoomHoldem::CheckCall, 0));
  assert(shortRaise.move(2, RoomHoldem::Fold, 0));
  assert(shortRaise.move(1, RoomHoldem::Fold, 0));
  assert(shortRaise.start(3, ordered));
  assert(shortRaise.move(1, RoomHoldem::CheckCall, 0));
  assert(shortRaise.move(2, RoomHoldem::RaiseTo, 22));
  assert(shortRaise.move(0, RoomHoldem::CheckCall, 0));
  assert(shortRaise.move(1, RoomHoldem::RaiseTo, 25));
  shortRaise.snapshot(state, 3, 2);
  assert(shortRaise.turn() == 2 && state[11] == 25 && state[12] == 0);
  assert(!shortRaise.move(2, RoomHoldem::RaiseTo, 48));
  assert(shortRaise.move(2, RoomHoldem::CheckCall, 0));

  // Folds, short all-ins and splits must always conserve the table's chips.
  std::mt19937 random(7);
  for (unsigned game = 0; game < 300; ++game) {
    RoomHoldem randomTable;
    const unsigned count = 2 + random() % 3;
    uint8_t snapshot[RoomHoldem::SnapshotHeader + 4 * RoomHoldem::SnapshotSeat];
    for (unsigned hand = 0; hand < 10; ++hand) {
      if (!randomTable.start(count, [&](unsigned limit) { return random() % limit; })) break;
      unsigned moves = 0;
      while (randomTable.turn() != RoomHoldem::NoCard) {
        assert(++moves <= 100);
        const unsigned seat = randomTable.turn();
        randomTable.snapshot(snapshot, count, seat);
        const unsigned minRaise = snapshot[12];
        const unsigned choice = random() % 10;
        if (choice == 0) assert(randomTable.move(seat, RoomHoldem::Fold, 0));
        else if (choice > 5 && minRaise)
          assert(randomTable.move(seat, RoomHoldem::RaiseTo, minRaise));
        else assert(randomTable.move(seat, RoomHoldem::CheckCall, 0));
      }
      randomTable.snapshot(snapshot, count, 0);
      unsigned sum = 0;
      for (unsigned seat = 0; seat < count; ++seat) sum += snapshot[16 + 5 * seat];
      assert(sum == count * RoomHoldem::BuyIn);
    }
  }
}

static void reuseRoomMatchStorage() {
  RoomGameServer server;
  server.setEnabled(true);
  uint8_t owner[32]{1}, visitor[32]{2}, reply[160]{};
  uint32_t match = 1;
  for (uint8_t game : {RoomHoldem::GameId, RoomGameServer::KingsCornerGame,
                       RoomHoldem::GameId, RoomGameServer::KingsCornerGame}) {
    uint32_t revision = 0;
    const auto send = [&](const uint8_t* sender, Operation operation,
                          const uint8_t* body = nullptr, uint8_t size = 0) {
      const Frame request{operation, match, revision, body, size};
      assert(server.request(sender, true, match, request, reply, sizeof(reply),
                            [](unsigned limit) { return limit - 1; }) >= 11);
      assert(reply[2] == uint8_t(Status::Ok));
      revision = get32(reply + 7);
    };
    send(owner, Operation::Create, &game, 1);
    send(visitor, Operation::Join);
    send(owner, Operation::Start);
    send(owner, Operation::Close);
    ++match;
  }
}

int main() {
  framesAndInbox();
  room();
  holdemRoom();
  holdemSidePots();
  kingsCornerRoom();
  reuseRoomMatchStorage();
}
"""


class MeshGamesTest(unittest.TestCase):
    def test_firmware_transport_and_room(self):
        with tempfile.TemporaryDirectory() as temp:
            source = Path(temp) / "mesh_games.cpp"
            executable = Path(temp) / "mesh_games"
            source.write_text(SOURCE, encoding="ascii")
            subprocess.run(
                [os.environ.get("CXX", "g++"), "-std=c++17", "-Wall", "-Wextra", "-Werror",
                 "-I", str(ROOT / "src"), str(source), "-o", str(executable)], check=True
            )
            subprocess.run([str(executable)], check=True)


if __name__ == "__main__":
    unittest.main()
