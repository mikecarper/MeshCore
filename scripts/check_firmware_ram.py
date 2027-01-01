#!/usr/bin/env python3
"""Gate firmware builds on internal RAM capacity and startup allowances.

Uses real linker heap bounds on ARM and the linked ESP-IDF allocator tables on
ESP32. These are capacity checks before dynamic allocation, not hardware soak
results. MQTT uses a startup minimum with separate runtime admission; a passing
build does not qualify its maximum TLS/WSS/outbox load. PSRAM, instruction-only
RAM and reserved bootloader arenas never count as internal heap. See
docs/research/firmware_memory_budget.md for the budget policy.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import math
from pathlib import Path
import re
import struct
import sys

SCRIPT_DIR = Path(__file__).resolve().parent if "__file__" in globals() else Path("scripts").resolve()
sys.path.insert(0, str(SCRIPT_DIR))
from firmware_elf import FirmwareElf

SUPPORTED = {"NRF52_PLATFORM", "ESP32_PLATFORM", "RP2040_PLATFORM", "STM32_PLATFORM"}
DISPLAY_HEAP = {
    "": 0, "NullDisplayDriver": 0,
    "SSD1306Display": 4096, "SH1106Display": 4096, "U8g2Display": 4096,
    "SH1107Display": 4096,
    # These drivers render directly or embed their pixel storage in globals.
    "ST7789LCDDisplay": 0, "NV3001BDisplay": 0,
    "GxEPDDisplay": 0, "E213Display": 8192, "E290Display": 8192,
}

# Match MQTTBridge's default worker and its explicit SDK client task/buffers.
# The legacy 24 KiB allowance covers two clients with 512 bytes beyond the known
# stacks/buffers. It is a startup minimum, not a bound on TLS/WSS/outbox memory.
MQTT_STARTUP_ALLOWANCE = 24576
MQTT_WORKER_STACK_BYTES = 8192
MQTT_CLIENT_STACK_BYTES = 6144
MQTT_CLIENT_BUFFER_BYTES = 2 * 896


def integer(defines, name, default):
    value = str(defines.get(name, default)).strip().strip("()")
    value = re.sub(r"[uUlL]+$", "", value)
    try:
        result = int(value, 0)
    except ValueError as error:
        raise ValueError(f"memory budget needs an integer {name}, got {value!r}") from error
    if result < 0:
        raise ValueError(f"negative memory budget input {name}")
    return result


def mqtt_requirements(defines):
    psram = "BOARD_HAS_PSRAM" in defines
    slots = integer(defines, "MQTT_RUNTIME_SLOT_COUNT", 6 if psram else 3)
    if not 1 <= slots <= 6:
        raise ValueError("MQTT_RUNTIME_SLOT_COUNT must be between 1 and 6")
    worker_stack = integer(defines, "MQTT_TASK_STACK_SIZE", MQTT_WORKER_STACK_BYTES)
    if worker_stack == 0:
        raise ValueError("MQTT_TASK_STACK_SIZE must be positive")
    # Reducing slots or stack size cannot lower the existing allowance. Extra
    # slots are lazy and each attempt must pass the production admission guard.
    startup = MQTT_STARTUP_ALLOWANCE + max(0, worker_stack - MQTT_WORKER_STACK_BYTES)
    active = min(slots, 5 if psram else 2)
    # Match the pinned SDK's bounded QoS0 wire-buffer/DMA scratch floor.
    # Larger QoS1 outbox records have a separate per-payload runtime guard.
    publish_contiguous = 4096 if psram else 8000
    potential = startup + max(0, active - 2) * (MQTT_CLIENT_STACK_BYTES + MQTT_CLIENT_BUFFER_BYTES)
    return {
        "budget_scope": "startup minimum with runtime connection admission",
        "startup_allowance_bytes": startup,
        "startup_active_slot_allowance": min(slots, 2),
        "runtime_slot_count": slots,
        "maximum_active_slots": active,
        "maximum_active_slots_without_psram": min(slots, 2),
        "worker_stack_bytes": worker_stack,
        "client_task_stack_bytes": MQTT_CLIENT_STACK_BYTES,
        "client_task_priority": 5,
        "client_rx_tx_buffer_bytes": MQTT_CLIENT_BUFFER_BYTES,
        "maximum_slot_stack_buffer_allowance_bytes": potential,
        "cold_start_allocation_allowance_bytes": 16384,
        "cold_start_dma_admission_free_bytes": 32768,
        "cold_start_dma_admission_contiguous_bytes": max(publish_contiguous, 8192),
        "additional_broker_cold_start_dma_admission_contiguous_bytes": publish_contiguous + 16384,
        "restart_allocation_allowance_bytes": 8192,
        "restart_dma_admission_free_bytes": 24576,
        "restart_dma_admission_contiguous_bytes": max(publish_contiguous, 8192),
        "additional_broker_restart_dma_admission_contiguous_bytes": publish_contiguous + 8192,
        "dma_admission_free_bytes": 16384,
        "dma_admission_contiguous_bytes": publish_contiguous,
        "publish_contiguous_bytes": publish_contiguous,
        "publish_contiguous_without_psram_bytes": 8000,
        "publish_contiguous_with_psram_bytes": 4096,
        # Incoming TLS records are independent of bounded outgoing QoS0 chunks.
        "tls_psram_admission_contiguous_bytes": 16000,
        "additional_broker_cold_start_tls_psram_admission_contiguous_bytes": 16000 + 16384,
        "additional_broker_restart_tls_psram_admission_contiguous_bytes": 16000 + 8192,
        "additional_broker_tls_psram_admission_contiguous_bytes": 16000,
        "tls_internal_admission_free_bytes": 61440,
        "tls_record_allocation_bytes": 17408,
        "additional_broker_cold_start_tls_internal_admission_contiguous_bytes": 8000 + 16384 + 17408,
        "additional_broker_restart_tls_internal_admission_contiguous_bytes": 8000 + 8192 + 17408,
        "tls_internal_admission_contiguous_bytes": 17408,
        "additional_broker_tls_internal_admission_contiguous_bytes": 8000 + 17408,
        "maximum_runtime_load_qualified": False,
        "physical_validation_performed": False,
        "limitations": "Maximum TLS/WSS/outbox workload is not covered by the startup allowance; "
                       "runtime free DMA heap and fragmentation must satisfy connection admission; "
                       "additional brokers reserve publication headroom beside startup allocations.",
    }


def wio_tracker_l2_display_heap(defines):
    # Both LGFXDisplay::begin()'s internal canvas and Wio's concrete begin()
    # must fit. The latter requests PSRAM, but LovyanGFX 1.2.30 explicitly
    # falls back to internal DMA memory when that allocation fails.
    zoom_text = str(defines.get("UI_ZOOM", 1)).strip().strip("()")
    zoom_text = re.sub(r"[fFlL]$", "", zoom_text)
    try:
        zoom = float(zoom_text)
    except ValueError as error:
        raise ValueError(f"memory budget needs a numeric UI_ZOOM, got {zoom_text!r}") from error
    if not math.isfinite(zoom) or zoom <= 0:
        raise ValueError("Wio Tracker L2 UI_ZOOM must be finite and positive")
    if integer(defines, "UI_COORD_SCALE", 1) == 0:
        raise ValueError("Wio Tracker L2 UI_COORD_SCALE must be positive")
    depth = integer(defines, "UI_BUFFER_COLOR_DEPTH", 8)
    if depth not in (1, 2, 4, 8, 16, 24, 32):
        raise ValueError("unsupported Wio Tracker L2 UI_BUFFER_COLOR_DEPTH")
    # The base constructor divides physical dimensions by zoom*coordinate
    # scale; its render path multiplies by coordinate scale again. Rounding
    # upward bounds both that canvas and Wio's fixed-8bpp logical sprite.
    width = math.ceil(320 / zoom)
    height = math.ceil(240 / zoom)
    row_bytes = (width * max(8, depth) + 7) // 8
    # Include the sprite's extra trailing pixel, up to a 256-entry RGB888
    # palette, alignment and allocation metadata, even with working PSRAM.
    return row_bytes * height + 1024


def st7789_display_heap(defines):
    # Match ST7789Display's constructor branches and ST7789Spi's byte-page
    # geometry, including the partial last page on the T114 and T190 panels.
    if "HELTEC_VISION_MASTER_T190" in defines:
        width, height = 320, 170
    elif "THINKNODE_M9" in defines:
        width, height = 320, 240
    else:
        width, height = 240, 135
    buffers = (1 if "OLEDDISPLAY_REDUCE_MEMORY" in defines
               and "OLEDDISPLAY_DOUBLE_BUFFER" not in defines else 2)
    # OLEDDisplay mallocs the persistent front/back buffers. ST7789Spi also
    # mallocs one RGB565 scanline, freed before allocating the next line.
    # The global driver is already linked; allocator overhead remains covered
    # by the separate allocation/transient margin. Auto-detection must budget
    # a present panel even when a particular board starts without one.
    return width * ((height + 7) // 8) * buffers + width * 2


def requirements(platform, defines, target):
    if platform not in SUPPORTED:
        raise ValueError(f"no memory policy for {platform}")
    qualified_repeater = integer(defines, "MESH_CLIENT_REPEATER_ONLY", 0) != 0
    repeater = qualified_repeater or "repeater" in target.lower()
    require_psram = integer(defines, "MESH_REPEATER_REQUIRE_PSRAM", 0)
    if require_psram not in (0, 1):
        raise ValueError("MESH_REPEATER_REQUIRE_PSRAM must be 0 or 1")
    if require_psram:
        tables_default = int(platform == "ESP32_PLATFORM" and qualified_repeater
                             and integer(defines, "CONFIG_IDF_TARGET_ESP32S3", 0)
                             and "BOARD_HAS_PSRAM" in defines)
        if (platform != "ESP32_PLATFORM" or not qualified_repeater
                or "BOARD_HAS_PSRAM" not in defines
                or not integer(defines, "CONFIG_IDF_TARGET_ESP32S3", 0)
                or integer(defines, "MESH_REPEATER_PSRAM_TABLES", tables_default) != 1
                or ("CONFIG_SPIRAM_USE_MALLOC" in defines
                    and not integer(defines, "CONFIG_SPIRAM_USE_MALLOC", 0))):
            raise ValueError("MESH_REPEATER_REQUIRE_PSRAM needs ESP32-S3 repeater PSRAM tables")
    companion = not qualified_repeater and bool(re.search(r"companion|comp_radio|comp_.*radio", target, re.I))
    full = "COMPANION_RADIO_FULL" in defines or "companion_radio_full" in target.lower()
    display = str(defines.get("DISPLAY_CLASS", "")).strip('"')
    if display == "SCIndicatorDisplay":
        # Largest supported runtime canvas is 480 square at four bits/pixel;
        # scanout is separately allocated in PSRAM, never included here.
        depth = integer(defines, "UI_BUFFER_COLOR_DEPTH", 8)
        pixels = 480 * 480 if "INDICATOR_TRANSPORT_RENDER_PROFILE" in defines else 320 * 320
        display_heap = (pixels * depth + 7) // 8 + 1024
        if "INDICATOR_DEFER_BOOT_FONT" in defines:
            # Local UART font task: 4 KiB stack plus task, UART and queue state.
            display_heap += 6144
    elif display == "WioL1Display":
        if platform != "NRF52_PLATFORM" or not integer(defines, "WIO_L1_DISPLAY_UNIFIED", 0):
            raise ValueError("unified Wio L1 display budget requires nRF52 and its unified recipe")
        # The two drivers share one static placement buffer, counted in the
        # linked ELF. Only the selected OLED allocates a framebuffer/adapter;
        # e-paper pixel storage lives inside that same static placement buffer.
        # Retain the existing nRF52 OLED allowance, even on headless boots.
        display_heap = DISPLAY_HEAP["SH1106Display"]
    elif display == "WioTrackerL2Display":
        if platform != "ESP32_PLATFORM":
            raise ValueError("Wio Tracker L2 display budget requires ESP32")
        display_heap = wio_tracker_l2_display_heap(defines)
    elif display == "HeltecV4Display":
        if platform != "ESP32_PLATFORM" or not integer(defines, "HELTEC_V4_DISPLAY_UNIFIED", 0):
            raise ValueError("unified Heltec V4 display budget requires ESP32 and its unified recipe")
        # Both backend objects and the private TwoWire instance are linked
        # globals. The OLED nevertheless retains its one 1024-byte framebuffer
        # after a live switch to TFT. The source assertion conservatively bounds
        # the complete wrapper plus that allocation and allocator metadata to
        # 2 KiB. TFT draws directly; it allocates no RGB framebuffer/canvas.
        display_heap = 2048
    elif display == "ST7789Display":
        display_heap = st7789_display_heap(defines)
    elif display == "ST7735Display":
        depth = integer(defines, "ST7735_BUFFER_COLOR_DEPTH", 16)
        if depth not in (4, 8, 16):
            raise ValueError("ST7735_BUFFER_COLOR_DEPTH must be 4, 8 or 16")
        # TFT_eSprite adds one trailing pixel. The indexed and RGB332 paths
        # bound the sprite, palette and allocator metadata to
        # 1 KiB. The 320-byte wire scanline lives on the unchanged loop stack;
        # the existing transient allowance remains additive.
        display_heap = 160 * 80 * depth // 8 + (2 if depth == 16 else 1)
        if depth < 16:
            display_heap += 1024
    elif display in DISPLAY_HEAP:
        display_heap = DISPLAY_HEAP[display]
    else:
        raise ValueError(f"add a runtime allocation budget for display {display!r}")
    parts = {}
    external_parts = {}
    if integer(defines, "CARDPUTER_ADV_UI", 0):
        if platform != "ESP32_PLATFORM" or not companion:
            raise ValueError("Cardputer UI budget requires an ESP32 Companion")
        # LovyanGFX renders directly to the panel, without a full RGB canvas.
        # One loaded VLW font retains five metadata arrays (9 bytes/glyph),
        # at most 716 glyphs. Old font metadata is freed on a text-size change.
        parts["cardputer_font_metadata"] = 8192
        # The source bounds all twelve screen/page objects to 8 KiB. Retain
        # another 4 KiB for their bounded strings and allocation metadata.
        parts["cardputer_ui_objects_and_strings"] = 12288
        # Two optional keyboard layouts, each with at most 32 unique masks,
        # plus one replacement candidate and allocation metadata (< 22 KiB).
        parts["cardputer_keyboard_layouts"] = 22528
        # Private I2C, optional SD, direct SPI DMA/driver state and I2S audio
        # coexist with the UI. Keep this additive to existing core reserves.
        parts["cardputer_io_drivers"] = 16384
    if display == "WioTrackerL2Display":
        # The pinned LGFX QSPI bus has two DMA flip buffers. RGB565 conversion
        # requests at most 2048 bytes each (2304 for RGB888); shrinking can
        # briefly retain a third. Reserve 16 KiB for those, queued descriptors
        # (up to 320 rows, including overlap while growing) and SDK bus/touch
        # driver metadata. These allocations coexist with the UI sprite.
        parts["display_dma_and_bus"] = 16384
    if display == "HeltecV4Display":
        # Pinned Arduino-ESP32 2.x: the private I2C controller owns two bounded
        # 128-byte buffers, HAL/IDF locks, master state and transient command
        # links. Switching to TFT can retain its SPI/parameter mutexes while
        # the OLED framebuffer remains allocated. Reserve those SDK/bus owners
        # together, even on a headless/off boot: a saved runtime choice can
        # activate either panel later. Keep core/transient margins unchanged.
        parts["display_i2c_spi_and_probe"] = 4096
    mqtt = None
    combined_rak_ethernet = "RAK4631_COMBINED_ETHERNET" in defines
    cooperative_rak_ethernet = not companion and (combined_rak_ethernet or (
        "OTA_RAK15002_SD_STORE" in defines and "ETHERNET_ENABLED" in defines))
    companion_rak_ethernet = (platform == "NRF52_PLATFORM" and companion
        and "ETHERNET_ENABLED" in defines and ("ETHERNET_USE_RAK13800" in defines
            or {"OTA_RAK15002_SD_STORE", "RAK_4631"}.issubset(defines)))
    if combined_rak_ethernet and (platform != "NRF52_PLATFORM"
                                 or not {"RAK_4631", "ETHERNET_ENABLED", "OTA_RAK_AUTO_STORE"}.issubset(defines)):
        raise ValueError("combined RAK Ethernet budget requires RAK4631 adaptive nRF52 storage")
    if platform in {"ESP32_PLATFORM", "NRF52_PLATFORM"} and display == "SSD1306Display":
        # The fixed 128x64 driver allocates one 1024-byte framebuffer and
        # reuses it after power cycling. Its linked source assertion binds
        # framebuffer + complete driver object + allocator overhead to 2 KiB.
        # The driver is already linked as a global (124 bytes on ESP32), so
        # including it again retains a conservative allocation bound. Other
        # display drivers and ordinary non-ESP32 policies are unchanged.
        display_heap = 2048
    if platform == "ESP32_PLATFORM" and display == "SH1106Display":
        # Fixed 128x64 monochrome geometry: one reusable 1024-byte buffer and
        # one BusIO adapter. The local subclass retires the previous adapter
        # before begin/retry; source assertions bound the complete display,
        # adapter and allocation metadata together, without touching reserves.
        display_heap = 2048
    if platform == "NRF52_PLATFORM":
        parts["loop_and_callback_stacks"] = integer(defines, "MESH_NRF52_LOOP_STACK_WORDS", 2048) * 4 + 3072
        parts["core_usb_filesystems_sensors"] = 12288
        if (integer(defines, "MESH_SOLARXIAO_POWER", 0)
                and integer(defines, "MESH_ENABLE_TELEMETRY_HISTORY", 1)):
            # History reserves native channels before Auto detection. Its
            # 16-channel ceiling includes native and optional monitors, not
            # 16 optional channels plus four native ones. Bind these values
            # to the real ExternalVoltageHistory allocation in the host test.
            # Retain the existing core allowance and add allocator overhead.
            parts["solarxiao_voltage_history"] = 16 * 360 + 32
        if "OTA_RAK15002_SD_STORE" in defines:
            # New optional RAK SD allocates one SdFs volume and separate
            # staging/archive FsFile handles lazily; production bounds the
            # complete objects plus allocation metadata to this allowance.
            parts["sd_fat_volume_and_files"] = 2048
            if full and integer(defines, "OTA_TARGET_NAME_FRONT_CODED", 0):
                # RAK Full uses larger independent Zopfli chunks for its
                # complete name index, with a rare, freed-on-return heap
                # lookup buffer instead of increasing the loop stack.
                parts["ota_target_name_lookup"] = 4096 + 16
        if (full and target.lower() in ("rak_wismesh_tag_companion_radio_full",
                                        "rak_wismesh_tag_companion_radio_usb")
                and integer(defines, "OTA_TARGET_NAME_FRONT_CODED", 0)
                and integer(defines, "OTA_TARGET_NAME_FINGERPRINTS", 0)):
            parts["ota_target_name_lookup"] = 4096 + 16
        if "BLE_PIN_CODE" in defines or "WITH_BLE_BRIDGE" in defines:
            parts["bluetooth_worker_stacks"] = 5920
        if cooperative_rak_ethernet and "WITH_RS232_BRIDGE" in defines:
            # The bridge owns a packet/ACK duplicate table, RX/TX frames and
            # heartbeat state. The source assertion bounds the complete object
            # to 2816 bytes; retain room for allocation metadata and the UART TX semaphore.
            # UART RX/TX arrays are embedded in the already-linked globals.
            parts["uart_bridge_and_driver"] = 3072
    elif platform == "ESP32_PLATFORM":
        parts["core_tasks_usb_filesystems"] = 24576
        # The shared Companion joins and deletes ScanWorker before acquiring
        # the OTA queue and won't restart it while borrowed. Only those builds
        # can reuse the larger 8192-byte ota_source_scratch allowance below.
        shares_ota = companion and "OTA_SHARED_COMPANION_QUEUE" in defines and "ENABLE_OTA" in defines
        if (integer(defines, "MESH_ENABLE_FHSS", 0) and not shares_ota
                and not integer(defines, "MESH_FHSS_COOPERATIVE_STORAGE", 0)):
            # 5120-byte internal stack, TCB, semaphore and allocator overhead.
            parts["fhss_storage_worker"] = 6144
        if integer(defines, "MESH_CONTACT_CACHE", 0):
            # The new explicit cache opt-in retains a contact-path reader:
            # allow 4096 bytes of stdio buffering plus 2048 for its File/VFS
            # objects and allocator overhead, beyond the common allowances.
            # Automatic Full defaults keep their existing policy unchanged.
            parts["contact_cache_reader"] = 6144
        # MQTT joins with saved runtime credentials even without a compiled SSID
        # or OTA seeder. Count its mandatory WiFi stack once with other WiFi uses.
        wifi = 49152 if any(name in defines for name in (
            "WIFI_SSID", "WIFI_OTA_SEEDER", "WITH_MQTT_BRIDGE", "WITH_UDP_BRIDGE")) else 0
        ble = 32768 if "BLE_PIN_CODE" in defines or "WITH_BLE_BRIDGE" in defines else 0
        parts["wireless_stacks"] = max(wifi, ble) if "COMPANION_EXCLUSIVE_WIFI_BLE" in defines else wifi + ble
        if "NETWORK_PREFER_ETHERNET" in defines:
            # In addition to STA. Allow the IDF MAC RX task (2 KiB), frame
            # buffers, SPI DMA descriptors, PHY, netif, DHCP and driver state.
            parts["spi_ethernet"] = 12 * 1024
        if "WITH_MQTT_BRIDGE" in defines:
            mqtt = mqtt_requirements(defines)
            parts["mqtt_startup_allowance"] = mqtt["startup_allowance_bytes"]
        if "WITH_UDP_BRIDGE" in defines:
            # Lazy object plus one bounded raw UDP socket. Count the enabled
            # service alongside MQTT/UART even though fresh installs default off.
            # UDPBridge.cpp enforces the matching 3072-byte object boundary.
            parts["udp_bridge_and_socket"] = 3072 + 2048
        if "WITH_RS232_BRIDGE" in defines:
            # The UART bridge is allocated on enable, alongside WiFi/MQTT.
            # RS232Bridge.cpp bounds its object to 2816 bytes. Reserve 3072
            # including allocation metadata, plus the unchanged 4 KiB for
            # the SDK UART task, buffers and allocator overhead.
            parts["uart_bridge_and_driver"] = 3072 + 4096
        if "ENABLE_OTA" in defines:
            # Existing own-image/manual-source allowance is independent of
            # the generic folder leaf/output buffers counted below.
            parts["ota_source_scratch"] = 8192
        if ("WEBCONFIG_DISABLED" not in defines
                and ((companion and "WIFI_SSID" in defines)
                     or (not companion and "ADMIN_PASSWORD" in defines))):
            parts["browser_terminal_session"] = 2048
            if "BOARD_HAS_PSRAM" not in defines:
                # Larger replies grow on demand only while preserving 32 KiB
                # of free internal heap, and shrink after the browser reads.
                initial = integer(defines, "MESH_TERMINAL_INITIAL_OUTPUT_CAPACITY", 4096)
                if initial < 512 or initial > 32768 or initial & (initial - 1):
                    raise ValueError("invalid terminal initial output capacity")
                parts["browser_terminal_scrollback"] = initial
            if "room_server" in target.lower():
                # The mailbox is exclusive to Room Server callbacks. JSON's
                # real allocator cap and one decoded maximum article coexist;
                # ordinary HTTP bodies/responses use the transient margin.
                parts["room_browser_mailbox"] = 6656 + 16
                parts["room_browser_request_workspace"] = 8192 + 2048 + 16
        if repeater:
            # Match MyMesh's platform defaults. The post-hook supplies the
            # MCU-specific classic ESP32 default before sdkconfig is included.
            default_recent = integer(defines, "MESH_RAM_DEFAULT_RECENT_REPEATERS",
                                     256 if "CONFIG_IDF_TARGET_ESP32" in defines else 2048)
            count = integer(defines, "MAX_RECENT_REPEATERS", default_recent)
            if not integer(defines, "MESH_ENABLE_RECENT_REPEATERS", 1):
                count = integer(defines, "MAX_RECENT_REPEATERS", 0)
            if integer(defines, "MESH_RECENT_REPEATERS_RTC_SLOW", 0):
                if (platform != "ESP32_PLATFORM" or "LILYGO_TLORA" not in defines
                        or not integer(defines, "CONFIG_IDF_TARGET_ESP32", 0)
                        or not integer(defines, "MESHCORE_EXPANDED_PARTITION_PROFILE", 0)
                        or integer(defines, "FLOOD_ADVERT_RTC_SLOW_SLOTS", 0)
                        or count * 9 > 4096):
                    raise ValueError("unqualified RTC recent history")
            else:
                parts["neighbor_history"] = count * 9 + (16 if count else 0)
    else:
        parts["core_filesystems_sensors"] = 8192
    if (platform in {"ESP32_PLATFORM", "NRF52_PLATFORM"}
            and not integer(defines, "MESH_PRIMARY_ESPNOW", 0)
            and integer(defines, "MESH_ENABLE_HOST_KISS",
                        integer(defines, "COMPANION_RADIO_FULL", 0))):
        # Full raw KISS is lazy but can coexist with every normal-role owner.
        # Its two RX/output frames, two host TX frames and framing state live
        # in one Codec allocation; its source assertion retains allocator
        # headroom within 2 KiB. Socket/WiFi objects retain their existing
        # network allowance. This never replaces the transient margin.
        parts["host_kiss_codec"] = 2048
    # Packet bytes plus queue tables and allocation overhead at startup. ESP32
    # pool growth is optional and its allocator protects the wireless reserve.
    # The LR2021 PRAM
    # scanner retains extra receive metadata per packet. Its infrastructure
    # roles allocate 32 packets; the MQTT observer also allocates a fourth
    # queue and a 32-entry age table. Budget the larger case for every
    # scanner role: 32 * 336-byte Packet bound + 4 * 32 * (4+1+4) queue
    # bytes + 32 * 8 age bytes + 124-byte manager + 46 * 16 allocation
    # overhead = 13,020 bytes, rounded up. This does not use transient margin
    # or assume packet allocations go to PSRAM.
    scanner = integer(defines, "MESH_W12_PRAM_EXPERIMENT", 0) != 0
    scanner_infrastructure = scanner and not companion and (
        repeater or bool(re.search(r"room_server|sensor", target, re.I)))
    # Companions allocate 16 Packets and three queues. The same bound gives
    # 16 * 336 + 3 * 16 * (4+1+4) + 124 + 26 * 16 = 6348 bytes.
    parts["radio_packet_pool"] = (13056 if scanner_infrastructure else
                                  6400 if scanner and companion else
                                  5120 if companion else 10240)
    if platform == "ESP32_PLATFORM" and "HELTEC_LORA_V4" in defines and not companion:
        # For N packets budget N * (304 packet + 4 * 9 queue + 8 age),
        # 124 manager bytes, and (N + 14) * 16 bytes of allocation overhead.
        # Round up and charge the entire pool to internal heap.
        if repeater:
            parts["radio_packet_pool"] = 18432  # 48 packets
        elif "room_server" in target.lower():
            parts["radio_packet_pool"] = 13824  # 36 packets
    if platform == "ESP32_PLATFORM":
        # Queue ownership flags and the expansion pointer, limit, and state.
        parts["packet_pool_growth_state"] = 32
    # These tables moved out of .bss, so linker heap bounds now include their
    # space. Count it as startup allocation instead; C++ assertions bind the
    # per-entry bounds to the production structures.
    if qualified_repeater or re.search(r"repeater|room_server|sensor", target, re.I) or "COMPANION_MESH_CLOCK_SYNC" in defines:
        client_bytes = 284 if integer(defines, "MESH_CLIENT_REPEATER_ONLY", 0) else 320
        parts["client_table"] = integer(defines, "MAX_CLIENTS", 32) * client_bytes + 16
    if repeater:
        engine = integer(defines, "MESH_ENABLE_FLOOD_RULE_ENGINE", int(platform != "STM32_PLATFORM"))
        slots = integer(defines, "FLOOD_PACKET_FILTER_SLOTS", 63 if engine else 16)
        parts["flood_filter_table"] = slots * (300 if engine else 40) + 16
        if "PORTABLE_MQTT_OBSERVER" not in defines and integer(defines, "MESH_ENABLE_FLOOD_RULE_ACTIVITY", 1):
            parts["flood_rule_activity"] = 7 * (slots + 2) * 4 + 16
        psram_tables_default = int(platform == "ESP32_PLATFORM" and qualified_repeater
                                   and integer(defines, "CONFIG_IDF_TARGET_ESP32S3", 0)
                                   and "BOARD_HAS_PSRAM" in defines)
        if platform == "ESP32_PLATFORM" and integer(
                defines, "MESH_REPEATER_PSRAM_TABLES", psram_tables_default):
            # Ordinary builds retain the complete internal fallback allowance.
            # Required-PSRAM builds allocate these same capacities externally
            # before radio startup and fail closed instead of falling back.
            scopes = integer(defines, "FLOOD_CHANNEL_SCOPE_SLOTS",
                             31 if "CONFIG_IDF_TARGET_ESP32" in defines else 255)
            required = integer(defines, "FLOOD_CHANNEL_SCOPE_REQUIRE_SLOTS", scopes)
            direct = integer(defines, "FLOOD_CHANNEL_DIRECT_SCOPE_SLOTS",
                             min(scopes, integer(defines, "MAX_REGION_ENTRIES", 32)))
            scope_bytes = scopes * 36 + required * 34 + direct * 32 + 2 + 16
            if require_psram:
                external_parts["repeater_scope_storage"] = scope_bytes
            else:
                parts["repeater_scope_storage_fallback"] = scope_bytes
            if ("PORTABLE_MQTT_OBSERVER" not in defines
                    and not integer(defines, "FLOOD_ADVERT_IRAM_WORD_STORAGE", 0)
                    and not integer(defines, "FLOOD_ADVERT_RTC_FAST_SLOTS", 0)
                    and not integer(defines, "FLOOD_ADVERT_RTC_SLOW_SLOTS", 0)):
                advert_bytes = integer(defines, "FLOOD_ADVERT_SOURCE_SLOTS", 128) * 140 + 16
                if require_psram:
                    external_parts["repeater_advert_storage"] = advert_bytes
                else:
                    parts["repeater_advert_storage_fallback"] = advert_bytes
    if "room_server" in target.lower() and integer(
            defines, "MESH_ENABLE_ROOM_FLOOD_RULE_ENGINE", int(platform == "ESP32_PLATFORM")):
        # FloodRuleEngine keeps all 31 persisted rules in one startup heap
        # allocation. Its C++ assertion pins Entry to the budgeted 332 bytes.
        parts["room_flood_rule_table"] = 31 * 332 + 16
        parts["flood_rule_activity"] = 7 * (31 + 2) * 4 + 16
    if "ENABLE_OTA" in defines and "OTA_HEAP_CONTEXT" in defines:
        parts["ota_context"] = 16384 + 16
    if "ENABLE_OTA" in defines:
        # Charge active-operation buffers unless they live inside a
        # statically verified queue loan already counted by the linker.
        # Legacy sources cache every leaf. Qualified sources instead retain a
        # bounded grouped-proof workspace (including getter fragments), with
        # sizeof enforced by the production SourceMerkleProof assertion.
        # Both paths can overlap self-serving/fetching and one output block.
        leaf_limit = integer(defines, "OTA_PROOFGEN_SCRATCH",
                             16384 if platform == "ESP32_PLATFORM" else
                             8192 if "OTA_SD_STORE" in defines else 4096)
        bounded_default = (((platform == "ESP32_PLATFORM" and "COMPANION_RADIO_FULL" in defines
                             and "BOARD_HAS_PSRAM" not in defines)
                            or (platform in {"ESP32_PLATFORM", "NRF52_PLATFORM"} and qualified_repeater))
                           and 4 <= leaf_limit <= 16384)
        bounded = integer(defines, "OTA_BOUNDED_SOURCE_PROOFS", int(bounded_default))
        if bounded not in (0, 1):
            raise ValueError("OTA_BOUNDED_SOURCE_PROOFS must be 0 or 1")
        if bounded:
            if not 4 <= leaf_limit <= 16384:
                raise ValueError("bounded source proofs require a 4..16384-byte leaf limit")
            leaf_limit = 1536
        block_size = integer(defines, "OTA_MAX_BLOCK", 2048)
        queue_buffers = integer(defines, "OTA_QUEUE_SOURCE_BUFFERS", 0)
        if queue_buffers not in (0, 1):
            raise ValueError("OTA_QUEUE_SOURCE_BUFFERS must be 0 or 1")
        if queue_buffers:
            if not (platform == "ESP32_PLATFORM" and companion and shares_ota and bounded
                    and "COMPANION_RADIO_FULL" in defines and "OTA_SEEDER_ONLY" in defines):
                raise ValueError("queue source buffers require a bounded Full Companion OTA loan")
            # Both arrays are members of the queue's placement-constructed
            # context. The whole union has already been charged in the ELF.
            parts["ota_generic_source_buffers"] = 0
        else:
            parts["ota_generic_source_buffers"] = leaf_limit + block_size + 32
    # Match OtaDeflateConfig.h's compile eligibility and build-role override.
    # Adaptive RAK may qualify only at runtime; reserve its worst eligible case.
    # The shared role hook qualifies sources, not environment names. An
    # infrastructure recipe can inherit a Companion-named custom environment.
    device_deflate = ("ENABLE_OTA" in defines and "OTA_SEEDER_ONLY" not in defines
                      and integer(defines, "MESHCORE_OTA_DEVICE_DEFLATE", 0) != 0
                      and (platform == "ESP32_PLATFORM" or
                           (platform == "NRF52_PLATFORM" and any(name in defines for name in
                            ("OTA_QSPI_STORE", "OTA_SD_STORE", "OTA_RAK_AUTO_STORE")))))
    tracker_slots = platform == "NRF52_PLATFORM" and "ENABLE_OTA" in defines and any(
        flag in defines for flag in ("MOTA_T1000_MANUAL_SLOTS", "MOTA_X1_LFS_SLOTS"))
    external_slots = (platform == "NRF52_PLATFORM" and "ENABLE_OTA" in defines
                      and ("OTA_SEEDER_ONLY" not in defines or "MOTA_MANUAL_COMPANION_SLOTS" in defines)
                      and any(name in defines for name in ("OTA_QSPI_STORE", "OTA_SD_STORE")))
    if device_deflate or tracker_slots or external_slots:
        hash_bits = integer(defines, "MESHCORE_OTA_DEFLATE_HASH_BITS", 10 if tracker_slots else 9)
        if not 7 <= hash_bits <= 10:
            raise ValueError("device DEFLATE hash must have 128..1024 entries")
        # The encoder uses input offsets, not pointers: sizeof(uint16_t) per
        # bucket on every platform. This allocation is freed before radio TX.
        parts["ota_encoder_workspace"] = (1 << hash_bits) * 2 + 16
        # Synchronous snapshots reuse the clean QSPI page or the adaptive
        # RAK or Tower store's inactive flash buffers in SD mode.
        # Standalone SD stores and streaming uploads still need a heap buffer.
        shared_sd = ({"OTA_RAK_AUTO_STORE", "OTA_RAK15002_SD_STORE", "OTA_SD_STORE"}.issubset(defines)
                     and "OTA_SEEDER_ONLY" not in defines and "OTA_TOWER_AUTO_STORE" not in defines)
        shared_sd |= ({"OTA_TOWER_AUTO_STORE", "OTA_HYBRID_RAM_STORE", "OTA_SD_STORE"}.issubset(defines)
                      and "MOTA_BOOT_SLOT_UPLOAD_SUPPORTED" not in defines
                      and "OTA_SEEDER_ONLY" not in defines and "COMPANION_RADIO_FULL" not in defines)
        sd_store = any(name in defines for name in ("OTA_SD_STORE", "OTA_RAK15002_SD_STORE", "OTA_TOWER_AUTO_STORE"))
        slot_heap = external_slots and ("COMPANION_RADIO_FULL" in defines or (sd_store and not shared_sd))
        if slot_heap or (tracker_slots and "MOTA_X1_LFS_SLOTS" in defines):
            # Streaming encodes one plain block and one framed block concurrently.
            parts["ota_slot_buffer"] = 2 * 2048 + 2 + 16
        elif tracker_slots:
            # Encoding also owns a 2 KiB output block. Readback instead owns
            # a 4 KiB buffer after the hash table and output block are freed.
            parts["ota_slot_buffer"] = max(2048 + 16, 4096 + 16 - parts["ota_encoder_workspace"])
    if platform == "NRF52_PLATFORM" and "MESHCORE_WHOLE_BANKS" in defines:
        # The Companion streams the initial guest in literal blocks. Its
        # BankSetup owns one shared page, the allocation map and hash state.
        # Runtime compression is done on reset, outside the application.
        parts.pop("ota_encoder_workspace", None)
        parts["ota_slot_buffer"] = 7168
    if ("ENABLE_OTA" in defines and platform == "NRF52_PLATFORM"
            and "OTA_SEEDER_ONLY" not in defines and any(name in defines for name in (
                "OTA_QSPI_STORE", "OTA_SD_STORE", "OTA_RAK_AUTO_STORE", "OTA_TOWER_AUTO_STORE"))):
        # Own-image leaves/output also exist without a device encoder. The
        # running nRF52840 app is <1 MiB: <=512 2-KiB leaves. Compression needs
        # one block; raw diagnostic serving retains a leaf-sized output.
        parts["ota_self_source_scratch"] = 2 * 2048 + 2 * 16
    if companion_rak_ethernet:
        words = integer(defines, "RAK4631_ETHERNET_TASK_STACK_WORDS", 1024)
        if not 1024 <= words <= 65535:
            raise ValueError("RAK Companion Ethernet task requires 1024..65535 stack words")
        # Companion retains its existing statically allocated frame queue.
        # Its worker can coexist with USB/BLE folder-source buffers, so this
        # stack and TCB allowance is additive, never an exclusive OTA maximum.
        # The source bounds StaticTask_t plus allocator metadata to 256 bytes.
        parts["ethernet_companion_worker"] = words * 4 + 256
    if cooperative_rak_ethernet:
        words = integer(defines, "RAK4631_ETHERNET_TASK_STACK_WORDS", 1024)
        if words < 1024:
            raise ValueError("combined RAK Ethernet task requires at least 1024 stack words")
        tx_capacity = integer(defines, "ETHERNET_CLI_TX_BUFFER_BYTES", 512)
        if not 512 <= tx_capacity <= 2048:
            raise ValueError("combined RAK Ethernet TX queue requires 512..2048 bytes")
        # Ethernet owns the shared bus only after rejecting live/pinned OTA
        # sessions and freeing the external self-source buffers. While it owns
        # that bus, OTA encoder/self-source entry points refuse allocation.
        # On shutdown the main loop deletes the parked worker synchronously
        # and frees its TX queue before releasing ownership, so its stack
        # cannot await idle cleanup
        # while external OTA workspaces are allocated again.
        # UART can remain enabled in either mode, so its budget stays above.
        # The library's function-static DHCP object and SPI/socket globals are
        # already present in the linked image. The bounded TCP TX queue is
        # allocated only while Ethernet is enabled; reserve its capacity plus
        # 64 bytes for allocator overhead alongside the worker stack and TCB.
        external_ota = sum(parts.pop(name, 0) for name in (
            "ota_encoder_workspace", "ota_self_source_scratch", "ota_generic_source_buffers"))
        parts["ethernet_or_external_ota_workspaces"] = max(words * 4 + 256 + tx_capacity + 64,
                                                        external_ota)
    if display and display != "NullDisplayDriver":
        parts["display_pixels_and_driver"] = display_heap
        pocket_gui = ("HELTEC_MESH_POCKET" in defines and "COMPANION_RADIO_FULL" in defines
                      and integer(defines, "UI_POCKET_GUI", 1) != 0)
        screen_budget = integer(defines, "MESH_COMPANION_SCREEN_STARTUP_BYTES", 12288 if pocket_gui else 0)
        if companion and screen_budget:
            # A target using this override has a source-side static assertion
            # that covers its concrete startup screens and allocator overhead.
            parts["screen_objects_and_history"] = screen_budget
        else:
            parts["screen_objects_and_history"] = 8192 if companion else 2048
        if companion:
            # ui-new retains 32 previews in one heap allocation. The baseline
            # covers 78 bytes per message; budget larger buffers explicitly,
            # including worst-case 8-byte Entry alignment.
            small_display = display in {
                "SSD1306Display", "SH1106Display", "ST7735Display", "U8g2Display",
                "HeltecV4Display",
            }
            small_font = integer(defines, "UI_SMALL_MESSAGE_FONT", int(small_display))
            default_preview = 161 if small_font else 78
            extra = max(0, integer(defines, "UI_MSG_PREVIEW_SIZE", default_preview) - 78)
            if extra and not screen_budget:
                parts["expanded_message_previews"] = 32 * ((extra + 7) // 8) * 8
    parts["allocation_and_transient_margin"] = 16384 if platform == "ESP32_PLATFORM" else 4096
    required = sum(parts.values())
    if platform == "NRF52_PLATFORM" and full and display == "ST7735Display":
        required = max(required, 73728)
    # A new profile may increase this budget; it cannot override it downward.
    required = max(required, integer(defines, "MESH_MIN_RUNTIME_HEAP", 0))
    largest = max(display_heap, parts["radio_packet_pool"], 8192 if platform == "ESP32_PLATFORM" else 0)
    if "expanded_message_previews" in parts:
        largest = max(largest, 8192 + parts["expanded_message_previews"])
    for name in ("client_table", "flood_filter_table", "room_flood_rule_table", "neighbor_history",
                 "repeater_scope_storage_fallback", "repeater_advert_storage_fallback",
                 "solarxiao_voltage_history",
                 "ota_context", "screen_objects_and_history", "ota_encoder_workspace", "ota_slot_buffer",
                 "ota_generic_source_buffers", "ethernet_or_external_ota_workspaces", "ota_target_name_lookup",
                 "ethernet_companion_worker", "host_kiss_codec"):
        largest = max(largest, parts.get(name, 0))
    if "room_browser_mailbox" in parts:
        largest = max(largest, 8192, parts["room_browser_mailbox"])
    if mqtt:
        largest = max(largest, mqtt["worker_stack_bytes"], mqtt["client_task_stack_bytes"])
    result = {"required_heap_bytes": required, "required_contiguous_bytes": largest,
              "components": parts, "display": display, "full_companion": full}
    if require_psram:
        result["external_memory"] = {
            "required_heap_bytes": sum(external_parts.values()),
            "required_contiguous_bytes": max(external_parts.values()),
            "components": external_parts,
            "enforced_before_radio_startup": True,
            "internal_fallback": False,
            "capacity_verified_at_build": False,
        }
    if mqtt:
        result["mqtt"] = mqtt
    return result


def subtract_regions(regions, reserved):
    result = list(regions)
    for lower, upper in reserved:
        if lower > upper:
            raise ValueError("reversed reserved memory range")
        lower, upper = lower & ~3, (upper + 3) & ~3
        next_regions = []
        for start, end, kind in result:
            if upper <= start or lower >= end:
                next_regions.append((start, end, kind))
            else:
                if start < lower:
                    next_regions.append((start, lower, kind))
                if upper < end:
                    next_regions.append((upper, end, kind))
        result = next_regions
    merged = []
    for start, end, kind in sorted(result):
        if end - start <= 16:
            continue
        if merged and start < merged[-1][1]:
            raise ValueError("overlapping internal heap regions")
        if merged and start == merged[-1][1] and kind == merged[-1][2]:
            merged[-1] = (merged[-1][0], end, kind)
        else:
            merged.append((start, end, kind))
    return merged


def esp32_heap_regions(elf, mcu):
    count = elf.words("soc_memory_region_count")[0]
    size = elf.symbols["soc_memory_regions"][1]
    if not count or count > 256 or size % count:
        raise ValueError("invalid ESP-IDF memory-region table")
    stride = size // count
    if stride not in (16, 20):
        raise ValueError(f"unsupported ESP-IDF memory-region ABI ({stride} bytes)")
    # IDF 4 puts startup_stack/alias flags in each type; current IDF 5 puts
    # startup_stack in each region. Read the actual linked ABI and capabilities.
    type_stride = 20 if stride == 16 else 16
    type_size = elf.symbols["soc_memory_types"][1]
    if not type_size or type_size % type_stride:
        raise ValueError("unsupported ESP-IDF memory-type ABI")
    types = []
    for i in range(type_size // type_stride):
        row = elf.read(elf.address("soc_memory_types") + i * type_stride, type_stride)
        _, a, b, c = struct.unpack_from("<4I", row)
        types.append((a | b | c, bool(row[17]) if type_stride == 20 else False))
    regions = []
    for i in range(count):
        row = elf.read(elf.address("soc_memory_regions") + i * stride, stride)
        start, length, kind, _ = struct.unpack_from("<4I", row)
        if kind >= len(types) or not length or start + length > 0x100000000:
            raise ValueError("invalid ESP-IDF heap region")
        caps, startup = types[kind]
        if stride == 20:
            startup = bool(row[16])
        # MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT, excluding external and RTC RAM.
        if caps & 0x804 != 0x804 or caps & (0x400 | 0x8000):
            continue
        # New chips read a ROM reservation table at boot. Exclude their entire
        # late-reclaimed ROM-stack region so unknown silicon reservations can
        # never inflate the budget. Classic ESP32 has fixed linked reservations.
        if startup and mcu != "esp32":
            continue
        regions.append((start, start + length, kind))
    start = elf.address("soc_reserved_memory_region_start")
    end = elf.address("soc_reserved_memory_region_end")
    if end < start or (end - start) % 8 or end - start > 8192:
        raise ValueError("invalid ESP-IDF reservation table")
    reservations = list(struct.iter_unpack("<2I", elf.read(start, end - start)))
    return subtract_regions(regions, reservations)


def heap_regions(elf, platform, mcu):
    if platform == "ESP32_PLATFORM":
        return esp32_heap_regions(elf, mcu)
    if platform == "NRF52_PLATFORM":
        start, end = elf.address("__HeapBase"), elf.address("__HeapLimit")
    elif platform == "RP2040_PLATFORM":
        start, end = elf.address("__end__"), elf.address("__HeapLimit")
    elif platform == "STM32_PLATFORM":
        start = elf.address("_end")
        end = elf.address("_estack") - elf.address("_Min_Stack_Size")
    else:
        raise ValueError(f"unsupported platform {platform}")
    if not 0x20000000 <= start < end <= 0x30000000:
        raise ValueError("invalid ARM runtime heap boundaries")
    return [(start, end, 0)]


def unique_elf_object(elf, wanted):
    """Find one unambiguous object symbol; never trust an alias or function."""
    matches = []
    for section in elf.sections:
        if section[1] != 2:  # SHT_SYMTAB
            continue
        strings = elf.section_bytes(elf.sections[section[6]])
        for offset in range(section[4], section[4] + section[5], 16):
            name, address, size, info, _, index = elf.unpack("IIIBBH", offset)
            if not name or name >= len(strings) or not index:
                continue
            if strings[name:].split(b"\0", 1)[0] == wanted.encode("ascii"):
                matches.append((address, size, index, info & 0x0F))
    if len(matches) != 1 or matches[0][3] != 1:  # STT_OBJECT
        return None
    return matches[0][:3]


def account_rak4631_linked_oled(elf, platform, mcu, defines, target, policy, regions):
    """Count the linked OLED object once without reducing other RAM reserves.

    The RAK4631 repeater declares its SSD1306Display object as the global
    `display`. Its OLED bound already includes the framebuffer, that object,
    and allocator overhead. If the ELF proves that object is in static RAM,
    it is already excluded from the linker heap and must not be counted a
    second time as a heap allocation. Unknown layouts retain the older,
    conservative bound. Keep the original contiguous allocation bound too.
    """
    if (platform != "NRF52_PLATFORM" or str(mcu).lower() != "nrf52840"
            or target not in {"RAK_4631_repeater", "RAK_4631_repeater_unified_lora_ota"}
            or "RAK_4631" not in defines
            or not integer(defines, "OTA_BOOTLOADER_MIGRATION", 0)
            or str(defines.get("DISPLAY_CLASS", "")).strip('"') != "SSD1306Display"):
        return
    symbol = unique_elf_object(elf, "display")
    if not symbol:
        return
    address, size, section_index = symbol
    if not (0 < size <= 512 and 0 < section_index < len(elf.sections)):
        return
    section = elf.sections[section_index]
    section_address, section_size = section[3], section[5]
    # nRF52840 RAM, a writable allocated section, fully outside every heap.
    if (section[2] & 3 != 3 or not 0x20000000 <= address < address + size <= 0x20040000
            or not section_address <= address < address + size <= section_address + section_size
            or any(address < end and address + size > start for start, end, _ in regions)):
        return
    display_budget = policy["components"].get("display_pixels_and_driver")
    # The 1 KiB framebuffer and 32 bytes of allocator headroom remain within
    # the post-deduction OLED bound, in addition to the general 4 KiB margin.
    if display_budget != 2048 or display_budget - size < 1024 + 32:
        return
    policy["components"]["display_pixels_and_driver"] -= size
    policy["required_heap_bytes"] = max(
        sum(policy["components"].values()), integer(defines, "MESH_MIN_RUNTIME_HEAP", 0))
    policy["linked_display_driver_bytes"] = size


def account_linked_flood_activity(elf, platform, defines, policy, regions):
    if not integer(defines, "MESH_FLOOD_RULE_ACTIVITY_RTC", 0):
        return
    budget = policy["components"].get("flood_rule_activity")
    storage = unique_elf_object(elf, "mesh_flood_rule_activity_rtc")
    if platform != "ESP32_PLATFORM" or budget is None or storage is None:
        raise ValueError("RTC flood activity requires a linked ESP32 history bank")
    address, size, section_index = storage
    if not 0 < section_index < len(elf.sections):
        raise ValueError("RTC flood activity storage must be in an allocated section")
    section = elf.sections[section_index]
    if (size != budget - 16 or section[2] & 3 != 3
            or not 0x50000000 <= address < address + size <= 0x50002000
            or not section[3] <= address < address + size <= section[3] + section[5]
            or any(address < end and address + size > start for start, end, _ in regions)):
        raise ValueError("flood activity history must fit the linked RTC SLOW bank")
    del policy["components"]["flood_rule_activity"]
    policy["required_heap_bytes"] = max(
        sum(policy["components"].values()), integer(defines, "MESH_MIN_RUNTIME_HEAP", 0))
    policy["linked_rtc_flood_rule_activity_bytes"] = size


def check_firmware(elf_path, platform, mcu, defines, target, output=None):
    elf = FirmwareElf(elf_path)
    if platform == "ESP32_PLATFORM":
        # SDK target macros are absent from SCons CPPDEFINES. Resolve them
        # from the actual board MCU so source-selected PSRAM tables cannot
        # disappear from the fallback budget on a non-G3 ESP32-S3.
        target_mcu = str(mcu).lower()
        defines = {**defines, "CONFIG_IDF_TARGET_ESP32S3": int(target_mcu == "esp32s3"),
                   "MESH_RAM_DEFAULT_RECENT_REPEATERS": 256 if target_mcu == "esp32" else 2048}
        if target_mcu == "esp32":
            defines["CONFIG_IDF_TARGET_ESP32"] = 1
    policy = requirements(platform, defines, target)
    regions = heap_regions(elf, platform, mcu)
    account_rak4631_linked_oled(elf, platform, mcu, defines, target, policy, regions)
    account_linked_flood_activity(elf, platform, defines, policy, regions)
    available = sum(end - start for start, end, _ in regions)
    largest = max((end - start for start, end, _ in regions), default=0)
    passed = available >= policy["required_heap_bytes"] and largest >= policy["required_contiguous_bytes"]
    report = {"schema_version": 1, "target": target, "platform": platform, "mcu": mcu,
              "elf_sha256": hashlib.sha256(elf.data).hexdigest(), "passed": passed,
              "available_internal_bytes": available, "largest_internal_region_bytes": largest,
              **policy, "regions": [{"start": start, "end": end} for start, end, _ in regions],
              "scope": "Linked capacity before runtime allocation; physical boot/load/soak validation remains required."}
    if output:
        Path(output).write_text(json.dumps(report, indent=2) + "\n")
    print(f"Runtime RAM: {available:,} internal bytes available; {policy['required_heap_bytes']:,} required; "
          f"largest region {largest:,}; {'PASS' if passed else 'FAIL'}")
    if "mqtt" in policy:
        print("MQTT RAM scope: startup minimum with runtime admission; "
              "maximum TLS/WSS/outbox load is not qualified by this build check.")
    if "external_memory" in policy:
        external = policy["external_memory"]
        print(f"Required PSRAM: {external['required_heap_bytes']:,} heap bytes; "
              f"{external['required_contiguous_bytes']:,} contiguous; "
              "enforced before radio startup without internal fallback, not physical qualification.")
    if not passed:
        print("Runtime RAM check failed: insufficient heap for enabled features. "
              "Share cold buffers or reduce allocations before publishing this build.", file=sys.stderr)
    return 0 if passed else 1


def register_platformio(env):
    definitions = {}
    for item in env.get("CPPDEFINES", []):
        if isinstance(item, (tuple, list)):
            definitions[str(item[0])] = item[1] if len(item) > 1 else 1
        else:
            definitions[str(item)] = 1
    platforms = SUPPORTED.intersection(definitions)
    if not platforms:
        if env.subst("$PIOENV").startswith("native"):
            return
        raise ValueError("firmware build has no recognized RAM policy platform")
    if len(platforms) != 1:
        raise ValueError("firmware build has conflicting platform definitions")
    platform = next(iter(platforms))
    mcu = str(env.BoardConfig().get("build.mcu", "")).lower()
    target = env.subst("$PIOENV")
    def check(source, target, env):
        path = Path(env.subst("$BUILD_DIR/${PROGNAME}.elf"))
        output = Path(env.subst("$BUILD_DIR/${PROGNAME}.memory.json"))
        try:
            result = check_firmware(path, platform, mcu, definitions,
                                    env.subst("$PIOENV"), output)
            return result
        except (OSError, ValueError, KeyError, struct.error) as error:
            print(f"Runtime RAM check failed: {error}", file=sys.stderr)
            return 2

    for alias in ("checkprogsize", "mergebin", "upload"):
        env.AddPreAction(env.Alias(alias), check)
    for suffix in ("bin", "hex", "uf2", "zip"):
        env.AddPreAction("$BUILD_DIR/${PROGNAME}." + suffix, check)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("elf", type=Path)
    parser.add_argument("--platform", required=True, choices=sorted(SUPPORTED))
    parser.add_argument("--mcu", required=True)
    parser.add_argument("--target", required=True)
    parser.add_argument("--defines", type=Path, help="JSON object of resolved build definitions")
    parser.add_argument("--output", type=Path)
    args = parser.parse_args()
    try:
        defines = json.loads(args.defines.read_text()) if args.defines else {}
        return check_firmware(args.elf, args.platform, args.mcu, defines, args.target, args.output)
    except (OSError, ValueError, KeyError, struct.error) as error:
        print(f"Runtime RAM check failed: {error}", file=sys.stderr)
        return 2


try:
    Import("env")  # noqa: F821 -- PlatformIO/SCons
except NameError:
    if __name__ == "__main__":
        raise SystemExit(main())
else:
    register_platformio(env)  # noqa: F821
