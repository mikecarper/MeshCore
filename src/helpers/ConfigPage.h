#pragma once

#include <Arduino.h>
#include "ConfigFields.h"

namespace mesh {
namespace config {

// Stream just one reply, including the whole region tree (the ordinary
// "region" text buffer can truncate it). No cursor shared between clients.
class Page : public Stream {
  static constexpr unsigned Limit = 156; // 160 incl. optional xx| and NUL
  char* out;
  unsigned wanted, current = 0, used = 0, marker = 0;
  uint8_t last = 0;
  bool failed = false;
  char* line;
  unsigned length = 0;

  void begin(uint8_t field, bool continued) {
    if (++current > wanted) return;
    marker = snprintf(out, Limit, "C2.%u.%u", current, unsigned(field));
    out[marker] = '+';
    out[marker + 1] = continued ? '~' : '|';
    used = marker + 2;
  }

public:
  Page(char* reply, unsigned n, char* scratch) : out(reply), wanted(n), line(scratch) {}
  bool done() const { return current > wanted || failed; }

  void add(uint8_t field, const char* value) {
    if (done()) return;
    // Keep small settings intact. Large rules may span replies. An escaped
    // separator or a UTF-8 character always travels as a single unit.
    // A jump skips absent hardware and empty lists without changing the
    // ordinal of the next value. Every page identifies its own first field.
    const bool jump = field > last + 1;
    if (!current || used + (jump ? 4 : 1) + strlen(value) > Limit) begin(field, false);
    else if (jump) used += snprintf(out + used, 5, "~%u|", unsigned(field));
    else out[used++] = last == field ? ';' : '|';
    last = field;
    while (!done() && *value) {
      const char* end = value + 1;
      while ((*end & 0xC0) == 0x80) ++end;
      const unsigned bytes = end - value;
      const bool escape = *value == '|' || *value == ';' || *value == '\\' || *value == '~';
      if (bytes > 4 || (uint8_t)*value < 32 || *value == 127) { failed = true; return; }
      if (used + bytes + escape > Limit) begin(field, true);
      if (done()) return;
      if (escape) out[used++] = '\\';
      memcpy(out + used, value, bytes);
      used += bytes;
      value = end;
    }
  }

  size_t write(uint8_t c) override {
    if (done()) return 0;
    if (c == '\n') {
      line[length] = 0;
      add(Region, line);
      length = 0;
    } else if (length < 159) line[length++] = c;
    else failed = true;
    return 1;
  }
  int available() override { return 0; }
  int read() override { return -1; }
  int peek() override { return -1; }
  void flush() override {}

  void finish(bool valid) {
    if (!valid || failed || length) strcpy(out, "Err - incomplete config");
    else if (current < wanted) strcpy(out, "Err - no such config page");
    else {
      if (current == wanted) out[marker] = '.';
      out[used] = 0;
    }
  }
};

} // namespace config
} // namespace mesh
