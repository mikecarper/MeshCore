#pragma once

#include <stddef.h>
#include <stdint.h>

namespace mesh {

// Decode one remote CLI history page and output it in bounded terminal writes.
class CompanionTelemetryTerminal {
public:
  bool start(const char* reply);
  bool active() const { return _stage != Stage::Idle; }
  void clear() { _stage = Stage::Idle; }

  template <typename Output> void service(Output& output) {
    if (!active()) return;
    if (_line_length == 0) {
      formatLine();
      while (_line[_line_length]) ++_line_length;
    }
    const size_t remaining = _line_length - _line_offset;
    const size_t written = output.write(
        reinterpret_cast<const uint8_t*>(_line + _line_offset), remaining);
    if (written < remaining) {
      _line_offset += written;
      return;
    }
    _line_length = _line_offset = 0;
    if (_stage == Stage::Header) _stage = Stage::Rows;
    else if (_stage == Stage::Prompt) clear();
    else if (++_row == _rows) _stage = Stage::Prompt;
  }

private:
  enum class Stage : uint8_t { Idle, Header, Rows, Prompt };

  void formatLine();
  void formatGps(const char* timestamp);
  void formatExtrema();
  bool validExtrema(size_t length) const;

  // A 176-sample noise-floor page is the largest current CLI payload.
  uint8_t _payload[117];
  char _line[96];
  double _latitude = 0;
  double _longitude = 0;
  Stage _stage = Stage::Idle;
  uint8_t _rows = 0;
  uint8_t _row = 0;
  uint8_t _line_length = 0;
  uint8_t _line_offset = 0;
};

} // namespace mesh
