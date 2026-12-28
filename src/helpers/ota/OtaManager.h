#pragma once

#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include "OtaFormat.h"
#include "OtaMemoryPolicy.h"
#include "OtaTiming.h"
#include "OtaReceiveCadence.h"
#include "OtaPacketPacer.h"
#include "OtaProtocol.h"
#include "OtaDirectWire.h"
#include "OtaByteIO.h"
#include "OtaStore.h"
#include "MotaContainer.h"
#include "OtaSource.h"
#include "MerkleTree.h"
#ifndef OTA_TRANSFER_DIAGNOSTICS
#define OTA_TRANSFER_DIAGNOSTICS 1
#endif
#if OTA_BOUNDED_SOURCE_PROOFS
#include "SourceMerkleProof.h"
#endif

// Transport-agnostic OTA session engine (docs/ota_protocol.md Section 5/Section 8). It SERVES a complete `.mota`
// (answering GET_MANIFEST / REQ) and/or FETCHES one into an OtaStore (verifying every block against
// the signed merkle root via proofs). It is portable (no Arduino / radio / Ed25519) so it can be
// driven by a host simulation; a thin Mesh adapter wires it to PAYLOAD_TYPE_OTA on device.
//
// Transfer accepts deployed 1 KiB and new 2 KiB logical blocks. A server paces each block's self-describing
// DATA fragments through a bounded response queue and follows them with the Merkle PROOF. A short
// radio-aware turnaround gap lets a
// legacy fetcher send its immediate REQ_PROOF without colliding with that proactive proof; newer fetchers wait
// briefly for the proactive proof and retain REQ_PROOF as a loss/legacy-server fallback.

namespace mesh {
namespace ota {

// Try to emit one OTA message (one packet payload). `flood`=true for announce/query, false for direct
// replies. False applies backpressure: the manager retains paced DATA/PROOF egress and tries it again.
typedef bool (*OtaSend)(void* ctx, const uint8_t* msg, uint16_t len, bool flood);

// Deferred replies retain the request's radio session, without changing the
// portable send callback or putting radio-routing metadata on the OTA wire.
struct OtaReplyRoute {
  uint32_t generation = 0;
  uint8_t profile = 0xFF;  // no radio affinity (portable callers)
  bool direct = false;    // negotiated zero-hop raw/KISS wire, not routed Packet data
  bool operator==(const OtaReplyRoute& other) const {
    return profile == other.profile && generation == other.generation && direct == other.direct;
  }
};
static_assert(sizeof(OtaReplyRoute) == 8, "Direct OTA must use existing route padding");
typedef bool (*OtaReplyRouteValid)(void* ctx, const OtaReplyRoute& route);

inline constexpr uint32_t ota_advance_direct_epoch(uint32_t previous) {
  return previous == UINT32_MAX ? 1u : previous + 1u;
}

// Device admission is separate from portable block transport. Signed-only
// automatic fetches must authenticate the manifest before touching staging.
typedef bool (*OtaManifestAdmit)(void* ctx, const MotaManifest& manifest);

// Read `len` payload bytes at offset `off` from the serve source (flash-backed self-serve); false on
// error. nullptr means the payload is a contiguous RAM buffer (the staged `.mota`).
typedef bool (*ServeReadFn)(void* ctx, uint32_t off, uint8_t* buf, uint32_t len);

// Optional full raw-RFC1951 transport codec (stored, fixed-Huffman, and dynamic-Huffman blocks). Compression
// is a wire optimization only: the receiver inflates exactly one authenticated logical block before Merkle
// verification and writes the original `.mota` bytes to its store. Returning false, an empty result, or a
// result no smaller than the source selects raw v2 DATA. A decoder must reject output overflow, truncated
// streams, and trailing compressed input; OtaManager also checks that it produced exactly the manifest-derived
// block length before accepting a proof.
typedef bool (*OtaDeflateEncodeFn)(void* ctx, const uint8_t* src, uint16_t src_len,
                                   uint8_t* dst, uint16_t dst_cap, uint16_t* dst_len);
typedef bool (*OtaDeflateDecodeFn)(void* ctx, const uint8_t* src, uint16_t src_len,
                                   uint8_t* dst, uint16_t dst_cap, uint16_t* dst_len);
// Optional source-side fast path for a host/archive that already has an independently compressed logical
// block. It avoids carrying a DEFLATE encoder on the embedded seeder. The result has the same strict bounds
// and deterministic-per-block contract as OtaDeflateEncodeFn.
typedef bool (*ServeDeflateReadFn)(void* ctx, uint16_t block, uint8_t* dst,
                                   uint16_t dst_cap, uint16_t* dst_len);

#ifndef OTA_PROOFGEN_SCRATCH
  #if defined(ESP32_PLATFORM)
    #define OTA_PROOFGEN_SCRATCH 16384  // maximum source leaves; <=4096 blocks (8 MiB at 2 KiB/block)
  #elif defined(OTA_SD_STORE)
    #define OTA_PROOFGEN_SCRATCH 8192  // SD archive can seed <=2048 blocks (about 4 MiB at 2 KiB/block)
  #else
    #define OTA_PROOFGEN_SCRATCH 4096  // maximum source leaves (supports up to 1024 blocks)
  #endif
#endif

#ifndef OTA_SOURCE_BUFFER_IDLE_MS
#define OTA_SOURCE_BUFFER_IDLE_MS 30000u // retain an unpinned source cache briefly between requests
#endif
static_assert(OTA_SOURCE_BUFFER_IDLE_MS > 0u && OTA_SOURCE_BUFFER_IDLE_MS < 0x80000000u,
              "OTA source-buffer idle interval must support wrap-safe elapsed time");

#ifndef OTA_MAX_BLOCK
#define OTA_MAX_BLOCK 2048          // largest logical block (Merkle leaf / independent DEFLATE unit)
#endif
static_assert(OTA_MAX_BLOCK <= OTA_DATA_V2_MAX_ENCODED,
              "OTA_MAX_BLOCK exceeds the negotiated v2 DATA descriptor");

// Live application capability advertised by `ota status` / `ota self`. Keep this tied to the actual
// receive/reassembly buffers rather than a release label so a host can safely choose package geometry.
static constexpr uint16_t ota_max_block_capability() { return (uint16_t)OTA_MAX_BLOCK; }
#ifndef OTA_CHECKPOINT_BLOCKS
#define OTA_CHECKPOINT_BLOCKS 4     // persist progress (store.checkpoint) every N committed blocks (resume)
#endif
#ifndef OTA_ADVERT_INTERVAL_MINS
#define OTA_ADVERT_INTERVAL_MINS 1440   // re-advertise our served set every N minutes after the boot burst (24h)
#endif
#ifndef OTA_HOP_LIMIT_DEFAULT
#define OTA_HOP_LIMIT_DEFAULT 3         // default OTA flood reach in hops: accept <= N, relay while < N (0=direct)
#endif
#ifndef OTA_MF_FRAG
#define OTA_MF_FRAG 176             // manifest bytes per OTA_MANIFEST fragment (<= MAX_PACKET_PAYLOAD - header)
#endif
#ifndef OTA_MF_MAXFRAG
#define OTA_MF_MAXFRAG 4            // max manifest fragments (the fixed 197 B manifest is always 2)
#endif
#ifndef OTA_MANIFEST_MAX_RETRY
#define OTA_MANIFEST_MAX_RETRY 20   // give up (FAILED) after this many GET_MANIFEST retries - frees the slot
#endif
#ifndef OTA_AUTOFETCH_FAILURE_BACKOFF_MS
#define OTA_AUTOFETCH_FAILURE_BACKOFF_MS 60000u
#endif
#ifndef OTA_AUTOFETCH_FAILURE_MAX_BACKOFF_MS
#define OTA_AUTOFETCH_FAILURE_MAX_BACKOFF_MS 900000u
#endif
static_assert(OTA_AUTOFETCH_FAILURE_BACKOFF_MS > 0u &&
              OTA_AUTOFETCH_FAILURE_BACKOFF_MS <= OTA_AUTOFETCH_FAILURE_MAX_BACKOFF_MS &&
              OTA_AUTOFETCH_FAILURE_MAX_BACKOFF_MS < 0x80000000u,
              "OTA automatic failure cooldown must support wrap-safe elapsed time");
#ifndef OTA_MANIFEST_SERVE_QUEUE
#define OTA_MANIFEST_SERVE_QUEUE 4  // bounded manifest response descriptors (fragments are emitted one at a time)
#endif
#ifndef OTA_MANIFEST_EGRESS_MIN_GAP_MS
#define OTA_MANIFEST_EGRESS_MIN_GAP_MS 100  // minimum fast-link TX-to-RX turnaround allowance
#endif
#ifndef OTA_MANIFEST_EGRESS_MAX_GAP_MS
#define OTA_MANIFEST_EGRESS_MAX_GAP_MS 1000 // do not outrun the receiver's one-second retry observation
#endif
#ifndef OTA_PROOF_EGRESS_DRAIN_PACKETS
#define OTA_PROOF_EGRESS_DRAIN_PACKETS 3     // one active TX plus the two paced-response queue credits
#endif
#ifndef OTA_PROOF_EGRESS_MIN_GAP_MS
#define OTA_PROOF_EGRESS_MIN_GAP_MS 100      // fast-link legacy request turnaround floor
#endif
#ifndef OTA_PROOF_EGRESS_MAX_GAP_MS
#define OTA_PROOF_EGRESS_MAX_GAP_MS 3000     // bounded by the legacy receiver's normal retry cadence
#endif
// Leaf-diff warm-start (motatool folder-capture only): bulk-fetch the target's leaves[], diff a seed build
// locally, pull DATA only for mismatches. OTA_LEAVES is bitmap-fragmented like OTA_MANIFEST so a want_mask
// retry never re-bursts (anti-deadlock). The mask is a fixed uint16, so leaves are capped at MAXFRAG frags.
#ifndef OTA_LEAVES_FRAG
#define OTA_LEAVES_FRAG 176         // leaf bytes per OTA_LEAVES fragment (<= MAX_PACKET_PAYLOAD - 7 header) = 44 leaves
#endif
#ifndef OTA_LEAVES_MAXFRAG
#define OTA_LEAVES_MAXFRAG 16       // fixed want_mask width (uint16) -> at most 16 leaf fragments
#endif
#ifndef OTA_DIFF_MAX_BLOCKS
#define OTA_DIFF_MAX_BLOCKS 704     // = MAXFRAG*(OTA_LEAVES_FRAG/4); warm-start unavailable above this (full fetch)
#endif
#ifndef OTA_LEAVES_MAX_RETRY
#define OTA_LEAVES_MAX_RETRY 20     // give up (FAILED) after this many GET_LEAVES retries
#endif
#ifndef OTA_DIFF_BATCH
#define OTA_DIFF_BATCH 48           // seed blocks diffed per loop tick (bounded so the diff never blocks the
#endif                              // main loop long enough to starve the radio / trip the watchdog)
#ifndef OTA_MAX_SOURCES
#define OTA_MAX_SOURCES 12          // heard OTA sources (beacon senders) tracked (LRU); ~12 B each
#endif
#ifndef OTA_MAX_SERVE
  #if defined(OTA_SD_STORE)
    #define OTA_MAX_SERVE 255        // protocol maximum: own fw plus up to 254 persistent SD archive entries
  #else
    #define OTA_MAX_SERVE 24         // own fw plus a 23-step external bridge chain (fragmented OTA_HAVE)
  #endif
#endif
#ifndef OTA_MAX_SOURCE_OBJ
#define OTA_MAX_SOURCE_OBJ 4        // external MotaSource objects (folders/transports) attached at once
#endif
#ifndef OTA_SRC_MANIFEST_MAX
#define OTA_SRC_MANIFEST_MAX 256    // manifest-minus-leaves buffer for the loaded source mota (head+sig+approval)
#endif
#ifndef OTA_MAX_CATALOG
#define OTA_MAX_CATALOG 255          // protocol maximum; large SD seeders must remain browsable remotely
#endif
#ifndef OTA_INLINE_CATALOG
#define OTA_INLINE_CATALOG 12        // keep the common case static; expand to OTA_MAX_CATALOG only on demand
#endif
#if OTA_INLINE_CATALOG < 1
#error "OTA_INLINE_CATALOG must be at least 1"
#endif
#if OTA_INLINE_CATALOG > OTA_MAX_CATALOG
#undef OTA_INLINE_CATALOG
#define OTA_INLINE_CATALOG OTA_MAX_CATALOG
#endif
#ifndef OTA_QUERY_MIN_MS
#define OTA_QUERY_MIN_MS 300        // min delay before sending a catalog query (overhear-suppression window)
#endif
#ifndef OTA_QUERY_SPREAD_MS
#define OTA_QUERY_SPREAD_MS 4000    // random jitter span so 50 neighbours don't all query at once (storm)
#endif
#ifndef OTA_CATALOG_RETRY_MS
#define OTA_CATALOG_RETRY_MS 15000  // wait for a fragmented HAVE burst before requesting only its holes
#endif
#ifndef OTA_CATALOG_MAX_RETRY
#define OTA_CATALOG_MAX_RETRY 5     // bound retries until the source's next ADV or an explicit `ota ls`
#endif
#ifndef OTA_REQ_SPREAD_MS
#define OTA_REQ_SPREAD_MS 3000      // initial random hold before a fetch's first REQ (de-sync N fetchers)
#endif
#ifndef OTA_REQ_SUPPRESS_MS
#define OTA_REQ_SUPPRESS_MS 2500    // after overhearing a peer's REQ for a block, don't also request it -
#endif                              // its DATA is broadcast and will fill our hole too (swarm de-dup)
#ifndef OTA_SERVE_SUPPRESS_MS
#define OTA_SERVE_SUPPRESS_MS 1500  // don't re-serve a block whose DATA we just overheard another holder send
#endif                              // (so multiple sources of the same mota don't duplicate-broadcast it)
#ifndef OTA_FRAG_DATA
#define OTA_FRAG_DATA 160           // deployed legacy DATA geometry; never change in place
#endif
#ifndef OTA_FRAG_DATA_V2
#define OTA_FRAG_DATA_V2 171        // negotiated DATA geometry (13-byte overhead => 184-byte packet payload)
#endif
#ifndef OTA_SERVE_QUEUE
#define OTA_SERVE_QUEUE 4           // requested blocks retained without allocating one packet per fragment
#endif
#if OTA_SERVE_QUEUE < 1
#error "OTA_SERVE_QUEUE must be at least 1"
#endif
#ifndef OTA_PROOF_GRACE_MS
#define OTA_PROOF_GRACE_MS 500      // wait for the server's proactive proof before legacy REQ_PROOF fallback
#endif
#ifndef OTA_FETCH_PIPELINE
#define OTA_FETCH_PIPELINE 2        // max blocks in one adaptive request flight
#endif
#if OTA_FETCH_PIPELINE < 1
#error "OTA_FETCH_PIPELINE must be at least 1"
#endif
#if OTA_FETCH_PIPELINE > OTA_REQ_MAX_ITEMS
#error "OTA_FETCH_PIPELINE exceeds the OTA_REQ window wire limit"
#endif
#ifndef OTA_FETCH_PIPELINE_INITIAL
#define OTA_FETCH_PIPELINE_INITIAL 1 // probe every session conservatively, then grow one block per clean flight
#endif
#if OTA_FETCH_PIPELINE_INITIAL < 1 || OTA_FETCH_PIPELINE_INITIAL > OTA_FETCH_PIPELINE
#error "OTA_FETCH_PIPELINE_INITIAL must be between 1 and OTA_FETCH_PIPELINE"
#endif
#ifndef OTA_FETCH_RETRY_MIN_MS
#define OTA_FETCH_RETRY_MIN_MS 5000       // unanswered/empty flight: allow host and relay turnaround
#endif
#ifndef OTA_FETCH_RETRY_PARTIAL_MIN_MS
#define OTA_FETCH_RETRY_PARTIAL_MIN_MS 1500 // after valid DATA, recover missing holes promptly on fast links
#endif
#ifndef OTA_FETCH_RETRY_MAX_MS
#define OTA_FETCH_RETRY_MAX_MS 60000      // bound loss recovery when configured radio settings are impractical
#endif
#ifndef OTA_FETCH_RETRY_GUARD_MS
#define OTA_FETCH_RETRY_GUARD_MS 500      // processing/CAD/queue jitter beyond calculated on-air service
#endif
#ifndef OTA_FETCH_RETRY_FALLBACK_MS
#define OTA_FETCH_RETRY_FALLBACK_MS 5000  // portable-host fallback until the Mesh adapter supplies airtime
#endif
// nRF52 note: a flash page-erase halts the CPU (~85 ms, code runs from flash) and starves the LoRa RX,
// so writing to flash on every received packet drops in-flight DATA and the transfer stalls. The SD-safe
// driver (Adafruit flash_nrf5x) always erases on flush, so there is no erase-free write; instead
// OtaStoreFlashNrf52 COALESCES to the 4 KB page (the erase unit) and writes each page once - RAM stays
// O(one page), never O(mota). It pins flash page 0 (header+manifest+merkle leaves, which update all
// transfer long) in RAM and streams the payload through one sliding page buffer, flushing page 0 and the
// last page at finalize() (radio idle). Flash is then touched ~once per 4 KB (~1 per 4 blocks), not per
// packet; a small delta that fits page 0 does ZERO flash I/O until COMPLETE. (Pacing alone is not enough.)

class OtaManager {
public:
  OtaManager();
  ~OtaManager();
  OtaManager(const OtaManager&) = delete;
  OtaManager& operator=(const OtaManager&) = delete;

  // PAUSED: a folder-destination write failed mid-transfer (the seeder link dropped). Progress is held on
  // the host; the manager stops requesting and does NOT fall back to RAM/flash. resumeStaged() (called on
  // reconnect) re-STATs the host file, recomputes which blocks are missing, and resumes.
  enum FetchState : uint8_t {
    IDLE, WANT_MANIFEST, WANT_LEAVES, VERIFYING_STAGED, FETCHING,
    COMPLETE, FAILED, PAUSED
  };

  // A manual pull is acknowledged only after the manager has actually acquired the receive slot. This
  // keeps the CLI from reporting "OK pulling" when there is no store or another transfer is still active.
  enum PullResult : uint8_t {
    PULL_STARTED, PULL_RESUMED, PULL_NO_STORE, PULL_BUSY, PULL_BAD_MID
  };

  // Terminal failures remain visible in `ota status` instead of collapsing back to an indistinguishable
  // IDLE/no-download state. Values are deliberately coarse: they are operator diagnostics, not wire data.
  enum FetchError : uint8_t {
    FETCH_ERROR_NONE,
    FETCH_ERROR_MANIFEST,
    FETCH_ERROR_HASH_ALGO,
    FETCH_ERROR_VERSION,
    FETCH_ERROR_CODEC,
    FETCH_ERROR_GEOMETRY,
    FETCH_ERROR_TOO_LARGE,
    FETCH_ERROR_STORAGE,
    FETCH_ERROR_INTEGRITY,
    FETCH_ERROR_MANIFEST_TIMEOUT,
    FETCH_ERROR_LEAVES_TIMEOUT,
    FETCH_ERROR_RADIO_SESSION,
    FETCH_ERROR_DATA_TIMEOUT
  };

  // Sentinel for "no block" in the reassembly / peer-REQ / recently-served slots (a real block index is
  // a small uint16, so 0xFFFFFFFF is never valid).
  static const uint32_t NO_BLOCK = 0xFFFFFFFFu;

  // --- multi-mota serve ---  A ServeView is everything a serve handler needs for ONE mota. Two can be
  // resident: view0 = our own fw / a RAM `.mota` (always loaded), plus one on-demand source view that is
  // (re)loaded from a MotaSource when a request targets a different external mota. Requests dispatch by
  // manifest_id (carried in every fetch message) -> the matching ServeView via resolve().
  struct ServeView {
    bool          valid = false;
    MotaManifest  m;                       // parsed manifest (fields/pointers into the backing buffers)
    uint16_t      mfl = 0;                 // manifest-minus-leaves length (the OTA_MANIFEST payload)
    ServeReadFn   read = nullptr;          // payload reader (nullptr => m.payload is contiguous in RAM)
    void*         read_ctx = nullptr;
    ServeDeflateReadFn read_deflated = nullptr; // optional host/source-generated raw-DEFLATE block
    void*         deflate_ctx = nullptr;
    uint8_t*      scratch = nullptr;       // optional encoded DATA output, not Merkle proof storage
    uint32_t      scratch_sz = 0;
  };
  // A lightweight catalog entry: what we advertise per mota + how to load its ServeView on demand.
  struct ServeEntry {
    // This is not a wire/persistent layout. Source admission proves the fixed
    // header/leaves/payload geometry, so cache each field once and reconstruct
    // the three derived offsets/sizes instead of retaining another MotaDesc.
    MotaSource* src = nullptr;             // load from this external source ...
    uint32_t    target_id = 0, fw_version = 0;
    uint32_t    have_count = 0;            // complete sources hold every block
    uint32_t    payload_size = 0;
    uint8_t     mid[4] = {};
    uint8_t     codec_id = 0, flags = 0;
    bool        is_self = false;           // true => entry is view0 (our own fw / RAM mota)
    uint8_t     src_idx = 0;               // ... at this index
    uint8_t     block_size_log2 = 0, source_caps = 0;

    void cacheDescriptor(const MotaDesc& d) {
      memcpy(mid, d.mid, sizeof(mid));
      target_id = d.target_id; fw_version = d.fw_version;
      codec_id = d.codec_id; flags = d.flags; have_count = d.block_count;
      payload_size = d.payload_size;
      block_size_log2 = d.block_size_log2; source_caps = d.source_caps;
    }
    MotaDesc descriptor() const {
      MotaDesc d;
      if (!have_count) return d;
      memcpy(d.mid, mid, sizeof(mid));
      d.target_id = target_id; d.fw_version = fw_version;
      d.codec_id = codec_id; d.flags = flags; d.block_count = have_count;
      d.payload_size = payload_size;
      d.block_size_log2 = block_size_log2; d.source_caps = source_caps;
      d.leaves_off = 8u + MOTA_MFL;
      d.payload_off = d.leaves_off + have_count * 4u;
      d.total_size = d.payload_off + payload_size + 5u;
      return d;
    }
  };
  static_assert(sizeof(ServeEntry) ==
                    ((sizeof(MotaSource*) + 28u + alignof(MotaSource*) - 1u)
                      / alignof(MotaSource*)) * alignof(MotaSource*),
                "OTA source catalog must not duplicate validated descriptor fields");
  // Context for the source-payload reader trampoline.
  struct SrcReadCtx { MotaSource* src; uint8_t idx; uint32_t payload_off; };

  void begin(uint32_t my_target_id, OtaSend send, void* ctx);

  // --- serve ---  Provide a complete, contiguous `.mota` to serve (caller keeps it alive).
  bool serve(const uint8_t* mota, uint32_t len);
  // Serve from a non-contiguous source (e.g. our own firmware in flash): a pre-assembled manifest
  // (manifest-minus-leaves, `mfl` bytes), the pre-computed merkle `leaves` (kept alive by caller), and a
  // `read` callback for payload blocks. Lets a node host its own image without holding it in RAM.
  bool serve_self(const uint8_t* manifest, uint16_t mfl, const uint8_t* leaves, uint32_t block_count,
                  uint8_t* proof_scratch, uint32_t proof_scratch_sz, ServeReadFn read, void* ctx);
  // Attach an external "folder" of `.mota` images (USB-serial daemon, BLE, WiFi URLs, NFS/samba, ...).
  // The node then advertises + RELAYS them transparently alongside its own fw - peers just see more mOTAs.
  // Re-enumerates the source into the serve registry. Returns false if no slots remain. (Trustless: the
  // fetcher verifies merkle+signature, so the source is never trusted - see OtaSource.h.)
  bool add_source(MotaSource* src);
  // Detach one source without disturbing other attached sources (for example, keep the persistent SD
  // archive attached while a temporary host-folder link comes and goes).
  bool remove_source(MotaSource* src);
  // Re-read every attached source's catalog (call when the folder's contents change). Rebuilds entries
  // [1..] from the sources; entry 0 (our own fw) is preserved.
  void refresh_sources();
  // Drop all external sources (keep serving our own fw).
  void clear_sources();
  // Stop serving the primary caller-owned image while preserving attached sources.
  // Call this before releasing or overwriting the primary image's backing buffer.
  void clear_primary();
  // Identify the actual primary backing manifest, not just the view0 catalog
  // slot: that slot can also contain a manually staged image of another build.
  bool servingPrimaryManifest(const uint8_t* manifest) const {
    return _view0.valid && _view0.m.manifest_start == manifest;
  }
  uint8_t servedCount() const { return _n_serve; }   // total mOTAs we offer (own fw + folder)
  bool sourceCatalogComplete() const { return _sources_complete; }
  bool takeSourceReadyAnnouncement() {
    const bool ready = _source_announce_pending;
    _source_announce_pending = false;
    return ready;
  }
  // Per-source enumeration accounting. `offered` is what the attached host/source reported; `advertised`
  // is what fit in this build's serve registry after validation/deduplication/capacity limits.
  bool sourceStats(const MotaSource* src, uint16_t& offered, uint16_t& advertised) const;
  // Read-only view of one served entry (for `ota serve` listing): mid/target/fwver/codec/flags + is_self.
  const ServeEntry* servedEntry(uint8_t i) const { return i < _n_serve ? &_serve[i] : nullptr; }
  // 4-byte fingerprint of our served set (== the set_digest carried in the beacon); for admin OTA stats.
  void servedDigest(uint8_t out[4]) const { setDigest(out); }

  // Broadcast the tiny per-node BEACON (OTA_ADV): seeder_id + count + set-digest of everything we serve.
  // Constant size regardless of how many mOTAs - peers ask for the catalog via OTA_QUERY only on interest.
  void announce();

  // --- fetch ---  Provide the staging store; fetching starts on a matching OTA_ADV.
  void set_fetch_store(OtaStore* s) { _fetch = s; }
  // Install either side of the optional per-block transport codec. A receiver with no decoder still uses
  // negotiated 171-byte raw DATA; a source with no encoder automatically returns raw DATA. Context lifetimes
  // are caller-owned and independent because a relay/seeder may fetch and serve at the same time.
  void set_transport_deflate_encoder(OtaDeflateEncodeFn fn, void* ctx = nullptr) {
    _deflate_encode = fn; _deflate_encode_ctx = ctx;
  }
  void set_transport_deflate_decoder(OtaDeflateDecodeFn fn, void* ctx = nullptr) {
    _deflate_decode = fn; _deflate_decode_ctx = ctx;
  }
  // Defaults on for moving-forward 171-byte transfers. This switch exists for qualification and emergency
  // rollback; disabling it produces byte-for-byte legacy OTA_REQ/OTA_DATA behavior.
  void set_wire_v2_enabled(bool on) { _wire_v2_enabled = on; }
  // Explicit transport capability, never inferred from block size or a sender.
  // A fetch probes only after a validated zero-hop manifest at max_hops=0.
  void set_direct_transport_enabled(bool on);
  bool directFetchActive() const { return _direct_session; }
  bool directFetchConfirmed() const { return _direct_session && _direct_confirmed; }
  OtaReplyRoute directFetchRoute() const { return _fetch_route; }
  uint32_t directTransportEpoch() const { return _direct_transport_epoch; }

  // Resume a fetch from a container already persisted in the store (after a reboot). want_mid=nullptr is
  // automatic adoption and rechecks current autofetch/target/version policy; a non-null MID is an explicit
  // resume and must match exactly. Re-parses the stored manifest, recomputes geometry, then incrementally
  // rehashes every staged payload block before continuing FETCHING the holes. A fully staged image also has
  // to reproduce the manifest Merkle root before it can become COMPLETE. Returns true if it adopted one.
  // Raw-flash stores require a unique candidate: boot resume cannot guess age
  // from header address, and explicit resume selects by MID/expected target.
  bool resumeStaged(const uint8_t* want_mid);

  // Explicit operator/debug re-adoption of one known MID without starting a network fetch. This installs
  // the same manual intent used by pull(), so target=0 remains a deliberate wildcard and bootloader FULL
  // containers are eligible for the separately authenticated manual path. Unlike resumeStaged(nullptr),
  // this never applies boot-time autofetch/version policy.
  bool resumeStagedExplicit(const uint8_t* want_mid, uint32_t expected_target = 0);

  // Hold the current selection across loss of an external destination. Metadata
  // initialization restarts safely; committed transfers reverify their store.
  bool pauseFetchForDisconnect();
  bool resumeFetchAfterReconnect();

  // Manual cross-target override (decision: deliberate role switch, e.g. companion -> repeater on the
  // same hardware). Normally a node only auto-fetches its OWN target_id; `want(T)` makes it accept an
  // ADV for target T instead (T=0 restores auto). The user takes responsibility for HW compatibility;
  // a hw_id brick-safety check is the planned safety layer (see docs/ota_protocol.md / plan).
  void want(uint32_t target_id) { _desired_target = target_id; reDiscover(); }
  uint32_t wanted() const { return _desired_target; }
  uint32_t target() const { return _target; }   // this node's own OTA target_id (set in begin)

  // Pull a SPECIFIC advertised mOTA by manifest_id (the CLI also accepts a current catalog index),
  // not just any firmware for the target. mid=nullptr clears the filter (accept any mid for the target).
  void want_mid(const uint8_t* mid) {
    if (mid) { for (int i = 0; i < 4; i++) _desired_mid[i] = mid[i]; _have_desired_mid = true; }
    else _have_desired_mid = false;
    reDiscover();
  }

  // Begin fetching a chosen mid now (sets want + starts the manifest fetch / resume). Used by `ota pull`
  // once the user picks a catalogued mOTA (the source is reached via the flooded GET_MANIFEST).
  // `validate` enables the motatool folder-capture warm-start: bulk-fetch the target leaves, diff a seed
  // build already staged in the destination, and pull DATA only for the differing blocks. Ignored unless a
  // seed is present (a plain fetch just re-transfers everything). Normal P2P pulls pass false.
  PullResult pull(const uint8_t* mid, uint32_t target, bool validate = false);
  // Capture an advertised container for relaying, not installation. Archive pulls accept every codec and
  // target because the receiver only verifies and stores bytes; it never tries to apply the result locally.
  PullResult pull_archive(const uint8_t* mid, uint32_t target, bool validate = false);
  // Ask every known source for its catalog (populates `ota neighbors`). Async - rows arrive via OTA_HAVE.
  void queryAll();
  // Coarse clock for source/catalog ages + LRU (the Mesh adapter feeds millis; 0 in host tests is fine).
  void set_clock(uint32_t ms) { _now_ms = ms; }
  bool set_speed(float speed);
  void set_gfsk_recovery(bool enabled, bool fast_partial_retry = false);
  float speed() const { return _speed; }
  // Sender-only, loss-responsive packet pacing. This does not alter discovery,
  // proof, or retry timers; the user's persisted speed remains an upper bound.
  float adaptivePacketSpeed() const { return _packet_pacer.pace(); }
  float adaptivePacketSpeed(uint8_t profile) const { return _packet_pacer.pace(profile); }
  float adaptivePacketSpeed(uint8_t profile, uint32_t generation) const;
  void noteResponseTransmitted(const uint8_t* msg, uint16_t len,
                               const OtaReplyRoute& route, uint32_t now_ms);
  void noteResponseFailed(const uint8_t* msg, uint16_t len,
                          const OtaReplyRoute& route, uint32_t now_ms);
  // Local diagnostics; no extra telemetry packets or protocol fields.
  enum class WireChoice : uint8_t {
    None, Deflate, LegacyRequest, RawRequest, HostRaw, NoEncoder, NoWorkspace, NoGain, EncodeFailed
  };
  enum class WireFallback : uint8_t { None, LegacyPeer, V2Timeout, V2Stall, InflateFailed };
  struct WireStats {
    uint32_t data_packets = 0;
    uint32_t deflated_packets = 0;
    uint32_t data_bytes = 0;
    uint16_t raw_bytes = 0;
    uint16_t encoded_bytes = 0;
    uint16_t fallbacks = 0;
    WireChoice choice = WireChoice::None;
    WireFallback fallback = WireFallback::None;
  };
  const WireStats& wireStats() const {
#if OTA_TRANSFER_DIAGNOSTICS
    return _wire_stats;
#else
    static const WireStats unavailable{};
    return unavailable;
#endif
  }
  bool fetchWireV2() const { return _wire_v2_session; }
  bool fetchAllowsDeflate() const { return _wire_allow_deflate; }
  uint32_t observedDataIntervalMs() const { return _receive_cadence.serviceIntervalMs(0); }
  uint32_t pacedDelay(uint32_t ms) const { return scaleDelay(ms, _speed); }
  // Faster pacing cannot shorten a loss-recovery deadline below the existing
  // physical packet-flight allowance. Slower pacing expands that allowance.
  uint32_t retryDelay(uint32_t ms) const { return scaleDelay(ms, _speed < 1.0f ? _speed : 1.0f); }
  uint32_t loopIntervalMs(uint32_t normal_ms) const {
    // Resume verification and local leaf comparisons do no radio waiting.
    if (_fstate == VERIFYING_STAGED)
      return _gfsk_recovery_enabled && normal_ms > 100u ? 100u : normal_ms;
    if (_fstate == WANT_LEAVES && _diffing) return normal_ms;
    if (_gfsk_recovery_enabled && _fstate == FETCHING) {
      const uint32_t limit = fastGfskRecoveryActive() ? 50u : 200u;
      if (normal_ms > limit) normal_ms = limit;
    }
    return retryDelay(normal_ms);
  }
  // Feed the actual TempRadio packet airtime and dispatcher transmit-spacing factor. The fetch retry
  // deadline then follows SF/BW, configured airtime budget, flight width, and observed/configured path.
  void set_link_timing(uint32_t max_packet_airtime_ms, uint16_t tx_spacing_permille) {
    if (_radio_packet_airtime_ms != max_packet_airtime_ms ||
        _tx_spacing_permille != (tx_spacing_permille < 1000 ? 1000 : tx_spacing_permille))
      _receive_cadence.reset();
    _radio_packet_airtime_ms = max_packet_airtime_ms;
    _tx_spacing_permille = tx_spacing_permille < 1000 ? 1000 : tx_spacing_permille;
  }
  // `relay_hops` is the received packet's path-hash count; one more radio transmission originated it.
  // Keep the longest path seen in this fetch so a shorter duplicate cannot make recovery premature.
  void note_rx_path_hops(uint8_t relay_hops) {
    uint8_t transmissions = relay_hops == 0xFF ? 0xFF : (uint8_t)(relay_hops + 1);
    if (transmissions > _observed_path_transmissions) _observed_path_transmissions = transmissions;
  }

  // Codec compatibility: a node only fetches/accepts firmware it can actually apply. ESP32 A/B accepts
  // full images; nRF52 single-slot does not and disables them (it requires an in-place delta). A manual
  // pull to an external folder may temporarily allow full images because it is capture, not install.
  void set_apply_codec(uint8_t c) { _apply_codec = c; }
  // A platform may apply MORE than one delta codec (ESP32 does both sequential AND in-place, so a single
  // in-place `.mota` can target both ESP32 and nRF52). 0xFF = unset.
  void set_apply_codec2(uint8_t c) { _apply_codec2 = c; }
  void set_accept_full(bool on) { _accept_full = on; }
  void set_accept_bootloader(bool on) { _accept_bootloader = on; }
  bool accepts_bootloader() const { return _accept_bootloader; }
  bool codecOk(uint8_t c) const {
    return (c == CODEC_FULL && _accept_full) || c == _apply_codec || c == _apply_codec2;
  }
  // Bootloader FULL images are a separate, privileged install class. They are
  // admitted only for an explicit MID pull on a self-update-capable build;
  // accepting one must never turn ordinary application FULL images on for an
  // nRF52 single-slot target.
  bool fetchCodecOk(uint8_t c, uint8_t flags, bool manual) const {
    if (c == CODEC_DETOOLS_INPLACE_UPKR && flags != MFLAG_SIGNED) return false;
    const bool bootloader = flags & MFLAG_BOOTLOADER;
    return bootloader ? (_accept_bootloader && manual && c == CODEC_FULL) : codecOk(c);
  }

  // Auto-fetch policy (manual `ota pull` always works regardless): 0=off (discover only), 1=any
  // compatible own-target advert, 2=only signed adverts. Conservative default = off.
  static const uint8_t AUTOFETCH_OFF = 0, AUTOFETCH_ANY = 1, AUTOFETCH_SIGNED = 2;
  void set_manifest_admission(OtaManifestAdmit admit, void* ctx) {
    _admit_manifest = admit; _admit_manifest_ctx = ctx;
  }
  void set_autofetch(uint8_t p) { _autofetch = p; reDiscover(); }
  uint8_t autofetch() const { return _autofetch; }
  // One-way release migration for a legacy identity. Automatic OTA follows the
  // successor target while the running firmware continues to report its own
  // target until that successor is installed. Manual pulls are unaffected.
  void set_auto_migration_target(uint32_t target_id) {
    _migration_target = target_id != _target ? target_id : 0;
    reDiscover();
  }
  uint32_t auto_migration_target() const { return _migration_target; }
  void set_auto_version_floor(uint32_t running_version, bool enforce = true) {
    _running_fw_version = running_version;
    _enforce_auto_version = enforce;
  }
  // A persistent archive needs full catalogs even when install-oriented autofetch is off.
  void set_archive_interest(bool on) {
    if (_archive_interest != on) { _archive_interest = on; reDiscover(); }
  }
  bool archive_interest() const { return _archive_interest; }

  // Resume checkpoint cadence (runtime-tunable, persisted in NodePrefs): persist progress every N
  // committed blocks. 0 = never (resume only from a finalized container). Default OTA_CHECKPOINT_BLOCKS.
  void set_checkpoint_blocks(uint16_t n) { _checkpoint_blocks = n; }
  uint16_t checkpoint_blocks() const { return _checkpoint_blocks; }

  // Beacon re-advertise cadence in MINUTES (runtime-tunable, persisted in NodePrefs): after the boot burst,
  // re-send the discovery beacon every N minutes so a long-running node stays discoverable. 0 = disabled
  // (boot burst only). Default OTA_ADVERT_INTERVAL_MINS (24h).
  void set_advert_mins(uint16_t m) { _advert_mins = m; }
  uint16_t advert_mins() const { return _advert_mins; }

  // Max OTA flood reach in HOPS (runtime-tunable, persisted): a node accepts OTA from up to N hops away and
  // relays packets still under N hops; 0 = direct only (accept path_count 0, never relay). Bounds duty-cycle
  // when crossing repeaters. Default OTA_HOP_LIMIT_DEFAULT. Set via `ota config hops`.
  void set_max_hops(uint8_t h) {
    _max_hops = h;
    if (h != 0 && _direct_session) downgradeDirectTransport();
  }
  uint8_t max_hops() const { return _max_hops; }
  bool fetched_is_signed() const { return (_fflags & MFLAG_SIGNED) != 0; }  // flags of the fetched manifest
  bool fetched_is_bootloader() const { return (_fflags & MFLAG_BOOTLOADER) != 0; }

  // This node's id (pubkey[0:4]), stamped into adverts we send so receivers can count distinct seeders.
  void set_seeder_id(const uint8_t* id4) { if (id4) for (int i = 0; i < 4; i++) _seeder_id[i] = id4[i]; }

  // Feed one received OTA message. True means this node terminally consumed a
  // bulk request/response, so Mesh must not echo it as if this node were an
  // intermediate relay.
  bool on_message(const uint8_t* msg, uint16_t len, OtaReplyRoute route = {});
  void loop();                                         // drive fetch (re-request missing blocks)
  // Fast, non-blocking service called from the main radio loop. It admits at most one retained server
  // response or proof fallback per call; the send callback provides packet-pool/queue backpressure.
  // An optional validator discards expired request sessions before reading or sending a response.
  void serviceEgress(OtaReplyRouteValid route_valid = nullptr, void* route_ctx = nullptr,
                     bool allow_source_reads = true);
  // Available only inside the send callback; returns a value, never a retained
  // pointer into a queue that may be compacted after the callback returns.
  OtaReplyRoute replyRoute() const { return _reply_route ? *_reply_route : OtaReplyRoute{}; }
  void clearPendingEgress();
  uint8_t pendingServeJobs() const { return _n_serve_jobs; }
  uint8_t pendingManifestJobs() const { return _n_manifest_jobs; }

  // Drop the current fetch session back to IDLE so a fresh `ota pull` / advert starts a new one.
  void reset_session() {
    releaseBorrowedPages();
    invalidateDirectTransport();
    _fstate = IDLE; _have = 0; _fbc = 0; _ftotal = 0; _fflags = 0;
    _paused_from = IDLE;
    _req_count = 0; _mf_retries = 0;
    _fetch_error = FETCH_ERROR_NONE;
    clearFetchIntent();
    clearReassembly();
    _observed_path_transmissions = 0;
    _mf_total = 0; _mf_mask = 0; _mf_len = 0; _loop_last_mfmask = 0;
    freeLeaves(); _validate = false; _archive_fetch = false;
    _lv_retries = 0; _loop_last_lvmask = 0;
    _resume_verify_idx = 0; _resume_invalidated = false;
    _resume_merkle.reset();
    _wire_empty_stalls = 0;
    _direct_session = false; _direct_confirmed = false; _fetch_route = {};
  }

  FetchState fetchState() const { return _fstate; }
  FetchError fetchError() const { return _fetch_error; }
  uint32_t blocksHave() const { return _have; }
  uint32_t blocksTotal() const { return _fbc; }
  uint32_t packetsSent() const { return _packets_sent; }
  uint8_t fetchPipelineWidth() const { return _pipeline_width; }
  static constexpr uint8_t fetchPipelineCapacity() { return OTA_FETCH_PIPELINE; }
  uint32_t fetchRetryTimeoutMs() const;
  uint32_t proofGraceMs() const;
  const uint8_t* fetchManifestId() const { return _fid; }

  // --- discovery catalog (for `ota neighbors`): mOTAs heard around us via OTA_HAVE, deduped by mid ---
  static const uint8_t OTA_CAT_SEEDERS = 4;   // distinct sources tracked per catalog row (for "N nodes have it")
  struct CatRow {
    uint8_t  mid[4];
    uint32_t target_id, fw_version;
    uint32_t last_ms;
    uint32_t retry_after_ms;                // per-image archive retry deadline (0 = eligible)
    uint32_t seeder_last_ms[OTA_CAT_SEEDERS]; // age of each tracked source's latest HAVE
    uint8_t  seeders[OTA_CAT_SEEDERS][4];  // distinct sources advertising this mid (deduped; capped)
    uint16_t seeder_have[OTA_CAT_SEEDERS];  // progress reported by each tracked source
    uint16_t have_max;                    // HAVE carries a uint16 block count
    uint8_t  codec;
    uint8_t  flags : 3;                   // MFLAG_KNOWN, validated before caching
    uint8_t  n_seeders : 3;               // bounded by OTA_CAT_SEEDERS = 4
  };
  static_assert(sizeof(CatRow) * OTA_MAX_CATALOG <= 16384u,
                "Maximum OTA catalog exceeds its qualified 16 KiB heap budget");
  uint8_t catalogCount() const { return _n_cat; }
  const CatRow* catalogRow(uint8_t i) const { return i < _n_cat ? &catalogData()[i] : nullptr; }
  uint8_t sourceCount() const { return _n_src; }   // distinct OTA sources (beacon senders) heard
  void deferCatalog(const uint8_t mid[4], uint32_t until_ms);
  bool catalogReady(const CatRow* row, uint32_t now_ms) const {
    return row && (row->retry_after_ms == 0 || (int32_t)(now_ms - row->retry_after_ms) >= 0);
  }

private:
  CatRow* catalogData() { return _catalog_heap ? _catalog_heap : _catalog_inline; }
  const CatRow* catalogData() const { return _catalog_heap ? _catalog_heap : _catalog_inline; }
  uint16_t catalogCapacity() const { return _catalog_heap ? OTA_MAX_CATALOG : OTA_INLINE_CATALOG; }
  bool expandCatalog();
  void releaseSmallCatalog();

  bool emit(const uint8_t* b, uint16_t n, bool flood, const OtaReplyRoute* route = nullptr) {
    const OtaReplyRoute* previous = _reply_route;
    _reply_route = route;
    const bool sent = _send && n && _send(_ctx, b, n, flood);
    _reply_route = previous;
    if (sent) _packets_sent++;
    return sent;
  }
  void handleAdv(const uint8_t* m, uint16_t n);     // beacon -> sources table (+ query if interested)
  void handleQuery(const uint8_t* m, uint16_t n);   // serve: reply OTA_HAVE catalog
  void handleHave(const uint8_t* m, uint16_t n);    // peer: catalog rows (+ startFetch if a row matches)
  bool handleGetManifest(const uint8_t* m, uint16_t n);
  void handleManifest(const uint8_t* m, uint16_t n);
  bool handleGetLeaves(const uint8_t* m, uint16_t n);    // serve: send the requested leaf fragments
  void handleLeaves(const uint8_t* m, uint16_t n);       // fetcher (validate): reassemble the target leaves
  bool beginLeafDiff();                                  // enter WANT_LEAVES if a seed diff is viable
  void diffStep();                                       // diff one batch of seed blocks per loop tick
  void freeLeaves();                                     // release the heap leaves buffer + diff state
  bool handleReq(const uint8_t* m, uint16_t n);
  bool handleData(const uint8_t* m, uint16_t n);
  bool handleReqProof(const uint8_t* m, uint16_t n);
  bool handleProof(const uint8_t* m, uint16_t n);
  PullResult startFetch(const uint8_t* mid, uint32_t target, bool validate = false); // begin/resume a fetch
  bool wantRow(const uint8_t* mid, uint32_t target, uint32_t fw_version,
               uint8_t codec, uint8_t flags) const;  // fetch this row?
  bool fetchActive() const;
  bool resumeStagedFor(const uint8_t* want_mid, bool automatic);
  void clearFetchIntent();
  void releaseBorrowedPages();
  void failFetch(FetchError error);
  void completeFetch();
  void invalidateCatalogSeeder(const uint8_t* seeder);
  void clearReassembly();                                 // forget every in-flight pipeline slot
  void clearReassemblySlot(uint8_t slot);
  int findReassemblySlot(uint32_t block) const;
  int findEmptyReassemblySlot() const;
  bool blockInPipeline(uint32_t block) const;
  void notePipelineStall();
  void finishFlight();
  uint8_t activePipelineSlots() const;
  bool flightHasPendingData() const;
  void noteFetchActivity() { _fetch_wait_since_ms = _now_ms; }
  uint32_t pickMissingBlock();                            // choose the next missing block not already in flight
  int  serveEntryIndex(const uint8_t* mid) const;         // registry slot serving this mid (-1 if none)
  ServeView* resolve(const uint8_t* mid);                 // pick/load the ServeView for this mid (nullptr)
  bool loadSource(const ServeEntry& e);                   // load an external mota into _srcv (head+leaves)
  void registerSelfEntry();                               // (re)build entry[0] from view0
  static bool srcReadTramp(void* c, uint32_t off, uint8_t* buf, uint32_t len);  // source payload reader
  static bool srcDeflateReadTramp(void* c, uint16_t block, uint8_t* buf,
                                  uint16_t cap, uint16_t* len);
  bool queueServeJob(const uint8_t* mid, uint16_t block, uint16_t want_mask,
                     bool wire_v2 = false, bool allow_deflate = false,
                     bool extended_length = false);
  bool responseDataKey(const uint8_t* msg, uint16_t len, const OtaReplyRoute& route,
                       OtaPacketPacer::Key& key, uint16_t& bit, uint16_t& full_mask,
                       bool& deflated, uint16_t& data_bytes) const;
  uint32_t pacingGraceMs() const;
  uint32_t retryServiceIntervalMs(uint32_t physical_interval_ms) const;
  bool queueManifestJob(const uint8_t* mid, uint16_t want_mask, bool leaves = false);
  uint32_t manifestEgressGapMs() const;
  uint32_t proofEgressGapMs() const;
  bool serviceManifestEgress(OtaReplyRouteValid route_valid, void* route_ctx);
  bool dispatchMessage(const uint8_t* msg, uint16_t len);
  void popManifestJob();
  bool loadActiveServeBlock();
  void popServeJob();
  bool sendQuery(const uint8_t* seeder, const uint8_t* digest, uint32_t filter_target,
                 uint32_t want_fragments);                  // ask a source for all/selected catalog fragments
  void scheduleQuery(const uint8_t* seeder, const uint8_t* digest);   // jittered + suppressible
  void reDiscover() {
    for (uint8_t i = 0; i < _n_src; i++) {
      _sources[i].have_catalog = false;
      _sources[i].have_total = 0;
      _sources[i].have_mask = 0;
      _sources[i].query_pending = false;
      _sources[i].query_owned = false;
      _sources[i].query_retries = 0;
      _sources[i].query_retry_at = 0;
    }
  }
  void setDigest(uint8_t out[4]) const;                   // sha2-256:4 over our served mids
  bool readBlockPresent(uint32_t i, bool& present) const;
  bool storedLeavesRootMatches(FetchError& error) const;
  void beginStagedVerification();
  void verifyStagedStep();
  bool requestSlot(uint8_t slot);                         // request DATA holes or the proof for one slot
  bool requestFlight();                                   // send all newly assigned blocks in one OTA_REQ
  bool fillPipeline();                                    // assign + send a new flight only when the old one ended
  void requestMissing();                                  // start a flight, or recover one stalled slot
  bool fastGfskRecoveryActive() const {
    return _gfsk_fast_partial_retry && _direct_confirmed && _fetch_route.direct;
  }
  bool recoverStalledGfskFetch();
  void restartGfskWire(bool try_direct);
  uint16_t wireRequestMask(uint32_t block, uint16_t need, uint16_t received,
                           uint16_t encoded_len) const;
  void downgradeWireToLegacy(WireFallback reason);        // old source answered/ignored the v2 request profile
  void downgradeDirectTransport();                       // preserve committed blocks; discard unverified geometry
  void invalidateDirectTransport();                      // retire already-admitted direct raw frames
  uint16_t fetchFragmentData() const {
    return _direct_session ? OTA_DIRECT_FRAG_DATA :
        (_wire_v2_session ? OTA_FRAG_DATA_V2 : OTA_FRAG_DATA);
  }
  const OtaReplyRoute* fetchReplyRoute() const {
    return _fetch_route.profile < 2 ? &_fetch_route : nullptr;
  }
  bool anyWireDataReceived() const;
  uint32_t blockLen(uint32_t i) const;

  uint32_t _target = 0;
  OtaSend  _send = nullptr;
  void*    _ctx = nullptr;

  // serve (multi-mota): view0 = our own fw / a RAM `.mota`; _srcv = the currently-loaded external mota.
  ServeView   _view0;
  ServeView   _srcv;
  uint8_t     _srcv_mid[4] = {0};
  SrcReadCtx  _srcv_rdctx = {nullptr, 0, 0};
  ServeEntry  _serve[OTA_MAX_SERVE];                 // catalog (what we advertise) - entry 0 is view0
  uint8_t     _n_serve = 0;
  MotaSource* _src_list[OTA_MAX_SOURCE_OBJ] = {nullptr};
  uint16_t    _src_offered[OTA_MAX_SOURCE_OBJ] = {0};
  uint16_t    _src_advertised[OTA_MAX_SOURCE_OBJ] = {0};
  uint8_t     _n_src_obj = 0;
  uint8_t     _src_manifest[OTA_SRC_MANIFEST_MAX];   // manifest-minus-leaves of the loaded source mota
  // Cold source leaves are sized to the selected image, within the unchanged
  // capacity limit. Device-encoder output needs at most one logical block;
  // host-encoded output uses _serve_block. Cold buffers stay pinned until
  // queued egress drains, then return to the heap at idle.
#if OTA_BOUNDED_SOURCE_PROOFS
  using BoundedSourceProof = SourceMerkleProof<OTA_PROOFGEN_SCRATCH / 4, OTA_LEAVES_FRAG>;
  static_assert(OTA_PROOFGEN_SCRATCH >= 4 && OTA_PROOFGEN_SCRATCH <= 16384 &&
                sizeof(BoundedSourceProof) <= 1536,
                "Update the bounded source workspace RAM budget in check_firmware_ram.py");
#if OTA_QUEUE_SOURCE_BUFFERS
  BoundedSourceProof _queue_proofs;
  uint8_t _queue_block[OTA_MAX_BLOCK];
#endif
  BoundedSourceProof* _source_proofs = nullptr;
  uint32_t _src_leaves_off = 0;
#else
  uint8_t*    _src_leaves = nullptr;
  uint32_t    _src_leaves_capacity = 0;
#endif
  uint8_t*    _scratch = nullptr;
  uint32_t    _source_buffer_used_at = 0;

  // Server-side response descriptors are tiny. Active DATA stays cached behind
  // radio-queue backpressure. Proofs do not touch that cache; inbound decoding
  // may reuse it but invalidates it before the next outbound fragment.
  struct ServeJob {
    OtaReplyRoute route;
    uint8_t mid[4] = {0};
    uint16_t block = 0;
    uint16_t pending_mask = 0;
    uint16_t emitted_mask = 0;
    uint32_t proof_ready_at = 0;
    bool proof_requested = false;
    bool wire_v2 = false;
    bool allow_deflate = false;
    bool extended_length = false;
  };
  ServeJob   _serve_jobs[OTA_SERVE_QUEUE];
  uint8_t    _n_serve_jobs = 0;
  OtaPacketPacer _packet_pacer;
  struct ManifestServeJob {
    OtaReplyRoute route;
    uint8_t mid[4];
    uint16_t pending_mask;
    uint16_t emitted_mask;
    uint32_t ready_at;
    bool leaves;
  };
  ManifestServeJob _manifest_jobs[OTA_MANIFEST_SERVE_QUEUE];
  uint8_t    _n_manifest_jobs = 0;
  OtaReplyRoute _request_route;
  const OtaReplyRoute* _reply_route = nullptr;
  uint16_t   _serve_block_len = 0;
  bool       _serve_block_loaded = false;
  // Raw/host-encoded _serve_block, or device-encoder output in ServeView::scratch.
  const uint8_t* _serve_wire_block = nullptr;
  uint16_t   _serve_wire_len = 0;
  bool       _serve_wire_deflated = false;
  uint8_t    _serve_wire_id[4] = {0};              // SHA-256:4 of this exact encoded representation

  OtaDeflateEncodeFn _deflate_encode = nullptr;
  void*              _deflate_encode_ctx = nullptr;
  OtaDeflateDecodeFn _deflate_decode = nullptr;
  void*              _deflate_decode_ctx = nullptr;
#if OTA_TRANSFER_DIAGNOSTICS
  WireStats _wire_stats;
#endif

  // fetch
  OtaStore*  _fetch = nullptr;
  FetchState _fstate = IDLE;
  FetchState _paused_from = IDLE;
  FetchError _fetch_error = FETCH_ERROR_NONE;
  uint8_t    _fid[4] = {0};
  uint8_t    _froot[4] = {0};
  uint32_t   _fexpected_target = 0;          // catalog/CLI target bound to the requested manifest
  uint32_t   _ftotal = 0, _fpoff = 0, _floff = 0, _fpsize = 0, _fbc = 0, _fbs = 0;
  uint32_t   _have = 0;
  uint32_t   _resume_verify_idx = 0;
  bool       _resume_invalidated = false;
  MerkleAccumulator _resume_merkle;
  uint32_t   _req_start = 0, _req_count = 0;   // most recently requested block + active flight size
  uint32_t   _desired_target = 0;              // manual cross-target override (0 = auto / own target)
  uint32_t   _migration_target = 0;             // one-way automatic successor target for legacy releases
  uint8_t    _desired_mid[4] = {0,0,0,0};      // pull a specific manifest_id (see want_mid)
  bool       _have_desired_mid = false;
  uint8_t    _apply_codec = CODEC_DETOOLS_SEQUENTIAL;  // platform's delta codec (OtaContext sets it)
  uint8_t    _apply_codec2 = 0xFF;                     // optional 2nd accepted delta codec (ESP32: in-place)
  bool       _accept_full = true;                       // false on nRF52 flash (single-slot cannot apply full)
  bool       _accept_bootloader = false;                 // explicit/manual only; never an auto-fetch signal
  bool       _archive_fetch = false;                    // capture-only pull: accept any target/codec
  bool       _archive_interest = false;                 // query full catalogs for the persistent archive
  uint8_t    _seeder_id[4] = {0,0,0,0};        // our node id (pubkey[0:4]) for advert seeder counting
  OtaManifestAdmit _admit_manifest = nullptr;
  void*      _admit_manifest_ctx = nullptr;
  uint32_t   _auto_failure_at = 0;
  uint32_t   _auto_failure_delay = 0;
  uint8_t    _autofetch = AUTOFETCH_OFF;       // auto-fetch policy (persisted in NodePrefs)
  uint32_t   _running_fw_version = 0;           // trusted EndF version used only for automatic admission
  bool       _enforce_auto_version = false;     // OtaContext enables this even when EndF/version is unknown
  uint16_t   _checkpoint_blocks = OTA_CHECKPOINT_BLOCKS;  // resume checkpoint cadence (persisted)
  uint16_t   _advert_mins = OTA_ADVERT_INTERVAL_MINS;    // beacon re-advertise cadence, minutes; 0=off (persisted)
  bool       _sources_complete = true;
  bool       _source_announce_pending = false;
  uint8_t    _max_hops = OTA_HOP_LIMIT_DEFAULT;          // OTA flood reach in hops; 0=direct only (persisted)
  uint8_t    _fflags = 0;                       // flags of the manifest currently being fetched
  bool       _wire_v2_enabled = true;            // advertise v2 in OTA_REQ while retaining transparent fallback
  bool       _direct_transport_enabled = false;
  bool       _direct_session = false;
  bool       _direct_confirmed = false;
  bool       _gfsk_recovery_enabled = false;
  bool       _gfsk_fast_partial_retry = false;
  bool       _gfsk_direct_proven = false;
  bool       _gfsk_direct_retry_pending = false;
  uint8_t    _gfsk_recovery_attempts = 0;
  uint32_t   _gfsk_last_progress_at = 0;
  OtaReplyRoute _fetch_route;
  uint32_t _direct_transport_epoch;
  bool       _wire_v2_session = true;            // false after an old source responds or the first request stalls
  bool       _wire_v2_confirmed = false;          // at least one structurally valid v2 DATA packet was observed
  bool       _wire_allow_deflate = false;        // session may request compressed blocks only with a decoder
  uint8_t    _wire_empty_stalls = 0;             // confirmed v2 source may vanish between otherwise empty flights
  // Bounded adaptive multi-block client flight. Each slot independently reassembles DATA and awaits its
  // Merkle proof. One append-only OTA_REQ packet opens the whole flight; the receiver then stays quiet until
  // every slot completes or an airtime-aware deadline expires. Clean flights grow 1->2->3->4; any recovery
  // makes the next flight smaller. New application containers use 2 KiB logical/signed blocks.
  struct ReassemblySlot {
    uint32_t block = NO_BLOCK;
    uint16_t mask = 0;                         // received FRAG_DATA-slice bitmap
    uint16_t need = 0;                         // full bitmap for this block
    bool awaiting_proof = false;
    bool proof_failed = false;                 // preserve DATA until the normal recovery deadline
    uint32_t proof_request_at = 0;              // proactive-proof grace deadline; 0 after fallback is sent
    uint16_t encoded_len = 0;                   // v2 wire length; zero until the first DATA fragment establishes it
    bool wire_v2 = false;
    bool deflated = false;
    uint8_t stream_id[4] = {0};                 // locks fragments to one encoded representation across seeders
    uint8_t wire_stalls = 0;                    // eventually unlock a vanished representation and retry cleanly
    uint8_t buf[OTA_MAX_BLOCK];
  };
  uint8_t    _retry_slot = 0;                   // round-robin stalled-slot retry cursor
  uint8_t    _pipeline_width = OTA_FETCH_PIPELINE_INITIAL; // live request window, adaptive up to array capacity
  bool       _flight_dirty = false;             // a timeout/bad proof required recovery in this flight
  bool       _flight_request_pending = false;   // local queue has not accepted this flight yet
  uint32_t   _fetch_wait_since_ms = 0;           // last new fragment/proof/request; retry deadline anchor
  OtaReceiveCadence _receive_cadence;
  uint32_t   _radio_packet_airtime_ms = 0;       // measured for MAX_TRANS_UNIT at active SF/BW
  float      _speed = OTA_SPEED_DEFAULT;
  uint16_t   _tx_spacing_permille = 2000;        // 1/duty-cycle; default airtime factor 1 => 50% TX
  uint8_t    _observed_path_transmissions = 0;   // source + relays; 0 falls back to configured max_hops+1
  uint32_t   _packets_sent = 0;                  // OTA packets accepted by the radio adapter (wrap-safe)
  // multi-fragment manifest reassembly (a signed v2 manifest exceeds one packet)
  // handleManifest admits only the fixed MOTA_MFL bytes and exact fragment
  // shapes. The transport's larger fragment-count ceiling adds no valid data.
  uint8_t    _mf_buf[MOTA_MFL];
  uint16_t   _mf_retries = 0;                          // GET_MANIFEST retries while WANT_MANIFEST (give up after a cap)
  uint8_t    _mf_total = 0;                    // frag_total of the manifest being reassembled (0 = none)
  uint16_t   _mf_mask = 0;                     // received manifest-fragment bitmap
  uint16_t   _loop_last_mfmask = 0;            // manifest bitmap last loop tick (retry only on no-progress)
  uint32_t   _mf_len = 0;                      // assembled manifest length (set by the last fragment)

  // leaf-diff warm-start (motatool folder-capture only; buffer is heap-allocated only while WANT_LEAVES)
  bool       _validate = false;                // this fetch should try the seed leaf-diff before transferring
  uint8_t*   _leaves_buf = nullptr;            // target leaves[] (bc*4), malloc'd on WANT_LEAVES, freed after diff
  uint8_t    _lv_total = 0;                    // frag_total of the leaves reply being reassembled (0 = none)
  uint16_t   _lv_mask = 0;                     // received leaves-fragment bitmap
  uint16_t   _lv_retries = 0;                  // GET_LEAVES *stalled* retries while WANT_LEAVES
  uint16_t   _loop_last_lvmask = 0;            // leaves bitmap last loop tick (retry only on no-progress)
  bool       _diffing = false;                 // leaves are in; diffing the seed a batch per tick
  uint32_t   _diff_idx = 0;                    // next block index to diff against the seed

#if OTA_BOUNDED_SOURCE_PROOFS
  BoundedSourceProof* ensureSourceProofs();
#else
  uint8_t* ensureSourceLeaves(uint32_t bytes);
#endif
  uint8_t* ensureScratch();
  void releaseSourceStorage();
  void releaseColdBuffers();
  void releaseIdleColdBuffers();

  // discovery: heard sources (beacon senders) + the catalog assembled from their OTA_HAVE replies
  struct Source {
    uint8_t seeder[4];
    uint8_t digest[4];
    uint32_t last_ms;
    uint32_t have_mask;
    uint32_t query_at;
    uint32_t query_retry_at;
    uint8_t n_motas;
    bool have_catalog;
    uint8_t have_total;
    bool query_pending;
    bool query_owned;
    uint8_t query_retries;
  };
  static_assert(sizeof(Source) == 32u, "OTA source discovery rows must retain compact natural alignment");
  Source     _sources[OTA_MAX_SOURCES];
  uint8_t    _n_src = 0;
  CatRow     _catalog_inline[OTA_INLINE_CATALOG];
  CatRow*    _catalog_heap = nullptr;
  uint8_t    _n_cat = 0;
  bool       _catalog_browse_requested = false;
  uint32_t   _now_ms = 0;                       // coarse clock (fed by set_clock; for ages/LRU/jitter)
  // Keep scalar state within Thumb's short field-access range. These buffers
  // have no persistent or wire layout and retain their existing capacity.
  uint8_t _serve_block[OTA_MAX_BLOCK];
  ReassemblySlot _reasm[OTA_FETCH_PIPELINE];
};

} // namespace ota
} // namespace mesh
