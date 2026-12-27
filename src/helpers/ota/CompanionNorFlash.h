#pragma once

#include <Arduino.h>
#include <helpers/CompanionReaderConfig.h>
#include <helpers/nrf52/QspiFlashWake.h>
#include <helpers/nrf52/WatchdogReload.h>
#include <hal/nrf_gpio.h>
#include <hal/nrf_qspi.h>
#include "OtaT1000SlotLayout.h"
#if MESH_READER_NOR
#include "OtaT1000BookLayout.h"
#endif

namespace mesh { namespace ota { namespace nor {

#if MESH_READER_NOR_2M
constexpr uint32_t capacity = 2u << 20;
#if defined(THINKNODE_M6)
constexpr uint32_t jedec = 0xC22815; // MX25R1635F
#else
constexpr uint32_t jedec = 0x856015; // P25Q16H
#endif
const nrf_qspi_pins_t pins = {
  g_ADigitalPinMap[PIN_QSPI_SCK], g_ADigitalPinMap[PIN_QSPI_CS],
  g_ADigitalPinMap[PIN_QSPI_IO0], g_ADigitalPinMap[PIN_QSPI_IO1],
  g_ADigitalPinMap[PIN_QSPI_IO2], g_ADigitalPinMap[PIN_QSPI_IO3]
};
#else
constexpr uint32_t capacity = t1000_slots::capacity;
constexpr uint32_t jedec = t1000_slots::jedec;
#if defined(MESH_TRACKER_X1)
constexpr uint32_t powerPin = 15; // X1 P0.15, active high
#else
constexpr uint32_t powerPin = 45; // T1000-E P1.13, active high
#endif
const nrf_qspi_pins_t pins = {19, 20, 21, 22, 23, 32};
#endif

// Leave the chip in single-line SPI mode, including during probing.
class Flash {
  bool active = false;
  bool idle = false;
  alignas(4) uint8_t page[256];

  bool waitEvent(uint32_t timeout) {
    const uint32_t start = millis();
    while (!nrf_qspi_event_check(NRF_QSPI, NRF_QSPI_EVENT_READY)) {
      if (millis() - start >= timeout) return false;
      if (millis() != start) delay(1);
    }
    nrf_qspi_event_clear(NRF_QSPI, NRF_QSPI_EVENT_READY);
    return true;
  }
  bool instruction(uint8_t cmd, nrf_qspi_cinstr_len_t length, uint8_t* out) {
    nrf_qspi_cinstr_conf_t conf{};
    conf.opcode = cmd; conf.length = length;
    conf.io2_level = conf.io3_level = true;
    nrf_qspi_event_clear(NRF_QSPI, NRF_QSPI_EVENT_READY);
    nrf_qspi_cinstr_transfer_start(NRF_QSPI, &conf);
    if (!waitEvent(100)) return false;
    if (out) nrf_qspi_cinstrdata_get(NRF_QSPI, length, out);
    return true;
  }
  bool waitIdle(uint32_t timeout) {
    const uint32_t start = millis();
    uint8_t status;
    do {
      if (!instruction(0x05, NRF_QSPI_CINSTR_LEN_2B, &status)) return false;
      if (!(status & 1)) { idle = true; return true; }
      delay(1);
    } while (millis() - start < timeout);
    return false;
  }
  bool run(nrf_qspi_task_t task, uint32_t timeout) {
    nrf_qspi_event_clear(NRF_QSPI, NRF_QSPI_EVENT_READY);
    nrf_qspi_task_trigger(NRF_QSPI, task);
    return waitEvent(timeout);
  }
public:
  bool open() {
    if (NRF_QSPI->ENABLE) return false;
    idle = false;
#if defined(THINKNODE_M6)
    digitalWrite(QSPI_FLASH_EN, HIGH);
    delay(3);
#elif defined(MOTA_T1000_MANUAL_SLOTS) || defined(MESH_TRACKER_X1)
    nrf_gpio_pin_set(powerPin);
    nrf_gpio_cfg_output(powerPin);
    delay(3);
#endif
    mesh::nrf52::wakeQspiFlashBeforeActivate(pins);
    const uint32_t pads[] = {pins.sck_pin, pins.csn_pin, pins.io0_pin, pins.io1_pin, pins.io2_pin, pins.io3_pin};
    for (uint32_t pin : pads) {
      nrf_gpio_cfg(pin, NRF_GPIO_PIN_DIR_INPUT, NRF_GPIO_PIN_INPUT_DISCONNECT,
                   NRF_GPIO_PIN_NOPULL, NRF_GPIO_PIN_H0H1, NRF_GPIO_PIN_NOSENSE);
    }
    nrf_qspi_pins_set(NRF_QSPI, &pins);
    nrf_qspi_prot_conf_t prot{};
    prot.readoc = NRF_QSPI_READOC_FASTREAD; prot.writeoc = NRF_QSPI_WRITEOC_PP;
    prot.addrmode = NRF_QSPI_ADDRMODE_24BIT;
    nrf_qspi_ifconfig0_set(NRF_QSPI, &prot);
    nrf_qspi_phy_conf_t phy{};
    phy.sck_delay = 5; phy.spi_mode = NRF_QSPI_MODE_0; phy.sck_freq = NRF_QSPI_FREQ_32MDIV4;
    nrf_qspi_ifconfig1_set(NRF_QSPI, &phy);
    nrf_qspi_enable(NRF_QSPI);
    active = true;
    return run(NRF_QSPI_TASK_ACTIVATE, 3000) && waitIdle(3000) && identified();
  }
  ~Flash() { close(); }
  bool isOpen() const { return active; }
  void close() {
    if (!active) return;
    active = false;
#if defined(SENSECAP_SOLAR_P1)
    if (idle) {
      instruction(0xB9, NRF_QSPI_CINSTR_LEN_1B, nullptr);
      delayMicroseconds(50);
    }
#endif
    nrf_gpio_pin_set(pins.csn_pin);
    nrf_gpio_cfg_output(pins.csn_pin);
    nrf_qspi_task_trigger(NRF_QSPI, NRF_QSPI_TASK_DEACTIVATE);
    nrf_qspi_disable(NRF_QSPI);
    const uint8_t nc = NRF_QSPI_PIN_NOT_CONNECTED;
    const nrf_qspi_pins_t disconnected = {nc, nc, nc, nc, nc, nc};
    nrf_qspi_pins_set(NRF_QSPI, &disconnected);
    const uint32_t pads[] = {pins.sck_pin, pins.io0_pin, pins.io1_pin, pins.io2_pin, pins.io3_pin};
    for (uint32_t p : pads) nrf_gpio_cfg_default(p);
    // An interrupted/busy program must retain power and a high CS until done.
    if (idle) {
#if defined(THINKNODE_M6)
      digitalWrite(QSPI_FLASH_EN, LOW);
#elif defined(MOTA_T1000_MANUAL_SLOTS) || defined(MESH_TRACKER_X1)
      nrf_gpio_pin_clear(powerPin);
#endif
      nrf_gpio_cfg_default(pins.csn_pin);
    }
  }
  bool identified() {
    uint8_t id[3];
    return instruction(0x9f, NRF_QSPI_CINSTR_LEN_4B, id) &&
           (((uint32_t(id[0]) << 16) | (uint32_t(id[1]) << 8) | id[2]) == jedec);
  }
  bool read(uint32_t p, uint8_t* out, uint32_t n) {
    if (!n || p >= capacity || n > capacity - p) return false;
    while (n) {
      const uint32_t skip = p & 3u;
      const uint32_t len = n > sizeof(page) - skip ? sizeof(page) - skip : n;
      nrf_qspi_read_buffer_set(NRF_QSPI, page, (skip + len + 3) & ~3u, p - skip);
      if (!run(NRF_QSPI_TASK_READSTART, 200)) return false;
      memcpy(out, page + skip, len);
      n -= len; p += len; out += len;
    }
    if (NRF_WDT->RUNSTATUS) mesh::nrf52_reload_watchdog();
    return true;
  }
  bool program(uint32_t p, const uint8_t* data, uint32_t n) {
    if (p % 4 || !n || n > 256 - p % 256 || p >= capacity) return false;
    const uint32_t padded = (n + 3) & ~3u;
    memset(page, 0xff, padded);
    memcpy(page, data, n);
    nrf_qspi_write_buffer_set(NRF_QSPI, page, padded, p);
    idle = false;
    return run(NRF_QSPI_TASK_WRITESTART, 1000) && waitIdle(1000);
  }
#if defined(MOTA_T1000_MANUAL_SLOTS)
  bool erase(uint32_t p) {
    if (p < t1000_slots::first || p >= capacity || p % 4096) return false;
    return eraseSector(p);
  }
#endif
#if MESH_READER_NOR
  bool eraseBook(const book_nor::Region& region, uint32_t block) {
    uint32_t p;
    return region.address(block, 0, 4096, p) && eraseSector(p);
  }
#endif
#if defined(MESH_TRACKER_X1) || defined(T1000_E)
  bool eraseVolume(uint32_t p) {
    return p < capacity && !(p % 4096u) && eraseSector(p);
  }
#endif
private:
  bool eraseSector(uint32_t p) {
    nrf_qspi_erase_ptr_set(NRF_QSPI, p, NRF_QSPI_ERASE_LEN_4KB);
    idle = false;
    return run(NRF_QSPI_TASK_ERASESTART, 3000) && waitIdle(3000);
  }
};

} } }
