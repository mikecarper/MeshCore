<!-- meshcore-hosted-doc-link:start -->
<p class="meshcore-hosted-doc-link"><a href="https://mikecarper.github.io/MeshCore/fhss/">View this page on MeshCore Docs</a>.</p>
<!-- meshcore-hosted-doc-link:end -->

# LoRa frequency hopping (FHSS)

With frequency-hopping spread spectrum (FHSS), MeshCore radios switch
LoRa frequencies together. The **hop plan** tells each radio which
frequencies to use and in what order. **Sync** tells it when to switch.

Paste a command into the [FHSS channel planner](fhss_planner.md) to see
the frequencies, spacing, sync channel and transmission order.
For US testing, see [50 data hops at 125 kHz with separate 500 kHz sync](fhss_us_50.md).

FHSS is experimental and off by default. Every participating radio,
including your Companion, needs [firmware with FHSS enabled](#firmware-and-wire-format).
A radio on a fixed frequency cannot follow the mesh.

[Quick start](#quick-start) · [Status](#read-the-status) · [Commands](#commands) ·
[Troubleshooting](#timing-and-troubleshooting) · [Custom plans](#pick-a-plan) ·
[Technical reference](#technical-reference)

## Quick start

**Start with two radios you can reach locally.** A plan change takes effect
immediately and can cut off a remote admin connection before you see the reply.
The example uses 902–928 MHz. Check that both boards and antennas support
the band and that local rules allow you to use it.

### 1. Set the same plan on both radios

Run this command in each radio’s local command line.

```text
set fhss 50,902,928,125,7,5
```

Expect `OK - FHSS auto, radio2 suspended`. Leave both radios in **automatic
mode**. They cycle through 50 frequencies every 20 seconds. One is reserved
for sync and the other 49 carry normal MeshCore traffic.

### 2. Check that the radios found each other

Run these read-only commands on both radios.

```text
get fhss
get fhss.sync
```

Look for **`locked`** in `get fhss`. On a quiet mesh, one radio may show
`originating` while the other locks onto it. Matching tagged data can establish
timing right away. Otherwise, the default scan lasts 60 seconds. Allow at
least another 20 seconds for a fallback reply on this plan.

To skip the scan, run `fhss.sync` once on either radio.
Nearby radios can learn the timing from the same reply.

### 3. Verify a message

A lock confirms timing. To check delivery, try one of these tests.

- **Two Companions** — Send a short message on a shared chat channel and
  check that it appears on the other Companion.
- **Companion and repeater** — Run `advert.zerohop` on the repeater and
  check that the Companion receives the new advert.

**To return to fixed frequencies**, run `set fhss off` locally on each radio.
The radio restores its saved settings. Use `set fhss auto` to rejoin with
the last hop plan.

**For a temporary fixed channel**, use `tempradio` on builds that support it.
For example, `tempradio 909.5,500,7,5,10,96` selects one channel for ten
minutes. The radio sends its command reply before switching. While the
temporary channel is active, `get fhss` shows `paused tempradio radio2=off`.
Hopping, sync traffic and Radio2 stay suspended. A second TempRadio command
can change the channel or extend the timer.

Run `normalradio` to return early. On return or expiry, the radio resumes
the saved FHSS mode and reacquires timing. To stay on the saved fixed
frequency after expiry, use `set fhss off` during the temporary session.

## Companion chats on the sync frequency

On a Companion, use the app's hashtag editor to add `#r2-public` for
built-in Public on the sync frequency, `#r2-hash-public` for the separate
`#public` hashtag, or `#r2-hamradio` for `#hamradio`. Keep the ordinary
chats for the hopping network. This does not enable the Radio2 scanner
or change your saved Radio2 settings. See [channel aliases](radio_profiles.md#companion-channel-name-routing-aliases).

`get tx.channel #r2-public` shows `active=sync` while FHSS is active.
Keep `tx.media` and `tx.ssh` on `auto` to send those types of group data
on sync. An explicit override blocks that type on a sync-only channel.

For a bench test with a fixed USA/Canada peer, use this same plan on each
hopping radio. Leave the fixed peer on its normal preset.

```text
set fhss 51,122525,0,16,0,902.275,927.775,62.5,7,5
get fhss.sync
```

Check for `hz=910525000`, `channel=16` and `slot=22`. All 51 frequencies
use 62.5 kHz, SF7 and CR 4/5. An alias alone cannot make a different sync
frequency or bandwidth compatible with USA.

For 125 kHz data hops with the same fixed USA sync settings, use this
mixed-bandwidth plan on every hopping radio. The shortcut and full command
below select the same plan on network 0.

```text
set fhss usa
set fhss 51,122525,0,16,0,902.275,927.775,125/62.5,7,5
```

To keep that USA sync profile with faster data hops, use separate data
and sync spreading factors. These alternatives use SF6 data at 125 kHz
or SF8 data at 250 kHz, respectively. The second plan skips MediaMesh
and centers all 50 data hops between the planner's default meter bands.

```text
set fhss 51,122525,0,16,0,902.275,927.775,125/62.5,6/7,5
set fhss 51:18,122525,0,16@910.525,0,905.6,921.2,250/62.5,8/7,5
```

In `125/62.5,6/7,5`, the first pair gives data and sync bandwidths
in kHz, the second gives data SF6 and sync SF7, and the final 5 selects
CR 4/5 for both. Use `5/7` for SF5 data on compatible radios. All
hopping peers must support the full plan. Stock USA peers can exchange
ordinary chats during sync visits without joining the hopping network.

The [US 500 kHz sync test](fhss_us_50.md)
uses 915.125 MHz and cannot exchange chats with fixed USA peers.

The radio listens for group messages during sync visits, including while
searching. A single transceiver can miss messages while tuned elsewhere.
Time exchanges take priority. A sync chat stays on sync across retries and
does not count as a data hop or a timing sample. During TempRadio these
chats are unavailable. Fixed-channel group messages do not automatically
cross to FHSS. Use the data network for direct messages and admin traffic.

## Sharing sync across hopping networks

Use `set fhss.network 42` on every hopping radio in one network. Pick
another ID for other networks using the same plan. The ID is a public
number from 0 to 4294967295. It distinguishes timing sources and offers
no authentication, privacy or protection against interference. It does
not change chat keys, center frequencies or the hop order.

A complete plan command selects network 0 unless you add the ID to the
count field. For example, `51:18:25@42` selects 51 active slots, skips
two grid positions and selects network 42. Setting the ID separately
keeps the current mode. Changing the ID or plan restarts acquisition.
All FHSS nodes should use matching firmware, network ID and plan tag.

Fixed radios on the same preset need no changes. A USA or MediaMesh group
packet on sync keeps its standard MeshCore header, path and payload.
Anyone on the same fixed channel with the corresponding chat key can
still receive it. A common network ID cannot make two different modem
settings interoperable.

## Read the status

`get fhss` shows what the radio is doing now. Here is a possible reply
for the quick-start plan.

```text
> 50,1,902.000,928.000,125.000,7,5 auto locked slot=1 hz=912140000 radio2=off
```

The extra `1` after `50` is the default order seed. The radio is in
`auto` mode and has locked onto a peer. Its current slot is 1 and its
target frequency is 912.140 MHz. Both change as the radio hops.

| State | What it means |
| --- | --- |
| `search` | The radio is listening for a schedule. |
| `tentative` | A follower has one timing sample and needs another before sending data. |
| `locked` | The radio is following a peer’s schedule and can send data. |
| `originating` | The radio started its own schedule. Check whether a peer can hear it. |
| `leader` | The radio keeps its own schedule even if peers drift away. |
| `off` | The radio is using its saved fixed settings. |

`get fhss.sync` shows how the radio learned the timing. For example,
a Companion that heard a GPS repeater might show the following.

```text
> idle hz=902260000 cycle=20000ms channel=0 slot=0 clock=local last=gps utc=1798000000 hold_s=180
```

- **`idle`** means no sync exchange is in progress. The radio can still be locked.
- **`channel=0 slot=0`** identifies the reserved sync frequency and its position
  in the cycle. These stay fixed throughout the plan.
- **`clock=local last=gps`** means the Companion has its own local clock and
  the last accepted time reply came from a GPS source. `utc` is the time
  in that reply. FHSS adjusts hop timing and leaves the system clock alone.
- **`hold_s=180`** means the radio can go three minutes without another
  timing sample. This limit grows to 15 minutes as peers confirm the
  timing. It stays constant during silence.

**`last=none utc=0` can be normal.** If you see `phase=data`, tagged
data packets supplied the timing. A radio can lock without a time reply.

Use `get fhss.stats` to compare `net` and `tag` on two radios. The counters
cover the current plan and mode. `reject` includes mismatched tags,
malformed timing controls and rejected timing samples. `untagged` counts
ordinary packets on data hops that supplied no timing. `locks` counts
acquired peer locks, `losses` counts expired locks and `age_s` reports
seconds since the last schedule refresh while tracking. `air_block`
counts slots where the data airtime check blocked at least one attempt.

## Commands

### Choose a mode

| Command | When to use it |
| --- | --- |
| `set fhss usa` | 50 data hops at 125 kHz with USA sync at 910.525 MHz and 62.5 kHz. |
| `get fhss.network` or `set fhss.network 42` | Read or set the saved network ID. |
| `get fhss.strict` or `set fhss.strict on` | Check or enable the local 400 ms data airtime limit. Use `set fhss.strict off` for the default behavior. |
| `get fhss.stats` | Compare IDs and plan tags, timing rejections, lock history and airtime blocks. |
| `set fhss auto` or `set fhss on` | For normal use. Reuse the saved plan, listen first and request timing if needed. |
| `set fhss follow` | Listen passively for two consistent timing samples. A follower can send data once locked. It never sends sync requests, replies or pulses. |
| `set fhss leader` | Start immediately and hold a fixed schedule for a controlled test. Use only one leader. |
| `set fhss off` | Stop hopping and sync traffic. Restore the saved fixed radio settings. |
| `set fhss default` | Replace the current plan with the factory 64-channel plan and start automatic mode. |

For everyday use, leave at least one radio in `auto`. A group made up
entirely of passive followers has no way to start a schedule on its own.

### Control sync traffic

Both timers default to **60 seconds**. Each radio saves its own timers.
You can change either without losing lock or changing the shared plan.

| Goal | Command |
| --- | --- |
| Check the plan, mode and lock state | `get fhss` |
| Check the current exchange and time sources | `get fhss.sync` |
| Request timing now in `auto` or `leader` mode | `fhss.sync` |
| Read the scan time before an automatic request | `get fhss.scan` |
| Listen for up to two minutes before asking | `set fhss.scan 120` |
| Ask immediately when searching in automatic mode | `set fhss.scan 0` |
| Read the quiet interval before a time pulse | `get fhss.pulse` |
| Allow a pulse after 90 seconds of silence | `set fhss.pulse 90` |
| Disable unsolicited pulses and keep normal requests and replies | `set fhss.pulse 0` |
| Restore each timer separately | `set fhss.scan default` or `set fhss.pulse default` |

Both settings accept whole seconds from 0 to 3600. **Scan** controls how
long a searching radio listens before asking. **Pulse** lets a synchronized
radio with GPS, USB or MQTT/NTP time help others after a quiet period.
Data-hop traffic and matching sync exchanges restart the quiet timer. Checking status
over USB has no effect.

## Timing and troubleshooting

| What you see | What to check |
| --- | --- |
| `search` persists | Compare the plan at the start of `get fhss` on both radios, including seeds, sync channel and overlap. Try `fhss.sync` on one automatic radio. |
| `tentative` persists or `Err - passive follower` | Run `fhss.sync` on a nearby radio in `auto` mode or send a message from a locked peer. A follower needs two consistent samples. |
| Both radios say `originating` | Check that the plans match and the radios can hear each other. Use `fhss.sync` on one radio and check for a reply. |
| Locked but messages are missing | Compare `tx_starts` in `get fhss` before and after a test. An increase confirms the radio started sending. Check reception at the other end. |
| Locked but `tx_starts` stays flat with CAD on | Check `get cad`. A hardware channel scan taking 20 ms or longer misses the data transmit window, even on a clear channel. Repeated overruns fail that send after the CAD timeout. Use a faster hop plan or restore the default with `set cad off`. |
| `tune_fail` appears in `get fhss` | The radio had to retry a frequency change. Check whether the count increases when packets go missing. |
| No early sync reply | Check for a locked radio in `auto` mode or a leader with a usable clock. If everyone is searching, allow a full cycle after the request. See [who answers](#who-answers-a-time-request). |
| A quiet mesh loses lock | Check `hold_s` and `get fhss.pulse`. Allow time for the next sync slot. A radio using only `clock=local` cannot send a pulse. |
| `Err - requires normal MeshCore radio` | Return to the normal MeshCore profile, allow reception and finish any temporary radio mode or active radio test. |
| `Err - unsupported radio plan` | Check the band and modulation on every board. Try fewer channels or a wider supported band. |
| `get fhss` is missing or unsupported | Check that the firmware includes FHSS and the radio supports profiles. |

**Power and Radio2.** Hopping suspends Radio2, RX duty cycling and ordinary
idle sleep. Expect higher power use. `get radio` and `get radio2` still
show the saved settings. Turn FHSS off before changing them.

**W12 and X1.** FHSS uses the spreading factor in the plan. If LR2021
multi-SF reception is enabled, `get radio.multisf` reports
`suspended: FHSS active` once the side detectors stop. Turning FHSS off
restores the saved range. On older builds showing `single active` while
hopping, use `set radio.multisf off` and restore your previous setting
when you return to fixed frequencies.

## Pick a plan

Use the same plan on **every** radio. A full plan command starts automatic
mode and saves the plan across reboots. If you want a passive follower or
a leader, set that mode **after** entering the plan.

### Basic settings

```text
set fhss count,lowMHz,highMHz,bwKHz,sf,cr
```

| Field | Quick-start value | Meaning |
| --- | ---: | --- |
| `count` | 50 | Number of frequencies, including the sync channel. Choose 2–128. |
| `lowMHz`, `highMHz` | 902, 928 | Lower and upper band edges in MHz. |
| `bwKHz` | 125 | Bandwidth in kHz. Use `data/sync` to set two widths, such as `125/500`. |
| `sf` | 7 | Spreading factor from 5 to 12. Use one value for both or `data/sync`, such as `8/7`. |
| `cr` | 5 | Coding rate denominator, 4–8. For example, 5 selects 4/5. |

The radio must support the entire plan. Check the limits of the
[board and fitted module](#boards-above-22-dbm), filters and antenna.
A [chip’s tuning range](#frequency-ranges-by-chip) can be much wider.
The factory plan uses **64** channels over the same 902–928 MHz band
with the same modulation. Its cycle takes 25.6 seconds.

**Independent bandwidths and spreading factors.** The radio applies
the sync bandwidth and SF on every sync visit, including between data
windows. Set either field independently. For example, `125,6/7,5` uses
125 kHz for both. CR is shared. Sync always uses 32 preamble chirps. Check
`get fhss` for both pairs. The full `get fhss.sync` response includes
`bw=` in kHz and `sf=` when those fields differ from data.
The data bandwidth determines the center
grid. Sync must fit inside the selected band. With overlap disabled, each
neighbor must be at least half the sum of the two bandwidths away.

### Grid options

The [power meter examples](fhss_planner.md#power-meter-examples) keep the
number of active channels separate from the number of grid positions.
Grid positions, active channels and shuffled slots all start at zero.

- `51:18` gives 51 active channels and skips grid position 18. The radio
  divides the band into 52 equal positions. Each skip must be internal.
- `51:18:25` uses 53 positions and omits positions 18 and 25, leaving
  50 data hops and one sync slot. Specify up to eight positions in
  increasing order using the original grid numbering.
- `14+` in the sync field gives active channel 14 two adjacent positions
  and centers sync between them. It adds one more grid position and still
  uses one slot. A skip cannot split the pair.
- `16@910.525` in the sync field pins channel 16 to 910.525 MHz instead
  of its grid center. It must stay between its neighbors. Choose either
  `+` or `@MHz` for a given sync channel.

All positions including the skipped and paired ones must fit in 128 bins
and the band must allow a full data bandwidth per bin. The skip and pairing
apply before the spacing seed. An explicit sync center stays fixed.
These commands use the same USA sync center with different data widths.

```text
set fhss 51:18,122525,0,16,0,905.575,921.175,125/62.5,7,5
set fhss 26:18,122525,0,16@910.525,0,905.6,913.7,250/62.5,7,5
```

For the separate 910.100 MHz sync example, use the paired setting.

```text
set fhss 51:18,122525,0,14+,0,905.6,921.5,125/500,7,5
```

### Optional settings

Put the seeds, sync channel and overlap flag **after the count**. Skip them,
leave them blank or use `default` to select the defaults below. As with
`set radio` and `set radio2`, an optional preamble goes **last**.

```text
set fhss count,orderSeed,spacingSeed,syncChannel,overlap,lowMHz,highMHz,bwKHz,sf,cr[,preamble]
```

| Field | Default | What it changes |
| --- | ---: | --- |
| `orderSeed` | 1 | The order in which the radio visits the frequencies. Zero is a valid, different order. |
| `spacingSeed` | 0 | Zero spaces frequencies evenly. Other values shift their centers while keeping the visit order. |
| `syncChannel` | 0 | Frequency used for requests, replies and pulses. Number frequencies from lowest to highest, starting at 0. |
| `overlap` | 0 | Set to 1 to allow centers closer together than one signal bandwidth. This can increase interference. Slot timing stays the same. |
| `preamble` | auto | Data hops only. Omit it or use `0`, `auto` or `default` for automatic selection. |

Enter SF as a number from 5 through 12. For example, these plans use
62.5 kHz data, 500 kHz sync and CR 4/5. Pick one for all radios.

```text
set fhss 51,122525,0,25,0,904.925,925.325,62.5/500,5,5
set fhss 51,122525,0,25,0,904.925,925.325,62.5/500,6,5
```

The SX1262 supports both. Use SF7 or higher for SX1276 nodes.
The [SX1276 datasheet, pages 27-30](https://cdn.sparkfun.com/assets/7/7/3/2/2/SX1276_Datasheet.pdf#page=27)
requires implicit headers at SF6. MeshCore uses explicit headers so the
radio can receive packets of different lengths. A single SF applies to
both roles. Keep the second SF at 7 for stock USA sync.

### Data and sync preambles

The fixed sync channel always uses **32 chirps**, including timing packets,
ordinary MeshCore traffic, and visits between data slots. This also applies
when the plan names a different sync channel or pins its frequency.

On **data hops**, automatic selection allows at least 8.192 ms and at
least 32 chirps. The firmware rounds up to the next multiple of eight.
This gives fast modems more time for acquisition. It cannot guarantee
reception during a long retune or while receiving on another channel.

| Data modem | Automatic data chirps | Data preamble time | Sync chirps |
| --- | ---: | ---: | ---: |
| 125 kHz SF7 | 32 | 32.768 ms | 32 |
| 250 kHz SF7 | 32 | 16.384 ms | 32 |
| 250 kHz SF6 | 32 | 8.192 ms | 32 |
| 250 kHz SF5 | 64 | 8.192 ms | 32 |
| 500 kHz SF6 | 64 | 8.192 ms | 32 |
| 500 kHz SF5 | 128 | 8.192 ms | 32 |

For example, `set fhss 51,122525,0,16,0,902.275,927.775,250/62.5,5/7,5`
selects 64 chirps for data and 32 on the USA sync channel at 910.525 MHz.
Append `,32` to keep the earlier data length. The usual strict-mode
exception for one oversized data packet in an empty slot still applies.
See the [T096 and X1 test results](test-results/fhss_fast_preambles_2027-01-02.md).

A longer preamble gives a scanning receiver more time to hear the start
of a packet. It also increases airtime. Try both lengths in the
[channel planner](fhss_planner.md). The radio checks explicit values
from 8 to 65528 against its airtime and hardware limits.

Seeds are public integers from 0 to 4294967295. They provide no encryption
or access control. The highest sync channel is `count − 1`.

| Goal | Command |
| --- | --- |
| Quick-start plan with default order | `set fhss 50,902,928,125,7,5` |
| Same plan using a blank order field | `set fhss 50,,902,928,125,7,5` |
| Change the order | `set fhss 50,123,902,928,125,7,5` |
| Change only the spacing | `set fhss 50,,42,902,928,125,7,5` |
| Choose both seeds | `set fhss 50,123,42,902,928,125,7,5` |
| Keep order 123 and restore equal spacing | `set fhss 50,123,0,902,928,125,7,5` |
| Use 49 data hops plus sync at 125 kHz | `set fhss 50,122525,902,928,125,7,5` |
| Use the same order with a 48-symbol data preamble | `set fhss 50,122525,902,928,125,7,5,48` |
| Move sync to channel 7 on that plan | `set fhss 50,122525,0,7,902,928,125,7,5` |
| [50 data hops and 500 kHz sync](fhss_us_50.md) | `set fhss 51,122525,0,25,0,904.925,925.325,125/500,7,5` |
| Allow overlap in a narrower band | `set fhss 50,122525,0,7,1,902,906,125,7,5` |

**Channel and slot numbers can differ.** A channel is a frequency. A slot
is its turn in the sequence. Both start at 0. On the 50-channel plan with order seed 122525,
channel 7 is 905.900 MHz and comes up in slot 45.
After moving sync there, `get fhss.sync` shows `channel=7 slot=45`.
Slot 0 becomes available for data.

## Technical reference

### Slot timing and transmission

Each slot lasts **400 ms**. The first data packet starts 10-19 ms into
the slot. The same radio can send more tagged packets on that frequency
if each starts 5-19 ms after the estimated end of the previous packet
and finishes by 384 ms. The last 16 ms allow for retuning. The receiver
listens for another preamble after each packet. Channel checks, radio
turnaround, retries and airtime limits can reduce the number that fit.

For example, at 125 kHz, SF7, CR 4/5 and a 32-symbol preamble, three
37-byte packets can start at 15, 127 and 239 ms and finish by 346 ms.
A fourth waits for another hop. Count the entire transmitted frame.

The sender checks ready packets in priority order. If a packet needs
more time than remains, the sender can skip it and send a shorter one.
Skipped packets keep their priority, queue order and expiry, and become
eligible again at the next slot boundary. Equal-priority packets that
fit keep their original order. Messages can therefore arrive out of order.

**Only the first packet can run long.** With strict mode off, a single oversized packet
finishes on the starting frequency. It cannot follow a short packet
in that slot or start a burst. The clock keeps running, so the radio
skips elapsed slots and rejoins the current one. Time exchanges can
also span boundaries. Fixed sync chats keep their own transmit rules.

For example, a simulated SX1262 transmission of 255 raw bytes at 125 kHz,
SF12 and CR 4/5 with a 32-symbol preamble took 9.806 seconds and crossed
24 boundaries. MeshCore headers and paths reduce the application payload.
This long-frame simulation uses a band outside 902-928 MHz.

**Data airtime in 902-928 MHz.** Short packets and retries share 400 ms
per frequency in a 20-second window for nominal widths below 250 kHz
or a 10-second window for wider settings. The radio rounds each estimate
up to milliseconds and keeps the entire burst charged until one window
after the last estimated end. It defers a packet that needs more time
than remains. Retuning and changing the plan retain this history.
Rebooting clears it.

With strict mode off, the firmware allows a packet over 400 ms on a frequency with no remaining
charges. It reserves that frequency for the full estimated transmission
and one window afterward. **Such a packet exceeds the 400 ms occupancy
threshold in the [US FHSS check](fhss_us_50.md#3-verify-the-data-hops).**

The guard uses centers rounded to kHz and nominal bandwidth. It does not
measure RF occupancy or regulate the fixed sync mode. Verify both modes
and actual emissions separately. See the [US test guide](fhss_us_50.md).

**Strict data airtime.** Use `set fhss.strict on` on each transmitter.
Check with `get fhss.strict`. This setting persists across restarts and
plan changes. It leaves the plan tag, fixed sync traffic and timing
exchanges unchanged. It limits estimated airtime, so a packet starting
15 ms into a slot can still finish after the next slot begins.

1. First try the configured preamble. Short packets keep it, even when
   shortening would let another packet fit. The queue can still select
   a shorter packet to finish a burst.
2. A frame over 400 ms waits for an empty slot. It also needs an unused
   airtime allowance on that frequency in 902-928 MHz. The radio tries
   the longest preamble from 8 to 32 symbols that fits within 400 ms.
   It never increases the configured length or changes SF. The frame
   goes alone and the radio restores the configured preamble after TX.
3. If even 8 symbols take too long, the transmitter drops the packet.
   Each relay repeats the check with its updated path. Shorter preambles
   give scanning receivers less time to detect the signal.

For a 255-byte on-air packet at CR 4/5 with a 32-symbol plan preamble,
the SX1262 driver estimates the following durations.

| Data bandwidth | SF | At 32 symbols | Strict mode |
| --- | ---: | ---: | --- |
| 125 kHz | 7 | 424.192 ms | 8 symbols, 399.616 ms |
| 62.5 kHz | 6 | 487.680 ms | Dropped, 463.104 ms at 8 symbols |
| 62.5 kHz | 5 | 287.360 ms | 32 symbols, 287.360 ms |

After the first data transmission starts, `get fhss` includes `tx_slot`
and `tx_starts`. If `tx_starts` increases by one, `tx_slot` identifies
the hop where the driver accepted that transmission. Sync traffic and
rejected starts do not count. Rebooting or changing the plan or mode
resets the counters. Between data windows the receiver may return to
the sync frequency, so `hz` can show that frequency during a data slot.

`tune_fail` counts failed frequency changes during hopping, once per
immediate retry. It stays hidden at zero. A busy radio finishing a packet
does not increment it. If a slow frequency change fails, the radio checks
the schedule again and retries on the channel due now. A successful retry
lets hopping continue immediately. If a packet arrives during rollback,
the receiver handles it before trying the currently scheduled channel.
Only two failed attempts trigger the one-second wait. The slot clock
keeps running during that wait. The same retry rule applies to
[fixed and dual-profile scanning](radio_profiles.md#retune-recovery).

### ESP32 storage and timing

During FHSS and [Radio2 scanning](radio_profiles.md#esp32-storage-while-scanning),
ESP32 radios give the radio loop priority over background flash writes.
Dual-core boards run the storage task on the other core.
Single-core boards such as the ESP32-C3 let the radio loop interrupt the
storage task. An individual flash operation can still briefly pause both.

This covers Companion contact and advert saves, Terminal Chat contact
saves, scheduled access list saves on infrastructure nodes, and persistent
room posts. A Companion that shares its offline queue with OTA releases the
storage task before borrowing the queue. It uses the usual save path until
OTA returns the queue. The usual path also handles low-memory conditions
when the storage task cannot start.

### What if the scanner misses the preamble?

A burst on a data frequency gives the scanner a clue about where to listen
next. It knows that frequency's position in the hop sequence. It does not
know exactly when the burst started, or even whether it came from this mesh.
Only a decoded packet can supply timing.

During search, the radio compares settled signal strength readings on the
same frequency. After a rise of at least 8 dB the scanner tries the predicted
next hop on every data visit for 400 ms. Then it alternates predictions
with the ordinary sweep. The radio still checks the sync channel between
visits. It skips the signal measurement on visits too short for a reliable
reading.

The prediction advances every 400 ms in the configured hop order. For
example, a burst on hop 48 of 50 suggests trying hop 49, then hop 0, then
hop 1. The sync channel always keeps its normal role. A full cycle takes
20 seconds for 50 channels or 25.6 seconds for 64. The hint expires after
one cycle plus three slots, so a sparse sender has another chance to be
heard on its next pass. Long packets can span multiple slots and make
the prediction inaccurate.

While searching, `get fhss.sync` shows `samples` and `hints` once the first
signal reading is available. These count signal readings and predictions,
not decoded packets. Hints do not change the clock, extend a lock, delay a
time request or authorize a transmission.

### Who answers a time request

1. **Listen first.** A searching radio scans data frequencies in hop order,
   returning to the sync channel between visits. It uses Radio2’s minimum
   listen time for the modulation, starting after tuning. A packet in
   progress holds the radio on its frequency. A matching request tells
   listeners to wait for the answer. The request itself carries no timing.
   A passive follower waits through the next sync slot and then resumes
   scanning if it heard no reply.
2. **Ask if needed.** If the scan ends without a schedule, an automatic
   radio sends a zero-hop request after a short random delay. It starts a
   new scan after losing lock. It sends no periodic requests while locked.
3. **Keep the existing schedule.** Radios already following a schedule in
   `auto` or `leader` mode get the first chance to answer in the sync slot.
   Radios with GPS, USB or MQTT/NTP time answer first. A radio with a local
   clock can answer later in the same slot. A fixed leader still answers if
   it hears a conflicting schedule more than 16 ms away.
4. **Start a schedule if needed.** A searching radio waits a full cycle
   (400 ms per channel) after the request ends, even with accurate UTC.
   This gives it a chance to learn when the existing mesh changes channels.
   If nobody answers, radios with GPS, USB or MQTT/NTP time can reply first.
   Local clocks and the requester get a later chance. Radios stagger their
   replies and cancel them when they accept an answer. Busy radios and long
   packets can extend the wait.

`get fhss.sync` shows `scanning` during the automatic scan, `request` when
a request is queued, `waiting` during the reply window and `listening`
when a searching follower is waiting for another radio’s reply. Running
`fhss.sync` again leaves a pending exchange in place.

The clock labels are `gps`, `usb`, `mqtt`, `local` and `none`. USB time
requires a successful `time <epoch>` command over the physical USB port.
MQTT time requires fresh NTP time from the bridge since boot. The firmware
accepts years 2024 through 2099 as plausible. That check cannot establish
clock accuracy. A radio without a usable clock sends no timestamp. In
automatic mode it can still start a local data schedule after waiting.

### Time pulses on a quiet mesh

An automatic radio with an established schedule or a fixed leader can
send the usual 14-byte time reply without a request. It needs valid time
from GPS, a physical USB time command or MQTT/NTP. Passive followers and
radios using only a local clock never send pulses.

The interval measures **local radio silence**. A data transmission, an
accepted tagged data sample or a matching continuation restarts the timer. A leader keeps its own
phase when it hears matching data. Matching requests and accepted replies
also restart the timer. Ordinary chats on sync, untagged receptions and
other networks' packets have no effect.
Each radio knows only what it
sends and hears. A hidden or distant sender may go unheard.

After the interval, the radio waits for the configured sync slot. Senders
stagger their attempts by up to 249 ms. Hearing another pulse restarts
the timer, and a busy channel skips that opportunity. Normal airtime
limits and time exchanges take priority. On a 50-channel plan the sync
slot comes around every 20 seconds, so a 60-second interval can take
about 80 seconds after traffic stops. A pulse needs no reply and can
keep passive receivers aligned without their sending a request.

The interval is local, persists across reboots and leaves the hop plan
unchanged. Set it shorter than the receivers' lock timeout if you want
continuous coverage, allowing an extra cycle for slot timing. If the
lock expires first, normal acquisition resumes.

### Timing from ordinary packets

Only the first tagged packet of a burst can supply timing. On a data
channel, the receiver looks up the frequency in the shuffled
hop sequence. It subtracts the packet airtime and the 15 ms midpoint of
the transmit window from the local receive completion time. This estimates
the slot boundary even if the packet spans several hops. An ACK, a normal
MeshCore request or an encrypted message works without reading the payload.
An advert's Unix time records when the advert was created. Queueing and
forwarding can delay transmission.

`get fhss.sync` shows `phase=data` while the schedule comes from data
packets. A follower can therefore track the hops with `last=none utc=0`.
An 8-byte FHSS time request supplies neither phase nor UTC. A matching
14-byte reply carries the exact transmit offset. If a follower has just
one sample, from either data or a time reply, a new reply within 16 ms
confirms lock. A larger difference replaces the tentative schedule. The
follower needs one more consistent sample before it can transmit. If no
more replies arrive, it can still recover from two different data hops
using the drift checks below.

### How long a quiet radio stays locked

In `auto` and `follow`, a new peer lock lasts **3 minutes** after the
last accepted sample. Each further in-phase packet confirms the time
since the previous sample and adds that interval to the timeout, up to
**15 minutes**. For example, after five minutes of confirmed alignment,
`get fhss.sync` shows `hold_s=480`. The radio can then stay locked for
eight minutes of silence. The value stays fixed during silence.

Matching opening packets and valid time replies count. Continuations, FHSS time requests, duplicates
and rejected samples earn no extra time. A confirmed drift correction
resets the timeout to three minutes. Successfully sending a pulse renews
the sender's schedule without increasing the timeout. When the timeout
expires, the radio stops data transmission and restarts acquisition.
A follower with one timestamp or a radio starting a schedule from a
trusted time reply allows three minutes for the next sample. A tentative
data-only estimate or a schedule started without trusted time gets
90 seconds. Fixed leaders keep their schedule indefinitely.

### Recovering from drift

In `auto` and `follow`, a locked radio normally tracks errors up to 16 ms.
An idle receiver can tune to the next hop 16 ms before a data slot ends.
This gives it time to catch a peer whose preamble starts just before
the local boundary. The opening packet still starts at 10-19 ms.

After 10 seconds without an accepted timing sample it also looks for
peers up to **200 ms early or late**. An automatic node that started its
own schedule can look immediately. No extra packets are sent.

On a recovery slot the receiver listens to the current hop for a late
packet, then at **200 ms** tunes to the next hop in the shuffled order
for an early packet. It listens to one frequency at a time. On alternate
visits it stays on the current hop a little longer, then checks the sync
channel. This covers late packets whose preambles start just after the
midpoint. The first timing sample favors that direction for the next
cycle. Active packets finish on their original frequency.

Two samples from distinct slots must agree within 16 ms before the radio
moves its schedule. **Ordinary packets must come from different hop
frequencies.** This prevents a fixed-frequency sender repeating once per
cycle from shifting the schedule. A matching time reply can confirm
either a data packet or a reply from an earlier cycle. On a two-channel
plan there is only one data frequency, so a large correction needs at
least one time reply. An in-phase sample cancels a pending correction.
At the 200 ms limit, the receiver accounts for the 10-19 ms range of
possible data start times. It never shifts the schedule by more than
200 ms. Sync replies carry the actual start offset and use the exact limit.
A valid time reply within the recovery range ends the sync exchange, so
the radio can listen for a confirming data packet on the next hop.
After a correction, `get fhss.sync` shows the count and last signed change,
for example `recoveries=2 adjust_ms=-85` for a shift 85 ms earlier. This
changes only hop timing. Fixed leaders keep their own phase.

An idle radio can tune to the first data channel 16 ms before the end of
the sync slot too. This gives it time to receive an early preamble. Data
transmission still waits for the next slot. Pending time exchanges,
active packets and long preamble windows take priority. Slow plans needing
at least 200 ms for the normal listening window skip the split.

In `leader` mode, `get fhss.sync` also reports `peer_phase_ms` after a
valid time reply. This is the estimated start of the peer's sync slot
relative to the nearest local sync slot. Positive values mean the peer
started later. The measurement belongs to the last reply and uses packet
timing, independent of UTC clock accuracy. A leader holds its own schedule
even when the two schedules drift apart. It can keep hearing replies on
the rendezvous channel while missing data on other frequencies. If the
offset consistently exceeds 16 ms in either direction, check the plan
and use `set fhss auto` to reacquire timing.

### How often should the scanner revisit a predicted frequency?

At SF7 and 125 kHz, 32 preamble symbols take 32.768 ms. A receiver that
returns every 60 ms can miss the entire preamble. The first 400 ms after
a hint are the best chance to catch a packet in the very next slot.

In a controlled Mercerwood test on December 27, 2026, a Tower V2 sent three
direct packets in slots 41, 42 and 43. A MeshPocket in `follow` mode scanned
the tail of the first transmission. Each trial used a fresh search on the
50-channel plan with order seed 122525. USB diagnostics recorded retunes
and verified the exact received payloads.

| Scan during the first 400 ms | Time between visits to slot 42 | Result |
| --- | --- | --- |
| Every data visit | 27 ms | Decoded slots 42 and 43 in both trials |
| Every other data visit | 54-70 ms | Missed both packets in one trial |

The follower transmitted nothing. Both locks came from decoded data.
These short trials demonstrate the timing issue on this pair. They do
not measure the probability of acquiring a quiet mesh. Other signals can
also trigger a hint.

### Where the channels land

When all channels fit side by side, uniform spacing equals the range
divided by the channel count. The lowest center stays fixed for both seeds.
It is half a channel above the lower edge.

| Range | Count | Uniform spacing | Slot 0 center | Cycle |
| --- | ---: | ---: | ---: | ---: |
| 902–928 MHz | 50 | 520 kHz | 902.260 MHz | 20 s |
| 902–928 MHz | 64 | 406.25 kHz | 902.203125 MHz | 25.6 s |
| 860–930 MHz | 50 | 1400 kHz | 860.700 MHz | 20 s |

With overlap off, a nonzero spacing seed shifts each remaining center by a deterministic
whole number of kHz. With 50 channels over 902–928 MHz at 125 kHz bandwidth, the largest
shift is ±197 kHz. The algorithm keeps the nominal bandwidth inside each
bin and reserves 1 kHz between neighboring bandwidths for rounding.
It rejects a nonzero spacing seed when there is no room to shift by 1 kHz.
Actual receiver selectivity and interference still matter.

With overlap on, a plan too narrow for separate channels uses the space
between the two band edges minus one bandwidth. Without a spacing seed,
the first and last centers sit half a bandwidth inside the edges and the
intermediate centers are evenly spaced. For example, 50 channels from
902 to 906 MHz at 125 kHz span 902.0625 to 905.9375 MHz, about 79.08 kHz
apart. With a spacing seed the offsets can use more of each interval,
keeping centers ordered and the outer channels inside the band.
All centers must remain distinct and supported by the radio.

Here are the first five frequencies on the 50-channel 902–928 MHz plan
at 125 kHz bandwidth. The order seed determines the sequence of visits
after slot 0.

| Channel number | Uniform (MHz) | Spacing seed 42 (MHz) |
| ---: | ---: | ---: |
| 0 | 902.260 | 902.260 |
| 1 | 902.780 | 902.722 |
| 2 | 903.300 | 903.389 |
| 3 | 903.820 | 903.884 |
| 4 | 904.340 | 904.235 |

### Firmware and wire format

ESP32 and nRF52 MeshCore builds include FHSS. Fresh installs start on the
fixed frequency until you configure a plan. The scheduler uses one LoRa
transceiver. Standalone raw KISS modems and bootloaders do not run it.
Some ESP32 builds with little internal RAM save settings cooperatively
in the main loop to avoid allocating an extra task during hopping.

**ESP32 memory checks.** In an image's `.memory.json` report, subtract
`required_heap_bytes` from `available_internal_bytes` to see the margin
above the build budget. The budget already includes a 16 KiB allowance for
temporary allocations. Free heap on a running radio varies with traffic
and active services.

On the CT62 and XIAO C3 Full Companions, the OTA source buffers fit inside
the existing queue workspace. Read pending messages before starting OTA.
The normal queue holds 216 frames and retains the newest 128 during OTA.
The Heltec V3 Full Companion keeps 256 frames and stores pending direct
messages in compact form. Selected classic ESP32 Full builds keep packet
history in separate word-accessible memory for the radio and each bridge.

**T-Beam Observer.** The universal 4 MiB Full repeater and room server
include both FHSS and Radio2. Hopping suspends Radio2. Use `set fhss off`
to return to the saved fixed radio settings. To fit both OTA slots, Arduino
C++ logs keep the timestamp, severity and message but omit the source
file, line and function. MeshCore CLI replies are unchanged.

**Other tight 4 MiB ESP32 images.** Expanded Full repeater and room server
builds for the Ebyte EoRa-S3 and universal LilyGo T3S3 use the compact
profile. They keep FHSS, the fixed primary
frequency and space for OTA metadata. Radio2 and cross-profile forwarding
are unavailable on these images. Check the per-image capabilities report
for the `FHSS replaces Radio2` entry before updating a dual-profile node.

**Small STM32WL boards.** The regular firmware keeps Radio2. Build the
`-fhss-` variant to use FHSS in its place. This works on the RAK 3x72,
Tiny Relay, Wio-E5 and Wio-E5 Mini USB Companions and the Wio-E5 Mini
repeater. Use `set fhss off` for fixed-frequency operation. The compact
build keeps the same filesystem boundary. The Mini repeater uses shorter
acknowledgments and errors. Use the matching `get` command to confirm a change.
On the Mini repeater,
`get fhss.sync` reports sync state, frequency, cycle length, channel and
slot. Check the sync bandwidth in `get fhss` and use `get fhss.stats`
for timing rejections and lock counts.

```sh
bash build.sh build-firmware RAK_3x72_companion_radio_usb --fhss-only
bash build.sh build-firmware wio-e5-mini_repeater --fhss-only --allow-no-ota
```

**Saved plans and older firmware.** The firmware checks every channel
center and the selected preamble against the radio profile. It saves
the mode, plan and timers across reboots. With default sync and overlap
settings, `get fhss` omits those two fields. If either changes, the
output shows both and includes the spacing seed.

Existing saved plans keep their data preamble and plan tag on reboot.
On fast modems, entering the command again without its final value can
select a new length and change the tag. Use the same command on every peer.
`get fhss` includes a final `,32` if omitting it would select more chirps.
The compact
Mini repeater displays all the options, including the default preamble.
A different preamble changes the tag and appears last in `get fhss`.
Update all peers before using it. A custom preamble with a single
bandwidth uses FHS5. Two different bandwidths use FHS6. Skipping a
position, pairing sync or pinning its center uses FHS7, including with
mixed widths. Multiple skipped positions or a nonzero network ID use
FHS8. A separate sync SF also uses FHS8 or FHS9. The low four bits of
the SF byte hold the data SF and the high four hold the sync SF, or zero
for a shared SF. Earlier firmware rejects split values. Reissue the plan
with a single SF before downgrading.
Strict mode uses FHS9, which stores the same fields as FHS8 and
signals the strict policy in the version byte. Earlier records load with
strict mode off. Use `set fhss.strict off` before downgrading to an older
reader. Compact STM32WL builds write FHS8 with strict mode off and read FHS1
through FHS9. To downgrade a compact build, record your plan and timers first
and reapply them on the older firmware. On other builds return to network 0 and
at most one skipped position before downgrading to FHS7.
Reissue a plan without grid options before downgrading
to a version without FHS7. Before
downgrading, reissue the plan with one bandwidth and a preamble
supported by the older firmware. Turning FHSS off retains the saved plan.

Older plans load with sync channel 0 and overlap off. Update all peers
before changing either field. Older firmware cannot read a saved plan
with those fields set to non-default values. A custom pulse interval,
including zero, uses the FHS4 settings format. Before downgrading to
firmware that only reads FHS1–FHS3, run `set fhss.pulse default` to
save the plan in its previous format.

**Hopped data.** A routed frame of up to 250 bytes on a data hop gets
a five-byte outer header. Its first byte is `FD` for an opening packet
or `FC` for a continuation or a frame using a shortened preamble.
The little-endian plan tag follows. Receivers ignore `FC` frames for clock
alignment, so receivers using the configured preamble cannot shift phase.
The receiver checks the captured frequency and tag before handing the
original frame to MeshCore. Larger frames stay within the 255-byte radio
limit by retaining their ordinary format. They go alone and supply no
timing. A continuation never sets the clock, even if the opening packet
was missed. Older experimental firmware can miss continuations. Update
all hopping radios together. Fixed-frequency MeshCore traffic on sync
never receives this header.

**Sync frames.** Requests and replies stay on the local radio link.
The receiver uses the transmit offset, receive completion time and
estimated airtime to align its hops. It treats UTC as diagnostic data.
The frames are unauthenticated and leave system time, GPS, admin
timestamps and replay checks unchanged.

Both frames use a MeshCore DIRECT CONTROL header with an empty path.
Multibyte integers are little-endian.

| Payload bytes | Field | Present in |
| --- | --- | --- |
| 0–2 | `F7 48 01` | Both |
| 3 | Source code, 0 for request, 1 for GPS, 2 for USB, 3 for MQTT NTP, 4 for local time | Both |
| 4–7 | 32-bit plan tag | Both |
| 8–11 | Unix time in seconds | Reply or pulse |
| 12–13 | Transmit offset in milliseconds within the sync slot | Reply or pulse |

The tag separates plans that share a sync frequency. It covers both
seeds, range, bandwidth, count, the packed SF byte and CR. Shared SF
plans keep their previous tags. With a non-default sync
channel or overlap, the tag calculation includes one extra byte with
the channel in bits 0-6 and overlap in bit 7. A custom preamble adds
`0x10000 | preamble`. A separate sync bandwidth then adds
`0x80000000 | sync_bandwidth_hz`. Grid flags, pinned sync, extra skipped
positions and a nonzero network ID also contribute to the tag. Existing
network 0 plans retain their sync tags and control lengths.

For example, `50,122525,902,928,125,7,5` uses the 10-byte request
`2E 00 F7 48 01 00 72 D4 3C D0` at 902.260 MHz. The 16-byte reply
uses the same DIRECT CONTROL header. Neither consumes a REQ flood allowance.

### Boards above 22 dBm

**860–930 MHz** is the amplifier range on the Heltec T096 and high-power
WiFi LoRa 32 V4.2 and V4.3. Heltec rates the complete boards for **863–928 MHz**.
The Mercerwood test covered **902–928 MHz**. Output and receive sensitivity
at the outer edges of the amplifier range remain unverified.

For a shielded bench test of the wider front-end range, the command is
`set fhss 50,860,930,125,7,5`. Use the assembled board’s rated range
for normal operation.

Match the model and revision first. The **front end** column gives the wider
component range where available. The **board or module** column includes the
manufacturer’s limits for the assembled hardware. A dash means no separate
range was found. Output is a published hardware figure in dBm. It can vary
with frequency and supply voltage. On amplified boards, `set tx` may control
the power going **into** the amplifier.

| Board or fitted module | Output (dBm) | RF front end (MHz) | Board or module (MHz) |
| --- | --- | --- | --- |
| Heltec [Mesh Node T096](https://resource.heltec.cn/download/Mesh_Node_T096/Schematic/Mesh_Node_T096_V0.2.pdf) | 28 ±1 | [KCT8103L][kct] **860–930** | [863–928](https://heltec.org/project/t096) |
| Heltec [WiFi LoRa 32 V4.2](https://resource.heltec.cn/download/WiFi_LoRa_32_V4/Schematic/WiFi_LoRa_32_V4.2.pdf) high power | 28 ±1 | [GC1109][gc] **860–930** | [863–928][v4] |
| Heltec WiFi LoRa 32 [V4.3](https://resource.heltec.cn/download/WiFi_LoRa_32_V4/Schematic/HTIT-WB32LAF_V4.3.pdf) and [R8 V4.3.2](https://resource.heltec.cn/download/WiFi_LoRa_32_V4-R8/Schematic/HTIT-WBR8H_V4.3.2.pdf) high power | 28 | [KCT8103L][kct] **860–930** | [863–928][v4] |
| Heltec [Wireless Tracker V2.3](https://resource.heltec.cn/download/Wireless_Tracker_V2/Schematic/HTIT-Tracker-FEM_V2.3.pdf) high power | 28 ±1 | [KCT8103L][kct] **860–930** | [863–928](https://resource.heltec.cn/download/Wireless_Tracker_V2/Wireless_Tracker_v2_Datasheet/Wireless%20Tracker%20v2.pdf#page=11) |
| Heltec MeshTower **V2H** | 30 | — | [863–928](https://resource.heltec.cn/download/MeshTower-V2/datasheet/MeshTower-V2.pdf#page=4) |
| BQ Station G2 | 36.5 US / 37 EU peak | — | [815–940](https://wiki.bqvoy.com/en/meshtastic/station-g2#characteristics) |
| BQ Station G3 ESP32 with BQ35LORA900V1M | 35 nominal | — | [850–930](https://wiki.bqvoy.com/en/devkits/station-g3#order-option-esp32s3-bq35lora900v1m) |
| RAK3401 with [RAK13302][rak-pa] | 30 | [SKY66122 series][sky] 863–928 | [863–870 or 902–928][rak-pa] by variant |
| Seeed Wio Tracker L1 1W | 30 | [SKY66122-11][sky] 863–928 | [902–928](https://www.seeedstudio.com/Wio-Tracker-L1-1W-p-7057.html) |
| LILYGO T-Beam 1W SX1262, XY16P35 | 32 | [HM06S006P](https://raw.githubusercontent.com/Xinyuan-LilyGO/LilyGo-LoRa-Series/master/docs/datasheet/HM06S006P_V2.0.pdf) — | [830–950][tbeam-rf] module |
| LILYGO T-Beam 1W SX1262, XY16P354 | 32 | [HE0008](https://raw.githubusercontent.com/Xinyuan-LilyGO/LilyGo-LoRa-Series/master/docs/datasheet/HE0008_V02.pdf) — | [400–520][tbeam-rf] module |
| [Meshnology W12][w12], 868/915 path | 30 ±1 | [GC1109][gc] **860–930** | — |
| [Meshnology W12][w12], 2.4 GHz path | 24 ±1 | [RFX2402E](https://www.skyworksinc.com/-/media/88D73C5DC8FE450D81AB74F427654022.pdf#page=4) 2400–2500 | — |
| Ebyte [E22-900M30S](https://www.cdebyte.com/products/E22-900M30S/1) | 30 | [YP2233W](https://datasheet.lcsc.com/datasheet/pdf/061542fa7de5506587d335a6fbc90ebd.pdf?productCode=C52043242) 700–2700 chip only | 850–930 |
| Ebyte [E22-900M33S](https://www.cdebyte.com/products/E22-900M33S/1) | 33 | — | 850–930 |
| Ebyte [E22-400M30S](https://www.cdebyte.com/products/E22-400M30S/1) / [E22-400M33S](https://www.cdebyte.com/products/E22-400M33S/1) | 30 / 33 | — | 410–493 |
| GAT562-30S [Kit / Pod](https://shop.mtoolstec.com/product/gat562-30s-kit-30dbm-mesh-device/) and [Solar](https://shop.mtoolstec.com/product/gat562-30s-mesh-solar-repeater/) | 30 | — | EU868 / US915 labels only |
| [GEPRC LINKFLOW 900](https://geprc.com/product/geprc-linkflow-915m-tx-module/) 2 W | ≈33, [Keymind limit 30](https://github.com/mikecarper/MeshCore/blob/keymindCascade/variants/geprc_linkflow_900/platformio.ini#L75-L81) | — | 868 / 915 labels only |

- The standard **MeshTower V2** is rated at 22 dBm. Keymind uses
  [KCT8103L control pins](https://github.com/mikecarper/MeshCore/blob/keymindCascade/variants/heltec_tower_v2/variant.h#L81-L86),
  but the V2H data sheet does not identify the fitted amplifier.
- The **Station G2** has an [800–950 MHz receive amplifier](https://wiki.bqvoy.com/en/meshtastic/station-g2#ultra-low-noise-figure-lna-for-lora).
  BQ specifies 815–940 MHz for operation and quotes peak output only for US915 and EU868.
- Check which **RAK13302** you have. The [US data sheet](https://docs.rakwireless.com/product-categories/wisblock/rak13302/datasheet/)
  covers 902–928 MHz. RAK names the SKY66122 family. The front-end range
  above comes from the -11 data sheet.
- [LILYGO’s **T-Beam 1W** summary](https://wiki.lilygo.cc/products/t-beam-series/t-beam-1w/)
  ends at 945 MHz. Treat 945–950 MHz as unverified on the complete board.
- The **W12** has [two amplifiers](https://github.com/mikecarper/MeshCore/blob/keymindCascade/variants/meshnology_w12/platformio.ini#L27-L34)
  for separate bands. Keep the entire hop plan on one path.
- The **E22-900M30S** uses [only the last stage of the YP2233W](https://github.com/mikecarper/MeshCore/blob/keymindCascade/variants/generic-e22/variant.h#L22).
  Use 850–930 MHz for the fitted module. For SolarXiao, Ikoka, ProMicro,
  XIAO, Generic E22 and Meshadventurer, match the [drive profile](e22_amplified_modules.md)
  to the M30S or M33S marking.

### Frequency ranges by chip

All frequencies are in **MHz**. Each comma separates a distinct band.
Choose one band for the whole plan. The hardware column gives the chip
manufacturer’s published ranges before any board or antenna restrictions.

Keymind [checks every channel center](https://github.com/mikecarper/MeshCore/blob/keymindCascade/src/helpers/FrequencyHoppingCLI.h)
against the selected [radio profile](https://github.com/mikecarper/MeshCore/blob/keymindCascade/src/helpers/radiolib/RadioLibWrappers.cpp).
The last column shows the frequency check only. A value accepted by the
firmware can still exceed the hardware rating. A dash means there is no
dedicated Keymind profile for that chip.

| LoRa chip | Published hardware range (MHz) | Keymind FHSS center frequencies (MHz) |
| --- | --- | --- |
| [SX1261][connect] | 150–960 | — |
| [SX1262][connect] | 150–960 | 150–960 |
| [SX1268][connect] | 410–810 | 410–810 |
| [LLCC68][connect] | 150–960 | 150–960 |
| [SX1272][sx1272] | 860–1020 | 860–1020 |
| [SX1273][sx1272] | 860–1020 | — |
| [SX1276][sx1276] | 137–1020 | 137–1020 |
| [SX1277][sx1276] | 137–1020 | — |
| [SX1278][sx1276] | 137–525 | — |
| [SX1279][sx1276] | 137–960 | — |
| [SX1280][connect] | 2400–2500 | — |
| [SX1281][connect] | 2400–2500 | — |
| [LR1110][edge] | 150–960 | 150–960 |
| [LR1120][lr1120] | 150–960, 1900–2200, 2400–2500 | — |
| [LR1121][connect] | 150–960, 1525–1660, 1900–2100, 2400–2500 | 150–960, 1900–2200, 2400–2500 |
| [LR2012][plus] | 150–960 | — |
| [LR2021][plus] | 150–960, 1600–2500 | 150–1090, 1900–2200, 2400–2500 |
| [LR2022][plus] | 150–960, 1600–2500 | — |
| [STM32WLE5][wle5] | 150–960 | 150–960 |
| [STM32WL55][wl55] | 150–960 | 150–960 |

[kct]: https://www.kxcomtech.com/en/application/info/1774
[gc]: https://www.geochipinc.com/uploads/23940615_1756826539.pdf#page=4
[v4]: https://heltec.org/project/wifi-lora-32-v4
[rak-pa]: https://store.rakwireless.com/products/rak13302-meshtastic-1w-lora-module
[sky]: https://www.skyworksinc.com/-/media/SkyWorks/Documents/Products/2901-3000/SKY66122-11_204782G.pdf#page=1
[tbeam-rf]: https://github.com/Xinyuan-LilyGO/LilyGo-LoRa-Series/blob/master/docs/en/t_beam_1w_sx1262/t_beam_1w_sx1262.md
[w12]: https://wiki.meshnology.com/W12/W12_LR2021_Ultra_Long_Range_LoRa_Device/
[connect]: https://www.semtech.com/products/wireless-rf/lora-connect
[edge]: https://www.semtech.com/products/wireless-rf/lora-edge
[plus]: https://www.semtech.com/products/wireless-rf/lora-plus
[sx1272]: https://media.digikey.com/pdf/Data%20Sheets/Semtech%20PDFs/SX1272-73_DS_Rev2.PDF#page=11
[sx1276]: https://cdn.sparkfun.com/assets/7/7/3/2/2/SX1276_Datasheet.pdf#page=10
[lr1120]: https://www.hy-line-group.com/products/hcp/datasheet/semtech/lr1120_datasheet.pdf#page=22
[wle5]: https://www.st.com/resource/en/datasheet/stm32wle5j8.pdf#page=72
[wl55]: https://www.st.com/resource/en/datasheet/stm32wl55jc.pdf#page=74
