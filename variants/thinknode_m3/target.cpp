#include <Arduino.h>
#include "target.h"
#include <helpers/sensors/NmeaGpsDriver.h>
#include <helpers/UsbLogging.h>
#include <helpers/radiolib/Nrf52BufferedRadioHal.h>
#include <helpers/sensors/MicroNMEALocationProvider.h>

ThinkNodeM3Board board;

Nrf52BufferedRadioHal radioHal(SPI);
RADIO_CLASS radio = new Module(&radioHal, P_LORA_NSS, P_LORA_DIO_1, P_LORA_RESET, P_LORA_BUSY);

WRAPPER_CLASS radio_driver(radio, board);

VolatileRTCClock fallback_clock;
AutoDiscoverRTCClock rtc_clock(fallback_clock);
#ifdef ENV_INCLUDE_GPS
NmeaGpsDriver gps_driver(Serial1);
MicroNMEALocationProvider nmea(gps_driver, &rtc_clock);
EnvironmentSensorManager sensors = EnvironmentSensorManager(nmea);
#else
EnvironmentSensorManager sensors = EnvironmentSensorManager();
#endif

#ifdef DISPLAY_CLASS
  NullDisplayDriver display;

#endif

#ifndef LORA_CR
  #define LORA_CR      5
#endif

#ifdef RF_SWITCH_TABLE
static const uint32_t rfswitch_dios[Module::RFSWITCH_MAX_PINS] = {
  RADIOLIB_LR11X0_DIO5,
  RADIOLIB_LR11X0_DIO6,
  RADIOLIB_NC,
  RADIOLIB_NC,
  RADIOLIB_NC
};

static const Module::RfSwitchMode_t rfswitch_table[] = {
  // mode                 DIO5  DIO6
  { LR11x0::MODE_STBY,   {LOW , LOW  }},
  { LR11x0::MODE_RX,     {HIGH, LOW  }},
  { LR11x0::MODE_TX,     {HIGH, HIGH }},
  { LR11x0::MODE_TX_HP,  {LOW , HIGH }},
  { LR11x0::MODE_TX_HF,  {LOW , LOW  }},
  { LR11x0::MODE_GNSS,   {LOW , LOW  }},
  { LR11x0::MODE_WIFI,   {LOW , LOW  }},
  END_OF_MODE_TABLE,
};
#endif

static bool initRadioHardware() {
#ifdef LR11X0_DIO3_TCXO_VOLTAGE
  float tcxo = LR11X0_DIO3_TCXO_VOLTAGE;
#else
  float tcxo = 1.6f;
#endif

  SPI.setPins(P_LORA_MISO, P_LORA_SCLK, P_LORA_MOSI);
  SPI.begin();
  int status = radio.begin(LORA_FREQ, LORA_BW, LORA_SF, LORA_CR, RADIOLIB_LR11X0_LORA_SYNC_WORD_PRIVATE, LORA_TX_POWER, 16, tcxo);
  if (status != RADIOLIB_ERR_NONE) {
    mesh::usbLoggingPort().printf("ERROR: radio init failed: %d\r\n", status);
    return false;  // fail
  }

  if (radio.setCRC(2) != RADIOLIB_ERR_NONE) return false;
  if (radio.explicitHeader() != RADIOLIB_ERR_NONE) return false;

#ifdef RF_SWITCH_TABLE
  if (radio.setRfSwitchTable(rfswitch_dios, rfswitch_table) != RADIOLIB_ERR_NONE) return false;
#endif
#ifdef RX_BOOSTED_GAIN
  if (radio.setRxBoostedGainMode(RX_BOOSTED_GAIN) != RADIOLIB_ERR_NONE) return false;
#endif
  return true;
}

bool radio_init() {
  rtc_clock.begin(Wire);
  if (!initRadioHardware()) return false;
  radio_driver.setDeepInitCallback(initRadioHardware);
  return true;
}

mesh::LocalIdentity radio_new_identity() {
  RadioNoiseListener rng(radio);
  return mesh::LocalIdentity(&rng);  // create new random identity
}
