#pragma once
#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <stdint.h>
#include <string>
#include <vector>
#include <helpers/HeltecBms.h>

namespace mesh {
struct MainBoard {
  unsigned mv = 3512;
  unsigned getBattMilliVolts() { return mv; }
  bool isExternalPowered() { return true; }
};
} // namespace mesh

static mesh::MainBoard board;

static std::string cmd(const char *command, mesh::power::BmsAccess access, size_t size = 157) {
  char buf[160];
  memset(buf, '!', sizeof(buf));
  assert(mesh::power::handleHeltecBmsCommand(board, command, buf, size, access));
  assert(buf[size] == '!' && memchr(buf, 0, size));
  return buf;
}

static std::string cmd(const char *command, bool local = false, size_t size = 157) {
  return cmd(command, mesh::power::bmsAccess(local ? 0 : 1234), size);
}

#ifdef HELTEC_MESH_SOLAR
class CayenneLPP {
public:
  int soc = -1;
  float temp = NAN, charge = NAN, discharge = NAN;
  void addPercentage(int ch, unsigned v) {
    assert(ch == 2);
    soc = v;
  }
  void addTemperature(int ch, float v) {
    assert(ch == 2);
    temp = v;
  }
  void addCurrent(int ch, float v) {
    assert(ch == 2 || ch == 3);
    (ch == 2 ? charge : discharge) = v;
  }
};

using SemaphoreHandle_t = bool *;
static bool locked = false;
inline bool *xSemaphoreCreateMutex() {
  return &locked;
}
inline bool xSemaphoreTake(bool *l, int) {
  if (*l) return false;
  *l = true;
  return true;
}
inline void xSemaphoreGive(bool *l) {
  *l = false;
}
#define pdTRUE true
static uint32_t now;
inline uint32_t millis() {
  return now;
}
inline void delay(uint32_t ms) {
  now += ms;
}
inline void meshSolarStart() {}

class SoftwareWire {
  static uint8_t pec(const std::vector<uint8_t> &bytes) {
    unsigned r = 0;
    for (auto b : bytes) {
      r ^= b;
      for (int i = 0; i < 8; ++i)
        r = (r << 1) ^ ((r & 128) ? 0x107 : 0);
    }
    return r;
  }
  std::vector<uint8_t> tx, rx;
  size_t pos = 0;
  uint16_t selected = 0;

public:
  uint8_t memory[65536] = {};
  uint16_t regs[256] = {};
  int writes = 0;
  bool nack = false, badPec = false, wrongEcho = false, wrongLength = false;
  bool drop = false, ignoreWrite = false;
  void put(unsigned address, int value) {
    memory[address] = uint8_t(value);
    memory[address + 1] = uint8_t(uint16_t(value) >> 8);
  }
  void beginTransmission(uint8_t a) {
    assert(a == 11);
    tx = { 0x16 };
  }
  void write(uint8_t b) { tx.push_back(b); }
  int endTransmission(bool stop = true) {
    if (nack) return 2;
    if (!stop) {
      assert(tx.size() == 2);
      return 0;
    }
    assert(tx[1] == 0x44 && (tx[2] == 2 || tx[2] == 4));
    assert(tx.size() == size_t(4 + tx[2]) && pec(tx) == 0);
    selected = tx[3] | (tx[4] << 8);
    if (tx[2] == 4) {
      ++writes;
      if (!ignoreWrite) put(selected, tx[5] | tx[6] << 8);
    }
    return 0;
  }
  int requestFrom(uint8_t a, uint8_t size) {
    assert(a == 11 && size <= 36);
    rx = { 0x16, tx[1], 0x17 };
    if (tx[1] == 0x44) {
      const unsigned count = selected == 0x72                       ? 14
                             : selected == 0x54 || selected == 0x51 ? 4
                             : selected == 1                        ? 2
                                                                    : 32;
      rx.push_back(wrongLength ? 255 : count + 2);
      rx.push_back(uint8_t(selected + wrongEcho));
      rx.push_back(uint8_t(selected >> 8));
      const size_t start = selected < 256 ? 32 * selected : selected;
      for (unsigned i = 0; i < count; ++i)
        rx.push_back(memory[start + i]);
    } else {
      rx.push_back(uint8_t(regs[tx[1]]));
      rx.push_back(regs[tx[1]] >> 8);
    }
    rx.push_back(pec(rx) ^ badPec);
    pos = 3;
    assert(available() == size);
    return size - drop;
  }
  int available() { return int(rx.size() - pos); }
  int read() { return rx.at(pos++); }
};
#endif
