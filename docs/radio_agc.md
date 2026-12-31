<!-- meshcore-hosted-doc-link:start -->
<p class="meshcore-hosted-doc-link"><a href="https://mikecarper.github.io/MeshCore/radio_agc/">View this page on MeshCore Docs</a>.</p>
<!-- meshcore-hosted-doc-link:end -->

# Old AGC reset and new receive refresh

The new periodic method briefly sleeps and wakes the radio, then resumes
reception. The old method also runs radio calibration. Both keep the existing
`agc` command name for compatibility. Neither is a crystal frequency-trim
adjustment or an MCU reboot.

## SX1262 install and upgrade behavior

New SX1262 installs start with both periodic timers off. ST register protection
and the [RX degradation watchdog](cli_commands.md#check-for-degraded-reception)
remain independent. The watchdog needs enough received traffic to learn a
baseline. It can request an idle AGC reset and escalate to radio recovery.

| Previous setting | Primary timer (`agc`) | Full calibration timer (`agc.old`) |
| --- | --- | --- |
| Missing or disabled | Off | Off |
| Previous default | 16 seconds becomes off | `auto` becomes off |
| Custom positive interval below 600 seconds | 600 seconds | 600 seconds |
| 600 seconds or longer | Keep the interval | Keep the interval |

The previous format stored an explicit primary 16 just like the default.
Set it again after upgrading if you want that interval. The table applies
independently to each timer. An explicit old interval of 16 seconds counts
as custom. The migration leaves saved gain and ST register choices alone.

**Shorter settings are still allowed.** For example, `set agc 16` enables
primary refresh and `set agc.old 4` requests calibration every four seconds.
New settings keep their normal ranges and survive reboot. Check the two
intervals with `get agc` and `get agc.old`. The [two-frequency retune
patch](radio_profiles.md) is installed on eligible SX1262 scans and
automatically checked again after recovery.

## SX1262 lockup workaround

The SX1262 uses the ST workaround by default. In the
[off-channel tests in issue 4172](https://github.com/meshcore-dev/MeshCore/issues/4172#issuecomment-8121077397),
the receiver with an external low-noise amplifier decoded more weak packets
through strong nearby interference with ST's setting. The difference was
small on the tested receiver without an amplifier. Site performance can vary.
The [Mercerwood checks](test-results/sx1262_agc_modes_2026-12-28.md) cover
mode selection and packet forwarding on a GAT562.

Use `get agc.patch` and `set agc.patch st|legacy|off|default` on the
SX1262 CLI. The selection is saved separately from the refresh timers.
Changing modes requires a reboot so the chip starts with its original
register values and a fresh list of registers to retain through sleep.
Disabling the workaround leaves RX gain retention enabled. Use this mode
for comparisons, since lockups may return.

The build option `SX126X_REGISTER_PATCH` uses the
[upstream mode numbers](https://github.com/meshcore-dev/MeshCore/pull/4187).
Mode 2 masks register 0x08A3 with 0x01, preserving only bit 0. Mode 1
sets bit 0 of 0x08B5. Mode 0 leaves both registers alone. A saved explicit
mode overrides this build option until `set agc.patch default`.

## What changes on Heltec V4 / SX126x

| | Old full receiver reset | New receive refresh |
| --- | --- | --- |
| Sequence | Warm sleep, RC standby, `Calibrate(0x7F)`, image calibration for the operating frequency, restore RX settings, resume RX. | Stage same-channel duty-cycle RX, allow a natural sleep/wake cycle, stop duty cycling and verify continuous RX reentry. |
| Calibration | Recalibrates the radio's internal blocks, including ADC, PLL and image rejection. Restores configured RF-switch/gain settings and applicable register patch. | Does not request full or image calibration or change the configured frequency or gain. |
| Noise-floor estimate | The independent legacy reset requests fresh samples, retaining the previously valid estimate while collecting. | Keeps the estimate and collection state; applies the normal RSSI settling delay after RX reentry. |
| Execution | Synchronous command sequence, including a 5 ms delay and bounded BUSY polling. The legacy helper continues after command errors. | Asynchronous: the main loop advances the operation, checks results and preserves packet ownership. Failed or unconfirmed cycles receive no success credit. |
| Current control | With `agc.old auto` and AGC enabled, full calibration runs every four minutes with Radio2 off. With Radio2 on, it follows a successful primary refresh at intervals of 240 seconds or longer. | Primary saved `agc` / `agc.reset.interval` timer on supported builds. |

The sleep/wake cycle affects the radio's receiver circuitry and oscillator;
it is more than restarting only the crystal. **Receive refresh** describes
what the new code verifies. Calling it an **AGC reset** does not establish
that the internal automatic gain-control state was reset or that sensitivity
improved. See the [Semtech SX1261/2 datasheet, sections 9.3 and 13.1.7](https://cdn.sparkfun.com/assets/6/b/5/1/4/SX1262_datasheet.pdf)
for the underlying sleep and duty-cycle modes.

The old method remains available for comparison and existing recovery paths.
Its "full reset" name refers to the receiver maintenance sequence above, not
asserting the radio's hardware reset pin. Hard radio recovery is separate.

Every board using the SX1262 driver now enables AGC lockup protection and
retains it through sleep, without requiring a board flag. This covers ordinary
RXPS and the new receive refresh, including when `radio.rxps` is off. Runtime
gain changes and old AGC resets preserve the retention list too. The Ebyte
custom initializer applies the same checked protection. This implements
[upstream PR #3824](https://github.com/meshcore-dev/MeshCore/pull/3824) together
with the sleep-retention fix. SX1268, LLCC68, STM32WL, LR1110 and LR2021 do not
receive SX1262-specific register writes. See the
[V4 sleep-retention hardware results](test-results/sx1262_agc_sleep_retention_2026-11-12.md).
The [T1000-E and W12 sleep checks](test-results/lr_sleep_checks_2026-11-12.md)
record observations for those separate radio families.

## How the noise floor is measured

`stats-radio` reports the latest published idle RSSI estimate. The firmware
avoids sampling during packet reception. Received-packet RSSI appears
separately as `last_rssi`.

- **Heltec V4 and V4 R8 with one profile and RXPS off.** The Agessaman collector
  takes readings at loop speed and averages 64 accepted whole-dBm samples.
  It accepts readings strictly below the published floor plus 14 dB. With a
  floor of −105 dBm, −92 dBm passes and −91 dBm is rejected.
- **Other builds using the shared RadioLib wrapper, including radio2 and
  RXPS on V4.** The guarded estimator spaces samples at least 25 ms apart
  and uses the 12.5th percentile of 64 readings. When a previous estimate is
  valid, it blends 25% of that estimate with 75% of the new one. A rise of
  more than 15 dB must persist across three complete blocks before it is
  accepted. On a quiet channel, 64 samples take about 1.6 seconds on a
  single profile. The CPU can sleep between samples. If RXPS is active,
  the receiver temporarily listens continuously during collection.

With automatic timing (`0`), one receive profile and `powersaving on`, a
successful reading starts a five-minute wait before the next routine
collection. This applies to Repeater, Room Server, Companion and Sensor even
while USB or another service keeps the processor awake. The setting is
independent of `radio.rxps`. A busy channel can delay publication beyond
five minutes.

With `powersaving off`, the V4 and V4 R8 single-profile collector with RXPS off
again accepts the dispatcher's two-second refresh requests. Other boards using
the guarded estimator already wait five minutes after a successful reading.
With radio2 enabled, both profiles share one routine collection every
15 minutes regardless of power saving or logging. Each profile gets its own
64 samples. Switching continues during collection. When a sample is due, a
short visit can extend to the RSSI settling time (7 ms for dedicated
SX1262, SX1268 and LLCC68 builds, 20 ms for other and universal builds).
Longer visits keep their usual duration. A failed collection times out after
30 seconds and waits the same 15 minutes before the next routine attempt.

Startup, changes to the receive path and forced recalibration can still start
a fresh baseline immediately.

Use packet reception tests to compare sensitivity. A cached RSSI estimate
also reflects the estimator, the local RF activity, and the receiver gain.

### Testing a fixed interval

Use [`set radio.noise.interval 2`](cli_commands.md#radio-noise-interval) to
request a measurement every two seconds. You can choose any whole number
from 2 through 900 seconds. This overrides the routine wait for both single
and dual profiles. Each collection still needs 64 accepted samples per
profile. If a collection is in progress, the receiver continues it and
skips that request. With RXPS enabled, more frequent continuous listening
can increase power use.

Check the interval with `get radio.noise.interval`. Run
`set radio.noise.interval 0` or reboot to restore automatic timing.

### Heltec V4.3 weak reception on 1.18.0.2

Check the external amplifier setting with `get radio.fem.rxgain`. If the
V4.3 receives nearby nodes and misses weaker ones, try
`set radio.fem.rxgain off`. The command saves the setting across reboots.
`radio.rxgain` controls the separate internal SX1262 gain.

On the same V4.3 at 904.525 MHz, 62.5 kHz, SF7 and CR5, 1.18.0.2 received
2 of 10 weak probes with external gain on and 10 of 10 with it off.
1.17.1.8 received 10 of 10 with either setting.

With the external LNA on, alternating the CPU speed in 1.18.0.2 gave 18 of
20 weak packets at 80 MHz and 5 of 20 at 160 MHz. The updated Full OLED V4
repeater uses 80 MHz for Auto. On 1.18.0.2, use `set cpu.freq 80` to try
the same clock if you need to keep the LNA enabled. See
[Heltec V4 receive issue #29](https://github.com/mikecarper/MeshCore/issues/29).

## Automatic selection

Use `set agc.old auto` to opt into automatic calibration on SX1262. Other
supported radios default to `auto`. With the primary timer enabled, the
full receiver calibration depends on Radio2.

- **Radio2 off** — A separate timer requests full calibration every
  **four minutes** and waits for the radio to be idle. Even a longer primary
  interval uses this same timer, with no extra calibration after the pulse.
- **Radio2 on** — Enabling either secondary receive mode cancels the separate
  timer. Full calibration follows a successful primary refresh only when
  the configured interval is at least 240 seconds. A delay caused by traffic
  does not count toward that threshold. Turning Radio2 off starts a fresh
  four-minute timer.

`set agc 0` disables both automatic operations. An explicit `agc.old` interval
or `off` takes precedence in either Radio2 mode.

The cutoff controls the optional old-reset policy, not calibration needed for
recovery. Restoring an LR2021 PRAM scanner after a primary sleep/wake may require
a cold radio reset and full base/frontend calibration even below 240 seconds.
That calibration belongs to primary restoration; it does not satisfy the
automatic old half at 240 seconds or longer. W12 hardware testing verified
three short primary refreshes and both halves of a real 240-second cycle,
including a separate old-helper increment after primary cold restoration.

The combined Radio2 operation first requires a witnessed refresh and checked RX
reentry. Its old-reset half then waits for an idle primary visit, without
repeating the pulse or interrupting a packet. Changing or disabling the interval
discards an outstanding completion. The next interval starts after both halves
complete. Most legacy helpers report admission rather than checked success of
every calibration command; the LR2021 periodic path checks command and restore
results. Failed or unconfirmed pulses do not trigger the
automatic old reset.

LR2021 also supports the old-reset policy. Its checked native sequence uses RC
standby, `Calibrate(0x6F)` and forced frontend calibration at the actual programmed
frequency and all enabled profile frequencies. Ordinary single-profile and
native RXPS operation include retained sleep/wake. A known-resident PRAM/LDO
scanner session omits that sleep/wake step while still performing full
calibration in checked RC standby. The scanner is warm-paused and its restart
must be verified. A resident image must not be rewritten while active; an
actual hard reset invalidates its loaded marker. Descriptor words alone do
not verify a working scanner. The wrapper restores modem, protocol, power,
gain and receive mode,
including multi-SF or RXPS. Noise-floor refresh stays queued for the next host
sampling window while PRAM owns reception. A busy receiver or pending packet defers
the operation; failed calibration/restoration gets no success credit and waits
the normal reset interval before another attempt. Device faults remain visible
through the existing LR2021 radio-apply diagnostics.

The command mask, frontend frequency encoding and retained-sleep behavior follow
[Semtech's LR20xx driver](https://github.com/Lora-net/usp/tree/main/smtc_rac_lib/radio_drivers/lr20xx_driver).

This LR2021 implementation has host command/fault/ownership tests and build
checks. The [W12 hardware test](test-results/lr2021_legacy_agc_2026-11-08.md)
passed single-profile legacy calibration (12/12 RF), native RXPS (12/12 incoming,
1/1 outgoing), single-profile multi-SF (8/8), and nine quiet dual-profile/multi-SF
calibrations followed by 18/18 RF probes with maintenance disabled. The final
candidate also completed three independent old calibrations, three short
primary cold-restoration cycles and a real four-minute primary-plus-old cycle,
with verified scanner return and no reported failure or unplanned recovery. Its four
old-helper calls took 26.301-26.357 ms, excluding scanner pause/rehook. A
concurrent-traffic scanner handoff limitation remains unresolved; these tests
do not establish sensitivity, RF downtime or lossless traffic handling.
Builds that omit legacy support with `MESH_ENABLE_OLD_AGC=0`, including the
default compact STM32 builds, retain the new method alone. Drivers without
receive-refresh support keep their existing primary method.

## Settings

Read the current settings before changing them:

```text
get agc
get agc.old
get agc.status
```

Start primary maintenance at 16 seconds with the independent old timer off.

```text
set agc.old 0
set agc 16
```

To compare with the old method on a fixed 16-second interval, use

```text
set agc 0
set agc.old 16
```

Both settings survive reboot. Restore the recorded values after a comparison.
`agc.old` accepts these saved policies:

- `set agc.old auto` restores [automatic selection](#automatic-selection).
- `set agc.old off` or `set agc.old 0`: disable the old timer **and** the automatic
  old half, including when `agc` is 240 seconds or longer. Recovery watchdogs
  remain independent of these periodic-maintenance controls.
- `set agc.old 1` through `set agc.old 86400`: run an independent old timer at
  that interval in seconds, replacing the automatic old half. The primary timer
  continues using the new method on its own schedule.

For only the old reset every **4 seconds**, including after reboot:

```text
set agc 0
set agc.old 4
```

For only the new method every four minutes:

```text
set agc.old off
set agc 240
```

Other radio families keep the 16-second primary default and existing saved
intervals. The primary timer adapts in every device power mode, including
`powersaving off` and dual-profile operation. Every two completed cycles
double the interval up to 60 seconds. A 16-second interval progresses from 16 to
32 to 60 seconds. A radio recovery restores the starting interval. Changing
power modes preserves the current backoff.

The primary setting uses four-second steps. Intervals of 60 seconds or more
keep their configured length. Zero disables the primary timer. The independent
old timer stays fixed. Compact builds can omit old-reset support and return
`Error: unsupported`.

The old policy is saved separately from application preferences. A missing
record uses the chip default. An unreadable or corrupt record disables old
resets for that boot. A failed save reports an error and attempts to restore
the previous runtime setting.

Active duty-cycle `radio.rxps` suspends the primary timer because the radio is
already sleeping and waking. Continuous-RX fallback still permits maintenance.
This suspension includes the combined operation. The four-minute timer with
Radio2 off and explicit positive `agc.old` intervals keep running during RXPS.
With Radio2 enabled,
the new method waits for an idle primary visit and temporarily extends that
visit; packets on the secondary profile can be missed during that time.

For full ranges, diagnostics and scheduling details, see
[AGC CLI settings](cli_commands.md#view-or-change-the-agc-reset-interval).
`get agc.status` and the pulse timing counters describe the receive-refresh
half; they do not measure the subsequent full calibration.

## Timing and V4 test evidence

The V4 test used a compensated sleep request of **3116 microseconds** with a
1600-microsecond TCXO startup allowance. This encoded 33 sleep-timer ticks
after transition compensation.

In the [November 5 V4 test](test-results/heltec_v4_rxps_half_ms_margin_2026-11-05.md),
sampled BUSY-high spans were 3.041-3.082 ms. Whole operations took about
126-128 ms, including about 120 ms of initial RX listening. Listening time is
not dead time. Timing depends on radio settings and packet activity.
Those measurements cover the new refresh alone, not the combined operation.
The four-minute selection rule is covered by host regression tests for the
boundary, ownership deferrals, configuration changes and unsupported backends;
it has not been timed on hardware as a combined sequence.

The tests verified natural wakes, RTC cleanup, RX reentry and subsequent packet
reception. They did **not** measure internal AGC state, calibrated sensitivity,
or battery savings. The uncontrolled antenna comparison did not establish the
cause of the reported V4 sensitivity/noise-floor difference or prove this
refresh fixes it. Displayed noise-floor differences alone did not predict
which receiver decoded more packets.

## Other radio families

Supported SX126x, LR1110, LR1121 and LR2021 drivers use their chip's duty-cycle
mechanism. SX1276 instead uses a checked, host-timed sleep/wake sequence.
The old reset's exact calibration sequence is driver-specific; the table above
describes SX126x. Other drivers retain their existing maintenance behavior.
Building with `MESH_WARM_RX_REFRESH=0` selects the previous primary method;
it is not a runtime CLI setting.

Implementation: [SX126x legacy reset](https://github.com/mikecarper/MeshCore/blob/keymindCascade/src/helpers/radiolib/SX126xReset.h),
[SX126x receive refresh](https://github.com/mikecarper/MeshCore/blob/keymindCascade/src/helpers/radiolib/SX126xPulseWrapper.h),
[shared scheduling and recovery](https://github.com/mikecarper/MeshCore/blob/keymindCascade/src/helpers/radiolib/RadioLibWrappers.cpp).
