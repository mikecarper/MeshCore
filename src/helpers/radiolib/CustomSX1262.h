#pragma once
#include "RadioFastCode.h"

#include <RadioLib.h>
#include "SX126xStatus.h"
#include "SX126xAgcRetention.h"
#include "RadioRegulatorState.h"
#include <math.h>
#include "MeshCore.h"
#include "RXPowerSaving.h"
#include "SX1262RxPowerSaving.h"
#include "SX1262ProfileSwitchState.h"
#include <helpers/RadioSwitchTuning.h>
#include "SX126xMorseRssi.h"
#include "ESP32RadioTrace.h"
#include "WarmRxRefresh.h"
#include "SX126xRxpsPulse.h"
#if defined(STATION_G3_ESP32)
#include <StationG3RadioSlot.h>
#endif

#ifndef MC_SX1262_FAST_PROFILE_SWITCH
// CustomSX1262 targets use direct radio I/O unless a board opts out. Keep
// the owned RX-to-RX path available across those boards, including roles that
// did not previously need a local profile scanner.
#define MC_SX1262_FAST_PROFILE_SWITCH 1
#endif

#ifndef MC_SX1262_FAST_FS
#define MC_SX1262_FAST_FS MC_SX1262_FAST_PROFILE_SWITCH
#endif

#ifndef MC_SX1262_FAST_PACKET_CACHE
#define MC_SX1262_FAST_PACKET_CACHE MC_SX1262_FAST_PROFILE_SWITCH
#endif

#ifndef MC_SX1262_FAST_IQ_CACHE
// Reuse only acknowledged IQ state inside the owned warm RX path. Follow
// the direct-I/O FS policy; explicit board opt-outs and overrides still win.
#define MC_SX1262_FAST_IQ_CACHE MC_SX1262_FAST_FS
#endif

#ifndef MC_SX1262_FAST_MODEM_CACHE
// Reuse the LoRa modem confirmation only inside an acknowledged owned RX hop.
// Expander targets that opt out of FS retain their previous live-query path.
#define MC_SX1262_FAST_MODEM_CACHE MC_SX1262_FAST_FS
#endif

#if (MC_SX1262_FAST_FS || MC_SX1262_FAST_PACKET_CACHE || MC_SX1262_FAST_IQ_CACHE || MC_SX1262_FAST_MODEM_CACHE) && !MC_SX1262_FAST_PROFILE_SWITCH
#error "SX1262 SetFs/packet/modem reuse requires the owned fast profile-switch path"
#endif

#ifndef SX126X_TX_BUSY_TIMEOUT_MS
#define SX126X_TX_BUSY_TIMEOUT_MS              1000UL
#endif

#ifndef MC_SX1262_PRAM_RETUNE
#if defined(HELTEC_LORA_V4) || defined(SENSECAP_INDICATOR_LORA)
// Keep the V4 native-only policy and the expander-based Indicator path.
#define MC_SX1262_PRAM_RETUNE 0
#else
#define MC_SX1262_PRAM_RETUNE MC_SX1262_FAST_PROFILE_SWITCH
#endif
#endif
#if MC_SX1262_PRAM_RETUNE
#include "SX1262ProfileFrequency.h"
#endif

class CustomSX1262 : public SX1262 {
#if MC_SX1262_PRAM_RETUNE
  sx1262profile::Presets _presets;
#endif
#if MESH_RADIO_TRACE_ENABLED
  void traceOperation(mesh::radiotrace::Reason reason) {
    if (mesh::radiotrace::trace().pending())
      mesh::radiotrace::trace().operation(static_cast<PhysicalLayer*>(this), mesh::radiotrace::nowUs(), reason);
  }
#endif
#if defined(SX126X_USE_REGULATOR_LDO) && SX126X_USE_REGULATOR_LDO
  mesh::power::RadioRegulatorState _regulator{mesh::power::REGULATOR_LDO, mesh::power::RegulatorMode::Ldo};
#else
  mesh::power::RadioRegulatorState _regulator{mesh::power::REGULATOR_DCDC | mesh::power::REGULATOR_LDO,
      mesh::power::RegulatorMode::Dcdc};
#endif
  uint32_t _preambleMillis = 66;
  uint32_t _maxPayloadMillis = 3934;
  uint32_t _activityAt = 0;
  bool _headerSeen = false;
  bool _rx_ps_rf_rx_disabled = false;
  uint32_t _rxDutyCycleTransitionUs = 1000;
  SX1262ProfileSwitchState _profileSwitch{MC_SX1262_FAST_PROFILE_SWITCH != 0};
  uint8_t _profileSwitchFeatures = defaultProfileSwitchFeatures();
  uint32_t _profileFastResumes = 0;
  bool _coldStandby = true;
  bool _tcxoWakePending = false;
#if MESH_WARM_RX_REFRESH
  WarmRxRefresh::Step _warm_refresh_step = WarmRxRefresh::Step::None;
  bool _warm_refresh_tracking = false;
  uint32_t _warm_refresh_returned_us = 0;
#endif

  public:
    uint32_t getTcxoDelay() const { return tcxoDelay; }
    CustomSX1262(Module *mod) : SX1262(mod) { }

    // This is an SX1262 chip workaround, independent of the board/role.
    int16_t applyAgcLockupFix() { return sx126xApplyRetainedAgcPatch(this); }

    int16_t setRxBoostedGainMode(bool enabled, bool persist = true) {
      // RadioLib's persist=true replaces the retention list with RX gain
      // alone. Merge both registers instead, including on runtime gain changes.
      // RadioLib updates its cached gain before writing the chip. Verify the
      // actual register and retry a silently dropped write once (#82).
      const bool previous = rxBoostedGainMode;
      const uint8_t expected = enabled ? RADIOLIB_SX126X_RX_GAIN_BOOSTED : RADIOLIB_SX126X_RX_GAIN_POWER_SAVING;
      int16_t status = RADIOLIB_ERR_UNKNOWN;
      for (unsigned attempt = 0; attempt < 2; ++attempt) {
        status = SX1262::setRxBoostedGainMode(enabled, false);
        if (status != RADIOLIB_ERR_NONE) break;
        uint8_t actual = 0;
        status = readRegister(RADIOLIB_SX126X_REG_RX_GAIN, &actual, 1);
        if (status != RADIOLIB_ERR_NONE) break;
        if (actual == expected) return persist ? applyAgcLockupFix() : RADIOLIB_ERR_NONE;
        status = RADIOLIB_ERR_UNKNOWN;
      }
      rxBoostedGainMode = previous;
      return status;
    }

    uint8_t regulatorModes() const { return _regulator.modes(); }
    mesh::power::RegulatorMode defaultRegulatorMode() const { return _regulator.defaultMode(); }
    bool configureBootRegulator(mesh::power::RegulatorMode mode) { return _regulator.configureBoot(mode); }
    mesh::power::RegulatorMode activeRegulatorMode() const { return _regulator.activeMode(); }
    void invalidateMorseModemCache() {
#if MC_SX1262_PRAM_RETUNE
      _presets.reset();
#endif
      invalidateReceiveContext();
    }
    void invalidateReceiveContext() {
      _profileSwitch.invalidate();
      _coldStandby = true;
      _tcxoWakePending = false;
#if MESH_SX1262_TCXO
      // A full hardware reset discards the previous RX sequencer.
      mesh::tcxo::state().restore = false;
#endif
    }
    // These public initializers can change packet type before returning an
    // error. Revoke ownership before entering RadioLib, rather than waiting
    // for a later standby/reset to happen. Preserve the inherited float APIs.
    using SX1262::beginFSK;
    using SX1262::beginLRFHSS;
    int16_t begin(const ConfigLoRa_t& config) override {
      invalidateMorseModemCache();
      return SX1262::begin(config);
    }
    int16_t beginFSK(const ConfigFSK_t& config) override {
      invalidateMorseModemCache();
      return SX1262::beginFSK(config);
    }
    int16_t beginLRFHSS(const ConfigLRFHSS_t& config) override {
      invalidateMorseModemCache();
      return SX1262::beginLRFHSS(config);
    }
    int16_t setModem(ModemType_t modem) override {
      invalidateMorseModemCache();
      return SX1262::setModem(modem);
    }
    int16_t setMorseFastRssi() {
      return setSX126xMorseRssiWindow(this);
    }
    float getMorseRssi() {
      uint8_t raw = 0;
      const int16_t status = this->getMod()->SPIreadStream(RADIOLIB_SX126X_CMD_GET_RSSI_INST, &raw, 1);
      return status == RADIOLIB_ERR_NONE ? raw * -0.5f : NAN;
    }

    uint8_t defaultProfileSwitchFeatures() const {
      return mesh::RadioSwitchTuning::Batch
          | (MC_SX1262_FAST_PROFILE_SWITCH ? mesh::RadioSwitchTuning::Warm : 0)
          | (MC_SX1262_FAST_FS ? mesh::RadioSwitchTuning::Fs : 0)
          | (MC_SX1262_FAST_PACKET_CACHE ? mesh::RadioSwitchTuning::Packet : 0)
          | (MC_SX1262_FAST_IQ_CACHE ? mesh::RadioSwitchTuning::Iq : 0)
          | (MC_SX1262_FAST_MODEM_CACHE ? mesh::RadioSwitchTuning::Modem : 0);
    }
    uint8_t profileSwitchCapabilities() const {
      uint8_t features = defaultProfileSwitchFeatures();
#ifdef MC_SX1262_HIL
      // Lab images retain their explicit per-shortcut experiments even when a
      // production macro defaults off. Ordinary builds never gain these caps.
      if (MC_SX1262_FAST_PROFILE_SWITCH)
        features |= mesh::RadioSwitchTuning::Fs | mesh::RadioSwitchTuning::Packet
            | mesh::RadioSwitchTuning::Iq | mesh::RadioSwitchTuning::Modem;
#endif
      return features;
    }
    uint8_t getProfileSwitchFeatures() const {
      uint8_t features = _profileSwitchFeatures;
#ifdef MC_SX1262_HIL
      // Legacy lab commands directly select these booleans. Reflect them in
      // the same getter used by the production feature gates and new CLI.
      features &= ~(mesh::RadioSwitchTuning::Fs | mesh::RadioSwitchTuning::Packet
          | mesh::RadioSwitchTuning::Iq | mesh::RadioSwitchTuning::Modem);
      if (hilUseFsOnRetune) features |= mesh::RadioSwitchTuning::Fs;
      if (hilSkipUnchangedPacket) features |= mesh::RadioSwitchTuning::Packet;
      if (hilSkipUnchangedIq) features |= mesh::RadioSwitchTuning::Iq;
      if (hilSkipConfirmedModemQuery) features |= mesh::RadioSwitchTuning::Modem;
#endif
      return features & profileSwitchCapabilities();
    }
    void setProfileSwitchFeatures(uint8_t features) {
      _profileSwitchFeatures = features & profileSwitchCapabilities();
#ifdef MC_SX1262_HIL
      hilUseFsOnRetune = (_profileSwitchFeatures & mesh::RadioSwitchTuning::Fs) != 0;
      hilSkipUnchangedPacket = (_profileSwitchFeatures & mesh::RadioSwitchTuning::Packet) != 0;
      hilSkipUnchangedIq = (_profileSwitchFeatures & mesh::RadioSwitchTuning::Iq) != 0;
      hilSkipConfirmedModemQuery = (_profileSwitchFeatures & mesh::RadioSwitchTuning::Modem) != 0;
#endif
      _profileSwitch.enabled = (_profileSwitchFeatures & mesh::RadioSwitchTuning::Warm) != 0;
      _profileSwitch.invalidate();
    }
    void setProfileSwitchOptimization(bool enabled) {
      setProfileSwitchFeatures(enabled ? profileSwitchCapabilities() : 0);
    }
    void beginProfileSwitch(bool continuousRx) { _profileSwitch.begin(continuousRx, standbyXOSC); }
    void endProfileSwitch(bool success) {
#if MC_SX1262_PRAM_RETUNE
      // The next checked SPI command reports a preset comparison error.
      if (!success) _presets.failed();
#endif
      _profileSwitch.end(success);
    }
#if MC_SX1262_PRAM_RETUNE
    int16_t setProfileFrequency(float freq, float a, float b, bool& maintenance) {
      // Only warm, owned LoRa switches between the two actual frequencies.
      // Let RadioLib handle cold setup, range errors and image calibration.
      if (_profileSwitch.canResumeFast() && (freq == a || freq == b)
          && a >= 150 && a <= 960 && b >= 150 && b <= 960 && a != b
          && fabsf(a - b) < RADIOLIB_SX126X_CAL_IMG_FREQ_TRIG_MHZ
          && fabsf(freq - freqMHz) < RADIOLIB_SX126X_CAL_IMG_FREQ_TRIG_MHZ) {
        if (_presets.needsProbe(a, b)) {
          maintenance = true;
          // An idle single channel never pays for PRAM. On the first scan
          // after boot or recovery, use RC standby and a full native rearm.
          _profileSwitch.invalidate();
          _coldStandby = true;
          const int16_t rc = SX1262::standby(RADIOLIB_SX126X_STANDBY_RC);
          if (rc) return rc;
          if (getPacketType() != RADIOLIB_SX126X_PACKET_TYPE_LORA)
            return RADIOLIB_ERR_WRONG_MODEM;
          const int16_t result = _presets.restore(*getMod(), a, b, [this]() -> int16_t {
            const int16_t slept = sleep(true);
            if (slept != RADIOLIB_ERR_NONE) return slept;
            // RadioLib's one-tick delay can end at the next scheduler tick.
            // Guarantee a full millisecond before the wake NSS edge. Limit
            // the BUSY wait here without changing other radio operations.
            delayMicroseconds(1000);
            auto& timeout = getMod()->spiConfig.timeout;
            const auto saved = timeout;
            if (timeout > 25) timeout = 25;
            const int16_t woke = standby(RADIOLIB_SX126X_STANDBY_RC);
            timeout = saved;
            if (woke != RADIOLIB_ERR_NONE) return woke;
            return getPacketType() == RADIOLIB_SX126X_PACKET_TYPE_LORA
                ? RADIOLIB_ERR_NONE : RADIOLIB_ERR_WRONG_MODEM;
          });
          if (result != RADIOLIB_ERR_NONE) return result;
        } else if (_presets.tune(*getMod(), freq)) {
          freqMHz = freq;
          return RADIOLIB_ERR_NONE;
        }
      }
      return SX1262::setFrequency(freq);
    }
#endif
    bool profileSwitchFailed() const { return _profileSwitch.failed(); }
#if MESH_WARM_RX_REFRESH
    // Deliberately use the full acknowledged LoRa RX staging sequence. This
    // path is independent of radio2 cache/FS shortcuts and performs no sleep,
    // calibration, gain, retention, or frequency writes.
    void invalidatePulseReceiveState() {
#if MC_SX1262_PRAM_RETUNE
      _presets.sleep();
#endif
      invalidateReceiveContext();
    }
    uint64_t pulsePacketBudgetUs() const { return (uint64_t(_preambleMillis)+_maxPayloadMillis)*1000ULL; }
    int16_t stagePulseReceive(bool continuousRx = false) {
      Module* mod=getMod();
      invalidatePulseReceiveState();
      const uint16_t flags=getIrqMapped(RADIOLIB_IRQ_RX_DEFAULT_FLAGS | (1UL<<RADIOLIB_IRQ_PREAMBLE_DETECTED));
      // Only the timed pulse needs error/timeout wakes. In continuous RX a
      // bad header must not trigger a host rearm over the next packet.
      const uint16_t mask=getIrqMapped(continuousRx ? RADIOLIB_IRQ_RX_DEFAULT_MASK
          : (1UL<<RADIOLIB_IRQ_RX_DONE) | (1UL<<RADIOLIB_IRQ_TIMEOUT)
          | (1UL<<RADIOLIB_IRQ_CRC_ERR) | (1UL<<RADIOLIB_IRQ_HEADER_ERR));
      const uint8_t dio[]={uint8_t(flags>>8),uint8_t(flags),uint8_t(mask>>8),uint8_t(mask),0,0,0,0};
      int16_t rc=mod->SPIwriteStream(RADIOLIB_SX126X_CMD_SET_DIO_IRQ_PARAMS,dio,sizeof(dio),true,false);
      if(rc) return rc;
      const uint8_t bases[]={0,0};
      rc=mod->SPIwriteStream(RADIOLIB_SX126X_CMD_SET_BUFFER_BASE_ADDRESS,bases,sizeof(bases),true,false);
      if(rc) return rc;
      // Caller has stopped RX and preserved any completion before clearing.
      const uint8_t clear[]={0xFF,0xFF};
      rc=mod->SPIwriteStream(RADIOLIB_SX126X_CMD_CLEAR_IRQ_STATUS,clear,sizeof(clear),true,false);
      if(rc) return rc;
      uint8_t modem=0;
      rc=mod->SPIreadStream(RADIOLIB_SX126X_CMD_GET_PACKET_TYPE,&modem,1,true,false);
      if(rc) return rc;
      if(modem!=RADIOLIB_SX126X_PACKET_TYPE_LORA) return RADIOLIB_ERR_WRONG_MODEM;
      const uint8_t read_iq[]={RADIOLIB_SX126X_CMD_READ_REGISTER,0x07,0x36};
      uint8_t iq=0;
      rc=mod->SPIreadStream(read_iq,sizeof(read_iq),&iq,1,true,false);
      if(rc) return rc;
      if(invertIQEnabled==RADIOLIB_SX126X_LORA_IQ_INVERTED) iq&=0xFB;else iq|=0x04;
      const uint8_t write_iq[]={RADIOLIB_SX126X_CMD_WRITE_REGISTER,0x07,0x36};
      rc=mod->SPIwriteStream(write_iq,sizeof(write_iq),&iq,1,true,false);
      if(rc) return rc;
      const uint8_t packet[]={uint8_t(preambleLengthLoRa>>8),uint8_t(preambleLengthLoRa),headerType,implicitLen,crcTypeLoRa,invertIQEnabled};
      rc=mod->SPIwriteStream(RADIOLIB_SX126X_CMD_SET_PACKET_PARAMS,packet,sizeof(packet),true,false);
      if(!rc) rxTimeout=RADIOLIB_SX126X_RX_TIMEOUT_INF;
      return rc;
    }
    int16_t verifyPulseReceive() {
      Module* mod=getMod();
      if(isChipBusy()) return RADIOLIB_ERR_SPI_CMD_TIMEOUT;
      uint8_t status=0;
      const int16_t rc=sx126xReadStatus(mod,status);
      if(rc) return rc;
      return status && status!=0xFF && ((status>>4)&7)==5 ? RADIOLIB_ERR_NONE : -11023;
    }
    int16_t enterPulseContinuous() {
      // Called only from owned awake RC standby after checked RTC cleanup.
      Module* mod=getMod();
      const int16_t rc=stagePulseReceive(true);
      if(rc) return rc;
      mod->setRfSwitchState(Module::MODE_RX);
      const uint8_t continuous[]={0xFF,0xFF,0xFF};
      const int16_t result=mod->SPIwriteStream(RADIOLIB_SX126X_CMD_SET_RX,continuous,sizeof(continuous),true,false);
      if(!result) { _headerSeen=false;_activityAt=0; }
      return result;
    }
    bool warmRxRefreshReady() const {
      const uint8_t required=mesh::RadioSwitchTuning::Warm|mesh::RadioSwitchTuning::Packet;
      return (getProfileSwitchFeatures()&required)==required && _profileSwitch.enabled
          && !_profileSwitch.open && _profileSwitch.rxValid && !_coldStandby && !_tcxoWakePending
          && _profileSwitch.packetValid
          && _profileSwitch.packetPreamble==preambleLengthLoRa
          && _profileSwitch.packetCrc==crcTypeLoRa && _profileSwitch.packetImplicitLen==implicitLen
          && _profileSwitch.packetHeader==headerType && _profileSwitch.packetIq==invertIQEnabled;
    }
    void trackWarmRxRefresh(bool enabled) { _warm_refresh_tracking=enabled; }
    WarmRxRefresh::Step warmRxRefreshStep() const { return _warm_refresh_step; }
    int16_t warmRxRefreshError() const { return _profileSwitch.error; }
    uint32_t warmRxRefreshReturnedUs() const { return _warm_refresh_returned_us; }
    int16_t startWarmRxRefreshReceive() {
      // Never fall back to the normal, parameter-writing receive entry here.
      if(!_profileSwitch.canResumeFast()
          || !(getProfileSwitchFeatures()&mesh::RadioSwitchTuning::Packet)
          || !_profileSwitch.matchesPacket(preambleLengthLoRa,crcTypeLoRa,implicitLen,headerType,invertIQEnabled)) {
        _warm_refresh_step=WarmRxRefresh::Step::Context;
        return WarmRxRefresh::ContextError;
      }
      const uint32_t before=_profileFastResumes;
      const int16_t result=startReceive();
      if(result==RADIOLIB_ERR_NONE && _profileFastResumes-before!=1) {
        _warm_refresh_step=WarmRxRefresh::Step::Context;
        _profileSwitch.invalidate();
        return WarmRxRefresh::ContextError;
      }
      return result;
    }
#endif
#if (defined(MC_NRF_RADIO_PROFILE_PRIORITY) && MC_NRF_RADIO_PROFILE_PRIORITY) \
    || (defined(MC_NRF_RADIO_PROFILE_USB_IRQ_GUARD) && MC_NRF_RADIO_PROFILE_USB_IRQ_GUARD)
    bool hilOwnsWarmProfileRetune() const {
      return _profileSwitch.open && _profileSwitch.active
          && _profileSwitch.rxValid && !_coldStandby;
    }
#endif
    uint32_t getOptimizedProfileSwitches() const { return _profileFastResumes; }
#ifdef MC_SX1262_HIL
    // Same-image lab baseline: force only 0x8B, preserving fast RX ownership.
    void hilInvalidateModulation() { _profileSwitch.invalidateModulation(); }
    // Same-image A/B overrides; these default off on every HIL reboot.
    bool hilUseFsOnRetune = false;
    bool hilSkipUnchangedPacket = false;
    bool hilSkipUnchangedIq = false;
    bool hilSkipConfirmedModemQuery = false;
    float hilFrequencyMHz() const { return freqMHz; }
    uint32_t hilFsEntries = 0, hilPacketSkips = 0, hilIqWorkaroundSkips = 0;
    uint32_t hilModemQuerySkips = 0;
#endif

#if MESH_SX1262_TCXO
    // RadioLib's getDeviceErrors() returns zero even on a failed SPI read.
    // Only bits 8 and 6..0 are defined. The XOSC error is latched, so a
    // changing sample in standby is a bus error, not a clock diagnosis.
    int16_t readClockErrors(uint16_t& errors) {
      for (unsigned i = 0; i < 2; ++i) {
        uint8_t data[2] = {};
        const int16_t rc = this->mod->SPIreadStream(RADIOLIB_SX126X_CMD_GET_DEVICE_ERRORS, data, 2);
        if (rc != RADIOLIB_ERR_NONE) return rc;
        const uint16_t sample = (uint16_t(data[0]) << 8) | data[1];
        if (sample & ~0x017F || (i && sample != errors)) return RADIOLIB_ERR_SPI_CMD_FAILED;
        errors = sample;
        if (!(errors & RADIOLIB_SX126X_XOSC_START_ERR)) break;
        // setTCXO clears all flags if XOSC is set. Preserve other faults.
        if (errors != RADIOLIB_SX126X_XOSC_START_ERR) return RADIOLIB_ERR_SPI_CMD_FAILED;
      }
      return RADIOLIB_ERR_NONE;
    }

    // Force an actual RC -> XOSC transition, then read the latched errors
    // back in standby. Never probe a live RX window or a warm profile hop.
    int16_t testClockStart(bool duty = false) {
      // setTCXO normally clears the wake flag. Verify that it did so before
      // attributing any subsequent flag to this particular start.
      uint16_t errors = 0;
      int16_t rc = readClockErrors(errors);
      if (rc != RADIOLIB_ERR_NONE) return rc;
      if (errors & RADIOLIB_SX126X_XOSC_START_ERR) return RADIOLIB_ERR_SPI_CMD_FAILED;
      const int16_t start = SX1262::standby(RADIOLIB_SX126X_STANDBY_XOSC, false);
      const int16_t stop = SX1262::standby(RADIOLIB_SX126X_STANDBY_RC, false);
      if (stop != RADIOLIB_ERR_NONE) return stop;
      rc = readClockErrors(errors);
      if (rc != RADIOLIB_ERR_NONE) return rc;
      if (errors & RADIOLIB_SX126X_XOSC_START_ERR) {
        if (duty) mesh::tcxo::state().fault();
        return RADIOLIB_ERR_SPI_CMD_FAILED;
      }
      return start;
    }

    int16_t prepareDutyClock() {
      auto& clock = mesh::tcxo::state();
      if (!clock.present) return RADIOLIB_ERR_NONE;
      if (clock.blocked) return RADIOLIB_ERR_SPI_CMD_FAILED;
      // setTCXO changes the library cache before the SPI write completes.
      // A failed write must also go through normal-clock restoration.
      int16_t rc = standby(RADIOLIB_SX126X_STANDBY_RC);
      if (rc != RADIOLIB_ERR_NONE) return rc;
      if (!clock.checked || clock.admitted != mesh::tcxo::normalUs) {
        uint16_t errors = 0;
        rc = readClockErrors(errors);
        if (rc != RADIOLIB_ERR_NONE) return rc;
        rc = SX1262::setTCXO(tcxoVoltage, clock.admitted);
      }
      if (rc == RADIOLIB_ERR_NONE && !clock.checked) rc = testClockStart(true);
      clock.checked = rc == RADIOLIB_ERR_NONE;
      return rc;
    }

    int16_t finishDutyClock() {
      auto& clock = mesh::tcxo::state();
      if (!clock.restore) return RADIOLIB_ERR_NONE;
      // Inspect the real duty-cycle wakeups before setTCXO clears XOSC_START_ERR.
      uint16_t errors = 0;
      int16_t rc = readClockErrors(errors);
      if (rc != RADIOLIB_ERR_NONE) return rc;
      // SX1262 radios can latch XOSC_START_ERR across native sleep even
      // after successful reception. Restore normal timing on every board.
      // Probe the selected delay at the next arm, outside the RX/TX path.
      if (errors & RADIOLIB_SX126X_XOSC_START_ERR) {
        if (clock.checked) ++clock.wakeFlags;
        clock.checked = false;
      }
      clock.restore = false; // setTCXO itself invokes our standby(mode)
      // RadioLib caches the delay even on a failed SPI write. Keep issuing
      // the restore until the radio acknowledges it, regardless of that cache.
      if (clock.admitted != mesh::tcxo::normalUs || !clock.checked) {
        rc = SX1262::setTCXO(tcxoVoltage, mesh::tcxo::normalUs);
        if (rc != RADIOLIB_ERR_NONE) clock.restore = true;
      }
      return rc;
    }
#endif

    int16_t restoreTcxoAfterSleep() {
#if MESH_SX1262_TCXO
      if (mesh::tcxo::state().restore) {
        _tcxoWakePending = false;  // CAD also exits a retained sleep
        return finishDutyClock();
      }
#endif
      if (!_tcxoWakePending) return RADIOLIB_ERR_NONE;
      // Both RC and warm policies showed a wake-only XOSC error on the WIO
      // module. Restore the existing DIO3 voltage/delay, never disable TCXO.
      // RadioLib clears XOSC_START_ERR here; do not hide unrelated faults.
      if (getDeviceErrors() & ~RADIOLIB_SX126X_XOSC_START_ERR) return RADIOLIB_ERR_SPI_CMD_FAILED;
      _tcxoWakePending = false; // setTCXO calls our explicit standby override
      const int16_t rc = SX1262::setTCXO(tcxoVoltage, tcxoDelay);
      if (rc != RADIOLIB_ERR_NONE) _tcxoWakePending = true;
      return rc;
    }

    MC_RADIO_FAST_CODE_ATTR int16_t standby() override {
#if MESH_RADIO_TRACE_ENABLED
      traceOperation(mesh::radiotrace::Reconfigure);
#endif
      const bool alreadyAwake = !_coldStandby && _profileSwitch.active && _profileSwitch.rxValid;
      if (!alreadyAwake) _profileSwitch.invalidate();
      int16_t rc;
      bool useFs = (getProfileSwitchFeatures() & mesh::RadioSwitchTuning::Fs) != 0;
#ifdef MC_SX1262_HIL
      useFs = useFs && hilUseFsOnRetune;
#endif
      if (alreadyAwake && useFs) {
#if MESH_WARM_RX_REFRESH
        if(_warm_refresh_tracking) _warm_refresh_step=WarmRxRefresh::Step::Fs;
#endif
        getMod()->setRfSwitchState(Module::MODE_IDLE);
        rc = setFs();
#ifdef MC_SX1262_HIL
        if (rc == RADIOLIB_ERR_NONE) ++hilFsEntries;
#endif
      } else {
#if MESH_WARM_RX_REFRESH
        if(_warm_refresh_tracking) _warm_refresh_step=WarmRxRefresh::Step::Standby;
#endif
        rc = alreadyAwake
            ? SX1262::standby(RADIOLIB_SX126X_STANDBY_XOSC, false)
            : _coldStandby ? SX1262::standby(RADIOLIB_SX126X_STANDBY_RC) : SX1262::standby();
      }
      if (rc == RADIOLIB_ERR_NONE) rc = restoreTcxoAfterSleep();
      if (rc != RADIOLIB_ERR_NONE) _coldStandby = true;
      _profileSwitch.standbyResult(rc);
      return rc;
    }
    int16_t standby(uint8_t mode) override {
#if MESH_RADIO_TRACE_ENABLED
      traceOperation(mesh::radiotrace::Reconfigure);
#endif
      _profileSwitch.invalidate();
      int16_t rc = SX1262::standby(mode);
      if (rc == RADIOLIB_ERR_NONE) rc = restoreTcxoAfterSleep();
      if (mode == RADIOLIB_SX126X_STANDBY_RC || rc != RADIOLIB_ERR_NONE) _coldStandby = true;
      _profileSwitch.standbyResult(rc);
      return rc;
    }
    // SetSleep is only valid from standby (SX1261/2 datasheet 13.1.1).
    // ResetAGC may call us directly from RX. Use RC for sleep entry/wake,
    // retaining the requested warm policy for subsequent established RX.
    int16_t sleep() override { return sleep(true); }
    int16_t sleep(bool retainConfig) {
#if MC_SX1262_PRAM_RETUNE
      _presets.sleep();
#endif
#if MESH_RADIO_TRACE_ENABLED
      traceOperation(mesh::radiotrace::Recovery);
#endif
      _profileSwitch.invalidate();
      _coldStandby = true;
      int16_t rc = SX1262::standby(RADIOLIB_SX126X_STANDBY_RC);
#if MESH_SX1262_TCXO
      if (rc == RADIOLIB_ERR_NONE) rc = finishDutyClock();
      if (rc != RADIOLIB_ERR_NONE) return rc;
#endif
      _tcxoWakePending = tcxoVoltage > 0.0f;
      return rc == RADIOLIB_ERR_NONE ? SX1262::sleep(retainConfig) : rc;
    }
    int16_t reset(bool verify = true) {
#if MC_SX1262_PRAM_RETUNE
      _presets.reset();
#endif
#if MESH_RADIO_TRACE_ENABLED
      traceOperation(mesh::radiotrace::Recovery);
#endif
      _profileSwitch.invalidate(); _coldStandby = true; _tcxoWakePending = false;
#if MESH_SX1262_TCXO
      mesh::tcxo::state().restore = false;
#endif
      return SX1262::reset(verify);
    }
    int16_t stageMode(RadioModeType_t mode, RadioModeConfig_t* cfg) override {
#if MESH_RADIO_TRACE_ENABLED
      traceOperation(mode == RADIOLIB_RADIO_MODE_TX ? mesh::radiotrace::Transmit : mesh::radiotrace::Rearm);
#endif
      // All ordinary RX/TX staging rebuilds hardware state. In particular TX
      // changes IRQ mapping, packet length and buffer contents/base settings.
      _profileSwitch.invalidate();
      return SX1262::stageMode(mode, cfg);
    }
    int16_t setPreambleLength(size_t symbols) override {
      if (_profileSwitch.canResumeFast()) {
        // The owned hop will commit the complete packet tuple once, in RX
        // resume. A failed hop discards this capability before rollback.
        preambleLengthLoRa = symbols;
        return RADIOLIB_ERR_NONE;
      }
      _profileSwitch.invalidatePacket();
      return SX1262::setPreambleLength(symbols);
    }

    // Ordinary packet setters may rewrite the hardware even when the LoRa
    // software fields later return to their old values. Never reuse an RX
    // acknowledgement across them, including when a setter reports failure.
    int16_t setCRC(uint8_t len, uint16_t initial = 0x1D0F,
                   uint16_t polynomial = 0x1021, bool inverted = true) {
      _profileSwitch.invalidatePacket();
      return SX1262::setCRC(len, initial, polynomial, inverted);
    }
    int16_t implicitHeader(size_t len) {
      _profileSwitch.invalidatePacket();
      return SX1262::implicitHeader(len);
    }
    int16_t explicitHeader() {
      _profileSwitch.invalidatePacket();
      return SX1262::explicitHeader();
    }
    int16_t invertIQ(bool enable) override {
      _profileSwitch.invalidatePacket();
      return SX1262::invertIQ(enable);
    }

    // MeshCore and Meshtext share CRC-on, explicit-header, normal-IQ LoRa
    // packet settings. Only an acknowledged owned RX-to-RX hop may stage
    // these fields: startReceive() then commits one complete packet tuple,
    // including RadioLib's fixInvertedIQ register workaround, before SetRx.
    // Ordinary setup/TX/CAD/sleep/recovery retains the normal setter path.
    int16_t setProfileProtocol(uint8_t syncWord) {
      const bool stage = _profileSwitch.canResumeFast();
      const int16_t rc = SX1262::setSyncWord(syncWord);
      if (rc != RADIOLIB_ERR_NONE) {
        _profileSwitch.packetResult(rc, preambleLengthLoRa, crcTypeLoRa,
                                   implicitLen, headerType, invertIQEnabled);
        return rc;
      }
      if (!stage) {
        int16_t state = setCRC(1);
        if (state == RADIOLIB_ERR_NONE) state = explicitHeader();
        if (state == RADIOLIB_ERR_NONE) state = invertIQ(false);
        return state;
      }

      crcTypeLoRa = RADIOLIB_SX126X_LORA_CRC_ON;
      implicitLen = 0xff; // RadioLib explicitHeader() default receive length.
      headerType = RADIOLIB_SX126X_LORA_HEADER_EXPLICIT;
      invertIQEnabled = RADIOLIB_SX126X_LORA_IQ_STANDARD;
      // Even an unchanged software tuple must be acknowledged once after the
      // protocol write. Failed packet/IQ-workaround/SetRx commands revoke the
      // owned context; the wrapper restores the old protocol with full setup.
      _profileSwitch.invalidatePacket();
      return RADIOLIB_ERR_NONE;
    }

    // Ordinary setters can change hardware or leave RadioLib's fields updated
    // after a failed write. They cannot preserve our acknowledged hop tuple.
    int16_t setBandwidth(float bw) override {
      _profileSwitch.invalidateModulation();
      return SX1262::setBandwidth(bw);
    }
    int16_t setSpreadingFactor(uint8_t sf) override {
      _profileSwitch.invalidateModulation();
      return SX1262::setSpreadingFactor(sf);
    }
    int16_t setCodingRate(uint8_t cr, bool longInterleave = false) {
      _profileSwitch.invalidateModulation();
      return SX1262::setCodingRate(cr, longInterleave);
    }
    int16_t forceLDRO(bool enabled) {
      _profileSwitch.invalidateModulation();
      return SX1262::forceLDRO(enabled);
    }

    // Apply one complete LoRa modulation tuple instead of three separate
    // SetModulationParams commands. Keep RadioLib's caches and automatic LDRO
    // calculation consistent with its ordinary SF/BW/CR setters. Caller must
    // own a safe standby/reconfigure window, just as for those setters.
    MC_RADIO_FAST_CODE_ATTR int16_t setLoRaModulationParams(float bw, uint8_t sf, uint8_t cr) {
      if (sf < 5 || sf > 12) return RADIOLIB_ERR_INVALID_SPREADING_FACTOR;
      if (cr < 4 || cr > 8) return RADIOLIB_ERR_INVALID_CODING_RATE;
      if (!isfinite(bw)) return RADIOLIB_ERR_INVALID_BANDWIDTH;
      static constexpr float bandwidths[] = {7.8f, 10.4f, 15.6f, 20.8f, 31.25f,
                                             41.7f, 62.5f, 125.0f, 250.0f, 500.0f};
      static constexpr uint8_t codes[] = {
        RADIOLIB_SX126X_LORA_BW_7_8, RADIOLIB_SX126X_LORA_BW_10_4,
        RADIOLIB_SX126X_LORA_BW_15_6, RADIOLIB_SX126X_LORA_BW_20_8,
        RADIOLIB_SX126X_LORA_BW_31_25, RADIOLIB_SX126X_LORA_BW_41_7,
        RADIOLIB_SX126X_LORA_BW_62_5, RADIOLIB_SX126X_LORA_BW_125_0,
        RADIOLIB_SX126X_LORA_BW_250_0, RADIOLIB_SX126X_LORA_BW_500_0};
      size_t index = 0;
      while (index < sizeof(bandwidths) / sizeof(bandwidths[0])
          && fabsf(bw - bandwidths[index]) >= 0.01f) ++index;
      if (index == sizeof(bandwidths) / sizeof(bandwidths[0])) {
        return RADIOLIB_ERR_INVALID_BANDWIDTH;
      }
      bool queryModem = true;
#if MC_SX1262_FAST_MODEM_CACHE || defined(MC_SX1262_HIL)
      bool reuseModem = (getProfileSwitchFeatures() & mesh::RadioSwitchTuning::Modem) != 0;
#ifdef MC_SX1262_HIL
      reuseModem = reuseModem && hilSkipConfirmedModemQuery;
#endif
      // rxValid is established only after full RX setup confirms LoRa, or by
      // resuming that same owned context. A successful owned standby, warm
      // oscillator and continuous RX are required. TX/CAD staging, ordinary
      // standby, sleep, reset, duty cycling and command errors revoke it.
      // A caller using base-qualified GODMODE/raw SPI to change packet type
      // must revoke ownership first, just as for the packet/IQ caches.
      queryModem = !reuseModem || !_profileSwitch.canResumeFast();
#ifdef MC_SX1262_HIL
      if (!queryModem) ++hilModemQuerySkips;
#endif
#endif
      if (queryModem && getPacketType() != RADIOLIB_SX126X_PACKET_TYPE_LORA) {
        _profileSwitch.invalidate();
        return RADIOLIB_ERR_WRONG_MODEM;
      }

      // Match the effective on-wire LDRO value, not merely the auto/manual
      // policy. autoLDRO() changes policy without writing the chip; SF/BW can
      // change its computed value. Keep the pinned RadioLib >=16 ms rule.
      const uint8_t effectiveLdro = ldroAuto
          ? ((float(uint32_t(1) << sf) / bw) >= 16.0f ? 1 : 0)
          : ldrOptimize;
      const bool unchanged = (_profileSwitchFeatures & mesh::RadioSwitchTuning::Batch)
          && _profileSwitch.matchesModulation(
          sf, codes[index], cr - 4, effectiveLdro);
      const auto oldSf = spreadingFactor;
      const auto oldBw = bandwidth;
      const auto oldBwKhz = bandwidthKhz;
      const auto oldCr = codingRate;
      const auto oldLdro = ldrOptimize;
      spreadingFactor = sf;
      bandwidth = codes[index];
      bandwidthKhz = bw;
      codingRate = cr - 4;  // ordinary LoRa CR, not long-interleaving encoding
      if (unchanged) {
        ldrOptimize = effectiveLdro;
        return RADIOLIB_ERR_NONE;  // no SetModulationParams (0x8B) needed
      }
      const int16_t state = setModulationParams(sf, bandwidth, codingRate, ldrOptimize);
      _profileSwitch.modulationResult(state, sf, bandwidth, codingRate, ldrOptimize);
      if (state != RADIOLIB_ERR_NONE) {
        // The wrapper restores the physical tuple after a failed command.
        // Do not publish a new software tuple when hardware success is unknown.
        spreadingFactor = oldSf;
        bandwidth = oldBw;
        bandwidthKhz = oldBwKhz;
        codingRate = oldCr;
        ldrOptimize = oldLdro;
      }
      return state;
    }

    // Apply the measured TCXO delay on every initialization, including recovery.
    int16_t begin(float freq = 434.0, float bw = 125.0, uint8_t sf = 9, uint8_t cr = 7,
                  uint8_t syncWord = RADIOLIB_SX126X_SYNC_WORD_PRIVATE, int8_t power = 10,
                  uint16_t preambleLength = 8, float tcxoVoltage = 1.6,
                  bool useRegulatorLDO = false) {
      useRegulatorLDO = _regulator.beginInitialization(useRegulatorLDO
          ? mesh::power::RegulatorMode::Ldo : mesh::power::RegulatorMode::Dcdc)
          == mesh::power::RegulatorMode::Ldo;
      MESH_DEBUG_PRINTLN("SX1262 regulator requested: %s", useRegulatorLDO ? "LDO" : "DC-DC");
      _profileSwitch.invalidate();
      // A held dual-profile oscillator must not be selected during reset or
      // setup, before DIO3/TCXO configuration has been restored. Restore the
      // software standby policy on both success and failure; only subsequent
      // standby/RX commands can actually turn the oscillator back on.
      const bool savedStandbyXosc = standbyXOSC;
      _coldStandby = true;
      _tcxoWakePending = false;
      standbyXOSC = false;
      int16_t state = SX1262::begin(freq, bw, sf, cr, syncWord, power, preambleLength,
                                    tcxoVoltage, useRegulatorLDO);
      if (state == RADIOLIB_ERR_NONE) state = applyMeshCoreTcxoDelay();
      standbyXOSC = savedStandbyXosc;
      return _regulator.finishInitialization(state);
    }

    // The GFSK reset used by Morse must retain the same boot choice and must
    // invalidate reported active state when native initialization fails.
    int16_t beginFSK(float freq = 434.0, float br = 4.8, float freqDev = 5.0,
                     float rxBw = 156.2, int8_t power = 10, uint16_t preambleLength = 16,
                     float tcxoVoltage = 1.6, bool useRegulatorLDO = false) override {
      useRegulatorLDO = _regulator.beginInitialization(useRegulatorLDO
          ? mesh::power::RegulatorMode::Ldo : mesh::power::RegulatorMode::Dcdc)
          == mesh::power::RegulatorMode::Ldo;
      const int16_t status = SX1262::beginFSK(freq, br, freqDev, rxBw, power,
          preambleLength, tcxoVoltage, useRegulatorLDO);
      return _regulator.finishInitialization(status);
    }

    // Read tcxoVoltage back from the chip object rather than from the argument:
    // begin() zeroes it when it falls back to an XTAL, and re-asserting a TCXO
    // supply on DIO3 for a board that has none would be worse than a long delay.
    int16_t applyMeshCoreTcxoDelay() {
#if MESH_SX1262_TCXO
      mesh::tcxo::state().initialize(tcxoVoltage > 0.0f);
      if (tcxoVoltage <= 0.0f) return RADIOLIB_ERR_NONE;
      int16_t state = setTCXO(tcxoVoltage, mesh::tcxo::normalUs);
#else
      if (tcxoVoltage <= 0.0f) return RADIOLIB_ERR_NONE;
      int16_t state = setTCXO(tcxoVoltage, SX1262_TCXO_DELAY_US);
#endif
      RADIOLIB_ASSERT(state);
      state = calibrate(RADIOLIB_SX126X_CALIBRATE_ALL);
      RADIOLIB_ASSERT(state);
      delay(50);
#if MESH_SX1262_TCXO
      return testClockStart();
#else
      return RADIOLIB_ERR_NONE;
#endif
    }

    // MeshCore keeps the SX1262 in LoRa mode. Use RadioLib's cached modem
    // parameters instead of issuing GetPacketType while RX duty cycling may
    // have the chip asleep. A failed live query otherwise becomes an encoded
    // negative error in the unsigned time-on-air result and can stall TX.
    MC_RADIO_FAST_CODE_ATTR RadioLibTime_t getTimeOnAir(size_t len) override {
      uint8_t cr = this->codingRate;
      // RadioLib stores ordinary CR 4/4 through 4/8 as 0-4. Long-interleaving
      // CR values 0-4 and 5-7 map to the same time-on-air denominators.
      if (cr < 5) {
        cr += 4;
      } else if (cr == 7) {
        cr += 1;
      }

      DataRate_t data_rate = {};
      data_rate.lora.spreadingFactor = this->spreadingFactor;
      data_rate.lora.bandwidth = this->bandwidthKhz;
      data_rate.lora.codingRate = cr;

      PacketConfig_t packet_config = {};
      packet_config.lora.preambleLength = this->preambleLengthLoRa;
      packet_config.lora.crcEnabled = (bool)this->crcTypeLoRa;
      packet_config.lora.implicitHeader =
          this->headerType == RADIOLIB_SX126X_LORA_HEADER_IMPLICIT;
      packet_config.lora.ldrOptimize = (bool)this->ldrOptimize;

      return SX126x::calculateTimeOnAir(
          ModemType_t::RADIOLIB_MODEM_LORA, data_rate, packet_config, len);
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

  #ifdef SX126X_USE_REGULATOR_LDO
      constexpr bool useRegulatorLDO = SX126X_USE_REGULATOR_LDO;
  #else
      constexpr bool useRegulatorLDO = false;
  #endif

  #if defined(STATION_G3_ESP32)
      // Reinitialization/watchdog recovery must keep the boot-selected slot;
      // the build's historical slot macros are not the live SPI routing.
      if (spi) {
        const auto& pins = station_g3::activePins();
        spi->begin(pins.sck, pins.miso, pins.mosi);
      }
  #elif defined(P_LORA_SCLK)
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
      int status = begin(LORA_FREQ, LORA_BW, LORA_SF, cr, RADIOLIB_SX126X_SYNC_WORD_PRIVATE, LORA_TX_POWER, 16, tcxo, useRegulatorLDO);
      if (status != RADIOLIB_ERR_NONE) {
#if defined(SX126X_ALLOW_RECOVERABLE_INIT_STATUS) && SX126X_ALLOW_RECOVERABLE_INIT_STATUS
        // Some SX1262 modules report a transient command status after the
        // chip has already answered its identity probe. Continue configuring
        // those devices; an absent chip or a hard command failure is fatal.
        if (status == RADIOLIB_ERR_CHIP_NOT_FOUND
            || status == RADIOLIB_ERR_SPI_CMD_FAILED) {
          mesh::usbLoggingPort().print("ERROR: radio init failed: ");
          mesh::usbLoggingPort().println(status);
          return false;
        }
        mesh::usbLoggingPort().print("WARN: recoverable radio init status: ");
        mesh::usbLoggingPort().println(status);
#else
        mesh::usbLoggingPort().print("ERROR: radio init failed: ");
        mesh::usbLoggingPort().println(status);
        return false;  // fail
#endif
      }

      // MeshCore configures the DIO3 TCXO delay and the RX duty-cycle
      // command adds another 1 ms for sleep/wake transitions. If begin()
      // fell back to a crystal, only the fixed 1 ms transition remains. Use
      // RadioLib's resolved oscillator mode: it only falls back after reading
      // the SX126x XOSC_START_ERR device flag, not for an arbitrary SPI error.
      _rxDutyCycleTransitionUs = this->tcxoDelay + 1000UL;
    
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

      // Retain the selected workaround and gain through warm sleep and RXPS.
      if (applyAgcLockupFix() != RADIOLIB_ERR_NONE) return false;

      MESH_DEBUG_PRINTLN("SX1262 status=0x%02X device_errors=0x%04X", getStatus(), getDeviceErrors());

      return true;  // success
    }

    int16_t startReceiveDutyCycle(uint32_t rxPeriod, uint32_t sleepPeriod,
                                  RadioLibIrqFlags_t irqFlags = RADIOLIB_IRQ_RX_DEFAULT_FLAGS,
                                  RadioLibIrqFlags_t irqMask = RADIOLIB_IRQ_RX_DEFAULT_MASK) {
#if MC_SX1262_PRAM_RETUNE
      _presets.sleep();
#endif
#if MESH_RADIO_TRACE_ENABLED
      const bool tracing = mesh::radiotrace::trace().pending();
      const uint64_t trace_before = tracing ? mesh::radiotrace::nowUs() : 0;
      if (tracing) traceOperation(mesh::radiotrace::Rearm);
#endif
      _profileSwitch.invalidate();
      _coldStandby = true;
#if MESH_SX1262_TCXO
      int16_t state = prepareDutyClock();
      if (state == RADIOLIB_ERR_NONE)
        state = SX1262::startReceiveDutyCycle(rxPeriod, sleepPeriod, irqFlags, irqMask);
      // RadioLib stages RX through standby. Only subsequent standbys leave
      // duty cycling, including failures, TX, and direct reconfiguration.
      mesh::tcxo::state().restore = mesh::tcxo::state().present;
#else
      int16_t state = SX1262::startReceiveDutyCycle(rxPeriod, sleepPeriod, irqFlags, irqMask);
#endif
      if (state == RADIOLIB_ERR_NONE && !_rx_ps_rf_rx_disabled) {
        // RadioLib stages RX duty-cycle through standby, which leaves a
        // host-controlled RXEN switch in IDLE. Keep the receive path enabled
        // while the SX1262 alternates between its RX and sleep windows.
        this->mod->setRfSwitchState(Module::MODE_RX);
      }
      if (state == RADIOLIB_ERR_NONE) {
        _activityAt = 0;
        _headerSeen = false;
      }
#if MESH_RADIO_TRACE_ENABLED
      if (tracing) mesh::radiotrace::trace().receiveEntry(static_cast<PhysicalLayer*>(this),
          trace_before, mesh::radiotrace::nowUs(), state);
#endif
      return state;
    }

    void setRxPowerSavingRfRxDisabled(bool disabled) {
      _rx_ps_rf_rx_disabled = disabled;
    }

    bool isRxPowerSavingRfRxDisabled() const {
      return _rx_ps_rf_rx_disabled;
    }

    // Select whether a host-controlled RXEN pin is asserted in receive mode.
    // Some FEM modules (notably the LilyGo T-Beam 1W XY16P35) expose their
    // external LNA supply on RXEN while DIO2 independently selects the RF
    // switch.  Swapping RadioLib's table keeps the requested state intact
    // across RX, CAD, TX, standby, and duty-cycle transitions; a one-shot
    // digitalWrite() would be overwritten on the next mode change.
    bool setExternalRxLnaEnabled(bool enabled) {
    #if defined(SX126X_RXEN)
      #if defined(SX126X_TXEN)
        static constexpr uint32_t tx_en = SX126X_TXEN;
      #else
        static constexpr uint32_t tx_en = RADIOLIB_NC;
      #endif

      static const uint32_t pins[Module::RFSWITCH_MAX_PINS] = {
        SX126X_RXEN, tx_en, RADIOLIB_NC, RADIOLIB_NC, RADIOLIB_NC,
      };
      static const Module::RfSwitchMode_t lna_disabled_table[] = {
        { Module::MODE_IDLE, { LOW, LOW } },
        { Module::MODE_RX,   { LOW, LOW } },
        { Module::MODE_TX,   { LOW, HIGH } },
        END_OF_MODE_TABLE,
      };

      if (enabled) {
        // Restore RadioLib's standard RXEN/TXEN behavior exactly.
        setRfSwitchPins(SX126X_RXEN, tx_en);
      } else {
        this->mod->setRfSwitchTable(pins, lna_disabled_table);
      }
      return true;
    #else
      (void)enabled;
      return false;
    #endif
    }

    // BUSY high means the chip is asleep (RX duty-cycle sleep window) or mid
    // command; any SPI access would stall until the chip's next listen window.
    MC_RADIO_FAST_CODE_ATTR bool isChipBusy() {
      uint32_t busy = this->mod->getGpio();
      return busy != RADIOLIB_NC && this->mod->hal->digitalRead(busy);
    }

    // RadioLib waits without a deadline for BUSY to fall after SetTx. A radio
    // fault there blocks the entire main loop until the MCU watchdog reboots
    // the node. Keep the normal launch behavior, but return the same timeout
    // used by bounded RadioLib SPI waits so the wrapper can reset the radio.
    int16_t launchMode() override {
      if (this->stagedMode != RADIOLIB_RADIO_MODE_TX) {
        return SX1262::launchMode();
      }

      this->mod->setRfSwitchState(this->txMode);
#if MESH_RADIO_TRACE_ENABLED
      const bool tracing = mesh::radiotrace::trace().pending();
      const uint64_t trace_before = tracing ? mesh::radiotrace::nowUs() : 0;
      if (tracing) mesh::radiotrace::trace().transmitLaunchBegin(static_cast<PhysicalLayer*>(this), trace_before);
#endif
      int16_t state = this->setTx(RADIOLIB_SX126X_TX_TIMEOUT_NONE);
#if MESH_RADIO_TRACE_ENABLED
      const uint64_t trace_after = tracing ? mesh::radiotrace::nowUs() : 0;
#endif
      if (state != RADIOLIB_ERR_NONE) {
#if MESH_RADIO_TRACE_ENABLED
        if (tracing) mesh::radiotrace::trace().transmitLaunch(static_cast<PhysicalLayer*>(this),
            trace_before, trace_after, 0, state);
#endif
        this->stagedMode = RADIOLIB_RADIO_MODE_NONE;
        return state;
      }

      const RadioLibTime_t started = this->mod->hal->millis();
      while (isChipBusy()) {
        this->mod->hal->yield();
        if (this->mod->hal->millis() - started >= SX126X_TX_BUSY_TIMEOUT_MS) {
#if MESH_RADIO_TRACE_ENABLED
          if (tracing) mesh::radiotrace::trace().transmitLaunch(static_cast<PhysicalLayer*>(this),
              trace_before, trace_after, 0, RADIOLIB_ERR_SPI_CMD_TIMEOUT);
#endif
          this->stagedMode = RADIOLIB_RADIO_MODE_NONE;
          return RADIOLIB_ERR_SPI_CMD_TIMEOUT;
        }
      }

#if MESH_RADIO_TRACE_ENABLED
      if (tracing) {
        const uint64_t after = mesh::radiotrace::nowUs();
        mesh::radiotrace::trace().transmitLaunch(static_cast<PhysicalLayer*>(this), trace_before, trace_after, after, RADIOLIB_ERR_NONE);
      }
#endif
      this->stagedMode = RADIOLIB_RADIO_MODE_NONE;
      return RADIOLIB_ERR_NONE;
    }

#if MC_SX1262_FAST_IQ_CACHE || defined(MC_SX1262_HIL)
    // Firmware-level direct register/packet writes are not an acknowledged
    // owned RX tuple, even when they fail or restore the same software IQ.
    int16_t writeRegister(uint16_t address, const uint8_t* data, uint8_t size) {
      _profileSwitch.invalidatePacket();
      return SX1262::writeRegister(address, data, size);
    }
    int16_t setPacketParams(uint16_t preamble, uint8_t crc, uint8_t payload,
                            uint8_t header, uint8_t iq) {
      _profileSwitch.invalidatePacket();
      return SX1262::setPacketParams(preamble, crc, payload, header, iq);
    }
  private:
    int16_t writeProfilePacketParams(bool reuseIq) {
      if (!reuseIq) {
        return setPacketParams(preambleLengthLoRa, crcTypeLoRa, implicitLen,
                               headerType, invertIQEnabled);
      }
      // Only the acknowledged IQ workaround is retained. A changed preamble
      // still needs the COMPLETE ordinary SetPacketParams command. Preserve
      // its on-wire field order and Module BUSY/status/error handling.
      const uint8_t data[] = {
          static_cast<uint8_t>(preambleLengthLoRa >> 8),
          static_cast<uint8_t>(preambleLengthLoRa), headerType,
          static_cast<uint8_t>(implicitLen),
          crcTypeLoRa, invertIQEnabled};
      return getMod()->SPIwriteStream(RADIOLIB_SX126X_CMD_SET_PACKET_PARAMS,
                                     data, sizeof(data));
    }
  public:
#endif

    MC_RADIO_FAST_CODE_ATTR int16_t startReceive() override {
#if MESH_RADIO_TRACE_ENABLED
      const bool tracing = mesh::radiotrace::trace().pending();
      const uint64_t trace_before = tracing ? mesh::radiotrace::nowUs() : 0;
      if (tracing) traceOperation(mesh::radiotrace::Rearm);
#endif
      if (_profileSwitch.canResumeFast()) {
        // Existing continuous RX already established buffer bases and the
        // MeshCore IRQ map (including preamble detection). No TX/CAD/sleep/
        // reset/staging may intervene without revoking that context.
        bool skipPacket = (getProfileSwitchFeatures() & mesh::RadioSwitchTuning::Packet) != 0;
#ifdef MC_SX1262_HIL
        skipPacket = skipPacket && hilSkipUnchangedPacket;
#endif
        skipPacket = skipPacket && _profileSwitch.matchesPacket(
            preambleLengthLoRa, crcTypeLoRa, implicitLen,
            headerType, invertIQEnabled);
#if MC_SX1262_FAST_IQ_CACHE || defined(MC_SX1262_HIL)
        bool reuseIq = (getProfileSwitchFeatures() & mesh::RadioSwitchTuning::Iq) != 0;
#ifdef MC_SX1262_HIL
        reuseIq = reuseIq && hilSkipUnchangedIq;
#endif
        // Capture this capability BEFORE revoking rxValid for the command
        // sequence. Packet/IQ setters, protocol changes, sleep, reset, TX/CAD,
        // duty cycling and command failures revoke the acknowledged tuple.
        reuseIq = reuseIq && _profileSwitch.matchesPacketIq(invertIQEnabled);
#endif
        _profileSwitch.rxValid = false;  // fail closed on any command error
#if MESH_WARM_RX_REFRESH
        if(_warm_refresh_tracking) _warm_refresh_step=WarmRxRefresh::Step::ClearIrq;
#endif
        int16_t rc = clearIrqStatus();
#ifdef MC_SX1262_HIL
        if (rc == RADIOLIB_ERR_NONE && skipPacket) ++hilPacketSkips;
#endif
        if (rc == RADIOLIB_ERR_NONE && !skipPacket) {
#if MC_SX1262_FAST_IQ_CACHE || defined(MC_SX1262_HIL)
          rc = writeProfilePacketParams(reuseIq);
#ifdef MC_SX1262_HIL
          if (rc == RADIOLIB_ERR_NONE && reuseIq) ++hilIqWorkaroundSkips;
#endif
#else
          rc = setPacketParams(preambleLengthLoRa, crcTypeLoRa, implicitLen,
                               headerType, invertIQEnabled);
#endif
          _profileSwitch.packetResult(rc, preambleLengthLoRa, crcTypeLoRa,
                                      implicitLen, headerType, invertIQEnabled);
        }
        if (rc == RADIOLIB_ERR_NONE) {
#if MESH_WARM_RX_REFRESH
          if(_warm_refresh_tracking) _warm_refresh_step=WarmRxRefresh::Step::SetRx;
#endif
          rxTimeout = RADIOLIB_SX126X_RX_TIMEOUT_INF;
          getMod()->setRfSwitchState(Module::MODE_RX);
          rc = setRx(rxTimeout);  // original BUSY waits and status checks
#if MESH_WARM_RX_REFRESH
          if(_warm_refresh_tracking) _warm_refresh_returned_us=static_cast<uint32_t>(micros());
#endif
        }
        stagedMode = RADIOLIB_RADIO_MODE_NONE;
        if (rc == RADIOLIB_ERR_NONE) {
          ++_profileFastResumes;
          _activityAt = 0;
          _headerSeen = false;
        }
        _coldStandby = rc != RADIOLIB_ERR_NONE;
        _profileSwitch.rxResult(rc, true);
#if MESH_RADIO_TRACE_ENABLED
        if (tracing) mesh::radiotrace::trace().receiveEntry(static_cast<PhysicalLayer*>(this),
            trace_before, mesh::radiotrace::nowUs(), rc);
#endif
        return rc;
      }
      // Make preamble detection visible to CAD while retaining RadioLib's
      // normal RX-complete and error events.
      const int16_t rc = SX1262::startReceive(
          RADIOLIB_SX126X_RX_TIMEOUT_INF,
          RADIOLIB_IRQ_RX_DEFAULT_FLAGS | (1UL << RADIOLIB_IRQ_PREAMBLE_DETECTED),
          RADIOLIB_IRQ_RX_DEFAULT_MASK, 0);
      // Acknowledged RX entry cleared the previous hardware IRQs. Its local
      // activity latches must not classify the next packet as old activity.
      if (rc == RADIOLIB_ERR_NONE) {
        _activityAt = 0;
        _headerSeen = false;
      }
      const bool reusable = rc == RADIOLIB_ERR_NONE && _profileSwitch.enabled
          && getPacketType() == RADIOLIB_SX126X_PACKET_TYPE_LORA;
      _coldStandby = rc != RADIOLIB_ERR_NONE;
      _profileSwitch.rxResult(rc, reusable);
      if (rc == RADIOLIB_ERR_NONE && reusable) {
        _profileSwitch.packetResult(rc, preambleLengthLoRa, crcTypeLoRa,
                                    implicitLen, headerType, invertIQEnabled);
      }
#if MESH_RADIO_TRACE_ENABLED
      if (tracing) mesh::radiotrace::trace().receiveEntry(static_cast<PhysicalLayer*>(this),
          trace_before, mesh::radiotrace::nowUs(), rc);
#endif
      return rc;
    }

#if MESH_RADIO_TRACE_ENABLED
    uint32_t getIrqFlags() override {
      // Preserve the existing transaction and return bytes, including its
      // legacy error behavior. Only the trace retains the checked SPI result;
      // an unverified zero must never become an event-time lower bound.
      const bool tracing = mesh::radiotrace::trace().pending();
      const uint64_t before = tracing ? mesh::radiotrace::nowUs() : 0;
      uint8_t data[] = {0, 0};
      const int16_t result = this->mod->SPIreadStream(RADIOLIB_SX126X_CMD_GET_IRQ_STATUS, data, 2);
      const uint32_t irq = (uint32_t(data[0]) << 8) | data[1];
      if (tracing) mesh::radiotrace::trace().irq(static_cast<PhysicalLayer*>(this),
          before, mesh::radiotrace::nowUs(), result, irq);
      return irq;
    }
#endif

    MC_RADIO_FAST_CODE_ATTR bool isReceiving() {
#if MESH_RADIO_TRACE_ENABLED
      const bool tracing = mesh::radiotrace::trace().pending();
      const uint64_t trace_before = tracing ? mesh::radiotrace::nowUs() : 0;
      const auto observed = [this, tracing, trace_before](bool held, bool header, mesh::radiotrace::Reason reason) {
        if (tracing) mesh::radiotrace::trace().activity(static_cast<PhysicalLayer*>(this),
            trace_before, mesh::radiotrace::nowUs(), held, header, reason);
        return held;
      };
#endif
      if (isChipBusy()) {
#if MESH_RADIO_TRACE_ENABLED
        return observed(false, false, mesh::radiotrace::FlagsCleared);
#else
        return false;   // asleep, cannot be mid-receive
#endif
      }

      uint32_t irq = getIrqFlags();
      bool preamble = irq & RADIOLIB_SX126X_IRQ_PREAMBLE_DETECTED; // bit 2
      bool header   = irq & RADIOLIB_SX126X_IRQ_HEADER_VALID;      // bit 4
      bool hdrErr   = irq & RADIOLIB_SX126X_IRQ_HEADER_ERR;        // bit 5
      uint32_t now  = millis();
      // Continuous RX can latch a previous header error without RX_DONE.
      // Match RadioLib's SX126x::readData and protect the newer valid header.
      if (hdrErr && !header) {
        clearIrqFlags(RADIOLIB_SX126X_IRQ_PREAMBLE_DETECTED | RADIOLIB_SX126X_IRQ_HEADER_ERR | RADIOLIB_SX126X_IRQ_SYNC_WORD_VALID);
        _activityAt = 0;
        _headerSeen = false;
#if MESH_RADIO_TRACE_ENABLED
        return observed(false, false, mesh::radiotrace::HeaderError);
#else
        return false;
#endif
      }
      if (!header && _headerSeen) {
        // The next preamble may already be present in this same sample.
        _activityAt = 0;
        _headerSeen = false;
      }
      if (header) {
        if (!_headerSeen) { _headerSeen = true; _activityAt = now; };
        if (now - _activityAt > _maxPayloadMillis) {
          MESH_DEBUG_PRINTLN("Clearing header IRQ after %ums", _maxPayloadMillis);
          clearIrqFlags(RADIOLIB_SX126X_IRQ_PREAMBLE_DETECTED | RADIOLIB_SX126X_IRQ_HEADER_VALID | RADIOLIB_SX126X_IRQ_HEADER_ERR | RADIOLIB_SX126X_IRQ_SYNC_WORD_VALID);
          _activityAt = 0; _headerSeen = false;
#if MESH_RADIO_TRACE_ENABLED
          return observed(false, true, mesh::radiotrace::PayloadExpired);
#else
          return false;
#endif
        }
#if MESH_RADIO_TRACE_ENABLED
        return observed(true, true, mesh::radiotrace::None);
#else
        return true;
#endif
      }

      if (preamble) {
        if (_activityAt == 0) _activityAt = now;
        if (now - _activityAt > _preambleMillis) {
          clearIrqFlags(RADIOLIB_SX126X_IRQ_PREAMBLE_DETECTED);
          _activityAt = 0;
          MESH_DEBUG_PRINTLN("Clearing preamble IRQ after %ums", _preambleMillis);

#if MESH_RADIO_TRACE_ENABLED
          return observed(false, false, mesh::radiotrace::PreambleExpired);
#else
          return false;
#endif
        }
#if MESH_RADIO_TRACE_ENABLED
        return observed(true, false, mesh::radiotrace::None);
#else
        return true;
#endif
      }
      _activityAt = 0; _headerSeen = false;
#if MESH_RADIO_TRACE_ENABLED
      return observed(false, false, mesh::radiotrace::FlagsCleared);
#else
      return false;
#endif
    }

    bool canUseRxPowerSavingDutyCycle(uint32_t rx_us, uint32_t sleep_us) const {
#if MESH_SX1262_TCXO
      const uint32_t transition = mesh::tcxo::state().activeTransitionUs();
#else
      const uint32_t transition = _rxDutyCycleTransitionUs;
#endif
      return !rxPowerSavingUsesContinuousFallback(rx_us, sleep_us)
          && canStartRxPowerSavingDutyCycle(
              rx_us, sleep_us, transition);
    }

    // PowerSaving variant
    // SetLoRaSymbNumTimeout; 0 turns it off. Like LoRaMac-node, a nonzero count
    // is also written straight to the sync timeout register.
    int16_t setRxSymbolTimeout(uint8_t symbols) {
      const SX1262SymbolTimeout timeout = sx1262SymbolTimeout(symbols);
      int16_t state = this->mod->SPIwriteStream(RADIOLIB_SX126X_CMD_SET_LORA_SYMB_NUM_TIMEOUT,
                                                &timeout.count, 1);
      RADIOLIB_ASSERT(state);
      if (symbols == 0) return RADIOLIB_ERR_NONE;
      return writeRegister(RADIOLIB_SX126X_REG_LORA_SYNC_TIMEOUT, &timeout.reg, 1);
    }

    void setPreambleMillis(uint32_t preambleMillis) {
      _preambleMillis = preambleMillis;
      MESH_DEBUG_PRINTLN("Set _preambleMillis=%u", _preambleMillis);
    }
    void setMaxPayloadMillis(uint32_t payloadMillis) {
      _maxPayloadMillis = payloadMillis;
      MESH_DEBUG_PRINTLN("Set _maxPayloadMillis=%u", _maxPayloadMillis);
    }

    // Port of Semtech's sx126x_stop_rtc() (same registers as RadioLib's
    // fixImplicitTimeout / datasheet errata 15.3): after duty-cycle RX ends via
    // RxDone or SetStandby, the internal RTC keeps running and its pending
    // event can silently knock a subsequently started RX back to standby with
    // no IRQ, leaving the node deaf. Must be called before re-arming RX.
    int16_t stopRTC() {
      uint8_t rtcStop = 0x00;
      int16_t state = writeRegister(RADIOLIB_SX126X_REG_RTC_CTRL, &rtcStop, 1);
      RADIOLIB_ASSERT(state);

      uint8_t rtcEvent = 0;
      state = readRegister(RADIOLIB_SX126X_REG_EVENT_MASK, &rtcEvent, 1);
      RADIOLIB_ASSERT(state);

      rtcEvent |= 0x02;   // clear the RX timeout event
      return writeRegister(RADIOLIB_SX126X_REG_EVENT_MASK, &rtcEvent, 1);
    }

    bool getRxBoostedGainMode() {
      uint8_t rxGain = 0;
      // Never turn an SPI fault into an instruction to disable boost at AGC reset.
      if (readRegister(RADIOLIB_SX126X_REG_RX_GAIN, &rxGain, 1) == RADIOLIB_ERR_NONE) {
        if (rxGain == RADIOLIB_SX126X_RX_GAIN_BOOSTED) return true;
        if (rxGain == RADIOLIB_SX126X_RX_GAIN_POWER_SAVING) return false;
      }
      return rxBoostedGainMode;
    }
};
