#include <zephyr/drivers/flash.h>
#include <zephyr/sys/byteorder.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include "native_storage.h"

Adafruit_LittleFS InternalFS;
Adafruit_LittleFS ExtraFS;

/* Adafruit's bundled LittleFS v1 allocates file buffers through these two
 * FreeRTOS hooks. Keep the native firmware on one C library heap. */
extern "C" void *pvPortMalloc(size_t bytes) { return malloc(bytes); }
extern "C" void vPortFree(void *p) { free(p); }

namespace {

constexpr uint32_t page = 4096;
constexpr uint32_t block = 128;
constexpr uint32_t primary_start = 0xed000;
constexpr uint32_t extra_start = 0xd4000;
constexpr uint32_t loader_start = 0xf4000;
static_assert(primary_start + 7 * page == loader_start);
static_assert(extra_start + 25 * page == primary_start);
static_assert(CONFIG_FLASH_LOAD_OFFSET + CONFIG_FLASH_LOAD_SIZE <= extra_start);
static_assert(LFS_DISK_VERSION == 0x00010001, "Requires the Adafruit LittleFS v1 layout");

const device *const flash = DEVICE_DT_GET(DT_CHOSEN(zephyr_flash_controller));
bool writable;

/* LittleFS v1 erases 128-byte blocks. Zephyr exposes physical 4 KiB
 * erase pages. Keep a separate page per volume under its filesystem lock,
 * as a read on one volume must never flush writes to another. */
struct Volume {
    const uint32_t start;
    const uint32_t pages;
    lfs_config config = {};
    alignas(4) uint8_t buffer[page];
    uint32_t cached = UINT32_MAX;
    bool dirty = false;
    bool failed = false;

    int commit() {
        if (failed) return LFS_ERR_IO;
        if (!dirty) return 0;
        if (!writable || cached >= pages) return LFS_ERR_IO;
        const uint32_t addr = start + cached * page;
        const auto *physical = reinterpret_cast<const uint8_t *>(addr);
        if (memcmp(buffer, physical, page)) {
            /* Do not erase live neighbors to fill previously blank blocks.
             * If any changed block is being reused, rewrite the entire page. */
            bool erase = false;
            for (unsigned i = 0; i < page && !erase; i += block) {
                if (!memcmp(buffer + i, physical + i, block)) continue;
                for (unsigned j = 0; j < block; ++j) {
                    if (physical[i + j] != 0xff) {
                        erase = true;
                        break;
                    }
                }
            }
            if (erase && flash_erase(flash, addr, page)) failed = true;
            for (unsigned i = 0; i < page && !failed; i += block) {
                if (memcmp(buffer + i, physical + i, block) &&
                    flash_write(flash, addr + i, buffer + i, block)) failed = true;
            }
            if (failed || memcmp(buffer, physical, page)) {
                failed = true;
                return LFS_ERR_IO;
            }
        }
        dirty = false;
        return 0;
    }

    uint8_t *load(lfs_block_t b, lfs_off_t off, lfs_size_t size) {
        if (failed || b >= pages * (page / block) || off > block || size > block - off)
            return nullptr;
        const unsigned index = b / (page / block);
        if (cached != index) {
            if (commit()) return nullptr;
            if (flash_read(flash, start + index * page, buffer, page)) {
                failed = true;
                return nullptr;
            }
            cached = index;
        }
        return buffer + (b % (page / block)) * block + off;
    }

    bool mount(Adafruit_LittleFS &fs) {
        config.context = this;
        config.read_size = config.prog_size = config.block_size = block;
        config.lookahead = 128;
        config.block_count = pages * (page / block);
        config.read = [](const lfs_config *c, lfs_block_t b, lfs_off_t off, void *data,
                         lfs_size_t size) -> int {
            auto *p = static_cast<Volume *>(c->context)->load(b, off, size);
            if (!p) return LFS_ERR_IO;
            memcpy(data, p, size);
            return 0;
        };
        config.prog = [](const lfs_config *c, lfs_block_t b, lfs_off_t off,
                         const void *data, lfs_size_t size) -> int {
            if (!writable) return LFS_ERR_IO;
            auto *vol = static_cast<Volume *>(c->context);
            auto *p = vol->load(b, off, size);
            if (!p) return LFS_ERR_IO;
            memcpy(p, data, size);
            vol->dirty = true;
            return 0;
        };
        config.erase = [](const lfs_config *c, lfs_block_t b) -> int {
            if (!writable) return LFS_ERR_IO;
            auto *vol = static_cast<Volume *>(c->context);
            auto *p = vol->load(b, 0, block);
            if (!p) return LFS_ERR_IO;
            memset(p, 0xff, block);
            vol->dirty = true;
            return 0;
        };
        config.sync = [](const lfs_config *c) {
            return static_cast<Volume *>(c->context)->commit();
        };
        if (!fs.begin(&config)) return false;
        /* lfs_mount() in this version does not enforce the stored geometry. */
        bool matched = false;
        for (unsigned i = 0; i < 2; ++i) {
            const auto *p = load(i, 0, block);
            if (!p) return false;
            if (memcmp(p + 40, "littlefs", 8)) continue;
            if (sys_get_le32(p + 28) != block ||
                sys_get_le32(p + 32) != config.block_count) return false;
            matched = true;
        }
        struct Allocation {
            uint32_t count;
            uint32_t used[25];
        } allocation = {config.block_count, {}};
        const auto visit = [](void *context, lfs_block_t b) -> int {
            auto &a = *static_cast<Allocation *>(context);
            if (b >= a.count) return LFS_ERR_CORRUPT;
            const uint32_t bit = 1u << (b % 32);
            if (a.used[b / 32] & bit) return LFS_ERR_CORRUPT;
            a.used[b / 32] |= bit;
            return 0;
        };
        return matched && !lfs_traverse(fs._getFS(), visit, &allocation) &&
               (allocation.used[0] & 3) == 3 && !failed;
    }

    int sync(Adafruit_LittleFS &fs) {
        fs._lockFS();
        lfs_t *lfs = fs._getFS();
        int rc = 0;
        for (auto *file = lfs->files; file && !rc; file = file->next) {
            if (file->flags & (LFS_F_WRITING | LFS_F_DIRTY))
                rc = lfs_file_sync(lfs, file);
        }
        if (!rc) rc = commit();
        fs._unlockFS();
        return rc;
    }
};

Volume primary{primary_start, 7};
Volume extra{extra_start, 25};

/* Reject non-identity page maps until the Arduino firmware has completed
 * any pending repair. Both BPG1 and BPG2 can record an all-good map. */
bool identity_map(const char *path)
{
    lfs_t *lfs = InternalFS._getFS();
    lfs_info info{};
    int err = lfs_stat(lfs, path, &info);
    if (err == LFS_ERR_NOENT) return true;
    if (err || info.type != LFS_TYPE_REG || (info.size != 16 && info.size != 20)) return false;
    lfs_file_t file{};
    if (lfs_file_open(lfs, &file, path, LFS_O_RDONLY)) return false;
    uint32_t data[5]{};
    const auto n = lfs_file_read(lfs, &file, data, info.size);
    if (lfs_file_close(lfs, &file) || n != static_cast<int>(info.size)) return false;
    const bool legacy = info.size == 16;
    const unsigned index = legacy ? 1 : 2;
    return data[0] == (legacy ? 0x31475042u : 0x32475042u) &&
           !data[index] && !data[index + 1] &&
           data[index + 2] == ~(data[0] ^ (legacy ? 0 : data[1]));
}

bool no_pending_switch()
{
    /* DfuExtraFs.h places a temporary root and a committed switch record
     * in a free physical page. Only the original firmware can resume it. */
    for (unsigned p = 1; p < extra.pages; ++p) {
        uint8_t data[76];
        if (flash_read(flash, extra.start + p * page, data, sizeof(data))) return false;
        if (!memcmp(data + 40, "littlefs", 8) && !memcmp(data + 64, "DFU1", 4)) return false;
    }
    return true;
}

} // namespace

extern "C" int native_storage_init()
{
    if (writable) return 0;
    if (!device_is_ready(flash)) return -ENODEV;
    flash_pages_info info{};
    if (flash_get_page_info_by_offs(flash, extra_start, &info) ||
        info.size != page || info.start_offset != extra_start) return -ENOTSUP;
    /* Validate both original volumes with all erase/program requests refused.
     * Never format a failed mount, even when every byte looks blank. */
    if (!primary.mount(InternalFS) ||
        !identity_map("/extrafs.badpages") || !identity_map("/extrafs.badpages.bak") ||
        !no_pending_switch() || !extra.mount(ExtraFS)) {
        ExtraFS.end();
        InternalFS.end();
        return -EIO;
    }
    writable = true;
    return 0;
}

extern "C" int native_storage_sync()
{
    if (!writable) return 0;
    return primary.sync(InternalFS) || extra.sync(ExtraFS) ? -EIO : 0;
}
