#pragma once

#include <RadioLib.h>
#include "SX126xStatus.h"
#include <helpers/RadioAGCConfig.h>
#include <math.h>
#include "SX126xMorseRssi.h"
#if defined(MESH_RADIO_AUTO_SX1268) && MESH_RADIO_AUTO_SX1268
#include <helpers/LoRaRadioFamily.h>
#endif

#ifndef SX126X_TX_BUSY_TIMEOUT_MS
#define SX126X_TX_BUSY_TIMEOUT_MS 1000UL
#endif

class CustomSX1268 : public SX1268 {
  uint32_t _preambleMillis = 66;
  uint32_t _maxPayloadMillis = 3934;
  uint32_t _activityAt = 0;
  bool _headerSeen = false;

  public:
#include "SX126xPulseDriverMethods.inc"
    CustomSX1268(Module *mod) : SX1268(mod) { }
    int16_t setProfileProtocol(uint8_t syncWord) {
      // This driver has no owned fast packet cache. Apply the complete
      // RadioLib packet tuple, including its normal-IQ register workaround.
      int16_t status = SX1268::setSyncWord(syncWord);
      if (status == RADIOLIB_ERR_NONE) status = SX1268::setCRC(1);
      if (status == RADIOLIB_ERR_NONE) status = SX1268::explicitHeader();
      if (status == RADIOLIB_ERR_NONE) status = SX1268::invertIQ(false);
      return status;
    }
    int16_t setMorseFastRssi() {
      return setSX126xMorseRssiWindow(this);
    }
    float getMorseRssi() {
      uint8_t raw = 0;
      const int16_t status = this->getMod()->SPIreadStream(RADIOLIB_SX126X_CMD_GET_RSSI_INST, &raw, 1);
      return status == RADIOLIB_ERR_NONE ? raw * -0.5f : NAN;
    }

  #ifdef RP2040_PLATFORM
    bool std_init(SPIClassRP2040* spi = NULL)
  #else
    bool std_init(SPIClass* spi = NULL)
  #endif
    {
  #ifdef SX126X_DIO3_TCXO_VOLTAGE
      float tcxo = SX126X_DIO3_TCXO_VOLTAGE;
  #else
      float tcxo = 1.6f;
  #endif

  #ifdef LORA_CR
      uint8_t cr = LORA_CR;
  #else
      uint8_t cr = 5;
  #endif

  #if defined(P_LORA_SCLK)
    #ifdef NRF52_PLATFORM
      if (spi) { spi->setPins(P_LORA_MISO, P_LORA_SCLK, P_LORA_MOSI); spi->begin(); }
    #elif defined(RP2040_PLATFORM)
      if (spi) {
        spi->setMISO(P_LORA_MISO);
        //spi->setCS(P_LORA_NSS); // Setting CS results in freeze
        spi->setSCK(P_LORA_SCLK);
        spi->setMOSI(P_LORA_MOSI);
        spi->begin();
      }
    #else
      if (spi) spi->begin(P_LORA_SCLK, P_LORA_MISO, P_LORA_MOSI);
    #endif
  #endif
#if defined(MESH_RADIO_AUTO_SX1268) && MESH_RADIO_AUTO_SX1268
      const float initial_frequency = mesh::autoLoRaInitialFrequency(mesh::LoRaRadioFamily::SX1268, LORA_FREQ);
#else
      const float initial_frequency = LORA_FREQ;
#endif
      int status = begin(initial_frequency, LORA_BW, LORA_SF, cr, RADIOLIB_SX126X_SYNC_WORD_PRIVATE, LORA_TX_POWER, 16, tcxo);
      if (status != RADIOLIB_ERR_NONE) {
        mesh::usbLoggingPort().print("ERROR: radio init failed: ");
        mesh::usbLoggingPort().println(status);
        return false;  // fail
      }
    
      if (setCRC(1) != RADIOLIB_ERR_NONE) return false;
  
  #ifdef SX126X_CURRENT_LIMIT
      if (setCurrentLimit(SX126X_CURRENT_LIMIT) != RADIOLIB_ERR_NONE) return false;
  #endif
  #ifdef SX126X_DIO2_AS_RF_SWITCH
      if (setDio2AsRfSwitch(SX126X_DIO2_AS_RF_SWITCH) != RADIOLIB_ERR_NONE) return false;
  #endif
  #ifdef SX126X_RX_BOOSTED_GAIN
      if (setRxBoostedGainMode(SX126X_RX_BOOSTED_GAIN) != RADIOLIB_ERR_NONE) return false;
  #endif
  #if defined(SX126X_RXEN) || defined(SX126X_TXEN)
    #ifndef SX126X_RXEN
      #define SX126X_RXEN RADIOLIB_NC
    #endif
    #ifndef SX126X_TXEN
      #define SX126X_TXEN RADIOLIB_NC
    #endif
      setRfSwitchPins(SX126X_RXEN, SX126X_TXEN);
  #endif 

      return true;  // success
    }

    int16_t launchMode() override {
      if (this->stagedMode != RADIOLIB_RADIO_MODE_TX) {
        return SX1268::launchMode();
      }

      this->mod->setRfSwitchState(this->txMode);
      int16_t state = this->setTx(RADIOLIB_SX126X_TX_TIMEOUT_NONE);
      if (state != RADIOLIB_ERR_NONE) {
        this->stagedMode = RADIOLIB_RADIO_MODE_NONE;
        return state;
      }

      const RadioLibTime_t started = this->mod->hal->millis();
      while (this->mod->hal->digitalRead(this->mod->getGpio())) {
        this->mod->hal->yield();
        if (this->mod->hal->millis() - started >= SX126X_TX_BUSY_TIMEOUT_MS) {
          this->stagedMode = RADIOLIB_RADIO_MODE_NONE;
          return RADIOLIB_ERR_SPI_CMD_TIMEOUT;
        }
      }

      this->stagedMode = RADIOLIB_RADIO_MODE_NONE;
      return RADIOLIB_ERR_NONE;
    }

    int16_t startReceive() override {
      const int16_t status = SX1268::startReceive(
          RADIOLIB_SX126X_RX_TIMEOUT_INF,
          RADIOLIB_IRQ_RX_DEFAULT_FLAGS | (1UL << RADIOLIB_IRQ_PREAMBLE_DETECTED),
          RADIOLIB_IRQ_RX_DEFAULT_MASK, 0);
      if (status == RADIOLIB_ERR_NONE) {
        _activityAt = 0;
        _headerSeen = false;
      }
      return status;
    }

    bool isReceiving() {
      uint32_t irq = getIrqFlags();
      bool preamble = irq & RADIOLIB_SX126X_IRQ_PREAMBLE_DETECTED;
      bool header = irq & RADIOLIB_SX126X_IRQ_HEADER_VALID;
      bool headerError = irq & RADIOLIB_SX126X_IRQ_HEADER_ERR;
      uint32_t now = millis();

      // Continuous RX can latch a previous header error without RX_DONE.
      // Match RadioLib's SX126x::readData and protect the newer valid header.
      if (headerError && !header) {
        clearIrqFlags(RADIOLIB_SX126X_IRQ_PREAMBLE_DETECTED |
                      RADIOLIB_SX126X_IRQ_HEADER_ERR |
                      RADIOLIB_SX126X_IRQ_SYNC_WORD_VALID);
        _activityAt = 0;
        _headerSeen = false;
        return false;
      }
      if (!header && _headerSeen) {
        // The next preamble may already be present in this same sample.
        _activityAt = 0;
        _headerSeen = false;
      }
      if (header) {
        if (!_headerSeen) {
          _headerSeen = true;
          _activityAt = now;
        }
        if (now - _activityAt > _maxPayloadMillis) {
          MESH_DEBUG_PRINTLN("Clearing header IRQ after %ums", _maxPayloadMillis);
          clearIrqFlags(RADIOLIB_SX126X_IRQ_PREAMBLE_DETECTED |
                        RADIOLIB_SX126X_IRQ_HEADER_VALID |
                        RADIOLIB_SX126X_IRQ_HEADER_ERR |
                        RADIOLIB_SX126X_IRQ_SYNC_WORD_VALID);
          _activityAt = 0;
          _headerSeen = false;
          return false;
        }
        return true;
      }
      if (preamble) {
        if (_activityAt == 0) {
          _activityAt = now;
        }
        if (now - _activityAt > _preambleMillis) {
          clearIrqFlags(RADIOLIB_SX126X_IRQ_PREAMBLE_DETECTED);
          _activityAt = 0;
          MESH_DEBUG_PRINTLN("Clearing preamble IRQ after %ums", _preambleMillis);
          return false;
        }
        return true;
      }

      _activityAt = 0;
      _headerSeen = false;
      return false;
    }

    void setPreambleMillis(uint32_t preambleMillis) {
      _preambleMillis = preambleMillis;
      MESH_DEBUG_PRINTLN("Set _preambleMillis=%u", _preambleMillis);
    }

    void setMaxPayloadMillis(uint32_t payloadMillis) {
      _maxPayloadMillis = payloadMillis;
      MESH_DEBUG_PRINTLN("Set _maxPayloadMillis=%u", _maxPayloadMillis);
    }

    bool getRxBoostedGainMode() {
      uint8_t rxGain = 0;
      readRegister(RADIOLIB_SX126X_REG_RX_GAIN, &rxGain, 1);
      return (rxGain == RADIOLIB_SX126X_RX_GAIN_BOOSTED);
    }
};
