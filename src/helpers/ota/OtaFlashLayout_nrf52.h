#pragma once

// Shared OTA flash-layout constants for the nRF52840 single-slot delta-apply path.
//
// The running app occupies [APP_BASE, app_end]. Internal ExtraFS, when actually used, starts at
// 0xD4000; primary InternalFS starts at 0xED000. MeshCore derives the safe staging ceiling from the
// linked application region and secondary-storage type, bottom-aligns the `.mota` below it, and passes
// the choice to a capable bootloader in GPREGRET2. APP_BASE is linked for the selected S113 or S140.
// The bootloader independently uses DFU_BANK_0_REGION_START.

#include <stdint.h>
#include "OtaPreApp.h"

// Preserve the internal bootloader-update identity and hybrid fallback.
// Only application receivers with the dedicated retained handoff can opt in.
#if defined(NRF52_PLATFORM) && defined(OTA_HYBRID_RAM_STORE) && defined(OTA_FLASH_STORE) && !defined(OTA_SEEDER_ONLY) && (!defined(MESH_GP37_STANDARD_PACK) || defined(MOTA_SD06_BOARD))
#if defined(T1000_E)
#define MOTA_TRACKER_STAGE 0x55u
#define MOTA_TRACKER_STAGE_MARKER "MCT1OTA1"
#elif defined(MESH_TRACKER_X1)
#define MOTA_TRACKER_STAGE 0x56u
#define MOTA_TRACKER_STAGE_MARKER "MCX1OTA1"
#endif
#endif

namespace mesh {
namespace ota {

static const uint32_t MOTA_NRF52_APP_BASE_S113_V7 = 0x0001C000u;
static const uint32_t MOTA_NRF52_APP_BASE_S140_V6 = 0x00026000u;
static const uint32_t MOTA_NRF52_APP_BASE_S140_V7 = 0x00027000u;
inline bool mota_nrf52_supported_app_base(uint32_t base) {
#if defined(MESH_NRF52_S113)
  return base == MOTA_NRF52_APP_BASE_S113_V7;
#else
  return base == MOTA_NRF52_APP_BASE_S140_V6 || base == MOTA_NRF52_APP_BASE_S140_V7;
#endif
}
#if defined(MOTA_NRF52_TEST_APP_BASE)
inline uint32_t mota_nrf52_app_base() { return MOTA_NRF52_TEST_APP_BASE; }
#elif defined(NRF52_PLATFORM)
extern "C" uint32_t __flash_arduino_start[];       // nrf52_common.ld: ORIGIN(FLASH)
extern "C" uint32_t __flash_arduino_end[];         // nrf52_common.ld: ORIGIN(FLASH) + LENGTH(FLASH)
extern "C" const uint8_t g_meshcore_internal_extrafs __attribute__((weak));
inline uint32_t mota_nrf52_app_base() {
  return (uint32_t)(uintptr_t)__flash_arduino_start;
}
#elif defined(MESH_NRF52_S113)
inline uint32_t mota_nrf52_app_base() { return MOTA_NRF52_APP_BASE_S113_V7; }
#else
inline uint32_t mota_nrf52_app_base() { return MOTA_NRF52_APP_BASE_S140_V6; }
#endif
static const uint32_t MOTA_NRF52_EXTRAFS_START = 0x000D4000u;
// Bootloader-update-capable XIAO builds deliberately end the linked application here. The following
// 40 KiB is reserved as internal scratch while OTAFIX copies a verified QSPI image into its own
// 0xF4000..0xFE000 region. Ordinary nRF52 builds continue to use the 0xED000 application ceiling.
static const uint32_t MOTA_NRF52_BOOT_SCRATCH_START = 0x000E0000u;
static const uint32_t MOTA_NRF52_BOOT_SCRATCH_END   = 0x000EA000u;
static const uint32_t MOTA_NRF52_APP_END        = 0x000ED000u;
// Internal-only targets do not reserve a second scratch bank. Their exact
// 41,330-byte v3 package shares the normal bottom-aligned internal OTA store.
// Under the 0xED000 filesystem ceiling it occupies eleven pages beginning at
// 0xE2000; OTAFIX compacts the payload forward within this same slot before
// handing that page-aligned source to the MBR. Admission requires a trustworthy
// live EndF proving the running application ends at or below this address.
static const uint32_t MOTA_NRF52_BOOT_CONTAINER_SIZE = 41330u;
static const uint32_t MOTA_NRF52_SHARED_BOOT_STAGE_START = 0x000E2000u;
static const uint32_t MOTA_NRF52_STAGE_CEILING_LEGACY   = MOTA_NRF52_EXTRAFS_START;
static const uint32_t MOTA_NRF52_STAGE_CEILING_EXPANDED = MOTA_NRF52_APP_END;
// Compatibility name for code that refers to the fixed lower boundary. New staging code must use an
// explicit ceiling so it cannot accidentally cross an Internal ExtraFS.
static const uint32_t MOTA_NRF52_FS_START   = MOTA_NRF52_EXTRAFS_START;
static const uint32_t MOTA_NRF52_FLASH_PAGE = 4096u;
// The hybrid linker enables spill support. A live bootloader capability
// check is still required before reserving any pages.
#if defined(OTA_HYBRID_RAM_STORE) && defined(OTA_SETTINGS_SPILL)
#define MOTA_SETTINGS_ENABLED 1
#else
#define MOTA_SETTINGS_ENABLED 0
#endif
// Seven InternalFS pages, with the first permanently excluded (superblock).
// The bootloader saves the two shift pages in its own RAM before applying
// the patch. Only overflow beyond those pages needs a filesystem reservation.
static const uint32_t MOTA_NRF52_WORK_SPILL = 2u * MOTA_NRF52_FLASH_PAGE;
static const uint32_t MOTA_NRF52_MAX_SETTINGS_SPILL =
    MOTA_NRF52_WORK_SPILL + 6u * MOTA_NRF52_FLASH_PAGE;
#if defined(MOTA_PREAPP_PAGES)
#if !MOTA_SETTINGS_ENABLED
#error "Pre-application storage requires hybrid staging and settings spill"
#endif
static_assert(MOTA_PREAPP_END == (MOTA_PREAPP_PAGES == 38 ? MOTA_NRF52_APP_BASE_S140_V7 : MOTA_NRF52_APP_BASE_S140_V6) &&
              MOTA_PREAPP_BYTES == MOTA_PREAPP_PAGES * MOTA_NRF52_FLASH_PAGE,
              "fixed split layout changed");
#if defined(MESH_GP37_STANDARD_PACK)
static constexpr uint32_t MOTA_NRF52_PREAPP_SPILL = MOTA_FULL_SPILL;
#elif defined(MESH_GP37_LOCAL_PACK)
static constexpr uint32_t MOTA_NRF52_PREAPP_SPILL = MOTA_PACKED_SPILL;
#else
static constexpr uint32_t MOTA_NRF52_PREAPP_SPILL = MOTA_PREAPP_BYTES + MOTA_LOW_RAM_BYTES;
#endif
#else
static constexpr uint32_t MOTA_NRF52_PREAPP_SPILL = 0;
#endif
static const uint32_t MOTA_NRF52_CONTAINER_MIN_SIZE = 8u + 197u + 5u;
static const uint8_t  GPREGRET_OTA_APPLY    = 0x6Au;        // distinct from DFU magics 0x57/0x4E/0xA8
static const uint8_t  GPREGRET_OTA_BOOTLOADER_UPDATE = 0x6Bu;
static const uint8_t  GPREGRET2_OTA_STAGE_LEGACY   = 0xD4u;
static const uint8_t  GPREGRET2_OTA_STAGE_EXPANDED = 0xEDu;
static const uint8_t  GPREGRET2_OTA_STAGE_QSPI     = 0x51u;
static const uint8_t  GPREGRET2_OTA_STAGE_RAK15001 = 0x52u;
static const uint8_t  GPREGRET2_OTA_STAGE_HEADER_W25 = 0x54u;
static const uint8_t  GPREGRET2_OTA_STAGE_SD       = 0x53u;
// Snapshot-only sources. Neither selector authorizes raw mOTA staging.
static const uint8_t  MOTA_SLOT_MEDIA_T1000        = 0x55u;
static const uint8_t  MOTA_SLOT_MEDIA_X1           = 0x56u;
static const uint8_t  MOTA_SLOT_MEDIA_T1000_DEFLATE = 0x57u;
static const uint8_t  MOTA_SLOT_MEDIA_X1_DEFLATE   = 0x58u;
static const uint8_t  GPREGRET2_OTA_STAGE_HYBRID   = 0xA6u;

// Fixed SRAM reserved by the dedicated internal-only mOTA linker. A hybrid
// container is one logical stream: a page-aligned flash prefix followed by a
// reset-retained suffix at this address.
static const uint32_t MOTA_NRF52_HYBRID_RAM_START = 0x20030000u;
static const uint32_t MOTA_NRF52_HYBRID_RAM_SIZE  = 0x00010000u;

#if defined(MOTA_PREAPP_PAGES)
inline uint8_t mota_nrf52_preapp_pages(uint32_t ram_len, uint32_t available) {
  const uint32_t start = MOTA_NRF52_HYBRID_RAM_SIZE + MOTA_NRF52_WORK_SPILL;
  if (ram_len <= start) return 0;
#if defined(MESH_GP37_STANDARD_PACK)
  if (available != mota_local_spill()) return 0;
#elif defined(MESH_GP37_LOCAL_PACK)
  if (available != MOTA_PACKED_SPILL) return 0;
#elif MOTA_PREAPP_PAGES >= 37
  if (available != MOTA_NRF52_PREAPP_SPILL &&
      available != MOTA_PREAPP_END - MOTA_GP37_ZEPHYR_BEGIN + MOTA_LOW_RAM_BYTES)
    return 0;
#else
  if (available != MOTA_PREAPP_BYTES) return 0;
#endif
  const uint32_t extra = ram_len - start;
  return extra >= available ? available / MOTA_NRF52_FLASH_PAGE : 1u + (extra - 1u) / MOTA_NRF52_FLASH_PAGE;
}
#endif

inline uint8_t mota_nrf52_flash_stage_handoff(uint32_t effective_stage_ceiling) {
  if (effective_stage_ceiling == MOTA_NRF52_STAGE_CEILING_EXPANDED)
    return GPREGRET2_OTA_STAGE_EXPANDED;
  return GPREGRET2_OTA_STAGE_LEGACY;
}

// Firmware without a valid EndF and older host tooling fall back to this conservative apply workspace.
// New motatool builds read the firmware's appended layout record and derive memory_size from the actual
// staged-container start; the app and bootloader both validate that per-patch value before writing.
static const uint32_t MOTA_NRF52_FALLBACK_INPLACE_MEMORY = 0x00098000u;  // 608 KB

// Bootloader flash region (nRF52840: 40 KiB ending just below the CF2/MBR-params pages). The app scans
// this for the bootloader capability marker (OtaBlInfo.h) to know whether THIS device's bootloader can
// actually apply a .mota before staging+approving+rebooting.
static const uint32_t MOTA_NRF52_BL_START = 0x000F4000u;
static const uint32_t MOTA_NRF52_BL_END   = 0x000FE000u;

inline uint32_t mota_nrf52_application_ceiling() {
#if defined(OTA_QSPI_BOOTLOADER_UPDATE)
  return MOTA_NRF52_BOOT_SCRATCH_START;
#else
  return MOTA_NRF52_APP_END;
#endif
}

// Compile-time layout-ordering invariants. If a constant above is edited inconsistently these fail the
// BUILD rather than silently letting a stage/apply corrupt the filesystem (user prefs) or the app.
static_assert((MOTA_NRF52_APP_BASE_S140_V6 % MOTA_NRF52_FLASH_PAGE) == 0, "S140 v6 base must be page-aligned");
static_assert((MOTA_NRF52_APP_BASE_S140_V7 % MOTA_NRF52_FLASH_PAGE) == 0, "S140 v7 base must be page-aligned");
static_assert((MOTA_NRF52_STAGE_CEILING_LEGACY % MOTA_NRF52_FLASH_PAGE) == 0,
              "legacy staging ceiling must be page-aligned");
static_assert((MOTA_NRF52_STAGE_CEILING_EXPANDED % MOTA_NRF52_FLASH_PAGE) == 0,
              "expanded staging ceiling must be page-aligned");
static_assert((MOTA_NRF52_SHARED_BOOT_STAGE_START % MOTA_NRF52_FLASH_PAGE) == 0,
              "shared bootloader stage start must be page-aligned");
static_assert(((MOTA_NRF52_APP_END - MOTA_NRF52_BOOT_CONTAINER_SIZE) &
               ~(MOTA_NRF52_FLASH_PAGE - 1u)) == MOTA_NRF52_SHARED_BOOT_STAGE_START,
              "exact bootloader container must bottom-align at E2000");
static_assert(MOTA_NRF52_APP_END - MOTA_NRF52_SHARED_BOOT_STAGE_START == 0xB000u,
              "shared bootloader slot must be exactly eleven pages");
static_assert(MOTA_NRF52_STAGE_CEILING_LEGACY < MOTA_NRF52_STAGE_CEILING_EXPANDED,
              "legacy staging ceiling must precede expanded ceiling");
static_assert(MOTA_NRF52_BOOT_SCRATCH_END - MOTA_NRF52_BOOT_SCRATCH_START == 0xA000u,
              "bootloader scratch must be exactly one padded bootloader region");
static_assert(MOTA_NRF52_BOOT_SCRATCH_END <= MOTA_NRF52_APP_END,
              "bootloader scratch must remain below InternalFS");
static_assert(MOTA_NRF52_STAGE_CEILING_EXPANDED < MOTA_NRF52_BL_START,
              "staging and filesystems must end below the bootloader");
static_assert(MOTA_NRF52_BL_START < MOTA_NRF52_BL_END,    "bootloader region must be non-empty");
static_assert(MOTA_NRF52_APP_BASE_S140_V7 + MOTA_NRF52_FALLBACK_INPLACE_MEMORY <=
                  MOTA_NRF52_STAGE_CEILING_LEGACY,
              "fallback workspace must end at or below the legacy staging ceiling");

// Pure policy helper. Actual internal ExtraFS use always wins and keeps the legacy ceiling. Otherwise
// either supported linker region may safely reclaim through InternalFS at 0xED000. This handles
// repeaters, XIAO/QSPI companions, and future boards without maintaining a board-name allowlist. Unknown
// linker geometry falls back to the legacy ceiling.
inline uint32_t mota_nrf52_stage_ceiling_for_layout(uint32_t linked_app_end,
                                                     bool uses_internal_extrafs) {
  if (uses_internal_extrafs) return MOTA_NRF52_STAGE_CEILING_LEGACY;
  if (linked_app_end == MOTA_NRF52_APP_END ||
      linked_app_end == MOTA_NRF52_BOOT_SCRATCH_START ||
      linked_app_end == MOTA_NRF52_EXTRAFS_START)
    return MOTA_NRF52_STAGE_CEILING_EXPANDED;
  return MOTA_NRF52_STAGE_CEILING_LEGACY;
}

inline uint32_t mota_nrf52_layout_stage_ceiling() {
#if defined(MOTA_NRF52_TEST_LAYOUT_STAGE_CEILING)
  return MOTA_NRF52_TEST_LAYOUT_STAGE_CEILING;
#elif defined(NRF52_PLATFORM)
  // DataStore.cpp defines this symbol only for a companion that really constructs internal ExtraFS.
  // An undefined weak symbol has address zero, so other roles do not inherit nrf52_base's broad EXTRAFS
  // feature define as a false-positive storage reservation.
  const bool uses_internal_extrafs = (uintptr_t)&g_meshcore_internal_extrafs != 0u;
  return mota_nrf52_stage_ceiling_for_layout((uint32_t)(uintptr_t)__flash_arduino_end,
                                              uses_internal_extrafs);
#else
  // Native callers use the explicit-ceiling helpers below; keep the no-argument fallback conservative.
  return MOTA_NRF52_STAGE_CEILING_LEGACY;
#endif
}

inline bool mota_nrf52_stage_ceiling_valid(uint32_t stage_ceiling) {
  return stage_ceiling == MOTA_NRF52_STAGE_CEILING_LEGACY ||
         stage_ceiling == MOTA_NRF52_STAGE_CEILING_EXPANDED;
}

inline bool mota_nrf52_layout_valid(uint32_t app_base, uint32_t stage_ceiling) {
  return mota_nrf52_stage_ceiling_valid(stage_ceiling) &&
         (app_base % MOTA_NRF52_FLASH_PAGE) == 0 && app_base < stage_ceiling;
}

inline bool mota_nrf52_layout_valid(uint32_t app_base) {
  return mota_nrf52_layout_valid(app_base, mota_nrf52_layout_stage_ceiling());
}

// Validate the five sizes encoded at the start of a detools in-place patch
// before an external SD/QSPI handoff is approved. External media leaves the
// complete application region available as workspace; the bootloader repeats
// these checks before its first destructive write.
inline bool mota_nrf52_external_patch_geometry_valid(uint32_t memory, uint32_t segment,
                                                       uint32_t shift, uint32_t from,
                                                       uint32_t to, uint32_t workspace_span,
                                                       uint32_t running_image_size,
                                                       uint32_t target_image_size) {
  return memory != 0 && memory <= workspace_span && segment == MOTA_NRF52_FLASH_PAGE &&
         shift <= memory && shift % segment == 0 && from <= memory - shift &&
         from == running_image_size && to == target_image_size && to <= memory;
}

inline uint32_t mota_nrf52_stage_capacity(uint32_t app_base, uint32_t app_end,
                                           uint32_t stage_ceiling) {
  if (!mota_nrf52_layout_valid(app_base, stage_ceiling) || app_end < app_base ||
      app_end > stage_ceiling || app_end > UINT32_MAX - (MOTA_NRF52_FLASH_PAGE - 1u)) return 0;
  const uint32_t first_free_page =
      (app_end + MOTA_NRF52_FLASH_PAGE - 1u) & ~(MOTA_NRF52_FLASH_PAGE - 1u);
  return first_free_page <= stage_ceiling ? stage_ceiling - first_free_page : 0;
}

// Choose the erase-protection floor used while receiving/reopening an internal
// flash container. A valid EndF provides the exact live-image extent. Legacy
// app-only builds may opt into the conservative rescue fallback; a shared
// internal bootloader-update build passes refuse_without_endf=true for every
// package kind because its normal app linker may extend through 0xED000.
inline bool mota_nrf52_protected_app_end(uint32_t app_base,
                                          uint32_t stage_ceiling,
                                          bool firmware_info_valid,
                                          uint32_t firmware_image_size,
                                          bool refuse_without_endf,
                                          uint32_t& out_app_end) {
  if (!mota_nrf52_layout_valid(app_base, stage_ceiling)) return false;
  if (firmware_info_valid) {
    if (firmware_image_size > UINT32_MAX - app_base) return false;
    out_app_end = app_base + firmware_image_size;
  } else {
    if (refuse_without_endf) return false;
    if (MOTA_NRF52_FALLBACK_INPLACE_MEMORY > UINT32_MAX - app_base) return false;
    out_app_end = app_base + MOTA_NRF52_FALLBACK_INPLACE_MEMORY;
  }
  return out_app_end >= app_base && out_app_end <= stage_ceiling;
}

// Bound a staged header's untrusted total before any caller uses that value as
// a memory-mapped parse length. Subtraction is safe only after start<=ceiling.
inline bool mota_nrf52_container_span_valid(uint32_t start,
                                             uint32_t stage_ceiling,
                                             uint32_t total_size,
                                             uint32_t minimum_size) {
  return start <= stage_ceiling && total_size >= minimum_size &&
         total_size <= stage_ceiling - start;
}

inline bool mota_nrf52_target_image_fits(uint32_t app_base, uint32_t image_size,
                                         uint32_t application_ceiling) {
  return image_size != 0 && app_base < application_ceiling &&
         image_size <= application_ceiling - app_base;
}

// Internal in-place patches use whichever address the bottom-aligned container
// actually starts at as their destructive workspace ceiling. A normal delta
// may be larger than the boot package's eleven-page shared slot and start
// below E2000; that remains safe when both the encoded detools memory and the
// reconstructed application stop below their independent limits.
inline bool mota_nrf52_internal_patch_workspace_valid(uint32_t memory_size,
                                                        uint32_t app_base,
                                                        uint32_t mota_start,
                                                        uint32_t target_image_size,
                                                        uint32_t application_ceiling) {
  return memory_size != 0 && mota_start >= app_base &&
         memory_size <= mota_start - app_base &&
         mota_nrf52_target_image_fits(app_base, target_image_size,
                                      application_ceiling);
}

// Plan where to stage a received `.mota` of `total_size` bytes. It is placed bottom-aligned within the
// highest flash page below stage_ceiling (the bootloader scans downward from there), and it must sit
// ENTIRELY above the running image and below the filesystem region (ExtraFS/InternalFS - where user prefs
// live, assumed immutable). The apply path separately verifies the patch's own detools memory_size ends
// at or below this planned start before it marks the package approved.
// Returns false (and leaves out_start untouched) if it does not fit. This is the SINGLE place the FS
// ceiling + app-collision bounds are enforced; begin()/reopen() both go through it. Pure - no flash I/O -
// so it is unit-tested natively in test/test_ota/test_ota_flashplan.cpp.
inline bool mota_nrf52_stage_plan(uint32_t total_size, uint32_t app_base, uint32_t app_end,
                                  uint32_t stage_ceiling, uint32_t& out_start) {
  if (!mota_nrf52_layout_valid(app_base, stage_ceiling) || app_end < app_base ||
      app_end > stage_ceiling) return false;
  const uint32_t capacity = stage_ceiling - app_base;
  if (total_size < 13 || total_size > capacity) return false; // 13 = header(8)+trailer(5)
  uint32_t start = (stage_ceiling - total_size) & ~(MOTA_NRF52_FLASH_PAGE - 1);   // bottom-align down
  if (start < app_end) return false;                            // would overlap the running app
  out_start = start;
  return true;
}

// Privileged shared-slot admission. Unlike ordinary rescue staging, this
// requires the caller to have a trustworthy live EndF (`app_end` is exact),
// accepts only the fixed v3 package size, and proves the dynamic slot is wholly
// above the running image before any erase/write begins.
inline bool mota_nrf52_shared_boot_stage_plan(uint32_t total_size,
                                               uint32_t app_base,
                                               bool firmware_info_valid,
                                               uint32_t app_end,
                                               uint32_t& out_start) {
  uint32_t start;
  if (!firmware_info_valid || total_size != MOTA_NRF52_BOOT_CONTAINER_SIZE ||
      !mota_nrf52_stage_plan(total_size, app_base, app_end,
                             MOTA_NRF52_APP_END, start) ||
      start != MOTA_NRF52_SHARED_BOOT_STAGE_START)
    return false;
  out_start = start;
  return true;
}

inline bool mota_nrf52_stage_plan(uint32_t total_size, uint32_t app_base, uint32_t app_end,
                                  uint32_t& out_start) {
  return mota_nrf52_stage_plan(total_size, app_base, app_end,
                               mota_nrf52_layout_stage_ceiling(), out_start);
}

// Plan the exact split used by a hybrid-capable profile for every application
// delta larger than one page. Reserve as little flash as possible (but always
// one complete page for the header/manifest/approval), leaving the largest
// possible detools workspace below it. The remainder is the reset-retained
// SRAM suffix.
inline bool mota_nrf52_hybrid_stage_plan(uint32_t total_size,
                                          uint32_t app_base,
                                          uint32_t app_end,
                                          uint32_t stage_ceiling,
                                          uint32_t& out_start,
                                          uint32_t& out_flash_len,
                                          uint32_t& out_ram_len,
                                          uint32_t image_size = 0, uint32_t spill_limit = 0) {
  if (stage_ceiling != MOTA_NRF52_STAGE_CEILING_EXPANDED ||
      !mota_nrf52_supported_app_base(app_base) ||
      !mota_nrf52_layout_valid(app_base, stage_ceiling) ||
      app_end < app_base || app_end > stage_ceiling ||
      total_size < MOTA_NRF52_CONTAINER_MIN_SIZE) {
    return false;
  }

  uint32_t flash_needed = total_size > MOTA_NRF52_HYBRID_RAM_SIZE
      ? total_size - MOTA_NRF52_HYBRID_RAM_SIZE : 0u;
  if (flash_needed < MOTA_NRF52_FLASH_PAGE)
    flash_needed = MOTA_NRF52_FLASH_PAGE;
  if (flash_needed > UINT32_MAX - (MOTA_NRF52_FLASH_PAGE - 1u))
    return false;
  uint32_t flash_len =
      (flash_needed + MOTA_NRF52_FLASH_PAGE - 1u) &
      ~(MOTA_NRF52_FLASH_PAGE - 1u);
  // Only borrow storage if the normal split overlaps the smallest legal
  // detools workspace (two pages of shift and room for the complete target).
  // The radio and packager derive this boundary from the same two images.
  if (spill_limit) {
    const uint32_t pg = MOTA_NRF52_FLASH_PAGE;
    if (spill_limit > MOTA_NRF52_MAX_SETTINGS_SPILL + MOTA_NRF52_PREAPP_SPILL ||
        (spill_limit > MOTA_NRF52_MAX_SETTINGS_SPILL && app_base != MOTA_PREAPP_END) ||
        spill_limit % pg || !image_size ||
        image_size > stage_ceiling - app_base) return false;
    uint32_t floor = app_end + 2u * pg;
    if (floor < app_base + image_size) floor = app_base + image_size;
    floor = (floor + pg - 1u) & ~(pg - 1u);
    if (floor >= stage_ceiling) return false;
    if (flash_len > stage_ceiling - floor) flash_len = stage_ceiling - floor;
  }
  if (flash_len >= total_size || flash_len > stage_ceiling - app_end)
    return false;

  const uint32_t start = stage_ceiling - flash_len;
  const uint32_t ram_len = total_size - flash_len;
  if (start < app_end || ram_len == 0u ||
      ram_len > MOTA_NRF52_HYBRID_RAM_SIZE + spill_limit)
    return false;

  out_start = start;
  out_flash_len = flash_len;
  out_ram_len = ram_len;
  return true;
}

// Durable internal-store cancellation has to work even when the live
// OtaStore object is empty (for example, autofetch is off after a reboot). It
// also has to invalidate every older bottom-aligned header: invalidating only
// the highest container could expose a larger stale container below it on the
// next reopen scan. Keep the page walk and layout recognition pure so native
// tests can exercise fresh-object and multiple-header cases without nRF flash.
typedef bool (*MotaNrf52ReadStagedHeader)(void* context, uint32_t address,
                                          uint32_t& total_size);
typedef bool (*MotaNrf52InvalidateStagedHeader)(void* context,
                                                uint32_t address);

inline bool mota_nrf52_staged_header_matches_layout(
    uint32_t address, uint32_t total_size, uint32_t app_base,
    uint32_t app_end, uint32_t effective_stage_ceiling) {
  uint32_t planned = 0;
  if (mota_nrf52_stage_plan(total_size, app_base, app_end,
                            effective_stage_ceiling, planned) &&
      planned == address) {
    return true;
  }

  uint32_t hybrid_flash_len = 0, hybrid_ram_len = 0;
  if (effective_stage_ceiling == MOTA_NRF52_STAGE_CEILING_EXPANDED &&
      mota_nrf52_hybrid_stage_plan(
          total_size, app_base, app_end, effective_stage_ceiling,
          planned, hybrid_flash_len, hybrid_ram_len) &&
      planned == address) {
    return true;
  }

  // A device that moved from the legacy D4000 ceiling to the expanded ED000
  // ceiling can still contain an older, otherwise reopenable legacy header.
  // The expanded layout has no filesystem in that range, so it is safe to
  // invalidate both geometries. A legacy-only build never scans above D4000.
  return effective_stage_ceiling == MOTA_NRF52_STAGE_CEILING_EXPANDED &&
         mota_nrf52_stage_plan(total_size, app_base, app_end,
                               MOTA_NRF52_STAGE_CEILING_LEGACY, planned) &&
         planned == address;
}

inline bool mota_nrf52_discard_staged_headers(
    uint32_t app_base, uint32_t app_end, uint32_t effective_stage_ceiling,
    void* context, MotaNrf52ReadStagedHeader read_header,
    MotaNrf52InvalidateStagedHeader invalidate_header,
    uint32_t* invalidated_count = nullptr) {
  if (invalidated_count) *invalidated_count = 0;
  if (!read_header || !invalidate_header ||
      !mota_nrf52_layout_valid(app_base, effective_stage_ceiling) ||
      app_end < app_base || app_end > effective_stage_ceiling) {
    return false;
  }

  bool ok = true;
  uint32_t count = 0;
  uint32_t address = effective_stage_ceiling - MOTA_NRF52_FLASH_PAGE;
  while (address >= app_end) {
    uint32_t total_size = 0;
    if (read_header(context, address, total_size) &&
        total_size >= MOTA_NRF52_CONTAINER_MIN_SIZE &&
        mota_nrf52_staged_header_matches_layout(
            address, total_size, app_base, app_end,
            effective_stage_ceiling)) {
      if (invalidate_header(context, address)) {
        ++count;
      } else {
        ok = false;
      }
    }
    if (address < MOTA_NRF52_FLASH_PAGE) break;
    address -= MOTA_NRF52_FLASH_PAGE;
  }
  if (invalidated_count) *invalidated_count = count;
  return ok;
}

} // namespace ota
} // namespace mesh
