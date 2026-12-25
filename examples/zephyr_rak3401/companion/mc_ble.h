/* Optional Nordic UART transport for a Zephyr-native MeshCore Companion. */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum { MC_BLE_FRAME_MAX = 176, MC_BLE_NAME_MAX = 29 };

/* Call once from main with the full GAP name and this device's pairing
 * code. Configure a dedicated Zephyr settings backend for bonds first.
 * The transport starts the Bluetooth stack and owns advertising.
 * All functions returning int report errors as negative errno values. */
#ifdef MESH_ZEPHYR_NATIVE
int mc_ble_configure_identity(const uint8_t *address, uint8_t peer_type, const uint8_t *peer);
int mc_ble_claim_peer(uint32_t generation, uint8_t *type, uint8_t peer[6]);
#endif
int mc_ble_start(const char *name, uint32_t pin);
/* Called by the application thread, never the Bluetooth/system workqueue.
 * Disable drops any link and queued frames, preserving the stack and bonds. */
int mc_ble_set_enabled(bool on);
/* Applies to subsequent pairing attempts, preserving current bonds. */
int mc_ble_set_pin(uint32_t pin);
#ifdef CONFIG_BT_CTLR_TX_PWR_DYNAMIC_CONTROL
/* The application thread supplies the saved value before start and on each
 * new connection. The controller chooses the actual step, in dBm. */
int mc_ble_set_tx_power(int8_t dbm);
int8_t mc_ble_advertising_power(void);
#endif
/* GAP units: 1.25 ms intervals, event count, 10 ms supervision timeout. */
struct mc_ble_timing {
    uint16_t interval, latency, timeout;
};
int mc_ble_get_timing(struct mc_ble_timing *timing);
int mc_ble_request_interval(uint32_t generation, uint16_t units);
bool mc_ble_connected(void);
uint32_t mc_ble_generation(void);
bool mc_ble_pairing_requested(void);
bool mc_ble_rx_pending(void);
size_t mc_ble_tx_capacity(uint32_t generation);
int mc_ble_disconnect(void);
int mc_ble_disconnect_session(uint32_t generation);

/* Call from the Companion thread. Each RX write and TX notification is
 * one complete binary frame. Receive returns length or 0 when idle.
 * Pass the returned generation to send, including for deferred responses.
 * For unsolicited pushes capture mc_ble_generation() when queuing them.
 * Send returns length after acceptance by the stack. A stale generation
 * returns -ENOTCONN. Never retry a reply against a newer generation. */
int mc_ble_receive(uint8_t *dest, size_t capacity, uint32_t *generation);
int mc_ble_send(uint32_t generation, const uint8_t *src, size_t len);

#ifdef __cplusplus
}
#endif
