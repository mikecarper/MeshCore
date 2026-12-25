# Packed Zephyr Bluetooth probe

For the GP37 app installer, see [temporary BLE recovery](../REPEATER_DFU.md).

This builds the Zephyr BLE probe as a resident for a matching, pinned
OTAFIX lab loader. It runs separately from the repeater. The control
characteristics report unsupported requests and the UART service echoes
bytes. This probe cannot install Bluetooth updates or run alongside the
application. Never flash the raw RAM image or use the resident as an
application, SoftDevice, UF2 or ordinary OTA payload.

## Reproduce

Use the [Zephyr environment](../README.md#reproduce) with Arm GNU 14.2.Rel1.
The unpacker separately uses Arm GNU 12.3.Rel1 on PATH with newlib-nano,
CMSIS Core headers from framework-cmsis 2.60300.0, pyelftools 0.33 and
Unicorn 2.1.4. Set OTAFIX to the Adafruit_nRF52_Bootloader_OTAFIX checkout
with its nrfx submodule initialized. The unpacker sources and packer match
`2c69fcc3f418d776adc62546f813f1dd556785ef`. Use the nRF52 Upkr build
specified in its tools/requirements-packed.txt. Set CMSIS to the directory
containing core_cm4.h.

Run from examples/zephyr_rak3401 with ZEPHYR_BASE pointing at Zephyr v4.3.0.

```sh
set -eu
out=$(mktemp -d)
hal=$(dirname "$ZEPHYR_BASE")/modules/hal
for board in rak3401 t096 gat562_30s tower_v2; do
  dir="$out/$board"
  cmake -GNinja -S . -B "$dir" -DBOARD="mesh_$board/nrf52840" \
    -DPROBE=recovery -DBENCH=mbr -DEXTRA_DTC_OVERLAY_FILE=packed/ram.overlay \
    "-DEXTRA_CONF_FILE=lto.conf;compact.conf;packed/ram.conf" \
    "-DZEPHYR_MODULES=$hal/cmsis_6;$hal/nordic"
  cmake --build "$dir"
  python3 -B packed/build.py "$dir/zephyr" --otafix "$OTAFIX" --cmsis "$CMSIS"
done
```

The script checks the RAM layout, builds the flash stub and emulates the
actual Cortex-M instructions through the first branch into Zephyr. It
compares every unpacked byte, checks the stack pointer, interrupt mask,
vector table and return flag, then tests a bad CRC for a reset. The output
is `$dir/zephyr/resident.bin`. Only the exact hashes in
[package_resident.py](../package_resident.py) qualify for packaging.

| Board | RAM image bytes | Packed stream with header | Resident bytes with stub | Bytes left in 13 pages |
| --- | ---: | ---: | ---: | ---: |
| RAK3401 | 81,596 | 52,239 | 53,204 | 44 |
| Heltec T096 | 81,628 | 52,246 | 53,212 | 36 |

## Execution contract

The resident occupies flash [0x1000, 0xE000), leaving 24 pages (96 KiB)
up to the application at 0x26000. The loader checks the entire pinned
resident before handoff. The CRC checks expansion integrity only. The
loader must disable and clear peripheral IRQs and use the initial stack
pointer at 0x20018000 before calling the entry point. The stub expands
into [0x20020000, 0x20040000), overlapping the loader stack and the
retained OTA arena. Enter only on a dedicated reset without a pending
update. Zephyr uses executable SRAM with the MPU and stack guard enabled.

The BLE verifier uses layout `ram`. A 75 second timer requests a software
reset with GPREGRET 0x6D to return to the repeater. The watchdog is an
independent fallback. Keep wired recovery available throughout the test.

The build uses OTAFIX's packer, CRC, Thumb filter, watchdog and Upkr decoder
directly from the loader checkout. Include its MIT LICENSE with any copy
of the resulting image. Its decoder is based on exoticorn/upkr (Unlicense).

## Twelve-page size experiment

For a size measurement, append `;packed/size12.conf` to the list in
`EXTRA_CONF_FILE` above and use a fresh build directory. This retains the
247-byte ATT MTU and 251-byte data length. It limits the link to the 1M
PHY, disables automatic local connection parameter requests and removes
unused vendor diagnostics and dynamic connection callbacks. It also uses
32-bit timeouts, a smaller formatter, size-oriented compiler flags and no
timeslicing. The probe runs for 75 seconds and uses static callbacks.

| Model | Packed bytes including stub | Spare bytes in 12 pages |
| --- | ---: | ---: |
| RAK3401 | 48,952 | 200 |
| T096 | 48,972 | 180 |
| GAT562 30S | 48,916 | 236 |
| MeshTower V2 SD | 48,968 | 184 |

All four images passed the Cortex-M unpacker and corrupt-stream reset
checks. This experiment has no physical BLE qualification. The signed
SD03 profile continues to verify the original 13-page image. Reclaiming
the extra 4 KiB requires matching changes to the package, loader, receiver
and sender layout. Do not use a size experiment image as a stack update.
Keep the applicable Zephyr, Nordic, CMSIS and toolchain notices with it.
