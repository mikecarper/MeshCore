#include "OtaCli.h"
#include "OtaResident.h"
#include "OtaSettingsDefrag.h"
#include "OtaContext.h"
#include "OtaSpeedConfig.h"
#include "FolderMotaStore.h"   // `ota pull <id> folder` destination (set_mid on the connected folder store)
#include "OtaVerify.h"
#include "OtaSelf.h"
#include "OtaDualBoot.h"
#ifdef MOTA_MANUAL_NOR
#include "OtaStoreQspiNrf52.h"
#include "OtaRakStoragePolicy.h"
#ifdef OTA_RAK15002_SD_STORE
#include "OtaSdSpiBusNrf52.h"
#endif
#endif
#ifdef MOTA_TRACKER_SLOTS
#include "OtaTrackerSlotSetup.h"
#endif
#ifdef MOTA_BOOT_SLOTS_SUPPORTED
#include "OtaFlashLayout_nrf52.h"
#endif
#if defined(MOTA_BOOT_SLOTS_SUPPORTED) && defined(COMPANION_RADIO_FULL)
#include "OtaSlotCandidate.h"
#include <helpers/BaseSerialInterface.h>
#endif
#ifdef MESHCORE_WHOLE_BANKS
#include "whole_bank.h"
#include "flash/flash_nrf5x.h"
#include <SHA256.h>
#include <helpers/nrf52/WatchdogReload.h>
extern "C" bool mesh_flash_nrf5x_flush_checked(void);
#endif
#include "OtaByteIO.h"
#include "OtaTargets.h"   // ota_target_env_name(): human-readable name for a target_id (no string on the wire)
#if defined(NRF52_PLATFORM)
  #include "OtaBlInfo.h"  // installed bootloader application/update capability views
#endif
#include "Utils.h"
#include "helpers/CLICommandUtils.h"
#include "helpers/CLIReplyText.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <Arduino.h>   // millis() for session-age display (device-only command surface)

namespace mesh {
namespace ota {

static const char* wire_choice_word(OtaManager::WireChoice choice) {
  switch (choice) {
    case OtaManager::WireChoice::Deflate: return "deflate";
    case OtaManager::WireChoice::LegacyRequest: return "legacy-request";
    case OtaManager::WireChoice::RawRequest: return "raw-request";
    case OtaManager::WireChoice::HostRaw: return "host-raw";
    case OtaManager::WireChoice::NoEncoder: return "no-encoder";
    case OtaManager::WireChoice::NoWorkspace: return "no-workspace";
    case OtaManager::WireChoice::NoGain: return "not-smaller";
    case OtaManager::WireChoice::EncodeFailed: return "encode-failed";
    default: return "none";
  }
}

static const char* wire_fallback_word(OtaManager::WireFallback reason) {
  switch (reason) {
    case OtaManager::WireFallback::LegacyPeer: return "legacy-peer";
    case OtaManager::WireFallback::V2Timeout: return "v2-timeout";
    case OtaManager::WireFallback::V2Stall: return "v2-stall";
    case OtaManager::WireFallback::InflateFailed: return "inflate-failed";
    default: return "none";
  }
}

// Read complete whitespace-delimited words, never truncated scanf fields.
// Three also denotes an overlong word, so callers reject the whole command.
static __attribute__((noinline)) int parse_two_words(const char* text,
    char* first, size_t first_capacity, char* second, size_t second_capacity) {
  int count = 0;
  for (;;) {
    while (*text == ' ' || (*text >= '\t' && *text <= '\r')) ++text;
    if (!*text) return count;
    if (count == 2) return 3;
    char* word = count ? second : first;
    const size_t capacity = count ? second_capacity : first_capacity;
    size_t length = 0;
    do {
      if (length + 1 >= capacity) return 3;
      word[length++] = *text++;
    } while (*text && *text != ' ' && (*text < '\t' || *text > '\r'));
    word[length] = 0;
    ++count;
  }
}

static bool parse_page(const char* s, uint16_t& page) {
  while (*s == ' ') s++;
  if (*s == 0) { page = 1; return true; }
  uint32_t n = 0;
  const char* p = s;
  while (*p >= '0' && *p <= '9') {
    n = n * 10 + (uint32_t)(*p++ - '0');
    if (n > 255) return false;
  }
  while (*p == ' ') p++;
  if (*p != 0 || n == 0) return false;
  page = (uint16_t)n;
  return true;
}

static char fstate_char(OtaManager::FetchState s) {
  switch (s) {
    case OtaManager::IDLE: return 'I';
    case OtaManager::WANT_MANIFEST: return 'W';
    case OtaManager::WANT_LEAVES: return 'L';
    case OtaManager::VERIFYING_STAGED: return 'V';
    case OtaManager::FETCHING: return 'F';
    case OtaManager::COMPLETE: return 'C';
    case OtaManager::PAUSED: return 'P';
    default: return 'X';
  }
}

// For users, the only distinction that matters is application full/delta vs the separately gated
// bootloader package. Which application delta codec is an implementation detail.
static const char* codec_kind(uint8_t flags, uint8_t c) {
  return (flags & MFLAG_BOOTLOADER) ? "bootloader" : c == CODEC_FULL ? "full" : "delta";
}

static bool parse_hex_exact(const char* text, uint8_t* out, size_t bytes) {
  if (!text || strlen(text) != bytes * 2u) return false;
  for (size_t i = 0; i < bytes * 2u; i++) {
    const char c = text[i];
    if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F')))
      return false;
  }
  return mesh::Utils::fromHex(out, bytes, text);
}

#if defined(MESH_NRF52_RESIDENT_UPDATE)
static OtaStoreFlashNrf52* resident_store(OtaContext& c) {
#if defined(OTA_RAK_AUTO_STORE) || defined(OTA_TOWER_AUTO_STORE)
  return c.fetch_store.usesInternal() ? &c.fetch_store.internalStore() : nullptr;
#else
#ifdef MOTA_TRACKER_STAGE
  if (tracker_stage::supported()) return nullptr;
#endif
  return &c.fetch_store;
#endif
}

static bool approve_resident(OtaContext& c, uint32_t target, const uint8_t* expected) {
  auto* internal = resident_store(c);
  if (!internal) return false;
  auto& store = *internal;
  uint8_t manifest[MOTA_MFL];
  MotaManifest m;
  if (c.fetch_to_folder || c.manager.fetchState() != OtaManager::COMPLETE || store.is_hybrid() ||
      !store.read(8, manifest, sizeof(manifest)) ||
      !mota_parse_manifest(manifest, sizeof(manifest), m) || !resident_manifest(m, target) ||
      store.staged_size() != 8 + MOTA_MFL + 4 * m.block_count + m.payload_size + 5 ||
      store.write_start() != RESIDENT_STAGE) return false;
  const auto check = ota_verify(store, c.allow, manifest);
#if defined(MESH_GP37_STANDARD_PACK)
  // SD06 pins the exact Nordic image. Signing is optional; when signed,
  // the return container may be signed by any enrolled application signer.
  const auto* pins = ota_resident_pins();
  if (target != resident_destination() || !pins || memcmp(pins, S140_SHA256, 32) ||
      !check.image_ok) return false;
#elif MOTA_PREAPP_PAGES >= 37
  const auto* pins = ota_resident_pins();
  if (pins && memcmp(check.container_hash, pins + (target == RESIDENT_S140 ? 0 : 32), 32))
    return false;
#endif
  if (!check.integrity_ok() || (check.is_signed && !check.trusted) || !check.container_hash_ok ||
      (expected && memcmp(check.container_hash, expected, 32)) ||
      !store.approve_for_application(check.container_hash)) return false;
#if defined(MESH_GP37_STANDARD_PACK)
  if (!commit_s140_prefix()) return false;
#endif
  ota_arm_resident_reboot(RESIDENT_APPLY);
  c.bootloader_apply_pending = false;
  c.apply_pending = true;
  return true;
}

#if MOTA_PREAPP_PAGES >= 37
// The MID selects a candidate. Verify the pinned stack and signer independently.
// The loader rechecks the installed stack at reset. SD06 requires an
// explicit restore after full removal. One automatic attempt on SD03 leaves
// cancellation and manual recovery available when the source is offline.
enum class S140Recovery : uint8_t { Pending, Fetching, Done };
static S140Recovery recovery = S140Recovery::Pending;
void ota_s140_recovery_tick(OtaContext& c) {
  if (recovery == S140Recovery::Done || c.installHandoffPending()) return;
  const auto state = c.manager.fetchState();
  if (recovery == S140Recovery::Fetching) {
    if (state == OtaManager::COMPLETE) {
      recovery = S140Recovery::Done;
      approve_resident(c, RESIDENT_S140, nullptr);
    } else if (state == OtaManager::FAILED || state == OtaManager::IDLE) {
      recovery = S140Recovery::Done;
    }
    return;
  }
  recovery = S140Recovery::Done;
  if (state != OtaManager::IDLE || !resident_restore_needed(ota_bootloader_last_rc()) ||
      !mota_preapp_loader_present() || !c.allow.count() || c.fetch_to_folder) return;
  c.manager.set_fetch_store(&c.fetch_store);
  const auto r = c.manager.pull_archive(S140_MID, RESIDENT_S140);
  if (r == OtaManager::PULL_STARTED || r == OtaManager::PULL_RESUMED)
    recovery = S140Recovery::Fetching;
}
#endif

static void handle_resident(const char* args, char* reply, OtaContext& c) {
#if defined(OTA_TOWER_AUTO_STORE) && defined(MOTA_SD06_BOARD)
  if (c.fetch_store.usesExternal()) {
    strcpy(reply, "ERR SD active; S140 operations require internal staging");
    return;
  }
  if (!ota_s140_loan && (!strcmp(args, "pack on") || !strcmp(args, "remove")) &&
      (c.manager.fetchState() != OtaManager::IDLE || c.installHandoffPending() ||
       !c.fetch_store.canStartS140Loan())) {
    strcpy(reply, "ERR need idle internal OTA and no usable SD card");
    return;
  }
#endif
#if !defined(MESH_GP37_LOCAL_PACK)
  const uint32_t target = resident_destination();
#endif
#if defined(OTA_BOOTLOADER_MIGRATION) && defined(MESH_GP37_STANDARD_PACK)
  if (*args && strcmp(args, "status") && strcmp(args, "apps") && bootloader_migration_pending()) {
    strcpy(reply, "ERR bootloader migration armed");
    return;
  }
  if ((!*args || !strcmp(args, "status")) && !mota_preapp_loader_present() &&
      mesh_nrf52_has_s140() && !ota_s140_loan && ota_s140_intact()) {
    strcpy(reply, "resident=s140 loan=off preapp=0 SD06 unavailable on installed loader");
    return;
  }
#endif
  if (!resident_store(c) || !mota_preapp_loader_present() || mota_nrf52_app_base() != MOTA_PREAPP_END ||
      ota_nrf52_effective_stage_ceiling() != MOTA_NRF52_STAGE_CEILING_EXPANDED) {
    strcpy(reply, "ERR incompatible resident layout");
    return;
  }
  const auto state = c.manager.fetchState();
  const bool idle = state == OtaManager::IDLE || state == OtaManager::FAILED;
#if defined(MESH_GP37_STANDARD_PACK)
  if (!strcmp(args, "apps")) {
    strcpy(reply, "policy=signed");
    return;
  }
#elif MOTA_PREAPP_PAGES >= 37
  // All paired profiles expose the approved applications. Local compression
  // has no Bluetooth stack files to authorize.
  if (!strcmp(args, "apps")
#if !defined(MESH_GP37_LOCAL_PACK)
      || !strcmp(args, "pins")
#endif
  ) {
    const auto* pins = ota_resident_pins();
    if (!pins) {
      strcpy(reply, "ERR resident pins unavailable");
      return;
    }
    const bool apps = !strcmp(args, "apps");
    if (apps) pins += 64;
    char first[65], second[65];
    mesh::Utils::toHex(first, pins, 32);
    mesh::Utils::toHex(second, pins + 32, 32);
    snprintf(reply, 160, apps ? "app=%s app2=%s" : "s140=%s zephyr=%s", first, second);
    return;
  }
#endif
#if defined(MESH_GP37_LOCAL_PACK)
  const auto caps = ota_bootloader_ram_caps();
#if defined(MESH_GP37_STANDARD_PACK)
  if (!strcmp(args, "remove")) {
#if defined(OTA_BOOTLOADER_MIGRATION) && !defined(MOTA_SD06_BOARD)
    // MCTail18 occupies the loader's MCRFRM01 slot. Packing still has a
    // local restore path, but full removal needs a standalone receiver.
    strcpy(reply, "ERR full removal requires the standalone SD06 recovery receiver");
    return;
#else
    if (!idle || c.installHandoffPending() || !caps.removal ||
#if defined(OTA_BOOTLOADER_MIGRATION)
        !bootloader_migration_can_pack() ||
#endif
        !mesh_nrf52_has_s140() || !ota_s140_intact() || !caps.resident_pins ||
        memcmp(caps.resident_pins, S140_SHA256, 32)) {
      strcpy(reply, "ERR need idle SD06 and intact S140");
      return;
    }
    ota_arm_resident_reboot(GP37_FULL_REQUEST);
    c.bootloader_apply_pending = false;
    c.apply_pending = true;
    strcpy(reply, "OK removing S140, BLE unavailable until reinstall");
    return;
#endif
  }
  if (mota_full_loan()) {
    if (!*args || !strcmp(args, "status")) {
      snprintf(reply, 160, "resident=absent loan=on preapp=%lu lowram=20480 restore=%02X%02X%02X%02X MCRFSD37 MCRFPK06 MCRFRM01",
               (unsigned long)MOTA_PREAPP_BYTES, S140_MID[0], S140_MID[1], S140_MID[2], S140_MID[3]);
      return;
    }
    if (!strcmp(args, "restore") && idle && !c.installHandoffPending()) {
      c.manager.reset_session();
      c.fetch_to_folder = false;
      c.manager.set_fetch_store(&c.fetch_store);
      auto r = c.manager.pull_archive(S140_MID, RESIDENT_S140);
      const bool started = r == OtaManager::PULL_STARTED || r == OtaManager::PULL_RESUMED;
      if (started) recovery = S140Recovery::Fetching;
      strcpy(reply, started ? "OK fetching S140" : "ERR S140 pull refused");
      return;
    }
    strcpy(reply, "ERR use ota resident restore with the S140 return file available");
    return;
  }
#endif
  if (!*args || !strcmp(args, "status")) {
    const uint32_t extra = ota_preapp_capacity(caps);
#if defined(MESH_GP37_RETAIN_LOW_RAM)
    snprintf(reply, 160, "resident=%s loan=%s preapp=%lu lowram=%lu restore=local MCRFSD37 " MOTA_PACKED_STATUS,
             ota_s140_intact() ? "s140" : extra ? "packed" : "invalid",
             ota_s140_loan ? "on" : "off", (unsigned long)(extra ? MOTA_PACKED_FLASH : 0),
             (unsigned long)(extra ? MOTA_LOW_RAM_BYTES : 0));
#else
    snprintf(reply, 160, "resident=%s loan=%s preapp=%lu restore=local MCRFSD37 MCRFPK04",
             ota_s140_intact() ? "s140" : extra ? "packed" : "invalid",
             ota_s140_loan ? "on" : "off", (unsigned long)extra);
#endif
    return;
  }
  const bool pack = !strcmp(args, "pack on");
  if (!pack && strcmp(args, "pack off")) {
    strcpy(reply, "ERR ota resident [pack on|off]");
    return;
  }
  if (!idle || c.installHandoffPending() || !caps.resident_pins ||
      (pack && (!ota_s140_intact() || !mesh_nrf52_has_s140()))) {
    strcpy(reply, "ERR busy or stack unavailable");
    return;
  }
  if (pack == ota_s140_loan) {
    strcpy(reply, "OK unchanged");
    return;
  }
#if defined(OTA_BOOTLOADER_MIGRATION)
  if (pack && !bootloader_migration_can_pack()) {
    strcpy(reply, "ERR bootloader installer is active or recovery space is protected");
    return;
  }
#endif
  ota_arm_resident_reboot(pack ? GP37_LOAN_REQUEST : GP37_RELEASE_REQUEST);
  c.bootloader_apply_pending = false;
  c.apply_pending = true;
  strcpy(reply, "OK rebooting to switch local S140 storage");
#else
#if MOTA_PREAPP_PAGES >= 37
  if (!*args || !strcmp(args, "status")) {
    const auto caps = ota_bootloader_ram_caps();
    const uint32_t extra = ota_preapp_capacity(caps);
    snprintf(reply, 160, "resident=%s loan=%s preapp=%lu restore=0A058357 MCRFSD37%s",
             ota_s140_intact() ? "s140" : ota_zephyr_intact() ? "zephyr" : "absent",
             ota_s140_loan ? "on" : "off", (unsigned long)(extra ? extra - MOTA_LOW_RAM_BYTES : 0),
#if defined(MESH_GP37_RETAIN_LOW_RAM)
             caps.resident_pins ? " tiers=3 dfu=1 MCRFLR20" : "");
#elif defined(MESH_GP37_BLE_RECOVERY)
             caps.resident_pins ? " tiers=3 dfu=1" : "");
#else
             caps.resident_pins ? " tiers=3" : "");
#endif
    return;
  }
  if (idle && !c.installHandoffPending() &&
      (!strcmp(args, "loan on") || !strcmp(args, "loan off"))) {
    const bool enable = !strcmp(args, "loan on");
    if (enable && ota_zephyr_intact()) {
      strcpy(reply, "ERR restore S140 before enabling full loan");
      return;
    }
#if defined(MESH_GP37_BLE_RECOVERY)
    if (ota_s140_intact() && enable != ota_s140_loan) {
      // Only the paired loader can switch IRQ ownership. Never lend a
      // running stack to the flash writer, even when the bridge is idle.
      if (!ota_resident_pins()) {
        strcpy(reply, "ERR missing paired loader");
        return;
      }
      ota_arm_resident_reboot(enable ? GP37_LOAN_REQUEST : GP37_RELEASE_REQUEST);
      c.bootloader_apply_pending = false;
      c.apply_pending = true;
      strcpy(reply, "OK rebooting to switch S140 loan");
      return;
    }
#endif
    ota_s140_loan = enable;
    strcpy(reply, ota_s140_loan ? "OK S140 space available if needed until reset" : "OK loan off");
    return;
  }
#else
  if (!target) {
    strcpy(reply, "ERR incompatible resident layout");
    return;
  }
  if (!*args || !strcmp(args, "status")) {
    snprintf(reply, 160, "resident=%s preapp=%lu next=%08lX MCRFSD24",
             target == RESIDENT_ZEPHYR ? "s140" : "zephyr",
             (unsigned long)ota_preapp_capacity(ota_bootloader_ram_caps()), (unsigned long)target);
    return;
  }
#endif
  if (c.installHandoffPending()) {
    strcpy(reply, "ERR OTA reboot pending");
    return;
  }
  uint8_t expected[32];
  if (!strncmp(args, "pull ", 5) && parse_hex_exact(args + 5, expected, 4)) {
    if (!idle) {
      strcpy(reply, "ERR OTA busy; use ota cancel first");
      return;
    }
#if MOTA_PREAPP_PAGES >= 37
    if (!target || memcmp(expected, target == RESIDENT_S140 ? S140_MID : ZEPHYR_MID, 4)) {
      strcpy(reply, "ERR resident MID or direction mismatch");
      return;
    }
    recovery = S140Recovery::Done;
#endif
    c.manager.reset_session();
    c.fetch_to_folder = false;
    c.manager.set_fetch_store(&c.fetch_store);
    const auto result = c.manager.pull_archive(expected, target);
    strcpy(reply, result == OtaManager::PULL_STARTED || result == OtaManager::PULL_RESUMED
                    ? "OK resident pull" : "ERR resident pull refused");
    return;
  }
#if defined(MESH_GP37_BLE_RECOVERY)
  if (!strcmp(args, "dfu") && ota_resident_pins() && ota_zephyr_intact() && idle) {
#elif MOTA_PREAPP_PAGES == 24
  if (!strcmp(args, "probe") && target == RESIDENT_S140 && idle) {
#elif MOTA_PREAPP_PAGES >= 37
  if (!strcmp(args, "probe") && ota_resident_pins() && ota_zephyr_intact() && idle) {
#endif
    ota_arm_resident_reboot(RESIDENT_PROBE);
    c.bootloader_apply_pending = false;
    c.apply_pending = true;
#if defined(MESH_GP37_BLE_RECOVERY)
    strcpy(reply, "OK starting Zephyr BLE recovery MCRFDFU1");
#else
    strcpy(reply, "OK starting Zephyr Bluetooth probe");
#endif
    return;
  }
  if (!strncmp(args, "install ", 8) && parse_hex_exact(args + 8, expected, 32)) {
    if (!approve_resident(c, target, expected)) {
      strcpy(reply, "ERR resident signature, hash or approval failed");
      return;
    }
    strcpy(reply, "OK verified resident image; rebooting for loader checks");
    return;
  }
#if defined(MESH_GP37_BLE_RECOVERY)
  strcpy(reply, "ERR ota resident [dfu | loan on|off | pull MID8 | install SHA256]");
#elif MOTA_PREAPP_PAGES >= 37
  strcpy(reply, "ERR ota resident [loan on|off | pull MID8 | install SHA256]");
#else
  strcpy(reply, "ERR ota resident [pull MID8 | install SHA256 | probe]");
#endif
#endif // MESH_GP37_LOCAL_PACK
}
#endif

#ifdef MESHCORE_WHOLE_BANKS
#include "OtaBankSetup.inc"
#else
#ifdef MOTA_BOOT_SLOTS_SUPPORTED
// Commands run on the device's main loop. Preserve a failed full verification
// across discovery so that a damaged snapshot can be saved again.
static uint8_t rejected_boot_slots;

static bool verify_boot_slot(OtaStore& store, const OtaBootSlot slots[2], unsigned index) {
  const bool ok = store.verifyBootSlot(slots[index]);
  const uint8_t bit = uint8_t(1u << index);
  if (ok) rejected_boot_slots &= ~bit;
  else rejected_boot_slots |= bit;
  return ok;
}

static OtaStore* boot_slot_store(OtaContext& c, bool verified_pending = false) {
  if (!verified_pending && !ota_dual_boot_available()) return nullptr;
#ifdef MOTA_TRACKER_SLOTS
  if (tracker_slot_report(false).state != TrackerSlotState::Owned) return nullptr;
#endif
#if defined(MOTA_X1_LFS_SLOTS)
  return x1_boot_slot_store();
#elif defined(MOTA_T1000_MANUAL_SLOTS)
  if (t1000_owned_slots_need_deflate() && !ota_t1000_slot_deflate_supported()) return nullptr;
  return &t1000_boot_slot_store();
#elif defined(OTA_TOWER_AUTO_STORE)
  if (c.fetch_store.selectStorage() && c.fetch_store.usesExternalStore()) return &c.fetch_store.sdStore();
#elif defined(OTA_RAK_AUTO_STORE)
  if (!c.fetch_store.selectStorage()) return nullptr;
  if (c.fetch_store.usesQspi()) return &c.fetch_store.externalStore();
#if defined(OTA_RAK15002_SD_STORE)
  if (c.fetch_store.usesSd()) return &c.fetch_store.sdStore();
#endif
#else
  auto caps = c.bootloaderAppCaps();
#ifdef MOTA_MANUAL_NOR
  // Manual slots only. The Companion keeps its source-only mOTA store.
  if (!caps.present || !(caps.storage_flags & OTA_BL_STORAGE_QSPI)) return nullptr;
#ifdef MOTA_MANUAL_WISBLOCK
#ifdef OTA_RAK15002_SD_STORE
  if (ota_rak15002_sd_card_present()) return nullptr;
#endif
  const auto& identity = c.bootloaderIdentity();
  const uint8_t chip = OtaStoreQspiNrf52::autoDetect();
  if (OtaStoreQspiNrf52::headerW25Detected() && !(caps.storage_flags & OTA_BL_STORAGE_HEADER_W25))
    return nullptr;
  if (rak_storage_choice(chip, true, identity.present && identity.crc_ok, identity.device_name,
#ifdef RAK_3401
                         true,
#else
                         false,
#endif
                         caps.optional_app_storage == (OTA_BL_STORAGE_QSPI | OTA_BL_STORAGE_HEADER_W25))
      != RakStorageChoice::Qspi) return nullptr;
#endif
  static OtaStoreQspiNrf52 nor;
  return &nor;
#elif defined(OTA_QSPI_STORE)
  if (caps.present && (caps.storage_flags & OTA_BL_STORAGE_QSPI)) return &c.fetch_store;
#elif defined(OTA_SD_STORE)
#if defined(MESHCORE_DUAL_SETTINGS) && defined(OTA_RAK15002_SD_STORE)
  if (caps.present && caps.optional_sd_app_storage == OTA_BL_STORAGE_SD) return &c.sdStagingStore();
#endif
  if (caps.present && (caps.storage_flags & OTA_BL_STORAGE_SD)) return &c.sdStagingStore();
#endif
#endif
  return nullptr;
}

static int running_boot_slot(const OtaBootSlot slots[2], uint32_t size, const uint8_t live[32]) {
  for (int i = 0; i < 2; ++i)
    if (size && slots[i].size == size && !memcmp(slots[i].sha256, live, 32)) return i;
  return -1;
}

static bool slot_store_busy(OtaContext& c, mesh::MainBoard& board) {
  const auto state = c.manager.fetchState();
  return board.isOTAUpdateRunning() ||
      (state != OtaManager::IDLE && state != OtaManager::FAILED && state != OtaManager::COMPLETE) ||
      c.apply_pending || c.bootloader_apply_pending || c.serve_expected || c.folder_active ||
      c.manager.pendingServeJobs() || c.manager.pendingManifestJobs() || c.fetch_store.staged_size()
#if defined(OTA_SD_STORE)
      || c.sdCacheFetching()
#endif
      ;
}

static void handle_boot_slots(const char* a, char* reply, OtaContext& c, mesh::MainBoard& board,
                              char next_slot = 0) {
  bool status = !strcmp(a, "slots");
  bool save = !strncmp(a, "slot save ", 10);
  const char* arg = status ? nullptr : save ? a + 10 : !strncmp(a, "boot ", 5) ? a + 5 : nullptr;
  uint8_t expected[4];
  if (slot_store_busy(c, board)
#if defined(COMPANION_RADIO_FULL)
      || ota_slot_upload_busy()
#endif
      ) {
    strcpy(reply, "ERR OTA busy or staged");
    return;
  }
#ifdef MOTA_TRACKER_SLOTS
  if (handle_tracker_slot_setup(a, reply)) return;
#else
  if (!strcmp(a, "slots setup")) {
    strcpy(reply, ota_dual_boot_prepare_journal() ? "OK journal ready" : "ERR boot journal unavailable");
    return;
  }
#endif
#ifdef MESHCORE_DUAL_SETTINGS
  if (!strcmp(a, "slots pair")) {
    snprintf(reply, 160, "PAIR1 %s %lX", ota_paired_slots() ? "paired" :
        ota_pair_supported() ? "ready" : "unsupported", (unsigned long)mota_nrf52_app_base());
    return;
  }
  if (!strncmp(a, "slots unpair ", 13)) {
    uint8_t hashes[8];
    strcpy(reply, parse_hex_exact(a + 13, hashes, 8) && ota_unpair_slots(hashes)
        ? "OK removed A" : "ERR cannot unpair");
    return;
  }
  if (save && ota_paired_slots()) {
    snprintf(reply, 160, "ERR unpair first");
    return;
  }
#endif
  if (!next_slot && !status && (!arg || (*arg != 'A' && *arg != 'B') ||
      (save ? arg[1] != 0 : (arg[1] != ' ' || !parse_hex_exact(arg + 2, expected, sizeof(expected)))))) {
    strcpy(reply, "ERR use ota slots, ota slot save A|B, or ota boot A|B <8-hex hash>");
    return;
  }
  char pending = 0;
  if (next_slot && !ota_dual_boot_next(pending)) {
    strcpy(reply, "ERR boot selection unavailable");
    return;
  }
  OtaStore* store = boot_slot_store(c, pending != 0);
  uint32_t size = 0;
  uint8_t live[32];
  OtaBootSlot slots[2];
  if (!store || !ota_dual_boot_live(size, live) || !size ||
      !ota_dual_boot_load('A', slots[0]) || !ota_dual_boot_load('B', slots[1])) {
    if (status && ota_dual_boot_catalog_incompatible()) strcpy(reply, "DUALBOOT1 unavailable layout");
    else strcpy(reply, status ? "DUALBOOT1 unavailable" : "ERR dual boot unavailable");
    return;
  }
  int active = running_boot_slot(slots, size, live);
  if (status) {
    char hashes[2][9] = {"-", "-"};
    bool any = false;
    for (int i = 0; i < 2; ++i) {
      if (slots[i].size && !(rejected_boot_slots & (1u << i)) && store->bootSlotPresent(slots[i])) {
        mesh::Utils::toHex(hashes[i], slots[i].sha256, 4);
        any = true;
      } else if (active == i) {
        active = -1;
      }
    }
    // Existing snapshots can switch even on completely full media.
    if (!any && store->bootSlotCapacity() < size) { strcpy(reply, "DUALBOOT1 unavailable"); return; }
    snprintf(reply, 160, "DUALBOOT1 active=%c a=%s b=%s", active < 0 ? '-' : 'A' + active, hashes[0], hashes[1]);
    return;
  }

  const int index = (next_slot ? next_slot : *arg) - 'A';
  OtaBootSlot& target = slots[index];
  if (save) {
    if (active >= 0 && verify_boot_slot(*store, slots, active)) {
      if (active == index) strcpy(reply, "OK saved");
      else snprintf(reply, 160, "ERR running firmware is already saved in %c", 'A' + active);
      return;
    }
    OtaBootSlot saved{};
    const uint8_t* image = reinterpret_cast<const uint8_t*>(uintptr_t(mota_nrf52_app_base()));
    if (!store->saveBootSlot(image, size, slots, saved) || saved.size != size ||
        memcmp(saved.sha256, live, sizeof(live)) || !ota_dual_boot_save(*arg, saved)) {
      strcpy(reply, "ERR could not save and verify firmware");
      return;
    }
    rejected_boot_slots &= ~uint8_t(1u << index);
    strcpy(reply, "OK saved");
    return;
  }
  if (!target.size || (!next_slot && memcmp(target.sha256, expected, sizeof(expected)))) {
    strcpy(reply, "ERR slot changed or empty");
    return;
  }
  if (!next_slot && active == index) {
    strcpy(reply, "ERR slot is already running");
    return;
  }
  if (active < 0 || !verify_boot_slot(*store, slots, active)) {
    strcpy(reply, "ERR save the running firmware to the other slot first");
    return;
  }
  if ((index != active && !verify_boot_slot(*store, slots, index)) ||
      !(next_slot ? ota_dual_boot_set_next(next_slot, size, live) : ota_dual_boot_arm(target, size, live))) {
    strcpy(reply, "ERR could not verify or select saved firmware");
    return;
  }
  if (next_slot) {
    snprintf(reply, 160, "OK - boot.slot app%d; reboot to apply", index);
    return;
  }
  c.apply_at = c.apply_hard = 0;
  c.bootloader_apply_pending = false;
  c.apply_pending = true;
  strcpy(reply, "OK rebooting");
}

bool handle_boot_slot_setting(const char* command, mesh::MainBoard& board, char* reply,
                              size_t capacity, bool local, bool update_pending) {
  if (!is_boot_slot_setting(command)) return false;
  if (!reply || !capacity) return true;
  if (!local) {
    snprintf(reply, capacity, "ERR local transport only");
    return true;
  }
  if (*command == 'g') {
    if (command[13]) {
      snprintf(reply, capacity, "Error: use get boot.slot");
      return true;
    }
    // Catalog and running image are internal. An in-progress transfer or
    // missing removable card must not hide an already committed next boot.
    OtaBootSlot slots[2] = {};
    char pending = 0;
    const bool next_known = ota_dual_boot_next(pending);
    const bool catalog = ota_read_boot_slots(slots);
    uint8_t live[32];
    uint32_t size = 0;
    const int active = catalog && ota_dual_boot_live(size, live) ? running_boot_slot(slots, size, live) : -1;
    const char* names[] = {"app0", "app1", "unknown"};
    const unsigned running = active < 0 ? 2u : (unsigned)active;
    const unsigned next = !next_known ? 2u : pending ? unsigned(pending - 'A') : running;
    char sizes[2][16];
    for (unsigned i = 0; i < 2; ++i) {
      if (catalog && slots[i].size) snprintf(sizes[i], sizeof(sizes[i]), "%luK", (unsigned long)(slots[i].size / 1024));
      else snprintf(sizes[i], sizeof(sizes[i]), "%s", catalog ? "missing" : "unknown");
    }
    snprintf(reply, capacity, "> running=%s next=%s app0=%s app1=%s", names[running], names[next], sizes[0], sizes[1]);
    return true;
  }
  const char* value = command + 13;
  while (*value == ' ' || *value == '\t') ++value;
  char slot = 0;
  if (!strcmp(value, "app0") || !strcmp(value, "A")) slot = 'A';
  if (!strcmp(value, "app1") || !strcmp(value, "B")) slot = 'B';
  if (!slot) {
    snprintf(reply, capacity, "Error: use set boot.slot app0|app1");
  } else if (update_pending) {
    snprintf(reply, capacity, "ERR OTA busy or staged");
  } else if (ota_acquire_context(reply, capacity)) {
    OtaContext& c = ota_ctx();
#ifdef OTA_TOWER_AUTO_STORE
    c.prepareTowerStorage();
#endif
    char result[160];
    handle_boot_slots(command, result, c, board, slot);
    snprintf(reply, capacity, "%s", result);
  }
  return true;
}
#endif

#if defined(MOTA_BOOT_SLOTS_SUPPORTED) && defined(COMPANION_RADIO_FULL)
struct SlotUploadSession {
  BaseSerialInterface* owner;
  uint32_t generation;
  uint32_t touched;
  uint32_t size;
  uint32_t pos;
  uint8_t hash[32];
  OtaBootSlot slots[2];
  OtaStore* store;
  OtaSlotUpload* writer;
  OtaSlotCandidate candidate;
#ifdef MESHCORE_DUAL_SETTINGS
  bool manual_app;
#endif
  ~SlotUploadSession() { delete writer; }
};
static SlotUploadSession* upload;

static void stop_slot_upload() {
  delete upload;
  upload = nullptr;
}

bool ota_slot_upload_busy() {
  if (upload && (!upload->owner->isConnected() ||
      upload->owner->sessionGeneration() != upload->generation ||
      millis() - upload->touched >= 90000u)) stop_slot_upload();
  return upload != nullptr;
}

static bool snapshot_active_app(OtaStore& store, OtaBootSlot slots[2], const uint8_t expected[32]) {
  uint32_t size;
  uint8_t hash[32];
  if (!ota_dual_boot_live(size, hash) || size < 80 || !memcmp(hash, expected, 32) ||
      !ota_read_boot_slots(slots)) return false;
  const int active = running_boot_slot(slots, size, hash);
  if (active >= 0 && verify_boot_slot(store, slots, active)) {
    if (!active) return true;
    return ota_dual_boot_exchange(slots) && ota_read_boot_slots(slots);
  }
  OtaBootSlot saved;
  const auto* image = reinterpret_cast<const uint8_t*>(uintptr_t(mota_nrf52_app_base()));
  if (!store.saveBootSlot(image, size, slots, saved) || saved.size != size ||
      memcmp(saved.sha256, hash, 32) || !ota_dual_boot_save('A', saved)) return false;
  slots[0] = saved;
  rejected_boot_slots &= ~1u;
  return true;
}

size_t ota_slot_upload_frame(mesh::MainBoard& board, BaseSerialInterface* route,
                             const uint8_t* frame, size_t len, uint8_t* reply, uint8_t& error) {
  error = 6;  // illegal argument
  if (!route || !route->isConnected() || len < 2) return 0;
  const uint8_t action = frame[1];
  const bool active = ota_slot_upload_busy();
  reply[0] = 0;
  reply[1] = action;
  uint32_t ack = 0;
  if (action == 0x20 || action == 0x21) {
#ifdef MESHCORE_DUAL_SETTINGS
    // Manual app import binds the UF2 address and both observed slot prefixes.
    const bool manual_app = action == 0x21 && len == 50;
    if (!manual_app)
#endif
    if (len != (action == 0x20 ? 2u : 38u)) return 0;
    error = 1;  // installed bootloader lacks staged trials
    if (!ota_slot_trial_supported()) return 0;
    error = 4;  // busy, missing reservation, or insufficient space
    if (active || !ota_acquire_context(nullptr, 0)) return 0;
    OtaContext& c = ota_ctx();
    if (slot_store_busy(c, board)) return 0;
#ifdef OTA_TOWER_AUTO_STORE
    c.prepareTowerStorage();
#endif
    OtaStore* store = boot_slot_store(c);
    if (!store) {
      if (action == 0x20) {
        const uint32_t limit = ota_dual_boot_inplace_limit();
        if (limit) {
          reply[2] = 2;  // In-place DFU only, through the byte limit below.
          wr_u32le(reply + 3, limit);
          return 7;
        }
      }
      return 0;
    }
    if (!store->supportsBootSlotUpload()) { error = 1; return 0; }
    if (action == 0x20) {
      reply[2] = 1;
      return 3;
    }
    const uint32_t size = rd_u32le(frame + 2);
#ifdef MESHCORE_DUAL_SETTINGS
    if (ota_paired_slots()) return 0;
#endif
    error = 6;
    if (size < 80 || size > mota_nrf52_layout_stage_ceiling() -
        MOTA_NRF52_FLASH_PAGE - mota_nrf52_app_base()) return 0;
    error = 4;
    upload = new (std::nothrow) SlotUploadSession{};
    if (!upload) return 0;
    upload->owner = route;
    upload->generation = route->sessionGeneration();
    upload->size = size;
    upload->store = store;
    memcpy(upload->hash, frame + 6, 32);
    bool prepared;
#ifdef MESHCORE_DUAL_SETTINGS
    upload->manual_app = manual_app;
    if (manual_app) {
      uint32_t bytes;
      uint8_t digest[32];
      const uint32_t base = mota_nrf52_app_base();
      prepared = rd_u32le(frame + 46) == base && !(size & 3) &&
          size <= MOTA_ROLLBACK_LEGACY_PAGE - base && ota_pair_supported() && ota_dual_boot_available() &&
          ota_read_boot_slots(upload->slots) && !memcmp(frame + 38, upload->slots[0].sha256, 4) &&
          !memcmp(frame + 42, upload->slots[1].sha256, 4) &&
          ota_dual_boot_live(bytes, digest) && running_boot_slot(upload->slots, bytes, digest) == 1 &&
          memcmp(digest, upload->hash, 32) && verify_boot_slot(*store, upload->slots, 1);
    } else
#endif
    {
      prepared = snapshot_active_app(*store, upload->slots, upload->hash);
    }
    if (!prepared || !(upload->writer = store->beginBootSlotUpload(size, upload->slots))) {
      stop_slot_upload();
      return 0;
    }
    upload->touched = millis();
  } else {
    error = 4;
    if (!active || upload->owner != route) return 0;
    error = 6;
    if (action == 0x24 && len == 2) {
      stop_slot_upload();
    } else if (action == 0x22 && len > 6 && len <= 166) {
      const uint32_t offset = rd_u32le(frame + 2);
      const uint32_t count = len - 6;
      if (offset != upload->pos || count > upload->size - offset) return 0;
      error = 5;
#ifdef MESHCORE_DUAL_SETTINGS
      if (upload->manual_app && !offset && (count < 8 || !boot_slot_vectors(frame + 6, upload->size)))
        return 0;
#endif
      if (!upload->writer->append(frame + 6, count)) {
        stop_slot_upload();
        return 0;
      }
#ifdef MESHCORE_DUAL_SETTINGS
      if (!upload->manual_app)
#endif
      upload->candidate.append(offset, upload->size, frame + 6, count);
      upload->pos += count;
      upload->touched = millis();
      ack = upload->pos;
    } else if (action == 0x23 && len == 34) {
      if (upload->pos != upload->size || memcmp(frame + 2, upload->hash, 32)) return 0;
      OtaBootSlot slots[2];
      const auto* image = reinterpret_cast<const uint8_t*>(uintptr_t(mota_nrf52_app_base()));
      bool manual_app = false;
#ifdef MESHCORE_DUAL_SETTINGS
      manual_app = upload->manual_app;
#endif
      const uint8_t* tail = manual_app ? nullptr : image + upload->slots[0].size - 80;
      ack = upload->size;
      error = 5;
      OtaBootSlot candidate;
      const bool sealed = (manual_app || upload->candidate.matches(ack, tail)) &&
          upload->writer->finish(upload->hash, candidate);
      // The T1000 writer owns its QSPI peripheral until destruction. Release it
      // before reopening the previous image to prove rollback still works.
      delete upload->writer;
      upload->writer = nullptr;
      const bool verified = sealed && ota_read_boot_slots(slots) &&
          !memcmp(slots, upload->slots, sizeof(slots)) && verify_boot_slot(*upload->store, slots, manual_app ? 1 : 0);
      stop_slot_upload();
      if (!verified) return 0;
#ifdef MESHCORE_DUAL_SETTINGS
      if (manual_app) {
        if (!ota_pair_slots(candidate)) return 0;
        rejected_boot_slots = 0;
        wr_u32le(reply + 2, ack);
        return 6;  // Manual selection. Stock firmware cannot confirm a MeshCore trial.
      }
#endif
      slots[1] = candidate;
      if (!ota_dual_boot_save('B', candidate) || !ota_slot_trial_arm(slots)) return 0;
      rejected_boot_slots = 0;
      OtaContext& c = ota_ctx();
      c.apply_at = c.apply_hard = 0;
      c.bootloader_apply_pending = false;
      c.apply_pending = true;
    } else return 0;
  }
  wr_u32le(reply + 2, ack);
  return 6;
}
#endif

#endif // MESHCORE_WHOLE_BANKS

static bool staged_manifest(OtaContext& c, MotaManifest& m) {
  uint8_t hdr[8], manifest[MOTA_MFL];
  const uint32_t total = c.fetch_store.staged_size();
  return total >= 8u + MOTA_MFL + 5u && c.fetch_store.read(0, hdr, sizeof(hdr)) &&
         memcmp(hdr, MOTA_MAGIC, sizeof(MOTA_MAGIC)) == 0 && rd_u32le(hdr + 4) == total &&
         c.fetch_store.read(8, manifest, sizeof(manifest)) &&
         mota_parse_manifest(manifest, sizeof(manifest), m);
}

// A plain-language word for the fetch state (shown in `ota status`).
static const char* state_word(OtaManager::FetchState s) {
  switch (s) {
    case OtaManager::IDLE:          return "idle";
    case OtaManager::WANT_MANIFEST: return "starting";
    case OtaManager::WANT_LEAVES:   return "validating seed";
    case OtaManager::VERIFYING_STAGED: return "verifying staged blocks";
    case OtaManager::FETCHING:      return "downloading";
    case OtaManager::COMPLETE:      return "ready to install";
    case OtaManager::FAILED:        return "failed";
    case OtaManager::PAUSED:        return "paused (folder link lost - reconnect to resume)";
    default:                        return "?";
  }
}

// A compact one-word fetch state for the dense `ota stats` line (state_word's phrases are too long).
static const char* state_short(OtaManager::FetchState s) {
  switch (s) {
    case OtaManager::WANT_MANIFEST: return "manifest";
    case OtaManager::WANT_LEAVES:   return "leaves";
    case OtaManager::VERIFYING_STAGED: return "verify";
    case OtaManager::FETCHING:      return "dl";
    case OtaManager::COMPLETE:      return "done";
    case OtaManager::FAILED:        return "failed";
    case OtaManager::PAUSED:        return "paused";
    default:                        return "idle";
  }
}

static const char* fetch_error_word(OtaManager::FetchError error) {
  switch (error) {
    case OtaManager::FETCH_ERROR_MANIFEST:         return "invalid manifest";
    case OtaManager::FETCH_ERROR_HASH_ALGO:        return "unsupported hash";
    case OtaManager::FETCH_ERROR_VERSION:          return "not a newer version";
    case OtaManager::FETCH_ERROR_CODEC:            return "unsupported codec";
    case OtaManager::FETCH_ERROR_GEOMETRY:         return "invalid geometry";
    case OtaManager::FETCH_ERROR_TOO_LARGE:        return "image too large";
    case OtaManager::FETCH_ERROR_STORAGE:          return "storage error";
    case OtaManager::FETCH_ERROR_INTEGRITY:        return "integrity check";
    case OtaManager::FETCH_ERROR_MANIFEST_TIMEOUT: return "manifest timeout";
    case OtaManager::FETCH_ERROR_LEAVES_TIMEOUT:   return "leaves timeout";
    case OtaManager::FETCH_ERROR_RADIO_SESSION:    return "radio session changed";
    case OtaManager::FETCH_ERROR_DATA_TIMEOUT:     return "data timeout; retry same MID";
    default:                                       return "none";
  }
}

// Render the packed fw_version as "v1.2.3" (or "v1.2.3.4" when a prerelease byte is set).
static void ver_str(char* out, size_t cap, uint32_t v) {
  FwVersion fw = FwVersion::unpack(v);
  if (fw.prerelease) snprintf(out, cap, "v%u.%u.%u.%u", fw.major, fw.minor, fw.patch, fw.prerelease);
  else               snprintf(out, cap, "v%u.%u.%u", fw.major, fw.minor, fw.patch);
}

// Match the first word of `a` against any of the '|'-separated names (so commands have intuitive aliases
// and short forms); on a match, point `*rest` at the argument text. Keeps the dispatch table readable.
static bool is_cmd(const char* a, const char* names, const char** rest) {
  size_t tlen = 0; while (a[tlen] && a[tlen] != ' ') tlen++;
  for (const char* s = names; *s; ) {
    const char* d = s; while (*d && *d != '|') d++;
    if ((size_t)(d - s) == tlen && tlen && strncmp(a, s, tlen) == 0) {
      const char* r = a + tlen; while (*r == ' ') r++;
      if (rest) *rest = r;
      return true;
    }
    s = (*d == '|') ? d + 1 : d;
  }
  return false;
}

// The everyday OTA surface is BitTorrent-shaped: `ota` shows what you're holding (your running firmware
// as a full mOTA + your one fetch session), `ota neighbors` shows the mOTAs heard around you, `ota pull`
// starts fetching one, `ota drop` frees the session. The raw primitives (manual content load, low-level
// apply steps) live under `ota dev ...` so they don't clutter the everyday surface. Every reply fits one
// packet so it works as remote-admin over LoRa.
static bool handle_dev(const char* d, char* reply, OtaContext& c);

// These explicit call boundaries keep unrelated control/staging buffers out of
// the target-name decoder call chain. This matters on the fixed 8 KiB nRF52
// loop stack, especially when listing is entered through a decrypted LoRa CLI.
static __attribute__((noinline)) bool handle_status(char* reply, OtaContext& c) {
#if defined(OTA_SEEDER_ONLY)
    uint8_t dig[4]; c.manager.servedDigest(dig);
    char dighx[9]; mesh::Utils::toHex(dighx, dig, 4);
    snprintf(reply, 160,
             "OTA seeder | install:disabled | target:00000000 | maxblk:%u | folder:%s | "
             "serving:%u dg=%s (source only)",
             (unsigned)ota_max_block_capability(),
             c.folder_active ? c.folder_dest_info : "not connected",
             (unsigned)c.manager.servedCount(), dighx);
#else
    SelfFwInfo fi; bool s = ota_self_firmware_for_display(fi);
    char selfhx[9]; if (s && fi.valid) mesh::Utils::toHex(selfhx, fi.body_hash, 4); else strcpy(selfhx, "?");
    OtaManager::FetchState fs = c.manager.fetchState();
    char dl[80];
    if (fs == OtaManager::IDLE) {
      strcpy(dl, "no download");
    } else {
      char midhx[9]; mesh::Utils::toHex(midhx, c.manager.fetchManifestId(), 4);
      unsigned have = (unsigned)c.manager.blocksHave(), tot = (unsigned)c.manager.blocksTotal();
      unsigned pct = tot ? (unsigned)((uint64_t)have * 100 / tot) : 0;
      unsigned age = c.session_started_ms ? (unsigned)((millis() - c.session_started_ms) / 1000) : 0;
      if (fs == OtaManager::FAILED)
        snprintf(dl, sizeof dl, "download: failed (%s) %u/%u id=%s",
                 fetch_error_word(c.manager.fetchError()), have, tot, midhx);
      else
        snprintf(dl, sizeof dl, "%sdownload: %s %u/%u (%u%%) id=%s %us",
                 c.manager.fetched_is_bootloader() ? "bootloader " : "",
                 fs == OtaManager::FETCHING && c.manager.directFetchActive() ?
                     (c.manager.directFetchConfirmed() ? "direct240" : "direct240 probe") : state_word(fs),
                 have, tot, pct, midhx, age);
    }
    const char* hw = (c.hw_id[0]) ? c.hw_id : "?";
#if OTA_TARGET_NAME_TABLE && OTA_TARGET_NAME_FRONT_CODED
    char target_name[OTA_TARGET_ENV_NAME_CAPACITY];
    const char* tenv = ota_target_env_name(c.manager.target(), target_name, sizeof target_name);
#else
    const char* tenv = ota_target_env_name(c.manager.target());   // env name, or "?" if not in the table
#endif
#if defined(NRF52_PLATFORM)
    // nRF52 applies via the bootloader - show (cached) whether it can, so `ota get`/`install` won't surprise.
    // blrc = the bootloader's last apply code (diagnostic; 0xB8=success, see ota_delta.c).
    const OtaBlCaps& bl = c.bootloaderAppCaps();
#if defined(OTA_TOWER_AUTO_STORE)
    const char* bl_state = !bl.present ? "NONE" :
        c.fetch_store.usesExternal() ? "SD" :
        c.fetch_store.usesInternal() ? "internal" : "storage-ERR";
#elif defined(OTA_RAK_AUTO_STORE)
    const char* bl_state = !bl.present ? "NONE" :
        c.fetch_store.usesSd() ? "SD" : c.fetch_store.usesQspi() ? "QSPI" :
        c.fetch_store.usesInternal() ? "internal" : "storage-ERR";
#elif defined(OTA_QSPI_STORE)
    const char* bl_state = !bl.present ? "NONE" :
                           (bl.storage_flags & OTA_BL_STORAGE_QSPI) ? "QSPI" : "NO-QSPI";
#elif defined(OTA_SD_STORE)
    const char* bl_state = !bl.present ? "NONE" :
                           (bl.storage_flags & OTA_BL_STORAGE_SD) ? "SD" : "NO-SD";
#else
#ifdef MOTA_TRACKER_STAGE
    const char* bl_state = tracker_stage::supported() ? "QSPI" : bl.present ? "apply" : "NONE";
#else
    const char* bl_state = bl.present ? "apply" : "NONE";
#endif
#endif
    const uint8_t last_rc = ota_bootloader_last_rc();
    const char* rc_name = ota_nrf52_boot_update_result(last_rc) ? "blup" : "blrc";
    // Keep the fixed-width parser/capability fields ahead of the variable download text and optional
    // human target name. hw is bounded to 32 bytes, so target, maxblk, and the complete blup/blrc token
    // always fit in the 160-byte reply; snprintf may truncate only the descriptive tail.
    snprintf(reply, 160,
             "OTA | this fw %s (%uK) hw=%s | target:%08X | maxblk:%u | bl:%s %s:%02X | %s | "
             "serving:%s (%u) | keys:%u | env:%s",
             selfhx, (unsigned)((s ? fi.image_len : 0) / 1024), hw,
             (unsigned)c.manager.target(), (unsigned)ota_max_block_capability(),
             bl_state, rc_name, last_rc, dl,
             c.serving ? "on" : "off", (unsigned)c.manager.servedCount(),
             (unsigned)c.allow.count(), tenv ? tenv : "?");
#else
    // target and maxblk precede the variable download text so remote-admin truncation cannot hide the
    // package-geometry preflight fields.
    snprintf(reply, 160,
             "OTA | this fw %s (%uK) hw=%s | target:%08X | maxblk:%u | %s | "
             "serving:%s (%u) | keys:%u | env:%s",
             selfhx, (unsigned)((s ? fi.image_len : 0) / 1024), hw,
             (unsigned)c.manager.target(), (unsigned)ota_max_block_capability(), dl,
             c.serving ? "on" : "off", (unsigned)c.manager.servedCount(),
             (unsigned)c.allow.count(), tenv ? tenv : "?");
#endif
#endif
  return true;
}

static __attribute__((noinline)) bool handle_neighbors(
    const char* rest, char* reply, OtaContext& c) {
    // Kick a fresh round of catalog queries (async - rows arrive over the next seconds); render what we
    // have now in plain words. The reply buffer is 160 B (serial / one LoRa packet for remote-admin), so
    // the retained protocol catalog is rendered two rows at a time.
    uint16_t page;
    if (!parse_page(rest, page)) { strcpy(reply, "ERR usage: ota ls [page]"); return true; }
    c.manager.queryAll();
    const int CAP = 160;
    static const uint8_t PAGE_SIZE = 2;
    uint16_t count = c.manager.catalogCount();
    uint16_t pages = count ? (uint16_t)((count + PAGE_SIZE - 1) / PAGE_SIZE) : 1;
    if (page > pages) {
      snprintf(reply, CAP, "ERR update page %u out of range (1-%u)", (unsigned)page, (unsigned)pages);
      return true;
    }
    int n = snprintf(reply, CAP, "Updates %u/%u (%u src; refreshing):",
                     (unsigned)page, (unsigned)pages, (unsigned)c.manager.sourceCount());
    OtaManager::FetchState fs = c.manager.fetchState();
    const uint8_t* cur = (fs != OtaManager::IDLE) ? c.manager.fetchManifestId() : nullptr;
    uint32_t myt = c.manager.target();   // effective target (EndF identity if present, else build flag)
#if defined(NRF52_PLATFORM)
    const OtaBlCaps& list_bl = c.bootloaderAppCaps();
#if defined(OTA_QSPI_BOOTLOADER_UPDATE) || defined(OTA_INTERNAL_BOOTLOADER_UPDATE) || \
    defined(OTA_SD_BOOTLOADER_UPDATE)
    const OtaBlCaps& list_bl_update = c.bootloaderUpdateCaps();
#endif
#endif
#if defined(NRF52_PLATFORM) && defined(OTA_FLASH_STORE) && \
    (!defined(OTA_SD_STORE) || defined(OTA_RAK15002_SD_STORE)) && \
    (!defined(OTA_QSPI_STORE) || defined(OTA_RAK_AUTO_STORE))
    SelfFwInfo list_self;
    bool list_has_endf = ota_self_firmware(list_self) && list_self.valid;
#endif
#if defined(NRF52_PLATFORM) && (defined(OTA_SD_BOOTLOADER_UPDATE) || defined(OTA_QSPI_BOOTLOADER_UPDATE))
    SelfFwInfo list_sd_self;
    const bool list_sd_headroom = ota_self_firmware(list_sd_self) &&
        ota_bootloader_scratch_headroom_valid(
            list_sd_self.valid, mota_nrf52_app_base(), list_sd_self.image_len,
            OTA_BOOT_SCRATCH_START) &&
        ota_bootloader_live_bank_preserves_scratch(
            mota_nrf52_app_base(), list_sd_self.image_len,
            OTA_BOOT_SCRATCH_START);
#endif
    uint32_t now = millis(); int shown = 0;
    uint16_t first = (uint16_t)(page - 1) * PAGE_SIZE;
    uint16_t last = first + PAGE_SIZE; if (last > count) last = count;
    for (uint16_t i = first; i < last; i++) {
      const OtaManager::CatRow* h = c.manager.catalogRow(i);
      if (!h || CAP - n < 24) break;
      bool on = cur && memcmp(cur, h->mid, 4) == 0;
      // Tag the active session by real fetch state (not always "downloading" - COMPLETE is ready).
      const char* tag = "";
      if (on) {
        if (fs == OtaManager::COMPLETE)      tag = " [ready]";
        else if (fs == OtaManager::PAUSED)   tag = " [paused]";
        else if (fs == OtaManager::FAILED)   tag = " [failed]";
        else                                 tag = " [downloading]";  // WANT_*/FETCHING
      }
      uint32_t age = (now - h->last_ms) / 1000; if (age > 99999) age = 99999;
      char ver[20]; ver_str(ver, sizeof ver, h->fw_version);
      // Target equality alone is not an install-safety claim. Surface local codec/bootloader limitations,
      // and flag the explicit legacy rescue path when an app-only internal-flash nRF52 has no valid EndF.
      char hwbuf[16];
      const char* fit;
#if OTA_TARGET_NAME_TABLE && OTA_TARGET_NAME_FRONT_CODED
      char target_name[OTA_TARGET_ENV_NAME_CAPACITY];
      const char* env = ota_target_env_name(h->target_id, target_name, sizeof target_name);
#else
      const char* env = ota_target_env_name(h->target_id);
#endif
      const bool boot_package = (h->flags & MFLAG_BOOTLOADER) != 0;
      if (boot_package) {
        bool installable = false;
#if defined(NRF52_PLATFORM) && \
    (defined(OTA_QSPI_BOOTLOADER_UPDATE) || defined(OTA_INTERNAL_BOOTLOADER_UPDATE) || \
     defined(OTA_SD_BOOTLOADER_UPDATE))
        const OtaBootloaderIdentity& bid = c.bootloaderIdentity();
        installable = (h->flags & ~MFLAG_SIGNED) == (MFLAG_FULL | MFLAG_BOOTLOADER) &&
                      h->codec == CODEC_FULL &&
                      ota_bootloader_identity_allowed_for_build(bid) &&
                      ota_bootloader_target_compatible(bid, h->target_id) &&
                      ota_bootloader_self_update_caps_valid(list_bl_update);
#if defined(OTA_SD_BOOTLOADER_UPDATE) || defined(OTA_QSPI_BOOTLOADER_UPDATE)
        installable = installable && list_sd_headroom;
#endif
#if defined(OTA_SD_BOOTLOADER_UPDATE)
#if defined(OTA_TOWER_AUTO_STORE)
        installable = installable && c.fetch_store.usesExternal();
#endif
#endif
#endif
        fit = installable ? "yours" : "bootloader unsupported";
      } else if (myt && h->target_id == myt) {
        bool installable = c.manager.codecOk(h->codec);
#if defined(NRF52_PLATFORM)
        installable = installable && list_bl.present && list_bl.apply_abi >= MOTA_FORMAT_VER
                   && h->codec < 16 && (list_bl.codec_mask & (1u << h->codec));
#if defined(OTA_TOWER_AUTO_STORE)
        installable = installable && c.fetch_store.compatible();
        if (h->codec == CODEC_FULL)
          installable = installable && c.fetch_store.usesExternal();
#elif defined(OTA_SD_STORE) && !defined(OTA_RAK_AUTO_STORE)
        installable = installable && (list_bl.storage_flags & OTA_BL_STORAGE_SD);
#elif defined(OTA_RAK_AUTO_STORE)
        if (c.fetch_store.usesQspi())
          installable = installable && (list_bl.storage_flags & OTA_BL_STORAGE_QSPI);
#if defined(OTA_RAK15002_SD_STORE)
        if (c.fetch_store.usesSd())
          installable = installable && list_bl.optional_sd_app_storage == OTA_BL_STORAGE_SD;
#endif
        installable = installable && (c.fetch_store.usesExternal() || c.fetch_store.usesInternal());
        if (h->codec == CODEC_FULL)
          installable = installable && c.fetch_store.usesExternal();
#elif defined(OTA_QSPI_STORE)
        installable = installable && (list_bl.storage_flags & OTA_BL_STORAGE_QSPI);
#endif
#endif
        if (!installable) fit = "unsupported";
#if defined(NRF52_PLATFORM) && defined(OTA_INTERNAL_BOOTLOADER_UPDATE)
        else if (!list_has_endf) fit = "no EndF; local recovery";
#elif defined(NRF52_PLATFORM) && defined(OTA_FLASH_STORE) && !defined(OTA_SD_STORE) && \
    !defined(OTA_QSPI_STORE)
        else if (!list_has_endf) fit = "rescue";
#endif
        else fit = "same target";
      } else if (env)               fit = env;
      else if (h->target_id == 0)   fit = "?";
      else { snprintf(hwbuf, sizeof hwbuf, "hw %08X", (unsigned)h->target_id); fit = hwbuf; }
      char midhx[9]; mesh::Utils::toHex(midhx, h->mid, 4);
      n += snprintf(reply + n, CAP - n, "\n %u) %s %s %s [%s] %un %us%s",
                    (unsigned)(i + 1), midhx, ver, codec_kind(h->flags, h->codec), fit,
                    (unsigned)h->n_seeders, (unsigned)age, tag);
      shown++;
    }
    if (shown == 0) strcpy(reply, MESH_CLI_REPLY_TEXT("No updates seen yet - re-run `ota ls` in a few seconds (just asked around).", "No updates seen yet; retry `ota ls` shortly."));
  return true;
}

static __attribute__((noinline)) bool handle_control_command(
    const char* a, char* reply, mesh::MainBoard& board, OtaContext& c);

bool handle_ota_command(const char* command, char* reply, mesh::MainBoard& board) {
  const auto* active = ota_context_if_active();
  const float adaptive_pace = active ? active->manager.adaptivePacketSpeed() : OTA_SPEED_DEFAULT;
  if (handleSpeedCommand(command, reply, 160, adaptive_pace)) return true;
  const char* a = command + 3;
  if (*a != 0 && *a != ' ') return false;
  while (*a == ' ') a++;
#if defined(MOTA_BOOT_SLOTS_SUPPORTED) && defined(COMPANION_RADIO_FULL)
  if (ota_slot_upload_busy()) {
    snprintf(reply, 160, "ERR Bluetooth update in progress");
    return true;
  }
#endif
  if (!ota_acquire_context(reply, 160)) return true;
  OtaContext& c = ota_ctx();
  c.manager.set_clock(millis());
  c.manager.set_speed(speedFactor());
#if defined(NRF52_PLATFORM) && defined(OTA_TOWER_AUTO_STORE)
  c.prepareTowerStorage();
#endif
  const char* rest = a;
  if (is_cmd(a, "slots|slot|boot", &rest)) {
#ifdef MOTA_BOOT_SLOTS_SUPPORTED
    handle_boot_slots(a, reply, c, board);
#else
    strcpy(reply, !strcmp(a, "slots") ? "DUALBOOT1 unavailable" : "ERR dual boot unavailable");
#endif
    return true;
  }
  if (*a == 0 || is_cmd(a, "status|st", &rest)) return handle_status(reply, c);
#if defined(NRF52_PLATFORM) && defined(OTA_RAK15002_SD_STORE) && !defined(OTA_SEEDER_ONLY)
  // Radio/USB startup and status remain independent of removable storage.
  // Explicit transfer/catalog/cache work may prepare it at this main-loop boundary.
  if (!is_cmd(a, "qspi|storage|self|id|ram|stats|pace|wire|help|?|h", &rest)) c.prepareRakStorage();
#endif
  if (is_cmd(a, "neighbors|nbrs|updates|ls|n", &rest))
    return handle_neighbors(rest, reply, c);
  return handle_control_command(a, reply, board, c);
}

static __attribute__((noinline)) bool handle_control_command(
    const char* a, char* reply, mesh::MainBoard& board, OtaContext& c) {
  const char* rest = a;

#if MOTA_SETTINGS_DEFRAG
  if (is_cmd(a, "defrag", &rest)) {
    if (c.manager.fetchState() != OtaManager::IDLE || c.fetch_store.staged_size() ||
        c.installHandoffPending() || c.manager.pendingServeJobs() || c.manager.pendingManifestJobs()
#if defined(OTA_BOOTLOADER_MIGRATION)
        || bootloader_migration_pending()
#endif
       ) strcpy(reply, "ERR OTA busy");
#if defined(OTA_RAK_AUTO_STORE) || defined(OTA_TOWER_AUTO_STORE)
    else if (!c.fetch_store.usesInternal()) strcpy(reply, "ERR need internal OTA storage");
#endif
    else settingsDefrag(rest, reply);
    return true;
  }
#endif
#if defined(MESH_NRF52_RESIDENT_UPDATE)
  if (is_cmd(a, "resident", &rest)) {
    handle_resident(rest, reply, c);
    return true;
  }
#endif

  // ---- raw / internal primitives, tucked under `ota dev ...` ----
  if (is_cmd(a, "dev", &rest)) {
    return handle_dev(rest, reply, c);
  }

  // ---- help: list the commands in plain words (aliases in parentheses) ----
  if (is_cmd(a, "help|?|h", &rest)) {
#if defined(OTA_SEEDER_ONLY)
    snprintf(reply, 160,
      "OTA seeder: status | stats | ram | ls=find images | get <id> folder=capture | cancel | "
      "announce | folder | "
#if defined(NRF52_PLATFORM) && defined(OTA_SD_STORE)
      "cache | "
#endif
      "config. LoRa install is disabled.");
#elif defined(NRF52_PLATFORM) && defined(OTA_FLASH_STORE) && !defined(OTA_SD_STORE) && \
      !defined(OTA_QSPI_STORE)
#if MOTA_SETTINGS_DEFRAG
    strcpy(reply,
      "OTA: status | stats | ls | get <id> flash | install | bootloader | cancel | "
      "announce | self | ram | defrag | "
#if defined(MESH_NRF52_RESIDENT_UPDATE)
      "resident | "
#endif
      "folder | config | key");
#elif defined(OTA_INTERNAL_BOOTLOADER_UPDATE)
    strcpy(reply,
      "OTA: status | stats | ls | get <id> flash | install | "
      "bootloader | cancel | announce | self | ram | folder | config | key");
#else
    strcpy(reply,
      "OTA: status | stats | ls | get <id> flash [rescue] | install | rescue install <hash16> | "
      "cancel | announce | self | ram | folder | config | key");
#endif
#elif defined(NRF52_PLATFORM) && defined(OTA_RAK_AUTO_STORE)
    strcpy(reply,
      "OTA: status | stats | ls | get <id> flash | install | bootloader | cancel | announce | self | ram | serve | storage | folder | "
#if MOTA_SETTINGS_DEFRAG
      "defrag | "
#endif
#if defined(OTA_RAK15002_SD_STORE)
      "cache | "
#endif
      "config | key");
#elif defined(NRF52_PLATFORM) && defined(OTA_QSPI_STORE)
#if defined(OTA_QSPI_BOOTLOADER_UPDATE)
    strcpy(reply,
      "OTA: status | stats | ls | get <id> flash | install | bootloader | cancel | announce | self | ram | serve | "
      "qspi | folder | config | key");
#else
    strcpy(reply,
      "OTA: status | stats | ls | get <id> flash | install | cancel | announce | self | ram | serve | qspi | "
      "folder | config | key");
#endif
#elif defined(NRF52_PLATFORM) && defined(OTA_SD_STORE)
#if defined(OTA_TOWER_AUTO_STORE)
    strcpy(reply,
      "OTA: status | stats | ls | get <id> flash | install | bootloader | cancel | announce | self | ram | serve | "
      "storage | folder | cache | config | key");
#else
#if defined(OTA_SD_BOOTLOADER_UPDATE)
    strcpy(reply,
      "OTA: status | stats | ls | get <id> flash | install | bootloader | cancel | announce | self | ram | serve | "
      "folder | cache | config | key");
#else
    strcpy(reply,
      "OTA: status | stats | ls | get <id> flash | install | cancel | announce | self | ram | serve | folder | "
      "cache | config | key");
#endif
#endif
#else
    snprintf(reply, 160,
      "OTA: status | stats | ls | get <id> flash | install | cancel | announce | self | ram | serve | folder | "
      "cache | config | key. `ota ls [page]`; folder [validate].");
#endif

  // ---- admin OTA stats: crypto identities (our fw's content-id + body_hash), serving set, live fetch,
  //      policy - one dense line. The remote-admin CLI path is admin-gated, so this is admin-only over the
  //      mesh (send it from the app's repeater command screen, or the WiFi/serial OTA console).
  } else if (OTA_TRANSFER_DIAGNOSTICS && is_cmd(a, "wire", &rest)) {
    const auto& wire = c.manager.wireStats();
    snprintf(reply, 160,
        "wire tx=%lu deflate=%lu bytes=%lu last=%u/%u:%s rx=%s/%s fallback=%s:%u",
        (unsigned long)wire.data_packets, (unsigned long)wire.deflated_packets,
        (unsigned long)wire.data_bytes, wire.encoded_bytes, wire.raw_bytes,
        wire_choice_word(wire.choice), c.manager.fetchWireV2() ? "v2" : "legacy",
        c.manager.fetchAllowsDeflate() ? "deflate" : "raw",
        wire_fallback_word(wire.fallback), wire.fallbacks);
  } else if (OTA_TRANSFER_DIAGNOSTICS && is_cmd(a, "pace", &rest)) {
    char primary[16], secondary[16];
    formatSpeedFactor(c.manager.adaptivePacketSpeed(0), primary, sizeof(primary));
    formatSpeedFactor(c.manager.adaptivePacketSpeed(1), secondary, sizeof(secondary));
    snprintf(reply, 160, "pace last radio=%sx radio2=%sx data-gap=%lums retry=%lums",
        primary, secondary,
        (unsigned long)c.manager.observedDataIntervalMs(),
        (unsigned long)c.manager.fetchRetryTimeoutMs());
  } else if (is_cmd(a, "stats", &rest)) {
    // our running fw's merkle content-id (mid) comes from the self serve entry; the EndF body_hash (fw
    // identity, matched against a delta base) is separate - surface BOTH (only body_hash showed before).
    const OtaManager::ServeEntry* self = nullptr;
    for (uint8_t i = 0; i < c.manager.servedCount(); i++) {
      const OtaManager::ServeEntry* e = c.manager.servedEntry(i);
      if (e && e->is_self) { self = e; break; }
    }
    SelfFwInfo fi; bool sok = ota_self_firmware_for_display(fi);
    char midhx[9], bodyhx[9], verbuf[20], dighx[9];
    if (self)            mesh::Utils::toHex(midhx, self->mid, 4);        else strcpy(midhx, "?");
    if (sok && fi.valid) mesh::Utils::toHex(bodyhx, fi.body_hash, 4);    else strcpy(bodyhx, "?");
    if (self)            ver_str(verbuf, sizeof verbuf, self->fw_version); else strcpy(verbuf, "v?");
    uint8_t dig[4]; c.manager.servedDigest(dig); mesh::Utils::toHex(dighx, dig, 4);
    OtaManager::FetchState fs = c.manager.fetchState();
    char fbuf[72];
    if (fs == OtaManager::IDLE) {
      strcpy(fbuf, "fetch idle");
    } else {
      char fmid[9]; mesh::Utils::toHex(fmid, c.manager.fetchManifestId(), 4);
      unsigned have = (unsigned)c.manager.blocksHave(), tot = (unsigned)c.manager.blocksTotal();
      unsigned pct = tot ? (unsigned)((uint64_t)have * 100 / tot) : 0;
      unsigned age = c.session_started_ms ? (unsigned)((millis() - c.session_started_ms) / 1000) : 0;
      if (fs == OtaManager::FAILED)
        snprintf(fbuf, sizeof fbuf, "fetch failed:%s %u/%u id=%s",
                 fetch_error_word(c.manager.fetchError()), have, tot, fmid);
      else
        snprintf(fbuf, sizeof fbuf, "fetch %s %u/%u %u%% id=%s %us",
                 state_short(fs), have, tot, pct, fmid, age);
    }
    uint8_t af = c.manager.autofetch();
    snprintf(reply, 160, "OTA | fw %s id=%s body=%s %ub %uK | serv %u dg=%s | %s | af=%s hops=%u",
             verbuf, midhx, bodyhx, (unsigned)(self ? self->have_count : 0),
             (unsigned)((sok ? fi.image_len : 0) / 1024), (unsigned)c.manager.servedCount(), dighx, fbuf,
             af == OtaManager::AUTOFETCH_ANY ? "any" : af == OtaManager::AUTOFETCH_SIGNED ? "signed" : "off",
             (unsigned)c.manager.max_hops());

  // ---- start fetching a specific catalogued mOTA (by list index or manifest_id) ----
  } else if (is_cmd(a, "pull|get|download", &rest)) {
#if defined(NRF52_PLATFORM) && defined(OTA_FLASH_STORE) && !defined(OTA_SD_STORE) && \
    !defined(OTA_QSPI_STORE) && !defined(OTA_INTERNAL_BOOTLOADER_UPDATE)
    const char* pull_usage = "usage: ota pull <id> flash [rescue] | folder [validate]   (see `ota ls`)";
#else
    const char* pull_usage = "usage: ota pull <id> flash | folder [validate]   (see `ota ls`)";
#endif
    const char* p = rest; while (*p == ' ') p++;
    // split into "<selector> [destination]": selector = #N / N (catalogue index) or mid hex; destination =
    // flash | folder (MANDATORY - `folder` captures the .mota onto the connected motatool folder as <mid>.mota).
    char selstr[24]; int i = 0;
    while (p[i] && p[i] != ' ' && i < (int)sizeof(selstr) - 1) { selstr[i] = p[i]; i++; }
    selstr[i] = 0;
    const char* dst = p + i; while (*dst == ' ') dst++;
    if (selstr[0] == 0) { strcpy(reply, pull_usage); return true; }
    // resolve the catalogue row (index or explicit manifest_id)
    const OtaManager::CatRow* sel = nullptr; uint8_t mid[4];
    // An eight-digit all-numeric manifest ID is still an ID, not a huge list index. Bare short decimal
    // values retain the legacy index form; `#N` is the unambiguous explicit index spelling.
    size_t selector_len = strlen(selstr);
    bool explicit_index = selstr[0] == '#';
    const char* index_text = explicit_index ? selstr + 1 : selstr;
    bool decimal = *index_text != 0;
    uint16_t index = 0;
    for (const char* x = index_text; *x && decimal; x++) {
      if (*x < '0' || *x > '9') decimal = false;
      else if (index > 255 / 10 || (index == 255 / 10 && (uint8_t)(*x - '0') > 255 % 10)) decimal = false;
      else index = (uint16_t)(index * 10 + (uint8_t)(*x - '0'));
    }
    bool use_index = explicit_index || (selector_len != 8 && decimal);
    if (use_index && decimal) {
      if (index >= 1 && index <= c.manager.catalogCount()) sel = c.manager.catalogRow((uint8_t)(index - 1));
    } else if (!explicit_index && selector_len == 8 && mesh::Utils::fromHex(mid, 4, selstr)) {
      for (uint8_t k = 0; k < c.manager.catalogCount(); k++)
        if (memcmp(c.manager.catalogRow(k)->mid, mid, 4) == 0) { sel = c.manager.catalogRow(k); break; }
    }
    if (!sel) { strcpy(reply, MESH_CLI_REPLY_TEXT("ERR no such update (copy its eight-digit ID from `ota ls`)", "ERR no such update; use ID from `ota ls`")); return true; }
    // destination is MANDATORY: with none given, show the choices (flash always; folder iff a link is up).
    if (*dst == 0) {
#if defined(OTA_SEEDER_ONLY)
      if (c.folder_dest)
        snprintf(reply, 160, "choose a destination: `ota pull %s folder`  (folder: %s)",
                 selstr, c.folder_dest_info);
      else
        strcpy(reply, MESH_CLI_REPLY_TEXT("ERR no folder connected (run motatool serve --tcp)", "ERR no folder; run motatool serve --tcp"));
#else
      if (c.folder_dest)
        snprintf(reply, 160, "choose a destination: `ota pull %s flash` | `ota pull %s folder`  (folder: %s)",
                 selstr, selstr, c.folder_dest_info);
      else
        snprintf(reply, 160, "choose a destination: `ota pull %s flash`  (folder: none connected - motatool serve)",
                 selstr);
#endif
      return true;
    }
    if (c.apply_pending) { strcpy(reply, "ERR busy applying"); return true; }
    // Parse exact destination/options. Prefix matches used to accept typos such as "flashgarbage" and an
    // ignored third token, which is especially unsafe for the explicit no-EndF rescue acknowledgement.
    char destination[8] = {0}, option[10] = {0};
    int parts = parse_two_words(dst, destination, sizeof(destination), option, sizeof(option));
    if (parts < 1 || parts > 2) {
      snprintf(reply, 160, "ERR %s", pull_usage);
      return true;
    }
    bool to_flash = strcmp(destination, "flash") == 0;
    bool to_folder = strcmp(destination, "folder") == 0;
    bool validate = to_folder && parts == 2 && strcmp(option, "validate") == 0;
    bool rescue = to_flash && parts == 2 && strcmp(option, "rescue") == 0;
    if ((!to_flash && !to_folder) || (parts == 2 && !validate && !rescue)) {
      snprintf(reply, 160, "ERR %s", pull_usage);
      return true;
    }

    uint8_t selmid[4]; uint32_t seltgt = sel->target_id; uint8_t selcodec = sel->codec;
    const uint8_t selflags = sel->flags;
    const bool selboot = (selflags & MFLAG_BOOTLOADER) != 0;
    memcpy(selmid, sel->mid, 4);                         // sel may move when catalog traffic arrives

#if defined(NRF52_PLATFORM) && defined(OTA_SD_STORE)
    c.stopSdCacheFetch();                                // explicit operator work owns the receive slot
#endif
    OtaManager::FetchState current = c.manager.fetchState();
    if (current != OtaManager::IDLE && current != OtaManager::FAILED) {
      snprintf(reply, 160, "ERR OTA slot is %s; use `ota cancel` before replacing it", state_word(current));
      return true;
    }

    OtaStore* store = nullptr; const char* dname = nullptr;
    if (to_flash) {
#if defined(OTA_SEEDER_ONLY)
      strcpy(reply, MESH_CLI_REPLY_TEXT("ERR seeder-only build cannot stage or install firmware; use `folder`", "ERR source-only: cannot stage or install; use folder"));
      return true;
#else
      if (selboot) {
#if defined(NRF52_PLATFORM) && \
    (defined(OTA_QSPI_BOOTLOADER_UPDATE) || defined(OTA_INTERNAL_BOOTLOADER_UPDATE) || \
     defined(OTA_SD_BOOTLOADER_UPDATE))
        const OtaBootloaderIdentity& bid = c.bootloaderIdentity();
        const OtaBlCaps& bl = c.bootloaderUpdateCaps();
        if ((selflags & ~MFLAG_SIGNED) != (MFLAG_FULL | MFLAG_BOOTLOADER) ||
            selcodec != CODEC_FULL) {
          strcpy(reply, "ERR malformed bootloader catalog row; capture it to folder for inspection");
          return true;
        }
        if (!ota_bootloader_identity_allowed_for_build(bid) ||
            !ota_bootloader_target_compatible(bid, seltgt)) {
          strcpy(reply, "ERR bootloader package does not match this installed bootloader identity");
          return true;
        }
        if (!ota_bootloader_self_update_caps_valid(bl)) {
          strcpy(reply, "ERR installed bootloader lacks safe LoRa bootloader-update support");
          return true;
        }
#if defined(OTA_SD_BOOTLOADER_UPDATE) || defined(OTA_QSPI_BOOTLOADER_UPDATE)
#if defined(OTA_TOWER_AUTO_STORE)
        if (!c.fetch_store.usesExternal()) {
          strcpy(reply, "ERR bootloader packages require a usable SD card");
          return true;
        }
#endif
        SelfFwInfo sd_self;
        if (!ota_self_firmware(sd_self) ||
            !ota_bootloader_scratch_headroom_valid(
                sd_self.valid, mota_nrf52_app_base(), sd_self.image_len,
                OTA_BOOT_SCRATCH_START) ||
            !ota_bootloader_live_bank_preserves_scratch(
                mota_nrf52_app_base(), sd_self.image_len,
                OTA_BOOT_SCRATCH_START)) {
          strcpy(reply, "ERR running firmware/settings do not preserve E0000 scratch; use local DFU/SWD");
          return true;
        }
#endif
#else
        strcpy(reply, "ERR this build cannot install bootloader packages; use folder capture or USB DFU");
        return true;
#endif
      } else if (!c.manager.codecOk(selcodec)) {
        snprintf(reply, 160,
                 "ERR %s codec %u cannot be installed by this build; use `ota pull %s folder` to capture it",
                 codec_kind(selflags, selcodec), (unsigned)selcodec, selstr);
        return true;
      }
#if defined(NRF52_PLATFORM)
      const OtaBlCaps& bl = selboot ? c.bootloaderUpdateCaps()
                                    : c.bootloaderAppCaps();
      if (!bl.present) {
        strcpy(reply, "ERR bootloader has no mOTA apply support; update it over USB first");
        return true;
      }
      const uint8_t need_abi = selboot ? MOTA_BOOT_FORMAT_VER : MOTA_APP_FORMAT_VER;
      if (bl.apply_abi < need_abi || selcodec >= 16 || !(bl.codec_mask & (1u << selcodec))) {
        snprintf(reply, 160, "ERR bootloader cannot apply mOTA ABI %u codec %u (has abi=%u codecs=0x%x)",
                 need_abi, (unsigned)selcodec, bl.apply_abi, bl.codec_mask);
        return true;
      }
#if defined(OTA_TOWER_AUTO_STORE)
      if (!c.fetch_store.compatible()) {
        snprintf(reply, 160, "ERR OTA storage unsafe: %s", c.fetch_store.selectionReason());
        return true;
      }
#elif defined(OTA_SD_STORE) && !defined(OTA_RAK_AUTO_STORE)
      if (!(bl.storage_flags & OTA_BL_STORAGE_SD)) {
        strcpy(reply, "ERR bootloader cannot apply an update staged on SD; update it over USB first");
        return true;
      }
#elif defined(OTA_RAK_AUTO_STORE)
      // Bootloader packages passed their separate privileged checks above and
      // select internal staging when their manifest arrives. The currently
      // selected application backend must not veto that transition.
      if (!selboot &&
#if defined(OTA_RAK15002_SD_STORE)
          c.fetch_store.usesQspi() &&
#else
          c.fetch_store.usesExternal() &&
#endif
          !(bl.storage_flags & OTA_BL_STORAGE_QSPI)) {
        strcpy(reply, "ERR bootloader cannot apply from detected QSPI storage");
        return true;
      }
#if defined(OTA_RAK15002_SD_STORE)
      if (!selboot && c.fetch_store.usesSd() && bl.optional_sd_app_storage != OTA_BL_STORAGE_SD) {
        strcpy(reply, "ERR bootloader lacks authenticated RAK SD application support");
        return true;
      }
#endif
      if (!selboot && !c.fetch_store.usesExternal() && !c.fetch_store.usesInternal()) {
        snprintf(reply, 160, "ERR OTA storage unsafe: %s", c.fetch_store.selectionReason());
        return true;
      }
#elif defined(OTA_QSPI_STORE)
      if (!(bl.storage_flags & OTA_BL_STORAGE_QSPI)) {
        strcpy(reply, "ERR bootloader cannot apply an update staged on QSPI; update it over USB first");
        return true;
      }
#endif
#endif
#if defined(NRF52_PLATFORM) && defined(OTA_FLASH_STORE) && \
    (!defined(OTA_SD_STORE) || defined(OTA_RAK15002_SD_STORE)) && \
    (!defined(OTA_QSPI_STORE) || defined(OTA_RAK_AUTO_STORE))
      SelfFwInfo self;
      bool has_endf = ota_self_firmware(self) && self.valid;
#if defined(OTA_INTERNAL_BOOTLOADER_UPDATE)
      if (!has_endf) {
        strcpy(reply, "ERR no EndF; shared-slot builds refuse internal pulls; recover via USB/BLE DFU or SWD");
        return true;
      }
      if (rescue) {
        strcpy(reply, "ERR rescue is disabled on shared-slot bootloader-update builds; use `flash`");
        return true;
      }
#else
      if (!has_endf && !rescue) {
        snprintf(reply, 160,
                 "ERR no EndF; retry `ota pull %s flash rescue`, then use `ota rescue install <hash16>`",
                 selstr);
        return true;
      }
      if (!has_endf && seltgt != c.manager.target()) {
        strcpy(reply, "ERR rescue requires an update for this exact target");
        return true;
      }
      if (has_endf && rescue) {
        strcpy(reply, "ERR rescue is only for a running firmware with no valid EndF; use `flash`");
        return true;
      }
#endif
#else
      if (rescue) {
        strcpy(reply, "ERR rescue is available only on internal-flash nRF52 builds");
        return true;
      }
#endif
      store = &c.fetch_store; dname = rescue ? "flash+rescue" : "flash";
#endif
    } else if (to_folder) {
      if (!c.folder_dest) { strcpy(reply, MESH_CLI_REPLY_TEXT("ERR no folder connected (run motatool serve --tcp/--serial)", "ERR no folder; run motatool serve --tcp/--serial")); return true; }
      c.folder_dest->set_mid(selmid); store = c.folder_dest; dname = validate ? "folder+validate" : "folder";
    }
    c.manager.reset_session();
    c.fetch_to_folder = to_folder;
    c.manager.set_fetch_store(store);                        // stage this pull to the chosen destination
    OtaManager::PullResult result = to_folder
        ? c.manager.pull_archive(selmid, seltgt, validate)
        : c.manager.pull(selmid, seltgt, false);
    char midhx[9]; mesh::Utils::toHex(midhx, selmid, 4);
    if (result != OtaManager::PULL_STARTED && result != OtaManager::PULL_RESUMED) {
      c.manager.reset_session();
      c.fetch_to_folder = false;
      c.manager.set_fetch_store(&c.fetch_store);
      const char* why = result == OtaManager::PULL_NO_STORE ? "no destination store"
                      : result == OtaManager::PULL_BUSY ? "receive slot busy" : "invalid manifest id";
      snprintf(reply, 160, "ERR pull did not start: %s", why);
      return true;
    }
    snprintf(reply, 160, "OK %s mid=%s -> %s (primary traffic)",
             c.manager.fetchState() == OtaManager::PAUSED
                 ? "paused (folder I/O error; reconnect to resume)"
                 : result == OtaManager::PULL_RESUMED ? "resuming" : "pulling", midhx, dname);

  // ---- discard the current session (e.g. a stalled old fetch) to free the slot ----
  } else if (is_cmd(a, "drop|cancel|stop", &rest)) {
    if (c.apply_pending) { strcpy(reply, "ERR update is armed; reboot is pending"); return true; }
    OtaManager::FetchState fs = c.manager.fetchState();
    const bool was_folder = c.fetch_to_folder;
    bool was_sd_archive = false;
    char midhx[9]; strcpy(midhx, "-");
    if (fs != OtaManager::IDLE) mesh::Utils::toHex(midhx, c.manager.fetchManifestId(), 4);
#if defined(NRF52_PLATFORM) && defined(OTA_SD_STORE)
    was_sd_archive = c.sdCacheFetching();
    c.stopSdCacheFetch();
#endif
    c.manager.reset_session(); c.manager.want(0); c.manager.want_mid(nullptr);
    if (was_folder && c.folder_dest) c.folder_dest->clear();
    c.fetch_to_folder = false;
    c.manager.set_fetch_store(&c.fetch_store);   // revert to the default flash store (a folder pull switched it)
#if defined(NRF52_PLATFORM) && defined(OTA_RAK_AUTO_STORE)
    c.manager.set_accept_full(c.fetch_store.usesExternal());
#elif defined(MOTA_TRACKER_STAGE)
    // Restore the same application policy used at startup, including after a timeout.
    c.manager.set_accept_full(tracker_stage::supported());
#elif defined(NRF52_PLATFORM) && !defined(OTA_SD_STORE) && !defined(OTA_QSPI_STORE)
    c.manager.set_accept_full(false);
#endif
    const bool discarded = !was_folder && !was_sd_archive &&
                           c.fetch_store.discard();
#if defined(NRF52_PLATFORM) && defined(OTA_RAK15002_SD_STORE) && !defined(OTA_SEEDER_ONLY)
    // Keep cache sources/independent serving mounted; only refresh the
    // application policy after the selected staged file was invalidated.
    c.prepareRakStorage();
#endif
#if defined(NRF52_PLATFORM) && defined(OTA_TOWER_AUTO_STORE)
    if (discarded || (!c.fetch_store.usesExternal() && !c.fetch_store.usesInternal())) {
      c.fetch_store.resetSelection();
      c.prepareTowerStorage();
    }
#endif
    // Fetch cancellation and serving are independent. In particular, a
    // manual serve view can point into serve_buf, so leave the manager
    // view and its caller-owned buffer intact until `ota dev clear` (which
    // detaches the view before releasing the buffer).
    c.session_started_ms = 0;
    if (was_folder) {
      snprintf(reply, 160,
               "OK dropped folder session (was %c mid=%s); host file left untouched",
               fstate_char(fs), midhx);
    } else if (was_sd_archive) {
      snprintf(reply, 160,
               "OK dropped SD archive session (was %c mid=%s); partial retained for resume",
               fstate_char(fs), midhx);
    } else if (!discarded) {
      snprintf(reply, 160,
               "ERR dropped live session (was %c mid=%s), but persistent OTA slot invalidation failed",
               fstate_char(fs), midhx);
    } else {
      snprintf(reply, 160,
               "OK dropped session (was %c mid=%s); OTA receive slot confirmed clear",
               fstate_char(fs), midhx);
    }

  // ---- public own-image source: reads the app, never saved identity/settings ----
  } else if (is_cmd(a, "serve", &rest)) {
    if (*rest == 0 || strcmp(rest, "status") == 0) {
      const bool own_image = c.manager.servingPrimaryManifest(c.serve_self_manifest);
      snprintf(reply, 160,
               "Own firmware: default:%s serving:%s | full unsigned | transfers require TempRadio",
               c.self_serve_supported ? "on" : "off", own_image ? "on" : "off");
    } else if (strcmp(rest, "self") != 0) {
      strcpy(reply, "ERR usage: ota serve [self|status]");
    } else if (!c.self_serve_supported) {
      strcpy(reply, MESH_CLI_REPLY_TEXT("ERR self serve requires ESP32 or external-storage nRF52; host sources use ota folder", "ERR self-serve needs ESP32/external nRF52; use ota folder"));
    } else if (!ota_serve_self(c, 0)) {
      strcpy(reply, MESH_CLI_REPLY_TEXT("ERR serve self (invalid running image or insufficient RAM)", "ERR self-serve: bad image or low RAM"));
    } else {
      char midhx[9]; mesh::Utils::toHex(midhx, c.serve_self_manifest + 20, 4);
      uint32_t image = rd_u32le(c.serve_self_manifest + 11);
      c.manager.announce();
      snprintf(reply, 160,
               "OK serving own fw mid=%s (%u B, flash-backed, unsigned); transfers require TempRadio",
               midhx, (unsigned)image);
    }

  // ---- broadcast our tiny beacon so peers discover us. If not already serving, set up flash-backed
  //      self-serve first (so we're a real, fetchable source of our own running firmware). ----
  } else if (is_cmd(a, "announce|adv", &rest)) {
#if defined(OTA_SEEDER_ONLY)
    c.manager.announce();
    snprintf(reply, 160, "OK beacon sent (serving=%u external mOTA)",
             (unsigned)c.manager.servedCount());
#else
    if (c.self_serve_supported && !c.serving) c.serving = ota_serve_self(c, 0);
    c.manager.announce();
    sprintf(reply, "OK beacon sent (serving=%s)", c.serving ? "self fw" : "nothing");
#endif

  // ---- exact installed bootloader retained-RAM capability (read-only) ----
  } else if (is_cmd(a, "ram", &rest)) {
    if (*rest) {
      strcpy(reply, "ERR usage: ota ram");
    } else {
#if defined(NRF52_PLATFORM) && defined(MESH_NRF52_RESIDENT_UPDATE)
      ota_ram_caps_reply(reply, 160, ota_bootloader_ram_caps(), resident_store(c));
#elif defined(NRF52_PLATFORM)
      ota_ram_caps_reply(reply, 160, ota_bootloader_ram_caps());
#else
      strcpy(reply, "OTA RAM: hybrid=0");
#endif
    }

  // ---- raw-QSPI staging diagnostics (read-only probe; preserves a latched fetch failure) ----
  } else if (is_cmd(a, "qspi|storage", &rest)) {
#ifdef MOTA_TRACKER_STAGE
    if (tracker_stage::supported())
      snprintf(reply, 160, "QSPI LittleFS size=%luK stage=application", (unsigned long)(tracker_stage::maxBytes / 1024));
    else strcpy(reply, "Internal staging. Update OTAFIX for tracker LittleFS");
#elif defined(NRF52_PLATFORM) && defined(OTA_TOWER_AUTO_STORE)
    snprintf(reply, 160, "OTA storage: %s; capacity=%luK; SD primary, internal application deltas only",
             c.fetch_store.selectionReason(), (unsigned long)(c.fetch_store.capacity() / 1024));
#elif defined(NRF52_PLATFORM) && defined(OTA_RAK_AUTO_STORE)
#if defined(OTA_RAK15002_SD_STORE)
    if (c.fetch_store.usesSd()) {
      snprintf(reply, 160, "OTA storage: RAK15002 SD; staged=%lu; use get sdcard free for media space",
               (unsigned long)c.fetch_store.sdStore().staged_size());
    } else
#endif
    if (c.fetch_store.usesQspi()) {
      const uint32_t qspi_capacity = c.fetch_store.qspiCapacity();
      snprintf(reply, 160, "QSPI %s jedec=%06lX size=%luK sr1=%02X stage=%s%s%s",
               c.fetch_store.selectionReason(), (unsigned long)c.fetch_store.jedec_id(),
               (unsigned long)(qspi_capacity / 1024), c.fetch_store.status1(),
               c.fetch_store.last_stage(), c.fetch_store.last_error()[0] ? " error=" : "",
               c.fetch_store.last_error());
    } else if (c.fetch_store.usesInternal()) {
#if defined(OTA_RAK15002_SD_STORE)
      snprintf(reply, 160, "OTA storage: %s; internal capacity=%luK",
               c.fetch_store.selectionReason(), (unsigned long)(c.fetch_store.capacity() / 1024));
#else
      uint32_t rak_id = 0, w25_id = 0;
      OtaStoreQspiNrf52::autoProbeIds(rak_id, w25_id);
      snprintf(reply, 160, "OTA storage: %s; internal capacity=%luK; probe rak=%06lX w25=%06lX",
               c.fetch_store.selectionReason(), (unsigned long)(c.fetch_store.capacity() / 1024),
               (unsigned long)rak_id, (unsigned long)w25_id);
#endif
    } else {
#if defined(OTA_RAK15002_SD_STORE)
      snprintf(reply, 160, "OTA storage: %s; optional storage is prepared by OTA transfer/cache work",
               c.fetch_store.selectionReason());
#else
      uint32_t rak_id = 0, w25_id = 0;
      OtaStoreQspiNrf52::autoProbeIds(rak_id, w25_id);
      snprintf(reply, 160, "OTA storage unsafe: %s; probe rak=%06lX w25=%06lX",
               c.fetch_store.selectionReason(), (unsigned long)rak_id, (unsigned long)w25_id);
#endif
    }
#elif defined(NRF52_PLATFORM) && defined(OTA_QSPI_STORE)
    // This probe only reads JEDEC/SR1. capacity() deliberately preserves a
    // latched fetch failure so asking for diagnostics cannot erase its cause.
    uint32_t qspi_capacity = c.fetch_store.capacity();
    const char *error = c.fetch_store.last_error();
    snprintf(reply, 160, "QSPI jedec=%06lX size=%luK sr1=%02X stage=%s%s%s",
             (unsigned long)c.fetch_store.jedec_id(),
             (unsigned long)(qspi_capacity / 1024), c.fetch_store.status1(),
             c.fetch_store.last_stage(), error[0] ? " error=" : "", error);
#else
    strcpy(reply, MESH_CLI_REPLY_TEXT("ERR this build does not use a QSPI OTA store", "ERR no QSPI OTA store"));
#endif

  // ---- running firmware identity (compare against a delta's base_hash) ----
  } else if (is_cmd(a, "self|id", &rest)) {
    SelfFwInfo fi;
    if (!ota_self_firmware(fi) || !fi.valid) { strcpy(reply, MESH_CLI_REPLY_TEXT("ERR no EndF (firmware lacks the trailer?)", "ERR no EndF firmware trailer")); return true; }
    char hx[17]; mesh::Utils::toHex(hx, fi.body_hash, 8);
    // maxblk is before the optional bootloader diagnostics so it survives the 160-byte remote reply cap.
    int n = snprintf(reply, 160, "self body=%u image=%u base_hash=%s | maxblk:%u",
                     (unsigned)fi.body_len, (unsigned)fi.image_len, hx,
                     (unsigned)ota_max_block_capability());
#if defined(NRF52_PLATFORM)
    // nRF52 applies via the bootloader, so surface whether THIS device's bootloader can install this store.
    const OtaBlCaps& bl = c.bootloaderAppCaps();   // cached (flash scanned once)
#if defined(OTA_SEEDER_ONLY)
    (void)bl;
    snprintf(reply + n, 160 - n, " | source-only; local install disabled");
#elif defined(OTA_TOWER_AUTO_STORE) || defined(OTA_RAK_AUTO_STORE)
    // These adaptive stores choose their backend at runtime. Keep the actual
    // application capability fields ahead of storage text so remote preflight
    // can verify them even when a diagnostic tail reaches the reply limit.
    n += snprintf(reply + n, 160 - n, " abi=%u codecs=0x%x", bl.apply_abi, bl.codec_mask);
#if defined(OTA_TOWER_AUTO_STORE)
    snprintf(reply + n, 160 - n, " | store:%s | bootloader:%s",
             c.fetch_store.usesExternal() ? "SD" : c.fetch_store.usesInternal() ? "internal" : "unsafe",
             c.fetch_store.compatible() ? "apply OK" : "unsupported");
#else
#if defined(OTA_RAK15002_SD_STORE)
    if (c.fetch_store.usesSd()) {
      snprintf(reply + n, 160 - n, " | SD store | bootloader: %s",
               bl.optional_sd_app_storage == OTA_BL_STORAGE_SD ? "authenticated SD apply OK" : "NO SD apply");
    } else
#endif
    if (c.fetch_store.usesQspi()) {
      const uint32_t qspi_capacity = c.fetch_store.qspiCapacity();
      snprintf(reply + n, 160 - n, " | QSPI store:%s%uK | bootloader: %s",
               qspi_capacity ? "" : "ERR ",
               (unsigned)(qspi_capacity / 1024),
               (bl.present && (bl.storage_flags & OTA_BL_STORAGE_QSPI)) ? "QSPI apply OK" : "NO QSPI apply");
    } else if (c.fetch_store.usesInternal()) {
      snprintf(reply + n, 160 - n, " | internal store:%luK | bootloader: %s",
               (unsigned long)(c.fetch_store.capacity() / 1024),
               bl.present ? "delta apply OK" : "NO delta apply");
    } else {
      snprintf(reply + n, 160 - n, " | storage unsafe: %s",
               c.fetch_store.selectionReason());
    }
#endif
#elif defined(OTA_QSPI_STORE)
    uint32_t qspi_capacity = c.fetch_store.capacity();
    n += snprintf(reply + n, 160 - n, " | QSPI store:%s%uK",
                  qspi_capacity ? "" : "ERR ", (unsigned)(qspi_capacity / 1024));
    if (bl.present && (bl.storage_flags & OTA_BL_STORAGE_QSPI))
      snprintf(reply + n, 160 - n, " | bootloader: QSPI apply OK (abi=%u codecs=0x%x)",
               bl.apply_abi, bl.codec_mask);
    else
      snprintf(reply + n, 160 - n,
               " | bootloader: NO QSPI mota-apply support (install will refuse)");
#elif defined(OTA_SD_STORE)
    if (bl.present && (bl.storage_flags & OTA_BL_STORAGE_SD))
      snprintf(reply + n, 160 - n, " | bootloader: SD apply OK (abi=%u codecs=0x%x)", bl.apply_abi, bl.codec_mask);
    else
      snprintf(reply + n, 160 - n, " | bootloader: NO SD mota-apply support (install will refuse)");
#else
#ifdef MOTA_TRACKER_STAGE
    if (tracker_stage::supported()) {
      snprintf(reply + n, 160 - n, " | QSPI store:%luK | bootloader: QSPI apply OK (abi=%u codecs=0x%x)",
               (unsigned long)(tracker_stage::maxBytes / 1024), bl.apply_abi, bl.codec_mask);
      return true;
    }
#endif
    if (bl.present) {
      const uint32_t stage_ceiling = ota_nrf52_effective_stage_ceiling(bl);
      snprintf(reply + n, 160 - n,
               " | bootloader: apply OK (abi=%u codecs=0x%x stage=%05X)",
               bl.apply_abi, bl.codec_mask, (unsigned)stage_ceiling);
    }
    else            snprintf(reply + n, 160 - n, " | bootloader: NO mota-apply support (delta install will refuse)");
#endif
#if MOTA_SETTINGS_ENABLED && defined(OTA_FLASH_STORE) && !defined(OTA_SEEDER_ONLY)
    if (bl.present && (bl.codec_mask & (1u << CODEC_DETOOLS_INPLACE)) &&
#if defined(OTA_RAK_AUTO_STORE) || defined(OTA_TOWER_AUTO_STORE)
        c.fetch_store.usesInternal() &&
#endif
        ota_nrf52_effective_stage_ceiling(bl) == MOTA_NRF52_STAGE_CEILING_EXPANDED) {
#if defined(MESH_NRF52_RESIDENT_UPDATE)
      const uint32_t estimate = ota_delta_estimate(c.fetch_store.capacity(), ota_bootloader_ram_caps(), resident_store(c));
#else
      const uint32_t estimate = ota_delta_estimate(c.fetch_store.capacity(), ota_bootloader_ram_caps());
#endif
      const size_t used = strlen(reply);
      if (estimate && used + sizeof(" | est:999K") <= 160)
        snprintf(reply + used, 160 - used, " | est:%luK", (unsigned long)(estimate / 1024u));
    }
#endif
#endif

  } else if (is_cmd(a, "rescue", &rest)) {
    // Recovery-only nRF52 handoff for firmware whose normal EndF validation is broken. This command is
    // deliberately not an alias or automatic fallback: the operator must name `install` and provide
    // the exact 8-byte base hash carried by the already-fetched package. The bootloader independently
    // hashes the running app and refuses a mismatch before writing any application flash.
#if defined(NRF52_PLATFORM) && defined(OTA_FLASH_STORE) && !defined(OTA_SD_STORE) && \
    !defined(OTA_QSPI_STORE) && !defined(OTA_SEEDER_ONLY) && \
    !defined(OTA_INTERNAL_BOOTLOADER_UPDATE)
    if (c.fetch_to_folder) {
      strcpy(reply, "ERR the complete update was captured to a folder, not staged for install; use `ota cancel`");
      return true;
    }
    const char* hash_text = nullptr;
    uint8_t operator_base_hash[8];
    if (!is_cmd(rest, "install", &hash_text) ||
        !mesh::Utils::fromHex(operator_base_hash, sizeof(operator_base_hash), hash_text)) {
      strcpy(reply, "ERR usage: ota rescue install <hash16>");
      return true;
    }
    if (c.manager.fetchState() != OtaManager::COMPLETE || c.fetch_store.staged_size() == 0) {
      sprintf(reply, "ERR no complete update fetched (fetch=%c %u/%u)",
              fstate_char(c.manager.fetchState()), (unsigned)c.manager.blocksHave(),
              (unsigned)c.manager.blocksTotal());
      return true;
    }
    char m2[100];
    bool ok = c.apply_fetched_rescue(operator_base_hash, m2);
    sprintf(reply, "%s | %s", ok ? "OK" : "ERR", m2);
#elif defined(NRF52_PLATFORM) && defined(OTA_INTERNAL_BOOTLOADER_UPDATE)
    strcpy(reply, "ERR rescue is disabled on shared-slot bootloader-update builds; use local DFU/SWD if EndF is invalid");
#else
    strcpy(reply, "ERR rescue requires an internal-flash nRF52 LoRa OTA build");
#endif

  } else if (is_cmd(a, "bootloader|blupdate", &rest)) {
#if defined(OTA_BOOTLOADER_MIGRATION)
    const char* update_args = nullptr;
    if (is_cmd(rest, "update", &update_args)) {
      if (*update_args) {
        strcpy(reply, "ERR usage: ota bootloader update");
      } else if (!c.embeddedBootloaderIdle()) {
        strcpy(reply, "ERR another OTA operation is active");
      } else {
        bootloader_migration_request(nullptr, reply, 160);
      }
      return true;
    }
    const char* embedded = nullptr;
    if (is_cmd(rest, "embedded", &embedded)) {
      if (*embedded == 0 || strcmp(embedded, "status") == 0) {
        bootloader_migration_status(reply, 160);
      } else if (strcmp(embedded, "audit") == 0) {
        bootloader_migration_audit(reply, 160);
      } else {
        const char* confirmation = nullptr;
        if (!is_cmd(embedded, "install", &confirmation)) {
          strcpy(reply, "ERR usage: ota bootloader embedded [status|audit|install HASH16]");
        } else if (!c.embeddedBootloaderIdle()) {
          strcpy(reply, "ERR another OTA operation is active");
        } else {
          bootloader_migration_request(confirmation, reply, 160);
        }
      }
      return true;
    }
#endif
#if defined(NRF52_PLATFORM) && !defined(OTA_SEEDER_ONLY) && \
    (defined(OTA_QSPI_BOOTLOADER_UPDATE) || defined(OTA_INTERNAL_BOOTLOADER_UPDATE) || \
     defined(OTA_SD_BOOTLOADER_UPDATE))
    const OtaBootloaderIdentity& bid = c.bootloaderIdentity();
    const OtaBlCaps& bl = c.bootloaderUpdateCaps();
    if (*rest == 0 || strcmp(rest, "status") == 0) {
      if (!bid.present || !bid.crc_ok) {
        strcpy(reply, "Bootloader update unavailable: installed embedded manifest/CRC is invalid");
        return true;
      }
      if (!ota_bootloader_identity_allowed_for_build(bid)) {
        strcpy(reply, "Bootloader update unavailable: installed identity does not match this board");
        return true;
      }
      if (!ota_bootloader_self_update_caps_valid(bl)) {
        strcpy(reply, "Bootloader update unavailable: installed bootloader supports application OTA only");
        return true;
      }
      MotaManifest staged;
      char midhx[9] = "-", hashhx[17] = "-";
      const bool ready = c.manager.fetchState() == OtaManager::COMPLETE &&
                         staged_manifest(c, staged) && staged.is_bootloader();
      if (ready) {
        mesh::Utils::toHex(midhx, c.manager.fetchManifestId(), 4);
        mesh::Utils::toHex(hashhx, staged.image_hash, 8);
      }
      snprintf(reply, 160, "BL board=%08X target=%08X name=%s crc=%08X abi=%u caps=%02X | staged:%s mid=%s hash=%s",
               (unsigned)bid.board_id, (unsigned)ota_bootloader_target_id(bid),
               bid.device_name, (unsigned)bid.crc32,
               bl.apply_abi, bl.storage_flags, ready ? "ready" : "none", midhx, hashhx);
      return true;
    }
    const char* confirm = nullptr;
    if (!is_cmd(rest, "install", &confirm)) {
      strcpy(reply, "ERR usage: ota bootloader install <MID8> <HASH16>"); return true;
    }
    char midtxt[9] = {0}, hashtxt[17] = {0};
    if (parse_two_words(confirm, midtxt, sizeof(midtxt), hashtxt, sizeof(hashtxt)) != 2) {
      strcpy(reply, "ERR usage: ota bootloader install <MID8> <HASH16>"); return true;
    }
    uint8_t operator_mid[4], operator_hash8[8];
    if (!parse_hex_exact(midtxt, operator_mid, sizeof(operator_mid)) ||
        !parse_hex_exact(hashtxt, operator_hash8, sizeof(operator_hash8))) {
      strcpy(reply, "ERR MID must be 8 hex and HASH must be 16 hex characters"); return true;
    }
    if (c.apply_pending) { strcpy(reply, "ERR another update is already armed"); return true; }
#if MOTA_PREAPP_PAGES >= 37
    if (!ota_s140_intact() || ota_s140_loan) {
      strcpy(reply, "ERR restore S140 and disable the loan before updating the bootloader");
      return true;
    }
#endif
    if (c.fetch_to_folder || c.manager.fetchState() != OtaManager::COMPLETE ||
        c.fetch_store.staged_size() == 0 || !c.manager.fetched_is_bootloader()) {
      strcpy(reply, "ERR no complete bootloader package in local install storage"); return true;
    }
    char m2[100];
    const bool ok = c.apply_fetched_bootloader(operator_mid, operator_hash8, m2);
    snprintf(reply, 160, "%s | %s", ok ? "OK" : "ERR", m2);
#else
    strcpy(reply, MESH_CLI_REPLY_TEXT("ERR this build cannot update its bootloader over LoRa", "ERR cannot update its bootloader via LoRa"));
#endif

  } else if (is_cmd(a, "installhash", &rest)) {
    // A distinct verb is essential: older releases ignore arguments to
    // `ota install`. Verify and apply in the same mesh-loop command so the
    // four-byte discovery ID cannot substitute another staged package.
    uint8_t expected[32];
    if (!parse_hex_exact(rest, expected, sizeof(expected))) {
      strcpy(reply, "ERR usage: ota installhash <64-hex-container-sha256>");
      return true;
    }
#if defined(OTA_SEEDER_ONLY)
    strcpy(reply, "ERR source-only; cannot install via LoRa");
    return true;
#elif defined(NRF52_PLATFORM) && defined(OTA_SD_STORE)
    if (c.sdCacheFetching()) {
      strcpy(reply, "ERR SD archive capture is active; use `ota cancel` before installing");
      return true;
    }
#endif
#if !defined(OTA_SEEDER_ONLY)
    if (c.apply_pending || c.bootloader_apply_pending) {
      strcpy(reply, "ERR another update is already armed");
      return true;
    }
    if (c.fetch_to_folder || c.manager.fetchState() != OtaManager::COMPLETE ||
        c.fetch_store.staged_size() == 0) {
      strcpy(reply, "ERR no complete update in local install storage");
      return true;
    }
    const VerifyResult verified = ota_verify(c.fetch_store, c.allow);
    if (!verified.integrity_ok() || !verified.container_hash_ok ||
        memcmp(expected, verified.container_hash, sizeof(expected)) != 0) {
      strcpy(reply, "ERR staged package verification or hash mismatch");
      return true;
    }
    char m2[100];
    const bool ok = c.apply_fetched(m2);
    snprintf(reply, 160, "%s | %s", ok ? "OK" : "ERR", m2);
#endif

  } else if (is_cmd(a, "install|apply|applydelta", &rest)) {
    // Apply the fetched update. Destructive (reflashes + reboots) and GATED, not interactive (no "type
    // yes" round-trip - unreliable over LoRa): refuse unless the fetch is COMPLETE, then the apply path
    // validates in order (payload hash -> built-for-this-firmware -> signature/trust) and returns the
    // FIRST failing gate, so the operator knows exactly why it refused; it proceeds only if all pass.
#if defined(OTA_SEEDER_ONLY)
    strcpy(reply, MESH_CLI_REPLY_TEXT("ERR seeder-only build cannot install firmware via LoRa", "ERR source-only; cannot install via LoRa"));
    return true;
#elif defined(NRF52_PLATFORM) && defined(OTA_SD_STORE)
    if (c.sdCacheFetching()) {
      strcpy(reply, "ERR SD archive capture is active; use `ota cancel` before installing");
      return true;
    }
#endif
    if (c.apply_pending || c.bootloader_apply_pending) {
      strcpy(reply, "ERR another update is already armed");
      return true;
    }
    if (c.fetch_to_folder) {
      strcpy(reply, "ERR the complete update was captured to a folder, not staged for install; use `ota cancel`");
      return true;
    }
    if (c.manager.fetchState() != OtaManager::COMPLETE || c.fetch_store.staged_size() == 0) {
      sprintf(reply, "ERR no complete update fetched (fetch=%c %u/%u)",
              fstate_char(c.manager.fetchState()), (unsigned)c.manager.blocksHave(),
              (unsigned)c.manager.blocksTotal());
      return true;
    }
    // On success the slot is armed but NOT yet rebooted - defer so this reply reaches the operator first;
    // the mesh loop reboots once it has been transmitted (same path used by auto-install).
    char m2[100];
    bool ok = c.apply_fetched(m2);
    sprintf(reply, "%s | %s", ok ? "OK" : "ERR", m2);

  // ---- external folder relay: advertise + serve `.mota` from a host daemon over the seeder UART, so the
  //      node hosts MANY images (any architecture) it doesn't hold in flash. Trustless (fetchers verify). --
  } else if (is_cmd(a, "folder|fold", &rest)) {
    const char* p = rest;
    if (strcmp(p, "on") == 0) {
#if defined(OTA_FOLDER_SERIAL)
#if !defined(OTA_SEEDER_ONLY)
      if (c.self_serve_supported && !c.serving) c.serving = ota_serve_self(c, 0);
#endif
      char m2[120]; c.attach_folder(m2, sizeof(m2));
      strncpy(reply, m2, 159); reply[159] = 0;
#else
      strcpy(reply, "ERR not built with OTA_FOLDER_SERIAL (set the seeder UART in platformio.ini)");
#endif
    } else if (strcmp(p, "off") == 0) {
      c.detach_folder(); c.manager.announce();
#if defined(OTA_SEEDER_ONLY)
      strcpy(reply, "OK folder detached (serving nothing)");
#else
      strcpy(reply, c.serving ? "OK folder detached (primary source retained)"
                              : "OK folder detached (no primary source)");
#endif
    } else if (*p == 0) {                                 // status + list served entries (* = our own fw)
      uint16_t offered = 0, advertised = 0;
      bool have_stats = c.folderSourceStats(offered, advertised);
      int n = have_stats
          ? snprintf(reply, 159, "folder=%s host=%u/%u serving=%u:", c.folder_active ? "on" : "off",
                     (unsigned)advertised, (unsigned)offered, (unsigned)c.manager.servedCount())
          : snprintf(reply, 159, "folder=%s serving=%u:", c.folder_active ? "on" : "off",
                     (unsigned)c.manager.servedCount());
      for (uint8_t i = 0; i < c.manager.servedCount() && n < 148; i++) {
        const OtaManager::ServeEntry* e = c.manager.servedEntry(i);
        if (!e) break;
        char midhx[9]; mesh::Utils::toHex(midhx, e->mid, 4);
        n += snprintf(reply + n, 159 - n, " %s%s/%08X", e->is_self ? "*" : "", midhx, (unsigned)e->target_id);
      }
    } else {
      strcpy(reply, "ERR usage: ota folder [on|off]");
    }

  // ---- SD OTA archive: default-on capture of every advertised mOTA, retained and served after reboot. ----
  } else if (is_cmd(a, "cache|archive|seed", &rest)) {
#if defined(NRF52_PLATFORM) && defined(OTA_SD_STORE)
    const char* p = rest;
    if (strcmp(p, "on") == 0 || strcmp(p, "off") == 0) {
      bool enabled = p[1] == 'n';
      if (!c.setSdCacheEnabled(enabled)) {
        snprintf(reply, 160, "ERR SD OTA archive setting failed: %s", c.sd_cache.last_error());
      } else {
        snprintf(reply, 160, "OK SD OTA archive capture %s (saved on card; cached files still seed)",
                 enabled ? "on" : "off");
      }
    } else if (*p != 0) {
      strcpy(reply, "ERR usage: ota cache [on|off]");
    } else if (!c.ensureSdCache()) {
      snprintf(reply, 160, "SD OTA archive unavailable: %s", c.sd_cache.last_error());
    } else {
      OtaManager::FetchState fs = c.manager.fetchState();
      if (c.sdCacheFetching()) {
        char midhx[9]; mesh::Utils::toHex(midhx, c.manager.fetchManifestId(), 4);
        unsigned have = (unsigned)c.manager.blocksHave(), total = (unsigned)c.manager.blocksTotal();
        snprintf(reply, 160, "SD OTA archive: capture=%s cached=%u, saving %s %u/%u",
                 c.sd_cache.autoCaptureEnabled() ? "on" : "off",
                 (unsigned)c.sd_cache.capturedCount(), midhx, have, total);
      } else {
        snprintf(reply, 160, "SD OTA archive: capture=%s cached=%u, %s; `ota cache off` stops new saves",
                 c.sd_cache.autoCaptureEnabled() ? "on" : "off",
                 (unsigned)c.sd_cache.capturedCount(), state_short(fs));
      }
    }
#else
    strcpy(reply, "ERR this target has no SD-backed OTA archive");
#endif

  // ---- policy config (persisted by the caller). conservative defaults: autofetch/autoinstall off ----
  } else if (is_cmd(a, "config|cfg|set", &rest)) {
    const char* p = rest;
    const char* value = nullptr;
#if defined(NRF52_PLATFORM) && defined(OTA_SD_STORE)
    if (strncmp(p, "cache ", 6) == 0 || strncmp(p, "sdseed ", 7) == 0) {
      const char* v = p + (p[0] == 'c' ? 6 : 7);
      bool enabled;
      if (strcmp(v, "on") == 0) enabled = true;
      else if (strcmp(v, "off") == 0) enabled = false;
      else { strcpy(reply, "ERR usage: ota config cache <on|off>"); return true; }
      if (!c.setSdCacheEnabled(enabled))
        snprintf(reply, 160, "ERR SD OTA archive setting failed: %s", c.sd_cache.last_error());
      else
        snprintf(reply, 160, "OK SD OTA archive capture %s (saved on card)", enabled ? "on" : "off");
    } else
#endif
#if defined(OTA_SEEDER_ONLY)
    if (is_cmd(p, "autofetch|autoinstall", &value)) {
      strcpy(reply, MESH_CLI_REPLY_TEXT("ERR seeder-only build keeps autofetch and autoinstall off", "ERR source-only: autofetch/autoinstall off"));
    } else
#endif
    if (is_cmd(p, "autofetch", &value)) {
      uint8_t pol = strcmp(value, "any") == 0    ? OtaManager::AUTOFETCH_ANY
                  : strcmp(value, "signed") == 0 ? OtaManager::AUTOFETCH_SIGNED
                  : strcmp(value, "off") == 0    ? OtaManager::AUTOFETCH_OFF : 0xFF;
      if (pol == 0xFF) { strcpy(reply, "ERR usage: ota config autofetch <off|any|signed>"); return true; }
      c.manager.set_autofetch(pol); c.config_dirty = true; strcpy(reply, "OK autofetch updated (saved)");
    } else if (is_cmd(p, "autoinstall", &value)) {
      uint8_t pol = strcmp(value, "trusted") == 0 ? OtaContext::AUTOINSTALL_TRUSTED
                  : strcmp(value, "off") == 0     ? OtaContext::AUTOINSTALL_OFF : 0xFF;
      if (pol == 0xFF) { strcpy(reply, "ERR usage: ota config autoinstall <off|trusted>"); return true; }
      c.autoinstall = pol; c.config_dirty = true; strcpy(reply, "OK autoinstall updated (saved)");
    } else if (is_cmd(p, "checkpoint", &value)) {    // resume checkpoint cadence (blocks; 0=never)
      uint32_t n;
      if (!mesh::cli::parseUnsignedIntegerStrict(value, n) || n > 4096) { strcpy(reply, "ERR usage: ota config checkpoint <0..4096>  (blocks; 0=never)"); return true; }
      c.manager.set_checkpoint_blocks((uint16_t)n); c.config_dirty = true;
      sprintf(reply, "OK checkpoint every %lu blocks (saved)%s", (unsigned long)n, n == 0 ? " - periodic resume disabled" : "");
    } else if (is_cmd(p, "advert", &value)) {         // beacon re-advertise cadence (minutes; 0=disable)
      uint32_t m;
      if (!mesh::cli::parseUnsignedIntegerStrict(value, m) || m > 10080) { strcpy(reply, "ERR usage: ota config advert <0..10080>  (minutes; 0=disable)"); return true; }
      c.manager.set_advert_mins((uint16_t)m); c.config_dirty = true;
      sprintf(reply, "OK re-advertise every %lu min (saved)%s", (unsigned long)m, m == 0 ? " - periodic advert disabled" : "");
    } else if (is_cmd(p, "hops", &value)) {           // OTA flood reach in hops (0 = direct only)
      uint32_t h;
      if (!mesh::cli::parseUnsignedIntegerStrict(value, h) || h > 8) { strcpy(reply, "ERR usage: ota config hops <0..8>  (hops; 0 = direct only)"); return true; }
      c.manager.set_max_hops((uint8_t)h); c.config_dirty = true;
      sprintf(reply, "OK OTA reach = %lu hop%s (saved)%s", (unsigned long)h, h == 1 ? "" : "s", h == 0 ? " - direct only" : "");
    } else if (*p) {
      strcpy(reply, "ERR unknown OTA config setting");
    } else {                                            // show current policy
      uint8_t af = c.manager.autofetch();
      char speed[16], packet[16];
      formatSpeed(speed, sizeof(speed));
      formatSpeedFactor(effectivePacketPace(c.manager.adaptivePacketSpeed()), packet, sizeof(packet));
#if defined(NRF52_PLATFORM) && defined(OTA_SD_STORE)
      bool cache_ready = c.ensureSdCache();
      snprintf(reply, 160, "ota config: speed=%sx packet=%sx cache=%s/%u autofetch=%s autoinstall=%s checkpoint=%u advert=%umin hops=%u keys=%u", speed, packet,
              cache_ready ? (c.sd_cache.autoCaptureEnabled() ? "on" : "off") : "unavailable",
              cache_ready ? (unsigned)c.sd_cache.capturedCount() : 0,
              af == OtaManager::AUTOFETCH_ANY ? "any" : af == OtaManager::AUTOFETCH_SIGNED ? "signed" : "off",
              c.autoinstall == OtaContext::AUTOINSTALL_TRUSTED ? "trusted" : "off",
              (unsigned)c.manager.checkpoint_blocks(), (unsigned)c.manager.advert_mins(),
              (unsigned)c.manager.max_hops(), (unsigned)c.allow.count());
#else
#if defined(OTA_SEEDER_ONLY)
      snprintf(reply, 160, "ota config: speed=%sx packet=%sx mode=seeder-only autofetch=off autoinstall=off checkpoint=%u advert=%umin hops=%u", speed, packet,
              (unsigned)c.manager.checkpoint_blocks(), (unsigned)c.manager.advert_mins(),
              (unsigned)c.manager.max_hops());
#else
      snprintf(reply, 160, "ota config: speed=%sx packet=%sx autofetch=%s autoinstall=%s checkpoint=%u advert=%umin hops=%u keys=%u (persisted)", speed, packet,
              af == OtaManager::AUTOFETCH_ANY ? "any" : af == OtaManager::AUTOFETCH_SIGNED ? "signed" : "off",
              c.autoinstall == OtaContext::AUTOINSTALL_TRUSTED ? "trusted" : "off",
              (unsigned)c.manager.checkpoint_blocks(), (unsigned)c.manager.advert_mins(),
              (unsigned)c.manager.max_hops(), (unsigned)c.allow.count());
#endif
#endif
    }

  // ---- trusted signer allowlist (security config; persisted): `ota key add|rm <hex>` / `ota key` lists ----
  } else if (is_cmd(a, "key|keys", &rest)) {
    const char* p = rest;
    if (strncmp(p, "add ", 4) == 0) {
      uint8_t pub[32];
      if (mesh::Utils::fromHex(pub, 32, p + 4) && c.allow.add(pub)) { c.config_dirty = true; strcpy(reply, "OK key added (saved)"); }
      else strcpy(reply, "ERR key");
    } else if (strncmp(p, "rm ", 3) == 0 || strncmp(p, "remove ", 7) == 0) {
      uint8_t pub[32]; const char* h = p + (p[0] == 'r' && p[1] == 'm' ? 3 : 7);
      if (mesh::Utils::fromHex(pub, 32, h) && c.allow.remove(pub)) { c.config_dirty = true; strcpy(reply, "OK removed (saved)"); }
      else strcpy(reply, "ERR");
    } else {                                              // bare `ota key` (or `key list`) -> show them
      int n = snprintf(reply, 160, "trusted signer keys (%u):", (unsigned)c.allow.count());
      for (uint8_t i = 0; i < c.allow.count() && n < 140; i++) {
        char hx[17]; mesh::Utils::toHex(hx, c.allow.get(i), 8);
        n += snprintf(reply + n, 160 - n, " %s", hx);
      }
      if (c.allow.count() == 0) strcpy(reply, MESH_CLI_REPLY_TEXT("no trusted signer keys yet (add one with `ota key add <hex>`)", "no trusted signer keys; use `ota key add <hex>`"));
    }

  } else {
    strcpy(reply, MESH_CLI_REPLY_TEXT("Unknown OTA command. Type `ota help`.", "Unknown OTA command; use ota help"));
  }
  return true;
}

// Raw / internal primitives (manual content load + low-level apply steps), under `ota dev ...`.
static bool handle_dev(const char* d, char* reply, OtaContext& c) {
#if defined(OTA_SEEDER_ONLY)
  (void)d;
  (void)c;
  strcpy(reply, MESH_CLI_REPLY_TEXT("ERR ota dev staging/apply is disabled on this seeder-only build", "ERR source-only: ota dev staging/apply disabled"));
#else
  if (strncmp(d, "stage ", 6) == 0) {
    uint32_t sz;
    if (!mesh::cli::parseUnsignedIntegerStrict(d + 6, sz) || sz == 0 || sz > OTA_SERVE_BUF_SIZE) {
      sprintf(reply, "ERR size 1..%u", OTA_SERVE_BUF_SIZE);
    }
    else if (!c.ensureServeBuffer()) { strcpy(reply, "ERR stage OOM"); }
    else { c.manager.clear_primary(); c.serving = false;
           memset(c.serve_buf, 0xFF, sz); c.serve_expected = sz;
           sprintf(reply, "OK stage %u bytes", (unsigned)sz); }

  } else if (strncmp(d, "recv ", 5) == 0) {
    uint8_t tmp[80];
    char arguments[sizeof(tmp) * 2 + 16];
    const char* fields[2];
    size_t count;
    uint32_t off;
    if (!mesh::cli::splitWhitespaceFieldsStrict(d + 5, arguments, sizeof(arguments), fields, 2, count)
        || count != 2 || !mesh::cli::parseUnsignedIntegerStrict(fields[0], off)) {
      strcpy(reply, "ERR usage: ota dev recv <off> <hex>"); return true;
    }
    const char* hex = fields[1];
    int blen = (int)strlen(hex) / 2;
    if (blen <= 0 || blen > (int)sizeof(tmp) || !mesh::Utils::fromHex(tmp, blen, hex)) strcpy(reply, "ERR hex");
    else if (!c.serve_buf || off > c.serve_expected || (uint32_t)blen > c.serve_expected - off) {
      strcpy(reply, "ERR off>size (stage first)");
    } else {
      // A published view points into this buffer. Revoke it before changing
      // bytes, including queued replies that captured its old manifest ID.
      if (c.serving) { c.manager.clear_primary(); c.serving = false; }
      memcpy(c.serve_buf + off, tmp, blen); sprintf(reply, "OK %d@%u", blen, (unsigned)off);
    }

  } else if (strncmp(d, "serve self", 10) == 0) {     // host our own running firmware, served from flash
    if (ota_serve_self(c, 0)) {
      c.serving = true;
      char midhx[9]; mesh::Utils::toHex(midhx, c.serve_self_manifest + 20, 4);
      uint32_t img = (uint32_t)c.serve_self_manifest[11] | ((uint32_t)c.serve_self_manifest[12] << 8)
                   | ((uint32_t)c.serve_self_manifest[13] << 16) | ((uint32_t)c.serve_self_manifest[14] << 24);
      sprintf(reply, "OK serving self fw mid=%s (%u B, flash-backed) - peers can pull it", midhx, (unsigned)img);
    } else strcpy(reply, "ERR serve self (no EndF / image too big / OOM)");
  } else if (strncmp(d, "serve", 5) == 0) {
    if (!c.serve_buf || c.serve_expected == 0) {
      strcpy(reply, "ERR nothing staged");
      return true;
    }
    if (!c.manager.serve(c.serve_buf, c.serve_expected)) {
      strcpy(reply, "ERR serve (bad .mota)"); return true;
    }
    c.serving = true;
    VerifyResult r = ota_verify(c.serve_buf, c.serve_expected, c.allow);
    sprintf(reply, "OK serving | root=%d payload=%d img=%d sig=%d trust=%d",
            r.root_ok, r.payload_ok, r.image_ok, r.sig_ok, r.trusted);

  } else if (is_cmd(d, "resume", &d)) {     // explicit re-adopt of a known/active staged MID (test/debug)
    // Reopening can reset an approved store even when no checkpoint is found.
    if (c.apply_pending || c.bootloader_apply_pending) {
      strcpy(reply, "ERR another update is already armed");
      return true;
    }
    uint8_t mid[4];
    if (*d) {
      if (!parse_hex_exact(d, mid, sizeof(mid))) {
        strcpy(reply, "ERR usage: ota dev resume [mid8]");
        return true;
      }
    } else {
      // With no argument, reuse only an active/requested session MID. After a reboot the operator must
      // name the persisted MID explicitly; nullptr is reserved for policy-governed automatic adoption.
      if (c.manager.fetchState() == OtaManager::IDLE) {
        strcpy(reply, "ERR usage: ota dev resume <mid8>");
        return true;
      }
      memcpy(mid, c.manager.fetchManifestId(), sizeof(mid));
    }
    bool ok = c.manager.resumeStagedExplicit(mid, 0);
    sprintf(reply, "%s resume: sess=%c %u/%u", ok ? "OK" : "ERR", fstate_char(c.manager.fetchState()),
            (unsigned)c.manager.blocksHave(), (unsigned)c.manager.blocksTotal());

  } else if (strncmp(d, "announce", 8) == 0) {
    if (!c.serving) { strcpy(reply, "ERR not serving (ota dev serve first)"); return true; }
    c.manager.announce();
    strcpy(reply, "OK announced");

  } else if (strncmp(d, "verify", 6) == 0) {
    if (c.fetch_to_folder && c.manager.fetchState() == OtaManager::COMPLETE) {
      strcpy(reply, "ERR completed fetch is in the host folder, not local verification storage");
      return true;
    }
#if defined(NRF52_PLATFORM) && \
    (defined(OTA_SD_STORE) || defined(OTA_QSPI_STORE) || defined(OTA_FLASH_STORE))
    if (c.manager.fetchState() == OtaManager::COMPLETE) {
      VerifyResult r = ota_verify(static_cast<const OtaStore&>(c.fetch_store), c.allow);
      sprintf(reply, "verify parsed=%d root=%d payload=%d img=%d signed=%d sig=%d trust=%d | ok=%d auto=%d",
              r.parsed, r.root_ok, r.payload_ok, r.image_ok, r.is_signed, r.sig_ok, r.trusted,
              r.integrity_ok(), r.auto_appliable());
      return true;
    }
#endif
    const uint8_t* buf; uint32_t len;
#if defined(NRF52_PLATFORM) && \
    (defined(OTA_SD_STORE) || defined(OTA_QSPI_STORE) || defined(OTA_FLASH_STORE))
    buf = c.serve_buf; len = c.serve_buf ? c.serve_expected : 0;
#else
    if (c.manager.fetchState() == OtaManager::COMPLETE) { buf = c.fetch_store.data(); len = c.fetch_store.staged_size(); }
    else { buf = c.serve_buf; len = c.serve_buf ? c.serve_expected : 0; }
#endif
    if (len == 0 || !buf) { strcpy(reply, "ERR nothing to verify (flash-staged: applydelta verifies)"); return true; }
    VerifyResult r = ota_verify(buf, len, c.allow);
    sprintf(reply, "verify parsed=%d root=%d payload=%d img=%d signed=%d sig=%d trust=%d | ok=%d auto=%d",
            r.parsed, r.root_ok, r.payload_ok, r.image_ok, r.is_signed, r.sig_ok, r.trusted,
            r.integrity_ok(), r.auto_appliable());

  } else if (strncmp(d, "want ", 5) == 0) {
    const char* p = d + 5; while (*p == ' ') p++;
    if (strncmp(p, "auto", 4) == 0) { c.manager.want(0); c.manager.want_mid(nullptr); strcpy(reply, "OK auto (own target only)"); }
    else { uint32_t t = (uint32_t)strtoul(p, nullptr, 16); c.manager.want(t); c.manager.want_mid(nullptr);
           sprintf(reply, "OK cross-target: will fetch %08X (you ensure HW compatible)", (unsigned)t); }

  } else if (strncmp(d, "apply", 5) == 0) {
    const char* sub = d + 5; while (*sub == ' ') sub++;
    if (strncmp(sub, "slot", 4) == 0) {
      uint32_t addr = 0, size = 0;
      if (ota_apply_slot_info(&addr, &size)) sprintf(reply, "inactive slot addr=0x%X size=%u", (unsigned)addr, (unsigned)size);
      else strcpy(reply, "ERR no A/B slot (apply unsupported on this build)");
    } else if (strncmp(sub, "manifest", 8) == 0) {
      if (c.serve_buf && ota_apply_set_manifest(c.serve_buf, c.serve_expected, c.allow, c.apply_st))
        sprintf(reply, "manifest ok img=%u sig=%d trust=%d", (unsigned)c.apply_st.image_size, c.apply_st.sig_ok, c.apply_st.trusted);
      else strcpy(reply, "ERR manifest parse / not full-image / unsupported");
    } else if (strncmp(sub, "verify", 6) == 0) {
      bool ok = ota_apply_verify_slot(c.apply_st);
      sprintf(reply, "slot image_hash %s (size=%u)", ok ? "MATCH" : "MISMATCH", (unsigned)c.apply_st.image_size);
    } else if (strncmp(sub, "commit", 6) == 0) {
      if (!c.apply_st.slot_ok) { strcpy(reply, "ERR run 'ota dev apply verify' first (slot must match)"); return true; }
      if (c.apply_pending) { strcpy(reply, "ERR update is already armed; reboot is pending"); return true; }
      if (!ota_apply_arm()) { strcpy(reply, "ERR commit failed (no A/B slot?)"); return true; }
      // Use the same deferred path as ordinary installs: it lets this reply
      // drain, then Mesh invokes prepareForOtaReboot() before the reset.
      c.bootloader_apply_pending = false;
      c.apply_at = 0;
      c.apply_hard = 0;
      c.apply_pending = true;
      strcpy(reply, "OK slot armed; guarded reboot pending");
    } else {
      strcpy(reply, "ERR ota dev apply (slot|manifest|verify|commit)");
    }

  } else if (strncmp(d, "clear", 5) == 0) {
    if (c.apply_pending) {
      strcpy(reply, "ERR update is armed; reboot is pending");
      return true;
    }
    const bool was_folder = c.fetch_to_folder;
    bool was_sd_archive = false;
#if defined(NRF52_PLATFORM) && defined(OTA_SD_STORE)
    was_sd_archive = c.sdCacheFetching();
    c.stopSdCacheFetch();
#endif
    c.manager.clear_primary();
    c.serve_expected = 0; c.serving = false; c.releaseServeBuffer();
    c.manager.reset_session();
    if (was_folder && c.folder_dest) c.folder_dest->clear();
    c.fetch_to_folder = false;
    c.manager.set_fetch_store(&c.fetch_store);
    if (was_folder) {
      strcpy(reply, "OK cleared folder session; host file left untouched");
    } else if (was_sd_archive) {
      strcpy(reply, "OK cleared SD archive session; partial retained for resume");
    } else {
      const bool discarded = c.fetch_store.discard();
#if defined(NRF52_PLATFORM) && defined(OTA_RAK15002_SD_STORE) && !defined(OTA_SEEDER_ONLY)
      c.prepareRakStorage();
#endif
#if defined(NRF52_PLATFORM) && defined(OTA_TOWER_AUTO_STORE)
      if (discarded || (!c.fetch_store.usesExternal() && !c.fetch_store.usesInternal())) {
        c.fetch_store.resetSelection();
        c.prepareTowerStorage();
      }
#endif
      strcpy(reply, discarded ? "OK OTA receive slot confirmed clear"
                              : "ERR RAM state cleared; persistent OTA slot invalidation failed");
    }

  } else {
    strcpy(reply, "ota dev: stage|recv|serve|announce|resume [mid8]|verify|want|apply|clear");
  }
#endif
  return true;
}

} // namespace ota
} // namespace mesh
