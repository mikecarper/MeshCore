<!-- meshcore-hosted-doc-link:start -->
<p class="meshcore-hosted-doc-link"><a href="https://mikecarper.github.io/MeshCore/test-results/ble_bridge_two_way_2026-12-23/">View this page on MeshCore Docs</a>.</p>
<!-- meshcore-hosted-doc-link:end -->

# Two-way BLE bridge between MeshCore networks

On 23 December 2026, the Mercerwood Pi rig forwarded **6 of 6 flood adverts in each direction**. Each destination monitor heard one copy per advert. With both BLE bridges off, neither control advert crossed networks.

## Hardware and settings

| Side | Flood source | BLE repeater | Independent monitor | LoRa configuration |
| --- | --- | --- | --- | --- |
| A | GAT562 30S | RAK3401 | WisMesh Tag | 907.500 MHz, 62.5 kHz, SF7 |
| B | SenseCAP Indicator | Heltec V4.2 | MeshTracker X1 | 909.500 MHz, 250 kHz, SF7 then SF8 |

Both networks used CR 4/5, a preamble of 128 and a transmit setting of −9 dBm on the sources and repeaters. The first two configurations used the USA and MediaMesh bandwidths and spreading factors on separate bench frequencies. The final configuration also changed side B to SF8. Live community channels were excluded.

The bridge applications were built from MeshCore `487d61ad1` with local changes on `keymindCascade`. Both repeaters used `radio.mode both`, `repeat on`, `bridge.source rx`, `bridge.ingress radio`, a 100 ms bridge delay and a common BLE group secret. The sources and independent monitors had repeating off.

## Results

| BLE setting | LoRa SF on A / B | A to B | B to A |
| --- | --- | --- | --- |
| Off, negative control | 7 / 7 | 0 of 1 | 0 of 1 |
| 1M | 7 / 7 | 3 of 3 | 3 of 3 |
| Coded | 7 / 7 | 1 of 1 | 1 of 1 |
| Coded | 7 / 8 | 2 of 2 | 2 of 2 |

For each enabled trial, the input repeater received one flood and submitted it over BLE. The other repeater queued one copy and transmitted one flood. The destination monitor and the opposite source each recorded one flood reception. There were no BLE returns, duplicate bridge submissions, authentication errors, invalid frames or local bridge drops. Each input repeater also repeated the flood on its own network, so both sides used LoRa airtime.

The Pi issued one `advert` at a time. The results use differences in flood counters between consecutive pre-send snapshots, with a separate final snapshot before changing spreading factor and another at the end. This includes a return transmission that arrived after the initial 4.2-second reading. Direct packets from unrelated device activity were excluded. These are counter observations on a quiet bench, without payload capture. Private-channel messaging, direct routing, simultaneous loads and field range were outside this test.

The WisMesh Tag reported discarding six older offline messages when entering temporary radio mode. Devices that share queue memory with OTA can discard messages during this step. Sync unread messages before using `tempradio` on such devices.

[Trial counters and image hashes](ble_bridge_two_way_2026-12-23.json)
