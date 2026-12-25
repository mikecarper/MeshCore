#pragma once

#include <cassert>
#include <cstdint>
#include <cstring>

#define DT_NODE_HAS_STATUS(node, status) 0
constexpr int NRF_GPIO_PIN_NOPULL = 0;
constexpr int NRF_SPI2 = 2, NRF_SPI_ALL_INTS_MASK = 1, NRF_SPI_MODE_0 = 0;
constexpr int NRF_SPI_BIT_ORDER_MSB_FIRST = 0, NRF_SPI_FREQ_8M = 8, NRF_SPI_EVENT_READY = 1;
constexpr unsigned UICR_NFCPINS_PROTECT_Msk = 1;
struct Uicr { unsigned NFCPINS; };
inline Uicr uicr;
inline Uicr* NRF_UICR = &uicr;

namespace fake {
#ifdef CONFIG_BOARD_MESH_T096
constexpr int cs = 5, dio = 21, busy = 19, csd = 12;
#elif defined(CONFIG_BOARD_MESH_TOWER_V2)
constexpr int cs = 24, dio = 20, busy = 17, csd = 15;
#elif defined(CONFIG_BOARD_MESH_GAT562_30S)
constexpr int cs = 42, dio = 47, busy = 46, csd = 37;
#else
constexpr int cs = 26, dio = 10, busy = 9, csd = 21;
#endif
inline bool pins[48];
inline uint32_t clock;
inline bool spiEnabled, stalled, stuckAfterTX;
inline unsigned txCount, rxCount, dutyCount;
inline uint8_t paDuty, paHp, paValue, dio2;
inline uint8_t regs[65536], bytes[270], fifo[256], result, length;
inline unsigned index;
inline uint16_t irq, dioMask;
inline void signal(uint16_t flags) {
  irq = flags;
  pins[dio] = (irq & dioMask) != 0;
}
inline void finish() {
  switch (bytes[0]) {
    case 0x02: signal(irq & ~((bytes[1] << 8) | bytes[2])); break;
    case 0x08: dioMask = (bytes[3] << 8) | bytes[4]; break;
    case 0x0E: length = index - 2; break;
    case 0x8E: paValue = bytes[1]; break;
    case 0x95: paDuty = bytes[1]; paHp = bytes[2]; break;
    case 0x9D: dio2 = bytes[1]; break;
    case 0x82: ++rxCount; break;
    case 0x94: ++dutyCount; break;
    case 0x83:
      assert(pins[csd]);
#ifdef CONFIG_BOARD_MESH_T096
      assert(pins[41] && pins[30]);
#elif defined(CONFIG_BOARD_MESH_TOWER_V2)
      assert(pins[16]);
#endif
      ++txCount;
      pins[busy] = stuckAfterTX;
      break;
  }
}
inline uint8_t exchange(uint8_t value) {
  assert(!pins[cs] && index < sizeof(bytes));
  const unsigned pos = index++;
  bytes[pos] = value;
  if (pos < 2) return 0x24;
  const uint16_t addr = (bytes[1] << 8) | bytes[2];
  switch (bytes[0]) {
    case 0x0D: if (pos >= 3) regs[addr + pos - 3] = value; break;
    case 0x1D: if (pos >= 4) return regs[addr + pos - 4]; break;
    case 0x0E: fifo[uint8_t(bytes[1] + pos - 2)] = value; break;
    case 0x1E: if (pos >= 3) return fifo[uint8_t(bytes[1] + pos - 3)]; break;
    case 0x11: return 1;  // LoRa
    case 0x12: return pos == 2 ? irq >> 8 : irq & 0xff;
    case 0x13: return pos == 2 ? length : 0;
    case 0x14: return pos == 3 ? uint8_t(-8) : 156;  // -2 dB, -78 dBm
    case 0x17: return 0;
  }
  return 0x24;
}
}  // namespace fake

inline uint32_t k_uptime_get_32() { return fake::clock; }
inline uint32_t k_uptime_ticks() { return fake::clock; }
inline uint32_t k_ticks_to_us_floor64(uint32_t n) { return n * 1000; }
inline void k_msleep(uint32_t n) { fake::clock += n; }
inline void k_yield() { ++fake::clock; }
inline void nrf_gpio_pin_write(uint32_t pin, bool value) {
  if (pin == fake::cs) {
    if (!value) fake::index = 0;
    else if (!fake::pins[pin] && fake::index) fake::finish();
  }
  fake::pins[pin] = value;
}
inline bool nrf_gpio_pin_read(uint32_t pin) { return fake::pins[pin]; }
inline void nrf_gpio_cfg_output(uint32_t) {}
inline void nrf_gpio_cfg_input(uint32_t, uint32_t) {}
inline void nrf_spi_disable(int) { fake::spiEnabled = false; }
inline void nrf_spi_enable(int) { fake::spiEnabled = true; }
inline void nrf_spi_int_disable(int, int) {}
inline void nrf_spi_pins_set(int, unsigned sck, unsigned mosi, unsigned miso) {
#ifdef CONFIG_BOARD_MESH_T096
  assert(sck == 40 && mosi == 11 && miso == 14);
#elif defined(CONFIG_BOARD_MESH_TOWER_V2)
  assert(sck == 19 && mosi == 22 && miso == 23);
#elif defined(CONFIG_BOARD_MESH_GAT562_30S)
  assert(sck == 43 && mosi == 44 && miso == 45);
#else
  assert(sck == 3 && mosi == 30 && miso == 29);
#endif
}
inline void nrf_spi_configure(int, int, int) {}
inline void nrf_spi_frequency_set(int, int) {}
inline void nrf_spi_event_clear(int, int) {}
inline void nrf_spi_txd_set(int, uint8_t value) {
  assert(fake::spiEnabled);
  fake::result = fake::exchange(value);
}
inline bool nrf_spi_event_check(int, int) {
  if (fake::stalled) ++fake::clock;
  return !fake::stalled;
}
inline uint8_t nrf_spi_rxd_get(int) { return fake::result; }

#include "FakeAdc.h"
