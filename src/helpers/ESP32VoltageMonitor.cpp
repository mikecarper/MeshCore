#if defined(ESP32_PLATFORM)
#include <target.h>
#include <Preferences.h>
#include "esp32/VoltageMonitor.h"
#include "esp32/VoltagePolicy.h"
#include "ESP32GpioHold.h"

#if defined(TBEAM_1W)
#define MESH_VBAT_PIN BATTERY_PIN
#elif defined(PIN_VBAT_READ)
#define MESH_VBAT_PIN PIN_VBAT_READ
#endif

#if defined(MESH_VBAT_PIN) && !defined(HAS_EXTERNAL_WATCHDOG)
#define MESH_VBAT_MONITOR 1
#if CONFIG_IDF_TARGET_ESP32 || CONFIG_IDF_TARGET_ESP32S3
#define MESH_VBAT_ULP 1
#include "esp32/VoltageUlp.h"
#endif
#endif

namespace mesh { namespace esp32 { namespace voltage {
#if MESH_VBAT_MONITOR
namespace {
#ifdef TBEAM_1W
constexpr unsigned Cells = 2;
#else
constexpr unsigned Cells = 1;
#endif
constexpr int Pin = MESH_VBAT_PIN;
#if defined(PIN_ADC_CTRL) && !defined(RAK_3112)
// The 3112 defines a control pin but uses an always-connected divider.
constexpr int Gate = PIN_ADC_CTRL;
#else
constexpr int Gate = -1;
#endif
enum class Monitor : uint8_t { Hourly, Direct, Pulse, Held };
constexpr uint32_t RecoveryMagic = 0x56424d32;
struct Recovery {
  uint32_t magic;
  float calibration;
  uint16_t resume;
  bool active;
  Monitor monitor;
};
RTC_DATA_ATTR Recovery recovery = {};
Policy settings;
LowSamples& samples = mesh::power::batteryCutoffSamples();
bool loaded = false, bootPending = true;
uint16_t requested = 0;

void load() {
  if (loaded) return;
  settings.cutoff = mesh::power::defaultCutoff(Cells);
  settings.boot = mesh::power::defaultBootlock(0, Cells);
  settings.timer = false;
  Preferences prefs;
  if (prefs.begin("mesh-voltage", true)) {
    settings.unpack(prefs.getUInt("policy", 0), Cells);
    prefs.end();
  }
  loaded = true;
}

bool save(const Policy& next) {
  Preferences prefs;
  if (!prefs.begin("mesh-voltage", false)) return false;
  const bool ok = prefs.putUInt("policy", next.pack()) == sizeof(uint32_t)
      && prefs.getUInt("policy", 0) == next.pack();
  prefs.end();
  if (ok) {
    settings = next;
    samples = {};
    bootPending = false; // boot lock is for the next boot
  }
  return ok;
}

// Reviewed divider loads and wake constraints are in docs/battery_monitoring.md.
// A new target with an ADC pin alone has no known current budget.
Monitor selectMonitor() {
#if MESH_VBAT_ULP
  if (settings.timer || ulp::channel(Pin) < 0 || !ulp::available()) return Monitor::Hourly;
#if defined(HELTEC_LORA_V4)
  // Only the KCT8103L revision has the high-impedance GPIO37 drive.
  if (Pin == 1 && Gate == 37 && board.loRaFEMControl.getFEMType() == KCT8103L_PA)
    return Monitor::Held;
#elif defined(HELTEC_WIRELESS_TRACKER) || defined(HELTEC_TRACKER_V1_1) || defined(HELTEC_TRACKER_V2) || \
      defined(MESHNOLOGY_W12) || defined(HELTEC_RC32)
  if (Gate >= 0 && supportsRtcGpio(static_cast<gpio_num_t>(Gate))) return Monitor::Pulse;
#elif defined(HELTEC_V4_R8) || defined(LILYGO_T3S3) || defined(TBEAM_1W) || defined(LILYGO_TDECK) || \
      defined(M5STACK_CARDPUTER_ADV) || defined(LILYGO_TLORA) || defined(RAK_3112)
  if (Gate < 0) return Monitor::Direct;
#endif
#endif
  return Monitor::Hourly;
}

bool externallyPowered() {
  return board.isUsbHostConnected() || board.isExternalPowered();
}

void releaseGate(bool active) {
  if (Gate < 0) return;
  const auto pin = static_cast<gpio_num_t>(Gate);
  deinitRtcGpioIfSupported(pin);
  releaseOutputAfterDeepSleep(pin, !active);
  pinMode(Gate, OUTPUT);
  digitalWrite(Gate, !active);
}

#if MESH_VBAT_ULP
uint16_t rawCounts(bool active) {
  if (Gate >= 0) {
    digitalWrite(Gate, active);
    delay(15);
  }
  analogReadResolution(12);
  analogRead(Pin);
  uint32_t total = 0;
  for (unsigned i = 0; i < 8; ++i) total += analogRead(Pin);
  if (Gate >= 0) digitalWrite(Gate, !active);
  return (total + 4) / 8;
}
#endif

void arm(uint16_t mv) {
  bool started = false;
#if MESH_VBAT_ULP
  if (recovery.monitor != Monitor::Hourly && validReading(mv, Cells)) {
    const uint16_t threshold = wakeCounts(rawCounts(recovery.active), mv, recovery.resume);
    // GPIO37 is digital-only. Latch it once, never address it as an RTC pad.
    const bool held = recovery.monitor == Monitor::Held;
    if (threshold && (!held || holdOutputForDeepSleep(static_cast<gpio_num_t>(Gate), recovery.active) == ESP_OK))
      started = ulp::start(Pin, held ? -1 : Gate, recovery.active, threshold);
    if (!started) {
      ulp_timer_stop();
      esp_sleep_disable_wakeup_source(ESP_SLEEP_WAKEUP_ULP);
      releaseGate(recovery.active);
    }
  }
#endif
  // Revalidate occasionally even if ULP setup succeeded. A shifted ADC
  // scale or a failed conversion must never leave a solar node stranded.
  if (!started && Gate >= 0)
    holdOutputForDeepSleep(static_cast<gpio_num_t>(Gate), !recovery.active);
  const uint32_t seconds = started ? BackupSeconds : TimerSeconds;
  if (esp_sleep_enable_timer_wakeup(seconds * 1000000ULL) != ESP_OK && !started)
    esp_restart();
}

} // namespace

void checkWake() {
  if (esp_reset_reason() != ESP_RST_DEEPSLEEP || recovery.magic != RecoveryMagic) return;
#if MESH_VBAT_ULP
  if (recovery.monitor != Monitor::Hourly) ulp_timer_stop();
#endif
  releaseGate(recovery.active);
#ifdef MESH_VBAT_AUTO_POLARITY
  board.restoreBatteryGate(recovery.active);
#endif
  const float previous = board.getAdcMultiplier();
  board.setAdcMultiplier(recovery.calibration);
  uint16_t mv = board.getBattMilliVolts();
  if (validReading(mv, Cells) && mv >= recovery.resume) {
    delay(25);
    mv = board.getBattMilliVolts();
  }
  if (!externallyPowered() && (!validReading(mv, Cells) || mv < recovery.resume)) {
    // No radio, filesystem, display or network startup on a failed check.
    esp_sleep_disable_wakeup_source(ESP_SLEEP_WAKEUP_ALL);
    arm(mv);
    commitTerminalDeepSleepHolds();
    esp_deep_sleep_start();
  }
  board.setAdcMultiplier(previous);
  recovery.magic = 0;
}

void armRecovery() {
  if (!requested) return;  // user power-off stays off
  recovery.magic = RecoveryMagic;
  recovery.calibration = board.getAdcMultiplier();
  recovery.resume = requested;
  // On subsequent low wakes the FEM and other peripherals are still off.
  recovery.monitor = selectMonitor();
#ifdef MESH_VBAT_AUTO_POLARITY
  recovery.active = board.batteryGateActive();
#else
  recovery.active = true;
#endif
  arm(board.getBattMilliVolts());
}

AutomaticShutdown::AutomaticShutdown(uint16_t cutoff) {
  load();
  requested = settings.boot > cutoff ? settings.boot : cutoff + 200 * Cells;
}
AutomaticShutdown::~AutomaticShutdown() { requested = 0; }

void service(bool busy, bool (*ready)()) {
  load();
  if (!(settings.cutoff || (bootPending && settings.boot))) return;
  samples.cutoff = settings.cutoff;
  samples.minimum = 1000 * Cells;
  const uint32_t now = millis();
  if (!samples.due(now) || busy || board.isOTAUpdateRunning() || board.isRadioTestActive()
      || (ready && !ready())) return;
  const uint16_t mv = board.getBattMilliVolts();
  const bool external = externallyPowered();
  const bool valid = validReading(mv, Cells);
  const bool bootLow = bootPending && settings.boot && mv < settings.boot;
  if (external || (valid && !bootLow)) bootPending = false;
  if (bootLow && valid && !external) {
    // At the first idle point the role has loaded its saved ADC calibration.
    // Confirm a low startup reading without running the radio for a minute.
    for (unsigned i = 0; i < 2; ++i) {
      delay(25);
      const uint16_t check = board.getBattMilliVolts();
      if (!validReading(check, Cells) || check >= settings.boot || externallyPowered()) {
        samples.observe(now, false);
        return;
      }
    }
  } else if (!samples.observe(now, !external && valid && mv < settings.cutoff)) {
    return;
  }
  requested = settings.recovery(Cells);
  board.powerOff();
  requested = 0;
  samples = {};
}

bool command(const char* text, char* reply, size_t capacity) {
  const bool set = strncmp(text, "set pwrmgt.", 11) == 0;
  if (!set && strncmp(text, "get pwrmgt.", 11) != 0) return false;
  const char* key = text + 11;
  if (!set && !strcmp(key, "support")) {
    snprintf(reply, capacity, "> supported");
    return true;
  }
  const size_t len = strcspn(key, " \t");
  const bool boot = len == 8 && !strncmp(key, "bootlock", len);
  const bool monitor = len == 7 && !strncmp(key, "monitor", len);
  if (!boot && !monitor && !(len == 6 && !strncmp(key, "cutoff", len))) return false;
  const char* value = key + len;
  while (*value == ' ' || *value == '\t') ++value;
  load();
  Policy next = settings;
  if (set) {
    if (monitor) {
      if (!strcmp(value, "auto")) next.timer = false;
      else if (!strcmp(value, "timer")) next.timer = true;
      else { snprintf(reply, capacity, "Error: auto or timer"); return true; }
    } else if (!next.setLevel(boot, value, Cells)) {
      snprintf(reply, capacity, "Error: off or %u-%u mV, bootlock above cutoff",
               2500 * Cells, 4200 * Cells);
      return true;
    }
    if (!save(next)) { snprintf(reply, capacity, "Error: voltage save failed"); return true; }
  } else if (*value) {
    snprintf(reply, capacity, "Error: unexpected value");
    return true;
  }
  const char* prefix = set ? "OK" : ">";
  if (monitor) {
    const Monitor selected = selectMonitor();
    const char* mode = selected == Monitor::Held ? "ULP 60s GPIO37 held" :
                       selected == Monitor::Pulse ? "ULP 60s pulsed" :
                       selected == Monitor::Direct ? "ULP 60s" : "timer 1h";
    snprintf(reply, capacity, "%s %s, %s, cutoff=%u bootlock=%u resume=%u mV",
             prefix, settings.timer ? "timer" : "auto", mode, settings.cutoff,
             settings.boot, settings.recovery(Cells));
  } else {
    const unsigned level = boot ? settings.boot : settings.cutoff;
    if (level) snprintf(reply, capacity, "%s %u mV", prefix, level);
    else snprintf(reply, capacity, "%s off", prefix);
  }
  return true;
}

#else
void checkWake() {}
void armRecovery() {}
AutomaticShutdown::AutomaticShutdown(uint16_t) {}
AutomaticShutdown::~AutomaticShutdown() {}
void service(bool, bool (*)()) {}
bool command(const char*, char*, size_t) { return false; }
#endif
}}} // namespace mesh::esp32::voltage
#endif
