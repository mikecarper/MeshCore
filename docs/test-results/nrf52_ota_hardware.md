<!-- meshcore-hosted-doc-link:start -->
<p class="meshcore-hosted-doc-link"><a href="https://mikecarper.github.io/MeshCore/test-results/nrf52_ota_hardware/">View this page on MeshCore Docs</a>.</p>
<!-- meshcore-hosted-doc-link:end -->

# nRF52 OTA hardware references

The [board table](../ota_nrf52_qspi.md#nrf52-application-ota-storage-and-s140)
lists the firmware choices. This audit separates the installed memory,
the bootloader needed to apply an update and the available application roles.
No hardware was flashed for these checks.

## Board-specific QSPI applications

The [OTAFIX 2.4.13-preview.1 release](https://github.com/mikecarper/Adafruit_nRF52_Bootloader_OTAFIX/releases/tag/v0.11.0-OTAFIX2.4.13-preview.1)
includes loaders for T-Echo Card, T-Impulse Plus, Muzi Base and Nano G2 Ultra.
The application release uses the ordinary Full and Reduced profiles. The
bootloader downloads remain separate. The firmware does not overwrite a
stock bootloader when installing these applications.

Each of the four published ZIPs matched its pinned SHA-256 and board
metadata. A host check of the firmware guard against all five expected
board names accepted the four correct pairs and refused the 16 mismatches.
It rejected a corrupted copy of each loader. These checks establish file
compatibility. A physical transfer, power cycle and application restart are
still untested.

## Where the manufacturer documents the flash

| Hardware | Findings and next step |
| --- | --- |
| GAT562 Mesh Watch13 V1.0 | The [manufacturer schematic](https://github.com/gat-iot/GAT562-family/blob/main/GAT562%20Mesh%20Watch13%20V1.0%20SCH.pdf) shows W25Q16JVUXIQ (16 Mbit, 2 MiB) and six QSPI signals. The board-specific loader uses the same wiring. Its P1.04 drives a motor. Using a different GAT562 loader could drive the motor as an LED. |
| MeshTiny MT001 | [MTools specifies](https://shop.mtoolstec.com/product/meshtiny) IS25LP080D (8 Mbit, 1 MiB). Its [factory bootloader procedure](https://shop.mtoolstec.com/bootloader-update-on-meshtiny.html) identifies the MT001. The loader's flash pins differ from Watch13. |
| ThinkNode M8 | [Elecrow lists 3 MB total](https://elecrow.com/wiki/ThinkNode_M8_Meshtastic_Wearable_Watch_with_1.54inch_E-Ink_Display.html). The [V0.3 port](https://github.com/meshtastic/firmware/pull/11226) confirms the [flash pin assignments](https://github.com/meshtastic/firmware/blob/develop/variants/nrf52840/ELECROW-ThinkNode-M8/variant.h). [Elecrow's M8 repository](https://github.com/Elecrow-RD/ThinkNode_M8_Meshtastic_Wearable_Watch_with_1.54inch_E-Ink) was empty at review. A factory bootloader image or the factory USB VID/PID and INFO_UF2.TXT board string are still needed. The M1 button pin controls the M8 display. |
| ThinkNode M4 | [Elecrow specifies the additional flash](https://static-cdn.elecrow.com/wiki/ThinkNode-M4_Power_Bank_LoRa_Device_with_Meshtastic_Function_Powered_By_nRF52840.html). Its [factory firmware](https://github.com/Elecrow-RD/ThinkNode_M4_Power_Bank_LoRa_Device_with_LoRa_Tracker_Function_Powered_By_nRF52840/tree/78f757d324c95a8759f550e06cfe0af2ac0a99f2/factory_firmware) is an application UF2. The [M4 board port](https://github.com/meshcore-dev/MeshCore/pull/3463) does not define a usable QSPI map. The repeater and room server use internal flash for development tests. The six flash connections, power control and factory loader identity are still needed for external OTA. There is no verified loader upgrade path. |

Watch13 and MeshTiny each have Full and Reduced repeater, room server
and sensor builds. Companion and KISS retain their original layouts.
For raw OTA staging, the application and loader use these physical pins.

| Board | SCK | CS | IO0 | IO1 | IO2 | IO3 |
| --- | --- | --- | --- | --- | --- | --- |
| Watch13 | 3 | 26 | 30 | 29 | 28 | 2 |
| MeshTiny | 3 | 22 | 27 | 29 | 21 | 2 |

Verify the JEDEC capacity on hardware. Back up any existing user data
before dedicating the chip to OTA staging.

## Boards with an internal storage path

- **Heltec Mesh Solar**. The [datasheet, pages 6 and 10](https://resource.heltec.cn/download/MeshSolar/datasheet/MeshSolar_V1.0.0.pdf)
  assigns GPIO35 to battery shutdown and lists 1 MB ROM. The
  [carrier pin map](https://resource.heltec.cn/download/MeshSolar/Pin_map/MeshSolar_pinmap.jpg)
  and [Arduino variant](https://github.com/HelTecAutomation/Heltec_nRF52/blob/b69d5fb6cc497555047467a36e7a256aa1b6bd56/variants/HT-n5262-solar/variant.h)
  conflict over signal assignments. The [module schematic](https://resource.heltec.cn/download/HT-N5262M/HT-N5262M_Schematic_Diagram.pdf)
  cannot establish carrier flash wiring. The published Solar preview uses
  internal flash and avoids those GPIOs. Confirm watchdog operation during DFU.
- **Heltec MeshPocket V2.1.0**. The [schematic](https://resource.heltec.cn/download/MeshPocket_V2/schematic_diagram/MeshPocket_V2.1.0_Schematic.pdf)
  shows no separate OTA NOR. The [board variant](https://github.com/HelTecAutomation/Heltec_nRF52/blob/b69d5fb6cc497555047467a36e7a256aa1b6bd56/variants/HT-mesh-pocket-v2/variant.h)
  uses the V2 pin assignments. Check USB data switching, power-bank
  operation and bootloader handoff on V2 hardware.
- **Heltec RadioCore RC52**. The [board pin map](https://github.com/HelTecAutomation/RadioCore_Library/blob/main/src/boards/heltec_rc52.h)
  and [Arduino variant](https://github.com/HelTecAutomation/Heltec_nRF52/blob/b69d5fb6cc497555047467a36e7a256aa1b6bd56/variants/heltec_rc52/variant.h)
  provide the application and button pins. No onboard QSPI chip is specified.
  Check USB and BLE entry with and without the display.
- **Wio-WM1110 Dev Kit**. [Seeed lists 1 MB flash and 256 KB RAM](https://wiki.seeedstudio.com/Wio-WM1110_Dev_Kit/Introduction/)
  and [documents J-Link/SWD installation](https://wiki.seeedstudio.com/Get_Started_with_Wio-WM1110_Dev_Kit/).
  The development profile uses the UART bridge for the console and
  [a combined SWD image](../nrf52_embedded_bootloader.md#wio-wm1110-dev-kit-first-install)
  for first installation. Verify SWD, UART, BLE DFU and S140 recovery on the
  SDK carrier. The Tracker 1110 uses another carrier.

[Heltec's board definitions](https://github.com/HelTecAutomation/Heltec_nRF52/blob/b69d5fb6cc497555047467a36e7a256aa1b6bd56/boards.txt)
list S140 6.1.1 and the same DFU USB ID, 239A:0071, for Mesh Solar, MeshPocket
V2 and RC52. These boards need distinct bootloader images despite the shared
ID. Do not select a bootloader by its USB ID alone. The three internal
[development profiles](../nrf52_embedded_bootloader.md#heltec-internal-flash-builds)
support compression and removal in the standard repeater and room server.
Each uses a board-specific S140 return package.

## Local bootloader checks

The five source targets below built with Arm GNU 15.3 and an explicit
OTAFIX test version. The host reader verified each image's CRC, device
name, application base (`0x26000`) and storage flags. These test images
are excluded from the application archive.

All twelve Watch13 and MeshTiny application builds passed the firmware
checks. The host storage guard accepted only the corresponding QSPI
loader for each board. It refused the other QSPI loader, each of the
three internal loaders and a corrupted copy of the correct loader.

| Board | Loader name | Storage marker |
| --- | --- | --- |
| Mesh Solar | `SOLARINT_DFU` | `0x0A`, internal |
| MeshPocket V2 | `MESH_PKT_V2_OTA` | `0x0A`, internal |
| RadioCore RC52 | `RC52_DFU` | `0x0A`, internal |
| GAT562 Mesh Watch13 | `GATW13_DFU` | `0x0E`, QSPI |
| MeshTiny MT001 | `MT001_DFU` | `0x0E`, QSPI |
