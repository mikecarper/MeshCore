#pragma once

#include <RadioLib.h>
#include <math.h>
#include "MeshCore.h"
#include "../MorseRx.h"
#include "../ota/OtaGfsk.h"

#define RH_RF95_MODEM_STATUS_CLEAR               0x10
#define RH_RF95_MODEM_STATUS_HEADER_INFO_VALID   0x08
#define RH_RF95_MODEM_STATUS_RX_ONGOING          0x04
#define RH_RF95_MODEM_STATUS_SIGNAL_SYNCHRONIZED 0x02
#define RH_RF95_MODEM_STATUS_SIGNAL_DETECTED     0x01

class CustomSX1276 : public SX1276 {
    uint32_t _preambleMillis = 66, _maxPayloadMillis = 3934;
    uint32_t _activityAt = 0;
    bool _active = false, _headerSeen = false, _activityExpired = false;
#if MESH_OTA_GFSK_ENABLED && defined(ENABLE_OTA)
    // Service the 64-byte FIFO in 32-byte bursts. The length and CRC are
    // handled by the packet engine, so the over-the-air format is unchanged.
    static constexpr size_t GfskFifoBlock = 32;
    uint8_t _gfsk_rx[255];
    uint8_t _gfsk_rx_len = 0;
    uint8_t _gfsk_rx_read = 0;
    bool _gfsk_rx_ready = false;
    bool _gfsk_fifo = false;
    uint32_t _gfsk_frame_us = 0;
    uint32_t _gfsk_rx_started = 0;
#endif
  public:
    CustomSX1276(Module *mod) : SX1276(mod) { }

#if MESH_OTA_GFSK_ENABLED && defined(ENABLE_OTA)
    int16_t enableGfskFifo(uint32_t bitrate) {
      // RadioLib's packet-length setter caps variable FSK at the FIFO size.
      // Keep variable mode in its cache and raise the hardware receive limit.
      int16_t status = variablePacketLengthMode();
      if (status == RADIOLIB_ERR_NONE)
        status = mod->SPIsetRegValue(RADIOLIB_SX127X_REG_PAYLOAD_LENGTH_FSK, sizeof(_gfsk_rx));
      if (status == RADIOLIB_ERR_NONE)
        status = mod->SPIsetRegValue(RADIOLIB_SX127X_REG_FIFO_THRESH, GfskFifoBlock - 1, 5, 0);
      if (status == RADIOLIB_ERR_NONE)
        status = mod->SPIsetRegValue(RADIOLIB_SX127X_REG_PACKET_CONFIG_1, RADIOLIB_SX127X_CRC_AUTOCLEAR_OFF, 3, 3);
      _gfsk_fifo = status == RADIOLIB_ERR_NONE;
      _gfsk_frame_us = (sizeof(_gfsk_rx) + 9) * 8000000UL / bitrate + 2000;
      return status;
    }

    void disableGfskFifo() { _gfsk_fifo = false; }
#endif

    void setReceiveLimits(uint32_t preamble, uint32_t payload) {
      _preambleMillis = preamble;
      _maxPayloadMillis = payload;
    }

    void resetReceiveActivity() { _active = false; }

    int16_t startReceive() override {
#if MESH_OTA_GFSK_ENABLED && defined(ENABLE_OTA)
      if (_gfsk_fifo) {
        _gfsk_rx_len = _gfsk_rx_read = 0;
        _gfsk_rx_ready = false;
      }
#endif
      const int16_t result = SX1276::startReceive();
      if (result == RADIOLIB_ERR_NONE) resetReceiveActivity();
      return result;
    }

#if MESH_OTA_GFSK_ENABLED && defined(ENABLE_OTA)
    int16_t startTransmit(const uint8_t* data, size_t len, uint8_t addr = 0) override {
      if (!_gfsk_fifo) return SX1276::startTransmit(data, len, addr);
      if (!len || len > sizeof(_gfsk_rx)) return RADIOLIB_ERR_PACKET_TOO_LONG;
      int16_t status = standby();
      if (status == RADIOLIB_ERR_NONE) status = clearIrqFlags(RADIOLIB_SX127X_FLAGS_ALL);
      if (status == RADIOLIB_ERR_NONE)
        status = mod->SPIsetRegValue(RADIOLIB_SX127X_REG_DIO_MAPPING_1, RADIOLIB_SX127X_DIO0_PACK_PACKET_SENT, 7, 6);
      if (status != RADIOLIB_ERR_NONE) return status;
      mod->SPIwriteRegister(RADIOLIB_SX127X_REG_FIFO, len);
      size_t written = len < GfskFifoBlock ? len : GfskFifoBlock;
      mod->SPIwriteRegisterBurst(RADIOLIB_SX127X_REG_FIFO, data, written);
      mod->setRfSwitchState(Module::MODE_TX);
      status = setMode(RADIOLIB_SX127X_TX);
      if (status != RADIOLIB_ERR_NONE) return status;
      const uint32_t started = mod->hal->micros();
      while (written < len) {
        const uint8_t flags = mod->SPIreadRegister(RADIOLIB_SX127X_REG_IRQ_FLAGS_2);
        if ((flags & (RADIOLIB_SX127X_FLAG_FIFO_EMPTY | RADIOLIB_SX127X_FLAG_PACKET_SENT))
            || uint32_t(mod->hal->micros() - started) >= _gfsk_frame_us) {
          finishTransmit();
          return RADIOLIB_ERR_TX_TIMEOUT;
        }
        if (!(flags & RADIOLIB_SX127X_FLAG_FIFO_LEVEL)) {
          const size_t remaining = len - written;
          const size_t count = remaining < GfskFifoBlock ? remaining : GfskFifoBlock;
          mod->SPIwriteRegisterBurst(RADIOLIB_SX127X_REG_FIFO, data + written, count);
          written += count;
        }
      }
      return RADIOLIB_ERR_NONE;
    }

    int16_t serviceGfskFifo() {
      if (_gfsk_rx_ready) return 1;
      uint8_t flags = mod->SPIreadRegister(RADIOLIB_SX127X_REG_IRQ_FLAGS_2);
      if (!_gfsk_rx_len && !(flags & (RADIOLIB_SX127X_FLAG_FIFO_LEVEL
            | RADIOLIB_SX127X_FLAG_PAYLOAD_READY | RADIOLIB_SX127X_FLAG_FIFO_OVERRUN))) return 0;
      if (!_gfsk_rx_len) _gfsk_rx_started = mod->hal->micros();
      for (;;) {
        if (flags & RADIOLIB_SX127X_FLAG_FIFO_OVERRUN) return RADIOLIB_ERR_RX_TIMEOUT;
        const bool complete = flags & RADIOLIB_SX127X_FLAG_PAYLOAD_READY;
        if (complete || (flags & RADIOLIB_SX127X_FLAG_FIFO_LEVEL)) {
          size_t available = GfskFifoBlock;
          if (!_gfsk_rx_len) {
            _gfsk_rx_len = mod->SPIreadRegister(RADIOLIB_SX127X_REG_FIFO);
            if (!_gfsk_rx_len) return RADIOLIB_ERR_RX_TIMEOUT;
            --available;
          }
          if (complete && !(flags & RADIOLIB_SX127X_FLAG_CRC_OK)) return RADIOLIB_ERR_CRC_MISMATCH;
          const size_t remaining = _gfsk_rx_len - _gfsk_rx_read;
          const size_t count = complete || remaining < available ? remaining : available;
          if (count) mod->SPIreadRegisterBurst(RADIOLIB_SX127X_REG_FIFO, count, _gfsk_rx + _gfsk_rx_read);
          _gfsk_rx_read += count;
          if (complete) {
            _gfsk_rx_ready = true;
            return 1;
          }
        }
        if (uint32_t(mod->hal->micros() - _gfsk_rx_started) >= _gfsk_frame_us) return RADIOLIB_ERR_RX_TIMEOUT;
        flags = mod->SPIreadRegister(RADIOLIB_SX127X_REG_IRQ_FLAGS_2);
      }
    }

    size_t getPacketLength(bool update = true) override {
      if (_gfsk_fifo) return _gfsk_rx_ready ? _gfsk_rx_len : 0;
      return SX1276::getPacketLength(update);
    }

    int16_t readData(uint8_t* data, size_t len) override {
      if (!_gfsk_fifo) return SX1276::readData(data, len);
      if (!_gfsk_rx_ready || len > _gfsk_rx_len) return RADIOLIB_ERR_RX_TIMEOUT;
      memcpy(data, _gfsk_rx, len);
      return clearIrqFlags(RADIOLIB_SX127X_FLAGS_ALL);
    }
#endif

    int16_t setProfileProtocol(uint8_t syncWord) {
      // Both wire protocols use CRC-on, explicit-header, normal-IQ LoRa.
      // Use RadioLib's setters so its CRC/header caches and IQ workaround
      // registers agree with the hardware before the next RX or TX.
      int16_t status = SX1276::setSyncWord(syncWord);
      if (status == RADIOLIB_ERR_NONE) status = SX1276::setCRC(true);
      if (status == RADIOLIB_ERR_NONE) status = SX1276::explicitHeader();
      if (status == RADIOLIB_ERR_NONE) status = SX1276::invertIQ(false);
      return status;
    }

    int16_t beginMorseReceive(float frequency_mhz) {
      int16_t status = SX1276::beginFSK(frequency_mhz,
          mesh::MorseRx::ReceiverBitRateKbps, 0.6f, 2.6f, 2, 16, false);
#ifdef SX127X_CURRENT_LIMIT
      if (status == RADIOLIB_ERR_NONE) status = setCurrentLimit(SX127X_CURRENT_LIMIT);
#endif
      // The API argument is the register encoding: zero means two samples,
      // not zero samples. Continuous direct RX has no preamble/sync gating.
      if (status == RADIOLIB_ERR_NONE) status = setRSSIConfig(0);
      return status;
    }

    float getMorseRssi() {
      // SX127x has no SPI command-status byte. Check modem and chip identity
      // instead of interpreting an absent/wrong-modem read as valid power.
      const uint8_t version = getChipVersion();
      if (getActiveModem() != RADIOLIB_SX127X_FSK_OOK
          || (version != RADIOLIB_SX1278_CHIP_VERSION
              && version != RADIOLIB_SX1278_CHIP_VERSION_ALT
              && version != RADIOLIB_SX1278_CHIP_VERSION_RFM9X)) return NAN;
      const int16_t raw = this->mod->SPIgetRegValue(RADIOLIB_SX127X_REG_RSSI_VALUE_FSK);
      return raw < 0 ? NAN : raw * -0.5f;
    }

    int16_t setMorsePaRamp() {
      // Slowest supported PA envelope (3400 us), to soften CW keying edges.
      // std_init() restores RadioLib's normal packet ramp after Morse.
      return this->mod->SPIsetRegValue(RADIOLIB_SX127X_REG_PA_RAMP, 0, 3, 0);
    }

  #ifdef RP2040_PLATFORM
    bool std_init(SPIClassRP2040* spi = NULL)
  #else
    bool std_init(SPIClass* spi = NULL)
  #endif
    {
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
      int status = begin(LORA_FREQ, LORA_BW, LORA_SF, cr, RADIOLIB_SX126X_SYNC_WORD_PRIVATE, LORA_TX_POWER, 16);
      // if radio init fails with -707/-706, try again with tcxo voltage set to 0.0f
      if (status != RADIOLIB_ERR_NONE) {
        mesh::usbLoggingPort().print("ERROR: radio init failed: ");
        mesh::usbLoggingPort().println(status);
        return false;  // fail
      }
  #ifdef SX127X_CURRENT_LIMIT
      if (setCurrentLimit(SX127X_CURRENT_LIMIT) != RADIOLIB_ERR_NONE) return false;
  #endif

  #if defined(SX127X_RXEN) || defined(SX127X_TXEN)
    #ifndef SX127X_RXEN
      #define SX127X_RXEN RADIOLIB_NC
    #endif
    #ifndef SX127X_TXEN
      #define SX127X_TXEN RADIOLIB_NC
    #endif
      setRfSwitchPins(SX127X_RXEN, SX127X_TXEN);
  #endif

      if (setCRC(1) != RADIOLIB_ERR_NONE) return false;

      return true;  // success
    }

    bool isReceiving() {
      const uint8_t status = getModemStatus();
      if (!(status & (RH_RF95_MODEM_STATUS_SIGNAL_DETECTED
          | RH_RF95_MODEM_STATUS_SIGNAL_SYNCHRONIZED
          | RH_RF95_MODEM_STATUS_RX_ONGOING
          | RH_RF95_MODEM_STATUS_HEADER_INFO_VALID))) {
        resetReceiveActivity();
        return false;
      }
      // ModemStat is live. Keep an expired phase expired until the modem
      // clears it, progresses to a header, or successfully enters RX again.
      const bool header = status & RH_RF95_MODEM_STATUS_HEADER_INFO_VALID;
      const uint32_t now = millis();
      if (!_active || header != _headerSeen) {
        _activityAt = now;
        _active = true;
        _headerSeen = header;
        _activityExpired = false;
      }
      if (now - _activityAt > (header ? _maxPayloadMillis : _preambleMillis)) {
        _activityExpired = true;
      }
      return !_activityExpired;
    }

    int tryScanChannel(unsigned long timeout_ms, mesh::MainBoard& board) {
      // start CAD
      int16_t state = startChannelScan();
      RADIOLIB_ASSERT(state);

      // SX127x getChannelScanResult() reports FREE even before CAD completes.
      // DIO0 proves CAD_DONE; then read CAD_DETECTED from the actual IRQ flags,
      // including when completion/detection already happened before this poll.
      const uint32_t started = millis();
      uint32_t last_watchdog_service = started;
      for (;;) {
        if(this->mod->hal->digitalRead(this->mod->getIrq())) {
          return getChannelScanResult();
        }
        if(this->mod->hal->digitalRead(this->mod->getGpio())) {
          return(RADIOLIB_PREAMBLE_DETECTED);
        }
        const uint32_t now = millis();
        if(uint32_t(now - started) >= timeout_ms) {
          return(RADIOLIB_ERR_RX_TIMEOUT);
        }
        if(uint32_t(now - last_watchdog_service) >= 1000UL) {
          board.serviceWatchdog();
          last_watchdog_service = now;
        }
        this->mod->hal->yield();
      }
    }
};
