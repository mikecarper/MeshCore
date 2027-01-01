<!-- meshcore-hosted-doc-link:start -->
<p class="meshcore-hosted-doc-link"><a href="https://mikecarper.github.io/MeshCore/test-results/sd06_standard_roles/">View this page on MeshCore Docs</a>.</p>
<!-- meshcore-hosted-doc-link:end -->

# S140 recovery on standard internal OTA targets

These are development builds and host tests. The published OTAFIX 2.4.25
images are unchanged. Standard roles need a loader advertising `MOTARL01`
and an application containing the matching board and application IDs.

## Initial coverage

| Check | Result |
| --- | --- |
| OTAFIX CMake builds and `sd06_matrix_test.py` | 26 of 26 loader profiles passed the binary checks, including compatibility checks against 23 prior images |
| MeshCore build selector | 80 standard targets mapped to 18 board profiles, including hardware variants |
| OTAFIX `sd06_removal_test.py` | Signed and unsigned simulated updates for 80 standard IDs and 26 dedicated IDs, 212 cases in total |
| MeshCore `test_ota_store_flash_nrf52_hybrid.py` | 52 return tests using the compiled loader records, two per board |
| OTAFIX `sd06_removal_test.py --compress` | 38 signed and unsigned cases across the three new Heltec profiles. Each exercised 85 compression and 124 restore interruptions |
| OTAFIX `upkr_delta_test.py` | Compression and restore interruption tests passed for S140 6.1.1 and 7.3.0 |

The host tests exercise the board and application checks, refusal of a
loan on an incompatible loader, and rejection of mismatched recovery
records. They use simulated flash. The application IDs in the host tests
do not imply a successful firmware build for every sensor configuration.

## Firmware samples

Full and Reduced LoRa OTA application builds passed the build checks for
the following standard targets with the Cascade profile and fixed USA radio
preset. Each package was checked for the permanent application hash, role
record, recovery markers, layout and flash reserve.

| Board | Applications |
| --- | --- |
| RAK3401 | Standard and Unified repeaters, room server, sensor |
| RAK4631 | Standard and Unified repeaters, regular and Ethernet room servers |
| Heltec T114 | Repeater |
| Heltec Mesh Solar | Repeater, room server |
| Heltec MeshPocket V2 | Repeater, room server |
| Heltec RadioCore RC52 | Repeater and room server, with and without display |
| SenseCAP T1000-E | Repeater |
| MinewSemi ME25LS01 | Room server |

## Heltec recovery tests

Mesh Solar, MeshPocket V2 and RC52 use S140 6.1.1. The 19 test identities
cover three recovery boards and 16 ordinary application IDs, including
direct builds, release aliases and both RC52 display configurations.
A valid removal-capable application can accept a return file when neither
compressed copy survives. The loader keeps Bluetooth off in that state.
With a damaged application the loader enters recovery.

The loader simulator also ran the sixteen compiled Heltec applications
from the Full and Reduced ZIPs. Each accepted compression, local restore,
full removal and a page-by-page S140 return. The application was unchanged
after recovery. The largest was the RC52 Full repeater with display at
691,284 bytes, leaving 21,420 bytes within the 696 KiB application limit.

To check an actual application alongside the simulated transfers, extract
the application BIN from the Nordic application ZIP. Run this in the
OTAFIX checkout, adjusting the loader directory and board. Repeat
`--application` to check additional Full and Reduced images on that board.

```sh
python3 test/sd06_removal_test.py --meshcore ../MeshCore --cmake /path/to/loader-builds \
  --board heltec_mesh_solar --application /path/to/firmware.bin
```

## WM1110 and automatic MeshTower V2 storage

The updated matrix checked 27 compiled loader profiles against the previous
bundle. That run mapped 85 standard targets to 19 board profiles.
All 54 simulated S140 return checks passed. The two boards below also
passed signed and unsigned compression and removal tests with simulated
interruptions. The binary tests used these final application sizes including
the EndF trailer.

| Role | OTA ID | Full bytes | Reduced bytes | S140 |
| --- | --- | ---: | ---: | --- |
| WM1110 repeater | `4676AB14` | 643020 | 607884 | 7.3.0 |
| WM1110 room server | `090E029E` | 577860 | 540572 | 7.3.0 |
| MeshTower V2 SD repeater | `0A9DBBF0` | 703544 | 697912 | 6.1.1 |

All six passed the flash and RAM checks and simulated compression,
removal and return. The four WM1110 SWD files matched the corresponding
application ZIPs and loader bytes. The loader's settings guard and Nordic
CRC routine validated all four initial app records. The Tower selector
test exercised working, missing and unmountable cards, an insertion before
starting a loan, and recovery with a newly inserted card. These tests
use simulated storage. SWD programming, UART, BLE DFU, card detection and
radio transfers still need checks on physical boards.

## Standard Full and Reduced release selection

The release selector and firmware picker exclude the three dedicated SD06
lab repeaters (RAK4631, T-Echo Lite and PCA10056). No dedicated application
was released. Each standard role keeps its existing target ID.

The configuration audit covered 204 nRF52 selections. It checked both
sensor profiles for each of the 148 infrastructure targets and the 56
Companion profiles, 352 configurations in all.

| Selected storage | Standard targets | S140 compression and removal |
| --- | ---: | --- |
| Internal | 60 | Yes |
| Tracker LittleFS with internal fallback | 6 | Internal only |
| RAK NOR or SD with internal fallback | 6 | Internal only |
| MeshTower V2 SD with internal fallback | 2 | Internal only |
| External QSPI | 72 | No |
| ThinkNode M4 internal, compile-only loader | 2 | Simulation only |
| Companion | 56 | No |

All 76 applicable Full and Reduced pairs selected the matching recovery
record, internal staging and settings spill. The release selection contains
38 repeater, 27 room server and 11 sensor targets. The 102 standard IDs in
the loader tests include direct build names and aliases. Internal recovery
requires a matching role-aware OTAFIX loader. The older 2.4.25 loader does
not grant S140 operations to these standard applications.

### Build checks

The table covers the applications compiled during this pass. Sizes include
the EndF trailer. RAM margin is the smaller of the two build-time estimates
after subtracting the required runtime budget. Hardware measurements are still pending.

| Target | OTA ID | Full bytes | Reduced bytes | Minimum RAM margin, bytes |
| --- | --- | ---: | ---: | ---: |
| Heltec T096 repeater wireless bridge | `2A3F3841` | 696120 | 682296 | 811 |
| Heltec T114 repeater wireless bridge | `C80F3AA3` | 697400 | 682808 | 3184 |
| MeshTower V2 room server | `D227FDD4` | 636984 | 629304 | 21300 |
| MeshTracker X1 repeater | `DFAF3348` | 681016 | 675128 | 6012 |
| MeshTracker X1 room server | `0AB6B419` | 614456 | 607032 | 28848 |
| MeshTracker X1 sensor | `C2C59A26` | 535004 | 527060 | 44776 |
| ProMicro repeater wireless bridge | `168E3CC0` | 689208 | 670520 | 1056 |
| RAK3401 repeater wireless bridge | `91844DE7` | 711992 | 682808 | 1700 |
| RAK3401 repeater RS232 Serial1 | `218249C8` | 707640 | 668728 | 4756 |
| RAK4631 repeater wireless bridge | `16134F9B` | 710712 | 681272 | 1628 |
| RAK4631 repeater Ethernet | `25C20350` | 708920 | 685624 | 1432 |
| RAK4631 repeater GPS Power | `F0D16E8E` | 696120 | 702008 | 6412 |
| RAK4631 repeater | `29A0DA19` | 711488 | 709432 | 932 |
| SenseCAP Solar repeater wireless bridge | `A988885A` | 692536 | 657208 | 64908 |
| XIAO nRF52 repeater wireless bridge | `23D4F06C` | 684600 | 649272 | 65732 |

The two external bridge pairs use onboard QSPI. Their application images
omit the S140 recovery path. For the other 26 images, the host checks
matched the board and application IDs, verified the recovery reserve,
rejected damaged records, and exercised full removal and the S140 return.
The RAK4631 checks verified dispatch to the receiver-side encoder. The
encoder was tested separately. The remaining profiles used the loader
encoder in the simulation.

The signed and unsigned removal tests passed for 98 application IDs and
27 recovery IDs (250 cases). Another 92 signed and unsigned tests across
MeshTower V2, T096, T114, MeshTracker X1, ProMicro and RAK3401 exercised
compression and restore. Each 6.1.1 case checked 85 compression and 124
restore interruptions. Each 7.3.0 case checked 88 and 128 respectively.

### ThinkNode M4 follow-up

The M4 uses internal flash and retained RAM. No external storage driver
is selected. The four application images passed the flash and RAM checks.
Their EndF records keep the existing OTA IDs. Sizes include the trailer.

| Role | Application ID | Full bytes | Reduced bytes | Minimum RAM margin in bytes |
| --- | --- | ---: | ---: | ---: |
| Repeater | `4984B8A7` | 634368 | 628424 | 10056 |
| Room server | `4443D1FA` | 567988 | 559852 | 32904 |

The host simulator exercised S140 compression, removal and return on all
four binaries. The recovery board ID is `5A101420`, with return target
`5A101422` for S140 6.1.1. Ten signed and unsigned synthetic removal
cases and ten compression cases covered the recovery ID, both direct
IDs and both OTA aliases. Each compression case passed 85 simulated
power cuts during compression and 124 during restore.

All four applications include the settings defrag marker. The shared
LittleFS tests cover compaction and recovery after an interrupted write.
The compile-only `TNM4_DFU` loader retains a zero board identity. The
package validator rejects it. No USB upgrade, RF transfer or physical
M4 has been tested.

### Differences on constrained repeaters

- The RAK3401 and RAK4631 wireless bridges allow 59 flood rules. The T114
  wireless bridge allows 47. The T096 wireless bridge, RAK3401 Serial1
  bridge and RAK4631 GPS Power allow 32. These builds request one block
  per OTA flight except for T096 Reduced, which keeps its normal window.
- Both RAK wireless bridge Full builds and Ethernet Full retain BSEC. They use compact CLI
  replies and display the local OTA target name. Numeric matching for
  other OTA targets is unchanged.
- RAK4631 GPS Power Full uses the standard BME680 driver. It reports raw
  gas resistance in place of the BSEC air-quality score and accuracy.
  Temperature, humidity, pressure, altitude and GPS power control remain.
- The Full Ethernet image uses software signature verification. The T096
  wireless bridge Full image and both sizes of the T114 wireless and
  RAK3401 Serial1 bridges use a 3328-byte USB terminal buffer, including
  the 3072-byte reply reserve. The 8 KiB loop stack remains unchanged.

## Before release

Build the remaining application variants with the release toolchain and
qualify the bootloader packages separately. On hardware, confirm an
ordinary boot, a sealed migration where supported, internal storage selection,
compression, a LoRa delta, local restore and BLE recovery. Check full
removal separately with a verified board-specific S140 return file and
wired recovery available. Measure signature verification time and stack
use on the Full RAK4631 repeaters. No new hardware results are claimed here.
