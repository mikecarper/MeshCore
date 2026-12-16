"""Run the Observer timezone parser with both firmware profiles."""
from pathlib import Path
import subprocess
import tempfile
import unittest

from test_mqtt_transport_results import method


PREAMBLE = r"""
#include <cassert>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
#define MQTT_DEBUG_PRINTLN(...) ((void)0)
enum { Last, First, Second, Third, Fourth };
enum { Sun = 1, Mar = 3, Apr = 4, Oct = 10, Nov = 11 };
struct TimeChangeRule {
  char abbrev[6];
  int8_t week, dow, month, hour;
  int offset;
  TimeChangeRule(const char* a, int8_t w, int8_t d, int8_t m, int8_t h, int o)
      : week(w), dow(d), month(m), hour(h), offset(o) {
    assert(strlen(a) < sizeof(abbrev));
    strcpy(abbrev, a);
  }
};
struct MQTTBridge {
  static bool timezoneRulesFromString(const char*, TimeChangeRule&, TimeChangeRule&);
};
"""

CHECKS = r"""
static void check(const TimeChangeRule& got, const TimeChangeRule& expected) {
  assert(!strcmp(got.abbrev, expected.abbrev));
  assert(got.week == expected.week && got.dow == expected.dow);
  assert(got.month == expected.month && got.hour == expected.hour);
  assert(got.offset == expected.offset);
}
static void match(const char* name, TimeChangeRule standard, TimeChangeRule daylight) {
  TimeChangeRule s{"",0,0,0,0,0}, d = s;
  assert(MQTTBridge::timezoneRulesFromString(name, d, s));
  check(s, standard);
  check(d, daylight);
}
static void fixed(const char* name, const char* label, int offset,
                  int month = Mar, int hour = 0) {
  TimeChangeRule r{label,Last,Sun,static_cast<int8_t>(month),static_cast<int8_t>(hour),offset};
  match(name,r,r);
}
static void reject(const char* name) {
  TimeChangeRule initial{"none",0,0,0,0,0}, d = initial, s = initial;
  assert(!MQTTBridge::timezoneRulesFromString(name,d,s));
  check(d,initial);
  check(s,initial);
}
int main() {
  fixed("UTC","UTC",0);
  fixed("UTC-7","UTC",-420);
  reject("unknown");
  reject("");
#ifdef PORTABLE_MQTT_OBSERVER
  fixed("GMT","UTC",0);
  fixed("GMT+2","UTC",120);
  fixed("-5","UTC",-300);
  reject("America/Los_Angeles");
  reject("PDT");
#else
  auto us = [](const char* name, const char* winter, const char* summer, int offset) {
    match(name,{winter,First,Sun,Nov,2,offset},{summer,Second,Sun,Mar,2,offset+60});
  };
  for (auto name : {"America/Los_Angeles","America/Vancouver","PDT","PST"})
    us(name,"PST","PDT",-480);
  for (auto name : {"America/Denver","MST","MDT"}) us(name,"MST","MDT",-420);
  for (auto name : {"America/Chicago","CST","CDT"}) us(name,"CST","CDT",-360);
  for (auto name : {"America/New_York","America/Toronto","EST","EDT"})
    us(name,"EST","EDT",-300);
  us("America/Anchorage","AKST","AKDT",-540);
  fixed("Pacific/Honolulu","HST",-600,Oct,2);
  for (auto name : {"Europe/London","BST","GMT"})
    match(name,{"GMT",Last,Sun,Oct,2,0},{"BST",Last,Sun,Mar,1,60});
  for (auto name : {"Europe/Paris","Europe/Berlin","CET","CEST"})
    match(name,{"CET",Last,Sun,Oct,3,60},{"CEST",Last,Sun,Mar,2,120});
  fixed("Europe/Moscow","MSK",180,Oct,3);
  fixed("Asia/Tokyo","JST",540,Oct,2);
  fixed("Asia/Shanghai","CST",480,Oct,2);
  fixed("Asia/Hong_Kong","CST",480,Oct,2);
  fixed("Asia/Kolkata","IST",330,Oct,2);
  fixed("Asia/Dubai","GST",240,Oct,2);
  fixed("Australia/Perth","AWST",480,Oct,2);
  for (auto name : {"Australia/Sydney","Australia/Melbourne"})
    match(name,{"AEST",First,Sun,Apr,3,600},{"AEDT",First,Sun,Oct,2,660});
  fixed("GMT+2","GMT",120);
  fixed("-5","TZ",-300);
  reject("AKDT");
  reject("pst");
#endif
}
"""


class TimezoneRules(unittest.TestCase):
    def test_observer_rules_and_portable_offsets(self):
        parser = method("src/helpers/bridges/MQTTBridge.cpp",
                        "bool MQTTBridge::timezoneRulesFromString(")
        with tempfile.TemporaryDirectory() as tmp:
            cpp = Path(tmp) / "zones.cpp"
            exe = Path(tmp) / "zones"
            cpp.write_text(PREAMBLE + parser + CHECKS)
            for flags in ([], ["-DPORTABLE_MQTT_OBSERVER"]):
                with self.subTest(flags=flags):
                    subprocess.run(["g++", "-std=c++11", "-Wall", "-Wextra", "-Werror",
                                    *flags, str(cpp), "-o", str(exe)], check=True)
                    subprocess.run([str(exe)], check=True)


if __name__ == "__main__":
    unittest.main()
