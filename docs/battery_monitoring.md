<!-- meshcore-hosted-doc-link:start -->
<p class="meshcore-hosted-doc-link"><a href="https://mikecarper.github.io/MeshCore/battery_monitoring/">View this page on MeshCore Docs</a>.</p>
<!-- meshcore-hosted-doc-link:end -->

# Battery recovery by board

**Heltec V4.3** keeps GPIO37 high during low-battery sleep and checks the cell every minute. **Heltec V4.2** leaves GPIO37 low between hourly checks. The same firmware selects the revision from the radio front end. Display type and the FEM power setting do not select the battery circuit. V4 R8 has its own board definition.

This choice applies **after an automatic low-battery shutdown**. It does not turn on a cutoff, change normal power saving, or give a manual power-off an hourly alarm.

## Running on battery

Unless a row names a role, its defaults apply to all roles, including Companion.
Firmware compares the calibrated battery reading with these thresholds.
The Heltec V3 and standard V4 cutoffs are below the published battery input range.

| Board with a supported reader | Shut down below | Start at or above |
| --- | --- | --- |
| Heltec [V3](https://resource.heltec.cn/download/WiFi_LoRa_32_V3/datasheet/HTIT-WB32LA_V3.2.pdf) | **3.00 V** | **3.35 V** |
| Heltec [V4.2](https://resource.heltec.cn/download/WiFi_LoRa_32_V4/datasheet/WiFi_LoRa_32_V4.2.0.pdf), [V4.3](https://resource.heltec.cn/download/WiFi_LoRa_32_V4/datasheet/WiFi_LoRa_32_V4.3.1_Datasheet.pdf) | **3.10 V** | **3.35 V** |
| Heltec [V2](https://resource.heltec.cn/download/WiFi_LoRa_32/WiFi%20Lora32.pdf), [V4 R8](https://resource.heltec.cn/download/WiFi_LoRa_32_V4-R8/datasheet/WiFi_LoRa_32_V4R8.pdf), [Tracker V1.1](https://resource.heltec.cn/download/Wireless_Tracker/Wireless%20Tracker1.1.pdf) and [V2](https://resource.heltec.cn/download/Wireless_Tracker_V2/Wireless_Tracker_v2_Datasheet/Wireless%20Tracker%20v2.pdf) | **3.30 V** | **3.35 V** |
| Heltec [T096](https://resource.heltec.cn/download/Mesh_Node_T096/Datasheet/Mesh%20Node%20T096.pdf), [T114](https://resource.heltec.cn/download/Mesh_Node_T114/Datasheet.pdf), [RC32](https://resource.heltec.cn/download/RadioCore/RC32/datasheet/RC32-62/RC32-62_Datasheet.pdf), [RC52](https://resource.heltec.cn/download/RadioCore/RC52/datasheet/RC52-62_Datasheet_1.0.0.pdf), [Wireless Stick Lite V3](https://wiki.heltec.org/docs/devices/open-source-hardware/esp32-series/lora-32/wireless-stick-lite/) | **3.00 V** | **3.35 V** |
| Heltec [E213](https://resource.heltec.cn/download/HT-VME213/HT-VME213%20Datasheet.pdf), [E290](https://resource.heltec.cn/download/HT-VME290/HT-VME290-Datasheet.pdf), [T190](https://resource.heltec.cn/download/HT-VMT190/HT-VMT190%20Datasheet.pdf) and [Wireless Paper](https://resource.heltec.cn/download/Wireless_Paper/Wireless-Paper.pdf) | **3.00 V** | **3.35 V** |
| Seeed [MeshTracker X1 cell](https://files.seeedstudio.com/wiki/SenseCAP/MeshTrackerX1/Battry_Certification.zip) | **3.00 V** | **3.35 V** |
| LILYGO [T-Echo Card](https://raw.githubusercontent.com/Xinyuan-LilyGO/T-Echo-Card/main/project/T-Echo-Lite_V1.0.pdf) and [T-Echo Lite](https://raw.githubusercontent.com/Xinyuan-LilyGO/T-Echo-Lite/main/project/T-Echo-Lite_V1.0/T-Echo-Lite_V1.0.pdf), all roles | **3.10 V** | **3.35 V** |
| SenseCAP T1000-E, RAK WisMesh Tag, ThinkNode M3 and Heltec MeshPocket V1, Companion only | **3.10 V** | **3.35 V** |
| Other single-cell Repeater, Room Server, Sensor, Terminal Chat and standalone KISS | **2.95 V** fallback | **3.35 V** |
| Same roles on the two-cell T-Beam 1W | **5.90 V** | **6.70 V** |
| Other Companions, including KISS within Full Companion | Existing board and display defaults | Existing board and display defaults |

These are defaults. A valid saved policy takes precedence, including an explicit off setting. A selected LiFePO4 or custom profile remains in force. On boards without a usable battery input or a recovery backend, there is no automatic shutdown based on these values.

| Running service | When the cutoff sees a voltage |
| --- | --- |
| Repeater, Room Server and Sensor with automatic emergency power | **Every 30 seconds** from the existing emergency battery check. A sustained drop normally shuts down in 10–40 seconds. |
| Status, telemetry, management reports or battery forwarding | A fresh local sample can start confirmation immediately. A healthy reading postpones the routine check. |
| No other battery samples, including standalone KISS | **Every five minutes**. A sustained drop normally shuts down in 10 seconds to 5 minutes 10 seconds. |

The emergency mode threshold (5% remaining, resume at 7%) controls when the radio sleeps on a schedule. The voltage cutoff below shuts down the node until battery recovery. These are separate decisions.

1. A low reading starts a ten-second confirmation. The radio can keep working.
2. Take **ten additional ADC readings**, one per second. All eleven readings must be below the cutoff. Extra telemetry cannot accelerate the countdown. A recovered or invalid reading, or detected external power, cancels it. Missing a full one-second slot starts a new count on the next low sample.
3. Updates and other critical work may delay a reading. A short transmit dip that recovers during confirmation keeps the node running.

Startup is a separate check. The restart threshold keeps at least 50 mV per cell above the default cutoff. A Nordic hardware comparator can wake later or require VBUS if no rising crossing occurs. A timer-based node can take up to an hour to notice recovery. Charger, regulator and battery protection limits still apply.

### Why some thresholds are higher

The [V3 and V4.2 bench results](test-results/heltec_battery_input_2026-12-15.md) show how running voltage, cold starts and ADC readings can differ. V3 cold-started at a 2.97 V supply setting. V4.2 kept running at 3.00 V but only answered after a cold start at 3.10 V or higher. V4.3 shares the V4.2 firmware setting and was not bench-tested. V4 R8 has its own 3.30 V cutoff.

- **Heltec V3 and V4.** The power tables specify a 3.30 V minimum at the lithium input. The [V3](https://resource.heltec.cn/download/WiFi_LoRa_32_V3/schematic/WiFi_LoRa_32_V3.2_Schematic_Diagram.pdf), [V4.2](https://resource.heltec.cn/download/WiFi_LoRa_32_V4/Schematic/WiFi_LoRa_32_V4.2.pdf) and [V4.3](https://resource.heltec.cn/download/WiFi_LoRa_32_V4/Schematic/HTIT-WB32LAF_V4.3.pdf) schematics show 3.3 V linear regulators. V4 also powers the RF amplifier through a [TLV75733](https://www.ti.com/lit/ds/symlink/tlv757p.pdf). These regulators cannot boost a falling input. A radio can respond below 3.30 V while its rail sags under load. Espressif specifies [3.0–3.6 V at the ESP32-S3 itself](https://docs.espressif.com/projects/esp-hardware-design-guidelines/en/latest/esp32s3/schematic-checklist.html). A successful short-range reply does not establish weak-signal reception or rated transmit power.
- **T-Echo Card and Lite.** The schematics label VBAT as 3.7–4.2 V without specifying a shutdown trip point. All roles use a 3.10 V software cutoff. The Companion display uses the same ten-second confirmation through the board monitor. Operation near 3.10 V still needs hardware testing.
- **X1.** Page 12 of Seeed's IEC 62133-2 report for the JH 553147 cell lists 3.00 V as the discharge limit. The [T1000-E battery report](https://files.seeedstudio.com/Seeed_Certificate/documents_certificate/114993369-Battery-UN38.3.pdf) and [WisMesh Tag specifications](https://store.rakwireless.com/products/wismesh-tag-meshtastic-gps-lora-tracker-ip66) do not establish a lower discharge limit. Nominal cell voltage and USB input voltage cannot supply that value. The fallback is a firmware setting, not a cell safety rating.

## Check your node

- On supported ESP32 builds, run `get pwrmgt.monitor`. Use `set pwrmgt.monitor auto` for the choices below, or `set pwrmgt.monitor timer` to force hourly checks. A saved timer preference survives an update.
- Verify the battery reading against the pack before setting a [cutoff and recovery voltage](cli_commands.md#configure-esp32-battery-sleep-and-recovery). A built-in Companion display cutoff can shut the node down sooner. An external INA channel does not supply the cutoff reading.
- On nRF52840, see [battery protection](nrf52_power_management.md). The hardware and build select the wake method. Boards without a saved voltage policy use the fixed defaults on the first idle pass after calibration. They do not gain the nRF52 boot-lock commands.
- Keep hardware battery protection in place. Firmware sleep cannot disconnect every load, and a sleeping node cannot receive mesh commands.

## What the modes mean

| Mode | Behavior while the battery is low |
| --- | --- |
| **ULP held** | ESP32-S3 deep sleep with GPIO37 held digitally. The ultra-low-power coprocessor (ULP) reads ADC1 every 60 seconds. |
| **ULP direct** | Same interval with a permanently connected divider. No enable pin is driven. |
| **ULP pulse** | Same interval with a brief enable pulse on an RTC-capable pin. The divider is off between samples. |
| **Hourly** | ESP32 timer deep sleep. The CPU checks the board ADC after one hour and returns to sleep if still low. A fixed divider still draws current. |
| **Comparator** | nRF52840 SYSTEM OFF. LPCOMP watches the divided voltage continuously. A rising crossing or USB VBUS can wake the node. The analog crossing is set by the board reference and supply. Boot protection rechecks the configured voltage. |
| **Nordic hourly** | The divider is off between checks where switched. The CPU idles in System ON with the radio shut down. Every hour it takes the median of three readings. It reboots when recovered or when external power is detected. |
| **Nordic hourly + UI** | Non-Companion builds use the defaults above. Companion builds with the independent 3300 mV auto-shutdown setting also use hourly checks. UI recovery is at 3500 mV or external power, provided the board keeps the MCU powered. |
| **No recovery** | No automatic battery-wake path in this profile. A telemetry reading alone cannot restart the board. Existing manual shutdown and ordinary power saving stay as implemented. |

The ESP32 ULP requests a wake. The board driver confirms recovery with two calibrated readings before radio startup. A six-hour timer backs up the ULP. Invalid setup, a missing RTC memory reservation, a failed GPIO hold or an unusable raw threshold selects the one-hour retry. A failed check reuses the retained hardware choice without powering the radio for identification. An explicit reboot follows normal boot policy.

The Nordic RTC stops in [SYSTEM OFF](https://docs.nordicsemi.com/r/bundle/ps_nrf52840/page/power.html). Timed Nordic recovery uses the scheduler in at most ten-second slices for external power and watchdog service. ADC checks still happen only once per hour. Pending OTA trials retain their watchdog policy. A power latch that removes MCU power prevents further software checks.

## How the choices were made

**1 mAh/day is 41.7 µA average.** The estimates below cover the sleeping chip and the battery monitor. They are engineering estimates, **not measured whole-board consumption**. Regulators, the radio, displays, external storage, charging, leakage, and repeated false wakes can change the result. A dash means no reliable current estimate. Unknown direct dividers default to hourly on supported ESP32 targets. Where no recovery driver exists, the table states the missing piece.

- A fixed divider draws `V / (Rtop + Rbottom)`. Multiply µA by 0.024 for mAh/day. Estimates use 4.2 V per cell, 8.4 V for the T-Beam 1W. A switched divider only draws its enabled current during the pulse or hold.
- The [ESP32-S3 datasheet](https://documentation.espressif.com/esp32_s3_datasheet_en.pdf#page=68) gives 18 µA for a monitored touch example. We use that as a planning allowance, not an ADC specification. Add 0.014 mAh/day for four assumed 250 ms backup wakes at 50 mA. The resulting baseline is 0.446 mAh/day. A 200 kΩ input adds 0.504 mAh/day, leaving little margin.
- The [classic ESP32 datasheet](https://www.espressif.com/sites/default/files/documentation/esp32_datasheet_en.pdf#page=30) gives 10 µA at rest and 100 µA at 1% ULP duty. A linear estimate at 0.05% rounds to 15 µA. With the same backup allowance the baseline is 0.374 mAh/day.
- For [RTC GPIO](https://docs.espressif.com/projects/esp-idf/en/stable/esp32s3/api-reference/peripherals/gpio.html) pulses, 3.5 mA for 30 ms every minute adds 0.042 mAh/day. This is an example load for uncharacterized switched inputs. Hourly CPU checks at 50 mA for 250 ms add 0.083 mAh/day to the applicable sleep and divider load. Changing the check interval cannot switch off a hardwired divider.
- [Nordic's sleep table](https://docs.nordicsemi.com/r/bundle/ps_nrf52840/page/_tmp/nrf52840/autodita/current/parameters.i_sleep.html) gives 0.86 µA typical for LPCOMP wake without RAM retention, about 0.021 mAh/day before the divider. The timed System ON path has a different cost that depends on the RTOS and active peripherals.

### Two revision splits

On [V4.2](https://resource.heltec.cn/download/WiFi_LoRa_32_V4/Schematic/WiFi_LoRa_32_V4.2.pdf), R25 is 1 kΩ. At 3.3 V with an assumed 0.7 V base drop, the base alone draws about 2.6 mA. Including the 10 kΩ control path and 390 + 100 kΩ divider gives about **70 mAh/day** held high. On [V4.3](https://resource.heltec.cn/download/WiFi_LoRa_32_V4/Schematic/HTIT-WB32LAF_V4.3.pdf) the control resistors are 10 MΩ. The divider plus control draws about **0.18 mAh/day** at 3.3 V. With the chip allowance and a full cell the estimate is **0.68 mAh/day**. GPIO37 is outside the RTC GPIO range. It stays high throughout V4.3 monitoring, then goes low on timer fallback and normal operation between reads.

The [T114 V2.0](https://resource.heltec.cn/download/Mesh_Node_T114/MeshNode-T114_V2.0_SCH(2).pdf) and [T114 V2.1](https://resource.heltec.cn/download/Mesh_Node_T114/schematic/MeshNode-T114_V2.1.pdf) share one target. V2.0 has R9 = 1 kΩ and R25 = 10 kΩ. V2.1 uses 10 MΩ for both. Before enabling a continuous load, the firmware checks whether the control pin follows the [nRF52840 weak pulls](https://docs.nordicsemi.com/r/bundle/ps_nrf52840/page/gpio.html) in both directions three times. Any failed sample selects hourly recovery. This is an electrical inference. Verify it on actual boards before relying on unattended recovery.

## Board index

Search for the name under `variants/`. Rows cover the build profiles, including shared drivers and maintenance images. The estimate column is **mAh/day for the indicated monitored path**, or the cost of keeping the circuit enabled when marked “held”. A linked circuit is the reference revision. Check carrier wiring on modular boards. ESP32 numbers are GPIO numbers. Nordic numbers are the driver’s pin identifiers unless labeled AIN or P0.

### ESP32-S3

| Board profile | Recovery | mAh/day | Circuit and constraints |
| --- | --- | --- | --- |
| `heltec_v4` | V4.3 · ULP held | 0.68 | [GPIO1, GPIO37 high](https://resource.heltec.cn/download/WiFi_LoRa_32_V4/Schematic/HTIT-WB32LAF_V4.3.pdf). KCT8103L front end. |
| `heltec_v4` | V4.2 · Hourly | 70 held | [GPIO1, GPIO37 low between reads](https://resource.heltec.cn/download/WiFi_LoRa_32_V4/Schematic/WiFi_LoRa_32_V4.2.pdf). GC1109 or unidentified front end. |
| `heltec_v4_r8` | ULP direct | 0.65 | [GPIO1, 390 + 100 kΩ](https://resource.heltec.cn/download/WiFi_LoRa_32_V4-R8/Schematic/HTIT-WBR8H_V4.3.2.pdf). Separate R8 design. Leave GPIO37 alone. |
| `heltec_v3` | Hourly | 70 held on V3.2 | [GPIO1, GPIO37](https://resource.heltec.cn/download/WiFi_LoRa_32_V3/schematic/WiFi_LoRa_32_V3.2_Schematic_Diagram.pdf). V3 and WSL3 share the driver. Retain detected polarity. |
| `heltec_e213` | Hourly | over 60 held | [Vision Master E213](https://resource.heltec.cn/download/HT-VME213/HT-VME213_Schematic_Diagram_V1.0.pdf). GPIO7 with digital gate 46, 1 kΩ drive. |
| `heltec_e290` | Hourly | over 60 held | [Vision Master E290](https://resource.heltec.cn/download/HT-VME290/HT-VME290_Schematic_Diagram_V0.3.1.pdf). GPIO7 with digital gate 46, 1 kΩ drive. |
| `heltec_t190` | Hourly | over 7 held | [Vision Master T190](https://resource.heltec.cn/download/HT-VMT190/HT-VMT90%20Schematic%20Diagram.pdf). GPIO6 with digital gate 46 and 10 kΩ control path. |
| `heltec_wireless_paper` | Hourly | — | [GPIO20 and gate 19](https://resource.heltec.cn/download/Wireless_Paper/Wireless_Paper_V0.4_Schematic_Diagram.pdf). ADC2 cannot use this ADC1 program. |
| `heltec_rc32` | ULP pulse | 0.49 example | [GPIO7, gate 15](https://resource.heltec.cn/download/RadioCore/RC32/schematic/RC32/RC32_V1.0.PDF). A 1 kΩ drive makes a continuous hold expensive. Pulse only during conversion. |
| `heltec_tracker` | ULP pulse | 0.49 example | [Wireless Tracker](https://resource.heltec.cn/download/Wireless_Tracker/Wireless%20Tracker1.1.pdf). GPIO1 and RTC gate 2 with detected polarity. Drive current unverified. |
| `heltec_tracker_v2` | V1.1 · ULP pulse | 0.49 example | [V1.1 build](https://resource.heltec.cn/download/Wireless_Tracker/Wireless%20Tracker1.1.pdf). GPIO1 and gate 2. The V1.1 build has its own flags. |
| `heltec_tracker_v2` | V2 · ULP pulse | 0.45 | [V2.3 reference](https://resource.heltec.cn/download/Wireless_Tracker_V2/Schematic/HTIT-Tracker-FEM_V2.3.pdf). GPIO1, gate 2, 10 MΩ controls and 490 kΩ divider. |
| `meshnology_w12` | ULP pulse | 0.49 example | GPIO1 and gate 2. The driver pulses high. Drive current unverified. |
| `lilygo_t3s3` | ULP direct | 0.95 | [T3-S3](https://raw.githubusercontent.com/Xinyuan-LilyGO/LilyGo-LoRa-Series/HEAD/schematic/T3_S3_V1.3.pdf), GPIO1, 100 + 100 kΩ. |
| `lilygo_t3s3_sx1276` | ULP direct | 0.95 | [T3-S3 SX1276](https://raw.githubusercontent.com/Xinyuan-LilyGO/LilyGo-LoRa-Series/HEAD/schematic/T3_S3_V1.1.pdf), GPIO1. Same divider assumption. |
| `lilygo_t3s3_universal` | ULP direct | 0.95 | [T3-S3 universal](https://raw.githubusercontent.com/Xinyuan-LilyGO/LilyGo-LoRa-Series/HEAD/schematic/T3_S3_V1.3.pdf), GPIO1. Radio selection does not change the divider. |
| `lilygo_tbeam_1w` | ULP direct | 0.89 | [GPIO4, 300 + 150 kΩ](https://raw.githubusercontent.com/Xinyuan-LilyGO/LilyGo-LoRa-Series/HEAD/schematic/T-Beam_1W_V1.1.pdf). Two cells, use pack voltage. |
| `lilygo_tdeck` | ULP direct | 0.95 | [GPIO4, 100 + 100 kΩ](https://raw.githubusercontent.com/Xinyuan-LilyGO/T-Deck/HEAD/schematic/schematic.pdf). Verify the installed board revision. |
| `m5stack_cardputer_adv` | ULP direct | 0.95 | [GPIO10, 100 + 100 kΩ](https://m5stack-doc.oss-cn-shenzhen.aliyuncs.com/1178/Sch_M5CardputerAdv_v1.0_2025_06_20_17_19_58.pdf). The board ADC is the reference. |
| `rak3112` | ULP direct | 0.49 | GPIO1. [RAK19007](https://images.docs.rakwireless.com/wisblock/rak19007/datasheet/power-schematic.png) has 1 + 1.5 MΩ. The reader does not switch GPIO36. Verify other bases. |
| `ebyte_eora_s3` | Hourly | — | GPIO1 is configured. The divider load is unverified. |
| `thinknode_m2` | Hourly | — | GPIO17 is ADC2. |
| `thinknode_m5` | Hourly | — | GPIO8 is ADC1. The calibration ratio does not establish divider current. |
| `thinknode_m9` | Hourly | — | GPIO13 is ADC2. |
| `xiao_s3` | Hourly | — | [D0, GPIO1](https://files.seeedstudio.com/wiki/SeeedStudio-XIAO-ESP32S3/new-res/202003751_XIAO%20ESP32S3_v1.4_SCH_260226.pdf.pdf). Check external divider wiring. A bare input is insufficient. |
| `xiao_s3_wio` | Hourly | — | [D0, GPIO1](https://files.seeedstudio.com/wiki/SeeedStudio-XIAO-ESP32S3/new-res/202003751_XIAO%20ESP32S3_v1.4_SCH_260226.pdf.pdf). Check the specific Wio carrier and divider. |
| `dfrobot_lorawan_esp32s3` | No recovery | — | No battery ADC selected by this board driver. |
| `lilygo_tbeam_supreme_SX1262` | No recovery | — | AXP power management IC requires initialization and I²C before a reading. |
| `lilygo_teth_elite` | No recovery | — | Ethernet driver has no battery ADC assigned. |
| `lilygo_tlora_pager` | No recovery | — | I²C gauge register 0x08 needs an initialized bus. |
| `mke_s3` | No recovery | — | No battery ADC declared. A UI cutoff cannot act on the default zero reading. |
| `nibble_screen_connect` | No recovery | — | Screen profile has no battery ADC assigned. |
| `nibble_zero_connect` | No recovery | — | Zero profile has no battery ADC assigned. |
| `sensecap_indicator-espnow` | No recovery | — | Indicator ESP-NOW profile has no battery ADC. |
| `station_g2` | No recovery | — | The G2 driver returns zero for battery voltage. |
| `station_g3_esp32` | No recovery | — | The G3 driver returns zero for battery voltage. |
| `thinknode_m7` | No recovery | — | No pack ADC in the Ethernet board driver. |
| `waveshare_esp32s3_lr1121` | No recovery | — | Neither radio profile declares a battery ADC. |
| `wio-tracker-l2` | No recovery | — | External ADS converter and I/O expander require initialization. No ADC1 input. |

### Classic ESP32

| Board profile | Recovery | mAh/day | Circuit and constraints |
| --- | --- | --- | --- |
| `lilygo_tlora_v2_1` | ULP direct | 0.88 | [T3 V1.6.1 circuit](https://raw.githubusercontent.com/Xinyuan-LilyGO/LilyGo-LoRa-Series/HEAD/schematic/T3_V1.6.1.pdf). GPIO35, 100 + 100 kΩ. |
| `heltec_v2` | Hourly | — | Driver reads GPIO37. [V2.0](https://resource.heltec.cn/download/WiFi_LoRa_32/V2/WIFI_LoRa_32_V2%28868-915%29.PDF) shows GPIO13 and [V2.1](https://resource.heltec.cn/download/WiFi_LoRa_32/V2.1/WiFi_LoRa_32_V2.1%28433%2C470-510%29.PDF) shows GPIO37 with a GPIO21 switch. Verify the reading before enabling. No inferred GPIO21 drive. |
| `generic-e22` | Hourly | — | GPIO35. The custom carrier sets the load. |
| `generic_e22_universal` | Hourly | — | GPIO35. Radio auto-detection cannot identify an external divider. |
| `meshadventurer` | Hourly | — | GPIO35 in software. [V1 drawing](https://raw.githubusercontent.com/chrismyers2000/MeshAdventurer/HEAD/Schematic/MeshAdventurer%20V1%20Schematic.pdf) does not establish a connected battery divider. |
| `meshadventurer_universal` | Hourly | — | Same [GPIO35 wiring check](https://raw.githubusercontent.com/chrismyers2000/MeshAdventurer/HEAD/Schematic/MeshAdventurer%20V1%20Schematic.pdf) for the universal radio profile. |
| `lilygo_tbeam_SX1262` | No recovery | — | AXP power management IC on I²C. No independent ADC pin. |
| `lilygo_tbeam_SX1276` | No recovery | — | AXP power management IC on I²C. No independent ADC pin. |
| `lilygo_tbeam_universal` | No recovery | — | The selected AXP requires the running PMU driver. |
| `geprc_linkflow_900` | No recovery | — | External transmitter module with no assigned battery input. |

### ESP32-C3

| Board profile | Recovery | mAh/day | Circuit and constraints |
| --- | --- | --- | --- |
| `heltec_ct62` | Hourly | — | GPIO2, carrier-dependent. C3 has no ULP FSM. |
| `tenstar_c3` | Hourly | — | GPIO1, uses the XIAO C3 driver. Check the divider on the carrier. |
| `tenstar_c3_universal` | Hourly | — | GPIO1, same checks for the universal profile. |
| `xiao_c3` | Hourly | — | D0. Verify the sense wiring. The C3 uses the timer. |
| `generic_espnow` | No recovery | — | No battery ADC in the ESP-NOW profile. |

### ESP32-C6

| Board profile | Recovery | mAh/day | Circuit and constraints |
| --- | --- | --- | --- |
| `lilygo_tlora_c6` | No recovery | — | The [T3-C6](https://raw.githubusercontent.com/Xinyuan-LilyGO/LilyGo-LoRa-Series/HEAD/schematic/T3-C6_V1.0.pdf) build has no configured pack reader. The C6 low-power core needs a different program. |
| `m5stack_unit_c6l` | No recovery | — | No battery ADC in the Unit C6L driver. |
| `xiao_c6` | No recovery | — | No battery ADC assigned on the XIAO C6 carrier profile. |

### nRF52840

| Board profile | Recovery | mAh/day | Circuit and constraints |
| --- | --- | --- | --- |
| `heltec_t096` | Comparator | 0.25 | [AIN1, gate 47](https://resource.heltec.cn/download/Mesh_Node_T096/Schematic/Mesh_Node_T096_V0.2.pdf). 390 + 100 kΩ and 10 MΩ controls. Default startup 3350 mV. |
| `heltec_tower_v2` | Comparator | 0.25 | [MeshTower V2](https://resource.heltec.cn/download/MeshTower-V2/schematic/MeshTower_V2_Partial_Reference_Circuit.pdf). AIN2, P0.21 gate, high-value controls. Companion startup 3100 mV. |
| `heltec_t114` | V2.1 · Comparator | 0.25 | [AIN2, gate 6](https://resource.heltec.cn/download/Mesh_Node_T114/schematic/MeshNode-T114_V2.1.pdf). Use only after the high-impedance check passes. Default startup 3350 mV. |
| `heltec_t114` | V2.0 · Nordic hourly | over 60 held | [AIN2, gate 6](https://resource.heltec.cn/download/Mesh_Node_T114/MeshNode-T114_V2.0_SCH(2).pdf). Keep the 1 kΩ drive off. Also used for ambiguous readings. Default startup 3350 mV. |
| `heltec_t1` | Nordic hourly | over 60 held | [AIN3, P0.11](https://resource.heltec.cn/download/Mesh_Node_T1/schematic/Mesh_Node_T1_V1.0.pdf). R7 is 1 kΩ. Companion startup 3100 mV. |
| `heltec_rcc6` | On demand | Unmeasured | [GPIO6, gate GPIO5](../variants/heltec_rcc6/heltec_rcc6.cpp). Gate high during sampling, low between reads. |
| `heltec_rc52` | Nordic hourly | over 60 held | [AIN7, P0.04](https://resource.heltec.cn/download/RadioCore/RC52/schematic/RC52-L62_V1.0.pdf). R15 is 1 kΩ. Default startup 3350 mV. |
| `gat562_30s_mesh_kit` | Comparator | 0.06 | [30S kit](https://raw.githubusercontent.com/gat-iot/GAT562-family/HEAD/GAT562%2030S%20Mesh%20KIT%20V1.1%20SCH.pdf), AIN3, 1 + 1.5 MΩ. Companion startup 3300 mV. |
| `gat562_mesh_evb_pro` | Comparator | 0.06 | [EVB Pro](https://raw.githubusercontent.com/gat-iot/GAT562-family/HEAD/GAT562%20Mesh%20EVB%20PRO%20V1.0%20SCH.pdf), AIN3, 1 + 1.5 MΩ. Companion startup 3300 mV. |
| `gat562_mesh_tracker_pro` | Comparator | 0.06 | [Tracker Pro](https://raw.githubusercontent.com/gat-iot/GAT562-family/HEAD/GAT562%20Mesh%20Tracker%20Pro%20SCH.pdf), AIN3, 1 + 1.5 MΩ. Companion startup 3300 mV. |
| `gat562_mesh_watch13` | Comparator | 0.06 | [Watch13](https://raw.githubusercontent.com/gat-iot/GAT562-family/HEAD/GAT562%20Mesh%20Watch13%20V1.0%20SCH.pdf), AIN3, 1 + 1.5 MΩ. Companion startup 3300 mV. |
| `rak3401` | Comparator | 0.06 on reference base | AIN3, [RAK19007](https://images.docs.rakwireless.com/wisblock/rak19007/datasheet/power-schematic.png) 1 + 1.5 MΩ. Companion startup 3300 mV. Check the actual base. |
| `rak4631` | Comparator | 0.06 on reference base | AIN3, [RAK19007](https://images.docs.rakwireless.com/wisblock/rak19007/datasheet/power-schematic.png) 1 + 1.5 MΩ. Companion startup 3300 mV. A retained storage rail can add load. |
| `muzi_base` | Comparator | 0.06 | [Base Duo](https://cdn.shopify.com/s/files/1/0657/6973/4201/files/Base_Duo_Schematic_Rev01.pdf?v=1766439439), AIN7, 806 kΩ + 1.5 MΩ. Companion startup 3100 mV. |
| `xiao_nrf52` | Comparator | 0.09 | [XIAO nRF52840](https://files.seeedstudio.com/wiki/XIAO-BLE/Res/260828_XIAO_nRF52840.pdf), AIN7, 1 MΩ + 510 kΩ. Keep VBAT_ENABLE low for charging. Companion startup 3300 mV. |
| `sensecap_solar` | Comparator | — | Existing AIN7 monitor with VBAT_ENABLE low. Preserve the board's charging state. Divider current unverified. Companion startup 3300 mV. |
| `muziworks_r1_neo` | Nordic hourly | — | Pin 31. Keep the DCDC latch on during automatic recovery. Manual off releases it. Companion boot lock defaults to off. |
| `lilygo_techo` | Nordic hourly + UI | — | T-Echo, pin 4, 2× conversion. Divider resistance unknown. Peripheral power goes low where defined. |
| `lilygo_techo_card` | Nordic hourly | — | T-Echo Card, pin 2 and gate 31. Power enable goes low at shutdown. |
| `lilygo_techo_lite` | Nordic hourly | — | T-Echo Lite, P0.02 with P0.31 switched for a reading. Check the power latch. |
| `thinknode_m1` | Nordic hourly + UI | — | Pin 4 and 2× conversion. No configured comparator reference. |
| `thinknode_m6` | Nordic hourly + UI | — | Pin 28 with gate 11. The driver also checks USB and solar charging. |
| `thinknode_m8` | Nordic hourly + UI | — | Pin 4 and ADC_EN 40. Power enable goes low at shutdown. |
| `heltec_mesh_solar` | No recovery | — | BQ4050 battery data and an external watchdog require the board service loop. |
| `heltec_meshpocket_v2` | No recovery | — | The power-bank controller and fuel gauge supply a status snapshot. No independent voltage wake configured. |
| `mesh_pocket` | Nordic hourly | — | Original MeshPocket, pin 29 and gate 34. |
| `ikoka_handheld_nrf` | Nordic hourly | — | Pin 32 with active-low VBAT_ENABLE 14. No validated comparator path. |
| `ikoka_nano_nrf` | Nordic hourly | — | Pin 32 and enable 14. Use the Nano ADC reader. |
| `ikoka_stick_nrf` | Nordic hourly | — | Pin 32 and enable 14. Use the Stick ADC reader. |
| `keepteen_lt1` | Nordic hourly | — | Pin 31 with averaged ADC readings. |
| `lilygo_t_impulse_plus` | Nordic hourly | — | P0.05 and control P0.25. Reader waits 100 ms. |
| `meshtiny` | Nordic hourly | — | Pin 5 and 1.73× conversion. Divider and comparator path unverified. |
| `meshtracker_x1` | Nordic hourly | — | Pin 2 and gate 38. Disable the divider after each reading. |
| `minewsemi_me25ls01` | Nordic hourly | — | Pin 31. The carrier determines the divider. |
| `nano_g2_ultra` | Nordic hourly | — | Pin 2, 2× conversion. No configured comparator path. |
| `pca10056` | No recovery | N/A | The DK has no battery divider assigned. Its SD06 receiver reports zero. |
| `promicro` | Nordic hourly | — | Driver pin 17. Confirm the carrier and ADC mapping. |
| `rak_wismesh_tag` | Nordic hourly | — | Pin 5. The dedicated tag build uses the ADC without a saved boot policy. |
| `t1000-e` | Nordic hourly | — | Pin 2. The reader switches the 3.3 V rail for each reading. |
| `thinknode_m3` | Nordic hourly | — | Pin 5, 2.4 V ADC reference. |
| `thinknode_m4` | No recovery | — | Battery voltage arrives over a serial interface. No autonomous ADC path. |
| `wio-tracker-l1` | Nordic hourly | — | L1 reader on driver pin 16. No calibrated comparator reference. |
| `wio-tracker-l1-1w` | Nordic hourly | — | 1 W build has its own L1 driver on pin 16. |
| `wio-tracker-l1-eink` | Nordic hourly | — | Uses the L1 pin 16 reader with the E-Ink profile. |
| `wio_wm1110` | Nordic hourly | — | Pin 31 with 2× conversion. |

### RP2040 and RP2350

| Board profile | Recovery | mAh/day | Circuit and constraints |
| --- | --- | --- | --- |
| `rak11310` | RP2040 · No recovery | — | Pin 26 on the WisBlock carrier. Telemetry only. |
| `rpi_picow` | RP2040 · No recovery | — | Pico W driver samples GPIO26. Check custom wiring. No timed cutoff hook. |
| `rpi_picow` | RP2350 · No recovery | — | Pico 2 W shares the GPIO26 reader. No timed cutoff hook. |
| `waveshare_rp2040_lora` | RP2040 · No recovery | — | GPIO28, 3× conversion. No automatic sleep and restart path. |
| `xiao_rp2040` | RP2040 · No recovery | — | GPIO26, 3× conversion. Requires a carrier divider. No automatic wake. |

### STM32WL

| Board profile | Recovery | mAh/day | Circuit and constraints |
| --- | --- | --- | --- |
| `lilygo_t3_stm32` | WL55 · No recovery | — | The generic STM32 battery reader returns zero. |
| `nucleo_wl55jc` | WL55 · No recovery | — | The Nucleo battery reader returns zero. |
| `rak3x72` | WLE5 · No recovery | — | A0 on the carrier. The STM32 shutdown path has no recovery alarm. |
| `tiny_relay` | WLE5 · No recovery | — | A0. No low-voltage recovery alarm in the relay build. |
| `wio-e5-dev` | WLE5 · No recovery | — | A3 returns raw ADC counts. Do not treat those as calibrated millivolts. |
| `wio-e5-mini` | WLE5 · No recovery | — | A3 with conversion. No recovery alarm in the STM32 driver. |

### Shared and maintenance profiles

| Board profile | Recovery | mAh/day | Circuit and constraints |
| --- | --- | --- | --- |
| `e22_m33s` | Host dependent | — | External radio module profile. The host CPU and its battery input determine recovery. |
| `esp32_partition_migrator` | Maintenance only | — | Classic ESP32, S3 and C3 partition utilities have no normal radio runtime or cutoff. |

## Verify a board

1. Check the hardware revision, the ADC wiring and the measured voltage. The [board definitions](https://github.com/mikecarper/MeshCore/tree/keymindCascade/variants) identify the active pins and roles. On a custom carrier, the resistor ratio alone cannot establish current.
2. With a current-limited bench supply and a known voltage reading, test automatic cutoff on battery power. Measure current through a full check interval. Include timer wakes and any retained rails when estimating total daily drain.
3. On V4.3 check for `ULP 60s GPIO37 held`. On V4.2 expect `timer 1h`. Confirm GPIO37 is inactive after recovery and after a forced timer selection. Do not use the R8 memory pins for this test.
4. Raise the supply above the recovery point. Confirm the node returns to service, then check that manual shutdown stays off. On Nordic comparator boards allow for the fixed hardware threshold. On T114 check both resistor networks.

The firmware tests simulate wake decisions, GPIO retention, ADC thresholds and fallback. They do not measure battery current or verify revision detection on physical samples.
