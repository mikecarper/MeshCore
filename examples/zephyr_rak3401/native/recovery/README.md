# Native Companion recovery

This Companion runs Zephyr's Bluetooth host and controller in the app.
The [flash layouts](../README.md#flash-and-recovery) use one of two app
addresses. Recovery runs independently of the application.

## S113 bench profile

This is a matched nRF52840 port for a board already provisioned with
S113 7.2.0 and the experimental S113 build of OTAFIX. It is a separate
build of the native Companion. The stock Arduino Companion and repeater
still target their original SoftDevice. Keep the existing recovery
profile on deployed devices. The S140 loader checks the stack family
and cannot install this combination by ordinary DFU. There is no
tested field migration or return package for S113.

Use the [native build environment](../README.md#build-and-package).
Use a new directory and add `-DMESH_NATIVE_S113=ON` to the CMake
configure command. Run the packager from the native directory with
`python3 -B package.py "$out" "$board" --s113`. The app starts at
0x1c000. Packaging checks the linked partition and the compiled stack
digest. The ZIP is labelled `s113-7.2.0` and requires Nordic FWID 0x0102.
It cannot be used as the signed Zephyr recovery package.

The loader checks the package's FWID. The Companion checks the loader
model, version, CRC, family, FWID and app address as well as the digest
of all 27 S113 pages after the MBR. With the matching combination,
`get ota.recovery` reports `profile=S113-7.2.0 legacy=yes`.
Both `start ota` and `start ota legacy` request Legacy Bluetooth DFU.
The Companion leaves explicit Secure DFU disabled for this profile.
USB recovery remains available with valid loader vectors and USB unlocked.

For the ARM test, use a separate diagnostic app built with
`CONFIG_LTO=n` and `-DMESH_NATIVE_SEEDER=OFF`. Run the following from
this directory. Both combined ZIPs must match the physical model.

```sh
python3 -B verify.py "$diag/zephyr/zephyr.elf" "$s113_combined" \
  --s113 --alternate "$s140_combined"
```

The alternate image checks that changing the family, FWID or app base
individually still blocks Bluetooth handoff with a valid manifest CRC.
It also tests a mismatched installed stack and the other loader.
Run the default profile with the arguments reversed, omit `--s113`
and add `--zdfu "$matched_set"` to include the Zephyr receiver.

## Standalone Zephyr receiver

With the [matched receiver and loader](../../zdfu/README.md), use
`start ota` or `start ota secure` from the paired Companion. The loader
checks the application and the receiver independently. The Companion
checks the loader CRC, model and receiver digest before exposing this
route. Legacy DFU is unavailable until S140 is restored. MCZDFU01 uses
exact image pins. [MCZDFU02](../../zdfu/README-signed.md) accepts
compatible signed updates for the installed receiver. Check
`get ota.recovery` on the paired Companion before choosing a package.
Keep these sets separate from the GP37 repeater loader.

## Standard OTAFIX with S140

The Nordic S140 6.1.1 image stays at 0x1000..0x25FFF for OTAFIX to use
after reset. This profile cannot reclaim those pages for LoRa.

Use the local, authenticated Companion CLI. Check `get bootloader.ver`
before choosing the package. Use the exact board's **application-only**
ZIP to install the Companion. Never replace the SoftDevice to install
this app.

- For a Legacy application ZIP on OTAFIX 2.4.21 or later, run
  `start ota legacy`. Disconnect from the Companion and select the
  board's DFU device and ZIP in Nordic's [nRF Device Firmware Update
  for iPhone](https://apps.apple.com/us/app/nrf-device-firmware-update/id1624454660).
- For a **bootloader-only** update, use the same Legacy command and
  select the matching OTAFIX `-bl.zip`. Let the MBR finish copying the
  loader. Reconnect to the Companion and check `get bootloader.ver`.
  Keep the matching application and USB recovery available in case the
  loader needs the application staging space.
- For a Secure application ZIP use `start ota secure` on a verified
  dual-service loader. The manifest lacks a dual-service flag, so
  recovery recognizes only the four supported OTAFIX 2.4.22 release
  images for this entry. The experimental GP37 loader supports Legacy
  only.
- For wired recovery, open the native USB CDC port at 1200 baud,
  assert DTR and close it with DTR deasserted. Reset is deferred one
  second. This path is independent of the Bluetooth connection. When
  `usb.lock` is set, USB stays detached and Bluetooth remains available.
  An unlocked board checks VBUS on startup and when the cable changes.
  Unplugging releases the USB driver's high-frequency clock request.
  A bus reset or unplug cancels a partially completed 1200-baud gesture.

The S140 profile checks the installed model, OTAFIX manifest and CRC, layout
and S140 image before allowing Bluetooth recovery. USB requires valid
loader vectors and the supported flash geometry. USB enumeration uses
the 16-digit DEVICEID. Always identify the physical board before use.
A loader timeout or a failed installation may still require physical
access. An iPhone transfer needs separate device testing.

## Offline checks

Run from this directory using Python with pyelftools and Unicorn.
The first check runs ARM code from a non-LTO ELF against a matching
combined OTAFIX 2.4.22 ZIP. The optional field image is a 40 KiB test
loader. The optional older ZIP checks USB recovery on 2.4.19. These
are inputs to the emulator only. Add `--zdfu /path/to/matched-set` to
test both loaders with an intact, damaged and replaced recovery image.
This also checks the linked preferences size table against the board's
stock layout and the packaged Companion. Use the complete non-LTO native
application ELF for this check.

```sh
python3 -B verify.py /path/to/zephyr.elf /path/to/2.4.22.zip --field /path/to/loader.bin --older /path/to/2.4.19.zip
python3 -B ../storage/test_storage.py
```

The storage test uses real LittleFS v1 on emulated flash. Set
`MESH_TEST_LITTLEFS` to the nRF52 framework's
`libraries/Adafruit_LittleFS/src/littlefs` directory to check that
copy. The default uses the repository's copy of LittleFS v1.7.
