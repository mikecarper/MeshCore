<!-- meshcore-hosted-doc-link:start -->
<p class="meshcore-hosted-doc-link"><a href="https://mikecarper.github.io/MeshCore/full_companion_features/">View this page on MeshCore Docs</a>.</p>
<!-- meshcore-hosted-doc-link:end -->

# Full Companion: turn features on and off

For side-by-side Companion and infrastructure commands, see
[feature switches by role](role_feature_switches.md). MQTT and logging controls
differ between these roles.

For optional encoder, buzzer and notification/GPS/Bluetooth LED assignments,
see [rotary controls and external notification outputs](rotary_input.md).

Use the exact `companion_radio_full` image for your board. Full includes its
supported transports and MOTA sending in one firmware; ordinary settings do
not require rebuilding it. USB remains the normal way to update the Companion
itself. WiFi/Bluetooth updates are optional, and Full does not install LoRa
MOTA packages on itself.

New **Heltec T114** Full images automatically detect the optional screen and
also run without it. Choose **Heltec T114** in the firmware picker for either
board configuration; see the [T114 update guide](heltec_t114.md).

**Wio WM1110** also has a combined `wio_wm1110_companion_radio_full` profile.
It keeps Bluetooth and adds the dev kit's CH340C USB-to-UART connection at
115200 baud. This is `Serial1`, not native nRF52 USB CDC: it does not create
a second USB logging port, require USB DTR, or infer a disconnect when a CDC
session changes. `get usb.mode` reports `uart`. The wired interface starts
in the text terminal and accepts the same framed Companion handoff and
explicit terminal commands described below. Logging is off by default;
when enabled, it owns the wired text stream rather than mixing log text into
binary Companion replies. BLE remains an independent link.

WM1110 Full retains 350 contacts, 40 channels and 256 normal queued frames,
and the shared mOTA source workspace described for nRF52 Full below. The old
BLE-only target remains available for exact historical builds. Adding this
wired Companion interface does not qualify automatic USB bootloader entry or
change the board's firmware programming requirements. The new UART backend
has host-side regression tests; live WM1110 hardware validation is still needed.

**Wio Tracker L1** Full uses one image for the OLED, E-Ink, Lite and Pro
models. It detects the screen at startup and also runs headless. The E-Ink
idle timeout defaults to 15 minutes; saved display settings take precedence.
The 1W model keeps its separate image. Use USB to move from an older
`WioTrackerL1Eink` image to `WioTrackerL1_companion_radio_full`; historical
LoRa OTA target identities remain separate.

**Cardputer-Adv** Full combines USB and Bluetooth with the keyboard UI in
`M5Stack_Cardputer_Adv_companion_radio_full`. USB remains available when
Bluetooth is disabled. WiFi and Bluetooth run one at a time; select the
wireless transport and reboot as shown below. Full retains 350 contacts,
40 channels and 256 queued messages. During an mOTA session, 128 queue
slots remain available while the other half holds its workspace. Sync
pending messages before starting if more than 128 are queued. The older
USB and BLE build names remain available for explicit compatibility builds.
When moving from the older BLE image, forget the previous phone pairing and
pair again if necessary; Full uses NimBLE and keeps the saved PIN.

The Wireless Paper Full memory-sharing update keeps 350 contacts and 256
queued messages normally. During an mOTA session, 128 message slots are
available while the other half holds its workspace. If more than 128 unread
messages are queued, sync them with an app before starting mOTA. Disconnecting
the source or turning it off returns all 256 slots. Idle WiFi mOTA listening
does not borrow the queue. See the [1.17.1.5 release guide](old-releases/1.17.1.5.md)
for the corrected download; the earlier `aa20e927` Wireless Paper image has
150 contacts.

## Open the text terminal

Close the app or serial monitor using the USB port, then open a terminal at
115200 baud, or use the [USB web console](https://flasher.meshcore.io/console).
A fresh Full Companion boot or observable USB session reset starts in ASCII
text mode. If it is already in Binary
Companion mode, send this line once and wait for the terminal banner:

```text
+++MESHCORE-TERM-START
```

Run `help`, `board`, and `version` to inspect the device. On ESP32 you can
alternatively open the node's LAN address and select **CLI**, or connect with
`nc DEVICE_IP 5002`. Both use the same terminal commands as USB, including
`import meshcore://...`, `list`, `to`, and `send`. Use `disconnect` to release
a browser/TCP session. See [the terminal guide](terminal_chat_cli.md).
When finished, send `+++MESHCORE-TERM-STOP`, close the terminal, and reconnect
your Companion app. These are local text commands; an app's custom-variable
editor does not necessarily forward them.

## Common switches

| Feature | Turn on | Turn off | When it takes effect |
| --- | --- | --- | --- |
| Device power saving | `set powersaving on` | `set powersaving off` | Immediately; saved |
| LoRa receive power saving | `set radio.rxps on` | `set radio.rxps off` | Saved; radio applies when available |
| Radio chip RX boost | `set radio.rxgain on` | `set radio.rxgain off` | Immediately; saved; supported radios only |
| External FEM RX boost | `set radio.fem.rxgain on` | `set radio.fem.rxgain off` | Immediately; saved; controllable FEM only |
| External FEM TX gain | `set radio.fem.txgain on` | `set radio.fem.txgain off` | Immediately; saved; controllable PA only |
| ESP32 USB packet/debug logging | For 1.17.1.5: `set powersaving off`, then `set usb.logging on` | `set usb.logging off` | Immediately; saved; logging owns the USB terminal |
| nRF52 separate USB logging port | `set usb.logging on reboot` | `set usb.logging off reboot` | Saves and reboots to add/remove the second USB port |
| nRF52 one-port packet stream | `set usb.logging stream reboot` | `set usb.logging off` | Saved; CLI and packets share the primary port for stock serial bridges |
| ESP32 browser settings | `set webui on` | `set webui off` | Saved; starts/stops WebConfig |
| ESP32 temporary setup portal | `start webconfig ap` | `stop webconfig` | This session; opens a setup network/QR where available |
| ESP32 WiFi firmware uploader | `start ota` or `start ota ap` | `stop ota` | This session; only usable with two application slots |
| Temporary MOTA radio window | `tempradio 910.525,250,5,5,120` | `normalradio` | Bounded window; saved normal settings return afterward |

Check a saved switch with the corresponding `get` command, for example
`get usb.logging`, `get radio.rxps`, or `get webui`. Use `get powersaving` to
inspect device power saving. Fresh installations enable device power saving
and leave USB logging off. Existing saved preferences take precedence.

For an **ESP32 1.17.1.5 USB logging session**, use this sequence in the text
terminal:

```text
set powersaving off
set usb.logging on
```

The power-saving step is the documented USB-session workaround for this
release. It is saved separately; `set usb.logging off` does not restore power
saving. nRF52 does not need the ESP32 workaround. WiFi-only MQTT logging does
not need this USB step; see [logging by role](role_feature_switches.md).

ESP32 logging and Binary Companion share one USB port. After turning logging
off, return to Binary Companion with `+++MESHCORE-TERM-STOP`. nRF52 keeps its
optional logging port separate from its primary USB port and BLE connection.
See the [USB switching guide](full_companion_usb_switcher.md).

## WiFi, Bluetooth, GPS, and MQTT

On ESP32, configure WiFi through the setup portal or these commands:

```text
set wifi.ssid MyNetwork
set wifi.pwd my-password
get wifi.status
```

Credentials are saved. A credential change schedules a reconnect; a TCP
terminal will disconnect. The WiFi switch on supported device displays or
their assigned WiFi button controls the Companion WiFi services. Stopping
WebConfig alone stops its browser service, while the Companion's TCP and
MOTA services can remain available.

WiFi modem sleep is independent of device power saving. Use
`set wifi.powersave min` for normal BLE/WiFi coexistence; inspect the effective
state with `get wifi.powersave`. `max` is available only where the firmware's
radio coexistence policy permits it.

Most Full Companions provide BLE alongside their other transports. On
Bluetooth-capable ESP32 and nRF52 Companions, `get bluetooth` reports the
running state and `set bluetooth on|off` saves the service preference.
Plain `off` requires another active management connection;
`set bluetooth off force` explicitly permits disconnecting the only client.
Reboot does not undo a saved-off preference. See
[Bluetooth controls](cli_commands.md#turn-bluetooth-on-or-off-companion) for
reply draining, connection checks, and unavailable boot modes.

SenseCAP Indicator and Cardputer-Adv Full select one secondary wireless
transport per boot:

```text
set companion.transport wifi
reboot
```

Use `set companion.transport ble` followed by `reboot` to select Bluetooth
instead. USB stays available. The ESP-NOW layout keeps its primary ESP-NOW
mesh active in either mode.

For GPS-equipped boards, use `get gps`, `set gps on`, and `set gps off`.
The Companion app's `gps=1` / `gps=0` custom setting controls the same GPS.
Only boards with a compiled GPS provider expose this setting. Sharing location
with contacts is a separate setting.

Use `set gps.sync.interval <hours>` to save an automatic clock-sync interval of
1-336 hours (two weeks); `get gps.sync.interval` reports it. Larger inputs are
capped at 336 and the reply shows the applied value. Existing GPS timings are
unchanged until configured. This controls clock synchronization, not the
position-update `gps_interval` or location-sharing policy.

When the exact Full image includes MQTT, use WebConfig's MQTT cards or the
same CLI settings used by infrastructure, such as `set mqtt1.preset custom`
and `set mqtt1.server broker.example.com`. `set mqtt.enabled on|off` controls
MQTT without erasing the configured slots; check `get mqtt.enabled`,
`get mqtt.running`, and `get mqtt.status`. The MQTT tab's **Enable MQTT**
checkbox controls the same saved switch. `set logging.output off|usb|wifi|both`
selects USB and MQTT outputs together. Status, packets, raw, receive, and
transmit switches control their individual publications. Builds without MQTT
omit these controls. There is no need for a separate logging or WiFi-MQTT
Companion image when that feature is included in Full.

## Send MOTA from any Full Companion

Place valid, destination-specific `.mota` files in a host directory. Set the
source, destination, controller, and required relays to the same bounded
temporary radio tuple. For USA Cascade on LoRa hardware:

```text
tempradio 910.525,250,5,5,120
```

On the computer connected to the Full Companion, run:

```bash
motatool serve --serial /dev/ttyACM0 --dir ./motas -v
```

This works on both ESP32 and nRF52 Full. Close the text terminal first.
`motatool` automatically sends `ota folder on` and owns USB while serving.
Stop the host tool to detach the source; use `normalradio` afterward to
return early, or let the window expire. A `.bin`, `.uf2`, or DFU `.zip` is
not itself a `.mota`; use [motatool](https://github.com/mikecarper/MeshCore/blob/keymindCascade/tools/mota/README.md) to prepare the
package for the exact destination firmware and hardware.

ESP32 also accepts a host over WiFi:

```bash
motatool serve --tcp DEVICE_IP:5001 --dir ./motas -v
```

nRF52 also accepts an authenticated Bluetooth host:

```bash
python3 tools/ble_mota/ble_mota_seeder.py \
  --device MeshCore-MyCompanion --dir ./motas \
  --local 'tempradio 910.525,250,5,5,120'
```

Use one MOTA source transport at a time. See the
[complete MOTA instructions](companion_radio_full.md#serve-mota-images-manually)
for pairing, remote destination commands, and automation. ESP-NOW hardware
uses its ESP-NOW primary radio rather than transmitting LoRa.

## Update the Companion itself

USB is supported for every Full Companion. Use the exact board's UF2/DFU
package or ESP32 image and the normal flasher. Preserve the target's existing
partition layout unless deliberately performing a documented USB migration.

For ESP32 with two application slots, `start ota` returns the WiFi uploader
URL, normally `http://DEVICE_IP:8080/update`. `start ota ap` explicitly opens
`MeshCore-OTA`; join it and use the returned URL. Upload the exact board's
application `.bin`. The device reboots when the upload succeeds. Use
`stop ota` to close an unused uploader. Starting OTA enables WiFi as needed,
stops WebConfig automatically, and reports the network and URL to use. Use a
trusted local network or a temporary setup network.

The Mesh Firmware web flasher can fetch and check the image before the phone
joins the hotspot. Use **Prepare Wi-Fi update**, join `MeshCore-OTA`, then
send the preloaded image from the browser or open the radio updater and sign
in with the node admin password. This works with the temporary radio hotspot
even when the radio has no internet access. Older firmware accepts a manually
saved application BIN on the same update page.

The 4 MB Full layouts and T-Beam 1W Full use a single application slot and
require USB; the command reports that limitation. The artifact's
`.capabilities.json` lists verified `ota_update_methods` when a wireless
self-update path is usable.

Use USB for a Companion partition-table replacement. The web flasher can save
a verified full-flash image and settings export before installing a matching
merged image. It can restore the supported settings after checking the
running chip's identity. The separate
[two-stage RF partition migration](esp32_wifi_partition_migration.md) applies
to qualified receivers with a board- and role-specific bridge package.

On nRF52 Companions with the **Updates** page, you can switch to the
bootloader without pressing RESET. On the T096, wake the screen first.

1. Double-tap USER from the first home page, or tap through the pages until
   **Hold to Select DFU Mode** appears.
2. Hold USER through **Keep holding USER**. Let go when **Release USER** appears.
   This opens the selector with **BLE DFU** highlighted. The radio stays in MeshCore.
3. Tap USER once to switch between **USB DFU** and **BLE DFU**.
   Double-tap USER to return home without starting an update.
4. Hold USER and release when prompted to start the displayed mode.
   For USB, first connect a USB data cable to a computer.

If you see **USB locked**, tap once to switch back to BLE.
On radios with other controls, use the on-screen select and next actions.
The local Companion CLI also accepts `start ota` for BLE and `uf2reset`
for USB on supported builds.

On nRF52840 radios with internal ExtraFS, Companion keeps up to **14
consecutive 4 KiB pages** blank for DFU, including entry by double reset.
It starts checking during idle time after the first minute. With 14 or
more blank pages in a row it does nothing. Otherwise it asks LittleFS
which pages are free, chooses the span needing the fewest erases, and
clears at most one stale page every five seconds. If 14 pages cannot fit,
it targets the longest available run of at least 10 pages. Live files
are never moved. Normal writes can use the space again.

Once finished, Companion checks again after 24 hours of uptime. A reboot
restarts the one-minute delay. It skips unhealthy
or remapped filesystems and defers maintenance during transfers and trial
boots. Requesting DFU from Companion also checks for the 10 pages (40 KiB)
needed immediately before reboot. A hardware reset uses what is already
blank.

The OTAFIX 2.4.18 test bootloader can borrow these pages for a bootloader
update over Nordic BLE or USB serial and erase them after verifying the
copy. Keep power connected until restart. If space runs out, Nordic DFU
can still use the application area. Have a backup and the matching
Companion firmware ready in case you need to reinstall it.

nRF52 Full exposes Bluetooth DFU to paired clients. Use the matching
application DFU `.zip` with a compatible Nordic/Adafruit Legacy DFU client
and the board's matching BLE-DFU-capable bootloader/SoftDevice. USB remains
the fallback when the installed bootloader does not support that procedure.
Bluetooth DFU updates the Companion; the separate Bluetooth MOTA source
service feeds packages to other mesh nodes.

For OTAFIX installations, use the exact board/storage profile from
[OTAFIX 2.4.12](https://github.com/mikecarper/Adafruit_nRF52_Bootloader_OTAFIX/releases/tag/v0.11.0-OTAFIX2.4.12).
For **1.18.0.1**, follow the [LoRa OTA guide](ota_user_guide.md) and
[bootloader instructions](ota_nrf52_bootloader_update.md). Retained-RAM
staging applies to qualified internal-flash nRF52840 receivers; Full
Companions continue to serve host-supplied packages without needing that
receiver storage layout.
