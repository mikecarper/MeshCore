#pragma once
#include <cassert>
#include <cstdint>
#include "lfs.h"

struct TestX1Flash {
  lfs_t fs{};
  bool locked = false, available = true;
  const char* name = "GD25Q64C";
  void _lockFS() { assert(!locked); locked = true; }
  void _unlockFS() { assert(locked); locked = false; }
  bool isReady() const { return available; }
  const char* getChipName() const { return name; }
  uint32_t bytes = 8 * 1024 * 1024;
  uint32_t getFlashSize() const { return bytes; }
  lfs_t* _getFS() { return &fs; }
};
extern TestX1Flash QSPIFlash;
