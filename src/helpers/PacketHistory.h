#pragma once

#include <stdint.h>
#include <string.h>
#include <MeshCore.h>

#define MAX_PACKET_HASHES  (128+32)
#ifndef MAX_PACKET_ACKS
  #define MAX_PACKET_ACKS  64
#endif
#if MAX_PACKET_ACKS < 1
  #error "MAX_PACKET_ACKS must be at least 1"
#endif

#ifndef MESH_PACKET_HISTORY_IRAM
#define MESH_PACKET_HISTORY_IRAM 0
#endif
#if MESH_PACKET_HISTORY_IRAM
#include "FloodAdvertIramPolicy.h"
#if !FLOOD_ADVERT_IRAM_WORD_STORAGE
#error "IRAM packet history requires the qualified classic ESP32 Full word bank"
#endif
#endif

namespace mesh {

// The first part is the persisted packet ring. The ACK ring is transient.
// Each radio and bridge needs its own independent duplicate history.
class PacketHistory {
  static constexpr size_t Count = MAX_PACKET_HASHES + MAX_PACKET_ACKS;
#if MESH_PACKET_HISTORY_IRAM
  static_assert(MAX_HASH_SIZE % sizeof(uint32_t) == 0, "History requires whole words");
  static constexpr size_t Words = MAX_HASH_SIZE / sizeof(uint32_t);
  static constexpr size_t ChunkSize = 16;
  static_assert(MAX_PACKET_HASHES % ChunkSize == 0, "History file requires complete chunks");
  using Bank = volatile uint32_t[Count][Words];
  Bank* bank;

  // Input hashes can be unaligned. Never pass IRAM to a byte-oriented API.
  static uint32_t wordAt(const uint8_t* hash, size_t i) {
    uint32_t value;
    memcpy(&value, hash + i * sizeof(value), sizeof(value));
    return value;
  }
#else
  uint8_t hashes[Count][MAX_HASH_SIZE];
#endif

public:
#if MESH_PACKET_HISTORY_IRAM
  PacketHistory();
  ~PacketHistory();
  PacketHistory(const PacketHistory&) = delete;
  PacketHistory& operator=(const PacketHistory&) = delete;
#else
  PacketHistory() { clear(); }
#endif

  void clear() {
#if MESH_PACKET_HISTORY_IRAM
    for (auto& hash : *bank) {
      for (auto& word : hash) word = 0;
    }
#else
    memset(hashes, 0, sizeof(hashes));
#endif
  }

  bool matches(size_t slot, const uint8_t* hash) const {
#if MESH_PACKET_HISTORY_IRAM
    for (size_t i = 0; i < Words; ++i) {
      if ((*bank)[slot][i] != wordAt(hash, i)) return false;
    }
    return true;
#else
    return memcmp(hashes[slot], hash, MAX_HASH_SIZE) == 0;
#endif
  }

  void put(size_t slot, const uint8_t* hash) {
#if MESH_PACKET_HISTORY_IRAM
    for (size_t i = 0; i < Words; ++i) (*bank)[slot][i] = wordAt(hash, i);
#else
    memcpy(hashes[slot], hash, MAX_HASH_SIZE);
#endif
  }

  template<class File>
  bool readPackets(File& file) {
#if MESH_PACKET_HISTORY_IRAM
    uint8_t chunk[ChunkSize][MAX_HASH_SIZE];
    for (size_t base = 0; base < MAX_PACKET_HASHES; base += ChunkSize) {
      if (file.read(reinterpret_cast<uint8_t*>(chunk), sizeof(chunk)) != sizeof(chunk)) return false;
      for (size_t j = 0; j < ChunkSize; ++j) put(base + j, chunk[j]);
    }
    return true;
#else
    constexpr size_t bytes = MAX_PACKET_HASHES * MAX_HASH_SIZE;
    return file.read(reinterpret_cast<uint8_t*>(hashes), bytes) == bytes;
#endif
  }

  template<class File>
  bool writePackets(File& file) const {
#if MESH_PACKET_HISTORY_IRAM
    uint32_t chunk[ChunkSize][Words];
    for (size_t base = 0; base < MAX_PACKET_HASHES; base += ChunkSize) {
      for (size_t j = 0; j < ChunkSize; ++j) {
        for (size_t i = 0; i < Words; ++i) chunk[j][i] = (*bank)[base + j][i];
      }
      if (file.write(reinterpret_cast<const uint8_t*>(chunk), sizeof(chunk)) != sizeof(chunk)) return false;
    }
    return true;
#else
    constexpr size_t bytes = MAX_PACKET_HASHES * MAX_HASH_SIZE;
    return file.write(reinterpret_cast<const uint8_t*>(hashes), bytes) == bytes;
#endif
  }
};

}  // namespace mesh
