#include "OtaApply.h"
#include "OtaResident.h"
#include "OtaFormat.h"
#include "MotaContainer.h"
#include "OtaBootloaderTrust.h"
#include "Identity.h"
#include "OtaByteIO.h"
#include <string.h>

#if defined(ESP32_PLATFORM)
  #include <SHA256.h>            // rweather streaming SHA-256 (for hashing the slot in chunks)
  #include <memory>
  #include <new>
  #include "esp_ota_ops.h"
  #include "esp_partition.h"
  #include "esp_system.h"
  extern "C" {
    #include "detools/detools.h" // vendored detools 0.53.0 embeddable decoder (CRLE-only build)
  }
  #if defined(OTA_FLASH_STORE)
    #include "OtaStoreFlashEsp32.h"   // flash-staged container (delta patch / full image in the slot)
    #include "OtaSelf.h"              // SelfFwInfo / ota_self_firmware (running-image base_hash gate)
  #endif
#elif defined(NRF52_PLATFORM)
  extern "C" void meshRegulatorCleanReset() __attribute__((weak));
  #include "OtaVerify.h"
  #include "OtaSelf.h"
  #include "OtaFlashLayout_nrf52.h"
  #include "OtaBlInfo.h"            // read the bootloader capability marker before arming an apply
  #include "OtaRollback.h"
  #include "OtaDualBoot.h"
  #ifdef MOTA_X1_LFS_SLOTS
    #include "OtaStoreX1Slots.h"
  #endif
  #ifdef MOTA_BOOT_SLOTS_SUPPORTED
    #include <InternalFileSystem.h>
    #include "../IdentityStore.h"
    #include "../AtomicFileWriter.h"
    #include "../FilePresence.h"
    #include "../PersistentStoreFormat.h"
  #endif
  #include "OtaRollbackRecord.h"
  #include "OtaRawBootStage.h"
  #if defined(MESHCORE_RAW_BOOT_STAGE_ENABLED)
    #include <stdlib.h>
  #endif
  #include "Utils.h"
  #ifdef MOTA_BOOT_SLOTS_SUPPORTED
    #include <Arduino.h>
  #endif
  #include "flash/flash_nrf5x.h"  // Adafruit core internal-flash driver (has its own extern "C")
  #include "nrf.h"
  #include "nrf_soc.h"
  #include "nrf_sdm.h"
  #include "../nrf52/SoftDeviceState.h"
  #if defined(GP37_ENCODE_ACTIVE) && defined(OTA_BOOTLOADER_MIGRATION) && !defined(MOTA_SD06_BOARD)
    #include "BootloaderMigration.h"
    #include "Multihash.h"
    extern "C" bool mesh_encode_s140(void);
  #endif
  #if defined(OTA_SD_STORE)
    #include "OtaStoreSdNrf52.h"
  #endif
  #if defined(OTA_QSPI_STORE)
    #include "OtaStoreQspiNrf52.h"
  #endif
  #if defined(OTA_FLASH_STORE)
    #include "OtaStoreFlashNrf52.h"
  #endif
#endif

namespace mesh {
namespace ota {

#if defined(ESP32_PLATFORM)

bool ota_apply_slot_info(uint32_t* addr, uint32_t* size) {
  const esp_partition_t* p = esp_ota_get_next_update_partition(nullptr);
  if (!p) return false;
  if (addr) *addr = p->address;
  if (size) *size = p->size;
  return true;
}

bool ota_apply_set_manifest(const uint8_t* mf, uint32_t len, const SignerAllowlist& allow, ApplyState& st) {
  st = ApplyState();
  ota_apply_slot_info(&st.slot_addr, &st.slot_size);
  MotaManifest m;
  if (!mota_parse_manifest(mf, len, m)) return false;
  if (m.is_bootloader() || !m.is_full()) return false; // boot packages never enter an application slot
  st.image_size = m.image_size;
  memcpy(st.image_hash, m.image_hash, 32);
  st.manifest_ok = true;
  if (m.is_signed()) {
    mesh::Identity signer(m.signer_pubkey);
    st.sig_ok = signer.verify(m.signature, m.manifest_start, (int)m.signed_len);
    st.trusted = st.sig_ok && allow.contains(m.signer_pubkey);
  }
  return true;
}

bool ota_apply_verify_slot(ApplyState& st) {
  st.slot_ok = false;
  if (!st.manifest_ok || st.image_size == 0 || st.image_size > st.slot_size) return false;
  const esp_partition_t* p = esp_ota_get_next_update_partition(nullptr);
  if (!p) return false;
  SHA256 sha;
  uint8_t buf[512];
  uint32_t off = 0;
  while (off < st.image_size) {
    uint32_t n = st.image_size - off; if (n > sizeof(buf)) n = sizeof(buf);
    if (esp_partition_read(p, off, buf, n) != ESP_OK) return false;
    sha.update(buf, n);
    off += n;
  }
  uint8_t h[32];
  sha.finalize(h, 32);
  st.slot_ok = (memcmp(h, st.image_hash, 32) == 0);
  return st.slot_ok;
}

bool ota_apply_arm() {
  const esp_partition_t* p = esp_ota_get_next_update_partition(nullptr);
  if (!p) return false;
  return esp_ota_set_boot_partition(p) == ESP_OK;
}

// --- detools callback context -----------------------------------------------------------------
// The delta base is the running OTA slot; the reconstructed image is streamed into the inactive slot
// via esp_ota_write (sequential, append-only -- matches detools' sequential output ordering) and
// hashed on the fly so we can check it against the signed manifest image_hash before arming.
struct DetoolsCtx {
  const esp_partition_t* base;    // delta base (running image), read at absolute `from_pos`
  long           from_pos;        // absolute byte offset into `base`
#if defined(OTA_FLASH_STORE)
  OtaStoreFlashEsp32* store;      // staged container; patch = payload region [patch_base, +patch_len)
  uint32_t       patch_base;      // container offset where the payload (patch) begins
#else
  const uint8_t* patch;           // .mota payload held wholly in RAM (RAM store; bring-up/host)
#endif
  uint32_t       patch_len;
  uint32_t       patch_pos;
  esp_ota_handle_t out;           // inactive slot write handle
  SHA256*        sha;             // running hash of the reconstructed output
  uint32_t       out_pos;         // #decoded bytes, including buffered output
  uint32_t       out_limit;       // manifest image size / maximum erased length
  bool           io_ok;
  static constexpr size_t WriteSize = 4096;
  // detools emits chunks of up to 128 bytes. Write whole flash sectors when
  // possible, retaining the direct-write path if the buffer cannot be allocated.
  std::unique_ptr<uint8_t[]> write_buf{new (std::nothrow) uint8_t[WriteSize]};
  size_t         write_pending = 0;
};

static int dt_from_read(void* arg, uint8_t* buf, size_t size) {
  DetoolsCtx* c = (DetoolsCtx*)arg;
  if (c->from_pos < 0 || (uint32_t)(c->from_pos) + size > c->base->size) return -DETOOLS_IO_FAILED;
  if (esp_partition_read(c->base, (size_t)c->from_pos, buf, size) != ESP_OK) { c->io_ok = false; return -DETOOLS_IO_FAILED; }
  c->from_pos += (long)size;
  return DETOOLS_OK;
}
static int dt_from_seek(void* arg, int offset) {          // detools uses relative seeks
  DetoolsCtx* c = (DetoolsCtx*)arg;
  c->from_pos += offset;
  if (c->from_pos < 0 || (uint32_t)c->from_pos > c->base->size) return -DETOOLS_IO_FAILED;
  return DETOOLS_OK;
}
static int dt_patch_read(void* arg, uint8_t* buf, size_t size) {
  DetoolsCtx* c = (DetoolsCtx*)arg;
  if (c->patch_pos + size > c->patch_len) return -DETOOLS_IO_FAILED;
#if defined(OTA_FLASH_STORE)
  if (!c->store->read(c->patch_base + c->patch_pos, buf, size)) { c->io_ok = false; return -DETOOLS_IO_FAILED; }
#else
  memcpy(buf, c->patch + c->patch_pos, size);
#endif
  c->patch_pos += (uint32_t)size;
  return DETOOLS_OK;
}
static bool dt_flush_output(DetoolsCtx& ctx) {
  if (ctx.write_pending == 0) return true;
  if (esp_ota_write(ctx.out, ctx.write_buf.get(), ctx.write_pending) != ESP_OK) {
    ctx.io_ok = false;
    return false;
  }
  ctx.write_pending = 0;
  return true;
}

static int dt_to_write(void* arg, const uint8_t* buf, size_t size) {
  DetoolsCtx* c = (DetoolsCtx*)arg;
  if (size > c->out_limit - c->out_pos) return -DETOOLS_IO_FAILED;
  c->sha->update(buf, size);
  c->out_pos += (uint32_t)size;
  if (!c->write_buf) {
    if (esp_ota_write(c->out, buf, size) == ESP_OK) return DETOOLS_OK;
    c->io_ok = false;
    return -DETOOLS_IO_FAILED;
  }
  while (size) {
    const size_t space = DetoolsCtx::WriteSize - c->write_pending;
    const size_t count = size < space ? size : space;
    memcpy(c->write_buf.get() + c->write_pending, buf, count);
    c->write_pending += count;
    if (c->write_pending == DetoolsCtx::WriteSize && !dt_flush_output(*c)) return -DETOOLS_IO_FAILED;
    buf += count;
    size -= count;
  }
  return DETOOLS_OK;
}

#if defined(OTA_FLASH_STORE)
// --- in-place delta on ESP32 (codec 2) ----------------------------------------------------------
// A single in-place `.mota` can target BOTH nRF52 (bootloader applies it) and ESP32. On ESP32 the
// inactive slot is used as the in-place working memory: we copy the running image (the base) into the
// slot's bottom-staged-container-FREE region [0, write_start), then run detools' in-place decoder over
// that region (it reads the base, erases segments, writes the target back), reading the patch from the
// staged container's payload (which lives at/below write_start, disjoint from the working region). The
// decoded image is hashed against the signed image_hash BEFORE arming, so a bad decode never boots; the
// callbacks are bounded to [0, write_start) so they fail gracefully instead of touching the patch.
// (Sequential is still preferred on ESP32 - it streams straight to the slot with no base-copy; in-place
// exists only for single-artifact distribution. Requires the patch built with --inplace-segment 4096.)
struct InPlaceCtx {
  const esp_partition_t* slot;    // in-place working memory = slot[0, mem_max)
  uint32_t       mem_max;         // = container write_start; accesses beyond this are refused
  OtaStoreFlashEsp32* store;      // staged container; patch = payload region [patch_base, +patch_len)
  uint32_t       patch_base, patch_len, patch_pos;
  int            step;            // detools resume cursor (RAM; no cross-reboot resume of the apply)
  bool           io_ok;
  const char*    fail;            // first failure point (diagnostic), nullptr until set
  uint32_t       fa, fn; int frc;  // failing addr / len / esp_err
};
static inline int ip_fail(InPlaceCtx* c, const char* w, uint32_t a, size_t n, int rc) {
  if (!c->fail) { c->fail = w; c->fa = a; c->fn = (uint32_t)n; c->frc = rc; }
  c->io_ok = false; return -DETOOLS_IO_FAILED;
}
static int ip_mem_read(void* a, void* dst, uintptr_t src, size_t n) {
  InPlaceCtx* c = (InPlaceCtx*)a;
  if ((uint32_t)src + n > c->mem_max) return ip_fail(c, "rd>max", (uint32_t)src, n, 0);
  int rc = esp_partition_read(c->slot, (size_t)src, dst, n);
  if (rc != ESP_OK) return ip_fail(c, "rd", (uint32_t)src, n, rc);
  return DETOOLS_OK;
}
static int ip_mem_write(void* a, uintptr_t dst, void* src, size_t n) {
  InPlaceCtx* c = (InPlaceCtx*)a;
  if ((uint32_t)dst + n > c->mem_max) return ip_fail(c, "wr>max", (uint32_t)dst, n, 0);
  int rc = esp_partition_write(c->slot, (size_t)dst, src, n);
  if (rc != ESP_OK) return ip_fail(c, "wr", (uint32_t)dst, n, rc);
  return DETOOLS_OK;
}
static int ip_mem_erase(void* a, uintptr_t addr, size_t n) {
  InPlaceCtx* c = (InPlaceCtx*)a;
  // esp_partition_erase_range requires a SECTOR-aligned size; detools' final in-place segment is partial
  // (the image tail past the last full sector). addr is sector-aligned (== --inplace-segment), so round
  // the length UP to a full sector. The over-erased bytes are scratch beyond image_size (never hashed),
  // and - since detools processes high->low and erases-before-writing - they are never live patch data.
  const uint32_t SEC = 4096;
  if ((uint32_t)addr % SEC != 0) return ip_fail(c, "er!align", (uint32_t)addr, n, 0);
  uint32_t len = ((uint32_t)n + SEC - 1) & ~(SEC - 1);
  if ((uint32_t)addr + len > c->mem_max) return ip_fail(c, "er>max", (uint32_t)addr, len, 0);
  int rc = esp_partition_erase_range(c->slot, (size_t)addr, len);
  if (rc != ESP_OK) return ip_fail(c, "er", (uint32_t)addr, len, rc);
  return DETOOLS_OK;
}
static int ip_step_set(void* a, int s) { ((InPlaceCtx*)a)->step = s; return DETOOLS_OK; }
static int ip_step_get(void* a, int* s) { *s = ((InPlaceCtx*)a)->step; return DETOOLS_OK; }
static int ip_patch_read(void* a, uint8_t* b, size_t n) {
  InPlaceCtx* c = (InPlaceCtx*)a;
  if (c->patch_pos + n > c->patch_len) return ip_fail(c, "patch>len", c->patch_pos, n, 0);
  if (!c->store->read(c->patch_base + c->patch_pos, b, n)) return ip_fail(c, "patch_rd", c->patch_pos, n, 0);
  c->patch_pos += (uint32_t)n;
  return DETOOLS_OK;
}

static bool esp32_inplace_apply(OtaStoreFlashEsp32& store, const MotaManifest& m, ApplyState& st, char* msg) {
  const esp_partition_t* slot = store.partition();
  const esp_partition_t* base = esp_ota_get_running_partition();
  if (!slot || !base) { strcpy(msg, "no slot/base partition"); return false; }
  SelfFwInfo fi;
  if (!ota_self_firmware(fi) || !fi.valid) { strcpy(msg, "cannot read running firmware (no EndF)"); return false; }
  if (!m.base_hash || memcmp(m.base_hash, fi.body_hash, 8) != 0) { strcpy(msg, "not built for the running firmware (base mismatch)"); return false; }
  uint32_t mem_max = store.write_start();          // working region [0, mem_max); the patch sits at/above it
  if (mem_max == 0) { strcpy(msg, "in-place needs a bottom-staged container"); return false; }
  if (fi.image_len > mem_max || m.image_size > mem_max) { strcpy(msg, "in-place region too small for base/image"); return false; }

  // load the base (running image) into the working region [0, base_len), sector by sector (erase + copy)
  uint8_t buf[512];
  for (uint32_t off = 0; off < fi.image_len; ) {
    uint32_t sec = off & ~(4096u - 1);
    if (esp_partition_erase_range(slot, sec, 4096) != ESP_OK) { strcpy(msg, "base erase failed"); return false; }
    uint32_t secend = sec + 4096; if (secend > fi.image_len) secend = fi.image_len;
    for (uint32_t p = (off > sec ? off : sec); p < secend; ) {
      uint32_t n = secend - p; if (n > sizeof(buf)) n = sizeof(buf);
      if (esp_partition_read(base, p, buf, n) != ESP_OK || esp_partition_write(slot, p, buf, n) != ESP_OK) {
        strcpy(msg, "base copy failed"); return false; }
      p += n;
    }
    off = secend;
  }

  // patch in place over the working region; patch streamed from the staged container payload
  InPlaceCtx c;
  c.slot = slot; c.mem_max = mem_max; c.store = &store;
  c.patch_base = store.meta_bytes(); c.patch_len = m.payload_size; c.patch_pos = 0; c.step = 0; c.io_ok = true;
  c.fail = nullptr; c.fa = c.fn = 0; c.frc = 0;
  int r = detools_apply_patch_in_place_callbacks(ip_mem_read, ip_mem_write, ip_mem_erase,
                                                 ip_step_set, ip_step_get, ip_patch_read,
                                                 (size_t)m.payload_size, &c);
  if (r < 0 || !c.io_ok) {
    if (c.fail) sprintf(msg, "in-place decode err %d @%s a=%u n=%u rc=%d max=%u", r, c.fail,
                        (unsigned)c.fa, (unsigned)c.fn, c.frc, (unsigned)mem_max);
    else sprintf(msg, "in-place decode err %d", r);
    return false;
  }
  if ((uint32_t)r != m.image_size) { sprintf(msg, "in-place size %u!=%u", (unsigned)r, (unsigned)m.image_size); return false; }

  // verify the decoded slot image against the signed image_hash BEFORE arming (mismatch -> never boots)
  SHA256 sha;
  for (uint32_t off = 0; off < m.image_size; ) {
    uint32_t n = m.image_size - off; if (n > sizeof(buf)) n = sizeof(buf);
    if (esp_partition_read(slot, off, buf, n) != ESP_OK) { strcpy(msg, "slot read failed"); return false; }
    sha.update(buf, n); off += n;
  }
  uint8_t hh[32]; sha.finalize(hh, 32);
  st.slot_ok = (memcmp(hh, m.image_hash, 32) == 0);
  if (!st.slot_ok) { strcpy(msg, "image_hash MISMATCH after in-place decode"); return false; }
  if (esp_ota_set_boot_partition(slot) != ESP_OK) { strcpy(msg, "set_boot failed"); return false; }
  sprintf(msg, "verified%s; in-place decoded %u B, image hash OK - armed, rebooting to apply",
          m.is_signed() ? " (signer trusted)" : " (unsigned)", (unsigned)m.image_size);
  return true;
}

// Apply the `.mota` staged in the inactive slot by OtaStoreFlashEsp32 (no contiguous RAM copy).
//   FULL: the payload was streamed straight to slot offset 0 during the fetch -> hash the slot image
//         and compare to the signed image_hash, then arm. No decode, no copy.
//   DELTA (sequential): base = the running slot; the patch is read from the staged payload region (the
//         slot's bottom); the reconstructed image is written to the inactive slot via esp_ota_write and
//         hashed vs image_hash. esp_ota_begin only erases [0, image_size], which the fetch-time fit
//         check kept below the bottom-staged container, so the patch survives while we decode over it.
//   DELTA (in-place): copy the running image into the slot's working region then patch in place
//         (esp32_inplace_apply); image_hash-gated before arming. Lets one in-place .mota target both
//         ESP32 and nRF52. Sequential is still preferred on ESP32 (no base-copy).
// The result is verified (signature/trust up front, image_hash after) and the slot armed; the caller
// reboots once the confirmation reply has gone out.
bool ota_apply_detools_mota(OtaStoreFlashEsp32& store, const SignerAllowlist& allow, ApplyState& st, char* msg) {
  st = ApplyState();
  const esp_partition_t* slot = store.partition();
  if (!slot || store.staged_size() < 16) { strcpy(msg, "no staged update"); return false; }
  st.slot_addr = slot->address; st.slot_size = slot->size;

  // read + parse the manifest out of the staged container (header = MAGIC(4) + total(4))
  uint8_t hdr[8];
  if (!store.read(0, hdr, 8) || memcmp(hdr, MOTA_MAGIC, 4) != 0) { strcpy(msg, "bad container"); return false; }
  uint8_t mfbuf[256];
  uint32_t mflen = store.meta_bytes() > 8 ? store.meta_bytes() - 8 : 0;   // manifest+leaves; cap to mfbuf
  if (mflen > sizeof(mfbuf)) mflen = sizeof(mfbuf);
  MotaManifest m;
  if (mflen < 57 || !store.read(8, mfbuf, mflen) || !mota_parse_manifest(mfbuf, mflen, m)) {
    strcpy(msg, "manifest parse failed"); return false; }
  if (m.is_bootloader()) { strcpy(msg, "bootloader package requires explicit bootloader install"); return false; }
  st.image_size = m.image_size; memcpy(st.image_hash, m.image_hash, 32); st.manifest_ok = true;
  if (m.image_size == 0 || m.image_size > slot->size) { strcpy(msg, "image > slot"); return false; }

  // signature / trust BEFORE arming an untrusted image (image_hash below is the target-firmware gate)
  if (m.is_signed()) {
    mesh::Identity signer(m.signer_pubkey);
    st.sig_ok = signer.verify(m.signature, m.manifest_start, (int)m.signed_len);
    st.trusted = st.sig_ok && allow.contains(m.signer_pubkey);
    if (!st.sig_ok)  { strcpy(msg, "bad signature"); return false; }
    if (!st.trusted) { strcpy(msg, "untrusted signer (pubkey not in allowlist)"); return false; }
  }

  // ---- FULL: payload already in slot[0]; verify hash + arm ----
  if (m.is_full()) {
    SHA256 sha; uint8_t buf[512];
    for (uint32_t off = 0; off < m.image_size; ) {
      uint32_t n = m.image_size - off; if (n > sizeof(buf)) n = sizeof(buf);
      if (esp_partition_read(slot, off, buf, n) != ESP_OK) { strcpy(msg, "slot read failed"); return false; }
      sha.update(buf, n); off += n;
    }
    uint8_t hh[32]; sha.finalize(hh, 32);
    st.slot_ok = (memcmp(hh, m.image_hash, 32) == 0);
    if (!st.slot_ok) { strcpy(msg, "image_hash MISMATCH (slot)"); return false; }
    if (esp_ota_set_boot_partition(slot) != ESP_OK) { strcpy(msg, "set_boot failed"); return false; }
    sprintf(msg, "verified%s full image %u B in slot - armed, rebooting to apply",
            m.is_signed() ? " (trusted)" : " (unsigned)", (unsigned)m.image_size);
    return true;
  }

  // ---- DELTA ----
  if (m.codec_id == CODEC_DETOOLS_INPLACE) return esp32_inplace_apply(store, m, st, msg);  // single-artifact codec
  if (m.codec_id != CODEC_DETOOLS_SEQUENTIAL) { strcpy(msg, "unknown delta codec"); return false; }

  // delta must be built for the running firmware (cheap early gate; image_hash is the definitive check)
  if (m.base_hash) {
    SelfFwInfo fi;
    if (!ota_self_firmware(fi) || !fi.valid) { strcpy(msg, "cannot read running firmware (no EndF)"); return false; }
    if (memcmp(m.base_hash, fi.body_hash, 8) != 0) { strcpy(msg, "delta not built for the running firmware (base mismatch)"); return false; }
  }

  const esp_partition_t* base = esp_ota_get_running_partition();
  if (!base) { strcpy(msg, "no running partition"); return false; }
  esp_ota_handle_t h;
  if (esp_ota_begin(slot, m.image_size, &h) != ESP_OK) { strcpy(msg, "ota_begin failed"); return false; }

  SHA256 sha;
  DetoolsCtx ctx;
  ctx.base = base; ctx.from_pos = 0;
  ctx.store = &store; ctx.patch_base = store.meta_bytes(); ctx.patch_len = m.payload_size; ctx.patch_pos = 0;
  ctx.out = h; ctx.sha = &sha; ctx.out_pos = 0; ctx.out_limit = m.image_size; ctx.io_ok = true;

  int r = detools_apply_patch_callbacks(dt_from_read, dt_from_seek, dt_patch_read,
                                        (size_t)m.payload_size, dt_to_write, &ctx);
  if (r < 0 || !ctx.io_ok) { esp_ota_abort(h); sprintf(msg, "detools err %d @%u/%u",
                             ctx.io_ok ? r : -DETOOLS_IO_FAILED, (unsigned)ctx.out_pos, (unsigned)m.image_size); return false; }
  if ((uint32_t)r != m.image_size || ctx.out_pos != m.image_size) {
    esp_ota_abort(h); sprintf(msg, "size mismatch %u!=%u", (unsigned)ctx.out_pos, (unsigned)m.image_size); return false; }
  uint8_t hh[32]; sha.finalize(hh, 32);
  st.slot_ok = (memcmp(hh, m.image_hash, 32) == 0);
  if (!st.slot_ok) { esp_ota_abort(h); strcpy(msg, "image_hash MISMATCH after decode"); return false; }
  if (!dt_flush_output(ctx)) { esp_ota_abort(h); strcpy(msg, "ota write failed"); return false; }
  if (esp_ota_end(h) != ESP_OK) { strcpy(msg, "ota_end failed"); return false; }
  if (esp_ota_set_boot_partition(slot) != ESP_OK) { strcpy(msg, "set_boot failed"); return false; }
  sprintf(msg, "verified%s; decoded %u B, image hash OK - armed, rebooting to apply",
          m.is_signed() ? " (signer trusted)" : " (unsigned)", (unsigned)m.image_size);
  return true;
}

#else  // !OTA_FLASH_STORE: RAM-staged apply (whole .mota in a contiguous RAM buffer; bring-up/host)

bool ota_apply_detools_mota(const uint8_t* buf, uint32_t len, const SignerAllowlist& allow,
                            ApplyState& st, char* msg) {
  st = ApplyState();
  MotaManifest m;
  if (!mota_parse(buf, len, m)) { strcpy(msg, "no valid .mota (parse failed)"); return false; }
  if (m.is_bootloader()) { strcpy(msg, "bootloader package cannot enter an application slot"); return false; }
  if (m.is_full() || m.codec_id != CODEC_DETOOLS_SEQUENTIAL) { strcpy(msg, "not a detools-sequential delta"); return false; }
  st.image_size = m.image_size;
  memcpy(st.image_hash, m.image_hash, 32);
  st.manifest_ok = true;
  if (m.is_signed()) {
    mesh::Identity signer(m.signer_pubkey);
    st.sig_ok = signer.verify(m.signature, m.manifest_start, (int)m.signed_len);
    st.trusted = st.sig_ok && allow.contains(m.signer_pubkey);
    if (!st.sig_ok)  { strcpy(msg, "bad signature"); return false; }
    if (!st.trusted) { strcpy(msg, "untrusted signer (pubkey not in allowlist)"); return false; }
  }
  const esp_partition_t* base = esp_ota_get_running_partition();
  const esp_partition_t* out  = esp_ota_get_next_update_partition(nullptr);
  if (!base || !out) { strcpy(msg, "no A/B slot"); return false; }
  st.slot_addr = out->address; st.slot_size = out->size;
  if (m.image_size > out->size) { strcpy(msg, "image > slot"); return false; }
  esp_ota_handle_t h;
  if (esp_ota_begin(out, m.image_size, &h) != ESP_OK) { strcpy(msg, "ota_begin failed"); return false; }
  SHA256 sha;
  DetoolsCtx ctx;
  ctx.base = base; ctx.from_pos = 0;
  ctx.patch = m.payload; ctx.patch_len = m.payload_size; ctx.patch_pos = 0;
  ctx.out = h; ctx.sha = &sha; ctx.out_pos = 0; ctx.out_limit = m.image_size; ctx.io_ok = true;
  int r = detools_apply_patch_callbacks(dt_from_read, dt_from_seek, dt_patch_read,
                                        (size_t)m.payload_size, dt_to_write, &ctx);
  if (r < 0 || !ctx.io_ok) { esp_ota_abort(h); sprintf(msg, "detools err %d @%u/%u",
                             ctx.io_ok ? r : -DETOOLS_IO_FAILED, (unsigned)ctx.out_pos, (unsigned)m.image_size); return false; }
  if ((uint32_t)r != m.image_size || ctx.out_pos != m.image_size) {
    esp_ota_abort(h); sprintf(msg, "size mismatch %u!=%u", (unsigned)ctx.out_pos, (unsigned)m.image_size); return false; }
  uint8_t hh[32]; sha.finalize(hh, 32);
  st.slot_ok = (memcmp(hh, m.image_hash, 32) == 0);
  if (!st.slot_ok) { esp_ota_abort(h); strcpy(msg, "image_hash MISMATCH after decode"); return false; }
  if (!dt_flush_output(ctx)) { esp_ota_abort(h); strcpy(msg, "ota write failed"); return false; }
  if (esp_ota_end(h) != ESP_OK) { strcpy(msg, "ota_end failed"); return false; }
  if (esp_ota_set_boot_partition(out) != ESP_OK) { strcpy(msg, "set_boot failed"); return false; }
  sprintf(msg, "verified%s; decoded %u B, image hash OK - armed, rebooting to apply",
          m.is_signed() ? " (signer trusted)" : " (unsigned)", (unsigned)m.image_size);
  return true;
}
#endif // OTA_FLASH_STORE

bool ota_apply_mota_nrf52(const uint8_t*, uint32_t, const SignerAllowlist&, ApplyState& st, char* msg) {
  st = ApplyState(); strcpy(msg, "nRF52-only (ESP32 uses ota_apply_detools_mota)"); return false;
}
bool ota_rescue_mota_nrf52(const uint8_t*, uint32_t, const SignerAllowlist&, const uint8_t*,
                           uint32_t, ApplyState& st, char* msg) {
  st = ApplyState(); strcpy(msg, "rescue is internal-flash nRF52-only"); return false;
}

void ota_reboot_to_apply() { esp_restart(); }  // boots the slot armed by ota_apply_detools_mota; no return
void ota_reboot_to_bootloader_update() {}
bool ota_installed_bootloader_identity(OtaBootloaderIdentity& out) {
  out = OtaBootloaderIdentity(); return false;
}

#elif defined(NRF52_PLATFORM)  // single-slot: verify + mark APPROVED + hand off to the bootloader

// Capture a real OTAFIX result before board power-management initialization
// consumes GPREGRET2. Ignore shutdown reasons and staging handoff markers that
// share the register but are not bootloader apply results.
static uint8_t g_bootloader_last_rc = 0;
static void __attribute__((constructor(101))) ota_capture_bootloader_last_rc() {
  g_bootloader_last_rc = ota_nrf52_boot_result_or_zero((uint8_t)NRF_POWER->GPREGRET2);
}

struct InplacePatchDims {
  uint32_t memory = 0;
  uint32_t segment = 0;
  uint32_t shift = 0;
  uint32_t from = 0;
  uint32_t to = 0;
};

static bool parse_inplace_patch_dims(const uint8_t* payload, uint32_t payload_len,
                                     InplacePatchDims& d) {
  if (!payload || payload_len < 2 || ((payload[0] >> 4) & 0x07u) != 1u) return false;
  ByteReader r(payload, payload_len);
  r.u8(); // patch type/compression header
  return r.detools_size(d.memory) && r.detools_size(d.segment) && r.detools_size(d.shift) &&
         r.detools_size(d.from) && r.detools_size(d.to) && r.ok;
}

// ESP32 A/B-only entry points are unsupported on nRF52.
bool ota_apply_slot_info(uint32_t*, uint32_t*) { return false; }
bool ota_apply_set_manifest(const uint8_t*, uint32_t, const SignerAllowlist&, ApplyState& st) { st = ApplyState(); return false; }
bool ota_apply_verify_slot(ApplyState&) { return false; }
bool ota_apply_arm() { return false; }
bool ota_apply_detools_mota(const uint8_t*, uint32_t, const SignerAllowlist&, ApplyState& st, char* msg) { st = ApplyState(); strcpy(msg, "use ota_apply_mota_nrf52"); return false; }

#if defined(OTA_FLASH_STORE)
// Points at OtaContext's long-lived member only after the application package
// has passed every gate and APRV was committed. The retained descriptor must
// not be published until the command reply has drained and reset is imminent.
static OtaStoreFlashNrf52* g_nrf52_apply_store = nullptr;
#endif
#if defined(MESHCORE_RAW_BOOT_STAGE_ENABLED)
static uint8_t g_nrf52_raw_boot_source = 0;
#endif
#if defined(OTA_QSPI_STORE)
// Set by the successfully verified external application path, never inferred
// from compile-time store flags: the same RAK image supports NOR and SD.
static uint8_t g_nrf52_external_handoff = GPREGRET2_OTA_STAGE_QSPI;
#endif

static void ota_nrf52_set_reset_handoff(uint8_t request, uint8_t source) {
  uint8_t sd_en = 0;
  mesh_nrf52::softdeviceIsEnabled(sd_en);
  if (sd_en) {                                 // POWER is SD-restricted while the SoftDevice runs
    sd_power_gpregret_clr(1, 0xFFFFFFFF);
    sd_power_gpregret_set(1, source);
    sd_power_gpregret_clr(0, 0xFFFFFFFF);
    if (request) sd_power_gpregret_set(0, request);
  } else {
    NRF_POWER->GPREGRET2 = source;
    NRF_POWER->GPREGRET = request;
  }
}

static bool ota_nrf52_clear_reset_reasons() {
  uint8_t sd_en = 0;
  if (mesh_nrf52::softdeviceIsEnabled(sd_en) != NRF_SUCCESS) return false;
  if (sd_en) {
    return sd_power_reset_reason_clr(0xFFFFFFFFu) == NRF_SUCCESS;
  }
  NRF_POWER->RESETREAS = NRF_POWER->RESETREAS;
  __DMB();
  __DSB();
  return NRF_POWER->RESETREAS == 0u;
}

#ifdef MOTA_BOOT_SLOTS_SUPPORTED
static bool dual_boot_armed;
#endif

#if defined(GP37_ENCODE_ACTIVE) && defined(OTA_BOOTLOADER_MIGRATION) && !defined(MOTA_SD06_BOARD)
// OTAFIX 2.4.25 dispatches the receiver encoder only for MCRFRM01.
// Our installer uses MCTail18 there. Prepare the same verified upper
// copy at shutdown. Only the loader can grant a loan and write low flash.
static void reboot_with_packed_s140() {
  const auto caps = ota_bootloader_ram_caps();
  uint8_t enabled = 0;
  if (!caps.resident_pins || memcmp(caps.resident_pins, S140_SHA256, 32) ||
      !bootloader_migration_can_pack() ||
      mesh_nrf52::softdeviceIsEnabled(enabled) != NRF_SUCCESS ||
      (enabled && sd_softdevice_disable() != NRF_SUCCESS)) {
    NVIC_SystemReset();
    return;
  }
  // From here to reset the encoder exclusively owns the mOTA arena and
  // low scratch RAM. Do not resume the scheduler or issue another SVC.
  __disable_irq();
  NRF_POWER->GPREGRET = 0;
  NRF_POWER->GPREGRET2 = 0;
  SCB->VTOR = MOTA_PREAPP_END;
  __DSB();
  __ISB();
  uint8_t digest[32];
  const auto *copy = reinterpret_cast<const uint8_t *>(RESIDENT_APP_END);
  const uint32_t size = MOTA_NRF52_APP_END - RESIDENT_APP_END;
  mh32(digest, copy, size);
  if (memcmp(digest, caps.resident_pins + 32, 32) && mesh_encode_s140())
    mh32(digest, copy, size);
  NRF_POWER->RESETREAS = NRF_POWER->RESETREAS;
  if (!memcmp(digest, caps.resident_pins + 32, 32)) NRF_POWER->GPREGRET = GP37_LOAN_REQUEST;
  NVIC_SystemReset();
}
#endif

#if defined(MESH_NRF52_RESIDENT_UPDATE)
static uint8_t resident_request;
void ota_arm_resident_reboot(uint8_t request) {
  resident_request = request;
}
#endif

void ota_reboot_to_apply() {                   // public: set the apply magic + reset (does not return)
  if (meshRegulatorCleanReset) meshRegulatorCleanReset();
#ifdef MOTA_BOOT_SLOTS_SUPPORTED
  if (dual_boot_armed) {
    ota_nrf52_set_reset_handoff(0u, 0u);
    NVIC_SystemReset();
    return;
  }
#endif
#if defined(MESH_NRF52_RESIDENT_UPDATE)
#if defined(GP37_ENCODE_ACTIVE) && defined(OTA_BOOTLOADER_MIGRATION) && !defined(MOTA_SD06_BOARD)
  if (resident_request == GP37_LOAN_REQUEST) {
    reboot_with_packed_s140();
    return;
  }
#endif
  if (resident_request == RESIDENT_APPLY || resident_request == RESIDENT_PROBE
#if defined(MESH_GP37_BLE_RECOVERY)
#if defined(MESH_GP37_STANDARD_PACK)
      || resident_request == GP37_FULL_REQUEST
#endif
      || resident_request == GP37_LOAN_REQUEST || resident_request == GP37_RELEASE_REQUEST
#endif
  ) {
    ota_nrf52_set_reset_handoff(ota_nrf52_clear_reset_reasons() ? resident_request : 0u, 0u);
    NVIC_SystemReset();
    return;
  }
#endif
  uint8_t stage_handoff = GPREGRET2_OTA_STAGE_LEGACY;
#if defined(OTA_RAK_AUTO_STORE) || defined(OTA_TOWER_AUTO_STORE)
  if (g_nrf52_apply_store) {
    if (g_nrf52_apply_store->is_hybrid()) {
      if (!ota_nrf52_clear_reset_reasons() ||
          !g_nrf52_apply_store->publish_hybrid_handoff()) {
        ota_nrf52_set_reset_handoff(0u, 0xBDu);
        NVIC_SystemReset();
        return;
      }
      stage_handoff = GPREGRET2_OTA_STAGE_HYBRID;
    } else {
      stage_handoff = mota_nrf52_flash_stage_handoff(ota_nrf52_effective_stage_ceiling());
    }
  } else {
#if defined(OTA_TOWER_AUTO_STORE)
    stage_handoff = GPREGRET2_OTA_STAGE_SD;
#else
    stage_handoff = g_nrf52_external_handoff;
#endif
  }
#elif defined(OTA_SD_STORE)
  stage_handoff = GPREGRET2_OTA_STAGE_SD;
#elif defined(OTA_QSPI_STORE)
  stage_handoff = g_nrf52_external_handoff;
#elif defined(OTA_FLASH_STORE)
  if (g_nrf52_apply_store && g_nrf52_apply_store->is_hybrid()) {
    // The bootloader admits retained SRAM only after a clean software-reset
    // handoff. Clear every prior reset reason immediately before publishing
    // the valid-last descriptor, then make A6/6A the only apply trigger.
    if (!ota_nrf52_clear_reset_reasons() ||
        !g_nrf52_apply_store->publish_hybrid_handoff()) {
      // Never fall back to scanning the flash prefix as a legacy container:
      // it intentionally advertises a total larger than its flash span.
      ota_nrf52_set_reset_handoff(0u, 0xBDu);
      NVIC_SystemReset();
      return;
    }
    stage_handoff = GPREGRET2_OTA_STAGE_HYBRID;
  } else {
    stage_handoff = mota_nrf52_flash_stage_handoff(ota_nrf52_effective_stage_ceiling());
  }
#endif
  ota_nrf52_set_reset_handoff(GPREGRET_OTA_APPLY, stage_handoff);
  NVIC_SystemReset();                          // does not return
}

void ota_reboot_to_bootloader_update() {
  if (meshRegulatorCleanReset) meshRegulatorCleanReset();
#if defined(MESHCORE_RAW_BOOT_STAGE_ENABLED)
  if (g_nrf52_raw_boot_source) {
    const uint8_t source = g_nrf52_raw_boot_source;
    g_nrf52_raw_boot_source = 0;
    uint8_t sd_en = 0;
    if (mesh_nrf52::softdeviceIsEnabled(sd_en) == NRF_SUCCESS) {
      if (!sd_en) {
        NRF_POWER->GPREGRET2 = source;
        NRF_POWER->GPREGRET = GPREGRET_OTA_BOOTLOADER_UPDATE;
      } else if (sd_power_gpregret_clr(0, 0xFFFFFFFFu) == NRF_SUCCESS &&
                 sd_power_gpregret_clr(1, 0xFFFFFFFFu) == NRF_SUCCESS &&
                 sd_power_gpregret_set(1, source) == NRF_SUCCESS) {
        sd_power_gpregret_set(0, GPREGRET_OTA_BOOTLOADER_UPDATE);
      }
    }
    NVIC_SystemReset();
    return;
  }
#endif
  uint8_t source = GPREGRET2_OTA_STAGE_QSPI;
#if defined(OTA_INTERNAL_BOOTLOADER_UPDATE)
  source = GPREGRET2_OTA_STAGE_EXPANDED;
#elif defined(OTA_SD_BOOTLOADER_UPDATE)
  source = GPREGRET2_OTA_STAGE_SD;
#endif
  uint8_t sd_en = 0;
  mesh_nrf52::softdeviceIsEnabled(sd_en);
  if (sd_en) {
    sd_power_gpregret_clr(1, 0xFFFFFFFF);
    sd_power_gpregret_set(1, source);
    sd_power_gpregret_clr(0, 0xFFFFFFFF);
    sd_power_gpregret_set(0, GPREGRET_OTA_BOOTLOADER_UPDATE);
  } else {
    NRF_POWER->GPREGRET2 = source;
    NRF_POWER->GPREGRET = GPREGRET_OTA_BOOTLOADER_UPDATE;
  }
  NVIC_SystemReset();
}

uint8_t ota_bootloader_last_rc() { return g_bootloader_last_rc; }

bool ota_installed_bootloader_identity(OtaBootloaderIdentity& out) {
  return ota_bootloader_identity_from_image(
      (const uint8_t*)(uintptr_t)OTA_BOOT_IMAGE_START, OTA_BOOT_IMAGE_SIZE, out);
}

static bool ota_apply_mota_nrf52_impl(const uint8_t* buf, uint32_t len,
                                      const SignerAllowlist& allow,
                                      const uint8_t* rescue_base_hash,
                                      uint32_t local_target_id,
                                      ApplyState& st, char* msg) {
#if defined(OTA_FLASH_STORE)
  g_nrf52_apply_store = nullptr;
#endif
  st = ApplyState();
  MotaManifest m;
  if (!mota_parse(buf, len, m)) { strcpy(msg, "parse failed"); return false; }
  if (m.is_bootloader()) { strcpy(msg, "use explicit ota bootloader install"); return false; }
  if (m.is_full() || !mota_nrf52_delta_codec(m.codec_id)) {
    strcpy(msg, "not an in-place delta"); return false;
  }
  st.image_size = m.image_size;
  memcpy(st.image_hash, m.image_hash, 32);
  st.manifest_ok = true;

  // 0) THIS device's bootloader must be able to apply this .mota - otherwise staging + approving + rebooting
  //    just bounces back unchanged (a legacy/stock/older-OTAFIX bootloader). Refuse here, before any reboot.
  {
    OtaBlCaps bl = ota_bootloader_app_caps();
    if (!bl.present) { strcpy(msg, "this bootloader has no OTA-apply support - update the bootloader first"); return false; }
    if (bl.apply_abi < m.format_ver || !(bl.codec_mask & (1u << m.codec_id))) {
      snprintf(msg, 159, "bootloader too old to apply this update (bl abi=%u codecs=0x%x; need fmt>=%u codec=%u) - update the bootloader",
               bl.apply_abi, bl.codec_mask, m.format_ver, m.codec_id);
      return false;
    }
  }

  // Gated verification, in order, returning the FIRST failing reason (the bootloader re-checks integrity
  // again before booting, so authenticity is gated here and re-validated there):
  VerifyResult vr = ota_verify(buf, len, allow);
  st.sig_ok = vr.sig_ok; st.trusted = vr.trusted;

  // 1) downloaded payload: the fetched blocks must match the manifest's merkle root (intact + complete)
  if (!vr.root_ok || !vr.payload_ok || !vr.image_ok) {
    strcpy(msg, "payload hash mismatch (incomplete or corrupt .mota)"); return false;
  }

  // 2) target firmware. Normally the delta must match the validated EndF body hash. The explicit rescue
  //    path exists only for a firmware whose normal EndF validation is broken: it requires the operator's
  //    exact package base hash and the package's target_id. It then delegates the actual running-image
  //    base check to the bootloader, which performs that check before its first application write.
  SelfFwInfo fi;
  const bool self_valid = ota_self_firmware(fi) && fi.valid;
  if (rescue_base_hash) {
    switch (ota_nrf52_rescue_gate(self_valid, m.base_hash, rescue_base_hash,
                                  m.target_id, local_target_id)) {
      case NRF52_RESCUE_SELF_VALID:
        strcpy(msg, "EndF OK; use ota install"); return false;
      case NRF52_RESCUE_BASE_MISSING:
      case NRF52_RESCUE_BASE_MISMATCH:
        strcpy(msg, "rescue base mismatch"); return false;
      case NRF52_RESCUE_TARGET_MISMATCH:
        strcpy(msg, "rescue target mismatch"); return false;
      case NRF52_RESCUE_OK:
        break;
    }
  } else {
    if (!self_valid) { strcpy(msg, "cannot read running firmware (no EndF)"); return false; }
    if (!m.base_hash || memcmp(m.base_hash, fi.body_hash, 8) != 0) {
      strcpy(msg, "not built for the running firmware (base mismatch)"); return false;
    }
  }
  st.slot_ok = true;

  // 3) signature (only if the .mota is signed): valid Ed25519 AND signer in this device's allowlist
  if (vr.is_signed) {
    if (!vr.sig_ok)  { strcpy(msg, "bad signature"); return false; }
    if (!vr.trusted) { strcpy(msg, "untrusted signer (pubkey not in allowlist)"); return false; }
  }

  // 4) detools geometry. memory_size is selected by motatool for this exact staged address; reject a
  // mismatched/legacy package before writing APRV so the bootloader never starts a doomed in-place apply.
  {
    InplacePatchDims d;
    if (!parse_inplace_patch_dims(m.payload, m.payload_size, d)) {
      strcpy(msg, "bad in-place patch header"); return false;
    }
    if (d.memory == 0 || d.segment != MOTA_NRF52_FLASH_PAGE || d.shift > d.memory ||
        d.shift % d.segment != 0 || d.from > d.memory - d.shift || d.to > d.memory ||
        d.to != m.image_size || (self_valid && d.from != fi.image_len)) {
      strcpy(msg, "invalid in-place patch geometry"); return false;
    }
#if defined(OTA_FLASH_STORE)
    const uint32_t app_base = mota_nrf52_app_base();
    const uint32_t app_ceiling = mota_nrf52_application_ceiling();
    const uint32_t mota_start = (uint32_t)(uintptr_t)buf;
    const uint32_t stage_ceiling = ota_nrf52_effective_stage_ceiling();
    if (!mota_nrf52_target_image_fits(app_base, m.image_size, app_ceiling)) {
      strcpy(msg, "target image exceeds linked application region");
      return false;
    }
    if (mota_start >= stage_ceiling ||
        !mota_nrf52_internal_patch_workspace_valid(
            d.memory, app_base, mota_start, m.image_size, app_ceiling)) {
      snprintf(msg, 159, "patch memory 0x%x exceeds staging at 0x%x",
               (unsigned)d.memory, (unsigned)mota_start);
      return false;
    }
#endif
  }

  // mark the staged manifest APPROVED in flash (buf is the memory-mapped staging region, so
  // m.approval is a real flash address). NOR-clear over the erased 0xFFFFFFFF -> "APRV".
  uint32_t approval_addr = (uint32_t)(uintptr_t)m.approval;
  if (flash_nrf5x_write(approval_addr, APPROVAL_YES, 4) < 0) { strcpy(msg, "approval write failed"); return false; }
  flash_nrf5x_flush();
  if (memcmp((const void*)(uintptr_t)approval_addr, APPROVAL_YES, 4) != 0) { strcpy(msg, "approval not set"); return false; }

  // Approved. Do NOT reset here - return so the caller can deliver `msg` to the operator first; the
  // deferred ota_reboot_to_apply() (after the reply is sent) does the actual handoff to the bootloader.
  if (rescue_base_hash) {
    strcpy(msg, "rescue armed; bootloader checks base");
  } else {
    sprintf(msg, "verified%s; applying - rebooting into bootloader once this reply is sent",
            vr.is_signed ? " (signer trusted)" : " (unsigned)");
  }
  return true;
}

bool ota_apply_mota_nrf52(const uint8_t* buf, uint32_t len, const SignerAllowlist& allow,
                          ApplyState& st, char* msg) {
  return ota_apply_mota_nrf52_impl(buf, len, allow, nullptr, 0, st, msg);
}

bool ota_rescue_mota_nrf52(const uint8_t* buf, uint32_t len, const SignerAllowlist& allow,
                           const uint8_t operator_base_hash[8], uint32_t local_target_id,
                           ApplyState& st, char* msg) {
  return ota_apply_mota_nrf52_impl(buf, len, allow, operator_base_hash, local_target_id, st, msg);
}

#if defined(OTA_FLASH_STORE)
bool ota_apply_mota_nrf52(OtaStoreFlashNrf52& store,
                          const SignerAllowlist& allow,
                          ApplyState& st, char* msg) {
  static const size_t CAP = 96;
  g_nrf52_apply_store = nullptr;
  st = ApplyState();

  uint8_t header[8];
  uint8_t manifest[MOTA_MFL];
  const uint32_t total = store.staged_size();
  if (total < MOTA_NRF52_CONTAINER_MIN_SIZE ||
      !store.read(0, header, sizeof(header)) ||
      memcmp(header, MOTA_MAGIC, sizeof(MOTA_MAGIC)) != 0 ||
      rd_u32le(header + 4u) != total ||
      !store.read(8u, manifest, sizeof(manifest))) {
    strcpy(msg, "internal container parse failed");
    return false;
  }

  MotaManifest m;
  if (!mota_parse_manifest(manifest, sizeof(manifest), m)) {
    strcpy(msg, "internal manifest parse failed");
    return false;
  }
  if (m.is_bootloader()) {
    strcpy(msg, "use explicit ota bootloader install");
    return false;
  }
  const bool full = store.is_tracker() && m.is_full() && m.codec_id == CODEC_FULL &&
                    m.payload_size == m.image_size;
  if (!full && (m.is_full() || !mota_nrf52_delta_codec(m.codec_id))) {
    strcpy(msg, "not an in-place delta");
    return false;
  }

  const uint64_t payload_off64 =
      8u + MOTA_MFL + (uint64_t)m.block_count * 4u;
  if (payload_off64 > UINT32_MAX ||
      payload_off64 + m.payload_size + 5u != total) {
    strcpy(msg, "internal container layout mismatch");
    return false;
  }
  const uint32_t payload_off = (uint32_t)payload_off64;
  const uint32_t app_base = mota_nrf52_app_base();
  const uint32_t app_ceiling = mota_nrf52_application_ceiling();
  if (!mota_nrf52_target_image_fits(app_base, m.image_size,
                                     app_ceiling)) {
    strcpy(msg, "target image exceeds linked application region");
    return false;
  }

  st.image_size = m.image_size;
  memcpy(st.image_hash, m.image_hash, sizeof(st.image_hash));
  st.manifest_ok = true;

  const OtaBlCaps bl = ota_bootloader_app_caps();
  if (!bl.present) {
    strcpy(msg, "bootloader has no OTA-apply support; update it first");
    return false;
  }
  if (bl.apply_abi < m.format_ver ||
      !(bl.codec_mask & (1u << m.codec_id))) {
    snprintf(msg, CAP,
             "bootloader cannot apply update (abi=%u codecs=0x%x; need %u/%u)",
             bl.apply_abi, bl.codec_mask, m.format_ver, m.codec_id);
    return false;
  }
  if (store.is_hybrid()) {
    const OtaRamCaps caps = ota_bootloader_ram_caps();
    if (!ota_bootloader_supports_hybrid(caps) || (store.spill_bytes() && !caps.settings_spill) ||
        store.preapp_bytes() > ota_preapp_capacity(caps)) {
      strcpy(msg, "bootloader lacks hybrid RAM staging support");
      return false;
    }
  }

  // Verify through the logical OtaStore. A hybrid container is deliberately
  // non-contiguous; data() is never consulted by this path. The resulting SHA
  // is normalized across APRV bytes and is the handoff-record hash contract.
  VerifyResult vr = ota_verify(
      static_cast<const OtaStore&>(store), allow, manifest);
  st.sig_ok = vr.sig_ok;
  st.trusted = vr.trusted;
  if (!vr.root_ok || !vr.payload_ok || !vr.image_ok ||
      !vr.container_hash_ok) {
    strcpy(msg, "payload hash mismatch (incomplete or corrupt .mota)");
    return false;
  }

  SelfFwInfo fi;
  if (!ota_self_firmware(fi) || !fi.valid) {
    strcpy(msg, "cannot read running firmware (no EndF)");
    return false;
  }
  if (store.is_tracker() && (m.format_ver != 2 ||
      m.target_id != fi.target_id || !fi.hw_id[0] || memcmp(m.hw_id, fi.hw_id, 32))) {
    strcpy(msg, "update for this tracker required");
    return false;
  }
  if (!full && (!m.base_hash || memcmp(m.base_hash, fi.body_hash, 8u) != 0)) {
    strcpy(msg, "not built for the running firmware (base mismatch)");
    return false;
  }
  st.slot_ok = true;
  if (vr.is_signed) {
    if (!vr.sig_ok) {
      strcpy(msg, "bad signature");
      return false;
    }
    if (!vr.trusted) {
      strcpy(msg, "untrusted signer (pubkey not in allowlist)");
      return false;
    }
  }

  if (!full) {
    uint8_t patch_header[32];
    const uint32_t patch_header_len =
        m.payload_size < sizeof(patch_header)
            ? m.payload_size : (uint32_t)sizeof(patch_header);
    InplacePatchDims d;
    if (!store.read(payload_off, patch_header, patch_header_len) ||
        !parse_inplace_patch_dims(patch_header, patch_header_len, d)) {
      strcpy(msg, "bad in-place patch header");
      return false;
    }
    if (d.memory == 0u || d.segment != MOTA_NRF52_FLASH_PAGE ||
        d.shift > d.memory || d.shift % d.segment != 0u ||
        d.from > d.memory - d.shift || d.from != fi.image_len ||
        d.to > d.memory || d.to != m.image_size ||
        !mota_nrf52_internal_patch_workspace_valid(
            d.memory, app_base, store.write_start(), m.image_size,
            app_ceiling)) {
      strcpy(msg, "invalid in-place patch geometry");
      return false;
    }
  }

  if (store.is_tracker()) {
    if (store.ram_len() || store.flash_len() != total) {
      strcpy(msg, "tracker file size mismatch");
      return false;
    }
  } else if (store.is_hybrid()) {
    uint32_t planned_start = 0, planned_flash = 0, planned_ram = 0;
    if (fi.image_len > UINT32_MAX - app_base ||
        !mota_nrf52_hybrid_stage_plan(
            total, app_base, app_base + fi.image_len,
            MOTA_NRF52_STAGE_CEILING_EXPANDED,
            planned_start, planned_flash, planned_ram, m.image_size,
            store.spill_bytes() ? MOTA_NRF52_MAX_SETTINGS_SPILL + store.preapp_bytes() : 0u) ||
        planned_start != store.write_start() ||
        planned_flash != store.flash_len() ||
        planned_ram != store.ram_len()) {
      strcpy(msg, "hybrid staging geometry mismatch");
      return false;
    }
  } else if (store.ram_len() != 0u) {
    strcpy(msg, "internal staging geometry mismatch");
    return false;
  }

  if (!store.approve_for_application(vr.container_hash)) {
    strcpy(msg, "internal approval/handoff preparation failed");
    return false;
  }
  g_nrf52_apply_store = &store;
  snprintf(msg, CAP,
           "verified%s%s; rebooting into bootloader after this reply",
           vr.is_signed ? " (signer trusted)" : " (unsigned)",
           store.is_tracker() ? " in LittleFS" : store.is_hybrid() ? " in flash+RAM" : "");
  return true;
}
#endif

#if defined(OTA_SD_STORE) || defined(OTA_QSPI_STORE) || defined(MOTA_TRACKER_SLOTS) || defined(MOTA_MANUAL_NOR)
static const size_t NRF52_APPLY_MSG_CAP = 96;

#ifdef MOTA_BOOT_SLOTS_SUPPORTED
extern "C" bool mesh_flash_nrf5x_program_word(uint32_t addr, uint32_t value);
extern "C" bool mesh_flash_nrf5x_flush_checked(void);

static mota_rollback_record_t read_rollback_page(uint32_t page) {
  mota_rollback_record_t record;
  const auto* flash = reinterpret_cast<const volatile uint8_t*>(page);
  auto* bytes = reinterpret_cast<uint8_t*>(&record);
  for (size_t i = 0; i < sizeof(record); ++i) bytes[i] = flash[i];
  return record;
}

static uint32_t dual_boot_page();

static uint32_t trial_page() {
  const uint32_t app_base = mota_nrf52_app_base();
  const uint32_t pages[] = {MOTA_ROLLBACK_EXPANDED_PAGE, MOTA_ROLLBACK_LEGACY_PAGE};
  uint32_t reconcile = 0;
  for (uint32_t page : pages) {
    const auto record = read_rollback_page(page);
    if (!mota_rollback_valid(&record, app_base, page)) continue;
    if (record.phase == MOTA_ROLLBACK_RUNNING) return page;
#ifdef COMPANION_RADIO_FULL
    if (record.magic == MOTA_SLOT_TRIAL_MAGIC &&
        page == dual_boot_page() &&
        (record.phase == MOTA_ROLLBACK_DONE || record.phase == MOTA_ROLLBACK_FAILED))
      reconcile = page;
#endif
  }
  return reconcile;
}

static uint32_t& running_trial_page() {
  static uint32_t page = trial_page();
  return page;
}

bool ota_nrf52_trial_pending() {
  const uint32_t page = running_trial_page();
  if (!page) return false;
  const auto* r = reinterpret_cast<const volatile mota_rollback_record_t*>(page);
  // Normal watchdog servicing resumes as soon as confirmation or rollback is
  // durable, even if catalog housekeeping needs to retry on a later boot.
  return mota_rollback_watchdog_wait(r->phase);
}

#ifdef COMPANION_RADIO_FULL
static bool confirm_slot_trial(uint32_t page, const mota_rollback_record_t& record,
                               bool local_services_ready);
#endif

void ota_nrf52_confirm_pending_trial() {
  // OTAFIX only starts a trial for an image that supplies this health hook.
  alignas(4) static const char marker[] = MOTA_ROLLBACK_APP_CAPABILITY;
  if (*reinterpret_cast<const volatile char*>(marker) != 'M') return;
#ifdef COMPANION_RADIO_FULL
#if defined(MOTA_X1_LFS_SLOTS) && !defined(MOTA_CUSTOM_LFS_SLOTS)
  alignas(4) static const char slot_marker[] = MOTA_X1_SLOT_TRIAL_APP;
#else
  alignas(4) static const char slot_marker[] = MOTA_SLOT_TRIAL_APP;
#endif
  if (*reinterpret_cast<const volatile char*>(slot_marker) != 'M') return;
#endif
  uint32_t& page = running_trial_page();
  if (!page) return;
  static const uint32_t first_healthy_loop = millis();
  if (millis() - first_healthy_loop < 5000u) return;
  const auto record = read_rollback_page(page);
  if (record.magic == MOTA_SLOT_TRIAL_MAGIC) {
#ifdef COMPANION_RADIO_FULL
    // Retry a transient filesystem error at most once per second.
    static uint32_t last_attempt;
    if (millis() - last_attempt < 1000) return;
    last_attempt = millis();
    if (confirm_slot_trial(page, record, companion_trial_services_ready())) page = 0;
#endif
    return;
  }
#ifdef COMPANION_RADIO_FULL
  if (!companion_trial_services_ready()) return;
#endif
  const uint32_t phase_addr = page + offsetof(mota_rollback_record_t, phase);
  if (mesh_flash_nrf5x_program_word(phase_addr, MOTA_ROLLBACK_DONE)) page = 0;
}

static bool bootloader_has_marker(const char* marker) {
  for (uint32_t addr = MOTA_NRF52_BL_START; addr + 8u <= MOTA_NRF52_BL_END; addr += 4u) {
    if (memcmp(reinterpret_cast<const void*>(addr), marker, 8u) == 0)
      return true;
  }
  return false;
}

static bool bootloader_supports_rollback() {
  return bootloader_has_marker(MOTA_ROLLBACK_CAPABILITY);
}

#ifdef MOTA_BOOT_SLOTS_SUPPORTED
// The primary internal filesystem holds this catalog across application swaps.
// Slot-capable bootloaders can also read this catalog while in DFU.
struct BootSlotCatalog {
  uint32_t magic;
  uint32_t base;
  uint32_t ceiling;
  OtaBootSlot slots[2];
  uint32_t crc;
};
static constexpr uint32_t SLOT_CATALOG_MAGIC = 0x3153424Du;  // MBS1
// A previous application must refuse a framed catalog before reusing
// the external staging area. Keep writing MBS1 for raw and tracker slots.
static constexpr uint32_t SLOT_FRAMED_MAGIC = 0x3253424Du;  // MBS2
bool ota_external_slot_deflate_supported() {
  return bootloader_has_marker("MC2EXTZ1") && bootloader_has_marker(MOTA_DUAL_BOOT_CAPABILITY);
}

static bool slot_catalog_format(const OtaBootSlot slots[2], uint32_t& magic) {
  magic = SLOT_CATALOG_MAGIC;
  for (unsigned i = 0; i < 2; ++i) {
    if (!slots[i].size) continue;
    if (!boot_slot_storage_valid(slots[i]) || uint8_t(slots[i].media) < 0x51 ||
        uint8_t(slots[i].media) > 0x58) return false;
    if (slots[i].media >> 8) magic = SLOT_FRAMED_MAGIC;
  }
  if (magic == SLOT_CATALOG_MAGIC) return true;
  for (unsigned i = 0; i < 2; ++i)
    if (slots[i].size && uint8_t(slots[i].media) > 0x54) return false;
  return ota_external_slot_deflate_supported();
}

static constexpr char SLOT_PATH[] = "/boot_slots";
template <typename T>
static uint32_t slot_record_crc(const T& c) {
  return mesh::storage::updateCRC32(UINT32_MAX, reinterpret_cast<const uint8_t*>(&c), offsetof(T, crc));
}

static bool slot_fs_ready() {
  // The base mount reports errors. InternalFileSystem::begin formats on a
  // mount failure, which must never happen as a side effect of status/backup.
  return static_cast<Adafruit_LittleFS&>(InternalFS).begin();
}

enum class CatalogRead { Ok, Unavailable, DifferentLayout };

#if defined(MOTA_X1_LFS_SLOTS) && !defined(MOTA_CUSTOM_LFS_SLOTS)
bool ota_x1_legacy_journal() {
#ifdef MESHCORE_DUAL_SETTINGS
  return true;  // 0xEC000 belongs to Meshtastic's node cache.
#endif
  // Some X1s have unrelated data at 0xEC000. Keep the expanded page for
  // erased, valid or interrupted records (magic is programmed last, 1 to 0).
  // Both images, the bank CRC and the lower page must still pass preflight.
  if (mota_nrf52_layout_stage_ceiling() != MOTA_NRF52_STAGE_CEILING_EXPANDED) return false;
  const auto word = read_rollback_page(MOTA_ROLLBACK_EXPANDED_PAGE).magic;
  return (word & MOTA_ROLLBACK_MAGIC) != MOTA_ROLLBACK_MAGIC &&
         (word & MOTA_SLOT_TRIAL_MAGIC) != MOTA_SLOT_TRIAL_MAGIC;
}
#endif

static uint32_t dual_boot_page() {
#ifdef MESHCORE_DUAL_SETTINGS
  return MOTA_ROLLBACK_LEGACY_PAGE;
#endif
#if defined(MOTA_X1_LFS_SLOTS) && !defined(MOTA_CUSTOM_LFS_SLOTS)
  if (ota_x1_legacy_journal()) return MOTA_ROLLBACK_LEGACY_PAGE;
#endif
  return mota_nrf52_layout_stage_ceiling() - MOTA_NRF52_FLASH_PAGE;
}

static bool dual_boot_journal_available(uint32_t page);
static bool write_slot_catalog(const OtaBootSlot slots[2], bool paired = false, uint32_t ceiling = 0);

static CatalogRead read_slot_catalog(OtaBootSlot slots[2], bool* paired = nullptr, bool migrate = false) {
  if (paired) *paired = false;
  bool present;
  if (!slots || !slot_fs_ready() || !mesh::filePresence(&InternalFS, SLOT_PATH, present))
    return CatalogRead::Unavailable;
  if (!present) {
    memset(slots, 0, 2 * sizeof(OtaBootSlot));
    return CatalogRead::Ok;
  }
  BootSlotCatalog c;
  uint32_t expected;
  File f(InternalFS);
  if (!f.open(SLOT_PATH, FILE_O_READ) || f.size() != sizeof(c) ||
      f.read(reinterpret_cast<uint8_t*>(&c), sizeof(c)) != sizeof(c) ||
      c.crc != slot_record_crc(c) || !slot_catalog_format(c.slots, expected))
    return CatalogRead::Unavailable;
#ifdef MESHCORE_DUAL_SETTINGS
  if (c.magic == 0x3353424Du && c.slots[0].size && c.slots[1].size &&
      bootloader_has_marker("MC2MTS01")) {
    if (paired) *paired = true;
  } else
#endif
  if (c.magic != expected) return CatalogRead::Unavailable;
  if (c.base != mota_nrf52_app_base()) return CatalogRead::DifferentLayout;
  if (c.ceiling != dual_boot_page() + MOTA_NRF52_FLASH_PAGE) {
    // Only explicit setup can move an ordinary catalog between journal
    // addresses. An active pair must always keep the lower page.
    if (!migrate || c.magic != expected || !mota_nrf52_stage_ceiling_valid(c.ceiling) ||
        !dual_boot_journal_available(c.ceiling - MOTA_NRF52_FLASH_PAGE))
      return CatalogRead::DifferentLayout;
  }
  memcpy(slots, c.slots, sizeof(c.slots));
  return CatalogRead::Ok;
}

bool ota_read_boot_slots(OtaBootSlot slots[2]) {
  return read_slot_catalog(slots) == CatalogRead::Ok;
}

bool ota_dual_boot_catalog_incompatible() {
  OtaBootSlot slots[2];
  return read_slot_catalog(slots) == CatalogRead::DifferentLayout;
}

bool ota_dual_boot_selection_pending() {
  const uint32_t page = dual_boot_page();
  if (page != MOTA_ROLLBACK_LEGACY_PAGE && page != MOTA_ROLLBACK_EXPANDED_PAGE) return false;
  const auto* words = reinterpret_cast<const volatile uint32_t*>(page);
  const uint32_t phase = words[offsetof(mota_rollback_record_t, phase)/4];
  if (phase != MOTA_SLOT_ARMED &&
      !(words[0] == MOTA_SLOT_TRIAL_MAGIC && phase != MOTA_SLOT_PROMOTED && phase != MOTA_ROLLBACK_FAILED))
    return false;
  const auto record = read_rollback_page(page);
  return mota_rollback_valid(&record, mota_nrf52_app_base(), page);
}

// This InternalFS intent is committed before touching the shared rollback
// page. It records both sides of the erase/program transition. The bootloader
// still sees only its normal sealed record with magic programmed last.
struct SlotJournalIntent {
  uint32_t base;
  uint32_t page;
  mota_rollback_record_t before;
  mota_rollback_record_t after;
  uint32_t crc;
};
static constexpr char SLOT_INTENT_PATH[] = "/boot_slot_txn";

static bool slot_journal_tail_erased(uint32_t page) {
  const auto* data = reinterpret_cast<const uint32_t*>(page);
  size_t first = sizeof(mota_rollback_record_t) / 4;
#ifdef MESHCORE_DUAL_SETTINGS
  const auto r = read_rollback_page(page);
  if (r.magic == MOTA_SETTINGS_SWAP_MAGIC && r.phase == MOTA_ROLLBACK_DONE &&
      mota_rollback_valid(&r, mota_nrf52_app_base(), page)) {
    for (unsigned step = 0; step < MOTA_SETTINGS_SWAP_STEPS; ++step)
      if (data[first++] != 0) return false;
  }
#endif
  for (size_t i = first; i < MOTA_NRF52_FLASH_PAGE / 4; ++i)
    if (data[i] != UINT32_MAX) return false;
  return true;
}

static bool slot_partial_write(const mota_rollback_record_t& observed, const mota_rollback_record_t& expected) {
  const auto* seen = reinterpret_cast<const uint8_t*>(&observed);
  const auto* base = reinterpret_cast<const uint8_t*>(&expected);
  for (size_t i = 0; i < sizeof(observed); ++i)
    if ((seen[i] & base[i]) != base[i]) return false;
  return true;
}

static bool dual_boot_journal_available(uint32_t page) {
  const uint32_t base = mota_nrf52_app_base();
  if ((page != MOTA_ROLLBACK_EXPANDED_PAGE && page != MOTA_ROLLBACK_LEGACY_PAGE) ||
      !slot_journal_tail_erased(page)) return false;
  const auto r = read_rollback_page(page);
  if (mota_rollback_valid(&r, base, page))
    return r.phase == MOTA_ROLLBACK_FAILED || (r.magic == MOTA_SLOT_TRIAL_MAGIC
        ? r.phase == MOTA_SLOT_PROMOTED : r.phase == MOTA_ROLLBACK_DONE);
  mota_rollback_record_t erased;
  memset(&erased, 0xFF, sizeof(erased));
  if (memcmp(&r, &erased, sizeof(r)) == 0) return true;
  SlotJournalIntent intent;
  File f(InternalFS);
  return slot_fs_ready() && f.open(SLOT_INTENT_PATH, FILE_O_READ) && f.size() == sizeof(intent) &&
      f.read(reinterpret_cast<uint8_t*>(&intent), sizeof(intent)) == sizeof(intent) &&
      intent.crc == slot_record_crc(intent) && intent.page == page && intent.base == base &&
      mota_rollback_valid(&intent.after, base, page) &&
      (intent.after.phase == MOTA_SLOT_ARMED || intent.after.phase == MOTA_ROLLBACK_DONE ||
       (intent.after.magic == MOTA_SLOT_TRIAL_MAGIC && intent.after.phase == MOTA_ROLLBACK_READY)) &&
      (slot_partial_write(r, intent.before) || slot_partial_write(r, intent.after));
}

static bool dual_boot_headroom(bool fresh) {
  SelfFwInfo self;
  const uint32_t base = mota_nrf52_app_base(), ceiling = mota_nrf52_layout_stage_ceiling();
  if (!mota_nrf52_layout_valid(base, ceiling)) return false;
  return (fresh ? ota_self_firmware(self) : ota_self_firmware_for_display(self)) && self.valid &&
      ota_bootloader_live_bank_preserves_scratch(base, self.image_len, dual_boot_page());
}

#ifdef MOTA_TRACKER_SLOTS
#ifdef MOTA_T1000_MANUAL_SLOTS
bool ota_t1000_slot_deflate_supported() {
  return ota_tracker_bootloader_ready() && bootloader_has_marker("MC2T1DZ1");
}
#endif
#ifdef MOTA_X1_LFS_SLOTS
bool ota_x1_slot_deflate_supported() {
#ifdef MOTA_CUSTOM_LFS_SLOTS
  return ota_tracker_bootloader_ready();
#else
  return ota_tracker_bootloader_ready() && bootloader_has_marker("MC2X1DZ1");
#endif
}
#endif
bool ota_tracker_bootloader_ready() {
#ifdef MESHCORE_DUAL_SETTINGS
  if (!bootloader_has_marker("MC2MTS01")) return false;
#endif
#if defined(MOTA_CUSTOM_LFS_SLOTS)
  const char* medium = "MC2LFSZ1";
#elif defined(MOTA_X1_LFS_SLOTS)
  const char* medium = "MC2SX1L1";
#else
  const char* medium = "MC2ST1E1";
#endif
  return bootloader_has_marker(medium) && bootloader_has_marker(MOTA_DUAL_BOOT_CAPABILITY);
}
#endif

static bool dual_boot_catalog_ready(OtaBootSlot slots[2]) {
#ifdef MOTA_TRACKER_SLOTS
  if (!ota_tracker_bootloader_ready()) return false;
#endif
  return bootloader_has_marker(MOTA_DUAL_BOOT_CAPABILITY) && !running_trial_page() &&
         dual_boot_headroom(false) && ota_read_boot_slots(slots);
}

bool ota_dual_boot_available() {
  OtaBootSlot slots[2];
  return dual_boot_catalog_ready(slots) && dual_boot_journal_available(dual_boot_page());
}

// A completed SD06 restore can leave a second, packed S140 over the
// switch journal. Only reclaim the selected page on explicit slot setup.
// Compare BOTH complete regions to the installed loader's pinned hashes.
// A leading magic word, page hash or the presence of a stack is insufficient.
bool ota_dual_boot_prepare_journal() {
  if (ota_dual_boot_available()) return true;
  OtaBootSlot slots[2];
  if (ota_dual_boot_catalog_incompatible() && bootloader_has_marker("MC2MTS01") &&
      !running_trial_page() && dual_boot_headroom(true) && dual_boot_journal_available(dual_boot_page()) &&
      read_slot_catalog(slots, nullptr, true) == CatalogRead::Ok)
    return write_slot_catalog(slots) && ota_dual_boot_available();
  const uint32_t base = mota_nrf52_app_base();
  const bool v7 = base == MOTA_NRF52_APP_BASE_S140_V7;
  if (!v7 && base != MOTA_NRF52_APP_BASE_S140_V6) return false;
  const uint32_t upper = MOTA_NRF52_APP_END - (v7 ? 26u : 25u) * MOTA_NRF52_FLASH_PAGE;
  const uint32_t page = dual_boot_page();
  if ((page != MOTA_ROLLBACK_LEGACY_PAGE && page != MOTA_ROLLBACK_EXPANDED_PAGE) ||
      page < upper || !dual_boot_catalog_ready(slots) || !dual_boot_headroom(true) ||
      !mesh_flash_nrf5x_flush_checked()) return false;
  const char* marker = v7 ? "MOTAFS01MOTAGP38MOTASD06" : "MOTAFS01MOTAGP37MOTASD06";
  const uint8_t* pins = nullptr;
  for (uint32_t addr = MOTA_NRF52_BL_START; addr + 88 <= MOTA_NRF52_BL_END; addr += 4) {
    const auto* bytes = reinterpret_cast<const uint8_t*>(addr);
    if (!memcmp(bytes, marker, 24)) {
      if (pins) return false;
      pins = bytes + 24;
    }
  }
  if (!pins) return false;
  uint8_t hash[32];
  Utils::sha256(hash, sizeof(hash), reinterpret_cast<const uint8_t*>(0x1000u), base - 0x1000u);
  if (memcmp(hash, pins, 32)) return false;
  Utils::sha256(hash, sizeof(hash), reinterpret_cast<const uint8_t*>(upper), MOTA_NRF52_APP_END - upper);
  if (memcmp(hash, pins + 32, 32) || !flash_nrf5x_erase(page)) return false;
  return ota_dual_boot_available();
}

uint32_t ota_dual_boot_inplace_limit() {
  // A populated, unowned page can predate slot support. Keep both DFU images
  // below it. A slot transaction, saved build or unreadable catalog takes priority.
  OtaBootSlot slots[2];
  bool intent;
  if (!dual_boot_catalog_ready(slots) || slots[0].size || slots[1].size ||
      !mesh::filePresence(&InternalFS, SLOT_INTENT_PATH, intent) || intent) return 0;
  const uint32_t page = dual_boot_page();
  if (slot_journal_tail_erased(page)) return 0;
  const auto record = read_rollback_page(page);
  if (record.magic == MOTA_SLOT_TRIAL_MAGIC || record.magic == MOTA_ROLLBACK_MAGIC) return 0;
  return page - mota_nrf52_app_base();
}

bool ota_dual_boot_live(uint32_t& size, uint8_t hash[32]) {
  SelfFwInfo self;
  const uint32_t base = mota_nrf52_app_base();
  if (!hash || !ota_self_firmware(self) || !self.valid ||
      base >= dual_boot_page() || self.image_len > dual_boot_page() - base) return false;
  size = self.image_len;
  Utils::sha256(hash, 32, reinterpret_cast<const uint8_t*>(base), size);
  return true;
}

bool ota_dual_boot_load(char slot, OtaBootSlot& out) {
  OtaBootSlot slots[2];
  if ((slot != 'A' && slot != 'B') || !ota_read_boot_slots(slots)) return false;
  out = slots[slot - 'A'];
  return true;
}

static bool write_slot_catalog(const OtaBootSlot slots[2], bool paired, uint32_t ceiling) {
  BootSlotCatalog c = {};
  if (!slot_catalog_format(slots, c.magic)) return false;
  if (paired) c.magic = 0x3353424Du;  // MBS3 travels with MeshCore settings.
  c.base = mota_nrf52_app_base();
  // OTAFIX derives the journal address from this ceiling. The reserved
  // external file size stays independent of the selected internal page.
  c.ceiling = ceiling ? ceiling : dual_boot_page() + MOTA_NRF52_FLASH_PAGE;
  for (unsigned i = 0; i < 2; ++i)
    if (slots[i].size > c.ceiling - MOTA_NRF52_FLASH_PAGE - c.base) return false;
  memcpy(c.slots, slots, sizeof(c.slots));
  c.crc = slot_record_crc(c);
  mesh::AtomicFileWriter writer(&InternalFS, SLOT_PATH);
  if (!writer || writer.write(reinterpret_cast<const uint8_t*>(&c), sizeof(c)) != sizeof(c) ||
      !writer.commit()) return false;
#ifdef MOTA_X1_LFS_SLOTS
  x1_boot_slot_saved(c.slots);
#endif
  return true;
}

bool ota_dual_boot_save(char slot, const OtaBootSlot& value) {
  OtaBootSlot slots[2];
  if ((slot != 'A' && slot != 'B') || !value.size || !value.offset ||
      !ota_dual_boot_available() || !ota_read_boot_slots(slots)) return false;
  slots[slot - 'A'] = value;
  return write_slot_catalog(slots);
}

bool ota_dual_boot_exchange(const OtaBootSlot expected[2]) {
  OtaBootSlot slots[2];
  if (!ota_read_boot_slots(slots) || memcmp(slots, expected, sizeof(slots))) return false;
  const OtaBootSlot reversed[] = {slots[1], slots[0]};
  return write_slot_catalog(reversed);
}

#ifdef MESHCORE_DUAL_SETTINGS
bool ota_paired_slots() {
  bool paired;
  OtaBootSlot slots[2];
  return read_slot_catalog(slots, &paired) == CatalogRead::Ok && paired;
}

static bool pair_storage_ready(bool reclaim);

bool ota_pair_supported() {
  return bootloader_has_marker("MC2MTS01") && !ota_paired_slots() && pair_storage_ready(false);
}

bool ota_unpair_slots(const uint8_t expected[8]) {
  // Explicit local removal of A and its private settings. B and the active
  // MeshCore settings are retained. Never touch an incomplete transaction.
  OtaBootSlot slots[2];
  bool paired;
  if (!ota_dual_boot_available() || !dual_boot_headroom(true) ||
      read_slot_catalog(slots, &paired) != CatalogRead::Ok || !paired ||
      memcmp(slots[0].sha256, expected, 4) || memcmp(slots[1].sha256, expected + 4, 4))
    return false;
  const uint32_t page = dual_boot_page();
  for (uint32_t p = 0xe2000; p < 0xed000; p += MOTA_NRF52_FLASH_PAGE)
    if (!flash_nrf5x_erase(p)) return false;
  if (!flash_nrf5x_erase(page)) return false;
  slots[0] = {};
  return write_slot_catalog(slots, false, mota_nrf52_layout_stage_ceiling());
}

static bool pair_storage_ready(bool reclaim) {
  // Reserve scratch, inactive settings and the alpha's warm-node ring.
  // A live, unrecognised filesystem must never be automatically adopted.
  const uint32_t first = 0xe2000, end = 0xed000;
  const auto* start = reinterpret_cast<const uint8_t*>(first);
  uint32_t i = 0;
  while (i < end - first && start[i] == 0xff) ++i;
  if (i == end - first) return true;
  // A previous ordinary switch can leave a completed upper journal. Retire
  // only this exact record, after the transfer and re-verification of B.
  const uint32_t previous = MOTA_ROLLBACK_EXPANDED_PAGE;
  if (i >= previous - first) {
    const auto r = read_rollback_page(previous);
    if (!mota_rollback_valid(&r, mota_nrf52_app_base(), previous) ||
        !dual_boot_journal_available(previous)) return false;
    return !reclaim || (flash_nrf5x_erase(previous) && dual_boot_journal_available(previous) &&
                        read_rollback_page(previous).magic == UINT32_MAX);
  }
#if defined(MOTA_X1_LFS_SLOTS) && !defined(MOTA_CUSTOM_LFS_SLOTS)
  // Exact redundant tail of a previously restored SD06 v7 stack.
  static const uint8_t duplicate[32] = {0x7b, 0x2a, 0xcf, 0x00, 0x0b, 0x37, 0x06, 0xc7, 0xd0, 0x85, 0xbc, 0x5e, 0xb1, 0x12, 0x3b, 0x06, 0x01, 0xe6, 0xc7, 0x21, 0xb6, 0x72, 0x7d, 0xd5, 0x4b, 0x16, 0x76, 0xb1, 0x2c, 0x01, 0x29, 0x52};
  uint8_t hash[32];
  Utils::sha256(hash, sizeof(hash), start, end - first);
  if (memcmp(hash, duplicate, 32)) return false;
  Utils::sha256(hash, sizeof(hash), reinterpret_cast<const uint8_t*>(0x1000u), 0x26000u);
  static const uint8_t stack[32] = {0x52, 0x10, 0x2c, 0x1f, 0x53, 0x00, 0x69, 0x39, 0x54, 0x31, 0xda, 0xb6, 0x26, 0xcf, 0x61, 0x83, 0x10, 0xdd, 0x54, 0xce, 0x57, 0x9b, 0x8b, 0xf2, 0x5a, 0xba, 0x19, 0x08, 0x52, 0x6a, 0xfd, 0x0b};
  if (memcmp(hash, stack, 32)) return false;
  if (!reclaim) return true;
  for (uint32_t p = first; p < end; p += MOTA_NRF52_FLASH_PAGE)
    if (!flash_nrf5x_erase(p)) return false;
  for (uint32_t j = 0; j < end - first; ++j)
    if (start[j] != 0xff) return false;
  return true;
#else
  return false;
#endif
}

bool ota_pair_slots(const OtaBootSlot& app) {
  OtaBootSlot slots[2];
  if (!ota_pair_supported() || !ota_dual_boot_available() || !ota_read_boot_slots(slots) ||
      !slots[1].size || !app.size || !app.offset || !pair_storage_ready(true)) return false;
  slots[0] = app;
  return write_slot_catalog(slots, true);
}
#endif

bool ota_slot_trial_supported() {
  return bootloader_has_marker(MOTA_SLOT_TRIAL_LOADER);
}

#ifdef COMPANION_RADIO_FULL
static bool matches_trial(const OtaBootSlot& previous, const OtaBootSlot& next,
                          const mota_rollback_record_t& r) {
  return previous.media == r.media && previous.offset == r.offset &&
         previous.size == r.previous_size && !memcmp(previous.sha256, r.previous_hash, 32) &&
         next.size == r.next_size && !memcmp(next.sha256, r.next_hash, 32);
}

static bool confirm_slot_trial(uint32_t page, const mota_rollback_record_t& r,
                               bool local_services_ready) {
  if (r.phase == MOTA_ROLLBACK_RUNNING && !local_services_ready) return false;
  OtaBootSlot slots[2];
  if (page != dual_boot_page() || !ota_read_boot_slots(slots)) return false;
  const bool original_order = matches_trial(slots[0], slots[1], r);
  const bool swapped = matches_trial(slots[1], slots[0], r);
  // The final flash write can commit even when its completion wasn't observed.
  // Recognize that promotion on the next loop so slots are usable immediately.
  if (r.phase == MOTA_SLOT_PROMOTED) return swapped;
  if (r.phase == MOTA_ROLLBACK_FAILED) {
    // A reset between catalog rename and health confirmation restores A using
    // the bootloader's pinned source. Put A's label back too. Other terminal
    // records may outlive later saves and must never rearrange those slots.
    return !swapped || ota_dual_boot_exchange(slots);
  }
  if (!original_order && !swapped) return false;
  const uint32_t addr = page + offsetof(mota_rollback_record_t, phase);
  if (r.phase == MOTA_ROLLBACK_RUNNING) {
    uint32_t size;
    uint8_t hash[32];
    if (!ota_dual_boot_live(size, hash) || size != r.next_size || memcmp(hash, r.next_hash, 32)) return false;
    // A permanently unwritable catalog must leave the trial watchdog armed.
    // A reset at either boundary can restore A independent of catalog order.
    if (original_order && !ota_dual_boot_exchange(slots)) return false;
    if (!mesh_flash_nrf5x_program_word(addr, MOTA_ROLLBACK_DONE)) return false;
  } else if (r.phase != MOTA_ROLLBACK_DONE || !swapped) return false;
  return mesh_flash_nrf5x_program_word(addr, MOTA_SLOT_PROMOTED);
}
#endif

static bool publish_slot_record(mota_rollback_record_t record) {
  const uint32_t page = dual_boot_page();
  if (!mota_rollback_valid(&record, mota_nrf52_app_base(), page)) return false;
  SlotJournalIntent intent = {mota_nrf52_app_base(), page, read_rollback_page(page), record, 0};
  intent.crc = slot_record_crc(intent);
  {
    mesh::AtomicFileWriter writer(&InternalFS, SLOT_INTENT_PATH);
    if (!writer || writer.write(reinterpret_cast<const uint8_t*>(&intent), sizeof(intent)) != sizeof(intent) ||
        !writer.commit()) return false;
  }
  // Publish magic last. An interrupted descriptor cannot start a partial switch.
  const uint32_t magic = record.magic;
  record.magic = UINT32_MAX;
#ifdef MESHCORE_DUAL_SETTINGS
  uint32_t progress[MOTA_SETTINGS_SWAP_STEPS];
  memset(progress, 0xff, sizeof(progress));
  if (flash_nrf5x_write(page + sizeof(record), progress, sizeof(progress)) != sizeof(progress)) return false;
#endif
  if (flash_nrf5x_write(page, &record, sizeof(record)) != static_cast<int>(sizeof(record)) ||
      !mesh_flash_nrf5x_flush_checked()) return false;
  const auto staged = read_rollback_page(page);
  if (memcmp(&staged, &record, sizeof(staged)) != 0 || !slot_journal_tail_erased(page)) return false;
  // A timeout can be reported after the word reached flash. Check the
  // complete published record before deciding whether the switch is armed.
  mesh_flash_nrf5x_program_word(page, magic);
  const auto published = read_rollback_page(page);
  if (memcmp(&published, &intent.after, sizeof(published))) return false;
  dual_boot_armed = record.phase == MOTA_SLOT_ARMED ||
      (magic == MOTA_SLOT_TRIAL_MAGIC && record.phase == MOTA_ROLLBACK_READY);
  InternalFS.remove(SLOT_INTENT_PATH);
  return true;
}

bool ota_slot_trial_arm(const OtaBootSlot expected[2]) {
  OtaBootSlot slots[2];
  uint32_t size;
  uint8_t hash[32];
  if (!ota_slot_trial_supported() || !ota_dual_boot_available() || !dual_boot_headroom(true) ||
      !ota_read_boot_slots(slots) ||
      memcmp(slots, expected, sizeof(slots)) || !ota_dual_boot_live(size, hash) ||
      size != slots[0].size || memcmp(hash, slots[0].sha256, 32) ||
      !slots[1].offset || !slots[1].size || !memcmp(hash, slots[1].sha256, 32)) return false;
  mota_rollback_record_t r = {};
  r.magic = MOTA_SLOT_TRIAL_MAGIC;
  r.media = slots[0].media;
  r.offset = slots[0].offset;
  r.previous_size = slots[0].size;
  r.next_size = slots[1].size;
  memcpy(r.previous_hash, slots[0].sha256, 32);
  memcpy(r.next_hash, slots[1].sha256, 32);
  r.crc32 = mota_rollback_crc(&r);
  r.phase = MOTA_ROLLBACK_READY;
  return publish_slot_record(r);
}

bool ota_dual_boot_arm(const OtaBootSlot& target, uint32_t live_size, const uint8_t live_hash[32]) {
  OtaBootSlot slots[2];
  if (!live_hash || !ota_dual_boot_available() || !dual_boot_headroom(true) || !ota_read_boot_slots(slots))
    return false;
  const bool target_a = memcmp(&slots[0], &target, sizeof(target)) == 0;
  if (!target_a && memcmp(&slots[1], &target, sizeof(target)) != 0) return false;
  const auto& current = slots[target_a ? 1 : 0];
  if (current.size != live_size || memcmp(current.sha256, live_hash, 32) != 0) return false;
  mota_rollback_record_t record = {};
  record.magic = MOTA_ROLLBACK_MAGIC;
#ifdef MESHCORE_DUAL_SETTINGS
  if (ota_paired_slots()) record.magic = MOTA_SETTINGS_SWAP_MAGIC;
#endif
  record.media = target.media;
  record.offset = target.offset;
  record.previous_size = target.size;
  record.next_size = live_size;
  memcpy(record.previous_hash, target.sha256, sizeof(record.previous_hash));
  memcpy(record.next_hash, live_hash, sizeof(record.next_hash));
  record.crc32 = mota_rollback_crc(&record);
  record.phase = MOTA_SLOT_ARMED;
  return publish_slot_record(record);
}

bool ota_dual_boot_next(char& next) {
  next = 0;
  OtaBootSlot slots[2];
  if (!dual_boot_catalog_ready(slots)) return false;
  const uint32_t page = dual_boot_page();
  if (dual_boot_journal_available(page)) return true;
  if (page != MOTA_ROLLBACK_LEGACY_PAGE && page != MOTA_ROLLBACK_EXPANDED_PAGE) return false;
  const auto r = read_rollback_page(page);
  if (r.phase != MOTA_SLOT_ARMED || !mota_rollback_valid(&r, mota_nrf52_app_base(), page) ||
      !slot_journal_tail_erased(page)) return false;
  for (unsigned i = 0; i < 2; ++i) {
    const auto& target = slots[i];
    const auto& current = slots[1 - i];
    if (target.media == r.media && target.offset == r.offset && target.size == r.previous_size &&
        !memcmp(target.sha256, r.previous_hash, 32) && current.size == r.next_size &&
        !memcmp(current.sha256, r.next_hash, 32)) {
      next = char('A' + i);
      return true;
    }
  }
  return false;
}

bool ota_dual_boot_set_next(char slot, uint32_t live_size, const uint8_t live_hash[32]) {
  char next;
  OtaBootSlot target;
  if (!live_hash || !ota_dual_boot_next(next) || !ota_dual_boot_load(slot, target) || !target.size ||
      !dual_boot_headroom(true)) return false;
  const bool current = target.size == live_size && !memcmp(target.sha256, live_hash, 32);
  if (!next) return current || ota_dual_boot_arm(target, live_size, live_hash);
  auto record = read_rollback_page(dual_boot_page());
  if (record.next_size != live_size || memcmp(record.next_hash, live_hash, 32)) return false;
  if (next == slot) return true;
  if (!current) return false;
  // Cancel by publishing a terminal record with magic last. A torn multi-bit
  // phase write on a still-valid ARMED record could otherwise look like COPYING.
  record.phase = MOTA_ROLLBACK_DONE;
#ifdef MESHCORE_DUAL_SETTINGS
  record.magic = MOTA_ROLLBACK_MAGIC;  // Cancelled before the first copy.
  record.crc32 = mota_rollback_crc(&record);
#endif
  return publish_slot_record(record);
}
#endif

template <typename Store>
static bool prepare_rollback(Store& store, const MotaManifest& manifest, SelfFwInfo& self,
                             uint8_t medium, uint32_t workspace_used, bool capable, bool& prepared) {
  if (ota_nrf52_trial_pending()) return false;
  if (!capable) return true;
  if (!self.valid && !ota_self_firmware(self)) return true;
  const uint32_t app_base = mota_nrf52_app_base();
  const uint32_t ceiling = mota_nrf52_layout_stage_ceiling();
  const uint32_t page = ceiling - MOTA_NRF52_FLASH_PAGE;
  if (!self.valid || app_base >= page || self.image_len > page - app_base ||
      workspace_used > page - app_base) return true;
  const auto previous = read_rollback_page(page);
  if (mota_rollback_valid(&previous, app_base, page)) {
    if (previous.magic == MOTA_SLOT_TRIAL_MAGIC) {
      if (!mota_slot_trial_terminal(&previous)) return false;
    } else if (previous.phase != MOTA_ROLLBACK_READY && previous.phase != MOTA_ROLLBACK_DONE &&
               previous.phase != MOTA_ROLLBACK_FAILED) return false;
  } else {
#if defined(OTA_RAK_AUTO_STORE) && defined(OTA_RAK15002_SD_STORE)
    // External staging owns the expanded journal page after the image and
    // rewrite workspace checks above. A previous internal staging session
    // can leave bytes here. The legacy page can still contain live data.
    static_assert(MOTA_ROLLBACK_EXPANDED_PAGE >= MOTA_NRF52_BOOT_SCRATCH_END,
                  "rollback journal must be outside bootloader scratch");
    static_assert(MOTA_ROLLBACK_EXPANDED_PAGE + MOTA_NRF52_FLASH_PAGE ==
                      MOTA_NRF52_STAGE_CEILING_EXPANDED,
                  "rollback journal must stay below the internal filesystem");
    if (page != MOTA_ROLLBACK_EXPANDED_PAGE)
#endif
    {
      const auto* words = reinterpret_cast<const uint32_t*>(page);
      for (uint32_t i = 0; i < MOTA_NRF52_FLASH_PAGE / sizeof(*words); ++i) {
        if (words[i] != UINT32_MAX) return true;
      }
    }
  }

  mota_rollback_record_t record = {};
  const auto* image = reinterpret_cast<const uint8_t*>(app_base);
  record.magic = MOTA_ROLLBACK_MAGIC;
  record.media = medium;
  record.previous_size = self.image_len;
  record.next_size = manifest.image_size;
  record.phase = MOTA_ROLLBACK_READY;
  Utils::sha256(record.previous_hash, sizeof(record.previous_hash), image, self.image_len);
  memcpy(record.next_hash, manifest.image_hash, sizeof(record.next_hash));
  if (!store.saveRollback(image, self.image_len, record.offset)) return false;
  record.crc32 = mota_rollback_crc(&record);
  if (flash_nrf5x_write(page, &record, sizeof(record)) != static_cast<int>(sizeof(record)) ||
      !mesh_flash_nrf5x_flush_checked()) return false;
  const auto saved = read_rollback_page(page);
  prepared = memcmp(&saved, &record, sizeof(record)) == 0;
  return prepared;
}
#endif

#if defined(OTA_SD_STORE)
static bool external_application_approve(OtaStoreSdNrf52& store,
                                         const uint8_t container_hash[32]) {
  return store.approve_for_bootloader(nullptr, container_hash);
}
#endif

#if defined(OTA_QSPI_STORE)
static bool external_application_approve(OtaStoreQspiNrf52& store,
                                         const uint8_t[32]) {
  return store.approve_for_bootloader();
}
#endif

template <typename Store>
static bool ota_apply_mota_nrf52_external(Store& store, const SignerAllowlist& allow,
                                          uint8_t storage_flag, const char* storage_name,
                                          bool require_trusted_signature, uint8_t medium,
                                          ApplyState& st, char* msg) {
  st = ApplyState();
  uint8_t hdr[8], manifest[MOTA_MFL];
  uint32_t total = store.staged_size();
  if (total < 8 + MOTA_MFL + 5 || !store.read(0, hdr, sizeof(hdr)) ||
      memcmp(hdr, MOTA_MAGIC, 4) != 0 || rd_u32le(hdr + 4) != total ||
      !store.read(8, manifest, sizeof(manifest))) {
    snprintf(msg, NRF52_APPLY_MSG_CAP, "%s container parse failed", storage_name);
    return false;
  }
  MotaManifest m;
  if (!mota_parse_manifest(manifest, sizeof(manifest), m)) {
    snprintf(msg, NRF52_APPLY_MSG_CAP, "%s manifest parse failed", storage_name);
    return false;
  }
  if (m.is_bootloader()) {
    strcpy(msg, "use explicit ota bootloader install");
    return false;
  }
  const bool full = m.is_full() && m.codec_id == CODEC_FULL &&
                    m.payload_size == m.image_size;
  const bool delta = !m.is_full() && mota_nrf52_delta_codec(m.codec_id);
  if (!full && !delta) {
    snprintf(msg, NRF52_APPLY_MSG_CAP,
             "nRF52 %s bootloader accepts full or in-place delta only", storage_name);
    return false;
  }
  const uint32_t app_base = mota_nrf52_app_base();
  const uint32_t app_ceiling = mota_nrf52_application_ceiling();
  if (m.image_size == 0 || app_base >= app_ceiling ||
      m.image_size > app_ceiling - app_base) {
    strcpy(msg, "image exceeds nRF52 application region");
    return false;
  }
  st.image_size = m.image_size;
  memcpy(st.image_hash, m.image_hash, sizeof(st.image_hash));
  st.manifest_ok = true;

  OtaBlCaps bl = ota_bootloader_app_caps();
  if (!bl.present || !(bl.storage_flags & storage_flag)) {
    snprintf(msg, NRF52_APPLY_MSG_CAP,
             "this bootloader has no %s OTA support - update the bootloader first", storage_name);
    return false;
  }
  if (bl.apply_abi < m.format_ver || !(bl.codec_mask & (1u << m.codec_id))) {
    snprintf(msg, NRF52_APPLY_MSG_CAP,
             "bootloader cannot apply this %s update (abi=%u codecs=0x%x; need fmt=%u codec=%u)",
             storage_name, bl.apply_abi, bl.codec_mask, m.format_ver, m.codec_id);
    return false;
  }

  // Require the streamed manifest to remain byte-identical to the local copy
  // parsed above. The verifier also computes the normalized full-container
  // digest during that same integrity/authentication pass for removable SD.
  VerifyResult vr = ota_verify(static_cast<const OtaStore&>(store), allow, manifest);
  st.sig_ok = vr.sig_ok;
  st.trusted = vr.trusted;
  if (!vr.root_ok || !vr.payload_ok || !vr.image_ok || !vr.container_hash_ok) {
    snprintf(msg, NRF52_APPLY_MSG_CAP,
             "payload hash mismatch (incomplete or corrupt %s .mota)", storage_name);
    return false;
  }
  (void)require_trusted_signature;

  SelfFwInfo fi;
  uint32_t workspace_used = m.image_size;
  if (delta) {
    if (!ota_self_firmware(fi) || !fi.valid) {
      strcpy(msg, "cannot read running firmware (no EndF)");
      return false;
    }
    if (!m.base_hash || memcmp(m.base_hash, fi.body_hash, 8) != 0) {
      strcpy(msg, "not built for the running firmware (base mismatch)");
      return false;
    }
  }
  st.slot_ok = true;
  if (vr.is_signed) {
    if (!vr.sig_ok)  { strcpy(msg, "bad signature"); return false; }
    if (!vr.trusted) { strcpy(msg, "untrusted signer (pubkey not in allowlist)"); return false; }
  }
  if (delta) {
    const uint64_t payload_off64 = 8u + MOTA_MFL + (uint64_t)m.block_count * 4u;
    uint8_t patch_header[32]; // fixed byte + five detools varints (at most 26 bytes for uint32)
    uint32_t header_len = m.payload_size < sizeof(patch_header) ? m.payload_size : sizeof(patch_header);
    InplacePatchDims d;
    if (payload_off64 > UINT32_MAX || payload_off64 + m.payload_size + 5u != total ||
        !store.read((uint32_t)payload_off64, patch_header, header_len) ||
        !parse_inplace_patch_dims(patch_header, header_len, d)) {
      strcpy(msg, "bad in-place patch header");
      return false;
    }
    if (!mota_nrf52_external_patch_geometry_valid(
            d.memory, d.segment, d.shift, d.from, d.to,
            app_ceiling - app_base, fi.image_len, m.image_size)) {
      strcpy(msg, "invalid in-place patch geometry");
      return false;
    }
    if (d.shift + d.from > workspace_used) workspace_used = d.shift + d.from;
  }
  bool rollback_prepared = false;
#if defined(ENABLE_OTA) && !defined(OTA_SEEDER_ONLY)
  const bool rollback_capable = bootloader_supports_rollback();
  if (!prepare_rollback(store, m, fi, medium, workspace_used, rollback_capable, rollback_prepared)) {
    strcpy(msg, "could not save rollback image; update canceled");
    return false;
  }
#if defined(OTA_RAK_AUTO_STORE) && defined(OTA_RAK15002_SD_STORE)
  if (rollback_capable && !rollback_prepared) {
    strcpy(msg, "rollback journal unavailable; use a smaller in-place workspace or USB DFU");
    return false;
  }
#endif
#endif
  if (!external_application_approve(store, vr.container_hash)) {
    snprintf(msg, NRF52_APPLY_MSG_CAP, "%s handoff failed: %s", storage_name,
             store.last_error());
    return false;
  }
  snprintf(msg, NRF52_APPLY_MSG_CAP,
           "verified%s %s on %s; rollback %s; rebooting into bootloader",
           vr.is_signed ? " (signer trusted)" : " (unsigned)", full ? "full" : "delta",
           storage_name, rollback_prepared ? "ready" : "unavailable");
  return true;
}
#endif

#if defined(OTA_SD_BOOTLOADER_UPDATE) || defined(OTA_QSPI_BOOTLOADER_UPDATE) || \
    defined(OTA_INTERNAL_BOOTLOADER_UPDATE)
static uint16_t ota_runtime_softdevice_fwid() {
  // Nordic's SoftDevice information structure lives at MBR(0x1000) + 0x2000;
  // FWID is the little-endian uint16 at +0x0C.
  return *(const volatile uint16_t*)(uintptr_t)0x0000300Cu;
}

static const char* ota_bootloader_continuity_error(OtaBootloaderContinuityGate gate) {
  switch (gate) {
    case OTA_BOOT_CONTINUITY_CANDIDATE_MISSING: return "candidate lacks boot continuity metadata";
    case OTA_BOOT_CONTINUITY_OUTER_VERSION: return "candidate embedded/package version mismatch";
    case OTA_BOOT_CONTINUITY_PLATFORM: return "candidate SoftDevice/application layout mismatch";
    case OTA_BOOT_CONTINUITY_INSTALLED_PLATFORM: return "installed boot continuity metadata mismatch";
    case OTA_BOOT_CONTINUITY_NOT_NEWER: return "candidate bootloader is not newer";
    default: return "boot continuity mismatch";
  }
}

#if defined(MESHCORE_RAW_BOOT_STAGE_ENABLED)
static bool ota_installed_raw_boot_support(OtaRawBootLayout layout) {
  return ota_raw_boot_stage_supported(
      reinterpret_cast<const uint8_t*>(OTA_BOOT_IMAGE_START), OTA_BOOT_IMAGE_SIZE, layout);
}

static bool ota_raw_boot_scratch_ready(OtaRawBootLayout layout, const SelfFwInfo& self) {
  const uint32_t base = mota_nrf52_app_base();
  return self.valid && ota_raw_boot_layout_fits(
             layout, base, self.image_len, mota_nrf52_layout_stage_ceiling()) &&
         ota_bootloader_live_bank_preserves_scratch(base, self.image_len, ota_raw_boot_start(layout)) &&
         !ota_raw_boot_rollback_busy(base);
}
#endif

#if defined(OTA_SD_BOOTLOADER_UPDATE)
static bool external_bootloader_approve(OtaStoreSdNrf52& store,
                                        const uint8_t image_hash[32],
                                        const uint8_t container_hash[32]) {
  return store.approve_for_bootloader(image_hash, container_hash);
}
#endif

#if defined(OTA_QSPI_BOOTLOADER_UPDATE)
static bool external_bootloader_approve(OtaStoreQspiNrf52& store,
                                        const uint8_t image_hash[32],
                                        const uint8_t container_hash[32]) {
  (void)image_hash;
  (void)container_hash;
  return store.approve_for_bootloader();
}
#endif

template <typename Store>
static bool ota_prepare_bootloader_update_external(Store& store,
                                                    const SignerAllowlist& allow,
                                                    const OtaBootloaderIdentity& installed,
                                                    const uint8_t actual_mid[4],
                                                    const uint8_t operator_mid[4],
                                                    const uint8_t operator_hash8[8],
                                                    const char* storage_name,
                                                    ApplyState& st, char* msg) {
  static const size_t CAP = 96;
  st = ApplyState();
#if defined(MESHCORE_RAW_BOOT_STAGE_ENABLED)
  g_nrf52_raw_boot_source = 0;
#endif
  SelfFwInfo fi;
  if (!ota_self_firmware(fi) ||
      !ota_bootloader_scratch_headroom_valid(
          fi.valid, mota_nrf52_app_base(), fi.image_len, OTA_BOOT_SCRATCH_START) ||
      !ota_bootloader_live_bank_preserves_scratch(
          mota_nrf52_app_base(), fi.image_len, OTA_BOOT_SCRATCH_START)) {
    strcpy(msg, "running firmware/settings do not preserve E0000 scratch");
    return false;
  }
  const uint32_t total = store.staged_size();
  uint8_t hdr[8], manifest[MOTA_MFL];
  if (total < 8u + MOTA_MFL + 5u || !store.read(0, hdr, sizeof(hdr)) ||
      memcmp(hdr, MOTA_MAGIC, sizeof(MOTA_MAGIC)) != 0 || rd_u32le(hdr + 4) != total ||
      !store.read(8, manifest, sizeof(manifest))) {
    snprintf(msg, CAP, "%s bootloader container parse failed", storage_name); return false;
  }
  MotaManifest m;
  if (!mota_parse_manifest(manifest, sizeof(manifest), m)) {
    strcpy(msg, "not a valid v3 bootloader package"); return false;
  }
  // When signed, authenticate this exact local manifest copy before any
  // removable-media reread. The streaming verifier below requires byte identity
  // with it, and the SD approval token copies its image_hash.
  if (m.is_signed()) {
    mesh::Identity authenticated_signer(m.signer_pubkey);
    if (!authenticated_signer.verify(
            m.signature, m.manifest_start, (int)m.signed_len)) {
      strcpy(msg, "bootloader package signature invalid"); return false;
    }
    if (!ota_signer_trusted_for_manifest(m, allow)) {
      strcpy(msg, "bootloader signer is not in the trusted allowlist"); return false;
    }
  }
  switch (ota_bootloader_confirmation_gate(m, installed, actual_mid, operator_mid,
                                            operator_hash8)) {
    case OTA_BOOT_CONFIRM_OK: break;
    case OTA_BOOT_CONFIRM_NOT_BOOT_PACKAGE: strcpy(msg, "not a bootloader package"); return false;
    case OTA_BOOT_CONFIRM_GEOMETRY: strcpy(msg, "bootloader package geometry mismatch"); return false;
    case OTA_BOOT_CONFIRM_LOCAL_IDENTITY: strcpy(msg, "installed bootloader identity is invalid"); return false;
    case OTA_BOOT_CONFIRM_TARGET: strcpy(msg, "bootloader board ID mismatch"); return false;
    case OTA_BOOT_CONFIRM_HW_ID: strcpy(msg, "bootloader signed hw_id mismatch"); return false;
    case OTA_BOOT_CONFIRM_MID: strcpy(msg, "bootloader MID confirmation mismatch"); return false;
    case OTA_BOOT_CONFIRM_IMAGE_HASH: strcpy(msg, "bootloader image-hash confirmation mismatch"); return false;
  }

  const OtaBlCaps current_caps = ota_bootloader_update_caps();
  if (!ota_bootloader_self_update_caps_valid(current_caps)) {
    snprintf(msg, CAP, "installed bootloader cannot safely self-update from %s", storage_name);
    return false;
  }

  const uint64_t payload_off64 = 8u + MOTA_MFL + (uint64_t)m.block_count * 4u;
  if (payload_off64 > UINT32_MAX || payload_off64 + OTA_BOOT_IMAGE_SIZE + 5u != total) {
    strcpy(msg, "bootloader container layout mismatch"); return false;
  }
  const uint32_t payload_off = (uint32_t)payload_off64;

  VerifyResult vr = ota_verify(
      static_cast<const OtaStore&>(store), allow, manifest);
  st.manifest_ok = vr.parsed;
  st.sig_ok = vr.sig_ok;
  st.trusted = vr.trusted;
  st.image_size = m.image_size;
  memcpy(st.image_hash, m.image_hash, sizeof(st.image_hash));
  if (!vr.integrity_ok() || !vr.container_hash_ok || (vr.is_signed && !vr.trusted)) {
    if (!vr.root_ok || !vr.payload_ok || !vr.image_ok || !vr.container_hash_ok)
      strcpy(msg, "bootloader payload hash mismatch");
    else if (!vr.sig_ok)
      strcpy(msg, "bootloader package signature invalid");
    else
      strcpy(msg, "bootloader signer is not in the trusted allowlist");
    return false;
  }

  uint8_t vectors[8];
  if (!store.read(payload_off, vectors, sizeof(vectors)) || !ota_bootloader_vector_sane(vectors)) {
    strcpy(msg, "bootloader vector table is invalid"); return false;
  }
  OtaBootloaderIdentity candidate;
  OtaBootloaderCapsMarker candidate_caps;
  if (!ota_bootloader_external_image_metadata(
          store, payload_off, ota_bootloader_update_storage_flags(),
          candidate, candidate_caps,
#if defined(OTA_TOWER_AUTO_STORE)
          current_caps.optional_app_storage
#else
          0
#endif
          ) ||
      !ota_bootloader_update_identity_matches(installed, candidate, m)) {
    strcpy(msg, "candidate bootloader identity/capability/CRC mismatch"); return false;
  }
#if defined(OTA_TOWER_AUTO_STORE)
  if (current_caps.optional_app_storage && ota_boot_rd32(vectors) > MOTA_NRF52_HYBRID_RAM_START) {
    strcpy(msg, "candidate must retain the combined bootloader RAM arena"); return false;
  }
#endif
  const OtaBootloaderContinuityGate continuity = ota_bootloader_continuity_gate(
      installed, candidate, m.fw_version, OTA_BOOT_CONTINUITY_FAMILY,
      ota_runtime_softdevice_fwid(), mota_nrf52_app_base(),
      OTA_BOOT_CONTINUITY_LAYOUT_ABI);
  if (continuity != OTA_BOOT_CONTINUITY_OK) {
    strncpy(msg, ota_bootloader_continuity_error(continuity), CAP);
    msg[CAP - 1] = 0;
    return false;
  }
#if defined(MESHCORE_RAW_BOOT_STAGE_ENABLED)
  constexpr auto layout = OtaRawBootLayout::ExternalScratch;
  if (ota_installed_raw_boot_support(layout)) {
    if (!ota_raw_boot_scratch_ready(layout, fi)) {
      strcpy(msg, "raw bootloader scratch unavailable or rollback active"); return false;
    }
    auto* page = static_cast<uint8_t*>(malloc(MOTA_NRF52_FLASH_PAGE));
    if (!page) { strcpy(msg, "not enough RAM to stage the raw bootloader"); return false; }
    const bool ready = ota_stage_raw_bootloader(
        layout, total, payload_off, m.fw_version, candidate.board_id, st.image_hash, page,
        [&store](uint32_t off, uint8_t* dest, uint32_t size) { return store.read(off, dest, size); },
        [](uint32_t idx, const uint8_t* bytes) {
          return ota_write_raw_boot_page(OtaRawBootLayout::ExternalScratch, idx, bytes);
        },
        [](const uint8_t* hash) { return ota_verify_raw_boot_image(OtaRawBootLayout::ExternalScratch, hash); });
    free(page);
    if (!ready) { strcpy(msg, "raw bootloader staging failed; update not armed"); return false; }
    g_nrf52_raw_boot_source = static_cast<uint8_t>(layout);
    st.slot_ok = true;
    strcpy(msg, "trusted bootloader prepared in raw staging; rebooting after this reply");
    return true;
  }
#endif
  st.slot_ok = true;
  if (!external_bootloader_approve(store, m.image_hash, vr.container_hash)) {
    snprintf(msg, CAP, "%s bootloader handoff failed: %s", storage_name, store.last_error());
    return false;
  }
  strcpy(msg, "trusted bootloader verified and armed; rebooting after this reply");
  return true;
}
#endif

#if defined(OTA_SD_STORE)
bool ota_apply_mota_nrf52(OtaStoreSdNrf52& store, const SignerAllowlist& allow,
                          ApplyState& st, char* msg) {
#if defined(OTA_TOWER_AUTO_STORE) || defined(OTA_RAK_AUTO_STORE)
  g_nrf52_apply_store = nullptr;
#endif
#if defined(OTA_RAK15002_SD_STORE)
  OtaBootloaderIdentity rak_identity;
  const OtaBlCaps rak_caps = ota_bootloader_app_caps();
  if (rak_caps.optional_sd_app_storage != OTA_BL_STORAGE_SD ||
      !ota_installed_bootloader_identity(rak_identity) || !rak_identity.crc_ok ||
      (strcmp(rak_identity.device_name, "4631_DFU") != 0 &&
       strcmp(rak_identity.device_name, "4631_AUTO_DFU") != 0)) {
    st = ApplyState();
    strcpy(msg, "RAK SD application OTA requires the matching all-in-one OTAFIX bootloader");
    return false;
  }
#endif
#if defined(OTA_SD_BOOTLOADER_UPDATE)
  OtaBootloaderIdentity installed;
  if (!ota_installed_bootloader_identity(installed) ||
      !ota_bootloader_sd_retained_auth_ready(
          installed, OTA_BOOT_CONTINUITY_FAMILY,
          ota_runtime_softdevice_fwid(), mota_nrf52_app_base(),
          OTA_BOOT_CONTINUITY_LAYOUT_ABI)) {
    st = ApplyState();
    strcpy(msg, "SD application OTA requires the BLM2 retained-auth bootloader");
    return false;
  }
#endif
  if (!ota_apply_mota_nrf52_external(store, allow, OTA_BL_STORAGE_SD, "SD", true,
                                      GPREGRET2_OTA_STAGE_SD, st, msg))
    return false;
#if defined(OTA_RAK15002_SD_STORE) && defined(OTA_RAK_AUTO_STORE)
  g_nrf52_external_handoff = GPREGRET2_OTA_STAGE_SD;
#endif
  return true;
}

#if defined(OTA_SD_BOOTLOADER_UPDATE)
bool ota_prepare_bootloader_update_nrf52(OtaStoreSdNrf52& store,
                                         const SignerAllowlist& allow,
                                         const OtaBootloaderIdentity& installed,
                                         const uint8_t actual_mid[4],
                                         const uint8_t operator_mid[4],
                                         const uint8_t operator_hash8[8],
                                         ApplyState& st, char* msg) {
#if defined(OTA_TOWER_AUTO_STORE)
  g_nrf52_apply_store = nullptr;
#endif
  if (!ota_bootloader_sd_retained_auth_ready(
          installed, OTA_BOOT_CONTINUITY_FAMILY,
          ota_runtime_softdevice_fwid(), mota_nrf52_app_base(),
          OTA_BOOT_CONTINUITY_LAYOUT_ABI)) {
    st = ApplyState();
    strcpy(msg, "SD bootloader OTA requires a locally installed BLM2 retained-auth bootloader");
    return false;
  }
  return ota_prepare_bootloader_update_external(
      store, allow, installed, actual_mid, operator_mid, operator_hash8, "SD", st, msg);
}
#endif
#endif

#if defined(OTA_QSPI_STORE)
bool ota_apply_mota_nrf52(OtaStoreQspiNrf52& store, const SignerAllowlist& allow,
                          ApplyState& st, char* msg) {
#if defined(OTA_RAK_AUTO_STORE)
  g_nrf52_apply_store = nullptr;
#endif
  g_nrf52_external_handoff = GPREGRET2_OTA_STAGE_QSPI;
#if defined(OTA_RAK_AUTO_STORE)
  if (OtaStoreQspiNrf52::headerW25Detected()) {
    g_nrf52_external_handoff = GPREGRET2_OTA_STAGE_HEADER_W25;
  }
#endif
#if defined(OTA_RAK_AUTO_STORE) && !defined(RAK_3401)
  if (store.jedec_id() == 0xC84015UL) {
    OtaBootloaderIdentity identity;
    if (ota_installed_bootloader_identity(identity) && identity.crc_ok &&
        strcmp(identity.device_name, "4631_AUTO_DFU") == 0) {
      g_nrf52_external_handoff = GPREGRET2_OTA_STAGE_RAK15001;
    }
  }
#endif
  return ota_apply_mota_nrf52_external(store, allow, OTA_BL_STORAGE_QSPI, "QSPI", false,
                                      g_nrf52_external_handoff, st, msg);
}

#if defined(OTA_QSPI_BOOTLOADER_UPDATE)
bool ota_prepare_bootloader_update_nrf52(OtaStoreQspiNrf52& store,
                                         const SignerAllowlist& allow,
                                         const OtaBootloaderIdentity& installed,
                                         const uint8_t actual_mid[4],
                                         const uint8_t operator_mid[4],
                                         const uint8_t operator_hash8[8],
                                         ApplyState& st, char* msg) {
  return ota_prepare_bootloader_update_external(
      store, allow, installed, actual_mid, operator_mid, operator_hash8, "QSPI", st, msg);
}
#endif
#endif

#if defined(OTA_INTERNAL_BOOTLOADER_UPDATE) && defined(OTA_FLASH_STORE)
bool ota_prepare_bootloader_update_nrf52(OtaStoreFlashNrf52& store,
                                         const SignerAllowlist& allow,
                                         const OtaBootloaderIdentity& installed,
                                         const uint8_t actual_mid[4],
                                         const uint8_t operator_mid[4],
                                         const uint8_t operator_hash8[8],
                                         ApplyState& st, char* msg) {
  static const size_t CAP = 96;
  st = ApplyState();
#if defined(MESHCORE_RAW_BOOT_STAGE_ENABLED)
  g_nrf52_raw_boot_source = 0;
#endif
  const uint32_t total = store.staged_size();
  const uint8_t* container = store.data();
  MotaManifest m;
  if (!container || total < 8u + MOTA_MFL + 5u || !mota_parse(container, total, m)) {
    strcpy(msg, "internal bootloader container parse failed"); return false;
  }
  switch (ota_bootloader_confirmation_gate(m, installed, actual_mid, operator_mid,
                                            operator_hash8)) {
    case OTA_BOOT_CONFIRM_OK: break;
    case OTA_BOOT_CONFIRM_NOT_BOOT_PACKAGE: strcpy(msg, "not a bootloader package"); return false;
    case OTA_BOOT_CONFIRM_GEOMETRY: strcpy(msg, "bootloader package geometry mismatch"); return false;
    case OTA_BOOT_CONFIRM_LOCAL_IDENTITY: strcpy(msg, "installed bootloader identity is invalid"); return false;
    case OTA_BOOT_CONFIRM_TARGET: strcpy(msg, "bootloader target identity mismatch"); return false;
    case OTA_BOOT_CONFIRM_HW_ID: strcpy(msg, "bootloader signed hw_id mismatch"); return false;
    case OTA_BOOT_CONFIRM_MID: strcpy(msg, "bootloader MID confirmation mismatch"); return false;
    case OTA_BOOT_CONFIRM_IMAGE_HASH: strcpy(msg, "bootloader image-hash confirmation mismatch"); return false;
  }

  const OtaBlCaps current_caps = ota_bootloader_update_caps();
  if (!ota_bootloader_self_update_caps_valid(current_caps)) {
    strcpy(msg, "installed bootloader cannot safely self-update from internal flash"); return false;
  }

  const uint64_t payload_off64 = 8u + MOTA_MFL + (uint64_t)m.block_count * 4u;
  SelfFwInfo fi;
  uint32_t expected_start;
  const uint32_t app_base = mota_nrf52_app_base();
  if (payload_off64 > UINT32_MAX || payload_off64 + OTA_BOOT_IMAGE_SIZE + 5u != total ||
      !ota_self_firmware(fi) || !fi.valid || fi.image_len > UINT32_MAX - app_base ||
      !mota_nrf52_shared_boot_stage_plan(
          total, app_base, true, app_base + fi.image_len, expected_start) ||
      store.write_start() != expected_start) {
    strcpy(msg, "internal bootloader container placement mismatch"); return false;
  }
  const uint32_t payload_off = (uint32_t)payload_off64;

  VerifyResult vr = ota_verify(container, total, allow);
  st.manifest_ok = vr.parsed;
  st.sig_ok = vr.sig_ok;
  st.trusted = vr.trusted;
  st.image_size = m.image_size;
  memcpy(st.image_hash, m.image_hash, sizeof(st.image_hash));
  if (!vr.integrity_ok() || (vr.is_signed && !vr.trusted)) {
    if (!vr.root_ok || !vr.payload_ok || !vr.image_ok)
      strcpy(msg, "bootloader payload hash mismatch");
    else if (!vr.sig_ok)
      strcpy(msg, "bootloader package signature invalid");
    else
      strcpy(msg, "bootloader signer is not in the trusted allowlist");
    return false;
  }

  const uint8_t* image = container + payload_off;
  if (!ota_bootloader_vector_sane(image)) {
    strcpy(msg, "bootloader vector table is invalid"); return false;
  }
  OtaBootloaderIdentity candidate;
  OtaBootloaderCapsMarker candidate_caps;
  if (!ota_bootloader_candidate_identity_from_image(
          image, OTA_BOOT_IMAGE_SIZE, candidate) ||
      !ota_bootloader_identity_matches(installed, candidate) ||
      !ota_bootloader_caps_from_image(
          image, OTA_BOOT_IMAGE_SIZE,
          current_caps.storage_flags,
          candidate_caps)) {
    strcpy(msg, "candidate bootloader identity/capability/CRC mismatch"); return false;
  }
  if (current_caps.storage_flags == OTA_BL_PROFILE_RAK_AUTO_BOOT_UPDATE &&
      (!ota_bootloader_supports_hybrid(ota_ram_caps_scan_aligned(image, OTA_BOOT_IMAGE_SIZE)) ||
       ota_boot_rd32(image) > MOTA_NRF52_HYBRID_RAM_START)) {
    strcpy(msg, "candidate adaptive bootloader must retain the hybrid RAM arena"); return false;
  }
#if defined(OTA_RAK_AUTO_STORE)
  const uint8_t optional_storage = ota_bl_optional_app_storage(
      (const uint8_t*)(uintptr_t)MOTA_NRF52_BL_START, OTA_BOOT_IMAGE_SIZE);
  if (optional_storage != 0 &&
      ota_bl_optional_app_storage(image, OTA_BOOT_IMAGE_SIZE) != optional_storage) {
    strcpy(msg, "candidate must retain optional RAK application storage"); return false;
  }
#if defined(RAK_4631) || defined(OTA_RAK15002_SD_STORE)
  const OtaBlCaps installed_app_caps = ota_bootloader_app_caps();
  if (installed_app_caps.optional_sd_app_storage != 0 &&
      ota_bl_rak_sd_app_storage(image, OTA_BOOT_IMAGE_SIZE,
          candidate_caps.storage_flags,
          ota_bl_optional_app_storage(image, OTA_BOOT_IMAGE_SIZE)) !=
              installed_app_caps.optional_sd_app_storage) {
    strcpy(msg, "candidate must retain authenticated RAK SD application storage"); return false;
  }
#endif
#endif
  const OtaBootloaderContinuityGate continuity = ota_bootloader_continuity_gate(
      installed, candidate, m.fw_version, OTA_BOOT_CONTINUITY_FAMILY,
      ota_runtime_softdevice_fwid(), mota_nrf52_app_base(),
      OTA_BOOT_CONTINUITY_LAYOUT_ABI);
  if (continuity != OTA_BOOT_CONTINUITY_OK) {
    strncpy(msg, ota_bootloader_continuity_error(continuity), CAP);
    msg[CAP - 1] = 0;
    return false;
  }
#if defined(MESHCORE_RAW_BOOT_STAGE_ENABLED)
  constexpr auto layout = OtaRawBootLayout::SharedInternal;
  if (ota_installed_raw_boot_support(layout)) {
    if (!ota_raw_boot_scratch_ready(layout, fi)) {
      strcpy(msg, "raw bootloader scratch unavailable or rollback active"); return false;
    }
    if (!store.prepare_raw_bootloader(payload_off, m.fw_version, st.image_hash)) {
      strcpy(msg, "raw bootloader staging failed; fetch the signed package again");
      return false;
    }
    g_nrf52_raw_boot_source = static_cast<uint8_t>(layout);
    st.slot_ok = true;
    strcpy(msg, "trusted bootloader prepared in raw staging; rebooting after this reply");
    return true;
  }
#endif
  st.slot_ok = true;
  if (!store.approve_for_bootloader()) {
    snprintf(msg, CAP, "internal bootloader handoff failed: %s", store.last_error()); return false;
  }
  strcpy(msg, "trusted bootloader verified in internal flash; rebooting after this reply");
  return true;
}
#endif

#else  // native / other platforms

bool ota_apply_slot_info(uint32_t*, uint32_t*) { return false; }
bool ota_apply_set_manifest(const uint8_t*, uint32_t, const SignerAllowlist&, ApplyState& st) { st = ApplyState(); return false; }
bool ota_apply_verify_slot(ApplyState&) { return false; }
bool ota_apply_arm() { return false; }
bool ota_apply_detools_mota(const uint8_t*, uint32_t, const SignerAllowlist&, ApplyState& st, char* msg) { st = ApplyState(); strcpy(msg, "unsupported"); return false; }
bool ota_apply_mota_nrf52(const uint8_t*, uint32_t, const SignerAllowlist&, ApplyState& st, char* msg) { st = ApplyState(); strcpy(msg, "unsupported"); return false; }
bool ota_rescue_mota_nrf52(const uint8_t*, uint32_t, const SignerAllowlist&, const uint8_t*,
                           uint32_t, ApplyState& st, char* msg) {
  st = ApplyState(); strcpy(msg, "unsupported"); return false;
}
void ota_reboot_to_apply() {}
void ota_reboot_to_bootloader_update() {}
bool ota_installed_bootloader_identity(OtaBootloaderIdentity& out) {
  out = OtaBootloaderIdentity(); return false;
}
uint8_t ota_bootloader_last_rc() { return 0; }

#endif

} // namespace ota
} // namespace mesh
