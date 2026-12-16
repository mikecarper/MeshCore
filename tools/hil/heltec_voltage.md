# Heltec V3 and V4 battery-input bench

Use a regulated supply **in place of the cell** on the radio being tested.
This temporary sketch omits the application cutoff, battery charging control,
storage, Wi-Fi and normal repeating. Never leave it on a battery.
Keep the USB reference on the Pi and leave the target's USB port empty.
Use matched antennas with adequate separation or a properly attenuated RF link.
Check the received signal at low drive first. A nearby receiver can saturate.

## Load the test image

Build in an isolated checkout. Copy `tools/hil/heltec_voltage.ini` to an
unused `platformio.local.ini`, then run one PlatformIO command.

```sh
pio run -e voltage_heltec_v3 -e voltage_heltec_v4
```

Identify the exact boards, back up each active application and verify the
backup before flashing. Use only the matching application binary in the
active slot. Preserve the partition table, bootloader, OTA data and files.
On each USB port at 115200 baud send `INFO` followed by a newline. Record
the model, device ID, boot ID and radio ready flag. The last field must
read `909.500`. No probe starts on boot. Either board can be the reference.

## Run

After a USB-powered smoke check, disconnect the target USB. Cold-start it
from the supply. Keep the antenna geometry fixed throughout a comparison.
In this example the Pi shell variables name the two stable USB by-id paths
and the device IDs returned by `INFO`.

```sh
python3 tools/hil/heltec_voltage.py "$reference_port" --peer-usb "$target_port" \
  --reference "$reference_id" --peer "$target_id" --board V3 \
  --supply-mv 3300 --drive -9 --count 10 --wake --out trial.jsonl --execute
```

Omit `--execute` for a dry run. Use a new file per trial. The Pi needs
pyserial. The reference sends at −9 dBm and the target uses the requested
SX1262 drive setting. On a V4 the external amplifier also affects output.
The lab uses 909.5 MHz, 62.5 kHz, SF7, CR5. No retries are hidden.

* Supply mV records the operator's setting. Check actual voltage and transient
  dips at the battery connector separately. ADC readings use the board's
  compiled multiplier. Previous TX mV is the lowest sampled reading during
  the preceding completed transmission identified by `previous_seq`. Zero
  means no sample. The ADC can miss short dips.
* A reply contains both radios' RSSI and SNR in quarter-dB units for SNR.
  A later target count can distinguish missed probes from missed replies.
  Tail losses and gaps over a restart can remain ambiguous.
* `--wake` requests a three-second timer sleep after the penultimate reply.
  The last probe checks for a changed boot ID with a deep-sleep reset reason.
  A power-on reset and a new boot ID independently verify a cold start.
* This checks the KeyMind board and radio drivers, short-range packet exchange
  and timer wake. Use a calibrated attenuator and RF meter for sensitivity and
  output power. Test the real application separately for startup lock, normal
  shutdown, networking, storage and long-duration operation.

After testing, disconnect the bench supply, reconnect USB, restore each
verified application to its original slot and check `board` and `ver`.
