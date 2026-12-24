<!-- meshcore-hosted-doc-link:start -->
<p class="meshcore-hosted-doc-link"><a href="https://mikecarper.github.io/MeshCore/ble_bridge_setup/">View this page on MeshCore Docs</a>.</p>
<!-- meshcore-hosted-doc-link:end -->

# BLE bridge for MeshCore repeaters

Use two nearby repeaters to link different LoRa networks, or feed one transmitter from several receivers. Bluetooth Low Energy (BLE) carries the packets between boards without pairing, a cable or WiFi.

- [Bridge two networks in both directions](#two-way-bridge-between-different-lora-presets)
- [Use multiple receivers on one network](#two-or-more-listeners-feeding-one-transmitter)
- [Check the link](#start-and-check)

## Choose firmware

Use these PlatformIO repeater targets with `WITH_BLE_BRIDGE`.

| Hardware | Target |
| --- | --- |
| Heltec V4 (ESP32-S3) | `heltec_v4_repeater` |
| RAK3401 | `RAK_3401_repeater` |
| RAK4631 | `RAK_4631_repeater` |
| Heltec T096 | `Heltec_t096_repeater` |
| Heltec T114 | `Heltec_t114_repeater_bridge_rs232` |
| XIAO nRF52 | `Xiao_nrf52_repeater` |

On the RAK3401, RAK4631 and T096, build the listed target directly with PlatformIO, for example `pio run -e RAK_3401_repeater`. The release builder can map the same name to a LoRa OTA profile. Those profiles reserve 64 KiB of RAM for the update and omit the BLE bridge. Bluetooth DFU remains available.

On the T114, use the serial bridge target listed above with BLE support. Run `set bridge.enabled off` if its UART is unused. The standard T114 image reserves RAM for LoRa OTA and does not include BLE bridging.

The bridge uses BLE 5 extended advertising on the application side. The nRF52840 bridge and the in-app Bluetooth DFU service share one S140 advertising set and one event task. The bridge pauses while DFU uses the radio. No bootloader update or phone connection is required. Classic ESP32 boards lack the required extended advertising support. Scanning keeps the repeater awake and increases power draw.

## Set up the group

The bridge starts disabled. Each board broadcasts to everyone in BLE range who shares its secret and PHY. Use a different secret for each independent group. Each sender must be in direct BLE range of its intended receivers. Use each board's physical USB console. Run `get bridge.type` to check for `ble`. If it is missing, install a build with `WITH_BLE_BRIDGE` before continuing. If the 2.4 GHz master switch is off, run `set 2.4ghz on` and wait for `get 2.4ghz` to finish applying the change.

Replace the placeholder with the **same random secret** on every board. Use 16–64 characters, for example 32 random hex digits. Only the USB console can set the secret. The settings file contains the derived key and should be treated as secret.

```text
set blebridge.enabled off
set blebridge.secret <shared-random-secret>
set blebridge.phy 1m
set bridge.source rx
```

`bridge.source rx` exports received packets before the local repeat decision. Use `tx` to export packets sent over LoRa instead. Source, delay and ingress are shared with other bridge transports on the same board.

## Two-way bridge between different LoRa presets

```text
Network A  <-- LoRa -->  RAK3401  <-- BLE -->  Heltec V4.2  <-- LoRa -->  Network B
```

Tune each repeater to its own network. Check `get radio` and `get radio.preamble` against a working node on that side. The two sides can have different frequencies, bandwidths and spreading factors.

| Tested example | Network A | Network B |
| --- | --- | --- |
| Board | RAK3401 | Heltec V4.2 |
| LoRa preset | 907.500 MHz, 62.5 kHz, SF7 | 909.500 MHz, 250 kHz, SF7 or SF8 |
| Coding rate and preamble | 4/5, 128 symbols | 4/5, 128 symbols |

These were bench frequencies. Use your local network presets. After [setting up the group](#set-up-the-group), run the following on **both** repeaters.

```text
set radio.mode both
set repeat on
set bridge.source rx
set bridge.ingress radio
set bridge.delay 100
set blebridge.enabled on
```

Each repeater can retransmit locally as well as forward to the other network. Both sides use airtime. MeshCore filters, region rules and forwarding limits still apply. The bridge preserves the packet contents. For encrypted channel messages, the endpoints still need matching channel keys. The BLE secret is separate.

The destination monitors received all six flood adverts in each direction, one copy per advert. [See the two-way test](test-results/ble_bridge_two_way_2026-12-23.md)

## Two or more listeners feeding one transmitter

[See the 13-radio Mercerwood bench results](test-results/ble_bridge_mercerwood_2026-12-23.md)

```text
LoRa RX A  ── BLE ──┐
                    ├── LoRa TX
LoRa RX B  ── BLE ──┘
```

Set the listeners to the same LoRa preset and place their antennas where reception differs. A packet decoded by **either** listener can reach the transmitter. The transmitter suppresses duplicate ordinary packets. It does not combine RF samples or select the strongest signal. Separate the transmitting antenna from the receiving antennas to reduce local interference.

On **each listener**, run

```text
set radio.mode rx
set repeat off
set bridge.ingress off
```

On the **transmitter**, run

```text
set radio.mode tx
set repeat on
set bridge.ingress radio
set bridge.delay 100
```

The transmitter must have the correct LoRa preset and allow the traffic under its repeat and region rules. TX-only mode performs a clear-channel check. Use `radio.mode both` if it should also listen. RX-only boards cannot reply over LoRa. TX-only boards cannot receive LoRa commands. Keep USB access while configuring.

## Start and check

Enable BLE on every board and check the reported state.

```text
set blebridge.enabled on
get blebridge.status
```

1. Look for `running`, `key=set` and the same `phy` on both boards. To use coded PHY, run `set blebridge.phy longrange` on all boards.
2. Run `blebridge.test` on board A. On board B, `get blebridge.stats` should show one more `tests` reception. Reverse the test. This checks Bluetooth only.
3. For a two-way bridge, send one eligible flood advert from a **separate** node on network A. On B's repeater, check that `rx` and `queued` each increase once. Check `stats-packets` for a new `flood_tx` and verify one reception on a separate node on B. Repeat from B to A.
4. For two listeners, send one packet that both can hear. When both copies arrive, the transmitter should record two more `rx`, one more `queued` and one more `dup`.

| Observation | What to check |
| --- | --- |
| No probes received | Check the PHY, the 2.4 GHz switch and range. A rising `authfail` count suggests a secret mismatch. |
| BLE receives packets but LoRa stays quiet | Check `get repeat`, `get radio.mode`, `get bridge.ingress`, region rules and filters. For repeated advert tests, check `get flood.advert` for a sender limit. |
| Unexpected counts | `tx` counts submissions without acknowledgment. `drops` counts local queue or radio failures. `peers5m` counts up to 12 recent sender sessions. Reboots create new sessions. |

## Limits and shutdown

Broadcasts authenticate the original MeshCore bytes with a truncated HMAC-SHA256 tag. The bridge adds no encryption. Duplicate sequence tracking is in RAM and expires on session eviction or reboot. Each fragment is advertised three times. Packets over 192 bytes require both fragments within two seconds. The receiver buffers three simultaneous partial packets. Interference or busy groups can cause loss.

The bridge pauses during a board OTA update and resumes when the updater stops. To disable it, use `set blebridge.enabled off`. This leaves the saved LoRa direction unchanged. Restore the previous radio mode, repeat setting and bridge settings on each board.
