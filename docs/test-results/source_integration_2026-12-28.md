<!-- meshcore-hosted-doc-link:start -->
<p class="meshcore-hosted-doc-link"><a href="https://mikecarper.github.io/MeshCore/test-results/source_integration_2026-12-28/">View this page on MeshCore Docs</a>.</p>
<!-- meshcore-hosted-doc-link:end -->

# Cascade source integration on 2026-12-28

The integration started from `keymindCascade` at `7cf64a7f5`.

| Source | Revision | Integration |
|---|---|---|
| IoTThinks PowerSaving-v19 | `789cd9534` | Heltec RCC6, T096 front-end sleep handling and local Companion time |
| meshcore-dev dev | `8f25078d3` | nRF52 wireless radio bridge, clock wrap, packet handling and board changes |
| agessaman observer-firmware-dev | `28a57bb2d` | Web Companion, session isolation, MQTT defaults, network recovery, WebConfig autostart and OTA feedback |
| agessaman observer-firmware | `70078b0b7` | MeshSonar and radio watchdog bit 4 were already present |

## Integration choices

- Preserve Cascade's AGC controls, KISS protocol, existing bridge transports,
  credential storage, packet checks and OTA validation.
- Keep the [browser Companion](../companion_web.md) in distinct build targets.
  Existing Companion targets retain their transports. The M7 web builds
  use Wi-Fi. The V3 web builds use 150 contacts and 32 queued messages.
- Preserve existing common preference offsets. Use the two reserved bytes
  at 154 and 155 for tagged bridge power or LAN autostart on the applicable
  boards. Autostart defaults to off.
- Keep Cascade's release channels and publishing workflows. A local web
  target is not an entry in the public flasher.

## Verification scope

- PlatformIO builds check firmware size and runtime memory budgets.
- Host tests cover session ownership, WebSocket frames, web credentials,
  the advert cache, MQTT, network selection, OTA feedback and mesh tables.
- Browser checks use Chromium with a local simulated Companion.
- No physical radio, production broker or GitHub deployment is used.

## Build results

All nine environments in the browser Companion table built successfully.
The Waveshare Observer web binary used 1,987,297 of 2,031,616 bytes per
slot. The base Waveshare web binary used 1,766,353 bytes. These two targets
use different partition layouts.

The other seven builds passed as well.

- `GAT562_30S_Mesh_Kit_companion_radio_ble`
- `RAK_3401_repeater_bridge_nrf52`
- `Heltec_t096_repeater`
- `WioTrackerL1-1W_repeater`
- `heltec_rcc6_repeater`
- `heltec_v4_repeater_observer_mqtt`
- `heltec_v4_room_server_observer_mqtt`

PlatformIO native passed 177 cases. Chromium passed the Wi-Fi setup and
Companion UI tests. Node passed the history and protocol tests. The
Python regression runs covered AGC, power, packed CLI, network, web and
bridge behavior. These tests do not measure radio performance.
