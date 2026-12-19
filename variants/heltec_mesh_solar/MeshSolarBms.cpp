#include "SolarLimits.h"
#include "meshSolarApp.h"

#include <Arduino.h>
#include <CayenneLPP.h>
#include <helpers/HeltecBms.h>

// Defined by Heltec's pinned Mesh Solar library. meshSolarStart() configures
// this dedicated bus on P1.01/P1.00. Never instantiate it on a Tower V2.
extern SoftwareWire SoftWire;

namespace mesh {
namespace power {
namespace {
solar::Bq4050Bus<SoftwareWire> gauge(SoftWire);
SemaphoreHandle_t mutex = nullptr;

struct Lock {
  bool held;
  Lock() : held(mutex && xSemaphoreTake(mutex, 0) == pdTRUE) {}
  ~Lock() {
    if (held) xSemaphoreGive(mutex);
  }
};

bool validTemp(uint16_t kelvin10) {
  return kelvin10 >= 1732 && kelvin10 <= 4232;
}
const char *formatTemp(char (&out)[10], uint16_t kelvin10) {
  return validTemp(kelvin10) ? solar::tempText(out, int(kelvin10) - 2732) : "n/a";
}

bool report(const char *key, char *out, size_t size) {
  uint16_t mv, ma, average, temp, soc;
  if (!*key) {
    if (!gauge.read(9, mv) || !mv || mv == 0xffff || !gauge.read(10, ma) || !gauge.read(8, temp) ||
        !gauge.read(13, soc) || soc > 100)
      return false;
    char c[10];
    snprintf(out, size, "> BQ4050 %umV %+dmA %u%% temp=%s%s", unsigned(mv), int16_t(ma), unsigned(soc),
             formatTemp(c, temp), validTemp(temp) ? "C" : "");
  } else if (!strcmp(key, ".current") || !strcmp(key, ".amps")) {
    if (!gauge.read(10, ma) || !gauge.read(11, average)) return false;
    snprintf(out, size, "> current=%+dmA average=%+dmA (+charge -discharge)", int16_t(ma), int16_t(average));
  } else if (!strcmp(key, ".voltage") || !strcmp(key, ".cells")) {
    uint8_t data[32];
    if (!gauge.block(0x71, data) || !gauge.read(9, mv) || !mv || mv == 0xffff) return false;
    char cells[4][8];
    for (unsigned i = 0; i < 4; i++) {
      const unsigned v = solar::word(data + i * 2);
      if (v && v != 0xffff)
        snprintf(cells[i], sizeof(cells[i]), "%u", v);
      else
        strcpy(cells[i], "n/a");
    }
    snprintf(out, size, "> mV sum=%u BAT=%u PACK=%u cells=%s,%s,%s,%s", unsigned(mv),
             unsigned(solar::word(data + 8)), unsigned(solar::word(data + 10)), cells[0], cells[1], cells[2],
             cells[3]);
  } else if (!strcmp(key, ".temp")) {
    uint8_t data[14];
    if (!gauge.block(0x72, data) || !gauge.read(8, temp)) return false;
    char texts[8][10];
    const char *t[7];
    for (unsigned i = 0; i < 7; i++)
      t[i] = formatTemp(texts[i], solar::word(data + 2 * i));
    snprintf(out, size, "> C gauge=%s cell=%s FET=%s TS1=%s TS2=%s TS3=%s TS4=%s internal=%s",
             formatTemp(texts[7], temp), t[5], t[6], t[1], t[2], t[3], t[4], t[0]);
  } else if (!strcmp(key, ".status") || !strcmp(key, ".faults")) {
    uint32_t op, faults;
    if (!gauge.status(0x54, op) || !gauge.status(0x51, faults)) return false;
    const char *modes[] = { "unknown", "full", "unsealed", "sealed" };
    snprintf(out, size, "> %s CHG=%u DSG=%u op=%08lX safety=%08lX", modes[(op >> 8) & 3],
             unsigned((op >> 2) & 1), unsigned((op >> 1) & 1), (unsigned long)op, (unsigned long)faults);
    for (const auto &t : solar::trips) {
      if (!(faults & (1UL << t.bit)) || (t.bit == 1 && strcmp(t.name, "cov"))) continue;
      const size_t used = strlen(out);
      snprintf(out + used, size - used, " %s", t.name);
    }
  } else if (!strcmp(key, ".capacity")) {
    uint16_t mode, remaining, full, design, cycles;
    if (!gauge.read(3, mode) || !gauge.read(15, remaining) || !gauge.read(16, full) ||
        !gauge.read(24, design) || !gauge.read(23, cycles) || !gauge.read(13, soc) || soc > 100)
      return false;
    snprintf(out, size, "> %u%% remaining=%u full=%u design=%u (%s) cycles=%u", unsigned(soc),
             unsigned(remaining), unsigned(full), unsigned(design), mode & 0x8000 ? "10mWh" : "mAh",
             unsigned(cycles));
  } else if (!strcmp(key, ".charge")) {
    if (!gauge.read(20, ma) || !gauge.read(21, mv)) return false;
    snprintf(out, size, "> gauge request %umA %umV. CN3795 charger is hardware-set", unsigned(ma),
             unsigned(mv));
  } else if (!strcmp(key, ".probe")) {
    uint8_t data[2];
    if (!gauge.block(1, data)) return false;
    snprintf(out, size, "> Mesh Solar 0x0B device=%04X", unsigned(solar::word(data)));
  } else {
    return solar::limits(gauge, key, false, out, size);
  }
  return true;
}
} // namespace

void beginSolarBms() {
  meshSolarStart();
  mutex = xSemaphoreCreateMutex();
}

uint16_t solarBatteryMv() {
  Lock lock;
  if (!lock.held) return 0;
  // Preserve the original BAT pin source. Do not call the vendor's bulk
  // refresh, which dereferences missing DF blocks on a sealed/absent pack.
  static uint32_t last;
  static uint16_t mv;
  static bool sampled;
  const uint32_t now = millis();
  if (!sampled || uint32_t(now - last) >= 1000) {
    uint8_t data[32];
    mv = gauge.block(0x71, data) ? solar::word(data + 8) : 0;
    if (mv == 0xffff) mv = 0;
    last = now;
    sampled = true;
  }
  return mv;
}

void addSolarBmsTelemetry(CayenneLPP &telemetry) {
  Lock lock;
  if (!lock.held) return;
  uint16_t v;
  if (gauge.read(8, v) && validTemp(v)) telemetry.addTemperature(2, (int(v) - 2732) / 10.0f);
  if (gauge.read(13, v) && v <= 100) telemetry.addPercentage(2, v);
  // LPP current is unsigned. Separate charge and discharge, never wrap.
  if (gauge.read(10, v)) {
    const int ma = int16_t(v);
    telemetry.addCurrent(2, ma > 0 ? ma / 1000.0f : 0);
    telemetry.addCurrent(3, ma < 0 ? -ma / 1000.0f : 0);
  }
}

bool handleHeltecBmsCommand(MainBoard &, const char *command, char *reply, size_t capacity, BmsAccess access) {
  if (strncmp(command, "get bms", 7) && strncmp(command, "set bms", 7)) return false;
  const char *key = command + 7;
  if (*key && *key != '.' && *key != ' ') return false;
  if (!capacity) return true;
  const bool set = *command == 's';
  if (set && access != BmsAccess::Local && access != BmsAccess::RemoteAdmin) {
    snprintf(reply, capacity, "ERR BMS changes require admin login or local access");
    return true;
  }
  if (!set && !strcmp(key, ".support")) {
    snprintf(reply, capacity,
             "> BQ4050 get bms.voltage .current .temp .status .capacity .charge .profile .limits "
             ".limit FIELD%s", access == BmsAccess::RemoteReadOnly ? "" : " | set bms.limit FIELD INTEGER confirm");
    return true;
  }
  Lock lock;
  if (!lock.held)
    snprintf(reply, capacity, "ERR BQ4050 busy or unavailable");
  else if (!(set ? solar::limits(gauge, key, true, reply, capacity) : report(key, reply, capacity)))
    snprintf(reply, capacity, "ERR BQ4050 unavailable or invalid response");
  return true;
}

} // namespace power
} // namespace mesh
