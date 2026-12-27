#include <Arduino.h>
#include "target.h"
#include <helpers/radiolib/TunableRadioHal.h>
#include <helpers/ArduinoHelpers.h>

RAK4631Board board;

#ifndef PIN_USER_BTN
  #define PIN_USER_BTN (-1)
#endif

#ifdef DISPLAY_CLASS
  DISPLAY_CLASS display;
  MomentaryButton user_btn(PIN_USER_BTN, 1000, true, true);

  #if defined(PIN_USER_BTN_ANA)
  MomentaryButton analog_btn(PIN_USER_BTN_ANA, 1000, 20);
  #endif

#endif

static TunableRadioHal radio_hal(SPI);
RADIO_CLASS radio = new Module(&radio_hal, P_LORA_NSS, P_LORA_DIO_1, P_LORA_RESET, P_LORA_BUSY);

WRAPPER_CLASS radio_driver(radio, board);

VolatileRTCClock fallback_clock;
AutoDiscoverRTCClock rtc_clock(fallback_clock);

#if ENV_INCLUDE_GPS
  #include <helpers/sensors/MicroNMEALocationProvider.h>
  #include <helpers/sensors/NmeaGpsDriver.h>
  // EnvironmentSensorManager probes the UART and selects its own RAK12500
  // provider when it detects I2C GPS. Keep only a UART provider here.
  #ifdef GPS_RAIL_POWER_CONTROL
  #ifdef ETHERNET_ENABLED
    #error "GPS_RAIL_POWER_CONTROL would cut the RAK13800's power, which also comes from WB_IO2"
  #endif
  // WB_IO2 switches 3V3_S, which powers the serial GPS and every other slot module.
  RefCountedDigitalPin gps_rail(WB_IO2);
  NmeaGpsDriver gps_driver(Serial1, PIN_GPS_TX, PIN_GPS_RX, GPS_RESET, GPS_EN, &gps_rail);
  #else
  NmeaGpsDriver gps_driver(Serial1, PIN_GPS_TX, PIN_GPS_RX, GPS_RESET, GPS_EN);
  #endif
  MicroNMEALocationProvider location(gps_driver, &rtc_clock);
  EnvironmentSensorManager sensors(location);
#else
  EnvironmentSensorManager sensors;
#endif

bool radio_init() {
  rtc_clock.begin(Wire);
  if (radio.std_init(&SPI)) return true;

  // The board owns SPI. RadioLib leaves it started on failure, and Adafruit
  // SPI.begin() ignores new pins while started. Force the next attempt to
  // bind the private radio bus again. Leave WisBlock power and flash alone.
  digitalWrite(P_LORA_NSS, HIGH);
  SPI.end();
  digitalWrite(P_LORA_SCLK, LOW);
  digitalWrite(P_LORA_MOSI, LOW);
  digitalWrite(P_LORA_RESET, LOW);
  pinMode(P_LORA_RESET, OUTPUT);
  delay(50);
  pinMode(P_LORA_RESET, INPUT_PULLUP);

  // A short BUSY pulse can be missed. Report what we saw, but only a full
  // RadioLib initialization on the next attempt can declare the radio ready.
  bool busy_seen = false;
  const uint32_t started = micros();
  while (micros() - started < 12000UL) {
    if (digitalRead(P_LORA_BUSY)) busy_seen = true;
  }
  pinMode(P_LORA_MISO, INPUT_PULLUP);
  delay(1);
  const int miso = digitalRead(P_LORA_MISO);
  pinMode(P_LORA_MISO, INPUT);
  mesh::usbLoggingPort().printf("SX1262 reset=%d busy_seen=%d busy=%d miso_pullup=%d\r\n",
      digitalRead(P_LORA_RESET), busy_seen, digitalRead(P_LORA_BUSY), miso);
  return false;
}

mesh::LocalIdentity radio_new_identity() {
  RadioNoiseListener rng(radio);
  return mesh::LocalIdentity(&rng);  // create new random identity
}
