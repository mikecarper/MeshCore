<!-- meshcore-hosted-doc-link:start -->
<p class="meshcore-hosted-doc-link"><a href="https://mikecarper.github.io/MeshCore/flood_filtering/">View this page on MeshCore Docs</a>.</p>
<!-- meshcore-hosted-doc-link:end -->

# Flood Filtering and Moderation

This guide explains the Keymind forwarding filters. Repeaters expose the full
set of channel, rule, blacklist, and moderation controls described here.
FULL-profile ESP32 room servers expose the generalized `flood.rule` table (and
its `flood.filter` alias) with 31 forward-rule slots, but not the repeater's
scope-rewrite, passive-blacklist, or text-moderation phases. Standard room-server profiles do
not compile the rule table. Filters decide whether the node retransmits a
packet and can assign a transport scope before that decision. They do not stop
local reception, packet logging, or MQTT observation.

Radio rules default to the two flood routes:

- `0x00` / `ROUTE_TYPE_TRANSPORT_FLOOD` - flood routing with transport codes
- `0x01` / `ROUTE_TYPE_FLOOD` - unscoped flood routing

Generalized rules can opt into relayed direct routes (`0x02` and `0x03`) with
`route=direct`, or both route classes with `route=any`. Scope rewriting,
source-path matching, and the legacy moderation table remain flood-only.
Local delivery and requests addressed to this node are not relay decisions.
The route and payload values follow the upstream
[packet-format reference](https://docs.meshcore.io/packet_format/) and
[payload layouts](https://docs.meshcore.io/payloads/), with this fork's LoRa
OTA assignment noted below.

## Automatic flood-advert limits

Repeaters, room servers (including non-FULL builds), and forwarding sensors
automatically limit relayed `ADVERT` packets. No CLI rule is needed. Companions
and the repeater's receive-only MQTT observer do not allocate this history.
This is separate from discovery-response limits, self-advert timers, hop caps,
and the per-rule `rate=N/min` setting below.

The ordinary quota is shared by the **first 12 public-key hex characters**
(six bytes of the advertised origin key, not a path hash). Each prefix has a
fixed 180-minute window starting with its first tracked valid flood advert.

| Shortest received hops in that window | Distinct adverts forwarded per 180 minutes |
| --- | --- |
| 0–1 | 10 |
| 2 | 9 |
| 3 | 8 |
| 4 | 6 |
| 5 | 5 |
| 6 | 4 |
| 7 | 3 |
| 8+ | 2 |

The minimum received hop **count**, before adding this relay, sets the quota;
one-, two-, and three-byte path hashes have the same policy. A shorter valid
duplicate may increase the quota without restarting the window or clearing
its count. Longer routes never decrease the allowance during that window.
The payload signature must verify before any history changes. Path metadata
itself is not signed, so this is a received-distance heuristic, not proof of
physical distance.

### Continuing abuse and recovery

- A full public key that exceeds the normal level in one window receives a
  first strike. If it exceeds that level again in the immediately following
  window, it enters the bad list. A quiet intervening window breaks this chain.
- Escalation is deliberately conservative: once a key enters the bad list,
  a later shorter route does **not** undo that decision, even if the increased
  quota makes the current window fall below the normal level. This applies to
  shorter duplicate and new adverts, including a matching-prefix key's route.
  The existing restriction remains until seven-day recovery, manual clear, or
  reboot; a shorter route alone never erases a recorded violation.
- The bad list matches **all 32 public-key bytes**, not the prefix. Different
  full keys sharing a prefix share the ordinary forwarding quota, but their
  received counts are not combined to accuse an innocent key of ongoing abuse.
- A bad-listed key may have at most one distinct advert forwarded every
  **12 hours**, measured from its last admitted forward (including before
  escalation). Ordinary forwarding filters still apply.
- Removal requires **seven uninterrupted days without exceeding the normal
  hop-based level**. Recovery is measured against received distinct adverts,
  not the much smaller number allowed to be forwarded. Silence also qualifies.
- Each over-limit window restarts recovery from that window's end. Continued
  abuse can therefore extend the restriction indefinitely; it does not expire
  automatically seven days after the first offence.

### Inspect the current limits

Use `get flood.advert` to list rate-limited origins, three per page. Continue
with `get flood.advert 2`, etc. Rows show a 12-hex public-key prefix, the reason
(`quota`, `history`, or `bad`), and the wait before another new advert is
eligible under the automatic limiter. `get flood.advert key 1` shows the full
key and counters for row 1, including the remaining bad-list recovery time.
A bad-listed key remains visible with `wait=0s` when its next single forward
is due. Prefix collisions appear as separate full-key entries.

This is a live, read-only view: expiry can change row indices between queries,
but reading never resets quotas or extends recovery. Sources rejected solely
because the protected-history table is full are not retained, so they cannot
be listed. See the [CLI reference](cli_commands.md#list-rate-limited-flood-adverts).

### Clear history

All timers use rollover-safe uptime, so setting the clock forward or backward
cannot clear the restriction. This history is currently RAM-only: rebooting
the relay clears it, and time while powered off is not tracked. A manual clear
also resets both the ordinary quota and abuse history for its selected target:

```text
clear flood.advert all
clear flood.advert <64-hex-full-public-key>
```

These use the ordinary local/admin CLI authorization, including authenticated
admin LoRa CLI. A prefix is never accepted for a targeted clear; missing or
invalid selectors do not clear anything. Clearing an exact key preserves other
full keys even when their 12-hex prefixes match. No preferences, contacts,
neighbours, replay timestamps, or manually configured flood rules are erased.

### Scope and resource bounds

Only forwarding is suppressed. Valid adverts remain available to local
contact/neighbour handling and can still appear in raw RX logs or MQTT. This
cannot prevent the origin or upstream repeaters from transmitting. Direct
adverts, discovery control responses, messages, OTA packets, and this node's
own scheduled adverts are not charged. Existing physical retry attempts of
an admitted advert are not additional **distinct** adverts.

The limiter retains up to eleven 64-bit payload hashes per full key per
window: ten possible ordinary admissions plus evidence of exceeding the
largest quota. Paths and transport scopes do not change these hashes.
Retained duplicate hashes cannot consume additional quota even if the general
packet-seen cache has evicted them. Once the eleven distinct receive slots are
full, additional unretained payloads are suppressed until the next window.
Only packets passing all ordinary forwarding gates consume forwarding quota;
valid received traffic still supplies abuse evidence when another gate blocks it.

The default is 128 full-key slots (18,432 bytes of entry storage plus small
bookkeeping), 96 on nRF52 (13,824 bytes, preserving the mOTA runtime RAM
reserve), or eight on RAM-constrained STM32 builds (1,152 bytes).
`FLOOD_ADVERT_SOURCE_SLOTS` overrides the capacity at compile time. When full,
the **least-recently-heard normal key is removed first**. Valid retained
duplicates update last-heard too. Evicting a normal key discards its ordinary
quota history, so capacity should still be sized for the deployment's active
origins. First-strike evidence and bad-list entries are protected from eviction:
if every slot protects abuse history, untracked origins are not forwarded until
a slot expires or an administrator clears history. Table churn cannot erase an
existing bad-list penalty. No heap allocation or per-packet filesystem writes
are used.

## Before making changes

On a repeater, show the current forwarding controls:

```text
get repeat
get flood.max
get flood.max.unscoped
get flood.max.advert
get flood.channel.data
get flood.channel.data.hops
get flood.channel.scope
get flood.channel.scope.require
get flood.filter
get flood.rule
get flood.filter.blacklist
get flood.moderation
```

`flood.rule` is an alias for `flood.filter`, not another table. Generalized
repeaters normally have 63 forward-rule slots plus scope-rewrite and shared-blacklist
sections in the same atomic policy file. ESP32 room servers have 31 forward
slots and empty repeater-only sections. Compact target profiles retain their
separate FPF6-era controls. `flood.moderation` has 16 slots. A new
generalized repeater table starts with `ota all suspend=tempradio` in slot 1 and an
authenticated `#wardriving hops=3+` radio drop in slot 2, and an authenticated
`#wardriving hops=all mode=bridge,cross` drop in slot 3. Slots 4 and 5 stop
unscoped request and group-data floods received with 10 or more hops.
Slots 6 through 8 [limit REQ, PATH and ANON_REQ floods by sender](#rate-limits-by-address-pair-or-channel).
ESP32 room servers seed
only the OTA row; their generalized engine also accepts transport-mode rules. `flood.moderation` starts empty. A row can opt into
`suspend=tempradio`;
temporary radio is not synonymous with OTA and can carry normal packet types
too. A corrupt or truncated table fails open, so corrupt storage does not
silently enable blocking.

Forward-rule capacity is build-dependent. Upcoming T096 and T1 repeater LoRa-OTA
images increase the table from 4 to 32 slots in both Full and reduced sensor
profiles. A fresh table has 8 factory rows and room for 24 additional rules.
This capacity increase does not change the saved format, clear filters, or
renumber existing rows; no erase or filter reset is needed. The published
October 24, 2026 images still have 4 slots until replaced with the new build.
Other current nRF52 repeater recipes use 47 or 63 slots. The T1's constrained
LoRa-OTA recipe uses the smaller RGB332 canvas, retaining all 160x80 pixels and
the named UI colors; its other display profiles are unchanged.

Once more than 4 rows are active, keep an image with sufficient capacity.
Returning to the old 4-slot image preserves the policy file but refuses to
activate a partial table, leaving filtering inactive rather than silently
dropping the extra rules.

To check the installed image's range without changing anything, send
`get flood.filter.0`: the intentionally invalid slot returns the permitted
range, such as `1-4` or `1-32`. Use `get flood.filter.<n>` to inspect individual
rows; the compact `get flood.filter` list can be truncated.

On an ESP32 room server, use `get flood.rule` (or `get flood.filter`) for
the available table. Remote rule changes require room-server administrator
access. `flood.filter.blacklist*` and `path=blacklist` are repeater-only; use
the ordered `prefix=` condition on a room server.

## Repeat only text on Public and #hamradio

On a repeater with `flood.rule` support, run `get repeat` and `get fr` first.
These three rules use free slots and apply to both scoped and unscoped radio
floods. **The last rule also blocks relayed login and admin floods.** Use a
local console or keep a direct management route available.

Enter the commands one at a time. Check that both channel rules succeed
before adding the drop rule.

```text
set fr type=grp_txt channel=public priority=255 allow
set fr type=grp_txt channel=#hamradio priority=255 allow
set fr type=any priority=254 drop
get fr
```

The repeater verifies the channel key for each `grp_txt` exception.
`allow` stops later forwarding rules for that packet. The drop rule catches
all other floods, including text on other channels, peer messages, group
data on either channel, adverts and OTA. Direct routes, local delivery,
bridge and crossover rules stay unchanged. Repeating must be on, and the
usual region, hop and moderation limits still apply.

Check existing rules at priorities 254 and 255 for conflicting `stop` or
`allow` actions. The two exceptions skip lower-priority forwarding rules,
including rate limits. To include another channel, repeat an `allow` line
with its channel name. To undo the preset, use `del fr.<slot>` for each
new row, starting with the drop rule.

Try the [channel text preset](filter_tool.md?example=channel_text) in the simulator.

## Forward floods with their original scope

With repeating enabled, the default `region unknown auto` uses the radio that
received the flood. Radio2 accepts all flood payload types from unknown scopes,
even with named regions configured. The primary radio accepts group text
(`grp_txt`) and peer text (`txt_msg`) from unknown scopes only while the named
region list is empty. Both radios honor named flood denials and preserve
both transport codes.

To limit unknown scopes to those two text types on both radios, including
when named regions are configured, run

```text
region unknown allow
region save
```

To allow all eligible flood types from unknown scopes on radio1 as well,
run `region unknown all` followed by `region save`. A fresh installation
with erased flash starts in `auto`.

Use `region unknown deny` to require a recognized scope even with an empty list.
The wildcard `*` controls unscoped floods. Explicit flood filters and hop limits
still apply. Forwarding an unknown scope does not make it match `in=allowed`.

### Configure unscoped adverts and text

To forward unscoped adverts and text while denying other unscoped floods, use

```text
region denyf * except-text except-advert
region get *
region save
```

Use only `except-advert` for adverts, only `except-text` for peer and channel text, or plain `region denyf *` to block both. Each command replaces the previous selection. A zero primary transport code also counts as unscoped.

Set hop limits independently of the wildcard policy. For example, with the wildcard allowing all flood types and `flood.max` at least 21, these settings give text 21 hops, group data 2, and other unscoped packets 8 (subject to any advert cap).

```text
set flood.max.unscoped 8
set flood.max.unscoped.text 21
set flood.max.unscoped.data 2
```

To return data to the base limit, run `set flood.max.unscoped.data inherit`. [All supported payload types](cli_commands.md#limit-the-number-of-hops-for-an-unscoped-flood-message).

`#BlackHole86` is a sink in every mode. A rewrite can send a packet into that scope
once. A node running this firmware that receives it can process it locally, but
will neither repeat it nor forward it over a packet bridge.

## Force floods into a transport scope

`flood.channel.scope` can add a scope to a received unscoped flood or replace
the scope of a transport-scoped flood before this repeater forwards it:

```text
set flood.channel.scope <channel|txt:*|login:*|other:*> <region|scope=name> [path=blacklist|path=bucket:1-6] [tx=slow]
set flood.channel.scope.<slot> <channel|txt:*|login:*|other:*> <region|scope=name> [path=blacklist|path=bucket:1-6] [tx=slow]
get flood.channel.scope
get flood.channel.scope.<slot>
del flood.channel.scope.<slot>
del flood.channel.scope all
```

Use `fs` in place of `flood.channel.scope` for any of these commands. Its
optional fields also accept `p=bl` for `path=blacklist`, `p=b1` through `p=b6`
for `path=bucket:1` through `path=bucket:6`, and `tx=s`/`tx=f` for slow/fast.

The channel may be `public`, `#channel`, or a 128/256-bit hex key. A bare
target names an existing region with a usable transport key. Use
`scope=<name>` instead to derive a regionless public hashtag scope exactly as
`flood.filter scope=<name>` does. The direct name is normalized with a leading
`#`, may contain up to 30 characters, and does not need a region-list entry.
Keyed rules first check the one-byte channel hash carried in the packet, then
validate the MAC by decrypting with the configured channel key. A hash
collision alone cannot force a scope.

For example, this authenticates only `#rgdata` and rewrites it to
`#BlackHole86` without creating a region:

```text
set flood.channel.scope #rgdata scope=BlackHole86
get flood.channel.scope.1
```

If that channel arrives scoped to `#usa`, the rule replaces `#usa` with
`#BlackHole86`. It also handles unscoped packets and replaces any other
incoming scope; the source scope is not a condition on the rule.

Add `path=blacklist` to make a channel-scope row eligible only when the
received path matches the passive `flood.filter.blacklist` ID table. It does
not require an enabled `flood.filter` drop row. With 3-byte paths, one exact
listed ID qualifies. With 2-byte paths, two received path entries must match
the first two bytes of listed IDs. A 1-byte path never qualifies.

Use `path=bucket:<1-6>` to match one of the existing
`flood.retry.bucket` tables instead. Each bridge bucket holds up to 17
three-byte IDs and remains usable by channel scoping while
`flood.retry.bridge` is off. Bucket matching uses the same thresholds as the
blacklist: one exact hit for 3-byte paths, two qualifying entries for 2-byte
paths, and no matches for 1-byte paths. Channel scoping reads the configured
IDs directly; `recent.repeater` freshness and `flood.retry.ignore` do not
change this match.

There are three independent wildcard classes:

- `txt:*` handles otherwise-unmatched `GRP_TXT` and `GRP_DATA`; plain `*` is
  its alias.
- `login:*` handles `REQ`, `RESPONSE`, `TXT_MSG`, `ANON_REQ`, and `PATH`.
- `other:*` handles every remaining flood payload type, including flood-form
  TRACE and OTA.

`login:*` and `other:*` classify only the visible outer payload type; they do
not authenticate its contents. Exact channel rows with usable targets
always take precedence over `txt:*`, even if that wildcard has a lower slot
number. Within the exact class, matching path-qualified rows are tried before
ordinary fallback rows. The same qualified-then-fallback order applies within
each wildcard class. A missing or unusable target is skipped, so later rows
remain eligible. The lowest usable slot wins within each priority tier.

For example, this uses bridge bucket 1 to assign `east` to `public` packets
whose received 3-byte path contains `7576FB`, and assigns `west` to all other
authenticated `public` packets:

```text
set flood.retry.bucket 1 7576FB
set flood.channel.scope public west
set flood.channel.scope public east path=bucket:1
```

More 3-byte IDs can be added to bucket 1 later. Any one of them qualifies the
`east` row. Replacing or clearing that bucket changes which paths qualify but
leaves both channel-scope rows intact. Bridge retry does not need to be
enabled.

On a successful match, an unscoped route changes from `ROUTE_TYPE_FLOOD` to
`ROUTE_TYPE_TRANSPORT_FLOOD`; an already-scoped route remains transport-flood
but receives replacement codes. Transport code 0 is calculated with the target
region or direct hashtag key over the payload type and payload, and code 1 becomes zero. The
change happens before region enforcement, forwarding filters, and
deduplication. Consequently `flood.max.unscoped` no longer applies to a packet
converted from unscoped, while `flood.max`, `flood.filter`, loop detection, and
moderation still apply to every rewritten packet. A region
target must be flood-allowed. A regionless target is trusted for this matched
receive pass, but it neither creates a region nor changes how unrelated packets
with the same transport code pass the region gate. By default, if the selected scope differs and the
rewritten packet passes those checks, its initial retransmission uses zero
`txdelay` and the highest outbound queue priority so the newly scoped copy can
win at the next hop. Add `tx=slow` to use an effective inbound `rxdelay` base
of `max(2, configured rxdelay * 2)`, retain normal outbound queue priority, and
force the maximum `txdelay` factor of `2.0`. The actual transmit delay is still
randomized, from zero through ten packet airtimes.
It does not preempt an active radio transmission or bypass CAD and
airtime-budget limits. Selecting the scope already present is a no-op and does
not grant special treatment.

Direct routes are never rewritten. Standard traceroute is direct-routed and
therefore remains outside this flood-only table. A custom flood-form TRACE is
treated like every other flood: an applicable wildcard may rewrite it and the
normal region/unknown-code gates still apply. Scope assignment does not
override normal payload validation or make an otherwise non-forwardable
packet type forwardable.

LoRa OTA (`0x0C`) falls under `other:*`. A matching row adds the selected
transport code or replaces the existing one, but OTA still operates normally
during the temporary-radio window because the OTA handler accepts both
unscoped and transport-scoped flood routes. A region target must allow
flooding; a direct target uses the regionless trust behavior above. A new
repeater also seeds `ota all suspend=tempradio` in flood-filter
slot 1. That visible rule blocks OTA forwarding at every received hop outside
temporary-radio operation and is skipped while temporary radio is active.
Independently, the OTA core refuses OTA receive, relay, and transmit outside an
actually active temporary-radio window, even if the seeded row is deleted or
replaced.

Capacity is selected at build time:

- Roomy ESP32 builds: 255 rewrite slots and 32 regionless-target slots, 10,204
  bytes RAM.
- Classic ESP32 repeaters, nRF52, and other normal
  constrained builds: 31 rewrite and regionless-target slots, 2,108 bytes RAM.
- Very-tight STM32WL builds: 15 rewrite slots and one reusable regionless-target
  slot, 572 bytes RAM.
- The no-PSRAM LilyGo T-LoRa V2.1 repeater/observer: 4 rewrite and
  regionless-target slots, 272 bytes RAM. This minimum holds the
  three wildcard classes and one exact channel mapping.

Classic ESP32 uses the 31-slot default even on boards with PSRAM because these
tables live in internal static DRAM. The separate channel-requirement table
defaults to the same capacity and uses another 34 bytes per slot. Together,
the 31-slot defaults save 15,712 bytes of static RAM compared with 255 slots.
Custom builds can override `FLOOD_CHANNEL_SCOPE_SLOTS` and
`FLOOD_CHANNEL_SCOPE_REQUIRE_SLOTS` with build flags.

Each rule retains its 36-byte record. A separate table holds 32-byte normalized
names for up to the smaller of the rule count or 32 distinct regionless
targets, except that very-tight STM32WL builds retain one reusable direct
target. Both configured regions and regionless targets can be reused by any
number of rules.

On generalized builds these records are the shared rewrite phase, and the file
stores only through the highest occupied slot. Compact FPF6 builds retain the
standalone FCS5 file and the file sizes described by their build profile.

## Require valid incoming scopes only on selected channels

`flood.channel.scope.require` changes region enforcement for received flood
`GRP_TXT` and `GRP_DATA` packets from a global policy to a channel opt-in
policy:

```text
set flood.channel.scope.require <public|#channel|128/256-bit-key>
set flood.channel.scope.require.<slot> <public|#channel|128/256-bit-key>
get flood.channel.scope.require
get flood.channel.scope.require.<slot>
del flood.channel.scope.require.<slot>
del flood.channel.scope.require all
```

`fsr` is the short name for `flood.channel.scope.require`, with the same
arguments, slots, and permissions.

An empty table preserves the normal global region behavior. Once at least one
row exists, a group-channel packet that authenticates against a listed key must
arrive as `ROUTE_TYPE_TRANSPORT_FLOOD` with a transport code matching a locally
flood-allowed region. An unscoped packet, an unknown transport code, or a code
for a denied region is not retransmitted. The check uses the original incoming
scope before `flood.channel.scope` or `flood.filter scope=` can rewrite it.
Those rewrite actions are skipped for a rejected listed channel, so they
cannot rescue it or grant special receive/transmit timing.

Group-channel packets that do not authenticate against any listed key bypass
the region/unknown-code forwarding gate. They still pass through `repeat`,
`flood.max*`, `flood.filter`, loop detection, payload
validation, and moderation. Non-channel flood payload types retain the normal
global region behavior. A one-byte channel-hash collision is only a prefilter;
the packet must also pass MAC validation/decryption with the configured key.

Without `.slot`, setting an existing key updates its row and a new key uses the
first empty row. Numbered `set` replaces that slot. Detail output displays only
the first four derived hash bytes and key size, never the secret. The table has
the same build-dependent slot count as `flood.channel.scope`. Each slot uses
34 bytes of RAM. The saved file has a five-byte header and 34 bytes per slot
through the highest occupied slot, so deleting a row keeps later slot numbers
intact. ACL permission `4` can manage it.

On an empty list, these commands require an allowed incoming scope on both
`#bot` and `#wardriving`. Other group channels bypass region enforcement.

```text
set flood.channel.scope.require #bot
set flood.channel.scope.require #wardriving
get flood.channel.scope.require
get flood.channel.scope.require.2
```

### Interaction with duplicate detection

The seen-packet hash contains the payload type and exact payload bytes. It does
not contain the route type, either transport code, or the ordinary flood path.
For `TRACE` only, the encoded `path_len` byte is also included. Therefore an
unscoped packet and the same packet after this repeater adds a transport code
are the same duplicate. A later copy with a different scope is also the same
duplicate; changing or adding scope cannot evade the seen table.

When equivalent non-TRACE flood copies overlap in `rxdelay`, the normal
receive-quality timing still chooses the packet to process, but that winner
takes a scope from the queued copies whose transport code matches an allowed
region in this repeater.
Unknown and denied scopes are ignored. If eligible copies have different
scopes, the shortest received path supplies the scope. Equal path lengths
prefer the deepest matching child region (the narrowest configured scope). A
remaining tie keeps queue order. The winner keeps its own path, SNR, and delay
schedule; only its route and transport codes can change, including replacement
of a less-preferred scope it already carried.

Scope selection happens at dequeue so the original scopes remain available for
comparison. It applies only while copies are queued and cannot alter a copy
already processed into the seen table. Flood-form TRACE participates in the
same arbitration. Direct traceroute never enters this flood queue.

A packet that already matches a configured fast `flood.channel.scope` or
`flood.filter scope=` action and needs its scope changed bypasses this inbound
`rxdelay` queue entirely. A `tx=slow` row remains in the queue with twice the
configured base, floored at `2.0`, and participates in normal queued-copy
scope arbitration.

## Runtime flood rules

On repeaters with the rule engine enabled and on FULL-profile ESP32 room
servers, `fr`, `flood.rule`, and `flood.filter` name the same persistent
table. The evaluator is fixed firmware, but every row is data, so an
authenticated operator can add, replace, inspect, or delete a row without an
OTA or reboot. Existing `flood.filter` commands remain compatible. FPF6,
FPF7, and FPF8 files are accepted; FPF1-FPF5 files are rejected and filtering
fails open. Advert name/key, sender/text, application ID, payload-length, route,
probability, enabled-state or extended-path fields and per-byte rate limits use
FPF8. Before downgrading, remove rows with an `appid=` or `by=` option the
older build does not support. Earlier FPF8 builds can reject the whole table even if the
rows are disabled. Tables using only older fields
retain FPF7. Firmware without FPF8 support cannot load an FPF8 table; remove
the new fields before downgrading and keep a copy of the rules.
Older firmware cannot preserve an FPF7 table containing the packed `retry`
action, one-byte `hash:XX` matcher, or `mode=bridge`/`cross` flags; remove those
rows before downgrading. Old firmware rejects such a table and fails open,
which disables its other filter rows too. New firmware loads older rows as
`mode=radio` without changing their behavior.

The former `flood.channel.block` table is now represented by ordinary FPF7
rows. On a generalized repeater, an existing FCB2 file is imported once into
free FPF7 slots and then removed. For example, an old `#wardriving h=4` row
becomes `type=any channel=#wardriving hops=5+ drop`. The default 63-row table can hold
all 31 former general filter rows, all 15 legacy channel-block rows, and the
migrated global `flood.channel.data` gate. Compact STM32WL FPF6 builds cannot
match authenticated channels and retain the older separate gate.

On generalized repeaters, `flood.channel.data*` is a compatibility view over
one ordinary visible FPF7 `type=grp_data ... drop` row. Turning it off creates
or updates that row; turning it on removes the row. Its hop setting maps to
`hops=all` or `hops=N+1+`. There is no hidden GRP_DATA forwarding check ahead
of FPF7. Normal ordering applies, so a matching higher-priority `stop` row can
exempt selected traffic. The compact rule list marks the managed row with
`~data`.

FPF7 and FPF8 bind `in=region:<name>` and `region=<name>` to canonical region names,
not numeric region IDs. Removing, reordering, or reusing a region ID cannot
silently redirect a rule. If the saved name is missing, an input-region match
does not match and a target-region rewrite is skipped. Re-adding the same name
reactivates the rule.

The extended form is:

```text
set flood.rule[.<slot>] type=<type> [mode=radio|bridge|cross|bridge,cross]
    [hops=<range>] [channel=<channel>] [appid=<id>] [hashbytes=any|1|2|2+|3]
    [prefix=<ID[,ID...]>|path=[^]ID>ID...[$]] [in=<input-scope>]
    [name=<advert-name-or-pattern>] [pubkey=<advert-key-or-prefix>] [advtype=<node-type>]
    [sender=<pattern>] [text=<pattern>] [len=<range>] [route=flood|direct|any]
    [battery=<percent-range>] [prob=<1-100>] [enabled=on|off]
    <action> [rate=<N>/min] [by=src|dst|pair|channel]
    [priority=<0-255>] [stop] [tx=fast|slow] [suspend=tempradio]
get flood.rule
get flood.rule.<slot>
del flood.rule.<slot>
del flood.rule all
```

The command must be entered on one line. Match fields in one row are ANDed.
Radio rows are matched against the same immutable packet state captured on
receive, before any rule rewrites its scope. Bridge/cross rows match at their
transport boundary. Only rows for the current mode participate in ordering
and stop processing. Matching rows are then processed
by descending numeric `priority`. At an equal numeric priority, authenticated
channel matches run before raw `hash:XX` matches, raw hashes run before
`channel=*`, and lower slot number breaks the remaining tie. Priority defaults
to `0`; an explicitly higher numeric priority overrides specificity.

Numbered examples replace the selected slots, including factory defaults.
Omit the slot number to add a rule without replacing an occupied slot.

The first matching `stop` row ends the FPF7 forward phase after that row. Higher-order
matches and the stop row still apply; lower-order matches do not. A stop-only
row is therefore an exception to lower-priority FPF7 rows. It cannot undo a
higher-priority drop and it does not bypass hard forwarding gates or the
scope-rewrite and moderation phases. Without a stop row, matching drop and rate rows remain
independent and the highest-order matching scope or region rewrite wins.

Match fields:

- `type=` accepts the same packet names and numeric values as legacy
  `flood.filter`. The positional form remains accepted.
- `hops=` accepts `all`, `N`, `N+`, or `N-M`. The positional form remains
  accepted. Received hops over 3 are written as `hops=4+`.
- `mode=radio|bridge|cross|bridge,cross` selects the admission phase; omitted
  means `radio`. See [bridge and crossover filtering](#filter-bridge-and-radio-crossover-traffic).
- `channel=*|public|meshmapper|#name|hash:XX|128-bit-key|256-bit-key` optionally narrows by
  channel. `channel=*` is an unconstrained wildcard: it performs no channel
  authentication and matches every payload selected by `type=`. Thus
  `type=any channel=*` means every flood payload type. `public`, `meshmapper`, `#name`, and
  raw keys authenticate one channel and narrow the row to `GRP_TXT` or
  `GRP_DATA`. `hash:XX` compares only the visible one-byte group-channel hash.
  `short:XX` and a bare two-digit byte are aliases; saved output uses
  `hash:XX`. This matcher is unauthenticated, has a 1-in-256 collision space,
  and can be selected by a sender, so prefer an exact name or key when known.
  `hash:11` is not an alias for Public: it includes Public and every `0x11`
  collision, while `public` verifies and decrypts with the Public key. This is
  channel authentication, not sender authentication: the group MAC is two
  bytes and the Public key is shared.
- `appid=` selects one [group data application ID](#group-data-application-ids).
  It requires `type=grp_data` and an authenticated channel.
- `hashbytes=any|1|2|2+|3` matches the encoded width of each path hash, independent
  of its value or the hop count. Omitted or `any` means any width; `*` is an
  alias for `any`. It includes zero-hop packets carrying the selected width.
  `2+` matches the supported 2- and 3-byte widths in one rule; a rate limit is
  shared across both widths. Four-byte path hashes are reserved and unsupported.
  Combine this with other match fields as needed; a `prefix=` must satisfy the
  width selector. With `2+`, a 2- or 3-byte prefix narrows the rule to that exact
  width, and saved output shows the prefix. The compact alias is `pb=`.
- `prefix=` is a source-path prefix containing one to three comma-separated
  pbyte IDs. Every ID must use the packet's pbyte width: 2, 4, or 6 hex
  characters for 1-, 2-, or 3-byte paths. Order matters and matching begins at
  the first received path entry. Its short name is `p=`.
- `path=` or `pa=` matches an ordered chain of up to four IDs anywhere in a
  flood path. Separate IDs with `>` or `,`; `^` anchors the first entry and
  `$` the last. Thus `pa=A1>B2` finds adjacent entries anywhere,
  `pa=A1$` selects the most recent relay, and `pa=^A1>B2$` requires exactly
  those two entries. Each ID must use the packet's full 1-, 2-, or 3-byte
  width. Direct paths and TRACE SNR bytes never match. `path=blacklist`
  retains its separate unordered-list behavior.

    Saved older prefix rules keep their start-anchored meaning. When retyping an
    older `path=A1,B2` command, use `prefix=A1,B2` or `pa=^A1>B2` to retain it.

- [`name=` and `pubkey=`](#advert-names-and-public-keys) select the origin of a `type=advert` packet.
- `sender=` (`n=`) and `text=` (`x=`) match decrypted group text. An explicit
  authenticated channel (`public`, `#name`, or a channel key) is required;
  a raw channel hash is insufficient. See [content patterns](#content-patterns).
- `len=` (`l=`) matches payload bytes, using `N`, `N+`, or inclusive `N-M`.
  It excludes the route/path envelope; encrypted padding is part of the payload.
- `battery=` matches the local node's battery percentage (0 to 100), using
  `N`, `N+`, or inclusive `N-M`. An unavailable reading skips the row.
  For example, `set flood.rule type=advert battery=0-49 drop` drops relayed
  adverts while battery is below 50%. See
  [daylight controls](cli_commands.md#schedule-forwarding-around-sunrise-and-sunset)
  for a battery-dependent schedule that begins at sunset. Remove battery
  conditions before downgrading to firmware that cannot read them.
- `route=` (`rt=`) selects `flood`, `direct`, or `any`; `f`, `d`, and `a` are
  short values. Omitted radio rules remain flood-only. Direct/any rows may
  drop, rate-limit, or stop; scope/region rewriting, retry, and TX timing
  require flood-only radio rows.
- `prob=` (`pr=`) applies this rule to approximately that percentage of
  otherwise-matching packets. Values are `1-100`; omitted means `100`.
  A failed roll lets later rules run. This is sampling, not a delivery quota.
  The decision stays the same for the same packet and row during one boot,
  including repeated timing checks and scope rewrites.
- `enabled=off` (`e=off`) retains a row without evaluating it. `on`/`1`
  enables and `off`/`0` disables. Change only this state with
  `set fr.<slot> e=off` and `set fr.<slot> e=on`; the rest of the row stays saved.
- `in=any|none|scoped|allowed|unknown|scope:<name>|[!]region:<name>[,<name>...]` tests the
  original incoming route before any rewrite. `none` means an unscoped flood;
  `scoped` means any transport flood; `scope:name` compares the exact public
  hashtag-derived scope. `region:RDU,DRU` matches either configured region
  when flood-allowed. `!region:RDU,DRU` matches everything outside the list,
  including unscoped floods and scopes that are unknown or denied. The saved
  names and commas may occupy up to 31 bytes. Every name must resolve to a
  configured named region when setting the rule. `allowed` is the legacy
  `require=region` test and includes an
  unscoped packet when the wildcard region allows it. `unknown` means a scoped
  packet that does not resolve to an allowed local region.

Actions:

- `drop` prevents retransmission when the row matches. The strict
  `flood.rule` form requires an explicit action. For backward compatibility,
  only a legacy `flood.filter` row with no rewrite, rate, or stop action means
  drop implicitly.
- `scope=<name>` derives a public transport scope directly from the name; no
  region entry is consulted. `scope=BlackHole86` is therefore a valid
  regionless sink. `region=<name>` is different: it resolves a configured,
  flood-allowed region and one of that region's transport keys.
- A `stop` on a row whose `region=` target is currently unusable is also inert,
  allowing lower-priority safety rules to run. Direct `scope=` targets do not
  have this configuration dependency.
- `rate=N/min` is a per-node, per-row fixed one-minute forwarding limit. It can
  stand alone or accompany a scope/region rewrite. Quota is charged only after
  every other forwarding gate, including moderation, accepts the packet.
  Matching packets share the allowance unless the row specifies `by=`.
- Use `by=src`, `by=dst` or `by=pair` with `req`, `anon_req`, `response`,
  `path` or `txt_msg`. For group text and data, use `by=channel`.
  See [examples](#rate-limits-by-address-pair-or-channel).
- `retry` allows a matching received flood to start the configured retry
  sequence. `retry=on`, `retry=allow`, and `action=retry` are aliases. If the
  table has no active `retry` rows, global retry behavior is unchanged. If it
  has one or more, those rows are a retry allow-list: at least one must remain
  in the ordered, stop-truncated match set. The action may accompany rewrite,
  rate, or stop, but not `drop`; its compact flag is `f=r`.
- `priority=0-255` controls the primary processing order. Higher values run
  first. Equal values use automatic channel specificity (authenticated, then
  raw hash, then wildcard) before slot order. `pri=` is the compact alias.
- `stop` (or `action=stop`) applies this row and prevents lower-order FPF7 rows
  from acting. It can stand alone or accompany drop, rewrite, or rate.
  `allow`, `forward`, and `a` are aliases for the same stop action; they
  do not bypass higher-priority drops, hard forwarding gates, or moderation.

To drop `#bot` floods outside the selected regions and let the other rules
evaluate traffic inside the list, use one rule without `stop`.

```text
set flood.rule type=any channel=#bot in=!region:RDU,DRU,URD drop
```

An earlier matching `stop` can still skip this rule. Before downgrading to
firmware without list or negation support, remove rules that use those features.

### Drop unscoped #bot floods at three or more hops

```text
set flood.rule type=any channel=#bot in=none hops=3+ drop
```

This rule matches authenticated `#bot` group text and group data with three or
more received hops and no incoming transport scope. `in=none` checks the
original packet before any scope rewrite. With a scope present, even one the
repeater cannot resolve to a configured region, the repeater applies its usual
forwarding policy.

### Group data application IDs

To stop forwarding MeshMapper mapping data received at three or more hops,
add this rule on a repeater or Room Server with the extended rule engine.

```text
set fr type=grp_data channel=meshmapper appid=0x01D0 hops=3+ drop
```

Omit `hops=3+` to match every received hop count. For a rate limit instead,
replace `drop` with `rate=6/min`. To filter bridge and crossover traffic at
all hop counts, add `set fr grp_data c=meshmapper appid=464 m=bc d`.

`channel=meshmapper` uses the first 16 bytes of SHA256("MeshMapper/GRP_DATA/v1").
The public key is `301bb0cf9a1450c2e81c43cc66a75f93`. Both `#meshmapper` and
`#wardriving` derive different keys. The default `type=any channel=#wardriving`
rules cover group text and group data sent on the `#wardriving` channel only.

Use decimal 0 through 65535 or `0x` followed by one to four hex digits.
The engine authenticates the channel, then reads the first two decrypted
bytes as a little-endian ID. For example, `D0 01` gives `0x01D0` (464).
A short header or a declared length larger than the remaining plaintext
cannot match. Wildcard and hash-only channels lack a key and cannot be
used with `appid=`. Read the saved ID for slot 1 with `get fr.1 appid`.

### Advert names and public keys

Choose **one** rule for the names you want to stop forwarding.

| Match | Command |
|---|---|
| Only MDJR | `set flood.rule type=advert name="MDJR" drop` |
| Just MDJ0, MDJ1, MDJ2, MDJB and MDJR | `set flood.rule type=advert name="^MDJ[012BR]$" drop` |
| MDJ plus exactly one ASCII character | `set flood.rule type=advert name="^MDJ.$" drop` |
| Any name starting with MDJ, including MDJ and MDJ12 | `set flood.rule type=advert name="^MDJ.*" drop` |
| Any name from an origin whose public key starts with 8F0E8036 | `set flood.rule type=advert pubkey=8F0E8036 drop` |
| Sensor adverts from a specific key prefix | `set flood.rule type=advert advtype=sensor pubkey=8F0E8036 drop` |

Use `advtype=none|chat|repeater|room|sensor` with `type=advert` to match
the node type in the advert. An advert must match every specified field.
The type is a claim by the sender and provides no authentication.

Plain names match the entire name, including spaces and punctuation. Matching
is case-sensitive. A leading `^` or `(?i)` selects the [pattern syntax](#content-patterns).
For example, `name="(?i)^MDJ.$"` also matches mdjr. A dot consumes one byte,
so a multibyte UTF-8 character takes more than one dot. A literal name can be
up to 31 bytes and a pattern up to 63. Unnamed adverts never match a name.

Use the full 64 hex digits of the originating public key to select one node
even if it changes its name. Shorter prefixes can match multiple nodes.
Use complete byte pairs without separators or `0x`. With both selectors in
one rule, the name **and** key must match. Read individual selectors with
`get flood.rule.1 name` or `get flood.rule.1 pubkey` for slot 1.

These rules affect this node's forwarding. They leave Discover history,
local reception, other repeaters and other packet types alone. To also block
bridge and radio crossover traffic, add a separate rule such as
`set flood.rule type=advert name="^MDJ.$" mode=bridge,cross drop`.

Remove rules containing these selectors before downgrading. Older firmware
can reject the entire FPF8 filter table if it contains an advert selector.

### Content patterns

Sender/text patterns are case-sensitive byte matches by default. Add `(?i)`
at the start for ASCII case-insensitive matching. They search anywhere
unless anchored with `^` and `$`. Supported forms include `.`, `[A-Z]`,
`[^0-9]`, `*`, `+`, `?`, grouping, and `|` alternatives. Escape punctuation
with `\` to match it literally; use `[0-9]` for digits. Each pattern is at
most 63 bytes, including `(?i)`. Quote values containing spaces. Case folding
applies to literals and character classes; non-ASCII bytes remain unchanged.

For `Alice: BEACON 123`, `n=^Alice$` matches the display name and
`x=^BEACON` matches the body. They can be combined in one row. The parser
uses the complete fields, including names longer than 31 bytes, and removes
AES zero padding before matching. A message without `:` has no sender field;
a text rule can still inspect its body. Wrong keys and non-text payloads do
not match content rules. Pattern matching shares a 131,072-operation budget
across the rules in one evaluation. Exhausting it rejects the packet rather
than granting an unverified allow, rewrite, or retry action. Keep patterns
short and specific.

```text
# Block BEACON messages on this channel.
set fr grp_txt c=#local x="^BEACON" d

# Block either complete sender name, ignoring ASCII letter case.
set fr grp_txt c=public n="(?i)^(Alice|Bob)$" d

# Exempt Alice from lower-order general rules, then block everyone else.
set fr grp_txt c=#local n="^Alice$" pri=200 a
set fr grp_txt c=#local d

# Temporarily disable an occupied row without deleting its settings.
set fr.4 e=off
set fr.4 e=on

# Block floods whose most recent relay has this 3-byte ID.
set fr any pa=A1B2C3$ d
```

The allow exception remains subject to separate moderation and normal
forwarding gates. A sender name is freely chosen message text, not a verified
public-key identity. Legacy `flood.moderation` keeps its existing exact,
case-insensitive name matching.

Rows using the same channel key reuse the initial authentication verdict.
Content patterns also decrypt into temporary scratch for matching. Neither
the verdict cache nor plaintext survives the receive evaluation. A `hash:XX`
row skips authentication and uses only the one visible byte.

The global retry controls remain hard gates. A `retry` row does not override a
zero `flood.retry.count`, path/type attempt caps, disabled forwarding,
`flood.retry.advert`, a drop verdict, or any other forwarding rejection.
`flood.retry.bridge` independently chooses ordinary retry or bridge-bucket
completion for an allowed packet. The selector applies to received floods;
locally originated floods retain the normal global behavior.

These examples use unnumbered commands to keep existing rules in place.
Run `get flood.rule` to see which slots were assigned.

```text
# If #rgdata arrives unscoped with more than 3 received hops, add
# the regionless #BlackHole86 scope.
set flood.rule type=grp_data hops=4+ channel=#rgdata in=none scope=BlackHole86

# Rewrite the exact incoming #usa scope to #BlackHole86 for #rgdata.
set flood.rule type=grp_data channel=#rgdata in=scope:usa scope=BlackHole86

# Match a two-byte source-path prefix and cap forwarding at 10 per minute.
set flood.rule type=any prefix=860C rate=10/min

# Keep authenticated #rgdata at two hops or less out of lower-priority FPF7
# rules. Hard gates and separate tables still apply.
set flood.rule type=grp_data hops=0-2 channel=#rgdata priority=200 stop

# Retry received Public and #hamradio floods, using bridge completion.
# Once these rows exist, other received floods are not retried.
set flood.retry.bridge on
set flood.rule type=any channel=public retry
set flood.rule type=any channel=#hamradio retry

# Fall back to an unauthenticated one-byte match if only the visible hash is known.
set flood.rule type=any channel=hash:A7 retry

get flood.rule
```

Public's visible channel hash is `0x11`, so a `hash:11 drop` row also matches
Public unless an earlier exact-channel rule stops it. This standalone example
preserves authenticated Public while dropping other packets that use the same
visible byte:

```text
set flood.rule type=any channel=public retry stop
set flood.rule type=any channel=hash:11 drop
```

The Public rule's MAC/decrypt check must succeed before its `stop` applies. A
colliding channel misses that rule and reaches the hash drop. With equal
numeric priorities, authenticated-channel specificity automatically puts the
Public rule first regardless of slot order. Without `stop`, both rows match
Public and the sticky drop wins. Remove `retry` from the Public row if the
exemption should not also opt Public into flood retry. An explicitly higher
numeric priority on the hash rule remains an operator override.

The 240 KB STM32WL profiles keep `MESH_ENABLE_FLOOD_RULE_ENGINE=0` and retain
the persistent compact FPF6 `flood.filter` and blacklist syntax below. They
still perform filtering, but omit the generalized `flood.rule` parser and
extended fields. No partition size is changed by this feature.

The compatible filter and blacklist commands are:

```text
set flood.filter.blacklist <ID[,ID...]>
set flood.filter.blacklist.<slot> <ID[,ID...]>
get flood.filter.blacklist
get flood.filter.blacklist.<slot>
del flood.filter.blacklist
del flood.filter.blacklist.<slot>
set flood.filter <type> [hops] [path=blacklist] [scope=<name>] [require=region] [tx=slow] [suspend=tempradio]
set flood.filter.<slot> <type> [hops] [path=blacklist] [scope=<name>] [require=region] [tx=slow] [suspend=tempradio]
get flood.filter
get flood.filter.<slot>
del flood.filter.<slot>
del flood.filter all
```

The blacklist holds up to 255 unique 3-byte repeater IDs on ESP32 builds and
18 on other builds. Each is written as six hexadecimal digits. For example:

```text
set flood.filter.blacklist A1B2C3,D4E5F6,112233
set flood.filter.blacklist.4 445566
set flood.filter any all path=blacklist
```

This is intended for abuse containment, such as refusing to retransmit floods
that repeatedly enter the mesh through known internet gateways dumping bulk
traffic. The list is shared by every FPF7 row and scope-rewrite row that uses
`path=blacklist`; it is not copied into each rule.

An unnumbered `set` replaces the list with up to 18 IDs, the largest command
that fits every CLI transport. A numbered `set` writes a batch of up to 18 IDs
beginning at an existing slot or the next consecutive slot. This is how an
ESP32 list grows beyond 18. Deleting a numbered entry compacts the entries
after it. Unnumbered `get` reports the total and prints the leading IDs that
fit; numbered `get` retrieves one specific entry.

`path=blacklist` is an unordered precondition on that row. With 3-byte path
hashes, one or more exact blacklist hits qualifies the packet. With 2-byte
path hashes, two or more received path entries must match the first two bytes
of listed IDs. Each received entry is counted at most once. A 1-byte path
never qualifies. The IDs may occur anywhere in the received path; neither
their list order nor their path order matters.

Without a slot number, `set` reuses an identical row or selects the first empty
slot. Use a slot number to replace a row whose match or action is changing.
Omitting the hop expression means `all` (`0-63`).

Numbered `get flood.rule.N` and `get flood.filter.N` normally use descriptive
field names. On generalized builds, a reply that would be too long uses the
complete `set fr.N ...` spelling below. `get fr.N` always requests that spelling.
If even the short command exceeds one reply, it returns
`Err - compact command exceeds reply size` instead of a partial command.
Saving such a rule still succeeds and reports that its details exceed the
reply size.

### Read daily activity

For activity, run `get fr.stats.3` for slot 3. `get flood.rule.stats.3` and
`get flood.filter.stats.3` use the same counters. Compact repeaters support the
`flood.filter` form. Use page `0` for today and the preceding two UTC days,
page `1` for the next three days, and page `2` for the oldest day in the week.
The default is page `0`. The Wio-E5 Mini Repeater omits activity counters to
fit its 240 KiB application region and 16 KiB filesystem.

Each row shows the day's packet total, the number of packets the selected rule
acted on, and the percentage. The packet total is shared across rules. A
packet contributes once per radio, bridge, or crossover filter evaluation.
The selected rule contributes once to that evaluation when it drops or
rate-limits the packet, changes its scope, allows a retry, or stops a later
matching rule. A day without traffic shows `n/a` for the percentage.

Counters require a UTC clock and reset on reboot. Replacing or deleting a rule
clears that slot's action counts. Disabling or enabling it keeps its counts.

### Shorthand for copying rules

On generalized repeaters and ESP32 room servers, `fr` is a shorter name
for `flood.rule`. Both forms use the same parser, validation, permissions, and
saved rows. Short and full field names can be mixed in either command.
`fr` requires an explicit action, just like `flood.rule`.

These commands set exactly the same rule:

```text
set flood.rule.3 type=any channel=#wardriving hops=all mode=bridge,cross drop
set fr.3 any c=#wardriving m=bc d
```

| Full form | Short form | Meaning |
| --- | --- | --- |
| `flood.rule[.N]` | `fr[.N]` | Same rule table for `get`, `set`, and `del`. |
| `type=any` | `any` or `*` | First token: any payload type. Named/numeric types also work, with optional `t=`. |
| `hops=N`, `N+`, `N-M`, or `all` | `h=N`, `h=N+`, `h=N-M`, or `h=*` | Hop condition; a bare range also works. Omitted means all hops. |
| `mode=radio`, `bridge`, `cross`, `bridge,cross` | `m=r`, `m=b`, `m=c`, `m=bc` | Select the admission path. Omitted means radio; `cb`, `b,c`, and `c,b` also mean both transport paths. |
| `channel=...` | `c=...` | Same authenticated name/key or explicit `hash:XX` matcher. |
| `prefix=...` | `p=...` | Ordered path prefix. |
| `path=[^]ID>ID...[$]` | `pa=...` | Ordered chain anywhere, or anchored at either end. |
| `sender=...`, `text=...` | `n=...`, `x=...` | Patterns on an authenticated group-text channel; leading `(?i)` ignores ASCII letter case. |
| `len=N`, `N+`, or `N-M` | `l=...` | Payload-byte range. |
| `route=flood`, `direct`, `any` | `rt=f`, `rt=d`, `rt=a` | Route class. |
| `prob=N`, `enabled=on/off` | `pr=N`, `e=1/0` | Sample matches or retain a disabled row. |
| `hashbytes=any`, `1`, `2`, `2+`, or `3` | `pb=*`, `1`, `2`, `2+`, or `3` | Encoded path-hash width, even with zero hops; `2+` matches 2 and 3. |
| `path=blacklist` | `p=bl` | Shared unordered blacklist; repeater only. |
| `in=any`, `none`, `scoped`, `allowed`, `unknown` | `i=*`, `i=n`, `i=s`, `i=a`, `i=u` | Incoming scope condition. |
| `in=scope:name`, `in=region:A,B`, `in=!region:A,B` | `i=s:name`, `i=r:A,B`, `i=!r:A,B` | Match a scope, any listed region, or traffic outside the region list. |
| `drop` | `d` | Drop matching traffic. |
| `scope=name`, `region=name` | `s=name`, `r=name` | Rewrite to a public scope or configured region. |
| `rate=N/min` | `q=N` | Per-row forwarding allowance. |
| `by=src`, `by=dst`, `by=pair` | Same | Count addressed packets by sender, destination or ordered pair. |
| `by=channel` | Same | Count group packets by the visible channel hash. |
| `priority=N` | `pri=N` | Higher values run first. |
| `stop`, `retry` | `s`, `r` | Stop later rules or allow the configured flood retry. |
| `allow`, `forward` | `a` | Same action as `stop`; other forwarding gates still apply. |
| `tx=slow`, `suspend=tempradio`, `retry` | `f=s`, `f=t`, `f=r` | Flags can combine, for example `f=str`. |

The `=` distinguishes `s=name` (scope) from `s` (stop), and `r=name`
(region) from `r` (retry). Short forms keep the same action restrictions;
for example, `m=bc r` is rejected because transport rules cannot enable retries.

### Filter every 1-byte flood path

```text
set flood.rule type=any hashbytes=1 drop
```

The equivalent short command is `set fr any pb=1 d`. This adds a rule in a free
slot without replacing the default rules. It stops this node forwarding all
1-byte flood packets, including advertisements and relayed login/admin traffic;
direct routes and local delivery are unchanged. Use a narrower `type=` or
`channel=` if those floods must remain reachable. Use `hashbytes=2` or `3` for
an exact width, or `set fr any pb=2+ d` to drop both larger supported widths with
one rule. Use `get fr.<slot>` to copy the saved command.

Width-only rules require updated firmware. Existing rules remain unchanged and
the table uses no additional RAM or storage. Before downgrading to firmware
without this selector, remove width-only rules: its older reader considers them
invalid and can reset the rule table to defaults.

```text
get fr.3
```

Returns a complete command ready to copy:

```text
set fr.3 any m=bc c=#wardriving d
```

The compact reply omits default values and prints specific payload types as
numbers. `get fr` lists the table. `set fr ...` without a slot reuses an
identical rule or adds it to the first empty slot. `del fr.3` removes slot 3;
`del fr all` clears the forward rules.

Private keys are still hidden in replies. A displayed `c=key:XXXXXXXX` is a
local reference to the exact key in an active rule on that device, so it can
be pasted to edit or copy a rule there. On another device, or after deleting
the last rule holding that key, supply the original key instead. An unknown
or ambiguous reference is rejected; it never becomes an unauthenticated
channel-hash match.

Other repeater families have short names too, with identical arguments,
slot numbers, validation, persistence, and permissions:

| Full family | Short family | Commands |
| --- | --- | --- |
| `flood.moderation` | `fm` | `get`, `set`, `del` |
| `flood.channel.scope` | `fs` | `get`, `set`, `del` |
| `flood.channel.scope.require` | `fsr` | `get`, `set`, `del` |
| `flood.filter.blacklist` | `fb` | `get`, `set`, `del` |
| `flood.advert` | `fa` | `get`, `clear` |

For example, `get fa key 1` inspects a full advert key and `clear fa all`
clears the advert limiter history. Companions do not expose these repeater
families. Compact FPF6 profiles retain their compiled legacy commands and
their family aliases, but do not expose `fr` or the new generalized fields.

### Scope actions and legacy rules

A legacy row without `scope=` is the existing drop action. On extended builds,
an explicit `drop` has the same result, while `rate=` by itself creates a
rate-only row. A row with `scope=` adds transport scope to an unscoped packet
or replaces the codes on an already-scoped packet. The scope name is normalized
with a leading `#`, and the 128-bit transport key is derived directly from that
hashtag. The name does not need to exist in the region list and is not added to
it. Public names up to 30 characters are accepted; private `$` scopes are not.

`require=region` is the legacy spelling of `in=allowed`. The repeater evaluates the packet's
original route before any rewrite in that receive pass. An incoming transport
scope must match a locally allowed region; an unscoped flood must be allowed by
the wildcard region for that row to match. If the check fails, the repeater skips
that row and evaluates the packet under its normal region policy. Other scope rows still
apply in their normal order.

When multiple scope or region rows match, the highest numeric-priority row
wins. Equal priorities use authenticated channel, raw hash, then wildcard
specificity before the slot-number tie-break.
Rewrite rows do not approve a packet: any matching drop row and every remaining forwarding gate can
still reject it. A filter-assigned scope is trusted without local region-list
validation, but `repeat`, `flood.max`, loop detection, and
moderation still apply. By default, a changed scope bypasses inbound `rxdelay`,
then is retransmitted with zero `txdelay` and the highest outbound queue
priority. Add `tx=slow` to use an effective inbound `rxdelay` base of
`max(2, configured rxdelay * 2)`, retain normal queue priority, and force the
maximum `txdelay` factor of `2.0`; the randomized transmit delay ranges from
zero through ten packet airtimes. `tx=fast` explicitly restores the default.
Selecting the scope already present does not grant special treatment. Active
radio transmission, CAD, and airtime-budget limits are unchanged.

On generalized repeaters, forward rules, `flood.channel.scope` rewrite rows,
the shared blacklist, and the `flood.channel.data` compatibility state are one
atomic FPF7/FPF8 policy image. Existing `/flood_ch_scope`, `/flood_filter_bl`, FPF6,
and FCB2 data is imported once; the old files are removed only after the new
image verifies and commits. Compact FPF6 repeaters retain separate files.
Deleting the blacklist leaves `path=blacklist` rows in place but dormant until
IDs are configured again. Path hashes are truncated routing identifiers and
are not authenticated proof that a particular repeater—or a particular
person—handled a packet. ESP32 room servers reject blacklist commands.

On first initialization, flood-filter slot 1 is seeded with:

```text
set flood.filter.1 0x0C all suspend=tempradio
```

This is a normal editable row. After the table has been saved, deleting it
remains persistent across reboot; the firmware does not recreate it. Run the
same command to restore the exact seeded row, or omit `.1` to preserve existing
slot assignments and use the first empty slot. Operators may add
`suspend=tempradio` to any other row that should be skipped while either
`tempradio` or `tempradio2` is active. This includes scheduled temporary
profiles. The row resumes once both temporary sessions have ended.

Suspension does not approve a packet or bypass the rest of the filter table. It
skips that row, then evaluation continues with the next row and the remaining
forwarding gates. An ordinary drop `any` row therefore still applies during
the temporary-radio window unless an earlier matching stop row ends FPF7
processing. `repeat`, `flood.max*`, region handling, loop detection, and the OTA
subsystem's own hop limit also remain in force.

Standard traceroute uses direct routing and bypasses `mode=radio` filters.
Explicit bridge/cross filters can also match direct traffic at those transport
boundaries; the built-in channel rule does not match TRACE packets. For a
custom flood-form trace, `type=any`, explicit `trace`, scope, region, rate, and
drop rows all behave normally. The stock core does not normally flood-forward
TRACE packets.

### Remote-administration lockout warning

There are no hidden payload-type or short-hop exemptions in FPF7. Drop and
rate rules can block `req`, `response`, `txt_msg`, `anon_req`, `path`, ACK, and
multipart traffic beginning at hop `0` when their match fields say so.

A flooded login starts as `ANON_REQ`; its reply is commonly a `PATH` packet
carrying an encrypted `RESPONSE`. Before a direct return path is established,
administrative replies and CLI text can also be flooded. Transit repeaters do
not have the session key and cannot distinguish those encrypted admin exchanges
from ordinary peer packets with the same outer type. A rule therefore affects
the complete outer packet class, not only packets that ultimately authenticate
as administrators. Keep a serial or other recovery path and stage broad
deny/rate rules carefully.

Hop expressions are based on the path count when this repeater receives the
packet:

- `N` matches exactly `N` received hops.
- `N+` matches `N` or more received hops.
- `N-M` matches the inclusive range.
- `all` matches `0` through `63` hops.
- `0+`, `all`, and omitting the hop expression are equivalent. `get` reports
  the stored range using the canonical spelling `all`.

Examples:

```text
# Stop forwarding group data once it arrives with four or more path entries.
set flood.filter grp_data 4+

# Stop long adverts, while still allowing shorter adverts.
set flood.filter.2 advert 6+

# Keep LoRa OTA floods from crossing this repeater at path counts 2 through 4.
set flood.filter.3 ota 2-4

# Assign #local scope to group text without requiring #local in the region map.
set flood.filter grp_txt all scope=local

# Rewrite only packets whose incoming region was already acceptable.
set flood.filter grp_data all scope=local require=region

# Rewrite matching blacklisted paths without fast-tracking their retransmission.
set flood.filter grp_data all path=blacklist scope=local tx=slow

# Drop matching flood types after the unordered path blacklist qualifies.
set flood.filter.blacklist A1B2C3,D4E5F6,112233
set flood.filter any all path=blacklist

# Apply a hard ceiling to flood payload types at 12 or more received hops.
set flood.filter any 12+
```

### High-traffic mesh example

This preset limits request and group-data propagation early while allowing the
login-capable response, anonymous-request, and path types to travel farther:

```text
set flood.filter req 3+
set flood.filter response 9+
set flood.filter 0x06 3+
set flood.filter 0x07 9+
set flood.filter path 9+
set flood.filter control 1+
get flood.filter
```

| Rule | Stops retransmission when received with |
| --- | --- |
| `req 3+` | 3 or more path entries |
| `response 9+` | 9 or more path entries |
| `0x06 3+` (`grp_data`) | 3 or more path entries |
| `0x07 9+` (`anon_req`) | 9 or more path entries |
| `path 9+` | 9 or more path entries |
| `control 1+` | 1 or more path entries |

On a new generalized repeater table, the eight factory rules occupy slots
1 through 8, so these unnumbered commands normally fill slots 9 through 14.
ESP32 room servers and compact tables seed only OTA and use slots 2 through 7.
Existing tables may choose different
free slots. All six rules take effect at the thresholds shown; there are no
hidden short-hop exceptions. The Control rule allows a flood received with
path count `0` to be forwarded
once, then stops it at the next repeater. Normal node-discovery Control packets
are direct zero-hop packets and bypass these `mode=radio` rules. These rules affect
only retransmission by the repeater; local reception and logging remain
unchanged.

Accepted payload names are:

| Value | Short name | Full name |
| --- | --- | --- |
| `0x00` | `req` | `PAYLOAD_TYPE_REQ` |
| `0x01` | `response` | `PAYLOAD_TYPE_RESPONSE` |
| `0x02` | `txt_msg` | `PAYLOAD_TYPE_TXT_MSG` |
| `0x03` | `ack` | `PAYLOAD_TYPE_ACK` |
| `0x04` | `advert` | `PAYLOAD_TYPE_ADVERT` |
| `0x05` | `grp_txt` | `PAYLOAD_TYPE_GRP_TXT` |
| `0x06` | `grp_data` | `PAYLOAD_TYPE_GRP_DATA` |
| `0x07` | `anon_req` | `PAYLOAD_TYPE_ANON_REQ` |
| `0x08` | `path` | `PAYLOAD_TYPE_PATH` |
| `0x09` | `trace` | `PAYLOAD_TYPE_TRACE` |
| `0x0A` | `multipart` | `PAYLOAD_TYPE_MULTIPART` |
| `0x0B` | `control` | `PAYLOAD_TYPE_CONTROL` |
| `0x0C` | `ota` | `PAYLOAD_TYPE_OTA` in this fork |
| `0x0D` | `13` | reserved |
| `0x0E` | `14` | reserved |
| `0x0F` | `raw_custom` | `PAYLOAD_TYPE_RAW_CUSTOM` |

Decimal values `0` through `15`, hexadecimal values `0x00` through `0x0F`, the
full `PAYLOAD_TYPE_*` names, and `any` are also accepted. Upstream currently
reserves `0x0C`; this fork assigns it to LoRa OTA. Rows are suspended during
temporary-radio operation only when explicitly configured that way.

## Moderate group text by channel and username

Use `flood.moderation` for flood `GRP_TXT` messages. The repeater validates and
decrypts the selected channel, extracts the display name before the first `:`,
then applies the rule:

```text
set flood.moderation <channel> <sender> <action> [action...]
set flood.moderation.<slot> <channel> <sender> <action> [action...]
get flood.moderation
get flood.moderation.<slot>
del flood.moderation.<slot>
del flood.moderation all
```

Channels can be specified as:

- `public` for the built-in Public channel
- `#name` for a well-known hashtag channel
- a 128-bit or 256-bit channel key in hexadecimal

The key is stored locally so packets can be authenticated and decrypted. It is
not included in `get flood.moderation` output.

Available actions are:

- `drop` - do not retransmit any matching message
- `rate=X/min` - retransmit at most `X` messages per local 60-second window
- `hops=N` - do not retransmit when the received path count is `N` or higher
- `path=H1[,H2,H3]` - require the first one to three path hashes to match
- `path=*` - match every path; this is the default

`fm` is the short family name. Its option aliases are `d` for `drop`,
`q=N` for `rate=N/min`, `h=N` for `hops=N`, and `p=...` for `path=...`.
`q=N/min` and `q=N/m` are also accepted; mixed duplicate rate/drop options
are rejected just as in the full form.

At least one of `drop`, `rate=X/min`, or `hops=N` is required. Rate and hop
limits can be combined. `rate=0/min` is equivalent to `drop`.

### Per-user, per-channel rate limits

Rate limits require an exact username; `*` is not accepted for a rate rule.
Username comparison is ASCII case-insensitive, and names containing spaces must
be quoted. A rule's counter is independent from rules for the same name on
other channels, so this directly supports "X messages per minute from user X
on channel Y." Counters are local to this repeater and reset on reboot.

```text
# At most five Public-channel messages per minute from this display name.
set flood.moderation public "Noisy User" rate=5/min

# A separate limit for the same name on #local.
set flood.moderation #local "Noisy User" rate=10/min

# Combine a rate limit with a maximum forwarding distance.
set flood.moderation public alice rate=4/min hops=5

# Same rule using short names.
set fm public alice q=4 h=5
```

The wildcard sender `*` works with a hop restriction, including for names
longer than 31 bytes. Exact configured names remain limited to 31 bytes.
Moderation settings retain the FGM1 format and use staged writes, readback,
and backup recovery. A failed save is reported as unconfirmed because a
failure after publication can leave the new settings available on reboot.

### Match the start of a path

Path matching accepts one-, two-, or three-byte hashes. Every hash in one rule
must use the same width, and matching always starts at the beginning of the
received path:

```text
set flood.moderation #local bot drop path=A1B2C3,D4E5F6
set flood.moderation public alice rate=3/min path=71
```

A path-qualified rule cannot match a zero-hop packet and does not match until
the packet contains all path entries listed by the rule.

## How the forwarding controls combine

A flood packet is retransmitted only if it passes every applicable control. In
other words, the controls combine as deny rules:

1. `flood.channel.scope.require` evaluates a listed group channel against the
   original incoming scope; unlisted group channels bypass the later region
   gate while the table is active.
2. `flood.channel.scope` tries a path-qualified channel row before that
   channel's ordinary fallback, then adds or replaces the scope from either a
   configured region or a direct `scope=<name>` target.
3. All extended `flood.rule` match fields are evaluated against the same
   original incoming packet. Matches are ordered by descending numeric
   priority, then authenticated/raw-hash/wildcard channel specificity, then
   ascending slot. The first matching `stop` row removes every later FPF7
   match. The highest-order remaining `scope=` or `region=` row may replace the
   channel-scope result; a direct scope does not require a region-list entry.
4. `repeat` and `flood.max*` are checked.
5. The FPF7 forward phase, including any row managed through
   `flood.channel.data*`, applies drop and rate decisions using that saved
   match result. No packet type or short-hop range is silently exempted.
6. Region and loop-detection rules are checked; a regionless scope assigned by
   either table is already trusted when it has no region-list match, except
   that it cannot rescue a channel rejected by
   `flood.channel.scope.require`.
7. `flood.moderation` checks decrypted group text, username, rate, hops, and
   path. If it accepts the packet, matching general-rule rate counters are
   charged immediately before retransmission is approved.

The first denial is enough to prevent retransmission. A packet that is denied
can still appear in local logs or MQTT output, unless a separate
`mode=bridge` rule blocks MQTT packet publication. Moderation runs last because its
rate counters are charged only for packets that pass every other forwarding
control and will actually be retransmitted.

## Delegate filter management

On repeaters, ACL permission `5` is the filter-manager role:

```text
setperm <companion-public-key-hex> 5
```

A filter manager can read non-secret operational status and manage `repeat`,
`loop.detect`, `flood.max*`, `flood.channel.data*`,
`flood.filter*`, `flood.rule*`, `fr[.N]`, and `flood.moderation*`, including
the `fm`, `fb`, and `fa` aliases. Delegated `get` access uses an
explicit allowlist: it cannot retrieve guest, WiFi, MQTT, bridge, or other
credentials, and it cannot change regions, ACL entries, radio settings, or
unrelated administrator settings. Because `flood.filter scope=` derives a
public hashtag key directly, a filter manager can configure that action without
region-manager permission; it still cannot edit the region hierarchy.

ESP32 room servers use their existing administrator check for remote
`fr`, `flood.rule`, and `flood.filter` commands; they do not grant this table through
permission `5`.

ACL permission `4`, the region/scope-manager role, can read, add, replace, and
delete `flood.channel.scope` and `flood.channel.scope.require` rows and manage
regions. This lets the same delegate create target regions, assign forced
scopes from regions or direct hashtag names, and select the channels that
require valid incoming scopes. The `fs` and `fsr` aliases retain this role.

Admin CLI sessions and these delegated roles use the same setters and
validation as the serial console. On enrolled builds, the aliases also work
inside [signed fleet commands](fleet_management.md), for example:

```text
fleet send 3 set fr.4 grp_txt c=public x="^BEACON" d
fleet send 3 set fr.4 e=off
```

Fleet enrollment, signature, expiry, replay, and command-size checks still
apply. An ordinary channel message cannot authorize a filter change.

## Security limitations

Public and hashtag channels use shared, well-known keys. A valid channel MAC
proves that the sender knew the channel key; it does not identify a person.
The `<sender>` value is an unverified display name and can be spoofed. Path
hashes are truncated routing hints and can collide or be manipulated; they are
not authenticated user identities.

Use username and path rules as traffic moderation, not as an authorization
boundary. For a strict network boundary, combine these tools with region ACLs,
private transport/channel keys, and controlled device access.

## Filter bridge and radio crossover traffic

The `mode=` matcher selects a separate admission phase within the same
`flood.rule` / `flood.filter` table:

| Mode | Where the rule applies |
| --- | --- |
| `radio` | Ordinary LoRa forwarding; flood-only by default, or opt into direct routes with `route=`. This is the default mode. |
| `bridge` | Packets entering or leaving an RS232 or ESP-NOW bridge, and MeshCore RX/TX packet publication through MQTT. |
| `cross` | Transmissions copied to the other radio profile, including a copy's retries. The same-profile transmission remains eligible. |
| `bridge,cross` | Both transport paths using one rule. `cross,bridge` is equivalent. |

The third built-in repeater filter is:

```text
set flood.rule.3 type=any channel=#wardriving hops=all mode=bridge,cross drop
get flood.rule.3
```

The equivalent short command is `set fr.3 any c=#wardriving m=bc d`.
Use `m=b` for bridge only or `m=c` for crossover only.

It authenticates both `GRP_TXT` and `GRP_DATA` against the public `#wardriving`
channel key. A different channel with the same one-byte hash is not blocked.
It covers every hop count, including zero-hop/local messages, flood routes and
direct routes. It remains active during temporary-radio sessions and with
`radio2.cross on`: enabling crossover makes a copy eligible, but does not
override the filter. The second built-in rule still permits ordinary
`#wardriving` forwarding through two received hops (the final retransmission
has three path hops); the third rule keeps those messages on their originating
radio profile.

Bridge filtering runs in both directions before bridge deduplication, inbound
queueing, serial writes, ESP-NOW queueing, or MQTT packet publication. It
applies with either `bridge.source rx` or `bridge.source tx` and with wrapped or raw
ESP-NOW framing. MQTT here is the observer packet output; this does not add
MQTT-to-LoRa injection or filter MQTT status/telemetry. Local reception and
local packet logs remain available. Switching one radio between profiles is
covered by `cross`; the bridge's WiFi channel is a separate setting.

Transport modes support `drop`, `rate=X/min`, `priority=`, and `stop`, with the
existing type, channel, hops, prefix, blacklist, incoming-scope and
`suspend=tempradio` matchers. Scope/region rewrites, retry actions, and TX
timing actions are rejected in these modes. Ordering and `stop` apply only to
rules in the current mode: a radio exception cannot bypass a bridge/cross
drop. A combined rule shares one rate counter across bridge and cross
admission attempts; retries count too. A rejected queue insertion can consume
an admission allowance. Queued packets already admitted are not recalled by
editing a rule. Same-profile transmissions use the ordinary radio policy.

`get flood.rule.N` shows `mode=`; the overview marks each row with its mode.
Modes are persistent, case-insensitive, and apply immediately to new admission
attempts. `radio` cannot be combined with `bridge` or `cross` in a single row.
For transport rules, hop and scope matchers see the packet at that boundary:
a TX/crossover packet can already contain an appended hop or rewritten scope.
The built-in rule uses all hops and any scope, so these changes cannot bypass it.
On ESP32 room servers, add a transport rule explicitly; their factory table
still has only the OTA row. Companions and compact FPF6 builds do not expose
this generalized filter table.

A one-time upgrade changes the exact unchanged previous factory radio row
(`#wardriving hops=5+`) to `hops=3+`, even if it was moved to another slot.
Modified, disabled, or deleted rows are preserved, as are the other rules in
the table. This permits reception through two hops and one final
retransmission with three path hops. A later explicit choice of `hops=5+`
is retained across reboots.

The bridge/crossover row is not added to existing tables automatically.
To add it without replacing another rule,
omit the slot number (repeating the identical command reuses its row):

```text
set flood.rule type=any channel=#wardriving hops=all mode=bridge,cross drop
get flood.rule
```

To allow only bridge traffic while retaining the crossover block, replace the
third rule with `mode=cross`. Use `mode=bridge` to retain only the bridge block.
Use `del flood.rule.3` to remove both, after checking that slot 3 is still the
built-in rule. Removing it does not change the separate LoRa hop-limit rule.

## Restore the factory-seeded rows

### Unscoped request and group-data limits

Slots 4 and 5 stop a repeater from adding an eleventh hop to an unscoped
request (`req`) or group-data packet (`group_data`, also called `grp_data`).
A packet received with nine hops can still be forwarded if other rules allow it.
These rules leave scoped floods, direct traffic, anonymous requests, group
text and bridge/crossover traffic alone.

On the first upgrade, repeaters with at least five slots add the pair only
when slots 1–3 still match the original factory rules and no custom filters
are present. Edited, disabled, deleted and cleared rules are preserved.
Removing either or both new rules later persists across reboots.

Run `get fr` to inspect your rules. To add the pair to a customized table
without replacing occupied slots, use the unnumbered commands.

```text
set flood.rule type=req hops=10+ in=none drop
set flood.rule type=group_data hops=10+ in=none drop
```

### Rate limits by address, pair or channel

Generalized repeaters allow six REQ floods per sender byte in slot 6,
six PATH floods in slot 7 and six ANON_REQ floods in slot 8. A seventh
REQ from `A7` cannot use its PATH or ANON_REQ allowance or the REQ
allowance for `B2`. These defaults cover scoped and unscoped radio floods
at all hop counts. Direct routes, local delivery, bridge traffic and
crossover traffic are unaffected. Other rules, including the ten-hop drop,
still apply.

Each rule starts a fixed 60-second window with its first accepted forward.
All counters in that row reset together. A dropped packet consumes no quota.
Each node keeps its own counters in RAM. Rebooting clears them.

| Example rule | What the repeater will forward per window |
| --- | --- |
| `type=req rate=10/min` | Ten matching requests in total. |
| `type=req rate=10/min by=src` | Ten per sender byte across all destinations. |
| `type=req rate=10/min by=dst` | Ten per destination byte across all senders. |
| `type=path rate=6/min by=src` | Six PATH packets per replying node's sender byte. |
| `type=anon_req rate=6/min by=src` | Six anonymous requests per sender key prefix, including login attempts. |
| `type=response rate=10/min by=pair` | Ten standalone replies per tracked sender and destination pair. |
| `type=txt_msg route=flood rate=10/min by=src` | Ten flooded peer messages per sender byte. |
| `type=txt_msg route=flood rate=10/min by=dst` | Ten flooded peer messages per destination byte. |
| `type=grp_txt rate=10/min by=channel` | Ten group texts per channel hash. |
| `type=grp_data rate=5/min by=channel` | Five group data packets per channel hash. |
| `type=any rate=10/min by=channel` | Ten group texts and data packets combined per hash. Other types bypass the rule. |
| `type=trace route=flood rate=5/min` | Five flood traces in total. Ordinary direct traceroute is unaffected. |

Peer text limits are optional. The following command adds a rule for
one-to-one texts sent by flood, including scoped floods. It leaves direct
routes and group messages alone. The rule can also count remote commands
and replies carried in encrypted `txt_msg` packets.

```text
set flood.rule type=txt_msg route=flood rate=10/min by=src
```

All `by=` options accept 0 through 15 per minute. Shared rules without
`by=` accept 0 through 65534. Single-byte rules track all 256 values.
Different nodes can share a byte. For ANON_REQ the sender byte is the first
byte of the supplied public key. A busy node can exhaust its PATH allowance
answering several users, including logins. A response embedded in a PATH
packet counts only as PATH.

`by=pair` distinguishes `A7` sending to `B2` from `B2` sending to `A7`.
Each rule tracks the first 42 distinct pairs forwarded in the window. All
additional pairs share one extra allowance at the same rate. A rejected
packet never reserves a slot. The next window starts with an empty table.

`by=channel` uses the visible one-byte hash, so colliding channels share
an allowance. A named rule such as `set fr grp_txt c=#bot q=10` still
checks the channel key. Use `flood.moderation` for a sender's display name
on a specific channel. The `by=` options cannot be combined with sender
or message text patterns.

Run `get fr.6`, `get fr.7` and `get fr.8` to inspect the slots. If slot 6
is still the factory REQ limit, replace it to allow ten per destination.
Adding a second rule with an unnumbered command would leave both limits active.

```text
set fr.6 req q=10 by=dst
get fr.stats.6
```

Upgrades add slots 6 and 7 to an unchanged factory table with at least
seven slots, then slot 8 where available. Edited, deleted or disabled
rules are preserved. To add the
defaults manually to a custom table without replacing occupied slots, use
`set fr req q=6 by=src`, `set fr path q=6 by=src` and
`set fr anon_req q=6 by=src`. ESP32 room servers
with the generalized engine support the same syntax and keep their OTA-only
factory table.

### Restore all eight repeater rules

The repeater's factory-seeded forwarding rows can be restored through the CLI:

```text
set flood.rule.1 type=ota hops=all drop suspend=tempradio
set flood.rule.2 type=any channel=#wardriving hops=3+ drop
set flood.rule.3 type=any channel=#wardriving hops=all mode=bridge,cross drop
set flood.rule.4 type=req hops=10+ in=none drop
set flood.rule.5 type=group_data hops=10+ in=none drop
set flood.rule.6 type=req rate=6/min by=src
set flood.rule.7 type=path rate=6/min by=src
set flood.rule.8 type=anon_req rate=6/min by=src
```

Or use the equivalent short forms:

```text
set fr.1 ota d f=t
set fr.2 any 3+ c=#wardriving d
set fr.3 any c=#wardriving m=bc d
set fr.4 req 10+ i=n d
set fr.5 grp_data 10+ i=n d
set fr.6 req q=6 by=src
set fr.7 path q=6 by=src
set fr.8 anon_req q=6 by=src
```

These commands explicitly replace the eight seeded generalized-repeater slots.
Inspect them first if they may now contain other rules. Compact FPF6 builds use
only the first command's `flood.filter.1 0x0C all suspend=tempradio` form.

## Remove the custom rules

To save both tables in an empty state:

```text
del flood.filter all
del flood.moderation all
get flood.filter
get flood.moderation
```

This does not change the older `flood.max*`, loop-detection, or region settings;
inspect or reset those separately when troubleshooting.
