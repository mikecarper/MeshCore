#!/usr/bin/env bash
set -euo pipefail

cd "$(dirname "$0")"
output="$(realpath -m "${1:-build}")"
prefix="${ARC_TOOL_PREFIX:-arc-linux-gnu-}"
compiler="${ARC_CC:-${prefix}gcc}"
mkdir -p "$output"

"$compiler" -mcpu=em4_dmips -mrf16 -mno-sdata -Os -ffreestanding \
  -fno-builtin -fno-pic -S lora-nibble.c -o "$output/lora-nibble.S"
"${prefix}as" -mcpu=em4_dmips -EL crc-probe.S -o "$output/crc-probe.o"
"${prefix}as" -mcpu=em4_dmips -EL "$output/lora-nibble.S" -o "$output/lora-nibble.o"
"${prefix}ld" -EL -T ../pram.ld "$output/crc-probe.o" "$output/lora-nibble.o" -o "$output/crc-probe.elf"
"${prefix}objcopy" -O binary "$output/crc-probe.elf" "$output/crc-probe.bin"
bytes="$(wc -c < "$output/crc-probe.bin")"
if (( bytes > 4096 || bytes % 4 != 0 )); then
  printf 'Invalid PRAM image size %s\n' "$bytes" >&2
  exit 1
fi
"${prefix}size" "$output/crc-probe.elf"
"${prefix}nm" "$output/crc-probe.elf" | awk '$NF == "lora_nibble_command" {print "CRC command at 0x"$1}'
