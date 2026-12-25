#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

enum mesh_recovery_mode {
    MESH_RECOVERY_LEGACY,
    MESH_RECOVERY_SECURE,
    MESH_RECOVERY_USB,
};

/* Call once from main() after applyUsbDataLockAtBoot(). No flash writes.
 * A USB initialization error does not disable a verified BLE route. */
int mesh_recovery_init(void);
uint32_t mesh_usb_epoch(void);
bool mesh_recovery_available(enum mesh_recovery_mode mode);

/* Local, authenticated commands only. Success schedules a deferred reset.
 * The application must have committed any pending settings beforehand. */
int mesh_recovery_request(enum mesh_recovery_mode mode);

/* Returns false for an unrecognized command. Never call from a mesh packet. */
bool mesh_recovery_command(const char *command, char *reply, size_t capacity);

#ifdef __cplusplus
}
#endif
