<!-- meshcore-hosted-doc-link:start -->
<p class="meshcore-hosted-doc-link"><a href="https://mikecarper.github.io/MeshCore/power_saving/">View this page on MeshCore Docs</a>.</p>
<!-- meshcore-hosted-doc-link:end -->

# Power saving for Repeaters and Companions

[Power-saving quick start for both roles](power_saving_quick_start.md)

[Repeater settings](#repeaters) · [Companion settings](#companions)

## Repeaters

### Maximum power savings

Use this block for a battery-powered, fixed-site repeater using one LoRa
profile and a saved position. Paste it in the USB CLI. Remove lines for
services the site needs or settings its firmware does not support. Keep the
advert schedule if other stations rely on periodic discovery.

```text
set powersaving on
set radio2 off
set radio.rxps 8
set powersaving.poll.ms 4096
set flood.battery 25
set flood.rule type=req hashbytes=1 hops=3+ drop
set flood.rule type=response hashbytes=1 hops=3+ drop
set flood.retry.count 1
set flood.retry.advert off
set flood.advert.interval 0
set gps off
set display.mode off
set leds off
set usb.logging off
set mqtt.enabled off
set udp.enabled off
set rs232.enabled off
set 2.4ghz off
```

In the Wi-Fi CLI's **Command block**, leave out `set 2.4ghz off` and send it
separately over USB or LoRa if wireless services are unused.

Level 8 gives the radio the most sleep within its normal receive timing
limits. Levels 9 and 10 can save more power by sleeping longer, which can
make the radio wake too late to catch a packet. Bench tests recorded missed
packets at level 10.

Check `get radio.rxps.status` for `effective=armed` and `get repeat` for `on`.
Test forwarding and remote login on your weakest links, including the
shortest preambles in use. If reception suffers, try level 6 or 3, or use
`set radio.rxps off` for continuous receive. Radio2 scanning suspends RXPS.
Only use `set radio2 off` if the second profile is unused.
[RXPS levels and status](cli_commands.md#view-or-change-rx-duty-cycle-power-saving)

4096 ms is the maximum idle polling interval. Radio interrupts and scheduled
work can wake the CPU sooner, while polling-only services may respond more
slowly. If you see lag, restore `set powersaving.poll.ms 64`. On the RAK3401
idle bench, moving from 64 to 4096 ms reduced estimated CPU usage from 1.40%
to 1.14% with continuous RX and forwarding off.
[RAK3401 bench results](test-results/rak3401_cpu_usage_usb_disabled_2026-12-04.md)
· [Idle poll and diagnostics](cli_commands.md#diagnose-what-prevents-power-saving)

### Pause flood forwarding at low battery

The block enables the flood cutoff at 25%. Use `get battery.forward` to
confirm the reported voltage and percentage match your battery setup. Check
`get battery.empty` and `get battery.full` for the percentage endpoints.
The repeater pauses flood forwarding below 25% and resumes at 27%.
Routed forwarding can continue, and the repeater can still advertise and
answer admin commands. Use `set flood.battery 30,50` to pause below 30% and
resume at 50%, or `set flood.battery off` to disable the cutoff.
Use `set repeat.battery 15,25` to pause all relaying below 15% and resume it at 25%.
[Battery forwarding thresholds](cli_commands.md#pause-forwarding-when-the-battery-is-low)

Use `set flood.daylight -30,+15` to pause flood relaying 30 minutes before
sunset and resume it 15 minutes after sunrise. Use `set repeat.daylight -30,+15`
to pause all relaying in that window while keeping the radio reachable for
admin commands.
[Daylight forwarding schedules](cli_commands.md#schedule-forwarding-around-sunrise-and-sunset)

<a id="packet-filters-and-transmit-airtime"></a>

### Save power by forwarding less traffic

Filtering floods that the repeater would otherwise forward saves TX airtime.
This helps on busy sites even with continuous RX.

#### Three-hop limit for one-byte paths

On repeaters with the generalized rule engine, the block caps one-byte
request and response floods at three hops. Two- and three-byte paths keep
their existing rules.

Check the saved rows with `get flood.rule` and test remote login from your
usual access path. Undo a row with `del flood.rule.<slot>`.
[Remote administration lockout warning](flood_filtering.md#remote-administration-lockout-warning)

#### High-traffic mesh rules

This broader example applies across path widths. Requests and group data stop
at three received hops, while responses, anonymous requests, and path packets
travel up to nine. Flooded control packets get one hop. Check that
remote administration and group-data services such as MediaMesh still have
the range they need.

[High-traffic command example](flood_filtering.md#high-traffic-mesh-example)

If you want the one-byte caps only, remove any broader `req` and `response`
rows. Find their slots with `get flood.rule`.

- Test the affected traffic and a remote login from your normal access path.
  Keep a local recovery path before applying a broad deny or rate limit.
  `anon_req`, `path`, `response`, `req`, and `txt_msg` can carry parts
  of remote administration. Undo a new row with `del flood.filter.<slot>`.
  [Lockout warning](flood_filtering.md#remote-administration-lockout-warning)
  · [High-traffic example](flood_filtering.md#high-traffic-mesh-example)
- Use scope, payload, channel, path length, or rate matches to narrow a
  rule. Start with a specific drop rule and keep the existing default
  forwarding policy. Use `flood.rule` when you need generalized matches,
  or the `filter` command on builds with that separate packet filter engine.
  [Flood filter tool](filter_tool.md) · [Packet filter engine](packet_filter.md)

#### Cut optional transmissions

`set flood.retry.count 1` sets the base retry count to one. The firmware
adjusts actual retries by hop count and packet type. The block also turns
off advert retries. Recheck weak routes after changing the retry count.
[Flood retry behavior](cli_commands.md#view-or-change-flood-retry-count)

Use `set flood.advert.interval 168` for one scheduled flood advert per week
or `set flood.advert.interval 0` to disable scheduled flood adverts.
`set radio2.advert off` skips the additional Radio2 advert. Review the
zero-hop `advert.interval`, periodic text beacons, and scheduled telemetry TX
if discovery and monitoring can run less often.
[Advert scheduling](cli_commands.md#view-or-change-the-flood-advert-interval)
· [Text beacons](tx_beacons.md) · [Telemetry TX](cli_commands.md#read-repeater-telemetry-history)

### Reduce other loads

| Change | What to check |
| --- | --- |
| Disable unused 2.4 GHz services | Use `set wifi off` or `set espnow off` for services you can spare. `set 2.4ghz off` pauses Wi-Fi, Bluetooth, and ESP-NOW together. Make changes over a connection that remains available. `set 2.4ghz on` restores the previous selection. [Wireless controls](cli_commands.md#turn-wifi-esp-now-or-all-24-ghz-services-on-or-off) |
| Keep required bridges lean | Turn off each unused service with `set mqtt.enabled off`, `set udp.enabled off`, or `set rs232.enabled off` on supported builds. For RS232 builds using the bridge master, use `set bridge.enabled off`. Try `set wifi.powersave min` when Wi-Fi must stay up. Test the bridge under load before using `max`. [Bridge switches](role_feature_switches.md) · [Wi-Fi power behavior](WiFi.md#wifi-power-behavior) |
| Reduce GPS use | Use `set gps clock` if you need periodic clock sync or `set gps ps` for duty-cycled positioning. A shared peripheral rail can keep the receiver powered. [GPS and shared power](cli_commands.md#view-or-change-gps-state) |
| Tune RF power to the link | Use `get tx` and lower `set tx <dBm>` in steps only if edge nodes can still hear the repeater. On supported boards, `set radio.rxgain off` disables the radio's RX boost and `set radio.fem.rxgain off` disables external gain. Test weak reception after each change. [TX power](cli_commands.md#view-or-change-this-nodes-transmit-power) · [FEM gain](cli_commands.md#view-or-change-the-lora-fem-receive-path-gain-state-on-supported-boards) |
| Review board power settings | Leave `cpu.freq` on `auto` on supported ESP32 boards as a starting point. Leave `mcu.regulator` and `radio.regulator` on `auto` unless the board calls for an override. Measure the entire node, including the carrier, charger, and external modules. [Processor speed](power_saving_diagnostics.md#esp32-processor-speed-and-temporary-test-controls) · [Regulators](power_saving_diagnostics.md#board-regulator-initialization) · [RAK13302 unused onboard radio](power_saving_diagnostics.md#rak13302-builds-with-an-unused-onboard-radio) |
| Save power at critical battery levels | The emergency battery schedule takes LoRa offline during its sleep window. [Emergency battery schedule](cli_commands.md#emergency-battery-schedule) |

- If you need the external LNA on a supported Heltec repeater, check
  `get radio.fem.rxps` and enable gating with `set radio.fem.rxps on`. Gating
  can bypass the LNA during light sleep when MCU power saving and RXPS
  are both active.
  Verify the gating counter and weak-signal reception.
  [FEM LNA gating](cli_commands.md#view-or-change-lora-fem-lna-gating-during-rx-power-saving)
- On supported ESP32 builds, test RX Quiet separately with RXPS off.
  The transceiver remains in continuous RX while the MCU can sleep through
  quiet windows when its sleep guards allow it. Verify packet delivery and
  `sleep_holds` before relying on it.
  [RX Quiet controls](cli_commands.md#esp32-receive-quiet-window-experimental)

## Companions

<a id="preserve-phone-access-and-battery-life"></a>

### Maximum power savings for a phone Companion

Use these settings for a battery-powered Companion connected to a phone by
Bluetooth and listening on one LoRa profile. Run the commands your build
supports in the Companion's local CLI. Leave out commands for features you use,
such as a second LoRa profile, GPS tracking, or on-device alerts.

```text
set powersaving on
set radio2 off
set radio.rxps 8
set repeat off
set mt.rebroadcast off
set wifi off
set espnow off
set gps off
set display.mode off
set leds off
set buzzer off
set vibration off
set usb.logging off
```

Keep Bluetooth on. If you need to see the pairing PIN, use
`set display.mode button-pairing` with `set display.timeout 15`.
Check `get radio.rxps.status` for `effective=armed` and test on your weakest
LoRa link. If you miss packets, try `set radio.rxps 6`, then `set radio.rxps off`
if needed. [Display modes](cli_commands.md#set-display-modes-and-timeouts)
· [LoRa receive power saving](cli_commands.md#view-or-change-rx-duty-cycle-power-saving)

#### CPU idle and Bluetooth timing

Check `get powersaving.poll.ms`. The firmware picks the idle interval from the
controls the build uses. If an older saved setting overrides it, use the
matching command below.

| Local controls | Idle poll setting |
| --- | --- |
| Polled keyboard, button, or other input | `set powersaving.poll.ms 12` |
| All controls wake the CPU by GPIO interrupt | `set powersaving.poll.ms 32` |
| No local controls, such as a screenless Heltec V4 | `set powersaving.poll.ms 64` |

Button or rotary activity keeps the CPU awake after the last input for 20 seconds
on ESP32 Companions and 15 seconds on other Companions. On a headless build,
you can try a longer interval up to 4096 ms. Test
phone sync, app commands, and packet reception before keeping it.
[Companion power saving](companion_cli.md#power-saving)

On nRF52 builds with adjustable BLE timing, use `set bluetooth.interval 1000`.
The Companion requests one second after sync and pending transfers finish,
then requests faster timing when transfers resume. The phone chooses the
actual interval reported by `get bluetooth.interval`. ESP32 Bluetooth timing
adjusts automatically with `set powersaving on`.
[Bluetooth timing by build](companion_cli.md#1-second-bluetooth-interval)

#### Keep the features you use

| Change | What to check |
| --- | --- |
| Screen or alerts | Use a timed display mode and notification rules for the traffic you care about. [Display modes](cli_commands.md#set-display-modes-and-timeouts) · [Notification builder](notifications.md) |
| Wi-Fi or wired access | Keep your active transport enabled. You can disable BLE with `set bluetooth off` when another management connection is active. For Wi-Fi, try `set wifi.powersave min` and verify app reconnection. [Bluetooth controls](cli_commands.md#turn-bluetooth-on-or-off-companion) · [Wi-Fi power behavior](WiFi.md#wifi-power-behavior) |
| GPS | Use `set gps clock` for periodic time sync or `set gps ps` for duty-cycled positioning on supported boards. Check your position update cadence if you use tracking. [GPS modes](cli_commands.md#view-or-change-gps-state) |
| LoRa range | Lower `set tx <dBm>` in steps and test delivery on the longest link you use. [TX power](cli_commands.md#view-or-change-this-nodes-transmit-power) |

### Packet filters and optional transmissions

- Keep `set channel.dedup on` on supported builds. It suppresses duplicate
  channel text in the Companion's inbox. Use notification rules to limit
  screen, sound, and vibration for busy channels. These are local filters
  applied after the radio receives the packet.
  [Duplicate channel messages](companion_cli.md#duplicate-channel-messages)
  · [Notification rules](notifications.md)
- Check for redundant sends across radio1 and radio2. Where you use
  `tx.channel` or `tx.user`, select the profile the destination needs.
  A lower flood retry budget reduces extra sends for your own floods.
  Test delivery before keeping that change.
  [Companion TX routing](radio_profiles.md#companion-tx-routing-by-contact-or-channel)
  · [Flood retry count](cli_commands.md#view-or-change-flood-retry-count)

## Verify the savings

1. Measure average current from the battery input under the same signal,
   traffic and app or bridge load. Record a quiet window and an active
   window. Close host USB sessions. Some ESP32 repeaters wait five minutes
   after boot before permitting light sleep.
2. Change one setting at a time. Send numbered packets with retries
   accounted for. Check weak signals, mixed preambles and bursts. For a
   repeater, count forwarded packets and test remote login as well as RX.
3. Use `stats-radio` for accumulated TX airtime, `stats-packets` for packet
   counts, and `get radio.rxps.status` for effective receive mode where
   available. If the MCU rarely idles, collect `powersaving.diag` over a
   window long enough to include scheduled work.
   [How to measure and interpret sleep](power_saving_diagnostics.md#suggested-test)
