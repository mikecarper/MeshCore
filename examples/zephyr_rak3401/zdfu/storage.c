/* Single-bank Secure DFU for matched nRF52840 recovery profiles.
 * A reset discards the RAM session. Start a fresh transfer in recovery.
 * The service calls these hooks from a single application thread.
 */
#include "storage.h"
#include "secure_dfu.h"
#include "sha256.h"
#include "usb/uf2/bootloader_image.h"
#include <string.h>

#ifndef ZDFU_FWID
#define ZDFU_FWID 0xfffeu
#endif

enum {
    APP_BASE = 0x26000,
#ifdef ZDFU_REPEATER
    APP_END = 0xd4000, /* EndF included. Upper 100 KiB belongs to LoRa OTA. */
#else
    APP_END = 0xd2000, /* Bluetooth NVS, ExtraFS and primary settings follow. */
#endif
    LOADER_STAGE = 0xc8000,
    LOADER_SIZE = APP_END - LOADER_STAGE,
    LOADER_BASE = 0xf4000,
    PAGE = 4096,
};
#ifdef ZDFU_REPEATER
#if defined(SECURE_DFU_BOOTLOADER) || defined(ZDFU_SIGNED)
#error "GP37 never stages a loader in repeater application flash"
#endif
_Static_assert(SECURE_DFU_OBJECT_MAX == PAGE && APP_END - APP_BASE == 696 * 1024,
               "GP37 repeater layout");
#else
_Static_assert(SECURE_DFU_OBJECT_MAX == PAGE && (APP_END - APP_BASE) == 688 * 1024,
               "Expected a 688 KiB app and one Secure DFU object per physical page");
#endif
#ifdef SECURE_DFU_BOOTLOADER
_Static_assert(LOADER_SIZE == MOTA_NRF52_BL_SIZE && LOADER_BASE == MOTA_NRF52_BL_START &&
               LOADER_STAGE % PAGE == 0, "Unexpected loader layout");
#endif

#if defined(ZDFU_STORAGE_TEST) && !defined(__ZEPHYR__)
#include "test/flash.h"
#else
#include <zephyr/drivers/flash.h>
#include <zephyr/kernel.h>
#include <nrf.h>
#include "dfu_power.h"

BUILD_ASSERT(IS_ENABLED(CONFIG_SOC_NRF52840));
BUILD_ASSERT(IS_ENABLED(CONFIG_SOC_FLASH_NRF_RADIO_SYNC_TICKER));
BUILD_ASSERT(DT_REG_ADDR(DT_CHOSEN(zephyr_flash)) == 0);

static const struct device *const flash = DEVICE_DT_GET(DT_CHOSEN(zephyr_flash_controller));
static bool power_warning;

bool dfu_power_low(void)
{
    /* Same 1.8 V rail monitor as OTAFIX. Never clear a warning this boot. */
    if (NRF_POWER->EVENTS_POFWARN || !(NRF_POWER->POFCON & POWER_POFCON_POF_Msk))
        power_warning = true;
    return power_warning;
}

static bool platform_init(void)
{
    NRF_POWER->POFCON = POWER_POFCON_POF_Msk |
        (POWER_POFCON_THRESHOLD_V18 << POWER_POFCON_THRESHOLD_Pos);
    k_busy_wait(100);
    return NRF_FICR->CODEPAGESIZE == PAGE && NRF_FICR->CODESIZE == 256 &&
           device_is_ready(flash) && flash_get_write_block_size(flash) == sizeof(uint32_t);
}

static const uint8_t *mapped(uint32_t address)
{
    return (const uint8_t *)(uintptr_t)address;
}
#endif

struct pin {
    uint32_t size;
    uint8_t sha[32];
};

#ifdef ZDFU_SIGNED
#include "signed.h"
_Static_assert(ZDFU_APP_RECORD + PAGE == ZDFU_LOADER_RECORD &&
               ZDFU_LOADER_RECORD + PAGE == LOADER_STAGE &&
               sizeof(struct zdfu_record) <= PAGE, "Bad signed metadata placement");
static struct zdfu_record record;
static struct pin allowed_app, loader;
static bool initialized;
#else
static struct pin allowed[2], loader;
#endif
static const struct pin *active;
static uint32_t base, offset, vectors[2];
static bool failed, loader_ready;

uint32_t secure_dfu_app_base(void) { return APP_BASE; }
uint16_t secure_dfu_fwid(void) { return ZDFU_FWID; }
bool zdfu_loader_ready(void) { return loader_ready; }

#ifdef ZDFU_SIGNED
uint32_t secure_dfu_max_image(void) { return ZDFU_APP_MAX; }

bool zdfu_storage_signed_init(void)
{
    return !initialized && (initialized = platform_init());
}

secure_dfu_begin_t secure_dfu_begin(const secure_dfu_image_t *image)
{
    active = NULL;
    loader_ready = false;
    if (failed) return SECURE_BEGIN_FAILED;
    if (!initialized || !image || !image->authorization || !image->authorization_len ||
        image->authorization_len > sizeof(record.command) || dfu_power_low() ||
        image->size <= sizeof(vectors) || image->size > ZDFU_APP_MAX || (image->size & 3) ||
        (image->bootloader && (image->size != LOADER_SIZE || !zdfu_newer(image->version))))
        return SECURE_BEGIN_DENIED;
    struct pin *target = image->bootloader ? &loader : &allowed_app;
    target->size = image->size;
    memcpy(target->sha, image->sha256, sizeof(target->sha));
    memset(&record, 0xff, sizeof(record));
    record.length = image->authorization_len;
    memcpy(record.command, image->authorization, record.length);
    active = target;
    base = image->bootloader ? LOADER_STAGE : APP_BASE;
    offset = 0;
    return SECURE_BEGIN_OK;
}
#elif defined(ZDFU_REPEATER)
uint32_t secure_dfu_max_image(void) { return APP_END - APP_BASE; }

/* Only the resident's paired loader is authoritative. The two application
 * digests cover complete images, including EndF. No OTA scratch bytes or
 * downloaded metadata can introduce an additional allowed image. */
struct gp37_apps {
    uint8_t hash[2][32];
    uint32_t board;
    uint32_t size[2];
};
static const struct gp37_apps *app_pins;
bool zdfu_storage_repeater_init(void)
{
    const uint8_t *bl = mapped(LOADER_BASE);
    static const char marker[] = "MOTAFS01MOTAGP37MOTASD03";
    if (!platform_init() || app_pins) return false;
    const struct gp37_apps *pins = NULL;
    for (unsigned i = 0; i + sizeof(marker) - 1 + 64 + sizeof(*pins) <= 40960; i += 4) {
        if (memcmp(bl + i, marker, sizeof(marker) - 1)) continue;
        if (pins) return false;
        pins = (const struct gp37_apps *)(bl + i + sizeof(marker) - 1 + 64);
    }
    if (!pins || pins->board != SECURE_DFU_HW_VERSION || !pins->size[0] ||
        !memcmp(pins->hash[0], pins->hash[1], 32)) return false;
    app_pins = pins;
    return true;
}

secure_dfu_begin_t secure_dfu_begin(const secure_dfu_image_t *image)
{
    active = NULL;
    if (failed) return SECURE_BEGIN_FAILED;
    if (!app_pins || !image || image->bootloader || image->size <= sizeof(vectors) ||
        image->size > secure_dfu_max_image() || (image->size & 3) || dfu_power_low() ||
        !memcmp(image->sha256, (const uint8_t[32]){0}, 32) ||
        ((image->size != app_pins->size[0] || memcmp(image->sha256, app_pins->hash[0], 32)) &&
         (image->size != app_pins->size[1] || memcmp(image->sha256, app_pins->hash[1], 32))))
        return SECURE_BEGIN_DENIED;
    allowed[0].size = image->size;
    memcpy(allowed[0].sha, image->sha256, 32);
    active = &allowed[0];
    base = APP_BASE;
    offset = 0;
    return SECURE_BEGIN_OK;
}
#else
uint32_t secure_dfu_max_image(void) { return (loader.size ? LOADER_STAGE : APP_END) - APP_BASE; }

static bool set_pin(struct pin *pin, uint32_t size, const uint8_t *sha)
{
    if (!sha || size <= sizeof(vectors) || size > secure_dfu_max_image() || (size & 3))
        return false;
    pin->size = size;
    memcpy(pin->sha, sha, sizeof(pin->sha));
    return true;
}

bool zdfu_storage_init(uint32_t size, const uint8_t sha[32])
{
    return !allowed[0].size && platform_init() && set_pin(&allowed[0], size, sha);
}

bool zdfu_storage_allow_second(uint32_t size, const uint8_t sha[32])
{
    return allowed[0].size && !allowed[1].size && !active &&
           set_pin(&allowed[1], size, sha);
}

bool zdfu_storage_allow_loader(const uint8_t sha[32])
{
#ifdef SECURE_DFU_BOOTLOADER
    if (!allowed[0].size || active || loader.size ||
        allowed[0].size > LOADER_STAGE - APP_BASE ||
        allowed[1].size > LOADER_STAGE - APP_BASE) return false;
    return set_pin(&loader, LOADER_SIZE, sha);
#else
    (void)sha;
    return false;
#endif
}

secure_dfu_begin_t secure_dfu_begin(const secure_dfu_image_t *image)
{
    active = NULL;
    loader_ready = false;
    if (failed) return SECURE_BEGIN_FAILED;
    if (!image || !image->size || dfu_power_low())
        return SECURE_BEGIN_DENIED;
    const struct pin *pins = image->bootloader ? &loader : allowed;
    for (unsigned i = 0; i < (image->bootloader ? 1u : 2u); ++i) {
        if (pins[i].size == image->size &&
            memcmp(pins[i].sha, image->sha256, sizeof(image->sha256)) == 0) {
            active = &pins[i];
            base = image->bootloader ? LOADER_STAGE : APP_BASE;
            offset = 0;
            return SECURE_BEGIN_OK;
        }
    }
    return SECURE_BEGIN_DENIED;
}

#endif

static bool erased(uint32_t address)
{
    const uint8_t *p = mapped(address);
    for (unsigned i = 0; i < PAGE; ++i)
        if (p[i] != 0xff) return false;
    return true;
}

static bool program(uint32_t address, const void *data, uint32_t len)
{
    if (address < base || address >= APP_END || len > APP_END - address ||
        dfu_power_low() || flash_write(flash, address, data, len) ||
        dfu_power_low() || memcmp(mapped(address), data, len)) {
        failed = true;
        return false;
    }
    return true;
}

bool secure_dfu_write(const uint32_t *data, uint32_t length)
{
    if (!active || failed || !data || offset >= active->size || offset % PAGE ||
        dfu_power_low()) return false;
    uint32_t left = active->size - offset;
    if (length != (left < PAGE ? left : PAGE)) return false;
    uint32_t address = base + offset;
    if (!offset) {
        if (!bootloader_image_vectors_valid((const uint8_t *)data, length,
                                            active == &loader ? LOADER_BASE : APP_BASE,
                                            active->size)) return false;
        /* Leave the initial stack pointer and reset handler erased while
         * receiving the body. A partial write cannot publish an app. */
        memcpy(vectors, data, sizeof(vectors));
    }
    /* Avoid rewriting complete pages on a fresh transfer after power loss. */
    if (!offset || memcmp(mapped(address), data, length)) {
        if (!erased(address) &&
            (dfu_power_low() || flash_erase(flash, address, PAGE) || !erased(address))) {
            failed = true;
            return false;
        }
        unsigned skip = offset ? 0 : sizeof(vectors);
        if (!program(address + skip, (const uint8_t *)data + skip, length - skip))
            return false;
    }
    offset += length;
    return true;
}

bool secure_dfu_finish(void)
{
    if (!active || failed || offset != active->size || dfu_power_low()) return false;
    const struct pin *pin = active;
    active = NULL;
    /* Hash actual flash, substituting only the withheld vector words.
     * Programming each of those words is independently read back. */
    sha256_ctx_t ctx;
    uint8_t digest[32];
    sha256_init(&ctx);
    sha256_update(&ctx, (const uint8_t *)vectors, sizeof(vectors));
    sha256_update(&ctx, mapped(base + sizeof(vectors)), pin->size - sizeof(vectors));
    sha256_final(&ctx, digest);
    if (memcmp(digest, pin->sha, sizeof(digest))) return false;
    if (!program(base + 4, vectors + 1, 4) || !program(base, vectors, 4))
        return false;
#ifdef ZDFU_SIGNED
    /* The vectors alone never authorize execution. Publish the separately
     * erasable command last, then run the same check used by the loader. */
    uint32_t addr = pin == &loader ? ZDFU_LOADER_RECORD : ZDFU_APP_RECORD;
    if (memcmp(mapped(addr), &record, sizeof(record)) &&
        (dfu_power_low() || (!erased(addr) &&
         (flash_erase(flash, addr, PAGE) || !erased(addr))) || dfu_power_low() ||
         flash_write(flash, addr, &record, sizeof(record)) || dfu_power_low() ||
         memcmp(mapped(addr), &record, sizeof(record)))) {
        failed = true;
        return false;
    }
    if (zdfu_verify_record(pin == &loader, digest) != pin->size ||
        memcmp(digest, pin->sha, sizeof(digest))) return false;
#endif
    loader_ready = pin == &loader;
    return true;
}
