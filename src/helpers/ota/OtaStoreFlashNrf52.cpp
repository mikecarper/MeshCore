#include "OtaStoreFlashNrf52.h"
#include "OtaTrackerStage.h"
#include "OtaResident.h"

#if defined(NRF52_PLATFORM) && defined(OTA_FLASH_STORE)

#include "OtaSelf.h"
#include "OtaSettingsSpill.h"
#ifdef OTA_BOOTLOADER_MIGRATION
#include "BootloaderTail.h"
#endif
#include "OtaBlInfo.h"
#include "MotaContainer.h"
#if MOTA_PREAPP_PAGES >= 37
#include "Multihash.h"
#endif
#include "OtaDebug.h"
#include "OtaByteIO.h"           // align_down / rd_u32le (flash-page geometry + header read)
#include "OtaHybridHandoff.h"
#include <string.h>
#include "nrf.h"
#include "flash/flash_nrf5x.h"   // Adafruit core internal-flash driver (SoftDevice-safe; LittleFS path)
#if defined(MESH_NRF52_RESIDENT_UPDATE) || (defined(MESHCORE_RAW_BOOT_STAGE_ENABLED) && defined(OTA_INTERNAL_BOOTLOADER_UPDATE))
#include "OtaBootloaderUpdate.h"
#endif

namespace mesh {
namespace ota {

namespace {

static void clear_hybrid_auth_record() {
#if defined(OTA_HYBRID_RAM_STORE)
  volatile uint32_t* const retained =
      reinterpret_cast<volatile uint32_t*>(MOTA_HYBRID_AUTH_ADDR);
  for (uint32_t i = 0; i < MOTA_HYBRID_AUTH_LEN / 4u; ++i)
    retained[i] = 0u;
  __DMB();
  __DSB();
#endif
}

static bool publish_hybrid_auth_record(
    const uint8_t record[MOTA_HYBRID_AUTH_LEN]) {
#if defined(OTA_HYBRID_RAM_STORE)
  if (!mota_hybrid_auth_valid(record)) return false;
  volatile uint32_t* const retained =
      reinterpret_cast<volatile uint32_t*>(MOTA_HYBRID_AUTH_ADDR);
  // Invalidate first, publish the body, then make the first magic word live.
  // Any reset during this sequence leaves a record OTAFIX rejects.
  retained[0] = 0u;
  __DMB();
  for (uint32_t i = 1u; i < MOTA_HYBRID_AUTH_LEN / 4u; ++i)
    retained[i] = mota_hybrid_rd32(record + i * 4u);
  __DMB();
  retained[0] = mota_hybrid_rd32(record);
  __DMB();
  __DSB();
  for (uint32_t i = 0; i < MOTA_HYBRID_AUTH_LEN / 4u; ++i)
    if (retained[i] != mota_hybrid_rd32(record + i * 4u)) return false;
  return true;
#else
  (void)record;
  return false;
#endif
}

}  // namespace

OtaStoreFlashNrf52::OtaStoreFlashNrf52() {
  // A descriptor is valid for one immediate software-reset handoff only.
  // OTAFIX consumes it before an application starts; clear any stale bytes if
  // a reset reached this constructor without entering the hybrid path.
  clear_hybrid_auth_record();
}

void OtaStoreFlashNrf52::reset_session() {
#ifdef MOTA_TRACKER_STAGE
  tracker_stage::close(this);
  _tracker = _planned_tracker = false;
#endif
#if MOTA_SETTINGS_ENABLED
  ota_settings().release(this);
  _spill_mask = 0;
#if defined(MOTA_PREAPP_PAGES)
  _preapp_pages = _planned_preapp_pages = 0;
#endif
  _planned_image = 0;
#endif
  _write_start = 0;
  _stage_ceiling = MOTA_NRF52_STAGE_CEILING_LEGACY;
  _flash_len = 0;
  _ram_len = 0;
  _total = 0;
#if defined(MESH_NRF52_RESIDENT_UPDATE)
  _s140 = _planned_s140 = false;
#endif
  _hybrid = false;
  _preserve_payload_pages = false;
  _pay_idx = 0;
  _flushed = false;
  _io_ok = true;
  _planned_bootloader = false;
  _planned_hybrid = false;
  _planned_total = 0;
  _planned_start = 0;
  _planned_flash_len = 0;
  _planned_ram_len = 0;
  memset(_hybrid_handoff, 0, sizeof(_hybrid_handoff));
  _hybrid_handoff_ready = false;
}

// A valid EndF gives the exact live-image extent. Legacy app-only builds keep
// the conservative rescue fallback. Shared internal bootloader-update builds
// reject every package kind without EndF because their normal linker may place
// live application bytes anywhere through the 0xED000 stage ceiling.
static bool protected_app_end(uint32_t app_base, uint32_t stage_ceiling, uint32_t& app_end) {
  SelfFwInfo fi;
  const bool valid = ota_self_firmware(fi) && fi.valid;
#ifdef OTA_BOOTLOADER_MIGRATION
  if (valid) {
    fi.image_len = installer::protected_size(reinterpret_cast<const uint8_t *>(app_base), fi.image_len,
                                            reinterpret_cast<const volatile uint32_t *>(installer::SETTINGS));
  }
#endif
#if defined(OTA_INTERNAL_BOOTLOADER_UPDATE) || defined(MESH_NRF52_RESIDENT_UPDATE)
  const bool refuse_without_endf = true;
#else
  const bool refuse_without_endf = false;
#endif
  return mota_nrf52_protected_app_end(
      app_base, stage_ceiling, valid, valid ? fi.image_len : 0u,
      refuse_without_endf, app_end);
}

bool OtaStoreFlashNrf52::plan_layout(bool is_full, uint32_t image_size,
                                      uint32_t payload_off, uint32_t payload_size,
                                      bool is_bootloader) {
  _planned_bootloader = false;
  _planned_hybrid = false;
  _planned_total = 0;
  _planned_start = 0;
  _planned_flash_len = 0;
  _planned_ram_len = 0;
#if defined(MESH_NRF52_RESIDENT_UPDATE)
  _planned_s140 = false;
#endif
#if defined(MOTA_PREAPP_PAGES)
  _planned_preapp_pages = 0;
#endif
  const uint64_t total64 = (uint64_t)payload_off + payload_size + 5u;
  if (total64 > UINT32_MAX) return false;

#ifdef MOTA_TRACKER_STAGE
  _planned_tracker = !is_bootloader && tracker_stage::supported();
  if (_planned_tracker) {
    if (total64 > tracker_stage::maxBytes || payload_off > PG ||
        !mota_nrf52_target_image_fits(mota_nrf52_app_base(), image_size, mota_nrf52_application_ceiling()) ||
        (is_full && payload_size != image_size)) return false;
    _planned_total = (uint32_t)total64;
    return true;
  }
#endif
  if (!is_bootloader) {
#if defined(OTA_HYBRID_RAM_STORE)
    const uint32_t total = (uint32_t)total64;
    const uint32_t app_base = mota_nrf52_app_base();
    const uint32_t stage_ceiling = ota_nrf52_effective_stage_ceiling();
    uint32_t app_end = 0;
    uint32_t start = 0;
    if (!protected_app_end(app_base, stage_ceiling, app_end)) return false;
    uint32_t flash_len = 0, ram_len = 0;
#if defined(MESH_NRF52_RESIDENT_UPDATE)
    if ((is_full || resident_update_required()) &&
        (app_base != MOTA_PREAPP_END || app_end > RESIDENT_APP_END ||
         stage_ceiling != MOTA_NRF52_APP_END || image_size > RESIDENT_APP_LIMIT)) return false;
#if defined(MESH_GP37_STANDARD_PACK)
#if defined(MOTA_SD06_BOARD)
    if ((is_full || ota_s140_loan) && !ota_resident_pins()) return false;
#else
    if (!mota_preapp_loader_present() || !ota_resident_pins()) return false;
#endif
#elif MOTA_PREAPP_PAGES >= 37
    // A field loader can also boot an ordinary application via S140.
    // Do not lend a single page until this exact running image is paired.
    if (ota_resident_pins()) {
      uint8_t digest[32];
      mh32(digest, (const uint8_t*)(uintptr_t)app_base, app_end - app_base);
      if (!resident_app_pinned(digest)) return false;
    }
#endif
    // This copy must survive loss of power. Neither direction may use
    // retained RAM, settings, or the currently running resident.
    if (is_full) {
      const uint32_t target = resident_destination();
      if (image_size != payload_size || !mota_preapp_loader_present() ||
          !resident_geometry(target, image_size, payload_off) ||
          !ota_bootloader_live_bank_preserves_scratch(app_base, app_end - app_base, RESIDENT_STAGE))
        return false;
      _planned_s140 = target == RESIDENT_S140;
      _planned_total = total;
      return true;
    }
#endif
    const OtaRamCaps ram_caps = ota_bootloader_ram_caps();
    // The layout record tells the offline packager to size detools' workspace
    // against this exact split. Use it deterministically for every application
    // delta larger than the mandatory flash page; choosing a smaller pure-
    // flash start merely because the bytes fit could invalidate that geometry.
    if (!is_full && ota_bootloader_supports_hybrid(ram_caps) &&
        stage_ceiling == MOTA_NRF52_STAGE_CEILING_EXPANDED &&
        mota_nrf52_hybrid_stage_plan(
            total, app_base, app_end, stage_ceiling,
            start, flash_len, ram_len, image_size,
            ram_caps.settings_spill ? MOTA_NRF52_MAX_SETTINGS_SPILL + ota_preapp_capacity(ram_caps) : 0u)) {
      // Estimation never locks settings. Recheck allocation under the FS
      // mutex on the first actual write beyond the retained arena.
#if MOTA_SETTINGS_ENABLED
      if (ram_len > MOTA_NRF52_HYBRID_RAM_SIZE) {
#ifdef OTA_BOOTLOADER_MIGRATION
        // An unsealed installer protects more than the delta base. Do not
        // borrow on the basis of that larger, temporary bank size.
        SelfFwInfo fi;
        if (!ota_self_firmware(fi) || !fi.valid || fi.image_len != app_end - app_base) return false;
#endif
        const uint32_t limit = MOTA_NRF52_HYBRID_RAM_SIZE + MOTA_NRF52_WORK_SPILL +
                               ota_preapp_capacity(ram_caps);
#if defined(MOTA_PREAPP_PAGES)
        _planned_preapp_pages = mota_nrf52_preapp_pages(ram_len, ota_preapp_capacity(ram_caps));
#if MOTA_PREAPP_PAGES >= 37
        // Only sacrifice the dormant stack if even a settings-only plan
        // cannot fit. Never change mappings partway through a download.
        if (_planned_preapp_pages && ota_s140_intact() &&
            ram_len <= MOTA_NRF52_HYBRID_RAM_SIZE + MOTA_NRF52_WORK_SPILL +
                       ota_settings().inspect().bytes())
          _planned_preapp_pages = 0;
#endif
#endif
        if (ram_len > limit && ram_len - limit > ota_settings().inspect().bytes()) return false;
      }
      _planned_image = image_size;
#endif
      _planned_hybrid = true;
      _planned_total = total;
      _planned_start = start;
      _planned_flash_len = flash_len;
      _planned_ram_len = ram_len;
      return true;
    }
    // A container no larger than one page cannot have a non-empty SRAM suffix
    // under the frozen split formula. Preserve the established flash path for
    // that edge case; all larger hybrid-profile application packages fail
    // closed if the installed bootloader lacks MOTARAMA.
    if (total <= MOTA_NRF52_FLASH_PAGE)
      return mota_nrf52_stage_plan(
          total, app_base, app_end, stage_ceiling, start);
    return false;
#else
    (void)is_full;
    return true;
#endif
  }
#if defined(OTA_INTERNAL_BOOTLOADER_UPDATE)
#if MOTA_PREAPP_PAGES >= 37
  if (!ota_s140_intact() || ota_s140_loan) return false;
#endif
  if (!is_full || image_size != 40u * 1024u || payload_size != 40u * 1024u ||
      payload_off != 365u || total64 != MOTA_NRF52_BOOT_CONTAINER_SIZE ||
      !ota_bootloader_self_update_caps_valid(ota_bootloader_update_caps()))
    return false;

  // This is the release-blocking no-EndF gate: package kind is known before
  // begin(), and no page may be erased until the exact live app extent proves
  // the shared E2000..ED000 slot is free.
  SelfFwInfo fi;
  uint32_t start;
  const uint32_t app_base = mota_nrf52_app_base();
  if (!ota_self_firmware(fi) || !fi.valid || fi.image_len > UINT32_MAX - app_base ||
      !mota_nrf52_shared_boot_stage_plan(
          (uint32_t)total64, app_base, true, app_base + fi.image_len, start))
    return false;
  _planned_bootloader = true;
  _planned_total = (uint32_t)total64;
  _planned_start = start;
  return true;
#else
  (void)is_full; (void)image_size; (void)payload_off; (void)payload_size;
  return false;
#endif
}

static inline const uint8_t* flash_view(uint32_t address) {
#if defined(MOTA_TEST_PREAPP_VIEW)
  // Some host kernels prohibit mapping the lowest flash pages.
  if (address >= MOTA_PREAPP_BEGIN && address < MOTA_PREAPP_END)
    return MOTA_TEST_PREAPP_VIEW(address);
#endif
  return (const uint8_t*)(uintptr_t)address;
}

#if MOTA_PREAPP_PAGES >= 37
// A reset always rechecks all 37 pages. The low area can contain a partial
// transfer (including coincidental S140 header words) after power loss.
bool ota_s140_loan = false;
static int8_t s140_intact = -1;
#if defined(MESH_GP37_STANDARD_PACK)
bool ota_full_loan = false;
extern "C" bool mota_full_loan(void) {
  return ota_full_loan && ota_s140_loan && !mesh_nrf52_has_s140() && ota_bootloader_ram_caps().removal;
}
#else
static int8_t zephyr_intact = -1;
#endif

bool ota_s140_intact() {
  if (s140_intact < 0) {
    uint8_t digest[32];
    mh32(digest, flash_view(RESIDENT_START), RESIDENT_S140_SIZE);
    s140_intact = !memcmp(digest, S140_SHA256, sizeof(digest));
  }
  return s140_intact != 0;
}

const uint8_t* ota_resident_pins() {
  return ota_bootloader_ram_caps().resident_pins;
}

bool ota_zephyr_intact() {
#if defined(MESH_GP37_STANDARD_PACK)
  return false;
#else
  if (zephyr_intact < 0) {
    uint8_t digest[32];
    mh32(digest, flash_view(RESIDENT_START), RESIDENT_ZEPHYR_SIZE);
    zephyr_intact = !memcmp(digest, ZEPHYR_SHA256, sizeof(digest));
  }
  return zephyr_intact != 0;
#endif
}

extern "C" uint32_t mota_gp37_storage_begin(void) {
#if defined(MESH_GP37_BLE_RECOVERY)
  if (mesh_nrf52_has_s140()) return MOTA_PREAPP_END;
#endif
#if defined(MESH_GP37_LOCAL_PACK)
  if (!ota_s140_loan) return MOTA_PREAPP_END;
#if defined(MESH_GP37_STANDARD_PACK)
  if (mota_full_loan()) return RESIDENT_START;
#endif
  static int8_t verified = -1;
  if (verified < 0) {
    const auto* pins = ota_resident_pins();
    uint8_t digest[32];
    mh32(digest, flash_view(MOTA_PACKED_BEGIN), MOTA_PREAPP_END - MOTA_PACKED_BEGIN);
    verified = pins && !memcmp(digest, pins + 32, sizeof(digest));
  }
  return verified ? RESIDENT_START : MOTA_PREAPP_END;
#else
  if (ota_s140_intact()) return ota_s140_loan ? RESIDENT_START : MOTA_PREAPP_END;
  return ota_zephyr_intact() ? RESIDENT_TAIL_START : RESIDENT_START;
#endif
}
#endif

static bool flash_matches(uint32_t addr, const uint8_t* expected, uint32_t n) {
  const volatile uint8_t* actual = flash_view(addr);
  for (uint32_t i = 0; i < n; i++) if (actual[i] != expected[i]) return false;
  return true;
}

bool OtaStoreFlashNrf52::read_staged_header(
    void*, uint32_t address, uint32_t& total_size) {
  const uint8_t* header = (const uint8_t*)(uintptr_t)address;
  if (memcmp(header, MOTA_MAGIC, sizeof(MOTA_MAGIC)) != 0) return false;
  total_size = rd_u32le(header + sizeof(MOTA_MAGIC));
#if defined(MESH_NRF52_RESIDENT_UPDATE)
  // Discard checks the physical span against the current flash ceiling.
  // A staged S140 includes 24 pages stored below the app in its wire size.
  if (address == RESIDENT_STAGE && total_size == RESIDENT_TAIL + RESIDENT_TAIL_BYTES + 5u) {
    MotaManifest m;
    if (mota_parse_manifest(header + 8, MOTA_MFL, m) && resident_manifest(m, RESIDENT_S140))
      total_size -= RESIDENT_TAIL_BYTES;
  } else if (total_size > MOTA_NRF52_HYBRID_RAM_SIZE) {
    // A cold reset loses the RAM and page map. Recover only the upper
    // flash span for discard, never a stream that reopen could install.
    MotaManifest m;
    uint32_t end, start, flash_len, ram_len;
    const uint32_t base = mota_nrf52_app_base();
    const uint32_t ceiling = ota_nrf52_effective_stage_ceiling();
    if (mota_parse_manifest(header + 8, MOTA_MFL, m) &&
        m.target_id == RESIDENT_BOARD && (m.flags & ~MFLAG_SIGNED) == 0 &&
        mota_nrf52_delta_codec(m.codec_id) && m.image_size <= RESIDENT_APP_LIMIT &&
        8ull + MOTA_MFL + 4ull * m.block_count + m.payload_size + 5u == total_size &&
        protected_app_end(base, ceiling, end) &&
        mota_nrf52_hybrid_stage_plan(total_size, base, end, ceiling,
            start, flash_len, ram_len, m.image_size,
            MOTA_NRF52_MAX_SETTINGS_SPILL + MOTA_NRF52_PREAPP_SPILL) &&
        start == address)
      total_size = flash_len;
  }
#endif
  return true;
}

bool OtaStoreFlashNrf52::invalidate_staged_header(
    void* context, uint32_t address) {
  OtaStoreFlashNrf52* store = static_cast<OtaStoreFlashNrf52*>(context);
  const uint8_t* page = (const uint8_t*)(uintptr_t)address;
  memcpy(store->_meta_page, page, PG);

  // Magic prevents application reopen; approval prevents an explicitly
  // triggered legacy bootloader from accepting a half-cleared container.
  // Rewrite the page once so both durable markers are consumed together.
  memset(store->_meta_page, 0, sizeof(MOTA_MAGIC));
  memset(store->_meta_page + 8u + MOTA_OFF_APPROVAL, 0,
         sizeof(APPROVAL_YES));
  if (flash_nrf5x_write(address, store->_meta_page, PG) < 0) {
    store->_io_ok = false;
    return false;
  }
  flash_nrf5x_flush();
  if (!flash_matches(address, store->_meta_page, PG)) {
    store->_io_ok = false;
    return false;
  }
  return true;
}

bool OtaStoreFlashNrf52::discard() {
  clear_hybrid_auth_record();
#ifdef MOTA_TRACKER_STAGE
  if (_tracker) {
    const bool removed = tracker_stage::discard(this);
    reset_session();
    return removed;
  }
#endif
  const uint32_t app_base = mota_nrf52_app_base();
  const uint32_t stage_ceiling = ota_nrf52_effective_stage_ceiling();
  uint32_t app_end = 0;
  if (!protected_app_end(app_base, stage_ceiling, app_end)) {
    reset_session();
    return fail_io();
  }

  uint32_t invalidated = 0;
  const bool ok = mota_nrf52_discard_staged_headers(
      app_base, app_end, stage_ceiling, this, read_staged_header,
      invalidate_staged_header, &invalidated);
  OTA_DBG("OTA flash: discard invalidated=%u ok=%d\n",
          (unsigned)invalidated, (int)ok);
  reset_session();
  _io_ok = ok;
  return ok;
}

bool OtaStoreFlashNrf52::fail_io() {
  _io_ok = false;
  ota_settings().release(this);
  return false;
}

bool OtaStoreFlashNrf52::flush_page(uint32_t page_idx, const uint8_t* buf) {
  if (!_io_ok || _flash_len < PG || page_idx >= _flash_len / PG ||
      _write_start > _stage_ceiling - PG ||
      page_idx > (_stage_ceiling - PG - _write_start) / PG) {
    return fail_io();
  }
  uint32_t addr = _write_start + page_idx * PG;
  OTA_DBG("OTA flash: write page %u @ %08x\n", (unsigned)page_idx, (unsigned)addr);
  if (flash_nrf5x_write(addr, buf, PG) < 0) { return fail_io(); }
  flash_nrf5x_flush();
  if (!flash_matches(addr, buf, PG)) { return fail_io(); }
  return true;
}

uint32_t OtaStoreFlashNrf52::capacity() const {
#ifdef MOTA_TRACKER_STAGE
  if (tracker_stage::supported()) return tracker_stage::maxBytes;
#endif
  const uint32_t app_base = mota_nrf52_app_base();
  const uint32_t stage_ceiling = ota_nrf52_effective_stage_ceiling();
  uint32_t app_end;
  if (!protected_app_end(app_base, stage_ceiling, app_end)) return 0;
  const uint32_t flash_capacity =
      mota_nrf52_stage_capacity(app_base, app_end, stage_ceiling);
#if defined(OTA_HYBRID_RAM_STORE)
  const OtaRamCaps ram_caps = ota_bootloader_ram_caps();
  if (stage_ceiling == MOTA_NRF52_STAGE_CEILING_EXPANDED &&
      flash_capacity >= PG && ota_bootloader_supports_hybrid(ram_caps) &&
      flash_capacity <= UINT32_MAX - MOTA_NRF52_HYBRID_RAM_SIZE) {
    return flash_capacity + MOTA_NRF52_HYBRID_RAM_SIZE + ota_preapp_capacity(ram_caps);
  }
#endif
  return flash_capacity;
}

bool OtaStoreFlashNrf52::flush_pay() {
  return _pay_idx == 0 || flush_page(_pay_idx, _pay_page);   // _pay_idx 0 == no payload page open
}

uint32_t OtaStoreFlashNrf52::run(uint32_t pos, uint32_t remain) const {
  uint32_t trailer = _total - 5;                        // container is always >= 13 bytes (begin checks)
  if (pos >= trailer) return remain;                    // tail: caller bounds remain to <= 5 already
  uint32_t end = pos + remain;
#if defined(MESH_NRF52_RESIDENT_UPDATE)
  if (_s140) {
    if (pos >= RESIDENT_TAIL) {
      uint32_t n = PG - (pos - RESIDENT_TAIL) % PG;
      if (n > trailer - pos) n = trailer - pos;
      return n < remain ? n : remain;
    }
    if (end > RESIDENT_TAIL) end = RESIDENT_TAIL;
  }
#endif
  if (!_hybrid || pos < _flash_len) {
    uint32_t page_end = (pos / PG + 1) * PG;
    if (end > page_end) end = page_end;                 // a run stays within one flash page,
    if (_hybrid && end > _flash_len) end = _flash_len;  // and one backing region,
  }
  const uint32_t boundary = _flash_len + MOTA_NRF52_HYBRID_RAM_SIZE;
  if (MOTA_SETTINGS_ENABLED && pos < boundary && end > boundary) end = boundary;
  if (MOTA_SETTINGS_ENABLED && _hybrid && pos >= boundary) {
    const uint32_t page_end = (pos / PG + 1) * PG;
    if (end > page_end) end = page_end;
  }
  if (end > trailer)  end = trailer;                    // and never crosses into the trailer tail
  return end - pos;
}

const uint8_t* OtaStoreFlashNrf52::read_slot(uint32_t pos) const {
  if (pos >= _total - 5)     return _trailer + (pos - (_total - 5));   // trailer tail (RAM until finalize)
#if defined(MESH_NRF52_RESIDENT_UPDATE)
  if (_s140 && pos >= RESIDENT_TAIL)
    return flash_view(RESIDENT_TAIL_START + pos - RESIDENT_TAIL);
#endif
  if (MOTA_SETTINGS_ENABLED && _hybrid && pos >= _flash_len + MOTA_NRF52_HYBRID_RAM_SIZE)
    return flash_view(spill_address(pos - _flash_len - MOTA_NRF52_HYBRID_RAM_SIZE));
  if (_hybrid && pos >= _flash_len)
    return (const uint8_t*)(uintptr_t)(MOTA_NRF52_HYBRID_RAM_START +
                                       pos - _flash_len);
  uint32_t page = pos / PG;
  if (page == 0)             return _meta_page + pos;                  // pinned page 0 (incl. leaves)
  if (page == _pay_idx)      return _pay_page + (pos - page * PG);     // current sliding payload page
  return (const uint8_t*)(uintptr_t)(_write_start + pos);              // already flushed -> memory-mapped
}

uint8_t* OtaStoreFlashNrf52::write_slot(uint32_t pos) {
  if (pos >= _total - 5)     return _trailer + (pos - (_total - 5));
  if (_hybrid && pos >= _flash_len)
    return (uint8_t*)(uintptr_t)(MOTA_NRF52_HYBRID_RAM_START +
                                 pos - _flash_len);
  uint32_t page = pos / PG;
  if (page == 0)             return _meta_page + pos;
  if (page > _pay_idx) {
    if (!flush_pay()) return nullptr;
    _pay_idx = page;
    // A resumed page can contain verified blocks on either side of this hole.
    // Those blocks retain their leaf markers, so erasing their cached bytes here
    // would silently corrupt them when this page is checkpointed or finalized.
    if (_preserve_payload_pages)
      memcpy(_pay_page, (const uint8_t*)(uintptr_t)(_write_start + page * PG), PG);
    else
      memset(_pay_page, 0xFF, PG);                         // fresh capture, no committed bytes yet
  }
  if (page == _pay_idx)      return _pay_page + (pos - page * PG);
  return nullptr;                                                      // page < _pay_idx: already flushed
}

bool OtaStoreFlashNrf52::begin(uint32_t total_size) {
#ifdef MOTA_TRACKER_STAGE
  if (_planned_tracker) {
    const bool ok = total_size == _planned_total && total_size >= MOTA_NRF52_CONTAINER_MIN_SIZE;
    clear_hybrid_auth_record();
    reset_session();
    if (!ok || !tracker_stage::begin(this)) return fail_io();
    _tracker = _hybrid = true;
    _total = _flash_len = total_size;
    _write_start = mota_nrf52_application_ceiling();
    memset(_meta_page, 0xff, PG);
    memset(_trailer, 0xff, sizeof(_trailer));
    return true;
  }
#endif
#if defined(MESH_NRF52_RESIDENT_UPDATE)
  const bool s140 = _planned_s140;
#endif
  const bool planned_bootloader = _planned_bootloader;
  const bool planned_hybrid = _planned_hybrid;
#if defined(OTA_HYBRID_RAM_STORE)
  const uint32_t planned_image = _planned_image;
#endif
#if defined(MOTA_PREAPP_PAGES)
  const uint8_t planned_preapp_pages = _planned_preapp_pages;
#endif
  const uint32_t planned_total = _planned_total;
  const uint32_t planned_start = _planned_start;
  const uint32_t planned_flash_len = _planned_flash_len;
  const uint32_t planned_ram_len = _planned_ram_len;
  clear_hybrid_auth_record();
  reset_session();

  // never collide with the running application image (its extent comes from its EndF trailer)
  const uint32_t app_base = mota_nrf52_app_base();
  const uint32_t stage_ceiling = ota_nrf52_effective_stage_ceiling();
  uint32_t app_end;
  if (planned_bootloader) {
#if defined(OTA_INTERNAL_BOOTLOADER_UPDATE)
#if defined(MESHCORE_RAW_BOOT_STAGE_ENABLED)
    if (ota_raw_boot_rollback_busy(app_base)) return false;
#endif
    SelfFwInfo fi;
    uint32_t checked_start;
    if (stage_ceiling != MOTA_NRF52_APP_END || total_size != planned_total ||
        !ota_self_firmware(fi) || !fi.valid || fi.image_len > UINT32_MAX - app_base ||
        !mota_nrf52_shared_boot_stage_plan(
            total_size, app_base, true, app_base + fi.image_len, checked_start) ||
        checked_start != planned_start)
      return false;
#if defined(MESHCORE_RAW_BOOT_STAGE_ENABLED)
    if (!ota_bootloader_live_bank_preserves_scratch(app_base, fi.image_len, checked_start))
      return false;
#endif
    app_end = app_base + fi.image_len;
#else
    return false;
#endif
  } else if (!protected_app_end(app_base, stage_ceiling, app_end)) {
    return false;
  }

  // Bottom-align below the selected ceiling and reject unless it sits above the running image. The
  // approval path later verifies the patch's detools workspace ends at/below this exact start.
  uint32_t start = 0;
  uint32_t flash_len = 0;
  uint32_t ram_len = 0;
  if (planned_hybrid) {
#if defined(OTA_HYBRID_RAM_STORE)
    const OtaRamCaps caps = ota_bootloader_ram_caps();
    if (planned_bootloader || total_size != planned_total ||
        stage_ceiling != MOTA_NRF52_STAGE_CEILING_EXPANDED ||
        !ota_bootloader_supports_hybrid(caps) ||
        !mota_nrf52_hybrid_stage_plan(
            total_size, app_base, app_end, stage_ceiling,
            start, flash_len, ram_len, planned_image,
            caps.settings_spill && planned_ram_len > MOTA_NRF52_HYBRID_RAM_SIZE
                ? MOTA_NRF52_MAX_SETTINGS_SPILL + ota_preapp_capacity(caps) : 0u) ||
        start != planned_start || flash_len != planned_flash_len ||
        ram_len != planned_ram_len) {
      return false;
    }
#if defined(MOTA_PREAPP_PAGES)
    uint32_t available = ota_preapp_capacity(caps);
#if MOTA_PREAPP_PAGES >= 37
    if (!planned_preapp_pages && ota_s140_intact()) {
      if (ram_len > MOTA_NRF52_HYBRID_RAM_SIZE + MOTA_NRF52_WORK_SPILL +
                    ota_settings().inspect().bytes()) return false;
      available = 0;
    }
#endif
    if (planned_preapp_pages != mota_nrf52_preapp_pages(ram_len, available))
      return false;
    _preapp_pages = planned_preapp_pages;
#endif
#else
    return false;
#endif
  } else {
    uint32_t span = total_size;
#if defined(MESH_NRF52_RESIDENT_UPDATE)
    if (s140) {
      if (total_size != planned_total || total_size != RESIDENT_TAIL + RESIDENT_TAIL_BYTES + 5 ||
          app_base != MOTA_PREAPP_END || app_end > RESIDENT_APP_END ||
          stage_ceiling != MOTA_NRF52_APP_END || !mota_preapp_loader_present() ||
          resident_destination() != RESIDENT_S140) return false;
      span -= RESIDENT_TAIL_BYTES;
      _s140 = true;
    } else if (!planned_bootloader && planned_total &&
               (planned_total != total_size || !mota_preapp_loader_present() ||
                resident_destination() != RESIDENT_ZEPHYR)) {
      return false;
    }
#endif
    if (!mota_nrf52_stage_plan(
            span, app_base, app_end, stage_ceiling, start)) {
      return false;
    }
    if (planned_bootloader && start != planned_start) return false;
    flash_len = stage_ceiling - start;
  }

  _write_start = start;
  _stage_ceiling = stage_ceiling;
  _flash_len = flash_len;
  _ram_len = ram_len;
  _total = total_size;
  _hybrid = planned_hybrid;
  memset(_meta_page, 0xFF, PG);     // assemble page 0 in RAM; 0xFF = erased sentinel (unfilled leaf slots)
  memset(_trailer, 0xFF, sizeof(_trailer));
#if defined(OTA_HYBRID_RAM_STORE)
  if (_hybrid)
    memset((void*)(uintptr_t)MOTA_NRF52_HYBRID_RAM_START, 0xFF, _ram_len - spill_bytes());
#endif
  _pay_idx = 0;
  _flushed = false;
  _io_ok = true;
  _planned_bootloader = planned_bootloader;
  _planned_hybrid = planned_hybrid;
  _planned_total = planned_total;
  _planned_start = planned_start;
  _planned_flash_len = planned_flash_len;
  _planned_ram_len = planned_ram_len;
  OTA_DBG("OTA flash: begin total=%u start=%08x flash=%u ram=%u app_end=%08x ceiling=%08x\n",
          (unsigned)total_size, (unsigned)start, (unsigned)flash_len,
          (unsigned)ram_len, (unsigned)app_end, (unsigned)stage_ceiling);
  return true;                      // no pre-erase: each page is erased by its own (single) flush
}

uint32_t OtaStoreFlashNrf52::spill_address(uint32_t offset) const {
  if (offset < MOTA_NRF52_WORK_SPILL) return _write_start - MOTA_NRF52_WORK_SPILL + offset;
  offset -= MOTA_NRF52_WORK_SPILL;
  if (offset < preapp_bytes()) {
#if defined(MESH_GP37_RETAIN_LOW_RAM) && defined(MESH_GP37_LOCAL_PACK)
    if (offset < MOTA_LOW_RAM_BYTES) return MOTA_LOW_RAM_START + offset;
    offset -= MOTA_LOW_RAM_BYTES;
#elif defined(MESH_GP37_RETAIN_LOW_RAM)
    // The Zephyr build keeps the original flash order until all 24/37 pages are
    // used. This keeps intact S140 updates on their ordinary mapping.
    const uint32_t start = ota_zephyr_intact() ? RESIDENT_TAIL_START : MOTA_PREAPP_BEGIN;
    const uint32_t flash = MOTA_PREAPP_END - start;
    return offset < flash ? start + offset : MOTA_LOW_RAM_START + (offset - flash);
#endif
#if MOTA_PREAPP_PAGES >= 37
    if (ota_zephyr_intact()) return RESIDENT_TAIL_START + offset;
#endif
    return MOTA_PREAPP_BEGIN + offset;
  }
  SettingsPages pages;
  pages.mask = _spill_mask;
  return pages.address(offset - preapp_bytes());
}

#if defined(MOTA_PREAPP_PAGES)
int OtaStoreFlashNrf52::write_preapp(uint32_t address, const void* data, uint32_t len) {
#if defined(MOTA_SD06_BOARD)
  // Loan and restore pages cannot overlap staged payload pages. Commit
  // the sliding page before lending it to NVMC. A later out-of-order
  // payload write must reload the old bytes instead of filling with FF.
  if (_pay_idx) {
    if (!flush_pay()) return -1;
    _pay_idx = 0;
    _preserve_payload_pages = true;
  }
  return mesh_flash_nrf5x_write_preapp(address, data, len, reinterpret_cast<uint32_t*>(_pay_page));
#else
  return mesh_flash_nrf5x_write_preapp(address, data, len);
#endif
}
#endif

bool OtaStoreFlashNrf52::write_spill(uint32_t offset, const uint8_t* data, uint32_t len) {
#if MOTA_SETTINGS_ENABLED
  if (offset >= spill_bytes() || len > spill_bytes() - offset) return false;
  // finalize() can commit a trailer straddling two non-adjacent pages.
  while (len) {
    const uint32_t fs_start = MOTA_NRF52_WORK_SPILL + preapp_bytes();
    if (offset >= fs_start) {
      if (!_spill_mask) {
        const uint32_t need = spill_bytes() - fs_start;
        const auto pages = ota_settings().inspect(this, need);
        if (pages.bytes() < need) return false;
        _spill_mask = pages.mask;
      }
      if (ota_settings().owner != this) return false;
    }
    uint32_t n = PG - offset % PG;
    if (n > len) n = len;
    const uint32_t address = spill_address(offset);
#if defined(MOTA_PREAPP_PAGES)
    if (offset >= MOTA_NRF52_WORK_SPILL && offset < fs_start) {
      if (!ota_preapp_capacity(ota_bootloader_ram_caps())) return false;
#if defined(MESH_GP37_RETAIN_LOW_RAM)
      if (address >= MOTA_LOW_RAM_START && address - MOTA_LOW_RAM_START < MOTA_LOW_RAM_BYTES) {
        if (n > MOTA_LOW_RAM_BYTES - (address - MOTA_LOW_RAM_START)) return false;
        memcpy((void*)(uintptr_t)address, data, n);
      } else
#endif
      {
        if (!mota_preapp_span(address, n)) return false;
        const int written = write_preapp(address, data, n);
#if MOTA_PREAPP_PAGES >= 37
        // Invalidate the cached identity even if the first physical write
        // fails. The next probe distinguishes a torn page from intact S140.
        if (s140_intact == 1) s140_intact = -1;
#endif
        if (written != (int)n) return false;
      }
    } else
#endif
    if (!address || flash_nrf5x_write(address, data, n) != (int)n ||
        !mesh_flash_nrf5x_flush_checked()) return false;
    if (!flash_matches(address, data, n)) return false;
    offset += n;
    data += n;
    len -= n;
  }
  return true;
#else
  return false;
#endif
}

bool OtaStoreFlashNrf52::write(uint32_t offset, const uint8_t* d, uint32_t len) {
  if ((uint64_t)offset + len > _total || !_io_ok) return false;
#ifdef MOTA_TRACKER_STAGE
  if (_tracker) {
    _hybrid_handoff_ready = _flushed = false;
    // Avoid a LittleFS copy of the entire payload for each committed leaf.
    while (len) {
      const uint32_t n = run(offset, len);
      if (offset >= _total - 5) memcpy(_trailer + (offset - (_total - 5)), d, n);
      else if (offset < PG) memcpy(_meta_page + offset, d, n);
      else if (!tracker_stage::write(this, offset, d, n)) return fail_io();
      d += n; offset += n; len -= n;
    }
    return true;
  }
#endif
  for (uint32_t pos = offset, end = offset + len; pos < end; ) {
    uint32_t n = run(pos, end - pos);
#if defined(MESH_NRF52_RESIDENT_UPDATE)
    if (_s140 && pos >= RESIDENT_TAIL && pos < _total - sizeof(_trailer)) {
      const uint32_t addr = RESIDENT_TAIL_START + pos - RESIDENT_TAIL;
      if (write_preapp(addr, d, n) != (int)n) return fail_io();
      pos += n; d += n;
      continue;
    }
#endif
    const uint32_t boundary = _flash_len + MOTA_NRF52_HYBRID_RAM_SIZE;
    if (MOTA_SETTINGS_ENABLED && pos >= boundary && pos < _total - sizeof(_trailer)) {
      if (!write_spill(pos - boundary, d, n)) {
        return fail_io();
      }
      pos += n; d += n;
      continue;
    }
    uint8_t* dst = write_slot(pos);
    if (!_io_ok) return false;
    if (dst) {
      memcpy(dst, d, n);
    } else {
      // out-of-order write to an already-flushed page: read-modify-write straight to flash. Safe -- the
      // driver erases the page before programming, so re-touching it never breaks writes-per-word.
      OTA_DBG("OTA flash: RMW page %u (out-of-order) @ off %u\n", (unsigned)(pos / PG), (unsigned)pos);
      uint32_t addr = _write_start + pos;
      if (flash_nrf5x_write(addr, d, n) < 0) { return fail_io(); }
      flash_nrf5x_flush();
      if (!flash_matches(addr, d, n)) { return fail_io(); }
    }
    pos += n; d += n;
  }
  return true;
}

bool OtaStoreFlashNrf52::read(uint32_t offset, uint8_t* buf, uint32_t len) const {
  if ((uint64_t)offset + len > _total || !_io_ok) return false;
  for (uint32_t pos = offset, end = offset + len; pos < end; ) {
    uint32_t n = run(pos, end - pos);
#ifdef MOTA_TRACKER_STAGE
    if (_tracker) {
      if (!_flushed && pos >= _total - 5) memcpy(buf, _trailer + (pos - (_total - 5)), n);
      else if (!_flushed && pos < PG) memcpy(buf, _meta_page + pos, n);
      else if (!tracker_stage::read(this, pos, buf, n)) return false;
      pos += n; buf += n;
      continue;
    }
#endif
    if (MOTA_SETTINGS_ENABLED && _hybrid && pos >= _flash_len + MOTA_NRF52_HYBRID_RAM_SIZE + MOTA_NRF52_WORK_SPILL + preapp_bytes() &&
        pos < _total - sizeof(_trailer) && ota_settings().owner != this) return false;
    memcpy(buf, read_slot(pos), n);
    pos += n; buf += n;
  }
  return true;
}

bool OtaStoreFlashNrf52::finalize() {
  if (_flushed) return _io_ok;
  if (_total == 0 || !_io_ok) return false;
#ifdef MOTA_TRACKER_STAGE
  if (_tracker) {
    if (!tracker_stage::write(this, _total - 5, _trailer, 5)) return fail_io();
    checkpoint();
    _flushed = _io_ok;
    return _flushed;
  }
#endif
  OTA_DBG("OTA flash: finalize total=%u\n", (unsigned)_total);
  if (!flush_pay()) return false;                 // the last (highest) payload page, if one is open
  if (!flush_page(0, _meta_page)) return false;   // header + manifest + leaves + first payload bytes
  const uint32_t trailer_off = _total - sizeof(_trailer);
  uint32_t flash_bytes = sizeof(_trailer);
  if (_hybrid) {
    flash_bytes = trailer_off < _flash_len ? _flash_len - trailer_off : 0u;
    if (flash_bytes > sizeof(_trailer)) flash_bytes = sizeof(_trailer);
  }
  if (flash_bytes != 0u) {
    uint32_t trailer_addr = _write_start + trailer_off;
#if defined(MESH_NRF52_RESIDENT_UPDATE)
    if (_s140) trailer_addr -= RESIDENT_TAIL_BYTES;
#endif
    if (flash_nrf5x_write(trailer_addr, _trailer, flash_bytes) < 0) {
      return fail_io();
    }
    flash_nrf5x_flush();
    if (!flash_matches(trailer_addr, _trailer, flash_bytes)) {
      return fail_io();
    }
  }
  const uint32_t spill_tail = spill_bytes() > sizeof(_trailer) ? sizeof(_trailer) : spill_bytes();
  const uint32_t ram_end = sizeof(_trailer) - spill_tail;
  if (spill_tail && !write_spill(spill_bytes() - spill_tail, _trailer + ram_end, spill_tail)) {
    return fail_io();
  }
  if (_hybrid && flash_bytes < ram_end) {
    const uint32_t logical = trailer_off + flash_bytes;
    uint8_t* const dst = (uint8_t*)(uintptr_t)(
        MOTA_NRF52_HYBRID_RAM_START + logical - _flash_len);
    memcpy(dst, _trailer + flash_bytes, ram_end - flash_bytes);
    __DMB();
    __DSB();
    if (memcmp(dst, _trailer + flash_bytes,
               ram_end - flash_bytes) != 0) {
      return fail_io();
    }
  }
  _flushed = true;
  return true;
}

#if defined(MOTA_PREAPP_PAGES)
bool OtaStoreFlashNrf52::preapp_layout_matches() const {
  // Legacy loaders accept an FS-only mask. A split loader requires all
  // needed dedicated pages first, even if settings alone would suffice.
  const OtaRamCaps caps = ota_bootloader_ram_caps();
  if (spill_bytes() <= MOTA_NRF52_WORK_SPILL) return !_preapp_pages;
#if MOTA_PREAPP_PAGES >= 37
  if (!_preapp_pages) return caps.settings_spill && ota_s140_intact();
#endif
  return caps.settings_spill && (ota_preapp_capacity(caps) != 0) == (_preapp_pages != 0) &&
         _preapp_pages == mota_nrf52_preapp_pages(_ram_len, ota_preapp_capacity(caps));
}
#endif

bool OtaStoreFlashNrf52::approve_for_application(
    const uint8_t normalized_container_hash[32]) {
  clear_hybrid_auth_record();
  _hybrid_handoff_ready = false;
#if defined(MOTA_PREAPP_PAGES)
  if (_hybrid && !preapp_layout_matches()) return false;
#endif
  if (!finalize() || _total < 8u + MOTA_MFL + 5u) return false;
  const uint32_t offset = 8u + MOTA_OFF_APPROVAL;
  if (offset + sizeof(APPROVAL_YES) > _flash_len) return false;
#ifdef MOTA_TRACKER_STAGE
  if (_tracker) {
    uint32_t head;
    if (!tracker_stage::write(this, offset, APPROVAL_YES, 4) ||
        !tracker_stage::head(this, _total, head) ||
        !mota_hybrid_auth_encode(_hybrid_handoff, _total, head, _total, 0,
                                 normalized_container_hash, MOTA_TRACKER_STAGE)) return fail_io();
    _hybrid_handoff_ready = true;
    return true;
  }
#endif
  const uint32_t address = _write_start + offset;
  if (flash_nrf5x_write(address, APPROVAL_YES, sizeof(APPROVAL_YES)) < 0) {
    return fail_io();
  }
  flash_nrf5x_flush();
  if (!flash_matches(address, APPROVAL_YES, sizeof(APPROVAL_YES))) {
    return fail_io();
  }
  memcpy(_meta_page + offset, APPROVAL_YES, sizeof(APPROVAL_YES));
  if (!_hybrid) return true;
#if defined(OTA_HYBRID_RAM_STORE)
  if (!normalized_container_hash ||
      !mota_hybrid_auth_encode(
          _hybrid_handoff, _total, _write_start, _flash_len, _ram_len,
          normalized_container_hash, _spill_mask | (uint16_t(_preapp_pages) << 8))) {
    return fail_io();
  }
  _hybrid_handoff_ready = true;
  return true;
#else
  return false;
#endif
}

bool OtaStoreFlashNrf52::publish_hybrid_handoff() {
#if defined(OTA_HYBRID_RAM_STORE)
  if (!_hybrid || !_hybrid_handoff_ready || !_flushed || !_io_ok ||
#if defined(MOTA_PREAPP_PAGES)
      !preapp_layout_matches() || _hybrid_handoff[15] != _preapp_pages ||
#endif
      (spill_bytes() > MOTA_NRF52_WORK_SPILL + preapp_bytes() && ota_settings().owner != this) ||
      !mota_hybrid_auth_valid(_hybrid_handoff)) {
    return false;
  }
#ifdef MOTA_TRACKER_STAGE
  if (_tracker) {
    uint32_t head;
    if (!tracker_stage::head(this, _total, head) || head != mota_hybrid_rd32(_hybrid_handoff + 20)) return false;
    tracker_stage::close(this);
  }
#endif
  return publish_hybrid_auth_record(_hybrid_handoff);
#else
  return false;
#endif
}

#if defined(OTA_INTERNAL_BOOTLOADER_UPDATE)
bool OtaStoreFlashNrf52::approve_for_bootloader() {
  if (_hybrid || !finalize() || _total < 8u + MOTA_MFL + 5u) return false;
  const uint32_t offset = 8u + MOTA_OFF_APPROVAL;
  if (offset + sizeof(APPROVAL_YES) > _total) return false;
  const uint32_t address = _write_start + offset;
  if (flash_nrf5x_write(address, APPROVAL_YES, sizeof(APPROVAL_YES)) < 0) {
    return fail_io();
  }
  flash_nrf5x_flush();
  if (!flash_matches(address, APPROVAL_YES, sizeof(APPROVAL_YES))) {
    return fail_io();
  }
  memcpy(_meta_page + offset, APPROVAL_YES, sizeof(APPROVAL_YES));
  return true;
}
#endif

#if defined(MESHCORE_RAW_BOOT_STAGE_ENABLED) && defined(OTA_INTERNAL_BOOTLOADER_UPDATE)
bool OtaStoreFlashNrf52::prepare_raw_bootloader(uint32_t payload_offset, uint32_t version,
                                              const uint8_t expected_hash[32]) {
  constexpr auto layout = OtaRawBootLayout::SharedInternal;
  const uint8_t* container = data();
  if (!_planned_bootloader || !container ||
      _write_start != ota_raw_boot_start(layout) || _stage_ceiling != MOTA_NRF52_APP_END ||
      _flash_len != _stage_ceiling - _write_start) return false;

  const bool ok = ota_stage_raw_bootloader(
      layout, _total, payload_offset, version, 0u, expected_hash, _pay_page,
      [container](uint32_t off, uint8_t* page, uint32_t size) {
        memcpy(page, container + off, size);
        return true;
      },
      [](uint32_t idx, const uint8_t* page) {
        return ota_write_raw_boot_page(OtaRawBootLayout::SharedInternal, idx, page);
      },
      [](const uint8_t* hash) {
        return ota_verify_raw_boot_image(OtaRawBootLayout::SharedInternal, hash);
      });
  // The container cannot be used again once compaction starts, even on error.
  reset_session();
  _io_ok = ok;
  return ok;
}
#endif

// Persist mid-transfer progress so a reboot can resume. Order matters for consistency: flush the open
// payload page FIRST, then page 0 (the leaf-progress markers) -- so every block whose leaf is now in flash
// also has its payload in flash. Infrequent (every OTA_CHECKPOINT_BLOCKS blocks), so the 2 extra page
// erases don't matter; at LoRa block rates it's roughly once per many minutes.
void OtaStoreFlashNrf52::checkpoint() {
  if (_total == 0 || _flushed || !_io_ok) return;
#ifdef MOTA_TRACKER_STAGE
  if (_tracker) {
    const uint32_t n = _total - 5 < PG ? _total - 5 : PG;
    if (!tracker_stage::write(this, 0, _meta_page, n) || !tracker_stage::sync(this)) fail_io();
    return;
  }
#endif
  if (!flush_pay()) return;                 // keep _pay_idx open; it may still receive writes
  flush_page(0, _meta_page);                // header + manifest + leaves accumulated so far
}

// Re-attach to a container already staged in flash (after a reboot), without erasing. The container is
// bottom-aligned (begin: start = (ceiling - total) & ~(PG-1)) and flash is memory-mapped, so scan page
// starts from just below that ceiling down to the app end for MOTA_MAGIC with a self-consistent total.
// Address ordering does not establish age: an old small container can mask a newer larger checkpoint.
bool OtaStoreFlashNrf52::reopen() {
  return reopenFor(nullptr, 0);
}

bool OtaStoreFlashNrf52::reopenFor(const uint8_t* want_mid, uint32_t expected_target) {
  // A retained-SRAM suffix cannot survive a power cycle or app restart as a
  // resumable store. Reset all in-memory split state and adopt only a complete
  // flash span whose advertised total fits before the selected ceiling.
  reset_session();
  const uint32_t app_base = mota_nrf52_app_base();
  const uint32_t stage_ceiling = ota_nrf52_effective_stage_ceiling();
  uint32_t app_end;
  if (!protected_app_end(app_base, stage_ceiling, app_end)) return false;
#ifdef MOTA_TRACKER_STAGE
  if (tracker_stage::reopen(this)) {
    MotaManifest m;
    if (tracker_stage::read(this, 0, _meta_page, 8 + MOTA_MFL) &&
        !memcmp(_meta_page, MOTA_MAGIC, 4) && mota_parse_manifest(_meta_page + 8, MOTA_MFL, m) &&
        !m.is_bootloader() && (!want_mid || !memcmp(m.merkle_root, want_mid, 4)) &&
        (!expected_target || m.target_id == expected_target)) {
      const uint32_t total = rd_u32le(_meta_page + 4);
      const uint64_t prefix = 8u + MOTA_MFL + 4ull * m.block_count;
      if (total >= MOTA_NRF52_CONTAINER_MIN_SIZE && total <= tracker_stage::maxBytes &&
          prefix <= PG && prefix + m.payload_size + 5u == total &&
          tracker_stage::read(this, 0, _meta_page, total - 5 < PG ? total - 5 : PG)) {
        memcpy(_trailer, MOTA_TRAILER, 5);
        _total = _flash_len = total;
        _tracker = _hybrid = true;
        _write_start = mota_nrf52_application_ceiling();
        return true;
      }
    }
    tracker_stage::close(this);
  }
#endif
  uint32_t selected_start = 0;
  uint32_t selected_total = 0;
  uint32_t selected_target = 0;
  bool selected_bootloader = false;
  for (uint32_t start = align_down(stage_ceiling - PG, PG); start >= app_end; start -= PG) {
    const uint8_t* p = (const uint8_t*)(uintptr_t)start;
    if (memcmp(p, MOTA_MAGIC, 4) != 0) continue;
    uint32_t total = rd_u32le(p + 4);
    if (!mota_nrf52_container_span_valid(
            start, stage_ceiling, total, 8u + MOTA_MFL + 5u))
      continue;
    uint32_t want;   // must be valid + placed exactly where begin() would have staged it (same bounds fn)
    MotaManifest manifest;
    if (!mota_parse_manifest(p + 8u, MOTA_MFL, manifest)) continue;
#if defined(MESH_NRF52_RESIDENT_UPDATE)
    // A new resident pull must repeat direction and signer checks before
    // the first write. Only the loader resumes an approved activation.
    if (manifest.target_id == RESIDENT_S140 || manifest.target_id == RESIDENT_ZEPHYR) continue;
#endif
    const uint64_t payload_off = 8u + (uint64_t)MOTA_MFL + (uint64_t)manifest.block_count * 4u;
    if (payload_off > PG || payload_off + manifest.payload_size + 5u != total) continue;
    const bool bootloader = manifest.is_bootloader();
    if (bootloader) {
#if defined(OTA_INTERNAL_BOOTLOADER_UPDATE)
#if defined(MESHCORE_RAW_BOOT_STAGE_ENABLED)
      if (ota_raw_boot_rollback_busy(app_base)) continue;
#endif
      SelfFwInfo fi;
      if (!ota_bootloader_self_update_caps_valid(ota_bootloader_update_caps()) ||
          !ota_self_firmware(fi) || !fi.valid || fi.image_len > UINT32_MAX - app_base ||
          !mota_nrf52_shared_boot_stage_plan(
              total, app_base, true, app_base + fi.image_len, want) || want != start)
        continue;
#if defined(MESHCORE_RAW_BOOT_STAGE_ENABLED)
      if (!ota_bootloader_live_bank_preserves_scratch(app_base, fi.image_len, want)) continue;
#endif
#else
      continue;
#endif
    } else if (!mota_nrf52_stage_plan(
                   total, app_base, app_end, stage_ceiling, want) || want != start) {
      continue;
    }
    if (want_mid && (memcmp(manifest.merkle_root, want_mid, 4) != 0 ||
        (expected_target != 0 && manifest.target_id != expected_target))) continue;
    // Without an explicit MID, every valid candidate participates in ambiguity
    // detection; neither target nor firmware version proves which was newest.
    if (selected_start != 0) return false;
    selected_start = start;
    selected_total = total;
    selected_target = manifest.target_id;
    selected_bootloader = bootloader;
  }
  if (selected_start == 0 ||
      (expected_target != 0 && selected_target != expected_target)) return false;
  _write_start = selected_start;
  _stage_ceiling = stage_ceiling;
  _flash_len = stage_ceiling - selected_start;
  _ram_len = 0;
  _total = selected_total;
  _hybrid = false;
  _preserve_payload_pages = true;
  memcpy(_meta_page, (const uint8_t*)(uintptr_t)selected_start, PG);
  // The tail is deferred until finalize and can still hold old flash bytes.
  // Reconstruct only fixed framing; the manager must verify the manifest and
  // rehash every present payload block before the container becomes complete.
  memcpy(_trailer, MOTA_TRAILER, sizeof(_trailer));
  _pay_idx = 0;
  _flushed = false;
  _io_ok = true;
  _planned_bootloader = selected_bootloader;
  _planned_total = selected_bootloader ? selected_total : 0u;
  _planned_start = selected_bootloader ? selected_start : 0u;
  OTA_DBG("OTA flash: reopen total=%u start=%08x ceiling=%08x\n",
          (unsigned)_total, (unsigned)_write_start, (unsigned)stage_ceiling);
  return true;
}

} // namespace ota
} // namespace mesh

#endif
