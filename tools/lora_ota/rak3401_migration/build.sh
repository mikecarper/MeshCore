#!/usr/bin/env bash
set -euo pipefail
out=${1:?output directory required}
mkdir -p "$out"
out=$(realpath "$out")
cd "$(dirname "$0")"
packages=${PLATFORMIO_PACKAGES_DIR:-$HOME/.platformio/packages}
sha=../otafix_wasm/otafix-2.4.3/src
arm-none-eabi-gcc -std=c11 -mcpu=cortex-m4 -mthumb -Os -Wall -Wextra -Werror -ffunction-sections -fdata-sections \
  -I"$packages/framework-cmsis/CMSIS/Core/Include" \
  -I"$packages/framework-arduinoadafruitnrf52/cores/nRF5/nordic/nrfx/mdk" -I"$sha" \
  -Treceiver.ld -nostartfiles -Wl,--gc-sections -Wl,--build-id=none --specs=nano.specs \
  receiver.c "$sha/sha256.c" -o "$out/receiver.elf"
arm-none-eabi-size "$out/receiver.elf"
arm-none-eabi-objcopy -O binary "$out/receiver.elf" "$out/receiver.bin"
# The static docs serve this small, hash-pinned receiver as ASCII.
base64 -w 76 "$out/receiver.bin" > "$out/rak3401-migration-v1.b64"
sha256sum "$out/receiver.bin"
