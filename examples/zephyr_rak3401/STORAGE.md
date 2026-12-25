# nRF52840 boards to prioritize for the S140 experiment

Start with **RAK3401 without a storage add-on** and **Heltec T096**.
Both use 1 MiB of internal flash for code, settings and update staging.
Size the replacement with no external storage and count the space needed
for recovery as well as the application.

## Hardware evidence

| Board | Evidence and exceptions |
| --- | --- |
| [RAK3401](../../variants/rak3401/variant.h#L157) | No onboard QSPI flash. The WisBlock SPI bus also serves the radio. A wired W25Q16 is optional. |
| [Heltec T096](https://heltec.org/project/t096) | The [V0.2 schematic](https://resource.heltec.cn/download/Mesh_Node_T096/Schematic/Mesh_Node_T096_V0.2.pdf) shows no external flash chip. QSPI is an MCU interface. |
| [RAK4631](../../variants/rak4631/variant.h#L181) | No onboard flash. [Supported add-ons](../../variants/rak4631/platformio.ini#L100) include RAK15001, wired W25Q16 and RAK15002 with microSD, depending on the build. |
| GAT562 [30S Mesh Kit](../../variants/gat562_30s_mesh_kit/variant.h#L207), [Mesh Tracker Pro](../../variants/gat562_mesh_tracker_pro/variant.h#L203), [Mesh EVB Pro](../../variants/gat562_mesh_evb_pro/variant.h#L193) | Each board definition explicitly says no onboard flash despite the flash macros. |
| Heltec T114 with or without display | [U9 is optional](../../docs/ota_nrf52_qspi.md#other-boards-and-roles). Stock firmware assumes the footprint is empty. |
| ThinkNode M3 | [Elecrow support](https://forum.elecrow.com/index.php?p=/discussion/28295/thinknode-m3-flash-memory) reports no external flash on either M3 version. |

## Firmware assumes internal storage

The [internal OTA profiles](../../tools/mota/nrf52_internal_bootloader_targets.txt)
also cover [Heltec T1](https://heltec.org/project/mesh-node-t1), original
MeshPocket, [RAK WisMesh Tag](https://store.rakwireless.com/products/wismesh-tag-meshtastic-gps-lora-tracker-ip66),
[MuziWorks R1 Neo](../../variants/muziworks_r1_neo/variant.h#L156), Keepteen LT1,
[MinewSemi ME25LS01](https://store.minewsemi.com/wp-content/uploads/2024/03/ME25LS01_LR1110_Datasheet_K_EN.pdf#page=5)
and ProMicro nRF52840 radio variants. Check the exact carrier and revision
before assuming a chip is absent. [MeshTower V2](../../variants/heltec_tower_v2/platformio.ini#L50)
falls back to internal flash without a usable card.

[RC52](../../variants/heltec_rc52/platformio.ini) and
[MeshPocket V2](../../variants/heltec_meshpocket_v2/platformio.ini) also
make no external storage assumption. They are outside that OTA allowlist.

**Counterexamples.** [T1000-E and MeshTracker X1](../../docs/ota_nrf52_qspi.md#check-and-reserve-storage)
have external flash even though certain OTA profiles stage internally.
[ThinkNode M4](https://static-cdn.elecrow.com/wiki/ThinkNode-M4_Power_Bank_LoRa_Device_with_Meshtastic_Function_Powered_By_nRF52840.html)
has 2 MB of external flash. A missing firmware driver cannot establish
whether a chip is fitted.
