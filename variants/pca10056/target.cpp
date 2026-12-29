#include <Arduino.h>
#include "target.h"
#include <helpers/radiolib/TunableRadioHal.h>
#include <helpers/ArduinoHelpers.h>

PCA10056Board board;
static TunableRadioHal radio_hal(SPI);
static RADIO_CLASS radio = new Module(&radio_hal, P_LORA_NSS, P_LORA_DIO_1, P_LORA_RESET, P_LORA_BUSY);
WRAPPER_CLASS radio_driver(radio, board);
static VolatileRTCClock fallback_clock;
AutoDiscoverRTCClock rtc_clock(fallback_clock);
EnvironmentSensorManager sensors;

void PCA10056Board::begin() {
  NRF52BoardDCDC::begin();
  Wire.begin();
  // D8 supplies the antenna switch. The SX1262 itself selects TX via DIO2.
  pinMode(SX126X_POWER_EN, OUTPUT);
  digitalWrite(SX126X_POWER_EN, HIGH);
}

void PCA10056Board::shutdownPeripherals() {
  NRF52Board::shutdownPeripherals();
  digitalWrite(SX126X_POWER_EN, LOW);
}

bool radio_init() {
  rtc_clock.begin(Wire);
  return radio.std_init(&SPI);
}

mesh::LocalIdentity radio_new_identity() {
  RadioNoiseListener rng(radio);
  return mesh::LocalIdentity(&rng);
}
