<!-- meshcore-hosted-doc-link:start -->
<p class="meshcore-hosted-doc-link"><a href="https://mikecarper.github.io/MeshCore/fhss/">View this page on MeshCore Docs</a>.</p>
<!-- meshcore-hosted-doc-link:end -->

# LoRa frequency hopping (FHSS)

**860–930 MHz** is the amplifier range on the Heltec T096 and high-power
WiFi LoRa 32 V4.2 and V4.3. Heltec rates the complete boards for **863–928 MHz**.
The Mercerwood test covered **902–928 MHz**. Output and receive sensitivity
at the outer edges of the amplifier range remain unverified.

Check [boards above 22 dBm](#boards-above-22-dbm) before choosing a range.
Use the overlap of the fitted modules, filters and antennas at both ends.
The [radio chip](#frequency-ranges-by-chip) can often tune much farther.

## Quick start

Use the same command on each participating radio, including the Companion.
Start with two radios you can reach locally. Changing the plan takes effect
immediately, so a remote node can disappear before its CLI reply gets back.

```text
set fhss 50,902,928,125,7,5
get fhss
get fhss.sync
```

This selects **50 channels, 902–928 MHz, 125 kHz bandwidth, SF7 and CR 4/5**.
It uses the shared order and evenly spaced channels. In automatic mode,
the radio listens for **60 seconds** before asking for time. A packet
that establishes the schedule can save the entire exchange. On a quiet
network, allow another **20 seconds** for a fallback answer on this plan.
Use `fhss.sync` to skip the wait or `set fhss off` to return to fixed tuning.

For a continuously running mesh, leave the radios in automatic mode.
A repeater with a good time source can answer sync requests in this mode.
It can also send a time pulse after **60 seconds of silence**.
Use `set fhss auto` to return a forced leader to the existing network
without changing its plan.

FHSS is experimental, off by default and available in builds compiled with
`-DMESH_ENABLE_FHSS=1`. It uses a single LoRa transceiver. Every participant
needs compatible firmware and the same sync channel and overlap settings.
A fixed-frequency Companion cannot follow the network.

## Pick a plan

| Goal | Command |
| --- | --- |
| No seeds, 50 channels | `set fhss 50,902,928,125,7,5` |
| 860–930 MHz front-end range, shielded bench test | `set fhss 50,860,930,125,7,5` |
| Original blank order seed | `set fhss 50,,902,928,125,7,5` |
| Change only the order | `set fhss 50,123,902,928,125,7,5` |
| Change only the spacing | `set fhss 50,,42,902,928,125,7,5` |
| Choose both seeds | `set fhss 50,123,42,902,928,125,7,5` |
| Keep order 123 and restore equal spacing | `set fhss 50,123,0,902,928,125,7,5` |
| Move time requests and replies to channel 7 | `set fhss 50,122525,0,7,902,928,125,7,5` |
| Permit overlapping frequencies on a narrow plan | `set fhss 50,122525,0,7,1,902,906,125,7,5` |
| Use the factory 64-channel plan | `set fhss default` |

The last five fields always describe the radio settings. Add optional fields after the count, in order.

```text
set fhss count,lowMHz,highMHz,bwKHz,sf,cr
set fhss count,orderSeed,lowMHz,highMHz,bwKHz,sf,cr
set fhss count,orderSeed,spacingSeed,lowMHz,highMHz,bwKHz,sf,cr
set fhss count,orderSeed,spacingSeed,syncChannel,lowMHz,highMHz,bwKHz,sf,cr
set fhss count,orderSeed,spacingSeed,syncChannel,overlap,lowMHz,highMHz,bwKHz,sf,cr
```

- **Order seed** controls the repeating shuffle. Omitted, blank and
  `default` mean `1`. Zero is a distinct order seed.
- **Spacing seed** controls where each frequency sits inside its channel.
  Omitted, blank, `default` and `0` all mean uniform spacing. Changing it
  preserves the order of the channel numbers.
- Both seeds accept integers from 0 through 4294967295. They are public.
  They provide no encryption or access control.
- **Sync channel** selects a frequency by its number in ascending order,
  from 0 through count minus one. Channel 0 is the default. Both time
  requests and replies use the chosen frequency. Its existing position
  in the shuffle becomes the sync slot. For example, on the 50-channel
  plan with order seed 122525 and uniform spacing from 902 to 928 MHz,
  channel 39 is 922.540 MHz in slot 1. Choosing it frees slot 0 for data.
- **Overlap** defaults to `0`. Use `1` to permit centers closer together
  than the LoRa bandwidth. This can increase interference between channels.
  Slot duration, transmit windows and the request policy stay the same.
- The count is 2–128. The two limits are band edges in MHz. Bandwidth is in
  kHz, SF is 5–12 and the coding-rate field is 4–8, subject to radio support.
  The firmware checks all frequencies and the 32-symbol preamble against
  the selected radio.
- The plan and mode survive reboot. A complete new command uses defaults
  for omitted, blank or `default` options. `get fhss` includes both new
  fields when either is nonzero. With both at zero it keeps the older
  format. Changing mode or scan duration preserves the saved plan.

## Where the channels land

When all channels fit side by side, uniform spacing equals the range
divided by the channel count. The lowest center stays fixed for both seeds.
It is half a channel above the lower edge.

| Range | Count | Uniform spacing | Slot 0 center | Cycle |
| --- | ---: | ---: | ---: | ---: |
| 902–928 MHz | 50 | 520 kHz | 902.260 MHz | 20 s |
| 902–928 MHz | 64 | 406.25 kHz | 902.203125 MHz | 25.6 s |
| 860–930 MHz | 50 | 1400 kHz | 860.700 MHz | 20 s |

With overlap off, a nonzero spacing seed shifts each remaining center by a deterministic
whole number of kHz. At 50 channels with 125 kHz bandwidth the largest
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

The first few centers in ascending order illustrate the difference. The
order seed then determines the sequence of visits after slot 0.

| Channel number | Uniform (MHz) | Spacing seed 42 (MHz) |
| ---: | ---: | ---: |
| 0 | 902.260 | 902.260 |
| 1 | 902.780 | 902.722 |
| 2 | 903.300 | 903.389 |
| 3 | 903.820 | 903.884 |
| 4 | 904.340 | 904.235 |

## Who answers a time request

1. A searching radio scans the data frequencies in hop order, returning
   to the sync channel between visits. It uses Radio2's minimum listen
   time for the modulation and starts the visit after tuning. A packet in
   progress holds the radio on its channel. The receiver uses the channel
   and airtime of a decoded MeshCore packet to estimate the hop position.
   If it hears a matching request, it listens for the answer there.
   The request alone supplies no timing. A passive follower waits through
   the next rendezvous and resumes scanning if no answer arrives.
   An automatic radio still searching at the end of its scan sends a
   zero-hop request after a short randomized delay. The scan starts again
   after loss of lock. There is no periodic request while locked.
   An established radio reserves the selected channel's slot for sync.
   It can also listen there during the idle part of other slots once
   the data preamble window has passed.
2. **Repeaters answer first** after a GPS time update, a successful physical
   USB `time <epoch>` command or fresh NTP from the MQTT bridge this boot.
   Simply connecting USB or MQTT does not qualify. An established repeater
   answers in the sync slot. A searching repeater can establish the phase with
   its reply.
3. **Companions and other participating roles** can answer with a plausible
   local clock after a full cycle without an answer. The requester can
   also provide its own eligible time. The wait starts at the end of the
   request and lasts `count × 400 ms` plus a small randomized delay. A
   synchronized node waits for the next eligible sync slot. A valid answer cancels
   competing replies. Busy radios and long packets can extend the wait.
4. A radio without a usable time source sends no invented timestamp. In
   automatic mode it can still start a local data schedule after waiting.
   It can also learn timing from ordinary MeshCore traffic.

The receiver uses the reported slot offset, measured receive completion
time and estimated packet airtime to align its hops. The UTC seconds are
shown for diagnostics. These frames are unauthenticated, so the receiver
leaves its system clock, GPS, admin timestamps and replay checks alone.
The request and response stay local to the radio link. Matching a plan
tag helps separate networks using the same sync frequency.

### Time pulses on a quiet mesh

An automatic radio with an established schedule or a fixed leader can
send the usual 14-byte time reply without a request. It needs valid time
from GPS, a physical USB time command or MQTT/NTP. Passive followers and
radios using only a local clock never send pulses.

The interval measures **local radio silence**. A data transmission or a
decoded MeshCore packet on any hop restarts the timer, even if the packet
cannot correct the receiver's timing. Matching requests and replies also
restart it. USB diagnostics have no effect. Each radio knows only what it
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

A custom interval, including zero, uses the FHS4 settings format. Before
downgrading to firmware that only reads FHS1–FHS3, run
`set fhss.pulse default` to save the plan in its previous format.

### Timing from ordinary packets

On a data channel, the receiver looks up the frequency in the shuffled
hop sequence. It subtracts the packet airtime and the 15 ms midpoint of
the transmit window from the local receive completion time. This estimates
the slot boundary even if the packet spans several hops. An ACK, a normal
MeshCore request or an encrypted message works without reading the payload.
An advert's Unix time records when the advert was created. Queueing and
forwarding can delay transmission.

`get fhss.sync` shows `phase=data` while the schedule comes from data
packets. A follower can therefore track the hops with `last=none utc=0`.
An 8-byte FHSS time request supplies neither phase nor UTC. A matching
14-byte reply carries the exact transmit offset. If the follower has only
one data sample, it uses that offset immediately. Agreement within 16 ms
confirms lock. A larger difference starts a fresh tentative schedule and
requires another consistent sample before transmission. An established
lock retains the drift checks below.

## Commands

| Command | What to expect |
| --- | --- |
| `get fhss` | Plan, mode, lock state, current slot, target frequency in Hz and Radio2 status. The target can return to the sync frequency between data windows. |
| `get fhss.sync` | Exchange state, sync frequency, cycle length, sync channel and slot, local source and last accepted peer source and UTC seconds. `last=none utc=0` means no peer timestamp has been accepted for this session. While locked to a peer, `hold_s` gives the current silence timeout in whole seconds. |
| `fhss.sync` | Request a fresh time exchange. An already pending exchange continues. |
| `get fhss.scan` | Read the saved automatic scan duration in seconds. |
| `set fhss.scan 120` | Listen for up to two minutes before asking. Accepts 0-3600 whole seconds. Zero asks immediately with normal jitter. |
| `set fhss.scan default` | Restore 60 seconds. Changing the duration preserves the current lock, hop order and plan tag. |
| `get fhss.pulse` | Read the quiet interval in seconds. |
| `set fhss.pulse 90` | Allow a time pulse after 90 seconds of silence. Accepts 1–3600 whole seconds. |
| `set fhss.pulse 0` | Disable unsolicited pulses. Normal sync requests and replies still work. |
| `set fhss.pulse default` | Restore the 60-second quiet interval. |
| `set fhss on` or `set fhss auto` | Use the last plan, acquire timing automatically and allow a local schedule. |
| `set fhss leader` | Start the schedule immediately and keep the local phase. Use one leader for a controlled test. |
| `set fhss follow` | Require two consistent timing samples before data TX. This mode listens passively and sends no sync requests or answers. |
| `set fhss off` | Restore saved radio settings and stop sync traffic. |

For example, a Companion on the 50-channel plan might show the following
after hearing a GPS repeater.

```text
get fhss.sync
> idle hz=902260000 cycle=20000ms channel=0 slot=0 clock=local last=gps utc=1798000000 hold_s=180
```

Here `idle` means the request finished. The Companion still has its local
clock, and the last peer supplied GPS time. Use `get fhss` to check whether
the hop schedule is currently locked.

In `get fhss.sync`, `slot` is the reserved sync position. In `get fhss`,
`slot` is the current position in the hop sequence. A queued
packet may have to wait for a later slot. After the first data transmission
starts, `get fhss` includes `tx_slot` and `tx_starts`. To check a single
probe, read these before and after sending. If `tx_starts` increased by
one, `tx_slot` identifies the hop where the driver accepted the data
transmission. Sync traffic and rejected starts do not count. Use a
second receiver to verify delivery. The counters reset with the schedule
on reboot or a change of plan or mode.

In `leader` mode, `get fhss.sync` also reports `peer_phase_ms` after a
valid time reply. This is the estimated start of the peer's sync slot
relative to the nearest local sync slot. Positive values mean the peer
started later. The measurement belongs to the last reply and uses packet
timing, independent of UTC clock accuracy. A leader holds its own schedule
even when the two schedules drift apart. It can keep hearing replies on
the rendezvous channel while missing data on other frequencies. If the
offset consistently exceeds 16 ms in either direction, check the plan
and use `set fhss auto` to reacquire timing.

## Recovering from drift

In `auto` and `follow`, a locked radio normally tracks errors up to 16 ms.
An idle receiver can tune to the next hop 16 ms before a data slot ends.
This gives it time to catch a peer whose preamble starts just before
the local boundary. The transmit window stays at 10-19 ms.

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
moves its schedule. A normal in-phase sample cancels a pending correction.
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

### How long a quiet radio stays locked

In `auto` and `follow`, a new peer lock lasts **3 minutes** after the
last accepted sample. Each further in-phase packet confirms the time
since the previous sample and adds that interval to the timeout, up to
**15 minutes**. For example, after five minutes of confirmed alignment,
`get fhss.sync` shows `hold_s=480`. The radio can then stay locked for
eight minutes of silence. The value stays fixed during silence.

Ordinary data and valid time replies count. FHSS time requests, duplicates
and rejected samples earn no extra time. A confirmed drift correction
resets the timeout to three minutes. Successfully sending a pulse renews
the sender's schedule without increasing the timeout. When the timeout
expires, the radio stops data transmission and restarts acquisition.
A follower with one timestamp or a radio starting a schedule from a
trusted time reply allows three minutes for the next sample. A tentative
data-only estimate or a schedule started without trusted time gets
90 seconds. Fixed leaders keep their schedule indefinitely.

## Timing and troubleshooting

Each slot lasts **400 ms**. Ordinary packets can start 10–19 ms into a
data slot. A missed window leaves the packet queued. A long packet stays
on the starting frequency until it finishes. The radio skips elapsed slots
and rejoins the current one. This also applies to the time exchange. A
simulated SX1262 transmission of 255 raw bytes at 125 kHz, SF12 and CR 4/5
with a 32-symbol preamble took 9.806 seconds and crossed 24 boundaries.
That is a raw-radio test. MeshCore headers and paths reduce the space
available to an application.

- **Searching** - Verify both seeds, sync channel, overlap, count and radio settings.
  After a long silence, check the lock state and try `fhss.sync` in `auto`.
  A slow modulation, simultaneous replies, heavy traffic or a long packet
  can hide a request. There is no guarantee of a reply within one cycle.
- **No early answer** — Check `clock=` on the repeater. `gps`, `usb` and
  `mqtt` qualify. `local` indicates a fallback clock. `none` means the
  node has no eligible source. The fallback UTC check accepts years
  2024 through 2099 and cannot establish clock accuracy.
- **Radio2 or power saving** — FHSS suspends Radio2, RX duty cycling and
  ordinary idle sleep to keep up with slot timing. Switch FHSS off before
  changing the fixed radio configuration. `get radio` and `get radio2`
  continue to show the saved settings.
- **LR2021 multi-SF reception** - On W12 and X1, FHSS uses the spreading
  factor in the hop plan. If multi-SF is enabled, `get radio.multisf`
  reports `suspended: FHSS active` once the side detectors stop. The
  saved range is available again after `set fhss off`. On earlier builds
  showing `single active` while hopping, use `set radio.multisf off` and
  restore the previous setting when you return to fixed frequencies.
- **Older builds** - Existing plans still load with channel 0 and overlap off.
  Update all peers before using either new field. Older builds cannot
  read a saved plan with non-default sync or overlap settings.
  Update all participating radios together.

## Firmware and wire format

The shared MeshCore implementation covers repeaters and observers,
Companions, room servers, sensors, trackers and terminal chat. Standalone
raw KISS modems and bootloaders do not run the MeshCore hop scheduler.
For example, build one target at a time in PowerShell.

```powershell
$env:PLATFORMIO_BUILD_FLAGS = "-DMESH_ENABLE_FHSS=1"
pio run -e Heltec_t096_repeater
pio run -e heltec_v4_companion_radio_ble_femon
Remove-Item Env:PLATFORMIO_BUILD_FLAGS
```

Sync packets use a MeshCore direct CONTROL header and an empty path.
Integers are little-endian. Both payloads start with `F7 48 01`, a source
byte and a 32-bit plan tag. A request uses source 0 and ends there. A reply
adds 32-bit Unix seconds and a 16-bit millisecond offset within the sync slot.
Source values 1, 2, 3 and 4 mean GPS, USB, MQTT NTP and local time.
The tag covers both seeds, the range, bandwidth, count, SF and CR.
With a non-default sync channel or overlap, the tag also includes one
byte with the channel in bits 0-6 and overlap in bit 7. Default plans
retain their original tags. Packet lengths stay the same.
For example, `50,122525,902,928,125,7,5` uses the 10-byte request
`2E 00 F7 48 01 00 72 D4 3C D0` at 902.260 MHz. The 16-byte reply
uses the same DIRECT CONTROL header. Neither consumes a REQ flood allowance.

Choose an operating plan appropriate for the radio and local rules.
A 400 ms slot does not limit packet airtime or establish regulatory compliance.

## Boards above 22 dBm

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

## Frequency ranges by chip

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
