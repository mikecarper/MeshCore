<!-- meshcore-hosted-doc-link:start -->
<p class="meshcore-hosted-doc-link"><a href="https://mikecarper.github.io/MeshCore/test-results/hardware_followup_1_18_0_2_2026-10-29/">View this page on MeshCore Docs</a>.</p>
<!-- meshcore-hosted-doc-link:end -->

# Mercerwood 1.18.0.2 hardware follow-up, 29 October 2026

Status: **FINITE RETESTS COMPLETE; TOWER POWER FOLLOW-UP PENDING**. These checks supplement
the [28 October results](hardware_validation_mercerwood_1_18_0_2_2026-10-28.md);
the earlier failures remain recorded. This is not release approval.

Normal firmware measured here is
[`cfc9d44bc`](https://github.com/mikecarper/MeshCore/commit/cfc9d44bc94ff039007b78ac3df51f4a455e735b).
The later `de2401c54` commit changes test fixtures only. Hardware results remain
bound to the firmware actually installed.

## Heltec T096 BLE

Two finite runs each completed three authenticated thirty-second sessions:
**six payload sessions and six clean HCI connection lifecycles**. Neither run
contained an extra connection or disconnect reason `0x3e`, `0x08` or `0x22`.

The second run followed a warm reboot that cleared an idle watchdog flag `8`
observed at 6,483 seconds uptime. These short sessions do not qualify long idle
reliability.

The old 226 trace now localizes its extra connection failure: remote-feature
exchange returned `0x3e`, and the connection ended **177.879 ms** after connection
completion, before encryption or authentication began. Another host connection
attempt began 45.176 ms later and completed the third payload session. This
does not identify a PIN, missing-key or authentication failure. The underlying
link-establishment cause remains unassigned.

The BLE implementation is unchanged between 226 and Cfc. The current runs pass;
they do not demonstrate a firmware fix for the historical failure.

## Heltec MeshTower V2 discovery

All trials used normal Cfc firmware and exact zero-hop discovery nonces and
public identities. The independent receiver was a Heltec V4.3 Full Companion
in continuous RX; its physical TX counter stayed unchanged.

| Preamble | Tag receive policy | Independent V4.3 witness | Result |
| --- | --- | --- | --- |
| 512 symbols | Continuous | None | Three of three replies received |
| 32 symbols | Continuous | None | Two of three replies received |
| 32 symbols | Continuous | Present | Three of three replies received by both |
| 32 symbols | RXPS on | Present | Three of three replies received by both |
| 32 symbols | RXPS on | Present | Nine of nine replies received by both |

For the missing 32-symbol reply, Tower physical RX and TX counters each advanced
once; Tag TX advanced once, but Tag RX did not. No receive-error counter advanced.
This localizes the observed gap to the outgoing reply or its reception. There
was no independent witness in that trial, so it does not establish whether a
decodable reply reached the air.

The final nine requests were three groups of three, with **122 seconds quiet
before every group**, fresh nonces, a fixed sixty-second deadline per request
and no automatic retries. The owned twenty-minute awake hold was checked
against remaining waits, revoked afterward, and changed settings were restored.

Tower reported **2.909 V, 0%**, with automatic emergency radio sleep. A later
read after the user enabled its battery switch was **2.894 V**, with the factory
ADC scale `1.000` and Li-ion range 3,000–4,200 mV.
That is the firmware's reported voltage, not an independent battery measurement.
The controlled awake holds verified an awake radio during these trials, so the
earlier miss cannot be explained simply by emergency sleep.

[Heltec specifies 20 V USB-C PD or 18–24 V solar/DC charging](https://heltec.org/project/meshtower/),
including battery activation after switching on. Its
[datasheet, section 3.1](https://resource.heltec.cn/download/MeshTower-V2/datasheet/MeshTower-V2.pdf)
explicitly limits 5 V USB input to MCU power. Charging and a subsequent RF retest
remain pending; a working USB console does not establish a healthy battery or
adequate RF power. The ADC reading has not been checked against a meter.

The user subsequently connected PD charging power and left the Tower charging.
Its data USB endpoint was then absent from the Pi. One default-password login
through the Tag's Full Companion direct-admin interface timed out before any
remote command; this does not distinguish sleep, credentials or RF reachability.
The Tag's original RF settings and RAM admin guard were restored. No new Tower
voltage was obtained, and the final charged-battery retest awaits its return to
the Pi's USB data connection.

No shipping RF change between 70C7 and Cfc explains the later passes. The
short-preamble miss remains recorded; the clean finite samples do not establish
its cause or a firmware remedy.

## Seeed T1000-E BLE

Normal Cfc with the exact T1000 USB device deauthorized **and runtime suspended**
passed all three authenticated thirty-second sessions and strict HCI acceptance:
three connection events, three normal local disconnects (`0x16`), and no
establishment, supervision or link-response timeouts.

The parent recorded 727 suspended-state samples, with cumulative USB active time
unchanged at 422,426 ms. It restored the original USB runtime policy and
authorization. No firmware, pairing credentials, saved preferences, USB port
power or hub settings changed during the comparison. The cable stayed attached;
this is not a battery-only or cold-boot test.

The subsequent **same-image, same-boot active-USB comparison** completed three
payload sessions but failed strict HCI acceptance: six connection events,
three early `0x3e` failures and two `0x22` disconnects. The parent recorded
984 active-state samples and 205,743 ms additional USB active time. Original
authorization was restored; there was no reset, firmware or preference change
between the suspended and resumed trials.

This reproduces the earlier association with active Pi USB. Deauthorization
alone is not an adequate substitute for physical unplug or actual USB suspend
when qualifying this board's BLE. It does not identify an electrical component
or USB-driver defect. The existing firmware USB-priority policy remains in
place; these results do not justify enabling simultaneous active USB and BLE.

Earlier normal tests with USB host ownership released completed three payload
sessions but failed strict HCI acceptance. Quieting LoRa also failed to establish
a remedy. An independent RAK central observed a pre-authentication `0x3e`
connection-establishment failure. Those active-USB failures remain recorded;
the suspended result does not qualify simultaneous active USB and BLE.

Diagnostic images were removed; the T1000-E and spare RAK were returned to
normal firmware. No diagnostic-image result is presented as a normal-firmware
pass.

[Sanitized evidence summary](hardware_followup_1_18_0_2_2026-10-29.safe.json)
records the finite results and input evidence digests. Test radio settings and
owned awake holds were restored, and the Pi's MQTT collector remained active.
