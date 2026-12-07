<!-- meshcore-hosted-doc-link:start -->
<p class="meshcore-hosted-doc-link"><a href="https://mikecarper.github.io/MeshCore/power_saving/">View this page on MeshCore Docs</a>.</p>
<!-- meshcore-hosted-doc-link:end -->

# Power saving for Repeaters and Companions

Start with the settings that preserve the coverage and services you need.
Device power saving lets the MCU idle between jobs. LoRa RX power saving
(RXPS) duty-cycles the radio, which can trade reception margin for lower idle
current. Forwarding filters save transmit airtime by limiting what a repeater
relays. Support and defaults vary by firmware build and board.

## Repeaters

### Start with continuous receive

For a repeater that should keep forwarding and listening continuously, use
device power saving and leave the radio in continuous RX for the baseline.

```text
set powersaving on
set powersaving.poll.ms 64
set radio.rxps off
get repeat
get radio.rxps.status
```

Check for `on` from `get repeat` and `effective=continuous` from RXPS
status. The 64 ms default idle poll cap allows earlier wakes for radio
interrupts and scheduled work. ESP32
repeaters can wait five minutes after boot before permitting light sleep.
When taking measurements, end the USB session and disconnect host data if
possible. Some boards keep the CPU awake for a console or active service.
[Device power saving and board exceptions](cli_commands.md#view-or-change-this-nodes-power-saving-flag)

| Change | What to check |
| --- | --- |
| Disable unused 2.4 GHz services | Use `set wifi off` or `set espnow off` for services you can spare. `set 2.4ghz off` pauses Wi-Fi, Bluetooth, and ESP-NOW together. Make changes over a connection that remains available. `set 2.4ghz on` restores the previous selection. [Wireless controls](cli_commands.md#turn-wifi-esp-now-or-all-24-ghz-services-on-or-off) |
| Keep required bridges lean | Disable unused MQTT, UDP, and RS232 services individually. Try `set wifi.powersave min` when Wi-Fi must stay up. Test the bridge under load, especially before using `max` on a supported build. [Wi-Fi power behavior](WiFi.md#wifi-power-behavior) |
| Turn off indicators and logging | Use `set display.mode off` if you never use the screen, `set leds off` for software-controlled LEDs, and `set usb.logging off` when logs are unnecessary. USB display settings are separate. [Display modes](cli_commands.md#set-display-modes-and-timeouts) |
| Reduce GPS use | Use `set gps off` at a fixed site that already has a saved location. Use `set gps clock` for periodic clock sync or `set gps ps` for duty-cycled GPS. A shared peripheral rail can keep the receiver powered. [GPS and shared power](cli_commands.md#view-or-change-gps-state) |
| Keep one LoRa profile when practical | Check `get radio2`. If the second profile serves no traffic you need, `set radio2 off` stops scanning. A shared radio listens to one profile at a time, and scanning normally suspends RXPS. Check MediaMesh, Meshtext, and other services using radio2 first. [Radio profiles and MCU sleep](radio_profiles.md#mcu-power-saving-while-scanning) |
| Tune RF power to the link | Use `get tx` and lower `set tx <dBm>` in steps only if edge nodes can still hear the repeater. On supported boards, `set radio.rxgain off` disables the radio's RX boost and `set radio.fem.rxgain off` disables external gain. Test weak reception after each change. [TX power](cli_commands.md#view-or-change-this-nodes-transmit-power) · [FEM gain](cli_commands.md#view-or-change-the-lora-fem-receive-path-gain-state-on-supported-boards) |
| Review board power settings | Leave `cpu.freq` on `auto` on supported ESP32 boards as a starting point. Leave `mcu.regulator` and `radio.regulator` on `auto` unless the board calls for an override. Measure the entire node, including the carrier, charger, and external modules. [Processor speed](power_saving_diagnostics.md#esp32-processor-speed-and-temporary-test-controls) · [Regulators](power_saving_diagnostics.md#board-regulator-initialization) · [RAK13302 unused onboard radio](power_saving_diagnostics.md#rak13302-builds-with-an-unused-onboard-radio) |
| Plan for a low battery | `repeat.battery` and `flood.battery` can pause relaying below defined battery percentages while keeping the repeater's own adverts and remote CLI available. Verify the voltage source with `get battery.forward`. The emergency battery schedule goes further and takes LoRa offline during its sleep window. [Forwarding thresholds](cli_commands.md#pause-forwarding-when-the-battery-is-low) · [Emergency battery schedule](cli_commands.md#emergency-battery-schedule) |

### Packet filters and transmit airtime

Filters apply after reception. They can save TX power on a busy site even when
the receiver stays on all day. If your site is meant to forward every eligible
packet, start with CPU sleep and unused services and leave forwarding rules alone.

#### High-traffic mesh rules

Use the rules that fit your site. In this example, requests and group data
stop at three received hops, while responses, anonymous requests, and path
packets travel up to nine. Flooded control packets get one hop. Check that
remote administration and group-data services such as MediaMesh still have
the range they need.

```text
get flood.filter
set flood.filter req 3+
set flood.filter response 9+
set flood.filter grp_data 3+
set flood.filter anon_req 9+
set flood.filter path 9+
set flood.filter control 1+
get flood.filter
```

#### Three-hop limit for one-byte paths

To limit only one-byte request and response floods to three hops, use these
two rules in place of the `req` and `response` rows above. If those broader
rows are already present, find their slots with `get flood.rule` and remove
them with `del flood.rule.<slot>`.

```text
set flood.rule type=req hashbytes=1 hops=3+ drop
set flood.rule type=response hashbytes=1 hops=3+ drop
get flood.rule
```

The rules stop forwarding when a packet arrives with three or more path
entries. One-byte floods received at zero, one, or two hops and floods with
two- or three-byte path hashes remain subject to the other forwarding rules.
Local delivery and direct routes continue to work under their existing rules.
These commands require a build with the generalized rule engine.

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
- Check `get flood.retry.count` and `get flood.retry.advert`. A lower retry
  count or `set flood.retry.advert off` cuts extra transmissions. Zero retries
  still permits the first send of an eligible flood. Recheck weak routes and
  remote login after changing the retry budget.
  [Flood retry behavior](cli_commands.md#view-or-change-flood-retry-count)
- Space out your own adverts with `flood.advert.interval` and
  `advert.interval`. Review `radio2.advert`, periodic text beacons,
  and scheduled telemetry TX if you use them. Discovery or monitoring
  updates will arrive less often. [Advert scheduling](cli_commands.md#view-or-change-the-flood-advert-interval)
  · [Text beacons](tx_beacons.md) · [Telemetry TX](cli_commands.md#read-repeater-telemetry-history)

### Try deeper savings on the bench

- Start with `set radio.rxps conservative` (level 3). If delivery holds,
  test `balanced` (level 6) before `max` (level 8). Named settings assume
  a 16-symbol preamble. Compare against continuous RX with the actual preambles
  and weak signals you need to receive. `get radio.rxps.status` should report
  `armed`. Use `set radio.rxps off` to restore continuous RX.
  [RXPS levels and recovery](cli_commands.md#view-or-change-rx-duty-cycle-power-saving)
- If you need the external LNA on a supported Heltec repeater, check
  `get radio.fem.rxps`. FEM gating can bypass the LNA during RXPS
  light-sleep intervals when MCU power saving and RXPS are both active.
  Verify the gating counter and weak-signal reception.
  [FEM LNA gating](cli_commands.md#view-or-change-lora-fem-lna-gating-during-rx-power-saving)
- Increase `powersaving.poll.ms` from 64 ms only if you can check both packet
  delivery and management responsiveness. The upper limit is 4096 ms, so
  polling-only work can wait much longer. The setting does not change the
  LoRa RXPS cycle. Restore `set powersaving.poll.ms 64` if service latency
  rises. [Idle poll and diagnostics](cli_commands.md#diagnose-what-prevents-power-saving)
- On supported ESP32 builds, test RX Quiet separately with RXPS off.
  The transceiver remains in continuous RX while the MCU can sleep through
  quiet windows when its sleep guards allow it. Verify packet delivery and
  `sleep_holds` before relying on it.
  [RX Quiet controls](cli_commands.md#esp32-receive-quiet-window-experimental)

## Companions

### Preserve phone access and battery life

```text
set powersaving on
set powersaving.poll.ms 8
get powersaving
get radio.rxps.status
```

The 8 ms default idle poll cap keeps polling-based UI and app work responsive.
On supported ESP32 BLE builds, power saving also requests a longer connection
interval after the app goes quiet. Keep Bluetooth on for a BLE-connected phone.
[Companion power saving](companion_cli.md#power-saving)

| Change | What to check |
| --- | --- |
| Shorten screen-on time | Try `set display.mode button` and `set display.timeout 15` on OLED or TFT. Keep `button-pairing` if you need to see the BLE PIN during pairing. On e-paper, adjust for how long you want the screen to stay usable. [Display modes](cli_commands.md#set-display-modes-and-timeouts) |
| Reduce alert output | Disable software LEDs with `set leds off`. Use `set buzzer off` or `set vibration off` when those outputs are unnecessary. Set per-channel or per-contact notification rules to wake the screen only for traffic you care about. [Notification builder](notifications.md) |
| Run only the transport you use | If your phone connects by BLE, disable unused Wi-Fi and ESP-NOW where supported. If using wired or Wi-Fi access instead, `set bluetooth off` can stop BLE when another management connection is active. Use Wi-Fi modem sleep `min` when you need Wi-Fi and verify app reconnection. [Bluetooth controls](cli_commands.md#turn-bluetooth-on-or-off-companion) · [Wi-Fi power behavior](WiFi.md#wifi-power-behavior) |
| Save GPS for when it matters | `set gps off` suits ordinary messaging, `set gps clock` handles periodic time sync, and `set gps ps` duty-cycles positioning on supported boards. Check your position update cadence if you use tracking. [GPS modes](cli_commands.md#view-or-change-gps-state) |
| Reduce RF and CPU work | Keep only the radio profiles you need, leave USB logging off during normal use, and start with `set cpu.freq auto` where supported. Test lower LoRa TX power on the longest link you need. If experimenting with RXPS, start with `conservative` and compare it to continuous RX on weak routes. [RXPS levels](cli_commands.md#view-or-change-rx-duty-cycle-power-saving) |

### Packet filters and optional transmissions

- Keep `set channel.dedup on` on supported builds. It suppresses duplicate
  channel text in the Companion's inbox. Use notification rules to limit
  screen, sound, and vibration for busy channels. These are local filters
  applied after the radio receives the packet.
  [Duplicate channel messages](companion_cli.md#duplicate-channel-messages)
  · [Notification rules](notifications.md)
- If you only use the Companion as a client, turn off unused **Repeat Mode**
  with `set repeat off`. Keep `mt.rebroadcast` off unless you intend to
  relay Meshtext traffic. Apply network forwarding filters on the repeater.
  [Companion Repeat Mode](companion_cli.md#change-frequency-in-repeat-mode)
  · [Meshtext rebroadcasting](meshtext.md#1-rooftop-device)
- Check for redundant sends across radio1 and radio2. Where you use
  `tx.channel` or `tx.user`, select the profile the destination needs.
  A lower flood retry budget reduces extra sends for your own floods.
  Test delivery before keeping that change.
  [Companion TX routing](radio_profiles.md#companion-tx-routing-by-contact-or-channel)
  · [Flood retry count](cli_commands.md#view-or-change-flood-retry-count)

## Verify the savings

1. Measure average current from the battery input under the same signal,
   traffic and app or bridge load. Record a quiet window and an active
   window. Avoid a host USB session during the quiet measurement.
2. Change one setting at a time. Send numbered packets with retries
   accounted for. Check weak signals, mixed preambles and bursts. For a
   repeater, count forwarded packets and test remote login as well as RX.
3. Use `stats-radio` for accumulated TX airtime, `stats-packets` for packet
   counts, and `get radio.rxps.status` for effective receive mode where
   available. If the MCU rarely idles, collect `powersaving.diag` over a
   window long enough to include scheduled work.
   [How to measure and interpret sleep](power_saving_diagnostics.md#suggested-test)
