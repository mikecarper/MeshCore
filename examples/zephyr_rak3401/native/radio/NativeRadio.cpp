#include "NativeRadio.h"
#include "Nrf52Hal.h"
#include <helpers/radiolib/CadTiming.h>
#include <helpers/radiolib/HilTxFrequencyGuard.h>
#include <helpers/radiolib/RadioAirtime.h>
#include <helpers/radiolib/SX126xAgcRetention.h>

namespace mesh {
namespace {
using namespace sx1262;

Nrf52Hal bus;
Module module(&bus, CS, DIO1, RESET, BUSY);
SX1262 chip(&module);

uint32_t nowUs() { return k_ticks_to_us_floor64(k_uptime_ticks()); }

// RadioLib subtracts 1 ms plus the configured 5 ms TCXO delay from sleep
// and converts to 24-bit units of 15.625 us. Validate before its unsigned math.
bool validPeriods(uint32_t rx, uint32_t sleep) {
  return rxPowerSavingUsesContinuousFallback(rx, sleep) ||
         (isValidRxPowerSavingPeriod(rx) && isValidRxPowerSavingPeriod(sleep) &&
          sleep >= MC_TCXO_DELAY_US + 1016);
}
constexpr uint32_t rxFlags = RADIOLIB_IRQ_RX_DEFAULT_FLAGS |
    (1UL << RADIOLIB_IRQ_PREAMBLE_DETECTED);
constexpr uint32_t rxEnd = RADIOLIB_IRQ_RX_DEFAULT_MASK |
    (1UL << RADIOLIB_IRQ_CRC_ERR) | (1UL << RADIOLIB_IRQ_HEADER_ERR) |
    (1UL << RADIOLIB_IRQ_TIMEOUT);
constexpr uint32_t activity = RADIOLIB_SX126X_IRQ_PREAMBLE_DETECTED |
    RADIOLIB_SX126X_IRQ_HEADER_VALID;

}  // namespace

bool NativeRadio::validateProfile(const RadioProfileParams& p) const {
  return p.protocol == RadioProfileProtocol::MeshCore && p.freq >= 150 && p.freq <= 960 &&
         RadioProfiles::valid(p, false) &&
         RadioProfiles::safePreamble(p, p.preamble ? p.preamble : rxPowerSavingPreambleForParams(p.sf, p.bw));
}

bool NativeRadio::check(int16_t status) {
  error_ = bus.fault ? RADIOLIB_ERR_SPI_CMD_TIMEOUT : status;
  return error_ == RADIOLIB_ERR_NONE;
}

void NativeRadio::offline() {
  duty_active_ = false;
  disableFrontEnd();
  bus.spiEnd();
  state_ = State::Down;
}

bool NativeRadio::apply(const RadioProfileParams& p, int8_t power) {
  state_ = State::Down;
  duty_active_ = false;
  if (!preparePins()) {
    error_ = RADIOLIB_ERR_INVALID_DIO_PIN;
    return false;
  }
  if (!check(chip.begin(p.freq, p.bw, p.sf, p.cr, RADIOLIB_SX126X_SYNC_WORD_PRIVATE,
                        power, p.preamble, 1.8f, false)) ||
      !check(chip.setCRC(1)) || !check(chip.setCurrentLimit(140)) ||
      !check(chip.setDio2AsRfSwitch(true)) ||
      !check(chip.setRxBoostedGainMode(boosted_, false)) ||
      !check(sx126xApplyRetainedAgcPatch(&chip))) {
    offline();
    return false;
  }

  state_ = State::Idle;
  enableFrontEnd(false, fem_lna_);
  k_msleep(1);
  max_airtime_ = getEstAirtimeFor(MAX_TRANS_UNIT);
  if (!max_airtime_) {
    error_ = RADIOLIB_ERR_WRONG_MODEM;
    offline();
    return false;
  }
  startRecv();
  if (!isInRecvMode()) return false;
  profile_ = p;
  power_ = power;
  return true;
}

bool NativeRadio::configure(float freq, float bw, uint8_t sf, uint8_t cr,
                            int8_t power, uint16_t preamble) {
  RadioProfileParams next;
  next.freq = freq;
  next.bw = bw;
  next.sf = sf;
  next.cr = cr;
  next.preamble = preamble ? preamble : rxPowerSavingPreambleForParams(sf, bw);
  if (!validateProfile(next)) return check(RADIOLIB_ERR_INVALID_MODULATION);
  if (!isTxPowerValid(power)) return check(RADIOLIB_ERR_INVALID_OUTPUT_POWER);
  if (state_ == State::Tx) return false;
  if (state_ == State::Rx && active_ == 0 && profile_ == next && power_ == power) return true;
  if (isReceiving()) return false;
  if (apply(next, power)) {
    next.preamble = preamble;
    profiles_.setPrimary(next, false);
    active_ = 0;
    generation_ = profiles_.generation[0];
    return true;
  }
  const int16_t failure = error_;
  if (profile_.sf) apply(profile_, power_);
  error_ = failure;
  return false;
}

RadioParamApplyResult NativeRadio::trySetParams(float freq, float bw, uint8_t sf, uint8_t cr,
                                                const uint32_t* timings) {
  auto next = profiles_.primary;
  next.freq = freq;
  next.bw = bw;
  next.sf = sf;
  next.cr = cr;
  return trySetPrimaryParams(next, false, timings);
}

RadioParamApplyResult NativeRadio::trySetPrimaryParams(const RadioProfileParams& p,
                                                       bool temporary, const uint32_t* timings) {
  if (!validateProfile(p) || (timings && !validPeriods(timings[0], timings[1])))
    return RadioParamApplyResult::FAILED;
  if (state_ == State::Tx || isReceiving()) return RadioParamApplyResult::BUSY;
  // Save automatic preamble as zero in the profile. Only the hardware
  // receives the concrete preamble for this scan.
  auto next = p;
  auto preview = profiles_;
  preview.setPrimary(p, temporary);
  next.preamble = preview.preamble(0, rxPowerSavingPreambleForParams(p.sf, p.bw));
  if (active_ || next != profile_ || state_ == State::Down) {
    if (!apply(next, power_)) {
      const int16_t failure = error_;
      if (profile_.sf) apply(profile_, power_);
      error_ = failure;
      return RadioParamApplyResult::FAILED;
    }
  }
  profiles_.setPrimary(p, temporary);
  active_ = 0;
  generation_ = profiles_.generation[0];
  return timings ? trySetRxPowerSaving(true, timings[0], timings[1]) : RadioParamApplyResult::APPLIED;
}

RadioParamApplyResult NativeRadio::trySetRxPowerSaving(bool enabled, uint32_t rx, uint32_t sleep) {
  if (state_ == State::Down || (enabled && !validPeriods(rx, sleep)))
    return RadioParamApplyResult::FAILED;
  if (state_ == State::Tx || isReceiving()) return RadioParamApplyResult::BUSY;
  const bool old = duty_requested_;
  const uint32_t old_rx = rx_us_, old_sleep = sleep_us_;
  idle();
  duty_requested_ = enabled;
  rx_us_ = rx;
  sleep_us_ = sleep;
  startRecv();
  if (isInRecvMode()) return RadioParamApplyResult::APPLIED;
  duty_requested_ = old;
  rx_us_ = old_rx;
  sleep_us_ = old_sleep;
  recoverRadio(true);
  return RadioParamApplyResult::FAILED;
}

bool NativeRadio::tune(uint8_t index) {
  auto next = profiles_.params(index);
  next.preamble = profilePreamble(index);
  if (!validateProfile(next)) return false;
  if (active_ == index && next == profile_ && generation_ == profiles_.generation[index] &&
      scanning_ == profiles_.enabled()) return true;
  const uint32_t began = nowUs();
  idle();
  if (state_ == State::Idle &&
      (next.freq == profile_.freq || check(chip.setFrequency(next.freq))) &&
      (next.bw == profile_.bw || check(chip.setBandwidth(next.bw))) &&
      (next.sf == profile_.sf || check(chip.setSpreadingFactor(next.sf))) &&
      (next.cr == profile_.cr || check(chip.setCodingRate(next.cr))) &&
      (next.preamble == profile_.preamble || check(chip.setPreambleLength(next.preamble)))) {
    max_airtime_ = getEstAirtimeFor(MAX_TRANS_UNIT);
    startRecv();
    if (isInRecvMode()) {
      profiles_.sampleSwitch(active_, index, nowUs() - began, k_uptime_get_32());
      profile_ = next;
      active_ = index;
      generation_ = profiles_.generation[index];
      return true;
    }
  }
  // Never describe a partly retuned chip as receiving on the old tuple.
  const int16_t failure = error_;
  apply(profile_, power_);
  error_ = failure;
  return false;
}

void NativeRadio::scan() {
  if (!profiles_.enabled() && !active_ && generation_ == profiles_.generation[0] &&
      !scanning_ && profile_.preamble == profilePreamble(0)) return;
  uint8_t next = 0;
  if (profiles_.enabled()) {
    if (nowUs() - visit_start_ < profiles_.listenUs(active_, profilePreamble(profiles_.slowerProfile())))
      return;
    next = active_ ^ 1;
  }
  if (!isReceiving()) tune(next);
}

RadioParamApplyResult NativeRadio::prepareTransmitProfile(uint8_t index, bool override_rx) {
  if (!profiles_.canTransmit(index, override_rx) || state_ == State::Down)
    return RadioParamApplyResult::FAILED;
  if (state_ == State::Tx || isReceiving()) return RadioParamApplyResult::BUSY;
  return tune(index) ? RadioParamApplyResult::APPLIED : RadioParamApplyResult::FAILED;
}

uint32_t NativeRadio::getProfileAirtime(uint8_t index, int len, uint8_t cr) {
  if (index > 1 || (index && !profiles_.enabled()) || len < 0 || len > MAX_TRANS_UNIT) return 0;
  const auto& p = profiles_.params(index);
  if (!p.sf) return 0;
  DataRate_t rate = {};
  rate.lora.bandwidth = p.bw;
  rate.lora.spreadingFactor = p.sf;
  rate.lora.codingRate = cr >= 4 && cr <= 8 ? cr : p.cr;
  PacketConfig_t packet = {};
  packet.lora.preambleLength = profilePreamble(index);
  packet.lora.crcEnabled = true;
  packet.lora.ldrOptimize = RadioProfiles::symbolUs(p) >= 16000;
  const uint32_t us = chip.calculateTimeOnAir(RADIOLIB_MODEM_LORA, rate, packet, len);
  return isEncodedRadioLibAirtimeError(us) ? 0 : (us + 999) / 1000;
}

bool NativeRadio::setTxPower(int8_t power) {
  return trySetTxPower(power) == RadioParamApplyResult::APPLIED;
}

RadioParamApplyResult NativeRadio::trySetTxPower(int8_t power) {
  if (!isTxPowerValid(power) || state_ == State::Down) return RadioParamApplyResult::FAILED;
  if (power_ == power) return RadioParamApplyResult::APPLIED;
  if (state_ == State::Tx || isReceiving()) return RadioParamApplyResult::BUSY;
  idle();
  if (state_ == State::Idle && check(chip.setOutputPower(power))) {
    startRecv();
    if (isInRecvMode()) {
      power_ = power;
      return RadioParamApplyResult::APPLIED;
    }
  }
  recoverRadio(true);
  return RadioParamApplyResult::FAILED;
}

#if defined(CONFIG_BOARD_MESH_T096)
bool NativeRadio::setLoRaFemLnaEnabled(bool enabled) {
  if (fem_lna_ == enabled) return true;
  fem_lna_ = enabled;
  // Never switch the PA away from TX. The next startRecv() will apply this
  // setting after TX, or during initialisation if preferences loaded first.
  if (state_ == State::Rx || state_ == State::Idle) enableFrontEnd(false, fem_lna_);
  return true;
}
#endif

RadioParamApplyResult NativeRadio::trySetRxBoostedGainMode(bool enabled) {
  if (state_ == State::Down) return RadioParamApplyResult::FAILED;
  if (boosted_ == enabled) return RadioParamApplyResult::APPLIED;
  if (state_ == State::Tx || isReceiving()) return RadioParamApplyResult::BUSY;
  idle();
  if (state_ == State::Idle && check(chip.setRxBoostedGainMode(enabled, false)) &&
      check(sx126xApplyRetainedAgcPatch(&chip))) {
    startRecv();
    if (isInRecvMode()) {
      boosted_ = enabled;
      return RadioParamApplyResult::APPLIED;
    }
  }
  recoverRadio(true);
  return RadioParamApplyResult::FAILED;
}

bool NativeRadio::setCodingRate(uint8_t cr) {
  if (cr < 4 || cr > 8 || state_ == State::Down || state_ == State::Tx || isReceiving())
    return false;
  idle();
  if (state_ == State::Idle && check(chip.setCodingRate(cr))) {
    // The dispatcher restores the configured coding rate after a packet override.
    startRecv();
    if (isInRecvMode()) return true;
  }
  recoverRadio(true);
  return false;
}

void NativeRadio::idle() {
  if (state_ != State::Rx) return;
  duty_active_ = false;
  if (check(chip.standby())) state_ = State::Idle;
  else offline();
}

void NativeRadio::startRecv() {
  if (state_ != State::Idle) return;
  enableFrontEnd(false, fem_lna_);
  busy_until_ = 0;
  scanning_ = profiles_.enabled();
  duty_active_ = false;
  duty_error_ = 0;
  if (duty_requested_ && !scanning_ && !rxPowerSavingUsesContinuousFallback(rx_us_, sleep_us_)) {
    duty_active_ = check(chip.startReceiveDutyCycle(rx_us_, sleep_us_, rxFlags, rxEnd));
    if (!duty_active_) {
      duty_error_ = error_;
      ++duty_failures_;
    }
  }
  if (duty_active_ || check(chip.startReceive(RADIOLIB_SX126X_RX_TIMEOUT_INF, rxFlags, rxEnd))) {
    visit_start_ = nowUs();
    state_ = State::Rx;
  } else {
    offline();
  }
}

bool NativeRadio::recoverRadio(bool hard) {
  if (state_ == State::Tx || !profile_.sf) return false;
  if (!hard) {
    idle();
    startRecv();
    if (isInRecvMode()) return true;
  }
  return apply(profile_, power_);
}

bool NativeRadio::isReceiving() {
  if (!isInRecvMode()) return false;
  // Reading IRQ status over SPI would wake the sleeping SX1262.
  if (duty_active_) return nrf_gpio_pin_read(DIO1);
  if (nrf_gpio_pin_read(DIO1) || bus.digitalRead(BUSY)) return true;
  const uint32_t irq = chip.getIrqFlags();
  if (bus.fault) {
    error_ = RADIOLIB_ERR_SPI_CMD_TIMEOUT;
    offline();
    return false;
  }
  if (irq & RADIOLIB_SX126X_IRQ_RX_DONE) return true;
  if (!(irq & activity)) {
    busy_until_ = 0;
    return false;
  }
  // A partial preamble must not indefinitely block the next transmit.
  const uint32_t now = k_uptime_get_32();
  if (!busy_until_) busy_until_ = now + max_airtime_ + 10;
  if (static_cast<int32_t>(now - busy_until_) < 0) return true;
  busy_until_ = 0;
  chip.clearIrqFlags(activity);
  return nrf_gpio_pin_read(DIO1);
}

bool NativeRadio::setCADScanTimeoutMillis(uint32_t timeout) {
  if (timeout && (timeout < CAD_SCAN_MIN_TIMEOUT_MS || timeout > CAD_SCAN_MAX_TIMEOUT_MS))
    return false;
  cad_timeout_ = timeout;
  return true;
}

uint32_t NativeRadio::getCADScanTimeoutMillis() const {
  return cad_timeout_ ? cad_timeout_ : calculateCadScanTimeoutMillis(profile_.sf, profile_.bw);
}

bool NativeRadio::isTransmitChannelBusy() {
  if (isReceiving() || !isInRecvMode()) return true;
  if (!cad_) return false;
  idle();
  if (state_ != State::Idle) return true;
  bool clear = false;
  if (check(chip.startChannelScan())) {
    const uint32_t start = k_uptime_get_32();
    const uint32_t timeout = getCADScanTimeoutMillis();
    while (!nrf_gpio_pin_read(DIO1) && k_uptime_get_32() - start < timeout)
      k_msleep(1);
    clear = nrf_gpio_pin_read(DIO1) && chip.getChannelScanResult() == RADIOLIB_CHANNEL_FREE;
  }
  startRecv();
  return !clear || !isInRecvMode();
}

int NativeRadio::recvRaw(uint8_t* bytes, int capacity) {
  if (!isInRecvMode()) return 0;
  if (!nrf_gpio_pin_read(DIO1)) {
    scan();
    return 0;
  }
  last_irq_ = k_uptime_get_32();
  // Freeze the FIFO before reading both its length and payload. Pass only
  // complete CRC-checked frames to MeshCore, never a clipped buffer.
  idle();
  if (state_ != State::Idle) {
    ++rx_errors_;
    return 0;
  }
  const uint32_t irq = chip.getIrqFlags();
  const size_t len = (irq & RADIOLIB_SX126X_IRQ_RX_DONE) ? chip.getPacketLength() : 0;
  const bool ok = bytes && len && capacity > 0 && len <= static_cast<size_t>(capacity) &&
                  len <= MAX_TRANS_UNIT && check(chip.readData(bytes, len));
  if (ok) {
    rssi_ = chip.getRSSI();
    snr_ = chip.getSNR();
    last_rx_ = last_irq_;
    ++received_;
  } else {
    ++rx_errors_;
  }
  startRecv();
  return ok ? static_cast<int>(len) : 0;
}

bool NativeRadio::startSendRaw(const uint8_t* bytes, int len) {
  if (!bytes || len <= 0 || len > MAX_TRANS_UNIT || state_ == State::Down ||
      state_ == State::Tx || !hilTransmitFrequencyAllowed(profile_.freq) || isReceiving())
    return false;
  idle();
  if (state_ != State::Idle) return false;
  enableFrontEnd(true);
  if (!check(chip.startTransmit(bytes, len))) {
    const int16_t failure = error_;
    if (check(chip.finishTransmit())) startRecv();
    else offline();
    error_ = failure;
    return false;
  }
  state_ = State::Tx;
  tx_done_ = false;
  return true;
}

bool NativeRadio::isSendComplete() {
  if (state_ != State::Tx || !nrf_gpio_pin_read(DIO1)) return false;
  if (tx_done_) return true;
  const uint32_t irq = chip.getIrqFlags();
  if (bus.fault) {
    error_ = RADIOLIB_ERR_SPI_CMD_TIMEOUT;
    offline();
    return false;
  }
  if (!(irq & RADIOLIB_SX126X_IRQ_TX_DONE)) return false;
  last_irq_ = k_uptime_get_32();
  tx_done_ = true;
  ++sent_;
  return true;
}

void NativeRadio::onSendFinished() {
  if (state_ != State::Tx) return;
  if (check(chip.finishTransmit())) {
    state_ = State::Idle;
    startRecv();
  } else {
    offline();
  }
}

uint32_t NativeRadio::getEstAirtimeFor(int len) {
  if (state_ == State::Down || len < 0 || len > MAX_TRANS_UNIT) return 0;
  if (duty_active_) return getProfileAirtime(active_, len);
  const uint32_t us = chip.getTimeOnAir(len);
  return isEncodedRadioLibAirtimeError(us) ? 0 : (us + 999) / 1000;
}

float NativeRadio::packetScore(float snr, int len) {
  if (!profile_.sf || len < 0 || len > MAX_TRANS_UNIT) return 0;
  const float threshold = RadioProfiles::estimatedMinSnrX4(profile_.sf) * 0.25f;
  if (snr < threshold) return 0;
  const float score = (snr - threshold) * 0.1f * (1.0f - len / 256.0f);
  return score < 1.0f ? score : 1.0f;
}

}  // namespace mesh
