#pragma once

// The board lifecycle and serial service must use the same BLE owner.
// Set to 0 explicitly to build a Bluefruit reference for comparison.
#ifndef MESH_NRF52_DIRECT_COMPANION
#define MESH_NRF52_DIRECT_COMPANION 1
#endif
