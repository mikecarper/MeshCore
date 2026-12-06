#pragma once

#include <MeshCore.h>
#ifdef NRF52_PLATFORM
#include "OtaBootSlot.h"
#endif

// Text-CLI surface for OTA (P3/P5). Wired from CommonCLI (and reachable over LoRa remote-admin).
// Kept out of CommonCLI.cpp itself so the OTA state (allowlist, staging store) lives in the OTA module.

class BaseSerialInterface;

namespace mesh {
namespace ota {

// Handle an "ota ..." command. `command` is the full line (starts with "ota"). Fills `reply`
// (<= ~160 bytes, as per the CLI buffer). Returns true if it was an OTA command.
bool handle_ota_command(const char* command, char* reply, mesh::MainBoard& board);
#ifdef MOTA_BOOT_SLOTS_SUPPORTED
// Direct local Companion command 0x4B. On success writes the tagged OK reply;
// on error returns zero and sets the standard Companion error code.
size_t ota_slot_upload_frame(mesh::MainBoard& board, BaseSerialInterface* route,
                             const uint8_t* frame, size_t len, uint8_t* reply, uint8_t& error);
bool handle_boot_slot_setting(const char* command, mesh::MainBoard& board, char* reply,
                              size_t capacity, bool local, bool update_pending = false);
#endif

} // namespace ota
} // namespace mesh
