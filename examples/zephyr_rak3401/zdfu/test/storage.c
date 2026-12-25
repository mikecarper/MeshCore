/* Exercise the actual storage hooks and OTAFIX parser with emulated flash. */
#include "../storage.c"
#include <stdio.h>

enum { TARGET_SIZE = 2 * PAGE + 12 };
static uint32_t image[(APP_END - APP_BASE) / 4];
static uint8_t *const raw = (uint8_t *)image;
static secure_dfu_image_t target;
static secure_dfu_t session;
static uint8_t reply[15];

void secure_dfu_activity(void) {}

static void reset(void)
{
    memset(allowed, 0, sizeof(allowed));
    memset(&loader, 0, sizeof(loader));
    active = NULL;
    first = APP_BASE;
    offset = operations = cut = point = 0;
    loader_ready = silent = failed = low = false;
    geometry_ok = true;
    secure_dfu_init(&session);
}

static void check_guards(void)
{
    for (unsigned i = 0; i < APP_BASE; i++) assert(flash[i] == 0x5a);
    for (unsigned i = APP_END; i < sizeof(flash); i++) assert(flash[i] == 0x5a);
}

static void hash_image(uint32_t n)
{
    target.size = n;
    sha256_ctx_t ctx;
    sha256_init(&ctx);
    sha256_update(&ctx, raw, n);
    sha256_final(&ctx, target.sha256);
}

static void setup(uint32_t n)
{
    reset();
    memset(flash, 0x5a, sizeof(flash));
    hash_image(n);
    assert(zdfu_storage_init(n, target.sha256));
}

static bool transfer(void)
{
    if (secure_dfu_begin(&target) != SECURE_BEGIN_OK) return false;
    for (unsigned p = 0; p < target.size; p += PAGE) {
        unsigned n = target.size - p;
        if (!secure_dfu_write(image + p / 4, n < PAGE ? n : PAGE)) return false;
        assert(!memcmp(flash + first, "\xff\xff\xff\xff\xff\xff\xff\xff", 8));
    }
    return secure_dfu_finish();
}

static void interrupted(void)
{
    setup(TARGET_SIZE);
    assert(transfer());
    unsigned count = operations;
    assert(count == 8);
    for (unsigned op = 1; op <= count; op++) {
        for (unsigned when = 0; when < 3; when++) {
            setup(TARGET_SIZE);
            cut = op;
            point = when;
            assert(!transfer());
            assert(secure_dfu_begin(&target) == SECURE_BEGIN_FAILED);
            check_guards();
            /* A torn vector write or erase can look plausible. The first
             * stage must check the entire pin even if the vectors pass. */
            assert((memcmp(flash + APP_BASE, raw, target.size) == 0) ==
                   (op == count && when == 2));
            reset();
            assert(zdfu_storage_init(target.size, target.sha256));
            assert(transfer());
            assert(!memcmp(flash + APP_BASE, raw, target.size));
            check_guards();
        }
        setup(TARGET_SIZE);
        silent = true;
        cut = op;
        point = 1;
        assert(!transfer());
        assert(failed);
        check_guards();
    }
}

static void rejection(void)
{
    reset();
    geometry_ok = false;
    assert(!zdfu_storage_init(TARGET_SIZE, target.sha256));
    geometry_ok = true;
    assert(!zdfu_storage_init(0, target.sha256));
    assert(!zdfu_storage_init(9, target.sha256));
    assert(!zdfu_storage_init(TARGET_SIZE, NULL));
    assert(!zdfu_storage_init(sizeof(image) + 4, target.sha256));
    assert(!zdfu_storage_allow_second(TARGET_SIZE, target.sha256));
    setup(TARGET_SIZE);
    assert(!zdfu_storage_init(TARGET_SIZE, target.sha256));
#ifndef SECURE_DFU_BOOTLOADER
    assert(!zdfu_storage_allow_loader(target.sha256));
#endif
    target.size -= 4;
    assert(!transfer());
    target.size += 4;
    target.bootloader = true;
    assert(!transfer());
    target.bootloader = false;
    target.sha256[31] ^= 1;
    assert(!transfer());
    target.sha256[31] ^= 1;
    low = true;
    assert(!transfer());
    low = false;
    assert(secure_dfu_begin(&target) == SECURE_BEGIN_OK);
    assert(!secure_dfu_write(NULL, PAGE));
    assert(!secure_dfu_write(image, PAGE - 4));
    assert(!secure_dfu_write(image, UINT32_MAX));
    image[1] ^= 1;
    assert(!secure_dfu_write(image, PAGE));
    image[1] ^= 1;
    assert(operations == 0);
    assert(secure_dfu_write(image, PAGE));
    assert(!secure_dfu_finish());
    low = true;
    assert(!secure_dfu_write(image + PAGE / 4, PAGE));
    assert(operations == 2);
    check_guards();

    setup(TARGET_SIZE);
    hash_image(PAGE);
    assert(zdfu_storage_allow_second(PAGE, target.sha256));
    assert(!zdfu_storage_allow_second(PAGE, target.sha256));
    assert(secure_dfu_begin(&target) == SECURE_BEGIN_OK);
    assert(secure_dfu_write(image, PAGE));
    assert(!secure_dfu_write(image, PAGE));
    low = true;
    assert(!secure_dfu_finish());
    assert(operations == 2);
    low = false;
    flash[APP_BASE + 41] ^= 1;
    assert(!secure_dfu_finish());
    assert(!memcmp(flash + APP_BASE, "\xff\xff\xff\xff", 4));
    assert(transfer());
    assert(!secure_dfu_finish());
    assert(!memcmp(flash + APP_BASE, raw, PAGE));
    check_guards();
}

static void object(unsigned type, const uint8_t *p, unsigned n, unsigned result)
{
    uint8_t create[] = {1, type, n, n >> 8, 0, 0}, execute[] = {4};
    assert(secure_dfu_control(&session, create, sizeof(create), reply) == 3);
    assert(reply[2] == 1);
    while (n) {
        unsigned chunk = n > 244 ? 244 : n;
        assert(!secure_dfu_packet(&session, p, chunk, reply));
        p += chunk;
        n -= chunk;
    }
    assert(secure_dfu_control(&session, execute, sizeof(execute), reply) == 3);
    assert(reply[2] == result);
}

static void protocol(void)
{
    /* InitCommand for synthetic board 0x3401, FWID 0xfffe, 8204-byte app. */
    uint8_t command[] = {
        10, 54, 8, 1, 18, 50, 16, 0x81, 0x68, 24, 0xfe, 0xff, 3, 32, 0,
        56, 0x8c, 0x40, 66, 36, 8, 3, 18, 32,
        0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
        0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    };
    setup(TARGET_SIZE);
    for (unsigned i = 0; i < 32; i++) command[24 + i] = target.sha256[31 - i];
    command[55] ^= 1;
    object(1, command, sizeof(command), 1);
    object(2, raw, PAGE, 8);
    assert(!operations);
    command[55] ^= 1;
    object(1, command, sizeof(command), 1);
    object(2, raw, PAGE, 1);
    object(2, raw + PAGE, PAGE, 1);
    object(2, raw + 2 * PAGE, 12, 1);
    assert(session.completed && !memcmp(flash + APP_BASE, raw, TARGET_SIZE));
    assert(!zdfu_loader_ready());
    check_guards();
}

#ifdef SECURE_DFU_BOOTLOADER
static void loader_setup(void)
{
    setup(TARGET_SIZE);
    first = LOADER_STAGE;
    hash_image(LOADER_SIZE);
    target.bootloader = true;
    assert(zdfu_storage_allow_loader(target.sha256));
    assert(secure_dfu_max_image() == LOADER_STAGE - APP_BASE);
    assert(!zdfu_storage_allow_loader(target.sha256));
    assert(!zdfu_storage_allow_second(LOADER_STAGE - APP_BASE + 4, target.sha256));
    assert(!zdfu_loader_ready());
}

static void loader_test(void)
{
    assert(!zdfu_storage_allow_loader(target.sha256)); /* 688 KiB app overlaps. */
    setup(TARGET_SIZE);
    assert(zdfu_storage_allow_second(sizeof(image), target.sha256));
    assert(!zdfu_storage_allow_loader(target.sha256));
    loader_setup();
    assert(!transfer()); /* Valid app vectors, invalid loader vectors. */
    assert(!operations);
    image[1] = LOADER_BASE + 0x101;
    loader_setup();
    target.bootloader = false;
    assert(!transfer());
    target.bootloader = true;
    target.sha256[0] ^= 1;
    assert(!transfer());
    target.sha256[0] ^= 1;
    assert(!operations);
    assert(transfer());
    assert(zdfu_loader_ready());
    unsigned count = operations;
    assert(count == 22);
    assert(!memcmp(flash + LOADER_STAGE, raw, LOADER_SIZE));
    for (unsigned op = 1; op <= count; op++) {
        loader_setup();
        cut = op;
        point = 1;
        assert(!transfer());
        assert(!zdfu_loader_ready());
        for (unsigned i = 0; i < LOADER_STAGE; i++) assert(flash[i] == 0x5a);
        check_guards();
    }

    loader_setup();
    /* Bootloader-only type 2, field 6 = 40960. */
    uint8_t command[] = {
        10, 55, 8, 1, 18, 51, 16, 0x81, 0x68, 24, 0xfe, 0xff, 3, 32, 2,
        48, 0x80, 0xc0, 2, 66, 36, 8, 3, 18, 32,
        0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
        0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    };
    for (unsigned i = 0; i < 32; i++) command[25 + i] = target.sha256[31 - i];
    object(1, command, sizeof(command), 1);
    for (unsigned i = 0; i < LOADER_SIZE; i += PAGE) {
        assert(!zdfu_loader_ready());
        object(2, raw + i, PAGE, 1);
    }
    assert(session.completed && zdfu_loader_ready());
    assert(!memcmp(flash + LOADER_STAGE, raw, LOADER_SIZE));
    for (unsigned i = 0; i < LOADER_STAGE; i++) assert(flash[i] == 0x5a);
    check_guards();
    puts("PASS bootloader-only staging, 22 power cuts, preserved app, settings and loader");
}
#endif

int main(void)
{
    memset(image, 0xa5, sizeof(image));
    image[0] = 0x2003a000;
    image[1] = APP_BASE + 0x101;
    interrupted();
    rejection();
    protocol();
    setup(sizeof(image));
    assert(transfer());
    assert(!memcmp(flash + APP_BASE, raw, sizeof(image)));
    check_guards();
    puts("PASS pinned application, Secure DFU, 24 power cuts, 8 torn writes, 688 KiB boundary");
#ifdef SECURE_DFU_BOOTLOADER
    loader_test();
#endif
    return 0;
}
