# S140 replacement and LoRa OTA staging on nRF52840

The [current two-way LoRa trial](RESIDENT.md) uses **96 KiB** below
the app. Earlier layouts on this page had different staging limits.

The lab images use Zephyr's Bluetooth host and split software controller.
No LoRa amplifier is enabled. The BLE services test handle compatibility and
two-way data. Legacy and secure DFU control points explicitly report
unsupported. No Bluetooth packet can install firmware through these probes.

## Layouts tested at Mercerwood

| Profile | App vector | S140 | RAK3401 | T096 |
| --- | --- | --- | --- | --- |
| app | 0x26000 | Retained for the original loader | Passed | Passed |
| mbr | 0x1000 | Removed | Passed | Build only |
| storage | 0x26000 | Removed, split loader | Passed | Build only |
| split | 0x26000 | Removed, split loader | Passed after delta | Not run |
| GP24 | 0x26000 | Swapped over LoRa | Passed both ways | Built, served packages only |

Each hardware pass checked the board identity, interrupt vector base,
advertisement, GATT handles, revision and unsupported DFU responses.
Two connections each echoed 4,361 bytes including 244-byte frames. The
RAK3401 also passed independent SWD readback of the entire former S140
region. The T096 used its installed OTAFIX 2.4.19 and USB recovery. The
RAK3401 used OTAFIX 2.4.21 for the first two tests and an experimental
loader for the split tests. Both original firmwares were restored.
RAK3401 flash and UICR matched their backups byte for byte. The T096
retained its identity, radio settings, bootloader, contacts and 40 channels.

## Original split layout (historical 11-page trial)

| Range, end exclusive | Size | Owner |
| --- | --- | --- |
| 0x00000..0x01000 | 4 KiB | Nordic MBR |
| 0x01000..0x1B000 | 104 KiB | Reserved resident code, never staging |
| 0x1B000..0x26000 | 44 KiB | Eleven dedicated staging pages |
| 0x26000..0xED000 | 796 KiB | App, rewrite workspace and staging prefix |
| 0xED000..0xF4000 | 28 KiB | InternalFS |
| 0xF4000..0xFE000 | 40 KiB | Experimental OTAFIX |
| 0xFE000..0x100000 | 8 KiB | MBR parameters and activation record |

The split loader dispatches directly to 0x26000. The bench kept the
105,172-byte mbr image below 0x1B000 to check that a resident image is
preserved. It is not a recovery service or a shared Bluetooth ABI. The
running app contains its own controller. A production port must account
for its full code size.

That trial used MOTA_PREAPP_PAGES=11. The receiver required the
expanded internal layout, a matching MOTARAMA record with MOTAFS01 followed
immediately by MOTAGP11, and no S140 magic or v6/v7 size word. Erased
bytes alone never imply ownership. The writer checks each span, the
loader and the running vector base, and verifies each rewritten page.
A subsequent transfer can reuse dirty scratch pages after an interruption.

Application deltas first use the normal flash prefix and 64 KiB retained
RAM. Overflow uses the two 4 KiB rewrite pages, then the dedicated pages
in ascending order. The existing reservation of free settings pages is
last and starts only on a write that needs it. The 72-byte handoff
stores the exact dedicated page count in byte 15 and the existing
InternalFS mask in byte 14. The loader checks the page count, geometry
and normalized container hash before changing application flash.

The historical trial reported `preapp=45056`. The current
[LoRa runner](../../tools/lora_ota/README.md) and motatool use the
GP24 layout for this extension. These packages are layout-specific.

## Physical delta test on the original eleven pages

A temporary bench key signed an in-place format-2 update between runnable
Zephyr images padded to exercise the flash limit. The host ran the real
MeshCore flash store on mapped memory with the loader capability bytes,
verified the signature against the dedicated test key and verified the
stream and SHA-256. SWD supplied the resulting staged bytes and handoff to
the RAK3401. The physical loader applied the patch after a software reset.
The test did not send LoRa packets.

| Part | Bytes |
| --- | ---: |
| Staged flash starting at 0xD9000 | 81,920 |
| Retained RAM | 65,536 |
| Rewrite pages | 8,192 |
| Eleven pages below the app | 43,052 |
| InternalFS | 0 |
| Total | 198,700 |

The loader reported success (0xB8). The 524,288-byte base became a
729,344-byte image. Readback matched the expected SHA-256, EndF and
activation CRC. The MBR, reserved code, dedicated pages, settings,
loader, MBR parameters and UICR were unchanged by apply. The hardware
storage probe independently wrote and verified all 45,056 bytes,
including five-byte rewrites at each page end.

## Reproduce the builds

Use the [Zephyr environment](README.md#reproduce). Select one of the
profiles above and a fresh build directory. Only storage and split require
BENCH_UID, the board's 16-digit hex USB serial. The sample below builds
the app profile and does not program a device.

```sh
board=rak3401  # or t096
profile=app
out=$(mktemp -d)
hal="$ZEPHYR_BASE/../modules/hal"
cmake -GNinja -S . -B "$out" -DBOARD="mesh_$board/nrf52840" \
  -DPROBE=recovery -DBENCH="$profile" -DBENCH_UID="$BENCH_UID" \
  -DZEPHYR_MODULES="$hal/cmsis_6;$hal/nordic"
cmake --build "$out"
```

Use only a spare with a checked recovery path. The mbr and split layouts
need SWD and a full backup. Never install them using an ordinary app ZIP,
UF2 or LoRa delta. See the bootloader repository's test/README.md for the
dedicated split build. The current storage profile rewrites 16 pages on
each boot. The split profile only reads the loader marker. Neither offers
BLE recovery. Returning to existing S140-based firmware requires restoring
the correct stack and original layout.

Start the BLE check after boot using Bleak 3.0.2 on Linux. The layout
argument is app, mbr, gap (storage) or run (split).

```sh
python3 verify_hardware.py "$board" app "$BENCH_UID"
```

The probe requests USB recovery after 75 seconds and also arms a watchdog.
A watchdog inherited from a prior application can cause an earlier restart.
A watchdog reset alone did not reliably return to USB in testing. The
regular exit uses a timed system reset. Keep SWD available for recovery.

## Earlier two-way resident trial before compression

The compact profile uses an 84 KiB resident and 64 KiB of staging. The
dedicated OTAFIX bridge checks two signed packages and the exact repeater
app before moving a resident. The receiver stages the entire source in
normal OTA flash. A restart during copying uses the same verified bytes.
The loader never writes the MBR. See the bridge test in the OTAFIX tree.

On Mercerwood the RAK3401 received all 84 Zephyr blocks over LoRa from a
T096 Companion. The running 634044-byte repeater and bootloader matched
their originals after activation. The new stack freed 16 pages, with
one extra app page compared to the 629872-byte baseline. The Bluetooth
probe successfully reconnected and returned to MeshCore. The same
Companion then sent all 148 S140 blocks back over LoRa. SWD confirmed
the original S140 contents and unchanged application.

This is an SWD-provisioned experiment, with no field migration from a
stock loader. The Zephyr service is separate from the repeater. BLE
firmware installation is not supported while running this probe.
