# Signed Companion recovery (MCZDFU02)

This local experiment is for recoverable nRF52840 bench boards.
The native Companion and the recovery receiver each run their own
Zephyr Bluetooth stack. Neither requires S140 while running. Existing
SoftDevice binaries still require S140. Keep the stock application and
loader packages and a verified signed return ZIP before starting.
Use a USB-accessible test board. No release key or production bootstrap
is supplied here.

## What changes

The first loader pins the recovery receiver and the two migration
capsules. The receiver holds a P-256 public key. An authorized signer
can issue another compatible Companion or a newer 40 KiB loader later,
without rebuilding recovery. The application and the loader have
separate signed Nordic init commands. Each covers the image SHA-256,
board, type, version, size and FWID. The signed commands use the Nordic
Secure DFU format. The firmware ID is 0xfffe.
Select the exact model. Two of the models share each USB product ID.

| Model | Build name | Hardware ID | Legacy DFU name |
| --- | --- | --- | --- |
| RAK3401 | rak3401 | 0x5A340110 | 3401_DFU |
| Heltec T096 | t096 | 0x5A009610 | T096_DFU |
| GAT562 30S Mesh Kit | gat562_30s | 0x5A056210 | GAT562_DFU |
| Heltec MeshTower V2 SD | tower_v2 | 0x5A000210 | TOWER_V2_OTA |

Check the [test results](#mercerwood-qualification-notes) before choosing
a board. A successful build alone does not qualify a radio.

| Address range, end exclusive | KiB | Contents |
| --- | ---: | --- |
| 0x00000-0x01000 | 4 | Nordic MBR |
| 0x01000-0x17000 | 88 | Zephyr receiver, 22 pages in the tested builds |
| 0x17000-0x26000 | 60 | Erased and unallocated |
| 0x26000-0xc6000 | 640 | Native Companion or migration capsule |
| 0xc6000-0xc7000 | 4 | Signed application record |
| 0xc7000-0xc8000 | 4 | Signed loader record |
| 0xc8000-0xd2000 | 40 | Staged loader |
| 0xd2000-0xd4000 | 8 | Zephyr Bluetooth NVS |
| 0xd4000-0xed000 | 100 | Companion ExtraFS |
| 0xed000-0xf4000 | 28 | Primary LittleFS |
| 0xf4000-0xfe000 | 40 | OTAFIX |
| 0xfe000-0x100000 | 8 | MBR parameters and loader settings |

### What the smaller receiver saves

The stock ExtraFS Companion has a 696 KiB app window. Replacing 148 KiB
of S140 with this 88 KiB receiver releases 15 low pages. Two record
pages, ten loader staging pages and two bond pages take 14 pages from
the app window. At equal app size the signed layout therefore gains
one 4 KiB page overall and reduces the largest contiguous app to 640 KiB.
The app and the receiver each link a Zephyr Bluetooth stack.

The Mercerwood builds had the following space left after rounding each
app up to whole 4 KiB pages. The last column adds the 60 KiB below the
app to the spare app pages and subtracts the spare stock pages. It
excludes all settings, bond, record and staging pages.

| Companion | Stock bytes | Native bytes | Stock spare KiB | Native app spare KiB | Net gain KiB |
| --- | ---: | ---: | ---: | ---: | ---: |
| T096 | 710668 | 653156 | 0 | 0 | 60 |
| GAT562 30S Full | 705060 | 634688 | 4 | 20 | 76 |

These builds have different features. The figures compare complete
images and do not isolate the cost of either Bluetooth stack. The GAT562
baseline is the Full Companion, not its usual bench repeater image.
The 15 low pages are unallocated. The native Companion does not use
them for LoRa installation. The separate [repeater experiment](../S140_LOAN.md)
uses a different layout and update engine.

### Boot verification

On every Zephyr boot, OTAFIX hashes the full page-padded receiver
before calling its verifier. The verifier runs from authenticated
flash on the loader's stack before the Zephyr kernel starts. It checks
the signed command and returns the authorized image length and hash.
OTAFIX enforces the address limits and hashes the actual bytes before
boot or MBR copy. Loader updates require a strictly newer version, a
valid BLMF CRC and BLM2, the same board and an identical descriptor.
A software reset with a single-use marker and adequate power is required
for the MBR handoff. App rollback is allowed for signed images.

A partial application can require a fresh transfer from recovery.
Loader downloads use their own stage and record, leaving the installed
app and its record alone. A session survives a Bluetooth disconnect
until timeout or reset. Reuse the exact ZIP to resume. After reset,
start from zero. A failed app check selects recovery.

This policy covers the independent Zephyr receiver. It does not add
signatures to the original Legacy installation or physical USB service.
An authorized loader update is trusted code. Keep the signing key
private and verify build provenance. Retain the verified artifacts
together. If a key is lost, the previously signed return capsule remains
usable. Changing the receiver or key requires a new matched migration.

## Build and verify

Follow the [build prerequisites](README-build.md#prerequisites) and add
Python cryptography. Provide a dedicated P-256 public PEM to the build
host. The private PEM is only used by the sign commands. The examples
use a protected local lab key. Keep it outside the source tree and kit.
Set OTAFIX to the absolute path of the matching experiment checkout.
For repeat builds with fixed UF2 timestamps, keep SOURCE_DATE_EPOCH
constant across invocations. Retain the original signed ZIPs for
resumption. Signing again can produce a different signature.

```sh
set -eu
umask 077
board=rak3401
out=$(mktemp -d)/"$board"
export SOURCE_DATE_EPOCH=$(git -C "$OTAFIX" log -1 --format=%ct)
python3 -B build_set.py build "$board" "$out" --public-key "$PUBLIC_PEM" \
  --zephyr-base "$ZEPHYR_BASE" --gnuarmemb "$GNUARMEMB_TOOLCHAIN_PATH"
for item in restore app; do
  python3 -B signed_set.py sign "$board" "$out" "$item" "$out/$item.bin" \
    "$out/kit/$board-$item.zip" --private-key "$PRIVATE_PEM"
done
python3 -B build_set.py verify "$board" "$out"
```

Use the original resident.h to compile a later test loader and retain
the existing receiver and kit. Preview numbers are local experiments.
The signing tool checks loader compatibility with the bootstrap.
The radio also compares against the currently running loader.

```sh
python3 -B signed_set.py loader "$board" "$out" 6
python3 -B signed_set.py sign "$board" "$out" loader "$out/06.bin" \
  "$out/kit/$board-06.zip" --private-key "$PRIVATE_PEM"
python3 -B build_set.py verify "$board" "$out"
python3 -B verify_signed.py "$board" "$out" app restore 06
```

For a future native app, put its new persistent BIN at app2.bin and
use the corresponding version number in the name and command.

```sh
python3 -B signed_set.py sign "$board" "$out" app "$out/app2.bin" \
  "$out/kit/$board-app2.zip" --app-version 2 --private-key "$PRIVATE_PEM"
python3 -B build_set.py verify "$board" "$out"
```

## Bluetooth bench sequence

Use the correct board profile and a stock Companion with working
Bluetooth, a saved private PIN, a factory address and initialized storage.
Set the PIN on the original Companion before changing stacks. The
headless Zephyr build cannot display the stock session PIN. A device
without a saved PIN uses the headless build's default after migration.
Check the [native build limitations](../native/README.md#before-testing).
Have an independent copy of the stock application ZIP. Stable power
is essential, especially during MBR operations.

1. Request Legacy DFU with `start ota legacy` on OTAFIX 2.4.21 or
   newer. On the tested T096 with 2.4.19, `start ota` exposed the
   Legacy service. Confirm the board's exact DFU name and install
   `<board>-l5.zip` using Nordic Legacy DFU. Check `get bootloader.ver`
   after restart. Expect `OTAFIX2.4.23-preview.5`. If the old loader
   had to stage in application space, restore the stock app first.
2. Run `start ota legacy`. Transfer `<board>-inst.zip` via Legacy DFU.
   It replaces the app with a migration capsule. The loader verifies
   and copies the receiver over S140. Expect a new `MC-Z-<board>`
   peripheral advertising Secure DFU (FE59).
3. Send the signed `<board>-app.zip` with Secure DFU. Remove the
   previous phone pairing after the stack change. Pair with the
   restarted Companion and compare `get ota.recovery` with the output
   of `build_set.py verify`. The receiver and key IDs are 16-digit
   prefixes for identification. All integrity checks use full hashes.
   `erased_kib` counts erased pages below the app outside the receiver.
   These pages are not allocated for LoRa staging on the Companion.
4. For each later update, use `start ota secure` on the paired Companion.
   Transfer one signed app or loader ZIP to the recovery peripheral.
   Allow time for the reset and check the new app or loader version.
   A loader update does not require reinstalling the app.
5. To return, send the signed `<board>-restore.zip` via Secure DFU.
   The loader validates the exact return capsule, restores S140 6.1.1
   and requests Legacy DFU. Install the original Companion via Legacy
   DFU before reverting to the original bootloader. Pair afresh after
   changing Bluetooth stacks.

On Linux, the [bench client](README-client.md) checks a signed package
against the expected public key before opening the Bluetooth link.
For the first signed app on a RAK3401, use the exact recovery MAC
and the verified output directory.

```sh
zip="$out/kit/rak3401-app.zip"
python3 -B secure_client.py send "$zip" --sha256 "$(cat "${zip%.zip}.raw")" \
  --address "$RECOVERY_MAC" --name MC-Z-rak3401 --verify-key "$out/verify.pem" \
  --hw-version 0x5A340110 --prn 8 --fresh
```

Add `--bootloader` for a loader or `--app-version 2` for app2.
Omit `--fresh` to resume an interrupted session. The recovery MAC
increments only the last byte of the factory address by two.
A phone only needs the appropriate ZIP and a client supporting its
DFU protocol. iPhone behavior has not been verified on this bench.

On a paired Linux bench use the two IDs printed by `build_set.py verify`
to check the running device. For the 22-page builds, these options also
check that the other 15 pages are erased. This command does not reboot
the radio unless an entry option is added.

```sh
python3 -B ../companion/tests/hardware.py --board "$board" \
  --address "$COMPANION_MAC" --name "$COMPANION_NAME" --profile dev \
  --signed-recovery "$RECEIVER_ID" --recovery-key "$KEY_ID" --erased-kib 60
```

## Offline tests

- Run `python3 -B test_signed.py` for real parser, P-256, flash and
  interruption tests using temporary keys and synthetic binaries.
- Run `python3 -B verify_signed.py "$board" "$out" app restore 06`
  with Unicorn to exercise the linked ARM verifier using only its
  stack and flash. For a second loader use `07` after building 06.
- Run `python3 -B test/zdfu_transition_test.py` in OTAFIX for the
  boot policy, power-cut, reset cause and MBR handoff tests.

## Mercerwood qualification notes

For the larger native Companion builds with USB-backed LoRa seeding,
see the [T096 and GAT562 tests without S140](../native/README.md#mercerwood-tests-without-s140).
The smaller application sizes below refer to earlier builds.

These checks use a lab P-256 key and the Pi's BlueZ adapter. They do not
qualify sealed units or an iPhone. We also test both recovery profiles in
the native Companion's ARM policy harness. The receiver build takes
88640 bytes on the RAK3401 and 88664 bytes on the T096 before page
padding. Both loaders fit their 40960-byte image. The standard T096 and
T114 loader configurations compile independently of this profile.

The GAT562 30S and MeshTower V2 SD builds passed offline package checks,
ARM verification of the app, loader and return capsule, and ARM discovery
tests with stock OTAFIX 2.4.22 and the matched receiver. The GAT562
receiver takes 88560 bytes and the MeshTower receiver takes 88664.
The MeshTower was absent from the bench and has no hardware result.

### RAK3401

The RAK3401 moved from a temporary stock Companion on OTAFIX 2.4.21
to preview.5, the Zephyr receiver and a 549580-byte signed Companion.
The bench interrupted a preview.6 download after one page and used
the probe to request a reset. The previous app still booted on preview.5
and completed two authenticated Companion sessions. A fresh transfer
installed preview.6. A second app (550076 bytes) added
`get ota.recovery`. The Pi logged an HCI controller timeout partway
through that update. Resetting the Pi adapter left the device powered.
The client validated the session and resumed at offset 324316, including
732 bytes of the partially received object. The updated Companion kept
its bond and reported the expected signed profile and 60 KiB erased.

The next signed update carried preview.7 over 182-byte GATT writes
with periodic receipts disabled. The booted app reported preview.7
and the original receiver and key IDs. A probe checksum command timed
out. An independent raw readback then matched the complete 148 KiB low
region (including all 60 KiB of erased padding), the 550076-byte app,
both signed record pages and the complete 40960-byte running loader.
The probe was used for observation, a reset and bench cleanup. All
Zephyr migration and signed application and loader transfers used BLE.

The signed return restored S140 over Bluetooth, then Legacy DFU restored
the original repeater. USB serial DFU restored the original 2.4.21
loader. A comparison found changes only in the settings volumes. After
restoring those volumes with the probe, a raw 1 MiB flash dump and all
4096 UICR bytes matched the pre-test backup. The original app hash,
loader CRC, radio profile and repeat setting also matched.

### Heltec T096

The T096 began on OTAFIX 2.4.19. Stock pairing did not complete on the
headless Pi. A display build can choose a random PIN on each startup.
USB CLI requested DFU on the stock Companion. The loader and installer
ZIPs went over Bluetooth. A deliberate disconnect after the first 4096
bytes of the signed 550444-byte application resumed at that offset.
The native Companion paired on BlueZ, reconnected at MTU 247, handled
20-byte and 176-byte requests, reported two received LoRa packets and
returned all 40 channel slots. One slot was populated.

The native Companion handed off to Secure DFU via the authenticated
Bluetooth CLI for preview.6 and preview.7. Preview.6 used 244-byte
writes and receipts every eight packets. Preview.7 used 182-byte writes
with periodic receipts disabled. Both restarts kept the pairing, receiver
ID, key ID and 60 KiB of erased flash. No debug probe was attached.

The T096 signed return restored Nordic S140, followed by Legacy
transfers of the stock Companion and 2.4.19 loader. All firmware
transfers used BLE. USB provided power, stock CLI entry and final
verification. The original 8706B8AF350E06C9 application hash, node
name, TX22, repeat off, inactive TempRadio and 910.525 MHz profile
matched. The bench removed its test pairing.

### GAT562 30S Mesh Kit

The first GAT562 30S test kept S140 and the stock 2.4.22 bootloader.
The stock BLE-only target lacks a USB CLI, so the bench initialized
settings with the Full Companion. An early native app enumerated on USB but
never advertised. Its accepted preferences sizes ended at 244 bytes.
The board's stock Full app expects 252 bytes, including the RAK4631
peripheral mode footer. USB DFU installed the corrected native app
without erasing the settings. It paired, read every channel slot, and
reported three LoRa packets. The ARM test now checks the compiled
preference sizes against the loader's board and the packaged app.
It rejected the incompatible binary.

The corrected 550004-byte app entered Legacy DFU from the paired BLE
CLI, installed preview.5 and reconnected with the same bond. Allow for
the MBR copy and USB enumeration. This took 20 seconds on the bench.
The second BLE handoff installed the independent Zephyr receiver.

The signed ZIP contained the same 550004-byte application as the
Legacy ZIP used for the USB correction. Secure DFU transferred it with
182-byte packets and no periodic receipts. The Companion reconnected
without another pairing, reported the expected two IDs and 60 KiB
erased, and entered Secure DFU again over BLE. The signed 40960-byte
preview.6 update completed with 244-byte writes and receipts every
eight packets. On preview.6 the live LoRa receive counter increased
from two to four during the reconnect check. That is a passive RX test.

After the signed return restored S140, Legacy DFU installed the same
native app again. The existing pairing still worked. The authenticated
Companion commanded a Legacy DFU update to stock 2.4.22. It reconnected
and reported 2.4.22, two contacts and one saved channel before handing
off to Legacy DFU for the original repeater. From the first successful
pairing onward all update commands and firmware transfers used BLE.
No debug probe was attached.

The original repeater was reinstalled over Legacy Bluetooth DFU.
The bench verified the original 26D129436D472C30 application hash,
OTAFIX 2.4.22 with CRC 5DC733F2, TX22, repeat off, TempRadio off
and the 910.525 MHz radio profile. The test pairing was removed.
