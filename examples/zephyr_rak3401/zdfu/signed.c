/* The pinned receiver also supplies the verifier used by OTAFIX before
 * Zephyr starts. Everything reachable from zdfu_verify_record must use only
 * the caller's stack, immutable flash and the supplied output buffer. */
#include "signed.h"
#include "descriptor.h"
#include "dfu_signature.h"
#include "sha256.h"
#include "usb/uf2/bootloader_image.h"
#include <tinycrypt/ecc_dsa.h>

#if !defined(SIGNED_FW) || !defined(SECURE_DFU_BOOTLOADER) || !defined(ZDFU_SIGNED)
#error "The signed recovery profile requires signed commands for both image types"
#endif

static const uint8_t key[] = ZDFU_PUBLIC_KEY;
_Static_assert(sizeof(key) == 64, "P-256 public key required");

bool dfu_signature_verify(const uint8_t *data, size_t length, const uint8_t signature[64])
{
    uint8_t digest[32];
    sha256_ctx_t hash;
    sha256_init(&hash);
    sha256_update(&hash, data, length);
    sha256_final(&hash, digest);
    const struct uECC_Curve_t *curve = uECC_secp256r1();
    return uECC_valid_public_key(key, curve) == 0 &&
           uECC_verify(key, digest, sizeof(digest), signature, curve) == 1;
}

#if defined(ZDFU_STORAGE_TEST) && !defined(__ZEPHYR__)
#define Z_FLASH(addr) (flash + (addr))
#else
#define Z_FLASH(addr) ((const uint8_t *)(uintptr_t)(addr))
#endif
static const uint8_t *const running = Z_FLASH(0xf4000);
static const uint8_t *const staged = Z_FLASH(0xc8000);

bool zdfu_newer(uint32_t version)
{
    uint32_t current;
    memcpy(&current, running + 40960 - 20, sizeof(current));
    return version > current && version != UINT32_MAX && (version & 255);
}

static bool compatible(uint32_t version)
{
    static const char name[16] = ZDFU_DEVICE_NAME;
    bootloader_image_info_t info;
    const struct zdfu_descriptor *old = zdfu_descriptor_find(running, 40960);
    const struct zdfu_descriptor *next = zdfu_descriptor_find(staged, 40960);
    return zdfu_newer(version) && old && next && old->marker[15] == '2' &&
           !memcmp(old, next, sizeof(*old)) &&
           bootloader_image_info(staged, 0xf4000, 40960, ZDFU_BOARD_ID, name, &info) &&
           info.boot_version == version && info.softdevice_family == 140 &&
           info.softdevice_fwid == 0xb6 && info.layout_abi == 1 && info.app_base == 0x26000;
}

/* Return the authenticated image length and expected hash. The loader
 * separately hashes flash with watchdog servicing before allowing a jump. */
__attribute__((used, externally_visible, noinline))
uint32_t zdfu_verify_record(bool loader, uint8_t digest[32])
{
    const struct zdfu_record *r = (const struct zdfu_record *)
        Z_FLASH(loader ? ZDFU_LOADER_RECORD : ZDFU_APP_RECORD);
    secure_dfu_image_t image;
    if (!secure_dfu_parse_command(r->command, r->length, ZDFU_APP_MAX, 0xfffe, &image) ||
        image.bootloader != loader || (loader && !compatible(image.version)) ||
        !bootloader_image_vectors_valid(loader ? staged : Z_FLASH(0x26000),
                                        image.size, loader ? 0xf4000 : 0x26000, image.size))
        return 0;
    memcpy(digest, image.sha256, 32);
    return image.size;
}
