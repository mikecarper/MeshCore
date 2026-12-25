# Secure DFU bench client

For repeatable signed app and bootloader upgrades, see the
[MCZDFU02 profile](README-signed.md). The instructions below describe
the original MCZDFU01 experiment with exact image pins.

Use this client only on an assigned, USB-recoverable board already running
the standalone Zephyr DFU service. Check the board identity, the application's
flash layout and the receiver's pinned image independently before transfer.
The client does not send a reset command or initiate a migration.

Use a raw binary and its **expected binary SHA-256**, taken from the matching
build. The generated single-image ZIP uses the Nordic Secure DFU manifest
and protobuf command format. This profile uses an image digest pinned by
the receiver. The ZIP is unsigned. It is distinct from a Legacy DFU ZIP.
An actual iPhone transfer still needs testing.

Run from this directory. Only the send command requires Bleak and Linux BlueZ.
Supply the assigned board's exact recovery MAC address and name. The Zephyr
recovery address adds two to the low byte of the factory address modulo 256.

```sh
python3 -B secure_client.py pack app.bin app.zip --sha256 "$APP_SHA"
python3 -B secure_client.py send app.zip --sha256 "$APP_SHA" \
  --address "$RECOVERY_MAC" --name "$RECOVERY_NAME" --fresh
```

With an explicitly pinned OTAFIX 2.4.23 loader, use the bootloader flag
for both steps. The image must cover the entire 40 KiB bootloader region
starting at 0xf4000. Allow time for the MBR copy before checking the
installed version and CRC independently.

```sh
python3 -B secure_client.py pack loader.bin loader.zip --sha256 "$LOADER_SHA" --bootloader
python3 -B secure_client.py send loader.zip --sha256 "$LOADER_SHA" --bootloader \
  --address "$RECOVERY_MAC" --name "$RECOVERY_NAME" --fresh
```

The default protocol identifiers are hardware 0x3401 and FWID 0xfffe.
If the build specifies other values, supply the same `--hw-version` and
`--fwid` to both commands. A link failure before the final EXECUTE receipt
leaves completion unconfirmed. Verify the actual device before retrying.
Without `--fresh`, the client can resume the same package on the same
powered receiver after validating command and data offsets and CRCs.

For a controlled interruption test on a recoverable unit, append
`--stop-after-first` to the application send command. It disconnects after
the first 4096-byte DATA EXECUTE acknowledgement, **leaving the app
incomplete**. After an independent reset, use `--fresh` to require a new
transfer starting at zero. This option refuses bootloaders and single-page
applications.

Run `python3 -B test_client.py` for the hardware-free tests. Set
`OTAFIX` to the path of the bootloader checkout if it is outside the
usual sibling directory. The tests use a host C compiler, OTAFIX's real
object parser and a simulated flash array.
