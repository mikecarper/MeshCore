# Mesh America provider catalogs

The two provider catalogs select the 1.19.0.1 USA Cascade release family. Each covers 710 firmware profiles across 118 hardware cards, with 717 entries including shared-radio choices. Both provider URLs use the same binaries.

```text
Provider name: Keymind Cascade
Catalog URL:   https://raw.githubusercontent.com/mikecarper/MeshCore/keymindCascade/mesh-america/keymind-cascade-v1.16.0-provider.json

Provider name: Keymind Cascade Logging
Catalog URL:   https://raw.githubusercontent.com/mikecarper/MeshCore/keymindCascade/mesh-america/keymind-cascade-logging-v1.16.0-provider.json
```

The provider filenames are part of their stable URLs. Meshfirmware on Linux and Windows reads these same catalogs to find the current release.

The flasher offers the ordinary Full builds for each board and role. Older ESP32 migration images and the Heltec V4 ESP-NOW lab build stay out of the menu. Both T3 S3 radio cards use the same auto-detecting build. Generic E22 still has a separate M33S build for the high-power module.

Station G2 Repeater and Room Server use the builds with `observer_mqtt` in their names. Station G3 uses the standard repeater build, which includes USB packet logging. For a device that reports an older target, follow the migration instructions for that exact target before changing images.

See the [1.19.0.1 release guide](../docs/releases/1.19.0.1.md) and [firmware picker](../docs/firmware_picker.md). Choose the exact board, radio, storage and role. An ESP32 merged image includes the bootloader, partitions and application. An app-only image needs a compatible partition layout. For an existing device that needs a partition expansion, use its exact board and role package from the [utility release](https://github.com/mikecarper/MeshCore/releases/tag/utility-v1.19.0.1-halo-keymind-cascade-dev-d63a64a0) and follow its instructions.

Ordinary nRF52 application images preserve the installed bootloader. Supported Repeater and Room Server images marked with a bootloader carry their exact-board OTAFIX 2.4.13 image. The automatic startup check handles recognized older bootloaders. For an unrecognized or recovery bootloader, use the documented local route. See the [bootloader guide](../docs/nrf52_embedded_bootloader.md).

The catalogs come from the verified release inventory. All firmware in this family uses source `d63a64a0e78b73d9cebd18dea7265203cf554960`.
