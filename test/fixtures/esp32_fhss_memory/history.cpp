#include <initializer_list>
#include <cassert>
#include <Mesh.h>
#define private public
#include "helpers/SimpleMeshTables.h"
#undef private

int main() {
  constexpr size_t bytes = MAX_PACKET_HASHES * MAX_HASH_SIZE;
  uint8_t file[bytes + sizeof(int) + 1] = {};
  uint8_t input[bytes + 1] = {};
  uint8_t* raw = input + 1; // deliberately unaligned
  for (size_t i = 0; i < bytes; ++i) raw[i] = (i * 23 + i / 8) % 251 + 1;
  SimpleMeshTables mesh, espnow;
  for (int i = 0; i < MAX_PACKET_HASHES; ++i) mesh.storeHash(raw + i * MAX_HASH_SIZE);
  assert(mesh._next_idx == 0);
  for (int i = 0; i < MAX_PACKET_ACKS; ++i) espnow.storeAckHash(raw + i * MAX_HASH_SIZE);
  for (int cycle = 0; cycle < 3; ++cycle) {
    SimpleMeshTables udp;
    assert(!udp.hasSeenHash(raw) && !udp.hasSeenAckHash(raw));
    udp.storeAckHash(raw);
    udp.storeHash(raw);
    udp.clearAckHash(raw);
    udp.clearHash(raw);
    assert(!udp.hasSeenHash(raw) && !udp.hasSeenAckHash(raw));
    udp.storeHash(raw);
    udp.storeAckHash(raw);
  }
  for (int i = 0; i < MAX_PACKET_HASHES; ++i) {
    auto* hash = raw + i * MAX_HASH_SIZE;
    assert(mesh.hasSeenHash(hash) && !espnow.hasSeenHash(hash));
    if (i < MAX_PACKET_ACKS) assert(espnow.hasSeenAckHash(hash) && !mesh.hasSeenAckHash(hash));
  }
  uint8_t changed[MAX_HASH_SIZE];
  memcpy(changed, raw, MAX_HASH_SIZE);
  changed[MAX_HASH_SIZE - 1] ^= 1;
  assert(!mesh.hasSeenHash(changed));
  mesh.saveTo(File{file + 1, sizeof(file) - 1});
  assert(!memcmp(file + 1, raw, bytes));
  int index = 137;
  memcpy(file + 1 + bytes, &index, sizeof(index));
  espnow.restoreFrom(File{file + 1, sizeof(file) - 1});
  assert(espnow._next_idx == index && espnow.hasSeenHash(raw) && !espnow.hasSeenAckHash(raw));
  espnow.storeHash(changed);
  assert(!espnow.hasSeenHash(raw + index * MAX_HASH_SIZE));
  assert(mesh.hasSeenHash(raw + index * MAX_HASH_SIZE));
  for (int invalid : {-1, MAX_PACKET_HASHES}) {
    memcpy(file + 1 + bytes, &invalid, sizeof(invalid));
    espnow.restoreFrom(File{file + 1, sizeof(file) - 1});
    assert(espnow._next_idx == 0 && !espnow.hasSeenHash(raw));
  }
  espnow.restoreFrom(File{file + 1, bytes - 1});
  assert(espnow._next_idx == 0 && !espnow.hasSeenHash(raw));
}
