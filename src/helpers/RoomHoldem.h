#pragma once

#include <stdint.h>

namespace mesh::games {

class RoomHoldem {
public:
  static constexpr uint8_t GameId = 20;
  static constexpr unsigned MaxPlayers = 4;
  static constexpr uint8_t NoCard = 0xff;
  static constexpr unsigned BuyIn = 50;
  static constexpr unsigned BigBlind = 2;
  static constexpr unsigned SnapshotHeader = 16;
  static constexpr unsigned SnapshotSeat = 5;

  enum Phase : uint8_t { Lobby, Preflop, Flop, Turn, River, Complete };
  enum Action : uint8_t { Fold, CheckCall, RaiseTo };

private:
  struct Player {
    uint8_t stack, street, committed, acted_at, award;
    uint8_t cards[2];
  };

  Player players[MaxPlayers]{};
  uint8_t deck[52]{};
  uint8_t board[5]{};
  uint8_t remaining = 0, visible = 0, button = NoCard, actor = NoCard;
  uint8_t dealt = 0, folded = 0, showdown = 0, waiting = 0, acted = 0;
  uint8_t price = 0, raise_step = BigBlind;
  Phase phase = Lobby;

  static uint8_t seatBit(unsigned seat) { return uint8_t(1u << seat); }
  static bool multiple(unsigned mask) { return (mask & (mask - 1)) != 0; }
  static uint8_t next(unsigned seat, unsigned mask) {
    for (unsigned i = 1; i <= MaxPlayers; ++i) {
      const unsigned candidate = (seat + i) % MaxPlayers;
      if (mask & seatBit(candidate)) return candidate;
    }
    return NoCard;
  }

  uint8_t live() const { return dealt & ~folded; }
  uint8_t actionable() const {
    uint8_t mask = live();
    for (unsigned i = 0; i < MaxPlayers; ++i) {
      if (!players[i].stack) mask &= ~seatBit(i);
    }
    return mask;
  }

  unsigned pot() const {
    unsigned total = 0;
    for (const auto& player : players) total += player.committed;
    return total;
  }

  void commit(unsigned seat, unsigned amount) {
    auto& player = players[seat];
    if (amount > player.stack) amount = player.stack;
    player.stack -= amount;
    player.street += amount;
    player.committed += amount;
  }

  unsigned minimumRaise(unsigned seat) const {
    if (seat != actor || !multiple(actionable())) return 0;
    const auto& player = players[seat];
    if ((acted & seatBit(seat)) && price - player.acted_at < raise_step) return 0;
    const unsigned all_in = player.street + player.stack;
    if (all_in <= price) return 0;
    const unsigned full_raise = price + raise_step;
    return all_in < full_raise ? all_in : full_raise;
  }

  static uint32_t scoreFive(const uint8_t* cards) {
    unsigned counts[15]{}, rank_mask = 0;
    const unsigned suit = cards[0] / 13;
    bool flush = true;
    for (unsigned i = 0; i < 5; ++i) {
      const unsigned rank = cards[i] % 13 + 2;
      ++counts[rank];
      rank_mask |= 1u << rank;
      flush &= cards[i] / 13 == suit;
    }
    if (rank_mask & (1u << 14)) rank_mask |= 1u << 1;
    unsigned straight = 0;
    for (unsigned high = 14; high >= 5; --high) {
      if (((rank_mask >> (high - 4)) & 31u) == 31u) {
        straight = high;
        break;
      }
    }
    unsigned four = 0, three = 0, pairs[2]{}, pair_count = 0, singles = 0;
    for (unsigned rank = 14; rank >= 2; --rank) {
      switch (counts[rank]) {
        case 4: four = rank; break;
        case 3: three = rank; break;
        case 2: pairs[pair_count++] = rank; break;
        case 1: singles = (singles << 4) | rank; break;
      }
    }
    if (straight && flush) return (8u << 20) | straight;
    if (four) return (7u << 20) | (four << 4) | singles;
    if (three && pair_count) return (6u << 20) | (three << 4) | pairs[0];
    if (flush) return (5u << 20) | singles;
    if (straight) return (4u << 20) | straight;
    if (three) return (3u << 20) | (three << 8) | singles;
    if (pair_count == 2) return (2u << 20) | (pairs[0] << 8) | (pairs[1] << 4) | singles;
    if (pair_count) return (1u << 20) | (pairs[0] << 12) | singles;
    return singles;
  }

  uint32_t handScore(unsigned seat) const {
    const auto& player = players[seat];
    const uint8_t cards[] = {player.cards[0], player.cards[1], board[0], board[1],
                             board[2], board[3], board[4]};
    uint32_t best = 0;
    for (unsigned first = 0; first < 6; ++first) {
      for (unsigned second = first + 1; second < 7; ++second) {
        uint8_t five[5];
        unsigned at = 0;
        for (unsigned i = 0; i < 7; ++i) {
          if (i != first && i != second) five[at++] = cards[i];
        }
        const uint32_t score = scoreFive(five);
        if (score > best) best = score;
      }
    }
    return best;
  }

  void settle(bool contested) {
    uint32_t scores[MaxPlayers]{};
    if (contested) {
      showdown = live();
      for (unsigned i = 0; i < MaxPlayers; ++i) {
        if (showdown & seatBit(i)) scores[i] = handScore(i);
      }
    }
    unsigned floor = 0;
    while (true) {
      unsigned ceiling = MaxPlayers * BuyIn + 1;
      unsigned contributors = 0, eligible = 0;
      for (unsigned i = 0; i < MaxPlayers; ++i) {
        const unsigned amount = players[i].committed;
        if (amount <= floor) continue;
        if (amount < ceiling) ceiling = amount;
        contributors |= seatBit(i);
        if (live() & seatBit(i)) eligible |= seatBit(i);
      }
      if (!contributors) break;
      unsigned winners = contributors, best = 0;
      if (multiple(contributors)) {
        // A matched layer can contain folded contributions. An unmatched
        // layer returns to its contributor.
        winners = eligible ? eligible : live();
        for (unsigned i = 0; i < MaxPlayers; ++i) {
          if ((winners & seatBit(i)) && scores[i] > best) best = scores[i];
        }
        for (unsigned i = 0; i < MaxPlayers; ++i) {
          if (scores[i] < best) winners &= ~seatBit(i);
        }
      }
      unsigned chips = 0, count = 0;
      for (unsigned i = 0; i < MaxPlayers; ++i) {
        if (contributors & seatBit(i)) chips += ceiling - floor;
        if (winners & seatBit(i)) ++count;
      }
      unsigned odd = chips % count;
      unsigned winner = button;
      for (unsigned i = 0; i < count; ++i) {
        winner = next(winner, winners);
        auto& player = players[winner];
        const unsigned award = chips / count + (odd ? 1 : 0);
        if (odd) --odd;
        player.stack += award;
        player.award += award;
      }
      floor = ceiling;
    }
    phase = Complete;
    actor = NoCard;
    waiting = price = 0;
    for (auto& player : players) player.committed = player.street = 0;
  }

  void advance(unsigned last) {
    if (!multiple(live())) {
      settle(false);
      return;
    }
    while (true) {
      const uint8_t ready = actionable();
      waiting &= ready;
      if (ready && !multiple(ready)) {
        const unsigned only = next(button, ready);
        unsigned opposing = 0;
        for (unsigned i = 0; i < MaxPlayers; ++i) {
          if (i != only && (live() & seatBit(i)) && players[i].street > opposing)
            opposing = players[i].street;
        }
        price = opposing;
        waiting = players[only].street < price ? ready : 0;
      }
      if (waiting) {
        actor = next(last, waiting);
        return;
      }
      if (phase == River) {
        settle(true);
        return;
      }
      phase = Phase(phase + 1);
      --remaining;  // Burn a card before each community-card reveal.
      const unsigned reveal = phase == Flop ? 3 : 1;
      for (unsigned i = 0; i < reveal; ++i) board[visible++] = deck[--remaining];
      for (auto& player : players) player.street = 0;
      price = acted = 0;
      raise_step = BigBlind;
      waiting = ready;
      last = button;
    }
  }

public:
  uint8_t turn() const { return actor; }

  template<class RandomIndex>
  bool start(unsigned count, RandomIndex random_index) {
    if ((phase != Lobby && phase != Complete) || count < 2 || count > MaxPlayers) return false;
    uint8_t funded = 0;
    for (unsigned i = 0; i < count; ++i) {
      if (phase == Lobby || players[i].stack) funded |= seatBit(i);
    }
    if (!multiple(funded)) return false;
    for (unsigned i = 0; i < count; ++i) {
      if (phase == Lobby) players[i].stack = BuyIn;
      players[i].award = 0;
    }
    dealt = funded;
    folded = showdown = visible = acted = 0;
    button = next(button == NoCard ? MaxPlayers - 1 : button, dealt);
    for (unsigned i = 0; i < sizeof(deck); ++i) deck[i] = i;
    for (unsigned i = sizeof(deck); i > 1; --i) {
      const unsigned j = random_index(i);
      const uint8_t card = deck[i - 1];
      deck[i - 1] = deck[j];
      deck[j] = card;
    }
    remaining = sizeof(deck);
    for (unsigned card = 0; card < 2; ++card) {
      unsigned seat = next(button, dealt);
      do {
        players[seat].cards[card] = deck[--remaining];
        seat = next(seat, dealt);
      } while (seat != next(button, dealt));
    }
    const bool heads_up = !multiple(dealt & ~seatBit(button));
    const unsigned small = heads_up ? button : next(button, dealt);
    const unsigned big = next(small, dealt);
    commit(small, BigBlind / 2);
    commit(big, BigBlind);
    phase = Preflop;
    price = raise_step = BigBlind;
    waiting = actionable();
    advance(big);
    return true;
  }

  bool move(unsigned seat, unsigned action, unsigned amount) {
    if (seat >= MaxPlayers || seat != actor) return false;
    auto& player = players[seat];
    switch (action) {
      case Fold: folded |= seatBit(seat); break;
      case CheckCall: commit(seat, price - player.street); break;
      case RaiseTo: {
        const unsigned minimum = minimumRaise(seat);
        if (!minimum || amount < minimum || amount > unsigned(player.street + player.stack))
          return false;
        if (amount - price >= raise_step) raise_step = amount - price;
        price = amount;
        commit(seat, amount - player.street);
        const uint8_t ready = actionable();
        for (unsigned i = 0; i < MaxPlayers; ++i) {
          if ((ready & seatBit(i)) && players[i].street < price) waiting |= seatBit(i);
        }
        break;
      }
      default: return false;
    }
    acted |= seatBit(seat);
    player.acted_at = price;
    waiting &= ~seatBit(seat);
    advance(seat);
    return true;
  }

  unsigned snapshot(uint8_t* out, unsigned count, unsigned seat) const {
    unsigned at = 0;
    out[at++] = phase;
    out[at++] = button;
    out[at++] = dealt;
    out[at++] = folded;
    out[at++] = showdown;
    for (unsigned i = 0; i < 5; ++i) out[at++] = i < visible ? board[i] : NoCard;
    out[at++] = pot();
    out[at++] = price;
    out[at++] = minimumRaise(seat);
    out[at++] = seat;
    for (unsigned i = 0; i < 2; ++i)
      out[at++] = (dealt & seatBit(seat)) ? players[seat].cards[i] : NoCard;
    for (unsigned i = 0; i < count; ++i) {
      const auto& player = players[i];
      out[at++] = phase == Lobby ? BuyIn : player.stack;
      out[at++] = player.street;
      out[at++] = player.award;
      for (unsigned card = 0; card < 2; ++card)
        out[at++] = (showdown & seatBit(i)) ? player.cards[card] : NoCard;
    }
    return at;
  }
};

}  // namespace mesh::games
