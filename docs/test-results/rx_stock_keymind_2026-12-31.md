<!-- meshcore-hosted-doc-link:start -->
<p class="meshcore-hosted-doc-link"><a href="https://mikecarper.github.io/MeshCore/test-results/rx_stock_keymind_2026-12-31/">View this page on MeshCore Docs</a>.</p>
<!-- meshcore-hosted-doc-link:end -->

# Stock MeshCore vs KeyMind Cascade RX in quiet and loud conditions

Mercerwood, December 31, 2026 UTC (December 30 Pacific).
[Download the packet counts by test block (CSV)](rx_stock_keymind_2026-12-31.csv).

**The Heltec V4.2 and T096 showed the largest gains with nearby interference.**
With Morse signals 50 kHz above and below the LoRa channel, stock received no
packets on either board. KeyMind received 11/12 on the V4.2 and 9/12 on the T096.
In quiet conditions, the two builds were within 4.2 percentage points on both boards.

## Reception at a glance

Each cell shows **stock MeshCore 1.19.0 → KeyMind Cascade 1.19.0.3** on the same
receiver. Quiet means both Morse transmitters were idle. In the loud tests,
both transmitted at the same time, one on each side of the LoRa channel.
The receivers stayed on a single frequency with RX power saving off.

| Receiver | [Quiet](#quiet-environment) | [Loud, ±50 kHz](#loud-at-50-khz) | [Loud, ±125 kHz](#loud-at-125-khz) |
| --- | ---: | ---: | ---: |
| Heltec V4.2 | 95.8% → 91.7% | 0% → 91.7% | 91.7% → 100% |
| Heltec T096 | 83.3% → 83.3% | 0% → 75% | 16.7% → 100% |
| Heltec V3 | 91.7% → 87.5% | 50% → 66.7% | 83.3% → 100% |
| [MeshPocket](#stronger-signal-check) | 2.1% → 91.7% | 0% → 0% | 0% → 41.7% |
| SenseCAP T1000-E | 95.8% → 93.8% | 0% → 0% | 100% → 95.8% |
| MeshTracker X1 | 87.5% → 100% | 75% → 100% | 100% → 100% |

The tables below show packets received / sent and the reception rate.
Change is KeyMind minus stock in percentage points (pp), calculated before
rounding. Compare rates within a row because trial counts vary.

## Quiet environment

These counts combine the quiet controls from both frequency spacings.
The LoRa sender stayed on 906.525 MHz. The ESP32 RX Quiet setting is a
separate firmware control listed in the [test setup](#test-setup-and-limits).

| Receiver | Stock | KeyMind | Change (pp) |
| --- | ---: | ---: | ---: |
| Heltec V4.2 | 23/24 (95.8%) | 22/24 (91.7%) | -4.2 |
| Heltec T096 | 40/48 (83.3%) | 20/24 (83.3%) | 0 |
| Heltec V3 | 22/24 (91.7%) | 21/24 (87.5%) | -4.2 |
| MeshPocket | 1/48 (2.1%) | 44/48 (91.7%) | +89.6 |
| SenseCAP T1000-E | 46/48 (95.8%) | 45/48 (93.8%) | -2.1 |
| MeshTracker X1 | 21/24 (87.5%) | 48/48 (100%) | +12.5 |

The V3, V4.2 and T1000-E each received one fewer packet on KeyMind.
The T096 had the same reception rate on both builds. The MeshPocket result
needs the [stronger signal check](#stronger-signal-check) below.

## Loud at 50 kHz

The two transmitters keyed simultaneous dashes at 906.475 and 906.575 MHz.
The X1 received every packet on KeyMind. The MeshPocket and T1000-E
missed every packet on both builds at this spacing.

| Receiver | Stock | KeyMind | Change (pp) |
| --- | ---: | ---: | ---: |
| Heltec V4.2 | 0/12 (0%) | 11/12 (91.7%) | +91.7 |
| Heltec T096 | 0/24 (0%) | 9/12 (75%) | +75 |
| Heltec V3 | 6/12 (50%) | 8/12 (66.7%) | +16.7 |
| MeshPocket | 0/24 (0%) | 0/24 (0%) | 0 |
| SenseCAP T1000-E | 0/24 (0%) | 0/24 (0%) | 0 |
| MeshTracker X1 | 9/12 (75%) | 24/24 (100%) | +25 |

## Loud at 125 kHz

Moving the dashes to 906.400 and 906.650 MHz brought the T1000-E back to
at least 23/24 on both builds. The T096 showed the largest difference at
this spacing, rising from 4/24 on stock to 12/12 on KeyMind.

| Receiver | Stock | KeyMind | Change (pp) |
| --- | ---: | ---: | ---: |
| Heltec V4.2 | 11/12 (91.7%) | 12/12 (100%) | +8.3 |
| Heltec T096 | 4/24 (16.7%) | 12/12 (100%) | +83.3 |
| Heltec V3 | 10/12 (83.3%) | 12/12 (100%) | +16.7 |
| MeshPocket | 0/24 (0%) | 10/24 (41.7%) | +41.7 |
| SenseCAP T1000-E | 24/24 (100%) | 23/24 (95.8%) | -4.2 |
| MeshTracker X1 | 12/12 (100%) | 24/24 (100%) | 0 |

## Stronger signal check

The stock MeshPocket received only 1/48 quiet packets in the main test.
That leaves little room to measure additional losses from Morse. In a
separate check the T-Deck sent LoRa and the MeshTower V2 took its place
as one of the two Morse transmitters. The T096, T1000-E and MeshPocket
each received **12/12 quiet and 12/12 at ±50 kHz on each build**.
The swap changed both the wanted signal and one interference source.
It confirms that stock could receive the packets under those conditions.

## Test setup and limits

- **LoRa signal.** MeshTower V2 sent 32-byte direct packets on 906.525 MHz
  at SF7, 62.5 kHz bandwidth, coding rate 4/5 and a 32-symbol preamble.
  All three transmitters reported a power setting of -9 dBm.
- **Interference.** A WisMesh Tag and a T-Deck each sent a Morse T at
  11 words per minute. Both 327 ms dashes overlapped the LoRa packet.
  The radios swapped high and low frequencies. Quiet and loud trials
  ran in random order within each pair.
- **Receiver settings.** All receivers listened continuously on the primary
  channel. RX power saving, radio2 scanning and frequency hopping were off.
  The comparison uses each board’s initial KeyMind settings. The T096
  amplifier was on and V4.2 chip gain was off, unlike fresh installs.
- **Scoring.** The V3 and V4.2 used direct RX counters. The other four
  receivers also had to match the transmitted payload. In the CSV, quiet
  rows retain their block’s frequency assignment with the actual Morse
  frequencies blank. The main comparison contains 864 reception checks.
  The stronger signal check adds 144.

Stock ran build `a292187` on all six boards.

| Receiver | Chip | KeyMind build | KeyMind settings |
| --- | --- | --- | --- |
| Heltec V4.2 | SX1262 | `23d752ee` | Chip gain off, RX Quiet on |
| Heltec T096 | SX1262 | `23d752ee` | Chip gain on, external amplifier on |
| Heltec V3 | SX1262 | `e9048e89-rxwire` | Chip gain on, RX Quiet off |
| MeshPocket | SX1262 | `23d752ee` | Chip gain on |
| SenseCAP T1000-E | LR1110 | `e9048e89` | Chip gain on |
| MeshTracker X1 | LR2021 | `e9048e89` | Chip gain on |

The builds ran at different times. The results describe this bench and these
settings. Antenna placement and uncalibrated signal levels limit comparisons
between boards. One packet in a 12-packet trial changes the rate by 8.3
percentage points. Small differences warrant a longer repeat. Separate
KeyMind gain, RX power saving and radio2 tests, including the V3 outage
during scanning, are outside these counts.
