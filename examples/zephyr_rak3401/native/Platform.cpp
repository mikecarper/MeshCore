#include <Arduino.h>
#include <target.h>
#include <helpers/UsbDataLock.h>
#include <helpers/AdvertVerificationTask.h>
#include <native_storage.h>
#include <recovery.h>
#include <zephyr/random/random.h>
#include <zephyr/drivers/uart.h>
#include <zephyr/sys/reboot.h>
#include <hal/nrf_gpio.h>

uint32_t persistent_magic, persistent_time;
unsigned long millis() { return k_uptime_get_32(); }
unsigned long micros() { return k_cyc_to_us_floor64(k_cycle_get_64()); }
void delay(unsigned long ms) { k_msleep(ms); }
void delayMicroseconds(unsigned int us) { k_busy_wait(us); }
void yield() { k_yield(); }
void randomSeed(unsigned long) {} // No pseudo-random seed on a hardware RNG.
long random(long limit) { return limit > 0 ? sys_rand32_get() % limit : 0; }
long random(long a, long b) { return a < b ? a + random(b - a) : a; }
void pinMode(uint8_t pin, uint8_t mode) {
  if (mode == OUTPUT && board.isUserGpioAvailable(pin)) nrf_gpio_cfg_output(pin);
}
int digitalRead(uint8_t pin) {
  return board.isUserGpioAvailable(pin) ? nrf_gpio_pin_read(pin) : LOW;
}
void digitalWrite(uint8_t pin, uint8_t level) {
  if (board.isUserGpioAvailable(pin)) nrf_gpio_pin_write(pin, level);
}
mesh::LocalIdentity radio_new_identity() {
  class Entropy final : public mesh::RNG {
    void random(uint8_t *dest, size_t size) override {
      if (sys_csrand_get(dest, size) != 0) k_panic();
    }
  } rng;
  return mesh::LocalIdentity(&rng);
}

bool mesh::verifyAdvertWhileScanning(Radio&, const Identity& id, const uint8_t* signature,
                                     const uint8_t* message, int length) {
  return id.verify(signature, message, length);
}
uint16_t ZephyrBoard::getBattMilliVolts() { return native_battery_mv(); }
const char *ZephyrBoard::getManufacturerName() const { return CONFIG_BOARD; }
uint8_t ZephyrBoard::getStartupReason() const { return BD_STARTUP_NORMAL; }
void ZephyrBoard::reboot() {
  if (native_storage_sync() == 0) sys_reboot(SYS_REBOOT_COLD);
}
bool ZephyrBoard::rebootToUf2Bootloader() { return mesh_recovery_request(MESH_RECOVERY_USB) == 0; }
bool ZephyrBoard::supportsLegacyBleDfuEntry() const { return mesh_recovery_available(MESH_RECOVERY_LEGACY); }
bool ZephyrBoard::rebootToBleBootloader(bool legacy) {
  return mesh_recovery_request(legacy ? MESH_RECOVERY_LEGACY : MESH_RECOVERY_SECURE) == 0;
}
bool ZephyrBoard::getBootloaderVersion(char *version, size_t len) {
  return mesh_recovery_command("get bootloader.ver", version, len);
}

// Newlib references the process finalizer, but Zephyr has no process exit.
extern "C" void _fini(void) {}
