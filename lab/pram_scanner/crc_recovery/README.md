# LR2021 LoRa CRC candidate search

This standalone Patch RAM image is for the Meshnology W12 with LR2021 ROM 1.24 (version bytes `01 18`). It contains an on-chip single-nibble search for payloads when the transmitted LoRa CRC is known. The image uses 624 of the 4,096 PRAM bytes. It has no receive-event hook. The tested [prebuilt image](crc-probe.bin) has SHA-256 `e0e02103064148c801b4e95f4e45b5d5994c8703a261a61789a40bc1a362c345`.

Build with an ARC GNU toolchain that supports the little-endian ARC EM4 with the reduced register file.

```sh
bash lab/pram_scanner/crc_recovery/build.sh /tmp/w12-crc-probe
python3 lab/pram_scanner/crc_recovery/test_lora_nibble.py
```

Load the image from standby RC using the LR2021 LDO regulator. Upload the little-endian words via `WriteRegMem32` at `0x801000`, then activate with `0x012D`. The image uses the ROM jump table in place of the vendor PRAM hooks. A radio reset restores normal initialization. Confirm the upload by reading `0x800FF8` and `0x800FFC` for `0x600DB002` and `3`.

| ActivatePram subcommand | Request after the index | Response |
| --- | --- | --- |
| `1` | CRC as two big-endian bytes, followed by the damaged LoRa payload | Four big-endian bytes. Zero means no candidate, `0xFFFFFFFF` means ambiguous, and otherwise the low byte is the XOR mask and the remaining bits are the payload byte offset. |
| `2` | Empty | One byte. `0x1F` means all five built-in checks passed, including three known corruptions in a 124-byte frame. |

The exact 624-byte image returned `0x1F` on the W12. Its SPI candidate-search entry returned `0x000043B0` for byte 67 changed by `0xB0` in a 124-byte payload. It remained responsive through 20 weak bench packets with 20 successful marker reads; 20 packets reported CRC errors. The host test checked 19,140 damaged payloads against a brute-force CRC reference.

The search uses the CRC difference to find a candidate in time proportional to packet length. It leaves the FIFO untouched. Validate a candidate with the MeshCore advert signature before accepting it. A CRC match alone can also occur on a payload with several corrupt nibbles.

The CRC input must be the checksum transmitted with that same packet. Native LR2021 receive supplies a CRC verdict and the payload but has not yielded the transmitted checksum in the tested SPI FIFO or status words. Therefore this image does not automatically repair failed packets. Use it for on-chip algorithm tests and for received packets whose checksum is available from another source.

The W12 native-RX receive-event hook was left out after it stalled the radio. A 20-packet unarmed control completed without SPI errors, but hooked callbacks timed out even with a direct jump to the ROM RX handler. Ordinary RX also overwrote the tested `0x807800` and `0x807D00` scratch words. Do not install a receive hook or accept CRC-matching candidates without advert signature verification based on this experiment.

A follow-up one-shot hook installed by an on-chip PRAM command used `0x807E00` for state, avoiding the scratch words that RX overwrote. The command returned SPI failure `-707` before a packet test could run, while ordinary register reads still worked. This did not establish a usable receive hook or reveal the transmitted CRC.

[LR2021 Patch RAM interface and memory map](https://github.com/beala/lr2021-re/blob/main/docs/pram-patch.md)
