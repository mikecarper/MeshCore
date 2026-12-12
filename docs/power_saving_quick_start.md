<!-- meshcore-hosted-doc-link:start -->
<p class="meshcore-hosted-doc-link"><a href="https://mikecarper.github.io/MeshCore/power_saving_quick_start/">View this page on MeshCore Docs</a>.</p>
<!-- meshcore-hosted-doc-link:end -->

# MeshCore power saving for repeaters and Companions

Choose the row that matches your Keymind Cascade node. The suggested settings come from Heltec V4.2 tests with one LoRa profile.

| Role | Start with | Check first |
| --- | --- | --- |
| [Repeater](#repeater) | 80 MHz, 512 ms | Forwarding and remote login |
| [Companion](#companion) | 80 MHz, 32 ms | Button wake and phone sync |

**One-command setup.** On builds that support it, run `set powersaving max`
and confirm with `get powersaving`. The firmware chooses a clock and idle
poll for your hardware. Use `set powersaving on` to restore your settings
or to try the manual commands below. See [settings for all roles](power_saving.md#automatic-settings-with-powersaving-max)
and [estimated mAh saved per day](power_saving.md#estimated-battery-savings-per-day).

Use the commands your firmware supports. The CPU setting controls how fast the chip works. The idle poll limits how long it waits between checks. LoRa receive power saving (RXPS) separately controls when the radio listens.

## Repeater

For a busy ESP32-S3 repeater with one LoRa profile, start with **80 MHz and a 512 ms idle poll**.
The firmware default is 64 ms. A longer wait reduces routine wakeups. Radio interrupts and scheduled work can wake the CPU earlier.

### Set up the repeater

Record `get powersaving` and `get powersaving.poll.ms` before changing them.
On ESP32, also record `get cpu.freq`. Skip the clock command on nRF52 and any board that does not list 80 MHz.

```text
set powersaving on
set cpu.freq 80
set powersaving.poll.ms 512
```

Check that `get repeat` reports `on` if the site should relay traffic. Keep any service you depend on for remote access. If a polled service responds slowly, try `set powersaving.poll.ms 64`.

### What the repeater test showed

Bellevue’s Station G2 averaged 35 packets received and 8 sent per minute. Its busiest five-minute interval had 309 received and 65 sent. A Heltec V4.2 at Mercerwood reproduced those rates with scheduled packets and replies, continuous LoRa receive and no USB data, Bluetooth or Wi-Fi.

| Idle poll at 80 MHz | 35 RX and 8 replies | 62 RX and 13 replies |
| ---: | ---: | ---: |
| 64 ms | 19.96 mW | 26.11 mW |
| **512 ms** | **17.76 mW** | **24.47 mW** |

Both settings received every scheduled packet and the peer heard every reply. At 512 ms, the CPU spent about 11 seconds awake in a normal minute. At 10 MHz with a 64 ms poll, it spent about 54 seconds awake and received only 24 of 35 packets during the test.

These are **chip power estimates** from timed runs. Measure at the battery to include the radio, display and regulator. Compare equal periods with similar traffic.

### Check the site before leaving

**Verify sleep.** Allow five minutes after boot. Run `set powersaving.diag on`, disconnect USB data and test forwarding and remote login over a weak link. Reconnect, freeze the results with `set powersaving.diag off`, then read `get powersaving.diag`. Closing a terminal can leave the USB host connected.

**Tune the radio separately.** CPU sleep can leave LoRa listening continuously. On supported single-profile radios, try `set radio.rxps 8` and check `get radio.rxps.status` for `effective=armed`. If reception suffers, try level 6 or restore continuous receive with `set radio.rxps off`. Scanning a second profile suspends RXPS.

[Repeater trials](test-results/bellevue_g2_clock_trials.csv) (runs 9, 10, 18, 22 and 35).
[Detailed repeater settings](power_saving.md#repeaters) and [sleep diagnostics](power_saving_diagnostics.md#suggested-test).

## Companion

For a Heltec V4 paired to a phone over Bluetooth Low Energy (BLE), start with **80 MHz and a 32 ms idle poll**. Try 128 ms if you usually operate the radio from the phone. Shorter waits help the radio catch quick button taps.

### Set up the Companion

Keep Bluetooth on. Record `get powersaving` and `get powersaving.poll.ms` first.
On ESP32, check `get cpu.freq` and use 80 MHz only if listed. Skip the clock command on nRF52.

```text
set powersaving on
set cpu.freq 80
set powersaving.poll.ms 32
```

**Check your build.** The test build uses 32 ms for GPIO wake buttons, including a V4 with no panel attached. Polled controls use 12 ms. Boards with no local controls use 64 ms. Saved values from 1 to 4096 ms take precedence after reboot.

Earlier ESP32 builds can report a 64 ms setting on a screenless V4 while the USB sleep guard still limits each quiet BLE wait to 10 ms. The table shows the wait limits exercised in the test firmware. A successful settings reply alone cannot confirm how long the CPU slept.

### Choose a wait for phone use

| Idle poll at 80 MHz | Idle | 35 packets/min | When to try it |
| ---: | ---: | ---: | --- |
| 10 ms | 30.1 mW | 53.1 mW | Quick taps go missing |
| **32 ms** | **16.7 mW** | **42.1 mW** | Everyday button use |
| 64 ms | 17.8 mW | 41.2 mW | Occasional button use |
| 128 ms | 17.0 mW | 35.1 mW | Mostly phone control |
| 256 ms | 11.2 mW | 35.3 mW | Long idle periods |

A screenless Heltec V4.2 received **455 of 455** scheduled LoRa advertisements across 13 loaded runs. The LG phone stayed connected through all 28 test windows. Each table entry is one short estimate of chip power. The test counted packets at the radio and did not measure delivery time to the app.

### Check the screen, button and phone

**Test on battery.** Disconnect USB data, let sync finish and turn the screen off. In the ESP32 test build, longer waits apply with one LoRa profile and a quiet BLE-only connection. The phone negotiates its own BLE interval. Check app sync and send a local command after the radio has been idle.

**Try a wake press.** With BLE active, the V4 polls the button. At 32 ms, simulated 75 ms presses registered at all 32 start offsets. A 50 ms tap registered at 25 of 32. If you miss taps, try `set powersaving.poll.ms 10`. After input, the Companion stays awake for 20 seconds.

**Restore settings.** Use `set powersaving.poll.ms 32` to return to the GPIO default. Use `set cpu.freq auto` to restore automatic ESP32 clock control. Turning power saving off leaves an explicit clock setting in place.

[Companion trials](test-results/heltec_v4_android_ble_power.csv) (28 windows).
[Detailed Companion settings](power_saving.md#companions) and [Bluetooth timing](companion_cli.md#power-saving).

## How to read the estimates

Each value estimates the ESP32-S3 chip’s average power at 3.3 V from time spent awake and in sleep. The repeater estimates use time in light-sleep calls. The Companion estimates use ESP-IDF power-management counters. Neither measurement captures all wake costs or the extra current used by the radio and peripherals.

For battery planning, measure at the battery terminals with the same services and similar packet counts in each test. At steady voltage, multiply volts by average milliamps and hours to get milliwatt-hours. Keep the lowest setting that still delivers the traffic and response time you need.
