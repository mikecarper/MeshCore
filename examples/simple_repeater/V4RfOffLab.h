#pragma once

#include <cstdint>
#include <cstddef>

namespace v4rf24 {

void shutDown();
void printStatus(char* reply, size_t size);
enum class CacheStage { Loop, Usb, Wireless, Commands, Radio, Mesh, Housekeeping, Wait, Count };
void profileCache(CacheStage next);
uint32_t cachePacingIntervalMs();
bool deferIdlePoll();
bool handleCachePacing(const char* command, char* reply, size_t size);

}  // namespace v4rf24
