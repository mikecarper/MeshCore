#include <cassert>
#include <cstdint>
#include <cstring>
#include "helpers/BorrowableFrameBuffer.h"
#include "helpers/CompanionFrameLimits.h"
#define private public
#include "helpers/ota/OtaManager.h"
#undef private
using mesh::ota::OtaManager;
struct Frame { uint8_t bytes[MAX_FRAME_SIZE + 1]; };
using Queue = mesh::BorrowableFrameBuffer<Frame, 216, 128, OtaManager>;
int main() {
  Queue queue;
  for (int cycle = 0; cycle < 3; ++cycle) {
    int head = 193;
    for (int i = 0; i < 216; ++i) {
      memset(queue.at((head + i) % 216).bytes, i, sizeof(Frame));
    }
    assert(queue.acquire(129, head) == nullptr && head == 193);
    auto* manager = queue.acquire(128, head);
    assert(manager != nullptr && head == 0 && queue.capacity() == 128);
    auto* block = manager->ensureScratch();
    auto* proofs = manager->ensureSourceProofs();
    assert(block == manager->_queue_block && proofs == &manager->_queue_proofs);
    memset(block, 0xa5, OTA_MAX_BLOCK);
    manager->_n_serve_jobs = 1;
    manager->releaseColdBuffers();
    assert(manager->_scratch == block && manager->_source_proofs == proofs);
    manager->_n_serve_jobs = 0;
    manager->releaseColdBuffers();
    assert(!manager->_scratch && !manager->_source_proofs);
    assert(manager->ensureScratch() == block && manager->ensureSourceProofs() == proofs);
    queue.release(head);
    assert(queue.capacity() == 216);
    for (int i = 0; i < 128; ++i) {
      for (auto byte : queue.at(i).bytes) assert(byte == i);
    }
  }
}
