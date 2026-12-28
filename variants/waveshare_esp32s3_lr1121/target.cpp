#include <Arduino.h>
#include "target.h"
#include <helpers/radiolib/TunableRadioHal.h>

WaveshareS3LR1121Board board;

static SPIClass spi;
static TunableRadioHal radio_hal(spi, 2000000);
RADIO_CLASS radio = new Module(&radio_hal, P_LORA_NSS, P_LORA_DIO_1, P_LORA_RESET, P_LORA_BUSY);
WRAPPER_CLASS radio_driver(radio, board);

ESP32RTCClock fallback_clock;
AutoDiscoverRTCClock rtc_clock(fallback_clock);
SensorManager sensors;

#ifndef LORA_CR
  #define LORA_CR 5
#endif

// DIO5/DIO6 drive the RTC6603SP sub-GHz T/R switch; the 2.4 GHz port (RFIO_HF) is unswitched
static const uint32_t rfswitch_dios[Module::RFSWITCH_MAX_PINS] = {
  RADIOLIB_LR11X0_DIO5,
  RADIOLIB_LR11X0_DIO6,
  RADIOLIB_NC
};

static const Module::RfSwitchMode_t rfswitch_table[] = {
  // mode                 DIO5  DIO6
  { LR11x0::MODE_STBY,   {LOW,  LOW}},
  { LR11x0::MODE_RX,     {HIGH, LOW}},
  { LR11x0::MODE_TX,     {LOW,  HIGH}},
  { LR11x0::MODE_TX_HP,  {LOW,  HIGH}},
  { LR11x0::MODE_TX_HF,  {LOW,  LOW}},
  { LR11x0::MODE_GNSS,   {LOW,  LOW}},
  { LR11x0::MODE_WIFI,   {LOW,  LOW}},
  END_OF_MODE_TABLE,
};

static bool initRadioHardware() {
  spi.begin(P_LORA_SCLK, P_LORA_MISO, P_LORA_MOSI);
  int status = radio.begin(LORA_FREQ, LORA_BW, LORA_SF, LORA_CR, RADIOLIB_LR11X0_LORA_SYNC_WORD_PRIVATE,
                           LORA_TX_POWER, 16, LR11X0_DIO3_TCXO_VOLTAGE);
  if (status != RADIOLIB_ERR_NONE) {
    Serial.print("ERROR: radio init failed: ");
    Serial.println(status);
    return false;
  }

  if (radio.setCRC(2) != RADIOLIB_ERR_NONE) return false;
  if (radio.explicitHeader() != RADIOLIB_ERR_NONE) return false;
  if (radio.setRfSwitchTable(rfswitch_dios, rfswitch_table) != RADIOLIB_ERR_NONE) return false;
#ifdef RX_BOOSTED_GAIN
  if (radio.setRxBoostedGainMode(RX_BOOSTED_GAIN) != RADIOLIB_ERR_NONE) return false;
#endif
  return true;
}

bool radio_init() {
  fallback_clock.begin();
  rtc_clock.begin(Wire);
  if (!initRadioHardware()) return false;
  radio_driver.setDeepInitCallback(initRadioHardware);
  return true;
}

mesh::LocalIdentity radio_new_identity() {
  RadioNoiseListener rng(radio);
  return mesh::LocalIdentity(&rng);
}
