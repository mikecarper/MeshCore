#pragma once

#include "ScanWorker.h"
#include <Dispatcher.h>
#include <helpers/ContactFileTransaction.h>

namespace mesh {
namespace esp32 {

// One producer (the Companion loop), one SPIFFS operation in flight. Never
// lend the worker a live contact, path handle, radio or serial interface.
class ScanStorage : public ScanWorker {
  using Transaction = ContactFileTransaction;
  using Progress = Transaction::CommitProgress;
  Radio* radio_ = nullptr;
  Transaction* file_ = nullptr;
  uint8_t record_[storage::CONTACT_RECORD_SIZE];
  Progress progress_ = Progress::Pending;

public:
  ~ScanStorage() { finish(); }
  void setRadio(Radio* radio) {
    radio_ = enable(radio && radio->profiles() && radio->profiles()->hoppingActive())
        ? radio : nullptr;
  }

  void cancel() {
    finish();  // Must precede outcome inspection, rollback or deletion.
    progress_ = Progress::Pending;
    file_ = nullptr;
  }

  Progress result() const { return progress_; }

  void setup(Transaction& file) {
    file_ = &file;
    submit([](void* arg) {
      auto& io = *static_cast<ScanStorage*>(arg);
      if (io.file_->serviceBegin(true) == Transaction::BeginProgress::Failed)
        io.progress_ = Progress::Failed;
    }, this);
  }

  void write(Transaction& file, const uint8_t (&record)[storage::CONTACT_RECORD_SIZE]) {
    file_ = &file;
    memcpy(record_, record, sizeof(record_));
    submit([](void* arg) {
      auto& io = *static_cast<ScanStorage*>(arg);
      if (io.file_->write(io.record_, sizeof(io.record_)) != sizeof(io.record_))
        io.progress_ = Progress::Failed;
    }, this);
  }

  Progress commit(Transaction& file, bool exclusivePublish) {
    file_ = &file;
    submit([](void* arg) {
      auto& io = *static_cast<ScanStorage*>(arg);
      io.progress_ = io.file_->serviceCommit(true, 8, true);
    }, this);
    if (!exclusivePublish) return Progress::Pending;
    while (!poll()) radio_->loop();
    return progress_;
  }
};

} // namespace esp32
} // namespace mesh
