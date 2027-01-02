# MQTT Observer Firmware

This document describes the on-device ESP32 MQTT bridge for observer
infrastructure and MQTT-capable Companions. Shared controls use the same
`get` / `set` commands on each role: `usb.logging`, `mqtt.enabled`,
`logging.output`, and MQTT broker settings. Diagnostic and bridge commands
that need infrastructure features are identified below. See
[feature switches by role](docs/role_feature_switches.md). Use the
[USB web console](https://flasher.meshcore.io/console) for ASCII commands.

## Quick Start Guide

### Browser setup (recommended)

Expanded Full ESP32 observer builds and supported WiFi/Full Companions include
WebConfig. Non-MQTT builds with WebConfig omit its MQTT controls. Some portable
images omit the portal while retaining the compact WiFi firmware uploader;
check the exact artifact capability manifest.

1. Flash an observer build such as `heltec_v4_repeater_observer_mqtt`.
2. Enable the portal with `set webui on` if it is off.
   On a fresh node with no saved WiFi SSID, join the hotspot shown on the
   display (for example, `MC-36`). Headless builds normally use
   `MeshCore-Setup-XXXX`. The captive page should open
   automatically; otherwise browse to <http://192.168.4.1/>.
3. Complete the wizard, review the settings, and choose **Save & Reboot**. The
   MQTT bridge remains stopped while the setup AP owns WiFi and starts normally
   after the reboot.
4. Verify the connections on the portal's status page or with
   `get mqtt.status` from the CLI on either role.

The setup AP stops after 10 minutes with no connected client. WiFi companion
builds enable the WebUI by default. Repeater and room-server builds default it
off; use `set webui on` for a persistent start or `start webconfig` for only the
current boot. `get webui` reports the active URL.

To change an already-configured repeater/room-server observer temporarily, log
in through its CLI and run:

```text
start webconfig
```

Open the reported LAN URL and sign in with the node's admin password. The LAN
portal runs until `stop webconfig` or a reboot. To force the captive setup AP,
first stop the MQTT bridge, then start the portal in AP mode:

```text
set mqtt.enabled off
start webconfig ap
```

`start webconfig ap` intentionally refuses to take WiFi away from a running
bridge. The forced AP is open, so stop it when finished and re-enable the bridge
if you did not reboot:

```text
stop webconfig
set mqtt.enabled on
```

The 1.17.1.5 expanded Full TLora V2.1-1.6 MQTT artifacts include WebConfig,
as verified in their capability manifests. Older/slimmer direct PlatformIO
recipes can omit it; use the infrastructure CLI for those images. A board's
flash size alone does not establish whether the release contains WebConfig.

MQTT WiFi companions use this same wizard instead of the former two-page setup.
The portal remains on the companion's station IP, alongside the companion
protocol on TCP port 5000. Because companions have no admin CLI password, their
LAN page is intentionally unauthenticated; use a trusted WiFi network.

### CLI setup and fallback

Use the same MQTT setup commands on MQTT-capable Companions, Repeaters, and
Room Servers through the USB web console at 115200 baud or the LAN WebConfig
CLI tab. Infrastructure also accepts an authenticated remote admin login
through the Companion app. Full Companion also has its TCP terminal on port
5002. Device identity import, neighbor discovery, and extended diagnostics
remain specific to the roles that implement them.

**1. Flash the observer firmware to your device**

For this fork's 1.17.1.5 USA Cascade images, use the
[firmware picker](docs/firmware_picker.md). The upstream
[MeshCore Observer Flasher](https://observer.gessaman.com/) offers a separate
Observer distribution -- pick
**MQTT Observer Firmware**, select your device, and flash from the browser (Chrome or Edge).
To build it yourself instead, use one of the observer build targets (e.g.
`heltec_v4_repeater_observer_mqtt`) -- see [Build Configuration](#build-configuration).

After flashing, connect to the device console via serial (115200 baud) or repeater login.

**2. Configure radio settings**

If this is a fresh flash or full erase, configure your radio parameters first. These must match other nodes in your mesh:

```bash
set radio 910.525,62.5,7,5    # <freq_MHz>,<bw_kHz>,<sf>,<cr>
set tx 22
```

**3. Set the identity:**

```bash
set name MyObserver
set mqtt.iata SEA
set prv.key <64_hex_chars>    # optional: keep the identity of a node you are replacing
```

**4. Set WiFi.** The value is the rest of the line; do not add quotes.

**4. Configure WiFi credentials** (value is the rest of the line; do not use quotes - see [WiFi Commands](#wifi-commands))
```bash
set wifi.ssid YourWiFiNetwork
set wifi.pwd YourWiFiPassword
```

**5. Optional settings:**

```bash
set mqtt3.preset meshmapper   # add a broker (slots 1 and 2 default to Let's Mesh US and EU)
set timezone America/New_York # published timestamps stay UTC either way
set repeat off                # receive-only observer
```

Or use a plain offset as a fallback: `set timezone.offset -5`. Published timestamps are
always UTC either way -- see [Timezone Commands](#timezone-commands).

**7. (Optional) Disable packet repeating**

If this observer is receive-only (e.g., using a PCB antenna in a location where repeating would be harmful), disable forwarding:
```bash
set repeat off
```

**8. Enable MQTT and reboot to connect**
```bash
set mqtt.enabled on
reboot
```

**9. Verify configuration**
```bash
get wifi.ssid
get wifi.status
get mqtt.enabled
get mqtt.rx
get mqtt.tx
get mqtt.origin
get mqtt.iata
get mqtt1.preset
get mqtt2.preset
get mqtt3.preset
get mqtt.status
```

**That's it!** The device will now:
- Connect to WiFi automatically
- Start uplinking mesh packets to configured MQTT brokers
- By default, publish to Let's Mesh Analyzer US (slot 1) and EU (slot 2)
- Use device name as MQTT origin (set automatically)

---

## Overview

The MQTT bridge implementation provides:
- Up to 6 MQTT connection slots, each holding a built-in preset for a community broker or a custom broker of your own -- see [Broker Presets](#broker-presets)
- Per-preset authentication over WSS, MQTT/TLS, or plain MQTT: Ed25519-signed JWT, fixed or per-slot username/password, or none -- see [Authentication](#authentication)
- Automatic reconnection with exponential backoff
- JSON message formatting for status, packet, raw, and neighbors data
- Packet queuing during connection issues
- Automatic migration from old configuration format

## Broker Presets

Each of the six slots holds one preset:

```bash
set mqtt3.preset meshmapper    # slot 3 -> MeshMapper
```

Most presets need nothing else -- the broker address, transport, and credentials all ship
in the firmware. The **Extra setup** column below lists the exceptions. Presets using the
`meshcore/{iata}/...` topic layout (every built-in except `meshrank`) also need `set mqtt.iata`.

`get mqtt.presets` lists what the running firmware ships. The table matches the current build.

| Preset | Broker | Auth | Extra setup |
|--------|--------|------|-------------|
| `analyzer-us` | `wss://mqtt-us-v1.letsmesh.net:443/mqtt` | JWT | -- (default slot 1) |
| `analyzer-eu` | `wss://mqtt-eu-v1.letsmesh.net:443/mqtt` | JWT | -- (default slot 2) |
| `nz-analyzer` | `wss://meshcore-mqtt-1.baird.io:443` | JWT | -- |
| `meshmapper` | `wss://mqtt.meshmapper.net:443/mqtt` | JWT | -- |
| `meshrank` | `mqtts://meshrank.net:8883` | None (token in topic) | `set mqttN.token <token>` |
| `waev` | `wss://mqtt.waev.app:443/mqtt` | JWT | -- |
| `meshomatic` | `wss://us-east.meshomatic.net:443/mqtt` | JWT | -- |
| `cascadiamesh` | `wss://mqtt-v1.cascadiamesh.org:443/mqtt` | JWT | -- |
| `tennmesh` | `mqtt://mqtt.tennmesh.com:1883` | User/pass (in firmware) | -- |
| `nashmesh` | `mqtt://mqtt.nashme.sh:1883` | User/pass (in firmware) | -- |
| `ctmesh` | `mqtt://mqtt.ctmesh.org:1883` | User/pass (in firmware) | -- |
| `chimesh` | `wss://mqtt.chimesh.org:443` | JWT | -- |
| `meshat.se` | `wss://meshcore-mqtt.meshat.se:443` | JWT | -- |
| `eastidahomesh` | `mqtt://live.eastidahomesh.com:1883` | None | -- |
| `coloradomesh` | `wss://mqtt.meshcore.coloradomesh.org:443` | JWT | -- |
| `dutchmeshcore-1` | `wss://collector1.dutchmeshcore.nl:443/mqtt` | JWT | -- |
| `dutchmeshcore-2` | `wss://collector2.dutchmeshcore.nl:443/mqtt` | JWT | -- |
| `meshcore-ca-1` | `wss://mqtt1.meshcore.ca:443/mqtt` | JWT | -- |
| `meshcore-ca-2` | `wss://mqtt2.meshcore.ca:443/mqtt` | JWT | -- |
| `meshcore-fi` | `wss://mc-mqtt.meshcore.fi:443/` | JWT | -- |
| `okimesh-1` | `wss://mqtt1.okimesh.org:9002/mqtt` | JWT | -- |
| `okimesh-2` | `wss://mqtt2.okimesh.org:9002/mqtt` | JWT | -- |
| `inwmesh` | `mqtts://scope.inwmesh.org:8883` | User/pass (per slot) | `set mqttN.username` + `set mqttN.password` |
| `bostonmesh` | `wss://mqttmc01.bostonme.sh:443/mqtt` | JWT | -- |
| `rflab` | `wss://mqtt.rflab.io:443` | JWT | -- |
| `ipnt.uk` | `wss://mqtt.ipnt.uk:443` | JWT | -- |
| `flmesh` | `wss://mcmqtt.jntconnections.com:443` | JWT | -- |
| `corecomms` | `wss://mqtt.corecomms.net:443/mqtt` | JWT | -- |
| `meshtexas` | `wss://mqtt.meshtexas.org:443/mqtt` | JWT | -- |
| `mesh-chaun14` | `mqtt://mqtt.mesh.chaun14.fr:1884` | User/pass (username is the device public key) | `set mqttN.password` |
| `wcmesh` | `wss://mqtt.wcmesh.com:443` | JWT | -- |
| `atvirastinklas` | `wss://mqtt-mc.atvirastinklas.lt:443` | JWT | -- |
| `gomesh` | `wss://mqtt.gomesh.dev:443` | JWT | -- |
| `idahomesh` | `wss://mqtt.idahomesh.org:443/mqtt` | JWT | -- |
| `ntxmesh` | `wss://ntxmesh.dhovin.me:8883` | JWT | -- |
| `bsmesh` | `wss://mqtt.bsmesh.de:8885` | JWT | -- |
| `marwoj` | `mqtts://mqtt.marwoj.net:8883` | JWT | -- |
| `sacmesh` | `wss://mqtt.sacmesh.org:443/` | JWT | -- |
| `upstatemesh` | `wss://mqtt.upst8me.sh:443/mqtt` | JWT | -- |
| `nodakmesh` | `wss://mqtt.nodakmesh.org:443` | JWT | |
| `westmichmesh` | `wss://mqtt.westmichmesh.org:443` | JWT | |
| `meshsonar` | `wss://mqtt.meshsonar.com:443/mqtt` | JWT | Any configured MQTT region code |
| `evergreenmesh` | `mqtt://analyzer.evergreenmesh.com:1883` | None | Use `set mqtt3.preset evergreenmesh` for slot 3 |
| `custom` | your own broker | User/pass, or JWT when `mqttN.audience` is set | `set mqttN.server` (see [custom broker setup](#custom-brokers)) |
| `none` | (slot disabled) | -- | -- |

`wss://` is WebSocket over TLS, `mqtts://` is MQTT over TLS, and `mqtt://` is unencrypted.

### Slots and Memory Limits

Fresh installs default to slot 1 `analyzer-us`, slot 2 `analyzer-eu`, and slots 3-6 `none`.

The bridge saves six slots and can run up to five brokers with PSRAM or two
without it. Plain MQTT counts toward this limit too. Some builds expose fewer
slots. Check `get mqtt.status` for inactive slots.

On a two-connection board with both defaults active, select Evergreen Mesh
in an existing slot (for example, `set mqtt2.preset evergreenmesh`) or disable
one of the defaults before using slot 3.

**Neighbors publication without PSRAM.** PSRAM boards get `WITH_MQTT_NEIGHBORS`
automatically. Non-PSRAM boards opt in per variant with
`-D MQTT_NEIGHBORS_WITHOUT_PSRAM=1`, which is set on the ESP32-S3 observer envs
(Heltec V3/WSL3, RAK3112, Heltec Tracker v1.1/v2). It costs ~7.4 KB of static DRAM
(~9.6 KB on room servers) and up to ~13 KB transiently per publish, and caps the
table at 20 entries -- so the feature is deliberately **not** enabled on the classic
ESP32 T-LoRa V2.1-1.6 observer builds, which are already down to one active TLS
slot. Publishing peaks while the table is built, so keep the slot guidance above
in mind: the peak lands on the same internal heap the TLS stack draws from.

## Build Configuration

To build the MQTT bridge firmware:

```bash
# Heltec V3
pio run -e Heltec_v3_repeater_observer_mqtt

# Heltec V4
pio run -e heltec_v4_repeater_observer_mqtt

# Heltec Wireless Tracker v1.1 / v2
pio run -e heltec_tracker_v1_1_repeater_observer_mqtt
pio run -e heltec_tracker_v1_1_room_server_observer_mqtt
pio run -e heltec_tracker_v2_repeater_observer_mqtt
pio run -e heltec_tracker_v2_room_server_observer_mqtt

# Station G2
pio run -e Station_G2_repeater_observer_mqtt

# Station G3 (ESP32, both physical radio slots)
pio run -e Station_G3_ESP32_repeater_observer_mqtt
pio run -e Station_G3_ESP32_room_server_observer_mqtt

# LilyGo T-LoRa V2.1-1.6 (TTGO LoRa32 V1.0)
pio run -e LilyGo_TLora_V2_1_1_6_repeater_observer_mqtt_
pio run -e LilyGo_TLora_V2_1_1_6_room_server_observer_mqtt_

# Elecrow ThinkNode M7
pio run -e ThinkNode_M7_repeater_observer_mqtt
pio run -e ThinkNode_M7_room_server_observer_mqtt
pio run -e ThinkNode_M7_companion_observer_mqtt

# Seeed XIAO ESP32-C3 + Wio-SX1262
pio run -e Xiao_C3_repeater_observer_mqtt
```

**XIAO ESP32-C3** Observer keeps both OTA slots and WebConfig on the 4 MB
board. It uses the compact upload page and CLI replies, retains 256 recent
repeaters, and omits the optional external sensor drivers. The 4 MB board
has no PSRAM. Check available heap before enabling a second TLS broker.

**ThinkNode M7** Observer builds prefer the onboard CH390 Ethernet link and
can fall back to Wi-Fi. The app Companion accepts TCP connections on port
5000. Use that port only on a trusted LAN. The separate browser Companion
uses Wi-Fi. M7 builds have PSRAM for neighbors publication.

**TLora naming:** The env prefix `LilyGo_TLora_V2_1_1_6` is LilyGo's **T-LoRa V2.1-1.6** board (SX1276); PlatformIO selects **`ttgo-lora32-v1`** (TTGO LoRa32 V1.0). **MQTT observer** envs extend a slim base **without** `sensor_base` so they retain dual-app OTA on the 4 MB flash; **all other** `LilyGo_TLora_V2_1_1_6_*` targets still use optional I2C environmental sensors as before. The repeater observer also keeps 256 recent-repeater entries instead of the normal ESP32 default of 2,048. The **`lilygo_tlora_c6`** variant is separate hardware (ESP32-C6).

**T-LoRa V2.1-1.6 MQTT observer - one WSS broker:** This hardware is **classic ESP32 without PSRAM**. Each WSS preset uses a full TLS stack and large contiguous heap allocations; **two active broker presets at once** typically fails the second connection (`mbedtls_ssl_setup` / `esp-tls` `0x8017`, low `IntMax` in `memory`). **Treat these observer builds as supporting one active cloud preset:** configure the broker you need in `mqtt1` or `mqtt2`, and set the other slot to `none` (e.g. `set mqtt2.preset none`). Use PSRAM-capable boards if you need multiple simultaneous MQTT uplinks.

### Partition Table Changes - Merged Firmware Required

The table below describes **base PlatformIO recipes**, not every `build.sh`
release overlay. Option 3 promotes MQTT infrastructure to expanded Full
layouts; inspect that artifact's partition/capability metadata and the installed
layout before updating. To install a changed partition table, flash the
matching `*-merged.bin` over USB. An application-only OTA upload does not
change the partition table. Subsequent OTA updates require an image that fits
the installed application slots and satisfies the updater's compatibility checks.

| Environment | Partition Table | Flash Size | App Slot Size | Notes |
|-------------|----------------|------------|---------------|-------|
| `LilyGo_T3S3_sx1262_repeater_observer_mqtt` | `min_spiffs.csv` | 4 MB | 1.875 MB | Changed from default (1.25 MB) |
| `LilyGo_T3S3_sx1262_room_server_observer_mqtt` | `min_spiffs.csv` | 4 MB | 1.875 MB | Changed from default (1.25 MB) |
| `LilyGo_TLora_V2_1_1_6_repeater_observer_mqtt_` | `dual_ota_1984k.csv` | 4 MB | 1.9375 MB | 64 KB SPIFFS; no coredump partition. **One active WSS broker** recommended (no PSRAM; dual TLS usually fails on the second slot). |
| `LilyGo_TLora_V2_1_1_6_room_server_observer_mqtt_` | `min_spiffs.csv` | 4 MB | 1.875 MB | TTGO LoRa32 V1.0; observer omits `sensor_base`; one active WSS broker recommended. |
| `Station_G2_repeater_observer_mqtt` | `default_16MB.csv` | 16 MB | 6.25 MB | 16 MB flash board |
| `Station_G2_room_server_observer_mqtt` | `default_16MB.csv` | 16 MB | 6.25 MB | 16 MB flash board |
| `Station_G3_ESP32_repeater_observer_mqtt` | `default_16MB.csv` | 16 MB | 6.25 MB | 16 MB flash board |
| `Station_G3_ESP32_room_server_observer_mqtt` | `default_16MB.csv` | 16 MB | 6.25 MB | 16 MB flash board |
| `LilyGo_TBeam_1W_repeater_observer_mqtt` | `default_16MB.csv` | 16 MB | 6.25 MB | Set in `boards/t_beam_1w.json`; required vs implicit `default.csv` |
| `LilyGo_TBeam_1W_room_server_observer_mqtt` | `default_16MB.csv` | 16 MB | 6.25 MB | same |

A board absent from the base-recipe table can still need a layout migration
when installing an expanded Full release image. A merged flash writes the
bootloader and partition table, but it does **not inherently erase NVS**.
An erase operation, relocated/resized storage, or incompatible filesystem
layout can lose settings; unchanged storage can retain them. Back up identity
and configuration before a layout migration and check them afterward.

For example, the base TLora repeater observer uses `dual_ota_1984k.csv` while
its room-server sibling uses `min_spiffs.csv`. Compare those with the actual
release layout rather than assuming a filename or role change is compatible.

**How to flash the merged firmware:**

You can flash the merged firmware using either the web flasher or the command line:

- **Web flasher (recommended):** Use the [MeshCore Observer Flasher](https://observer.gessaman.com/) to flash from your browser - no tools to install. Pick **MQTT Observer Firmware** and your device. Its Download menu also serves the individual `*-merged.bin`, erase, and bootloader files. Requires Chrome or Edge.
- **Command line:**
  ```bash
  # Build the merged binary
  pio run -t mergebin -e LilyGo_T3S3_sx1262_repeater_observer_mqtt

  # Flash at offset 0x0 (overwrites bootloader + partition table)
  esptool.py write_flash 0x0 .pio/build/LilyGo_T3S3_sx1262_repeater_observer_mqtt/firmware-merged.bin
  ```

When the installed partition layout is unchanged, normal application updates
usually retain preferences. Full Companion and infrastructure can use different
layouts on the same board; follow the exact image's installation directions.

### Build Flags
- `WITH_MQTT_BRIDGE=1` - Enable MQTT bridge (required)
- `WITH_SNMP=1` - Enable SNMP agent (optional, see [MQTT_SNMP.md](MQTT_SNMP.md))
- `MQTT_DEBUG=1` - Enable debug logging (optional)
- `WIFI_TX_POWER_DBM` overrides the board's automatic ESP32 WiFi TX limit
  for a build. The saved `wifi.tx` setting takes precedence. Modem sleep
  and TX power are configured independently.
- `DEFAULT_WIFI_POWER_SAVE_MODE` - Fresh-install WiFi modem-sleep default:
  `0` = `min`, `1` = `none`, `2` = `max`. The Cascade profile sets `0`;
  target-default builds use `1`.

#### Compile-time fresh-install defaults (`src/helpers/MQTTDefaults.h`)

Optional PlatformIO `build_flags` override defaults written when `/mqtt_prefs` is first created. They do **not** change existing saved prefs on upgrade or reflash (unless `/mqtt_prefs` is erased).

| Macro | Default | Notes |
|-------|---------|-------|
| `MQTT_DEFAULT_SLOT1_PRESET` ... `MQTT_DEFAULT_SLOT6_PRESET` | slots 1-2: `analyzer-us` / `analyzer-eu`; slots 3-6: `none` | Must be a built-in preset name, `none`, or `custom` |
| `MQTT_DEFAULT_IATA` | (empty) | e.g. `'"YYZ"'` |
| `MQTT_DEFAULT_TIMEZONE` | (empty) | e.g. `'"America/Toronto"'` |
| `MQTT_DEFAULT_TIMEZONE_OFFSET` | `0` | Fallback hours when TZ string is empty |
| `DEFAULT_WIFI_POWER_SAVE_MODE` | `1` (`none`); Cascade profile: `0` (`min`) | Fresh MQTT and standalone WebConfig WiFi setting; saved settings take precedence |

Example community build:

```ini
build_flags =
  -D MQTT_DEFAULT_SLOT1_PRESET='"meshcore-ca-1"'
  -D MQTT_DEFAULT_SLOT2_PRESET='"meshcore-ca-2"'
  -D MQTT_DEFAULT_IATA='"YYZ"'
  -D MQTT_DEFAULT_TIMEZONE='"America/Toronto"'
  -D MQTT_DEFAULT_TIMEZONE_OFFSET=-5
```

WiFi SSID/password are not compile-time configurable (operators set them per device via CLI).

Legacy `get mqtt.analyzer_us` / `set mqtt.analyzer_us` still refer to the preset name `analyzer-us`, not "whatever slot 1 default is".

## Default Configuration

The MQTT bridge comes with the following defaults for fresh installs (unless overridden by the macros above):
- **Origin**: Device name (set automatically from `set name`)
- **IATA**: (blank - must be configured for MeshCore-style topic presets such as Analyzer and TennMesh, unless `MQTT_DEFAULT_IATA` is set at build time)
- **Status Messages**: Enabled
- **Packet Messages**: Enabled
- **Raw Messages**: Disabled
- **RX Packets**: Enabled (uplink received packets)
- **TX Packets**: `advert` by default (uplink this node's own adverts; set to `on` for all TX or `off` to disable)
- **Status Interval**: 5 minutes (300000 ms)
- **Slot 1**: `analyzer-us`
- **Slot 2**: `analyzer-eu`
- **Slots 3-6**: `none` (disabled)
- **Per-slot packet filters**: `all` (every payload type is uploaded)
- **WiFi SSID**: (blank - must be configured)
- **WiFi Password**: (blank - optional for open networks)
- **WiFi Power Save**: `min` for Cascade-profile builds; otherwise `none`
  (a saved setting takes precedence)
- **Timezone**: (blank - uses UTC until configured, unless `MQTT_DEFAULT_TIMEZONE` is set at build time)
- **Timezone Offset**: 0 (fallback, no offset, unless `MQTT_DEFAULT_TIMEZONE_OFFSET` is set)
- **Repeat (forwarding)**: On (set `repeat off` for receive-only observers)

## CLI Commands

Commands work over serial and over a remote admin login unless marked *serial only*.

### MQTT Slots

`N` is the slot number, 1-6.

- `get mqttN.password` / `get mqttN.token` - Read stored slot credentials from a local USB, TCP/Ethernet, or LAN browser CLI; Companion also accepts binary command `0x42`. LoRa callers cannot read their values.

#### Set Commands
- `set mqttN.preset <name>` - Set slot N to a built-in preset. Use any `name` from [Broker Presets](#broker-presets), which also lists the few presets needing extra setup.
- `set mqttN.preset custom` - Set slot N to custom broker (configure server/port/username/password)
- `set mqttN.preset none` - Disable slot N
- `set mqttN.server <hostname>` - Set custom server hostname for slot N
- `set mqttN.port <port>` - Set custom server port for slot N (0-65535; 0 clears the override and uses a full URI's default port)
- `set mqttN.username <username>` - Set username for slot N (`custom` preset, or presets like `inwmesh` that require per-device credentials)
- `set mqttN.password <password>` - Set password for slot N (`custom` preset, or presets like `inwmesh` that require per-device credentials)
- `set mqttN.token <token>` - Set per-slot token (required for MeshRank preset)
- `set mqttN.topic <template>` - Set custom topic template (custom preset only, see below)
- `set mqttN.audience <audience>` - Set JWT audience for custom slot (enables Ed25519 JWT auth)
- `set mqttN.audience` - Clear JWT audience (reverts to username/password auth)
- `set mqttN.filter <all|none|list>` - Select payload types uploaded to this slot

Server and port apply only to `custom` slots. The username and password apply to
`custom` and to presets that take per-device credentials (`inwmesh`, `mesh-chaun14`).

#### Packet filters

Each slot has its own allowlist of payload types, by name or number:

```bash
set mqtt1.filter txt_msg,advert   # same as: set mqtt1.filter 2,4
set mqtt1.filter none             # stay connected for status/neighbors, send no packets
set mqtt1.filter                  # back to all
```

| Type | Name | Type | Name |
|------|------|------|------|
| 0 | `req` | 8 | `path` |
| 1 | `response` | 9 | `trace` |
| 2 | `txt_msg` | 10 | `multipart` |
| 3 | `ack` | 11 | `control` |
| 4 | `advert` | 12-14 | reserved (number only) |
| 5 | `grp_txt` | 15 | `raw_custom` |
| 6 | `grp_data` | | |
| 7 | `anon_req` | | |

- The filter covers `packets` and `raw` publishes for RX and TX. It does not affect
  forwarding, status, or neighbors. Changes apply live.
- `get mqttN.filter` answers in numeric form (`all`, `none`, or an ascending list).
- Filtered packets are dropped before they reach the publish queue. `get mqtt.stats`
  counts them as `filt=<n>`, and `get mqttN.diag` shows a slot's filter when it is not
  `all`. A long diag reply shortens it to `filter:<n>/16`.
- WebConfig shows the filter as a checkbox per type.

**Rolling back:** builds from the release that added filters onward ignore filters they
don't know about. Older builds reject the longer settings file and fall back to defaults,
losing WiFi and broker settings. Set every slot back to `all` before rolling back that far.

A rejected packet is dropped before it is copied into the publish queue, so a
narrow filter saves the queue slot and the per-packet work, not just the
upload. `get mqtt.stats` reports the running count as `filt=<n>`, and a slot
whose filter is not `all` shows it in `get mqttN.diag` and on the WebConfig
Stats tab -- a filtered slot otherwise looks identical to an idle healthy one.

The diag reply is capped at 160 characters. When a slot is also reporting a
long error tail, the filter is summarised as `filter:<n>/16` rather than
listed, because a list clipped mid-way would read as a different, valid
allowlist. `get mqttN.filter` always gives the exact value.

In WebConfig the allowlist is a checkbox per type under each configured slot,
with **All** / **None** shortcuts. Clearing every box is `none` (nothing
uploaded).

**Downgrade note:** rolling back to any build from this release onward is safe --
the older firmware reads the settings it understands and simply ignores the
packet filters, which revert to `all` if it saves.

Rolling back to a build released *before* this one is the case to watch: that
firmware rejects the longer settings file outright and falls back to defaults,
losing the stored WiFi credentials along with the broker config. Slots left at
the `all` default keep the file in the shorter layout those builds can read, so
if you may need to roll a node back that far, reset every slot to `all` first.


#### Example: MeshRank

MeshRank needs an account token, generated on the MeshRank website and tied to your account:
```bash
set mqtt3.preset meshrank
set mqtt3.token <token from the MeshRank website>
```

It receives status, packets, and neighbors under `meshrank/uplink/{token}/{device}/`, using
the same type suffixes as the MeshCore layout. Raw is **not** sent to MeshRank -- it is the
highest-volume topic and the broker does not consume it -- so `set mqtt.raw on` has no effect
on a MeshRank slot. Its broker does not accept the retain flag, so those publishes go out
unretained.

### Custom Brokers

```bash
set mqtt3.preset custom
set mqtt3.server your-broker.example.com
set mqtt3.port 1883
set mqtt3.username your-username
set mqtt3.password your-password
```

**Ed25519 JWT** -- for community brokers implementing the same JWT auth protocol as the
built-in presets. Setting `audience` is what switches the slot to JWT:
```bash
set mqtt3.server wss://my-broker.example.com:443/mqtt
set mqtt3.audience my-broker.example.com
```

When the server is given as a full URL with a scheme (`mqtt://`, `mqtts://`, `ws://`, `wss://`), `set mqttN.port` is optional - an explicit port in the URL is used as-is, and without one the scheme's default port applies.

With `audience` set, the device connects as `v1_{PUBLIC_KEY}` with an Ed25519-signed JWT as
the password, renews tokens before expiry (default 24h lifetime), and includes the owner
public key and email in the JWT payload if `set mqtt.owner` / `set mqtt.email` are
configured. Clear it with a bare `set mqtt3.audience` to revert to username/password.

**Local development broker** -- a LAN broker with no SSL termination. Non-TLS transports
(`ws://`, `mqtt://`) skip certificate verification entirely:
```bash
set mqtt.iata SAT          # node-wide default, used by every slot without an override
set mqtt2.iata CRP         # slot 2 publishes meshcore/CRP/... instead
get mqtt2.iata             # > CRP
set mqtt2.iata             # clear: slot 2 follows mqtt.iata again
```

The `audience` line is optional - set it if your local broker uses the same JWT auth as the production presets, or use `set mqtt3.username` / `set mqtt3.password` instead.

#### Example: Custom Broker with Custom Topic Template
```bash
ota branch beta
ota check     # check started; read again in a few seconds
ota check     # [2s ago] update available: v1.18.0.3 (...) -> v1.18.0.7 (...) (channel switch)
ota update
```

When the server is given as a full URL with a scheme (`mqtt://`, `mqtts://`, `ws://`,
`wss://`), `set mqttN.port` is optional -- an explicit port in the URL is used as-is, and
without one the scheme's default port applies.

Cached `ota check` replies include:

- `up to date: <version>`
- `update available: <current> -> <new> (<n> behind | new base | channel switch)`
- `... [partition change: cable flash]`: the new build changes the partition table,
  which OTA can't write. Flash it by cable (see [Partition Table Changes](#partition-table-changes))

| Placeholder | Value | Example |
|-------------|-------|---------|
| `{iata}` | IATA airport code | `SEA` |
| `{device}` | Device public key (64 hex chars) | `CC5D3CFD...` |
| `{token}` | Per-slot token from `mqttN.token` | `FE1B3424...` |
| `{type}` | Message type | `status`, `packets`, or `raw` |

If no custom topic is set, custom slots default to: `meshcore/{iata}/{device}/{type}`

**Note:** Topic templates only apply to `custom` preset slots. Built-in presets (analyzer-us, analyzer-eu, meshmapper, meshrank, eastidahomesh, coloradomesh, tennmesh, etc.) always use their hardcoded topic format.

### MQTT Shared Commands

These settings apply across all MQTT slots:

#### Get Commands
- `get mqtt.origin` - Get device origin name
- `get mqtt.iata` - Get IATA code
- `get mqtt.presets` - List available MQTT presets (paginated, comma-separated)
- `get mqtt.presets <start>` - Continue list from index shown in `... next:<idx>`
- `get mqtt.status` - Get MQTT status summary (connection info per slot, plus the periodic neighbors schedule when `mqtt.neighbors` is on)
- `get mqtt.packets` - Get packet message setting (on/off)
- `get mqtt.raw` - Get raw message setting (on/off)
- `get mqtt.rx` - Get RX packet uplinking setting (on/off)
- `get mqtt.advert.verify` - Get advert signature filtering setting (on/off)
- `get mqtt.tx` - Get TX packet uplinking setting (on/off/advert)
- `get mqtt.interval` - Get status publish interval
- `get mqtt.neighbors` - Get periodic neighbors publishing setting (on/off; neighbors-enabled builds)
- `get mqtt.neighbors.interval` - Get neighbors publish interval in hours (neighbors-enabled builds)
- `get mqtt.ntp` - Get effective NTP server hostname
- `get mqtt.ntp.diag` - Probe every configured NTP server for connectivity (does not change the clock; serial console shows each server's reported time, LoRa shows a compact `<server> ok|fail` list)
- `get mqtt.owner` - Get owner public key (local connections only)
- `get mqtt.email` - Get owner email address (local connections only)

#### Set Commands
- `set mqtt.origin <name>` - Set device origin name
- `set mqtt.iata <code>` - Set IATA code (auto-uppercased)
- `set mqtt.status on|off` - Enable/disable status messages
- `set mqtt.packets on|off` - Enable/disable packet messages
- `set mqtt.raw on|off` - Enable/disable raw messages
- `set mqtt.rx on|off` - Enable/disable RX (received) packet uplinking
- `set mqtt.advert.verify on|off` - Skip received adverts whose signature fails (default off)
- `set mqtt.tx on|off|advert` - Set TX packet uplinking mode:
  - `on` - Uplink all transmitted packets
  - `advert` - Uplink only this node's own advert packets (self-originated)
  - `off` - Disable TX packet uplinking
- `set mqtt.interval <minutes>` - Set status publish interval (1-60 minutes)
- `set mqtt.neighbors on|off` - Enable/disable periodic neighbors publishing (neighbors-enabled builds; read live, no restart)
- `set mqtt.neighbors.interval <hours>` - Set neighbors publish interval (12-336 hours, default 24; neighbors-enabled builds)
- `set mqtt.ntp <hostname>` - Set custom NTP server (validated with immediate sync); `none` reverts to default
- `set mqtt.owner <64-hex-char-public-key>` - Set owner public key
- `set mqtt.email <email>` - Set owner email address

### WiFi Commands

#### Get Commands
- `get wifi.ssid` - Get WiFi SSID
- `get wifi.pwd` - Get WiFi password
- `get wifi.status` - Get WiFi connection status, IP, RSSI, and uptime
- `get link.dns` - Show the live DNS resolver list, the selected medium's gateway, and each medium's leased DNS servers (`-` means empty; `none` means never leased). Long lease lists may be truncated to fit the CLI reply.
- `get wifi.powersave` - Get WiFi power save mode (none/min/max)

#### Set Commands
- `set wifi.ssid <ssid>` - Set WiFi SSID
- `set wifi.pwd <password>` - Set WiFi password
- `set wifi.powersave none|min|max` - Set WiFi power save mode

> **Note:** The value is everything after the first space (spaces in SSID/password are fine). Do not wrap in quotes - they are stored literally. Max length: 31 characters (SSID), 63 (password). For open networks, use `set wifi.pwd ` with nothing after the space.
  - `none` - No power saving (best performance, highest power consumption)
  - `min` - Minimum power saving (balanced performance and power)
  - `max` - Maximum power saving (lowest power consumption, may affect performance)

On an ESP32 MQTT Companion, the Companion-owned `mesh-wifi` setting is the
canonical WiFi power-save value. It is exposed in Companion WebConfig and the
binary Companion protocol. Full Companion also exposes it on the USB terminal
and TCP port 5002, but rejects `none` because its BLE transport requires modem
sleep. Changing Companion device power saving does not overwrite this value.

### Timezone Commands

#### Get Commands
- `get timezone` - Get timezone string (e.g., "America/Los_Angeles")
- `get timezone.offset` - Get timezone offset in hours (-12 to +14)

#### Set Commands
- `set timezone <string>` - Set timezone string (IANA format or abbreviation)
- `set timezone.offset <offset>` - Set timezone offset in hours (-12 to +14)

#### Supported Timezone Formats
- **IANA strings**: `America/Los_Angeles`, `Europe/London`, `Asia/Tokyo`, etc.
- **Common abbreviations**: `PDT`, `PST`, `MDT`, `MST`, `CDT`, `CST`, `EDT`, `EST`, `BST`, `GMT`, `CEST`, `CET`
- **UTC offsets**: `UTC-8`, `UTC+5`, `+5`, `-8`, etc.

### Device & Radio Commands

These are standard MeshCore commands, not MQTT-specific, but important for observer setup:

#### Get Commands
- `get name` - Get device name
- `get repeat` - Get repeat (forwarding) status (on/off)
- `get freq` - Get radio frequency
- `get public.key` - Get device public key (for migration)

#### Set Commands
- `set name <name>` - Set device name (also sets MQTT origin)
- `set repeat on|off` - Enable/disable packet forwarding (use `off` for receive-only observers)
- `set prv.key <64-hex-char-key>` - Restore private key (for migrating identity from another device)
- `set tx <dBm>` - Set transmit power

### MQTT enable and logging commands

These commands are shared by MQTT-capable Companion and infrastructure roles:

- `get mqtt.enabled` - Read the saved MQTT master switch.
- `set mqtt.enabled on|off` - Connect or disconnect MQTT without erasing broker settings.
- `get mqtt.running` - Check whether the MQTT service is running.
- `get mqtt.status` - Check individual broker connections.
- `get usb.logging` / `set usb.logging on|off` - Control USB logging independently.
- `get logging.output` / `set logging.output off|usb|wifi|both` - Select both outputs on images with USB logging and MQTT.

For the 1.17.1.5 ESP32 USB sleep workaround, run `set powersaving off` before
enabling USB logging. Use `get powersaving` to verify it. WiFi-only logging
does not need this workaround while the infrastructure MQTT service is running.

RS232 and ESP-NOW bridges use `bridge.enabled` and `bridge.source`; those
are separate from MQTT packet direction controls `mqtt.rx` and `mqtt.tx`.

### SNMP Commands

Observer nodes include an optional SNMP v2c agent that exposes radio stats, MQTT
connectivity, memory usage, and network information to standard monitoring tools.

#### Get Commands
- `get snmp` - Get SNMP agent status (on/off)
- `get snmp.community` - Get SNMP community string

#### Set Commands
- `set snmp on|off` - Enable/disable SNMP agent (restart required)
- `set snmp.community <string>` - Set SNMP community string (restart required, default: `public`)

See [MQTT_SNMP.md](MQTT_SNMP.md) for setup and the full OID reference.

### Web Configuration Portal

The portal configures WiFi, radio, MQTT slots, and filters from a browser. It is off by
default on a configured node.

#### CLI commands
- `start webconfig` -- start the portal. If WiFi is already configured and
  connected, it binds to the node's **LAN** IP and requires the admin password
  to log in. If WiFi is **not** configured (`wifi.ssid` empty), it raises the
  setup AP instead (same as first boot).
- `start webconfig ap` -- force the **setup AP** even when WiFi is configured.
  The MQTT bridge must be stopped first (`set mqtt.enabled off`); the AP owns the
  radio. Used for re-provisioning in the field.
- `stop webconfig` -- stop the portal and free its resources. LAN mode runs until
  this is issued; the setup AP also auto-stops after an idle timeout (default 10
  minutes with no station associated).

#### First-boot / setup-AP behavior
On a node with no saved WiFi, the display shows the setup hotspot and
<http://192.168.4.1/>. Standard display builds use `MC-XX` (the first byte of
the public key). Headless builds normally use `MeshCore-Setup-XXXX` (the first
two bytes). If the hotspot times out on a repeater, tap the user button to
**Wi-Fi Setup**, then hold to start it again. Complete the wizard and choose
**Save & reboot** to join the configured network.

#### Modes and authentication
- **Setup AP**: first-time provisioning with no saved WiFi SSID does not require
  an admin login. With a saved SSID, both a recovery AP and `start webconfig ap`
  require the existing admin password, when configured, before settings can be
  changed. Joining the AP does not grant permission to replace that password.
  Only the SoftAP interface serves the setup API, including while saved-network
  recovery retries the station connection. An 8–15 character printable ASCII
  admin password also protects the WiFi network with WPA2. Other accepted
  passwords leave the WiFi network open and require the HTTP admin login.
- **LAN**: requires the configured admin password (same one used for remote CLI
  admin). Images deliberately configured without an admin password retain their
  no-password policy. Sessions use a cookie with a sliding idle expiry (default
  20 minutes).

For WebConfig admin sign-in, reload any older browser tab. First request
`GET /api/login` to obtain a one-time nonce, then send `nonce` and `proof`
as JSON to `POST /api/login`. The proof is uppercase hexadecimal HMAC-SHA256
using the UTF-8 password as the key and `WebConfig login v1:` followed by
the nonce as the message. Use `X-WebConfig-Explicit-Login: 1` on both
requests to sign in during setup. Challenges expire after 60 seconds.
On HTTP 409, fetch a fresh nonce. HTTP still exposes the session cookie and
other traffic to the network, so use a trusted connection.

When an admin login is required, `/api/login` applies the same limits on LAN and
the recovery AP. Five failed logins from one address lock that address for 30
seconds after its fifth failure. A shared budget allows a burst of six failures
across all addresses and refills one allowance every 6 seconds. When it is
exhausted, even correct credentials receive HTTP 429 until an allowance returns.
A successful login clears only that address's failure count, not the shared
budget. The [room browser](docs/room_services.md#local-wi-fi-chat-on-esp32) has a
separate password budget; signing in through one endpoint does not clear the
other's failures.

**Applying changes.** MQTT settings apply live. Radio settings apply at reboot. Changing
WiFi saves and reboots; find the node's new IP on your router. If the portal is
unreachable, the serial CLI always works.

#### Applying changes
- **Radio** (freq/BW/SF/CR): persisted but applied only on reboot; the UI shows
  a "reboot to apply" hint.
- **WiFi SSID/password**: changing these in LAN mode saves and reboots so the
  node reconnects on the new network (the page will drop; find the new IP on
  your router). In the setup wizard, saving always reboots.
- **MQTT publishing toggles / slot config**: applied live to the running bridge
  (no reboot needed).
- **NTP server**: saved immediately; the time sync runs in the background --
  verify with `get mqtt.ntp.diag`.

Observer builds with a screen:

| Command | Purpose | Default |
|---------|---------|---------|
| `get/set display.timeout <0-3600>` | Seconds before the screen blanks; `0` keeps it on | 60 |
| `get/set display.flip on\|off` | Rotate 180 degrees. Survives updates, so check it if a screen looks upside down | off |

Tap the panel or press USER to wake or blank the screen.

- **Portal UI** -- run the mock backend and open the real portal in a browser:
  `python3 scripts/webconfig_mock_server.py` (add `--setup` for the first-boot
  wizard), then browse to `http://localhost:8080/`. It serves `webui/index.html`
  and mirrors the firmware's `/api/*` contract (reqid handshake, reboot gating,
  validation, secret masking), so the portal JS runs against realistic
  responses. Stdlib only; no account.
- **Boot / WiFi / MQTT / CLI / OLED** -- the Wokwi ESP32-S3 sim. Build
  `pio run -e Heltec_v3_repeater_observer_mqtt_sim -t mergebin` (LoRa radio
  stubbed via `SimRadio`, WiFi pre-seeded to `Wokwi-GUEST`), then run the sim
  from `wokwi.toml`/`diagram.json` (VS Code Wokwi extension or `wokwi-cli`).
  Outbound MQTT works on the free gateway; incoming (browser -> on-device portal)
  needs Wokwi's paid Private Gateway -- use the mock backend above for portal UI.

`get/set radio.watchdog <0-120>` (minutes, default 5, `0` disables). If the radio sees no
packet, interrupt, or successful TX for that long, the firmware restarts receive mode.
This recovers radios that stop reporting interrupts without a reboot. On meshes that are
silent for long stretches, raise the interval or set `0`.

### Bridge

| Command | Purpose |
|---------|---------|
| `get/set bridge.enabled on\|off` | Master switch for the bridge |
| `get/set bridge.source rx\|tx` | For RS232 and ESP-NOW bridges. For MQTT, use `mqtt.rx` / `mqtt.tx` |

### SNMP

`set snmp on|off` and `set snmp.community <string>` (default `public`) take effect after a
restart. See [MQTT_SNMP.md](MQTT_SNMP.md).

### Diagnostics

| Command | Shows |
|---------|-------|
| `get mqtt.status` | Each slot's state; while periodic neighbors run, `nbr: <next>/<last>` |
| `get mqttN.diag` | Last error for slot N (TLS, socket, clock) and its filter |
| `get mqtt.stats` | Heap, queue depth, outbox, drops, `filt=`, `badsig=` |
| `get mqtt.stacks` | Free stack bytes per task: `b=` bridge, `l=` loop, `a=` async_tcp, `mN=` slot N client task |
| `get crash` | Last panic read from the flash core dump at boot: task, `pc`, `exc` (EXCCAUSE), `va` (EXCVADDR), ELF `sha` prefix, up to 8 backtrace PCs (`!` = corrupt backtrace); `none` if there was none |
| `clear crash` | Erase the flash core dump and forget the record |
| `get mqtt.config.valid` | `valid` when the saved MQTT settings pass validation |
| `memory` | Heap, internal RAM, largest free block, PSRAM |
| `tls.bundletest <host[:port]>` | Test a TLS handshake against the built-in certificate bundle |

## MQTT Topics

| Topic | Contents |
|-------|----------|
| `meshcore/{IATA}/{PUBLIC_KEY}/status` | Node status and stats. QoS 1, retained except on `meshrank` and `waev` |
| `meshcore/{IATA}/{PUBLIC_KEY}/packets` | Decoded packet with RF data |
| `meshcore/{IATA}/{PUBLIC_KEY}/raw` | Raw packet hex |
| `meshcore/{IATA}/{PUBLIC_KEY}/neighbors` | Zero-hop repeater neighbors with SNR, age, and scopes. QoS 0 |

`{PUBLIC_KEY}` is 64 hex characters. MeshRank uses `meshrank/uplink/{token}/{PUBLIC_KEY}/<type>`.

**Neighbors** publish after `discover.scopes`, or every `mqtt.neighbors.interval` hours
when periodic neighbors run. Which slots get the periodic snapshot:

- `mqttN.neighbors on` or `off` decides for that slot.
- `mqttN.neighbors auto` (the default) follows the node: `mqtt.neighbors on` sends to
  the slot; `mqtt.neighbors auto` (the default) sends only if the slot's preset asks
  for neighbor data (`cascadiamesh`, `chimesh`, `comchan`, `meshat.se`, `meshmapper`,
  `rflab`, `virginiamesh`).
- `mqtt.neighbors off` stops periodic snapshots on every slot.

### Neighbors Topic: `meshcore/{IATA}/{DEVICE_PUBLIC_KEY}/neighbors`
Cached zero-hop repeater neighbors with SNR, last-heard age, and flood-allowed scopes. Published on `discover.scopes` or periodically when `mqtt.neighbors` is enabled (observer builds with neighbors compiled in; non-PSRAM builds cap the table at 20 entries and set `truncated`). Goes to every configured slot's `neighbors` topic at QoS 0, retained only where the preset allows it.

Periodic publishing first runs a 60-second zero-hop neighbor refresh equivalent to `discover.neighbors`, then queries the refreshed table for scopes and publishes when the scope-query phase completes.

Manual `discover.scopes` normally queries the current cache in one shot. If a `discover.neighbors` refresh is already collecting responses -- whether started from the CLI or by the periodic timer -- the scope queries are queued behind its 60-second window instead, so they run against the refreshed table. The reply reports the wait, e.g. `OK - scopes queued (47s discovery remaining)`. A queued one-shot request survives `set mqtt.neighbors off`; only the periodic timer's own refresh is cancelled by it.

While `mqtt.neighbors` is on, `get mqtt.status` appends `nbr: <next>/<last>` -- time to the next automatic publish (`3h12m`, `12m`, `45s`, or `active`/`due`) and the last publish result (`ok`, `failed`, or `none`).

**Note**: `{DEVICE_PUBLIC_KEY}` is the device's public key in hexadecimal format (64 characters). MeshRank slots use `meshrank/uplink/{token}/{DEVICE_PUBLIC_KEY}/neighbors` instead.

## JSON Message Formats

All timestamps are UTC with an explicit `+00:00` offset.

### Status

```json
{
  "status": "online|offline",
  "timestamp": "2024-01-01T12:00:00.000000+00:00",
  "origin": "Device Name",
  "origin_id": "DEVICE_PUBLIC_KEY",
  "model": "device_model",
  "firmware_version": "firmware_version",
  "radio": "radio_info",
  "client_version": "meshcore/{firmware_version}",
  "repeat": "on|off",
  "stats": {
    "battery_mv": 4100,
    "uptime_secs": 3600,
    "packets_sent": 42,
    "packets_received": 128,
    "errors": 0,
    "queue_len": 0,
    "noise_floor": -110,
    "tx_air_secs": 12,
    "rx_air_secs": 340,
    "recv_errors": 2,
    "internal_heap": 102400
  }
}
```

**Notes:**
- Timestamps are always emitted in UTC with an explicit `+00:00` offset.
- The `stats` object is only included when at least one stat value is available; individual fields are omitted when their value is unavailable.
- `packets_sent` / `packets_received` are cumulative totals since boot (flood + direct), sourced from the dispatcher counters.
- `radios` appears only while radio2 is on (`rx` or `rxtx`) with the MeshCore protocol; see [radio2 (MediaMesh)](#radio2-mediamesh) below.

```json
{
  "origin": "MeshCore-HOWL",
  "origin_id": "A1B2C3D4E5F67890...",
  "timestamp": "2024-01-01T12:00:00.000000+00:00",
  "type": "PACKET",
  "direction": "rx|tx",
  "time": "12:00:00",
  "date": "01/01/2024",
  "len": "45",
  "packet_type": "4",
  "route": "F|D|T|U",
  "payload_len": "32",
  "raw": "F5930103807E5F1E...",
  "SNR": "12.5",
  "RSSI": "-65",
  "score": "234",
  "hash": "A1B2C3D4E5F67890",
  "path": ["aa", "bb", "cc"]
}
```

**Notes:**
- All numeric fields (`len`, `packet_type`, `payload_len`, `SNR`, `RSSI`, `score`) are formatted as JSON strings.
- `time` and `date` are always UTC (`HH:MM:SS` and `DD/MM/YYYY`); `timestamp` is UTC with an explicit `+00:00` offset.
- `SNR`, `RSSI`, and `score` are only present for RX packets (received from radio). TX packets omit these fields since the packet originates from this node.
- The firmware captures `score` when it receives the packet and uses it to calculate the flood-rebroadcast delay. The observer keeps that score through radio profile changes and MQTT retries. It scales the score by 1000 to match the serial RX log, so `0.234` appears as `"234"`. It omits the field when the score is unavailable.
- `rx_radio_id` / `tx_radio_id` and `mediamesh` are only present for packets received or sent on radio2; see [radio2 (MediaMesh)](#radio2-mediamesh) below.
- `path` is only present for direct-route packets that carry path data. It is a JSON array of lowercase hex hop tokens, one element per hop - e.g. `["aa","bb","cc"]` for single-byte hashes, or `["aaaa","bbbb"]` for multi-byte hashes. This matches the `path` representation emitted by [meshcore-packet-capture](https://github.com/agessaman/meshcore-packet-capture).

```json
{
  "origin": "MeshCore-HOWL",
  "origin_id": "A1B2C3D4E5F67890...",
  "timestamp": "2024-01-01T12:00:00.000000+00:00",
  "type": "RAW",
  "data": "F5930103807E5F1E..."
}
```

### Neighbors

```json
{
  "timestamp": "2024-01-01T12:00:00.000000+00:00",
  "origin": "MeshCore-HOWL",
  "origin_id": "A1B2C3D4E5F67890...",
  "total_neighbors": 2,
  "queried_neighbors": 2,
  "truncated": false,
  "self": { "scopes": "DEN,APRS", "default_scope": "*" },
  "neighbors": [
    { "pubkey": "0011223344556677...", "snr": 9.75, "heard_secs_ago": 42,
      "scopes": "DEN,APRS", "status": "responded" },
    { "pubkey": "8899AABBCCDDEEFF...", "snr": 12.5, "heard_secs_ago": null,
      "scopes": "DEN", "status": "responded" }
  ]
}
```

`total_neighbors` is the size of the neighbor-table snapshot the cycle started
from, `queried_neighbors` how many scope requests were confirmed transmitted, and
`truncated` whether the buffer filled before every entry fit. All three are
always present. The `neighbors` array can therefore be shorter than
`total_neighbors` -- compare its length against that field rather than assuming
the table is complete.

`heard_secs_ago` is `null`, as in the second entry above, when the age cannot be
computed: the neighbor was last heard before the clock was set, so the stored
stamp and the current clock come from different epochs and their difference is
meaningless (see `UPSTREAM_BUGS.md` #1). **Consumers must treat `null` as
unknown, not as zero** -- the key is always present, so a missing key means an
older firmware, and a `null` never means "heard just now". A neighbor that
answers the scope query has its stamp refreshed, so a `null` age normally clears
itself on the next publish cycle.

**Connections.** Each slot reconnects with exponential backoff, then drops to a slow
periodic retry (`mqtt.breaker.interval`, default 30 min). Packets queue while a slot is down. When the network route changes
(Ethernet to WiFi or back), every slot disconnects cleanly and retries at once on the new
route. Each medium keeps its own DHCP DNS servers. When Wi-Fi or Ethernet drops and
comes back, every slot retries at once; a session the outage cut does not count against
the broker, unless the link keeps dropping within 30 s of coming up (40 s when the slot is
still marked connected at the polled edge).

`self.radio2` and each neighbor's `radio2` are described under
[radio2 (MediaMesh)](#radio2-mediamesh) below.

### radio2 (MediaMesh)

An observer with radio2 tags what used it, so analyzers can tell MediaMesh
traffic and MediaMesh repeaters apart (CoreScope draws MediaMesh paths
differently). Every key below is optional and absent otherwise: main-radio
messages are byte-for-byte unchanged, no topic changes, and radio2 packets were
already published before, untagged. Consumers that do not know these keys
ignore them.

**Status:** while radio2 is on with the MeshCore protocol, a `radios` list, the
multi-radio convention CoreScope reads (`id` + `radio`, its #1869). `radio`
stays the main radio.
```json
"radios": [{ "id": "radio2", "radio": "911.150000,250.0,7,5", "mode": "rxtx", "mediamesh": true, "temporary": false }]
```
`mode` is `rx` or `rxtx`; `temporary` is `true` while a `tempradio2` runs.

**Packets and raw:** a packet received on radio2 adds `"rx_radio_id": "radio2"`,
one sent on radio2 adds `"tx_radio_id": "radio2"`, and both add
`"mediamesh": true` (a JSON boolean). The packet's own profile decides
(`Packet::radio_profile`, captured on receive), not the radio's profile at
publish time. A packet sent on both profiles is published once per
transmission, and only the radio2 copy is tagged.

**Neighbors:** the neighbor refresh asks for each neighbor's radio2 profile (bit
`0x02` of `DISCOVER_REQ`, see `docs/radio_profiles.md`) and reports it:
```json
"self":      { "scopes": "DEN", "default_scope": "*",
               "radio2": { "radio": "910.525000,250.0,7,5", "mode": "rxtx", "temporary": false } },
"neighbors": [
  { "pubkey": "0011…", "…": "…", "radio2": { "radio": "911.150000,250.0,7,5", "mode": "rx", "temporary": false } },
  { "pubkey": "8899…", "…": "…", "radio2": { "mode": "off" } }
]
```
`mode` is `rx`, `rxtx` or `off`; `radio` and `temporary` only when it is not
`off`. **A missing `radio2` means unknown, never off.** These are cached,
last-known reports, not confirmation that a neighbor answered this cycle.
Repeaters keep a 24-entry RAM cache with no age expiry; a response without a
trailer preserves the cached report. New reports update an existing entry.
When full, an on report replaces an off entry first, then entries in rotation
if all are on; an off report for an uncached node is dropped. Evicted reports
become unknown. Room servers keep the report with each neighbor instead;
a response without a trailer clears it to unknown. Neither role refreshes
a cached report when the neighbor does not answer. `self.radio2` is left out
while this node's radio2 is off.

**USB packet log (serial observers, e.g. nRF52 with meshcoretomqtt):** a
repeater or room server that receives a packet on radio2 prints a line of its
own between the packet's `RAW` and `RX` lines:
```
12:34:56 - 29/10/2026 U RAW: 15A3…
12:34:56 - 29/10/2026 U RADIO: radio2
12:34:56 - 29/10/2026 U: RX, len=64 (type=4, route=F, payload_len=48) SNR=9 RSSI=-71 score=1000 time=88 hash=…
```
For a packet it sends, it prints the frame as sent ahead of the `TX` line, in
the same order, with the marker when the packet goes out on radio2:
```
12:34:57 - 29/10/2026 U RAW: 15A4…
12:34:57 - 29/10/2026 U RADIO: radio2
12:34:57 - 29/10/2026 U: TX, len=65 (type=4, route=F, payload_len=48)
```
Before this, a `TX` line had no `RAW` of its own, so meshcoretomqtt published
each transmission with the last frame it had received. Now it publishes the
frame actually sent, and an observer's own radio2 transmissions show it runs
MediaMesh.

The `RX` and `TX` lines are unchanged, so readers that match them to the end
(meshcoretomqtt does) keep working, and a reader that does not know `RADIO:`
skips the line. One that does applies it to the next `RX` or `TX` line only (a
new `RAW` line drops it) and publishes the same `rx_radio_id`/`tx_radio_id` and
`mediamesh` keys as above. Only repeaters and room servers print these lines:
reception from their raw-receive hook, transmission from `mesh::usbLogTxFrame`,
which the dispatcher calls just before its `TX` line. Other roles leave that
weak function undefined, so Companion builds pay only a null test, and compact
logging (`R`/`T` hex lines) is unchanged.

**Companion observers (RemoteTerm, meshcore-packet-capture):** radio2 RX logs
have a two-byte marker `[0x92, 0xA1]` immediately before the unchanged `0x88`
SNR/RSSI/raw-packet frame. Existing apps can ignore the marker and keep receiving
logs. Marker-aware apps can publish `rx_radio_id: radio2`; a MediaMesh-specific
label also depends on the configured radio2 preset. No device setting is needed.
Firmware keeps the marker and packet together through queuing and partial
writes. See `docs/companion_protocol.md` for parsing and older-firmware behavior.

## Key Features

### Connection Handling
- Automatic reconnection with exponential backoff per slot; a slot that stays down through
  the full backoff ladder is retried on a slow periodic probe instead of hammering the broker
- Packets are queued while a slot is disconnected and flushed when it recovers

### Raw Radio Data Capture
- Captures actual raw radio transmission data (including radio headers)
- Provides accurate SNR/RSSI values from actual radio reception (RX packets only)
- Independent RX and TX packet uplinking - both can be active simultaneously
- TX advert mode: selectively uplink only this node's own advert packets

**Authentication** is fixed per preset: Ed25519 JWT (username `v1_{PUBLIC_KEY}`, renewed
before expiry), username/password (built in, or per slot), or none.

## Build Configuration

### NTP Time Synchronization
- Automatic time synchronization with NTP servers (required for JWT authentication)
- Default primary: `pool.ntp.org`; built-in fallbacks (tried sequentially on failure): `time.google.com`, `time.cloudflare.com`, `time.aws.com`, `time.nist.gov`
- Custom primary via `set mqtt.ntp <hostname>`; `set mqtt.ntp none` reverts to default
- `set mqtt.ntp` runs an immediate sync (primary only, so a typo fails fast) when WiFi is connected and the bridge is running
- `get mqtt.ntp` returns the effective primary hostname
- `get mqtt.ntp.diag` probes every configured server (primary + fallbacks) for connectivity and reports each server's time without changing the system clock - a pure diagnostic
- Periodic time updates (every hour) on the effective primary only
- Proper UTC system time handling

### Authentication
The auth mode is fixed per preset (see [Broker Presets](#broker-presets)). Three modes are used:
- **JWT Authentication**: Ed25519-signed tokens for brokers that expect JWT (most WSS presets). For `custom` slots, JWT is used when `audience` is set.
- **Username/Password**: Some presets ship fixed credentials embedded in firmware (`tennmesh`, `nashmesh`, `ctmesh` - plain MQTT, no TLS); others (`inwmesh`, `custom`) take per-slot credentials via `mqttN.username` / `mqttN.password`.
- **None**: `meshrank` (account token carried in the topic) and `eastidahomesh` connect without broker auth.
- **Username Format** (JWT): `v1_{UPPERCASE_PUBLIC_KEY}`
- **Automatic Token Renewal**: Tokens are renewed before expiration

The LilyGo T-LoRa V2.1-1.6 observer envs are parked (trailing `_` in the env name)
because the image no longer fits its 4 MB flash.

Upgrading from firmware that used an older settings layout -- including the pre-slot format
(`mqtt.analyzer.us`, `mqtt.server`, ...) -- needs no manual intervention: the device converts
its stored configuration on the first boot after the update and keeps your brokers, origin,
IATA, message types, WiFi, and timezone. Verify with `get mqtt.status` afterwards.

- `mqtt.analyzer.us = on` -> Slot 1 preset: `analyzer-us`
- `mqtt.analyzer.eu = on` -> Slot 2 preset: `analyzer-eu`
- Custom server configured -> Slot 3 preset: `custom` with host/port/username/password preserved
- All other settings (origin, IATA, message types, WiFi, timezone) are preserved as-is

The one exception is firmware old enough to predate the separate observer settings file: on
that upgrade path the MQTT slot and WiFi configuration cannot be recovered and must be
re-entered. For the per-format details, see
[MQTT_INTERNALS.md](MQTT_INTERNALS.md#settings-upgrade--migration).

## Troubleshooting

**No WiFi:**

```bash
get wifi.ssid
get link.status            # shows the disconnect reason
set wifi.powersave none
```

#### No MQTT Messages Appearing
```
get mqtt.enabled
set mqtt.enabled on
get mqtt.rx                # Should be "on"
set mqtt.rx on
get mqtt.status            # Check per-slot connection status
get mqtt1.diag             # Last slot error details (TLS/sock/time)
get mqtt2.diag
get mqtt3.diag
get mqtt1.preset           # Verify slots are configured
get mqtt.iata              # IATA must be set for MeshCore-topic presets (e.g. Analyzer, ColoradoMesh, TennMesh)
```

**JWT brokers reject the login:** check the clock with `get mqtt.ntp.diag`.

**Slots connect, then drop a few seconds later and the queue stays full:** usually a weak WiFi
uplink. The small handshake frames get through, but full-size publishes do not.

```bash
get link.status            # signal below about -70 dBm is marginal
set wifi.txpower 20        # raise the TX power cap; `default` reverts
```

Most builds, the Station G3 included, start at the 11 dBm build default (`MQTT_WIFI_TX_POWER`).

## Fault Alerts

The node can post a message on a LoRa group channel when WiFi or a broker stays down. See
[ALERTS.md](ALERTS.md).

## Developer Documentation

Source layout, upstream integration points, settings file format, and local testing:
[MQTT_INTERNALS.md](MQTT_INTERNALS.md).
