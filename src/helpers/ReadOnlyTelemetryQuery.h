#pragma once

#include <string.h>

namespace mesh {
namespace cli {

inline bool isReadOnlyTelemetryQuery(const char* command) {
  while (*command == ' ') ++command;
  if (strlen(command) > 4 && command[2] == '|') command += 3;

  static const char verb[] = "get";
  for (unsigned i = 0; i < sizeof(verb) - 1; ++i) {
    char ch = *command++;
    if (ch >= 'A' && ch <= 'Z') ch = char(ch - 'A' + 'a');
    if (ch != verb[i]) return false;
  }
  static const char prefix[] = " telemetry.";
  if (strncmp(command, prefix, sizeof(prefix) - 1) != 0) return false;
  command += sizeof(prefix) - 1;

  const size_t key_length = strcspn(command, " \t\r\n");
  static const char* const keys[] = {
      "access", "temp", "volt", "volt.i2c", "gps", "noise", "noise2", "minmax",
      "tx", "tx.temp", "tx.volt", "tx.volt.i2c", "tx.noise", "tx.noise2", "tx.types"
  };
  for (const char* key : keys) {
    if (strlen(key) == key_length && memcmp(command, key, key_length) == 0) return true;
  }
  return false;
}

} // namespace cli
} // namespace mesh
