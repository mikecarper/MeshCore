/* Dedicated low-flash receiver. Neither the Companion nor S140 runs here. */
#include <zephyr/kernel.h>
#include <cmsis_core.h>
#include <nrf.h>
#include "descriptor.h"
#include "storage.h"
#include "dfu_power.h"
#include "service.h"
#ifndef ZDFU_REPEATER
#include "zdfu_pins.h"
#endif

BUILD_ASSERT(CONFIG_FLASH_LOAD_OFFSET == 0x1000);
BUILD_ASSERT(CONFIG_FLASH_LOAD_SIZE == 0x25000);
BUILD_ASSERT(CONFIG_SRAM_BASE_ADDRESS >= 0x20008000);
BUILD_ASSERT(!IS_ENABLED(CONFIG_BT_SETTINGS));
static uint32_t last_activity;

static void feed(void)
{
    if (!NRF_WDT->RUNSTATUS) return;
    for (uint32_t bits = NRF_WDT->RREN & 255u; bits; bits &= bits - 1u)
        NRF_WDT->RR[__builtin_ctz(bits)] = WDT_RR_RR_Reload;
}

void secure_dfu_activity(void)
{
    last_activity = k_uptime_get_32();
    feed();
}

static void reset_to(uint8_t entry)
{
    irq_lock();
    NRF_POWER->GPREGRET = entry;
    NVIC_SystemReset();
}

void zdfu_install_reset(void)
{
    reset_to(zdfu_loader_ready() && !dfu_power_low() ? 0x63 : 0);
}

int main(void)
{
    secure_dfu_activity();
#ifdef ZDFU_REPEATER
    if (!zdfu_storage_repeater_init() ||
#else
    const struct zdfu_descriptor *d = zdfu_descriptor_find((const uint8_t *)0xf4000, 40960);
#ifdef ZDFU_SIGNED
    static const uint8_t fingerprint[] = ZDFU_KEY_SHA;
    if (!d || d->marker[15] != '2' || memcmp(d->app, fingerprint, 32) ||
        !zdfu_storage_signed_init() ||
#else
    static const uint8_t app[] = ZDFU_APP_SHA;
    static const uint8_t restore[] = ZDFU_RESTORE_SHA;
    if (!d || d->marker[15] != '1' || memcmp(d->app, app, sizeof(app)) ||
        !zdfu_storage_init(ZDFU_APP_SIZE, app) ||
        !zdfu_storage_allow_second(ZDFU_RESTORE_SIZE, restore) ||
        (memcmp(d->next_loader, (const uint8_t[32]){0}, 32) &&
         !zdfu_storage_allow_loader(d->next_loader)) ||
#endif
#endif
        zdfu_start(ZDFU_NAME) != 0) reset_to(0x57);

    for (;;) {
        feed();
        zdfu_poll();
        if ((uint32_t)(k_uptime_get_32() - last_activity) >= 720000u) reset_to(0);
        k_msleep(2);
    }
}
