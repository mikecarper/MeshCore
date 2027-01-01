#include "OtaManager.h"
#include "OtaResident.h"
#if MOTA_PREAPP_PAGES >= 37
#include "OtaSelf.h"
#endif
#if defined(OTA_SETTINGS_SPILL) && defined(OTA_HYBRID_RAM_STORE) && defined(NRF52_PLATFORM)
#include "OtaSettingsSpill.h"
#endif
#ifdef MOTA_BOOT_SLOTS_SUPPORTED
#include "OtaDualBoot.h"
#endif
#include "OtaProtocol.h"
#include "MerkleTree.h"
#include "Multihash.h"
#include "OtaByteIO.h"
#include "OtaDebug.h"
#include <string.h>
#include <stdlib.h>   // malloc/free for the (transient) leaf-diff buffer
#if OTA_BOUNDED_SOURCE_PROOFS
#include <new>
#endif

namespace mesh {
namespace ota {

namespace {
// Construction and transfer state belong to the single mesh-loop owner. This
// process token outlives heap/shared context recreation, without another queue.
uint32_t direct_epoch = 0;
}

OtaManager::OtaManager() {
  invalidateDirectTransport();
}

void OtaManager::invalidateDirectTransport() {
  direct_epoch = ota_advance_direct_epoch(direct_epoch);
  _direct_transport_epoch = direct_epoch;
}

OtaManager::~OtaManager() {
  free(_catalog_heap);
  free(_leaves_buf);
  releaseSourceStorage();
}

void OtaManager::set_direct_transport_enabled(bool on) {
  if (_direct_transport_enabled != on) invalidateDirectTransport();
  _direct_transport_enabled = on;
  if (!on && _direct_session) downgradeDirectTransport();
}

bool OtaManager::set_speed(float speed) {
  if (!validSpeed(speed)) return false;
  if (_speed == speed) return true;
  const float ratio = speed / _speed;
  // Retry and proof-turnaround deadlines retain their physical allowance.
  const float retry_ratio = (speed < 1.0f ? speed : 1.0f) / (_speed < 1.0f ? _speed : 1.0f);
  auto rescale = [&](uint32_t& deadline, float change, bool optional = false) {
    if ((int32_t)(deadline - _now_ms) > 0) {
      const double remaining = ceil((double)(deadline - _now_ms) / change);
      const uint32_t delay = remaining >= INT32_MAX ? INT32_MAX : (uint32_t)remaining;
      deadline = optional ? armedDeadline(_now_ms, delay) : _now_ms + delay;
    }
  };
  for (uint8_t i = 0; i < _n_manifest_jobs; ++i) rescale(_manifest_jobs[i].ready_at, ratio);
  for (uint8_t i = 0; i < _n_serve_jobs; ++i) {
    if (_serve_jobs[i].proof_ready_at) rescale(_serve_jobs[i].proof_ready_at, retry_ratio, true);
  }
  for (uint8_t i = 0; i < _n_src; ++i) {
    if (_sources[i].query_pending) rescale(_sources[i].query_at, ratio);
    if (_sources[i].query_retry_at) rescale(_sources[i].query_retry_at, retry_ratio, true);
  }
  _speed = speed;
  // A live change must not treat a response train paced at the old speed as
  // lost, or immediately exhaust manifest/leaf retries on the next tick.
  noteFetchActivity();
  for (auto& slot : _reasm) {
    if (slot.awaiting_proof) slot.proof_request_at = armedDeadline(_now_ms, proofGraceMs());
  }
  return true;
}

bool OtaManager::expandCatalog() {
  if (_catalog_heap || OTA_INLINE_CATALOG >= OTA_MAX_CATALOG) return false;
  // Passive on-air discovery never claims a 255-row heap. Large catalogs are
  // an explicit browse/archive/automatic-fetch resource choice.
  if (!_catalog_browse_requested && !_archive_interest && _autofetch == AUTOFETCH_OFF &&
      !_have_desired_mid && _desired_target == 0) return false;
  CatRow* expanded = static_cast<CatRow*>(malloc(sizeof(CatRow) * OTA_MAX_CATALOG));
  if (!expanded) return false;
  memcpy(expanded, _catalog_inline, sizeof(CatRow) * _n_cat);
  _catalog_heap = expanded;
  return true;
}

void OtaManager::releaseSmallCatalog() {
  if (!_catalog_heap || _n_cat > OTA_INLINE_CATALOG) return;
  memcpy(_catalog_inline, _catalog_heap, sizeof(CatRow) * _n_cat);
  free(_catalog_heap);
  _catalog_heap = nullptr;
}

#if OTA_BOUNDED_SOURCE_PROOFS
OtaManager::BoundedSourceProof* OtaManager::ensureSourceProofs() {
  if (!_source_proofs) {
#if OTA_QUEUE_SOURCE_BUFFERS
    _source_proofs = &_queue_proofs;
#else
    void* memory = malloc(sizeof(BoundedSourceProof));
    if (memory) _source_proofs = new (memory) BoundedSourceProof;
#endif
  }
  return _source_proofs;
}
#else
uint8_t* OtaManager::ensureSourceLeaves(uint32_t bytes) {
  if (!bytes || bytes > OTA_PROOFGEN_SCRATCH) return nullptr;
  if (_src_leaves_capacity < bytes) {
    // loadSource revoked the cached view first. Free before growing, so even
    // an allocation failure cannot overlap two images' maximum leaf caches.
    free(_src_leaves);
    _src_leaves = nullptr;
    _src_leaves_capacity = 0;
    _src_leaves = static_cast<uint8_t*>(malloc(bytes));
    if (_src_leaves) _src_leaves_capacity = bytes;
  }
  return _src_leaves;
}
#endif

uint8_t* OtaManager::ensureScratch() {
  if (!_scratch) {
#if OTA_QUEUE_SOURCE_BUFFERS
    _scratch = _queue_block;
#else
    _scratch = static_cast<uint8_t*>(malloc(OTA_MAX_BLOCK));
#endif
  }
  return _scratch;
}

void OtaManager::releaseColdBuffers() {
  // Both queues pin their selected source and any encoded DATA behind radio
  // backpressure. No cached view or wire pointer may outlive its allocation.
  if (_n_serve_jobs || _n_manifest_jobs) return;
  _srcv.valid = false;
  _srcv.m.leaves = nullptr;
  _srcv.scratch = nullptr;
  _srcv.scratch_sz = 0;
  if (_view0.scratch == _scratch) {
    _view0.scratch = nullptr;
    _view0.scratch_sz = 0;
  }
  _serve_block_loaded = false;
  _serve_wire_block = nullptr;
  _serve_wire_len = 0;
  releaseSourceStorage();
}

void OtaManager::releaseSourceStorage() {
#if OTA_QUEUE_SOURCE_BUFFERS
  // Drop the old source binding even though the storage remains in the
  // loan until the queue owner destroys this context.
  _queue_proofs.reset();
  _source_proofs = nullptr;
#else
#if OTA_BOUNDED_SOURCE_PROOFS
  if (_source_proofs) _source_proofs->~BoundedSourceProof();
  free(_source_proofs);
  _source_proofs = nullptr;
#else
  free(_src_leaves);
  _src_leaves = nullptr;
  _src_leaves_capacity = 0;
#endif
  free(_scratch);
#endif
  _scratch = nullptr;
}

void OtaManager::releaseIdleColdBuffers() {
  if ((
#if OTA_BOUNDED_SOURCE_PROOFS
       _source_proofs ||
#else
       _src_leaves ||
#endif
       _scratch) &&
      (uint32_t)(_now_ms - _source_buffer_used_at) >= OTA_SOURCE_BUFFER_IDLE_MS) {
    releaseColdBuffers();
  }
}

void OtaManager::begin(uint32_t my_target_id, OtaSend send, void* ctx) {
  _target = my_target_id; _send = send; _ctx = ctx;
  _migration_target = 0;
  _fstate = IDLE; _have = 0; _fbc = 0;
  _paused_from = IDLE;
  _fetch_error = FETCH_ERROR_NONE;
  _direct_session = false; _direct_confirmed = false; _fetch_route = {};
  _archive_fetch = false; _validate = false;
  clearFetchIntent();
  _resume_verify_idx = 0; _resume_invalidated = false;
  _resume_merkle.reset();
  _n_serve = 0; _n_src_obj = 0; _view0.valid = false; _srcv.valid = false;
  _sources_complete = true; _source_announce_pending = false;
  memset(_src_offered, 0, sizeof(_src_offered));
  memset(_src_advertised, 0, sizeof(_src_advertised));
  _n_src = 0; _n_cat = 0;
  releaseSmallCatalog();
  _catalog_browse_requested = false;
  _auto_failure_at = 0; _auto_failure_delay = 0;
  clearPendingEgress();
  releaseColdBuffers();
  _packet_pacer.reset();
#if OTA_TRANSFER_DIAGNOSTICS
  _wire_stats = {};
#endif
}

// ---------------- serve (multi-mota registry) ----------------
//
// A node offers a SET of mOTAs: its own firmware (view0) plus any external "folder" sources (OtaSource).
// Every fetch message carries the manifest_id, so a request dispatches to the matching ServeView via
// resolve() - view0 is resident; an external mota is (re)loaded on demand into _srcv. The catalog (what
// we advertise / answer OTA_QUERY with) is the lightweight _serve[] registry.

bool OtaManager::serve(const uint8_t* mota, uint32_t len) {
  MotaManifest parsed;
  if (!mota || !mota_parse(mota, len, parsed)) return false;
  if (parsed.block_size() == 0 || parsed.block_size() > OTA_MAX_BLOCK ||
      (uint64_t)parsed.block_count * 4 > OTA_PROOFGEN_SCRATCH) return false;
  // Parsing can fail after writing fields and pointers. Publish the replacement
  // only after all checks pass, preserving the old image and its queued replies.
  _view0.m = parsed;
  _view0.mfl = (uint16_t)(_view0.m.leaves - _view0.m.manifest_start);  // contiguous container
  _view0.read = nullptr; _view0.read_ctx = nullptr;                    // payload is contiguous _view0.m.payload
  _view0.read_deflated = nullptr; _view0.deflate_ctx = nullptr;
  _view0.scratch = nullptr; _view0.scratch_sz = 0; // allocate only if compressed DATA is requested
  _view0.valid = true;
  clearPendingEgress();
  releaseColdBuffers();
  if (_n_src_obj) refresh_sources(); else registerSelfEntry();
  return true;
}

bool OtaManager::serve_self(const uint8_t* manifest, uint16_t mfl, const uint8_t* leaves,
                            uint32_t block_count, uint8_t* proof_scratch, uint32_t proof_scratch_sz,
                            ServeReadFn read, void* ctx) {
  if (!manifest || mfl != MOTA_MFL || !leaves || !proof_scratch || !read) return false;
  if (proof_scratch_sz == 0) return false;
  MotaManifest parsed;
  if (!mota_parse_manifest(manifest, mfl, parsed)) return false;  // fixed fields: root, image_hash, sizes
  if (parsed.block_size() == 0 || parsed.block_size() > OTA_MAX_BLOCK ||
      parsed.block_count != block_count) return false;
  _view0.m = parsed;
  _view0.m.manifest_start = manifest;
  _view0.m.leaves   = leaves;        // pre-computed, caller-owned (heap)
  _view0.m.payload  = nullptr;       // read on demand via `read`
  _view0.m.block_count = block_count;
  _view0.mfl = mfl; _view0.read = read; _view0.read_ctx = ctx;
  _view0.read_deflated = nullptr; _view0.deflate_ctx = nullptr;
  _view0.scratch = proof_scratch; _view0.scratch_sz = proof_scratch_sz; // optional compression output
  _view0.valid = true;
  clearPendingEgress();
  releaseColdBuffers();
  if (_n_src_obj) refresh_sources(); else registerSelfEntry();
  return true;
}

// (Re)build registry slot 0 from view0 (our own fw / RAM mota). Keeps any source entries in [1..].
void OtaManager::registerSelfEntry() {
  if (!_view0.valid) return;
  if (_n_serve > 0 && !_serve[0].is_self) {
    if (_n_serve < OTA_MAX_SERVE) _n_serve++;
    for (uint8_t i = _n_serve - 1; i > 0; i--) {
      _serve[i] = _serve[i - 1];
    }
  } else if (_n_serve == 0) {
    _n_serve = 1;
  }
  ServeEntry& e = _serve[0];
  memcpy(e.mid, _view0.m.merkle_root, 4);
  e.target_id = _view0.m.target_id; e.fw_version = _view0.m.fw_version;
  e.codec_id = _view0.m.codec_id; e.flags = _view0.m.flags; e.have_count = _view0.m.block_count;
  e.payload_size = _view0.m.payload_size;
  e.block_size_log2 = _view0.m.block_size_log2;
  e.source_caps = 0;
  e.is_self = true; e.src = nullptr; e.src_idx = 0;
}

bool OtaManager::add_source(MotaSource* src) {
  if (!src) return false;
  for (uint8_t i = 0; i < _n_src_obj; i++) {
    if (_src_list[i] == src) { refresh_sources(); return true; }
  }
  if (_n_src_obj >= OTA_MAX_SOURCE_OBJ) return false;
  _src_list[_n_src_obj] = src;
  _src_offered[_n_src_obj] = 0;
  _src_advertised[_n_src_obj] = 0;
  _n_src_obj++;
  refresh_sources();
  return true;
}

bool OtaManager::remove_source(MotaSource* src) {
  if (!src) return false;
  for (uint8_t i = 0; i < _n_src_obj; i++) {
    if (_src_list[i] != src) continue;
    for (uint8_t j = i + 1; j < _n_src_obj; j++) {
      _src_list[j - 1] = _src_list[j];
      _src_offered[j - 1] = _src_offered[j];
      _src_advertised[j - 1] = _src_advertised[j];
    }
    _n_src_obj--;
    _src_list[_n_src_obj] = nullptr;
    _src_offered[_n_src_obj] = 0;
    _src_advertised[_n_src_obj] = 0;
    refresh_sources();
    return true;
  }
  return false;
}

void OtaManager::refresh_sources() {
  uint8_t previous_digest[4];
  setDigest(previous_digest);
  const bool was_complete = _sources_complete;
  bool complete = true;
  clearPendingEgress();
  releaseColdBuffers();
  _n_serve = 0;
  if (_view0.valid) registerSelfEntry();
  for (uint8_t s = 0; s < _n_src_obj; s++) {
    _src_offered[s] = 0;
    _src_advertised[s] = 0;
    MotaSource* src = _src_list[s];
    if (!src) continue;
    uint8_t cnt = src->count();
    _src_offered[s] = cnt;
    for (uint8_t i = 0; i < cnt; i++) {
      if (_n_serve >= OTA_MAX_SERVE) break;
      MotaDesc d;
      if (!src->describe(i, d)) { complete = false; continue; }
      if (d.block_count == 0 || (uint64_t)d.block_count * 4 > OTA_PROOFGEN_SCRATCH) continue;
      // A legacy serial descriptor left the geometry byte zero. Inspect its fixed manifest once so it is
      // either proven servable before advertisement or excluded from the registry.
      if (d.block_size_log2 == 0) {
        uint8_t mf[MOTA_MFL];
        MotaManifest parsed;
        if (!src->read(i, 8, mf, sizeof(mf)) || !mota_parse_manifest(mf, sizeof(mf), parsed) ||
            memcmp(parsed.merkle_root, d.mid, 4) != 0 || parsed.block_count != d.block_count ||
            parsed.payload_size != d.payload_size) { complete = false; continue; }
        d.block_size_log2 = parsed.block_size_log2;
      }
      if (d.block_size_log2 >= 32 || (1UL << d.block_size_log2) > OTA_MAX_BLOCK) continue;
      if (d.leaves_off != 8 + MOTA_MFL ||
          (uint64_t)d.leaves_off + (uint64_t)d.block_count * 4 != d.payload_off ||
          (uint64_t)d.payload_off + d.payload_size + 5 != d.total_size) continue;
      if (serveEntryIndex(d.mid) >= 0) continue;             // already offered (e.g. our own fw in the folder)
      ServeEntry& e = _serve[_n_serve++];
      e.cacheDescriptor(d);
      e.is_self = false; e.src = src; e.src_idx = i;
      _src_advertised[s]++;
    }
  }
  _srcv.valid = false;                        // a loaded source view may now be stale; reloads on demand
  _sources_complete = complete;
  uint8_t digest[4];
  setDigest(digest);
  // Host compression/attachment can finish after the TempRadio boot burst.
  // Keep one signal until the normal mesh loop can announce the ready set;
  // unchanged rescans coalesce, and failed metadata never starts a burst.
  if (!complete || !_n_serve) _source_announce_pending = false;
  else if (!was_complete || memcmp(previous_digest, digest, 4) != 0)
    _source_announce_pending = true;
}

bool OtaManager::sourceStats(const MotaSource* src, uint16_t& offered, uint16_t& advertised) const {
  offered = 0;
  advertised = 0;
  if (!src) return false;
  for (uint8_t i = 0; i < _n_src_obj; i++) {
    if (_src_list[i] != src) continue;
    offered = _src_offered[i];
    advertised = _src_advertised[i];
    return true;
  }
  return false;
}

void OtaManager::clear_sources() {
  clearPendingEgress();
  releaseColdBuffers();
  _n_src_obj = 0; _srcv.valid = false;
  memset(_src_list, 0, sizeof(_src_list));
  memset(_src_offered, 0, sizeof(_src_offered));
  memset(_src_advertised, 0, sizeof(_src_advertised));
  _n_serve = 0;
  _sources_complete = true;
  _source_announce_pending = false;
  if (_view0.valid) registerSelfEntry();
}

void OtaManager::clear_primary() {
  clearPendingEgress();
  _view0.valid = false;
  releaseColdBuffers();
  if (_n_src_obj) refresh_sources();
  else _n_serve = 0;
}

int OtaManager::serveEntryIndex(const uint8_t* mid) const {
  for (uint8_t i = 0; i < _n_serve; i++)
    if (memcmp(_serve[i].mid, mid, 4) == 0) return i;
  return -1;
}

OtaManager::ServeView* OtaManager::resolve(const uint8_t* mid) {
  if (_view0.valid && memcmp(mid, _view0.m.merkle_root, 4) == 0) return &_view0;
  if (_srcv.valid  && memcmp(mid, _srcv_mid, 4) == 0) {
    _source_buffer_used_at = _now_ms;
    return &_srcv;
  }
  int i = serveEntryIndex(mid);
  if (i < 0) return nullptr;
  if (_serve[i].is_self) return _view0.valid ? &_view0 : nullptr;
  return loadSource(_serve[i]) ? &_srcv : nullptr;
}

// Load an external source's fixed manifest and wire its payload reader. Legacy
// builds also cache leaves here; bounded builds acquire proof metadata through
// cooperative egress steps, without delaying request admission on a full table.
bool OtaManager::loadSource(const ServeEntry& e) {
  const MotaDesc d = e.descriptor();
  if (d.leaves_off < 8) return false;
  if (!e.src) return false;
  uint16_t mfl = (uint16_t)(d.leaves_off - 8);
  if (mfl == 0 || mfl > sizeof(_src_manifest)) return false;
  if (d.block_count == 0 || (uint64_t)d.block_count * 4 > OTA_PROOFGEN_SCRATCH) return false;
  // Both images share these buffers. Even a failed read can overwrite part of
  // the old manifest/leaves, so its cached MID must stop resolving immediately.
  _srcv.valid = false;
#if !OTA_BOUNDED_SOURCE_PROOFS
  uint8_t* src_leaves = ensureSourceLeaves(d.block_count * 4u);
  if (!src_leaves) return false;
#endif
  _source_buffer_used_at = _now_ms;
  bool ok = e.src->read(e.src_idx, 8, _src_manifest, mfl);
  if (!ok || !mota_parse_manifest(_src_manifest, mfl, _srcv.m)) return false;
  if (_srcv.m.block_size() == 0 || _srcv.m.block_size() > OTA_MAX_BLOCK) return false;
  if (memcmp(_srcv.m.merkle_root, d.mid, 4) != 0) return false;       // descriptor/bytes disagree
  if (_srcv.m.block_count != d.block_count) return false;
  _srcv.m.manifest_start = _src_manifest;
#if OTA_BOUNDED_SOURCE_PROOFS
  _srcv.m.leaves = nullptr;
  _src_leaves_off = d.leaves_off;
#else
  ok = e.src->read(e.src_idx, d.leaves_off, src_leaves, d.block_count * 4);
  if (!ok) return false;
  _srcv.m.leaves   = src_leaves;
#endif
  _srcv.m.payload  = nullptr;
  _srcv.mfl = mfl;
  _srcv_rdctx.src = e.src; _srcv_rdctx.idx = e.src_idx;
  _srcv_rdctx.payload_off = d.payload_off;
  _srcv.read = srcReadTramp; _srcv.read_ctx = &_srcv_rdctx;
  _srcv.read_deflated = (d.source_caps & MOTA_SOURCE_CAP_DEFLATE_BLOCK)
      ? srcDeflateReadTramp : nullptr;
  _srcv.deflate_ctx = _srcv.read_deflated ? &_srcv_rdctx : nullptr;
  _srcv.scratch = nullptr; _srcv.scratch_sz = 0;
  memcpy(_srcv_mid, d.mid, 4);
  _srcv.valid = true;
  return true;
}

// ServeReadFn trampoline: payload-relative offset -> absolute read of the backing (external source or fetch store).
bool OtaManager::srcReadTramp(void* c, uint32_t off, uint8_t* buf, uint32_t len) {
  SrcReadCtx* x = (SrcReadCtx*)c;
  return x->src->read(x->idx, x->payload_off + off, buf, len);
}

bool OtaManager::srcDeflateReadTramp(void* c, uint16_t block, uint8_t* buf,
                                     uint16_t cap, uint16_t* len) {
  SrcReadCtx* x = (SrcReadCtx*)c;
  return x->src->read_deflated_block(x->idx, block, buf, cap, len);
}

// sha2-256:4 over the SORTED set of mids we serve - peers use it to tell if our offering changed. Sorting
// makes it canonical across nodes regardless of insert order; for a single mota it is mh4(mid) (unchanged).
void OtaManager::setDigest(uint8_t out[4]) const {
  if (_n_serve == 0) { memset(out, 0, 4); return; }
  uint8_t order[OTA_MAX_SERVE];
  for (uint8_t i = 0; i < _n_serve; i++) order[i] = i;
  for (uint8_t i = 1; i < _n_serve; i++) {                 // insertion sort by mid
    uint8_t v = order[i]; int j = (int)i - 1;
    while (j >= 0 && memcmp(_serve[order[j]].mid, _serve[v].mid, 4) > 0) { order[j+1] = order[j]; j--; }
    order[j+1] = v;
  }
  uint8_t cat[OTA_MAX_SERVE * 4];
  for (uint8_t i = 0; i < _n_serve; i++) memcpy(cat + (uint32_t)i * 4, _serve[order[i]].mid, 4);
  mh4(out, cat, (size_t)_n_serve * 4);
}

void OtaManager::announce() {       // tiny per-node beacon (constant size, independent of how many mOTAs)
  AdvMsg a;
  memcpy(a.seeder_id, _seeder_id, 4);
  a.n_motas = _n_serve;
  setDigest(a.set_digest);
  uint8_t b[16];
  emit(b, encode_adv(b, sizeof(b), a), true);
}

// OTA_QUERY: two roles. (1) OVERHEAR-SUPPRESSION - any node that has a pending query for the same
// {source,digest} cancels it (someone else already asked; the broadcast HAVE is coming). (2) If the query
// is addressed to US, reply with our catalog (broadcast, tagged with our digest so every overhearer caches
// it). All served mOTAs matching filter_target are returned, fragmented if they exceed one packet.
void OtaManager::handleQuery(const uint8_t* m, uint16_t n) {
  QueryMsg q;
  if (!decode_query(m, n, q)) return;
  // Suppress only a pending query whose scope is covered by the overheard request. A target-filtered or
  // fragment-only query cannot stand in for our unfiltered initial request.
  for (uint8_t i = 0; i < _n_src; i++) {
    Source& s = _sources[i];
    if (!s.query_pending || memcmp(s.seeder, q.seeder_id, 4) != 0 ||
        memcmp(s.digest, q.set_digest, 4) != 0 || q.filter_target != 0) continue;
    uint32_t missing = 0;
    if (s.have_total) {
      uint32_t full = s.have_total >= 32 ? UINT32_MAX : ((1UL << s.have_total) - 1);
      missing = full & ~s.have_mask;
    }
    if (q.want_fragments == 0 || (missing != 0 && (q.want_fragments & missing) == missing)) {
      s.query_pending = false;
      s.query_retry_at = armedDeadline(_now_ms, retryDelay(OTA_CATALOG_RETRY_MS));
    }
  }
  if (_n_serve == 0 || memcmp(q.seeder_id, _seeder_id, 4) != 0) return;   // (2) only WE answer queries to us
  uint8_t dg[4]; setDigest(dg);
  const uint8_t per = (uint8_t)((MAX_PACKET_PAYLOAD - 12) / OTA_HAVE_ROW_BYTES);  // rows per HAVE fragment
  uint8_t ftotal = (uint8_t)((_n_serve + per - 1) / per); if (ftotal == 0) ftotal = 1;
  if (ftotal > OTA_HAVE_MAX_FRAGMENTS) return;             // QueryMsg's recovery bitmap cannot represent it

  // Fragment positions are canonical across rescans: digest-stable sets sort into the same pages even if
  // FAT/folder enumeration order changed. filter_target removes rows from those pages but never renumbers
  // fragments, so filtered and unfiltered HAVE floods cannot corrupt each other's completion bitmap.
  uint8_t order[OTA_MAX_SERVE];
  for (uint8_t i = 0; i < _n_serve; i++) order[i] = i;
  for (uint8_t i = 1; i < _n_serve; i++) {
    uint8_t v = order[i]; int j = (int)i - 1;
    while (j >= 0 && memcmp(_serve[order[j]].mid, _serve[v].mid, 4) > 0) {
      order[j + 1] = order[j]; j--;
    }
    order[j + 1] = v;
  }
  for (uint8_t fi = 0; fi < ftotal; fi++) {
    if (q.want_fragments != 0 && !(q.want_fragments & (1UL << fi))) continue;
    const uint8_t first = (uint8_t)(fi * per);
    uint8_t rowbuf[MAX_PACKET_PAYLOAD];
    uint8_t cnt = 0;
    uint16_t end = (uint16_t)first + per; if (end > _n_serve) end = _n_serve;
    for (uint16_t pos = first; pos < end; pos++) {
      const ServeEntry& e = _serve[order[pos]];
      if (q.filter_target != 0 && q.filter_target != e.target_id) continue;
      uint8_t* row = rowbuf + (uint32_t)cnt * OTA_HAVE_ROW_BYTES;
      memcpy(row, e.mid, 4);
      wr_u32le(row + 4, e.target_id); wr_u32le(row + 8, e.fw_version);
      row[12] = e.codec_id; row[13] = e.flags;
      uint32_t hc = e.have_count > 0xFFFFu ? 0xFFFFu : e.have_count;
      row[14] = (uint8_t)(hc & 0xFF); row[15] = (uint8_t)(hc >> 8);
      cnt++;
    }
    HaveMsg hv; memcpy(hv.seeder_id, _seeder_id, 4); memcpy(hv.set_digest, dg, 4);
    hv.frag_idx = fi; hv.frag_total = ftotal; hv.n_rows = cnt;
    hv.rows = cnt ? rowbuf : nullptr;
    uint8_t b[MAX_PACKET_PAYLOAD];
    emit(b, encode_have(b, sizeof(b), hv), true);            // broadcast: all neighbours cache it
  }
}

bool OtaManager::handleGetManifest(const uint8_t* m, uint16_t n) {
  GetManifestMsg gm;
  if (!decode_get_manifest(m, n, gm)) return false;
  ServeView* v = resolve(gm.manifest_id);
  if (!v) return false;
  OTA_DBG("OTA: GET_MANIFEST want=%04x pending=%u\n",
          (unsigned)gm.want_mask, (unsigned)_n_manifest_jobs);
  // Retain the request and let serviceEgress admit its fragments one at a time. In particular, a deployed
  // receiver with the legacy 32-second SF5 flood delay must receive both fragments from the first request;
  // serializing fragment 1 behind the receiver's next GET would exhaust its manifest retry window.
  const bool queued = queueManifestJob(v->m.merkle_root, gm.want_mask);
  if (!queued) {
    OTA_DBG("OTA: GET_MANIFEST response queue full\n");
  }
  // A node that successfully queued the requested MID is the terminal source. Do not also re-flood the
  // request; that echo competes with the manifest on the same temporary-radio channel. If the bounded queue
  // is full, return false so another source or a later retry can service it.
  return queued;
}

// Serve the target's merkle leaves[] in fragments (for a motatool folder-capture warm-start). Only the
// fragments set in want_mask are emitted, so a want_mask retry re-sends just the holes - never a full burst
// (same anti-deadlock rationale as OTA_MANIFEST). This is the only leaf-diff piece that runs on every node.
bool OtaManager::handleGetLeaves(const uint8_t* m, uint16_t n) {
  GetLeavesMsg gl;
  if (!decode_get_leaves(m, n, gl) || gl.want_mask == 0) return false;
  ServeView* v = resolve(gl.manifest_id);
  if (!v || (!v->m.leaves
#if OTA_BOUNDED_SOURCE_PROOFS
             && v != &_srcv
#endif
            ) || v->m.block_count == 0 ||
      v->m.block_count > OTA_DIFF_MAX_BLOCKS) return false;
  const uint32_t total = (v->m.block_count * 4 + OTA_LEAVES_FRAG - 1) / OTA_LEAVES_FRAG;
  if (total == 0 || total > OTA_LEAVES_MAXFRAG) return false;
  const uint16_t valid_mask = total == 16 ? 0xFFFFu : (uint16_t)((1u << total) - 1u);
  const uint16_t wanted = (uint16_t)(gl.want_mask & valid_mask);
  return wanted && queueManifestJob(v->m.merkle_root, wanted, true);
}

// Smallest mask covering `nf` fragments: bit k set for k in [0, nf). Caps at 16 (matches each pipeline
// slot mask and the manifest reassembly), which bounds a block at 16 fragments. A 2 KiB block is 13 legacy
// fragments or 12 v2 fragments.
static inline uint16_t frag_full_mask(uint32_t nf) {
  return (nf >= 16) ? 0xFFFFu : (uint16_t)((1u << nf) - 1);
}

// Retain a bounded descriptor instead of allocating every DATA packet inline. Repeated requests that arrive
// while a block is already queued merge only fragments not yet admitted to the radio queue; a later retry can
// enqueue the block again if one of those admitted packets was actually lost over the air.
bool OtaManager::queueServeJob(const uint8_t* mid, uint16_t block, uint16_t want_mask,
                               bool wire_v2, bool allow_deflate, bool extended_length) {
  for (uint8_t i = 0; i < _n_serve_jobs; i++) {
    ServeJob& job = _serve_jobs[i];
    if (job.block != block || memcmp(job.mid, mid, 4) != 0 || !(job.route == _request_route)) continue;
    // A proof-only request can complete whichever representation is already queued. DATA requests with
    // different geometries remain distinct because their bitmap positions do not describe the same bytes.
    if (want_mask != 0 && (job.wire_v2 != wire_v2 ||
        (wire_v2 && (job.allow_deflate != allow_deflate ||
                     job.extended_length != extended_length)))) continue;
    job.pending_mask |= (uint16_t)(want_mask & ~job.emitted_mask);
    if (want_mask == 0) job.proof_requested = true;
    return true;
  }
  if (_n_serve_jobs >= OTA_SERVE_QUEUE) return false;
  ServeJob& job = _serve_jobs[_n_serve_jobs++];
  job.route = _request_route;
  memcpy(job.mid, mid, 4);
  job.block = block;
  job.pending_mask = want_mask;
  job.emitted_mask = 0;
  job.proof_ready_at = 0;
  job.proof_requested = want_mask == 0;
  job.wire_v2 = wire_v2;
  job.allow_deflate = allow_deflate;
  job.extended_length = extended_length;
  return true;
}

bool OtaManager::queueManifestJob(const uint8_t* mid, uint16_t want_mask, bool leaves) {
  for (uint8_t i = 0; i < _n_manifest_jobs; i++) {
    ManifestServeJob& job = _manifest_jobs[i];
    if (memcmp(job.mid, mid, 4) != 0 || !(job.route == _request_route) ||
        job.leaves != leaves) continue;
    job.pending_mask |= (uint16_t)(want_mask & ~job.emitted_mask);
    return true;
  }
  if (_n_manifest_jobs >= OTA_MANIFEST_SERVE_QUEUE) return false;
  ManifestServeJob& job = _manifest_jobs[_n_manifest_jobs++];
  job.route = _request_route;
  memcpy(job.mid, mid, 4);
  job.pending_mask = want_mask;
  job.emitted_mask = 0;
  job.ready_at = _now_ms + manifestEgressGapMs();
  job.leaves = leaves;
  return true;
}

uint32_t OtaManager::manifestEgressGapMs() const {
  if (_radio_packet_airtime_ms == 0) return pacedDelay(OTA_MANIFEST_EGRESS_MIN_GAP_MS);
  uint64_t gap = (uint64_t)_radio_packet_airtime_ms * _tx_spacing_permille;
  gap = (gap + 999u) / 1000u;
  if (gap < OTA_MANIFEST_EGRESS_MIN_GAP_MS) gap = OTA_MANIFEST_EGRESS_MIN_GAP_MS;
  if (gap > OTA_MANIFEST_EGRESS_MAX_GAP_MS) gap = OTA_MANIFEST_EGRESS_MAX_GAP_MS;
  return pacedDelay((uint32_t)gap);
}

uint32_t OtaManager::proofEgressGapMs() const {
  if (_radio_packet_airtime_ms == 0) return retryDelay(OTA_PROOF_EGRESS_MIN_GAP_MS);
  // The adapter may have one response transmitting and two more admitted. Start this timer when the final
  // DATA is accepted, so cover all three packet-service intervals before opening the legacy-request turn.
  uint64_t gap = (uint64_t)_radio_packet_airtime_ms * _tx_spacing_permille
      * OTA_PROOF_EGRESS_DRAIN_PACKETS;
  gap = (gap + 999u) / 1000u;
  if (gap < OTA_PROOF_EGRESS_MIN_GAP_MS) gap = OTA_PROOF_EGRESS_MIN_GAP_MS;
  if (gap > OTA_PROOF_EGRESS_MAX_GAP_MS) gap = OTA_PROOF_EGRESS_MAX_GAP_MS;
  // This is a physical queue-drain/legacy-response allowance, not an optional
  // transmit delay. Faster settings cannot make those packets finish earlier.
  return retryDelay((uint32_t)gap);
}

void OtaManager::clearPendingEgress() {
  invalidateDirectTransport();
  _packet_pacer.reset();
  _n_manifest_jobs = 0;
  _n_serve_jobs = 0;
  _serve_block_len = 0;
  _serve_block_loaded = false;
  _serve_wire_block = nullptr;
  _serve_wire_len = 0;
  _serve_wire_deflated = false;
  memset(_serve_wire_id, 0, sizeof(_serve_wire_id));
  // Explicit cancellation also runs when the temporary OTA radio ends, when
  // loop() is no longer called. Keep source descriptors advertised, but drop
  // their reloadable working cache rather than pinning heap until next use.
  releaseColdBuffers();
}

void OtaManager::popManifestJob() {
  if (_n_manifest_jobs == 0) return;
  for (uint8_t i = 1; i < _n_manifest_jobs; i++) _manifest_jobs[i - 1] = _manifest_jobs[i];
  _n_manifest_jobs--;
}

bool OtaManager::serviceManifestEgress(OtaReplyRouteValid route_valid, void* route_ctx) {
  if (_n_manifest_jobs == 0) return false;
  ManifestServeJob& job = _manifest_jobs[0];
  if (route_valid && !route_valid(route_ctx, job.route)) {
    popManifestJob();
    return true;
  }
  if ((int32_t)(_now_ms - job.ready_at) < 0) {
    return true;
  }
  ServeView* v = resolve(job.mid);
  if (!v) {
    popManifestJob();
    return true;
  }

  const uint32_t mfl = job.leaves ? v->m.block_count * 4u : v->mfl;
  const uint16_t fragment_size = job.leaves ? OTA_LEAVES_FRAG : OTA_MF_FRAG;
  const uint32_t total = (mfl + fragment_size - 1u) / fragment_size;
  if ((job.leaves && ((!v->m.leaves
#if OTA_BOUNDED_SOURCE_PROOFS
                       && v != &_srcv
#endif
                      ) || total > OTA_LEAVES_MAXFRAG)) || total > 16u) {
    popManifestJob();
    return true;
  }
  uint8_t ftotal = (uint8_t)total;
  if (ftotal == 0) ftotal = 1;
  const uint16_t valid_mask = frag_full_mask(ftotal);
  job.pending_mask &= valid_mask;
  if (job.pending_mask == 0) {
    popManifestJob();
    return true;
  }

  uint8_t fragment = 0;
  while (fragment < 16 && !(job.pending_mask & (1u << fragment))) fragment++;
  if (fragment >= ftotal) {
    popManifestJob();
    return true;
  }

  const uint32_t off = (uint32_t)fragment * fragment_size;
  uint32_t len = mfl - off;
  if (len > fragment_size) len = fragment_size;
  uint8_t wire[MAX_PACKET_PAYLOAD];
  uint16_t wire_len = 0;
  if (job.leaves) {
    LeavesMsg message;
    memcpy(message.manifest_id, v->m.merkle_root, 4);
    message.frag_idx = fragment; message.frag_total = ftotal;
    message.bytes = v->m.leaves ? v->m.leaves + off : nullptr;
#if OTA_BOUNDED_SOURCE_PROOFS
    if (!message.bytes) {
      BoundedSourceProof* workspace = ensureSourceProofs();
      if (!workspace) { popManifestJob(); return true; }
      _source_buffer_used_at = _now_ms;
      const auto step = workspace->fragment(_srcv_rdctx.src, _srcv_rdctx.idx,
          _src_leaves_off + off, (uint16_t)len, message.bytes);
      if (step == BoundedSourceProof::Step::Pending) return true;
      if (step == BoundedSourceProof::Step::Failed) { popManifestJob(); return true; }
    }
#endif
    message.len = (uint16_t)len;
    wire_len = encode_leaves(wire, sizeof(wire), message);
  } else {
    ManifestMsg message;
    memcpy(message.manifest_id, v->m.merkle_root, 4);
    message.frag_idx = fragment; message.frag_total = ftotal;
    message.bytes = v->m.manifest_start + off; message.len = (uint16_t)len;
    wire_len = encode_manifest(wire, sizeof(wire), message);
  }
  if (emit(wire, wire_len, false, &job.route)) {
#if OTA_BOUNDED_SOURCE_PROOFS
    if (job.leaves && _source_proofs) _source_proofs->releaseFragment();
#endif
    OTA_DBG("OTA: %s tx frag=%u/%u len=%u\n", job.leaves ? "LEAVES" : "MANIFEST",
            (unsigned)fragment, (unsigned)ftotal, (unsigned)len);
    const uint16_t bit = (uint16_t)(1u << fragment);
    job.pending_mask &= (uint16_t)~bit;
    job.emitted_mask |= bit;
    if (job.pending_mask == 0) {
      popManifestJob();
    } else {
      // Follow the active packet airtime and dispatcher duty spacing while
      // retaining a floor for fast radios' TX-to-RX turnaround.
      job.ready_at = _now_ms + manifestEgressGapMs();
    }
  }
  return true;
}

void OtaManager::popServeJob() {
  if (_n_serve_jobs == 0) return;
  for (uint8_t i = 1; i < _n_serve_jobs; i++) _serve_jobs[i - 1] = _serve_jobs[i];
  _n_serve_jobs--;
  _serve_block_len = 0;
  _serve_block_loaded = false;
  _serve_wire_block = nullptr;
  _serve_wire_len = 0;
  _serve_wire_deflated = false;
  memset(_serve_wire_id, 0, sizeof(_serve_wire_id));
}

bool OtaManager::loadActiveServeBlock() {
  if (_n_serve_jobs == 0) return false;
  ServeJob& job = _serve_jobs[0];
  ServeView* v = resolve(job.mid);
  if (!v || job.block >= v->m.block_count) return false;
  uint32_t bs = v->m.block_size();
  if (bs == 0 || bs > OTA_MAX_BLOCK) return false;
  uint32_t off = (uint32_t)job.block * bs;
  uint32_t blen = (off + bs <= v->m.payload_size) ? bs : (v->m.payload_size - off);
  _serve_block_len = (uint16_t)blen;
  _serve_wire_block = nullptr;
  _serve_wire_len = _serve_block_len;
  _serve_wire_deflated = false;

  // A host-backed MotaSource can provide a pre-compressed block without putting an encoder in firmware.
  WireChoice choice = !job.wire_v2 ? WireChoice::LegacyRequest :
      !job.allow_deflate ? WireChoice::RawRequest :
      v->read_deflated ? WireChoice::HostRaw :
      !_deflate_encode ? WireChoice::NoEncoder : WireChoice::NoWorkspace;
  // Only device encoders need separate raw input and compressed output. Host
  // output can use the existing outbound cache, which remains pinned until
  // every DATA fragment has left. Streaming proofs need no output buffer.
  if (job.wire_v2 && job.allow_deflate && !v->read_deflated && _deflate_encode && !v->scratch) {
    v->scratch = ensureScratch();
    v->scratch_sz = v->scratch ? OTA_MAX_BLOCK : 0;
  }
  _source_buffer_used_at = _now_ms;
  // A host-precompressed representation is enough to serve DATA: proofs use
  // authenticated leaves. Do not pull the same raw block over BLE/USB first.
  if (job.wire_v2 && job.allow_deflate && v->read_deflated) {
    uint16_t encoded_len = 0;
    const bool encoded = v->read_deflated(v->deflate_ctx, job.block, _serve_block,
                                         (uint16_t)blen, &encoded_len);
    if (encoded && encoded_len > 0 && encoded_len < blen) {
      _serve_wire_block = _serve_block;
      _serve_wire_len = encoded_len;
      _serve_wire_deflated = true;
      choice = WireChoice::Deflate;
    }
  }
  if (!_serve_wire_block) {
    if (v->read) {
      if (!v->read(v->read_ctx, off, _serve_block, blen)) return false;
    } else {
      memcpy(_serve_block, v->m.payload + off, blen);
    }
    _serve_wire_block = _serve_block;
    // Device encoders need raw input; host codec failures retain the existing
    // raw fallback instead of allocating another encoder workspace.
    if (job.wire_v2 && job.allow_deflate && !v->read_deflated && _deflate_encode &&
        v->scratch && v->scratch_sz >= blen) {
      uint16_t encoded_len = 0;
      const bool encoded = _deflate_encode(_deflate_encode_ctx, _serve_block, (uint16_t)blen,
                                           v->scratch, (uint16_t)blen, &encoded_len);
      choice = encoded ? WireChoice::NoGain : WireChoice::EncodeFailed;
      if (encoded && encoded_len > 0 && encoded_len < blen) {
        _serve_wire_block = v->scratch;
        _serve_wire_len = encoded_len;
        _serve_wire_deflated = true;
        choice = WireChoice::Deflate;
      }
    }
  }
  mh4(_serve_wire_id, _serve_wire_block, _serve_wire_len);
#if OTA_TRANSFER_DIAGNOSTICS
  _wire_stats.raw_bytes = _serve_block_len;
  _wire_stats.encoded_bytes = _serve_wire_len;
  _wire_stats.choice = choice;
#endif
  (void)choice;
  _serve_block_loaded = true;
  return true;
}

float OtaManager::adaptivePacketSpeed(uint8_t profile, uint32_t generation) const {
  return _packet_pacer.pace(profile, generation);
}

uint32_t OtaManager::pacingGraceMs() const {
  // A request already travelling back before the last response finished is
  // not evidence that those just-transmitted bytes were lost.
  uint64_t grace = (uint64_t)_radio_packet_airtime_ms * 2u + 100u;
  return grace > OTA_FETCH_RETRY_MAX_MS ? OTA_FETCH_RETRY_MAX_MS : (uint32_t)grace;
}

bool OtaManager::responseDataKey(const uint8_t* msg, uint16_t len,
    const OtaReplyRoute& route, OtaPacketPacer::Key& key, uint16_t& bit,
    uint16_t& full_mask, bool& deflated, uint16_t& data_bytes) const {
  DataMsg dm;
  if (!decode_data(msg, len, dm)) return false;
  const int index = serveEntryIndex(dm.manifest_id);
  if (index < 0) return false;
  // Completion must never resolve a source or read its USB/BLE backing file.
  const ServeEntry& entry = _serve[index];
  if (entry.block_size_log2 >= 32) return false;
  const uint32_t bs = 1u << entry.block_size_log2;
  const uint64_t off = (uint64_t)dm.block_idx * bs;
  if (off >= entry.payload_size || bs > OTA_MAX_BLOCK) return false;
  const uint16_t raw_len = (uint16_t)((uint64_t)entry.payload_size - off < bs
      ? entry.payload_size - off : bs);
  key = {};
  key.profile = route.profile;
  key.generation = route.generation;
  key.block = dm.block_idx;
  memcpy(key.mid, dm.manifest_id, 4);
  key.format = route.direct ? 4u : 0u;
  uint8_t fragment = 0;
  uint16_t encoded_len = raw_len;
  const bool v2 = (dm.frag_off & OTA_DATA_V2_MARK) != 0;
  const uint16_t fragment_data = route.direct ? OTA_DIRECT_FRAG_DATA :
      (v2 ? OTA_FRAG_DATA_V2 : OTA_FRAG_DATA);
  deflated = false;
  if (v2) {
    const bool extended = bs > OTA_DATA_V2_LEGACY_MAX_ENCODED;
    if (dm.data_len <= OTA_DATA_V2_STREAM_ID_BYTES || !(extended
        ? ota_data_v2_unpack_extended(dm.frag_off, raw_len, fragment, encoded_len, deflated)
        : ota_data_v2_unpack(dm.frag_off, fragment, encoded_len, deflated))) return false;
    if (encoded_len > raw_len || (deflated ? encoded_len >= raw_len : encoded_len != raw_len)) return false;
    key.stream = rd_u32le(dm.data);
    key.format |= 1u | (extended ? 2u : 0u);
    data_bytes = dm.data_len - OTA_DATA_V2_STREAM_ID_BYTES;
  } else {
    if (route.direct || dm.frag_off % fragment_data != 0) return false;
    fragment = dm.frag_off / fragment_data;
    data_bytes = dm.data_len;
  }
  const uint32_t frag_off = (uint32_t)fragment * fragment_data;
  if (fragment >= 16 || frag_off >= encoded_len) return false;
  const uint16_t remaining = encoded_len - frag_off;
  if (data_bytes != (remaining < fragment_data ? remaining : fragment_data)) return false;
  bit = (uint16_t)(1u << fragment);
  full_mask = frag_full_mask((encoded_len + fragment_data - 1u) / fragment_data);
  return true;
}

void OtaManager::noteResponseTransmitted(const uint8_t* msg, uint16_t len,
    const OtaReplyRoute& route, uint32_t now_ms) {
  OtaPacketPacer::Key key;
  uint16_t bit, full_mask, bytes;
  bool deflated;
  if (responseDataKey(msg, len, route, key, bit, full_mask, deflated, bytes)) {
    if (_packet_pacer.sent(key, bit, now_ms)) {
#if OTA_TRANSFER_DIAGNOSTICS
      ++_wire_stats.data_packets;
      _wire_stats.data_bytes += bytes;
      if (deflated) ++_wire_stats.deflated_packets;
#endif
    }
    return;
  }
  ProofMsg proof;
  if (decode_proof(msg, len, proof))
    _packet_pacer.proofSent(route.profile, route.generation,
                            proof.manifest_id, proof.block_idx, now_ms);
}

void OtaManager::noteResponseFailed(const uint8_t* msg, uint16_t len,
    const OtaReplyRoute& route, uint32_t now_ms) {
  (void)now_ms;
  OtaPacketPacer::Key key;
  uint16_t bit, full_mask, bytes;
  bool deflated;
  if (responseDataKey(msg, len, route, key, bit, full_mask, deflated, bytes)) {
    if (!_packet_pacer.failed(key, bit)) return;
    for (uint8_t i = 0; i < _n_serve_jobs; ++i) {
      ServeJob& job = _serve_jobs[i];
      if (job.block == key.block && memcmp(job.mid, key.mid, 4) == 0 && job.route == route &&
          job.wire_v2 == ((key.format & 1u) != 0) &&
          job.extended_length == ((key.format & 2u) != 0))
        job.emitted_mask &= (uint16_t)~bit;
    }
    return;
  }
  ProofMsg proof;
  if (decode_proof(msg, len, proof))
    _packet_pacer.proofFailed(route.profile, route.generation,
                              proof.manifest_id, proof.block_idx);
}

bool OtaManager::handleReq(const uint8_t* m, uint16_t n) {
  ReqWindowMsg rq;
  if (!decode_req_window(m, n, rq)) return false;
  ServeView* v = resolve(rq.manifest_id);
  if (!v) return false;
  bool accepted = false;
  bool all_full = true;
  uint16_t first_full = UINT16_MAX;
  const uint32_t block_size = v->m.block_size();
  for (uint8_t i = 0; i < rq.n_items; i++) {
    const uint32_t idx = rq.items[i].block_idx;
    if (idx >= v->m.block_count) continue;
    uint32_t blen = block_size;
    const uint32_t off = idx * block_size;
    if (off + blen > v->m.payload_size) blen = v->m.payload_size - off;
    const bool wire_v2 = ota_req_is_v2(rq.items[i].want_mask);
    if (_request_route.direct && !wire_v2) continue;
    const bool allow_deflate = wire_v2 &&
        (rq.items[i].want_mask & OTA_REQ_V2_ALLOW_DEFLATE) != 0;
    const bool extended_length = wire_v2 &&
        ota_req_v2_extended_length(rq.items[i].want_mask);
    const bool block_requires_extended = v->m.block_size() > OTA_DATA_V2_LEGACY_MAX_ENCODED;
    if (wire_v2 && extended_length != block_requires_extended) continue;
    const uint16_t fragment_data = _request_route.direct ? OTA_DIRECT_FRAG_DATA :
        (wire_v2 ? OTA_FRAG_DATA_V2 : OTA_FRAG_DATA);
    const uint16_t valid_mask = frag_full_mask((blen + fragment_data - 1) / fragment_data);
    const uint16_t requested = wire_v2
        ? ota_req_v2_fragments(rq.items[i].want_mask) : rq.items[i].want_mask;
    const uint16_t want = (uint16_t)(requested & valid_mask);
    if (want != valid_mask) all_full = false;
    if (want != 0 && queueServeJob(v->m.merkle_root, (uint16_t)idx, want,
                                  wire_v2, allow_deflate, extended_length)) {
      accepted = true;
      _packet_pacer.bind(_request_route.profile, _request_route.generation);
      const uint8_t format = (wire_v2 ? 1u : 0u) | (extended_length ? 2u : 0u) |
          (_request_route.direct ? 4u : 0u);
      _packet_pacer.request(_request_route.profile, _request_route.generation,
          v->m.merkle_root, (uint16_t)idx, format, want, _now_ms, pacingGraceMs());
      if (want == valid_mask && idx < first_full) first_full = (uint16_t)idx;
    } else all_full = false;
  }
  if (accepted && all_full && first_full != UINT16_MAX)
    _packet_pacer.forwardRequest(_request_route.profile, _request_route.generation,
        v->m.merkle_root, first_full, _now_ms, 0);
  return accepted;
}

bool OtaManager::handleReqProof(const uint8_t* m, uint16_t n) {
  ReqProofMsg rp;
  if (!decode_req_proof(m, n, rp)) return false;
  ServeView* v = resolve(rp.manifest_id);
  if (!v || rp.block_idx >= v->m.block_count) return false;
  return queueServeJob(v->m.merkle_root, rp.block_idx, 0); // proof-only, or merge with queued DATA
}

void OtaManager::serviceEgress(OtaReplyRouteValid route_valid, void* route_ctx,
                              bool allow_source_reads) {
  if (_fstate == FETCHING && _fetch_route.profile < 2 && route_valid &&
      !route_valid(route_ctx, _fetch_route)) {
    failFetch(FETCH_ERROR_RADIO_SESSION);
  }
  // Metadata comes first so an older receiver gets every manifest fragment before its retry horizon. The
  // send callback supplies radio-queue backpressure, and a rejected fragment remains in this descriptor.
  if (allow_source_reads && serviceManifestEgress(route_valid, route_ctx)) return;

  // A proactive proof normally follows the final DATA fragment. If it was lost, or the source is older and
  // never sent one, issue the legacy proof request after a short grace. Stay RX-silent while another slot
  // still expects DATA, and restart the grace on every new packet, so this fallback cannot collide with a
  // legitimate multi-block response train. Admit at most one fallback per call.
  if (_fstate == FETCHING && !flightHasPendingData()
      && (uint32_t)(_now_ms - _fetch_wait_since_ms) >= proofGraceMs()) {
    for (uint8_t i = 0; i < OTA_FETCH_PIPELINE; i++) {
      ReassemblySlot& slot = _reasm[i];
      if (!slot.awaiting_proof || slot.proof_request_at == 0
          || (int32_t)(_now_ms - slot.proof_request_at) < 0) continue;
      if (requestSlot(i)) return;
      break;
    }
  }

  if (_n_serve_jobs == 0) return;
  ServeJob& job = _serve_jobs[0];
  if (route_valid && !route_valid(route_ctx, job.route)) {
    popServeJob();
    return;
  }
  // Only prepare responses for the loaded block during physical TX. A
  // synchronous host read here could delay servicing TxDone for this frame.
  if (!allow_source_reads && !_serve_block_loaded) return;
  ServeView* v = resolve(job.mid);
  if (!v || job.block >= v->m.block_count) {
    popServeJob();
    return;
  }

  if (job.pending_mask != 0) {
    const bool was_loaded = _serve_block_loaded;
    if (!_serve_block_loaded && !loadActiveServeBlock()) {
      popServeJob();
      return;
    }
#if OTA_BOUNDED_SOURCE_PROOFS
    // Warm proof metadata while DATA waits behind radio backpressure. Never
    // combine this new read with the existing payload load in the same pass.
    if (allow_source_reads && was_loaded && v == &_srcv) {
      BoundedSourceProof* workspace = ensureSourceProofs();
      if (!workspace || !workspace->bind(_srcv_rdctx.src, _srcv_rdctx.idx,
          _src_leaves_off, v->m.block_count, v->m.merkle_root) ||
          workspace->prepare() == BoundedSourceProof::Step::Failed) {
        popServeJob(); return;
      }
    }
#else
    (void)was_loaded;
#endif
    const uint16_t fragment_data = job.route.direct ? OTA_DIRECT_FRAG_DATA :
        (job.wire_v2 ? OTA_FRAG_DATA_V2 : OTA_FRAG_DATA);
    const uint16_t valid_mask = frag_full_mask(
        (_serve_wire_len + fragment_data - 1u) / fragment_data);
    job.pending_mask &= valid_mask;
    if (job.pending_mask == 0) {
      job.proof_ready_at = job.route.direct ? 0 : armedDeadline(_now_ms, proofEgressGapMs());
      return;
    }
    uint8_t fragment = 0;
    while (fragment < 16 && !(job.pending_mask & (1u << fragment))) fragment++;
    uint32_t frag_off = (uint32_t)fragment * fragment_data;
    if (fragment >= 16 || frag_off >= _serve_wire_len) {
      job.pending_mask = 0;
      return;
    }
    uint32_t frag_len = _serve_wire_len - frag_off;
    if (frag_len > fragment_data) frag_len = fragment_data;
    DataMsg dm;
    memcpy(dm.manifest_id, job.mid, 4);
    dm.block_idx = job.block;
    uint8_t v2_data[OTA_DATA_V2_STREAM_ID_BYTES + OTA_DIRECT_FRAG_DATA];
    if (job.wire_v2) {
      const bool packed = job.extended_length
          ? ota_data_v2_pack_extended(fragment, _serve_wire_len, dm.frag_off)
          : ota_data_v2_pack(fragment, _serve_wire_len, _serve_wire_deflated, dm.frag_off);
      if (!packed) {
        popServeJob();
        return;
      }
      memcpy(v2_data, _serve_wire_id, OTA_DATA_V2_STREAM_ID_BYTES);
      memcpy(v2_data + OTA_DATA_V2_STREAM_ID_BYTES, _serve_wire_block + frag_off, frag_len);
      dm.data = v2_data;
      dm.data_len = (uint16_t)(OTA_DATA_V2_STREAM_ID_BYTES + frag_len);
    } else {
      dm.frag_off = (uint16_t)frag_off;
      dm.data = _serve_block + frag_off;
      dm.data_len = (uint16_t)frag_len;
    }
    uint8_t b[OTA_DIRECT_MESSAGE_MAX];
    const uint16_t message_len = encode_data(b, sizeof(b), dm);
    if (emit(b, message_len, false, &job.route)) {
      OtaPacketPacer::Key key;
      uint16_t sent_bit, full_mask, bytes;
      bool deflated;
      if (responseDataKey(b, message_len, job.route, key, sent_bit, full_mask, deflated, bytes))
        _packet_pacer.queued(key, full_mask, sent_bit);
      const uint16_t bit = (uint16_t)(1u << fragment);
      job.pending_mask &= (uint16_t)~bit;
      job.emitted_mask |= bit;
      if (job.pending_mask == 0) {
        // Legacy receivers transmit REQ_PROOF as soon as the last DATA fragment arrives. Do not admit our
        // proactive proof into the radio queue at the same instant: the two half-duplex transmissions would
        // collide and force the receiver onto its multi-second retry tick. Include every response that the
        // adapter can already have admitted ahead of this proof, then retain a bounded fast-link floor.
        job.proof_ready_at = job.route.direct ? 0 : armedDeadline(_now_ms, proofEgressGapMs());
      }
    }
    return;
  }

  // An explicit legacy REQ_PROOF proves that the source has returned to RX and bypasses the proactive delay.
  // A newer receiver sends no request unless the proof was lost, so its normal proactive path waits for the
  // radio-aware gap and remains compatible with the existing proof-grace deadline.
  if (!job.proof_requested && job.proof_ready_at != 0
      && (int32_t)(_now_ms - job.proof_ready_at) < 0) return;

  uint8_t proof[32 * 4];
  uint8_t np = 0;
#if OTA_BOUNDED_SOURCE_PROOFS
  if (v == &_srcv) {
    BoundedSourceProof* workspace = ensureSourceProofs();
    if (!workspace || !workspace->bind(_srcv_rdctx.src, _srcv_rdctx.idx,
        _src_leaves_off, v->m.block_count, v->m.merkle_root)) { popServeJob(); return; }
    _source_buffer_used_at = _now_ms;
    const auto step = workspace->proof(job.block, proof, np, allow_source_reads);
    if (step == BoundedSourceProof::Step::Pending) return;
    if (step == BoundedSourceProof::Step::Failed) { popServeJob(); return; }
  } else
#endif
  {
    np = merkle_gen_proof(v->m.leaves, v->m.block_count, job.block, v->scratch, proof);
  }
  ProofMsg pm;
  memcpy(pm.manifest_id, job.mid, 4);
  pm.block_idx = job.block;
  pm.n_proof = np;
  pm.proof = proof;
  uint8_t b[MAX_PACKET_PAYLOAD];
  if (emit(b, encode_proof(b, sizeof(b), pm), false, &job.route)) popServeJob();
}

// ---------------- fetch ----------------

// A source's set digest is the lifetime of its catalog rows. When that digest changes (or the source table
// evicts the source), remove only that seeder's association from every row and recompute aggregate progress.
// Rows with no remaining source disappear, so numeric/MID selection cannot target firmware nobody offers.
void OtaManager::invalidateCatalogSeeder(const uint8_t* seeder) {
  if (!seeder) return;
  CatRow* catalog = catalogData();
  for (uint16_t i = 0; i < _n_cat; ) {
    CatRow& row = catalog[i];
    int found = -1;
    for (uint8_t k = 0; k < row.n_seeders; k++) {
      if (memcmp(row.seeders[k], seeder, 4) == 0) { found = k; break; }
    }
    if (found < 0) { i++; continue; }
    for (uint8_t k = (uint8_t)found + 1; k < row.n_seeders; k++) {
      memcpy(row.seeders[k - 1], row.seeders[k], 4);
      row.seeder_have[k - 1] = row.seeder_have[k];
      row.seeder_last_ms[k - 1] = row.seeder_last_ms[k];
    }
    row.n_seeders--;
    if (row.n_seeders == 0) {
      for (uint16_t j = i + 1; j < _n_cat; j++) catalog[j - 1] = catalog[j];
      _n_cat--;
      continue;
    }
    row.have_max = 0;
    row.last_ms = 0;
    for (uint8_t k = 0; k < row.n_seeders; k++) {
      if (row.seeder_have[k] > row.have_max) row.have_max = row.seeder_have[k];
      if (k == 0 || (uint32_t)(_now_ms - row.seeder_last_ms[k])
          < (uint32_t)(_now_ms - row.last_ms)) row.last_ms = row.seeder_last_ms[k];
    }
    i++;
  }
  releaseSmallCatalog();
}

// A tiny per-node BEACON: record the source; ask it for its catalog (OTA_QUERY) only when we're
// interested AND its set-digest is one we haven't catalogued yet (so a stable mesh is query-free).
void OtaManager::handleAdv(const uint8_t* m, uint16_t n) {
  AdvMsg a;
  if (!decode_adv(m, n, a)) return;
  bool have_sid = (_seeder_id[0] | _seeder_id[1] | _seeder_id[2] | _seeder_id[3]) != 0;
  if (have_sid && memcmp(a.seeder_id, _seeder_id, 4) == 0) return;   // our own beacon, re-flooded
  if (a.n_motas == 0) {                                             // source explicitly withdrew its set
    invalidateCatalogSeeder(a.seeder_id);
    for (uint8_t i = 0; i < _n_src; i++) {
      if (memcmp(_sources[i].seeder, a.seeder_id, 4) != 0) continue;
      for (uint8_t j = i + 1; j < _n_src; j++) _sources[j - 1] = _sources[j];
      _n_src--;
      break;
    }
    return;
  }

  int slot = -1, lru = 0;                                            // find/insert the source (LRU evict)
  for (int i = 0; i < _n_src; i++) {
    if (memcmp(_sources[i].seeder, a.seeder_id, 4) == 0) { slot = i; break; }
    // Compare elapsed ages: raw millis ordering reverses when uptime wraps.
    if ((uint32_t)(_now_ms - _sources[i].last_ms)
        > (uint32_t)(_now_ms - _sources[lru].last_ms)) lru = i;
  }
  bool fresh = (slot < 0);
  if (fresh) {
    // Passive HAVE traffic can leave rows for a source before its beacon is retained. Start its advertised
    // digest with a clean association, and purge the evicted source when the fixed source table is full.
    invalidateCatalogSeeder(a.seeder_id);
    if (_n_src < OTA_MAX_SOURCES) slot = _n_src++;
    else {
      invalidateCatalogSeeder(_sources[lru].seeder);
      slot = lru;
    }
    _sources[slot] = Source{};
  }
  Source& s = _sources[slot];
  bool changed = fresh || memcmp(s.digest, a.set_digest, 4) != 0;
  if (changed && !fresh) invalidateCatalogSeeder(s.seeder);
  memcpy(s.seeder, a.seeder_id, 4); memcpy(s.digest, a.set_digest, 4);
  s.n_motas = a.n_motas; s.last_ms = _now_ms;
  if (changed) {
    s.have_catalog = false;
    s.have_total = 0;
    s.have_mask = 0;
    s.query_pending = false;
    s.query_owned = false;
    s.query_retries = 0;
    s.query_retry_at = 0;
  }

  // interested = auto-fetch enabled, or a manual pull/want is pending. (Browsing queries via queryAll().)
  bool interested = _archive_interest || (_autofetch != AUTOFETCH_OFF) ||
                    _have_desired_mid || _desired_target;
  if (interested && !s.have_catalog) {
    // A fresh ADV is also a new opportunity after the bounded retry series was exhausted.
    if (s.query_retries >= OTA_CATALOG_MAX_RETRY) {
      s.query_retries = 0;
      s.query_retry_at = 0;
      s.query_owned = false;
    }
    scheduleQuery(a.seeder_id, a.set_digest);  // jittered + suppressible
  }
}

// Schedule a catalog query after a random jitter (id +/ digest, so neighbours pick different delays). The
// node with the shortest jitter sends; the rest overhear that QUERY (or the broadcast HAVE) and suppress.
void OtaManager::scheduleQuery(const uint8_t* seeder, const uint8_t* digest) {
  for (uint8_t i = 0; i < _n_src; i++) {
    Source& s = _sources[i];
    if (memcmp(s.seeder, seeder, 4) != 0 || memcmp(s.digest, digest, 4) != 0) continue;
    if (s.query_pending || s.have_catalog ||
        (s.query_owned && s.query_retry_at && (int32_t)(_now_ms - s.query_retry_at) < 0)) return;
    uint32_t j = (rd_u32le(seeder) ^ rd_u32le(digest) ^ rd_u32le(_seeder_id)) % OTA_QUERY_SPREAD_MS;
    s.query_at = _now_ms + pacedDelay(OTA_QUERY_MIN_MS + j);
    s.query_pending = true;
    s.query_owned = true;
    return;
  }
}

bool OtaManager::sendQuery(const uint8_t* seeder, const uint8_t* digest, uint32_t filter_target,
                           uint32_t want_fragments) {
  QueryMsg q;
  memcpy(q.seeder_id, seeder, 4); memcpy(q.set_digest, digest, 4);
  q.filter_target = filter_target; q.want_fragments = want_fragments;
  uint8_t b[24];
  return emit(b, encode_query(b, sizeof(b), q), true); // FLOODED so neighbours overhear it and suppress
}

// User-initiated browse (`ota neighbors`): immediately ask every incomplete/changed source. A complete
// digest-tagged catalog is already current, so paging through a 255-row list must not re-flood it each time.
void OtaManager::queryAll() {
  _catalog_browse_requested = true;
  for (uint8_t i = 0; i < _n_src; i++) {
    Source& s = _sources[i];
    if (s.have_catalog) continue;
    s.query_pending = true;
    s.query_at = _now_ms;
    s.query_owned = true;
    s.query_retries = 0;
    s.query_retry_at = 0;
    uint32_t want = 0;
    if (s.have_total) {
      uint32_t full = s.have_total >= 32 ? UINT32_MAX : ((1UL << s.have_total) - 1);
      want = full & ~s.have_mask;
    }
    if (sendQuery(s.seeder, s.digest, 0, want)) {
      s.query_pending = false;
      s.query_retry_at = armedDeadline(_now_ms, retryDelay(OTA_CATALOG_RETRY_MS));
    }
  }
}

// A catalog reply: record each mOTA (deduped by mid; distinct-source count for the UI), and if a row
// matches our fetch interest (auto-fetch own-target, or a pending pull/want), begin fetching it.
void OtaManager::handleHave(const uint8_t* m, uint16_t n) {
  HaveMsg hv;
  if (!decode_have(m, n, hv)) return;
  if (hv.frag_total == 0 || hv.frag_total > OTA_HAVE_MAX_FRAGMENTS || hv.frag_idx >= hv.frag_total) return;
  bool have_sid = (_seeder_id[0] | _seeder_id[1] | _seeder_id[2] | _seeder_id[3]) != 0;
  if (have_sid && memcmp(hv.seeder_id, _seeder_id, 4) == 0) return;   // our own catalog
  // Once a newer beacon changed this source's digest, delayed HAVE fragments from its old set must not
  // resurrect rows we just invalidated. Unknown sources remain cacheable because HAVE is broadcast/passive.
  for (uint8_t i = 0; i < _n_src; i++) {
    if (memcmp(_sources[i].seeder, hv.seeder_id, 4) != 0) continue;
    if (memcmp(_sources[i].digest, hv.set_digest, 4) != 0) return;
    break;
  }
  // PASSIVE: every node caches rows it overhears. Only complete canonical pages
  // count toward discovery: filtered replies have the same fragment positions,
  // but omit rows and cannot suppress a later unfiltered query for those pages.
  const uint8_t per = (uint8_t)((MAX_PACKET_PAYLOAD - 12) / OTA_HAVE_ROW_BYTES);
  for (uint8_t i = 0; i < _n_src; i++) {
    Source& s = _sources[i];
    if (memcmp(s.seeder, hv.seeder_id, 4) != 0 || memcmp(s.digest, hv.set_digest, 4) != 0) continue;
    const uint8_t total = (uint8_t)((s.n_motas + per - 1) / per);
    if (s.have_total != total) {
      s.have_total = total;
      s.have_mask = 0;
      s.have_catalog = false;
    }
    if (hv.frag_total == total && hv.frag_idx < total) {
      const uint16_t remaining = s.n_motas - (uint16_t)hv.frag_idx * per;
      const uint8_t expected_rows = remaining < per ? (uint8_t)remaining : per;
      if (hv.n_rows == expected_rows) s.have_mask |= 1UL << hv.frag_idx;
    }
    uint32_t full = total >= 32 ? UINT32_MAX : ((1UL << total) - 1);
    s.have_catalog = s.have_mask == full;
    if (s.have_catalog) {
      s.query_pending = false;
      s.query_owned = false;
      s.query_retries = 0;
      s.query_retry_at = 0;
    } else {
      s.query_retry_at = armedDeadline(_now_ms, retryDelay(OTA_CATALOG_RETRY_MS));
    }
  }
  for (uint8_t r = 0; r < hv.n_rows && hv.rows; r++) {
    const uint8_t* row = hv.rows + (uint32_t)r * OTA_HAVE_ROW_BYTES;
    const uint8_t* mid = row;
    uint32_t target = rd_u32le(row + 4), fwver = rd_u32le(row + 8);
    uint8_t codec = row[12], flags = row[13];
    if (flags & ~MFLAG_KNOWN) continue;
    uint32_t have_count = rd_u16le(row + 14);   // this source's progress
    CatRow* catalog = catalogData();
    int slot = -1, lru = 0;                                           // upsert into the catalog (dedup by mid)
    for (int i = 0; i < _n_cat; i++) {
      if (memcmp(catalog[i].mid, mid, 4) == 0) { slot = i; break; }
      if ((uint32_t)(_now_ms - catalog[i].last_ms)
          > (uint32_t)(_now_ms - catalog[lru].last_ms)) lru = i;
    }
    if (slot < 0) {
      if (_n_cat >= catalogCapacity() && expandCatalog()) catalog = catalogData();
      if (_n_cat < catalogCapacity()) slot = _n_cat++;
      else {
        slot = lru;
        // A page is no longer complete when an LRU replacement loses any of
        // its rows. An eventual explicit browse must request those pages too,
        // instead of expanding a cache whose old holes remain suppressed.
        const CatRow& evicted = catalog[slot];
        for (uint8_t source = 0; source < _n_src; ++source) {
          for (uint8_t seeder = 0; seeder < evicted.n_seeders; ++seeder) {
            if (memcmp(_sources[source].seeder, evicted.seeders[seeder], 4) == 0) {
              _sources[source].have_mask = 0;
              _sources[source].have_catalog = false;
              break;
            }
          }
        }
      }
      catalog[slot] = CatRow{};
      memcpy(catalog[slot].mid, mid, 4);
      memcpy(catalog[slot].seeders[0], hv.seeder_id, 4);
      catalog[slot].seeder_have[0] = (uint16_t)have_count;
      catalog[slot].seeder_last_ms[0] = _now_ms;
      catalog[slot].n_seeders = 1;
    } else {
      CatRow& cc = catalog[slot];                                    // count DISTINCT sources (no double-count)
      int known = -1;
      for (uint8_t k = 0; k < cc.n_seeders; k++)
        if (memcmp(cc.seeders[k], hv.seeder_id, 4) == 0) { known = k; break; }
      if (known < 0 && cc.n_seeders < OTA_CAT_SEEDERS) {
        known = cc.n_seeders++;
        memcpy(cc.seeders[known], hv.seeder_id, 4);
      }
      if (known >= 0) {
        cc.seeder_have[known] = (uint16_t)have_count;
        cc.seeder_last_ms[known] = _now_ms;
      }
    }
    CatRow& c = catalog[slot];
    c.target_id = target; c.fw_version = fwver; c.codec = codec; c.flags = flags;
    c.have_max = 0; c.last_ms = 0;
    for (uint8_t k = 0; k < c.n_seeders; k++) {
      if (c.seeder_have[k] > c.have_max) c.have_max = c.seeder_have[k];
      if (k == 0 || (uint32_t)(_now_ms - c.seeder_last_ms[k])
          < (uint32_t)(_now_ms - c.last_ms)) c.last_ms = c.seeder_last_ms[k];
    }
    if (wantRow(mid, target, fwver, codec, flags)) startFetch(mid, target);
  }
}

void OtaManager::deferCatalog(const uint8_t mid[4], uint32_t until_ms) {
  if (!mid) return;
  CatRow* catalog = catalogData();
  for (uint8_t i = 0; i < _n_cat; i++) {
    if (memcmp(catalog[i].mid, mid, 4) == 0) {
      catalog[i].retry_after_ms = until_ms;
      return;
    }
  }
}

bool OtaManager::wantRow(const uint8_t* mid, uint32_t target, uint32_t fw_version,
                         uint8_t codec, uint8_t flags) const {
  if (!_fetch || _fstate == FETCHING || _fstate == WANT_MANIFEST
      || _fstate == WANT_LEAVES || _fstate == VERIFYING_STAGED
      || _fstate == PAUSED) return false;  // busy
  if (_fstate == COMPLETE && memcmp(mid, _fid, 4) == 0) return false;             // already have it
  if (flags & ~MFLAG_KNOWN) return false;
  if (!_archive_fetch && !fetchCodecOk(codec, flags, _have_desired_mid))
    return false;                                                                 // can't or must not apply this class
  if (_have_desired_mid)                                                          // manual pull of a specific mid
    return memcmp(mid, _desired_mid, 4) == 0 && (_desired_target == 0 || target == _desired_target);
  if (_desired_target) return target == _desired_target;                          // cross-target want (role switch)
  if (_autofetch == AUTOFETCH_OFF) return false;                                  // discover only
  if (_auto_failure_delay &&
      (uint32_t)(_now_ms - _auto_failure_at) < _auto_failure_delay) return false;
  const uint32_t auto_target = _migration_target ? _migration_target : _target;
  if (target != auto_target) return false;                                        // own target or one-way successor
  if (_autofetch == AUTOFETCH_SIGNED && !(flags & MFLAG_SIGNED)) return false;    // signed-only policy
  if (_enforce_auto_version &&
      !ota_trusted_auto_version_allows(_running_fw_version, fw_version)) return false;
  return true;
}

void OtaManager::clearReassemblySlot(uint8_t slot) {
  if (slot >= OTA_FETCH_PIPELINE) return;
  _reasm[slot].block = NO_BLOCK;
  _reasm[slot].mask = 0;
  _reasm[slot].need = 0;
  _reasm[slot].awaiting_proof = false;
  _reasm[slot].proof_failed = false;
  _reasm[slot].proof_request_at = 0;
  _reasm[slot].encoded_len = 0;
  _reasm[slot].wire_v2 = false;
  _reasm[slot].deflated = false;
  memset(_reasm[slot].stream_id, 0, sizeof(_reasm[slot].stream_id));
  _reasm[slot].wire_stalls = 0;
}

// Forget all blocks currently being reassembled or awaiting proofs.
void OtaManager::clearReassembly() {
  _receive_cadence.reset();
  for (uint8_t slot = 0; slot < OTA_FETCH_PIPELINE; slot++) clearReassemblySlot(slot);
  _retry_slot = 0;
  _req_count = 0;
  _pipeline_width = OTA_FETCH_PIPELINE_INITIAL;
  _flight_dirty = false;
  _flight_request_pending = false;
  _gfsk_direct_proven = false;
  _gfsk_direct_retry_pending = false;
  _gfsk_recovery_attempts = 0;
  _gfsk_last_progress_at = _now_ms;
  noteFetchActivity();
}

bool OtaManager::anyWireDataReceived() const {
  for (uint8_t slot = 0; slot < OTA_FETCH_PIPELINE; slot++) {
    if (_reasm[slot].block != NO_BLOCK && _reasm[slot].mask != 0) return true;
  }
  return false;
}

void OtaManager::downgradeWireToLegacy(WireFallback reason) {
  if (!_wire_v2_session) return;
#if OTA_TRANSFER_DIAGNOSTICS
  _wire_stats.fallback = reason;
  if (_wire_stats.fallbacks != UINT16_MAX) ++_wire_stats.fallbacks;
#endif
  (void)reason;
  _receive_cadence.reset();
  if (_direct_session) downgradeDirectTransport();
  _wire_v2_session = false;
  _wire_v2_confirmed = false;
  _wire_allow_deflate = false;
  _wire_empty_stalls = 0;
  for (uint8_t i = 0; i < OTA_FETCH_PIPELINE; i++) {
    ReassemblySlot& slot = _reasm[i];
    if (slot.block == NO_BLOCK) continue;
    slot.mask = 0;
    slot.need = frag_full_mask((blockLen(slot.block) + OTA_FRAG_DATA - 1) / OTA_FRAG_DATA);
    slot.awaiting_proof = false;
    slot.proof_request_at = 0;
    slot.encoded_len = 0;
    slot.wire_v2 = false;
    slot.deflated = false;
    memset(slot.stream_id, 0, sizeof(slot.stream_id));
    slot.wire_stalls = 0;
  }
  OTA_DBG("OTA: source uses legacy 160-byte DATA geometry\n");
}

void OtaManager::downgradeDirectTransport() {
  if (!_direct_session) return;
  _receive_cadence.reset();
  invalidateDirectTransport();
  _direct_session = false;
  _direct_confirmed = false;
  _fetch_route.direct = false; // keep the original physical session binding
  _wire_v2_confirmed = false;
  _wire_empty_stalls = 0;
  for (uint8_t i = 0; i < OTA_FETCH_PIPELINE; ++i) {
    const uint32_t block = _reasm[i].block;
    clearReassemblySlot(i);
    if (block == NO_BLOCK) continue;
    _reasm[i].block = block;
    const uint16_t fragment_data = fetchFragmentData();
    _reasm[i].need = frag_full_mask((blockLen(block) + fragment_data - 1u) / fragment_data);
  }
  _flight_dirty = true;
  OTA_DBG("OTA: direct source unavailable; retain blocks and use routed DATA geometry\n");
}

int OtaManager::findReassemblySlot(uint32_t block) const {
  for (uint8_t slot = 0; slot < OTA_FETCH_PIPELINE; slot++) {
    if (_reasm[slot].block == block) return slot;
  }
  return -1;
}

int OtaManager::findEmptyReassemblySlot() const {
  for (uint8_t slot = 0; slot < _pipeline_width; slot++) {
    if (_reasm[slot].block == NO_BLOCK) return slot;
  }
  return -1;
}

uint8_t OtaManager::activePipelineSlots() const {
  uint8_t active = 0;
  for (uint8_t slot = 0; slot < OTA_FETCH_PIPELINE; slot++) {
    if (_reasm[slot].block != NO_BLOCK) active++;
  }
  return active;
}

bool OtaManager::flightHasPendingData() const {
  for (uint8_t slot = 0; slot < OTA_FETCH_PIPELINE; slot++) {
    if (_reasm[slot].block != NO_BLOCK && !_reasm[slot].awaiting_proof) return true;
  }
  return false;
}

static uint8_t count_mask_bits(uint16_t mask) {
  uint8_t count = 0;
  while (mask) { count += (uint8_t)(mask & 1u); mask >>= 1; }
  return count;
}

uint32_t OtaManager::retryServiceIntervalMs(uint32_t physical_interval_ms) const {
  uint32_t observed = observedDataIntervalMs();
  // Observations already include the sender's pacing. Undo our later retry
  // scaling here so a deliberate slow setting is not applied twice.
  if (_speed < 1.0f) observed = (uint32_t)ceil((double)observed * _speed);
  return observed > physical_interval_ms ? observed : physical_interval_ms;
}

uint32_t OtaManager::fetchRetryTimeoutMs() const {
  if (_radio_packet_airtime_ms == 0) return retryDelay(OTA_FETCH_RETRY_FALLBACK_MS);

  // Estimate every packet still owed in the current flight, plus the recovery request itself. DATA uses
  // the measured maximum packet airtime; smaller REQ/PROOF packets are deliberately overestimated. Each
  // packet must traverse the source+relay path and each transmitter is paced by its configured duty budget.
  uint32_t packets = 1;
  uint8_t active = 0;
  for (uint8_t slot_index = 0; slot_index < OTA_FETCH_PIPELINE; slot_index++) {
    const ReassemblySlot& slot = _reasm[slot_index];
    if (slot.block == NO_BLOCK) continue;
    active++;
    packets += slot.awaiting_proof ? 1u
        : (uint32_t)count_mask_bits((uint16_t)(slot.need & ~slot.mask)) + 1u;
  }
  if (active == 0) {
    const uint32_t fragment_data = fetchFragmentData();
    const uint32_t fragments = (_fbs + fragment_data - 1) / fragment_data;
    packets += (fragments + 1) * _pipeline_width;
  }
  uint32_t path_transmissions = _observed_path_transmissions;
  if (path_transmissions == 0) path_transmissions = (uint32_t)_max_hops + 1u;
  uint64_t physical_interval = (uint64_t)_radio_packet_airtime_ms * path_transmissions;
  physical_interval = (physical_interval * _tx_spacing_permille + 999u) / 1000u;
  const uint32_t interval = retryServiceIntervalMs(
      physical_interval > UINT32_MAX ? UINT32_MAX : (uint32_t)physical_interval);
  const bool partial = _observed_path_transmissions != 0 && anyWireDataReceived();
  const bool fast_partial = partial && fastGfskRecoveryActive();
  const uint32_t guard = fast_partial && OTA_FETCH_RETRY_GUARD_MS > 150u
      ? 150u : OTA_FETCH_RETRY_GUARD_MS;
  uint64_t service = (uint64_t)packets * interval;
  service = (service * 5u + 3u) / 4u;                    // 25% CAD/relay contention allowance
  service += guard;
  uint64_t floor = OTA_FETCH_RETRY_MIN_MS;
  if (partial) {
    // A valid fragment proves this source has already answered the current flight.
    // Missing-fragment requests need not inherit the five-second allowance for
    // an unanswered host/relay request. Four full-packet service intervals cover
    // queued DATA/proof/turnaround; measured airtime and the observed path raise
    // the floor automatically on slower or relayed links.
    uint64_t partial_floor = (uint64_t)interval * 4u;
    partial_floor += guard;
    // A direct GFSK source has already answered this flight. Keep the measured
    // service and turnaround allowance, but recover a single lost packet sooner.
    const uint32_t gfsk_minimum = fast_partial ? 300u : 750u;
    const uint32_t minimum = _gfsk_recovery_enabled && _direct_confirmed
        && OTA_FETCH_RETRY_PARTIAL_MIN_MS > gfsk_minimum
        ? gfsk_minimum : OTA_FETCH_RETRY_PARTIAL_MIN_MS;
    if (partial_floor < minimum) partial_floor = minimum;
    if (partial_floor < floor) floor = partial_floor;
  }
  if (service < floor) service = floor;
  uint32_t maximum = OTA_FETCH_RETRY_MAX_MS;
  if (_gfsk_recovery_enabled && _direct_confirmed && maximum > OTA_FETCH_RETRY_MIN_MS) {
    // A late packet can briefly inflate the measured cadence for a flight.
    // On a proven direct GFSK link, retry after an unanswered-flight budget
    // instead of waiting tens of seconds for that gap to repeat.
    maximum = OTA_FETCH_RETRY_MIN_MS;
  }
  if (service > maximum) service = maximum;
  return retryDelay((uint32_t)service);
}

uint32_t OtaManager::proofGraceMs() const {
  if (_radio_packet_airtime_ms == 0) return retryDelay(OTA_PROOF_GRACE_MS);
  uint32_t path_transmissions = _observed_path_transmissions;
  if (path_transmissions == 0) path_transmissions = (uint32_t)_max_hops + 1u;
  uint64_t grace = (uint64_t)_radio_packet_airtime_ms * path_transmissions;
  grace = (grace * _tx_spacing_permille + 999u) / 1000u;
  grace = retryServiceIntervalMs(grace > UINT32_MAX ? UINT32_MAX : (uint32_t)grace);
  grace += 100u;
  if (grace < OTA_PROOF_GRACE_MS) grace = OTA_PROOF_GRACE_MS;
  if (grace > OTA_FETCH_RETRY_MAX_MS) grace = OTA_FETCH_RETRY_MAX_MS;
  return retryDelay((uint32_t)grace);
}

void OtaManager::finishFlight() {
  if (_gfsk_recovery_enabled && !_direct_session && _gfsk_direct_retry_pending) {
    // A fallback flight proved that the path is responding again. Make one
    // new direct probe at the flight boundary instead of staying on raw DATA.
    _gfsk_direct_retry_pending = false;
    restartGfskWire(true);
    if (_direct_session) {
      _pipeline_width = OTA_FETCH_PIPELINE_INITIAL;
      _flight_dirty = false;
      return;
    }
  }
  const uint8_t old_width = _pipeline_width;
  if (_flight_dirty) {
    if (_pipeline_width > OTA_FETCH_PIPELINE_INITIAL) {
      _pipeline_width = (uint8_t)((_pipeline_width + 1u) / 2u);
      if (_pipeline_width < OTA_FETCH_PIPELINE_INITIAL) _pipeline_width = OTA_FETCH_PIPELINE_INITIAL;
    }
  } else if (_pipeline_width < OTA_FETCH_PIPELINE) {
    _pipeline_width++;
  }
  if (_pipeline_width != old_width) {
    OTA_DBG("OTA: adaptive flight %s to %u/%u\n", _flight_dirty ? "shrunk" : "grew",
            (unsigned)_pipeline_width, (unsigned)OTA_FETCH_PIPELINE);
  }
  _flight_dirty = false;
}

void OtaManager::notePipelineStall() {
  if (!_flight_dirty) {
    OTA_DBG("OTA: adaptive flight recovery at width %u/%u\n",
            (unsigned)_pipeline_width, (unsigned)OTA_FETCH_PIPELINE);
  }
  _flight_dirty = true;
}

bool OtaManager::blockInPipeline(uint32_t block) const {
  return findReassemblySlot(block) >= 0;
}

bool OtaManager::fetchActive() const {
  return _fstate == FETCHING || _fstate == WANT_MANIFEST || _fstate == WANT_LEAVES
      || _fstate == VERIFYING_STAGED || _fstate == PAUSED;
}

void OtaManager::clearFetchIntent() {
  _desired_target = 0;
  _have_desired_mid = false;
  memset(_desired_mid, 0, sizeof(_desired_mid));
  _fexpected_target = 0;
}

void OtaManager::releaseBorrowedPages() {
#if defined(OTA_SETTINGS_SPILL) && defined(OTA_HYBRID_RAM_STORE) && defined(NRF52_PLATFORM)
  // A failed or cancelled hybrid transfer is never resumable after reset.
  if (_fetch && ota_settings().owner) _fetch->clear();
#endif
}

void OtaManager::failFetch(FetchError error) {
  invalidateDirectTransport();
  if (_gfsk_recovery_enabled && _fstate == FETCHING && _have && !_gfsk_recovery_attempts
      && (error == FETCH_ERROR_RADIO_SESSION || error == FETCH_ERROR_DATA_TIMEOUT)) {
    _fetch->checkpoint();
  }
  if (error == FETCH_ERROR_STORAGE && _fetch && _fetch->canReconnect()
      && pauseFetchForDisconnect()) return;
  if (!_have_desired_mid && _desired_target == 0 && !_archive_fetch) {
    // Global as well as per-image: changing a forged MID must not bypass the
    // cooldown. Explicit operator pulls retain their intentional override.
    _auto_failure_at = _now_ms;
    if (_auto_failure_delay == 0) _auto_failure_delay = OTA_AUTOFETCH_FAILURE_BACKOFF_MS;
    else if (_auto_failure_delay > OTA_AUTOFETCH_FAILURE_MAX_BACKOFF_MS / 2u)
      _auto_failure_delay = OTA_AUTOFETCH_FAILURE_MAX_BACKOFF_MS;
    else _auto_failure_delay *= 2u;
  }
  releaseBorrowedPages();
  _fetch_error = error;
  _fstate = FAILED;
  _paused_from = IDLE;
  clearReassembly();
  freeLeaves();
  _validate = false;
  _archive_fetch = false;
  clearFetchIntent();
}

void OtaManager::set_gfsk_recovery(bool enabled, bool fast_partial_retry) {
  if (!enabled && _gfsk_recovery_enabled && _fstate == FETCHING)
    failFetch(FETCH_ERROR_RADIO_SESSION);
  _gfsk_recovery_enabled = enabled;
  _gfsk_fast_partial_retry = enabled && fast_partial_retry;
}

void OtaManager::completeFetch() {
  invalidateDirectTransport();
  _auto_failure_delay = 0;
  _fetch_error = FETCH_ERROR_NONE;
  _fstate = COMPLETE;
#if defined(OTA_SETTINGS_SPILL) && defined(OTA_HYBRID_RAM_STORE) && defined(NRF52_PLATFORM)
  // A lost manual installer must not keep InternalFS read-only indefinitely.
  if (ota_settings().owner) noteFetchActivity();
#endif
  _paused_from = IDLE;
  _validate = false;
  _archive_fetch = false;
  clearFetchIntent();
}

OtaManager::PullResult OtaManager::pull(const uint8_t* mid, uint32_t target, bool validate) {
  if (!mid) return PULL_BAD_MID;
  if (!_fetch) return PULL_NO_STORE;
  if (fetchActive()) return PULL_BUSY;
  _archive_fetch = false;
  _desired_target = target;
  memcpy(_desired_mid, mid, sizeof(_desired_mid));
  _have_desired_mid = true;
  reDiscover();
  PullResult result = startFetch(mid, target, validate);
  if (result != PULL_STARTED && result != PULL_RESUMED) clearFetchIntent();
  return result;
}

OtaManager::PullResult OtaManager::pull_archive(const uint8_t* mid, uint32_t target, bool validate) {
  if (!mid) return PULL_BAD_MID;
  if (!_fetch) return PULL_NO_STORE;
  if (fetchActive()) return PULL_BUSY;
  _archive_fetch = true;
  _desired_target = target;
  memcpy(_desired_mid, mid, sizeof(_desired_mid));
  _have_desired_mid = true;
  reDiscover();
  PullResult result = startFetch(mid, target, validate);
  if (result != PULL_STARTED && result != PULL_RESUMED) {
    _archive_fetch = false;
    clearFetchIntent();
  }
  return result;
}

// Begin (or resume) fetching a chosen mid: try a staged-partial resume first, else request the manifest.
OtaManager::PullResult OtaManager::startFetch(const uint8_t* mid, uint32_t target, bool validate) {
  if (!mid) return PULL_BAD_MID;
  if (!_fetch) return PULL_NO_STORE;
#ifdef MOTA_BOOT_SLOTS_SUPPORTED
  if (ota_slot_upload_busy() || (!_archive_fetch && ota_dual_boot_selection_pending())) return PULL_BUSY;
#endif
  if (fetchActive()) return PULL_BUSY;
  _fetch_error = FETCH_ERROR_NONE;
  _wire_v2_session = _wire_v2_enabled;
  _wire_v2_confirmed = false;
  _wire_allow_deflate = _wire_v2_session && _deflate_decode != nullptr;
  _wire_empty_stalls = 0;
  _direct_session = false; _direct_confirmed = false; _fetch_route = {};
  _fexpected_target = target;
  _validate = validate;                          // motatool folder-capture warm-start (seed leaf-diff)
  // A validate pull is a FRESH seed capture, not a resume: the store already holds the seed's payload (not a
  // real partial), so never adopt it via resumeStaged - always re-begin and run the manifest->leaves->diff.
  const bool automatic = !_have_desired_mid && _desired_target == 0 && !_archive_fetch;
  memcpy(_fid, mid, 4);
  _have = 0; _fbc = 0; _ftotal = 0; _fflags = 0;
  _observed_path_transmissions = 0;              // learn the actual source/relay path from this fetch's replies
  if (!validate) {
    if (resumeStagedFor(mid, automatic)) return PULL_RESUMED;
    if (_fetch_error == FETCH_ERROR_STORAGE) {
      // A failed host read cannot authorize BEGIN to erase a valid partial.
      // IDLE records that adoption itself must be retried on reconnect; no
      // fresh-container initialization has been authorized yet.
      _fstate = PAUSED;
      _paused_from = IDLE;
      clearReassembly();
      return PULL_STARTED;
    }
  }
  _fstate = WANT_MANIFEST;
  _mf_total = 0; _mf_mask = 0; _mf_len = 0; _mf_retries = 0; _loop_last_mfmask = 0;   // fresh manifest reassembly
  memset(_mf_buf, 0, sizeof(_mf_buf));
  GetManifestMsg gm; memcpy(gm.manifest_id, _fid, 4); gm.want_mask = 0xFFFF;   // first ask: send all fragments
  uint8_t b[16];
  emit(b, encode_get_manifest(b, sizeof(b), gm), false);
  return PULL_STARTED;
}

bool OtaManager::resumeStagedExplicit(const uint8_t* want_mid, uint32_t expected_target) {
  if (!want_mid || !_fetch || fetchActive()) return false;
  _fetch_error = FETCH_ERROR_NONE;
  _wire_v2_session = _wire_v2_enabled;
  _wire_v2_confirmed = false;
  _wire_allow_deflate = _wire_v2_session && _deflate_decode != nullptr;
  _wire_empty_stalls = 0;
  _direct_session = false; _direct_confirmed = false; _fetch_route = {};
  _validate = false;
  _archive_fetch = false;
  _desired_target = expected_target;
  memcpy(_desired_mid, want_mid, sizeof(_desired_mid));
  _have_desired_mid = true;
  _fexpected_target = expected_target;
  const bool adopted = resumeStaged(want_mid);
  if (!adopted) clearFetchIntent();
  return adopted;
}

bool OtaManager::pauseFetchForDisconnect() {
  if (!fetchActive()) return false;
  invalidateDirectTransport();
  if (_fstate != PAUSED) _paused_from = _fstate;
  _fetch_error = FETCH_ERROR_STORAGE;
  _fstate = PAUSED;
  clearReassembly();
  return true;
}

bool OtaManager::resumeFetchAfterReconnect() {
  if (_fstate != PAUSED || !_fetch) return false;
  if (_paused_from == IDLE) {
    // The first resume probe lost its link before it could establish whether
    // staging was usable. Retry it before allowing a fresh initialization.
    uint8_t mid[4]; memcpy(mid, _fid, sizeof(mid));
    _fstate = IDLE;
    PullResult result = startFetch(mid, _fexpected_target, _validate);
    if ((result != PULL_STARTED && result != PULL_RESUMED) || _fstate == PAUSED) return false;
  } else if (_paused_from == WANT_MANIFEST || _paused_from == WANT_LEAVES) {
    // begin/header/manifest/trailer may only have partly reached the host.
    // Re-request the manifest and run the full initialization transaction.
    // Leaf-diff also restarts initialization: the reconnected host may have
    // replaced its seed file, so old metadata/leaf markers cannot be trusted.
    freeLeaves();
    _mf_total = 0; _mf_mask = 0; _mf_len = 0;
    _mf_retries = 0; _loop_last_mfmask = 0;
    _fstate = WANT_MANIFEST;
    GetManifestMsg gm; memcpy(gm.manifest_id, _fid, 4); gm.want_mask = 0xFFFF;
    uint8_t wire[16];
    emit(wire, encode_get_manifest(wire, sizeof(wire), gm), false);
  } else {
    // Reopening is bound to the original MID/target and verifies payload bytes;
    // a replacement host file must not silently become the selected capture.
    const bool automatic = !_have_desired_mid && _desired_target == 0 && !_archive_fetch;
    if (!resumeStagedFor(_fid, automatic)) return false;
  }
  _paused_from = IDLE;
  _fetch_error = FETCH_ERROR_NONE;
  noteFetchActivity();
  return true;
}

void OtaManager::handleManifest(const uint8_t* m, uint16_t n) {
  ManifestMsg mm;
  if (!decode_manifest(m, n, mm) || !_fetch) return;
  if (_fstate != WANT_MANIFEST || memcmp(mm.manifest_id, _fid, 4) != 0) return;
  if (mm.frag_total == 0 || mm.frag_total > OTA_MF_MAXFRAG || mm.frag_idx >= mm.frag_total) return;

  const uint8_t expected_total = (uint8_t)((MOTA_MFL + OTA_MF_FRAG - 1) / OTA_MF_FRAG);
  const uint16_t expected_len = mm.frag_idx + 1 == expected_total
      ? (uint16_t)(MOTA_MFL - (uint32_t)mm.frag_idx * OTA_MF_FRAG)
      : (uint16_t)OTA_MF_FRAG;
  if (mm.frag_total != expected_total || mm.len != expected_len) return;

  // reassemble the (possibly multi-fragment) manifest into _mf_buf; place fragment frag_idx at its offset
  uint32_t foff = (uint32_t)mm.frag_idx * OTA_MF_FRAG;
  if (foff + mm.len > sizeof(_mf_buf)) return;
  if (mm.frag_total != _mf_total) {
    _mf_total = mm.frag_total;
    _mf_mask = 0;
    _mf_len = 0;
    memset(_mf_buf, 0, sizeof(_mf_buf));
  }
  memcpy(_mf_buf + foff, mm.bytes, mm.len);
  _mf_mask |= (uint16_t)(1u << mm.frag_idx);
  if (mm.frag_idx == mm.frag_total - 1) _mf_len = foff + mm.len;     // last fragment fixes the length
  uint16_t full = (mm.frag_total >= 16) ? 0xFFFF : (uint16_t)((1u << mm.frag_total) - 1);
  if (_mf_mask != full || _mf_len == 0) return;                     // wait until every fragment is in

  const uint8_t* mf = _mf_buf;                   // fully reassembled manifest-minus-leaves
  uint32_t mfl = _mf_len;
  if (mfl != MOTA_MFL) { failFetch(FETCH_ERROR_MANIFEST); return; } // fixed 197-byte manifest
  MotaManifest parsed;
  if (!mota_parse_manifest(mf, mfl, parsed)) { failFetch(FETCH_ERROR_MANIFEST); return; }
  // The OTA_MANIFEST envelope is supplied by the peer and is not an authenticated description of the
  // bytes inside it. Bind both identifiers from the parsed manifest to the catalog row / explicit pull
  // that opened this receive slot before the store is planned, erased, or written. Otherwise a peer can
  // label an unrelated manifest with the requested MID and make us stage a different target/package.
  if (memcmp(parsed.merkle_root, _fid, sizeof(_fid)) != 0 ||
      (_fexpected_target != 0 && parsed.target_id != _fexpected_target)) {
    failFetch(FETCH_ERROR_MANIFEST); return;
  }
  // A HAVE row is advisory and may lie about its version. Repeat the
  // forward-only check against the parsed manifest before touching storage.
  const bool automatic_fetch = !_have_desired_mid && _desired_target == 0 && !_archive_fetch;
  if (_enforce_auto_version && automatic_fetch &&
      !ota_trusted_auto_version_allows(_running_fw_version, parsed.fw_version)) {
    failFetch(FETCH_ERROR_VERSION); return;
  }
  if (automatic_fetch && _autofetch == AUTOFETCH_SIGNED &&
      (!parsed.is_signed() || !_admit_manifest ||
       !_admit_manifest(_admit_manifest_ctx, parsed))) {
    failFetch(FETCH_ERROR_MANIFEST); return;
  }
#if defined(MESH_NRF52_RESIDENT_UPDATE)
#if MOTA_PREAPP_PAGES >= 37
  if (resident_update_required()) {
    // A GP37 transfer can displace BLE recovery before install. Authenticate
    // even manual pulls before handing the first byte to the flash store.
    if (_archive_fetch) {
      if (_fexpected_target != RESIDENT_S140 && _fexpected_target != RESIDENT_ZEPHYR) {
        failFetch(FETCH_ERROR_MANIFEST); return;
      }
    } else if (parsed.is_bootloader()) {
      // A signed v3 loader uses the ordinary internal boot slot. Never
      // replace the recovery path while its Bluetooth image is on loan.
      // The catalog/CLI and install checks bind the exact board and MID.
      if (!_have_desired_mid || !_accept_bootloader || !ota_s140_intact() ||
          ota_s140_loan ||
          (parsed.is_signed() && (!_admit_manifest || !_admit_manifest(_admit_manifest_ctx, parsed)))) {
        failFetch(FETCH_ERROR_MANIFEST); return;
      }
    } else {
      SelfFwInfo base;
      if (parsed.target_id != RESIDENT_BOARD || (parsed.flags & ~MFLAG_SIGNED) != 0 ||
          !mota_nrf52_delta_codec(parsed.codec_id) || !parsed.image_size ||
          parsed.image_size > RESIDENT_APP_LIMIT ||
#if defined(MESH_GP37_STANDARD_PACK)
          !mota_preapp_loader_present() ||
#else
          !resident_app_pinned(parsed.image_hash) ||
#endif
          (parsed.is_signed() && (!_admit_manifest || !_admit_manifest(_admit_manifest_ctx, parsed))) ||
          !ota_self_firmware(base) || !base.valid || base.target_id != RESIDENT_BOARD ||
          memcmp(base.body_hash, parsed.base_hash, 8) || memcmp(base.hw_id, parsed.hw_id, 32) ||
          (mota_s140_storage_available() && !_have_desired_mid)) {
        failFetch(FETCH_ERROR_MANIFEST); return;
      }
    }
  }
#endif
  // A dedicated capture can request full images on an otherwise delta-only
  // receiver. Authenticate its exact board, direction and signer before erase.
  if (_archive_fetch && (_fexpected_target == RESIDENT_ZEPHYR || _fexpected_target == RESIDENT_S140) &&
      (!resident_manifest(parsed, resident_destination()) ||
       (parsed.is_signed() && (!_admit_manifest || !_admit_manifest(_admit_manifest_ctx, parsed))))) {
    failFetch(FETCH_ERROR_MANIFEST); return;
  }
#endif
  if (parsed.hash_algo != HASH_ALGO_SHA256) { failFetch(FETCH_ERROR_HASH_ALGO); return; }
  if (!_archive_fetch &&
      !fetchCodecOk(parsed.codec_id, parsed.flags, _have_desired_mid)) {
    failFetch(FETCH_ERROR_CODEC); return;            // bootloader packages are manual-pull only
  }
  uint32_t payload_size = parsed.payload_size;
  uint8_t  bsl = parsed.block_size_log2;
  if (bsl >= 32) { failFetch(FETCH_ERROR_GEOMETRY); return; }
  uint32_t bs = 1u << bsl;
  // a block must fit our reassembly buffer (and be non-empty) - reject an oversized block_size up front
  if (bs == 0 || bs > OTA_MAX_BLOCK || payload_size == 0) { failFetch(FETCH_ERROR_GEOMETRY); return; }
  uint32_t bc = payload_size / bs + (payload_size % bs != 0 ? 1u : 0u);
  if (bc > 0xFFFFu) { failFetch(FETCH_ERROR_TOO_LARGE); return; } // uint16 block index on the wire
  if (_archive_fetch && (uint64_t)bc * 4 > OTA_PROOFGEN_SCRATCH) {
    failFetch(FETCH_ERROR_TOO_LARGE); return;       // retaining an image we cannot seed is useless
  }
  memcpy(_froot, parsed.merkle_root, sizeof(_froot));

  uint32_t leaves_off = 8 + mfl;
  uint32_t payload_off = leaves_off + bc * 4;
  uint64_t total64 = (uint64_t)payload_off + payload_size + 5;
  if (total64 > UINT32_MAX) { failFetch(FETCH_ERROR_TOO_LARGE); return; }
  uint32_t total = (uint32_t)total64;

  // Hand the store the parsed layout BEFORE begin(), so a partition-backed store (ESP32) can choose
  // placement and refuse an unfittable fetch up front: a FULL payload streams to the inactive slot,
  // a delta's whole container is staged together. (image_size at mf+11, is_full from flags at mf+1.)
  bool is_full = parsed.is_full();
  if (!_fetch->plan_layout(is_full, parsed.image_size, payload_off, payload_size,
                           parsed.is_bootloader())) {
    failFetch(FETCH_ERROR_STORAGE); return;
  }
  if (!_fetch->begin(total)) { failFetch(FETCH_ERROR_STORAGE); return; }
  // declare the metadata extent so a flash store can pin it (leaves are written all transfer long)
  if (!_fetch->set_meta_size(payload_off)) { failFetch(FETCH_ERROR_STORAGE); return; }
  uint8_t hdr[8];
  memcpy(hdr, MOTA_MAGIC, 4);
  wr_u32le(hdr + 4, total);
  // Approval is local authorization, not part of the signed peer manifest.
  // A sender must never be able to arm an install by supplying these bytes.
  memcpy(_mf_buf + MOTA_SIGNED_LEN + 64u, APPROVAL_NOT, sizeof(APPROVAL_NOT));
  if (!_fetch->write(0, hdr, 8) ||
      !_fetch->write(8, mf, mfl) ||
      !_fetch->write(total - 5, MOTA_TRAILER, 5)) { failFetch(FETCH_ERROR_STORAGE); return; }

  _fflags = mf[1];   // manifest flags (FULL/SIGNED) of the fetch in progress (auto-install gate)
  _fpoff = payload_off; _floff = leaves_off; _fpsize = payload_size; _fbc = bc; _fbs = bs;
  _ftotal = total; _have = 0;
  clearReassembly();                             // fresh transfer: drop any prior per-block state
  // The successful legacy manifest exchange proves a local source exists on
  // this exact radio session. A new zero-hop request probes its direct codec;
  // old sources drop the reserved wire version and receive a normal retry.
  _direct_session = _direct_transport_enabled && _wire_v2_session &&
      _max_hops == 0 && _observed_path_transmissions == 1 &&
      _request_route.profile < 2 && !_request_route.direct;
  _direct_confirmed = false;
  if (_direct_session) {
    _fetch_route = _request_route;
    _fetch_route.direct = true;
  }
  // Warm-start (folder-capture): if requested and the image is small enough for the fixed leaves bitmap,
  // bulk-fetch the target leaves and diff the seed already staged in the store; else just transfer normally.
  if (_validate && beginLeafDiff()) {
    OTA_DBG("OTA: WANT_LEAVES bc=%u (seed leaf-diff)\n", (unsigned)bc);
    return;
  }
  _fstate = FETCHING;
  OTA_DBG("OTA: FETCHING bc=%u bs=%u total=%u\n", (unsigned)bc, (unsigned)bs, (unsigned)total);
  requestMissing();                              // final manifest fragment arrived: open flight 1 immediately
}

// --- leaf-diff warm-start (fetcher side; motatool folder-capture only) -----------------------------

void OtaManager::freeLeaves() {
  if (_leaves_buf) { free(_leaves_buf); _leaves_buf = nullptr; }
  _lv_total = 0; _lv_mask = 0; _diffing = false; _diff_idx = 0;
}

// Enter WANT_LEAVES: allocate the target-leaves buffer and request them (bitmap-fragmented). Returns false
// - caller falls back to a normal full fetch - if the image is too big for the fixed uint16 leaves bitmap or
// the heap allocation fails. Called from handleManifest once geometry is known.
bool OtaManager::beginLeafDiff() {
  freeLeaves();
  if (_fbc == 0 || _fbc > OTA_DIFF_MAX_BLOCKS) return false;   // must fit the fixed want_mask (16 fragments)
  _leaves_buf = (uint8_t*)malloc((size_t)_fbc * 4);
  if (!_leaves_buf) return false;
  _lv_total = 0; _lv_mask = 0; _lv_retries = 0; _loop_last_lvmask = 0;
  _fstate = WANT_LEAVES;
  GetLeavesMsg gl; memcpy(gl.manifest_id, _fid, 4); gl.want_mask = 0xFFFF;   // first ask: all fragments
  uint8_t b[16];
  emit(b, encode_get_leaves(b, sizeof(b), gl), false);
  return true;
}

// Reassemble the target leaves[] (like the manifest), authenticate them against _froot, then diff the seed.
void OtaManager::handleLeaves(const uint8_t* m, uint16_t n) {
  LeavesMsg lv;
  if (!decode_leaves(m, n, lv) || !_fetch || !_leaves_buf) return;
  if (_fstate != WANT_LEAVES || memcmp(lv.manifest_id, _fid, 4) != 0) return;
  uint32_t leaves_len = _fbc * 4;
  uint8_t ftotal = (uint8_t)((leaves_len + OTA_LEAVES_FRAG - 1) / OTA_LEAVES_FRAG); if (ftotal == 0) ftotal = 1;
  if (lv.frag_total != ftotal || lv.frag_idx >= ftotal) return;
  uint32_t foff = (uint32_t)lv.frag_idx * OTA_LEAVES_FRAG;
  uint32_t expected_len = leaves_len - foff;
  if (expected_len > OTA_LEAVES_FRAG) expected_len = OTA_LEAVES_FRAG;
  if (lv.len != expected_len) return;                            // reject short/oversized slices
  if (lv.frag_total != _lv_total) { _lv_total = lv.frag_total; _lv_mask = 0; }   // (re)start
  memcpy(_leaves_buf + foff, lv.bytes, lv.len);
  _lv_mask |= (uint16_t)(1u << lv.frag_idx);
  OTA_DBG("OTA: LEAVES rx frag=%u/%u len=%u mask=%04x\n",
          (unsigned)lv.frag_idx, (unsigned)lv.frag_total, (unsigned)lv.len, (unsigned)_lv_mask);
  uint16_t full = (ftotal >= 16) ? 0xFFFF : (uint16_t)((1u << ftotal) - 1);
  if (_lv_mask != full) return;                                 // wait for every fragment
  uint8_t root[4]; merkle_root(root, _leaves_buf, _fbc);        // authenticate the leaves against the manifest root
  if (memcmp(root, _froot, 4) != 0) {                           // can't trust them -> just fetch normally
    OTA_DBG("OTA: leaves root mismatch -> full fetch\n");
    freeLeaves(); _fstate = FETCHING; requestMissing(); return;
  }
  // leaves authenticated -> diff the seed against them a batch at a time in loop() (559 store reads must not
  // block the mesh loop / starve the radio / trip the watchdog). Stay WANT_LEAVES; diffStep() drives it.
  _diffing = true; _diff_idx = 0;
  OTA_DBG("OTA: leaves ok (root match); diffing seed...\n");
}

// Diff up to OTA_DIFF_BATCH seed blocks per call: every block whose seed bytes (already staged in the store
// payload) hash to the authenticated target leaf is marked present; the rest stay missing and are pulled over
// LoRa. When all blocks are diffed, continue as a normal FETCHING of the holes (or finalize if none differ).
void OtaManager::diffStep() {
  uint8_t blk[OTA_MAX_BLOCK];
  for (uint32_t k = 0; k < OTA_DIFF_BATCH && _diff_idx < _fbc; k++, _diff_idx++) {
    uint32_t blen = blockLen(_diff_idx);
    if (!_fetch->read(_fpoff + _diff_idx * _fbs, blk, blen)) {
      if (_fetch->canReconnect()) { pauseFetchForDisconnect(); return; }
      continue;                                                        // unreadable local seed -> leave missing
    }
    uint8_t leaf[4]; merkle_leaf(leaf, blk, blen);
    if (memcmp(leaf, _leaves_buf + (size_t)_diff_idx * 4, 4) == 0) {       // seed block == target block
      if (_fetch->write(_floff + _diff_idx * 4, _leaves_buf + (size_t)_diff_idx * 4, 4))
        _have++;                                                        // mark present (payload already seeded)
      else if (_fetch->canReconnect()) { pauseFetchForDisconnect(); return; }
    }
  }
  if (_diff_idx < _fbc) return;                                            // more to diff on the next tick
  OTA_DBG("OTA: leaf-diff %u/%u already valid; fetching the rest\n", (unsigned)_have, (unsigned)_fbc);
  freeLeaves();                                                            // clears _diffing + frees the buffer
  if (_have >= _fbc) {                                                      // seed covered the whole image
    FetchError error;
    if (!storedLeavesRootMatches(error)) failFetch(error);
    else if (!_fetch->finalize()) failFetch(FETCH_ERROR_STORAGE);
    else completeFetch();
    return;
  }
  _fstate = FETCHING; requestMissing();
}

bool OtaManager::resumeStaged(const uint8_t* want_mid) {
  return resumeStagedFor(want_mid, want_mid == nullptr);
}

bool OtaManager::resumeStagedFor(const uint8_t* want_mid, bool automatic_resume) {
#ifdef MOTA_BOOT_SLOTS_SUPPORTED
  if (ota_slot_upload_busy() || (!_archive_fetch && ota_dual_boot_selection_pending())) return false;
#endif
  if (!_fetch || _fstate == FETCHING || _fstate == WANT_MANIFEST
      || _fstate == WANT_LEAVES || _fstate == VERIFYING_STAGED) {
    return false;
  }
  const uint32_t expected_target = automatic_resume
      ? (_migration_target ? _migration_target : _target)
      : _fexpected_target;
  auto readFailure = [&]() {
    if (_fetch->canReconnect()) _fetch_error = FETCH_ERROR_STORAGE;
    return false;
  };
  if (!_fetch->reopenFor(want_mid, expected_target)) {
    return _fetch->reopenHadIoError() ? readFailure() : false;
  }
  uint32_t total = _fetch->staged_size();
  uint8_t hdr[8];
  if (total < 8u + MOTA_MFL + 5u) return false;
  if (!_fetch->read(0, hdr, sizeof(hdr))) return readFailure();
  if (memcmp(hdr, MOTA_MAGIC, 4) != 0 || rd_u32le(hdr + 4) != total) return false;
  // read + parse the stored manifest (everything before leaves[]) to recompute the geometry
  uint8_t mbuf[MOTA_MFL];
  MotaManifest m;
  if (!_fetch->read(8, mbuf, sizeof(mbuf))) return readFailure();
  if (!mota_parse_manifest(mbuf, sizeof(mbuf), m)) return false;
  if (want_mid && memcmp(m.merkle_root, want_mid, 4) != 0) return false;   // a different fw is staged
  // A boot-time resume is an automatic fetch decision and therefore belongs
  // only to this node. An explicit pull retains target=0 as an intentional
  // MID-only wildcard instead of silently narrowing it to the local target.
  if (expected_target != 0 && m.target_id != expected_target) return false;
  if (automatic_resume) {
    if (_autofetch == AUTOFETCH_OFF) return false;
    if (_autofetch == AUTOFETCH_SIGNED &&
        (!m.is_signed() || !_admit_manifest ||
         !_admit_manifest(_admit_manifest_ctx, m))) return false;
    if (_enforce_auto_version &&
        !ota_trusted_auto_version_allows(_running_fw_version, m.fw_version)) return false;
  }
  if (m.hash_algo != HASH_ALGO_SHA256) return false;
  // A bootloader partial is resumed only as part of the same explicit MID pull.
  // Boot-time resumeStaged(nullptr) must not silently re-adopt privileged data.
  const bool manual = want_mid != nullptr && _have_desired_mid;
  if (!_archive_fetch && !fetchCodecOk(m.codec_id, m.flags, manual)) return false;
  uint32_t mfl = (uint32_t)(m.approval - m.manifest_start) + 4;            // manifest-minus-leaves length
  uint32_t bs = m.block_size();
  if (bs == 0 || bs > OTA_MAX_BLOCK) return false;
  uint32_t bc = m.block_count;
  if (bc == 0 || bc > 0xFFFFu) return false;
  if (_archive_fetch && (uint64_t)bc * 4 > OTA_PROOFGEN_SCRATCH) return false;
  uint32_t leaves_off = 8 + mfl;
  uint32_t payload_off = leaves_off + bc * 4;
  if ((uint64_t)payload_off + m.payload_size + 5 != total) return false;   // geometry must match the header
  uint8_t trailer[5];
  if (!_fetch->read(total - sizeof(trailer), trailer, sizeof(trailer))) return readFailure();
  if (memcmp(trailer, MOTA_TRAILER, sizeof(trailer)) != 0) return false;

  _wire_v2_session = _wire_v2_enabled;
  _wire_v2_confirmed = false;
  _wire_allow_deflate = _wire_v2_session && _deflate_decode != nullptr;
  _wire_empty_stalls = 0;
  _direct_session = false; _direct_confirmed = false; _fetch_route = {};
  memcpy(_fid, m.merkle_root, 4);
  memcpy(_froot, m.merkle_root, 4);
  _fflags = m.flags;
  _fpoff = payload_off; _floff = leaves_off; _fpsize = m.payload_size; _fbc = bc; _fbs = bs;
  _ftotal = total;
  clearReassembly();
  _observed_path_transmissions = 0;
  _fetch_error = FETCH_ERROR_NONE;
  beginStagedVerification();
  OTA_DBG("OTA: RESUME verifying %u blocks total=%u\n",
          (unsigned)bc, (unsigned)total);
  return true;
}

uint32_t OtaManager::blockLen(uint32_t i) const {
  uint32_t off = i * _fbs;
  return (off + _fbs <= _fpsize) ? _fbs : (_fpsize - off);
}

bool OtaManager::readBlockPresent(uint32_t i, bool& present) const {
  uint8_t leaf[4];
  if (!_fetch->read(_floff + i * 4, leaf, 4)) return false;
  present = !(leaf[0]==0xFF && leaf[1]==0xFF && leaf[2]==0xFF && leaf[3]==0xFF);
  return true;
}

bool OtaManager::storedLeavesRootMatches(FetchError& error) const {
  error = FETCH_ERROR_INTEGRITY;
  if (!_fetch || _fbc == 0) return false;
  MerkleAccumulator accumulator;
  for (uint32_t i = 0; i < _fbc; ++i) {
    uint8_t leaf[4];
    if (!_fetch->read(_floff + i * 4, leaf, sizeof(leaf))) {
      error = FETCH_ERROR_STORAGE;
      return false;
    }
    if ((leaf[0] == 0xFF && leaf[1] == 0xFF
            && leaf[2] == 0xFF && leaf[3] == 0xFF)
        || !accumulator.add(leaf)) {
      return false;
    }
  }
  uint8_t root[4];
  return accumulator.finish(root) && memcmp(root, _froot, 4) == 0;
}

void OtaManager::beginStagedVerification() {
  _have = 0;
  _resume_verify_idx = 0;
  _resume_invalidated = false;
  _resume_merkle.reset();
  _fstate = VERIFYING_STAGED;
}

void OtaManager::verifyStagedStep() {
  if (_fstate != VERIFYING_STAGED || !_fetch) return;
  static const uint8_t missing_leaf[4] = {0xFF, 0xFF, 0xFF, 0xFF};

  for (uint32_t checked = 0;
       checked < OTA_DIFF_BATCH && _resume_verify_idx < _fbc;
       ++checked, ++_resume_verify_idx) {
    uint8_t stored_leaf[4];
    const uint32_t index = _resume_verify_idx;
    if (!_fetch->read(_floff + index * 4,
                      stored_leaf, sizeof(stored_leaf))) {
      failFetch(FETCH_ERROR_STORAGE);
      return;
    }
    if (memcmp(stored_leaf, missing_leaf, sizeof(stored_leaf)) == 0) {
      continue;
    }

    const uint32_t length = blockLen(index);
    if (!_fetch->read(_fpoff + index * _fbs, _reasm[0].buf, length)) {
      failFetch(FETCH_ERROR_STORAGE);
      return;
    }
    uint8_t computed_leaf[4];
    merkle_leaf(computed_leaf, _reasm[0].buf, length);
    if (memcmp(computed_leaf, stored_leaf, sizeof(stored_leaf)) != 0) {
      // Payload and marker disagree. Clear the marker so the normal fetch path
      // requests this block again; a stale marker must never bless bad bytes.
      if (!_fetch->write(_floff + index * 4,
                         missing_leaf, sizeof(missing_leaf))) {
        failFetch(FETCH_ERROR_STORAGE);
        return;
      }
      _resume_invalidated = true;
      continue;
    }
    if (!_resume_merkle.add(computed_leaf)) {
      failFetch(FETCH_ERROR_INTEGRITY);
      return;
    }
    _have++;
  }

  if (_resume_verify_idx < _fbc) return;
  clearReassembly();
  if (_resume_invalidated) _fetch->checkpoint();

  if (_have == _fbc) {
    uint8_t root[4];
    if (!_resume_merkle.finish(root) || memcmp(root, _froot, sizeof(root)) != 0) {
      failFetch(FETCH_ERROR_INTEGRITY);
    } else if (!_fetch->finalize()) {
      failFetch(FETCH_ERROR_STORAGE);
    } else {
      completeFetch();
    }
  } else {
    _fstate = FETCHING;
    _gfsk_last_progress_at = _now_ms;
    requestMissing();
  }
  _resume_merkle.reset();
}

bool OtaManager::handleData(const uint8_t* m, uint16_t n) {
  DataMsg dm;
  if (!decode_data(m, n, dm) || !_fetch) return false;
  if (_fstate != FETCHING || memcmp(dm.manifest_id, _fid, 4) != 0) return false;
  if (_request_route.direct && (!_direct_session ||
      !(_request_route == _fetch_route))) return false;
  if (!_request_route.direct && _direct_session &&
      (_direct_confirmed || _request_route.profile != _fetch_route.profile ||
       _request_route.generation != _fetch_route.generation)) return false;
  if (dm.block_idx >= _fbc) return false;
  bool present;
  if (!readBlockPresent(dm.block_idx, present)) {
    failFetch(FETCH_ERROR_STORAGE);
    return true;
  }
  if (present) return true;                                // late duplicate for this terminal
  int slot_index = findReassemblySlot(dm.block_idx);
  if (slot_index < 0) return false;                         // not one of this node's requested blocks
  ReassemblySlot& slot = _reasm[slot_index];
  uint32_t blen = blockLen(dm.block_idx);

  if ((dm.frag_off & OTA_DATA_V2_MARK) == 0) {
    if (_request_route.direct) return false;                // direct wire is explicitly v2-only
    if (dm.frag_off % OTA_FRAG_DATA != 0) return false;       // canonical legacy-aligned slices only
    if ((uint32_t)dm.frag_off + dm.data_len > blen) return false;
    uint32_t expected_len = blen - dm.frag_off;
    if (expected_len > OTA_FRAG_DATA) expected_len = OTA_FRAG_DATA;
    if (dm.data_len != expected_len) return false;            // do not mark a short slice as complete
    uint32_t kf = dm.frag_off / OTA_FRAG_DATA;
    if (kf >= 16) return false;
    if (_direct_session) downgradeDirectTransport();       // canonical old response, no geometry mixing
    // A deployed source ignores the v2 request bits, masks them against its seven-fragment geometry, and
    // responds here. Only a fully canonical legacy slice may select that profile; malformed matching-MID
    // traffic must not force a session-wide downgrade. Never mix it with already accepted v2 bytes.
    if (_wire_v2_session) {
      if (_wire_v2_confirmed || anyWireDataReceived()) return false;
      downgradeWireToLegacy(WireFallback::LegacyPeer);
    }
    const uint16_t bit = (uint16_t)(1u << kf);
    if (slot.mask & bit) return true;                          // duplicate flood/retry copy is terminal too
    memcpy(slot.buf + dm.frag_off, dm.data, dm.data_len);
    slot.mask |= bit;
    _receive_cadence.observe(dm.block_idx, (uint8_t)kf, _now_ms);
  } else {
    if (!_wire_v2_session || dm.data_len <= OTA_DATA_V2_STREAM_ID_BYTES) return false;
    uint8_t fragment = 0;
    uint16_t encoded_len = 0;
    bool deflated = false;
    const bool extended_length = _fbs > OTA_DATA_V2_LEGACY_MAX_ENCODED;
    const bool unpacked = extended_length
        ? ota_data_v2_unpack_extended(dm.frag_off, (uint16_t)blen,
                                      fragment, encoded_len, deflated)
        : ota_data_v2_unpack(dm.frag_off, fragment, encoded_len, deflated);
    if (!unpacked) return false;
    if (encoded_len > blen || (deflated ? encoded_len >= blen : encoded_len != blen)) return false;
    const uint16_t fragment_len = (uint16_t)(dm.data_len - OTA_DATA_V2_STREAM_ID_BYTES);
    const uint16_t fragment_data = _request_route.direct ? OTA_DIRECT_FRAG_DATA : OTA_FRAG_DATA_V2;
    const uint32_t fragment_off = (uint32_t)fragment * fragment_data;
    if (fragment_off >= encoded_len || fragment_off + fragment_len > encoded_len) return false;
    uint32_t expected_len = encoded_len - fragment_off;
    if (expected_len > fragment_data) expected_len = fragment_data;
    if (fragment_len != expected_len) return false;
    if (_direct_session && !_request_route.direct) downgradeDirectTransport();
    _wire_v2_confirmed = true;

    const uint8_t* stream_id = dm.data;
    if (slot.encoded_len == 0) {
      slot.encoded_len = encoded_len;
      slot.wire_v2 = true;
      slot.deflated = deflated;
      memcpy(slot.stream_id, stream_id, sizeof(slot.stream_id));
      slot.mask = 0;
      slot.need = frag_full_mask((encoded_len + fragment_data - 1) / fragment_data);
    } else if (!slot.wire_v2 || slot.encoded_len != encoded_len || slot.deflated != deflated ||
               memcmp(slot.stream_id, stream_id, sizeof(slot.stream_id)) != 0) {
      return false;                                          // another seeder's representation; never mix
    }
    _wire_empty_stalls = 0;                                  // a valid v2 source is still serving this flight
    const uint16_t bit = (uint16_t)(1u << fragment);
    if (!(slot.need & bit)) return false;
    if (_request_route.direct) {
      _direct_confirmed = _gfsk_direct_proven = true;
      _gfsk_direct_retry_pending = true;
    }
    if (slot.mask & bit) return true;
    memcpy(slot.buf + fragment_off, dm.data + OTA_DATA_V2_STREAM_ID_BYTES, fragment_len);
    slot.mask |= bit;
    slot.wire_stalls = 0;
    _receive_cadence.observe(dm.block_idx, fragment, _now_ms);
  }
  noteFetchActivity();
  if (slot.mask != slot.need || slot.awaiting_proof) return true;

  if (slot.wire_v2) {
    uint8_t stream_id[4];
    mh4(stream_id, slot.buf, slot.encoded_len);
    if (memcmp(stream_id, slot.stream_id, sizeof(stream_id)) != 0) {
      slot.mask = 0;                                         // complete bytes do not match their representation id
      slot.encoded_len = 0;
      slot.wire_v2 = false;
      slot.deflated = false;
      memset(slot.stream_id, 0, sizeof(slot.stream_id));
      notePipelineStall();
      return true;
    }
    if (slot.deflated) {
      uint16_t decoded_len = 0;
      bool decoded = _deflate_decode && _deflate_decode(
          _deflate_decode_ctx, slot.buf, slot.encoded_len,
          _serve_block, (uint16_t)blen, &decoded_len);
      // _serve_block is also the outbound server cache. Invalidate it even on failure so a simultaneous
      // serve job reloads its own authenticated block rather than transmitting decoder workspace.
      _serve_block_loaded = false;
      _serve_wire_block = nullptr;
      _serve_wire_len = 0;
      if (!decoded || decoded_len != blen) {
#if OTA_TRANSFER_DIAGNOSTICS
        _wire_stats.fallback = WireFallback::InflateFailed;
        if (_wire_stats.fallbacks != UINT16_MAX) ++_wire_stats.fallbacks;
#endif
        _receive_cadence.reset();
        _wire_allow_deflate = false;                         // retry this/future blocks as raw v2
        slot.mask = 0;
        const uint16_t fragment_data = fetchFragmentData();
        slot.need = frag_full_mask((blen + fragment_data - 1) / fragment_data);
        slot.encoded_len = 0;
        slot.wire_v2 = false;
        slot.deflated = false;
        memset(slot.stream_id, 0, sizeof(slot.stream_id));
        notePipelineStall();
        return true;
      }
      memcpy(slot.buf, _serve_block, blen);
    }
  }
  // The paced server sends a proof immediately after this block's requested DATA. Wait briefly so that proof
  // can arrive without another request/response turn. An older server, or a lost proof, falls back through
  // serviceEgress() to the existing REQ_PROOF wire message.
  slot.awaiting_proof = true;
  slot.proof_request_at = armedDeadline(_now_ms, proofGraceMs());
  return true;
}

bool OtaManager::handleProof(const uint8_t* m, uint16_t n) {
  ProofMsg pm;
  if (!decode_proof(m, n, pm) || !_fetch) return false;
  if (_fstate != FETCHING || memcmp(pm.manifest_id, _fid, 4) != 0) return false;
  if (_request_route.direct != _direct_session ||
      (_request_route.direct && !(_request_route == _fetch_route))) return false;
  if (pm.block_idx >= _fbc) return false;
  int slot_index = findReassemblySlot(pm.block_idx);
  if (slot_index < 0 || !_reasm[slot_index].awaiting_proof) {
    bool present;
    if (!readBlockPresent(pm.block_idx, present)) {
      failFetch(FETCH_ERROR_STORAGE);
      return true;
    }
    return present;
  }
  ReassemblySlot& slot = _reasm[slot_index];
  uint32_t block = slot.block;
  uint32_t blen = blockLen(block);
  if (!merkle_verify(slot.buf, blen, block, pm.proof, pm.n_proof, _froot, _fbc)) {
    // A forged proof must not discard valid in-flight DATA or cause an
    // immediate request burst. Accept a later valid proof; repair a genuinely
    // damaged block only at the ordinary airtime-aware recovery deadline.
    slot.proof_failed = true;
    return true;
  }
  noteFetchActivity();
  // Commit payload before its present marker. Preserve the selected store and
  // checkpoint on failure: reconnectable stores pause, while local storage
  // reports a retryable failure instead of waiting for a nonexistent link.
  uint8_t leaf[4]; merkle_leaf(leaf, slot.buf, blen);
  if (!_fetch->write(_fpoff + block * _fbs, slot.buf, blen) ||
      !_fetch->write(_floff + block * 4, leaf, 4)) {
    failFetch(FETCH_ERROR_STORAGE);
    return true;
  }
  _have++;
  _gfsk_last_progress_at = _now_ms;
  _gfsk_recovery_attempts = 0;
  OTA_DBG("OTA: block %u OK  have=%u/%u\n", (unsigned)block, (unsigned)_have, (unsigned)_fbc);
  clearReassemblySlot((uint8_t)slot_index);
  // periodically persist progress (meta/leaf page + open payload) so a reboot can resume (no-op for RAM);
  // cadence is runtime-tunable via `ota config checkpoint <N>` (0 = never)
  if (_checkpoint_blocks && _have % _checkpoint_blocks == 0) _fetch->checkpoint();
  if (_have < _fbc) {
    // Do not continuously refill a partially completed flight: the remaining response packets are already
    // queued at the source/relays. Staying silent here is what prevents the old threefold request amplification.
    if (activePipelineSlots() == 0) { finishFlight(); requestMissing(); }
    return true;
  }
  // Every leaf must be readable and collectively match the manifest root.
  // Missing/corrupt leaves are integrity failures; a lost host read is resumable.
  clearReassembly();
  FetchError error;
  if (!storedLeavesRootMatches(error)) failFetch(error);
  else if (!_fetch->finalize()) failFetch(FETCH_ERROR_STORAGE);
  else completeFetch();
  OTA_DBG("OTA: transfer %s\n", _fstate == COMPLETE ? "COMPLETE" : "FAILED(integrity/storage)");
  return true;
}

uint16_t OtaManager::wireRequestMask(uint32_t block, uint16_t need, uint16_t received,
                                     uint16_t encoded_len) const {
  uint16_t want = (uint16_t)(need & ~received);
  if (_wire_v2_session) {
    // Until a v2 representation answers, include every legacy fragment bit. A deployed source ignores the
    // high profile flags and can therefore return a complete seven-fragment block on this very first request.
    if (encoded_len == 0) {
      want = frag_full_mask((blockLen(block) + OTA_FRAG_DATA - 1) / OTA_FRAG_DATA);
    }
    if (want == 0) want = need;
    return ota_req_make_v2(
        want, _wire_allow_deflate, _fbs > OTA_DATA_V2_LEGACY_MAX_ENCODED);
  }
  if (want == 0) want = need;
  return want;
}

bool OtaManager::requestSlot(uint8_t slot_index) {
  if (_fstate != FETCHING || slot_index >= OTA_FETCH_PIPELINE) return false;
  ReassemblySlot& slot = _reasm[slot_index];
  if (slot.block >= _fbc) return false;
  _req_start = slot.block;
  _req_count = activePipelineSlots();
  if (slot.awaiting_proof) {
    ReqProofMsg rp; memcpy(rp.manifest_id, _fid, 4); rp.block_idx = (uint16_t)slot.block;
    uint8_t b[16];
    bool sent = emit(b, encode_req_proof(b, sizeof(b), rp), false, fetchReplyRoute());
    if (sent) {
      slot.proof_request_at = 0;
      noteFetchActivity();
      OTA_DBG("OTA: REQ_PROOF fallback block=%u (have=%u/%u window=%u)\n",
              (unsigned)slot.block, (unsigned)_have, (unsigned)_fbc, (unsigned)_req_count);
    }
    return sent;
  }
  uint16_t want = wireRequestMask(slot.block, slot.need, slot.mask, slot.encoded_len);
  ReqMsg rq; memcpy(rq.manifest_id, _fid, 4);
  rq.block_idx = (uint16_t)slot.block; rq.want_mask = want;
  uint8_t b[16];
  OTA_DBG("OTA: REQ block=%u want=%04x (have=%u/%u mask=%04x window=%u)\n",
          (unsigned)slot.block, (unsigned)want, (unsigned)_have, (unsigned)_fbc,
          (unsigned)slot.mask, (unsigned)_req_count);
  bool sent = emit(b, encode_req(b, sizeof(b), rq), false, fetchReplyRoute());
  if (sent) {
    _receive_cadence.beginFlight();  // recovery turnaround is not DATA cadence
    noteFetchActivity();
  }
  return sent;
}

bool OtaManager::requestFlight() {
  if (_fstate != FETCHING) return false;
  ReqWindowMsg request = {};
  memcpy(request.manifest_id, _fid, 4);
  for (uint8_t slot_index = 0; slot_index < OTA_FETCH_PIPELINE; slot_index++) {
    const ReassemblySlot& slot = _reasm[slot_index];
    if (slot.block == NO_BLOCK || slot.awaiting_proof) continue;
    ReqItem& item = request.items[request.n_items++];
    item.block_idx = (uint16_t)slot.block;
    item.want_mask = wireRequestMask(slot.block, slot.need, slot.mask, slot.encoded_len);
  }
  if (request.n_items == 0) { _flight_request_pending = false; return false; }
  _req_start = request.items[0].block_idx;
  _req_count = request.n_items;
  uint8_t b[5 + OTA_REQ_MAX_ITEMS * 4];
  OTA_DBG("OTA: REQ flight first=%u blocks=%u width=%u/%u\n",
          (unsigned)_req_start, (unsigned)_req_count,
          (unsigned)_pipeline_width, (unsigned)OTA_FETCH_PIPELINE);
  bool sent = emit(b, encode_req_window(b, sizeof(b), request), false, fetchReplyRoute());
  _flight_request_pending = !sent;
  if (sent) {
    _receive_cadence.beginFlight();
    noteFetchActivity();
  }
  return sent;
}

bool OtaManager::fillPipeline() {
  if (activePipelineSlots() != 0) return false;             // flights never overlap/refill
  _receive_cadence.beginFlight();
  uint8_t assigned = 0;
  while (true) {
    int slot_index = findEmptyReassemblySlot();
    if (slot_index < 0) break;
    uint32_t block = pickMissingBlock();
    if (_fstate != FETCHING) return false;                 // a leaf read failed; slots were cleared
    if (block >= _fbc) break;
    ReassemblySlot& slot = _reasm[slot_index];
    slot.block = block;
    slot.mask = 0;
    const uint16_t fragment_data = fetchFragmentData();
    slot.need = frag_full_mask((blockLen(block) + fragment_data - 1) / fragment_data);
    slot.awaiting_proof = false;
    slot.proof_request_at = 0;
    assigned++;
  }
  if (assigned == 0) return false;
  _flight_dirty = false;
  requestFlight();
  return true;
}

void OtaManager::requestMissing() {
  if (_fstate != FETCHING) return;
  if (activePipelineSlots() == 0) { fillPipeline(); return; }
  // Admission backpressure is not evidence that the source ignored v2.
  // Keep the original flight and retry it before evaluating network loss.
  if (_flight_request_pending) { requestFlight(); return; }

  // An unanswered first probe must still reach old sources promptly. Once
  // direct DATA has proved support, one lost request/burst is not evidence of
  // a legacy source: use the sparse retry below before changing geometry. Its
  // existing empty-flight counter advances only after local admission, and
  // valid DATA resets it, so backpressure never consumes this one retry.
  if (_direct_session && !anyWireDataReceived() &&
      (!_direct_confirmed || _wire_empty_stalls >= 1)) {
    downgradeDirectTransport();
    requestFlight();
    return;
  }

  // No v2 DATA at all means the request may have reached only deployed sources which ignored its profile
  // bits (or the first response burst was lost). Retry once in the universal legacy profile instead of
  // pinning the session to a feature it has not observed on air.
  if (_wire_v2_session && !_wire_v2_confirmed && !anyWireDataReceived()) {
    downgradeWireToLegacy(WireFallback::V2Timeout);
    notePipelineStall();
    requestFlight();
    return;
  }

  // The airtime-aware deadline expired. Retry one slot's holes per deadline, round-robin, so a weak block
  // cannot trigger a simultaneous multi-block re-burst on a half-duplex channel. Recovery dirties the
  // flight; its successor is reduced (4->2, 3->2, 2->1) after all current slots finish.
  notePipelineStall();

  // Once v2 has been confirmed, the source can still disappear cleanly between blocks (or after a bad
  // representation is discarded), leaving every active slot empty. Give the v2 flight one sparse retry,
  // then clear the whole flight and ask again in the universal legacy profile so an old seeder can take over.
  const bool empty_v2 = _wire_v2_session && _wire_v2_confirmed && !anyWireDataReceived();
  if (empty_v2 && _wire_empty_stalls >= 1) {
    downgradeWireToLegacy(WireFallback::V2Stall);
    requestFlight();
    return;
  }

  for (uint8_t offset = 0; offset < OTA_FETCH_PIPELINE; offset++) {
    uint8_t slot = (uint8_t)((_retry_slot + offset) % OTA_FETCH_PIPELINE);
    if (_reasm[slot].block == NO_BLOCK) continue;
    ReassemblySlot& reassembly = _reasm[slot];
    if (reassembly.proof_failed) {
      const uint32_t block = reassembly.block;
      clearReassemblySlot(slot);
      reassembly.block = block;
      const uint16_t fragment_data = fetchFragmentData();
      reassembly.need = frag_full_mask((blockLen(block) + fragment_data - 1u) / fragment_data);
    }
    const bool partial_v2 = _wire_v2_session && reassembly.wire_v2 && reassembly.mask != 0 &&
        !reassembly.awaiting_proof;
    if (partial_v2 && reassembly.wire_stalls >= 1) {
      // A v2 seeder may disappear after establishing a representation while only deployed legacy seeders
      // remain. Keep one sparse retry, then fall back the whole flight to the universal profile. Clearing
      // every slot prevents geometry/representation mixing and guarantees that old sources can take over.
      if (_direct_session) downgradeDirectTransport();
      else downgradeWireToLegacy(WireFallback::V2Stall);
    }
    if (requestSlot(slot)) {
      // Advance fallback evidence only when the sparse retry enters the
      // transmit queue. Repeated rejection must not erase received fragments.
      if (empty_v2 && _wire_v2_session) ++_wire_empty_stalls;
      if (partial_v2 && _wire_v2_session) ++reassembly.wire_stalls;
      _retry_slot = (uint8_t)((slot + 1) % OTA_FETCH_PIPELINE);
    }
    return;
  }
}

bool OtaManager::recoverStalledGfskFetch() {
  if (!_gfsk_recovery_enabled) return false;
  const uint32_t retry_window = 3u * fetchRetryTimeoutMs();
  const uint32_t stall_ms = retry_window > 12000u ? retry_window : 12000u;
  if (uint32_t(_now_ms - _gfsk_last_progress_at) < stall_ms) return false;
  if (_gfsk_recovery_attempts >= 2) {
    failFetch(FETCH_ERROR_DATA_TIMEOUT);
    return true;
  }

  if (_have && !_gfsk_recovery_attempts) _fetch->checkpoint();
  const uint8_t attempts = _gfsk_recovery_attempts + 1;
  const bool direct_proven = _gfsk_direct_proven;
  const bool retry_direct = _gfsk_direct_retry_pending;
  clearReassembly();
  _gfsk_recovery_attempts = attempts;
  _gfsk_direct_proven = direct_proven;
  _gfsk_direct_retry_pending = retry_direct;
  // A lost reply can leave the session on legacy geometry permanently. Probe
  // the same radio and manifest again without touching any verified block.
  restartGfskWire(direct_proven);
  OTA_DBG("OTA: retry stalled GFSK transfer, retaining %u verified blocks\n", (unsigned)_have);
  fillPipeline();
  return true;
}

void OtaManager::restartGfskWire(bool try_direct) {
  invalidateDirectTransport();
  _receive_cadence.reset();
  _wire_v2_session = _wire_v2_enabled;
  _wire_v2_confirmed = false;
  _wire_allow_deflate = _wire_v2_session && _deflate_decode != nullptr;
  _wire_empty_stalls = 0;
  _direct_session = try_direct && _direct_transport_enabled && _wire_v2_session
      && _fetch_route.profile < 2 && _max_hops == 0;
  _direct_confirmed = false;
  _fetch_route.direct = _direct_session;
}

// Walk missing blocks in serial order, excluding blocks already assigned to a pipeline slot.
uint32_t OtaManager::pickMissingBlock() {
  if (_fbc == 0) return _fbc;
  for (uint32_t i = 0; i < _fbc; i++) {
    if (blockInPipeline(i)) continue;
    bool present;
    if (!readBlockPresent(i, present)) {
      // Unknown is not missing: requesting a committed block would retain an
      // occupied slot after its duplicate DATA is discarded on recovery.
      failFetch(FETCH_ERROR_STORAGE);
      return _fbc;
    }
    if (!present) return i;
  }
  return _fbc;
}

void OtaManager::loop() {
#if defined(OTA_SETTINGS_SPILL) && defined(OTA_HYBRID_RAM_STORE) && defined(NRF52_PLATFORM)
  if (_fstate == COMPLETE && ota_settings().owner &&
      (uint32_t)(_now_ms - _fetch_wait_since_ms) >= 15u * 60u * 1000u)
    failFetch(FETCH_ERROR_DATA_TIMEOUT);
#endif
  releaseIdleColdBuffers();
  // Each source owns its own pending/retry state, so a burst of advertisements cannot overwrite another
  // seeder's query. Initial requests ask for all; recovery asks only for missing HAVE fragments.
  for (uint8_t i = 0; i < _n_src; i++) {
    Source& s = _sources[i];
    if (s.query_pending && (int32_t)(_now_ms - s.query_at) >= 0) {
      uint32_t want = 0;
      if (s.have_total) {
        uint32_t full = s.have_total >= 32 ? UINT32_MAX : ((1UL << s.have_total) - 1);
        want = full & ~s.have_mask;
      }
      if (sendQuery(s.seeder, s.digest, 0, want)) {
        s.query_pending = false;
        s.query_retry_at = armedDeadline(_now_ms, retryDelay(OTA_CATALOG_RETRY_MS));
      }
    } else if (s.query_owned && !s.have_catalog && !s.query_pending && s.query_retry_at &&
               (int32_t)(_now_ms - s.query_retry_at) >= 0 && s.query_retries < OTA_CATALOG_MAX_RETRY) {
      uint32_t want = 0;
      if (s.have_total) {
        uint32_t full = s.have_total >= 32 ? UINT32_MAX : ((1UL << s.have_total) - 1);
        want = full & ~s.have_mask;
      }
      if (sendQuery(s.seeder, s.digest, 0, want)) {
        s.query_retries++;
        s.query_retry_at = armedDeadline(_now_ms, retryDelay(OTA_CATALOG_RETRY_MS));
      }
    }
  }
  if (_fstate == VERIFYING_STAGED) {
    verifyStagedStep();
    return;
  }
  if (_fstate == WANT_MANIFEST) {
    // Retry GET_MANIFEST ONLY when a tick passed with no new fragment - re-bursting every tick would congest
    // the link and burn the retry cap while fragments are still arriving (mirrors FETCHING + WANT_LEAVES).
    // Give up after a cap of stalled retries so an unreachable mid doesn't pin the single fetch slot forever.
    if (_mf_mask == _loop_last_mfmask) {
      if (_mf_retries >= OTA_MANIFEST_MAX_RETRY) { failFetch(FETCH_ERROR_MANIFEST_TIMEOUT); return; }
      GetManifestMsg gm; memcpy(gm.manifest_id, _fid, 4);
      // request only the manifest fragments still missing; 0xFFFF ("send all") until we know frag_total
      gm.want_mask = (_mf_total > 0) ? (uint16_t)(frag_full_mask(_mf_total) & ~_mf_mask) : 0xFFFF;
      if (gm.want_mask == 0) gm.want_mask = 0xFFFF;    // safety: never send an empty request
      uint8_t b[16];
      if (emit(b, encode_get_manifest(b, sizeof(b), gm), false)) ++_mf_retries;
    }
    _loop_last_mfmask = _mf_mask;
    return;
  }
  if (_fstate == WANT_LEAVES) {
    if (_diffing) { diffStep(); return; }   // leaves in - diff the seed a batch at a time (non-blocking)
    // Re-request ONLY when a whole tick passed with no new fragment - otherwise re-bursting the holes every
    // tick congests the link (and burns the retry cap) while fragments are still streaming in. On a stall,
    // ask for just the missing bitmap (anti-burst); give up (FAILED) after a cap of stalled retries.
    if (_lv_mask == _loop_last_lvmask) {
      if (_lv_retries >= OTA_LEAVES_MAX_RETRY) { failFetch(FETCH_ERROR_LEAVES_TIMEOUT); return; }
      GetLeavesMsg gl; memcpy(gl.manifest_id, _fid, 4);
      gl.want_mask = (_lv_total > 0) ? (uint16_t)(frag_full_mask(_lv_total) & ~_lv_mask) : 0xFFFF;
      if (gl.want_mask == 0) gl.want_mask = 0xFFFF;    // safety: never send an empty request
      OTA_DBG("OTA: GET_LEAVES retry=%u want=%04x (mask=%04x/%u)\n",
              (unsigned)_lv_retries, (unsigned)gl.want_mask, (unsigned)_lv_mask, (unsigned)_lv_total);
      uint8_t b[16];
      if (emit(b, encode_get_leaves(b, sizeof(b), gl), false)) ++_lv_retries;
    }
    _loop_last_lvmask = _lv_mask;
    return;
  }
  if (_fstate != FETCHING) return;
  if (recoverStalledGfskFetch()) return;
  if (_flight_request_pending) { requestFlight(); return; }
  if (activePipelineSlots() == 0) {
    requestMissing();
    return;
  }
  // The main loop may still tick each second for discovery, but block recovery waits for the calculated
  // response train: current SF/BW airtime * outstanding packets * source/relay transmissions * duty pacing.
  // Every newly accepted fragment/proof restarts the deadline; duplicate flood copies do not.
  if ((uint32_t)(_now_ms - _fetch_wait_since_ms) >= fetchRetryTimeoutMs()) requestMissing();
}

// ---------------- dispatch ----------------

bool OtaManager::on_message(const uint8_t* msg, uint16_t len, OtaReplyRoute route) {
  if (route.direct && (!_direct_transport_enabled || route.profile >= 2 ||
      len > OTA_DIRECT_MESSAGE_MAX)) return false;
  const OtaReplyRoute previous = _request_route;
  _request_route = route;
  const bool consumed = dispatchMessage(msg, len);
  _request_route = previous;
  return consumed;
}

bool OtaManager::dispatchMessage(const uint8_t* msg, uint16_t len) {
  switch (ota_msg_type(msg, len)) {
    case OTA_ADV:          handleAdv(msg, len); return false;
    case OTA_QUERY:        handleQuery(msg, len); return false;
    case OTA_HAVE:         handleHave(msg, len); return false;
    case OTA_GET_MANIFEST: return handleGetManifest(msg, len);
    case OTA_MANIFEST:     handleManifest(msg, len); return false;
    case OTA_GET_LEAVES:   return handleGetLeaves(msg, len);
    case OTA_LEAVES:       handleLeaves(msg, len); return false;
    case OTA_REQ:          return handleReq(msg, len);
    case OTA_DATA:         return handleData(msg, len);
    case OTA_REQ_PROOF:    return handleReqProof(msg, len);
    case OTA_PROOF:        return handleProof(msg, len);
    default: return false;
  }
}

} // namespace ota
} // namespace mesh
