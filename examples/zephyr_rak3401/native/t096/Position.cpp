#include "Peripherals.h"
#include <target.h>
#include <helpers/sensors/MicroNMEALocationProvider.h>
#include <zephyr/drivers/uart.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/ring_buffer.h>
#include <hal/nrf_gpio.h>

namespace {
constexpr unsigned enablePin = 6, resetPin = 46;
const device *const port = DEVICE_DT_GET(DT_NODELABEL(uart1));
RING_BUF_DECLARE(input, 2048);
atomic_t bytes;

// UART1 has no flow control. Keep an EasyDMA buffer queued while the
// controller is handling Bluetooth events. Only parse on the main thread.
uint8_t dma[2][96];
atomic_t receiving;
unsigned nextBuffer;
void receive(const device *dev, uart_event *event, void *) {
  switch (event->type) {
    case UART_RX_BUF_REQUEST:
      if (!uart_rx_buf_rsp(dev, dma[nextBuffer], sizeof(dma[0]))) nextBuffer ^= 1;
      break;
    case UART_RX_RDY: {
      const auto& rx = event->data.rx;
      ring_buf_put(&input, rx.buf + rx.offset, rx.len);
      atomic_add(&bytes, rx.len);
      break;
    }
    case UART_RX_DISABLED:
      atomic_clear(&receiving);
      break;
    default: break;
  }
}

void serviceReceive() {
  if (!atomic_cas(&receiving, 0, 1)) return;
  ring_buf_reset(&input);
  nextBuffer = 1;
  if (uart_rx_enable(port, dma[0], sizeof(dma[0]), SYS_FOREVER_US)) atomic_clear(&receiving);
}

class Gnss final : public GpsDriver {
  bool running = false;
 public:
  bool ready() const { return device_is_ready(port); }
  bool detect(uint32_t) override { return ready(); }
  void begin() override {
    if (running || !ready() || uart_callback_set(port, receive, nullptr)) return;
    nrf_gpio_pin_set(resetPin);
    nrf_gpio_cfg_output(resetPin);
    nativeRail(true, true);
    nrf_gpio_pin_clear(enablePin);
    nrf_gpio_cfg_output(enablePin);
    serviceReceive();
    running = true;
  }
  void reset() override {
    if (!running) return;
    nrf_gpio_pin_clear(resetPin);
    k_msleep(10);
    nrf_gpio_pin_set(resetPin);
  }
  void stop() override {
    if (!running) return;
    uart_rx_disable(port);
    nrf_gpio_pin_set(enablePin);
    nrf_gpio_cfg_default(resetPin);
    nativeRail(true, false);
    running = false;
  }
  bool isActive() const override { return running; }
  int available() override { return ring_buf_size_get(&input); }
  int read() override {
    uint8_t value;
    return ring_buf_get(&input, &value, 1) ? value : -1;
  }
} driver;

class Position final : public SensorManager {
  MicroNMEALocationProvider location{driver, &rtc_clock};
  uint32_t next = 0;
  bool telemetryGpsDetected() const override { return driver.ready(); }
  bool telemetryGpsActive() const override { return driver.isActive(); }
  void telemetryGpsStart() override { location.begin(); location.reset(); }
  void telemetryGpsStop() override { location.stop(); }
 public:
  LocationProvider* getLocationProvider() override { return &location; }
  bool isGPSDetected() const override { return driver.ready(); }
  bool gpsUsesSerialUart(uint8_t index) const override { return index == 1; }
  int getNumSettings() const override { return 1; }
  const char* getSettingName(int i) const override { return !i ? "gps" : nullptr; }
  const char* getSettingValue(int i) const override {
    return !i ? (isGpsTelemetryUserEnabled() ? "1" : "0") : nullptr;
  }
  bool setSettingValue(const char* name, const char* value) override {
    if (strcmp(name, "gps")) return SensorManager::setSettingValue(name, value);
    if (strcmp(value, "1") && strcmp(value, "0")) return false;
    setGpsTelemetryUserEnabled(value[0] == '1');
    return true;
  }
  bool querySensors(uint8_t permissions, CayenneLPP& telemetry) override {
    return queryGpsTelemetry(permissions, telemetry);
  }
  void loop() override {
    const uint32_t now = millis();
    loopGpsTelemetry(now);
    const bool saving = isGpsTelemetryUserEnabled() && gpsUsesPowerSaving();
    if (location.getGPSPowerSaving() != saving) {
      location.setGPSPowerSaving(saving);
      if (saving) location.setNextSleep();
      else if (isGpsTelemetryUserEnabled() && !driver.isActive()) telemetryGpsStart();
    }
    if (saving && !gpsTelemetryReceiverRequired(now)) {
      if (driver.isActive() && location.getNextGPSOff() &&
          int32_t(now - location.getNextGPSOff()) >= 0) {
        location.stop();
        location.setNextWake();
      } else if (!driver.isActive() && int32_t(now - location.getNextGPSOn()) >= 0) {
        telemetryGpsStart();
        location.syncTimeForPowerSavingCycle();
        location.setNextSleep();
      }
    }
    if (!driver.isActive()) return;
    serviceReceive();
    location.loop();
    if (int32_t(now - next) < 0) return;
    next = now + 1000;
    if (location.isValid() && getGpsMode() != mesh::gps::Clock) {
      const float lat = location.getLatitude() / 1e6f, lon = location.getLongitude() / 1e6f;
      const float altitude = location.getAltitude() / 1000.0f;
      if (isGpsTelemetryUserEnabled()) {
        node_lat = lat;
        node_lon = lon;
        node_altitude = altitude;
      }
      processGpsTelemetryFix(lat, lon, altitude, now);
    }
  }
} position;
}
SensorManager& sensors = position;
uint32_t nativeGpsBytes() { return atomic_get(&bytes); }
