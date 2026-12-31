"""Fault-inject actual Room/Sensor saved-radio startup, retry and TempRadio paths."""
from pathlib import Path
import os
import shutil
import subprocess
import tempfile
import unittest

from cpp_source import body


ROOT = Path(__file__).resolve().parents[1]
ROLES = {
    "room": ("examples/simple_room_server/MyMesh.cpp", "MyMesh"),
    "sensor": ("examples/simple_sensor/SensorMesh.cpp", "SensorMesh"),
}


HARNESS = r'''
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <cstring>
#include <helpers/radiolib/LR2021SideDetectorConfig.h>
#include <helpers/RepeaterRadioTiming.h>
#include <helpers/RadioProfileScanHealth.h>
// Negative controls must fail without opening a Windows CRT abort dialog.
#undef assert
#define assert(condition) do { if (!(condition)) { \
  std::fprintf(stderr, "fixture assertion line %u: %s\n", unsigned(__LINE__), #condition); \
  std::exit(91); } } while (false)
#define MESH_DEBUG_PRINTLN(...) ((void)0)
#define MESH_ENABLE_TX_BEACONS 0
#define MESH_ENABLE_CARRIER_TOOLS 0
#define MESH_ENABLE_MORSE_RX 0
#define RADIOLIB_ERR_NONE 0
namespace mesh { enum class RadioParamApplyResult { APPLIED, BUSY, FAILED }; }
using Apply = mesh::RadioParamApplyResult;
static uint32_t now_ms = 100;
#if defined(ESP32_PLATFORM)
static uint32_t millis() { return now_ms; }
#endif
#if defined(MESH_PRIMARY_ESPNOW)
namespace mesh { namespace wireless {
enum { EspNow };
struct State { bool off = false; bool blocked(int) const { return off; } };
State& control() { static State state; return state; }
}}
#endif
template<typename T> T next(std::deque<T>& values, T fallback) {
  if (values.empty()) return fallback;
  T value = values.front(); values.pop_front(); return value;
}
struct Chip { int standby() { return 0; } } chip;
struct Driver {
  struct { mesh::RadioProfileScanHealth scan_health; } _profiles;
  enum { STATE_IDLE, STATE_RX, STATE_TX_WAIT };
  uint8_t state = STATE_IDLE;
  bool receiving = false, pending_irq = false, busy = false, supported = true;
  bool _rx_ps_armed = false, _cw_active = false;
  bool _profile_repair_required = false, _profile_refresh_required = false;
  bool _rx_hold_continuous = false;
  bool _primary_receive_preempt = false;
  void noteReconfigureAdmission(const char*, int16_t) {}
  bool _dbm_valid = true, _dbm_applied = true, _rx_boosted_gain_valid = false;
  bool _rx_boosted_gain_applied = false;
  int8_t _cur_dbm = 7;
  bool _cur_rx_boosted_gain = false;
  unsigned power_commands = 0, gain_commands = 0;
  unsigned side_commands = 0;
  uint8_t side_sfs[4] = {};
  struct Profiles {
    bool active = false;
    bool enabled() const { return active; }
  } profile_state;
  const Profiles* profiles() const { return &profile_state; }
  std::deque<int16_t> power_results;
  std::deque<bool> gain_results;
  std::deque<bool> side_results;
  Chip* _radio = &chip;
  bool _deep_init_pending = false;
  int16_t stopDutyCycleHardware() { return _radio->standby(); }
  bool hasPendingRadioInterrupt() { return pending_irq; }
  bool claimRadioInterrupt() { const bool pending = pending_irq; pending_irq = false; return pending; }
  bool isChipBusy() { return busy; }
  bool isReceivingPacket() { return receiving; }
  void stopReceiveDutyCycle() { _rx_ps_armed = false; }
  void startRecv() { state = STATE_RX; }
  void recalibrateNoiseFloor() {}
  int16_t applyCachedTxPower(int8_t) {
    ++power_commands; return next(power_results, int16_t(0));
  }
  bool supportsRxBoostedGainMode() { return supported; }
  bool applyRxBoostedGainMode(bool) {
    assert(supported); ++gain_commands; return next(gain_results, true);
  }
  bool setRxBoostedGainMode(bool);
  Apply trySetRxBoostedGainMode(bool);
  bool supportsRxPowerSaving() { return true; }
  uint8_t beginReconfigure();
  void endReconfigure(bool);
  bool setTxPower(int8_t);
  bool isTxPowerValid(int8_t) const { return true; }
  mesh::RadioParamApplyResult trySetTxPower(int8_t);
  bool configSideDetectors(const uint8_t* sfs, uint8_t count, float) {
    ++side_commands;
    const uint8_t resume = beginReconfigure();
    if (resume > 1) return false;
    const bool accepted = next(side_results, true);
    if (accepted) {
      memset(side_sfs, 0, sizeof(side_sfs));
      if (count) memcpy(side_sfs, sfs, count);
    }
    endReconfigure(resume);
    return accepted;
  }
} radio_driver;
@WRAPPER_METHODS@
struct Prefs {
  float freq = 915.125f, bw = 250;
  uint8_t sf = 9, cr = 6;
  int8_t tx_power_dbm = 17;
  bool rx_boosted_gain = true, rx_powersaving_enabled = false;
  uint8_t rx_ps_level = 0, rx_ps_preamble = 32;
  uint32_t rx_ps_rx_us = 1234, rx_ps_sleep_us = 5678;
  uint8_t extra_sf[4] = {10, 0, 0, 0};
#if defined(ESP32_PLATFORM)
  uint8_t disable_fwd = 1, rx_watchdog_enabled = 1;
#endif
};
struct Profiles {
  float live_freq = 906.5f, live_bw = 125;
  uint8_t live_sf = 7, live_cr = 5;
  unsigned calls = 0;
  bool receive_after_tuple = false, had_timings = false;
  uint32_t rx_us = 0, sleep_us = 0;
  std::deque<Apply> results;
  uint16_t primaryPreamble() { return 32; }
  Apply applyPrimary(float freq, float bw, uint8_t sf, uint8_t cr,
                     bool, uint16_t, const uint32_t* timings) {
    ++calls;
    const Apply result = next(results, Apply::APPLIED);
    if (result != Apply::APPLIED) return result;
    const uint8_t resume = radio_driver.beginReconfigure();
    if (resume > 1) return Apply::BUSY;
    live_freq = freq; live_bw = bw; live_sf = sf; live_cr = cr;
    had_timings = timings != nullptr;
    if (timings) { rx_us = timings[0]; sleep_us = timings[1]; }
    radio_driver.endReconfigure(resume);
    // A packet can start after tuple application resumes an existing receiver.
    if (receive_after_tuple && radio_driver.state == Driver::STATE_RX)
      radio_driver.receiving = true;
    return Apply::APPLIED;
  }
};
struct CommonCLI {
  Profiles profiles;
#if defined(ESP32_PLATFORM)
  struct Board { unsigned reboots = 0; void reboot() { ++reboots; } } board;
  bool save_ok = true;
  unsigned saves = 0;
  Board* getBoard() { return &board; }
  bool saveCommonPrefs() { ++saves; return save_ok; }
#endif
  Profiles& radioProfiles() { return profiles; }
  static bool calculateRxPowerSavingLevel(uint8_t, uint8_t, float,
      uint32_t, uint32_t* rx, uint32_t* sleep, uint16_t) { *rx = 2222; *sleep = 3333; return true; }
};
@RETRY_DELAY@
struct @CLASS@ {
  Prefs _prefs;
  CommonCLI _cli;
  uint8_t active_cr = 5;
  bool saved_radio_apply_pending = false, temp_radio_applied = false, outbound = false;
  uint32_t set_radio_at = 0, revert_radio_at = 0, radio_apply_retry_at = 0;
  uint8_t radio_apply_failures = 0;
  unsigned saves = 0;
  void savePrefs() { ++saves; }
  float pending_freq = 916.5f, pending_bw = 125;
  uint8_t pending_sf = 8, pending_cr = 7, pending_preamble = 16;
  @CLASS@() { now_ms = 100; radio_driver = Driver(); }
  bool hasOutbound() { return outbound; }
  bool millisHasNowPassed(uint32_t at) { return int32_t(now_ms - at) > 0; }
  uint32_t futureMillis(uint32_t delay) const { return now_ms + delay; }
  uint32_t rxPowerSavingPreambleForParams(uint8_t, float) { return 32; }
  bool applySavedRadioParams();
  void startup() { @STARTUP@ }
  void service(bool tx_gap = false) { @SERVICE@ }
#if defined(ESP32_PLATFORM)
  mesh::RepeaterRadioTiming rx_watchdog_timing;
  mesh::RxInactivityWatchdog rx_inactivity_watchdog;
  uint32_t last_rx = 0;
  uint32_t getLastMeshCoreRecvMillis() const { return last_rx; }
  const char* rxWatchdogPauseReason() const;
  void checkRxInactivityWatchdog();
  bool handleRxWatchdogCommand(const char* command, char* reply);
  void applyTempRadioParams(float freq, float bw, uint8_t sf, uint8_t cr,
                            int timeout_mins, uint16_t preamble);
  bool scheduleNormalRadio();
  void tick() { service(); checkRxInactivityWatchdog(); }
#endif
};
@APPLY@
#if defined(ESP32_PLATFORM)
@WATCHDOG@
#endif
using Node = @CLASS@;
static void restored(const Node& node) {
  assert(node._cli.profiles.live_freq == node._prefs.freq);
  assert(node._cli.profiles.live_bw == node._prefs.bw);
  assert(node._cli.profiles.live_sf == node._prefs.sf);
  assert(node.active_cr == node._prefs.cr);
  assert(radio_driver._cur_dbm == node._prefs.tx_power_dbm);
#if 1
  if (radio_driver.supported)
    assert(radio_driver._cur_rx_boosted_gain == node._prefs.rx_boosted_gain);
#endif
}
static unsigned calls(const Node& node) {
  return node._cli.profiles.calls + radio_driver.power_commands + radio_driver.gain_commands;
}
static void startupAndRetry() {
  for (unsigned fault = 0; fault < 3; ++fault) {

    Node node;
    node._prefs.rx_powersaving_enabled = true;
#if 1
    if (fault == 0) radio_driver.gain_results = {false, false, true};
#endif
    if (fault == 1) node._cli.profiles.results = {Apply::BUSY, Apply::FAILED, Apply::APPLIED};
    if (fault == 2) radio_driver.power_results = {-1, -1, 0};
    node.startup();
    assert(node.saved_radio_apply_pending && "startup must retain incomplete saved radio work");
    node.service();
    assert(node.saved_radio_apply_pending && node.radio_apply_failures == 1);
    assert(node.radio_apply_retry_at > now_ms);
    const unsigned before = calls(node);
    node.service();
    assert(calls(node) == before); // No retry before the existing backoff.
    now_ms = node.radio_apply_retry_at + 1;
    node.outbound = true; node.service();
    assert(calls(node) == before && node.saved_radio_apply_pending);
    node.outbound = false; node.service();
    assert(!node.saved_radio_apply_pending && !node.radio_apply_retry_at && !node.radio_apply_failures);
    restored(node);
    assert(node._cli.profiles.had_timings);
    assert(node._cli.profiles.rx_us == 1234 && node._cli.profiles.sleep_us == 5678);
  }
  {
    Node node; node.startup(); restored(node);
    assert(!node.saved_radio_apply_pending && radio_driver.power_commands == 1);
#if ROOM_ROLE
    assert(radio_driver.gain_commands == 1); // No unchecked caller duplicates.
#endif
  }
#if ROOM_ROLE
  for (bool desired : {false, true}) {
    Node node; node._prefs.rx_boosted_gain = desired;
    radio_driver._cur_rx_boosted_gain = !desired;
    node.startup(); restored(node);
    assert(!node.saved_radio_apply_pending);
  }
  {
    Node node; radio_driver.supported = false; radio_driver.gain_results = {false};
    node.startup(); restored(node);
    assert(!node.saved_radio_apply_pending && !radio_driver.gain_commands);
  }
#endif
}
static void receiveBetweenTupleAndPower() {
  Node node;
  radio_driver.state = Driver::STATE_RX;
  node.saved_radio_apply_pending = true;
  node._cli.profiles.receive_after_tuple = true;
  node.service();
  assert(node.saved_radio_apply_pending && "RX after tuple must defer saved TX power restoration");
  assert(radio_driver.receiving && radio_driver._cur_dbm == 7 && !radio_driver.power_commands);
  assert(node.radio_apply_failures == 1 && node.radio_apply_retry_at > now_ms);
  const unsigned before = calls(node);
  node.service(); assert(calls(node) == before);
  radio_driver.receiving = false; node._cli.profiles.receive_after_tuple = false;
  now_ms = node.radio_apply_retry_at + 1; node.service();
  assert(!node.saved_radio_apply_pending && !node.radio_apply_failures);
  restored(node);
}
static void tempRadioRestoration() {
  for (bool pending : {false, true}) for (unsigned fault = 0; fault < 3; ++fault) {

    Node node; node.saved_radio_apply_pending = pending;
    node.temp_radio_applied = true; node.revert_radio_at = now_ms - 1;
#if 1
    if (fault == 0) radio_driver.gain_results = {false, true};
#endif
    if (fault == 1) node._cli.profiles.results = {Apply::BUSY, Apply::APPLIED};
    if (fault == 2) radio_driver.power_results = {-1, 0};
    node.service();
    assert(node.temp_radio_applied && node.revert_radio_at && "failed TempRadio restoration must retain its lease");
    assert(node.saved_radio_apply_pending == pending);
    assert(node.radio_apply_retry_at > now_ms && node.radio_apply_failures == 1);
    const unsigned before = calls(node);
    node.service(); assert(calls(node) == before);
    now_ms = node.radio_apply_retry_at + 1;
    node.outbound = true; node.service(); assert(calls(node) == before);
    node.outbound = false; node.service();
    assert(!node.temp_radio_applied && !node.revert_radio_at && !node.set_radio_at);
    assert(!node.saved_radio_apply_pending && !node.radio_apply_retry_at && !node.radio_apply_failures);
    restored(node);
  }
  {
    Node node; node.saved_radio_apply_pending = true;
    node.temp_radio_applied = true; node.revert_radio_at = now_ms + 10000;
    node.service(); assert(!calls(node) && node.saved_radio_apply_pending);
    // Do not apply an expired temporary tuple that never acquired its lease.
    node.saved_radio_apply_pending = false; node.temp_radio_applied = false;
    node.set_radio_at = now_ms - 2; node.revert_radio_at = now_ms - 1;
    node.service(); assert(!calls(node) && !node.set_radio_at && !node.revert_radio_at);
  }
}
#if defined(ESP32_PLATFORM)
static void watchdog() {
  constexpr uint32_t hour = mesh::RepeaterRadioTiming::HOUR_MS;
  char reply[160] = {};
  Node node;
  assert(node.handleRxWatchdogCommand("get rx.watchdog", reply));
  assert(strstr(reply, "repeat off"));
  node.tick(); now_ms += 48 * hour; node.tick();
  assert(!node._cli.board.reboots);
  node._prefs.disable_fwd = 0;
  node.tick(); // Enable at a time already beyond the normal timeout.
  assert(!node._cli.board.reboots);
  assert(node.handleRxWatchdogCommand("get rx.watchdog", reply));
  assert(strstr(reply, "24hours"));
  now_ms += 24 * hour - 1;
  node.last_rx = now_ms;
  node.tick();
  now_ms += 24 * hour - 1;
  node.tick(); assert(!node._cli.board.reboots);
  ++now_ms;
  node.tick(); assert(node._cli.board.reboots == 1);

  node._cli.save_ok = false;
  assert(node.handleRxWatchdogCommand("set rx.watchdog off", reply));
  assert(strstr(reply, "save unconfirmed") && node._prefs.rx_watchdog_enabled);
  node._cli.save_ok = true;
  assert(node.handleRxWatchdogCommand("set rx.watchdog off", reply));
  assert(!strcmp(reply, "OK - saved off") && !node._prefs.rx_watchdog_enabled);
  assert(node.handleRxWatchdogCommand("set rx.watchdog bad", reply));
  assert(strstr(reply, "usage") && node._cli.saves == 2);
  assert(!node.handleRxWatchdogCommand("get rx.watchdog.other", reply));
  node.tick(); now_ms += 24 * hour; node.tick();
  assert(node._cli.board.reboots == 1);

  // The lease only changes watchdog timing after the radio actually switches.
  node.applyTempRadioParams(916.5f, 125, 8, 7, 720, 16);
  assert(node.handleRxWatchdogCommand("get rx.watchdog", reply));
  assert(!strcmp(reply, "> off; rx.watchdog=off"));
  now_ms = node.set_radio_at + 1;
  node.tick();
  assert(node.handleRxWatchdogCommand("get rx.watchdog", reply));
  assert(!strcmp(reply, "> on; rx.watchdog=12hours (tempradio)"));
  // Even a busy radio must not be rebooted at expiry while restoration waits.
  node.outbound = true;
  now_ms = node.revert_radio_at; node.tick();
  ++now_ms; node.tick();
  assert(node._cli.board.reboots == 1 && node.temp_radio_applied);
  node.outbound = false; node.tick();
  assert(!node.temp_radio_applied && !node.rx_watchdog_timing.isTemporary());

  node.applyTempRadioParams(916.5f, 125, 8, 7, 1440, 16);
  now_ms = node.set_radio_at + 1; node.tick();
  now_ms += 12 * hour; node.tick();
  assert(node._cli.board.reboots == 2); // Long leases override saved normal off.
  assert(node.scheduleNormalRadio());
  now_ms = node.revert_radio_at + 1; node.tick();
  assert(node.handleRxWatchdogCommand("set rx.watchdog on", reply));

  node.applyTempRadioParams(916.5f, 125, 8, 7, 180, 16);
  now_ms = node.set_radio_at + 1; node.tick();
  assert(node.handleRxWatchdogCommand("get rx.watchdog", reply));
  assert(strstr(reply, "off (temp<12hours)"));
  now_ms = node.revert_radio_at + 1; node.tick();
  assert(node.handleRxWatchdogCommand("get rx.watchdog", reply));
  assert(strstr(reply, "24hours") && node._cli.board.reboots == 2);

#if defined(MESH_PRIMARY_ESPNOW)
  mesh::wireless::control().off = true;
  now_ms += 24 * hour; node.tick();
  assert(node._cli.board.reboots == 2);
  assert(node.handleRxWatchdogCommand("get rx.watchdog", reply));
  assert(strstr(reply, "espnow off"));
  mesh::wireless::control().off = false;
  node.tick(); assert(node._cli.board.reboots == 2);
#endif
}
#endif

int main() {
#if defined(ESP32_PLATFORM)
  watchdog();
#endif
#if defined(USE_LR2021)
  {
    Node node; node.startup();
    assert(!node.saved_radio_apply_pending && radio_driver.side_sfs[0] == 10);
    assert(radio_driver.side_commands == 1);
  }
  {
    Node node; radio_driver.side_results = {false, true}; node.startup();
    assert(node.saved_radio_apply_pending && "startup must retain incomplete saved radio work");
    node.service(); assert(!node.saved_radio_apply_pending && radio_driver.side_sfs[0] == 10);
  }
  {
    Node node; node._prefs.extra_sf[0] = radio_driver.side_sfs[0] = 7;
    node.startup();
    assert(!node.saved_radio_apply_pending && !node._prefs.extra_sf[0]);
    assert(!radio_driver.side_sfs[0] && node.saves == 1 && radio_driver.side_commands == 2);
  }
  {
    Node node; radio_driver.profile_state.active = true; node.startup();
    assert(!node.saved_radio_apply_pending && radio_driver.side_commands == 1);
    assert(node._prefs.extra_sf[0] == 10 && radio_driver.side_sfs[0] == 10);
    // Stage saved intent for the primary while dual radio suspends it, then
    // use the same retained list when dual radio is later disabled.
    radio_driver.profile_state.active = false;
    node.startup();
    assert(!node.saved_radio_apply_pending && radio_driver.side_sfs[0] == 10);
  }
  {
    // A primary change may invalidate saved side detectors while radio2
    // suspends them. A failed clear must keep both copies for a later retry.
    Node node; radio_driver.profile_state.active = true;
    node._prefs.sf = 10;
    node._prefs.extra_sf[0] = radio_driver.side_sfs[0] = 11;
    node._prefs.extra_sf[1] = radio_driver.side_sfs[1] = 12;
    radio_driver.side_results = {false, true};
    node.startup();
    assert(node.saved_radio_apply_pending && node.saves == 0);
    assert(node._prefs.extra_sf[0] == 11 && radio_driver.side_sfs[0] == 11);
    node.service();
    assert(!node.saved_radio_apply_pending && node.saves == 1);
    assert(node._prefs.extra_sf[0] == 0 && radio_driver.side_sfs[0] == 0);
    radio_driver.profile_state.active = false;
    node.startup(); // Turning radio2 off must not restore the invalid cache.
    assert(!node.saved_radio_apply_pending && radio_driver.side_sfs[0] == 0);
  }
#endif
  startupAndRetry(); receiveBetweenTupleAndPower(); tempRadioRestoration();
  {
    Node node;
    node.outbound = true;
    node.set_radio_at = now_ms - 1;
    node.revert_radio_at = now_ms + 10000;
    node.service(true);
    assert(!calls(node) && !node.temp_radio_applied && node.set_radio_at);
    node.outbound = false; node.service();
    assert(node.temp_radio_applied && !node.set_radio_at);
  }
  {
    Node node;
    node.outbound = true;
    node.saved_radio_apply_pending = true;
    node.service(); assert(!calls(node));
    node.service(true); // A queued next packet cannot starve the completed-TX gap.
    assert(!node.saved_radio_apply_pending); restored(node);
  }
  std::puts("PASS: production saved radio startup/retry/TempRadio restoration");
}
'''


def harness(role, mutation=None):
    path, name = ROLES[role]
    source = (ROOT / path).read_text()
    apply = body(source, f"bool {name}::applySavedRadioParams()")
    if mutation == "unchecked-power":
        checked = "return radio_driver.setTxPower(_prefs.tx_power_dbm);"
        assert checked in apply
        apply = apply.replace(checked, "radio_driver.setTxPower(_prefs.tx_power_dbm); return true;")
    elif mutation == "unchecked-gain":
        checked = "&& !radio_driver.setRxBoostedGainMode(_prefs.rx_boosted_gain)) return false;"
        assert checked in apply
        apply = apply.replace(checked, ") (void)radio_driver.setRxBoostedGainMode(_prefs.rx_boosted_gain);")
    elif mutation == "unchecked-side":
        checked = "&& !radio_driver.configSideDetectors(_prefs.extra_sf, extra_sf_count, _prefs.bw)) return false;"
        assert checked in apply
        apply = apply.replace(checked, ") (void)radio_driver.configSideDetectors(_prefs.extra_sf, extra_sf_count, _prefs.bw);")
    begin = body(source, f"void {name}::begin(")
    start = begin.index("  saved_radio_apply_pending = !applySavedRadioParams();")
    startup = begin[start:begin.index("  const bool fem_gain_changed", start)]
    start = source.index("  const bool revert_radio_due = revert_radio_at")
    failed = source.index("  if (radio_apply_failed) {", start)
    service = source[start:failed] + body(source[failed:], "  if (radio_apply_failed) {")
    wrapper = (ROOT / "src/helpers/radiolib/RadioLibWrappers.cpp").read_text()
    signatures = ["uint8_t RadioLibWrapper::beginReconfigure()",
                  "void RadioLibWrapper::endReconfigure(bool resume_rx)",
                  "bool RadioLibWrapper::setTxPower(int8_t dbm)",
                  "mesh::RadioParamApplyResult RadioLibWrapper::trySetTxPower(int8_t dbm)"]
    signatures.extend(["bool RadioLibWrapper::setRxBoostedGainMode(bool enabled)",
                       "mesh::RadioParamApplyResult RadioLibWrapper::trySetRxBoostedGainMode(bool enabled)"])
    methods = "\n".join(body(wrapper, signature) for signature in signatures)
    methods = methods.replace("RadioLibWrapper::", "Driver::")
    values = {
        "@CLASS@": name, "@APPLY@": apply, "@STARTUP@": startup,
        "@SERVICE@": service, "@WRAPPER_METHODS@": methods,
        "@RETRY_DELAY@": body(source, "static uint32_t nextRadioApplyRetryDelay("),
        "@WATCHDOG@": "\n".join(body(source, signature) for signature in (
            "const char* MyMesh::rxWatchdogPauseReason(",
            "void MyMesh::checkRxInactivityWatchdog(",
            "bool MyMesh::handleRxWatchdogCommand(",
            "void MyMesh::applyTempRadioParams(", "bool MyMesh::scheduleNormalRadio(",
        )) if role == "room" else "",
    }
    result = HARNESS
    for marker, value in values.items():
        result = result.replace(marker, value)
    return result


class RoomSensorRadioRestoreTests(unittest.TestCase):
    def run_case(self, role, mutation=None, lr2021=False, defines=()):
        compiler = os.environ.get("CXX") or shutil.which("g++") or shutil.which("clang++")
        self.assertIsNotNone(compiler)
        with tempfile.TemporaryDirectory(prefix="room-sensor-radio-restore-") as folder:
            cpp = Path(folder) / "test.cpp"
            binary = Path(folder) / ("test.exe" if os.name == "nt" else "test")
            cpp.write_text(harness(role, mutation))
            flags = [] if os.name == "nt" else ["-fsanitize=address,undefined", "-fno-pie", "-no-pie"]
            built = subprocess.run([compiler, "-std=c++17", "-Wall", "-Wextra", "-Werror",
                                    f"-DROOM_ROLE={int(role == 'room')}", *flags,
                                    *(["-DUSE_LR2021=1"] if lr2021 else []),
                                    *[f"-D{macro}=1" for macro in defines],
                                    "-I", str(ROOT / "src"),
                                    str(cpp), "-o", str(binary)],
                                   capture_output=True, text=True, timeout=45)
            self.assertEqual(built.returncode, 0, built.stdout + built.stderr)
            ran = subprocess.run([str(binary)], capture_output=True, text=True, timeout=15)
            if mutation:
                self.assertNotEqual(ran.returncode, 0, "unchecked setter negative control escaped")
                self.assertIn("startup must retain incomplete saved radio work", ran.stderr)
            else:
                self.assertEqual(ran.returncode, 0, ran.stdout + ran.stderr)

    def test_production_room_startup_retry_and_temp_restore(self):
        self.run_case("room")

    def test_esp32_room_watchdog_and_temp_radio(self):
        for defines in (("ESP32_PLATFORM",), ("ESP32_PLATFORM", "MESH_PRIMARY_ESPNOW")):
            with self.subTest(defines=defines):
                self.run_case("room", defines=defines)

    def test_production_sensor_startup_retry_and_temp_restore(self):
        self.run_case("sensor")

    def test_old_unchecked_power_cannot_complete_either_role(self):
        for role in ROLES:
            with self.subTest(role=role):
                self.run_case(role, "unchecked-power")

    def test_old_unchecked_room_gain_cannot_complete(self):
        self.run_case("room", "unchecked-gain")

    def test_lr2021_saved_detectors_restore_or_keep_recovery_pending(self):
        for role in ROLES:
            with self.subTest(role=role):
                self.run_case(role, lr2021=True)
                self.run_case(role, "unchecked-side", lr2021=True)


if __name__ == "__main__":
    unittest.main()
