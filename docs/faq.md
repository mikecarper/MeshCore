<!-- meshcore-hosted-doc-link:start -->
<p class="meshcore-hosted-doc-link"><a href="https://mikecarper.github.io/MeshCore/faq/">View this page on MeshCore Docs</a>.</p>
<!-- meshcore-hosted-doc-link:end -->

# Frequently Asked Questions

For this fork's **[1.18.0.1 USA Cascade release](releases/1.18.0.1.md)**, use
the [firmware picker](firmware_picker.md) and [update guide](ota_user_guide.md).
See [feature switches by role](role_feature_switches.md) for runtime controls
and the [USB web console](https://flasher.meshcore.io/console) for CLI access.
For nRF52 LoRa OTA, choose the exact board/storage build of
[OTAFIX 2.4.12](https://github.com/mikecarper/Adafruit_nRF52_Bootloader_OTAFIX/releases/tag/v0.11.0-OTAFIX2.4.12)
and follow the [bootloader guide](ota_nrf52_bootloader_update.md). Older
bootloader links below provide upstream/background context.

A list of frequently-asked questions and answers for MeshCore

- [Frequently Asked Questions](#frequently-asked-questions)
- [1. Introduction](#1-introduction)
    - [1.1. Q: What is MeshCore?](#11-q-what-is-meshcore)
    - [1.2. Q: What do you need to start using MeshCore?](#12-q-what-do-you-need-to-start-using-meshcore)
        - [1.2.1. Hardware](#121-hardware)
        - [1.2.2. Firmware](#122-firmware)
        - [1.2.3. Companion Radio Firmware](#123-companion-radio-firmware)
        - [1.2.4. Repeater](#124-repeater)
        - [1.2.5. Room Server](#125-room-server)
- [2. Initial Setup](#2-initial-setup)
    - [2.1. Q: How many devices do I need to start using MeshCore?](#21-q-how-many-devices-do-i-need-to-start-using-meshcore)
    - [2.2. Q: Does MeshCore cost any money?](#22-q-does-meshcore-cost-any-money)
    - [2.3. Q: What frequencies are supported by MeshCore?](#23-q-what-frequencies-are-supported-by-meshcore)
    - [2.4. Q: What is an "advert" in MeshCore?](#24-q-what-is-an-advert-in-meshcore)
    - [2.5. Q: Is there a hop limit?](#25-q-is-there-a-hop-limit)
- [3. Server Administration](#3-server-administration)
    - [3.1. Q: How do you configure a repeater or a room server?](#31-q-how-do-you-configure-a-repeater-or-a-room-server)
    - [3.2. Q: Do I need to set the location for a repeater?](#32-q-do-i-need-to-set-the-location-for-a-repeater)
    - [3.3. Q: What is the password to administer a repeater or a room server?](#33-q-what-is-the-password-to-administer-a-repeater-or-a-room-server)
    - [3.4. Q: What is the password to join a room server?](#34-q-what-is-the-password-to-join-a-room-server)
    - [3.5. Q: Can I retrieve a repeater's private key or set a repeater's private key?](#35-q-can-i-retrieve-a-repeaters-private-key-or-set-a-repeaters-private-key)
    - [3.6. Q: The first byte of my repeater's public key collides with an existing repeater on the mesh. How do I get a new private key with a matching public key that has its first byte of my choosing?](#36-q-the-first-byte-of-my-repeaters-public-key-collides-with-an-existing-repeater-on-the-mesh-how-do-i-get-a-new-private-key-with-a-matching-public-key-that-has-its-first-byte-of-my-choosing)
    - [3.7. Q: My repeater may be suffering from deafness due to high power interference near my mesh's frequency, it is not hearing other in-range MeshCore radios. What can I do?](#37-q-my-repeater-may-be-suffering-from-deafness-due-to-high-power-interference-near-my-meshs-frequency-it-is-not-hearing-other-in-range-meshcore-radios-what-can-i-do)
    - [3.8. Q: How do I make my repeater an observer on the mesh?](#38-q-how-do-i-make-my-repeater-an-observer-on-the-mesh)
    - [3.9. Q: What is multibyte support? What do 1-byte, 2-byte, 3-byte adverts and messages mean?](#39-q-what-is-multibyte-support-what-do-1-byte-2-byte-3-byte-adverts-and-messages-mean)
    - [3.9.1. Q: **What path hash sizes will my repeater forward?**](#391-q-what-path-hash-sizes-will-my-repeater-forward)
    - [3.9.2. Q: **What determines a packet's path hash size?**](#392-q-what-determines-a-packets-path-hash-size)
    - [3.9.3. Q: **How do I change my companion's path hash size?**](#393-q-how-do-i-change-my-companions-path-hash-size)
    - [3.9.4. Q: **What does the CLI command `path.hash.mode` do on a repeater?**](#394-q-what-does-the-cli-command-pathhashmode-do-on-a-repeater)
    - [3.9.5. Q: **Why use 2- or 3-byte path hash for adverts?**](#path-hash-size-adverts)
    - [3.9.6. Q: **When can we move away from 1-byte path hash for channel and direct messages?**](#396-q-when-can-we-move-away-from-1-byte-path-hash-for-channel-and-direct-messages)
- [4. T-Deck Related](#4-t-deck-related)
    - [4.1. Q: Is there a user guide for T-Deck, T-Pager, T-Watch, or T-Display Pro?](#41-q-is-there-a-user-guide-for-t-deck-t-pager-t-watch-or-t-display-pro)
    - [4.2. Q: What are the steps to get a T-Deck into DFU (Device Firmware Update) mode?](#42-q-what-are-the-steps-to-get-a-t-deck-into-dfu-device-firmware-update-mode)
    - [4.3. Q: Why is my T-Deck Plus not getting any satellite lock?](#43-q-why-is-my-t-deck-plus-not-getting-any-satellite-lock)
    - [4.4. Q: Why is my OG (non-Plus) T-Deck not getting any satellite lock?](#44-q-why-is-my-og-non-plus-t-deck-not-getting-any-satellite-lock)
    - [4.5. Q: What size of SD card does the T-Deck support?](#45-q-what-size-of-sd-card-does-the-t-deck-support)
    - [4.6. Q: What is the public key for the default public channel?](#46-q-what-is-the-public-key-for-the-default-public-channel)
    - [4.7. Q: How do I get maps on T-Deck?](#47-q-how-do-i-get-maps-on-t-deck)
    - [4.8. Q: Where do the map tiles go?](#48-q-where-do-the-map-tiles-go)
    - [4.9. Q: How to unlock deeper map zoom and server management features on T-Deck?](#49-q-how-to-unlock-deeper-map-zoom-and-server-management-features-on-t-deck)
    - [4.10. Q: How to decipher the diagnostics screen on T-Deck?](#410-q-how-to-decipher-the-diagnostics-screen-on-t-deck)
    - [4.11. Q: The T-Deck sound is too loud?](#411-q-the-t-deck-sound-is-too-loud)
    - [4.12. Q: Can you customize the sound?](#412-q-can-you-customize-the-sound)
    - [4.13. Q: What is the 'Import from Clipboard' feature on the t-deck and is there a way to manually add nodes without having to receive adverts?](#413-q-what-is-the-import-from-clipboard-feature-on-the-t-deck-and-is-there-a-way-to-manually-add-nodes-without-having-to-receive-adverts)
    - [4.14. Q: How to capture a screenshot on T-Deck?](#414-q-how-to-capture-a-screenshot-on-t-deck)
- [5. General](#5-general)
    - [5.1. Q: What are BW, SF, and CR?](#51-q-what-are-bw-sf-and-cr)
    - [5.2. Q: Do MeshCore clients repeat?](#52-q-do-meshcore-clients-repeat)
    - [5.3. Q: What happens when a node learns a route via a mobile repeater, and that repeater is gone?](#53-q-what-happens-when-a-node-learns-a-route-via-a-mobile-repeater-and-that-repeater-is-gone)
    - [5.4. Q: How does a node discover and reuse a path to its destination?](#54-q-how-does-a-node-discover-and-reuse-a-path-to-its-destination)
    - [5.5. Q: Do public channels always flood? Do private channels always flood?](#55-q-do-public-channels-always-flood-do-private-channels-always-flood)
    - [5.6. Q: What is the public key for the default public channel?](#56-q-what-is-the-public-key-for-the-default-public-channel)
    - [5.7. Q: Is MeshCore open source?](#57-q-is-meshcore-open-source)
    - [5.8. Q: How can I support MeshCore?](#58-q-how-can-i-support-meshcore)
    - [5.9. Q: How do I build MeshCore firmware from source?](#59-q-how-do-i-build-meshcore-firmware-from-source)
    - [5.10. Q: Are there other MeshCore related open source projects?](#510-q-are-there-other-meshcore-related-open-source-projects)
    - [5.11. Q: Does MeshCore support ATAK?](#511-q-does-meshcore-support-atak)
    - [5.12. Q: How do I add a node to the MeshCore Map?](#512-q-how-do-i-add-a-node-to-the-meshcore-map)
    - [5.13. Q: Can I use a Raspberry Pi to update a MeshCore radio?](#513-q-can-i-use-a-raspberry-pi-to-update-a-meshcore-radio)
    - [5.14. Q: Are there projects built around MeshCore?](#514-q-are-there-projects-built-around-meshcore)
    - [5.15. Q: Are there client applications for Windows or Mac?](#515-q-are-there-client-applications-for-windows-or-mac)
    - [5.16. Q: Where can I learn more about MeshCore?](#516-q-where-can-i-learn-more-about-meshcore)
- [6. Troubleshooting](#6-troubleshooting)
    - [6.1. Q: My client says another client or a repeater or a room server was last seen many, many days ago.](#61-q-my-client-says-another-client-or-a-repeater-or-a-room-server-was-last-seen-many-many-days-ago)
    - [6.2. Q: A repeater or a client or a room server I expect to see on my discover list (on T-Deck) or contact list (on a smart device client) are not listed.](#62-q-a-repeater-or-a-client-or-a-room-server-i-expect-to-see-on-my-discover-list-on-t-deck-or-contact-list-on-a-smart-device-client-are-not-listed)
    - [6.3. Q: How to connect to a repeater via BLE (Bluetooth)?](#63-q-how-to-connect-to-a-repeater-via-ble-bluetooth)
    - [6.4. Q: My companion isn't showing up over Bluetooth?](#64-q-my-companion-isnt-showing-up-over-bluetooth)
    - [6.5. Q: I can't connect via Bluetooth, what is the Bluetooth pairing code?](#65-q-i-cant-connect-via-bluetooth-what-is-the-bluetooth-pairing-code)
    - [6.6. Q: My Heltec V3 keeps disconnecting from my smartphone. It can't hold a solid Bluetooth connection.](#66-q-my-heltec-v3-keeps-disconnecting-from-my-smartphone-it-cant-hold-a-solid-bluetooth-connection)
    - [6.7. Q: My RAK/T1000-E/xiao\_nRF52 device seems to be corrupted, how do I wipe it clean to start fresh?](#67-q-my-rakt1000-exiao_nrf52-device-seems-to-be-corrupted-how-do-i-wipe-it-clean-to-start-fresh)
    - [6.8. Q: WebFlasher fails on Linux with failed to open](#68-q-webflasher-fails-on-linux-with-failed-to-open)
- [7. Other Questions:](#7-other-questions)
    - [7.1. Q: How to update nRF (RAK, T114, Seeed XIAO) companion, repeater and room server firmware over the air using the new simpler DFU app?](#71-q-how-to-update-nrf-rak-t114-seeed-xiao-companion-repeater-and-room-server-firmware-over-the-air-using-the-new-simpler-dfu-app)
        - [7.1.1 Q: Can I update Seeed Studio Wio Tracker L1 Pro using OTA?](#711-q-can-i-update-seeed-studio-wio-tracker-l1-pro-using-ota)
    - [7.2. Q: How to update ESP32-based devices over the air?](#72-q-how-to-update-esp32-based-devices-over-the-air)
    - [7.3. Q: Is there a way to lower the chance of a failed OTA device firmware update (DFU)?](#73-q-is-there-a-way-to-lower-the-chance-of-a-failed-ota-device-firmware-update-dfu)
    - [7.4. Q: are the MeshCore logo and font available?](#74-q-are-the-meshcore-logo-and-font-available)
    - [7.5. Q: What is the format of a contact or channel QR code?](#75-q-what-is-the-format-of-a-contact-or-channel-qr-code)
    - [7.6. Q: How do I connect to the companion via Wi-Fi, e.g. using a Heltec V3?](#76-q-how-do-i-connect-to-the-companion-via-wi-fi-eg-using-a-heltec-v3)
    - [7.7. Q: I have a Station G2, or a Heltec V4, or an Ikoka Stick, or a radio with an EByte E22-900M30S or an EByte E22-900M33S module, what should their transmit power be set to?](#77-q-i-have-a-station-g2-or-a-heltec-v4-or-an-ikoka-stick-or-a-radio-with-an-ebyte-e22-900m30s-or-an-ebyte-e22-900m33s-module-what-should-their-transmit-power-be-set-to)
    - [7.8. Q: How do I use Ethernet with a RAK4631?](#78-q-how-do-i-use-ethernet-with-a-rak4631)

## 1. Introduction

### 1.1. Q: What is MeshCore?
**A:** MeshCore is a multi-platform system for enabling secure text-based communications utilizing LoRa radio hardware. It can be used for Off-Grid Communication, Emergency Response & Disaster Recovery, Outdoor Activities, Tactical Security including law enforcement and private security and also IoT sensor networks. ([source](https://meshcore.io/))

MeshCore is free and open source:

- MeshCore is the routing and firmware etc., available on GitHub under MIT license
- There are clients made by the community, such as the web clients, these are free to use, and some are open source too
- The cross-platform mobile app developed by [Liam Cottle](https://liamcottle.com/) for Android/iOS/PC etc. is free to download and use
- The T-Deck firmware is developed by Scott at Ripple Radios, the creator of MeshCore, is also free to flash on your devices and use


Some more advanced, but optional features are available on T-Deck if you register your device for a key to unlock. On the MeshCore smartphone clients for Android and iOS/iPadOS, you can unlock the wait timer for repeater and room server remote management over RF feature.

These features are completely optional and aren't needed for the core messaging experience. They're like super bonus features and to help the developers continue to work on these amazing features, they may charge a small fee for an unlock code to utilize the advanced features.

Anyone is able to build anything they like on top of MeshCore without paying anything.

### 1.2. Q: What do you need to start using MeshCore?
**A:** Everything you need for MeshCore is available at:

- Main Website: [https://meshcore.io](https://meshcore.io)
- Firmware Flasher: [https://flasher.meshcore.io](https://flasher.meshcore.io)
- MeshCore Firmware on GitHub: [https://github.com/meshcore-dev/MeshCore](https://github.com/meshcore-dev/MeshCore)
- MeshCore Companion Web App: [https://app.meshcore.nz](https://app.meshcore.nz)
- MeshCore Map: [https://map.meshcore.io](https://map.meshcore.io)
- Liam Cottle's [MeshCore Technical Presentation](https://www.youtube.com/watch?v=OwmkVkZQTf4)

You need LoRa hardware devices to run MeshCore firmware as clients or server (repeater and room server).

#### 1.2.1. Hardware
MeshCore is available on a variety of 433MHz, 868MHz and 915MHz LoRa devices. For example, Lilygo T-Deck, T-Pager, RAK Wireless WisBlock RAK4631 devices (e.g. 19003, 19007, 19026), Heltec V3, Xiao S3 WIO, Xiao C3, Heltec T114, Station G2, Nano G2 Ultra, Seeed Studio T1000-E. More devices are being added regularly.

For an up-to-date list of supported devices, please go to <https://flasher.meshcore.io>

To use MeshCore without using a phone as the client interface, you can run MeshCore on a LilyGo T-Deck, T-Deck Plus, T-Pager, T-Watch, or T-Display Pro. MeshCore Ultra firmware running on these devices is a complete off-grid secure communication solution.

#### 1.2.2. Firmware
MeshCore firmware is organized by role and, for companions, by host transport.
The main roles are Companion, Repeater, Room Server, and Sensor. The tree also
contains specialized terminal-chat and KISS-modem builds. Availability depends
on the board; use the flasher or that board's PlatformIO environments as the
current source of truth.

#### 1.2.3. Companion Radio Firmware
Companion radios connect MeshCore client software to LoRa. Depending on the
board and build profile, the companion protocol can be exposed over BLE, USB
serial, Wi-Fi, or Ethernet. Some boards also provide a Full Companion profile
with additional local administration features. Check the exact build name and
transport before flashing. Pending messages are held in a volatile shared queue;
capacity depends on the platform and memory profile. See the
[Companion offline message queue](./companion_offline_queue.md) for the exact
defaults and limitations. See <https://meshcore.io> and the web client at
<https://app.meshcore.nz>.

#### 1.2.4. Repeater
Repeaters are used to extend the range of a MeshCore network. Repeater firmware runs on the same devices that run client firmware. A repeater's job is to forward MeshCore packets to the destination device. It does **not** forward or retransmit every packet it receives, unlike other LoRa mesh systems.

A repeater can be remotely administered using a T-Deck running the MeshCore firmware with remote administration features unlocked, or from a BLE Companion client connected to a smartphone running the MeshCore app.

#### 1.2.5. Room Server
A room server is a simple BBS server for sharing posts. T-Deck devices running MeshCore firmware or a BLE Companion client connected to a smartphone running the MeshCore app can connect to a room server.

Room servers store message history on them and push the stored messages to users. Room servers allow roaming users to come back later and retrieve message history. With channels, messages are either received when it's sent, or not received and missed if the channel user is out of range. Room servers are different and more like email servers where you can come back later and get your emails from your mail server.

A room server can be remotely administered using a T-Deck running the MeshCore firmware with remote administration features unlocked, or from a BLE Companion client connected to a smartphone running the MeshCore app.

When a client logs into a room server, the client will receive the previously 32 unseen messages.

Room Servers do not repeat by default. Use `set repeat on` to enable packet
forwarding, `get repeat` to check it, or `set repeat off` to disable it again.
Room Server forwarding does not add the full set of features in Repeater firmware.



---

## 2. Initial Setup

### 2.1. Q: How many devices do I need to start using MeshCore?
**A:** If you have one supported device, flash the BLE Companion firmware and use your device as a client. You can connect to the device using the Android or iOS client via Bluetooth. You can start communicating with other MeshCore users near you.

If you have two supported devices, and there are not many MeshCore users near you, flash both to BLE Companion firmware so you can use your devices to communicate with your nearby friends and family.

If you have two supported devices, and there are other MeshCore users nearby, you can flash one of your devices with BLE Companion firmware and flash another supported device to repeater firmware. Place the repeater high above ground to extend your MeshCore network's reach.

After you flashed the latest firmware onto your repeater device, keep the device connected to your computer via USB serial, use the console feature on the web flasher and set the frequency for your region or country, so your client can remote administer the repeater or room server over RF:

`set freq {frequency}`

The repeater and room server CLI reference is here: <https://docs.meshcore.io/cli_commands>

If you have more supported devices, you can use your additional devices with the room server firmware.

### 2.2. Q: Does MeshCore cost any money?
**A:** All radio firmware versions (e.g. for Heltec V3, RAK, T-1000E, etc.) are free and open source developed by Scott at Ripple Radios.

The native Android and iOS client uses the freemium model and is developed by Liam Cottle.

The T-Deck firmware is free to download and most features are available without cost. To support the firmware developer, you can pay for a registration key to unlock your T-Deck for deeper map zoom and remote server administration over RF using the T-Deck. You do not need to pay for the registration to use your T-Deck for direct messaging and connecting to repeaters and room servers.


### 2.3. Q: What frequencies are supported by MeshCore?
**A:** Supported frequencies depend on the radio hardware and the rules for the
country in which it operates. Common MeshCore hardware covers portions of the
433, 868, and 915 MHz ISM bands.

Use the current regional preset offered by the client or flasher, confirm it
with the local MeshCore community, and comply with local frequency, bandwidth,
duty-cycle, and power limits. Do not copy an old frequency from this FAQ.
Narrow presets commonly use BW62.5 with a lower spreading factor; their exact
frequency and SF are region-specific and can change as deployments coordinate.

If you have consensus from your community in your region to update your region's preset recommendation, please post your update request on  the [#meshcore-app](https://discord.com/channels/1343693475589263471/1391681655911088241) channel on the [MeshCore Discord server ](https://meshcore.gg) to let Liam Cottle know.



### 2.4. Q: What is an "advert" in MeshCore?
**A:**
An advert announces a node and its public information to the network.

MeshCore allows you to manually broadcast your name, position and public encryption key, which is also signed to prevent spoofing. When you click the advert button, it broadcasts that data over LoRa. MeshCore calls that an Advert. There's two ways to advert, "zero hop" and "flood".

* Zero hop means your advert is broadcast to anyone that can hear it, and that's it.
* Flooded means it's broadcast and then repeated by all the repeaters that hear it.

MeshCore clients only advertise themselves when the user initiates it. A repeater sends a flood advert once every 12 hours by default. This interval can be configured using the following command:

`set flood.advert.interval {hours}`

The separate `set advert.interval {minutes}` command controls the local zero-hop advert timer.

### 2.5. Q: Is there a hop limit?

**A:** Internally the firmware has maximum limit of 64 hops. In real world settings it will be difficult to get close to the limit due to the environments and timing as packets travel further and further. We want to hear how far your MeshCore conversations go.


---


## 3. Server Administration

### 3.1. Q: How do you configure a repeater or a room server?

**A:** When MeshCore is flashed onto a LoRa device for the first time, it is necessary to set the server device's frequency to make it utilize the frequency that is legal in your country or region.

Repeater or room server can be administered with one of the options below:

- After a repeater or room server firmware is flashed onto a LoRa device, go to <https://config.meshcore.io> and use the web user interface to connect to the LoRa device via USB serial. From there you can set the name of the server, its frequency and other related settings, location, passwords etc.

![image](https://github.com/user-attachments/assets/2a9d9894-e34d-4dbe-b57c-fc3c250a2d34)

- Connect the server device using a USB cable to a computer running Chrome on <https://flasher.meshcore.io>, then use the `console` feature to connect to the device

- Use a MeshCore smartphone client to remotely administer servers via LoRa.

- A T-Deck running unlocked/registered MeshCore firmware. Remote server administration is enabled through registering your T-Deck with Ripple Radios. It is one of the ways to support MeshCore development. You can register your T-Deck at:

<https://buymeacoffee.com/ripplebiz/e/249834>


### 3.2. Q: Do I need to set the location for a repeater?
**A:** While not required, with location set for a repeater it will show up on the MeshCore map in the future. Set location with the following command:

`set lat <GPS Lat>`

`set lon <GPS Lon>`

You can get the latitude and longitude from Google Maps by right-clicking the location you are at on the map.

### 3.3. Q: What is the password to administer a repeater or a room server?
**A:** The default admin password to a repeater and room server is `password`. Use the following command to change the admin password:

`password {new-password}`

Repeaters and rooms send `CHANGE YOUR PASSWORD` to admins on login while the
admin password still matches the firmware default.

### 3.4. Q: What is the password to join a room server?
**A:** The default guest password to a room server is `hello`. Use the following command to change the guest password:

`set guest.password {guest-password}`

### 3.5. Q: Can I retrieve a repeater's private key or set a repeater's private key?
**A:** You can issue these commands to get or set a repeater's private key using a USB serial connection.

`get prv.key` to print a repeater's private key on the serial console
`set prv.key <hex>` to set a repeater's private key on the serial console

Reboot the repeater after `set prv.key <hex>` command for the new private key to take effect.

### 3.6. Q: The first byte of my repeater's public key collides with an existing repeater on the mesh. How do I get a new private key with a matching public key that has its first byte of my choosing?
**A:** You can generate a new private key and specify the first byte of its public key here: <https://gessaman.com/mc-keygen>

Having multiple repeaters with the same first byte ID does not negatively affect the mesh or its functionality. Flood and pathed packets will still reach their destinations. First byte ID collision makes traceroute and path analysis harder because these tools don't know exactly which of the two (or more) colliding repeaters is the one in the path.

Best practice is when you set up a new repeater, choose a public key that is not in use. If it is not possible to find a unique first byte for your repeater's public key, choose one that is unique within about 10 miles (16 km) to minimize collision with nearby repeaters.


### 3.7. Q: My repeater may be suffering from deafness due to high power interference near my mesh's frequency, it is not hearing other in-range MeshCore radios. What can I do?
**A:** Periodic receive maintenance may help; its effect depends on the radio
and interference conditions. Configure it with:

`set agc.reset.interval <number>`

The unit is seconds, rounded down to a multiple of four. On receive-refresh
builds, including Heltec V4, this schedules a checked sleep/wake cycle. With
`agc.old auto` and AGC enabled, supported boards also run full receiver
calibration every four minutes when Radio2 is off. With Radio2 on, calibration
follows a successful refresh only at configured intervals of 240 seconds or
longer. Neither method establishes a measured improvement in sensitivity.

`set agc.old 600` instead selects an independent old reset every ten minutes;
`set agc.old off` disables old periodic resets, including the automatic half.
These settings are saved across reboot. See [AGC settings](cli_commands.md#view-or-change-the-agc-reset-interval)
and the [old/new comparison](radio_agc.md).

The existing full reset is skipped while a packet is pending, being received, or being
transmitted. When safe, `RadioLibWrapper::resetAGC()` warm-sleeps the radio,
returns the wrapper to idle so receive mode is re-armed, reapplies the cached RX
boost setting, and starts a fresh noise-floor calibration.

#### 3.7.1. Q: Can firmware recover an external radio whose BUSY pin is stuck high?
**A:** Current firmware first attempts a non-destructive RX/AGC re-arm and then
uses a physical radio reset when the board exposes one. A normal RadioLib
reinitialization is not reported as a hard reset unless firmware can actually
pulse NRST or cycle the radio's power rail.

Most supported external-radio boards expose NRST directly. RAK3401 pulses its
dedicated NRST while leaving the shared peripheral rail and SPI controller
intact, and LilyGo T-Beam 1W can cycle the radio regulator. The generic Tenstar
C3 target describes a user-wired radio and has no reset connection by default.
For unattended recovery on that target, wire NRST to a free GPIO and override
`P_LORA_RESET` with that GPIO in the build configuration.

The SenseCAP T1000-E LR1110 path was hardware-qualified with 50 successful
radio-only resets: 25 in continuous receive and 25 with RX power saving active.
The saved radio tuple, TX power, RX gain, and RX power-saving configuration were
restored after every reset, bidirectional LoRa status traffic still passed, and
the nRF52840 uptime remained continuous.

An integrated STM32WL radio has no independently resettable RF peripheral, so
it intentionally remains on the bounded soft-recovery path. If its radio core
cannot recover, resetting only the radio is electrically impossible; the MCU
must be restarted.

#### 3.7.2. Q: Does firmware automatically update LR1110 transceiver firmware?
**A:** No. A transceiver update erases and rewrites the LR1110 itself, so it is
not performed as a side effect of installing ordinary device firmware. Use the
hardware vendor's physical-access maintenance procedure and verify the exact
LR1110 and bootloader versions before changing them.

Full remediation of
[Semtech SEM-PSA-2026-001](https://www.semtech.com/company/security/security-bulletins/sem-psa-2026-001)
requires LR1110 BL2 0x1001 as well as the applicable transceiver firmware. It
is a separate two-stage maintenance procedure and is not performed
automatically by MeshCore.

#### 3.7.3. Q: How does firmware handle LR2021 low/high-band changes?
**A:** Firmware first selects the board's matching RF path, retunes the radio,
and then reapplies output power so the LR2021 selects the correct low- or
high-frequency PA. It also uses the matching RF-switch mode when RX or TX is
launched. LR2021 high-band output power is limited to 12 dBm; a lower
board-specific limit still takes precedence.

On Meshnology W12, the two external FEM supplies are mutually exclusive:
GPIO4 powers the sub-GHz GC1109 path and GPIO3 powers the 2.4 GHz RFX2402E
path. Both supplies are disabled before the selected one is enabled. Temporary
radio settings preserve the saved TX power and safely clamp only the active
band; returning to the saved settings restores its applicable power. A
permanent frequency change clamps the saved TX power to the new band's limit.

The W12 RF-switch update from [upstream #3579](https://github.com/meshcore-dev/MeshCore/pull/3579)
keeps the sub-GHz amplifier biased in standby. Before changing FEM supplies,
firmware lowers its control pins; high-band standby and shutdown keep the
unpowered sub-GHz amplifier's controls low. The existing LF/HF rail isolation
is retained. The [LR2021 receive fix in #3512](https://github.com/meshcore-dev/MeshCore/pull/3512)
is covered by checked FIFO reads, interrupt acknowledgement and automatic RX
rearming. Physical W12 packet-start power and current measurements are still
required to qualify the RF result.

The external SX1262, SX1268, LLCC68, LR1110, and LR2021 drivers also bound the
post-SetTx BUSY wait. A failed PA ramp therefore returns an error and can enter
the physical-reset recovery path instead of hanging the node indefinitely.


### 3.8. Q: How do I make my repeater an observer on the mesh?
**A:** The observer instruction is available here: <https://analyzer.letsmesh.net/observer/onboard>

### 3.9. Q: What is multibyte support? What do 1-byte, 2-byte, 3-byte adverts and messages mean?
**A:**
The original MeshCore protocol design uses the first byte of a repeater's public key to denote the repeater in a path. And with 1 byte for each repeater in the path, MeshCore packets can travel as many as 64 hops.

However, with 1 byte, there are only 254 unique IDs (exclude 00 and FF which are reserved). Many meshes group have multiple repeaters with the same first byte in their public keys. Packets continue to pass through repeaters and the mesh is not harmed in any way. It does make it harder for tools to analyze paths with duplicated repeater IDs.

Firmware version 1.14 and newer introduces the ability for repeaters to advert with 1-, 2-, or 3-byte adverts. Companions can also send out channel and direct messages with 1-, 2-, or 3-byte path. Adverts and messages sent in 1-byte path is compatible with repeater firmware older or newer than 1.14. They will travel up to 64 hops. 2-byte adverts and messages will travel up to 32 hops. 3-byte adverts and messages will travel up to 21 hops.

### 3.9.1. Q: **What path hash sizes will my repeater forward?**
Repeaters running firmware 1.14+ repeat packets sent with 1-, 2-, or 3-byte path hash. Repeaters on firmware older than 1.14 only repeat 1-byte path hash packets and silently drop 2- and 3-byte packets.

### 3.9.2. Q: **What determines a packet's path hash size?**
The original packet sender determines the path hash size. The most common original sender is a companion app. The other common original sender is a repeater, when it broadcasts its advert.

### 3.9.3. Q: **How do I change my companion's path hash size?**
As of firmware version 1.14 and MeshCore app version 1.41.0, in the MeshCore app, you can set your companion's message path hash size in `Settings (gear icon)`, `Experimental Settings`.

Until your regional mesh has the vast majority of the repeaters updated to 1.14+ firmware, it is recommended to keep your companion at the default 1-byte because pre-1.14 repeaters will silently drop messages with larger path hashes.

### 3.9.4. Q: **What does the CLI command `path.hash.mode` do on a repeater?**
This CLI command `path.hash.mode` *only* controls the path hash size used in a repeater's own advert broadcasts. It does **NOT** affect which packets the repeater forwards. A repeater with firmware 1.14+ always forward 1-, 2-, and 3-byte packets regardless of this setting.

Usage: `set path.hash.mode {0|1|2}`:

```
+----------------+-----------------------+
| path.hash.mode | Advert path hash size |
+----------------+-----------------------+
| 0              | 1 byte (default)      |
+----------------+-----------------------+
| 1              | 2 bytes               |
+----------------+-----------------------+
| 2              | 3 bytes               |
+----------------+-----------------------+
```

It is safe to set your 1.14+ repeaters to mode 1 or 2.

<a id="path-hash-size-adverts"></a>
### 3.9.5. Q: **Why use 2- or 3-byte path hash for adverts?**

A longer path hash helps tools like the LetsMesh.net Analyzer and MeshMapper disambiguate repeaters more reliably. With only 1 byte, the chance of different repeaters having the same first byte in their public key is high, making it harder to tell them apart in mesh network analysis. Since this only affects adverts, there's no downside. 2- and 3-byte adverts don't travel as far as 1-byte adverts, but it is not important for MeshCore nodes to hear a repeater's advert that is 21 or 32 hops away.

### 3.9.6. Q: **When can we move away from 1-byte path hash for channel and direct messages?**

You should move to send 2-byte or 3-byte channel and direct messages when the vast majority of the repeaters in your regional mesh are updated to firmware version 1.14 or newer. Setting your repeater's `path.hash.mode` to 1 (for 2-byte path hash) or 2 (for 3-byte path hash) now helps the community gauge to how many repeaters have updated to 1.14+. Please work with your MeshCore community together to decide when to switch to 2-byte path or 3-byte path for channel and direct messages.


---

## 4. T-Deck Related

### 4.1. Q: Is there a user guide for T-Deck, T-Pager, T-Watch, or T-Display Pro?
**A:** Yes, it is available on <https://buymeacoffee.com/ripplebiz/ultra-v7-7-guide-meshcore-users>

### 4.2. Q: What are the steps to get a T-Deck into DFU (Device Firmware Update) mode?
**A:**

1. Device off
2. Connect USB cable to device
3. Hold down trackball (keep holding)
4. Turn on device
5. Hear USB connection sound
6. Release trackball
7. T-Deck in DFU mode now
8. At this point you can begin flashing using <https://flasher.meshcore.io>

### 4.3. Q: Why is my T-Deck Plus not getting any satellite lock?
**A:** For T-Deck Plus, the GPS baud rate should be set to **38400**. Also, some T-Deck Plus devices were found to have the GPS module installed upside down, with the GPS antenna facing down instead of up. If your T-Deck Plus still doesn't get any satellite lock after setting the baud rate to 38400, you might need to open the device to check the GPS orientation.

GPS on T-Deck is always enabled. You can skip the "GPS clock sync" and the T-Deck will continue to try to get a GPS lock. You can go to the `GPS Info` screen; you should see the `Sentences:` counter increasing if the baud rate is correct.

[Source](https://discord.com/channels/826570251612323860/1330643963501351004/1356609240302616689)

### 4.4. Q: Why is my OG (non-Plus) T-Deck not getting any satellite lock?
**A:** The OG (non-Plus) T-Deck doesn't come with a GPS. If you added a GPS to your OG T-Deck, please refer to the manual of your GPS to see what baud rate it requires. Alternatively, you can try to set the baud rate from 9600, 19200, etc., and up to 115200 to see which one works.

### 4.5. Q: What size of SD card does the T-Deck support?
**A:** Users have had no issues using 16GB or 32GB SD cards. Format the SD card to **FAT32**.

### 4.6. Q: What is the public key for the default public channel?
**A:**
T-Deck uses the same key the smartphone apps use but in base64
`izOH6cXN6mrJ5e26oRXNcg==`

There is no `=` key on the T-Deck's hardware keyboard. You can use the on-screen software keyboard to enter `=`. Tap the text box to enable the on-screen software keyboard.
The third character is the capital letter `O` (Oh), not zero `0`

The smartphone app key is in hex:
`8b3387e9c5cdea6ac9e5edbaa115cd72`

[Source](https://discord.com/channels/826570251612323860/1330643963501351004/1354194409213792388)

### 4.7. Q: How do I get maps on T-Deck?
**A:** You need map tiles. You can get pre-downloaded map tiles here (a good way to support development):

- <https://buymeacoffee.com/ripplebiz/e/342543> (Europe)
- <https://buymeacoffee.com/ripplebiz/e/342542> (US)

Another way to download map tiles is to use this Python script to get the tiles in the areas you want:
<https://github.com/fistulareffigy/MTD-Script>

There is also a modified script that adds additional error handling and parallel downloads:
<https://github.com/TheBestJohn/MTD-Script>

### 4.8. Q: Where do the map tiles go?
Once you have the tiles downloaded, copy the `\tiles` folder to the root of your T-Deck's SD card.

### 4.9. Q: How to unlock deeper map zoom and server management features on T-Deck?
**A:** You can download, install, and use the T-Deck firmware for free, but it has some features (map zoom, server administration) that are enabled if you purchase an unlock code for \$10 per T-Deck device.
Unlock page: <https://buymeacoffee.com/ripplebiz/e/249834>

### 4.10. Q: How to decipher the diagnostics screen on T-Deck?

**A:** Space is tight on T-Deck's screen, so the information is a bit cryptic. The format is :
`{hops} l:{packet-length}({payload-len}) t:{packet-type} snr:{n} rssi:{n}`

See here for packet-type:
<https://github.com/meshcore-dev/MeshCore/blob/main/src/Packet.h#L19>

| Value | Payload |
|---|---|
| `0x00` | Request |
| `0x01` | Response |
| `0x02` | Plain text message |
| `0x03` | Acknowledgment |
| `0x04` | Node advertisement |
| `0x05` | Group text |
| `0x06` | Group datagram |
| `0x07` | Anonymous request |
| `0x08` | Returned path |
| `0x09` | Trace |
| `0x0A` | Multipart |
| `0x0B` | Control/discovery data |
| `0x0C` | OTA-over-LoRa data |
| `0x0D`-`0x0E` | Reserved |
| `0x0F` | Raw custom data |

See [Packet Format](packet_format.md) and [Payload Format](payloads.md) for the
maintained descriptions.

[Source](https://discord.com/channels/1343693475589263471/1343693475589263474/1350611321040932966)

### 4.11. Q: The T-Deck sound is too loud?
### 4.12. Q: Can you customize the sound?
**A:** You can customize the sounds on the T-Deck, by placing `.mp3` files onto the `root` dir of the SD card. The files are:

* `startup.mp3`
* `error.mp3`
* `alert.mp3`
* `new-advert.mp3`
* `existing-advert.mp3`

### 4.13. Q: What is the 'Import from Clipboard' feature on the t-deck and is there a way to manually add nodes without having to receive adverts?
**A:** 'Import from Clipboard' is for importing a contact via a file named 'clipboard.txt' on the SD card. The opposite, is in the Identity screen, the 'Card to Clipboard' menu, which writes to 'clipboard.txt' so you can share yourself (call these 'biz cards', that start with "meshcore://...")

### 4.14. Q: How to capture a screenshot on T-Deck?
**A:** To capture a screenshot on a T-Deck, long press the top-left corner of the screen. The screenshot is saved to the microSD card, if one is inserted into the device.

---

## 5. General

### 5.1. Q: What are BW, SF, and CR?
**A:**

**BW is bandwidth** - width of frequency spectrum that is used for transmission

**SF is spreading factor** - how much should the communication spread in time

**CR is coding rate** - from: <https://www.thethingsnetwork.org/docs/lorawan/fec-and-code-rate>

TL;DR: default CR to 5 for good stable links. If it is not a solid link and is intermittent, change CR to 7 or 8.

Forward Error Correction is a process of adding redundant bits to the data to be transmitted. During the transmission, data may get corrupted by interference (changes from 0 to 1 / 1 to 0). These error correction bits are used at the receivers for restoring corrupted bits.

The Code Rate of a forward error correction expresses the proportion of bits in a data stream that actually carry useful information.

There are 4 code rates used in LoRaWAN:

4/5
4/6
5/7
4/8

For example, if the code rate is 5/7, for every 5 bits of useful information, the coder generates a total of 7 bits of data, of which 2 bits are redundant.

Making the bandwidth 2x wider (from BW125 to BW250) allows you to send 2x more bytes in the same time. Making the spreading factor 1 step lower (from SF10 to SF9) allows you to send 2x more bytes in the same time.

Lowering the spreading factor makes it more difficult for the gateway to receive a transmission, as it will be more sensitive to noise. You could compare this to two people talking in a noisy place (a bar for example). If you're far from each other, you have to talk slow (SF10), but if you're close, you can talk faster (SF7)

So, it's a balancing act between speed of the transmission and resistance to noise.
The Things Network is mainly focused on LoRaWAN, but the LoRa low-level stuff still checks out for any LoRa project

### 5.2. Q: Do MeshCore clients repeat?
**A:** Companion clients do not repeat by default. Supported builds can opt into
bounded client repeating on permitted frequencies, and the emergency-channel
path has a bounded delayed relay behavior. Dedicated repeaters remain the
normal and recommended way to extend network coverage. Room servers can repeat
when explicitly configured, but separating the roles is generally preferable.

### 5.3. Q: What happens when a node learns a route via a mobile repeater, and that repeater is gone?
**A:** If you used to reach a node through a repeater and the repeater is no longer reachable, the client will send the message using the existing (but now broken) known path, the message will fail after 3 retries, and the app will reset the path and send the message as flood on the last retry by default. This can be turned off in settings. If the destination is reachable directly or through another repeater, the new path will be used going forward. Or you can set the path manually if you know a specific repeater to use to reach that destination.

In the case if users are moving around frequently, and the paths are breaking, they just see the phone client retries and revert to flood to attempt to re-establish a path.

### 5.4. Q: How does a node discover and reuse a path to its destination?
Routes are stored in sender's contact list. When you send a message the first time, the message first gets to your destination by flood routing. When your destination node gets the message, it will send back a delivery report to the sender with all repeaters that the original message went through. This delivery report is flood-routed back to you the sender and is a basis for future direct path. When you send the next message, the path will get embedded into the packet and be evaluated by repeaters. If the hop and address of the repeater matches, it will retransmit the message, otherwise it will not retransmit, hence minimizing utilization.

[Source](https://discord.com/channels/826570251612323860/1330643963501351004/1351279141630119996)

### 5.5. Q: Do public channels always flood? Do private channels always flood?
**A:** Yes, group channels are A to B, so there is no defined path. They have to flood. Repeaters can however deny flood traffic up to some hop limit, with the `set flood.max` CLI command. Administrators of repeaters get to set the rules of their repeaters.

[Source](https://discord.com/channels/1343693475589263471/1343693475589263474/1350023009527664672)


### 5.6. Q: What is the public key for the default public channel?
**A:** The smartphone app key is in hex:

`8b3387e9c5cdea6ac9e5edbaa115cd72`

T-Deck uses the same key but in base64:

`izOH6cXN6mrJ5e26oRXNcg==`

The third character is the capital letter `O`, not zero `0`.

[Source](https://discord.com/channels/826570251612323860/1330643963501351004/1354194409213792388)


### 5.7. Q: Is MeshCore open source?
**A:** Most of the firmware is freely available. Everything is open source except the T-Deck firmware and Liam's native mobile apps.

Firmware repo: <https://github.com/meshcore-dev/MeshCore>

### 5.8. Q: How can I support MeshCore?
**A:** Provide your honest feedback on GitHub and on [MeshCore Discord server](https://meshcore.gg). Spread the word of MeshCore to your friends and communities; help them get started with MeshCore. Support Scott's MeshCore development at <https://buymeacoffee.com/ripplebiz>.

Support Liam Cottle's smartphone client development by unlocking the server administration wait gate with in-app purchase

Support Rastislav Vysoky (recrof)'s flasher website and the map website development through [PayPal](https://www.paypal.com/donate/?business=DREHF5HM265ES&no_recurring=0&item_name=If+you+enjoy+my+work%2C+you+can+support+me+here%3A&currency_code=EUR) or [Revolut](https://revolut.me/recrof)

### 5.9. Q: How do I build MeshCore firmware from source?
**A:** See instructions here:
<https://discord.com/channels/826570251612323860/1330643963501351004/1341826372120608769>

Build instructions for MeshCore:

For Windows, first install WSL and Python+pip via: <https://plainenglish.io/python/setting-up-python-on-windows-subsystem-for-linux-wsl-26510f1b2d80>

(Linux, Windows+WSL) In the terminal/shell:
```
sudo apt update
sudo apt install libpython3-dev
sudo apt install python3-venv
```
Mac: python3 should be already installed.

Then it should be the same for all platforms:
```
python3 -m venv meshcore-venv
cd meshcore-venv && source bin/activate
pip install -U platformio
git clone https://github.com/meshcore-dev/MeshCore.git
cd MeshCore
```
Choose an exact environment listed by `pio project config` or in the target
board's `variants/*/platformio.ini`. For example:
```
pio run -e RAK_4631_repeater
```
The output is under `.pio/build/RAK_4631_repeater/`. Set the radio parameters to
your current regional preset after flashing; if changing build defaults, keep
that local change out of commits unless it is intended for every user.

### 5.10. Q: Are there other MeshCore related open source projects?

**A:** [Liam Cottle](https://liamcottle.com/)'s MeshCore web client and MeshCore JavaScript library are open source under MIT license.

Web client: <https://github.com/liamcottle/meshcore-web>
JavaScript: <https://github.com/meshcore-dev/meshcore.js>

### 5.11. Q: Does MeshCore support ATAK?
**A:** This repository does not ship or document an official ATAK integration.
An external integration must account for LoRa airtime, moving endpoints, stale
direct paths, and the collision cost of frequent flood fallback. Optional,
bounded Companion repeating does not turn every mobile client into a dedicated
repeater and does not remove those capacity constraints. Check current
community projects before designing a deployment.

[Source](https://discord.com/channels/826570251612323860/1330643963501351004/1354780032140054659)

### 5.12. Q: How do I add a node to the [MeshCore Map](https://map.meshcore.io)?
**A:**

To add a BLE Companion radio, connect to the BLE Companion radio from the MeshCore smartphone app. In the app, tap the `3 dot` menu icon at the top right corner, then tap `Internet Map`. Tap the `3 dot` menu icon again and choose `Add me to the Map`

To add a Repeater or Room Server to the map, go to the Contact List, tap the `3 dot` next to the Repeater or Room Server you want to add to the Internet Map, tap `Share`, then tap `Upload to Internet Map`.

You can use the same companion (same public key) that you used to add your repeaters or room servers to remove them from the Internet Map.


### 5.13. Q: Can I use a Raspberry Pi to update a MeshCore radio?
**A:** Yes.
Below are the instructions to flash firmware onto a supported LoRa device using a Raspberry Pi over USB serial.

> Instructions for nRF devices like RAK, T1000-E, T114 are immediately after the ESP instructions

For ESP-based devices (e.g. Heltec V3) you need:

1. Download the firmware file from <https://flasher.meshcore.io>.
    - Select the exact board and role. Artifact names and release URLs include a
      changing version and commit, so copy the current download URL instead of
      using an example URL from a guide.
    - A non-merged application image is for an already compatible bootloader
      and partition table. A merged image also contains low-level flash data.
      Back up settings before either operation; do not assume a merged flash
      preserves configuration, pairing data, or a previous partition layout.
    - To download a copied URL from the shell, use
      `curl -L '<copied-url>' -o <firmware>.bin`.
2. Confirm the `ttyXXXX` device path on your Raspberry Pi.
    - Run `ls /dev/ttyACM* /dev/ttyUSB* 2>/dev/null` before and after connecting
      the board. ESP devices can appear under either name.
3. Install esptool in a virtual environment.
    - `python3 -m venv .venv && . .venv/bin/activate`
    - `python -m pip install --upgrade esptool`
4. Flash the firmware.
    - For non-merged bin:
        - `python -m esptool --port /dev/ttyUSB0 --chip auto write-flash 0x10000 <non-merged-firmware>.bin`
    - For merged bin:
        - `python -m esptool --port /dev/ttyUSB0 --chip auto write-flash 0x00000 <merged-firmware>.bin`

**Instructions for nRF devices:**

For nRF devices (e.g. RAK, Heltec T114) you need the following:

1. Download the firmware file from <https://flasher.meshcore.io>.
    - Select the exact board and role, and download its current ZIP package.
      Do not rename a package from another board or reuse a static versioned URL.
2. Confirm the `ttyXXXX` device path on your Raspberry Pi.
    - Run `ls /dev/ttyACM* /dev/ttyUSB* 2>/dev/null`; nRF bootloaders commonly
      appear as `/dev/ttyACM0`, but the number can change.
3. In a virtual environment, install adafruit-nrfutil:
    - `python3 -m venv .venv && . .venv/bin/activate`
    - `python -m pip install --upgrade adafruit-nrfutil`
4. Flash the nRF device.
    - `adafruit-nrfutil --verbose dfu serial --package <firmware-package>.zip -p /dev/ttyACM0 -b 115200 --singlebank --touch 1200`


To manage a repeater or room server connected to a Pi over USB serial using shell commands, you need to install `picocom`. To install `picocom`, run the following command:

- `sudo apt install picocom`

To start managing your USB serial-connected device using picocom, use the following command:

- `picocom -b 115200 /dev/ttyUSB0 --imap lfcrlf`

From here, reference repeater and room server command line commands in the MeshCore docs here:

- <https://docs.meshcore.io/cli_commands>


### 5.14. Q: Are there projects built around MeshCore?
**A:** Yes, there are many. MeshCore's protocol is open source using the MIT license. The MIT license and the open source protocol makes it very easy for the MeshCore community to build new firmware for radios, applications on mobile devices, map tools, and analysis tools, and integration with other projects like Home Assistant.

As new MeshCore community projects become available on a weekly basis, we have stopped tracking them here in this FAQ. [samuk](https://github.com/samuk) maintains a very exhaustive list of MeshCore community project at <https://github.com/samuk/awesome-meshcore/blob/main/README.md>. samuk accepts PRs and merges them regularly.


### 5.15. Q: Are there client applications for Windows or Mac?
**A:** Yes, the same iOS and Android client is also available for Windows and Mac. You can find them together with the Android APK here:
<https://files.liamcottle.net/MeshCore>

Both the Windows and Mac versions of the client app are fully unlocked and are free to use.

### 5.16. Q: Where can I learn more about MeshCore?
**A:** Start with the [MeshCore documentation](https://docs.meshcore.io) and
[QuickStart playlist](https://www.youtube.com/watch?v=iaFltojJrAc&list=PLshzThxhw4O4WU_iZo3NmNZOv6KMrUuF9).
For this fork, see [feature switches by role](role_feature_switches.md).


---

## 6. Troubleshooting

### 6.1. Q: My client says another client or a repeater or a room server was last seen many, many days ago.
### 6.2. Q: A repeater or a client or a room server I expect to see on my discover list (on T-Deck) or contact list (on a smart device client) are not listed.
**A:**

- If your client is a T-Deck, it may not have its time set (no GPS installed, no GPS lock, or wrong GPS baud rate).
- If you are using the Android or iOS client, the other client, repeater, or room server may have the wrong time.

You can get the epoch time on <https://www.epochconverter.com> and use it to set your T-Deck clock. For a repeater and room server, the admin can use a T-Deck to remotely set their clock (clock sync), or use the `time` command in the USB serial console with the server device connected.

### 6.3. Q: How to connect to a repeater via BLE (Bluetooth)?
**A:** You can't connect to a device running repeater firmware via Bluetooth. You can connect to devices running the BLE companion firmware via Bluetooth using the Android app.

### 6.4. Q: My companion isn't showing up over Bluetooth?
**A:** Make sure that you flashed the Bluetooth companion firmware and not the USB-only companion firmware.

### 6.5. Q: I can't connect via Bluetooth, what is the Bluetooth pairing code?
**A:** The default Bluetooth pairing code is `123456` on builds without a
physical display. Display-equipped Companion builds generate a six-digit PIN
at boot and show it when a client requests pairing. The display stays awake on
the PIN page until Bluetooth connects or the two-minute pairing window expires.

### 6.6. Q: My Heltec V3 keeps disconnecting from my smartphone. It can't hold a solid Bluetooth connection.
**A:** Heltec V3 has a very small coil antenna on its PCB for Wi-Fi and Bluetooth connectivity. It has a very short range, only a few feet. It is possible to remove the coil antenna and replace it with a 31mm wire. The BT range is much improved with the modification.

### 6.7. Q: My RAK/T1000-E/xiao_nRF52/... device seems to be corrupted, how do I wipe it clean to start fresh?
**A: If you're able to connect to the device from your MeshCore app**

1. Navigate to Gear icon(Settings) on the upper right corner
2. Click on `Export Settings` button, choose `Select All` and Confirm. This will save your Node configuration
3. Now choose `Factory Reset` option
4. Confirm that you want to reset your device
5. Go to Bluetooth System settings and remove pairing of the device, so you can connect again
6. Connect your device in the app and enter the PIN
7. Navigate to Gear icon(Settings) on the upper right corner
8. Click on `Import Settings` and choose the file from 2., click on `Select All` and Confirm
9. Find `Reboot` button on of the Settings list

**B: You're not able to connect to the App**

1. Connect USB cable to your device
2. Go to https://flasher.meshcore.io
3. Search for your device in the list
4. Choose `Companion Bluetooth`
5. Press `Enter DFU mode` button, choose your USB device
6. Press `Erase Flash` button, choose the device again and wait until it completes
7. Press `Flash!` button and choose the USB device last time
8. The device is erased and newest firmware is installed
9. You might need to remove the pairing in Bluetooth System Settings in order to re-pair the app again.

An erase application or ordinary application ZIP/UF2 does **not** repair a
damaged or partially overwritten SoftDevice. This can happen after flashing an
nRF52 image for a different board or SoftDevice layout. A characteristic
failure is that the application can boot and read its filesystem, but reboots
or hangs when it writes or formats internal flash. Repeating `Erase Flash` is
not a recovery for that condition.

Recover it with a combined **bootloader + SoftDevice** package for the exact
board (including XIAO Sense versus non-Sense), installed through serial/BLE DFU
or SWD. With `adafruit-nrfutil`, the serial form is:

```bash
adafruit-nrfutil dfu serial -p <port> \
  -pkg <exact-board-bootloader-with-softdevice>.zip -sb -t 1200
```

Then install the exact-board MeshCore application. Do not use an application-
only UF2, filesystem formatter, or a similarly named package from another
nRF52 board as a substitute. See the confirmed XIAO recovery in
[issue #3284](https://github.com/meshcore-dev/MeshCore/issues/3284) and obtain
the matching package from the
[OTAFIX releases](https://github.com/oltaco/Adafruit_nRF52_Bootloader_OTAFIX/releases).

Separately, starting in firmware version 1.7.0, there is a CLI Rescue mode. If your device has a user button (e.g. some RAK, T114), you can activate the rescue mode by holding down the user button of the device within 8 seconds of boot. Then you can use the 'Console' on <https://flasher.meshcore.io>

### 6.8. Q: WebFlasher fails on Linux with failed to open
**A:** If the usb port doesn't have the right ownership for this task, the process fails with the following error:

`NetworkError: Failed to execute 'open' on 'SerialPort': Failed to open serial port.`

Allow user access on your USB port:

`sudo setfacl -m u:$USER:rw /dev/ttyUSB0`

---

## 7. Other Questions:

### 7.1. Q: How to update nRF (RAK, T114, Seeed XIAO) companion, repeater and room server firmware over the air using the new simpler DFU app?
**A:** The steps below work on both Android and iOS as nRF has made both apps' user interface the same on both platforms:

With updated MeshCore and standard OTAFIX 2.4.21 or later, use `start ota`
with a Legacy ZIP or `start ota secure` with a Secure DFU ZIP. On older
dual-service bootloaders, Android may select Secure DFU automatically.
If a Legacy ZIP reports `INVALID OBJECT`, use a Secure DFU application ZIP
for the same board on standard OTAFIX 2.4.13 or later.

1. Download nRF's DFU app from iOS App Store or Android's Play Store, you can find the app by searching for `nrf dfu`, the app's full name is `nRF Device Firmware Update`
2. On <https://flasher.meshcore.io>, download the **ZIP** version of the firmware for your nRF device (e.g. RAK or Heltec T114 or Seeed Studio's Xiao)
3. From the MeshCore app, log in remotely to the repeater you want to update with admin privileges
4. Go to the Command Line tab, type `start ota` and hit enter.
5. Wait for the radio to enter DFU. It may restart before replying `OK`.
6. Run the DFU app, then tap `Settings` in the top-right corner
7. Enable `Packet receipt notifications`, and change `Number of Packets` to 10 for RAK, 8 for T114. 8 also works for RAK.
8. Select the firmware zip file you downloaded
9. Select the device you want to update. If the device you want to update is not on the list, try enabling `OTA` on the device again
10. If the device is not found, enable `Force Scanning` in the DFU app
11. Tap `Upload` to begin OTA update
12. If it fails, try toggling Bluetooth on your phone. If that doesn't work, try rebooting your phone. If you keep getting failures at the "Enabling Bootloader" step, try forgetting the nRF board in your iOS or Android device's Bluetooth settings and re-pair it through the DFU app.
13. Wait for the update to complete. It can take a few minutes.
14. It is strongly recommended that you install and use the OTAFIX bootloader at <https://github.com/oltaco/Adafruit_nRF52_Bootloader_OTAFIX>.
15. A companion must be running a build that exposes `start ota`; consult the
    current flasher release notes rather than relying on a version threshold in
    this FAQ.
16. Please see the MeshCore Blog for additional information on OTA firmware flashing:
    - <https://blog.meshcore.io/2026/04/06/otafix-bootloader>
    - <https://blog.meshcore.io/2026/04/02/nrf-ota-update>


#### 7.1.1 Q: Can I update Seeed Studio Wio Tracker L1 Pro using OTA?
**A:**  You can flash this safer bootloader to the Wio Tracker L1 Pro
<https://github.com/oltaco/Adafruit_nRF52_Bootloader_OTAFIX>

After this bootloader is flashed onto the device, you can trigger an over-the-air update using Bluetooth by holding the button next to the D-Pad and then clicking the reset button. Then follow the same OTA update instructions above. You can skip the `start ota` instruction and start the update using the DFU app.


### 7.2. Q: How to update ESP32-based devices over the air?
**A:** For ESP32-based devices (e.g. Heltec V3):

1. On <https://flasher.meshcore.io>, download the current **non-merged**
   application image for the exact ESP32 board and role (no `merged` in the
   filename).
2. From the MeshCore app, log in remotely to the repeater you want to update with admin privileges.
3. Go to the Command Line tab, type `start ota` and hit enter.
4. The reply gives the OTA upload URL, network to use, and HTTP login details.
5. If the ESP32 is not already joined to Wi-Fi, `start ota` starts the
   `MeshCore-OTA` hotspot at `192.168.4.1`. It uses the node's admin password for
   WPA2 when that password is 8–15 printable ASCII characters. Other accepted
   admin passwords leave the hotspot open; the HTTP login still applies. If
   the node is already joined, the command uses its router-assigned address.
6. From your phone or computer, join `MeshCore-OTA` when one was started. Use
   the node's admin password if the WiFi connection asks for a password.
7. Open the exact URL reported by `start ota`. Sign in with HTTP Basic username
   `admin` and the node's current admin password, then upload the non-merged
   application bin from the flasher. The URL normally uses port 80, or port
   8080 on Full Companion builds with browser OTA support.

`start ota` automatically stops WebConfig and reports the change. Stop the OTA
uploader before running `start webconfig` again. Temporary partition-migration
and recovery applications retain their documented access policy. See the
[WiFi guide](WiFi.md) for the shared admin-password policy.


### 7.3. Q: Is there a way to lower the chance of a failed OTA device firmware update (DFU)?
**A:** Yes, developer `che aporeps` has an enhanced OTA DFU bootloader for nRF52 based devices. With this bootloader, if it detects that the application firmware is invalid, it falls back to OTA DFU mode so you can attempt to flash again to recover. This bootloader has other changes to make the OTA DFU process more fault tolerant.

Refer to <https://github.com/oltaco/Adafruit_nRF52_Bootloader_OTAFIX> for the latest information.

Currently, the following boards are supported:

- Elecrow ThinkNode M1, M3, and M6
- Heltec Automation Mesh Node T114 / HT-nRF5262
- LilyGO T-Echo
- Minewsemi MX25LE01
- Nologo ProMicro NRF52840 (aka SuperMini NRF52840)
- RAK4631
- RAK WisMesh Tag
- Seeed Studio SenseCAP Card Tracker T1000-E
- Seeed Studio SenseCAP Solar Node P1
- Seeed Studio Wio Tracker L1
- Seeed Studio XIAO nRF52840 BLE
- Seeed Studio XIAO nRF52840 BLE SENSE

### 7.4. Q: Are the MeshCore logo and font available?
**A:** Yes, it is on the MeshCore GitHub repo here: <https://github.com/meshcore-dev/MeshCore/tree/main/logo>

### 7.5. Q: What is the format of a contact or channel QR code?
**A:**

Channel: `meshcore://channel/add?name=<name>&secret=<secret>`

Contact: `meshcore://contact/add?name=<name>&public_key=<secret>&type=<type>`

Where `&type` is:

- `chat = 1`
- `repeater = 2`
- `room = 3`
- `sensor = 4`

### 7.6. Q: How do I connect to the companion via Wi-Fi, e.g. using a Heltec V3?
**A:**
Flash an ESP32 companion Wi-Fi build. Its shared WebUI is enabled by default. If
it has no saved Wi-Fi configuration, join the hotspot shown on its display
(for example, `MC-36` on a Heltec V3). The hotspot uses the node's admin password
for WPA2 when it is 8–15 printable ASCII characters. Standard builds initially
use `password`. Other
accepted admin passwords leave the hotspot open and require an HTTP admin
login. Join it and browse to <http://192.168.4.1/>. Protected first-time setup
continues directly to the wizard, which configures WiFi, node identity, radio,
and the admin password. MQTT companion builds add an MQTT step and tab, while
non-MQTT companions remove those controls. After saving, the page and device
screen show the station IP assigned by your router.

If a saved network remains unreachable for two minutes, the setup AP starts as
a fallback. Sign in with the existing admin password before changing settings
on that recovery page. If the original network returns, the companion closes
the recovery portal and resumes normal LAN operation.

The setup AP always uses `192.168.4.1`; the companion's station IP is assigned by DHCP and can be different. A real `WIFI_SSID` and `WIFI_PWD` can still be supplied at compile time as initial defaults, but they are no longer required.

On the LAN, sign in to the WebUI at the companion's station IP with its saved
admin password. ESP32 WiFi Companions share that password between WebConfig,
protected setup WiFi, and runtime browser OTA; other Companion builds retain
their existing no-admin-password behavior. Change it with
`password <new-password>` on USB or another available administrative connection.
An ESP32 WiFi Companion's password is stored in NVS and survives a filesystem
erase; `get password` reports its availability without revealing it. If it
reports an unavailable management password, set a new one over USB to repair it.

The Companion protocol on TCP port `5000` retains its trusted-network policy;
the browser login does not protect that port. Use a trusted WiFi network. Router
WiFi passwords, MQTT credentials, and Bluetooth PINs remain separate. See the
[WiFi guide](WiFi.md) for password-change and reconnect behavior.

ESP32 repeater and room-server builds use the same page, but keep it off by
default. Run `set webui on` from the admin CLI, open the reported LAN URL, and
sign in with the admin password; `get webui` reports its current address. Their
MQTT observer variants expose the MQTT controls, while ordinary builds do not.
The two 4 MB
`LilyGo_TLora_V2_1_1_6_*_observer_mqtt` builds retain CLI-only configuration so
their flash can keep two app slots for LoRa OTA.

### 7.7. Q: I have a Station G2, or a Heltec V4, or an Ikoka Stick, or a radio with an EByte E22-900M30S or an EByte E22-900M33S module, what should their transmit power be set to?
**A:**
For companion radios, you can set these radios' transmit power in the smartphone app. For repeater and room server radios, you can set their transmit power using the command line command `set tx`. You can get their current value using command line command `get tx`

On SolarXiao 33S and Ikoka Nano/Stick E22-900M33S boards, this setting is the
SX1262 chip's drive into the external amplifier. The module can produce
approximately 33 dBm (2W) at its output with a much lower chip drive;
`get tx` does not measure that output.

SolarXiao 33S defaults to and enforces 8 dBm, following the
[board maker's instructions](https://github.com/wehooper4/Meshtastic-Hardware/blob/main/XaioSeries/SolarXaio/readme.md).
Ikoka Nano/Stick 33 dBm targets enforce the
[Ebyte module's 9 dBm ceiling](https://www.ebyte.com/product/2147.html).
All firmware roles apply their board limit and clamp higher saved settings
on startup. Earlier repeater and room-server releases, including 1.18.0.1,
set a 9 dBm default without enforcing that maximum. Do not increase chip
drive to troubleshoot weak output.

DIY boards can fit the same M33S modules under other names, including
[MTL-1](https://github.com/meshcore-dev/MeshCore/issues/2778),
[MTL-2](https://github.com/kt314-sh/MTL-2) and
[Ebytastic](https://github.com/Sobollion/Ebytastic). A generic ProMicro, XIAO,
Heltec or E22 firmware cannot infer that external amplifier from the radio
chip type. Such hardware needs a matching build with its chip-drive default
and maximum set before first startup; changing `set tx` afterwards does not
protect the initial startup. The named SolarXiao/Ikoka limits do not apply
automatically to these other targets.

The [Ikoka Handheld hardware](https://github.com/ndoo/ikoka-handheld-meshtastic-device#lora-module)
also accepts M33S modules. Select its dedicated `e22_33dbm` or `e22_400m33s`
profile, which defaults to and enforces 8 dBm. Its M30S image uses 20 dBm
drive and is unsuitable for an M33S-fitted Handheld. Dedicated M33S profiles
also cover ProMicro, XIAO, Generic E22 and Meshadventurer wiring; see
[amplified E22 module selection](e22_amplified_modules.md). Check the carrier
pinout before using these DIY profiles.

Ikoka Nano, Stick and Handheld 30 dBm targets also enforce their established
20 dBm chip-drive limit in every role. This is their amplifier distortion
limit, separate from the 33S module's 9 dBm safety ceiling.

[WARN] **WARNING: Set these values at your own risk. Incorrect power settings can permanently damage your radio hardware.**

| Device / Model                                                                     | Region / Description                | In-App Setting (dBm) | Target Radio Output    | Notes                                                                                                                                          |
|:-----------------------------------------------------------------------------------|:------------------------------------|:---------------------|:-----------------------|:-----------------------------------------------------------------------------------------------------------------------------------------------|
| **Station G2** <br> [Reference](https://wiki.bqvoy.com/en/meshtastic/station-g2) | US915 Max Output                    | 19 dBm               | 36.5 dBm (4.46W)       |                                                                                                                                                |
|                                                                                    | US915 Max at 1dB compression point  | 16 dBm               | 35 dBm (3.16W)         | 1dB compression point                                                                                                                          |
|                                                                                    | EU868  Max at 1dB compression point | 15 dBm               | 34.5 dBm (2.82W)       | 1dB compression point                                                                                                                          |
|                                                                                    | US915 1W Output                     | 10 dBm               | 1W                     | Refer to your local government's requirements                                                                                                  | 
|                                                                                    | EU868 1W Output                     | 9 dBm                | 1W                     | Refer to your local government's requirements                                                                                                  |
| **Ikoka Nano / Stick / Handheld E22-900M30S**                                      | 1W Model                            | 20 dBm               | ~1W                    | Firmware caps chip drive at 20 dBm to avoid PA distortion. |
| **Ikoka Stick E22-900M33S**                                                        | 2W Model                            | 9 dBm                | 2W                     | **DO NOT EXCEED** (Risk of burn out) [data sheet](https://www.cdebyte.com/pdf-down.aspx?id=4216) Refer to your local government's requirements |
| **SolarXiao E22-900M33S** | 2W Model | 8 dBm | ~2W | Board maker specifies 8 dBm or lower; firmware enforces this limit. |
| **Heltec V4**                                                                      | Standard Output                     | 10 dBm               | 22 dBm (~0.15W)        |                                                                                                                                                |
|                                                                                    | High Output                         | 22 dBm               | 28 dBm (~0.5W to 0.6W) |                                                                                                                                                |

---

### 7.8. Q: How do I use Ethernet with a RAK4631?
 **A:**
MeshCore supports Ethernet on RAK4631 boards using the [RAK13800](https://docs.rakwireless.com/product-categories/wisblock/rak13800/datasheet/) WisBlock Ethernet module (based on the W5100S chip).

**Hardware required:**

- RAK4631 WisBlock Core
- RAK19007 or RAK19018 WisBlock Base Board (with an available IO slot)
- RAK13800 WisBlock Ethernet module
- Ethernet cable connected to a network with a DHCP server

**Firmware:**
Flash one of the Ethernet-enabled firmware variants. RAK4631 Companion builds
use USB or BLE instead of Ethernet.

- `RAK_4631_repeater_ethernet` - Repeater with Ethernet CLI access
- `RAK_4631_room_server_ethernet` - Room server with Ethernet CLI access

**Connecting:**

- The device obtains an IP address via DHCP automatically on boot.
- For repeaters and room servers, connect to the device on TCP port 23 using any TCP client (e.g. `nc <ip> 23` or PuTTY in raw mode). This gives you the same CLI available over serial/USB.
- Use the `eth.status` CLI command to check connection status and see the assigned IP address.

---
