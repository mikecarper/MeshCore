"""Exercise production profile transitions with a controllable physical radio."""
from pathlib import Path
import os
import subprocess
import tempfile
import unittest
from test_radio_receive_contract import method
from radio_regulator_harness import regulator_members

ROOT = Path(__file__).resolve().parents[1]
HARNESS = r'''
#include <cassert>
#include <initializer_list>
#include <RadioProfiles.h>
#include <helpers/radiolib/RadioInterruptEvents.h>
#include <helpers/radiolib/RXPowerSaving.h>
#include <helpers/radiolib/NoiseFloorEstimator.h>
#define RADIOLIB_ERR_NONE 0
#define STATE_IDLE 0
#define STATE_RX 1
#define STATE_TX_WAIT 3
#define NF_CALIB_SETTLE_MS 7UL
#define MESH_DEBUG_PRINTLN(...) ((void)0)
namespace mesh { enum class RadioParamApplyResult { APPLIED, BUSY, FAILED }; }
static uint64_t elapsed_us;
uint32_t micros() { return (uint32_t)elapsed_us; }
static bool profile_clock_active=false;
void syncProfileClock(bool dual_profile) { profile_clock_active=dual_profile; }
uint32_t profileTimestamp(bool dual) { syncProfileClock(dual); return micros(); }
uint32_t profileElapsedUs(uint32_t since, uint32_t now, bool) { return now - since; }
uint32_t millis() { return (uint32_t)(elapsed_us / 1000); }
struct Chip { bool standbyXOSC=false; int standby() { return 0; } };
using CustomSX1262 = Chip;
#if defined(ESP32_PLATFORM)
struct Board {
  bool clock_ready=true;
  bool prepareRadioProfileCpuClock(bool, bool& changed) { changed=false;return clock_ready; }
};
#endif
struct RadioLibWrapper {
#if defined(ESP32_PLATFORM)
  Board board; Board* _board=&board;
#endif
  uint8_t state = STATE_RX;
  RadioInterruptEvents events;
  bool hasPendingRadioInterrupt() const { return events.pending(); }
  bool claimRadioInterrupt() { return events.claim(); }
  bool _cw_active=false;
  Chip chip; Chip* _radio = &chip;
  bool _deep_init_pending = false;
  int16_t stopDutyCycleHardware() { return _radio->standby(); }
  mesh::RadioProfiles _profiles;
  bool _params_valid=true, packet=false, busy=false, fail=false;
  bool _profile_repair_required=false, _rx_hold_continuous=false;
  bool _rx_ps_enabled=true, _rx_ps_armed=true, _rx_ps_continuous_fallback=false;
  bool _profile_saved_rxps=false, _profile_rxps_suspended=false;
  bool _profile_standby_held=false, _saved_standby_xosc=false;
  bool _nf_calib_active=false, _nf_refresh_requested=false, _noise_floor_valid=true, _noise_floor_secondary_valid=true, _profile_refresh_required=false;
  bool _nf_window_armed=false, _nf_lazy_refresh=false, _nf_refresh_attempted=false;
  uint8_t _nf_published_valid=0;
  unsigned long _nf_last_calib=0, _nf_calib_deadline=0, _nf_sample_from=0;
  NoiseFloorEstimator _floor_estimator;
  NoiseFloorEstimator _secondary_floor_estimator;
  static constexpr uint32_t NoiseFloorSettleMillis=7UL;
  NoiseFloorEstimator& profileFloorEstimator(uint8_t profile) {
    return profile == 1 ? _secondary_floor_estimator : _floor_estimator;
  }
  uint32_t _rx_ps_rx_us=50000, _rx_ps_sleep_us=50000;
  RxPowerSavingArmRetryState _rx_ps_arm_retry;
  int16_t _rx_ps_last_error = RADIOLIB_ERR_NONE;
  uint8_t _active_profile=0, _cur_sf=7, _cur_cr=5;
  uint32_t _profile_generation=1, _profile_visit_stamp=0, _profile_retry_at=0;
  uint32_t _profile_scan_generation[2]={};
  uint16_t _physical_preamble=32;
  uint16_t _rx_preamble_extra=0, applied_rx_extra=0;
  float _cur_freq=909.5, _cur_bw=62.5;
  unsigned applies=0, failRxStarts=0, switch_apply_us=1200;
  bool packetAfterRollback=false;
#ifdef TEST_PRIMARY_PROFILE_RECOVERY
  unsigned n_wd_hard=0;
  bool failPrimary=false, failDeepInit=false, deepInitSupported=true;
#endif
  unsigned coding_writes=0;
  bool coding_success=true;
  bool setCodingRate(uint8_t) { ++coding_writes; return coding_success; }
  RadioLibWrapper() {
    state=STATE_RX; elapsed_us=100000;
    auto& p=_profiles.primary;
    p.freq=_cur_freq; p.bw=_cur_bw; p.sf=_cur_sf; p.cr=_cur_cr;
    _profile_visit_stamp=profileTimestamp(_profiles.enabled());
  }
  bool isChipBusy() { return busy; }
  unsigned signal_reads=0;
  float getCurrentRSSI() { ++signal_reads; return -110; }
  bool isInRecvMode() const { return state == STATE_RX; }
  void beginProfileRetune(bool) {}
  void endProfileRetune(bool) {}
  bool isReceivingPacket() { return packet; }
  bool isPacketPendingOrReceiving() { return packet || hasPendingRadioInterrupt(); }
  bool supportsRxPowerSaving() { return true; }
  void startRecv() {
    if (failRxStarts) { --failRxStarts; state=STATE_IDLE; return; }
    if (packetAfterRollback) { packetAfterRollback=false; events.record(); }
    if (_profile_rxps_suspended) assert(chip.standbyXOSC && !_rx_ps_enabled);
    state=STATE_RX; _profile_visit_stamp=profileTimestamp(_profiles.enabled()); _rx_ps_armed=_rx_ps_enabled;
  }
  void stopReceiveDutyCycle() { _rx_ps_armed=false; }
  bool applyParams(float f,float,uint8_t,uint8_t) {
    applied_rx_extra=_rx_preamble_extra;
    ++applies; elapsed_us+=switch_apply_us;
#ifdef TEST_PRIMARY_PROFILE_RECOVERY
    if (f==909.5f && failPrimary) return false;
#endif
    return !fail || f==909.5f;
  }
#ifdef TEST_PRIMARY_PROFILE_RECOVERY
  void checkReceiveMode(uint32_t) {}
  bool supportsRadioDeepInit() const { return deepInitSupported; }
  bool restoreAfterDeepInit() {
    if (n_wd_hard) {
      assert(_active_profile==0 && _cur_freq==_profiles.primary.freq);
      if (failDeepInit) return false;
      failPrimary=false;
    }
    return true;
  }
#else
  bool restoreAfterDeepInit() { return true; }
#endif
  void cacheParams(float f,float b,uint8_t s,uint8_t c) { _cur_freq=f;_cur_bw=b;_cur_sf=s;_cur_cr=c; }
  void recalibrateNoiseFloor() { _noise_floor_valid=false; }
  bool validateProfile(const mesh::RadioProfileParams& p) const { return mesh::RadioProfiles::valid(p); }
  uint16_t profilePreamble(uint8_t n) const { return _profiles.preamble(n,32); }
  uint8_t beginReconfigure();
  void endReconfigure(bool);
  void setProfileStandbyWarm(bool);
  void serviceProfileScan();
  bool servicePrimaryProfileRecovery();
  bool programProfile(const mesh::RadioProfileParams&, uint16_t);
  mesh::RadioParamApplyResult tuneProfile(uint8_t);
  mesh::RadioParamApplyResult prepareTransmitProfile(uint8_t);
  mesh::RadioParamApplyResult prepareTransmitProfile(uint8_t, bool);
  mesh::RadioParamApplyResult tryRestoreCodingRate(uint8_t);
  mesh::RadioParamApplyResult trySetParams(float,float,uint8_t,uint8_t,const uint32_t* = nullptr);
  mesh::RadioParamApplyResult trySetPrimaryParams(const mesh::RadioProfileParams&,bool,const uint32_t* = nullptr);
  mesh::RadioParamApplyResult applyFixedPrimary(const mesh::RadioProfileParams&,bool,const uint32_t*);
  void enable() {
    mesh::RadioProfileConfig second;
    second.params=_profiles.primary;second.params.freq=910.5;second.params.bw=500;
    second.mode=mesh::RadioProfileMode::RxTx;_profiles.setSecondary(second,false);
    serviceProfileScan();
  }
};
@METHODS@
int main() {
  using Result=mesh::RadioParamApplyResult;
  {
    RadioLibWrapper w;
    w.enable();
    auto& p=w._profiles;
    const uint16_t tx=w.profilePreamble(1);
    const auto visit=p.listenUs(1);
    assert(p.rxPreambleExtra(0)==8 && p.rxPreambleExtra(1)==64);
    assert(p.rxPreambleExtra(2)==0);
    // The smallest multiple of eight that adds at least 15 ms depends
    // only on symbol time, even for temporary and regional profiles.
    auto scan=p;
    for (const float center : {907.150f, 911.150f, 922.500f, 434.250f, 869.525f}) {
      for (float bw : {7.8f,31.25f,62.5f,125.f,250.f,500.f,812.5f,1625.f}) {
        for (uint8_t sf=5; sf<=12; ++sf) {
          auto& m=scan.secondary.params;
          m.freq=center; m.sf=sf; m.bw=bw;
          scan.secondary.mode=mesh::RadioProfileMode::Rx;
          const unsigned extra=scan.rxPreambleExtra(1);
          const double us=mesh::RadioProfiles::symbolUs(m);
          assert(extra>=8 && extra%8==0 && extra*us>=15000 && (extra-8)*us<15000);
          m.preamble=32;
          assert(!scan.rxPreambleExtra(1));
          m.preamble=0;
        }
      }
    }
    scan.secondary.params.bw=250;
    scan.secondary.params.sf=7;
    assert(scan.rxPreambleExtra(1)==32);
    assert(scan.rxPreambleExtra(1,8)==16); // sequential PRAM slot
    assert(scan.rxPreambleExtra(1,5)==120);
    scan.primary.preamble=32;
    assert(!scan.rxPreambleExtra(0) && scan.rxPreambleExtra(1)==32);
    scan.primary.preamble=0;
    scan.primary.protocol=mesh::RadioProfileProtocol::Meshtext;
    assert(!scan.rxPreambleExtra(0));
    assert(w.tuneProfile(1)==Result::APPLIED);
    assert(w._physical_preamble==tx && w.applied_rx_extra==p.rxPreambleExtra(1));
    assert(w.applied_rx_extra>0 && w.profilePreamble(1)==tx && p.listenUs(1)==visit);
    w.failRxStarts=1;
    assert(w.tuneProfile(0)==Result::FAILED);
    assert(w.applied_rx_extra==p.rxPreambleExtra(1));
    assert(w.tuneProfile(0)==Result::APPLIED && w.applied_rx_extra==8);
    auto manual=p.secondary;
    manual.params.preamble=tx;
    p.setSecondary(manual,true);
    assert(w.tuneProfile(1)==Result::APPLIED && !w.applied_rx_extra);
    manual.params.preamble=0;
    manual.mode=mesh::RadioProfileMode::Rx;
    p.setSecondary(manual,true);
    assert(w.tuneProfile(1)==Result::APPLIED && w.applied_rx_extra>0);
    assert(w.tuneProfile(0)==Result::APPLIED && w.applied_rx_extra==8);
    p.setSecondary({},false);
    assert(!p.rxPreambleExtra(0) && !p.rxPreambleExtra(1));
    // No stale RX allowance when primary TX remains 32 across scan shutdown.
    assert(w.tuneProfile(0)==Result::APPLIED && !w.applied_rx_extra);
    p.setSecondary(manual,false);
    for (auto protocol : {mesh::RadioProfileProtocol::Meshtext,
                          mesh::RadioProfileProtocol::Ethernet,mesh::RadioProfileProtocol::Kiss}) {
      p.secondary.params.protocol=protocol;
      p.secondary.params.preamble=0;
      assert(!p.rxPreambleExtra(1));
    }
  }
#if MESH_ENABLE_FHSS
  using HopMode = mesh::FrequencyHopping::Mode;
  {
    // Exercise the actual retune path in both directions. The sync
    // modem stays at 32 even for an automatic 64-chirp data plan.
    RadioLibWrapper w;
    auto& h=w._profiles.hopping;
    mesh::HopPlan plan;
    assert(mesh::HopPlan::parse("13,122525,0,8,0,902.275,908.775,250/62.5,5/7,5",plan));
    const auto base=millis();
    h.start(plan,HopMode::Leader,base);
    h.beginSync(base,0);
    w.serviceProfileScan();
    assert(h.targetingSync() && w._physical_preamble==32 && w._cur_bw==62.5 && w._cur_sf==7);
    elapsed_us=(base+410)*1000ULL;
    w.serviceProfileScan();
    assert(!h.targetingSync() && w._physical_preamble==64 && w._cur_bw==250 && w._cur_sf==5);
    assert(!w.applied_rx_extra);
    elapsed_us=(base+h.cycleMs()+10)*1000ULL;
    w.serviceProfileScan();
    assert(h.targetingSync() && w._physical_preamble==32 && w._cur_bw==62.5 && w._cur_sf==7);
  }
  {
    // A packet completes on the restored channel just before the immediate
    // retry. Do not lose the FIFO or park there for another 2.5 slots.
    RadioLibWrapper w;
    auto& h=w._profiles.hopping;
    const auto base=millis();
    h.start({},HopMode::Leader,base);
    w.serviceProfileScan();
    const float old=w._cur_freq;
    elapsed_us=(base+410)*1000ULL;
    w.packetAfterRollback=true;
    w.failRxStarts=1;
    w.serviceProfileScan();
    assert(w.hasPendingRadioInterrupt() && w._cur_freq==old);
    assert(h.tuneFailures()==1 && !w._profile_retry_at);
    w.claimRadioInterrupt();
    elapsed_us=(base+810)*1000ULL;
    w.serviceProfileScan();
    assert(h.slot()==2 && w._cur_freq==h.targetMHz() && w.isInRecvMode());
  }
  for (auto mode : {HopMode::Auto, HopMode::Follow, HopMode::Leader}) {
    RadioLibWrapper w;
    auto& p=w._profiles;
    auto primary=p.primary, temp=primary;
    temp.freq=909.5f;temp.preamble=64;
    p.secondary.mode=mesh::RadioProfileMode::RxTx;
    p.hopping.start({},mode,millis());
    p.hopping.beginSync(millis(),0);
    const auto previous=p.hopping.targetHz();
    w.packet=true;
    assert(w.trySetPrimaryParams(temp,true)==Result::BUSY);
    assert(p.hopping.mode==mode && p.hopping.targetHz()==previous && !p.hoppingPaused());
    // Cancelling the queued command must finish without moving the radio.
    assert(w.trySetPrimaryParams(primary,false)==Result::APPLIED);
    assert(w.trySetPrimaryParams(temp,false)==Result::FAILED);
    assert(p.hopping.mode==mode && p.hopping.targetHz()==previous && !w.applies);
    w.packet=false;
    w.failRxStarts=1;
    assert(w.trySetPrimaryParams(temp,true)==Result::FAILED);
    assert(p.hopping.mode==mode && !p.hoppingPaused() && p.primary==primary);
    assert(w.trySetPrimaryParams(temp,true)==Result::APPLIED);
    assert(!p.hoppingActive() && p.hoppingPaused() && !p.enabled() && !p.canTransmit(1,true));
    elapsed_us+=3500000;
    w.serviceProfileScan();
    assert(w._cur_freq==temp.freq && p.physicalParams(0)==temp && p.canTransmit(0));
    assert(!p.hopping.controlDue(millis()) && !p.hopping.acquiring());
    temp.freq=910.5f;
    assert(w.trySetPrimaryParams(temp,true)==Result::APPLIED && p.resume_mode==mode);
    w.packet=true;
    assert(w.trySetPrimaryParams(primary,false)==Result::BUSY && p.hoppingPaused());
    w.packet=false;
    assert(w.trySetPrimaryParams(primary,false)==Result::APPLIED);
    assert(!p.hoppingPaused() && p.hopping.mode==mode && !p.enabled());
    w.serviceProfileScan();
    assert(w._cur_freq==p.hopping.targetMHz());
    if (mode==HopMode::Follow) {
      // Resuming from a temporary profile must also restore FHSS dwell.
      auto scan=p.hopping;
      const auto now=millis();
      scan.beginSync(now,0);
      scan.tick(now+20,false);
      scan.tuned(now+20);
      assert(!scan.scanSampleDue(now+25,0) && scan.scanSampleDue(now+26,0));
    }
  }
  // A receiver restart can fail once while tuning early for the next slot.
  // The immediate retry already tunes that same hop. A stale one-second
  // profile delay would then leave both get fhss and the radio behind.
  for (bool persistent : {false,true}) {
    RadioLibWrapper w;
    auto& h=w._profiles.hopping;
    mesh::HopPlan plan;
    plan.count=50; plan.seed=122525;
    const uint32_t base=millis();
    h.start(plan,mesh::FrequencyHopping::Mode::Follow,base);
    h.beginSync(base,0);
    ++w._profiles.generation[0];
    for (unsigned i=1;i<=2;++i) {
      const uint32_t end=base+400*i+95;
      h.capture(h.frequencyHz(i)/1000000.f,end,80);
      assert(h.acceptTaggedData(end));
    }
    elapsed_us=(base+1000)*1000ULL;
    w.serviceProfileScan();
    assert(w.isInRecvMode() && w._cur_freq==h.targetMHz());
    w.fail=persistent;
    if (!persistent) w.failRxStarts=1;
    elapsed_us=(base+1200-16)*1000ULL;
    w.serviceProfileScan();
    assert(w._profiles.switch_failures==(persistent?2u:1u));
    assert(h.tuneFailures()==1);
    const unsigned attempts=w.applies;
    assert(h.slot()==2 && h.targetHz()==h.frequencyHz(3));
    if (!persistent) assert(w.isInRecvMode() && w._cur_freq==h.targetMHz());
    w.fail=false;
    // Three logical slot boundaries pass within the old retry delay.
    for (unsigned i=3;i<=5;++i) {
      elapsed_us=(base+400*i+10)*1000ULL;
      w.serviceProfileScan();
      assert(h.slot()==i && h.targetHz()==h.frequencyHz(i));
      if (persistent) {
        assert(w.prepareTransmitProfile(0)==Result::BUSY);
        assert(w.applies==attempts);
      } else {
        assert(w._cur_freq==h.targetMHz() && w.isInRecvMode());
      }
    }
    elapsed_us=(base+2410)*1000ULL;
    w.serviceProfileScan();
    assert(h.slot()==6 && w._cur_freq==h.targetMHz() && w.isInRecvMode());
    assert(!strcmp(h.status(),"locked") && !h.recoveries() && h.tuneFailures()==1);
  }
  // A slow switch and rollback can outlive the hop they were trying to
  // reach. Retry the live channel, and time any backoff from completion.
  for (bool persistent : {false,true}) {
    RadioLibWrapper w;
    auto& h=w._profiles.hopping;
    const uint32_t base=millis();
    h.start({},mesh::FrequencyHopping::Mode::Leader,base);
    ++w._profiles.generation[0];
    w.serviceProfileScan();
    elapsed_us=(base+410)*1000ULL;
    w.fail=persistent;
    if (!persistent) w.failRxStarts=1;
    w.switch_apply_us=persistent ? 550000 : 212000;
    w.serviceProfileScan();
    assert(h.tuneFailures()==1);
    if (!persistent) {
      // 410 + 212 (attempt) + 212 (rollback) = 834 ms, in slot 2.
      assert(h.slot()==2 && w._cur_freq==h.frequencyHz(2)/1000000.f);
      assert(w.isInRecvMode() && !w._profile_retry_at);
    } else {
      // The second failure and rollback alone took over a second.
      const auto attempts=w.applies;
      assert(w._profiles.switch_failures==2);
      assert(w._profile_retry_at==millis()+1000);
      assert(h.slot()==(millis()-base)/400);
      w.fail=false;
      w.switch_apply_us=1200;
      elapsed_us+=999000;
      w.serviceProfileScan();
      assert(w.applies==attempts && w.prepareTransmitProfile(0)==Result::BUSY);
      elapsed_us+=1000;
      w.serviceProfileScan();
      assert(w.applies==attempts+1 && w._cur_freq==h.targetMHz());
    }
  }
  // Reproduce the X1 boundary with both frequency orders and a nonzero
  // sync channel. An early data preamble starts 6 ms before local rollover.
  for (unsigned seed : {122525U,123624U}) for (unsigned channel : {0U,7U,39U}) {
    RadioLibWrapper w;
    auto& h=w._profiles.hopping;
    mesh::HopPlan plan;
    plan.count=50; plan.seed=seed; plan.sync_channel=channel;
    if (seed==123624U) plan.sync_bw_hz=500000;
    unsigned base=millis();
    h.start(plan,mesh::FrequencyHopping::Mode::Follow,base);
    h.beginSync(base,0);
    const auto first=(h.syncSlot()+1)%plan.count;
    for(unsigned i=1;i<=2;++i) {
      const uint32_t end=base+400*i+95;
      h.capture(h.frequencyHz((h.syncSlot()+i)%plan.count)/1000000.f,end,80);
      assert(h.acceptTaggedData(end));
    }
    const unsigned edge=base+h.cycleMs()+400;
    ++w._profiles.generation[0];
    w.switch_apply_us=8000;
    elapsed_us=(edge-50)*1000ULL;
    w.serviceProfileScan();
    const auto sync=w._cur_freq;
    assert(sync==plan.centerHz(channel)/1000000.f);
    assert(w._cur_bw==plan.bandwidth(true));
    elapsed_us=(edge-16)*1000ULL;
    w.serviceProfileScan();
    const auto next=w._cur_freq;
    assert(next==h.frequencyHz(first)/1000000.f && millis()<edge-6);
    assert(w._cur_bw==125);
    assert(h.slot()==h.syncSlot() && !h.canStart(millis(),true));
    elapsed_us=(edge+10)*1000ULL;
    w.serviceProfileScan();
    assert(w._cur_freq==next && h.slot()==first && h.canStart(millis()));
    // Another visit with a packet still in flight must leave the FIFO alone.
    elapsed_us=(edge+h.cycleMs()-50)*1000ULL;
    w.serviceProfileScan();
    assert(w._cur_freq==sync);
    w.packet=true;
    elapsed_us=(edge+h.cycleMs()-16)*1000ULL;
    w.serviceProfileScan();
    assert(w._cur_freq==sync && h.targetMHz()==next);
    assert(w._cur_bw==plan.bandwidth(true));
    w.packet=false;
    w.serviceProfileScan();
    assert(w._cur_freq==next && w._cur_bw==125);
  }
  {
    RadioLibWrapper w;
    auto& p = w._profiles;
    using Mode = mesh::FrequencyHopping::Mode;
    const auto saved = p.primary;
    p.hopping.start({}, Mode::Leader, millis());
    ++p.generation[0];
    w.serviceProfileScan();
    assert(w._profile_rxps_suspended && !w._rx_ps_enabled && !w._rx_ps_armed);
    assert(w._cur_freq == p.hopping.targetMHz() && w._cur_bw == 125);
    const auto first = w._cur_freq;
    const auto gen = w._profile_generation;
    w.packet = true;
    elapsed_us += 400000;
    w.serviceProfileScan();
    assert(w._cur_freq == first && first != p.hopping.targetMHz());
    assert(w.prepareTransmitProfile(0) == Result::BUSY);
    w.packet = false;
    w.serviceProfileScan();
    assert(w._cur_freq == p.hopping.targetMHz() && w._profile_generation == gen);
    const auto tx_frequency = w._cur_freq;
    w.state = STATE_TX_WAIT;
    for (unsigned i = 0; i < 3; ++i) {
      elapsed_us += 400000;
      w.serviceProfileScan();
      assert(w._cur_freq == tx_frequency && w.state == STATE_TX_WAIT);
    }
    w.state = STATE_RX;
    w.serviceProfileScan();
    assert(p.hopping.slot() == 4 && w._cur_freq == p.hopping.targetMHz());
    assert(w._profile_generation == gen);
    assert(p.primary == saved);
    p.hopping.start({}, Mode::Off, millis());
    ++p.generation[0];
    w.serviceProfileScan();
    assert(w._cur_freq == saved.freq && w._cur_bw == saved.bw && w._rx_ps_enabled);
    w.enable();
    assert(p.enabled());
    p.hopping.start({}, Mode::Auto, millis());
    ++p.generation[0];
    w.serviceProfileScan();
    assert(!p.enabled() && w._active_profile == 0 && w._cur_freq == p.hopping.targetMHz());
    assert(w.prepareTransmitProfile(1, true) == Result::FAILED);
    p.hopping.requestStart(millis(), 0);
    w.packet = true;
    elapsed_us += 100000;
    w.serviceProfileScan();
    assert(p.hopping.startDue(millis()) && !p.hopping.canStart(millis()+10));
    p.hopping.capture(w._cur_freq, millis(), 80);
    p.hopping.acceptTaggedData(millis());
    w.packet = false;
    assert(!p.hopping.startDue(millis()) && !strcmp(p.hopping.status(),"locked"));
    // An in-progress packet owns the RF channel over the 200 ms split.
    // Use a passive receiver so no pending sync exchange masks the split.
    const uint32_t base = millis();
    p.hopping.start({},Mode::Follow,base);
    p.hopping.beginSync(base,0);
    for (uint32_t slot=1;slot<=2;++slot) {
      uint32_t done=base+slot*400+95;
      p.hopping.capture(p.hopping.frequencyHz(slot)/1000000.f,done,80);
      assert(p.hopping.acceptTaggedData(done));
    }
    // A healthy lock can be 16 ms behind. Give the RF switch time
    // before the earliest peer starts, without retuning again at rollover.
    elapsed_us = (base + 3*400 - 20)*1000ULL;
    w.serviceProfileScan();
    assert(w._cur_freq==p.hopping.frequencyHz(0)/1000000.f);
    elapsed_us = (base + 3*400 - 16)*1000ULL;
    w.serviceProfileScan();
    assert(millis()<base+3*400-6 && p.hopping.slot()==2);
    assert(w._cur_freq==p.hopping.frequencyHz(3)/1000000.f);
    const unsigned tuned = w.applies;
    elapsed_us = (base + 3*400 + 10)*1000ULL;
    w.serviceProfileScan();
    assert(w.applies==tuned && p.hopping.canStart(millis()));
    elapsed_us = (base + 30*400 + 185)*1000ULL;
    w.serviceProfileScan();
    const float late = w._cur_freq;
    assert(late==p.hopping.frequencyHz(30)/1000000.f);
    w.packet = true;
    elapsed_us += 20000;
    w.serviceProfileScan();
    assert(w._cur_freq==late && p.hopping.targetMHz()!=late);
    w.packet = false;
    w.serviceProfileScan();
    assert(w._cur_freq==p.hopping.frequencyHz(31)/1000000.f);
    // A slow switch cannot consume the independent FHSS acquisition dwell.
    const auto min_us = mesh::RadioProfiles::hopListenUs({});
    assert(min_us==4711);
    p.hopping.start({}, Mode::Follow, millis(), min_us);
    p.hopping.beginSync(millis(),0);
    ++p.generation[0];
    w.serviceProfileScan();
    elapsed_us+=20000;
    w.serviceProfileScan();
    assert(p.hopping.slot()==1 && !w.signal_reads); // never sample sync
    elapsed_us+=6000;
    w.serviceProfileScan();
    assert(p.hopping.slot()==1 && !w.signal_reads); // not yet settled
    elapsed_us+=1000;
    w.serviceProfileScan();
    assert(p.hopping.slot()==0 && w.signal_reads==1 && p.hopping.scanSamples()==1);
    assert(p.hopping.scanHints()==0); // first visit establishes a baseline
    p.hopping.start({}, Mode::Auto, millis(), min_us);
    p.hopping.beginSync(millis(),0);
    ++p.generation[0];
    w.switch_apply_us=12000;
    w.serviceProfileScan();
    const auto zero=p.hopping.frequencyHz(0)/1000000.f;
    assert(w._cur_freq==zero);
    w.packet=true;
    elapsed_us+=24000;
    w.serviceProfileScan();
    elapsed_us+=50000;
    w.serviceProfileScan();
    assert(w._cur_freq==zero && p.hopping.slot()==1);
    assert(!p.hopping.tuneFailures()); // Busy receiving is not a failed retune.
    w.packet=false;
    w.failRxStarts=1; // Start the dwell after the successful retry.
    w.serviceProfileScan();
    assert(p.hopping.tuneFailures()==1);
    const auto candidate=w._cur_freq;
    assert(candidate==p.hopping.frequencyHz(1)/1000000.f);
    elapsed_us+=min_us-1;
    w.serviceProfileScan();
    assert(w._cur_freq==candidate);
    w.packet=true;
    elapsed_us+=80000;
    w.serviceProfileScan();
    assert(w._cur_freq==candidate && p.hopping.targetMHz()==zero);
    assert(w.signal_reads==1 && !p.hopping.scanSamples()); // packet owns the radio
    p.hopping.capture(w._cur_freq,millis(),80);
    assert(p.hopping.acceptTaggedData(millis()) && !p.hopping.scanning());
    assert(!strcmp(p.hopping.status(),"locked") && !p.hopping.controlDue(millis()));
    w.packet=false;
    p.hopping.start({}, Mode::Off, millis());
    ++p.generation[0];
    w.serviceProfileScan();
    assert(p.enabled() && p.secondary.params.freq == 910.5f);
    assert(w.prepareTransmitProfile(1) == Result::APPLIED && w._cur_freq == 910.5f);
  }
#endif
#ifdef TEST_PRIMARY_PROFILE_RECOVERY
  for (bool hard_reset : {false, true}) {
    RadioLibWrapper w;
    w.deepInitSupported=hard_reset;
    w.enable();
    assert(w.tuneProfile(1)==Result::APPLIED);
    // Legitimate RX can defer switching, but cannot count as a modem fault.
    w.packet=true;
    for (unsigned i=0; i<4; ++i) { elapsed_us+=1001000; w.serviceProfileScan(); }
    assert(!w._profiles.primary_return_failures);
    w.packet=false;
    w.failPrimary=true;
    for (unsigned failures=1; failures<=mesh::RadioProfiles::PrimaryReturnFailureLimit; ++failures) {
      elapsed_us+=1001000;
      w.serviceProfileScan();
      assert(w._active_profile==1 && w._profiles.primary_return_failures==failures);
    }
    assert(w._profiles.primaryRecoveryPending());
    assert(w.prepareTransmitProfile(1)==Result::FAILED);
    elapsed_us+=1001000;
    w.events.record();
    w.servicePrimaryProfileRecovery();
    assert(w._active_profile==1 && w.hasPendingRadioInterrupt() && !w.n_wd_hard);
    w.events.claim();
    if (!hard_reset) w.failPrimary=false;
    else {
      // An unsuccessful reset must only retry the primary, at a bounded rate.
      w.failDeepInit=true;
      w.servicePrimaryProfileRecovery();
      assert(w._active_profile==0 && w._profile_repair_required && !w.isInRecvMode());
      w.servicePrimaryProfileRecovery();
      assert(w.n_wd_hard==1);
      w.failDeepInit=false;
      elapsed_us+=1001000;
    }
    w.servicePrimaryProfileRecovery();
    assert(w._active_profile==0 && w.isInRecvMode());
    assert(w.n_wd_hard==(hard_reset ? 2u : 0u));
    elapsed_us+=29999000;
    w.servicePrimaryProfileRecovery();
    assert(w._profiles.primaryRecoveryPending() && !w._profiles.canTransmit(1));
    elapsed_us+=1000;
    w.servicePrimaryProfileRecovery();
    assert(!w._profiles.primaryRecoveryPending() && w._profiles.canTransmit(1));
  }
#endif
  {
    RadioLibWrapper w;
    w._nf_window_armed=w._nf_lazy_refresh=w._nf_refresh_attempted=true;
    w.enable();
    assert(!w._nf_window_armed && !w._nf_lazy_refresh && !w._nf_refresh_attempted);
    w._nf_window_armed=w._nf_lazy_refresh=w._nf_refresh_attempted=true;
    mesh::RadioProfileConfig replacement;
    replacement.params=w._profiles.primary;
    replacement.params.freq=911.5;
    replacement.mode=mesh::RadioProfileMode::RxTx;
    w._profiles.setSecondary(replacement,false);
    w.serviceProfileScan();
    assert(!w._nf_window_armed && !w._nf_lazy_refresh && !w._nf_refresh_attempted);
  }
  {
    RadioLibWrapper w;
    w.enable();
    assert(profile_clock_active);
    w._cw_active=true;
    w._profiles.setSecondary({},false);
    w.serviceProfileScan();
    assert(!profile_clock_active); // even a carrier-wave early return stops RTC2
  }
  {
    RadioLibWrapper w; w.enable();
    assert(w._profiles.switchTestReady());
    assert(w._profiles.switch_test_samples[0]==4 && w._profiles.switch_test_samples[1]==4);
    assert(w._profiles.switchBudgetUs()==1320); // measured 1200 us plus 10%, no nominal floor
    assert(w._profiles.preamble(0,32)==32);
    assert(w._profiles.preamble(1,32)>=32 && w._profiles.preamble(1,32)<=512);
    assert(w._profiles.preamble(0,32)%8==0 && w._profiles.preamble(1,32)%8==0);
  }
  {
    RadioLibWrapper w; w._profiles.primary.bw=w._cur_bw=500; w.switch_apply_us=8428;
    w.enable();
    assert(w._profiles.switchTestReady() && w._profiles.switchBudgetUs()==9271);
    assert(w._profiles.preamble(0,32)==32 && w._profiles.preamble(1,32)<=512);
    assert(w._profiles.chirpTiming().preamble[0]==176);
    assert(w.tuneProfile(0)==Result::APPLIED);
    assert(w._physical_preamble==32 && w.applied_rx_extra==64);
  }
  {
    RadioLibWrapper w; w._profiles.primary.bw=w._cur_bw=500; w.switch_apply_us=40000;
    w.enable();
    assert(w._profiles.switchTestReady() && w._profiles.switchBudgetUs()==44000);
    assert(w._profiles.preamble(0,32)==32 && w._profiles.preamble(1,32)<=512);
    assert(w._profiles.chirpTiming().preamble[0]>512);
  }
  {
    RadioLibWrapper w; w.packet=true; w.enable();
    assert(!w._profiles.switchTestReady() && w._profiles.switch_test_samples[0]==0);
    w.packet=false; w.serviceProfileScan(); assert(w._profiles.switchTestReady());
    w._profiles.setSecondary({},false);
    assert(!w._profiles.switchTestReady());
  }
  {
    RadioLibWrapper w; w.fail=true; w.enable();
    assert(w._profiles.switch_failures==2 && w._profiles.switch_test_samples[0]==0);
    w.fail=false; elapsed_us+=1000000; w.serviceProfileScan();
    assert(w._profiles.switchTestReady());
  }
  for (unsigned blocked=0; blocked<5; ++blocked) {
    RadioLibWrapper w;
    w._cw_active = blocked==0; w.busy = blocked==1; w.packet = blocked==2;
    if (blocked==3) w.events.record();
    if (blocked==4) w.state = STATE_TX_WAIT;
    assert(w.tryRestoreCodingRate(5)==Result::BUSY && w.coding_writes==0);
  }
  for (bool success : {false,true}) {
    RadioLibWrapper w; w.coding_success=success;
    assert(w.tryRestoreCodingRate(5)==(success?Result::APPLIED:Result::FAILED));
    assert(w.coding_writes==1 && w.state==STATE_RX);
    assert(w._profile_refresh_required==!success);
  }
  {
    RadioLibWrapper w; w.state=STATE_IDLE;
    assert(w.tryRestoreCodingRate(5)==Result::APPLIED);
    assert(w.coding_writes==1 && w.state==STATE_IDLE && !w._profile_refresh_required);
  }
  {
    RadioLibWrapper w; w.failRxStarts=1;
    assert(w.tryRestoreCodingRate(5)==Result::FAILED);
    assert(w.coding_writes==1 && w.state==STATE_IDLE && w._profile_refresh_required);
    // The normal receive re-arm and profile refresh can recover after a
    // transient restart failure; a later coding-rate restore then succeeds.
    w.startRecv(); w.serviceProfileScan();
    assert(w.isInRecvMode() && !w._profile_refresh_required);
    assert(w.tryRestoreCodingRate(5)==Result::APPLIED);
    assert(w.coding_writes==2 && w.isInRecvMode() && !w._profile_refresh_required);
  }
  {
    // Force only admits a reply on an active RX-only profile. It cannot
    // enable a disabled profile or erase an in-progress reception.
    RadioLibWrapper w; w.enable();
    w._profiles.secondary.mode=mesh::RadioProfileMode::Rx;
    assert(w.prepareTransmitProfile(1)==Result::FAILED);
    assert(w.prepareTransmitProfile(1,false)==Result::FAILED);
    w.packet=true;
    assert(w.prepareTransmitProfile(1,true)==Result::BUSY);
    w.packet=false; w.busy=true;
    assert(w.prepareTransmitProfile(1,true)==Result::BUSY);
    w.busy=false;
    assert(w.prepareTransmitProfile(1,true)==Result::APPLIED);
    assert(w._active_profile==1 && w._profiles.secondary.mode==mesh::RadioProfileMode::Rx);
    assert(w.prepareTransmitProfile(1)==Result::FAILED);
    w._profiles.setSecondary({},false);
    assert(w.prepareTransmitProfile(1,true)==Result::FAILED);
    assert(w.prepareTransmitProfile(2,true)==Result::FAILED);
  }
  {
    // Applying the tuple is not success if RX resume failed. Roll back the
    // profile and caches, and request recovery if rollback RX also fails.
    for (unsigned failures: {1u,2u}) {
      RadioLibWrapper w; w.enable(); w.failRxStarts=failures;
      const auto switches=w._profiles.switches;
      const auto generation=w._profile_generation;
      assert(w.tuneProfile(1)==Result::FAILED);
      assert(w._active_profile==0 && w._cur_freq==909.5f && w._cur_bw==62.5f);
      assert(w._profile_generation==generation && w._profiles.switches==switches);
      assert(w._profiles.switch_failures==1);
      assert(w.isInRecvMode()==(failures==1));
      assert(w._profile_refresh_required==(failures==2));
    }
  }
  {
    // A runtime retune must resume RX before any later transmit or receive poll.
    RadioLibWrapper w;
    w._rx_ps_enabled=w._rx_ps_armed=false;
    assert(w.trySetParams(910.25f, 125, 8, 5)==Result::APPLIED);
    assert(w.isInRecvMode() && w._cur_freq==910.25f);
  }
  {
    // A primary command must not publish a new profile if restarting RX
    // fails. Restore the active tuple (which may be radio2) and RXPS policy.
    for (unsigned initial=0; initial<4; ++initial) {
      const bool secondary=(initial & 1), powersaving=(initial & 2);
      for (bool primary_api: {false,true}) {
        for (unsigned failures: {1u,2u}) {
          RadioLibWrapper w;
          w._rx_ps_enabled=w._rx_ps_armed=powersaving;
          if (secondary) { w.enable(); assert(w.tuneProfile(1)==Result::APPLIED); }
          const auto primary=w._profiles.primary;
          const auto generation=w._profiles.generation[0];
          const auto active=w._active_profile;
          const auto physical_generation=w._profile_generation;
          const auto freq=w._cur_freq, bw=w._cur_bw;
          const auto preamble=w._physical_preamble;
          const auto extra=w._rx_preamble_extra;
          const auto rxps=w._rx_ps_enabled, saved_rxps=w._profile_saved_rxps;
          const auto rx_us=w._rx_ps_rx_us, sleep_us=w._rx_ps_sleep_us;
          const auto fallback=w._rx_ps_continuous_fallback;
          auto requested=primary; requested.freq=910.25; requested.preamble=64;
          const uint32_t timings[]={100000,200000};
          w.failRxStarts=failures;
          const auto result=primary_api ? w.trySetPrimaryParams(requested,true,timings)
              : w.trySetParams(requested.freq,requested.bw,requested.sf,requested.cr,timings);
          assert(result==Result::FAILED);
          assert(w._profiles.primary==primary && !w._profiles.primary_temporary);
          assert(w._profiles.generation[0]==generation && w._profile_generation==physical_generation);
          assert(w._active_profile==active && w._cur_freq==freq && w._cur_bw==bw);
          assert(w._physical_preamble==preamble);
          assert(w._rx_preamble_extra==extra && w.applied_rx_extra==extra);
          assert(w._rx_ps_enabled==rxps && w._profile_saved_rxps==saved_rxps);
          assert(w._rx_ps_rx_us==rx_us && w._rx_ps_sleep_us==sleep_us);
          assert(w._rx_ps_continuous_fallback==fallback);
          assert(w.isInRecvMode()==(failures==1));
          assert(w._profile_refresh_required==(failures==2));
          if (!w.isInRecvMode()) w.startRecv(); // normal receive recovery
          assert(w.trySetPrimaryParams(requested,true,timings)==Result::APPLIED);
          assert(w._profiles.primary==requested && w._profiles.primary_temporary);
          assert(w._profiles.generation[0]==generation+1);
          assert(w._profile_generation==generation+1 && w._active_profile==0);
          assert(!w._rx_preamble_extra && !w.applied_rx_extra);
          assert(w.isInRecvMode() && !w._profile_refresh_required);
          assert(w._rx_ps_rx_us==timings[0] && w._rx_ps_sleep_us==timings[1]);
          assert(secondary ? w._profile_saved_rxps : w._rx_ps_enabled);
        }
      }
    }
  }
  {
    RadioLibWrapper w; w.enable();
    w._nf_refresh_requested=false; // exercise the ordinary, post-calibration cadence
    assert(w._profile_rxps_suspended && !w._rx_ps_enabled && !w._rx_ps_armed);
    assert(w.chip.standbyXOSC && w._profile_standby_held && !w._saved_standby_xosc);
    w.setProfileStandbyWarm(true); // repeated requests must not overwrite the saved RC policy
    elapsed_us+=w._profiles.listenUs(0)-1;w.serviceProfileScan();assert(w._active_profile==0);
    elapsed_us++;w.serviceProfileScan();assert(w._active_profile==1);
    elapsed_us+=w._profiles.listenUs(1)-1;w.serviceProfileScan();assert(w._active_profile==1);
    elapsed_us++;w.serviceProfileScan();assert(w._active_profile==0);
    elapsed_us+=w._profiles.listenUs(0);w.serviceProfileScan();assert(w._active_profile==1);
    const auto generation=w._profile_generation;
    w.packet=true;elapsed_us+=100000;w.serviceProfileScan();assert(w._active_profile==1);
    assert(w.prepareTransmitProfile(0)==Result::BUSY);
    w._profiles.setSecondary({},false);w.serviceProfileScan();
    assert(w._active_profile==1 && w._profile_generation==generation);
    assert(w.chip.standbyXOSC); // cannot change oscillator policy during a packet
    w.packet=false;w.serviceProfileScan();
    assert(w._active_profile==0 && w._rx_ps_enabled && !w._profile_rxps_suspended);
    assert(w._rx_ps_armed);
    assert(!w.chip.standbyXOSC && !w._profile_standby_held);
    w.serviceProfileScan(); assert(!w._profile_refresh_required);
  }
  {
    RadioLibWrapper w;
    w._profiles.primary.bw=500; w._cur_bw=500;
    w.enable();
    w._profiles.secondary.params.bw=62.5;
    ++w._profiles.generation[1];
    w.serviceProfileScan();assert(w._active_profile==1); // slower channel first
    w._nf_refresh_requested=false; // ordinary cadence after the replacement baseline
    elapsed_us+=w._profiles.listenUs(1)-1;w.serviceProfileScan();assert(w._active_profile==1);
    elapsed_us++;w.serviceProfileScan();assert(w._active_profile==0);
  }
  {
    // SX126x profiles need at most a 7ms settle. A shorter visit is extended
    // only to that bound, never to the former 20ms calibration bound.
    RadioLibWrapper w;
    w._nf_refresh_requested=true;
    w.enable();
    const auto primary_visit=w._profiles.listenUs(0);
    const auto calibrated_visit=primary_visit < 7000 ? 7000 : primary_visit;
    elapsed_us += calibrated_visit - 1; w.serviceProfileScan(); assert(w._active_profile==0);
    elapsed_us++; w.serviceProfileScan(); assert(w._active_profile==1);
  }
  {
    // Two fast profiles keep switching while a paired measurement is active.
    // The first visit to each needs 7 ms. The next visit to primary is too
    // early for another sample and must end at its ordinary deadline.
    RadioLibWrapper w;
    w._profiles.primary.bw=w._cur_bw=500;
    w.enable();
    assert(w._nf_refresh_requested && w._active_profile==0);
    for (uint8_t profile : {0, 1}) {
      assert(w._profiles.listenUs(profile)<7000);
      elapsed_us+=6999; w.serviceProfileScan(); assert(w._active_profile==profile);
      ++elapsed_us;
      assert(w.profileFloorEstimator(profile).add(-100, millis()));
      w.serviceProfileScan(); assert(w._active_profile==(profile^1));
    }
    const auto primary_visit=w._profiles.listenUs(0);
    assert(!w._floor_estimator.ready(millis()));
    elapsed_us += primary_visit - 1; w.serviceProfileScan(); assert(w._active_profile==0);
    elapsed_us++; w.serviceProfileScan(); assert(w._active_profile==1);
    assert(w._nf_refresh_requested && w._floor_estimator.count()==1
        && w._secondary_floor_estimator.count()==1);
  }
  {
    RadioLibWrapper w;w.enable();w.fail=true;
    elapsed_us+=100000;w.serviceProfileScan();
    assert(w._profiles.switch_failures==2 && w._active_profile==0);
    assert(w.chip.standbyXOSC && w._profile_standby_held);
    const auto applies=w.applies;
    assert(w.prepareTransmitProfile(1)==Result::BUSY && w.applies==applies);
    assert(w.prepareTransmitProfile(0)==Result::APPLIED); // rollback kept primary usable
    for (int i=0;i<10;++i) w.serviceProfileScan();
    assert(w.applies==applies); // failed target is not hammered every loop
    elapsed_us+=1001000;w.fail=false;w.serviceProfileScan();assert(w._active_profile==1);
  }
  {
    // A transient fault during Radio2's timing test must not poison the
    // measurement or disable the scanner for a second.
    RadioLibWrapper w;
    w.enable();
    w._profiles.resetSwitchTest();
    w.failRxStarts=1;
    w.serviceProfileScan();
    assert(w._profiles.switchTestReady() && w._profiles.switch_failures==1);
    assert(!w._profile_retry_at && w.isInRecvMode());
    for (unsigned target : {1u,0u}) {
      elapsed_us+=100000;
      w.failRxStarts=1;
      w.serviceProfileScan();
      assert(w._active_profile==target && w.isInRecvMode() && !w._profile_retry_at);
      assert(w._cur_freq==w._profiles.params(target).freq);
      assert(!w._profiles.primary_return_failures);
    }
  }
  for (bool temporary : {false,true}) {
    RadioLibWrapper w;
    w._profiles.primary_temporary=temporary;
    w._profile_refresh_required=true;
    w.failRxStarts=1;
    w.serviceProfileScan();
    assert(w._profiles.switch_failures==1 && w.isInRecvMode());
    assert(!w._profile_retry_at && !w._profile_refresh_required);
  }
  {
    // A secondary-only lease must never fall through to the primary.
    RadioLibWrapper w;
    w.enable();
    w._profiles.secondary_temporary=true;
    w._profiles.setSecondaryOnly("0123456789abcdef");
    w.failRxStarts=1;
    w.serviceProfileScan();
    assert(w._active_profile==1 && !w._profile_retry_at && w.isInRecvMode());
    assert(w._profiles.secondaryOnly() && w.prepareTransmitProfile(0)==Result::FAILED);
  }
  for (bool temporary : {false,true}) {
    // The old FIFO also wins when moving between fixed profiles. No
    // immediate retry or queued send may clear a received frame.
    RadioLibWrapper w;
    w.enable();
    w._profiles.secondary_temporary=temporary;
    w.packetAfterRollback=true;
    w.failRxStarts=1;
    elapsed_us+=100000;
    w.serviceProfileScan();
    assert(!w._profile_retry_at && w._active_profile==0 && w.hasPendingRadioInterrupt());
    const auto applies=w.applies;
    assert(w.prepareTransmitProfile(1)==Result::BUSY);
    assert(w.applies==applies && w.claimRadioInterrupt());
    elapsed_us+=100000;
    w.serviceProfileScan();
    assert(w._active_profile==1 && w._profiles.switch_failures==1 && w.isInRecvMode());
  }
  {
    // When a pair of startup failures lands exactly 1000 ms before
    // millis() wraps, the computed deadline must not mean "no backoff".
    RadioLibWrapper w;
    w.switch_apply_us=0;
    w.fail=true;
    elapsed_us=(0x100000000ULL-1000)*1000;
    w.enable();
    assert(w._profile_retry_at==1 && w._profiles.switch_failures==2);
    w.fail=false;
    w.switch_apply_us=1200;
    const auto attempts=w.applies;
    elapsed_us+=999000;
    w.serviceProfileScan();
    assert(w.applies==attempts && w.prepareTransmitProfile(1)==Result::BUSY);
    elapsed_us+=2000;
    w.serviceProfileScan();
    assert(!w._profile_retry_at && w._profiles.switchTestReady());
  }
  {
    RadioLibWrapper w;
    // Zero is the inactive retry timer even after 24.8 days of uptime.
    elapsed_us=uint64_t(0xf0000000UL)*1000;w.enable();
    assert(w._profile_rxps_suspended);
    elapsed_us+=100000;w.serviceProfileScan();assert(w._profiles.switches>=1);
  }
  {
    RadioLibWrapper w;auto primary=w._profiles.primary;
    auto temp=primary;temp.freq=910.5;temp.preamble=64;
    w.packet=true;
    assert(w.trySetPrimaryParams(temp,true)==Result::BUSY);
    assert(w._profiles.primary==primary && !w._profiles.primary_temporary);
    w.packet=false;w.fail=true;
    assert(w.trySetPrimaryParams(temp,true)==Result::FAILED);
    assert(w._profiles.primary==primary && w._physical_preamble==32);
    w.fail=false;
    assert(w.trySetPrimaryParams(temp,true)==Result::APPLIED);
    assert(w._profiles.primary==temp && w._physical_preamble==64);
    assert(w._profile_generation==w._profiles.generation[0]);
  }
  {
    RadioLibWrapper w; w.chip.standbyXOSC=true; w._rx_ps_enabled=false; w._rx_ps_armed=false;
    w.enable(); assert(w._saved_standby_xosc);
    w._profiles.setSecondary({},false); w.serviceProfileScan();
    assert(w.chip.standbyXOSC && !w._profile_standby_held && !w._rx_ps_enabled);
    w.setProfileStandbyWarm(false); assert(w.chip.standbyXOSC);
  }
  for (bool preamble_only : {false,true}) {
    RadioLibWrapper w; w.enable();
    const auto original=w._profiles;
    auto requested=original.primary;
    if (preamble_only) requested.preamble=64;
    assert(w.trySetPrimaryParams(requested,!preamble_only)==Result::APPLIED);
    assert(w._profiles.primary==requested && w._profiles.primary_temporary==!preamble_only);
    assert(w._profiles.generation[0]==original.generation[0]+1);
    assert(!w._profiles.switchTestReady() && w._profiles.switchBudgetUs()==0);
    assert(w._profiles.switch_test_samples[0]==0 && w._profiles.switch_test_samples[1]==0);
    w.serviceProfileScan(); assert(w._profiles.switchTestReady());
  }
  {
    RadioLibWrapper w; w.enable();
    const auto original=w._profiles;
    assert(w.trySetPrimaryParams(original.primary,false)==Result::APPLIED);
    assert(w._profiles.generation[0]==original.generation[0]);
    assert(w._profiles.switchTestReady() && w._profiles.switchBudgetUs()==original.switchBudgetUs());
    for (unsigned i=0;i<2;++i) {
      assert(w._profiles.switch_test_samples[i]==original.switch_test_samples[i]);
      assert(w._profiles.switch_test_max_us[i]==original.switch_test_max_us[i]);
    }
  }
  for (bool preamble_only : {false,true}) for (bool busy : {false,true}) {
    RadioLibWrapper w; w.enable();
    const auto original=w._profiles;
    const auto original_preamble=w._physical_preamble;
    auto requested=original.primary;
    if (preamble_only) requested.preamble=64;
    w.packet=busy;
    if (!busy) w.failRxStarts=1;
    assert(w.trySetPrimaryParams(requested,!preamble_only)==(busy?Result::BUSY:Result::FAILED));
    assert(w._profiles.primary==original.primary && !w._profiles.primary_temporary);
    assert(w._profiles.generation[0]==original.generation[0]);
    assert(w._physical_preamble==original_preamble);
    assert(w._profiles.switchTestReady() && w._profiles.switchBudgetUs()==original.switchBudgetUs());
    for (unsigned i=0;i<2;++i) {
      assert(w._profiles.switch_test_samples[i]==original.switch_test_samples[i]);
      assert(w._profiles.switch_test_max_us[i]==original.switch_test_max_us[i]);
    }
  }
  for (int reason=0;reason<4;++reason) {
    RadioLibWrapper w;
    if (reason==0) w.busy=true;
    if (reason==1) w.packet=true;
    if (reason==2) { w.state=STATE_RX; w.events.record(); }
    if (reason==3) w.state=STATE_TX_WAIT;
    w.enable();
    assert(!w._profile_standby_held && !w.chip.standbyXOSC && w._rx_ps_enabled);
    w.busy=w.packet=false; w.events.claim(); w.state=STATE_RX; w.serviceProfileScan();
    assert(w.chip.standbyXOSC && w._profile_rxps_suspended);
    w._profiles.setSecondary({},false); w.busy=true; w.serviceProfileScan();
    assert(w.chip.standbyXOSC && w._profile_rxps_suspended);
    w.busy=false; w.serviceProfileScan();
    assert(!w.chip.standbyXOSC && !w._profile_rxps_suspended && w._rx_ps_enabled);
  }
}
'''

# All scan fixtures use the same production profile programming.
_wrapper = (ROOT / "src/helpers/radiolib/RadioLibWrappers.cpp").read_text()
for _signature in ("bool RadioLibWrapper::programProfile(",
                   "mesh::RadioParamApplyResult RadioLibWrapper::applyFixedPrimary("):
    HARNESS = HARNESS.replace("@METHODS@", "inline " + method(_wrapper, _signature) + "\n@METHODS@")

class ProfileScanTest(unittest.TestCase):
    def test_production_scan_and_transitions(self):
        source=(ROOT/'src/helpers/radiolib/RadioLibWrappers.cpp').read_text()
        names=[('uint8_t','beginReconfigure'),('void','endReconfigure'),
            ('void','serviceProfileScan'),('bool','servicePrimaryProfileRecovery')]+[('mesh::RadioParamApplyResult',name) for name in
            ['tuneProfile','prepareTransmitProfile','tryRestoreCodingRate','trySetParams','trySetPrimaryParams']]
        methods='\n'.join(method(source,f'{kind} RadioLibWrapper::{name}(') for kind,name in names)
        methods+='\n'+method(source,
            'mesh::RadioParamApplyResult RadioLibWrapper::prepareTransmitProfile(uint8_t profile, bool')
        wrapper=(ROOT/'src/helpers/radiolib/CustomSX1262Wrapper.h').read_text()
        methods+='\n'+method(wrapper,'void setProfileStandbyWarm(').replace(
            'void setProfileStandbyWarm(bool enabled) override',
            'void RadioLibWrapper::setProfileStandbyWarm(bool enabled)')
        with tempfile.TemporaryDirectory() as folder:
            cpp=Path(folder)/'test.cpp'; exe=Path(folder)/'test.exe'
            (Path(folder)/'Arduino.h').write_text('#pragma once\n#include <cstdint>\n#include <cmath>\n')
            cpp.write_text(HARNESS.replace('@METHODS@',methods))
            for fhss in (0, 1):
                with self.subTest(fhss=fhss):
                    result=subprocess.run([os.environ.get('CXX','g++'),'-std=c++17','-Wall','-Wextra',
                        '-DTEST_PRIMARY_PROFILE_RECOVERY=1', f'-DMESH_ENABLE_FHSS={fhss}',
                        '-I',folder,'-I',str(ROOT/'src'),str(cpp),'-o',str(exe)],capture_output=True,text=True)
                    self.assertEqual(result.returncode,0,result.stderr)
                    result=subprocess.run([str(exe)],capture_output=True,text=True)
                    self.assertEqual(result.returncode,0,result.stderr)

    def test_warm_oscillator_is_not_used_before_tcxo_reinitialization(self):
        source=(ROOT/'src/helpers/radiolib/CustomSX1262.h').read_text()
        begin=method(source,'int16_t begin(float')
        harness=r'''
#include <cassert>
#include <cstdint>
#include <helpers/radiolib/RadioRegulatorState.h>
#define MESH_DEBUG_PRINTLN(...) ((void)0)
#define RADIOLIB_SX126X_SYNC_WORD_PRIVATE 0x12
#define RADIOLIB_ERR_NONE 0
struct SX1262 {
  bool standbyXOSC=false;
  int16_t beginResult=0, calibrationResult=0;
  unsigned calibrations=0;
  int16_t begin(float,float,uint8_t,uint8_t,uint8_t,int8_t,uint16_t,float,bool) {
    assert(!standbyXOSC); // every init command must use RC until TCXO is configured
    return beginResult;
  }
};
struct CustomSX1262: SX1262 {
  @REGULATOR@
  bool _coldStandby=false;
  bool _tcxoWakePending=true;
  struct { bool invalidated=false; void invalidate() { invalidated=true; } } _profileSwitch;
  int16_t applyMeshCoreTcxoDelay() {
    assert(!standbyXOSC); ++calibrations; return calibrationResult;
  }
  @BEGIN@
};
int main() {
  for (bool warm: {false,true}) {
    for (int failure=0; failure<3; ++failure) {
      CustomSX1262 radio; radio.standbyXOSC=warm;
      radio.beginResult=failure==1 ? -1 : 0;
      radio.calibrationResult=failure==2 ? -2 : 0;
      assert(radio.begin()==-failure);
      assert(radio._profileSwitch.invalidated);
      assert(radio._coldStandby);
      assert(!radio._tcxoWakePending);
      assert(radio.standbyXOSC==warm);
      assert(radio.calibrations==(failure==1 ? 0u : 1u));
    }
  }
}
'''
        with tempfile.TemporaryDirectory() as folder:
            cpp=Path(folder)/'test.cpp'; exe=Path(folder)/'test.exe'
            cpp.write_text('#include <initializer_list>\n'+harness.replace('@BEGIN@',begin).replace('@REGULATOR@',regulator_members(source)))
            result=subprocess.run([os.environ.get('CXX','g++'),'-std=c++17','-Wall','-Wextra',
                '-I',str(ROOT/'src'),str(cpp),'-o',str(exe)],capture_output=True,text=True)
            self.assertEqual(result.returncode,0,result.stderr)
            result=subprocess.run([str(exe)],capture_output=True,text=True)
            self.assertEqual(result.returncode,0,result.stderr)

if __name__=='__main__': unittest.main()
