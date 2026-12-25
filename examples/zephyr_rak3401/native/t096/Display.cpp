#include "Peripherals.h"
#include <MyMesh.h>
#include <hal/nrf_gpio.h>
#include <hal/nrf_spi.h>
#include <zephyr/kernel.h>
#include <glcdfont.c>

#if DT_NODE_HAS_STATUS(DT_NODELABEL(spi0), okay) || DT_NODE_HAS_STATUS(DT_NODELABEL(i2c0), okay)
#error "The T096 TFT needs exclusive SPI0"
#endif

namespace {
constexpr unsigned rail = 26, backlight = 44, cs = 22, dc = 15;
constexpr unsigned reset = 13, sck = 20, mosi = 17, button = 42;
enum class State { Off, Reset, Release, Wake, Enable, Draw, Ready, Fault };
State state = State::Off;
uint32_t next, until, frames;
bool request = true, off;
bool fault;
unsigned line;
char rows[5][14];

void output(unsigned pin, bool level) {
  nrf_gpio_pin_write(pin, level);
  nrf_gpio_cfg_output(pin);
}

void transfer(bool data, const uint8_t *bytes, size_t count) {
  if (fault) return;
  const uint32_t start = millis();
  nrf_gpio_pin_write(dc, data);
  nrf_gpio_pin_clear(cs);
  while (count--) {
    nrf_spi_event_clear(NRF_SPI0, NRF_SPI_EVENT_READY);
    nrf_spi_txd_set(NRF_SPI0, *bytes++);
    while (!nrf_spi_event_check(NRF_SPI0, NRF_SPI_EVENT_READY)) {
      if (millis() - start > 5) {
        fault = true;
        nrf_gpio_pin_set(cs);
        return;
      }
    }
    (void)nrf_spi_rxd_get(NRF_SPI0);
  }
  nrf_gpio_pin_set(cs);
}

void command(uint8_t cmd, std::initializer_list<uint8_t> bytes = {}) {
  transfer(false, &cmd, 1);
  if (bytes.size()) transfer(true, bytes.begin(), bytes.size());
}

void stop() {
  nrf_gpio_pin_set(backlight);
  command(0x28);
  command(0x10);
  nrf_spi_disable(NRF_SPI0);
  for (unsigned pin : {sck, mosi, cs, dc, reset}) nrf_gpio_cfg_default(pin);
  nativeRail(false, false);
  state = fault ? State::Fault : State::Off;
}

// Write only one scanline per loop so the LoRa FIFO keeps being serviced.
// Landscape ST7735 mini panel, physical row offset 24 on the T096.
void draw() {
  const unsigned row = line / 16;
  const uint16_t foreground = row ? 0xffff : 0x07df;
  uint8_t pixels[320] = {};
  for (int col = 0; col < 13 && rows[row][col]; ++col) {
    unsigned ch = static_cast<uint8_t>(rows[row][col]);
    if (ch < 32 || ch >= 127) ch = '?';
    for (int x = 0; x < 5; ++x) {
      if (!(font[ch * 5 + x] & (1U << ((line % 16) / 2)))) continue;
      unsigned pos = 4 + 24 * col + 4 * x;
      pixels[pos] = pixels[pos + 2] = foreground >> 8;
      pixels[pos + 1] = pixels[pos + 3] = uint8_t(foreground);
    }
  }
  const uint8_t y = 24 + line;
  command(0x2a, {0, 0, 0, 159});
  command(0x2b, {0, y, 0, y});
  command(0x2c);
  transfer(true, pixels, sizeof(pixels));
}
}

// GPS and display share Vext. Sleeping either device must leave the other up.
void nativeRail(bool gps, bool on) {
  static unsigned owners;
  const unsigned mask = gps ? 1 : 2;
  owners = on ? (owners | mask) : (owners & ~mask);
  output(rail, owners != 0);
}

void nativeDisplayService(MyMesh& mesh, bool bluetooth) {
  const uint32_t now = millis();
  static bool pressed;
  static bool initialized;
  if (!initialized) {
    nrf_gpio_cfg_input(button, NRF_GPIO_PIN_PULLUP);
    initialized = true;
  }
  const bool down = !nrf_gpio_pin_read(button);
  if (down && !pressed) request = true;
  pressed = down;
  if (request) {
    request = false;
    until = now + 15000;
    if (state == State::Off || state == State::Fault) {
      fault = false;
      output(backlight, true);
      nativeRail(false, true);
      output(reset, false);
      output(dc, false);
      output(cs, true);
      output(sck, false);
      output(mosi, false);
      nrf_spi_pins_set(NRF_SPI0, sck, mosi, 0xffffffff);
      nrf_spi_configure(NRF_SPI0, NRF_SPI_MODE_0, NRF_SPI_BIT_ORDER_MSB_FIRST);
      nrf_spi_frequency_set(NRF_SPI0, NRF_SPI_FREQ_8M);
      nrf_spi_enable(NRF_SPI0);
      state = State::Reset;
      next = now + 12;
    }
  }
  if (state == State::Off || state == State::Fault) return;
  if (fault || off || int32_t(now - until) >= 0) {
    off = false;
    stop();
    return;
  }
  if (int32_t(now - next) < 0) return;
  switch (state) {
    case State::Reset:
      nrf_gpio_pin_set(reset);
      state = State::Release;
      next = now + 120;
      break;
    case State::Release:
      command(0x11);
      state = State::Wake;
      next = now + 120;
      break;
    case State::Wake:
      command(0xb1, {1, 0x2c, 0x2d});
      command(0xb4, {7});
      command(0x3a, {5});
      command(0x36, {0xa8});
      command(0x21);
      command(0x13);
      command(0x29);
      state = State::Enable;
      next = now + 100;
      break;
    case State::Enable:
    case State::Ready: {
      const auto& prefs = *mesh.getNodePrefs();
      snprintf(rows[0], sizeof(rows[0]), "%.13s", mesh.getNodeName());
      snprintf(rows[1], sizeof(rows[1]), "%lu kHz", (unsigned long)(prefs.freq * 1000 + 0.5f));
      snprintf(rows[2], sizeof(rows[2]), "RX %lu", (unsigned long)radio_driver.getPacketsRecv());
      snprintf(rows[3], sizeof(rows[3]), "BLE %s", bluetooth ? "linked" : "idle");
      snprintf(rows[4], sizeof(rows[4]), "GPS %s", !sensors.isGpsPowered() ? "off" :
               sensors.getLocationProvider()->isValid() ? "fix" : "search");
      line = 0;
      state = State::Draw;
      break;
    }
    case State::Draw:
      draw();
      if (++line == 80 && !fault) {
        nrf_gpio_pin_clear(backlight);
        ++frames;
        next = now + 1250;
        state = State::Ready;
      }
      break;
    default: break;
  }
}

bool nativePeripheralCommand(const char* command, char* reply, size_t capacity) {
  if (!strcmp(command, "get gps.diag")) {
    sensors.getLocationProvider()->formatDiagnostics(reply, capacity);
  } else if (!strcmp(command, "get gps.status")) {
    snprintf(reply, capacity, "uart=%u en=%u rail=%u pin=%u bytes=%lu fix=%u sats=%ld",
             sensors.isGpsPowered(), unsigned(!nrf_gpio_pin_out_read(6)),
             unsigned(nrf_gpio_pin_out_read(rail)), unsigned(NRF_UARTE1->PSEL.RXD),
             (unsigned long)nativeGpsBytes(), sensors.getLocationProvider()->isValid(),
             sensors.getLocationProvider()->satellitesCount());
  } else if (!strcmp(command, "get display.status")) {
    snprintf(reply, capacity, "ST7735 %s frames=%lu gps_bytes=%lu",
             fault ? "fault" : state == State::Off ? "off" : "on",
             (unsigned long)frames, (unsigned long)nativeGpsBytes());
  } else if (!strcmp(command, "display wake")) {
    request = true;
    off = false;
    snprintf(reply, capacity, "OK");
  } else if (!strcmp(command, "display sleep")) {
    off = state != State::Off && state != State::Fault;
    request = false;
    snprintf(reply, capacity, "OK");
  } else return false;
  return true;
}
