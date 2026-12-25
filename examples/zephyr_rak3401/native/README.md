# Native MeshCore Companion on Zephyr

Experimental firmware for the T096, RAK3401, GAT562 30S and MeshTower V2 SD.
Check [board qualification](../zdfu/README-signed.md#mercerwood-qualification-notes)
for hardware coverage. Use a recoverable bench unit
with USB access, initialized Companion storage and a matching original
application ZIP. Do not deploy to sealed or Bluetooth-only devices.

This application links the existing MeshCore Companion, dispatcher,
data store and packet handling to Zephyr's Bluetooth host, controller
and kernel. The [Bluetooth adapter](../companion/README.md) carries
the Companion protocol over authenticated Nordic UART. RadioLib drives
the SX1262 directly. The default build has no timeout. It supports 350
contacts, 40 channels and a 256-message offline queue.

## Flash and recovery

The native application uses Zephyr Bluetooth in every row. The loader
and the flash below the app determine which recovery service can run.

| Recovery profile | App base | App limit | Default Bluetooth update |
| --- | ---: | ---: | --- |
| S140 6.1.1 and OTAFIX | 0x26000 | 688 KiB | Legacy DFU on 2.4.21+ |
| [S113 7.2.0 and matched OTAFIX](recovery/README.md#s113-bench-profile) | 0x1c000 | 728 KiB | Legacy DFU, FWID 0x0102 |
| Signed Zephyr MCZDFU02 | 0x26000 | 640 KiB | Secure DFU, matched signed ZIP |

S113 moves the first two boundaries below. The ten extra 4 KiB pages
extend the app partition. They do not increase the Companion's LoRa
staging allowance. The bond, filesystem and loader addresses stay fixed.
The S113 app is linked separately. The other two profiles can share
one application binary if it fits the smaller limit, using different ZIPs.

| Addresses (end exclusive) | KiB | Owner |
| --- | ---: | --- |
| 0x00000-0x01000 | 4 | MBR |
| 0x01000-0x26000 | 148 | S140 6.1.1 or a matched standalone Zephyr receiver |
| 0x26000-0xd2000 | 688 | Zephyr and MeshCore application |
| 0xd2000-0xd4000 | 8 | Zephyr Bluetooth settings and bonds |
| 0xd4000-0xed000 | 100 | Existing Companion ExtraFS |
| 0xed000-0xf4000 | 28 | Existing primary LittleFS |
| 0xf4000-0xfe000 | 40 | OTAFIX |
| 0xfe000-0x100000 | 8 | MBR parameters and bootloader settings |

The application stack stops at reset. The stock loader uses S140 for
Bluetooth DFU. The [standalone receiver](../zdfu/README.md) instead
boots its own Zephyr stack with a dedicated OTAFIX build. In this
original pinned profile 84 KiB below the application holds recovery, 64 KiB is erased,
and the application must leave its last 40 KiB for a staged loader
(648 KiB maximum). The [signed profile](../zdfu/README-signed.md)
uses 88 KiB for recovery and leaves 60 KiB erased in the tested builds.
Two additional 4 KiB records below loader staging limit that profile to
640 KiB of application space. Use `get ota.recovery` for the installed
profile, receiver ID, key ID and current count of erased low pages.
The 75-second probe cannot write firmware. Avoid
the GP37 repeater profile here. It stages files inside Companion ExtraFS.

Both existing LittleFS volumes must mount without repair. Resolve a
pending filesystem relocation, remapped bad pages or unreadable identity
on the original firmware before testing. A larger S140 application can
overwrite the two Zephyr bond pages when restored. Keep a separate
backup of important settings. No S140 bond migration is attempted.

## Build and package

Use the [Zephyr environment](../README.md#reproduce), including mbed TLS
at the revision pinned in Zephyr v4.3.0. The CMake build uses the local
Adafruit nRF52 framework and the Crypto, RadioLib 7.8.1, CayenneLPP,
ArduinoJson and base64 sources in the cached RAK3401 Companion libraries.
Set `-DADA_ROOT=...` and `-DDEPS=...` if those caches are elsewhere.
Packaging requires adafruit-nrfutil. Run from this directory.

```sh
set -eu
board=t096  # or rak3401, gat562_30s, tower_v2
out=$(mktemp -d)
modules=$(dirname "$ZEPHYR_BASE")/modules
cmake -GNinja -S . -B "$out" -DBOARD="mesh_$board/nrf52840" \
  -DMESH_NATIVE_TRIAL=OFF \
  "-DZEPHYR_MODULES=$modules/hal/cmsis_6;$modules/hal/nordic;$modules/crypto/mbedtls"
cmake --build "$out"
python3 -B package.py "$out" "$board"
```

The output is a Legacy application-only ZIP. The package command checks
the board, profile, flash and RAM ranges, and payload bytes. The shared
Nordic device type does not identify an individual board. Check the model
before transfer. Use a different build directory with
`-DMESH_NATIVE_TRIAL=ON` and `package.py --trial` for wired diagnostics.
Only that build emits startup stages over CDC and requests USB DFU
after six minutes. Stage 1 checks recovery, 2 mounts storage, 3 checks
the data store, 4 loads preferences, 5 starts Bluetooth and 6 starts LoRa.

## Radio adapter tests

The native app owns SPI2. The GAT562 powers the SX1262 via P1.05 and
uses DIO2 for RF switching. The MeshTower drives the front end via
P0.15 and P0.16 and gates the battery divider via P0.21. The host test
checks the board's SPI signals, TX and RX transitions, fault shutdown,
battery scale and ADC timeout handling with the real RadioLib driver.
Run from this directory with a cached RadioLib checkout.

```sh
set -eu
work=$(mktemp -d)
for board in rak3401 t096 gat562_30s tower_v2; do
  cmake -S radio/test -B "$work/$board" -DBOARD="$board"
  cmake --build "$work/$board"
  ctest --test-dir "$work/$board" --output-on-failure
done
```

## Managing a native Companion

This is a separate build of the MeshCore application. It runs Zephyr's
Bluetooth stack even when S140 remains on flash for an older loader. An
existing Arduino application or OTAFIX image that calls S140 still needs
S140. For operation with S140 removed use the matched
[signed recovery profile](../zdfu/README-signed.md).

Use an unlocked USB port and a known private Bluetooth PIN for the first
test. The T096 status page does not show a randomly chosen PIN.
Follow the [recovery instructions](recovery/README.md) for the installed
loader. Forget the previous Bluetooth pairing on the client after switching
stacks and pair again.

- USB CDC at 115200 supports the v14 binary protocol. Send
  `+++MESHCORE-TERM-START` followed by a carriage return for the text CLI.
  Send `+++MESHCORE-TERM-STOP` on its own line to return to binary mode.
  Closing the port clears partial commands. The 1200-baud DFU touch
  and USB data lock remain in effect.
- USB and authenticated Bluetooth can be used together. Use USB to
  `set bluetooth off` or `set bluetooth on`. The choice survives a reboot.
  LoRa and unlocked USB stay available when Bluetooth is disabled.
- `set bluetooth.mac random` saves a random static address. Changing the
  local identity on reboot clears Zephyr's bonds. Pair again after a change.
  `set bluetooth.stealth on` accepts the first authenticated, bonded
  Companion client that exchanges data after reboot. The controller then
  filters connection and scan requests by peer. The service UUID can still
  be seen. A saved peer without a matching Zephyr bond keeps Bluetooth off.
  To explicitly return to the factory identity use `set bluetooth.stealth off`,
  `set bluetooth.mac default` and `set bluetooth on` over USB.
- `get bluetooth.interval` shows both the preference and the actual
  negotiated timing. `set bluetooth.interval auto` requests 15 to 30 ms.
  With power saving on, a value from 8 to 3000 ms requests an idle
  interval after three quiet seconds. Traffic requests the normal
  interval again. The central can reject either request.
- `set bluetooth.tx 0` selects 0 dBm for advertising and the active
  link. `set bluetooth.tx auto` restores +4 dBm. Use `get bluetooth.tx`
  to check the configured step and controller-selected advertising power.
  These are Bluetooth settings and leave LoRa TX power alone.

## Peripherals and radio profiles

The T096 uses its ST7735 display for a timed status page. Press the
button or use `display wake`, `display sleep` and `get display.status`.
A completed SPI frame counts as a write. It does not check the pixels.
`set gps on` starts the onboard receiver. Use `get gps.status` to check
power and UART traffic, then `get gps.diag` for NMEA checksums, satellite
count and fix age. GPS and display share a power rail. Both must be off
before the rail shuts down. The other boards run headless.

All four targets use the same SX1262 driver. `get radio.rxps.status`
reports whether receive power saving is armed. `set radio2` configures
a second profile on the same transceiver. It takes turns listening on
the two profiles, with continuous receive during each visit. Power saving
resumes when the second profile is disabled. `get radio.scan` shows the
switch sample counters and worst observed time in each direction. The
slowdown test for automatic preamble tuning has a separate settling time.
`tempradio` uses the stock timing rules for the requested modulation.
`normalradio` returns to the saved primary parameters.

## USB-backed LoRa OTA

Optimized builds enable `MESH_NATIVE_SEEDER` by default. A USB host runs
the mOTA server and owns the port from `ota folder on` through
`ota folder off`. A cable disconnect releases the folder. Use `ota status`
and `ota folder` before attaching. The host supplies the package bytes.
The native Companion can serve images over LoRa, with hardware targets
listed by numeric ID. To capture a package, connect a host that supports
the mOTA storage operations on the receiving Companion. Use its authenticated
Bluetooth control channel to run `ota ls` and `ota get <id> folder` while
USB belongs to the host. The receiving radio streams the file back to the
host. This profile cannot install an incoming LoRa
image, serve its own flash or use a BLE-hosted folder. Use the matched
recovery path for local updates. The non-LTO recovery diagnostics build
omits the seeder to fit flash. Select `-DMESH_NATIVE_SEEDER=OFF` explicitly
if reusing a directory previously configured with it enabled.

Run `python3 usb/check_seeder.py SERIAL_NUMBER` with pyserial and an idle
bench radio to check both USB entry modes using an empty folder. Pair
and verify the Companion separately with the Bluetooth hardware client.

## Mercerwood tests without S140

The T096 (653156 bytes) and GAT562 30S (634688 bytes) ran the same
Companion binaries as the S140 tests below. The signed and Legacy
ZIPs have different metadata. The bench compared the application
bytes before testing. A 4 KiB Nordic MBR and a matched 40 KiB OTAFIX
bootloader remained. Both the Companion and Bluetooth recovery ran
Zephyr. The bench used a Linux BlueZ central and no debug probe.

On both radios the signed receiver installed the app over Bluetooth.
The authenticated Companion accepted `start ota secure` and handed off
to that receiver for the 40960-byte OTAFIX 2.4.23-preview.5 to
preview.6 upgrade. Each board restarted and reconnected with its bond
intact. Before and after the upgrade the Companion verified the receiver
digest and reported `MCZDFU02` with the expected IDs and 60 KiB erased.
The [flash accounting](../zdfu/README-signed.md#what-the-smaller-receiver-saves)
includes the recovery records, loader stage and bond pages.

Both radios rejected `start ota legacy` and stayed in the Companion.
The standalone receiver implements Secure DFU only. A Legacy application
ZIP cannot be sent to this receiver even when the application bytes are
identical to the signed build. Plain `start ota` selected Secure DFU on
both boards. Each receiver accepted the signed return capsule over BLE.

After S140 restoration the GAT562 30S received the same native app
over Legacy DFU. On the same preview.6 loader, `get ota.recovery` now
reported `legacy=yes secure=no usb=yes`. The paired client used
`start ota legacy` to send the original OTAFIX 2.4.22 loader over BLE.
The board stayed in USB DFU after the loader change. The bench reloaded
the original repeater by USB and verified its hash and loader CRC.
Keep USB recovery available. A Legacy loader change can consume the
application slot when no separate staging area fits.

The T096 received its original Companion via Legacy BLE and its
2.4.19 loader via USB. Both radios finished with the same stock hashes,
loader versions and radio settings recorded before this run. These
checks do not cover an iPhone or sealed devices.

The USB and Bluetooth checks included a live 30 ms interval, MTU 247,
reconnect, all 40 channel slots and USB folder disconnect. The two
LoRa folder transfers below passed again in both directions with exact
file comparisons. These synthetic transfers exercised seeding and capture.
No LoRa image was installed. The T096 produced display frames and GPS
data without a position fix. Enabling the secondary receive profile
paused RX power saving and disabling it rearmed the receiver.

## Mercerwood radio and peripheral checks

Both boards ran the native application with S140 left in place for
stock bootloader recovery. Linux BlueZ negotiated a 30 ms interval and
ATT MTU 247. The client exercised USB while connected by Bluetooth,
reconnected, and read 40 channel slots. Both radios released the USB
folder after a host disconnect. The two transfers used a temporary
909.950 MHz / 250 kHz / SF5 / CR5 profile with a 64-symbol preamble,
TX set to 2 dBm and repeating off. The file contents were synthetic
test data for an unassigned target. Each host compared the complete
received container with the original before accepting it.

| Source | Receiver | Blocks | Bytes | Result |
| --- | --- | ---: | ---: | --- |
| T096 | GAT562 30S | 1 | 490 | Exact match |
| GAT562 30S | T096 | 3 | 4678 | Exact match |

After the test the original T096 Companion (`8706B8AF350E06C9`,
OTAFIX 2.4.19) and GAT562 repeater (`26D129436D472C30`, OTAFIX 2.4.22)
were restored. Both reported the original radio parameters.

The T096 also reconnected to the bonded peer after reboot and
advertised a saved random static identity in a separate test. A second
receive-only profile suspended RX power saving and disabling it rearmed
the receiver. The status panel completed SPI frames and the shared rail
shut down with both peripherals off. GPS delivered checksum-valid NMEA.
The bench did not establish a position fix, inspect the screen visually
or test iOS. RAK3401 and MeshTower V2 SD passed the build, simulated
radio and signed pre-boot checks for this revision. They still need the
same on-device tests. These results do not qualify sealed units.

## USB and Bluetooth bench checks

On the Mercerwood T096 with OTAFIX 2.4.19, the same node identity was
read over both transports. Both passes of the
[hardware client](../companion/README.md#hardware-check) completed at a
live 30 ms interval. The Pi declined the 100 ms idle request. USB was
still available after booting with Bluetooth saved off. Changing Bluetooth
power from +4 to 0 dBm kept the connection open. After reboot the scanner
saw 0 dBm in the advertisement, then +4 dBm after selecting auto.
The scanner reads the advertised field. Physical RF output was unmeasured. These checks
used the native application with S140 stored for loader recovery.
The signed application verifier also accepted all four native board
images under the 640 KiB limit in emulation.

## Mercerwood T096 results

USB serial DFU brought the original Companion from OTAFIX 2.4.19 to
2.4.22. The initial `start ota legacy` came from the USB terminal.
The bench then used Linux Bluetooth for these steps with S140 intact.

1. The loader installed the 550,404-byte trial application from a Legacy
   application ZIP. After removing the old client pairing, the test host
   paired to Zephyr using the original device name and address.
2. The Zephyr Companion accepted `start ota legacy` over its authenticated
   Bluetooth CLI. The loader installed the 40,960-byte 2.4.23-preview.2
   bootloader ZIP. The trial application restarted, accepted the previous
   Zephyr pairing and reported the new version over Bluetooth.
3. A second handoff installed the 549,628-byte persistent Companion.
   The test host made eight connections through 448 seconds of uptime,
   past the trial and watchdog deadlines. The device received 31 LoRa
   packets by that point. This was a passive receive check.
4. At 467 seconds the persistent build handed off to Legacy DFU again.
   The original application and OTAFIX 2.4.19 were both restored over
   Bluetooth. The second recovery command was sent over USB. The
   original Companion hash `8706B8AF350E06C9` and radio settings matched.

Each connection pair exercised the Companion v14 device query, app start
with 20-byte and 176-byte writes, time, battery, packet counts, contacts,
all 40 channel slots and the loader query. The test unit had one named
channel and zero contacts. This does not measure retention of a populated
database. The Linux client needed a fresh MTU query on reconnect when
BlueZ reported a cached 20-byte characteristic size. The live MTU was 247.

The RAK3401 and GAT562 30S Full layouts include the 8-byte peripheral
mode footer before the traffic settings. The native builds read these
252-byte records. The T096 and MeshTower V2 SD use the 244-byte layout. If the
saved settings cannot be read, a matching independent receiver can
accept the return package without either volume being reformatted.
See the [standalone test results](../zdfu/README.md#mercerwood-tests)
for the newer builds without S140. The separate repeater results in
[S140_LOAN.md](../S140_LOAN.md) cover different firmware.
