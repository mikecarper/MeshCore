#include "T114Board.h"

#include <Arduino.h>
#include <Wire.h>

#ifdef NRF52_POWER_MANAGEMENT
// Static configuration for power management
// Values come from variant.h defines
const PowerMgtConfig power_config = {
  .lpcomp_ain_channel = PWRMGT_LPCOMP_AIN,
  .lpcomp_refsel = PWRMGT_LPCOMP_REFSEL,
  .voltage_bootlock = PWRMGT_VOLTAGE_BOOTLOCK
};

// V2.0 R25 is 10 kOhm and R9 feeds a transistor through 1 kOhm.
// V2.1 uses 10 MOhm for both. Only a high-impedance input should follow
// the nRF's weak pulls in both directions. Leave the divider disabled.
static bool probeBatteryGate() {
  bool follows = true;
  for (unsigned i = 0; i < 3; ++i) {
    pinMode(PIN_BAT_CTL, INPUT_PULLDOWN);
    delay(1);
    if (digitalRead(PIN_BAT_CTL) != LOW) follows = false;
    pinMode(PIN_BAT_CTL, INPUT_PULLUP);
    delay(1);
    if (digitalRead(PIN_BAT_CTL) != HIGH) follows = false;
  }
  pinMode(PIN_BAT_CTL, OUTPUT);
  digitalWrite(PIN_BAT_CTL, LOW);
  return follows;
}

void T114Board::initiateShutdown(uint8_t reason) {
  if (reason == SHUTDOWN_REASON_LOW_VOLTAGE) shutdownPeripherals();
#if ENV_INCLUDE_GPS == 1
  pinMode(GPS_EN, OUTPUT);
  digitalWrite(GPS_EN, LOW);
#endif
  digitalWrite(SX126X_POWER_EN, LOW);

  const bool protect = reason == SHUTDOWN_REASON_LOW_VOLTAGE || reason == SHUTDOWN_REASON_BOOT_PROTECT;
  const bool enable_lpcomp = protect && lowCurrentDivider;
  pinMode(PIN_BAT_CTL, OUTPUT);
  digitalWrite(PIN_BAT_CTL, enable_lpcomp ? HIGH : LOW);

  if (enable_lpcomp) {
    configureVoltageWake(power_config.lpcomp_ain_channel, power_config.lpcomp_refsel);
  } else if (protect) {
    waitForVoltageRecovery(reason, power_config.voltage_bootlock);
  }

  enterSystemOff(reason);
}
#endif // NRF52_POWER_MANAGEMENT

void T114Board::begin() {
  NRF52BoardDCDC::begin();

  pinMode(PIN_VBAT_READ, INPUT);

#if defined(PIN_BOARD_SDA) && defined(PIN_BOARD_SCL)
  Wire.setPins(PIN_BOARD_SDA, PIN_BOARD_SCL);
#endif

  Wire.begin();

#ifdef P_LORA_TX_LED
  pinMode(P_LORA_TX_LED, OUTPUT);
  digitalWrite(P_LORA_TX_LED, HIGH);
#endif

  pinMode(SX126X_POWER_EN, OUTPUT);
#ifdef NRF52_POWER_MANAGEMENT
  lowCurrentDivider = probeBatteryGate();
  // Boot voltage protection check (may not return if voltage too low)
  // We need to call this after we configure SX126X_POWER_EN as output but before we pull high
  checkBootVoltage(&power_config);
#endif
  digitalWrite(SX126X_POWER_EN, HIGH);
  delay(10); // give sx1262 some time to power up
}
