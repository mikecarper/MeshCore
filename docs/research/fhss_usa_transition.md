<!-- meshcore-hosted-doc-link:start -->
<p class="meshcore-hosted-doc-link"><a href="https://mikecarper.github.io/MeshCore/research/fhss_usa_transition/">View this page on MeshCore Docs</a>.</p>
<!-- meshcore-hosted-doc-link:end -->

# Keeping USA chats available while moving to FHSS

**Implementation and next steps.** A Companion can use the
[fixed USA test plan](../fhss.md#companion-chats-on-the-sync-frequency) and
keep selected chats on the sync frequency. Separate bandwidths are available
with `125/62.5`. The proposed `set fhss usa` shortcut remains a design option.
For a network using 500 kHz sync, see the [US test guide](../fhss_us_50.md).

## What a user would do

1. Select the USA transition plan on the local Companion and the participating
   FHSS repeaters. Existing fixed USA radios need no changes.
2. Keep the existing channel slots. In the app's hashtag editor, add
   `#r2-public` for built-in Public on USA. Add `#r2-hash-public` only if
   you also want the separate hashtag channel `#public` on USA.
3. Use `set fhss off` to restore the previous fixed settings and normal Radio2
   behavior. The same aliases then follow the saved Radio2 configuration.

| Companion chat with the USA test plan | Sends and receives on | MeshCore channel on air |
| --- | --- | --- |
| `Public` | Hopping data frequencies | Built-in Public |
| `#r2-public` | Fixed USA sync frequency | Built-in Public |
| `#public` | Hopping data frequencies | `#public` |
| `#r2-hash-public` | Fixed USA sync frequency | `#public` |
| `#hamradio` | Hopping data frequencies | `#hamradio` |
| `#r2-hamradio` | Fixed USA sync frequency | `#hamradio` |
| `r2-Team` with a custom key | Fixed USA sync frequency | Team's supplied key |

The prefix is local to the Companion. The two Public chats can share the
same key because the radio knows where each packet arrived. Do not copy
messages between the two networks. A repeater on the plan would still
participate in FHSS sync and data forwarding. It should not automatically
relay fixed USA traffic into the hopping mesh.

## Why use two different hashtags?

The [MeshCore web app](https://app.meshcore.nz/) accepts a single leading
`#` followed by lowercase letters, digits and single internal hyphens. Names
have 2 to 31 characters including the `#`. The [app validator](https://app.meshcore.nz/main.dart.js)
rejects `#r2-#public`, `#r2--public` and duplicate keys. Keymind's own Web
Companion accepts the extra `#` in its editor, but the firmware rejects it.
The two hashtags each give the app a distinct key for its slot.
Only the firmware's runtime copy needs to resolve the matching key on air.

## Migration from earlier builds

At `40ce686b3`, [Companion aliases](../radio_profiles.md#companion-channel-name-routing-aliases)
strip the routing prefix and retain the leading hashtag. An automatically
created `#r2-public` therefore uses the key for `#public`, which differs from
the built-in Public key. The firmware accepts `r2-Public` with the standard
Public key supplied manually on an enabled USA Radio2 profile. If Public
is already joined, both web editors prevent adding another slot with the
same key. The name alone does not choose a frequency. Earlier FHSS builds
suspended Radio2 and let aliases fall back to MeshCore routing.

- **Key selection.** The two exact automatic aliases work the same way
  on Radio2 and FHSS sync. Existing `#r2-public` slots immediately use
  built-in Public. To keep reaching `#public`, join `#r2-hash-public`.
  The firmware preserves explicit keys, app readback and stored records.
- **Receive.** Record whether the radio received a packet on sync or data when
  reception completes. The scheduler can advance while a frame is in the
  FIFO. Select only channels belonging to that side before duplicate handling
  and forwarding. If `#r2-public` is absent, keep fixed USA Public traffic out
  of the hopping Public chat. An alias with the wrong origin must not consume
  the valid copy's duplicate entry. Retain normal channel verification.
- **Transmit.** Bind the destination at enqueue and preserve it through retries,
  emergency retransmissions and queue delays. Use the existing hopping radio
  for both destinations. Keep its regular Radio2 scanner suspended. While
  FHSS is configured, a missing or paused sync profile must never send an
  `r2-` message over a data hop. Expire stale work on mode changes.

## Open design choices

**Timing on shared data frequencies.** The current plan tag separates sync
controls. Ordinary packets on overlapping data frequencies can still affect
timing without identifying the hopping network. One option is to include the
network ID and sync settings in the plan tag and offer a mode that accepts
peer timing only from matching replies and pulses. Requests carry no phase.
In that mode, schedule refreshes independently of ordinary traffic so a busy
chat cannot suppress them. This would require a clock-capable responder.
A plan tag distinguishes configurations and provides no authentication.

## USA transition plan

Use 51 centers at 500 kHz spacing from 902.525 to 927.525 MHz. Channel 16
is exactly 910.525 MHz. With order seed 122525 and spacing seed 0 it lands
at slot 22. The cycle is 20.4 seconds. The 50 remaining centers carry
125 kHz data. Use the USA/Canada settings of 62.5 kHz, SF7 and CR 4/5 on
sync. Use `set fhss 51,122525,0,16,0,902.275,927.775,125/62.5,7,5` on
every participating FHSS radio. SF, CR and preamble are shared.

**Use idle visits to sync for chat.** Give timing exchanges priority. The
radio already returns to sync between [data windows](../fhss.md#slot-timing-and-transmission).
Let a queued USA chat use a clear visit even while the node is still joining,
subject to channel checks and airtime limits. Avoid blocking ready FHSS
packets behind a waiting USA message. A long frame can span a hop. Finish
that frame and resume at the current hop, keeping the original clock.

## Verification

Host tests cover the two Public keys before and after reboot, explicit
keys, sync and data routing, queued messages, retries and time exchanges.
The original scheduler at `40ce686b3` targeted sync for 17.15 s in a
simulated 20.4 s idle leader cycle with 125 kHz data and a 32-symbol
preamble. That figure excludes retuning, traffic and hardware latency.
It cannot predict packet delivery.

For a bench test, use a fixed USA Companion, a transitioning Companion, an
FHSS peer and a repeater. Send unique texts in both directions on each chat
pair. Check for wrong-chat delivery, cross-network relays and duplicate
delivery. Repeat with a missing alias, custom keys, loss of lock, queue
retries, a long USA message, reboot and `set fhss off`. With a second FHSS
network sharing sync, verify that its replies never change the first
network's timing. Record delivery rates and reacquisition times under load.
