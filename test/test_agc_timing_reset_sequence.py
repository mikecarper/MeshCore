#!/usr/bin/env python3
"""Confirm timing diagnostics preserve the checked SX126x reset sequence."""

from pathlib import Path
import os
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]

STUB = r'''
#pragma once
#include <stdint.h>
#include <cstring>
#include <string>
extern uint32_t clock_ms;
extern bool errors, stuck, fail_wake;
extern std::string calls;
inline uint32_t millis() { return clock_ms; }
#define RADIOLIB_SX126X_CALIBRATE_ALL 0x7f
#define RADIOLIB_SX126X_CMD_CALIBRATE 0x89
#define RADIOLIB_SX126X_STANDBY_RC 0
#define RADIOLIB_ERR_NONE 0
#define RADIOLIB_ERR_UNKNOWN -1
struct Hal {
  void delay(uint32_t n) { clock_ms += n; }
  int digitalRead(int) { return stuck; }
  void yield() { ++clock_ms; }
};
struct Module {
  Hal storage; Hal* hal = &storage;
  int getGpio() { return 13; }
  int16_t SPIwriteStream(int, uint8_t*, int, bool, bool) {
    calls += "calibrate,"; return errors ? -3 : 0;
  }
};
struct SX126x {
  Module storage; Module* mod = &storage; float freqMHz = 904.525f;
  uint8_t patch = 0x24, retention[9] = {1, 8, 0xAC};
  virtual int16_t sleep() { return sleep(true); }
  virtual int16_t standby(uint8_t mode) { return standby(mode, true); }
  int16_t sleep(bool) { calls += "sleep,"; ++clock_ms; return errors ? -1 : 0; }
  int16_t standby(uint8_t, bool) { calls += "standby,"; return fail_wake ? -2 : 0; }
  int16_t calibrateImage(float) { calls += "image,"; return errors ? -4 : 0; }
  int16_t setDio2AsRfSwitch(bool) { calls += "dio2,"; return errors ? -5 : 0; }
  int16_t setRxBoostedGainMode(bool gain, bool persist = true) {
    assert(gain);
#ifdef USE_STM32WL
    assert(persist);
#else
    assert(!persist);
#endif
    calls += "gain,"; return errors ? -6 : 0;
  }
  int16_t readRegister(int address, uint8_t* data, int length) {
    if (address == 0x029F) {
      calls += "readretention,"; memcpy(data, retention, length);
    } else { assert(address == 0x08A3); calls += "readpatch,"; *data = patch; }
    return errors ? -7 : 0;
  }
  int16_t writeRegister(int address, uint8_t* data, int length) {
    if (address == 0x029F) {
      calls += "writeretention,"; memcpy(retention, data, length);
    } else {
      assert(address == 0x08A3);
      calls += *data == 0x00 ? "writepatch," : "BADPATCH,"; patch = *data;
    }
    return errors ? -8 : 0;
  }
};
'''

MAIN = r'''
#include <assert.h>
#include <iostream>
#include <RadioLib.h>
uint32_t clock_ms = 0;
bool errors = false, stuck = false, fail_wake = false;
std::string calls;
#include "helpers/radiolib/SX126xReset.h"
int main(int argc, char** argv) {
  assert(argc == 2);
  errors = std::string(argv[1]) == "errors";
  fail_wake = std::string(argv[1]) == "wake";
  stuck = std::string(argv[1]) == "timeout";
  SX126x radio;
#ifdef USE_STM32WL
  sx126xResetAGC(&radio, false);
#elif MESH_AGC_TIMING_DIAGNOSTICS
  AGCTimingDiagnostics diagnostic;
  diagnostic.sequenceRequest(); diagnostic.admit(0);
  sx126xResetAGC<true>(&radio, true, &diagnostic);
  diagnostic.helperFinished(clock_ms * 1000);
  assert(diagnostic.command_failures == (errors ? 6U : fail_wake ? 1U : 0U));
  assert(diagnostic.failed_sequences == ((errors || stuck || fail_wake) ? 1U : 0U));
  assert(diagnostic.poll_timeouts == (stuck ? 1U : 0U));
  assert(diagnostic.last_error == (errors ? -1 : fail_wake ? -2 : 0));
  if (fail_wake) assert(diagnostic.last_error_step == AGCTimingDiagnostics::Step::Standby);
  if (stuck) assert(diagnostic.last_error_step == AGCTimingDiagnostics::Step::Poll);
#else
  sx126xResetAGC<true>(&radio, true);
#endif
  std::cout << calls << clock_ms << "\n";
}
'''


class AGCTimingResetSequenceTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        compiler = os.environ.get("CXX") or shutil.which("g++") or shutil.which("clang++")
        if not compiler:
            raise RuntimeError("AGC sequence test requires a host C++ compiler")
        cls.work = tempfile.TemporaryDirectory(prefix="meshcore-agc-sequence-")
        cls.addClassCleanup(cls.work.cleanup)
        folder = Path(cls.work.name)
        (folder / "RadioLib.h").write_text(STUB, encoding="ascii")
        (folder / "main.cpp").write_text(MAIN, encoding="ascii")
        cls.binaries = []
        for flag in (0, 1, "stm32"):
            binary = folder / ("sequence-" + str(flag))
            flags = (["-DUSE_STM32WL", "-DRX_BOOSTED_GAIN=1"] if flag == "stm32"
                     else ["-DMESH_AGC_TIMING_DIAGNOSTICS=" + str(flag),
                           "-DSX126X_DIO2_AS_RF_SWITCH=1", "-DSX126X_RX_BOOSTED_GAIN=1"])
            result = subprocess.run([
                compiler, "-std=c++11", "-Wall", "-Wextra", "-Werror",
                *flags,
                "-I" + str(folder),
                "-I" + str(ROOT / "src"), str(folder / "main.cpp"),
                "-o", str(binary)], capture_output=True, text=True, timeout=60)
            if result.returncode:
                raise AssertionError(result.stdout + result.stderr)
            if flag == "stm32":
                cls.stm32 = binary
            else:
                cls.binaries.append(binary)

    def compare(self, scenario, elapsed):
        outputs = []
        for binary in self.binaries:
            result = subprocess.run([str(binary), scenario], capture_output=True,
                                    text=True, timeout=10)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            outputs.append(result.stdout)
        self.assertEqual(outputs[0], outputs[1])
        if scenario == "wake":
            self.assertEqual(outputs[0], "sleep,standby,1\n")
            return
        expected = "sleep,standby,calibrate,image,dio2,gain,readpatch,"
        if scenario != "errors":
            expected += "readretention,writeretention,readretention,writepatch,readpatch,"
        self.assertEqual(outputs[0], expected + str(elapsed) + "\n")

    def test_success_preserves_all_commands_and_delays(self):
        self.compare("success", 6)

    def test_failed_wake_stops_calibration_and_register_writes(self):
        self.compare("wake", 1)

    def test_stm32_restores_fixed_board_gain_after_calibration(self):
        result = subprocess.run([str(self.stm32), "success"], capture_output=True,
                                text=True, timeout=10)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout, "standby,sleep,standby,calibrate,image,gain,6\n")

    def test_failed_patch_read_is_observed_and_never_followed_by_a_write(self):
        self.compare("errors", 6)

    def test_extra_poll_timeout_preserves_existing_delay_and_commands(self):
        self.compare("timeout", 57)


if __name__ == "__main__":
    unittest.main()
