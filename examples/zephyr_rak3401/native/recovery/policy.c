#include "policy.h"
#include "../../zdfu/descriptor.h"
#include <string.h>
#include <mbedtls/sha256.h>
#include <zephyr/sys/byteorder.h>
#include <zephyr/sys/crc.h>

/* The BLM2 envelope has no flag for a dual-service build. Recognize Secure
 * DFU only on the released OTAFIX 2.4.22 images verified for these boards.
 * GP37 field builds also have a BLM2 envelope but are Legacy-only. */
static const struct {
    uint32_t id;
    char name[16];
    uint32_t dual_crc;
} model = {
#if defined(CONFIG_BOARD_MESH_RAK3401)
    0x239a0029, "3401_DFU", 0x247c4b09
#elif defined(CONFIG_BOARD_MESH_T096)
    0x239a0071, "T096_DFU", 0xa12a9bdd
#elif defined(CONFIG_BOARD_MESH_GAT562_30S)
    0x239a0029, "GAT562_DFU", 0x5dc733f2
#elif defined(CONFIG_BOARD_MESH_TOWER_V2)
    0x239a0071, "TOWER_V2_OTA", 0x77599936
#else
#error "Unqualified MeshCore native recovery board"
#endif
};

static bool intact_softdevice(const uint8_t *stack, size_t size)
{
    /* Include erased padding through the last page before the linked app.
     * Exclude the Nordic MBR, which can differ between installations. */
    static const uint8_t expected[32] = {
#ifdef MESH_NATIVE_S113
        0x51,0xcc,0x93,0x98,0xd5,0x29,0xcb,0x9f,0xac,0x29,0x4d,0x28,0xb2,0xdd,0xc9,0x34,
        0xf6,0xa7,0xf9,0x01,0xbe,0xc2,0xae,0x7e,0xea,0x36,0xbd,0xb5,0x61,0x1e,0xb9,0xa3
#else
        0x2e,0x31,0xca,0x4b,0xcb,0x7d,0x24,0x36,0x8e,0x9c,0xcc,0x1c,0x26,0xb6,0xd0,0xf4,
        0x0b,0x7a,0xea,0x26,0x89,0x61,0xfe,0x88,0x36,0xf9,0x3a,0x70,0xbe,0x57,0x66,0x95
#endif
    };
    uint8_t hash[32];

    return stack && size == MC_APP_START - MC_STACK_START &&
           mbedtls_sha256(stack, size, hash, 0) == 0 && !memcmp(hash, expected, sizeof(hash));
}

struct mc_recovery_state mc_recovery_inspect(const uint8_t *loader, size_t size,
                                             const uint8_t *stack, size_t stack_size)
{
    struct mc_recovery_state state = {0};

    if (!loader || size != MC_LOADER_SIZE) {
        return state;
    }
    const uint32_t sp = sys_get_le32(loader);
    const uint32_t reset = sys_get_le32(loader + 4);
    if (sp <= 0x20000000 || sp > 0x20040000 || (sp & 7) || !(reset & 1) ||
        reset < MC_LOADER_START || reset >= MC_LOADER_START + size) {
        return state;
    }

    /* USB recovery also works with older Adafruit loaders and absent S140.
     * For Bluetooth require the canonical OTAFIX image and continuity record
     * from OtaBootloaderUpdate.h. The image CRC covers the zeroed CRC field. */
    state.usb = true;
    const uint8_t *m = loader + size - 76;
    if (memcmp(m, "BLMFCRC1", 8) || sys_get_le16(m + 8) != 1 ||
        sys_get_le16(m + 10) != 44 || sys_get_le32(m + 12) != MC_LOADER_START ||
        sys_get_le32(m + 16) != size || sys_get_le32(m + 20) != model.id ||
        memcmp(m + 24, model.name, sizeof(model.name)) || memcmp(m + 44, "BLM2SOFT", 8) ||
        sys_get_le16(m + 52) != 2 || sys_get_le16(m + 54) != 32 ||
        sys_get_le16(m + 60) != MC_SD_FAMILY || sys_get_le16(m + 62) != MC_SD_FWID ||
        sys_get_le32(m + 64) != MC_APP_START || sys_get_le16(m + 68) != 1 ||
        sys_get_le16(m + 70) || sys_get_le32(m + 72)) {
        return state;
    }
    static const uint8_t zeros[4] = {0};
    uint32_t crc = crc32_ieee(loader, size - 36);
    crc = crc32_ieee_update(crc, zeros, sizeof(zeros));
    crc = crc32_ieee_update(crc, m + 44, 32);
    const uint32_t version = sys_get_le32(m + 56);
    if (crc != sys_get_le32(m + 40) || !(version & 0xff) || version == UINT32_MAX) {
        return state;
    }
    state.version = version;
    state.legacy = version >= 0x02041501 && intact_softdevice(stack, stack_size);
#ifndef MESH_NATIVE_S113
    state.secure = state.legacy && version == 0x020416ff && crc == model.dual_crc;
    if (!state.legacy && stack && stack_size == MC_APP_START - MC_STACK_START) {
        const struct zdfu_descriptor *d = zdfu_descriptor_find(loader, size);
        uint8_t hash[32];
        state.secure = d && !mbedtls_sha256(stack, (size_t)d->geometry[0] * 4096u, hash, 0)
                       && !memcmp(hash, d->resident, sizeof(hash));
    }
#endif
    return state;
}

uint8_t mc_recovery_magic(const struct mc_recovery_state *state, enum mesh_recovery_mode mode)
{
    /* OTAFIX src/dfu_entry.h and src/main.c. Never silently change modes. */
    switch (mode) {
    case MESH_RECOVERY_LEGACY: return state->legacy ? 0x72 : 0;
    case MESH_RECOVERY_SECURE: return state->secure ? 0xa8 : 0;
    case MESH_RECOVERY_USB:    return state->usb ? 0x57 : 0;
    default:                   return 0;
    }
}

bool mc_recovery_touch(bool *armed, uint32_t baud, bool dtr)
{
    const bool trigger = *armed && baud == 1200 && !dtr;
    *armed = baud == 1200 && dtr;
    return trigger;
}
