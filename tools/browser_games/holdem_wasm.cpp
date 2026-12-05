#include "helpers/RoomHoldem.h"

extern "C" unsigned random_index(unsigned limit);

namespace {
mesh::games::RoomHoldem table;
uint8_t state[mesh::games::RoomHoldem::SnapshotHeader +
              mesh::games::RoomHoldem::SnapshotSeat * mesh::games::RoomHoldem::MaxPlayers];
}

extern "C" unsigned start(unsigned seats) {
  return table.start(seats, random_index);
}

extern "C" unsigned turn() {
  return table.turn();
}

extern "C" unsigned move(unsigned seat, unsigned action, unsigned chips) {
  return table.move(seat, action, chips);
}

extern "C" const uint8_t* snapshot(unsigned seats, unsigned seat) {
  table.snapshot(state, seats, seat);
  return state;
}
