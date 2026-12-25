#pragma once
#include <helpers/ArduinoSerialInterface.h>

class MyMesh;
class MultiSerialInterface;

// The CDC transport shares hardware with OTAFIX's 1200-baud reset.
// Session changes are published from the USB callback, consumed in loop().
class NativeUsb final : public ArduinoSerialInterface {
  static constexpr size_t MaxLine = 2 * 255 + 32;
  char line[MaxLine + 1] = {};
  size_t length = 0;
  bool discard = false;
  uint32_t session = 0;
  void resetHost(MyMesh &mesh, MultiSerialInterface &routes);
#if COMPANION_FEATURE_USB_MOTA_SOURCE
  bool serving = false;
  bool restoreTerminal = false;
  void startSeeder(MyMesh &mesh, MultiSerialInterface &routes);
  bool serviceSeeder(MyMesh &mesh);
#endif
 public:
  bool start();
  void service(MyMesh &mesh, MultiSerialInterface &routes);
  uint32_t sessionGeneration() const override;
};
