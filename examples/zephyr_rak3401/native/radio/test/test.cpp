#include "NativeRadio.h"
#include "FakeSpi.h"

#include <helpers/PowerDiagnostics.h>
#include <cstdio>

static void checkOffline() {
  using namespace fake;
  assert(!spiEnabled && !pins[csd]);
#ifdef CONFIG_BOARD_MESH_T096
  assert(!pins[30] && !pins[41]);  // VFEM and CTX
#elif defined(CONFIG_BOARD_MESH_TOWER_V2)
  assert(!pins[16]);
#elif defined(CONFIG_BOARD_MESH_RAK3401)
  assert(pins[34]);  // shared IO2 supply
#endif
}

int main() {
  using mesh::RadioParamApplyResult;
  using namespace fake;
#ifdef CONFIG_BOARD_MESH_T096
  assert(native_battery_mv() == 3675 && conversions == 1 && !pins[47]);
  rejectSample = conversions + 1;
#elif defined(CONFIG_BOARD_MESH_TOWER_V2)
  assert(native_battery_mv() == 3687 && conversions == 1 && !pins[21]);
  rejectSample = conversions + 1;
#elif defined(CONFIG_BOARD_MESH_GAT562_30S)
  assert(native_battery_mv() == 3894 && conversions == 8);
  rejectSample = conversions + 3;
#else
  assert(native_battery_mv() == 3850 && conversions == 8);
  rejectSample = conversions + 3;
#endif
  assert(native_battery_mv() == 0 && !adc.ENABLE && !pins[47]);
  adcTimeout = true;
  assert(native_battery_mv() == 0 && !adc.ENABLE && !pins[47]);
  assert(mesh::power::readVddMilliVolts() == 0 && !adc.ENABLE);
#ifdef CONFIG_BOARD_MESH_TOWER_V2
  assert(!pins[21]);
#endif
  adcTimeout = false;
  assert(mesh::power::readVddMilliVolts() == 3300);
  assert(native_battery_mv() > 0);
  adc.ENABLE = 1;
  assert(!native_battery_mv() && !mesh::power::readVddMilliVolts() && adc.ENABLE);
  adc.ENABLE = 0;
  mesh::NativeRadio radio;
  mesh::Radio& base = radio;
#ifdef CONFIG_BOARD_MESH_RAK3401
  uicr.NFCPINS = 1;
  assert(!radio.configure(910.525f, 62.5f, 7, 5, 2));
  assert(uicr.NFCPINS == 1 && !pins[csd]);
  uicr.NFCPINS = 0;
#elif defined(CONFIG_BOARD_MESH_T096)
  // The Companion loads its saved gain preference before probing the radio.
  assert(!radio.isLoRaFemLnaEnabled() && radio.setLoRaFemLnaEnabled(true));
  checkOffline();
#endif
  assert(!radio.configure(910.525f, 62.5f, 7, 5, 2));  // missing SX1262
  checkOffline();
  std::memcpy(regs + 0x320, "SX1261 V2D 2D02", 16);
  regs[0x8A3] = 0x21;
  regs[0x8B5] = 0x04;
  assert(radio.configure(910.525f, 62.5f, 7, 5, 2));
  assert(base.isInRecvMode() && pins[csd] && rxCount == 1 && !txCount);
#ifdef CONFIG_BOARD_MESH_T096
  assert(pins[30] && !pins[41] && radio.isLoRaFemLnaEnabled());
  assert(radio.setLoRaFemLnaEnabled(false) && pins[41]);
#endif
  assert(regs[0x8A3] == 1 && regs[0x8B5] == 0x04);
  assert(base.profilePreamble(0) == 32 && radio.txPower() == 2);
  // RadioLib 7.8.1 optimizes PA duty and HP settings for each requested
  // drive. Its SetTxParams byte alone is not the selected power in dBm.
  assert(dio2 == 1 && paDuty == 2 && paHp == 1 && paValue == 14);
  assert(!radio.setTxPower(23) && !radio.setTxPower(-10));
  assert(radio.setTxPower(22) && radio.txPower() == 22);
  assert(paDuty == 4 && paHp == 7 && paValue == 22);
  assert(radio.setTxPower(0) && radio.txPower() == 0);
  regs[0x8A3] = 0x20;
  assert(radio.setRxBoostedGainMode(false) && !radio.getRxBoostedGainMode());
  assert(regs[0x8A3] == 0 && regs[0x8B5] == 0x04);
  assert(base.getEstAirtimeFor(40) > base.getEstAirtimeFor(1));
  assert(base.supportsRxPowerSaving());
  assert(radio.trySetRxPowerSaving(true, 100, 100) == RadioParamApplyResult::FAILED);
  assert(radio.setRxPowerSaving(true, 1000, 1000));
  assert(radio.getRxPowerSavingStatus().timing_fallback && dutyCount == 0);
  assert(!radio.setRxPowerSaving(true, 20000, 6000));
  assert(radio.setRxPowerSaving(true, 38954, 15982));
  assert(radio.getRxPowerSavingStatus().armed);
  assert(radio.getRxPowerSavingStatus().effective_rx_us == 38954);
  assert(radio.getRxPowerSavingStatus().effective_sleep_us == 15982);
  assert(base.isRxPowerSavingEnabled() && dutyCount == 1);
  pins[busy] = true; // Sleeping SX1262 must not be polled over SPI.
  assert(!base.isReceiving() && base.getEstAirtimeFor(40));
  pins[busy] = false;
  mesh::RadioProfileConfig second;
  second.mode = mesh::RadioProfileMode::Rx;
  second.params = radio.primary();
  second.params.freq = 906.5f;
  base.profiles()->setSecondary(second, false);
  assert(base.prepareTransmitProfile(1) == RadioParamApplyResult::FAILED);
  uint8_t scratch[255];
  fake::clock += 3000;
  assert(!base.recvRaw(scratch, sizeof(scratch)) && base.receiveProfile() == 1);
  assert(base.isRxPowerSavingContinuousFallback());
  assert(radio.getRxPowerSavingStatus().suspended);
  assert(!radio.getRxPowerSavingStatus().effective_rx_us);
  const auto gen = base.receiveProfileGeneration();
  assert(gen == base.profiles()->generation[1]);
  signal(0x04); // preamble: remain on this visit while receiving
  fake::clock += 3000;
  assert(!base.recvRaw(scratch, sizeof(scratch)) && base.receiveProfile() == 1);
  signal(0);
  second.mode = mesh::RadioProfileMode::RxTx;
  base.profiles()->setSecondary(second, false);
  assert(base.prepareTransmitProfile(1) == RadioParamApplyResult::APPLIED);
  assert(base.receiveProfileGeneration() != gen);
  assert(!base.startSendRaw(scratch, 12)); // TX guard uses the selected frequency
  base.profiles()->setSecondary({}, false);
  assert(!base.recvRaw(scratch, sizeof(scratch)) && base.receiveProfile() == 0);
  assert(base.isRxPowerSavingEnabled() && dutyCount == 2);
  assert(!radio.getRxPowerSavingStatus().suspended);
  assert(base.setRxPowerSaving(false, 0, 0));
  assert(!base.isRxPowerSavingEnabled());
  auto fast = base.profiles()->primary;
  fast.sf = 5;
  fast.bw = 250;
  fast.preamble = 0;
  assert(base.trySetPrimaryParams(fast, true, nullptr) == RadioParamApplyResult::APPLIED);
  assert(base.profilePreamble(0) == 64);
  fast.preamble = 32;
  assert(base.trySetPrimaryParams(fast, true, nullptr) == RadioParamApplyResult::APPLIED);
  assert(base.profilePreamble(0) == 32);
  assert(radio.configure(910.525f, 62.5f, 7, 5, 2));
  assert(!base.setCodingRate(9) && base.setCodingRate(8) && base.setCodingRate(5));
  assert(!radio.setCADScanTimeoutMillis(1) && radio.setCADScanTimeoutMillis(100));
  base.setCADEnabled(true);
  assert(base.isTransmitChannelBusy() && base.isInRecvMode());  // no CAD IRQ
  base.setCADEnabled(false);

  uint8_t frame[255], out[255];
  for (unsigned i = 0; i < sizeof(frame); ++i) frame[i] = i;
  assert(!base.startSendRaw(frame, 256));
  assert(base.startSendRaw(frame, 255) && !base.isSendComplete());
#ifdef CONFIG_BOARD_MESH_T096
  assert(radio.setLoRaFemLnaEnabled(true) && pins[41]);  // still transmitting
#endif
  assert(length == 255 && !std::memcmp(frame, fifo, 255));
  assert(radio.trySetTxPower(3) == RadioParamApplyResult::BUSY);
  assert(!base.startSendRaw(frame, 10) && txCount == 1);
  signal(1);  // TX_DONE
  assert(base.isSendComplete() && base.isSendComplete());
  base.onSendFinished();
  assert(base.isInRecvMode() && radio.getPacketsSent() == 1);
  assert(regs[0x8A3] == 0 && regs[0x8B5] == 0x04);
#ifdef CONFIG_BOARD_MESH_T096
  assert(!pins[41]);
#elif defined(CONFIG_BOARD_MESH_TOWER_V2)
  assert(!pins[16]);
#endif

  signal(2);  // RX_DONE with an unread packet
  assert(radio.trySetRxBoostedGainMode(true) == RadioParamApplyResult::BUSY);
  assert(base.trySetParams(906.5f, 125, 8, 5) == RadioParamApplyResult::BUSY);
  assert(!base.startSendRaw(frame, 12));
  assert(base.recvRaw(out, 255) == 255 && !std::memcmp(frame, out, 255));
  assert(base.getLastRSSI() == -78 && base.getLastSNR() == -2);
  signal(2 | 64);  // CRC error
  assert(!base.recvRaw(out, 255));
  signal(2);
  assert(!base.recvRaw(out, 8));  // would truncate
  assert(base.isInRecvMode() && radio.getPacketsRecv() == 1 && base.getPacketsRecvErrors() == 2);
  radio.resetStats();
  assert(!radio.getPacketsRecv() && !radio.getPacketsSent() && !base.getPacketsRecvErrors());
  assert(base.trySetParams(906.5f, 125, 8, 5) == RadioParamApplyResult::APPLIED);
  assert(!base.startSendRaw(frame, 20));  // compiled bench frequency lock
  assert(!radio.configure(910.525f, 62.5f, 14, 5, 0));
  assert(base.isInRecvMode() && radio.primary().freq == 906.5f);
  assert(radio.configure(910.525f, 62.5f, 7, 5, 2));
  stuckAfterTX = true;
  assert(!base.startSendRaw(frame, 20) && !base.isInRecvMode() && !pins[csd]);
  checkOffline();
  pins[busy] = false;
  assert(base.recoverRadio(true));
#ifdef CONFIG_BOARD_MESH_T096
  assert(pins[30] && !pins[41] && radio.isLoRaFemLnaEnabled());
#endif
  stalled = true;
  assert(!base.isReceiving() && !base.isInRecvMode() && !pins[csd]);
  checkOffline();
  stalled = stuckAfterTX = false;
  assert(base.recoverRadio(true) && base.startSendRaw(frame, 20));
  signal(1);
  stalled = true;
  assert(!base.isSendComplete() && !radio.getPacketsSent());
  checkOffline();
  puts("SX1262 transport passed");
}
