# Borrowing S140 storage for a LoRa delta

GP37 is an experimental internal flash layout for four nRF52840
repeaters. For remote repeater recovery, use the
[GP37 BLE recovery build](REPEATER_DFU.md). It runs the BLE bridge
through an intact S140 and protects a temporary Zephyr DFU receiver
during a middle-tier delta. The original [UART probe](packed/README.md)
profile below always dispatches the app through the MBR and cannot
install apps over Zephyr. Neither repeater profile implements the
Companion protocol. The [Companion receiver](zdfu/README.md) has a
separate flash layout.

**Installation works without SWD.** Start with standard OTAFIX 2.4.22,
an intact Nordic S140 6.1.1 and the correct board identity. Use the GP37
field build below. Standard 2.4.22 can install this loader. Borrowing
pages requires both the new loader and its matching repeater app.
The earlier [GP24 probe](RESIDENT.md) uses a different layout.

## Install on an existing radio

Keep a copy of the ordinary application and the complete matched set
including the signed S140 return file. Check `ota bootloader` for the
board name. Some boards share USB IDs. Use the exact model in this table.

| Model | Name in bootloader | Package board | Make board | motatool board |
| --- | --- | --- | --- | --- |
| RAK3401 | `3401_DFU` | `rak3401` | `wiscore_rak3401_auto` | `wiscore_rak3401` |
| Heltec T096 | `T096_DFU` | `t096` | `heltec_t096` | `heltec_t096` |
| Heltec MeshTower V2 SD | `TOWER_V2_OTA` | `tower_v2` | `heltec_mesh_tower_v2_sdcard` | `heltec_mesh_tower_v2_sdcard` |
| GAT562 30S Mesh Kit | `GAT562_DFU` | `gat562_30s` | `gat562` | `gat562` |

Choose one of the following transports. The Tower uses SD for its
privileged loader package. Its GP37 receiver tests internal application
staging. Use the ordinary SD receiver, USB or BLE for provisioning.

- **LoRa**. MeshCore receives and verifies a signed v3 bootloader
  `.mota`. Trust its public key with `ota key add <public-key-hex>` and
  serve it from the Companion. Run `ota ls`, `ota pull <MID8> flash`,
  then `ota status`. When all 40 blocks are ready, read `ota bootloader`
  and explicitly run `ota bootloader install <MID8> <HASH16>` using the
  displayed values. Check the installed CRC after reboot. Older MeshCore
  builds can require a strictly newer version.
- **Bluetooth**. Use `start ota legacy` or, on older repeaters, `start ota`
  and the client's buttonless handoff. Send the board's bootloader-only
  `-bl.zip` using Nordic Legacy DFU. The experimental loader includes
  Legacy BLE only. Keep the installed S140 in place.
- **USB**. Run `uf2reset` and copy the matching `update-*_mbr.uf2` to
  the board's drive, or send the same `-bl.zip` via serial DFU. Check
  `INFO_UF2.TXT` or `get bootloader.ver` after reset.

If the application occupies the normal staging area and no separate
40 KiB slot is available, single-bank USB or BLE can leave the board in
DFU awaiting an application. Keep USB recovery available. Automatic
Zephyr BLE recovery requires the paired DFU receiver to be installed
and intact when the application fails.
Use serial DFU for the matching app-only ZIP. With intact S140, the
GAT562 and Tower also support a deliberate DFU button hold for Legacy
BLE. With a preserved app, enter DFU again to load that ZIP.
An ordinary app can still boot through S140. Only the exact
two apps paired to the loader can use its low flash. Check `ota resident`
for `resident=s140`, `loan=off` and `tiers=3` before using the browser.

Before replacing the field loader, restore S140, turn off any loan and
verify its status. Before returning to a stock loader, install the ordinary
application first. Bootloader updates are blocked while S140 is missing
or incomplete. A full loan temporarily suspends Bluetooth DFU.

### iPhone and Companion limits

The experimental 2.4.23 loader contains the expected hashes, not the
Zephyr image. A standard Companion still uses S140. Keep it installed
if the phone is the only way to reach the radio. Neither the paired
repeater nor the separate 75-second Zephyr UART test implements
Companion Bluetooth.

The separate [native Companion](native/README.md) runs the MeshCore
protocol and Zephyr Bluetooth in the main application slot. It keeps
S140 intact for the bootloader. Never send a GP37 resident package to
that app. The repeater staging area overlaps Companion ExtraFS.

For a loader-only test on a recoverable device with stock 2.4.22,
save the exact board's Legacy `-bl.zip` and ordinary Companion app ZIP
in Files. Run `start ota legacy` in the local Companion CLI, disconnect,
and select the board's DFU name and loader ZIP in Nordic's
[nRF Device Firmware Update](https://apps.apple.com/us/app/nrf-device-firmware-update/id1624454660).
After reset, reconnect and check `get bootloader.ver`. If the app did
not survive, follow the recovery instructions above. The Bluefy Secure
DFU flasher does not accept this experimental loader. An iPhone transfer
has not been verified on the bench.

## What fits

The MBR at 0x00000..0x00FFF stays in place. The 37 pages at
0x01000..0x25FFF provide 151,552 bytes. Both MeshCore apps start at
0x26000 and end at or below 0xD4000, including EndF. With both apps
at the 696 KiB limit, 92 KiB of upper flash, 64 KiB of retained RAM and
8 KiB of rewrite workspace give a 164 KiB baseline. The two rewrite
pages are part of the 100 KiB above the application.

Each cell gives the number of 4 KiB units and the total signed package
size. The baseline is 23 upper flash pages, two workspace pages and 16
units of RAM. Each eligible settings page adds one unit.

These numbers include the new five-page retained RAM segment whenever
S140 is inactive. Paired GP37 recovery builds enable it by default.
Ordinary firmware and the original probe profile stay unchanged.
The [SD05 local compression build](S140_PACK.md) supports the first two
columns on RAK3401 and T096. The
[Zephyr recovery build](REPEATER_DFU.md) supports keeping S140, installing
Zephyr or borrowing all 37 flash pages. The options are mutually
exclusive. The legacy layout (`MESH_GP37_RETAIN_LOW_RAM=0`) has the same S140 limit
and 20 KiB less capacity in each supported inactive mode.

| Spare settings pages | S140 protected | S140 packed locally | Zephyr installed | Full loan |
| ---: | ---: | ---: | ---: | ---: |
| 0 | 41 / 164 KiB | 58 / 232 KiB | 70 / 280 KiB | 83 / 332 KiB |
| 1 | 42 / 168 KiB | 59 / 236 KiB | 71 / 284 KiB | 84 / 336 KiB |
| 2 | 43 / 172 KiB | 60 / 240 KiB | 72 / 288 KiB | 85 / 340 KiB |
| 3 | 44 / 176 KiB | 61 / 244 KiB | 73 / 292 KiB | 86 / 344 KiB |
| 4 | 45 / 180 KiB | 62 / 248 KiB | 74 / 296 KiB | 87 / 348 KiB |
| 5 | 46 / 184 KiB | 63 / 252 KiB | 75 / 300 KiB | 88 / 352 KiB |
| 6 | 47 / 188 KiB | 64 / 256 KiB | 76 / 304 KiB | 89 / 356 KiB |

Six pages is the layout ceiling. Live settings and filesystem metadata
can reduce that number. Read `ota ram` after saving keys and preferences.
The `spill` field already includes the two
rewrite pages. Even with borrowing enabled, a patch that fits with
just spare settings leaves an intact S140 alone. The larger layout
uses the low pages before reserving any additional settings pages.
During a full loan, writing the first borrowed page interrupts BLE
recovery until S140 returns. The middle tier protects the first 13
pages, including the DFU receiver on builds reporting `dfu=1`.

## Build the matched lab set

Use the GP37 sources on MeshCore `keymindCascade`, motatool `main`
and the OTAFIX `feature/ota-delta-apply` field profile. Set `OTAFIX` to the absolute
path of the loader checkout and `ZEPHYR_BIN` to the corresponding
[packed Zephyr binary](packed/README.md). The RAK3401 example uses three spare
settings pages and deliberately pads both applications for a capacity
test. Use a temporary key outside the repository. Never put the private
key on the seeder or either radio.

```sh
umask 077
lab=$(mktemp -d)
motatool keygen --out "$lab/bench.key"
env PLATFORMIO_BUILD_FLAGS="-DMESH_NRF52_OPTIONAL_S140=1 -DMESH_NRF52_RESIDENT_UPDATE=1 -DMOTA_PREAPP_PAGES=37 -DMOTA_TARGET_ID=0x5A340110" \
  pio run -e RAK_3401_repeater_lora_ota_no_external_sensors
app=.pio/build/RAK_3401_repeater_lora_ota_no_external_sensors/firmware.hex
python3 examples/zephyr_rak3401/capacity_fixture.py --app "$app" \
  --resident loan --free-pages 3 --key "$lab/bench.key" --out "$lab/loan"
python3 examples/zephyr_rak3401/package_resident.py --gp37 --board rak3401 --zephyr "$ZEPHYR_BIN" \
  --s140 "$OTAFIX/lib/softdevice/s140_nrf52_6.1.1/s140_nrf52_6.1.1_softdevice.hex" \
  --app "$lab/loan/app1.hex" --app2 "$lab/loan/app2.hex" \
  --key "$lab/bench.key" --out "$lab/pair"
motatool verify --pub "$lab/bench.key.pub" "$lab/loan/forward.mota" "$lab/pair/s140.mota" "$lab/pair/zephyr.mota"
(cd "$OTAFIX" && python3 test/resident_bridge_test.py --board rak3401 --pages 37 \
  --pack "$lab/pair" --delta "$lab/loan/forward.mota")
build="$lab/loader"
make -C "$OTAFIX" BOARD=wiscore_rak3401_auto BUILD="$build" \
  MOTA_PREAPP_PAGES=37 MOTA_GP37_FIELD=1 \
  MOTA_BOOTLOADER_TEST_BUILD=1 MOTA_BOOTLOADER_VERSION_TEST_OVERRIDE=0x02041701 \
  MOTA_RESIDENT_CONFIG="$lab/pair/resident.h" all
motatool build-bootloader --board wiscore_rak3401 --fw "$build"/*_mbr.hex \
  --sign "$lab/bench.key" --out "$lab/loader.mota"
motatool verify --pub "$lab/bench.key.pub" "$lab/loader.mota"
```

The other three builds use the following flags in addition to the
optional S140, resident update and 37-page definitions. Use a separate
directory for each board's signatures and loader.

```sh
common="-DMESH_NRF52_OPTIONAL_S140=1 -DMESH_NRF52_RESIDENT_UPDATE=1 -DMOTA_PREAPP_PAGES=37 -DOTA_TARGET_NAME_TABLE=0 -DFLOOD_PACKET_FILTER_SLOTS=32"
env PLATFORMIO_BUILD_FLAGS="$common -DMOTA_TARGET_ID=0x5A009610 -DOTA_LOCAL_TARGET_ID=0x5A009610" \
  pio run -e Heltec_t096_repeater_lora_ota_no_external_sensors
env PLATFORMIO_BUILD_FLAGS="$common -DMOTA_TARGET_ID=0x5A056210 -DOTA_LOCAL_TARGET_ID=0x5A056210 -DMOTA_HW_ID=\\\"GAT562_30S_Mesh_Kit\\\"" \
  pio run -e GAT562_30S_Mesh_Kit_repeater_lora_ota_no_external_sensors
env MESHCORE_NRF52_INTERNAL_BOOTLOADER_UPDATE=1 \
  PLATFORMIO_BUILD_FLAGS="$common -DMOTA_TARGET_ID=0x5A000210 -DOTA_LOCAL_TARGET_ID=0x5A000210" \
  pio run -e Heltec_tower_v2_repeater
```

Select the corresponding board in the table for `package_resident.py`,
Make and motatool. Include `--field` when replaying the field loader
with `resident_bridge_test.py`.
Use the receiver's actual free page count. This example pins the padded
`app1.hex` and `app2.hex`. Package the exact `$lab/pair/app.bin` for DFU
with `adafruit-nrfutil dfu genpkg --dev-type 0x0052 --dev-revision 52840 --application "$lab/pair/app.bin" "$lab/app.zip"`.
An unpadded PlatformIO ZIP has a different hash. For a normal pair, pass
the two real firmware HEX files to `package_resident.py` instead.

## Three levels in the browser

The field profile requires Zephyr pins and the marker `MOTAFS01MOTAGP37MOTASD03`.
The older SD02 lab profile lacks the three-level controls.
The target replies to `ota resident` with `tiers=3` on SD03. The browser
checks the application against `ota resident apps` and the normalized
Bluetooth file hashes against `ota resident pins` before any stack change.

Open [Updates over LoRa](https://mikecarper.github.io/MeshCore/browser_lora_ota/).
Use a direct connection and the same signer for all three packages.
Select the signed application delta, its matching new image, and the public
signing key. Select the stack packages under **Update path options**.
Prepare update compares the total estimated packet counts. Auto skips
full S140 borrowing on working GFSK. A manual selection can override
that preference. Select **Update remote firmware** to run the whole path.

For the middle tier, run the fixture above with `--resident zephyr`.
The browser sends the signed Zephyr package first and verifies the
rebooted repeater. The 13 pages below 0xE000 stay protected. Only the
24 pages above them can hold delta data. S140 recovery starts on the
next OTA window after the application install succeeds. A Zephyr
activation by itself does not authorize that return. On a recovery
build, a successful return to the app from Zephyr DFU also permits
the S140 request so an enabled bridge can resume.

## Manual full loan and recovery

1. Serve `forward.mota` and `s140.mota` for one board from a separate
   Companion. The return costs another 152,354 bytes plus radio overhead.
   The MID is shared across both boards. Each board requires its own
   signed file and loader pin.
2. Check `ota resident` for `resident=s140 loan=off preapp=0`.
   Run `ota resident loan on`. Builds with `dfu=1` reboot to release S140.
   Reconnect and check `ota ram` for `preapp=151552`.
   Permission lasts until reset or `ota resident loan off` while idle.
   Enabling it erases nothing. The standalone CLI host leaves this setting to the operator.
3. Open the same TempRadio window on the source and receiver. Use
   `ota ls`, then `ota pull <MID8> flash` on the repeater. Use the first
   field of `forward.args`. Only explicit, trusted, signed in-place
   deltas for the running board and base can borrow S140.
4. Once all blocks are ready, use `ota installhash <SHA256>` with the
   third field. This reboot applies the delta. Check `ota self` against
   the fourth field and check `ota resident`. If S140 is intact, stop.
5. Reopen TempRadio on the receiver after the app boots. The window
   clears on reset. With an idle receiver and a trusted signer configured,
   the firmware requests the S140 return once, verifies it, and reboots
   to complete the copy. No recovery request goes out on the normal
   mesh channel. Confirm `resident=s140 loan=off preapp=0` and the same
   updated app hash.

If the source is missing or the transfer is cancelled, fix the source,
use `ota cancel` if needed, then `ota resident pull 0A058357` and
`ota resident install <normalized_sha256>` using the packager's S140
digest. The short MID only selects a package. The firmware checks the
signature, board and exact image. The loader independently verifies
the pinned package before it copies the first 13 pages. The other 24
pages are already in their final positions. If power fails during the
copy, the loader rechecks the journal and staged bytes on restart.
If power fails while downloading a hybrid delta, start that transfer
again. The retained RAM suffix cannot survive power loss.


## Field test coverage

Signed test loaders for the four models fit in the existing 40 KiB slot.
The host replay starts with the 2.4.22 implementation, checks the
bootloader bytes passed to the MBR and repeats the test on the new
loader. It does not execute a hardware MBR copy. Each paired receiver
also passed forward and reverse signed application tests with no free
settings pages, at 164, 260 and 312 KiB. The Tower tests covered both
the SD path and internal application staging. On 2026-12-24, a physical
MeshTower V2 SD ran a paired recovery loader, resumed a 696 KiB BLE DFU
and applied signed 164 KiB and 260 KiB deltas. Emergency battery sleep
paused its first S140 return. The 260 KiB test used a temporary awake
window on USB and restored S140 automatically over LoRa. Authenticated
bridge probes with the T096 passed in both directions.

With five additional RAM pages, the app store and loader host tests
covered 296 KiB with Zephyr and 348 KiB with the full loan on all four
boards. Both directions used 696 KiB apps and four spare settings pages.

On 2026-12-24 the RAK3401 also ran a physical test with the five RAM
pages and OTAFIX 2.4.23-preview.9. It installed the 52-block Zephyr
recovery image over LoRa and reported `preapp=98304 lowram=20480`.
It accepted a signed 296 KiB package (295 blocks) and changed its app
from `060BC5A813E924E4` to `F129FE7A08F684B8` with result `B8`.
The next TempRadio window triggered a 148-block S140 return over LoRa.
The app hash stayed the same and authenticated BLE probes with the
T096 passed in both directions.

The same RAK3401 then borrowed all 37 pages and five RAM pages. It
installed a signed 348 KiB reverse delta (347 blocks) and booted
`060BC5A813E924E4` with result `B8`, `resident=absent` and
`preapp=151552 lowram=20480`. After the automatic S140 transfer it
reported 180 KiB again. The application hash stayed unchanged and
authenticated BLE probes passed in both directions a second time.
These were signed, padded capacity fixtures with USB control and
LoRa data transfer. The separate [local compression test](S140_PACK.md)
used a different loader and did not send S140 over the air.

On the RAK3401, MeshCore installed the field loader over LoRa from
standard 2.4.22 with the original application intact. USB UF2 installed
the field loader from 2.4.22, and serial DFU installed its paired app.
A second signed LoRa update changed the installed loader CRC from
`22216BFE` to `1C472F4E`. Legacy BLE restored `22216BFE`. Both kept the
paired application base hash `4D483E2A860D0DAD`. The BLE client was Linux.
These checks used no SWD.

The T096 started as a Companion on 2.4.19. USB DFU installed 2.4.22,
then the field loader and its paired 696 KiB repeater. The LoRa tests
applied a 164 KiB delta with S140 present, a 260 KiB reverse delta
with Zephyr present and a 312 KiB delta using all 37 pages. The app
reported the expected base hash and bootloader result 0xB8 after each
install. Both stack changes triggered an automatic S140 return on
the next TempRadio window. The app retained its new hash and reported
`resident=s140 loan=off preapp=0` after each return. The bench used
USB for commands and observed the firmware reports without SWD.

A separate T096 run started from the ordinary Companion on 2.4.22.
Linux sent the 40 KiB field loader over Legacy BLE and then restored
2.4.19 over Legacy BLE. The Companion base hash stayed
`8706B8AF350E06C9` across both installs. The bench used USB for the
initial CLI commands.

The GAT562 30S started on 2.4.22. USB serial DFU installed the field
loader and the paired 696 KiB repeater. MeshCore applied 164 KiB with
S140 intact, 260 KiB with the 13-page probe installed and 312 KiB using
all 37 pages. Each of the latter two tests automatically restored S140
over LoRa on the next TempRadio window. The repeater reported
`resident=s140 loan=off preapp=0` and retained the expected application
hash after both returns. The final hash was `083590DFCC47377A`.

## Earlier wired Mercerwood bench results

A T096 Companion served signed files to the SWD-connected RAK3401 over
LoRa. Both source and destination apps were 696 KiB. Saving the trusted
signer left three spare settings pages.

- SD02 accepted a 324 KiB delta (323 blocks) without a preliminary
  reboot. SWD readback matched the signed delta in all 37 pages.
- SD03 accepted a 52-block Zephyr install, then a 272 KiB delta (271
  blocks). SWD matched all 13 protected Zephyr pages and all 24 borrowed
  pages to the corresponding package bytes.
- Both application installs returned 0xB8 with matching images and bank
  checksums. The control channel was USB for the bench. Firmware payloads
  and the S140 return traveled over LoRa. Opening the next TempRadio
  window started the return automatically in both tests. SWD verified
  all 151,552 original S140 bytes, the updated application, MBR, UICR,
  MBR parameters and loader after each return.
- Chromium tests used simulated USB with the real signed SD03 files for
  both boards. The manual RF runs and the Chromium tests were separate.
  The reporting fix for reserved settings pages was tested on the host.
