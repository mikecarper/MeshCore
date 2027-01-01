#pragma once

#if defined(NRF52_PLATFORM) && defined(OTA_SD_STORE)

#include "OtaStore.h"
#include "OtaBootSlot.h"
#include "OtaSdTypesNrf52.h"

namespace mesh {

class MainBoard;

namespace ota {

class OtaCacheSdNrf52;
struct ExternalSlotBuffers;

// Persistent nRF52840 OTA store backed by the MeshTower V2 microSD socket.
// The .mota remains a normal file, but is preallocated contiguously so the
// bootloader can read it by raw sectors without embedding a FAT implementation.
// The exact self-update build uses this same one-file store for either an
// application package or an explicitly confirmed signed bootloader package.
class OtaStoreSdNrf52 : public OtaStore {
public:
  OtaStoreSdNrf52();
  ~OtaStoreSdNrf52() override;
  bool begin(uint32_t total_size) override;
  bool write(uint32_t offset, const uint8_t* data, uint32_t len) override;
  bool read(uint32_t offset, uint8_t* buf, uint32_t len) const override;
  uint32_t capacity() const override;
  uint32_t staged_size() const override { return _total; }
  bool saveRollback(const uint8_t* image, uint32_t size, uint32_t& first);
#ifdef MOTA_BOOT_SLOTS_SUPPORTED
  uint32_t bootSlotCapacity() override;
  bool bootSlotPresent(const OtaBootSlot& slot) override;
  bool saveBootSlot(const uint8_t* image, uint32_t size, const OtaBootSlot slots[2], OtaBootSlot& saved) override;
  bool verifyBootSlot(const OtaBootSlot& slot) override;
#ifdef MOTA_BOOT_SLOT_UPLOAD_SUPPORTED
  OtaSlotUpload* beginBootSlotUpload(uint32_t size, const OtaBootSlot slots[2]) override;
  bool supportsBootSlotUpload() const override { return true; }
#endif
#endif
  void clear() override;
  bool discard() override;
  bool set_meta_size(uint32_t meta_bytes) override;
  bool finalize() override;
  void checkpoint() override;
  bool reopen() override;
  bool plan_layout(bool is_full, uint32_t image_size,
                   uint32_t payload_off, uint32_t payload_size,
                   bool is_bootloader) override;

  // Called only after the app has verified package kind, payload, applicable
  // base/identity, signature, trust, and storage-specific safety geometry.
  // Every package writes APRV, then publishes a reset-retained authorization
  // record containing geometry plus the normalized SHA-256 produced by the
  // same verification pass. Bootloader packages additionally bind the exact
  // authenticated signed image_hash to the E0000 scratch token.
  bool approve_for_bootloader(
      const uint8_t expected_boot_image_hash[32],
      const uint8_t authorized_container_hash[32]);
  bool formatCard(MainBoard& board);
  bool eraseCard(MainBoard& board);
  bool getSpace(MainBoard& board, uint64_t& used_bytes, uint64_t& free_bytes);
  bool listFiles(MainBoard& board, uint16_t page, char* reply, size_t cap);
  // Mount-only probe for the MeshTower selector. Never opens/removes staging
  // files or changes their live session state.
#ifdef MESHCORE_WHOLE_BANKS
  OtaSdFile* bankOpen(uint32_t& first);
  static bool bankWrite(OtaSdFile* file, unsigned index, const void* block);
  static void bankClose(OtaSdFile* file);
#endif
  bool probeMedia() { return mount() && capacity() != 0u; }
#if defined(COMPANION_RADIO_FULL) && defined(OTA_SEEDER_ONLY)
  OtaSdFs* readerVolume() { return mount() ? _sd : nullptr; }
  bool readerOnline() const { return _mounted && busAccessAllowed(); }
#endif
  // Caller first detaches the archive and proves no queued/pinned SD source
  // remains. Never unmount an installable or partially received container.
  bool releaseBus();
  const char* last_error() const { return _error; }

private:
#ifdef MOTA_BOOT_SLOTS_SUPPORTED
#if defined(OTA_RAK_AUTO_STORE) && defined(OTA_RAK15002_SD_STORE) && !defined(OTA_TOWER_AUTO_STORE) && \
    !defined(MOTA_BOOT_SLOT_UPLOAD_SUPPORTED) && !defined(OTA_SEEDER_ONLY)
#define MOTA_RAK_SD_SLOT_SCRATCH 1
  friend class OtaStoreAdaptiveNrf52;
  ExternalSlotBuffers* _slot_scratch = nullptr;
#elif defined(OTA_TOWER_AUTO_STORE) && defined(OTA_HYBRID_RAM_STORE) && !defined(MOTA_BOOT_SLOT_UPLOAD_SUPPORTED) && !defined(OTA_SEEDER_ONLY)
#define MOTA_TOWER_SD_SLOT_SCRATCH 1
  friend class OtaStoreTowerNrf52;
  ExternalSlotBuffers* _slot_scratch = nullptr;
#else
  static constexpr ExternalSlotBuffers* _slot_scratch = nullptr;
#endif
  bool checkBootSlot(const OtaBootSlot& slot, bool check_hash);
#ifdef MOTA_BOOT_SLOT_UPLOAD_SUPPORTED
  class SlotWriter;
  bool uploading = false;
#else
  static constexpr bool uploading = false;
#endif
  bool allocateSlotFile(OtaSdFile& file, const char* path, uint32_t size, const OtaBootSlot slots[2], uint32_t& first);
#endif
  friend class OtaCacheSdNrf52;
  static const char* const PATH;

  bool mount();
  bool acquireBus();
  bool busAccessAllowed() const;
  void releaseBusClaim();
  bool beginCardOnly();
  bool locate_file();
  void resetStoreState();
  void fail(const char* message);

  OtaSdFs* _sd = nullptr;
  mutable OtaSdFile* _file = nullptr;
  bool _mounted = false;
#if defined(OTA_RAK15002_SD_STORE)
  bool _bus_owned = false;
  bool _bus_started = false;
#endif
  bool _planned_bootloader = false;
  uint32_t _total = 0;
  uint32_t _first_sector = 0;
  uint32_t _allocated_sectors = 0;
  char _error[80] = {0};
};

#if defined(COMPANION_RADIO_FULL) && defined(OTA_SEEDER_ONLY)
// Reader may run while the OTA context has returned its workspace to the
// offline queue. Both clients must use the same volume and SPI owner.
inline OtaStoreSdNrf52& companionCard() {
  static OtaStoreSdNrf52 card;
  return card;
}
#endif
} // namespace ota
} // namespace mesh

#endif
