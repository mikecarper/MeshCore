#!/usr/bin/env python3
"""Exercise the real ESP32 pool growth path with bounded fake heaps."""

from pathlib import Path
import os
import subprocess
import sys
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[1]
HEAP_HEADER = r'''
#pragma once
#include <stddef.h>
#include <stdint.h>
#define MALLOC_CAP_SPIRAM 1
#define MALLOC_CAP_INTERNAL 2
#define MALLOC_CAP_DMA 4
#define MALLOC_CAP_8BIT 8
void* heap_caps_malloc(size_t bytes, uint32_t caps);
void heap_caps_free(void* ptr);
size_t heap_caps_get_free_size(uint32_t caps);
size_t heap_caps_get_largest_free_block(uint32_t caps);
'''
HARNESS = r'''
#include <helpers/RxReservePacketManager.h>
#include <esp_heap_caps.h>
#include <cassert>
#include <cstdlib>
#include <vector>

static bool psram_available;
static size_t internal_free;
static size_t internal_largest;
static unsigned psram_attempts;
static size_t internal_allocated;

void* heap_caps_malloc(size_t bytes, uint32_t caps) {
  if (caps & MALLOC_CAP_SPIRAM) {
    ++psram_attempts;
    return psram_available ? malloc(bytes) : nullptr;
  }
  assert(caps == (MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA));
  assert(bytes + 32768 <= internal_free && bytes + 8192 <= internal_largest);
  internal_allocated = bytes;
  return malloc(bytes);
}
void heap_caps_free(void* ptr) { free(ptr); }
size_t heap_caps_get_free_size(uint32_t) { return internal_free; }
size_t heap_caps_get_largest_free_block(uint32_t) { return internal_largest; }

static mesh::Packet* allocate(StaticPoolPacketManager& pool) {
  auto* packet = pool.allocNew();
  assert(packet);
  return packet;
}

static void psramGrowthKeepsQueueOrderAndPacketAddresses() {
  psram_available = true;
  StaticPoolPacketManager pool(16, 24);
  auto* first = allocate(pool);
  auto* second = allocate(pool);
  auto* inbound = allocate(pool);
  assert(pool.queueOutbound(first, 0, 100));
  assert(pool.queueOutbound(second, 0, 100));
  pool.queueInbound(inbound, 200);
  std::vector<mesh::Packet*> held;
  while (pool.getFreeCount() > 4) held.push_back(allocate(pool));
  assert(psram_attempts == 0);
  held.push_back(allocate(pool));
  assert(pool.getFreeCount() == 11 && pool.getRetryPacketReserve() == 4);
  assert(pool.peekNextOutbound(99) == nullptr);
  assert(pool.getNextOutbound(100) == first);
  assert(pool.getNextOutbound(100) == second);
  assert(pool.getNextInbound(199) == nullptr);
  assert(pool.getNextInbound(200) == inbound);
  pool.free(first); pool.free(second); pool.free(inbound);
  for (auto* packet : held) pool.free(packet);
  assert(pool.getFreeCount() == 24 && psram_attempts == 1);
  for (int i = 0; i < 24; ++i) assert(pool.queueOutbound(allocate(pool), 0, 0));
  assert(pool.getOutboundTotal() == 24 && !pool.allocNew());
}

static void observerGrowthPreservesAgesAndWirelessReserve() {
  psram_available = false;
  internal_free = 32768 + 5500;
  internal_largest = 8192 + 7500;
  RxReservePacketManager pool(32, 8, 48);
  auto* old = allocate(pool);
  assert(pool.queueOutbound(old, 0, 1));
  auto* expired = allocate(pool);
  assert(pool.queueOutbound(expired, 0, 0));
  pool.expireOutbound(30001);  // Keep one deferred callback across expansion.
  assert(pool.getOutboundTotal() == 1);
  std::vector<mesh::Packet*> held;
  while (pool.getFreeCount() > 9) held.push_back(allocate(pool));
  held.push_back(allocate(pool));
  assert(internal_allocated > 0);
  const int capacity = pool.getFreeCount() + held.size() + 2;
  assert(capacity > 32 && capacity < 48 && pool.getRetryPacketReserve() == capacity / 4);
  assert(pool.getNextDroppedOutbound() == expired);
  pool.free(expired);
  assert(pool.peekNextOutbound(30002) == nullptr);
  assert(pool.getNextDroppedOutbound() == old);
  pool.free(old);
  for (auto* packet : held) pool.free(packet);
  assert(pool.getFreeCount() == capacity);
}

static void failedGrowthLeavesThePoolUsableAndCanRetryLater() {
  psram_available = false;
  internal_free = internal_largest = 0;
  const unsigned attempts_before = psram_attempts;
  StaticPoolPacketManager pool(16, 24);
  std::vector<mesh::Packet*> held;
  for (int i = 0; i < 16; ++i) held.push_back(allocate(pool));
  assert(!pool.allocNew() && psram_attempts == attempts_before + 1);
  for (auto* packet : held) pool.free(packet);
  assert(pool.getFreeCount() == 16);
  held.clear();
  psram_available = true;
  for (int i = 0; i < 24; ++i) held.push_back(allocate(pool));
  assert(!pool.allocNew() && psram_attempts == attempts_before + 2);
}

int main() {
  psramGrowthKeepsQueueOrderAndPacketAddresses();
  observerGrowthPreservesAgesAndWirelessReserve();
  failedGrowthLeavesThePoolUsableAndCanRetryLater();
}
'''


class Esp32PacketPoolTests(unittest.TestCase):
    def test_growth_and_memory_pressure(self):
        with tempfile.TemporaryDirectory(prefix="esp32-packet-pool-") as directory:
            work = Path(directory)
            (work / "esp_heap_caps.h").write_text(HEAP_HEADER)
            (work / "test.cpp").write_text(HARNESS)
            binary = work / "packet-pool"
            sanitizers = (["-fsanitize=address,undefined", "-fno-sanitize-recover=all",
                           "-fno-pie", "-no-pie"] if sys.platform.startswith("linux") else [])
            subprocess.run([
                "g++", "-std=c++17", *sanitizers, "-DESP32_PLATFORM", "-DARDUINO_ARCH_ESP32",
                "-I", str(work), "-I", str(ROOT / "test/mocks"), "-I", str(ROOT / "src"),
                str(work / "test.cpp"), str(ROOT / "src/Packet.cpp"),
                str(ROOT / "src/helpers/StaticPoolPacketManager.cpp"), "-o", str(binary),
            ], check=True, timeout=60)
            subprocess.run([str(binary)], check=True, timeout=15,
                           env=dict(os.environ, ASAN_OPTIONS="detect_leaks=0"))


if __name__ == "__main__":
    unittest.main()
