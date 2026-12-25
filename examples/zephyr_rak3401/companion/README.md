# Zephyr Companion Bluetooth transport

This directory implements the Nordic UART link for a Zephyr-native
[Companion](../native). It uses Zephyr's peripheral host, software
controller and kernel. It runs alongside the application in the same
firmware image. It does not modify the pinned, time-limited GP37 recovery
probe. An Arduino/FreeRTOS application cannot call this transport by
booting that probe.

## Integration

Include `ble.conf` and a persistent Zephyr settings backend in the
application configuration. Use the Zephyr v4.3.0 revisions of CMSIS 6,
Nordic HAL and mbed TLS from `west.yml`. The latter provides PSA support
for the host's Secure Connections pairing. Compile `mc_ble.c` once and
include this directory and MeshCore's `src` in the include path.

The supplied `nvs.conf` needs two 4096-byte pages at
`[0xd2000, 0xd4000)` reserved exclusively for Zephyr settings. It
allows NVS to initialize an invalid region left by a previous, larger
application. Compile-time checks guard the storage location, extent and
app boundary. Never share this region with a filesystem, bootloader
staging, or a live application.

Call `mc_ble_start(full_name, device_pin)` once from the application
thread with the complete UTF-8 advertising name (1 to 29 bytes) and the
device's numeric six-digit pairing code. Check for a zero result before
calling `companion.startInterface(serial)` on a long-lived `McBleSerial`.
The application should service `serial.loop()` and the mesh loop
regularly. `mc_ble_set_pin` changes the code for future pairings.
Do not use the transport from an interrupt or workqueue callback.

The service advertises the 128-bit Nordic UART UUID and supplies the
name in the scan response. It advertises every 20 ms for 30 seconds,
then every 152.5 ms until connected. It requests a 15 to 30 ms interval.
With a saved idle interval the native Companion can ask the central for
a different interval during power saving. It reads the live timing from
the Zephyr connection object. When dynamic transmit power is enabled,
set the initial power with `mc_ble_set_tx_power` before starting the stack
and reapply it from the application thread on connection changes.

One authenticated link can exchange complete binary frames, each up to
176 bytes, over RX writes and TX notifications. The negotiated ATT MTU
must be at least the particular frame length plus three. There is no
USB framing or partial-frame prefix. The adapter uses the existing
MeshCore queue priority and stall recovery policy.

S140 bonds do not migrate to Zephyr's bond store. Remove the previous
pairing on the phone and pair with this firmware after switching stacks.
In the native application, configure a saved static identity before
`mc_ble_start`. Changing the local address invalidates existing Zephyr
bonds. With stealth enabled, the first authenticated client to send
Companion data becomes the allowed peer. The UUID remains visible but
the controller filters scan and connection requests. A stored peer
without a matching bond requires resetting stealth over unlocked USB.
A phone may need to rediscover the GATT handles. Legacy or Secure DFU
and the separate mOTA file stream are outside this UART service. A
Bluetooth bootloader update needs an independently working recovery
path. These transport tests do not establish phone or DFU compatibility.

## Verify

Run from the repository root. The host test uses the standard Arduino
mocks and the real Companion frame queue.

```sh
set -eu
out=$(mktemp -d)
src=examples/zephyr_rak3401/companion
g++ -std=c++17 -Wall -Wextra -Werror -isystem test/mocks -Isrc \
  "$src/tests/serial.cpp" -o "$out/check-serial"
"$out/check-serial"
```

For the ARM checks, use the [Zephyr environment](../README.md#reproduce)
with mbed TLS present beside the HAL modules. Build the dedicated non-LTO
link fixture. It does not initialize Bluetooth or contain a device PIN.
Never flash a fixture ELF.

```sh
modules=$(dirname "$ZEPHYR_BASE")/modules
for board in rak3401 t096 gat562_30s tower_v2; do
  cmake -GNinja -S "$src/tests" -B "$out/$board" \
    -DBOARD="mesh_$board/nrf52840" \
    "-DZEPHYR_MODULES=$modules/hal/cmsis_6;$modules/hal/nordic;$modules/crypto/mbedtls"
  cmake --build "$out/$board"
  python3 -B "$src/tests/verify_transport.py" "$out/$board/zephyr/zephyr.elf"
done
```

The emulator exercises the linked UART service, connection callbacks,
frame queue, pairing code selection, disable and reconnect handling.
It simulates the Bluetooth peer, notification delivery, work scheduling
and settings I/O. Pairing over the air, persistence across a power
cycle, latency and actual iPhone interoperability require hardware.

## Hardware check

Run the client tests without any BLE hardware or Bleak installation.

```sh
python3 -B examples/zephyr_rak3401/companion/tests/test_hardware.py
```

For an authorized, recoverable bench target running the native Companion,
use a Linux host with current BlueZ and Bleak. Pair the known board in
the OS beforehand and disconnect any other client. Supply its exact BLE
address and advertised name. The checker neither requests a PIN nor
attempts to guess one. It will only connect when the address, name and
advertised UART service match.

```sh
python3 -B examples/zephyr_rak3401/companion/tests/hardware.py \
  --board t096 --address "$BLE_ADDRESS" --name "$BLE_NAME"
```

This opens two independent connections, checks the v14 device and board
identifiers, compares the returned node identity, and exercises 20-byte
and 176-byte app start frames. The second pass requires BlueZ to report
at least 176 bytes of write-without-response capacity. Each pass checks
time, battery/storage, packet counts, the contacts stream and every
advertised channel slot. It reports uptime, battery voltage and packet
counts, and checks the loader version on the second connection. A channel
counts as saved when its name is nonempty. The client does not change
settings, send LoRa traffic or retrieve inbox messages.

Add `--usb-serial "$USB_SERIAL"` and install pyserial for the combined
check on a native build. It opens the matching MeshCore Zephyr port at
115200 with Bluetooth still subscribed. It compares both identities,
reads live BLE timing from the text terminal, checks overlong input,
returns to binary protocol and closes and reopens USB mid-command.
A subsequent BLE exchange catches replies sent to the wrong client.

For a recovery test use `--enter-legacy` with a compatible S140 loader or
`--enter-secure` with [standalone Zephyr DFU](../zdfu/README.md).
With [signed recovery](../zdfu/README-signed.md), add
`--signed-recovery "$RECEIVER_ID" --recovery-key "$KEY_ID" --erased-kib 60`
for the 22-page receiver. Use the IDs from the verified kit. Omit
`--erased-kib` if checking the IDs alone. A mismatch stops the test before
the DFU request. The IDs are display prefixes. The on-device verifiers
use the complete digests.

To test the default on a signed receiver, combine `--signed-recovery`
with `--enter-default`. The checker sends plain `start ota` after both
passes and requires a Secure DFU acknowledgement. This reboots the board.

After both passes, the client checks the loader version and issues the
requested local v14 `start ota` command once. It requires the expected acknowledgement
and a subsequent disconnection. This does not transfer firmware or prove
that the bootloader is visible. Verify the DFU advertisement separately.
