<!-- meshcore-hosted-doc-link:start -->
<p class="meshcore-hosted-doc-link"><a href="https://mikecarper.github.io/MeshCore/test-results/ble-pin-stealth-w12/">View this page on MeshCore Docs</a>.</p>
<!-- meshcore-hosted-doc-link:end -->

# Bluetooth PIN delay and stealth on the Meshnology W12

The W12 Full Companion retained its saved Bluetooth peer through a hard
reset and six consecutive reconnects. The Pi received protected Companion
replies every time without a new PIN prompt. Stealth stayed in bonded-only
mode. See the [retry schedule](../companion_radio_full.md#bluetooth-pin-retry-limits).

## Test setup

- ESP32-S3 with Bluedroid, target `meshnology_w12_companion_radio_full`.
- Built from `54e513b2d` with the local PIN delay and bond fixes.
- The central was a Raspberry Pi using BlueZ and Bleak. The test used a
  temporary fixed Bluetooth address, a known PIN and a single saved peer.
- A lab build set the failed PIN count to 79 and saved it using the firmware's
  normal settings writer. This simulated the 30-minute delay without submitting
  incorrect PINs. Host tests checked the full schedule and expiry with a simulated clock.

## What changed

Before the fix, the W12 entered recovery after disconnect even though its
Bluetooth stack reported one saved bond. It rebooted and advertised for a
first pairing again. [ESP-IDF's bond reader](https://github.com/espressif/esp-idf/blob/v4.4.7/components/bt/host/bluedroid/btc/core/btc_ble_storage.c#L895-L937)
adds key flags to the supplied buffer. MeshCore now clears the buffer before
each read so stale flags cannot select an absent peer identity.

A separate adapter test reproduced a missed PIN failure when Bluedroid
started recovery before delivering the authentication result. MeshCore now
counts the result before returning from the callback for a closing session.

## Verification

| Check | Result |
| --- | --- |
| First pairing in stealth | One PIN prompt, then bonded-only advertising |
| Lab build with maximum delay | Five reconnects, no PIN prompts, one stored peer, count still 79 |
| Regular build after reflash and hardware reset | Six reconnects, no PIN prompts, protected replies on all six |
| Regular build uptime in seconds | 56, 66, 78, 89, 100, 111 |
| Companion error flags | Zero on all six regular-build checks |

Regular application SHA-256 was
`9ae66364f3ccf682d0cc64b04ef77dfb9725886213bb3c06e92cf5405ddaeefb`.
The regular build had no diagnostic commands. Only the lab build exposed the
counter. The reset used USB-Serial/JTAG. Physical battery removal, additional
phones and other board families were outside this hardware run.
