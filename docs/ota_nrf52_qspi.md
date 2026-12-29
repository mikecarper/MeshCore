<!-- meshcore-hosted-doc-link:start -->
<p class="meshcore-hosted-doc-link"><a href="https://mikecarper.github.io/MeshCore/ota_nrf52_qspi/">View this page on MeshCore Docs</a>.</p>
<!-- meshcore-hosted-doc-link:end -->

# nRF52 repeater LoRa OTA with external QSPI

For **MeshCore 1.18.0.1**, use the [firmware picker](firmware_picker.md) to
select the exact application and its matching
[OTAFIX 2.4.12 bootloader](https://github.com/mikecarper/Adafruit_nRF52_Bootloader_OTAFIX/releases/tag/v0.11.0-OTAFIX2.4.12).
The [update guide](ota_user_guide.md) covers the release downloads and transfer
steps. Older profiles below describe existing installations and migration
requirements. Full Companion can serve mOTA files; it normally updates itself
over USB.

Selected nRF52840 repeater builds use their dedicated external QSPI NOR flash as
a raw LoRa OTA staging device. This removes the internal-flash staging conflict:
the complete `.mota` stays off-chip, and the bootloader can use the entire
internal application region while it installs either a full image or an
in-place delta.

This is a matched application-and-bootloader feature. A board merely having an
nRF52840, free RAM, or pins named QSPI is not enough. Both halves must use the
exact flash wiring, and `ota self` must confirm the store and bootloader before
an update is downloaded.

## Switch between two saved firmware builds

On a board with compatible Keymind Cascade firmware, a slot-capable standard OTAFIX bootloader, and enough dedicated NOR flash or usable SD storage, the flasher shows **Dual boot** above **Firmware details** after connection.

1. Choose **Save running firmware to A**.
2. Install the other compatible build using **Update**, reconnect, and choose **Save running firmware to B**.
3. Choose **Restart into A** or **Restart into B**. Leave the storage in place and the radio powered while it copies and verifies the image. Reconnect to see which slot is running.

Both builds must use the same board and flash layout. The two slots share the radio's settings and identity. On removable storage, use the same card for both builds. An erase or filesystem reset can remove the slot catalog.

From the running app’s [local command line](cli_commands.md#select-the-next-application-slot-nrf52), enter `set boot.slot app0` for A or `set boot.slot app1` for B. Use `get boot.slot` to check the running and next slot, then `reboot` when ready.

If the application cannot start, a standard OTAFIX bootloader with DFU slot selection can restore a saved build directly. Select the idle USB DFU port, open **Advanced options & troubleshooting → Start firmware from USB DFU**, and choose A or B. On boards with a supported user button, four quick press-and-release taps within two seconds select B while DFU is idle. Keep power connected until the application starts.

### Check and reserve storage

With a supported Full Companion build, open **Dual boot** and choose **Check storage**. This reads the radio. Choose **Reserve two slots** to set up storage, then save the running build. Switching requires the matching standard OTAFIX build with support for the installed storage. The application also exposes these actions as `ota slots check` and `ota slots setup`.

- **T1000-E.** Setup verifies the 8 MiB flash chip and reads it in full before claiming an erased device. Existing data, including a SoftRF disk, or a failed read blocks setup. The new layout sizes each slot from the compressed running image with 12.5% growth allowance, rounded up to a 4 KiB erase boundary within the supported limits. A third extent protects both saved builds during replacement. A build too large for the reserved space is refused. Existing raw slot layouts remain readable.
- **MeshTracker X1 and supported CustomLFS boards, including XIAO nRF52840 and Sense.** Setup checks free space in the radio’s mounted LittleFS volume and creates files there. Contacts, channels and other existing files stay in place. Saving a compressed image returns unused blocks to the filesystem. Replacing a saved image requires enough temporary space to keep its previous copy until the replacement verifies.

On T1000-E Full Companion, the [Reader](companion_radio_full.md#where-reader-stores-your-books)
can initialize this layout on its first upload to a blank chip. The first
8 KiB remain reserved for the firmware header. A separate 4 KiB Reader label
precedes the book filesystem, which ends before the first of the three
firmware areas. This gives Reader just under 5 MiB with the original fixed
slots and more with smaller compressed slots, before filesystem overhead.
Opening the library alone leaves the chip unchanged. A failed mount or
unknown data never triggers an automatic reformat.

## Tracker LoRa updates

X1 Repeater and Room Server and the T1000-E LoRa Repeater, Room Server and
Sensor builds automatically use external LittleFS v1 for approved application
updates when the bootloader advertises `MCX1OTA1` or `MCT1OTA1` for the
correct board. Check `ota qspi` for `QSPI LittleFS` and `ota self` for
`QSPI store:1024K`. This is a per-file ceiling. Leave spare space for
filesystem metadata and rewrites.

On X1, `/.meshcore-update.mota` shares the existing volume. On T1000-E
the file shares the Reader volume and stays below the three raw firmware
extents. An erased T1000-E initializes with three 1 MiB extents. Unknown
nonblank media is refused. Keep the update file reserved for the receiver.
Older loaders use the internal delta path. Bootloader self-updates stay
internal on both boards. After a failed transfer, `ota cancel` clears the
receive slot and checks the installed tracker's full-image capability
again. Use `ota ls` to refresh the available updates before retrying.

On the Mercerwood bench, both trackers installed a signed full application
and a 12 KiB delta over LoRa with OTAFIX 2.4.23. The X1 retained its
existing files, including two saved firmware images. The T1000-E retained
a Reader test file and a saved image in the raw slot. After a manifest
timeout, the T1000-E accepted the same full image without rebooting between
cancellation and retry. Power interruption and A/B rollback were outside
these tests.

## Saved image storage

Both A and B can use fast DEFLATE on compatible bootloaders. Each 2 KiB block is compressed independently. Incompressible blocks stay raw. The radio verifies the original bytes on readback. Each build must still fit in internal flash at its original size to run.

- On a mounted 2, 4 or 8 MiB CustomLFS volume, the filesystem allocates files under `/mc_fw_slots`. Setup requires space for two full reservations and metadata. A failed upload can reuse its own scratch file. It cannot replace either saved image before verification.
- On dedicated raw NOR, firmware checks the proposed extent for erased bytes and writes a 4 KiB ownership page before the image. It refuses unknown data and checks for LittleFS before using raw space. Use the matching storage profile. An erased extent alone cannot identify every possible third-party filesystem.
- On supported SD cards, the firmware requests contiguous files and records their locations. Keep the same card installed. The bootloader uses the saved map and verifies the image before replacing the app.

## Supported repeater families

QSPI staging is enabled for explicitly matched repeater-role environments
(and RS232 bridge variants that directly inherit one of those repeater targets)
on these currently matched families:

- Seeed XIAO nRF52840 and XIAO nRF52840 Sense modules, including the
  `Xiao_nrf52`, SolarXiao 30S/33S, and XIAO-module Ikoka handheld, Nano, and
  Stick repeaters
- original LilyGo T-Echo and the T-Echo Lite LoRa OTA profile
- Elecrow ThinkNode M1 and M6
- Seeed Wio Tracker L1
- Seeed SenseCAP Solar Node P1
- [Nordic PCA10056 with SX1262MB2DAS shield](../examples/zephyr_rak3401/S140_PACK.md#nordic-pca10056)
  for application OTA on the 8 MiB MX25R6435F. This profile has passed
  build checks and still needs a hardware test.

### Existing dedicated RAK layouts

Current RAK installations use the board-specific adaptive OTAFIX 2.4.12 image
and the matching firmware from the picker. The dedicated application and
bootloader pairs below describe older storage identities. They are not separate
normal OTAFIX 2.4.12 downloads. Moving one to the adaptive profile requires the
matching local identity migration; do not substitute a current bootloader into
an older pairing.

- RAK4631 with a RAK15001 in WisBlock sensor slot C, using the dedicated
  `RAK_4631_repeater_rak15001_slot_c_lora_ota` application and matching
  `wiscore_rak4631_board_rak15001_slot_c` OTAFIX bootloader
- RAK4631 with an externally wired Winbond W25Q16JV breakout on RAK19007,
  using `RAK_4631_repeater_w25q16_lora_ota`
- RAK3401 with its RAK13302 1 W radio and the same externally wired W25Q16JV
  breakout on RAK19007, using
  `RAK_3401_repeater_rak13302_w25q16_lora_ota`

### Other boards and roles

Heltec T114 is intentionally not in this list. Its public V1, V2.0, and V2.1
schematics show U9 (MX25R1635F) as an optional QSPI footprint, so standard T114
application and bootloader targets do not assume that external NOR is populated.

The XIAO-module derivatives use the matching XIAO or XIAO Sense OTAFIX
bootloader shown by the module's `INFO_UF2.TXT`. Do not substitute a similar
bootloader for a board with different QSPI pins. For example, the T-Echo Card
and T-Echo Lite have different flash wiring and are not enabled by the original
T-Echo target.

Companion builds are intentionally excluded. Some companion targets use the
same external QSPI as a LittleFS message/data store, where raw OTA staging
would corrupt the filesystem; other companions simply do not assign that chip
to OTA. Dedicated `*_room_server_lora_ota` environments also enable raw QSPI
staging with their own exact role identity and matched bootloader layout.
For Ikoka, these cover the Handheld E22-30 and Nano/Stick 22, 30, and 33 dBm
variants. The legacy `*_room_server` environments retain their internal-flash
layout and a different OTA target identity; use the matching wired installation
and bootloader migration procedure before switching to a QSPI Room image.
Sensor and KISS roles do not gain QSPI staging from these recipes.

### RAK15001 placement and module conflicts

[RAK15001](https://docs.rakwireless.com/product-categories/wisblock/rak15001/datasheet/)
is a 2 MiB GD25Q16C **standard SPI** module, not a quad-I/O flash. The dedicated
RAK4631 target uses the nRF52840 QSPI peripheral in its single-data-line
FAST_READ/page-program modes at 8 MHz and accepts only the module's exact
`C8 40 15` JEDEC ID. `ota self` reports `QSPI store:2048K` only when the
expected module responds. An empty slot or a different SPI device reports
`QSPI store:ERR 0K`, and install is refused.

The module is electrically usable in sensor slot A-D because those slots share
the SPI signals and RAK15001 has onboard 10 kOhm pull-ups on WP# and HOLD#.
The supported MeshCore/OTAFIX combination nevertheless requires **slot C**. It
is the placement that remains safe when a
[RAK12501 GNSS](https://docs.rakwireless.com/product-categories/wisblock/rak12501/datasheet/)
is fitted in either of its supported slots, A or D: slot C avoids the GNSS
PPS/reset nets on IO1/IO2 and IO5/IO6. In particular, GPS in A plus flash in B
would share IO1/IO2 through the modules' auxiliary pins.

Only one device that uses the shared WisBlock SPI chip-select may be fitted.
Do not combine this target with RAK13800 Ethernet, RAK15002 SD, or another SPI
module. RAK13800 and RAK15001 cannot coexist because they use the same SPI
chip-select. Update a RAK13800 Ethernet build locally over USB using the
release's **Manual UF2** or **Serial DFU (.zip)** download; it cannot use this
RAK15001 LoRa-OTA staging target.

RAK3401 with RAK13302 remains incompatible with **RAK15001**. The 1 W radio
uses the same WisBlock SPI clock/data pins **and the same chip-select** as
RAK15001. Firmware cannot independently select or detect those two chips, so a
stock RAK3401 + RAK15001 assembly cannot provide reliable OTA staging without
a hardware chip-select rework. This restriction does not apply to the
separate-CS W25Q16 wiring below.

<a id="one-w25q16-wiring-for-rak4631-or-rak3401--rak13302"></a>

### One W25Q16 wiring for RAK4631 or RAK3401 + RAK13302

An external Winbond W25Q16JV breakout can remain attached to a RAK19007 while
the core is changed between RAK4631 and RAK3401 + RAK13302. It shares only the
WisBlock SPI clock/data nets and has its own chip-select on AIN1:

| W25Q16 breakout | RAK19007 connection | nRF52840 / Arduino pin |
| --- | --- | --- |
| `CLK` | IO connector pin 26, `SPI_CLK` | P0.03 / `3` |
| `DO` / MISO | IO connector pin 27, `SPI_MISO` | P0.29 / `29` |
| `DI` / MOSI | IO connector pin 28, `SPI_MOSI` | P0.30 / `30` |
| `CS` | J11 `AIN1` | P0.31 / `31` |
| `VCC` | J12 `VDD` | regulated 3.3 V |
| `GND` | J12 `GND` | ground |

Fit a physical approximately 10 kOhm pull-up from `CS` to J12 `VDD`. That
keeps the flash deselected during reset, bootloader entry, and a core-module
swap. Power the breakout only from J12 `VDD`; **never use J11 `VBAT`**, which
can exceed the flash's supply rating. The six-pin breakout does not expose
WP#/IO2 or HOLD#/IO3; do not add nRF IO2/IO3 wiring. A breakout with an onboard
power LED works, but that LED draws continuously and is undesirable for
low-power or solar operation.

This arrangement consumes no WisBlock sensor slot. However, `SPI_CLK`,
`SPI_MISO`, and `SPI_MOSI` are not available on the easy 2.54 mm J10/J11/J12
headers. Those three signals require a short underside-pad tap or a suitable
IO-connector interposer at pins 26-28. J11 and J12 alone are not sufficient.

GPS remains supported in sensor slot A. RAK12500 uses I2C, while RAK12501/L76K
uses UART plus its auxiliary control signals; neither uses the shared SPI
clock/data bus. On RAK4631 the built-in SX1262 has a separate private SPI bus.
On RAK3401 the RAK13302 and flash share clock/data, but have independent
chip-selects: RAK13302 NSS is P0.26 and flash CS is P0.31. The matched firmware
holds the radio NSS high while it temporarily hands the bus to the flash, then
restores the radio SPI interface.

The breakout target accepts only a 2 MiB W25Q16 with JEDEC ID `EF 40 15` and
runs it at 8 MHz in standard single-data-line SPI mode. A substituted W25Q32,
W25Q64, or W25Q128 fails closed instead of being treated as the OTA store.
Use the complete application/bootloader identity row that matches the fitted
core:

| Core and radio | PlatformIO environment | MOTA hardware identity | OTAFIX board / DFU device name |
| --- | --- | --- | --- |
| RAK4631 built-in SX1262 | `RAK_4631_repeater_w25q16_lora_ota` | `RAK4631_W25Q16` | `wiscore_rak4631_w25q16` / `4631_W25Q16_DFU` |
| RAK3401 + RAK13302 1 W | `RAK_3401_repeater_rak13302_w25q16_lora_ota` | `RAK3401_RAK13302_W25Q16` | `wiscore_rak3401_rak13302_w25q16` / `3401_W25Q16_DFU` |

The physical flash wiring is identical, but the two application and
bootloader pairs are not interchangeable.

### Header-only W25Q16 wiring for the unified RAK images

The unified RAK repeater images and matching OTAFIX 2.4.12 adaptive bootloaders
also support a W25Q16 through the RAK19007 2.54 mm headers. This arrangement
does not need an IO-connector interposer or underside SPI solder points:

| W25Q16 breakout | RAK19007 header | nRF52840 / Arduino pin |
| --- | --- | --- |
| `CLK` | J10 `TX1` | P0.16 / `16` |
| `DO` / MISO | J10 `RX1` | P0.15 / `15` |
| `DI` / MOSI | J11 `IO1` | P0.17 / `17` |
| `CS` | J11 `AIN1` | P0.31 / `31` |
| `VCC` | J12 `VDD` | regulated 3.3 V |
| `GND` | J12 `GND` | ground |

Keep the approximately 10 kOhm `CS`-to-`VDD` pull-up. This mapping gives up
the UART1 GPS and PPS pins while the flash is fitted. The unified firmware
detects the exact `EF4015` device before GPS discovery and leaves I2C sensor
pins `SDA` and `SCL` available. RAK4631 can still use its UART2 bridge; its
UART1 bridge is unavailable with header flash. RAK3401 retains its 1 W radio
and shared sensor/radio power rail. Do not substitute `SCL` for flash clock or
use `SWCLK`, which is the debug clock. The older dedicated W25Q16 images above
expect the WisBlock SPI connector wiring and do not use this header mapping.

Unified RAK4631 receivers use the flash ID found during pin discovery to
select OTA storage on an idle pass after startup. With a compatible loader,
`get storage.layout` shows the selected medium, physical size and ID, for
example `ota=W25Q16 header medium=qspi staged=0 qspi=2048K id=EF4015`.
Run `ota storage` for a live read and `ota self` to check loader support.
Automatic NOR selection leaves an inserted RAK15002 card, an occupied SPI
bus and an existing OTA transfer alone.

#### RAK4631 radio startup

The SX1262 uses a private SPI bus. If initialization fails, the RAK4631
releases that controller and pulses the radio reset line for 50 ms. After
three failures the repeater keeps USB up and waits 60 seconds before retrying.
The normal CLI starts only after radio initialization succeeds.

On the USB log, `SX1262 reset=1 busy_seen=0 busy=0 miso_pullup=0` means
reset read high, no BUSY pulse was observed in the first 12 ms, and MISO
read low with chip select high and a weak pull-up enabled. A short BUSY
pulse can be missed. If this pattern persists, check the core connector
and radio supply. The [RAK4631 schematic and pinout](https://docs.rakwireless.com/product-categories/wisblock/rak4631/datasheet/)
identify P1.05 as antenna switch power. The reset leaves the radio supply
and the WisBlock peripheral rail on.

## One-time prerequisite

For a new 1.18.0.1 installation, install the exact normal OTAFIX 2.4.12 profile
shown by the [firmware picker](firmware_picker.md), with its required
SoftDevice. QSPI support first appeared in earlier previews; a version number
alone does not confirm the flash wiring or storage capability. The application
refuses the install handoff when the bootloader does not advertise matching
QSPI support.

For an existing dedicated W25Q16 application, its original matched loader is
`wiscore_rak4631_w25q16`
(`DEVICE_NAME=4631_W25Q16_DFU`) for RAK4631, or
`wiscore_rak3401_rak13302_w25q16` (`DEVICE_NAME=3401_W25Q16_DFU`) for RAK3401
plus RAK13302. Those names identify the historical pairing, not new normal
2.4.12 downloads. Use the release's exact recovery bridge and a local migration
when moving to the current adaptive firmware/bootloader pair. Do not substitute
the RAK15001 bootloader or swap the two dedicated W25Q16 bootloaders merely
because the base-board wiring is the same.

For a historical first migration from the ordinary `wiscore_rak4631_board`
bootloader to `wiscore_rak4631_board_rak15001_slot_c`, use Nordic serial DFU or a compatible
BLE DFU client with the exact slot-C OTAFIX **combined bootloader + SoftDevice
DFU package** (or use SWD), then reinstall the slot-C MeshCore application. The
release filename has this form:

```text
wiscore_rak4631_board_rak15001_slot_c_bootloader-<OTAFIX-version>_s140_6.1.1.zip
```

Do not copy the slot-C bootloader-update UF2 onto the stock UF2 drive. The
stock loader is bound to `DEVICE_NAME=4631_DFU`, while the slot-C image is bound
to `4631_15001C_DFU`, so that UF2 is intentionally rejected. After the one-time
DFU/SWD migration, later canonical slot-C bootloader UF2 files work normally.
The combined OTAFIX package above is not the MeshCore application's Serial DFU
`.zip`; an application package does not migrate the bootloader.

After installing the repeater application, check:

```text
get bootloader.ver
ota self
ota status
ota qspi
```

A ready RAK15001 target reports all of the following:

```text
QSPI store:2048K
bootloader: QSPI apply OK
bl:QSPI
QSPI jedec=C84015 size=2048K sr1=00 stage=jedec
```

A ready external W25Q16 target instead identifies the Winbond part:

```text
QSPI store:2048K
bootloader: QSPI apply OK
bl:QSPI
QSPI jedec=EF4015 size=2048K sr1=00 stage=jedec
```

Other supported boards can report a capacity different from 2048K; the
RAK15001 and W25Q16 targets must report exactly 2048K and their respective
exact JEDEC IDs. `QSPI store:ERR 0K`, `NO QSPI`, or `bl:NO-QSPI` means the flash
wiring, flash power, chip-select pull-up, application, or bootloader does not
match. Do not start an install in that state.

`ota qspi` is a read-only diagnostic probe available on QSPI OTA builds. It
reports the exact JEDEC ID, status-register byte, last store stage, and the
first latched storage error. Run it after an immediate `storage error` before
starting another pull; later capacity probes preserve that failure detail.

## Capacity and package types

The store reads the JEDEC capacity at runtime and accepts supported 1 MiB
through 16 MiB devices using 24-bit addressing. QSPI capacity is not the final
firmware limit. The reconstructed application, including its 56-byte `EndF`
trailer, must fit its build's linked application region:

| SoftDevice layout | Application region | Maximum image |
| --- | --- | --- |
| S140 v7, boot-update-capable XIAO module | `0x27000..0xE0000` | `0xB9000` (757,760 bytes) |
| S140 v7, app base `0x27000` | `0x27000..0xED000` | `0xC6000` (811,008 bytes) |
| S140 v6, app base `0x26000` | `0x26000..0xED000` | `0xC7000` (815,104 bytes) |

The XIAO limit is deliberately 52 KiB smaller. Its linker and post-link record
cap every ordinary application at `0xE0000`; OTAFIX reserves
`0xE0000..0xEA000` as a 40 KiB self-update scratch bank, with the remaining gap
left unused before InternalFS. Full and delta application packages for these
targets derive their effective application end from that `0xE0000` record and
are rejected if their reconstructed image or detools geometry crosses it.

A full package needs only the new raw `firmware.hex` or non-merged application
image. An in-place delta still needs the exact image currently running. The
automation uses a conservative `0xC6000` detools workspace for external nRF52
staging so one package setting is safe for both layouts.

For online automation, QSPI is detected from `ota self` or `ota status`. For
offline preparation, identify it explicitly:

```bash
./tools/lora_ota/lora_ota.sh ./release.zip target-name \
  --prepare-only \
  --platform nrf52 \
  --nrf-qspi \
  --target-id 12345678 \
  --target-hw Xiao_nrf52
```

Use the real target ID and hardware identity from the destination. A ready
full `.mota` normally uses that target ID for discovery and routing. An
operator can deliberately override the routing target for a role change, so
`target_id` is not an apply-time safety assertion; the destination still
enforces the package's hardware identity before approval.

## Explicit XIAO bootloader updates over LoRa

The installed and replacement bootloaders must have matching board IDs and
names. This preserves the installed XIAO or Sense bootloader type. It cannot
determine the physical module if its bootloader was previously replaced with
the wrong type. Ordinary application firmware OTA is unchanged.

This section documents the deployed XIAO raw-QSPI layout. Curated nRF52840
targets without external staging use a separate internal-flash layout with the
same explicit operator safety model; see
[nRF52 bootloader updates over LoRa](ota_nrf52_bootloader_update.md).

Bootloader delivery is available only when all of these are already true:

- the application is an `OTA_QSPI_BOOTLOADER_UPDATE` XIAO-module repeater build
  linked below `0xE0000`;
- `ota bootloader` shows a CRC-valid installed `XIAO_DFU` embedded identity for
  board ID `28860044` (base) or `28860045` (Sense);
- the installed OTAFIX marker reports ABI 3 or newer and both QSPI (`0x04`) and
  boot-update (`0x08`) capability bits;
- the package is the exact signed v3/40-KiB/1-KiB-block profile for that board,
  and its signer is already in `ota key`'s trusted allowlist.

This is not part of normal automation. Bootloader catalog rows are labelled
`bootloader`; even a capable node never autofetches or autoinstalls them, and
ordinary `ota install` rejects them in every application backend. The
`tools/lora_ota` deployment runner accepts a verified v3 package only with
`--no-install`; it transfers and verifies the package, then leaves activation
to the explicit command below:

```text
ota ls
ota pull <MID8> flash
# wait for ota status to report the same bootloader download as ready
ota bootloader
# copy the exact mid= and hash= values printed above
ota bootloader install <MID8> <HASH16>
```

The pull command is only transport intent; it does not authorize an install.
The final command must reproduce both the complete staged manifest ID and the
first eight bytes of its signed image hash. Before approval the application
again checks package/root/payload/image hashes, Ed25519 signature and trusted
allowlist, exact signed `XIAO_BL_...` ID, installed and incoming embedded
  manifest/CRC/name/board identity, vector table, ABI-3 QSPI+boot-update marker,
  and the adjacent CRC-covered `BLM2`/`SOFT` continuity extension at the exact
  final-image offset `0x9FB4`. The embedded
  boot version must equal the signed outer package version, the SoftDevice
  family/FWID/application base/layout ABI must match the running platform, and
  a successor to installed BLM2 must be strictly newer. Low-byte-zero and
  all-ones versions are invalid. Remote rollback is refused; use local DFU/SWD.

After the reply drains, GPREGRET `0x6B` and GPREGRET2 `0x51` enter the special
OTAFIX path. `APRV` carries the app's signature/allowlist and explicit operator
authorization decision. OTAFIX independently rechecks the strict structure,
identity/capabilities, vectors, payload SHA, embedded CRC, and copy hashes
before using the reserved scratch bank to replace its own `0xF4000..0xFE000` region. The running
application remains preserved; a rejected candidate returns to it unchanged.
Post-reboot `ota status` reports bootloader-update diagnostics as `blup:C0` to
`blup:CF` (`blup:C8` is success), separately from ordinary application `blrc`.

This feature cannot update a stock or old bootloader that lacks the capability
marker: perform the first exact-board combined bootloader+SoftDevice migration
over USB/BLE DFU or SWD. Do not attempt to bootstrap it with a v3 package.

## Storage ownership and recovery

The QSPI store is raw, not a file inside LittleFS. It owns the flash from
offset zero, erases 4 KiB sectors as blocks arrive, writes data before progress
metadata, and verifies every programmed page. A previously interrupted
download is reopened only when its header and trailer are valid; every claimed
block is re-hashed before it is trusted. Between a probe, transfer operation,
or checkpoint, firmware puts the NOR into deep power-down, deactivates the nRF
QSPI peripheral, and turns off a board-provided flash power-enable pin. The
next operation powers the chip, shifts the NOR's `0xAB` wake command over GPIO,
then activates the nRF QSPI peripheral and identifies the flash. Waking it
before peripheral activation is required because a flash in deep power-down
ignores the activation traffic itself. Merely running `ota self` therefore does
not leave QSPI drawing active-mode current or prevent the following operation
from reactivating it.

Installing a QSPI repeater build over a former companion build therefore
repurposes the external flash and destroys companion filesystem data as OTA
sectors are written. Back up anything important first. Returning to a companion
build may require formatting its external data store.

Before changing internal application flash, the application verifies package
integrity, hardware identity, signature policy, and bootloader capabilities.
The target ID selects discovery/fetch routing and can be deliberately
overridden; it is not a second hardware gate. The bootloader then verifies a
full payload before its first application erase. For a delta, the application
rejects invalid detools geometry before approval and the bootloader independently
repeats the base and geometry checks before applying it.
It clears the one-shot approval marker before invalidating the running image.
If power is lost after application writes begin, the bank remains invalid and
OTAFIX enters USB/BLE recovery rather than booting a partial image.

See [Easy firmware updates over LoRa](ota_easy.md) for the transfer commands and
[the OTA protocol](ota_protocol.md) for the container and handoff details.

## Experimental RAK15002 SD archive (source-only)

`RAK_4631_repeater_rak15002_sd_seeder_only` is an optional RAK4631 repeater
with a RAK15002 in the base board's IO slot. It keeps the reduced sensor/GPS,
OLED and BLE recovery features. It automatically caches up to **16** complete
peer `.mota` files on SD and serves them after reboot; the card also retains
interrupted captures for verified resume. It is not an ordinary OTA receiver
and is excluded from automatic Full/Reduced receiver releases. This profile
has host regression/build checks but **has not been physically tested with
a RAK15002**.

The [official RAK15002 datasheet](https://docs.rakwireless.com/product-categories/wisblock/rak15002/datasheet/)
specifies connector pins 25/26/27/28 for CS/SCK/MISO/MOSI, pin 38 for
active-low card detection (IO6), and pin 5 for unswitched 3V3. On the RAK4631
these SPI signals map to Arduino GPIO 26/3/29/30. A separate SPIM2 object at
4 MHz accesses SD; global SPI/SPIM3 remains dedicated to the radio. This exact
SD module does not need the GPS-only switched sensor rail held on. The card's
3V3 supply is not software-switchable, so its idle current remains a hardware
consideration. Card detection is not driven by this profile; absent or failed
media reports an archive error and is retried without blocking USB startup.

Do not combine this profile with RAK13800 Ethernet, RAK15001, or another
external SPI/QSPI module. Compile-time guards reject the known conflicting
firmware combinations; software cannot identify every physically connected
module. Use a FAT/exFAT card supported by the pinned SdFat library. Existing
files outside `/mota` are left alone; automatic capture reserves 8 MiB free
space for manual staging/work rather than filling the card.

Use `ota cache` for status, `ota cache off` to stop new captures (existing
files still seed), `ota cache on` to resume, and `ota announce` to advertise.
Source-only means `ota install`, bootloader installation, and `ota dev` apply
are disabled even if the installed bootloader supports SD. No RAK15002 SD
bootloader handoff is claimed. Update this trial firmware over USB/BLE; normal
RAK4631 receiver targets and MeshTower SD self-update are unchanged.

## SenseCAP Solar P1 and P1-Pro application updates

### Bluetooth DFU activation on older OTAFIX bootloaders

Bluetooth transfer and activation finish in separate steps. OTAFIX 2.4.10
validates the received image before saving the flash record that marks it
bootable. If the SoftDevice times out while erasing the settings page for
that save, the bootloader resets with the application still marked invalid.
The flasher can already have reported a completed transfer. The node can
then return to DFU.

Host fault injection used the tagged bootloader and flash-storage code with
published Full and Reduced 1.19.0.1 Repeater binaries as test data. Each
normal activation completed. A single injected SoftDevice flash error during
the boot-settings erase produced these results:

| Bootloader source tags | SenseCAP P1 profile in source | Result after the injected erase error |
| --- | --- | --- |
| Adafruit 0.9.2 OTAFIX 1.2-BP1.1/BP1.2 and 2.1-BP1.2 | No | Faults with the new application settings absent |
| Adafruit 0.9.2 OTAFIX 2.2-BP1.3, 2.4, and 2.4.1 previews 1–15 | Yes | Faults with the new application settings absent |
| Adafruit 0.11.0 OTAFIX 2.4.2–2.4.12, including 2.4.6 and 2.4.9 | Yes | Faults with the new application settings absent |
| Adafruit 0.11.0 OTAFIX 2.4.13–2.4.14 | Yes | Retries and commits valid application settings |

The 0.9.2 1.2-BP1.1 tag shares the relevant source with BP1.2. Preview tags
4–14 share it with preview 3. Those results follow from exact source matches.
The 0.9.2 2.4/2.4.1-preview and 0.11.0 2.4.2–2.4.12 save flows can also
reach a vector-only boot fallback after a later write error. That fallback
does not establish a valid settings record. The host simulation verifies
settings commit behavior. It does not establish physical board compatibility
or the cause of the reported unit's failure. The 2.4.10 QSPI LoRa apply code
separately reconstructed the published full and delta packages.
[OTAFIX 2.4.13 flash retry change](https://github.com/mikecarper/Adafruit_nRF52_Bootloader_OTAFIX/blob/v0.11.0-OTAFIX2.4.13/changelog.md)

Keymind leaves Bluetooth `start ota` available on older versions, including
for an exact-board bootloader update. A reported SenseCAP node recovered after
its bootloader was updated over Bluetooth from 2.4.10 to 2.4.14. Check the
installed bootloader with `get bootloader.ver`, then check that the application
actually starts with `ver` after updating. A completed transfer alone does
not prove that activation finished. Application-only images keep the installed
bootloader.

If the unit remains unresponsive, attach USB data and double-press RESET,
then reinstall the matching SenseCAP Solar application. OTAFIX 2.4.13 and
later address this flash-save failure mode. The 1.19.0.1 application can
activate on older bootloaders when the flash save succeeds.
[Seeed's USB recovery procedure](https://wiki.seeedstudio.com/get_started_with_meshcore_solar_node/)

To keep the installed bootloader, use one of these application-update paths:

- **Local USB UF2 or serial DFU:** The 2.4.10 bootloader saves application
  settings through direct NVMC writes on its non-Bluetooth path. Enter USB DFU
  with two RESET presses and install the matching SenseCAP application image.
- **LoRa/QSPI OTA:** If the running Keymind firmware and installed bootloader
  report support for the exact SenseCAP target, the 2.4.10 QSPI apply path
  commits settings through direct NVMC writes. This avoids the Bluetooth
  SoftDevice flash operation tested above. The 2.4.10 installer has no
  automatic rollback if the new application fails to start. Check that the
  application returns with `ver` after installation.
- **Bluetooth DFU retry after a failed activation:** If the application has
  not started and the bootloader still advertises DFU, resend the same
  matching application ZIP once and verify that the application starts.
  A successful transfer indication alone is insufficient.

These paths can recover or bypass a transient flash-save failure. Application
firmware cannot add retries to the old bootloader's Bluetooth flash handler
after control has passed to that bootloader.

## Building a Unified RAK delta with external flash

The [LoRa OTA helper](lora_ota_automation.md) checks the live `ota self`
reply for a positive QSPI capacity and `QSPI apply OK` before using that
space for an in-place delta. For example, `QSPI store:2048K` selects
`--rak-qspi-kib 2048` in [motatool](https://github.com/mikecarper/motatool).
Use the value reported by that radio. Both images must be for the same
Unified RAK4631 or RAK3401 and contain adaptive storage layout records.
The tool reserves an internal journal page and space in external flash for
the running image. Internal-only receivers keep the normal flash and RAM
checks. Use the [pinned tool](lora_ota_automation.md) for this option.

## Automatic rollback on canonical RAK4631 receivers

The combined RAK4631 OTAFIX bootloader with rollback support lets the receiver
save its running application to the detected W25Q16, RAK15001, or RAK15002
before applying an update. A trial-aware update must confirm a healthy boot.
If it stalls before confirming, the hardware watchdog restarts the board and
OTAFIX restores the saved image. `ota status` reports `blrc:AC` after recovery.

Keep the last 4 KiB page below InternalFS (`0xEC000`) outside the in-place
workspace. The browser reserves it for adaptive RAK4631 QSPI updates. The
receiver refuses an external install on a rollback-capable bootloader if it
cannot save the prior image and record the trial. An older bootloader can
still install an update using its existing apply path. OTAFIX 2.4.12 and
2.4.13-preview.1 predate rollback support on the combined RAK4631 bootloader.

## Optional RAK15002 storage in canonical RAK4631 images

This is a separate **STORE** path, not an expansion of the older
`RAK_4631_repeater_rak15002_sd_seeder_only` CACHE-only experiment above. It is
limited to the canonical RAK4631 Full/Reduced LoRa-OTA receiver roles
(repeater, room server, Ethernet room server, and sensor) and to
`RAK_4631_companion_radio_full`. Existing exact-NOR identities, non-OTA roles,
and the CACHE-only seeder retain their previous storage contracts.

The receiver and Full Companion use the same optional card hardware, but not
the same update authority:

| Image type | RAK15002 role | Local firmware install from that card |
| --- | --- | --- |
| Canonical RAK4631 receiver | Adaptive application staging, plus the retained mOTA archive/source | Only a trusted, signed **application** package, after bootloader capability checks |
| `RAK_4631_companion_radio_full` | Cache and serve peer `.mota` files and save running builds in A/B slots | Switch between saved builds over local USB or paired Bluetooth with a slot-capable bootloader and a fitted RAK15002. LoRa remains source-only. |
| `RAK_4631_repeater_rak15002_sd_seeder_only` | Historical strict cache/source-only profile | Never |

The receiver chooses the card only during real OTA/cache work, not at boot or
while merely reporting status. With no card it retains its existing qualified
internal/NOR selection. With a card fitted, the firmware deliberately does
**not** probe NOR as a fallback, even if the card, filesystem, or installed
loader is unsuitable: both devices use CS26, so issuing a NOR probe could
clock the card. RAK15002 card-detect is active-low WisBlock IO6 (Arduino pin
10), not Arduino pin 6; the SD bus is SPIM2 at 4 MHz on 29/3/30 with CS26.

The new STORE path accepts **FAT16/FAT32 only**. It deliberately uses the
smaller FAT-only SdFat types to fit the RAK4631 flash budget and reduce its
RAM use; an exFAT card is not a supported STORE volume. This restriction does
not change the historical CACHE-only RAK15002 seeder or MeshTower SD profiles,
which retain their existing `SdFs`/`FsFile` (FAT/exFAT) behavior.

### Receiver bootloader prerequisite and update flow

The normal OTAFIX 2.4.12 `wiscore_rak4631_auto` image includes the authenticated
RAK15002 SD application handoff while preserving internal/NOR support. It is
published, but **physical RAK15002 card, interruption and power-cut
qualification is still pending**. Check the release's qualification limits
before using this storage path.

The receiver requires the supplemental `MOTASDRA` application capability;
neither the `auto` filename nor a version string is sufficient. A stock or
older loader without that record refuses SD apply. Install the exact normal
profile locally, or update an already compatible installation through the
[signed bootloader path](ota_nrf52_bootloader_update.md). Historical
`4631_AUTO_DFU` and dedicated external-storage identities require their matching
local recovery bridge before moving to the normal `4631_DFU` image. The first
SD-capable loader cannot be bootstrapped from the SD card.

The supplemental capability is application-only: an SD card never authorizes
a bootloader update. Existing qualified internal bootloader-update behavior is
separate and still applies only to its exact package and loader identity. The
Full Companion's archive/source feature never installs firmware locally, so it
does not need this SD-apply bootloader capability.

With the matching capability confirmed, the explicit application flow is:

```text
ota status
ota ls
ota pull <MID8> flash
# wait for `ota status` to show the same fetch as ready
ota install
```

`ota cache` manages the card-backed archive/source (`ota cache off` stops new
captures; retained files can still seed). `ota storage` and `ota self` report
the selected backend and loader state, but they intentionally do not force a
removable-media probe at startup. With the matching loader present, a
card-backed receiver reports `SD store` and `authenticated SD apply OK`; before
then, a missing supplemental capability, unsigned application, incompatible
media, or a busy store fails before reboot/approval.

### RAK13800 Ethernet ownership

The SD-capable Ethernet-room receiver
`RAK_4631_room_server_ethernet_lora_ota_no_external_sensors` is also an
explicit one-at-a-time profile. Its RAK13800 Ethernet starts off on **every**
reboot and is not a saved setting. With the card removed and no active/cache,
staged, serving, or NOR work, enable it from local USB or an existing Telnet
session with either command spelling:

```text
eth on
# or: set eth on
eth.status
eth off
```

`eth on`/`set eth on` refuses a fitted card, retained NOR owner, or busy OTA
state. `eth off`/`set eth off` is cooperative and likewise refuses to release
the bus while OTA work is active. Do not use these commands as a way to switch
media during a transfer.

#### Full Companion

The Full Companion is deliberately different: its optional RAK15002 holds
peer archives for caching and serving, never its own install image.
RAK4631 Full Companion uses USB and BLE and does not compile RAK13800
Ethernet. For card status or cache controls, use `get sdcard [free]` or
`ota cache [on|off]`.

The combined RAK15002 and RAK13800 room-server path has host-side checks,
but **has not yet received hardware qualification**. Do not treat these rules
as proof that a particular card, Ethernet module, loader migration, or live
card insertion has been field-tested.
