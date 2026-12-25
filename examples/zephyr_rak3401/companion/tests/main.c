/* Link-only fixture. Never initializes hardware or supplies a pairing PIN.
 * Keep each public entry point reachable in the non-LTO image for emulation. */
#include "../mc_ble.h"

int main(void)
{
    if (mc_ble_start(NULL, 0)) return 0;
    uint8_t frame[MC_BLE_FRAME_MAX];
    uint32_t generation = mc_ble_generation();
    int len = mc_ble_receive(frame, sizeof(frame), &generation);
    if (len > 0) return mc_ble_send(generation, frame, len);
    if (mc_ble_connected() && mc_ble_pairing_requested()) return mc_ble_disconnect();
    if (mc_ble_rx_pending() || mc_ble_tx_capacity(generation)) return mc_ble_set_enabled(false);
    return mc_ble_set_pin(generation);
}
