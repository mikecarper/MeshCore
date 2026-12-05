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

int main() {
  framesAndInbox();
  room();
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
