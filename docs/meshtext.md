<!-- meshcore-hosted-doc-link:start -->
<p class="meshcore-hosted-doc-link"><a href="https://mikecarper.github.io/MeshCore/meshtext/">View this page on MeshCore Docs</a>.</p>
<!-- meshcore-hosted-doc-link:end -->

<a id="meshtext-meshtastic-channel-text"></a>

# Meshtext: Meshtastic™ channel text

Meshtext lets a compatible Full Companion exchange channel text with
Meshtastic™ devices while still using MeshCore. See the [Repeater setup](#repeater)
for scheduled beacons and rooftop rebroadcasting, or the [Companion setup](#companion-send-and-receive-messages)
for sending and receiving text.

## Repeater

Compatible MeshCore Repeater builds can forward MeshCore on Radio1 and
rebroadcast public Meshtastic™ channel text on Radio2. A single LoRa
transceiver alternates between the two profiles, so either network can miss
packets during the other profile's listening window.

### Repeat on both networks

1. Open the repeater's USB CLI or sign in as a remote admin on Radio1. Keep
    your normal MeshCore radio settings and check `get repeat` and
    `get radio2`. Radio2 must be available for automatic setup. Use
    `set radio2 auto` if you intend to clear an existing manual setting.
2. For the public US LongFast channel, enter:

    ```text
    set repeat on
    set mt.rebroadcast on us longfast
    get mt.status
    ```

3. Wait for `get mt.status` to show `active`. Send public channel text from
    a Meshtastic™ radio using the same region, preset and default frequency
    slot, with hops remaining. Look for the repeater's RX and TX counters
    to increase, then confirm MeshCore forwarding on Radio1.

For a different frequency slot, append its number to the command, for
example `set mt.rebroadcast on us longfast 7`. Match that slot on the
sending and receiving radios.

Meshtext relaying defaults to off and is saved when enabled. Use
`set mt.rebroadcast off` to release Radio2. The `repeat` switch and battery
forwarding limits can pause relaying. MeshCore filters apply to MeshCore
traffic. The Meshtext relay handles decoded public channel text and preserves
the original sender while using one hop. Direct messages, position and
NodeInfo require native Meshtastic™ forwarding. A [Full Companion relay](#1-rooftop-device)
supports configured private channels and can also serve sites with older
Repeater builds.

<a id="repeater-scheduled-transmit-only-beacon"></a>

### Send a scheduled beacon from Repeater firmware

Scheduled beacons are available on supported ESP32, nRF52, and RP2040 builds.

1. Open the repeater's USB CLI or sign in as a remote admin. Run `get beacon`
    to find an unused slot.
2. For the public US LongFast channel, enter the following. Replace `1` with
    your chosen slot and adjust the region and preset to match the receiving
    radios. `A` uses the repeater's configured transmit power.

    ```text
    set beacon 1 meshtext us longfast A MeshCore repeater at Ridge Site
    get beacon 1
    get beacon.interval
    ```

3. Listen on the public `LongFast` channel. At the default 24-hour cycle, slot
    1 is first due two hours after boot and repeats every 24 hours. Run
    `delete beacon 1` to remove it.

Beacons briefly borrow the radio and then restore its receive settings.
They use the preset's public key and leave the saved Radio2 profile alone.
Check supported radios, output power, and scheduling in the
[text beacon reference](tx_beacons.md).

## Easy setup: rooftop and handheld

This example uses the public US LongFast channel. The rooftop radio needs a
supported **Full Companion** build and a radio that supports LongFast. The
handheld can run Meshtastic™ or use the Full Companion setup below. If you
want a single radio to forward MeshCore and repeat public channel text, use
the [Repeater setup](#repeat-on-both-networks).

For each Full Companion, connect the MeshCore app to that device, then open
**Settings > Command Line** to enter the commands. Add channels in the app's
channel editor. Connect to one device at a time.

### 1. Rooftop device

1. Connect the app to the rooftop device. In its Command Line, enter:

    ```text
    set mt.region us
    ```

2. Add the channel `#mt-longfast` in the app. Return to Command Line and enter:

    ```text
    set mt.rebroadcast on
    get mt.status
    ```

3. Check that `get mt.status` shows `active` and `rebroadcast=on`. Leave the
    radio powered on. The setting is saved, and the app can disconnect.
    Use `set mt.rebroadcast off` to disable forwarding later.

### 2. Handheld device

On a Meshtastic™ handheld, select the `US` region and `LONG_FAST` preset. Use
the public `LongFast` channel and set a hop limit above zero. For a Full
Companion handheld, follow these steps.

1. Connect the app to the handheld. In its Command Line, enter:

    ```text
    set mt.region us
    ```

2. Add the same channel: `#mt-longfast`. Return to Command Line and enter:

    ```text
    get mt.status
    get mt.hops
    ```

3. Check that the status says `active` and hops is greater than zero. If hops
    is zero, enter `set mt.hops 7`. You do not need to enable rebroadcasting on
    the handheld to send messages.

For another region or channel, select the matching region and preset on both
devices and on the Meshtastic™ radios you want to reach. See the
[supported regions and presets](radio_profiles.md#meshtext-channel-chat).
If the channel cannot be added or status is not active, check the status
message and any existing radio2 profile. If radio2 was manually turned off,
`set radio2 auto` enables automatic setup and clears a saved manual profile.

### 3. Test

Send a message on Meshtastic™ `LongFast` or MeshCore `#mt-longfast` from the
handheld. On the rooftop device, compare the `get mt.status` RX and TX counters
before and after the message. Allow time for the relay to wait for its turn.
Other Meshtext traffic also changes these counters, so test on a quiet channel
if possible. `get mt.retry` on the handheld can show a heard repeat, but does
not identify which device repeated it. A separate receiver or packet monitor
can give stronger evidence.

Only text decoded with a configured channel key and with hops remaining is
eligible. The relay stays on Meshtastic™ Radio2. The rooftop device may miss
traffic while tuned to MeshCore or skip its repeat after hearing another
device forward it. For relaying DMs, position and other Meshtastic™ traffic,
use a separate node running [Meshtastic™ with rebroadcasting enabled](https://meshtastic.org/docs/configuration/radio/device/#rebroadcast-mode).

## Companion: send and receive messages

Use a **Full Companion** build on a supported ESP32 or nRF52 device. The
radio must also support the selected preset. Meshtext is not included in all
older or smaller builds; for example, an LLCC68 radio cannot use LongFast.

1. Open the [Companion's local CLI](companion_cli.md) in a compatible app or
    terminal and select the region used by the Meshtastic™ devices. For example,
    in the US:

    ```text
    set mt.region us
    ```

    Other supported values are `eu868`, `eu433`, `anz`, and `auto`. Auto can
    infer some regions from the primary frequency; if it is ambiguous, choose
    the correct region explicitly. Choose a preset, band, and transmit power
    permitted for your location and supported by your radio.

2. In the MeshCore app's channel editor, add `#mt-longfast` for the standard
    public LongFast channel, or use another [supported preset](radio_profiles.md#meshtext-channel-chat)
    matching the Meshtastic™ devices. The preset selects the matching public
    channel name, public key, and radio2 settings automatically when radio2 is
    available for automatic setup.

3. In the Companion CLI, check:

    ```text
    get mt.status
    get radio2
    ```

    `get mt.status` must report that Meshtext is active. If radio2 was manually
    turned off, use `set radio2 auto` and check again after two seconds. This
    clears any saved manual radio2 profile. If another feature owns radio2,
    resolve that conflict first. The status message explains why it cannot start.

4. Open the new channel in the app and send a message. The Meshtastic™ devices
    must use the same region, preset, frequency slot, channel name, and key.
    A queued message does not guarantee delivery.

For private channels or other frequency slots, see the
[full Meshtext reference](radio_profiles.md#meshtext-channel-chat).

Radio1 and radio2 share one physical radio and take turns listening. Messages
can be missed on either network while the radio is listening to the other.

## Delete a Meshtext channel

Connect the MeshCore app to the device and open **Settings > Command Line**.

Check the channel's name before deleting it. For example, for channel slot 1:

```text
get mt.channel 1
```

If the name matches the channel you want to remove, enter:

```text
delete mt.channel 1
```

Replace `1` with the channel's slot number. Channel slots start at **0**:
`0` is the first slot and `1` is the second. Use the app's channel slot here;
`mt.slot` controls the frequency slot separately.

The command deletes only a Meshtext (`mt-`) channel and saves the change on
the connected device. Repeat on any other device where you want to remove it.
See the [channel command reference](radio_profiles.md#meshtext-channel-chat)
for details.

## Room server: scheduled transmit-only beacon

On a supported room server, use the same beacon command from its CLI:

```text
set beacon 1 meshtext us longfast A MeshCore room is available here
get beacon 1
```

This is an occasional public announcement only. It does not add a Meshtastic™
room, message history, Meshtext reception, or forwarding to the room server.
See [transmit-only text beacons](tx_beacons.md) for scheduling, supported
radios, and all commands.
