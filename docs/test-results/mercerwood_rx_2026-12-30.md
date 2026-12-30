<!-- meshcore-hosted-doc-link:start -->
<p class="meshcore-hosted-doc-link"><a href="https://mikecarper.github.io/MeshCore/test-results/mercerwood_rx_2026-12-30/">View this page on MeshCore Docs</a>.</p>
<!-- meshcore-hosted-doc-link:end -->

# Mixed-preamble receive checks at Mercerwood

December 30, 2026 UTC (December 29 Pacific). [Per-probe results](mercerwood_rx_2026-12-30.csv).

Three duty-cycled receivers matched **18/18** expected receptions of
96-symbol adverts with a 112 ms receive window and **2/18** after their
original settings were restored. The continuous T096 matched all 18
adverts across the three rounds.

## Method

The GAT562 sent six zero-hop adverts per round on 910.525 MHz, SF7,
62.5 kHz, CR 4/5, with the TX setting at −9 dBm. FHSS and repeating were
off. Temporary radio settings selected the TX preamble. For each probe
the sender had to count a single transmission and the listeners had to
remain silent. A reception required a direct RX counter increase and
a frame matching the GAT562 public key. Blank RSSI cells indicate that
the listener reported no matching frame.

| Receiver | Original RX / sleep (µs) | 112 ms RX, 96 symbols | 112 ms RX, 32 symbols | Restored RX, 96 symbols |
| --- | ---: | ---: | ---: | ---: |
| MeshTracker X1, LR2021, level 8 | 43360 / 15969 | 6/6 | 6/6 | 0/6 |
| W12, LR2021, level 6 | 41704 / 11882 | 6/6 | 6/6 | 0/6 |
| T1000-E, LR1110, level 8 | 38954 / 15982 | 6/6 | 6/6 | 2/6 |
| T096, SX1262 | Continuous | 6/6 | 6/6 | 6/6 |

The existing applications ran with manual RX periods for the first two
rounds. The original sleep periods stayed in effect. All three radios
reported armed RXPS before and after each round. Reapplying the saved
levels and the 16-symbol RXPS timing assumption restored the original
periods exactly. The GAT562 returned to its saved channel after each round.

## Timing and limits

Each symbol lasts 2.048 ms. The timing model allows 96 symbols for the
preamble, 4.25 for synchronization, eight for the header and one for
margin. That totals 223.744 ms. Two 112 ms windows cover that interval
even after rounding down to whole 32.768 kHz timer ticks. Increasing
only the RX period preserves the existing sleep limit for short senders.
The longer listening interval increases the fraction of each idle cycle
spent listening. Using `RX / (RX + sleep)` with the requested periods
gives the following estimates. Wake transitions, traffic and board power
draw also affect battery life. No current measurement was taken.

| Receiver | Original listening time | With 112 ms RX |
| --- | ---: | ---: |
| X1 | 73.1% | 87.5% |
| W12 | 77.8% | 90.4% |
| T1000-E | 70.9% | 87.5% |

These short, strong-signal trials tested the proposed periods on installed
firmware. Host tests separately exercise automatic period selection and
retune recovery. Other flood traffic was observed during 1, 5 and 5
probe windows respectively. The tests do not establish the exact chip
timeout mechanism, weak-signal performance or the cause of a particular
miss during the earlier hopping run.
