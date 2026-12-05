#!/usr/bin/env bash
# Build the browser rules engine from the same source as the Room Server.
set -euo pipefail
cd "$(dirname "$0")/../.."
"${CXX:-clang++}" --target=wasm32 -std=c++17 -Oz -ffreestanding -nostdlib -fno-exceptions \
  -fno-rtti -fno-threadsafe-statics -Isrc tools/browser_games/holdem_wasm.cpp \
  -Wl,--no-entry,--strip-all,--allow-undefined,--export=start,--export=turn,--export=move,--export=snapshot \
  -o docs/_assets/browser-games/holdem.wasm
chmod 644 docs/_assets/browser-games/holdem.wasm
