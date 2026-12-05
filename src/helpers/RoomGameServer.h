#pragma once

#include "MeshGames.h"
#include "RoomHoldem.h"
#include <string.h>

namespace mesh::games {

class RoomGameServer {
public:
  static constexpr unsigned MaxMatches = 3;
  static constexpr unsigned MaxPlayers = 4;
  static constexpr unsigned KeySize = 32;
  static constexpr unsigned DeckSize = 52;
  static constexpr uint8_t NoCard = 0xff;

private:
  static constexpr size_t ResponseHeader = 11;
  static constexpr size_t StateSize = 8 + 6 * MaxPlayers + MaxBody - 2;
  static constexpr uint32_t IdleMillis = 2 * 60 * 60 * 1000;
  static_assert(MaxPlayers == RoomHoldem::MaxPlayers);
  static_assert(RoomHoldem::SnapshotHeader + RoomHoldem::SnapshotSeat * MaxPlayers <= MaxBody - 2);

  struct Player {
    uint8_t key[KeySize];
    uint8_t cards[DeckSize];
    uint8_t count;
  };

  struct Match {
    uint32_t id, revision, last_activity;
    uint8_t game, count, turn, remaining, discard_count, state_length;
    bool started, uses_deck;
    Player players[MaxPlayers];
    uint8_t deck[DeckSize];
    uint8_t discard[DeckSize];
    uint8_t state[MaxBody - 2];
    RoomHoldem holdem;

    int seat(const uint8_t* key) const {
      for (unsigned i = 0; i < count; ++i) {
        if (memcmp(players[i].key, key, KeySize) == 0) return int(i);
      }
      return -1;
    }
  };

  Match matches[MaxMatches]{};
  uint32_t closed[8]{};
  uint8_t next_closed = 0;
  bool active = false;

  static size_t header(uint8_t* reply, Operation op, Status status,
                       uint32_t match, uint32_t revision = 0) {
    reply[0] = Version;
    reply[1] = uint8_t(op);
    reply[2] = uint8_t(status);
    put32(reply + 3, match);
    put32(reply + 7, revision);
    return ResponseHeader;
  }

  static size_t stateReply(const Match& match, unsigned requester, Operation op, uint8_t* reply) {
    const bool poker = match.game == RoomHoldem::GameId;
    size_t i = header(reply, op, Status::Ok, match.id, match.revision);
    reply[i++] = match.game;
    reply[i++] = match.started;
    reply[i++] = match.count;
    reply[i++] = poker ? match.holdem.turn() : match.turn;
    reply[i++] = match.remaining;
    reply[i++] = match.discard_count;
    reply[i++] = match.discard_count ? match.discard[match.discard_count - 1] : NoCard;
    const size_t length_index = i++;
    for (unsigned seat = 0; seat < match.count; ++seat) {
      memcpy(reply + i, match.players[seat].key, 6);
      i += 6;
    }
    if (poker) {
      const unsigned length = match.holdem.snapshot(reply + i, match.count, requester);
      reply[length_index] = length;
      return i + length;
    }
    reply[length_index] = match.state_length;
    memcpy(reply + i, match.state, match.state_length);
    return i + match.state_length;
  }

  static size_t handReply(const Match& match, unsigned seat, Operation op, uint8_t* reply) {
    const Player& player = match.players[seat];
    size_t i = header(reply, op, Status::Ok, match.id, match.revision);
    reply[i++] = player.count;
    memcpy(reply + i, player.cards, player.count);
    return i + player.count;
  }

public:
  bool enabled() const { return active; }
  void setEnabled(bool enabled) {
    if (active && !enabled) {
      for (auto& match : matches) match = {};
      memset(closed, 0, sizeof(closed));
      next_closed = 0;
    }
    active = enabled;
  }

  template<class RandomIndex>
  size_t request(const uint8_t* sender, bool can_play, uint32_t now, const Frame& frame,
                 uint8_t* reply, size_t capacity, RandomIndex random_index) {
    if (!sender || !reply || capacity < ResponseHeader) return 0;
    Match* match = nullptr;
    Match* vacant = nullptr;
    const auto error = [&](Status status) {
      return header(reply, frame.op, status, frame.match, match ? match->revision : 0);
    };
    if (!active) return error(Status::Disabled);
    for (auto& candidate : matches) {
      if (candidate.id && now - candidate.last_activity >= IdleMillis) candidate = {};
      if (candidate.id == frame.match && candidate.id) match = &candidate;
      if (!candidate.id && !vacant) vacant = &candidate;
    }

    if (frame.op == Operation::List) {
      const bool poker_only = frame.size == 1 && frame.body[0] == RoomHoldem::GameId;
      if ((!poker_only && frame.size) || capacity < ResponseHeader + 1 + MaxMatches * 7)
        return error(Status::Invalid);
      size_t i = header(reply, frame.op, Status::Ok, 0);
      const size_t count_index = i++;
      reply[count_index] = 0;
      for (const auto& candidate : matches) {
        if (!candidate.id || (poker_only && candidate.game != RoomHoldem::GameId)) continue;
        put32(reply + i, candidate.id);
        i += 4;
        reply[i++] = candidate.game;
        reply[i++] = candidate.count;
        reply[i++] = candidate.started;
        ++reply[count_index];
      }
      return i;
    }
    if (frame.op == Operation::Event) return error(Status::Invalid);
    if (frame.op == Operation::Hand || frame.op == Operation::Draw) {
      if (capacity < ResponseHeader + 1 + DeckSize) return error(Status::Invalid);
    } else if (capacity < ResponseHeader + StateSize) return error(Status::Invalid);

    if (frame.op == Operation::Create) {
      if (!can_play) return error(Status::Forbidden);
      if (frame.size != 1 || !frame.body[0] || frame.revision) return error(Status::Invalid);
      for (const uint32_t id : closed) {
        if (id == frame.match) return error(Status::Stale);
      }
      if (match) {
        if (match->seat(sender) == 0 && match->game == frame.body[0])
          return stateReply(*match, 0, frame.op, reply);
        return error(Status::Forbidden);
      }
      if (!vacant) return error(Status::Full);
      *vacant = {};
      vacant->id = frame.match;
      vacant->game = frame.body[0];
      vacant->revision = 1;
      vacant->count = 1;
      vacant->last_activity = now;
      memcpy(vacant->players[0].key, sender, KeySize);
      return stateReply(*vacant, 0, frame.op, reply);
    }
    if (!match) return error(Status::Missing);
    const int seat = match->seat(sender);
    if (seat < 0 && frame.op != Operation::Join) return error(Status::Forbidden);
    const bool poker = match->game == RoomHoldem::GameId;
    if (poker && (frame.op == Operation::Draw || frame.op == Operation::Hand))
      return error(Status::Invalid);
    if (frame.op == Operation::State || frame.op == Operation::Hand) {
      if (frame.size) return error(Status::Invalid);
      return frame.op == Operation::Hand ? handReply(*match, seat, frame.op, reply)
                                        : stateReply(*match, seat, frame.op, reply);
    }
    if (!can_play) return error(Status::Forbidden);
    if (frame.op == Operation::Join && seat >= 0 && !frame.size)
      return stateReply(*match, seat, frame.op, reply);
    if (frame.revision != match->revision || match->revision == UINT32_MAX)
      return error(Status::Stale);

    switch (frame.op) {
      case Operation::Join:
        if (frame.size || match->started) return error(Status::Invalid);
        if (match->count == MaxPlayers) return error(Status::Full);
        memcpy(match->players[match->count++].key, sender, KeySize);
        break;
      case Operation::Start: {
        if (seat != 0) return error(Status::Forbidden);
        if (poker) {
          if (frame.size || !match->holdem.start(match->count, random_index))
            return error(Status::Invalid);
          match->started = true;
          break;
        }
        if (match->started || match->count < 2 || frame.size < 1 || frame.size > 2)
          return error(Status::Invalid);
        const unsigned deal = frame.body[0];
        const unsigned discard_first = frame.size == 2 ? frame.body[1] : 0;
        if (discard_first > 1 || (discard_first && !deal)
            || deal * match->count + discard_first > DeckSize) return error(Status::Invalid);
        match->started = true;
        if (deal) {
          match->uses_deck = true;
          for (unsigned i = 0; i < DeckSize; ++i) match->deck[i] = i;
          for (unsigned i = DeckSize; i > 1; --i) {
            const unsigned j = random_index(i);
            const uint8_t card = match->deck[i - 1];
            match->deck[i - 1] = match->deck[j];
            match->deck[j] = card;
          }
          match->remaining = DeckSize;
          for (unsigned i = 0; i < deal; ++i) {
            for (unsigned player = 0; player < match->count; ++player) {
              match->players[player].cards[i] = match->deck[--match->remaining];
              ++match->players[player].count;
            }
          }
          if (discard_first) match->discard[match->discard_count++] = match->deck[--match->remaining];
        }
        break;
      }
      case Operation::Move: {
        if (poker) {
          if (!match->started) return error(Status::Invalid);
          if (seat != match->holdem.turn()) return error(Status::WrongTurn);
          if (!frame.size || frame.size != (frame.body[0] == RoomHoldem::RaiseTo ? 2 : 1)
              || !match->holdem.move(seat, frame.body[0], frame.size == 2 ? frame.body[1] : 0))
            return error(Status::Invalid);
          break;
        }
        if (seat != match->turn) return error(Status::WrongTurn);
        if (!match->started || frame.size < 2 || frame.body[0] > 3) return error(Status::Invalid);
        const bool discard_card = (frame.body[0] & 2) != 0;
        const uint8_t card = frame.body[1];
        if (discard_card && card == NoCard) return error(Status::Invalid);
        if (card != NoCard) {
          Player& player = match->players[seat];
          uint8_t* at = static_cast<uint8_t*>(memchr(player.cards, card, player.count));
          if (!at) return error(Status::Invalid);
          memmove(at, at + 1, (player.cards + --player.count) - at);
          if (discard_card) match->discard[match->discard_count++] = card;
        }
        match->state_length = frame.size - 2;
        memcpy(match->state, frame.body + 2, match->state_length);
        if (frame.body[0] & 1) match->turn = (match->turn + 1) % match->count;
        break;
      }
      case Operation::Draw: {
        if (seat != match->turn) return error(Status::WrongTurn);
        if (!match->uses_deck || frame.size > 1 || (frame.size && frame.body[0] > 1))
          return error(Status::Invalid);
        const bool from_discard = frame.size && frame.body[0] == 1;
        uint8_t& available = from_discard ? match->discard_count : match->remaining;
        if (!available) return error(Status::Full);
        Player& player = match->players[seat];
        const uint8_t* pile = from_discard ? match->discard : match->deck;
        player.cards[player.count++] = pile[--available];
        break;
      }
      case Operation::Close:
        if (seat != 0) return error(Status::Forbidden);
        if (frame.size) return error(Status::Invalid);
        closed[next_closed] = frame.match;
        next_closed = (next_closed + 1) % (sizeof(closed) / sizeof(closed[0]));
        *match = {};
        return header(reply, frame.op, Status::Ok, frame.match);
      default:
        return error(Status::Invalid);
    }
    ++match->revision;
    match->last_activity = now;
    return frame.op == Operation::Draw ? handReply(*match, seat, frame.op, reply)
                                       : stateReply(*match, seat < 0 ? match->count - 1 : seat, frame.op, reply);
  }
};

}  // namespace mesh::games
