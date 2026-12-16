<!-- meshcore-hosted-doc-link:start -->
<p class="meshcore-hosted-doc-link"><a href="https://mikecarper.github.io/MeshCore/test-results/source_integration_2026-12-15/">View this page on MeshCore Docs</a>.</p>
<!-- meshcore-hosted-doc-link:end -->

# Source integration checks, 2026-12-15

Cascade started at `360ba7150`. The integration includes both upstream merge
commits and selected changes from PowerSaving and Observer.

| Source | Revisions reviewed | Changes in Cascade |
| --- | --- | --- |
| [MeshCore](https://github.com/meshcore-dev/MeshCore) | `main` at `0ec908371`, `dev` at `32aba4db0` | Group data allocations, ESP32 temperatures below freezing, BSEC and INA sensor detection, optional VEML7700, nRF52 reset reporting, T114 USB GPS and X1 BLE transmit power |
| [PowerSaving](https://github.com/IoTThinks/MeshCore) | `Dev-PS18` at `c4c35ef87`, `PowerSaving-v18` at `ec78b0b34`, `Dev-PS19` at `8c57f9262` | ESP32-C3 filter compilation and opt-in GPS power control on independently powered 5 V RAK3401 builds |
| [Observer](https://github.com/agessaman/MeshCore) | `observer-firmware` at `70078b0b7`, `observer-firmware-dev` at `ae1da4174` | SNMP startup, DHCP hostnames on WiFi and Ethernet, three more MQTT presets, read-only password key classification and separate watchdog flags |

## Compatibility

- Repeater and room status use bit 3 for an nRF52 watchdog reboot and bit 4 for a radio watchdog event. Sensor diagnostics move to bit 8. Decoders for older Cascade firmware should keep the previous mapping.
- Normal RAK3401 builds keep WB_IO2 on. The [WisBlock power option](../cli_commands.md#wisblock-shared-peripheral-power) requires a radio supply independent of that pin. Storage and Ethernet still take priority.
- Existing adaptive AGC, battery thresholds, OTAFIX startup, power profiles and independent discovery controls remain in place. Observer DHCP names gain a public-key suffix. Companion mDNS names stay the same.
- The LR2021 T-Beam 1W2 needs a separate port. The pinned RadioLib lacks the driver's `isHighFreqPath()` method, and the submitted 2.4 GHz maximum of 12 conflicts with its own warning to stay at or below 8. The shared RAK4631 profiles also keep their current pin assignments. The tiny-screen GPS action needs an upstream preference that Cascade does not store.
- This pass leaves new board families, the forks' release workflows and their alternative MQTT worker and settings layouts out of the release matrix.

## Local verification

| Build | Check |
| --- | --- |
| Heltec V3 Observer repeater | WiFi, MQTT, SNMP and sensor drivers |
| Heltec V3 Observer room server | Same services with `veml7700_sensor` flags and dependency enabled |
| ThinkNode M7 Full Companion | Ethernet and WiFi, packaged image with 26 capability checks |
| Heltec CT62 repeater | ESP32-C3 filter build |
| RAK3401 repeater | Both standard and independent 5 V configurations |
| Heltec T114 USB Companion | GPS enabled |
| MeshTracker X1 BLE Companion | Updated BLE default |

All eight configurations compiled. The 114 native tests exercised broker presets,
hostnames, web keys and packet handling. The preset checker matched all 45
names on both Observer branches. The 199 host tests covered GPS rail ownership,
preference migration, sensor address conflicts, SNMP lifetime and DHCP with
a live or stopped station. No physical devices were flashed.
