# Swapping S140 and a packed Zephyr probe over LoRa

For temporary use of the whole S140 region without a Zephyr probe, see
[the separate GP37 layout](S140_LOAN.md). The loaders are incompatible.

This is a lab experiment for nRF52840 RAK3401 and Heltec T096
repeaters with internal OTA storage. One MeshCore binary runs with either
Nordic S140 6.1.1 or a packed Zephyr BLE probe below it. The application
stays unchanged during a resident swap. Keep a full flash and UICR backup and
an attached SWD probe. Initial provisioning requires a paired experimental
OTAFIX build. Stock OTAFIX 2.4.22 alone cannot perform this operation.

Zephyr runs on its own during a probe reset. It provides GATT and UART
echo tests. Both DFU protocols return unsupported. The repeater uses
its existing LoRa code on both layouts. There is no Zephyr Companion
transport or field migration from stock firmware in this experiment.

## Flash budget

The [release build](../../build_legacy.sh) and [artifact check](../../scripts/check_nrf52_uf2.py)
enforce the permanent end address 0xD4000 for nRF52840 OTA repeaters
using internal storage, including boards with an internal fallback.
Only verified temporary [installer tails](../../docs/nrf52_embedded_bootloader.md)
may extend beyond it. GP24 uses that same end address for both images
and requires an expanded staging ceiling and no internal ExtraFS.

| Range, end exclusive | KiB | Use |
| --- | ---: | --- |
| 0x00000..0x01000 | 4 | Nordic MBR, preserved |
| 0x01000..0x0E000 | 52 | Packed Zephyr or first 13 pages of S140 |
| 0x0E000..0x26000 | 96 | Delta staging with Zephyr, otherwise S140 |
| 0x26000..0xD4000 | 696 | MeshCore including layout and EndF |
| 0xD4000..0xED000 | 100 | OTA staging and in-place workspace |
| 0xED000..0xF4000 | 28 | InternalFS |
| 0xF4000..0xFE000 | 40 | Paired OTAFIX |
| 0xFE000..0x100000 | 8 | MBR parameters and activation record |

For equal-sized 696 KiB source and destination applications, the
[hybrid planner](../../src/helpers/ota/OtaFlashLayout_nrf52.h) can
use 92 KiB as a flash prefix, 64 KiB of retained SRAM and the two
4 KiB rewrite pages. The loader saves those two pages in RAM before
applying a patch. They are already included in the 100 KiB above.

| Maximum staged delta including container overhead | S140 | Zephyr |
| --- | ---: | ---: |
| Flash outside settings | 100 KiB | 196 KiB |
| With retained SRAM | 164 KiB | 260 KiB |
| Also using three spare settings pages | 176 KiB | 272 KiB |
| With four spare settings pages | 180 KiB | 276 KiB |

Read `ota self` for a same-size estimate such as `est:180K`. Check
`ota ram` on the running device. For example, `spill=20480` includes
the 8 KiB of rewrite pages and 12 KiB of spare settings pages.
`preapp=98304` adds 24 pages and is only available with the paired
loader and Zephyr. The store reserves settings only on a write beyond
the preceding regions. Free pages can change. Target growth, the patch
workspace and package metadata affect what actually fits. See the
[LoRa runner](../../tools/lora_ota/README.md#companion-runner-capability-checks).

## Building a pair

Use the GP24 OTAFIX source (`bf23968`) and the [shared motatool revision from main](../../docs/lora_ota_automation.md).

1. Build the [packed probe](packed/README.md) for the chosen board.
2. Build the repeater from the MeshCore root. Run PlatformIO for only
   one environment at a time. The following example is for the RAK3401.

```sh
export PLATFORMIO_BUILD_FLAGS="-DMESH_NRF52_OPTIONAL_S140=1 -DMESH_NRF52_RESIDENT_UPDATE=1 -DMOTA_PREAPP_PAGES=24 -DMOTA_TARGET_ID=0x5A340100"
pio run -e RAK_3401_repeater_lora_ota_no_external_sensors
```

For the T096 use `Heltec_t096_repeater_lora_ota_no_external_sensors`,
replace the target ID with `0x5A009600` and add
`-DOTA_LOCAL_TARGET_ID=0x5A009600 -DOTA_TARGET_NAME_TABLE=0 -DFLOOD_PACKET_FILTER_SLOTS=32`.

3. Use a temporary lab key outside the checkout. Set `APP_HEX` to the
   generated application-only firmware.hex, `RESIDENT_BIN` to resident.bin
   and `OTAFIX` to the matching experimental loader checkout. Use a fresh
   output directory. Retain the printed MID and normalized SHA-256 for
   each direction.

```sh
umask 077
lab=$(mktemp -d)
motatool keygen --out "$lab/bench.key"
python3 examples/zephyr_rak3401/package_resident.py --board rak3401 \
  --s140 "$OTAFIX/lib/softdevice/s140_nrf52_6.1.1/s140_nrf52_6.1.1_softdevice.hex" \
  --zephyr "$RESIDENT_BIN" --app "$APP_HEX" --key "$lab/bench.key" --out "$lab/pair"
(cd "$OTAFIX" && python3 test/resident_bridge_test.py --board rak3401 --pack "$lab/pair")
```

   To test an application update between resident swaps, also pass
   `--app2 "$SECOND_APP_HEX"` to the packager before building the loader.
   Use a different application for the same board and layout. Keep both
   complete images for generating signed application deltas.

4. Follow the two-way migration section of OTAFIX's test/README.md
   with `BOARD=wiscore_rak3401` or `BOARD=heltec_t096`,
   `MOTA_PREAPP_PAGES=24` and `MOTA_RESIDENT_CONFIG=$lab/pair/resident.h`.
   Provision the matched loader, application and valid activation record
   via SWD on a backed-up board with the approved S140. Preserve the MBR,
   UICR, settings and MBR parameters. The receiver must trust the lab
   public key. Keep the private key off the radio and seeder.

## Transfer and recovery

Serve the two signed .mota files for one board from a separate Companion.
Use the paired repeater's admin CLI. Supply the MID and digest for the
destination from the packager report.

```text
ota resident
ota ram
ota resident pull <MID8>
ota status
ota resident install <normalized_sha256>
```

Wait for a complete download before requesting installation. Recheck
`ota resident`, `ota status` and `ota ram` after reboot. `blrc:B8`
indicates success. With Zephyr present, `ota resident probe` starts
a separate 75-second Bluetooth test. Run `verify_hardware.py` with
the board, layout `ram` and the USB serial. Let the radio return to
MeshCore before starting the reverse transfer.

The Zephyr package takes 53,666 bytes. The S140 package takes 152,354.
Both use 14 upper flash pages starting at 0xDF000. During the S140
return, its final 24 pages go directly into their final addresses below
the app. The header, first 13 payload pages and trailer stay above it.
The loader validates both pieces in wire order before copying. Neither
direction needs retained SRAM or settings pages to survive activation.

Repeat a pull interrupted before approval. A cancellation clears the
stored header and approval. After the loader commits its activation
record, a restart rechecks the source and resumes the copy. The journal
holds 32 transitions. Corrupt source data may require SWD recovery.
The paired loader pins one or two complete applications including EndF.
Use `ota pull <MID8> flash` and `ota installhash <normalized_sha256>`
for a signed application delta between those images. Confirm the new
base hash in `ota self` before continuing. Both images can run with
either resident. A third application requires a new paired loader.

## Test at the maximum size

Use [capacity_fixture.py](capacity_fixture.py) only on the bench. It pads
two application images to 696 KiB with different four-byte test tags,
preserves the layout, updates EndF and changes how many bytes of the
detools CRLE stream are literal to reach the exact container size.
This deliberately inflates the patch. It does not measure normal delta
sizes or change the production generator. The tool checks signatures
and reconstruction offline. It needs detools 0.53.0 in addition to the
packager dependencies.

For example, with four spare settings pages use the same temporary key
as the resident packager. Pass the resulting app1.hex and app2.hex to
the packager before building the paired loader. Use a fresh directory
for each run.

```sh
for mode in s140 zephyr; do
  python3 examples/zephyr_rak3401/capacity_fixture.py --app "$APP_HEX" \
    --resident "$mode" --free-pages 4 --key "$lab/bench.key" --out "$lab/$mode"
done
```

Use `(spill - 8192) / 4096` from the live `ota ram` response for the number
of spare settings pages. Confirm the requested resident and capacity
before each transfer. If the free count changes, regenerate the package
for the new count with the same application input and key. Each .args
file lists the MID, block count, normalized digest and expected target
hash. Serve only the intended .mota for each step. Ordinary Heltec T096
internal repeater HEX files can also exercise the S140 case with a
compatible settings-spill loader.

## Mercerwood results

A T096 Companion served 52 Zephyr blocks and 148 Nordic blocks to the
RAK3401 over LoRa. SWD verified the 96 KiB erased gap, original S140 on
return, unchanged app and EndF, loader, MBR, MBR parameters, active bank
and UICR. Two BLE connections echoed 40 frames totaling 8,722 bytes.
The T096 GP24 receiver build passed host checks. Its S140 removal still
requires a separate physical test with SWD attached.

The unpadded RAK3401 lab application occupies 634,360 bytes, or 620 KiB
after page rounding. The comparable baseline used 629,872 bytes, or
616 KiB. The net flash gain for this build is 92 KiB. With the same
size target and the observed three spare settings pages, the estimated
package ceiling is 348 KiB with Zephyr. The host store tests covered the
696 KiB boundary with zero, three, four and six spare settings pages on
both profiles. Each case rejected an additional byte.

On a second RAK3401 run with four spare pages, both images were padded to
exactly 712,704 bytes. The radio applied a signed 184,320-byte container
over LoRa with S140, switched to Zephyr over LoRa and applied a signed
282,624-byte reverse delta. Both reported the expected EndF hash and
`blrc:B8`. The final 148-block S140 transfer also succeeded over LoRa.
An independent SWD read verified the original S140 bytes, application
through EndF, active bank size and CRC, loader, MBR, parameters and UICR.
The estimate fell from 276 KiB to 180 KiB as soon as S140 returned.

With the RAK3401 serving and the T096 receiving, the T096 ran an ordinary
696 KiB test repeater with S140 and OTAFIX 2.4.19. Two spare settings
pages gave `spill=16384` and `est:172K`. All 172 blocks of the signed
176,128-byte delta arrived over LoRa. After reboot the expected EndF
hash and `blrc:B8` confirmed installation. On both boards the browser
accepted the exact container and rejected one extra byte using the
captured radio replies. The Python planner matched each limit and the
Rust tool independently verified the signatures.

```sh
python3 -m pytest -q test/test_ota_store_flash_nrf52_hybrid.py \
  test/test_nrf52_uf2_slot.py examples/zephyr_rak3401/test_package_resident.py \
  examples/zephyr_rak3401/test_capacity_fixture.py
python3 -m unittest -v test.test_nrf52_optional_s140
```

The second command needs Unicorn, pyelftools and the nRF52 toolchain.
