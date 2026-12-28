# Local S140 compression on nRF52840 repeaters

This profile pairs a MeshCore repeater and a 40 KiB OTAFIX
loader. It covers the RAK3401 and Heltec T096 with internal OTA staging
and Nordic S140 6.1.1 at 0x01000..0x25fff. The MBR stays at 0x00000.
Use this profile when 48 KiB of extra flash and up to 20 KiB of extra
retained RAM can avoid sending a replacement
stack and the return image over LoRa. The signed app delta still travels
over the air. The radio compresses and restores the stack itself.

## Standard OTAFIX loader (SD06)

Use a RAK3401 or T096 loader that includes `MOTASD06` alongside Legacy
and Secure BLE DFU. Use the board's bootloader-only ZIP to update a loader
that preserves S140. Check `ota resident` for `MCRFPK06` and
`ota resident apps` for `policy=signed`. The same loader accepts subsequent
signed deltas for that app target. The app checks its trusted signer list.
The 696 KiB maximum includes the layout record and EndF.

From the MeshCore root, select the board and build its receiver with the
usual [build environment](REPEATER_DFU.md). The SD06 builds keep radio
profile programming in RAM and run the retune control code from flash
to leave room for the OTA buffers.

```sh
board=rak3401  # or t096
case "$board" in
  rak3401)
    profile=RAK_3401_repeater_lora_ota_no_external_sensors
    id=0x5A340120
    limits="-DFLOOD_PACKET_FILTER_SLOTS=32 -DMAX_RECENT_REPEATERS=256"
    ;;
  t096)
    profile=Heltec_t096_repeater_lora_ota_no_external_sensors
    id=0x5A009620
    limits="-DFLOOD_PACKET_FILTER_SLOTS=16 -DMAX_RECENT_REPEATERS=16"
    ;;
  *) exit 1 ;;
esac
flags="-DMESH_NRF52_OPTIONAL_S140=1 -DMESH_NRF52_RESIDENT_UPDATE=1 -DMOTA_PREAPP_PAGES=37"
flags="$flags -DMESH_GP37_LOCAL_PACK=1 -DMESH_GP37_STANDARD_PACK=1 -DMESH_GP37_BLE_RECOVERY=1"
flags="$flags -DMOTA_TARGET_ID=$id -DOTA_LOCAL_TARGET_ID=$id -DOTA_TARGET_NAME_TABLE=0"
env PLATFORMIO_BUILD_FLAGS="$flags -DWITH_BLE_BRIDGE=1 -DMC_RADIO_RETUNE_PROGRAM_ONLY=1 $limits" pio run -e "$profile"
```

Install the matching receiver before attempting a packed update. Ordinary
receivers keep their existing update behavior. SD04 and SD05 below are
separate lab profiles with two enrolled application hashes.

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

The SD06 test images including EndF measured 669376 bytes on RAK3401 and
671228 bytes on T096. Both leave 10 complete pages (40 KiB) before the 696 KiB
boundary. The normal staging calculation already accounts for that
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
3. Use the paired signed internal-flash delta. A verified warm handoff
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
