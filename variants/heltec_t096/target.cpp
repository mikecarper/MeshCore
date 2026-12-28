#include "target.h"
#include <helpers/sensors/NmeaGpsDriver.h>
#include <helpers/radiolib/TunableRadioHal.h>

#include <Arduino.h>
#include <helpers/ArduinoHelpers.h>

#ifdef ENV_INCLUDE_GPS
#include <helpers/sensors/MicroNMEALocationProvider.h>
#endif

T096Board board;

#if defined(P_LORA_SCLK)
static TunableRadioHal radio_hal(SPI);
RADIO_CLASS radio = new Module(&radio_hal, P_LORA_NSS, P_LORA_DIO_1, P_LORA_RESET, P_LORA_BUSY);
#else
static TunableRadioHal radio_hal(SPI, 8000000, true);
RADIO_CLASS radio = new Module(&radio_hal, P_LORA_NSS, P_LORA_DIO_1, P_LORA_RESET, P_LORA_BUSY);
#endif

WRAPPER_CLASS radio_driver(radio, board);

VolatileRTCClock fallback_clock;
AutoDiscoverRTCClock rtc_clock(fallback_clock);

#if ENV_INCLUDE_GPS
#include <helpers/sensors/MicroNMEALocationProvider.h>
NmeaGpsDriver gps_driver(Serial1, PIN_GPS_TX, PIN_GPS_RX, GPS_RESET, GPS_EN,
                          &board.periph_power);
MicroNMEALocationProvider nmea(gps_driver, &rtc_clock);
EnvironmentSensorManager sensors = EnvironmentSensorManager(nmea);
#else
EnvironmentSensorManager sensors;
#endif

#ifdef DISPLAY_CLASS
DISPLAY_CLASS display(&board.periph_power);
// The T096 USER switch is active-low. Keep the nRF52 pull-up enabled even
// though the schematic also shows an external 10K pull-up: the OTAFIX
// bootloader uses the same defensive configuration, and it prevents a weak or
// missing board resistor from leaving the application button input floating.
// Keep multi-click enabled now that the shared state machine rejects switch
// bounce and the event-driven loop remains awake through gesture deadlines.
MomentaryButton user_btn(PIN_USER_BTN, 1000, true, true, true);
#endif

bool radio_init() {
  // PowerSaving variant
#ifdef ENABLE_FEM_RXPS_GATE
  board.femRxpsGate().setArmedProbe([] { return radio_driver.getRxPowerSavingStatus().armed; });
#endif
  rtc_clock.begin(Wire);

#if defined(P_LORA_SCLK)
  return radio.std_init(&SPI);
#else
  return radio.std_init();
#endif
}

mesh::LocalIdentity radio_new_identity() {
  RadioNoiseListener rng(radio);
  return mesh::LocalIdentity(&rng); // create new random identity
}
