<!-- meshcore-hosted-doc-link:start -->
<p class="meshcore-hosted-doc-link"><a href="https://mikecarper.github.io/MeshCore/nrf52_embedded_bootloader/">View this page on MeshCore Docs</a>.</p>
<!-- meshcore-hosted-doc-link:end -->

# Embedded nRF52 bootloader update

For a standalone bootloader update, choose your exact board and storage
layout in the [firmware picker](firmware_picker.md).

The [MeshCore 1.19.0.2 candidate](releases/1.19.0.2.md) uses OTAFIX 2.4.20
for supported embedded updates. Ordinary firmware leaves your bootloader
in place. For the standard and Unified RAK4631 Repeater with Full sensors,
use the separate `wiscore_rak4631_auto` bootloader if an update is needed.
Both targets offer an embedded update with Reduced sensors.

The installer uses the [replacement 2.4.20 build](https://github.com/mikecarper/Adafruit_nRF52_Bootloader_OTAFIX/blob/ede79d8ddc1d235b57b0dc7403fb94d222d67da0/docs/release-2.4.20.md)
with the oversized UF2 retry fix. Both 2.4.20 downloads have the same
version number. If you installed the earlier download, the embedded
updater treats it as current. Use the replacement standalone bootloader
for your board and storage profile to get that fix.

OTAFIX 2.4.19 added support for staging the end of a large LoRa update
in free settings pages on compatible RAK boards. The radio checks the
installed bootloader for this capability. A radio still running 2.4.18
uses the smaller staging limit even after an ordinary application update.

## Which image to use for the next LoRa update

For paired builds with OTAFIX 2.4.18, 2.4.19 or 2.4.20, `ota self`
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
single-bank nRF52840 devices already running OTAFIX 2.4.20, a large UF2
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
ExtraFS. Both 2.4.20 installers need an expanded application area. For
**RAK4631 Standard Repeater**, choose ordinary Full on a protected radio.
Reduced includes the installer checks and needs an expanded application
area even without the bootloader attached. If you need to update the
bootloader separately, choose the exact board's standalone package.

For the merged RAK4631 Room Server, both ordinary images fit. The **Full**
package that also carries OTAFIX 2.4.20 needs an expanded application area.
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

For earlier 1.19.0.2 candidates that flag Unified Full as too large,
these two alternatives were verified on a RAK3401 with 2.4.15 and
internal flash.

| Application | Verified route | Filename prefix |
| --- | --- | --- |
| Unified Reduced | Serial DFU ZIP | `RAK_3401_repeater_unified_lora_ota-reduced-ota-` |
| Internal flash Full | UF2 | `RAK_3401_repeater_lora_ota_no_external_sensors-full-ota-` |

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

**XIAO and Sense** share one 2.4.20 catalog image (`0x28860044`).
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
bash build.sh release-build --firmware-version v1.19.0.2-halo-keymind-cascade-dev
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
bash build.sh build-firmware TARGET --with-bootloader 2.4.20 \
  --firmware-version v1.19.0.2-halo-keymind-cascade-dev
```

For direct PlatformIO builds, the equivalent opt-in is:

```sh
MESHCORE_NRF52_EMBED_BOOTLOADER=2.4.20 pio run -e TARGET
```

The generator matches the board and storage to the selected catalog and verifies
the release asset before embedding its 40 KiB bootloader region. Host
validation covers 23 OTAFIX 2.4.20 profiles across 41 hardware names, including SenseCAP Solar P1.
P1 uses its exact `SCAP_DFU` identity and S140 v7 layout; XIAO's `XIAO_DFU`
identity remains separate despite the shared USB board ID.
Unsupported profiles are refused. The usual application,
capacity and memory checks still apply: the resource adds 40 KiB plus update
code, so some profiles will not fit. The build does not remove features or
shrink the filesystem to make room.

Opt-in 2.4.20 outputs include `-with-bootloader-2.4.20` in their names. Ordinary builds
and their output names stay unchanged. The embedded image remains an
application UF2/DFU package, not a combined SoftDevice/bootloader DFU package.

OTAFIX 2.4.15 through 2.4.19 can omit the normal USB version label.
The 2.4.20 installer recognizes those releases by the SHA-256 of the
entire 40 KiB bootloader for the selected board. The hashes come from the
normal, signed OTAFIX packages. Unknown images without a label and recovery
images remain excluded.

An installed bootloader with valid compatible identity metadata must match the
candidate's board and runtime layout. Modern identity mismatches never fall back
to stock-loader rules. Current all-in-one Repeater and Room Server builds also
include a small, exact-byte stock inventory automatically; no environment variable
or separate legacy file is needed for those images. The initial reviewed inventory
covers reviewed stock images for RAK4631, RAK3401, R1 Neo, T114, T-Echo/Lite,
T1000-E, Wio Tracker L1 and matching XIAO product images. See
[`nrf52_legacy_bootloaders.py`](https://github.com/mikecarper/MeshCore/blob/keymindCascade/scripts/nrf52_legacy_bootloaders.py)
for exact source URLs, file and padded-image hashes, hardware and layout mappings.

### SolarXiao and factory XIAO Plus

Choose the 30S or 33S application that matches the radio. The USB name alone
cannot identify the power amplifier. New SolarXiao installer builds recognize
the exact Seeed XIAO Plus factory loader. The shared XIAO replacement in OTAFIX
2.4.16 and later also accepts the factory Sense Plus image. The factory USB DFU
IDs are `2886:0064` and `2886:0065`. Both become `2886:0044` after installing
the shared OTAFIX loader. Older split targets retain their own identities.

The two factory HEX files have the same S140 7.3.0 and MBR bytes as the
original XIAO, with application base `0x27000`, bootloader at `0xF4000` and
MBR parameters at `0xFE000`. Seeed's [Plus](https://github.com/Seeed-Studio/Adafruit_nRF52_Arduino/blob/667f05fdaafd01a05d8027d7dbbf1f4e0b137047/variants/Seeed_XIAO_nRF52840_Plus/variant.cpp)
and [Sense Plus](https://github.com/Seeed-Studio/Adafruit_nRF52_Arduino/blob/667f05fdaafd01a05d8027d7dbbf1f4e0b137047/variants/Seeed_XIAO_nRF52840_Sense_Plus/variant.cpp)
pin maps match OTAFIX for the LEDs, D1 and all six QSPI signals. This path
has been checked against the images and source and still needs a physical
Plus board test. The existing flash protection and recovery checks apply.

After flashing the installer, leave the radio powered and idle for at least
90 seconds. Run `get bootloader.ver` to check the installed version and
`ota bootloader embedded status` for the installer result.

### Stock bootloader checks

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
`with-bootloader-2.4.20` application image using an update method that the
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
through 2.4.20 allow Nordic MBR bootloader replacement while protecting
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
by the normal P1 bootloader. The all-in-one P1 variant embeds the normal 2.4.20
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
