#if defined(OTA_BOOTLOADER_MIGRATION)
#if !defined(NRF52_PLATFORM) || !defined(ENABLE_OTA)
#error Bootloader migration requires nRF52 OTA infrastructure firmware
#endif

#include "BootloaderMigration.h"

#include "BootloaderMigrationPolicy.h"
#include "BootloaderMigrationResource.h"
#ifdef OTA_BOOTLOADER_TAIL
#include "BootloaderTail.h"
#endif
#include "OtaSelf.h"
#if defined(MESH_GP37_STANDARD_PACK)
#include "OtaResident.h"
#ifndef OTA_BOOTLOADER_TAIL
#error "SD06 migration requires a verified disposable installer"
#endif
#endif
#include "../nrf52/SoftDeviceState.h"

#include <Arduino.h>
#include <SHA256.h>
#include <nrf.h>
#include <nrf_mbr.h>
#include <nrf_sdm.h>
#include <nrf_soc.h>
#include <stdio.h>
#include <string.h>

namespace mesh {
namespace ota {
static_assert(migration::ACL_READ_DENIED == ACL_ACL_PERM_READ_Msk, "ACL read permission bit");
static_assert(migration::ACL_WRITE_DENIED == ACL_ACL_PERM_WRITE_Msk, "ACL write permission bit");
namespace {
#ifdef OTA_BOOTLOADER_TAIL
const uint8_t *verified_tail(SelfFwInfo &app) {
  const uint32_t base = mota_nrf52_app_base();
  const uintptr_t limit = reinterpret_cast<uintptr_t>(__flash_arduino_end);
  if (limit <= base || limit > migration::APP_CEILING) return nullptr;
  const auto *settings = reinterpret_cast<const volatile uint32_t *>(migration::SETTINGS_BASE);
  const auto *image = reinterpret_cast<const uint8_t *>(base);
  const uint32_t bank = settings[2];
  // Avoid a full firmware scan on every ordinary boot. Never trust the bank
  // length to select the source without independently verifying both EndFs.
  if (bank < installer::TAIL_SIZE || bank > limit - base ||
      !installer::recorded(image, bank - installer::TAIL_SIZE, settings) ||
      !ota_self_firmware(app) || !app.valid) return nullptr;
  return installer::candidate(image, app.image_len, limit - base, settings, migration_package_sha256);
}

bool tail_available = false;
#endif
#if defined(MESH_GP37_STANDARD_PACK)
// Check the installed stack itself, even when upgrading an older loader
// with no SD06 capability record. A loan can include the S140 header.
bool migration_stack_ready() {
  if (ota_s140_loan || ota_full_loan || !mesh_nrf52_has_s140()) return false;
  uint8_t digest[32];
  mh32(digest, reinterpret_cast<const uint8_t *>(RESIDENT_START), RESIDENT_S140_SIZE);
  return !memcmp(digest, S140_SHA256, sizeof(digest));
}
#endif
bool pending = false;
bool automatic_attempted = false;
bool automatic_blocked = false;
constexpr uint32_t AUTOMATIC_DELAY_MS = 70000u;
constexpr uint8_t ATTEMPT_MARKER = 0xD0;
uint32_t armed_at = 0;
uint8_t last_result = 0;
bool result_is_current = false;
bool already_installed = false;
FILESYSTEM *state_fs = nullptr;
uint8_t firmware_hash[32] = {};
MigrationAutoLock automatic_lock = MigrationAutoLock::Unavailable;
bool firmware_identified = false;
migration::InstalledVariant automatic_variant = migration::InstalledVariant::Unknown;
bool loader_excluded = false;

// The pinned framework's historical SVC wrapper has no memory clobber or IPA
// barrier. The MBR reads this pointed-to command after exception entry, which
// must remain visible to the compiler even under whole-program optimization.
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wreturn-type"
__attribute__((naked, noipa)) uint32_t migration_mbr_command(sd_mbr_command_t *) {
  __asm volatile("svc %0\n"
                 "bx lr"
                 :
                 : "I"(SD_MBR_COMMAND)
                 : "r0", "memory");
}
#pragma GCC diagnostic pop

void hex8(const uint8_t *value, char output[17]) {
  static const char digits[] = "0123456789ABCDEF";
  for (unsigned i = 0; i < 8; ++i) {
    output[2 * i] = digits[value[i] >> 4];
    output[2 * i + 1] = digits[value[i] & 15];
  }
  output[16] = 0;
}

void hash_region(uint32_t address, uint32_t size, uint8_t output[32]) {
  SHA256 hash;
  hash.reset();
  uint8_t buffer[128];
  const volatile uint8_t *source = reinterpret_cast<const volatile uint8_t *>(address);
  while (size) {
    const uint32_t take = size < sizeof(buffer) ? size : sizeof(buffer);
    for (uint32_t i = 0; i < take; ++i)
      buffer[i] = source[i];
    hash.update(buffer, take);
    source += take;
    size -= take;
  }
  hash.finalize(output, 32);
}

bool installed_up_to_date() {
  OtaBootloaderIdentity installed;
  return ota_bootloader_identity_from_image(
             reinterpret_cast<const uint8_t *>(migration::BOOT_BASE), migration::BOOT_SIZE, installed) &&
         migration::installed_up_to_date(installed, migration_board_id, migration_device_name,
                                         migration_boot_version, mota_nrf52_app_base(),
                                         migration_softdevice_fwid);
}

bool qualified_legacy_hash(const uint8_t digest[32]) {
  return migration::legacy_digest_allowed(digest, migration_stock_sha256,
                                          migration_stock_count) ||
         (migration_has_legacy && memcmp(digest, migration_legacy_sha256, 32) == 0);
}

#if defined(OTA_BOOTLOADER_COMPACT_SOURCES) || defined(MESH_GP37_STANDARD_PACK)
static bool known_compact_source(const uint8_t digest[32]) {
#ifdef OTA_BOOTLOADER_NO_COMPACT_HISTORY
  (void)digest;
  return false;
#else
  return migration::legacy_digest_allowed(digest, migration_compact_sha256,
      sizeof(migration_compact_sha256) / sizeof(migration_compact_sha256[0]));
#endif
}
#endif

// Some normal OTAFIX releases omit INFO_UF2.TXT just like some recovery
// builds. Only an exact, board-specific release digest can fill that gap.
// The caller still checks the modern manifest, CRC, identity and layout.
migration::InstalledVariant reviewed_variant(const uint8_t *boot,
                                              const OtaBootloaderIdentity &installed,
                                              const uint8_t digest[32]) {
  auto variant = migration::installed_variant(boot, migration::BOOT_SIZE, installed.boot_version);
#ifdef OTA_BOOTLOADER_COMPACT_SOURCES
  if (variant == migration::InstalledVariant::Unknown && installed.present && installed.crc_ok &&
      (memcmp(digest, migration_candidate_sha256, 32) == 0 ||
       known_compact_source(digest)))
    return migration::InstalledVariant::Normal;
#else
  (void)digest;
#endif
  return variant;
}

bool installed_allows_update() {
  const uint8_t *boot = reinterpret_cast<const uint8_t *>(migration::BOOT_BASE);
  OtaBootloaderIdentity installed;
  const bool valid = ota_bootloader_identity_from_image(boot, migration::BOOT_SIZE, installed);
  if (!valid) installed = OtaBootloaderIdentity();
  uint8_t digest[32];
  hash_region(migration::BOOT_BASE, migration::BOOT_SIZE, digest);
  automatic_variant = reviewed_variant(boot, installed, digest);
  return migration::installed_source_allowed(installed, automatic_variant,
      !installed.present && qualified_legacy_hash(digest), migration_board_id,
      migration_device_name, mota_nrf52_app_base(), migration_softdevice_fwid);
}

bool lock_automatic_for_firmware() {
  if (!firmware_identified || !bootloader_migration_lock_auto(state_fs, firmware_hash)) {
    automatic_lock = MigrationAutoLock::Unavailable;
    return false;
  }
  automatic_lock = MigrationAutoLock::Locked;
  return true;
}

bool read_reboot_marker(uint32_t &result) {
  uint8_t enabled = 0;
  if (mesh_nrf52::softdeviceIsEnabled(enabled) != NRF_SUCCESS) return false;
  if (enabled) {
    if (sd_power_gpregret_get(0, &result) != NRF_SUCCESS) return false;
  } else {
    result = NRF_POWER->GPREGRET;
  }
  return true;
}

uint8_t retained_result() {
  if (result_is_current) return last_result;
  uint32_t result = 0;
  if (!read_reboot_marker(result)) return 0;
  return result >= 0xC0 && result <= 0xCF ? result & 15 : last_result;
}

bool write_reboot_marker(uint8_t marker) {
  uint8_t enabled = 0;
  if (mesh_nrf52::softdeviceIsEnabled(enabled) != NRF_SUCCESS) return false;
  if (enabled) {
    uint32_t current = 0;
    if (sd_power_gpregret_get(0, &current) != NRF_SUCCESS) return false;
    // Arming after the automatic image check must preserve its existing
    // guard, rather than creating an unguarded gap between clear and set.
    if (current == marker) return true;
    if (sd_power_gpregret_clr(0, 0xFF) != NRF_SUCCESS) return false;
    return marker == 0 || sd_power_gpregret_set(0, marker) == NRF_SUCCESS;
  }
  NRF_POWER->GPREGRET = marker;
  return NRF_POWER->GPREGRET == marker;
}

// Called only after the operator reply has drained and SoftDevice is stopped.
// GPREGRET (not GPREGRET2) survives this legacy loader's diagnostic writes.
void fail_and_reset(uint8_t result) {
  NRF_POWER->GPREGRET = 0xC0u | (result & 15u);
  NVIC_SystemReset();
  while (true) {
  }
}

void install() {
  SelfFwInfo app;
#ifdef OTA_BOOTLOADER_TAIL
  const uint8_t *migration_candidate = verified_tail(app);
  if (!migration_candidate) {
    tail_available = pending = false;
    last_result = 10;
    return;
  }
#else
  if (!ota_self_firmware(app) || !app.valid) {
    pending = false;
    last_result = 1;
    return;
  }
  static_assert(sizeof(migration_candidate) == migration::BOOT_SIZE, "bootloader resource size");
#endif
#if defined(MESH_GP37_STANDARD_PACK)
  // The request may have waited for outbound messages to drain.
  if (!migration_stack_ready()) {
    pending = false;
    result_is_current = true;
    last_result = 19;
    return;
  }
#endif
  uint8_t enabled = 0;
  if (mesh_nrf52::softdeviceIsEnabled(enabled) != NRF_SUCCESS ||
      (enabled && sd_softdevice_disable() != NRF_SUCCESS)) {
    pending = false;
    last_result = 2;
    return;
  }

  // ACL is SoftDevice-owned while enabled. Inspect it only after disabling
  // SoftDevice; no ACL/MPU writes or attempts to defeat locked regions.
  migration::Snapshot snapshot = {};
  snapshot.part = NRF_FICR->INFO.PART;
  snapshot.flash_page_size = NRF_FICR->CODEPAGESIZE;
  snapshot.flash_pages = NRF_FICR->CODESIZE;
  for (unsigned i = 0; i < 8; ++i) {
    snapshot.acl[i] = { NRF_ACL->ACL[i].ADDR, NRF_ACL->ACL[i].SIZE, NRF_ACL->ACL[i].PERM };
    const auto &region = snapshot.acl[i];
    if ((region.permissions & migration::ACL_READ_DENIED) &&
        (migration::overlaps(region.address, region.size, 0, migration::APP_CEILING) ||
         migration::overlaps(region.address, region.size, migration::BOOT_BASE, migration::SETTINGS_BASE)))
      fail_and_reset(9);
  }
  snapshot.app_base = mota_nrf52_app_base();
  snapshot.app_ceiling = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(__flash_arduino_end));
  snapshot.expected_softdevice_fwid = migration_softdevice_fwid;
  snapshot.softdevice_size = *reinterpret_cast<const volatile uint32_t *>(0x3008);
  snapshot.softdevice_fwid = *reinterpret_cast<const volatile uint16_t *>(0x300C);
  snapshot.mbr_boot_override = *reinterpret_cast<const volatile uint32_t *>(0xFF8);
  snapshot.mbr_params_override = *reinterpret_cast<const volatile uint32_t *>(0xFFC);
  snapshot.uicr_boot = NRF_UICR->NRFFW[0];
  snapshot.uicr_params = NRF_UICR->NRFFW[1];
  snapshot.source = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(migration_candidate));
  snapshot.source_size = migration::BOOT_SIZE;
  snapshot.app_body_size = app.body_len;
  snapshot.app_image_size = app.image_len;
#ifdef OTA_BOOTLOADER_TAIL
  // Only the migration preflight needs the verified outer bounds.
  snapshot.app_body_size += installer::TAIL_SIZE;
  snapshot.app_image_size += installer::TAIL_SIZE;
#endif
  const auto gate = migration::preflight(snapshot);
  if (gate != migration::Gate::Ok) fail_and_reset(3 + static_cast<uint8_t>(gate));
  if (snapshot.app_base != migration_app_base) fail_and_reset(5);

  uint8_t digest[32];
  hash_region(snapshot.source, snapshot.source_size, digest);
  if (memcmp(digest, migration_candidate_sha256, sizeof(digest)) != 0) fail_and_reset(10);
  OtaBootloaderIdentity candidate;
  if (!ota_bootloader_vector_sane(migration_candidate) ||
      !ota_bootloader_candidate_identity_from_image(migration_candidate, migration::BOOT_SIZE, candidate) ||
      !migration::candidate_matches_resource(candidate, migration_board_id, migration_device_name,
                                            migration_boot_version, snapshot.app_base,
                                            snapshot.softdevice_fwid))
    fail_and_reset(10);
  hash_region(migration::BOOT_BASE, migration::BOOT_SIZE, digest);
  OtaBootloaderIdentity installed;
  const uint8_t *boot = reinterpret_cast<const uint8_t *>(migration::BOOT_BASE);
  const bool valid_identity = ota_bootloader_identity_from_image(boot, migration::BOOT_SIZE, installed);
  // A damaged or ambiguous modern manifest cannot masquerade as a legacy
  // loader. Only the explicitly pinned, byte-exact legacy image is eligible.
  if (!valid_identity) installed = OtaBootloaderIdentity();
  const bool legacy_matches = qualified_legacy_hash(digest);
  if (!migration::installed_source_allowed(installed,
          reviewed_variant(boot, installed, digest),
          legacy_matches, migration_board_id, migration_device_name,
          snapshot.app_base, snapshot.softdevice_fwid) ||
      !migration::installed_can_migrate(installed, candidate, true, legacy_matches,
                                       snapshot.app_base, snapshot.softdevice_fwid))
    fail_and_reset(12);

  // Do not start an uninterruptible MBR copy under an unexpectedly short WDT.
  if (NRF_WDT->RUNSTATUS && NRF_WDT->CRV < 5u * 32768u) fail_and_reset(13);
  if (NRF_WDT->RUNSTATUS) {
    for (unsigned i = 0; i < 8; ++i) {
      if (NRF_WDT->RREN & (1u << i)) NRF_WDT->RR[i] = 0x6E524635u;
    }
  }
  // The installed loader preserves our non-DFU marker. If COPY_BL or its
  // preflight is interrupted, the next application boot will stay available
  // instead of automatically trying the same operation again.
  NRF_POWER->GPREGRET = ATTEMPT_MARKER;
  NRF_POWER->GPREGRET2 = 0;
  sd_mbr_command_t command = {};
  command.command = SD_MBR_COMMAND_COPY_BL;
  command.params.copy_bl.bl_src = reinterpret_cast<uint32_t *>(snapshot.source);
  command.params.copy_bl.bl_len = migration::BOOT_SIZE / sizeof(uint32_t);
  // MBR owns the erase/copy and persistent recovery parameters. It never
  // returns on success. No application, filesystem or settings erase occurs.
  (void)migration_mbr_command(&command);
  fail_and_reset(14);
}
} // namespace

void bootloader_migration_begin(FILESYSTEM *fs) {
  state_fs = fs;
  firmware_identified = false;
  automatic_lock = MigrationAutoLock::Unavailable;
  SelfFwInfo app;
#ifdef OTA_BOOTLOADER_TAIL
  tail_available = verified_tail(app) != nullptr;
  if (!tail_available) {
    automatic_attempted = true;
    return;
  }
  if (fs) {
#else
  if (fs && ota_self_firmware(app) && app.valid) {
#endif
    hash_region(mota_nrf52_app_base(), app.image_len, firmware_hash);
    firmware_identified = true;
    automatic_lock = bootloader_migration_auto_lock(fs, firmware_hash);
  }
  automatic_attempted = automatic_lock == MigrationAutoLock::Locked ||
                        automatic_lock == MigrationAutoLock::Unavailable;
  automatic_blocked = automatic_attempted;
}

#if defined(MESH_GP37_STANDARD_PACK)
bool bootloader_migration_legacy_s140() {
  // Reviewed pre-SD06 loaders start through S140 without setting GP37_SD_ACTIVE.
  // A matching S140 alone is insufficient: a newer loader may be using
  // direct MBR dispatch even while the entire SoftDevice is still in flash.
  uint8_t digest[32];
  mh32(digest, reinterpret_cast<const uint8_t *>(migration::BOOT_BASE), migration::BOOT_SIZE);
  return known_compact_source(digest) && ota_s140_intact();
}

bool bootloader_migration_can_pack() {
  // The bootloader must have sealed the permanent prefix before SD06
  // can reclaim a single byte of an overlapping disposable installer.
  SelfFwInfo app;
  if (pending || !migration_stack_ready() || !ota_self_firmware(app) || !app.valid ||
      app.target_id != RESIDENT_BOARD || app.image_len > RESIDENT_APP_LIMIT) return false;
  const auto *settings = reinterpret_cast<const volatile uint32_t *>(installer::SETTINGS);
  const auto *image = reinterpret_cast<const uint8_t *>(MOTA_PREAPP_END);
  if (!installer::recorded(image, app.image_len, settings))
    return (settings[0] & 0xffffu) != 1 || settings[2] <= RESIDENT_APP_LIMIT;
  return installed_up_to_date() &&
         installer::protected_size(image, app.image_len, settings) <= RESIDENT_APP_LIMIT;
}
#endif

bool bootloader_migration_pending() {
  return pending;
}

bool bootloader_migration_service_due() {
  return pending || (!automatic_attempted && millis() >= AUTOMATIC_DELAY_MS);
}

void bootloader_migration_status(char *reply, size_t capacity) {
#ifdef OTA_BOOTLOADER_TAIL
  if (!tail_available) {
    snprintf(reply, capacity, "No embedded bootloader available");
    return;
  }
#endif
  char hash[17];
  hex8(migration_candidate_sha256, hash);
  snprintf(reply, capacity, "BL embedded " OTA_BOOTLOADER_RELEASE ": 40960 B; hash=%s; %s; last=%u; auto=%s", hash,
           pending ? "armed" : already_installed ? "already installed" :
           installed_up_to_date() ? "up to date" : "idle", retained_result(),
           loader_excluded ? automatic_variant == migration::InstalledVariant::Recovery ?
               "recovery" : "unrecognized" :
           automatic_lock == MigrationAutoLock::Locked ? "locked for this firmware" :
           automatic_lock == MigrationAutoLock::Unavailable ? "storage unavailable" :
           automatic_blocked ? "blocked" : automatic_attempted ? "checked" : "70s after boot");
}

bool bootloader_migration_request(const char *confirmation, char *reply, size_t capacity) {
#if defined(MESH_GP37_STANDARD_PACK)
  if (!migration_stack_ready()) {
    snprintf(reply, capacity, "ERR restore S140 and disable the loan before updating the bootloader");
    return false;
  }
#endif
#ifdef OTA_BOOTLOADER_TAIL
  SelfFwInfo app;
  if (!tail_available || !verified_tail(app)) {
    tail_available = false;
    snprintf(reply, capacity, "ERR no verified embedded bootloader available");
    return false;
  }
#endif
  char hash[17];
  hex8(migration_candidate_sha256, hash);
  if (confirmation && strcmp(confirmation, hash) != 0) {
    snprintf(reply, capacity, "ERR confirm exact image: ota bootloader embedded install %s", hash);
    return false;
  }
  // A manual attempt also satisfies the startup check, including a cancelled
  // or failed attempt. Only another explicit command may retry it this boot.
  automatic_attempted = true;
  automatic_blocked = false;
  if (pending) {
    snprintf(reply, capacity, "OK bootloader update already armed");
    return true;
  }
  if (installed_up_to_date()) {
    already_installed = false;
    last_result = 0;
    result_is_current = true;
    snprintf(reply, capacity, "OK bootloader already up to date");
    return true;
  }
  // Bootloader diagnostics already read this memory-mapped region while
  // SoftDevice runs. Detect a no-op before stopping it so BLE stays usable.
  uint8_t digest[32];
  hash_region(migration::BOOT_BASE, migration::BOOT_SIZE, digest);
  if (memcmp(digest, migration_candidate_sha256, sizeof(digest)) == 0) {
    already_installed = true;
    last_result = 0;
    result_is_current = true;
    snprintf(reply, capacity, "OK bootloader already installed");
    return true;
  }
  already_installed = false;
  if (!installed_allows_update()) {
    loader_excluded = true;
    last_result = 12;
    result_is_current = true;
    snprintf(reply, capacity, "ERR installed bootloader is not a reviewed exact compatible image");
    return false;
  }
  if (!lock_automatic_for_firmware()) {
    last_result = 18;
    result_is_current = true;
    snprintf(reply, capacity, "ERR cannot save bootloader automatic-update lock");
    return false;
  }
  if (!write_reboot_marker(ATTEMPT_MARKER)) {
    last_result = 17;
    result_is_current = true;
    snprintf(reply, capacity, "ERR bootloader reboot guard unavailable");
    return false;
  }
  pending = true;
  armed_at = millis();
  last_result = 0;
  result_is_current = true;
  snprintf(reply, capacity, "OK migration armed; checking exact old loader and protection after TX drains");
  return true;
}

void bootloader_migration_audit(char *reply, size_t capacity) {
  SelfFwInfo app;
  if (!ota_self_firmware(app) || !app.valid) {
    snprintf(reply, capacity, "ERR no valid application EndF");
    return;
  }
  uint8_t digest[32];
  char app_hash[17], settings_hash[17], fs_hash[17], sd_hash[17];
  hash_region(mota_nrf52_app_base(), app.image_len, digest);
  hex8(digest, app_hash);
  hash_region(migration::SETTINGS_BASE, 4096, digest);
  hex8(digest, settings_hash);
  const uint32_t fs_start = mota_nrf52_layout_stage_ceiling();
  hash_region(fs_start, migration::BOOT_BASE - fs_start, digest);
  hex8(digest, fs_hash);
  hash_region(0, mota_nrf52_app_base(), digest);
  hex8(digest, sd_hash);
  snprintf(reply, capacity, "app=%s settings=%s fs=%s sd=%s", app_hash, settings_hash, fs_hash, sd_hash);
}

void bootloader_migration_tick(bool outbound_idle, bool ota_idle) {
  if (!pending) {
    if (!bootloader_migration_service_due() || !outbound_idle || !ota_idle) return;
#if defined(MESH_GP37_STANDARD_PACK)
    // Never touch the reboot marker or persistent retry lock on loan.
    if (!migration_stack_ready()) {
      automatic_attempted = automatic_blocked = true;
      return;
    }
#endif
    // A failed MBR/preflight reset leaves this marker. Do not create a loop
    // that retries and resets every 70 seconds; the CLI can retry explicitly.
    uint32_t marker = 0;
    if (!read_reboot_marker(marker) ||
        (automatic_lock != MigrationAutoLock::PreviousImage &&
         (marker == ATTEMPT_MARKER || (marker > 0xC0 && marker <= 0xCF)))) {
      automatic_attempted = true;
      automatic_blocked = true;
      return;
    }
    automatic_attempted = true;
    // Mark before reading either image too, so a reset in the version/hash
    // check cannot turn into a recurring 70-second reboot loop.
    if (!write_reboot_marker(ATTEMPT_MARKER)) {
      last_result = 17;
      result_is_current = true;
      automatic_blocked = true;
      return;
    }
    // Save the current image before inspecting the bootloader. A new firmware
    // may ignore its predecessor's retained marker, so GPREGRET alone cannot
    // protect a reset during that first check.
    if (!lock_automatic_for_firmware()) {
      last_result = 18;
      result_is_current = true;
      automatic_blocked = true;
      return;
    }
    if (!installed_allows_update()) {
      loader_excluded = true;
      automatic_blocked = true;
      if (!write_reboot_marker(0)) {
        last_result = 17;
        result_is_current = true;
      }
      return;
    }
    char reply[160];
    bootloader_migration_request(nullptr, reply, sizeof(reply));
    if (!pending && last_result == 0 && !write_reboot_marker(0)) {
      last_result = 17;
      result_is_current = true;
    }
    return;
  }
  const uint32_t elapsed = millis() - armed_at;
  // An incoming advert may have started autofetch since the admin command.
  // Never disable SoftDevice while another OTA session owns the flash store.
  if (!ota_idle) {
    pending = false;
    last_result = 16;
  } else if (elapsed >= 30000u) {
    pending = false;
    last_result = 15;
  } else if (elapsed >= 1500u && outbound_idle) {
    install();
  }
}
} // namespace ota
} // namespace mesh
#endif
