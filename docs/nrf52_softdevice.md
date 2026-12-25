<!-- meshcore-hosted-doc-link:start -->
<p class="meshcore-hosted-doc-link"><a href="https://mikecarper.github.io/MeshCore/nrf52_softdevice/">View this page on MeshCore Docs</a>.</p>
<!-- meshcore-hosted-doc-link:end -->

# nRF52840 SoftDevice selection

MeshCore defaults to the board's S140 build. The experimental S113 7.2.0
build runs the existing Arduino/FreeRTOS application. It uses S113 for
Bluetooth while running and requires an S113 OTAFIX bootloader for DFU.
The separate [native Zephyr Companion](../examples/zephyr_rak3401/native/README.md)
runs Zephyr Bluetooth and uses S113 only during recovery.

| Profile | Start of application | Legacy DFU FWID | Gain below app versus S140 |
| --- | --- | --- | --- |
| S140 6.1.1 | 0x26000 | 0x00B6 | Baseline |
| S140 7.3.0 | 0x27000 | 0x0123 | Baseline for v7 boards |
| S113 7.2.0 | 0x1C000 | 0x0102 | 40 KiB versus v6, 44 KiB versus v7 |

## Build

Use the Nordic S113 7.2.0 API headers. Set MESHCORE_S113_DIR to the same
local directory used by the S113 OTAFIX build. It must contain
`s113_nrf52_7.2.0_API/include/nrf_sdm.h` and
`s113_nrf52_7.2.0_API/include/nrf52/nrf_mbr.h` with their sibling headers.
For nRF5 SDK 17.1.0, copy the contents of `components/softdevice/s113/headers`
into that include directory, preserving its nrf52 subdirectory. The build
uses local headers and leaves the installed PlatformIO packages alone.

```sh
export MESHCORE_S113_DIR=/absolute/path/to/s113_nrf52_7.2.0
MESHCORE_NRF52_SOFTDEVICE=s113 bash build.sh build-firmware RAK_3401_companion_radio_ble
MESHCORE_NRF52_SOFTDEVICE=s113 bash build.sh build-firmware RAK_3401_repeater_unified_lora_ota
```

Run one build at a time. The wrapper uses a separate s113 build root and
adds -s113 to the output names. Use the wrapper for Full Companion and
for the Full and Reduced sensor configurations on infrastructure targets.
For a raw PlatformIO environment such as RAK_3401_sensor, the same
environment variables work with `pio run -e RAK_3401_sensor`. In the
default shared build root this produces firmware-s113.zip.
Omit MESHCORE_NRF52_SOFTDEVICE or set it to s140 for ordinary builds.

## Compatibility

- Build each application for its installed stack. The start address and
  Bluetooth ABI differ. A single application binary cannot be interchanged.
- Use only an already matched bench board with a recovery path. An
  application ZIP or UF2 does not migrate the SoftDevice or bootloader.
  There is no S113 embedded installer. The S140 pre-app storage profiles
  cannot borrow pages occupied by S113 or the relocated application.
- S113 supports the peripheral role used by the phone connection and DFU.
  Repeater configurations omit the BLE advertising bridge because it scans
  as an observer. Serial bridging remains available.
- The upper boundaries for settings, ExtraFS, reserved scratch and retained
  RAM stay fixed. A Companion ending at 0xD4000 gains app space. An internal
  repeater retaining the 696 KiB limit gains the lower pages for in-place
  delta staging when both the old and new applications use S113.
  Actual capacity still depends on image sizes, workspace and settings.
- Hardware operation, Bluetooth reconnect, DFU and LoRa apply/rollback
  require bench validation before deployment.
