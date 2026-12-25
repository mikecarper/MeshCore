#!/usr/bin/env bash
# Offline. Arguments are a folder containing the four unzipped app binaries
# and an existing OTAFIX checkout containing the original 2.4 tag.
set -euo pipefail
export RAK3401_IMAGES
RAK3401_IMAGES=$(realpath "${1:?release image directory required}")
loader=$(realpath "${2:?OTAFIX checkout required}")
cd "$(dirname "$0")/../../.."
work=$(mktemp -d)
trap 'rm -r -- "$work"' EXIT
git -C "$loader" archive d73de8372e89b8ef352747c8bc7a1aaeab80fbfe \
  test/apply_sim.c src/{ota_bl_info.h,ota_delta.c,ota_delta.h,ota_layout.h,sha256.c,sha256.h,detools} | tar -x -C "$work"
cc -std=c11 -O2 -DOTA_DELTA_HOST_TEST -I"$work/test" -I"$work/src" -I"$work/src/detools" \
  tools/lora_ota/rak3401_migration/chain.c "$work/src/detools/detools.c" "$work/src/sha256.c" -o "$work/apply"
RAK3401_APPLY="$work/apply" node --test test/test_browser_lora_ota_rak_legacy.js
