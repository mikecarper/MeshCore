# RAK3401 and T096 Zephyr Bluetooth experiments

See [Mercerwood results and wired tests](HARDWARE.md) for the two native
board definitions, S140-free boot and 44 KiB of extra LoRa OTA staging.
The [storage inventory](STORAGE.md) identifies other boards to consider.

**The default size probes are for building and emulation only.** They
omit the application and OTAFIX update engine and only produce ELFs.
The explicit BENCH profiles are lab firmware. They do not run a MeshCore
repeater or Companion.

## Stock recovery requirements

On OTAFIX 2.4.22 the Unified repeater
already reboots into the bootloader for `start ota`, `start ota legacy` and
`start ota secure` (see [CommonCLI](../../src/helpers/CommonCLI.cpp) and
[NRF52Board](../../src/helpers/NRF52Board.cpp)). The separate
[buttonless service](../../src/helpers/nrf52/DfuService.h) supports the
in-app fallback. Preserving that fallback requires an explicit design for
sharing the stack or moving that behavior into recovery. BLE bridge and
paired Companion builds have additional requirements.

The application alone cannot reclaim any of S140's 37 pages. OTAFIX uses
S140 during recovery. The current [migration checks](../../src/helpers/ota/BootloaderMigrationPolicy.h)
and [LoRa OTA layout](../../src/helpers/ota/OtaFlashLayout_nrf52.h) assume
S140 application addresses. An ordinary delta or application UF2 cannot
install a new layout. Keep these checks in place.

## Link-only scope

- `kernel` links a minimal Zephyr kernel with no Bluetooth.
- `buttonless` adds a single unpaired peripheral with a 23-byte ATT MTU.
  It advertises the probe name and legacy UUID, checks notification subscription
  and counts valid requests in RAM. It never jumps to the bootloader.
- `recovery` models OTAFIX's dual legacy and secure GATT services, device
  information, a 247-byte ATT MTU and 244-byte packet capacity. It discards
  packets and replies to control requests with "unsupported". No image data
  is saved. The registration order reproduces the OTAFIX user handles for
  legacy DFU (0x000E), manufacturer/model/firmware (0x0018/1A/1C) and secure
  DFU (0x001D). Zephyr's default static service ordering moved these handles.

Both BLE probes use Zephyr's host and split software controller with its
Nordic radio driver. Only the CMSIS 6 and Nordic HAL modules are included.
The RAK4631 board definition supplies the same nRF52840. The overlay disables
the RAK4631 radio bus and other unused peripherals. It preserves the S140 v6
application range [0x26000, 0xED000) and uses RAM [0x20008000, 0x20030000),
excluding the low handoff records and the upper 64 KiB retained OTA arena.
This is a link layout only. The probe has no provision for taking over
interrupts from the installed loader.

## Reproduce

Use upstream Zephyr v4.3.0 (`3568e1b6d5cd`) with `cmsis_6` and `hal_nordic`
at the revisions in its west.yml. Set ZEPHYR_BASE to the zephyr directory
beside modules/hal. The measurements used Arm GNU 14.2.Rel1 with
ZEPHYR_TOOLCHAIN_VARIANT=gnuarmemb and GNUARMEMB_TOOLCHAIN_PATH set to
the toolchain root. Use a configured Zephyr Python environment, CMake,
Ninja and dtc. The checks require pyelftools and the emulation uses Unicorn
2.1.4. No PlatformIO process, board or network is needed for the build.

Run from this directory with a dedicated output directory outside the source tree.

```sh
out=$(mktemp -d)
CMAKE_BUILD_PARALLEL_LEVEL=6 python3 measure.py "$out" --build
python3 verify_callbacks.py "$out"
```

Omit `--build` to reread the eight ELFs. The checker validates the
controller, service symbols, buffer settings and load addresses. Flash spans
include initialized RAM data and alignment gaps. RAM is static allocation,
including stacks. There is no runtime high-water measurement. The emulator
runs the non-LTO ARM binaries, including the Zephyr GATT registration code,
with hooks for scheduling locks, Bluetooth enable, advertising, subscription
state and notification delivery. It checks handles, advertisements, revision
reads, malformed writes, disabled notifications and unsupported responses.

## Results

The default uses size optimization. LTO adds link-time optimization and
locally declared interrupt tables. Compact adds the BLE-only changes in
[compact.conf](compact.conf), retaining assertions while dropping verbose
assertion text and optional multiple-value reads.

| Profile | Flash bytes | 4 KiB pages | Static RAM bytes | Flash above kernel |
| --- | ---: | ---: | ---: | ---: |
| Kernel | 15,504 | 4 | 4,800 | 0 |
| Buttonless | 96,428 | 24 | 19,200 | 80,924 |
| Recovery | 100,104 | 25 | 26,060 | 84,600 |
| Kernel LTO | 13,680 | 4 | 4,800 | 0 |
| Buttonless LTO | 79,780 | 20 | 19,136 | 66,100 |
| Recovery LTO | 82,816 | 21 | 25,996 | 69,136 |
| Buttonless compact | 78,292 | 20 | 19,136 | 64,612 |
| Recovery compact | 81,328 | 20 | 25,996 | 67,648 |

In one additional recovery build, setting `CONFIG_BOOT_BANNER=n`,
`CONFIG_PRINTK=n` and `CONFIG_CBPRINTF_NANO=y` on top of compact cut flash
to 78,792 bytes. It still requires 20 pages. The regular comparison keeps
the same formatting support for every profile.

LTO builds get a GNU ld warning about an RWX load segment. The ELF contains
a writable, executable vector section (`rom_start`) in flash. The checks
confirm its address, but do not establish target protection or interrupt
behavior. Resolve this before using these builds on hardware.

The compact recovery probe leaves 17 pages (68 KiB) in a hypothetical
37-page S140 budget. This is a comparison of allocations. No free space
has been demonstrated on an installed repeater. Two independent compact
images would take 40 pages before accounting for code removed from the
existing images. Comparing flash above the kernel helps estimate the
incremental cost inside an existing Zephyr application. Porting the current
Arduino/FreeRTOS repeater changes that baseline.

## What remains for a field repeater

1. Size an independent recovery image including the real protocol engines,
   image validation, flash writes, USB UF2 and LoRa delta apply. OTAFIX 2.4.22
   already packs code into a 40 KiB bootloader allocation with a 64 KiB
   execution area in RAM. The full compact probe alone exceeds that RAM area.
   Account for any code that must remain executable during an interrupted
   application update.
2. Complete the board port, including power management, USB and flash
   events, LoRa radio operation and the RAK3401 SPI layout.
   Compare the complete packaged repeater to the current 34 whole staging
   pages (136 KiB) for Unified Full at MeshCore f7c64ee86. Preserve the
   settings pages and 64 KiB OTA arena.
3. Before considering migration, test cold boot, reconnect, cached handles,
   resets during transfer, signed and legacy updates, USB recovery with a
   missing application, LoRa delta updates and settings retention on a spare
   board. These single-advertisement probes omit reconnection, advertising
   interval changes, handoff and all transport throughput tests.
