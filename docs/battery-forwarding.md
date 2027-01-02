<!-- meshcore-hosted-doc-link:start -->
<p class="meshcore-hosted-doc-link"><a href="https://mikecarper.github.io/MeshCore/battery-forwarding/">View this page on MeshCore Docs</a>.</p>
<!-- meshcore-hosted-doc-link:end -->

# Battery-controlled forwarding

Use `batcontrol` on a repeater to pause forwarding at a measured battery voltage.
The control is off by default. Configure it locally or as a remote admin.
Choose limits for the battery chemistry, cell count and voltage divider on your board.

## Commands

| Command | Effect |
|---|---|
| `batcontrol` | Show voltage, thresholds and the state of this voltage control. |
| `batcontrol <suspend-mV> <resume-mV>` | Set and save both limits, then evaluate the current reading immediately. |
| `batcontrol <hibernate-mV> <suspend-mV> <resume-mV>` | Add a sleep threshold below the two forwarding limits on repeaters supporting emergency sleep. |
| `batcontrol off` | Clear all three limits and release the voltage cutoff. |

For example, `batcontrol 3300 3500` stops forwarding below 3.30 V and allows it
again at or above 3.50 V. Both values must be within 1000-30000 mV. The resume
threshold must be higher than the suspend threshold.

## Optional hibernation

For example, `batcontrol 3100 3300 3500` adds sleep below 3.10 V. All three
limits must be in increasing order and within 1000–30000 mV. The two-value
form clears hibernation and keeps the forwarding cutoff.

Three consecutive low readings 30 seconds apart trigger up to 30 minutes
of sleep through the emergency power scheduler. A zero reading, recovery
to the threshold, or detected external power cancels this sleep request.
After 30 minutes, three fresh low readings are required. Independently
configured operating hours and percentage-based protection still apply.

The scheduler waits for queued replies and active OTA work. Maintenance
wakes keep the voltage checks and watchdog running. Radio traffic,
including remote admin, is unavailable while the radio sleeps.
`set power.awake <minutes>` can hold the repeater awake while testing.

## Forwarding behavior

- After setup, the repeater samples every 30 seconds. Three consecutive
  readings beyond the relevant limit are required to change state. A zero
  reading breaks the sequence and leaves the current state unchanged.
- While suspended, the repeater reports forwarding disabled. It drops relays,
  including queued retries, and skips node discovery responses. Local
  traffic, adverts and remote administration stay available.
- The limits survive a reboot. Manual repeat settings and the percentage
  controls `set repeat.battery` and `set flood.battery` still apply.
  Short-path exceptions cannot override the voltage cutoff.
