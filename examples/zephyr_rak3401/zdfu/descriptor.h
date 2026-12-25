#pragma once

#include <stdint.h>
#include <string.h>

/* The loader exports a read-only board-specific descriptor in the same
 * uncompressed flash section as its stock RAM capability block. This is
 * deliberately distinct from the GP37 / SD03 repeater staging layout. */
struct zdfu_descriptor {
    uint8_t marker[16];
    uint8_t geometry[32]; /* page count followed by 31 reserved bytes */
    uint8_t resident[32];
    uint8_t app[32];
    uint8_t next_loader[32];
};

static inline const struct zdfu_descriptor *zdfu_descriptor_find(const uint8_t *loader,
                                                                 size_t size)
{
    const struct zdfu_descriptor *found = NULL;
    for (size_t i = 0; i + sizeof(*found) <= size; ++i) {
        if (loader[i] != 'M') continue;
        if (memcmp(loader + i, "MCZBL001MCZDFU01", 16) &&
            memcmp(loader + i, "MCZBL001MCZDFU02", 16)) continue;
        if (found) return NULL;
        found = (const struct zdfu_descriptor *)(loader + i);
        if (!found->geometry[0] || found->geometry[0] > 37) return NULL;
        for (size_t j = 1; j < 32; ++j) if (found->geometry[j]) return NULL;
    }
    return found;
}
