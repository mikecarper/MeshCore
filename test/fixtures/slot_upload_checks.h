#pragma once
#include <algorithm>
#include <cassert>
#include <memory>
#include <vector>
#include <SHA256.h>
#include "OtaStore.h"

template<class Store>
void checkSlotUpload(Store& store, const mesh::ota::OtaBootSlot slots[2], const std::vector<uint8_t>& image) {
  using namespace mesh::ota;
  assert(slots[0].size && slots[1].size && image.size() >= 2048);
  auto start = [&]() {
    auto session = std::unique_ptr<OtaSlotUpload>(store.beginBootSlotUpload(image.size(), slots));
    assert(session);
    return session;
  };
  auto send = [&](OtaSlotUpload& session) {
    assert(session.append(image.data(), 3)); // split vectors, sectors, and deflate blocks
    for (size_t pos = 3; pos < image.size();) {
      const auto count = std::min<size_t>(991, image.size() - pos);
      assert(session.append(image.data() + pos, count));
      pos += count;
    }
  };
  uint8_t expected[32];
  SHA256 hash;
  hash.update(image.data(), image.size());
  hash.finalize(expected, sizeof expected);
  OtaBootSlot candidate{};
  {
    auto session = start();
    assert(session->append(image.data(), 2048)); // disconnect with an unfinished candidate
    assert(!session->finish(expected, candidate) && !candidate.size);
  }
  assert(store.verifyBootSlot(slots[0]) && store.verifyBootSlot(slots[1]));
  {
    auto session = start();
    send(*session);
    expected[0] ^= 1;
    assert(!session->finish(expected, candidate) && !candidate.size);
    expected[0] ^= 1;
  }
  assert(store.verifyBootSlot(slots[0]) && store.verifyBootSlot(slots[1]));
  {
    auto session = start();
    send(*session);
    assert(session->finish(expected, candidate));
    assert(!session->finish(expected, candidate));
  }
  assert(store.verifyBootSlot(candidate));
  assert(store.verifyBootSlot(slots[0]) && store.verifyBootSlot(slots[1]));
}
