<!-- meshcore-hosted-doc-link:start -->
<p class="meshcore-hosted-doc-link"><a href="https://mikecarper.github.io/MeshCore/test-results/sd06_migration_2026-12-31/">View this page on MeshCore Docs</a>.</p>
<!-- meshcore-hosted-doc-link:end -->

# RAK4631 SD06 migration and storage test, 2026-12-31

Development builds from MeshCore `6ee13b2d` with local SD06 changes.
The hardware test used a RAK4631 over USB with S140 6.1.1, the
`wiscore_rak4631_auto` profile and the full sensor application.
No power was cut during bootloader erase or copy. No over-the-air
delta was sent. The [update guide](../nrf52_embedded_bootloader.md)
describes the operator commands.

## Upgrade and retry lock

The original application and S140 were backed up before installing
the official OTAFIX 2.4.22 bootloader. The loader reported CRC
`C60358C9`. The first migration test exposed a missing S140 dispatch
flag on older loaders. The revised app recognized the exact reviewed
loader and verified the S140 image.

With application base hash `B5F33FE8C610A1CF`, the installer identified
the 2.4.25 candidate as `A70715E3AC354425`. After `ota bootloader update`
armed the migration, the receiver rejected both `ota resident pack on`
and `ota resident remove`. An intentional reboot during the reply delay
left 2.4.22 installed. The automatic retry lock remained set beyond
the 70-second startup delay. A manual retry upgraded to 2.4.25, CRC
`ABE5E2CB`, and the receiver reported `resident=s140 loan=off`.

The first arm wrote the retry lock to the filesystem. The following
audit values were identical immediately before the manual retry and
after the successful upgrade.

| Region | Audit hash prefix |
| --- | --- |
| Application | `7A5239CE642B0A84` |
| Bootloader settings | `26A65B09CE98BE17` |
| Filesystem | `43B865C9D8523ED6` |
| S140 | `0972167BB84FD824` |

## Reversible compression

The first pack request acknowledged a reboot but left S140 in place.
On this board the loader only requests application-side compression
when it sees the standalone removal marker. The revised application
prepares and verifies the upper recovery copy at shutdown. OTAFIX
checks that copy independently before granting the loan.

The packing retest used application base hash `D97F31E5ED9C2455` on
the upgraded loader. An initial serial DFU boot refused changes until
a normal reboot. After packing, the reported loan provided 49,152 bytes
of flash and 20,480 bytes of RAM. Both the manual update and explicit
hash-confirmed install commands refused to proceed. The disposable
installer had been reclaimed. Full removal was rejected.

After `ota resident pack off`, the application, bootloader settings,
filesystem and S140 audit prefixes again matched their pre-pack values
of `DCC8EBD32198EA1E`, `5A0C95D97C9CC908`, `43B865C9D8523ED6` and
`0972167BB84FD824`, respectively.

## Whole delta capacity before defragmentation support

For this 706,360-byte application, the next erase page starts at
`0xD3000`. The staging ceiling is `0xED000`. The same-size delta
planner reserves two 4 KiB work pages and can reuse them during
transfer. The 16,384 bytes of reported spill include those two work
pages and two entirely free settings pages. LittleFS can combine
noncontiguous free pages. A single allocated 128-byte block keeps a
4 KiB page out of the pool. The first settings page is always protected.

| Source | Unpacked | Packed |
| --- | ---: | ---: |
| Flash above the rewrite workspace | 96 KiB | 96 KiB |
| Retained RAM | 64 KiB | 64 KiB |
| Reused work pages | 8 KiB | 8 KiB |
| Free settings pages | 8 KiB | 8 KiB |
| Reclaimed flash and low RAM | 0 KiB | 68 KiB |
| Reported estimate | 176 KiB | 244 KiB |

The host planner accepted 180,224 bytes unpacked and 249,856 bytes
packed and rejected one byte more in each case. With six free settings
pages the calculated unpacked ceiling was 192 KiB. The physical test
had two free pages. The firmware leaves live settings in place.
A different target size or filesystem allocation can change the result.

## Build coverage and return to service

Both sensor profiles passed build qualification. The ordinary and
combined ZIP and UF2 pairs were checked against the matching signed
2.4.25 packages. The RAK4631 direct installer and the installer built
from the ordinary application contained identical firmware bytes.

| Receiver | Full permanent bytes | Reduced permanent bytes | Coverage |
| --- | ---: | ---: | --- |
| RAK4631 | 706360 | 700728 | Full on hardware, both built |
| T-Echo Lite | 685112 | 679224 | Build and package checks |
| PCA10056 | 637752 | 631864 | Build and package checks |

After restoration, the full USB `CURRENT.UF2` readback matched the
pre-test backup byte for byte. The repeater's identity, radio profile,
RX power saving, repeat setting, FHSS setting, preamble and advert
interval matched the baseline. The official 2.4.25 loader remained
installed. The original loader also reported 2.4.25 with a different
CRC of `2076C57C`.

## Settings defragmentation on the RAK4631

The follow-up test used a full SD06 application-only USB install on the
same RAK4631 running OTAFIX 2.4.25. Its 710,200-byte application ended
in the next 4 KiB page compared with the migration test. The base hash
was `93ADA064954CEC08`. S140 stayed unpacked throughout.

| Operation | Spill | Estimated whole delta | Filesystem hash prefix |
| --- | ---: | ---: | --- |
| Before preview | 16 KiB | 172 KiB | `43B865C9D8523ED6` |
| After both previews | 16 KiB | 172 KiB | `43B865C9D8523ED6` |
| After apply | 28 KiB | 184 KiB | `DD5A09021AC8D081` |
| After reboot | 28 KiB | 184 KiB | `DD5A09021AC8D081` |

`ota defrag` and `ota defrag preview` both returned
`defrag spill=16384 after=28672`. A fresh preview immediately before
`ota defrag apply 28672` agreed. The USB command took 0.742 seconds
including the reply. The receiver reclaimed three 4 KiB pages and
subsequently returned `defrag spill=28672 after=28672`. The host staging
planner accepted 188,416 bytes and rejected 188,417 for the same-size
update. A different target or workspace can change that result.

Application, bootloader settings and S140 audit prefixes remained
`384778727D0D3C40`, `2161FFF9B2C394B4` and `0972167BB84FD824`.
The public key, repeater role, primary radio, TX power, repeat and FHSS
settings, RX power saving, preamble and advert interval matched the
baseline after reboot. The original QSPI application was then restored.
Its base hash `F6C04B8FAC87AE71`, public key, OTAFIX 2.4.25 version and
recorded settings matched the pre-test values.

Both profiles qualified with and without the 2.4.25 installer. The table
shows permanent application sizes in bytes, excluding the installer.

| Receiver | Full | Reduced |
| --- | ---: | ---: |
| RAK4631 | 710200 | 704824 |
| T-Echo Lite | 689208 | 683320 |
| PCA10056 | 641592 | 635960 |

The host LittleFS test verified the file tree after simulated interruptions
at six offsets in each of four page writes. It also covered a partially
erased first page, an invalid recovery copy, a USB lock, insufficient space
and normal writes after compaction. Physical power cuts were not tested.
Chromium used a simulated serial radio and a signed delta. An acknowledged
apply followed by an unchanged capacity stopped the updater before transfer.
No firmware delta was transmitted over RF during this test.

## Internal receivers and standalone recovery builds

The next round of tests covered 22 application images using the internal
hybrid linker. Each included the defrag command and the boot recovery
marker. The portable UF2 and application ZIP contained identical
application bytes. Sizes include the OTA layout and EndF trailer.

| Application | Full bytes | Reduced bytes |
| --- | ---: | ---: |
| GAT562 Tracker Pro repeater | 689976 | 655416 |
| Heltec T096 repeater | 697912 | 684088 |
| Heltec T096 room server | 633656 | 597560 |
| Heltec T114 repeater | 696888 | 684088 |
| RAK3401 repeater | 706104 | 668472 |
| RAK3401 sensor | 629136 | 559364 |
| RAK4631 repeater | 710356 | 708152 |
| RAK4631 unified repeater | 710312 | 708152 |
| RAK4631 SD06 migration repeater | 707384 | 701496 |
| RAK4631 room server | 710712 | 674872 |
| RAK4631 Ethernet room server | 710456 | 674872 |

The Tracker Pro full-sensor release image had 22,728 bytes left under
the 712,704-byte in-place limit. A direct PlatformIO build of
`GAT562_Mesh_Tracker_Pro_repeater` also passed with the hybrid linker
and the old LoRa OTA disable flags removed. The direct and release
builds have separate OTA target IDs.

The following separate builds used the [standalone SD06 profile](../nrf52_embedded_bootloader.md#internal-repeaters-with-all-three-storage-options).
Check the target and the application hardware tag together. Several radio
variants use the same loader. Each firmware ZIP matched the application
HEX and UF2. Each return archive matched the board-specific target and
S140 image hash in the official OTAFIX 2.4.25 loader. The RAM margin is
the build-time internal RAM estimate minus the required heap, in bytes.

| Repeater | OTAFIX profile | Target | S140 | App bytes | RAM margin, bytes |
| --- | --- | --- | --- | ---: | ---: |
| GAT562_30S_Mesh_Kit | gat562 | 0x5a056220 | 6.1.1 | 649496 | 7468 |
| GAT562_Mesh_EVB_Pro | gat562 | 0x5a056220 | 6.1.1 | 672636 | 11064 |
| GAT562_Mesh_Tracker_Pro | gat562 | 0x5a056220 | 6.1.1 | 688200 | 6500 |
| Heltec_t096 | heltec_t096 | 0x5a009620 | 6.1.1 | 681476 | 1863 |
| Heltec_t1 | heltec_t1 | 0x5a000120 | 6.1.1 | 667392 | 3011 |
| Heltec_t114 | heltec_t114 | 0x5a011420 | 6.1.1 | 682436 | 792 |
| Heltec_t114_without_display | heltec_t114 | 0x5a011420 | 6.1.1 | 682452 | 792 |
| Heltec_tower_v2 | heltec_mesh_tower_v2_sdcard | 0x5a000220 | 6.1.1 | 644620 | 12596 |
| KeepteenLT1 | keepteen_lt1 | 0x5a100220 | 6.1.1 | 655176 | 8672 |
| LilyGo_T-Echo-Lite | lilygo_techo_lite | 0x5a100420 | 6.1.1 | 670824 | 6436 |
| MeshTracker_X1 | meshtracker_x1 | 0x5a100520 | 7.3.0 | 666216 | 9404 |
| Mesh_pocket | heltec_mesh_pocket | 0x5a100120 | 6.1.1 | 649892 | 8080 |
| Minewsemi_me25ls01 | minewsemi_mx25le01 | 0x5a100620 | 7.3.0 | 627916 | 14084 |
| PCA10056 | pca10056 | 0x5a100720 | 6.1.1 | 623980 | 14260 |
| ProMicro | promicro_nrf52840 | 0x5a100820 | 6.1.1 | 682108 | 7824 |
| ProMicro_400m33s | promicro_nrf52840 | 0x5a100820 | 6.1.1 | 671800 | 7920 |
| ProMicro_m33s | promicro_nrf52840 | 0x5a100820 | 6.1.1 | 682176 | 7824 |
| R1Neo | wiscore_rak4631_auto | 0x5a463120 | 6.1.1 | 674732 | 12132 |
| RAK_3401 | wiscore_rak3401_auto | 0x5a340120 | 6.1.1 | 679320 | 2896 |
| RAK_4631 | wiscore_rak4631_auto | 0x5a463120 | 6.1.1 | 690952 | 6988 |
| RAK_WisMesh_Tag | wismesh_tag | 0x5a101820 | 6.1.1 | 669516 | 12188 |
| ThinkNode_M3 | thinknode_m3 | 0x5a101320 | 6.1.1 | 631196 | 13272 |
| t1000e | t1000_e | 0x5a100020 | 7.3.0 | 638044 | 8828 |

The 23 standalone builds cover 17 OTAFIX profiles and six hardware
variants. Separately, host simulations tested all 23 OTAFIX 2.4.25
profiles with synthetic applications. Each applied both signed and
unsigned codec 3 deltas while S140 was absent and verified the application
and direct restart. The standalone builds have not been tested on their
physical boards. Full S140 removal and restore were not tested on hardware.
