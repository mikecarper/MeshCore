#pragma once
#include "CompanionBluetooth.h"
#include <helpers/CheckedSettingsFile.h>

// Both nRF52 stacks store the preferred idle interval in 1.25 ms units.
// Apply a new value only after the settings transaction has committed.
class CompanionBluetoothInterval {
  static constexpr const char* path() { return "/ble_interval_v1"; }
  FILESYSTEM* fs_ = nullptr;

 public:
  template<class Transport>
  void load(FILESYSTEM* fs, Transport& transport) {
    fs_ = fs;
    uint16_t units = 0;
    const bool saved = mesh::storage::readFixedSettingsFile(fs, path(),
            reinterpret_cast<uint8_t*>(&units), sizeof(units))
        && (units == 0 || (units >= 6 && units <= 2400));
    // Zero keeps the normal 15-30 ms range, including when idle.
    transport.setPreferredInterval(saved ? units : 0);
  }

  template<class Transport>
  __attribute__((noinline))
  bool handle(Transport& transport, const char* command, char* reply, size_t reply_size) {
    const bool set = *command == 's';
    constexpr char suffix[] = "et bluetooth.interval";
    if ((!set && *command != 'g') || strncmp(command + 1, suffix, sizeof(suffix) - 1)) {
      return false;
    }
    const char* tail = command + sizeof(suffix);
    const char* value = skipBluetoothCommandSpace(tail);
    if (*value && value == tail) return false;
    if (!set) {
      if (*value) return false;
      transport.formatConnectionTiming(reply, reply_size);
      return true;
    }

    uint16_t units = 0;
    if (!bluetoothCommandWord(value, "auto")) {
      unsigned ms = 0;
      while (*value >= '0' && *value <= '9' && ms <= 3000) {
        ms = ms * 10 + (*value++ - '0');
      }
      if (ms < 8 || ms > 3000 || *skipBluetoothCommandSpace(value)) {
        snprintf(reply, reply_size, "Error: 8-3000 or auto");
        return true;
      }
      units = (ms * 4 + 2) / 5;
    }
    if (mesh::storage::writeCheckedSettingsFile(fs_,
            path(), reinterpret_cast<const uint8_t*>(&units),
            sizeof(units)) != mesh::AtomicFileWriter::Outcome::Committed) {
      snprintf(reply, reply_size, "Error: save failed");
      return true;
    }
    transport.setPreferredInterval(units);
    snprintf(reply, reply_size, "OK");
    return true;
  }
};
