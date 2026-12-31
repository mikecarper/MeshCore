<!-- meshcore-hosted-doc-link:start -->
<p class="meshcore-hosted-doc-link"><a href="https://mikecarper.github.io/MeshCore/fhss_us_50/">View this page on MeshCore Docs</a>.</p>
<!-- meshcore-hosted-doc-link:end -->

# US FHSS guide for 50 data hops and 500 kHz sync

Use **50 data frequencies at 125 kHz** and **one fixed sync frequency at
500 kHz** in the US 902-928 MHz band. The plan leaves a gap between every
pair of nominal signals. All nodes use SF7, CR 4/5 and a default
32-symbol preamble.

**Before transmitting**, verify that your equipment authorization covers
the firmware, antenna, power and both operating modes. The radio may send
timing requests automatically after you apply the plan. Start with the
offline planner and use a conducted or shielded test setup for verification.
The firmware checks channel placement and tracks estimated data airtime.
Turn on the strict data airtime limit on each transmitter. This keeps
ordinary packets at the configured preamble. An oversized packet can use
a shorter preamble in a fresh slot. The radio drops packets that cannot
fit even with 8 symbols, including after relays have added path bytes.
It cannot measure actual occupancy or guarantee equal use by each transmitter. Treat an unverified setup
as a lab configuration. See [47 CFR 15.201](https://www.law.cornell.edu/cfr/text/47/15.201)
and [15.21](https://www.law.cornell.edu/cfr/text/47/15.21).

## 1. Check the plan offline

Open the [FHSS channel planner](fhss_planner.md), select **US 50 hops + sync
(125/500)** and keep **Frequency order**. Select **Clear all** to remove
the default meter and repeater exclusions and reproduce the table below. You can save the calculated
frequencies, bandwidths and slots as CSV.

| Channel numbers | Center frequencies | Bandwidth | Role |
| --- | --- | ---: | --- |
| 0 through 24 | 905.125 to 914.725 MHz | 125 kHz | 25 data hops |
| 25 | 915.125 MHz | 500 kHz | Fixed sync |
| 26 through 50 | 915.525 to 925.125 MHz | 125 kHz | 25 data hops |

The 400 kHz center spacing leaves **275 kHz** between adjacent data
signals. Sync spans 914.875 to 915.375 MHz. The nearest data signals end
at 914.7875 MHz and begin at 915.4625 MHz, leaving **87.5 kHz on each
side**. The outer signal edges are 905.0625 and 925.1875 MHz. These are
nominal edges. Measure actual bandwidth and frequency error at operating
temperature and supply extremes. See [47 CFR 15.215(c)](https://www.law.cornell.edu/cfr/text/47/15.215).

Select **USA / Canada** under **Frequencies to avoid**. The 910.525 MHz
signal at 62.5 kHz fits between the data centers at 910.325 and 910.725 MHz,
with **106.25 kHz** clear on each side. The example also clears the wider
Costa Rica preset and the Southern California preset at the default 25 kHz gap.

If you add local signals and the planner changes the command, use its new
command on every radio. Check the new centers, gaps, sync frequency and
plan tag against the planner. The values below describe the original example.

## 2. Configure every participating radio

Use firmware with mixed-bandwidth FHSS support on each Companion and
repeater. Save the current settings first. Apply the following locally
because a plan change immediately moves the radio off its old network.

```text
set fhss.strict on
get fhss.strict
set fhss 51,122525,0,25,0,904.925,925.325,125/500,7,5
get fhss
get fhss.sync
```

- `51` includes the reserved sync frequency. With `50` there would be
  only 49 data hops.
- `122525,0,25,0` selects the order seed, even spacing, sync channel 25
  and overlap disabled. The two band edges define 51 equal bins.
- `125/500` gives the data and sync bandwidths in kHz, in that order.
  A single `500` sets every channel to 500 kHz.

Check for `> on` in `get fhss.strict`, `125.000/500.000` in `get fhss`
and these fields in `get fhss.sync`. A 255-byte frame at 8 symbols has
only 0.384 ms of estimated margin. Verify its actual on-air duration.

```text
hz=915125000 cycle=20400ms channel=25 slot=18 bw=500.000
```

The compact Mini repeater shows bandwidth only in `get fhss`.
The planner should show tag `319D237A`. Channel 25 has the same frequency
throughout the cycle. Slot 18 is its position in the shuffled order.
Leave the radios in automatic mode. Check for a peer reaching `locked`
and test short messages in both directions. The default scan takes up to
60 seconds before a request, and a reply can take another cycle. Repeat
the readback after reboot. To restore saved fixed settings, run `set fhss off`
locally on each radio.

**Keep sync for timing during this test.** Use ordinary chats such as
`Public` or `#hamradio` for data. Leave `#r2-` chats unused. They send
on 915.125 MHz at 500 kHz in this plan. The [fixed USA chat example](fhss.md#companion-chats-on-the-sync-frequency)
uses a different frequency and bandwidth.

## 3. Verify the data hops

Use the narrow-channel FHSS criteria in [47 CFR 15.247(a)(1) and (g)](https://www.ecfr.gov/current/title-47/chapter-I/subchapter-A/part-15/subpart-C/section-15.247)
as the acceptance checks for this design. Capture RF activity from **each
transmitter separately**, including repeaters. A complete schedule in the
planner does not establish which channels actually carried traffic.

1. Measure the data signal's 20 dB bandwidth. For this design require
   less than 250 kHz. Check that the measured center spacing is at least
   the larger of 25 kHz and that bandwidth. Verify positive gaps including
   both sides of sync using measured signal edges.
2. Verify that the receiver follows the same pseudorandom order with
   matching bandwidths. Check for use of all 50 data frequencies and
   equal use on average by each transmitter under sustained load and
   repeated short bursts. Include periodic traffic that could repeatedly
   land on the same slot.
3. For each device and data frequency, sum the RF-on time falling inside
   every sliding 20-second window. Include partial bursts across the edges,
   relays, retries, acknowledgments and background traffic. Require **at
   most 400 ms**. Repeat across loss of lock, restarts and heavy traffic.
   The [firmware scheduler](fhss.md#slot-timing-and-transmission) uses nominal
   bandwidth and estimated durations. Its history resets on reboot.

At these settings a 37-byte frame takes about 106.752 ms. Three can share
a data slot and use 320.256 ms of airtime. Four such frames
on one frequency in 20 seconds total 427.008 ms and fail. A single 240-byte
frame takes about 403.712 ms and also fails this check even though the
firmware can send it alone. Count the complete transmitted
frame, including the five-byte hopping header and all path bytes. Use the planner for estimates and the
measured transmission intervals for acceptance.

## 4. Verify sync and the complete installation

The fixed sync frequency is excluded from the 50 data hops. Have the
responsible party or test lab confirm how the equipment grant covers
the combined operation. For a separate digitally modulated sync mode
under [47 CFR 15.247(a)(2) and (e)](https://www.law.cornell.edu/cfr/text/47/15.247),
verify a measured **6 dB bandwidth of at least 500 kHz** and a conducted
power spectral density no higher than **8 dBm per 3 kHz**. The modem's
`500` setting alone cannot prove either result. Include requests, replies,
pulses and any enabled sync chats. If the equipment is evaluated as a
hybrid, apply the separate tests in paragraph (f).

Check the applicable conducted power, antenna gain, band-edge and
restricted-band emissions, and RF exposure limits under
[15.247(b), (d) and (i)](https://www.ecfr.gov/current/title-47/chapter-I/subchapter-A/part-15/subpart-C/section-15.247).
For 50 qualifying data hops the rule's peak conducted ceiling is 1 W
before antenna adjustments. Reduce the limit by the gain above 6 dBi
and observe any lower equipment limit. Verify sync power separately.

Record the device ID, firmware, antenna, power, readback and RF results.
If any check fails or the operating mode is unverified, keep the network
out of service pending review. Part 15 operation also requires accepting
interference and avoiding harmful interference under
[47 CFR 15.5](https://www.law.cornell.edu/cfr/text/47/15.5).
