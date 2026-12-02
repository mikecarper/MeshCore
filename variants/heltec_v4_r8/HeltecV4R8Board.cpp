#include "HeltecV4R8Board.h"
#include <helpers/ESP32GpioHold.h>

#if MESHCORE_HEADLESS_KISS_COMPAT
  #include "HeadlessKissPins.h"
  extern const char meshcore_capability_modem_headless_heltec_r8[] =
      "meshcore.capability.modem.headless.heltec_r8.v1";
#endif

// Expansion Kit V2 control-pin notes (kept here beside the shared-reset
// sequencing): display/touch I2C is SDA 17 / SCL 18; GPIO 21 is the shared
// LCD_RESET / TP_RESET line; GPIO 44 drives the active-high backlight. The
// optional R13 touch interrupt lands on GPIO 43, which is also ESP32-S3 U0TXD,
// so production builds deliberately poll touch and do not define PIN_TOUCH_INT.

void HeltecV4R8Board::begin() {
  ESP32Board::begin();

#if MESHCORE_HEADLESS_KISS_COMPAT
  const volatile char* capability = meshcore_capability_modem_headless_heltec_r8;
  (void)*capability;
  parkHeltecR8KissDisplayPins();
#endif

  periph_power.begin();
  periph_power.claim();  // R8 VEXT also feeds the LoRa antenna boost rail.

#ifdef ENABLE_FEM_RXPS_GATE
  fem_rxps_gate.begin();
#endif
  loRaFEMControl.init();

#ifdef PIN_TOUCH_RST
  pinMode(PIN_TOUCH_RST, OUTPUT);
  digitalWrite(PIN_TOUCH_RST, HIGH);
  delay(10);
  digitalWrite(PIN_TOUCH_RST, LOW);
  delay(100);
  digitalWrite(PIN_TOUCH_RST, HIGH);
#endif

  esp_reset_reason_t reason = esp_reset_reason();
  if (reason == ESP_RST_DEEPSLEEP) {
    long wakeup_source = esp_sleep_get_ext1_wakeup_status();
    if (wakeup_source & (1 << P_LORA_DIO_1)) {
      startup_reason = BD_STARTUP_RX_PACKET;
    }

    mesh::esp32::releaseRtcGpioIfSupported((gpio_num_t)P_LORA_NSS);
    mesh::esp32::deinitRtcGpioIfSupported((gpio_num_t)P_LORA_DIO_1);
  }
}

void HeltecV4R8Board::onBeforeTransmit(void) {
  if (mesh::leds::enabled()) digitalWrite(P_LORA_TX_LED, HIGH);
  loRaFEMControl.setTxModeEnable();
}

#ifdef ENABLE_FEM_RXPS_GATE
void HeltecV4R8Board::onBeforeLightSleep() {
  fem_rxps_gate.beforeSleep(loRaFEMControl.isLnaCanControl(), isLoRaFemLnaEnabled());
}

void HeltecV4R8Board::onAfterLightSleep(bool slept) {
  fem_rxps_gate.afterSleep(slept);
}
#endif

void HeltecV4R8Board::onAfterTransmit(void) {
  digitalWrite(P_LORA_TX_LED, LOW);
  loRaFEMControl.setRxModeEnable();
}

void HeltecV4R8Board::powerOff() {
  ESP32Board::powerOff();
}

void HeltecV4R8Board::shutdownPeripherals() {
  ESP32Board::shutdownPeripherals();
  loRaFEMControl.setSleepModeEnable();
  mesh::esp32::holdOutputForDeepSleep((gpio_num_t)P_LORA_PA_POWER, LOW);
  periph_power.release();  // Drop the permanent antenna-boost/VEXT claim from begin().
}

uint16_t HeltecV4R8Board::getBattMilliVolts() {
  analogReadResolution(12);

  uint32_t raw = 0;
  for (int i = 0; i < 8; i++) {
    raw += analogReadMilliVolts(PIN_VBAT_READ);
  }
  raw = raw / 8;

  return (adc_mult * raw);
}

bool HeltecV4R8Board::isExternalPowered() {
  // R8 has no MCU-connected VBUS/charger-status pin. A USB host is definitive;
  // otherwise use the calibrated battery voltage as a best-effort estimate.
  if (isUsbHostConnected()) return true;

  const uint32_t now = millis();
  if (!power_voltage_sampled || uint32_t(now - last_power_check_ms) >= 5000) {
    last_power_check_ms = now;
    power_voltage_sampled = true;
    // Enter above a full Li-ion cell plus 10 mV. Release at 4.20 V to reduce
    // display-profile chatter. This can miss a charger while the battery is
    // low; it is not a charging-status flag.
    const uint16_t millivolts = getBattMilliVolts();
    voltage_external_power = millivolts > (voltage_external_power ? 4200 : 4210);
  }
  return voltage_external_power;
}

const char* HeltecV4R8Board::getManufacturerName() const {
#if MESHCORE_HEADLESS_KISS_COMPAT
  return "Heltec V4 R8";
#elif defined(HELTEC_V4_R8_TFT)
  return "Heltec V4 R8 TFT";
#else
  return "Heltec V4 R8 OLED";
#endif
}

bool HeltecV4R8Board::setLoRaFemLnaEnabled(bool enable) {
  if (!loRaFEMControl.isLnaCanControl()) return false;

  loRaFEMControl.setLNAEnable(enable);
  loRaFEMControl.setRxModeEnable();
  return true;
}

bool HeltecV4R8Board::canControlLoRaFemLna() const {
  return loRaFEMControl.isLnaCanControl();
}

bool HeltecV4R8Board::isLoRaFemLnaEnabled() const {
  return loRaFEMControl.isLNAEnabled();
}

#ifdef ENABLE_FEM_RXPS_GATE
void HeltecV4R8Board::attachDynamicPrefs(KeyValueStore* prefs) {
  fem_rxps_gate.attachPrefs(prefs);
}

bool HeltecV4R8Board::handleCommand(const char* command, uint32_t sender_timestamp, char* reply) {
  return command && reply && fem_rxps_gate.handleCommand(
      command, reply, canControlLoRaFemLna(), isLoRaFemLnaEnabled());
}
#endif
