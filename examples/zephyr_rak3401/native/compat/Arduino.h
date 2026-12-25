#pragma once
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#ifdef __cplusplus
#include <Stream.h>
#include <itoa.h>
using byte = uint8_t;
using boolean = bool;
unsigned long millis();
unsigned long micros();
void delay(unsigned long ms);
void delayMicroseconds(unsigned int us);
void yield();
long random(long limit);
long random(long low, long high);
void randomSeed(unsigned long seed);
template <typename T, typename L, typename H> constexpr T constrain(T x, L lo, H hi) { return x < lo ? T(lo) : x > hi ? T(hi) : x; }
template <typename T> constexpr T sq(T x) { return x * x; }
#endif
#define varclr(p) memset((p), 0, sizeof(*(p)))
#ifdef __cplusplus
#include <algorithm>
using std::min;
using std::max;
#if !defined(ARDUINO)
extern Stream& Serial;
namespace mesh {
Stream& usbLoggingPort();
bool hasPendingUsbTerminalOutput();
Stream& usbTerminalPort(bool enabled=true);
Stream& usbCompanionPort();
Stream& usbMotaPort();
inline bool isUsbBinaryStreamOwned() { return false; }
inline void noteUsbConsoleCommand(const char*) {}
}
#endif
#endif
#ifdef __cplusplus
constexpr uint8_t OUTPUT = 1, HIGH = 1, LOW = 0;
void pinMode(uint8_t pin, uint8_t mode);
int digitalRead(uint8_t pin);
void digitalWrite(uint8_t pin, uint8_t level);
#endif
