#pragma once

#include <zephyr/kernel.h>
#include <zephyr/devicetree.h>
#include <hal/nrf_gpio.h>
#include <hal/nrf_spi.h>
#include <Hal.h>
#include <string.h>

#if !defined(CONFIG_SOC_NRF52840) || DT_NODE_HAS_STATUS(DT_NODELABEL(spi2), okay)
#error "The SX1262 requires an exclusive nRF52840 SPI2 peripheral"
#endif

namespace mesh::sx1262 {

// Hardware pin numbers, P1.xx = 32 + xx. Preserve the board DTS GPIO hog
// boot states until the application thread takes ownership of the radio.
#if defined(CONFIG_BOARD_MESH_T096)
constexpr uint32_t CS = 5, DIO1 = 21, RESET = 16, BUSY = 19;
constexpr uint32_t SCK = 40, MISO = 14, MOSI = 11;
constexpr uint32_t VFEM = 30, CSD = 12, CTX = 41;
#elif defined(CONFIG_BOARD_MESH_RAK3401)
constexpr uint32_t CS = 26, DIO1 = 10, RESET = 4, BUSY = 9;
constexpr uint32_t SCK = 3, MISO = 29, MOSI = 30;
constexpr uint32_t RAIL = 34, CSD = 21;
#elif defined(CONFIG_BOARD_MESH_GAT562_30S)
constexpr uint32_t CS = 42, DIO1 = 47, RESET = 38, BUSY = 46;
// Use P_LORA_* pins, not the GAT's default SPI bus shared with QSPI.
constexpr uint32_t SCK = 43, MISO = 45, MOSI = 44;
constexpr uint32_t RADIO_POWER = 37;
#elif defined(CONFIG_BOARD_MESH_TOWER_V2)
constexpr uint32_t CS = 24, DIO1 = 20, RESET = 25, BUSY = 17;
constexpr uint32_t SCK = 19, MISO = 23, MOSI = 22;
constexpr uint32_t CSD = 15, CTX = 16;
#else
#error "No SX1262 mapping for this board"
#endif

inline void output(uint32_t pin, bool on) {
  nrf_gpio_pin_write(pin, on);
  nrf_gpio_cfg_output(pin);
}

inline bool preparePins() {
#if defined(CONFIG_BOARD_MESH_GAT562_30S)
  output(RADIO_POWER, true);
  k_msleep(10);
#elif defined(CONFIG_BOARD_MESH_TOWER_V2)
  output(CTX, false);
  output(CSD, true);
  k_msleep(1);
#else
  output(CSD, false);
#if defined(CONFIG_BOARD_MESH_T096)
  output(VFEM, true);
  output(CTX, false);
#else
  // P0.09 and P0.10 must already be GPIOs. Never rewrite UICR to probe.
  if (NRF_UICR->NFCPINS & UICR_NFCPINS_PROTECT_Msk) return false;
  output(RAIL, true);  // shared 3V3_S rail, leave powered even on failure
#endif
#endif
  output(CS, true);
  output(RESET, true);
  nrf_gpio_cfg_input(DIO1, NRF_GPIO_PIN_NOPULL);
  nrf_gpio_cfg_input(BUSY, NRF_GPIO_PIN_NOPULL);
  k_msleep(5);
  return true;
}

inline void enableFrontEnd(bool tx, bool lna = true) {
#if defined(CONFIG_BOARD_MESH_T096)
  // Match T096 LoRaFEMControl. There is no TX bypass. Only enhanced RX
  // drives CTX low while the front end is powered.
  nrf_gpio_pin_write(CTX, tx || !lna);
#elif defined(CONFIG_BOARD_MESH_TOWER_V2)
  (void)lna;
  nrf_gpio_pin_write(CTX, tx);
#elif defined(CONFIG_BOARD_MESH_GAT562_30S)
  // The SX1262 drives the RF switch via DIO2. Keep the supply on.
  (void)tx;
  (void)lna;
#else
  // RAK13302 ties CSD+CPS to IO3. SX1262 DIO2 owns the TX switch.
  (void) tx;
  (void) lna;
#endif
#if !defined(CONFIG_BOARD_MESH_GAT562_30S)
  nrf_gpio_pin_set(CSD);
#endif
}

inline void disableFrontEnd() {
  // Disable the PA before changing direction or removing its supply.
  // The RAK's IO2 supply also powers other peripherals and must stay on.
#if defined(CONFIG_BOARD_MESH_GAT562_30S)
  nrf_gpio_pin_clear(RADIO_POWER);
#else
  nrf_gpio_pin_clear(CSD);
#endif
#if defined(CONFIG_BOARD_MESH_TOWER_V2)
  nrf_gpio_pin_clear(CTX);
#elif defined(CONFIG_BOARD_MESH_T096)
  nrf_gpio_pin_clear(CTX);
  nrf_gpio_pin_clear(VFEM);
#endif
}

// A single application thread drives this interface. The SX1262 latches
// DIO1 until the corresponding IRQ has been acknowledged in recvRaw() or
// onSendFinished(), so the driver never calls SPI from a GPIO interrupt.
class Nrf52Hal final : public RadioLibHal {
  bool busy = false;
  uint32_t busySince = 0;

 public:
  bool fault = false;

  Nrf52Hal() : RadioLibHal(0, 1, 0, 1, 1, 2) {}
  void init() override { spiBegin(); }
  void term() override { spiEnd(); }
  void pinMode(uint32_t pin, uint32_t mode) override {
    if (pin == RADIOLIB_NC) return;
    if (mode == GpioModeOutput) nrf_gpio_cfg_output(pin);
    else nrf_gpio_cfg_input(pin, NRF_GPIO_PIN_NOPULL);
  }
  void digitalWrite(uint32_t pin, uint32_t value) override {
    if (pin != RADIOLIB_NC) nrf_gpio_pin_write(pin, value);
  }
  uint32_t digitalRead(uint32_t pin) override {
    const bool high = pin != RADIOLIB_NC && nrf_gpio_pin_read(pin);
    if (pin != BUSY) return high;
    // RadioLib's launchMode() waits for the PA ramp without a deadline.
    // Latch a fault instead of hanging the application on a lost module.
    if (high && !busy) busySince = millis();
    busy = high;
    if (busy && millis() - busySince >= 1000) fault = true;
    return high && !fault;
  }
  void attachInterrupt(uint32_t, void (*)(void), uint32_t) override {}
  void detachInterrupt(uint32_t) override {}
  void delay(RadioLibTime_t ms) override { k_msleep(ms); }
  void delayMicroseconds(RadioLibTime_t us) override { k_busy_wait(us); }
  RadioLibTime_t millis() override { return k_uptime_get_32(); }
  RadioLibTime_t micros() override { return k_ticks_to_us_floor64(k_uptime_ticks()); }
  void yield() override { k_yield(); }
  long pulseIn(uint32_t, uint32_t, RadioLibTime_t) override { return 0; }

  void spiBegin() override {
    // Use SPI (not SPIM EasyDMA) so one-byte commands do not need the
    // nRF52 single-byte DMA workaround. No IRQ, PPI or TIMER reservation.
    nrf_spi_disable(NRF_SPI2);
    nrf_spi_int_disable(NRF_SPI2, NRF_SPI_ALL_INTS_MASK);
    output(SCK, false);
    output(MOSI, false);
    nrf_gpio_cfg_input(MISO, NRF_GPIO_PIN_NOPULL);
    nrf_spi_pins_set(NRF_SPI2, SCK, MOSI, MISO);
    nrf_spi_configure(NRF_SPI2, NRF_SPI_MODE_0, NRF_SPI_BIT_ORDER_MSB_FIRST);
    nrf_spi_frequency_set(NRF_SPI2, NRF_SPI_FREQ_8M);
    nrf_spi_enable(NRF_SPI2);
    fault = false;
    busy = false;
  }
  void spiBeginTransaction() override {}
  void spiTransfer(uint8_t* out, size_t len, uint8_t* in) override {
    if (fault) {
      memset(in, 0, len);
      return;
    }
    const uint32_t start = k_uptime_get_32();
    for (size_t i = 0; i < len; ++i) {
      nrf_spi_event_clear(NRF_SPI2, NRF_SPI_EVENT_READY);
      nrf_spi_txd_set(NRF_SPI2, out[i]);
      while (!nrf_spi_event_check(NRF_SPI2, NRF_SPI_EVENT_READY)) {
        if (k_uptime_get_32() - start >= 20) {
          fault = true;
          memset(in + i, 0, len - i);
          return;
        }
      }
      in[i] = nrf_spi_rxd_get(NRF_SPI2);
    }
  }
  void spiEndTransaction() override {}
  void spiEnd() override { nrf_spi_disable(NRF_SPI2); }
};

}  // namespace mesh::sx1262
