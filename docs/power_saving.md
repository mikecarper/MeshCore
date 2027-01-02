<!-- meshcore-hosted-doc-link:start -->
<p class="meshcore-hosted-doc-link"><a href="https://mikecarper.github.io/MeshCore/power_saving/">View this page on MeshCore Docs</a>.</p>
<!-- meshcore-hosted-doc-link:end -->

<a id="power-saving-for-repeaters-and-companions"></a>

# Get the best battery life

**Start with Max.** Run these commands in the node’s CLI.

```text
set powersaving max
get powersaving
```

If the reply says `max`, you’re set. You can leave the CPU speed and sleep
timing alone. On older firmware that rejects `max`, use `set powersaving on`.

**Optional GPS clock sync.** If you only need GPS for time, use clock mode.
GPS wakes every 12 hours to sync the clock and skips position updates.
At a fixed site, save the position first.

```text
set gps clock
get gps
```

Use `set gps off` if you don’t need GPS, or `set gps ps` for periodic position updates.

**Disconnect USB data when you’re done.** A connected computer can keep the
node awake even after you close the terminal.

<a id="maximum-power-savings"></a>

## Repeaters

- **Keep forwarding on.** Check that `get repeat` says `on`. Test a remote login before leaving the site.
- **Turn off what you don’t use.** Try `set display.mode off`, `set leds off` or `set usb.logging off`. Keep your remote connection enabled.

### Check the repeater’s idle time

With power saving set to `on`, a repeater defaults to **64 ms** between
routine CPU checks. Here’s what the CLI shows with the default interval.

```text
get powersaving
> on
get powersaving.poll.ms
> 64
```

The value is an upper limit. A radio interrupt or scheduled task can wake
the CPU sooner. The screen timeout and LoRa receive schedule are independent.

In `max` mode, the same poll command returns `> 512`. To restore the 64 ms
limit, run `set powersaving on` followed by `set powersaving.poll.ms 64`.

<a id="preserve-phone-access-and-battery-life"></a>
<a id="maximum-power-savings-for-a-phone-companion"></a>

## Companions

- **Keep Bluetooth on** if you use a phone. Use `set wifi off` if Bluetooth is your only connection.
- **Set a 15-second screen timeout.** These settings still show the pairing PIN and let you wake the screen with the button.

```text
set display.mode button-pairing
set display.timeout 15
```

## Extra savings with one LoRa profile

Max leaves the receiver settings alone. For more savings, try the following
while you’re near the node. Skip this if you use Radio2 scanning.

```text
set radio.rxps 8
get radio.rxps.status
```

Look for `effective=armed`. Test your weakest link. If packets go missing,
try `set radio.rxps 6` or restore continuous listening with `set radio.rxps off`.

**To leave Max**, run `set powersaving on`. This restores your saved clock
and timing. Changes you made separately to the receiver, screen or services
stay in effect.

### Optimized receive windows

The SX1262 timer correction (RXPS v3) runs automatically when duty cycling
is active. It also applies to existing levels and manual timings. For
example, the radio uses 8,016 µs for an 8,000 µs request at SF7 and 62.5 kHz
to keep the receiver awake through the header. Use `get radio.rxps.config`
for the saved request and `get radio.rxps.status` for the running mode.

To try the separate [PowerSaving optimized profile](https://github.com/IoTThinks/MeshCore/pull/83)
on an SX1262, run `set radio.rxps optimized`. The table gives the requested
windows at 62.5 kHz with a 16- or 32-symbol preamble, before timer adjustment.

| Spreading factor | Listen | Sleep |
|---|---:|---:|
| SF5 | 2 ms | 5 ms |
| SF6 | 6 ms | 8 ms |
| SF7 | 8 ms | 20 ms |
| SF8 | 16 ms | 40 ms |

At USA SF7 on a T-Beam 1W with the default 1,600 µs TCXO delay, the
following idle timings include the SX1262 timer adjustment. The listen share
is listen time divided by the full cycle. It does not measure battery life or
the percentage of packets received.

| Profile | Listen | Sleep window including transition | Listen share |
|---|---:|---:|---:|
| Balanced | 42.016 ms | 11.882 ms | 78% |
| Cascade level 8 | 40.016 ms | 15.975 ms | 71% |
| Optimized | 8.016 ms | 20.000 ms | 29% |

Other settings, LR radios and incompatible wake delays use the balanced
calculation. Changing back to a supported setting restores the table.
This profile leaves transmit power and the on-air preamble alone. To compare
reception, send the same test packets with `set radio.rxps off` and again
with the chosen profile. Use `set radio.rxps balanced` to return to balanced timing.

## Estimated battery savings per day

These Heltec V4.2 estimates compare `max` with `on`. The percentages
cover processor use only. The radio and display also draw power.

| Use | Saved per day | Reduction |
| --- | ---: | ---: |
| Quiet repeater, 3 received and 1 reply/min | **20 mAh** | **37%** |
| Repeater, 35 received and 8 replies/min | **16–23 mAh** | **11–15%** |
| Repeater, 62 received and 13 replies/min | **12 mAh** | **6%** |
| Bluetooth Companion, 35 received/min | **26 mAh** | **8%** |

On a **3,000 mAh battery**, the quiet repeater would save about **0.7% of a
full charge per day**. If `on`
already uses the same clock and timing as `max`, expect no extra savings.

## More settings and test results

<a id="automatic-settings-with-powersaving-max"></a>

<details markdown="1">
<summary>What Max changes and how to set up older firmware</summary>

`set powersaving max` works on Repeaters, Companions, Room Servers and
Sensors. The choice survives a reboot. Use `set powersaving on` for manual
tuning or `set powersaving off` to disable device power saving.

The idle poll is the longest the processor waits between routine checks.

| Role or controls | Default poll with `on` | Poll with `max` |
| --- | ---: | ---: |
| Repeater, Room Server or Sensor | 64 ms | 512 ms |
| Companion with polled controls | 12 ms | 12 ms |
| Companion with GPIO wake buttons, including Heltec V4 | 32 ms | 32 ms |
| Companion without local controls | 64 ms | 128 ms |

Tracker mode keeps its separate 30-second sleep limit. Radio interrupts,
scheduled work and connection timing can shorten any wait. USB activity,
logging or a second radio profile can keep the CPU awake. Long waits can
delay work that depends on polling. The mode leaves Bluetooth, Wi-Fi,
GPS, logging, forwarding and the radio receive schedule configured as before.
Choose any extra changes individually.

On ESP32, `max` requests a fixed 80 MHz when supported. Boards that
require their usual clock policy, including the SenseCAP Indicator, stay
on automatic clock control. Other platforms such as nRF52 keep their
normal clock. The 512 ms setting comes from repeater trials. Room Server,
Sensor and boards without local controls have not been benchmarked separately.

Check `get powersaving` and `get powersaving.poll.ms`. On ESP32, also check
`get cpu.freq` for both the selected and actual speed. Select `on` before
editing the poll or the clock. If you already use the same settings with
`on`, expect the same consumption with `max`.

**Older firmware** may only offer `on` and `off`. On a Heltec V4 repeater,
you can get the tested settings with `set powersaving on`, `set cpu.freq 80`
and `set powersaving.poll.ms 512`. For a V4 Companion, use 32 ms instead.
Skip any setting your build doesn’t support. Earlier V4 builds may limit
Bluetooth waits to 10 ms even when a longer poll is saved.

The manual limit is 4,096 ms. On an idle RAK3401 with continuous receive
and forwarding off, increasing the poll from 64 to 4,096 ms reduced
estimated CPU use from 1.40% to 1.14%. Longer waits can slow responses.
[RAK3401 test results](test-results/rak3401_cpu_usage_usb_disabled_2026-12-04.md)
· [Idle poll and diagnostics](cli_commands.md#diagnose-what-prevents-power-saving)

</details>

<details markdown="1">
<summary>Which services can I turn off?</summary>

Use only the commands for features you can do without. Make changes
over a connection that will stay available.

| If you don’t use… | Command |
| --- | --- |
| A second LoRa profile | `set radio2 off` |
| Wi-Fi | `set wifi off` |
| ESP-NOW | `set espnow off` |
| MQTT, UDP or RS232 | `set mqtt.enabled off`, `set udp.enabled off` or `set rs232.enabled off` |
| Any 2.4 GHz service | `set 2.4ghz off` disables Wi-Fi, Bluetooth and ESP-NOW together. Send this over USB or LoRa. |
| Companion forwarding | `set repeat off` or `set mt.rebroadcast off` on supported builds |
| Sound or vibration | `set buzzer off` or `set vibration off` |

Keep the settings you need for remote access, tracking, alerts or bridges.
[Role and bridge settings](role_feature_switches.md) · [Display settings](cli_commands.md#set-display-modes-and-timeouts)
· [Wireless services](cli_commands.md#turn-wifi-esp-now-or-all-24-ghz-services-on-or-off)

<a id="reduce-other-loads"></a>

**Reduce other loads**

| Change | What to check |
| --- | --- |
| Restore wireless access | `set 2.4ghz on` restores the previous selection. |
| Keep required bridges lean | For RS232 builds using the bridge master, use `set bridge.enabled off`. Try `set wifi.powersave min` when Wi-Fi must stay up. Test the bridge under load before using `max`. [Bridge switches](role_feature_switches.md) · [Wi-Fi power behavior](WiFi.md#wifi-power-behavior) |
| Reduce GPS use | Use `set gps clock` if you need periodic clock sync or `set gps ps` for duty-cycled positioning. A shared peripheral rail can keep the receiver powered. [GPS and shared power](cli_commands.md#view-or-change-gps-state) |
| Tune RF power to the link | Use `get tx` and lower `set tx <dBm>` in steps only if edge nodes can still hear the repeater. On supported boards, `set radio.rxgain off` disables the radio's RX boost and `set radio.fem.rxgain off` disables external gain. Test weak reception after each change. [TX power](cli_commands.md#view-or-change-this-nodes-transmit-power) · [FEM gain](cli_commands.md#view-or-change-the-lora-fem-receive-path-gain-state-on-supported-boards) |
| Review board power settings | Leave `mcu.regulator` and `radio.regulator` on `auto` unless the board calls for an override. Measure the entire node, including the carrier, charger, and external modules. [Processor speed](power_saving_diagnostics.md#esp32-processor-speed-and-temporary-test-controls) · [Regulators](power_saving_diagnostics.md#board-regulator-initialization) · [RAK13302 unused onboard radio](power_saving_diagnostics.md#rak13302-builds-with-an-unused-onboard-radio) |
| Save power at critical battery levels | The emergency battery schedule takes LoRa offline during its sleep window. [Emergency battery schedule](cli_commands.md#emergency-battery-schedule) |
| Sleep until the battery recovers | On ESP32, run `get pwrmgt.monitor` to check for ULP or hourly timer support. [Set the cutoff and recovery voltage](cli_commands.md#configure-esp32-battery-sleep-and-recovery). |

**Battery protection** uses the [board's battery limit](battery_monitoring.md#running-on-battery).
Heltec V3 defaults to **3.00 V** shutdown, V4.2 and V4.3 to **3.10 V**,
and V4 R8 to **3.30 V**. They all restart at **3.35 V**.
The cutoff uses the
existing 30-second emergency battery check where enabled. Without fresh
readings it checks every five minutes. A low reading must stay low for ten
more one-second checks. Saved settings override these defaults.

**Heltec V4.3** keeps GPIO37 high during low-battery sleep and reads the
battery every minute. **V4.2** turns the divider off between hourly checks.
The firmware detects the revision. The R8 uses a separate input.

See [battery recovery by board](battery_monitoring.md) for all CPU families,
estimated costs and the fallback when a board cannot monitor voltage.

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

</details>

<details markdown="1">
<summary>How to check reception and adjust receiver sleep</summary>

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

</details>

<details markdown="1">
<summary>Repeater schedules, battery cutoffs and traffic limits</summary>

<a id="pause-flood-forwarding-at-low-battery"></a>

**Pause flood forwarding at low battery**

With no saved policy, flood forwarding pauses below 25%. Use `set flood.battery 25`
to restore this behavior or `set flood.battery off` to disable it. Use `get battery.forward` to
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

<a id="save-power-by-forwarding-less-traffic"></a>

**Save power by forwarding less traffic**

Filtering floods that the repeater would otherwise forward saves TX airtime.
This helps on busy sites even with continuous RX.

<a id="three-hop-limit-for-one-byte-paths"></a>

**Three-hop limit for one-byte paths**

These optional rules limit one-byte request and response floods to three hops.
Test remote access before relying on them. Two- and three-byte paths keep
their existing rules.

```text
set flood.rule type=req hashbytes=1 hops=3+ drop
set flood.rule type=response hashbytes=1 hops=3+ drop
```

Check the saved rows with `get flood.rule` and test remote login from your
usual access path. Undo a row with `del flood.rule.<slot>`.
[Remote administration lockout warning](flood_filtering.md#remote-administration-lockout-warning)

<a id="high-traffic-mesh-rules"></a>

**High-traffic mesh rules**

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

<a id="cut-optional-transmissions"></a>

**Cut optional transmissions**

`set flood.retry.count 1` sets the base retry count to one. The firmware
adjusts actual retries by hop count and packet type. Use `set flood.retry.advert off` to turn off advert retries. Recheck weak routes after changing the retry count.
[Flood retry behavior](cli_commands.md#view-or-change-flood-retry-count)

Use `set flood.advert.interval 168` for one scheduled flood advert per week
or `set flood.advert.interval 0` to disable scheduled flood adverts.
`set radio2.advert off` skips the additional Radio2 advert. Review the
zero-hop `advert.interval`, periodic text beacons, and scheduled telemetry TX
if discovery and monitoring can run less often.
[Advert scheduling](cli_commands.md#view-or-change-the-flood-advert-interval)
· [Text beacons](tx_beacons.md) · [Telemetry TX](cli_commands.md#read-repeater-telemetry-history)

</details>

<details markdown="1">
<summary>Companion buttons, Bluetooth timing and notifications</summary>

<a id="cpu-idle-and-bluetooth-timing"></a>

**CPU idle and Bluetooth timing**

Switch to `set powersaving on` before manual changes. Check `get powersaving.poll.ms`. The firmware picks the idle interval from the
controls the build uses. If an older saved setting overrides it, use the
matching command below.

| Local controls | Idle poll setting |
| --- | --- |
| Polled keyboard, button, or other input | `set powersaving.poll.ms 12` |
| GPIO wake buttons, including the Heltec V4 with or without its screen | `set powersaving.poll.ms 32` |
| No local controls | `set powersaving.poll.ms 64` |

Button or rotary activity keeps the CPU awake for 20 seconds after the
last input. The setting accepts 1 to 4096 ms. Try
`set powersaving.poll.ms 128` for longer idle waits. Test
phone sync, app commands, and packet reception before keeping a new setting.
[Companion power saving](companion_cli.md#power-saving)

Bluetooth Companions request 15-30 ms by default, even when idle. On
adjustable nRF52 builds, `set bluetooth.interval 1000` opts into a slower
idle request with power saving enabled. Use `set bluetooth.interval auto`
to restore the default. The phone decides which interval it accepts.
[Bluetooth timing by build](companion_cli.md#bluetooth-connection-interval)

<a id="keep-the-features-you-use"></a>

**Keep the features you use**

| Change | What to check |
| --- | --- |
| Screen or alerts | Use a timed display mode and notification rules for the traffic you care about. [Display modes](cli_commands.md#set-display-modes-and-timeouts) · [Notification builder](notifications.md) |
| Wi-Fi or wired access | Keep your active transport enabled. You can disable BLE with `set bluetooth off` when another management connection is active. For Wi-Fi, try `set wifi.powersave min` and verify app reconnection. [Bluetooth controls](cli_commands.md#turn-bluetooth-on-or-off-companion) · [Wi-Fi power behavior](WiFi.md#wifi-power-behavior) |
| GPS | Use `set gps clock` for periodic time sync or `set gps ps` for duty-cycled positioning on supported boards. Check your position update cadence if you use tracking. [GPS modes](cli_commands.md#view-or-change-gps-state) |
| LoRa range | Lower `set tx <dBm>` in steps and test delivery on the longest link you use. [TX power](cli_commands.md#view-or-change-this-nodes-transmit-power) |

<a id="packet-filters-and-optional-transmissions"></a>

**Packet filters and optional transmissions**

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

</details>

<a id="verify-the-savings"></a>

<details markdown="1">
<summary>How to check battery use and sleep</summary>

1. Measure average current from the battery input under the same signal,
   traffic and app or bridge load. Record a quiet window and an active
   window. For a LoRa-only clock test, disconnect USB data and use LoRa admin
   to check `get cpu.freq`. Closing the terminal can leave the host connected.
   Some ESP32 repeaters wait five minutes after boot before permitting light sleep.
2. Change one setting at a time. Send numbered packets with retries
   accounted for. Check weak signals, mixed preambles and bursts. For a
   repeater, count forwarded packets and test remote login as well as RX.
3. Use `stats-radio` for accumulated TX airtime, `stats-packets` for packet
   counts, and `get radio.rxps.status` for effective receive mode where
   available. If the MCU rarely idles, collect `powersaving.diag` over a
   window long enough to include scheduled work.
   [How to measure and interpret sleep](power_saving_diagnostics.md#suggested-test)
4. Compare battery-input energy over equal time windows with similar packet
   counts. If the supply voltage is steady, multiply volts by average mA and
   hours to get mWh. Check that the node still forwards packets and answers
   admin requests before keeping the lower setting.

</details>

<details markdown="1">
<summary>How we estimated mAh and percentages</summary>

These estimates cover the ESP32-S3 chip on a Heltec V4.2 with one LoRa
profile. They assume a steady traffic rate for 24 hours, a 3.7 V battery
and 90% conversion efficiency. The radio, display, sensors and other
board loads add to both estimates.

| Packets per minute | `on` per day | `max` per day | Share of a 3,000 mAh charge saved daily |
| --- | ---: | ---: | ---: |
| Quiet repeater, 3 received and 1 reply | 54 mAh | 34 mAh | 0.7% |
| Repeater, 35 received and 8 replies | 144–151 mAh | 128 mAh | 0.5–0.8% |
| Repeater, 62 received and 13 replies | 188 mAh | 176 mAh | 0.4% |
| Bluetooth Companion, 35 received | 329 mAh | 304 mAh | 0.9% |

The repeater ran at 80 MHz with 64 ms and 512 ms polls. The range at
35 received per minute uses both 64 ms trials.

**Quiet repeater.** In [four one-minute trials](test-results/heltec_v4_quiet_repeater.csv)
the V4 received 12 of 12 packets and the peer heard all four replies.
An instrumented build used the two poll intervals at 80 MHz. We estimated
daily use from time spent in sleep calls, comparing run 1 with the average
of runs 2 and 3. Run 4 included a noise-floor calibration, so we left it
out of the comparison. These short trials didn’t measure battery current.

**Bluetooth Companion.** Both modes used a 32 ms poll. We compared the
automatic 40–80 MHz clock with fixed 80 MHz. At 3 received per minute,
interpolating between idle and 35 received (runs 23 and 24) gives about
136 mAh/day with `max`. The 30-second idle trial with `on` drew more power
than the busy trial, so we can’t reliably estimate quiet Bluetooth savings.

To recalculate, multiply the difference in estimated mW by 24 and divide
by battery volts and converter efficiency. Calculate the percentage from the unrounded power readings before rounding each column. See [repeater runs 9, 16, 18, 22 and 35](test-results/bellevue_g2_clock_trials.csv)
and [Companion runs 23, 24, 27 and 28](test-results/heltec_v4_android_ble_power.csv).

</details>

<a id="heltec-v42-with-android-over-ble"></a>

<details markdown="1">
<summary>Heltec V4.2 tests with an Android phone</summary>

The tested 80 MHz and 32 ms combination matches Max on the Heltec V4.2. Switch to `set powersaving on` before trying a different poll interval.

The 80 MHz run at the 32 ms default used about **21% less estimated
chip power under traffic** than the old 10 ms wait. At 128 ms the estimate
fell another 17%. Try 128 ms on a node you mainly operate from your phone.
At 256 ms the lowest idle reading came with a longer wait for local input
and little change in the busy estimate.

| CPU setting (MHz) | Idle wait (ms) | Idle (est. mW) | 35 RX/min (est. mW) |
| ---: | ---: | ---: | ---: |
| auto | 10 | 42.5 | 54.3 |
| 80 | 10 | 30.1 | 53.1 |
| 160 | 10 | 34.0 | 57.0 |
| 240 | 10 | 43.5 | 69.3 |
| auto | 32 | 51.8 | 45.7 |
| **80** | **32** | **16.7** | **42.1** |
| 160 | 32 | 31.8 | 49.5 |
| 80 | 64 | 17.8 | 41.2 |
| 160 | 64 | 16.3 | 49.7 |
| 80 | 128 | 17.0 | 35.1 |
| 160 | 128 | 19.6 | 43.7 |
| 80 | 256 | 11.2 | 35.3 |
| 160 | 256 | 23.7 | 43.1 |

The V4 received **455/455** scheduled advertisements over 13 busy runs.
All 28 measurement windows used the same authenticated BLE session with
zero detected disconnects. Each cell is one short observation. Phone
activity, BLE timing and background work can change the ranking, especially
when two estimates are close.

**32 ms is the default.** Saved settings take precedence. ESP32 display
builds with native hardware USB and GPIO-wake controls use the configured
wait with the screen off, one LoRa profile and a quiet BLE-only connection.
This includes a V4 with no display attached. Earlier scheduled work can
shorten the wait. The guard keeps its 10 ms cap with the screen on,
polled controls or a serial transfer in progress. Button activity keeps
the loop awake for debounce and follow-up clicks.

The V4 arms GPIO0 during manual light sleep. With BLE active, ESP-IDF
manages sleep and the main task samples the button after a timed delay.
Custom rotary movement is ignored with the screen off in power-saving mode.
The push switch can still need polling.

**For quick taps**, try `set powersaving.poll.ms 10`. The button needs
25 ms of stable input after the first sample. In a host simulation with
32 ms polling, a 75 ms press registered at all 32 start offsets and a
50 ms tap registered at 25 of 32. With 10 ms polling, the 50 ms tap
registered at all 10 offsets. The simulation stepped the start time by
1 ms and polled every millisecond after the first sample of a press.
Other work on a real board can change these timings.

The screenless Heltec V4.2 ran a Full Companion test build with power saving
on, one LoRa profile and Wi-Fi off. MeshCore Open on an LG phone stayed
connected. The firmware requested a one-second BLE interval when idle. The
link reported both 1,000 ms and 30 ms at sample boundaries as activity
changed. The BLE interval and the CPU's idle wait are separate timers.

The [Companion trial data](test-results/heltec_v4_android_ble_power.csv)
include the link interval and latency at both ends of each run. Idle windows
lasted 30 seconds with no test traffic. Busy windows lasted one minute with
35 zero-hop LoRa advertisements from a GAT562. RX counts packets read on the
V4. This test did not measure delivery time to the phone. USB data was
disconnected during each window, with ten seconds to settle before sampling.
In two separate 20-second controls with USB data active, the USB lock
stayed held and the SDK recorded zero time in sleep mode.

The estimates use the ESP-IDF power manager's time in each mode. Multiply
each mode's fraction of time by its [awake current](#power-while-awake)
at the reported clock, use 0.24 mA for the sleep mode, then multiply the
sum by 3.3 V. SDK sleep time can include time when the chip has yet to
enter physical sleep. The estimates omit extra power for BLE radio events,
LoRa, flash, display, regulators and transitions. A meter at the battery
would be needed to establish whole-board consumption.

</details>

<a id="esp32-s3-power-estimates-by-cpu-speed"></a>

<details markdown="1">
<summary>ESP32-S3 repeater tests with Bellevue traffic</summary>

For manual tuning, select `set powersaving on` first. Check `get cpu.freq`. Use the **actual** MHz in the reply to look up
power use. With `set cpu.freq 5`, a single-profile LoRa repeater can run at
5 MHz on battery, step up to 10 MHz with a native USB data host, and reach
80 MHz when Wi-Fi starts. Stop Wi-Fi while USB stays connected and it returns
to 10 MHz. Disconnect the host and it returns to 5 MHz. The saved minimum
survives a reboot. [CPU commands and USB controls](cli_commands.md#set-the-esp32-processor-speed)
· [Minimums by service](power_saving_diagnostics.md#esp32-processor-speed-and-temporary-test-controls)

**Compare energy per completed job before choosing a clock.** A slower CPU
can draw less power while awake and still use more energy if it stays awake
longer. See [Bellevue G2 traffic](#bellevue-g2-traffic),
[the same work at every speed](#energy-for-the-same-work-at-each-speed) or
[use your own timing](#estimate-energy-from-your-own-timing).

<a id="bellevue-g2-traffic"></a>

**Bellevue G2 traffic**

The Bellevue Station G2 averaged **35 packets received and 8 sent per
minute** on USA Cascadia (910.525 MHz, 62.5 kHz, SF7, CR 4/5). Its busiest
five-minute report had **309 received and 65 sent** on December 10, 2026,
from 8:09 to 8:14 PM Pacific. These are counts at one repeater. A packet
can be counted on both RX and TX, and TX includes the node's own traffic.

| Load at this site | Received per minute | Sent per minute |
| --- | ---: | ---: |
| Average | 35.0 | 7.9 |
| Busiest interval, by total packets | 61.5 | 12.9 |

The G2's USB gateway logged cumulative RX and TX every five minutes.
From December 10–12, 556 consecutive pairs of reports within the same
gateway process covered 46.57 hours, with 97,666 RX and 21,961 TX.
The calculation uses actual elapsed time and skips gaps over 315 seconds,
intervals under 285 seconds and counter resets. These reports show packet
rates. They do not show individual arrival times or how many packets the
receiver missed.

<a id="matching-the-g2-packet-rates-at-mercerwood"></a>

**Matching the G2 packet rates at Mercerwood**

**For this load, start with fixed 80 MHz, power saving on and a 512 ms
idle polling cap.** The Heltec V4.2 received every scheduled packet and
the peer heard every reply at both rates. Of the settings that completed
both loads, this one used the least estimated chip energy at normal load.
At peak, 2,048 ms saved about 0.011 mWh per run. That difference is small
and the longer cap can delay non-radio tasks.

```text
set powersaving on
set cpu.freq 80
set powersaving.poll.ms 512
```

The 42 trials used 1,794 incoming test packets. The G2 supplied the
traffic rates. These are estimates from the V4's measured timings.
Powering a different board, using a different mix of packets or keeping
other services active can change the ranking.

**Clock speed and CPU sleep do different jobs.** The clock sets the speed
of the work while awake. Light sleep pauses the CPU between jobs. The LoRa
receiver kept listening throughout CPU sleep in this test. Radio duty
cycling (`radio.rxps`) is a separate setting.

<a id="longer-idle-waits"></a>

**Longer idle waits**

`set powersaving.poll.ms` caps how long the CPU can wait between polls.
LoRa interrupts and scheduled work can wake it earlier. With 35 packets
and 8 replies at 80 MHz, raising the cap from 64 to 512 ms cut the number
of light-sleep calls from 952 to 115. Fewer wakeups also reduced the time
spent awake. Long intervals can delay work that relies on polling.

All rows below received **35/35** with **8/8** replies heard. An arrow
marks an experimental packet boost. The production setting `cpu.freq`
does not select these boost pairs.

| MHz | Poll cap (ms) | Est. awake | Est. chip mW | Run mWh |
| ---: | ---: | ---: | ---: | ---: |
| 80 | 512 | 18% | 17.76 | 0.298 |
| 160 | 512 | 12% | 16.68 | 0.279 |
| 240 | 512 | 10% | 17.89 | 0.299 |
| 40 → 80 | 512 | 19% | 17.70 | 0.297 |
| 5 → 160¹ | 512 | 28% | 23.59 | 0.397 |
| 10 → 160 | 512 | 18% | 17.44 | 0.292 |
| 20 → 160 | 512 | 15% | 16.27 | 0.272 |
| 40 → 160 | 512 | 13% | 15.60 | 0.261 |
| 80 → 160 | 512 | 12% | 16.29 | 0.272 |
| 80¹ | 2,048 | 19% | 18.18 | 0.310 |
| 160 | 2,048 | 11% | 15.64 | 0.266 |
| 40 → 160 | 2,048 | 12% | 15.20 | 0.259 |

¹ A noise-floor calibration occurred during the run.

At the **peak rate**, some of the low-power runs missed traffic. The
peer sent 49 advertisements and 13 discovery requests. Replies use a
random delay and can overlap the next incoming packet. These short
trials cannot attribute a missed packet to a particular CPU speed.

| MHz | Poll cap (ms) | RX | Replies heard | Est. chip mW | Run mWh |
| ---: | ---: | ---: | ---: | ---: | ---: |
| 80 | 512 | 62/62 | 13/13 | 24.47 | 0.409 |
| 160 | 512 | 61/62 | 12/13 | 22.49 | 0.377 |
| 40 → 160 | 512 | 60/62 | 11/13 | 22.20 | 0.373 |
| 80 | 2,048 | 62/62 | 13/13 | 23.23 | 0.398 |
| 160 | 2,048 | 60/62 | 11/13 | 21.80 | 0.373 |
| 40 → 160 | 2,048 | 60/62 | 11/13 | 20.69 | 0.353 |

The two 80 MHz runs at 2,048 ms both completed the peak load. The run
with calibration used 0.440 mWh. At 160 MHz and 2,048 ms the additional
run with calibration received 61/62 and delivered 11/13 replies.

<a id="fixed-clocks-with-a-64-ms-idle-polling-cap"></a>

**Fixed clocks with a 64 ms idle polling cap**

At **35 incoming packets and 8 requested replies per minute**, 20 MHz was
the lowest fixed clock to complete the test. **160 MHz had the lowest
estimated chip power**, with 80 MHz close behind. The V4 spent about 8.4
seconds awake at 160 MHz versus 12.4 at 80 MHz. At 240 MHz it finished
even sooner, but the higher current outweighed the time saved.

| Fixed MHz | RX | Replies heard | Est. awake | Est. chip mW | Run mWh |
| ---: | ---: | ---: | ---: | ---: | ---: |
| 5¹ | 13/35 | 2/8 | 98% | 43.72 | 0.767 |
| 8 | 21/35 | 7/8 | 91% | 41.56 | 0.720 |
| 10 | 24/35 | 8/8 | 88% | 40.72 | 0.687 |
| 20 | 35/35 | 8/8 | 71% | 34.89 | 0.583 |
| 40 | 35/35 | 8/8 | 43% | 23.51 | 0.392 |
| 80 | 35/35 | 8/8 | 21% | 19.96 | 0.333 |
| 160 | 35/35 | 8/8 | 14% | 19.03 | 0.317 |
| 240 | 35/35 | 8/8 | 12% | 20.87 | 0.348 |

¹ The 5 MHz run included a noise-floor calibration. Where repeat runs
were available the table uses the one without calibration. The wider
counters showed one more RX at both 5 and 10 MHz and one more TX at
5 MHz. At 8 MHz the V4 sent eight replies and the peer heard seven.

<a id="boosts-with-a-64-ms-idle-polling-cap"></a>

**Boosts with a 64 ms idle polling cap**

**Experimental boosts** let both low idle clocks handle the full load.
The best boost from each idle speed was 40 MHz in this model. The small
difference between 10→40 and 10→80 needs a power meter to resolve.

| Idle → work MHz | RX | Replies heard | Est. awake | Est. chip mW | Run mWh |
| ---: | ---: | ---: | ---: | ---: | ---: |
| 5 → 20 | 35/35 | 8/8 | 82% | 39.13 | 0.655 |
| 5 → 40 | 35/35 | 8/8 | 71% | 34.84 | 0.582 |
| 5 → 80 | 35/35 | 8/8 | 68% | 39.41 | 0.659 |
| 10 → 20 | 35/35 | 8/8 | 77% | 36.99 | 0.618 |
| 10 → 40 | 35/35 | 8/8 | 61% | 30.74 | 0.513 |
| 10 → 80 | 35/35 | 8/8 | 50% | 31.67 | 0.528 |

**Why did the boost use more energy?** At 10 → 80 MHz the CPU spent
10.5 seconds awake at 80 MHz and another 19.5 seconds awake at 10 MHz.
Fixed 80 MHz needed just 12.4 seconds awake. The boost saved about two
seconds of fast work at the cost of almost twenty seconds of slow work.
At 3.3 V the model puts 10 MHz awake at 46 mW and light sleep at 0.8 mW.
The counters include polling and waits as well as packet processing.
They do not isolate the cost of switching the clock itself.

<a id="peak-traffic-with-a-64-ms-idle-polling-cap"></a>

**Peak traffic with a 64 ms idle polling cap**

At **62 incoming packets and 13 requested replies**, fixed 80 MHz used
the least estimated energy among the runs with full delivery. The V4 sent
13 replies at 160 MHz, but the peer heard only 11. Each configuration had
one peak run. RF overlap and variations in reply timing can affect either
direction.

| MHz | RX | Replies heard | Est. awake | Est. chip mW | Run mWh |
| ---: | ---: | ---: | ---: | ---: | ---: |
| 80 | 62/62 | 13/13 | 27% | 26.11 | 0.435 |
| 160 | 60/62 | 11/13 | 18% | 24.92 | 0.415 |
| 10 → 40¹ | 61/62 | 11/13 | 65% | 33.77 | 0.563 |
| 10 → 80 | 62/62 | 13/13 | 47% | 33.76 | 0.564 |

¹ The 10 → 40 MHz run included a noise-floor calibration. The V4 sent
12 replies in that run.

<details markdown="1">
<summary>Test setup and how to read the counts</summary>

The G2 supplied the traffic counts. A Heltec V4.2 repeater with an ESP32-S3
ran the clock tests on a separate 906.525 MHz channel with the same
bandwidth, spreading factor and coding rate. It used power saving, one LoRa
profile and continuous radio receive. USB data, Wi-Fi and Bluetooth were
inactive during each timed window.

Each one-minute schedule used a GAT562 peer. It sent groups of signed zero-hop
advertisements and discovery requests on a fixed schedule. The normal load
was 27 advertisements and 8 requests. The high load targeted 49 advertisements
and 13 requests. The peer counted the replies it heard. The lab build
allowed 16 discovery replies per minute to generate the outgoing load.
Production firmware limits them to four every two minutes. Both radios
used `set tx -9`. The lab image shortened the startup and USB sleep
grace periods. The board warmed up before measurements began.

These tests reproduce the approximate packet rates. Real flood forwarding,
duplicates and closely spaced arrivals can change the result. Signed
advertisements require signature verification. Discovery replies differ
from forwarded packets in length and timing. The G2 stayed in service.

An arrow means an experimental clock change. The test firmware increased
the clock when radio work was pending or the driver took an interrupt,
then returned to the idle speed after 40 ms without pending work.
This behavior is only in the test build. The normal `cpu.freq` setting
adjusts for active services.

**RX** counts frames the V4 read during the clock test. **Replies heard**
counts responses received by the peer out of the number requested. The V4
checks its timer between operations, so a long operation can extend a run.
Time outside light-sleep calls estimates awake time. For each speed, multiply
its awake time by its [modeled current](#power-while-awake), then include
sleep once. The energy column uses the actual elapsed time. The power column
divides that energy by the duration so different windows can be compared.

The [trial data](test-results/bellevue_g2_clock_trials.csv) include the
clock samples, time at the higher speed and sleep counters. The wider RX
and TX counts include setup and the return to 80 MHz. These estimates
cover the chip at 3.3 V. No power meter was attached.

</details>

</details>

<details markdown="1">
<summary>How clock speed affects energy use</summary>

<a id="power-while-awake"></a>

**Power while awake**

These are chip estimates at 3.3 V. This first comparison holds **awake
time** constant and uses 80 MHz as the reference. The last column assumes
six hours awake per day (25%) at the listed speed and identical sleep for
the other 18 hours. A positive value means energy saved. A negative value
means extra energy used.

| Actual MHz | Basis | Awake current | Awake power | Power vs. 80 MHz | Energy saved per day at 25% awake |
| ---: | --- | ---: | ---: | ---: | ---: |
| 5 | Model | 13.6 mA | 45 mW | 52% less | +294 mWh |
| 8 | Model | 13.8 mA | 46 mW | 51% less | +289 mWh |
| 10 | Model | 14.0 mA | 46 mW | 51% less | +286 mWh |
| 20 | Model | 14.7 mA | 49 mW | 48% less | +271 mWh |
| 40 | Datasheet | 16.2 mA | 53 mW | 43% less | +242 mWh |
| 80 | Datasheet | 28.4 mA | 94 mW | Reference | 0 mWh |
| 160 | Datasheet | 39.9 mA | 132 mW | 40% more | −228 mWh |
| 240 | Datasheet | 51.2 mA | 169 mW | 80% more | −451 mWh |

`auto` varies by board, role and power policy. If a service holds the CPU at
80 MHz, selecting 5 MHz saves **zero** clock power during that time. For
mixed speeds, add the savings from each interval. At 10 MHz for two awake
hours and 80 MHz for the rest, the example saves about 95 mWh per day.

<a id="how-the-estimates-work"></a>

**How the estimates work**

The [ESP32-S3 Series Datasheet, section 5.6.2](https://documentation.espressif.com/esp32-s3_datasheet_en.pdf#page=67)
gives typical chip current at 40–240 MHz. The table uses the first current
column with one core doing 32-bit memory accesses, the other idle, peripheral
clocks disabled and the Wi-Fi modem asleep. PSRAM, flash access and enabled
peripherals can increase consumption.

Espressif gives no figures below 40 MHz in that table. For a rough estimate,
keep the 40 MHz idle current of 13.2 mA constant and scale only the 3.0 mA
extra for active work. This assumes `current in mA = 13.2 + 3.0 × MHz / 40`.
The idle portion may also change with clock speed. Treat the small differences
between 5, 8 and 10 MHz as uncertain. Calculations use unrounded values.

For equal awake time, `mWh saved = 3.3 × (28.4 − awake mA) × awake hours`.
The percentages apply only to the awake chip. Battery use also depends on
the LoRa receiver, TX airtime, display, GPS, regulator losses and sleep time.

<a id="energy-for-the-same-work-at-each-speed"></a>

**Energy for the same work at each speed**

Suppose the CPU needs **one second at 80 MHz** to process a batch of
packets once a minute. If the batch takes the same number of CPU cycles
at every speed, processing takes `80 / MHz` seconds. The chip then enters
light sleep for the rest of the minute. This example assumes no other
work or delays. LoRa airtime, scheduled waits and peripheral operations
do not scale with CPU speed.

| Actual MHz | Work (s) | Sleep (s) | Total per minute (mWh) | Average (mW) | Total per day (mWh) |
| ---: | ---: | ---: | ---: | ---: | ---: |
| 5 | 16 | 44 | 0.2088 | 12.53 | 301 |
| 8 | 10 | 50 | 0.1375 | 8.25 | 198 |
| 10 | 8 | 52 | 0.1137 | 6.82 | 164 |
| 20 | 4 | 56 | 0.0662 | 3.97 | 95 |
| 40 | 2 | 58 | 0.0425 | 2.55 | 61 |
| 80 | 1 | 59 | 0.0390 | 2.34 | 56 |
| 160 | 0.5 | 59.5 | 0.0314 | 1.88 | 45 |
| 240 | 0.333 | 59.667 | 0.0288 | 1.73 | 41 |

Both awake and sleeping energy count. The example uses the
[ESP32-S3 datasheet's typical light-sleep current](https://documentation.espressif.com/esp32-s3_datasheet_en.pdf#page=68)
of 0.24 mA with Wi-Fi and the SPI supply off. A board keeping PSRAM or
peripherals powered can draw more. The daily column repeats the minute
1,440 times.

**The break-even point depends on how much longer the work takes.**
For the same one-minute interval, 10 MHz uses less chip energy than
80 MHz only if the CPU stays awake for less than about **2.05 times**
as long. The ratio is `(28.4 − 0.24) / (13.95 − 0.24)`. In the example
above the work takes eight times as long, so 80 MHz wins.

</details>

<a id="choosing-between-5-and-8-mhz"></a>

<details markdown="1">
<summary>Mercerwood repeater tests at low clock speeds</summary>

<a id="mercerwood-repeater-timings"></a>

**Mercerwood repeater timings**

The Heltec V4.2 received **4 packets per run with forwarding on** and
**20 packets per run with forwarding off**. The peer heard all four
outgoing packets in every run. Compare speeds within the same test.

The **window** includes the gaps between packets. **Awake** estimates the
share of that window outside light-sleep calls. It includes polling,
calibration and waiting. For example, at 80 MHz the CPU was awake for about
52 of 120 seconds. The logs do not isolate time spent processing each packet.

<a id="forwarding-on"></a>

**Forwarding on**

The V4 answered two discovery requests and forwarded two flood advertisements.

| CPU | Window | Received | Sent | Est. awake | Est. average chip power |
| ---: | ---: | ---: | ---: | ---: | ---: |
| 5 MHz | 98 s | 4/4 | 4 | 75% | 33.94 mW |
| 8 MHz | 86 s | 4/4 | 4 | 61% | 28.16 mW |

Average chip power was an estimated 17% lower at 8 MHz. Flood round trips
took 6.4–7.2 seconds at 8 MHz and 10.4–10.8 seconds at 5 MHz. Those times
include airtime and scheduling at both ends.

<a id="forwarding-off"></a>

**Forwarding off**

The V4 received 16 advertisements and four discovery requests. It answered
the four requests and forwarded no advertisements.

| CPU | Window | Received | Sent | Est. awake | Est. average chip power |
| ---: | ---: | ---: | ---: | ---: | ---: |
| 10 MHz | 120 s | 20/20 | 4 | 94% | 43.18 mW |
| 80 MHz | 120 s | 20/20 | 4 | 43% | 41.12 mW |
| 10 MHz with five-minute refresh | 120 s | 20/20 | 4 | 68% | 31.52 mW |

The first 10 MHz run spent 2.16 times as long awake as the 80 MHz run.
Its estimated average power was about 5% higher. The later 10 MHz run
used a five-minute noise-floor refresh. There is no matching 80 MHz run
with that change.

<details markdown="1">
<summary>Exact window lengths, sleep counters and estimated chip energy</summary>

Subtract time in light-sleep calls from the window length to estimate
awake time. The calls include entry and exit overhead, so the chip may
spend less time asleep. The test measured packet counts and timing.
Power and energy come from the chip model above.

| Test | MHz | Elapsed (s) | Awake estimate (s) | Sleep calls (s) | Total (mWh) |
| --- | ---: | ---: | ---: | ---: | ---: |
| Forwarding on | 5 | 98.143 | 73.939 | 24.204 | 0.925 |
| Forwarding on | 8 | 86.081 | 52.650 | 33.431 | 0.673 |
| Forwarding off | 10 | 120.037 | 112.457 | 7.580 | 1.440 |
| Forwarding off | 80 | 120.009 | 52.078 | 67.931 | 1.371 |
| Forwarding off, five-minute refresh | 10 | 120.086 | 81.573 | 38.513 | 1.052 |

</details>

These short tests used one LoRa profile, power saving on, RXPS off and
a shortened USB disconnect delay. Repeat the comparison with your traffic
and firmware before choosing a speed for another board.

</details>

<a id="estimate-energy-from-your-own-timing"></a>

<details markdown="1">
<summary>Calculate energy use with your own readings</summary>

Use a window long enough to capture routine work. Record the actual clock
and the time spent awake, including any waits that keep the CPU running.
If you only have [sleep diagnostics](power_saving_diagnostics.md#timing-an-esp32-energy-estimate),
subtract time in successful light-sleep calls from the elapsed time as a
first approximation.

1. Multiply awake mA by awake seconds and sleep mA by sleep seconds.
2. Add those products and multiply by 3.3 V. Divide by 3,600 to get **chip
   energy in mWh**. For multiple clock speeds, add each awake interval
   separately and count sleep once.
3. Divide mWh by elapsed hours to get **average mW**. Add the average
   power of the radio and other loads on the same supply to estimate
   total node power. Multiply by 24 for mWh/day if the load repeats.

The 80 MHz run with a 512 ms polling cap received 35 packets and sent
8 replies in 60.368 seconds. The chip averaged an estimated 17.76 mW.
If the rest of the node averages another 33 mW, the total is about
50.76 mW, or **1.22 Wh/day** at the regulated supply. Allow for regulator
losses when estimating battery use. If you measured the entire node at
the battery, use that measurement directly to avoid counting loads twice.

<link rel="stylesheet" href="../_stylesheets/esp32_energy.css">
<div id="esp32-energy"></div>
<script src="../_javascript/esp32_energy.js"></script>

</details>
