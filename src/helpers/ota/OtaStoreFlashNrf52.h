#pragma once

#if defined(NRF52_PLATFORM) && defined(OTA_FLASH_STORE)

#include "OtaStore.h"
#include "OtaFlashLayout_nrf52.h"
#include "OtaHybridHandoff.h"
#include "OtaRawBootStage.h"

// Persistent flash-backed OtaStore for nRF52840. Stages the received `.mota` below the selected
// filesystem-safe ceiling, bottom-aligned so the bootloader can find it. Internal ExtraFS roles stop
// at 0xD4000; QSPI/no-ExtraFS roles can use the otherwise-free range through 0xED000. Survives reboot -
// the whole point - so the bootloader can apply the staged delta on the next boot.
//
// RAM is bounded to O(one flash page), NEVER O(mota): a 100 KB+ delta must not live in RAM.
//   - On nRF52 the flash *erase* unit is one 4 KB page and the only SoftDevice-safe writer
//     (Adafruit `flash_nrf5x`) erases the whole page on every flush (~85 ms, CPU stalled -> LoRa RX
//     starved). Writing to flash per received packet therefore drops in-flight DATA and the transfer
//     stalls. The fix: coalesce to the *page*, the hardware-natural unit, and write each page once.
//   - `_meta_page` pins flash page 0 (header + manifest + the merkle-leaf progress markers, which are
//     written one-per-block all transfer long). Keeping it in RAM means streaming the payload never
//     re-erases the leaves' page. Flushed once at finalize(). Requires metadata <= one page
//     (set_meta_size enforces it; true for <= ~979 blocks, i.e. any realistic MeshCore image).
//   - `_pay_page` is a single sliding buffer for one payload page (index >= 1). It advances
//     monotonically with the (mostly in-order) block stream and flushes the page it leaves behind.
//     After reopen, newly opened pages load their existing flash bytes to preserve committed blocks
//     which share a page with missing blocks; only fresh captures initialize pages to erased bytes.
//     Rare out-of-order writes to an already-flushed page go straight to flash as a safe read-modify-
//     write (flash_nrf5x erases before programming, so re-touching a page never violates the
//     writes-per-word limit - it just costs one extra erase).
//   - The 5-byte trailer is buffered and written at finalize().
// Net: flash is touched ~once per 4 KB page (~ 1 per 4 blocks at 1 KB), off the per-packet path; page
// 0 and the last page are written at finalize() with the radio idle. For a small delta (whole .mota
// in page 0) there is ZERO flash I/O during the transfer.

namespace mesh {
namespace ota {

class OtaStoreFlashNrf52 : public OtaStore {
  static const uint32_t PG = MOTA_NRF52_FLASH_PAGE;   // 4096

  uint32_t _write_start = 0;        // flash address of container offset 0 (page-aligned)
  uint32_t _stage_ceiling = MOTA_NRF52_STAGE_CEILING_LEGACY;
  uint32_t _flash_len = 0;          // logical prefix backed by internal flash
  uint32_t _ram_len = 0;            // suffix length, including any overflow beyond SRAM
  uint32_t _total = 0;              // staged container size (0 = none)
#if defined(MESH_NRF52_RESIDENT_UPDATE)
  bool _planned_s140 = false;
  bool _s140 = false;
#else
  static constexpr bool _s140 = false;
#endif
  bool     _hybrid = false;          // flash prefix + reset-retained SRAM suffix
  bool     _preserve_payload_pages = false; // reopened pages can contain committed blocks around later holes
  bool     _flushed = false;        // finalize() committed everything to flash
  bool     _io_ok = true;           // cleared on a failed/out-of-bounds flash write or readback mismatch
  bool     _planned_bootloader = false; // manifest-kind decision made before begin()/any erase
  bool     _planned_hybrid = false;
#if MOTA_SETTINGS_ENABLED
  uint8_t _spill_mask = 0;
  uint32_t _planned_image = 0;
#else
  static constexpr uint8_t _spill_mask = 0;
  static constexpr uint32_t _planned_image = 0;
#endif
#if defined(MOTA_PREAPP_PAGES)
  uint8_t _planned_preapp_pages = 0;
  uint8_t _preapp_pages = 0;
  bool preapp_layout_matches() const;
#else
  static constexpr uint8_t _preapp_pages = 0;
#endif
  uint32_t _planned_total = 0;
  uint32_t _planned_start = 0;
  uint32_t _planned_flash_len = 0;
  uint32_t _planned_ram_len = 0;

  uint8_t  _meta_page[PG];          // pinned flash page 0 (header + manifest + leaves + 1st payload)
  alignas(4) uint8_t _pay_page[PG];           // sliding buffer for one payload page (index _pay_idx)
  uint32_t _pay_idx = 0;            // page index currently held in _pay_page (0 = none open; pages >= 1)
  uint8_t  _trailer[5];             // last 5 container bytes (kept in RAM, written at finalize)

  // Bytes from `pos` that stay in one store region (a single flash page, or the trailer tail).
  uint32_t run(uint32_t pos, uint32_t remain) const;
  // RAM home of byte `pos`: read_slot always resolves (flushed pages -> memory-mapped flash); write_slot
  // opens/advances the sliding payload page and returns nullptr if `pos` is in an already-flushed page.
  const uint8_t* read_slot(uint32_t pos) const;
  uint8_t* write_slot(uint32_t pos);
  bool fail_io();
  uint32_t spill_address(uint32_t offset) const;
  bool write_spill(uint32_t offset, const uint8_t* data, uint32_t len);
#if defined(MOTA_PREAPP_PAGES)
  int write_preapp(uint32_t address, const void* data, uint32_t len);
#endif
  bool flush_pay();                 // commit _pay_page to flash (erase + program, one page)
  bool flush_page(uint32_t page_idx, const uint8_t* buf);   // write + verify a full page
  void reset_session();             // RAM bookkeeping only; never touches staged flash
  static bool read_staged_header(void* context, uint32_t address,
                                 uint32_t& total_size);
  static bool invalidate_staged_header(void* context, uint32_t address);

#ifdef MOTA_TRACKER_STAGE
  bool _tracker = false, _planned_tracker = false;
#endif
public:
  bool is_tracker() const {
#ifdef MOTA_TRACKER_STAGE
    return _tracker;
#else
    return false;
#endif
  }
  OtaStoreFlashNrf52();
#if MOTA_SETTINGS_ENABLED
  ~OtaStoreFlashNrf52() override { reset_session(); }
#endif
  bool plan_layout(bool is_full, uint32_t image_size, uint32_t payload_off,
                   uint32_t payload_size, bool is_bootloader) override;
  bool begin(uint32_t total_size) override;
  bool write(uint32_t offset, const uint8_t* data, uint32_t len) override;
  bool read(uint32_t offset, uint8_t* buf, uint32_t len) const override;
  uint32_t capacity() const override;
  uint32_t staged_size() const override { return _total; }
  void clear() override { reset_session(); }
  bool discard() override;
  bool set_meta_size(uint32_t meta_bytes) override { return meta_bytes <= PG; }  // leaves must fit page 0
  bool finalize() override;
  void checkpoint() override;   // persist page 0 (leaves) + the open payload page so a reboot can resume
  bool reopen() override;       // re-attach to a container already staged in flash (scan for it)
  bool reopenFor(const uint8_t* want_mid, uint32_t expected_target) override;

  // Mark a verified application package approved. For a hybrid package this
  // also prepares (but does not yet publish) the reset-retained authorization;
  // publication happens immediately before the software-reset handoff.
  bool approve_for_application(const uint8_t normalized_container_hash[32]);
  bool publish_hybrid_handoff();

#if defined(OTA_INTERNAL_BOOTLOADER_UPDATE)
  // Clear the manifest approval word only after the privileged signed-image gates pass. OTAFIX scans
  // this page-aligned shared container after the ED handoff and repeats the structural, identity,
  // payload-integrity, in-place compaction, and readback checks before self-write. APRV carries the app's completed
  // signature/allowlist and explicit-operator authorization decision across the reboot.
  bool approve_for_bootloader();
#if defined(MESHCORE_RAW_BOOT_STAGE_ENABLED)
  bool prepare_raw_bootloader(uint32_t payload_offset, uint32_t version,
                              const uint8_t expected_hash[32]);
#endif
  const char* last_error() const { return _io_ok ? "" : "internal flash write/verify failed"; }
#endif

  // Contiguous view (flash is memory-mapped). VALID ONLY AFTER finalize() - before that, page 0 and the
  // tail are still in RAM. OtaManager/OtaCli/verify use this only once the transfer is COMPLETE.
  const uint8_t* data() const {
    return (_flushed && _io_ok && !_hybrid && !_s140 && !is_tracker())
        ? (const uint8_t*)(uintptr_t)_write_start : nullptr;
  }
  uint32_t write_start() const { return _write_start; }
  uint32_t flash_len() const { return _flash_len; }
  uint32_t ram_len() const { return _ram_len; }
  bool is_hybrid() const { return _hybrid; }
  uint32_t preapp_bytes() const { return _preapp_pages * PG; }
  uint32_t spill_bytes() const {
    return MOTA_SETTINGS_ENABLED && _ram_len > MOTA_NRF52_HYBRID_RAM_SIZE ? _ram_len - MOTA_NRF52_HYBRID_RAM_SIZE : 0;
  }

private:
  uint8_t _hybrid_handoff[MOTA_HYBRID_AUTH_LEN] = {0};
  bool _hybrid_handoff_ready = false;
};

} // namespace ota
} // namespace mesh

#endif
