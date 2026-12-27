#pragma once

// Non-PSRAM ESP32 Full Companions and qualified ESP32/nRF52 repeaters retain
// the complete source geometry without caching every Merkle leaf. An explicit 0 keeps the legacy
// cache for matched qualification builds.
#ifndef OTA_BOUNDED_SOURCE_PROOFS
#if ((defined(ESP32_PLATFORM) && defined(COMPANION_RADIO_FULL) && !defined(BOARD_HAS_PSRAM)) || \
     ((defined(ESP32_PLATFORM) || defined(NRF52_PLATFORM)) && \
      defined(MESH_CLIENT_REPEATER_ONLY) && MESH_CLIENT_REPEATER_ONLY)) && \
    (!defined(OTA_PROOFGEN_SCRATCH) || \
     (OTA_PROOFGEN_SCRATCH >= 4 && OTA_PROOFGEN_SCRATCH <= 16384))
#define OTA_BOUNDED_SOURCE_PROOFS 1
#else
#define OTA_BOUNDED_SOURCE_PROOFS 0
#endif
#endif
#if OTA_BOUNDED_SOURCE_PROOFS != 0 && OTA_BOUNDED_SOURCE_PROOFS != 1
#error "OTA_BOUNDED_SOURCE_PROOFS must be 0 or 1"
#endif
#if OTA_BOUNDED_SOURCE_PROOFS && defined(OTA_PROOFGEN_SCRATCH) && \
    (OTA_PROOFGEN_SCRATCH < 4 || OTA_PROOFGEN_SCRATCH > 16384)
#error "Bounded source proofs require 4..16384 leaf bytes; use legacy mode for another capacity"
#endif

// Qualified Full Companions stream host-provided firmware and need no permanent
// mOTA workspace. Apply the same policy to build.sh and direct PlatformIO builds.
// Other qualified recipes, including the constrained ESP32 224-frame queue, opt in through
// OTA_SHARED_COMPANION_QUEUE. The queue checks the complete context size against
// its actual upper region and retains the same 128 frames during explicit OTA.
#if defined(OTA_SEEDER_ONLY) && defined(COMPANION_RADIO_FULL) && \
    (defined(NRF52_PLATFORM) || \
     (defined(ESP32_PLATFORM) && defined(HELTEC_WIRELESS_PAPER)))
#ifndef OTA_SHARED_COMPANION_QUEUE
#define OTA_SHARED_COMPANION_QUEUE 1
#endif
#endif

// Source-only Full Companions can put both temporary source buffers in
// the existing queue loan. BorrowableFrameBuffer checks the entire context
// against the unused frames at compile time, including object padding.
#ifndef OTA_QUEUE_SOURCE_BUFFERS
#define OTA_QUEUE_SOURCE_BUFFERS 0
#endif
#if OTA_QUEUE_SOURCE_BUFFERS != 0 && OTA_QUEUE_SOURCE_BUFFERS != 1
#error "OTA_QUEUE_SOURCE_BUFFERS must be 0 or 1"
#endif
#if OTA_QUEUE_SOURCE_BUFFERS && (!defined(ESP32_PLATFORM) || !defined(COMPANION_RADIO_FULL) || \
    !defined(OTA_SEEDER_ONLY) || !defined(OTA_SHARED_COMPANION_QUEUE) || !OTA_BOUNDED_SOURCE_PROOFS)
#error "Queue source buffers require a bounded ESP32 Full Companion OTA queue loan"
#endif
