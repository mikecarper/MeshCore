#pragma once

#include <Arduino.h>

#include "NoiseFloorEstimator.h"

#ifndef MC_AGESSAMAN_NOISE_FLOOR_EXACT
#define MC_AGESSAMAN_NOISE_FLOOR_EXACT 0
#endif
#if MC_AGESSAMAN_NOISE_FLOOR_EXACT
#include "AgessamanNoiseFloor.h"
#endif
#include "../TelemetryHistoryConfig.h"
#include "../CarrierTools.h"
#include "../RadioDirectionPolicy.h"

#include <Mesh.h>
#include <RadioLib.h>
#include <helpers/IdentityGeneration.h>
#include "CadTiming.h"
#include "RadioAirtime.h"
#if defined(USE_LR2021)
#include "PrimaryRadioApplyWait.h"
#endif
#include "RXPowerSaving.h"
#include "HilTxFrequencyGuard.h"
#include "ESP32RadioTrace.h"
#include "WarmRxRefresh.h"
#include "RxpsPulse.h"
#include "RxpsPulseScanLease.h"
#if defined(MESH_AGC_TIMING_DIAGNOSTICS) && MESH_AGC_TIMING_DIAGNOSTICS
#include "AGCTimingDiagnostics.h"
#endif
#if defined(STATION_G3_ESP32)
#include <StationG3RadioSlot.h>
#endif

// Fallback RX powersaving timings, only used until setRxPowerSaving() is called
// (begin() always applies the persisted values). The authoritative defaults live
// in RXPowerSaving.h as RX_POWERSAVING_DEFAULT_RX_US / _SLEEP_US and are
// delivered via NodePrefs; keep these mirrored.
#define RX_PS_FALLBACK_RX_US    65625UL
#define RX_PS_FALLBACK_SLEEP_US 60000UL

#ifdef USE_CC310_HW_CRYPTO
#include "../NRF52Crypto.h"
#endif
#ifdef ESP32_PLATFORM
#include "../ESP32TrueRandom.h"
#endif
struct PacketMillis {
  uint32_t preambleMillis;  // preamble-detect -> header-valid deadline
  uint32_t payloadMillis;   // header-valid   -> rx-done deadline
};

class RadioLibWrapper : public mesh::Radio {
public:
  bool isReceivingPacketForQuiet() { return isReceivingPacket(); }
  static constexpr bool SupportsRxPowerSaving = false;
protected:
#if MESH_OTA_GFSK_ENABLED && defined(ENABLE_OTA)
  const mesh::ota::gfsk::Profile* _ota_gfsk = nullptr;
  const mesh::ota::gfsk::Speed* _ota_gfsk_speed = nullptr;
  bool _ota_gfsk_restore_pending = false;
  bool _ota_gfsk_previous_temporary = false;
  uint32_t _ota_gfsk_restore_at = 0;
  struct GfskLedger {
    mesh::ota::gfsk::Airtime airtime;
    uint32_t sequence = 0, credit = 0, expires = 0;
    bool ready = false;
  };
  GfskLedger _gfsk_ledgers[mesh::ota::gfsk::DutyProfileCount];
  void* _gfsk_airtime_fs = nullptr;
  bool _gfsk_airtime_aged_out = false;
  virtual bool configureOtaGfsk(const mesh::ota::gfsk::Profile&, const mesh::ota::gfsk::Speed&, int8_t) { return false; }
  virtual int16_t pollOtaGfskReceive() { return 0; }
  template <typename Driver>
  bool configureOtaGfskPacket(Driver& radio, int8_t power) {
    uint8_t sync[] = {0x4d, 0xa7};
    return radio.setDataShaping(RADIOLIB_SHAPING_0_5) == RADIOLIB_ERR_NONE
        && radio.setSyncWord(sync, sizeof(sync)) == RADIOLIB_ERR_NONE
        && radio.setEncoding(RADIOLIB_ENCODING_WHITENING) == RADIOLIB_ERR_NONE
        && radio.setCRC(2) == RADIOLIB_ERR_NONE
        && radio.variablePacketLengthMode() == RADIOLIB_ERR_NONE
        && applyCachedTxPower(power) == RADIOLIB_ERR_NONE;
  }
  mesh::RadioParamApplyResult enterOtaGfsk(const mesh::ota::gfsk::Profile&, const mesh::ota::gfsk::Speed&);
  mesh::RadioParamApplyResult leaveOtaGfsk();
  bool reserveGfskAirtime(uint8_t, int, uint8_t, bool);
  bool saveGfskAirtime(const mesh::ota::gfsk::Profile&);
#endif
#if MESH_WARM_RX_REFRESH
  virtual bool warmRxRefreshUsesFs() const { return false; }
  virtual uint32_t defaultAGCPulseSleepUs() const { return 0; }
  virtual uint32_t agcPulseTimerHz() const { return 64000; }
  virtual WarmRxRefresh::Outcome performWarmRxRefresh(WarmRxRefresh::Reason& reason) {
    reason=WarmRxRefresh::Reason::Policy;
    return WarmRxRefresh::Outcome::Deferred;
  }
#endif
  // Mode is owned by this loop, not by the ISR or another wrapper.
  uint8_t state = 0;
  uint8_t _interrupt_slot = 0xff;
  bool _loop_event_pending = false;
#if MESH_ENABLE_RADIO_DIRECTION
  bool _direction_receive_disabled = false;
#endif
  uint8_t _irq_probe_failures = 0;
#if MESH_ENABLE_FHSS
  uint32_t _hop_rx_done_ms = 0;  // Retained across retries of the same RX_DONE probe.
  bool _hop_short_preamble = false;
  void restoreHopPreamble();
#endif
  bool registerInterruptAction();
  void unregisterInterruptAction();
  bool hasAssertedRadioInterrupt() const;
#if defined(MESH_AGC_TIMING_DIAGNOSTICS) && MESH_AGC_TIMING_DIAGNOSTICS
  bool hasPendingSoftwareRadioInterrupt() const;
#endif
  bool claimRadioInterrupt();
  PhysicalLayer* _radio;
#if defined(MESH_RADIO_AUTO_FAMILY) && MESH_RADIO_AUTO_FAMILY
  virtual float initialProfileFrequency(float preferred) const { return preferred; }
#endif
#if defined(MESH_RADIO_AUTO_LR1121) && MESH_RADIO_AUTO_LR1121
  // Shared code must retain the selected chip's power and airtime policy.
  virtual bool usesLR1121Policy() const { return false; }
#endif
  mesh::MainBoard* _board;
  uint32_t n_recv, n_sent, n_recv_errors;
  int16_t _noise_floor, _threshold;
  int32_t _noise_floor_centi_dbm;
  int32_t _noise_floor_secondary_centi_dbm = 0;
  float _last_rssi, _last_snr;
  bool _cad_enabled;
  uint32_t _cad_scan_timeout_override_ms;
  bool _noise_floor_valid;
  bool _noise_floor_secondary_valid = false;
#if MESH_ENABLE_TELEMETRY_HISTORY
  uint32_t _nf_published_at[2] = {};
  uint32_t _nf_published_generation[2] = {};
  uint8_t _nf_published_valid = 0;
#endif
  bool _nf_refresh_requested;
#if MC_AGESSAMAN_NOISE_FLOOR_EXACT
  AgessamanNoiseFloor _agessaman_floor;
  bool usesAgessamanNoiseFloor() const;
  void serviceAgessamanNoiseFloor();
  void resetAgessamanNoiseFloor();
#endif
  uint32_t _rx_mode_checked_at = 0;
  uint8_t _rx_mode_failures = 0;
  // Independent of calibration and watchdog counters: repeated failed starts
  // must retain their backoff through an AGC reset or radio recovery attempt.
  uint32_t _rx_retry_at = 0;
  uint16_t _rx_retry_delay_ms = 0;
  bool _rx_retry_pending = false;
  unsigned long last_recv_millis;
  unsigned long last_radio_interrupt_millis;  // updated on any ISR event, even CRC errors
  bool _rx_ps_enabled;
  bool _rx_ps_armed;      // radio is currently in RX duty-cycle mode
  bool _rx_ps_continuous_fallback; // requested RXPS is receiving continuously for this tuple
  bool _rx_hold_continuous; // keep plain RX active until Dispatcher consumes cached metadata
  uint32_t _rx_ps_rx_us;
  uint32_t _rx_ps_sleep_us;

  // RX duty-cycle watchdog: a healthy duty cycle shows a square wave on the
  // BUSY pin (high in the sleep window / TCXO warmup, low while listening).
  // If the wave stops, the chip fell out of the cycle without an IRQ.
  // Passive sampling only works while the main loop spins; on MCUs that light
  // sleep between wakeups the watchdog instead opens an "active observation"
  // window (isWatchdogObserving() keeps the MCU awake) spanning one full radio
  // cycle - a healthy chip must toggle BUSY within it.
  bool _wd_last_busy;
  uint8_t _wd_stage;                  // 0 = healthy, 1 = soft re-arm done, 2 = hard reset done
  uint8_t _wd_strikes;                // consecutive failed observation windows
  uint8_t _startrx_fails;             // consecutive startReceiveMode() failures
  unsigned long _wd_last_transition;  // millis of last BUSY level change (proof of life)
  unsigned long _wd_stuck_thresh;     // ms without proof of life before observing
  unsigned long _wd_observe_until;    // 0 = not observing, else millis deadline
  uint32_t _wd_observe_ms;            // observation window: one full cycle + margin
  uint32_t n_wd_soft, n_wd_hard;

  // last applied radio settings, reapplied after a hard radio reset
  float _cur_freq, _cur_bw;
  uint8_t _cur_sf, _cur_cr;
  int8_t _cur_dbm;
  bool _cur_rx_boosted_gain;
  bool _params_valid, _dbm_valid, _rx_boosted_gain_valid;
  bool _dbm_applied = false;
  bool _rx_boosted_gain_applied = false;
  mesh::RadioProfiles _profiles;
#if MESH_RADIO_SWITCH_TUNING && (defined(HELTEC_LORA_V4) || defined(HELTEC_V4_R8))
  bool _rx_quiet_spi = false;
#endif
  uint8_t _active_profile = 0;
  uint16_t _physical_preamble = 0;
#if MESH_ENABLE_MESHTEXT_WIRE || MESH_ENABLE_ETHERNET_WIRE || MESH_ENABLE_HOST_KISS
  mesh::RadioProfileProtocol _physical_protocol = mesh::RadioProfileProtocol::MeshCore;
  // Wire settings are a transaction with the modulation tuple. Unsupported
  // wrappers decline rather than claiming a profile was applied.
  virtual bool applyProtocol(mesh::RadioProfileProtocol protocol) {
    return protocol == mesh::RadioProfileProtocol::MeshCore;
  }
#endif
  uint32_t _profile_generation = 0;
  uint32_t _profile_scan_generation[2] = {};
  uint32_t _profile_visit_stamp = 0;
  uint32_t _profile_retry_at = 0;
  bool _profile_rxps_suspended = false;
  bool _profile_saved_rxps = false;
  bool _profile_refresh_required = false;
  // A failed parameter transaction left the physical tuple untrusted. Unlike
  // an ordinary refresh, its FIFO and activity flags cannot identify a packet.
  bool _profile_repair_required = false;
  // A failed hardware reset can also lose IRQ binding, power or gain.
  // A profile-only repair must not release this receiver.
  bool _deep_init_pending = false;
#if defined(USE_LR2021)
  mesh::PrimaryRadioApplyWait _primary_apply_wait;
  bool _primary_receive_preempt = false;
#endif
  virtual bool supportsBoundedPrimaryReconfigure() const { return false; }
  virtual void noteReconfigureAdmission(const char* reason, int16_t status) {
    (void)reason; (void)status;
  }

#if defined(NRF52_PLATFORM)
  // Published by the scanner before the final sleep predicates. The late
  // query uses integers only: floating-point work can leave a stale FPU event.
  uint32_t _profile_idle_visit_ticks = 0;
  uint32_t _profile_idle_stamp = 0;
  uint32_t _profile_idle_switch_us = 0;
  uint16_t _profile_idle_preamble = 0;
#endif
#if defined(ESP32_PLATFORM)
  // ESP Timer advances by the RTC interval after light sleep. Retain its
  // full domain as well as the legacy scanner timestamp: a long RX hold or
  // delayed loop must not resurrect a visit after micros() wraps.
  uint64_t _esp32_profile_visit_started_us = 0;
  uint64_t _esp32_profile_idle_stamp_us = 0;
  uint32_t _esp32_profile_idle_visit_us = 0;
  uint32_t _esp32_profile_idle_switch_us = 0;
  uint32_t _esp32_profile_idle_generation[2] = {};
  uint16_t _esp32_profile_idle_preamble = 0;
  uint8_t _esp32_profile_idle_profile = 0;
#endif
#if defined(MESH_HIL_TX_FREQ_MHZ)
  bool hilPacketTransmitAllowed() const;
#endif
#if MESH_ENABLE_TX_BEACONS
  // The normal cache is never overwritten by a transmit-only excursion.
  // Retain ownership through failed TX and restoration retries.
  bool _beacon_owned = false;
  bool _beacon_restoring = false;
  uint8_t _beacon_restore_profile = 0;
  uint32_t _beacon_restore_at = 0;
  uint32_t _beacon_cad_timeout = 0;
#if defined(MESH_HIL_TX_FREQ_MHZ)
  // Beacon excursions deliberately leave the normal profile cache intact.
  // Zero revokes TX proof until the complete physical setup has succeeded.
  float _hil_beacon_tx_frequency_mhz = 0;
#endif
  void cacheBeaconRestoreParams();
#endif
#if MESH_ENABLE_CARRIER_TOOLS || MESH_ENABLE_MORSE_RX
  bool _cw_active = false;
  bool _cw_stopping = false;
  bool _cw_board_tx = false;
  uint8_t _cw_profile = 0, _cw_restore_profile = 0;
  uint32_t _cw_until = 0, _cw_retry_at = 0, _cw_generation = 0;
#else
  static constexpr bool _cw_active = false;
#endif
#if MESH_ENABLE_CARRIER_TOOLS
  mesh::MorseTx _morse;
  bool _morse_owned = false;
  float _morse_frequency = mesh::MorseTx::DefaultFrequencyMHz;
  uint8_t _morse_wpm = mesh::MorseTx::DefaultWpm;
#else
  static constexpr bool _morse_owned = false;
#endif
#if MESH_ENABLE_CARRIER_TOOLS || MESH_ENABLE_MORSE_RX
  uint32_t _morse_generation[2] = {};
#endif
  // Allocate the bounded capture only on explicit RX admission. Permanently
  // reserving 4096 characters would break small nRF52 Companion RAM budgets.
#if MESH_ENABLE_MORSE_RX
  mesh::MorseRx* _morse_rx = nullptr;
#if defined(MESH_MORSE_HIL) && MESH_MORSE_HIL
  mesh::MorseRssiTrace* _morse_trace = nullptr;
#endif
  float _morse_rx_frequency = mesh::MorseTx::DefaultFrequencyMHz;
  uint32_t _morse_rx_next_sample = 0, _morse_capture_generation = 0;
  bool _morse_rx_owned = false;
  uint8_t _morse_rx_read_errors = 0;
#endif
#if MESH_ENABLE_MORSE_RX || !defined(STM32_PLATFORM)
  // Non-STM wrappers retain their native hook declarations for an explicit
  // RX-disabled build; those hooks may still compile but cannot be admitted.
  bool _morse_rx_fsk_mode = false;
#endif
  // End Morse RX state.
#if MESH_ENABLE_CARRIER_TOOLS || MESH_ENABLE_MORSE_RX
  bool stopCarrierWave();
  bool serviceCarrierWave();
#endif
#if MESH_ENABLE_CARRIER_TOOLS
  bool serviceMorseTx();
#endif
#if MESH_ENABLE_MORSE_RX
  bool serviceMorseRx();
#endif
  bool programProfile(const mesh::RadioProfileParams& p, uint16_t preamble);
  mesh::RadioParamApplyResult tuneProfile(uint8_t profile);
  bool servicePrimaryProfileRecovery();
  void serviceProfileScan();

  // On-demand noise-floor calibration while RX duty-cycle powersaving is
  // armed. A duty-cycled receiver can't be sampled reliably, so a requested
  // refresh briefly drops to continuous RX, publishes an average, then re-arms
  // the duty cycle.
  bool _nf_calib_active;
  // Explicit arming distinguishes a legitimate wrapped deadline of zero.
  bool _nf_window_armed = false;
  bool _nf_power_saving = false;  // Device policy, independent of LoRa RXPS.
  // In single-profile mode only an accepted full block earns the lazy cadence.
  // Dual-profile scans use the same interval after any bounded attempt.
  bool _nf_lazy_refresh = false;
  bool _nf_refresh_attempted = false;
  unsigned long _nf_last_calib;       // millis of last completed/attempted window
  unsigned long _nf_calib_deadline;   // abort window if the batch can't complete
  unsigned long _nf_sample_from;      // no samples before this (RX entry settle)
  // Append diagnostic state so existing radio hot fields retain their offsets.
  uint32_t _rx_ps_eff_rx_us = 0;
  uint32_t _rx_ps_eff_sleep_us = 0;
  int16_t _rx_ps_last_error = RADIOLIB_ERR_NONE;
  uint32_t _rx_ps_arm_failures = 0;
  RxPowerSavingArmRetryState _rx_ps_arm_retry;
  // The T096 SX1262 bench test found RSSI valid and stable by 7 ms after RX
  // entry, including the 500 kHz/SF5 worst-case profile. Retain the
  // conservative 20 ms path for the other radio families.
#if defined(MESH_RADIO_AUTO_FAMILY) && MESH_RADIO_AUTO_FAMILY
  // A universal image shares this implementation across both families. Keep
  // SX127x's settling margin even in TUs that also include the SX126x wrapper.
  static constexpr uint32_t NoiseFloorSettleMillis = 20UL;
#elif defined(USE_SX1262) || defined(USE_SX1268) || defined(USE_LLCC68)
  static constexpr uint32_t NoiseFloorSettleMillis = 7UL;
#else
  static constexpr uint32_t NoiseFloorSettleMillis = 20UL;
#endif

  NoiseFloorEstimator& profileFloorEstimator(uint8_t profile) {
    return profile == 1 ? _secondary_floor_estimator : _floor_estimator;
  }
  const NoiseFloorEstimator& profileFloorEstimator(uint8_t profile) const {
    return profile == 1 ? _secondary_floor_estimator : _floor_estimator;
  }
  float profileNoiseFloorSecondsRemaining(uint8_t profile) const {
#if MC_AGESSAMAN_NOISE_FLOOR_EXACT
    // Accepted samples follow loop cadence, so there is no fixed time estimate.
    if (usesAgessamanNoiseFloor()) return 0.0f;
#endif
    if (!isCalibratingNoiseFloor()) return 0.0f;
    const NoiseFloorEstimator& estimator = profileFloorEstimator(profile);
    if (!_profiles.enabled()) return estimator.secondsRemaining();

    // Each profile receives one sample per complete scan cycle.  The floor
    // that belongs to a short visit may wait only as long as the chip family
    // needs for RSSI settling; the UI must follow this true cadence.
    const uint32_t preamble = profilePreamble(_profiles.slowerProfile());
    uint32_t primary_visit = _profiles.listenUs(0, preamble);
    uint32_t secondary_visit = _profiles.listenUs(1, preamble);
    const uint32_t minimum_visit = NoiseFloorSettleMillis * 1000UL;
    if (primary_visit < minimum_visit) primary_visit = minimum_visit;
    if (secondary_visit < minimum_visit) secondary_visit = minimum_visit;
    const uint32_t switch_us = _profiles.switchBudgetUs();
    const uint64_t cycle_us = uint64_t(primary_visit) + secondary_visit
        + 2ULL * switch_us + mesh::RadioProfiles::LoopBudgetUs;
    const uint32_t spacing_us = NoiseFloorEstimator::SAMPLE_INTERVAL_MS * 1000UL;
    return estimator.samplesRemaining() * ((cycle_us < spacing_us ? spacing_us : cycle_us) / 1000000.0f);
  }

  #if defined(STATION_G3_ESP32)
  static bool hasDirectRadioResetPin() {
    return station_g3::activePins().reset != static_cast<uint8_t>(RADIOLIB_NC);
  }
  #else
  static constexpr bool hasDirectRadioResetPin() {
#if defined(P_LORA_RESET)
    return P_LORA_RESET != RADIOLIB_NC;
#else
    return false;
#endif
  }
  #endif
  bool prepareRadioHardReset() {
    if (_board->supportsRadioHardReset()) return _board->resetRadio();
    // A direct NRST is pulsed by the RadioLib begin() call that follows.
    return hasDirectRadioResetPin();
  }
  bool supportsRadioHardResetPath() const {
    return hasDirectRadioResetPin() || _board->supportsRadioHardReset();
  }

  void idle() override;
  void startRecv() override;
  void serviceDirectionPolicy();
  bool rxPowerSavingRetryEligible() const;
  void serviceRxPowerSavingRetry(uint32_t now);
  void rxPsWatchdogCheck();
  void requestPeriodicNoiseFloorRefresh();
  void requestNoiseFloorRefresh();
  bool resetAGCIfIdle(bool refresh_floor = true);
  void requestRestartRecv();
  bool isPacketPendingOrReceiving();
  void noiseFloorCalibCheck(unsigned long now);
  void endNoiseFloorCalib(unsigned long now);
  void finishReceiveProcessing();
  void cacheParams(float freq, float bw, uint8_t sf, uint8_t cr) {
    _cur_freq = freq; _cur_bw = bw; _cur_sf = sf; _cur_cr = cr; _params_valid = true;
  }
  unsigned long cadScanTimeoutMillis(uint8_t sf, float bw) const {
    if (_cad_scan_timeout_override_ms != 0) {
      return _cad_scan_timeout_override_ms;
    }
    return mesh::calculateCadScanTimeoutMillis(sf, bw);
  }
  unsigned long cadScanTimeoutMillis() const {
    const uint8_t sf = _params_valid ? _cur_sf : getSpreadingFactor();
    const float bw = _params_valid ? _cur_bw : static_cast<float>(LORA_BW);
    return cadScanTimeoutMillis(sf, bw);
  }
#if MESH_ENABLE_TX_BEACONS
  // A TX-only excursion supplies its own timeout without using the cached
  // normal RX tuple. Chips with different CAD completion rules override it.
  virtual int16_t performChannelScanWithTimeout(unsigned long timeout_ms);
#else
  int16_t performChannelScanWithTimeout(unsigned long timeout_ms);
#endif
  int16_t runChannelScan(unsigned long timeout_ms, const ChannelScanConfig_t* config);
  virtual int startReceiveMode();
  int startReceivePowerSaving();
#if MESH_LR2021_RXPS_HOLD_AVAILABLE
  virtual bool rxPowerSavingExtraSfHold() const { return false; }
  virtual bool rxPowerSavingExtraSfRepair() const { return false; }
#endif
  virtual void stopReceiveDutyCycle();
  virtual int16_t armDutyCycle(RadioLibIrqFlags_t irq_flags, RadioLibIrqFlags_t irq_mask,
      uint32_t* effective_rx_us, uint32_t* effective_sleep_us) {
    (void)irq_flags; (void)irq_mask; (void)effective_rx_us; (void)effective_sleep_us;
    return RADIOLIB_ERR_UNSUPPORTED;
  }
  virtual int16_t stopDutyCycleHardware() { return _radio->standby(); }
  virtual int16_t startContinuousReceive() { return _radio->startReceive(); }
#if MESH_WARM_RX_REFRESH
  void admitAGCPulse(uint32_t now);
  void validateAGCScanLease();
  void finishAGCScanLease();
  virtual bool startAGCPulse() { return false; }
  virtual void serviceAGCPulse() { }
#if defined(SENSECAP_INDICATOR_LORA)
  // Only this expander-backed radio needs to validate sleep-time DIO edges.
  virtual uint32_t agcInputReadGeneration() const { return 0; }
  virtual bool prepareStaleAGCIrqWake(uint32_t, uint32_t&) { return false; }
  virtual bool retireStaleAGCIrqWake(uint32_t) { return false; }
  bool claimAGCSoftwareInterrupt();
#endif
#endif
  virtual bool isPacketReady();
  // true while the chip cannot service SPI (RX duty-cycle sleep window, or
  // briefly while processing a command); radios expose this via the BUSY pin
  virtual bool isChipBusy() { return false; }
  // full radio recovery: hardware reset (NRST) + re-init to boot defaults;
  // returns false if unsupported. Caller reapplies cached runtime params.
  virtual bool radioDeepInit() { return false; }
  virtual bool supportsRadioDeepInit() const { return false; }
  virtual bool applyParams(float freq, float bw, uint8_t sf, uint8_t cr) = 0;
#if MESH_RADIO_SWITCH_TUNING
  virtual uint8_t getDriverSwitchFeatures() const { return 0; }
  virtual uint8_t driverSwitchCapabilities() const { return 0; }
  virtual void setDriverSwitchFeatures(uint8_t) {}
#endif
  virtual int16_t applyCachedTxPower(int8_t dbm) {
    return _radio->setOutputPower(dbm);
  }
  // External amplifiers override this in antenna dBm. The public capability
  // still checks the board's explicit limits before consulting this hook.
  virtual bool checkBeaconOutputPower(float frequency_mhz, int8_t dbm) const;
  virtual bool applyRxBoostedGainMode(bool) { return false; }
#if MESH_ENABLE_CARRIER_TOOLS || !defined(STM32_PLATFORM)
  virtual int16_t enterCarrierWave() { return _radio->transmitDirect(); }
#endif
#if MESH_ENABLE_CARRIER_TOOLS || MESH_ENABLE_MORSE_RX || !defined(STM32_PLATFORM)
  virtual bool validateMorseFrequency(float frequency_mhz) const {
    return isfinite(frequency_mhz) && frequency_mhz >= 150.0f && frequency_mhz <= 960.0f;
  }
#endif
#if MESH_ENABLE_CARRIER_TOOLS || !defined(STM32_PLATFORM)
  // Configure the oscillator/modem once, before the first mark. Subsequent
  // marks only re-enter direct TX; in particular SX127x must not rebuild FSK
  // between dots. The cached LoRa tuple is deliberately left untouched.
  virtual int16_t prepareMorseCarrier(float frequency_mhz) {
    if (!_board->prepareRadioFrequency(frequency_mhz)) return RADIOLIB_ERR_INVALID_FREQUENCY;
    int16_t result = _radio->setFrequency(frequency_mhz);
    if (result == RADIOLIB_ERR_NONE && _dbm_valid) result = applyCachedTxPower(_cur_dbm);
    return result;
  }
  virtual int16_t enterMorseCarrier() { return _radio->transmitDirect(); }
  virtual int16_t leaveMorseCarrier() { return _radio->standby(); }
#endif
#if MESH_ENABLE_MORSE_RX || !defined(STM32_PLATFORM)
  // Compact integrated-STM builds cannot receive Morse. Do not pin unused
  // native RX thunks and vtable slots in their already full application slot.
  virtual float morseReceiverBandwidthKHz() const { return 0.0f; }
  virtual int16_t prepareMorseReceiver(float frequency_mhz) {
    (void)frequency_mhz;
    // A native, fully restorable continuous-RSSI modem hook is required.
    // LoRa's symbol detector is not a proven CW envelope receiver.
    return RADIOLIB_ERR_UNKNOWN;
  }
  virtual int16_t startMorseReceiver() { return _radio->startReceive(); }
  virtual float readMorseRssi() { return getCurrentRSSI(); }
#if MESH_ENABLE_MORSE_RX
  virtual bool canAllocateMorseReceiver() const;
#endif
#endif
  // Native-CW radios keep their modem. Reapply cached power in case a meter
  // sweep failed halfway through; SX127x also rebuilds its LoRa configuration.
#if MESH_ENABLE_CARRIER_TOOLS || MESH_ENABLE_MORSE_RX || !defined(STM32_PLATFORM)
  virtual bool restoreCarrierWaveModem() {
    return !_dbm_valid || applyCachedTxPower(_cur_dbm) == RADIOLIB_ERR_NONE;
  }
#endif
  // Dual-profile scanning already suspends RXPS. Supported radios can also
  // retain their oscillator across the intervening standby/reconfigure steps.
  // Called only at the safe scan-mode entry/exit boundary, not during a packet.
  virtual void setProfileStandbyWarm(bool) {}
  virtual void beginProfileRetune(bool) {}
  virtual void endProfileRetune(bool) {}
#if (defined(MC_NRF_RADIO_PROFILE_PRIORITY) && MC_NRF_RADIO_PROFILE_PRIORITY) \
    || (defined(MC_NRF_RADIO_PROFILE_USB_IRQ_GUARD) && MC_NRF_RADIO_PROFILE_USB_IRQ_GUARD)
  virtual bool ownsWarmProfileRetune() const { return false; }
#endif
  // 0 = reconfigure from idle, 1 = resume RX afterwards, 2 = currently busy.
#if defined(MESH_W12_PRAM_EXPERIMENT) && MESH_W12_PRAM_EXPERIMENT
  virtual bool labReconfigureBlocked() { return false; }
#endif
  uint8_t beginReconfigure();
  void endReconfigure(bool resume_rx);
  bool restoreAfterDeepInit();
  bool serviceDeepInitRetry();
  float packetScoreInt(float snr, int sf, int packet_len);
  virtual bool isReceivingPacket() =0;
  virtual bool lastRxHadCRC() { return true; }
  virtual int8_t readReceiveMode() { return -1; }
  void checkReceiveMode(uint32_t now);
  virtual void doResetAGC();

protected:
  mesh::RadioParamApplyResult applyFixedPrimary(const mesh::RadioProfileParams& params,
      bool temporary, const uint32_t* timings);
  // Keep infrequently accessed estimator/maintenance state after hot RX and
  // radio pointers. Small Thumb targets encode their common field accesses
  // directly instead of widening every access when a capability is enabled.
  NoiseFloorEstimator _floor_estimator;
  NoiseFloorEstimator _secondary_floor_estimator;
#if MESH_ENABLE_RX_DEGRADATION
  mesh::RxDegradationWatchdog _rx_degradation;
#endif
#if MESH_WARM_RX_REFRESH
#if !MESH_COMPACT_STM32_RADIO
  WarmRxRefresh _warm_refresh;
#endif
  RxpsPulse _rxps_pulse;
  RxpsPulseScanLease _agc_scan_lease;
  bool _rxps_pulse_sleep_override=false;
  uint8_t _rxps_pulse_retries=0;
#if MESH_WARM_RX_LAB_TIMER
  bool _warm_rx_lab_timer_active=false;
  uint32_t _warm_rx_lab_timer_ms=0, _warm_rx_lab_timer_revision=0;
#endif
#endif
#if defined(MESH_AGC_TIMING_DIAGNOSTICS) && MESH_AGC_TIMING_DIAGNOSTICS
  AGCTimingDiagnostics _agc_timing;
#endif
#if MESH_ENABLE_OLD_AGC && (!MESH_COMPACT_STM32_RADIO || MESH_WARM_RX_REFRESH)
  uint32_t _old_agc_seconds=mesh::AGC_OLD_AUTO;
#endif

  RadioLibWrapper(PhysicalLayer& radio, mesh::MainBoard& board)
      : _radio(&radio), _board(&board), _noise_floor_valid(false), _nf_refresh_requested(true),
        _rx_ps_enabled(false), _rx_ps_armed(false),
        _rx_ps_continuous_fallback(false), _rx_hold_continuous(false),
        _rx_ps_rx_us(RX_PS_FALLBACK_RX_US), _rx_ps_sleep_us(RX_PS_FALLBACK_SLEEP_US),
        _wd_last_busy(false), _wd_stage(0), _wd_strikes(0), _startrx_fails(0), _wd_last_transition(0),
        _wd_stuck_thresh(0), _wd_observe_until(0), _wd_observe_ms(0),
        _cur_freq(0), _cur_bw(0), _cur_sf(0), _cur_cr(0), _cur_dbm(0),
        _cur_rx_boosted_gain(false), _params_valid(false), _dbm_valid(false), _rx_boosted_gain_valid(false),
        _nf_calib_active(false), _nf_last_calib(0), _nf_calib_deadline(0), _nf_sample_from(0)
        {
          n_recv = n_sent = n_recv_errors = n_wd_soft = n_wd_hard = 0;
          _last_rssi = _last_snr = 0;
          last_recv_millis = 0;
          last_radio_interrupt_millis = 0;
          _cad_enabled = false;
          _cad_scan_timeout_override_ms = 0;
          _profiles.noise_floor_interval_s = 0;
        }

  // Concrete wrappers detach their callbacks before base destruction. A
  // protected nonvirtual lifetime rejects deletion through a borrowed base
  // pointer while releasing any retained, explicitly allocated RX capture.
  ~RadioLibWrapper() {
#if MESH_ENABLE_MORSE_RX
    delete _morse_rx;
#if defined(MESH_MORSE_HIL) && MESH_MORSE_HIL
    delete _morse_trace;
#endif
#endif
  }

public:
  void begin() override;
  const char* chipName() const;
#if MESH_ENABLE_CARRIER_TOOLS || MESH_ENABLE_MORSE_RX
  mesh::RadioParamApplyResult setCarrierWave(uint8_t profile, uint32_t duration_ms) override;
  bool isCarrierWaveActive() const override { return _cw_active; }
  uint8_t carrierWaveProfile() const override { return _cw_profile; }
  uint32_t carrierWaveRemainingMillis() const override;
#endif
#if MESH_ENABLE_CARRIER_TOOLS
  bool supportsMorseTx() const override;
  mesh::MorseTxResult startMorseTx(float frequency_mhz, uint8_t wpm, const char* text) override;
  mesh::MorseTxResult stopMorseTx() override;
  bool isMorseTxActive() const override { return _morse_owned && _cw_active; }
  float morseTxFrequency() const override { return _morse_frequency; }
  uint8_t morseTxWpm() const override { return _morse_wpm; }
  uint32_t morseTxRemainingMillis() const override { return _morse.remainingMillis(millis()); }
#endif
#if MESH_ENABLE_MORSE_RX
  bool supportsMorseRx() const override { return false; }
  mesh::MorseRxResult startMorseRx(float frequency_mhz, uint8_t wpm, uint32_t duration_ms) override;
  mesh::MorseRxResult stopMorseRx() override;
  bool isMorseRxActive() const override { return _morse_rx_owned && _cw_active; }
  bool morseRxRecovering() const override { return isMorseRxActive() && _cw_stopping; }
  bool morseRxLearning() const override { return isMorseRxActive() && _morse_rx && _morse_rx->learning(millis()); }
  float morseRxFrequency() const override { return _morse_rx_frequency; }
  float morseRxBandwidthKHz() const override { return morseReceiverBandwidthKHz(); }
  uint32_t morseRxRemainingMillis() const override { return _morse_rx ? _morse_rx->remainingMillis(millis()) : 0; }
  uint32_t morseCaptureGeneration() const override { return _morse_capture_generation; }
  bool morseRxDiagnostics(mesh::MorseRxDiagnostics& out) const override {
    if (!_morse_rx) { out = {}; return false; }
    _morse_rx->diagnostics(out);
    out.read_errors = _morse_rx_read_errors;
    return true;
  }
  size_t morseCaptureLength() const override { return _morse_rx ? _morse_rx->length() : 0; }
  bool morseCaptureTruncated() const override { return _morse_rx && _morse_rx->truncated(); }
  const char* morseCaptureText() const override { return _morse_rx ? _morse_rx->text() : ""; }
  size_t readMorseCapture(size_t offset, char* out, size_t capacity) const override;
  void clearMorseCapture() override;
#if defined(MESH_MORSE_HIL) && MESH_MORSE_HIL
  size_t morseTraceLength() const override { return _morse_trace ? _morse_trace->length() : 0; }
  uint32_t morseTraceTotal() const override { return _morse_trace ? _morse_trace->total() : 0; }
  bool morseTraceTruncated() const override { return _morse_trace && _morse_trace->truncated(); }
  bool readMorseTrace(size_t offset, mesh::MorseRssiTraceEntry& out) const override {
    return _morse_trace && _morse_trace->read(offset, out);
  }
#endif
#endif
  mesh::RadioProfiles* profiles() override { return &_profiles; }
#if MESH_ENABLE_RX_DEGRADATION
  mesh::RxDegradationWatchdog* rxDegradation() override { return &_rx_degradation; }
#endif
  const mesh::RadioProfiles* profiles() const override { return &_profiles; }
#if MESH_OTA_GFSK_ENABLED && defined(ENABLE_OTA)
  void beginOtaGfskStorage(void* fs) override;
  uint8_t otaGfskLevels(const mesh::ota::gfsk::Profile& profile) const override {
    return supportsOtaGfsk() ? profile.levels : 0;
  }
  bool otaGfskReady(const mesh::ota::gfsk::Profile& profile) const override {
    return otaGfskLevels(profile) && !_ota_gfsk_restore_pending
        && (!profile.airtimeLimit || (_gfsk_airtime_fs && _gfsk_ledgers[profile.id].ready))
        && _params_valid && _dbm_valid && !_profiles.enabled();
  }
  const mesh::ota::gfsk::Profile* activeOtaGfskProfile() const override {
    return _ota_gfsk_restore_pending ? nullptr : _ota_gfsk;
  }
  const mesh::ota::gfsk::Speed* activeOtaGfskSpeed() const override {
    return _ota_gfsk_restore_pending ? nullptr : _ota_gfsk_speed;
  }
  bool hasTransmitAirtime(uint8_t profile, int len, uint8_t cr = 0) override {
    return reserveGfskAirtime(profile, len, cr, false);
  }
#endif
  bool supportsSecondaryOnly() const override { return true; }
  bool secondaryOnlyReady() const override {
    return _profiles.secondaryOnly() && _active_profile == 1
        && _profile_generation == _profiles.generation[1] && !_profile_repair_required
        && !_profile_refresh_required && isInRecvMode();
  }
#if MESH_RADIO_SWITCH_TUNING
  mesh::RadioSwitchCapabilities switchTuningCapabilities() const override;
  mesh::RadioSwitchTuning switchTuning() const override;
  uint32_t switchSpiHz() const override;
  bool configureBootSwitchTuning(const mesh::RadioSwitchTuning& tuning) override;
  mesh::RadioParamApplyResult trySetSwitchTuning(const mesh::RadioSwitchTuning& tuning,
      bool (*persist)(void*, const mesh::RadioSwitchTuning&) = nullptr,
      void* context = nullptr) override;
#if defined(HELTEC_LORA_V4) || defined(HELTEC_V4_R8)
  void setRxQuietSpiClock(bool enabled);
#endif
#endif
  bool validateProfile(const mesh::RadioProfileParams& params) const override;
  uint8_t receiveProfile() const override { return _active_profile; }
  uint32_t receiveProfileGeneration() const override { return _profile_generation; }
  mesh::RadioParamApplyResult prepareTransmitProfile(uint8_t profile) override;
  mesh::RadioParamApplyResult prepareTransmitProfile(uint8_t profile, bool reply_rx_override) override;
#if MESH_ENABLE_TX_BEACONS
  bool getBeaconDefaultPower(int8_t& power) const override;
  bool validateBeaconPower(float frequency_mhz, int8_t power) const override;
  mesh::RadioParamApplyResult prepareBeaconTransmit(const mesh::RadioProfileParams& params,
                                                   int8_t power) override;
  mesh::RadioParamApplyResult restoreBeaconReceive() override;
  bool isBeaconChannelBusy() override;
  uint32_t getBeaconAirtime(const mesh::RadioProfileParams& params, int length) override;
  bool isBeaconRadioOwned() const override { return _beacon_owned; }
#endif
  mesh::RadioParamApplyResult tryRestoreCodingRate(uint8_t cr) override;
  mesh::RadioParamApplyResult trySetPrimaryParams(const mesh::RadioProfileParams& params,
      bool temporary, const uint32_t* timings = nullptr) override;
  uint16_t profilePreamble(uint8_t profile) const override {
#if MESH_ENABLE_FHSS
    if (!profile && _profiles.hoppingActive()) return _profiles.hopping.plan.preamble;
#endif
    const auto& p = _profiles.params(profile);
    return _profiles.preamble(profile, rxPowerSavingPreambleForParams(p.sf, p.bw));
  }
  uint32_t getProfileAirtime(uint8_t profile, int len_bytes, uint8_t cr = 0) override;
  int recvRaw(uint8_t* bytes, int sz) override;
  uint32_t getEstAirtimeFor(int len_bytes) override;
  bool startSendRaw(const uint8_t* bytes, int len) override;
  bool isSendComplete() override;
  void onSendFinished() override;
  bool isInRecvMode() const override;
  bool setRxPowerSaving(bool enabled, uint32_t rx_us, uint32_t sleep_us) override;
  mesh::RadioParamApplyResult trySetRxPowerSaving(bool enabled, uint32_t rx_us, uint32_t sleep_us);
#if !MESH_COMPACT_STM32_RADIO
  bool isRxPowerSavingEnabled() const override { return _rx_ps_enabled; }
#endif
#if !MESH_COMPACT_STM32_RADIO
  bool supportsRxPowerSaving() const override { return SupportsRxPowerSaving; }
#endif
  RxPowerSavingStatus getRxPowerSavingStatus() const;
  virtual uint32_t rxPowerSavingTransitionUs() const { return rxPowerSavingDefaultTransitionUs(); }
#if defined(MESH_RADIO_AUTO_LR1121) && MESH_RADIO_AUTO_LR1121
  virtual float rxPowerSavingCaptureCostSymbols() const { return rxPowerSavingDefaultCaptureCost(); }
#endif
  void getRxPowerSavingTimings(uint32_t& rx_us, uint32_t& sleep_us) const {
    rx_us = _rx_ps_rx_us;
    sleep_us = _rx_ps_sleep_us;
  }
#if !MESH_COMPACT_STM32_RADIO
  bool isRxPowerSavingContinuousFallback() const override {
    return _rx_ps_enabled && _rx_ps_continuous_fallback;
  }
#endif
  virtual bool supportsRxPowerSavingRfRxDisable() const { return false; }
  virtual bool setRxPowerSavingRfRxDisabled(bool) { return false; }
  virtual mesh::RadioParamApplyResult trySetRxPowerSavingRfRxDisabled(bool) {
    return mesh::RadioParamApplyResult::FAILED;
  }
  virtual bool isRxPowerSavingRfRxDisabled() const { return false; }
  bool isChannelActive(bool leave_standby_for_tx = false);

  bool hasProtectedReceive() override {
#if MESH_OTA_GFSK_ENABLED && defined(ENABLE_OTA)
    if (isOtaGfskActive()) return false;
#endif
    // At the CAD deadline protect only an IRQ or the driver's bounded
    // LoRa preamble/header hold. Do not run another scan or sample RSSI.
    return isInRecvMode() && isPacketPendingOrReceiving();
  }

  bool isReceiving() override {
    if (isReceivingPacket()) return true;

    return isChannelActive();
  }
  bool isReceivingPassive(int interference_margin_db) override;

  // When rx_ps_timings is supplied, update and re-arm the RX duty cycle in the
  // same standby transition as the modulation change. Values are {rx, sleep}.
  mesh::RadioParamApplyResult trySetParams(float freq, float bw, uint8_t sf, uint8_t cr,
                                           const uint32_t* rx_ps_timings = NULL) override;
  bool setParams(float freq, float bw, uint8_t sf, uint8_t cr,
                 const uint32_t* rx_ps_timings = NULL);
  uint32_t getRngSeed();
  bool isTxPowerValid(int8_t dbm) const;
  bool isTxPowerApplied(int8_t dbm) const;
  bool setTxPower(int8_t dbm);
  mesh::RadioParamApplyResult trySetTxPower(int8_t dbm);

  virtual float getCurrentRSSI() =0;
  virtual uint8_t getSpreadingFactor() const { return LORA_SF; }
  uint16_t preambleLengthForParams(uint8_t sf, float bw) const {
    return _physical_preamble ? _physical_preamble : rxPowerSavingPreambleForParams(sf, bw);
  }
  uint16_t currentPreambleLength() const {
    return _params_valid
        ? preambleLengthForParams(_cur_sf, _cur_bw)
        : preambleLengthForParams(getSpreadingFactor(), static_cast<float>(LORA_BW));
  }
  bool updatePreamble(uint8_t sf, float bw) {
#if MESH_WARM_RX_REFRESH
    if(_rxps_pulse.pending) return false;
#endif
    return _radio->setPreambleLength(preambleLengthForParams(sf, bw)) == RADIOLIB_ERR_NONE;
  }
  PacketMillis calcMaxPacketMillis(uint8_t sf, float bw, uint8_t cr, uint16_t preambleSymbols);
  virtual int16_t performChannelScan();

  int getNoiseFloor() const override { return _noise_floor; }
  float getNoiseFloorDbm() const override {
    return _noise_floor_centi_dbm / 100.0f;
  }
  float getNoiseFloorDbm(uint8_t profile) const override {
    if (profile == 1 && _profiles.enabled()) {
      return _noise_floor_secondary_centi_dbm / 100.0f;
    }
    return getNoiseFloorDbm();
  }
#if MESH_ENABLE_TELEMETRY_HISTORY
  bool getNoiseFloorReading(uint8_t profile, float& dbm,
                           uint32_t& published_at_ms) const override {
    if (profile > 1 || (profile == 1 && !_profiles.enabled())
        || !(_nf_published_valid & (1U << profile))
        || _nf_published_generation[profile] != _profiles.generation[profile]
        || !(profile == 1 ? _noise_floor_secondary_valid : _noise_floor_valid)) return false;
    dbm = (profile == 1 ? _noise_floor_secondary_centi_dbm : _noise_floor_centi_dbm) / 100.0f;
    published_at_ms = _nf_published_at[profile];
    return true;
  }
  void requestNoiseFloorMeasurement() override { requestNoiseFloorRefresh(); }
#endif
  float getNoiseFloorCalibrationSecondsRemaining() const override {
    const float primary = profileNoiseFloorSecondsRemaining(0);
    if (!_profiles.enabled()) return primary;
    const float secondary = profileNoiseFloorSecondsRemaining(1);
    return primary > secondary ? primary : secondary;
  }
  float getNoiseFloorCalibrationSecondsRemaining(uint8_t profile) const override {
    return profileNoiseFloorSecondsRemaining(profile);
  }
  void setNoiseFloorPowerSaving(bool enabled) override { _nf_power_saving = enabled; }
  void triggerNoiseFloorCalibrate(int threshold) override;
  void recalibrateNoiseFloor() override;
  void setCADEnabled(bool enable) override { _cad_enabled = enable; }
  bool setCADScanTimeoutMillis(uint32_t timeout_ms) {
    if (timeout_ms != 0
        && (timeout_ms < mesh::CAD_SCAN_MIN_TIMEOUT_MS
            || timeout_ms > mesh::CAD_SCAN_MAX_TIMEOUT_MS)) {
      return false;
    }
    _cad_scan_timeout_override_ms = timeout_ms;
    return true;
  }
  uint32_t getCADScanTimeoutMillis() const {
    return cadScanTimeoutMillis();
  }
  void resetAGC() override;
#if MESH_ENABLE_OLD_AGC && (!MESH_COMPACT_STM32_RADIO || MESH_WARM_RX_REFRESH)
  // Families with no physical legacy reset explicitly opt out.
  bool supportsOldAGC() const override { return true; }
  bool setOldAGCInterval(uint32_t seconds) override {
    if(!supportsOldAGC() || !mesh::validOldAGCInterval(seconds)) return false;
    _old_agc_seconds=seconds; return true;
  }
  uint32_t getOldAGCInterval() const override { return supportsOldAGC()?_old_agc_seconds:0; }
  mesh::AGCMaintenanceResult periodicOldAGCMaintenance() override;
#endif
#if MESH_WARM_RX_REFRESH
#if MESH_WARM_RX_LAB_TIMER
  bool setWarmRxLabInterval(bool active,uint32_t interval_ms) override {
    if(!supportsWarmRxRefresh() || interval_ms>60000) return false;
    if(!active) interval_ms=0;
    if(active!=_warm_rx_lab_timer_active || interval_ms!=_warm_rx_lab_timer_ms) {
      _warm_rx_lab_timer_active=active; _warm_rx_lab_timer_ms=interval_ms;
      ++_warm_rx_lab_timer_revision;
    }
    return true;
  }
  bool getWarmRxLabInterval(uint32_t& interval_ms) const override {
    if(!supportsWarmRxRefresh() || !_warm_rx_lab_timer_active) return false;
    interval_ms=_warm_rx_lab_timer_ms; return true;
  }
  uint32_t warmRxLabTimerRevision() const override { return _warm_rx_lab_timer_revision; }
#endif
  mesh::AGCMaintenanceResult periodicAGCMaintenance(bool adaptive) override;
  uint32_t agcMaintenanceRetryMs() const override {
    // The wrong-profile wait performs no SPI. Only the already-awake fixed
    // scheduler follows the next primary visit; adaptive sleep keeps its policy.
    return _agc_scan_lease.fast_retry?1:supportsWarmRxRefresh()?250:50;
  }
  bool formatWarmRxRefresh(uint8_t page,uint32_t seconds,char* reply,size_t capacity) const override {
    if(!supportsWarmRxRefresh()) return false;
#if MESH_COMPACT_STM32_RADIO
    // Tiny images retain request/completion, natural-cycle and scanner proof.
    // Detailed timing/check pages are optional rather than storing fake zeros.
    if(page!=0 && page!=3 && page!=6) return false;
#endif
    if(page==6) _agc_scan_lease.format(_profiles.enabled(),reply,capacity);
    else _rxps_pulse.format(page,seconds,reply,capacity);
    return true;
  }
  bool isAGCMaintenanceActive() const override { return _rxps_pulse.owns(); }
  bool isAGCMaintenancePending() const override { return _rxps_pulse.pending; }
  bool hasAGCMaintenanceWork() const override { return _rxps_pulse.pending || _rxps_pulse.hasCompletion(); }
  bool serviceAGCMaintenanceFastLane() override {
    if(!_rxps_pulse.owns()) return false;
    serviceAGCPulse();
    // Packet handoff must reach Dispatcher/FIFO processing immediately. A
    // completed lease skips slow application work once, then resumes normally.
    return _rxps_pulse.phase!=RxpsPulse::Phase::Packet;
  }
  void configureAGCMaintenance(uint32_t ms) override { _rxps_pulse.cadence(ms); }
  void cancelAGCMaintenance() override { _rxps_pulse.cancelRequest(); }
  // The AGC pulse issues a raw duty-cycle command while in continuous RX.
  // Its timers must follow the normal oscillator, independent of native RXPS.
  uint32_t agcPulseTransitionUs() const {
#if MESH_SX1262_TCXO
    if (mesh::tcxo::state().present) return mesh::tcxo::normalUs + 1000UL;
#endif
    return rxPowerSavingTransitionUs();
  }
  bool setAGCPulseSleep(uint32_t us) override {
    const uint32_t default_sleep=defaultAGCPulseSleepUs();
    if(!supportsWarmRxRefresh() || !default_sleep || !(us==2616 || us==3000 || us==4000 || us==6554
        || us==default_sleep)
        || !_rxps_pulse.configure(us,agcPulseTransitionUs(),agcPulseTimerHz())) return false;
    _rxps_pulse_sleep_override=true;
    return true;
  }
  uint32_t getAGCPulseSleep() const override {
    const uint32_t default_sleep=defaultAGCPulseSleepUs();
    return !supportsWarmRxRefresh() || !default_sleep?0:(_rxps_pulse_sleep_override
        ?_rxps_pulse.sleep_us:default_sleep);
  }
#endif
  bool tryResetAGC() override;
#if defined(MESH_AGC_TIMING_DIAGNOSTICS) && MESH_AGC_TIMING_DIAGNOSTICS
  bool formatAGCTimingDiagnostics(uint8_t page, char* reply, size_t capacity) const override {
    _agc_timing.format(page, reply, capacity);
    return true;
  }
#endif
  uint32_t getRecoveryCount() const override { return n_wd_soft + n_wd_hard; }

  bool hasPendingRadioInterrupt() const;
  bool canIdleBetweenReceivePolls() const {
#if MESH_WARM_RX_REFRESH
    if (_rxps_pulse.pending) return false;
#endif
#if MESH_RXPS_CAD_AVAILABLE
    if (_rx_ps_armed && rxPowerSavingUsesCad(_rx_ps_rx_us, _rx_ps_sleep_us)) return false;
#endif
    // Native RX duty cycling runs on the radio's timer. CAD and pending RXPS
    // transitions can require polling on their original cadence.
    return isInRecvMode() && (!_rx_ps_enabled || _rx_ps_armed);
  }
  void loop() override;
  bool setTrackerSleep(bool sleeping) override;
  bool recoverRadio(bool hard) override;

  uint32_t getPacketsRecv() const { return n_recv; }
  uint32_t getPacketsRecvErrors() const override { return n_recv_errors; }
  uint32_t getPacketsSent() const { return n_sent; }
  uint32_t getRxPsWatchdogSoftCount() const { return n_wd_soft; }
  uint32_t getRxPsWatchdogHardCount() const { return n_wd_hard; }
  // true while the watchdog is actively watching for BUSY transitions; used by
  // the app's hasPendingWork() to keep the MCU out of light sleep for the window
  bool isWatchdogObserving() const { return _wd_observe_until != 0; }
  // Full-batch RF ownership for UI and recovery guards. CPU idle between
  // readings is governed separately by getNoiseFloorWakeDelay().
  bool isCalibratingNoiseFloor() const override {
#if MC_AGESSAMAN_NOISE_FLOOR_EXACT
    // Passive collection must not take radio ownership when its gate is blocked.
    if (usesAgessamanNoiseFloor()) return false;
#endif
    return isInRecvMode() && !_rx_ps_armed && (_nf_calib_active
        || (_nf_refresh_requested
            && (!_rx_ps_enabled || _rx_ps_continuous_fallback)));
  }
  bool getReceiveRetryDelay(uint32_t now, uint32_t& delay_ms) const override;
  bool getRxPowerSavingRetryDelay(uint32_t now, uint32_t& delay_ms) const override;
  bool getNoiseFloorWakeDelay(uint32_t now, uint32_t& delay_ms) const override;
  bool getProfileIdleDelay(uint32_t& delay_ms) const override;
#if defined(ESP32_PLATFORM) && defined(HELTEC_LORA_V4)
  bool canPaceRadioProfiles() const;
  bool getCooperativeProfileDelay(uint32_t max_delay_ms, uint32_t& delay_ms);
#endif
  void resetStats() {
    n_recv = n_sent = n_recv_errors = _rx_ps_arm_failures = 0;
    _rx_ps_arm_retry.reset();
  }

  uint8_t getRadioState() const override;
  unsigned long getLastRecvMillis() const override { return last_recv_millis; }
  unsigned long getLastRadioInterruptMillis() const override { return last_radio_interrupt_millis; }

  float getLastRSSI() const override final;
  float getLastSNR() const override final;

  float packetScore(float snr, int packet_len) override {
    return packetScoreInt(snr, getSpreadingFactor(), packet_len);
  }

  bool setRxBoostedGainMode(bool enabled);
  mesh::RadioParamApplyResult trySetRxBoostedGainMode(bool enabled);
  virtual bool supportsRxBoostedGainMode() const { return false; }
  virtual bool getRxBoostedGainMode() const { return false; }

  virtual bool configSideDetectors(const uint8_t sideDetSFs[], uint8_t num, float bw) { return false; }
  virtual mesh::RadioParamApplyResult tryConfigSideDetectors(const uint8_t*, uint8_t, float) {
    return mesh::RadioParamApplyResult::FAILED;
  }
};

/**
 * \brief  an RNG impl using the noise from the LoRa radio as entropy.
 *         NOTE: this is VERY SLOW!  Use only for things like creating new LocalIdentity
*/
class RadioNoiseListener : public mesh::RNG {
  PhysicalLayer* _radio;
public:
  RadioNoiseListener(PhysicalLayer& radio): _radio(&radio) { }

  void random(uint8_t* dest, size_t sz) override {
    // Preserve the existing radio/PRNG entropy on every platform. Independent
    // hardware entropy is mixed in without becoming the sole source.
    for (size_t i = 0; i < sz; i++) {
      dest[i] = _radio->randomByte() ^ (::random(0, 256) & 0xFF);
      mesh::serviceIdentityGenerationProgress();
    }
#ifdef USE_CC310_HW_CRYPTO
    mesh::mixCC310Random(dest, sz);
#endif
#ifdef ESP32_PLATFORM
    mesh::mixESP32TrueRandom(dest, sz);
#endif
  }
};
