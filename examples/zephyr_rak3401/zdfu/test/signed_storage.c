/* Use the actual signed parser, update hooks, and pre-boot verifier. */
#include "../storage.c"
#include "../signed.c"

static uint8_t checkpoint[sizeof(flash)];
void secure_dfu_activity(void) {}

void install_fixture(const void *image)
{
    memset(flash, 0x5a, sizeof(flash));
    memcpy(flash + LOADER_BASE, image, LOADER_SIZE);
}

void checkpoint_flash(void) { memcpy(checkpoint, flash, sizeof(flash)); }

void reset_flash(unsigned operation, unsigned when)
{
    memcpy(flash, checkpoint, sizeof(flash));
    active = NULL;
    initialized = loader_ready = failed = low = false;
    geometry_ok = true;
    operations = 0;
    cut = operation;
    point = when;
    assert(zdfu_storage_signed_init());
}

int transfer(const void *dat, unsigned n, const void *payload, unsigned length)
{
    secure_dfu_image_t image;
    if (!secure_dfu_parse_command(dat, n, secure_dfu_max_image(), secure_dfu_fwid(), &image))
        return -1;
    assert(image.size == length);
    first = image.bootloader ? LOADER_STAGE : APP_BASE;
    if (secure_dfu_begin(&image) != SECURE_BEGIN_OK) return -2;
    for (unsigned p = 0; p < length; p += PAGE) {
        uint32_t chunk[PAGE / 4];
        unsigned bytes = length - p < PAGE ? length - p : PAGE;
        memcpy(chunk, (const uint8_t *)payload + p, bytes);
        if (!secure_dfu_write(chunk, bytes)) return -3;
    }
    if (!secure_dfu_finish()) return -4;
    assert(zdfu_loader_ready() == image.bootloader);
    return operations;
}

int untouched(void)
{
    return !operations && !memcmp(flash, checkpoint, sizeof(flash));
}

int authorized(int bl)
{
    uint8_t actual[32], expected[32];
    uint32_t n = zdfu_verify_record(bl, expected);
    if (!n) return 0;
    sha256_ctx_t hash;
    sha256_init(&hash);
    sha256_update(&hash, mapped(bl ? LOADER_STAGE : APP_BASE), n);
    sha256_final(&hash, actual);
    return !memcmp(actual, expected, 32);
}

int protected_regions_intact(int bl)
{
    unsigned start = bl ? ZDFU_LOADER_RECORD : APP_BASE;
    unsigned end = bl ? APP_END : ZDFU_LOADER_RECORD;
    return !memcmp(flash, checkpoint, start) &&
           !memcmp(flash + end, checkpoint + end, sizeof(flash) - end);
}
