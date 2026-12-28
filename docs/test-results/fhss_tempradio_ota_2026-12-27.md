<!-- meshcore-hosted-doc-link:start -->
<p class="meshcore-hosted-doc-link"><a href="https://mikecarper.github.io/MeshCore/test-results/fhss_tempradio_ota_2026-12-27/">View this page on MeshCore Docs</a>.</p>
<!-- meshcore-hosted-doc-link:end -->

# TempRadio and LoRa OTA on four nRF52840 boards

Mercerwood bench, December 27, 2026 (Pacific time). A GAT562 served
signed in-place deltas over LoRa. Each receiver verified its test signer,
installed the update and rebooted with the expected `ota self` hash.

The bench used OTAFIX `88960d5` with test version `2.4.23-preview.9`
and MeshCore `5803ee4ef` with the TempRadio changes for the hopping
tests. USB provided the initial images, serial commands and logs.

## Signed 12 KiB updates

| Receiver | Staging | Initial hash | Installed hash |
| --- | --- | --- | --- |
| Seeed X1 | QSPI LittleFS | `aed836d544f96d71` | `67979f64a8c21af9` |
| Seeed T1000-E | QSPI LittleFS | `9fea70d0b22cb65e` | `117c9d35cada02ab` |
| RAK3401 | Packed S140, internal flash and RAM | `1d48204145bc5880` | `1ee1b883e78c9958` |
| Heltec T096 | Packed S140, internal flash and RAM | `ed39ce5811cb2f29` | `5f4f2c7225fef32b` |

The short deltas changed a test identifier in bootable repeater images.
The X1 used 909.5 MHz, SF5 and a 32-symbol preamble. The T1000-E timed
out twice requesting the manifest at those settings. It passed at
911.5 MHz, SF7, 96 symbols and +5 dBm on both ends. The RAK3401 and
T096 also passed at those settings. All used 500 kHz bandwidth and CR 4/5.

## RAK3401 capacity test

With a 696 KiB application, `ota self` reported 176 KiB of staging before
packing and 244 KiB after `ota resident pack on`. The packed profile
provided 48 KiB of extra flash and 20 KiB of extra retained RAM.

The next signed delta carried the TempRadio cancellation fix. Its
228 KiB container exceeded the normal budget by 52 KiB. The receiver
downloaded 227 blocks in 233 seconds on 911.5 MHz at SF5, BW500, CR 4/5
and a 64-symbol preamble. After installation the hash changed from
`1ee1b883e78c9958` to `0b6127d958fdd820`. The radio reported
`resident=s140 loan=off` and the staging estimate returned to 176 KiB.

## Switching between hopping and a single channel

The radios started with a 50-channel plan spanning 902–928 MHz.

- On RAK3401 and T096, TempRadio paused `auto` at 911.5 MHz. Retuning to
  909.5 MHz kept FHSS paused. `normalradio` restored the saved plan and
  restarted hopping. During a separate fixed-channel OTA transfer each
  board reported `paused tempradio radio2=off`. Both booted back into
  `auto` with TempRadio off and `resident=s140 loan=off`.
- On X1, a one-minute TempRadio paused `follow` on 911.5 MHz. After the
  timer expired, `get fhss` showed the saved plan in `follow search`
  with an active slot and `get tempradio` returned `off`.
- On the updated RAK3401, `normalradio` also worked during the two-second
  delay before the initial retune. In a separate test, `set fhss off`
  kept TempRadio on 911.5 MHz and prevented hopping from resuming when
  `normalradio` restored the saved channel.

The tests cover signed deltas. Full images, interrupted power and
external A/B rollback were outside this run.
