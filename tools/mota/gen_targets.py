#!/usr/bin/env python3
"""Generate src/helpers/ota/OtaTargets.h - the target_id -> env-name table for OTA-capable builds.

Most target IDs are sha2-256:4(pio_env_name). SD06 receivers have fixed board IDs. This
table lets a node (and motatool) print the human-readable env name for a target seen over the air, WITHOUT
ever transmitting the string. The set is the union of PlatformIO environments whose resolved build flags
enable LoRa OTA and qualified release-only aliases composed by build.sh. Keeping those aliases in the
table prevents a valid release target from being displayed as unknown merely because it is not a literal
``[env:...]`` section.

Run:  ./meshcore/bin/python tools/mota/gen_targets.py            # resolves via `pio project config`
      ./meshcore/bin/python tools/mota/gen_targets.py cfg.json   # or reuse a cached config dump (faster)
"""
from __future__ import annotations

import hashlib
import json
import os
import re
from collections import Counter
from itertools import groupby
import subprocess
import sys
from functools import lru_cache
from pathlib import Path

import motalib as ml
import sd06

ROOT = Path(__file__).resolve().parents[2]
OUT = ROOT / "src" / "helpers" / "ota" / "OtaTargets.h"
INTERNAL_BOOTLOADER_TARGETS = ROOT / "tools" / "mota" / "nrf52_internal_bootloader_targets.txt"
# Keep naming packets and packages produced by earlier published builds.
RETIRED_TARGETS = {"RAK_4631_companion_radio_ethernet"}
NAME_DECODE_CHUNK_SIZE = 512
RAK_FULL_NAME_DECODE_CHUNK_SIZE = 4096


def resolved_config():
    if len(sys.argv) > 1 and os.path.isfile(sys.argv[1]):
        return json.load(open(sys.argv[1]))
    pio = os.environ.get("PIO", "pio")
    out = subprocess.run([pio, "project", "config", "--json-output"],
                         cwd=ROOT, capture_output=True, text=True, check=True).stdout
    return json.loads(out)


def ota_envs(cfg):
    envs = []
    for section, opts in cfg:
        if not section.startswith("env:"):
            continue
        for k, v in opts:
            if k == "build_flags":
                flags = " ".join(v) if isinstance(v, list) else str(v)
                if "ENABLE_OTA" in flags and "DISABLE_LORA_OTA" not in flags:
                    envs.append(section[4:])
                break
    return sorted(set(envs))


def release_aliases():
    """Return qualified build.sh aliases that carry their own OTA target ID."""
    aliases = {
        line.strip()
        for line in INTERNAL_BOOTLOADER_TARGETS.read_text(encoding="utf-8").splitlines()
        if line.strip() and not line.lstrip().startswith("#")
    }
    return sorted(aliases.union(sd06.TOWER_ROLES))


def target_rows(envs):
    rows = [(ml.target_id_for_env(e), e) for e in sorted(set(envs))]
    seen = {}
    for tid, e in rows:
        if tid in seen and seen[tid] != e:
            raise RuntimeError(
                f"target_id collision 0x{tid:08x}: {seen[tid]!r} vs {e!r}"
            )
        seen[tid] = e
    rows.sort(key=lambda r: r[1].lower())     # by env name (readable, deterministic)
    return rows


def compressed_name_chunks(rows, max_chunk_size=NAME_DECODE_CHUNK_SIZE):
    """Front-code all names into bounded, independent Zopfli-1000 streams.

    No OTA wire format or target ID changes. Each record is a one-byte common
    prefix length followed by a NUL-terminated UTF-8 suffix. Chunk boundaries
    reset the prefix, so lookup needs at most one small tinf output buffer.
    """
    return _compressed_name_chunks(tuple(rows), max_chunk_size)


@lru_cache(maxsize=8)
def _compressed_name_chunks(rows, max_chunk_size):
    sys.path.insert(0, str(ROOT / "scripts"))
    from zopfli_compress import MAXIMUM_ITERATIONS, raw_deflate_compress

    if not rows or max_chunk_size < 2 or max_chunk_size > 65535:
        raise ValueError("OTA target-name chunk size or inventory is invalid")
    raw_chunks = []
    firsts = [0]
    current = bytearray()
    previous = b""
    for index, (_, name) in enumerate(rows):
        encoded = name.encode("utf-8")
        if b"\0" in encoded or len(encoded) > 255:
            raise ValueError(f"OTA target name is not encodable: {name!r}")
        prefix = 0
        while (prefix < min(len(previous), len(encoded)) and
               previous[prefix] == encoded[prefix]):
            prefix += 1
        record = bytes([prefix]) + encoded[prefix:] + b"\0"
        if len(current) + len(record) > max_chunk_size:
            raw_chunks.append(bytes(current))
            firsts.append(index)
            current.clear()
            prefix = 0
            record = b"\0" + encoded + b"\0"
        if len(record) > max_chunk_size:
            raise ValueError(f"OTA target name exceeds the decode chunk: {name!r}")
        current.extend(record)
        previous = encoded
    raw_chunks.append(bytes(current))
    firsts.append(len(rows))
    data = bytearray()
    offsets = [0]
    for raw in raw_chunks:
        data.extend(raw_deflate_compress(raw, numiterations=MAXIMUM_ITERATIONS))
        offsets.append(len(data))
    if len(data) > 65535 or len(rows) > 65535:
        raise ValueError("OTA target-name data exceeds uint16_t restart offsets")
    return bytes(data), tuple(offsets), tuple(len(raw) for raw in raw_chunks), tuple(firsts)


def grouped_name_chunks(rows, max_chunk_size=RAK_FULL_NAME_DECODE_CHUNK_SIZE):
    """Share complete role suffixes and contiguous board prefixes, retaining order.

    Each independent chunk contains its own bounded suffix dictionary followed
    by board groups. One record reconstructs a board base, then lists every role
    index for that contiguous run. IDs/names remain byte-for-byte unchanged.
    """
    return _grouped_name_chunks(tuple(rows), max_chunk_size)


@lru_cache(maxsize=8)
def _grouped_name_chunks(rows, max_chunk_size):
    sys.path.insert(0, str(ROOT / "scripts"))
    from zopfli_compress import MAXIMUM_ITERATIONS, raw_deflate_compress

    if not rows or max_chunk_size < 1024 or max_chunk_size > 65535:
        raise ValueError("OTA grouped-name chunk size or inventory is invalid")
    parts = []
    for _, name in rows:
        encoded = name.encode("utf-8")
        if b"\0" in encoded or len(encoded) > 255:
            raise ValueError(f"OTA target name is not encodable: {name!r}")
        role = re.search(r"_(?:companion(?:_radio)?|comp_radio|repeater|repeatr|room_server|room_svr|sensor|kiss_modem|terminal_chat|term_chat|partition_expander)(?:_|$)", name, re.I)
        parts.append((name[:role.start()], name[role.start():]) if role else (name, ""))
    frequency = Counter(suffix for _, suffix in parts if suffix)
    suffixes = sorted(frequency)
    # Leave at least half the same scratch buffer for records. Rare/future
    # suffixes can stay in the board base without losing or renaming a target.
    while len(suffixes) > 254 or 1 + sum(len(s.encode("utf-8")) + 1 for s in suffixes) > max_chunk_size // 2:
        suffixes.remove(min(suffixes, key=lambda suffix: (frequency[suffix], -len(suffix), suffix)))
    suffixes.insert(0, "")
    indices = {suffix: index for index, suffix in enumerate(suffixes)}
    dictionary = b"".join(suffix.encode("utf-8") + b"\0" for suffix in suffixes)
    header = bytes([len(suffixes)]) + len(dictionary).to_bytes(2, "little") + dictionary
    chosen = [(base, suffix) if suffix in indices else (name, "")
              for (_, name), (base, suffix) in zip(rows, parts)]
    records = []
    for base, run in groupby(chosen, key=lambda part: part[0]):
        roles = [indices[suffix] for _, suffix in run]
        for start in range(0, len(roles), 255):
            records.append((base.encode("utf-8"), bytes(roles[start:start + 255])))
    raw_chunks, firsts, row = [], [0], 0
    current, previous = bytearray(header), b""
    for base, roles in records:
        prefix = 0
        while prefix < min(len(previous), len(base)) and previous[prefix] == base[prefix]:
            prefix += 1
        record = bytes([prefix]) + base[prefix:] + b"\0" + bytes([len(roles)]) + roles
        if len(current) + len(record) > max_chunk_size:
            raw_chunks.append(bytes(current)); firsts.append(row)
            current, previous = bytearray(header), b""
            record = b"\0" + base + b"\0" + bytes([len(roles)]) + roles
        if len(header) + len(record) > max_chunk_size:
            raise ValueError("OTA board-name group exceeds its bounded chunk")
        current.extend(record); previous = base; row += len(roles)
    raw_chunks.append(bytes(current)); firsts.append(len(rows))
    data, offsets = bytearray(), [0]
    for raw in raw_chunks:
        data.extend(raw_deflate_compress(raw, numiterations=MAXIMUM_ITERATIONS)); offsets.append(len(data))
    if len(data) > 65535 or len(rows) > 65535:
        raise ValueError("OTA grouped-name data exceeds uint16_t restart offsets")
    return bytes(data), tuple(offsets), tuple(map(len, raw_chunks)), tuple(firsts)


def generate_header(rows):
    capacity = max((len(name.encode("utf-8")) + 1 for _, name in rows), default=1)
    # The compact index stores only the low byte of each wire ID. For the
    # few fixed IDs, bind the decoded name hash to its exact catalog row.
    fixed_ids = []
    for row, (target, name) in enumerate(rows):
        name_id = int.from_bytes(hashlib.sha256(name.encode("utf-8")).digest()[:4], "little")
        if target != name_id:
            fixed_ids.append(f"        if (row == {row} && id == 0x{name_id:08x}u) id = 0x{target:08x}u;")

    def chunk_tables(chunk_size, grouped=False):
        codec = grouped_name_chunks if grouped else compressed_name_chunks
        data, offsets, raw_lengths, firsts = codec(rows, chunk_size)
        lines = [f"  enum {{ DECODE_CHUNK_BYTES = {chunk_size} }};"]
        for name, values in (("OFFSETS", offsets), ("RAW_LENGTHS", raw_lengths), ("FIRSTS", firsts)):
            lines += [f"  static const uint16_t {name}[] = {{"]
            lines += ["    " + ", ".join(str(value) for value in values[i:i + 12]) + ","
                      for i in range(0, len(values), 12)]
            lines += ["  };"]
        lines += [f"  // {len(data)} encoded bytes; {len(raw_lengths)} independent chunks, at most {chunk_size} decoded bytes.",
                  "  static const uint8_t NAMES[] = {"]
        lines += ["    " + ", ".join(f"0x{byte:02x}" for byte in data[i:i + 16]) + ","
                  for i in range(0, len(data), 16)]
        return lines + ["  };"]

    out = [
        "#pragma once",
        "#include <stdint.h>",
        "#include <stddef.h>",
        "",
        "// AUTO-GENERATED by tools/mota/gen_targets.py - do not edit by hand.",
        f"// {len(rows)} OTA-capable build targets. Maps target_id (name hash or fixed board ID)",
        "// to the human-readable env name, so a node/tool can name a target seen over the air WITHOUT",
        "// transmitting the string in the .mota / LoRa protocol. Regenerate when the OTA env set changes.",
        "// Size-constrained receivers can set OTA_TARGET_NAME_TABLE=0. They still match targets by ID;",
        "// OTA_LOCAL_TARGET_ID + OTA_LOCAL_TARGET_NAME optionally retain the local human-readable name.",
        "",
        "#ifndef OTA_TARGET_NAME_TABLE",
        "  #define OTA_TARGET_NAME_TABLE 1",
        "#endif",
        "",
        "#ifndef OTA_TARGET_NAME_FRONT_CODED",
        "  #define OTA_TARGET_NAME_FRONT_CODED 0",
        "#endif",
        "",
        "#if OTA_TARGET_NAME_TABLE && OTA_TARGET_NAME_FRONT_CODED",
        '  #include "tinf/tinf.h"',
        "  #if OTA_TARGET_NAME_FINGERPRINTS || (defined(OTA_RAK15002_SD_STORE) && defined(COMPANION_RADIO_FULL))",
        "    #include <stdlib.h>",
        '    #include "Utils.h"',
        "  #endif",
        "#endif",
        "",
        "namespace mesh { namespace ota {",
        "",
        "#if OTA_TARGET_NAME_TABLE && OTA_TARGET_NAME_FRONT_CODED",
        "// All names retained. Front coding + Google Zopfli (1,000 iterations), raw DEFLATE.",
        "// Reuses the existing OTA tinf decoder; local chunk/caller buffers, never the live OTA context.",
        "// This is firmware-only storage compression: target IDs and the LoRa protocol are unchanged.",
        f"enum {{ OTA_TARGET_ENV_NAME_CAPACITY = {capacity} }};",
        "inline const char* ota_target_env_name(uint32_t target_id, char* buffer, size_t capacity) {",
        "  if (!buffer || !capacity) return nullptr;",
        "  buffer[0] = 0;",
        "#if OTA_TARGET_NAME_FINGERPRINTS || (defined(OTA_RAK15002_SD_STORE) && defined(COMPANION_RADIO_FULL))",
        "  // Fingerprints filter candidates only. Always compare the entire wire ID.",
        "  static const uint8_t FINGERPRINTS[] = {",
    ]
    out += ["    " + ", ".join(f"0x{tid & 0xff:02x}" for tid, _ in rows[i:i + 16]) + ","
            for i in range(0, len(rows), 16)]
    out += ["  };"] + chunk_tables(RAK_FULL_NAME_DECODE_CHUNK_SIZE, grouped=True)
    out += [
        "  // Rare display lookup: one heap buffer, each candidate chunk decoded once.",
        "  // Keep complete names private until both ID and caller capacity are validated.",
        "  struct Scratch { uint8_t* bytes; ~Scratch() { free(bytes); } } scratch = {nullptr};",
        "  char name[OTA_TARGET_ENV_NAME_CAPACITY];",
        "  const uint8_t fingerprint = (uint8_t)target_id;",
        "  for (unsigned group = 0; group < sizeof(RAW_LENGTHS) / sizeof(RAW_LENGTHS[0]); group++) {",
        "    unsigned candidate = FIRSTS[group];",
        "    while (candidate < FIRSTS[group + 1] && FINGERPRINTS[candidate] != fingerprint) candidate++;",
        "    if (candidate == FIRSTS[group + 1]) continue;",
        "    if (!scratch.bytes) scratch.bytes = (uint8_t*)malloc(DECODE_CHUNK_BYTES);",
        "    if (!scratch.bytes) return nullptr;",
        "    uint8_t* raw = scratch.bytes;",
        "    unsigned int produced = DECODE_CHUNK_BYTES;",
        "    if (tinf_uncompress_exact(raw, &produced, NAMES + OFFSETS[group],",
        "                              OFFSETS[group + 1] - OFFSETS[group]) != TINF_OK ||",
        "        produced != RAW_LENGTHS[group]) return nullptr;",
        "    if (produced < 3) return nullptr;",
        "    const unsigned suffix_count = raw[0];",
        "    const size_t suffix_bytes = (size_t)raw[1] | (size_t)raw[2] << 8;",
        "    if (!suffix_count || suffix_bytes > produced - 3) return nullptr;",
        "    const uint8_t* suffixes = raw + 3;",
        "    const uint8_t* record = suffixes + suffix_bytes;",
        "    const uint8_t* end = raw + produced;",
        "    const uint8_t* checked_suffix = suffixes;",
        "    for (unsigned n = 0; n < suffix_count; n++) {",
        "      while (checked_suffix < record && *checked_suffix) checked_suffix++;",
        "      if (checked_suffix == record) return nullptr;",
        "      checked_suffix++;",
        "    }",
        "    if (checked_suffix != record) return nullptr;",
        "    size_t previous_length = 0;",
        "    unsigned row = FIRSTS[group];",
        "    while (row < FIRSTS[group + 1]) {",
        "      if (record == end) return nullptr;",
        "      size_t base_length = *record++;",
        "      if (base_length > previous_length || base_length >= sizeof(name)) return nullptr;",
        "      while (record < end && *record) {",
        "        if (base_length + 1 >= sizeof(name)) return nullptr;",
        "        name[base_length++] = (char)*record++;",
        "      }",
        "      if (record == end) return nullptr;",
        "      record++;",
        "      previous_length = base_length;",
        "      if (record == end) return nullptr;",
        "      const unsigned aliases = *record++;",
        "      if (!aliases || aliases > FIRSTS[group + 1] - row || aliases > (size_t)(end - record)) return nullptr;",
        "      for (unsigned alias = 0; alias < aliases; alias++, row++) {",
        "        const unsigned suffix_index = *record++;",
        "        if (suffix_index >= suffix_count) return nullptr;",
        "        if (FINGERPRINTS[row] != fingerprint) continue;",
        "        const uint8_t* suffix = suffixes;",
        "        for (unsigned n = 0; n < suffix_index; n++) {",
        "          while (*suffix) suffix++;",
        "          suffix++;",
        "        }",
        "        size_t length = base_length;",
        "        while (*suffix) {",
        "          if (length + 1 >= sizeof(name)) return nullptr;",
        "          name[length++] = (char)*suffix++;",
        "        }",
        "        name[length] = 0;",
        "        uint8_t hash[4];",
        "        mesh::Utils::sha256(hash, sizeof(hash), (const uint8_t*)name, length);",
        "        uint32_t id = (uint32_t)hash[0] | (uint32_t)hash[1] << 8 |",
        "                      (uint32_t)hash[2] << 16 | (uint32_t)hash[3] << 24;",
        *fixed_ids,
        "        if (id != target_id) continue;",
        "        if (length >= capacity) return nullptr;",
        "        memcpy(buffer, name, length + 1);",
        "        return buffer;",
        "      }",
        "    }",
        "    if (record != end) return nullptr;",
        "  }",
        "  return nullptr;",
        "#else",
        "  static const uint32_t IDS[] = {",
    ]
    out += ["    " + ", ".join(f"0x{tid:08x}" for tid, _ in rows[i:i + 8]) + ","
            for i in range(0, len(rows), 8)]
    out += ["  };"] + chunk_tables(NAME_DECODE_CHUNK_SIZE)
    out += [
        "  for (unsigned i = 0; i < sizeof(IDS) / sizeof(IDS[0]); i++) {",
        "    if (IDS[i] != target_id) continue;",
        "    unsigned group = 0;",
        "    while (i >= FIRSTS[group + 1]) group++;",
        "    uint8_t raw[DECODE_CHUNK_BYTES];",
        "    unsigned int produced = DECODE_CHUNK_BYTES;",
        "    if (tinf_uncompress_exact(raw, &produced, NAMES + OFFSETS[group],",
        "                              OFFSETS[group + 1] - OFFSETS[group]) != TINF_OK ||",
        "        produced != RAW_LENGTHS[group]) return nullptr;",
        "    const uint8_t* record = raw;",
        "    const uint8_t* end = raw + produced;",
        "    size_t previous_length = 0;",
        "    for (unsigned row = FIRSTS[group]; row <= i; row++) {",
        "      if (record == end) { buffer[0] = 0; return nullptr; }",
        "      size_t length = *record++;",
        "      if (length > previous_length) { buffer[0] = 0; return nullptr; }",
        "      while (record < end && *record) {",
        "        if (length + 1 < capacity) buffer[length] = (char)*record;",
        "        length++; record++;",
        "      }",
        "      if (record == end) { buffer[0] = 0; return nullptr; }",
        "      record++;",
        "      buffer[length < capacity ? length : capacity - 1] = 0;",
        "      if (row == i && length >= capacity) { buffer[0] = 0; return nullptr; }",
        "      previous_length = length;",
        "    }",
        "    return buffer;",
        "  }",
        "  return nullptr;",
        "#endif",
        "}",
        "#else",
        "// target_id -> env name, or nullptr if unknown. Linear scan; lookups are rare.",
        "inline const char* ota_target_env_name(uint32_t target_id) {",
        "#if OTA_TARGET_NAME_TABLE",
        "  static const struct { uint32_t id; const char* env; } T[] = {",
    ]
    out += [f'    {{ 0x{tid:08x}, "{e}" }},' for tid, e in rows]
    out += [
        "  };",
        "  for (unsigned i = 0; i < sizeof(T) / sizeof(T[0]); i++)",
        "    if (T[i].id == target_id) return T[i].env;",
        "#elif defined(OTA_LOCAL_TARGET_ID) && defined(OTA_LOCAL_TARGET_NAME)",
        "  if (target_id == (uint32_t)(OTA_LOCAL_TARGET_ID)) return OTA_LOCAL_TARGET_NAME;",
        "#else",
        "  (void)target_id;",
        "#endif",
        "  return nullptr;",
        "}",
        "// The original flash-string API remains unchanged when compression is disabled.",
        "inline const char* ota_target_env_name(uint32_t target_id, char*, size_t) {",
        "  return ota_target_env_name(target_id);",
        "}",
        "#endif",
        "",
        "} } // namespace mesh::ota",
    ]
    return "\n".join(out) + "\n"


def main():
    envs = sorted(set(ota_envs(resolved_config())) | set(release_aliases()) | RETIRED_TARGETS)
    rows = target_rows(envs)
    OUT.parent.mkdir(parents=True, exist_ok=True)
    OUT.write_text(generate_header(rows), encoding="utf-8")
    print(f"wrote {OUT}  ({len(rows)} OTA targets)")


if __name__ == "__main__":
    main()
