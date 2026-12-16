<!-- meshcore-hosted-doc-link:start -->
<p class="meshcore-hosted-doc-link"><a href="https://mikecarper.github.io/MeshCore/test-results/heltec_battery_input_2026-12-15/">View this page on MeshCore Docs</a>.</p>
<!-- meshcore-hosted-doc-link:end -->

# Heltec V3 and V4.2 battery-input tests

**V4.2 kept running at 3.00 V but did not answer after a cold start at that
setting.** It returned 13/13 probes after the supply was lowered from 3.10 V,
including a wake from timed deep sleep. After a power cycle at 3.00 V the same
setup returned 0/5. Another cold start at 3.30 V restored replies without
moving the antennas. The lowest confirmed cold starts at Mercerwood on December
15, 2026 were **3.10 V for this V4.2** and **2.97 V for this V3**.
The [firmware defaults](../battery_monitoring.md#running-on-battery) use
3.00 V for V3 shutdown and 3.10 V for V4.2 and V4.3 shutdown. Both restart
at 3.35 V. This test did not include V4.3 or V4 R8.

## Results

Each row covers a separate run on the bench supply with the target USB
disconnected. Voltage columns are medians in volts. The supply column is
the operator's setting. The two ADC columns come from the target board.
The [per-probe data](heltec_battery_input_2026-12-15.safe.json) uses
run-local boot numbers and omits device identifiers.

| Target | Supply | SX1262 drive | Replies | Before TX | During TX | Observation |
| --- | ---: | ---: | ---: | ---: | ---: | --- |
| V3 | 2.97 | −9 | 3/3 | 2.759 | 2.733 | Running after USB disconnect |
| V3 | 2.97 | 22 | 10/10 | 2.759 | 2.602 | Woke from timer sleep |
| V3 | 2.97 | −9 | 3/3 | 2.742 | 2.733 | Cold start confirmed |
| V3 | 3.30 | −9 | 3/3 | 3.266 | 3.248 | Cold start confirmed |
| V3 | 3.30 | 22 | 10/10 | 3.266 | 3.126 | Woke from timer sleep |
| V4.2 | 3.30 | −9 | 3/3 | 3.248 | 3.231 | Running after USB disconnect |
| V4.2 | 3.30 | 0 | 5/5 | 3.266 | 3.213 | Woke from timer sleep |
| V4.2 | 2.97 | −9 | 0/5 | — | — | Two attempts after power cycle and antenna separation |
| V4.2 | 3.10 | −9 | 3/3 | 2.969 | 2.925 | Cold start confirmed |
| V4.2 | 3.10 | 22 | 10/10 | 2.969 | 2.559 | Woke from timer sleep |
| V4.2 | 3.00 | −9 | 3/3 | 2.759 | 2.724 | Supply lowered while running |
| V4.2 | 3.00 | 22 | 10/10 | 2.742 | 2.401 | Woke from timer sleep |
| V4.2 | 3.00 | −9 | 0/5 | — | — | Two probe batches after a power cycle |
| V4.2 | 3.30 | −9 | 3/3 | 3.266 | 3.231 | Cold start with antennas still separated |
| V4.2 | 3.30 | 22 | 10/10 | 3.266 | 2.847 | Woke from timer sleep |

## What was measured

The dedicated [bench firmware and runner](https://github.com/mikecarper/MeshCore/blob/keymindCascade/tools/hil/heltec_voltage.md)
use the MeshCore board and radio drivers. One board stays on USB as the
reference while the other runs directly from the supply. The reference
sends numbered probes at −9 dBm on 909.5 MHz, 62.5 kHz, SF7, CR5. A successful
probe requires reception of its matching response. No automatic retries.

The previous transmission's minimum sampled ADC voltage travels in the next
reply. A missing previous sample is excluded. A new boot ID with a power-on
reset confirms a cold start. A new boot ID with a deep-sleep reset after the
requested three-second sleep confirms timer wake.

The reference reported 0 dBm on the strongest V3 replies. The initial
V4.2 test used reduced drive to avoid overloading the nearby receiver.
The drive setting cannot establish radiated power, especially with a V4
front end. No calibrated RF power or weak-signal measurement was made.

At the 3.00 V setting, the V4.2 reported as little as 2.358 V during
transmission. A low telemetry reading alone cannot establish the connector
voltage, especially when a separate current sensor is measuring another rail.
The samples taken during transmission here are specific to the bench firmware.

The test bypasses normal application battery checks. It does not exercise
flash writes, Wi-Fi, BLE or the full repeater. Verify the voltage at the
battery connector before changing cutoff settings. The ADC can read below
the supply setting even before a transmit burst. Short dips can escape
sampling, and an unanswered probe alone cannot distinguish startup, RX and
TX failures.

**Deployment implication.** The last V4.2 run at 3.30 V reported 3.266 V before TX.
That reading lets a running node continue above its 3.10 V cutoff.
The standard repeater compares the reported voltage with its 3.35 V startup
threshold. It would wait for more charge at that reading. A single short TX
dip cannot trip its normal ten-second confirmation. Setting the restart
threshold to the lowest successful bench supply setting would leave little
margin for calibration, wiring losses or changes in temperature.
