# Build a matched Zephyr recovery set

For repeatable signed app and bootloader upgrades, see the
[MCZDFU02 profile](README-signed.md). The instructions below describe
the original MCZDFU01 experiment with exact image pins.

This is a local bench build for the RAK3401 and Heltec T096. Use a
recoverable, USB-accessible test board. The script never contacts a board,
downloads dependencies or publishes packages. Keep each set together.
Its digests bind a specific receiver, application and bootloader chain.
Changing even one of these binaries requires a new set.

## Prerequisites

- Use the [native Companion build environment](../native/README.md#build-and-package)
  with Zephyr 4.3.0, its pinned HAL and crypto modules, the Adafruit nRF52
  framework, cached application libraries, CMake, Ninja and Arm GNU 14.2.
- Use the matching `Adafruit_nRF52_Bootloader_OTAFIX` experiment checkout
  with its submodules, `src/ota_zdfu.inc`, S140 6.1.1, GNU Make and the
  [nRF52 Upkr packer](../packed/README.md#reproduce) on PATH. The default
  checkout is a sibling of MeshCore. Override it with `--otafix`.
- Run Python with Zephyr build requirements, IntelHex, pyelftools and
  adafruit-nrfutil installed. The loader uses that same interpreter.
  Use `--nrfutil` to point to the executable if necessary.

## Build

Run from this directory with `ZEPHYR_BASE` pointing to the Zephyr source
directory next to `modules/`. Set `GNUARMEMB_TOOLCHAIN_PATH` to the Arm GNU
root containing `bin/`. Choose a new output directory without spaces.

```sh
set -eu
board=rak3401   # or t096
root=$(mktemp -d)
out="$root/$board"
python3 -B build_set.py build "$board" "$out" \
  --zephyr-base "$ZEPHYR_BASE" --gnuarmemb "$GNUARMEMB_TOOLCHAIN_PATH"
python3 -B build_set.py verify "$board" "$out"
```

Use `--ada-root` and `--deps` for alternate framework and library
locations, or `--app /path/to/zephyr.bin` to supply an existing persistent
native Companion with support for this receiver. The build rejects trial
images, a different board model and applications outside
`[0x26000, 0xc8000)`. The next 40 KiB holds bootloader staging, followed
by Bluetooth NVS and the existing Companion filesystems.

The script generates the S140 return image from the checked stock HEX
and pins both application-slot images into the receiver. It builds the
receiver with CMake, pads it to a 4 KiB boundary and creates the Legacy
installer. The loader build runs twice, first for 2.4.23-preview.4 and
then for preview.3 with preview.4's exact digest. Both builds use their
own Make output directories. These version numbers identify local
experimental builds only.

## Output and verification

Keep the top-level binaries, the two loader builds and the `kit/`
directory together for offline verification. The tool checks the loader
manifests, versions, board IDs, CRCs, receiver page count, application
and recovery digests, Legacy init packets and Secure DFU metadata.
It also matches all five ZIP payloads byte for byte against the local
binaries. The `verify` subcommand uses Python's standard library and the
local scripts. It only reads the set. Check the source provenance and
physical device identity separately.

| ZIP suffix in `kit/` | Format | Contents |
| --- | --- | --- |
| `-l3.zip` | Legacy DFU | Initial 40 KiB experimental loader |
| `-inst.zip` | Legacy DFU | Application-slot bridge containing the Zephyr receiver |
| `-app.zip` | Secure DFU | Pinned persistent native Companion |
| `-04.zip` | Secure DFU | Sole approved successor for the initial loader |
| `-restore.zip` | Secure DFU | S140 6.1.1 return bridge |

The return bridge replaces the application while restoring S140.
Keep the ordinary board-specific application ZIP available separately.
The files ending in `.sha` cover the ZIP archives. The `.raw` files
hold image digests for the [Secure DFU client](README-client.md).
Raw receiver code and the combined MBR HEX files are build inputs and
diagnostics. They are unsuitable for application DFU.

The first two verified sets each used 21 of 37 low pages for the
receiver, leaving 64 KiB outside it. The result is calculated for each
build. This Companion profile does not allocate those pages to LoRa OTA.
