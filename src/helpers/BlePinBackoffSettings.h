#pragma once

#include "BlePinBackoff.h"
#include "CheckedSettingsFile.h"
#if !defined(NRF52_PLATFORM)
#include "ContactFileTransaction.h"
#include "FilePresence.h"
#endif

namespace mesh { namespace ble {

// Loop task only. Persist the level, never the passkey or the phone address.
// A reboot reapplies the saved delay without relying on a synchronized RTC.
class PinBackoffSettings {
  FILESYSTEM* fs_ = nullptr;
  uint8_t saved_ = 0;
  uint32_t retryAt_ = 0;
  static const char* path() { return "/ble_tries_v1"; }

  bool write(uint8_t count) {
    const uint8_t record[] = {count, uint8_t(~count)};
#if defined(NRF52_PLATFORM)
    return storage::writeCheckedSettingsFile(fs_, path(), record, sizeof(record))
        == AtomicFileWriter::Outcome::Committed;
#else
    ContactFileTransaction file(fs_, path(), filePresence<FILESYSTEM>);
    return file && file.write(record, sizeof(record)) == sizeof(record) && file.commit();
#endif
  }

 public:
  void begin(FILESYSTEM* fs, uint32_t now) {
    if (!fs) return;
    fs_ = fs;
#if !defined(NRF52_PLATFORM)
    if (!ContactFileTransaction::recover(fs_, path(), filePresence<FILESYSTEM>)) return;
#endif
    uint8_t record[2];
    if (storage::readFixedSettingsFile(fs_, path(), record, sizeof(record))
        && (record[0] ^ record[1]) == 0xff && record[0] <= PinBackoff::maxFailures) {
      saved_ = record[0];
      pinBackoff().restore(saved_, now);
    }
  }

  void service(uint32_t now) {
    pinBackoff().blocked(now);  // Retire elapsed deadlines even on an idle radio.
    const uint8_t count = pinBackoff().failures();
    if (!fs_ || count == saved_ || (retryAt_ && int32_t(now - retryAt_) < 0)) return;
    if (write(count)) {
      saved_ = count;
      retryAt_ = 0;
    } else {
      retryAt_ = now + 30000u;
    }
  }
};

}}  // namespace mesh::ble
