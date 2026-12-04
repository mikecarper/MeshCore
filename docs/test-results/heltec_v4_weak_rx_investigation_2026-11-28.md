<!-- meshcore-hosted-doc-link:start -->
<p class="meshcore-hosted-doc-link"><a href="https://mikecarper.github.io/MeshCore/test-results/heltec_v4_weak_rx_investigation_2026-11-28/">View this page on MeshCore Docs</a>.</p>
<!-- meshcore-hosted-doc-link:end -->

# Heltec V4 weak LoRa reception

## Later 200-packet results on four V4.3 boards

In the 2026-11-29 run, the packet-triggered receive hold raised D2 to **168/200** and C9 to **79/200**. Both exceeded their saved stock counts. CF and E8 finished within one packet of stock.

| V4.3 OLED receiver | Saved stock 1.18.0 | Earlier Keymind build | Later packet-triggered hold |
| --- | ---: | ---: | ---: |
| D2 | 155/200 | 126/200 | **168/200** |
| C9 | 17/200 | 0/200 | **79/200** |
| CF | 198/200 | 199/200 | 198/200 |
| E8 | 195/200 | 188/200 | 194/200 |

Stock used commit `81dbae592` (2026-10-15). Both Keymind builds were based on `61f3b79c` (2026-11-28). The later build added the diagnostic hold. The runs used the same board placements and LoRa profile at −9 dBm transmitter power. Stock used SX1262 boost and burst traffic. The hold run used isolated packets with both gains off. [Four-board test details](#four-board-qualification-of-the-packet-triggered-hold)

## What hurts and what helps weak RX

- **Sustained Wi-Fi or ESP-NOW transmission** from the V4 reduced weak-packet reception. Heavy reads from memory-mapped flash also reduced reception with 2.4 GHz off. Restoring flash instruction fetches during the same two-core hold took D2 from 52/60 to 41/60. Idle Wi-Fi and BLE advertising showed little or no repeatable loss in the tested conditions. [2.4 GHz tests](#local-24-ghz-activity) · [Flash crossover](#restore-mapped-flash-instruction-fetches-during-the-hold)
- **RX Quiet helped some receivers.** It defers ESP32 work after the LoRa preamble while the SX1262 keeps receiving. The five-board test image was based on `b595d906` (2026-11-29). In two SF7/62.5 kHz runs, enabling RX Quiet took D2 from 78/200 to 136/200 and from 109/200 to 127/200. E8 also improved in both runs, while C9 stayed at 0/200 in both modes. In the SF8 run, E8 went from 151/200 to 129/200. FEM bypass helped in one V4.3 test. [SF7 first run](v4-five-rxquiet-sf7normal-minus7-400-20261129.json) · [SF7 repeat](v4-five-rxquiet-sf7normal-repeat-minus7-400-20261129.json) · [SF8 run](v4-five-rxquiet-sf8-minus9-400-20261129.json) · [Gain tests](#lora-settings-and-board-differences)
- **The residual loss included SX1262 payload CRC failures** and short groups of corrupted bits with all local 2.4 GHz drivers blocked and zero calls to the instrumented storage-read APIs. Lower SPI speed by itself, OLED state, and gain changes showed no consistent recovery across boards. The electrical coupling path and earliest regression commit remain open. [Payload errors](#the-extra-loss-occurs-during-payload-decoding) · [Board and setting comparisons](#lora-settings-and-board-differences)

## Heltec V4 defaults for Keymind Cascade 1.19.0.1

These are fresh-install defaults for the original Heltec V4 LoRa builds in the 1.19.0.1 candidate. Upgrades retain saved settings.

| Setting | Default and behavior |
| --- | --- |
| `radio.rxquiet` | **On.** On a single channel it checks for a preamble every 8 ms and holds other ESP32 work until receive completion or a 700 ms timeout. Active 2.4 GHz services, OTA, radio tests, and LoRa RX duty cycling suspend RX Quiet. |
| `radio.rxquiet.sleep`, `powersaving`, `radio.rxps` | **On, on, off.** RX Quiet can use ESP32 light sleep while the SX1262 stays in continuous receive. If USB, logging, or another sleep guard keeps the host awake, the quiet hold can still run. To keep the hold awake, use `set radio.rxquiet.sleep off`. |
| LoRa SPI | **2 MHz while RX Quiet is armed.** It returns to the configured `radio.fast.spi` speed when RX Quiet is suspended or off. The original V4 board default is 4 MHz. On original V4 repeaters scanning two Radio2 profiles, the 250 kHz SF7 CR 4/5 profile can use RX Quiet, with 2 MHz SPI across both scan visits. |
| LoRa RX gain | **FEM gain off** (`radio.fem.rxgain`) and **SX1262 boost on** (`radio.rxgain`). The diagnostics below include runs with both gain controls off. |
| Local 2.4 GHz | **Off** until enabled. `wifi.tx auto` uses a +2 dBm Wi-Fi/ESP-NOW cap with a detected display and the board maximum without one. `bluetooth.tx auto` uses +3 dBm on the Companion. |

V4 R8 uses its own firmware. Its Cascade defaults are RX Quiet off and LoRa RX duty cycling on at level 8. On a supported single-channel R8 setup, enabling RX Quiet and turning off RX duty cycling also engages 2 MHz SPI. The light-sleep option applies to the original V4. [RX Quiet controls](../cli_commands.md#esp32-receive-quiet-window-experimental) · [Wi-Fi power behavior](../WiFi.md#wifi-power-behavior)

Use `get radio.rxquiet` to check whether RX Quiet is armed and whether `sleep_holds` is increasing. Use `get radio.fast.spi` to see the effective LoRa SPI clock. Busy-channel performance and the receive contribution of light sleep remain open.

[Heltec V4 RX test workbook](Heltec_V4_RX_Test_Log.xlsx) records the saved stock baseline, experiment comparisons, and timed-window packet counts.

## Bench reference

Most single-channel tests used 906.525 MHz, 62.5 kHz bandwidth, SF7, CR5, and a 32-symbol transmit preamble. The stated LoRa dBm values are transmitter settings. The fixture gives relative packet delivery at a fixed placement. It has no calibrated receiver input level. A separate early series used 904.525 MHz. Counts are valid LoRa packets unless a row specifies another metric.

In the [opening comparison](#later-200-packet-results-on-four-v43-boards), stock ran with SX1262 boost on and FEM gain bypassed. The earlier Keymind build ran with both gains off, 2.4 GHz blocked, OLED active, normal radio polling, and 96 ms application pacing. A preceding 2.4 GHz-off debug image received 0/200 on D2.

## Local 2.4 GHz activity

| Variable | Measured effect | Scope |
| --- | --- | --- |
| Sustained Wi-Fi TX | C9 received 78/80 weak probes with Wi-Fi off, 0/80 with a −2 dBm experimental driver cap, and 4/80 with a −4 dBm cap. Bulk traffic at −12 and −16 dBm still yielded 1/16 and 0/16 weak probes. | Stock-derived LoRa receiver with byte-verified bidirectional TCP. Driver caps describe settings. The passive receiver verified relative Wi-Fi power changes. |
| Idle Wi-Fi or setup hotspot | C9 received 39/40 with Wi-Fi uninitialized, 39/40 with a hotspot beaconing without clients, and 39/40 as an idle station in one stock-derived trial. The sustained TCP arm received 13/40. | Activity level matters. These idle results cover the tested board, network, and link margin. |
| ESP-NOW TX and RX | C9 received 16/16 weak with 2.4 GHz off, 10/16 while sending ESP-NOW, and 16/16 while receiving. The +2 dBm cap also produced 10/16 weak during sending. | Unicast TX confirmed by peer byte and acknowledgment counters. The C9 receive-only result leaves other board and traffic combinations open. |
| BLE advertising and direct test mode | C9 received 32/32 weak probes across two −24 dBm advertising arms. Higher advertising levels through a controller-reported +21 dBm produced no repeatable loss threshold. The final back-to-back direct test mode run delivered 40/40 LoRa packets. | TX was independently verified. Actual direct test mode RF power and connected GATT throughput remain unmeasured. |
| All local 2.4 GHz drivers blocked | C9 still received 0/20 at −7 dBm on the current Keymind audit image and counted nine hardware payload CRC errors. | Blocking Wi-Fi, Bluetooth, and ESP-NOW removes the demonstrated local wireless transmitters from this reproduction. |

## Host, flash, and power

| Variable | Measured effect | Scope |
| --- | --- | --- |
| Flash-mapped data reads | At −7 dBm, instrumented stock received 24/30 on D2 and 18/30 on C9 with the worker off. At about 7,100 mapped data misses/s it received 14/20 and 5/20. At about 56,000/s it received 0/20 on both. RAM-only calls gave 16/20 and 14/20. | Gains off and no local 2.4 GHz starts. Executable and data placement were verified from the linked image and the runtime flash mapping. |
| Instruction fetch rate and cadence | Stock at about 5,600 instruction misses/s received 17/20 on D2 and 10/20 on C9. At about 10,400/s in 8 ms bursts it received 12/20 and 11/20. At about 10,800/s spread in 1 ms bursts it received 17/20 and 7/20. | Similar miss rates yielded different packet counts. C9's three idle brackets varied from 2/10 to 9/10. |
| Explicit filesystem and flash reads | Keymind recorded zero calls to the instrumented `esp_partition_read` and `esp_flash_read` APIs in four idle windows and two active packet windows. Its counters had recorded reads during startup and configuration. | Both C9 packet windows failed during steady operation. Heavy synthetic mapped reads reproduce a symptom under a workload that was absent in those Keymind windows. |
| Main-loop cadence and scheduling yield | In the early open-USB trial, 0 ms yielded 2/8 and 1/8 weak packets across opening and return arms. 1, 4, and 8 ms each gave 8/8. In a later 2.4 GHz-off Keymind crossover, 96 ms pacing improved D2 from 23/36 to 34/36 at −6 and −4 dBm combined. | LoRa stayed in continuous RX. The pacing experiment limits full application passes and preserves IRQ and due-work service. |
| Internal instruction RAM placement | The build with dispatch, USB command service, and radio service moved into RAM measured about 3,900 instruction misses/s on D2 during its final run. On the audit build, enabling 96 ms pacing cut idle instruction misses from about 7,800/s to 5,400/s on both boards. | The final 200-packet run combined RAM placement, pacing, and both gains off. C9's gap persisted. |
| Long pacing and interrupt wake | At 96, 192, and 384 ms D2 received 35/60, 39/60, and 35/60 weak probes. At −9 dBm an IRQ-wake crossover yielded 10/20 versus 11/20 for the regular wait. IRQ wake plus D2's slower flash clock yielded 13/20. | Longer delays and the IRQ wake reduced some host polling without a repeatable stock-level recovery. |
| USB data session | One early build delivered 3/10 with the console open and polled, 2/10 open and idle, 10/10 closed, and 4/10 after reopening. | A repeatable session effect in that build. The open-idle arm also lost packets. An all-power-source fix remains necessary for the wider regression. |
| Actual ESP32 CPU clock | An early 1.18.0.2 crossover with both gains on delivered 18/20 at 80 MHz and 5/20 at 160 MHz. A later 40/80 MHz crossover gave overlapping results. | The early clock result depended on the build and conditions. Larger arithmetic-only loads on either core of stock retained 15–16/16 weak packets, and pinning the radio worker to either core did not recover weak Radio2 reception. |
| ESP32 light sleep with SX1262 kept in continuous RX | On `5b570828` (2026-10-26), D2 received 0/10 awake and 9/10 during verified timed sleep. On `50146c9a` (2026-11-27), it received 4/12 awake and 2/12 asleep. | Sleep changes several host clock and power domains. The October effect repeated within that run. It did not carry over to the later comparison. |
| Flash clock and pad drive | At −9 dBm D2 received 2/20 with its flash clock at 20 MHz and clock-pad drive reduced in the first screen. Earlier stock data-read stress still yielded zero at both 80 and 20 MHz. | Live SPI0 register readback distinguished a genuine memory-clock change from a bootloader header change that left the clock untouched. |
| SX1262 regulator | D2 received 35/60 on DC-DC and 24/60 on LDO in two mirrored arms with 2.4 GHz blocked. | This result favors DC-DC for the tested weak link. It does not identify a supply coupling path. |

## LoRa settings and board differences

| Variable | Measured effect | Scope |
| --- | --- | --- |
| FEM gain | At −4 dBm on 1.18.0.2, the tested V4.3 went from 2/10 with FEM gain on to 10/10 bypassed. In another crossover the FEM raised idle RSSI about 22 dB without a repeatable weak-packet benefit. | A higher noise-floor reading can accompany gain. Both FEM and SX1262 RX boost are off in the current diagnostic candidates. |
| SX1262 boost and interaction with Wi-Fi | C9 received 11–12/12 weak with Wi-Fi off across all four gain combinations. With +2 dBm Wi-Fi TX it received 0/12 weak in every gain combination. | The two gain controls are independent. The saved stock run used SX1262 boost, so it is a separate reference from the gain-off crossover. |
| LoRa SPI frequency, transfers, and GPIO drive | Reducing SCK, MOSI, and NSS drive improved D2 at −7 dBm from 3/20 to 10/20, while C9 stayed 19/20. D2 remained at zero at −9 dBm. Tests of 2 MHz bytewise transfer, 4 MHz buffered transfer, 8 MHz, and shortcut settings did not establish a common weak-RX fix. | The LoRa SPI bus is separate from the ESP32 memory flash bus. The GPIO-drive result was board-specific. |
| Radio2 scan and preamble coverage | Preview 4 received 8/9 on C9 with one profile and 3/9 per scanning slot. Faster switching at 240 MHz and radio workers on either core still missed the weak scanning probes. A filtered V4.2 received 8/8 at +2 dBm in a 4 MHz Radio2 test where the V4.3 received 0/8. | Scan dwell and profile changes are an additional receive condition. The present single-profile loss is observed with Radio2 disabled. The V4.2 result covers that board and placement. |
| LoRa RX duty cycling and device power saving | On one bench, PowerSaving18 received 4/14 weak in continuous mode and 14/14 with Balanced RXPS. The tested Keymind 1.18.0.2 image received 7/14 continuous and 1/14 at RXPS level 8. | RXPS and host sleep are separate controls. Preamble, cadence, and firmware affect the result. The current single-channel work uses continuous RX. |
| Receive rearm, radio setup, and IRQ handling | Adding 4.2 ms to the full receive-stage sequence raised D2 from 5/20 to 8/20 at −9 dBm. Stock additions for IRQ/status checks, AGC retention, fast-retune PRAM, and shorter TCXO startup did not reproduce the full loss. Restoring the corresponding stock radio setup and ROM in Keymind did not close the gap. | The newer PRAM and TCXO changes postdate the original field report. Chip and software counts agreed in the principal weak-RX tests. |
| Noise-floor sampling and periodic AGC | Changing the noise-floor estimator changed reported RSSI without a repeatable sensitivity change. Bypassing instantaneous RSSI sampling did not restore reception at −9 dBm. In an early eight-megahertz preview, periodic AGC off yielded 9/14 weak versus 3/14 with a 28-second interval, and the result depended on the SPI setting and build. | Keep periodic AGC, the gain settings, and the estimator explicit in comparisons. RSSI is separate from valid-packet count. |
| OLED, channel, and placement | With 96 ms pacing and both gains off, D2 got 18/20 with OLED active and 17/20 deinitialized at −9 dBm. Moving source and receiver together from 906.525 to 907.525 MHz improved one Keymind −7 dBm arm from 4/12 at the original center to 6/6 at the new center. Receiver-only offsets of ±12 kHz did not recover the original gap. | Channel changes also change noise and propagation. Compare each receiver with its own saved stock placement. OLED state has not independently explained the loss. |
| Runtime and library variants | Adding the PowerSaving Arduino package to stock yielded 29/32 on D2 at −9/−8 dBm versus 25/32 with native Arduino. Swapping stock RadioLib or a native Arduino package into Keymind left a gap. Released PowerSaving18 in the latest gain-off continuous run got 17/40 on D2, 39/40 on E8, and 0/40 on CF. | Matched library tests cover the specific revisions and application builds. CF also recorded zero RX errors in the latest PowerSaving18 run, so its failure remains undiagnosed. |

## Historical bound

The August checkpoints used the standard OLED repeater target with wireless starts blocked, WebConfig inactive, both gains off, and continuous LoRa RX. They shared the current −7 dBm diagnostic channel and source. The before and after observer-merge images occupied separate app slots and swapped between the receivers before the return arm.

| Keymind source | D2 | C9 |
| --- | ---: | ---: |
| `c2e64da69` (2026-08-14), before the PowerSaving-v16 update and observer merge | 14/20 | 2/20 |
| `f0fe67df3` (2026-08-14), after the PowerSaving-v16 update and before the observer merge | 7/20 | 0/20 |
| `7605b12cc` (2026-08-14), after the observer merge | 11/20 | 1/40 |

D2's opening sample was excluded because the legacy CLI saved the change from 869.618 to 906.525 MHz for the next boot. The later slot switches rebooted onto the saved channel. C9 was already on 906.525 MHz before its opening sample. The C9 loss was already present at `c2e64da69` on August 14. The D2 counts from the earlier PowerSaving comparison justify a closer look, with one pass at the earliest checkpoint and substantial variation on the same link. Neither of those August merges establishes the origin of the full regression.

### July receive power-saving merge

The standard OLED repeater from `527aa16db` (2026-07-11) and its following RX duty-cycle merge `0ede4e206` (2026-07-11) used the same RadioLib `6d8934836` pin (2026-07-11) and diagnostic reads. D2 and CF crossed through both revisions in matched opening and return blocks. Hardware readback confirmed continuous RX, normal SX1262 gain, FEM bypass, and zero device errors. All three local 2.4 GHz drivers stayed off. E8 passively checked transmission and link continuity on stock.

| July pair | D2 at −9 dBm | D2 payload CRC failures at −9 dBm | D2 at −7 dBm | CF at −9 dBm |
| --- | ---: | ---: | ---: | ---: |
| Before `527aa16db` | 17/20 (10, 7) | 2 | 16/20 | 19/20 |
| After `0ede4e206` | 9/20 (4, 5) | 8 | 18/20 | 20/20 |

The application matched the SX1262 valid RX count in each block. E8 received 38/40 at −9 dBm and 40/40 at −7 dBm. The initial comparison linked the merge to weaker D2 reception at −9 dBm. Each revision had a fixed physical app slot in that screen.

The follow-up sent 400 verified probes at −9 dBm. D2 and CF used opposite revisions in each 100-packet block and reversed physical app slots halfway through. Both builds therefore ran in both slots on each receiver.

| D2 binary | Valid packets in app0 | Valid packets in app1 | D2 hardware CRC failures | CF valid packets across both slots |
| --- | ---: | ---: | ---: | ---: |
| Before `527aa16db` | 57/100 | 67/100 | 53 | 199/200 |
| After `0ede4e206` | 60/100 | 43/100 | 66 | 197/200 |

E8 stayed on stock and received 25, 0, 58 and 95 packets in chronological order. Its per-burst SNR and RSSI readings moved during both the outage and recovery. The app0 counts were nearly equal, and all of the aggregate loss came from the app1 comparison across two different link periods. The larger run leaves the July merge unconfirmed as the cause of the ongoing weak-RX problem. Valid SX1262 counts and software counts agreed in every burst, and both radios remained in continuous RX with both gain options off and zero device errors.

### Idle loop and rearm on a single July image

A diagnostic build of `0ede4e206` switched the pre-merge idle loop and receive rearm independently. The changes applied only with RX duty cycling off. D2 stayed in app1 with the same image and radio settings. Each row covers two ten-packet bursts at −9 dBm in mirrored order.

| D2 receive path | D2 valid packets | D2 hardware CRC failures | Stock E8 valid packets |
| --- | ---: | ---: | ---: |
| Post-merge idle loop and rearm | 0/20 | 13 | 19/20 |
| Pre-merge idle loop only | 1/20 | 13 | 19/20 |
| Pre-merge rearm only | 0/20 | 10 | 18/20 |
| Pre-merge idle loop and rearm | 0/20 | 10 | 20/20 |

Both older paths had little effect on valid reception, including when used together. The instrumented control itself performed poorly. Its added code changes the binary layout and introduces mode checks even in the control mode, so this test compares receive paths within that image. The archived July image's stronger result came from a different run.

In a fresh 80-packet comparison, D2 booted both the original post-merge image and the instrumented image in each app slot. The original decoded 1/40 with 23 hardware payload CRC failures. The instrumented default decoded 0/40 with 13 hardware payload CRC failures. Stock E8 decoded 76/80 across the four blocks. The original image also performed poorly in this close-in-time comparison.

### Nearby CF setup hotspot

CF's restored edge-debug image was running a setup hotspot with a 20 dBm driver limit. D2 stayed on the original July post-merge image with its local 2.4 GHz startup blocked and both RX gains off. The test alternated CF's setup hotspot and inactive Wi-Fi driver in balanced ten-packet blocks. CF's ESP-NOW and LoRa repeating stayed off. The driver readback confirmed CF's setting before and after each block.

| Nearby hotspot at −9 dBm | D2 valid packets | D2 hardware CRC failures | Stock E8 valid packets |
| --- | ---: | ---: | ---: |
| On | 0/40 | 19 | 38/40 |
| Wi-Fi driver inactive | 0/40 | 21 | 39/40 |

Turning off CF's hotspot alone provided no reception recovery on D2 at the tested threshold. The SX1262 continued to register payload CRC errors in each condition. This comparison tests the neighboring hotspot with ordinary traffic, while the separate tests above measured sustained 2.4 GHz transmit activity on the LoRa receiver itself.

## Combined firmware validation

Use the 2.4 GHz-off, gains-off, single-channel build as the control for remaining changes. Run D2 and C9 together, alternate one setting per crossover, and capture chip valid packets, payload CRC errors, and firmware receive counts. Keep source power and receiver settings fixed within each crossover. Screen at −9, −8, or −7 dBm. Qualify on all four boards with 200 packets at −9 dBm against the saved stock reference.

Evaluate a combined change with Wi-Fi and ESP-NOW TX isolated and exercised separately. Keep the radio continuous during the single-channel comparison. Check Radio2 independently with both primary and secondary results and preserve per-board outcomes. A build tested for release should use its actual boot defaults and record the effect of existing saved settings.

### Lower LoRa SPI drive and receive-aware host scheduling

The Full OLED candidate `d23d96cd` (2026-11-28) retained both gains off, blocked local 2.4 GHz driver starts, and kept LoRa in continuous RX. The test added lower SCK, MOSI, and NSS drive and deferred host work during packet reception. RX completion and critical work bypassed that deferral. At −7 dBm, D2 received 1/20 in reference mode and 3/20 with both changes. C9 received 0/20 in both. The follow-up used −5 dBm and E8 as an unmodified stock witness.

| Setting at −5 dBm | D2 | C9 | E8 stock witness |
| --- | ---: | ---: | ---: |
| Reference with 96 ms pacing and RAM placement | 9/20 | 0/20 | 20/20 |
| Lower LoRa SPI drive | 14/20 | 1/20 | 20/20 |
| Lower drive and receive-aware host deferral | 17/20 | 0/20 | 20/20 |
| Combined mode with 20 MHz memory flash clock and weaker flash clock pad | 11/20 | 3/20 | 20/20 |

Both passes improved on D2 with the first two changes combined. The slower memory bus yielded some decodes on C9 and reduced the D2 result. Each hardware receive count matched the corresponding application count. This build fell short of the final −9 dBm comparison on C9.

### Valid LoRa header deferral and slower memory flash

The `35cbd4dd` build (2026-11-28) leaves LoRa SPI pad drive at its original level during boot. After startup it applies the lower drive and defers noncritical host work after a valid header and before RX completion. The −5 dBm crossover tested this with and without slowing the memory bus and with the OLED active or deinitialized.

| Setting at −5 dBm | D2 | C9 | E8 stock witness |
| --- | ---: | ---: | ---: |
| Reference with 96 ms pacing and RAM placement | 15/20 (5, 10) | 7/20 (0, 7) | 18/20 |
| Lower LoRa SPI drive and valid-header deferral | 16/20 (8, 8) | 4/20 (1, 3) | 20/20 |
| Combined mode with 20 MHz memory flash clock and weaker flash clock pad | 19/20 (10, 9) | 11/20 (3, 8) | 20/20 |
| Combined mode with slower memory flash and OLED deinitialized | 18/20 (9, 9) | 11/20 (6, 5) | 20/20 |

C9 and D2 improved in the return reference arm at the same transmitter setting. E8 missed two packets in the opening reference arm and decoded the remaining 70 probes. The screen supports testing the slower-memory combination on the weak link. It cannot establish a separate OLED or header-deferral benefit.

The 200-packet qualification ran the OLED-active slower-memory mode on all four boards at −9 dBm. Both receive gains were off and local 2.4 GHz starts were blocked throughout. Hardware valid-packet counters matched the application on every burst. The first attempt stopped before transmitting when a bench assertion found the crossover's reference setting on D2 and C9. The completed run began with fresh boots of the same binary on all four boards.

| Receiver | Saved stock | Earlier Keymind `61f3b79c` | Combined `35cbd4dd` | Combined payload CRC errors |
| --- | ---: | ---: | ---: | ---: |
| D2 | 155/200 | 126/200 | 24/200 | 60 |
| C9 | 17/200 | 0/200 | 0/200 | 50 |
| CF | 198/200 | 199/200 | 197/200 | 3 |
| E8 | 195/200 | 188/200 | 188/200 | 7 |

D2 decoded none of the first 170 probes and 24 of the last 30 without a settings change. C9 decoded zero in all 20 bursts. The −5 dBm result failed to predict performance at −9 dBm. The combined candidate was held from GitHub preview.

E8 also reported a stronger link in the final three bursts. Its median last-packet SNR rose from −2 dB in the first 17 bursts to 0 dB in the final three, and its last-packet RSSI rose from −113 dBm to −111 dBm. The same image and settings were active throughout. These readings characterize the received packets. The simultaneous shift is a reason to time-balance comparisons at the weak threshold.

### Separate clock, drive, and scheduling changes at −9 dBm

The follow-up kept the same candidate binary and compared five runtime modes. Lower LoRa SPI pad drive alone received 1/20 on D2 and 0/20 on C9. Adding valid-header deferral received 0/20 on both. Switching the memory flash clock to 20 MHz with LoRa SPI drive and scheduling unchanged also received 0/20 on both, with either original or reduced flash pad drive. Reference mode received 1/20 on D2 and 0/20 on C9. E8 on stock decoded 93/100 across the five modes. D2 logged 46 hardware payload CRC errors, and C9 logged zero. These individual changes failed to recover the weak link in this crossover.

The same five modes received 0/100 on each Keymind receiver at −8 dBm. At −7 dBm the reference, lower LoRa SPI drive, and full slower-memory combination received 0/60 on each. Stock E8 decoded 95/100 and 58/60, respectively. The D2 hardware payload CRC counter rose by 32 and 35, while C9's rose by zero and four. No mode advanced to another 200-packet run.

The earlier `61f3b79c` image then received 0/20 on both D2 and C9 in the same −9 dBm fixture. E8 decoded 18/20. D2's earlier 126/200 does not reproduce in this short control, so the difference between the two firmware qualification runs cannot be assigned to the code changes alone.

A fresh −7 dBm diagnostic used the instrumented stock `81dbae5` image with the workload worker idle and both gains and all local 2.4 GHz drivers off. It received 25/30 on D2 (9, 8, 8) and 7/30 on C9 (1, 1, 5). The same current fixture delivered zero to both boards in the preceding −7 dBm Keymind crossover. This establishes a remaining firmware gap under the tested conditions. The archived 200-packet stock run was preserved for qualification.

### Application work at fixed radio settings

The `58338d10` diagnostic image (2026-11-28) kept both receive gains and local 2.4 GHz drivers off, held LoRa SPI pad drive at its original setting, and used the normal flash clock. It compared the full application with three reduced workloads at −7 dBm. USB commands remained available in all modes. The reduced modes used the same 8 ms yield.

| Workload | D2 | C9 | E8 stock witness | D2 instruction misses/s |
| --- | ---: | ---: | ---: | ---: |
| Full repeater | 17/20 (8, 9) | 0/20 | 19/20 | 4,083 |
| Raw radio service | 14/20 (7, 7) | 0/20 | 19/20 | 172 |
| Packet dispatcher | 18/20 (10, 8) | 0/20 | 19/20 | 2,444 |
| Packet dispatcher plus `Mesh::loop` maintenance | 9/20 (4, 5) | 0/20 | 20/20 | 6,059 |

Running the mesh layer at the same cadence as the dispatcher correlated with nine fewer D2 decodes and ten payload CRC errors versus one. The paced full loop performed near the dispatcher on D2 in this crossover. C9 received zero in all modes despite the radio-only mode bringing instruction misses near the stock idle range. Reducing host work alone did not recover C9.

The follow-up `1b37cf7a` (2026-11-28) moved `Mesh::loop` and `Mesh::serviceLoopMaintenance` into internal instruction RAM with identical workload modes. The linked ELF confirmed both functions in IRAM. The Full OLED build passed its memory checks with 223,896 internal bytes available against a 201,652-byte startup requirement.

| Workload with mesh code in IRAM | D2 | C9 | E8 stock witness | D2 instruction misses/s |
| --- | ---: | ---: | ---: | ---: |
| Full repeater | 7/20 (1, 6) | 2/20 (1, 1) | 20/20 | 4,019 |
| Raw radio service | 7/20 (2, 5) | 2/20 (0, 2) | 19/20 | 1,186 |
| Packet dispatcher | 7/20 (4, 3) | 2/20 (2, 0) | 20/20 | 2,910 |
| Packet dispatcher plus `Mesh::loop` maintenance | 0/20 (0, 0) | 5/20 (5, 0) | 18/20 | 4,765 |

The mesh-only mode cut its measured D2 instruction misses by about 21% across the two builds. It still produced zero D2 decodes. C9's five decodes were all in one burst, and its full repeater mode decoded two packets. D2's raw-radio and full-loop counts also shifted between builds, so these runs cannot attribute the overall count differences to placement alone. This change did not qualify for another 200-packet run or a preview.

### Matched Observer and PowerSaving18 crossover

Observer `5635910` (2026-11-21) and the standard `PowerSaving18.1120` OLED repeater artifact from the 2026-11-26 build each ran on D2 and C9. Both receive gain settings read off, device power saving was off, and LoRa ran in single-channel continuous receive. Observer's setup hotspot and bridge were stopped. Its Wi-Fi driver reported uninitialized before and after every arm. The standard PowerSaving18 repeater target omits the wireless bridge, and the release provides no equivalent driver readback. [PowerSaving18 artifact build](https://github.com/IoTThinks/MeshCore/actions/runs/45859357276)

| Repeater | D2 at −7 dBm | C9 at −7 dBm | D2 at −9 dBm | C9 at −9 dBm |
| --- | ---: | ---: | ---: | ---: |
| Observer | 10/20 (5, 5) | 0/20 | 0/20 | 0/20 |
| PowerSaving18 | 10/20 (7, 3) | 0/20 | 1/20 | 0/20 |

The stock E8 witness decoded 58/60 over the three monitored arms. Both firmwares exhibited the weak-link loss. Observer logged 13 receive errors on C9 at −7 dBm and four at −9 dBm, while PowerSaving18 reported zero on C9. The packet counts establish a similar symptom but do not identify a shared cause. These short crossovers did not repeat the saved stock baseline.

### RadioLib dependency crossover on stock

Observer and PowerSaving18 both use RadioLib 7.8.1. MeshCore 1.18.0 `81dbae592` (2026-10-15) pins `6d89348` (2026-07-11) from the 7.7.1 series. Two stock-derived images used the same stock application, native ESP32 Arduino core, hard-off 2.4 GHz diagnostics, and idle workload worker. The only functional build change was the RadioLib dependency. D2 and C9 exchanged the two app slots. Hardware confirmed both receive gains off and uninitialized local 2.4 GHz drivers.

| RadioLib on stock | D2 at −7 dBm | C9 at −7 dBm | D2 at −9 dBm | C9 at −9 dBm |
| --- | ---: | ---: | ---: | ---: |
| 7.7.1 `6d89348` | 17/20 | 18/20 | 18/20 | 4/20 |
| 7.8.1 | 19/20 | 20/20 | 16/20 | 5/20 |

The new library retained reception on both receivers. The SX1262 packet counters matched the application counts in all eight bursts. The dependency update alone did not reproduce either fork's large weak-RX loss.

### Fork-specific hardware and packet-processing counters

The Observer `56359108` (2026-11-21) and PowerSaving18 `3957b6f45` (2026-11-20) diagnostic builds provide direct SX1262 valid-packet, payload CRC and header counts, along with software FIFO failures and Observer's header-CRC-flag rejection counter. Both builds were tested with the Wi-Fi driver uninitialized, SX1262 register `0x94`, FEM bypass, and continuous receive. Observer's radio watchdog was also disabled. The test changed settings at runtime within a single build of each fork.

On Observer, the application counted every packet the SX1262 decoded. The two boards each logged 25 hardware payload CRC failures over 80 probes at −7 dBm. There were no header-CRC-flag rejections with the check before or after the FIFO read. This isolates the observed loss upstream of that check on these runs.

PowerSaving18 started with 0/10 and zero SX1262 packet or error counts on each board. The first late TCXO reprogram, full calibration, and continuous RX restart restored 6/10 on D2 and 7/10 on C9, without changing FIFO metrics order. Returning to the original 1.6 ms setting did not undo recovery. The final original-setting arms decoded 3/10 and 6/10. The 1.6 ms value alone is therefore insufficient to explain the loss. A separate fresh-boot test distinguishes standby/rearm, rewriting the same TCXO setting, and calibration.

On C9, the fresh-boot follow-up kept the 1.6 ms setting and verified that the SX1262 reported RX mode before and after each intervention. Every arm began after a reboot using the same saved radio profile. E8 remained a receiving witness.

| C9 intervention at −7 dBm | Before | After |
| --- | ---: | ---: |
| Wait only, opening | 4/10 | 1/10 |
| Standby and restart RX | 7/10 | 1/10 |
| Restart RX after rewriting 1.6 ms TCXO | 4/10 | 3/10 |
| Restart RX after full calibration | 2/10 | 1/10 |
| Rewrite 1.6 ms, fully calibrate, and restart RX | 3/10 | 7/10 |
| Wait only, closing | 2/10 | 4/10 |

The combined action improved one fresh-boot arm. The wait-only control moved in both directions, so a repeat on the original app slot is needed to attribute the improvement to an individual code path or interaction. The measured idle RSSI ranged from −95 to −98 dBm without a clear separation by operation. Chip and software packet counts agreed.

The app0 repeat reproduced the zero-packet state on C9 during the first live-configuration arm. The chip reported RX mode and device error `0x0020`, the SX1262 oscillator-start error. Its instantaneous idle RSSI read −77 dBm. Rewriting the same 1.6 ms startup delay, calibrating and restarting RX cleared the error and lowered idle RSSI to −94 dBm. That arm still decoded 0/10 after the refresh. Subsequent boots reported zero device errors. The second combined arm went from 3/10 to 2/10, and the wait-only arms went from 1/10 to 1/10 and from 2/10 to 5/10. Stock E8 received all 80 probes. An oscillator startup fault exists in the reproduction, and clearing it alone does not consistently restore weak decode.

### PowerSaving18 startup-sequence crossover

Three builds from `3957b6f45` (2026-11-20) differed in `CustomSX1262::applyMeshCoreTcxoDelay()`, added by `2195d20b3` (2026-10-18). Both treatment boards held the same gains, RF profile, continuous RX, and uninitialized Wi-Fi. Stage snapshots read the device errors after RadioLib's `begin()`, after the extra TCXO command, and after the extra calibration. The native variant returned immediately after RadioLib's initialization and retained its 5 ms default.

| PS18 boot path at −7 dBm | D2 | C9 |
| --- | ---: | ---: |
| Extra TCXO write at 1.6 ms and full calibration | 36/40 | 0/40 |
| Extra TCXO write at 5 ms and full calibration | 20/20 | 1/20 |
| RadioLib native initialization at 5 ms | 18/20 | 14/20 |

At the same 5 ms delay and same C9 app slot, the native sequence raised C9 from 1/20 to 14/20. The shorter setting cannot explain that difference. On the first pairing the oscillator-start flag appeared by the initial console read on both boards and was clear in all captured initialization-stage samples. D2 still decoded 20/20 with the flag set. In a later arm, C9 decoded 0/20 with the flag clear. The error is an additional failure marker and does not determine decode by itself. E8 decoded 78/80 across all four arms.

The confirmation reversed the native build into app0 and paired it with the same 5 ms extra-sequence build in app1 on C9. In native, extra, extra, native order the results were 0/20, 6/20, 8/20 and 12/20. E8 decoded 78/80. The native build showed `XOSC_START_ERR` on the opening arm and cleared on its return boot. This rules out the extra TCXO setup and recalibration as a necessary condition for the fault or a sufficient field fix. The oscillator-start error was absent in the sampled `SX1262::begin()` stages and appeared by the first console read in the affected boots. The exact post-initialization trigger remains unresolved.

A register-only trace on C9 used PowerSaving18's original 1.6 ms setting. The first app0 boot read zero device errors after basic radio initialization, each RF parameter change, RXPS configuration, transmit power, gain, FEM setup, and the first RX start. The first console read then showed `0x0020` with no TX events recorded. The flag was already set at the first TX entry and stayed set after TX. Two subsequent reboots with saved settings had zero device errors through both the first RX and the first TX. The trace places the fault after the first receive start and before the first transmit on the initial boot. It does not establish the command or electrical event that latched it.

### Observer application-loop crossover

The Observer diagnostic image alternated the normal repeater loop, the same loop with an 8 ms ESP32 task yield, and an 8 ms yield with `Mesh::loop` replacing the Observer-specific `MyMesh::loop` wrapper. All arms ran the same SX1262 configuration and CRC policy. Both gains, the radio watchdog, power saving, and Wi-Fi stayed off. LoRa remained continuously in RX. The reduced mesh arm still ran the outer sensor, display, and RTC work.

| Observer loop at −9 dBm | D2 decoded | D2 payload CRC failures | C9 decoded | C9 payload CRC failures |
| --- | ---: | ---: | ---: | ---: |
| Normal | 0/20 | 0 | 0/20 | 0 |
| Full loop with 8 ms yield | 1/20 | 13 | 3/20 | 10 |
| Mesh loop with 8 ms yield | 4/20 | 15 | 3/20 | 12 |

The normal opening and return arms produced no SX1262 packet events on either receiver. Each reduced-activity arm produced hardware detections on both. Valid SX1262 packets matched application counts and the header-CRC check rejected none. Stock E8 decoded 56/60. Application-loop cadence therefore contributed to Observer's failure with wireless off on this fixture. The small gain from bypassing the wrapper on D2 does not establish which individual observer service causes the remaining loss.

At −7 dBm, both opening and return normal arms again decoded zero on D2 and C9. The single 8 ms yield recovered 8/20 on D2 (2, 6) and 13/20 on C9 (8, 5). The yielded mesh loop decoded 5/20 on D2 (2, 3) and 18/20 on C9 (9, 9). E8 decoded all 60 probes. The yield effect repeated on both boards. Bypassing the Observer-specific wrapper had a mixed result across boards. The fix is incomplete at −9 dBm, and the bench does not yet isolate the electrical or timing mechanism between the ESP32 loop and the SX1262.

#### 200 packets per mode at −9 dBm

D2 and C9 ran the same Observer diagnostic binary and exchanged normal and 8 ms yield modes in balanced 50-probe blocks. The source sent 400 verified probes total, with 200 probes per board per mode. Stock E8 received 388/400. All application receive counts matched the respective hardware valid-packet counts, and Observer rejected zero packets at the header-CRC check.

| Observer mode | D2 decoded | D2 payload CRC failures | C9 decoded | C9 payload CRC failures |
| --- | ---: | ---: | ---: | ---: |
| Normal | 0/200 | 2 | 0/200 | 12 |
| Full loop with 8 ms yield | 68/200 | 103 | 1/200 | 95 |

D2 decoded 16, 16, 2, and 34 packets in its four yield blocks. C9's one valid packet came in the final yield block. The larger run confirms a partial delivery improvement on D2 and materially more radio detections on both boards. C9 remains at the weak-link floor for valid decodes. The stock 200-packet baseline was preserved for qualification.

### Timed windows for idle LoRa SPI and mapped flash reads

D2 ran a diagnostic based on July Keymind `0ede4e206` after the current Full target failed to provide a usable USB console on two attempts. Each 16-second window held the SX1262 in continuous RX, with both receive gains and local 2.4 GHz off. The quiet mode serviced receive IRQs and used RAM arithmetic. The SPI mode added an instantaneous RSSI read every 8 ms. The flash mode added 64 mapped data reads at the same cadence. The combined mode ran both. The normal application loop was a separate control. E8 stayed on stock and the boards kept their existing placement.

| LoRa TX setting | Normal loop | Quiet | Idle SPI | Mapped flash | Both | E8 witness |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| −9 dBm | 6/20 | 4/20 | 1/20 | 0/20 | 2/20 | 98/100 |
| −8 dBm | 4/20 | 3/20 | 1/20 | 2/20 | 0/20 | 98/100 |
| −7 dBm | 16/20 | 15/20 | 17/20 | 8/20 | 11/20 | 97/100 |

The −9 dBm block completed before the runner stopped. It resumed on the same diagnostic and placement after the first −8 dBm burst. Each mode had two ten-packet bursts at each TX setting. D2's application and SX1262 valid counts agreed in all bursts. At −7 dBm the flash-only mode decoded 5 and 3 packets against 8 and 7 in the quiet brackets, and increased the hardware payload CRC count from 5 to 11. Idle RSSI polling alone gave 17/20 on the same link. The quiet mode did not improve on the normal loop at −9 dBm. The results show a flash workload that harms this older binary without identifying the actual activity responsible for Keymind's remaining weak-link gap.

### Centered channel crossover with both receive gains off

D2 and CF swapped between the stock-derived `81dbae5` diagnostic with its workload worker off and the July Keymind `0ede4e206` diagnostic. Debug Preview 3 failed to answer on USB during setup and contributed zero probes. Both crossover builds had local 2.4 GHz blocked and ran continuous single-channel LoRa receive with both gain controls off. The source and all three receivers moved together between 905.525, 906.525, and 907.525 MHz. Bandwidth, spreading factor, coding rate, and TX preamble stayed fixed. E8 kept its stock image and C9 stayed in reserve.

The 240 counted probes used opposite channel order after the role swap and opening and closing brackets at 906.525 MHz. The harness resumed after the first 90 probes when a retune disconnected USB. It rejected eight bursts with background traffic or a receiver transmission. D2 and CF hardware valid-packet counts matched their application counts in every accepted burst.

| Frequency | LoRa TX | D2 stock-derived | D2 July Keymind | CF stock-derived | CF July Keymind |
| --- | ---: | ---: | ---: | ---: | ---: |
| 906.525 MHz | −9 dBm | 16/20 | 13/20 | 20/20 | 20/20 |
| 906.525 MHz | −8 dBm | 15/20 | 15/20 | 20/20 | 20/20 |
| 906.525 MHz | −7 dBm | 19/20 | 20/20 | 20/20 | 19/20 |
| 905.525 MHz | −9 dBm | 0/10 | 0/10 | 10/10 | 10/10 |
| 905.525 MHz | −8 dBm | 0/10 | 0/10 | 10/10 | 10/10 |
| 905.525 MHz | −7 dBm | 9/10 | 3/10 | 10/10 | 10/10 |
| 907.525 MHz | −9 dBm | 4/10 | 1/10 | 10/10 | 9/10 |
| 907.525 MHz | −8 dBm | 6/10 | 3/10 | 10/10 | 9/10 |
| 907.525 MHz | −7 dBm | 10/10 | 9/10 | 10/10 | 10/10 |

Both D2 images lost weak packets at 905.525 MHz while E8 and CF decoded every probe there. Stock E8 decoded 116/120 at 906.525 MHz, 60/60 at 905.525 MHz, and 18/60 at 907.525 MHz, including 0/20 at −9 dBm and 1/20 at −8 dBm on the upper channel. The relative link margin depended on the receiver and channel even with stock firmware. July Keymind had lower D2 counts than the stock-derived comparison on some weaker alternate-channel arms. This screen does not identify an RF coupling path or qualify a firmware change.

### Exact Preview 3 cold receive and ESP32 debugger halt

The released merged image for Preview 3 `61f3b79c` was erased, written, and digest-verified on D2. The initial 52-second console check did not get a reply. A subsequent check reached the exact firmware version in app0. D2 used the same 906.525 MHz single-channel profile with RXPS and both receive gains off. The driver counters confirmed that Wi-Fi, ESP-NOW, and Bluetooth remained inactive.

D2 decoded 0/20 at −9 dBm in two cold bursts beginning 15.5 and 34.4 seconds after reboot was requested. The SX1262 logged 15 payload CRC errors. D2's transmit counter was zero before the first burst, and there were no D2 transmissions within either accepted burst. At five minutes it decoded 0/20 with 14 payload CRC errors. The firmware contains a separately scheduled boot advert and the D2 transmit counter had advanced once by the five-minute snapshot, so the later arm includes one local transmission. Stock E8 decoded 39/40.

The same exact firmware then ran a running, halted, halted, running crossover through the onboard USB debugger. Both ESP32 cores were held for each 18-second treatment window. The source sent ten verified probes within about nine seconds. The harness checked that SX1262 chip select was deasserted and BUSY was low when the window opened, and verified both cores resumed after each treatment. The running controls attached the same debugger and resumed immediately before the probe burst.

| D2 host during the probes at −9 dBm | SX1262 valid RX | SX1262 payload CRC errors | E8 stock witness |
| --- | ---: | ---: | ---: |
| Both cores running | 2/20 | 9 | 20/20 |
| Both cores halted | 2/20 | 11 | 19/20 |

The 11 CRC errors during debugger halt demonstrate that the SX1262 was receiving over the air while the CPU cores were stopped. Hardware valid counts are the relevant measure while the CPU cannot drain the FIFO. Weak RX persisted through both halted windows, so ESP32 instruction execution or application packet handling during the receive window was not required for this reproduction. The debugger kept the board powered and did not remove all clock or power domains. This differs from the earlier October light-sleep test.

A same-board control used the stock-derived `81dbae5` diagnostic with both gain controls off, local 2.4 GHz blocked, and its workload worker idle. D2 decoded 1/20 while running and 0/20 while halted, with 9 and 15 chip payload CRC errors respectively. Stock E8 heard all 40. The later stock result shows that the current D2 link at −9 dBm was also below a useful threshold for a firmware comparison. Earlier same-placement stock runs had substantially higher delivery. The existing four-board baseline remains the qualification reference.

### Individual receive stages before and after D2 transmits

The Preview 3 diagnostic latches flags from existing SX1262 IRQ reads and reads any remaining flags after each probe. It leaves the DIO1 routing unchanged and suppresses the scheduled boot advert for the test. Four idle windows without source transmissions recorded no receive flags. With the source at −9 dBm on 906.525 MHz, D2 detected the preamble on all 36 individual probes but decoded none.

| D2 condition | Preamble | Header valid | Chip payload CRC failures | E8 stock witness |
| --- | ---: | ---: | ---: | ---: |
| Before any D2 TX | 12/12 | 8 | 8 | 11/12 |
| After verified D2 TX at −9 dBm | 12/12 | 6 | 6 | 10/12 |
| After verified D2 TX at +10 dBm | 12/12 | 5 | 5 | 11/12 |

Of the 17 windows without a valid header, one recorded a header error and 16 recorded preamble alone. No SPI read errors were logged. The SX1262 gain register, FEM GPIO readbacks, and device-error word were unchanged at the sampled points before and after each TX. On the 16 probes where D2 reached a payload CRC failure and E8 decoded the same source packet, D2's median packet-status SNR was −9.5 dB, versus −2.25 dB on E8. Median packet RSSI was −114 dBm on D2 and −112 dBm on E8. Packet status in this comparison is conditional on D2 reaching payload decode. The diagnostic places the failure in the SX1262's reception of the weak signal, and the measurements leave the source of the SNR difference open.

### Stock link margin and nearby Pi Wi-Fi

After restoring the original stock image on D2, the bench sent 28 individual probes with both D2 gain controls temporarily off. D2 delivered 1/12 at −9 dBm, 1/8 at −8 dBm, and 6/8 at −7 dBm. E8 delivered 11/12, 8/8, and 8/8. On the six jointly decoded −7 dBm packets, D2 reported median RSSI of −113 dBm and SNR of −7.25 dB. E8 reported −111 dBm and −0.5 dB on those same packets. The low-SNR D2 path also occurs on the original stock image in the present fixture.

With the source at −7 dBm and serial control over Ethernet, D2 delivered 6/10 with the nearby Pi's Wi-Fi connected, then 6/10 in each of two bursts with the Pi's Wi-Fi disabled. E8 delivered all 30. The wired SSH sessions stopped responding during the planned return arm. A fresh connection through the original route verified the Pi was re-associated over Wi-Fi and confirmed the saved D2 and source settings had been restored. The three accepted bursts show no change in delivery with the Pi radio disabled under ordinary traffic. The final enabled bracket is missing.

### Same-board firmware bracket at −7 dBm

At −7 dBm, D2 ran the stock-derived `81dbae5` diagnostic in app0, the Preview 3 stage diagnostic in app1, then stock-derived again in app0. The 906.525 MHz source and all antennas stayed fixed. Both receive gains and local 2.4 GHz were off. The stock workload worker was idle and the stage trace was unarmed during the bursts.

| D2 firmware and slot | Chip-valid packets | E8 witness |
| --- | ---: | ---: |
| Stock-derived app0 opening | 9/20 | 20/20 |
| Keymind app1 | 7/40 | 40/40 |
| Stock-derived app0 return | 13/20 | 19/20 |

D2's hardware counts matched its application counts throughout. The gain-off stock total was 22/40. This stronger source setting reproduced a firmware-associated gap in a fixed placement even though the −9 dBm stock control was near the floor. The physical app slot covaried with the firmware in this bracket.

The repeated bracket swapped the physical slots. Stock-derived app1 decoded 9/20 opening and 10/20 on the return. The Keymind diagnostic verified `running=app0` and again decoded 7/40. E8 decoded 79/80 in each bracket. Across both runs D2 decoded 41/80 with the stock-derived image and 14/80 with Keymind. The hardware logged 31 stock payload CRC failures and 42 Keymind payload CRC failures. Both slot assignments reproduced the Keymind gap with local 2.4 GHz blocked and the same front-end settings.

### ESP32 debugger halt at the useful −7 dBm link margin

The same Keymind diagnostic ran a running, halted, halted, running crossover at −7 dBm. Both cores were held for the full treatment probe trains, with the SX1262 still powered in continuous RX. The radio's hardware decodes were 3/10, 7/10, 3/10, and 1/10 in order. In total, running yielded 4/20 valid and 14 payload CRC errors, while halted yielded 10/20 valid and five payload CRC errors. E8 received all 40. GPIO sampling confirmed the same FEM and power-control output values at the start of every window.

Stopping the host improved receive margin at this power. The halt suspends application activity and the ordinary SX1262 packet-handling and rearm commands together. The test therefore measures their combined effect. It cannot distinguish the contribution of the host's radio commands from electrical effects of active ESP32 work.

### Isolate the post-packet receive restart

A diagnostic switch in the same Preview 3 code kept the SX1262 in continuous RX after successful reads or CRC-error reads that cleared the receive IRQ. The normal mode called the existing receive restart. The keep mode preserved the normal fallback for an unverified IRQ or SPI error. Only the post-packet restart decision changed between modes. D2 received eight time-balanced ten-packet bursts at −7 dBm with local 2.4 GHz and both gain controls off. The skip counter verified 28 avoided restarts during the keep arms and zero during the normal arms.

| D2 post-packet behavior | Chip valid | Payload CRC errors | E8 witness |
| --- | ---: | ---: | ---: |
| Normal restart | 8/40 | 28 | 40/40 |
| Stay in continuous RX | 10/40 | 18 | 40/40 |

Normal mode delivered 3, 2, 2, and 1 valid packets in order. Continuous mode delivered 1, 4, 2, and 3. The two additional valid packets and lower CRC-error count did not reproduce the larger debugger-halt benefit. D2's remaining loss persisted with the restart suppressed. The bench has reproduced a firmware-dependent demodulation margin loss across flash slots, with a partial recovery when the host is stopped. The exact host activity or electrical coupling path remains unresolved.

### Timed IRQ-only receive on the newer Keymind build

D2 booted `1b37cf7a` with the receive-window diagnostic after Batocera and the foil transmitter came back online. The same image alternated the normal application loop and a 16-second window that serviced receive IRQs and skipped foreground housekeeping and idle LoRa polling. Both gain controls and all local 2.4 GHz drivers stayed off. The SX1262 remained in continuous RX on the original 906.525 MHz profile. The source stayed at −7 dBm for eight ten-packet bursts. Stock E8 remained the passive witness.

| D2 receive mode | Chip-valid packets | Chip payload CRC failures | E8 stock witness |
| --- | ---: | ---: | ---: |
| Normal application loop | 36/40 (10, 9, 8, 9) | 2 | 38/40 |
| IRQ-only receive | 37/40 (9, 8, 10, 10) | 2 | 39/40 |

D2's chip and firmware valid counts agreed throughout. The normal mode already received nine in ten, leaving little room to measure a gain. IRQ-only receive gave one additional valid packet with the same payload CRC count. This comparison at −7 dBm did not reproduce the earlier debugger-halt improvement on the Preview 3 stage build.

### Split foreground activity at −9 dBm

A second diagnostic from Preview 3 `61f3b79c` kept normal post-packet rearm in every mode. D2 stayed in one app slot and used the same receive settings for the whole comparison. The −9 dBm margin check gave 8/10 on D2 and 9/10 on E8. The five modes then ran ten probes each in forward and reverse order. The four reduced-work modes used the same 8 ms delay. Each added service ran separately from the other foreground services. The dispatcher includes the radio driver and packet dispatch. Normal mode retained the ordinary repeater loop.

| D2 receive mode | Chip-valid packets | Chip payload CRC failures | E8 stock witness |
| --- | ---: | ---: | ---: |
| Normal application loop | 15/20 (7, 8) | 4 | 20/20 |
| IRQ-only receive | 17/20 (8, 9) | 1 | 20/20 |
| Add radio driver loop | 17/20 (7, 10) | 2 | 17/20 |
| Run packet dispatcher | 16/20 (7, 9) | 2 | 20/20 |
| Add USB command service | 19/20 (9, 10) | 1 | 20/20 |

The USB command service arm had the highest count. Its two bursts were adjacent in the middle of the mirrored sequence and each group's total covers only 20 probes. The fixed-placement link supported substantial reception even in the normal mode. The data are insufficient to attribute the earlier weak-RX gap to any of these services or qualify a change for release.

### Same-board raw idle RSSI

D2 booted the stock-derived `81dbae5` diagnostic in app0, the Preview 3 `61f3b79c` stage diagnostic in app1, and then stock-derived again in app0. The test sent no probes. Each boot produced 32 raw SX1262 instantaneous RSSI readings on 906.525 MHz. Both gain controls stayed off, LoRa stayed in continuous receive, and local 2.4 GHz drivers stayed inactive. The stock workload worker was off. The chip counted zero frames, CRC failures, and header failures during sampling.

| D2 firmware | Median idle RSSI | Sample range |
| --- | ---: | ---: |
| Stock-derived opening | −107 dBm | −111 to −100 dBm |
| Keymind Preview 3 stage | −106 dBm | −108 to −101 dBm |
| Stock-derived return | −106 dBm | −109 to −101 dBm |

Keymind's median matched the stock return. The raw data do not support a sustained 12 dB increase in idle receiver noise on this board under these conditions. The measurement does not capture transient interference during packet reception or the noise in the affected field installation.

### Preview 3 crossover on 905.525 MHz

The foil transmitter, D2, and E8 were retuned together to 905.525 MHz and kept in the same physical positions. The source sent at −7 dBm with the same bandwidth, spreading factor, coding rate, and preamble as on the main test channel. D2 had both RX gains and local 2.4 GHz off. D2 booted the stock-derived `81dbae5` diagnostic in app0 before and after the Preview 3 `61f3b79c` stage diagnostic in app1. E8 ran stock throughout.

| D2 firmware | Chip-valid packets | Chip payload CRC failures | E8 stock witness |
| --- | ---: | ---: | ---: |
| Stock-derived opening | 20/20 (10, 10) | 0 | 20/20 |
| Keymind Preview 3 stage | 34/40 (7, 9, 9, 9) | 3 | 40/40 |
| Stock-derived return | 19/20 (10, 9) | 0 | 20/20 |

The chip and firmware valid counts matched. Keymind lost five more packets than the combined stock arms despite comparable wanted-signal RSSI and a perfect E8 witness. This run reproduced a smaller gap than the earlier reciprocal crossover on 906.525 MHz. Its single slot assignment and near-ceiling stock result limit what it can establish about the trigger.

### Reversed slots at −9 dBm on 905.525 MHz

The same 905.525 MHz path was tested at −9 dBm with stock-derived in app1 and Keymind in app0. D2 kept both gains off and local 2.4 GHz inactive. The source, receiver, and antennas stayed in place.

| D2 firmware | Chip-valid packets | Chip payload CRC failures | E8 stock witness |
| --- | ---: | ---: | ---: |
| Stock-derived opening | 17/20 (7, 10) | 2 | 20/20 |
| Keymind Preview 3 stage | 24/40 (5, 4, 8, 7) | 9 | 40/40 |
| Stock-derived return | 15/20 (7, 8) | 4 | 20/20 |

The two stock arms totaled 32/40. The Keymind gap persisted at weaker signal with the app slots reversed. This follow-up changed both source power and slot assignment relative to the −7 dBm run. It establishes the direction of the difference at both settings and leaves their individual effects open.

### The extra loss occurs during payload decoding

Both D2 binaries latched flags from existing SX1262 IRQ reads and sampled any flags still set at the end of each probe. They preserved the existing DIO1 routing. The stock-derived and Preview 3 stage binaries alternated stock, Keymind, Keymind, and stock. The active profile was 905.525 MHz at −9 dBm with continuous RX, both gains off, and local 2.4 GHz inactive. E8 decoded every counted probe and all eight no-transmit controls showed no D2 IRQ flags. The harness excluded one probe where D2 transmitted.

| D2 firmware and workload | Probes | Detected preamble | Valid header | Valid packet | Payload CRC failure |
| --- | ---: | ---: | ---: | ---: | ---: |
| Stock-derived, idle worker | 50 | 50 | 48 | 43 | 5 |
| Keymind, normal operation | 50 | 50 | 48 | 31 | 17 |
| Stock-derived, RAM worker | 24 | 24 | 22 | 16 | 6 |
| Stock-derived, mapped flash data worker | 24 | 24 | 22 | 19 | 3 |

All 12 additional losses in the main Keymind comparison were chip payload CRC failures. Each build had two probes that stopped at the preamble. On valid packets, D2's median packet SNR was −6.75 dB on stock and −7.5 dB on Keymind, while E8 reported −2 dB in both arms. Median D2 packet RSSI was −111 dBm on both. These statistics describe decoded packets and the wanted-signal comparison is conditional on reception.

The moderate mapped-data worker generated about 7,150 to 7,170 external data-cache misses per second. It did not reproduce the payload failure rate in this run. Its paired RAM worker and the idle condition ran with few external data-cache misses. Keymind recorded roughly 9,170 instruction-cache misses per second across the probe blocks, versus 830 to 860 in the stock idle blocks. These rates include the diagnostic commands between probes. They motivated a separate comparison of instruction fetch during individual receive windows.

### Direct comparison of corrupted payloads

The next diagnostic retained a copy of each SX1262 FIFO read before the wrapper discarded a CRC failure. D2 again alternated stock-derived and Keymind at 905.525 MHz and −9 dBm. CF ran as a separate stock-derived payload witness. The harness matched each clean witness payload to the test transmitter's public key and compared it with the corresponding D2 packet. It recorded the differing bit counts and byte positions. E8 remained a passive stock counter witness and received 99/100 probes. The stock firmware's instruction worker and its idle condition were interleaved within the stock arms.

| D2 condition | Valid packets | Chip payload CRC failures | Median instruction-cache misses/s in valid receive windows |
| --- | ---: | ---: | ---: |
| Stock-derived, idle worker | 33/40 | 5 | 315 |
| Stock-derived, mapped instruction worker | 17/20 | 3 | 10,075 |
| Keymind, normal operation | 22/40 | 15 | 6,014 |

All 72 valid D2 payloads matched CF byte for byte. All 15 Keymind CRC-failed payloads had actual data corruption, ranging from one to 15 wrong bits in the 124-byte payloads. The affected byte positions varied across the packet. One stock CRC-failed payload matched the witness data throughout. The received checksum bits are outside the copied payload.

Eleven of the 15 failed Keymind payloads confined all wrong bits to a span of one to four bytes. The other four spanned 39 to 121 bytes, sometimes in more than one cluster. The 80 wrong bits affected 37 different byte offsets across the run. No offset was affected in more than two frames. The short clusters also appeared on stock. LoRa diagonally interleaves seven four-bit codewords per ordinary SF7 payload block when low data rate optimization is disabled. The short spans are consistent with errors within a demodulation block. The byte offsets alone cannot reconstruct the SX1262's original symbol decisions. [LoRa PHY design and implementation](https://events.gnuradio.org/event/24/contributions/641/attachments/192/478/paper_tapparel.pdf).

Median instruction-cache miss rates in Keymind's CRC-failed receive windows were 6,294 per second. The controlled stock instruction worker exceeded 10,000 per second in both valid and failed windows and did not reproduce the same receive loss. These results establish real payload corruption and show that total cache-miss rate alone does not predict it. They do not determine whether access timing, another host activity, or electrical coupling into the RF chain is the trigger.

### Holding both ESP32 cores on the same weak path

Eight ten-packet bursts used the Preview 3 stage image, 905.525 MHz, and −9 dBm. Both ESP32 cores were held via JTAG for 18 seconds in four of the windows. The same debugger attached and resumed both cores before the other windows. Both gain controls and 2.4 GHz stayed off. The harness verified the CPU states, that the LoRa SPI bus was available before each window, and that both cores resumed after it.

| D2 host state | SX1262 valid packets | Chip payload CRC failures | E8 stock witness |
| --- | ---: | ---: | ---: |
| Both cores running | 25/40 (5, 7, 5, 8) | 11 | 40/40 |
| Both cores halted | 31/40 (10, 6, 8, 7) | 7 | 39/40 |

The radio's chip counters record valid reception while the CPU is halted. Its packet buffer cannot preserve every packet for the application during an 18-second pause. The recovery under JTAG was partial and varied by burst. The result supports investigating live host activity. Halting both cores also stops their access to SPI and leaves hardware clocks and power domains active, so this test cannot isolate which host-side change affects RX.

### Exact bit flips in the failed payloads

A second FIFO comparison saved the XOR mask and flip direction for each changed byte. At 905.525 MHz and −9 dBm, D2 decoded 62/64 on stock and 43/64 on Keymind. Stock recorded two payload CRC failures and Keymind recorded 17. CF decoded the matching advertisement for both stock failures and 16 Keymind failures. The paired Keymind failures contained 53 wrong bits across their 124-byte payloads, with one to six per packet. This set had 27 flips from 0 to 1 and 26 flips from 1 to 0.

| Bit position within a byte | 0 | 1 | 2 | 3 | 4 | 5 | 6 | 7 |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Keymind wrong bits | 7 | 13 | 7 | 4 | 6 | 6 | 2 | 8 |

Four of the seven matched failures in the first Keymind arm repeated XOR `0x06` at zero-based byte offset 102, flipping bits 1 and 2 together. That exact pair did not recur in the second arm. Fourteen of the 16 paired Keymind failures fit within one predicted seven-nibble payload block. That includes eight of the ten failures with changes in multiple nibbles. With the same per-packet counts and independently uniform nibble positions, the expected count for those ten failures is 0.12. Five of the 16 failures fit within one data column under the reference LoRa interleaver mapping. The uniform calculation measures clustering against independent positions. The receive buffer exposes the decoded payload for this SF7 CR 4/5 profile, with no raw demodulator decisions. [LoRa PHY design and implementation](https://events.gnuradio.org/event/24/contributions/641/attachments/192/478/paper_tapparel.pdf).

### Advertisement name crossover

The transmitter sent four arms of 16 zero-hop advertisements with the original name, an alternate name of the same 13-byte length, the alternate name again, then the original name. The change kept the 124-byte length, and the signed data changed with the name. CF verified the name in the clean receive buffer, and E8 decoded all 64 probes.

| Transmitter name | D2 valid packets | Chip payload CRC failures | Failures with XOR `0x06` at byte 102 |
| --- | ---: | ---: | ---: |
| Original | 24/32 (11, 13) | 6 (4, 2) | 1 |
| Same-length alternate | 18/32 (8, 10) | 13 (7, 6) | 1 |

The first attempt missed the serial acknowledgment when it sent the original name back. The restore check read the original name successfully. The final original-name arm resumed after a fresh boot of the same image, which limits what the delivery-rate comparison can attribute to the changed name. Each name produced the recorded two-bit error, and nine of the 19 matched CRC failures included an error in the predicted block containing those two bits. Byte 102 is the advertisement flags byte and remained constant across the name change.

### Transmitter preamble crossover

Two 32-symbol arms bracketed two 64-symbol arms on D2 with the FIFO diagnostic at 905.525 MHz and −9 dBm. The longer preamble moved the payload 65.536 ms later in the transmission. The receivers kept their 32-symbol setting. E8 decoded all 64 probes, and CF provided a clean matching frame for all 17 payload CRC failures.

| Transmitter preamble | D2 valid packets | Chip payload CRC failures | Most frequent predicted payload block in the CRC failures |
| --- | ---: | ---: | --- |
| 32 symbols | 22/32 (10, 12) | 7 (4, 3) | Seven affected blocks appeared once each, including block 29 |
| 64 symbols | 21/32 (12, 9) | 10 (3, 7) | Block 32 appeared four times, and block 23 appeared twice |

The exact `0x06` mask at byte 102 was absent from both settings. A disturbance at a fixed time after TX starts would move the block-29 cluster about six blocks earlier with the longer preamble. The scattered errors with 32 symbols and the distribution with 64 leave the timing unresolved. A disturbance timed relative to the LoRa header would keep its payload position when the preamble changes.

### Timed ESP32 core activity during continuous receive

One Keymind diagnostic binary compared normal execution with 2.3-second arithmetic loops in internal instruction RAM on Core 0, Core 1, and both cores. The SX1262 stayed in single-channel continuous receive with both gains and all local 2.4 GHz activity off. D2 stayed at 80 MHz. The source sent one verified frame during each timed window at 905.525 MHz and −9 dBm. The hold delayed normal work on the selected cores while interrupts stayed enabled.

| D2 host state | SX1262 valid packets | Chip payload CRC failures | Median instruction-cache misses per window |
| --- | ---: | ---: | ---: |
| Normal | 8/20 | 10 | 14,403 |
| Core 0 in internal RAM | 8/20 | 10 | 14,243 |
| Core 1 in internal RAM | 10/20 | 9 | 11 |
| Both cores in internal RAM | 13/20 | 5 | 13 |

E8 decoded all 80 accepted probes. D2's application and SX1262 valid counts agreed. The completed run excluded one retry for extra traffic and one that passed the TX verification deadline. Two earlier attempts were excluded because the transmitter acknowledged its command about 1.5 seconds before starting the packet. The completed harness advanced the queue command and verified that TX finished inside the hold window.

Core 1 accounted for most instruction-cache misses in this test. Holding Core 1 reduced that count by more than 99.9%, with two more decodes than normal execution in a sample of 20. Holding both cores had the largest receive improvement, with five more decodes and five fewer CRC failures. The shorter run leaves open an effect from normal task scheduling, bus activity, or both.

### Restore mapped flash instruction fetches during the hold

A single Keymind image interleaved 60 probes per mode on D2 at 905.525 MHz and −9 dBm. The two held modes used the same task priorities, 2.3-second windows, and simple increment at 110-microsecond intervals. In the flash mode, Core 1 called the increment from pseudorandomly selected lines across 128 KiB of memory-mapped instruction flash. Core 0 continued its internal-RAM loop. The firmware link map verified both operation locations. The SX1262 stayed in continuous receive with both gains and local 2.4 GHz off.

| D2 host state | SX1262 valid packets | Chip payload CRC failures | E8 stock witness | Median instruction-cache misses per window |
| --- | ---: | ---: | ---: | ---: |
| Normal | 30/60 | 27 | 60/60 | 14,251 |
| Both cores held with internal-RAM instructions | 52/60 | 6 | 59/60 | 13 |
| Same hold with Core 1 flash instruction fetches | 41/60 | 12 | 59/60 | 18,360 |

The RAM hold improved reception by 22 packets over the normal loop. Reintroducing instruction fetches during the same hold returned 11 of those losses and doubled the payload CRC count from six to twelve. The RAM hold beat the flash hold in ten of the 15 interleaved blocks, tied four, and lost one. E8's median received RSSI and SNR were −111 dBm and −1.75 dB in each mode. This establishes that the tested flash instruction traffic can degrade LoRa reception on D2 even with local 2.4 GHz disabled. The synthetic workload generated about 29% more instruction-cache misses than normal execution. Its timing and addresses differ from normal Keymind activity, so this experiment leaves the electrical coupling path and the contributions of other host activity open.

### Hold both cores only after LoRa acquisition

The lab prototype armed each probe, sampled SX1262 receive activity at most once every 8 ms, and started its two-core internal-RAM hold only after observing LoRa acquisition. It ended the hold at the radio's receive-completion GPIO or a 700 ms limit. The polling control ran the same acquisition check while normal tasks continued. The RF settings and board matched the flash instruction crossover. E8 received all 120 accepted probes.

| D2 host state | SX1262 valid packets | Chip payload CRC failures | Median hold |
| --- | ---: | ---: | ---: |
| Normal | 28/40 | 8 | — |
| Acquisition polling with normal execution | 27/40 | 10 | — |
| Acquisition-triggered hold | 32/40 | 4 | 449 ms |

The hold detected all 40 preambles. Four windows reached the time limit with a preamble and no valid header flag. Normal execution and the hold each reached 36 valid headers. The 449 ms hold beat normal execution in five interleaved blocks, tied three, and lost two. This was a partial mitigation on one receiver with repeating disabled and one packet per test window. Busy-channel behavior and forwarding latency remain open.

### Four-board qualification of the packet-triggered hold

On 2026-11-29 the same diagnostic binary based on `61f3b79c` (2026-11-28) was armed on all four Heltec V4.3 OLED boards for each of 200 verified transmissions at −9 dBm. The profile was 906.525 MHz, 62.5 kHz, SF7, CR 4/5, and a 32-symbol preamble. Both gains, Radio2, repeating, and local 2.4 GHz were off. The candidate used isolated packets. The saved stock run used the same profile and board placements, with SX1262 boost on and packets sent in bursts.

| Receiver | Saved stock | Packet-triggered hold | Chip payload CRC errors | Holds at the 700 ms limit |
| --- | ---: | ---: | ---: | ---: |
| D2 | 155/200 | 168/200 | 26 | 7 |
| C9 | 17/200 | 79/200 | 88 | 32 |
| CF | 198/200 | 198/200 | 1 | 2 |
| E8 | 195/200 | 194/200 | 5 | 2 |

C9 decoded 45/80 in the first four groups of 20 and 34/120 over the rest with the same settings. Its middle two groups decoded 1/20 and 2/20, and reception then partially recovered. All boards' chip and application valid counts agreed for every accepted transmission. Six windows were excluded when the source count did not confirm transmission by the deadline. The opening setup attempt stopped before TX when D2's USB connection dropped. A second attempt selected the four boot slots in sequence and ran to completion. The results improve D2 and C9 against the saved stock reference, with continuing loss on C9 and busy-channel qualification still open.

### Search coverage for four-bit corrections

The three saved Keymind FIFO traces contained 52 CRC-failed advertisements that could be paired with a clean copy. Eight had exactly one incorrect bit. Nineteen had all incorrect bits in one four-bit group. Six contained XOR `0x06` at byte 102, but applying that mask to byte 102 alone would restore only one complete payload. These are counts of captured error patterns that a search could cover with an exact verifier.

A 124-byte payload has 248 four-bit groups. Trying all 15 nonzero masks at each location gives 3,720 candidates. The standard SX1262 payload read exposes the payload and the chip reports CRC status separately. A signed advert offers an independent signature check for a correction, while a forwarder needs a way to validate other candidate frames before using them. [Semtech SX1262 documentation](https://www.semtech.com/products/wireless-rf/lora-connect/sx1262).

The LoRa CRC syndrome simulation supplied the correct checksum difference for every captured error pattern and looked it up in the 3,720-entry table. It produced 19 exact corrections and 31 cases with no candidate. Two errors across several groups produced a unique CRC match to a different payload. The 3,720 supported masks each have a distinct syndrome at this payload length. The wrong matches come from errors outside the assumed one-group model. [EPFL LoRa CRC implementation](https://github.com/tapparelj/gr-lora_sdr/blob/master/lib/add_crc_impl.cc).

### Received CRC access by radio family

The documented receive interfaces for MeshCore's ESP32 targets depend on the radio chip. RadioLib's SX126x header helper reads the CRC-enabled bit at `0x076B`. Its normal FIFO read returns the declared payload length and reports an IRQ error. The SX12XX-LoRa `getRXPayloadCRC` example retrieves a second checksum that its transmitter puts inside the application payload. [RadioLib SX126x receive code](https://github.com/jgromes/RadioLib/blob/master/src/modules/SX126x/SX126x.cpp) · [SX12XX-LoRa reliable packet format](https://github.com/StuartsProjects/SX12XX-LoRa/blob/master/examples/SX126x_examples/Reliable/ReadMe.md).

| Radio | What the documented interface returns |
| --- | --- |
| SX1261, SX1262, SX1268 | Payload length and FIFO pointer, CRC-enabled header bit and CRC error IRQ. [Semtech SX1262 documentation](https://www.semtech.com/products/wireless-rf/lora-connect/sx1262) |
| SX1276 family | FIFO payload and length, CRC-enabled header bit and payload CRC error IRQ. [Semtech SX1276 datasheet](https://datacapturecontrol.com/docs/datasheets/sx1276-sx1277-sx1278-sx1279-datasheet.pdf) |
| LR1110 and LR1121 | FIFO payload length and pointer, CRC error IRQ and counters. The LoRa packet status carries signal measurements. [Semtech LR11xx driver](https://github.com/Lora-net/SWDR001/blob/master/src/lr11xx_radio.c) |
| LR2021 | RX FIFO fill level, packet length, CRC type and CRC error IRQ. [Semtech LR2021 datasheet](https://www.mouser.com/pdfDocs/61979758LR2021_V1_1_datasheet.pdf) |
| SX1302 and SX1303 gateway concentrators | A 16-bit received CRC field alongside the payload and its check status in Semtech's HAL. [Semtech gateway HAL](https://github.com/Lora-net/sx1302_hal/blob/master/libloragw/inc/loragw_hal.h) |

### Direct SX1262 register and FIFO probes

Semtech's long-packet application note identifies `0x0803` as a live RX buffer write pointer while receiving GFSK. ST documents the same pointer on its related sub-GHz radio. The E8 diagnostic read 64-byte blocks across `0x0600`–`0x09FF` after receive completion, before clearing the interrupt. It searched for the two transmitted CRC bytes in separate registers and for contiguous bit-aligned fields in both byte orders. The comparison used the clean copy from a stock-derived receiver and the public LoRa CRC algorithm. D2 independently seeded the shared data buffer before selected test packets and compared the first four bytes past the declared payload with the seed. [Semtech AN1200.53](https://www.scribd.com/document/1071716736/AN1200-53-Long-GFSK-Packets-v1-0) · [STMicroelectronics RM0453, §5.10.36](https://www.st.com/resource/en/reference_manual/rm0453-stm32wl5x-advanced-armbased-32bit-mcus-with-subghz-radio-solution-stmicroelectronics.pdf).

On E8, all 1,024 bytes read successfully in each of 20 snapshots with a distinct expected checksum. No field matched the transmitted CRC across the snapshots. The gain, sync word and header CRC-enable readings matched the applied configuration. `0x0803` read `0x7C`, the end of the 124-byte payload, in all 20 cases. The D2 seed stayed intact past the payload in eight CRC-failed frames. In the separate 120-transmission D2 run at −9 dBm, CF received 119, and D2 recorded 20 payload CRC failures and zero valid packets. D2's opening SX1262 device errors included the latched oscillator-start bit `0x0020`. The offline signature search recovered zero of the 20 failures. Supplying the correct CRC from the witness generated one unique correction to the wrong payload. These are comparisons with the captured errors at the measured link margin.

The `sxplug-2026-10-10-merged.zip` research archive identifies SX1262 internal data RAM below the first sweep. Its `docs/hardware.md` locates the RX length and starting offset at `0x02A8` and `0x02A9`, and packet metadata at `0x02AA`–`0x02AD`. The archive maps a LoRa CRC-enable configuration bit at `0x0705`. It also reports a search for raw samples over the SPI-visible registers that found symbol-rate RSSI at `0x08BD`. The archive's tests ran on a Heltec MeshPocket. The expanded `0x0000`–`0x09FF` V4.3 scan read the same `SX1261 V2D 2D02` ROM version string and verified that the RAM length and start pointer described the received frames. The scanner changed no radio registers to read this data. [SX1262 research archive on GitHub](https://github.com/beala/lr2021-re/issues/2).

The expanded scan successfully read all 2,560 bytes at packet completion on 26 CRC-valid and 10 CRC-failed packets. A transmitter SSH interruption ended the first pass after the 26 clean captures. The follow-up obtained the 10 failures at receiver offsets of +20 and +22 kHz, with the transmitter at 905.525 MHz and −9 dBm. All 36 captures had a clean stock-derived witness and the normal gain and LoRa CRC-enable readbacks. Across the respective samples, no stable field matched the transmitted checksum estimated from the witness, the checksum calculated from the observed payload, or their XOR on failures. The `0x02AA`–`0x02AD` metadata region was included. This tests what the chip exposes through SPI in that address range at receive completion on the tested ROM revision.

### LR2021 FIFO and I/Q capture

On the W12, FIFO fill level equaled the declared 124-byte payload on all 50 CRC-enabled LoRa frames, including 12 CRC failures induced by a 19 kHz receiver offset. The native FIFO carried zero extra bytes. Separately, the LR2021 SDR path streams I/Q and performs LoRa demodulation on the host. I replayed the three public live captures from `lr2021-re`, reconstructed each transmitted CRC from its four decoded nibbles, and verified all three independently using the LoRa CRC calculation. This establishes a way to obtain the on-air checksum from LR2021 samples using a software receiver. [LR2021 software receiver](https://github.com/SAMS0N1TE/lr2021-sdr/blob/main/docs/lora-software-receiver.md) · [Public captures](https://github.com/beala/lr2021-re/tree/main/captures/live).

An LR2021 Patch RAM hook can run in the receive state handler and copy a value into SPI-readable RAM if the LoRa modem exposes that value to the internal CPU. The published receive handlers expose the receive and CRC-error flags, and the LoRa packet-status code exposes signal measurements and packet metadata. The project has yet to identify a latch for the transmitted LoRa CRC bytes. Its on-chip AFSK decoder demonstrates a separate software-demodulation path. The documented Semtech version `0x13` patch and its jump table leave about 16 bytes free in the 4 KB region. A CRC experiment would need a modified or separate patch. No CRC patch was loaded for this investigation. [PRAM receive hooks](https://github.com/beala/lr2021-re/blob/main/docs/pram-scanner.md) · [ROM functions](https://github.com/beala/lr2021-re/blob/main/docs/rom-functions.md) · [Patch RAM budget](https://github.com/beala/lr2021-re/blob/main/docs/pram-patch.md#pram-budget).

### Signature-verified SX1262 advert recovery

On a real captured signed advert, intentional four-bit changes in one aligned four-bit group were restored exactly in each tested field, including the public key, timestamp, signature and advert data. One changed bit in each of four separate groups was rejected. The test fixed the expected zero-hop envelope and verified the signed contents with Ed25519. Among 52 earlier paired failures, 32 differed in at most four bits anywhere and 19 had all changes in one four-bit group. Allowing that group to start at any bit position also covered 19. At 124 bytes, the aligned search has 3,720 candidates. Searching for up to four changed bits at unrestricted locations has about 40.27 billion candidates.

The embedded-key search recovered 19 of those 52 recorded error masks when the masks were reapplied to a clean signed advert. It accepted no wrong copies in that replay. In a fresh −9 dBm run on 906.525 MHz, D2 collected 17 paired CRC failures in 50 centered probes and 13 in 50 probes with its receive frequency offset by +8 kHz. D2 had zero hardware-valid packets. CF supplied 99 clean witnesses, including all 30 failures. None of the new failures stayed within a single four-bit group. The offline search recovered zero using the embedded key, a configured key, or the configured key substituted before searching. These observations describe one heavily degraded link and do not measure live firmware recovery or timing.

### ESP32-S3 cost of verifying nibble candidates

On E8, a Heltec V4.3, a diagnostic build used the unchanged MeshCore `Identity::verify()` implementation on a 124-byte signed test advert. Each of three runs per CPU clock timed eight ordinary signature verifications and a 30-candidate search over the last payload byte. All 30 candidates reached Ed25519. The correct candidate appeared last, verified, and matched the original bytes exactly. The timer excluded the scheduler delay between attempts. These are single-core verification times with the local 2.4 GHz radio off.

| ESP32-S3 clock | One ordinary signature verification | One nibble candidate with Ed25519 | 30-candidate search | Estimated exhaustive search for a valid zero-hop header |
| --- | ---: | ---: | ---: | ---: |
| 80 MHz | 262 ms | 264 ms | 7.93 s | 16.1 min |
| 240 MHz | 86 ms | 87 ms | 2.60 s | 5.3 min |

The exhaustive estimates multiply the measured per-candidate rate by 3,661, covering the original check and all replacements outside the two framing bytes. An early exact match or a cheap rejection of a malformed candidate reduces that cost. For comparison, recomputing the CRC across all 3,720 replacements took 391 ms at 80 MHz and 129 ms at 240 MHz. That comparison used the known test checksum. The SX1262 probes above found no readback path for the transmitted CRC.

## Raw evidence

The bench archive is `v4-rx-issue29-20261126`. Its `result.md` records the full experiment sequence, and its `rx-bisect-builds/stock-additive-20261127` directory contains these principal records.

- `minus9-all-four-reference/stock-minus9.json` holds the saved 200 transmission stock reference with SHA-256 `f4cb17b1b5cd3deb2bddb83d7ffa114d77be650a2bd45664d5ae039f15cb8604`.
- `minus9-final-gains-off/comparison.json` and `200-paced.json` hold the exact candidate and four-board comparison.
- `stock-matched-flash-crossover/screening.json` holds the stock workload crossover on D2 and C9. `keymind-idle.json` in the same directory holds real Keymind storage and cache counts.
- `v4-observer-merge-bracket` holds the August historical slot-crossover and earlier checkpoint.
- `july-rxps-bracket-r3/screening.json` and `july-rxps-confirm-minus9-r2/screening.json` hold the July screen and the 400-packet slot reversal.
- `july-rxps-split-minus9/crossover.json` holds the in-image idle loop and rearm comparison.
- `july-rxps-instrumentation-control/screening.json` holds the original and instrumented post-merge comparison across both slots.
- `july-neighbor-hotspot-minus9-r2/crossover.json` holds the neighboring hotspot comparison with driver state and receive counters.
- `v4-combined-rx/screening.json` and `v4-combined-rx-followup/screening.json` hold the first combined-candidate screens.
- `v4-combined-r2-rx/screening.json` holds the valid-header and slower-memory crossover.
- `v4-combined-r2-minus9-final/200-combined-slow.json` holds its four-board qualification and before/after hardware readbacks.
- `v4-combined-r2-variable-isolation/isolation-minus9.json` holds the separate clock, drive, and scheduling arms.
- `v4-combined-r2-variable-isolation-minus8` holds the −8 and −7 dBm crossover and earlier Keymind control.
- `v4-combined-r2-stock-control-minus7/screening.json` holds the contemporaneous stock-derived control with the worker idle and gains off.
- `v4-gains-off-workload-isolation/screening.json` holds the raw radio, dispatcher, mesh, and full-loop workload crossover.
- `v4-gains-off-workload-iram/screening.json` holds the same crossover with both mesh functions in IRAM.
- `observer-ps18-both-gains-off` holds the reciprocal app-slot comparison and Observer Wi-Fi readbacks.
- `observer-ps18-stock-radiolib-crossover` holds the stock dependency comparison with SX1262 receive and CRC counters.
- `observer-ps18-fork-causes` holds the fork-specific hardware/firmware counter comparison and timing changes.
- `ps18-refresh-cold-start/screening.json` holds the separate radio rearm, TCXO, and calibration arms at the original TCXO delay.
- `ps18-refresh-app0-health/screening.json` holds the original-slot repeat with direct SX1262 device-error readback.
- `ps18-tcxo-boot-crossover` holds the boot-delay, post-initialization sequence, and staged device-error comparison.
- `ps18-tcxo-confirm-c9` holds the reversed-slot native, extra, extra, native comparison on C9.
- `ps18-boot-stage-trace/screening.json` holds the startup register-only trace and two repeat boots.
- `observer-idle-loop-controls` holds the Observer normal, yielded, and mesh-only loop comparisons.
- `observer-yield-endurance-minus9/endurance-minus9.json` holds the 400-probe Observer crossover with 200 probes per mode and board.
- `keymind-window-july-r1/crossover.json` holds the 300-probe timed-window crossover with D2 hardware receive counters, E8 witness counts, and verified operation counts.
- `gains-off-centered-channel-crossover-r4/centered.json` holds 240 accepted probes for the reciprocal D2 and CF channel crossover. It includes the nine saved bursts from `gains-off-centered-channel-crossover-r3`, chip and application counts, and E8 witness signal readings.
- `current-merged-boot-d2-r2` holds the erase, flash, and exact merged-image verification logs. `current-exact-tx-recovery-r1/recovery.json` holds the cold and five-minute receive bursts and the boot-advert counter that ended that run.
- `current-jtag-host-halt-r2/crossover.json` holds the exact Preview 3 debugger crossover, with one OpenOCD log per burst recording CPU states and GPIO readback.
- `current-stage-stock-followup-r1/stages/recovery.json` holds the single-probe IRQ flags, TX confirmation, packet status, and RF path readbacks.
- `current-stage-stock-followup-r1/stock-jtag/crossover.json` holds the same-board stock-derived debugger control.
- `current-stock-weak-snr.json` holds per-packet stock status for the three source levels. `current-pi-wifi-crossover.json` holds the accepted nearby-Pi Wi-Fi bursts and restoration verification.
- `current-minus7-bracket-r1/bracket.json` holds the same-board stock → Keymind → stock bracket at −7 dBm, with hardware counts and packet status for D2 and E8.
- `current-minus7-bracket-reversed/bracket.json` holds the slot-reversed bracket and the verified Keymind app0 readback.
- `current-minus7-jtag-stage/crossover.json` holds the receive-margin debugger crossover at −7 dBm.
- `current-minus7-rearm-crossover/crossover.json` holds the runtime post-packet rearm comparison and its skip counter.
- `rx-window-current-minus7-abba-091759/crossover.json` at the archive root holds the eight normal and IRQ-only windows using the `1b37cf7a` diagnostic. It records chip counters, applied configuration, transmitter verification, and stock witness counts.
- `rx-stage-activity-minus7-092055/crossover.json` at the archive root holds the 100 counted −9 dBm probes and the separate margin check. `keymind-stage-activity-build/source.patch` holds the diagnostic source changes.
- `rx-passive-rssi-bracket-093205/passive-rssi.json` at the archive root holds all 96 raw SX1262 readings, slot and gain readbacks, and the passive stock witness observations.
- `rx-alternate-905525-093911/bracket.json` at the archive root holds the 80-probe stock and Keymind crossover on 905.525 MHz, with chip counts and packet status on both receivers.
- `rx-alternate-905525-minus9-101712/bracket.json` at the archive root holds the 80-probe reversed-slot repeat on 905.525 MHz at −9 dBm.
- `rx-matched-sx1262-stages-102108/stages.json` at the archive root holds all 148 counted transmissions, eight no-transmit controls, the receiver and witness packet status, cache measurements, and the initial power screen.
- `rx-sx1262-fifo-errors-102542/frames.json` at the archive root holds the 100 counted FIFO probes, the controlled instruction workload, capture-window cache counters, and bit disagreement by byte block. The archive also holds the diagnostic source patches and binary digests.
- `rx-jtag-alt-minus9-104247/crossover.json` at the archive root holds the 80-probe debugger comparison on 905.525 MHz, with separate debugger logs for the CPU and GPIO state in each window.
- `rx-sx1262-bit-pattern-105207/frames.json` at the archive root holds the exact XOR masks and flip directions for the 128-probe bit-level comparison. `pattern-summary.json` holds the derived lane and interleaver counts.
- `rx-advert-payload-pattern-111343/combined.json` at the archive root joins the first three name crossover arms and the separately booted closing arm from `rx-advert-payload-closing-112415/frames.json`. Both original evidence files retain their run and restoration status.
- `rx-advert-preamble-crossover-112911/frames.json` at the archive root holds the 64-probe preamble comparison, transmitted and received settings readback, and exact CRC masks. `pattern-summary.json` holds the grouped analysis.
- `rx-iram-hold-early-1152/hold.json` at the archive root holds the 80 accepted timed probes, per-core hold lengths, cache counts, and the two rejected windows. `summary.json` holds the grouped analysis and `keymind-v4-stage-lab-iram-hold-source.patch` holds the source changes.
- `rx-iram-flash-crossover-1203/hold.json` at the archive root holds the 180-probe flash instruction crossover. `summary.json` holds the grouped cache and receive counts and `keymind-v4-stage-lab-iram-flash-source.patch` holds the diagnostic changes.
- `rx-iram-trigger-crossover-1212/hold.json` at the archive root holds the 120-probe acquisition-triggered comparison. `summary.json` holds the grouped receive counts and hold lengths and `keymind-v4-stage-lab-iram-trigger-source.patch` holds the prototype.
- `rx-trigger-all-four-200-retry-1255/qualification.json` at the archive root holds the 200 accepted transmissions, six timing exclusions, stock reference digest, and per-board acquisition, CRC, and hold measurements.
- `rx-nibble-search-coverage-1314.json` at the archive root records the coverage calculation for the three FIFO traces with exact bit masks.
- `rx-crc-syndrome-simulation-1332.json` records the exact and incorrect matches when supplying the correct LoRa CRC syndrome for the 52 captured failures.
- `rx-crc-recovery-serial-1331` holds the 120-transmission recovery and seeded FIFO test, its offline recovery summary and the two full flash restoration logs.
- `rx-sx1262-registers-1345` holds the E8 register scan at packet completion and the independent checksums from the matching CF packets.
- `rx-sx1262-full-ram-1353` and `rx-sx1262-damaged-1404` hold the expanded SPI snapshots, detuned-packet follow-up and verified restoration logs. `keymind-stage-crcram-build/source.patch` holds the diagnostic source changes.
- `w12-crc-fifo-passive-1346/fifo.json` holds the 50 W12 measurements at four receiver offsets and the verified restoration status.
- `rx-sx1262-advert-recovery-1416` holds the 100-probe follow-up, validated clean copies, restoration logs and offline signature recovery counts. `rx-sx1262-advert-mask-replay-1423.json` holds the replay result for the 52 prior error masks.
- `rx-sx1262-advert-cpu-1433/benchmark.json` holds the three timing runs at each verified CPU clock and the original-image restore and readback results.
- `stock-traffic-power/stock-traffic-power.json`, `stock-active-espnow/stock-espnow.json`, and `stock-traffic-ble-refine/stock-traffic-ble.json` hold the wireless crossovers.
- `rf24-off-cachepace`, `rf24-off-spidrive`, `rf24-off-regulator`, `minus9-rearm-gains-off`, and `minus9-irq-wait-gains-off` hold the clock, radio, and scheduling follow-ups.

[Heltec V4 RX issue #29](https://github.com/mikecarper/MeshCore/issues/29).
