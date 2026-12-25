#pragma once

#include "secure_dfu.h"

/* Separate erase units so a loader transfer cannot invalidate the app. */
enum {
    ZDFU_APP_RECORD = 0xc6000,
    ZDFU_LOADER_RECORD = 0xc7000,
    ZDFU_APP_MAX = ZDFU_APP_RECORD - 0x26000,
};

struct zdfu_record {
    uint32_t length;
    uint8_t command[SECURE_DFU_COMMAND_MAX];
};

uint32_t zdfu_verify_record(bool loader, uint8_t digest[32]);
bool zdfu_newer(uint32_t version);
