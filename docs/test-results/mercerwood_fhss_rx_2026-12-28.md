<!-- meshcore-hosted-doc-link:start -->
<p class="meshcore-hosted-doc-link"><a href="https://mikecarper.github.io/MeshCore/test-results/mercerwood_fhss_rx_2026-12-28/">View this page on MeshCore Docs</a>.</p>
<!-- meshcore-hosted-doc-link:end -->

# Mercerwood receive and forwarding checks

December 28, 2026 UTC (December 27 Pacific). [Per-probe results](mercerwood_fhss_rx_2026-12-28.csv).

The bench used Heltec V4.2 and GAT562 30S repeaters and a MeshTracker X1
Companion. Three Companions on the previous firmware joined the hopping
checks, a Heltec T096, Heltec MeshTower V2 and LILYGO T-LoRa Pager. The
X1 uses an LR2021. The other five reported SX1262.

The six radios started on the December 27 bench applications. The three
test radios first ran `321135253`, then the changes through `018bec59b`.
The GAT562 full application was built before the CLI packing manifest
refresh, with the same repeater source (embedded label `eeefdc6c`).
The control radios stayed on their installed applications.

## Results

| Round | Probes | Expected receptions observed | Matched Companion frames |
| --- | ---: | ---: | ---: |
| Hopping baseline, six radios | 6 | 30/30 | 20/20 |
| First hopping build, six radios | 12 | 60/60 | 40/40 |
| Final hopping build, six radios | 6 | 30/30 | 20/20 |
| Final fixed channel, three radios | 3 | 6/6 | 2/2 |
| Final hopping, CAD enabled on the two repeaters | 3 | 6/6 | 2/2 |

The radio command set TX to -9 dBm. The 50-channel plan used seed
122525, 902-928 MHz, BW125, SF7, CR 4/5, preamble 32, sync channel 0.
TempRadio used 915 MHz with the same modulation. Returning via
`normalradio` resumed passive following. The T096 made time requests.
All three followers showed lock within 79 seconds on the final return.
No tune failure counter increased in either final hopping probe round.

With repeating disabled, each radio transmitted in turn. The repeaters
sent zero-hop adverts. Companions sent uniquely tagged raw data.
`counter_matches` uses the receivers' direct-packet deltas.
`companion_matches` checks the advert identity or payload in the received
frame. Only complete rounds with one counted transmission per probe are
shown. Short initial read windows missed delayed adverts and one Pager USB
timeout interrupted a round. The replacement round allowed 8 s for Pager
reads. The table omits those incomplete measurements.

## One-hop forwarding

The X1 sent synthetic flood REQ and PATH frames with a fresh payload.
Only the named repeater had forwarding enabled. Count a return once per
probe when the X1 receives the same payload with that repeater's hop.
Retries can add transmissions. For these rows, counter matches use flood
RX deltas, requiring two receptions on third-party observers. The
follow-up also recorded the hop counts on matching frames at the T096.
These checks exercise routing, without testing an authenticated login.

| Final build | X1 received the expected return |
| --- | ---: |
| Fixed frequency | 4/4 |
| FHSS | 3/4 |
| FHSS follow-up, independently observed by T096 | 16/16 |

At 06:57:46 UTC the GAT562 counted a REQ retransmission and the V4.2
counted two flood receptions. The X1 counted no return. Those counters
cannot identify the missed packet's cause. Both the X1 and T096 saw
the expected one-hop frames on all 16 follow-up probes.

## Timing and limits

- Reapplying level 8 during TempRadio used saved BW62.5 timing before
  the fix. The fixed GAT562 retained 20485/7991 us RX/sleep on BW125
  after setting the oscillator delay again. The X1 retained 15985/24375 us
  after setting the level again. The normal settings retained their own
  timings.
- The GAT562 reported `check=failed-continuous` and RXPS error -707
  during fixed-channel testing. It continued receiving. The original
  1600 us setting, 2400 us and 6000 us all recorded a clock-check failure
  during the investigation. See the [GAT562 follow-up](#gat562-oscillator-follow-up).
- Host tests covered missed interrupt timestamps, lock loss during a
  retained send and repeated CAD overruns. The slow-CAD test used a
  simulated clock. The physical CAD check used the normal SF7 plan.
- Two emulated Station G3 repeaters used different sockets in MeshBench
  and QEMU at `b87b1fbe0`. Each power-saving setting passed 8/8 flood
  and 4/4 direct checks. No physical G3 was attached. These short tests
  cannot establish weak-signal performance or rule out a multi-day fault.

## Bench handoff

All six radios reported lock at 07:02:08 UTC after the original applications
were restored. Hardware identities, saved radio and RXPS settings, transmit
power, repeat mode and hopping configuration matched the pre-test checks.
This verifies hop timing only. The test did not measure absolute UTC error.
No bootloaders changed and no traffic generator was left running.

## GAT562 oscillator follow-up

The GAT562 30S latched the SX1262 oscillator flag across native RX duty
cycles. The firmware treated that single flag as proof that the selected
delay had failed and kept receiving continuously until a retry or reboot.
It was possible to receive a valid packet and lose power saving on that
same packet.

On a diagnostic build, the first controlled start passed. After five
successive X1 probes at 1600 us, each with RXPS rearmed before sending,
the GAT562 received 5/5 and fell back to continuous receive 5/5. Two
consecutive chip error reads on each exit returned only `0x0020`. The
flag also appeared without a packet, with 6000 us selected and with
SPI reduced from 8 MHz to 2 MHz. These observations isolate the firmware
decision that caused the lockout. They do not establish the electrical
reason for the chip flag.

The full build at `de6cbbfb8` restores the normal clock and requires a
fresh start test at the selected delay before rearming. A separate
`wake_flags` counter preserves evidence of the original indication.
The test used 915 MHz, BW125, SF7, CR 4/5, RXPS level 8 and a TX setting
of -9 dBm. The X1 stayed on its December 27 application. The test
checked for an armed receiver before and after each probe.

| Delay in us | X1 direct probes received at GAT562 | GAT562 zero-hop adverts matched at X1 |
| ---: | ---: | ---: |
| 1600 | 10/10 | 1/1 |
| 2400 | 5/5 | 1/1 |
| 6000 | 5/5 | 1/1 |
| 1600 restored | 2/2 | 1/1 |

The direct checks used packet counter deltas. The X1 matched the GAT562
public key on each advert. With repeating enabled for a separate check,
the X1 saw the expected one-hop return for 2/2 REQ and 2/2 PATH probes.
At the end of forwarding the GAT562 reported `wake_flags=39`, `faults=0`,
`check=ok`, `effective=armed`, `err=0` and `fail=0`. The flag count also
includes exits for settings changes and transmissions. This short bench
test did not measure current draw or weak-signal sensitivity.

After returning to the saved hopping plan, the GAT562, X1 and T096
locked and recorded 6/6 expected receptions from three transmissions.
The GAT562 reported continuous RX with `hold=radio2` and zero faults.
Continuous receive is expected while hopping.
