<!-- meshcore-hosted-doc-link:start -->
<p class="meshcore-hosted-doc-link"><a href="https://mikecarper.github.io/MeshCore/test-results/fhss_fast_preambles_2027-01-02/">View this page on MeshCore Docs</a>.</p>
<!-- meshcore-hosted-doc-link:end -->

# FHSS fast data preambles on the T096 and X1

On January 2, 2027 we tested a Heltec T096 (SX1262) and MeshTracker
X1 (LR2021) at Mercerwood. Both Full Companions used `dual6c` based
on `dce76f1b9`. The X1 led the network. The T096 requested timing on
the fixed channel and locked to the X1. Repeating was off, TX power
was -9 dBm and strict data timing was on.

## Bench setup

We isolated the test from the live mesh using 12 data hops and one
fixed sync channel. This small plan is for bench testing only.

```text
set fhss 13,122525,0,8,0,902.275,908.775,250/62.5,5/7,5
```

Sync was 906.525 MHz, channel 8 in slot 6, with USA modulation
(62.5 kHz, SF7, CR 4/5). Data used 250 kHz, SF5 and CR 4/5. Automatic
data TX selected 64 chirps. The two manual comparisons used the same
plan with a trailing `,32` or `,96`. Both radios used matching plan tags.

The firmware and planner use 32 chirps on sync in all three cases.
Native tests checked the programmed preambles on transitions from
sync to a data channel and back. The over-the-air test verified lock,
data slot use and unique zero-hop packet delivery. We did not count
transmitted chirps with a spectrum analyzer.

## Results

An initial run with the automatic setting delivered 14/14 packets from
the X1 to the T096 and 13/14 in the other direction. Both transmitters
used all 12 data slots. We kept this run separate from the comparison.

We then sent 24 packets each way per setting, twice. The first pass
used 32, 96 and 64 chirps in that order. The second used 96, 32 and 64.

| Data chirps | Preamble time | Plan tag | X1 to T096 | T096 to X1 | Total |
| ---: | ---: | --- | ---: | ---: | ---: |
| 32 | 4.096 ms | `F5B82307` | 48/48 | 45/48 | 93/96 |
| 64 (auto) | 8.192 ms | `B89AD02D` | 48/48 | 46/48 | 94/96 |
| 96 | 12.288 ms | `3846008D` | 48/48 | 46/48 | 94/96 |

No data TX started in the sync slot. The reported plan tags agreed
with the planner. Neither radio reported a tuning failure or loss of
lock during the six batches. All seven missed packets were in the
T096-to-X1 direction. These measurements do not isolate the cause.

Automatic selection stays at 64 chirps for 250 kHz SF5. It tied 96
in this small sample while using 4.096 ms less airtime. The one-packet
difference from 32 is too small to establish a reliability improvement.
The test did not measure weak-signal performance or interference tolerance.

The subsequent size optimization computes the same 4.6-symbol data
acquisition dwell in integer hertz. At the tested modem setting both
versions give 589 us before the scanner's millisecond rounding. We
checked the optimized build in native tests and compiled it for the
T096, X1, W12 and Wio-E5 Mini repeater.

See [data and sync preambles](../fhss.md#data-and-sync-preambles)
for the automatic calculation, manual values and saved-plan behavior.
