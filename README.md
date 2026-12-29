## What KeyMind Cascade adds to MeshCore

**[Download 1.19.0.2 USA Cascade](https://github.com/mikecarper/MeshCore/releases/tag/v1.19.0.2-halo-keymind-cascade-dev-86ece2b4)** | [Release notes](docs/releases/1.19.0.2.md)

KeyMind Cascade extends [MeshCore](https://github.com/meshcore-dev/MeshCore) with dual radio profiles,
fleet management and Meshtext for exchanging messages with Meshtastic.
It builds on [vk496's mOTA work](https://github.com/vk496/MeshCore/tree/mota) with
[browser-based LoRa updates](docs/ota_easy.md) for supported devices.

Features vary by board and firmware role.

- **Update a Companion from an iPhone or Android phone.** Use Wi-Fi on supported ESP32 builds or Bluetooth DFU on supported nRF52 builds. [Companion updates](https://mikecarper.github.io/MeshCore/full_companion_features/#update-the-companion-itself)
- **Update remote nodes over LoRa.** Update supported repeaters, room servers, and sensors from a browser, with the option to resume an interrupted transfer. [Browser LoRa updater](https://mikecarper.github.io/MeshCore/browser_lora_ota/)
- **Run two LoRa profiles on one radio.** Keep your regular mesh active alongside MediaMesh or another frequency and modem preset. [Radio profiles](https://mikecarper.github.io/MeshCore/radio_profiles/)
- **Exchange channel messages with Meshtastic™.** Send and receive text from a MeshCore Companion using Meshtext. [Meshtext setup](https://mikecarper.github.io/MeshCore/meshtext/)
- **Start a private conversation using a public key.** With Single Key DMs, you can message someone before they have added you. [Single Key DMs](https://mikecarper.github.io/MeshCore/companion_protocol/#private-text-when-only-the-sender-knows-the-recipient)
- **Connect by USB, Bluetooth, or Wi-Fi with one Companion build.** Full Companion combines the transports your board supports. [Full profiles](https://mikecarper.github.io/MeshCore/full_profiles/)
- **Manage a fleet over LoRa.** Send signed configuration changes to a single node, a region, or the entire fleet. [Fleet management](https://mikecarper.github.io/MeshCore/fleet_management/)
- **Control forwarding on a busy mesh.** Filter and rate-limit floods, prioritize traffic, and tune retries. [Flood filtering](https://mikecarper.github.io/MeshCore/flood_filtering/) · [Retry settings](https://mikecarper.github.io/MeshCore/halo_keymind_settings/#flood-and-advert-settings)
- **Bridge mesh traffic between sites.** Use ESP-NOW, UDP, or RS-232 on supported infrastructure builds. [Bridge options](https://mikecarper.github.io/MeshCore/full_profiles/#esp32-infrastructure-enable-the-compiled-services)
- **Publish mesh packets to MQTT from an ESP32 node.** Integrated Observer sends them directly over Wi-Fi. [MQTT setup](https://mikecarper.github.io/MeshCore/WiFi/#mqtt-observer-setup) · [agessaman Observer source](https://github.com/agessaman/MeshCore/tree/observer-firmware-dev)
- **Reduce power use on battery and solar nodes.** Tune CPU sleep, LoRa receive duty cycling, Wi-Fi modem sleep, GPS schedules, and forwarding filters. [Power-saving guide](https://mikecarper.github.io/MeshCore/power_saving/) · [IoTThinks PowerSaving 18 source](https://github.com/IoTThinks/MeshCore/tree/Dev-PS18)
- **Keep room history and offer personal mailboxes.** Supported ESP32 room servers also provide browser chat and administration. [Room services](https://mikecarper.github.io/MeshCore/room_services/)
- **Review telemetry and node health.** Read temperature and voltage history, uptime, and firmware versions. [Telemetry decoder](https://mikecarper.github.io/MeshCore/telemetry_decoder/) · [Management reports](https://mikecarper.github.io/MeshCore/management_reports/)
- **Customize alerts on the Companion.** Set tones, vibration, or LEDs by contact, room, or channel. [Notification rules](https://mikecarper.github.io/MeshCore/notifications/)

**[Find the firmware for your board](https://mikecarper.github.io/MeshCore/firmware_picker/)**

## Browser games over the mesh

The firmware supports game clients connecting through an ESP32 or nRF52 Companion. Clients can send private game events, join matches on an ESP32 room configured as a game server, or play on `#games`. A game-server room tracks turns and can deal cards privately. [Firmware game protocol](./docs/companion_protocol.md#mesh-game-frames)

**Games on `#games` require a named region.** All channel game packets, including invites and retries, use that region's transport scope. Game and match IDs let several matches of the same game or different games share the channel. Private and room games use their usual routing.

### Browser and standalone games

The following game designs target phone and computer browsers and, where indicated, on-device play on the T-Pager, T-Deck, Heltec V4 R8 TFT, and SenseCAP Indicator.

- **Scorched Earth–style artillery.** Both players generate the same terrain from a shared seed. Each turn sends the shot’s aim and power.
- **Four in a Row.** Pick a column to drop a piece. The compact board and single selection per turn make this the best first game for all four screens.
- **Dots and Boxes.** Pick one edge on a small grid. Both players can calculate completed boxes and scores locally.
- **Mini Reversi.** Pick a square on a 6×6 board. Both players calculate which pieces flip.
- **Chess.** Send the starting and ending squares, plus the promotion piece when needed.
- **Checkers.** Send the sequence of squares in one move, including any jumps.
- **War.** Show two face-up cards and each player's remaining count. For casual play, a shared shuffle lets both devices resolve rounds and ties locally. [War rules](https://bicyclecards.com/how-to-play/war/)

Each move would carry a match ID and turn number so a retry cannot play the move twice. The browser and radios would draw the board locally, with touch or select-and-confirm controls.

### Phone browser card games

- **Kings Corner.** Play with two to four players by copying turn codes into chat or sharing one screen. Two players can also connect their Companions directly over LoRa. [Play Kings Corner](https://mikecarper.github.io/MeshCore/games/#kings-corner).
- **Crazy Eights.** A good first phone card game. Show one discard pile, the active suit, and your hand. [Crazy Eights rules](https://bicyclecards.com/how-to-play/crazy-eights/)
- **Six Card Golf.** A 2×3 grid per player fits a phone screen. Send where the player drew from and which slot they swapped, or that they discarded. [Six Card Golf rules](https://bicyclecards.com/how-to-play/six-card-golf/)
- **Gin Rummy.** Give two players a sortable hand and let them send draws, discards, and their final reveal. [Gin Rummy rules](https://bicyclecards.com/how-to-play/gin-rummy/)

For games with hidden cards, the game server or a trusted dealer would send deals and draws privately. The table would share only visible plays.

---

## About MeshCore

MeshCore is a lightweight, portable C++ library that enables multi-hop packet routing for embedded projects using LoRa and other packet radios. It is designed for developers who want to create resilient, decentralized communication networks that work without the internet.

## What is MeshCore?

MeshCore now supports a range of LoRa devices, allowing for easy flashing without the need to compile firmware manually. Users can flash a pre-built binary using tools like Adafruit ESPTool and interact with the network through a serial console.
MeshCore creates wireless mesh networks for embedded projects. Devices can communicate over long distances by relaying packets through intermediate nodes. This supports off-grid communication where internet or cellular service is unavailable.

> **Upstream Observer WiFi and MQTT** - Observer firmware, release notes, and browser-based
> flashing are available at [observer.gessaman.com](https://observer.gessaman.com/).
> See [WiFi and MQTT by Firmware Type](./docs/WiFi.md) for the
> role/build matrix and setup overview. For the complete MQTT command and
> broker reference, see the [MQTT Implementation Guide](./MQTT_IMPLEMENTATION.md).

## Key Features

* Multi-Hop Packet Routing
  * Devices can forward messages across multiple nodes, extending range beyond a single radio's reach.
  * Supports up to a configurable number of hops to balance network efficiency and prevent excessive traffic.
  * Companion nodes do not repeat by default. Supported Companion builds can opt into bounded client repeating on permitted frequencies, while dedicated repeaters remain the normal way to extend coverage.
* Supports LoRa Radios - Works with Heltec, RAK Wireless, and other LoRa-based hardware.
* Decentralized & Resilient - No central server or internet required; the network is self-healing.
* Low Power Consumption - Ideal for battery-powered or solar-powered devices.
* Simple to Deploy - Pre-built example applications make it easy to get started.

## What Can You Use MeshCore For?

* Off-Grid Communication: Stay connected even in remote areas.
* Emergency Response & Disaster Recovery: Set up instant networks where infrastructure is down.
* Outdoor Activities: Hiking, camping, and adventure racing communication.
* Tactical & Security Applications: Military, law enforcement, and private security use cases.
* IoT & Sensor Networks: Collect data from remote sensors and relay it back to a central location.

## How to Get Started

- Watch the [MeshCore QuickStart Playlist](https://www.youtube.com/watch?v=iaFltojJrAc&list=PLshzThxhw4O4WU_iZo3NmNZOv6KMrUuF9) by The Comms Channel
- Watch the [MeshCore Technical Presentation](https://www.youtube.com/watch?v=OwmkVkZQTf4) by Liam Cottle.
- Read through our [Frequently Asked Questions](./docs/faq.md) and [Documentation](https://docs.meshcore.io).
- Flash the MeshCore firmware on a supported device.
- Connect with a supported client.

For developers:

- Install [PlatformIO](https://docs.platformio.org) in [Visual Studio Code](https://code.visualstudio.com).
- Clone and open the MeshCore repository in Visual Studio Code.
- Install the pinned build-time dependencies in PlatformIO's Python environment with `python -m pip install -r requirements-build.txt`.
- See the example applications you can modify and run:
  - [Companion Radio](./examples/companion_radio) - For use with an external chat app, over BLE, USB or Wi-Fi.
  - [KISS Modem](./examples/kiss_modem) - Serial KISS protocol bridge for host applications. ([protocol docs](./docs/kiss_modem_protocol.md))
  - [Simple Repeater](./examples/simple_repeater) - Extends network coverage by relaying messages.
  - [Simple Room Server](./examples/simple_room_server) - A simple BBS server for shared Posts.
  - [Simple Secure Chat](./examples/simple_secure_chat) - Secure terminal based text communication between devices.
  - [Simple Sensor](./examples/simple_sensor) - Remote sensor node with telemetry and alerting.

The Simple Secure Chat example can be interacted with through the Serial Monitor in Visual Studio Code, or with a Serial USB Terminal on Android.

## MeshCore Flasher

We have prebuilt firmware ready to flash on supported devices.

- Launch https://meshcore.io/flasher
- Select a supported device
- Flash one of the firmware types:
  - Companion, Repeater or Room Server
- Once flashing is complete, you can connect with one of the MeshCore clients below.

## MeshCore Clients

**Companion Firmware**

The companion firmware can be connected to via BLE, USB or Wi-Fi depending on the firmware type you flashed.

- Web: https://app.meshcore.nz
- Android: https://play.google.com/store/apps/details?id=com.liamcottle.meshcore.android
- iOS: https://apps.apple.com/us/app/meshcore/id6742354151?platform=iphone
- NodeJS: https://github.com/meshcore-dev/meshcore.js
- Python: https://github.com/meshcore-dev/meshcore-cli

**Repeater and Room Server Firmware**

The repeater and room server firmware can be set up via USB in the web config tool.

- https://config.meshcore.io

They can also be managed via LoRa in the mobile app by using the Remote Management feature.

## Hardware Compatibility

MeshCore is designed for devices listed in the [MeshCore Flasher](https://meshcore.io/flasher)

## License

MeshCore is open-source software released under the MIT License. You are free to use, modify, and distribute it for personal and commercial projects.

## Contributing

Please submit PR's using 'dev' as the base branch!
For minor changes just submit your PR and we'll try to review it, but for anything more 'impactful' please open an Issue first and start a discussion. It is better to sound out what it is you want to achieve first, and try to come to a consensus on what the best approach is, especially when it impacts the structure or architecture of this codebase.

Here are some general principles you should try to adhere to:
* Keep it simple. Please, don't think like a high-level lang programmer. Think embedded, and keep code concise, without any unnecessary layers.
* No dynamic memory allocation, except during setup/begin functions.
* Follow the repository's `.clang-format` and the surrounding source style. Do not retroactively reformat unrelated code; that creates noisy diffs and makes functional changes harder to review.

Help us prioritize! Please react with thumbs-up to issues/PRs you care about most. We look at reaction counts when planning work.

### Running unit tests

To run unit tests, run the following command:

```bash
pio test --environment native --verbose
```

Run only one PlatformIO process in a checkout at a time. Do not overlap
`pio test`, `pio run`, uploads, cleans, or scripts that invoke PlatformIO, even
for different environments: they share and may clean `.pio/build`, which can
interrupt another build and produce misleading failures.

## Road-Map / To-Do

There are a number of fairly major features in the pipeline, with no particular time-frames attached yet. In very rough chronological order:
- [X] Companion radio: UI redesign
- [X] Repeater + Room Server: add ACL's (like Sensor Node has)
- [X] Standardise Bridge mode for repeaters
- [ ] Repeater/Bridge: Standardise the Transport Codes for zoning/filtering
- [X] Core + Repeater: enhanced zero-hop neighbour discovery
- [X] Core + Full Companion: round-trip trace and manual path support
- [X] Companion: opt-in off-grid client repeat mode
- [ ] Companion + Apps: support for multiple sub-meshes
- [ ] Core + Apps: support for LZW message compression
- [X] Core: adaptive CR (Coding Rate) for direct retries using recently heard SNR
- [ ] Core: new framework for hosting multiple virtual nodes on one physical device
- [ ] V2 protocol spec: discussion and consensus around V2 packet protocol, including path hashes, new encryption specs, etc

## Get Support

- Report bugs and request features on the [GitHub Issues](https://github.com/meshcore-dev/MeshCore/issues) page.
- Find additional guides and components on [my site](https://buymeacoffee.com/ripplebiz).
- Join [MeshCore Discord](https://meshcore.gg) to chat with the developers and get help from the community.
