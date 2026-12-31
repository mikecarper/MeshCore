#pragma once

#include "RXPowerSaving.h"
#if MESH_SX1262_TCXO
#include "SX1262AgcPatch.h"
#include <helpers/CheckedSettingsFile.h>
#if defined(NRF52_PLATFORM) || defined(STM32_PLATFORM)
#include <helpers/AtomicFileWriter.h>
#else
#include <helpers/ContactFileTransaction.h>
#endif
#include <stdio.h>
#include <string.h>

namespace mesh { namespace tcxo {

// The four radio roles load these settings before radio_init(). Keep the
// independently saved settings out of existing role preference layouts.
constexpr char path[] = "/rx_tcxo_v1";
constexpr char agcPath[] = "/agc_patch_v1";
constexpr uint8_t agcDefault = 3;  // follow the build default, even after OTA
constexpr uint16_t agcTag = 0xA700;
inline uint8_t& savedAgcPatch() {
  static uint8_t saved = agcDefault;
  return saved;
}
inline FILESYSTEM*& filesystem() {
  static FILESYSTEM* fs = nullptr;
  return fs;
}

inline uint16_t readSetting(const char* name) {
  uint8_t b[4];
  if (!storage::readFixedSettingsFile(filesystem(), name, b, sizeof(b))
      || (b[0] ^ b[2]) != 255 || (b[1] ^ b[3]) != 255) return 0;
  return b[0] | (uint16_t(b[1]) << 8);
}

inline uint16_t readDelay(const char* name) {
  const uint16_t us = readSetting(name);
  return us >= minimumUs && us <= normalUs ? us : 0;
}

inline void beginSettings(FILESYSTEM* fs) {
  filesystem() = fs;
  uint16_t us = readDelay(path);
  uint16_t patch = readSetting(agcPath);
#if defined(ESP32_PLATFORM) || defined(RP2040_PLATFORM)
  if (!us) us = readDelay("/rx_tcxo_v1.bak");
  if (!patch) patch = readSetting("/agc_patch_v1.bak");
#endif
  state().requested = state().admitted = us ? us : defaultUs;
  savedAgcPatch() = patch >= agcTag && patch <= agcTag + agcDefault
      ? uint8_t(patch - agcTag) : agcDefault;
  sx126xAgcPatchMode() = savedAgcPatch() == agcDefault ? SX126X_REGISTER_PATCH : savedAgcPatch();
}

inline bool saveSetting(const char* name, uint16_t value) {
  auto* fs = filesystem();
  if (!fs) return false;
  const uint8_t low = uint8_t(value), high = uint8_t(value >> 8);
  const uint8_t data[] = {low, high, uint8_t(~low), uint8_t(~high)};
#if defined(NRF52_PLATFORM)
  return storage::writeCheckedSettingsFile(fs, name, data, sizeof(data))
      == AtomicFileWriter::Outcome::Committed;
#elif defined(STM32_PLATFORM)
  AtomicFileWriter file(fs, name);
  return file.commit(file.write(data, sizeof(data)) == sizeof(data));
#else
  ContactFileTransaction file(fs, name);
  return file && file.write(data, sizeof(data)) == sizeof(data)
      && file.commit() && readSetting(name) == value;
#endif
}

inline bool handleAgcPatch(const char* command, char* reply, size_t capacity) {
  static constexpr char key[] = "set agc.patch";
  const bool get = !strcmp(command, "get agc.patch");
  if (!get && (strncmp(command, key, sizeof(key)-1)
      || (command[sizeof(key)-1] && command[sizeof(key)-1] != ' '))) return false;
#if MESH_RADIO_AUTO_FAMILY || MESH_RADIO_AUTO_LR1121
  if (autoLoRaRxPowerSavingFamily() != LoRaRadioFamily::SX126x) {
    snprintf(reply, capacity, "ERR - SX1262 required");
    return true;
  }
#endif
  static const char* const names[] = {"off", "legacy", "st", "default"};
  if (!get) {
    const char* value = command + sizeof(key)-1;
    while (*value == ' ') ++value;
    uint8_t mode = 0;
    if (!strcmp(value, "on")) mode = 2;
    else if (*value >= '0' && *value <= '2' && !value[1]) mode = *value - '0';
    else {
      while (mode <= agcDefault && strcmp(value, names[mode])) ++mode;
      if (mode > agcDefault) {
        snprintf(reply, capacity, "ERR - use off, legacy, st, on or default");
        return true;
      }
    }
    if (mode != savedAgcPatch() && !saveSetting(agcPath, agcTag | mode)) {
      snprintf(reply, capacity, "ERR - AGC patch save failed");
      return true;
    }
    savedAgcPatch() = mode;
  }
  const uint8_t next = savedAgcPatch() == agcDefault ? SX126X_REGISTER_PATCH : savedAgcPatch();
  snprintf(reply, capacity, "%sactive=%s saved=%s default=%s%s", get ? "> " : "OK - ",
           names[sx126xAgcPatchMode()], names[savedAgcPatch()], names[SX126X_REGISTER_PATCH],
           next == sx126xAgcPatchMode() ? "" : " reboot required");
  return true;
}

inline uint16_t parseDelay(const char* value) {
  if (!strcmp(value, "default")) return defaultUs;
  uint32_t us = 0;
  for (; *value; ++value) {
    if (*value < '0' || *value > '9') return 0;
    us = us * 10 + (*value - '0');
    if (us > normalUs) return 0;
  }
  return us >= minimumUs ? uint16_t(us) : 0;
}

template<class Prefs, class QueueApply>
bool handleCommand(const char* command, char* reply, size_t capacity, Prefs& prefs, QueueApply queue,
                   uint16_t radio_preamble = 0) {
  if (handleAgcPatch(command, reply, capacity)) return true;
  static constexpr char key[] = "set radio.rxps.tcxo";
  const bool get = !strcmp(command, "get radio.rxps.tcxo");
  if (!get && (strncmp(command, key, sizeof(key)-1)
      || (command[sizeof(key)-1] && command[sizeof(key)-1] != ' '))) return false;
  auto& clock = state();
  if (!clock.present) {
    snprintf(reply, capacity, "ERR - SX1262 TCXO unavailable");
  } else if (get) {
    snprintf(reply, capacity, "> normal=%u,rxps=%u,active=%u,check=%s,faults=%lu,pending=%u,wake_flags=%lu (us)",
        unsigned(normalUs), unsigned(clock.requested),
        unsigned(clock.restore ? clock.admitted : normalUs),
        clock.blocked ? "failed-continuous" : clock.checked ? "ok" : "untested",
        (unsigned long)clock.faults, unsigned(clock.pending), (unsigned long)clock.wakeFlags);
  } else {
    const char* value = command + sizeof(key)-1;
    while (*value == ' ') ++value;
    const uint16_t us = parseDelay(value);
    uint32_t rx = prefs.rx_ps_rx_us, sleep = prefs.rx_ps_sleep_us;
    if (!us) {
      snprintf(reply, capacity, "ERR - use %u..%u us or default", unsigned(minimumUs), unsigned(normalUs));
    } else if (prefs.rx_ps_level && !recalcRxPowerSavingFromLevel(
        prefs.rx_ps_level, prefs.sf, prefs.bw, prefs.rx_ps_preamble, radio_preamble,
        &rx, &sleep, nullptr, nullptr, us + 1000UL)) {
      snprintf(reply, capacity, "ERR - RXPS timing");
    } else if (us != clock.requested && !saveSetting(path, us)) {
      snprintf(reply, capacity, "ERR - TCXO save failed");
    } else {
      clock.requested = us;
      clock.pending = true;
      prefs.rx_ps_rx_us = rx;
      prefs.rx_ps_sleep_us = sleep;
      queue();
      snprintf(reply, capacity, "OK - RXPS TCXO %u us queued", unsigned(us));
    }
  }
  return true;
}

}} // namespace mesh::tcxo
#endif
