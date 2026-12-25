# Temporary Zephyr BLE recovery for GP37 repeaters

This lab profile keeps a Bluetooth recovery path during a LoRa delta. The
paired loader normally verifies Nordic S140 6.1.1 and routes interrupts
through it. A repeater with a configured, enabled BLE bridge can then use
S140. Zephyr runs separately, only for recovery. It provides no bridge.

For deltas needing up to 68 KiB more space, see the separate
[local S140 compression profile](S140_PACK.md). It restores Nordic BLE at
boot without transferring either Bluetooth stack.

Use the [GP37 installation guide](S140_LOAN.md) with the matched artifacts
below. Stock OTAFIX, the old UART probe and the Companion MCZDFU packages
use different handoffs. Keep USB recovery available during bench testing.

## Update and recovery

1. Check `ota resident` for `resident=s140 loan=off preapp=0` and
   `tiers=3 dfu=1`. Keep the matching signed `s140.mota` available.
   With a configured bridge, record `get blebridge.running`.
2. In the LoRa updater supply the signed delta and both stack files.
   Select **Use Zephyr** to require recovery during the delta. Auto
   minimizes radio packets and can select a full loan when GFSK is off.
   A full loan can overwrite every Bluetooth page. It has no BLE fallback.
3. The middle option installs `zephyr.mota`. The bridge pauses. Check
   `resident=zephyr` and `preapp=98304`. The signed delta can now borrow
   the 24 pages from 0x0E000 up to 0x26000. The receiver stays protected.
4. A damaged app or a detected boot loop can start the verified Zephyr
   receiver. On a working app, use `ota resident dfu` to test entry.
   A nearby Bluetooth client can send `app-recovery.zip` or the paired
   `app2-recovery.zip` to `MC-R-<board>` using Nordic Secure DFU (FE59).
   The init packet is unsigned. The receiver requires the board ID, size
   and exact app SHA-256 approved in the loader. It commits vectors last.
   This path accepts only the paired apps. It cannot update the loader.
   The idle timeout is 12 minutes. An invalid app reenters recovery.
   An invalid receiver requires wired recovery.
5. Leave the browser open. After a successful delta or return from recovery
   to a valid app, MeshCore requests `s140.mota` once on the next active
   TempRadio window. The sender must be available. The browser verifies the
   return after reboot. After manual BLE recovery, reopen TempRadio and
   serve the same signed file. If needed, use `ota resident pull 0A058357`
   then `ota resident install <normalized_sha256>` after download. Check
   `resident=s140 loan=off preapp=0`, the app hash, and
   `get blebridge.running`. Restoration preserves the bridge configuration.

For an explicit full loan, `ota resident loan on` reboots into direct MBR
dispatch for one boot. Verify `loan=on preapp=151552` before sending data.
If S140 remains intact, `ota resident loan off` reboots back through S140.
The loader grants the loan only after a software reset. A running stack
cannot be loaned in place.

## Flash use and compression

The receiver uses the OTAFIX Upkr sources. The stored size includes a
small self-contained RAM unpacker, CRC check and watchdog handling.
The loader's own decoder has no public call interface. Even the smallest
compressed stream exceeds 12 pages. All four complete images take 13
pages (52 KiB), saving seven pages (28 KiB) over uncompressed storage.

| Package board | Raw bytes | Upkr bytes | Stored bytes | Free in slot |
| --- | ---: | ---: | ---: | ---: |
| rak3401 | 80940 | 52006 | 52976 | 272 |
| t096 | 80972 | 51991 | 52960 | 288 |
| gat562_30s | 80876 | 51954 | 52928 | 320 |
| tower_v2 | 80972 | 51995 | 52964 | 284 |

A second Upkr pass on each complete `resident.bin` increased all four
sizes. With the level 9 Thumb filter the RAK3401 grew to 53746 bytes,
T096 to 53721, GAT562 to 53711 and Tower to 53750. Plain Upkr, zlib
and XZ also grew every image, even before adding a second decoder.
The RAK3401 needs to lose 3824 bytes to fit 12 pages (49152 bytes).
Its 52006-byte stream alone exceeds that limit. The 12-page UART probe
in [packed](packed/README.md) lacks the DFU installer.

For a 696 KiB app the 44 KiB bootloader staging area at 0xE2000..0xECFFF
already overlaps the 100 KiB OTA reserve. The signed delta can use all
11 pages. Count them once. Paired GP37 recovery builds default to 84 KiB
of retained RAM while S140 is inactive. With 96 KiB below the app,
the middle option fits 280 KiB plus available settings pages, or
296 KiB with four spare pages. The Companion's 0xC7000 staging address
falls inside the repeater app.

The package builder detects the extended layout in the app and checks
the second app for the same layout. The generated `resident.h` selects
the GP37 field loader. The matching loader includes the
`MOTALR20` prefix immediately before its original SD03 descriptor. The
Zephyr receiver can still find its exact app pins. The live repeater
reports `MCRFLR20` and adds `lowram=20480` to `ota ram` when the 24 or
37 low flash pages are available. It fills those flash pages before
the five low RAM pages. S140 keeps its reservation while active.
Standard repeater builds keep their original layout.

To reproduce the older 64 KiB layout, set `-DMESH_GP37_RETAIN_LOW_RAM=0`,
use `--resident zephyr`, pass `--gp37 --ble-recovery` to the packager
and pass `MOTA_PREAPP_PAGES=37 MOTA_GP37_FIELD=1` to Make.

## Build and test a matched set

Start in the MeshCore root with the [packed build prerequisites](packed/README.md#reproduce)
and the OTAFIX GP37 recovery sources. This example creates a test pair
from one build with two different test tags. Use two actual approved HEX
files in place of the capacity fixture for a real pair.

```sh
set -eu
umask 077
lab=$(mktemp -d)
z=examples/zephyr_rak3401
hal=$(dirname "$ZEPHYR_BASE")/modules/hal
cmake -GNinja -S "$z/zdfu" -B "$lab/z" -DBOARD=mesh_rak3401/nrf52840 \
  -DZDFU_REPEATER=ON -DOTAFIX="$OTAFIX" \
  "-DZEPHYR_MODULES=$hal/cmsis_6;$hal/nordic"
cmake --build "$lab/z"
python3 -B "$z/packed/build.py" "$lab/z/zephyr" --repeater --cmsis "$CMSIS" --otafix "$OTAFIX"
id=0x5A340110
profile=RAK_3401_repeater_lora_ota_no_external_sensors
flags="-DMESH_NRF52_OPTIONAL_S140=1 -DMESH_NRF52_RESIDENT_UPDATE=1 -DMOTA_PREAPP_PAGES=37"
flags="$flags -DMOTA_TARGET_ID=$id -DMESH_GP37_BLE_RECOVERY=1 -DWITH_BLE_BRIDGE=1"
flags="$flags -DOTA_LOCAL_TARGET_ID=$id -DOTA_TARGET_NAME_TABLE=0 -DFLOOD_PACKET_FILTER_SLOTS=32"
env PLATFORMIO_BUILD_FLAGS="$flags -DMAX_RECENT_REPEATERS=256" pio run -e "$profile"
motatool keygen --out "$lab/bench.key"
python3 "$z/capacity_fixture.py" --app ".pio/build/$profile/firmware.hex" \
  --resident zephyr-ram --free-pages 4 --key "$lab/bench.key" --out "$lab/delta"
python3 "$z/package_resident.py" --board rak3401 \
  --app "$lab/delta/app1.hex" --app2 "$lab/delta/app2.hex" \
  --s140 "$OTAFIX/lib/softdevice/s140_nrf52_6.1.1/s140_nrf52_6.1.1_softdevice.hex" \
  --zephyr "$lab/z/zephyr/resident.bin" --key "$lab/bench.key" --out "$lab/pair"
make -C "$OTAFIX" BOARD=wiscore_rak3401_auto BUILD="$lab/loader" \
  MOTA_BOOTLOADER_TEST_BUILD=1 \
  MOTA_BOOTLOADER_VERSION_TEST_OVERRIDE=0x02041709 MOTA_RESIDENT_CONFIG="$lab/pair/resident.h" all
python3 "$z/zdfu/test_repeater.py" rak3401 "$lab/loader"/*_mbr.hex "$lab/pair"/app*-recovery.zip
(cd "$OTAFIX" && python3 test/resident_bridge_test.py --board rak3401 --pages 37 \
  --field --pack "$lab/pair" --delta "$lab/delta/forward.mota")
```

Use the [other board IDs and environments](S140_LOAN.md#build-the-matched-lab-set)
with the same recovery and bridge flags. The T096 build uses 16 filter
slots and 16 recent repeaters. GAT562 and Tower use 32 filter slots.
Keep the 4096-byte USB terminal buffer on all four boards. The CLI
needs 3072 free bytes before it will accept a command.
Keep the normal RAM checks enabled. These limits apply to the lab builds.

The Linux bench sender supports `secure_client.py send <zip> --repeater
--name MC-R-rak3401 --hw-version 0x5A340110 --address <MAC> --sha256 <raw-app-sha256>`.
Use the address advertised by the recovery service. To keep GATT caches
separate, Zephyr adds two to the low byte of the factory static address
with no carry. Confirm the address, board name and FE59 service together.

## Mercerwood tests on 2026-12-24

The RAK3401 and T096 ran paired OTAFIX 2.4.23-preview.9 lab loaders. A
MeshPocket sent Zephyr over LoRa. On both boards the enabled bridge paused.
The Linux Bluetooth sender broke the connection after the first 4 KiB,
reconnected, resumed at byte 4096 and installed the 696 KiB second app.
On RAK3401 a separate interruption left both app vectors erased. A
hardware reset entered BLE recovery automatically. The reset test used
SWD for observation and reset only. The T096 used USB and radio only.

| Board | Before | After BLE | S140 capacity | Zephyr capacity |
| --- | --- | --- | ---: | ---: |
| RAK3401 | CFD394A5D08A05B9 | 7828130A44E995F0 | 180 KiB | 276 KiB |
| T096 | BDD2D3B9BC76A39D | E44F15B9F01869A0 | 176 KiB | 272 KiB |
| MeshTower V2 SD | 450F3A9C72607B03 | 6F911D71811D7254 | 176 KiB | 272 KiB |

The RAK3401 and T096 requested S140 automatically when TempRadio reopened, installed
all 148 blocks and restored the bridge without another enable command.
The RAK3401 S140 flash readback matched the entire 151552-byte source.
Authenticated bridge probes succeeded in both directions before and after
the T096 recovery. The sender was BlueZ on Linux. This test did not check
an iPhone, a site at the edge of radio coverage or a physical power cut.

The MeshTower V2 SD also resumed BLE DFU at 4096 bytes and completed the
696 KiB transfer without SWD. Its first S140 return required a manual
LoRa pull and install. The USB-powered unit reported 0 percent battery
at about 2.95 V. Emergency sleep held TempRadio pending and paused the
bridge even with ordinary power saving off. Check `get power.emergency`
before diagnosing either transport. A temporary `set power.awake`
maintenance window on USB power allowed authenticated bridge probes in
both directions with the T096. The bridge did not need to be re-enabled.
No battery threshold was changed.
