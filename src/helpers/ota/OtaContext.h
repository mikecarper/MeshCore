#pragma once

#include <stdio.h>          // snprintf (hw_id mismatch message)
#include <stdlib.h>         // malloc/free (lazy ESP32 manual-stage buffer)
#include <string.h>         // strncmp/strncpy (hw_id)
#include "OtaManager.h"
#include "OtaResident.h"
#ifdef MOTA_BOOT_SLOTS_SUPPORTED
#include "OtaDualBoot.h"
#endif
#include "OtaDeflate.h"
#include "OtaStore.h"
#include "SignerAllowlist.h"
#include "OtaManifestPolicy.h"
#include "OtaConfigState.h"
#include "OtaApply.h"
#include "OtaFormat.h"
#include "OtaByteIO.h"
#include "OtaSelf.h"          // ota_self_firmware() - prefer self-describing EndF identity at begin()
#include "OtaSelfServePolicy.h"
#include "OtaBlInfo.h"        // bootloader OTA-apply capability marker (nRF52); cached after first read
#if defined(OTA_BOOTLOADER_MIGRATION)
#include "BootloaderMigration.h"
#endif

// Storage policy for the mOTA context. A "dynamic" context is created on demand
// and handed back once idle, so its multi-kilobyte workspace only occupies RAM
// while an OTA operation is actually in flight:
//   OTA_SHARED_COMPANION_QUEUE - borrows the Companion's offline message queue
//   OTA_HEAP_CONTEXT           - allocates from the heap, failing softly
// Every other build keeps the plain .bss singleton.
#if defined(OTA_SHARED_COMPANION_QUEUE) || defined(OTA_HEAP_CONTEXT)
  #define OTA_DYNAMIC_CONTEXT 1
#else
  #define OTA_DYNAMIC_CONTEXT 0
#endif

#if defined(NRF52_PLATFORM) && defined(OTA_TOWER_AUTO_STORE)
  #include "OtaStoreTowerNrf52.h"
  #include "OtaCacheSdNrf52.h"
#elif defined(NRF52_PLATFORM) && defined(OTA_RAK_AUTO_STORE)
  #include "OtaStoreAdaptiveNrf52.h"
  #if defined(OTA_RAK15002_SD_STORE)
    #include "OtaCacheSdNrf52.h"
  #endif
#elif defined(NRF52_PLATFORM) && defined(OTA_QSPI_STORE)
  #include "OtaStoreQspiNrf52.h"
#elif defined(NRF52_PLATFORM) && defined(OTA_SD_STORE)
  #include "OtaStoreSdNrf52.h"
  #include "OtaCacheSdNrf52.h"
#elif defined(NRF52_PLATFORM) && defined(OTA_FLASH_STORE)
  #include "OtaStoreFlashNrf52.h"
  #include "OtaTrackerStage.h"
#elif defined(ESP32_PLATFORM) && defined(OTA_FLASH_STORE)
  #include "OtaStoreFlashEsp32.h"
#endif
#if defined(OTA_RAK15002_SD_STORE)
  #include "../nrf52/Rak4631SharedSpi.h"
#endif
#if defined(OTA_FOLDER_SERIAL)
  #include "MotaSourceSerial.h"   // relay an external folder served by a host daemon over the USB serial
  #include "../UsbLogging.h"
  #ifndef OTA_FOLDER_SERIAL_STREAM
    #define MESH_OTA_FOLDER_SERIAL_SHARED_CONSOLE 1
    #if defined(NRF52_PLATFORM) \
        || MESH_ESP32_USB_CONSOLE_COOPERATIVE
      // Native USB serial-folder requests share the primary session facade.
      // It prevents a host reset from racing a cached mOTA Stream reference;
      // dedicated-UART overrides retain their normal stream.
      #define OTA_FOLDER_SERIAL_STREAM ::mesh::usbMotaPort()
      #define MESH_OTA_FOLDER_SERIAL_NONBLOCKING_USB 1
    #else
      #define OTA_FOLDER_SERIAL_STREAM Serial    // default: shared USB console
    #endif
  #endif
  #ifndef OTA_FOLDER_SERIAL_BAUD
    #define OTA_FOLDER_SERIAL_BAUD 115200
  #endif
  #ifndef OTA_FOLDER_SERIAL_WRITE_POLICY
    #if defined(MESH_OTA_FOLDER_SERIAL_NONBLOCKING_USB)
      #define OTA_FOLDER_SERIAL_WRITE_POLICY MotaStreamWritePolicy::NoFlush
    #else
      #define OTA_FOLDER_SERIAL_WRITE_POLICY MotaStreamWritePolicy::FlushTransmit
    #endif
  #endif
  // The console Serial is already begun by the example; a DEDICATED UART (override the stream) needs init,
  // so define OTA_FOLDER_SERIAL_BEGIN to have attach_folder() call .begin(baud) on it.
#endif

// Per-device OTA singleton shared by the CLI (OtaCli) and the mesh adapter (the example's MyMesh).
// Holds the session engine, a persistent staging store (fetch), a RAM serve buffer, and the signer
// allowlist. nRF52 uses one of three stores selected by the exact target: internal flash for in-place
// deltas, raw microSD, or dedicated raw QSPI for full images and in-place deltas. One exact microSD
// target also accepts explicitly confirmed signed bootloader packages. Flash-backed stores
// coalesce writes at their erase-page boundary and checkpoint payload before leaf metadata, so an
// interrupted fetch can be verified and resumed without trusting stale progress markers.

namespace mesh {
namespace ota {

class FolderMotaStore;   // pull destination over the seeder link (full type only where instantiated/used)

#ifndef OTA_SERVE_BUF_SIZE
  #if defined(OTA_SEEDER_ONLY)
    // Source-only Companions never accept the manual in-memory stage command.
    // Keep the member valid without reserving 16 KB of nRF52840 SRAM.
    #define OTA_SERVE_BUF_SIZE 1
  // nRF52 self-serving streams from flash; this buffer is only for the manual `ota dev stage` helper.
  // Keep it to one flash page so the OTA singleton does not consume another 16 KB of scarce SRAM.
  #elif defined(NRF52_PLATFORM) && \
        (defined(OTA_FLASH_STORE) || defined(OTA_SD_STORE) || defined(OTA_QSPI_STORE))
    #define OTA_SERVE_BUF_SIZE 4096
  #else
    #define OTA_SERVE_BUF_SIZE 16384
  #endif
#endif
#ifndef OTA_FETCH_BUF_SIZE
#define OTA_FETCH_BUF_SIZE 16384
#endif

struct OtaContext {
#if OTA_DYNAMIC_CONTEXT
  // Release at a main-loop boundary, after callers finish using this context.
  bool release_when_idle = false;
#endif
  OtaManager manager;
#if defined(OTA_SEEDER_ONLY)
  // A seeder-only node never stages an image for itself. Keep a valid default
  // store object for OtaManager, while folder captures replace it with the
  // host-backed FolderMotaStore for the duration of the pull.
  OtaStoreRam<1> fetch_store;
#if defined(NRF52_PLATFORM) && defined(OTA_SD_STORE)
  // An archive is not an installation backend. Source-only boards retain a
  // separate SD owner for the shared FAT volume without granting SD apply.
#if defined(COMPANION_RADIO_FULL)
  OtaStoreSdNrf52& sd_archive_store = companionCard();
#else
  OtaStoreSdNrf52 sd_archive_store;
#endif
  OtaCacheSdNrf52 sd_cache;
#endif
#elif defined(NRF52_PLATFORM) && defined(OTA_TOWER_AUTO_STORE)
  OtaStoreTowerNrf52 fetch_store;            // SD primary, qualified internal delta fallback
  OtaCacheSdNrf52 sd_cache;                 // always owns the stable SD store
#elif defined(NRF52_PLATFORM) && defined(OTA_RAK_AUTO_STORE)
  OtaStoreAdaptiveNrf52 fetch_store;
  #if defined(OTA_RAK15002_SD_STORE)
    OtaCacheSdNrf52 sd_cache;
  #endif
#elif defined(NRF52_PLATFORM) && defined(OTA_QSPI_STORE)
  OtaStoreQspiNrf52 fetch_store;             // persistent raw QSPI staging, full + in-place delta
#elif defined(NRF52_PLATFORM) && defined(OTA_SD_STORE)
  OtaStoreSdNrf52 fetch_store;             // MeshTower V2: persistent SD staging, full + delta
  OtaCacheSdNrf52 sd_cache;                 // persistent capture + source for every OTA container heard
#elif defined(NRF52_PLATFORM) && defined(OTA_FLASH_STORE)
  OtaStoreFlashNrf52 fetch_store;            // persistent flash staging (survives reboot; large deltas)
#elif defined(ESP32_PLATFORM) && defined(OTA_FLASH_STORE)
  OtaStoreFlashEsp32 fetch_store;            // stages in the inactive A/B slot (delta + full, RX-safe)
#else
  OtaStoreRam<OTA_FETCH_BUF_SIZE> fetch_store;
#endif
  SignerAllowlist allow;
#if defined(ESP32_PLATFORM) || (defined(NRF52_PLATFORM) && !defined(OTA_SEEDER_ONLY))
  // Manual `ota dev stage` is a diagnostic path. Keep its buffer out of
  // startup RAM on ESP32 and nRF52 receivers; normal mOTA uses the staging
  // store. A failed allocation is reported by the CLI before any write.
  uint8_t* serve_buf = nullptr;
  bool ensureServeBuffer() {
#if defined(RAK4631_COMBINED_ETHERNET)
    if (rak4631_ethernet_owns_spi()) return false;
#endif
    if (!serve_buf) serve_buf = static_cast<uint8_t*>(malloc(OTA_SERVE_BUF_SIZE));
    return serve_buf != nullptr;
  }
  void releaseServeBuffer() {
    free(serve_buf);
    serve_buf = nullptr;
  }
#else
  uint8_t  serve_buf[OTA_SERVE_BUF_SIZE];
  bool ensureServeBuffer() { return true; }
  void releaseServeBuffer() {}
#endif
  uint32_t serve_expected = 0;   // size declared by `ota stage`
  bool     serving = false;      // manager.serve() succeeded
  // RAK application-storage eligibility survives privileged staging changes.
  // Tower eligibility is established after its deferred SD probe and changes
  // only when an operator ends the pinned transfer and selects storage again.
  bool     self_serve_supported = false;
  // flash-backed self-serve: cached merkle leaves (heap, freed on re-serve) + assembled manifest of our
  // own running firmware. The payload is read from flash per block; only the metadata is held in RAM.
  // serve_self_proof is the encoded-DATA output buffer on encoder-enabled
  // builds. Streaming Merkle proofs need no full copy of the leaf table.
  uint8_t* serve_self_leaves = nullptr;
  uint8_t* serve_self_proof  = nullptr;

  // These raw buffers are owned by the context and are otherwise only freed
  // when self-serve re-allocates them. A dynamic-storage build destroys the
  // context between operations (OTA_HEAP_CONTEXT deletes it; the Companion's
  // borrowed queue runs ~OtaContext() in place), so teardown has to release
  // them or every acquire/release cycle leaks. A self-serving node reaches
  // release with both buffers populated, so this is the normal path, not an
  // edge case.
  ~OtaContext() {
    releaseServeBuffer();          // no-op where serve_buf is a fixed array
    free(serve_self_leaves);
    free(serve_self_proof);
  }
  OtaContext() = default;
  OtaContext(const OtaContext&) = delete;             // would double-free above
  OtaContext& operator=(const OtaContext&) = delete;
  uint8_t  serve_self_manifest[MOTA_MFL];   // fixed-layout full+unsigned manifest-minus-leaves (197 B)
  ApplyState apply_st;           // pending apply (P6)

  // OTA policy (persisted via NodePrefs; autofetch lives in the manager). Conservative defaults: a fresh
  // node discovers + announces but never fetches/installs without operator intent.
  static const uint8_t AUTOINSTALL_OFF = 0, AUTOINSTALL_TRUSTED = 1;
  uint8_t  autoinstall = AUTOINSTALL_OFF;   // 1 = auto-apply a COMPLETE fetch IF signed + allowlisted
  bool     config_dirty = false;            // CLI set a policy/key -> CommonCLI persists + clears
  char     hw_id[33] = {0};                 // this device's hardware tag (from board.getOtaHwId(), set in begin)

  // ---- Pull destinations (`ota pull <id> <dest>`): where a fetched .mota is staged. `flash` (fetch_store,
  //      always present) or `folder` - an external host folder over the seeder link, registered by the app
  //      while a motatool `serve` connection is attached (else no `folder` dest is offered). Captures the
  //      container to the host as <mid>.mota so an exact firmware copy can be pulled for delta-building. ----
  FolderMotaStore* folder_dest = nullptr;   // non-null == a folder destination is currently connected
  char     folder_dest_info[24] = {0};      // human id of the link (e.g. "tcp 192.168.4.5", "serial")
  bool     fetch_to_folder = false;          // COMPLETE belongs to a capture destination, never install it
  FolderMotaStore* disconnected_folder_dest = nullptr;
  uint8_t disconnected_folder_link = 0;
  bool folderCaptureWaiting() const {
    return disconnected_folder_dest && fetch_to_folder
        && manager.fetchState() == OtaManager::PAUSED;
  }
  void set_folder_dest(FolderMotaStore* fs, const char* info) {
    folder_dest = fs;
    strncpy(folder_dest_info, info ? info : "?", sizeof(folder_dest_info) - 1);
    folder_dest_info[sizeof(folder_dest_info) - 1] = 0;
    if (folderCaptureWaiting() && fs == disconnected_folder_dest
        && manager.resumeFetchAfterReconnect()) disconnected_folder_dest = nullptr;
  }
  void clear_folder_dest() { folder_dest = nullptr; folder_dest_info[0] = 0; }

  // True if the staged .mota's hw_id is compatible with this device: equal tags, or either side empty
  // ("unknown" -> can't enforce -> permissive). Brick-safety gate for apply (esp. manual cross-target).
  bool hwMatches(const uint8_t* mhw /*32B, may be null*/) const {
    if (!hw_id[0] || !mhw) return true;
    bool declared = false; for (int i = 0; i < 32; i++) if (mhw[i]) { declared = true; break; }
    if (!declared) return true;
    return strncmp((const char*)mhw, hw_id, 32) == 0;
  }

  bool installHandoffPending() const {
#ifdef MOTA_BOOT_SLOTS_SUPPORTED
    if (ota_slot_upload_busy() || ota_dual_boot_selection_pending()) return true;
#endif
    return apply_pending || bootloader_apply_pending;
  }

  // Apply the COMPLETE fetched .mota (platform dispatch) and arm the slot; sets apply_pending on success
  // so the deferred-reboot path (mesh loop) takes over. Caller ensures the fetch is COMPLETE. Shared by
  // manual `ota applydelta` and the auto-install path.
#if defined(OTA_BOOTLOADER_MIGRATION)
  bool embeddedBootloaderIdle() const {
    const auto state = manager.fetchState();
    return (state == OtaManager::IDLE || state == OtaManager::COMPLETE || state == OtaManager::FAILED) &&
        !installHandoffPending() &&
        !manager.pendingServeJobs() && !manager.pendingManifestJobs()
#if defined(OTA_SD_STORE)
        && !sdCacheFetching()
#endif
        ;
  }
#endif
  bool apply_fetched(char* msg) {
    return apply_fetched_impl(nullptr, false, msg);
  }

  // Automatic installation has an additional anti-replay/rollback gate. Manual `ota install` remains
  // the deliberate operator override for equal or older signed firmware.
  bool apply_fetched_trusted_auto(char* msg) {
    return apply_fetched_impl(nullptr, true, msg);
  }

  // Explicit recovery entry point for an internal-flash nRF52 whose normal EndF validation fails. This
  // is never called by auto-install; the CLI requires the package's exact 8-byte base hash.
  bool apply_fetched_rescue(const uint8_t operator_base_hash[8], char* msg) {
#if defined(OTA_INTERNAL_BOOTLOADER_UPDATE)
    (void)operator_base_hash;
    strncpy(msg, "rescue is disabled on shared-slot bootloader-update builds", 96);
    msg[95] = 0;
    return false;
#else
    return apply_fetched_impl(operator_base_hash, false, msg);
#endif
  }

  bool apply_fetched_impl(const uint8_t* rescue_base_hash, bool trusted_auto, char* msg) {
#if defined(OTA_BOOTLOADER_MIGRATION)
    if (bootloader_migration_pending()) {
      strcpy(msg, "embedded bootloader update is already armed"); return false;
    }
#endif
    // The armed update owns its store and handoff until deferred reboot.
    // Re-entering an applier can reset that handoff before a later read fails.
    if (installHandoffPending()) {
      strcpy(msg, "another update is already armed");
      return false;
    }
    if (fetch_to_folder) {
      strncpy(msg, "refused: completed fetch was captured to a folder, not local install storage", 96);
      msg[95] = 0;
      return false;
    }
#if defined(OTA_SEEDER_ONLY)
    strncpy(msg, "refused: this build serves mOTA images but cannot install one", 96);
    msg[95] = 0;
    return false;
#else
#if !defined(NRF52_PLATFORM) || defined(OTA_SD_STORE) || defined(OTA_QSPI_STORE)
    if (rescue_base_hash) {
      strncpy(msg, "rescue is only for internal-flash nRF52 builds", 96);
      msg[95] = 0;
      return false;
    }
#endif
#if defined(OTA_INTERNAL_BOOTLOADER_UPDATE)
    if (rescue_base_hash) {
      strncpy(msg, "rescue is disabled on shared-slot bootloader-update builds", 96);
      msg[95] = 0;
      return false;
    }
#endif
#if defined(NRF52_PLATFORM) && defined(OTA_SD_STORE)
    if (sdCacheFetching()) {
      strncpy(msg, "refused: SD archive capture owns the OTA receive slot", 96);
      msg[95] = 0;
      return false;
    }
#endif
    // hardware-compatibility gate (brick-safety) - refuse a .mota whose hw_id is for different hardware,
    // independent of signature; covers a manual cross-target `ota dev want` onto an incompatible board.
    {
      uint8_t hdr[8], mb[MOTA_MFL];
      uint32_t total = fetch_store.staged_size();
      // A failed first read must not bypass these policy gates and reach an
      // applier whose later read happens to succeed.
      if (total < 8 + MOTA_MFL + 5 || !fetch_store.read(0, hdr, sizeof(hdr))
          || memcmp(hdr, MOTA_MAGIC, sizeof(MOTA_MAGIC)) != 0
          || rd_u32le(hdr + 4) != total) {
        strncpy(msg, "refused: invalid or unreadable staged header", 96); msg[95] = 0; return false;
      }
      {
        MotaManifest mm;
        if (!fetch_store.read(8, mb, sizeof(mb)) || !mota_parse_manifest(mb, sizeof(mb), mm)) {
          strncpy(msg, "refused: invalid staged manifest", 96); msg[95] = 0; return false;
        }
#if defined(MESH_NRF52_RESIDENT_UPDATE)
        if (!mm.is_signed() || mm.target_id != manager.target() || mm.image_size > RESIDENT_APP_LIMIT) {
          strncpy(msg, "signed dual-stack app required; use ota resident for stacks", 96);
          return false;
        }
        if (mm.is_full() && !mm.is_bootloader()) {
          strncpy(msg, "full resident images require ota resident install", 96);
          return false;
        }
#endif
        if (mm.is_bootloader()) {
          strncpy(msg, "refused: use ota bootloader install <MID8> <HASH16>", 96);
          msg[95] = 0; return false;
        }
#if defined(OTA_TOWER_AUTO_STORE)
        if (!mm.is_signed()) {
          strncpy(msg, "refused: MeshTower application OTA requires a trusted signature", 96);
          msg[95] = 0; return false;
        }
#endif
        if (trusted_auto) {
          SelfFwInfo self;
          if (!mm.is_signed()) {
            strncpy(msg, "refused: trusted auto-install requires a signed package", 96);
            msg[95] = 0; return false;
          }
          if (!ota_self_firmware(self) || !self.valid ||
              !ota_trusted_auto_version_allows(self.fw_version, mm.fw_version)) {
            snprintf(msg, 96,
                     "refused: auto-install needs newer firmware (%08lX -> %08lX); use ota install",
                     (unsigned long)(self.valid ? self.fw_version : 0),
                     (unsigned long)mm.fw_version);
            return false;
          }
        }
        if (!hwMatches(mm.hw_id)) {
          char want[33] = {0}; memcpy(want, mm.hw_id, 32);
          snprintf(msg, 96, "refused: incompatible hardware (%.24s / %.24s)", want, hw_id);
          return false;
        }
      }
    }
    bool ok;
#if defined(NRF52_PLATFORM) && defined(OTA_RAK15002_SD_STORE) && defined(OTA_RAK_AUTO_STORE)
    ok = fetch_store.usesSd()
        ? ota_apply_mota_nrf52(fetch_store.sdStore(), allow, apply_st, msg)
        : fetch_store.usesQspi()
          ? ota_apply_mota_nrf52(fetch_store.externalStore(), allow, apply_st, msg)
          : fetch_store.usesInternal()
            ? ota_apply_mota_nrf52(fetch_store.internalStore(), allow, apply_st, msg)
            : false;
    if (!fetch_store.usesExternal() && !fetch_store.usesInternal())
      strncpy(msg, fetch_store.selectionReason(), 96);
#elif defined(NRF52_PLATFORM) && (defined(OTA_RAK_AUTO_STORE) || defined(OTA_TOWER_AUTO_STORE))
    ok = fetch_store.usesExternal()
        ? ota_apply_mota_nrf52(fetch_store.externalStore(), allow, apply_st, msg)
        : fetch_store.usesInternal()
          ? ota_apply_mota_nrf52(fetch_store.internalStore(), allow, apply_st, msg)
          : false;
    if (!fetch_store.usesExternal() && !fetch_store.usesInternal())
      strncpy(msg, fetch_store.selectionReason(), 96);
#elif defined(NRF52_PLATFORM) && (defined(OTA_SD_STORE) || defined(OTA_QSPI_STORE))
    ok = ota_apply_mota_nrf52(fetch_store, allow, apply_st, msg);
#elif defined(NRF52_PLATFORM) && defined(OTA_FLASH_STORE)
    if (rescue_base_hash) {
      if (fetch_store.is_hybrid()) {
        strncpy(msg, "rescue cannot use volatile hybrid staging", 96);
        msg[95] = 0;
        ok = false;
      } else {
        ok = ota_rescue_mota_nrf52(fetch_store.data(), fetch_store.staged_size(), allow,
                                   rescue_base_hash, manager.target(), apply_st, msg);
      }
    } else {
      ok = ota_apply_mota_nrf52(fetch_store, allow, apply_st, msg);
    }
#elif defined(NRF52_PLATFORM)
    ok = ota_apply_mota_nrf52(fetch_store.data(), fetch_store.staged_size(), allow, apply_st, msg);
#elif defined(ESP32_PLATFORM) && defined(OTA_FLASH_STORE)
    ok = ota_apply_detools_mota(fetch_store, allow, apply_st, msg);
#else
    ok = ota_apply_detools_mota(fetch_store.data(), fetch_store.staged_size(), allow, apply_st, msg);
#endif
    if (ok) { bootloader_apply_pending = false; apply_pending = true; }
    return ok;
#endif
  }

  bool apply_fetched_bootloader(const uint8_t operator_mid[4],
                                const uint8_t operator_hash8[8], char* msg) {
#if defined(OTA_BOOTLOADER_MIGRATION)
    if (bootloader_migration_pending()) {
      strcpy(msg, "embedded bootloader update is already armed"); return false;
    }
#endif
    if (installHandoffPending()) {
      strcpy(msg, "another update is already armed");
      return false;
    }
#if defined(NRF52_PLATFORM) && !defined(OTA_SEEDER_ONLY) && \
    (defined(OTA_QSPI_BOOTLOADER_UPDATE) || defined(OTA_INTERNAL_BOOTLOADER_UPDATE) || \
     defined(OTA_SD_BOOTLOADER_UPDATE))
    if (fetch_to_folder) {
      strncpy(msg, "refused: bootloader package is not in local install storage", 96);
      msg[95] = 0; return false;
    }
    if (manager.fetchState() != OtaManager::COMPLETE || fetch_store.staged_size() == 0) {
      strncpy(msg, "refused: no complete bootloader package fetched", 96);
      msg[95] = 0; return false;
    }
    const OtaBootloaderIdentity& installed = bootloaderIdentity();
#if defined(OTA_TOWER_AUTO_STORE)
    if (!fetch_store.usesExternal()) {
      strncpy(msg, "bootloader package must be staged on SD", 96);
      msg[95] = 0; return false;
    }
    bool ok = ota_prepare_bootloader_update_nrf52(
        fetch_store.sdStore(), allow, installed, manager.fetchManifestId(), operator_mid,
        operator_hash8, apply_st, msg);
#elif defined(OTA_RAK_AUTO_STORE)
    if (!fetch_store.usesInternal()) {
      strncpy(msg, "bootloader package must be staged in internal flash", 96);
      msg[95] = 0; return false;
    }
    bool ok = ota_prepare_bootloader_update_nrf52(
        fetch_store.internalStore(), allow, installed, manager.fetchManifestId(), operator_mid,
        operator_hash8, apply_st, msg);
#else
    bool ok = ota_prepare_bootloader_update_nrf52(
        fetch_store, allow, installed, manager.fetchManifestId(), operator_mid,
        operator_hash8, apply_st, msg);
#endif
    if (ok) { bootloader_apply_pending = true; apply_pending = true; }
    return ok;
#else
    (void)operator_mid; (void)operator_hash8;
    strncpy(msg, "refused: this build cannot update its bootloader over LoRa", 96);
    msg[95] = 0; return false;
#endif
  }

  // Deferred apply-reboot: a verified `ota applydelta` approves the update but does NOT reboot inline,
  // so the CLI can first deliver the "verified; applying" reply (over LoRa it's the only way the
  // operator learns the apply started). The mesh loop then calls ota_reboot_to_apply() once that reply
  // has actually been transmitted. apply_at/apply_hard are mesh-clock deadlines the loop fills in.
  bool     apply_pending = false;
  bool     bootloader_apply_pending = false;
  uint32_t apply_at = 0;         // earliest reboot time (lets the reply get queued + start sending)
  uint32_t apply_hard = 0;       // hard cap, in case the TX queue never idles on a busy node

  // Bootloader OTA-apply capability (nRF52): can THIS device's bootloader apply a .mota? Read from flash
  // ONCE (the scan is ~40 KB) and cached in RAM. On other platforms present=false (apply is in-app).
  OtaBlCaps _bl_caps;
  bool      _bl_caps_read = false;
  const OtaBlCaps& bootloaderAppCaps() {
    if (!_bl_caps_read) { _bl_caps = ota_bootloader_app_caps(); _bl_caps_read = true; }
    return _bl_caps;
  }
  OtaBlCaps _bl_update_caps;
  bool      _bl_update_caps_read = false;
  const OtaBlCaps& bootloaderUpdateCaps() {
    if (!_bl_update_caps_read) {
      _bl_update_caps = ota_bootloader_update_caps();
      _bl_update_caps_read = true;
    }
    return _bl_update_caps;
  }
  OtaBootloaderIdentity _bl_identity;
  bool _bl_identity_read = false;
  const OtaBootloaderIdentity& bootloaderIdentity() {
    if (!_bl_identity_read) {
      ota_installed_bootloader_identity(_bl_identity);
      _bl_identity_read = true;
    }
    return _bl_identity;
  }

  // --- discovery: the "what mOTAs are available around me" view ----------------------------------
  // The catalog (heard mOTAs) + the heard-sources table now live in OtaManager (built from beacons +
  // OTA_HAVE catalog replies, the two-tier discovery). `ota neighbors` renders manager.catalogRow();
  // `ota pull` acts on a mid. Here we only keep the fetch-session age stamp.
  uint32_t session_started_ms = 0;   // when the fetch session last left IDLE (for the age display)
  uint8_t  prev_fstate = OtaManager::IDLE;
  bool     folder_active = false;    // an external `.mota` folder is attached + being relayed
  enum FolderLink : uint8_t {
    FOLDER_LINK_NONE = 0,
    FOLDER_LINK_SERIAL,
    FOLDER_LINK_TCP,
    FOLDER_LINK_BLE,
  };
  FolderLink folderLink() const { return _folder_link; }
  static const char* folderLinkName(FolderLink link) {
    switch (link) {
      case FOLDER_LINK_SERIAL: return "serial";
      case FOLDER_LINK_TCP: return "tcp";
      case FOLDER_LINK_BLE: return "ble";
      default: return "none";
    }
  }
  bool folderSourceStats(uint16_t& offered, uint16_t& advertised) const {
    return manager.sourceStats(_folder_source, offered, advertised);
  }

  bool attach_folder_source(MotaSource* source, FolderLink link, const char* label,
                            char* msg, size_t cap) {
    if (!msg || cap == 0) return false;
#if defined(RAK4631_COMBINED_ETHERNET)
    if (rak4631_ethernet_owns_spi()) {
      snprintf(msg, cap, "ERR turn Ethernet off before attaching an OTA folder");
      return false;
    }
#endif
    if (!source || link == FOLDER_LINK_NONE) {
      strncpy(msg, "ERR invalid folder source", cap);
      msg[cap - 1] = 0;
      return false;
    }
    if (folderCaptureWaiting() && link != disconnected_folder_link) {
      snprintf(msg, cap, "ERR paused capture belongs to %s; cancel it first",
               folderLinkName(static_cast<FolderLink>(disconnected_folder_link)));
      return false;
    }
    if (folder_active && _folder_link != link) {
      snprintf(msg, cap, "ERR folder already attached via %s",
               folderLinkName(_folder_link));
      return false;
    }
    if (folder_active && _folder_source == source) {
      manager.refresh_sources();
      uint16_t offered = 0, advertised = 0;
      manager.sourceStats(source, offered, advertised);
      snprintf(msg, cap, "OK folder refreshed (%s): advertising %u/%u host mOTAs%s",
               label ? label : "external", (unsigned)advertised, (unsigned)offered,
               advertised < offered ? " (some omitted: serve cap/invalid/duplicate)" : "");
      return true;
    }
    if (folder_active && _folder_source) {
      manager.remove_source(_folder_source);       // replace this link without detaching the SD archive
      folder_active = false;
      _folder_link = FOLDER_LINK_NONE;
      _folder_source = nullptr;
    }
    if (!manager.add_source(source)) {
      strncpy(msg, "ERR no free source slot", cap);
      msg[cap - 1] = 0;
      return false;
    }
    folder_active = true;
#if OTA_DYNAMIC_CONTEXT
    release_when_idle = false;
#endif
    _folder_link = link;
    _folder_source = source;
    uint16_t offered = 0, advertised = 0;
    manager.sourceStats(source, offered, advertised);
    snprintf(msg, cap, "OK folder attached (%s): advertising %u/%u host mOTAs%s",
             label ? label : "external", (unsigned)advertised, (unsigned)offered,
             advertised < offered ? " (some omitted: serve cap/invalid/duplicate)" : "");
    return true;
  }

  // Attach/detach an external folder of `.mota` served by a host daemon over the seeder UART (the node
  // then advertises + relays them alongside its own fw). Only built when OTA_FOLDER_SERIAL is configured.
#if defined(OTA_FOLDER_SERIAL)
  static SerialMotaSource& serialFolderSource() {
    static SerialMotaSource src(OTA_FOLDER_SERIAL_STREAM,
                                OTA_FOLDER_SERIAL_WRITE_POLICY, 600);
    return src;
  }
  bool attach_folder(char* msg, size_t cap) {
#ifdef OTA_FOLDER_SERIAL_BEGIN
    OTA_FOLDER_SERIAL_STREAM.begin(OTA_FOLDER_SERIAL_BAUD);     // dedicated UART; console is already up
#endif
    return attach_folder_source(&serialFolderSource(), FOLDER_LINK_SERIAL, "serial", msg, cap);
  }
#endif
  void detach_folder(bool preserve_capture = false) {
    disconnected_folder_dest = nullptr;
    if (!preserve_capture && fetch_to_folder) {
      manager.reset_session();
      manager.set_fetch_store(&fetch_store);
      fetch_to_folder = false;
    }
    clear_folder_dest();
    if (_folder_source) manager.remove_source(_folder_source);
    folder_active = false;
    _folder_link = FOLDER_LINK_NONE;
    _folder_source = nullptr;
#if OTA_DYNAMIC_CONTEXT
    release_when_idle = true;
#endif
  }
  // Network loss differs from an operator detach: keep the chosen capture and
  // its store until reconnect or an explicit reset/cancel, even outside TempRadio.
  void disconnect_folder() {
    FolderMotaStore* destination = folder_dest;
    const uint8_t link = _folder_link;
    const bool paused = destination && fetch_to_folder && manager.pauseFetchForDisconnect();
    detach_folder(true);
    clear_folder_dest();
    if (paused) {
      disconnected_folder_dest = destination;
      disconnected_folder_link = link;
    }
  }

#if defined(RAK4631_COMBINED_ETHERNET)
  // Only the main thread may change ownership. No allocation or SPI access in
  // the DHCP worker is allowed until prepareRakEthernet() has finished.
  bool canReleaseRakEthernet() const {
    const bool own_image = manager.servingPrimaryManifest(serve_self_manifest);
    return manager.fetchState() == OtaManager::IDLE &&
        fetch_store.staged_size() == 0u && !apply_pending && !bootloader_apply_pending &&
        !manager.pendingServeJobs() && !manager.pendingManifestJobs() &&
        (!serving || own_image) && manager.servedCount() <= (own_image ? 1u : 0u) &&
        serve_expected == 0u && !folder_active && !_folder_source && !folder_dest &&
        !disconnected_folder_dest && !fetch_to_folder;
  }

  void refreshRakStorageCapabilities() {
    const bool external = !rak4631_ethernet_owns_spi() && fetch_store.usesExternal();
    manager.set_accept_full(external);
    manager.set_accept_bootloader(
        ota_bootloader_self_update_caps_valid(bootloaderUpdateCaps()));
    manager.set_apply_codec(CODEC_DETOOLS_INPLACE);
    manager.set_fetch_store(&fetch_store);
    manager.set_archive_interest(false);
    self_serve_supported = ota_self_serve_supported(external);
#if MESHCORE_OTA_DEVICE_DEFLATE
    manager.set_transport_deflate_encoder(self_serve_supported ? ota_transport_deflate : nullptr);
#endif
  }

  void releaseRakIdleServingBuffers() {
    // The idle preflight admits only our automatic own-image view, never a
    // manual or folder source. Revoke it before freeing the caller-owned RAM.
    manager.clear_primary();
    serving = false;
    free(serve_self_leaves); free(serve_self_proof);
    serve_self_leaves = serve_self_proof = nullptr;
    releaseServeBuffer();
    serve_expected = 0u;
  }

  bool prepareRakEthernet(char* error, size_t cap) {
    if (!error || !cap) return false;
    error[0] = 0;
    if (rak4631_ethernet_owns_spi()) {
      snprintf(error, cap, "ERR Ethernet already owns WisBlock SPI");
      return false;
    }
    if (!canReleaseRakEthernet()) {
      snprintf(error, cap, "ERR OTA busy; cancel transfer, clear manual serve and detach folder first");
      return false;
    }
    const uint8_t detected = OtaStoreQspiNrf52::autoDetect();
    uint32_t rak_id = 0, w25_id = 0;
    OtaStoreQspiNrf52::autoProbeIds(rak_id, w25_id);
    (void)w25_id;
    if (detected == 1u || detected == 3u) {
      snprintf(error, cap, "ERR RAK15001 and Ethernet share chip-select 26; remove RAK15001 first");
      return false;
    }
    if (rak_id != 0u && rak_id != 0xFFFFFFu) {
      snprintf(error, cap, "ERR unknown SPI device on Ethernet chip-select 26 (%06lX)",
               (unsigned long)rak_id);
      return false;
    }
    const OtaBlCaps& caps = bootloaderAppCaps();
    const bool qspi_bootloader = caps.present && (caps.storage_flags & OTA_BL_STORAGE_QSPI);
    const OtaBootloaderIdentity& identity = bootloaderIdentity();
    if (rak_storage_choice(0u, qspi_bootloader, identity.present && identity.crc_ok,
                           identity.device_name, false,
                           caps.optional_app_storage ==
                               (OTA_BL_STORAGE_QSPI | OTA_BL_STORAGE_HEADER_W25)) !=
        RakStorageChoice::Internal) {
      snprintf(error, cap, "ERR installed bootloader cannot use internal OTA with Ethernet");
      return false;
    }
    if (!fetch_store.resetSelection()) {
      snprintf(error, cap, "ERR staged OTA data must be cancelled before enabling Ethernet");
      return false;
    }
    releaseRakIdleServingBuffers();
    rak4631_set_ethernet_spi_owner(true);
    refreshRakStorageCapabilities();
    // The policy check above and the adaptive store must agree before the
    // caller allocates a worker or lets the Ethernet library touch hardware.
    if (!fetch_store.usesInternal()) {
      rak4631_set_ethernet_spi_owner(false);
      fetch_store.resetSelection();
      refreshRakStorageCapabilities();
      snprintf(error, cap, "ERR internal OTA selection failed; Ethernet remains off");
      return false;
    }
    return true;
  }

  bool releaseRakEthernet() {
    if (!rak4631_ethernet_owns_spi()) return true;
    // OFF is cooperative. A transfer can start after its first preflight;
    // keep the safe internal backend pinned and let the main loop retry after
    // cancellation/completion. The Ethernet worker and SPI are already gone.
    if (!canReleaseRakEthernet() || !fetch_store.resetSelection()) return false;
    releaseRakIdleServingBuffers();
    rak4631_set_ethernet_spi_owner(false);
    refreshRakStorageCapabilities();
    return true;
  }
#endif

#if defined(OTA_RAK15002_SD_STORE)
  bool canReleaseRakSdForEthernet() const {
    const bool own_image = manager.servingPrimaryManifest(serve_self_manifest);
    return manager.fetchState() == OtaManager::IDLE && fetch_store.staged_size() == 0u &&
        !apply_pending && !bootloader_apply_pending && !_sd_cache_fetching &&
        !manager.pendingServeJobs() && !manager.pendingManifestJobs() &&
        (!serving || own_image) && serve_expected == 0u && !folder_active &&
        !_folder_source && !folder_dest && !disconnected_folder_dest && !fetch_to_folder;
  }

  bool prepareRakSdForEthernet() {
    if (!canReleaseRakSdForEthernet()) return false;
    if (_sd_cache_source_attached) manager.remove_source(&sd_cache);
    _sd_cache_source_attached = false;
    sd_cache.resetMedia();
    if (!sdStagingStore().releaseBus()) return false;
#if !defined(OTA_SEEDER_ONLY)
    if (!fetch_store.resetSelection()) return false;
    manager.set_accept_full(false);
#endif
    manager.clear_primary();
    serving = false;
    free(serve_self_leaves); free(serve_self_proof);
    serve_self_leaves = serve_self_proof = nullptr;
    releaseServeBuffer();
    serve_expected = 0;
    manager.set_archive_interest(false);
    _sd_cache_init_retry_at = 0;
    return true;
  }

  bool releasedRakSdEthernet() {
    if (!canReleaseRakSdForEthernet()) return false;
#if !defined(OTA_SEEDER_ONLY)
    if (!fetch_store.resetSelection()) return false;
    manager.set_accept_full(false);
#endif
    manager.set_archive_interest(true);
    _sd_cache_init_retry_at = 0;
    return true; // The next normal main-loop service may probe, never this callback.
  }
#endif

#if defined(OTA_RAK15002_SD_STORE) && !defined(OTA_SEEDER_ONLY)
  // Only actual OTA work may probe the optional card. Boot/status paths leave
  // the selector untouched, and a selected transfer never changes its medium.
  bool prepareRakStorage() {
    const bool usable = fetch_store.selectStorage();
    const bool external = usable && fetch_store.usesExternal() && !rak4631_ethernet_owns_spi();
    manager.set_accept_full(external);
    manager.set_accept_bootloader(ota_bootloader_self_update_caps_valid(bootloaderUpdateCaps()));
    const bool was_self_serve_supported = self_serve_supported;
    self_serve_supported = ota_self_serve_supported(external);
    if (was_self_serve_supported && !self_serve_supported &&
        manager.servingPrimaryManifest(serve_self_manifest)) {
      manager.clear_primary();
      serving = false;
    }
#if MESHCORE_OTA_DEVICE_DEFLATE
    manager.set_transport_deflate_encoder(self_serve_supported ? ota_transport_deflate : nullptr);
#endif
    if (!fetch_store.usesSd()) manager.set_archive_interest(false);
    return usable;
  }
#endif

#if defined(NRF52_PLATFORM) && defined(OTA_SD_STORE)
  OtaStoreSdNrf52& sdStagingStore() {
#if defined(OTA_SEEDER_ONLY)
    return sd_archive_store;
#elif defined(OTA_TOWER_AUTO_STORE)
    return fetch_store.sdStore();
#elif defined(OTA_RAK15002_SD_STORE) && defined(OTA_RAK_AUTO_STORE)
    return fetch_store.sdStore();
#else
    return fetch_store;
#endif
  }

#if defined(OTA_TOWER_AUTO_STORE)
  // Probe only after startup or an explicit OTA command. Selection is latched
  // until operator cancellation, including a failed/paused transfer.
  bool prepareTowerStorage() {
    const bool usable = fetch_store.selectStorage();
    const bool external = usable && fetch_store.usesExternal();
    const bool was_self_serve_supported = self_serve_supported;
    manager.set_accept_full(external);
    manager.set_accept_bootloader(external &&
        ota_bootloader_self_update_caps_valid(bootloaderUpdateCaps()));
    self_serve_supported = ota_self_serve_supported(external);
    if (was_self_serve_supported && !self_serve_supported &&
        manager.servingPrimaryManifest(serve_self_manifest)) {
      manager.clear_primary();
      serving = false;
    }
#if MESHCORE_OTA_DEVICE_DEFLATE
    manager.set_transport_deflate_encoder(self_serve_supported ? ota_transport_deflate : nullptr);
#endif
    if (!external) manager.set_archive_interest(false);
    return usable;
  }
#endif

  // Initialize and attach the persistent source lazily. This lets Mesh::begin finish quickly when no card
  // is inserted, while archive interest is already enabled so early OTA advertisements still get queried.
  bool ensureSdCache() {
#if defined(OTA_RAK15002_SD_STORE)
    if (rak4631_ethernet_owns_spi()) return false;
#if !defined(OTA_SEEDER_ONLY)
    if (!prepareRakStorage() || !fetch_store.usesSd()) return false;
#endif
#endif
    sd_cache.attach(sdStagingStore());
#if defined(OTA_TOWER_AUTO_STORE)
    if (!prepareTowerStorage() || !fetch_store.usesExternal()) return false;
#endif
    if (!sd_cache.initialize()) return false;
    if (!_sd_cache_source_attached) {
      if (!manager.add_source(&sd_cache)) return false;
      _sd_cache_source_attached = true;
    }
    manager.set_archive_interest(sd_cache.autoCaptureEnabled());
    return true;
  }

  bool setSdCacheEnabled(bool enabled) {
    if (!ensureSdCache()) return false;
    bool saved = sd_cache.setAutoCaptureEnabled(enabled);
    // The marker create/remove can succeed even if the card's final sync reports late. Keep the live
    // manager consistent with the cache object's actual state while still reporting the persistence error.
    bool active = sd_cache.autoCaptureEnabled();
    manager.set_archive_interest(active);
    if (!active) stopSdCacheFetch();
    else if (saved) manager.queryAll();
    return saved;
  }

  bool sdCacheFetching() const { return _sd_cache_fetching; }

  // Give install-oriented/manual work immediate ownership of OtaManager's single receive slot. The partial
  // archive remains on SD and is resumed later instead of being discarded.
  void stopSdCacheFetch() {
    if (!_sd_cache_fetching) return;
    sd_cache.checkpoint();
    manager.reset_session();
    manager.want(0);
    manager.want_mid(nullptr);
    manager.set_fetch_store(&fetch_store);
    fetch_to_folder = false;
    _sd_cache_fetching = false;
  }

  // Close every archive handle before card-wide format/erase, then rebuild the source view afterwards.
  void prepareSdCardReset() {
    stopSdCacheFetch();
    if (_sd_cache_source_attached) manager.remove_source(&sd_cache);
    _sd_cache_source_attached = false;
    sd_cache.resetMedia();
    manager.set_fetch_store(&fetch_store);
    manager.set_archive_interest(true);        // a freshly formatted card defaults to capture on
    _sd_cache_init_retry_at = 0;
  }

  void finishSdCardReset(uint32_t now) {
    sd_cache.resetMedia();
#if defined(OTA_TOWER_AUTO_STORE)
    fetch_store.resetSelection();
#elif defined(OTA_RAK15002_SD_STORE) && !defined(OTA_SEEDER_ONLY)
    if (!fetch_store.resetSelection()) return;
#endif
    _sd_cache_init_retry_at = now;
    ensureSdCache();
  }

  void serviceSdCache(uint32_t now) {
#if defined(OTA_RAK15002_SD_STORE)
    if (rak4631_ethernet_owns_spi()) return;
#if !defined(OTA_SEEDER_ONLY)
    if (!prepareRakStorage() || !fetch_store.usesSd()) return;
#endif
#endif
#if defined(OTA_TOWER_AUTO_STORE)
    if (!prepareTowerStorage() || !fetch_store.usesExternal()) {
      if (_sd_cache_source_attached) manager.remove_source(&sd_cache);
      _sd_cache_source_attached = false;
      return;
    }
#endif
    if (!_sd_cache_source_attached) {
      if (_sd_cache_init_retry_at && (int32_t)(now - _sd_cache_init_retry_at) < 0) return;
      if (!ensureSdCache()) {
        _sd_cache_init_retry_at = now + 60000UL;
        return;
      }
      _sd_cache_init_retry_at = 0;
    }

    if (_sd_cache_fetching) {
      OtaManager::FetchState state = manager.fetchState();
      if (state == OtaManager::COMPLETE) {
        _sd_cache_fetching = false;            // cache store already finalized + published the file
        manager.reset_session();
        manager.want(0);
        manager.want_mid(nullptr);
        manager.set_fetch_store(&fetch_store);
        manager.refresh_sources();
        manager.announce();                    // peers learn the expanded persistent served set immediately
        _sd_cache_next_at = now + 3000UL;
      } else if (state == OtaManager::FAILED || state == OtaManager::PAUSED) {
        manager.deferCatalog(_sd_cache_mid, now + 300000UL);
        stopSdCacheFetch();                    // retain .part; a later pass resumes its verified blocks
        _sd_cache_next_at = now + 3000UL;
      } else if (state == OtaManager::IDLE) {
        // A CLI/reset path may have reset the manager directly. Never leave the archive ownership flag
        // wedged merely because the shared manager reached IDLE outside this service function.
        stopSdCacheFetch();
        _sd_cache_next_at = now + 3000UL;
      }
      return;
    }

    if (!sd_cache.autoCaptureEnabled() || apply_pending || manager.fetchState() != OtaManager::IDLE ||
        (_sd_cache_next_at && (int32_t)(now - _sd_cache_next_at) < 0)) return;

    // The index is also the publication limit: do not download containers
    // that cannot be served. contains() can discover a valid file and grow
    // the index, so recheck capacity before considering each catalog row.
    for (uint8_t i = 0; i < manager.catalogCount() &&
         sd_cache.capturedCount() < OTA_SD_CACHE_MAX; i++) {
      const OtaManager::CatRow* row = manager.catalogRow(i);
      if (!row || row->have_max == 0 || sd_cache.contains(row->mid)) continue;
      if (!manager.catalogReady(row, now)) continue;

      memcpy(_sd_cache_mid, row->mid, 4);
      sd_cache.set_mid(row->mid);
      manager.set_fetch_store(&sd_cache);
      fetch_to_folder = false;
      _sd_cache_fetching = true;
      manager.pull_archive(row->mid, row->target_id);
      return;
    }
  }
#endif

  void track_session(uint8_t fstate, uint32_t now) {            // stamp the session start (age display)
    if (fstate != prev_fstate) {
      if (prev_fstate == OtaManager::IDLE && fstate != OtaManager::IDLE) session_started_ms = now;
      prev_fstate = fstate;
    }
  }

  void begin(uint32_t target_id, OtaSend send, void* ctx, const char* hw = nullptr) {
    // Prefer the firmware's SELF-DESCRIBING EndF identity (docs Section 2) over the build-flag values the caller
    // passed - it's correct on any build (build.sh injection, bare IDE build, ...), so `ota ls`/`status`
    // and fetch-routing show the right hardware/role instead of 0 / "".
    SelfFwInfo _fi;
    if (ota_self_firmware(_fi) && _fi.valid) {
      if (_fi.target_id) target_id = _fi.target_id;
      if (_fi.hw_id[0]) hw = _fi.hw_id;
    }
#if defined(OTA_SEEDER_ONLY)
    // This role advertises only host-provided containers. A zero local target
    // prevents auto-selection of firmware for the seeder itself.
    target_id = 0;
#endif
    manager.begin(target_id, send, ctx);
#if !defined(OTA_SEEDER_ONLY)
    manager.set_manifest_admission([](void* context, const MotaManifest& manifest) {
      return ota_manifest_trusted(manifest, static_cast<OtaContext*>(context)->allow);
    }, this);
#endif
#if defined(MOTA_MIGRATION_TARGET_ID)
    // Legacy observer images keep their deployed target identity for serving
    // and diagnostics, but automatically accept one canonical successor image.
    manager.set_auto_migration_target((uint32_t)(MOTA_MIGRATION_TARGET_ID));
#endif
    // Every OTA-capable application can receive ordinary raw RFC1951 transport blocks. OtaManager advertises
    // that permission only because this exact, bounded decoder is registered; non-OTA builds do not compile
    // OtaContext or link the decoder implementation.
    manager.set_transport_deflate_decoder(ota_transport_inflate);
    manager.set_auto_version_floor(_fi.valid ? _fi.fw_version : 0, true);
    fetch_to_folder = false;
    if (hw) { strncpy(hw_id, hw, sizeof(hw_id) - 1); hw_id[sizeof(hw_id) - 1] = 0; }
    // a node only fetches firmware it can apply: ESP32 A/B -> sequential, nRF52 single-slot -> in-place
#if defined(OTA_SEEDER_ONLY)
    manager.set_accept_full(true);
    manager.set_autofetch(OtaManager::AUTOFETCH_OFF);
    autoinstall = AUTOINSTALL_OFF;
#elif defined(NRF52_PLATFORM) && defined(OTA_TOWER_AUTO_STORE)
    // An SD probe can block when the socket is empty. Bring up USB and the
    // radio before determining the optional storage backend in the main loop.
    manager.set_accept_full(false);
    manager.set_apply_codec(CODEC_DETOOLS_INPLACE);
#elif defined(NRF52_PLATFORM) && defined(OTA_RAK_AUTO_STORE)
#if defined(OTA_RAK15002_SD_STORE)
    manager.set_accept_full(false); // defer optional SD/NOR probing until startup finishes
#else
    manager.set_accept_full(fetch_store.usesExternal());
#endif
    manager.set_apply_codec(CODEC_DETOOLS_INPLACE);
#elif defined(NRF52_PLATFORM) && (defined(OTA_SD_STORE) || defined(OTA_QSPI_STORE))
    manager.set_accept_full(true);
    manager.set_apply_codec(CODEC_DETOOLS_INPLACE);
#elif defined(NRF52_PLATFORM)
#ifdef MOTA_TRACKER_STAGE
    manager.set_accept_full(tracker_stage::supported());
#else
    manager.set_accept_full(false);                       // single-slot bootloader applies deltas only
#endif
    manager.set_apply_codec(CODEC_DETOOLS_INPLACE);
#elif defined(ESP32_PLATFORM)
    manager.set_accept_full(true);
    manager.set_apply_codec(CODEC_DETOOLS_SEQUENTIAL);   // preferred (streams straight to the slot)
    manager.set_apply_codec2(CODEC_DETOOLS_INPLACE);     // also accepted -> a single in-place .mota fits both
#endif
#if defined(NRF52_PLATFORM) && !defined(OTA_SEEDER_ONLY)
    if (ota_bootloader_can_apply(MOTA_APP_FORMAT_VER, CODEC_DETOOLS_INPLACE_UPKR))
      manager.set_apply_codec2(CODEC_DETOOLS_INPLACE_UPKR);
#endif
#if defined(NRF52_PLATFORM) && \
    (defined(OTA_QSPI_BOOTLOADER_UPDATE) || defined(OTA_INTERNAL_BOOTLOADER_UPDATE) || \
     defined(OTA_SD_BOOTLOADER_UPDATE))
#if defined(OTA_TOWER_AUTO_STORE)
    manager.set_accept_bootloader(false);
#elif defined(OTA_RAK_AUTO_STORE)
    manager.set_accept_bootloader(
        ota_bootloader_self_update_caps_valid(ota_bootloader_update_caps()));
#elif defined(SENSECAP_SOLAR_P1) || defined(OTA_QSPI_BOOT_WIO_L1) || \
      defined(OTA_QSPI_BOOT_TECHO) || defined(OTA_QSPI_BOOT_TECHO_LITE) || \
      defined(OTA_QSPI_BOOT_THINKNODE_M1) || defined(OTA_QSPI_BOOT_THINKNODE_M6)
    manager.set_accept_bootloader(
        ota_bootloader_identity_allowed_for_build(bootloaderIdentity()) &&
        ota_bootloader_self_update_caps_valid(bootloaderUpdateCaps()));
#else
    manager.set_accept_bootloader(true);
#endif
#else
    manager.set_accept_bootloader(false);
#endif
    manager.set_fetch_store(&fetch_store);
#if defined(NRF52_PLATFORM) && (defined(OTA_TOWER_AUTO_STORE) || \
    (defined(OTA_RAK15002_SD_STORE) && !defined(OTA_SEEDER_ONLY)))
    self_serve_supported = false;
#elif defined(NRF52_PLATFORM) && defined(OTA_RAK_AUTO_STORE) && !defined(OTA_SEEDER_ONLY)
    self_serve_supported = ota_self_serve_supported(fetch_store.usesExternal());
#else
    self_serve_supported = ota_self_serve_supported();
#endif
#if MESHCORE_OTA_DEVICE_DEFLATE
    // Register only on qualified full-image nodes (adaptive RAK eligibility
    // is the application backend latched above). Host precompressed blocks
    // still take precedence in OtaManager; receiver checks are unchanged.
    manager.set_transport_deflate_encoder(self_serve_supported ? ota_transport_deflate : nullptr);
#endif
#if defined(NRF52_PLATFORM) && defined(OTA_SD_STORE)
    sd_cache.attach(sdStagingStore());
    manager.set_archive_interest(true);        // default on; the SD marker can turn it off at first mount
#endif
  }

private:
  FolderLink _folder_link = FOLDER_LINK_NONE;
  MotaSource* _folder_source = nullptr;
#if defined(NRF52_PLATFORM) && defined(OTA_SD_STORE)
  bool _sd_cache_source_attached = false;
  bool _sd_cache_fetching = false;
  uint8_t _sd_cache_mid[4] = {0};
  uint32_t _sd_cache_init_retry_at = 0;
  uint32_t _sd_cache_next_at = 0;
#endif
};

#if defined(OTA_HEAP_CONTEXT)
static_assert(sizeof(OtaContext) <= 16384,
              "Update the heap OTA runtime RAM budget in check_firmware_ram.py");
#endif

OtaContext& ota_ctx();   // process-wide context

// Dynamic builds return null outside an acquired workspace. Static builds
// always return their process-wide context.
OtaContext* ota_context_if_active();
// Optional role-specific policy reload; registration updates idle/active policy
// without allocating a context. A failed load leaves the prior policy intact.
void ota_set_context_config_loader(bool (*load)(OtaConfigState&));
bool ota_acquire_context(char* reply, size_t cap, bool drain_queue = false,
                         uint16_t* drained = nullptr);
void ota_begin_context(uint32_t target, OtaSend send, void* ctx,
                       const char* hw, const uint8_t* seeder_id);
// Identity can become available after Mesh::begin or change through key import.
// Refresh both active and future OTA sessions without resetting transfer state.
void ota_refresh_seeder_identity(const uint8_t* seeder_id);
uint8_t ota_hop_limit();

#if defined(OTA_SHARED_COMPANION_QUEUE)
#if (!defined(NRF52_PLATFORM) && !defined(ESP32_PLATFORM)) || \
    !defined(OTA_SEEDER_ONLY) || !defined(COMPANION_RADIO_FULL)
#error "Shared mOTA queue storage requires an nRF52 or ESP32 Full source-only Companion"
#endif
#if defined(OTA_HEAP_CONTEXT)
#error "OTA_HEAP_CONTEXT and OTA_SHARED_COMPANION_QUEUE both own the context storage"
#endif
#endif

#if OTA_DYNAMIC_CONTEXT
// ota_ctx() is only valid while storage is held. Callers that can run before a
// successful ota_acquire_context() must gate on ota_context_if_active() first.
void ota_set_context_storage(void* owner, OtaContext* (*acquire)(void*),
                             void (*release)(void*), uint16_t (*drain)(void*) = nullptr);
void ota_release_context_if_idle(bool temporary_radio_active);

// Loop helper for roles whose LoRa OTA only runs under the temporary radio
// profile (repeater, room server, sensor). Nothing else acquires the context
// on their behalf: without this, serving and announcing would stop the moment
// the context was released, because only CLI entry points acquire. Holding it
// for the temp-radio window keeps behaviour identical to a permanent context,
// and the node is outside that window nearly all the time, which is where the
// saving comes from. Also used by heap-backed Companions. Shared-queue
// Companions must acquire only on explicit host demand instead.
inline void ota_service_temp_radio_context(bool temporary_radio_active) {
  if (temporary_radio_active) {
    ota_acquire_context(nullptr, 0);   // failure is reported at the CLI entry points
  } else {
    ota_release_context_if_idle(false);
  }
}
#endif

} // namespace ota
} // namespace mesh
