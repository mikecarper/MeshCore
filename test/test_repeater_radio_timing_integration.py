#!/usr/bin/env python3
"""Execute production repeater scheduling, watchdog and advert service methods."""
from pathlib import Path
import os
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]


def method(text, signature):
    start = text.index(signature)
    end = text.index("{", start) + 1
    depth = 1
    while depth:
        depth += (text[end] == "{") - (text[end] == "}")
        end += 1
    return text[start:end]


SCHEDULED_SETTING = method(
    (ROOT / "examples/simple_repeater/MyMesh.h").read_text(encoding="utf-8"),
    "struct ScheduledRadioSetting {") + ";"


HARNESS = r'''
#include <cassert>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <helpers/CLIReplyText.h>
#include <helpers/RepeaterRadioTiming.h>
#include <helpers/StaggeredFloodAdvert.h>
#include <helpers/TempRadioLeaseDeadline.h>
#include <helpers/radiolib/LR2021SideDetectorConfig.h>
#define MESH_DEBUG_PRINTLN(...) ((void)0)
#define MESH_ENABLE_TELEMETRY_HISTORY 0
#define MAX_SCHEDULED_RADIO_SETTINGS 8
#define MAX_SCHEDULED_RADIO_SETTINGS_PER_TYPE 4
#define SCHEDULED_RADIO_CLOCK_CHECKPOINT_SECS 60
#define RADIO_APPLY_RETRY_INTERVAL_MILLIS 100
#ifndef configTICK_RATE_HZ
#define configTICK_RATE_HZ 1024
#endif
@UPTIME_DELTA@
static uint32_t now_ms = 1;
uint32_t millis() { return now_ms; }
namespace mesh {
struct Packet { uint8_t tx_radio = RADIO_TX_AUTO, radio_profile = 0; bool radio_local = true; };
int clampLoRaTxPower(int power, float) { return power; }
}
struct CommonCLI {
  template <typename T> static void recalculateRxPowerSavingFromLevel(T*) {}
};
uint32_t nextRadioApplyRetryDelay(uint8_t& failures) { ++failures; return 100; }
struct RadioDriver {
  bool gain_supported = true, gain_success = true, power_success = true;
  bool side_detector_success = true;
  bool secondary_enabled = false;
  unsigned side_detector_calls = 0;
  uint8_t side_detector_count = 0;
  unsigned gain_calls = 0, power_calls = 0;
  bool active_gain = false;
  int active_power = 0;
  bool supportsRxBoostedGainMode() const { return gain_supported; }
  bool setRxBoostedGainMode(bool gain) {
    ++gain_calls;
    if (!gain_success) return false;
    active_gain = gain;
    return true;
  }
  bool setTxPower(int power) {
    ++power_calls;
    if (!power_success) return false;
    active_power = power;
    return true;
  }
  bool configSideDetectors(const uint8_t*, uint8_t num, float) {
    ++side_detector_calls;
    side_detector_count = num;
    // Valid saved extras stage in the driver's cache while radio2 scans.
    return side_detector_success;
  }
} radio_driver;
struct RTC {
  uint32_t now = 100000;
  uint32_t getCurrentTime() const { return now; }
};
struct RadioPrefs {
  bool rx_watchdog_enabled = true, rx_boosted_gain = true;
  uint8_t advert_interval = 60, flood_advert_interval = 24, path_hash_mode = 0, radio2_flood_advert_disabled = 0;
  float freq = 909.5f, bw = 62.5f;
  uint8_t sf = 7, cr = 5;
  uint8_t extra_sf[4] = {};
  int tx_power_dbm = 20;
};
struct Board { int reboots = 0; void reboot() { ++reboots; } };
struct CLI {
  Board board; Board* getBoard() { return &board; }
  CLI& radioProfiles() { return *this; }
  RadioPrefs* prefs = nullptr;
  int* saves = nullptr;
  uint32_t _primary_radio_apply_at = 0;
  @PRIMARY_READY@
  bool save_success = true;
  unsigned save_attempts = 0;
  unsigned fail_on_save = 0;
  uint16_t saved_preamble = 0;
  bool savePrimaryRadioParams(float freq, float bw, uint8_t sf, uint8_t cr, uint16_t preamble) {
    ++save_attempts;
    if (!save_success || save_attempts == fail_on_save) return false;
    ++*saves;
    prefs->freq = freq; prefs->bw = bw; prefs->sf = sf; prefs->cr = cr;
    saved_preamble = preamble;
    return true;
  }
  uint16_t primaryPreamble() const { return saved_preamble; }
  bool hasReplyMutation() const { return false; }
  bool finishReplyMutation(bool) { return true; }
};
struct Radio {
  uint32_t last_rx = 0;
  mesh::RadioProfiles config;
  uint32_t getLastRecvMillis() { return last_rx; }
  const mesh::RadioProfiles* profiles() const { return &config; }
};
// This fixture exercises packet-radio scheduling, not a Morse session. The
// separate Morse loop-policy suite executes the real ownership predicate.
namespace mesh { bool morseTimingActive(const Radio*) { return false; } }
struct Barrier { bool held = false; bool waiting() const { return held; } void clear() { held = false; } };
@SCHEDULED_SETTING@
class MyMesh {
public:
  RadioPrefs _prefs;
  CLI _cli;
  Radio radio; Radio* _radio = &radio;
  uint32_t last_meshcore_rx = 0;
  uint32_t getLastMeshCoreRecvMillis() const { return last_meshcore_rx; }
  RTC rtc;
  Barrier temp_radio_reply_barrier;
  uint32_t primary_radio_mutation_generation = 0, radio_reply_deadline = 0;
  bool primary_radio_mutation_starts_temp = false;
  bool radio_reply_secondary = false;
  mesh::RxInactivityWatchdog rx_inactivity_watchdog;
  mesh::RepeaterRadioTiming radio_timing;
  ScheduledRadioSetting scheduled_radio_settings[MAX_SCHEDULED_RADIO_SETTINGS]{};
  bool schedule_save_ok = true, schedule_clock_ready = true;
  unsigned schedule_writes = 0;
  bool saveScheduledRadioSettings(int = -1, const ScheduledRadioSetting* = nullptr, const uint8_t* = nullptr) {
    ++schedule_writes; return schedule_save_ok;
  }
  bool scheduledRadioClockReady() const { return schedule_clock_ready; }
  uint64_t uptime_millis = 1;
  uint32_t last_millis = 1;
  uint32_t next_local_advert = 0, next_flood_advert = 0;
  mesh::StaggeredFloodAdvert radio2_flood_advert;
  bool saved_radio_apply_pending = false, temp_radio_handoff_pending = false;
  bool temp_radio_applied = false, scheduled_temp_radio_started = false;
  uint32_t next_scheduled_radio_time = 0, next_scheduled_radio_check_at = 0;
  uint32_t scheduled_temp_radio_end_time = 0, scheduled_temp_radio_end_check_at = 0;
  bool scheduled_temp_radio_end_check_final = false;
  uint32_t scheduled_radio_retry_at = 0;
  uint32_t scheduled_radio_save_retry_at = 0;
  uint8_t scheduled_radio_retry_failures = 0;
  bool pending_self_advert = false, pending_self_advert_flood = false;
  uint32_t pending_self_advert_delay = 0;
  bool outbound = false, apply_success = true, restore_success = true;
  int saves = 0, applies = 0, restores = 0, local_adverts = 0, flood_adverts = 0;
  int radio2_floods = 0, primary_floods = 0, auto_floods = 0;
  int default_scope = 0;
  mesh::Packet packet;
  MyMesh() {
    _cli.prefs = &_prefs; _cli.saves = &saves;
    radio_driver = {}; now_ms = 1; updateAdvertTimer(); updateFloodAdvertTimer();
  }
  RTC* getRTCClock() const { return const_cast<RTC*>(&rtc); }
  uint32_t futureMillis(uint32_t delay) const { return now_ms + delay; }
  bool millisHasNowPassed(uint32_t deadline) const { return (int32_t)(now_ms - deadline) >= 0; }
  bool hasOutbound() const { return outbound; }
  bool hasStartedScheduledTempRadio() const { return scheduled_temp_radio_started; }
  bool applyRadioParams(float, float, uint8_t, uint8_t, uint16_t = 0, bool temporary = false) {
    if (temporary) { ++applies; return apply_success; }
    ++restores; return restore_success;
  }
  bool applySavedRadioParams();
  bool isValidScheduledRadioParams(float, float, uint8_t, uint8_t) { return true; }
  void savePrefs() { ++saves; }
  int getScheduledRadioSettingIndex(bool, int slot) const { return slot + 1; }
  void formatScheduledRadioDuration(char* dest, size_t size, uint32_t when) const {
    snprintf(dest, size, "%lus", (unsigned long)(when - rtc.now));
  }
  void appendTempRadioTimingNote(char* reply, size_t size, uint32_t seconds) const {
    mesh::RepeaterRadioTiming::appendTempWatchdogNote(reply, size, seconds);
  }
  void advance(uint32_t seconds) {
    now_ms += seconds * 1000UL;
    uptime_millis += (uint64_t)seconds * 1000UL;
    last_millis = now_ms;
    rtc.now += seconds;
  }
  mesh::Packet* createSelfAdvert() { packet = {}; return &packet; }
  void sendFloodScoped(int, mesh::Packet* p, uint32_t, int) {
    ++flood_adverts;
    if (p->tx_radio == mesh::RADIO_TX_SECONDARY) { assert(p->radio_profile == 1 && p->radio_local); ++radio2_floods; }
    if (p->tx_radio == mesh::RADIO_TX_PRIMARY) { assert(p->radio_profile == 0); ++primary_floods; }
    if (p->tx_radio == mesh::RADIO_TX_AUTO) { assert(p->radio_profile == 0); ++auto_floods; }
  }
  void sendZeroHop(mesh::Packet*) { ++local_adverts; }
  void sendSelfAdvertisementNow(uint32_t, bool) {}
  void checkBatteryAlert() {}
  void expireRecentRepeatersIfDue() {}
  void checkRxInactivityWatchdog();
  void setTempRadioTiming(uint32_t);
  void updateAdvertTimer();
  void updateFloodAdvertTimer();
  bool radio2FloodAdvertEligible() const;
  @ADVERT_CALLBACK@
  void queueSavedRadioApply();
  void refreshScheduledRadioState();
  void processScheduledRadioSettings(bool tx_gap = false);
  void applyTempRadioParams(float, float, uint8_t, uint8_t, int, uint16_t = 0);
  bool scheduleNormalRadio();
  bool isTempRadioPending() const;
  void clearScheduledRadioSetting(int, bool);
  int findFreeScheduledRadioSlot() const;
  int countScheduledRadioSettings(bool) const;
  bool scheduledRadioConflicts(bool, uint32_t, uint32_t) const;
  void addScheduledRadioParams(bool, float, float, uint8_t, uint8_t, uint32_t, uint32_t, char*, uint16_t = 0);
  void servicePostMeshLoop();
};
@METHODS@
static constexpr uint32_t HOUR = 3600;
static void startTemp(MyMesh& m, int minutes) {
  m.applyTempRadioParams(910, 250, 5, 5, minutes);
  m.advance(2);
  m.servicePostMeshLoop();
  assert(m.temp_radio_applied);
}
int main() {
  {
    MyMesh m;
    assert(!m.isTempRadioPending());
    m.applyTempRadioParams(910.539978f, 62.5f, 7, 5, 30);
    assert(m.isTempRadioPending());
    m.advance(1);m.processScheduledRadioSettings();
    assert(m.isTempRadioPending() && m.applies==0);
    m.apply_success=false;
    m.advance(1);m.processScheduledRadioSettings();
    assert(m.isTempRadioPending() && !m.temp_radio_applied);
    m.apply_success=true;
    m.advance(1);m.processScheduledRadioSettings();
    assert(!m.isTempRadioPending() && m.temp_radio_applied);
    m.applyTempRadioParams(911, 125, 8, 5, 30);
    assert(!m.isTempRadioPending()); // keep reporting the old live tuple
    m.scheduleNormalRadio();
    assert(!m.isTempRadioPending());
  }
  for (uint32_t start : {100U, 0xFFFFFC18U, 0xFFFFF830U}) {
    MyMesh m;
    now_ms = start;
    m._cli._primary_radio_apply_at = now_ms + 2000;
    if (!m._cli._primary_radio_apply_at) m._cli._primary_radio_apply_at = 1;
    m.scheduleNormalRadio();
    m.processScheduledRadioSettings(true);
    assert(m.restores == 0 && m.saved_radio_apply_pending);
    now_ms = start + 1999;
    m.processScheduledRadioSettings(true); // A TX gap cannot bypass the delay.
    assert(m.restores == 0);
    now_ms = start + 2001;
    m.temp_radio_reply_barrier.held = true;
    m.processScheduledRadioSettings(true);
    assert(m.restores == 0); // Even after 2s, let the exact reply finish.
    m.temp_radio_reply_barrier.held = false;
    m.processScheduledRadioSettings(true);
    assert(m.restores == 1 && !m.saved_radio_apply_pending);
  }

  for (unsigned failure = 0; failure <
#ifdef USE_LR2021
      4
#else
      3
#endif
      ; ++failure) {
    // A failure at any independent hardware step retains the saved recovery
    // work and its backoff until the complete configuration succeeds.
    MyMesh m;
    if (failure == 0) radio_driver.gain_success = false;
    if (failure == 1) m.restore_success = false;
    if (failure == 2) radio_driver.power_success = false;
    if (failure == 3) radio_driver.side_detector_success = false;
    m.queueSavedRadioApply();
    m.processScheduledRadioSettings();
    assert(m.saved_radio_apply_pending && m.scheduled_radio_retry_at);
    const unsigned gain_calls = radio_driver.gain_calls;
    const unsigned power_calls = radio_driver.power_calls;
    const unsigned restores = m.restores;
    for (unsigned i = 0; i < 10; ++i) m.processScheduledRadioSettings();
    assert(radio_driver.gain_calls == gain_calls);
    assert(radio_driver.power_calls == power_calls && m.restores == (int)restores);
    radio_driver.gain_success = radio_driver.power_success = true;
    radio_driver.side_detector_success = true;
    m.restore_success = true;
    m.advance(1); m.processScheduledRadioSettings();
    assert(!m.saved_radio_apply_pending && !m.scheduled_radio_retry_at);
    assert(radio_driver.active_gain == m._prefs.rx_boosted_gain);
    assert(radio_driver.active_power == m._prefs.tx_power_dbm);
  }
  { // Queue pressure must not postpone settings past a completed TX gap.
    MyMesh m;
    m.queueSavedRadioApply(); m.outbound = true;
    m.processScheduledRadioSettings();
    assert(m.saved_radio_apply_pending && m.scheduled_radio_retry_at);
    assert(!m.scheduled_radio_retry_failures && !m.restores);
    m.processScheduledRadioSettings(true);
    assert(!m.saved_radio_apply_pending && !m.scheduled_radio_retry_at);
    assert(m.restores == 1);
  }
  { // A later failed due entry must not undo an earlier durable change.
    MyMesh m;
    char reply[160];
    m.addScheduledRadioParams(false, 911, 250, 5, 5, m.rtc.now + 2, 0, reply, 48);
    m.addScheduledRadioParams(false, 912, 125, 6, 6, m.rtc.now + 3, 0, reply, 80);
    m._cli.fail_on_save = 2;
    m.advance(3); m.servicePostMeshLoop();
    assert(m._cli.save_attempts == 2 && m.saves == 1);
    assert(m.countScheduledRadioSettings(false) == 1);
    assert(m._prefs.freq == 911 && m._cli.saved_preamble == 48);
    assert(!m.saved_radio_apply_pending);
    m.advance(60); m.servicePostMeshLoop();
    assert(m._cli.save_attempts == 3 && m.saves == 2);
    assert(m.countScheduledRadioSettings(false) == 0);
    assert(m._prefs.freq == 912 && m._cli.saved_preamble == 80);
    assert(!m.saved_radio_apply_pending);
  }
  { // Radios without boosted gain must not become stuck in recovery.
    MyMesh m;
    radio_driver.gain_supported = false;
    radio_driver.gain_success = false;
    m.queueSavedRadioApply();
    m.processScheduledRadioSettings();
    assert(!m.saved_radio_apply_pending && radio_driver.gain_calls == 0);
    assert(radio_driver.active_power == m._prefs.tx_power_dbm);
  }
  { // Boot uses the same complete apply result to arm recovery.
    MyMesh m;
    radio_driver.power_success = false;
    m.saved_radio_apply_pending = !m.applySavedRadioParams();
    assert(m.saved_radio_apply_pending);
    radio_driver.power_success = true;
    m.processScheduledRadioSettings();
    assert(!m.saved_radio_apply_pending);
  }
#if defined(USE_LR2021)
  { // Saved valid extras are staged while radio2 scans and remain available
    // when the primary returns to a single profile.
    MyMesh m;
    m._prefs.extra_sf[0] = 8;
    radio_driver.secondary_enabled = true;
    assert(m.applySavedRadioParams());
    assert(m._prefs.extra_sf[0] == 8 && radio_driver.side_detector_count == 1);
    assert(m.saves == 0 && radio_driver.side_detector_calls == 1);
    radio_driver.secondary_enabled = false;
    assert(m.applySavedRadioParams());
    assert(m._prefs.extra_sf[0] == 8 && radio_driver.side_detector_calls == 2);
  }
  { // Previously accepted invalid detectors are removed before primary setup,
    // including when radio2 is enabled; failed hardware cleanup does not save.
    MyMesh m;
    m._prefs.sf = 10;
    m._prefs.extra_sf[0] = 11; m._prefs.extra_sf[1] = 12;
    radio_driver.secondary_enabled = true;
    radio_driver.side_detector_success = false;
    assert(!m.applySavedRadioParams());
    assert(m._prefs.extra_sf[0] == 11 && m._prefs.extra_sf[1] == 12);
    assert(m.saves == 0 && m.restores == 0);
    radio_driver.side_detector_success = true;
    assert(m.applySavedRadioParams());
    assert(m._prefs.extra_sf[0] == 0 && m._prefs.extra_sf[1] == 0);
    assert(m.saves == 1 && m.restores == 1);
  }
#endif
  { // Expiring one scheduled lease must retain a later temporary entry.
    MyMesh m;
    char reply[160];
    m.addScheduledRadioParams(true, 910, 250, 5, 5, m.rtc.now + 2, m.rtc.now + 62, reply);
    m.addScheduledRadioParams(true, 911, 250, 5, 5, m.rtc.now + 122, m.rtc.now + 182, reply);
    assert(m.countScheduledRadioSettings(true) == 2);
    m.advance(2); m.servicePostMeshLoop(); assert(m.temp_radio_applied);
    m.advance(60); m.servicePostMeshLoop();
    assert(m.countScheduledRadioSettings(true) == 1 && !m.temp_radio_applied);
    m.advance(60); m.servicePostMeshLoop(); assert(m.temp_radio_applied);
    const auto before = m.primary_radio_mutation_generation;
    m.queueSavedRadioApply();
    assert(m.primary_radio_mutation_generation != before);
  }
  for (bool rollover : {false, true}) {
    MyMesh m;
    if (rollover) { now_ms = UINT32_MAX - 30000; m.last_millis = now_ms; }
    char reply[160];
    m.addScheduledRadioParams(false, 912.5, 250, 5, 5, m.rtc.now + 2, 0, reply, 48);
    assert(!strncmp(reply, "OK", 2));
    m._cli.save_success = false;
    m.advance(2); m.servicePostMeshLoop();
    assert(m._cli.save_attempts == 1 && m.saves == 0);
    assert(m.next_scheduled_radio_check_at == m.scheduled_radio_save_retry_at);
    assert(m._prefs.freq == 909.5f && m._cli.saved_preamble == 0);
    assert(m.countScheduledRadioSettings(false) == 1);
    for (unsigned i = 0; i < 10; ++i) m.servicePostMeshLoop();
    assert(m._cli.save_attempts == 1); // storage backoff survives the scheduler's cleanup
    m._cli.save_success = true;
    m.advance(59); m.servicePostMeshLoop();
    assert(m._cli.save_attempts == 1);
    m.advance(1); m.servicePostMeshLoop();
    assert(m._cli.save_attempts == 2 && m.saves == 1);
    assert(m._prefs.freq == 912.5f && !m.saved_radio_apply_pending);
    assert(m._cli.saved_preamble == 48 && m.countScheduledRadioSettings(false) == 0);
  }
  { // Backing off a failed permanent save must not delay temporary start/end.
    MyMesh m;
    char reply[160];
    m.addScheduledRadioParams(false, 912.5, 250, 5, 5, m.rtc.now + 2, 0, reply, 48);
    m.addScheduledRadioParams(true, 911.5, 250, 5, 5, m.rtc.now + 30, m.rtc.now + 90, reply, 80);
    m._cli.save_success = false;
    m.advance(2); m.servicePostMeshLoop();
    assert(m._cli.save_attempts == 1);
    m.advance(28); m.servicePostMeshLoop();
    assert(m.temp_radio_applied && m.radio_timing.isTemporary());
    assert(m._cli.save_attempts == 1);
    m.advance(60); m.servicePostMeshLoop();
    assert(!m.temp_radio_applied && !m.radio_timing.isTemporary());
    assert(m._prefs.freq == 909.5f);
  }
  { // Pending schedules do not change current timings, even on an apply failure.
    MyMesh m;
    const uint32_t normal_local = m.next_local_advert;
    char reply[160];
    m.addScheduledRadioParams(true, 910, 250, 5, 5, m.rtc.now + 60,
                              m.rtc.now + 60 + 24 * HOUR, reply);
    assert(strstr(reply, "1440 mins (1d0h0m); rx.watchdog=12hours"));
    assert(!m.radio_timing.isTemporary());
    assert(m.next_local_advert == normal_local);
    m.apply_success = false;
    m.advance(60); m.servicePostMeshLoop();
    assert(!m.radio_timing.isTemporary());
    m.apply_success = true;
    m.advance(1); m.servicePostMeshLoop();
    assert(m.radio_timing.tempDuration() == 24 * HOUR);
    assert(m.next_local_advert == now_ms + HOUR * 1000);
    assert(m.next_flood_advert == now_ms + 3 * HOUR * 1000);
    assert(m.saves == 0);
    assert(m._prefs.advert_interval == 60 && m._prefs.flood_advert_interval == 24);
  }
  { // The exact-reply barrier must still delay activation and its overrides.
    MyMesh m;
    m.applyTempRadioParams(910, 250, 5, 5, 1440);
    m.temp_radio_reply_barrier.held = true;
    m.advance(3); m.servicePostMeshLoop();
    assert(!m.radio_timing.isTemporary());
    m.temp_radio_reply_barrier.clear();
    m.advance(1); m.servicePostMeshLoop();
    assert(m.radio_timing.tempDuration() == 24 * HOUR);
  }
  { // Both adverts are sent at hour three; hourly local adverts cannot vanish.
    MyMesh m; startTemp(m, 1440);
    for (int hour = 1; hour <= 6; ++hour) { m.advance(HOUR); m.servicePostMeshLoop(); }
    assert(m.local_adverts == 6 && m.flood_adverts == 2);
    assert(m._cli.board.reboots == 0 && m.saves == 0);
  }
  { // A short session keeps the normal flood setting, including disabled.
    MyMesh m;
    m._prefs.flood_advert_interval = 0;
    m._prefs.advert_interval = 0;
    startTemp(m, 180);
    assert(m.next_flood_advert == 0);
    assert(m.radio_timing.watchdogMillis(true) == 0);
    m.advance(HOUR); m.servicePostMeshLoop();
    assert(m.local_adverts == 1 && m.flood_adverts == 0);
    m.advance(2 * HOUR); m.servicePostMeshLoop();
    assert(!m.radio_timing.isTemporary());
    assert(m.next_local_advert == 0 && m.next_flood_advert == 0);
    assert(m.radio_timing.watchdogMillis(true) == 24 * HOUR * 1000);
  }
  { // At exactly 12 hours, expiry wins over the temporary watchdog deadline.
    MyMesh m; startTemp(m, 720);
    m.advance(12 * HOUR); m.servicePostMeshLoop();
    assert(!m.radio_timing.isTemporary());
    assert(m._cli.board.reboots == 0);
    m.advance(24 * HOUR); m.servicePostMeshLoop();
    assert(m._cli.board.reboots == 1);
  }
  { // A longer session really does reboot after a 12-hour no-RX window.
    MyMesh m; startTemp(m, 1440);
    m.advance(12 * HOUR); m.servicePostMeshLoop();
    assert(m._cli.board.reboots == 1);
  }
  { // Replacing an active session retains old policy until the new tuple applies.
    MyMesh m; startTemp(m, 1440);
    m.applyTempRadioParams(911, 250, 5, 5, 60);
    assert(m.radio_timing.tempDuration() == 24 * HOUR);
    m.advance(2); m.servicePostMeshLoop();
    assert(m.radio_timing.tempDuration() == HOUR);
    assert(m.radio_timing.watchdogMillis(true) == 0);
  }
  { // Failed restoration must not leave a short session's watchdog disabled.
    MyMesh m; startTemp(m, 60);
    m.restore_success = false;
    m.advance(HOUR); m.servicePostMeshLoop();
    assert(m.temp_radio_applied); // hardware restoration is still pending
    assert(!m.radio_timing.isTemporary());
    assert(m.radio_timing.watchdogMillis(true) == 24 * HOUR * 1000);
    m.restore_success = true;
    m.advance(1); m.servicePostMeshLoop();
    assert(!m.temp_radio_applied && m.saves == 0);
  }
  { // Manual cancellation restores saved timings without saving temp overrides.
    MyMesh m; startTemp(m, 1440);
    assert(m.scheduleNormalRadio());
    assert(!m.radio_timing.isTemporary());
    m.servicePostMeshLoop();
    assert(!m.temp_radio_applied && m.saves == 0);
    assert(m.next_local_advert == now_ms + 2 * HOUR * 1000);
    assert(m.next_flood_advert == now_ms + 24 * HOUR * 1000);
  }
  { // Deleting an active scheduled entry has the same restoration behavior.
    MyMesh m; startTemp(m, 1440);
    m.clearScheduledRadioSetting(0, true);
    assert(!m.radio_timing.isTemporary());
    m.servicePostMeshLoop();
    assert(!m.temp_radio_applied && m.saves == 0);
  }
  { // Adjacent scheduled windows adopt the new duration at the boundary.
    MyMesh m;
    char reply[160];
    uint32_t start = m.rtc.now + 2;
    m.addScheduledRadioParams(true, 910, 250, 5, 5, start, start + HOUR, reply);
    m.addScheduledRadioParams(true, 911, 250, 5, 5, start + HOUR, start + 25 * HOUR, reply);
    m.advance(2); m.servicePostMeshLoop();
    assert(m.radio_timing.tempDuration() == HOUR);
    m.advance(HOUR); m.servicePostMeshLoop();
    assert(m.radio_timing.tempDuration() == 24 * HOUR);
    assert(m._cli.board.reboots == 0 && m.saves == 0);
  }
  { // Raw driver receptions must not keep the whole-board watchdog alive.
    MyMesh m; m.servicePostMeshLoop();
    m.advance(23 * HOUR);
    m.radio.last_rx = now_ms;
    m.servicePostMeshLoop();
    m.advance(HOUR);
    m.radio.last_rx = now_ms;
    m.servicePostMeshLoop();
    assert(m._cli.board.reboots == 1);
  }
  { // A parsed MeshCore reception moves the actual repeater reboot deadline.
    MyMesh m; m.servicePostMeshLoop();
    m.advance(23 * HOUR);
    m.last_meshcore_rx = now_ms;
    m.servicePostMeshLoop();
    m.advance(HOUR); m.servicePostMeshLoop();
    assert(m._cli.board.reboots == 0);
    m.advance(23 * HOUR); m.servicePostMeshLoop();
    assert(m._cli.board.reboots == 1);
  }
  { // Both profiles use the same flood period, staggered by half a cycle.
    MyMesh m;
    m._prefs.rx_watchdog_enabled = false;
    m._prefs.advert_interval = 0; m.updateAdvertTimer();
    m._prefs.flood_advert_interval = 12;
    m.radio.config.secondary.mode = mesh::RadioProfileMode::RxTx;
    m.radio.config.cross = mesh::RadioCrossMode::On;
    m.updateFloodAdvertTimer();
    m.advance(6 * HOUR); m.servicePostMeshLoop();
    assert(m.radio2_floods == 1 && m.primary_floods == 0);
    m.advance(6 * HOUR); m.servicePostMeshLoop();
    assert(m.radio2_floods == 1 && m.primary_floods == 1);
    m.advance(6 * HOUR); m.servicePostMeshLoop();
    assert(m.radio2_floods == 2 && m.primary_floods == 1);
    m.advance(6 * HOUR); m.servicePostMeshLoop();
    assert(m.radio2_floods == 2 && m.primary_floods == 2);
  }
  { // Turning on radio2 after a missed midpoint never creates a late burst.
    MyMesh m;
    m._prefs.rx_watchdog_enabled = false;
    m._prefs.advert_interval = 0; m.updateAdvertTimer();
    m._prefs.flood_advert_interval = 12; m.updateFloodAdvertTimer();
    m.advance(7 * HOUR);
    m.radio.config.secondary.mode = mesh::RadioProfileMode::RxTx;
    m.servicePostMeshLoop();
    assert(m.radio2_floods == 0);
    m.advance(5 * HOUR); m.servicePostMeshLoop();
    m.advance(6 * HOUR); m.servicePostMeshLoop();
    assert(m.primary_floods == 1 && m.radio2_floods == 1);
  }
  { // Disabling the setting only suppresses radio2; turning it on just after
    // the missed midpoint does not replay a stale advert.
    MyMesh m;
    m._prefs.rx_watchdog_enabled = false;
    m._prefs.advert_interval = 0; m.updateAdvertTimer();
    m._prefs.flood_advert_interval = 12;
    m.radio.config.secondary.mode = mesh::RadioProfileMode::RxTx;
    m.updateFloodAdvertTimer();
    m.advance(5 * HOUR); m._prefs.radio2_flood_advert_disabled = 0xA5;
    m.onRadio2FloodAdvertChanged(false); // no loop while the setting is off
    m.advance(HOUR + 1); m._prefs.radio2_flood_advert_disabled = 0;
    m.onRadio2FloodAdvertChanged(true); m.servicePostMeshLoop();
    assert(m.radio2_floods == 0 && m.primary_floods == 0);
    m.advance(6 * HOUR - 1); m.servicePostMeshLoop();
    assert(m.radio2_floods == 0 && m.primary_floods == 1);
    m.advance(6 * HOUR); m.servicePostMeshLoop();
    assert(m.radio2_floods == 1 && m.primary_floods == 1);
  }
  { // Disabled staggered adverts retain the normal cross/fan-out policy.
    MyMesh m;
    m._prefs.rx_watchdog_enabled = false;
    m._prefs.advert_interval = 0; m.updateAdvertTimer();
    m._prefs.flood_advert_interval = 12;
    m._prefs.radio2_flood_advert_disabled = 0xA5;
    m.radio.config.secondary.mode = mesh::RadioProfileMode::RxTx;
    m.radio.config.cross = mesh::RadioCrossMode::On;
    m.updateFloodAdvertTimer();
    m.advance(6 * HOUR); m.servicePostMeshLoop();
    assert(m.flood_adverts == 0);
    m.advance(6 * HOUR); m.servicePostMeshLoop();
    assert(m.flood_adverts == 1 && m.auto_floods == 1);
    assert(m.primary_floods == 0 && m.radio2_floods == 0);
  }
  { // RX-only secondary and disabled primary flood never transmit on radio2.
    MyMesh m;
    m._prefs.rx_watchdog_enabled = false;
    m._prefs.advert_interval = 0; m.updateAdvertTimer();
    m.radio.config.secondary.mode = mesh::RadioProfileMode::Rx;
    m.radio.config.cross = mesh::RadioCrossMode::Off;
    m._prefs.flood_advert_interval = 12; m.updateFloodAdvertTimer();
    m.advance(6 * HOUR); m.servicePostMeshLoop();
    m.advance(6 * HOUR); m.servicePostMeshLoop();
    assert(m.radio2_floods == 0 && m.primary_floods == 1);
    m.radio.config.secondary.mode = mesh::RadioProfileMode::RxTx;
    m._prefs.flood_advert_interval = 0; m.updateFloodAdvertTimer();
    m.advance(6 * HOUR); m.servicePostMeshLoop();
    assert(m.radio2_floods == 0 && m.primary_floods == 1);
  }
  { // TempRadio's effective three-hour flood period is staggered at 90 minutes.
    MyMesh m;
    m._prefs.rx_watchdog_enabled = false;
    m.radio.config.secondary.mode = mesh::RadioProfileMode::RxTx;
    m.radio.config.cross = mesh::RadioCrossMode::Off;
    startTemp(m, 1440);
    m.advance(90 * 60); m.servicePostMeshLoop();
    assert(m.radio2_floods == 1 && m.primary_floods == 0);
    m.advance(90 * 60); m.servicePostMeshLoop();
    assert(m.radio2_floods == 1 && m.primary_floods == 1);
  }
  puts("Production scheduler, storage-backoff, watchdog and advert scenarios passed");
}
'''
HARNESS = HARNESS.replace("@SCHEDULED_SETTING@", SCHEDULED_SETTING)
HARNESS = HARNESS.replace("@UPTIME_DELTA@", method(
    (ROOT / "src/helpers/ArduinoHelpers.h").read_text(), "inline uint32_t uptimeDeltaMillis("))

CLI_HARNESS = r'''
#include <cassert>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <helpers/RepeaterRadioTiming.h>
#include <helpers/CLICommandUtils.h>
#include <helpers/RadioProfileCommandUtils.h>
namespace mesh {
struct RadioProfileCLI {
  static bool parseSuffix(const char* input, unsigned fields, char* legacy, size_t size, uint16_t& preamble) {
    return cli::parseRadioPreambleSuffix(input, fields, legacy, size, preamble);
  }
  bool acceptsPrimary(float, float, uint8_t, uint8_t, uint16_t) { return true; }
  void appendPrimaryChirpWarning(char*, size_t, uint8_t, float, uint16_t) const {}
};
class Utils { public: static int parseTextParts(char*, const char*[], int, char separator=','); };
@PARTS@
}
@PARSERS@
struct RTC { uint32_t getCurrentTime() const { return 1789160000UL; } } rtc;
RTC* getRTCClock() { return &rtc; }
struct Callbacks {
  int calls = 0;
  bool idle = true;
  uint32_t duration = 0;
  void applyTempRadioParams(float, float, uint8_t, uint8_t, int minutes, uint16_t) {
    ++calls; duration = (uint32_t)minutes * 60;
  }
  bool tryApplyIdleTempRadioParams(float f, float b, uint8_t s, uint8_t c, int m, uint16_t p) {
    if (!idle) return false;
    applyTempRadioParams(f,b,s,c,m,p); return true;
  }
  void appendTempRadioTimingNote(char* reply, size_t size, uint32_t seconds) {
    mesh::RepeaterRadioTiming::appendTempWatchdogNote(reply, size, seconds);
  }
} callbacks;
void appendRxPowerSavingAdjustmentNote(char*, const void*, uint8_t, float, uint16_t) {}
void handle(const char* command, char* reply) {
  mesh::RadioProfileCLI _radio_profiles;
  @ACCEPT_PRIMARY@
  char tmp[160];
  Callbacks* _callbacks = &callbacks;
  const void* _prefs = nullptr;
  if (false) {
  @BRANCH@
  }
}
int main() {
  struct Reply { char text[160]; char guard = '!'; } reply;
  handle("tempradio 910,250,5,5,1440", reply.text);
  assert(!strcmp(reply.text, "OK - temp params for 1440 mins (1d0h0m); applying in 2s; rx.watchdog=12hours"));
  assert(!strncmp(reply.text, "OK - temp params for ", 21)); // exact reply-barrier marker
  handle("tempradio 910,250,5,4,90", reply.text);
  assert(!strcmp(reply.text, "OK - temp params for 90 mins (0d1h30m); applying in 2s; rx.watchdog=off (temp<12hours)"));
  assert(callbacks.calls == 2 && callbacks.duration == 5400);
  for (const char* minutes : {"0", "-1", "12oops", "1.5", "4294967295", "4294967296"}) {
    char command[100];
    snprintf(command, sizeof(command), "tempradio 910,250,5,5,%s", minutes);
    handle(command, reply.text);
    assert(!strcmp(reply.text, "Error, invalid params"));
    assert(callbacks.calls == 2);
  }
  for (const char* command : {"tempradio 910,250,261,5,30",
      "tempradio 910,250,7,261,30", "tempradio 910,250,0,5,30",
      "tempradio 910,250,7,3,30", "tempradio 149,250,7,5,30",
      "tempradio 910,123,7,5,30"}) {
    handle(command, reply.text);
    assert(!strcmp(reply.text, "Error, invalid params") && callbacks.calls == 2);
  }
  assert(reply.guard == '!');
#if defined(NRF52_PLATFORM)
  handle("tempradio.ifidle 910,250,5,5,30,32", reply.text);
  assert(!strncmp(reply.text,"OK - temp params for ",21) && callbacks.calls == 3);
  callbacks.idle = false;
  handle("tempradio.ifidle 910,250,5,5,30", reply.text);
  assert(!strcmp(reply.text,"Error: radio not idle") && callbacks.calls == 3);
#else
  strcpy(reply.text,"unhandled");
  handle("tempradio.ifidle 910,250,5,5,30", reply.text);
  assert(!strcmp(reply.text,"unhandled") && callbacks.calls == 2);
#endif
  puts("production TempRadio replies and duration validation passed");
}
'''


HARNESS = HARNESS.replace("@PRIMARY_READY@", method(
    (ROOT / "src/helpers/CommonCLI.cpp").read_text(),
    "bool CommonCLI::primaryRadioApplyReady(").replace("CommonCLI::", "")
    .replace("bool reply_idle)", "bool reply_idle=true)"))

class RepeaterRadioTimingIntegrationTest(unittest.TestCase):
    def compile_and_run(self, source):
        with tempfile.TemporaryDirectory(prefix="meshcore-temp-timing-") as temp:
            cpp = Path(temp) / "test.cpp"
            exe = Path(temp) / ("test.exe" if os.name == "nt" else "test")
            cpp.write_text(source, encoding="utf-8")
            subprocess.run([os.environ.get("CXX", "g++"), "-std=c++17", "-I", str(ROOT / "src"),
                            str(cpp), "-o", str(exe)], check=True)
            subprocess.run([str(exe)], check=True)

    def test_actual_schedule_rows_are_32_bytes_with_aligned_full_width_fields(self):
        self.compile_and_run(r'''
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <type_traits>
@SETTING@
static_assert(sizeof(ScheduledRadioSetting) == 32, "schedule padding increased");
static_assert(alignof(ScheduledRadioSetting) >= alignof(uint64_t), "unaligned deadline");
static_assert(offsetof(ScheduledRadioSetting, hard_end_uptime_millis) == 0, "deadline moved");
static_assert(offsetof(ScheduledRadioSetting, freq) % alignof(float) == 0, "unaligned frequency");
static_assert(offsetof(ScheduledRadioSetting, bw) % alignof(float) == 0, "unaligned bandwidth");
static_assert(offsetof(ScheduledRadioSetting, start_time) % alignof(uint32_t) == 0, "unaligned start");
static_assert(offsetof(ScheduledRadioSetting, end_time) % alignof(uint32_t) == 0, "unaligned end");
static_assert(offsetof(ScheduledRadioSetting, preamble) % alignof(uint16_t) == 0, "unaligned preamble");
static_assert(std::is_standard_layout<ScheduledRadioSetting>::value, "schedule layout changed");
static_assert(std::is_trivially_copyable<ScheduledRadioSetting>::value, "schedule copies changed");
int main() {
  ScheduledRadioSetting rows[6]{};
  static_assert(sizeof(rows) == 192, "all six schedules must retain their capacity");
  assert(rows[0].preamble == 0 && !rows[0].active && !rows[0].temporary && !rows[0].started);
  rows[0].hard_end_uptime_millis = 0xFEDCBA9876543210ULL;
  rows[0].freq = 911.150f; rows[0].bw = 250;
  rows[0].start_time = 0xFFFFFFFEUL; rows[0].end_time = 0xFFFFFFFFUL;
  rows[0].preamble = 65535; rows[0].sf = 12; rows[0].cr = 8;
  rows[0].active = rows[0].temporary = rows[0].started = true;
  rows[5] = rows[0];
  assert(rows[5].hard_end_uptime_millis == 0xFEDCBA9876543210ULL);
  assert(rows[5].freq == 911.150f && rows[5].bw == 250);
  assert(rows[5].start_time == 0xFFFFFFFEUL && rows[5].end_time == 0xFFFFFFFFUL);
  assert(rows[5].preamble == 65535 && rows[5].sf == 12 && rows[5].cr == 8);
  assert(rows[5].active && rows[5].temporary && rows[5].started);
}
'''.replace("@SETTING@", SCHEDULED_SETTING))

    def test_production_scheduler_and_services(self):
        source = (ROOT / "examples/simple_repeater/MyMesh.cpp").read_text(encoding="utf-8")
        signatures = [
            "void MyMesh::checkRxInactivityWatchdog()",
            "void MyMesh::setTempRadioTiming(",
            "void MyMesh::updateAdvertTimer()",
            "void MyMesh::updateFloodAdvertTimer()",
            "bool MyMesh::radio2FloodAdvertEligible() const",
            "void MyMesh::queueSavedRadioApply()",
            "bool MyMesh::applySavedRadioParams()",
            "void MyMesh::refreshScheduledRadioState()",
            "void MyMesh::processScheduledRadioSettings(bool tx_gap)",
            "void MyMesh::applyTempRadioParams(",
            "bool MyMesh::scheduleNormalRadio()",
            "bool MyMesh::isTempRadioPending() const",
            "void MyMesh::clearScheduledRadioSetting(",
            "int MyMesh::findFreeScheduledRadioSlot() const",
            "int MyMesh::countScheduledRadioSettings(",
            "bool MyMesh::scheduledRadioConflicts(",
            "void MyMesh::addScheduledRadioParams(",
        ]
        methods = "\n".join(method(source, signature) for signature in signatures)
        post = method(source, "void __attribute__((noinline)) MyMesh::servicePostMeshLoop()")
        # The remaining service tail handles unrelated MQTT/OTA/peripheral work.
        post = post[:post.index("#if defined(WITH_MQTT_BRIDGE) && defined(OTA_MANIFEST_BASE)")] + "}\n"
        methods += "\n" + post
        for lr2021 in (False, True):
            with self.subTest(lr2021=lr2021):
                defines = "#define USE_LR2021 1\n" if lr2021 else ""
                callback = method((ROOT / "examples/simple_repeater/MyMesh.h").read_text(),
                                  "void onRadio2FloodAdvertChanged(").replace(" override", "")
                self.compile_and_run(defines + HARNESS.replace("@METHODS@", methods)
                                     .replace("@ADVERT_CALLBACK@", callback))

    def test_scheduled_radio_relative_and_absolute_times(self):
        source = (ROOT / "src/helpers/CommonCLI.cpp").read_text(encoding="utf-8")
        parsers = "\n".join(method(source, signature) for signature in [
            "static bool looksUnsignedInteger(", "static const char* skipSpacesConst(",
            "static bool parseUint32Strict(", "static int countSeparatedParts(",
            "static bool parseScheduledRadioArgs(",
        ])
        utils = (ROOT / "src/Utils.cpp").read_text(encoding="utf-8")
        parts = method(utils, "int Utils::parseTextParts(")
        self.compile_and_run(r'''
#include <cassert>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <helpers/CLICommandUtils.h>
struct StrHelper {
  static void strncpy(char* dst, const char* src, size_t n) { snprintf(dst, n, "%s", src); }
};
namespace mesh {
struct Utils { static int parseTextParts(char*, const char*[], int, char); };
@PARTS@
}
@PARSERS@
int main() {
  const uint32_t now = 1700000000;
  float freq, bw; uint8_t sf, cr; uint32_t start, end;
  assert(parseScheduledRadioArgs("910.5,500,8,5,+5,+15", true, freq,bw,sf,cr,start,end,now));
  assert(start == now + 300 && end == now + 900);
  assert(parseScheduledRadioArgs("910.5,500,8,5,1700000300,1700000900", true, freq,bw,sf,cr,start,end,now));
  assert(start == now + 300 && end == now + 900);
  assert(parseScheduledRadioArgs("910.5,500,8,5,1700000300,+15", true, freq,bw,sf,cr,start,end,now));
  assert(start == now + 300 && end == now + 900);
  assert(parseScheduledRadioArgs("910.5,500,8,5,+5", false, freq,bw,sf,cr,start,end,now));
  assert(start == now + 300 && end == 0);
  for (const char* invalid : {"+0", "+", "++1", "+ 1", "-1", "+1.5", "+1x", "+4294967295", "4294967296"}) {
    start = 42;
    assert(!mesh::cli::parseRadioScheduleTime(invalid, now, start));
    assert(start == 42);
  }
  assert(mesh::cli::parseRadioScheduleTime(" +1 ", now, start) && start == now + 60);
  assert(mesh::cli::parseRadioScheduleTime("+1", UINT32_MAX - 60, start) && start == UINT32_MAX);
  assert(!mesh::cli::parseRadioScheduleTime("+1", UINT32_MAX - 59, start));
}
'''.replace("@PARTS@", parts).replace("@PARSERS@", parsers))

    def test_production_cli_replies_and_duration_validation(self):
        source = (ROOT / "src/helpers/CommonCLI.cpp").read_text(encoding="utf-8")
        parsers = "\n".join(method(source, signature) for signature in [
            "static bool looksUnsignedInteger(", "static const char* skipSpacesConst(",
            "static bool parseUint32Strict(", "static bool bwMatches(",
            "static bool isValidLoRaBandwidth(",
        ])
        start = source.index('    } else if (memcmp(command, "tempradio ", 10) == 0')
        end = source.index('    } else if (memcmp(command, "password ", 9) == 0)', start)
        utils = (ROOT / "src/Utils.cpp").read_text(encoding="utf-8")
        parts = method(utils, "int Utils::parseTextParts(")
        harness = (CLI_HARNESS.replace("@PARSERS@", parsers)
                             .replace("@ACCEPT_PRIMARY@", method(source,
                                      "bool CommonCLI::acceptsPrimaryRadioParams(")
                                      .replace("bool CommonCLI::acceptsPrimaryRadioParams",
                                               "auto acceptsPrimaryRadioParams = [&]") + ";")
                             .replace("@BRANCH@", source[start:end])
                             .replace("@PARTS@", parts))
        self.compile_and_run('#define NRF52_PLATFORM 1\n' + harness)
        self.compile_and_run(harness)


if __name__ == "__main__":
    unittest.main()
