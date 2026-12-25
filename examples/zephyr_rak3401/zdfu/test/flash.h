#pragma once

/* Host only. The fault index counts physical writes and erases, including
 * the two separate vector writes. Model a reset at any of three points. */
#include <assert.h>
static uint8_t flash[1024 * 1024];
static bool geometry_ok, low, silent;
static unsigned operations, cut, point, first;

static bool platform_init(void) { return geometry_ok; }
static const uint8_t *mapped(uint32_t address) { return flash + address; }
bool dfu_power_low(void) { return low; }

static int change(uint8_t *dev, uint32_t addr, const void *src, uint32_t length)
{
    assert(dev == flash && !low);
    bool metadata = false;
#ifdef ZDFU_SIGNED
    metadata = addr == (first == LOADER_STAGE ? 0xc7000 : 0xc6000);
    if (!metadata && first == APP_BASE) assert(addr < 0xc6000 && length <= 0xc6000 - addr);
#endif
    assert((metadata || addr >= first) && addr < APP_END && length && length <= APP_END - addr);
    assert(!(addr % 4) && !(length % 4));
    if (!src) assert(!(addr % PAGE) && length == PAGE);
    if (addr == first && src) {
        assert(length == 4);
        assert(memcmp(dev + addr + 4, "\xff\xff\xff\xff", 4));
    }
    if (!metadata && addr != first && addr != first + 4)
        assert(!memcmp(dev + first, "\xff\xff\xff\xff", 4));
    bool fail = ++operations == cut;
    if (fail && point != 2) length = point == 0 ? 0 : length / 2;
    if (!src) {
        memset(dev + addr, 0xff, length);
    } else {
        for (unsigned i = 0; i < length; i++) {
            assert(dev[addr + i] == 0xff);
            dev[addr + i] = ((const uint8_t *)src)[i];
        }
    }
    return fail && !silent ? -1 : 0;
}

static int flash_erase(uint8_t *dev, uint32_t addr, uint32_t length)
{
    return change(dev, addr, NULL, length);
}

static int flash_write(uint8_t *dev, uint32_t addr, const void *src, uint32_t length)
{
    return change(dev, addr, src, length);
}
