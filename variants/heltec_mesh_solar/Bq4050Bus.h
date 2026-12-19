#pragma once

#include <Arduino.h>
#include <stdint.h>
#include <string.h>

namespace solar {

inline uint16_t word(const uint8_t *p) {
  return uint16_t(p[0]) | uint16_t(p[1]) << 8;
}

inline uint32_t dword(const uint8_t *p) {
  return word(p) | uint32_t(word(p + 2)) << 16;
}

// TI SLUUAQ3A sections 13.1 and 13.1.51. The vendor's general sync reads
// partial DF blocks without a PEC and does not propagate all read failures.
// Use its initialized SoftwareWire, but validate each full response here.
template <typename WireT> class Bq4050Bus {
  WireT &wire;
  static constexpr uint8_t addr = 0x0b;
  static constexpr uint8_t mac = 0x44;

  static uint8_t crc(uint8_t value, uint8_t data) {
    value ^= data;
    for (uint8_t i = 0; i < 8; i++)
      value = uint8_t((value << 1) ^ ((value & 128) ? 7 : 0));
    return value;
  }

  bool receive(uint8_t reg, uint8_t *data, uint8_t count) {
    wire.beginTransmission(addr);
    wire.write(reg);
    if (wire.endTransmission(false)) {
      wire.endTransmission(true);
      return false;
    }
    const uint8_t length = count + 1;
    if (wire.requestFrom(addr, length) != length || wire.available() != length) return false;
    uint8_t pec = crc(crc(crc(0, addr << 1), reg), (addr << 1) | 1);
    for (uint8_t i = 0; i < count; ++i) {
      const int value = wire.read();
      if (value < 0) return false;
      data[i] = uint8_t(value);
      pec = crc(pec, data[i]);
    }
    return wire.read() == pec;
  }

  bool select(uint16_t command, const uint8_t *payload, uint8_t length) {
    uint8_t pec = crc(0, addr << 1);
    wire.beginTransmission(addr);
    const uint8_t header[] = { mac, uint8_t(2 + length), uint8_t(command), uint8_t(command >> 8) };
    for (uint8_t b : header) {
      wire.write(b);
      pec = crc(pec, b);
    }
    for (uint8_t i = 0; i < length; ++i) {
      wire.write(payload[i]);
      pec = crc(pec, payload[i]);
    }
    wire.write(pec);
    return wire.endTransmission() == 0;
  }

public:
  explicit Bq4050Bus(WireT &bus) : wire(bus) {}

  bool read(uint8_t reg, uint16_t &value) {
    uint8_t data[2];
    if (!receive(reg, data, 2)) return false;
    value = word(data);
    return true;
  }

  template <size_t N> bool block(uint16_t command, uint8_t (&data)[N]) {
    static_assert(N > 0 && N <= 32, "invalid BQ4050 block size");
    uint8_t buf[3 + N];
    if (!select(command, nullptr, 0)) return false;
    delay(2);
    if (!receive(mac, buf, sizeof(buf)) || buf[0] != N + 2 || word(buf + 1) != command) return false;
    memcpy(data, buf + 3, N);
    return true;
  }

  bool status(uint16_t command, uint32_t &value) {
    uint8_t data[4];
    if (!block(command, data)) return false;
    value = dword(data);
    return true;
  }

  // Only the two-byte trip fields chosen by the command handler are writable.
  // Never retry a flash write on lost acknowledgement.
  bool writeTrip(uint16_t address, int16_t value) {
    uint8_t bytes[] = { uint8_t(value), uint8_t(uint16_t(value) >> 8) };
    return select(address, bytes, sizeof(bytes));
  }
};

} // namespace solar
