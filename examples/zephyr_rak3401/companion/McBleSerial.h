#pragma once

#include <helpers/BaseSerialInterface.h>
#include <helpers/BleTxStallWatchdog.h>
#include <helpers/CompanionFrameQueue.h>
#include "mc_ble.h"

// All queue mutation stays in the MeshCore thread. The Zephyr callbacks
// only publish complete incoming frames and the connection generation.
class McBleSerial final : public BaseSerialInterface {
  static_assert(MC_BLE_FRAME_MAX == MAX_FRAME_SIZE, "Companion BLE frame size mismatch");
  static constexpr uint8_t Capacity = 12;
  mesh::CompanionTxFrame queue_[Capacity];
  uint8_t count_ = 0;
  bool enabled_ = false;
  bool received_ = false;
  uint32_t session_ = 0;
  uint32_t retry_at_ = 0;
  mesh::BleTxStallWatchdog stall_;
  mesh::BleDisconnectRecovery recovery_;

  void reset(uint32_t generation) {
    session_ = generation;
    received_ = false;
    count_ = 0;
    retry_at_ = 0;
    stall_.reset();
    recovery_.complete();
  }

  bool replyCapacity() const {
    // The priority queue can evict best-effort traffic for a command reply.
    return count_ < Capacity ||
        !mesh::companionFrameRequiresDelivery(queue_[count_ - 1].buf, queue_[count_ - 1].len);
  }

  void recover(uint32_t now) {
    if (recovery_.shouldAttempt(now)) mc_ble_disconnect_session(session_);
  }

public:
  using BaseSerialInterface::checkRecvFrame;

  void enable() override {
    if (enabled_) return;
    enabled_ = mc_ble_set_enabled(true) == 0;
    reset(mc_ble_generation());
  }

  void disable() override {
    enabled_ = false;
    mc_ble_set_enabled(false);
    reset(mc_ble_generation());
  }

  bool isEnabled() const override { return enabled_; }
  uint32_t sessionGeneration() const override { return mc_ble_generation(); }

  bool isConnected() const override {
    return enabled_ && !recovery_.pending() && session_ == sessionGeneration() && mc_ble_connected();
  }

  bool isReadBusy() const override { return enabled_ && mc_ble_rx_pending(); }
  bool isWriteBusy() const override { return count_ >= 2 * Capacity / 3; }
  bool hasPendingIO() const override { return count_ || isReadBusy() || recovery_.pending(); }
  bool takePairingRequest() override { return enabled_ && mc_ble_pairing_requested(); }

  size_t writeFrame(const uint8_t *src, size_t len) override {
    // A response to the previous command must never migrate to a new phone.
    if (len > MAX_FRAME_SIZE || !isConnected()) return 0;
    return mesh::enqueueCompanionFrame(queue_, count_, Capacity, src, len) ? len : 0;
  }

  void loop() override {
    if (!enabled_) return;
    const uint32_t live = sessionGeneration();
    if (session_ != live) reset(live);
    const uint32_t now = millis();
    if (recovery_.pending()) {
      recover(now);
      return;
    }
    if (!count_ || !received_ || (retry_at_ && int32_t(now - retry_at_) < 0)) return;

    auto frame = queue_[0];
    const bool marker = mesh::companionRadioLogMarkerPending(frame.buf, frame.len);
    const bool required = mesh::companionFrameRequiresDelivery(frame.buf, frame.len);
    if (mesh::companionRadioLogDataPending(frame.buf, frame.len)) {
      frame.buf[0] = mesh::COMPANION_LEGACY_RX_LOG;
    }

    bool delivered = false;
    if (marker) {
      // The two-part radio2 log must fit before any marker escapes.
      const auto &bytes = mesh::COMPANION_RADIO2_LOG_MARKER;
      delivered = frame.len <= mc_ble_tx_capacity(session_) &&
                  mc_ble_send(session_, bytes, sizeof(bytes)) == int(sizeof(bytes));
    } else {
      delivered = mc_ble_send(session_, frame.buf, frame.len) == frame.len;
    }
    if (session_ != sessionGeneration()) {
      reset(sessionGeneration());
      return;
    }
    if (delivered) {
      stall_.reset();
      retry_at_ = 0;
      if (marker) {
        // This opcode pins the raw half ahead of subsequently queued replies.
        queue_[0].buf[0] = mesh::COMPANION_RADIO2_LOG_PENDING;
      } else {
        --count_;
        memmove(queue_, queue_ + 1, count_ * sizeof(*queue_));
      }
    } else {
      retry_at_ = now + 25;
      if (required && stall_.noteBlocked(now)) {
        recovery_.begin();
        recover(now);
      }
    }
  }

  size_t checkRecvFrame(uint8_t *dest) override {
    // Drain TX even when the full queue currently prevents admitting a reply.
    loop();
    if (!enabled_ || recovery_.pending() || !replyCapacity()) return 0;
    uint32_t source;
    const int n = mc_ble_receive(dest, MAX_FRAME_SIZE, &source);
    if (n <= 0 || source != sessionGeneration()) return 0;
    if (source != session_) reset(source);
    received_ = true;
    return static_cast<size_t>(n);
  }
};
