#pragma once

#include <stddef.h>
#include <stdint.h>
#include <helpers/ConfigFields.h>

namespace mesh {

// Decode one remote CLI history page and output it in bounded terminal writes.
class CompanionTelemetryTerminal {
public:
  bool start(const char* reply, float timezone_hours);
  static unsigned configRequest(const char* text) {
    return strncmp(text, "get config ", 11) == 0 ? config::pageNumber(text + 11) : 0;
  }
  bool startConfig(const char* reply, unsigned expected);
  bool active() const { return _stage != Stage::Idle; }
  void clear() { _stage = Stage::Idle; }
  size_t writeTablePage(char* text, size_t capacity);

  template <typename Output> void service(Output& output) {
    if (!active()) return;
    prepareLine();
    const size_t remaining = _line_length - _line_offset;
    const size_t written = output.write(
        reinterpret_cast<const uint8_t*>(_line + _line_offset), remaining);
    if (written < remaining) {
      _line_offset += written;
      return;
    }
    advanceLine();
  }

private:
  enum class Stage : uint8_t { Idle, Header, Rows, Prompt };
  enum : uint8_t { SameField = 1, NextField, Continued, Jump };

  void formatLine();
  void formatConfigLine();
  void prepareLine();
  void advanceLine();
  void formatGps(const char* timestamp);
  void formatExtrema();
  bool validExtrema(size_t length) const;

  // The config decoder shares the telemetry workspace and local paging.
  uint8_t _payload[157];
  uint16_t _config_page = 0;
  bool _more_config = false;
  uint8_t _config_pos = 0;
  uint8_t _config_field = 0;
  char _line[96];
  double _latitude = 0;
  double _longitude = 0;
  int16_t _timezone_minutes = 0;
  Stage _stage = Stage::Idle;
  uint8_t _rows = 0;
  uint8_t _row = 0;
  uint8_t _line_length = 0;
  uint8_t _line_offset = 0;
};

} // namespace mesh
