"""Exercise ESP32 receive holds with simulated sleep and DIO wake."""
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]


class RxQuietSleepTests(unittest.TestCase):
    def test_sleep_defaults_on_and_preserves_receive_dispatch(self):
        self.run_harness()

    def test_station_g3_waits_for_the_active_socket(self):
        self.run_harness("-DSTATION_G3_ESP32", "-I", str(ROOT / "variants/station_g3_esp32"))

    def run_harness(self, *flags):
        compiler = shutil.which("g++") or shutil.which("clang++")
        self.assertIsNotNone(compiler)
        source = (ROOT / "src/helpers/esp32/Esp32RxQuietWindow.h").read_text()
        quiet = source[source.index("namespace mesh::rxquiet {"):source.rindex("#endif")]
        harness = r'''
#include <atomic>
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <optional>
#include <string_view>
#define MESH_RADIO_SWITCH_TUNING 1
#define MESH_WARM_RX_REFRESH 1
#define PIN_USER_BTN 0
#define USER_BTN_PRESSED 0
#define DISPLAY_CLASS TestDisplay
#define GPIO_NUM_MAX 49
#define GPIO_IN_REG 0
#ifdef STATION_G3_ESP32
#include <StationG3RadioSlot.h>
#define P_LORA_DIO_1 48
#define GPIO_IN1_REG 1
static unsigned irq_pin;
#define REG_READ(reg) ((dio && irq_pin / 32 == (reg)) ? (1U << (irq_pin % 32)) : 0U)
#else
#define HELTEC_LORA_V4 1
#define P_LORA_DIO_1 14
#define REG_READ(reg) (dio ? (1U << P_LORA_DIO_1) : 0U)
#endif
#define IRAM_ATTR
using UBaseType_t = unsigned;
using BaseType_t = int;
using TaskHandle_t = void*;
using gpio_num_t = int;
constexpr unsigned configMAX_PRIORITIES = 25, pdTRUE = 1, pdPASS = 1, portMAX_DELAY = UINT32_MAX;
static bool dio = false, button = false, spin_button_test = false, save_ok = true;
static bool complete_on_spin = true;
static uint32_t button_at = UINT32_MAX;
static std::optional<bool> saved_sleep, saved_enabled;
static uint64_t now = 0;
static uint32_t deadline = 0;
static unsigned sleep_calls = 0, peer_notifies = 0;
static uint32_t micros() { return now; }
static uint32_t millis() { return now / 1000; }
static uint32_t getCpuFrequencyMhz() { return 80; }
static int gpio_get_level(gpio_num_t pin) { return pin == PIN_USER_BTN ? !button : dio; }
static void ulTaskNotifyTake(unsigned, unsigned) {}
static int xPortGetCoreID() { return 1; }
static int xTaskCreatePinnedToCore(void (*)(void*), const char*, unsigned, void*, unsigned,
                                  TaskHandle_t* handle, int) {
  *handle = handle;
  return pdPASS;
}
static void xTaskNotifyGive(TaskHandle_t) { ++peer_notifies; }
static unsigned uxTaskPriorityGet(TaskHandle_t) { return 1; }
static void vTaskPrioritySet(TaskHandle_t, unsigned) {}
static struct {
  uint32_t getCycleCount() {
    now += 50;
    if (spin_button_test) button = now >= button_at;
    else if (complete_on_spin) dio = true;
    return now * 80;
  }
} ESP;
struct Preferences {
  bool begin(const char* name, bool) {
#ifdef STATION_G3_ESP32
    return std::string_view(name) == "rxquiet";
#else
    return std::string_view(name) == "v4rxquiet";
#endif
  }
  void end() {}
  bool getBool(const char* key, bool fallback) {
    if (std::string_view(key) == "enabled") return saved_enabled.value_or(fallback);
    return std::string_view(key) == "sleep" ? saved_sleep.value_or(fallback) : fallback;
  }
  size_t putBool(const char* key, bool value) {
    if (!save_ok) return 0;
    if (std::string_view(key) == "enabled") saved_enabled = value;
    else {
      assert(std::string_view(key) == "sleep");
      saved_sleep = value;
    }
    return 1;
  }
};
@QUIET@
struct Radio {
  bool rxps = false, spi_quiet = false, preamble = true, maintenance = false;
  bool isRxPowerSavingEnabled() const { return rxps; }
  void setRxQuietSpiClock(bool armed) { spi_quiet = armed; }
  bool isInRecvMode() const { return true; }
  bool hasPendingRadioInterrupt() const { return dio; }
  bool isAGCMaintenanceActive() const { return maintenance; }
  bool isReceivingPacket() const { return preamble; }
  bool radio2SupportsRxQuiet() const { return true; }
  bool radio2PreambleDetected() const { return preamble; }
} radio;
enum class Wake { Packet, Timer, Button, Veto, Pending };
static Wake wake = Wake::Packet;
static bool sleepUntil(uint32_t until) {
  ++sleep_calls;
  deadline = until;
  switch (wake) {
    case Wake::Packet: now += 41000; dio = true; return true;
    case Wake::Timer: now = until; return true;
    case Wake::Button: now += 35000; return true;
    case Wake::Veto: return false;
    case Wake::Pending: dio = true; return false;
  }
  return false;
}
static bool servicePacket(Wake cause, bool dual = false) {
  dio = false;
  button = false;
  now += 60000;
  wake = cause;
  using namespace mesh::rxquiet;
#ifdef HELTEC_LORA_V4
  if (dual) return serviceRadio2(radio, Block::None, sleepUntil);
#else
  assert(!dual);
#endif
  return service(radio, Block::None, sleepUntil);
}
int main() {
  using namespace mesh::rxquiet;
  char reply[160];
#ifdef STATION_G3_ESP32
  assert(!enabled);
  for (uint8_t firstSlot = 1; firstSlot <= 2; ++firstSlot) {
    auto& binding = station_g3::slotState();
    binding.savedMode = firstSlot;
    saved_enabled.reset();
    // Enable via CLI, then reboot into the other socket with RX Quiet saved.
    for (int boot = 0; boot < 2; ++boot) {
      const uint8_t slot = binding.savedMode;
      binding.bootMode = binding.active = binding.candidate = slot;
      core0Worker = nullptr;
      enabled = false;
      loaded = false;
      assert(begin());
      assert(enabled == (boot == 1));
      binding.savedMode = 3 - slot;  // A pending change must not redirect this hold.
      if (!enabled) {
        assert(!servicePacket(Wake::Packet));
        assert(handleCommand("set radio.rxquiet on", reply, sizeof(reply)));
        assert(saved_enabled == true);
      }
      irq_pin = station_g3::pinsForSlot(slot).irq;
      assert(servicePacket(Wake::Packet));
      assert(timeouts == 0 && lastHoldUs < 1000 && rxDone());
      irq_pin = station_g3::pinsForSlot(3 - slot).irq;
      assert(!rxDone());
    }
  }
  irq_pin = station_g3::activePins().irq;
  // An RX longer than the 700 ms hold is still in progress at the next
  // probe. Its eventual completion may fall between two 8 ms probes.
  complete_on_spin = false;
  assert(servicePacket(Wake::Timer) && timeouts == 1 && deferredPacket);
  complete_on_spin = true;
  assert(!service(radio, Block::None) && deferredPacket && !dio);
  now += 1000;
  dio = true;
  assert(!service(radio, Block::None) && dio);
  // The dispatcher took the IRQ. The next probe already sees a new
  // preamble, with no intervening idle probe.
  dio = false;
  now += 9000;
  assert(service(radio, Block::None) && dio && timeouts == 1);

  // Suspend polling for more than half the millis() range, then check
  // ordinary pacing on both sides of a 32-bit wrap.
  now += 25ULL * 86400 * 1000000;
  assert(servicePacket(Wake::Packet) && dio);
  now = (uint64_t(UINT32_MAX) - 3) * 1000;
  dio = false;
  assert(service(radio, Block::None) && dio);
  dio = false;
  now += 7000;
  assert(!service(radio, Block::None));
  now += 1000;
  assert(service(radio, Block::None) && dio);
#else
  assert(!saved_sleep.has_value());
  assert(begin());
  assert(handleCommand("get radio.rxquiet.sleep", reply, sizeof(reply)) && !strcmp(reply, "on"));
  assert(servicePacket(Wake::Packet) && dio);
  assert(sleepHolds == 1 && holds == 1 && timeouts == 0 && lastHoldUs == 41000);
  assert(deadline - now == MaximumHoldUs - lastHoldUs && peer_notifies == 0 && radio.spi_quiet);
  save_ok = false;
  assert(handleCommand("set radio.rxquiet.sleep off", reply, sizeof(reply)) && sleepEnabled);
  assert(!saved_sleep.has_value());
  save_ok = true;
  assert(handleCommand("set radio.rxquiet.sleep off", reply, sizeof(reply)) && saved_sleep == false);
  loaded = false; sleepEnabled = true;
  assert(begin() && !sleepEnabled);
  assert(servicePacket(Wake::Packet) && dio);
  assert(sleep_calls == 1 && peer_notifies == 1);
  assert(handleCommand("set radio.rxquiet.sleep on", reply, sizeof(reply)) && saved_sleep == true);
  loaded = false; sleepEnabled = false;
  assert(begin() && sleepEnabled);
  radio.maintenance = true;
  assert(!servicePacket(Wake::Packet) && sleep_calls == 1);
  radio.maintenance = false;
  assert(servicePacket(Wake::Timer, true) && !dio);
  assert(sleepHolds == 2 && timeouts == 1 && lastHoldUs == 260000);
  assert(!servicePacket(Wake::Packet, true) && sleep_calls == 2);
  radio.preamble = false;
  assert(!servicePacket(Wake::Packet));
  radio.preamble = true;
  assert(!servicePacket(Wake::Button) && sleepHolds == 3 && timeouts == 1);
  assert(!servicePacket(Wake::Packet) && sleep_calls == 3);
  radio.preamble = false;
  assert(!servicePacket(Wake::Packet));
  radio.preamble = true;
  assert(!servicePacket(Wake::Pending) && dio && peer_notifies == 1);
  assert(servicePacket(Wake::Veto) && dio && peer_notifies == 2 && sleepHolds == 3);
  // A button pressed during the high-priority receive hold must reach UI
  // polling immediately instead of being lost in a 700 ms busy wait.
  radio.preamble = false;
  assert(!servicePacket(Wake::Packet));
  radio.preamble = true;
  spin_button_test = true;
  button_at = now + 5000;
  assert(!servicePacket(Wake::Veto) && button && !dio);
  assert(lastHoldUs < 10000 && deferredPacket);
  spin_button_test = false;
  button = false;
  radio.preamble = false;
  assert(!servicePacket(Wake::Packet));
  radio.preamble = true;
  radio.rxps = true;
  assert(!servicePacket(Wake::Packet) && !radio.spi_quiet && sleep_calls == 6);
  assert(handleCommand("get radio.rxquiet", reply, sizeof(reply)));
  assert(strstr(reply, "enabled=1 ready=1 armed=0 block=rxps"));
  assert(!service(radio, runtimeBlock(true, false, false, false), sleepUntil));
  assert(handleCommand("get radio.rxquiet", reply, sizeof(reply)));
  assert(strstr(reply, "armed=0 block=2.4ghz"));
  assert(handleCommand("set radio.rxquiet.sleep off", reply, sizeof(reply)) && saved_sleep == false);
  radio.rxps = false;
  assert(servicePacket(Wake::Packet, true) && sleep_calls == 6 && peer_notifies == 4);
  assert(handleCommand("get radio.rxquiet", reply, sizeof(reply)));
  assert(strstr(reply, "armed=1 block=none"));
  assert(strstr(reply, "sleep_holds=3"));
#endif
}
'''.replace("@QUIET@", quiet)
        with tempfile.TemporaryDirectory(prefix="esp32-rxquiet-") as directory:
            cpp = Path(directory) / "test.cpp"
            exe = cpp.with_suffix("")
            cpp.write_text(harness)
            compiled = subprocess.run(
                [compiler, "-std=c++17", "-Wall", "-Wextra", "-Werror", *flags, str(cpp), "-o", str(exe)],
                capture_output=True, text=True,
            )
            self.assertEqual(compiled.returncode, 0, compiled.stderr)
            ran = subprocess.run([str(exe)], capture_output=True, text=True, timeout=5)
            self.assertEqual(ran.returncode, 0, ran.stderr)


if __name__ == "__main__":
    unittest.main()
