#pragma once

#include <stdint.h>

#if (defined(OTA_QSPI_STORE) || defined(MOTA_MANUAL_NOR)) && defined(QSPIFLASH)
#error "OTA_QSPI_STORE raw staging cannot share a QSPI chip with QSPIFLASH"
#endif

#if defined(OTA_QSPI_SHARED_WISBLOCK_SPI) && defined(ETHERNET_ENABLED) && \
    !defined(RAK4631_COMBINED_ETHERNET) && \
    !(defined(OTA_RAK15002_SD_STORE) && defined(NRF52_PLATFORM) && \
      defined(RAK_4631) && (defined(OTA_RAK_AUTO_STORE) || defined(MOTA_MANUAL_WISBLOCK)))
#error "WisBlock SPI OTA staging cannot share the bus/chip-select with Ethernet"
#endif

#if defined(RAK4631_COMBINED_ETHERNET) && \
    (!defined(NRF52_PLATFORM) || !defined(RAK_4631) || !(defined(OTA_RAK_AUTO_STORE) || defined(MOTA_MANUAL_WISBLOCK)) || \
     !defined(OTA_QSPI_SHARED_WISBLOCK_SPI) || !defined(ETHERNET_ENABLED))
#error "Combined RAK4631 Ethernet requires its adaptive OTA and shared-SPI ownership contract"
#endif

#if defined(OTA_QSPI_SHARED_WISBLOCK_SPI) && defined(OTA_SD_STORE) && \
    !(defined(OTA_RAK15002_SD_STORE) && defined(RAK_4631) && (defined(OTA_RAK_AUTO_STORE) || defined(MOTA_MANUAL_WISBLOCK)))
#error "WisBlock SPI OTA staging cannot share the bus/chip-select with SD staging"
#endif

#if defined(OTA_QSPI_SHARED_WISBLOCK_SPI) && defined(RAK_3401)
  #if !defined(OTA_QSPI_RAK3401_RADIO_BUS_HANDOFF)
    #error "RAK3401 WisBlock SPI staging requires the explicit RAK13302 bus-handoff contract"
  #endif
  #if !defined(OTA_QSPI_CS_ARDUINO_PIN)
    #error "RAK3401 shared-SPI staging requires an explicit flash chip-select"
  #elif OTA_QSPI_CS_ARDUINO_PIN == 26
    #error "RAK3401 W25 flash and RAK13302 radio must use different chip-selects"
  #endif
  #if !defined(OTA_QSPI_SCK_ARDUINO_PIN) || !defined(OTA_QSPI_IO0_ARDUINO_PIN) || \
      !defined(OTA_QSPI_IO1_ARDUINO_PIN)
    #error "RAK3401 radio-bus handoff requires explicit Arduino SPI pin overrides"
  #elif OTA_QSPI_SCK_ARDUINO_PIN != 3 || OTA_QSPI_IO0_ARDUINO_PIN != 30 || \
        OTA_QSPI_IO1_ARDUINO_PIN != 29 || OTA_QSPI_CS_ARDUINO_PIN != 31
    #error "RAK3401 W25 handoff is bound to SCK P0.03, MOSI P0.30, MISO P0.29, CS P0.31"
  #endif
#endif

#include "../nrf52/QspiFlashWakePolicy.h"

namespace mesh {
namespace ota {

// A status/capacity probe can be followed immediately by begin(). Supported
// NOR parts need time both to enter deep power-down after B9 and to remain
// there before CS may be asserted again. MX25R1635F needs 10 us + 30 us;
// retain margin for scheduling granularity and other matched flashes.
static const uint32_t MOTA_QSPI_DPD_ENTRY_GUARD_US = 50u;

// Release-from-deep-power-down latency is as high as 45 us on supported NOR.
static const uint32_t MOTA_QSPI_DPD_WAKE_GUARD_US =
    mesh::nrf52::QSPI_DPD_WAKE_GUARD_US;
static const uint8_t MOTA_QSPI_RELEASE_FROM_DPD_OPCODE =
    mesh::nrf52::QSPI_RELEASE_FROM_DPD_OPCODE;

// TASKS_ACTIVATE initiates traffic with the external memory. A NOR in deep
// power-down ignores that traffic and the nRF QSPI peripheral can wait forever
// for READY, so the 0xAB wake command has to be shifted over GPIO before QSPI
// owns the pins. Keep the bit order host-testable instead of open-coding it in
// the hardware-only path.
inline bool mota_qspi_release_from_dpd_bit(uint8_t bit_index) {
  return mesh::nrf52::qspiReleaseFromDeepPowerDownBit(bit_index);
}

// The nRF QSPI READY event only says that a program/erase command and its
// data reached the NOR. The memory can remain internally busy afterwards;
// issuing another command or powering it down before WIP clears is unsafe.
static const uint8_t MOTA_QSPI_STATUS_WIP = 0x01u;

inline bool mota_qspi_status_busy(uint8_t status1) {
  return (status1 & MOTA_QSPI_STATUS_WIP) != 0;
}

enum class OtaQspiStage : uint8_t {
  IDLE = 0,
  ACTIVATE,
  WAKE,
  JEDEC,
  STATUS,
  READ,
  PROGRAM,
  PROGRAM_BUSY,
  ERASE,
  ERASE_BUSY,
  INVALIDATE_VERIFY,
  META_SIZE,
  BUFFER_WRITE
};

inline const char *mota_qspi_stage_name(OtaQspiStage stage) {
  switch (stage) {
    case OtaQspiStage::ACTIVATE:          return "activate";
    case OtaQspiStage::WAKE:              return "wake";
    case OtaQspiStage::JEDEC:             return "jedec";
    case OtaQspiStage::STATUS:            return "status";
    case OtaQspiStage::READ:              return "read";
    case OtaQspiStage::PROGRAM:           return "program";
    case OtaQspiStage::PROGRAM_BUSY:      return "program-busy";
    case OtaQspiStage::ERASE:             return "erase";
    case OtaQspiStage::ERASE_BUSY:        return "erase-busy";
    case OtaQspiStage::INVALIDATE_VERIFY: return "invalidate-verify";
    case OtaQspiStage::META_SIZE:         return "meta-size";
    case OtaQspiStage::BUFFER_WRITE:      return "buffer-write";
    default:                              return "idle";
  }
}

} // namespace ota
} // namespace mesh

#if defined(NRF52_PLATFORM) && (defined(OTA_QSPI_STORE) || defined(MOTA_MANUAL_NOR))

#include "OtaStore.h"
#include "OtaBootSlot.h"

namespace mesh {
namespace ota {

// Persistent raw-QSPI staging for nRF52840 repeater builds. The complete .mota
// lives at external-flash offset zero, leaving the whole internal application
// region available to the bootloader as an in-place workspace. This store must
// never be enabled on a build that mounts the same chip as a filesystem.
struct ExternalSlotBuffers;
class OtaStoreQspiNrf52 : public OtaStore {
  static const uint32_t PAGE = 4096;
  static const uint32_t PROGRAM = 256;
  static const uint32_t MAX_FLASH = 16UL * 1024 * 1024;
  // Exact-board recipes already reject a different physical capacity before
  // any page access. Track only that accepted geometry, without reducing the
  // 16 MiB capability of generic builds or either staging page buffer.
#if defined(OTA_QSPI_EXPECTED_SIZE)
  // Check the original constant before narrowing: 4 GiB + 2 MiB must not
  // silently wrap into an apparently valid 2 MiB geometry.
  static_assert((OTA_QSPI_EXPECTED_SIZE) >= (1ULL << 20) &&
                (OTA_QSPI_EXPECTED_SIZE) <= MAX_FLASH &&
                ((OTA_QSPI_EXPECTED_SIZE) & ((OTA_QSPI_EXPECTED_SIZE) - 1ULL)) == 0ULL,
                "expected QSPI capacity must match accepted 1..16 MiB JEDEC geometry");
  static const uint32_t TRACKED_FLASH = OTA_QSPI_EXPECTED_SIZE;
#else
  static const uint32_t TRACKED_FLASH = MAX_FLASH;
#endif
  static const uint32_t MAX_PAGES = TRACKED_FLASH / PAGE;
  static const uint32_t KNOWN_PAGE_BYTES = (MAX_PAGES + 7u) / 8u;
  static const uint32_t INVALID_PAGE = 0xFFFFFFFFUL;

  uint32_t _total = 0;
  uint32_t _flash_size = 0;
  uint32_t _jedec_id = 0;
  uint8_t _status1 = 0xFF;
  OtaQspiStage _stage = OtaQspiStage::IDLE;
  bool _qspi_active = false;
  bool _qspi_awake = false;
  bool _qspi_ready = false;
#if defined(OTA_QSPI_RAK3401_RADIO_BUS_HANDOFF)
  bool _shared_radio_bus_acquired = false;
#endif
  bool _memory_operation_pending = false;
  bool _io_ok = true;
  bool _meta_dirty = false;
  bool _data_dirty = false;
  uint32_t _data_page_index = INVALID_PAGE;
  char _error[80] = { 0 };

#ifndef MOTA_MANUAL_NOR
  alignas(4) uint8_t _meta_page[PAGE];
#endif
  alignas(4) uint8_t _data_page[PAGE + 2]; // Also holds an idle slot codec workspace.
  alignas(4) uint8_t _bounce[PROGRAM];
  uint8_t _known_pages[KNOWN_PAGE_BYTES ? KNOWN_PAGE_BYTES : 1u];

  void fail(const char *message);
  bool ensureFlash();
  void releaseFlash();
  bool waitReady(uint32_t timeout_ms);
  bool customInstruction(uint8_t opcode, uint8_t length, uint8_t *rx = nullptr);
  bool readStatus1();
  bool waitMemoryReady(uint32_t timeout_ms);
  bool dmaReadAligned(uint32_t address, uint32_t length);
  bool dmaWriteAligned(uint32_t address, uint32_t length);
  bool rawRead(uint32_t address, void *data, uint32_t length);
  bool rawWrite(uint32_t address, const void *data, uint32_t length);
  bool rawErasePage(uint32_t address);
  bool flushPage(uint32_t page, const uint8_t *data);
  bool flushMeta();
  bool flushData();
  bool useDataPage(uint32_t page);
  void resetSession();
  bool pageKnown(uint32_t page) const;
  void setPageKnown(uint32_t page);

public:
  OtaStoreQspiNrf52();
  ~OtaStoreQspiNrf52() override;

#if (defined(OTA_RAK_AUTO_STORE) || defined(MOTA_MANUAL_WISBLOCK))
  // Probe exact supported NOR parts before activating the nRF QSPI block.
  // 0 = absent/unsupported, 1 = RAK15001 C, 2 = W25Q16, 3 = ambiguous.
  static uint8_t autoDetect();
  // Exact, unambiguous match from early WisBlock pin discovery. Never probe here.
  static uint32_t detectedJedecId();
  static bool headerW25Detected();
  // Raw read-only JEDEC results from the cached startup probe. Useful when a
  // connected breakout is not one of the exact supported parts.
  static void autoProbeIds(uint32_t& rak15001, uint32_t& w25q16);
#endif

  bool begin(uint32_t total_size) override;
  bool write(uint32_t offset, const uint8_t *data, uint32_t len) override;
  bool read(uint32_t offset, uint8_t *buf, uint32_t len) const override;
  uint32_t capacity() const override;
  uint32_t staged_size() const override { return _total; }
  bool saveRollback(const uint8_t* image, uint32_t size, uint32_t& offset);
#ifdef MOTA_BOOT_SLOTS_SUPPORTED
  uint32_t qspiBootMedia() const;
  uint32_t bootSlotCapacity() override;
  ExternalSlotBuffers* slotScratch();
#ifdef MESHCORE_WHOLE_BANKS
  void* bankBuffer() { return _data_page; }
  bool bankReserve(uint32_t& medium);
  bool bankBlock(unsigned index, const void* block, uint32_t& sector);
#endif
  bool rawSlotAreaAvailable();
  bool claimSlot(uint32_t base, uint32_t bytes);
  bool writeSlotBytes(uint32_t base, uint32_t pos, const uint8_t* data, uint32_t len);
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
  bool plan_layout(bool is_full, uint32_t image_size, uint32_t payload_off,
                   uint32_t payload_size, bool is_bootloader) override;

  // Sets APRV only after all app-side verification gates have passed.
  bool approve_for_bootloader();
  const char *last_error() const { return _error; }
  const char *last_stage() const { return mota_qspi_stage_name(_stage); }
  uint32_t jedec_id() const { return _jedec_id; }
  uint8_t status1() const { return _status1; }
private:
  uint32_t stagingLimit();
#ifdef MOTA_BOOT_SLOTS_SUPPORTED
  uint32_t bootSlotFloor();
#ifdef MOTA_BOOT_SLOT_UPLOAD_SUPPORTED
  class SlotWriter;
  uint32_t uploadFloor = 0;
#else
  static constexpr uint32_t uploadFloor = 0;
#endif
#endif
};

} // namespace ota
} // namespace mesh

#endif
