#pragma once

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <memory>
#include <new>
#include "EmergencyPowerPolicy.h"

#ifndef MESH_ENABLE_FLOOD_RULE_ACTIVITY
#define MESH_ENABLE_FLOOD_RULE_ACTIVITY 1
#endif
#ifndef MESH_FLOOD_RULE_ACTIVITY_RTC
#define MESH_FLOOD_RULE_ACTIVITY_RTC 0
#endif
#if MESH_FLOOD_RULE_ACTIVITY_RTC
#if !defined(ESP32_PLATFORM) || !MESH_ENABLE_FLOOD_RULE_ACTIVITY
#error "RTC flood activity requires an enabled ESP32 filter engine"
#endif
#include <esp_attr.h>
#endif

namespace mesh { namespace flood_activity {

#if MESH_FLOOD_RULE_ACTIVITY_RTC
void* rtcHistory();  // The single role in this image supplies its typed bank.
#endif

template <typename Mask>
void mark(Mask* actions, unsigned slot) {
  if (MESH_ENABLE_FLOOD_RULE_ACTIVITY && actions) *actions |= Mask(1) << slot;
}

template <size_t Slots, typename Mask>
class Week {
  static constexpr unsigned Days = 7;
  static constexpr unsigned DaysPerPage = 3;
  static constexpr uint32_t SecondsPerDay = 86400;
  struct Day {
    uint32_t utc_day = 0;
    uint32_t packets = 0;
    uint32_t filtered[Slots] = {};
  };
  static_assert(Slots <= sizeof(Mask) * 8, "Rule slots must fit in the action mask");
  static_assert(sizeof(Day) == (Slots + 2) * sizeof(uint32_t), "Update the activity heap budget");

#if MESH_FLOOD_RULE_ACTIVITY_RTC
  Day* history() const { return static_cast<Day*>(rtcHistory()); }
#else
  std::unique_ptr<Day[]> owned_days;
  Day* history() const { return owned_days.get(); }
#endif
  bool allocation_failed = false;

  static const char* selector(const char* command, bool aliases) {
    const char* const families[] = {"get flood.filter.stats", "get flood.rule.stats", "get fr.stats"};
    for (size_t i = 0; i < (aliases ? 3u : 1u); ++i) {
      const size_t length = strlen(families[i]);
      if (strncmp(command, families[i], length) == 0
          && (command[length] == '.' || command[length] == ' ' || command[length] == 0))
        return command + length;
    }
    return nullptr;
  }

  static unsigned readNumber(const char*& cursor, unsigned maximum) {
    unsigned value = 0;
    while (*cursor >= '0' && *cursor <= '9') {
      value = value * 10 + unsigned(*cursor++ - '0');
      if (value > maximum) return maximum + 1;
    }
    return value;
  }

public:
#if MESH_FLOOD_RULE_ACTIVITY_RTC
  using Storage = Day[Days];
  Week() {
    Day* const days = history();
    for (unsigned i = 0; i < Days; ++i) days[i] = Day{};
  }
#endif
  void record(uint32_t epoch, Mask actions) {
    if (!MESH_ENABLE_FLOOD_RULE_ACTIVITY || !emergencypower::State::usesRtc(epoch) || allocation_failed) return;
#if !MESH_FLOOD_RULE_ACTIVITY_RTC
    if (!owned_days) {
      owned_days.reset(new (std::nothrow) Day[Days]);
      if (!owned_days) { allocation_failed = true; return; }
    }
#endif
    const uint32_t utc_day = epoch / SecondsPerDay;
    Day& day = history()[utc_day % Days];
    if (day.utc_day > utc_day) return;  // A backward correction cannot replace newer history.
    if (day.utc_day != utc_day) {
      day = Day{};
      day.utc_day = utc_day;
    }
    if (day.packets == UINT32_MAX) return;
    ++day.packets;
    for (size_t slot = 0; actions && slot < Slots; ++slot, actions >>= 1) {
      if (actions & 1) ++day.filtered[slot];
    }
  }

  void clearRule(size_t slot) {
    auto* days = history();
    if (MESH_ENABLE_FLOOD_RULE_ACTIVITY && days)
      for (unsigned i = 0; i < Days; ++i) days[i].filtered[slot] = 0;
  }

  void clearRules() {
    auto* days = history();
    if (MESH_ENABLE_FLOOD_RULE_ACTIVITY && days)
      for (unsigned i = 0; i < Days; ++i) memset(days[i].filtered, 0, sizeof(days[i].filtered));
  }

  template <typename IsActive>
  bool handleGet(const char* command, char* reply, size_t capacity, uint32_t epoch,
                 unsigned slots, bool aliases, IsActive isActive) const {
    if (!MESH_ENABLE_FLOOD_RULE_ACTIVITY) return false;
    const char* cursor = selector(command, aliases);
    if (!cursor) return false;
    if (*cursor == '.') ++cursor;
    const unsigned slot = readNumber(cursor, slots);
    const bool page_given = *cursor == ' ';
    while (*cursor == ' ') ++cursor;
    const unsigned page = page_given ? readNumber(cursor, 2) : 0;
    while (*cursor == ' ') ++cursor;
    if (!slot || slot > slots || page > 2 || *cursor) {
      snprintf(reply, capacity, "Err - use: get flood.filter.stats.<1-%u> [0-2]", slots);
      return true;
    }
    if (!isActive(slot - 1)) {
      snprintf(reply, capacity, "Err - empty filter slot");
      return true;
    }
    const bool clock_ready = emergencypower::State::usesRtc(epoch);
    if (!clock_ready || allocation_failed) {
      snprintf(reply, capacity, "Err - filter stats %s", !clock_ready ? "need UTC clock" : "unavailable");
      return true;
    }

    static const char* const weekdays[] = {"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};
    const uint32_t today = epoch / SecondsPerDay;
    const Day* days = history();
    int written = snprintf(reply, capacity, "Rule %u %u/3 UTC\nDay Packets Filtered %%", slot, page + 1);
    for (unsigned age = page * DaysPerPage; age < Days && age < (page + 1) * DaysPerPage; ++age) {
      if (written < 0 || size_t(written) >= capacity) break;
      const uint32_t utc_day = today - age;
      const Day* day = days ? &days[utc_day % Days] : nullptr;
      const bool current = day && day->utc_day == utc_day;
      const uint32_t packets = current ? day->packets : 0;
      const uint32_t filtered = current ? day->filtered[slot - 1] : 0;
      const char* weekday = weekdays[(utc_day + 4) % Days];  // Unix epoch was Thursday.
      char percent[16] = "n/a";
      if (packets) {
        const unsigned scaled = unsigned((uint64_t(filtered) * 10000 + packets / 2) / packets);
        snprintf(percent, sizeof(percent), "%u.%02u%%", scaled / 100, scaled % 100);
      }
      const size_t offset = size_t(written);
      const int added = snprintf(reply + offset, capacity - offset, "\n%s %lu %lu %s",
                                 weekday, (unsigned long)packets, (unsigned long)filtered, percent);
      if (added < 0) break;
      written += added;
    }
    return true;
  }
};

} } // namespace mesh::flood_activity
