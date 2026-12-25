/* Feed the host Secure DFU client through the real GATT callbacks, OTAFIX
 * parser and storage hooks. Only the radio, flash and final reset are fake. */
#include "service_host.h"
#include "../storage.c"
#ifdef ZDFU_SIGNED
#include "../signed.c"
#endif

void secure_dfu_activity(void) { ++activity; }
void zdfu_install_reset(void) { ++resets; }

void start_link(unsigned n, const uint8_t *fixture, int is_loader)
{
    geometry_ok = true;
    first = is_loader ? LOADER_STAGE : APP_BASE;
    memset(flash, 0x5a, sizeof(flash));
#ifdef ZDFU_REPEATER
    assert(!is_loader && n <= secure_dfu_max_image());
    memcpy(flash + LOADER_BASE, fixture, 40960);
    assert(zdfu_storage_repeater_init());
    // The receiver cannot start a different or oversized image even
    // when the request contains a valid pin for one approved image.
    secure_dfu_image_t image = {.size = n};
    assert(secure_dfu_begin(&image) == SECURE_BEGIN_DENIED);
    memcpy(image.sha256, app_pins->hash[0], 32);
    image.size = app_pins->size[0] - 4;
    assert(secure_dfu_begin(&image) == SECURE_BEGIN_DENIED);
    image.size = app_pins->size[0];
    image.bootloader = true;
    assert(secure_dfu_begin(&image) == SECURE_BEGIN_DENIED && !operations);
#elif defined(ZDFU_SIGNED)
    assert(n <= ZDFU_APP_MAX);
    memcpy(flash + LOADER_BASE, fixture, LOADER_SIZE);
    assert(zdfu_storage_signed_init());
#else
    assert(zdfu_storage_init(is_loader ? 16 : n, is_loader ? (uint8_t[32]){0} : fixture));
    if (is_loader) assert(zdfu_storage_allow_loader(fixture));
#endif
    assert(zdfu_start("RadioDFU") == 0);
    connected(&client, 0);
    subscribed = true;
    subscription_changed(NULL, BT_GATT_CCC_NOTIFY);
}

void resume_link(void)
{
    assert(!drops && !resets && session.committed == PAGE);
    assert(!memcmp(flash + first, "\xff\xff\xff\xff\xff\xff\xff\xff", 8));
    disconnected(&client, 0);
    zdfu_poll();
    assert(ads == 2 && !client.refs);
    connected(&client, 0);
}

int write_link(int control, const uint8_t *data, unsigned n, uint8_t *out)
{
    int written = receive(&client, control ? CONTROL : PACKET, data, n, 0,
                          control ? 0 : BT_GATT_WRITE_FLAG_CMD);
    if (written != (int)n) return -1;
    zdfu_poll();
    if (atomic_get(&tx) != SENDING) return 0;
    unsigned size = receipt.len;
    memcpy(out, receipt.data, size);
    receipt.func(&client, receipt.user_data);
    zdfu_poll();
    if (session.completed && control && n == 1 && data[0] == 4 && session.selected == 2) {
        assert(!drops && !resets);
        now_ms += 300;
        zdfu_poll();
    }
    if (drops) {
        assert(!resets && session.completed && !memcmp(out, "\x60\x04\x01", 3));
        disconnected(&client, 0);
        zdfu_poll();
    }
    return size;
}

int installed(const uint8_t *image, unsigned n)
{
    assert(drops == 1 && resets == 1 && !client.refs && activity > 0);
#ifdef ZDFU_SIGNED
    unsigned end = first == APP_BASE ? APP_BASE : ZDFU_LOADER_RECORD;
    for (unsigned i = 0; i < end; ++i) assert(flash[i] == 0x5a);
    for (unsigned i = APP_END; i < LOADER_BASE; ++i) assert(flash[i] == 0x5a);
    uint8_t digest[32];
    assert(zdfu_verify_record(first == LOADER_STAGE, digest) == n);
#else
    for (unsigned i = 0; i < first; ++i) assert(flash[i] == 0x5a);
#ifdef ZDFU_REPEATER
    for (unsigned i = APP_END; i < LOADER_BASE; ++i) assert(flash[i] == 0x5a);
#else
    for (unsigned i = APP_END; i < sizeof(flash); ++i) assert(flash[i] == 0x5a);
#endif
#endif
    return !memcmp(flash + first, image, n) && zdfu_loader_ready() == (first == LOADER_STAGE);
}
