<!-- meshcore-hosted-doc-link:start -->
<p class="meshcore-hosted-doc-link"><a href="https://mikecarper.github.io/MeshCore/charge_voltage/">View this page on MeshCore Docs</a>.</p>
<!-- meshcore-hosted-doc-link:end -->

# Battery charge voltage

The `charge.voltage` commands change the battery charger's constant-voltage
target on supported boards. They are available through the shared text CLI in
the companion, repeater, room-server, sensor, and secure-chat roles. They do not change the
battery voltage display, low-voltage shutdown, battery chemistry, or charge
current.

```text
get charge.voltage
get charge.voltage.options
set charge.voltage 4.1
```

Values are in volts. Query the options first: supported targets depend on the
PMU fitted to the board. The firmware rejects values that the detected PMU
cannot represent; it does not round them to a supported target.

On T-Beam boards, a successful change is saved in NVS and reapplied after a
restart. The firmware reads the PMU setting back before reporting success.
Boards without a saved setting retain their existing startup behavior: the full
PMU driver sets 4.2 V, while the compact classic T-Beam observer driver leaves
the charger setting untouched. A failed hardware write, readback, or preference
save is reported as an error.

If the saved target cannot be read, is invalid, or cannot be restored, startup
does not overwrite it with a default target. `get charge.voltage` reports the
live charger voltage with `(boot restore failed)`. A successful saved change
clears that warning. This cannot guarantee restoration while the PMU or storage
is failing, but it avoids silently resetting a saved lower target to 4.2 V.

## Supported boards

| Board family | Detected PMU | Charge targets (V) |
| --- | --- | --- |
| LilyGo T-Beam SX1262 or SX1276 | AXP192 | 4.10, 4.15, 4.20, 4.36 |
| LilyGo T-Beam SX1262 or SX1276 | AXP2101 | 4.00, 4.10, 4.20, 4.35, 4.40 |
| LilyGo T-Beam S3 Supreme SX1262 | AXP2101 | 4.00, 4.10, 4.20, 4.35, 4.40 |

Targets above 4.2 V require batteries rated for the selected charge voltage.

The classic T-Beam driver detects the fitted AXP192 or AXP2101. Radio type does
not determine which PMU is present. T-Beam 1W uses a different power design and
does not support this setting.

Neither AXP192 nor AXP2101 supports a 3.65 V target. The lowest supported target
is 4.10 V for AXP192 and 4.00 V for AXP2101. These PMUs cannot be configured as
LiFePO4 chargers by changing this setting.

## Heltec Mesh Solar

Mesh Solar reports `charge.voltage` as unsupported because its CN3795 charger's
constant-voltage target is set by hardware. Heltec supplies separate Li-ion
(`I`) and LiFePO4 (`F`) hardware versions, with 4.2 V/cell and 3.6 V/cell charging
respectively. Cell-count soldering and switches must also match the battery
configuration. A software battery-type setting does not convert one hardware
version into the other. See [Heltec's usage guide](https://wiki.heltec.org/docs/devices/open-source-hardware/nrf52840-series/mesh-solar/usage-guide)
and [MeshSolar datasheet, sections 4.1 and 4.4](https://resource.heltec.cn/download/MeshSolar/datasheet/MeshSolar_V1.0.0.pdf).

The BQ4050 on this board is a battery gauge and protection controller. Its
`ChargingVoltage()` is a requested voltage for a compatible smart charger. The
pinned Mesh Solar library calls that parameter `eoc`, but writing it does not
change the CN3795's voltage-feedback circuit. Valid charge termination also
requires the charging current to taper, so lowering `eoc` alone does not create
a reliable lower-voltage charge cutoff. Charge-overvoltage protection is a
separate safeguard, not the charger's normal constant-voltage target. See
[TI's BQ4050 technical reference manual, sections 4.5, 4.6, and 4.11](https://www.ti.com/lit/pdf/SLUUAQ3).

The `charge.voltage` commands leave the BQ4050 configuration unchanged.
The separate `bms.limit` command below edits an individual protection trip point.

## Heltec MeshTower

Start with `get bms.support`. It identifies the interface built into the
firmware. Use `get bms` for a live reading. These commands are available in
original MeshTower (V1 / Mesh Solar) Companion, Repeater and Room Server builds.

| Model | Battery interface | What Keymind can use |
| --- | --- | --- |
| Original MeshTower / Mesh Solar | The [original datasheet](https://resource.heltec.cn/download/MeshTower/Datasheet/MeshTower-datasheet.pdf) lists a BQ4050 gauge and protection controller with a CN3795 charger. | Read BMS temperatures, current, voltages, capacity, faults and limits. Change selected trip points locally or as a logged-in Repeater or Room Server admin over LoRa. |

### Winter shutdown on the original MeshTower

Use these read-only commands locally or through the admin CLI over LoRa.

```text
get bms.temp
get bms.status
get bms.limit utd
get bms.limit utc
```

`utd` is the low-temperature **discharge** trip. It can interrupt power to
the node. `utc` is the separate low-temperature **charge** trip. A charge
inhibit alone does not establish why the node shut down. Check the active
faults and the individual enable, trip, recovery and delay readings. If the
pack already cut power, MeshCore cannot query it until power returns.

| Command | Reading |
| --- | --- |
| `get bms` | Sum of cell voltages, signed pack current, state of charge and gauge temperature |
| `get bms.voltage` | Cell sum, BAT and PACK pin voltages and four individual cell slots in mV |
| `get bms.current` or `get bms.amps` | Instantaneous and average mA. Positive means net charge and negative means net discharge. This cannot distinguish solar from USB input. |
| `get bms.temp` | BQ4050 temperature, cell, FET, TS1–TS4 and gauge internal temperatures in °C. Unavailable slots show `n/a`. |
| `get bms.status` | Gauge access state, charge and discharge FET states, operation and safety masks, named protection trips |
| `get bms.capacity` | Remaining, full and design capacity, units, percentage and cycle count |
| `get bms.profile` | Cell count, design capacity, fully discharged and terminate-discharge set/clear voltages, sensor enable and mode masks |
| `get bms.charge` | Present current and voltage requested by the gauge. The CN3795 charger uses its own hardware settings. |
| `get bms.limits` | Main trip values and enabled protection mask |
| `get bms.limits.temp`, `get bms.limits.voltage`, `get bms.limits.current` | All supported trips in the selected group |
| `get bms.limits.charge` | Gauge charging profiles by temperature range, with cell mV and low, medium and high current settings in mA |
| `get bms.limit FIELD` | One protection's enable state, trip, recovery and delay |

Environment telemetry includes the BMS temperature, charge percentage and
charging amps on channel 2. Channel 3 carries discharging amps because the
wire format uses unsigned current. Channel 1 temperature remains the MCU.

### Change a BQ4050 trip point

**Writes have only been tested against a simulated gauge.** Check the cell
and pack ratings first. A wrong threshold can cut power or damage the pack.
Use the local CLI or log in to the V1 Repeater or Room Server as an admin
over LoRa. A Companion accepts changes locally. Granting a contact remote
CLI access to a Companion does not grant a server admin login.

1. Run `get bms.status` and `get bms.profile`. The gauge must report
   `unsealed` or `full`. A sealed gauge supports standard live readings.
   Keymind leaves the gauge access mode unchanged.
2. Record the original setting with `get bms.limit FIELD`. Check that it
   says `on`. The stored temperature alone cannot tell you if a trip is active.
3. Use `set bms.limit FIELD INTEGER confirm` for one change.
4. Check the reply for `verified` and read the field again. If the reply
   times out or says `unverified`, read back before trying again. The gauge
   may already have applied the change.

| Fields | Units and purpose |
| --- | --- |
| `utc`, `otc` | Whole °C, minimum and maximum charge temperature |
| `utd`, `otd`, `otf` | Whole °C, minimum and maximum discharge temperature and maximum FET temperature |
| `cuv`, `cov.low`, `cov`, `cov.high`, `cov.rec` | mV per cell, undervoltage and the four overvoltage temperature bands |
| `occ1`, `occ2`, `ocd1`, `ocd2` | Signed mA, two tiers of positive charge and negative discharge overcurrent |

Writes require a 3S or 4S `BQ4050` / `LION` profile with active voltage,
current and high-temperature protections, a cell thermistor and no active
safety trip. Each change writes two bytes and checks the full 32-byte block.
Delays, recovery thresholds, enable bits, chemistry, cell count and FET
control remain unchanged.

Both cold protections must be active to change a cold limit. The
[published V1 Li-ion profile](https://github.com/mikerocklewitz/meshsolarv1bms/blob/7e6f24d47b96242fe37137963e8d25387d922599/LiIonDump1.gg.csv#L62-L73)
has four cells and protection bytes `FF 35 95 03`. It stores
[0 °C for both cold limits](https://github.com/mikerocklewitz/meshsolarv1bms/blob/7e6f24d47b96242fe37137963e8d25387d922599/LiIonDump1.gg.csv#L147-L152)
with both trips **off**. For that specific combination, Keymind can tighten
other active trips. It never enables a disabled trip. See
[TI's BQ4050 reference, sections 10.5 and 14.2.4.5](https://www.ti.com/lit/ug/sluuaq3a/sluuaq3a.pdf).

Only `utd` can relax an existing limit, down to the original tower's published
operating floor of −20 °C. The installed cells may require a higher limit.
Charging below 0 °C cannot be enabled. All other changes can only tighten
protection, so the CLI may reject a later attempt to undo one. Temperature
edits require valid cell readings above 0 °C and below 45 °C. For register
definitions see the [TI BQ4050 reference, sections 13 and 14](https://www.ti.com/lit/pdf/SLUUAQ3).

## Battery profiles

The nRF52 `battery.profile`, `battery.full`, and `battery.empty` settings control
voltage-based reporting and protection. They do not change any charger target.
See [Battery profile commands](cli_commands.md#configure-nrf52-battery-protection).
