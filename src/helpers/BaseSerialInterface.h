#pragma once

#include <Arduino.h>
#include "CompanionFrameLimits.h"

class BaseSerialInterface {
protected:
  BaseSerialInterface() { }

public:
  // USB CMD_SEND_RAW_PACKET adds command/priority bytes to a full 186-byte
  // direct OTA packet. Keep every normal frame and response at 176 bytes.
  static constexpr size_t MAX_USB_RAW_FRAME_SIZE = 188;
  virtual void setUsbRawPacketReceive(bool) {}
  virtual size_t usbRawPacketReceiveCapacity() const { return MAX_FRAME_SIZE; }
  // Changes whenever a transport's connected client is replaced.
  virtual uint32_t connectionGeneration() const { return 0; }
  virtual uint32_t sessionGeneration() const { return connectionGeneration(); }
  virtual void releaseSession() {}
  virtual void onSessionBusy() {}
  // Native browser OTA sessions are more restricted than trusted USB/TCP.
  virtual bool browserOtaRestricted() const { return false; }
  virtual void enable() = 0;
  virtual void disable() = 0;
  virtual bool isEnabled() const = 0;

  virtual bool isConnected() const = 0;
  virtual void loop() {};

  virtual bool isReadBusy() const = 0;
  virtual bool isWriteBusy() const = 0;
  // True while application-level transport work still needs loop service.
  // Backends whose busy methods are throttling/high-water signals should
  // override this with their actual queue state.
  virtual bool hasPendingIO() const { return isReadBusy() || isWriteBusy(); }
  // Returns true once for each pending Bluetooth pairing prompt. Non-BLE
  // transports keep the default implementation so UI code can poll safely.
  virtual bool takePairingRequest() { return false; }
  // Capture and later address the transport which supplied the current
  // command. Multi-transport implementations override these so asynchronous
  // replies do not follow a newer client's command or fall back to broadcast.
  virtual BaseSerialInterface* captureReplyRoute() { return this; }
  virtual bool isReplyRouteAvailable(BaseSerialInterface* route) const {
    return route == this && isEnabled() && isConnected();
  }
  virtual bool isReplyRouteWriteBusy(BaseSerialInterface* route) const {
    return !isReplyRouteAvailable(route) || isWriteBusy();
  }
  virtual size_t writeFrameToRoute(BaseSerialInterface* route,
                                   const uint8_t src[], size_t len) {
    return route == this ? writeFrame(src, len) : 0;
  }
  // Multi-transport implementations can pin a sequence of response frames to
  // the interface which supplied the current command. Single transports have
  // nothing to route, so their default implementations are no-ops.
  virtual void lockReplyRoute() {}
  virtual void unlockReplyRoute() {}
  virtual size_t writeFrame(const uint8_t src[], size_t len) = 0;
  // Return the transport bits whose inbox notification still needs delivery.
  virtual uint32_t writeInboxNotice(uint32_t routes) {
    const uint8_t notice = 0x83;
    return (routes & 1U) && writeFrame(&notice, 1) != 1 ? 1U : 0U;
  }
  virtual size_t checkRecvFrame(uint8_t dest[]) = 0;
  // Existing backends keep their original frame size. Larger-capacity callers
  // may opt into a narrowly supported USB receive extension without changing
  // BLE/WiFi frames or allocating larger offline/response queues.
  virtual size_t checkRecvFrame(uint8_t dest[], size_t capacity) {
    return capacity >= MAX_FRAME_SIZE ? checkRecvFrame(dest) : 0;
  }
};
