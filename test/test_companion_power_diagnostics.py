#!/usr/bin/env python3
"""Exercise the real Companion manual sleep path with diagnostics on and off."""

import os
from pathlib import Path
import subprocess
import tempfile
import unittest

from cpp_source import body

ROOT = Path(__file__).resolve().parents[1]


class CompanionPowerDiagnosticsTests(unittest.TestCase):
    def test_default_idle_poll_follows_local_input_capability(self):
        source = (ROOT / "examples/companion_radio/main.cpp").read_text(encoding="ascii")
        policy = body(source, "static uint16_t companionDefaultIdlePollMs(bool has_display)")
        code = r'''
#include <cassert>
#include <helpers/IdlePollSettings.h>
#define SOC_GPIO_PIN_COUNT 49
#define GPIO_IS_VALID_GPIO(pin) ((pin) >= 0 && (pin) < SOC_GPIO_PIN_COUNT)
namespace mesh { namespace ui {
bool rotarySettingsEnabled() { return HAS_CONFIGURED_ROTARY; }
} }
@POLICY@
int main() { assert(companionDefaultIdlePollMs(HAS_DISPLAY) == EXPECTED_POLL); }
'''.replace("@POLICY@", policy)
        nrf_button = ("NRF52_PLATFORM", "DISPLAY_CLASS=Mock", "PIN_USER_BTN=6")
        esp_button = ("ESP32_PLATFORM", "DISPLAY_CLASS=Mock", "PIN_USER_BTN=0")
        native_usb = (*esp_button, "ENABLE_USB_INTERFACE", "ARDUINO_USB_CDC_ON_BOOT=1")
        cases = (
            ("bare-radio", ("NRF52_PLATFORM",), 0, 0, 64),
            ("disabled-button", ("NRF52_PLATFORM", "DISPLAY_CLASS=Mock", "PIN_USER_BTN=-1"), 1, 0, 64),
            ("headless-v4", (*native_usb, "HELTEC_V4_DISPLAY_UNIFIED=1"), 0, 0, 32),
            ("display-v4", (*native_usb, "HELTEC_V4_DISPLAY_UNIFIED=1"), 1, 0, 32),
            ("gpio-tracker", nrf_button, 0, 0, 32),
            ("mixed-analog-and-gpio", (*nrf_button, "PIN_USER_BTN_ANA=4"), 1, 0, 12),
            ("m8-native-rotary", (*nrf_button, "THINKNODE_M8", "UI_HAS_ROTARY_INPUT"), 1, 0, 32),
            ("polled-rotary", (*nrf_button, "UI_HAS_ROTARY_INPUT"), 1, 0, 12),
            ("custom-esp32-rotary", native_usb, 1, 1, 12),
            ("wireless-only-esp32", esp_button, 1, 0, 12),
            ("keyboard", ("CARDPUTER_ADV_UI=1",), 1, 0, 12),
        )
        with tempfile.TemporaryDirectory(prefix="meshcore-companion-idle-defaults-") as directory:
            folder = Path(directory)
            (folder / "helpers").mkdir()
            (folder / "helpers/IdentityStore.h").write_text("class FILESYSTEM;\n", encoding="ascii")
            cpp = folder / "test.cpp"
            cpp.write_text(code, encoding="ascii")
            for name, flags, display, rotary, expected in cases:
                with self.subTest(profile=name):
                    binary = folder / name
                    result = subprocess.run([
                        os.environ.get("CXX", "c++"), "-std=c++17", "-Wall", "-Wextra", "-Werror",
                        "-I", str(folder), "-I", str(ROOT / "src"),
                        *(f"-D{flag}" for flag in flags), f"-DHAS_DISPLAY={display}",
                        f"-DHAS_CONFIGURED_ROTARY={rotary}", f"-DEXPECTED_POLL={expected}",
                        str(cpp), "-o", str(binary),
                    ], capture_output=True, text=True, timeout=30)
                    self.assertEqual(result.returncode, 0, result.stderr)
                    result = subprocess.run([str(binary)], capture_output=True, text=True, timeout=20)
                    self.assertEqual(result.returncode, 0, result.stderr)

    def test_screen_off_ble_wait_requires_a_gpio_button_and_idle_services(self):
        source = (ROOT / "examples/companion_radio/main.cpp").read_text(encoding="ascii")
        code = r'''
#include <cassert>
#include <helpers/IdlePollSettings.h>
#define ESP32_PLATFORM 1
#define ENABLE_USB_INTERFACE 1
#define ARDUINO_USB_CDC_ON_BOOT 1
#define DISPLAY_CLASS Mock
#define BLE_PIN_CODE 1
#define PIN_USER_BTN 0
#define SOC_GPIO_PIN_COUNT 49
#define GPIO_IS_VALID_GPIO(pin) ((pin) >= 0 && (pin) < SOC_GPIO_PIN_COUNT)
#define pdMS_TO_TICKS(ms) (ms)
static bool rotary, screen, dual, transfer, pending, transition;
static bool connected = true;
static unsigned services = 1, wait_ms;
namespace mesh {
namespace ui { bool rotarySettingsEnabled() { return rotary; } }
namespace wireless { constexpr unsigned Bluetooth = 1; }
}
struct {
  bool isOn() { return screen; }
  bool isConnected() { return connected; }
  bool isDualRadioActive() { return dual; }
  bool hasActiveSerialTransfer() { return transfer; }
  bool hasPendingIO() { return pending; }
  bool isPowerTransitionPending() { return transition; }
  bool gpsUsesSerialUart(int) { return false; }
  bool isOTAUpdateRunning() { return false; }
  bool isRadioTestActive() { return false; }
  unsigned enabled() { return services; }
  void idleWithUsbSleepGuard(unsigned ms, bool configured) { wait_ms = configured || ms < 10 ? ms : 10; }
} board, the_mesh, sensors, display, bluetooth_interface, interface_manager, companion_wireless;
void vTaskDelay(unsigned ms) { wait_ms = ms; }
@FUNCTIONS@
int main() {
  auto check = [](unsigned expected) {
    wait_ms = 0;
    idleCompanionWithUsbGuard(64);
    assert(wait_ms == expected);
  };
  idleCompanionWithUsbGuard(companionDefaultIdlePollMs(true)); assert(wait_ms == 32);
  check(64);
  idleCompanionWithUsbGuard(256); assert(wait_ms == 256);
  idleCompanionWithUsbGuard(5); assert(wait_ms == 5);
  for (auto flag : {&screen, &dual, &transfer, &rotary}) {
    *flag = true; check(10); *flag = false;
  }
  connected = false; check(10); connected = true;
  services = 3; check(10); services = 1;
  pending = true; check(12); pending = false;
  transition = true; check(12); transition = false;
  check(64);
}
'''.replace("@FUNCTIONS@", "\n".join(body(source, signature) for signature in (
            "static uint32_t companionFallbackIdleMillis(",
            "static uint16_t companionDefaultIdlePollMs(",
            "static void idleCompanionWithUsbGuard(")))
        with tempfile.TemporaryDirectory(prefix="companion-ble-idle-") as directory:
            folder = Path(directory)
            (folder / "helpers").mkdir()
            (folder / "helpers/IdentityStore.h").write_text("class FILESYSTEM;\n", encoding="ascii")
            cpp, binary = folder / "test.cpp", folder / "test"
            cpp.write_text("#include <initializer_list>\n" + code, encoding="ascii")
            subprocess.run([os.environ.get("CXX", "c++"), "-std=c++17", "-Wall", "-Wextra", "-Werror",
                            "-I", str(folder), "-I", str(ROOT / "src"), str(cpp), "-o", str(binary)],
                           check=True, timeout=30)
            subprocess.run([str(binary)], check=True, timeout=20)

    def test_native_usb_wait_delegates_diagnostics_and_preserves_fallback(self):
        source = (ROOT / "examples/companion_radio/main.cpp").read_text(encoding="ascii")
        block = body(source, "if (can_sleep && the_mesh.canIdleDualRadio())")
        fallback = body(source, "static uint32_t companionFallbackIdleMillis(")
        code = r'''
#define ESP32_PLATFORM 1
#define ENABLE_USB_INTERFACE 1
#define ARDUINO_USB_CDC_ON_BOOT 1
#define PIN_USER_BTN 0
#define DISPLAY_CLASS Mock
#include <algorithm>
#include <cassert>
#include <initializer_list>
#include <helpers/IdlePollSettings.h>
#include <helpers/PowerSavingDiagnostics.h>
#include <helpers/esp32/ProfileIdleSleep.h>
using mesh::powerdiag::Reason;
using std::min;
using esp_err_t = int;
constexpr int ESP_OK = 0;
static uint32_t clock_us = 100000;
static uint32_t millis() { return clock_us / 1000; }
static uint32_t micros() { return clock_us; }
int64_t esp_timer_get_time() { return clock_us; }
namespace mesh { namespace power {
constexpr uint16_t companionIdlePollMs = 8;
uint16_t idlePollMillis() { return companionIdlePollMs; }
} }
@FALLBACK@
static bool ready = true;
static int timer_error = 0, sleep_error = 0;
static unsigned ready_calls = 0, timer_calls = 0, wait_calls = 0, delay_calls = 0;
static bool companionManualLightSleepReady() { ++ready_calls; return ready; }
static unsigned pdMS_TO_TICKS(unsigned ms) { return ms; }
static void vTaskDelay(unsigned ms) { assert(ms == 8); ++delay_calls; clock_us += 8000; }
struct Mesh {
  bool dual=false,profile_ready=false;
  unsigned profile_queries=0;
  bool canIdleDualRadio()const{return true;}
  bool isDualRadioActive()const{return dual;}
  uint32_t limitIdlePollMillis(uint32_t ms) const { return ms; }
  bool getDualRadioIdleDelay(uint32_t& ms){++profile_queries;ms=3;return profile_ready;}
} the_mesh;
struct Board {
  unsigned profile_calls=0;uint32_t deadline=0;
  bool sleepUntilMicroseconds(uint32_t value) {
    deadline = value;
    assert(the_mesh.dual);
    ++profile_calls;
    return true;
  }
  bool idleUntilMicroseconds(uint32_t value) {
    assert(!the_mesh.dual);
    deadline = value;
    // The SDK wait and its metrics now belong to the board. Its exact
    // implementation is also exercised by the ESP32 board sleep tests.
    assert(deadline == micros() + 8000);
    ++timer_calls;
    if (timer_error != ESP_OK) {
      mesh::powerdiag::boardError(timer_error, millis());
      return false;
    }
    mesh::powerdiag::sleepBegin(micros(), millis());
    ++wait_calls;
    clock_us += 500;
    mesh::powerdiag::sleepEnd(micros());
    if (sleep_error != ESP_OK) mesh::powerdiag::boardError(sleep_error, millis());
    return sleep_error == ESP_OK;
  }
} board;
static void attempt() {
  const bool can_sleep=true,noise_floor_wait=false;
  const uint32_t noise_floor_delay_ms=0;
@BLOCK@
}
int main() {
  using namespace mesh::powerdiag;
  assert(companionFallbackIdleMillis(8) == 8);
  assert(companionFallbackIdleMillis(64) == 12);
  for (bool diagnostics : {false, true}) {
    for (unsigned mode = 0; mode != 4; ++mode) {
      clock_us = 100000;
      setEnabled(diagnostics, millis()); reset(millis());
      decision(0, millis());
      ready = mode != 1; timer_error = mode == 2 ? -2 : 0; sleep_error = mode == 3 ? -3 : 0;
      ready_calls = timer_calls = wait_calls = delay_calls = 0;
      attempt();
      assert(ready_calls == 1);
      assert(timer_calls == (mode != 1));
      assert(wait_calls == (mode == 0 || mode == 3));
      assert(delay_calls == (mode != 0));
      const auto value = snapshot(millis());
      if (!diagnostics) {
        assert(value.calls == 0 && value.errors == 0 && !value.observed);
      } else {
        assert(value.calls == wait_calls && value.returns == wait_calls);
        assert(value.call_us == wait_calls * 500); // Never include fallback delay.
        assert(value.board_vetoes == (mode == 1));
        assert(value.errors == (mode == 2 || mode == 3));
        assert(value.current == (mode ? mask(Reason::Board) : 0));
        if (mode >= 2) assert(value.detail == -static_cast<int>(mode));
      }
    }
    // Scanner rejection retains polling and must never take the native
    // single-profile SDK wait or fallback RTOS delay. Exercise the actual
    // production deadline helper, rather than substituting a helper result.
    for (unsigned mode=0;mode<3;++mode) {
      clock_us=100000;setEnabled(diagnostics,millis());reset(millis());
      decision(0,millis());the_mesh.dual=true;the_mesh.profile_ready=mode==2;
      the_mesh.profile_queries=board.profile_calls=0;
      ready=mode!=0;timer_error=sleep_error=0;
      ready_calls=timer_calls=wait_calls=delay_calls=0;
      attempt();
      assert(ready_calls==1 && timer_calls==0 && wait_calls==0 && delay_calls==0);
      assert(the_mesh.profile_queries==(mode!=0) && board.profile_calls==(mode==2));
      if(mode==2)assert(board.deadline==103000);
      const auto value=snapshot(millis());
      assert(value.calls==0 && value.returns==0 && value.errors==0);
      if(diagnostics) {
        assert(value.board_vetoes==(mode==0));
        assert(value.current==(mode==0?mask(Reason::Board):mode==1?mask(Reason::DualRadio):0));
      }
    }
    the_mesh.dual=false;
  }
}
'''.replace("@FALLBACK@", fallback).replace("@BLOCK@", block)
        with tempfile.TemporaryDirectory(prefix="meshcore-companion-power-") as directory:
            folder = Path(directory)
            cpp = folder / "test.cpp"
            binary = folder / "test"
            (folder / "helpers").mkdir()
            (folder / "helpers/IdentityStore.h").write_text("class FILESYSTEM;\n", encoding="ascii")
            (folder / "esp_timer.h").write_text(
                "#pragma once\n#include <stdint.h>\nint64_t esp_timer_get_time();\n", encoding="ascii")
            cpp.write_text(code, encoding="ascii")
            built = subprocess.run([
                os.environ.get("CXX", "c++"), "-std=c++17", "-Wall", "-Wextra", "-Werror",
                "-fsanitize=address,undefined", "-fno-sanitize-recover=all", "-fno-pie", "-no-pie",
                "-I", str(directory), "-I", str(ROOT / "src"), str(cpp), "-o", str(binary),
            ], capture_output=True, text=True, timeout=60)
            self.assertEqual(built.returncode, 0, built.stdout + built.stderr)
            result = subprocess.run([str(binary)], capture_output=True, text=True, timeout=20)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)

    def test_companion_routes_bounded_diagnostics_before_saved_settings(self):
        source = (ROOT / "examples/companion_radio/MyMesh.cpp").read_text(encoding="ascii")
        start = source.index("bool MyMesh::handleLocalControlCommand(")
        body = source[start:source.index('if (strcmp(command, "get powersaving")', start)]
        self.assertIn("mesh::powerdiag::handleCommand(command, reply, reply_size, millis())", body)
        self.assertNotIn("savePrefs()", body[:body.index("mesh::powerdiag::handleCommand")])
        self.assertIn("return pendingWorkReason() != 0;", source)


if __name__ == "__main__":
    unittest.main()
