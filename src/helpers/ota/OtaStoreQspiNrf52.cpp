#include "OtaStoreQspiNrf52.h"

#if defined(NRF52_PLATFORM) && (defined(OTA_QSPI_STORE) || defined(MOTA_MANUAL_NOR))

#include "OtaByteIO.h"
#include "whole_bank.h"
#include "OtaBlInfo.h"
#include "OtaFlashLayout_nrf52.h"
#include <helpers/nrf52/QspiFlashWake.h>
#include <helpers/nrf52/WatchdogReload.h>
#include "hal/nrf_gpio.h"
#include "hal/nrf_qspi.h"
#include "nrf.h"
#ifdef MOTA_BOOT_SLOTS_SUPPORTED
#include "OtaExternalSlot.h"
#include "OtaApply.h"
#include "OtaRollbackRecord.h"
#endif

#include <Arduino.h>
#if defined(OTA_QSPI_RAK3401_RADIO_BUS_HANDOFF)
  #include <SPI.h>
#endif
#include <string.h>
#if defined(RAK4631_COMBINED_ETHERNET) || defined(OTA_RAK15002_SD_STORE)
  #include "../nrf52/Rak4631SharedSpi.h"
#endif
#if defined(OTA_RAK15002_SD_STORE)
  #include "OtaSdSpiBusNrf52.h"
#endif

namespace mesh {
namespace ota {

namespace {

#if (defined(OTA_RAK_AUTO_STORE) || defined(MOTA_MANUAL_WISBLOCK))
static uint8_t auto_cs_pin = NRF_QSPI_PIN_NOT_CONNECTED;
static uint32_t auto_jedec_id = 0;
static uint8_t auto_detection = 0xFF;
static uint32_t auto_rak_probe_id = 0;
static uint32_t auto_w25_probe_id = 0;
// The header-connected W25Q16 uses J10 TX1/RX1 and J11 IO1/AIN1. It is
// mutually exclusive with GPS on this board but leaves both I2C pins free.
static bool auto_header_w25 = false;
static const uint8_t HEADER_SCK_PIN = 16; // J10 TX1, P0.16
static const uint8_t HEADER_IO0_PIN = 17; // J11 IO1, P0.17, W25 DI
static const uint8_t HEADER_IO1_PIN = 15; // J10 RX1, P0.15, W25 DO
#endif

#if defined(OTA_QSPI_SCK_PHYSICAL_PIN) && defined(OTA_QSPI_SCK_ARDUINO_PIN)
#error "QSPI SCK must use either a physical or Arduino pin override"
#elif !defined(OTA_QSPI_SCK_PHYSICAL_PIN) && !defined(OTA_QSPI_SCK_ARDUINO_PIN)
#define OTA_QSPI_SCK_ARDUINO_PIN PIN_QSPI_SCK
#endif
#if defined(OTA_QSPI_CS_PHYSICAL_PIN) && defined(OTA_QSPI_CS_ARDUINO_PIN)
#error "QSPI CS must use either a physical or Arduino pin override"
#elif !defined(OTA_QSPI_CS_PHYSICAL_PIN) && !defined(OTA_QSPI_CS_ARDUINO_PIN)
#define OTA_QSPI_CS_ARDUINO_PIN PIN_QSPI_CS
#endif
#if defined(OTA_QSPI_IO0_PHYSICAL_PIN) && defined(OTA_QSPI_IO0_ARDUINO_PIN)
#error "QSPI IO0 must use either a physical or Arduino pin override"
#elif !defined(OTA_QSPI_IO0_PHYSICAL_PIN) && !defined(OTA_QSPI_IO0_ARDUINO_PIN)
#define OTA_QSPI_IO0_ARDUINO_PIN PIN_QSPI_IO0
#endif
#if defined(OTA_QSPI_IO1_PHYSICAL_PIN) && defined(OTA_QSPI_IO1_ARDUINO_PIN)
#error "QSPI IO1 must use either a physical or Arduino pin override"
#elif !defined(OTA_QSPI_IO1_PHYSICAL_PIN) && !defined(OTA_QSPI_IO1_ARDUINO_PIN)
#define OTA_QSPI_IO1_ARDUINO_PIN PIN_QSPI_IO1
#endif

#if defined(OTA_QSPI_SCK_PHYSICAL_PIN)
static_assert((uint32_t)(OTA_QSPI_SCK_PHYSICAL_PIN) < 48, "invalid physical QSPI SCK pin");
#else
static_assert((uint32_t)(OTA_QSPI_SCK_ARDUINO_PIN) < PINS_COUNT, "invalid Arduino QSPI SCK pin");
#endif
#if defined(OTA_QSPI_CS_PHYSICAL_PIN)
static_assert((uint32_t)(OTA_QSPI_CS_PHYSICAL_PIN) < 48, "invalid physical QSPI CS pin");
#else
static_assert((uint32_t)(OTA_QSPI_CS_ARDUINO_PIN) < PINS_COUNT, "invalid Arduino QSPI CS pin");
#endif
#if defined(OTA_QSPI_IO0_PHYSICAL_PIN)
static_assert((uint32_t)(OTA_QSPI_IO0_PHYSICAL_PIN) < 48, "invalid physical QSPI IO0 pin");
#else
static_assert((uint32_t)(OTA_QSPI_IO0_ARDUINO_PIN) < PINS_COUNT, "invalid Arduino QSPI IO0 pin");
#endif
#if defined(OTA_QSPI_IO1_PHYSICAL_PIN)
static_assert((uint32_t)(OTA_QSPI_IO1_PHYSICAL_PIN) < 48, "invalid physical QSPI IO1 pin");
#else
static_assert((uint32_t)(OTA_QSPI_IO1_ARDUINO_PIN) < PINS_COUNT, "invalid Arduino QSPI IO1 pin");
#endif

#if defined(OTA_QSPI_IO2_NOT_CONNECTED)
  #if defined(OTA_QSPI_IO2_ARDUINO_PIN) || defined(OTA_QSPI_IO2_PHYSICAL_PIN)
    #error "QSPI IO2 cannot be both connected and disconnected"
  #endif
#elif defined(OTA_QSPI_IO2_PHYSICAL_PIN)
static_assert((uint32_t)(OTA_QSPI_IO2_PHYSICAL_PIN) < 48, "invalid physical QSPI IO2 pin");
#elif defined(OTA_QSPI_IO2_ARDUINO_PIN)
static_assert((uint32_t)(OTA_QSPI_IO2_ARDUINO_PIN) < PINS_COUNT, "invalid Arduino QSPI IO2 pin");
#else
#define OTA_QSPI_IO2_ARDUINO_PIN PIN_QSPI_IO2
static_assert((uint32_t)(OTA_QSPI_IO2_ARDUINO_PIN) < PINS_COUNT, "invalid Arduino QSPI IO2 pin");
#endif

#if defined(OTA_QSPI_IO3_NOT_CONNECTED)
  #if defined(OTA_QSPI_IO3_ARDUINO_PIN) || defined(OTA_QSPI_IO3_PHYSICAL_PIN)
    #error "QSPI IO3 cannot be both connected and disconnected"
  #endif
#elif defined(OTA_QSPI_IO3_PHYSICAL_PIN)
static_assert((uint32_t)(OTA_QSPI_IO3_PHYSICAL_PIN) < 48, "invalid physical QSPI IO3 pin");
#elif defined(OTA_QSPI_IO3_ARDUINO_PIN)
static_assert((uint32_t)(OTA_QSPI_IO3_ARDUINO_PIN) < PINS_COUNT, "invalid Arduino QSPI IO3 pin");
#else
#define OTA_QSPI_IO3_ARDUINO_PIN PIN_QSPI_IO3
static_assert((uint32_t)(OTA_QSPI_IO3_ARDUINO_PIN) < PINS_COUNT, "invalid Arduino QSPI IO3 pin");
#endif

static uint8_t arduino_to_physical(uint32_t arduino_pin) {
  return (uint8_t)g_ADigitalPinMap[arduino_pin];
}

static uint8_t qspi_sck_pin() {
#if (defined(OTA_RAK_AUTO_STORE) || defined(MOTA_MANUAL_WISBLOCK))
  if (auto_header_w25) return arduino_to_physical(HEADER_SCK_PIN);
#endif
#ifdef OTA_QSPI_SCK_PHYSICAL_PIN
  return OTA_QSPI_SCK_PHYSICAL_PIN;
#else
  return arduino_to_physical(OTA_QSPI_SCK_ARDUINO_PIN);
#endif
}

static uint8_t qspi_cs_pin() {
#if (defined(OTA_RAK_AUTO_STORE) || defined(MOTA_MANUAL_WISBLOCK))
  return auto_cs_pin;
#else
#ifdef OTA_QSPI_CS_PHYSICAL_PIN
  return OTA_QSPI_CS_PHYSICAL_PIN;
#else
  return arduino_to_physical(OTA_QSPI_CS_ARDUINO_PIN);
#endif
#endif
}

static uint8_t qspi_io0_pin() {
#if (defined(OTA_RAK_AUTO_STORE) || defined(MOTA_MANUAL_WISBLOCK))
  if (auto_header_w25) return arduino_to_physical(HEADER_IO0_PIN);
#endif
#ifdef OTA_QSPI_IO0_PHYSICAL_PIN
  return OTA_QSPI_IO0_PHYSICAL_PIN;
#else
  return arduino_to_physical(OTA_QSPI_IO0_ARDUINO_PIN);
#endif
}

static uint8_t qspi_io1_pin() {
#if (defined(OTA_RAK_AUTO_STORE) || defined(MOTA_MANUAL_WISBLOCK))
  if (auto_header_w25) return arduino_to_physical(HEADER_IO1_PIN);
#endif
#ifdef OTA_QSPI_IO1_PHYSICAL_PIN
  return OTA_QSPI_IO1_PHYSICAL_PIN;
#else
  return arduino_to_physical(OTA_QSPI_IO1_ARDUINO_PIN);
#endif
}

static uint8_t qspi_io2_pin() {
#ifdef OTA_QSPI_IO2_NOT_CONNECTED
  return NRF_QSPI_PIN_NOT_CONNECTED;
#elif defined(OTA_QSPI_IO2_PHYSICAL_PIN)
  return OTA_QSPI_IO2_PHYSICAL_PIN;
#else
  return arduino_to_physical(OTA_QSPI_IO2_ARDUINO_PIN);
#endif
}

static uint8_t qspi_io3_pin() {
#ifdef OTA_QSPI_IO3_NOT_CONNECTED
  return NRF_QSPI_PIN_NOT_CONNECTED;
#elif defined(OTA_QSPI_IO3_PHYSICAL_PIN)
  return OTA_QSPI_IO3_PHYSICAL_PIN;
#else
  return arduino_to_physical(OTA_QSPI_IO3_ARDUINO_PIN);
#endif
}

static void configure_qspi_gpio(const nrf_qspi_pins_t& pins) {
  // The QSPI PSEL registers do not configure GPIO drive strength. Nordic
  // initializes every connected pad as input-disconnected/high-drive before
  // the peripheral takes ownership and controls each pin's direction.
  nrf_gpio_pin_clear(pins.sck_pin); // mode 0 idle level
  nrf_gpio_pin_set(pins.csn_pin);   // never select the NOR during handoff
  nrf_gpio_cfg(pins.sck_pin, NRF_GPIO_PIN_DIR_INPUT, NRF_GPIO_PIN_INPUT_DISCONNECT,
               NRF_GPIO_PIN_NOPULL, NRF_GPIO_PIN_H0H1, NRF_GPIO_PIN_NOSENSE);
  nrf_gpio_cfg(pins.csn_pin, NRF_GPIO_PIN_DIR_INPUT, NRF_GPIO_PIN_INPUT_DISCONNECT,
               NRF_GPIO_PIN_NOPULL, NRF_GPIO_PIN_H0H1, NRF_GPIO_PIN_NOSENSE);
  nrf_gpio_cfg(pins.io0_pin, NRF_GPIO_PIN_DIR_INPUT, NRF_GPIO_PIN_INPUT_DISCONNECT,
               NRF_GPIO_PIN_NOPULL, NRF_GPIO_PIN_H0H1, NRF_GPIO_PIN_NOSENSE);
  nrf_gpio_cfg(pins.io1_pin, NRF_GPIO_PIN_DIR_INPUT, NRF_GPIO_PIN_INPUT_DISCONNECT,
               NRF_GPIO_PIN_NOPULL, NRF_GPIO_PIN_H0H1, NRF_GPIO_PIN_NOSENSE);
  if (pins.io2_pin != NRF_QSPI_PIN_NOT_CONNECTED)
    nrf_gpio_cfg(pins.io2_pin, NRF_GPIO_PIN_DIR_INPUT, NRF_GPIO_PIN_INPUT_DISCONNECT,
                 NRF_GPIO_PIN_NOPULL, NRF_GPIO_PIN_H0H1, NRF_GPIO_PIN_NOSENSE);
  if (pins.io3_pin != NRF_QSPI_PIN_NOT_CONNECTED)
    nrf_gpio_cfg(pins.io3_pin, NRF_GPIO_PIN_DIR_INPUT, NRF_GPIO_PIN_INPUT_DISCONNECT,
                 NRF_GPIO_PIN_NOPULL, NRF_GPIO_PIN_H0H1, NRF_GPIO_PIN_NOSENSE);
}

#if defined(OTA_QSPI_RAK3401_RADIO_BUS_HANDOFF)
static void disconnect_qspi_pins() {
  const nrf_qspi_pins_t disconnected = {
    NRF_QSPI_PIN_NOT_CONNECTED, NRF_QSPI_PIN_NOT_CONNECTED,
    NRF_QSPI_PIN_NOT_CONNECTED, NRF_QSPI_PIN_NOT_CONNECTED,
    NRF_QSPI_PIN_NOT_CONNECTED, NRF_QSPI_PIN_NOT_CONNECTED
  };
  nrf_qspi_pins_set(NRF_QSPI, &disconnected);
}

static void acquire_rak3401_radio_bus() {
  // RadioLib transactions are synchronous in the main loop and its DIO1 ISR
  // only records state, so no radio SPI transfer can overlap this handoff.
  // The SX1262 may remain in autonomous RX while its distinct NSS is high.
  // Reinitializing SPI1 after QSPI releases the pads is necessary because the
  // QSPI GPIO setup changes their direction and drive configuration.
  const uint8_t flash_cs = qspi_cs_pin();
  nrf_gpio_pin_set(flash_cs);
  nrf_gpio_cfg(flash_cs, NRF_GPIO_PIN_DIR_OUTPUT, NRF_GPIO_PIN_INPUT_DISCONNECT,
               NRF_GPIO_PIN_NOPULL, NRF_GPIO_PIN_H0H1, NRF_GPIO_PIN_NOSENSE);
  pinMode(P_LORA_NSS, OUTPUT);
  digitalWrite(P_LORA_NSS, HIGH);
  SPI1.end();
}

static void release_rak3401_radio_bus() {
  const uint8_t flash_cs = qspi_cs_pin();
  nrf_gpio_pin_set(flash_cs);
  nrf_gpio_cfg(flash_cs, NRF_GPIO_PIN_DIR_OUTPUT, NRF_GPIO_PIN_INPUT_DISCONNECT,
               NRF_GPIO_PIN_NOPULL, NRF_GPIO_PIN_H0H1, NRF_GPIO_PIN_NOSENSE);
  disconnect_qspi_pins();
  SPI1.begin();
  pinMode(P_LORA_NSS, OUTPUT);
  digitalWrite(P_LORA_NSS, HIGH);
}
#endif

#if (defined(OTA_RAK_AUTO_STORE) || defined(MOTA_MANUAL_WISBLOCK))
static uint8_t gpio_spi_byte(const nrf_qspi_pins_t& pins, uint8_t out) {
  uint8_t in = 0;
  for (uint8_t bit = 0; bit < 8u; ++bit) {
    nrf_gpio_pin_write(pins.io0_pin, (out & 0x80u) != 0);
    out <<= 1;
    delayMicroseconds(1);
    nrf_gpio_pin_set(pins.sck_pin);
    delayMicroseconds(1);
    in = (uint8_t)((in << 1) | nrf_gpio_pin_read(pins.io1_pin));
    nrf_gpio_pin_clear(pins.sck_pin);
    delayMicroseconds(1);
  }
  return in;
}

static uint32_t probe_nor(uint8_t cs) {
  const nrf_qspi_pins_t pins = {
    qspi_sck_pin(), cs, qspi_io0_pin(), qspi_io1_pin(),
    qspi_io2_pin(), qspi_io3_pin()
  };
  // A previous reset may have left the NOR in deep power-down. This GPIO
  // wake precedes the nRF QSPI ACTIVATE for the same reason as ensureFlash().
  mesh::nrf52::wakeQspiFlashBeforeActivate(pins);
  // The wake helper leaves GPIO input buffers disconnected for QSPI handoff.
  // This bit-banged JEDEC read instead samples IO1 through GPIO->IN, which
  // requires the MISO input buffer to be connected.
  nrf_gpio_cfg_input(pins.io1_pin, NRF_GPIO_PIN_NOPULL);
  nrf_gpio_pin_clear(cs);
  delayMicroseconds(1);
  (void)gpio_spi_byte(pins, 0x9Fu);
  const uint32_t id = ((uint32_t)gpio_spi_byte(pins, 0xFFu) << 16) |
                      ((uint32_t)gpio_spi_byte(pins, 0xFFu) << 8) |
                      gpio_spi_byte(pins, 0xFFu);
  nrf_gpio_pin_set(cs);
  nrf_gpio_input_disconnect(pins.io1_pin);
  delayMicroseconds(1);
  if (id == 0xC84015UL || id == 0xEF4015UL) {
    // Detection is read-only. Return a recognized NOR to low-power standby;
    // ensureFlash() issues its own 0xAB before taking over with QSPI.
    nrf_gpio_pin_clear(cs);
    delayMicroseconds(1);
    (void)gpio_spi_byte(pins, 0xB9u);
    nrf_gpio_pin_set(cs);
    delayMicroseconds(MOTA_QSPI_DPD_ENTRY_GUARD_US);
  }
  return id;
}
#endif

} // namespace

#if (defined(OTA_RAK_AUTO_STORE) || defined(MOTA_MANUAL_WISBLOCK))
uint8_t OtaStoreQspiNrf52::autoDetect() {
#if defined(OTA_RAK15002_SD_STORE)
  // SD and the RAK15001 use the same CS26. Even an unmounted/unsupported
  // inserted card must never see the NOR wake or JEDEC command sequence.
  if (ota_rak15002_sd_card_present()) return 0u;
#endif
#if defined(RAK4631_COMBINED_ETHERNET)
  // Do not even bit-bang a JEDEC probe while the Ethernet task owns SPI.
  // Leave the cached physical discovery unchanged for the next idle handoff.
  if (rak4631_ethernet_owns_spi()) return 0u;
#endif
  if (auto_detection != 0xFFu) return auto_detection;
#if defined(OTA_RAK15002_SD_STORE)
  if (!rak4631_try_acquire_spi(RakSharedSpiOwner::Nor)) return 0u;
#endif

  const uint8_t w25_cs = arduino_to_physical(31);
  nrf_gpio_pin_set(w25_cs);
  nrf_gpio_cfg_output(w25_cs);
#if defined(RAK_3401)
  // RAK13302 shares clock/data with the flash. Its NSS must stay high while
  // the GPIO probe owns those signals, then SPI1 is restored for the radio.
  pinMode(P_LORA_NSS, OUTPUT);
  digitalWrite(P_LORA_NSS, HIGH);
  SPI1.end();
  uint32_t w25_id = probe_nor(w25_cs);
  SPI1.begin();
#else
  const uint8_t rak_cs = arduino_to_physical(26);
  nrf_gpio_pin_set(rak_cs);
  nrf_gpio_cfg_output(rak_cs);
  const uint32_t rak_id = probe_nor(rak_cs);
  uint32_t w25_id = probe_nor(w25_cs);
  auto_rak_probe_id = rak_id;
#endif
  if (w25_id != 0xEF4015UL) {
    // GPS discovery calls this one-time probe before it starts UART1. Ending
    // an unopened Adafruit UART can block indefinitely, so leave it alone.
    auto_header_w25 = true;
    const uint32_t header_id = probe_nor(w25_cs);
    if (header_id == 0xEF4015UL) {
      w25_id = header_id;
    } else {
      auto_header_w25 = false;
      nrf_gpio_cfg_default(arduino_to_physical(HEADER_SCK_PIN));
      nrf_gpio_cfg_default(arduino_to_physical(HEADER_IO0_PIN));
      nrf_gpio_cfg_default(arduino_to_physical(HEADER_IO1_PIN));
    }
  }
  auto_w25_probe_id = w25_id;
#if defined(RAK_3401)
  auto_detection = w25_id == 0xEF4015UL ? 2u : 0u;
#else
  const bool rak = rak_id == 0xC84015UL;
  const bool w25 = w25_id == 0xEF4015UL;
  auto_detection = rak && w25 ? 3u : rak ? 1u : w25 ? 2u : 0u;
#endif
  if (auto_detection == 1u) {
    auto_cs_pin = arduino_to_physical(26);
    auto_jedec_id = 0xC84015UL;
  } else if (auto_detection == 2u) {
    auto_cs_pin = w25_cs;
    auto_jedec_id = 0xEF4015UL;
  }
#if defined(OTA_RAK15002_SD_STORE)
  rak4631_release_spi(RakSharedSpiOwner::Nor);
#endif
  return auto_detection;
}

uint32_t OtaStoreQspiNrf52::detectedJedecId() {
  return auto_jedec_id;
}

bool OtaStoreQspiNrf52::headerW25Detected() {
  autoDetect();
  return auto_header_w25;
}

void OtaStoreQspiNrf52::autoProbeIds(uint32_t& rak15001, uint32_t& w25q16) {
  autoDetect();
  rak15001 = auto_rak_probe_id;
  w25q16 = auto_w25_probe_id;
}
#endif

OtaStoreQspiNrf52::OtaStoreQspiNrf52() {
  resetSession();
}

OtaStoreQspiNrf52::~OtaStoreQspiNrf52() {
  releaseFlash();
}

void OtaStoreQspiNrf52::fail(const char *message) {
  _io_ok = false;
  // Keep the first concrete failure from a manifest attempt. Higher-level
  // wrappers must not replace a program/status error with a generic one.
  if (_error[0]) return;
  strncpy(_error, message ? message : "QSPI error", sizeof(_error) - 1);
  _error[sizeof(_error) - 1] = 0;
}

void OtaStoreQspiNrf52::resetSession() {
  _total = 0;
  _io_ok = true;
  _meta_dirty = false;
  _data_dirty = false;
  _data_page_index = INVALID_PAGE;
#ifndef MOTA_MANUAL_NOR
  memset(_meta_page, 0xFF, sizeof(_meta_page));
#endif
  memset(_data_page, 0xFF, sizeof(_data_page));
  memset(_known_pages, 0, sizeof(_known_pages));
  _error[0] = 0;
  _stage = OtaQspiStage::IDLE;
}

bool OtaStoreQspiNrf52::pageKnown(uint32_t page) const {
  return page < MAX_PAGES && (_known_pages[page >> 3] & (1u << (page & 7))) != 0;
}

void OtaStoreQspiNrf52::setPageKnown(uint32_t page) {
  if (page < MAX_PAGES) _known_pages[page >> 3] |= (uint8_t)(1u << (page & 7));
}

bool OtaStoreQspiNrf52::waitReady(uint32_t timeout_ms) {
  uint32_t started = millis();
  while (!nrf_qspi_event_check(NRF_QSPI, NRF_QSPI_EVENT_READY)) {
    if ((uint32_t)(millis() - started) >= timeout_ms) return false;
    delay(1);
  }
  nrf_qspi_event_clear(NRF_QSPI, NRF_QSPI_EVENT_READY);
  return true;
}

bool OtaStoreQspiNrf52::customInstruction(uint8_t opcode, uint8_t length, uint8_t *rx) {
  nrf_qspi_cinstr_conf_t config;
  memset(&config, 0, sizeof(config));
  config.opcode = opcode;
  config.length = (nrf_qspi_cinstr_len_t)length;
  config.io2_level = true;
  config.io3_level = true;
  nrf_qspi_event_clear(NRF_QSPI, NRF_QSPI_EVENT_READY);
  nrf_qspi_cinstr_transfer_start(NRF_QSPI, &config);
  if (!waitReady(1000)) return false;
  if (rx) nrf_qspi_cinstrdata_get(NRF_QSPI, config.length, rx);
  return true;
}

bool OtaStoreQspiNrf52::readStatus1() {
  uint8_t status = 0;
  if (!customInstruction(0x05, NRF_QSPI_CINSTR_LEN_2B, &status)) {
    fail("QSPI status read failed");
    return false;
  }
  _status1 = status;
  return true;
}

bool OtaStoreQspiNrf52::waitMemoryReady(uint32_t timeout_ms) {
  const uint32_t started = millis();
  for (;;) {
    if (!readStatus1()) return false;
    if (!mota_qspi_status_busy(_status1)) {
      _memory_operation_pending = false;
      return true;
    }
    // This also covers recovery after a reset during an earlier NOR write:
    // once WIP is observed, releaseFlash must not send DPD or cut power unless
    // a later status read proves the operation finished.
    _memory_operation_pending = true;
    if ((uint32_t)(millis() - started) >= timeout_ms) return false;
    delay(1);
  }
}

bool OtaStoreQspiNrf52::ensureFlash() {
#if defined(OTA_QSPI_REQUIRED_LOADER)
  // Different boards can share a USB ID while their power and data pins
  // differ. Do not touch the bus until the exact QSPI loader is present.
  static const bool compatible = [] {
    OtaBootloaderIdentity id;
    const auto caps = ota_bootloader_app_caps();
    return caps.present && (caps.storage_flags & OTA_BL_STORAGE_QSPI) &&
           ota_installed_bootloader_identity(id) && id.crc_ok && id.continuity_present &&
           id.app_base == mota_nrf52_app_base() &&
           strcmp(id.device_name, OTA_QSPI_REQUIRED_LOADER) == 0;
  }();
  if (!compatible) {
    fail("matching QSPI bootloader required");
    return false;
  }
#endif
#if defined(OTA_RAK15002_SD_STORE)
  if (ota_rak15002_sd_card_present() || !rak4631_try_acquire_spi(RakSharedSpiOwner::Nor)) {
    fail("SD card present or WisBlock SPI owned by SD/Ethernet");
    return false;
  }
#endif
#if defined(RAK4631_COMBINED_ETHERNET)
  if (rak4631_ethernet_owns_spi()) {
    fail("Ethernet owns WisBlock SPI; external OTA unavailable");
    return false;
  }
#endif
  if (_qspi_ready) return true;

#if defined(OTA_QSPI_RAK3401_RADIO_BUS_HANDOFF)
  if (!_shared_radio_bus_acquired) {
    acquire_rak3401_radio_bus();
    _shared_radio_bus_acquired = true;
  }
#endif

#if defined(OTA_QSPI_POWER_PIN)
  pinMode(OTA_QSPI_POWER_PIN, OUTPUT);
  digitalWrite(OTA_QSPI_POWER_PIN, HIGH);
  delay(2);
#elif defined(PIN_FLASH_EN)
  pinMode(PIN_FLASH_EN, OUTPUT);
  digitalWrite(PIN_FLASH_EN, HIGH);
  delay(2);
#elif defined(QSPI_FLASH_EN)
  pinMode(QSPI_FLASH_EN, OUTPUT);
  digitalWrite(QSPI_FLASH_EN, HIGH);
  delay(2);
#endif

  NVIC_DisableIRQ(QSPI_IRQn);
  NVIC_ClearPendingIRQ(QSPI_IRQn);
  nrf_qspi_int_disable(NRF_QSPI, 0xFFFFFFFFUL);

  nrf_qspi_pins_t pins;
  pins.sck_pin = qspi_sck_pin();
  pins.csn_pin = qspi_cs_pin();
  pins.io0_pin = qspi_io0_pin();
  pins.io1_pin = qspi_io1_pin();
  pins.io2_pin = qspi_io2_pin();
  pins.io3_pin = qspi_io3_pin();
  _stage = OtaQspiStage::WAKE;
  // A reset may have interrupted a NOR program/erase. Until activation and a
  // successful RDSR prove WIP clear, every failure path must retain power and
  // hold CS# high instead of sending B9 or cutting the flash rail.
  _memory_operation_pending = true;
  mesh::nrf52::wakeQspiFlashBeforeActivate(pins);
  configure_qspi_gpio(pins);
  nrf_qspi_pins_set(NRF_QSPI, &pins);

  nrf_qspi_prot_conf_t protocol;
  protocol.readoc = NRF_QSPI_READOC_FASTREAD;
  protocol.writeoc = NRF_QSPI_WRITEOC_PP;
  protocol.addrmode = NRF_QSPI_ADDRMODE_24BIT;
  protocol.dpmconfig = false;
  nrf_qspi_ifconfig0_set(NRF_QSPI, &protocol);

  nrf_qspi_phy_conf_t physical;
  physical.sck_delay = 5;
  physical.dpmen = false;
  physical.spi_mode = NRF_QSPI_MODE_0;
#ifdef OTA_QSPI_SCK_FREQUENCY
  physical.sck_freq = static_cast<nrf_qspi_frequency_t>(OTA_QSPI_SCK_FREQUENCY);
#else
  physical.sck_freq = NRF_QSPI_FREQ_32MDIV2;
#endif
  nrf_qspi_ifconfig1_set(NRF_QSPI, &physical);

  nrf_qspi_enable(NRF_QSPI);
  _qspi_active = true;
  _stage = OtaQspiStage::ACTIVATE;
  nrf_qspi_event_clear(NRF_QSPI, NRF_QSPI_EVENT_READY);
  nrf_qspi_task_trigger(NRF_QSPI, NRF_QSPI_TASK_ACTIVATE);
  // ACTIVATE itself can wait for a previously interrupted NOR erase. Match the
  // recovery window used by the explicit status poll below.
  if (!waitReady(30000)) {
    releaseFlash();
    fail("QSPI activate timed out");
    return false;
  }

  // The GPIO 0xAB issued before TASKS_ACTIVATE already woke the NOR. CINSTR
  // cannot perform that first wake because it is unavailable until activation.
  _qspi_awake = true;
  // Recover cleanly if this boot/activation follows an interrupted program or
  // erase. RDID is not guaranteed to respond while WIP is set, so prove the
  // NOR idle before requesting its identity.
  _stage = OtaQspiStage::STATUS;
  if (!waitMemoryReady(30000)) {
    if (_io_ok) fail("QSPI wake busy timed out");
    releaseFlash();
    return false;
  }

  alignas(4) uint8_t jedec[4] = { 0, 0, 0, 0 };
  _stage = OtaQspiStage::JEDEC;
  _jedec_id = 0;
  if (!customInstruction(0x9F, NRF_QSPI_CINSTR_LEN_4B, jedec)) {
    releaseFlash();
    fail("QSPI JEDEC read failed");
    return false;
  }
  _jedec_id = ((uint32_t)jedec[0] << 16) | ((uint32_t)jedec[1] << 8) | jedec[2];
  if (jedec[0] == 0 || jedec[0] == 0xFF || jedec[2] < 20 || jedec[2] > 24) {
    releaseFlash();
    fail("QSPI JEDEC ID/capacity unsupported");
    return false;
  }
#ifdef OTA_QSPI_EXPECTED_JEDEC_ID
  if (_jedec_id != (uint32_t)OTA_QSPI_EXPECTED_JEDEC_ID) {
    releaseFlash();
    fail("QSPI JEDEC ID does not match target");
    return false;
  }
#endif
#if (defined(OTA_RAK_AUTO_STORE) || defined(MOTA_MANUAL_WISBLOCK))
  if (auto_detection == 0xFFu || auto_detection == 0u ||
      auto_detection == 3u || _jedec_id != auto_jedec_id) {
    releaseFlash();
    fail("QSPI JEDEC ID does not match detected RAK storage");
    return false;
  }
#endif
  _flash_size = 1UL << jedec[2];
  if (_flash_size > MAX_FLASH) {
    releaseFlash();
    fail("QSPI flash exceeds 24-bit staging limit");
    return false;
  }
#ifdef OTA_QSPI_EXPECTED_SIZE
  if (_flash_size != (uint32_t)OTA_QSPI_EXPECTED_SIZE) {
    releaseFlash();
    fail("QSPI capacity does not match target");
    return false;
  }
#endif
  _qspi_ready = true;
  return true;
}

void OtaStoreQspiNrf52::releaseFlash() {
#if defined(OTA_RAK15002_SD_STORE)
  // The failed-acquire path must not touch somebody else's live controller,
  // chip select or supply. No callback may forcibly overwrite this claim.
  if (rak4631_spi_owner() != RakSharedSpiOwner::Nor) return;
#endif
  bool send_power_down = _qspi_awake && !_memory_operation_pending;
#if defined(RAK4631_COMBINED_ETHERNET) || defined(OTA_RAK15002_SD_STORE)
  send_power_down = send_power_down && !rak4631_ethernet_owns_spi();
#endif
  if (send_power_down) {
    // The repeater can remain idle for hours after a capacity/status probe or
    // a completed checkpoint. Put the NOR into deep power-down before
    // releasing the nRF QSPI peripheral instead of leaving both active for
    // the rest of the boot. ensureFlash() issues 0xAB on the next operation.
    (void)customInstruction(0xB9, NRF_QSPI_CINSTR_LEN_1B);
    // Do not deactivate or let a following ensureFlash() assert CS until the
    // flash has both entered and remained in DPD for its required interval.
    // plan_layout() is intentionally followed immediately by begin().
    delayMicroseconds(MOTA_QSPI_DPD_ENTRY_GUARD_US);
  }
  // If WIP could not be proven clear, do not send DPD or cut flash power.
  // Deactivating the controller leaves CS high while the NOR finishes or
  // remains available for a later diagnostic probe.

  // Match nrfx_qspi_uninit(): DEACTIVATE does not require a READY wait before
  // disabling the peripheral. Trigger it after every successful ENABLE, even
  // when wake or JEDEC identification failed before _qspi_ready was set.
  if (_qspi_active) {
#if defined(RAK4631_COMBINED_ETHERNET) || defined(OTA_RAK15002_SD_STORE)
    // Also release the QSPI pin assignments after a successful operation so
    // the Ethernet SPIM can safely acquire the same pads at an idle handoff.
    const bool disconnect_pins = true;
#else
    const bool disconnect_pins = _memory_operation_pending;
#endif
    if (disconnect_pins) {
      // QSPI owns pin direction while enabled. Preload and configure CS# high
      // before releasing the peripheral so an unresolved NOR operation cannot
      // see a floating or asserted chip select during the handoff.
      const uint8_t cs_pin = qspi_cs_pin();
      nrf_gpio_pin_set(cs_pin);
      nrf_gpio_cfg(cs_pin, NRF_GPIO_PIN_DIR_OUTPUT, NRF_GPIO_PIN_INPUT_DISCONNECT,
                   NRF_GPIO_PIN_NOPULL, NRF_GPIO_PIN_H0H1, NRF_GPIO_PIN_NOSENSE);
    }
    nrf_qspi_event_clear(NRF_QSPI, NRF_QSPI_EVENT_READY);
    nrf_qspi_task_trigger(NRF_QSPI, NRF_QSPI_TASK_DEACTIVATE);
    nrf_qspi_disable(NRF_QSPI);
    nrf_qspi_event_clear(NRF_QSPI, NRF_QSPI_EVENT_READY);
    if (disconnect_pins) {
#if defined(OTA_QSPI_RAK3401_RADIO_BUS_HANDOFF)
      disconnect_qspi_pins();
#else
      const nrf_qspi_pins_t disconnected = {
        NRF_QSPI_PIN_NOT_CONNECTED, NRF_QSPI_PIN_NOT_CONNECTED,
        NRF_QSPI_PIN_NOT_CONNECTED, NRF_QSPI_PIN_NOT_CONNECTED,
        NRF_QSPI_PIN_NOT_CONNECTED, NRF_QSPI_PIN_NOT_CONNECTED
      };
      nrf_qspi_pins_set(NRF_QSPI, &disconnected);
#endif
    }
  }
  _qspi_active = false;
  _qspi_awake = false;
  _qspi_ready = false;
#if defined(OTA_QSPI_POWER_PIN)
  if (!_memory_operation_pending) digitalWrite(OTA_QSPI_POWER_PIN, LOW);
#elif defined(PIN_FLASH_EN)
  if (!_memory_operation_pending) digitalWrite(PIN_FLASH_EN, LOW);
#elif defined(QSPI_FLASH_EN)
  if (!_memory_operation_pending) digitalWrite(QSPI_FLASH_EN, LOW);
#endif
#if defined(OTA_QSPI_RAK3401_RADIO_BUS_HANDOFF)
  if (_shared_radio_bus_acquired) {
    release_rak3401_radio_bus();
    _shared_radio_bus_acquired = false;
  }
#endif
#if defined(OTA_RAK15002_SD_STORE)
  // An uncertain program/erase retains exclusive ownership until a later
  // successful status poll proves the NOR idle; never hand its nets to SD.
  if (!_memory_operation_pending) rak4631_release_spi(RakSharedSpiOwner::Nor);
#endif
}

bool OtaStoreQspiNrf52::dmaReadAligned(uint32_t address, uint32_t length) {
  // nRF52840 QSPI EasyDMA requires a word-aligned RAM buffer and a transfer
  // count that is a multiple of four. Keep the external address aligned too,
  // so every supported SDK/peripheral revision receives the same safe shape.
  if (!length || length > sizeof(_bounce) || ((address | length) & 3u) != 0 ||
      (uint64_t)address + length > _flash_size) {
    fail("QSPI aligned read invalid");
    return false;
  }
  _stage = OtaQspiStage::READ;
  nrf_qspi_read_buffer_set(NRF_QSPI, _bounce, length, address);
  nrf_qspi_event_clear(NRF_QSPI, NRF_QSPI_EVENT_READY);
  nrf_qspi_task_trigger(NRF_QSPI, NRF_QSPI_TASK_READSTART);
  if (!waitReady(5000)) {
    fail("QSPI read timed out");
    return false;
  }
  return true;
}

bool OtaStoreQspiNrf52::dmaWriteAligned(uint32_t address, uint32_t length) {
  if (!length || length > sizeof(_bounce) || ((address | length) & 3u) != 0 ||
      (address & (PROGRAM - 1)) + length > PROGRAM ||
      (uint64_t)address + length > _flash_size) {
    fail("QSPI aligned program invalid");
    return false;
  }
  _stage = OtaQspiStage::PROGRAM;
  nrf_qspi_write_buffer_set(NRF_QSPI, _bounce, length, address);
  nrf_qspi_event_clear(NRF_QSPI, NRF_QSPI_EVENT_READY);
  _memory_operation_pending = true;
  nrf_qspi_task_trigger(NRF_QSPI, NRF_QSPI_TASK_WRITESTART);
  if (!waitReady(10000)) {
    fail("QSPI program timed out");
    return false;
  }
  // READY only reports that the page-program command/data were sent. Poll the
  // NOR WIP bit before verifying, issuing another operation, or entering DPD.
  _stage = OtaQspiStage::PROGRAM_BUSY;
  if (!waitMemoryReady(10000)) {
    if (_io_ok) fail("QSPI program busy timed out");
    return false;
  }
  _memory_operation_pending = false;
  return true;
}

bool OtaStoreQspiNrf52::rawRead(uint32_t address, void *data, uint32_t length) {
  if (length && !data) {
    fail("QSPI read buffer missing");
    return false;
  }
  if (!length) return true;
  if (!ensureFlash() || (uint64_t)address + length > _flash_size) {
    if (_io_ok) fail("QSPI read outside flash");
    return false;
  }
  uint8_t *out = static_cast<uint8_t *>(data);
  while (length) {
    const uint32_t aligned_address = address & ~3u;
    const uint32_t prefix = address - aligned_address;
    uint32_t n = length;
    if (n > sizeof(_bounce) - prefix) n = sizeof(_bounce) - prefix;
    const uint32_t dma_length = (prefix + n + 3u) & ~3u;
    if (!dmaReadAligned(aligned_address, dma_length)) return false;
    memcpy(out, _bounce + prefix, n);
    address += n;
    out += n;
    length -= n;
  }
  return true;
}

bool OtaStoreQspiNrf52::rawWrite(uint32_t address, const void *data, uint32_t length) {
  if (length && !data) {
    fail("QSPI program buffer missing");
    return false;
  }
  if (!length) return true;
  if (!ensureFlash() || (uint64_t)address + length > _flash_size) {
    if (_io_ok) fail("QSPI program outside flash");
    return false;
  }
  const uint8_t *in = static_cast<const uint8_t *>(data);
  while (length) {
    const uint32_t aligned_address = address & ~3u;
    const uint32_t prefix = address - aligned_address;
    const uint32_t page_room = PROGRAM - (aligned_address & (PROGRAM - 1));
    uint32_t n = length;
    if (n > page_room - prefix) n = page_room - prefix;
    const uint32_t dma_length = (prefix + n + 3u) & ~3u;

    // Read-modify-program the aligned EasyDMA window. NOR flash cannot change
    // a programmed zero back to one without erasing the 4 KiB sector, so
    // reject such a request instead of silently corrupting the container.
    if (!dmaReadAligned(aligned_address, dma_length)) return false;
    for (uint32_t i = 0; i < n; ++i) {
      const uint8_t old_value = _bounce[prefix + i];
      const uint8_t new_value = in[i];
      if ((old_value & new_value) != new_value) {
        fail("QSPI program requires erase");
        return false;
      }
      _bounce[prefix + i] = new_value;
    }
    if (!dmaWriteAligned(aligned_address, dma_length)) return false;
    address += n;
    in += n;
    length -= n;
  }
  return true;
}

uint32_t OtaStoreQspiNrf52::stagingLimit() {
  uint32_t end = _flash_size;
  if (_flash_size >= WB_RAW_RESERVE + 2 * PAGE) {
    uint8_t marker[8];
    if (!rawRead(_flash_size - WB_RAW_RESERVE, marker, sizeof marker)) return 0;
    if (!memcmp(marker, "MC2BANK1", sizeof marker)) {
      end -= WB_RAW_RESERVE;
    } else {
      // A damaged marker must never turn live snapshots into free space.
      const auto& bank = *reinterpret_cast<const wb_record*>(WB_CONTROL);
      if (bank.map.magic == WB_PLAN && bank.map.medium != WB_SD) return 0;
    }
  }
#ifdef MOTA_BOOT_SLOTS_SUPPORTED
  OtaBootSlot slots[2] = {};
  if (!ota_read_boot_slots(slots) || !rawSlotAreaAvailable()) return 0;
  if (uploadFloor && uploadFloor - PAGE < end) end = uploadFloor - PAGE;
  for (const OtaBootSlot& slot : slots) {
    if (slot.media == MOTA_SLOT_MEDIA_X1 || slot.media == MOTA_SLOT_MEDIA_X1_DEFLATE) return 0;
    if (!boot_slot_is_nor(slot.media) || !slot.size) continue;
    if (!slot.offset || slot.offset % PAGE || slot.offset >= _flash_size ||
        !boot_slot_storage_valid(slot) || boot_slot_storage_bytes(slot) > _flash_size - slot.offset) return 0;
    // The preceding erase page carries the reservation for this slot.
    if (slot.offset - PAGE < end) end = slot.offset - PAGE;
  }
#endif
  return end;
}

#ifdef MOTA_BOOT_SLOTS_SUPPORTED
uint32_t OtaStoreQspiNrf52::qspiBootMedia() const {
#if (defined(OTA_RAK_AUTO_STORE) || defined(MOTA_MANUAL_WISBLOCK))
  if (headerW25Detected()) return GPREGRET2_OTA_STAGE_HEADER_W25;
#if !defined(RAK_3401)
  if (_jedec_id == 0xC84015UL) {
    OtaBootloaderIdentity id;
    if (ota_installed_bootloader_identity(id) && id.crc_ok &&
        strcmp(id.device_name, "4631_AUTO_DFU") == 0) return GPREGRET2_OTA_STAGE_RAK15001;
  }
#endif
#endif
  return GPREGRET2_OTA_STAGE_QSPI;
}

uint32_t OtaStoreQspiNrf52::bootSlotFloor() {
  if (!rawSlotAreaAvailable()) return _flash_size;
  if (_flash_size >= WB_RAW_RESERVE) {
    uint8_t tag[8];
    if (!rawRead(_flash_size - WB_RAW_RESERVE, tag, sizeof tag) ||
        !memcmp(tag, "MC2BANK1", sizeof tag)) return _flash_size;
  }
  // Leave at least one quarter for ordinary mOTA. Its effective capacity
  // remains the full chip until a descriptor is actually published.
  uint32_t floor = _flash_size / 4u;
  if (floor < _total) floor = _total;
  uint8_t header[8];
  if (!rawRead(0, header, sizeof header)) return _flash_size;
  if (!memcmp(header, MOTA_MAGIC, 4)) {
    uint32_t total = rd_u32le(header + 4);
    if (total > floor) floor = total;
  }
  const uint32_t pages[] = {MOTA_ROLLBACK_LEGACY_PAGE, MOTA_ROLLBACK_EXPANDED_PAGE};
  for (uint32_t page : pages) {
    const auto* r = reinterpret_cast<const mota_rollback_record_t*>(page);
    if (mota_rollback_valid(r, mota_nrf52_app_base(), page) && boot_slot_is_nor(r->media) &&
        !(r->magic == MOTA_SLOT_TRIAL_MAGIC ? mota_slot_trial_terminal(r) :
          (r->phase == MOTA_ROLLBACK_DONE || r->phase == MOTA_ROLLBACK_FAILED))) {
      const uint32_t bytes = r->media >> 8 ? r->media >> 8 : r->previous_size;
      if (r->offset >= _flash_size || bytes > _flash_size - r->offset) return _flash_size;
      if (floor < r->offset + bytes) floor = r->offset + bytes;
    }
  }
  return floor;
}

// A Companion volume can contain erased sectors that are still allocated.
// Recognize either copy of the LittleFS superblock before any raw allocation.
bool OtaStoreQspiNrf52::rawSlotAreaAvailable() {
  uint8_t header[64];
  for (uint32_t address = 0; address < 2 * PAGE; address += PAGE) {
    if (!rawRead(address, header, sizeof header)) return false;
    // A raw staging area starts erased, with mOTA, or with four zero
    // bytes after explicit invalidation. Do not claim a foreign volume.
    if (!address && memcmp(header, MOTA_MAGIC, 4)) {
      const uint32_t erased = UINT32_MAX, invalidated = 0;
      if (memcmp(header, &invalidated, 4)) {
        if (memcmp(header, &erased, 4)) return false;
        for (uint8_t b : header) if (b != 0xff) return false;
      }
      uint8_t signature[2];
      if (!rawRead(510, signature, 2) ||
          (signature[0] == 0x55 && signature[1] == 0xaa)) return false;
    }
    for (unsigned i = 0; i <= sizeof header - 8; ++i) {
      if (!memcmp(header + i, "littlefs", 8)) return false;
    }
  }
  return true;
}

// Never infer ownership of a sector from an absent internal catalog.
// An erased spare extent can be claimed. After that only the exact marked
// allocation can be reused, including after a reset during an upload.
#ifdef MESHCORE_WHOLE_BANKS
bool OtaStoreQspiNrf52::bankReserve(uint32_t& medium) {
  const uint32_t bytes = 2 * WB_BLOCKS * PAGE;
  if (!ensureFlash() || _flash_size < bytes + 3 * PAGE || !rawSlotAreaAvailable()) return false;
  medium = qspiBootMedia();
  // Never adopt a previous reservation without its internal descriptor.
  uint8_t buf[256];
  for (uint32_t p = _flash_size - bytes - PAGE; p < _flash_size; p += sizeof buf) {
    if (!rawRead(p, buf, sizeof buf)) return false;
    for (uint8_t b : buf) if (b != 255) return false;
    if (NRF_WDT->RUNSTATUS) mesh::nrf52_reload_watchdog();
  }
  return rawWrite(_flash_size - bytes - PAGE, "MC2BANK1", 8) &&
         rawRead(_flash_size - bytes - PAGE, buf, 8) && !memcmp(buf, "MC2BANK1", 8);
}

bool OtaStoreQspiNrf52::bankBlock(unsigned index, const void* block, uint32_t& sector) {
  if (index >= 2 * WB_BLOCKS || _flash_size < 2 * WB_BLOCKS * PAGE) return false;
  const uint32_t start = wb_raw_page(_flash_size, index / WB_BLOCKS, index % WB_BLOCKS);
  sector = start / 512;
  return rawWrite(start, block, PAGE);
}
#endif
bool OtaStoreQspiNrf52::claimSlot(uint32_t base, uint32_t bytes) {
  const uint32_t span = (bytes + PAGE - 1u) & ~(PAGE - 1u);
  if (!rawSlotAreaAvailable() || base < PAGE || base % PAGE || base >= _flash_size || !span || span > _flash_size - base) return false;
  const uint32_t marker[] = {0x4c53434du, 0x314e524fu, _flash_size, base, span, ~base, ~span, qspiBootMedia()};
  uint8_t buf[256];
  const uint32_t start = base - PAGE;
  if (!rawRead(start, buf, sizeof marker)) return false;
  if (!memcmp(buf, marker, sizeof marker)) return true;
  for (uint32_t pos = start; pos < base + span; pos += sizeof buf) {
    if (!rawRead(pos, buf, sizeof buf)) return false;
    for (uint8_t value : buf) if (value != 0xff) return false;
    if (NRF_WDT->RUNSTATUS) mesh::nrf52_reload_watchdog();
  }
  return rawWrite(start, reinterpret_cast<const uint8_t*>(marker), sizeof marker) &&
         rawRead(start, buf, sizeof marker) && !memcmp(buf, marker, sizeof marker);
}

// Snapshot and readback are synchronous. Their workspace can reuse the
// clean data cache after invalidating its index. The metadata cache and
// DMA bounce buffer stay live. A streaming upload needs its own buffer.
ExternalSlotBuffers* OtaStoreQspiNrf52::slotScratch() {
  static_assert(sizeof(ExternalSlotBuffers) <= sizeof(_data_page), "slot workspace too large");
  _data_page_index = INVALID_PAGE;
  return new (_data_page) ExternalSlotBuffers;
}

uint32_t OtaStoreQspiNrf52::bootSlotCapacity() {
  uint32_t result = 0;
  if (ensureFlash()) {
    uint32_t floor = bootSlotFloor();
    if (floor < _flash_size && _flash_size - floor > 2u * PAGE)
      result = (((_flash_size - floor) / 2u) & ~(PAGE - 1u)) - PAGE;
  }
  releaseFlash();
  const uint32_t app_limit = mota_nrf52_application_ceiling() - mota_nrf52_app_base();
  return result < app_limit ? result : app_limit;
}

bool OtaStoreQspiNrf52::saveBootSlot(const uint8_t* image, uint32_t size,
                                     const OtaBootSlot slots[2], OtaBootSlot& saved) {
  ExternalSlotEncoder encoder;
  if (uploadFloor || _data_dirty || !image || !slots ||
      !encoder.prepare(size, image, bootSlotCapacity(), ota_external_slot_deflate_supported(), slotScratch())) return false;
  OtaBootSlot next = {};
  bool ok = ensureFlash();
  if (ok) {
    next.media = qspiBootMedia();
    next.offset = external_slot_allocate(next.media, _flash_size, bootSlotFloor(), slots, encoder.limit);
    next.size = size;
    ok = next.offset && claimSlot(next.offset, encoder.limit);
  }
  if (ok) ok = encoder.append(image, size, true, [&](uint32_t pos, const uint8_t* data, uint32_t len) {
    return writeSlotBytes(next.offset, pos, data, len);
  }) && encoder.seal(next) && boot_slot_storage_bytes(next) == encoder.limit;
  if (ok) ok = read_external_slot(next, [&](uint32_t p, uint8_t* b, uint32_t n) {
    return rawRead(next.offset + p, b, n);
  }, next.sha256, image, slotScratch());
  releaseFlash();
  if (ok) saved = next;
  return ok;
}

bool OtaStoreQspiNrf52::writeSlotBytes(uint32_t base, uint32_t pos, const uint8_t* data, uint32_t len) {
  while (len) {
    uint32_t n = PAGE - pos % PAGE;
    if (n > len) n = len;
    if ((!(pos % PAGE) && !rawErasePage(base + pos)) || !rawWrite(base + pos, data, n)) return false;
    pos += n;
    data += n;
    len -= n;
    if (NRF_WDT->RUNSTATUS) mesh::nrf52_reload_watchdog();
  }
  return true;
}

bool OtaStoreQspiNrf52::bootSlotPresent(const OtaBootSlot& slot) {
  const bool ok = !_data_dirty && ensureFlash() && uint8_t(slot.media) == qspiBootMedia() &&
      slot.offset >= _flash_size / 4u && !(slot.offset % PAGE) && slot.offset < _flash_size &&
      boot_slot_storage_bytes(slot) <= _flash_size - slot.offset &&
      slot.size <= mota_nrf52_application_ceiling() - mota_nrf52_app_base() &&
      read_external_slot(slot, [&](uint32_t p, uint8_t* b, uint32_t n) {
        return rawRead(slot.offset + p, b, n);
      }, nullptr, nullptr, slotScratch());
  releaseFlash();
  return ok;
}

bool OtaStoreQspiNrf52::verifyBootSlot(const OtaBootSlot& slot) {
  uint8_t hash[32];
  const bool ok = bootSlotPresent(slot) && read_external_slot(slot, [&](uint32_t p, uint8_t* b, uint32_t n) {
        return rawRead(slot.offset + p, b, n);
      }, hash, nullptr, slotScratch()) && !memcmp(hash, slot.sha256, sizeof hash);
  releaseFlash();
  return ok;
}

#ifdef MOTA_BOOT_SLOT_UPLOAD_SUPPORTED
class OtaStoreQspiNrf52::SlotWriter final : public OtaSlotUpload {
  OtaStoreQspiNrf52& store;
  OtaBootSlot next{};
  ExternalSlotEncoder encoder;
  bool writeChunk(uint32_t pos, const uint8_t* data, uint32_t len) override {
    const bool ok = encoder.append(data, len, pos + len == size,
        [&](uint32_t p, const uint8_t* b, uint32_t n) { return store.writeSlotBytes(next.offset, p, b, n); });
    store.releaseFlash();
    return ok;
  }
  bool seal(OtaBootSlot& out) override {
    bool ok = encoder.seal(next) && read_external_slot(next, [&](uint32_t pos, uint8_t* b, uint32_t n) {
      return store.rawRead(next.offset + pos, b, n);
    }, next.sha256);
    store.releaseFlash();
    if (ok) out = next;
    return ok;
  }
public:
  SlotWriter(OtaStoreQspiNrf52& s, uint32_t bytes) : OtaSlotUpload(bytes), store(s) {}
  ~SlotWriter() override { store.uploadFloor = 0; }
  bool open(const OtaBootSlot slots[2]) {
    if (!encoder.prepare(size, nullptr, store.bootSlotCapacity()) || !store.ensureFlash()) return false;
    next.media = store.qspiBootMedia();
    next.size = size;
    const uint32_t floor = store.bootSlotFloor();
    store.releaseFlash();
    // Try the largest free run first. A short run is safe for a framed
    // upload because append() checks the reservation before each write.
    while (encoder.limit) {
      next.offset = external_slot_allocate(next.media, store._flash_size, floor, slots, encoder.limit);
      if (next.offset) {
        const bool claimed = store.claimSlot(next.offset, encoder.limit);
        store.releaseFlash();
        if (!claimed) return false;
        store.uploadFloor = next.offset;
        return true;
      }
      if (!encoder.framed()) break;
      encoder.limit = (encoder.limit - 1u) & ~(PAGE - 1u);
    }
    return false;
  }
};

OtaSlotUpload* OtaStoreQspiNrf52::beginBootSlotUpload(uint32_t size, const OtaBootSlot slots[2]) {
  if (uploadFloor || !slots || size < 8) return nullptr;
  auto* writer = new (std::nothrow) SlotWriter(*this, size);
  if (writer && writer->open(slots)) return writer;
  delete writer;
  return nullptr;
}
#endif // MOTA_BOOT_SLOT_UPLOAD_SUPPORTED
#endif

bool OtaStoreQspiNrf52::saveRollback(const uint8_t* image, uint32_t size, uint32_t& offset) {
  const uint32_t start = (_total + PAGE - 1u) & ~(PAGE - 1u);
  const uint32_t reserved = (size + PAGE - 1u) & ~(PAGE - 1u);
  const uint32_t limit = _total && ensureFlash() ? stagingLimit() : 0;
  bool ok = size && reserved >= size && start <= limit && reserved <= limit - start;
#if defined(MOTA_BOOT_SLOTS_SUPPORTED) && !defined(MOTA_MANUAL_NOR)
  // The running app is authoritative until the next successful switch.
  // Borrow only its stale payload blocks, preserving all allocation cookies.
  // The loader verifies the rollback hash against live flash before install.
  if (!ok && size && start <= limit && limit + WB_RAW_RESERVE == _flash_size) {
    const auto& bank = *reinterpret_cast<const wb_record*>(WB_CONTROL);
    uint8_t tag[8];
    ok = rawRead(limit, tag, sizeof tag) && !memcmp(tag, "MC2BANK1", 8) &&
         bank.map.magic == WB_PLAN && bank.map.base == mota_nrf52_app_base() &&
         bank.slot < 2 && bank.done == 0 && bank.map.medium == qspiBootMedia() &&
         bank.crc == wb_crc(&bank, offsetof(wb_record, crc)) &&
         size <= (WB_BLOCKS - 1) * sizeof(wb_block::data);
    for (unsigned i = 0; ok && i < 2 * WB_BLOCKS; ++i) {
      const unsigned slot = i / WB_BLOCKS, id = i % WB_BLOCKS;
      ok = bank.map.sector[slot][id] == wb_raw_page(_flash_size, slot, id) / 512;
    }
    for (unsigned i = 1, done = 0; ok && done < size; ++i) {
      const uint32_t pos = wb_raw_page(_flash_size, bank.slot, i);
      const wb_cookie expected = wb_tag(&bank.map, bank.slot, i);
      wb_cookie cookie;
      const uint32_t n = size - done < sizeof(wb_block::data) ? size - done : sizeof(wb_block::data);
      ok = rawRead(pos, &cookie, sizeof cookie) && !memcmp(&cookie, &expected, sizeof cookie) &&
           rawErasePage(pos) && rawWrite(pos, &cookie, sizeof cookie) &&
           rawWrite(pos + sizeof cookie, image + done, n);
      if (NRF_WDT->RUNSTATUS) mesh::nrf52_reload_watchdog();
      done += n;
    }
    releaseFlash();
    if (ok) offset = WB_ROLLBACK_BASE(bank.slot);
    return ok;
  }
#endif
  for (uint32_t done = 0; ok && done < size; done += PAGE) {
    const uint32_t count = size - done < PAGE ? size - done : PAGE;
    ok = rawErasePage(start + done) && rawWrite(start + done, image + done, count);
    if (NRF_WDT->RUNSTATUS) mesh::nrf52_reload_watchdog();
  }
  releaseFlash();
  if (ok) offset = start;
  return ok;
}

bool OtaStoreQspiNrf52::rawErasePage(uint32_t address) {
  if (!ensureFlash() || (address & (PAGE - 1)) != 0 || address > _flash_size - PAGE) return false;
  _stage = OtaQspiStage::ERASE;
  nrf_qspi_erase_ptr_set(NRF_QSPI, address, NRF_QSPI_ERASE_LEN_4KB);
  nrf_qspi_event_clear(NRF_QSPI, NRF_QSPI_EVENT_READY);
  _memory_operation_pending = true;
  nrf_qspi_task_trigger(NRF_QSPI, NRF_QSPI_TASK_ERASESTART);
  if (!waitReady(30000)) {
    fail("QSPI erase timed out");
    return false;
  }
  // As with program, READY precedes completion of the flash's internal erase.
  _stage = OtaQspiStage::ERASE_BUSY;
  if (!waitMemoryReady(30000)) {
    if (_io_ok) fail("QSPI erase busy timed out");
    return false;
  }
  _memory_operation_pending = false;
  return true;
}

#ifdef MOTA_MANUAL_NOR
// This separate Companion store only manages sealed external slots. There
// is no local staging buffer or installation authority in this build.
uint32_t OtaStoreQspiNrf52::capacity() const { return 0; }
bool OtaStoreQspiNrf52::begin(uint32_t) { return false; }
bool OtaStoreQspiNrf52::write(uint32_t, const uint8_t*, uint32_t) { return false; }
bool OtaStoreQspiNrf52::read(uint32_t, uint8_t*, uint32_t) const { return false; }
bool OtaStoreQspiNrf52::set_meta_size(uint32_t) { return false; }
bool OtaStoreQspiNrf52::finalize() { return false; }
bool OtaStoreQspiNrf52::reopen() { return false; }
bool OtaStoreQspiNrf52::discard() { return false; }
bool OtaStoreQspiNrf52::plan_layout(bool, uint32_t, uint32_t, uint32_t, bool) { return false; }
void OtaStoreQspiNrf52::checkpoint() {}
void OtaStoreQspiNrf52::clear() {}
#else
bool OtaStoreQspiNrf52::flushPage(uint32_t page, const uint8_t *data) {
  if (!_io_ok || page >= MAX_PAGES || (uint64_t)(page + 1) * PAGE > _flash_size ||
      !rawErasePage(page * PAGE) || !rawWrite(page * PAGE, data, PAGE)) {
    if (_io_ok) fail("QSPI page write failed");
    return false;
  }
  alignas(4) uint8_t verify[PROGRAM];
  for (uint32_t off = 0; off < PAGE; off += sizeof(verify)) {
    if (!rawRead(page * PAGE + off, verify, sizeof(verify)) ||
        memcmp(verify, data + off, sizeof(verify)) != 0) {
      fail("QSPI page verify failed");
      return false;
    }
  }
  setPageKnown(page);
  return true;
}

bool OtaStoreQspiNrf52::flushMeta() {
  if (!_meta_dirty) return _io_ok;
  if (!flushPage(0, _meta_page)) return false;
  _meta_dirty = false;
  return true;
}

bool OtaStoreQspiNrf52::flushData() {
  if (_data_page_index == INVALID_PAGE || !_data_dirty) return _io_ok;
  if (!flushPage(_data_page_index, _data_page)) return false;
  _data_dirty = false;
  return true;
}

bool OtaStoreQspiNrf52::useDataPage(uint32_t page) {
  if (page == 0 || page >= MAX_PAGES) return false;
  if (_data_page_index == page) return true;
  if (!flushData()) return false;
  if (pageKnown(page)) {
    if (!rawRead(page * PAGE, _data_page, PAGE)) {
      fail("QSPI page load failed");
      return false;
    }
  } else {
    memset(_data_page, 0xFF, PAGE);
    setPageKnown(page);
  }
  _data_page_index = page;
  _data_dirty = false;
  return true;
}

uint32_t OtaStoreQspiNrf52::capacity() const {
  OtaStoreQspiNrf52 *self = const_cast<OtaStoreQspiNrf52 *>(this);
  // A read-only CLI probe must not erase the reason a fetch just failed.
  // Preserve the latched failure while still refreshing the JEDEC ID/capacity.
  const bool preserve_failure = self->_error[0] != 0;
  char saved_error[sizeof(self->_error)];
  OtaQspiStage saved_stage = self->_stage;
  uint8_t saved_status1 = self->_status1;
  bool saved_io_ok = self->_io_ok;
  if (preserve_failure) {
    strncpy(saved_error, self->_error, sizeof(saved_error));
    saved_error[sizeof(saved_error) - 1] = 0;
  }
  uint32_t result = self->ensureFlash() ? self->stagingLimit() : 0;
  self->releaseFlash();
  if (preserve_failure) {
    strncpy(self->_error, saved_error, sizeof(self->_error));
    self->_error[sizeof(self->_error) - 1] = 0;
    self->_stage = saved_stage;
    self->_status1 = saved_status1;
    self->_io_ok = saved_io_ok;
  }
  return result;
}

bool OtaStoreQspiNrf52::plan_layout(bool, uint32_t image_size, uint32_t,
                                    uint32_t payload_size, bool) {
  // This is the start of a new manifest admission attempt. Clear diagnostics
  // left by the normal empty-store reopen probe, then latch the first error
  // from this attempt until the operator reads it or starts another attempt.
  _error[0] = 0;
  _io_ok = true;
  _stage = OtaQspiStage::IDLE;
  const uint32_t app_base = mota_nrf52_app_base();
  const uint32_t app_ceiling = mota_nrf52_application_ceiling();
  if (image_size == 0 || payload_size == 0 || app_base >= app_ceiling ||
      image_size > app_ceiling - app_base) {
    fail("image exceeds nRF52 application region");
    releaseFlash();
    return false;
  }
  bool result = ensureFlash();
  releaseFlash();
  return result;
}

bool OtaStoreQspiNrf52::begin(uint32_t total_size) {
  if (!ensureFlash()) {
    releaseFlash();
    return false;
  }
  if (total_size < 13 || total_size > stagingLimit()) {
    fail("QSPI lacks space for update");
    releaseFlash();
    return false;
  }

  // Immediately invalidate an older raw container. Page zero is erased and
  // replaced with the new header at the first checkpoint/finalize.
  uint8_t zero[4] = { 0, 0, 0, 0 };
  uint8_t check[sizeof(zero)];
  if (!rawWrite(0, zero, sizeof(zero))) {
    releaseFlash();
    return false;
  }
  if (!rawRead(0, check, sizeof(check))) {
    releaseFlash();
    return false;
  }
  if (memcmp(check, zero, sizeof(zero)) != 0) {
    _stage = OtaQspiStage::INVALIDATE_VERIFY;
    char message[sizeof(_error)];
    snprintf(message, sizeof(message), "QSPI invalidation mismatch sr1=%02X", _status1);
    fail(message);
    releaseFlash();
    return false;
  }
  resetSession();
  _total = total_size;
  releaseFlash();
  return true;
}

bool OtaStoreQspiNrf52::set_meta_size(uint32_t meta_bytes) {
  if (_total < 13 || meta_bytes > PAGE) {
    _stage = OtaQspiStage::META_SIZE;
    fail("QSPI metadata exceeds first page");
    return false;
  }
  return true;
}

bool OtaStoreQspiNrf52::write(uint32_t offset, const uint8_t *data, uint32_t len) {
  if (!_io_ok) {
    releaseFlash();
    return false;
  }
  if (!data || (uint64_t)offset + len > _total) {
    _stage = OtaQspiStage::BUFFER_WRITE;
    fail(!data ? "QSPI write buffer missing" : "QSPI write outside container");
    releaseFlash();
    return false;
  }
  while (len) {
    uint32_t page = offset / PAGE;
    uint32_t in_page = offset & (PAGE - 1);
    uint32_t n = PAGE - in_page;
    if (n > len) n = len;
    if (page == 0) {
      memcpy(_meta_page + in_page, data, n);
      _meta_dirty = true;
    } else {
      if (!useDataPage(page)) {
        releaseFlash();
        return false;
      }
      memcpy(_data_page + in_page, data, n);
      _data_dirty = true;
    }
    offset += n;
    data += n;
    len -= n;
  }
  releaseFlash();
  return true;
}

bool OtaStoreQspiNrf52::read(uint32_t offset, uint8_t *buf, uint32_t len) const {
  OtaStoreQspiNrf52 *self = const_cast<OtaStoreQspiNrf52 *>(this);
  if (!_io_ok || !buf || (uint64_t)offset + len > _total) {
    self->releaseFlash();
    return false;
  }
  while (len) {
    uint32_t page = offset / PAGE;
    uint32_t in_page = offset & (PAGE - 1);
    uint32_t n = PAGE - in_page;
    if (n > len) n = len;
    if (page == 0) {
      memcpy(buf, _meta_page + in_page, n);
    } else if (page == _data_page_index) {
      memcpy(buf, _data_page + in_page, n);
    } else if (pageKnown(page)) {
      if (!self->rawRead(offset, buf, n)) {
        self->releaseFlash();
        return false;
      }
    } else {
      memset(buf, 0xFF, n);
    }
    offset += n;
    buf += n;
    len -= n;
  }
  self->releaseFlash();
  return true;
}

bool OtaStoreQspiNrf52::finalize() {
  if (!_total || !_io_ok) {
    releaseFlash();
    return false;
  }
  // Persist payload first, then the leaf-progress metadata that declares it.
  bool result = flushData() && flushMeta();
  releaseFlash();
  return result;
}

void OtaStoreQspiNrf52::checkpoint() {
  if (!_total || !_io_ok) {
    releaseFlash();
    return;
  }
  if (flushData()) flushMeta();
  releaseFlash();
}

bool OtaStoreQspiNrf52::reopen() {
  resetSession();
  if (!ensureFlash()) {
    releaseFlash();
    return false;
  }
  uint8_t header[8];
  if (!rawRead(0, header, sizeof(header)) || memcmp(header, MOTA_MAGIC, 4) != 0) {
    releaseFlash();
    return false;
  }
  uint32_t total = rd_u32le(header + 4);
  if (total < 13 || total > stagingLimit()) {
    releaseFlash();
    return false;
  }
  uint8_t trailer[5];
  if (!rawRead(total - sizeof(trailer), trailer, sizeof(trailer)) ||
      memcmp(trailer, MOTA_TRAILER, sizeof(trailer)) != 0) {
    releaseFlash();
    return false;
  }
  if (!rawRead(0, _meta_page, PAGE)) {
    fail("QSPI metadata load failed");
    releaseFlash();
    return false;
  }
  _total = total;
  uint32_t pages = (total + PAGE - 1) / PAGE;
  for (uint32_t page = 0; page < pages; page++)
    setPageKnown(page);
  releaseFlash();
  return true;
}

bool OtaStoreQspiNrf52::discard() {
  bool ok = ensureFlash();
#ifdef MOTA_BOOT_SLOTS_SUPPORTED
  // Cancel can run before begin(), including on a newly attached module.
  // Never invalidate a filesystem or an unclaimed blank chip.
  uint8_t header[4];
  ok = ok && rawSlotAreaAvailable() && rawRead(0, header, sizeof header);
  if (ok && header[0] == 0xff) {
    resetSession();
    releaseFlash();
    return true;
  }
#endif
  uint8_t zero[4] = { 0, 0, 0, 0 };
  uint8_t check[sizeof(zero)];
  if (ok) {
    ok = rawWrite(0, zero, sizeof(zero)) && rawRead(0, check, sizeof(check)) &&
         memcmp(check, zero, sizeof(zero)) == 0;
  }
  // The raw QSPI store is dedicated to OTA, and APRV has a fixed manifest
  // offset. A fresh store object has _total == 0 even when an older approved
  // container remains in flash, so invalidate both gates from flash capacity
  // rather than trusting this session's RAM state.
  if (ok && _flash_size >= 8 + MOTA_OFF_APPROVAL + sizeof(zero)) {
    const uint32_t approval = 8 + MOTA_OFF_APPROVAL;
    ok = rawWrite(approval, zero, sizeof(zero)) && rawRead(approval, check, sizeof(check)) &&
         memcmp(check, zero, sizeof(zero)) == 0;
  }
  char saved_error[sizeof(_error)];
  strncpy(saved_error, _error, sizeof(saved_error));
  saved_error[sizeof(saved_error) - 1] = 0;
  resetSession();
  if (!ok) fail(saved_error[0] ? saved_error : "QSPI container invalidation failed");
  releaseFlash();
  return ok;
}

void OtaStoreQspiNrf52::clear() { (void)discard(); }

bool OtaStoreQspiNrf52::approve_for_bootloader() {
  if (!finalize()) return false;
  const uint32_t approval = 8 + MOTA_OFF_APPROVAL;
  if (approval + sizeof(APPROVAL_YES) > _total || !rawWrite(approval, APPROVAL_YES, sizeof(APPROVAL_YES))) {
    fail("QSPI approval write failed");
    releaseFlash();
    return false;
  }
  uint8_t check[sizeof(APPROVAL_YES)];
  if (!rawRead(approval, check, sizeof(check)) || memcmp(check, APPROVAL_YES, sizeof(check)) != 0) {
    fail("QSPI approval verify failed");
    releaseFlash();
    return false;
  }
  memcpy(_meta_page + approval, APPROVAL_YES, sizeof(APPROVAL_YES));
  releaseFlash();
  return true;
}

#endif // MOTA_MANUAL_NOR

} // namespace ota
} // namespace mesh

#endif
