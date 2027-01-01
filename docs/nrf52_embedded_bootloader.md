<!-- meshcore-hosted-doc-link:start -->
<p class="meshcore-hosted-doc-link"><a href="https://mikecarper.github.io/MeshCore/nrf52_embedded_bootloader/">View this page on MeshCore Docs</a>.</p>
<!-- meshcore-hosted-doc-link:end -->

# Embedded nRF52 bootloader update

For a standalone bootloader update, choose your exact board and storage
layout in the [firmware picker](firmware_picker.md).

The **1.19.0.3 development build** uses the
[OTAFIX 2.4.26 rebuild](https://github.com/mikecarper/Adafruit_nRF52_Bootloader_OTAFIX/blob/d76d78a44667a7218d432cf903fcea9f079aca14/docs/qualification-2.4.26.md#additional-boards).
If you installed the earlier 2.4.26, follow the
[same-version upgrade instructions](ota_nrf52_qspi.md#dual-boot-and-lora-ota).
For a standalone Nordic DFU bootloader update, choose the exact board and
storage profile's `-bl.zip` and keep its matching S140 installed.
The `_s140_` ZIP also contains the SoftDevice. Back up the application
and settings before updating. You may need to reinstall the application.
For boards already supported in 2.4.22 or 2.4.25, the embedded upgrade path
recognizes those exact normal images. The nine profiles added in 2.4.26
have no earlier standard images to match. Use the board's local installation
procedure first. A preview sharing a USB ID does not establish compatibility.

The Wio-WM1110 Dev Kit has a separate SWD archive. Pick one combined HEX
for the desired role and sensor set. All four choices install the same
bootloader. ThinkNode M4 and M8 remain pending.

The [MeshCore 1.19.0.2 release](releases/1.19.0.2.md) uses OTAFIX 2.4.22
for supported embedded updates. Ordinary firmware leaves your bootloader
in place. For the standard and Unified RAK4631 Repeater with Full sensors,
use the separate `wiscore_rak4631_auto` bootloader if an update is needed.
Both targets offer an embedded update with Reduced sensors.

[OTAFIX 2.4.22](https://github.com/mikecarper/Adafruit_nRF52_Bootloader_OTAFIX/blob/a8c49264787f5f5e931251775e3f790eceee8be5/docs/release-2.4.22.md)
opens Legacy Bluetooth DFU on manual entry with a working app. For a
Nordic Legacy application ZIP, use the board buttons or `start ota legacy`.
For a Secure ZIP or the web flasher, use `start ota secure` on supported
builds. With no valid application, recovery offers both services.

On single-bank nRF52840 boards already running 2.4.22, a standalone USB
bootloader UF2 can use application flash if no separate 40 KiB slot fits.
Back up settings first and have the matching application ready to reinstall.
This fallback does not apply to a board still running 2.4.21.

OTAFIX 2.4.19 added support for using temporary work pages and unused
settings pages for large LoRa deltas. In MeshCore 1.19.0.2, only the
RAK3401 and RAK4631 Unified repeaters enable this. New builds enable it
on all nRF52 receivers that stage updates in internal flash and retained
RAM, including the T096. Older bootloaders keep their existing limits.

Run `ota ram` on the receiving radio. A `spill=` value gives the estimated
extra bytes available for an application delta. If it is missing, plan
the update without extra space. The firmware already running on the radio
must support this feature before you can use it for a larger update.

On internal nRF52 OTA receivers that support [settings defragmentation](ota_protocol.md#nrf52-settings-defragmentation),
run `ota defrag` for a read-only capacity preview. If the reply is
`defrag spill=16384 after=28672`, the expected gain is 12 KiB.
The [browser updater](browser_lora_ota.md) can use this preview on a direct
link. Review its summary before starting the update. Back up the identity
and settings first. Applying the plan rewrites live files.

## Lab migration checks for OTAFIX 2.4.25

For normal installations, select your standard Full or Reduced image.
The three dedicated SD06 repeaters for RAK4631, T-Echo Lite and PCA10056
are unreleased test fixtures. They are excluded from releases and the
firmware picker. The following procedure is for reproducing the lab test.
The ordinary application and its matching installer have the same
permanent application hash. Only the installer carries the signed
bootloader package.

1. Use `ota resident` to check the stack. If it says `resident=packed`,
   run `ota resident pack off` and wait for `resident=s140 loan=off`.
   A reviewed 2.4.22 loader can report that SD06 is unavailable until
   after the update.
2. Install the board's `with-bootloader-2.4.25` application. If the first
   USB DFU boot shows an intact stack but refuses storage changes,
   reboot once so the loader can recognize the new application.
3. Check `ota bootloader embedded`. Allow the normal startup check to
   run after 70 seconds. A reset after arming the update locks automatic
   retries for that firmware. Inspect the installed version and use
   `ota bootloader update` to retry manually if necessary.
4. Confirm `get bootloader.ver` reports `OTAFIX2.4.25` before using
   `ota resident pack on`. Check `ota resident` again after the reboot.
   The confirmed state is `resident=packed loan=on`.

Packing can reuse the disposable installer area after the bootloader has
verified the permanent application. In that case `ota bootloader embedded`
reports that the package is gone. The ordinary application hash stays the
same. Full S140 removal requires a standalone recovery receiver because
OTAFIX 2.4.25 reads the removal marker and the installer marker at the
same offset.

Use `ota self` for the estimated whole delta size and `ota ram` for the
current storage breakdown. The estimate already includes the available
settings pages. See the [RAK4631 bench results](test-results/sd06_migration_2026-12-31.md)
for the measured states, capacity calculation and test limits.

## Standard roles and S140 recovery

OTAFIX 2.4.26 adds `MOTARL01` to SD06. Repeater, room server
and sensor images in the [internal OTA inventory](../tools/mota/nrf52_internal_bootloader_targets.txt)
keep their existing OTA targets. Full and Reduced use the same recovery
rules. The application must include the matching recovery record and fit
the board's recovery reserve. Updating only the loader or only the
application does not enable compression on an ordinary target.

Use the exact board's loader and S140 version. Check `ota self` for internal
storage and `ota resident` for `MCRFPK06` with intact S140. An adaptive
receiver using SD, NOR or tracker LittleFS continues using that medium.
While external storage is active, S140 compression and removal are disabled.
An outstanding S140 loan keeps its recovery path on internal flash.
Confirm the permanent application has been sealed and migration is idle
before packing. The existing 2.4.25 installer cannot grant the new
capability. Use the 2.4.26 loader for a published board profile.

### Heltec internal flash builds

Mesh Solar, MeshPocket V2 and RC52 have Full and Reduced repeaters and
room servers. They use S140 6.1.1 and an application base of `0x26000`.
The loaders share USB ID `239A:0071`. Match the board name and the
`MOTARL01` capability before relying on the recovery path. Older Solar
preview loaders do not implement these operations.

| Board | OTAFIX 2.4.26 loader | Recovery ID | S140 return target |
| --- | --- | --- | --- |
| Mesh Solar | `SOLARINT_DFU` | `5A102120` | `5A102122` |
| MeshPocket V2 | `MESH_PKT_V2_OTA` | `5A102020` | `5A102022` |
| RC52 with or without display | `RC52_DFU` | `5A102220` | `5A102222` |

Select the correct RC52 application for the display. The two configurations
have different OTA application IDs. Back up MeshPocket V2 Companion data
before changing roles. Its ExtraFS region overlaps the recovery space.
These are standard 2.4.26 profiles. Physical testing is still pending.

### Wio-WM1110 Dev Kit first install

Use the [Seeed Wio-WM1110 Dev Kit](https://wiki.seeedstudio.com/Get_Started_with_Wio-WM1110_Dev_Kit/)
SDK carrier. Tracker and XIAO boards have separate firmware. The USB
connector goes to a serial bridge. Initial provisioning and wired recovery
use SWD. The separate `OTAFIX-2.4.26-Wio-WM1110-SWD.zip` archive contains four
first-install choices. Physical testing is still pending.

1. Choose one repeater or room server image, Full or Reduced. Each combined
   HEX includes the Nordic MBR, S140 7.3.0, MeshCore at `0x27000`,
   `WM1110_OTA` at `0xF4000`, both UICR boot pointers and sealed app settings.
2. Save the original flash, UICR and any user data before erasing anything.
   Use an erased nRF52840 and stable power. Connect an SWD probe with a
   common ground, target voltage reference, SWDIO and SWCLK.
3. In J-Link Commander select `NRF52840_XXAA`, SWD, 1000 kHz. Load the
   single HEX with `loadfile <path-to-hex>`. Verify the programmed ranges.
   Read `mem32 0x10001014 2` and confirm `000F4000 000FE000`. Power cycle.
4. Check `ota self`, `ota ram` and `ota resident` from the 115200 baud
   console or an authenticated admin session. Set new credentials.
   Keep the application ZIP for later BLE DFU with S140 intact. Use
   exact-base MeshCore deltas for LoRa OTA.

To create the optional all-in-one image from a standard WM1110 receiver
ZIP and its matching SWD loader, use Python with `intelhex` installed.

```sh
python3 tools/mota/package_wm1110_swd.py \
  --s140 "$OTAFIX_ROOT/lib/softdevice/s140_nrf52_7.3.0/s140_nrf52_7.3.0_softdevice.hex" \
  --bootloader "$WM1110_BUILD/bootloader.hex" \
  --application "$WM1110_DFU_ZIP" --out wm1110-first-install.hex
```

The combined HEX is for first install. It overwrites boot settings.
For S140 compression use `ota resident pack on` and `ota resident pack off`.
For removal, make sure the WM1110 return archive (target `5A102322`,
MID `9913D410`) is available over LoRa and keep the SWD probe available.
Use `ota resident remove` and then `ota resident restore` to bring it back.
BLE is unavailable while S140 is compressed or absent. Verify
`resident=s140 loan=off` after restoring.

### ThinkNode M4 development tests

The Full and Reduced repeater and room server builds use internal flash
and 64 KiB of retained RAM. The host tests cover S140 6.1.1 compression,
removal and return. The applications include settings defragmentation.
Use `ota defrag preview` to check for a gain on a compatible loader.
The 2 MB external chip is unused.

The M4 loader is a compile-only test fixture. There is no verified
upgrade from the factory loader. An application UF2 alone cannot enable
these features. No M4 bootloader is offered for installation.

### Inventory

The development build selection includes 38 repeater, 27 room server and
11 sensor targets with internal recovery across 20 loader profiles.
This includes the two simulation-only M4 targets.
Each target has Full and Reduced builds. The inventory also covers direct
build names and aliases, for a total of 102 application IDs. The board's
S140 return package has a separate ID. MeshTower V2 repeater and room
server can fall back to internal storage for application updates.
Bootloader packages on both still require SD.

On boards with external staging, ordinary firmware leaves S140 installed.
For example, the [Seeed XIAO nRF52840 and Sense](https://wiki.seeedstudio.com/xiao-ble-qspi-flash-usage/)
have 1 MB inside the MCU and a separate 2 MB QSPI flash chip on the
board. The XIAO QSPI OTA builds stage updates on that chip and keep S140
installed. See the [board storage and S140 table](ota_nrf52_qspi.md#nrf52-application-ota-storage-and-s140)
for individual boards and the [development test results](test-results/sd06_standard_roles.md)
for build coverage and remaining hardware checks.

The Full RAK4631 standard, Unified and Ethernet repeaters use software Ed25519
verification to fit the S140 encoder. This may increase verification
time. AES, HMAC and entropy still use CC310. Reduced retains hardware
signature verification. The RAK4631 I2C GPS driver uses the NAV-PVT and
configuration messages it needs. Serial NMEA uses a separate parser.

### Application and bootloader compatibility

The standard application keeps the OTA identity for its role and variant.
S140 operations require the matching role-aware loader. The following
table also includes the older lab configurations for comparison.
The [tested boards and variants](test-results/sd06_migration_2026-12-31.md#internal-receivers-and-standalone-recovery-builds)
list the OTAFIX profile, target ID, S140 version and build sizes.

| Installed application | Settings defrag with spill support | S140 compression | Full S140 removal |
| --- | --- | --- | --- |
| Ordinary internal hybrid repeater, room server or sensor on 2.4.25 | Yes | No | No |
| External storage active, including an adaptive receiver | No OTA capacity gain | No | No |
| Standard role with matching recovery record and role-aware loader | Yes | Yes | Yes, with a separate return file |
| Lab SD06 repeater with migration support | Yes | Yes, after migration | No |
| Lab standalone internal SD06 repeater | Yes | Yes | Yes, with a separate return file |

OTAFIX 2.4.25 reads eight bytes immediately before the OTA layout to
identify the receiver. The installer uses those bytes for `MCTail18`.
On 2.4.25, full removal requires `MCRFRM01` there so the loader can identify the
recovery path after S140 is gone. The role-aware loader checks a separate
record containing the board recovery ID and the exact application ID.

**Back up the identity, settings and any Companion contacts and channels
first.** The S140 recovery copy can overwrite internal ExtraFS records.
Keep independent wired recovery available. Verify the matching return file
is served and accessible before removing S140. Bluetooth and BLE DFU are
unavailable until the stack has been reinstalled.

From the MeshCore checkout, build all internal repeater profiles in
sequence, or append specific profile names such as `heltec_t096` or
`wiscore_rak4631_auto`. The build reads the pinned Nordic S140 images from
`$OTAFIX_ROOT/lib/softdevice`. The default is the adjacent
`Adafruit_nRF52_Bootloader_OTAFIX` checkout.

```sh
python3 tools/mota/build_sd06_receivers.py --internal --output /tmp/internal-sd06
```

Each board directory includes a firmware UF2, a DFU ZIP, the matching
`*-s140.mota` return file and an `sd06.json` report with its SHA-256 and
message ID. Keep the files together. Boards using the same S140 version
share a message ID, so only serve the intended board's archive for that ID.

1. Start with `ota resident` reporting `resident=s140 loan=off` and
   `MCRFPK06`. Use `ota defrag` before making changes to S140.
2. For temporary space, use `ota resident pack on`. The receiver can
   restore Bluetooth from the compressed copy with `ota resident pack off`.
3. For full removal, begin with intact S140. Use `ota resident remove`
   only after verifying the return file. Check for `resident=absent`.
   With the return archive available on the OTA channel, run
   `ota resident restore`. Confirm `resident=s140 loan=off` after reboot.
   Full removal is a manual operation. The browser never starts it.

## Which image to use for the next LoRa update

For paired builds with OTAFIX 2.4.18 through 2.4.22, 2.4.25 and 2.4.26, `ota self`
reports the same application hash after either installation. Match the
board, role, storage layout, sensor profile and exact firmware build.
Full and Reduced still have different hashes.

Keep the ordinary ZIP as the base for future deltas. The browser and
LoRa OTA CLI can also read the matching installer as a base. Its ZIP and
UF2 checksums differ because it carries a signed bootloader after the
application. The release build verifies both file formats and compares
the entire permanent application byte for byte.

Older images with a bootloader linked into the application keep their
original hash. Use that exact image for the first delta to a paired build.

## Application size on an existing installation

**Back up your identity, settings, contacts and channels first.** On
single-bank nRF52840 devices already running OTAFIX 2.4.20 through 2.4.22, a large UF2
or Nordic DFU application can overwrite saved data up to the bootloader
boundary at `0xF4000`. The currently installed bootloader controls the
first write, even when the file contains a newer bootloader.

OTAFIX 2.4.15 through 2.4.19 can reserve flash above `0xD4000` for stored data, even if
you have never used the board as a Companion. A larger application can
fit the chip and still fail at the start of serial DFU or during a UF2
copy. An existing verified larger application can have more room.
Changing from ZIP to UF2 does not change that limit.

If the picker warns that an image needs an expanded application area,
choose its smaller ordinary application for the same board, role and
storage. Keep the installed bootloader. Do not erase the board.

The revised 1.19.0.2 ordinary **Full** applications fit with protected
ExtraFS on RAK3401 Unified Repeater and RAK4631 Standard Repeater, Unified
Repeater, GPS Power Repeater and both Room Server targets. Check for the
`-full-ota-` suffix even when the older target name includes
`no_external_sensors`. The build checks the padded UF2 against `0xD4000`.

For **RAK3401 Unified Repeater**, both ordinary images fit with protected
ExtraFS. Both 2.4.22 installers need an expanded application area. For
**RAK4631 Standard Repeater**, choose ordinary Full on a protected radio.
Reduced includes the installer checks and needs an expanded application
area even without the bootloader attached. If you need to update the
bootloader separately, choose the exact board's standalone package.

For RAK3401 and RAK4631 Room Servers, both ordinary images fit. The **Full**
installers that carry OTAFIX 2.4.22 need an expanded application area.
On a protected installation, use the ordinary Full image or the **Reduced**
package if you also need the embedded bootloader update.

RAK3401 Unified and RAK4631 Standard and Unified Full Repeaters use the
standard BME680 driver. Its generic sensor field now reports
raw gas resistance in ohms instead of an air-quality score. The BSEC
accuracy field is absent. Temperature, humidity, pressure and altitude
remain available. The two RAK4631 profiles use shorter CLI messages.

To fit the shared installer checks, Full builds for the RAK3401 Unified
Repeater, RAK4631 GPS Power and Ethernet Repeaters, RAK3401 and RAK4631
W25Q16 Repeaters, RAK4631 RAK15001 Slot C Repeater and both RAK4631 Room
Servers also show only the local OTA target name. Other targets are identified
by numeric ID. Command syntax and saved settings migration are unchanged.

For protected **RAK3401 internal-flash** and **SolarXiao 30S and 33S**
repeaters, use ordinary Reduced. Full exceeds the protected boundary on
these three targets. A previous test of internal-flash Full used an
earlier build with different sizes.

## Earlier releases and embedded update behavior

For **MeshCore 1.19.0.1**, select your exact board and Repeater or Room Server
role in the [firmware picker](firmware_picker.md), then choose **OTAFIX 2.4.13
bootloader included** where available. See the
[release notes](releases/1.19.0.1.md) and [update guide](ota_user_guide.md) for
the application downloads and installation route.

An opt-in Repeater or Room Server build can carry its application firmware and
the exact board's OTAFIX bootloader
in one application image. After installing that application, it checks the
bootloader once at 70 seconds after startup and updates it when needed. The
check waits for idle radio and OTA activity, and skips a valid matching
bootloader at the same or newer version. Reviewed stock bootloaders are checked by exact installed-image hashes rather
than their names. Recovery and unrecognized bootloaders are excluded from
automatic installation. Ordinary firmware has no automatic bootloader update.

**XIAO and Sense** share one 2.4.22 catalog image (`0x28860044`).
The installed identity must still match. An older Sense loader with ID
`0x28860045` and the distinct factory Sense image are not automatically
replaced by the base image. Check the installed loader before a local update.
An installed image alone cannot identify a module that was manually reflashed.

This follows the internal-flash bridge in
[MeshEnvy firmware PR #2](https://github.com/MeshEnvy/meshcore-firmware/pull/2).
The replacement stays inside the running application's verified image until
Nordic's MBR copies it to the bootloader region. It needs no external staging
storage and does not replace the SoftDevice or change the filesystem layout.

## Build

The complete USA Cascade release build includes ordinary application images,
Full and Reduced sensor profiles, and separate bootloader-carrying Repeater
and Room Server variants for hardware in the pinned normal OTAFIX catalog:

```sh
bash build.sh release-build --firmware-version v1.19.0.3-halo-keymind-cascade-dev
```

The 1.19.0.1 build uses the stable
[OTAFIX 2.4.13 catalog](https://github.com/mikecarper/Adafruit_nRF52_Bootloader_OTAFIX/releases/tag/v0.11.0-OTAFIX2.4.13)
for its embedded variants and standalone downloads. For the standard and
Unified RAK4631 Repeater, choose the standalone `wiscore_rak4631_auto`
bootloader with the Full sensor application. The Reduced sensor application
for each target has an embedded 2.4.13 variant.

The 1.19.0.1 [update utilities](https://github.com/mikecarper/MeshCore/releases/tag/utility-v1.19.0.1-halo-keymind-cascade-dev-d63a64a0)
also include the exact-board standalone OTAFIX 2.4.13 UF2,
SoftDevice/bootloader DFU ZIP, and SWD HEX downloads. These serve
Companion and Sensor installations as well as the infrastructure roles.
Pending, blocked and retired bootloader profiles are excluded and identified
in the catalog. A normal application image does not update its bootloader.

From the repository root, replace `TARGET` with the exact OTA-enabled nRF52840
Repeater or Room Server target:

```sh
bash build.sh build-firmware TARGET --with-bootloader 2.4.26 \
  --firmware-version v1.19.0.3-halo-keymind-cascade-dev
```

For direct PlatformIO builds, the equivalent opt-in is:

```sh
MESHCORE_NRF52_EMBED_BOOTLOADER=2.4.26 pio run -e TARGET
```

The generator matches the board and storage to the selected catalog and verifies
the release asset before embedding its 40 KiB bootloader region. Host
validation covers 32 OTAFIX 2.4.26 profiles across 54 hardware names, including SenseCAP Solar P1.
P1 uses its exact `SCAP_DFU` identity and S140 v7 layout; XIAO's `XIAO_DFU`
identity remains separate despite the shared USB board ID.
Unsupported profiles are refused. The usual application,
capacity and memory checks still apply: the resource adds 40 KiB plus update
code, so some profiles will not fit. The build does not remove features or
shrink the filesystem to make room.

Opt-in 2.4.26 outputs include `-with-bootloader-2.4.26` in their names. Ordinary builds
and their output names stay unchanged. The embedded image remains an
application UF2/DFU package, not a combined SoftDevice/bootloader DFU package.

OTAFIX 2.4.15 through 2.4.22 can omit the normal USB version label.
The 2.4.26 installer recognizes those releases by the SHA-256 of the
entire 40 KiB bootloader for the selected board. The hashes come from the
normal, signed OTAFIX packages, including both 2.4.20 builds. Unknown images without a label and recovery
images remain excluded.

An installed bootloader with valid compatible identity metadata must match the
candidate's board and runtime layout. Modern identity mismatches never fall back
to stock-loader rules. Current all-in-one Repeater and Room Server builds also
include a small, exact-byte stock inventory automatically; no environment variable
or separate legacy file is needed for those images. The initial reviewed inventory
covers reviewed stock images for RAK4631, RAK3401, R1 Neo, T114, T-Echo/Lite,
T1000-E, Wio Tracker L1 and matching XIAO product images. XIAO Plus stock
bootloaders are not admitted until their replacement compatibility is verified. See
[`nrf52_legacy_bootloaders.py`](https://github.com/mikecarper/MeshCore/blob/keymindCascade/scripts/nrf52_legacy_bootloaders.py)
for exact source URLs, file and padded-image hashes, hardware and layout mappings.

Each entry binds the entire 40 KiB bootloader region, the physical build target,
the replacement profile and the S140/application layout. A different byte, shared
USB ID or a matching version string is insufficient. A RAK3401 may legitimately
have the factory RAK4631 loader; the selected build target determines its
board-specific replacement. Related boards do not inherit representative
module/SDK hashes automatically.

The reviewed inventory also includes all 72 published OTAFIX 0.9.2 fork images
from oltaco's six releases through 2.3-BP1.4 and vk496's `dev-latest` release.
It records separate exact installed-region fingerprints for each published ZIP
and UF2 because their flash padding can differ. Each is restricted to its
matching board profile and S140 layout; XIAO and XIAO Sense are separate, and
the RAK4631 image does not authorize a RAK3401 or R1 Neo transition. Future,
modified or differently padded images remain unrecognized until reviewed.

To use this route with an older application, first deliver a matching
`with-bootloader-2.4.22` application image using an update method that the
installed firmware and bootloader already support. A normal application image
does not contain the embedded updater or this inventory. A legacy internal-only
LoRa receiver may require a compatible delta from its exact installed image;
if it cannot receive the larger application, use its supported local update
route. After the application starts, the usual 70-second check or authenticated
admin command described below applies. A recognized hash alone does not guarantee an
update: flash protection, MBR geometry, persistence and space must still pass.
The full transitions from these forks have not been qualified on every board.

Some older OTAFIX releases protect the bootloader from application writes.
The embedded MBR route stops when that protection is active. OTAFIX 2.4.15
through 2.4.22 allow Nordic MBR bootloader replacement while protecting
the activation settings. On protected loaders, use the installed bootloader's
own update capability when available. That
capability depends on both release and board: for example, the published P1
2.4.6 loader can apply application updates from QSPI but cannot replace itself,
while some other 2.4.6 loaders include a bootloader-update handler. Inspect
the installed capability and use a supported local DFU route if it is absent.

Unknown or recovery images remain excluded, and flash protection, MBR geometry,
watchdog and durable-state checks remain mandatory. These are source/image
compatibility checks, not a claim that every transition or power interruption has
been hardware-qualified. Full Companion is **not** an all-in-one updater: use the
separate exact-board USB bootloader ZIP and reinstall its application afterward.

For the separately qualified legacy
RAK4631 transition, also supply the exact installed bootloader image:

```sh
MESHCORE_NRF52_LEGACY_BOOTLOADER=/absolute/path/full.hex \
  bash build.sh build-firmware RAK_4631_repeater --with-bootloader 2.4.12
```

The legacy exception binds the entire padded bootloader region by SHA-256.
It accepts the qualified MeshEnvy `0.9.2-ev1` RAK4631 image, whose full-region
SHA-256 is `64bfe69d56eefc2d0fe51770902aff70ea0cc06cad261d3d219e4a3c0efac8dc`.
A matching version string alone is insufficient; another board's image or an
unknown stock bootloader is not accepted by that explicit exception. It remains
separate from the automatic reviewed-stock inventory.

A P1 already running a XIAO bootloader needs a deliberate identity migration;
the embedded installer does not change one board identity into another. Use
the documented temporary recovery bridge for the installed identity, followed
by the normal P1 bootloader. The all-in-one P1 variant embeds the normal 2.4.22
P1 image.

## Install and activate

1. Install the application through its normal USB UF2 or serial/Bluetooth DFU
    route. LoRa delivery requires an already working, compatible application OTA
    updater. An internal-only legacy receiver needs a delta from its exact
    installed application; this image does not give a stock bootloader its first
    LoRa update capability.
2. Leave the new application running for at least 70 seconds. It checks once
    when radio and OTA activity are idle, then waits for the usual 1.5-second
    grace and persistence checks before replacement and reboot. To start sooner,
    use the local CLI or authenticated remote admin CLI:

    ```text
    ota bootloader update
    ```

    The command checks the installed bootloader and skips the update if a valid,
    matching bootloader is at the embedded version or newer. Repeating the command while
    it is armed is harmless. An `armed` reply means the update is queued until
    the CLI reply and queued/in-flight radio transmissions drain.

3. After reboot, check `get bootloader.ver`. Optional diagnostics are
    `ota bootloader embedded status` and `ota bootloader embedded audit`; save an
    audit before installation to compare the application, filesystem, settings
    and SoftDevice hashes afterward. The older
    `ota bootloader embedded install HASH16` command remains available with the
    confirmation shown by `status`.

Automatic installation is limited to one attempt per firmware image. A saved
40-byte record in `/bl_auto` contains the full SHA-256 of the running image,
including its version trailer. It survives reboots and power cycles. Flashing
a different firmware image permits a new check; recovery bootloaders remain
excluded. A missing USB version label requires an exact reviewed image hash.

The record is committed before inspecting the bootloader, so an interrupted or
failed check also requires manual retry or different firmware. Missing persistent
storage, corrupt records, or an unfinished file transaction block automatic updates.
Manual `ota bootloader update` remains available under its existing identity,
version and persistence checks. The first lock write changes the filesystem
audit hash; it does not change the application or SoftDevice.

The retained reboot guard still covers the initial checks and copy. A guard
from the previous firmware does not prevent a verified different image from
qualifying again. Status reports `auto=locked for this firmware`, `auto=recovery`,
`auto=unrecognized`, `auto=storage unavailable`, or `auto=blocked` when relevant.
These guards prevent repeated update attempts; they cannot repair a bootloader
that fails before the application starts. Erasing the filesystem also erases
the saved firmware lock.

The bridge validates the live application, candidate hash, installed identity,
chip/layout, MBR addresses, watchdog and flash protection before copying. A
protected region is refused; the bridge does not unlock it. Existing staged
`ota bootloader status` and `ota bootloader install MID8 HASH16` commands keep
their separate signed-package behavior. See
[bootloader updates over LoRa](ota_nrf52_bootloader_update.md) for that path.

## Qualification

The [Tower SD 2.4.9 hardware test](test-results/tower_249_embedded_bootloader_2026-10-26.md)
reproduced `last=9` with unchanged application, settings, filesystem and
SoftDevice audit hashes. That loader protects flash before starting the
application, so the embedded bridge refuses it. Its missing normal version
record also causes the automatic check to report `unrecognized`. The separate
signed SD update installed 2.4.12 successfully, reporting `blup:C8`.

The source PR documents one successful RAK4631 migration with unchanged
application, filesystem, settings and SoftDevice hashes. Its later guards have
host checks, but the recorded hardware run predates the final PR build.
Other boards and power-cut recovery are not hardware-qualified by that test.
Keep local recovery access when qualifying a new transition; an older loader's
initial application-delta stage may itself be destructive. The MBR parameter
page is intentionally used during the bootloader copy and is outside the
unchanged-settings claim.
