# RAK3401 legacy LoRa application migration

This experimental option on the browser LoRa OTA page targets the Keymind
Cascade no-external-sensors repeater, RAK13302, S140 v6 at 0x26000 and
an in-place OTAFIX loader. Use a direct USB Companion, antennas, stable
power and local USB recovery access. The temporary receiver uses
909.950 MHz, 500 kHz, SF5, CR 4/5 and a 128-symbol preamble. Confirm
that profile and your transmit settings are appropriate before using it.
An interrupted flash apply can require recovery at the device.

The website checks the version string, EndF body length and eight-byte
body hash, board and target before authorizing a single legacy install.
The legacy protocol can only confirm the four-byte package ID and
completed block count. It has no full container hash binding. Only use
this on a trusted link with manual OTA and no signing requirement.
Keep signing enabled on radios that require it. The dedicated route
cannot migrate them.

Use matching saved primary settings on both radios. Turn RX power saving
off on both. Check that the repeater reports manual OTA with hops 0.
Disable its system watchdog and wait at least 90 seconds for the hardware
reset before starting, especially on OTAFIX 2.4. Restore these settings
after verifying the final application.

## Staging

The first package uses the old 608 KiB workspace and a literal detools
stream. The browser needs just the installed identity for that step.
The bootloader still checks the actual old body before erase. Each of
the next five applications to boot is a temporary receiver that can
fetch exactly one patch, with the remaining space filled by pages of the
final application at their final offsets. Only the last install returns
the device to repeater service.

| Install | Output bytes | Package bytes | Staged at | Package ID |
| --- | ---: | ---: | --- | --- |
| 1 | 12288 | 5743 | 0xD2000 | 8A369819, 690BEAFD or F4EE63C6 |
| 2 | 352256 | 342790 | 0x80000 | 0A007320 |
| 3 | 524288 | 178729 | 0xA8000 | 409303DF |
| 4 | 610304 | 91023 | 0xBD000 | 00B2069E |
| 5 | 651264 | 47523 | 0xC8000 | 4FD4C45D |
| 6 | 662072 | 28383 | 0xCD000 | 78B0F40D |

The three first IDs correspond to 1.16.07, 1.16.08 and 1.16.09 respectively.
The final image is the published 1.19.0.2 Reduced OTA application from
86ece2b4, EndF body hash B68553935BB1F91C. Full is too large for the
legacy 696 KiB application and staging region. This is an application
update only. The original loader's limitations still apply to future updates.

Plans are built backwards. Each receiver contains the next manifest,
block hashes and SHA-256 of the next payload. It fills the manifest's
base hash from its own verified EndF. The receiver checks all data before
approving it and asks the installed bootloader to perform the in-place
apply. No application code writes below its own end or at or above
0xD4000. The bootloader still updates its own application validity record.

Normal admin, USB application service and repeating are offline while
the temporary receiver is active. If the sender stops, use Start again
while 1.16 is running, or Resume receiver after the first reboot.
A restarted receiver rechecks staged blocks. The endpoint is verified
over authenticated admin on the saved channel. A completion hint or
an absence of requests is insufficient to declare success.

## Reproduce offline

Build with arm-none-eabi-gcc, newlib-nano, and the existing PlatformIO
CMSIS and Adafruit nRF52 headers. The build script does not invoke PIO
or install anything.

    bash tools/lora_ota/rak3401_migration/build.sh /tmp/rak-build
    cmp /tmp/rak-build/rak3401-migration-v1.b64 docs/_data/rak3401-migration-v1.b64

Extract the ordinary firmware.bin from each original release into one
private directory as 1.16.07.bin, 1.16.08.bin, 1.16.09.bin and reduced.bin.
Use an OTAFIX checkout with tag 0.9.2-OTAFIX2.4. The test exercises the
original loader's apply function against one persistent flash model for
each chain and compares every output byte.

    bash tools/lora_ota/rak3401_migration/qualify.sh /path/to/images /path/to/OTAFIX

The packaged receiver and first package IDs are pinned. Changes require
fresh qualification. Keep this version available for interrupted devices.

## Bench evidence, 24 December 2026

On Mercerwood, the T096 USB Companion ran 1.19.0.2. The RAK3401 ran
1.16.07 and OTAFIX 2.4.21. The browser transport and planner ran under
Node with a serial adapter to the Pi. Radio setup and final channel
selection were done separately. All six packages went over direct LoRa.
After disconnecting and restarting the source in the second transfer,
requests resumed at 18 percent. The elapsed time from starting the
bootstrap to verifying the original peer was about 14.5 minutes.
The repeater answered on 906.525 MHz with the expected final version
and hash. A separate SWD readback matched all 662072 release bytes
and confirmed unchanged MBR, S140 and bootloader code. SWD was used
for the lab fixture, readback and restoration. It is unnecessary to
perform the six installs. The full browser flow was also exercised
with a simulated Companion in Chromium.

The 1.16.08 and 1.16.09 starting releases and the older OTAFIX 2.4
loader were tested with the offline model only. The compiler used for
the published receiver was Arm GNU Toolchain 12.3.Rel1.
