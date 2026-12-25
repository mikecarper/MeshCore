#pragma once
#include <time.h>
#include <zephyr/sys/timeutil.h>
#include <stdint.h>
class DateTime {
  struct tm value{};
public:
  DateTime(int y, int m, int d, int h, int min, int sec) {
    value.tm_year = y - 1900;
    value.tm_mon = m - 1;
    value.tm_mday = d;
    value.tm_hour = h;
    value.tm_min = min;
    value.tm_sec = sec;
  }
  uint32_t unixtime() const { return timeutil_timegm64(&value); }
  explicit DateTime(uint32_t stamp) {
    time_t t = stamp;
    gmtime_r(&t, &value);
  }
  int year() const { return value.tm_year + 1900; }
  int month() const { return value.tm_mon + 1; }
  int day() const { return value.tm_mday; }
  int hour() const { return value.tm_hour; }
  int minute() const { return value.tm_min; }
  int second() const { return value.tm_sec; }
};
