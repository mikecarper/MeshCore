#pragma once

#include <Dispatcher.h>
#include <helpers/radiolib/RXPowerSaving.h>

// Board divider and factory scaling, before optional user calibration.
// Returns zero on conversion failure.
uint16_t native_battery_mv();

namespace mesh {

// One SX1262, owned exclusively by the native Companion application thread.
// The primary may use SX1262 duty cycling. Dual-profile scans use continuous RX.
// Frequencies are MHz, bandwidths are kHz and power is SX1262 drive in dBm.
class NativeRadio final : public Radio {
 public:
  bool configure(float freq, float bw, uint8_t sf, uint8_t cr,
                 int8_t power, uint16_t preamble = 0);
  bool setTxPower(int8_t power);
  bool isTxPowerValid(int8_t power) const { return power >= -9 && power <= 22; }
  bool isTxPowerApplied(int8_t power) const {
    return state_ != State::Down && power_ == power;
  }
  RadioParamApplyResult trySetTxPower(int8_t power);
#if defined(CONFIG_BOARD_MESH_T096)
  bool setLoRaFemLnaEnabled(bool enabled);
  bool isLoRaFemLnaEnabled() const { return fem_lna_; }
#endif
  bool supportsRxBoostedGainMode() const { return true; }
  bool getRxBoostedGainMode() const { return boosted_; }
  RadioParamApplyResult trySetRxBoostedGainMode(bool enabled);
  bool setRxBoostedGainMode(bool enabled) {
    return trySetRxBoostedGainMode(enabled) == RadioParamApplyResult::APPLIED;
  }
  void getRxPowerSavingTimings(uint32_t& rx, uint32_t& sleep) const {
    if (duty_requested_) { rx = rx_us_; sleep = sleep_us_; }
  }
  uint16_t currentPreambleLength() const { return profilePreamble(0); }
  RxPowerSavingStatus getRxPowerSavingStatus() const {
    RxPowerSavingStatus status;
    status.supported = true;
    status.receiving = isInRecvMode();
    status.armed = duty_active_;
    status.effective_rx_us = duty_active_ ? rx_us_ : 0;
    status.effective_sleep_us = duty_active_ ? sleep_us_ : 0;
    status.suspended = profiles_.enabled();
    status.timing_fallback = duty_requested_ && rxPowerSavingUsesContinuousFallback(rx_us_, sleep_us_);
    status.last_error = duty_error_;
    status.arm_failures = duty_failures_;
    return status;
  }
  bool supportsRxPowerSaving() const override { return true; }
  bool isRxPowerSavingEnabled() const override { return duty_active_; }
  bool isRxPowerSavingContinuousFallback() const override {
    return duty_requested_ && !duty_active_ && state_ == State::Rx;
  }
  bool setRxPowerSaving(bool enabled, uint32_t rx, uint32_t sleep) override {
    return trySetRxPowerSaving(enabled, rx, sleep) == RadioParamApplyResult::APPLIED;
  }
  RadioParamApplyResult trySetRxPowerSaving(bool enabled, uint32_t rx, uint32_t sleep);
  RadioParamApplyResult trySetRxPowerSavingRfRxDisabled(bool disabled) {
    return disabled ? RadioParamApplyResult::FAILED : RadioParamApplyResult::APPLIED;
  }
  bool isWatchdogObserving() const { return false; }
  uint32_t getRxPsWatchdogHardCount() const { return 0; }
  uint32_t getRxPsWatchdogSoftCount() const { return 0; }
  const char* chipName() const { return "SX1262"; }
  int8_t txPower() const { return power_; }
  int16_t lastError() const { return error_; }
  const RadioProfileParams& primary() const { return profiles_.primary; }
  RadioProfiles* profiles() override { return &profiles_; }
  const RadioProfiles* profiles() const override { return &profiles_; }
  uint8_t receiveProfile() const override { return active_; }
  uint32_t receiveProfileGeneration() const override { return generation_; }
  RadioParamApplyResult prepareTransmitProfile(uint8_t index) override {
    return prepareTransmitProfile(index, false);
  }
  RadioParamApplyResult prepareTransmitProfile(uint8_t index, bool override_rx) override;
  uint32_t getProfileAirtime(uint8_t index, int len, uint8_t cr = 0) override;

  void begin() override { startRecv(); }
  void idle() override;
  void startRecv() override;
  bool recoverRadio(bool hard) override;
  bool isInRecvMode() const override { return state_ == State::Rx; }
  bool isReceiving() override;
  void setCADEnabled(bool enabled) override { cad_ = enabled; }
  bool setCADScanTimeoutMillis(uint32_t timeout);
  uint32_t getCADScanTimeoutMillis() const;
  bool isTransmitChannelBusy() override;
  int recvRaw(uint8_t* bytes, int capacity) override;
  bool startSendRaw(const uint8_t* bytes, int len) override;
  bool isSendComplete() override;
  void onSendFinished() override;
  bool setCodingRate(uint8_t cr) override;
  bool validateProfile(const RadioProfileParams& profile) const override;
  RadioParamApplyResult trySetParams(float freq, float bw, uint8_t sf, uint8_t cr,
                                     const uint32_t* timings = nullptr) override;
  RadioParamApplyResult trySetPrimaryParams(const RadioProfileParams& p, bool temporary,
                                            const uint32_t* timings = nullptr) override;
  uint16_t profilePreamble(uint8_t index) const override {
    if (index > 1 || (index == 1 && !profiles_.enabled())) return 0;
    const auto& p = profiles_.params(index);
    return profiles_.preamble(index, rxPowerSavingPreambleForParams(p.sf, p.bw));
  }
  uint32_t getEstAirtimeFor(int len) override;
  float packetScore(float snr, int len) override;
  float getLastRSSI() const override { return rssi_; }
  float getLastSNR() const override { return snr_; }
  unsigned long getLastRecvMillis() const override { return last_rx_; }
  unsigned long getLastRadioInterruptMillis() const override { return last_irq_; }
  uint32_t getPacketsRecvErrors() const override { return rx_errors_; }
  uint32_t getPacketsRecv() const { return received_; }
  uint32_t getPacketsSent() const { return sent_; }
  void resetStats() { received_ = sent_ = rx_errors_ = 0; }

 private:
  enum class State { Down, Idle, Rx, Tx };
  State state_ = State::Down;
  RadioProfileParams profile_{};
  RadioProfiles profiles_;
  uint8_t active_ = 0;
  uint32_t generation_ = 0;
  uint32_t visit_start_ = 0;
  uint32_t rx_us_ = 0, sleep_us_ = 0;
  bool duty_requested_ = false, duty_active_ = false, scanning_ = false;
  int16_t duty_error_ = 0;
  uint32_t duty_failures_ = 0;
  void scan();
  bool tune(uint8_t index);
  int8_t power_ = 0;
  int16_t error_ = 0;
  float rssi_ = 0;
  float snr_ = 0;
  uint32_t last_rx_ = 0;
  uint32_t last_irq_ = 0;
  uint32_t rx_errors_ = 0;
  uint32_t received_ = 0;
  uint32_t sent_ = 0;
  bool tx_done_ = false;
  bool fem_lna_ = false;
  bool boosted_ = true;
  bool cad_ = false;
  uint32_t cad_timeout_ = 0;
  uint32_t busy_until_ = 0;
  uint32_t max_airtime_ = 0;
  bool apply(const RadioProfileParams& p, int8_t power);
  bool check(int16_t status);
  void offline();
};

}  // namespace mesh
