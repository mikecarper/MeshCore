/* Destructive ONLY within the eleven dedicated scratch pages on the
 * selected lab board. Run before starting the controller. A successful
 * advertisement certifies the writes and on-device readback completed.
 */
#include <string.h>
#include <nrf.h>
#include "OtaPreApp.h"

static uint8_t pattern[4096];

bool storage_test(void)
{
    const uint64_t serial = ((uint64_t)NRF_FICR->DEVICEID[1] << 32) | NRF_FICR->DEVICEID[0];
    if (serial != BENCH_UID || !mota_preapp_no_softdevice() || !mota_preapp_loader_present()) {
        return false;
    }
    if (mesh_flash_nrf5x_write_preapp(MOTA_PREAPP_BEGIN - 1, pattern, 1) >= 0 ||
        mesh_flash_nrf5x_write_preapp(MOTA_PREAPP_END - 1, pattern, 2) >= 0 ||
        mesh_flash_nrf5x_write_preapp(MOTA_PREAPP_END, pattern, 1) >= 0) {
        return false;
    }
    for (unsigned i = 0; i < MOTA_PREAPP_PAGES; ++i) {
        uint32_t addr = MOTA_PREAPP_BEGIN + i * sizeof(pattern);
        for (unsigned j = 0; j < sizeof(pattern); ++j) {
            pattern[j] = (uint8_t)(i * 37 + j);
        }
        if (mesh_flash_nrf5x_write_preapp(addr, pattern, sizeof(pattern)) != sizeof(pattern)) {
            return false;
        }
        /* Reordered retransmission, including the last byte of each page. */
        memset(pattern + 4091, 0xa5, 5);
        if (mesh_flash_nrf5x_write_preapp(addr + 4091, pattern + 4091, 5) != 5 ||
            memcmp(pattern, (const void*)addr, sizeof(pattern))) {
            return false;
        }
    }
    return true;
}
