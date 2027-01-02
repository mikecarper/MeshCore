#pragma once

// Two independent PowerSaving profiles add sixteen serialized rules.
// Use the expanded repeater tables on boards qualified for PSRAM.
// Constrained builds retain the existing Cascade flood.rule engine.
#ifndef PACKET_FILTER
  #if defined(ESP32_PLATFORM) && MESH_REPEATER_REQUIRE_PSRAM
    #define PACKET_FILTER 1
  #else
    #define PACKET_FILTER 0
  #endif
#endif
