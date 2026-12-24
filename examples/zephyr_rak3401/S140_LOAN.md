# Borrowing S140 storage for a LoRa delta

GP37 is a lab profile for internal-flash RAK3401 and Heltec T096
repeaters. The paired loader uses the MBR to enter a verified MeshCore
app directly. The running repeater never depends on S140, even when
all its bytes are present. This removes the reboot before download.
It also means this build cannot provide Companion Bluetooth. The
optional 13-page [Zephyr probe](packed/README.md) runs separately when
requested. It supplies BLE test services but cannot do Nordic DFU.

**Initial provisioning needs SWD.** Stock OTAFIX 2.4.22 and the
[GP24 probe](RESIDENT.md) cannot do this. The experimental loader pins
two complete application images, the original S140 6.1.1 image and its
signed return package. Keep SWD available for recovery. An ordinary
application UF2 or a new third application is outside those pins.

## What fits

The MBR at 0x00000..0x00FFF stays in place. The 37 pages at
0x01000..0x25FFF provide 151,552 bytes. Both MeshCore apps start at
0x26000 and end at or below 0xD4000, including EndF. With both apps
at the 696 KiB limit, 92 KiB of upper flash, 64 KiB of retained RAM and
8 KiB of rewrite workspace give a 164 KiB baseline. The two rewrite
pages are part of the 100 KiB above the application.

| Spare settings pages | S140 protected | Zephyr installed | Full loan |
| ---: | ---: | ---: | ---: |
| 0 | 164 KiB | 260 KiB | 312 KiB |
| 2 | 172 KiB | 268 KiB | 320 KiB |
| 3 | 176 KiB | 272 KiB | 324 KiB |
| 4 | 180 KiB | 276 KiB | 328 KiB |

These are total signed container sizes. Read `ota ram` after saving
keys and preferences. The `spill` field already includes the two
rewrite pages. Even with borrowing enabled, a patch that fits with
just spare settings leaves an intact S140 alone. The larger layout
uses the low pages before reserving any additional settings pages.
Writing the first borrowed page interrupts BLE recovery until the
stack is restored. LoRa and wired recovery remain available.

## Build the matched lab set

Use MeshCore's GP37 sources, motatool with GP37 support (`0df9f69`)
and the experimental OTAFIX (`45b6507`). Set `OTAFIX` to the absolute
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
make -C "$OTAFIX" BOARD=wiscore_rak3401 MOTA_PREAPP_PAGES=37 \
  MOTA_BOOTLOADER_TEST_BUILD=1 MOTA_BOOTLOADER_VERSION_TEST_OVERRIDE=0x020416FE \
  MOTA_RESIDENT_CONFIG="$lab/pair/resident.h" all
```

For T096 use `Heltec_t096_repeater_lora_ota_no_external_sensors`,
target `0x5A009610`, board `t096` and loader board `heltec_t096`.
Add `-DOTA_LOCAL_TARGET_ID=0x5A009610 -DOTA_TARGET_NAME_TABLE=0 -DFLOOD_PACKET_FILTER_SLOTS=32`.
Use the receiver's actual free page count. Provision the corresponding
loader, app1, original S140 and valid active bank on a spare radio.
Preserve MBR, UICR, MBR parameters and settings. Add the lab public key
to the receiver. Save the exact matched files together.

## Three levels in the browser

With the optional Zephyr pins the marker is `MOTAFS01MOTAGP37MOTASD03`.
Omitting the Zephyr file builds SD02, which lacks the three-level controls.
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
activation by itself does not authorize that return.

## Manual full loan and recovery

1. Serve `forward.mota` and `s140.mota` for one board from a separate
   Companion. The return costs another 152,354 bytes plus radio overhead.
   The MID is shared across both boards. Each board requires its own
   signed file and loader pin.
2. Check `ota resident` for `resident=s140 loan=off preapp=0`.
   Run `ota resident loan on`, then `ota ram`. Look for `preapp=151552`.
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


## Mercerwood bench results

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
