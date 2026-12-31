<!-- meshcore-hosted-doc-link:start -->
<p class="meshcore-hosted-doc-link"><a href="https://mikecarper.github.io/MeshCore/companion_cli/">View this page on MeshCore Docs</a>.</p>
<!-- meshcore-hosted-doc-link:end -->

# Companion CLI

Companions accept local CLI commands through the Companion protocol. Remote
commands require the configured admin permission. Available commands depend on
the board and firmware profile; use `help` for the commands in your build.

## Common commands

| Purpose | Commands |
| --- | --- |
| Firmware version | `ver` |
| Node name | `get name`, `set name <name>` |
| Radio profile | `get radio`, `set radio <MHz>,<kHz>,<SF>,<CR>` |
| Frequency | `get freq`, `set freq <MHz>` |
| Repeat Mode | `get repeat`, `set repeat on`, `set repeat off` |
| Transmit power | `get tx`, `set tx <dBm>` |
| Radio apply status | `get radio.apply` |
| Local time and date | `clock` uses the saved timezone offset. The RTC stays in UTC. |
| Timezone, hours | `get tz.offset`, `set tz.offset <hours>` |
| Airtime limit | `get dutycycle`, `set dutycycle <percent>` |
| Receive gain | `get radio.rxgain`, `set radio.rxgain <on/off>` |
| Traces on radio2 only ([details](radio_profiles.md#companion-traces-on-radio2)) | `get radio2.trace`, `set radio2.trace <on/off>` |
| Device power saving | `get powersaving`, `set powersaving <on/off/max>` |
| GPS status, power and clock sync (GPS builds) | `gps`, `gps on`, `gps off`, `gps sync` |
| Receive power saving | `get radio.rxps`, `get radio.rxps.config` |
| FEM receive gain | `get radio.fem.rxgain`, `set radio.fem.rxgain <on/off>` |
| FEM transmit gain | `get radio.fem.txgain`, `set radio.fem.txgain <on/off>` |
| BLE PIN | `set pin <0-999999>` |
| Restart | `reboot` |
| Power off, where supported | `poweroff` or `shutdown` |

Supported frequencies, bandwidths and power limits depend on the radio and
board. RF changes may wait for active traffic; `get radio.apply` reports the
apply state. Transmit power is the radio-chip setting, which can differ from
antenna output on amplified boards.

See [CLI commands](cli_commands.md) for setting ranges and access restrictions,
and [radio profiles](radio_profiles.md) for radio2, temporary profiles and
schedules.

## Advert path hash size

On a new installation, Companions use `DEFAULT_PATH_HASH_MODE` if set, or
mode `0` (one byte per hop). Cascade Companions default to mode `1` (two
bytes). `DEFAULT_COMPANION_PATH_HASH_MODE` takes priority in either build.
Both build flags accept modes `0`, `1` and `2`. Updating firmware preserves
the saved [path hash setting](cli_commands.md#view-or-change-this-nodes-advert-path-hash-size).

## Change frequency in Repeat Mode

1. Enable **Repeat Mode** in the app on its starting frequency (918 MHz in the US).
2. Open the connected Companion’s **Command Line**. To change only the frequency, enter `set freq 910.525`. To set frequency, bandwidth, spreading factor and coding rate together, enter `set radio 910.525,62.5,7,5`.
3. Enter `get radio` to check the saved settings and `get repeat` to confirm it says `on`.

`set freq` keeps the current modem settings and preamble. For a 32-symbol preamble with `set radio`, append `,32`. The settings take effect without a reboot and persist after restart. Use matching settings on the nodes you want to relay.

You can also enable Repeat Mode from the CLI with `set repeat on` while tuned to a starting frequency.

## Duplicate channel messages

Filtering starts on for all channels. Use the Companion’s **Command Line** to
check or change it. For example, `2` below is the channel’s numbered slot.

```text
get channel.dedup
set channel.dedup off
set channel.dedup on

get channel.dedup.2
set channel.dedup.2 off
set channel.dedup.2 on
```

Global `off` pauses filtering on every channel. Global `on` restores each
slot’s saved setting. Changes take effect immediately and survive a reboot.
The Wio-E5, Wio-E5 Mini, RAK 3x72, and Tiny Relay USB Companion builds
omit the filter and its commands to preserve their 32 KiB filesystem.

## Power saving

Use `set powersaving max` to select the [automatic power-saving settings](power_saving.md#automatic-settings-with-powersaving-max).
It selects 80 MHz on compatible ESP32 boards. The idle poll is 32 ms for
GPIO wake buttons, 12 ms for polled controls, or 128 ms for a Companion
without local controls. Use `set powersaving on` to restore your previous
poll and clock settings. The choice survives a reboot.

ESP32 Companions with hardware USB Serial/JTAG and a tickless power-management
build can use automatic light sleep during short idle periods on battery. A USB
host or its reconnect grace period holds the device awake.

<a id="1-second-bluetooth-interval"></a>

### Bluetooth connection interval

All Bluetooth Companions request 15-30 ms by default and keep that range
when idle, including with `powersaving on` or `max`. The phone chooses the
live interval. This setting is independent of the CPU idle poll.

Adjustable nRF52 builds preserve explicit settings across updates. To restore
the default and check the negotiated interval, use these commands.

```text
set bluetooth.interval auto
get bluetooth.interval
```

For longer idle intervals, `set bluetooth.interval 1000` requests one second
after sync and three quiet seconds with power saving enabled. Transfers
request 15-30 ms again. Test reconnection and responsiveness with your phone.
[Supported builds and timing details](cli_commands.md#bluetooth-connection-interval-nrf52-companion)

### Button and rotary wake

The firmware selects the idle polling interval at startup. Saved
`powersaving.poll.ms` settings take precedence.

| Local controls | Default idle poll |
| --- | --- |
| Polled keyboard, button, or other control | 12 ms |
| GPIO wake buttons, including the Heltec V4 with or without its screen | 32 ms |
| No local controls | 64 ms |

Companions with both polled and GPIO-wake controls use 12 ms.

Companions keep polling for 20 seconds after the last button or rotary
activity. A held button keeps the interval fresh until release. Screen
timing still follows `display.timeout`.

Direct digital buttons can wake the CPU on supported nRF52 and RP2040
Companions, and on ESP32 Companions when the firmware uses GPIO light
sleep. ThinkNode M7 analog keys, the Wio E5 mini button, and I²C controls
without a GPIO wake interrupt are polled. Detected presses still start the
activity window. The Heltec CT62, XIAO ESP32-S3, and T-Impulse Plus
profiles have no enabled user button.

ESP32 display builds with native hardware USB and GPIO wake buttons use
the configured wait with the screen off, one LoRa profile and a quiet
BLE-only connection. **32 ms is the default.** For a longer wait, try
`set powersaving.poll.ms 128`. Values from 1 to 4096 ms are saved across
reboots. Use `get powersaving.poll.ms` to check and `set powersaving.poll.ms 32`
to return to 32 ms. Long waits can miss short taps or delay app commands.
[Heltec V4 button timings and power tests](power_saving.md#heltec-v42-with-android-over-ble)

The T1000-E, WisMesh Tag, and T-Echo Card confirm a debounced press with a
10 ms beep when the buzzer is idle.
The X1 gives a 10 ms vibration. These button ticks remain enabled when
alerts are muted.

## Wi-Fi

Wi-Fi builds expose `get wifi.status`, `get wifi.ip`, and
`get/set wifi.enabled`. Configure credentials with `set wifi.ssid <SSID>` and
`set wifi.pwd <password>`. Credential access follows the normal local/admin
restrictions. Reboot after saving Wi-Fi settings to apply them.

Heltec V4 Wi-Fi builds also advertise `_meshcore._tcp` through mDNS once their
TCP listener is enabled and Wi-Fi connects. The hostname follows the existing
`meshcore-<node-name>` DHCP naming policy; TXT fields identify the node, firmware
and Companion protocol. Discovery follows node renames and stops when the
listener or Wi-Fi is disabled. Other ESP32 Wi-Fi recipes can opt in with
`ENABLE_ESP_MDNS` at build time.

## Display and notifications

This fork uses the saved `display.*` controls described in
[display controls](cli_commands.md#set-display-modes-and-timeouts):

```text
get display.mode
get display.timeout
get display.usb.mode
get display.usb.timeout
get display.inbox
```

Timeouts default to 900 seconds on e-paper and 15 seconds on other screens.
Battery and USB settings are independent. Display settings live in a separate
checked preferences file and preserve the existing node-preferences layout.
The upstream `ui.*` settings are not aliases in this fork.

For sound, vibration and custom notification rules, see
[notifications](notifications.md).

On boards with a buzzer, `get buzzer` shows its current state. Use
`set buzzer on` or `set buzzer off` to change the saved setting. The device UI
uses the same setting.
