# Local S140 compression on nRF52840 repeaters

For LoRa application updates, use [external staging](../../docs/ota_nrf52_qspi.md)
where available and leave S140 installed. The [receiver builder](../../tools/mota/build_sd06_receivers.py)
selects the following profiles for the 23 standard OTAFIX 2.4.25 boards.

| Hardware | LoRa application staging |
| --- | --- |
| T1000-E and MeshTracker X1 | A file on external QSPI LittleFS. Check for `QSPI LittleFS` in `ota qspi` and `QSPI store:1024K` in `ota self`. |
| T-Echo, T-Echo Lite, ThinkNode M1 and M6, SenseCAP Solar P1, Wio Tracker L1, XIAO nRF52840 BLE and [PCA10056](#nordic-pca10056) | Dedicated raw QSPI flash. |
| RAK3401 Auto, RAK4631 Auto and MeshTower V2 SD | Automatic selection of compatible storage at runtime. Check the selected medium before transferring. |
| Remaining ten boards, including MeshPocket and T096 | Internal SD06 receiver. S140 compression is optional. |

All 23 loaders retain their SD06 recovery identities. Only a paired
internal hybrid receiver with the exact target, hardware name and page
count in [sd06.py](../../tools/mota/sd06.py) can request this space.
Hardware qualification is partial.

On GAT562 use a build with the GPS shutdown fix. Closing the GPS UART
twice after discovery could stall the main loop until the watchdog reset
the board. This affected both sensor profiles before any pack request.

**Protect Companion data before switching roles.** A bootloader-only update
and a switch to an internal SD06 repeater are different operations. The
repeater can overwrite the Companion's internal ExtraFS at
`0xD4000..0xECFFF`. A MeshPocket bench test lost contact and channel
records during the role change. Export and verify contacts and channels
before switching. Keep the matching application, identity and settings
backup. Reinstalling the Companion alone cannot recover erased records.
If you need those records to stay in place, keep the Companion installed.

### Saving and recovering Companion records

1. While the Companion is running, use the
   [meshfirmware backup and restore tools](https://github.com/mikecarper/meshfirmware#backup-and-restore).
   Select the matching USB radio and verify the backup. Keep a private
   copy with the original application installer. The file can contain
   private keys and channel secrets. It does not include message history.
2. Record the contact count, occupied channel slots and node public key.
   After testing the repeater, restore S140 and reinstall that same
   Companion. Confirm the hardware and node identity before restoring data.
3. In the web flasher use **Backup & restore**, **Import JSON** and
   **Check settings again**. Restore missing contacts and channels from
   the matching backup. Leave identity replacement off. Reboot and check
   the records again.

## Standard OTAFIX loader (SD06)

Update the loader with the board's bootloader-only ZIP while the right
stack is installed. Check `ota resident` for `MCRFPK06`. The nRF52
compresses S140 on the device on `ota resident pack on`. RAK4631 Auto
and T-Echo Lite encode in the receiver before normal startup. Other
boards encode in the loader. Every loader independently checks the copy
and restores it locally after a cold reset or on `ota resident pack off`.
This mode adds 48 KiB of flash and 20 KiB of retained RAM. Keep the MBR
and use S140 6.1.1 with 37 pages or 7.3.0 with 38 pages, as selected
by the loader. The limits including EndF are 696 and 688 KiB respectively.

## Explicit removal and return

During qualification use a bench with independent wired recovery.
Full removal gives 148 KiB (6.1.1) or 152 KiB (7.3.0) of flash plus
20 KiB of RAM. Bluetooth and BLE DFU stay unavailable across resets.
The normal `pack off` path needs a compressed copy and cannot recover a
fully removed stack.

1. Check for `MOTARM01` in the loader and `MCRFRM01` immediately before the
   internal hybrid layout in the receiver. Older receivers lack this path.
2. Prepare and verify the exact board's return archive before removal.
   SD06 checks the Nordic S140 SHA-256 pinned in the loader and receiver.
   Signing this archive is optional. Signed archives also require a valid
   signature from an enrolled key. Keep any private key off the radio
   and source. Official bootloader mOTA files still require signatures.
   This example uses the T096 stack from the sibling OTAFIX checkout.

   ```sh
   python3 examples/zephyr_rak3401/package_sd06_return.py \
     --board heltec_t096 \
     --s140 ../Adafruit_nRF52_Bootloader_OTAFIX/lib/softdevice/s140_nrf52_6.1.1/s140_nrf52_6.1.1_softdevice.hex \
     --out heltec_t096-s140.mota
   ```

3. Each S140 version has one payload MID (`0A058357` or `9913D410`).
   Serve only the intended board's file for that MID. The manifest must
   identify that board even when Nordic bytes are identical. For a signed
   return use `--key` with the enrolled seed when packaging and verify the
   corresponding public key. Keep it enrolled throughout recovery.
4. On an idle paired receiver with S140 intact, `ota resident remove`
   requests full removal. The receiver cannot check future file availability.
   Confirm `resident=absent`, `MCRFRM01` and `ota ram`. Only install
   recovery-capable receiver builds while S140 is absent.
5. With the source on the same OTA channel, use `ota resident restore`.
   Keep power connected. The receiver verifies the file and writes the
   vectors last. The loader verifies the whole stack after reset. Confirm
   `resident=s140 loan=off` and test BLE DFU.

## Receiver builds

For the standalone internal repeater with defrag, local compression and
full removal, build all supported internal profiles and their recovery
archives together. A board name after the command limits the selection.

```sh
python3 tools/mota/build_sd06_receivers.py --internal --output /tmp/internal-sd06
```

This includes internal variants of adaptive boards, both trackers and the
existing T-Echo Lite and PCA10056 internal profiles. Separate radio and
display variants retain their own application hardware tags. The builder
checks the recovery marker, command implementations, UF2, ZIP, HEX, flash
boundary and RAM report. Keep the matching S140 return file with the
receiver. See the [storage options and installation guide](../../docs/nrf52_embedded_bootloader.md#internal-repeaters-with-all-three-storage-options).

Use the normal [build environment](REPEATER_DFU.md) from the MeshCore
root. Omit board names to build all configured receivers in sequence.

```sh
python3 tools/mota/build_sd06_receivers.py --output /tmp/receivers \
  t1000_e wiscore_rak3401_auto heltec_t096 pca10056
```

For an explicit internal test on a RAK Auto or MeshTower with no
optional media installed, use a separate output directory, for example
`python3 tools/mota/build_sd06_receivers.py --no-media --output /tmp/sd06 wiscore_rak3401_auto`.
Fixed-flash boards reject this option. The unified RAK builds use Bash
to select the same full-sensor memory settings as the release build.

The builder checks the application identity, S140 version, storage layout,
size and RAM report. The HEX must match the application ZIP byte for byte.
It checks for the board-specific file path and loader marker on trackers
and requires pack and removal markers only on internal SD06 receivers.
Each board directory contains the ZIP, HEX, ELF, memory report and either
`receiver.json` or `sd06.json`. Use these files for bench qualification only.

The T096 and T1 SD06 repeaters use a 16-color indexed frame with RGB565
output. Both retain 32 clients and 32 forwarding rules. The ordinary
display profiles and external-storage profiles keep their own defaults.
The SD04 and SD05 lab profiles below have separate application pins.

### Nordic PCA10056

Use [PCA10056_repeater](../../variants/pca10056/platformio.ini)
on an nRF52840 DK fitted with the Semtech SX1262MB2DAS Arduino shield.
The DK alone has no LoRa radio. This profile uses S140 6.1.1 and application
ID `0x35C05372`. It stages application updates on the dedicated 8 MiB
MX25R6435F at 8 MHz. Reserve this chip for OTA. The earlier internal
test build used a separate application ID, `0x5A100720`.
The native nRF USB port is the DFU port. The DK debug probe is a separate
USB device.

The [shield signals](https://docs.zephyrproject.org/latest/boards/shields/semtech_sx1262mb2das/doc/index.html)
map to these [DK GPIOs](https://github.com/zephyrproject-rtos/zephyr/blob/main/boards/nordic/nrf52840dk/nrf52840dk_nrf52840.dts).

| Function | Arduino header | Nordic GPIO |
| --- | --- | --- |
| Reset | A0 | P0.03 |
| Busy | D3 | P1.04 |
| DIO1 | D5 | P1.06 |
| NSS | D7 | P1.08 |
| Antenna switch enable | D8 | P1.10 |
| MOSI / MISO / SCK | D11 / D12 / D13 | P1.13 / P1.14 / P1.15 |

The receiver enables the antenna switch on D8 and uses DIO2 for TX
selection. It expects a crystal. Verify the radio and wiring before use.
Only the build and file checks have run for this combination.

## Capacity with a 696 KiB app

| Mode | Extra 4 KiB units | Extra bytes | RAK3401 | T096 |
| --- | ---: | ---: | ---: | ---: |
| Normal S140 | 0 | 0 | 180 KiB | 176 KiB |
| Packed S140, SD04 | 12 | 49152 | 228 KiB | 224 KiB |
| Packed S140, SD05 or SD06 | 17 | 69632 | 248 KiB | 244 KiB |
| [Zephyr recovery, SD03](REPEATER_DFU.md) without low RAM | 24 | 98304 | 276 KiB | 272 KiB |
| Zephyr recovery with five RAM pages | 29 | 118784 | 296 KiB | 292 KiB |
| [All 37 S140 pages](S140_LOAN.md#what-fits) with five RAM pages | 42 | 172032 | 348 KiB | 344 KiB |

The example budgets include 92 KiB of upper flash, 8 KiB of reusable
workspace, 64 KiB of retained RAM, and four free settings pages on RAK3401
or three on T096. Use the live estimate from `ota self`. The packed budget
ranges from 212 to 236 KiB on SD04 and from 232 to 256 KiB on SD05 and SD06
with zero to six available settings pages.
It includes the complete signed container. The 44 KiB bootloader staging
area overlaps the upper flash budget. The stack storage cannot be counted
twice. Each loader supports only its own profile.
The last row suspends BLE recovery until S140 is reinstalled. The
packed profile restores S140 locally. It cannot also borrow the flash
occupied by the compressed copy.

The December 29 SD06 builds including EndF measured 670404 bytes on
RAK3401 Auto and 672412 bytes on T096. These leave 10 and 9 complete
pages respectively before the 696 KiB boundary. The normal staging calculation already accounts for that
gap when the target also fits. Do not add it to the live estimate.
The settings page scan also counts pages freed by compaction. Even if
every remaining eligible page were freed, the examples above could gain
at most two more pages on RAK3401 or three on T096. Actual filesystem
metadata and live settings reduce that ceiling.

## Operation

1. Start from the matching, enabled S140 profile. Check `ota resident` for
   `resident=s140 loan=off preapp=0 restore=local`, `ota self` for the app
   hash and `get blebridge.running` for the configured bridge state.
2. Before sending a delta that needs this extra space, send
   `ota resident pack on` to an idle repeater. This reboots the radio.
   Wait for `resident=packed loan=on preapp=49152`. SD05 and SD06 also report
   `lowram=20480` in both `ota resident` and `ota ram`. The bridge pauses.
   There is no live Bluetooth stack during this LoRa-only session.
3. Use the paired internal-flash delta with the required approval. A verified warm handoff
   can use the low pages until the loader has finished processing it.
   To abort, cancel the download and send `ota resident pack off`.
4. The next normal boot restores S140 locally, then resets for a verified
   MBR handoff. An interrupted transfer loses its retained RAM. Start a
   fresh transfer after the radio recovers. If the app is damaged, the
   loader requests Nordic BLE DFU after restoring the stack. Explicit
   wired recovery still takes precedence.
5. Check `ota resident`, `ota self` and `get blebridge.running`. A configured
   bridge should return when S140 and the paired app are running.

SD04 and SD05 require their own matching loader and app. Both use the
same compressed image. Neither offers the 37-page full loan. The
[browser updater](https://mikecarper.github.io/MeshCore/browser_lora_ota/)
can select local packing when the repeater reports its approved hashes
through `ota resident apps`. It checks the selected app, confirms the
packed layout after reboot and verifies local restoration after installation.
Use the CLI procedure above on older builds without the hash query.

## How a reset is handled

The nRF52 compresses ten independent chunks with a Thumb call filter and
a bounded-memory Upkr encoder. It replays each short prefix to keep the
adaptive probability history within the idle mOTA arena. OTAFIX reuses
its boot decoder. The ten word-aligned streams occupy 101976 bytes and
fit in 25 pages with 424 bytes of padding. The expected SHA-256 of all 25
pages and the SHA-256 of the original 37 pages are pinned in the loader.

- Compression first writes the upper reserve at 0xD4000..0xECFFF while the
  original S140 remains intact. Only a verified copy can move to the
  protected low region at 0x0D000..0x25FFF.
- After verification the signed delta may use the first 12 pages of the
  stack region at 0x01000..0x0CFFF. The upper reserve is available again.
- Before restoring S140 the loader ensures a verified packed image exists
  in the upper reserve. It expands from that copy so an interrupted write
  can be retried on the next boot. If neither packed copy nor S140 verifies,
  the loader cannot provide Bluetooth and wired recovery is required.

## Reproduce the SD04 and SD05 lab pairs

Use the [GP37 build environment](REPEATER_DFU.md) with a fresh output
directory and lab key for each pair. Keep the 4096-byte USB buffer and
the board-specific filter and recent-repeater limits. Add
`-DMESH_GP37_LOCAL_PACK=1` to the GP37 BLE
recovery flags, including `-DMESH_GP37_BLE_RECOVERY=1`. Build one
PlatformIO environment at a time. SD05 is the default for this pair.
The packager detects SD05 and generates the matching loader configuration.
For SD04 set `-DMESH_GP37_RETAIN_LOW_RAM=0`, use `--resident packed`,
pass `--gp37 --local-pack` to the packager and pass
`MOTA_PREAPP_PAGES=37 MOTA_GP37_FIELD=1` to Make.

After building the RAK3401 app, set `z=examples/zephyr_rak3401`,
`profile=RAK_3401_repeater_lora_ota_no_external_sensors`, the directory
`lab` and the OTAFIX checkout path `OTAFIX`.

```sh
set -eu
python3 "$z/capacity_fixture.py" --app ".pio/build/$profile/firmware.hex" \
  --resident packed-ram --free-pages 4 --key "$lab/bench.key" --out "$lab/delta"
python3 "$z/package_resident.py" --board rak3401 \
  --app "$lab/delta/app1.hex" --app2 "$lab/delta/app2.hex" \
  --s140 "$OTAFIX/lib/softdevice/s140_nrf52_6.1.1/s140_nrf52_6.1.1_softdevice.hex" \
  --out "$lab/pair"
make -C "$OTAFIX" BOARD=wiscore_rak3401_auto BUILD="$lab/loader" \
  MOTA_BOOTLOADER_TEST_BUILD=1 \
  MOTA_BOOTLOADER_VERSION_TEST_OVERRIDE=0x02041709 MOTA_RESIDENT_CONFIG="$lab/pair/resident.h" all
python3 "$OTAFIX/test/s140_pack_test.py" --board rak3401 \
  --pack "$lab/pair" --delta "$lab/delta/forward.mota"
```

For T096 use `Heltec_t096_repeater_lora_ota_no_external_sensors`, board
`t096`, target 0x5A009610, loader `heltec_t096` and three free pages.
The fixture creates two padded apps with different test tags. On both
profiles the host flash model exercises a full-capacity delta, corrupted
app and archive cases, and resets midway through each of 85 compression
and 124 restoration writes or erases.

## Mercerwood results on 2026-12-24

Both boards compressed their own S140 on OTAFIX 2.4.23-preview.9. The
RAK3401 received a signed 228 KiB capacity fixture from a MeshPocket
over LoRa (227 blocks). The app changed from `7E65228E29542F94` to
`289846C8EDD2CB1D` with loader result `B8`. It reported S140 and a
running bridge on the first boot. A separate SWD readback then matched
all 151552 bytes of S140. No stack bytes traveled over LoRa.

The T096 reported 224 KiB while packed. Cancelling before download with
`ota resident pack off` restored S140 and the 176 KiB estimate without
changing app `D061A4A05101FC0E`. Authenticated BLE probes succeeded
both ways between the boards after both tests. The 224 KiB T096 delta
was exercised in the host model. The hardware test covered cancellation.

### Retained RAM on SD05

The RAK3401 in packed mode retained a 20480-byte test pattern in
`0x20001000..0x20005fff` through a software reset. SWD checked it at
the entry to the loader's main function before the decoder reused the
region. The test left the first 4 KiB for the MBR and stopped before the
clock and handoff records at `0x20006000`. S140 and the bridge came back
after the test.

The top 64 KiB remains the main OTA arena. The
[application linker script](../../boards/nrf52840_s140_v6_mota64.ld)
defines the boundaries for this profile.

| RAM range (inclusive) | Owner during download |
| --- | --- |
| `0x20000000..0x20000fff` | Reserved, excluded from the test |
| `0x20001000..0x20005fff` | Part of S140's reservation, tested only while S140 was parked |
| `0x20006000..0x2000608f` | Clock, OTA handoff and regulator recovery |
| `0x20006090..0x2002ffff` | Application data, heap and stacks |
| `0x20030000..0x2003ffff` | Retained OTA arena |

The settings scan checks ownership before using a page. Zero or erased
byte patterns in RAM cannot establish ownership. An idle task, a DMA
buffer or an allocated object can contain entirely zero bytes. Even a
successful heap allocation only reserves memory for the running app.
Loader startup can overwrite it before the delta reader runs.

SD05 uses 84 KiB only in packed mode. After the main arena and the two
rewrite pages, the app fills five low RAM pages, then twelve flash pages
and finally any borrowed settings pages. The high byte of the handoff
map counts up to 17 units. The loader consumes the authenticated delta
before the S140 decoder reuses the low RAM. Retained RAM does not
survive loss of power. The host model rejected a changed byte at the
end of the low RAM range before any app erase.

On the RAK3401, a 248 KiB signed delta (247 blocks) arrived over LoRa
and changed the app from `B8DFB0B61F33E516` to `6751131B9215D069`.
The loader reported `B8`. S140 returned locally, the estimate dropped
back to 180 KiB and authenticated BLE probes passed in both directions
with the T096.

The T096 had three free settings pages. Its 244 KiB signed delta
(243 blocks) changed the app from `A7BA957FE134C0BA` to
`315BABCD1F974D7B` over LoRa. It reported `B8`, `resident=s140`,
`lowram=0` and a 176 KiB estimate after the local restore. Authenticated
BLE probes again passed in both directions.
