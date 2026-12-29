#!/usr/bin/env python3
"""End-to-end MeshCore LoRa OTA orchestration.

This program deliberately uses the public ``meshcli`` and ``motatool`` CLIs
instead of duplicating either protocol.  It prepares a safe package, moves a
remote destination (and optional relays) to TempRadio, attaches a host folder
to an OTA source, monitors the pull, installs it, and restores the controller's
saved radio settings.

Run through ``lora_ota.sh`` or ``lora_ota.ps1``; see
``docs/lora_ota_automation.md`` for the required two-radio topology.
"""

from __future__ import annotations

import argparse
import atexit
import getpass
import hashlib
import importlib.util
import json
import math
import os
from pathlib import Path
import queue
import re
import secrets
import shlex
import shutil
import signal
import socket
import stat
import struct
import subprocess
import sys
import sysconfig
import tempfile
import threading
import time
from dataclasses import dataclass, replace
from datetime import datetime, timezone
from functools import lru_cache
from types import ModuleType
from typing import Callable, TypeVar
import zipfile


MOTA_MAGIC = b"mOTA"
MOTA_TRAILER = b"vk496"
MOTA_FORMAT_VERSION = 2
MOTA_BOOT_FORMAT_VERSION = 3
MOTA_FIXED_MANIFEST_SIZE = 197
MOTA_FLAG_FULL = 0x01
MOTA_FLAG_SIGNED = 0x02
MOTA_FLAG_BOOTLOADER = 0x04
MOTA_KNOWN_FLAGS = MOTA_FLAG_FULL | MOTA_FLAG_SIGNED | MOTA_FLAG_BOOTLOADER
MOTA_CODEC_FULL = 0
MOTA_CODEC_SEQUENTIAL = 1
MOTA_CODEC_IN_PLACE = 2
MOTA_CODEC_IN_PLACE_UPKR = 3
_sd06 = importlib.util.spec_from_file_location("sd06", Path(__file__).resolve().parents[1] / "mota" / "sd06.py")
sd06_profiles = importlib.util.module_from_spec(_sd06)
_sd06.loader.exec_module(sd06_profiles)
SD06_TARGETS = sd06_profiles.TARGETS
NRF52_PREAPP_SPILL = 24 * 4096
NRF52_GP37_PREAPP_SPILL = 37 * 4096
NRF52_PACKED_SPILL = 12 * 4096
NRF52_LOW_RAM = 5 * 4096
GP37_RECOVERY_SPILLS = (NRF52_PREAPP_SPILL, NRF52_GP37_PREAPP_SPILL)
GP37_RETAINED_SPILLS = tuple(n + NRF52_LOW_RAM for n in GP37_RECOVERY_SPILLS)
GP37_PACKED_SPILLS = (NRF52_PACKED_SPILL, NRF52_PACKED_SPILL + NRF52_LOW_RAM)
GP37_SPILLS = GP37_RECOVERY_SPILLS + GP37_RETAINED_SPILLS + GP37_PACKED_SPILLS + (43 * 4096,)
GP24_TARGETS = {(0x5A340100, "RAK_3401"), (0x5A009600, "Heltec_t096")}
GP37_TARGETS = set(SD06_TARGETS) | {(0x5A340110, "RAK_3401"), (0x5A009610, "Heltec_t096"),
                (0x5A056210, "GAT562_30S_Mesh_Kit"), (0x5A000210, "Heltec_tower_v2")}
GP_PROFILES = {
    **{key: (b"MCRFSD24", NRF52_PREAPP_SPILL) for key in GP24_TARGETS},
    **{key: (b"MCRFSD37", NRF52_GP37_PREAPP_SPILL) for key in GP37_TARGETS},
}
GP_TARGET_IDS = {tid for tid, _ in GP_PROFILES}
HYBRID_CAPACITY_ERROR = "exceeds authenticated hybrid flash/RAM staging"
ENDF_MAGIC = b"EndF"
ENDF_SIZE = 56
MAX_ARCHIVE_MEMBER_SIZE = 64 * 1024 * 1024
MAX_FIRMWARE_IMAGE_SIZE = 64 * 1024 * 1024
LEGACY_TARGET_MAX_BLOCK_SIZE = 1024
MOTA_MAX_BLOCK_SIZE = 2048
# Lab/HIL OTA tests use one explicit tuple on every participating radio.
# This is a bench default, not a regional or production firmware preset.
# Use --temp-radio for the tuple and --temp-radio-minutes for only its window.
DEFAULT_LAB_TEMP_RADIO = "909.5,500,5,5,120"
MIN_TEMP_RADIO_WINDOW_MINUTES = 20
TRANSMISSION_RETRY_LIMIT = 3
TRANSMISSION_RETRY_WINDOW_SECONDS = 90
TRANSMISSION_RETRY_DELAY_SECONDS = 2
TRANSMISSION_RETRY_MAX_DELAY_SECONDS = 8
TRANSMISSION_PROMPT_SECONDS = 10
SOURCE_RXPS_BUSY_RETRY_LIMIT = 32
ADAPTIVE_POLL_MAX_FACTOR = 3
TEMP_RADIO_SWITCH_DELAY_SECONDS = 3
# Before a long OTA window, every participant must survive one complete,
# independently bounded TempRadio lease.  Three minutes is deliberately long
# enough to expose an unreachable hop or a broken automatic return without
# risking the two-hour maintenance window requested for the transfer itself.
TEMP_RADIO_PREFLIGHT_MINUTES = 3
TEMP_RADIO_PREFLIGHT_MARGIN_SECONDS = 15
TEMP_RADIO_PREFLIGHT_OPERATION_TIMEOUT_SECONDS = 30
# Remote rehearsal nodes use their existing absolute ``tempradioat`` command.
# A common host deadline is projected into each node's independently drifting
# RTC, so an old controller retry can only request the same fixed start/end and
# can never create a fresh three-minute lease after cleanup.  The scheduler
# carries the complete measured clock-read RTT into each projected host window;
# the small guard below covers only integer-second quantization and handoff
# scheduling, not transport uncertainty.
TEMP_RADIO_PREFLIGHT_SCHEDULE_GUARD_SECONDS = 3
TEMP_RADIO_PREFLIGHT_SOURCE_ARM_LEAD_SECONDS = 5
TEMP_RADIO_PREFLIGHT_ARM_BASE_SECONDS = 30
# Normal-channel destination identity is read-only and happens before any
# rehearsal lease or radio mutation. A marginal but usable link can lose four
# consecutive replies, so give this exact proof a larger finite budget without
# relaxing the much smaller retry limit inside the live temporary window.
TEMP_RADIO_NORMAL_BASELINE_TIMEOUT_SECONDS = 4 * 60
TEMP_RADIO_NORMAL_BASELINE_RETRY_LIMIT = 8
# Remote replay guards depend on the controller's signed timestamps.  A
# rebooted companion can be months behind even though its radio and ACL are
# otherwise healthy.  Advance stale managed clocks before any remote packet;
# never move a clock backward, and fail closed when a future clock exceeds the
# project's ten-minute drift policy.
TEMP_RADIO_CLOCK_MAX_AHEAD_SECONDS = 10 * 60
TEMP_RADIO_CLOCK_READ_TOLERANCE_SECONDS = 60
# A text terminal exposes only whole minutes. When its complete minute window
# is behind the host, request a value far enough ahead that the hidden seconds
# and one bounded CLI operation cannot turn the nominally forward write into a
# backward write. This remains comfortably inside the ten-minute policy.
TEMP_RADIO_SOURCE_CLOCK_PIN_LEAD_SECONDS = 2 * 60
# A fixed remote `time` value must still be in the future after ordinary
# normal-channel CLI latency. Two minutes remains inside the ten-minute drift
# policy and, unlike `clock sync`, also works when the target began ahead.
TEMP_RADIO_REMOTE_CLOCK_PIN_LEAD_SECONDS = 2 * 60
# ``meshcli wait_ack`` waits five seconds.  Four consecutive waits keep the
# generic source challenge inside the 30-second rehearsal operation bound,
# while accepting an ACK that arrives behind unrelated event traffic.
TEMP_RADIO_PREFLIGHT_ACK_WAITS = 4
TEMP_RADIO_RETURN_MINUTES = 1
TEMP_RADIO_RETURN_MARGIN_SECONDS = 15
SHARED_SOURCE_NORMAL_TIMEOUT_SECONDS = 30
SHARED_SOURCE_NORMAL_POLL_SECONDS = 1
INSTALL_TARGET_WINDOW_MINUTES = 3
# Internal-flash nRF52 installs can spend minutes applying a large in-place
# patch before USB and LoRa are available again.  The RAK3401 hardware run
# measured a 106-KiB package taking 64 seconds from USB disconnect to
# re-enumeration, while later chain packages are substantially larger.  Keep
# the readiness probe bounded at five minutes; it still returns immediately
# when the exact installed identity replies.
DEFAULT_POST_INSTALL_READY_WAIT_SECONDS = 300
POST_INSTALL_READY_PROBE_INTERVAL_SECONDS = 10
# In-place detools patch generation is CPU-bound and belongs on a workstation
# or build VM. Keep the explicit preparation workflow bounded; Pi-class radio
# hosts should serve an already-built, hash-verified package instead.
DEFAULT_PACKAGE_BUILD_TIMEOUT_SECONDS = 60 * 60
# Newer motatool versions precompress every payload block before opening the
# device link. CPU-bound preparation must not consume the COUNT attach timer.
DEFAULT_SEEDER_PREPARE_WAIT_SECONDS = 30 * 60
COMPANION_TERMINAL_START = "+++MESHCORE-TERM-START"
COMPANION_TERMINAL_STOP = "+++MESHCORE-TERM-STOP"
# Firmware may hold the apply reboot for up to 15 seconds while its reply
# drains. Do not interpret "still ready" as a failed install before that cap.
INSTALL_RECONCILE_WAIT_SECONDS = 20
DEFAULT_RELAY_TX_DELAY = 0.3
RELAY_TIMING_COMMANDS_PER_RELAY = 12
RELAY_TIMING_RECOVERY_FILE = "relay-timing-settings.json"
OTA_HOPS_RECOVERY_FILE = "ota-hop-settings.json"
OTA_MAX_HOPS = 8
# The deployed SimpleMeshTables FIFO holds 160 hashes. These short, direct
# (never forwarded) unknown-OTA frames provide 20% loss headroom. This is an
# explicit, best-effort legacy workaround, not an acknowledgement of reception.
LEGACY_OTA_CACHE_FRAMES = 192
LEGACY_OTA_CACHE_ROUNDS = 2
LEGACY_RELAY_REBOOT_MIN_REMAINING_SECONDS = 8 * 60
TARGET_RXPS_RECOVERY_FILE = "target-rxps-settings.json"
SOURCE_RXPS_RECOVERY_FILE = "source-rxps-settings.json"
TARGET_TEMP_RECOVERY_FILE = "target-tempradio-cleanup.json"
RELAY_TEMP_RECOVERY_PREFIX = "relay-tempradio-cleanup-"
TARGET_TEMP_NORMAL_PROOF_SECONDS = 90
MIN_MESHCLI_VERSION = (1, 6, 0)
# Tested bootloader and Upkr support. Keep automatic repairs pinned;
# neither a package nor a moving branch may choose code to install on the host.
MOTATOOL_REPAIR_REPOSITORY = "https://github.com/mikecarper/motatool.git"
MOTATOOL_REPAIR_REVISION = "52cb756d42dd62627e86f5ec37328915f3ca6f9d"
MOTATOOL_REPAIR_TIMEOUT_SECONDS = 60 * 60
# The pinned lockfile, not motatool's older package-level rust-version: zeroize
# needs edition 2024 (1.85), and idna_adapter/ICU 2.2 require Rust 1.86.
MOTATOOL_MIN_RUST_VERSION = (1, 86, 0)
RUST_TOOL_PROBE_TIMEOUT_SECONDS = 10
CRYPTOGRAPHY_REPAIR_REQUIREMENT = "cryptography==50.0.1"
CRYPTOGRAPHY_REPAIR_TIMEOUT_SECONDS = 10 * 60
# v1.17.1.5 is the first release-version contract in which every packet,
# including retries, uses the same tuple-selected physical preamble: normally
# 32 symbols at SF5-SF8, then 64 or 128 only where each shorter choice cannot
# make RXPS viable. Radio changes also safely retune a saved level-based RXPS
# preference. Older or unparseable versions are deliberately treated as legacy.
RXPS_ADAPTIVE_PREAMBLE_MIN_VERSION = 0x01110105
RXPS_MIN_PERIOD_US = 32
RXPS_MAX_PERIOD_US = 30_000_000
RXPS_WIRE_TRANSITION_US = 6_000

# This module is also imported by the pinned RAK3401 chain runner and by the
# offline test suite. Keep diagnostics disabled until either CLI main enables
# them; an uninitialized module global would break those direct callers.
DEBUG = False

T = TypeVar("T")


class OtaError(RuntimeError):
    """Expected, actionable operator error."""


class BootloaderCryptoError(OtaError):
    """The CLI may offer dependency repair; library parsing never installs code."""


class TransmissionError(OtaError):
    """A command may not have reached its destination or returned a reply."""


class TempRadioPathUnproven(TransmissionError):
    """The temporary path failed, but its short leases returned cleanly."""


class TransmissionStopped(OtaError):
    """The operator chose to stop an otherwise continuing retry loop."""


@dataclass(frozen=True)
class EndFInfo:
    image: bytes
    body_hash: bytes
    fw_version: int
    target_id: int
    hw_id: str


@dataclass(frozen=True)
class MotaInfo:
    path: Path | None
    blob: bytes
    flags: int
    target_id: int
    fw_version: int
    image_size: int
    payload_size: int
    block_size: int
    merkle_root: bytes
    image_hash: bytes
    codec_id: int
    hw_id: str
    base_hash: bytes
    payload_offset: int
    bootloader_storage: int | None = None

    @property
    def is_full(self) -> bool:
        return bool(self.flags & MOTA_FLAG_FULL)

    @property
    def kind(self) -> str:
        if self.is_bootloader:
            return "bootloader full"
        return "full" if self.is_full else "delta"

    @property
    def is_bootloader(self) -> bool:
        return bool(self.flags & MOTA_FLAG_BOOTLOADER)

    @property
    def version(self) -> str:
        return format_version(self.fw_version)

    @property
    def manifest_id(self) -> str:
        return self.merkle_root.hex().upper()

    @property
    def payload(self) -> bytes:
        return self.blob[self.payload_offset:self.payload_offset + self.payload_size]


@dataclass(frozen=True)
class TargetInfo:
    name: str
    target_id: int
    base_hash: bytes
    platform: str
    nrf_sd: bool
    hw_id: str | None
    bootloader_version: str | None
    bootloader_abi: int | None
    bootloader_codecs: int | None
    status: str
    self_status: str
    current_version: str | None = None
    current_version_source: str | None = None
    nrf_qspi: bool = False
    # Firmware predating the live maxblk marker had 1 KiB receive buffers.
    max_block_size: int = LEGACY_TARGET_MAX_BLOCK_SIZE
    boot_target_id: int | None = None
    boot_hw_id: str | None = None
    boot_storage: int | None = None

    @property
    def nrf_external(self) -> bool:
        """Whether nRF52 OTA staging is outside internal application flash."""
        return self.nrf_sd or self.nrf_qspi


@dataclass(frozen=True)
class BootloaderStatus:
    board_id: int
    target_id: int
    device_name: str
    hw_id: str
    crc32: int
    apply_abi: int
    storage_flags: int


@dataclass(frozen=True)
class RadioSettings:
    frequency: float
    bandwidth: float
    spreading_factor: int
    coding_rate: int
    repeat: bool

    def meshcli_value(self) -> str:
        repeat = "on" if self.repeat else "off"
        return (f"{format_decimal(self.frequency)},"
                f"{format_decimal(self.bandwidth)},"
                f"{self.spreading_factor},{self.coding_rate},{repeat}")

    def matches(self, other: "RadioSettings") -> bool:
        return (
            abs(self.frequency - other.frequency) <= 0.001
            and abs(self.bandwidth - other.bandwidth) <= 0.001
            and self.spreading_factor == other.spreading_factor
            and self.coding_rate == other.coding_rate
            and self.repeat == other.repeat
        )


@dataclass(frozen=True)
class RelayTimingSettings:
    name: str
    password: str
    rxdelay: float
    txdelay: float


@dataclass(frozen=True)
class OtaHopSettings:
    name: str
    password: str | None
    local_source: bool
    original: int
    minimum: int

    @property
    def transfer(self) -> int:
        return max(self.original, self.minimum)


@dataclass(frozen=True)
class RemoteClockSample:
    """One authenticated remote epoch with complete host-time uncertainty."""

    epoch: int
    monotonic_started_at: float
    monotonic_completed_at: float
    host_started_at: float
    host_completed_at: float

    @property
    def round_trip_seconds(self) -> float:
        return self.monotonic_completed_at - self.monotonic_started_at

    def projected_host_bounds(self, remote_epoch: int) -> tuple[float, float]:
        """Map a remote epoch to every possible host-monotonic instant.

        The binary reply does not expose where inside the request/response RTT
        the sampled second was read.  If ``epoch`` occurred at any instant in
        that complete interval, a later remote epoch can occur at the same
        offset from either endpoint.  Keeping both endpoints prevents a slow
        hop from starting early or expiring late outside cleanup ownership.
        """
        delta = remote_epoch - self.epoch
        return (
            self.monotonic_started_at + delta,
            self.monotonic_completed_at + delta,
        )


@dataclass(frozen=True)
class RxpsSettings:
    enabled: bool
    rx_us: int
    sleep_us: int
    level: int | None = None
    preamble: int | None = None


@dataclass(frozen=True)
class RxpsTempProfile:
    boundary_level: int
    boundary_preamble: int


def prompt_after_transmission_failure(
    label: str,
    error: TransmissionError,
    timeout: int = TRANSMISSION_PROMPT_SECONDS,
) -> bool:
    """Return True to continue an interactive replay-safe retry cycle.

    A non-interactive process has nobody who can make the safety decision, so
    it stops after the finite automatic retry cycle. Interactive timeout and
    blank input deliberately keep the existing persistent behavior.
    """
    if not sys.stdin.isatty():
        print(
            f"\n[transmission] {label} is still failing after "
            f"{TRANSMISSION_RETRY_LIMIT} retries or "
            f"{TRANSMISSION_RETRY_WINDOW_SECONDS} seconds: {error}\n"
            "Stop or continue? stopping (non-interactive)."
        )
        return False

    prompt = (
        f"\n[transmission] {label} is still failing after "
        f"{TRANSMISSION_RETRY_LIMIT} retries or "
        f"{TRANSMISSION_RETRY_WINDOW_SECONDS} seconds: {error}\n"
        f"Stop or continue? [s/C] (continuing in {timeout}s): "
    )
    print(prompt, end="", flush=True)

    answer = ""
    if os.name == "nt":
        import msvcrt

        deadline = time.monotonic() + timeout
        chars: list[str] = []
        while time.monotonic() < deadline:
            if not msvcrt.kbhit():
                time.sleep(0.05)
                continue
            char = msvcrt.getwch()
            if char == "\x03":
                raise KeyboardInterrupt
            if char in ("\r", "\n"):
                print()
                answer = "".join(chars)
                break
            if char == "\b":
                if chars:
                    chars.pop()
                    print("\b \b", end="", flush=True)
                continue
            if char.isprintable():
                chars.append(char)
                print(char, end="", flush=True)
        else:
            print("continue")
    else:
        import select

        try:
            readable, _, _ = select.select([sys.stdin], [], [], timeout)
        except (OSError, ValueError):
            time.sleep(timeout)
            readable = []
        if readable:
            answer = sys.stdin.readline().strip()
        else:
            print("continue")

    return answer.strip().lower() not in ("s", "stop", "q", "quit", "n", "no")


def retry_transmission(action: Callable[[], T], label: str) -> T:
    """Retry a replay-safe transmission and let the operator stop prolonged loss."""
    cycle_started = time.monotonic()
    retries = 0
    while True:
        try:
            return action()
        except TransmissionError as exc:
            elapsed = time.monotonic() - cycle_started
            if (
                retries < TRANSMISSION_RETRY_LIMIT
                and elapsed < TRANSMISSION_RETRY_WINDOW_SECONDS
            ):
                retries += 1
                print(
                    f"[transmission] {label} failed; retry "
                    f"{retries}/{TRANSMISSION_RETRY_LIMIT}: {exc}"
                )
                time.sleep(transmission_retry_delay(retries))
                continue
            if not prompt_after_transmission_failure(label, exc):
                raise TransmissionStopped(
                    f"stopped after transmission failure during {label}"
                ) from exc
            cycle_started = time.monotonic()
            retries = 0


def retry_transmission_bounded(action: Callable[[], T], label: str) -> T:
    """Retry a replay-safe proof without an operator continuation loop."""
    cycle_started = time.monotonic()
    retries = 0
    while True:
        try:
            return action()
        except TransmissionError as exc:
            elapsed = time.monotonic() - cycle_started
            if (
                retries >= TRANSMISSION_RETRY_LIMIT
                or elapsed >= TRANSMISSION_RETRY_WINDOW_SECONDS
            ):
                raise TransmissionError(
                    f"{label} failed after {retries} retries and "
                    f"{elapsed:.1f} seconds: {exc}"
                ) from exc
            retries += 1
            print(
                f"[transmission] {label} failed; bounded retry "
                f"{retries}/{TRANSMISSION_RETRY_LIMIT}: {exc}"
            )
            time.sleep(transmission_retry_delay(retries))


def retry_transmission_before_deadline(
    action: Callable[[], T],
    label: str,
    deadline: float,
    *,
    retry_limit: int = TRANSMISSION_RETRY_LIMIT,
    deadline_label: str = "three-minute rehearsal lease",
) -> T:
    """Retry a replay-safe proof within one named absolute deadline."""
    if retry_limit < 0:
        raise ValueError("retry_limit must be non-negative")
    retries = 0
    last_error: TransmissionError | None = None
    while True:
        remaining = deadline - time.monotonic()
        if remaining <= 0:
            detail = f": {last_error}" if last_error is not None else ""
            raise TransmissionError(
                f"{label} exceeded the {deadline_label}{detail}"
            ) from last_error
        try:
            result = action()
        except TransmissionError as exc:
            last_error = exc
            if retries >= retry_limit:
                raise TransmissionError(
                    f"{label} failed after {retries} retries: {exc}"
                ) from exc
            retries += 1
            remaining = deadline - time.monotonic()
            if remaining <= 0:
                raise TransmissionError(
                    f"{label} exceeded the {deadline_label}: {exc}"
                ) from exc
            delay = min(transmission_retry_delay(retries), remaining)
            if delay >= remaining:
                raise TransmissionError(
                    f"{label} cannot retry before the {deadline_label} "
                    f"expires: {exc}"
                ) from exc
            print(
                f"[transmission] {label} failed; deadline-bounded retry "
                f"{retries}/{retry_limit}: {exc}"
            )
            time.sleep(delay)
        else:
            if time.monotonic() >= deadline:
                raise TransmissionError(
                    f"{label} completed at or after the {deadline_label} "
                    "expired"
                )
            return result


def transmission_retry_delay(retry_number: int) -> int:
    """Return a bounded exponential delay for consecutive RF failures."""
    exponent = max(0, retry_number - 1)
    return min(
        TRANSMISSION_RETRY_MAX_DELAY_SECONDS,
        TRANSMISSION_RETRY_DELAY_SECONDS * (2 ** exponent),
    )


def adaptive_poll_interval(
    current_seconds: float,
    baseline_seconds: float,
    query_seconds: float,
    reply_timeout: float,
) -> float:
    """Back status polling off after contention and recover after quick replies."""
    ceiling = max(baseline_seconds, baseline_seconds * ADAPTIVE_POLL_MAX_FACTOR)
    contention_threshold = max(5.0, reply_timeout * 0.5)
    if query_seconds >= contention_threshold:
        return min(ceiling, max(baseline_seconds, current_seconds * 1.5))
    return max(baseline_seconds, current_seconds * 0.75)


def adaptive_poll_ceiling(baseline_seconds: float) -> float:
    return max(baseline_seconds, baseline_seconds * ADAPTIVE_POLL_MAX_FACTOR)


def rxps_level_timings_us(
    level: int,
    bandwidth_khz: float,
    spreading_factor: int,
    preamble_symbols: int,
) -> tuple[int, int]:
    """Mirror MeshCore's level timing calculation for wire-preamble selection."""
    symbol_us = (1000.0 * (1 << spreading_factor)) / bandwidth_khz
    amount = (level - 1) / 9.0
    rx_start_symbols = 12.0 if preamble_symbols == 16 else 16.0
    sleep_start_symbols = 2.0 if preamble_symbols == 16 else 15.0
    rx_symbols = rx_start_symbols + amount * (8.0 - rx_start_symbols)
    sleep_edge_symbols = preamble_symbols + 4.25 - 8.0
    sleep_symbols = sleep_start_symbols + amount * (
        sleep_edge_symbols - sleep_start_symbols
    )
    rx_us = math.ceil(rx_symbols * symbol_us)
    sleep_us = int(sleep_symbols * symbol_us)
    if rx_us < RXPS_MIN_PERIOD_US or sleep_us < RXPS_MIN_PERIOD_US:
        return RXPS_MIN_PERIOD_US, RXPS_MIN_PERIOD_US
    return rx_us, sleep_us


def preamble_supports_rxps(
    bandwidth_khz: float,
    spreading_factor: int,
    preamble_symbols: int,
) -> bool:
    for level in range(1, 11):
        rx_us, sleep_us = rxps_level_timings_us(
            level, bandwidth_khz, spreading_factor, preamble_symbols
        )
        if (
            RXPS_MIN_PERIOD_US <= rx_us <= RXPS_MAX_PERIOD_US
            and RXPS_MIN_PERIOD_US <= sleep_us <= RXPS_MAX_PERIOD_US
            and sleep_us > RXPS_WIRE_TRANSITION_US
            and (rx_us * 8) // 125 != 0
            and ((sleep_us - RXPS_WIRE_TRANSITION_US) * 8) // 125 != 0
        ):
            return True
    return False


def wire_preamble_symbols(
    bandwidth_khz: float,
    spreading_factor: int,
) -> int:
    """Return the deterministic MeshCore wire preamble for an SF/BW tuple."""
    if spreading_factor > 8:
        return 16
    if spreading_factor < 5 or bandwidth_khz <= 0.0:
        return 32
    if preamble_supports_rxps(bandwidth_khz, spreading_factor, 32):
        return 32
    if preamble_supports_rxps(bandwidth_khz, spreading_factor, 64):
        return 64
    if preamble_supports_rxps(bandwidth_khz, spreading_factor, 128):
        return 128
    return 32


def lora_airtime_seconds(
    payload_bytes: int,
    bandwidth_khz: float,
    spreading_factor: int,
    coding_rate: int,
    *,
    preamble_symbols: int | None = None,
) -> float:
    """Estimate explicit-header LoRa airtime for one Mesh packet."""
    if preamble_symbols is None:
        preamble_symbols = wire_preamble_symbols(
            bandwidth_khz, spreading_factor
        )
    symbol_seconds = (2 ** spreading_factor) / (bandwidth_khz * 1000.0)
    low_data_rate = 1 if symbol_seconds >= 0.016 else 0
    numerator = (
        8 * payload_bytes - 4 * spreading_factor + 28 + 16
    )
    denominator = 4 * (spreading_factor - 2 * low_data_rate)
    payload_symbols = 8 + max(
        math.ceil(numerator / denominator) * coding_rate,
        0,
    )
    return (preamble_symbols + 4.25 + payload_symbols) * symbol_seconds


def remote_cli_mutation_drain_seconds(radio: RadioSettings) -> float:
    """Conservative lifetime of an ambiguously queued remote CLI mutation.

    A host-side ``trywait_msg`` timeout does not cancel the controller
    firmware's outbound packet or its type-2 text retry sequence.  Use the
    firmware's hard maxima rather than the host timeout: 21 direct retries,
    maximum configurable retry/CAD/duty delays, one radio-driver retry per
    transmission, and a full 16-packet companion queue ahead of the command.
    CR8 is deliberate because adaptive direct retries may be slower than the
    saved tuple's coding rate.  This bound is only paid after an ambiguous
    state-changing command; an exact application reply cancels the risk.
    """
    packet_airtime = lora_airtime_seconds(
        184,
        radio.bandwidth,
        radio.spreading_factor,
        8,
    )
    # The derivation's exact upper estimate is roughly 6,000 + 1,250 packet
    # airtimes.  Round both terms upward so scheduler, serial, and clock
    # quantization cannot make cleanup return on the boundary.
    return 7200.0 + 1500.0 * packet_airtime


def ota_path_transmissions(args: argparse.Namespace) -> int:
    # The source always transmits once; every explicitly managed relay adds
    # one forwarding transmission to the response train.
    return 1 + len(getattr(args, "relay", []) or [])


def initial_status_wait_seconds(
    args: argparse.Namespace,
    package: MotaInfo,
) -> float:
    """Choose a quiet first-poll window from package and TempRadio airtime."""
    baseline = float(args.poll_seconds)
    temp_values = getattr(args, "temp_values", None)
    if not temp_values:
        return baseline
    _frequency, bandwidth, sf, cr, _minutes = temp_values
    blocks = math.ceil(package.payload_size / package.block_size)
    fragments = math.ceil(package.block_size / 160)
    # DATA dominates. Treat proofs and the roughly one request per three
    # adaptive blocks as maximum-size packets, then apply a measured 4x guard
    # for CAD, RX/TX turnarounds, flash commits, and scheduler latency.
    packets = blocks * (fragments + 1) + math.ceil(blocks / 3)
    estimated = (
        packets
        * lora_airtime_seconds(184, bandwidth, sf, cr)
        * ota_path_transmissions(args)
        * 4.0
    )
    return min(adaptive_poll_ceiling(baseline), max(baseline, estimated))


def transfer_tail_guard_seconds(args: argparse.Namespace) -> float:
    """Drain the last loaded block after the host-read progress signal."""
    temp_values = getattr(args, "temp_values", None)
    if not temp_values:
        return 3.0
    _frequency, bandwidth, sf, cr, _minutes = temp_values
    return max(
        2.0,
        10
        * lora_airtime_seconds(184, bandwidth, sf, cr)
        * ota_path_transmissions(args)
        * 4.0,
    )


def passive_progress_stall_seconds(
    args: argparse.Namespace,
    package: MotaInfo,
) -> float:
    """Return the no-progress interval that justifies an OTA status packet.

    A healthy transfer can legitimately spend a long time transmitting the
    fragments for one block before it asks the host for another. Scale that
    interval with the selected LoRa modulation and managed relay count so a
    slow/two-hop deployment is not mistaken for a stall. Fast TempRadio links
    retain a 20-second floor, which is long enough to cover scheduler and flash
    jitter without hiding a genuinely lost pull indefinitely.
    """
    baseline = float(args.poll_seconds)
    temp_values = getattr(args, "temp_values", None)
    if not temp_values:
        return max(20.0, baseline)
    _frequency, bandwidth, sf, cr, _minutes = temp_values
    fragments = math.ceil(package.block_size / 160)
    one_block_packets = fragments + 2  # request/proof plus DATA fragments
    estimated = (
        one_block_packets
        * lora_airtime_seconds(184, bandwidth, sf, cr)
        * ota_path_transmissions(args)
        * 6.0
    )
    return min(
        max(20.0, adaptive_poll_ceiling(baseline)),
        max(20.0, estimated),
    )


def format_decimal(value: float) -> str:
    return f"{value:.6f}".rstrip("0").rstrip(".")


def format_version(value: int) -> str:
    parts = [(value >> shift) & 0xFF for shift in (24, 16, 8, 0)]
    text = f"v{parts[0]}.{parts[1]}.{parts[2]}"
    return f"{text}.{parts[3]}" if parts[3] else text


def parse_version(value: str) -> int | None:
    match = re.fullmatch(r"[vV]?(\d+)\.(\d+)\.(\d+)(?:\.(\d+))?", value.strip())
    if not match:
        return None
    parts = [int(part or 0) for part in match.groups()]
    if any(part > 0xFF for part in parts):
        return None
    return sum(part << shift for part, shift in zip(parts, (24, 16, 8, 0)))


def select_rxps_temp_profile(
    current_version: str | None,
    temp_values: tuple[float, float, int, int, int],
    *,
    all_participants_support_adaptive_preamble: bool,
) -> RxpsTempProfile | None:
    """Return a qualified RXPS profile, or None when automation must use off.

    The version boundary is intentional. Several historical builds reused the
    same human version while carrying different RXPS implementations, so only
    the first forward release contract and later are allowed to keep RXPS on.
    """
    version = parse_version(current_version) if current_version else None
    if version is None or version < RXPS_ADAPTIVE_PREAMBLE_MIN_VERSION:
        return None

    _frequency, bandwidth, sf, _cr, _minutes = temp_values

    def is_bandwidth(expected: float) -> bool:
        return abs(bandwidth - expected) <= 0.001

    # A tuple-selected long preamble relies on every possible sender following
    # the same adaptive wire contract. A single legacy source, controller, or
    # relay makes it unsafe even when the destination itself is current.
    if (
        (sf == 5 and is_bandwidth(250.0))
        or (sf == 6 and is_bandwidth(500.0))
    ):
        if not all_participants_support_adaptive_preamble:
            return None
        return RxpsTempProfile(8, 64)

    if sf == 5 and is_bandwidth(500.0):
        if not all_participants_support_adaptive_preamble:
            return None
        return RxpsTempProfile(8, 128)

    # These three tuples all have a 256 us symbol and were qualified with the
    # same 32-symbol receive-window assumption. Since 32 is sufficient, current
    # firmware keeps the normal 32-symbol wire preamble.
    if (
        (sf == 7 and is_bandwidth(500.0))
        or (sf == 6 and is_bandwidth(250.0))
        or (sf == 5 and is_bandwidth(125.0))
    ):
        return RxpsTempProfile(7, 32)

    if sf == 5 and is_bandwidth(62.5):
        return RxpsTempProfile(10, 16)

    # Unknown tuples remain continuous-RX rather than extrapolating beyond
    # qualified timing data.
    return None


def parse_hex_exact(value: str, size: int, label: str) -> bytes:
    value = value.strip().removeprefix("0x").removeprefix("0X")
    if not re.fullmatch(rf"[0-9A-Fa-f]{{{size * 2}}}", value):
        raise OtaError(f"{label} must be exactly {size * 2} hexadecimal characters")
    return bytes.fromhex(value)


def merkle_root(leaves: list[bytes]) -> bytes:
    if not leaves:
        raise OtaError("mOTA payload has no blocks")
    level = list(leaves)
    while len(level) > 1:
        next_level: list[bytes] = []
        for index in range(0, len(level), 2):
            if index + 1 == len(level):
                next_level.append(level[index])
            else:
                next_level.append(
                    hashlib.sha256(level[index] + level[index + 1]).digest()[:4]
                )
        level = next_level
    return level[0]


@lru_cache(maxsize=1)
def bootloader_library() -> ModuleType:
    """Reuse the repository's strict v3 reference validator, not a second codec."""
    path = Path(__file__).resolve().parents[1] / "mota" / "motalib.py"
    name = "_meshcore_lora_ota_motalib"
    spec = importlib.util.spec_from_file_location(name, path)
    if spec is None or spec.loader is None:
        raise OtaError(f"bootloader validator is unavailable: {path}")
    module = importlib.util.module_from_spec(spec)
    sys.modules[name] = module  # dataclasses resolves annotations through this registry
    try:
        spec.loader.exec_module(module)
    except (OSError, ImportError) as exc:
        sys.modules.pop(name, None)
        raise OtaError(f"cannot load bootloader validator: {exc}") from exc
    return module


def parse_bootloader_mota(blob: bytes, path: Path | None) -> MotaInfo:
    library = bootloader_library()
    try:
        parsed = library.parse_container(blob)
        problems = library.verify(parsed)
        if problems:
            raise ValueError("; ".join(problems))
    except ImportError as exc:
        raise BootloaderCryptoError(
            "bootloader signature verification requires Python cryptography; "
            f"the dependency could not load in {sys.executable}: {exc}"
        ) from exc
    except (ValueError, struct.error) as exc:
        raise OtaError(f"invalid bootloader mOTA: {exc}") from exc
    manifest = parsed.manifest
    return MotaInfo(
        path=path, blob=blob, flags=manifest.flags,
        target_id=manifest.target_id, fw_version=manifest.fw_version,
        image_size=manifest.image_size, payload_size=manifest.payload_size,
        block_size=manifest.block_size, merkle_root=manifest.merkle_root,
        image_hash=manifest.image_hash, codec_id=manifest.codec_id,
        hw_id=manifest.hw_id.rstrip(b"\0").decode("ascii"),
        base_hash=manifest.base_hash,
        payload_offset=len(blob) - len(MOTA_TRAILER) - manifest.payload_size,
        bootloader_storage=library.bootloader_caps_storage(parsed.payload),
    )


def parse_mota(blob: bytes, path: Path | None = None) -> MotaInfo:
    if len(blob) < 8 + MOTA_FIXED_MANIFEST_SIZE + len(MOTA_TRAILER):
        raise OtaError("mOTA is truncated")
    if blob[:4] != MOTA_MAGIC or blob[-5:] != MOTA_TRAILER:
        raise OtaError("not a MeshCore mOTA container")
    declared_size = struct.unpack_from("<I", blob, 4)[0]
    if declared_size != len(blob):
        raise OtaError(
            f"mOTA size field is {declared_size}, but the file is {len(blob)} bytes"
        )
    flags = blob[9]
    if blob[10] != 0x12:
        raise OtaError(f"unsupported mOTA hash algorithm 0x{blob[10]:02x}")
    if blob[8] == MOTA_BOOT_FORMAT_VERSION:
        return parse_bootloader_mota(blob, path)
    if blob[8] != MOTA_FORMAT_VERSION:
        raise OtaError(f"unsupported mOTA format version {blob[8]}")
    if flags & MOTA_FLAG_BOOTLOADER or flags & ~MOTA_KNOWN_FLAGS:
        raise OtaError("invalid flags in v2 application mOTA")

    target_id, fw_version, image_size, payload_size = struct.unpack_from("<IIII", blob, 11)
    block_size_log2 = blob[27]
    if block_size_log2 == 0 or block_size_log2 > 11:
        raise OtaError(
            f"invalid mOTA block size; firmware supports at most "
            f"{MOTA_MAX_BLOCK_SIZE} bytes"
        )
    block_size = 1 << block_size_log2
    root = blob[28:32]
    image_hash = blob[32:64]
    codec_id = blob[64]
    hw_id = blob[65:97].split(b"\0", 1)[0].decode("ascii", "replace")
    base_hash = blob[97:105]
    block_count = math.ceil(payload_size / block_size) if payload_size else 0
    leaves_offset = 8 + MOTA_FIXED_MANIFEST_SIZE
    payload_offset = leaves_offset + block_count * 4
    payload_end = payload_offset + payload_size
    if payload_end != len(blob) - len(MOTA_TRAILER):
        raise OtaError("mOTA manifest geometry does not match its file size")

    payload = blob[payload_offset:payload_end]
    calculated_leaves = [
        hashlib.sha256(payload[offset:offset + block_size]).digest()[:4]
        for offset in range(0, len(payload), block_size)
    ]
    stored_leaves = [
        blob[leaves_offset + index * 4:leaves_offset + (index + 1) * 4]
        for index in range(block_count)
    ]
    if calculated_leaves != stored_leaves:
        raise OtaError("mOTA block hashes do not match its payload")
    if merkle_root(calculated_leaves) != root:
        raise OtaError("mOTA Merkle root does not match its payload")
    if bool(flags & MOTA_FLAG_FULL):
        if codec_id != MOTA_CODEC_FULL:
            raise OtaError("full mOTA has a non-full codec")
        if image_size != payload_size:
            raise OtaError("full mOTA image and payload sizes differ")
        if hashlib.sha256(payload).digest() != image_hash:
            raise OtaError("full mOTA image hash does not match its payload")
        identity = parse_endf(payload)
        if identity.target_id and identity.target_id != target_id:
            raise OtaError("full mOTA manifest and firmware target IDs differ")
        if identity.fw_version and identity.fw_version != fw_version:
            raise OtaError("full mOTA manifest and firmware versions differ")
        if identity.hw_id and hw_id and identity.hw_id != hw_id:
            raise OtaError("full mOTA manifest and firmware hardware IDs differ")
    elif codec_id == MOTA_CODEC_FULL:
        raise OtaError("delta mOTA declares the full-image codec")

    return MotaInfo(
        path=path,
        blob=blob,
        flags=flags,
        target_id=target_id,
        fw_version=fw_version,
        image_size=image_size,
        payload_size=payload_size,
        block_size=block_size,
        merkle_root=root,
        image_hash=image_hash,
        codec_id=codec_id,
        hw_id=hw_id,
        base_hash=base_hash,
        payload_offset=payload_offset,
    )


def parse_endf(image: bytes) -> EndFInfo:
    if len(image) < ENDF_SIZE:
        raise OtaError("firmware image is too small to contain EndF")
    trailer = image[-ENDF_SIZE:]
    if trailer[:4] != ENDF_MAGIC:
        raise OtaError("firmware image has no EndF identity trailer")
    body = image[:-ENDF_SIZE]
    body_size = struct.unpack_from("<I", trailer, 4)[0]
    body_hash = trailer[8:16]
    if body_size != len(body):
        raise OtaError("firmware EndF body length is inconsistent")
    if hashlib.sha256(body).digest()[:8] != body_hash:
        raise OtaError("firmware EndF body hash is invalid")
    fw_version, target_id = struct.unpack_from("<II", trailer, 16)
    hw_id = trailer[24:56].split(b"\0", 1)[0].decode("ascii", "replace")
    return EndFInfo(image, body_hash, fw_version, target_id, hw_id)


def parse_intel_hex(raw: bytes) -> bytes:
    try:
        lines = raw.decode("ascii").splitlines()
    except UnicodeDecodeError as exc:
        raise OtaError("Intel HEX is not ASCII") from exc
    base = 0
    segments: list[tuple[int, bytes]] = []
    saw_eof = False
    for line_number, line in enumerate(lines, 1):
        line = line.strip()
        if not line:
            continue
        if not line.startswith(":"):
            raise OtaError(f"bad Intel HEX record on line {line_number}")
        try:
            record = bytes.fromhex(line[1:])
        except ValueError as exc:
            raise OtaError(f"bad Intel HEX digits on line {line_number}") from exc
        if len(record) < 5 or record[0] + 5 != len(record):
            raise OtaError(f"bad Intel HEX length on line {line_number}")
        if sum(record) & 0xFF:
            raise OtaError(f"bad Intel HEX checksum on line {line_number}")
        count = record[0]
        offset = (record[1] << 8) | record[2]
        record_type = record[3]
        data = record[4:4 + count]
        if record_type == 0:
            segments.append((base + offset, data))
        elif record_type == 1:
            saw_eof = True
            break
        elif record_type == 2 and len(data) == 2:
            base = int.from_bytes(data, "big") << 4
        elif record_type == 4 and len(data) == 2:
            base = int.from_bytes(data, "big") << 16
    if not saw_eof or not segments:
        raise OtaError("Intel HEX is missing data or its EOF record")
    lowest = min(address for address, _ in segments)
    highest = max(address + len(data) for address, data in segments)
    if highest - lowest > MAX_FIRMWARE_IMAGE_SIZE:
        raise OtaError("Intel HEX address span is unexpectedly large")
    image = bytearray(b"\xFF" * (highest - lowest))
    for address, data in segments:
        start = address - lowest
        image[start:start + len(data)] = data
    return bytes(image)


def read_bounded_file(path: Path, max_size: int, description: str) -> bytes:
    try:
        size = path.stat().st_size
    except OSError as exc:
        raise OtaError(f"cannot inspect {description} {path}: {exc}") from exc
    if size > max_size:
        raise OtaError(f"{description} is unexpectedly large: {path}")
    try:
        raw = path.read_bytes()
    except OSError as exc:
        raise OtaError(f"cannot read {description} {path}: {exc}") from exc
    # Check again after reading in case the file changed between stat and read.
    if len(raw) > max_size:
        raise OtaError(f"{description} is unexpectedly large: {path}")
    return raw


def read_firmware_file(path: Path) -> bytes:
    raw = read_bounded_file(path, MAX_FIRMWARE_IMAGE_SIZE, "firmware file")
    return parse_intel_hex(raw) if path.suffix.lower() == ".hex" else raw


def read_zip_member(archive: zipfile.ZipFile, member: zipfile.ZipInfo) -> bytes:
    if member.is_dir():
        raise OtaError(f"ZIP member is a directory: {member.filename}")
    if member.file_size > MAX_ARCHIVE_MEMBER_SIZE:
        raise OtaError(f"ZIP member is unexpectedly large: {member.filename}")
    try:
        return archive.read(member)
    except (OSError, RuntimeError, zipfile.BadZipFile) as exc:
        raise OtaError(f"cannot read ZIP member {member.filename}: {exc}") from exc


def upkr_capable(target: TargetInfo) -> bool:
    return (target.platform == "nrf52" and bool(target.hw_id)
            and (target.target_id not in GP_TARGET_IDS
                 or (target.target_id, target.hw_id) in SD06_TARGETS)
            and (target.bootloader_abi or 0) >= MOTA_FORMAT_VERSION
            and bool((target.bootloader_codecs or 0) & (1 << MOTA_CODEC_IN_PLACE_UPKR)))


def compatible_mota(info: MotaInfo, target: TargetInfo) -> tuple[bool, str]:
    if info.is_bootloader:
        if target.platform != "nrf52" or target.boot_target_id is None:
            return False, "destination has no verified `ota bootloader status` capability"
        if info.target_id != target.boot_target_id or info.hw_id != target.boot_hw_id:
            return False, (
                f"bootloader target {info.target_id:08X} hw={info.hw_id}, need "
                f"{target.boot_target_id:08X} hw={target.boot_hw_id}"
            )
        if target.bootloader_abi is None or target.bootloader_abi < 3:
            return False, "bootloader self-update requires installed ABI 3 or newer"
        if (target.bootloader_codecs or 0) & 0x5 != 0x5:
            return False, "bootloader self-update requires FULL|INPLACE codecs 0x5"
        adaptive_bootloader = target.boot_hw_id in (
            "NRF_BL_239A0029_3401_AUTO_DFU", "NRF_BL_239A0029_4631_AUTO_DFU",
        )
        internal_rak_bootloader = target.boot_hw_id in (
            "NRF_BL_239A0029_3401_DFU", "NRF_BL_239A0029_4631_DFU",
        )
        internal_tracker = target.boot_hw_id in ("NRF_BL_28860057_X1INT_DFU", "NRF_BL_28860057_T1KE_DFU")
        expected_storage = (0x0A if internal_rak_bootloader or internal_tracker else 0x1E if adaptive_bootloader else
                            0x09 if target.nrf_sd else 0x0E if target.nrf_qspi else 0x0A)
        if (
            target.boot_storage != expected_storage
            or info.bootloader_storage != expected_storage
        ):
            return False, "bootloader package and installed capabilities differ"
        if info.block_size > target.max_block_size:
            return False, f"bootloader block exceeds destination maxblk:{target.max_block_size}"
        return True, ""
    if info.target_id != target.target_id:
        return False, f"target {info.target_id:08X}, need {target.target_id:08X}"
    upkr = info.codec_id == MOTA_CODEC_IN_PLACE_UPKR
    if upkr and (not upkr_capable(target) or (info.flags & ~MOTA_FLAG_SIGNED) != 0 or info.hw_id != target.hw_id):
        return False, "Upkr requires a delta for a matching nRF52 receiver advertising codec 3"
    if info.target_id in GP_TARGET_IDS and (
        (info.target_id, info.hw_id) not in GP_PROFILES or info.hw_id != target.hw_id
        or target.platform != "nrf52" or target.nrf_external
        or info.is_full or (not upkr and info.codec_id != MOTA_CODEC_IN_PLACE)
        or info.image_size > sd06_profiles.app_limit(SD06_TARGETS.get((info.target_id, info.hw_id), 37))
    ):
        return False, "GP24/GP37 needs a matching internal delta within the board's application size limit including EndF"
    if info.hw_id and target.hw_id and info.hw_id != target.hw_id:
        return False, f"hardware {info.hw_id!r}, destination is {target.hw_id!r}"
    if info.block_size > target.max_block_size:
        return False, (
            f"block size {info.block_size} bytes exceeds destination "
            f"maxblk:{target.max_block_size}"
        )
    if info.is_full:
        if target.platform == "nrf52" and not target.nrf_external:
            return False, "internal-flash nRF52 accepts only an in-place delta"
    else:
        if info.base_hash != target.base_hash:
            return False, (
                f"base {info.base_hash.hex().upper()}, target runs "
                f"{target.base_hash.hex().upper()}"
            )
        expected_codec = (
            MOTA_CODEC_IN_PLACE if target.platform == "nrf52" else MOTA_CODEC_SEQUENTIAL
        )
        if not upkr and info.codec_id != expected_codec:
            return False, f"codec {info.codec_id}, need {expected_codec} for {target.platform}"
    if target.platform == "nrf52":
        version = target.bootloader_version or "unknown version"
        if (
            target.bootloader_abi is not None
            and target.bootloader_abi < MOTA_FORMAT_VERSION
        ):
            return False, (
                f"bootloader {version} ABI {target.bootloader_abi} cannot "
                f"apply mOTA format {MOTA_FORMAT_VERSION}; install an "
                "exact-board OTAFIX bootloader with current mOTA support"
            )
        if (
            target.bootloader_codecs is not None
            and not target.bootloader_codecs & (1 << info.codec_id)
        ):
            return False, (
                f"bootloader {version} codec mask "
                f"0x{target.bootloader_codecs:X} does not support codec "
                f"{info.codec_id}; install an exact-board OTAFIX bootloader "
                "with the required codec support"
            )
    return True, ""


def select_mota_from_zip(
    archive: zipfile.ZipFile,
    target: TargetInfo,
    requested_member: str | None,
    *,
    package_kind: str = "application",
) -> tuple[MotaInfo, str] | None:
    candidates: list[tuple[MotaInfo, str]] = []
    rejected: list[str] = []
    for member in archive.infolist():
        if not member.filename.lower().endswith(".mota"):
            continue
        if requested_member and member.filename != requested_member:
            continue
        try:
            info = parse_mota(read_zip_member(archive, member))
            if info.is_bootloader != (package_kind == "bootloader"):
                rejected.append(f"{member.filename}: different update type; select it explicitly")
                continue
            good, reason = compatible_mota(info, target)
            if good:
                candidates.append((info, member.filename))
            else:
                rejected.append(f"{member.filename}: {reason}")
        except (OtaError, zipfile.BadZipFile) as exc:
            rejected.append(f"{member.filename}: {exc}")
    if not candidates:
        if package_kind == "bootloader" or (
            requested_member and requested_member.lower().endswith(".mota")
        ):
            details = "; ".join(rejected) or "member not found"
            raise OtaError(f"requested ZIP mOTA is unusable: {details}")
        return None

    # Prefer the newest version. For an equal version, prefer a matching delta
    # because it transfers much faster; retain deterministic archive ordering.
    candidates.sort(
        key=lambda item: (item[0].fw_version, not item[0].is_full), reverse=True
    )
    best_version = candidates[0][0].fw_version
    best_is_full = candidates[0][0].is_full
    equally_ranked = [
        item for item in candidates
        if item[0].fw_version == best_version and item[0].is_full == best_is_full
    ]
    distinct = {item[0].manifest_id for item in equally_ranked}
    if len(distinct) > 1 and not requested_member:
        names = ", ".join(item[1] for item in equally_ranked)
        raise OtaError(
            "ZIP contains multiple equally suitable mOTAs; select one with "
            f"--zip-member: {names}"
        )
    return candidates[0]


def select_firmware_from_zip(
    archive: zipfile.ZipFile,
    target_id: int,
    requested_member: str | None,
) -> tuple[EndFInfo, str]:
    candidates: list[tuple[EndFInfo, str]] = []
    failures: list[str] = []
    for member in archive.infolist():
        suffix = Path(member.filename).suffix.lower()
        if suffix not in (".bin", ".hex"):
            continue
        if requested_member and member.filename != requested_member:
            continue
        try:
            raw = read_zip_member(archive, member)
            image = parse_intel_hex(raw) if suffix == ".hex" else raw
            identity = parse_endf(image)
            if identity.target_id == target_id:
                candidates.append((identity, member.filename))
            else:
                failures.append(
                    f"{member.filename}: target {identity.target_id:08X}"
                )
        except OtaError as exc:
            failures.append(f"{member.filename}: {exc}")
    if not candidates:
        detail = "; ".join(failures[:6]) or "no .bin/.hex with a valid EndF"
        raise OtaError(
            f"ZIP has no firmware image for target {target_id:08X} ({detail})"
        )
    by_hash: dict[bytes, tuple[EndFInfo, str]] = {
        hashlib.sha256(item[0].image).digest(): item for item in candidates
    }
    if len(by_hash) > 1 and not requested_member:
        names = ", ".join(item[1] for item in candidates)
        raise OtaError(
            "ZIP contains multiple different matching firmware images; select one "
            f"with --zip-member: {names}"
        )
    return next(iter(by_hash.values()))


def parse_base_image(image: bytes) -> EndFInfo:
    """A combined installer has a second, transport-only EndF after the running app."""
    try:
        return parse_endf(bootloader_library().permanent_application(image))
    except ValueError as exc:
        raise OtaError(str(exc)) from exc


def load_base_image(path: Path, target: TargetInfo) -> EndFInfo:
    suffix = path.suffix.lower()
    if suffix == ".mota":
        info = parse_mota(
            read_bounded_file(path, MAX_ARCHIVE_MEMBER_SIZE, "mOTA file"), path
        )
        if info.is_bootloader or not info.is_full:
            raise OtaError("--base mOTA must be a full application-image container")
        identity = parse_base_image(info.payload)
    elif suffix == ".zip":
        identities: list[tuple[EndFInfo, str]] = []
        try:
            with zipfile.ZipFile(path) as archive:
                for member in archive.infolist():
                    suffix = Path(member.filename).suffix.lower()
                    try:
                        if suffix == ".mota":
                            candidate = parse_mota(read_zip_member(archive, member))
                            if candidate.is_bootloader or not candidate.is_full:
                                continue
                            candidate_identity = parse_base_image(candidate.payload)
                        elif suffix in (".bin", ".hex"):
                            raw = read_zip_member(archive, member)
                            image = parse_intel_hex(raw) if suffix == ".hex" else raw
                            candidate_identity = parse_base_image(image)
                        else:
                            continue
                    except OtaError:
                        continue
                    if candidate_identity.target_id == target.target_id:
                        identities.append((candidate_identity, member.filename))
        except zipfile.BadZipFile as exc:
            raise OtaError(f"invalid base ZIP archive: {path}") from exc
        matching = [
            item for item in identities if item[0].body_hash == target.base_hash
        ]
        if not matching:
            found = ", ".join(
                f"{name}={identity.body_hash.hex().upper()}"
                for identity, name in identities[:6]
            ) or "no valid matching-target firmware"
            raise OtaError(
                "base ZIP does not contain the firmware currently running on the "
                f"destination ({found})"
            )
        distinct = {hashlib.sha256(item[0].image).digest() for item in matching}
        if len(distinct) > 1:
            names = ", ".join(item[1] for item in matching)
            raise OtaError(
                "base ZIP contains multiple different images with the running body "
                f"hash; pass an exact .bin/.hex/full.mota instead ({names})"
            )
        identity = matching[0][0]
    elif suffix in (".bin", ".hex"):
        identity = parse_base_image(read_firmware_file(path))
    else:
        raise OtaError("--base must be a .bin, .hex, .zip, or full .mota")
    if identity.target_id != target.target_id:
        raise OtaError(
            f"base target is {identity.target_id:08X}, destination is "
            f"{target.target_id:08X}"
        )
    if identity.hw_id and target.hw_id and identity.hw_id != target.hw_id:
        raise OtaError(
            f"base hardware is {identity.hw_id!r}, destination is {target.hw_id!r}"
        )
    running_version = (
        parse_version(target.current_version) if target.current_version else None
    )
    if running_version is not None and identity.fw_version != running_version:
        raise OtaError(
            f"base firmware is {format_version(identity.fw_version)}, destination "
            f"reports {target.current_version}"
        )
    if identity.body_hash != target.base_hash:
        raise OtaError(
            "base image is not the firmware currently running on the destination: "
            f"file={identity.body_hash.hex().upper()} "
            f"node={target.base_hash.hex().upper()}"
        )
    return identity


def redact_text(value: str, sensitive_values: tuple[str, ...] = ()) -> str:
    sensitive = sorted(
        {item for item in sensitive_values if item},
        key=len,
        reverse=True,
    )
    if not sensitive:
        return value
    # Replace all secrets in one pass. Sequential str.replace() calls can
    # expose the suffix of a longer password when another password is its
    # prefix, and can accidentally rewrite the redaction marker itself.
    pattern = re.compile("|".join(re.escape(item) for item in sensitive))
    return pattern.sub("<REDACTED>", value)


def _debug_text(
    value: str | bytes | bytearray | memoryview | None,
    sensitive_values: tuple[str, ...] = (),
) -> str:
    if value is None:
        return "<empty>"
    if not isinstance(value, str):
        value = bytes(value).decode("utf-8", "replace")
    return redact_text(value, sensitive_values).rstrip() or "<empty>"


def debug_stream(
    label: str,
    value: str | bytes | bytearray | memoryview | None,
    sensitive_values: tuple[str, ...] = (),
) -> None:
    if not DEBUG:
        return
    print(f"[debug] {label}:")
    print(_debug_text(value, sensitive_values))


def meshcli_sensitive_values(commands: list[str]) -> tuple[str, ...]:
    return tuple(
        commands[index + 2]
        for index, token in enumerate(commands)
        if token == "login" and index + 2 < len(commands)
    )


def redact_meshcli_commands(commands: list[str]) -> list[str]:
    """Return a printable copy with every remote-admin password removed."""
    redacted = list(commands)
    for index, token in enumerate(commands):
        # Controller command chains encode login as three consecutive tokens:
        # login, target, password. Redact from the original list so a target or
        # command literally named "login" cannot hide a later real password.
        if token == "login" and index + 2 < len(redacted):
            redacted[index + 2] = "<REDACTED>"
    return redacted


def run_checked(
    command: list[str],
    *,
    label: str,
    timeout: float | None = None,
    sensitive_values: tuple[str, ...] = (),
) -> subprocess.CompletedProcess[str]:
    print(f"[run] {label}")
    if DEBUG:
        printable_command = [
            redact_text(token, sensitive_values) for token in command
        ]
        print(f"[debug] command: {shlex.join(printable_command)}")
        print(f"[debug] timeout: {timeout if timeout is not None else 'none'}")
    try:
        result = subprocess.run(
            command,
            text=True,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            timeout=timeout,
            check=False,
        )
    except FileNotFoundError as exc:
        raise OtaError(f"required command was not found: {command[0]}") from exc
    except subprocess.TimeoutExpired as exc:
        if DEBUG:
            print("[debug] timed out")
            debug_stream("partial stdout", exc.stdout, sensitive_values)
            debug_stream("partial stderr", exc.stderr, sensitive_values)
        raise OtaError(f"timed out while running {label}") from exc
    if DEBUG:
        print(f"[debug] exit code: {result.returncode}")
        debug_stream("stdout", result.stdout, sensitive_values)
        debug_stream("stderr", result.stderr, sensitive_values)
    if result.returncode != 0:
        detail = redact_text(
            (result.stderr or result.stdout).strip(), sensitive_values
        )
        raise OtaError(f"{label} failed: {detail or f'exit {result.returncode}'}")
    return result


def verify_with_motatool(
    motatool: str, package: Path, public_key: Path | None
) -> None:
    command = [motatool, "verify", str(package)]
    if public_key:
        command.extend(["--pub", str(public_key)])
    result = run_checked(command, label=f"verify {package.name}", timeout=120)
    print(result.stdout.strip())


def adaptive_rak_qspi_kib(
    target: TargetInfo, base: EndFInfo, new: EndFInfo,
) -> int | None:
    """Only use the actual external store selected by this receiver."""
    if not target.nrf_qspi or target.nrf_sd or target.platform != "nrf52":
        return None
    if (target.target_id, target.hw_id) not in {
        (0x05F5FFAE, "RAK4631"), (0xAF0B81DD, "RAK_3401"),
        (0x04C34A4B, "MeshTracker_X1"), (0xE87DA657, "MeshTracker_X1"),
        (0x7B071FA0, "t1000e"), (0x612212DD, "t1000e"), (0x8226163D, "t1000e"),
    }:
        return None
    for identity in (base, new):
        if (identity.target_id, identity.hw_id) != (target.target_id, target.hw_id):
            return None
        # Preserve legacy handling. motatool validates both complete records.
        layout = identity.image[-ENDF_SIZE - 24:-ENDF_SIZE]
        if not layout.startswith(b"mOTALay1\x01") or not layout[9] & 0x20:
            return None
    stores = re.findall(r"\bQSPI store:([1-9][0-9]{0,4})K\b", target.self_status)
    if (len(stores) != 1 or "bootloader: QSPI apply OK" not in target.self_status
            or target.self_status.count("QSPI store:") != 1):
        return None
    return int(stores[0])


def gp37_image_spills(image: bytes) -> tuple[int, ...]:
    """Both applications must agree on the handoff layout, even for a small delta."""
    markers = (b"MCRFPK04", b"MCRFPK05", b"MCRFPK06", b"MCRFLR20")
    active = tuple(marker for marker in markers if marker in image)
    return {
        (): GP37_RECOVERY_SPILLS,
        (b"MCRFPK04",): (GP37_PACKED_SPILLS[0],),
        (b"MCRFPK05",): (GP37_PACKED_SPILLS[1],),
        (b"MCRFPK06",): (GP37_PACKED_SPILLS[1],),
        (b"MCRFLR20",): GP37_RETAINED_SPILLS,
    }.get(active, ())


def preapp_spill_eligible(target: TargetInfo, base: EndFInfo, new: EndFInfo) -> bool:
    """The dedicated image pair identifies the profile. Availability still requires live proof."""
    profile = GP_PROFILES.get((target.target_id, target.hw_id))
    if (target.platform != "nrf52" or target.nrf_external or
            base.body_hash != target.base_hash or profile is None):
        return False
    library = bootloader_library()
    pages = SD06_TARGETS.get((target.target_id, target.hw_id), 37)
    expected = library.Nrf52Layout((pages + 1) * 4096, 0xED000, 0xED000, library.NRF52_LAYOUT_FLAG_HYBRID_RAM)
    for identity in (base, new):
        if (identity.target_id, identity.hw_id) != (target.target_id, target.hw_id):
            return False
        if (len(identity.image) > sd06_profiles.app_limit(pages) or
                library.parse_nrf52_layout(identity.image) != expected or
                profile[0] not in identity.image[:-ENDF_SIZE - library.NRF52_LAYOUT_LEN]):
            return False
    if profile[1] == NRF52_GP37_PREAPP_SPILL:
        sd06 = (target.target_id, target.hw_id) in SD06_TARGETS
        if any((b"MCRFPK06" in image.image[:-ENDF_SIZE - library.NRF52_LAYOUT_LEN]) != sd06
               for image in (base, new)):
            return False
        spills = gp37_image_spills(base.image)
        if not spills or spills != gp37_image_spills(new.image):
            return False
        if not sd06 and spills[0] in GP37_PACKED_SPILLS and target.hw_id not in ("RAK_3401", "Heltec_t096"):
            return False
    return True


def live_staging_spill(reply: str, *, allowed_preapp: int | tuple[int, ...] = 0) -> tuple[int, int] | None:
    """Return only exact, supported nonzero estimates for a retry."""
    match = re.fullmatch(
        r"(?:>[ \t]*)?OTA[ \t]+RAM:[ \t]+hybrid=1[ \t]+abi=1[ \t]+record=72"
        r"[ \t]+arena=65536[ \t]+spill=([1-9][0-9]{0,4})"
        rf"(?:[ \t]+preapp=({NRF52_PACKED_SPILL}|{NRF52_PREAPP_SPILL}|{NRF52_GP37_PREAPP_SPILL}|155648)"
        rf"(?:[ \t]+lowram=({NRF52_LOW_RAM}))?)?",
        reply.strip(), re.IGNORECASE | re.ASCII,
    )
    if not match or int(match[1]) not in range(4096, 32769, 4096):
        return None
    # motatool accepts the combined capacity. Never infer retained RAM from
    # the app marker alone or accept a combined value as a flash page count.
    preapp = int(match[2] or 0) + int(match[3] or 0)
    allowed = (allowed_preapp,) if isinstance(allowed_preapp, int) else allowed_preapp
    if preapp and (preapp not in allowed or int(match[1]) < 8192):
        return None
    return int(match[1]), preapp


def gp37_spill_required(info: MotaInfo) -> int:
    """Read the signed detools header of an already built GP37 delta.

    The workspace, including both rewrite pages, is part of the patch.
    A same-size estimate in ota self cannot prove this package fits.
    """
    if (info.target_id, info.hw_id) not in GP37_TARGETS:
        return 0
    header = iter(info.blob[info.payload_offset:info.payload_offset + min(16, info.payload_size)])
    upkr = info.codec_id == MOTA_CODEC_IN_PLACE_UPKR and (info.target_id, info.hw_id) in SD06_TARGETS
    if (info.is_full or (not upkr and info.codec_id != MOTA_CODEC_IN_PLACE)
            or info.payload_offset > 4096 or next(header, None) != 0x12):
        raise OtaError("GP37 requires an in-place delta with one metadata page")

    def size() -> int:
        # detools uses six value bits and a sign bit in the first byte.
        # Every positive size in this profile fits in three bytes.
        byte = next(header, -1)
        if byte & 0x40:
            raise OtaError("Invalid GP37 patch size")
        value = byte & 0x3F
        for shift in (6, 13):
            if not byte & 0x80:
                return value
            byte = next(header, -1)
            value |= (byte & 0x7F) << shift
        if byte & 0x80:
            raise OtaError("Invalid GP37 patch size")
        return value

    memory, segment, shift, old, new = (size() for _ in range(5))
    minimum = (max(old + 8192, new) + 4095) & ~4095
    pages = SD06_TARGETS.get((info.target_id, info.hw_id), 37)
    available = 0xED000 - (pages + 1) * 4096 - memory
    if (segment != 4096 or memory % 4096 or shift < 8192 or shift % 4096
            or not 0 < old <= min(sd06_profiles.app_limit(pages), memory - shift)
            or not 0 < new <= min(sd06_profiles.app_limit(pages), memory) or new != info.image_size
            or available < 4096):
        raise OtaError("Invalid GP37 in-place geometry")
    required = max(0, len(info.blob) - available - 65536)
    if required and memory != minimum:
        raise OtaError("GP37 spill requires the minimum in-place workspace")
    return required


def check_gp37_spill(required: int, reply: str) -> None:
    estimate = live_staging_spill(reply, allowed_preapp=GP37_SPILLS)
    if not estimate or required > sum(estimate):
        raise OtaError("GP37 package exceeds the staging space confirmed by live ota ram")


def build_mota_checked(
    command: list[str], timeout: float, read_ram: Callable[[], str] | None,
    *, allowed_preapp: int | tuple[int, ...] = 0,
) -> subprocess.CompletedProcess[str]:
    """Ask for a live estimate only if the ordinary hybrid package cannot fit."""
    try:
        return run_checked(command, label="build mOTA", timeout=timeout)
    except OtaError as exc:
        if (read_ram is None or "--settings-spill" in command or "--preapp-spill" in command or
                HYBRID_CAPACITY_ERROR not in str(exc)):
            raise
        estimate = live_staging_spill(read_ram(), allowed_preapp=allowed_preapp)
        if not estimate:
            raise
        spill, preapp = estimate
        extra = ["--settings-spill", str(spill)]
        # GP37 may still have S140 installed. Prefer the ordinary settings
        # spill when sufficient, even if the receiver permits lending.
        if preapp and allowed_preapp != NRF52_PREAPP_SPILL:
            try:
                return run_checked(command + extra,
                                   label="build mOTA with live settings estimate", timeout=timeout)
            except OtaError as retry_error:
                if HYBRID_CAPACITY_ERROR not in str(retry_error):
                    raise
        if preapp:
            extra.extend(["--preapp-spill", str(preapp)])
        total = spill + preapp
        print(f"[destination] estimated additional internal staging: {total} bytes")
        return run_checked(command + extra,
                           label="build mOTA with live settings estimate", timeout=timeout)


def prepare_package(
    args: argparse.Namespace,
    target: TargetInfo,
    work_dir: Path,
    read_ram: Callable[[], str] | None = None,
) -> tuple[Path, MotaInfo, bytes | None]:
    source = args.package.resolve()
    if not source.is_file():
        raise OtaError(f"package does not exist: {source}")
    package_kind = getattr(args, "package_kind", None) or inspect_package_kind(
        source, args.zip_member
    )
    require_package_action(args, package_kind == "bootloader")
    served_dir = work_dir / "served"
    served_dir.mkdir(parents=True, exist_ok=False)
    selected: MotaInfo | None = None
    selected_blob: bytes | None = None
    new_identity: EndFInfo | None = None

    if source.suffix.lower() == ".mota":
        selected_blob = read_bounded_file(
            source, MAX_ARCHIVE_MEMBER_SIZE, "mOTA file"
        )
        selected = parse_mota(selected_blob, source)
    elif source.suffix.lower() == ".zip":
        try:
            with zipfile.ZipFile(source) as archive:
                mota_member = select_mota_from_zip(
                    archive, target, args.zip_member,
                    package_kind=package_kind,
                )
                if mota_member is not None:
                    selected, member_name = mota_member
                    selected_blob = selected.blob
                    print(f"[package] selected {member_name} from {source.name}")
                else:
                    new_identity, member_name = select_firmware_from_zip(
                        archive, target.target_id, args.zip_member
                    )
                    print(f"[package] selected raw firmware {member_name}")
        except zipfile.BadZipFile as exc:
            raise OtaError(f"invalid ZIP archive: {source}") from exc
    else:
        raise OtaError("PACKAGE must be a .mota or .zip file")

    upkr = getattr(args, "upkr", False)
    if upkr and (selected is not None or not upkr_capable(target) or not args.base):
        raise OtaError("--upkr requires raw firmware, --base and an nRF52 receiver advertising codec 3")
    preapp_spill = getattr(args, "preapp_spill", 0)
    profile = GP_PROFILES.get((target.target_id, target.hw_id))
    if preapp_spill and (
        selected is not None or target.platform != "nrf52" or target.nrf_external or
        not profile or (preapp_spill != profile[1] and profile[1] != NRF52_GP37_PREAPP_SPILL) or
        getattr(args, "settings_spill", 0) not in range(8192, 32769, 4096)
    ):
        raise OtaError("--preapp-spill requires a matching GP24/GP37 internal nRF52 delta build and "
                       "--settings-spill of 8192 to 32768 bytes in whole pages")
    if selected is not None:
        if selected.is_bootloader != (package_kind == "bootloader"):
            raise OtaError("package type changed after preflight; restart with the intended input")
        require_package_action(args, selected.is_bootloader)
        good, reason = compatible_mota(selected, target)
        if not good:
            raise OtaError(f"package is not installable on {target.name}: {reason}")
        required = gp37_spill_required(selected)
        if required:
            check_gp37_spill(required, read_ram() if read_ram else "")
        output = served_dir / f"{selected.manifest_id.lower()}.mota"
        output.write_bytes(selected_blob if selected_blob is not None else selected.blob)
        selected = parse_mota(
            read_bounded_file(output, MAX_ARCHIVE_MEMBER_SIZE, "mOTA file"), output
        )
    else:
        if new_identity is None:
            raise OtaError("could not obtain firmware from the input package")
        new_image = work_dir / "new-firmware.bin"
        new_image.write_bytes(new_identity.image)
        output = served_dir / "update.mota"
        command = [
            args.motatool,
            "build",
            "--fw",
            str(new_image),
            "--block-size",
            str(target.max_block_size),
            "--out",
            str(output),
        ]
        allowed_preapp = 0
        if target.platform == "nrf52" and (
            not target.nrf_external or args.base is not None
        ):
            if args.base is None:
                raise OtaError(
                    "this nRF52 ZIP contains raw firmware, not a ready delta mOTA; "
                    "provide the exact running image with --base"
                )
            base = load_base_image(args.base.resolve(), target)
            if target.target_id in GP_TARGET_IDS:
                if not profile or not preapp_spill_eligible(target, base, new_identity):
                    raise OtaError("GP24/GP37 requires matching paired "
                                   "internal hybrid images matching the S140 application base and size limit including EndF")
                allowed_preapp = profile[1]
                if profile[1] == NRF52_GP37_PREAPP_SPILL:
                    allowed_preapp = gp37_image_spills(base.image)
                    pages = SD06_TARGETS.get((target.target_id, target.hw_id))
                    if pages and all(img.image[:-ENDF_SIZE - 24].endswith(sd06_profiles.REMOVAL)
                                     for img in (base, new_identity)):
                        allowed_preapp += ((pages + 5) * 4096,)
                if preapp_spill and profile[1] == NRF52_GP37_PREAPP_SPILL and (
                    read_ram is None or live_staging_spill(read_ram(), allowed_preapp=allowed_preapp)
                    != (args.settings_spill, preapp_spill)
                ):
                    raise OtaError("GP37 requires matching spill and preapp values from live ota ram")
            base_image = work_dir / "base-firmware.bin"
            base_image.write_bytes(base.image)
            command.extend([
                "--base",
                str(base_image),
                "--patch-type",
                "in-place-upkr" if upkr else "in-place",
            ])
            # Let motatool size the workspace from both authenticated layout
            # records and validate the application/staging bounds. Images
            # without those records retain motatool's conservative fallback.
            qspi_kib = adaptive_rak_qspi_kib(target, base, new_identity)
            if qspi_kib is not None:
                command.extend(["--rak-qspi-kib", str(qspi_kib)])
            if args.inplace_memory is not None:
                command.extend(["--inplace-memory", args.inplace_memory])
            if getattr(args, "settings_spill", 0):
                if target.nrf_external:
                    raise OtaError("settings spill applies only to internal staging")
                command.extend(["--settings-spill", str(args.settings_spill)])
            if preapp_spill:
                command.extend(["--preapp-spill", str(preapp_spill)])
        if args.sign_key:
            command.extend(["--sign", str(args.sign_key.resolve())])
        result = build_mota_checked(
            command, args.package_build_timeout, None if target.nrf_external else read_ram,
            allowed_preapp=allowed_preapp,
        )
        print(result.stdout.strip())
        selected = parse_mota(
            read_bounded_file(output, MAX_ARCHIVE_MEMBER_SIZE, "mOTA file"), output
        )
        good, reason = compatible_mota(selected, target)
        if not good:
            raise OtaError(f"newly built package is not installable: {reason}")

    verify_with_motatool(args.motatool, output, args.public_key)
    expected_body_hash: bytes | None = None
    if selected.is_full and not selected.is_bootloader:
        try:
            expected_body_hash = parse_base_image(selected.payload).body_hash
        except OtaError:
            pass
    elif new_identity is not None:
        expected_body_hash = parse_base_image(new_identity.image).body_hash
    return output, selected, expected_body_hash


def json_objects(text: str) -> list[dict]:
    decoder = json.JSONDecoder()
    objects: list[dict] = []
    offset = 0
    while offset < len(text):
        start = text.find("{", offset)
        if start < 0:
            break
        try:
            value, end = decoder.raw_decode(text[start:])
        except json.JSONDecodeError:
            offset = start + 1
            continue
        if isinstance(value, dict):
            objects.append(value)
        offset = start + end
    return objects


def reply_matches_command(command_text: str, reply: str) -> bool:
    """Reject unrelated queued CLI messages before treating one as a reply."""
    command = command_text.strip().lower()
    text = reply.strip()
    lowered = text.lower()
    if not text:
        return False
    is_unknown = lowered.startswith(("unknown command", "command not found"))
    is_error = bool(re.match(r"^(?:err(?:or)?\b|\(err)", lowered))
    needs_temp = lowered.startswith("lora ota needs temp radio")
    if command == "ota status":
        return text.startswith("OTA |") or "not included" in lowered or is_unknown
    if command in ("ota bootloader", "ota bootloader status"):
        return (
            text.startswith("BL board=")
            or lowered.startswith("bootloader update unavailable:")
            or is_unknown
            or needs_temp
            or (is_error and "bootloader" in lowered)
        )
    if command == "ota self":
        return (
            lowered.startswith("self ")
            or is_unknown
            or (is_error and ("endf" in lowered or "ota" in lowered))
        )
    if command == "ota stats":
        return text.startswith("OTA | fw ") or is_unknown or needs_temp
    if command == "ota config":
        return (
            lowered.startswith("ota config:") or is_unknown or is_error
            or re.search(r"\bota (?:is )?not included\b", lowered) is not None
        )
    if command.startswith("ota config hops "):
        return lowered.startswith("ok ota reach = ") or is_unknown or is_error
    if command == "get bootloader.ver":
        try:
            parse_bootloader_version_reply(text)
            return True
        except OtaError:
            return False
    if command == "ota ls":
        return (
            text.startswith("Updates ")
            or text.startswith("No updates ")
            or is_unknown
            or needs_temp
            or (is_error and ("update" in lowered or "page" in lowered))
        )
    if command.startswith("ota pull "):
        return (
            lowered.startswith((
                "ok pulling ", "ok resuming ", "usage: ota pull",
                "choose a destination",
            ))
            or is_unknown
            or needs_temp
            or (
                is_error
                and any(
                    word in lowered
                    for word in (
                        "update", "destination", "pull", "fetch", "busy",
                        "folder", "slot", "codec", "bootloader", "apply",
                        "rescue", "endf", "storage",
                    )
                )
            )
        )
    if command == "ota cancel":
        # Current persistent stores can report that the manager/RAM session
        # was dropped but durable media invalidation failed. Treat that as the
        # command's reply so callers surface the real rejection instead of
        # waiting through reply-timeout retries for an impossible OK.
        return (
            lowered.startswith("ok dropped ")
            or (is_error and "persistent ota slot" in lowered)
            or is_unknown
            or needs_temp
        )
    if command == "ota install":
        return (
            lowered.startswith(("ok |", "err |"))
            or is_unknown
            or needs_temp
            or (
                is_error
                and any(
                    word in lowered
                    for word in ("update", "fetch", "apply", "archive", "signature")
                )
            )
        )
    if command.startswith("tempradio "):
        return (
            lowered.startswith("ok - temp params ")
            or is_unknown
            or (is_error and ("param" in lowered or "radio" in lowered))
        )
    if command == "ver":
        return extract_reply_version(text) is not None or is_unknown
    return True


def extract_reply_version(reply: str) -> int | None:
    match = re.search(r"\b[vV]?(\d+\.\d+\.\d+(?:\.\d+)?)\b", reply)
    return parse_version(match.group(1)) if match else None


def parse_bootloader_version_reply(
    reply: str,
) -> tuple[str | None, str | None]:
    """Return platform/version, or no platform for legacy firmware."""
    text = reply.strip()
    version_match = re.fullmatch(r">\s*(\S+(?:[ \t]+\(base\))?)", text)
    if version_match:
        version = version_match.group(1)
        # Older getters use this generic response for an unknown config key;
        # it is neither a bootloader version nor evidence of the platform.
        if version.lower() == "unsupported":
            return None, None
        return "nrf52", None if version.lower() == "unknown" else version
    if re.fullmatch(r"err(?:or)?:\s*unsupported", text, re.IGNORECASE):
        return "esp32", None
    if re.match(
        r"^(?:err(?:or)?[: ,]\s*)?(?:unknown (?:command|config)\b|command not found\b)",
        text, re.IGNORECASE,
    ):
        return None, None
    raise OtaError(
        "could not interpret destination `get bootloader.ver` reply: "
        f"{reply}"
    )


class PersistentMeshcliSession:
    """Run meshcli scripts over one long-lived Companion connection."""

    def __init__(self, command: list[str]):
        self.command = command
        self.process: subprocess.Popen[bytes] | None = None
        self.output_queue: queue.Queue[bytes | None] = queue.Queue()
        self.pending = bytearray()
        self.reader_thread: threading.Thread | None = None
        self.announced = False

    @staticmethod
    def _read_output(
        stream,
        output_queue: queue.Queue[bytes | None],
    ) -> None:
        try:
            while True:
                chunk = os.read(stream.fileno(), 4096)
                if not chunk:
                    break
                output_queue.put(chunk)
        except OSError:
            pass
        finally:
            output_queue.put(None)

    def _start(self) -> None:
        self.close()
        self.output_queue = queue.Queue()
        self.pending = bytearray()
        launch_command = [*self.command, "-C", "-i"]
        if DEBUG:
            print(
                "[debug] persistent meshcli launch: "
                f"{shlex.join(launch_command)}"
            )
        try:
            self.process = subprocess.Popen(
                launch_command,
                stdin=subprocess.PIPE,
                stdout=subprocess.PIPE,
                stderr=subprocess.STDOUT,
                bufsize=0,
            )
        except OSError as exc:
            raise OtaError(
                f"could not start persistent meshcli session: {exc}"
            ) from exc
        assert self.process.stdout is not None
        self.reader_thread = threading.Thread(
            target=self._read_output,
            args=(self.process.stdout, self.output_queue),
            name="meshcli-output",
            daemon=True,
        )
        self.reader_thread.start()

    @staticmethod
    def _line_pattern(marker: str) -> re.Pattern[bytes]:
        return re.compile(
            rb"(?:^|\r?\n)" + re.escape(marker.encode("ascii")) + rb"\r?\n"
        )

    def _redacted_pending_tail(
        self,
        sensitive_values: tuple[str, ...],
        limit: int = 4096,
    ) -> str:
        # Redact before truncating. If a password crosses the tail boundary,
        # truncating first would leave an unrecognizable (and printable)
        # password suffix in debug output or an exception.
        detail = bytes(self.pending).decode("utf-8", "replace")
        return redact_text(detail, sensitive_values)[-limit:]

    def _read_frame(
        self,
        start: str,
        end: str,
        timeout: float,
        sensitive_values: tuple[str, ...] = (),
    ) -> str:
        start_pattern = self._line_pattern(start)
        end_pattern = self._line_pattern(end)
        deadline = time.monotonic() + timeout
        while True:
            start_match = start_pattern.search(self.pending)
            if start_match is not None:
                end_match = end_pattern.search(self.pending, start_match.end())
                if end_match is not None:
                    frame = bytes(self.pending[start_match.end():end_match.start()])
                    del self.pending[:end_match.end()]
                    return frame.decode("utf-8", "replace")
            elif len(self.pending) > 256 * 1024:
                del self.pending[:-64 * 1024]

            if len(self.pending) > 8 * 1024 * 1024:
                self.close()
                raise OtaError("persistent meshcli output exceeded 8 MiB")
            remaining = deadline - time.monotonic()
            if remaining <= 0:
                debug_stream(
                    "persistent meshcli pending output",
                    self._redacted_pending_tail(sensitive_values),
                )
                self.close()
                raise OtaError("persistent meshcli command timed out")
            try:
                chunk = self.output_queue.get(timeout=min(remaining, 1.0))
            except queue.Empty:
                if self.process is not None and self.process.poll() is not None:
                    detail = self._redacted_pending_tail(sensitive_values)
                    debug_stream("persistent meshcli final output", detail)
                    self.close()
                    raise OtaError(
                        "persistent meshcli session exited"
                        + (f": {detail.strip()}" if detail.strip() else "")
                    )
                continue
            if chunk is None:
                detail = self._redacted_pending_tail(sensitive_values)
                debug_stream("persistent meshcli final output", detail)
                self.close()
                raise OtaError(
                    "persistent meshcli session closed"
                    + (f": {detail.strip()}" if detail.strip() else "")
                )
            self.pending.extend(chunk)

    def run_script(
        self,
        script_path: Path,
        start_marker: str,
        end_marker: str,
        timeout: float,
        sensitive_values: tuple[str, ...] = (),
    ) -> str:
        if self.process is None or self.process.poll() is not None:
            self._start()
        assert self.process is not None and self.process.stdin is not None
        command = shlex.join(["script", str(script_path)]) + "\n"
        if DEBUG:
            print(f"[debug] persistent meshcli input: {command.rstrip()}")
            print(f"[debug] persistent meshcli timeout: {timeout}")
        try:
            self.process.stdin.write(command.encode("utf-8"))
            self.process.stdin.flush()
        except (BrokenPipeError, OSError) as exc:
            self.close()
            detail = redact_text(str(exc), sensitive_values)
            raise OtaError(
                f"persistent meshcli input failed: {detail}"
            ) from exc
        output = self._read_frame(
            start_marker, end_marker, timeout, sensitive_values
        )
        output = redact_text(output, sensitive_values)
        if DEBUG:
            print("[debug] persistent meshcli process: running")
            debug_stream(
                "persistent meshcli stdout", output, sensitive_values
            )
            debug_stream("persistent meshcli stderr", None)
        if not self.announced:
            print("[controller] persistent meshcli connection established")
            self.announced = True
        return output

    def close(self) -> None:
        process = self.process
        self.process = None
        if process is None:
            return
        if process.poll() is None and process.stdin is not None:
            try:
                process.stdin.write(b"quit\n")
                process.stdin.flush()
                process.wait(timeout=2)
            except (BrokenPipeError, OSError, subprocess.TimeoutExpired):
                process.terminate()
                try:
                    process.wait(timeout=2)
                except subprocess.TimeoutExpired:
                    process.kill()
                    process.wait(timeout=2)
        if process.stdout is not None:
            process.stdout.close()
        if process.stdin is not None:
            process.stdin.close()


class Controller:
    def __init__(
        self,
        args: argparse.Namespace,
        password: str,
        *,
        persistent: bool = True,
    ):
        self.meshcli = args.meshcli
        self.password = password
        self.reply_timeout = args.reply_timeout
        self.connection: list[str]
        if args.controller_serial:
            self.connection = [
                "-s", args.controller_serial,
                "-b", str(args.controller_baud),
            ]
        elif args.controller_tcp:
            host, port = split_host_port(args.controller_tcp, 5000)
            self.connection = ["-t", host, "-p", str(port)]
        else:
            self.connection = ["-a", args.controller_ble]
        # Remote-admin authentication belongs to the radio node, not to each
        # host command. Reuse it across application reboots. A silent command
        # is packet loss or an airtime-starved reply, not evidence that the
        # authenticated session was lost.
        self._authenticated_targets: set[str] = set()
        self._meshcli_session = (
            PersistentMeshcliSession([
                self.meshcli, "-j", "-c", "off", *self.connection,
            ])
            if persistent else None
        )
        if self._meshcli_session is not None:
            atexit.register(self.close)

    def close(self) -> None:
        session = getattr(self, "_meshcli_session", None)
        if session is not None:
            session.close()

    def forget_remote_auth(self, target: str) -> None:
        authenticated = getattr(self, "_authenticated_targets", None)
        if authenticated is not None:
            authenticated.discard(target)

    def _remote_auth_is_cached(self, target: str) -> bool:
        return target in getattr(self, "_authenticated_targets", set())

    def _cache_remote_auth(self, target: str) -> None:
        if not hasattr(self, "_authenticated_targets"):
            self._authenticated_targets = set()
        self._authenticated_targets.add(target)

    def _execute(
        self,
        commands: list[str],
        label: str,
        timeout: float | None = None,
    ) -> subprocess.CompletedProcess[str]:
        # Keep admin passwords out of the child process command line. meshcli's
        # script parser uses POSIX shlex on every platform, so shlex.join gives
        # us one safely quoted command line. The temporary file is removed even
        # when meshcli times out or fails.
        script_path: Path | None = None
        sensitive_values = meshcli_sensitive_values(commands)
        frame_start = f"MESHCORE_HOST_START_{secrets.token_hex(16)}"
        frame_end = f"MESHCORE_HOST_END_{secrets.token_hex(16)}"
        try:
            with tempfile.NamedTemporaryFile(
                mode="w", encoding="utf-8", prefix="meshcore-ota-",
                suffix=".meshcli", delete=False,
            ) as script:
                if self._meshcli_session is not None:
                    script.write(shlex.join(["echo", frame_start]))
                    script.write("\n")
                script.write(shlex.join(commands))
                script.write("\n")
                if self._meshcli_session is not None:
                    script.write(shlex.join(["echo", frame_end]))
                    script.write("\n")
                script_path = Path(script.name)
            if DEBUG:
                printable = redact_meshcli_commands(commands)
                print(f"[debug] meshcli operation: {label}")
                print(f"[debug] meshcli commands: {shlex.join(printable)}")
                print(f"[debug] meshcli script: {script_path}")
            if os.name != "nt":
                script_path.chmod(0o600)
            operation_timeout = (
                max(90, self.reply_timeout + 60)
                if timeout is None
                else max(1.0, timeout)
            )
            if self._meshcli_session is not None:
                stdout = self._meshcli_session.run_script(
                    script_path, frame_start, frame_end, operation_timeout,
                    sensitive_values,
                )
                result = subprocess.CompletedProcess(
                    [], 0, stdout=stdout, stderr=""
                )
            else:
                command = [
                    self.meshcli, "-j", "-c", "off", *self.connection,
                    "script", str(script_path),
                ]
                result = run_checked(
                    command,
                    label=label,
                    timeout=operation_timeout,
                    sensitive_values=sensitive_values,
                )
        finally:
            if script_path is not None:
                script_path.unlink(missing_ok=True)
        return subprocess.CompletedProcess(
            result.args,
            result.returncode,
            stdout=redact_text(result.stdout, sensitive_values),
            stderr=redact_text(result.stderr, sensitive_values),
        )

    @staticmethod
    def _no_json_error(result: subprocess.CompletedProcess[str], label: str) -> OtaError:
        detail = "\n".join(
            part.strip() for part in (result.stdout, result.stderr) if part.strip()
        )
        return OtaError(f"{label} returned no JSON: {detail or 'no output'}")

    def _run(
        self,
        commands: list[str],
        label: str,
        timeout: float | None = None,
    ) -> list[dict]:
        result = (
            self._execute(commands, label)
            if timeout is None
            else self._execute(commands, label, timeout)
        )
        objects = json_objects(result.stdout)
        if not objects:
            raise self._no_json_error(result, label)
        return objects

    def _run_marked(
        self,
        commands: list[str],
        label: str,
        marker: str,
        timeout: float | None = None,
    ) -> tuple[list[dict], list[dict]]:
        result = (
            self._execute(commands, label)
            if timeout is None
            else self._execute(commands, label, timeout)
        )
        before, found, after = result.stdout.partition(marker)
        if not found:
            detail = "\n".join(
                part.strip() for part in (result.stdout, result.stderr) if part.strip()
            )
            raise TransmissionError(
                f"meshcli did not reach the command marker ({detail or 'no output'})"
            )
        return json_objects(before + after), json_objects(after)

    def get_radio(self, timeout: float | None = None) -> RadioSettings:
        objects = (
            self._run(["get", "radio"], "read controller radio")
            if timeout is None
            else self._run(
                ["get", "radio"], "read controller radio", timeout
            )
        )
        for value in reversed(objects):
            if all(key in value for key in (
                "radio_freq", "radio_bw", "radio_sf", "radio_cr"
            )):
                return RadioSettings(
                    float(value["radio_freq"]),
                    float(value["radio_bw"]),
                    int(value["radio_sf"]),
                    int(value["radio_cr"]),
                    bool(value.get("repeat", False)),
                )
        raise OtaError("meshcli did not return the controller radio settings")

    def send_legacy_ota_cache_probe(self, packet: bytes, timeout: float) -> None:
        marker = f"OTA_CACHE_{secrets.token_hex(8)}"
        result = self._execute(
            ["send_raw", packet.hex(), "echo", marker],
            "legacy OTA cache turnover", timeout=timeout,
        )
        # meshcli 1.6.3 prints no JSON on send_raw success, only on failure.
        # A marker proves the command completed; it is NOT an on-air ACK.
        output = result.stdout + "\n" + result.stderr
        if (result.returncode != 0 or marker not in result.stdout
                or re.search(r"error|unknown command|unsupported|invalid", output, re.I)):
            raise OtaError("legacy OTA cache probe was not accepted by the companion")

    def get_public_key(self, timeout: float | None = None) -> str:
        objects = (
            self._run(["infos"], "read controller identity")
            if timeout is None
            else self._run(["infos"], "read controller identity", timeout)
        )
        for value in reversed(objects):
            public_key = value.get("public_key")
            if (
                isinstance(public_key, str)
                and re.fullmatch(r"[0-9A-Fa-f]{64}", public_key)
            ):
                return public_key.lower()
        raise OtaError("meshcli did not return the controller public key")

    def get_clock(self, timeout: float | None = None) -> int:
        objects = (
            self._run(["clock"], "read controller clock")
            if timeout is None
            else self._run(
                ["clock"], "read controller clock", timeout
            )
        )
        epochs = [
            value["time"]
            for value in objects
            if isinstance(value.get("time"), int)
            and not isinstance(value.get("time"), bool)
        ]
        if len(epochs) != 1 or not 0 < epochs[0] <= 0xFFFFFFFF:
            raise OtaError(
                "meshcli did not return one unambiguous controller epoch"
            )
        return int(epochs[0])

    def sync_clock_forward(self, timeout: float | None = None) -> None:
        objects = (
            self._run(["clock", "sync"], "advance controller clock")
            if timeout is None
            else self._run(
                ["clock", "sync"], "advance controller clock", timeout
            )
        )
        errors = [value.get("error") for value in objects if "error" in value]
        if errors:
            raise OtaError(
                "meshcli could not advance the controller clock: "
                + "; ".join(str(value) for value in errors)
            )
        if not any("ok" in value for value in objects):
            raise OtaError(
                "meshcli returned no acknowledgement for controller clock sync"
            )

    def get_contact_clock(
        self,
        target: str,
        expected_public_key: str,
        *,
        timeout: float | None = None,
    ) -> int:
        """Read one contact's authenticated identity and binary clock reply.

        meshcore-cli 1.6 emits ``req_clock`` as one raw decimal line even in
        JSON mode.  Frame it with a random marker, bind the selected contact to
        its complete already-verified key, and reject extra decimal lines so
        unrelated asynchronous output can never choose a schedule epoch.
        """
        marker = f"MESHCORE_OTA_CLOCK_{secrets.token_hex(16)}"
        commands = [
            "echo", marker,
            "contact_info", target,
            "req_clock", target,
        ]
        result = (
            self._execute(commands, f"read clock from {target}")
            if timeout is None
            else self._execute(
                commands, f"read clock from {target}", timeout
            )
        )
        _before, found, after = result.stdout.partition(marker)
        if not found:
            raise TransmissionError(
                f"meshcli did not reach the clock marker for {target}"
            )
        contact_keys = [
            value["public_key"].lower()
            for value in json_objects(after)
            if contact_matches_selector(value, target)
        ]
        if contact_keys != [expected_public_key.lower()]:
            raise OtaError(
                f"clock query did not expose one exact contact identity for "
                f"{target}"
            )
        clock_lines = [
            line.strip()
            for line in after.replace("\r", "").split("\n")
            if re.fullmatch(r"[+-]?[0-9]+", line.strip())
        ]
        if not clock_lines:
            raise TransmissionError(
                f"clock query for {target} returned no epoch value"
            )
        if len(clock_lines) != 1:
            raise OtaError(
                f"clock query for {target} returned {len(clock_lines)} "
                "unambiguous epoch values"
            )
        if not re.fullmatch(r"[0-9]{1,10}", clock_lines[0]):
            raise OtaError(f"clock query for {target} returned an invalid epoch value")
        epoch = int(clock_lines[0])
        if epoch <= 0 or epoch > 0xFFFFFFFF:
            raise OtaError(f"clock query for {target} returned invalid {epoch}")
        return epoch

    def prove_contact_ack(
        self,
        target: str,
        expected_public_key: str,
        label: str,
        *,
        timeout: float | None = None,
    ) -> None:
        """Prove a contact can receive and ACK on the controller's tuple.

        A direct-message ACK works for Companion, repeater, and room-server
        roles without changing telemetry access or requiring remote-admin
        support. The random, fixed-alphabet probe cannot be interpreted as a
        CLI command. Both the contact's complete key and the message-specific
        ACK code must match inside one marked meshcli frame.
        """
        marker = f"MESHCORE_OTA_ACK_{secrets.token_hex(16)}"
        challenge = f"mOTA-preflight-{secrets.token_hex(8)}"
        commands = [
            "echo", marker,
            "contact_info", target,
            "msg", target, challenge,
            *("wait_ack" for _ in range(TEMP_RADIO_PREFLIGHT_ACK_WAITS)),
        ]
        try:
            if timeout is None:
                _objects, post_objects = self._run_marked(
                    commands, label, marker
                )
            else:
                _objects, post_objects = self._run_marked(
                    commands, label, marker, timeout
                )
        except TransmissionError:
            raise
        except OtaError as exc:
            raise TransmissionError(
                f"meshcli could not run the on-air challenge for {target}: {exc}"
            ) from exc
        contact_keys = [
            value["public_key"].lower()
            for value in post_objects
            if contact_matches_selector(value, target)
        ]
        if len(contact_keys) != 1:
            if any(
                value.get("error") in ("contact unknown", "unknown destination")
                for value in post_objects
            ):
                raise OtaError(f"controller has no contact named {target!r}")
            raise OtaError(
                f"{label} did not expose one exact contact identity for {target}"
            )
        if contact_keys[0] != expected_public_key.lower():
            raise OtaError(
                f"{label} contact key mismatch for {target}: expected "
                f"{expected_public_key.lower()}, got {contact_keys[0]}"
            )
        expected_codes = [
            value["expected_ack"].lower()
            for value in post_objects
            if isinstance(value.get("expected_ack"), str)
            and re.fullmatch(r"[0-9A-Fa-f]{8}", value["expected_ack"])
        ]
        if len(expected_codes) != 1:
            raise TransmissionError(
                f"{label} did not return one message-specific ACK challenge"
            )
        acknowledgements = {
            value["code"].lower()
            for value in post_objects
            if isinstance(value.get("code"), str)
            and re.fullmatch(r"[0-9A-Fa-f]{8}", value["code"])
        }
        if expected_codes[0] not in acknowledgements:
            raise TransmissionError(
                f"{label} received no matching ACK from {target}"
            )
        print(f"[preflight] {target} returned the exact on-air ACK challenge")

    def get_firmware_version(self) -> tuple[str, int]:
        objects = self._run(["ver"], "read controller firmware version")
        for value in reversed(objects):
            version_text = value.get("ver")
            if not isinstance(version_text, str):
                continue
            version = extract_reply_version(version_text)
            if version is not None:
                return version_text, version
        raise OtaError("meshcli did not return the controller firmware version")

    def set_radio(
        self,
        settings: RadioSettings,
        label: str,
        timeout: float | None = None,
    ) -> None:
        started_at = time.monotonic()

        def remaining_timeout() -> float | None:
            if timeout is None:
                return None
            remaining = timeout - (time.monotonic() - started_at)
            if remaining <= 0:
                raise OtaError(f"{label} exceeded its {timeout:.1f}s timeout")
            return remaining

        command_error: OtaError | None = None
        try:
            commands = ["set", "radio", settings.meshcli_value()]
            mutation_timeout = remaining_timeout()
            objects = (
                self._run(commands, label)
                if mutation_timeout is None
                else self._run(commands, label, mutation_timeout)
            )
            for value in objects:
                if "error" in value or "error_code" in value:
                    command_error = OtaError(f"{label} failed: {value}")
                    break
        except OtaError as exc:
            command_error = exc

        try:
            verify_timeout = remaining_timeout()
            actual = (
                self.get_radio()
                if verify_timeout is None
                else self.get_radio(verify_timeout)
            )
        except OtaError as verify_error:
            if command_error is not None:
                raise OtaError(
                    f"{command_error}; controller radio could not be verified: {verify_error}"
                ) from command_error
            raise
        if not settings.matches(actual):
            detail = f"requested {settings.meshcli_value()}, read back {actual.meshcli_value()}"
            if command_error is not None:
                detail = f"{command_error}; {detail}"
            raise OtaError(f"{label} failed: {detail}")
        print(f"[controller] verified radio {actual.meshcli_value()}")

    def _remote_command_once(
        self,
        target: str,
        command_text: str,
        password: str,
        reply_timeout: int | None = None,
        operation_timeout: float | None = None,
    ) -> str:
        command_reply_timeout = (
            self.reply_timeout if reply_timeout is None else reply_timeout
        )
        if command_reply_timeout <= 0:
            raise OtaError("remote-command reply timeout must be positive")
        marker = f"MESHCORE_OTA_{secrets.token_hex(16)}"
        login_required = not self._remote_auth_is_cached(target)
        commands = ["contact_info", target]
        if login_required:
            commands.extend(["login", target, password])
        commands.extend([
            "sync_msgs",
            "echo", marker,
            "cmd", target, command_text,
            "trywait_msg", str(command_reply_timeout),
            "sync_msgs",
        ])
        try:
            if operation_timeout is None:
                objects, post_objects = self._run_marked(
                    commands,
                    f"remote command on {target}",
                    marker,
                )
            else:
                objects, post_objects = self._run_marked(
                    commands,
                    f"remote command on {target}",
                    marker,
                    operation_timeout,
                )
        except TransmissionError:
            raise
        except OtaError as exc:
            raise TransmissionError(f"meshcli could not contact {target}: {exc}") from exc

        if any(
            item.get("error") == "contact unknown"
            and item.get("name") == target
            for item in objects
        ):
            raise OtaError(f"controller has no contact named {target!r}")
        target_keys = {
            item["public_key"].lower() for item in objects
            if contact_matches_selector(item, target)
        }
        if len(target_keys) > 1:
            raise OtaError(f"ambiguous contact identity for {target}; use a full public key")
        if not target_keys:
            raise TransmissionError(f"meshcli did not return contact identity for {target}")
        target_key = target_keys.pop()

        messages = [
            item for item in post_objects
            if item.get("txt_type") == 1
            and isinstance(item.get("text"), str)
            and isinstance(item.get("pubkey_prefix"), str)
            and target_key.startswith(item["pubkey_prefix"].lower())
            and reply_matches_command(command_text, item["text"])
        ]
        login_results = [item for item in objects if "login_success" in item]
        if login_required:
            if login_results and not login_results[-1].get("login_success"):
                raise OtaError(f"admin login failed for {target}")
            if not login_results and not messages:
                raise TransmissionError(f"no admin-login result from {target}")
            self._cache_remote_auth(target)
            if login_results:
                print(f"[auth] remote admin session established for {target}")
            else:
                # A Companion can retain a valid repeater-admin session across
                # host meshcli processes. In that state a redundant login may
                # time out even though the immediately following authenticated
                # command succeeds. A command-matched private reply, filtered
                # to the selected contact key above, is stronger evidence than
                # the lost login acknowledgement and is safe to cache.
                print(
                    f"[auth] {target} accepted the authenticated command; "
                    "login acknowledgement was not repeated"
                )
        if not messages:
            raise TransmissionError(
                f"no matching CLI reply from {target} for {command_text!r}; "
                "check its path and reply timeout; the cached admin session "
                "was retained"
            )
        reply = messages[-1]["text"]
        print(f"[{target}] {reply}")
        return reply

    def remote_command(
        self,
        target: str,
        command_text: str,
        *,
        password: str | None = None,
        retry: bool = True,
        reply_timeout: int | None = None,
        operation_timeout: float | None = None,
    ) -> str:
        login_password = self.password if password is None else password
        normalized = command_text.strip().lower()
        if retry and (
            normalized == "ota install"
            or normalized.startswith("ota pull ")
            or normalized.startswith("tempradio ")
        ):
            raise OtaError(
                f"{command_text!r} requires state-aware retry handling"
            )
        action = lambda: self._remote_command_once(
            target,
            command_text,
            login_password,
            reply_timeout,
            operation_timeout,
        )
        if retry:
            return retry_transmission(
                action, f"{command_text!r} on {target}"
            )
        return action()


def split_host_port(value: str, default_port: int) -> tuple[str, int]:
    try:
        if value.startswith("[") and "]" in value:
            end = value.index("]")
            host = value[1:end]
            remainder = value[end + 1:]
            port = int(remainder[1:]) if remainder.startswith(":") else default_port
        elif value.count(":") == 1:
            host, port_text = value.rsplit(":", 1)
            port = int(port_text)
        else:
            host, port = value, default_port
    except ValueError as exc:
        raise OtaError(f"invalid host/port: {value!r}") from exc
    if not host or not 1 <= port <= 65535:
        raise OtaError(f"invalid host/port: {value!r}")
    return host, port


def parse_target_max_block_size(status: str, self_status: str) -> int:
    """Read the live application receive limit, with a safe deployed fallback."""
    markers = re.findall(
        r"\bmaxblk:(\d+)\b", f"{status} {self_status}", re.IGNORECASE
    )
    if not markers:
        return LEGACY_TARGET_MAX_BLOCK_SIZE
    values = {int(marker) for marker in markers}
    if len(values) != 1:
        rendered = ", ".join(str(value) for value in sorted(values))
        raise OtaError(
            f"destination reports conflicting maxblk capabilities: {rendered}"
        )
    value = values.pop()
    if (
        value <= 0
        or value > MOTA_MAX_BLOCK_SIZE
        or value & (value - 1)
    ):
        raise OtaError(
            f"destination reports unsupported maxblk:{value}; this runner "
            f"supports power-of-two application blocks through "
            f"{MOTA_MAX_BLOCK_SIZE} bytes"
        )
    return value


def contact_matches_selector(contact: dict, selector: str) -> bool:
    key = contact.get("public_key")
    if not isinstance(key, str) or not re.fullmatch(r"[0-9A-Fa-f]{64}", key):
        return False
    name = contact.get("adv_name")
    return (
        isinstance(name, str) and name.casefold() == selector.casefold()
    ) or (
        re.fullmatch(r"[0-9A-Fa-f]{1,64}", selector) is not None
        and key.lower().startswith(selector.lower())
    )


def parse_source_contact_card(output: str, expected_key: str) -> tuple[str, dict]:
    """Check the identity in a pathless self-card; firmware verifies its signature.

    This is only an envelope/key check, not a replacement for MeshCore's advert
    importer. Never construct a contact or route from a bare public key.
    """
    cards = re.findall(r"(?m)^[ \t]*(?:>[ \t]*)?(meshcore://[0-9A-Fa-f]+)[ \t]*$",
                       output.replace("\r", ""))
    if len(cards) != 1 or output.count("meshcore://") != 1:
        raise OtaError("OTA source did not return one exact contact card")
    try:
        packet = bytes.fromhex(cards[0][11:])
    except ValueError as exc:
        raise OtaError("OTA source returned malformed contact-card hex") from exc
    # Packet::writeTo(): v1 flood ADVERT, no path, key + timestamp + signature
    # + app data. `card` creates this envelope without sending a radio packet.
    if not 104 <= len(packet) <= 134 or packet[:2] != b"\x11\x00":
        raise OtaError("OTA source card is not a supported pathless self-advert")
    key = packet[2:34].hex()
    if key != expected_key.lower():
        raise OtaError(f"OTA source contact card key mismatch: expected {expected_key}, got {key}")
    flags = packet[102]
    name_offset = 103 + (8 if flags & 0x10 else 0) + (2 if flags & 0x20 else 0) + (2 if flags & 0x40 else 0)
    name = packet[name_offset:].rstrip(b"\x00")
    if (flags & 0x0f) not in (1, 2, 3, 4) or not flags & 0x80 or not name or b"\x00" in name:
        raise OtaError("OTA source contact card has no supported named station")
    return "meshcore://" + packet.hex(), {
        "public_key": key, "adv_name": name.decode("utf-8", "replace"),
    }


def read_import_contact_table(controller: Controller, *, pending: bool = False) -> dict[str, dict]:
    command = "pending_contacts" if pending else "reload_contacts"
    objects = controller._run([command], f"verify OTA source {command}", timeout=15)
    # reload_contacts explicitly refreshes the device table; `contacts` alone
    # can return meshcli's cache in the persistent connection.
    if len(objects) != 1 or not all(
        isinstance(key, str) and re.fullmatch(r"[0-9A-Fa-f]{64}", key)
        and isinstance(value, dict) and isinstance(value.get("public_key"), str)
        and value["public_key"].lower() == key.lower()
        for key, value in objects[0].items()
    ):
        raise OtaError(f"controller did not return a complete {command} table")
    return {key.lower(): value for key, value in objects[0].items()}


def require_contact_overwrite_disabled(controller: Controller) -> None:
    # meshcli prints this getter as hex even with -j. Do not enable auto-add or
    # change the user's policy. Refuse if insertion could evict another contact.
    result = controller._execute(["get", "autoadd_config"], "check contact overwrite policy", timeout=15)
    values = re.findall(r"(?m)^[ \t]*0x([0-9A-Fa-f]{2})[ \t]*$", result.stdout.replace("\r", ""))
    if len(values) != 1 or re.search(r"(?im)^\s*(?:error|err|fail|can't)\b", result.stdout + "\n" + result.stderr):
        raise OtaError("cannot verify that controller contact overwrite is disabled; import manually")
    config = int(values[0], 16)
    if config & 1:
        raise OtaError(
            "controller contact overwrite is enabled; automatic import refused to protect existing contacts. "
            f"Disable overwrite first (`set autoadd_config 0x{config & ~1:02x}` in meshcli), "
            "or import manually. No controller settings were changed"
        )


def execute_contact_import_command(controller: Controller, commands: list[str]) -> None:
    # import_contact can succeed with no JSON output. Send each mutation once;
    # never retry an uncertain acknowledgement or treat it as completed storage.
    result = controller._execute(commands, f"OTA source {commands[0]}", timeout=15)
    output = "\n".join((result.stdout, result.stderr))
    if re.search(r"(?im)^\s*(?:error|err|fail|unknown command|can't)\b", output) or any(
        "error" in obj or "error_code" in obj for obj in json_objects(output)
    ):
        raise OtaError(f"controller rejected OTA source {commands[0]}: {output.strip()}")


def offer_source_contact_import(
    controller: Controller, args: argparse.Namespace, source_key: str,
    contacts: dict[str, dict],
) -> dict[str, dict]:
    missing = (
        f"the connected OTA source public key {source_key} is not in the controller's contacts; "
        "import its contact or advertise/discover it on the normal channel first. "
        "If source and controller are the same TCP Full Companion, use the verified "
        "--source-shares-controller topology instead"
    )
    if not sys.stdin.isatty():
        raise OtaError(missing + ". Rerun interactively for the contact-import prompt; --yes does not approve it")
    original_controller_key = controller.get_public_key().lower()
    if original_controller_key == source_key:
        raise OtaError("source is the controller itself; use --source-shares-controller instead of importing itself")
    output = optional_source_cli_command(args, "card")
    if output is None:
        raise OtaError(missing + ". This source terminal does not support `card`; no import was attempted")
    uri, card_contact = parse_source_contact_card(output, source_key)
    selector = args.source_contact_value
    if selector and not contact_matches_selector(card_contact, selector):
        raise OtaError("--source-contact does not identify the connected source's contact card; no import attempted")
    print(f"[contact] Missing OTA source: {card_contact['adv_name']!r} [{source_key}]")
    print("[contact] Import its contact card over USB/TCP using MeshCore. No LoRa advertisement will be sent.")
    print("[contact] This adds a saved contact; it does not change auto-add settings or remove other contacts.")
    try:
        approved = input("Add the connected OTA source to this controller's contacts? [y/N] ").strip().lower() in ("y", "yes")
    except EOFError:
        approved = False
    if not approved:
        raise OtaError(missing + ". Contact import declined; no contact changes were made")
    # The user may have been at the prompt for a while. Recheck both identities
    # and the live table before adding anything. Never overwrite a newly added
    # source contact or import a card from a swapped source/controller.
    controller_key = controller.get_public_key().lower()
    if controller_key != original_controller_key or read_source_public_key_bounded(args).lower() != source_key:
        raise OtaError("OTA source/controller identity changed before contact import; stopping")
    current = read_import_contact_table(controller)
    if not contacts.keys() <= current.keys():
        raise OtaError("controller contacts changed during the import prompt; rerun before adding a contact")
    if source_key in current:
        return current
    require_contact_overwrite_disabled(controller)
    execute_contact_import_command(controller, ["import_contact", uri])
    added_pending = False
    for attempt in range(5):
        current_after = read_import_contact_table(controller)
        if not current.keys() <= current_after.keys():
            raise OtaError("controller contact inventory lost an existing key during import; stopping for inspection")
        if source_key in current_after:
            print(f"[contact] Imported and verified OTA source [{source_key}]")
            return current_after
        # Manual-add controllers expose a signature-checked advert as pending.
        # Add ONLY the exact approved key through the existing MeshCore API.
        if not added_pending and source_key in read_import_contact_table(controller, pending=True):
            require_contact_overwrite_disabled(controller)
            execute_contact_import_command(controller, ["add_pending", source_key])
            added_pending = True
        if attempt < 4:
            time.sleep(0.25)
    raise OtaError(
        "OTA source contact import was not confirmed in the controller's refreshed table. "
        "Its table may be full, storage unavailable, or the card rejected. No contacts were deleted "
        "by this script; check the controller and rerun. The import will not be retried automatically"
    )


def bind_contact_selectors(controller: Controller, args: argparse.Namespace) -> None:
    """Resolve the local contact table once, before any remote command is sent.

    meshcli already accepts keys. Pin unique selectors to complete keys so names
    with emojis, renames, duplicate names, and prefix collisions cannot redirect
    maintenance halfway through a run. Reading contacts sends no LoRa packets.
    """
    objects = controller._run(["contacts"], "resolve OTA station identifiers")
    contacts: dict[str, dict] = {}
    for obj in objects:
        for key, value in obj.items():
            if (
                isinstance(value, dict)
                and isinstance(key, str)
                and re.fullmatch(r"[0-9A-Fa-f]{64}", key)
                and isinstance(value.get("public_key"), str)
                and value["public_key"].lower() == key.lower()
            ):
                contacts[key.lower()] = value

    def resolve(selector: str) -> str:
        matches = [
            key for key, value in contacts.items()
            if contact_matches_selector(value, selector)
        ]
        if not matches:
            raise OtaError(
                f"controller has no contact matching {selector!r}; import or discover it first"
            )
        if len(matches) != 1:
            raise OtaError(
                f"ambiguous station {selector!r}: {len(matches)} contacts match; "
                "use a full public key"
            )
        key = matches[0]
        print(f"[contact] {selector} -> {contacts[key].get('adv_name', '?')} [{key}]")
        return key

    target = resolve(args.target)
    relays = [(resolve(name), password) for name, password in args.relay_values]
    source_selector = args.source_contact_value
    if (
        not args.source_shares_controller
        and has_managed_source_cli(args)
    ):
        # USB/TCP identifies the physical source. Its current display name may
        # differ from the controller's saved advert (renames, truncation, emoji).
        # Never bind a same-named but different radio, even with --source-contact.
        source_key = read_source_public_key_bounded(args).lower()
        selected = None
        if source_selector and any(contact_matches_selector(value, source_selector) for value in contacts.values()):
            selected = resolve(source_selector)
            if selected != source_key:
                raise OtaError(
                    f"--source-contact identifies {selected}, but the connected OTA source "
                    f"reports {source_key}; select the contact for the physical source"
                )
        if source_key not in contacts:
            contacts = offer_source_contact_import(controller, args, source_key, contacts)
        if source_selector:
            source = selected or resolve(source_selector)
            if source != source_key:
                raise OtaError(
                    f"--source-contact identifies {source}, but the connected OTA source "
                    f"reports {source_key}; select the contact for the physical source"
                )
        else:
            source = source_key
            print(f"[contact] OTA source -> {contacts[source].get('adv_name', '?')} [{source}]")
    else:
        source = resolve(source_selector) if source_selector else None
    keys = [target, *(key for key, _password in relays)]
    if source:
        keys.append(source)
    if len(keys) != len(set(keys)):
        raise OtaError("destination, relays, and source contact must identify different radios")
    args.target = target
    args.relay_values = relays
    args.source_contact_value = source


def parse_bootloader_status(reply: str) -> BootloaderStatus:
    """Validate the installed bootloader's complete status and identity."""
    match = re.fullmatch(
        r"BL board=([0-9A-Fa-f]{8}) target=([0-9A-Fa-f]{8}) name=(\S+) "
        r"crc=([0-9A-Fa-f]{8}) abi=(\d+) caps=([0-9A-Fa-f]{2}) "
        r"\| staged:(?:none mid=- hash=-|"
        r"ready mid=[0-9A-Fa-f]{8} hash=[0-9A-Fa-f]{16})",
        reply.strip(),
    )
    if match is None:
        raise OtaError(
            f"destination cannot stage a bootloader update: {reply}; "
            "requires exact-board ABI-3 self-update bootloader and capable application"
        )
    board, target_id, name, crc, abi, caps = match.groups()
    library = bootloader_library()
    try:
        hw_id = (
            library.bootloader_hw_id(int(board, 16), name)
            .rstrip(b"\0").decode("ascii")
        )
        derived_target = library.bootloader_target_id(int(board, 16), name)
    except (ValueError, UnicodeError) as exc:
        raise OtaError(f"invalid destination bootloader identity: {exc}") from exc
    if derived_target != int(target_id, 16):
        raise OtaError("destination bootloader board/name does not match its target ID")
    return BootloaderStatus(
        int(board, 16), derived_target, name, hw_id, int(crc, 16),
        int(abi), int(caps, 16),
    )


def query_bootloader_target(
    controller: Controller, target: TargetInfo,
) -> TargetInfo:
    live = parse_bootloader_status(
        controller.remote_command(target.name, "ota bootloader status")
    )
    if live.apply_abi < 3 or live.apply_abi != target.bootloader_abi:
        raise OtaError("destination reports inconsistent or unsupported bootloader ABI")
    return replace(
        target, boot_target_id=live.target_id, boot_hw_id=live.hw_id,
        boot_storage=live.storage_flags,
    )


def validate_adaptive_bootloader_status(live: BootloaderStatus, hw_id: str) -> None:
    """Require an installed, canonical bootloader for this adaptive family."""
    if hw_id in ("RAK_3401", "RAK4631"):
        name = "3401" if hw_id == "RAK_3401" else "4631"
        expected_board = 0x239A0029
        identities = {f"{name}_DFU": 0x0A, f"{name}_AUTO_DFU": 0x1E}
    elif hw_id == "Heltec_tower_v2":
        expected_board = 0x239A0071
        identities = {"TOWER_V2_OTA": 0x09}
    else:
        raise OtaError("adaptive destination hardware family is unverified")
    if (
        live.board_id != expected_board
        or identities.get(live.device_name) != live.storage_flags
        or not 3 <= live.apply_abi < 0xFFFF
        or live.crc32 in (0, 0xFFFFFFFF)
    ):
        raise OtaError("adaptive destination bootloader identity, ABI or storage profile is unverified")


def staging_estimate_kib(self_status: str) -> int | None:
    """Informational same-size delta estimate. Never use it as a capability."""
    if not re.search(r"\best:", self_status, re.IGNORECASE):
        return None
    match = re.search(
        r"(?:internal store:[1-9][0-9]*K \| bootloader: delta apply OK"
        r"|store:internal \| bootloader:apply OK"
        r"|bootloader: apply OK \(abi=[0-9]+ codecs=0x[0-9A-Fa-f]+ stage=[Ee][Dd]000\))"
        r" \| est:([1-9][0-9]{1,2})K\Z",
        self_status.strip(),
    )
    if (not match or len(re.findall(r"\best:", self_status, re.IGNORECASE)) != 1
            or int(match[1]) % 4 or not 68 <= int(match[1]) <= 976):
        raise OtaError("invalid internal staging estimate in ota self")
    return int(match[1])


def without_staging_estimate(reply: str) -> str:
    """Remove only the exact optional internal suffix for legacy full matches."""
    text = reply.strip()
    return text.rsplit(" | ", 1)[0] if staging_estimate_kib(text) is not None else text


def prepare_cold_rak_application_storage(
    controller: Controller, target_name: str, status: str, self_status: str,
) -> tuple[str, str, BootloaderStatus | None]:
    """Prepare only the known idle, deferred RAK application-store selector.

    Ordinary status/self getters intentionally do not probe optional storage.
    The explicit bootloader status query enters the existing OTA media/staging
    preparation boundary without downloading, changing preferences, or writing
    firmware. Optional staging media may be initialized by that preparation.
    Bind both sides of that one query to the same running application, then
    require a complete positive storage diagnosis; preparation is never a
    substitute for the normal package/capability checks.
    """
    identity_pattern = (
        r"self body=([1-9][0-9]*) image=([1-9][0-9]*) "
        r"base_hash=([0-9A-Fa-f]{16}) \| maxblk:(1024|2048)"
        r"(?: abi=([0-9]+) codecs=0x([0-9A-Fa-f]+))? \| "
    )
    before = re.fullmatch(
        identity_pattern + r"storage unsafe: not probed", self_status.strip(),
    )
    if before is None:
        return status, self_status, None

    def status_identity(reply: str) -> tuple[str, str, int]:
        hardware = re.findall(r"\bhw=([^ |]+)", reply)
        targets = re.findall(r"\btarget:([0-9A-Fa-f]{8})\b", reply)
        limits = re.findall(r"\bmaxblk:(\d+)\b", reply)
        backends = re.findall(r"\bbl:([^ |]+)", reply)
        if (
            not reply.startswith("OTA | ")
            or len(hardware) != 1 or hardware[0] not in ("RAK_3401", "RAK4631")
            or len(targets) != 1 or len(limits) != 1 or len(backends) != 1
            or reply.split(" | ").count("no download") != 1
            or "download:" in reply
        ):
            raise OtaError("cold RAK storage preparation requires a known, idle destination")
        return hardware[0], targets[0].upper(), parse_target_max_block_size(reply, self_status)

    bound_status = status_identity(status)
    if re.findall(r"\bbl:([^ |]+)", status)[0] not in ("NONE", "storage-ERR"):
        raise OtaError("cold RAK destination reports conflicting unprobed storage diagnostics")
    boot_status = controller.remote_command(target_name, "ota bootloader status", retry=False)
    live = parse_bootloader_status(boot_status)
    validate_adaptive_bootloader_status(live, bound_status[0])
    if not boot_status.strip().endswith("| staged:none mid=- hash=-"):
        raise OtaError("cold RAK storage preparation requires no staged bootloader update")
    prepared_status = controller.remote_command(target_name, "ota status", retry=False)
    prepared_self = controller.remote_command(target_name, "ota self", retry=False)
    after = re.fullmatch(identity_pattern + r"(.+)", prepared_self.strip())
    if (
        after is None
        or before.groups() != after.groups()[:6]
        or bound_status != status_identity(prepared_status)
    ):
        raise OtaError("destination firmware identity or geometry changed during cold RAK storage preparation")
    if before.group(5) is not None and (
        int(before.group(5)) != live.apply_abi or int(before.group(6), 16) & 0x5 != 0x5
    ):
        raise OtaError("cold RAK destination reports inconsistent or unsupported application capabilities")
    tail = without_staging_estimate(after.group(7))
    if re.fullmatch(r"internal store:[1-9][0-9]*K \| bootloader: delta apply OK", tail):
        backend = "internal"
    elif re.fullmatch(r"QSPI store:[1-9][0-9]*K \| bootloader: QSPI apply OK", tail):
        backend = "QSPI"
    elif bound_status[0] == "RAK4631" and tail == "SD store | bootloader: authenticated SD apply OK":
        backend = "SD"
    else:
        raise OtaError("cold RAK application storage remains unprepared, unsafe or unsupported")
    if re.findall(r"\bbl:([^ |]+)", prepared_status) != [backend]:
        raise OtaError("cold RAK destination reports conflicting prepared storage diagnostics")
    print("[storage] prepared idle RAK application storage; running firmware identity unchanged")
    return prepared_status, prepared_self, live


def query_adaptive_bootloader_caps(
    controller: Controller, target_name: str, status: str, self_status: str,
    hw_id: str | None, *, verified_bootloader: BootloaderStatus | None = None,
) -> tuple[int, int] | None:
    """Recover only capabilities guaranteed by known adaptive firmware.

    Adaptive RAK/Tower `ota self` formats were introduced in 72afac9a4 and
    30fe0d617. Both descend from 3d78d9c84 (required FULL|INPLACE mask 0x5)
    and fd98bc90f (status refuses invalid self-update capabilities). Thus a
    successful strict `ota bootloader status` attests that subset, independently
    of its `caps` field, which describes storage and is NOT a codec mask.
    Generic legacy diagnostics predate that contract and must still fail.
    """
    prefix = (
        r"self body=[1-9][0-9]* image=[1-9][0-9]* "
        r"base_hash=[0-9A-Fa-f]{16} \| maxblk:(?:1024|2048) \| "
    )
    storage = None
    self_status = without_staging_estimate(self_status)
    if hw_id in ("RAK_3401", "RAK4631"):
        if re.fullmatch(
            prefix + r"internal store:[1-9][0-9]*K \| bootloader: delta apply OK",
            self_status.strip(),
        ):
            storage = "internal"
        elif re.fullmatch(
            prefix + r"QSPI store:[1-9][0-9]*K \| bootloader: QSPI apply OK",
            self_status.strip(),
        ):
            storage = "QSPI"
        elif hw_id == "RAK4631" and re.fullmatch(
            prefix + r"SD store \| bootloader: authenticated SD apply OK",
            self_status.strip(),
        ):
            storage = "SD"
    elif hw_id == "Heltec_tower_v2":
        shape = re.fullmatch(
            prefix + r"store:(SD|internal) \| bootloader:apply OK",
            self_status.strip(),
        )
        if shape:
            storage = shape.group(1)
    else:
        return None
    if storage is None:
        return None
    if (
        not status.startswith("OTA | ")
        or re.findall(r"\bhw=([^ |]+)", status) != [hw_id]
        or re.findall(r"\bbl:([^ |]+)", status) != [storage]
    ):
        raise OtaError("adaptive destination reports conflicting hardware/storage diagnostics")
    live = verified_bootloader or parse_bootloader_status(
        controller.remote_command(target_name, "ota bootloader status", retry=False)
    )
    validate_adaptive_bootloader_status(live, hw_id)
    print(
        "[bootloader] adaptive diagnostics verified through installed "
        f"bootloader status: ABI {live.apply_abi}, guaranteed codec subset 0x5 "
        "(storage flags are independent)"
    )
    return live.apply_abi, 0x5


def query_target(
    controller: Controller,
    args: argparse.Namespace,
) -> TargetInfo:
    status = controller.remote_command(args.target, "ota status")
    if "not included" in status.lower() or "no endf" in status.lower():
        raise OtaError(f"{args.target} is not running a LoRa-OTA-capable image")
    match = re.search(r"target:([0-9A-Fa-f]{8})", status)
    if not match:
        raise OtaError("could not read destination target ID from `ota status`")
    target_id = int(match.group(1), 16)
    # Version text is diagnostic, not an install gate. In particular, deployed
    # applications can report unknown for the signed OTAFIX 2.4.6 SD image,
    # which has BLM2 metadata but no legacy UF2 string. One optional attempt;
    # never enter interactive/unbounded retries for a missing getter.
    reported_platform, bootloader_version = None, None
    try:
        bootloader_reply = controller.remote_command(
            args.target, "get bootloader.ver", retry=False
        )
        reported_platform, bootloader_version = parse_bootloader_version_reply(
            bootloader_reply
        )
    except OtaError as exc:
        print(f"[warn] optional `get bootloader.ver` probe unavailable: {exc}")
    self_status = controller.remote_command(args.target, "ota self")
    verified_bootloader = None
    if getattr(args, "package_kind", "application") == "application":
        status, self_status, verified_bootloader = prepare_cold_rak_application_storage(
            controller, args.target, status, self_status,
        )
    hash_match = re.search(r"base_hash=([0-9A-Fa-f]{16})", self_status)
    if not hash_match:
        raise OtaError("could not read destination base hash from `ota self`")
    base_hash = bytes.fromhex(hash_match.group(1))
    max_block_size = parse_target_max_block_size(status, self_status)
    combined = f"{status} {self_status}"
    has_nrf_markers = "bootloader:" in combined or "| bl:" in combined
    if reported_platform is None:
        platform = (
            "nrf52"
            if has_nrf_markers
            else "esp32"
        )
        print(
            "[warn] destination bootloader version is unavailable; "
            "using legacy `ota self` platform markers"
        )
    else:
        # A generic unsupported response must not classify a positive nRF52
        # capability report as ESP32 and skip its ABI/codec checks.
        platform = "nrf52" if has_nrf_markers else reported_platform
        if platform == "nrf52" and bootloader_version is None:
            print(
                "[warn] bootloader version text is unavailable; continuing with "
                "live `ota status`/`ota self` capabilities (ABI/codec checks still required)"
            )
    nrf_sd = "SD apply OK" in combined or bool(
        re.search(r"\bbl:SD\b", combined)
    )
    nrf_qspi = "QSPI apply OK" in combined or bool(
        re.search(r"\bbl:QSPI\b", combined)
    )
    qspi_store = re.search(r"\bQSPI store:(ERR\s+)?(\d+)K\b", combined)
    if nrf_qspi and qspi_store and (
        qspi_store.group(1) is not None or int(qspi_store.group(2)) == 0
    ):
        raise OtaError(
            "destination bootloader supports QSPI apply, but the application "
            "reports `QSPI store:ERR 0K`; check the exact-board firmware, "
            "flash wiring, and flash power before downloading"
        )
    if platform == "nrf52" and (
        "NO mota-apply" in combined
        or "NO SD mota-apply" in combined
        or "NO QSPI mota-apply" in combined
        or bool(re.search(r"\bbl:NONE\b", combined))
    ):
        version = bootloader_version or "unknown version"
        raise OtaError(
            f"destination nRF52 bootloader {version} cannot apply this mOTA; "
            "install the exact-board OTAFIX bootloader first"
        )
    hw_match = re.search(r"\bhw=([^ |]+)", status)
    hw_id = hw_match.group(1) if hw_match and hw_match.group(1) != "?" else None
    bootloader_abi = None
    bootloader_codecs = None
    caps_match = re.search(
        r"\babi=(\d+)\s+codecs=0x([0-9A-Fa-f]+)", combined
    )
    if caps_match:
        bootloader_abi = int(caps_match.group(1))
        bootloader_codecs = int(caps_match.group(2), 16)
    elif platform == "nrf52":
        if getattr(args, "package_kind", "application") != "application":
            raise OtaError(
                "bootloader packages require a directly reported mOTA ABI and "
                "codec mask; upgrade the application to expose complete "
                "bootloader diagnostics before retrying"
            )
        try:
            adaptive_caps = query_adaptive_bootloader_caps(
                controller, args.target, status, self_status, hw_id,
                verified_bootloader=verified_bootloader,
            )
        except OtaError as exc:
            raise OtaError(
                "cannot verify the destination's mOTA ABI and codec mask from "
                f"adaptive diagnostics: {exc}; upgrade the application to expose "
                "complete bootloader diagnostics before retrying"
            ) from exc
        if adaptive_caps is None:
            raise OtaError(
                "destination nRF52 application does not report a compatible "
                "mOTA ABI and codec mask in `ota self`; upgrade the application "
                "to expose complete bootloader diagnostics before retrying"
            )
        bootloader_abi, bootloader_codecs = adaptive_caps
    if (
        platform == "nrf52"
        and getattr(args, "package_kind", "application") == "application"
        and "storage unsafe:" in self_status
    ):
        raise OtaError("destination reports unsafe application OTA storage")
    estimate = staging_estimate_kib(self_status)
    if estimate is not None:
        if platform != "nrf52" or nrf_sd or nrf_qspi:
            raise OtaError("internal staging estimate conflicts with destination storage")
        print(f"[destination] estimated same-size delta container capacity: {estimate} KiB")
    current_version = None
    current_version_source = None
    try:
        stats = retry_transmission_bounded(
            lambda: controller.remote_command(
                args.target, "ota stats", retry=False
            ),
            f"optional `ota stats` version probe on {args.target}",
        )
        version_match = re.search(r"\bfw (v\d+\.\d+\.\d+(?:\.\d+)?)\b", stats)
        if version_match:
            current_version = version_match.group(1)
            current_version_source = "ota stats"
    except OtaError as exc:
        print(
            f"[warn] optional `ota stats` version probe failed; "
            f"falling back directly to `ver`: {exc}"
        )
    if current_version is None:
        version_reply = controller.remote_command(args.target, "ver")
        version_value = extract_reply_version(version_reply)
        if version_value is None:
            raise OtaError(
                f"could not read destination firmware version from `ver`: {version_reply}"
            )
        current_version = format_version(version_value)
        current_version_source = "ver"
    target = TargetInfo(
        name=args.target,
        target_id=target_id,
        base_hash=base_hash,
        platform=platform,
        nrf_sd=nrf_sd,
        hw_id=hw_id,
        bootloader_version=bootloader_version,
        bootloader_abi=bootloader_abi,
        bootloader_codecs=bootloader_codecs,
        status=status,
        self_status=self_status,
        current_version=current_version,
        current_version_source=current_version_source,
        nrf_qspi=nrf_qspi,
        max_block_size=max_block_size,
    )
    if getattr(args, "package_kind", "application") == "bootloader":
        return query_bootloader_target(controller, target)
    return target


def parse_temp_radio(value: str) -> tuple[float, float, int, int, int]:
    parts = value.split(",")
    if len(parts) != 5:
        raise argparse.ArgumentTypeError("expected freq,bw,sf,cr,minutes")
    try:
        freq, bandwidth = float(parts[0]), float(parts[1])
        sf, cr, minutes = (int(part) for part in parts[2:])
    except ValueError as exc:
        raise argparse.ArgumentTypeError("TempRadio values must be numeric") from exc
    valid_bandwidths = (
        7.8, 10.4, 15.6, 20.8, 31.25, 41.7, 62.5, 125.0, 250.0, 500.0,
    )
    bandwidth_valid = any(abs(bandwidth - allowed) <= 0.001 for allowed in valid_bandwidths)
    if not 150 <= freq <= 2500 or not 5 <= sf <= 12 or not 5 <= cr <= 8 or not 1 <= minutes <= 10080:
        raise argparse.ArgumentTypeError("invalid TempRadio range")
    if minutes < MIN_TEMP_RADIO_WINDOW_MINUTES:
        raise argparse.ArgumentTypeError(
            f"TempRadio window must be at least {MIN_TEMP_RADIO_WINDOW_MINUTES} minutes"
        )
    if not bandwidth_valid:
        raise argparse.ArgumentTypeError(
            "bandwidth must be one of 7.8,10.4,15.6,20.8,31.25,41.7,62.5,125,250,500"
        )
    return freq, bandwidth, sf, cr, minutes


def set_temp_radio_minutes(args: argparse.Namespace) -> None:
    """Override only the lease length while retaining the selected radio tuple."""
    minutes = getattr(args, "temp_radio_minutes", None)
    if minutes is not None:
        if minutes < MIN_TEMP_RADIO_WINDOW_MINUTES or minutes > 10080:
            raise argparse.ArgumentTypeError(
                f"TempRadio window must be at least {MIN_TEMP_RADIO_WINDOW_MINUTES} minutes (maximum 10080)"
            )
        args.temp_radio = args.temp_radio.rsplit(",", 1)[0] + f",{minutes}"


def recommended_temp_radio_minutes(
    args: argparse.Namespace, *, include_install: bool = True,
) -> int:
    """Worst-case timeout budget, offered as guidance rather than a lease minimum."""
    relays = len(args.relay)
    remote_setup_seconds = (1 + relays) * args.reply_timeout
    source_setup_seconds = (
        0 if args.source_already_temp or args.source_shares_controller else 30
    )
    final_reply_count = (4 + relays) if include_install else 1
    hop_restore_seconds = 0
    if relays or (getattr(args, "ota_hops", None) or 0) > 0:
        # A policy restore needs a current read, absolute setter, and readback
        # on each remote participant plus the local source CLI.
        hop_restore_seconds = 3 * ((1 + relays) * args.reply_timeout + 30)
    required_seconds = (
        remote_setup_seconds
        + source_setup_seconds
        + TEMP_RADIO_SWITCH_DELAY_SECONDS
        + getattr(args, "seeder_prepare_wait", DEFAULT_SEEDER_PREPARE_WAIT_SECONDS)
        + args.seeder_start_wait
        + args.discovery_timeout
        + args.transfer_timeout_minutes * 60
        + adaptive_poll_ceiling(args.poll_seconds)
        + args.reply_timeout * final_reply_count
        + relays * RELAY_TIMING_COMMANDS_PER_RELAY * args.reply_timeout
        + hop_restore_seconds
    )
    return required_seconds // 60 + 1


def warn_short_temp_radio_window(
    args: argparse.Namespace, *, include_install: bool = True,
) -> None:
    recommended = recommended_temp_radio_minutes(args, include_install=include_install)
    selected = args.temp_values[4]
    if selected < recommended:
        print(
            f"warning: TempRadio window is {selected} minutes; {recommended} minutes "
            "covers the combined worst-case setup, seeder preparation, discovery, "
            "transfer, and "
            "final checks. Continuing; the lease may expire before OTA completes.",
            file=sys.stderr,
        )


def prompt_for_125khz_temp_radio(
    args: argparse.Namespace, *, after_failed_rehearsal: bool = False,
) -> bool:
    """Offer the interactive 125-kHz SF5-to-SF7 path rehearsal ladder."""
    if (
        args.temp_values[1] != 250
        or args.prepare_only
        or args.yes
        or not sys.stdin.isatty()
    ):
        return False
    if after_failed_rehearsal:
        question = (
            "The 250 kHz rehearsal could not prove the temporary path, but "
            "all short leases expired and the normal path was verified. "
            "Try 125 kHz at SF5, then SF6 and SF7 if needed, with a fresh "
            "three-minute rehearsal and confirmation at each step? [y/N] "
        )
    else:
        question = (
            "Try TempRadio at 125 kHz SF5, then SF6 and SF7 if needed "
            "(confirming each setting before rehearsal and transfer)? [y/N] "
        )
    try:
        approved = input(question).strip().lower() in ("y", "yes")
    except EOFError:
        return False
    if not approved:
        return False
    freq, _bandwidth, _sf, cr, minutes = args.temp_values
    args.temp_values = (freq, 125.0, 5, cr, minutes)
    args.temp_radio = (
        f"{format_decimal(freq)},125,5,{cr},{minutes}"
    )
    print(
        f"[preflight] selected {args.temp_radio}; the transfer window remains "
        f"{minutes} minutes"
    )
    warn_short_temp_radio_window(args, include_install=not args.no_install)
    return True


def prompt_for_next_125khz_sf(args: argparse.Namespace) -> bool:
    """Advance one SF only after a cleanly returned failed path rehearsal."""
    freq, bandwidth, sf, cr, minutes = args.temp_values
    if (
        bandwidth != 125
        or sf not in (5, 6)
        or args.prepare_only
        or args.yes
        or not sys.stdin.isatty()
    ):
        return False
    next_sf = sf + 1
    try:
        approved = input(
            f"125 kHz SF{sf} could not prove the temporary path. All short "
            f"leases expired and the normal path was verified. Try a fresh "
            f"three-minute rehearsal at SF{next_sf}? [y/N] "
        ).strip().lower() in ("y", "yes")
    except EOFError:
        return False
    if not approved:
        return False
    args.temp_values = (freq, bandwidth, next_sf, cr, minutes)
    args.temp_radio = (
        f"{format_decimal(freq)},125,{next_sf},{cr},{minutes}"
    )
    print(
        f"[preflight] selected {args.temp_radio}; the transfer window remains "
        f"{minutes} minutes"
    )
    warn_short_temp_radio_window(args, include_install=not args.no_install)
    return True


_SOURCE_TERMINAL_HEADER = re.compile(
    r"(?m)^===== MeshCore (?:Full )?Companion Terminal =====[ \t]*$"
)
_SOURCE_CLI_ERROR_LINE = re.compile(
    r"^[ \t]*(?:->[ \t]*)?(?:error|err|fail|unknown[ \t]+command)\b",
    re.IGNORECASE | re.MULTILINE,
)


def parse_source_terminal_banner(value: str) -> tuple[str, str]:
    """Read one Full/Companion welcome identity, not an advert or cached name."""
    text = value.replace("\r", "")
    headers = list(_SOURCE_TERMINAL_HEADER.finditer(text))
    if len(headers) != 1:
        raise OtaError("OTA source did not expose one fresh Companion terminal banner")
    tail = text[headers[0].end():]
    # meshcli raw output strips trailing spaces from a standalone USB prompt.
    prompt = re.search(r"\n>(?:[ \t]|(?=\n|$))", tail)
    if prompt is None:
        raise OtaError("OTA source Companion banner did not reach its terminal prompt")
    banner = tail[:prompt.start()]
    keys = re.findall(r"(?m)^[0-9A-Fa-f]{64}$", banner)
    welcome = re.findall(
        r"(?:^|\n)WELCOME[^\n]*\n([0-9A-Fa-f]{64})\nCompanion [^\n]+", banner,
    )
    if len(keys) != 1 or welcome != keys:
        raise OtaError("OTA source Companion banner did not expose one exact public key after WELCOME")
    return keys[0].lower(), tail[prompt.end():]


def _source_cli_response_text(value: str) -> str:
    """Exclude a validated welcome banner from command reply classification."""
    text = value.replace("\r", "")
    header = _SOURCE_TERMINAL_HEADER.search(text)
    if header is None:
        return text
    _, response = parse_source_terminal_banner(text)
    banner_end = len(text) - len(response)
    # Preserve errors outside the welcome record and unexpected rejection
    # lines mixed into it. A valid welcome key cannot hide a real failure.
    banner_errors = [line for line in text[header.start():banner_end].splitlines()
                     if _SOURCE_CLI_ERROR_LINE.search(line)]
    return "\n".join((text[:header.start()], *banner_errors, response))


def source_cli_command(
    args: argparse.Namespace,
    command_text: str,
    check: bool = True,
    *,
    bounded: bool = False,
    deadline: float | None = None,
    retry: bool = True,
    full_companion_identity: bool = False,
) -> str:
    if not command_text.strip() or any(c in command_text for c in "\r\n\0"):
        raise OtaError("source command must be one nonempty line")
    if retry and command_text.strip().lower().startswith("tempradio "):
        raise OtaError(
            f"{command_text!r} requires state-aware retry handling"
        )
    if full_companion_identity and command_text != "ver":
        raise OtaError("a Companion identity probe must use the read-only ver command")
    serial_port = args.source_cli_serial or args.source_serial
    tcp_console = args.source_cli_tcp
    if not serial_port and not tcp_console:
        if check:
            raise OtaError(
                "a source CLI connection is required to enable TempRadio (or use --source-already-temp)"
            )
        return ""

    def run_once() -> str:
        terminal_key = None
        operation_timeout = getattr(args, "source_cli_timeout", 30.0)
        if deadline is not None:
            remaining = deadline - time.monotonic()
            if remaining <= 0:
                raise TransmissionError(
                    f"source command {command_text!r} exceeded the "
                    "three-minute rehearsal lease"
                )
            operation_timeout = min(operation_timeout, remaining)
        if tcp_console:
            host, port = split_host_port(tcp_console, 5002)
            socket_deadline = time.monotonic() + operation_timeout

            def remaining_socket_timeout() -> float:
                remaining = socket_deadline - time.monotonic()
                if remaining <= 0:
                    raise TimeoutError(
                        f"source TCP command {command_text!r} timed out"
                    )
                return min(10.0, remaining)

            try:
                with socket.create_connection(
                    (host, port), timeout=remaining_socket_timeout()
                ) as connection:
                    greeting = bytearray()
                    while b"\r\n> " not in greeting and len(greeting) < 4096:
                        connection.settimeout(remaining_socket_timeout())
                        chunk = connection.recv(512)
                        if not chunk:
                            break
                        greeting.extend(chunk)
                    greeting_text = greeting.decode("utf-8", "replace")
                    if b"\r\n> " not in greeting or re.search(
                        r"(?:^|\n)\s*(?:error|err|fail)\b", greeting_text, re.IGNORECASE
                    ):
                        raise OtaError(
                            "source TCP console did not become ready: "
                            f"{greeting_text.strip() or 'no greeting'}"
                        )
                    expected_terminal_key = getattr(
                        args, "shared_source_public_key", None
                    )
                    if full_companion_identity:
                        terminal_key, _ = parse_source_terminal_banner(greeting_text)
                    if expected_terminal_key is not None:
                        banner_keys = re.findall(
                            r"(?:^|\r?\n)([0-9A-Fa-f]{64})(?=\r?\n)",
                            greeting_text,
                        )
                        if len(banner_keys) != 1:
                            raise OtaError(
                                "shared Full Companion terminal banner did not expose "
                                "one exact public key"
                            )
                        actual_terminal_key = banner_keys[0].lower()
                        if actual_terminal_key != str(expected_terminal_key).lower():
                            raise OtaError(
                                "shared Full Companion terminal identity mismatch: "
                                f"expected {str(expected_terminal_key).lower()}, "
                                f"got {actual_terminal_key}"
                            )
                    connection.sendall(command_text.encode("utf-8") + b"\r\n")
                    response = bytearray()
                    while b"\r\n> " not in response and len(response) < 4096:
                        connection.settimeout(remaining_socket_timeout())
                        chunk = connection.recv(512)
                        if not chunk:
                            break
                        response.extend(chunk)
            except (OSError, UnicodeError) as exc:
                raise TransmissionError(f"source TCP console failed: {exc}") from exc
            text = response.decode("utf-8", "replace")
            # Legacy port 5002 prefixes its bounded OTA reply with `->`.
            # Full Companion now exposes the same terminal as USB and writes
            # the command reply directly. Accept both wire formats so current
            # automation can manage old and new source firmware.
            match = re.search(
                r"(?:^|\r?\n)[ \t]*(?:->[ \t]*)?(.*?)\r?\n>[ \t]*$",
                text,
                re.DOTALL,
            )
            if not match:
                raise TransmissionError(
                    f"source TCP console returned no command reply: {text.strip() or 'no output'}"
                )
            output = match.group(1).strip()
            if not output:
                raise TransmissionError("source TCP console returned an empty reply")
        else:
            wire_command = command_text
            if (full_companion_identity or getattr(args, "source_full_companion", False)
                    or getattr(args, "source_companion_terminal", False)):
                # meshcli raw mode keeps one serial open while writing this
                # compound command. STOP first makes this independent of the
                # port's current state: ASCII consumes it and returns to
                # Binary, while Binary ignores it as an ordinary bounded line.
                # START can then enter ASCII deterministically.
                wire_command = (
                    f"{COMPANION_TERMINAL_STOP}\r"
                    f"{COMPANION_TERMINAL_START}\r"
                    f"{command_text}\r"
                    f"{COMPANION_TERMINAL_STOP}\r"
                )
            command = [
                args.meshcli,
                "-r",
                "-c", "off",
                "-s", serial_port,
                "-b", str(args.source_baud),
                wire_command,
            ]
            try:
                result = run_checked(
                    command,
                    label=f"source command {command_text.split()[0]}",
                    timeout=operation_timeout,
                )
            except OtaError as exc:
                raise TransmissionError(f"source CLI link failed: {exc}") from exc
            output = f"{result.stdout}\n{result.stderr}".strip()
        response_output = _source_cli_response_text(output)
        lowered = response_output.lower()
        if _SOURCE_CLI_ERROR_LINE.search(response_output):
            raise OtaError(f"source rejected {command_text!r}: {output}")
        if full_companion_identity:
            version_output = output.replace("\r", "")
            if not tcp_console:
                terminal_key, version_output = parse_source_terminal_banner(output)
            replies = re.findall(r"(?m)^[ \t]*(?:>[ \t]*)?Companion [^\n]+", version_output)
            if len(replies) != 1 or extract_reply_version(replies[0]) is None:
                raise OtaError("OTA source Companion did not confirm a live ver reply after its identity banner")
            # Normalize only after this same connection supplied a complete
            # welcome key AND replied to ver. No key from a previous connection.
            output = f"> {terminal_key}"
        if (
            command_text.startswith("tempradio ")
            and "ok - temp params " not in lowered
        ):
            raise OtaError(
                f"source did not confirm {command_text!r}: {output or 'no output'}"
            )
        if output:
            print(f"[source] {output}")
        return output

    if check:
        label = f"{command_text!r} on OTA source"
        if not retry:
            return run_once()
        if deadline is not None:
            return retry_transmission_before_deadline(run_once, label, deadline)
        retry = retry_transmission_bounded if bounded else retry_transmission
        return retry(run_once, label)
    try:
        return run_once()
    except OtaError:
        return ""


def source_cli_reply_is_unsupported(value: str) -> bool:
    """Recognize only an explicit legacy/unsupported-command response."""
    lowered = value.lower()
    return any(
        marker in lowered
        for marker in (
            "unknown command",
            "command not found",
            "unknown setting",
            "not supported",
            "unsupported",
        )
    )


def optional_source_cli_command(
    args: argparse.Namespace,
    command_text: str,
    *,
    deadline: float | None = None,
) -> str | None:
    """Run an optional source command without hiding transport failures.

    ``None`` means that the source explicitly rejected the command as a legacy
    or unsupported operation.  A silent reply, timeout, broken serial/TCP link,
    or any other rejection is unsafe and remains an error.
    """
    try:
        reply = source_cli_command(
            args, command_text, bounded=True, deadline=deadline
        )
    except TransmissionError:
        raise
    except OtaError as exc:
        if source_cli_reply_is_unsupported(str(exc)):
            return None
        raise
    if source_cli_reply_is_unsupported(reply):
        return None
    if not reply.strip():
        raise OtaError(
            f"OTA source returned an empty reply to optional command "
            f"{command_text!r}"
        )
    return reply


def preflight_source_cli(args: argparse.Namespace) -> None:
    if not (args.source_serial or args.source_cli_serial or args.source_cli_tcp):
        return

    def valid_status(value: str) -> bool:
        full_seeder = "OTA seeder" in value and "install:disabled" in value
        return full_seeder or ("OTA |" in value and "target:" in value)

    serial_port = args.source_cli_serial or args.source_serial
    if serial_port:
        # Ordinary repeaters and current ASCII-first Full Companions answer the
        # raw probe directly. Older or already-binary Full Companions need a
        # terminal wrapper. Its STOP/START preamble is deliberately safe in
        # either mode, so this fallback does not assume that closing the first
        # raw probe caused an observable USB disconnect.
        args.source_companion_terminal = False
        output = source_cli_command(args, "ota status", check=False)
        if not valid_status(output):
            args.source_companion_terminal = True
            output = source_cli_command(args, "ota status")
    else:
        output = source_cli_command(args, "ota status")

    if not valid_status(output):
        raise OtaError(
            "OTA source did not return a valid `ota status`. Use an OTA-enabled "
            "repeater raw text CLI, nRF52 full Companion USB port, or "
            "companion_radio_full TCP terminal."
        )
    args.source_full_companion = "OTA seeder" in output and "install:disabled" in output


def has_managed_source_cli(args: argparse.Namespace) -> bool:
    """Return whether this run can safely inspect and restore its OTA source."""
    return bool(
        getattr(args, "source_serial", None)
        or getattr(args, "source_cli_serial", None)
        or getattr(args, "source_cli_tcp", None)
    )


def ensure_controller_clock_safe(
    controller: Controller,
    *,
    timeout: float = TEMP_RADIO_PREFLIGHT_OPERATION_TIMEOUT_SECONDS,
) -> int:
    """Advance a stale controller clock without ever moving it backward.

    Remote login and CLI replay guards authenticate the companion's packet
    timestamp.  Radio reachability therefore cannot be tested safely until the
    local controller is on a credible clock.  The firmware's binary set-time
    command rejects backward changes; readback proves that property and catches
    a transport reporting success for the wrong endpoint.
    """
    host_before = int(time.time())
    before = controller.get_clock(timeout=timeout)
    lead = before - host_before
    if lead > TEMP_RADIO_CLOCK_MAX_AHEAD_SECONDS:
        raise OtaError(
            "controller clock is "
            f"{lead}s ahead of this host (maximum allowed is "
            f"{TEMP_RADIO_CLOCK_MAX_AHEAD_SECONDS}s); refusing to move it "
            "backward or send replay-sensitive LoRa commands"
        )

    if before < host_before:
        controller.sync_clock_forward(timeout=timeout)
        after = controller.get_clock(timeout=timeout)
        host_after = int(time.time())
        if after < before:
            raise OtaError(
                "controller clock moved backward during forward-only sync"
            )
        if after < host_before:
            raise OtaError(
                "controller clock sync did not advance to the host clock"
            )
        if after - host_after > TEMP_RADIO_CLOCK_MAX_AHEAD_SECONDS:
            raise OtaError(
                "controller clock readback is more than ten minutes ahead of "
                "this host"
            )
        print(
            f"[clock] advanced controller from {before} to {after}; exact "
            "readback passed"
        )
        return after

    if lead > 0:
        print(
            f"[clock] controller is {lead}s ahead of this host; preserving "
            "its monotonic clock"
        )
    else:
        print(f"[clock] controller epoch {before} matches this host")
    return before


def parse_source_clock_window(reply: str, label: str) -> tuple[int, int]:
    """Parse the minute-resolution UTC clock exposed by text CLIs."""
    matches = re.findall(
        r"(?<!\d)(\d{1,2}):(\d{2})\s*-\s*"
        r"(\d{1,2})/(\d{1,2})/(\d{4})\s+UTC(?!\w)",
        reply,
        re.IGNORECASE,
    )
    if len(matches) != 1:
        raise OtaError(
            f"{label} clock returned {len(matches)} unambiguous UTC values"
        )
    hour, minute, day, month, year = (int(value) for value in matches[0])
    try:
        start = int(
            datetime(
                year, month, day, hour, minute, tzinfo=timezone.utc
            ).timestamp()
        )
    except ValueError as exc:
        raise OtaError(f"{label} returned an invalid UTC clock") from exc
    return start, start + 59


def read_source_clock_window(
    args: argparse.Namespace,
) -> tuple[int, int]:
    reply = source_cli_command(args, "clock", bounded=True)
    return parse_source_clock_window(reply, "OTA source")


def ensure_source_clock_safe(
    args: argparse.Namespace,
) -> tuple[int, int]:
    """Forward-sync a managed text-CLI source and verify minute readback.

    The terminal does not reveal seconds.  A displayed minute which contains
    the host epoch is therefore neither known-behind nor known-ahead and must
    not receive an exact-host ``time`` write: by command arrival, that value
    can already be backward. Only a source whose *entire* minute window is
    behind is advanced, using a guarded future value and one readback.
    """
    host_before = int(time.time())
    before_start, before_end = read_source_clock_window(args)
    # The terminal exposes only a minute.  Use the end of that uncertainty
    # window: accepting solely from the displayed minute's first second could
    # silently admit a clock up to 59 seconds beyond the ten-minute limit.
    if before_end - host_before > TEMP_RADIO_CLOCK_MAX_AHEAD_SECONDS:
        raise OtaError(
            "OTA source clock cannot be proven within ten minutes of this "
            "host at minute resolution; refusing to move it backward"
        )

    # Advance only when every possible second represented by the terminal is
    # behind the host sample. If the windows overlap, preserve the source: an
    # exact-host request could be backward even before it reaches firmware.
    if before_end < host_before:
        request_sample = int(time.time())
        guarded_minimum = (
            max(host_before, request_sample, before_end)
            + TEMP_RADIO_SOURCE_CLOCK_PIN_LEAD_SECONDS
        )
        # Ask for a whole-minute boundary. A subsequent minute-only readback
        # can then prove the write by its lower bound. With an arbitrary
        # seconds value, a display of the same minute would not prove whether
        # firmware reached the requested second.
        requested = ((guarded_minimum + 59) // 60) * 60
        if (
            requested + 59 - request_sample
            > TEMP_RADIO_CLOCK_MAX_AHEAD_SECONDS
        ):
            raise OtaError(
                "safe OTA source forward-clock request would exceed the "
                "ten-minute drift policy"
            )
        reply_lost = False
        backward_rejected = False
        try:
            reply = source_cli_command(
                args,
                f"time {requested}",
                bounded=True,
                retry=False,
            )
        except TransmissionError as exc:
            reply_lost = True
            print(
                "[clock] OTA source time acknowledgement was unavailable "
                f"({exc}); resolving with readback"
            )
        except OtaError as exc:
            if "cannot go backwards" not in str(exc).lower():
                raise
            backward_rejected = True
            print(
                "[clock] OTA source rejected the guarded fixed epoch as "
                "backward; resolving once with readback"
            )
        else:
            lowered = reply.lower()
            backward_rejected = "cannot go backwards" in lowered
            if "clock set" not in lowered and not backward_rejected:
                raise OtaError(
                    "OTA source returned no forward-sync acknowledgement: "
                    f"{reply or 'empty reply'}"
                )
        after_start, after_end = read_source_clock_window(args)
        host_after = int(time.time())
        if after_end < before_start:
            raise OtaError(
                "OTA source clock moved backward during forward-only sync"
            )
        if after_start < requested:
            raise OtaError(
                "OTA source clock readback did not reach the requested "
                "guarded epoch"
            )
        if after_end - host_after > TEMP_RADIO_CLOCK_MAX_AHEAD_SECONDS:
            raise OtaError(
                "OTA source clock readback cannot be proven within ten "
                "minutes of this host at minute resolution"
            )
        if reply_lost:
            outcome = "lost acknowledgement; "
        elif backward_rejected:
            outcome = "backward rejection resolved; "
        else:
            outcome = ""
        print(
            f"[clock] {outcome}OTA source forward-sync readback passed "
            f"({after_start}-{after_end})"
        )
        return after_start, after_end

    if before_start <= host_before <= before_end:
        print(
            "[clock] OTA source minute contains the host epoch; preserving "
            "its monotonic clock without an ambiguous seconds-level write"
        )
    else:
        print(
            f"[clock] OTA source is {before_start - host_before}s ahead at "
            "minute resolution; preserving its monotonic clock"
        )
    return before_start, before_end


def require_shared_clock_agreement(
    controller_epoch: int,
    source_window: tuple[int, int],
) -> None:
    """Bind the shared Binary and terminal views to the same device RTC."""
    lower, upper = source_window
    tolerance = TEMP_RADIO_CLOCK_READ_TOLERANCE_SECONDS
    if controller_epoch < lower - tolerance or controller_epoch > upper + tolerance:
        raise OtaError(
            "shared source terminal clock does not agree with the Binary "
            f"controller clock: controller={controller_epoch}, "
            f"terminal={lower}-{upper}"
        )


def read_lora_ota_participant_versions(
    controller: Controller,
    args: argparse.Namespace,
    target: TargetInfo,
) -> dict[str, int | None]:
    """Read every version that can transmit during the maintenance window."""
    versions: dict[str, int | None] = {
        "destination": (
            parse_version(target.current_version)
            if target.current_version else None
        )
    }

    try:
        controller_text, controller_version = controller.get_firmware_version()
        versions["controller"] = controller_version
        print(f"[rxps] controller version {controller_text}")
    except TransmissionStopped:
        raise
    except OtaError as exc:
        versions["controller"] = None
        print(f"[rxps] controller version unavailable: {exc}")

    if getattr(args, "source_shares_controller", False):
        versions["source"] = versions["controller"]
        print("[rxps] source version is the shared controller version")
    elif getattr(args, "source_already_temp", False) and not (
        getattr(args, "source_cli_serial", None)
        or getattr(args, "source_cli_tcp", None)
    ):
        versions["source"] = None
        print("[rxps] source version unavailable (--source-already-temp)")
    else:
        try:
            source_reply = source_cli_command(args, "ver", bounded=True)
            source_version = extract_reply_version(source_reply)
            versions["source"] = source_version
            if source_version is None:
                print("[rxps] source returned no parseable version")
        except TransmissionStopped:
            raise
        except OtaError as exc:
            versions["source"] = None
            print(f"[rxps] source version unavailable: {exc}")

    for relay_name, relay_password in getattr(args, "relay_values", []):
        label = f"relay:{relay_name}"
        try:
            reply = retry_transmission_bounded(
                lambda: controller.remote_command(
                    relay_name,
                    "ver",
                    password=relay_password,
                    retry=False,
                ),
                f"optional `ver` probe on relay {relay_name}",
            )
            versions[label] = extract_reply_version(reply)
            if versions[label] is None:
                print(f"[rxps] {relay_name} returned no parseable version")
        except TransmissionStopped:
            raise
        except OtaError as exc:
            versions[label] = None
            print(f"[rxps] {relay_name} version unavailable: {exc}")

    for label, version in versions.items():
        rendered = format_version(version) if version is not None else "unknown"
        print(f"[rxps] participant {label}={rendered}")
    return versions


def participants_support_adaptive_preamble(
    versions: dict[str, int | None],
) -> bool:
    return bool(versions) and all(
        version is not None
        and version >= RXPS_ADAPTIVE_PREAMBLE_MIN_VERSION
        for version in versions.values()
    )


def verify_shared_source_identity(
    controller: Controller,
    args: argparse.Namespace,
) -> None:
    """Prove that a TCP source is the controller's own Full Companion."""
    if not getattr(args, "source_shares_controller", False):
        return
    source_host, _source_port = split_host_port(args.source_tcp, 5001)
    cli_host, _cli_port = split_host_port(args.source_cli_tcp, 5002)
    if source_host.lower() != cli_host.lower():
        raise OtaError(
            "shared source data and CLI endpoints must use the same host"
        )
    api_host = f"[{source_host}]:5000" if ":" in source_host else f"{source_host}:5000"
    api_args = argparse.Namespace(
        meshcli=args.meshcli,
        controller_serial=None,
        controller_tcp=api_host,
        controller_ble=None,
        controller_baud=args.controller_baud,
        reply_timeout=args.reply_timeout,
    )
    controller_key = controller.get_public_key().lower()
    if controller.connection == ["-t", source_host, "-p", "5000"]:
        source_key = controller_key
    else:
        source_api = Controller(api_args, "", persistent=False)
        source_key = source_api.get_public_key()
    if source_key != controller_key:
        raise OtaError(
            "--source-shares-controller identity mismatch: controller is "
            f"{controller_key}, source host is {source_key}"
        )
    # Port 5002's fresh terminal banner exposes the same complete node key.
    # Bind it to the already-proven Binary key, then use supported `ver` as a
    # live terminal challenge. Full Companion intentionally does not implement
    # the repeater-only `get public.key` command.
    args.shared_source_public_key = source_key
    version_reply = source_cli_command(args, "ver", bounded=True)
    if extract_reply_version(version_reply) is None:
        raise OtaError(
            "shared Full Companion terminal did not answer supported `ver`: "
            f"{version_reply or 'no output'}"
        )
    print(
        f"[source] verified shared Full Companion Binary and terminal "
        f"identity {source_key}"
    )


class SeederProcess:
    READY_PATTERN = re.compile(r"(?mi)^\s*\[dev\]\s+COUNT\s*->\s*\d+\b")
    PREPARE_PATTERN = re.compile(
        r"(?mi)^[ \t]*preparing raw-DEFLATE transport\b.*\bbefore opening the link\b"
    )
    PREPARE_PROGRESS_PATTERN = re.compile(
        r"(?mi)^[ \t]*compressed (\d+)/(\d+) blocks[ \t\r]*$"
    )
    ATTACH_ERROR_PATTERN = re.compile(
        r"(?mi)^\s*\[dev\].*\b(?:ERR|ERROR)\b|"
        r"folder\s+(?:is\s+)?already\s+(?:owned|attached)|"
        r"could not (?:attach|enter).*folder"
    )

    def __init__(self, args: argparse.Namespace, served_dir: Path, work_dir: Path):
        self.args = args
        self.log_path = work_dir / "motatool-serve.log"
        self.log_file = None
        self.process: subprocess.Popen[str] | None = None
        command = [args.motatool, "serve", "--dir", str(served_dir), "-v"]
        if args.source_serial:
            command.extend([
                "--serial", args.source_serial,
                "--baud", str(args.source_baud),
            ])
        else:
            command.extend(["--tcp", args.source_tcp])
        self.command = command

    def start(self) -> None:
        print(f"[seeder] log: {self.log_path}")
        self.log_file = self.log_path.open("w", encoding="utf-8")
        creationflags = 0
        if os.name == "nt":
            creationflags = getattr(subprocess, "CREATE_NEW_PROCESS_GROUP", 0)
        try:
            self.process = subprocess.Popen(
                self.command,
                text=True,
                stdout=self.log_file,
                stderr=subprocess.STDOUT,
                creationflags=creationflags,
            )
        except FileNotFoundError as exc:
            self._close_log()
            raise OtaError(f"required command was not found: {self.args.motatool}") from exc
        self._wait_until_attached()
        print("[seeder] running (device COUNT confirmed)")

    def _close_log(self) -> None:
        log_file = self.log_file
        self.log_file = None
        if log_file is not None and not log_file.closed:
            try:
                log_file.close()
            except OSError as exc:
                print(
                    f"WARNING: could not close seeder log {self.log_path}: {exc}",
                    file=sys.stderr,
                )

    def _read_log(self) -> str:
        if self.log_file is not None and not self.log_file.closed:
            try:
                self.log_file.flush()
            except OSError:
                # The subprocess writes directly to this descriptor. A parent
                # flush failure must not hide bytes already readable on disk.
                pass
        return self.log_path.read_text(encoding="utf-8", errors="replace")

    def _log_tail(self) -> str:
        try:
            detail = self._read_log()
        except OSError as exc:
            return f"could not read seeder log: {exc}"
        return detail[-4096:].strip() or "no seeder log output"

    def ensure_running(self, context: str = "") -> None:
        if self.process is None:
            raise OtaError("motatool seeder is not running")
        return_code = self.process.poll()
        if return_code is not None:
            suffix = f" {context}" if context else ""
            raise OtaError(
                f"motatool seeder exited with status {return_code}{suffix}:\n"
                f"{self._log_tail()}"
            )

    def _wait_until_attached(self) -> None:
        started = time.monotonic()
        attach_deadline = started + self.args.seeder_start_wait
        prepare_wait = getattr(
            self.args, "seeder_prepare_wait", DEFAULT_SEEDER_PREPARE_WAIT_SECONDS
        )
        prepare_deadline = started + prepare_wait
        preparing = False
        prepared = False
        last_progress = None
        next_notice = started + 30
        while True:
            self.ensure_running("during startup")
            detail = self._log_tail()
            if self.ATTACH_ERROR_PATTERN.search(detail):
                raise OtaError(
                    "motatool seeder was rejected by the device while "
                    f"attaching:\n{detail}"
                )
            if self.READY_PATTERN.search(detail):
                return
            now = time.monotonic()
            if not prepared:
                progress = self.PREPARE_PROGRESS_PATTERN.findall(detail)
                latest_progress = tuple(map(int, progress[-1])) if progress else None
                if not preparing and (
                    self.PREPARE_PATTERN.search(detail) or latest_progress is not None
                ):
                    preparing = True
                    print(
                        "[seeder] preparing compressed blocks on the host; "
                        f"allowing up to {prepare_wait:g}s before the device "
                        "COUNT timer starts"
                    )
                if preparing:
                    if now >= prepare_deadline:
                        raise OtaError(
                            "motatool seeder host compression did not complete "
                            f"within {prepare_wait:g}s; the device COUNT timer has "
                            "not started. Increase --seeder-prepare-wait on a slow "
                            "host and leave enough TempRadio time for the transfer.\n"
                            f"{detail}"
                        )
                    if latest_progress is not None:
                        done, total = latest_progress
                        if done == total and total > 0:
                            prepared = True
                            preparing = False
                            attach_deadline = now + self.args.seeder_start_wait
                            print(
                                "[seeder] host compression complete; "
                                "waiting for the device COUNT acknowledgement"
                            )
                    if preparing and (
                        latest_progress != last_progress or now >= next_notice
                    ):
                        counts = (
                            f" ({latest_progress[0]}/{latest_progress[1]} blocks)"
                            if latest_progress is not None else ""
                        )
                        print(
                            f"[seeder] still compressing{counts}; "
                            f"{now - started:.0f}s elapsed"
                        )
                        last_progress = latest_progress
                        next_notice = now + 30
            remaining = (prepare_deadline if preparing else attach_deadline) - now
            if remaining <= 0:
                phase = " after host compression completed" if prepared else ""
                raise OtaError(
                    "motatool seeder did not receive the device COUNT "
                    f"acknowledgement within {self.args.seeder_start_wait:g}s{phase}:\n"
                    f"{detail}"
                )
            time.sleep(min(0.1, remaining))

    def payload_read_progress(self, package: MotaInfo) -> tuple[int, int, int]:
        """Return unique, total, and aggregate payload-block host reads.

        ``motatool serve -v`` logs each successful random-access read. A read
        at a payload block boundary means the source has reached that block's
        response job. Compressed transport instead names the logical block;
        its offsets are compressed-slice offsets, not package-file offsets.
        This run serves one package at native index zero. Count each successful
        compressed slice/retry as activity without counting its block twice.
        These reads are passive progress, not proof of destination completion;
        the monitor still requires the destination's exact ready-session reply.
        """
        try:
            detail = self._read_log()
        except OSError:
            return 0, math.ceil(package.payload_size / package.block_size), 0
        offsets = [
            int(match)
            for match in re.findall(r"\bREAD\s+\d+\s+@(\d+)\s+OK\b", detail)
        ]
        total = math.ceil(package.payload_size / package.block_size)
        boundaries = {
            package.payload_offset + index * package.block_size
            for index in range(total)
        }
        payload_reads = [
            (offset - package.payload_offset) // package.block_size
            for offset in offsets if offset in boundaries
        ]
        for block, offset in re.findall(
            r"\[dev\][ \t]+DEFLATE[ \t]+0[ \t]+block=([0-9]+)"
            r"[ \t]+@([0-9]+)[ \t]+OK(?=[ \t]*(?:\r?\n|$))", detail
        ):
            block_index, compressed_offset = int(block), int(offset)
            if block_index < total and compressed_offset <= 0xFFFF:
                payload_reads.append(block_index)
        return len(set(payload_reads)), total, len(payload_reads)

    def stop(self) -> None:
        process = self.process
        if process is not None and process.poll() is None:
            try:
                if os.name == "nt":
                    process.terminate()
                else:
                    process.send_signal(signal.SIGINT)
                process.wait(timeout=10)
            except (subprocess.TimeoutExpired, ProcessLookupError):
                process.kill()
                process.wait(timeout=5)
        # Keep ownership if shutdown fails: the child may still own the source
        # serial port. Once exit is confirmed, a log-close failure must not
        # prevent the caller from restoring radio and RXPS policies.
        self.process = None
        self._close_log()
        if process is not None:
            print("[seeder] stopped")


def parse_relay(value: str, default_password: str) -> tuple[str, str]:
    if "=" in value:
        name, password = value.split("=", 1)
        if not name or not password:
            raise OtaError("--relay must be NAME or NAME=PASSWORD")
        return name, password
    return value, default_password


def parse_rxps_settings(reply: str, label: str) -> RxpsSettings:
    detailed = re.fullmatch(
        r"\s*>?\s*(?:radio\.rxps(?:\.config)?\s+)?(on|off),level=(\d+),"
        r"preamble=(\d+),rx=(\d+),sleep=(\d+)\s*",
        reply,
        re.IGNORECASE,
    )
    if detailed is not None:
        level = int(detailed.group(2))
        preamble = int(detailed.group(3))
        rx_us = int(detailed.group(4))
        sleep_us = int(detailed.group(5))
        if (
            level > 10
            or preamble not in (0, 16, 32)
            or not RXPS_MIN_PERIOD_US <= rx_us <= RXPS_MAX_PERIOD_US
            or not RXPS_MIN_PERIOD_US <= sleep_us <= RXPS_MAX_PERIOD_US
        ):
            raise OtaError(f"could not read {label} RXPS config: {reply}")
        return RxpsSettings(
            enabled=detailed.group(1).lower() == "on",
            rx_us=rx_us,
            sleep_us=sleep_us,
            level=level,
            preamble=preamble,
        )

    match = re.fullmatch(
        r"\s*>?\s*(?:radio\.rxps\s+)?(on|off),(\d+),(\d+)\s*",
        reply,
        re.IGNORECASE,
    )
    if match is None:
        raise OtaError(f"could not read {label} RXPS state: {reply}")
    rx_us = int(match.group(2))
    sleep_us = int(match.group(3))
    if (
        not RXPS_MIN_PERIOD_US <= rx_us <= RXPS_MAX_PERIOD_US
        or not RXPS_MIN_PERIOD_US <= sleep_us <= RXPS_MAX_PERIOD_US
    ):
        raise OtaError(f"could not read {label} RXPS state: {reply}")
    return RxpsSettings(
        enabled=match.group(1).lower() == "on",
        rx_us=rx_us,
        sleep_us=sleep_us,
    )


def read_remote_rxps(
    controller: Controller,
    target_name: str,
    *,
    password: str | None = None,
) -> RxpsSettings:
    try:
        reply = controller.remote_command(
            target_name, "get radio.rxps.config", password=password
        )
        return parse_rxps_settings(reply, target_name)
    except TransmissionStopped:
        raise
    except OtaError as detailed_error:
        # Old firmware does not expose the saved level metadata. Query the
        # legacy form explicitly so its fixed periods can still be preserved.
        try:
            reply = controller.remote_command(
                target_name, "get radio.rxps", password=password
            )
            return parse_rxps_settings(reply, target_name)
        except TransmissionStopped:
            raise
        except OtaError as legacy_error:
            raise OtaError(
                f"could not read {target_name} RXPS state using current or "
                f"legacy CLI: {legacy_error}"
            ) from detailed_error


def read_source_rxps(args: argparse.Namespace) -> RxpsSettings:
    """Read the managed source's persisted RXPS preference exactly."""
    try:
        reply = source_cli_command(args, "get radio.rxps.config")
        return parse_rxps_settings(reply, "OTA source")
    except TransmissionStopped:
        raise
    except OtaError as detailed_error:
        # Older full-parser sources expose only the fixed receive/sleep
        # periods. They are still sufficient for an exact legacy restore.
        try:
            reply = source_cli_command(args, "get radio.rxps")
            return parse_rxps_settings(reply, "OTA source")
        except TransmissionStopped:
            raise
        except OtaError as legacy_error:
            raise OtaError(
                "could not read OTA source RXPS state using current or "
                f"legacy CLI: {legacy_error}"
            ) from detailed_error


def source_rxps_busy_retry_delay(retry_number: int) -> float:
    """Return a unique short cadence for each retry in the bounded window."""
    # 73 and 173 are coprime, so none of the 32 delays repeat. Their sum is
    # 9.366 seconds, and the varying 210-378 ms spacing avoids phase-locking
    # retries to a periodic RX/TX scheduler slot.
    return (210 + (((retry_number - 1) * 73) % 173)) / 1000


def mutate_source_rxps(args: argparse.Namespace, command: str) -> str:
    """Run one idempotent source RXPS mutation across short busy phases."""
    busy_retries = 0
    while True:
        try:
            return source_cli_command(args, command)
        except TransmissionStopped:
            raise
        except OtaError as exc:
            # The Full Companion emits this exact response only when the
            # driver rejected the change before updating or saving the RXPS
            # preference. It is therefore safe to replay an idempotent RXPS
            # mutation, unlike an arbitrary rejected or reply-lost command.
            busy = re.search(
                r"\bradio busy;\s*retry\b", str(exc), re.IGNORECASE
            )
            if busy is None:
                raise
            if busy_retries >= SOURCE_RXPS_BUSY_RETRY_LIMIT:
                raise OtaError(
                    "OTA source remained radio busy after "
                    f"{SOURCE_RXPS_BUSY_RETRY_LIMIT} bounded RXPS retries "
                    "and about 9.4 seconds of retry waits (command round-trip "
                    "time is additional)"
                ) from exc
            busy_retries += 1
            delay = source_rxps_busy_retry_delay(busy_retries)
            print(
                "[rxps] OTA source radio busy; retrying RXPS mutation in "
                f"{delay:.2f}s ({busy_retries}/{SOURCE_RXPS_BUSY_RETRY_LIMIT})"
            )
            time.sleep(delay)


def disable_source_rxps(
    args: argparse.Namespace,
    saved: RxpsSettings,
) -> bool:
    """Disable RXPS for a managed source and prove continuous receive mode."""
    if not saved.enabled:
        print("[rxps] OTA source was already off; leaving it unchanged")
        return False

    reply = mutate_source_rxps(args, "set radio.rxps off")
    if re.search(r"\boff\b", reply, re.IGNORECASE) is None:
        raise OtaError(f"OTA source did not confirm RXPS off: {reply}")
    verified = read_source_rxps(args)
    if verified.enabled:
        raise OtaError("OTA source RXPS did not read back as off")
    print("[rxps] OTA source temporarily off for TempRadio transfer")
    return True


def rxps_restore_command(saved: RxpsSettings) -> str:
    if saved.level is not None and 1 <= saved.level <= 10:
        if saved.preamble in (16, 32):
            return (
                f"set radio.rxps level {saved.level} "
                f"preamble {saved.preamble}"
            )
        return f"set radio.rxps level {saved.level}"
    return f"set radio.rxps {saved.rx_us} {saved.sleep_us}"


def restore_source_rxps(
    args: argparse.Namespace,
    saved: RxpsSettings,
) -> None:
    """Restore and verify a managed source's exact saved RXPS preference."""
    current = read_source_rxps(args)
    if saved.enabled:
        if current != saved:
            reply = mutate_source_rxps(args, rxps_restore_command(saved))
            if re.search(r"\bon\b", reply, re.IGNORECASE) is None:
                raise OtaError(f"OTA source did not restore RXPS: {reply}")
    elif current.enabled:
        reply = mutate_source_rxps(args, "set radio.rxps off")
        if re.search(r"\boff\b", reply, re.IGNORECASE) is None:
            raise OtaError(f"OTA source did not restore RXPS-off: {reply}")

    verified = read_source_rxps(args)
    if verified != saved:
        raise OtaError("OTA source RXPS settings did not restore exactly")
    print("[rxps] OTA source original RXPS settings restored")


def source_rxps_connection(args: argparse.Namespace) -> dict[str, object]:
    """Describe the managed CLI without retaining an admin credential."""
    serial_port = getattr(args, "source_cli_serial", None) or getattr(
        args, "source_serial", None
    )
    tcp_console = getattr(args, "source_cli_tcp", None)
    if serial_port:
        return {
            "kind": "serial",
            "endpoint": str(serial_port),
            "baud": getattr(args, "source_baud", None),
        }
    if tcp_console:
        return {
            "kind": "tcp-console",
            "endpoint": str(tcp_console),
        }
    raise OtaError("cannot preserve source RXPS without a managed source CLI")


def source_rxps_recovery_payload(
    args: argparse.Namespace,
    saved: RxpsSettings,
) -> dict[str, object]:
    return {
        "connection": source_rxps_connection(args),
        "rxps_enabled": saved.enabled,
        "rxps_rx_us": saved.rx_us,
        "rxps_sleep_us": saved.sleep_us,
        "rxps_level": saved.level,
        "rxps_preamble": saved.preamble,
        "restore_command": (
            rxps_restore_command(saved)
            if saved.enabled else "set radio.rxps off"
        ),
    }


def fsync_parent_directory(path: Path) -> None:
    """Make a preceding replace/unlink durable on filesystems that support it."""
    if os.name == "nt":
        return
    flags = os.O_RDONLY | getattr(os, "O_DIRECTORY", 0)
    try:
        directory_fd = os.open(path.parent, flags)
    except OSError as exc:
        raise OtaError(
            f"cannot open recovery directory for a durable update: {path.parent}: {exc}"
        ) from exc
    try:
        os.fsync(directory_fd)
    except OSError as exc:
        raise OtaError(
            f"cannot flush recovery directory update: {path.parent}: {exc}"
        ) from exc
    finally:
        os.close(directory_fd)


def write_private_recovery_file(path: Path, contents: str) -> Path:
    """Atomically install a private recovery file after flushing its contents."""
    if path.is_symlink():
        raise OtaError(f"recovery path is a symbolic link: {path}")
    path.parent.mkdir(parents=True, exist_ok=True)
    temporary_fd, temporary_name = tempfile.mkstemp(
        prefix=f".{path.name}.", dir=path.parent
    )
    temporary = Path(temporary_name)
    try:
        with os.fdopen(temporary_fd, "w", encoding="ascii", newline="\n") as output:
            output.write(contents)
            output.flush()
            os.fsync(output.fileno())
        temporary.chmod(0o600)
        os.replace(temporary, path)
        fsync_parent_directory(path)
    except BaseException:
        try:
            os.close(temporary_fd)
        except OSError:
            pass
        try:
            temporary.unlink()
        except OSError:
            pass
        raise
    return path


def retire_private_recovery_file(path: Path, label: str) -> None:
    """Atomically remove an active private record after exact restoration."""
    if not path.exists() and not path.is_symlink():
        return
    if path.is_symlink():
        raise OtaError(f"{label} path is a symbolic link: {path}")
    retired = path.with_name(
        f".{path.name}.restored-{os.getpid()}-{secrets.token_hex(4)}"
    )
    try:
        os.replace(path, retired)
        fsync_parent_directory(path)
        retired.unlink()
        fsync_parent_directory(path)
    except OSError as exc:
        raise OtaError(f"cannot retire {label} {path}: {exc}") from exc


def retire_source_rxps_recovery(path: Path) -> None:
    """Atomically remove an active source RXPS record after restoration."""
    retire_private_recovery_file(path, "source RXPS recovery record")


def write_source_rxps_recovery(
    work_dir: Path,
    args: argparse.Namespace,
    saved: RxpsSettings,
    *,
    recovery_path: Path | None = None,
) -> Path:
    """Persist a non-secret, exact source RXPS restore record atomically."""
    path = recovery_path or (work_dir / SOURCE_RXPS_RECOVERY_FILE)
    if path.is_symlink():
        raise OtaError(f"source RXPS recovery path is a symbolic link: {path}")
    path = path.resolve()
    payload = source_rxps_recovery_payload(args, saved)
    return write_private_recovery_file(
        path,
        json.dumps(payload, indent=2, sort_keys=True) + "\n",
    )


def read_source_rxps_recovery(
    path: Path,
    args: argparse.Namespace,
) -> RxpsSettings:
    """Load an exact saved preference only for the same managed source."""
    if path.is_symlink():
        raise OtaError(f"source RXPS recovery path is a symbolic link: {path}")
    path = path.resolve()
    if not path.is_file():
        raise OtaError(f"source RXPS recovery file is unavailable: {path}")
    if stat.S_IMODE(path.stat().st_mode) & 0o077:
        raise OtaError(f"source RXPS recovery file is not private (0600): {path}")
    try:
        payload = json.loads(path.read_text(encoding="ascii"))
    except (OSError, UnicodeError, json.JSONDecodeError) as exc:
        raise OtaError(f"cannot read source RXPS recovery file {path}: {exc}") from exc
    if not isinstance(payload, dict):
        raise OtaError(f"invalid source RXPS recovery record: {path}")
    if payload.get("connection") != source_rxps_connection(args):
        raise OtaError(
            "source RXPS recovery record belongs to a different CLI endpoint: "
            f"{path}"
        )
    enabled = payload.get("rxps_enabled")
    rx_us = payload.get("rxps_rx_us")
    sleep_us = payload.get("rxps_sleep_us")
    level = payload.get("rxps_level")
    preamble = payload.get("rxps_preamble")
    if (
        type(enabled) is not bool
        or type(rx_us) is not int
        or type(sleep_us) is not int
        or not RXPS_MIN_PERIOD_US <= rx_us <= RXPS_MAX_PERIOD_US
        or not RXPS_MIN_PERIOD_US <= sleep_us <= RXPS_MAX_PERIOD_US
        or (level is not None and (type(level) is not int or not 0 <= level <= 10))
        or (preamble is not None and preamble not in (0, 16, 32))
    ):
        raise OtaError(f"invalid source RXPS values in recovery record: {path}")
    saved = RxpsSettings(enabled, rx_us, sleep_us, level, preamble)
    expected_command = (
        rxps_restore_command(saved) if saved.enabled else "set radio.rxps off"
    )
    if payload.get("restore_command") != expected_command:
        raise OtaError(f"source RXPS recovery command is inconsistent: {path}")
    return saved


def write_target_rxps_recovery(
    work_dir: Path,
    target_name: str,
    saved: RxpsSettings,
    profile: RxpsTempProfile | None,
    participant_versions: dict[str, int | None],
) -> Path:
    path = work_dir / TARGET_RXPS_RECOVERY_FILE
    payload = {
        "target": target_name,
        "rxps_enabled": saved.enabled,
        "rxps_rx_us": saved.rx_us,
        "rxps_sleep_us": saved.sleep_us,
        "rxps_level": saved.level,
        "rxps_preamble": saved.preamble,
        "temporary_policy": (
            "preserve saved level-based preference"
            if profile else "set radio.rxps off"
        ),
        "participant_versions": {
            label: format_version(version) if version is not None else None
            for label, version in participant_versions.items()
        },
    }
    return write_private_recovery_file(
        path,
        json.dumps(payload, indent=2, sort_keys=True) + "\n",
    )


def apply_remote_rxps_policy(
    controller: Controller,
    target_name: str,
    saved: RxpsSettings,
    profile: RxpsTempProfile | None,
    *,
    password: str | None = None,
) -> bool:
    if not saved.enabled:
        print(f"[rxps] {target_name} was already off; leaving it off")
        return False

    if profile is not None and saved.level is not None and 1 <= saved.level <= 10:
        current = read_remote_rxps(
            controller, target_name, password=password
        )
        preference_matches = (
            current.enabled
            and current.level == saved.level
            and current.preamble == saved.preamble
        )
        if not preference_matches:
            if saved.preamble in (16, 32):
                command = (
                    f"set radio.rxps level {saved.level} "
                    f"preamble {saved.preamble}"
                )
            else:
                command = f"set radio.rxps level {saved.level}"
            reply = controller.remote_command(
                target_name, command, password=password
            )
            if re.search(r"\bon\b", reply, re.IGNORECASE) is None:
                raise OtaError(
                    f"{target_name} did not restore its saved RXPS "
                    f"preference: {reply}"
                )
            current = read_remote_rxps(
                controller, target_name, password=password
            )
            if (
                not current.enabled
                or current.level != saved.level
                or current.preamble != saved.preamble
            ):
                raise OtaError(
                    f"{target_name} saved RXPS preference did not read back"
                )
        print(
            f"[rxps] {target_name} saved preference preserved; qualified "
            f"boundary level {profile.boundary_level}, preamble "
            f"{profile.boundary_preamble}"
        )
        return False

    command = "set radio.rxps off"
    reply = controller.remote_command(
        target_name, command, password=password
    )
    expected_enabled = False
    expected_word = "on" if expected_enabled else "off"
    if re.search(rf"\b{expected_word}\b", reply, re.IGNORECASE) is None:
        raise OtaError(
            f"{target_name} did not apply temporary RXPS policy: {reply}"
        )
    verified = read_remote_rxps(
        controller, target_name, password=password
    )
    if verified.enabled != expected_enabled:
        raise OtaError(
            f"{target_name} RXPS policy did not read back as {expected_word}"
        )
    print(f"[rxps] {target_name} temporarily off for this version/tuple")
    return True


def restore_remote_rxps(
    controller: Controller,
    target_name: str,
    saved: RxpsSettings,
    *,
    password: str | None = None,
) -> None:
    current = read_remote_rxps(
        controller, target_name, password=password
    )
    if saved.enabled:
        if current != saved:
            command = rxps_restore_command(saved)
            reply = controller.remote_command(
                target_name,
                command,
                password=password,
            )
            if re.search(r"\bon\b", reply, re.IGNORECASE) is None:
                raise OtaError(f"{target_name} did not restore RXPS: {reply}")
    elif current.enabled:
        reply = controller.remote_command(
            target_name, "set radio.rxps off", password=password
        )
        if re.search(r"\boff\b", reply, re.IGNORECASE) is None:
            raise OtaError(f"{target_name} did not restore RXPS-off: {reply}")

    verified = read_remote_rxps(
        controller, target_name, password=password
    )
    metadata_matches = (
        saved.level is None
        or (
            verified.level == saved.level
            and verified.preamble == saved.preamble
        )
    )
    if (
        verified.enabled != saved.enabled
        or verified.rx_us != saved.rx_us
        or verified.sleep_us != saved.sleep_us
        or not metadata_matches
    ):
        raise OtaError(f"{target_name} RXPS settings did not restore exactly")
    print(f"[rxps] {target_name} original RXPS settings restored")


def parse_delay_reply(reply: str, label: str) -> float:
    match = re.fullmatch(r"\s*>\s*([0-9]+(?:\.[0-9]+)?)\s*", reply)
    if match is None:
        raise OtaError(f"could not read {label}: {reply}")
    return float(match.group(1))


def parse_ota_hops(reply: str, label: str) -> int:
    # A local serial terminal may include a welcome banner and command echo.
    # Only the actual config line is authoritative, never another dotted or
    # numeric value from that surrounding output.
    lines = re.findall(r"(?mi)^[ \t]*(?:>[ \t]*)?ota config:[^\r\n]*", reply)
    if len(lines) == 1:
        values = re.findall(r"(?<!\S)hops=([^\s]+)", lines[0])
        if len(values) == 1 and re.fullmatch(r"[0-8]", values[0]):
            return int(values[0])
    raise OtaError(f"could not read {label} OTA hop limit: {reply}")


def ota_hops_command(
    controller: Controller,
    args: argparse.Namespace,
    saved: OtaHopSettings,
    command: str,
    *,
    retry: bool = True,
) -> str:
    if saved.local_source:
        return source_cli_command(args, command, bounded=True, retry=retry)

    def once() -> str:
        return controller.remote_command(
            saved.name, command, password=saved.password, retry=False,
            operation_timeout=TEMP_RADIO_PREFLIGHT_OPERATION_TIMEOUT_SECONDS,
        )

    if retry:
        return retry_transmission_bounded(once, f"{command!r} on {saved.name}")
    return once()


def read_ota_hops(
    controller: Controller, args: argparse.Namespace, saved: OtaHopSettings,
) -> int:
    return parse_ota_hops(ota_hops_command(controller, args, saved, "ota config"), saved.name)


def prepare_ota_hop_settings(
    controller: Controller, args: argparse.Namespace,
) -> list[OtaHopSettings]:
    """Read every policy before confirmation; never guess an unknown value."""
    minimum = max(len(args.relay_values), getattr(args, "ota_hops", None) or 0)
    if minimum == 0:
        return []  # Preserve direct-run behavior and existing user policy.
    if minimum > OTA_MAX_HOPS:
        raise OtaError(f"OTA supports at most {OTA_MAX_HOPS} relay hops")
    if not has_managed_source_cli(args):
        raise OtaError(
            "automatic OTA hop setup requires a managed source CLI; supply "
            "--source-cli-serial or --source-cli-tcp instead of --source-already-temp"
        )
    source_name = (
        getattr(args, "shared_source_public_key", None)
        or getattr(args, "source_contact_value", None) or "OTA source"
    )
    participants = [
        OtaHopSettings(source_name, None, True, 0, minimum),
        OtaHopSettings(args.target, None, False, 0, minimum),
        *(OtaHopSettings(name, password, False, 0, minimum)
          for name, password in args.relay_values),
    ]
    result = []
    for index, participant in enumerate(participants):
        reply = ota_hops_command(controller, args, participant, "ota config")
        # Non-OTA repeaters can forward OTA opaquely. Skip only an explicit
        # absence of the build feature. An unknown command alone does not
        # establish that this firmware has no OTA receive/forward policy.
        if index >= 2 and re.fullmatch(
            r"\s*(?:LoRa\s+)?OTA (?:is )?not included in this build"
            r"(?:[;.:!][^\r\n]*)?\s*",
            reply, re.IGNORECASE,
        ):
            print(f"[hops] {participant.name}: opaque relay; no OTA policy to change")
            continue
        result.append(replace(participant, original=parse_ota_hops(reply, participant.name)))
    return result


def set_ota_hops_verified(
    controller: Controller, args: argparse.Namespace, saved: OtaHopSettings, value: int,
) -> None:
    try:
        reply = ota_hops_command(
            controller, args, saved, f"ota config hops {value}", retry=False,
        )
    except TransmissionError:
        # A missing acknowledgement is not permission to send another write.
        # The absolute, idempotent setting is reconciled by an exact readback.
        reply = None
    if reply is not None and not re.fullmatch(
        rf"\s*(?:>[ \t]*)?OK OTA reach = {value} hops? \(saved\)"
        r"(?: - direct only)?\s*", reply, re.IGNORECASE,
    ):
        # Serial replies can carry a banner. Find exactly one complete ACK
        # line, rather than accepting an OK from an unrelated command.
        ack = re.findall(
            rf"(?mi)^[ \t]*(?:>[ \t]*)?OK OTA reach = {value} hops? \(saved\)"
            r"(?: - direct only)?[ \t]*\r?$", reply,
        )
        if len(ack) != 1:
            raise OtaError(f"{saved.name} refused OTA hop limit {value}: {reply}")
    if read_ota_hops(controller, args, saved) != value:
        raise OtaError(f"{saved.name} OTA hop limit did not read back as {value}")


def apply_ota_hop_settings(
    controller: Controller, args: argparse.Namespace, settings: list[OtaHopSettings],
    owned: list[OtaHopSettings], work_dir: Path,
) -> None:
    if not settings:
        return
    # Rehearsal/preparation can take minutes. Validate ALL snapshots again
    # before the first write, so another operator's change is not overwritten.
    for saved in settings:
        if read_ota_hops(controller, args, saved) != saved.original:
            raise OtaError(
                f"{saved.name} OTA hop limit changed during preparation; "
                "leaving the external setting unchanged"
            )
    changes = [saved for saved in settings if saved.transfer != saved.original]
    if changes:
        path = write_private_recovery_file(work_dir / OTA_HOPS_RECOVERY_FILE, json.dumps({
            "nodes": [{
                "name": saved.name, "local_source": saved.local_source,
                "original_hops": saved.original, "transfer_hops": saved.transfer,
                "restore_command": f"ota config hops {saved.original}",
            } for saved in changes],
            "source_endpoint": {
                "serial": getattr(args, "source_cli_serial", None) or getattr(args, "source_serial", None),
                "tcp": getattr(args, "source_cli_tcp", None),
            },
        }, indent=2) + "\n")
        print(f"[hops] recovery settings: {path}")
    for saved in changes:
        owned.append(saved)  # Own cleanup BEFORE a possibly lost mutation.
        set_ota_hops_verified(controller, args, saved, saved.transfer)
        print(f"[hops] {saved.name}: temporarily {saved.original} -> {saved.transfer} (verified)")


def restore_ota_hop_settings(
    controller: Controller, args: argparse.Namespace, owned: list[OtaHopSettings],
) -> None:
    errors = []
    for saved in reversed(owned.copy()):
        try:
            current = read_ota_hops(controller, args, saved)
            if current != saved.original:
                if current != saved.transfer:
                    raise OtaError("OTA hop limit changed externally; leaving it unchanged")
                set_ota_hops_verified(controller, args, saved, saved.original)
            owned.remove(saved)  # Retire ownership only after exact readback.
            print(f"[hops] {saved.name}: original {saved.original} restored")
        except (OtaError, OSError) as exc:
            errors.append(f"{saved.name}: {exc}")
    if errors:
        raise OtaError("could not restore OTA hop settings: " + "; ".join(errors))


def read_relay_timing(
    controller: Controller,
    relay_name: str,
    relay_password: str,
) -> RelayTimingSettings:
    rxdelay = parse_delay_reply(
        controller.remote_command(
            relay_name, "get rxdelay", password=relay_password
        ),
        f"{relay_name} rxdelay",
    )
    txdelay = parse_delay_reply(
        controller.remote_command(
            relay_name, "get txdelay", password=relay_password
        ),
        f"{relay_name} txdelay",
    )
    return RelayTimingSettings(
        name=relay_name,
        password=relay_password,
        rxdelay=rxdelay,
        txdelay=txdelay,
    )


def write_relay_timing_recovery(
    work_dir: Path,
    settings: list[RelayTimingSettings],
) -> Path:
    path = work_dir / RELAY_TIMING_RECOVERY_FILE
    payload = [
        {
            "name": item.name,
            "rxdelay": item.rxdelay,
            "txdelay": item.txdelay,
        }
        for item in settings
    ]
    return write_private_recovery_file(
        path,
        json.dumps(payload, indent=2, sort_keys=True) + "\n",
    )


def enforce_relay_timing(
    controller: Controller,
    saved: RelayTimingSettings,
    txdelay: float,
) -> None:
    if abs(saved.rxdelay) > 0.0001:
        reply = controller.remote_command(
            saved.name, "set rxdelay 0", password=saved.password
        )
        if not reply.upper().startswith("OK"):
            raise OtaError(f"{saved.name} did not disable rxdelay: {reply}")
    if abs(saved.txdelay - txdelay) > 0.0001:
        reply = controller.remote_command(
            saved.name,
            f"set txdelay {format_decimal(txdelay)}",
            password=saved.password,
        )
        if not reply.upper().startswith("OK"):
            raise OtaError(f"{saved.name} did not accept OTA txdelay: {reply}")

    verified = read_relay_timing(controller, saved.name, saved.password)
    if abs(verified.rxdelay) > 0.0001 or abs(verified.txdelay - txdelay) > 0.0001:
        raise OtaError(
            f"{saved.name} transfer timing did not read back as "
            f"rxdelay=0, txdelay={format_decimal(txdelay)}"
        )
    print(
        f"[relays] {saved.name} verified at rxdelay 0, "
        f"txdelay {format_decimal(txdelay)}"
    )


def restore_relay_timings(
    controller: Controller,
    settings: list[RelayTimingSettings],
) -> None:
    errors: list[str] = []
    for saved in reversed(settings):
        try:
            current = read_relay_timing(controller, saved.name, saved.password)
            if abs(current.rxdelay - saved.rxdelay) > 0.0001:
                reply = controller.remote_command(
                    saved.name,
                    f"set rxdelay {format_decimal(saved.rxdelay)}",
                    password=saved.password,
                )
                if not reply.upper().startswith("OK"):
                    raise OtaError(f"did not restore rxdelay: {reply}")
            if abs(current.txdelay - saved.txdelay) > 0.0001:
                reply = controller.remote_command(
                    saved.name,
                    f"set txdelay {format_decimal(saved.txdelay)}",
                    password=saved.password,
                )
                if not reply.upper().startswith("OK"):
                    raise OtaError(f"did not restore txdelay: {reply}")
            verified = read_relay_timing(controller, saved.name, saved.password)
            if (
                abs(verified.rxdelay - saved.rxdelay) > 0.0001
                or abs(verified.txdelay - saved.txdelay) > 0.0001
            ):
                raise OtaError("relay timing did not restore exactly")
            print(f"[relays] {saved.name} original rxdelay/txdelay restored")
        except (OtaError, OSError) as exc:
            errors.append(f"{saved.name}: {exc}")
    if errors:
        raise OtaError("could not restore relay timings: " + "; ".join(errors))


def confirm_update(
    args: argparse.Namespace,
    target: TargetInfo,
    package: MotaInfo,
) -> None:
    require_package_action(args, package.is_bootloader)
    print("\nValidated update plan:")
    print(f"  destination : {target.name} ({target.target_id:08X}, {target.platform})")
    print(f"  running base: {target.base_hash.hex().upper()}")
    print(f"  max block   : {target.max_block_size} bytes")
    if target.platform == "nrf52":
        version = target.bootloader_version or "unknown"
        print(
            f"  bootloader  : {version} (ABI {target.bootloader_abi}, "
            f"codecs 0x{target.bootloader_codecs:X}; ready)"
        )
    else:
        print("  bootloader  : not required")
    print(f"  update      : {package.version} {package.kind} hw={package.hw_id or '?'}")
    print(f"  mOTA id     : {package.manifest_id}")
    if package.is_bootloader:
        print(f"  boot target : {package.target_id:08X}; stage only, explicit install required")
        print("  boot safety : destination rechecks trust, continuity and upgrade-only policy at manual install")
    print(f"  TempRadio   : {args.temp_radio}")
    if getattr(args, "legacy_relay_dedup_workaround", False):
        print("  legacy retry: up to 2 x 192 short, non-forwarded TempRadio frames on manifest timeout")
    if getattr(args, "legacy_relay_reboot_recovery", False):
        print("  legacy reboot: offer one relay reboot on exact 0/0 manifest timeout; re-prove normal and TempRadio paths")
    saved_rxps = getattr(args, "target_rxps_saved", None)
    rxps_profile = getattr(args, "target_rxps_profile", None)
    if isinstance(saved_rxps, RxpsSettings) and saved_rxps.enabled:
        if isinstance(rxps_profile, RxpsTempProfile):
            print(
                "  RXPS        : preserve saved level-based preference; "
                f"qualified boundary level {rxps_profile.boundary_level}, "
                f"preamble {rxps_profile.boundary_preamble}"
            )
        else:
            print(
                "  RXPS        : temporarily off (version/preamble gate); "
                "restore original settings"
            )
    elif isinstance(saved_rxps, RxpsSettings):
        print("  RXPS        : already off; unchanged")
    if args.relay:
        print(
            f"  relay timing: rxdelay 0, "
            f"txdelay {format_decimal(args.relay_txdelay)} (saved/restored)"
        )
    for saved in getattr(args, "ota_hop_settings", []):
        action = "unchanged" if saved.original == saved.transfer else "temporary; saved/restored"
        print(f"  OTA hops    : {saved.name}: {saved.original} -> {saved.transfer} ({action})")
    print(f"  action      : {'stage only' if args.no_install else 'install and reboot'}")
    current_version = (
        parse_version(target.current_version) if target.current_version else None
    )
    if (
        not package.is_bootloader and current_version is not None
        and current_version >= package.fw_version
    ):
        print(
            f"  warning     : destination reports {target.current_version}; "
            f"package is {package.version}"
        )
        if not args.allow_non_upgrade:
            raise OtaError(
                "package is not newer than the running firmware; use "
                "--allow-non-upgrade to reinstall or downgrade deliberately"
            )
    if args.yes:
        return
    if not sys.stdin.isatty():
        raise OtaError("non-interactive execution requires --yes")
    answer = input(f"Continue with LoRa OTA to {target.name}? [y/N] ").strip().lower()
    if answer not in ("y", "yes"):
        raise OtaError("cancelled by operator")


def download_manifest_id(status: str) -> str | None:
    match = re.search(r"\bid=([0-9A-Fa-f]{8})\b", status)
    return match.group(1).upper() if match else None


def require_package_session(
    status: str,
    package: MotaInfo,
    *,
    ready: bool = False,
) -> None:
    lowered = status.lower()
    if "no download" in lowered:
        raise OtaError(f"destination lost its download session: {status}")
    active_id = download_manifest_id(status)
    if active_id is None:
        raise OtaError(f"destination download status has no manifest ID: {status}")
    if active_id != package.manifest_id:
        raise OtaError(
            f"destination switched to mOTA {active_id}; expected {package.manifest_id}"
        )
    if "download: failed" in lowered:
        raise OtaError(f"destination reports failed download: {status}")
    if ready and "ready to install" not in lowered:
        raise OtaError(f"destination is not ready to install {package.manifest_id}: {status}")


def ensure_seeder_running(
    seeder: SeederProcess | None,
    context: str,
) -> None:
    if seeder is not None:
        seeder.ensure_running(context)


def remote_command_with_seeder(
    controller: Controller,
    target: str,
    command: str,
    seeder: SeederProcess | None,
    context: str,
) -> str:
    if seeder is None:
        return controller.remote_command(target, command)

    def run_once() -> str:
        ensure_seeder_running(seeder, context)
        return controller.remote_command(target, command, retry=False)

    return retry_transmission(run_once, f"{command!r} on {target}")


def wait_for_completed_manifest_verification(
    controller: Controller,
    args: argparse.Namespace,
    manifest_id: str,
    status: str,
    seeder: SeederProcess | None,
) -> str:
    """Bound a retained store's transient boot-time verification state."""
    if "verifying staged blocks" not in status.lower():
        return status

    deadline = time.monotonic() + args.discovery_timeout
    last_status = status
    while True:
        ensure_seeder_running(
            seeder, "while waiting for a completed previous manifest"
        )
        remaining = deadline - time.monotonic()
        if remaining <= 0:
            raise OtaError(
                f"timed out waiting for previous mOTA {manifest_id} staged "
                f"block verification: {last_status}"
            )
        time.sleep(min(float(args.discovery_interval), remaining))
        ensure_seeder_running(
            seeder, "while waiting for a completed previous manifest"
        )
        try:
            last_status = controller.remote_command(
                args.target, "ota status", retry=False
            )
        except TransmissionError as exc:
            print(
                "[download] previous staged-block verification status reply "
                f"was lost; retrying within the discovery window: {exc}"
            )
            continue

        lowered = last_status.lower()
        active_id = download_manifest_id(last_status)
        if active_id is not None and active_id != manifest_id:
            raise OtaError(
                f"previous mOTA changed during staged-block verification: "
                f"expected {manifest_id}, got {active_id}; "
                f"status: {last_status}"
            )
        if "no download" in lowered:
            return last_status
        if active_id is None:
            raise OtaError(
                f"previous mOTA changed during staged-block verification: "
                f"expected {manifest_id}, got unknown; status: {last_status}"
            )
        if "download: failed" in lowered:
            raise OtaError(
                f"previous mOTA {manifest_id} failed staged-block "
                f"verification: {last_status}"
            )
        if "ready to install" in lowered:
            return last_status
        if "verifying staged blocks" not in lowered:
            raise OtaError(
                f"previous mOTA {manifest_id} became incomplete while "
                f"verifying staged blocks: {last_status}"
            )


def find_and_start_pull(
    controller: Controller,
    args: argparse.Namespace,
    package: MotaInfo,
    seeder: SeederProcess | None = None,
) -> None:
    status = remote_command_with_seeder(
        controller, args.target, "ota status", seeder, "before discovery"
    )
    active_id = download_manifest_id(status)
    if active_id:
        if active_id == package.manifest_id:
            if "download: failed" not in status.lower():
                print(f"[download] resuming existing session {active_id}")
                return
            print(f"[download] resetting failed session {active_id}")
            cancel_reply = controller.remote_command(args.target, "ota cancel")
            if not cancel_reply.startswith("OK"):
                raise OtaError(
                    f"could not reset failed destination download: {cancel_reply}"
                )
        elif active_id == getattr(args, "clear_completed_manifest", None):
            expected_hash = args.clear_completed_on_body_hash
            status = wait_for_completed_manifest_verification(
                controller, args, active_id, status, seeder
            )
            manager_is_idle = "no download" in status.lower()
            if not manager_is_idle and "ready to install" not in status.lower():
                raise OtaError(
                    f"refusing to clear previous mOTA {active_id} because "
                    f"it is not complete: {status}"
                )
            identity = remote_command_with_seeder(
                controller, args.target, "ota self", seeder,
                "while proving a completed previous manifest",
            )
            hash_match = re.search(
                r"\bbase_hash=([0-9A-Fa-f]{16})\b", identity
            )
            running_hash = hash_match.group(1).upper() if hash_match else None
            if running_hash != expected_hash:
                raise OtaError(
                    f"refusing to clear previous mOTA {active_id}: running body "
                    f"hash is {running_hash or 'unknown'}, expected {expected_hash}"
                )
            if manager_is_idle:
                print(
                    f"[download] previous session {active_id} became idle after "
                    f"proving running body {expected_hash}; persistent erasure "
                    "is not inferred and no IDLE cancel was sent"
                )
            else:
                try:
                    cancel_reply = controller.remote_command(
                        args.target, "ota cancel", retry=False
                    )
                except TransmissionError as cancel_error:
                    resolved = remote_command_with_seeder(
                        controller, args.target, "ota status", seeder,
                        "while resolving a lost completed-manifest cancel reply",
                    )
                    if "no download" not in resolved.lower():
                        raise OtaError(
                            "completed-manifest cancel outcome is ambiguous: "
                            f"{resolved}"
                        ) from cancel_error
                else:
                    if not cancel_reply.startswith("OK"):
                        raise OtaError(
                            "could not clear completed previous mOTA: "
                            f"{cancel_reply}"
                        )
                status = remote_command_with_seeder(
                    controller, args.target, "ota status", seeder,
                    "after clearing a completed previous manifest",
                )
                if "no download" not in status.lower():
                    raise OtaError(
                        f"completed previous mOTA {active_id} remains: {status}"
                    )
                print(
                    f"[download] detached completed previous session {active_id} "
                    f"after proving running body {expected_hash}; persistent "
                    "erasure is not inferred"
                )
        elif not args.replace_active_download:
            raise OtaError(
                f"destination already has mOTA {active_id} staged or downloading; "
                "use --replace-active-download to discard it deliberately"
            )
        else:
            cancel_reply = controller.remote_command(args.target, "ota cancel")
            if not cancel_reply.startswith("OK"):
                raise OtaError(
                    f"could not discard active destination download: {cancel_reply}"
                )
    elif "download:" in status.lower():
        raise OtaError(f"destination download status has no manifest ID: {status}")

    deadline = time.monotonic() + args.discovery_timeout
    last_reply = ""
    while time.monotonic() < deadline:
        ensure_seeder_running(seeder, "during discovery")
        try:
            last_reply = controller.remote_command(
                args.target, "ota ls", retry=False
            )
        except TransmissionError as exc:
            # `ota ls` is a discovery broadcast followed by an ordinary admin
            # reply. On a busy half-duplex TempRadio channel that reply can be
            # lost even though discovery was sent. Do not rebroadcast it in the
            # generic retry loop; the exact pull below is safe, and its existing
            # status reconciliation proves whether a lost pull reply started the
            # requested manifest.
            last_reply = f"reply lost: {exc}"
            print(
                "[download] `ota ls` reply was lost; attempting the exact "
                f"manifest {package.manifest_id}"
            )

        def attempt_pull() -> bool:
            try:
                pull_reply = controller.remote_command(
                    args.target,
                    f"ota pull {package.manifest_id} flash",
                    retry=False,
                )
            except TransmissionError as exc:
                resolved = remote_command_with_seeder(
                    controller, args.target, "ota status", seeder,
                    "while resolving a lost pull reply",
                )
                resolved_id = download_manifest_id(resolved)
                if resolved_id == package.manifest_id:
                    require_package_session(resolved, package)
                    print(
                        f"[download] pull reply was lost, but session "
                        f"{package.manifest_id} is active"
                    )
                    return True
                if resolved_id is not None:
                    raise OtaError(
                        f"destination has mOTA {resolved_id} after the pull attempt; "
                        f"expected {package.manifest_id}"
                    )
                if "download:" in resolved.lower():
                    raise OtaError(
                        f"destination download status has no manifest ID: {resolved}"
                    )
                raise exc

            if pull_reply.startswith(("OK pulling", "OK resuming")):
                reply_id = download_manifest_id(pull_reply.replace("mid=", "id="))
                if reply_id != package.manifest_id:
                    raise OtaError(
                        f"destination confirmed pull {reply_id or '?'}; "
                        f"expected {package.manifest_id}"
                    )
                return True
            if "no such update" in pull_reply.lower():
                return False
            raise OtaError(f"destination refused the pull: {pull_reply}")

        if retry_transmission(
            attempt_pull, f"start mOTA {package.manifest_id} on {args.target}"
        ):
            return
        time.sleep(args.discovery_interval)
    raise OtaError(
        f"destination never catalogued mOTA {package.manifest_id}; last `ota ls`: {last_reply}"
    )


def recover_legacy_manifest_timeout(
    controller: Controller,
    args: argparse.Namespace,
    package: MotaInfo,
    seeder: SeederProcess | None,
    status: str,
    deadline: float,
    attempt: int,
) -> bool:
    """Bounded, opt-in turnover of a directly reachable legacy relay's FIFO.

    Only restart this exact MID after a confirmed manifest timeout with no
    blocks. Never clear a partial/ready image, reboot a node, change a package,
    or infer that an unacknowledged LoRa packet actually arrived.
    """
    if (not getattr(args, "legacy_relay_dedup_workaround", False)
            or attempt >= LEGACY_OTA_CACHE_ROUNDS
            or download_manifest_id(status) != package.manifest_id
            or not re.search(r"download: failed \(manifest timeout\) 0/0\b", status, re.I)):
        return False
    relays = getattr(args, "relay_values", [])
    if len(relays) != 1 or not getattr(args, "source_shares_controller", False):
        raise OtaError("legacy cache workaround requires one relay and a shared source/controller")
    relay, _password = relays[0]
    contacts = controller._run(["contact_info", relay], "check direct legacy relay route", timeout=5)
    matching = [c for c in contacts if contact_matches_selector(c, relay)]
    if (len(matching) != 1 or matching[0].get("out_path_len") != 0
            or not re.fullmatch(r"[0-9a-fA-F]{64}", relay)):
        raise OtaError("legacy cache workaround requires the relay's full key and a direct (0-hop) contact route")
    expected = RadioSettings(*args.temp_values[:4], False)
    frame_prefix = bytes((0x32, 0, 0))  # OTA (0x0c), DIRECT, no path, unknown opcode 0
    nonce = secrets.token_bytes(8)
    spacing = max(0.25, 4 * lora_airtime_seconds(
        len(frame_prefix) + len(nonce) + 2, expected.bandwidth,
        expected.spreading_factor, expected.coding_rate, preamble_symbols=32,
    ))
    print(f"[legacy] manifest timeout: bounded cache turnover {attempt + 1}/{LEGACY_OTA_CACHE_ROUNDS}; "
          f"{LEGACY_OTA_CACHE_FRAMES} short direct frames, no relay reboot or package changes")
    for index in range(LEGACY_OTA_CACHE_FRAMES):
        ensure_seeder_running(seeder, "during legacy manifest recovery")
        if index % 16 == 0:
            # Use the existing binary controller connection, not the serial
            # source that motatool owns. Fail closed on missing lease telemetry.
            objects = controller._run(["cli", "tempradio"], "check legacy recovery TempRadio", timeout=5)
            replies = [o["text"] for o in objects if isinstance(o.get("text"), str)]
            if len(replies) != 1:
                raise OtaError("cannot prove local TempRadio lease for legacy recovery")
            state = parse_source_temp_radio_status(replies[0])
            remaining = re.search(r"\b(\d+)s left\b", replies[0])
            needed = 16 * (5 + spacing) + 10
            if (state is None or state[0] != "active" or not expected.matches(state[1])
                    or remaining is None or int(remaining[1]) < needed
                    or deadline - time.monotonic() < needed):
                raise OtaError("insufficient verified TempRadio/transfer time for legacy recovery")
        controller.send_legacy_ota_cache_probe(
            frame_prefix + nonce + struct.pack("<H", index),
            timeout=min(5.0, max(0.1, deadline - time.monotonic())),
        )
        time.sleep(spacing)
    # Radio admission is not delivery. Re-read the exact session before any
    # restart; an externally changed or completed session is never discarded.
    current = remote_command_with_seeder(controller, args.target, "ota status", seeder,
                                         "after legacy cache turnover")
    if download_manifest_id(current) != package.manifest_id:
        raise OtaError("destination session changed during legacy recovery")
    if not re.search(r"download: failed \(manifest timeout\) 0/0\b", current, re.I):
        require_package_session(current, package)
        return True
    if time.monotonic() >= deadline:
        raise OtaError("transfer deadline expired during legacy recovery; no pull resent")
    try:
        reply = controller.remote_command(args.target,
                                          f"ota pull {package.manifest_id} flash", retry=False)
    except TransmissionError:
        reply = remote_command_with_seeder(controller, args.target, "ota status", seeder,
                                           "resolving legacy recovery pull")
        require_package_session(reply, package)
    else:
        if not re.match(rf"OK (?:pulling|resuming) mid={package.manifest_id}\b", reply, re.I):
            raise OtaError(f"legacy recovery pull was not confirmed: {reply}")
    print("[legacy] retried the same manifest; normal verification and transfer deadline remain in force")
    return True


def relay_route_hops(
    controller: Controller,
    selector: str,
    expected_key: str,
    label: str,
) -> int:
    contacts = controller._run(["contact_info", selector], label, timeout=5)
    matching = [c for c in contacts if contact_matches_selector(c, expected_key)]
    if len(matching) != 1 or matching[0].get("public_key", "").lower() != expected_key:
        raise OtaError(f"cannot prove exact relay contact for {label}")
    hops = matching[0].get("out_path_len")
    if type(hops) is not int or hops not in (0, 1):
        raise OtaError(f"relay reboot recovery requires a 0- or 1-hop {label}; got {hops!r}")
    return hops


def recover_manifest_by_relay_reboot(
    controller: Controller,
    args: argparse.Namespace,
    package: MotaInfo,
    seeder: SeederProcess | None,
    status: str,
    deadline: float,
    target_armed_at: float,
    relay_public_keys: dict[str, str],
    original_radio: RadioSettings,
    temp_radio: RadioSettings,
    on_normal: Callable[[], None],
    on_temp_owned: Callable[[], None],
    on_temp_active: Callable[[], None],
) -> bool:
    """One explicitly approved reboot; never assume that a silent reboot arrived."""
    if (download_manifest_id(status) != package.manifest_id
            or not re.search(r"download: failed \(manifest timeout\) 0/0\b", status, re.I)):
        return False
    if not getattr(args, "source_shares_controller", False) or len(args.relay_values) != 1:
        raise OtaError("relay reboot recovery requires one relay and a shared source/controller")
    relay, password = args.relay_values[0]
    expected_key = relay_public_keys.get(relay)
    if expected_key is None or not re.fullmatch(r"[0-9a-f]{64}", expected_key):
        raise OtaError("relay reboot recovery has no verified relay public key")
    if getattr(args, "relay_reboot_normal_hops", None) not in (0, 1):
        raise OtaError("relay reboot recovery lacks a proven normal-channel 0- or 1-hop route")
    relay_route_hops(controller, relay, expected_key, "temporary-channel route")
    remaining = target_armed_at + args.temp_values[-1] * 60 - time.monotonic()
    if (remaining < LEGACY_RELAY_REBOOT_MIN_REMAINING_SECONDS
            or deadline - time.monotonic() < LEGACY_RELAY_REBOOT_MIN_REMAINING_SECONDS):
        raise OtaError("too little target TempRadio or transfer time remains for relay reboot recovery")
    source_status = source_cli_command(args, "tempradio", bounded=True)
    parsed = parse_source_temp_radio_status(source_status)
    seconds = re.search(r"\b(\d+)s left\b", source_status)
    expected_temp = RadioSettings(*args.temp_values[:4], False)
    if (parsed is None or parsed[0] != "active" or parsed[1] is None
            or not expected_temp.matches(parsed[1]) or seconds is None
            or int(seconds[1]) < LEGACY_RELAY_REBOOT_MIN_REMAINING_SECONDS):
        raise OtaError("cannot prove sufficient shared-source TempRadio lease for relay reboot")
    target_key = read_remote_public_key_bounded(controller, args.target)
    if read_remote_public_key_bounded(controller, relay, password=password) != expected_key:
        raise OtaError("relay identity changed before reboot recovery")
    current = remote_command_with_seeder(
        controller, args.target, "ota status", seeder,
        "immediately before relay reboot recovery",
    )
    if download_manifest_id(current) != package.manifest_id:
        raise OtaError("destination session changed before relay reboot recovery")
    if not re.search(r"download: failed \(manifest timeout\) 0/0\b", current, re.I):
        require_package_session(current, package)
        return True
    if not args.yes:
        if not sys.stdin.isatty():
            raise OtaError("relay reboot recovery requires an interactive approval or --yes")
        try:
            answer = input(
                f"Reboot relay {relay} ({args.relay_reboot_normal_hops} normal hops) "
                "and re-arm the temporary radio before retrying this manifest? [y/N] "
            ).strip().lower()
        except EOFError:
            answer = ""
        if answer not in ("y", "yes"):
            print("[legacy] relay reboot declined; download remains staged")
            return False

    if (target_armed_at + args.temp_values[-1] * 60 - time.monotonic()
            < LEGACY_RELAY_REBOOT_MIN_REMAINING_SECONDS
            or deadline - time.monotonic()
            < LEGACY_RELAY_REBOOT_MIN_REMAINING_SECONDS):
        raise OtaError("relay reboot approval outlasted the safe TempRadio/transfer window")
    source_status = source_cli_command(args, "tempradio", bounded=True)
    parsed = parse_source_temp_radio_status(source_status)
    seconds = re.search(r"\b(\d+)s left\b", source_status)
    if (parsed is None or parsed[0] != "active" or parsed[1] is None
            or not expected_temp.matches(parsed[1]) or seconds is None
            or int(seconds[1]) < LEGACY_RELAY_REBOOT_MIN_REMAINING_SECONDS):
        raise OtaError("shared source TempRadio lease changed before relay reboot")

    ensure_seeder_running(seeder, "before relay reboot recovery")
    print(f"[legacy] sending one no-reply reboot to {relay}; a reply timeout is expected")
    try:
        controller.remote_command(
            relay, "reboot", password=password, retry=False,
            reply_timeout=5, operation_timeout=20,
        )
    except TransmissionError:
        pass  # Firmware intentionally sends no reply; prove the next state.
    controller.forget_remote_auth(relay)

    if not shorten_source_temp_window(args):
        raise OtaError("shared source did not return to normal radio after relay reboot")
    on_normal()
    require_radio_settings(controller.get_radio(), original_radio,
                           "shared controller after relay reboot")
    normal_proof_deadline = min(deadline, time.monotonic() + 90)
    if read_remote_public_key_bounded(
        controller, relay, password=password, deadline=normal_proof_deadline,
    ) != expected_key:
        raise OtaError("rebooted relay did not return with its exact key on normal radio")
    relay_route_hops(controller, relay, expected_key, "recovered normal-channel route")

    # Bound the replacement lease by the destination's original lease. A
    # second 120-minute lease here would strand this relay after the target
    # and original source have returned to normal.
    remaining = target_armed_at + args.temp_values[-1] * 60 - time.monotonic()
    recovery_minutes = int((remaining - 60) // 60)
    if recovery_minutes < 5:
        raise OtaError("target TempRadio lease is too short to re-arm the relay")
    recovery_command = temp_radio_command_for_minutes(args, recovery_minutes)
    armed = []
    relay_ack = arm_relay_temp_radio_once(
        controller, relay, password, recovery_command, armed, recovery_minutes,
    )
    on_temp_owned()  # A lost local reply can still have changed the radio.
    switch_controller_to_temp_radio(controller, args, recovery_command, temp_radio)
    on_temp_active()
    time.sleep(TEMP_RADIO_SWITCH_DELAY_SECONDS)
    require_source_on_temp_after_uncertain_arm(args, temp_radio)
    if read_remote_public_key_bounded(controller, relay, password=password) != expected_key:
        raise OtaError("relay identity was not recovered on the temporary radio")
    if not relay_ack:
        print("[legacy] lost relay TempRadio reply reconciled by exact temporary-channel identity")
    if read_remote_public_key_bounded(controller, args.target) != target_key:
        raise OtaError("destination identity changed during relay reboot recovery")
    current = remote_command_with_seeder(controller, args.target, "ota status", seeder,
                                         "after relay reboot recovery")
    if download_manifest_id(current) != package.manifest_id:
        raise OtaError("destination session changed during relay reboot recovery")
    if not re.search(r"download: failed \(manifest timeout\) 0/0\b", current, re.I):
        require_package_session(current, package)
        return True
    if time.monotonic() >= deadline:
        raise OtaError("transfer deadline expired during relay reboot recovery")
    try:
        reply = controller.remote_command(
            args.target, f"ota pull {package.manifest_id} flash", retry=False,
        )
    except TransmissionError:
        reply = remote_command_with_seeder(controller, args.target, "ota status", seeder,
                                           "resolving relay reboot recovery pull")
        require_package_session(reply, package)
    else:
        if not re.match(rf"OK (?:pulling|resuming) mid={package.manifest_id}\b", reply, re.I):
            raise OtaError(f"relay reboot recovery pull was not confirmed: {reply}")
    print("[legacy] relay reboot path re-proven; retried the same manifest once")
    return True


def monitor_download(
    controller: Controller,
    args: argparse.Namespace,
    package: MotaInfo,
    seeder: SeederProcess | None = None,
    reboot_recovery: Callable[[str, float], bool] | None = None,
) -> str:
    deadline = time.monotonic() + args.transfer_timeout_minutes * 60
    legacy_recoveries = 0
    reboot_offered = False
    poll_seconds = float(args.poll_seconds)
    # A status command is ordinary half-duplex LoRa traffic. Asking immediately
    # after `ota pull` can occupy the link for a full reply timeout and was
    # measured adding tens of seconds to an otherwise short transfer. First
    # watch the local seeder log, which is airtime-free, and query only after
    # every payload block has reached the source (plus a bounded final-packet
    # drain). If verbose progress is unavailable, fall back to an airtime-based
    # quiet window before the first query.
    first_wait = initial_status_wait_seconds(args, package)
    ensure_seeder_running(seeder, "before first transfer status check")
    if seeder is not None and hasattr(seeder, "payload_read_progress"):
        stall_wait = passive_progress_stall_seconds(args, package)
        tail_wait = transfer_tail_guard_seconds(args)
        last_seen = -1
        last_activity = -1
        last_progress = time.monotonic()
        last_status_activity = -1
        last_reported_quarter = -1
        while time.monotonic() < deadline:
            ensure_seeder_running(seeder, "before first transfer status check")
            seen, total, activity = seeder.payload_read_progress(package)
            now = time.monotonic()
            if activity > last_activity:
                last_activity = activity
                last_progress = now
            if seen > last_seen:
                last_seen = seen
                quarter = (seen * 4 // total) if total else 0
                if seen and quarter > last_reported_quarter:
                    print(f"[download] passive source progress {seen}/{total}")
                    last_reported_quarter = quarter
            quiet_for = now - last_progress
            query_reason: str | None = None
            if (
                total > 0
                and seen >= total
                and activity > last_status_activity
                and quiet_for >= tail_wait
            ):
                query_reason = (
                    f"source read all {total} payload blocks and has been quiet "
                    f"for {quiet_for:.1f}s"
                )
            elif quiet_for >= stall_wait:
                query_reason = f"no new source block read for {quiet_for:.0f}s"

            if query_reason is not None:
                print(
                    f"[download] {query_reason}; checking destination status"
                )
                status = remote_command_with_seeder(
                    controller, args.target, "ota status", seeder,
                    "during transfer",
                )
                if (reboot_recovery is not None and not reboot_offered
                        and download_manifest_id(status) == package.manifest_id
                        and re.search(r"download: failed \(manifest timeout\) 0/0\b", status, re.I)):
                    reboot_offered = True
                    if reboot_recovery(status, deadline):
                        last_progress = time.monotonic()
                        continue
                if recover_legacy_manifest_timeout(
                    controller, args, package, seeder, status, deadline, legacy_recoveries
                ):
                    legacy_recoveries += 1
                    last_progress = time.monotonic()
                    continue
                require_package_session(status, package)
                if "ready to install" in status.lower():
                    return status
                # A status exchange can overlap a useful retry read. Snapshot
                # it on the next loop and remain passive until that activity
                # drains. If nothing else moves, use the radio-scaled stall
                # interval before the next diagnostic query.
                last_status_activity = activity
                last_progress = time.monotonic()
                continue
            time.sleep(min(1.0, max(0.0, deadline - time.monotonic())))
        raise OtaError(
            "transfer timeout; the partial download remains staged and can "
            "resume when the same mOTA is served again"
        )

    time.sleep(min(first_wait, max(0.0, deadline - time.monotonic())))
    while time.monotonic() < deadline:
        query_started = time.monotonic()
        status = remote_command_with_seeder(
            controller, args.target, "ota status", seeder, "during transfer"
        )
        query_seconds = time.monotonic() - query_started
        if (reboot_recovery is not None and not reboot_offered
                and download_manifest_id(status) == package.manifest_id
                and re.search(r"download: failed \(manifest timeout\) 0/0\b", status, re.I)):
            reboot_offered = True
            if reboot_recovery(status, deadline):
                time.sleep(min(first_wait, max(0.0, deadline - time.monotonic())))
                continue
        if recover_legacy_manifest_timeout(
            controller, args, package, seeder, status, deadline, legacy_recoveries
        ):
            legacy_recoveries += 1
            time.sleep(min(first_wait, max(0.0, deadline - time.monotonic())))
            continue
        require_package_session(status, package)
        lowered = status.lower()
        if "ready to install" in lowered:
            return status
        next_poll = adaptive_poll_interval(
            poll_seconds, float(args.poll_seconds), query_seconds,
            float(args.reply_timeout),
        )
        if round(next_poll) != round(poll_seconds):
            print(
                f"[download] adaptive status interval "
                f"{round(poll_seconds)}s -> {round(next_poll)}s "
                f"(query {query_seconds:.1f}s)"
            )
        poll_seconds = next_poll
        time.sleep(poll_seconds)
    raise OtaError(
        "transfer timeout; the partial download remains staged and can resume when the same mOTA is served again"
    )


def parse_temp_radio_reply_minutes(node: str, reply: str) -> int:
    """Return the lease length from normalized or raw serial CLI output."""
    matches = re.findall(
        r"(?:^|\n)\s*(?:->\s*)?OK\s+-\s+temp params for\s+"
        r"(\d+)\s+mins\b",
        reply.replace("\r", ""),
        re.IGNORECASE,
    )
    if not matches:
        raise OtaError(f"{node} did not accept TempRadio: {reply}")
    if len(matches) != 1:
        raise OtaError(
            f"{node} did not return one exact TempRadio acknowledgement: {reply}"
        )
    return int(matches[0])


def require_temp_radio_reply(
    node: str,
    reply: str,
    expected_minutes: int | None = None,
) -> int:
    actual_minutes = parse_temp_radio_reply_minutes(node, reply)
    if expected_minutes is not None and actual_minutes != expected_minutes:
        raise OtaError(
            f"{node} acknowledged a {actual_minutes}-minute TempRadio lease; "
            f"the reachability rehearsal requires exactly {expected_minutes} minutes"
        )
    return actual_minutes


def temp_radio_command_minutes(command: str) -> int:
    match = re.fullmatch(r"\s*tempradio\s+[^\r\n]*,(\d+)\s*", command)
    if match is None:
        raise OtaError(f"invalid relative TempRadio command: {command!r}")
    return int(match.group(1))


def require_normal_radio_reply(node: str, reply: str) -> None:
    matches = re.findall(
        r"(?:^|\n)\s*(?:->\s*)?OK\s+-\s+normal radio restore "
        r"scheduled\b",
        reply.replace("\r", ""),
        re.IGNORECASE,
    )
    if len(matches) != 1:
        raise OtaError(
            f"{node} did not accept one exact normal-radio restore: {reply}"
        )


def parse_cli_public_key(reply: str, label: str) -> str:
    matches = re.findall(
        r"(?:^|\n)\s*(?:->\s*)?>\s*([0-9A-Fa-f]{64})\s*(?=$|\n)",
        reply.replace("\r", ""),
    )
    if len(matches) != 1:
        raise OtaError(f"{label} did not return an exact public key: {reply}")
    return matches[0].lower()


def parse_cli_value(reply: str, label: str) -> str:
    """Read one ``get`` value from normalized or raw ``meshcli -r`` output."""
    matches = re.findall(
        r"(?:^|\n)\s*(?:->\s*)?>\s*(\S(?:.*?\S)?)\s*(?=$|\n)",
        reply.replace("\r", ""),
    )
    if len(matches) != 1:
        raise OtaError(f"{label} did not return one exact CLI value: {reply}")
    return matches[0]


def require_no_existing_temp_schedule(reply: str | None, label: str) -> bool:
    """Refuse existing work and report whether scheduling is supported."""
    if reply is None:
        return False
    text = reply.strip()
    if not text:
        raise OtaError(
            f"could not prove {label} has no scheduled TempRadio work: "
            "empty reply"
        )
    lowered = text.lower()
    if (
        lowered.startswith(("unknown command", "command not found"))
        or "unknown setting" in lowered
        or "unsupported" in lowered
    ):
        # Older firmware exposes only the bounded immediate `tempradio`
        # command. It has no user-managed scheduled-entry table to preserve.
        return False
    schedule_values = re.findall(
        r"(?:^|\n)\s*(?:->\s*)?>\s*(\S(?:.*?\S)?)\s*(?=$|\n)",
        text.replace("\r", ""),
    )
    if len(schedule_values) == 1 and schedule_values[0].casefold() == "-none-":
        return True
    if schedule_values:
        raise OtaError(
            f"{label} already has scheduled TempRadio work; the rehearsal "
            f"would replace it: {text}"
        )
    raise OtaError(
        f"could not prove {label} has no scheduled TempRadio work: {text}"
    )


def require_scheduled_temp_radio_reply(node: str, reply: str) -> None:
    matches = re.findall(
        r"(?:^|\n)\s*(?:->\s*)?OK\s+-\s+tempradioat\s+"
        r"\d+\s+in\s+\S+",
        reply.replace("\r", ""),
        re.IGNORECASE,
    )
    if len(matches) != 1:
        raise OtaError(
            f"{node} did not accept one exact fixed TempRadio schedule: {reply}"
        )


def scheduled_temp_radio_command(
    args: argparse.Namespace,
    start_epoch: int,
    end_epoch: int,
) -> str:
    if start_epoch <= 0 or end_epoch <= start_epoch or end_epoch > 0xFFFFFFFF:
        raise OtaError("invalid fixed TempRadio rehearsal interval")
    freq, bandwidth, sf, cr, _configured_minutes = args.temp_values
    return (
        f"set tempradioat {format_decimal(freq)},"
        f"{format_decimal(bandwidth)},{sf},{cr},{start_epoch},{end_epoch}"
    )


def sample_remote_clock(
    controller: Controller,
    target: str,
    expected_public_key: str,
    *,
    timeout: float,
) -> RemoteClockSample:
    """Bracket an authenticated clock read with host monotonic/wall samples."""
    monotonic_started_at = time.monotonic()
    host_started_at = time.time()
    epoch = controller.get_contact_clock(
        target, expected_public_key, timeout=timeout
    )
    host_completed_at = time.time()
    monotonic_completed_at = time.monotonic()
    if monotonic_completed_at < monotonic_started_at:
        raise OtaError("host monotonic clock moved backward during remote read")
    return RemoteClockSample(
        epoch=epoch,
        monotonic_started_at=monotonic_started_at,
        monotonic_completed_at=monotonic_completed_at,
        host_started_at=host_started_at,
        host_completed_at=host_completed_at,
    )


def require_remote_clock_within_host_policy(
    sample: RemoteClockSample,
    target: str,
) -> None:
    """Reject a remote clock that might be over ten minutes ahead of host."""
    # The returned epoch may have been sampled at the beginning of the complete
    # request/response interval.  Advance it through the full measured RTT and
    # compare it with the earliest wall-clock sample, which is the conservative
    # upper lead when the host clock changed during the operation.
    remote_completed_upper = sample.epoch + math.ceil(
        sample.round_trip_seconds
    )
    host_lower = math.floor(
        min(sample.host_started_at, sample.host_completed_at)
    )
    lead = remote_completed_upper - host_lower
    if lead > TEMP_RADIO_CLOCK_MAX_AHEAD_SECONDS:
        raise OtaError(
            f"{target} clock may be {lead}s ahead of this host after its "
            f"{sample.round_trip_seconds:.1f}s clock-read RTT (maximum allowed "
            f"is {TEMP_RADIO_CLOCK_MAX_AHEAD_SECONDS}s); refusing a remote "
            "clock mutation"
        )


def pin_remote_clock_forward(
    controller: Controller,
    target: str,
    expected_public_key: str,
    *,
    password: str | None = None,
) -> RemoteClockSample:
    """Freeze automatic backward mesh sync using a replay-safe fixed epoch.

    Current firmware has a monotonic hard end for scheduled TempRadio. Older
    scheduling-capable firmware does not, so a later backward RTC correction
    could otherwise postpone a pending window. `time N` is forward-only and
    suppresses mesh clock consensus for this boot. The fixed write is sent
    exactly once. A missing acknowledgement is reconciled through an
    authenticated clock readback, never by adding another per-target lead.
    """
    timeout = float(TEMP_RADIO_PREFLIGHT_OPERATION_TIMEOUT_SECONDS)
    # Retry the complete read sample, never the fixed clock write below. Each
    # attempt owns a fresh marker and host interval, so a lost reply cannot
    # contaminate the successful sample's RTT or schedule uncertainty.
    before = retry_transmission_bounded(
        lambda: sample_remote_clock(
            controller, target, expected_public_key, timeout=timeout,
        ),
        f"initial clock read from {target}",
    )
    require_remote_clock_within_host_policy(before, target)

    host_now = math.ceil(
        max(before.host_started_at, before.host_completed_at, time.time())
    )
    remote_now_upper = before.epoch + math.ceil(before.round_trip_seconds)
    # Bring a stale node to one common host-relative lead. If it is already
    # farther ahead, advance only one second so repeated rehearsals cannot add
    # two minutes on every run merely to disable automatic backward sync.
    requested = max(
        host_now + TEMP_RADIO_REMOTE_CLOCK_PIN_LEAD_SECONDS,
        remote_now_upper + 1,
    )
    if requested > 0xFFFFFFFF:
        raise OtaError(f"{target} clock is too near the epoch limit to pin")
    if requested - host_now > TEMP_RADIO_CLOCK_MAX_AHEAD_SECONDS:
        raise OtaError(
            f"safe forward-clock request for {target} would be "
            f"{requested - host_now}s ahead of this host, beyond the ten-minute "
            "drift policy"
        )

    acknowledgement_lost = False
    backward_rejected = False
    try:
        reply = controller.remote_command(
            target,
            f"time {requested}",
            password=password,
            retry=False,
            reply_timeout=min(
                int(getattr(controller, "reply_timeout", 20)),
                TEMP_RADIO_PREFLIGHT_OPERATION_TIMEOUT_SECONDS,
            ),
            operation_timeout=TEMP_RADIO_PREFLIGHT_OPERATION_TIMEOUT_SECONDS,
        )
    except TransmissionError as exc:
        acknowledgement_lost = True
        print(
            f"[clock] {target} forward-clock acknowledgement was lost ({exc}); "
            "resolving the one-shot fixed write by authenticated readback"
        )
    else:
        lowered = reply.lower()
        backward_rejected = "cannot go backwards" in lowered
        if "clock set" not in lowered and not backward_rejected:
            raise OtaError(
                f"{target} did not acknowledge a forward-only clock pin: "
                f"{reply}"
            )

    after = retry_transmission_bounded(
        lambda: sample_remote_clock(
            controller, target, expected_public_key, timeout=timeout
        ),
        f"forward-clock readback from {target}",
    )
    require_remote_clock_within_host_policy(after, target)
    if after.epoch < requested:
        outcome = (
            "lost acknowledgement"
            if acknowledgement_lost
            else "backward rejection"
            if backward_rejected
            else "acknowledged write"
        )
        raise OtaError(
            f"{target} {outcome} could not be reconciled: clock readback "
            f"{after.epoch} did not reach the one-shot fixed value {requested}; "
            "the command was not replayed"
        )
    print(
        f"[clock] {target} forward-only clock pin verified at {after.epoch} "
        f"with {after.round_trip_seconds:.1f}s RTT; automatic backward mesh "
        "sync is suppressed for this boot"
    )
    return after


def bounded_remote_command(
    controller: Controller,
    target_name: str,
    command: str,
    *,
    password: str | None = None,
    deadline: float | None = None,
    retry_limit: int = TRANSMISSION_RETRY_LIMIT,
    deadline_label: str = "three-minute rehearsal lease",
) -> str:
    label = f"{command!r} reachability proof on {target_name}"

    def run_once() -> str:
        options: dict[str, object] = {
            "password": password,
            "retry": False,
        }
        if deadline is not None:
            remaining = deadline - time.monotonic()
            if remaining <= 1.0:
                raise TransmissionError(
                    f"{label} has no safe operation window left in the "
                    f"{deadline_label}"
                )
            base_reply_timeout = int(getattr(controller, "reply_timeout", 20))
            options["reply_timeout"] = max(
                1, min(base_reply_timeout, int(max(1.0, remaining)))
            )
            options["operation_timeout"] = max(
                1.0,
                min(
                    TEMP_RADIO_PREFLIGHT_OPERATION_TIMEOUT_SECONDS,
                    remaining,
                ),
            )
        return controller.remote_command(target_name, command, **options)

    if deadline is not None:
        return retry_transmission_before_deadline(
            run_once,
            label,
            deadline,
            retry_limit=retry_limit,
            deadline_label=deadline_label,
        )
    return retry_transmission_bounded(run_once, label)


def read_remote_public_key_bounded(
    controller: Controller,
    target_name: str,
    *,
    password: str | None = None,
    deadline: float | None = None,
) -> str:
    reply = bounded_remote_command(
        controller,
        target_name,
        "get public.key",
        password=password,
        deadline=deadline,
    )
    return parse_cli_public_key(reply, target_name)


def read_source_public_key_bounded(
    args: argparse.Namespace,
    *,
    deadline: float | None = None,
) -> str:
    if not getattr(args, "source_full_companion", False):
        reply = optional_source_cli_command(args, "get public.key", deadline=deadline)
        if reply is not None:
            return parse_cli_public_key(reply, "OTA source")
    # Full Companion has no repeater `get public.key` command. Its supported
    # USB/TCP terminal supplies the local key in a fresh welcome banner instead.
    # Unknown firmware can reach this path only after an explicit unsupported
    # reply, never after a timeout, access denial, or malformed key.
    reply = source_cli_command(
        args, "ver", bounded=True, deadline=deadline, full_companion_identity=True,
    )
    key = parse_cli_public_key(reply, "OTA source")
    args.source_full_companion = True
    return key


def prove_shared_source_terminal_bounded(
    args: argparse.Namespace,
    expected_public_key: str,
    *,
    deadline: float | None = None,
) -> None:
    """Prove the shared Full terminal bound to its verified Binary key."""
    verified_key = getattr(args, "shared_source_public_key", None)
    if (
        not isinstance(verified_key, str)
        or not re.fullmatch(r"[0-9A-Fa-f]{64}", verified_key)
        or verified_key.lower() != expected_public_key.lower()
    ):
        raise OtaError(
            "shared Full Companion terminal is not bound to the already "
            "verified Binary Companion public key"
        )
    reply = source_cli_command(
        args,
        "ver",
        bounded=True,
        deadline=deadline,
    )
    if extract_reply_version(reply) is None:
        raise OtaError(
            "shared Full Companion terminal did not answer supported `ver`: "
            f"{reply or 'no output'}"
        )


def read_source_name_bounded(
    args: argparse.Namespace,
    *,
    deadline: float | None = None,
) -> str:
    reply = source_cli_command(
        args, "get name", bounded=True, deadline=deadline
    )
    return parse_cli_value(reply, "OTA source name")


def require_destination_preflight_identity(
    controller: Controller,
    args: argparse.Namespace,
    target: TargetInfo,
    phase: str,
    *,
    deadline: float | None = None,
    retry_limit: int = TRANSMISSION_RETRY_LIMIT,
    deadline_label: str = "three-minute rehearsal lease",
) -> None:
    status = bounded_remote_command(
        controller,
        args.target,
        "ota status",
        deadline=deadline,
        retry_limit=retry_limit,
        deadline_label=deadline_label,
    )
    target_match = re.search(r"\btarget:([0-9A-Fa-f]{8})\b", status)
    if target_match is None or int(target_match.group(1), 16) != target.target_id:
        raise OtaError(
            f"destination {phase} identity did not report target "
            f"{target.target_id:08X}: {status}"
        )
    if target.hw_id is not None:
        hw_match = re.search(r"\bhw=([^ |]+)", status)
        if hw_match is None or hw_match.group(1) != target.hw_id:
            raise OtaError(
                f"destination {phase} identity did not report hardware "
                f"{target.hw_id}: {status}"
            )

    identity = bounded_remote_command(
        controller,
        args.target,
        "ota self",
        deadline=deadline,
        retry_limit=retry_limit,
        deadline_label=deadline_label,
    )
    hash_match = re.search(r"\bbase_hash=([0-9A-Fa-f]{16})\b", identity)
    if (
        hash_match is None
        or bytes.fromhex(hash_match.group(1)) != target.base_hash
    ):
        raise OtaError(
            f"destination {phase} identity did not report running body "
            f"{target.base_hash.hex().upper()}: {identity}"
        )


def parse_source_temp_radio_status(
    reply: str,
) -> tuple[str, RadioSettings | None] | None:
    """Parse a Full Companion TempRadio status; legacy text CLIs return None."""
    text = reply.replace("\r", "").strip()
    if not text:
        raise OtaError("OTA source returned an empty TempRadio status")
    prefix = r"(?:^|\n)\s*(?:->\s*)?(?:>\s*)?"
    suffix = r"\s*(?=$|\n)"
    inactive_matches = re.findall(
        prefix + r"TempRadio inactive" + suffix,
        text,
        re.IGNORECASE,
    )
    # Newer firmware adds the wire preamble and optional semicolon-delimited
    # timing diagnostics; older firmware ends immediately after the tuple.
    active_matches = re.findall(
        prefix + r"TempRadio (active|pending):\s*"
        r"([0-9]+(?:\.[0-9]+)?),([0-9]+(?:\.[0-9]+)?),"
        r"(\d+),(\d+)(?:\s+\d+s left)?"
        r"(?:,preamble=\d+)?(?:;[^\n;]+)*" + suffix,
        text,
        re.IGNORECASE,
    )
    if len(inactive_matches) + len(active_matches) != 1:
        raise OtaError(f"OTA source returned an invalid TempRadio status: {reply}")
    if inactive_matches:
        return "inactive", None
    match = active_matches[0]
    return (
        match[0].lower(),
        RadioSettings(
            float(match[1]),
            float(match[2]),
            int(match[3]),
            int(match[4]),
            False,
        ),
    )


def read_source_temp_radio_status(
    args: argparse.Namespace,
    *,
    deadline: float | None = None,
) -> tuple[str, RadioSettings | None] | None:
    # Bare `tempradio` is available on Full Companions. Older repeater CLIs
    # reject it. Only that explicit rejection maps to None; a transport failure
    # or silent reply must never masquerade as a safe legacy source.
    reply = optional_source_cli_command(args, "tempradio", deadline=deadline)
    return None if reply is None else parse_source_temp_radio_status(reply)


def ensure_source_clock_gate_safe(
    args: argparse.Namespace,
) -> tuple[int, int] | None:
    """Prove a managed source has no TempRadio work, then gate its clock.

    Advancing a stale RTC can make an absolute schedule become due. Inspect
    both the immediate-override status and the fixed schedule first, while the
    endpoint is still local-only. An explicit legacy rejection proves that the
    corresponding scheduled feature does not exist; transport ambiguity never
    does. The clock operation itself remains forward-only with exact readback.
    """
    if not has_managed_source_cli(args):
        return None
    source_status = read_source_temp_radio_status(args)
    if source_status is not None and source_status[0] != "inactive":
        raise OtaError(
            "OTA source already has active or pending TempRadio work; its "
            f"clock will not be changed: {source_status[0]}"
        )
    require_no_existing_temp_schedule(
        optional_source_cli_command(args, "get tempradioat"),
        "OTA source",
    )
    return ensure_source_clock_safe(args)


def require_radio_settings(
    actual: RadioSettings,
    expected: RadioSettings,
    label: str,
) -> None:
    if not expected.matches(actual):
        raise OtaError(
            f"{label} tuple mismatch: expected {expected.meshcli_value()}, "
            f"got {actual.meshcli_value()}"
        )


def run_temp_radio_preflight(
    controller: Controller,
    args: argparse.Namespace,
    target: TargetInfo,
    normal_radio: RadioSettings,
    temp_radio: RadioSettings,
) -> None:
    """Qualify every OTA hop with an independent three-minute lease.

    This rehearsal owns only its short leases and controller handoff. It never
    touches the long-window ownership flags used by the transfer cleanup, and
    it never starts a seeder, pull, download, or install. Every possibly sent
    short lease is allowed to expire before this function returns or raises.
    """
    if getattr(args, "source_already_temp", False):
        raise OtaError(
            "the required three-minute TempRadio rehearsal cannot qualify an "
            "unmanaged --source-already-temp source; provide its local CLI"
        )
    if not has_managed_source_cli(args):
        raise OtaError(
            "the required three-minute TempRadio rehearsal needs a managed "
            "source CLI so its identity and automatic return can be checked"
        )
    same_modulation = (
        abs(normal_radio.frequency - temp_radio.frequency) <= 0.001
        and abs(normal_radio.bandwidth - temp_radio.bandwidth) <= 0.001
        and normal_radio.spreading_factor == temp_radio.spreading_factor
        and normal_radio.coding_rate == temp_radio.coding_rate
    )
    if same_modulation:
        raise OtaError(
            "the three-minute rehearsal requires --temp-radio frequency, "
            "bandwidth, spreading factor, or coding rate to differ from the "
            "normal tuple; otherwise on-air reachability cannot prove that "
            "TempRadio was armed"
        )

    shared_controller = bool(
        getattr(args, "source_shares_controller", False)
    )
    relay_values: list[tuple[str, str]] = list(
        getattr(args, "relay_values", [])
    )
    remote_nodes: list[tuple[str, str | None]] = [
        (args.target, None),
        *((name, password) for name, password in relay_values),
    ]
    remote_names = [name.casefold() for name, _password in remote_nodes]
    if len(set(remote_names)) != len(remote_names):
        raise OtaError(
            "the destination and controlled --relay contact names must be "
            "unique for the three-minute rehearsal"
        )

    # Local source reads are deliberately before any LoRa mutation. A separate
    # source must also be a controller contact so the rehearsal proves that its
    # antenna/radio—not merely its USB or TCP console—works on both tuples.
    require_radio_settings(
        controller.get_radio(), normal_radio, "preflight controller normal"
    )
    controller_key = controller.get_public_key().lower()
    if shared_controller:
        # verify_shared_source_identity already bound port 5002's banner to
        # this exact port-5000 Binary key. Re-prove the supported terminal
        # surface instead of issuing repeater-only `get public.key`.
        source_key = controller_key
        prove_shared_source_terminal_bounded(args, source_key)
    else:
        source_key = read_source_public_key_bounded(args)
    configured_source_contact = getattr(args, "source_contact_value", None)
    source_name = None
    if not shared_controller and configured_source_contact is None:
        source_name = read_source_name_bounded(args)
    if shared_controller:
        source_contact: str | None = None
    elif configured_source_contact is not None:
        source_contact = str(configured_source_contact)
    else:
        source_contact = str(source_name)
    if source_contact is not None and not source_contact.strip():
        raise OtaError(
            "the separate OTA source on-air proof needs a non-empty contact "
            "name; use --source-contact NAME"
        )

    # No remote packet may leave a stale participant: the destination's replay
    # guard will silently reject an old controller timestamp even when RF and
    # ACL are healthy. Inspect the source's local TempRadio state before a
    # forward clock correction can make absolute work due, then complete both
    # clock gates before the first on-air challenge or admin login.
    source_clock_window = ensure_source_clock_gate_safe(args)
    assert source_clock_window is not None
    controller_epoch = ensure_controller_clock_safe(controller)
    if shared_controller:
        # The terminal sync above can advance the shared RTC after the first
        # Binary read. Re-read exact seconds and bind both transport views.
        controller_epoch = controller.get_clock(
            timeout=float(TEMP_RADIO_PREFLIGHT_OPERATION_TIMEOUT_SECONDS)
        )
        require_shared_clock_agreement(
            controller_epoch, source_clock_window
        )

    participant_names = [name for name, _password in remote_nodes]
    if source_contact is not None:
        participant_names.append(source_contact)
    normalized_names = [name.casefold() for name in participant_names]
    if len(set(normalized_names)) != len(normalized_names):
        raise OtaError(
            "the destination, separate OTA source, and controlled --relay "
            "contact names must be unique for the three-minute rehearsal"
        )

    # Controller.remote_command filters each admin reply to the selected
    # contact key. The separate source instead uses a plain-message ACK because
    # Full Companions do not expose repeater admin commands; its complete
    # contact key plus message-specific ACK still proves the exact identity.
    remote_keys = {
        name: read_remote_public_key_bounded(
            controller, name, password=password
        )
        for name, password in remote_nodes
    }
    if source_contact is None and source_key != controller_key:
        raise OtaError(
            "shared Full Companion local CLI identity differs from the "
            f"controller: source={source_key}, controller={controller_key}"
        )

    def require_remote_schedule_empty(
        name: str,
        password: str | None,
    ) -> None:
        schedule_supported = require_no_existing_temp_schedule(
            bounded_remote_command(
                controller,
                name,
                "get tempradioat",
                password=password,
            ),
            name,
        )
        if not schedule_supported:
            raise OtaError(
                f"{name} does not support fixed `tempradioat` windows; "
                "the mandatory rehearsal will not use an immediate mutation "
                "whose controller retry can arrive after cleanup"
            )

    def require_source_temp_work_absent() -> None:
        source_status = read_source_temp_radio_status(args)
        if source_status is not None and source_status[0] != "inactive":
            raise OtaError(
                "OTA source acquired active or pending TempRadio work during "
                f"the read-only preflight: {source_status[0]}"
            )
        require_no_existing_temp_schedule(
            optional_source_cli_command(args, "get tempradioat"),
            "OTA source",
        )

    for name, password in remote_nodes:
        require_remote_schedule_empty(name, password)
    # This is still a wholly read-only phase: no fixed schedule, immediate
    # TempRadio override, seeder, or transfer has been armed. Give a marginal
    # normal link more chances than an operation inside the live three-minute
    # lease, while retaining one absolute deadline and exact status/body proof.
    normal_baseline_deadline = (
        time.monotonic() + TEMP_RADIO_NORMAL_BASELINE_TIMEOUT_SECONDS
    )
    require_destination_preflight_identity(
        controller,
        args,
        target,
        "normal-channel baseline",
        deadline=normal_baseline_deadline,
        retry_limit=TEMP_RADIO_NORMAL_BASELINE_RETRY_LIMIT,
        deadline_label="normal-channel baseline proof budget",
    )

    # The larger read-only loss budget may have taken four minutes. Refresh
    # every no-work proof now so a schedule introduced during that wait cannot
    # be activated by the forward clock pins or overwritten by the rehearsal.
    require_source_temp_work_absent()

    command = temp_radio_command_for_minutes(
        args, TEMP_RADIO_PREFLIGHT_MINUTES
    )
    short_leases_may_be_active = False
    controller_may_need_restore = False
    natural_expiry_waited = False
    normal_proven = False
    normal_return_needed_recovery = False
    earliest_lease_expiry: float | None = None
    latest_lease_expiry: float | None = None
    primary_error: BaseException | None = None
    cleanup_errors: list[str] = []

    def record_possible_lease(
        started_at: float,
        completed_at: float,
        minutes: int = TEMP_RADIO_PREFLIGHT_MINUTES,
    ) -> None:
        nonlocal earliest_lease_expiry, latest_lease_expiry
        # Start is the earliest instant the mutation could have reached the
        # node. Completion is the latest instant an acknowledged/retried local
        # command could have done so. The two bounds prevent both false temp
        # proofs and an early cleanup return.
        earliest = started_at + minutes * 60
        latest = completed_at + minutes * 60
        earliest_lease_expiry = (
            earliest
            if earliest_lease_expiry is None
            else min(earliest_lease_expiry, earliest)
        )
        latest_lease_expiry = (
            latest
            if latest_lease_expiry is None
            else max(latest_lease_expiry, latest)
        )

    def record_fixed_lease(
        earliest_expiry: float,
        latest_expiry: float,
    ) -> None:
        nonlocal earliest_lease_expiry, latest_lease_expiry
        if latest_expiry < earliest_expiry:
            raise OtaError("fixed TempRadio lease bounds are inverted")
        earliest_lease_expiry = (
            earliest_expiry
            if earliest_lease_expiry is None
            else min(earliest_lease_expiry, earliest_expiry)
        )
        latest_lease_expiry = (
            latest_expiry
            if latest_lease_expiry is None
            else max(latest_lease_expiry, latest_expiry)
        )

    def wait_until(deadline: float, label: str) -> None:
        seconds = max(0.0, deadline - time.monotonic())
        if seconds > 0:
            print(f"[preflight] waiting {seconds:.1f}s for {label}")
            time.sleep(seconds)

    def temp_proof_deadline(label: str, reserve: float = 0.0) -> float:
        if earliest_lease_expiry is None:
            raise OtaError(f"{label}: no three-minute lease was armed")
        remaining = earliest_lease_expiry - time.monotonic()
        if remaining <= reserve:
            raise OtaError(
                f"{label} cannot finish before the first three-minute lease "
                f"expires ({max(0.0, remaining):.1f}s remain, "
                f"{reserve:.1f}s required)"
            )
        return earliest_lease_expiry

    def controller_timeout(deadline: float | None = None) -> float:
        if deadline is None:
            return float(TEMP_RADIO_PREFLIGHT_OPERATION_TIMEOUT_SECONDS)
        remaining = deadline - time.monotonic()
        if remaining <= 0:
            raise OtaError("controller operation exceeded the rehearsal lease")
        return min(
            float(TEMP_RADIO_PREFLIGHT_OPERATION_TIMEOUT_SECONDS),
            remaining,
        )

    def prove_source_on_air(
        phase: str,
        *,
        deadline: float | None = None,
    ) -> None:
        if source_contact is None:
            return
        label = f"OTA source {phase} on-air ACK"

        def run_once() -> None:
            controller.prove_contact_ack(
                source_contact,
                source_key,
                label,
                timeout=controller_timeout(deadline),
            )

        if deadline is None:
            retry_transmission_bounded(run_once, label)
        else:
            retry_transmission_before_deadline(run_once, label, deadline)

    def prove_remote_identities(
        phase: str,
        *,
        deadline: float | None = None,
    ) -> None:
        for name, password in remote_nodes:
            actual = read_remote_public_key_bounded(
                controller,
                name,
                password=password,
                deadline=deadline,
            )
            if actual != remote_keys[name]:
                raise OtaError(
                    f"{name} {phase} public key changed: expected "
                    f"{remote_keys[name]}, got {actual}"
                )
        prove_source_on_air(phase, deadline=deadline)
        require_destination_preflight_identity(
            controller, args, target, phase, deadline=deadline
        )

    def prove_source_identity(
        phase: str,
        *,
        deadline: float | None = None,
    ) -> None:
        if shared_controller:
            prove_shared_source_terminal_bounded(
                args, source_key, deadline=deadline
            )
            return
        actual = read_source_public_key_bounded(args, deadline=deadline)
        if actual != source_key:
            raise OtaError(
                f"OTA source {phase} public key changed: expected "
                f"{source_key}, got {actual}"
            )

    def prove_controller_identity(
        phase: str,
        *,
        deadline: float | None = None,
    ) -> None:
        actual = controller.get_public_key(
            timeout=controller_timeout(deadline)
        ).lower()
        if actual != controller_key:
            raise OtaError(
                f"controller {phase} public key changed: expected "
                f"{controller_key}, got {actual}"
            )

    def wait_for_natural_expiry() -> None:
        nonlocal natural_expiry_waited
        if natural_expiry_waited or not short_leases_may_be_active:
            return
        if latest_lease_expiry is None:
            raise OtaError(
                "rehearsal mutation ownership is armed without a lease deadline"
            )
        wait_until = latest_lease_expiry + TEMP_RADIO_PREFLIGHT_MARGIN_SECONDS
        seconds = max(0.0, wait_until - time.monotonic())
        print(
            "[preflight] waiting "
            f"{seconds:.1f}s for every independent lease and possible "
            "fixed rehearsal window to expire"
        )
        while True:
            remaining = wait_until - time.monotonic()
            if remaining <= 0:
                break
            # If interrupted, the finally block calls this function again and
            # resumes from the same absolute deadline instead of restarting a
            # complete three-minute wait.
            time.sleep(remaining)
        natural_expiry_waited = True

    def restore_controller_if_needed(label: str) -> None:
        nonlocal controller_may_need_restore
        if shared_controller:
            # Its bounded local override never overwrote the Binary saved tuple.
            controller_may_need_restore = False
            return
        if controller_may_need_restore:
            controller.set_radio(
                normal_radio,
                label,
                timeout=controller_timeout(),
            )
        else:
            actual = controller.get_radio(timeout=controller_timeout())
            if not normal_radio.matches(actual):
                controller.set_radio(
                    normal_radio,
                    label,
                    timeout=controller_timeout(),
                )
        controller_may_need_restore = False

    def recover_participants_on_temp() -> None:
        """Actively normalize every rehearsal-owned participant.

        A broken auto-return leaves the node unreachable from the normal
        tuple. Rejoin the exact rehearsal tuple, send the idempotent restore to
        every scripted node once, restore the local source last, and then put
        the controller back. Nodes which already returned simply cannot hear
        the temporary-channel restore and are validated by the later normal
        proof.
        """
        nonlocal controller_may_need_restore
        print(
            "[preflight] normal-path proof failed; attempting bounded "
            "temporary-channel recovery"
        )
        recovery_source_expiry: float | None = None
        recovery_retry_expiry: float | None = None
        recovery_diagnostics: list[str] = []
        recovery_interrupt: BaseException | None = None
        try:
            if shared_controller:
                try:
                    status = read_source_temp_radio_status(args)
                except (OtaError, OSError) as exc:
                    recovery_diagnostics.append(
                        f"source tuple read before recovery: {exc}"
                    )
                    status = None
                source_on_expected_temp = bool(
                    status is not None
                    and status[0] == "active"
                    and status[1] is not None
                    and RadioSettings(
                        temp_radio.frequency,
                        temp_radio.bandwidth,
                        temp_radio.spreading_factor,
                        temp_radio.coding_rate,
                        False,
                    ).matches(status[1])
                )
                if not source_on_expected_temp:
                    recovery_started = time.monotonic()
                    recovery_minutes = TEMP_RADIO_RETURN_MINUTES
                    # Record ownership before the write: a lost local reply can
                    # still mean the one-minute cleanup lease was accepted.
                    recovery_source_expiry = (
                        recovery_started + recovery_minutes * 60
                    )
                    try:
                        recovery_reply = source_cli_command(
                            args,
                            temp_radio_command_for_minutes(
                                args, TEMP_RADIO_RETURN_MINUTES
                            ),
                            bounded=True,
                            retry=False,
                        )
                        # An unexpected but explicit duration is still a real
                        # lease. Own that full interval before rejecting it.
                        recovery_minutes = parse_temp_radio_reply_minutes(
                            "OTA source recovery", recovery_reply
                        )
                        require_temp_radio_reply(
                            "OTA source recovery",
                            recovery_reply,
                            TEMP_RADIO_RETURN_MINUTES,
                        )
                    except (OtaError, OSError) as exc:
                        recovery_diagnostics.append(
                            f"source temporary rejoin: {exc}"
                        )
                    finally:
                        # The local operation may consume most of its 30-second
                        # bound before a reply is lost. Bound from completion,
                        # not merely from the pre-write timestamp.
                        recovery_source_expiry = max(
                            recovery_source_expiry,
                            time.monotonic()
                            + recovery_minutes * 60,
                        )
                    time.sleep(TEMP_RADIO_SWITCH_DELAY_SECONDS)
            else:
                controller_may_need_restore = True
                try:
                    controller.set_radio(
                        temp_radio,
                        "rejoin temporary tuple for rehearsal recovery",
                        timeout=controller_timeout(),
                    )
                except (OtaError, OSError) as exc:
                    recovery_diagnostics.append(
                        f"controller temporary rejoin: {exc}"
                    )
                time.sleep(TEMP_RADIO_SWITCH_DELAY_SECONDS)

            for name, password in remote_nodes:
                restore_started = time.monotonic()
                restore_reply_proven = False
                try:
                    reply = controller.remote_command(
                        name,
                        "normalradio",
                        password=password,
                        retry=False,
                        reply_timeout=min(
                            int(getattr(controller, "reply_timeout", 20)),
                            TEMP_RADIO_PREFLIGHT_OPERATION_TIMEOUT_SECONDS,
                        ),
                        operation_timeout=(
                            TEMP_RADIO_PREFLIGHT_OPERATION_TIMEOUT_SECONDS
                        ),
                    )
                except TransmissionError as exc:
                    # Ambiguity is safe for a restore command: never replay it,
                    # and let the exact normal-channel proof decide whether it
                    # arrived. A node which already returned is expected here.
                    print(
                        f"[preflight] {name} recovery reply unavailable: {exc}"
                    )
                except OtaError as exc:
                    recovery_diagnostics.append(f"{name}: {exc}")
                else:
                    try:
                        require_normal_radio_reply(name, reply)
                        restore_reply_proven = True
                    except OtaError as exc:
                        recovery_diagnostics.append(str(exc))
                finally:
                    if not restore_reply_proven:
                        possible_retry_expiry = (
                            # The host operation itself can consume its full
                            # timeout while firmware retains the mutation.
                            # Start the independent retry horizon only after
                            # host completion so no queued restore survives.
                            max(restore_started, time.monotonic())
                            + remote_cli_mutation_drain_seconds(temp_radio)
                        )
                        recovery_retry_expiry = (
                            possible_retry_expiry
                            if recovery_retry_expiry is None
                            else max(
                                recovery_retry_expiry,
                                possible_retry_expiry,
                            )
                        )
        except BaseException as exc:
            recovery_interrupt = exc
        finally:
            # The local source is always restored last, including legacy
            # sources whose bare TempRadio status command is unsupported.
            try:
                source_reply = source_cli_command(
                    args,
                    "normalradio",
                    bounded=True,
                )
                require_normal_radio_reply("OTA source", source_reply)
            except (OtaError, OSError) as exc:
                recovery_diagnostics.append(f"OTA source: {exc}")
            except BaseException as exc:
                if recovery_interrupt is None:
                    recovery_interrupt = exc
            try:
                time.sleep(TEMP_RADIO_SWITCH_DELAY_SECONDS)
            except BaseException as exc:
                if recovery_interrupt is None:
                    recovery_interrupt = exc
            if not shared_controller:
                try:
                    restore_controller_if_needed(
                        "restore controller after rehearsal recovery"
                    )
                except (OtaError, OSError) as exc:
                    recovery_diagnostics.append(
                        f"controller normal restore: {exc}"
                    )
                except BaseException as exc:
                    if recovery_interrupt is None:
                        recovery_interrupt = exc

        # Drain an ambiguously queued remote restore before another run can
        # arm a new lease which that harmless-but-late normalradio would
        # cancel. Also honor a shared source's independent one-minute safety
        # net even after an explicit normalradio reply.
        recovery_deadlines = [
            value
            for value in (recovery_source_expiry, recovery_retry_expiry)
            if value is not None
        ]
        if recovery_deadlines:
            recovery_wait_until = (
                max(recovery_deadlines)
                + TEMP_RADIO_PREFLIGHT_MARGIN_SECONDS
            )
            while True:
                remaining = recovery_wait_until - time.monotonic()
                if remaining <= 0:
                    break
                try:
                    time.sleep(remaining)
                except BaseException as exc:
                    if recovery_interrupt is None:
                        recovery_interrupt = exc
        if recovery_diagnostics:
            print(
                "[preflight] recovery diagnostics (normal proof remains "
                "authoritative): " + "; ".join(recovery_diagnostics)
            )
        if recovery_interrupt is not None:
            raise recovery_interrupt

    def prove_normal_path() -> None:
        nonlocal normal_proven
        require_radio_settings(
            controller.get_radio(timeout=controller_timeout()),
            normal_radio,
            "preflight controller return",
        )
        prove_controller_identity("after natural return")
        source_status = read_source_temp_radio_status(args)
        if source_status is not None and source_status[0] != "inactive":
            raise OtaError(
                "OTA source did not return automatically after its independent "
                f"three-minute lease: {source_status[0]}"
            )
        prove_source_identity("after natural return")
        prove_remote_identities("after natural return")
        normal_proven = True

    try:
        print(
            "[preflight] starting independent three-minute TempRadio "
            "reachability rehearsal"
        )
        prove_source_on_air("normal-channel baseline")

        # Pin and sample each independently drifting remote RTC before choosing
        # the common host activation instant. The explicit forward-only set
        # suppresses automatic backward mesh correction even on older
        # scheduling-capable firmware; current firmware also enforces an
        # independent monotonic hard end. Every duplicate scheduled command
        # still asks for one fixed epoch interval and can never extend it.
        clock_samples: dict[str, RemoteClockSample] = {}
        for name, password in remote_nodes:
            require_remote_schedule_empty(name, password)
            clock_sample = pin_remote_clock_forward(
                controller,
                name,
                remote_keys[name],
                password=password,
            )
            clock_samples[name] = clock_sample

        # Clock pinning is read-only with respect to radio work but can itself
        # take time on a lossy path. Make the last source/remote schedule
        # snapshot immediately before choosing and arming the fixed window.
        require_source_temp_work_absent()
        for name, password in remote_nodes:
            require_remote_schedule_empty(name, password)

        activation_at = (
            time.monotonic()
            + TEMP_RADIO_PREFLIGHT_ARM_BASE_SECONDS
            + len(remote_nodes)
            * TEMP_RADIO_PREFLIGHT_OPERATION_TIMEOUT_SECONDS
        )
        schedule_plan: dict[
            str,
            tuple[str, int, int, float, float, float, float],
        ] = {}
        for name, _password in remote_nodes:
            sample = clock_samples[name]
            seconds_to_activation = max(
                1, math.ceil(activation_at - sample.monotonic_completed_at)
            )
            start_epoch = sample.epoch + seconds_to_activation
            end_epoch = (
                start_epoch + TEMP_RADIO_PREFLIGHT_MINUTES * 60
            )
            projected_start_earliest, projected_start_latest = (
                sample.projected_host_bounds(start_epoch)
            )
            projected_end_earliest, projected_end_latest = (
                sample.projected_host_bounds(end_epoch)
            )
            schedule_plan[name] = (
                scheduled_temp_radio_command(
                    args, start_epoch, end_epoch
                ),
                start_epoch,
                end_epoch,
                projected_start_earliest,
                projected_start_latest,
                projected_end_earliest,
                projected_end_latest,
            )

        remote_activation_earliest = min(
            plan[3] for plan in schedule_plan.values()
        )
        remote_activation_latest = max(
            plan[4] for plan in schedule_plan.values()
        )
        print(
            "[preflight] fixed remote activation host window "
            f"{remote_activation_earliest:.1f}-"
            f"{remote_activation_latest:.1f}; complete clock-read RTT "
            "uncertainty is owned"
        )

        # Destination first, followed by controlled relays in the documented
        # farthest-to-nearest order, while the controller remains normal.
        for name, password in remote_nodes:
            short_leases_may_be_active = True
            (
                scheduled_command,
                start_epoch,
                end_epoch,
                _projected_start_earliest,
                _projected_start_latest,
                projected_end_earliest,
                projected_end_latest,
            ) = schedule_plan[name]
            record_fixed_lease(
                projected_end_earliest
                - TEMP_RADIO_PREFLIGHT_SCHEDULE_GUARD_SECONDS,
                projected_end_latest
                + TEMP_RADIO_PREFLIGHT_SCHEDULE_GUARD_SECONDS,
            )
            try:
                reply = controller.remote_command(
                    name,
                    scheduled_command,
                    password=password,
                    retry=False,
                    reply_timeout=min(
                        int(getattr(controller, "reply_timeout", 20)),
                        TEMP_RADIO_PREFLIGHT_OPERATION_TIMEOUT_SECONDS,
                    ),
                    operation_timeout=(
                        TEMP_RADIO_PREFLIGHT_OPERATION_TIMEOUT_SECONDS
                    ),
                )
            except TransmissionError as exc:
                # Do not replay.  A delayed firmware retry is safe: it can
                # only install this same fixed interval before start_epoch;
                # at/after start_epoch the node rejects it as past work.
                print(
                    f"[preflight] {name} fixed TempRadio acknowledgement was "
                    f"lost ({exc}); outcome will be proven on air; window "
                    f"{start_epoch}-{end_epoch} cannot be extended"
                )
            else:
                require_scheduled_temp_radio_reply(name, reply)

        wait_until(
            remote_activation_earliest
            - TEMP_RADIO_PREFLIGHT_SOURCE_ARM_LEAD_SECONDS,
            "the earliest possible fixed remote TempRadio activation",
        )

        # The local source is armed last. Like each remote mutation, this is a
        # single attempt: a lost acknowledgement is resolved by its exact
        # on-air identity after handoff, never by extending the lease through a
        # blind replay.
        source_arm_deadline = temp_proof_deadline(
            "arming OTA source",
            TEMP_RADIO_PREFLIGHT_OPERATION_TIMEOUT_SECONDS
            + TEMP_RADIO_SWITCH_DELAY_SECONDS,
        )
        source_started_at = time.monotonic()
        source_minutes = TEMP_RADIO_PREFLIGHT_MINUTES
        short_leases_may_be_active = True
        try:
            try:
                source_reply = source_cli_command(
                    args,
                    command,
                    bounded=True,
                    deadline=source_arm_deadline,
                    retry=False,
                )
            except TransmissionError:
                print(
                    "[preflight] OTA source TempRadio acknowledgement was "
                    "lost; the exact on-air identity proof will resolve it"
                )
            else:
                source_minutes = parse_temp_radio_reply_minutes(
                    "OTA source", source_reply
                )
                require_temp_radio_reply(
                    "OTA source", source_reply, TEMP_RADIO_PREFLIGHT_MINUTES
                )
        finally:
            record_possible_lease(
                source_started_at,
                time.monotonic(),
                source_minutes,
            )

        wait_until(
            remote_activation_latest
            + TEMP_RADIO_PREFLIGHT_SCHEDULE_GUARD_SECONDS,
            "every RTT-bounded remote RTC to enter its fixed window",
        )
        handoff_deadline = temp_proof_deadline(
            "controller temporary handoff",
            TEMP_RADIO_PREFLIGHT_OPERATION_TIMEOUT_SECONDS
            + TEMP_RADIO_SWITCH_DELAY_SECONDS,
        )
        if not shared_controller:
            controller_may_need_restore = True
            controller.set_radio(
                temp_radio,
                "three-minute preflight controller handoff",
                timeout=controller_timeout(handoff_deadline),
            )
        temp_proof_deadline(
            "controller temporary handoff", TEMP_RADIO_SWITCH_DELAY_SECONDS
        )
        time.sleep(TEMP_RADIO_SWITCH_DELAY_SECONDS)
        proof_deadline = temp_proof_deadline("temporary path proof")

        source_status = read_source_temp_radio_status(
            args, deadline=proof_deadline
        )
        if shared_controller and source_status is None:
            raise OtaError(
                "shared Full Companion did not expose its TempRadio tuple "
                "during the three-minute rehearsal"
            )
        if source_status is not None:
            state, source_tuple = source_status
            if state != "active" or source_tuple is None:
                raise OtaError(
                    "OTA source did not report an active TempRadio tuple "
                    f"during rehearsal: {state}"
                )
            expected_source_tuple = RadioSettings(
                temp_radio.frequency,
                temp_radio.bandwidth,
                temp_radio.spreading_factor,
                temp_radio.coding_rate,
                False,
            )
            require_radio_settings(
                source_tuple,
                expected_source_tuple,
                "preflight OTA source",
            )
        if not shared_controller:
            require_radio_settings(
                controller.get_radio(
                    timeout=controller_timeout(proof_deadline)
                ),
                temp_radio,
                "preflight controller temporary",
            )
        prove_controller_identity("on TempRadio", deadline=proof_deadline)
        prove_source_identity("on TempRadio", deadline=proof_deadline)
        try:
            prove_remote_identities("on TempRadio", deadline=proof_deadline)
        except TransmissionError as exc:
            # The caller may offer a narrower bandwidth only after this
            # rehearsal's finally block owns expiry and proves normal return.
            raise TempRadioPathUnproven(str(exc)) from exc
        temp_proof_deadline("temporary path proof completion")

        if not shared_controller:
            # Binary `set radio` persists its tuple. Restore it immediately
            # after the temporary-path proof instead of leaving a controller
            # vulnerable to a host crash during the three-minute wait. The
            # destination/relay/source leases remain independently bounded and
            # are still required to expire naturally before normal proof.
            restore_controller_if_needed(
                "restore controller during three-minute preflight"
            )
        wait_for_natural_expiry()
        restore_controller_if_needed(
            "restore controller after three-minute preflight"
        )
        prove_normal_path()
        print(
            "[preflight] PASS: destination, controlled relays, source, and "
            "controller reached the exact tuple and returned to normal"
        )
    except BaseException as exc:  # cleanup must also run after Ctrl-C
        primary_error = exc
    finally:
        # These flags are local to the rehearsal. The long transfer has not
        # started and its cleanup ownership remains completely unarmed.
        if short_leases_may_be_active:
            if controller_may_need_restore and not shared_controller:
                try:
                    restore_controller_if_needed(
                        "restore controller after failed three-minute preflight"
                    )
                except KeyboardInterrupt as exc:
                    # A second Ctrl-C during early controller restoration must
                    # not bypass the absolute owned-lease wait below.
                    if primary_error is None:
                        primary_error = exc
                except (OtaError, OSError) as exc:
                    cleanup_errors.append(f"controller early restore: {exc}")
            while not natural_expiry_waited:
                try:
                    wait_for_natural_expiry()
                except KeyboardInterrupt as exc:
                    # Remember Ctrl-C, but do not let repeated interrupts make
                    # a script-owned lease survive this process. Each retry
                    # uses the same absolute expiry deadline.
                    if primary_error is None:
                        primary_error = exc
                    continue
                except BaseException as exc:
                    cleanup_errors.append(
                        f"bounded-lease expiry wait: {exc}"
                    )
                    break
            try:
                restore_controller_if_needed(
                    "restore controller after failed three-minute preflight"
                )
            except KeyboardInterrupt as exc:
                if primary_error is None:
                    primary_error = exc
            except (OtaError, OSError) as exc:
                cleanup_errors.append(f"controller restore: {exc}")
            if not normal_proven:
                first_normal_error: BaseException | None = None
                try:
                    prove_normal_path()
                except KeyboardInterrupt as exc:
                    if primary_error is None:
                        primary_error = exc
                    first_normal_error = exc
                except (OtaError, OSError) as exc:
                    first_normal_error = exc
                if first_normal_error is not None:
                    normal_return_needed_recovery = True
                    recovery_error: BaseException | None = None
                    try:
                        recover_participants_on_temp()
                    except (OtaError, OSError) as exc:
                        recovery_error = exc
                    except KeyboardInterrupt as exc:
                        if primary_error is None:
                            primary_error = exc
                        recovery_error = exc
                    try:
                        prove_normal_path()
                    except KeyboardInterrupt as exc:
                        if primary_error is None:
                            primary_error = exc
                        cleanup_errors.append(
                            "normal-path proof after active recovery was "
                            f"interrupted: {exc}"
                        )
                    except (OtaError, OSError) as exc:
                        detail = (
                            f"; active recovery: {recovery_error}"
                            if recovery_error is not None
                            else ""
                        )
                        cleanup_errors.append(
                            f"normal-path proof: {first_normal_error}{detail}; "
                            f"normal-path proof after active recovery: {exc}"
                        )
                    else:
                        # Exact identities on the normal tuple are
                        # authoritative even if a best-effort cleanup command
                        # reported an error. Keep any earlier independent
                        # cleanup diagnostics, but do not let them suppress the
                        # recovery attempt itself.
                        if recovery_error is not None:
                            print(
                                "[preflight] active recovery diagnostic "
                                f"after proven normal return: {recovery_error}"
                            )

    if primary_error is not None:
        if cleanup_errors:
            raise OtaError(
                f"three-minute TempRadio rehearsal failed: {primary_error}; "
                "cleanup also failed: " + "; ".join(cleanup_errors)
            ) from primary_error
        if isinstance(primary_error, TempRadioPathUnproven) and (
            not normal_proven or normal_return_needed_recovery
        ):
            raise OtaError(
                "temporary path proof failed and normal return required "
                "recovery; no in-run bandwidth retry is safe"
            ) from primary_error
        raise primary_error
    if cleanup_errors:
        raise OtaError(
            "three-minute TempRadio rehearsal cleanup failed: "
            + "; ".join(cleanup_errors)
        )


def arm_target_temp_radio(
    controller: Controller,
    args: argparse.Namespace,
    command: str,
    temp_radio: RadioSettings,
    normal_radio: RadioSettings,
) -> None:
    """Resolve a lost TempRadio reply without blindly replaying the command."""
    retries = 0
    while True:
        try:
            reply = controller.remote_command(args.target, command, retry=False)
        except TransmissionError as command_error:
            print(
                "[destination] TempRadio reply was lost; probing the declared "
                "temporary channel"
            )
            shared_controller = bool(
                getattr(args, "source_shares_controller", False)
            )
            found_on_temp = False
            try:
                switch_controller_to_temp_radio(
                    controller, args, command, temp_radio
                )
                if shared_controller:
                    time.sleep(TEMP_RADIO_SWITCH_DELAY_SECONDS)
                # Identity reads are idempotent, but this proof must never
                # enter the operator-continuation retry loop. Both leases are
                # bounded, so exhaust a fixed set of attempts and then check
                # the normal channel instead of waiting through lease expiry.
                identity = retry_transmission_bounded(
                    lambda: controller.remote_command(
                        args.target, "ota self", retry=False
                    ),
                    f"temporary-channel identity proof for {args.target}",
                )
                if re.search(r"\bbase_hash=[0-9A-Fa-f]{16}\b", identity) is None:
                    raise OtaError(
                        "destination replied on TempRadio but did not return a valid "
                        "running EndF identity"
                    )
                found_on_temp = True
            except (OtaError, TransmissionError):
                pass
            finally:
                # Always reassert the saved Binary tuple, even if ending the
                # shared source's local live override fails. The caller owns a
                # conservative source/target cleanup flag before entering this
                # helper, so either failure is retried by outer cleanup.
                try:
                    if shared_controller:
                        # The shared Full Companion entered TempRadio through
                        # its bounded local command. Leave it through that same
                        # path without ever persisting the temporary tuple.
                        shorten_source_temp_window(args)
                finally:
                    controller.set_radio(
                        normal_radio, "restore controller after TempRadio probe"
                    )
            if found_on_temp:
                print(
                    "[destination] resolved lost TempRadio reply from the exact "
                    "target identity; continuing"
                )
                return

            # The 1.5-second scheduled handoff is long past by the time the
            # temporary-channel probe times out. An exact identity reply back
            # on the normal channel therefore proves that the target did not
            # remain on TempRadio, making a bounded replay safe.
            try:
                identity = retry_transmission_bounded(
                    lambda: controller.remote_command(
                        args.target, "ota self", retry=False
                    ),
                    f"normal-channel identity proof for {args.target}",
                )
                if re.search(r"\bbase_hash=[0-9A-Fa-f]{16}\b", identity) is None:
                    raise OtaError(
                        "destination replied on the normal channel but did not "
                        "return a valid running EndF identity"
                    )
            except (OtaError, TransmissionError) as normal_probe_error:
                raise OtaError(
                    "destination TempRadio outcome is ambiguous; the controller "
                    "was restored to its normal channel and the command was not "
                    "replayed"
                ) from normal_probe_error

            if retries >= TRANSMISSION_RETRY_LIMIT:
                raise OtaError(
                    "destination remained on the normal channel after "
                    f"{retries + 1} verified TempRadio delivery attempts"
                ) from command_error
            retries += 1
            delay = transmission_retry_delay(retries)
            print(
                "[destination] exact normal-channel identity proves TempRadio is "
                f"inactive; safe retry {retries}/{TRANSMISSION_RETRY_LIMIT} "
                f"in {format_decimal(delay)}s"
            )
            time.sleep(delay)
            continue
        require_temp_radio_reply(
            args.target, reply, temp_radio_command_minutes(command)
        )
        return


def temp_radio_command_for_minutes(
    args: argparse.Namespace,
    minutes: int,
) -> str:
    freq, bandwidth, sf, cr, _configured_minutes = args.temp_values
    return (
        f"tempradio {format_decimal(freq)},{format_decimal(bandwidth)},"
        f"{sf},{cr},{minutes}"
    )


def arm_relay_temp_radio_once(
    controller: Controller,
    relay_name: str,
    relay_password: str,
    command: str,
    armed_relay_values: list[tuple[str, str]],
    expected_minutes: int,
) -> bool:
    """Send one relative relay lease, owning ambiguity before transmission.

    ``False`` means the command may have arrived but its acknowledgement did
    not. The caller must switch to the declared tuple and reconcile the exact
    relay identity; it must never replay this relative-duration write.
    """
    owned = (relay_name, relay_password)
    if owned not in armed_relay_values:
        # Arm cleanup first: remote_command can raise after firmware accepted
        # the lease but before meshcli returned its private reply.
        armed_relay_values.append(owned)
    try:
        reply = controller.remote_command(
            relay_name,
            command,
            password=relay_password,
            retry=False,
        )
    except TransmissionError as exc:
        print(
            f"[relays] {relay_name} TempRadio acknowledgement was lost ({exc}); "
            "the relative command will not be replayed"
        )
        return False
    require_temp_radio_reply(relay_name, reply, expected_minutes)
    return True


def arm_source_temp_radio_once(
    args: argparse.Namespace,
    command: str,
) -> bool:
    """Send one managed-source relative lease without a blind CLI retry."""
    try:
        reply = source_cli_command(args, command, retry=False)
    except TransmissionError as exc:
        print(
            "[source] TempRadio acknowledgement was lost "
            f"({exc}); the relative command will not be replayed"
        )
        return False
    require_temp_radio_reply(
        "OTA source", reply, temp_radio_command_minutes(command)
    )
    return True


def require_source_on_temp_after_uncertain_arm(
    args: argparse.Namespace,
    temp_radio: RadioSettings,
) -> None:
    """Resolve a lost local source acknowledgement through exact tuple state."""
    status = read_source_temp_radio_status(args)
    if status is None:
        raise OtaError(
            "OTA source TempRadio outcome is ambiguous and this legacy source "
            "does not expose a state query; the relative command was not replayed"
        )
    state, actual = status
    expected = RadioSettings(
        temp_radio.frequency,
        temp_radio.bandwidth,
        temp_radio.spreading_factor,
        temp_radio.coding_rate,
        False,
    )
    if state != "active" or actual is None:
        raise OtaError(
            "OTA source TempRadio acknowledgement was lost and readback did "
            f"not prove an active tuple: {state}"
        )
    require_radio_settings(actual, expected, "OTA source TempRadio readback")
    print(
        "[source] lost TempRadio acknowledgement reconciled by exact active "
        "tuple readback"
    )


def arm_target_install_window(
    controller: Controller,
    args: argparse.Namespace,
    package: MotaInfo,
) -> None:
    command = temp_radio_command_for_minutes(
        args, INSTALL_TARGET_WINDOW_MINUTES
    )
    try:
        reply = controller.remote_command(
            args.target,
            command,
            retry=False,
        )
    except TransmissionError as exc:
        # The existing download lease remains bounded if this one-shot write
        # did not arrive. An exact staged-session read proves the same target is
        # still reachable, which is sufficient to proceed to the separately
        # state-reconciled install request without extending the lease again.
        status = controller.remote_command(
            args.target, "ota status", retry=False
        )
        require_package_session(status, package, ready=True)
        print(
            "[install] three-minute TempRadio acknowledgement was lost "
            f"({exc}); exact staged-session state reconciled it without replay"
        )
        return
    require_temp_radio_reply(
        args.target, reply, INSTALL_TARGET_WINDOW_MINUTES
    )


def confirm_ready_to_install(
    controller: Controller,
    args: argparse.Namespace,
    package: MotaInfo,
) -> str:
    status = controller.remote_command(args.target, "ota status")
    require_package_session(status, package, ready=True)
    return status


def require_system_watchdog_off(
    controller: Controller,
    args: argparse.Namespace,
) -> None:
    reply = controller.remote_command(args.target, "get system.watchdog")
    if re.fullmatch(r"\s*>\s*off\s*", reply, re.IGNORECASE) is None:
        raise OtaError(
            "destination system watchdog must report `> off` immediately "
            f"before installation; got: {reply}"
        )
    print(f"[install] {args.target} system watchdog is off")


def request_install(
    controller: Controller,
    args: argparse.Namespace,
    package: MotaInfo,
) -> bool:
    """Request install without ever blindly replaying an uncertain command."""
    if package.is_bootloader:
        raise OtaError(
            "bootloader installation requires explicit "
            "`ota bootloader install <MID8> <HASH16>`; this runner only stages it"
        )
    cycle_started = time.monotonic()
    retries = 0
    confirm_ready_to_install(controller, args, package)
    while True:
        # If an install reply is lost and the target also stops replying, this
        # short window gets it back onto the normal channel for verification.
        arm_target_install_window(controller, args, package)
        if getattr(args, "require_system_watchdog_off", False):
            require_system_watchdog_off(controller, args)
        try:
            reply = controller.remote_command(args.target, "ota install", retry=False)
        except TransmissionError as exc:
            print(
                "[install] reply was lost; waiting before checking whether the "
                "destination is still staged"
            )
            time.sleep(INSTALL_RECONCILE_WAIT_SECONDS)
            try:
                status = controller.remote_command(
                    args.target, "ota status", retry=False
                )
            except TransmissionError:
                print(
                    "[install] destination stopped replying. The install command "
                    "will not be replayed; post-reboot identity will resolve it."
                )
                return False
            require_package_session(status, package, ready=True)

            elapsed = time.monotonic() - cycle_started
            if (
                retries < TRANSMISSION_RETRY_LIMIT
                and elapsed < TRANSMISSION_RETRY_WINDOW_SECONDS
            ):
                retries += 1
                print(
                    f"[install] destination is still staged; safe retry "
                    f"{retries}/{TRANSMISSION_RETRY_LIMIT}"
                )
                time.sleep(transmission_retry_delay(retries))
                continue
            if not prompt_after_transmission_failure(
                f"'ota install' on {args.target}", exc
            ):
                raise TransmissionStopped(
                    "stopped after an unacknowledged install request"
                ) from exc
            cycle_started = time.monotonic()
            retries = 0
            continue

        if not reply.startswith("OK |"):
            raise OtaError(f"destination refused installation: {reply}")
        return True


def shorten_relay_temp_windows(
    controller: Controller, args: argparse.Namespace,
    relay_values: list[tuple[str, str]] | None = None,
    expected_public_keys: dict[str, str] | None = None,
    *, cleanup_states: dict[str, RelayTempCleanup] | None = None,
) -> bool:
    """Send each relative setter once; ACKs alone never establish normal return.

    Production passes durable per-participant ownership. Standalone callers
    receive only the aggregate acknowledgement result, never a return proof.
    """
    values = args.relay_values if relay_values is None else relay_values
    if cleanup_states is not None:
        for key, _ in values:
            state = cleanup_states.get(key)
            if (state is None or (expected_public_keys is not None
                    and expected_public_keys.get(key) != state.key)):
                raise OtaError("relay cleanup is missing bound durable ownership")
    errors = []
    interrupted = None
    acknowledged = True
    for key, password in values:
        try:
            if cleanup_states is None:
                ack = shorten_remote_temp_window(controller, args, key,
                                                 password=password, label="relay")
            else:
                state = cleanup_states[key]
                state.shorten_once(controller, args)
                ack = state.report["shorten_acknowledged"]
            acknowledged = acknowledged and ack
        except KeyboardInterrupt as exc:
            interrupted = interrupted or exc
            errors.append(f"{key}: interrupted")
        except (OtaError, OSError) as exc:
            errors.append(f"{key}: " + redact_text(str(exc), (password,)))
    if interrupted is not None:
        raise interrupted
    if errors:
        raise OtaError("could not shorten every relay TempRadio lease: " + "; ".join(errors))
    return acknowledged


def shorten_remote_temp_window(
    controller: Controller, args: argparse.Namespace, key: str,
    *, password: str | None = None, label: str = "destination",
) -> bool:
    """Attempt one relative shortening; return whether its ACK was proven.

    Reachability on the temporary tuple cannot prove that a lost setter was
    delivered. The caller retains a separate normal-return obligation either
    way, and must not replay this duration after a missing acknowledgement.
    """
    command = temp_radio_command_for_minutes(args, TEMP_RADIO_RETURN_MINUTES)
    print(
        f"[{label}] scheduling return to the normal channel in "
        f"{TEMP_RADIO_RETURN_MINUTES} minute"
    )
    try:
        options = {"password": password} if password is not None else {}
        reply = controller.remote_command(key, command, retry=False, **options)
    except TransmissionError as exc:
        print(
            f"WARNING: {label} one-minute TempRadio acknowledgement was "
            f"lost ({redact_text(str(exc), (password,) if password else ())}); shortening is unconfirmed and was not replayed. "
            "The original long lease may remain active; exact normal-channel "
            "identity and inactive TempRadio must still be proven.",
            file=sys.stderr,
        )
        return False
    require_temp_radio_reply(key, reply, TEMP_RADIO_RETURN_MINUTES)
    return True


class RemoteTempCleanup:
    """One bound participant's durable return obligation and bounded read proof."""

    def __init__(self, path: Path, args: argparse.Namespace, normal_radio: RadioSettings,
                 key: str, role: str, password: str | None = None):
        if path.exists() or path.is_symlink():
            raise OtaError("existing TempRadio recovery obligation must not be overwritten: " + str(path))
        self.path = path
        self.normal_radio = normal_radio
        self.key, self.role, self.password = key, role, password
        self.sensitive_values = tuple(value for value in (password, getattr(args, "password", None)) if value)
        self.report: dict = {
            "schema": 1,
            "target": key,
            "role": role,
            "normal_source_radio": normal_radio.meshcli_value(),
            "temporary_radio": args.temp_radio,
            "cleanup_required": True,
            "shorten_attempted": False,
            "shorten_acknowledged": False,
            "normal_proof_attempted": False,
            "normal_return_verified": False,
            "proof_records": [],
        }
        self.persist()

    def redact_error(self, exc: BaseException) -> str:
        return redact_text(str(exc), self.sensitive_values)

    def _shorten(self, controller: Controller, args: argparse.Namespace) -> bool:
        raise NotImplementedError

    def persist(self) -> None:
        write_private_recovery_file(
            self.path, json.dumps(self.report, indent=2, sort_keys=True) + "\n"
        )

    def require_binding(self, args: argparse.Namespace) -> None:
        expected = self.report["target"]
        bound = (args.target == expected if self.role == "destination" else
                 any(key == expected for key, _ in args.relay_values))
        if (not re.fullmatch(r"[0-9A-Fa-f]{64}", expected)
                or self.key != expected or not bound):
            raise OtaError("normal-return proof requires the unchanged full participant key")

    def shorten_once(self, controller: Controller, args: argparse.Namespace) -> None:
        if self.report["shorten_attempted"]:
            return
        self.require_binding(args)
        self.report["shorten_attempted"] = True
        self.persist()
        try:
            self.report["shorten_acknowledged"] = (
                self._shorten(controller, args) is True
            )
        except BaseException as exc:
            self.report["shorten_error"] = self.redact_error(exc)
            raise
        finally:
            self.persist()

    def prove_normal(self, controller: Controller, args: argparse.Namespace) -> None:
        if not self.report["cleanup_required"]:
            return
        if self.report["normal_proof_attempted"]:
            raise OtaError(f"{self.role} normal return remains unproven; inspect " + str(self.path))
        self.require_binding(args)
        expected = self.key
        self.report["normal_proof_attempted"] = True
        self.persist()
        deadline = time.monotonic() + TARGET_TEMP_NORMAL_PROOF_SECONDS

        def read(command: str) -> str:
            remaining = deadline - time.monotonic()
            if remaining < 1:
                raise TransmissionError(f"{self.role} normal-return proof deadline expired")
            record = {"command": command, "started_at": time.monotonic(),
                      "operation_timeout": min(30.0, remaining)}
            self.report["proof_records"].append(record)
            self.persist()
            try:
                reply = controller.remote_command(
                    expected, command, retry=False,
                    **({"password": self.password} if self.password is not None else {}),
                    reply_timeout=min(20, int(remaining)),
                    operation_timeout=record["operation_timeout"],
                )
                record["reply"] = redact_text(reply, self.sensitive_values)
                return reply
            except BaseException as exc:
                record["error"] = self.redact_error(exc)
                raise
            finally:
                self.persist()

        def proof() -> None:
            remaining = deadline - time.monotonic()
            if remaining < 1:
                raise TransmissionError(f"{self.role} normal-return proof deadline expired")
            if getattr(args, "source_shares_controller", False):
                # Binary GET_RADIO reports saved preferences on a Full
                # Companion, even while its live TempRadio override is active.
                record = {"command": "shared source tempradio", "started_at": time.monotonic()}
                self.report["proof_records"].append(record)
                self.persist()
                try:
                    source_status = read_source_temp_radio_status(args, deadline=deadline)
                    record["state"] = source_status[0] if source_status is not None else "unsupported"
                except BaseException as exc:
                    record["error"] = self.redact_error(exc)
                    raise
                finally:
                    self.persist()
                if source_status is None:
                    raise OtaError("shared controller live TempRadio state is unavailable")
                if source_status[0] != "inactive":
                    raise TransmissionError("shared controller live TempRadio remains active; saved normal settings are insufficient")
                remaining = deadline - time.monotonic()
                if remaining < 1:
                    raise TransmissionError("shared controller normal-return proof deadline expired")
            require_radio_settings(
                controller.get_radio(timeout=min(30.0, remaining)),
                self.normal_radio, f"{self.role} cleanup normal controller",
            )
            public = parse_cli_public_key(read("get public.key"), f"{self.role} cleanup")
            if public.lower() != expected.lower():
                raise OtaError(f"{self.role} normal-return full public key changed")
            status = read("get tempradio").strip()
            status = status[1:].strip() if status.startswith(">") else status
            if status == "off":
                return
            parts = status.split(",")
            try:
                active = (len(parts) == 5
                          and all(math.isfinite(float(x)) for x in parts)
                          and 150 <= float(parts[0]) <= 2500
                          and float(parts[1]) > 0
                          and 5 <= int(parts[2]) <= 12
                          and 5 <= int(parts[3]) <= 8
                          and 1 <= int(parts[4]) <= 65535)
            except ValueError:
                active = False
            if not active:
                raise OtaError(f"{self.role} returned malformed TempRadio state during cleanup")
            raise TransmissionError(f"{self.role} still reports active TempRadio; normal return is unproven")

        try:
            # A confirmed one-minute lease can remain active during the first
            # checks. Poll only replay-safe reads within one absolute bound.
            retry_transmission_before_deadline(
                proof, f"{self.role} normal-return proof", deadline,
                retry_limit=12, deadline_label=f"90-second {self.role} cleanup window",
            )
        except BaseException as exc:
            self.report["normal_proof_error"] = self.redact_error(exc)
            raise
        else:
            self.report.update(cleanup_required=False, normal_return_verified=True)
            print(f"[{self.role}] exact full identity and inactive TempRadio verified on the normal channel")
        finally:
            self.persist()


class TargetTempCleanup(RemoteTempCleanup):
    def __init__(self, work_dir: Path, args: argparse.Namespace, normal_radio: RadioSettings,
                 password: str | None = None):
        super().__init__(work_dir / TARGET_TEMP_RECOVERY_FILE, args, normal_radio,
                         args.target, "destination", password)

    def _shorten(self, controller: Controller, args: argparse.Namespace) -> bool:
        return shorten_target_temp_window(controller, args, password=self.password)


class RelayTempCleanup(RemoteTempCleanup):
    def __init__(self, work_dir: Path, args: argparse.Namespace, normal_radio: RadioSettings,
                 key: str, password: str, expected_key: str):
        if (not re.fullmatch(r"[0-9A-Fa-f]{64}", key)
                or key != expected_key or not any(k == key for k, _ in args.relay_values)):
            raise OtaError("relay cleanup requires its unchanged bound full public key")
        super().__init__(work_dir / f"{RELAY_TEMP_RECOVERY_PREFIX}{key}.json", args,
                         normal_radio, key, "relay", password)

    def _shorten(self, controller: Controller, args: argparse.Namespace) -> bool:
        return shorten_remote_temp_window(controller, args, self.key,
                                          password=self.password, label="relay")


def shorten_target_temp_window(controller: Controller, args: argparse.Namespace,
                              *, password: str | None = None) -> bool:
    return shorten_remote_temp_window(controller, args, args.target, password=password)


def prove_owned_temp_cleanups(controller: Controller, args: argparse.Namespace,
                             target: TargetTempCleanup | None,
                             relays: dict[str, RelayTempCleanup]) -> None:
    """Attempt each independent normal-return proof even if another fails."""
    errors = []
    interrupted = None
    for state in ([target] if target is not None else []) + list(relays.values()):
        try:
            state.prove_normal(controller, args)
        except KeyboardInterrupt as exc:
            interrupted = interrupted or exc
            errors.append(f"{state.role}: interrupted; recovery {state.path}")
        except (OtaError, OSError) as exc:
            errors.append(f"{state.role}: {state.redact_error(exc)}; recovery {state.path}")
    if interrupted is not None:
        raise interrupted
    if errors:
        raise OtaError("normal return remains unproven: " + "; ".join(errors))


def shorten_source_temp_window(
    args: argparse.Namespace,
    *,
    check: bool = True,
) -> bool:
    if args.source_already_temp:
        return True
    shares_controller = getattr(args, "source_shares_controller", False)
    label = "shared Full Companion" if shares_controller else "managed OTA source"
    print(f"[source] ending {label} TempRadio before restore")

    # Current full-parser sources can cancel the lease immediately. For a
    # separate legacy source, a rejected `normalradio` falls back to its
    # bounded one-minute lease below. A shared source cannot use that fallback:
    # its normal tuple must be proven before the Binary controller is restored.
    output = source_cli_command(
        args,
        "normalradio",
        check=check if shares_controller else False,
    )
    if output:
        deadline = time.monotonic() + SHARED_SOURCE_NORMAL_TIMEOUT_SECONDS
        while True:
            status = source_cli_command(
                args,
                "tempradio",
                check=check if shares_controller else False,
            )
            lowered = status.strip().lower()
            if lowered.startswith("tempradio inactive"):
                print(f"[source] {label} TempRadio is inactive")
                return True
            if not lowered.startswith(("tempradio active:", "tempradio pending:")):
                if not shares_controller:
                    break
                error = OtaError(
                    "shared Full Companion returned an unexpected TempRadio "
                    f"status after normalradio: {status or 'no output'}"
                )
                if check:
                    raise error
                print(f"[warn] {error}", file=sys.stderr)
                return False
            remaining = deadline - time.monotonic()
            if remaining <= 0:
                error = OtaError(
                    f"{label} did not leave TempRadio within "
                    f"{SHARED_SOURCE_NORMAL_TIMEOUT_SECONDS} seconds"
                )
                if check:
                    raise error
                print(f"[warn] {error}", file=sys.stderr)
                return False
            time.sleep(min(SHARED_SOURCE_NORMAL_POLL_SECONDS, remaining))
    elif shares_controller:
        print(
            "[warn] could not end the shared source TempRadio window; "
            "end it with `normalradio` before restoring the controller",
            file=sys.stderr,
        )
        return False

    # Compatibility for older separate source CLIs without `normalradio` or a
    # TempRadio status query. Re-arm the same tuple for one minute and wait out
    # the complete bounded lease before reporting that RXPS may be restored.
    command = temp_radio_command_for_minutes(args, TEMP_RADIO_RETURN_MINUTES)
    print(
        f"[source] scheduling return to the normal channel in "
        f"{TEMP_RADIO_RETURN_MINUTES} minute"
    )
    output = source_cli_command(
        args, command, check=check, retry=False
    )
    if not output and not check:
        print(
            "[warn] could not shorten the OTA source TempRadio window; "
            "it will return when its original bounded window ends",
            file=sys.stderr,
        )
        return False
    time.sleep(
        TEMP_RADIO_RETURN_MINUTES * 60 + TEMP_RADIO_RETURN_MARGIN_SECONDS
    )
    print("[source] managed OTA source bounded TempRadio lease expired")
    return True


def switch_controller_to_temp_radio(
    controller: Controller,
    args: argparse.Namespace,
    temp_command: str,
    temp_radio: RadioSettings,
) -> None:
    """Enter TempRadio without overwriting a shared Companion's saved tuple."""
    if getattr(args, "source_shares_controller", False):
        # This local command changes only the bounded live radio tuple. A Binary
        # `set radio` would persist the temporary tuple, leaving `normalradio`
        # with no saved normal tuple to restore.
        if not arm_source_temp_radio_once(args, temp_command):
            require_source_on_temp_after_uncertain_arm(args, temp_radio)
        return
    controller.set_radio(temp_radio, "switch controller to TempRadio")


def verify_installed(
    controller: Controller,
    args: argparse.Namespace,
    package: MotaInfo,
    expected_body_hash: bytes | None,
    previous_body_hash: bytes | None = None,
    identity_reply: str | None = None,
) -> None:
    if identity_reply is None:
        identity_reply = controller.remote_command(args.target, "ota self")
    hash_match = re.search(r"\bbase_hash=([0-9A-Fa-f]{16})\b", identity_reply)
    if not hash_match:
        raise OtaError("post-reboot `ota self` did not report a running body hash")
    installed_hash = bytes.fromhex(hash_match.group(1))
    if expected_body_hash is not None and installed_hash != expected_body_hash:
        raise OtaError(
            "destination rebooted, but its running firmware hash is not the expected new image"
        )
    if expected_body_hash is None:
        if previous_body_hash is None:
            raise OtaError(
                "the package does not expose its new body hash, so installation "
                "cannot be distinguished from the old firmware"
            )
        if installed_hash == previous_body_hash:
            raise OtaError(
                "destination still reports its pre-install firmware hash"
            )

    installed_version = None
    try:
        stats_reply = retry_transmission_bounded(
            lambda: controller.remote_command(
                args.target, "ota stats", retry=False
            ),
            f"optional post-reboot `ota stats` probe on {args.target}",
        )
        version_match = re.search(
            r"\bfw (v\d+\.\d+\.\d+(?:\.\d+)?)\b", stats_reply
        )
        if version_match:
            installed_version = parse_version(version_match.group(1))
    except OtaError as exc:
        print(f"[warn] post-reboot `ota stats` version query failed: {exc}")
    if installed_version is not None:
        if installed_version != package.fw_version:
            raise OtaError(
                f"destination `ota stats` reports "
                f"{format_version(installed_version)} after reboot; "
                f"expected {package.version}"
            )
    else:
        version_reply = controller.remote_command(args.target, "ver")
        runtime_version = extract_reply_version(version_reply)
        if runtime_version is None:
            raise OtaError(
                f"post-reboot `ver` returned no firmware version: {version_reply}"
            )
        if expected_body_hash is None and runtime_version != package.fw_version:
            raise OtaError(
                f"destination `ver` reports {format_version(runtime_version)} "
                f"after reboot; expected {package.version}"
            )
        if expected_body_hash is not None and runtime_version != package.fw_version:
            print(
                f"[verified] `ota stats` did not expose an EndF version; runtime "
                f"label {format_version(runtime_version)} differs from package "
                f"{package.version}, but the exact expected body hash matches"
            )
    print(
        f"[verified] {args.target}: {package.version} "
        f"body={installed_hash.hex().upper()}"
    )


def wait_for_post_install_identity(
    controller: Controller,
    args: argparse.Namespace,
    expected_body_hash: bytes | None,
    previous_body_hash: bytes | None,
    wait_seconds: int,
) -> str:
    """Probe the exact running identity instead of sleeping through reboot."""
    if wait_seconds <= 0:
        raise OtaError("post-install ready-probe window must be positive")
    if expected_body_hash is None and previous_body_hash is None:
        raise OtaError(
            "post-install readiness needs an expected or previous body hash"
        )

    started = time.monotonic()
    probe_at = min(POST_INSTALL_READY_PROBE_INTERVAL_SECONDS, wait_seconds)
    last_failure = "no identity reply"
    while True:
        delay = started + probe_at - time.monotonic()
        if delay > 0:
            time.sleep(delay)
        print(
            f"[reboot] probing `ota self` at {probe_at}s "
            f"(window {wait_seconds}s)"
        )
        try:
            reply = controller.remote_command(
                args.target,
                "ota self",
                retry=False,
                reply_timeout=min(
                    POST_INSTALL_READY_PROBE_INTERVAL_SECONDS,
                    getattr(
                        controller,
                        "reply_timeout",
                        POST_INSTALL_READY_PROBE_INTERVAL_SECONDS,
                    ),
                ),
            )
        except TransmissionError as exc:
            last_failure = str(exc)
        else:
            match = re.search(r"\bbase_hash=([0-9A-Fa-f]{16})\b", reply)
            if match is None:
                raise OtaError(
                    "post-reboot `ota self` replied without a running body "
                    f"hash: {reply}"
                )
            running_hash = bytes.fromhex(match.group(1))
            if expected_body_hash is not None:
                if running_hash == expected_body_hash:
                    print(
                        f"[reboot] expected body "
                        f"{running_hash.hex().upper()} is ready"
                    )
                    return reply
                if (
                    previous_body_hash is not None
                    and running_hash == previous_body_hash
                ):
                    last_failure = (
                        "destination still reports its pre-install body "
                        f"{running_hash.hex().upper()}"
                    )
                else:
                    raise OtaError(
                        "post-reboot `ota self` reports an unexpected running "
                        f"body {running_hash.hex().upper()}"
                    )
            elif running_hash != previous_body_hash:
                print(
                    f"[reboot] new body {running_hash.hex().upper()} is ready"
                )
                return reply
            else:
                last_failure = (
                    "destination still reports its pre-install body "
                    f"{running_hash.hex().upper()}"
                )

        if probe_at >= wait_seconds:
            raise OtaError(
                f"destination did not report its installed identity during "
                f"the {wait_seconds}s ready-probe window; last result: "
                f"{last_failure}"
            )
        probe_at = min(
            probe_at + POST_INSTALL_READY_PROBE_INTERVAL_SECONDS,
            wait_seconds,
        )


def build_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(
        description="Verify, transfer, and install a MeshCore LoRa OTA package.",
        formatter_class=argparse.ArgumentDefaultsHelpFormatter,
        epilog=(
            "For one raw TCP command without meshcli or a package: "
            "lora_ota.sh --tcp-cli HOST[:PORT] [--timeout SECONDS] \"ota status\" "
            "(text console defaults to port 5002)."
        ),
    )
    parser.add_argument("package", type=Path, metavar="PACKAGE", help=".mota or .zip")
    parser.add_argument("target", metavar="TARGET_NODE", help="destination contact name, full public key, or unique key prefix")
    controller = parser.add_mutually_exclusive_group()
    controller.add_argument("--controller-serial", metavar="PORT")
    controller.add_argument("--controller-tcp", metavar="HOST[:PORT]")
    controller.add_argument("--controller-ble", metavar="ADDRESS_OR_NAME")
    source = parser.add_mutually_exclusive_group()
    source.add_argument("--source-serial", metavar="PORT")
    source.add_argument("--source-tcp", metavar="HOST[:PORT]")
    source_cli = parser.add_mutually_exclusive_group()
    source_cli.add_argument(
        "--source-cli-serial", metavar="PORT",
        help="local text-CLI port for a TCP seeder source",
    )
    source_cli.add_argument(
        "--source-cli-tcp", metavar="HOST[:PORT]",
        help="companion_radio_full TCP terminal for a seeder source (default port 5002)",
    )
    parser.add_argument("--controller-baud", type=int, default=115200)
    parser.add_argument("--source-baud", type=int, default=115200)
    parser.add_argument(
        "--password",
        help="destination admin password (prefer the MESHCORE_ADMIN_PASSWORD environment variable)",
    )
    parser.add_argument(
        "--relay", action="append", default=[], metavar="NAME_OR_KEY[=PASSWORD]",
        help="optional relay name/key/unique key prefix, farthest-to-nearest; repeat as needed",
    )
    parser.add_argument(
        "--ota-hops", type=int, metavar="MINIMUM",
        help=("minimum OTA reach for undeclared additional hops (0..8); otherwise "
              "infer from --relay count; only raise lower limits and restore afterward"),
    )
    parser.add_argument(
        "--legacy-relay-dedup-workaround", action="store_true",
        help=("on exact 0/0 manifest timeout, try up to two 192-frame direct cache turnovers; "
              "requires one directly reachable relay and --source-shares-controller; "
              "adds airtime, never reboots, does not fix legacy block retries"),
    )
    parser.add_argument(
        "--legacy-relay-reboot-recovery", action="store_true",
        help=("on exact 0/0 manifest timeout, offer one relay reboot and "
              "normal/temporary path requalification before retrying the same MID; "
              "requires one 0- or 1-hop relay and --source-shares-controller"),
    )
    parser.add_argument(
        "--source-contact",
        metavar="NAME_OR_KEY",
        help=(
            "controller contact name/key/unique key prefix for a separate OTA source, used for the "
            "three-minute on-air proof; defaults to the connected source's full public key, "
            "with a separately approved contact-card import if missing "
            "(no remote-admin password is required)"
        ),
    )
    parser.add_argument(
        "--relay-txdelay",
        type=float,
        default=DEFAULT_RELAY_TX_DELAY,
        help=(
            "temporary flood txdelay for managed relays; rxdelay is also "
            "temporarily set to 0 and both original values are restored"
        ),
    )
    parser.add_argument(
        "--temp-radio", default=DEFAULT_LAB_TEMP_RADIO,
        help="frequency,bw,sf,cr,window-minutes (minimum 20m; default 120m)",
    )
    parser.add_argument(
        "--temp-radio-minutes", type=int, metavar="MINUTES",
        help="change only the TempRadio window (minimum 20m); keeps frequency,bw,sf,cr",
    )
    parser.add_argument(
        "--base", type=Path,
        help=(
            "exact running .bin/.hex/.zip/full.mota (required to build an "
            "internal-flash nRF52 delta; optional for external SD/QSPI nRF52)"
        ),
    )
    parser.add_argument("--zip-member", help="select one exact path inside PACKAGE ZIP")
    parser.add_argument("--sign-key", type=Path, help="Ed25519 private key for a newly built mOTA")
    parser.add_argument("--public-key", type=Path, help="require this signer when verifying")
    parser.add_argument(
        "--settings-spill", type=int, choices=range(0, 32769, 4096), default=0,
        help="free bytes reported as spill= by the target's live ota ram command",
    )
    parser.add_argument(
        "--preapp-spill", type=int, choices=sorted(GP37_SPILLS), default=0,
        help="GP24/GP37 only, use live preapp plus lowram bytes with --settings-spill",
    )
    parser.add_argument(
        "--upkr", action="store_true",
        help="compress nRF52 in-place deltas during packaging (requires codec 3 and nRF52 upkr)",
    )
    parser.add_argument(
        "--inplace-memory",
        help=(
            "explicit nRF52 OTAFIX workspace override; default: motatool "
            "authenticated-layout sizing, or its conservative legacy fallback"
        ),
    )
    parser.add_argument(
        "--platform", choices=("esp32", "nrf52"),
        help="destination platform for --prepare-only (detected during a live run)",
    )
    parser.add_argument("--work-dir", type=Path)
    parser.add_argument(
        "--source-rxps-recovery-file",
        type=Path,
        help=argparse.SUPPRESS,
    )
    parser.add_argument("--meshcli", default="meshcli")
    parser.add_argument(
        "--cargo", help="Cargo executable for motatool repair (default: find a compatible installed toolchain)",
    )
    parser.add_argument(
        "--rustc", help="Rust compiler for motatool repair (default: pair with selected Cargo)",
    )
    parser.add_argument(
        "--motatool", default="motatool",
        help=(
            "host packaging tool; missing/incompatible bootloader support offers "
            "a separately confirmed private install (--yes does not approve it)"
        ),
    )
    parser.add_argument(
        "--package-build-timeout",
        type=int,
        default=DEFAULT_PACKAGE_BUILD_TIMEOUT_SECONDS,
        help=(
            "maximum seconds for a locally generated mOTA; low-power hosts "
            "can take many minutes to build an in-place delta"
        ),
    )
    parser.add_argument(
        "--debug",
        action="store_true",
        help=(
            "show redacted motatool/meshcli commands, subprocess status, "
            "stdout, stderr, and timeouts"
        ),
    )
    parser.add_argument("--reply-timeout", type=int, default=20)
    parser.add_argument("--discovery-timeout", type=int, default=180)
    parser.add_argument("--discovery-interval", type=int, default=8)
    parser.add_argument("--poll-seconds", type=int, default=30)
    parser.add_argument("--transfer-timeout-minutes", type=int, default=110)
    parser.add_argument(
        "--seeder-prepare-wait", type=int, default=DEFAULT_SEEDER_PREPARE_WAIT_SECONDS,
        help="maximum seconds for motatool host compression before opening the device link",
    )
    parser.add_argument(
        "--seeder-start-wait", type=int, default=5,
        help="seconds to wait for the device COUNT acknowledgement after host compression",
    )
    parser.add_argument(
        "--reboot-wait",
        type=int,
        default=DEFAULT_POST_INSTALL_READY_WAIT_SECONDS,
        help=(
            "post-install identity-probe window in seconds; `ota self` is "
            "scheduled every 10 seconds"
        ),
    )
    parser.add_argument(
        "--source-already-temp", action="store_true",
        help="do not configure a TCP source; assert it is already on --temp-radio",
    )
    parser.add_argument(
        "--source-shares-controller",
        action="store_true",
        help=(
            "TCP source is the controller's own Full Companion; verify its "
            "port-5000 identity and use its local CLI for the bounded live "
            "TempRadio override without persisting that tuple through Binary"
        ),
    )
    parser.add_argument(
        "--leave-controller-radio", action="store_true",
        help="leave the controller on --temp-radio instead of restoring it",
    )
    parser.add_argument("--no-install", action="store_true", help="download and verify, but do not install (required for bootloader mOTA)")
    parser.add_argument(
        "--replace-active-download", action="store_true",
        help="discard a different update already staged on the destination",
    )
    parser.add_argument(
        "--clear-completed-manifest",
        metavar="ID",
        help=(
            "clear this exact previous ready-to-install manifest only after "
            "--clear-completed-on-body-hash proves it is already running"
        ),
    )
    parser.add_argument(
        "--clear-completed-on-body-hash",
        metavar="HASH",
        help="16-hex running EndF body hash required by --clear-completed-manifest",
    )
    parser.add_argument(
        "--expected-installed-body-hash",
        metavar="HASH",
        help=(
            "require this exact 16-hex EndF body hash after installation; "
            "used when a delta does not expose its reconstructed target hash"
        ),
    )
    parser.add_argument("--yes", action="store_true", help="skip the OTA destructive-action confirmation (not contact import or host-tool installation)")
    parser.add_argument(
        "--require-system-watchdog-off",
        action="store_true",
        help=(
            "refuse each ota install attempt unless the destination immediately "
            "reports that its system watchdog is off"
        ),
    )
    parser.add_argument(
        "--prepare-only", action="store_true",
        help="only select/build/verify the mOTA; requires offline target metadata",
    )
    parser.add_argument("--target-id", help="8-hex target ID for --prepare-only")
    parser.add_argument("--target-base-hash", help="16-hex EndF body hash for --prepare-only")
    parser.add_argument("--nrf-sd", action="store_true", help="offline target uses nRF52 SD staging")
    parser.add_argument(
        "--nrf-qspi", action="store_true",
        help="offline target uses nRF52 external QSPI staging",
    )
    parser.add_argument("--target-hw", help="hardware identity for --prepare-only")
    parser.add_argument(
        "--allow-non-upgrade", action="store_true",
        help="permit reinstalling the same version or installing an older one",
    )
    return parser


def serial_paths_match(first: str, second: str) -> bool:
    """Recognize two names for one serial endpoint, including /dev symlinks."""
    try:
        if os.path.samefile(first, second):
            return True
    except OSError:
        # One or both paths may not exist yet (common in dry-run tests and after
        # a USB reset), but resolving existing symlink components still catches
        # stable by-id aliases of the same eventual device.
        pass
    return Path(first).resolve(strict=False) == Path(second).resolve(strict=False)


def validate_args(args: argparse.Namespace, parser: argparse.ArgumentParser) -> None:
    try:
        set_temp_radio_minutes(args)
        args.temp_values = parse_temp_radio(args.temp_radio)
    except argparse.ArgumentTypeError as exc:
        parser.error(f"--temp-radio: {exc}")
    if not math.isfinite(args.relay_txdelay) or not 0.0 <= args.relay_txdelay <= 2.0:
        parser.error("--relay-txdelay must be between 0 and 2")
    if len(args.relay) > OTA_MAX_HOPS:
        parser.error(f"at most {OTA_MAX_HOPS} --relay nodes are supported")
    if args.ota_hops is not None and not len(args.relay) <= args.ota_hops <= OTA_MAX_HOPS:
        parser.error("--ota-hops must be 0..8 and at least the declared --relay count")
    if args.legacy_relay_dedup_workaround and (
        len(args.relay) != 1 or not args.source_shares_controller
        or args.ota_hops not in (None, 1)
    ):
        parser.error("--legacy-relay-dedup-workaround requires one --relay, "
                     "--source-shares-controller, and no additional OTA hops")
    if args.legacy_relay_reboot_recovery and (
        len(args.relay) != 1 or not args.source_shares_controller
        or args.source_already_temp
    ):
        parser.error("--legacy-relay-reboot-recovery requires one --relay, "
                     "--source-shares-controller, and a managed source TempRadio")
    clear_manifest = args.clear_completed_manifest
    clear_body_hash = args.clear_completed_on_body_hash
    if bool(clear_manifest) != bool(clear_body_hash):
        parser.error(
            "--clear-completed-manifest and --clear-completed-on-body-hash "
            "must be supplied together"
        )
    if clear_manifest:
        if not re.fullmatch(r"[0-9A-Fa-f]{8}", clear_manifest):
            parser.error("--clear-completed-manifest must be 8 hexadecimal characters")
        if not re.fullmatch(r"[0-9A-Fa-f]{16}", clear_body_hash):
            parser.error(
                "--clear-completed-on-body-hash must be 16 hexadecimal characters"
            )
        args.clear_completed_manifest = clear_manifest.upper()
        args.clear_completed_on_body_hash = clear_body_hash.upper()
        if args.prepare_only:
            parser.error("completed-manifest cleanup is only valid during a live run")
    expected_installed_hash = args.expected_installed_body_hash
    if expected_installed_hash:
        if not re.fullmatch(r"[0-9A-Fa-f]{16}", expected_installed_hash):
            parser.error(
                "--expected-installed-body-hash must be 16 hexadecimal characters"
            )
        args.expected_installed_body_hash = expected_installed_hash.upper()
        if args.prepare_only:
            parser.error(
                "--expected-installed-body-hash is only valid during a live install"
            )
        if args.no_install:
            parser.error(
                "--expected-installed-body-hash cannot be used with --no-install"
            )
    if args.prepare_only:
        if not args.platform or not args.target_id:
            parser.error("--prepare-only requires --platform and --target-id")
        if (
            args.platform == "nrf52"
            and not (args.nrf_sd or args.nrf_qspi)
            and not args.target_base_hash
        ):
            parser.error("offline internal-flash nRF52 preparation requires --target-base-hash")
        if args.nrf_sd and args.nrf_qspi:
            parser.error("--nrf-sd and --nrf-qspi are mutually exclusive")
        if (args.nrf_sd or args.nrf_qspi) and args.platform != "nrf52":
            parser.error("--nrf-sd/--nrf-qspi require --platform nrf52")
        if args.source_contact is not None:
            parser.error("--source-contact is only valid during a live run")
    else:
        if any((args.platform, args.target_id, args.target_base_hash,
                args.target_hw, args.nrf_sd, args.nrf_qspi)):
            parser.error(
                "--platform, --target-id, --target-base-hash, --target-hw, and "
                "--nrf-sd/--nrf-qspi are only valid with --prepare-only"
            )
        if not any((args.controller_serial, args.controller_tcp, args.controller_ble)):
            parser.error("a controller connection is required")
        if not any((args.source_serial, args.source_tcp)):
            parser.error("a source seeder connection is required")
        if args.source_serial and (args.source_cli_serial or args.source_cli_tcp):
            parser.error("--source-cli-serial/--source-cli-tcp are only used with --source-tcp")
        if args.source_tcp and not (
            args.source_cli_serial or args.source_cli_tcp or args.source_already_temp
        ):
            parser.error(
                "--source-tcp also needs --source-cli-serial, --source-cli-tcp, or --source-already-temp"
            )
        if args.source_already_temp and not args.source_tcp:
            parser.error("--source-already-temp requires --source-tcp")
        if args.source_already_temp and (
            args.source_cli_serial or args.source_cli_tcp
        ):
            parser.error(
                "--source-already-temp cannot be combined with a managed source CLI"
            )
        if args.source_shares_controller and not (
            args.source_tcp and args.source_cli_tcp
        ):
            parser.error(
                "--source-shares-controller requires --source-tcp and --source-cli-tcp"
            )
        if args.source_shares_controller and args.source_already_temp:
            parser.error(
                "--source-shares-controller and --source-already-temp are mutually exclusive"
            )
        if args.source_shares_controller and args.leave_controller_radio:
            parser.error(
                "--leave-controller-radio cannot be combined with a shared "
                "managed source because source RXPS must be restored only "
                "after its normal radio is verified"
            )
        if args.source_shares_controller and args.source_contact is not None:
            parser.error(
                "--source-contact is not used when the source shares the controller"
            )
        if args.source_already_temp and args.source_contact is not None:
            parser.error(
                "--source-contact cannot qualify an unmanaged --source-already-temp source"
            )
        if args.controller_serial and args.source_serial:
            if serial_paths_match(args.controller_serial, args.source_serial):
                parser.error("controller and source must be separate nodes/serial ports")
        if args.controller_serial and args.source_cli_serial:
            if serial_paths_match(args.controller_serial, args.source_cli_serial):
                parser.error("controller and source CLI must use separate serial ports")
    unsafe_text = {
        "TARGET_NODE": args.target,
        "--password": args.password,
        "--target-hw": args.target_hw,
        "--source-contact": args.source_contact,
        **{f"--relay #{index}": value for index, value in enumerate(args.relay, 1)},
    }
    for label, value in unsafe_text.items():
        if value is not None and any(char in value for char in "\r\n\0"):
            parser.error(f"{label} contains an unsupported control character")
    for name in (
        "reply_timeout", "discovery_timeout", "discovery_interval", "poll_seconds",
        "transfer_timeout_minutes", "seeder_prepare_wait", "seeder_start_wait",
        "reboot_wait", "package_build_timeout",
    ):
        if getattr(args, name) <= 0:
            parser.error(f"--{name.replace('_', '-')} must be positive")
    if not args.prepare_only:
        warn_short_temp_radio_window(args, include_install=not args.no_install)


def require_command(command: str, label: str) -> None:
    if shutil.which(command) is None:
        raise OtaError(
            f"{label} was not found: {command!r}. Install it or pass its path explicitly."
        )


def require_meshcli_version(command: str) -> tuple[int, int, int]:
    require_command(command, "meshcli")
    result = run_checked(
        [command, "-v"], label="read meshcli version", timeout=30
    )
    match = re.search(
        r"\bv(\d+)\.(\d+)\.(\d+)\b", result.stdout + result.stderr
    )
    if match is None:
        raise OtaError("could not determine meshcli version")
    version = tuple(int(part) for part in match.groups())
    if version < MIN_MESHCLI_VERSION:
        need = ".".join(str(part) for part in MIN_MESHCLI_VERSION)
        got = ".".join(str(part) for part in version)
        raise OtaError(f"meshcli {got} is too old; install {need} or newer")
    print(f"[host] meshcli {'.'.join(str(part) for part in version)}")
    return version


def require_package_action(args: argparse.Namespace, bootloader: bool) -> None:
    if not bootloader:
        return
    if not getattr(args, "no_install", False):
        raise OtaError(
            "detected a bootloader mOTA, not an application update; use --no-install "
            "to stage it. Installation remains the device's explicit "
            "`ota bootloader install <MID8> <HASH16>` workflow"
        )
    if getattr(args, "prepare_only", False):
        raise OtaError(
            "bootloader staging requires live destination capability checks; "
            "--prepare-only is application-only"
        )
    if getattr(args, "base", None) or getattr(args, "allow_non_upgrade", False):
        raise OtaError(
            "--base and --allow-non-upgrade are application-only; "
            "bootloader continuity and upgrade policy cannot be overridden"
        )


def inspect_package_kind(source: Path, requested_member: str | None) -> str:
    """Choose the update family before opening radios; never rank app vs BL versions."""
    if source.suffix.lower() == ".mota":
        info = parse_mota(
            read_bounded_file(source, MAX_ARCHIVE_MEMBER_SIZE, "mOTA file"), source
        )
        return "bootloader" if info.is_bootloader else "application"
    kinds: set[str] = set()
    found = False
    try:
        with zipfile.ZipFile(source) as archive:
            for member in archive.infolist():
                if member.is_dir() or (
                    requested_member and member.filename != requested_member
                ):
                    continue
                if requested_member and found:
                    raise OtaError(f"ZIP member name is duplicated: {requested_member}")
                found = True
                suffix = Path(member.filename).suffix.lower()
                if suffix == ".mota":
                    # Classification is deliberately cheap and conservative. Full
                    # validation (including signatures for BL) follows selection.
                    # A malformed boot declaration must never fall back to an app.
                    with archive.open(member) as stream:
                        header = stream.read(10)
                    is_boot = len(header) == 10 and header[:4] == MOTA_MAGIC and (
                        header[8] == MOTA_BOOT_FORMAT_VERSION
                        or header[9] & MOTA_FLAG_BOOTLOADER
                    )
                    kinds.add("bootloader" if is_boot else "application")
                elif suffix in (".bin", ".hex"):
                    kinds.add("application")
    except (OSError, RuntimeError, zipfile.BadZipFile) as exc:
        raise OtaError(f"cannot inspect ZIP archive {source}: {exc}") from exc
    if requested_member and not found:
        raise OtaError(f"requested ZIP member not found: {requested_member}")
    if len(kinds) > 1:
        raise OtaError(
            "ZIP contains both application and bootloader inputs; choose the intended "
            "update with --zip-member (their versions and target IDs are unrelated)"
        )
    return next(iter(kinds), "application")


def report_staged_update(
    controller: Controller, args: argparse.Namespace, package: MotaInfo,
) -> None:
    if not package.is_bootloader:
        print(f"{args.target} is ready to install; leaving the verified update staged.")
        return
    reply = controller.remote_command(args.target, "ota bootloader status")
    match = re.search(
        r"\btarget=([0-9A-Fa-f]{8}) .*\| staged:ready "
        r"mid=([0-9A-Fa-f]{8}) hash=([0-9A-Fa-f]{16})$", reply.strip(),
    )
    if match is None or (
        int(match[1], 16) != package.target_id
        or match[2].upper() != package.manifest_id
        or match[3].lower() != package.image_hash[:8].hex()
    ):
        raise OtaError(f"destination did not confirm the exact staged bootloader MID/hash: {reply}")
    print(f"[staged] bootloader {package.version} on {args.target}; NOT installed")
    print("[manual] Review `ota bootloader status` on the destination, then explicitly send:")
    print(f"  ota bootloader install {package.manifest_id} {package.image_hash[:8].hex().upper()}")
    print("[manual] Do not use `ota install`. The device still enforces signer trust, continuity and upgrade-only checks.")


def host_repair_cache() -> Path:
    if os.name == "nt":
        cache = Path(os.environ.get("LOCALAPPDATA") or Path.home() / "AppData" / "Local")
    elif sys.platform == "darwin":
        cache = Path.home() / "Library" / "Caches"
    else:
        cache = Path(os.environ.get("XDG_CACHE_HOME") or Path.home() / ".cache")
    if not cache.is_absolute():
        raise OtaError("host tool repair needs an absolute user cache directory")
    return cache / "meshcore-lora-ota"


def motatool_repair_root() -> Path:
    return host_repair_cache() / "motatool" / MOTATOOL_REPAIR_REVISION


def cryptography_repair_root() -> Path:
    # Do not mix wheels between virtual environments, architectures or ABIs.
    identity = "|".join((
        sys.executable, sys.version, sysconfig.get_platform(),
        str(sysconfig.get_config_var("SOABI")),
    ))
    tag = hashlib.sha256(identity.encode("utf-8")).hexdigest()[:16]
    return host_repair_cache() / "python" / tag / CRYPTOGRAPHY_REPAIR_REQUIREMENT


def cryptography_repair_command(root: Path) -> list[str]:
    return [
        sys.executable, "-m", "pip", "--isolated", "--disable-pip-version-check",
        "install", "--no-input", "--only-binary=:all:", "--no-cache-dir",
        "--index-url", "https://pypi.org/simple", "--upgrade",
        "--target", str(root), CRYPTOGRAPHY_REPAIR_REQUIREMENT,
    ]


def activate_cached_cryptography(root: Path) -> None:
    """Load a private wheel installation without unloading live native modules."""
    old_path = sys.path[:]
    sys.path.insert(0, str(root))
    importlib.invalidate_caches()
    try:
        import cryptography
        from cryptography.exceptions import InvalidSignature
        from cryptography.hazmat.primitives.asymmetric.ed25519 import Ed25519PublicKey

        if not Path(cryptography.__file__).resolve().is_relative_to(root.resolve()):
            raise ImportError(
                "private installation did not provide cryptography; a conflicting or "
                "partially loaded system installation may need repair in your Python environment"
            )
        # RFC 8032 test 1: a working import is not enough to prove Ed25519 works.
        key = Ed25519PublicKey.from_public_bytes(bytes.fromhex(
            "d75a980182b10ab7d54bfed3c964073a0ee172f3daa62325af021a68f707511a"
        ))
        signature = bytes.fromhex(
            "e5564300c360ac729086e2cc806e828a84877f1eb8e5d974d873e065224901555f"
            "b8821590a33bacc61e39701cf9b46bd25bf5f0595bbe24655141438e7a100b"
        )
        key.verify(signature, b"")
        try:
            key.verify(signature, b"tampered")
        except InvalidSignature:
            pass
        else:
            raise ValueError("Ed25519 accepted a modified message")
    except Exception as exc:
        # Never unload/reload Rust/CFFI extensions: their retained exception
        # classes may then differ from Python's, breaking signature rejection.
        sys.path[:] = old_path
        importlib.invalidate_caches()
        raise OtaError(f"cached cryptography failed its Ed25519 check: {exc}") from exc


def offer_cryptography_repair(failure: BootloaderCryptoError) -> None:
    root = cryptography_repair_root()
    print(f"[host] {failure}")
    if root.is_dir():
        try:
            activate_cached_cryptography(root)
        except OtaError as exc:
            print(f"[host] {exc}")
        else:
            print(f"[host] using previously installed, rechecked cryptography: {root}")
            return

    command = cryptography_repair_command(root)
    print(f"[repair] Python: {sys.executable}")
    print(f"[repair] Download {CRYPTOGRAPHY_REPAIR_REQUIREMENT} and its wheel dependencies from PyPI.")
    print(f"[repair] Private install: {root}")
    print("[repair] System/virtual-environment packages and PATH will not be changed.")
    print(f"[repair] Manual install command: {display_host_command(command)}")
    print("[repair] After a manual install, rerun the same OTA command; it rechecks this cache.")
    # Probe this interpreter, not an unrelated `pip` executable on PATH.
    install_env = os.environ.copy()
    install_env.pop("MESHCORE_ADMIN_PASSWORD", None)
    install_env["PIP_CONFIG_FILE"] = os.devnull
    try:
        pip = subprocess.run(
            [sys.executable, "-m", "pip", "--isolated", "--version"],
            stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
            timeout=30, check=False, env=install_env,
        )
    except (OSError, subprocess.TimeoutExpired) as exc:
        raise OtaError(f"cannot check pip in {sys.executable}: {exc}; no installation attempted") from exc
    if pip.returncode != 0:
        bootstrap = display_host_command([sys.executable, "-m", "ensurepip", "--upgrade"])
        raise OtaError(
            f"pip is unavailable in this Python environment. Enable it with {bootstrap}, "
            "or install your operating system's Python pip/venv package and rerun. "
            "No installation or radio changes were made"
        )
    if not sys.stdin.isatty():
        raise OtaError(
            "cryptography repair needs separate interactive approval (--yes does not "
            "approve software installation); rerun in a terminal or use the printed "
            "manual command. No installation was attempted"
        )
    try:
        approved = input("Install cryptography privately and retry signature verification? [y/N] ").strip().lower() in ("y", "yes")
    except EOFError:
        approved = False
    if not approved:
        raise OtaError("cryptography repair declined; no installation or radio changes were made")
    try:
        root.mkdir(parents=True, exist_ok=True)
        print("[repair] Installing binary wheels (pip output follows)...", flush=True)
        result = subprocess.run(
            command, stdin=subprocess.DEVNULL, timeout=CRYPTOGRAPHY_REPAIR_TIMEOUT_SECONDS,
            check=False, env=install_env,
        )
    except (OSError, subprocess.TimeoutExpired) as exc:
        raise OtaError(f"cryptography repair failed: {exc}; stopping before radio access") from exc
    if result.returncode != 0:
        raise OtaError(
            f"cryptography repair failed (pip exit {result.returncode}); check network, "
            "disk space and wheel support for this Python/platform. If pip is too old, "
            "update it in your Python environment. No source builds, system-package "
            f"overrides or radio changes were attempted; partial files may remain in {root}"
        )
    activate_cached_cryptography(root)
    print("[repair] Ed25519 self-test passed; retrying full package/signature verification.")


@dataclass(frozen=True)
class RustBuildTools:
    cargo: str
    rustc: str
    cargo_version: tuple[int, int, int]
    rustc_version: tuple[int, int, int]

    def environment(self) -> dict[str, str]:
        env = rust_probe_environment()
        # Pin both executables for this child process. In particular, a versioned
        # distro Cargo must not fall back to the old unversioned rustc on PATH.
        env["CARGO"] = self.cargo
        env["RUSTC"] = self.rustc
        return env


def rust_probe_environment() -> dict[str, str]:
    env = os.environ.copy()
    env.pop("MESHCORE_ADMIN_PASSWORD", None)
    env["RUSTUP_AUTO_INSTALL"] = "0"
    return env


def rust_host_output(command: list[str]) -> str:
    """Bounded, read-only probes; never invoke rustup install/update/default."""
    try:
        result = subprocess.run(
            command, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
            stderr=subprocess.PIPE, text=True, check=False,
            timeout=RUST_TOOL_PROBE_TIMEOUT_SECONDS, env=rust_probe_environment(),
        )
    except (OSError, subprocess.TimeoutExpired) as exc:
        raise OtaError(f"cannot probe {command[0]}: {exc}") from exc
    if result.returncode != 0:
        detail = (result.stderr or result.stdout).strip()[:1000]
        raise OtaError(f"cannot probe {command[0]} (exit {result.returncode}): {detail}")
    return result.stdout.strip()


def rust_tool_version(command: str, tool: str) -> tuple[int, int, int]:
    output = rust_host_output([command, "--version"])
    match = re.match(rf"^{tool} (\d+)\.(\d+)\.(\d+)(?=\s|$)", output)
    if match is None:
        raise OtaError(f"cannot determine a stable {tool} version from {command}: {output[:200]}")
    version = tuple(int(part) for part in match.groups())
    if version < MOTATOOL_MIN_RUST_VERSION:
        needed = ".".join(map(str, MOTATOOL_MIN_RUST_VERSION))
        raise OtaError(f"{command} reports {tool} {'.'.join(map(str, version))}; need {needed} or newer")
    return version


def rust_executable(command: str) -> str:
    path = shutil.which(command)
    if path is None:
        raise OtaError(f"Rust tool executable not found: {command}")
    # Keep argv[0] intact for symlink/hardlink rustup proxies.
    return str(Path(path).absolute())


def resolve_rustup_proxy(command: str, tool: str) -> str:
    rustup = shutil.which("rustup")
    if rustup is not None:
        try:
            is_proxy = os.path.samefile(command, rustup)
        except OSError:
            is_proxy = False
        if is_proxy:
            # Resolve in the caller's context, then retain the real binary path:
            # changing to the build cache must not change the active toolchain.
            return rust_executable(rust_host_output([rustup, "which", tool]))
    return command


def versioned_cargo_candidates() -> list[str]:
    found: dict[str, tuple[int, ...]] = {}
    for directory in dict.fromkeys(os.get_exec_path()):
        if not directory:
            continue
        try:
            for entry in Path(directory).iterdir():
                match = re.fullmatch(
                    r"cargo-(\d+\.\d+(?:\.\d+)?)(?:\.exe)?", entry.name,
                    flags=re.IGNORECASE if os.name == "nt" else 0,
                )
                if match and entry.is_file() and os.access(entry, os.X_OK):
                    found[str(entry.absolute())] = tuple(map(int, match[1].split(".")))
        except OSError:
            continue
    return sorted(found, key=lambda path: found[path], reverse=True)[:16]


def installed_rustup_cargos() -> list[str]:
    rustup = shutil.which("rustup")
    if rustup is None:
        return []
    result = []
    for line in rust_host_output([rustup, "toolchain", "list"]).splitlines():
        name = line.split()[0] if line.strip() else ""
        if not re.fullmatch(r"(?:stable|\d+\.\d+\.\d+)(?:-[A-Za-z0-9_-]+)?", name):
            continue  # Do not select nightly/beta or arbitrary custom toolchains.
        try:
            result.append(rust_host_output([rustup, "which", "--toolchain", name, "cargo"]))
        except OtaError:
            continue  # An incompletely installed toolchain is not usable.
        if len(result) == 16:
            break
    return result


def select_motatool_build_tools(args: argparse.Namespace) -> RustBuildTools:
    explicit_cargo = getattr(args, "cargo", None)
    explicit_rustc = (
        getattr(args, "rustc", None) or os.environ.get("RUSTC")
        or os.environ.get("CARGO_BUILD_RUSTC")
    )
    checked: set[str] = set()
    failures: list[str] = []

    def check(candidate: str) -> RustBuildTools | None:
        try:
            cargo = resolve_rustup_proxy(rust_executable(candidate), "cargo")
            if cargo in checked:
                return None
            checked.add(cargo)
            cargo_version = rust_tool_version(cargo, "cargo")
            compiler_candidates = [explicit_rustc] if explicit_rustc else []
            if not explicit_rustc:
                name = re.sub(r"^cargo", "rustc", Path(cargo).name, count=1, flags=re.IGNORECASE)
                compiler_candidates = [str(Path(cargo).with_name(name)), name,
                    f"rustc-{cargo_version[0]}.{cargo_version[1]}", "rustc"]
            compiler_errors = []
            seen_compilers: set[str] = set()
            for compiler in dict.fromkeys(compiler_candidates):
                try:
                    rustc = resolve_rustup_proxy(rust_executable(compiler), "rustc")
                    if rustc in seen_compilers:
                        continue
                    seen_compilers.add(rustc)
                    rustc_version = rust_tool_version(rustc, "rustc")
                    if cargo_version[:2] != rustc_version[:2]:
                        raise OtaError(
                            f"toolchain mismatch: Cargo {'.'.join(map(str, cargo_version))} at {cargo}, "
                            f"rustc {'.'.join(map(str, rustc_version))} at {rustc}; select matching releases"
                        )
                    break
                except OtaError as exc:
                    compiler_errors.append(str(exc))
            else:
                raise OtaError(" | ".join(compiler_errors))
            tools = RustBuildTools(cargo, rustc, cargo_version, rustc_version)
            print(f"[host] build Cargo {'.'.join(map(str, cargo_version))}: {cargo}")
            print(f"[host] build rustc {'.'.join(map(str, rustc_version))}: {rustc}")
            return tools
        except OtaError as exc:
            failures.append(str(exc))
            print(f"[host] {exc}")
            return None

    selected = check(explicit_cargo or "cargo")
    if selected is not None:
        return selected
    if not explicit_cargo:
        for candidate in versioned_cargo_candidates():
            selected = check(candidate)
            if selected is not None:
                return selected
        try:
            installed = installed_rustup_cargos()
        except OtaError as exc:
            failures.append(str(exc))
            installed = []
        for candidate in installed:
            selected = check(candidate)
            if selected is not None:
                return selected
    needed = ".".join(map(str, MOTATOOL_MIN_RUST_VERSION))
    raise OtaError(
        f"motatool repair needs matching stable Cargo and rustc {needed} or newer "
        "for its pinned dependencies, plus a native linker. "
        "Select an installed pair with --cargo cargo-1.91 --rustc rustc-1.91, "
        "or install a current stable user toolchain from https://rustup.rs "
        "(with rustup already installed: rustup toolchain install stable --profile minimal). "
        "Root access and nightly are not required for this version issue. "
        "Shell aliases do not affect this script; explicit --cargo/--rustc and compiler "
        "environment overrides are not silently replaced. No build or radio changes "
        "were made. " + " | ".join(failures[-4:])
    )


def motatool_repair_command(root: Path, cargo: str = "cargo") -> list[str]:
    return [
        cargo, "install", "--git", MOTATOOL_REPAIR_REPOSITORY,
        "--rev", MOTATOOL_REPAIR_REVISION, "--locked", "--bin", "motatool",
        "--root", str(root), "--target-dir", str(root / "build"), "--force",
    ]


def display_host_command(command: list[str]) -> str:
    if os.name == "nt":
        return "& " + " ".join("'" + word.replace("'", "''") + "'" for word in command)
    return shlex.join(command)


def check_bootloader_tool(command: str, probe: Path) -> None:
    run_checked(
        [command, "inspect", str(probe)],
        label="check motatool bootloader support", timeout=30,
    )


def offer_motatool_repair(
    args: argparse.Namespace, probe: Path, failure: OtaError,
) -> None:
    """Install only after separate consent; never replace the selected/PATH binary."""
    root = motatool_repair_root()
    binary = root / "bin" / ("motatool.exe" if os.name == "nt" else "motatool")
    print(f"[host] {args.motatool} cannot inspect this format-3 bootloader package: {failure}")
    cached = False
    if binary.is_file():
        try:
            check_bootloader_tool(str(binary), probe)
            cached = True
        except OtaError as exc:
            print(f"[host] cached motatool also failed its capability check: {exc}")
    if cached and args.motatool == "motatool":
        args.motatool = str(binary)
        print(f"[host] using previously installed, rechecked motatool: {binary}")
        return

    build_tools = None if cached else select_motatool_build_tools(args)
    command = motatool_repair_command(root, build_tools.cargo if build_tools else "cargo")
    manual = display_host_command(command)
    if build_tools is not None:
        if os.name == "nt":
            manual = "$env:RUSTC = '" + build_tools.rustc.replace("'", "''") + "'; " + manual
        else:
            manual = "RUSTC=" + shlex.quote(build_tools.rustc) + " " + manual
    selection = display_host_command(["--motatool", str(binary)])
    # Display an argument, not a PowerShell call operator for an option.
    if os.name == "nt":
        selection = selection.removeprefix("& ")
    print(f"[repair] source: {MOTATOOL_REPAIR_REPOSITORY}")
    print(f"[repair] pinned revision: {MOTATOOL_REPAIR_REVISION}")
    print(f"[repair] private install: {root}")
    print("[repair] Existing motatool installations and PATH will not be changed.")
    print(f"[repair] Manual install command: {manual}")
    print(f"[repair] To select this build explicitly, append: {selection}")
    if not sys.stdin.isatty():
        raise OtaError(
            "motatool repair needs separate interactive approval (--yes does not approve "
            "software installation); rerun in a terminal or use the printed manual "
            "command and --motatool. No installation was attempted"
        )
    if cached:
        question = "Use the checked cached motatool for this run instead? [y/N] "
    else:
        print(
            "[repair] This downloads and compiles the pinned source and locked dependencies. "
            "It can take several minutes and use substantial disk space; "
            "only a previous copy in the private install folder may be replaced."
        )
        question = "Install this bootloader-capable motatool and continue after verification? [y/N] "
    try:
        approved = input(question).strip().lower() in ("y", "yes")
    except EOFError:
        approved = False
    if not approved:
        raise OtaError("motatool repair declined; no installation or radio changes were made")

    if not cached:
        # No cache directories, downloads or builds before affirmative consent.
        root.mkdir(parents=True, exist_ok=True)
        print("[repair] Building motatool (Cargo output follows)...", flush=True)
        assert build_tools is not None
        build_env = build_tools.environment()
        try:
            result = subprocess.run(
                command, cwd=str(root), stdin=subprocess.DEVNULL,
                timeout=MOTATOOL_REPAIR_TIMEOUT_SECONDS, check=False,
                env=build_env,
            )
        except (OSError, subprocess.TimeoutExpired) as exc:
            raise OtaError(
                f"motatool repair failed: {exc}; existing installations are unchanged. "
                f"Build files may remain in {root}; fix the toolchain/network and rerun"
            ) from exc
        if result.returncode != 0:
            raise OtaError(
                f"motatool repair failed (Cargo exit {result.returncode}); see the build "
                f"output above. Existing installations are unchanged; build files remain in {root}"
            )
        if not binary.is_file():
            raise OtaError(f"motatool installer returned success but did not produce {binary}")
    # Recheck even after Cargo success; do not silently fall back to the old binary.
    try:
        check_bootloader_tool(str(binary), probe)
    except OtaError as exc:
        raise OtaError(
            f"repaired motatool still failed bootloader verification: {exc}; "
            "stopping before radio access"
        ) from exc
    args.motatool = str(binary)
    print(f"[repair] bootloader support verified; continuing with {binary}")


def require_bootloader_tool_support(args: argparse.Namespace) -> None:
    """Probe actual format support: old and new motatool builds can share a version."""
    if args.package.suffix.lower() == ".mota":
        probe = args.package
        temporary_blob = None
    else:
        temporary_blob = None
        failures: list[str] = []
        try:
            with zipfile.ZipFile(args.package) as archive:
                for member in archive.infolist():
                    if not member.filename.lower().endswith(".mota") or (
                        args.zip_member and member.filename != args.zip_member
                    ):
                        continue
                    try:
                        info = parse_mota(read_zip_member(archive, member))
                        if info.is_bootloader:
                            temporary_blob = info.blob
                            break
                    except BootloaderCryptoError:
                        raise  # A missing dependency is not an invalid ZIP member.
                    except OtaError as exc:
                        failures.append(f"{member.filename}: {exc}")
        except zipfile.BadZipFile as exc:
            raise OtaError(f"invalid ZIP archive: {args.package}") from exc
        if temporary_blob is None:
            raise OtaError("ZIP contains no valid bootloader mOTA: " + "; ".join(failures))

    # This is a local parser probe, never a serve/pull operation. Do not require
    # every hardware variant in an archive to share the operator's signer pin;
    # the selected package is independently verified with that pin later.
    with tempfile.TemporaryDirectory(prefix="meshcore-boot-probe-") as directory:
        if temporary_blob is not None:
            probe = Path(directory) / "bootloader.mota"
            probe.write_bytes(temporary_blob)
        try:
            check_bootloader_tool(args.motatool, probe)
        except OtaError as exc:
            offer_motatool_repair(args, probe, exc)


def preflight_package_tools(args: argparse.Namespace) -> None:
    args.package_kind = inspect_package_kind(args.package, args.zip_member)
    print(f"[package] detected {args.package_kind} update from container metadata")
    require_package_action(args, args.package_kind == "bootloader")
    if args.package_kind == "bootloader":
        require_bootloader_tool_support(args)
    else:
        require_command(args.motatool, "motatool")


def preflight_inputs(args: argparse.Namespace) -> None:
    if not args.package.is_file():
        raise OtaError(f"package does not exist: {args.package.resolve()}")
    if args.package.suffix.lower() not in (".zip", ".mota"):
        raise OtaError("PACKAGE must be a .zip or .mota file")
    for label, path in (
        ("--base", args.base),
        ("--sign-key", args.sign_key),
        ("--public-key", args.public_key),
    ):
        if path is not None and not path.is_file():
            raise OtaError(f"{label} file does not exist: {path.resolve()}")
    try:
        preflight_package_tools(args)
    except BootloaderCryptoError as exc:
        # Refuse unsupported actions before offering software installation. Retry
        # once only, and never skip the original package/signature validation.
        require_package_action(args, True)
        offer_cryptography_repair(exc)
        preflight_package_tools(args)
    if not args.prepare_only:
        require_meshcli_version(args.meshcli)


def make_work_dir(requested: Path | None) -> Path:
    if requested is None:
        stamp = datetime.now().strftime("%Y%m%d-%H%M%S")
        requested = Path.cwd() / f"meshcore-lora-ota-{stamp}-{os.getpid()}"
    path = requested.resolve()
    path.mkdir(parents=True, exist_ok=False)
    print(f"[work] {path}")
    return path


def validate_source_recovery_location(
    recovery_path: Path | None, work_dir: Path
) -> Path | None:
    """Keep caller-owned chain recovery state outside per-attempt artifacts."""
    if recovery_path is None:
        return None
    resolved_recovery = recovery_path.resolve(strict=False)
    resolved_work = work_dir.resolve(strict=True)
    if resolved_recovery == resolved_work or resolved_recovery.is_relative_to(
        resolved_work
    ):
        raise OtaError(
            "--source-rxps-recovery-file must be outside the run work directory"
        )
    return resolved_recovery


def offline_target(args: argparse.Namespace) -> TargetInfo:
    target_id_text = args.target_id.removeprefix("0x").removeprefix("0X")
    if not re.fullmatch(r"[0-9A-Fa-f]{8}", target_id_text):
        raise OtaError("--target-id must be exactly 8 hexadecimal characters")
    base_hash = (
        parse_hex_exact(args.target_base_hash, 8, "--target-base-hash")
        if args.target_base_hash else b"\0" * 8
    )
    return TargetInfo(
        name=args.target,
        target_id=int(target_id_text, 16),
        base_hash=base_hash,
        platform=args.platform,
        nrf_sd=args.nrf_sd,
        hw_id=args.target_hw,
        bootloader_version=None,
        bootloader_abi=None,
        bootloader_codecs=None,
        status="offline",
        self_status="offline",
        nrf_qspi=args.nrf_qspi,
        # There is no live query in prepare-only mode; retain the current application default.
        max_block_size=MOTA_MAX_BLOCK_SIZE,
    )


def tcp_cli_main(argv: list[str]) -> int:
    """Explicit raw TCP fallback for meshcli versions with serial-only -r."""
    parser = argparse.ArgumentParser(
        description="Send one raw-text command to a MeshCore TCP console.",
        epilog=(
            "Defaults to port 5002, not binary Companion port 5000. "
            "No meshcli, motatool, firmware package, or netcat is needed. "
            "Commands are sent once; a timeout after sending has an unknown outcome."
        ),
    )
    parser.add_argument("--tcp-cli", required=True, metavar="HOST[:PORT]")
    parser.add_argument("--timeout", type=float, default=10.0, metavar="SECONDS")
    parser.add_argument("command", nargs="+", help="one command, such as 'ota status'")
    options = parser.parse_args(argv)
    if not math.isfinite(options.timeout) or options.timeout <= 0:
        parser.error("--timeout must be a finite positive number")
    args = argparse.Namespace(
        source_cli_tcp=options.tcp_cli,
        source_cli_serial=None,
        source_serial=None,
        source_cli_timeout=options.timeout,
    )
    try:
        source_cli_command(args, " ".join(options.command), retry=False)
    except OtaError as exc:
        print(f"ERROR: {exc}", file=sys.stderr)
        return 2
    except KeyboardInterrupt:
        return 130
    return 0


def main(
    argv: list[str] | None = None,
    *,
    controller_override: Controller | None = None,
) -> int:
    global DEBUG

    argv = list(sys.argv[1:] if argv is None else argv)
    if argv and (argv[0] == "--tcp-cli" or argv[0].startswith("--tcp-cli=")):
        return tcp_cli_main(argv)
    parser = build_parser()
    args = parser.parse_args(argv)
    DEBUG = bool(args.debug)
    validate_args(args, parser)
    work_dir: Path | None = None
    controller: Controller | None = controller_override
    original_radio: RadioSettings | None = None
    temp_radio: RadioSettings | None = None
    controller_changed = False
    seeder: SeederProcess | None = None
    seeder_attempted = False
    source_temp_owned = False
    source_temp_cleanup_attempted = False
    target_temp_armed_at: float | None = None
    source_rxps_saved: RxpsSettings | None = None
    source_rxps_changed = False
    source_rxps_recovery_path: Path | None = None
    target_temp_owned = False
    target_temp_cleanup: TargetTempCleanup | None = None
    relay_temp_cleanups: dict[str, RelayTempCleanup] = {}
    target_rxps_saved: RxpsSettings | None = None
    target_rxps_changed = False
    armed_relay_values: list[tuple[str, str]] = []
    relay_public_keys: dict[str, str] = {}
    relay_reboot_preflight_key: str | None = None
    relay_timing_settings: list[RelayTimingSettings] = []
    owned_ota_hop_settings: list[OtaHopSettings] = []
    password = args.password or os.environ.get("MESHCORE_ADMIN_PASSWORD", "")
    temp_command = f"tempradio {args.temp_radio}"

    def restore_source_rxps_once(context: str) -> None:
        """Restore the source only after its ordinary radio is proven active."""
        nonlocal source_rxps_changed
        if not source_rxps_changed or source_rxps_saved is None:
            return
        if source_temp_owned:
            raise OtaError(
                f"cannot restore OTA source RXPS during {context}: its "
                "TempRadio state is still active or uncertain"
            )
        if args.source_shares_controller and controller_changed:
            raise OtaError(
                f"cannot restore OTA source RXPS during {context}: the "
                "shared controller has not returned to its normal radio"
            )
        # Keep this flag armed until exact readback succeeds. A transient
        # restore failure remains retryable from the outer finally block; the
        # restore mutation itself is deliberately idempotent.
        restore_source_rxps(args, source_rxps_saved)
        source_rxps_changed = False

    def retire_local_source_rxps_recovery() -> None:
        """A caller-supplied chain record remains owned by that caller."""
        nonlocal source_rxps_recovery_path
        if (
            source_rxps_recovery_path is None
            or args.source_rxps_recovery_file is not None
        ):
            return
        retire_source_rxps_recovery(source_rxps_recovery_path)
        source_rxps_recovery_path = None

    try:
        preflight_inputs(args)
        if not args.prepare_only and not password:
            if not sys.stdin.isatty():
                raise OtaError(
                    "set MESHCORE_ADMIN_PASSWORD or pass --password for non-interactive use"
                )
            password = getpass.getpass(f"Admin password for {args.target}: ")
        if any(char in password for char in "\r\n\0"):
            raise OtaError("admin password contains an unsupported control character")
        args.relay_values = [parse_relay(value, password) for value in args.relay]
        args.source_contact_value = args.source_contact
        # Retain recovery state before any source mutation. A hard kill after
        # RXPS is disabled must not erase the only copy of its saved setting.
        work_dir = make_work_dir(args.work_dir)
        args.source_rxps_recovery_file = validate_source_recovery_location(
            args.source_rxps_recovery_file, work_dir
        )
        if not args.prepare_only:
            preflight_source_cli(args)
            if has_managed_source_cli(args):
                try:
                    current_source_rxps = read_source_rxps(args)
                except TransmissionStopped:
                    raise
                except OtaError as exc:
                    raise OtaError(
                        "cannot safely preserve or disable OTA source RXPS "
                        f"because its current state is unavailable: {exc}"
                    ) from exc
                source_rxps_recovery_path = (
                    args.source_rxps_recovery_file
                    if args.source_rxps_recovery_file is not None
                    else work_dir / SOURCE_RXPS_RECOVERY_FILE
                )
                if source_rxps_recovery_path.exists():
                    source_rxps_saved = read_source_rxps_recovery(
                        source_rxps_recovery_path, args
                    )
                    print(
                        "[rxps] loaded original source recovery settings: "
                        f"{source_rxps_recovery_path}"
                    )
                else:
                    source_rxps_saved = current_source_rxps
                    source_rxps_recovery_path = write_source_rxps_recovery(
                        work_dir,
                        args,
                        source_rxps_saved,
                        recovery_path=source_rxps_recovery_path,
                    )
                    print(
                        "[rxps] source recovery settings: "
                        f"{source_rxps_recovery_path}"
                    )
                # Before this run's first mutation, cleanup is needed only
                # when a retained record proves an interrupted earlier run
                # left the source different from its original setting. Do
                # not arm a no-op restore merely because RXPS is enabled:
                # package preparation can take a long time, and a read-only
                # failure must not overwrite an external setting change made
                # during that interval. The flag is armed for a potentially
                # lost disable acknowledgement immediately before disable.
                source_rxps_changed = (
                    current_source_rxps != source_rxps_saved
                )
            if controller is None:
                controller = Controller(args, password)
            bind_contact_selectors(controller, args)
            verify_shared_source_identity(controller, args)
            # These gates are intentionally before query_target() or any other
            # on-air remote operation. First prove that advancing the managed
            # source clock cannot trigger active/pending TempRadio work. A
            # companion which rebooted onto a stale fallback RTC otherwise
            # emits valid packets that the destination replay guard drops.
            source_clock_window = ensure_source_clock_gate_safe(args)
            controller_epoch = ensure_controller_clock_safe(controller)
            if args.source_shares_controller:
                if source_clock_window is None:
                    raise OtaError(
                        "shared source has no managed terminal clock gate"
                    )
                # The terminal gate may have advanced this shared RTC after a
                # prior Binary read. Bind both local transport views exactly
                # before the first LoRa packet.
                controller_epoch = controller.get_clock(
                    timeout=float(
                        TEMP_RADIO_PREFLIGHT_OPERATION_TIMEOUT_SECONDS
                    )
                )
                require_shared_clock_agreement(
                    controller_epoch, source_clock_window
                )
            target = query_target(controller, args)
            original_radio = controller.get_radio()
            print(f"[controller] saved radio {original_radio.meshcli_value()}")
        else:
            target = offline_target(args)

        if original_radio is not None:
            recovery_path = work_dir / "controller-radio.txt"
            write_private_recovery_file(
                recovery_path, original_radio.meshcli_value() + "\n"
            )
            print(f"[controller] recovery settings: {recovery_path}")
        if (controller is not None and target.platform == "nrf52" and
                not target.nrf_external and
                (args.base is not None or (target.target_id, target.hw_id) in GP37_TARGETS)):
            package_path, package, expected_body_hash = prepare_package(
                args, target, work_dir,
                read_ram=lambda: controller.remote_command(args.target, "ota ram", retry=False),
            )
        else:
            package_path, package, expected_body_hash = prepare_package(args, target, work_dir)
        if args.expected_installed_body_hash:
            asserted_body_hash = bytes.fromhex(args.expected_installed_body_hash)
            if (
                expected_body_hash is not None
                and expected_body_hash != asserted_body_hash
            ):
                raise OtaError(
                    "--expected-installed-body-hash conflicts with the body hash "
                    "exposed by the selected package"
                )
            expected_body_hash = asserted_body_hash
        print(
            f"[package] {package_path.name}: {package.version} {package.kind} "
            f"target={package.target_id:08X} mid={package.manifest_id}"
        )
        if args.prepare_only:
            print(f"Prepared and verified: {package_path}")
            return 0

        assert controller is not None and original_radio is not None
        participant_versions = read_lora_ota_participant_versions(
            controller, args, target
        )
        all_participants_support_adaptive_preamble = (
            participants_support_adaptive_preamble(
                participant_versions
            )
        )
        try:
            target_rxps_saved = read_remote_rxps(controller, args.target)
        except TransmissionStopped:
            raise
        except OtaError as exc:
            raise OtaError(
                "cannot safely preserve or disable destination RXPS because "
                f"its current state is unavailable: {exc}"
            ) from exc
        target_rxps_profile = select_rxps_temp_profile(
            target.current_version,
            args.temp_values,
            all_participants_support_adaptive_preamble=(
                all_participants_support_adaptive_preamble
            ),
        )
        if (
            target_rxps_saved is None
            or target_rxps_saved.level is None
            or not 1 <= target_rxps_saved.level <= 10
        ):
            target_rxps_profile = None
        # Let an interactive operator choose the narrower tuple before the
        # update plan and any TempRadio lease are committed.
        if prompt_for_125khz_temp_radio(args):
            temp_command = f"tempradio {args.temp_radio}"
            target_rxps_profile = select_rxps_temp_profile(
                target.current_version,
                args.temp_values,
                all_participants_support_adaptive_preamble=(
                    all_participants_support_adaptive_preamble
                ),
            )
            if (
                target_rxps_saved is None
                or target_rxps_saved.level is None
                or not 1 <= target_rxps_saved.level <= 10
            ):
                target_rxps_profile = None
        args.target_rxps_saved = target_rxps_saved
        args.target_rxps_profile = target_rxps_profile
        args.ota_hop_settings = prepare_ota_hop_settings(controller, args)
        if args.legacy_relay_reboot_recovery:
            relay_name, relay_password = args.relay_values[0]
            relay_reboot_preflight_key = read_remote_public_key_bounded(
                controller, relay_name, password=relay_password,
            )
            args.relay_reboot_normal_hops = relay_route_hops(
                controller, relay_name, relay_reboot_preflight_key,
                "normal-channel route before TempRadio",
            )
        confirm_update(args, target, package)

        freq, bandwidth, sf, cr, _minutes = args.temp_values
        temp_radio = RadioSettings(
            freq, bandwidth, sf, cr, original_radio.repeat
        )

        # Qualify the entire path before source RXPS, destination RXPS, the
        # long TempRadio window, relay timing, seeding, pull, or install can be
        # mutated. The rehearsal owns only independent three-minute leases and
        # proves their natural return before handing control back to this run.
        while True:
            try:
                run_temp_radio_preflight(
                    controller, args, target, original_radio, temp_radio,
                )
                break
            except TempRadioPathUnproven:
                # The typed failure is emitted only after short-lease expiry
                # and an unrecovered exact normal-path proof. Never reuse a
                # live lease or silently change the approved radio plan.
                if args.temp_values[1] == 250:
                    retry = prompt_for_125khz_temp_radio(
                        args, after_failed_rehearsal=True,
                    )
                else:
                    retry = prompt_for_next_125khz_sf(args)
                if not retry:
                    raise
                temp_command = f"tempradio {args.temp_radio}"
                target_rxps_profile = select_rxps_temp_profile(
                    target.current_version,
                    args.temp_values,
                    all_participants_support_adaptive_preamble=(
                        all_participants_support_adaptive_preamble
                    ),
                )
                if (
                    target_rxps_saved is None
                    or target_rxps_saved.level is None
                    or not 1 <= target_rxps_saved.level <= 10
                ):
                    target_rxps_profile = None
                args.target_rxps_profile = target_rxps_profile
                freq, bandwidth, sf, cr, _minutes = args.temp_values
                temp_radio = RadioSettings(
                    freq, bandwidth, sf, cr, original_radio.repeat
                )
                confirm_update(args, target, package)
        apply_ota_hop_settings(
            controller, args, args.ota_hop_settings, owned_ota_hop_settings, work_dir,
        )

        # Package generation above belongs on a workstation/build VM; a
        # Pi-class radio host should receive only the completed hash-verified
        # artifact. Regardless of where preparation ran, keep the source in
        # its original RXPS mode through package verification, all read-only
        # compatibility checks, and operator confirmation. Re-read immediately
        # before the first mutation so an external setting change cannot make
        # this decision from a stale snapshot. The durable original remains
        # armed for exact cleanup if a prior interrupted run left the source
        # off.
        if has_managed_source_cli(args):
            assert source_rxps_saved is not None
            try:
                current_source_rxps = read_source_rxps(args)
            except TransmissionStopped:
                raise
            except OtaError as exc:
                raise OtaError(
                    "cannot safely disable OTA source RXPS because its current "
                    f"state is unavailable: {exc}"
                ) from exc
            if (
                not source_rxps_changed
                and current_source_rxps != source_rxps_saved
            ):
                raise OtaError(
                    "OTA source RXPS changed during read-only package "
                    "preparation; leaving the new external setting unchanged"
                )
            source_rxps_changed = (
                source_rxps_changed
                or current_source_rxps != source_rxps_saved
                or source_rxps_saved.enabled
            )
            disabled_now = disable_source_rxps(args, current_source_rxps)
            source_rxps_changed = source_rxps_changed or disabled_now

        if target_rxps_saved is not None and target_rxps_saved.enabled:
            recovery_path = write_target_rxps_recovery(
                work_dir,
                args.target,
                target_rxps_saved,
                target_rxps_profile,
                participant_versions,
            )
            print(f"[rxps] recovery settings: {recovery_path}")
            # Arm cleanup before the mutating command. If the command reaches
            # the node but its confirmation is lost, restoration must still
            # run from the saved recovery record.
            target_rxps_changed = target_rxps_profile is None
            target_rxps_changed = apply_remote_rxps_policy(
                controller,
                args.target,
                target_rxps_saved,
                target_rxps_profile,
            )

        # Move far nodes first while the controller is still on the normal
        # channel. Relays are supplied in farthest-to-nearest order. A target
        # can process TempRadio even when its reply is lost, so resolve that
        # ambiguity by probing its exact identity on the temporary channel
        # instead of replaying the command from the normal channel.
        # Bind every managed relay before any long relative lease is sent. A
        # lost acknowledgement is later reconciled against this exact key on
        # the temporary tuple instead of blindly extending the lease.
        relay_public_keys = {
            relay_name: read_remote_public_key_bounded(
                controller,
                relay_name,
                password=relay_password,
            )
            for relay_name, relay_password in args.relay_values
        }
        if args.legacy_relay_reboot_recovery:
            relay_name, _relay_password = args.relay_values[0]
            if relay_public_keys[relay_name] != relay_reboot_preflight_key:
                raise OtaError("relay identity changed after reboot-route preflight")
            args.relay_reboot_normal_hops = relay_route_hops(
                controller, relay_name, relay_public_keys[relay_name],
                "normal-channel route before TempRadio",
            )
            print(f"[legacy] relay reboot fallback eligible: "
                  f"{args.relay_reboot_normal_hops} normal-channel hops")

        target_temp_cleanup = TargetTempCleanup(work_dir, args, original_radio, password=password)
        for relay_key, relay_password in args.relay_values:
            if relay_key in relay_temp_cleanups:
                raise OtaError("duplicate bound relay cleanup identity")
            relay_temp_cleanups[relay_key] = RelayTempCleanup(
                work_dir, args, original_radio, relay_key, relay_password,
                relay_public_keys[relay_key],
            )
        target_temp_armed_at = time.monotonic()
        target_temp_owned = True
        if args.source_shares_controller:
            # A lost-reply probe can schedule the shared local source onto the
            # temporary tuple. Own that possible override before entering the
            # helper so outer cleanup retries any failed local restore.
            source_temp_owned = True
        arm_target_temp_radio(
            controller, args, temp_command, temp_radio, original_radio
        )
        uncertain_relay_arms: list[tuple[str, str]] = []
        for relay_name, relay_password in args.relay_values:
            if not arm_relay_temp_radio_once(
                controller,
                relay_name,
                relay_password,
                temp_command,
                armed_relay_values,
                int(args.temp_values[-1]),
            ):
                uncertain_relay_arms.append(
                    (relay_name, relay_password)
                )
        uncertain_source_arm = False
        if not args.source_already_temp and not args.source_shares_controller:
            # Arm cleanup before the mutating command because the source can
            # enter TempRadio even when its acknowledgement is lost.
            source_temp_owned = True
            uncertain_source_arm = not arm_source_temp_radio_once(
                args, temp_command
            )

        if args.source_shares_controller:
            # Arm cleanup before the local command. Its reply can be lost after
            # the shared physical radio has already scheduled the handoff.
            source_temp_owned = True
        switch_controller_to_temp_radio(
            controller, args, temp_command, temp_radio
        )
        # Arm Binary restoration only after the handoff succeeds. For a
        # shared Full Companion the helper deliberately uses its bounded
        # local TempRadio command so the temporary tuple is never persisted as
        # the normal radio configuration.
        controller_changed = True
        time.sleep(TEMP_RADIO_SWITCH_DELAY_SECONDS)

        for relay_name, relay_password in uncertain_relay_arms:
            actual_key = read_remote_public_key_bounded(
                controller,
                relay_name,
                password=relay_password,
            )
            expected_key = relay_public_keys[relay_name]
            if actual_key != expected_key:
                raise OtaError(
                    f"{relay_name} TempRadio identity changed after a lost "
                    f"acknowledgement: expected {expected_key}, got {actual_key}"
                )
            print(
                f"[relays] {relay_name} lost TempRadio acknowledgement "
                "reconciled by exact identity on the declared tuple"
            )
        if uncertain_source_arm:
            require_source_on_temp_after_uncertain_arm(args, temp_radio)

        for relay_name, relay_password in args.relay_values:
            saved_timing = read_relay_timing(
                controller, relay_name, relay_password
            )
            relay_timing_settings.append(saved_timing)
            recovery_path = write_relay_timing_recovery(
                work_dir, relay_timing_settings
            )
            print(f"[relays] timing recovery settings: {recovery_path}")
            enforce_relay_timing(
                controller, saved_timing, args.relay_txdelay
            )

        seeder = SeederProcess(args, package_path.parent, work_dir)
        seeder_attempted = True
        seeder.start()
        find_and_start_pull(controller, args, package, seeder)

        def mark_recovery_normal() -> None:
            nonlocal controller_changed, source_temp_owned
            controller_changed = False
            source_temp_owned = False

        def mark_recovery_temp_owned() -> None:
            nonlocal source_temp_owned
            # Set before the one-shot local command: a lost acknowledgement
            # can still mean the shared radio changed channels.
            source_temp_owned = True

        def mark_recovery_temp_active() -> None:
            nonlocal controller_changed
            controller_changed = True

        def try_relay_reboot(status: str, deadline: float) -> bool:
            assert target_temp_armed_at is not None
            return recover_manifest_by_relay_reboot(
                controller, args, package, seeder, status, deadline,
                target_temp_armed_at, relay_public_keys, original_radio,
                temp_radio, mark_recovery_normal, mark_recovery_temp_owned,
                mark_recovery_temp_active,
            )

        monitor_download(
            controller, args, package, seeder,
            reboot_recovery=(try_relay_reboot if args.legacy_relay_reboot_recovery else None),
        )
        # A serial source is exclusively owned by motatool. Release that
        # ownership before trying to restore its policy through the text CLI.
        seeder.stop()
        seeder = None
        # Transfer is complete; restore while every participant is still on
        # the same tuple, before installation can reboot the destination.
        restore_ota_hop_settings(controller, args, owned_ota_hop_settings)

        if args.no_install:
            report_staged_update(controller, args, package)
            restore_relay_timings(controller, relay_timing_settings)
            relay_timing_settings.clear()
            if args.leave_controller_radio:
                print(
                    "[cleanup] preserving TempRadio windows because "
                    "--leave-controller-radio was requested"
                )
            else:
                # One-shot write ownership and the outstanding normal-return
                # obligation are separate. A missing ACK cannot retire either
                # the durable target recovery record or the return proof.
                assert target_temp_cleanup is not None
                target_temp_cleanup.shorten_once(controller, args)
                relays_to_shorten = list(armed_relay_values)
                armed_relay_values.clear()
                shorten_relay_temp_windows(
                    controller,
                    args,
                    relays_to_shorten,
                    relay_public_keys,
                    cleanup_states=relay_temp_cleanups,
                )
            if target_rxps_changed and target_rxps_saved is not None:
                if args.leave_controller_radio:
                    print(
                        "[rxps] destination remains off while TempRadio is "
                        "preserved; restore it from "
                        f"{TARGET_RXPS_RECOVERY_FILE} after normalradio"
                    )
                else:
                    # Restore while the controller and destination still share
                    # the temporary tuple. The destination's one-minute return
                    # window remains bounded after this exact readback.
                    restore_remote_rxps(
                        controller, args.target, target_rxps_saved
                    )
                target_rxps_changed = False
            if source_temp_owned and (
                not args.leave_controller_radio
                or not args.source_shares_controller
            ):
                source_temp_cleanup_attempted = True
                if shorten_source_temp_window(args):
                    source_temp_owned = False
            if controller_changed and not args.leave_controller_radio:
                controller.set_radio(
                    original_radio, "restore controller radio after staging"
                )
                controller_changed = False
            restore_source_rxps_once("stage-only cleanup")
            retire_local_source_rxps_recovery()
            if not args.leave_controller_radio:
                assert target_temp_cleanup is not None
                prove_owned_temp_cleanups(controller, args, target_temp_cleanup, relay_temp_cleanups)
                target_temp_owned = False
            return 0

        install_confirmed = request_install(controller, args, package)
        # The install path replaces the long download lease with a bounded
        # three-minute window, then either reboots or is safely self-restoring.
        target_temp_owned = False
        if install_confirmed:
            print(f"[install] {args.target} accepted the image and is rebooting")
        else:
            print(
                "[install] outcome is uncertain; post-reboot identity must "
                "prove whether the command arrived"
            )

        # Once the target has accepted (or may have accepted) installation,
        # the relays are no longer needed on TempRadio. Give each a short,
        # bounded window, then verify through the restored normal route.
        restore_relay_timings(controller, relay_timing_settings)
        relay_timing_settings.clear()
        relays_to_shorten = list(armed_relay_values)
        armed_relay_values.clear()
        shorten_relay_temp_windows(
            controller,
            args,
            relays_to_shorten,
            relay_public_keys,
            cleanup_states=relay_temp_cleanups,
        )

        # Seeding already stopped before policy restoration and installation.
        if source_temp_owned and (
            not args.leave_controller_radio
            or not args.source_shares_controller
        ):
            source_temp_cleanup_attempted = True
            if shorten_source_temp_window(args):
                source_temp_owned = False
        controller.set_radio(original_radio, "restore controller radio for verification")
        controller_changed = False
        relay_wait = (
            TEMP_RADIO_RETURN_MINUTES * 60 + TEMP_RADIO_RETURN_MARGIN_SECONDS
            if args.relay_values else 0
        )
        ready_probe_window = max(args.reboot_wait, relay_wait)
        identity_reply = wait_for_post_install_identity(
            controller,
            args,
            expected_body_hash,
            target.base_hash,
            ready_probe_window,
        )
        try:
            verify_installed(
                controller,
                args,
                package,
                expected_body_hash,
                target.base_hash,
                identity_reply,
            )
            if args.leave_controller_radio:
                assert target_temp_cleanup is not None
                prove_owned_temp_cleanups(controller, args, target_temp_cleanup, relay_temp_cleanups)
            if target_rxps_changed and target_rxps_saved is not None:
                restore_remote_rxps(
                    controller, args.target, target_rxps_saved
                )
                target_rxps_changed = False
        finally:
            if args.leave_controller_radio:
                controller.set_radio(
                    temp_radio, "return controller to TempRadio after verification"
                )
                controller_changed = True
        restore_source_rxps_once("successful update cleanup")
        retire_local_source_rxps_recovery()
        if not args.leave_controller_radio:
            assert target_temp_cleanup is not None
            prove_owned_temp_cleanups(controller, args, target_temp_cleanup, relay_temp_cleanups)
        return 0
    except KeyboardInterrupt:
        print("\nInterrupted; any partial target download remains resumable.", file=sys.stderr)
        return 130
    except (OtaError, OSError) as exc:
        print(f"ERROR: {exc}", file=sys.stderr)
        return 2
    finally:
        if seeder is not None:
            seeder.stop()
        if not args.prepare_only:
            # On Windows terminate() cannot let motatool send `folder off`;
            # this is harmless on TCP and explicitly cleans the serial case.
            if seeder_attempted and args.source_serial:
                source_cli_command(args, "ota folder off", check=False)
            needs_remote_cleanup = (
                (target_temp_owned and target_temp_cleanup is not None
                 and not target_temp_cleanup.report["shorten_attempted"])
                or bool(armed_relay_values)
                or bool(relay_timing_settings)
            )
            if (
                needs_remote_cleanup
                and controller is not None
                and original_radio is not None
                and temp_radio is not None
            ):
                if not controller_changed:
                    try:
                        if args.source_shares_controller and args.legacy_relay_reboot_recovery:
                            source_temp_owned = True
                        switch_controller_to_temp_radio(
                            controller, args, temp_command, temp_radio
                        )
                        controller_changed = True
                        time.sleep(TEMP_RADIO_SWITCH_DELAY_SECONDS)
                    except (OtaError, OSError) as exc:
                        print(
                            "WARNING: could not reach TempRadio to restore relay "
                            "timing or shorten remote leases; TempRadio windows "
                            f"remain bounded: {exc}",
                            file=sys.stderr,
                        )
                if controller_changed:
                    if owned_ota_hop_settings:
                        try:
                            restore_ota_hop_settings(controller, args, owned_ota_hop_settings)
                        except (OtaError, OSError) as exc:
                            print(f"WARNING: {exc}; retrying after radio restore", file=sys.stderr)
                    if relay_timing_settings:
                        try:
                            restore_relay_timings(controller, relay_timing_settings)
                            relay_timing_settings.clear()
                        except (OtaError, OSError) as exc:
                            print(
                                "CRITICAL: could not restore every relay's "
                                f"rxdelay/txdelay; use {RELAY_TIMING_RECOVERY_FILE}: {exc}",
                                file=sys.stderr,
                            )
                    if target_temp_owned and not args.leave_controller_radio:
                        # Persist the one-shot attempt before sending without
                        # dropping the independent target return obligation.
                        assert target_temp_cleanup is not None
                        try:
                            target_temp_cleanup.shorten_once(controller, args)
                        except (OtaError, OSError) as exc:
                            print(
                                "WARNING: could not shorten the destination "
                                f"TempRadio lease: {exc}",
                                file=sys.stderr,
                            )
                    if armed_relay_values and not args.leave_controller_radio:
                        # Give every independently owned relay exactly one
                        # cleanup attempt. Clear before transmission so neither
                        # an aggregate error nor Ctrl-C can replay a duration.
                        relays_to_shorten = list(armed_relay_values)
                        armed_relay_values.clear()
                        try:
                            shorten_relay_temp_windows(
                                controller,
                                args,
                                relays_to_shorten,
                                relay_public_keys,
                                cleanup_states=relay_temp_cleanups,
                            )
                        except (OtaError, OSError) as exc:
                            print(
                                "WARNING: could not shorten every relay TempRadio "
                                f"lease: {exc}",
                                file=sys.stderr,
                            )
                    if target_rxps_changed and target_rxps_saved is not None:
                        if args.leave_controller_radio:
                            print(
                                "WARNING: destination RXPS remains off while "
                                "TempRadio is preserved; restore it from "
                                f"{TARGET_RXPS_RECOVERY_FILE} after normalradio",
                                file=sys.stderr,
                            )
                            target_rxps_changed = False
                        else:
                            try:
                                restore_remote_rxps(
                                    controller, args.target, target_rxps_saved
                                )
                                target_rxps_changed = False
                            except (OtaError, OSError) as exc:
                                print(
                                    "WARNING: could not restore destination RXPS "
                                    "on TempRadio; retrying after radio restore: "
                                    f"{exc}",
                                    file=sys.stderr,
                                )
            if source_temp_owned and (
                not args.leave_controller_radio
                or not args.source_shares_controller
            ) and not source_temp_cleanup_attempted:
                source_temp_cleanup_attempted = True
                if shorten_source_temp_window(args, check=False):
                    source_temp_owned = False
            if (
                controller is not None
                and controller_changed
                and original_radio is not None
                and not args.leave_controller_radio
                and not (
                    args.source_shares_controller and source_temp_owned
                )
            ):
                try:
                    controller.set_radio(original_radio, "restore controller radio after failure")
                    controller_changed = False
                    print("[controller] original radio restored")
                except (OtaError, OSError) as exc:
                    print(
                        "CRITICAL: could not restore the controller radio. "
                        f"Restore it manually to {original_radio.meshcli_value()}: {exc}",
                        file=sys.stderr,
                    )
            if (
                target_rxps_changed
                and target_rxps_saved is not None
                and controller is not None
                and not controller_changed
            ):
                try:
                    restore_remote_rxps(
                        controller, args.target, target_rxps_saved
                    )
                    target_rxps_changed = False
                except (OtaError, OSError) as exc:
                    print(
                        "CRITICAL: could not restore destination RXPS; use "
                        f"{TARGET_RXPS_RECOVERY_FILE}: {exc}",
                        file=sys.stderr,
                    )
            if source_rxps_changed:
                try:
                    restore_source_rxps_once("failure cleanup")
                except (OtaError, OSError) as exc:
                    recovery_hint = (
                        str(source_rxps_recovery_path)
                        if source_rxps_recovery_path is not None
                        else SOURCE_RXPS_RECOVERY_FILE
                    )
                    print(
                        "CRITICAL: could not safely restore OTA source RXPS; "
                        "leave RXPS off and return the source to its normal "
                        "radio before restoring it manually with "
                        f"{recovery_hint}: {exc}",
                        file=sys.stderr,
                    )
            if owned_ota_hop_settings and controller is not None:
                try:
                    restore_ota_hop_settings(controller, args, owned_ota_hop_settings)
                except (OtaError, OSError) as exc:
                    print(
                        f"CRITICAL: {exc}; use {work_dir / OTA_HOPS_RECOVERY_FILE} "
                        "after checking the current policy and radio channel",
                        file=sys.stderr,
                    )
            pending_temp = ([target_temp_cleanup] if target_temp_cleanup is not None else []) + list(relay_temp_cleanups.values())
            if any(state.report["cleanup_required"] for state in pending_temp) and not args.leave_controller_radio:
                if controller is not None and not controller_changed and not source_temp_owned:
                    try:
                        prove_owned_temp_cleanups(controller, args, target_temp_cleanup, relay_temp_cleanups)
                        target_temp_owned = False
                    except (OtaError, OSError) as exc:
                        print(f"CRITICAL: participant normal return is unproven: {exc}", file=sys.stderr)
                for state in pending_temp:
                    if state.report["cleanup_required"]:
                        print(
                            f"CRITICAL: restoring the controller does not prove the {state.role} returned. "
                            "Its original long TempRadio lease may remain active; no relative cleanup setter was replayed. "
                            f"Retained recovery obligation: {state.path}", file=sys.stderr,
                        )
            if not source_rxps_changed:
                try:
                    retire_local_source_rxps_recovery()
                except (OtaError, OSError) as exc:
                    print(
                        "WARNING: source RXPS was restored, but its completed "
                        f"recovery record could not be retired: {exc}",
                        file=sys.stderr,
                    )
        if work_dir is not None:
            print(f"[work] retained at {work_dir}")


if __name__ == "__main__":
    raise SystemExit(main())
