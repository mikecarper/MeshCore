<!-- meshcore-hosted-doc-link:start -->
<p class="meshcore-hosted-doc-link"><a href="https://mikecarper.github.io/MeshCore/test-results/ble_bridge_mercerwood_2026-12-23/">View this page on MeshCore Docs</a>.</p>
<!-- meshcore-hosted-doc-link:end -->

# Two LoRa receivers feeding one BLE bridge transmitter

Mercerwood Pi, 23 December 2026. Either nRF52840 receiver could carry traffic to the Heltec V4.2 on its own. When both heard a flood advert, the V4.2 transmitted at most one copy. The Heltec V3 heard **13 of 13 eligible floods** on a separate output channel.

## Test setup

| Role | Boards |
| --- | --- |
| LoRa receive only, BLE source | RAK3401 and GAT562 30S Mesh Kit |
| BLE input, LoRa transmit only | Heltec V4.2, ESP32-S3 |
| Output listener | Heltec V3 |
| Flood source | SenseCAP Indicator |
| Zero-hop sources | Heltec T096, WisMesh Tag, MeshTracker X1, MeshPocket, T1000-E, T-Deck, W12 and T-LoRa Pager |

The Pi controlled 13 LoRa radios over USB. Three ran the BLE bridge. The input was 908.5 MHz and the output was 909.5 MHz, both at 500 kHz, SF5, CR 4/5 and preamble 128. The V4.2 used a 100 ms bridge delay. The sources and V4.2 were set to −9 dBm. The two listeners had repeating off. The RAK had bridge ingress off and the GAT kept radio ingress enabled. Neither sent LoRa packets during the trials.

The test used MeshCore `487d61ad1` on `keymindCascade` with local changes. The RAK3401 and V4.2 ran the packaged test applications. The GAT562 used a separate bench build with LoRa OTA omitted and volatile bridge and direction settings. This test does not qualify a standard GAT562 build or the other packaged targets.

## Results

| Check | Observation |
| --- | --- |
| BLE probes | 14/14 expected receptions between the two nRF52 boards and 48/48 with all three boards, covering 1M and coded PHY in both directions |
| Flood output | 6 on coded PHY and 7 on 1M, each heard once by the V3 |
| Only one path available | Passed with each listener’s BLE bridge disabled separately on coded PHY. Passed again on 1M with each LoRa listener moved to 915.5 MHz in turn. |
| Both paths disabled | Both listeners heard the flood. The V4.2 received no copy and the V3 heard nothing. |
| Zero-hop traffic | All eight companions reached the V4.2 queue once each. None was retransmitted. |
| Redundant copies | Across the 24 measured intervals, the listeners submitted 43 BLE copies. The V4.2 received 41, queued 24 packets and discarded 17 duplicates. The bridge reported zero authentication errors, invalid frames or local drops. |

The Indicator sent 16 flood adverts. One was the both-disabled control. Two reached the V4.2 while its normal per-sender flood limit was active. `get flood.advert` confirmed the Indicator at 10/10. Clearing only that test sender's in-memory history allowed the repeat and single-listener checks to continue. No forwarding limits were changed.

The first coded interval also included one direct packet from the Indicator. The V4.2 received three of four BLE copies in that interval and one of two in the MeshPocket interval. Both intervals still delivered every distinct packet. Counts use before-and-after serial counters with one commanded source at a time. The aggregate BLE counters do not identify which duplicate was lost.

This bench test demonstrates alternate reception paths. It does not measure coverage gain, range, saturation, battery life or OTA recovery. Test antenna placement and transmitter isolation at the installation site.

[Per-trial counters and test image checksums](ble_bridge_mercerwood_2026-12-23.json)
