<!-- meshcore-hosted-doc-link:start -->
<p class="meshcore-hosted-doc-link"><a href="https://mikecarper.github.io/MeshCore/fhss_planner/">View this page on MeshCore Docs</a>.</p>
<!-- meshcore-hosted-doc-link:end -->

# FHSS channel planner

Paste a `set fhss` command or the plan from `get fhss`. Explore a full cycle
without connecting a radio. Calculations run in your browser.

<div id="fhss-planner">
  <p>Open this page in MeshCore Docs with JavaScript enabled to explore a plan.</p>
</div>

## Reading the plan

- **Channel** numbers run from the lowest frequency to the highest. **Slot**
  numbers follow the shuffled transmission order. Both start at zero.
- **Spacing** is the distance between adjacent frequency centers. **Gap**
  subtracts the signal bandwidth from the spacing. Negative gaps show overlap.
- **Start** is the time from the beginning of a cycle. Each slot lasts
  400 ms. The sync slot is reserved for timing traffic.

Choose a row or a point on the chart to inspect a hop. The chart shows the
configured schedule. A scanning radio can visit other frequencies between hops.
Check [radio support and configuration](fhss.md#pick-a-plan) before applying
a command. A plan alone cannot tell you which frequencies your hardware supports.

## Estimating packet size

Try `set fhss 50,122525,902,928,125,7,5`, then append `,48` for a longer
preamble. With one transmission per frequency and no other airtime used,
the estimated limit changes from **239 to 229 bytes**. The limit counts
the entire transmitted packet. Each relay's path bytes also take airtime.

The US 902-928 MHz check counts every configured frequency, including sync.
It estimates airtime using the plan's SF, bandwidth, coding rate and preamble
with an explicit LoRa header and CRC. Use the measured 20 dB bandwidth for
the regulatory thresholds. This screens selected requirements of
[47 CFR Sec. 15.247](https://www.ecfr.gov/current/title-47/chapter-I/subchapter-A/part-15/subpart-C/section-15.247).
It cannot certify a radio or evaluate actual traffic distribution.
