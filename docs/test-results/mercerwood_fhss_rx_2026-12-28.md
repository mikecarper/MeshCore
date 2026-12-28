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
  during the investigation. The cause remains open.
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
