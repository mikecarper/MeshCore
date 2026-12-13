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
