<!-- meshcore-hosted-doc-link:start -->
<p class="meshcore-hosted-doc-link"><a href="https://mikecarper.github.io/MeshCore/fhss_planner/">View this page on MeshCore Docs</a>.</p>
<!-- meshcore-hosted-doc-link:end -->

# FHSS channel planner

Paste a `set fhss` command or the plan from `get fhss`. Explore a full cycle
without connecting a radio. Calculations run in your browser.
The planner starts with 125 kHz data and USA sync locked to 910.525 MHz.
Only power meters and 33 cm repeater inputs and outputs are excluded by
default. The 87 meter centers and 152 repeater centers give 239 reservations.
Select **Clear all** for an empty list. The starting plan and the fitted
command can differ. Use **Copy command** for the fitted result.
Open **Read this command** under the result to see each field explained.
The command wraps on narrow screens and copies as a single line.
Use **Data SF** and **Sync SF** to change each spreading factor independently.
For stock USA chats, keep sync at 910.525 MHz, 62.5 kHz, SF7 and CR 4/5.
The data hops can use SF8 at 250 kHz or, on compatible radios such as
the SX1262, SF5 or SF6 at 125 kHz.

Choose **US 50 hops + sync (125/500)** for the
[US test plan and FCC measurement guide](fhss_us_50.md).

<div id="fhss-planner">
  <p>Open this page in MeshCore Docs with JavaScript enabled to explore a plan.</p>
</div>

## Power meter examples

Choose a sync setting, data bandwidth and hop count, then select **Load example**.
Each example replaces the current reservations and locks one sync slot.
The defaults model 25 kHz signals centered every 300 kHz above and below
911 MHz. There are 87 centers in 902-928 MHz, including 911 MHz itself.
Change **Center**, **Spacing** or **Half-width** to model other meters.
Half-width is the distance from the center to either edge of a signal.

The 500 kHz sync example explicitly removes only the 910.100 MHz meter
center. If there really is a meter there, uncheck **Omit**. The planner
will report a conflict. Both examples skip the grid position inside
[MediaMesh](radio_profiles.md#mediamesh-presets) at 911.150 MHz and
reserve both sides of the 33 cm repeater pairs.

| Data hops | Data width | USA sync slot | 910.100 MHz sync slot | Minimum clearance with USA / wide sync |
| ---: | ---: | ---: | ---: | ---: |
| 50 | 62.5 kHz | 22 | 31 | 81.25 / 37.5 kHz |
| 50 | 125 kHz | 22 | 31 | 50 / 37.5 kHz |
| 50 | 250 kHz | 22 | 31 | 12.5 / 12.5 kHz |
| 25\* | 250 kHz | 23 | 17 | 12.5 / 12.5 kHz |

\* **US power limits.** The 250 kHz / 25-hop example is limited to
**250 mW** peak conducted power and requires a measured 20 dB bandwidth
of at least 250 kHz. With 50 data hops, **both 250 kHz and 125 kHz**
allow up to **1 W**. Sync does not count toward the 50. Antenna gain
and equipment authorization can lower the permitted power. See
[47 CFR 15.247(a)(1), (b)(2) and (c)](https://www.ecfr.gov/current/title-47/chapter-I/subchapter-A/part-15/subpart-C/section-15.247).

The clear space between adjacent meter signals is 300 - 25 = 275 kHz.
Centering a 250 kHz hop leaves 12.5 kHz per side. The 250 kHz examples
use that exact gap with SF8 data and SF7 sync. The others request 25 kHz.
These are nominal distances
to reserved signals. All participating radios need the
[grid options](fhss.md#grid-options) for these examples.

## Frequencies to avoid

Select any of the North American presets from the
[MeshCore preset JSON](https://api.meshcore.nz/api/v1/config). The planner
includes a local copy of the center and bandwidth for each.

| Preset | Center (MHz) | Width (kHz) |
| --- | ---: | ---: |
| USA / Canada | 910.525 | 62.5 |
| Southern California | 927.875 | 62.5 |
| Costa Rica | 910.525 | 125 |

The **MeshCore** checkboxes also include both US MediaMesh widths.
**Meshtastic US** uses the ten public channel defaults in this firmware's
[Meshtext support](radio_profiles.md#meshtext-channel-chat). Other slots
or custom names can change their frequencies.

**33 cm ham repeaters** offers individual checkboxes for 76 inputs and
76 outputs at 12.5 kHz spacing, paired 25 MHz apart. The choices follow
the repeater segments of the [ARRL band plan](https://www.arrl.org/band-plan).
They model possible repeater channels, without asserting local activity.
There are no additional simplex or weak-signal exclusions. Check local
coordination and adjust the list for your area.

To add local signals, paste a list such as `910.525, 911.1/12.5, 912.4/6.25`
and choose **Add to list**. Each entry uses the default width unless you
give a width after the slash. You can paste 60 centers at once. To give
each center its own width from a spreadsheet, select **Paste two columns**
and paste rows like these, without a header.

```text
910.525,62.5
911.100,12.5
912.400,6.25
```

The planner checks every data and sync channel against every reservation.
**Extra gap per side** defaults to 25 kHz. It measures clearance between
nominal signal edges. For example, a 125 kHz hop needs at least 118.75 kHz
of center separation from a 62.5 kHz signal with that gap. Red bands on the
chart show the signals inside the resulting range. Each reservation lists
its nearest channel and edge clearance.

**Find skipped positions** lets the search omit up to eight internal
positions on a uniform grid. The extra positions do not reduce the number
of active hops. For example, select **MediaMesh** with the startup settings
to skip position 18. Add 913.225 MHz at 20 kHz width to skip positions 18
and 25. Both results still have 50 data hops and one sync slot. Deselect
this option to keep the starting plan's skip list.

The search runs automatically. It first tries to keep the sync frequency.
Select **Lock sync** to require that exact frequency. If you want to use
910.525 MHz for [USA sync chats](fhss.md#companion-chats-on-the-sync-frequency),
start with the USA chat plan, lock sync and leave 910.525 MHz off the avoid list.

The planner keeps the hop count, slot order, sync channel, bandwidths, both SFs,
coding rate and data preamble. Sync always uses 32 chirps. Automatic
data preambles last at least 8.192 ms with a minimum of 32 chirps,
rounded up in groups of eight. For example, 250 kHz SF5 uses 64, while
500 kHz SF5 uses 128. Append `,32` to keep a previous 32-chirp data plan.
See [data and sync preambles](fhss.md#data-and-sync-preambles).

The quick pass tries evenly spaced plans inside
the starting band, then up to 4096 spacing seeds on the original band and grids with skips.
If that misses, the planner keeps searching new combinations of band edges
and spacing seeds without a timer. **Stop search** pauses it and **Resume
search** continues from the same place. Editing the starting plan, gap,
sync lock or reservations discards the old search. Copy and CSV export stay
disabled until a plan fits.

A physical fit warning means the locked sync intersects a reservation or
there is insufficient room even if the channels could be placed freely
in order. A long search alone cannot establish that a fit is impossible.

Use **Copy command** for every participating radio. The chart, checks and
CSV use that same command. The radio receives only the resulting plan.
Verify actual occupied bandwidth and frequency error separately.

## Save and share

Open **Save, load or share settings**. Give a configuration a name and
select **Save in browser**. Saving to the same name updates it. **Load**
restores it on the same device. Use **Export JSON** and **Import JSON**
to move a configuration between devices or **Copy link** on the hosted
planner. Anyone with the link can read the settings and frequency list.

These options preserve the starting command, network ID, preset selections,
meter pattern and exceptions, custom frequencies and widths, gap, sync
lock and skip setting. Loading runs the search again. Save the radio
command separately if you want the exact result without another search.
A regular page reload opens the defaults unless the URL has a shared plan.

## Reading the plan

- **Channel** numbers run from the lowest frequency to the highest. **Slot**
  numbers follow the shuffled transmission order. Both start at zero.
- **Spacing** is the distance between adjacent frequency centers. **Gap**
  subtracts half the sum of both signal bandwidths from the spacing.
  Negative gaps show overlap.
- **Start** is the time from the beginning of a cycle. Each slot lasts
  400 ms. The sync frequency carries timing exchanges and optional
  Companion `r2-` chats.

The chart, table and CSV start in **Frequency order**. Switch to **Hop
order** above the chart to follow the slot sequence.

Choose a row or a point on the chart to inspect a hop. The chart shows the
configured schedule. A scanning radio can visit other frequencies between hops.
Check [radio support and configuration](fhss.md#pick-a-plan) before applying
a command. A plan alone cannot tell you which frequencies your hardware supports.

## Estimating packet size

Try `set fhss 51,122525,0,25,0,904.925,925.325,125/500,7,5`, then append `,48` for a longer
preamble. With one transmission per frequency and no other airtime used,
the estimated 400 ms screening limit changes from **239 to 229 bytes**. The limit counts
the entire transmitted packet. Include five bytes for the hopping header on
routed packets of up to 250 bytes. Each relay's path bytes also take airtime.

The slot estimate assumes equal tagged frames, an opening at 10 ms,
5 ms between transmissions and 16 ms for retuning. At the original
settings, up to three 37-byte frames fit. Channel checks can reduce that
number. By default a packet over 400 ms can go alone and span multiple
slots. The planner flags it as over budget for the US check.

Select **Strict 400 ms data limit** to preview `set fhss.strict on`.
Apply that separate command on each transmitter. **Copy command** copies
only the frequency plan. The checkbox is saved with your planner settings.
For packets over 400 ms, strict mode tries a fresh slot with an unused
airtime allowance and the longest preamble from 8 to 32 symbols that
fits. It never shortens packets to fill the remainder of a burst. If 8
symbols still take too long, the planner shows that the packet is blocked.
For example, at 125 kHz, SF7 and CR 4/5, 255 bytes take 399.616 ms with
8 symbols. The next longer preamble takes 400.640 ms. See
[strict data airtime](fhss.md#slot-timing-and-transmission) for examples.

The US 902-928 MHz check counts only data hops. A 50-frequency plan with
one reserved sync frequency has 49 data hops. Check the fixed sync mode
separately. The planner estimates airtime using the applicable bandwidth, SF, coding rate and preamble
with an explicit LoRa header and CRC. Use the measured 20 dB bandwidth for
the regulatory thresholds. This screens selected requirements of
[47 CFR Sec. 15.247](https://www.ecfr.gov/current/title-47/chapter-I/subchapter-A/part-15/subpart-C/section-15.247).
It cannot certify a radio or evaluate actual traffic distribution.

## Jumbo packet airtime

At **125 kHz, SF7, CR 4/5**, strict mode keeps the full 32-chirp preamble
through 239 on-air bytes. Larger packets go alone in a fresh data slot.
The preamble shortens in steps because LoRa encodes the payload in blocks.

| On-air bytes | Normal airtime | Strict preamble | Strict airtime |
| ---: | ---: | ---: | ---: |
| 237-239 | 398.592 ms | 32 chirps | 398.592 ms |
| 240-243 | 403.712 ms | 28 chirps | 399.616 ms |
| 244-246 | 408.832 ms | 23 chirps | 399.616 ms |
| 247-250 | 413.952 ms | 18 chirps | 399.616 ms |
| 251-253 | 419.072 ms | 13 chirps | 399.616 ms |
| 254-255 | 424.192 ms | 8 chirps | 399.616 ms |

These estimates count the entire packet, including headers and path bytes.
The radio restores the configured preamble after transmission.

## Maximum packet sizes in strict mode

At **CR 4/5**, these are the largest on-air packets that fit within 400 ms
on an unused data frequency. Strict mode can shorten the preamble to
8 chirps. A 255-byte limit means the full radio packet fits.

| Bandwidth | SF | Maximum on-air bytes |
| ---: | ---: | ---: |
| 62.5 kHz | 5 | 255 |
| 62.5 kHz | 6 | 217 |
| 62.5 kHz | 7 | 120 |
| 125 kHz | 7 | 255 |
| 125 kHz | 8 | 138 |
| 250 kHz | 7 | 255 |
| 250 kHz | 8 | 255 |

SF5 and SF6 require compatible radios such as the SX1262. Use SF7 or
higher for SX1276 nodes.
