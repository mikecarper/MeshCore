<!-- meshcore-hosted-doc-link:start -->
<p class="meshcore-hosted-doc-link"><a href="https://mikecarper.github.io/MeshCore/power_saving_quick_start/">View this page on MeshCore Docs</a>.</p>
<!-- meshcore-hosted-doc-link:end -->

<a id="meshcore-power-saving-for-repeaters-and-companions"></a>

# Power-saving quick start

**Run these commands in the node’s CLI.**

```text
set powersaving max
get powersaving
```

If the reply says `max`, the node will manage its CPU speed and sleep timing.
You can leave the MHz settings alone. Use `set powersaving on` to go back
or if your firmware doesn’t support Max.

**Optional GPS clock sync.** If you only need GPS for time, use clock mode.
GPS wakes every 12 hours to sync the clock and skips position updates.
At a fixed site, save the position first.

```text
set gps clock
get gps
```

Use `set gps off` if you don’t need GPS, or `set gps ps` for periodic position updates.

**Unplug USB data after setup.** A connected computer can keep the node awake.

<a id="set-up-the-repeater"></a>
<a id="check-the-site-before-leaving"></a>

## Repeater

Keep forwarding and remote access on. Test a remote login and a weak route
on battery.

### Forwarding limits and overnight sleep

Choose the settings you need for the repeater. The flood, private-text, and
timed-sleep controls are available on supported KeyMind Cascade 1.19.0.1
repeater builds. Global repeat and flood daylight schedules start with the
1.19.0.2 relay-power previews.

| Goal | CLI command | Effect |
| --- | --- | --- |
| Stop relaying floods | `set radio.flood off` and `set radio2.flood off` if Radio2 is enabled | Blocks scoped and unscoped flood relays on those profiles. Direct-route relaying stays available. |
| Stop relaying private text (DMs) | `set flood.rule type=txt_msg route=any drop` | Drops private text relays on both flood and direct routes. This also drops relayed admin commands that use the same packet type. Messages addressed to the repeater itself can still be received. |
| Stop ordinary relaying | `set repeat off` | The repeater can still send its own traffic and answer admin requests addressed to it. Use `set repeat.trace off` to turn off the routed-trace exception on supported builds. |
| Pause relaying at sunset and keep admin access overnight | `set repeat.daylight 0,0` | Relaying resumes at sunrise. Use `set flood.daylight 0,0` for a schedule limited to floods. |
| Sleep at sunset and wake at sunrise | `set power.daylight on` | The node sleeps outside daylight. Use `set power.hours off` to clear a previously configured fixed-hours window. |

For a fixed site, save its latitude and longitude with `set lat <degrees>`
and `set lon <degrees>`, then check that the node's clock is set to UTC.
Use `get power.schedule` to verify the sleep schedule or `get repeat.daylight`
to verify the relay schedule. `set power.schedule off` clears the whole-node
sleep and fixed-hours filters. Use `set repeat.daylight off` to clear the
relay schedule.

Use `get flood.rule` to find the private-text rule's slot if you want to undo
it. Then use `del flood.rule.<slot>` for that rule.

### Battery thresholds after sunset

**Requires a 1.19.0.3 development build with daylight controls.** Set the
node's UTC clock and location first. Run either command or use both together.

```text
set radio2.daylight 0,0 below=60
set flood.daylight +60,0 below=50
```

- **Below 60% after sunset**, Radio2 stops receiving and transmitting.
  The primary radio stays available and can use its configured RX power saving.
- **Below 50% starting one hour after sunset**, the repeater pauses flood
  relays. Direct-route relays stay available.

Each restriction lifts at sunrise or when the battery reaches its threshold,
whichever comes first. The two offsets are minutes from sunset and sunrise,
in that order. Other forwarding limits still apply.

Check each schedule's `state` and `blocked` values and the current Radio2 mode.

```text
get radio2.daylight
get flood.daylight
get radio2.status
```

Use `set radio2.daylight off` or `set flood.daylight off` to disable that
schedule. Use `set flood.daylight on below=off` to keep its time window
regardless of battery level.

For a battery-only filter, `set flood.rule type=advert battery=0-49 drop`
blocks flood relays of adverts below 50% at any time of day.

- [Per-radio flood controls](cli_commands.md#control-flood-forwarding-by-radio-repeater-and-esp32-room-server)
- [Daylight controls by forwarding mode](cli_commands.md#schedule-forwarding-around-sunrise-and-sunset)
- [Forwarding filters](flood_filtering.md)
- [Operating hours and daylight](cli_commands.md#operating-hours-and-daylight)

<a id="set-up-the-companion"></a>
<a id="check-the-screen-button-and-phone"></a>

## Companion

Keep Bluetooth on for your phone. Turn off Wi-Fi if you don’t use it.
Set the screen to wake on a button press and turn off after 15 seconds.

```text
set display.mode button-pairing
set display.timeout 15
```

## Want longer battery life?

With one LoRa profile, you can also [let the receiver sleep between checks](power_saving.md#extra-savings-with-one-lora-profile).
Test reception before leaving a remote node.

<a id="what-the-repeater-test-showed"></a>
<a id="choose-a-wait-for-phone-use"></a>
<a id="how-to-read-the-estimates"></a>

| Heltec V4.2 example | Estimated processor savings per day with Max |
| --- | ---: |
| Quiet repeater, 3 received and 1 reply/min | **20 mAh (37%)** |
| Repeater, 35 received and 8 replies/min | **16–23 mAh (11–15%)** |
| Repeater, 62 received and 13 replies/min | **12 mAh (6%)** |
| Bluetooth Companion, 35 received/min | **26 mAh (8%)** |

Percentages compare processor use with `on`. Your whole node also powers
the radio and other hardware. The [quiet test](test-results/heltec_v4_quiet_repeater.csv)
used four one-minute trials.

[Full guide](power_saving.md) · [Savings estimates](power_saving.md#estimated-battery-savings-per-day) ·
[Repeater data](test-results/bellevue_g2_clock_trials.csv) ·
[Companion data](test-results/heltec_v4_android_ble_power.csv)
