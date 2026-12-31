#include "Dispatcher.h"
#include "helpers/HostKissHooks.h"
#include "helpers/ota/OtaTiming.h"
#include "helpers/RadioDirectionPolicy.h"
#if defined(MESH_ESPNOW_TXSYNC_LAB)
#include "helpers/bridges/ESPNowTxArbiter.h"
#endif
#if MESH_ENABLE_OTA_KISS_DIRECT
#include "helpers/ota/OtaDirectWire.h"
#endif

#if MESH_PACKET_LOGGING
  #include <Arduino.h>
  #include <helpers/SerialPacketLog.h>
#endif

#include <math.h>
#if MESH_STM32_COMPACT_RX_DELAY
#include "helpers/stm32/CompanionRxDelay.h"
#endif
#if MESH_ENABLE_RX_DEGRADATION
#include <stdio.h>
#endif

namespace mesh {

#if !MESH_OTA_PACKET_PACING
static_assert(ota::OTA_SPEED_DEFAULT == 1.0f, "Fixed packet pacing requires the normal 1x relay speed");
#endif

#define MAX_RX_DELAY_MILLIS        32000  // 32 seconds
#define MIN_TX_BUDGET_RESERVE_MS   100    // min budget (ms) required before allowing next TX
#define MIN_TX_BUDGET_AIRTIME_DIV  2      // require at least 1/N of estimated airtime as budget before TX

// Keep space for a primary request and its reply while the request is owned by RX.
static constexpr int PRIMARY_RADIO_PACKET_RESERVE = 2;

#if MESH_ENABLE_FHSS
// The sensorless Mini repeater has no chat subscriptions. Its Mesh base
// rejects sync groups. It cannot originate sync chat or have a mixed queue.
static constexpr bool SyncChats = !MESH_MINI_FHSS_REPEATER;
static bool isSyncChat(const Packet* packet) {
  return SyncChats && packet && packet->tx_radio == RADIO_TX_FHSS_SYNC;
}
#endif

#ifndef NOISE_FLOOR_CALIB_INTERVAL
  #define NOISE_FLOOR_CALIB_INTERVAL   2000     // refresh every 2 seconds
#endif

#ifndef RADIO_LIVENESS_SOFT_MS
  #define RADIO_LIVENESS_SOFT_MS  (30UL * 60UL * 1000UL)
#endif
#ifndef RADIO_LIVENESS_HARD_MS
  #define RADIO_LIVENESS_HARD_MS  (12UL * 60UL * 60UL * 1000UL)
#endif

#define MIN_CAD_FAIL_RETRY_DELAY_MS       50UL
#define MIN_CAD_FAIL_MAX_DURATION_MS     500UL
#define RADIO_PREPARE_BUSY_GRACE_MS      8000UL

static uint32_t validRadioAirtime(uint32_t airtime) {
  // RadioLib estimates originate as 32-bit microseconds. An impossible or
  // error-sentinel estimate must not retain a failed packet for days.
  return airtime <= UINT32_MAX / 1000 ? airtime : 0;
}

static uint32_t scaleCADDelayForQueue(uint32_t normal_delay, int ready_count,
                                     uint32_t minimum_delay) {
  if (ready_count <= 1) return normal_delay;

  uint32_t scaled = normal_delay / (uint32_t)ready_count;
  uint32_t floor = normal_delay < minimum_delay ? normal_delay : minimum_delay;
  return scaled < floor ? floor : scaled;
}

void Dispatcher::setRadioAvailable(bool available) {
  if (radio_available == available) return;

#if MESH_ENABLE_TX_BEACONS
  if (!available) cancelBeaconRadioFrame();
#endif
  radio_available = available;
#if MESH_ENABLE_RX_DEGRADATION
  _radio->invalidateRxDegradation();
#endif
#if MESH_ENABLE_FOREIGN_RADIO
  if (!available && hasForeignRadioFrame()) {
    if (foreign_radio_sending) _radio->onSendFinished();
    finishForeignRadioFrame(false, foreign_radio_sending);
  }
#endif
  radio_nonrx_timer_armed = false;
  if (!dispatcher_started || !radio_available) return;
#if MESH_ENABLE_TX_BEACONS
  if (serviceBeaconRadioFrame()) return;
#endif

  const unsigned long now = _ms->getMillis();
  radio_nonrx_start = now;
  next_floor_calib_time = now;
  agc_reset.reset();
#if MESH_ENABLE_OLD_AGC
  old_agc_reset.reset();
#endif
  _radio->begin();
  prev_isrecv_mode = _radio->isInRecvMode();
#ifdef RADIO_LIVENESS_SOFT_ONLY
  rx_watchdog_window_start = now;
#else
  radio_liveness.begin(now);
  nonrx_soft_recovery_attempted = false;
#endif
  MESH_DEBUG_PRINTLN("Dispatcher: radio transport activated");
}

void Dispatcher::begin() {
#if MESH_ENABLE_TX_BEACONS
  cancelBeaconRadioFrame();
  if (hasBeaconRadioFrame()) return; // restoration owns the peripheral
#endif
#if MESH_ENABLE_FOREIGN_RADIO
  if (hasForeignRadioFrame()) {
    if (foreign_radio_sending && radio_available) _radio->onSendFinished();
    finishForeignRadioFrame(false, foreign_radio_sending);
  }
#endif
  resetStats();
  last_meshcore_recv_millis = 0;
#if MESH_ENABLE_RX_DEGRADATION
  _radio->invalidateRxDegradation();
#endif
  untracked_channel_busy_waiting = Packet::ChannelClear;
  if (outbound) outbound->channel_busy_waiting = Packet::ChannelClear;
  for (int i = 0, count = _mgr->getOutboundTotal(); i < count; ++i) {
    if (auto* pending = _mgr->getOutboundByIdx(i)) pending->channel_busy_waiting = Packet::ChannelClear;
  }
  outbound_radio_retry_at = 0;
  outbound_radio_prepare_deadline = 0;
  outbound_radio_retry_pending = false;
  outbound_radio_retry_used = false;
  outbound_cancellation = OutboundCancellation::None;
#if MESH_OTA_PACKET_PACING
  for (auto& timing : ota_tx_timing) timing = {};
#endif
  radio_nonrx_start = _ms->getMillis();
  radio_nonrx_timer_armed = false;

  duty_cycle_window_ms = getDutyCycleWindowMs();
  float duty_cycle = 1.0f / (1.0f + getAirtimeBudgetFactor());
  tx_budget_ms = (unsigned long)(duty_cycle_window_ms * duty_cycle);
  last_budget_update = _ms->getMillis();

  const unsigned long now = _ms->getMillis();
  agc_reset.reset();
#if MESH_ENABLE_OLD_AGC
  old_agc_reset.reset();
#endif
  dispatcher_started = true;
  if (radio_available) {
    _radio->begin();
    prev_isrecv_mode = _radio->isInRecvMode();
  } else {
    prev_isrecv_mode = false;
    MESH_DEBUG_PRINTLN("Dispatcher: starting without a radio transport");
  }
#ifdef RADIO_LIVENESS_SOFT_ONLY
  rx_watchdog_window_start = now;
#else
  radio_liveness.begin(now);
  nonrx_soft_recovery_attempted = false;
#endif
}

float Dispatcher::getAirtimeBudgetFactor() const {
  return 1.0;
}

void Dispatcher::updateTxBudget() {
  unsigned long now = _ms->getMillis();
  unsigned long elapsed = now - last_budget_update;

  float duty_cycle = 1.0f / (1.0f + getAirtimeBudgetFactor());
  unsigned long max_budget = (unsigned long)(getDutyCycleWindowMs() * duty_cycle);
  float refill = elapsed * duty_cycle + tx_budget_carry;   // keep the fraction, truncating it lost up to 1 ms per call

  if (refill >= 1.0f) {
    tx_budget_ms += (unsigned long)refill;
    tx_budget_carry = refill - (unsigned long)refill;
    if (tx_budget_ms > max_budget) {
      tx_budget_ms = max_budget;
    }
    last_budget_update = now;
  }
}

uint32_t Dispatcher::txBudgetDelay(uint32_t required_ms) const {
  if (tx_budget_ms >= required_ms) return 0;
  return (uint32_t)((required_ms - tx_budget_ms) * (1.0f + getAirtimeBudgetFactor()));
}

bool Dispatcher::restoreOutboundTxOverrides() {
  if (!outbound_restore_cr) return true;
  const uint32_t now = _ms->getMillis();
  if (outbound_restore_retry_at && (int32_t)(now - outbound_restore_retry_at) < 0) return false;
  // A scanner or an intervening settings change may have selected another
  // profile since the failed restore. Restore its configured CR, not a stale
  // default from the preceding packet.
  const uint8_t cr = _radio->profiles()
      ? _radio->profiles()->params(_radio->receiveProfile()).cr : getDefaultTxCodingRate();
  const auto result = _radio->tryRestoreCodingRate(cr >= 4 && cr <= 8 ? cr : outbound_restore_cr);
  if (result == RadioParamApplyResult::APPLIED) {
    outbound_restore_cr = 0;
    outbound_restore_retry_at = outbound_restore_recovery_at = 0;
    return true;
  }
  outbound_restore_retry_at = now + 250;
  if (result == RadioParamApplyResult::BUSY) {
    // A legitimate RX/preamble/duty-cycle sleep is not a failed modulation
    // write. Let receive service drain it without forcing a radio reset.
    outbound_restore_recovery_at = 0;
    return false;
  }
  if (!outbound_restore_recovery_at) outbound_restore_recovery_at = now + RADIO_PREPARE_BUSY_GRACE_MS;
  else if ((int32_t)(now - outbound_restore_recovery_at) >= 0) {
    _err_flags |= ERR_EVENT_RADIO_WATCHDOG;
    _radio->recoverRadio(true);
    outbound_restore_recovery_at = now + RADIO_PREPARE_BUSY_GRACE_MS;
  }
  return false;
}

bool Dispatcher::startOutboundTransmit() {
#if defined(MESH_W12_PRAM_SEQ_TX_LAB) && MESH_W12_PRAM_SEQ_TX_LAB
  // Do not leak a previous attempt's known-pre-TX status across early exits.
  _radio->clearPreTransmitBlock();
  lab_last_start_block=PreTransmitBlock::None;
#endif
  if (!radioDirection::radioTransmitAllowed()) return false;
  if (outbound == NULL) return false;
  if (!restoreOutboundTxOverrides()) {
#if defined(MESH_W12_PRAM_SEQ_TX_LAB) && MESH_W12_PRAM_SEQ_TX_LAB
    lab_last_start_block=PreTransmitBlock::Error;
#endif
    return false;
  }
  if (!isPacketRadioCurrent(outbound)) return false;
  const auto profile_result=_radio->prepareTransmitProfile(outbound->radio_profile,
      outbound->radio_reply && outbound->radio_reply_force);
  if (profile_result!=RadioParamApplyResult::APPLIED) {
#if defined(MESH_W12_PRAM_SEQ_TX_LAB) && MESH_W12_PRAM_SEQ_TX_LAB
    lab_last_start_block=profile_result==RadioParamApplyResult::BUSY
        ? PreTransmitBlock::Busy : PreTransmitBlock::Error;
#endif
    return false;
  }

  int len = 0;
  uint8_t raw[MAX_TRANS_UNIT];

  raw[len++] = outbound->header;
  if (outbound->hasTransportCodes()) {
    memcpy(&raw[len], &outbound->transport_codes[0], 2); len += 2;
    memcpy(&raw[len], &outbound->transport_codes[1], 2); len += 2;
  }
  raw[len++] = outbound->path_len;
  len += Packet::writePath(&raw[len], outbound->path, outbound->path_len);

  if (len + outbound->payload_len > MAX_TRANS_UNIT) {
    MESH_DEBUG_PRINTLN("%s Dispatcher::startOutboundTransmit(): FATAL: Invalid packet queued... too long, len=%d",
                       getLogDateTime(), len + outbound->payload_len);
    return false;
  }
  memcpy(&raw[len], outbound->payload, outbound->payload_len);
  len += outbound->payload_len;
#if MESH_ENABLE_FHSS
  if (auto* profiles = _radio->profiles()) {
    auto& hop = profiles->hopping;
    if (hop.active() && !hop.sendingTiming() && !isSyncChat(outbound)
        && FrequencyHopping::wireSize(len) != len) {
      hop.wrapData(raw, len);
      len += FrequencyHopping::DataBytes;
    }
  }
#endif

  outbound_restore_cr = 0;
  uint8_t default_cr = getDefaultTxCodingRate();
  if (_radio->profiles()) default_cr = _radio->profiles()->params(outbound->radio_profile).cr;
  if (
#if MESH_ENABLE_FHSS
      (!_radio->profiles() || !_radio->profiles()->hoppingActive()) &&
#endif
#if MESH_OTA_GFSK_ENABLED && defined(ENABLE_OTA)
      !_radio->isOtaGfskActive() &&
#endif
      outbound->tx_cr >= 4 && outbound->tx_cr <= 8
      && default_cr >= 4 && default_cr <= 8
      && outbound->tx_cr != default_cr) {
    if (_radio->setCodingRate(outbound->tx_cr)) {
      outbound_restore_cr = default_cr;
    } else {
      MESH_DEBUG_PRINTLN("%s Dispatcher::startOutboundTransmit(): WARN: failed to set packet CR%d",
                         getLogDateTime(), (uint32_t)outbound->tx_cr);
    }
  }
  // Cached estimates can still describe the default CR after a packet-level
  // override. A missing estimate would interrupt TX on the next tick.
  const uint32_t airtime = validRadioAirtime(outbound_restore_cr
      ? _radio->getProfileAirtime(outbound->radio_profile, len, outbound->tx_cr)
      : _radio->getEstAirtimeFor(len));
  if (!airtime) {
#if defined(MESH_W12_PRAM_SEQ_TX_LAB) && MESH_W12_PRAM_SEQ_TX_LAB
    lab_last_start_block = PreTransmitBlock::Error;
#endif
    restoreOutboundTxOverrides();
    return false;
  }
  outbound_start = _ms->getMillis();
#if MESH_ENABLE_FHSS
  // The driver repeats the timing check immediately before touching TX.
  auto* sync_profiles = isSyncChat(outbound) ? _radio->profiles() : nullptr;
  if (sync_profiles) sync_profiles->hopping.sendingSyncGroup(true);
#endif
  const bool started = _radio->startSendRaw(raw, len);
#if MESH_ENABLE_FHSS
  if (sync_profiles) sync_profiles->hopping.sendingSyncGroup(false);
#endif
  if (!started) {
#if defined(MESH_W12_PRAM_SEQ_TX_LAB) && MESH_W12_PRAM_SEQ_TX_LAB
    lab_last_start_block=_radio->takePreTransmitBlock();
#endif
    MESH_DEBUG_PRINTLN("%s Dispatcher::startOutboundTransmit(): ERROR: send start failed!",
                       getLogDateTime());
    restoreOutboundTxOverrides();
    return false;
  }
  outbound_expiry = futureMillis(airtime * 3 / 2);

#if MESH_PACKET_LOGGING
  if (isUsbPacketLoggingAllowed()) {
#if MESH_PACKET_LOGGING_COMPACT
    serialLogCompactPacket(usbLoggingPort(), 'T', raw, len);
#else
    if (usbLogTxFrame) usbLogTxFrame(getLogDateTime(), outbound, raw, len);
    logPacketLine("TX", outbound, len, false, 0.0f, 0);
#endif
  }
#endif
  return true;
}

#if defined(MESH_W12_PRAM_SEQ_TX_LAB) && MESH_W12_PRAM_SEQ_TX_LAB
void Dispatcher::releaseLabOutboundReservation() {
  if (lab_outbound_reservation.packet && !_mgr->releaseOutboundReservation(lab_outbound_reservation)) {
    // The manager's free() also invalidates its own outstanding lease.
    MESH_DEBUG_PRINTLN("Dispatcher: invalid outbound reservation on release");
  }
}

bool Dispatcher::deferLabPreTransmit() {
  if (!outbound || lab_outbound_reservation.packet!=outbound
      || outbound_cancellation!=OutboundCancellation::None) return false;
  const uint32_t now=_ms->getMillis();
  if (!outbound->w12_pre_tx_deadline) {
    outbound->w12_pre_tx_deadline=now+30000U;
    if (!outbound->w12_pre_tx_deadline) outbound->w12_pre_tx_deadline=1;
    lab_has_blocked_packets=true;
  }
  if (int32_t(now-outbound->w12_pre_tx_deadline)>=0) return false;
  const uint32_t delay=getCADFailRetryDelay();
  uint32_t retry_at=now+(delay<50U ? 50U : delay);
  if (int32_t(retry_at-outbound->w12_pre_tx_deadline)>0) retry_at=outbound->w12_pre_tx_deadline;
  if (!retry_at) retry_at=1;
  // A previous uncertain transmit may have consumed the one normal retry.
  // Preserve that policy across queue deferral; never restart it from zero.
  outbound->w12_post_tx_retry_used=outbound_radio_retry_used;
  if (!_mgr->deferReservedOutbound(lab_outbound_reservation,retry_at)) {
    // A full queue or temporary manager failure must not discard the owned
    // packet. Hold its original reservation and retry the defer within the
    // same bounded deadline; no TX is attempted from this state.
    lab_pre_tx_held=true;
    outbound_radio_retry_pending=true;
    outbound_radio_retry_at=retry_at;
    return true;
  }
  lab_pre_tx_held=false;
  outbound=nullptr;
  outbound_radio_retry_pending=false;
  outbound_radio_retry_used=false;
  outbound_radio_prepare_deadline=0;
  outbound_cancellation=OutboundCancellation::None;
  return true;
}
#endif

bool Dispatcher::scheduleOutboundRadioRetry() {
#if defined(MESH_ESPNOW_TXSYNC_LAB)
  // A timed-out physical attempt must retire its grant before another attempt.
  return false;
#endif
  if (outbound == NULL || outbound_radio_retry_used || outbound_cancellation != OutboundCancellation::None) return false;
  // A lost TxDone may follow a real transmission, so a denied flood must not
  // spend its reserved airtime again during radio recovery.
  if (outbound->isRouteFlood() && outbound->flood_retry_policy == FLOOD_RETRY_POLICY_DENY) return false;

  outbound_radio_retry_used = true;
  outbound_radio_retry_pending = true;
  outbound_radio_prepare_deadline = 0;
  outbound_radio_retry_at = futureMillis(getCADFailRetryDelay());
  MESH_DEBUG_PRINTLN("%s Dispatcher: retrying packet once after radio fault",
                     getLogDateTime());
  return true;
}

void Dispatcher::failOutboundTransmit() {
  if (outbound == NULL) return;

#if defined(MESH_W12_PRAM_SEQ_TX_LAB) && MESH_W12_PRAM_SEQ_TX_LAB
  releaseLabOutboundReservation();
  lab_pre_tx_held=false;
#endif
#if defined(MESH_W12_PRAM_SEQ_TX_LAB) && MESH_W12_PRAM_SEQ_TX_LAB
  if (radio_available) restoreOutboundTxOverrides();
#else
  restoreOutboundTxOverrides();
#endif
  if (outbound_cancellation == OutboundCancellation::Delivered) {
    // A downstream echo confirms delivery even if the driver's completion
    // failed. Pending command replies must complete their application barrier.
    onSendComplete(outbound);
  } else {
    if (outbound_cancellation == OutboundCancellation::None) logTxFail(outbound, outbound->getRawLength());
    // Explicit cancellation still releases application references, including
    // pending replies and battery alerts, through the ordinary failure hook.
    onSendFail(outbound);
  }
  releasePacket(outbound);
#if defined(MESH_W12_PRAM_SEQ_TX_LAB) && MESH_W12_PRAM_SEQ_TX_LAB
  lab_outbound_reservation={};
#endif
  outbound = NULL;
  outbound_radio_retry_pending = false;
  outbound_radio_retry_used = false;
  outbound_radio_prepare_deadline = 0;
  outbound_cancellation = OutboundCancellation::None;
}

#if MESH_ENABLE_FOREIGN_RADIO
bool Dispatcher::supportsForeignRadioProtocol(RadioProfileProtocol protocol) const {
  switch (protocol) {
#if MESH_ENABLE_MESHTEXT_RX
    case RadioProfileProtocol::Meshtext: return _radio->supportsMeshtext();
#endif
#if MESH_ENABLE_ETHERNET_TUNNEL
    case RadioProfileProtocol::Ethernet: return _radio->supportsEthernetTunnel();
#endif
#if MESH_ENABLE_HOST_KISS
    case RadioProfileProtocol::Kiss: return _radio->supportsHostKiss();
#endif
    default: return false;
  }
}

bool Dispatcher::isForeignRadioCurrent() const {
  if (!radioDirection::radioTransmitAllowed()) return false;
  const auto* profiles = _radio->profiles();
#if MESH_ENABLE_OTA_KISS_DIRECT
  if (foreign_radio_protocol == RadioProfileProtocol::MeshCore) {
    return radio_available && profiles && foreign_radio_profile < 2
        && profiles->canTransmit(foreign_radio_profile)
        && profiles->params(foreign_radio_profile).protocol == RadioProfileProtocol::MeshCore
        && foreign_radio_generation == profiles->generation[foreign_radio_profile]
        && foreign_radio_ota_epoch != 0 && foreign_radio_ota_epoch == directOtaEpoch()
        && allowDirectOtaTransmit(foreign_radio_profile, foreign_radio_generation);
  }
#endif
  return radio_available && supportsForeignRadioProtocol(foreign_radio_protocol) && profiles
      && allowForeignRadioTransmit()
      && foreign_radio_profile == 1 && profiles->enabled()
      && profiles->canTransmit(foreign_radio_profile)
      && profiles->params(foreign_radio_profile).protocol == foreign_radio_protocol
      && foreign_radio_generation == profiles->generation[foreign_radio_profile];
}

#if MESH_ENABLE_OTA_KISS_DIRECT
bool Dispatcher::queueDirectOtaRadioFrame(const uint8_t* message, uint16_t length,
                                         uint8_t profile, uint32_t generation) {
  if (!message || !length || !radioDirection::radioTransmitAllowed()) return false;
#if MESH_ENABLE_TX_BEACONS
  if (hasBeaconRadioFrame()) return false;
#endif
  const auto* profiles = _radio->profiles();
  const uint32_t epoch = directOtaEpoch();
  if (!radio_available || _radio->isCarrierWaveActive()
      || !epoch
      || !profiles || profile >= 2 || !profiles->canTransmit(profile)
      || profiles->params(profile).protocol != RadioProfileProtocol::MeshCore
      || generation != profiles->generation[profile]
      || !allowDirectOtaTransmit(profile, generation)) return false;
  if (hasForeignRadioFrame()) {
#if MESH_OTA_GFSK_ENABLED && defined(ENABLE_OTA)
    if (isTransmittingDirectGfskOta() && !staged_direct_ota_length
        && profile == foreign_radio_profile && generation == foreign_radio_generation
        && epoch == foreign_radio_ota_epoch
        && (message[0] == ota::OTA_DATA || message[0] == ota::OTA_PROOF)) {
      staged_direct_ota_length = ota::ota_direct_wire_encode(
          staged_direct_ota_bytes, sizeof(staged_direct_ota_bytes), message, length);
      return staged_direct_ota_length != 0;
    }
#endif
    return false;
  }
  const uint16_t encoded = ota::ota_direct_wire_encode(
      foreign_radio_bytes, sizeof(foreign_radio_bytes), message, length);
  if (!encoded) return false;
  foreign_radio_length = encoded;
  foreign_radio_profile = profile;
  foreign_radio_protocol = RadioProfileProtocol::MeshCore;
  foreign_radio_generation = generation;
  foreign_radio_ota_epoch = epoch;
  foreign_radio_retry_at = foreign_radio_prepare_deadline = 0;
  foreign_channel_busy_waiting = false;
#if defined(MESH_W12_PRAM_SEQ_TX_LAB) && MESH_W12_PRAM_SEQ_TX_LAB
  foreign_pre_tx_deadline = 0;
#endif
  foreign_radio_sending = false;
  return true;
}

#if MESH_OTA_GFSK_ENABLED && defined(ENABLE_OTA)
bool Dispatcher::discardStagedDirectOtaFrame() {
  if (!staged_direct_ota_length) return false;
  const uint16_t length = staged_direct_ota_length;
  staged_direct_ota_length = 0;
  if (foreign_radio_ota_epoch == directOtaEpoch()) {
    onDirectOtaRadioSendComplete(staged_direct_ota_bytes, length, foreign_radio_profile,
        foreign_radio_generation, false);
  }
  return true;
}
#endif
#endif

#if defined(MESH_UNIVERSAL_LTO) && MESH_UNIVERSAL_LTO
// Keep the actual shared TX scheduler visible to uploadable-image proof.
__attribute__((noinline, used))
#elif defined(NRF52_PLATFORM) && MESH_ENABLE_HOST_KISS
// Keep the cold shared queue as one executable entry on Nordic Full builds.
// This avoids LTO copies and lets package checks verify the real TX scheduler.
__attribute__((noinline))
#endif
bool Dispatcher::queueForeignRadioFrame(const uint8_t* bytes, size_t length,
                                        uint8_t profile, uint32_t generation,
                                        RadioProfileProtocol protocol) {
#if defined(MESH_ESPNOW_TXSYNC_LAB)
  return false;  // Raw foreign traffic would bypass the MeshCore queue grant.
#endif
  if (!radioDirection::radioTransmitAllowed()) return false;
#if MESH_ENABLE_TX_BEACONS
  if (hasBeaconRadioFrame()) return false;
#endif
  const auto* profiles = _radio->profiles();
  if (!bytes || !length || length > sizeof(foreign_radio_bytes) || hasForeignRadioFrame()
      || !radio_available || !supportsForeignRadioProtocol(protocol) || _radio->isCarrierWaveActive()
      || !allowForeignRadioTransmit()
      || !profiles || profile != 1 || !profiles->enabled() || !profiles->canTransmit(profile)
      || profiles->params(profile).protocol != protocol
      || generation != profiles->generation[profile]) return false;
  memcpy(foreign_radio_bytes, bytes, length);
  foreign_radio_length = (uint16_t)length;
  foreign_radio_profile = profile;
  foreign_radio_protocol = protocol;
  foreign_radio_generation = generation;
  foreign_radio_retry_at = foreign_radio_prepare_deadline = 0;
  foreign_channel_busy_waiting = false;
#if defined(MESH_W12_PRAM_SEQ_TX_LAB) && MESH_W12_PRAM_SEQ_TX_LAB
  foreign_pre_tx_deadline = 0;
#endif
  foreign_radio_sending = false;
  return true;
}

void Dispatcher::finishForeignRadioFrame(bool success, bool account_airtime) {
  if (!hasForeignRadioFrame()) return;
  const bool direct_ota = foreign_radio_protocol == RadioProfileProtocol::MeshCore;
#if MESH_ENABLE_HOST_KISS
  const bool host_kiss = foreign_radio_protocol == RadioProfileProtocol::Kiss;
#endif
  if (account_airtime) {
    const uint32_t elapsed = (uint32_t)_ms->getMillis() - foreign_radio_start;
    total_air_time += elapsed;
    if (direct_ota) {
      noteOtaTransmit(foreign_radio_profile, foreign_radio_generation, elapsed,
                      _ms->getMillis());
    }
    updateTxBudget();
    tx_budget_ms = elapsed >= tx_budget_ms ? 0 : tx_budget_ms - elapsed;
    next_tx_time = futureMillis(txBudgetDelay(MIN_TX_BUDGET_RESERVE_MS));
  }
  if (success && _radio->profiles()) ++_radio->profiles()->tx_packets[foreign_radio_profile];
#if MESH_ENABLE_OTA_KISS_DIRECT
  if (direct_ota) {
    onDirectOtaRadioSendComplete(foreign_radio_bytes, foreign_radio_length,
        foreign_radio_profile, foreign_radio_generation, success);
  }
#endif
  // Retire the active frame before notifying the application. Only a valid
  // staged response retains ownership, and a failure never schedules a retry.
  foreign_radio_length = 0;
  foreign_radio_sending = false;
#if MESH_ENABLE_OTA_KISS_DIRECT
#if MESH_OTA_GFSK_ENABLED && defined(ENABLE_OTA)
  if (staged_direct_ota_length && success && isForeignRadioCurrent()) {
    memcpy(foreign_radio_bytes, staged_direct_ota_bytes, staged_direct_ota_length);
    foreign_radio_length = staged_direct_ota_length;
    staged_direct_ota_length = 0;
  } else {
    discardStagedDirectOtaFrame();
  }
#endif
  if (!foreign_radio_length) foreign_radio_ota_epoch = 0;
#endif
  foreign_radio_yield_meshcore = true;
  foreign_channel_busy_waiting = false;
  foreign_radio_retry_at = foreign_radio_prepare_deadline = 0;
#if defined(MESH_W12_PRAM_SEQ_TX_LAB) && MESH_W12_PRAM_SEQ_TX_LAB
  foreign_pre_tx_deadline = 0;
#endif
  radio_nonrx_start = _ms->getMillis();
  // A direct OTA packet is not a Meshtext/Ethernet send, and must not change
  // either transport's application counters or trigger its callbacks.
  if (direct_ota) {
    if (success) ++n_sent_direct;
#if MESH_ENABLE_HOST_KISS
  } else if (host_kiss) {
    hostkiss::sendComplete(success);
#endif
  } else onForeignRadioSendComplete(success);
}

bool Dispatcher::discardQueuedForeignRadioFrame(RadioProfileProtocol protocol) {
  if (!hasForeignRadioFrame() || foreign_radio_protocol != protocol) return false;
  if (foreign_radio_sending) {
#if MESH_ENABLE_OTA_KISS_DIRECT && MESH_OTA_GFSK_ENABLED && defined(ENABLE_OTA)
    return discardStagedDirectOtaFrame();
#else
    return false;
#endif
  }
  finishForeignRadioFrame(false, false);
  return true;
}

bool Dispatcher::serviceForeignRadioFrame() {
  if (!hasForeignRadioFrame()) return false;
  if (!foreign_radio_sending) {
    if (!isForeignRadioCurrent()) finishForeignRadioFrame(false, false);
    return false;
  }
  if (_radio->isSendComplete()) {
    const bool current = isForeignRadioCurrent();
    _radio->onSendFinished();
    finishForeignRadioFrame(current, true);
    return false;
  }
  if (millisHasNowPassed(foreign_radio_expiry)) {
    _radio->onSendFinished();
    finishForeignRadioFrame(false, true);
    _err_flags |= ERR_EVENT_RADIO_WATCHDOG;
    _radio->recoverRadio(true);
    return false;
  }
  return true;
}

bool Dispatcher::checkForeignRadioSend() {
  if (!hasForeignRadioFrame() || outbound || foreign_radio_sending) return false;
  if (!isForeignRadioCurrent()) {
    finishForeignRadioFrame(false, false);
    return false;
  }
  const uint32_t now = _ms->getMillis();
#if defined(MESH_W12_PRAM_SEQ_TX_LAB) && MESH_W12_PRAM_SEQ_TX_LAB
  if (foreign_pre_tx_deadline && int32_t(now-foreign_pre_tx_deadline)>=0) {
    finishForeignRadioFrame(false,false); return false;
  }
#endif
  if (!restoreOutboundTxOverrides() || _radio->isCarrierWaveActive()) return false;
  if (foreign_radio_protocol == RadioProfileProtocol::MeshCore
      && otaQuietRemaining(foreign_radio_profile, foreign_radio_generation, now, true)) return false;
  // Continuous explicit foreign chat must leave due MeshCore traffic a turn
  // between messages; a blocked/absent MeshCore queue does not stall MT.
  if (foreign_radio_yield_meshcore && _mgr->getOutboundCount(now) > 0) {
    foreign_radio_yield_meshcore = false;
    return false;
  }
  if (foreign_radio_retry_at && (int32_t)(now - foreign_radio_retry_at) < 0) return false;
  const int32_t past_tx_deadline = static_cast<int32_t>(now - static_cast<uint32_t>(next_tx_time));
  if (past_tx_deadline <= 0) {
#if MESH_ENABLE_OTA_KISS_DIRECT && MESH_OTA_GFSK_ENABLED && defined(ENABLE_OTA)
    // A ready GFSK response can start in the completion pass when the TX
    // budget permits it now. A future deadline still holds the frame.
    if (past_tx_deadline < 0 || foreign_radio_protocol != RadioProfileProtocol::MeshCore
        || !_radio->isOtaGfskActive()) return false;
#else
    return false;
#endif
  }
#if MESH_OTA_GFSK_ENABLED && defined(ENABLE_OTA)
  if (!_radio->hasTransmitAirtime(foreign_radio_profile, foreign_radio_length)) return false;
#endif
  updateTxBudget();
  const uint32_t airtime = validRadioAirtime(
      _radio->getProfileAirtime(foreign_radio_profile, foreign_radio_length));
  if (!airtime) { finishForeignRadioFrame(false, false); return false; }
  const uint32_t budget_delay = txBudgetDelay(airtime / MIN_TX_BUDGET_AIRTIME_DIV);
  if (budget_delay) {
    foreign_radio_retry_at = now + budget_delay;
    return false;
  }
  const auto prepared = _radio->prepareTransmitProfile(foreign_radio_profile);
  if (prepared == RadioParamApplyResult::BUSY) {
    if (!foreign_radio_prepare_deadline) {
      uint32_t maximum = validRadioAirtime(_radio->getProfileAirtime(0, MAX_TRANS_UNIT));
      const uint32_t other = validRadioAirtime(_radio->getProfileAirtime(1, MAX_TRANS_UNIT));
      if (other > maximum) maximum = other;
      foreign_radio_prepare_deadline = now + maximum * 3 / 2 + RADIO_PREPARE_BUSY_GRACE_MS;
      if (!foreign_radio_prepare_deadline) foreign_radio_prepare_deadline = 1;
    } else if (millisHasNowPassed(foreign_radio_prepare_deadline)) {
      finishForeignRadioFrame(false, false);
      _err_flags |= ERR_EVENT_RADIO_WATCHDOG;
      _radio->recoverRadio(true);
      return false;
    }
    foreign_radio_retry_at = now + 10;
    return false;
  }
  foreign_radio_prepare_deadline = 0;
  if (prepared != RadioParamApplyResult::APPLIED || !isForeignRadioCurrent()) {
    finishForeignRadioFrame(false, false);
    return false;
  }
  // CAD is the normal bounded pre-transmit check. Waiting does not retain the
  // transceiver: MeshCore RX/TX and profile scanning continue in the meantime.
  if (_radio->isTransmitChannelBusy()) {
    if (!foreign_channel_busy_waiting) {
      foreign_channel_busy_since = now;
      foreign_channel_busy_waiting = true;
    }
    if (radioDirection::mode() == radioDirection::Mode::Tx ||
        now - foreign_channel_busy_since <= getCADFailMaxDuration() ||
        _radio->hasProtectedReceive()) {
      foreign_radio_retry_at = now + getCADFailRetryDelay();
      return false;
    }
    _err_flags |= ERR_EVENT_CAD_TIMEOUT;
  }
  foreign_channel_busy_waiting = false;
  foreign_radio_retry_at = 0;
  foreign_radio_start = _ms->getMillis();
#if defined(MESH_W12_PRAM_SEQ_TX_LAB) && MESH_W12_PRAM_SEQ_TX_LAB
  _radio->clearPreTransmitBlock();
#endif
  if (!_radio->startSendRaw(foreign_radio_bytes, foreign_radio_length)) {
#if defined(MESH_W12_PRAM_SEQ_TX_LAB) && MESH_W12_PRAM_SEQ_TX_LAB
    // Only the guard's explicit result proves startTransmit was never called.
    // Keep this owned slot, but never let a stuck scanner retain it forever.
    const auto block=_radio->takePreTransmitBlock();
    if (block!=PreTransmitBlock::None) {
      const uint32_t at=_ms->getMillis();
      if (!foreign_pre_tx_deadline) {
        foreign_pre_tx_deadline=at+30000U;
        if (!foreign_pre_tx_deadline) foreign_pre_tx_deadline=1;
      }
      if (int32_t(at-foreign_pre_tx_deadline)<0) {
        const uint32_t wait=getCADFailRetryDelay();
        foreign_radio_retry_at=at+(wait<50U ? 50U : wait);
        if (int32_t(foreign_radio_retry_at-foreign_pre_tx_deadline)>0)
          foreign_radio_retry_at=foreign_pre_tx_deadline;
        if (!foreign_radio_retry_at) foreign_radio_retry_at=1;
        return false;
      }
    }
#endif
    // RadioLib owns failure cleanup (including the board's FEM). Unlike
    // MeshCore reliable routing, this transport never retries autonomously.
    // Companion may later submit a separately validated retained chat copy.
    finishForeignRadioFrame(false, false);
    return false;
  }
  foreign_radio_sending = true;
  foreign_radio_expiry = foreign_radio_start + airtime * 3 / 2 + 1000;
  return true;
}
#endif

int Dispatcher::calcRxDelay(float score, uint32_t air_time) const {
#if MESH_STM32_COMPACT_RX_DELAY
  const float factor = stm32::rxDelayExp(2.302585093f * (0.85f - score));  // log(10)
#else
  const float factor = powf(10.0f, 0.85f - score);
#endif
  return (int)((factor - 1.0f) * air_time);
}

uint32_t Dispatcher::getCADFailRetryDelay() const {
  return 200;
}
uint32_t Dispatcher::getCADFailMaxDuration() const {
  return 4000;   // 4 seconds
}

#if MESH_PACKET_LOGGING
void Dispatcher::logPacketLine(const char* direction, const Packet* packet,
                               int len, bool include_rx_metrics, float score,
                               uint32_t air_time) {
  SerialLogLine<256> line;
  line.printf("%s: %s, len=%d (type=%d, route=%s, payload_len=%d)",
              getLogDateTime(), direction, len, packet->getPayloadType(),
              packet->isRouteDirect() ? "D" : "F", packet->payload_len);
  if (include_rx_metrics) {
    line.printf(" SNR=%d RSSI=%d score=%d time=%u", (int)packet->getSNR(),
                (int)packet->getRSSI(), (int)(score * 1000),
                (unsigned)air_time);
    uint8_t packet_hash[MAX_HASH_SIZE];
    packet->calculatePacketHash(packet_hash);
    line.printf(" hash=");
    line.hex(packet_hash, MAX_HASH_SIZE);
  }

  const uint8_t type = packet->getPayloadType();
  if (packet->payload_len >= 2
      && (type == PAYLOAD_TYPE_PATH || type == PAYLOAD_TYPE_REQ
          || type == PAYLOAD_TYPE_RESPONSE || type == PAYLOAD_TYPE_TXT_MSG)) {
    line.printf(" [%02X -> %02X]", (uint32_t)packet->payload[1],
                (uint32_t)packet->payload[0]);
  }
  line.flush(usbLoggingPort());
}
#endif

bool Dispatcher::getNextNoiseFloorWakeDelay(uint32_t& delay_millis) const {
#if (!defined(WIO_E5_MINI_COMPACT_UNSUPPORTED_AGC) || !WIO_E5_MINI_COMPACT_UNSUPPORTED_AGC) && \
    (!defined(STM32WL_COMPANION_COMPACT_UNSUPPORTED_AGC) || !STM32WL_COMPANION_COMPACT_UNSUPPORTED_AGC)
  if(_radio->isAGCMaintenancePending()) { delay_millis=0;return true; }
#endif
  return radioDirection::radioReceiveAllowed() && radio_available
      && _radio->getNoiseFloorWakeDelay(_ms->getMillis(), delay_millis);
}

bool Dispatcher::getNextQueueWakeDelay(uint32_t& delay_millis) const {
#if (!defined(WIO_E5_MINI_COMPACT_UNSUPPORTED_AGC) || !WIO_E5_MINI_COMPACT_UNSUPPORTED_AGC) && \
    (!defined(STM32WL_COMPANION_COMPACT_UNSUPPORTED_AGC) || !STM32WL_COMPANION_COMPACT_UNSUPPORTED_AGC)
  if(_radio->isAGCMaintenancePending()) { delay_millis=0;return true; }
#endif
  const bool dual_profile = radioDirection::radioReceiveAllowed() && isDualRadioActive();
  uint32_t profile_delay = 0;
  if (dual_profile && (!radio_available
      || !_radio->getProfileIdleDelay(profile_delay) || profile_delay == 0)) {
    delay_millis = 0;
    return true;
  }
#if MESH_ENABLE_FOREIGN_RADIO
  if (hasForeignRadioFrame()) { delay_millis = 0; return true; }
#endif
  const uint32_t now = _ms->getMillis();
  bool found = dual_profile;
  uint32_t shortest_delay = profile_delay;
#if defined(MESH_W12_PRAM_SEQ_TX_LAB) && MESH_W12_PRAM_SEQ_TX_LAB
  if (lab_has_blocked_packets) {
    for (int i=0,n=_mgr->getOutboundTotal();i<n;++i) {
      const Packet* pending=_mgr->getOutboundByIdx(i);
      if (!pending || !pending->w12_pre_tx_deadline) continue;
      const int32_t wait=int32_t(pending->w12_pre_tx_deadline-now);
      const uint32_t remaining=wait>0 ? uint32_t(wait) : 0;
      if (!found || remaining<shortest_delay) shortest_delay=remaining;
      found=true;
    }
  }
#endif
#if MESH_ENABLE_TX_BEACONS
  if (radio_available && hasBeaconRadioFrame()) {
    // TX completion and restoration need the fast lifecycle, not timed sleep.
    delay_millis = 0;
    return true;
  }
  if (radio_available && beacon_wake_enabled) {
    const int32_t wait = int32_t(beacon_wake_at - now);
    const uint32_t beacon_delay = wait > 0 ? uint32_t(wait) : 0;
    if (!found || beacon_delay < shortest_delay) shortest_delay = beacon_delay;
    found = true;
  }
#endif
  // Timed MCU sleep must not skip the adaptive maintenance/retry deadline.
#if MESH_ENABLE_OLD_AGC
  if(radioDirection::radioReceiveAllowed() && radio_available) {
    uint32_t old_delay;
    if(old_agc_reset.nextDelay(now,old_delay)) {
      if(!found || old_delay<shortest_delay) shortest_delay=old_delay;
      found=true;
    }
  }
#endif
#if MESH_WARM_RX_LAB_TIMER
  // A fixed lab override still owns a wake deadline when MCU power saving is
  // off. Numeric zero disables it; the independent old timer stays separate.
  uint32_t lab_interval_ms=0;
  const bool lab_timer_active=_radio->supportsWarmRxRefresh()
      && _radio->getWarmRxLabInterval(lab_interval_ms);
  if(radioDirection::radioReceiveAllowed() && radio_available
      && (!_radio->isRxPowerSavingEnabled() || _radio->isRxPowerSavingContinuousFallback())
      && lab_timer_active && lab_interval_ms) {
    uint32_t lab_delay;
    if(agc_reset.nextDelay(now,lab_delay)) {
      if(!found || lab_delay<shortest_delay) shortest_delay=lab_delay;
      found=true;
    }
  }
#endif
  // Track the primary deadline even when MCU power saving is off.
  if (radioDirection::radioReceiveAllowed() && radio_available
      && (!_radio->isRxPowerSavingEnabled() || _radio->isRxPowerSavingContinuousFallback())
      && useAdaptiveAGC()
#if MESH_WARM_RX_LAB_TIMER
      && !lab_timer_active
#endif
      ) {
    uint32_t agc_delay;
    const bool agc_found = agc_reset.nextDelay(now, agc_delay);
    if (agc_found && (!found || agc_delay < shortest_delay)) shortest_delay = agc_delay;
    found = found || agc_found;
    if (agc_found && !agc_reset.recoveryMatches(_radio->getRecoveryCount())) {
      // A Dispatcher-owned recovery can occur after configure() this loop.
      // Poll once before sleeping so the base cadence is restored promptly.
      delay_millis = 0;
      return true;
    }
  }

  uint32_t receive_retry_delay = 0;
  const bool receive_retry = radioDirection::radioReceiveAllowed() && radio_available
      && _radio->getReceiveRetryDelay(now, receive_retry_delay);
  uint32_t rxps_retry_delay = 0;
  const bool rxps_retry = radioDirection::radioReceiveAllowed() && radio_available
      && _radio->getRxPowerSavingRetryDelay(now, rxps_retry_delay);
  if (outbound != NULL) {
    if (outbound_radio_retry_pending) {
      int32_t signed_retry_delay = (int32_t)(outbound_radio_retry_at - now);
      delay_millis = signed_retry_delay > 0 ? (uint32_t)signed_retry_delay : 0;
      // This backoff branch services checkRecv(), but returns before AGC.
      // Wake for a failed RX retry without making overdue AGC a hot poll.
      if (receive_retry && receive_retry_delay < delay_millis) {
        delay_millis = receive_retry_delay;
      }
      if (rxps_retry && rxps_retry_delay < delay_millis) delay_millis = rxps_retry_delay;
#if defined(MESH_W12_PRAM_SEQ_TX_LAB) && MESH_W12_PRAM_SEQ_TX_LAB
      // A different queued packet can expire while this one is retained for
      // a retry. Never sleep past the earliest queued deadline.
      if (found && shortest_delay < delay_millis) delay_millis=shortest_delay;
#endif
      if (dual_profile && profile_delay < delay_millis) {
        delay_millis = profile_delay;
      }
    } else {
      // TX completion/timeout still needs the normal fast lifecycle path.
      delay_millis = 0;
    }
    return true;
  }

  if (receive_retry) {
    if (!found || receive_retry_delay < shortest_delay) shortest_delay = receive_retry_delay;
    found = true;
  }

  if (rxps_retry) {
    if (!found || rxps_retry_delay < shortest_delay) shortest_delay = rxps_retry_delay;
    found = true;
  }

  if (outbound_restore_cr) {
    const int32_t restore_delay = (int32_t)(outbound_restore_retry_at - now);
    const uint32_t delay = restore_delay > 0 ? (uint32_t)restore_delay : 0;
    if (!found || delay < shortest_delay) shortest_delay = delay;
    found = true;
  }

  uint32_t scheduled_for;
  if (_mgr->getNextOutboundExpiry(scheduled_for)) {
    // A duty-cycle guard can outlast other queued packets. The deadline
    // itself is still valid, so service expiry on the following millisecond.
    const int32_t remaining = int32_t(scheduled_for - now);
    const uint32_t delay = remaining < 0 ? 0 : uint32_t(remaining) + 1;
    if (!found || delay < shortest_delay) shortest_delay = delay;
    found = true;
  }
  if (_mgr->getNextOutboundTime(now, scheduled_for)) {
    int32_t signed_queue_delay = (int32_t)(scheduled_for - now);
    uint32_t outbound_delay = signed_queue_delay > 0 ? (uint32_t)signed_queue_delay : 0;
    int32_t signed_tx_delay = (int32_t)(next_tx_time - now);
    if (signed_tx_delay > 0 && (uint32_t)signed_tx_delay > outbound_delay) {
      outbound_delay = (uint32_t)signed_tx_delay;
    }
    if (!found || outbound_delay < shortest_delay) shortest_delay = outbound_delay;
    found = true;
  }

  if (_mgr->getNextInboundTime(now, scheduled_for)) {
    int32_t signed_inbound_delay = (int32_t)(scheduled_for - now);
    uint32_t inbound_delay = signed_inbound_delay > 0 ? (uint32_t)signed_inbound_delay : 0;
    if (!found || inbound_delay < shortest_delay) {
      shortest_delay = inbound_delay;
      found = true;
    }
  }

  if (found) delay_millis = shortest_delay;
  return found;
}

#ifdef WITH_MQTT_BRIDGE
uint32_t Dispatcher::getRadioWatchdogMillis() const {
  return RADIO_WATCHDOG_MS;
}
#endif

#if defined(MESH_W12_PRAM_SEQ_TX_LAB) && MESH_W12_PRAM_SEQ_TX_LAB
void Dispatcher::expireLabBlockedSends() {
  const uint32_t now=_ms->getMillis();
#if MESH_ENABLE_FOREIGN_RADIO
  if (hasForeignRadioFrame() && !foreign_radio_sending && foreign_pre_tx_deadline
      && int32_t(now-foreign_pre_tx_deadline)>=0) finishForeignRadioFrame(false,false);
#endif
  if (lab_pre_tx_held && outbound && outbound->w12_pre_tx_deadline
      && int32_t(now-outbound->w12_pre_tx_deadline)>=0) failOutboundTransmit();
  // Most loops have no blocked packets: avoid an O(queue size) scan until a
  // pre-TX deadline has actually been established.
  if (!lab_has_blocked_packets) return;
  bool remains=outbound && outbound->w12_pre_tx_deadline;
  for (int i=_mgr->getOutboundTotal()-1;i>=0;--i) {
    Packet* pending=_mgr->getOutboundByIdx(i);
    if (!pending || !pending->w12_pre_tx_deadline) continue;
    if (int32_t(now-pending->w12_pre_tx_deadline)<0) { remains=true; continue; }
    Packet* expired=_mgr->removeOutboundByIdx(i);
    if (expired) { onSendFail(expired); releasePacket(expired); }
  }
  lab_has_blocked_packets=remains;
}
#endif

#if MESH_ENABLE_RX_DEGRADATION
bool RxDegradationWatchdog::handleCommand(const char* command, char* reply, size_t capacity) {
  if (!strcmp(command, "get rx.degradation")) {
    const char* stage = !enabled ? "off" : !running ? "paused"
        : pending == Action::Agc ? "agc-pending" : pending == Action::Hard ? "hard-pending"
        : watching ? "post-agc" : profile[0].low || profile[1].low ? "low"
        : profile[0].learned == Training || profile[1].learned == Training ? "armed" : "learning";
    snprintf(reply, capacity, "> %s,r1=%u/%u,r2=%u/%u,agc=%u,hard=%u,failed=%u,cooldown=%u",
             stage, unsigned(profile[0].rate), unsigned(profile[0].baseline),
             unsigned(profile[1].rate), unsigned(profile[1].baseline),
             unsigned(agc_count), unsigned(hard_count), unsigned(failed), unsigned(cooling));
  } else if (!strcmp(command, "set rx.degradation on") || !strcmp(command, "set rx.degradation off")) {
    const bool requested = !strcmp(command, "set rx.degradation on");
    if (enabled != requested) invalidate();
    enabled = requested;
    snprintf(reply, capacity, "OK - rx.degradation %s until reboot", enabled ? "on" : "off");
  } else return false;
  return true;
}

void Dispatcher::checkRxDegradation(uint32_t now, bool maintenance) {
  auto* watchdog = _radio->rxDegradation();
  if (!watchdog || !watchdog->due(now)) return;
  const auto* profiles = _radio->profiles();
  if (!profiles || profiles->primaryRecoveryPending() || profiles->secondaryOnly()
      || profiles->primary_temporary || profiles->secondary_temporary) {
    watchdog->invalidate();
    return;
  }
  const uint8_t mode = (profiles->enabled() ? 1 : 0)
      | (_radio->isRxPowerSavingEnabled() ? 2 : 0)
      | (_radio->isRxPowerSavingContinuousFallback() ? 4 : 0);
  const auto action = watchdog->poll(now, total_air_time, _radio->getRecoveryCount(),
                                     profiles->generation, mode);
  if (action == RxDegradationWatchdog::Action::None || maintenance
      || outbound_restore_cr || hasOutbound() || _radio->hasAGCMaintenanceWork()
      || _radio->isCalibratingNoiseFloor()) return;
  // Use the short AGC path. It knows about BUSY during duty-cycle sleep
  // and can retain a good floor estimate. Both paths protect unread packets.
  const bool hard = action == RxDegradationWatchdog::Action::Hard;
  const uint32_t before = _radio->getRecoveryCount();
  const bool ok = hard ? _radio->recoverRadio(true) : _radio->tryResetAGC();
  const uint32_t after = _radio->getRecoveryCount();
  if (ok || after != before) {
    _err_flags |= ERR_EVENT_RADIO_WATCHDOG;
    MESH_DEBUG_PRINTLN("RX rate watchdog: %s, success=%d", hard ? "radio reset" : "AGC", ok);
  }
  const uint32_t finished = _ms->getMillis();
  watchdog->attempted(finished, total_air_time, after, ok);
  if (ok) agc_reset.noteSkipped(finished);
#ifndef RADIO_LIVENESS_SOFT_ONLY
  if (hard && ok) radio_liveness.noteHardRecoveryResult(finished, true);
#endif
}
#endif

void Dispatcher::loop() {
  // Free overdue work before RX needs a pool slot, including while FHSS is
  // acquiring lock or another radio owner prevents normal queue selection.
  _mgr->expireOutbound(_ms->getMillis());
  releaseDroppedOutbound();
#if defined(MESH_WARM_RX_REFRESH) && MESH_WARM_RX_REFRESH
  uint32_t primary_cadence_ms=radioDirection::radioReceiveAllowed()
      && (!_radio->isRxPowerSavingEnabled() || _radio->isRxPowerSavingContinuousFallback())
      ? (uint32_t)getAGCResetInterval() : 0;
#if MESH_WARM_RX_LAB_TIMER
  uint32_t lab_cadence_ms=0;
  if(_radio->getWarmRxLabInterval(lab_cadence_ms) && radioDirection::radioReceiveAllowed()
      && (!_radio->isRxPowerSavingEnabled() || _radio->isRxPowerSavingContinuousFallback())) primary_cadence_ms=lab_cadence_ms;
#endif
  _radio->configureAGCMaintenance(primary_cadence_ms);
  if(_radio->isAGCMaintenanceActive()) {
    _radio->loop();
    if(_radio->isAGCMaintenanceActive()) return;
  }
#endif

#if defined(MESH_W12_PRAM_SEQ_TX_LAB) && MESH_W12_PRAM_SEQ_TX_LAB
  expireLabBlockedSends();
#endif
  // Rebase an old TX deadline before signed comparisons can mistake it for
  // a future guard, even with no queued packets or the radio suspended.
  // A late loop can already be past the signed half-wrap. Neither CAD nor
  // airtime credit can schedule a guard a quarter-wrap (12 days) ahead:
  // even the largest valid airtime at 1% duty requires less than 3 days.
  const uint32_t guard_now = _ms->getMillis();
  constexpr uint32_t quarter_wrap = 1UL << 30;
  const uint32_t tx_age = guard_now - uint32_t(next_tx_time);
  if (tx_age >= quarter_wrap && tx_age < 3 * quarter_wrap) {
    next_tx_time = guard_now - 1;  // Preserve the strict deadline comparison.
  }
#if MESH_ENABLE_TX_BEACONS
  // Keep an expired RF-start guard retired through later millis() wraps.
  // Observe it even while the radio is suspended or an active lease returns
  // early; this retires only the guard, never the frame or radio ownership.
  if (beacon_has_started
      && uint32_t(guard_now - beacon_last_start) >= BEACON_START_GUARD_MS) {
    beacon_has_started = false;
  }
#endif
  if (!radio_available) {
    // Keep packet-manager cleanup alive, but never touch an uninitialized or
    // physically unavailable radio. sendPacket() rejects new outbound work
    // while this state is active, so no queue can silently fill up.
    releaseDroppedOutbound();
    return;
  }

#if MESH_ENABLE_TX_BEACONS
  // Restore before any calibration/scan/watchdog can observe a foreign tuple.
  if (serviceBeaconRadioFrame()) return;
#endif
  if (radioDirection::radioReceiveAllowed() && millisHasNowPassed(next_floor_calib_time)) {
    _radio->triggerNoiseFloorCalibrate(getInterferenceThreshold());
    _radio->setCADEnabled(getCADEnabled());
    next_floor_calib_time = futureMillis(NOISE_FLOOR_CALIB_INTERVAL);
  }
  // TX-only skips receive calibration, but keeps its saved CAD policy.
  if (!radioDirection::radioReceiveAllowed()) _radio->setCADEnabled(
      radioDirection::mode() == radioDirection::Mode::Tx || getCADEnabled());
  _radio->loop();
  // A maintenance carrier has no TxDone packet. Keep its deadline serviced,
  // but leave queued packets and RX/AGC watchdogs alone until normal RX returns.
  if (_radio->isCarrierWaveActive()) {
#if MESH_ENABLE_RX_DEGRADATION
    _radio->invalidateRxDegradation();
#endif
    return;
  }
#if MESH_ENABLE_FOREIGN_RADIO
  // Use the same physical-radio owner and cleanup path as MeshCore TX. A
  // foreign packet never enters the MeshCore retry/forwarding machinery.
  if (serviceForeignRadioFrame()) return;
#endif

  const unsigned long now = _ms->getMillis();
  const bool receive_allowed = radioDirection::radioReceiveAllowed();
  // Actual RXPS already sleeps/wakes the frontend; continuous fallback does
  // not. Keep maintenance while preserving the saved RXPS intent/AGC interval
  // and independent old timer. A successful RXPS retry suppresses it again.
  const bool primary_agc_allowed=receive_allowed
      && (!_radio->isRxPowerSavingEnabled() || _radio->isRxPowerSavingContinuousFallback());
  int configured_agc_interval = receive_allowed ? getAGCResetInterval() : 0;
  bool adaptive = receive_allowed && useAdaptiveAGC();
#if MESH_WARM_RX_LAB_TIMER
  const uint32_t lab_revision=_radio->warmRxLabTimerRevision();
  if(lab_revision!=_agc_lab_timer_revision) {
    // Even equal numeric intervals in a different mode begin one future
    // deadline, with no forced maintenance or replay of missed slots.
    agc_reset.reset(); _agc_lab_timer_revision=lab_revision;
  }
  uint32_t lab_interval_ms=0;
  if(_radio->supportsWarmRxRefresh() && _radio->getWarmRxLabInterval(lab_interval_ms)) {
    configured_agc_interval=static_cast<int>(lab_interval_ms);
    adaptive=false; // The lab override requests a fixed millisecond cadence.
  }
#endif
  const int agc_interval = primary_agc_allowed ? configured_agc_interval : 0;
  agc_reset.configure(now, agc_interval > 0 ? agc_interval : 0,
                      adaptive, adaptive ? _radio->getRecoveryCount() : 0);
#if MESH_ENABLE_OLD_AGC
  // RXPS suspends the primary pulse, but the full calibration still has
  // its own deadline. Respect an explicit "agc 0" in automatic mode.
  const uint32_t old_setting = receive_allowed && _radio->supportsOldAGC()
      ? _radio->getOldAGCInterval() : 0;
  const uint32_t old_interval = old_setting == AGC_OLD_AUTO
      ? (configured_agc_interval > 0 && !isDualRadioActive() ? AGC_OLD_AUTO_SINGLE_MS : 0)
      : oldAGCIntervalMillis(old_setting);
  old_agc_reset.configure(now, old_interval, false, 0);
#endif
  if (!radio_nonrx_timer_armed) {
    // Application setup can outlast the watchdog after begin() leaves the
    // radio in standby. Start observing when loop service actually begins,
    // giving checkRecv() below its first normal opportunity to enter RX.
    radio_nonrx_start = now;
    radio_nonrx_timer_armed = true;
  }
  // check for radio 'stuck' in mode other than Rx
  bool is_recv = _radio->isInRecvMode();
  if (is_recv != prev_isrecv_mode) {
    prev_isrecv_mode = is_recv;
    if (!is_recv) {
      radio_nonrx_start = now;
    }
#ifndef RADIO_LIVENESS_SOFT_ONLY
    else {
      nonrx_soft_recovery_attempted = false;
    }
#endif
  }
  bool recovered_this_loop = false;
  if (!receive_allowed) {
#if MESH_ENABLE_RX_DEGRADATION
    _radio->invalidateRxDegradation();
#endif
    // Intentional TX-only/disabled operation is not a deaf receiver. Give RX
    // a fresh watchdog allowance when it is enabled again.
    radio_nonrx_start = now;
#ifdef RADIO_LIVENESS_SOFT_ONLY
    rx_watchdog_window_start = now;
#else
    radio_liveness.begin(now);
#endif
  }
  if (receive_allowed && !is_recv && outbound == NULL && now - radio_nonrx_start > 8000) {
    _err_flags |= ERR_EVENT_STARTRX_TIMEOUT;
#ifdef RADIO_LIVENESS_SOFT_ONLY
    MESH_DEBUG_PRINTLN("Radio watchdog: radio outside RX for %lu ms; soft recovery",
                       now - radio_nonrx_start);
    if (_radio->recoverRadio(false)) {
      rx_watchdog_window_start = now;
      recovered_this_loop = true;
    }
#else
    const bool hard = nonrx_soft_recovery_attempted;
    MESH_DEBUG_PRINTLN("Radio watchdog: radio outside RX for %lu ms; %s recovery",
                       now - radio_nonrx_start, hard ? "hard" : "soft");
    if (_radio->recoverRadio(hard)) recovered_this_loop = true;
    nonrx_soft_recovery_attempted = true;
#endif
    radio_nonrx_start = now; // bounded retry cadence if recovery is unsupported
  }

  if (outbound) {  // waiting for outbound send to complete, or for its one radio retry
#if defined(MESH_W12_PRAM_SEQ_TX_LAB) && MESH_W12_PRAM_SEQ_TX_LAB
    if (lab_pre_tx_held) {
      checkRecv();
      if (outbound_cancellation!=OutboundCancellation::None || !isPacketRadioCurrent(outbound)
          || !allowPacketTransmit(outbound)) { failOutboundTransmit(); return; }
      if (!millisHasNowPassed(outbound_radio_retry_at)) return;
      if (!deferLabPreTransmit()) failOutboundTransmit();
      return;
    }
#endif
    if (outbound_radio_retry_pending) {
      // The failed send has already returned the chip to RX. Drain a packet
      // arriving during backoff before asking to retune; otherwise BUSY can
      // keep the retry waiting forever on an unread RxDone interrupt.
      checkRecv();
      // A cancelled or expired packet must retire even if the chip never
      // becomes available for another retune (including an armed OTA reboot).
      if (outbound_cancellation != OutboundCancellation::None
          || !isPacketRadioCurrent(outbound) || !allowPacketTransmit(outbound)) {
        failOutboundTransmit();
        return;
      }
      if (!millisHasNowPassed(outbound_radio_retry_at)) return;
#if MESH_ENABLE_FHSS
      if (auto* profiles = _radio->profiles()) {
        if (profiles->hopping.needsStart()) profiles->hopping.requestStart(_ms->getMillis(), getCADFailRetryDelay());
        // A retained retry blocks both RX watchdogs while it owns the
        // transmitter. Release it on lost lock, including a passive follower
        // that can only reacquire by receiving another pair of samples.
        // A retained group cannot wait behind a control exchange while it
        // owns the one transmitter that must service that exchange.
        if (profiles->hopping.awaitingLock() ||
            (isSyncChat(outbound) &&
             (profiles->hopping.exchangePending() || profiles->hopping.controlDue(_ms->getMillis())))) {
          failOutboundTransmit();
          return;
        }
        // A retained retry gets a fresh opening, never the tail of a burst.
        if ((!isSyncChat(outbound) && profiles->hopping.inBurst()) ||
            !profiles->hopping.canStart(_ms->getMillis(), getCADEnabled(), isSyncChat(outbound))) return;
      }
#endif
      if (!restoreOutboundTxOverrides()) {
        // Release a failed retained retry; restoration itself remains pending
        // while normal RX/watchdog service and future queued work continue.
        failOutboundTransmit();
        return;
      }
      const auto prepared = _radio->prepareTransmitProfile(outbound->radio_profile,
          outbound->radio_reply && outbound->radio_reply_force);
      if (prepared == RadioParamApplyResult::BUSY) {
#if defined(MESH_W12_PRAM_SEQ_TX_LAB) && MESH_W12_PRAM_SEQ_TX_LAB
        // It is provably before TX; return the original reservation to the
        // queue so higher-priority work can proceed, retaining retry state.
        if (lab_outbound_reservation.packet==outbound && deferLabPreTransmit()) return;
#endif
        if (outbound_radio_prepare_deadline == 0) {
          // A frame already being received may legitimately own either scan
          // profile. Allow its longest full-packet airtime plus recovery grace.
          // This timer covers only prepare BUSY, not ordinary CAD backoff.
          uint32_t airtime = validRadioAirtime(_radio->getProfileAirtime(0, MAX_TRANS_UNIT));
          if (isDualRadioActive()) {
            const uint32_t other = validRadioAirtime(_radio->getProfileAirtime(1, MAX_TRANS_UNIT));
            if (other > airtime) airtime = other;
          }
          const uint32_t timeout = airtime * 3 / 2 + RADIO_PREPARE_BUSY_GRACE_MS;
          outbound_radio_prepare_deadline = _ms->getMillis() + timeout;
          if (outbound_radio_prepare_deadline == 0) outbound_radio_prepare_deadline = 1;
        } else if (millisHasNowPassed(outbound_radio_prepare_deadline)) {
          // Retaining outbound disables the non-RX watchdog, and this backoff
          // bypasses the liveness watchdog. Release ownership before recovery
          // so even a failed reset cannot pin all later queue entries forever.
          _err_flags |= ERR_EVENT_RADIO_WATCHDOG;
          MESH_DEBUG_PRINTLN("%s Dispatcher: radio retry profile remained busy", getLogDateTime());
          failOutboundTransmit();
          _radio->recoverRadio(true);
          radio_nonrx_start = _ms->getMillis();
          return;
        }
        outbound_radio_retry_at = futureMillis(10);
        return;
      }
      outbound_radio_prepare_deadline = 0;

      if (prepared == RadioParamApplyResult::FAILED || !isPacketRadioCurrent(outbound)
          || !allowPacketTransmit(outbound)) {
        MESH_DEBUG_PRINTLN("%s Dispatcher::loop(): radio retry packet no longer allowed, type=%u",
                           getLogDateTime(), (uint32_t)outbound->getPayloadType());
        failOutboundTransmit();
      } else {
        uint32_t retry_delay;
        const auto channel = checkTransmitChannel(outbound, retry_delay);
#if MESH_ENABLE_FHSS
        if (channel == ChannelAdmission::DropSlowCad) {
          failOutboundTransmit();
          return;
        }
        if (_radio->profiles() && !_radio->profiles()->hopping.canStart(_ms->getMillis(), false,
              isSyncChat(outbound))) return;
#endif
        if (channel == ChannelAdmission::Wait || channel == ChannelAdmission::WaitPassive) {
          outbound_radio_retry_at = futureMillis(retry_delay);
          return;
        }
        if (channel == ChannelAdmission::DropRetry) {
          failOutboundTransmit();
          return;
        }
        outbound_radio_retry_pending = false;
        if (!allowPacketTransmit(outbound)) {
          failOutboundTransmit();
        } else if (!startOutboundTransmit()) {
#if defined(MESH_W12_PRAM_SEQ_TX_LAB) && MESH_W12_PRAM_SEQ_TX_LAB
          const auto block=lab_last_start_block;
          if (block!=PreTransmitBlock::None && deferLabPreTransmit()) return;
#endif
          failOutboundTransmit();
        } else return;
      }
    } else if (_radio->isSendComplete()) {
      long t = _ms->getMillis() - outbound_start;
      total_air_time += t;
      if (outbound->getPayloadType() == PAYLOAD_TYPE_OTA) {
        noteOtaTransmit(outbound->radio_profile, outbound->radio_generation,
                        t > 0 ? (uint32_t)t : 0, _ms->getMillis());
      }
      MESH_DEBUG_PRINTLN("%s Dispatcher::loop(): TX complete (len=%d, airtime=%ld ms)",
                         getLogDateTime(),
                         2 + outbound->getPathByteLen() + outbound->payload_len, t);

      updateTxBudget();

      if (t > tx_budget_ms) {
        tx_budget_ms = 0;
      } else {
        tx_budget_ms -= t;
      }

      next_tx_time = futureMillis(txBudgetDelay(MIN_TX_BUDGET_RESERVE_MS));

      _radio->onSendFinished();
#if defined(MESH_ESPNOW_TXSYNC_LAB)
      bridge::completeEspNowTx(_ms->getMillis());
#endif
      // RX can occur entirely between two loop observations during a TX
      // burst. Start a fresh RX recovery allowance after each successful TX;
      // otherwise a later CAD pause can trip the eight-second watchdog using
      // the start time of the whole healthy burst.
      radio_nonrx_start = _ms->getMillis();
      restoreOutboundTxOverrides();
#if MESH_ENABLE_FLOOD_RETURN_FILTER
      // Only physical completion establishes a path. onSendComplete can also
      // mean that an echo cancelled a queued transmission.
      if (outbound->forwarded && outbound->isRouteFlood()) onFloodTransmitted(outbound);
#endif
      logTx(outbound, 2 + outbound->getPathByteLen() + outbound->payload_len);
      onSendComplete(outbound);
      if (auto* p = _radio->profiles()) ++p->tx_packets[outbound->radio_profile];
      if (outbound->isRouteFlood()) {
        n_sent_flood++;
      } else {
        n_sent_direct++;
      }
#if defined(MESH_W12_PRAM_SEQ_TX_LAB) && MESH_W12_PRAM_SEQ_TX_LAB
      releaseLabOutboundReservation();
#endif
      releasePacket(outbound);  // return to pool
#if defined(MESH_W12_PRAM_SEQ_TX_LAB) && MESH_W12_PRAM_SEQ_TX_LAB
      lab_outbound_reservation={};
#endif
      outbound = NULL;
      outbound_radio_retry_pending = false;
      outbound_radio_retry_used = false;
      outbound_cancellation = OutboundCancellation::None;
    } else if (millisHasNowPassed(outbound_expiry)) {
      MESH_DEBUG_PRINTLN("%s Dispatcher::loop(): WARNING: outbound packed send timed out!", getLogDateTime());

      _radio->onSendFinished();
      restoreOutboundTxOverrides();
      _err_flags |= ERR_EVENT_RADIO_WATCHDOG;
      const bool recovered = _radio->recoverRadio(true);
      recovered_this_loop = true;
      if (!recovered) {
        MESH_DEBUG_PRINTLN("%s Dispatcher::loop(): WARNING: hard radio recovery after TX timeout failed!",
                           getLogDateTime());
      }
      if (recovered && scheduleOutboundRadioRetry()) return;
      failOutboundTransmit();
    } else {
      return;  // can't do any more radio activity until send is complete or timed out
    }

    // TX retirement is not a witnessed primary pulse. Keep its periodic
    // deadline; only legacy maintenance restarts its idle timer after TX.
    if (!_radio->supportsWarmRxRefresh()) agc_reset.noteTransmit(_ms->getMillis());
  }

  const uint32_t agc_now = _ms->getMillis();
#if MESH_ENABLE_RX_DEGRADATION
  bool primary_agc_serviced = false;
#endif
#if MESH_ENABLE_OLD_AGC
  bool old_agc_serviced=false;
  if(old_agc_reset.due(agc_now)) {
    old_agc_serviced=true;
    // A shared recovery already serviced the radio. Keep the old timer due
    // without running a second maintenance sequence in this same loop.
    const auto result=recovered_this_loop ? AGCMaintenanceResult::Deferred
        : _radio->periodicOldAGCMaintenance();
    const uint32_t finished=_ms->getMillis();
    if(result==AGCMaintenanceResult::Applied) old_agc_reset.noteAttempt(finished);
    // A checked reset can fail after touching the chip. Preserve its failure
    // and leave recovery to the receiver instead of retrying calibration at
    // 4 Hz. Busy ownership still gets the short deferred retry.
    else if(result==AGCMaintenanceResult::Failed) old_agc_reset.noteSkipped(finished);
    else old_agc_reset.noteDeferred(finished,250);
  }
#else
  constexpr bool old_agc_serviced=false;
#endif
  if ((!adaptive || !recovered_this_loop) && agc_interval > 0
      && (adaptive ? agc_reset.due(agc_now)
      : millisHasNowPassed(agc_reset.nextAt()))) {
    bool attempted = false;
    bool skipped = false;
#if defined(MESH_W12_PRAM_EXPERIMENT) && MESH_W12_PRAM_EXPERIMENT
    const uint32_t lab_agc_retry_ms = _radio->labAGCMaintenanceRetryMs();
#endif
#if defined(MESH_WARM_RX_REFRESH) && MESH_WARM_RX_REFRESH
    const bool bounded_pulse = _radio->supportsWarmRxRefresh();
    // Consume a result from an already-admitted pulse even after the window.
    // An idle expired slot must not start a fresh request or interrupt RX/TX.
    skipped = bounded_pulse && agc_reset.retryExpired(agc_now)
        && !_radio->hasAGCMaintenanceWork();
    if (!skipped) {
#endif
    if(old_agc_serviced) {
      attempted=false; // Keep both maintenance timers from running in one loop.
    } else
#if defined(MESH_W12_PRAM_EXPERIMENT) && MESH_W12_PRAM_EXPERIMENT
    if (lab_agc_retry_ms) {
      // The scanner owns RF or a FIFO is ambiguous: never credit a no-op as
      // maintenance, including in the legacy fixed-interval path.
      attempted = false;
    } else
#endif
    #if defined(MESH_WARM_RX_REFRESH) && MESH_WARM_RX_REFRESH
    {
      // An old attempt owns this loop. Do not count an uninvoked primary
      // request or run both maintenance methods back to back.
      const auto result=(!recovered_this_loop && !old_agc_serviced)
          ? _radio->periodicAGCMaintenance(adaptive) : AGCMaintenanceResult::Deferred;
      attempted=result==AGCMaintenanceResult::Applied;
      // Real command failures keep their diagnostics, but neither promote the
      // adaptive interval nor repeat within the recoverable-witness window.
      skipped=result==AGCMaintenanceResult::Failed;
    }
    #else
    if (!adaptive) {
      _radio->resetAGC();
      attempted = true;
    } else {
      attempted = !_radio->isCalibratingNoiseFloor() && _radio->tryResetAGC();
    }
    #endif
#if defined(MESH_WARM_RX_REFRESH) && MESH_WARM_RX_REFRESH
    }
#endif
    if (attempted) {
      agc_reset.noteAttempt(_ms->getMillis());
    } else if (skipped) {
      agc_reset.noteSkipped(_ms->getMillis());
    } else {
      // Ownership/calibration deferral is not a reset or health evidence.
      const uint32_t deferred_at = _ms->getMillis();
#if ((defined(WIO_E5_MINI_COMPACT_UNSUPPORTED_AGC) && WIO_E5_MINI_COMPACT_UNSUPPORTED_AGC) || \
    (defined(STM32WL_COMPANION_COMPACT_UNSUPPORTED_AGC) && STM32WL_COMPANION_COMPACT_UNSUPPORTED_AGC)) && !MESH_WARM_RX_REFRESH
      uint32_t retry_delay = old_agc_serviced?250:50, receive_delay;
#else
      uint32_t retry_delay = old_agc_serviced?250:_radio->agcMaintenanceRetryMs(), receive_delay;
#endif
#if defined(MESH_W12_PRAM_EXPERIMENT) && MESH_W12_PRAM_EXPERIMENT
      if (lab_agc_retry_ms > retry_delay) retry_delay = lab_agc_retry_ms;
#endif
      if (adaptive && _radio->getReceiveRetryDelay(deferred_at, receive_delay)
          && receive_delay > retry_delay) retry_delay = receive_delay;
#if defined(MESH_WARM_RX_REFRESH) && MESH_WARM_RX_REFRESH
      if (bounded_pulse) agc_reset.noteDeferredWithinWindow(deferred_at, retry_delay);
      else
#endif
      agc_reset.noteDeferred(deferred_at, retry_delay);
    }
#if MESH_ENABLE_RX_DEGRADATION
    primary_agc_serviced = attempted || skipped;
#endif
  }

  // check inbound (delayed) queue
  {
    const uint32_t now = _ms->getMillis();
    uint32_t next_inbound;
    // Packet managers with deadline support avoid a full priority scan while
    // every delayed packet is still in the future. Legacy managers retain the
    // original getNextInbound() behavior.
    if (!_mgr->getNextInboundTime(now, next_inbound)
        || (int32_t)(next_inbound - now) <= 0) {
      Packet* pkt = _mgr->getNextInbound(now);
      if (pkt) {
        processRecvPacket(pkt);
      }
    }
  }
  checkRecv();

  // Count only successful recvRaw() delivery as RX activity. Check after
  // draining RX and completing TX, before starting the next queued transmit:
  // a packet arriving at the deadline prevents unnecessary recovery, and a
  // continuous TX queue cannot hide a deaf receiver. The driver defers any
  // recovery that would interrupt a pending packet or an active reception.
  if (receive_allowed && _radio->isInRecvMode() && outbound == NULL && !recovered_this_loop) {
    const unsigned long now = _ms->getMillis();
    uint32_t soft_liveness_ms = RADIO_LIVENESS_SOFT_MS;
#ifdef WITH_MQTT_BRIDGE
    const uint32_t configured_watchdog_ms = getRadioWatchdogMillis();
    if (configured_watchdog_ms > 0) soft_liveness_ms = configured_watchdog_ms;
#endif
#ifdef RADIO_LIVENESS_SOFT_ONLY
    if (soft_liveness_ms > 0 && (uint32_t)(now - rx_watchdog_window_start) >= soft_liveness_ms) {
      _err_flags |= ERR_EVENT_RADIO_WATCHDOG;
      MESH_DEBUG_PRINTLN("Radio watchdog: no packet received in observation window for %lu ms, state=%d, soft recovery",
                         (unsigned long)(uint32_t)(now - rx_watchdog_window_start), _radio->getRadioState());
      _radio->recoverRadio(false);
      // This radio has no independently resettable RF peripheral. Allow a
      // full observation interval between attempts on a quiet mesh.
      rx_watchdog_window_start = now;
    }
#else
    uint32_t hard_liveness_ms = RADIO_LIVENESS_HARD_MS;
    if (soft_liveness_ms > hard_liveness_ms / 2) {
      hard_liveness_ms = soft_liveness_ms <= 0x7FFFFFFFUL
          ? soft_liveness_ms * 2 : 0xFFFFFFFFUL;
    }
    const RadioRecoveryAction action = radio_liveness.poll(
        now, soft_liveness_ms, hard_liveness_ms);
    if (action != RadioRecoveryAction::NONE) {
      const bool hard = action == RadioRecoveryAction::HARD;
      _err_flags |= ERR_EVENT_RADIO_WATCHDOG;
      MESH_DEBUG_PRINTLN("Radio watchdog: no packet received in observation window for %lu ms, state=%d, %s recovery",
                         (unsigned long)(uint32_t)(now - radio_liveness.windowStart()), _radio->getRadioState(),
                         hard ? "hard" : "soft");
      const bool recovered = _radio->recoverRadio(hard);
      if (hard) radio_liveness.noteHardRecoveryResult(now, recovered);
    }
#if MESH_ENABLE_RX_DEGRADATION
#if MESH_OTA_GFSK_ENABLED && defined(ENABLE_OTA)
    if (_radio->isOtaGfskActive()) _radio->invalidateRxDegradation();
    else
#endif
    if (action == RadioRecoveryAction::NONE)
      checkRxDegradation(now, old_agc_serviced || primary_agc_serviced);
#endif
#endif
  }
#if MESH_ENABLE_TX_BEACONS
  if (checkBeaconRadioSend()) { releaseDroppedOutbound(); return; }
#endif
#if MESH_ENABLE_FOREIGN_RADIO
  if (!checkForeignRadioSend()) checkSend();
#else
  checkSend();
#endif
  releaseDroppedOutbound();
}

void Dispatcher::releaseDroppedOutbound() {
  Packet* dropped;
  while ((dropped = _mgr->getNextDroppedOutbound()) != NULL) {
    ++n_expired;
    _err_flags |= ERR_EVENT_PKT_EXPIRED;
    // A sibling on the other profile may already have gone on air. Preserve
    // shared duplicate history and retire only this packet's retry ownership.
    onSendFail(dropped);
    releasePacket(dropped);
  }
}

bool Dispatcher::tryParsePacket(Packet* pkt, const uint8_t* raw, int len) {
  if (pkt == NULL || raw == NULL || len < 2 || len > MAX_TRANS_UNIT) {
    MESH_DEBUG_PRINTLN("%s Dispatcher::checkRecv(): packet length invalid, len=%d", getLogDateTime(), len);
    return false;
  }

  int i = 0;
#if defined(MESH_W12_PRAM_EXPERIMENT) && MESH_W12_PRAM_EXPERIMENT
  pkt->w12_rx = {};
#endif

#if defined(MESH_ENABLE_LR2021_AUTO_XTRIM) && MESH_ENABLE_LR2021_AUTO_XTRIM
  pkt->lr2021_frequency = {};
#endif
  pkt->tx_cr = 0;
  pkt->flood_retry_policy = FLOOD_RETRY_POLICY_DEFAULT;
  pkt->radio_profile = pkt->radio_origin = _radio->receiveProfile();
  pkt->radio_bound = false;
  pkt->radio_local = false;
  pkt->tx_radio = RADIO_TX_AUTO;
  pkt->radio_reply = pkt->radio_reply_force = false;
  pkt->clearForwarding();
#if defined(WITH_UDP_BRIDGE)
  pkt->udp_bridge_ingress = false;
#endif
  pkt->radio_generation = pkt->radio_origin_generation = _radio->receiveProfileGeneration();
  pkt->header = raw[i++];
  if (pkt->getPayloadVer() > PAYLOAD_VER_1) {
    MESH_DEBUG_PRINTLN("%s Dispatcher::checkRecv(): unsupported packet version", getLogDateTime());
    return false;
  }

  if (pkt->hasTransportCodes()) {
    if (i + (int)sizeof(pkt->transport_codes) + 1 > len) {
      MESH_DEBUG_PRINTLN("%s Dispatcher::checkRecv(): incomplete transport header, len=%d", getLogDateTime(), len);
      return false;
    }
    memcpy(&pkt->transport_codes[0], &raw[i], 2); i += 2;
    memcpy(&pkt->transport_codes[1], &raw[i], 2); i += 2;
  } else {
    pkt->transport_codes[0] = pkt->transport_codes[1] = 0;
  }

  if (i >= len) {
    MESH_DEBUG_PRINTLN("%s Dispatcher::checkRecv(): missing path header, len=%d", getLogDateTime(), len);
    return false;
  }
  pkt->path_len = raw[i++];
  uint8_t path_mode = pkt->path_len >> 6;  // upper 2 bits (legacy firmware: 00)
  if (path_mode == 3) {   // Reserved for future
    MESH_DEBUG_PRINTLN("%s Dispatcher::checkRecv(): unsupported path mode: 3", getLogDateTime());
    return false;
  }

  uint8_t path_byte_len = (pkt->path_len & 63) * pkt->getPathHashSize();
  if (path_byte_len > MAX_PATH_SIZE || path_byte_len > len - i) {
    MESH_DEBUG_PRINTLN("%s Dispatcher::checkRecv(): partial or corrupt packet received, len=%d", getLogDateTime(), len);
    return false;
  }

  memcpy(pkt->path, &raw[i], path_byte_len); i += path_byte_len;

  pkt->payload_len = len - i;  // payload is remainder
  if (pkt->payload_len > sizeof(pkt->payload)) {
    MESH_DEBUG_PRINTLN("%s Dispatcher::checkRecv(): packet payload too big, payload_len=%d", getLogDateTime(), (uint32_t)pkt->payload_len);
    return false;
  }

  memcpy(pkt->payload, &raw[i], pkt->payload_len);

  return true;  // success
}

void Dispatcher::checkRecv() {
  if (!radioDirection::radioReceiveAllowed()) return;
  if (_radio->isCarrierWaveActive()) return;
  Packet* pkt;
  float score;
  float snr;
  float rssi;
  uint32_t air_time;
  {
    uint8_t raw[MAX_TRANS_UNIT+1];
    int len = _radio->recvRaw(raw, MAX_TRANS_UNIT);
    if (len > 0) {
#if defined(MESH_W12_PRAM_EXPERIMENT) && MESH_W12_PRAM_EXPERIMENT
      W12PramRxSnapshot pram_rx;
      _radio->getW12PramRxSnapshot(pram_rx); // freeze before any callback
#endif
#if defined(MESH_ENABLE_LR2021_AUTO_XTRIM) && MESH_ENABLE_LR2021_AUTO_XTRIM
      // Freeze the sample before any logging or bridge callbacks can run.
      lr2021::PacketFrequencyObservation packet_frequency;
      _radio->lastPacketFrequency(packet_frequency);
#endif
      // A successful driver read proves RX works even if application parsing
      // rejects the packet or the packet pool has no space. IRQs alone do not.
#ifdef RADIO_LIVENESS_SOFT_ONLY
      rx_watchdog_window_start = _ms->getMillis();
#else
      radio_liveness.noteReceive(_ms->getMillis());
#endif
      snr = _radio->getLastSNR();
      rssi = _radio->getLastRSSI();

      const uint8_t profile = _radio->receiveProfile();
      const auto* profiles = _radio->profiles();
      // A logical tuple may have been replaced while the physical modem was
      // completing RX. Never reinterpret old Ethernet/Meshtext bytes under
      // the new MeshCore tuple, even for raw logs or bridge hooks.
      if (profiles && (profile >= 2
          || _radio->receiveProfileGeneration() != profiles->generation[profile])) {
        _radio->onReceiveProcessed();
        return;
      }
#if MESH_ENABLE_RX_DEGRADATION
      // Before pool allocation, parsing or routing. Relay policy, duplicates
      // and congestion in the packet manager must not mimic lost sensitivity.
      if (auto* watchdog = _radio->rxDegradation()) watchdog->noteReceive(profile);
#endif
      // Protocol is selected by the receiving modem, never guessed from a
      // payload byte. No foreign bytes may leak into MeshCore raw sinks,
      // parsing, duplicate suppression, direct forwarding, or app counters.
      if (profiles && profile < 2
          && profiles->params(profile).protocol != RadioProfileProtocol::MeshCore) {
#if MESH_ENABLE_FOREIGN_RADIO
        if (profile == 1 && profiles->enabled()
            && supportsForeignRadioProtocol(profiles->params(profile).protocol)
            && _radio->receiveProfileGeneration() == profiles->generation[profile]) {
#if defined(MESH_W12_PRAM_SEQUENTIAL_LAB) && MESH_W12_PRAM_SEQUENTIAL_LAB
          rx_air_time += _radio->getReceivedAirtimeFor(profile, len, _radio->getProfileAirtime(profile, len));
#else
          rx_air_time += _radio->getProfileAirtime(profile, len);
#endif
          ++_radio->profiles()->rx_packets[profile];
#if MESH_ENABLE_HOST_KISS
          if (profiles->params(profile).protocol == RadioProfileProtocol::Kiss) {
            hostkiss::receive(raw, (size_t)len, profile, profiles->generation[profile], snr, rssi);
          } else
#endif
          onForeignRadioFrame(raw, (size_t)len, profile, profiles->generation[profile], snr, rssi);
        }
#endif
        _radio->onReceiveProcessed();
        return;
      }

#if MESH_ENABLE_OTA_KISS_DIRECT
      // Consume the reserved direct extension before Packet allocation and
      // before normal raw logs/bridges. Old firmware rejects its version.
      // Malformed/unsolicited frames never become routed MeshCore traffic.
      if (ota::ota_direct_wire_marker(raw, (size_t)len)) {
        if (profiles && profile < 2
            && onDirectOtaRadioFrame(raw, (size_t)len, profile,
                                    _radio->receiveProfileGeneration())) {
#if defined(MESH_W12_PRAM_SEQUENTIAL_LAB) && MESH_W12_PRAM_SEQUENTIAL_LAB
          rx_air_time += _radio->getReceivedAirtimeFor(profile, len, _radio->getProfileAirtime(profile, len));
#else
          rx_air_time += _radio->getProfileAirtime(profile, len);
#endif
          ++_radio->profiles()->rx_packets[profile];
          ++n_recv_direct;
        }
        _radio->onReceiveProcessed();
        return;
      }
#endif

      const int wire_len = len;
#if MESH_ENABLE_FHSS
      const bool tagged = profile == 0 && profiles && profiles->hoppingActive()
          && FrequencyHopping::dataMarker(raw[0]);
      if (tagged) {
        if (!_radio->profiles()->hopping.unwrapData(raw, len)) {
          _radio->onReceiveProcessed();
          return;
        }
        len -= FrequencyHopping::DataBytes;
      }
#endif
      // TRACE and CONTROL are direct-only.  Reject a flood framing before
      // raw hooks can expose it to USB logs, MQTT, ESP-NOW, or another bridge.
      // The header check is deliberate: it also holds when the packet pool is
      // exhausted, so an invalid frame never slips out through a raw sink.
      if (Packet::violatesRoutePolicy(raw[0])) {
        pkt = NULL;
      } else {
        logRxRaw(snr, rssi, raw, len);

        const bool keep_primary_reserve = profile == 1 && profiles && !profiles->secondaryOnly()
            && _mgr->getFreeCount() <= PRIMARY_RADIO_PACKET_RESERVE;
        pkt = keep_primary_reserve ? nullptr : _mgr->allocNew();
        if (pkt == NULL) {
          MESH_DEBUG_PRINTLN("%s Dispatcher::checkRecv(): no packet buffer available for profile %u",
                             getLogDateTime(), (unsigned)profile);
        } else {
          if (tryParsePacket(pkt, raw, len)
#if defined(MESH_W12_PRAM_EXPERIMENT) && MESH_W12_PRAM_EXPERIMENT
              && (!pram_rx.valid || (pram_rx.profile==pkt->radio_profile && pram_rx.generation==pkt->radio_generation))
#endif
          ) {
#if defined(MESH_W12_PRAM_EXPERIMENT) && MESH_W12_PRAM_EXPERIMENT
            if (pram_rx.valid) pkt->w12_rx=pram_rx;
#endif
#if defined(MESH_ENABLE_LR2021_AUTO_XTRIM) && MESH_ENABLE_LR2021_AUTO_XTRIM
            // This packet may remain in the delayed receive queue.
            pkt->lr2021_frequency = packet_frequency;
#endif
            last_meshcore_recv_millis = _ms->getMillis();
            if (auto* p = _radio->profiles()) ++p->rx_packets[pkt->radio_profile];
            pkt->_snr = snr * 4.0f;
            pkt->_rssi = (int16_t)rssi;
            score = _radio->packetScore(snr, wire_len);
#if defined(MESH_W12_PRAM_SEQUENTIAL_LAB) && MESH_W12_PRAM_SEQUENTIAL_LAB
            air_time = _radio->getReceivedAirtimeFor(profile, wire_len, _radio->getEstAirtimeFor(wire_len));
#else
            air_time = _radio->getEstAirtimeFor(wire_len);
#endif
            rx_air_time += air_time;
#if MESH_ENABLE_FHSS
            if (profile == 0 && profiles && profiles->hoppingActive()) {
              auto& hop = _radio->profiles()->hopping;
              if (pkt->getPayloadType() == PAYLOAD_TYPE_CONTROL &&
                  FrequencyHopping::isSync(pkt->payload, pkt->payload_len)) {
                // Requests have no phase. Never pass them to passive acquisition,
                // discovery handlers, bridges or the forwarding queue.
                if (pkt->getRouteType() == ROUTE_TYPE_DIRECT && !pkt->path_len)
                  hop.receiveControl(pkt->payload, pkt->payload_len, last_meshcore_recv_millis);
                releasePacket(pkt);
                pkt = nullptr;
              } else if (hop.consumeSyncReception()) {
                // Keep the origin across delayed delivery and relay retries.
                // Ordinary fixed-network packets never reset the FHSS timer.
                if (pkt->getPayloadType() == PAYLOAD_TYPE_GRP_TXT ||
                    pkt->getPayloadType() == PAYLOAD_TYPE_GRP_DATA) {
                  pkt->tx_radio = RADIO_TX_FHSS_SYNC;
                } else {
                  releasePacket(pkt);
                  pkt = nullptr;
                }
              } else if (tagged) hop.acceptTaggedData(last_meshcore_recv_millis);
              else hop.untaggedData();
            }
#endif
          } else {
            _mgr->free(pkt);  // put back into pool
            pkt = NULL;
          }
        }
      }
    } else {
      pkt = NULL;
    }
  }
  if (pkt) {
    pkt->received_in_sink_scope = pkt->hasBlackHoleScope();
    #if MESH_PACKET_LOGGING && !MESH_PACKET_LOGGING_COMPACT
    if (isUsbPacketLoggingAllowed()) {
      logPacketLine("RX", pkt, pkt->getRawLength(), true, score, air_time);
    }
    #endif
    logRx(pkt, pkt->getRawLength(), score);   // hook for custom logging

    if (pkt->isRouteFlood()) {
      n_recv_flood++;

      int _delay = calcRxDelayForPacket(pkt, score, air_time);
      if (_delay < 50) {
        MESH_DEBUG_PRINTLN("%s Dispatcher::checkRecv(), score delay below threshold (%d)", getLogDateTime(), _delay);
        processRecvPacket(pkt);   // is below the score delay threshold, so process immediately
      } else {
        MESH_DEBUG_PRINTLN("%s Dispatcher::checkRecv(), score delay is: %d millis", getLogDateTime(), _delay);
        if (_delay > MAX_RX_DELAY_MILLIS) {
          _delay = MAX_RX_DELAY_MILLIS;
        }
        _mgr->queueInbound(pkt, futureMillis(_delay)); // add to delayed inbound queue
      }
    } else {
      n_recv_direct++;
      processRecvPacket(pkt);
    }
  }
  _radio->onReceiveProcessed();
}

void Dispatcher::processRecvPacket(Packet* pkt) {
  // Bridge admissions are marked forwarded before they enter this queue.
  // Retire RF receptions delayed before a switch to TX-only/off.
  if (!radioDirection::radioReceiveAllowed() && !pkt->forwarded) {
    releasePacket(pkt);
    return;
  }
  const auto* profiles = _radio->profiles();
  if (profiles && (pkt->radio_profile > 1
      || (pkt->radio_profile == 1 && !profiles->enabled())
      || profiles->params(pkt->radio_profile).protocol != RadioProfileProtocol::MeshCore
      || pkt->radio_generation != profiles->generation[pkt->radio_profile])) {
    releasePacket(pkt);
    return;
  }
#if MESH_ENABLE_FLOOD_RETURN_FILTER
  // Inspect the original air scope before role policies can rewrite it. A
  // rejected variant must not cancel a retry or enter exact duplicate history.
  if (!pkt->forwarded && pkt->isRouteFlood() && shouldSuppressFloodReturn(pkt)) {
    ++n_corrupt_flood_returns;
    releasePacket(pkt);
    return;
  }
#endif
  const uint8_t previous_profile = receive_context_profile;
  const uint32_t previous_generation = receive_context_generation;
  const bool previous_active = receive_context_active;
  receive_context_profile = pkt->radio_profile;
  receive_context_generation = pkt->radio_generation;
  receive_context_active = true;
  DispatcherAction action = onRecvPacket(pkt);
  receive_context_profile = previous_profile;
  receive_context_generation = previous_generation;
  receive_context_active = previous_active;
  if (action == ACTION_RELEASE) {
    _mgr->free(pkt);
  } else if (action == ACTION_MANUAL_HOLD) {
    // sub-class is wanting to manually hold Packet instance, and call releasePacket() at appropriate time
  } else {   // ACTION_RETRANSMIT*
#if !defined(COMPANION_RADIO_FULL) && !MESH_ROLE_COMPANION
    const uint8_t ingress_profile = pkt->radio_profile;
#endif
    pkt->forwarded = true;
    uint8_t priority = (action >> 24) - 1;
    uint32_t _delay = action & 0xFFFFFF;

    if (!queueOutboundPacket(pkt, priority, _delay)) {
      onSendFail(pkt);
      releasePacket(pkt);
    } else {
#if !defined(COMPANION_RADIO_FULL) && !MESH_ROLE_COMPANION
      onForwardPacketQueued(pkt, ingress_profile);
#endif
      if (pkt->isRouteDirect() && pkt->getPayloadType() == PAYLOAD_TYPE_TRACE) {
        onTracePacketQueuedForSend(pkt);
      }
    }
  }
}

Dispatcher::ChannelAdmission Dispatcher::checkTransmitChannel(Packet* packet, uint32_t& retry_delay) {
#if MESH_OTA_GFSK_ENABLED && defined(ENABLE_OTA)
  if (packet && !_radio->hasTransmitAirtime(packet->radio_profile, packet->getRawLength(), packet->tx_cr)) {
    retry_delay = 1000;
    return ChannelAdmission::Wait;
  }
#endif
  const bool optional_retry = packet && usePassiveChannelCheck(packet);
  uint32_t& busy_since = packet ? packet->channel_busy_since : untracked_channel_busy_since;
  auto& waiting = packet ? packet->channel_busy_waiting : untracked_channel_busy_waiting;
  const auto waitWhileBusy = [&]() {
    const uint32_t now = _ms->getMillis();
    // A driver retry owns its packet outside the queue, but remains one of
    // the packets waiting for the channel's bounded busy allowance.
    const int ready_count = _mgr->getOutboundCount(now) + (packet && outbound == packet ? 1 : 0);
    if (waiting != Packet::ChannelBusy) {
      busy_since = now;
      waiting = Packet::ChannelBusy;
    }
    const uint32_t maximum = scaleCADDelayForQueue(
        getCADFailMaxDuration(), ready_count, MIN_CAD_FAIL_MAX_DURATION_MS);
    // A full queue can shorten the CAD ceiling below one packet's airtime.
    // Keep the original deadline so plain interference still times out.
    if (radioDirection::mode() == radioDirection::Mode::Tx || now - busy_since <= maximum
        || (!optional_retry && _radio->hasProtectedReceive())) {
      retry_delay = scaleCADDelayForQueue(
          getCADFailRetryDelay(), ready_count, MIN_CAD_FAIL_RETRY_DELAY_MS);
      return true;
    }
    return false;
  };

  if (optional_retry) {
    if (!_radio->isReceivingPassive(getRetryInterferenceMargin())) {
      waiting = Packet::ChannelClear;
      return ChannelAdmission::Ready;
    }
    // After the passive echo window expires, keep checking for an echo,
    // but do not restart that window if the final active scan ran long.
    if (waiting != Packet::ChannelSlowCad && waitWhileBusy()) return ChannelAdmission::WaitPassive;
  }

#if MESH_ENABLE_FHSS
  const uint32_t scan_start = _ms->getMillis();
#endif
  const bool busy = _radio->isTransmitChannelBusy();
#if MESH_ENABLE_FHSS
  // A data CAD that spans the entire TX window can never authorize TX.
  // Short checks started late in a slot break the overrun streak.
  // Sync requests and replies use a separate, wider timing window.
  const uint32_t scan_end = _ms->getMillis();
  if (scan_end - scan_start >= FrequencyHopping::TxClose
      && getCADEnabled() && _radio->profiles() && _radio->profiles()->hoppingActive()
      && _radio->profiles()->hopping.canStart(scan_start, true)
      && !(busy && _radio->hasProtectedReceive())) {
    if (waiting != Packet::ChannelSlowCad) {
      busy_since = scan_start;
      waiting = Packet::ChannelSlowCad;
    } else if (scan_end - busy_since >= getCADFailMaxDuration()) {
      waiting = Packet::ChannelClear;
      _err_flags |= ERR_EVENT_CAD_TIMEOUT;
      return ChannelAdmission::DropSlowCad;
    }
    retry_delay = 0;
    return ChannelAdmission::Wait;
  }
#endif
  if (busy) {
    // An optional retry can be dropped on a busy final scan. An original
    // ACK keeps the normal recovery path if the radio reports stuck CAD.
    if (optional_retry) {
      waiting = Packet::ChannelClear;
      return ChannelAdmission::DropRetry;
    }
    if (waitWhileBusy()) return ChannelAdmission::Wait;
    _err_flags |= ERR_EVENT_CAD_TIMEOUT;
    MESH_DEBUG_PRINTLN("%s Dispatcher: CAD busy max duration reached!", getLogDateTime());
  }
  waiting = Packet::ChannelClear;
  return ChannelAdmission::Ready;
}

#if MESH_OTA_PACKET_PACING
void Dispatcher::noteOtaTransmit(uint8_t profile, uint32_t generation,
                                uint32_t airtime, uint32_t now) {
  if (profile >= 2) return;
  auto& timing = ota_tx_timing[profile];
  timing.finished_at = now;
  timing.airtime = airtime;
  timing.generation = generation;
}

uint32_t Dispatcher::otaQuietRemaining(uint8_t profile, uint32_t generation,
                                       uint32_t now, bool direct) {
  if (profile >= 2) return 0;
  auto& timing = ota_tx_timing[profile];
  if (timing.generation != generation) {
    timing = {};
    return 0;
  }
  if (!timing.airtime) return 0;
  float speed = getOtaPacketSpeedFactor(profile, generation);
#if MESH_ENABLE_OTA_KISS_DIRECT && MESH_OTA_GFSK_ENABLED && defined(ENABLE_OTA)
  const auto* gfsk = direct ? _radio->activeOtaGfskSpeed() : nullptr;
  if (gfsk && gfsk->bitRate == 300000) {
    // Keep loss-responsive spacing on the fast direct link with a smaller
    // penalty, while the user's configured speed remains an upper bound.
    const float adjusted = 0.5f + 0.5f * speed;
    const float configured = getOtaSpeedFactor();
    speed = configured < adjusted ? configured : adjusted;
  }
#else
  (void)direct;
#endif
  const uint32_t gap = ota::packetQuietTime(timing.airtime, speed);
  const uint32_t elapsed = now - timing.finished_at;
  if (elapsed < gap) return gap - elapsed;
  timing.airtime = 0;
  return 0;
}
#endif

#if MESH_ENABLE_FHSS
// Build only when due. An unsynchronised data queue cannot block the request,
// and a delayed ordinary retry must never transmit an expired time response.
void Dispatcher::sendHoppingControl(RadioProfiles& profiles) {
  auto& hop = profiles.hopping;
  if (!millisHasNowPassed(next_tx_time) || !radioDirection::radioTransmitAllowed()
      || !profiles.canTransmit(0, false) || !_mgr->getFreeCount()) return;
  const uint32_t airtime = validRadioAirtime(_radio->getProfileAirtime(0, 2 + hop.controlSize()));
  if (!airtime) return;
  updateTxBudget();
  if (txBudgetDelay(airtime / MIN_TX_BUDGET_AIRTIME_DIV)
      || _radio->prepareTransmitProfile(0, false) != RadioParamApplyResult::APPLIED) return;
  Packet* packet = obtainNewPacket();
  if (!packet) return;
  packet->header = ROUTE_TYPE_DIRECT | (PAYLOAD_TYPE_CONTROL << PH_TYPE_SHIFT);
  packet->radio_bound = true;
  packet->radio_generation = packet->radio_origin_generation = profiles.generation[0];
  packet->payload_len = hop.writeControl(packet->payload, _ms->getMillis());
  uint32_t delay = 0;
  if (!packet->payload_len || !allowPacketTransmit(packet)
      || checkTransmitChannel(packet, delay) != ChannelAdmission::Ready) {
    releasePacket(packet);
    hop.deferControl(_ms->getMillis(), delay);
    return;
  }
  // Stamp after CAD, which can consume a significant part of a slot.
  const uint32_t now = _ms->getMillis();
  packet->payload_len = hop.writeControl(packet->payload, now);
  if (!packet->payload_len) { releasePacket(packet); return; }
#if defined(MESH_ESPNOW_TXSYNC_LAB)
  if (!bridge::permitEspNowTx(now, airtime) || !bridge::acquireEspNowTx(now, airtime)) {
    releasePacket(packet);
    return;
  }
#endif
  outbound = packet;
  outbound_radio_retry_pending = false;
  outbound_radio_retry_used = true;
  outbound_cancellation = OutboundCancellation::None;
  hop.sendingControl(true);
  const bool started = startOutboundTransmit();
  hop.sendingControl(false);
  if (started) hop.controlSent(now, airtime);
  else {
    hop.deferControl(now, getCADFailRetryDelay());
    failOutboundTransmit();
  }
}
#endif

void Dispatcher::checkSend() {
  if (_radio->isCarrierWaveActive()) return;
  // Keep queued packets intact while recovering a failed per-packet CR
  // override. RX processing and ordinary watchdogs continue in loop().
  if (!restoreOutboundTxOverrides()) return;
  const uint32_t now = _ms->getMillis();
#if MESH_ENABLE_FHSS
  if (auto* profiles = _radio->profiles()) {
    if (profiles->hopping.controlDue(now)) {
      sendHoppingControl(*profiles);
      return;
    }
  }
#endif
  uint32_t next_outbound;
  if (_mgr->getNextOutboundTime(now, next_outbound)) {
    if ((int32_t)(next_outbound - now) > 0) {
      untracked_channel_busy_waiting = Packet::ChannelClear;
      return;
    }
  } else if (_mgr->getOutboundCount(now) == 0) {
    // Compatibility fallback for custom PacketManager implementations that do
    // not provide the optional O(1) deadline query.
    untracked_channel_busy_waiting = Packet::ChannelClear;
    return;
  }
  
  // Reschedule in place to preserve priorities, FIFO order, retry state
  // and expiry. Inspect each entry at most once at this selection time.
  Packet* pending = _mgr->peekNextOutbound(now);
  int candidates = _mgr->getOutboundTotal();
#if MESH_ENABLE_FHSS
  bool mixed_queue = false;
  uint32_t hop_airtime = 0;
#endif
  for (;;) {
    // Recheck every candidate, including one exposed by a deferral.
    if (pending && (!isPacketRadioCurrent(pending)
#if defined(MESH_W12_PRAM_SEQ_TX_LAB) && MESH_W12_PRAM_SEQ_TX_LAB
        || (pending->w12_pre_tx_deadline && int32_t(now - pending->w12_pre_tx_deadline) >= 0)
#endif
        )) {
      outbound = _mgr->getNextOutbound(now);
      failOutboundTransmit();
      return;
    }
#if MESH_ENABLE_FHSS
    // A queued group waiting for sync must not hide a ready data send,
    // or vice versa. Keep ordinary queue deadlines, including during scan.
    auto* profiles = _radio->profiles();
    const bool sync_group = isSyncChat(pending);
    if (SyncChats && pending && profiles && profiles->hoppingActive() && candidates > 1
        && !profiles->hopping.canStart(now, getCADEnabled(), sync_group)
        && profiles->hopping.canStart(now, getCADEnabled(), !sync_group)) {
      if (!mixed_queue) {
        if (_mgr->getOutboundCount(now) < 2) return;
        for (int i = 0; i < _mgr->getOutboundTotal(); ++i) {
          const auto* other = _mgr->getOutboundByIdx(i);
          if (other && isSyncChat(other) != sync_group) {
            mixed_queue = true;
            break;
          }
        }
        if (!mixed_queue) return;
      }
      if (!_mgr->deferOutbound(pending, now + 1)) return;
      --candidates;
      pending = _mgr->peekNextOutbound(now);
      if (!pending) return;
      continue;
    }
#endif
    if (pending && pending->getPayloadType() == PAYLOAD_TYPE_OTA) {
      const uint32_t remaining = otaQuietRemaining(pending->radio_profile,
          pending->radio_generation, now);
      if (remaining) {
        // Recheck live speed changes within 100 ms. Only OTA quiet time
        // pauses the packet's queue expiry.
        if (candidates-- <= 0 || !_mgr->deferOutboundForPacing(pending, now,
            now + (remaining > 100 ? 100 : remaining))) return;
        pending = _mgr->peekNextOutbound(now);
        if (!pending) return;
        continue;
      }
    }
    if (!millisHasNowPassed(next_tx_time)) return;
#if MESH_ENABLE_FHSS
    if (profiles) {
      auto& hop = profiles->hopping;
      if (hop.needsStart()) hop.requestStart(now, getCADFailRetryDelay());
      if (!hop.canStart(now, getCADEnabled(), sync_group)) return;
      if (pending && !sync_group && (hop.limited() || hop.inBurst() || hop.strictData())) {
        const int len = pending->getRawLength();
        const int wire = FrequencyHopping::wireSize(len);
        hop_airtime = validRadioAirtime(_radio->getProfileAirtime(0, wire));
        // Never shorten a packet to squeeze it into a burst. A jumbo can
        // request a full allowance on its own next hop. Drop impossible
        // frames once instead of deferring them at every slot boundary.
        if (hop.strictData() && !hop.inBurst() && hop_airtime > FrequencyHopping::SlotMs) {
          hop_airtime = hop.dataPreamble(wire) ? FrequencyHopping::SlotMs : 0;
        }
        if (!hop_airtime) {
          outbound = _mgr->getNextOutbound(now);
          failOutboundTransmit();
          return;
        }
        // A long frame or one without room for a tag needs a fresh slot.
        // Look past it now, before the short follow-up window closes.
        if ((hop.inBurst() && wire == len) ||
            !hop.canStart(now, getCADEnabled(), false, hop_airtime) ||
            !hop.permitsAirtime(now, hop_airtime)) {
          if (candidates-- <= 0 || !_mgr->deferOutbound(pending, hop.nextBoundary())) return;
          pending = _mgr->peekNextOutbound(now);
          if (!pending) return;
          continue;
        }
      }
    }
#endif
    break;
  }
  updateTxBudget();

  uint32_t est_airtime = validRadioAirtime(pending && _radio->profiles()
      ? _radio->getProfileAirtime(pending->radio_profile, MAX_TRANS_UNIT)
      : _radio->getEstAirtimeFor(MAX_TRANS_UNIT));
  if (!est_airtime && pending) {
    est_airtime = validRadioAirtime(_radio->getProfileAirtime(
        pending->radio_profile, pending->getRawLength(), pending->tx_cr));
  }
  const uint32_t required_ms = est_airtime / MIN_TX_BUDGET_AIRTIME_DIV;
  const uint32_t budget_delay = txBudgetDelay(required_ms);
  if (budget_delay) {
    // Credit one attainable refill per admission. Under contention, repeated
    // yields to other packets must not postpone expiry indefinitely.
    const bool attainable = required_ms * (1.0f + getAirtimeBudgetFactor()) <= getDutyCycleWindowMs();
    if (pending && !pending->waited_tx_budget && attainable) {
      pending->tx_queue_deadline += budget_delay;
      pending->waited_tx_budget = true;
    }
    if (!pending || !isDualRadioActive()) {
      next_tx_time = now + budget_delay;
      return;
    }
    // Yield once to affordable traffic. If a continuous stream spends that
    // credit, let the older entry keep its queue priority on its next turn.
    // A frame larger than the entire budget can never claim that priority.
    const uint32_t recheck = budget_delay > 1000 ? 1000 : budget_delay;
    if ((!pending->yielded_tx_budget || !attainable)
        && _mgr->deferOutbound(pending, now + recheck)) {
      pending->yielded_tx_budget = true;
      return;
    }
    // Recheck priority, expiry and settings while the credit accumulates.
    next_tx_time = now + (recheck > 100 ? 100 : recheck);
    return;
  }

#if defined(MESH_ESPNOW_TXSYNC_LAB)
  if (!pending) return;
  const uint32_t sync_airtime = getTransmitAirtime(pending);
  if (allowPacketTransmit(pending) &&
      !bridge::permitEspNowTx(_ms->getMillis(), sync_airtime)) return;
#endif
  // Waiting for airtime credit must leave the receive scanner free to run.
  // Only retune once this queue entry is actually eligible to transmit.
  if (pending && _radio->profiles()) {
    const auto prepared = _radio->prepareTransmitProfile(pending->radio_profile,
        pending->radio_reply && pending->radio_reply_force);
    if (prepared == RadioParamApplyResult::BUSY) {
#if defined(MESH_ESPNOW_TXSYNC_LAB)
      bridge::yieldEspNowTx(_ms->getMillis());
#endif
#if defined(MESH_W12_PRAM_SEQ_TX_LAB) && MESH_W12_PRAM_SEQ_TX_LAB
      // Packet is still queued, so reschedule in place and preserve metadata.
      if (!pending->w12_pre_tx_deadline) {
        pending->w12_pre_tx_deadline=now+30000U;
        if (!pending->w12_pre_tx_deadline) pending->w12_pre_tx_deadline=1;
        lab_has_blocked_packets=true;
      }
      uint32_t retry_at=now+200U;
      if (int32_t(retry_at-pending->w12_pre_tx_deadline)>0) retry_at=pending->w12_pre_tx_deadline;
      if (!_mgr->deferOutbound(pending,retry_at)) next_tx_time=retry_at;
#endif
      return;
    }
    if (prepared == RadioParamApplyResult::FAILED) {
#if defined(MESH_ESPNOW_TXSYNC_LAB)
      bridge::yieldEspNowTx(_ms->getMillis());
#endif
      outbound = _mgr->getNextOutbound(now);
      failOutboundTransmit();
      return;
    }
  }

  uint32_t retry_delay;
  const auto channel = checkTransmitChannel(pending, retry_delay);
#if MESH_ENABLE_FHSS
  // A single missed boundary keeps the packet queued. A terminal failure
  // needs no TX window, but must still recheck ownership below.
  if (channel != ChannelAdmission::DropSlowCad && _radio->profiles()
      && !_radio->profiles()->hopping.canStart(_ms->getMillis(), false,
           isSyncChat(pending), hop_airtime)) return;
#endif
  if (channel == ChannelAdmission::Wait || channel == ChannelAdmission::WaitPassive) {
#if defined(MESH_ESPNOW_TXSYNC_LAB)
    bridge::yieldEspNowTx(_ms->getMillis());
#endif
    // The retry's passive RSSI threshold can veto an otherwise clear channel.
    // Keep its original busy deadline and let new traffic run its own check.
    const bool per_packet = channel == ChannelAdmission::WaitPassive || isDualRadioActive();
    const uint32_t retry_at = futureMillis(retry_delay);
    if (!per_packet || !pending || !_mgr->deferOutbound(pending, retry_at)) {
      next_tx_time = retry_at;
    }
    return;
  }

  // Retuning and CAD can advance the clock. Keep the selection timestamp so
  // a newly due higher-priority packet cannot skip its own profile, airtime,
  // and OTA pacing checks. A manager may also expire/reorder work on peek.
  if (pending && _mgr->peekNextOutbound(now) != pending) {
#if defined(MESH_ESPNOW_TXSYNC_LAB)
    bridge::yieldEspNowTx(_ms->getMillis());
#endif
    return;
  }
  if (channel == ChannelAdmission::DropRetry || channel == ChannelAdmission::DropSlowCad) {
#if defined(MESH_ESPNOW_TXSYNC_LAB)
    bridge::yieldEspNowTx(_ms->getMillis());
#endif
    Packet* dropped = _mgr->getNextOutbound(now);
    if (dropped) {
      onSendFail(dropped);
      releasePacket(dropped);
    }
    return;
  }
#if defined(MESH_ESPNOW_TXSYNC_LAB)
  if (allowPacketTransmit(pending) &&
      !bridge::acquireEspNowTx(_ms->getMillis(), sync_airtime)) return;
#endif
#if defined(MESH_W12_PRAM_SEQ_TX_LAB) && MESH_W12_PRAM_SEQ_TX_LAB
  // Never remove a packet unless its exact priority and age can be restored.
  if (!_mgr->supportsOutboundReservation()) { next_tx_time=futureMillis(250); return; }
  if (!_mgr->reserveNextOutbound(now,lab_outbound_reservation)) return;
  outbound=lab_outbound_reservation.packet;
  if (pending && outbound!=pending) {
    if (!_mgr->deferReservedOutbound(lab_outbound_reservation,lab_outbound_reservation.scheduled_for)) {
      failOutboundTransmit();
    } else outbound=nullptr;
    return;
  }
#else
  outbound = _mgr->getNextOutbound(now);
#endif
  if (outbound) {
    outbound_radio_retry_pending = false;
#if defined(MESH_W12_PRAM_SEQ_TX_LAB) && MESH_W12_PRAM_SEQ_TX_LAB
    outbound_radio_retry_used = outbound->w12_post_tx_retry_used;
#else
    outbound_radio_retry_used = false;
#endif
    outbound_cancellation = OutboundCancellation::None;

    if (!allowPacketTransmit(outbound)) {
      MESH_DEBUG_PRINTLN("%s Dispatcher::checkSend(): packet no longer allowed, type=%u", getLogDateTime(),
                         (uint32_t)outbound->getPayloadType());
      failOutboundTransmit();
      return;
    }

    if (outbound->getRawLength() > MAX_TRANS_UNIT) {
      MESH_DEBUG_PRINTLN("%s Dispatcher::checkSend(): FATAL: Invalid packet queued... too long, len=%d",
                         getLogDateTime(), outbound->getRawLength());
      failOutboundTransmit();
      return;
    }

    if (!startOutboundTransmit()) {
#if defined(MESH_W12_PRAM_SEQ_TX_LAB) && MESH_W12_PRAM_SEQ_TX_LAB
      const auto block=lab_last_start_block;
      if (block!=PreTransmitBlock::None) {
        if (deferLabPreTransmit()) return;
        failOutboundTransmit();
        return;
      }
#endif
      // RadioLib performs its radio-specific cleanup (including LR1110 hard
      // recovery for a stuck BUSY command) before returning false. Retain the
      // packet and let the firmware make one fresh start without app help.
      if (scheduleOutboundRadioRetry()) return;
      failOutboundTransmit();
    }
  }
}

Packet* Dispatcher::obtainNewPacket() {
  auto pkt = _mgr->allocNew();  // TODO: zero out all fields
  if (pkt == NULL) {
    _err_flags |= ERR_EVENT_FULL;
  } else {
#if defined(MESH_W12_PRAM_EXPERIMENT) && MESH_W12_PRAM_EXPERIMENT
    pkt->w12_rx = {};
#endif
#if MESH_ENABLE_LR2021_AUTO_XTRIM
    pkt->lr2021_frequency = {};
#endif
    pkt->payload_len = pkt->path_len = 0;
    pkt->_rssi = 0;
    pkt->_snr = 0;
    pkt->tx_cr = 0;
    pkt->flood_retry_policy = FLOOD_RETRY_POLICY_DEFAULT;
#if defined(MESH_W12_PRAM_SEQ_TX_LAB) && MESH_W12_PRAM_SEQ_TX_LAB
    pkt->w12_pre_tx_deadline=0; pkt->w12_post_tx_retry_used=false;
#endif
    pkt->radio_profile = pkt->radio_origin = receive_context_active ? receive_context_profile : 0;
    pkt->radio_generation = pkt->radio_origin_generation = receive_context_active ? receive_context_generation : 0;
    pkt->radio_bound = false;
    pkt->radio_local = !receive_context_active;
    pkt->tx_radio = RADIO_TX_AUTO;
    // RX context preserves the response's origin, but only authenticated
    // admin CLI handlers may opt into the independent tx.reply override.
    pkt->radio_reply = false;
    pkt->radio_reply_force = false;
    pkt->clearForwarding();
    pkt->received_in_sink_scope = false;
#if defined(WITH_UDP_BRIDGE)
    pkt->udp_bridge_ingress = false;
#endif
  }
  return pkt;
}

void Dispatcher::releasePacket(Packet* packet) {
  _mgr->free(packet);
}

bool Dispatcher::queueTransmitCandidate(Packet* packet, uint8_t priority, uint32_t scheduled_for) {
#if MESH_ENABLE_FHSS
  // While acquiring, normal traffic cannot drain until the control exchange
  // runs. Keep one buffer available for receiving or sending it.
  if (_radio->profiles() && _radio->profiles()->hoppingActive() && !_mgr->getFreeCount()) return false;
#endif
  if (mesh::RadioProfiles::SupportsSecondary && (packet->radio_profile == 1 || packet->radio_origin == 1)
      && _mgr->getFreeCount() < PRIMARY_RADIO_PACKET_RESERVE) {
    const auto* profiles = _radio->profiles();
    if (profiles && !profiles->secondaryOnly()) {
      // A command already accepted on Radio2 can need a reply on Radio1.
      // Give that authenticated reply the same reserve as a primary command.
      if (!(profiles->infrastructure_replies && packet->radio_reply && packet->radio_profile == 0))
        return false;
    }
  }
  packet->yielded_tx_budget = false;
  packet->channel_busy_waiting = Packet::ChannelClear;
#if defined(MESH_W12_PRAM_SEQ_TX_LAB) && MESH_W12_PRAM_SEQ_TX_LAB
  packet->w12_pre_tx_deadline=0; packet->w12_post_tx_retry_used=false;
#endif
  return _mgr->queueOutbound(packet, priority, scheduled_for);
}

bool Dispatcher::queueOutboundPacket(Packet* packet, uint8_t priority, uint32_t delay_millis) {
  if (!radioDirection::radioTransmitAllowed()) return false;
  if (packet->violatesRoutePolicy()) {
    return false;
  }
  if (!radio_available) {
    MESH_DEBUG_PRINTLN("%s Dispatcher::sendPacket(): radio unavailable", getLogDateTime());
    return false;
  }
  if (!Packet::isValidPathLen(packet->path_len) || packet->payload_len > MAX_PACKET_PAYLOAD) {
    MESH_DEBUG_PRINTLN("%s Dispatcher::sendPacket(): ERROR: invalid packet... path_len=%d, payload_len=%d", getLogDateTime(), (uint32_t) packet->path_len, (uint32_t) packet->payload_len);
    return false;
  }
  auto* profiles = _radio->profiles();
  if (packet->radio_profile > 1) return false;
  if (profiles == nullptr) {
    if (packet->tx_radio != RADIO_TX_AUTO
        && !(explicitRadioTxMask(packet->tx_radio, false) & 1)) return false;
    return queueTransmitCandidate(packet, priority, futureMillis(delay_millis));
  }
  if (packet->radio_bound) {
    if (!isPacketRadioCurrent(packet)) return false;
    if (profiles && packet->radio_profile != packet->radio_origin
        && !allowRadioProfileCross(packet)) return false;
    return queueTransmitCandidate(packet, priority, futureMillis(delay_millis));
  }
  if (!packet->radio_local && packet->radio_generation
      && packet->radio_generation != profiles->generation[packet->radio_profile]) return false;
  if (packet->radio_reply && packet->tx_radio == RADIO_TX_AUTO) {
    packet->tx_radio = profiles->adminReplyTxPolicy(packet->radio_profile, packet->radio_local);
    packet->radio_reply_force = profiles->reply_force;
  }
  // Single-profile builds never allocate a cross-profile copy or acquire
  // secondary OTA ownership. Preserve the normal mask and generation checks.
  if (!mesh::RadioProfiles::SupportsSecondary) {
    if (packet->radio_profile || !(getTransmitProfileMask(packet) & 1)) return false;
    packet->radio_origin = 0;
    packet->radio_generation = packet->radio_origin_generation = profiles->generation[0];
    packet->radio_bound = true;
    return queueTransmitCandidate(packet, priority, futureMillis(delay_millis));
  }
  // Locally generated OTA traffic uses the temporary update profile. Replies
  // created while processing RX inherit that request's profile instead.
  // Keep that origin in RX-only mode too: isolation must drop a disallowed
  // transmission instead of silently sending it on the normal channel.
  if (packet->tx_radio == RADIO_TX_AUTO && packet->radio_local && packet->getPayloadType() == PAYLOAD_TYPE_OTA
      && profiles->secondary_temporary && !profiles->primary_temporary) {
    packet->radio_profile = 1;
  }
  const uint8_t origin = packet->radio_profile;
  uint8_t mask = getTransmitProfileMask(packet);
  const uint8_t cross_mask = (uint8_t)(1U << (origin ^ 1));
  if ((mask & cross_mask) && !allowRadioProfileCross(packet)) {
    mask &= (uint8_t)~cross_mask;
  }
  if (!mask) return false;
  packet->radio_origin = origin;
  packet->radio_origin_generation = profiles->generation[origin];
  if (!(mask & (1U << origin))) {
    onSendFail(packet);  // retire any retry reserved on the RX-only profile
    packet->radio_profile ^= 1;
  }
  packet->radio_generation = profiles->generation[packet->radio_profile];
  packet->radio_bound = true;
  const uint32_t scheduled_for = futureMillis(delay_millis);
  if (!queueTransmitCandidate(packet, priority, scheduled_for)) {
    // BOTH normally queues the ingress profile first. If Radio2 admission fails,
    // keep the permitted primary reply even when only the reserve is available.
    if (mask != 3 || origin != 1 || !profiles->infrastructure_replies || !packet->radio_reply)
      return false;
    onSendFail(packet);
    packet->radio_profile = 0;
    packet->radio_generation = profiles->generation[0];
    if (!queueTransmitCandidate(packet, priority, scheduled_for)) return false;
    mask = 1;
  }
  if (packet->radio_profile != origin) onRadioProfileCopyQueued(packet, nullptr, priority);
  const uint8_t other = packet->radio_profile ^ 1;
  if (mask & (1U << other)) {
    Packet* copy = obtainNewPacket();
    if (copy) {
      *copy = *packet;
      copy->radio_profile = other;
      copy->radio_generation = profiles->generation[other];
      if (queueTransmitCandidate(copy, priority, futureMillis(delay_millis))) {
        onRadioProfileCopyQueued(copy, packet, priority);
        onTracePacketQueuedForSend(copy);
      } else {
        onSendFail(copy);
        releasePacket(copy);
      }
    }
  }
  return true;
}

uint8_t Dispatcher::getTransmitProfileMask(const Packet* packet) const {
  if (!radioDirection::radioTransmitAllowed()) return 0;
  const auto* profiles = _radio->profiles();
  if (!profiles) return packet->tx_radio == RADIO_TX_AUTO ? 1 : explicitRadioTxMask(packet->tx_radio, false);
  if (packet->radio_profile > 1) return 0;
#if MESH_ENABLE_FHSS
  if (packet->tx_radio == RADIO_TX_FHSS_SYNC) {
    if (!SyncChats) return 0;
    const bool group = packet->getPayloadType() == PAYLOAD_TYPE_GRP_TXT ||
                       packet->getPayloadType() == PAYLOAD_TYPE_GRP_DATA;
    return group && profiles->hoppingActive() && packet->radio_profile == 0
        && profiles->primary.protocol == RadioProfileProtocol::MeshCore ? 1 : 0;
  }
#endif
  const bool reply = packet->radio_reply && !packet->radio_bound && packet->tx_radio == RADIO_TX_AUTO;
  const uint8_t policy = reply
      ? profiles->adminReplyTxPolicy(packet->radio_profile, packet->radio_local) : packet->tx_radio;
  if (!mesh::RadioProfiles::SupportsSecondary)
    return !packet->radio_profile && profiles->primary.protocol == RadioProfileProtocol::MeshCore
        && (policy == RADIO_TX_AUTO || (explicitRadioTxMask(policy, false) & 1)) ? 1 : 0;
  const bool force = packet->radio_reply && (reply ? profiles->reply_force : packet->radio_reply_force);
  uint8_t origin = packet->radio_profile;
  if (policy == RADIO_TX_AUTO && packet->radio_local && packet->getPayloadType() == PAYLOAD_TYPE_OTA
      && profiles->secondary_temporary && !profiles->primary_temporary) origin = 1;
  uint8_t mask = policy == RADIO_TX_AUTO ? profiles->transmitMask(origin)
      : explicitRadioTxMask(policy, profiles->canTransmit(1, force));
  // Explicit BOTH/secondary/reply-force policies cannot turn a MeshCore
  // packet into foreign-network traffic. The raw API is its only TX path.
  for (uint8_t profile = 0; profile < 2; ++profile) {
    if (!profiles->canTransmit(profile, force) || profiles->params(profile).protocol != RadioProfileProtocol::MeshCore)
      mask &= (uint8_t)~(1U << profile);
  }
  return mask;
}

uint32_t Dispatcher::getTransmitAirtime(const Packet* packet) const {
  return getTransmitAirtime(packet, packet->getRawLength());
}

uint32_t Dispatcher::getTransmitAirtime(const Packet* packet, int wire_length) const {
#if MESH_ENABLE_FHSS
  if (_radio->profiles() && _radio->profiles()->hoppingActive() && !isSyncChat(packet))
    return _radio->getProfileAirtime(0, FrequencyHopping::wireSize(wire_length));
#endif
  const uint8_t mask = getTransmitProfileMask(packet);
  uint32_t total = 0;
  for (uint8_t profile = 0; profile < 2; ++profile) {
    if (mask & (1U << profile))
      total += _radio->getProfileAirtime(profile, wire_length, packet->tx_cr);
  }
  return total;
}

bool Dispatcher::isPacketRadioCurrent(const Packet* packet) const {
  if (!radioDirection::radioTransmitAllowed()) return false;
  const auto* p = _radio->profiles();
  if (!p) return true;
  const uint8_t target = packet->radio_profile;
  if (!mesh::RadioProfiles::SupportsSecondary) {
    if (target || p->primary.protocol != RadioProfileProtocol::MeshCore) return false;
    return !packet->radio_bound || (!packet->radio_origin && packet->radio_generation == p->generation[0]
        && packet->radio_origin_generation == p->generation[0] && getTransmitProfileMask(packet) == 1);
  }
  if (target > 1 || p->params(target).protocol != RadioProfileProtocol::MeshCore) return false;
  if (!packet->radio_bound) return true;
  const uint8_t origin = packet->radio_origin;
  const bool force = packet->radio_reply && packet->radio_reply_force;
#if MESH_ENABLE_FHSS
  if (packet->tx_radio == RADIO_TX_FHSS_SYNC)
    return origin == 0 && target == 0 && getTransmitProfileMask(packet) == 1
        && packet->radio_generation == p->generation[0] && packet->radio_origin_generation == p->generation[0];
#endif
  return target < 2 && origin < 2 && p->canTransmit(target, force)
      && packet->radio_generation == p->generation[target]
      && packet->radio_origin_generation == p->generation[origin]
      && (packet->tx_radio == RADIO_TX_AUTO ? (origin == target || p->canCross())
          : (explicitRadioTxMask(packet->tx_radio, p->canTransmit(1, force)) & (1U << target)) != 0);
}

bool Dispatcher::sendPacket(Packet* packet, uint8_t priority, uint32_t delay_millis) {
  if (!queueOutboundPacket(packet, priority, delay_millis)) {
    onSendFail(packet);
    releasePacket(packet);
    return false;
  }
  if (packet->isRouteDirect() && packet->getPayloadType() == PAYLOAD_TYPE_TRACE) {
    onTracePacketQueuedForSend(packet);
  }
  return true;
}

// Utility function -- handles the case where millis() wraps around back to zero
//   2's complement arithmetic will handle any unsigned subtraction up to HALF the word size (32-bits in this case)
bool Dispatcher::millisHasNowPassed(unsigned long timestamp) const {
  // millis is a 32-bit counter even on native hosts where long is 64 bits.
  return (int32_t)((uint32_t)_ms->getMillis() - (uint32_t)timestamp) > 0;
}

unsigned long Dispatcher::futureMillis(int millis_from_now) const {
  return _ms->getMillis() + millis_from_now;
}

}
