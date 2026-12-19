#pragma once

#include "Bq4050Bus.h"

#include <helpers/CLICommandUtils.h>

namespace solar {

// TI SLUUAQ3A, table 14-1. Read a whole 32-byte window even for one
// threshold so its recovery, delay and neighbouring bytes are verified too.
constexpr uint16_t Voltage = 0x447d, Current = 0x4497, Temperature = 0x44b5;
struct Trip {
  const char *name;
  uint16_t base;
  uint8_t offset, recovery, delayOffset, bit;
  bool lower;
};

static const Trip trips[] = {
  { "cuv", Voltage, 4, 7, 6, 0, true },         { "cov.low", Voltage, 9, 18, 17, 1, false },
  { "cov", Voltage, 11, 20, 17, 1, false },     { "cov.high", Voltage, 13, 22, 17, 1, false },
  { "cov.rec", Voltage, 15, 24, 17, 1, false }, { "occ1", Current, 0, 6, 2, 2, false },
  { "occ2", Current, 3, 6, 5, 3, false },       { "ocd1", Current, 9, 15, 11, 4, true },
  { "ocd2", Current, 12, 15, 14, 5, true },     { "otc", Temperature, 0, 3, 2, 12, false },
  { "otd", Temperature, 5, 8, 7, 13, false },   { "otf", Temperature, 10, 13, 12, 16, false },
  { "utc", Temperature, 15, 18, 17, 26, true }, { "utd", Temperature, 20, 23, 22, 27, true }
};

inline int value(const uint8_t *data, unsigned offset) {
  return int16_t(word(data + offset));
}

inline const char *tempText(char (&out)[10], int16_t tenths) {
  const int mag = tenths < 0 ? -tenths : tenths;
  snprintf(out, sizeof(out), "%s%d.%d", tenths < 0 ? "-" : "", mag / 10, mag % 10);
  return out;
}

inline bool validChange(const Trip &t, int next, const uint8_t *data) {
  const int trip = value(data, t.offset), recovery = value(data, t.recovery);
  if (t.lower ? next >= recovery : next <= recovery) return false;
  // Never widen voltage/current protections or allow colder charging.
  // Discharge has its own limit on the original wide-temperature Li-ion pack.
  if (t.bit != 27 && (t.lower ? next < trip : next > trip)) return false;
  switch (t.bit) {
  case 0:
    return next >= 2500 && next <= 3600;
  case 1:
    return next >= 3600 && next <= 4300;
  case 2:
    return next > 0 && next < value(data, 3);
  case 3:
    return next > 0 && next > value(data, 0);
  case 4:
    return next < 0 && next > value(data, 12);
  case 5:
    return next < 0 && next < value(data, 9);
  case 12:
    return next <= 550 && recovery > value(data, 18);
  case 13:
    return next <= 600 && recovery > value(data, 23);
  case 16:
    return next <= 800 && recovery > 0;
  case 26:
    return next >= 0 && recovery < value(data, 3);
  case 27:
    return next >= -200 && recovery < value(data, 8);
  default:
    return false;
  }
}

template <class Bus> bool limits(Bus &gauge, const char *key, bool set, char *out, size_t size) {
  const Trip *field = nullptr;
  int32_t requested = 0;
  if (set || !strncmp(key, ".limit ", 7)) {
    const char *tokens[3];
    size_t n;
    char buf[52];
    if (!strncmp(key, ".limit ", 7) &&
        mesh::cli::splitWhitespaceFieldsStrict(key + 7, buf, sizeof(buf), tokens, 3, n) &&
        (set ? n == 3 && !strcmp(tokens[2], "confirm") &&
                   mesh::cli::parseIntegerStrict(tokens[1], requested) && requested >= -32768 &&
                   requested <= 32767
             : n == 1)) {
      for (const auto &t : trips)
        if (!strcmp(tokens[0], t.name)) field = &t;
    }
    if (!field) {
      snprintf(out, size,
               "ERR use get bms.limit FIELD or set bms.limit FIELD integer confirm (C, mV, signed mA)");
      return true;
    }
  }
  const uint16_t base = field                                                               ? field->base
                        : !strcmp(key, ".limits.voltage")                                   ? Voltage
                        : (!strcmp(key, ".limits.current") || !strcmp(key, ".limits.amps")) ? Current
                        : !strcmp(key, ".limits.temp")                                      ? Temperature
                                                                                            : 0;
  if (!base && strcmp(key, ".limits") && strcmp(key, ".profile") && strcmp(key, ".limits.charge")) {
    snprintf(out, size, "ERR use get bms.support");
    return true;
  }

  uint32_t op;
  if (!gauge.status(0x54, op)) return false;
  const unsigned access = (op >> 8) & 3;
  if (access != 1 && access != 2) {
    snprintf(out, size, "ERR gauge %s, data flash unavailable", access == 3 ? "sealed" : "access unknown");
    return true;
  }
  uint8_t data[32];
  if (!strcmp(key, ".profile")) {
    if (!gauge.block(0x4579, data)) return false;
    const unsigned sensors = data[0], modes = data[1], cells = (data[2] & 3) + 1;
    if (!gauge.block(0x444d, data)) return false;
    snprintf(out, size, "> %uS design=%umAh FD=%d/%dmV TD=%d/%dmV temp_enable=%02X temp_mode=%02X", cells,
             unsigned(word(data)), value(data, 11), value(data, 13), value(data, 23), value(data, 25),
             sensors, modes);
    return true;
  }
  if (!strcmp(key, ".limits.charge")) {
    if (!gauge.block(0x453c, data)) return false;
    snprintf(out, size, "> gauge mV/mA low=%d/%d,%d,%d std=%d/%d,%d,%d high=%d/%d,%d,%d rec=%d/%d,%d,%d",
             value(data, 0), value(data, 2), value(data, 4), value(data, 6), value(data, 8), value(data, 10),
             value(data, 12), value(data, 14), value(data, 16), value(data, 18), value(data, 20),
             value(data, 22), value(data, 24), value(data, 26), value(data, 28), value(data, 30));
    return true;
  }
  if (!gauge.block(Voltage, data)) return false;
  const uint32_t enabled = dword(data);
  if (!base) {
    const int cuv = value(data, 4), cov = value(data, 11);
    if (!gauge.block(Current, data)) return false;
    const int occ = value(data, 0), ocd = value(data, 9);
    if (!gauge.block(Temperature, data)) return false;
    char a[10], b[10], c[10], d[10];
    snprintf(out, size, "> cell=%d..%dmV occ1=%dmA ocd1=%dmA charge=%s..%sC discharge=%s..%sC enabled=%08lX",
             cuv, cov, occ, ocd, tempText(a, value(data, 15)), tempText(b, value(data, 0)),
             tempText(c, value(data, 20)), tempText(d, value(data, 5)), (unsigned long)enabled);
    return true;
  }
  if (base != Voltage && !gauge.block(base, data)) return false;
  if (!field) {
    if (base == Temperature) {
      char a[10], b[10], c[10], d[10], e[10];
      snprintf(out, size, "> C utc=%s otc=%s utd=%s otd=%s otf=%s enabled=%08lX",
               tempText(a, value(data, 15)), tempText(b, value(data, 0)), tempText(c, value(data, 20)),
               tempText(d, value(data, 5)), tempText(e, value(data, 10)), (unsigned long)enabled);
    } else if (base == Current) {
      snprintf(out, size, "> mA occ1=%d occ2=%d recovery=%d ocd1=%d ocd2=%d recovery=%d enabled=%08lX",
               value(data, 0), value(data, 3), value(data, 6), value(data, 9), value(data, 12),
               value(data, 15), (unsigned long)enabled);
    } else {
      snprintf(out, size, "> cell mV cuv=%d cov.low=%d cov=%d cov.high=%d cov.rec=%d enabled=%08lX",
               value(data, 4), value(data, 9), value(data, 11), value(data, 13), value(data, 15),
               (unsigned long)enabled);
    }
    return true;
  }
  const Trip &t = *field;
  const int old = value(data, t.offset), recovery = value(data, t.recovery);
  const bool active = (enabled & (1UL << t.bit)) != 0;
  if (!set) {
    char a[10], b[10];
    if (base == Temperature)
      snprintf(out, size, "> %s %s trip=%sC recovery=%sC delay=%us", t.name, active ? "on" : "off",
               tempText(a, old), tempText(b, recovery), unsigned(data[t.delayOffset]));
    else
      snprintf(out, size, "> %s %s %s trip=%d recovery=%d delay=%us", t.name, active ? "on" : "off",
               base == Voltage ? "mV" : "mA", old, recovery, unsigned(data[t.delayOffset]));
    return true;
  }
  const int next = base == Temperature ? requested * 10 : requested;
  if (!active) {
    snprintf(out, size, "ERR %s protection is off. No settings changed", t.name);
    return true;
  }
  if (!validChange(t, next, data)) {
    snprintf(out, size, "ERR outside permitted range or conflicts with recovery or another tier");
    return true;
  }
  if (next == old) {
    snprintf(out, size, "OK unchanged");
    return true;
  }
  uint8_t check[32];
  uint32_t faults;
  if (!gauge.block(0x4085, check) || !gauge.status(0x51, faults)) return false;
  if (check[0] != 6 || (memcmp(check + 1, "BQ4050", 6) && memcmp(check + 1, "bq4050", 6)) || check[21] != 4 ||
      memcmp(check + 22, "LION", 4) || faults || (op & (1UL << 12))) {
    snprintf(out, size, "ERR require BQ4050 LION profile with no active faults");
    return true;
  }
  if (!gauge.block(0x4579, check)) return false;
  const unsigned cellSensors = check[0] & ~check[1] & 0x1e;
  const unsigned cells = (check[2] & 3) + 1;
  // Original MeshTower Li-ion boards also ship with four cells. Some 4S
  // profiles have both cold protections off. Only allow tightening active
  // trips there. A cold-limit edit always requires BOTH cold protections.
  const uint32_t cold = 0x0c000000UL; // UTC and UTD
  const uint32_t required = 0x303fUL; // CUV, COV, OCC1/2, OCD1/2, OTC, OTD
  // Match the four protection bytes from the published V1 Li-ion dumps
  // exactly. Disabled trips were rejected before validChange() above.
  const bool coldOff4S = cells == 4 && enabled == 0x039535ffUL;
  if ((cells != 3 && cells != 4) || !cellSensors || (enabled & required) != required ||
      (!coldOff4S && (enabled & cold) != cold)) {
    snprintf(out, size, "ERR require protected 3S or 4S Li-ion pack and cell thermistor");
    return true;
  }
  if (base == Temperature) {
    uint16_t temp;
    uint8_t sensors[14];
    if (!gauge.read(0x08, temp) || !gauge.block(0x72, sensors)) return false;
    for (unsigned i = 1; i <= 4; ++i) {
      if (!(cellSensors & (1U << i))) continue;
      const int reading = value(sensors, 2 * i) - 2732;
      if (reading <= 0 || reading >= 450 ||
          (t.bit != 16 && (t.lower ? reading <= next : reading >= next))) {
        snprintf(out, size, "ERR check cell thermistor TS%u", i);
        return true;
      }
    }
    const int now = int(temp) - 2732;
    const int measured = t.bit == 16 ? value(sensors, 12) - 2732 : now;
    if (value(data, 15) < 0 || value(data, 18) <= value(data, 15) || now <= 0 || now >= 450 ||
        measured <= 0 || (t.lower ? measured <= next : measured >= next)) {
      snprintf(out, size, "ERR check charge protection and live temperature");
      return true;
    }
  } else if (base == Current) {
    uint16_t current;
    if (!gauge.read(0x0a, current)) return false;
    if (t.lower ? int16_t(current) <= next : int16_t(current) >= next) {
      snprintf(out, size, "ERR would trip at live current");
      return true;
    }
  } else {
    if (!gauge.block(0x71, check)) return false;
    for (unsigned i = 0; i < cells; i++) {
      const int mv = value(check, 2 * i);
      if (mv <= 0 || (t.lower ? mv <= next : mv >= next)) {
        snprintf(out, size, "ERR check live cell voltages");
        return true;
      }
    }
  }
  if (!gauge.block(base, check) || memcmp(check, data, sizeof(data))) return false;
  if (gauge.writeTrip(base + t.offset, int16_t(next))) {
    delay(100);
    data[t.offset] = uint8_t(next);
    data[t.offset + 1] = uint8_t(uint16_t(next) >> 8);
    if (gauge.block(base, check) && !memcmp(check, data, sizeof(data))) {
      snprintf(out, size, "OK %s verified", t.name);
      return true;
    }
  }
  snprintf(out, size, "ERR write unverified. Read bms.limit %s before retrying", t.name);
  return true;
}

} // namespace solar
