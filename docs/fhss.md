<!-- meshcore-hosted-doc-link:start -->
<p class="meshcore-hosted-doc-link"><a href="https://mikecarper.github.io/MeshCore/fhss/">View this page on MeshCore Docs</a>.</p>
<!-- meshcore-hosted-doc-link:end -->

# LoRa frequency hopping (FHSS)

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
It uses the shared order and evenly spaced channels. The first sync request
is automatic. Allow at least **20 seconds** for a fallback answer. If you
want to ask again, run `fhss.sync`. Run `set fhss off` to return to the
saved fixed radio settings.

FHSS is experimental, off by default and available in builds compiled with
`-DMESH_ENABLE_FHSS=1`. It uses a single LoRa transceiver. Every participant
needs compatible firmware, including the slot-zero sync convention.
A fixed-frequency Companion cannot follow the network.

## Pick a plan

| Goal | Command |
| --- | --- |
| No seeds, 50 channels | `set fhss 50,902,928,125,7,5` |
| Original blank order seed | `set fhss 50,,902,928,125,7,5` |
| Change only the order | `set fhss 50,123,902,928,125,7,5` |
| Change only the spacing | `set fhss 50,,42,902,928,125,7,5` |
| Choose both seeds | `set fhss 50,123,42,902,928,125,7,5` |
| Keep order 123 and restore equal spacing | `set fhss 50,123,0,902,928,125,7,5` |
| Use the factory 64-channel plan | `set fhss default` |

The three accepted forms put both optional seeds together after the count.

```text
set fhss count,lowMHz,highMHz,bwKHz,sf,cr
set fhss count,orderSeed,lowMHz,highMHz,bwKHz,sf,cr
set fhss count,orderSeed,spacingSeed,lowMHz,highMHz,bwKHz,sf,cr
```

- **Order seed** controls the repeating shuffle. Omitted, blank and
  `default` mean `1`. Zero is a distinct order seed.
- **Spacing seed** controls where each frequency sits inside its channel.
  Omitted, blank, `default` and `0` all mean uniform spacing. Changing it
  preserves the order of the channel numbers.
- Both seeds accept integers from 0 through 4294967295. They are public.
  They provide no encryption or access control.
- The count is 2–128. The two limits are band edges in MHz. Bandwidth is in
  kHz, SF is 5–12 and the coding-rate field is 4–8, subject to radio support.
  The firmware checks all frequencies and the 32-symbol preamble against
  the selected radio.
- The plan and mode survive reboot. A complete new command uses defaults
  for omitted seeds, even if an earlier plan used custom seeds. `get fhss`
  prints the effective order seed and omits a zero spacing seed.

## Where the channels land

Uniform spacing equals the range divided by the channel count. The lowest
center stays fixed for both seeds. It is half a channel above the lower edge.

| Range | Count | Uniform spacing | Slot 0 center | Cycle |
| --- | ---: | ---: | ---: | ---: |
| 902–928 MHz | 50 | 520 kHz | 902.260 MHz | 20 s |
| 902–928 MHz | 64 | 406.25 kHz | 902.203125 MHz | 25.6 s |

A nonzero spacing seed shifts each remaining center by a deterministic
whole number of kHz. At 50 channels with 125 kHz bandwidth the largest
shift is ±197 kHz. The algorithm keeps the nominal bandwidth inside each
bin and reserves 1 kHz between neighboring bandwidths for rounding.
It rejects a nonzero spacing seed when there is no room to shift by 1 kHz.
Actual receiver selectivity and interference still matter.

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

1. An automatic node listens on the lowest center, waits a short randomized
   interval and sends a zero-hop request. Hearing another request first lets
   it share that exchange. An established radio reserves slot 0 for sync.
   During the idle part of other slots it can also listen on the lowest
   center once the data preamble window has passed.
2. **Repeaters answer first** after a GPS time update, a successful physical
   USB `time <epoch>` command or fresh NTP from the MQTT bridge this boot.
   Simply connecting USB or MQTT does not qualify. An established repeater
   answers in slot 0. A searching repeater can establish the phase with
   its reply.
3. **Companions and other participating roles** can answer with a plausible
   local clock after a full cycle without an answer. The requester can
   also provide its own eligible time. The wait starts at the end of the
   request and lasts `count × 400 ms` plus a small randomized delay. A
   synchronized node waits for an eligible slot 0. A valid answer cancels
   competing replies. Busy radios and long packets can extend the wait.
4. A radio without a usable time source sends no invented timestamp. In
   automatic mode it can still start a local data schedule after waiting.
   It can also learn timing from ordinary MeshCore traffic.

The receiver uses the reported slot offset, measured receive completion
time and estimated packet airtime to align its hops. The UTC seconds are
shown for diagnostics. These frames are unauthenticated, so the receiver
leaves its system clock, GPS, admin timestamps and replay checks alone.
The request and response stay local to the radio link. Matching a plan
tag helps separate networks using the same lowest frequency.

| Command | What to expect |
| --- | --- |
| `get fhss` | Plan, mode, lock state, current slot, target frequency in Hz and Radio2 status. The target can return to the lowest frequency between data windows. |
| `get fhss.sync` | Exchange state, lowest frequency, cycle length, local source and last accepted peer source and UTC seconds. `last=none utc=0` means no peer timestamp has been accepted for this session. |
| `fhss.sync` | Request a fresh time exchange. An already pending exchange continues. |
| `set fhss on` or `set fhss auto` | Use the last plan, acquire timing automatically and allow a local schedule. |
| `set fhss leader` | Start the schedule immediately and keep the local phase. Use one leader for a controlled test. |
| `set fhss follow` | Require two consistent timing samples before data TX. This mode listens passively and sends no sync requests or answers. |
| `set fhss off` | Restore saved radio settings and stop sync traffic. |

For example, a Companion on the 50-channel plan might show the following
after hearing a GPS repeater.

```text
get fhss.sync
> idle hz=902260000 cycle=20000ms clock=local last=gps utc=1798000000
```

Here `idle` means the request finished. The Companion still has its local
clock, and the last peer supplied GPS time. Use `get fhss` to check whether
the hop schedule is currently locked.

## Timing and troubleshooting

Each slot lasts **400 ms**. Ordinary packets can start 10–19 ms into a
data slot. A missed window leaves the packet queued. A long packet stays
on the starting frequency until it finishes. The radio skips elapsed slots
and rejoins the current one. This also applies to the time exchange. A
simulated SX1262 transmission of 255 raw bytes at 125 kHz, SF12 and CR 4/5
with a 32-symbol preamble took 9.806 seconds and crossed 24 boundaries.
That is a raw-radio test. MeshCore headers and paths reduce the space
available to an application.

- **Searching** — Verify the count, both seeds and all five radio fields.
  A quiet network can return to search after 90 seconds. Try `fhss.sync`.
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
- **Older builds** — The seven-field command and existing saved plans
  remain readable. Earlier experimental builds shuffled slot 0 too.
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
adds 32-bit Unix seconds and a 16-bit millisecond offset within slot 0.
Source values 1, 2, 3 and 4 mean GPS, USB, MQTT NTP and local time.
The tag covers both seeds, the range, bandwidth, count, SF and CR.

Choose an operating plan appropriate for the radio and local rules.
A 400 ms slot does not limit packet airtime or establish regulatory compliance.
