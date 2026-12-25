#pragma once

#include "recovery.h"
#include <stdint.h>

enum {
    MC_LOADER_START = 0xf4000,
    MC_LOADER_SIZE = 0xa000,
    MC_STACK_START = 0x1000,
#ifdef MESH_NATIVE_S113
    MC_APP_START = 0x1c000,
    MC_SD_FAMILY = 113,
    MC_SD_FWID = 0x0102,
#else
    MC_APP_START = 0x26000,
    MC_SD_FAMILY = 140,
    MC_SD_FWID = 0x00b6,
#endif
};

struct mc_recovery_state {
    uint32_t version;
    bool usb;
    bool legacy;
    bool secure;
};

struct mc_recovery_state mc_recovery_inspect(const uint8_t *loader, size_t size,
                                             const uint8_t *stack, size_t stack_size);
uint8_t mc_recovery_magic(const struct mc_recovery_state *state, enum mesh_recovery_mode mode);
bool mc_recovery_touch(bool *armed, uint32_t baud, bool dtr);
