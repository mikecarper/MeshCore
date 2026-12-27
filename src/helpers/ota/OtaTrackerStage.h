#pragma once
#include "OtaFlashLayout_nrf52.h"
#ifdef MOTA_TRACKER_STAGE
namespace mesh { namespace ota { namespace tracker_stage {
constexpr uint32_t maxBytes = 1u << 20;
bool supported();
bool begin(const void* owner);
bool reopen(const void* owner);
void close(const void* owner);
bool discard(const void* owner);
bool read(const void* owner, uint32_t pos, uint8_t* dst, uint32_t len);
bool write(const void* owner, uint32_t pos, const uint8_t* src, uint32_t len);
bool sync(const void* owner);
bool head(const void* owner, uint32_t size, uint32_t& block);
} } }
#endif
