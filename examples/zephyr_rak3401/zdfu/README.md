# Standalone Zephyr recovery for a MeshCore Companion

For a GP37 repeater, use [temporary Zephyr DFU and S140 restoration](../REPEATER_DFU.md).

For repeatable signed app and bootloader upgrades, see the
[MCZDFU02 profile](README-signed.md). The instructions below describe
the original MCZDFU01 experiment with exact image pins.

Experimental on RAK3401 and Heltec T096 only. Use a USB-accessible bench
unit with a working Companion, initialized settings and a known way back.
Keep the exact original application and loader packages. Do not install on
sealed devices. These local previews have no production release signature.

The [native Companion](../native/README.md) runs one Zephyr Bluetooth
stack. On reset a second, independent Zephyr image can receive firmware
even with the application erased. Its GATT service routes Nordic Secure
DFU operations into OTAFIX's parser and a page writer. The BLE client
uses service `FE59` and a separate address to avoid reusing the phone's
cached Companion or Legacy services. This implements the DFU protocol
and the native Companion transport. It does not implement Nordic's S140
binary interface for arbitrary Arduino, MeshCore or Meshtastic images.

## Flash layout

| Range (end exclusive) | KiB | Use in the matched preview |
| --- | ---: | --- |
| 0x00000-0x01000 | 4 | Nordic MBR, retained |
| 0x01000-0x16000 | 84 | Independent Zephyr Secure DFU receiver |
| 0x16000-0x26000 | 64 | Erased after migration, unallocated |
| 0x26000-0xc8000 | 648 | Native Companion or migration package |
| 0xc8000-0xd2000 | 40 | Staged loader for the MBR |
| 0xd2000-0xd4000 | 8 | Zephyr bonds and settings |
| 0xd4000-0xed000 | 100 | Companion ExtraFS |
| 0xed000-0xf4000 | 28 | Primary LittleFS |
| 0xf4000-0xfe000 | 40 | OTAFIX, including the image descriptor |
| 0xfe000-0x100000 | 8 | MBR parameters and bootloader settings |

The receiver occupies 21 pages in these builds. Check the page count
reported by the [build tool](README-build.md) if rebuilding. The 64 KiB
is outside the receiver. The Companion does not yet offer it as LoRa
storage. The GP37 repeater loader uses a different flash layout.

## Bench sequence

1. [Build and verify one set](README-build.md) for the correct board.
   Confirm the original Companion uses the factory Bluetooth address,
   has Bluetooth enabled and stealth disabled, and meets the
   [storage requirements](../native/README.md#before-testing). Confirm
   the exact DFU model and name before each transfer. Keep power stable.
2. With S140 6.1.1 and a Legacy-capable OTAFIX loader, run
   `start ota legacy` and install `<board>-l3.zip` via Legacy DFU.
   Check that the Companion reports `OTAFIX2.4.23-preview.3`.
3. Run `start ota legacy` again and send `<board>-inst.zip` as an
   application. This replaces the application. The matching loader
   recognizes the complete package, installs the independent receiver
   and erases the remaining S140 pages. Wait for `MC-Z-rak3401` or
   `MC-Z-t096` to advertise. The USB serial port is absent in this mode.
4. Use the [Secure DFU client](README-client.md) with
   `<board>-app.zip`. Pair with the restarted Companion, removing any
   stale client bond first. Verify its identity, loader version,
   settings and connection with the [hardware client](../companion/README.md).
5. To test a loader upgrade, issue `start ota secure` on the paired
   Companion. Transfer `<board>-04.zip` using Secure DFU with
   `--bootloader`. The MBR copies the verified 40 KiB stage. Reconnect
   and check for `OTAFIX2.4.23-preview.4`. Only .3 pins this successor.
6. To return to S140, issue `start ota secure` again. Send
   `<board>-restore.zip` as a Secure DFU application. After copying the
   verified S140 image the loader requests Legacy DFU. Send the original
   board-specific application ZIP over Legacy DFU. Verify it before
   reverting the loader. An old application may overwrite the Zephyr
   bond pages. Forget the Zephyr bond when switching back.

## Failure handling and limitations

The installer and return images each contain a vector page followed by
the entire replacement stack. The loader verifies the complete source
on every boot and retains it throughout the low-flash copy. The Secure
DFU writer leaves the initial vector words erased until it verifies the
image in flash. Interrupted transfers can resume over a new connection
while the receiver still has its session. Start a fresh transfer after
a reset. Recovery times out after 12 minutes of inactivity. If there is
no valid app, the loader starts recovery again.

The authenticated Companion CLI controls entry. Recovery itself does
not use the Companion's pairing keys. The receiver accepts exact digests
for the native application, return image and optionally one successor
loader. The ZIPs use the Secure DFU wire format and are unsigned. This
design cannot accept an arbitrary future release. New pins require a
matched set. Keep the loader with its receiver. Never revert to a stock
loader while S140 is absent.

Run the client, service and flash checks with `python3 -B test_client.py`,
`python3 -B test_service.py` and `python3 -B test/test_storage.py`.
Run `python3 -B test/zdfu_transition_test.py` in the matching OTAFIX
checkout. See the [ARM tests](../native/recovery/README.md#offline-checks)
for the Companion's loader and receiver checks.

## Mercerwood tests

The client was BlueZ on Linux. No iPhone or sealed radio was used.
The physical tests used per-board test packages. Rebuilds can differ
with source paths, build date and tools. Verify the entire set before
use and never mix packages from different builds.

On RAK3401, a USB-installed standard Companion initialized storage on
the former repeater. Legacy Bluetooth DFU installed the first test
loader and receiver. The bench disconnected after one 4096-byte DATA
object and reset the processor. Readback showed erased vectors,
the rest of the first page intact and 16 erased pages below the app.
The independent receiver advertised again with no valid application.

The first complete app reached flash but its final reply was lost and
the settings reader rejected the RAK Full peripheral footer. The USB
1200-baud gesture and a serial application ZIP with the matching
`restore.bin` returned the unit to S140 and Legacy DFU. The corrected
receiver allows 300 ms between local TX completion and disconnect. The
corrected native build reads the 252-byte settings image.

The repeated Bluetooth transfer confirmed all 549492 bytes. The paired
Companion passed v14 checks using 20-byte and 176-byte app starts,
identity across connections, time, battery, radio stats, contacts and
all 40 channel slots. There was one named channel and no contacts.
The Companion entered Secure DFU over its Bluetooth CLI. The receiver
staged preview.4 and the MBR installed it. Reconnection reported the
new version. Independent flash readback matched the complete 40 KiB
loader, application, padded receiver and erased tail. The prolonged
debugger halt for readback interrupted advertising. A bench reset
restored advertising and the saved pairing worked again. The bench
used SWD for observation and resets. Installation used Bluetooth.

After the reset, the paired RAK3401 accepted Secure DFU again. A
155648-byte return package restored S140, and Legacy DFU installed
the original repeater over Bluetooth. The repeater's `start ota`
command opens the application OTA service, so the final downgrade
to the original 2.4.21 loader used USB. Readback showed that only
filesystem pages differed. After restoring those pages with the bench
probe, the full flash and UICR matched the starting backup. The radio
reported the original app hash `912F8ECB65348210` and radio settings.

The T096 had no SWD connection. A USB loader-only upgrade from 2.4.19
to 2.4.22 kept the original application. Two Legacy transfers installed
preview.3 and the receiver. The Secure DFU client disconnected after
the first page, reconnected without resetting the board and resumed
at offset 4096. The final receipt confirmed all 549836 bytes. After
pairing, the native Companion passed both connection checks and accepted
`start ota secure` over Bluetooth. The 40960-byte successor completed
over Bluetooth. The restarted Companion kept its pairing, reported
preview.4 and passed both connection checks again, including all 40
channel slots. The T096 loader check used the Companion's manifest and
CRC validation without an independent memory dump.

The T096 then completed the S140 return, original Companion install
and original loader downgrade over Bluetooth. It reported application
hash `8706B8AF350E06C9`, OTAFIX 2.4.19 and the original radio settings.
Both test pairings were removed from the Linux client. There was no
full flash comparison on T096. Testing covered basic Companion protocol
operations and passive LoRa reception, with no over-the-air transmission
or iOS qualification of the native profile.

The following prefixes identify the exact raw images used for the
successful bench runs. Always use full SHA-256 values for verification.

| Board | Application | Receiver before padding | Loader .3 | Loader .4 |
| --- | --- | --- | --- | --- |
| RAK3401 | `3f7a5c91d807f80e` | `481dcf8b79191f92` | `f909d2fd2e8c5b50` | `031bdc591a76f61c` |
| T096 | `0b012118ef856a8f` | `69c7669bf2e18cee` | `25daeb07709dbe46` | `992b8d7d9119a443` |
