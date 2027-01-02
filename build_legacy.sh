#!/usr/bin/env bash

ALL_PIO_ENVS=()
SUPPORTED_PIO_ENVS=()
declare -A PIO_ENV_PLATFORM_BY_NAME=()
declare -A PIO_ENV_BOARD_BY_NAME=()
declare -A PIO_ENV_MQTT_BY_NAME=()
declare -A PIO_ENV_OTA_BY_NAME=()
declare -A PIO_ENV_SD_OTA_BY_NAME=()
declare -A PIO_ENV_QSPI_OTA_BY_NAME=()
declare -A PIO_ENV_BUILD_BASE_BY_NAME=()
declare -A PIO_ENV_COMPLETE_OTA_BASE_BY_NAME=()
declare -A PIO_ENV_FULL_BUILD_BY_NAME=()
declare -A PIO_ENV_FULL_WIFI_OTA_BY_NAME=()
PIO_CONFIG_JSON=""
MENU_CHOICE=""
SELECTED_TARGET=""
SELECTED_COMMAND_ARGS=()
MESHDEBUG_OVERRIDE="${MESHDEBUG_OVERRIDE-}"
PACKET_LOGGING_OVERRIDE="${PACKET_LOGGING_OVERRIDE-}"
MQTT_BRIDGE_OVERRIDE="${MQTT_BRIDGE_OVERRIDE-}"
MQTT_DEBUG_OVERRIDE="${MQTT_DEBUG_OVERRIDE-}"
FIRMWARE_FILENAME_INFIX=""
STM32_FHSS_ONLY=0
ESP32_FULL_BUILD=0
SINGLE_TARGET_FULL_BUILD="${SINGLE_TARGET_FULL_BUILD:-0}"
EXACT_IDENTITY_FULL_BUILD="${EXACT_IDENTITY_FULL_BUILD:-0}"
AUTO_PREFER_FULL_BUILD=0
AUTO_COMPLETE_FIRST_PASS=0
AUTO_REDUCED_FALLBACK_TARGET=""
AUTO_PUBLISH_REDUCED_SECOND_PASS=0
SKIP_DECLARED_REDUCTIONS=0
COMPLETE_OTA_FIRST_PASS=0
NRF52_OTA_SENSOR_PROFILE=""
FIRMWARE_OUTPUT_ENV_NAME=""
BUILD_PROFILE_OVERRIDE="${BUILD_PROFILE_OVERRIDE:-auto}"
BUILD_PROFILE_EXPLICIT="${BUILD_PROFILE_EXPLICIT:-0}"
BUILD_PROFILE_EFFECTIVE="auto"
RADIO_SETTINGS_API_URL="https://api.meshcore.nz/api/v1/config"
USA_CASCADIA_RADIO_TITLE="USA Cascadia"
USA_CASCADIA_FALLBACK_FREQ="910.525"
USA_CASCADIA_FALLBACK_BW="62.5"
USA_CASCADIA_FALLBACK_SF="7"
USA_CASCADIA_FALLBACK_CR="5"
RADIO_SETTING_TITLE="${RADIO_SETTING_TITLE-$USA_CASCADIA_RADIO_TITLE}"
RADIO_FREQ_OVERRIDE="${RADIO_FREQ_OVERRIDE-$USA_CASCADIA_FALLBACK_FREQ}"
RADIO_BW_OVERRIDE="${RADIO_BW_OVERRIDE-$USA_CASCADIA_FALLBACK_BW}"
RADIO_SF_OVERRIDE="${RADIO_SF_OVERRIDE-$USA_CASCADIA_FALLBACK_SF}"
RADIO_CR_OVERRIDE="${RADIO_CR_OVERRIDE-$USA_CASCADIA_FALLBACK_CR}"
FIRMWARE_PROFILE_OVERRIDE="${FIRMWARE_PROFILE_OVERRIDE-cascade}"
BATCH_BUILD_MODE=0
# PlatformIO shares and cleans .pio/build across environments in this checkout.
# Keep target-level builds strictly single-process; OPTION3_PIO_JOBS only
# controls compiler parallelism inside that one PlatformIO process.
OPTION3_BUILD_WORKERS=1
OPTION3_PIO_JOBS="${OPTION3_PIO_JOBS:-8}"
PROFILE_BUILD_WORKERS=1
PIO_BUILD_JOBS_OVERRIDE=""
PIO_BUILD_DIR_OVERRIDE=""
RESOLVED_BUILD_TARGETS=()
RELEASE_SHARD_ALL_TARGETS=()
RELEASE_SHARD_CLASSES=()
RESUME_BUILD_OUTPUT="${RESUME_BUILD_OUTPUT:-0}"
REQUIRE_OTA_UPDATES="${REQUIRE_OTA_UPDATES:-}"
OTA_EXCLUDED_TARGETS=()
LOGGING_MATRIX_FAILURES=()
LOGGING_MATRIX_DEFERRED_TARGETS=()
RADIO_PRESET_SELECTION=""
KISS_MODE_OVERRIDE="${KISS_MODE_OVERRIDE-}"
PARSED_COMMAND_ARGS=()
FIRMWARE_VERSION_EXPLICIT="${FIRMWARE_VERSION_EXPLICIT:-0}"
OUTPUT_POLICY_EXPLICIT="${OUTPUT_POLICY_EXPLICIT:-0}"
BUILD_BACKGROUND_REQUESTED=0
BUILD_BACKGROUND_EXPLICIT=0
BUILD_BACKGROUND_ACTIVE="${BUILD_BACKGROUND_ACTIVE:-0}"
BUILD_BACKGROUND_CONFIG_RESOLVED="${BUILD_BACKGROUND_CONFIG_RESOLVED:-0}"
BUILD_BACKGROUND_JOB_ID="${BUILD_BACKGROUND_JOB_ID-}"
BUILD_BACKGROUND_DIR="${BUILD_BACKGROUND_DIR-}"
BUILD_BACKGROUND_BACKEND="${BUILD_BACKGROUND_BACKEND-}"
BUILD_BACKGROUND_LOG_FILE=""
BUILD_BACKGROUND_STATUS_FILE=""
BUILD_BACKGROUND_STARTED_AT=""
BUILD_BACKGROUND_HANDOFF_STATE=""
BUILD_SCRIPT_LOCK_FD=""
WINDOWS_BUILD_LOCK_PID=""
INTERACTIVE_BUILD_SELECTION=0

ENV_VARIANT_SUFFIX_PATTERN='companion_radio_(wifi_mqtt|serial|wifi|usb|ble|full)(_ps)?(_fem(on|off))?|companion_radio_ethernet|comp_radio_usb|companion_usb|companion_ble|repeater_bridge_rs232_serial1_lora_ota_no_external_sensors|repeater_bridge_rs232_serial2_lora_ota_no_external_sensors|repeater_bridge_rs232_lora_ota_no_external_sensors|repeater_rak13302_w25q16_lora_ota|repeater_rak15001_slot_c_lora_ota|repeater_w25q16_lora_ota|repeater_lora_ota_no_external_sensors|repeater_lora_ota|repeater_bridge_rs232_serial1|repeater_bridge_rs232_serial2|repeater_bridge_rs232|repeater_bridge_espnow|repeater_observer_mqtt|repeater_ethernet|room_server_ethernet_lora_ota_no_external_sensors|room_server_lora_ota_no_external_sensors|room_svr_lora_ota_no_external_sensors|room_server_lora_ota|room_server_observer_mqtt|room_server_ethernet|terminal_chat|room_server|room_svr|kiss_modem|sensor_lora_ota_no_external_sensors|sensor|repeatr|repeater'
BOARD_MODIFIER_WITHOUT_DISPLAY="_without_display"
BOARD_MODIFIER_LOGGING="_logging"
BOARD_MODIFIER_TFT="_tft"
BOARD_MODIFIER_EINK="_eink"
BOARD_MODIFIER_EINK_SUFFIX="Eink"
BOARD_LABEL_WITHOUT_DISPLAY="without_display"
BOARD_LABEL_LOGGING="logging"
BOARD_LABEL_TFT="tft"
BOARD_LABEL_EINK="eink"
IKOKA_HANDHELD_NRF_BOARD_FAMILY="ikoka_handheld_nrf_e22_30dbm"
DEFAULT_VARIANT_LABEL="default"
TAG_PREFIX_ROOM_SERVER="room-server"
TAG_PREFIX_COMPANION="companion"
TAG_PREFIX_REPEATER="repeater"
TAG_PREFIX_SENSOR="sensor"
SUPPORTED_PLATFORM_PATTERN='ESP32_PLATFORM|NRF52_PLATFORM|STM32_PLATFORM|RP2040_PLATFORM'
OUTPUT_DIR="${OUTPUT_DIR:-out}"
ESP32_LORA_OTA_APP_LIMIT=$((0x150000 - 0x10000))
REPEATER_MAX_NEIGHBOURS=254
DRAM_LIMITED_MAX_NEIGHBOURS=50
ESP32_FULL_MAX_NEIGHBOURS=$REPEATER_MAX_NEIGHBOURS
FALLBACK_VERSION_PREFIX="dev"
FALLBACK_VERSION_DATE_FORMAT='+%Y-%m-%d-%H-%M'

# External programs invoked by this script:
#   bash, cat, cp, date, env, find, flock, git, grep, head, mkdir, mktemp, mv, pgrep,
#   pio, python3, rm, sed, sleep, sort, systemctl, systemd-run, tee, wc
# Keep this list in sync when adding or removing non-builtin command usage.

global_usage() {
  cat - <<EOF
Usage:
bash build.sh <command> [target] [options]

Commands:
  help|usage|-h|--help: Shows this message.
  list|-l: List firmwares available to build.
  build-firmware <target>: Build the firmware for the given build target.
  build-firmwares: Build canonical firmwares for all targets. Runtime-setting aliases and Terminal Chat targets replaced by Full Companion remain available as explicit builds.
  build-firmwares-logging-matrix: Build canonical Full ESP32 images plus other platforms' qualified profiles with runtime USB logging, logging each target under out/build-logs/ and continuing after failures. MQTT observers and ESP-NOW bridges always use FULL. KISS and other platforms' constrained transport contracts do not gain plaintext USB logging. ESP32 expansion/recovery tools are separate from ordinary firmware.
  build-companion-firmwares-logging-matrix: Build canonical Companion targets with merged runtime USB logging where the transport is safe, plus applicable MQTT and expanded FULL profiles. Full Companion replaces separate USB, BLE, WiFi, Terminal Chat, and USB-logging artifacts where an exact combined recipe exists.
  build-full-esp32-firmwares: Build feature-complete ESP32 profiles with up to 254 neighbors, USB packet logging, WiFi MQTT plus ESP-NOW where a matching MQTT recipe exists, LoRa OTA, and expanded dual-OTA partitions.
  build-full-esp32-logging-firmwares: Build only the FULL USB-logging fallback for targets without a matching WiFi MQTT environment.
  build-matching-firmwares <build-match-spec>: Build all firmwares for build targets containing the string given for <build-match-spec>.
  build-companion-firmwares: Build canonical companion firmwares; legacy setting aliases remain available as direct builds.
  build-full-companion-firmwares: Build canonical full Companion firmwares for supported ESP32 and nRF52 targets.
  build-repeater-firmwares: Build all repeater firmwares with 254 neighbors, except DRAM-limited targets that retain 50.
  build-room-server-firmwares: Build all chat room server firmwares for all build targets.
  build-sensor-firmwares: Build all sensor firmwares for all build targets.
  build-kiss-radio-firmwares: Build all KISS radio firmwares for all build targets.
  get-companion-firmwares-to-build: List canonical attached companion targets for release automation; Full Companion replaces separate transport artifacts where qualified.
  get-repeater-firmwares-to-build: List canonical, specialized external-storage, and deployed-target OTA compatibility repeaters for release automation.
  get-room-server-firmwares-to-build: List standard and portable LoRa-OTA room-server targets for release automation.

Options:
  --firmware-version <version>: Firmware version to embed.
  --radio-preset <name|number>: Override the USA Cascadia radio default. Stable names are usa-cascadia and target; legacy menu numbers remain accepted.
  --profile <default|cascade>: Override runtime settings embedded in the firmware (not its feature set).
  --build-profile <auto|standard|full>: Select feature/partition policy. Every non-Companion nRF52 repeater, room server and sensor builds both Full sensors + LoRa OTA and Reduced sensors + LoRa OTA, in its exact existing storage/layout contract. Both must pass qualification; an oversized full image is an error, not a successful reduced-only fallback. ESP32 bulk releases use Full only; explicit direct standard builds remain recovery tools. Other platforms retain their existing auto/standard/full policy.
  --auto|--standard|--full: Short forms of --build-profile.
  --full-exact: Build one expanded ESP32 release image under the requested target's own LoRa OTA identity.
  --skip-kiss|--include-kiss: Exclude (default) or include KISS modem targets in bulk builds.
  --clean|--resume: Clean output or resume existing Option 3/FULL-only artifacts.
  --require-ota: Require a verified wireless self-update path for infrastructure.
                 Default for Option 3; Companion USB updates remain supported.
                 Cable-only infrastructure platforms are reported and omitted.
  --fhss-only: Build a compact STM32WL image with FHSS in place of Radio2.
  --allow-no-ota: Include cable-only development targets instead.
  --with-bootloader <2.4.12|2.4.13|2.4.14|2.4.15|2.4.16|2.4.18|2.4.19|2.4.20|2.4.21|2.4.22|2.4.25|2.4.26|2.4.13-preview.1>: Build a separate nRF52 Repeater/Room variant
                carrying the exact-board OTAFIX bootloader for authenticated activation.
  --background: Run the selected build as a persistent detached job. Its log
                and status live outside OUTPUT_DIR so --clean cannot erase them.

Examples:
Build both qualified sensor/LoRa OTA profiles for "RAK_4631_repeater".
This policy also applies to release matrices, sensors and external-storage
nRF52 recipes; it does not change their target IDs or flash layouts.
$ bash build.sh build-firmware RAK_4631_repeater --build-profile auto

Run without arguments to choose an interactive build action/target, an optional
FULL-everything profile for supported ESP32 Option 1 targets, debug options,
radio settings, firmware profile, and firmware version
$ bash build.sh

Builds default to the live USA/Canada preset by name and the Cascade firmware
profile. If the preset service is offline, the radio fallback is 910.525 MHz /
BW62.5 / SF7 / CR5. To intentionally use a target's own defaults instead:
$ bash build.sh build-firmware RAK_4631_repeater --radio-preset target --profile default

Build all firmwares for device targets containing the string "RAK_4631"
$ bash build.sh build-matching-firmwares <build-match-spec>

Build all firmwares in standard, USB logging, feature-complete ESP32 MQTT, and feature-complete ESP32 logging profiles:
$ bash build.sh build-firmwares-logging-matrix

Run that matrix persistently in the background:
$ bash build.sh build-firmwares-logging-matrix --background

Build only feature-complete ESP32 firmware:
$ bash build.sh build-full-esp32-firmwares

Build only feature-complete ESP32 firmware with logging:
$ bash build.sh build-full-esp32-logging-firmwares

Build all companion firmwares
$ bash build.sh build-companion-firmwares

Build the complete Companion-only release matrix
$ bash build.sh build-companion-firmwares-logging-matrix

Build all full Companion firmwares
$ bash build.sh build-full-companion-firmwares

Build all repeater firmwares
$ bash build.sh build-repeater-firmwares

Build all chat room server firmwares
$ bash build.sh build-room-server-firmwares

Build all sensor firmwares
$ bash build.sh build-sensor-firmwares

Build all kiss radio firmwares
$ bash build.sh build-kiss-radio-firmwares

Environment Variables:
  FIRMWARE_VERSION=vX.Y.Z: Firmware version to embed in the build output.
                           If not set, build.sh first refreshes tags from upstream
                           when configured (otherwise origin), then derives a
                           default from the latest matching tag and appends "-dev".
                           In interactive builds, an existing version detected in
                           OUTPUT_DIR is offered in a use-or-edit menu. If no
                           artifact version is found, the derived version is
                           offered directly as the editable default.
                           A single custom version suffix found in existing OUTPUT_DIR
                           artifacts is carried forward after the new numeric version.
  DISABLE_DEBUG=1: Disables build-time debug logging. Full Companion retains its
                   runtime-gated diagnostics. Other nRF52 node firmware retains
                   runtime-gated USB packet logging while MESH_DEBUG stays disabled.
                   If not set, debug flags from variant platformio.ini files are used.
  RESUME_BUILD_OUTPUT=1: Preserves out/ and skips targets whose expected output
                         artifacts already exist. Option 3 resumes by default.
  OUTPUT_DIR=path: Writes artifacts outside out/ (useful for isolated test builds).
  OPTION3_PIO_JOBS=8: Compiler jobs inside the single active PlatformIO process.
  BUILD_BACKGROUND_DIR=path: Override the detached-job log/status directory.
                             Defaults to OUTPUT_DIR.background-builds.

Examples:
Build without debug logging:
$ export FIRMWARE_VERSION=v1.0.0
$ export DISABLE_DEBUG=1
$ bash build.sh build-firmware RAK_4631_repeater

Build with debug logging (default, uses flags from variant files):
$ export FIRMWARE_VERSION=v1.0.0
$ bash build.sh build-firmware RAK_4631_repeater

Build with the derived default version from git tags:
$ unset FIRMWARE_VERSION
$ bash build.sh
EOF
}

init_project_context() {
  if [ ${#ALL_PIO_ENVS[@]} -eq 0 ]; then
    mapfile -t ALL_PIO_ENVS < <(pio project config | grep 'env:' | sed 's/env://')
  fi

  if [ -z "$PIO_CONFIG_JSON" ]; then
    PIO_CONFIG_JSON=$(pio project config --json-output)
  fi

  if [ ${#SUPPORTED_PIO_ENVS[@]} -eq 0 ]; then
    while IFS=$'\t' read -r env_name env_platform env_mqtt env_ota env_sd_ota env_qspi_ota env_full env_full_wifi env_board; do
      if [ -z "$env_name" ] || [ -z "$env_platform" ]; then
        continue
      fi
      # Native Windows Python writes CRLF even when its output is consumed by
      # Git Bash. `read` removes LF but leaves CR on the final field, which can
      # make exact board checks (for example heltec-rc32) silently fail.
      env_board=${env_board%$'\r'}
      SUPPORTED_PIO_ENVS+=("$env_name")
      PIO_ENV_PLATFORM_BY_NAME["$env_name"]=$env_platform
      PIO_ENV_BOARD_BY_NAME["$env_name"]=$env_board
      PIO_ENV_MQTT_BY_NAME["$env_name"]=$env_mqtt
      PIO_ENV_OTA_BY_NAME["$env_name"]=$env_ota
      PIO_ENV_SD_OTA_BY_NAME["$env_name"]=$env_sd_ota
      PIO_ENV_QSPI_OTA_BY_NAME["$env_name"]=$env_qspi_ota
      PIO_ENV_FULL_BUILD_BY_NAME["$env_name"]=$env_full
      PIO_ENV_FULL_WIFI_OTA_BY_NAME["$env_name"]=$env_full_wifi
    done < <(
      python3 -c '
import json
import re
import sys

pattern = re.compile(sys.argv[1])
data = json.load(sys.stdin)
for section, options in data:
    if not section.startswith("env:"):
        continue
    env_name = section[4:]
    mqtt_enabled = False
    ota_enabled = False
    ota_disabled = False
    sd_ota = False
    rak15002_sd_store = False
    qspi_ota = False
    admin_enabled = False
    espnow_enabled = "bridge_espnow" in env_name.lower()
    full_wifi_ota = False
    board = None
    platform = None
    for key, value in options:
        values = value if isinstance(value, list) else str(value).split()
        if key == "board":
            board = str(value)
            continue
        if key == "lib_deps":
            full_wifi_ota = any("AsyncElegantOTA" in str(item) for item in values)
            continue
        if key == "build_src_filter":
            # OtaTinf.c is shared by all Arduino builds. Only a recipe that
            # includes the protocol implementation can receive the OTA overlay.
            ota_enabled = any(re.search(
                r"\+<helpers/ota/(?:\*\.cpp|OtaManager\.cpp)>", str(item)
            ) for item in values)
            continue
        if key != "build_flags":
            continue
        for flag in values:
            if "WITH_MQTT_BRIDGE" in str(flag):
                mqtt_enabled = True
            if "ADMIN_PASSWORD" in str(flag):
                admin_enabled = True
            if "DISABLE_LORA_OTA" in str(flag):
                ota_disabled = True
            if "OTA_SD_STORE" in str(flag):
                sd_ota = True
            if "OTA_RAK15002_SD_STORE" in str(flag):
                rak15002_sd_store = True
            if "OTA_QSPI_STORE" in str(flag):
                qspi_ota = True
            match = pattern.search(str(flag))
            if match and platform is None:
                platform = match.group(0)
    # RAK15002 STORE is an optional member of the adaptive RAK recipe, not an
    # SD-primary image.  Keep the old CACHE-only and all other SD profiles in
    # the SD-primary bucket so their release/bootloader safeguards remain
    # unchanged.
    if rak15002_sd_store:
        sd_ota = False
    if platform:
        full_enabled = platform == "ESP32_PLATFORM" and (
            mqtt_enabled or espnow_enabled or admin_enabled
        )
        board_value = board or "-"
        print(
            f"{env_name}\t{platform}\t{1 if mqtt_enabled else 0}"
            f"\t{1 if ota_enabled and not ota_disabled else 0}"
            f"\t{1 if sd_ota else 0}"
            f"\t{1 if qspi_ota else 0}"
            f"\t{1 if full_enabled else 0}\t{1 if full_wifi_ota else 0}"
            f"\t{board_value}"
        )
' "$SUPPORTED_PLATFORM_PATTERN" <<<"$PIO_CONFIG_JSON"
    )

    # Keep each ordinary repeater and room-server environment feature-rich
    # (including external sensors), and expose a separately named
    # no-external-sensors OTA build for ESP32/nRF52 infrastructure roles that
    # need a lean staging profile. These two platforms have a complete apply
    # path; RP2040 and STM32 do not yet have the required bootloader/apply path.
    local env_name ota_env full_env usb_env ble_env
    local -a base_envs=("${SUPPORTED_PIO_ENVS[@]}")
    for env_name in "${base_envs[@]}"; do
      case "${PIO_ENV_PLATFORM_BY_NAME[$env_name]}" in
        ESP32_PLATFORM|NRF52_PLATFORM) ;;
        *) continue ;;
      esac
      # Generate a lean OTA image for standalone repeater/room roles and for
      # nRF52 sensors. Sensor aliases retain the sensor application and core
      # I2C/battery telemetry while omitting optional external driver code.
      # ESP32 sensor and room roles use their expanded Full OTA image.
      case "${env_name,,}" in
        *_repeater|*_repeater_|*_repeatr|*_repeatr_|*_room_server|*_room_server_|*_room_svr|*_room_svr_) ;;
        *_sensor|*_sensor_)
          [ "${PIO_ENV_PLATFORM_BY_NAME[$env_name]}" = NRF52_PLATFORM ] || continue ;;
        rak_4631_room_server_ethernet) ;;
        *) continue ;;
      esac
      # XIAO nRF52840 repeaters with raw-QSPI staging and the reserved
      # bootloader scratch region keep sensors, packet logging, and LoRa OTA
      # in their normal image. Do not publish a redundant reduced sibling.
      if is_xiao_qspi_combined_repeater_target "$env_name"; then
        continue
      fi
      # SolarXiao room servers use the explicit QSPI OTA recipes below, which
      # preserve their complete sensor set and matching bootloader layout.
      case "${env_name,,}" in
        solarxiao_30s_room_server|solarxiao_33s_room_server) continue ;;
        # The universal Muzi image already owns its QSPI staging path.
        muzi_base_repeater|muzi_base_room_server) continue ;;
      esac
      ota_env="${env_name%_}_lora_ota_no_external_sensors"
      PIO_ENV_COMPLETE_OTA_BASE_BY_NAME["$ota_env"]="$env_name"
      if [ -n "${PIO_ENV_PLATFORM_BY_NAME[$ota_env]+x}" ]; then
        continue
      fi
      SUPPORTED_PIO_ENVS+=("$ota_env")
      PIO_ENV_PLATFORM_BY_NAME["$ota_env"]="${PIO_ENV_PLATFORM_BY_NAME[$env_name]}"
      PIO_ENV_BOARD_BY_NAME["$ota_env"]="${PIO_ENV_BOARD_BY_NAME[$env_name]}"
      PIO_ENV_MQTT_BY_NAME["$ota_env"]=0
      PIO_ENV_OTA_BY_NAME["$ota_env"]=1
      PIO_ENV_SD_OTA_BY_NAME["$ota_env"]="${PIO_ENV_SD_OTA_BY_NAME[$env_name]:-0}"
      PIO_ENV_QSPI_OTA_BY_NAME["$ota_env"]="${PIO_ENV_QSPI_OTA_BY_NAME[$env_name]:-0}"
      PIO_ENV_FULL_BUILD_BY_NAME["$ota_env"]=0
      PIO_ENV_FULL_WIFI_OTA_BY_NAME["$ota_env"]=0
      PIO_ENV_BUILD_BASE_BY_NAME["$ota_env"]="$env_name"
    done

    # An ESP32 full companion is built from the board's WiFi companion recipe.
    # Expose it only when the exact same board also has USB and BLE companion
    # recipes, so enabling the three transports cannot silently pull in
    # assumptions from a different hardware variant.
    #
    # The full role is a LoRa mOTA *source*, not a LoRa update destination. Its
    # build overlay below retains the OTA protocol and TCP folder seeder while
    # omitting flash staging/self-install support.
    base_envs=("${SUPPORTED_PIO_ENVS[@]}")
    for env_name in "${base_envs[@]}"; do
      case "$env_name" in
        *companion_radio_wifi_mqtt*) continue ;;
        *companion_radio_wifi*) ;;
        *) continue ;;
      esac
      [ "${PIO_ENV_PLATFORM_BY_NAME[$env_name]:-}" = "ESP32_PLATFORM" ] || continue

      full_env=${env_name/companion_radio_wifi/companion_radio_full}
      # This FEM-enabled image auto-detects both the GC1109 used by Heltec V4.2
      # and the KCT8103L used by V4.3. Keep both revisions in the generated
      # target and artifact name so users do not mistake it for a V4.0-only
      # build. The slash used in the display label is not valid in a filename.
      if [ "$full_env" = "heltec_v4_companion_radio_full_femon" ]; then
        full_env=heltec_v4_2_v4_3_companion_radio_full_femon
      fi
      usb_env=${env_name/companion_radio_wifi/companion_radio_usb}
      ble_env=${env_name/companion_radio_wifi/companion_radio_ble}
      if [ -n "${PIO_ENV_PLATFORM_BY_NAME[$full_env]+x}" ] \
          || [ "${PIO_ENV_PLATFORM_BY_NAME[$usb_env]:-}" != "ESP32_PLATFORM" ] \
          || [ "${PIO_ENV_PLATFORM_BY_NAME[$ble_env]:-}" != "ESP32_PLATFORM" ] \
          || [ "${PIO_ENV_BOARD_BY_NAME[$usb_env]:-}" != "${PIO_ENV_BOARD_BY_NAME[$env_name]:-}" ] \
          || [ "${PIO_ENV_BOARD_BY_NAME[$ble_env]:-}" != "${PIO_ENV_BOARD_BY_NAME[$env_name]:-}" ]; then
        continue
      fi

      SUPPORTED_PIO_ENVS+=("$full_env")
      PIO_ENV_PLATFORM_BY_NAME["$full_env"]="ESP32_PLATFORM"
      PIO_ENV_BOARD_BY_NAME["$full_env"]="${PIO_ENV_BOARD_BY_NAME[$env_name]}"
      PIO_ENV_MQTT_BY_NAME["$full_env"]=0
      PIO_ENV_OTA_BY_NAME["$full_env"]=1
      PIO_ENV_SD_OTA_BY_NAME["$full_env"]=0
      PIO_ENV_QSPI_OTA_BY_NAME["$full_env"]=0
      PIO_ENV_FULL_BUILD_BY_NAME["$full_env"]=0
      PIO_ENV_FULL_WIFI_OTA_BY_NAME["$full_env"]="${PIO_ENV_FULL_WIFI_OTA_BY_NAME[$env_name]:-0}"
      PIO_ENV_BUILD_BASE_BY_NAME["$full_env"]="$env_name"
    done

    # An nRF52 full companion is built from the board's USB recipe and adds
    # BLE plus a source-only serial mOTA mode. nRF52840 has no native WiFi, so
    # this profile deliberately has no TCP/WebConfig surface. Match exact USB
    # and BLE environment names (including display/FEM modifiers) and boards.
    base_envs=("${SUPPORTED_PIO_ENVS[@]}")
    for env_name in "${base_envs[@]}"; do
      case "$env_name" in
        *companion_radio_usb*) ;;
        *) continue ;;
      esac
      [ "${PIO_ENV_PLATFORM_BY_NAME[$env_name]:-}" = "NRF52_PLATFORM" ] || continue

      full_env=${env_name/companion_radio_usb/companion_radio_full}
      ble_env=${env_name/companion_radio_usb/companion_radio_ble}
      if [ -n "${PIO_ENV_PLATFORM_BY_NAME[$full_env]+x}" ] \
          || [ "${PIO_ENV_PLATFORM_BY_NAME[$ble_env]:-}" != "NRF52_PLATFORM" ] \
          || [ "${PIO_ENV_BOARD_BY_NAME[$ble_env]:-}" != "${PIO_ENV_BOARD_BY_NAME[$env_name]:-}" ]; then
        continue
      fi

      SUPPORTED_PIO_ENVS+=("$full_env")
      PIO_ENV_PLATFORM_BY_NAME["$full_env"]="NRF52_PLATFORM"
      PIO_ENV_BOARD_BY_NAME["$full_env"]="${PIO_ENV_BOARD_BY_NAME[$env_name]}"
      PIO_ENV_MQTT_BY_NAME["$full_env"]=0
      PIO_ENV_OTA_BY_NAME["$full_env"]=1
      PIO_ENV_SD_OTA_BY_NAME["$full_env"]=0
      PIO_ENV_QSPI_OTA_BY_NAME["$full_env"]=0
      PIO_ENV_FULL_BUILD_BY_NAME["$full_env"]=0
      PIO_ENV_FULL_WIFI_OTA_BY_NAME["$full_env"]=0
      PIO_ENV_BUILD_BASE_BY_NAME["$full_env"]="$env_name"
      if [ "$full_env" = WioTrackerL1_companion_radio_full ]; then
        # The BLE recipe owns runtime OLED/e-paper selection. Keep the old
        # USB-only OLED recipe exact for explicit compatibility builds.
        PIO_ENV_BUILD_BASE_BY_NAME["$full_env"]="$ble_env"
      fi
    done

    # Some qualified boards historically published only BLE, or BLE plus USB,
    # even though the same recipe has enough flash and RAM for every Companion
    # transport on that platform. Build these measured profiles from the BLE
    # recipe so the radio, display, GPS, and sensor wiring stays exact. ESP32
    # adds USB and WiFi below; nRF52 adds native USB. Legacy transport names
    # remain explicit-build aliases and canonical releases use the Full target.
    local -a qualified_esp32_full_companion_bases=(
      M5Stack_Unit_C6L_companion_radio_ble
      M5Stack_Cardputer_Adv_companion_radio_ble
      Heltec_Wireless_Tracker_companion_radio_ble
      LilyGo_T3S3_sx1276_companion_radio_ble
      LilyGo_Tlora_C6_companion_radio_ble_
      Heltec_ct62_companion_radio_ble
      Meshadventurer_sx1262_companion_radio_ble
      Meshadventurer_companion_radio_ble
      Meshadventurer_m33s_companion_radio_ble
      Meshadventurer_sx1268_companion_radio_ble
      Heltec_Wireless_Paper_companion_radio_ble
      Heltec_E213_companion_radio_ble
      Meshimi_companion_radio_ble_
      WHY2025_badge_companion_radio_ble_
      Xiao_C6_companion_radio_ble_
      Xiao_S3_companion_radio_ble
      LilyGo_TETH_Elite_sx1262_companion_radio_ble
      LilyGo_T3S3_sx1262_companion_radio_ble
      LilyGo_TDeck_companion_radio_ble
      LilyGo_TLoRa_Pager_SX1262_companion_radio_ble
      LilyGo_TLoRa_Pager_LR1121_companion_radio_ble
      Ebyte_EoRa-S3_companion_radio_ble
      Tbeam_SX1262_companion_radio_ble
      Tbeam_SX1276_companion_radio_ble
      Tbeam_companion_radio_ble
      LilyGo_T3S3_companion_radio_ble
      T_Beam_S3_Supreme_SX1262_companion_radio_ble
      heltec_v4_expansionkit_tft_companion_radio_ble_femon
    )
    # A few older targets predate the companion_radio_<transport> naming
    # convention. Keep their established PlatformIO recipe as the build base,
    # but publish a consistently named Full target. SenseCAP Indicator keeps
    # separate ESP-NOW and LoRa images because those are different physical
    # radio layouts, not transport-only variants of one image.
    local -a qualified_esp32_named_full_companion_specs=(
      'Generic_ESPNOW_comp_radio_usb|Generic_ESPNOW_companion_radio_full'
      'Heltec_E290_companion_usb_ble|Heltec_E290_companion_radio_full'
      'Heltec_T190_companion_radio_usb_ble_|Heltec_T190_companion_radio_full_'
      'SenseCapIndicator-ESPNow_comp_radio_usb|SenseCapIndicator-ESPNow_companion_radio_full'
      'SenseCapIndicator-LoRa_comp_radio_usb_wifi|SenseCapIndicator-LoRa_companion_radio_full'
      'SenseCapIndicator-LoRa-N16R2_comp_radio_usb_wifi|SenseCapIndicator-LoRa-N16R2_companion_radio_full'
    )
    local -a qualified_nrf52_full_companion_bases=(
      GAT562_Mesh_Watch13_companion_radio_ble
      LilyGo_T-Echo-Lite_companion_radio_ble
      LilyGo_T_Impulse_Plus_companion_radio_ble
      WioTrackerL1Eink_companion_radio_ble
    )

    for env_name in "${qualified_esp32_full_companion_bases[@]}"; do
      full_env=${env_name/companion_radio_ble/companion_radio_full}
      if [ -n "${PIO_ENV_PLATFORM_BY_NAME[$full_env]+x}" ]; then
        continue
      fi
      if [ "${PIO_ENV_PLATFORM_BY_NAME[$env_name]:-}" != "ESP32_PLATFORM" ]; then
        echo "Qualified Full Companion base is missing or not ESP32: ${env_name}" >&2
        return 1
      fi
      SUPPORTED_PIO_ENVS+=("$full_env")
      PIO_ENV_PLATFORM_BY_NAME["$full_env"]="ESP32_PLATFORM"
      PIO_ENV_BOARD_BY_NAME["$full_env"]="${PIO_ENV_BOARD_BY_NAME[$env_name]}"
      PIO_ENV_MQTT_BY_NAME["$full_env"]=0
      PIO_ENV_OTA_BY_NAME["$full_env"]=1
      PIO_ENV_SD_OTA_BY_NAME["$full_env"]=0
      PIO_ENV_QSPI_OTA_BY_NAME["$full_env"]=0
      PIO_ENV_FULL_BUILD_BY_NAME["$full_env"]=0
      PIO_ENV_FULL_WIFI_OTA_BY_NAME["$full_env"]=0
      PIO_ENV_BUILD_BASE_BY_NAME["$full_env"]="$env_name"
    done

    local full_spec
    for full_spec in "${qualified_esp32_named_full_companion_specs[@]}"; do
      IFS='|' read -r env_name full_env <<<"$full_spec"
      if [ -n "${PIO_ENV_PLATFORM_BY_NAME[$full_env]+x}" ]; then
        continue
      fi
      if [ "${PIO_ENV_PLATFORM_BY_NAME[$env_name]:-}" != "ESP32_PLATFORM" ]; then
        echo "Qualified Full Companion base is missing or not ESP32: ${env_name}" >&2
        return 1
      fi
      SUPPORTED_PIO_ENVS+=("$full_env")
      PIO_ENV_PLATFORM_BY_NAME["$full_env"]="ESP32_PLATFORM"
      PIO_ENV_BOARD_BY_NAME["$full_env"]="${PIO_ENV_BOARD_BY_NAME[$env_name]}"
      PIO_ENV_MQTT_BY_NAME["$full_env"]=0
      PIO_ENV_OTA_BY_NAME["$full_env"]=1
      PIO_ENV_SD_OTA_BY_NAME["$full_env"]=0
      PIO_ENV_QSPI_OTA_BY_NAME["$full_env"]=0
      PIO_ENV_FULL_BUILD_BY_NAME["$full_env"]=0
      PIO_ENV_FULL_WIFI_OTA_BY_NAME["$full_env"]="${PIO_ENV_FULL_WIFI_OTA_BY_NAME[$env_name]:-0}"
      PIO_ENV_BUILD_BASE_BY_NAME["$full_env"]="$env_name"
    done

    for env_name in "${qualified_nrf52_full_companion_bases[@]}"; do
      full_env=${env_name/companion_radio_ble/companion_radio_full}
      if [ -n "${PIO_ENV_PLATFORM_BY_NAME[$full_env]+x}" ]; then
        continue
      fi
      if [ "${PIO_ENV_PLATFORM_BY_NAME[$env_name]:-}" != "NRF52_PLATFORM" ]; then
        echo "Qualified Full Companion base is missing or not nRF52: ${env_name}" >&2
        return 1
      fi
      SUPPORTED_PIO_ENVS+=("$full_env")
      PIO_ENV_PLATFORM_BY_NAME["$full_env"]="NRF52_PLATFORM"
      PIO_ENV_BOARD_BY_NAME["$full_env"]="${PIO_ENV_BOARD_BY_NAME[$env_name]}"
      PIO_ENV_MQTT_BY_NAME["$full_env"]=0
      PIO_ENV_OTA_BY_NAME["$full_env"]=1
      PIO_ENV_SD_OTA_BY_NAME["$full_env"]=0
      PIO_ENV_QSPI_OTA_BY_NAME["$full_env"]=0
      PIO_ENV_FULL_BUILD_BY_NAME["$full_env"]=0
      PIO_ENV_FULL_WIFI_OTA_BY_NAME["$full_env"]=0
      PIO_ENV_BUILD_BASE_BY_NAME["$full_env"]="$env_name"
    done

    # Full Companion may compile the direct WiFi MQTT bridge as a saved,
    # runtime-optional capability. It is still the canonical all-transport
    # image, not an MQTT-only profile which the global MQTT build selector may
    # replace or discard.
    for env_name in "${SUPPORTED_PIO_ENVS[@]}"; do
      if [ "${PIO_ENV_PLATFORM_BY_NAME[$env_name]:-}" = "ESP32_PLATFORM" ] \
          && is_companion_radio_full_target "$env_name"; then
        PIO_ENV_MQTT_BY_NAME["$env_name"]=0
      fi
    done
  fi
}

get_pio_envs() {
  get_supported_pio_envs
}

canonicalize_variant_suffix() {
  local variant_suffix=$1

  case "${variant_suffix,,}" in
    comp_radio_usb|companion_usb|companion_radio_usb)
      echo "companion_radio_usb"
      ;;
    companion_ble|companion_radio_ble)
      echo "companion_radio_ble"
      ;;
    room_svr_lora_ota_no_external_sensors|room_server_lora_ota_no_external_sensors)
      echo "room_server_lora_ota_no_external_sensors"
      ;;
    room_svr|room_server)
      echo "room_server"
      ;;
    repeatr|repeater)
      echo "repeater"
      ;;
    *)
      echo "${variant_suffix,,}"
      ;;
  esac
}

trim_trailing_underscores() {
  local value=$1

  while [[ "$value" == *_ ]]; do
    value=${value%_}
  done

  echo "$value"
}

sort_lines_case_insensitive() {
  sort -f
}

print_numbered_menu() {
  local items=("$@")
  local i

  for i in "${!items[@]}"; do
    printf '%d) %s\n' "$((i + 1))" "${items[$i]}"
  done
}

prompt_menu_choice() {
  local prompt_label=$1
  local max_choice=$2
  local allow_back=${3:-0}
  local choice

  while true; do
    if [ "$allow_back" -eq 1 ]; then
      read -r -p "${prompt_label} [1-${max_choice}, B=Back, Q=Quit]: " choice
    else
      read -r -p "${prompt_label} [1-${max_choice}, Q=Quit]: " choice
    fi

    case "${choice^^}" in
      Q)
        MENU_CHOICE="QUIT"
        return 0
        ;;
      B)
        if [ "$allow_back" -eq 1 ]; then
          MENU_CHOICE="BACK"
          return 0
        fi
        echo "Invalid selection."
        ;;
      *)
        if [[ "$choice" =~ ^[0-9]+$ ]] && [ "$choice" -ge 1 ] && [ "$choice" -le "$max_choice" ]; then
          MENU_CHOICE="$choice"
          return 0
        fi
        echo "Invalid selection."
        ;;
    esac
  done
}

prompt_on_off_choice() {
  local prompt_label=$1
  local default_choice=$2
  local choice

  while true; do
    read -r -p "${prompt_label} [on/off] (default: ${default_choice}): " choice
    choice=${choice,,}
    if [ -z "$choice" ]; then
      choice=$default_choice
    fi

    case "$choice" in
      on|off)
        MENU_CHOICE="$choice"
        return 0
        ;;
      *)
        echo "Invalid selection. Choose 'on' or 'off'."
        ;;
    esac
  done
}

prompt_for_build_mode() {
  local options=(
    "Build one firmware target"
    "Build all canonical firmwares (legacy setting aliases remain direct-build only)"
    "Build the canonical release matrix with unified FULL ESP32 USB + WiFi output (plus logging fallbacks where WiFi is unavailable)"
    "Build all repeater firmwares"
    "Build canonical companion firmwares (Full replaces separate transports; power saving and FEM/RX gain are runtime configurable)"
    "Build all chat room server firmwares"
    "Build all sensor firmwares"
    "Build FULL ESP32 firmwares (all features, USB logging, WiFi MQTT + ESP-NOW where available, and LoRa OTA)"
    "Build only FULL ESP32 USB-logging fallbacks for targets without WiFi MQTT"
    "Build canonical full Companion firmwares (runtime FEM control and host-backed LoRa OTA)"
  )

  echo "No command provided. Select a build action:"
  while true; do
    print_numbered_menu "${options[@]}"
    prompt_menu_choice "Build action" "${#options[@]}"
    if [ "$MENU_CHOICE" == "QUIT" ]; then
      echo "Cancelled."
      exit 1
    fi

    case "$MENU_CHOICE" in
      1)
        prompt_for_board_target
        prompt_for_single_target_build_profile
        SELECTED_COMMAND_ARGS=(build-firmware "$SELECTED_TARGET")
        return 0
        ;;
      2)
        SELECTED_COMMAND_ARGS=(build-firmwares)
        return 0
        ;;
      3)
        SELECTED_COMMAND_ARGS=(build-firmwares-logging-matrix)
        return 0
        ;;
      4)
        SELECTED_COMMAND_ARGS=(build-repeater-firmwares)
        return 0
        ;;
      5)
        SELECTED_COMMAND_ARGS=(build-companion-firmwares)
        return 0
        ;;
      6)
        SELECTED_COMMAND_ARGS=(build-room-server-firmwares)
        return 0
        ;;
      7)
        SELECTED_COMMAND_ARGS=(build-sensor-firmwares)
        return 0
        ;;
      8)
        SELECTED_COMMAND_ARGS=(build-full-esp32-firmwares)
        return 0
        ;;
      9)
        SELECTED_COMMAND_ARGS=(build-full-esp32-logging-firmwares)
        return 0
        ;;
      10)
        SELECTED_COMMAND_ARGS=(build-full-companion-firmwares)
        return 0
        ;;
    esac
  done
}

prompt_for_background_build_mode() {
  local options=(
    "Run in foreground"
    "Run persistently in background"
  )

  echo "Select how to run this build:"
  print_numbered_menu "${options[@]}"
  prompt_menu_choice "Execution mode" "${#options[@]}"
  case "$MENU_CHOICE" in
    1)
      BUILD_BACKGROUND_REQUESTED=0
      ;;
    2)
      BUILD_BACKGROUND_REQUESTED=1
      ;;
    QUIT)
      echo "Cancelled."
      exit 1
      ;;
  esac
}

prompt_for_single_target_build_profile() {
  SINGLE_TARGET_FULL_BUILD=0
  BUILD_PROFILE_OVERRIDE="auto"
  BUILD_PROFILE_EXPLICIT=1
  if ! supports_esp32_full_build "$SELECTED_TARGET"; then
    echo "Using the smart auto profile in the target's current partition; expanded FULL is unavailable for this target."
    return 0
  fi

  local options=(
    "Auto (keep target capabilities and enforce the current partition)"
    "Standard portable image (allow documented legacy-slot reductions)"
    "FULL everything (all features, 254 neighbors, USB logging, WiFi MQTT + ESP-NOW where available, LoRa OTA, expanded dual-OTA partitions)"
  )

  echo "Select the Option 1 build profile:"
  while true; do
    print_numbered_menu "${options[@]}"
    prompt_menu_choice "Build profile" "${#options[@]}"
    if [ "$MENU_CHOICE" == "QUIT" ]; then
      echo "Cancelled."
      exit 1
    fi

    case "$MENU_CHOICE" in
      1)
        BUILD_PROFILE_OVERRIDE="auto"
        echo "Using auto: target capabilities are kept and checked against the current partition."
        return 0
        ;;
      2)
        BUILD_PROFILE_OVERRIDE="standard"
        echo "Using standard: documented portable-image reductions may be applied."
        return 0
        ;;
      3)
        BUILD_PROFILE_OVERRIDE="full"
        SINGLE_TARGET_FULL_BUILD=1
        echo "Using FULL everything: all features, 254 neighbors, USB logging, WiFi MQTT + ESP-NOW where available, LoRa OTA, and expanded dual-OTA partitions."
        return 0
        ;;
    esac
  done
}

prompt_for_debug_build_settings() {
  echo "Set debug build options:"
  prompt_on_off_choice "Mesh debug (MESH_DEBUG)" "off"
  MESHDEBUG_OVERRIDE="$MENU_CHOICE"

  prompt_on_off_choice "Packet logging (MESH_PACKET_LOGGING)" "off"
  PACKET_LOGGING_OVERRIDE="$MENU_CHOICE"

  echo "Using debug options: meshdebug=${MESHDEBUG_OVERRIDE}, packet_logging=${PACKET_LOGGING_OVERRIDE}"
}

prompt_for_mqtt_bridge_build_setting() {
  if [ -n "$SELECTED_TARGET" ] && [ "$(get_platform_for_env "$SELECTED_TARGET")" == "NRF52_PLATFORM" ]; then
    MQTT_BRIDGE_OVERRIDE="off"
    return 0
  fi

  if [ -n "$SELECTED_TARGET" ] && is_mqtt_bridge_target "$SELECTED_TARGET"; then
    MQTT_BRIDGE_OVERRIDE="on"
    echo "MQTT bridge enabled by selected target: ${SELECTED_TARGET}"
    return 0
  fi

  echo "MQTT bridge sends mesh radio traffic directly to MQTT over WiFi."
  prompt_on_off_choice "MQTT bridge (radio WiFi to MQTT direct)" "off"
  MQTT_BRIDGE_OVERRIDE="$MENU_CHOICE"
  echo "Using MQTT bridge: ${MQTT_BRIDGE_OVERRIDE}"
}

is_logging_matrix_command() {
  case "$1" in
    build-firmwares-logging-matrix|build-companion-firmwares-logging-matrix)
      return 0
      ;;
    *)
      return 1
      ;;
  esac
}

is_full_esp32_command() {
  [ "$1" == "build-full-esp32-firmwares" ]
}

is_full_esp32_logging_command() {
  [ "$1" == "build-full-esp32-logging-firmwares" ]
}

is_automatic_profile_command() {
  is_logging_matrix_command "$1" \
    || is_full_esp32_command "$1" \
    || is_full_esp32_logging_command "$1"
}

clear_radio_overrides() {
  RADIO_SETTING_TITLE=""
  RADIO_FREQ_OVERRIDE=""
  RADIO_BW_OVERRIDE=""
  RADIO_SF_OVERRIDE=""
  RADIO_CR_OVERRIDE=""
}

clear_firmware_profile_overrides() {
  FIRMWARE_PROFILE_OVERRIDE=""
}

apply_cli_radio_preset() {
  local selection=$1
  local preset_output row title description freq bw sf cr
  local -a preset_rows=()

  case "${selection,,}" in
    usa-cascade-fixed|usa-cascadia-fixed)
      set_usa_cascadia_radio_fallback
      echo "Using fixed USA Cascade ${RADIO_FREQ_OVERRIDE}MHz / SF${RADIO_SF_OVERRIDE} / BW${RADIO_BW_OVERRIDE} / CR${RADIO_CR_OVERRIDE}."
      return 0
      ;;
    usa|usa-canada|usa-cascadia|cascadia)
      resolve_usa_cascadia_radio_default
      return 0
      ;;
    default|target|target-defaults)
      clear_radio_overrides
      echo "Using target default radio settings."
      return 0
      ;;
  esac

  if ! [[ "$selection" =~ ^[0-9]+$ ]] || [ "$selection" -lt 1 ]; then
    echo "Invalid --radio-preset value: ${selection} (use usa-cascadia, target, or a legacy menu number)"
    return 1
  fi
  clear_radio_overrides
  if [ "$selection" -eq 1 ]; then
    echo "Using target default radio settings."
    return 0
  fi

  if ! preset_output=$(fetch_suggested_radio_settings) || [ -z "$preset_output" ]; then
    echo "Could not fetch radio preset ${selection} from ${RADIO_SETTINGS_API_URL}."
    return 1
  fi
  mapfile -t preset_rows <<< "$preset_output"
  if [ "$selection" -gt $((${#preset_rows[@]} + 1)) ]; then
    echo "Radio preset ${selection} is out of range; available menu choices are 1-$((${#preset_rows[@]} + 1))."
    return 1
  fi

  row=${preset_rows[$((selection - 2))]}
  IFS=$'\t' read -r title description freq bw sf cr <<< "$row"
  set_radio_overrides "$title" "$freq" "$bw" "$sf" "$cr"
  echo "Using legacy numbered radio setting ${selection}: ${RADIO_SETTING_TITLE} (${RADIO_FREQ_OVERRIDE}MHz / SF${RADIO_SF_OVERRIDE} / BW${RADIO_BW_OVERRIDE} / CR${RADIO_CR_OVERRIDE})"
}

parse_cli_options() {
  local -a positional=()

  while [ $# -gt 0 ]; do
    case "$1" in
      --firmware-version|--version)
        if [ $# -lt 2 ] || [ -z "$2" ]; then echo "$1 requires a value"; return 1; fi
        FIRMWARE_VERSION=$2
        FIRMWARE_VERSION_EXPLICIT=1
        export FIRMWARE_VERSION
        shift 2
        ;;
      --radio-preset)
        if [ $# -lt 2 ] || [ -z "$2" ]; then echo "$1 requires a value"; return 1; fi
        RADIO_PRESET_SELECTION=$2
        shift 2
        ;;
      --profile|--settings-profile)
        if [ $# -lt 2 ]; then echo "$1 requires a value"; return 1; fi
        case "${2,,}" in
          default) FIRMWARE_PROFILE_OVERRIDE="" ;;
          cascade) FIRMWARE_PROFILE_OVERRIDE="cascade" ;;
          *) echo "Invalid profile: $2 (use default or cascade)"; return 1 ;;
        esac
        shift 2
        ;;
      --build-profile)
        if [ $# -lt 2 ] || [ -z "$2" ]; then echo "$1 requires a value"; return 1; fi
        case "${2,,}" in
          auto|standard|full) BUILD_PROFILE_OVERRIDE="${2,,}" ;;
          *) echo "Invalid build profile: $2 (use auto, standard, or full)"; return 1 ;;
        esac
        BUILD_PROFILE_EXPLICIT=1
        shift 2
        ;;
      --auto)
        BUILD_PROFILE_OVERRIDE="auto"
        BUILD_PROFILE_EXPLICIT=1
        shift
        ;;
      --standard)
        BUILD_PROFILE_OVERRIDE="standard"
        BUILD_PROFILE_EXPLICIT=1
        shift
        ;;
      --full)
        BUILD_PROFILE_OVERRIDE="full"
        BUILD_PROFILE_EXPLICIT=1
        shift
        ;;
      --fhss-only)
        STM32_FHSS_ONLY=1
        shift
        ;;
      --full-exact)
        BUILD_PROFILE_OVERRIDE="full"
        BUILD_PROFILE_EXPLICIT=1
        SINGLE_TARGET_FULL_BUILD=1
        EXACT_IDENTITY_FULL_BUILD=1
        shift
        ;;
      --skip-kiss)
        KISS_MODE_OVERRIDE="skip"
        shift
        ;;
      --include-kiss)
        KISS_MODE_OVERRIDE="build"
        shift
        ;;
      --clean)
        RESUME_BUILD_OUTPUT=0
        OUTPUT_POLICY_EXPLICIT=1
        shift
        ;;
      --resume)
        RESUME_BUILD_OUTPUT=1
        OUTPUT_POLICY_EXPLICIT=1
        shift
        ;;
      --background)
        BUILD_BACKGROUND_REQUESTED=1
        BUILD_BACKGROUND_EXPLICIT=1
        shift
        ;;
      --require-ota)
        REQUIRE_OTA_UPDATES=1
        shift
        ;;
      --with-bootloader)
        if ! is_pinned_embedded_bootloader_release "${2:-}"; then
          echo "--with-bootloader requires a pinned OTAFIX release"; return 1
        fi
        export MESHCORE_NRF52_EMBED_BOOTLOADER="$2"
        shift 2
        ;;
      --allow-no-ota)
        REQUIRE_OTA_UPDATES=0
        shift
        ;;
      --)
        shift
        positional+=("$@")
        break
        ;;
      help|usage|-h|--help|list|-l)
        positional+=("$1")
        shift
        ;;
      -*)
        echo "Unknown option: $1"
        return 1
        ;;
      *)
        positional+=("$1")
        shift
        ;;
    esac
  done
  PARSED_COMMAND_ARGS=("${positional[@]}")
}

set_radio_overrides() {
  RADIO_SETTING_TITLE=$1
  RADIO_FREQ_OVERRIDE=$2
  RADIO_BW_OVERRIDE=$3
  RADIO_SF_OVERRIDE=$4
  RADIO_CR_OVERRIDE=$5
}

set_firmware_profile_override() {
  FIRMWARE_PROFILE_OVERRIDE=$1
}

fetch_suggested_radio_settings() {
  python3 - "$RADIO_SETTINGS_API_URL" <<'PY'
import json
import sys
import urllib.request

url = sys.argv[1]
request = urllib.request.Request(
    url,
    headers={
        "Accept": "application/json",
        "User-Agent": "MeshCore-build.sh/1.0 (+https://github.com/meshcore-dev/MeshCore)",
    },
)

try:
    with urllib.request.urlopen(request, timeout=8) as response:
        payload = json.load(response)
except Exception as exc:
    print(f"radio preset fetch failed: {exc}", file=sys.stderr)
    raise SystemExit(1)

entries = (
    payload.get("config", {})
    .get("suggested_radio_settings", {})
    .get("entries", [])
)

for entry in entries:
    title = str(entry.get("title", "")).strip()
    description = str(entry.get("description", "")).strip()
    freq = str(entry.get("frequency", "")).strip()
    sf = str(entry.get("spreading_factor", "")).strip()
    bw = str(entry.get("bandwidth", "")).strip()
    cr = str(entry.get("coding_rate", "")).strip()
    if title and freq and sf and bw and cr:
        print("\t".join([title, description, freq, bw, sf, cr]))
PY
}

is_usa_cascadia_radio_title() {
  local title=${1,,}

  [[ "$title" == usa*canada* ]]
}

set_usa_cascadia_radio_fallback() {
  set_radio_overrides \
    "$USA_CASCADIA_RADIO_TITLE" \
    "$USA_CASCADIA_FALLBACK_FREQ" \
    "$USA_CASCADIA_FALLBACK_BW" \
    "$USA_CASCADIA_FALLBACK_SF" \
    "$USA_CASCADIA_FALLBACK_CR"
}

resolve_usa_cascadia_radio_default() {
  local preset_output row title description freq bw sf cr

  set_usa_cascadia_radio_fallback
  if ! preset_output=$(fetch_suggested_radio_settings) || [ -z "$preset_output" ]; then
    echo "USA Cascadia preset lookup unavailable; using offline fallback (${RADIO_FREQ_OVERRIDE}MHz / SF${RADIO_SF_OVERRIDE} / BW${RADIO_BW_OVERRIDE} / CR${RADIO_CR_OVERRIDE})."
    return 0
  fi

  while IFS= read -r row; do
    [ -n "$row" ] || continue
    IFS=$'\t' read -r title description freq bw sf cr <<< "$row"
    if is_usa_cascadia_radio_title "$title"; then
      set_radio_overrides "$USA_CASCADIA_RADIO_TITLE" "$freq" "$bw" "$sf" "$cr"
      echo "Resolved USA Cascadia by preset name '${title}': ${RADIO_FREQ_OVERRIDE}MHz / SF${RADIO_SF_OVERRIDE} / BW${RADIO_BW_OVERRIDE} / CR${RADIO_CR_OVERRIDE}."
      return 0
    fi
  done <<< "$preset_output"

  echo "USA/Canada preset not found; using offline USA Cascadia fallback (${RADIO_FREQ_OVERRIDE}MHz / SF${RADIO_SF_OVERRIDE} / BW${RADIO_BW_OVERRIDE} / CR${RADIO_CR_OVERRIDE})."
}

is_valid_custom_radio_bandwidth() {
  python3 - "$1" <<'PY'
import sys

allowed = [7.8, 10.4, 15.6, 20.8, 31.25, 41.7, 62.5, 125.0, 250.0, 500.0]
try:
    value = float(sys.argv[1])
except Exception:
    raise SystemExit(1)

raise SystemExit(0 if any(abs(value - option) < 1e-6 for option in allowed) else 1)
PY
}

prompt_for_custom_radio_setting() {
  local freq
  local sf
  local bw
  local cr

  echo
  echo "Custom radio settings:"

  while true; do
    read -r -p "Center frequency (MHz, e.g. 915.000): " freq
    if [[ "$freq" =~ ^[0-9]+([.][0-9]+)?$ ]]; then
      break
    fi
    echo "Please enter a numeric MHz value (e.g. 915.000)."
  done

  echo "Spreading factor options: 5, 6, 7, 8, 9, 10, 11, 12"
  while true; do
    read -r -p "SF (5-12): " sf
    if [[ "$sf" =~ ^[0-9]+$ ]] && [ "$sf" -ge 5 ] && [ "$sf" -le 12 ]; then
      break
    fi
    echo "Please enter 5, 6, 7, 8, 9, 10, 11, or 12."
  done

  echo "Bandwidth options (kHz): 7.8 10.4 15.6 20.8 31.25 41.7 62.5 125 250 500"
  while true; do
    read -r -p "BW (kHz): " bw
    if [[ "$bw" =~ ^[0-9]+([.][0-9]+)?$ ]] && is_valid_custom_radio_bandwidth "$bw"; then
      break
    fi
    echo "Please enter one of: 7.8 10.4 15.6 20.8 31.25 41.7 62.5 125 250 500."
  done

  echo "Coding rate options: CR5, CR6, CR7, CR8"
  while true; do
    read -r -p "CR (5-8): " cr
    if [[ "$cr" =~ ^[0-9]+$ ]] && [ "$cr" -ge 5 ] && [ "$cr" -le 8 ]; then
      break
    fi
    echo "Please enter 5, 6, 7, or 8."
  done

  set_radio_overrides "Custom" "$freq" "$bw" "$sf" "$cr"
}

prompt_for_radio_build_settings() {
  local -a preset_rows=()
  local -a fetched_preset_rows=()
  local default_title=$RADIO_SETTING_TITLE
  local default_freq=$RADIO_FREQ_OVERRIDE
  local default_bw=$RADIO_BW_OVERRIDE
  local default_sf=$RADIO_SF_OVERRIDE
  local default_cr=$RADIO_CR_OVERRIDE
  local -a options=(
    "USA Cascadia (default): ${default_freq} MHz / SF${default_sf} / BW${default_bw} / CR${default_cr}"
    "Keep target defaults (no radio override)"
  )
  local row
  local title
  local description
  local freq
  local bw
  local sf
  local cr
  local preset_index
  local choice_index
  local custom_index
  local preset_output

  if preset_output=$(fetch_suggested_radio_settings); then
    if [ -n "$preset_output" ]; then
      mapfile -t fetched_preset_rows <<< "$preset_output"
    fi
    for row in "${fetched_preset_rows[@]}"; do
      if [ -z "$row" ]; then
        continue
      fi
      IFS=$'\t' read -r title description freq bw sf cr <<< "$row"
      if is_usa_cascadia_radio_title "$title"; then
        continue
      fi
      preset_rows+=("$row")
    done
  else
    echo "Could not fetch radio presets from ${RADIO_SETTINGS_API_URL}."
  fi

  for row in "${preset_rows[@]}"; do
    if [ -z "$row" ]; then
      continue
    fi
    IFS=$'\t' read -r title description freq bw sf cr <<< "$row"
    options+=("${title}: ${description}")
  done

  options+=("Custom")
  custom_index=${#options[@]}

  echo "Set radio build options:"
  while true; do
    print_numbered_menu "${options[@]}"
    prompt_menu_choice "Radio setting" "${#options[@]}"
    if [ "$MENU_CHOICE" == "QUIT" ]; then
      echo "Cancelled."
      exit 1
    fi

    choice_index=$MENU_CHOICE
    if [ "$choice_index" -eq 1 ]; then
      set_radio_overrides "$default_title" "$default_freq" "$default_bw" "$default_sf" "$default_cr"
      echo "Using radio setting: ${RADIO_SETTING_TITLE} (${RADIO_FREQ_OVERRIDE}MHz / SF${RADIO_SF_OVERRIDE} / BW${RADIO_BW_OVERRIDE} / CR${RADIO_CR_OVERRIDE})"
      return 0
    fi

    if [ "$choice_index" -eq 2 ]; then
      clear_radio_overrides
      echo "Using target default radio settings."
      return 0
    fi

    if [ "$choice_index" -eq "$custom_index" ]; then
      prompt_for_custom_radio_setting
      echo "Using radio setting: ${RADIO_SETTING_TITLE} (${RADIO_FREQ_OVERRIDE}MHz / SF${RADIO_SF_OVERRIDE} / BW${RADIO_BW_OVERRIDE} / CR${RADIO_CR_OVERRIDE})"
      return 0
    fi

    preset_index=$((choice_index - 3))
    if [ "$preset_index" -ge 0 ] && [ "$preset_index" -lt "${#preset_rows[@]}" ]; then
      IFS=$'\t' read -r title description freq bw sf cr <<< "${preset_rows[$preset_index]}"
      set_radio_overrides "$title" "$freq" "$bw" "$sf" "$cr"
      echo "Using radio setting: ${RADIO_SETTING_TITLE} (${RADIO_FREQ_OVERRIDE}MHz / SF${RADIO_SF_OVERRIDE} / BW${RADIO_BW_OVERRIDE} / CR${RADIO_CR_OVERRIDE})"
      return 0
    fi
  done
}

prompt_for_firmware_profile_settings() {
  local -a options=(
    "Cascade (default): power saving + RXPS on / WiFi power save=min / path.hash.mode=2 / loop.detect=minimal / cad=off / rxdelay=2 / agc.reset.interval=8 / advert.interval=0 / flood.advert.interval=83 / multi.acks=1 / companion.manual.add=1 / companion.autoadd=0"
    "Keep target defaults"
  )

  echo "Set firmware profile options:"
  while true; do
    print_numbered_menu "${options[@]}"
    prompt_menu_choice "Firmware profile" "${#options[@]}"
    if [ "$MENU_CHOICE" == "QUIT" ]; then
      echo "Cancelled."
      exit 1
    fi

    case "$MENU_CHOICE" in
      1)
        set_firmware_profile_override "cascade"
        echo "Using firmware profile: Cascade"
        return 0
        ;;
      2)
        clear_firmware_profile_overrides
        echo "Using target default firmware profile settings."
        return 0
        ;;
    esac
  done
}

get_env_metadata() {
  local env_name=$1
  local trimmed_env_name
  local board_part
  local variant_part
  local board_family
  local board_modifier
  local variant_label
  local tag_prefix

  trimmed_env_name=$(trim_trailing_underscores "$env_name")
  board_part=$trimmed_env_name
  variant_part=""

  shopt -s nocasematch
  # Split a raw env name into board and variant pieces using the normalized
  # suffix vocabulary defined near the top of the file.
  if [[ "$trimmed_env_name" =~ ^(.+)[_-](${ENV_VARIANT_SUFFIX_PATTERN})$ ]]; then
    board_part=${BASH_REMATCH[1]}
    variant_part=$(canonicalize_variant_suffix "${BASH_REMATCH[2]}")
  fi

  # Fold display and form-factor suffixes into the variant label so related
  # boards share one first-level menu entry.
  case "$board_part" in
    ikoka_handheld_nrf_e22_30dbm_096_rotated)
      board_family="$IKOKA_HANDHELD_NRF_BOARD_FAMILY"
      board_modifier="096_rotated"
      ;;
    ikoka_handheld_nrf_e22_30dbm_096)
      board_family="$IKOKA_HANDHELD_NRF_BOARD_FAMILY"
      board_modifier="096"
      ;;
    ikoka_handheld_nrf_e22_33dbm_096|ikoka_handheld_nrf_e22_400m33s_096)
      board_family=${board_part%_096}
      board_modifier="096"
      ;;
    ikoka_handheld_nrf)
      board_family="$IKOKA_HANDHELD_NRF_BOARD_FAMILY"
      board_modifier=""
      ;;
    *"$BOARD_MODIFIER_WITHOUT_DISPLAY")
      board_family=${board_part%"$BOARD_MODIFIER_WITHOUT_DISPLAY"}
      board_modifier="$BOARD_LABEL_WITHOUT_DISPLAY"
      ;;
    *"$BOARD_MODIFIER_LOGGING")
      board_family=${board_part%"$BOARD_MODIFIER_LOGGING"}
      board_modifier="$BOARD_LABEL_LOGGING"
      ;;
    *"$BOARD_MODIFIER_TFT")
      board_family=${board_part%"$BOARD_MODIFIER_TFT"}
      board_modifier="$BOARD_LABEL_TFT"
      ;;
    *"$BOARD_MODIFIER_EINK")
      board_family=${board_part%"$BOARD_MODIFIER_EINK"}
      board_modifier="$BOARD_LABEL_EINK"
      ;;
    *"$BOARD_MODIFIER_EINK_SUFFIX")
      board_family=${board_part%"$BOARD_MODIFIER_EINK_SUFFIX"}
      board_modifier="$BOARD_LABEL_EINK"
      ;;
    *)
      board_family=$board_part
      board_modifier=""
      ;;
  esac
  shopt -u nocasematch

  variant_label="$variant_part"
  if [ -n "$board_modifier" ]; then
    if [ -n "$variant_label" ]; then
      variant_label="${board_modifier}_${variant_label}"
    else
      variant_label="$board_modifier"
    fi
  fi

  if [ -z "$variant_label" ]; then
    variant_label="$DEFAULT_VARIANT_LABEL"
  fi

  case "$variant_part" in
    room_server*)
      tag_prefix="$TAG_PREFIX_ROOM_SERVER"
      ;;
    companion_radio_*)
      tag_prefix="$TAG_PREFIX_COMPANION"
      ;;
    repeater*)
      tag_prefix="$TAG_PREFIX_REPEATER"
      ;;
    sensor*)
      tag_prefix="$TAG_PREFIX_SENSOR"
      ;;
    *)
      tag_prefix=""
      ;;
  esac

  printf '%s\t%s\t%s\n' "$board_family" "$variant_label" "$tag_prefix"
}

get_metadata_field() {
  local env_name=$1
  local field_index=$2
  local metadata

  metadata=$(get_env_metadata "$env_name")
  case "$field_index" in
    1)
      echo "${metadata%%$'\t'*}"
      ;;
    2)
      metadata=${metadata#*$'\t'}
      echo "${metadata%%$'\t'*}"
      ;;
    3)
      echo "${metadata##*$'\t'}"
      ;;
  esac
}

get_board_family_for_env() {
  get_metadata_field "$1" 1
}

get_variant_name_for_env() {
  get_metadata_field "$1" 2
}

get_release_tag_prefix_for_env() {
  get_metadata_field "$1" 3
}

get_variants_for_board() {
  local board_family=$1
  local env

  while IFS= read -r env; do
    if [ "$(get_board_family_for_env "$env")" == "$board_family" ]; then
      echo "$env"
    fi
  done < <(get_interactive_build_targets) | sort_lines_case_insensitive
}

prompt_for_variant_for_board() {
  local board=$1
  local -A seen_variant_labels=()
  local variants
  local variant_labels
  local i
  local j

  mapfile -t variants < <(get_variants_for_board "$board")
  if [ ${#variants[@]} -eq 0 ]; then
    echo "No firmware variants were found for ${board}."
    return 1
  fi

  if [ ${#variants[@]} -eq 1 ]; then
    SELECTED_TARGET="${variants[0]}"
    return 0
  fi

  variant_labels=()
  for i in "${!variants[@]}"; do
    variant_labels[i]=$(get_variant_name_for_env "${variants[$i]}")
    seen_variant_labels["${variant_labels[$i]}"]=$(( ${seen_variant_labels["${variant_labels[$i]}"]:-0} + 1 ))
  done

  # Stop early if normalization would present the user with ambiguous labels.
  for i in "${!variant_labels[@]}"; do
    if [ "${seen_variant_labels["${variant_labels[$i]}"]}" -gt 1 ]; then
      echo "Ambiguous firmware variants detected for ${board}: ${variant_labels[$i]}"
      echo "The normalized menu labels are not unique for this board family."
      for j in "${!variants[@]}"; do
        echo "  ${variants[$j]}"
      done
      exit 1
    fi
  done

  echo "Select a firmware variant for ${board}:"
  while true; do
    print_numbered_menu "${variant_labels[@]}"
    prompt_menu_choice "Variant selection" "${#variant_labels[@]}" 1
    if [ "$MENU_CHOICE" == "BACK" ]; then
      return 1
    fi
    if [ "$MENU_CHOICE" == "QUIT" ]; then
      echo "Cancelled."
      exit 1
    fi

    SELECTED_TARGET="${variants[$((MENU_CHOICE - 1))]}"
    return 0
  done
}

prompt_for_board_target() {
  local -A seen_boards=()
  local boards=()
  local board
  local env

  if ! [ -t 0 ]; then
    echo "No command provided and no interactive terminal is available."
    global_usage
    exit 1
  fi

  if [ ${#ALL_PIO_ENVS[@]} -eq 0 ]; then
    echo "No PlatformIO environments were found."
    exit 1
  fi

  while IFS= read -r env; do
    board=$(get_board_family_for_env "$env")
    if [ -z "${seen_boards[$board]}" ]; then
      seen_boards["$board"]=1
      boards+=("$board")
    fi
  done < <(get_interactive_build_targets)

  mapfile -t boards < <(printf '%s\n' "${boards[@]}" | sort_lines_case_insensitive)

  echo "Select a board family:"
  while true; do
    print_numbered_menu "${boards[@]}"
    prompt_menu_choice "Board selection" "${#boards[@]}"
    if [ "$MENU_CHOICE" == "QUIT" ]; then
      echo "Cancelled."
      exit 1
    fi

    board=${boards[$((MENU_CHOICE - 1))]}
    if prompt_for_variant_for_board "$board"; then
      echo "Building firmware for ${SELECTED_TARGET}"
      return 0
    fi
  done
}

get_latest_version_from_tags() {
  local env_name=$1
  local tag_prefix
  local latest_tag
  local fallback_version

  fallback_version="${FALLBACK_VERSION_PREFIX}-$(date "${FALLBACK_VERSION_DATE_FORMAT}")"
  tag_prefix=$(get_release_tag_prefix_for_env "$env_name")
  if [ -z "$tag_prefix" ]; then
    echo "$fallback_version"
    return 0
  fi

  latest_tag=$(git tag --list "${tag_prefix}-v*" --sort=-version:refname | head -n 1)
  if [ -z "$latest_tag" ]; then
    echo "$fallback_version"
    return 0
  fi

  echo "${latest_tag#"${tag_prefix}"-}"
}

refresh_firmware_version_tags() {
  local tag_remote

  if [ "$FIRMWARE_VERSION_EXPLICIT" -eq 1 ] \
      || [ -n "${FIRMWARE_VERSION:-}" ]; then
    return 0
  fi

  if ! git rev-parse --is-inside-work-tree >/dev/null 2>&1; then
    echo "WARNING: not in a git worktree; using existing local version tags." >&2
    return 0
  fi
  if git remote get-url upstream >/dev/null 2>&1; then
    tag_remote="upstream"
  elif git remote get-url origin >/dev/null 2>&1; then
    tag_remote="origin"
  else
    echo "WARNING: no upstream or origin git remote is available; using existing local version tags." >&2
    return 0
  fi

  echo "Refreshing firmware version tags from ${tag_remote}..."
  if ! GIT_TERMINAL_PROMPT=0 git fetch --quiet --tags "$tag_remote"; then
    echo "WARNING: unable to refresh tags from ${tag_remote}; using existing local version tags." >&2
  fi
}

derive_default_firmware_version() {
  local env_name=$1
  local base_version

  base_version=$(get_latest_version_from_tags "$env_name")
  case "$base_version" in
    *-dev|dev-*)
      echo "$base_version"
      ;;
    *)
      echo "${base_version}-dev"
      ;;
  esac
}

derive_default_firmware_version_for_targets() {
  local target
  local tag_prefix
  local candidate_version
  local fallback_version
  local -a candidate_versions=()
  local -a sorted_versions=()
  local -A seen_tag_prefixes=()

  fallback_version="${FALLBACK_VERSION_PREFIX}-$(date "${FALLBACK_VERSION_DATE_FORMAT}")"

  for target in "$@"; do
    tag_prefix=$(get_release_tag_prefix_for_env "$target")
    if [ -n "$tag_prefix" ]; then
      if [ -n "${seen_tag_prefixes[$tag_prefix]+x}" ]; then
        continue
      fi
      seen_tag_prefixes["$tag_prefix"]=1
    fi

    candidate_version=$(derive_default_firmware_version "$target")
    candidate_versions+=("$candidate_version")
  done

  if [ ${#candidate_versions[@]} -eq 0 ]; then
    echo "$fallback_version"
    return 0
  fi

  mapfile -t sorted_versions < <(printf '%s\n' "${candidate_versions[@]}" | sort -u -V)
  echo "${sorted_versions[$((${#sorted_versions[@]} - 1))]}"
}

get_output_firmware_version_suffix() {
  local output_dir=${1:-$OUTPUT_DIR}
  local filename
  local candidate_suffix
  local selected_suffix=""
  local found_suffix=0
  local artifact_pattern='-v[0-9]+\.[0-9]+\.[0-9]+(-[[:alnum:]_.-]+)?-[[:xdigit:]]{7,40}(-merged)?\.(bin|hex|uf2|zip)$'

  if ! [ -d "$output_dir" ]; then
    return 1
  fi

  while IFS= read -r filename; do
    if ! [[ "$filename" =~ $artifact_pattern ]]; then
      continue
    fi

    candidate_suffix=${BASH_REMATCH[1]}
    if [ "$found_suffix" -eq 0 ]; then
      selected_suffix=$candidate_suffix
      found_suffix=1
    elif [ "$candidate_suffix" != "$selected_suffix" ]; then
      # Mixed firmware suffixes make the intended default ambiguous.
      return 1
    fi
  done < <(find "$output_dir" -maxdepth 1 -type f -printf '%f\n')

  # Empty and ordinary -dev suffixes add no information beyond the tag-derived
  # suggestion. Only carry a custom label forward.
  if [ "$found_suffix" -eq 0 ] \
      || [ -z "$selected_suffix" ] \
      || [ "$selected_suffix" == "-dev" ]; then
    return 1
  fi

  printf '%s\n' "$selected_suffix"
}

apply_output_firmware_version_suffix() {
  local suggested_version=$1
  local output_suffix

  if ! output_suffix=$(get_output_firmware_version_suffix "$OUTPUT_DIR"); then
    printf '%s\n' "$suggested_version"
    return 0
  fi

  # Preserve the newly tag-derived numeric version while replacing its generic
  # prerelease label with the custom label from the previous output artifacts.
  if [[ "$suggested_version" =~ ^(v[0-9]+\.[0-9]+\.[0-9]+)(-[[:alnum:]_.-]+)?$ ]]; then
    printf '%s%s\n' "${BASH_REMATCH[1]}" "$output_suffix"
  else
    printf '%s\n' "$suggested_version"
  fi
}

extract_firmware_version_from_artifact_filename() {
  local filename=${1##*/}
  local stem
  local version
  local i
  local -a filename_parts=()

  case "$filename" in
    *.capabilities.json)
      stem=${filename%.capabilities.json}
      ;;
    *.bin|*.hex|*.uf2|*.zip)
      stem=${filename%.*}
      stem=${stem%-merged}
      ;;
    *)
      return 1
      ;;
  esac

  # Every collected artifact ends in the source commit. Remove it first so a
  # hyphenated prerelease/custom version can be returned intact.
  if ! [[ "$stem" =~ ^(.+)-[[:xdigit:]]{7,40}$ ]]; then
    return 1
  fi
  stem=${BASH_REMATCH[1]}

  IFS='-' read -r -a filename_parts <<< "$stem"
  for ((i = 0; i < ${#filename_parts[@]}; i++)); do
    if [[ "${filename_parts[$i]}" =~ ^v?[0-9]+(\.[0-9]+){2,}$ ]] \
        || { [ "${filename_parts[$i]}" = "$FALLBACK_VERSION_PREFIX" ] \
          && [ $((i + 1)) -lt ${#filename_parts[@]} ] \
          && [[ "${filename_parts[$((i + 1))]}" =~ ^[0-9]{4}$ ]]; }; then
      local IFS='-'
      version="${filename_parts[*]:$i}"
      printf '%s\n' "$version"
      return 0
    fi
  done

  return 1
}

get_latest_output_firmware_version() {
  local output_dir=${1:-$OUTPUT_DIR}
  local artifact_filename
  local _timestamp
  local version

  if ! [ -d "$output_dir" ]; then
    return 1
  fi

  # Prefer the newest artifact when a resumed/partial build left more than one
  # release in OUTPUT_DIR. Duplicate files from one build all resolve to the
  # same version and are harmless.
  while IFS=$'\t' read -r _timestamp artifact_filename; do
    if version=$(extract_firmware_version_from_artifact_filename "$artifact_filename"); then
      printf '%s\n' "$version"
      return 0
    fi
  done < <(
    find "$output_dir" -maxdepth 1 -type f \
      \( -name '*.capabilities.json' -o -name '*.bin' -o -name '*.hex' \
        -o -name '*.uf2' -o -name '*.zip' \) \
      -printf '%T@\t%f\n' | sort -nr -k1,1
  )

  return 1
}

prompt_for_firmware_version() {
  local prompt_label=$1
  local result_var=$2
  local suggested_version=${3:-}
  local entered_version

  if [ -z "$suggested_version" ]; then
    suggested_version=$(derive_default_firmware_version "$prompt_label")
  fi

  if ! [ -t 0 ]; then
    printf -v "$result_var" '%s' "$suggested_version"
    return 0
  fi

  echo "Suggested firmware version for ${prompt_label}: ${suggested_version}"
  read -r -e -i "${suggested_version}" -p "Firmware version: " entered_version
  printf -v "$result_var" '%s' "${entered_version:-$suggested_version}"
}

prompt_to_use_or_edit_output_version() {
  local prompt_label=$1
  local result_var=$2
  local detected_version=$3
  local edited_version
  local options=(
    "Use detected version: ${detected_version}"
    "Edit firmware version"
  )

  echo "Detected firmware version in ${OUTPUT_DIR}: ${detected_version}"
  while true; do
    print_numbered_menu "${options[@]}"
    prompt_menu_choice "Firmware version" "${#options[@]}"
    case "$MENU_CHOICE" in
      1)
        printf -v "$result_var" '%s' "$detected_version"
        echo "Using firmware version: ${detected_version}"
        return 0
        ;;
      2)
        prompt_for_firmware_version \
          "$prompt_label" edited_version "$detected_version"
        printf -v "$result_var" '%s' "$edited_version"
        return 0
        ;;
      QUIT)
        echo "Cancelled."
        exit 1
        ;;
    esac
  done
}

prompt_for_resolved_firmware_version() {
  local prompt_label
  local selected_version=${FIRMWARE_VERSION:-}
  local output_version=""

  if [ ${#RESOLVED_BUILD_TARGETS[@]} -eq 0 ]; then
    return 0
  fi

  if [ "$FIRMWARE_VERSION_EXPLICIT" -eq 1 ]; then
    echo "Using firmware version from --firmware-version: ${FIRMWARE_VERSION}"
    return 0
  fi

  if ! [ -t 0 ]; then
    return 0
  fi

  if [ ${#RESOLVED_BUILD_TARGETS[@]} -eq 1 ]; then
    prompt_label="${RESOLVED_BUILD_TARGETS[0]}"
  else
    prompt_label="${#RESOLVED_BUILD_TARGETS[@]} build targets"
  fi

  if [ -z "$selected_version" ] \
      && output_version=$(get_latest_output_firmware_version "$OUTPUT_DIR"); then
    prompt_to_use_or_edit_output_version \
      "$prompt_label" selected_version "$output_version"
  else
    if [ -z "$selected_version" ]; then
      selected_version=$(derive_default_firmware_version_for_targets "${RESOLVED_BUILD_TARGETS[@]}")
      selected_version=$(apply_output_firmware_version_suffix "$selected_version")
    fi
    prompt_for_firmware_version "$prompt_label" selected_version "$selected_version"
  fi
  FIRMWARE_VERSION=$selected_version
  export FIRMWARE_VERSION
}

get_pio_envs_containing_string() {
  local env

  shopt -s nocasematch
  # Search the complete supported target set, including generated aliases such
  # as each board's constrained LoRa-OTA repeater build. ALL_PIO_ENVS only
  # contains concrete PlatformIO environments and would silently omit aliases.
  for env in "${SUPPORTED_PIO_ENVS[@]}"; do
    if [[ "$env" == *${1}* ]]; then
      echo "$env"
    fi
  done
  shopt -u nocasematch
}

get_supported_pio_envs() {
  if [ ${#SUPPORTED_PIO_ENVS[@]} -gt 0 ]; then
    printf '%s\n' "${SUPPORTED_PIO_ENVS[@]}"
  fi
}

get_pio_envs_ending_with_string() {
  local suffix=$1
  local env

  shopt -s nocasematch
  for env in "${SUPPORTED_PIO_ENVS[@]}"; do
    if is_supported_build_env "$env" \
        && ! is_redundant_bulk_build_target "$env" \
        && [[ "$env" == *${suffix} ]]; then
      printf '%s\n' "$env"
    fi
  done
  shopt -u nocasematch
}

get_deployed_lora_ota_compatibility_targets() {
  # These exact target names have distinct OTA IDs embedded in already
  # deployed RAK4631 Serial1/Serial2 bridge images. The merged repeater is the
  # recommended image for new installs, but it cannot address those nodes.
  # Continue publishing an image bearing each legacy ID unless a future,
  # explicitly compatible protocol migrates the installed identity.
  printf '%s\n' \
    RAK_4631_repeater_bridge_rs232_serial1_lora_ota_no_external_sensors \
    RAK_4631_repeater_bridge_rs232_serial2_lora_ota_no_external_sensors
}

is_deployed_lora_ota_compatibility_target() {
  case "${1,,}" in
    rak_4631_repeater_bridge_rs232_serial1_lora_ota_no_external_sensors|\
    rak_4631_repeater_bridge_rs232_serial2_lora_ota_no_external_sensors)
      return 0
      ;;
  esac
  return 1
}

print_release_firmware_targets() {
  case "$1" in
    get-companion-firmwares-to-build)
      get_pio_envs_ending_with_string "_companion_radio_usb"
      get_pio_envs_ending_with_string "_companion_radio_ble"
      # Full Companion supplies every ordinary attached transport and
      # source-only mOTA in one image. Dual-CDC boards use a separate logging
      # port; single-TTY boards switch that port between Binary Companion and
      # an input-capable plaintext logging terminal.
      local env_name
      for env_name in "${SUPPORTED_PIO_ENVS[@]}"; do
        if is_companion_radio_full_target "$env_name" \
            && ! is_redundant_bulk_build_target "$env_name"; then
          printf '%s\n' "$env_name"
        fi
      done
      ;;
    get-repeater-firmwares-to-build)
      get_pio_envs_ending_with_string "_repeater"
      local qspi_target
      for qspi_target in "${SUPPORTED_PIO_ENVS[@]}"; do
        if [[ "$qspi_target" == *_repeater_lora_ota ]] \
            && ! is_redundant_bulk_build_target "$qspi_target"; then
          printf '%s\n' "$qspi_target"
        fi
      done
      # MeshTower keeps its deployed SD target identity as the one canonical
      # repeater recipe, including when SD staging falls back to internal staging.
      if is_supported_build_env "Heltec_tower_v2_sdcard_repeater_lora_ota_no_external_sensors"; then
        printf '%s\n' "Heltec_tower_v2_sdcard_repeater_lora_ota_no_external_sensors"
      fi
      # These full-sensor targets are distinct hardware/bootloader contracts,
      # not generated lean OTA aliases, so tagged repeater releases must ship
      # them explicitly alongside the canonical standard repeaters.
      if is_supported_build_env "RAK_4631_repeater_rak15001_slot_c_lora_ota"; then
        printf '%s\n' "RAK_4631_repeater_rak15001_slot_c_lora_ota"
      fi
      if is_supported_build_env "RAK_4631_repeater_w25q16_lora_ota"; then
        printf '%s\n' "RAK_4631_repeater_w25q16_lora_ota"
      fi
      if is_supported_build_env "RAK_3401_repeater_rak13302_w25q16_lora_ota"; then
        printf '%s\n' "RAK_3401_repeater_rak13302_w25q16_lora_ota"
      fi
      # One install image per RAK core now covers its matched internal and
      # external staging choices. Older exact-identity targets remain as
      # compatibility assets for nodes already installed in the field.
      if is_supported_build_env "RAK_4631_repeater_unified_lora_ota"; then
        printf '%s\n' "RAK_4631_repeater_unified_lora_ota"
      fi
      if is_supported_build_env "RAK_3401_repeater_unified_lora_ota"; then
        printf '%s\n' "RAK_3401_repeater_unified_lora_ota"
      fi
      # Functional consolidation does not change an installed image's mOTA
      # target ID. Keep exact Serial1/Serial2 bridge identities publishable as
      # compatibility assets while recommending the merged image for USB/new
      # installs and hiding these legacy profiles in the firmware picker.
      local compatibility_target
      while IFS= read -r compatibility_target; do
        if is_supported_build_env "$compatibility_target"; then
          printf '%s\n' "$compatibility_target"
        fi
      done < <(get_deployed_lora_ota_compatibility_targets)
      ;;
    get-room-server-firmwares-to-build)
      get_pio_envs_ending_with_string "_room_server"
      for env_name in "${SUPPORTED_PIO_ENVS[@]}"; do
        if is_room_server_role_target "$env_name" \
        && { is_lora_ota_no_external_sensors_target "$env_name" \
          || [[ "$env_name" == *_room_server_lora_ota ]]; } \
        && ! is_redundant_bulk_build_target "$env_name"; then
          printf '%s\n' "$env_name"
        fi
      done
      ;;
    *)
      return 1
      ;;
  esac
}

get_pio_envs_for_variant_role() {
  local role=$1
  local env
  local variant_name

  for env in "${SUPPORTED_PIO_ENVS[@]}"; do
    if ! is_supported_build_env "$env"; then
      continue
    fi

    variant_name=$(get_variant_name_for_env "$env")
    case "$role:$variant_name" in
      companion:companion_radio_*|companion:*_companion_radio_*)
        echo "$env"
        ;;
      repeater:repeater*|repeater:*_repeater*)
        echo "$env"
        ;;
      room_server:room_server*|room_server:*_room_server*)
        echo "$env"
        ;;
      sensor:sensor*|sensor:*_sensor*)
        echo "$env"
        ;;
      kiss:kiss_modem|kiss:*_kiss_modem)
        echo "$env"
        ;;
    esac
  done
}

is_kiss_modem_target() {
  case "$(get_variant_name_for_env "$1")" in
    kiss_modem|*_kiss_modem)
      return 0
      ;;
    *)
      return 1
      ;;
  esac
}

requires_wireless_self_update() {
  # KISS firmware is a host-controlled radio modem, not a standalone node.
  # It deliberately has no application updater: the connected host performs
  # any firmware maintenance over its wired programming interface. Building
  # it with --include-kiss must not misrepresent that as an OTA regression.
  [ "${REQUIRE_OTA_UPDATES:-0}" = "1" ] \
    && ! is_companion_build "$1" \
    && ! is_kiss_modem_target "$1"
}

is_bluetooth_target() {
  case "$(get_variant_name_for_env "$1")" in
    companion_radio_ble|*_companion_radio_ble)
      return 0
      ;;
  esac

  case "${1,,}" in
    *companion_radio_ble*|*companion_ble*)
      return 0
      ;;
    *)
      return 1
      ;;
  esac
}

filter_out_kiss_modem_targets() {
  local target
  local -a filtered_targets=()

  for target in "${RESOLVED_BUILD_TARGETS[@]}"; do
    if ! is_kiss_modem_target "$target"; then
      filtered_targets+=("$target")
    fi
  done

  RESOLVED_BUILD_TARGETS=("${filtered_targets[@]}")
}

is_lora_ota_only_target() {
  local target_lc=${1,,}
  [[ "$target_lc" == *lora_ota* ]]
}

is_xiao_qspi_combined_repeater_target() {
  local env_name=$1

  [ "${PIO_ENV_PLATFORM_BY_NAME[$env_name]:-}" = "NRF52_PLATFORM" ] \
    && [ "${PIO_ENV_BOARD_BY_NAME[$env_name]:-}" = "seeed-xiao-afruitnrf52-nrf52840" ] \
    && [ "${PIO_ENV_QSPI_OTA_BY_NAME[$env_name]:-0}" = "1" ] \
    && { [[ "${env_name,,}" == *_repeater ]] \
         || [[ "${env_name,,}" == *_repeater_ ]]; }
}

is_xiao_qspi_canonical_repeater_build() {
  is_xiao_qspi_combined_repeater_target "$1" \
    && { [ "$BUILD_PROFILE_FOR_TARGET" = "standard" ] \
         || [ -n "${NRF52_OTA_SENSOR_PROFILE:-}" ]; } \
    && { [ -z "$FIRMWARE_FILENAME_INFIX" ] \
         || [ -n "${NRF52_OTA_SENSOR_PROFILE:-}" ]; }
}

is_lora_ota_no_external_sensors_target() {
  local target_lc=${1,,}
  [[ "$target_lc" == *lora_ota_no_external_sensors ]]
}

is_rak_i2c_voltage_monitor_ota_target() {
  local target_lc=${1,,}

  if [ -n "${NRF52_OTA_SENSOR_PROFILE:-}" ]; then
    case "$target_lc" in rak_3401_*|rak_4631_*) return 0 ;; esac
  fi
  case "$target_lc" in
    rak_3401_*lora_ota_no_external_sensors|rak_4631_*lora_ota_no_external_sensors)
      return 0
      ;;
    *)
      return 1
      ;;
  esac
}

is_rak_gps_retaining_ota_target() {
  local target_lc=${1,,}

  if [ -n "${NRF52_OTA_SENSOR_PROFILE:-}" ]; then
    case "$target_lc" in
      rak_3401_*bridge_rs232_serial1*|rak_4631_*bridge_rs232_serial1*) return 1 ;;
      rak_3401_*|rak_4631_*) return 0 ;;
    esac
  fi
  # Serial1 is the RAK12501 UART on RAK3401/RAK4631. The RS-232 bridge owns
  # that port instead, so its reduced profile intentionally uses the INA-only
  # recipe and must not promise or require the WisBlock GPS provider.
  case "$target_lc" in
    rak_3401_repeater_lora_ota_no_external_sensors|\
    rak_3401_sensor_lora_ota_no_external_sensors|\
    rak_4631_repeater_lora_ota_no_external_sensors|\
    rak_4631_repeater_bridge_rs232_serial2_lora_ota_no_external_sensors|\
    rak_4631_room_server_ethernet_lora_ota_no_external_sensors|\
    rak_4631_sensor_lora_ota_no_external_sensors)
      return 0
      ;;
    *)
      return 1
      ;;
  esac
}

is_logging_size_constrained_target() {
  case "$1" in
    Tiny_Relay_companion_radio_usb|Tiny_Relay_repeater|RAK_3x72_companion_radio_usb|RAK_3x72_repeater|wio-e5_companion_radio_usb|wio-e5_repeater|wio-e5-repeater_bridge_rs232|wio-e5-mini_companion_radio_usb|wio-e5-mini_repeater|wio-e5-mini_sensor)
      return 0
      ;;
    *)
      return 1
      ;;
  esac
}

prompt_for_kiss_modem_build_policy() {
  local kiss_count=0
  local target
  local choice

  for target in "${RESOLVED_BUILD_TARGETS[@]}"; do
    if is_kiss_modem_target "$target"; then
      kiss_count=$((kiss_count + 1))
    fi
  done

  if [ "$kiss_count" -eq 0 ]; then
    return 0
  fi

  case "$KISS_MODE_OVERRIDE" in
    skip)
      filter_out_kiss_modem_targets
      echo "Skipped ${kiss_count} KISS modem target(s)."
      return 0
      ;;
    build)
      echo "Including ${kiss_count} KISS modem target(s)."
      return 0
      ;;
  esac

  if ! [ -t 0 ]; then
    filter_out_kiss_modem_targets
    echo "Skipped ${kiss_count} KISS modem target(s) by default; use --include-kiss to build them."
    return 0
  fi

  while true; do
    read -r -p "KISS modem targets found: ${kiss_count}. Build or skip them? [build/skip] (default: skip): " choice
    choice=${choice,,}
    if [ -z "$choice" ]; then
      choice="skip"
    fi

    case "$choice" in
      build)
        KISS_MODE_OVERRIDE="build"
        echo "Including ${kiss_count} KISS modem target(s)."
        return 0
        ;;
      skip)
        KISS_MODE_OVERRIDE="skip"
        filter_out_kiss_modem_targets
        echo "Skipped ${kiss_count} KISS modem target(s)."
        return 0
        ;;
      *)
        echo "Invalid selection. Choose 'build' or 'skip'."
        ;;
    esac
  done
}

normalize_resume_build_output() {
  case "${RESUME_BUILD_OUTPUT,,}" in
    1|true|yes|y|on|resume)
      RESUME_BUILD_OUTPUT=1
      ;;
    *)
      RESUME_BUILD_OUTPUT=0
      ;;
  esac
}

prompt_for_logging_matrix_output_policy() {
  local default_policy=${1:-clean}
  local choice file_count file_label

  case "$default_policy" in
    resume|clean) ;;
    *) default_policy="clean" ;;
  esac

  normalize_resume_build_output

  if [ "$OUTPUT_POLICY_EXPLICIT" -eq 1 ]; then
    if [ "$RESUME_BUILD_OUTPUT" == "1" ]; then
      echo "Using --resume for existing profile-build output."
    else
      echo "Using --clean for profile-build output."
    fi
    return 0
  fi

  if ! [ -d "$OUTPUT_DIR" ]; then
    RESUME_BUILD_OUTPUT=0
    return 0
  fi

  file_count=$(find "$OUTPUT_DIR" -type f -printf '.' | wc -c)
  file_count=$((file_count))
  if [ "$file_count" -eq 1 ]; then
    file_label="file"
  else
    file_label="files"
  fi

  if ! [ -t 0 ]; then
    if [ "$default_policy" = "resume" ]; then
      RESUME_BUILD_OUTPUT=1
    fi
    if [ "$RESUME_BUILD_OUTPUT" == "1" ]; then
      echo "Resuming previous profile-build output in ${OUTPUT_DIR} (${file_count} ${file_label})."
    fi
    return 0
  fi

  while true; do
    read -r -p "Output directory '${OUTPUT_DIR}' exists with ${file_count} ${file_label}. Resume previous profile-build progress or clean it? [resume/clean] (default: ${default_policy}): " choice
    choice=${choice,,}
    if [ -z "$choice" ]; then
      choice=$default_policy
    fi

    case "$choice" in
      resume)
        RESUME_BUILD_OUTPUT=1
        return 0
        ;;
      clean)
        RESUME_BUILD_OUTPUT=0
        return 0
        ;;
      *)
        echo "Invalid selection. Choose 'resume' or 'clean'."
        ;;
    esac
  done
}

get_platform_for_env() {
  local env_name=$1

  if [ -n "${PIO_ENV_PLATFORM_BY_NAME[$env_name]+x}" ]; then
    echo "${PIO_ENV_PLATFORM_BY_NAME[$env_name]}"
    return 0
  fi

  # PlatformIO exposes project config as JSON; scan the selected env's
  # build_flags to recover the platform token used for artifact collection.
  # Feed the cached JSON via stdin to avoid shell echo quirks and argv/env size limits.
  python3 -c "
import sys, json, re
data = json.load(sys.stdin)
for section, options in data:
    if section == 'env:$env_name':
        for key, value in options:
            if key == 'build_flags':
                for flag in value:
                    match = re.search(r'($SUPPORTED_PLATFORM_PATTERN)', flag)
                    if match:
                        print(match.group(1))
                        sys.exit(0)
" <<<"$PIO_CONFIG_JSON"
}

is_supported_platform() {
  local env_platform=$1

  [[ "$env_platform" =~ ^(${SUPPORTED_PLATFORM_PATTERN})$ ]]
}

is_known_pio_env() {
  local env_name=$1
  local env

  # Synthetic LoRa-OTA environments build their recorded base PlatformIO
  # environment with a constrained flag profile, so they intentionally do not
  # appear in `pio project config`.
  if [ -n "${PIO_ENV_BUILD_BASE_BY_NAME[$env_name]+x}" ]; then
    return 0
  fi

  for env in "${ALL_PIO_ENVS[@]}"; do
    if [ "$env" == "$env_name" ]; then
      return 0
    fi
  done

  return 1
}

is_supported_build_env() {
  local env_name=$1

  [ -n "${PIO_ENV_PLATFORM_BY_NAME[$env_name]+x}" ]
}

get_pio_build_env() {
  local env_name=$1
  echo "${PIO_ENV_BUILD_BASE_BY_NAME[$env_name]:-$env_name}"
}

is_mqtt_bridge_target() {
  [ "${PIO_ENV_MQTT_BY_NAME[$1]:-0}" == "1" ]
}

get_mqtt_enabled_target() {
  local target=$1

  if is_mqtt_bridge_target "$target"; then
    echo "$target"
  elif is_mqtt_bridge_target "${target}_mqtt"; then
    echo "${target}_mqtt"
  elif is_mqtt_bridge_target "${target}_observer_mqtt"; then
    echo "${target}_observer_mqtt"
  else
    return 1
  fi
}

get_mqtt_disabled_target() {
  local target=$1
  local candidate=$target

  if is_mqtt_bridge_target "$target"; then
    if [[ "$target" == *_observer_mqtt ]]; then
      candidate=${target%_observer_mqtt}
    elif [[ "$target" == *_companion_radio_wifi_mqtt ]]; then
      candidate=${target%_mqtt}
    else
      return 1
    fi
  fi

  if ! is_supported_build_env "$candidate" || is_mqtt_bridge_target "$candidate"; then
    return 1
  fi
  echo "$candidate"
}

get_unified_full_infrastructure_target() {
  local target=$1
  local candidate
  local base=${target%_}
  local mqtt_base=$base

  [ "${PIO_ENV_PLATFORM_BY_NAME[$target]:-}" = "ESP32_PLATFORM" ] || return 1
  # A Full ESP-NOW bridge is the same combined infrastructure image as the
  # matching WiFi/MQTT observer. Preserve the ESP-NOW target as an accepted
  # input, but resolve it to the MQTT recipe which supplies WiFi, TLS, and the
  # bridge implementation; the Full overlay adds ESP-NOW back in below.
  case "${mqtt_base,,}" in
    *_repeater_bridge_espnow) mqtt_base=${mqtt_base%_bridge_espnow} ;;
  esac
  # EoRa's deployed normal identity capitalizes Repeater, while upstream's
  # observer recipe does not. Normalize only the feature-base lookup, never
  # the logical target name whose spelling determines the on-air mOTA ID.
  case "$mqtt_base" in
    Ebyte_EoRa-S3_Repeater) mqtt_base=Ebyte_EoRa-S3_repeater ;;
  esac
  case "${mqtt_base,,}" in
    *_repeater|*_room_server|*_repeater_observer_mqtt|*_room_server_observer_mqtt) ;;
    *) return 1 ;;
  esac

  # These plain Full recipes retain more routing capacity than their MQTT
  # siblings (T-Beam flood rules / room neighbors, TLora repeater neighbors).
  # T-Beam keeps the observer as its ordinary release choice. TLora retains
  # both identities: its UART cannot fit alongside MQTT and ESP-NOW.
  case "${mqtt_base,,}" in
    tbeam_repeater|tbeam_sx1262_repeater|tbeam_sx1276_repeater|\
    tbeam_room_server|tbeam_sx1262_room_server|tbeam_sx1276_room_server|\
    lilygo_tlora_v2_1_1_6_repeater) return 1 ;;
  esac

  # Some exact hardware recipes have a trailing underscore on either side.
  # Require the same board as well as the same role/hardware name; never fold
  # a display, radio, storage, Ethernet, or serial-bridge variant into this.
  for candidate in "$target" "${mqtt_base}_observer_mqtt" "${mqtt_base}_observer_mqtt_"; do
    if is_mqtt_bridge_target "$candidate" \
        && supports_esp32_full_build "$candidate" \
        && [ -n "${PIO_ENV_BOARD_BY_NAME[$target]:-}" ] \
        && [ "${PIO_ENV_BOARD_BY_NAME[$target]}" = "${PIO_ENV_BOARD_BY_NAME[$candidate]:-}" ]; then
      printf '%s\n' "$candidate"
      return 0
    fi
  done
  return 1
}

# A canonical FULL release keeps the logical target's mOTA identity while it
# may compile the matching observer recipe for its MQTT/TLS/ESP-NOW sources.
# Same-partition targets can receive that image through mOTA. Partition-
# migration targets require their merged image to be flashed once first, but
# then use this same normal-target identity for every later FULL update. If a
# board has no matching observer recipe, its own source tree remains the Full
# build base.
get_exact_identity_full_pio_env() {
  local env_name=$1
  local candidate=""

  # Many Full Companions are generated logical targets whose combined recipe
  # compiles an exact USB/BLE/WiFi environment. Preserve that registered base.
  if is_companion_radio_full_target "$env_name"; then
    get_pio_build_env "$env_name"
    return 0
  fi

  is_esp32_canonical_full_release_target "$env_name" || {
    printf '%s\n' "$env_name"
    return 0
  }

  candidate=$(get_unified_full_infrastructure_target "$env_name") || candidate=""
  if [ -n "$candidate" ] \
      && supports_esp32_full_build "$candidate" \
      && [ "${PIO_ENV_BOARD_BY_NAME[$candidate]:-}" = "${PIO_ENV_BOARD_BY_NAME[$env_name]:-}" ]; then
    printf '%s\n' "$candidate"
  else
    printf '%s\n' "$env_name"
  fi
}

# A legacy observer FULL image can make one automatic OTA hop to the ordinary
# target whose exact-identity FULL image now replaces it. The old image keeps
# its own target ID until that hop, so deployed nodes remain discoverable and
# manual pulls stay target-specific. Only same-partition policy targets get an
# alias; partition-changing targets must continue through their existing path.
get_exact_identity_full_migration_target() {
  local env_name=$1
  local successor=""

  case "${env_name,,}" in
    *_observer_mqtt)
      successor=${env_name%_observer_mqtt}
      ;;
    *_observer_mqtt_)
      successor=${env_name%_observer_mqtt_}
      ;;
    *)
      return 1
      ;;
  esac

  is_esp32_full_only_bulk_target "$env_name" || return 1
  is_esp32_full_only_bulk_target "$successor" || return 1
  [ "$(get_exact_identity_full_pio_env "$successor")" = "$env_name" ] || return 1
  printf '%s\n' "$successor"
}

# Full repeaters carry ESP-NOW as a runtime transport. Plain room servers and
# companions use different bridge wiring; only their existing MQTT recipes
# support this overlay. Capacity exceptions keep their dedicated bridge image.
supports_esp32_full_shared_espnow() {
  local env_name=$1
  [ "${PIO_ENV_PLATFORM_BY_NAME[$env_name]:-}" = "ESP32_PLATFORM" ] \
    && supports_esp32_full_build "$env_name" \
    && ! is_esp32_companion_build "$env_name" \
    && { is_mqtt_bridge_target "$env_name" || is_repeater_role_target "$env_name"; } || return 1
  # Primary ESP-NOW radios already own the SDK callbacks and packet transport.
  # A second bridge instance would conflict with that radio, not add a mode.
  # The Indicator LoRa board inherits the ESP-NOW board's original declaration
  # followed by -UMESH_PRIMARY_ESPNOW. Inspect effective definitions rather
  # than mistaking that overridden declaration for a live radio owner.
  ! pio_env_has_effective_define "$env_name" MESH_PRIMARY_ESPNOW \
    && ! pio_env_has_effective_define "$env_name" MESH_ESPNOW_RADIO
}

apply_esp32_full_shared_bridge_profile() {
  local env_name=$1
  local target=${2:-$env_name}

  [ "$ESP32_FULL_BUILD" = "1" ] \
    && supports_esp32_full_shared_espnow "$env_name" || return 0

  # Keep historical dedicated bridge defaults and MQTT observer behavior.
  # Newly combined ordinary repeaters start with ESP-NOW off, including when
  # upgrading preferences written before an ESP-NOW runtime setting existed.
  if ! is_mqtt_bridge_target "$target" \
      && ! pio_env_option_contains "$target" build_flags "WITH_ESPNOW_BRIDGE"; then
    export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -DESPNOW_BRIDGE_MERGED=1"
  fi
  export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -DWITH_ESPNOW_BRIDGE=1"
  append_platformio_build_src_filter "+<helpers/bridges/ESPNowBridge.cpp>"
  record_build_capability "bridge.espnow"
  # UDP is a default-off infrastructure repeater service. It shares saved
  # station credentials and never belongs to companions or room servers.
  if is_repeater_role_target "$env_name"; then
    export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -DWITH_UDP_BRIDGE=1"
    append_platformio_build_src_filter "+<helpers/bridges/UDPBridge.cpp>"
    append_platformio_build_src_filter "+<helpers/UDPBridgeSettings.cpp>"
    record_build_capability "bridge.udp"
  fi
}

configure_unified_full_infrastructure_output() {
  [ "$ESP32_FULL_BUILD" = "1" ] && is_mqtt_bridge_target "$1" || return 0
  case "${1,,}" in
    *_repeater_observer_mqtt|*_repeater_observer_mqtt_|\
    *_room_server_observer_mqtt|*_room_server_observer_mqtt_) ;;
    *) return 0 ;;
  esac
  # A direct/auto observer build and a matrix build must produce the same
  # runtime-selectable artifact, not MQTT-only and USB+MQTT Full twins.
  MESHDEBUG_OVERRIDE="off"
  PACKET_LOGGING_OVERRIDE="on"
  MQTT_BRIDGE_OVERRIDE="on"
  MQTT_DEBUG_OVERRIDE="off"
  FIRMWARE_FILENAME_INFIX="full-usb-wifi"
}

normalize_resolved_targets_for_mqtt() {
  local command=$1
  local target
  local candidate
  local skipped_count=0
  local -a candidates=("${RESOLVED_BUILD_TARGETS[@]}")
  local -a normalized_targets=()
  local -A seen_targets=()

  if [ "${MQTT_BRIDGE_OVERRIDE,,}" == "on" ]; then
    case "$command" in
      build-repeater-firmwares)
        for target in "${SUPPORTED_PIO_ENVS[@]}"; do
          if is_mqtt_bridge_target "$target" && [[ "$target" == *_repeater_observer_mqtt ]]; then
            candidates+=("$target")
          fi
        done
        ;;
      build-room-server-firmwares)
        for target in "${SUPPORTED_PIO_ENVS[@]}"; do
          if is_mqtt_bridge_target "$target" && [[ "$target" == *_room_server_observer_mqtt ]]; then
            candidates+=("$target")
          fi
        done
        ;;
    esac
  fi

  for target in "${candidates[@]}"; do
    candidate=""
    if is_companion_radio_full_target "$target"; then
      # Full is already the board's one runtime-configurable transport image,
      # so never swap it for a second artifact or compile a different feature
      # set under the same name. Keep it for MQTT=off; for MQTT=on, keep only
      # recipes which were explicitly qualified with direct MQTT support.
      if [ "${MQTT_BRIDGE_OVERRIDE,,}" != "on" ] \
          || pio_env_option_contains "$(get_pio_build_env "$target")" \
            build_flags "WITH_MQTT_BRIDGE"; then
        candidate=$target
      fi
    elif [ "${MQTT_BRIDGE_OVERRIDE,,}" == "on" ]; then
      candidate=$(get_mqtt_enabled_target "$target") || candidate=""
    else
      candidate=$(get_mqtt_disabled_target "$target") || candidate=""
    fi

    if [ -z "$candidate" ]; then
      skipped_count=$((skipped_count + 1))
      continue
    fi
    if [ -z "${seen_targets[$candidate]+x}" ]; then
      normalized_targets+=("$candidate")
      seen_targets["$candidate"]=1
    fi
  done

  RESOLVED_BUILD_TARGETS=("${normalized_targets[@]}")
  if [ ${#RESOLVED_BUILD_TARGETS[@]} -eq 0 ]; then
    echo "No targets support the selected MQTT bridge setting. MQTT bridge is for direct radio-to-MQTT forwarding over WiFi."
    return 1
  fi

  if [ "${MQTT_BRIDGE_OVERRIDE,,}" == "on" ]; then
    echo "MQTT bridge enabled for ${#RESOLVED_BUILD_TARGETS[@]} target(s); ${skipped_count} target(s) without a WiFi MQTT environment were skipped."
  else
    echo "MQTT bridge disabled; using ${#RESOLVED_BUILD_TARGETS[@]} standard target(s)."
  fi
}

get_firmware_version_string() {
  local env_name=$1
  local version=$2
  local commit_hash=$3
  local kind=${4:-filename}
  local build_suffix=""
  local channel_tag=""

  # Preserve the existing embedded counter hook on all targets. Observer CI
  # also includes that counter and its channel marker in downloadable names.
  if [ "$kind" = embedded ] && [ -n "${FIRMWARE_BUILD_NUMBER:-}" ]; then
    build_suffix=".${FIRMWARE_BUILD_NUMBER}"
  fi
  case "$env_name" in
    *observer*)
      if [ -n "${FIRMWARE_BUILD_NUMBER:-}" ]; then
        build_suffix=".${FIRMWARE_BUILD_NUMBER}"
      fi
      if [ "$kind" = embedded ]; then
        channel_tag="-observer${OTA_CHANNEL_TAG:+-${OTA_CHANNEL_TAG}}"
      else
        channel_tag="${FILENAME_CHANNEL_TAG:-}"
      fi
      ;;
  esac
  printf '%s' "${version}${build_suffix}${channel_tag}-${commit_hash}"
}

apply_observer_ota_channel_flags() {
  # Channel bases belong to observer pull-OTA. Keep other fork targets' update
  # destinations and manually configured flags scoped to their own recipes.
  case "${1:-}" in
    *observer*) ;;
    *) return 0 ;;
  esac
  local native_url="${OTA_MANIFEST_BASE_URL:-https://observer.gessaman.com/v}"
  local stable_url="${OTA_MANIFEST_BASE_STABLE_URL:-https://observer.gessaman.com/v}"
  local dev_url="${OTA_MANIFEST_BASE_DEV_URL:-https://observer.gessaman.com/beta/v}"
  local poll_url="${OTA_MANIFEST_BASE_POLL_URL:-https://observer.gessaman.com/poll/v}"
  local poll_unavailable=""
  if ! grep -Fxq -- "$1" scripts/poll-ota-variants.txt; then
    poll_unavailable=" -DOTA_POLL_UNAVAILABLE"
  fi
  export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS:-} -DOTA_MANIFEST_BASE='\"${native_url}\"' -DOTA_MANIFEST_BASE_STABLE='\"${stable_url}\"' -DOTA_MANIFEST_BASE_DEV='\"${dev_url}\"' -DOTA_MANIFEST_BASE_POLL='\"${poll_url}\"'${poll_unavailable}"
}

disable_debug_flags() {
  local env_name=${1:-}
  local usb_logging_undefs="-UMESH_DEBUG -UMESH_PACKET_LOGGING"

  # Full Companion always carries diagnostics behind its saved runtime gate.
  # PlatformIO groups -U flags after -D flags, so emitting these undefines here
  # would override apply_companion_radio_full_profile() regardless of the
  # apparent order in PLATFORMIO_BUILD_FLAGS.
  if [ -n "$env_name" ] && is_companion_radio_full_target "$env_name"; then
    usb_logging_undefs=""
  elif [ -n "$env_name" ] && is_nrf52_runtime_logging_build "$env_name"; then
    # Keep the required packet logger linked without optional MESH_DEBUG output.
    usb_logging_undefs="-UMESH_DEBUG"
  fi

  if [ "${DISABLE_DEBUG:-0}" == "1" ]; then
    export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS:-} ${usb_logging_undefs} -UBLE_DEBUG_LOGGING -UWIFI_DEBUG_LOGGING -UBRIDGE_DEBUG -UGPS_NMEA_DEBUG -UCORE_DEBUG_LEVEL -UESPNOW_DEBUG_LOGGING -UDEBUG_RP2040_WIRE -UDEBUG_RP2040_SPI -UDEBUG_RP2040_CORE -UDEBUG_RP2040_PORT -URADIOLIB_DEBUG_SPI -DCFG_DEBUG=0 -URADIOLIB_DEBUG_BASIC -URADIOLIB_DEBUG_PROTOCOL"
  fi
}

apply_mqtt_bridge_override() {
  local env_name=${1:-}

  # Full Companion is one immutable release artifact whose compiled
  # capabilities are controlled by its qualified board recipe and then
  # enabled or disabled at runtime. A matrix-wide MQTT choice must not mutate
  # that artifact into another binary under the same filename.
  if [ -n "$env_name" ] && is_companion_radio_full_target "$env_name"; then
    return 0
  fi

  case "${MQTT_BRIDGE_OVERRIDE,,}" in
    on)
      export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -DWITH_MQTT_BRIDGE=1"
      ;;
    off)
      export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -UWITH_MQTT_BRIDGE"
      ;;
  esac
}

apply_debug_overrides() {
  local env_name=${1:-}
  local preserve_full_companion_logging=0
  local preserve_runtime_packet_logging=0

  if [ -n "$env_name" ] && is_companion_radio_full_target "$env_name"; then
    preserve_full_companion_logging=1
    preserve_runtime_packet_logging=1
  elif [ -n "$env_name" ] && is_nrf52_runtime_logging_build "$env_name"; then
    preserve_runtime_packet_logging=1
  fi

  case "${MESHDEBUG_OVERRIDE,,}" in
    on)
      export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -DMESH_DEBUG=1"
      ;;
    off)
      if [ "$preserve_full_companion_logging" -eq 0 ]; then
        export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -UMESH_DEBUG"
      fi
      ;;
  esac

  case "${PACKET_LOGGING_OVERRIDE,,}" in
    on)
      export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -DMESH_PACKET_LOGGING=1"
      ;;
    off)
      if [ "$preserve_runtime_packet_logging" -eq 0 ]; then
        export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -UMESH_PACKET_LOGGING"
      fi
      ;;
  esac

  case "${MQTT_DEBUG_OVERRIDE,,}" in
    off)
      export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -UMQTT_DEBUG -UMQTT_MEMORY_DEBUG"
      ;;
  esac
}

is_usb_logging_node_role() {
  case "${1,,}" in
    *companion*|*comp_radio*|*repeater*|*repeatr*|*room_server*|*room_svr*|\
    *sensor*|*terminal_chat*) return 0 ;;
    *) return 1 ;;
  esac
}

is_nrf52_runtime_logging_build() {
  [ "${PIO_ENV_PLATFORM_BY_NAME[$1]:-}" = "NRF52_PLATFORM" ] \
    && is_usb_logging_node_role "$1" \
    && ! is_kiss_modem_target "$1"
}

uses_merged_standard_usb_logging() {
  local env_name=$1

  # The four 256 KiB STM32WL USB Companions exceed their 32 KiB LittleFS
  # boundary when packet diagnostics are linked. Keep their framed USB
  # Companion transport and storage layout intact.
  case "$env_name" in
    RAK_3x72_companion_radio_usb|Tiny_Relay_companion_radio_usb|\
    wio-e5-mini_companion_radio_usb|wio-e5_companion_radio_usb)
      return 1
      ;;
  esac

  # Full Companion sets up its own packet and debug logger.
  is_companion_radio_full_target "$env_name" && return 1
  is_nrf52_runtime_logging_build "$env_name" && return 0

  # These profiles either own Serial for framed traffic, deliberately trade
  # logging for OTA space, or provide their own logging contract. Keep those
  # contracts unchanged.
  if is_kiss_modem_target "$env_name" \
      || is_bluetooth_target "$env_name" \
      || is_lora_ota_only_target "$env_name" \
      || is_mqtt_bridge_target "$env_name"; then
    return 1
  fi

  is_usb_logging_node_role "$env_name"
}

apply_merged_standard_usb_logging_profile() {
  local env_name=$1

  uses_merged_standard_usb_logging "$env_name" || return 0

  # Canonical combined recipes include packet logging in the immutable
  # artifact. The saved usb.logging switch controls its live stream.
  local preserve_runtime_packet_logging=0
  if is_nrf52_runtime_logging_build "$env_name"; then
    preserve_runtime_packet_logging=1
    export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -DMESH_PACKET_LOGGING=1 -DMESH_USB_LOGGING_MERGED=1"
  fi
  local packet_only=0
  if is_nrf52_runtime_logging_build "$env_name" \
      && { is_lora_ota_only_target "$env_name" || is_bluetooth_target "$env_name" \
           || [ "${NRF52_OTA_SENSOR_PROFILE:-}" = "full" ] \
           || [ "${NRF52_OTA_SENSOR_PROFILE:-}" = "reduced" ]; }; then
    packet_only=1
    if [ "${MESHDEBUG_OVERRIDE,,}" != "on" ]; then
      export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -UMESH_DEBUG"
    fi
  fi

  # Debug stays separately configurable in the build and at runtime.
  if [ "${DISABLE_DEBUG:-0}" = "1" ]; then
    return 0
  fi
  if [ "$preserve_runtime_packet_logging" -eq 0 ] \
      && [ "${PACKET_LOGGING_OVERRIDE,,}" != "off" ]; then
    export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -DMESH_PACKET_LOGGING=1 -DMESH_USB_LOGGING_MERGED=1"
  fi
  if [ "${MESHDEBUG_OVERRIDE,,}" != "off" ] \
      && ! is_logging_size_constrained_target "$env_name" \
      && { [ "$packet_only" -eq 0 ] || [ "${MESHDEBUG_OVERRIDE,,}" = "on" ]; }; then
    export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -DMESH_DEBUG=1"
  fi
}

disable_usb_logging_for_mqtt() {
  local env_name=$1

  # Full Companion always compiles diagnostics behind a saved runtime gate.
  # ESP32 uses one TTY and switches it into an input-capable logging terminal,
  # so plaintext cannot mix with framed traffic. nRF52 retains dedicated CDC 1.
  if is_companion_radio_full_target "$env_name" \
      || is_nrf52_runtime_logging_build "$env_name"; then
    return 0
  fi

  # Unified non-companion FULL builds deliberately publish the same radio
  # stream over USB packet logging and direct WiFi MQTT. Full Companion keeps
  # its framed binary serial protocol and must never inherit plaintext logs.
  if [ "$ESP32_FULL_BUILD" = "1" ] \
      && [ "${PACKET_LOGGING_OVERRIDE,,}" = "on" ] \
      && ! is_esp32_companion_build "$env_name"; then
    return 0
  fi

  if is_mqtt_bridge_target "$env_name" || [ "${MQTT_BRIDGE_OVERRIDE,,}" == "on" ]; then
    # Ordinary MQTT observers export packet traffic only through the bridge.
    # Keep their serial console clean unless the explicit unified FULL profile
    # above requested both output paths.
    export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -UMESH_DEBUG -UMESH_PACKET_LOGGING -UMQTT_DEBUG -UMQTT_MEMORY_DEBUG"
  fi
}

requires_full_usb_packet_logging() {
  local env_name=$1

  # Full Companion and the combined USB+WiFi infrastructure artifact always
  # carry the logger behind runtime controls. Other Full profiles retain the
  # ordinary explicit logging-off/disable-debug behavior.
  is_companion_radio_full_target "$env_name" && return 0
  [ "$ESP32_FULL_BUILD" = "1" ] || return 1
  is_companion_build "$env_name" && return 1
  [ "${PACKET_LOGGING_OVERRIDE,,}" = "on" ] && return 0
  if [ "${PACKET_LOGGING_OVERRIDE,,}" = "off" ] \
      || [ "${DISABLE_DEBUG:-0}" = "1" ]; then
    return 1
  fi
  uses_merged_standard_usb_logging "$env_name"
}

is_esp32_usb_wifi_companion_ota_build() {
  local env_name=$1
  local env_name_lc=${env_name,,}

  [ "${PIO_ENV_PLATFORM_BY_NAME[$env_name]:-}" = "ESP32_PLATFORM" ] || return 1
  case "$env_name_lc" in
    *companion_radio_usb*|*companion_radio_wifi*|*comp_radio_usb*|*companion_usb*) return 0 ;;
    *) return 1 ;;
  esac
}

is_companion_radio_full_target() {
  case "${PIO_ENV_PLATFORM_BY_NAME[$1]:-}" in
    ESP32_PLATFORM|NRF52_PLATFORM) ;;
    *) return 1 ;;
  esac
  case "${1,,}" in
    *companion_radio_full*) return 0 ;;
    *) return 1 ;;
  esac
}

is_esp32_companion_radio_full_target() {
  [ "${PIO_ENV_PLATFORM_BY_NAME[$1]:-}" = "ESP32_PLATFORM" ] \
    && is_companion_radio_full_target "$1"
}

is_nrf52_companion_radio_full_target() {
  [ "${PIO_ENV_PLATFORM_BY_NAME[$1]:-}" = "NRF52_PLATFORM" ] \
    && is_companion_radio_full_target "$1"
}

has_nrf52_dedicated_usb_logging() {
  is_nrf52_companion_radio_full_target "$1" \
    && [ "$1" != "t1000e_companion_radio_full" ] \
    && ! pio_env_option_contains "$(get_pio_build_env "$1")" build_flags "MESH_PRIMARY_UART_PORT"
}

# The RAK15002 STORE path is deliberately limited to the canonical RAK4631
# receiver identities and the RAK4631 Full Companion.  Exact NOR targets,
# deployed bridge identities, ordinary non-OTA roles, and the older strict
# CACHE-only RAK15002 seeder keep their existing storage contracts.
is_rak4631_rak15002_sd_store_target() {
  case "${1,,}" in
    rak_4631_repeater_unified_lora_ota|\
    rak_4631_repeater_lora_ota_no_external_sensors|\
    rak_4631_room_server_lora_ota_no_external_sensors|\
    rak_4631_room_server_ethernet_lora_ota_no_external_sensors|\
    rak_4631_sensor_lora_ota_no_external_sensors|\
    rak_4631_companion_radio_full)
      return 0
      ;;
    *)
      return 1
      ;;
  esac
}

is_rak4631_rak15002_sd_store_receiver_target() {
  is_rak4631_rak15002_sd_store_target "$1" \
    && [ "${1,,}" != "rak_4631_companion_radio_full" ]
}

requires_esp32_arduino3_framework() {
  local env_name=$1
  local pio_env_name=$2

  # RC32 still uses its board-qualified Arduino 3 package independently of
  # the removed dual-CDC Full profile. ESP32-C6 also inherently uses A3;
  # ordinary ESP32/S3 Full images return to the shared A2 platform.
  case "${env_name,,}:${pio_env_name,,}" in
    heltec_rc32_*:*|*:heltec_rc32_*) return 0 ;;
    *) return 1 ;;
  esac
}

prepare_esp32_arduino3_framework() {
  local env_name=$1
  local pio_env_name=$2
  local arduino3_core_url="https://github.com/espressif/arduino-esp32/releases/download/3.3.11/esp32-core-3.3.11.tar.xz"
  local arduino3_libs_url="https://github.com/espressif/arduino-esp32/releases/download/3.3.11/esp32-core-3.3.11-libs.tar.xz"
  local pio_core_dir="${PLATFORMIO_CORE_DIR:-${HOME}/.platformio}"
  local arduino_manifest="${pio_core_dir}/packages/framework-arduinoespressif32/package.json"

  requires_esp32_arduino3_framework "$env_name" "$pio_env_name" || return 0

  # PlatformIO's standard ESP32 platform and pioarduino publish incompatible
  # Arduino 2.x/3.x cores under the same global package name. PlatformIO may
  # list both versions side by side but pioarduino only resolves the canonical
  # package directory. Replace just that conflicting framework when necessary;
  # do not force-reinstall the platform and all of its toolchains.
  echo "Ensuring Arduino-ESP32 3.3.11 dependencies for ${env_name}..."
  if ! grep -Eq '"version"[[:space:]]*:[[:space:]]*"3\.3\.11"' "$arduino_manifest" 2>/dev/null; then
    pio pkg uninstall --global --tool framework-arduinoespressif32 --no-save || true
    run_pio_with_size_detection pkg install --global --tool "$arduino3_core_url" || return $?
  fi
  if run_pio_with_size_detection pkg install --global --tool "$arduino3_libs_url"; then
    :
  else
    local install_status=$?
    # Only the pinned 3.3.11 libraries have a separately verified API asset.
    # Permanent package, checksum and local installation failures still fail.
    if [ "${MESHCORE_PIO_ESP32_3311_LIBS_EXHAUSTED:-0}" != 1 ]; then
      return "$install_status"
    fi
    install_esp32_arduino3_pinned_libs_fallback || return $?
  fi
  run_pio_with_size_detection pkg install -e "$pio_env_name"
}

install_esp32_arduino3_pinned_libs_fallback() (
  local checkout_dir fallback_dir archive
  checkout_dir=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd -P) || return 1
  umask 077
  fallback_dir=$(mktemp -d "${TMPDIR:-/tmp}/meshcore-esp32-libs-XXXXXX") || return 1
  trap 'rm -rf -- "$fallback_dir"' EXIT
  fallback_dir=$(cd -- "$fallback_dir" && pwd -P) || return 1
  archive="${fallback_dir}/esp32-core-3.3.11-libs.tar.xz"
  echo "Downloading the verified Arduino-ESP32 3.3.11 libraries from the GitHub release API..." >&2
  python3 "${checkout_dir}/scripts/fetch_pinned_esp32_core.py" fetch "$archive" || return $?
  run_pio_with_size_detection pkg install --global --tool "file://${archive}" || return $?
  python3 "${checkout_dir}/scripts/fetch_pinned_esp32_core.py" bind "$archive"
)

# Recover only reviewed release assets. The archive is checked before install
# and again before its PIO source metadata is bound.
install_pinned_pio_fallback() (
  local kind=$1 checkout_dir fallback_dir archive package_type extension
  case "$kind" in
    platform) package_type=--platform; extension=zip ;;
    libs|iot_core|core313) package_type=--tool; extension=zip ;;
    core3311) package_type=--tool; extension=tar.xz ;;
    picotool|pioasm) package_type=--tool; extension=tar.gz ;;
    *) return 1 ;;
  esac
  checkout_dir=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd -P) || return 1
  umask 077
  fallback_dir=$(mktemp -d "${TMPDIR:-/tmp}/meshcore-pio-asset-XXXXXX") || return 1
  trap 'rm -rf -- "$fallback_dir"' EXIT
  fallback_dir=$(cd -- "$fallback_dir" && pwd -P) || return 1
  archive="${fallback_dir}/${kind}.${extension}"
  echo "Downloading pinned PlatformIO ${kind} asset from the GitHub release API..." >&2
  python3 "${checkout_dir}/scripts/fetch_pinned_esp32_c6.py" fetch "$kind" "$archive" || return $?
  pio pkg install --global --skip-dependencies "$package_type" "file://${archive}" || return $?
  python3 "${checkout_dir}/scripts/fetch_pinned_esp32_c6.py" bind "$kind" "$archive"
)

# Preserve the historical helper for scripts and tests that call it directly.
install_esp32_c6_pinned_fallback() { install_pinned_pio_fallback "$@"; }

requires_esp32_companion_full_ota_fallback() {
  # Some non-PSRAM ESP32 companions cannot hold their configured high-capacity contact,
  # channel, and offline-queue tables together with BLE, WiFi, and LoRa OTA in
  # internal DRAM. Keep their ordinary high-capacity image unchanged and emit
  # a separately named FULL OTA image with measured-safe capacities.
  case "${1,,}" in
    heltec_v2_companion_radio_wifi|lilygo_tlora_v2_1_1_6_companion_radio_wifi) return 0 ;;
    *) return 1 ;;
  esac
}

requires_dram_limited_neighbors() {
  # These targets cannot hold the protocol-maximum neighbor table. Classic
  # ESP32 MQTT observers exhaust internal DRAM, while the 256 KiB STM32WL
  # targets exhaust their fixed application region because initialized table
  # storage is part of the image.
  # These measured classic ESP32 LoRa OTA images fall below the required
  # 8 KiB static reserve at 254 neighbors. Use their board-declared 50-entry
  # tables when the OTA manager is included.
  case "${1,,}" in
    heltec_wireless_tracker_repeater_observer_mqtt|\
    heltec_tracker_v1_1_repeater_observer_mqtt|\
    heltec_tracker_v2_repeater_observer_mqtt)
      # The non-PSRAM Tracker's color framebuffer, MQTT/TLS and OTA leave
      # insufficient runtime heap with the expanded 254-neighbor table.
      # Keep the board's 50 entries in Full; retain its display and services.
      if [ "$ESP32_FULL_BUILD" = "1" ]; then return 0; fi ;;
    heltec_t096_repeater_lora_ota_no_external_sensors|\
    heltec_t1_repeater_lora_ota_no_external_sensors|\
    rak_3401_repeater_unified_lora_ota|\
    rak_4631_repeater_unified_lora_ota)
      # Full sensors plus both OTA backends retain the board's original
      # 50-neighbor table so the fixed mOTA RAM arena has usable heap.
      return 0 ;;
    generic_e22_m33s_repeater_lora_ota_no_external_sensors|\
    generic_e22_repeater_lora_ota_no_external_sensors|\
    generic_e22_sx1262_repeater_lora_ota_no_external_sensors|\
    generic_e22_sx1268_repeater_lora_ota_no_external_sensors|\
    heltec_v2_repeater_lora_ota_no_external_sensors|\
    meshadventurer_m33s_repeater_lora_ota_no_external_sensors|\
    meshadventurer_repeater_lora_ota_no_external_sensors|\
    meshadventurer_sx1262_repeater_lora_ota_no_external_sensors|\
    meshadventurer_sx1268_repeater_lora_ota_no_external_sensors|\
    tbeam_repeater_lora_ota_no_external_sensors|\
    tbeam_sx1262_repeater_lora_ota_no_external_sensors|\
    tbeam_sx1276_repeater_lora_ota_no_external_sensors)
      return 0 ;;
    generic_e22_m33s_repeater|meshadventurer_m33s_repeater|\
    generic_e22_repeater|generic_e22_sx1262_repeater|generic_e22_sx1268_repeater|\
    heltec_v2_repeater|heltec_v2_repeater_observer_mqtt|\
    meshadventurer_repeater|meshadventurer_sx1262_repeater|meshadventurer_sx1268_repeater|\
    tbeam_repeater|tbeam_sx1262_repeater|\
    tbeam_sx1276_repeater)
      if [ "$ESP32_FULL_BUILD" = "1" ]; then return 0; fi ;;
  esac
  #
  # Classic ESP32 bridge targets only need the lower limit when the expanded
  # FULL profile also enables packet logging. Keep their ordinary and
  # non-logging FULL profiles at the protocol maximum.
  if [ "$ESP32_FULL_BUILD" = "1" ] \
      && [ "${PACKET_LOGGING_OVERRIDE,,}" = "on" ]; then
    case "${1,,}" in
      generic_e22_m33s_repeater_bridge_espnow \
        |meshadventurer_m33s_repeater_bridge_espnow \
        |generic_e22_repeater_bridge_espnow \
        |generic_e22_sx1262_repeater_bridge_espnow \
        |generic_e22_sx1268_repeater_bridge_espnow \
        |heltec_v2_repeater_bridge_espnow \
        |lilygo_tlora_v2_1_1_6_repeater_bridge_espnow \
        |lilygo_tlora_v2_1_1_6_repeater_bridge_rs232 \
        |meshadventurer_repeater_bridge_espnow \
        |meshadventurer_sx1262_repeater_bridge_espnow \
        |meshadventurer_sx1268_repeater_bridge_espnow \
        |tbeam_repeater_bridge_espnow \
        |tbeam_sx1262_repeater_bridge_espnow \
        |tbeam_sx1276_repeater_bridge_espnow)
        return 0
        ;;
    esac
  fi
  case "${1,,}" in
    lilygo_tlora_v2_1_1_6_repeater_observer_mqtt_)
      return 0 ;;
    tbeam_repeater_observer_mqtt|tbeam_room_server_observer_mqtt|tbeam_sx1262_repeater_observer_mqtt|tbeam_sx1262_room_server_observer_mqtt|tbeam_sx1276_repeater_observer_mqtt|tbeam_sx1276_room_server_observer_mqtt|rak_3x72_repeater|tiny_relay_repeater|wio-e5-mini_repeater|wio-e5-repeater_bridge_rs232|wio-e5_repeater) return 0 ;;
    *) return 1 ;;
  esac
}

is_repeater_role_target() {
  case "${1,,}" in
    *repeater*|*repeatr*) return 0 ;;
    *) return 1 ;;
  esac
}

is_room_server_role_target() {
  case "${1,,}" in
    *room_server*|*room_svr*) return 0 ;;
    *) return 1 ;;
  esac
}

is_sensor_role_target() {
  case "${1,,}" in
    *_sensor|*_sensor_|*_sensor_lora_ota_no_external_sensors) return 0 ;;
    *) return 1 ;;
  esac
}

requires_esp32_field_browser_ota() {
  [ "${PIO_ENV_PLATFORM_BY_NAME[$1]:-}" = "ESP32_PLATFORM" ] \
    && ! is_esp32_companion_build "$1" \
    && { is_repeater_role_target "$1" \
         || is_room_server_role_target "$1" \
         || is_sensor_role_target "$1"; }
}

get_reduced_lora_ota_target() {
  local target=$1
  local candidate

  if is_lora_ota_only_target "$target"; then
    echo "$target"
    return 0
  fi
  if ! is_repeater_role_target "$target" \
      && ! is_room_server_role_target "$target" \
      && ! is_sensor_role_target "$target"; then
    return 1
  fi

  candidate="${target%_}_lora_ota_no_external_sensors"
  if is_supported_build_env "$candidate"; then
    echo "$candidate"
    return 0
  fi
  return 1
}

is_nrf52_sensor_ota_pair_target() {
  # Optional SD archives serve other nodes; never turn their source-only
  # contract into the ordinary Full/Reduced self-updating receiver pair.
  case "${1,,}" in
    rak_4631_repeater_rak15002_sd_seeder_only) return 1 ;;
  esac
  [ "${PIO_ENV_PLATFORM_BY_NAME[$1]:-}" = "NRF52_PLATFORM" ] \
    && ! is_companion_build "$1" \
    && ! is_kiss_modem_target "$1" \
    && { is_repeater_role_target "$1" \
         || is_room_server_role_target "$1" \
         || is_sensor_role_target "$1"; }
}

get_nrf52_sensor_ota_pair_target() {
  local target=$1
  local candidate
  # The former internal-only MeshTower names are build aliases for the SD
  # primary. Their old OTA IDs are not compatible aliases on deployed nodes.
  if candidate=$(get_unified_meshtower_repeater_replacement "$target"); then
    target=$candidate
  fi
  is_nrf52_sensor_ota_pair_target "$target" || return 1
  # The room server gained SD staging without changing its application ID.
  if [[ "$target" == Heltec_tower_v2_room_server ]] && is_supported_build_env "${target}_lora_ota_no_external_sensors"; then
    target="${target}_lora_ota_no_external_sensors"
  fi
  # Preserve an explicit/deployed OTA identity and every external-storage
  # contract. Ordinary internal targets keep the historical auto-build ID of
  # their reduced alias, so the same pair addresses already installed nodes.
  if is_lora_ota_only_target "$target" \
      || [ "${PIO_ENV_QSPI_OTA_BY_NAME[$target]:-0}" = "1" ] \
      || [ "${PIO_ENV_SD_OTA_BY_NAME[$target]:-0}" = "1" ]; then
    printf '%s\n' "$target"
  elif candidate=$(get_reduced_lora_ota_target "$target"); then
    printf '%s\n' "$candidate"
  else
    printf '%s\n' "$target"
  fi
}

normalize_nrf52_sensor_ota_pair_targets() {
  local target candidate
  local -a normalized=()
  local -A seen=()
  for target in "${RESOLVED_BUILD_TARGETS[@]}"; do
    if candidate=$(get_unified_meshtower_repeater_replacement "$target"); then
      if ! is_supported_build_env "$candidate"; then
        echo "MeshTower V2 primary build target is unavailable: ${candidate}" >&2
        return 1
      fi
      echo "MeshTower V2 build alias ${target} resolves to ${candidate}. Old internal-only bootloader/OTA identities require local USB/BLE DFU or SWD migration; this is not a same-target LoRa upgrade." >&2
      target=$candidate
    fi
    candidate=$(get_nrf52_sensor_ota_pair_target "$target") || candidate=$target
    if [ -z "${seen[$candidate]+x}" ]; then
      normalized+=("$candidate")
      seen["$candidate"]=1
    fi
  done
  RESOLVED_BUILD_TARGETS=("${normalized[@]}")
}

is_lora_ota_build() {
  local env_name=$1
  local env_name_lc=${env_name,,}

  # KISS uses the radio as a host-controlled modem. Shared board flags do not
  # add an application OTA manager or CLI, even under the auto/FULL profiles.
  if is_kiss_modem_target "$env_name"; then
    return 1
  fi

  # Both required nRF52 sensor profiles include the real self-update path,
  # regardless of ordinary standard-profile opt-ins or logging overrides.
  if [ -n "${NRF52_OTA_SENSOR_PROFILE:-}" ] \
      && is_nrf52_sensor_ota_pair_target "$env_name"; then
    return 0
  fi

  # ESP32 USB and WiFi companions keep OTA so they can seed a host folder over
  # serial or TCP and can participate in LoRa OTA without using the FULL profile.
  if is_esp32_usb_wifi_companion_ota_build "$env_name"; then
    if requires_esp32_companion_full_ota_fallback "$env_name" && [ "$ESP32_FULL_BUILD" != "1" ]; then
      return 1
    fi
    return 0
  fi

  # FULL ESP32 artifacts use expanded A/B slots and retain every compiled
  # feature, including LoRa OTA, for every supported non-companion role.
  if [ "$ESP32_FULL_BUILD" = "1" ] && supports_esp32_full_build "$env_name"; then
    return 0
  fi

  if [ "${PIO_ENV_OTA_BY_NAME[$env_name]:-0}" != "1" ]; then
    return 1
  fi

  # A single-target auto build promises to preserve the capabilities declared
  # by its resolved PlatformIO environment and fail if they do not fit.  Keep
  # that contract for nRF52 Companion and roles other than standalone repeaters
  # and room servers which deliberately inherit the shared OTA recipe. The
  # standard/release profile continues through the opt-in policy below and may
  # select its documented portable reductions.
  if [ "${BUILD_PROFILE_FOR_TARGET:-$BUILD_PROFILE_EFFECTIVE}" = "auto" ]; then
    return 0
  fi

  # The OTA manager, staging store, and self-install path are deliberately
  # opt-in. Most boards use the constrained no-external-sensors sibling. A
  # purpose-built external-QSPI target may retain the full board feature set.
  if ! is_lora_ota_no_external_sensors_target "$env_name" \
      && [ "${PIO_ENV_QSPI_OTA_BY_NAME[$env_name]:-0}" != "1" ]; then
    return 1
  fi

  if is_mqtt_bridge_target "$env_name" \
      || [ "${MQTT_BRIDGE_OVERRIDE,,}" == "on" ] \
      || [ "${MESHDEBUG_OVERRIDE,,}" == "on" ] \
      || [ "${PACKET_LOGGING_OVERRIDE,,}" == "on" ] \
      || [ "$FIRMWARE_FILENAME_INFIX" == "logging" ]; then
    return 1
  fi

  # The constrained OTA profile is also available for nRF52 sensors; ESP32
  # sensors use the expanded Full image returned above.
  case "$env_name_lc" in
    *repeater*|*repeatr*|*room_server*|*room_svr*|*_sensor_lora_ota_no_external_sensors) return 0 ;;
    *) return 1 ;;
  esac
}

is_companion_build() {
  case "${1,,}" in
    *companion*|*comp_radio*) return 0 ;;
    *) return 1 ;;
  esac
}

is_esp32_companion_build() {
  is_companion_build "$1"
}

requires_esp32_portable_app_slot() {
  [ "${PIO_ENV_PLATFORM_BY_NAME[$1]:-}" = "ESP32_PLATFORM" ] \
    && ! is_esp32_companion_build "$1"
}

requires_esp32_portable_size_ceiling() {
  local env_name=$1

  requires_esp32_portable_app_slot "$env_name" || return 1

  # Arduino 3.x pulls substantially more WiFi runtime into ESP32-C6 and RC32
  # images. These target-specific OTA siblings already use larger A/B slots:
  # C6 boards declared at least 1920 KiB slots, while RC32 has always declared
  # the two 0x640000 slots in default_16MB.csv. Retain those established
  # partition contracts and enforce each image against its actual partition
  # below instead of the unrelated legacy 1.25 MiB ceiling.
  if is_lora_ota_only_target "$env_name"; then
    case "${PIO_ENV_BOARD_BY_NAME[$env_name]:-}" in
      esp32-c6-*|heltec-rc32) return 1 ;;
    esac
  fi

  return 0
}

supports_esp32_full_build() {
  local env_name=$1

  if requires_esp32_companion_full_ota_fallback "$env_name"; then
    return 0
  fi

  [ "${PIO_ENV_FULL_BUILD_BY_NAME[$env_name]:-0}" = "1" ] \
    && ! is_esp32_companion_build "$env_name" \
    && ! is_lora_ota_only_target "$env_name"
}

# Ordinary ESP32 releases use the complete profile regardless of the old app
# layout. Expansion/recovery utilities are packaged separately; an explicit
# direct standard build remains available for those workflows. Keep the
# older same-partition allowlist below separate: it also guards wire-compatible
# observer-to-normal OTA identity transitions.
is_esp32_full_release_build_target() {
  [ "${PIO_ENV_PLATFORM_BY_NAME[$1]:-}" = "ESP32_PLATFORM" ] || return 1
  is_companion_radio_full_target "$1" || supports_esp32_full_build "$1"
}

# These ESP32 targets keep their exact partition table when the FULL overlay is
# applied. In bulk release builds the portable artifact is therefore redundant:
# publish FULL under the same mOTA identity. This inventory is derived from the
# resolved board recipe, including per-environment partition overrides. An
# explicit `--standard` build remains the recovery route. Keep targets whose
# FULL build changes partitions out of this list: mOTA correctly rejects those
# migrations.
is_esp32_full_only_bulk_target() {
  local env_name=${1,,}

  [ "${PIO_ENV_PLATFORM_BY_NAME[$1]:-}" = "ESP32_PLATFORM" ] || return 1

  case "$env_name" in
    heltec_e290_repeater|heltec_e290_repeater_bridge_espnow|heltec_e290_room_server|heltec_e290_repeater_observer_mqtt|heltec_e290_room_server_observer_mqtt|\
    heltec_v3_repeater|heltec_v3_repeater_bridge_rs232|heltec_v3_repeater_bridge_espnow|heltec_v3_repeater_observer_mqtt|heltec_v3_repeater_observer_mqtt_sim|heltec_v3_room_server|heltec_v3_room_server_observer_mqtt|heltec_v3_sensor|\
    heltec_wsl3_repeater|heltec_wsl3_repeater_bridge_rs232|heltec_wsl3_repeater_bridge_espnow|heltec_wsl3_repeater_observer_mqtt|heltec_wsl3_room_server|heltec_wsl3_room_server_observer_mqtt|heltec_wsl3_sensor|\
    lilygo_tbeam_1w_repeater|lilygo_tbeam_1w_repeater_bridge_espnow|lilygo_tbeam_1w_repeater_observer_mqtt|lilygo_tbeam_1w_room_server|lilygo_tbeam_1w_room_server_observer_mqtt|\
    heltec_rc32_repeater|heltec_rc32_repeater_bridge_espnow|heltec_rc32_room_server|heltec_rc32_sensor|heltec_rc32_repeater_observer_mqtt|heltec_rc32_room_server_observer_mqtt|\
    heltec_rc32_without_display_repeater|heltec_rc32_without_display_repeater_bridge_espnow|heltec_rc32_without_display_room_server|heltec_rc32_without_display_sensor|heltec_rc32_without_display_repeater_observer_mqtt|heltec_rc32_without_display_room_server_observer_mqtt|\
    heltec_wireless_tracker_repeater|heltec_wireless_tracker_repeater_bridge_espnow|heltec_wireless_tracker_room_server|heltec_wireless_tracker_repeater_observer_mqtt|heltec_wireless_tracker_room_server_observer_mqtt|\
    thinknode_m9_repeater_|thinknode_m9_room_server_|\
    heltec_t190_repeater_|heltec_t190_repeater_observer_mqtt|heltec_t190_repeater_bridge_espnow_|heltec_t190_room_server_|heltec_t190_room_server_observer_mqtt|\
    meshnology_w12_repeater|meshnology_w12_repeater_bridge_espnow|meshnology_w12_room_server|meshnology_w12_sensor|meshnology_w12_repeater_observer_mqtt|meshnology_w12_room_server_observer_mqtt|\
    mke_s3_repeater|mke_s3_repeater_bridge_rs232|mke_s3_repeater_bridge_espnow|mke_s3_room_server|mke_s3_sensor|\
    heltec_v2_repeater|heltec_v2_repeater_bridge_espnow|heltec_v2_room_server|heltec_v2_companion_radio_wifi|\
    heltec_wireless_paper_repeater|heltec_wireless_paper_repeater_bridge_espnow|heltec_wireless_paper_room_server|heltec_wireless_paper_repeater_observer_mqtt|heltec_wireless_paper_room_server_observer_mqtt|\
    heltec_tracker_v1_1_repeater_observer_mqtt|heltec_tracker_v1_1_room_server_observer_mqtt|\
    heltec_tracker_v2_repeater|heltec_tracker_v2_repeater_bridge_espnow|heltec_tracker_v2_repeater_observer_mqtt|heltec_tracker_v2_room_server|heltec_tracker_v2_room_server_observer_mqtt|heltec_tracker_v2_sensor|\
    t_beam_s3_supreme_sx1262_repeater|t_beam_s3_supreme_sx1262_repeater_bridge_espnow|t_beam_s3_supreme_sx1262_repeater_observer_mqtt|t_beam_s3_supreme_sx1262_room_server|t_beam_s3_supreme_sx1262_room_server_observer_mqtt|\
    heltec_e213_repeater|heltec_e213_repeater_bridge_espnow|heltec_e213_room_server|heltec_e213_repeater_observer_mqtt|heltec_e213_room_server_observer_mqtt|\
    station_g2_repeater_observer_mqtt|station_g2_room_server_observer_mqtt|\
    xiao_s3_repeater|xiao_s3_repeater_bridge_espnow|xiao_s3_room_server|xiao_s3_sensor|xiao_s3_repeater_observer_mqtt|xiao_s3_room_server_observer_mqtt|\
    heltec_v4_repeater|heltec_v4_repeater_bridge_espnow|heltec_v4_repeater_observer_mqtt|heltec_v4_room_server|heltec_v4_room_server_observer_mqtt|heltec_v4_sensor|\
    heltec_v4_expansionkit_repeater|heltec_v4_expansionkit_repeater_observer_mqtt|heltec_v4_expansionkit_room_server_observer_mqtt|\
    heltec_v4_tft_repeater|heltec_v4_tft_repeater_bridge_espnow|heltec_v4_tft_room_server|heltec_v4_tft_sensor|\
    lilygo_teth_elite_sx1262_repeater|lilygo_teth_elite_sx1262_room_server|lilygo_teth_elite_sx1262_repeater_observer_mqtt|lilygo_teth_elite_sx1262_room_server_observer_mqtt|\
    station_g3_esp32_repeater|station_g3_esp32_logging_repeater|station_g3_esp32_room_server|station_g3_esp32_sensor|station_g3_esp32_r2_sensor|station_g3_esp32_repeater_observer_mqtt|station_g3_esp32_room_server_observer_mqtt|\
    rak_3112_repeater|rak_3112_repeater_bridge_rs232|rak_3112_repeater_bridge_espnow|rak_3112_repeater_observer_mqtt|rak_3112_room_server|rak_3112_room_server_observer_mqtt|rak_3112_sensor|\
    xiao_s3_wio_repeater|xiao_s3_wio_repeater_bridge_espnow|xiao_s3_wio_repeater_observer_mqtt|xiao_s3_wio_room_server|xiao_s3_wio_room_server_observer_mqtt|xiao_s3_wio_sensor|\
    lilygo_tdeck_repeater|sensecapindicator-lora_repeater|sensecapindicator-lora-n16r2_repeater|\
    thinknode_m7_repeater|thinknode_m7_room_server|thinknode_m7_repeater_observer_mqtt|thinknode_m7_room_server_observer_mqtt|\
    heltec_v4_r8_repeater|heltec_v4_r8_repeater_observer_mqtt|heltec_v4_r8_room_server|heltec_v4_r8_room_server_observer_mqtt|heltec_v4_r8_sensor|\
    heltec_v4_r8_tft_repeater|heltec_v4_r8_tft_repeater_observer_mqtt|heltec_v4_r8_tft_portrait_repeater_observer_mqtt|heltec_v4_r8_tft_room_server|heltec_v4_r8_tft_room_server_observer_mqtt|heltec_v4_r8_tft_portrait_room_server_observer_mqtt|heltec_v4_r8_tft_sensor)
      return 0
      ;;
  esac
  return 1
}

# These identities have historical installed layouts that require expansion
# before their Full app can be installed. Retain this metadata separately from
# same-partition identity transitions: mOTA must not cross a layout boundary.
# Exact migration tools and Full applications are packaged separately from
# ordinary releases; future Full updates retain the normal target identity.
is_esp32_partition_migration_full_target() {
  local env_name=${1,,}

  [ "${PIO_ENV_PLATFORM_BY_NAME[$1]:-}" = "ESP32_PLATFORM" ] || return 1

  case "$env_name" in
    ebyte_eora-s3_repeater|ebyte_eora-s3_room_server|\
    generic_e22_repeater|generic_e22_sx1262_repeater|generic_e22_sx1268_repeater|\
    heltec_ct62_repeater|heltec_ct62_sensor|\
    lilygo_t3s3_repeater|lilygo_t3s3_room_server|\
    lilygo_t3s3_sx1262_repeater|lilygo_t3s3_sx1262_room_server|\
    lilygo_t3s3_sx1276_repeater|lilygo_t3s3_sx1276_room_server|\
    station_g2_repeater|station_g2_logging_repeater|station_g2_room_server|\
    thinknode_m2_repeater|thinknode_m2_room_server|\
    thinknode_m5_repeater|thinknode_m5_room_server|\
    xiao_c3_repeater|xiao_c3_room_server|\
    tenstar_c3_repeater|tenstar_c3_sx1262_repeater|tenstar_c3_sx1268_repeater|\
    nibble_zero_connect_repeater_|nibble_zero_connect_room_server_|\
    nibble_screen_connect_repeater_|nibble_screen_connect_room_server_)
      return 0
      ;;
  esac
  return 1
}

is_esp32_canonical_full_release_target() {
  is_esp32_full_release_build_target "$1" \
    || is_esp32_partition_migration_full_target "$1"
}

requires_esp32_full_cli_profile() {
  local env_name=$1

  # MQTT observers and ESP-NOW bridges do not fit their legacy application
  # slots with the complete CLI. Always build those roles with the expanded
  # FULL partition profile so no commands are removed.
  [ "${PIO_ENV_PLATFORM_BY_NAME[$env_name]:-}" = "ESP32_PLATFORM" ] \
    && ! is_esp32_companion_build "$env_name" \
    && { is_mqtt_bridge_target "$env_name" \
         || [[ "${env_name,,}" == *bridge_espnow* ]]; }
}

record_build_capability() {
  BUILD_CAPABILITIES+=("$1")
}

record_build_reduction() {
  BUILD_REDUCTIONS+=("$1")
}

record_build_expectation() {
  BUILD_EXPECTATIONS+=("$1=$2")
}

record_application_expectation() {
  BUILD_APPLICATION_EXPECTATIONS+=("$1=$2")
}

declare_full_logging_application_contract() {
  local env_name=$1
  BUILD_APPLICATION_EXPECTATIONS=()
  if [ -n "${MESHCORE_NRF52_EMBED_BOOTLOADER:-}" ]; then
    record_application_expectation "bootloader.embedded" "BL embedded ${MESHCORE_NRF52_EMBED_BOOTLOADER}"
  fi
  if requires_full_usb_packet_logging "$env_name" \
      || is_nrf52_runtime_logging_build "$env_name"; then
    # Inspect the packaged application, not an ELF debug/symbol string. The
    # settings alone can exist in debug-only builds with packet logging absent.
    record_application_expectation "logging.usb.packets" \
      "%s: %s, len=%d (type=%d, route=%s, payload_len=%d)"
    if is_companion_build "$env_name"; then
      record_application_expectation "logging.usb.control" "get usb.logging"
    else
      record_application_expectation "logging.usb.control" \
        "OK - USB logging %s (saved)"
      if is_mqtt_bridge_target "$env_name" \
          || [ "${MQTT_BRIDGE_OVERRIDE,,}" = "on" ]; then
        record_application_expectation "logging.usb.output" \
          "OK - logging.output %s (saved)"
      fi
    fi
  fi
}

declare_build_capability_contract() {
  local env_name=$1
  local env_platform=$2
  local env_name_lc=${env_name,,}
  local pio_env_name
  local exact_identity_full_pio_env

  declare_full_logging_application_contract "$env_name"
  record_build_capability "profile.${BUILD_PROFILE_FOR_TARGET}"
  if [ "$env_name_lc" = rak_4631_room_server_lora_ota_no_external_sensors ]; then
    record_application_expectation "room.ethernet.optional" "set eth on"
    record_application_expectation "room.ethernet.release" "set eth off"
    record_application_expectation "room.ethernet.storage" "RAK15002 SD card fitted; Ethernet shares its IO slot"
  fi
  if [ "$env_name" = wio-e5-mini_repeater ]; then
    # This exact fixed-capacity recipe intentionally omits these four
    # optional services. Keep the packaged contract explicit about its cuts.
    record_build_reduction \
      "radio.carrier_tools omitted to preserve the Mini Repeater app boundary"
    record_build_reduction \
      "management.reporting and data.tx omitted to preserve the Mini Repeater app boundary"
    record_build_reduction \
      "logging.file omitted; live USB/MQTT packet logging retained"
    record_build_reduction \
      "battery.forwarding omitted; battery alerts and readings retained"
    record_build_reduction \
      "radio.flood per-profile controls omitted; global repeat retained"
  fi
  pio_env_name=$(get_pio_build_env "$env_name")
  if [ "$BUILD_PROFILE_FOR_TARGET" = "full" ] \
      && is_esp32_canonical_full_release_target "$env_name"; then
    pio_env_name=$(get_exact_identity_full_pio_env "$env_name")
  fi
  local consolidation_contract capability marker
  consolidation_contract=""
  if [ -n "$PIO_CONFIG_JSON" ]; then
    consolidation_contract=$(python3 scripts/consolidated_profiles.py expectations "$pio_env_name" <<<"$PIO_CONFIG_JSON") || return 1
  fi
  while IFS='=' read -r capability marker; do
    [ -n "$capability" ] || continue
    record_application_expectation "$capability" "$marker"
  done <<<"$consolidation_contract"
  if is_repeater_role_target "$env_name" \
      && { pio_env_option_contains "$env_name" build_flags "WITH_RS232_BRIDGE=" \
           || pio_env_option_contains "$pio_env_name" build_flags "WITH_RS232_BRIDGE="; }; then
    # A Full observer recipe must retain the UART from its normal repeater.
    # Check both the logical and compiled recipes so substituting sources
    # cannot silently remove RS-232 while its legacy image is retired.
    record_build_expectation "bridge.rs232" "_ZN11RS232Bridge5beginEv"
    if pio_env_option_contains "$pio_env_name" build_flags "RS232_BRIDGE_MERGED=1"; then
      # Compact builds store the error prefix separately from this command hint.
      record_application_expectation "bridge.rs232.merged" \
        "use set rs232.enabled on|off"
    fi
  fi
  if [ "$BUILD_PROFILE_FOR_TARGET" = "full" ] \
      && supports_esp32_full_shared_espnow "$pio_env_name"; then
    # A capability flag alone cannot retire a dedicated transport artifact.
    # Verify that the actual ESP-NOW driver survived linking in every Full
    # repeater/observer that claims it, including exact-identity source bases.
    record_build_expectation "bridge.espnow" "_ZN12ESPNowBridge5beginEv"
    if is_repeater_role_target "$pio_env_name"; then
      record_build_expectation "bridge.udp" "_ZN9UDPBridge5beginEv"
      record_application_expectation "bridge.udp.configuration" "udp.enabled"
    fi
  elif [ "$env_name_lc" = mke_s3_repeater ]; then
    record_build_expectation "bridge.espnow" "_ZN12ESPNowBridge5beginEv"
  fi
  if is_nrf52_sensor_ota_pair_target "$env_name" \
      && [ -n "${NRF52_OTA_SENSOR_PROFILE:-}" ]; then
    record_build_capability "sensor.profile.${NRF52_OTA_SENSOR_PROFILE}"
  fi

  if [ "$env_platform" = "ESP32_PLATFORM" ] \
      && [ "$BUILD_PROFILE_FOR_TARGET" = "full" ]; then
    if is_esp32_full_only_bulk_target "$env_name"; then
      record_build_capability "release.full.same_partition_successor"
    elif is_esp32_partition_migration_full_target "$env_name"; then
      record_build_capability "release.full.partition_migration_ota"
    fi
  fi

  if { [ "$env_platform" = "ESP32_PLATFORM" ] || [ "$env_platform" = "NRF52_PLATFORM" ]; } \
      && ! is_kiss_modem_target "$env_name"; then
    local optional_display_marker
    if [ -n "$PIO_CONFIG_JSON" ] \
        && optional_display_marker=$(python3 scripts/optional_display_profiles.py "$pio_env_name" <<<"$PIO_CONFIG_JSON"); then
      record_application_expectation "display.autodetect" "$optional_display_marker"
    fi
  fi

  if [ "$env_platform" = "NRF52_PLATFORM" ] && ! is_kiss_modem_target "$env_name"; then
    if is_t114_display_autodetect_build "$pio_env_name"; then
      record_application_expectation "display.autodetect" \
        "meshcore.capability.display.autodetect.t114.v1"
    fi
    # Both BLE services must reach this compiled, post-link verified handoff.
    record_build_expectation "ota.update.bluetooth" "mesh_nrf52_dfu_jump"
    if { is_lora_ota_build "$env_name" \
          || is_xiao_qspi_canonical_repeater_build "$env_name"; } \
        && ! is_companion_build "$env_name"; then
      # nRF52 applies mOTA in its bootloader, so the ESP32 decoder marker is
      # absent. The checker also verifies the packaged app's EndF/storage layout.
      record_build_expectation "ota.update.lora" "invalid in-place patch geometry"
    fi
  fi

  if [ "$env_platform" = "ESP32_PLATFORM" ]; then
    case "$env_name" in
      Station_G3_ESP32_*)
        # Only the uploadable application, not ELF metadata or a guessed name,
        # can qualify future shared-slot picker/release consolidation.
        if [ "${PIO_ENV_BOARD_BY_NAME[$env_name]:-}" = station-g3-esp32 ]; then
          record_application_expectation "radio.station_g3.auto_slots" \
            "meshcore.capability.station_g3.auto_slots.v1"
        fi
        ;;
    esac
    if is_companion_radio_full_target "$env_name" \
        || { [ "$BUILD_PROFILE_FOR_TARGET" = "standard" ] \
             && requires_esp32_field_browser_ota "$env_name"; }; then
      record_build_expectation "ota.update.wifi" "MeshCore firmware update"
    elif ! is_companion_build "$env_name" \
        && [ "${PIO_ENV_FULL_WIFI_OTA_BY_NAME[$env_name]:-0}" = "1" ] \
        && [ "$BUILD_PROFILE_FOR_TARGET" = "full" ]; then
      record_build_expectation "ota.update.wifi" "Started: http://%s/update"
    fi
    if is_lora_ota_build "$env_name" && ! is_companion_radio_full_target "$env_name"; then
      record_build_expectation "ota.update.lora" "image_hash MISMATCH after decode"
    fi
  fi

  if is_repeater_role_target "$env_name" \
      || is_room_server_role_target "$env_name"; then
    record_build_expectation "cli.retry_preset" "retry.preset"
    if [ "$env_platform" != "STM32_PLATFORM" ]; then
      record_build_expectation "telemetry.history" "telemetry.volt.i2c"
    fi
  fi

  if is_lora_ota_build "$env_name" \
      || is_xiao_qspi_canonical_repeater_build "$env_name"; then
    record_build_expectation "ota.cli" "OTA: status"
  fi

  # A field-installed ESP32 must never leave the release pipeline with every
  # self-update path compiled out. Standard field/server profiles retain the
  # lightweight browser uploader below; prove that its linked HTML is really
  # present rather than trusting build flags or a generic `start ota` command
  # whose board implementation may still be the unsupported stub.
  if [ "$env_platform" = "ESP32_PLATFORM" ] \
      && [ "$BUILD_PROFILE_FOR_TARGET" = "standard" ] \
      && requires_esp32_field_browser_ota "$env_name"; then
    record_build_expectation \
      "web.lightweight_browser_ota" "MeshCore firmware update"
  fi

  if is_rak_gps_retaining_ota_target "$env_name"; then
    # GPS-compatible reduced RAK OTA profiles retain the WisBlock provider.
    # The Serial1 RS-232 profile is deliberately excluded because that UART
    # cannot simultaneously carry the RAK12501 protocol. This evidence is
    # emitted only by the linked provider; generic CLI text is insufficient.
    record_build_expectation \
      "sensor.gps" "meshcore.capability.rak_wisblock_gps.v1"
  fi

  if [[ " ${PLATFORMIO_BUILD_FLAGS:-} " == *" -DMESH_RAK_COMPACT_SENSORS=1 "* ]]; then
    # BSEC is excluded by the compact driver's compile-time guard. Require
    # the standard driver descriptor in the actual application as well.
    record_application_expectation "sensor.bme680.raw" "BME680"
  fi

  if is_rak_i2c_voltage_monitor_ota_target "$env_name"; then
    # Every reduced RAK profile retains this compact monitor set, including
    # the Serial1 RS-232 profile that intentionally omits GPS.
    record_build_expectation "sensor.ina219" "INA219"
    record_build_expectation "sensor.ina226" "INA226"
    record_build_expectation "sensor.ina260" "INA260"
    record_build_expectation "sensor.ina3221" "INA3221"
  fi

  # SensorMesh keeps CommonCLI's unsupported WebConfig callbacks. Its generic
  # command text is linked even though only the board's browser OTA is usable.
  if [ "$env_platform" = "ESP32_PLATFORM" ] \
      && [ "$BUILD_PROFILE_FOR_TARGET" = "full" ] \
      && ! is_esp32_companion_build "$env_name" \
      && ! is_sensor_role_target "$env_name"; then
    pio_env_name=$(get_pio_build_env "$env_name")
    if pio_env_option_contains "$pio_env_name" build_flags "ADMIN_PASSWORD"; then
      record_build_expectation "web.webconfig" "start webconfig"
    fi
  fi

  if is_room_server_role_target "$env_name" \
      && { [ "$env_platform" = "ESP32_PLATFORM" ] || [ "$BUILD_PROFILE_FOR_TARGET" = "full" ]; }; then
    record_build_expectation "room.flood_rule_engine" "flood.rule"
  fi

  if is_companion_radio_full_target "$env_name"; then
    record_build_expectation "companion.temp_radio" "tempradio"
    record_build_expectation "companion.ota_cli" "ota folder"
    record_build_expectation "companion.usb" "+++MESHCORE-TERM-START"
    record_build_expectation "companion.bluetooth" \
      "Companion: starting Bluetooth"
    record_build_expectation "companion.usb_logging" "get usb.logging"
    record_build_expectation "companion.usb_mota_source" "ota folder on"
    record_build_expectation "companion.mota_sender" \
      "_ZN4mesh3ota16StreamMotaSource4read"
    if has_nrf52_dedicated_usb_logging "$env_name"; then
      record_build_expectation "companion.dedicated_usb_logging" \
        "get usb.logging"
    fi
    if [ "$env_platform" = "ESP32_PLATFORM" ]; then
      record_build_expectation "companion.network_terminal" \
        "USB currently owns the Full Companion terminal"
      record_build_expectation "companion.wifi_ota_seeder" \
        "OTA seeder listening on :"
      record_build_expectation "web.webconfig" "start webconfig"
      # WiFi/WebConfig alone does not prove the official app can configure it.
      # Require every read/save operation in the uploadable application, so a
      # Full build fails qualification if its app command handler is omitted.
      # The shared parser composes get/set with the alias key; the save-path
      # error proves the persistent setter is linked, not just WiFi status.
      record_application_expectation "companion.app_wifi.get_enabled" "wifi.enabled"
      record_application_expectation "companion.app_wifi.set_enabled" "Error: WiFi setting could not be saved"
      record_application_expectation "companion.app_wifi.get_ssid" "> (not set)"
      record_application_expectation "companion.app_wifi.set_ssid" "OK - WiFi SSID saved"
      record_application_expectation "companion.app_wifi.get_password" "get wifi.pwd"
      record_application_expectation "companion.app_wifi.set_password" "OK - WiFi password saved"
      record_application_expectation "companion.app_wifi.get_status" "wifi.status"
      record_application_expectation "companion.app_wifi.get_ip" "get wifi.ip"
      # This branch is constant-folded away when the expanded-profile marker
      # is missing. Make artifact qualification prove that canonical Full
      # Companion images really contain the bounded first-boot WiFi policy.
      record_build_expectation "web.unconfigured_setup_cutoff" \
        "WiFi still unconfigured after"
      pio_env_name=$(get_pio_build_env "$env_name")
      if pio_env_option_contains "$pio_env_name" build_flags \
          "WITH_MQTT_BRIDGE"; then
        record_build_expectation "companion.direct_mqtt" "mqtt.status"
      fi
    else
      record_build_expectation "companion.ble_mota_source" \
        "Bluetooth mOTA source"
    fi
  elif is_companion_build "$env_name" \
      && is_lora_ota_build "$env_name"; then
    record_build_expectation "companion.temp_radio" "ERR usage: tempradio"
    record_build_expectation "companion.ota_cli" "OTA: status"
  fi

  case "$env_name_lc" in
    *sensecapindicator*lora*comp*wifi*)
      record_build_expectation "web.webconfig" "start webconfig"
      ;;
  esac

  case "$env_name_lc" in
    *sensecapindicator*companion_radio_full*)
      # A Full Indicator promises self-repair of the RP2040 font asset. Keep
      # the release manifest from treating an HTTPS downloader without the
      # fresh-time gate as equivalent: these stable messages are emitted on
      # the fail-closed NTP-before-TLS path and survive release builds.
      record_build_expectation "indicator.font_recovery_ntp_gate" \
        "requesting fresh NTP time before download"
      record_build_expectation "indicator.font_recovery_tls" \
        "opening TLS connection to"
      ;;
  esac
}

apply_esp32_lora_ota_size_profile() {
  local env_name=$1
  local max_neighbours=$ESP32_FULL_MAX_NEIGHBOURS

  if [ "$BUILD_PROFILE_FOR_TARGET" != "standard" ] \
      || ! requires_esp32_portable_app_slot "$env_name"; then
    return 0
  fi

  # All non-companion ESP32 artifacts must remain installable into the legacy
  # 0x10000..0x150000 app slot. The WebConfig portal is deliberately omitted.
  # Every field/server role retains the compact browser updater. Publishing a
  # repeater, room server, or sensor with both LoRa OTA and browser OTA absent
  # strands it until someone reaches it with a cable. If the updater pushes a
  # constrained target over its slot ceiling, fail that target instead of
  # silently reducing away its last recovery path. MQTT observers and ESP-NOW
  # bridges are always promoted to the expanded FULL profile so they retain the
  # complete CLI and feature set.
  # Companions retain their target defaults because they are installed over USB.
  # Keep ENV_INCLUDE_GPS for boards with onboard GPS; their target sensor
  # managers require that support.
  export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -DWEBCONFIG_DISABLED=1"
  record_build_reduction \
    "web.webconfig omitted to preserve the legacy portable ESP32 app slot"
  if is_lora_ota_only_target "$env_name" \
      || requires_esp32_field_browser_ota "$env_name"; then
    # The no-external-sensors image is also the self-updatable field image. Keep
    # manual browser OTA available on every ESP32 family through the compact
    # uploader, the complete role CLI, and the target's safe neighbor capacity.
    # MeshCore and this source-built dependency set do not use C++
    # exceptions, so omit their otherwise forced runtime tables instead of
    # dropping WiFi OTA, LoRa OTA, USB seeding, or CLI commands.
    append_platformio_build_unflags "-DDISABLE_WIFI_OTA=1 -DMAX_NEIGHBOURS=8 -fexceptions"
    if requires_dram_limited_neighbors "$env_name"; then
      max_neighbours=$DRAM_LIMITED_MAX_NEIGHBOURS
      append_platformio_build_unflags "-DMAX_NEIGHBOURS=254"
    else
      append_platformio_build_unflags "-DMAX_NEIGHBOURS=50"
    fi
    export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -UDISABLE_WIFI_OTA -DLIGHTWEIGHT_WIFI_OTA=1 -DMAX_NEIGHBOURS=${max_neighbours} -fno-exceptions"
    record_build_capability "web.lightweight_browser_ota"
    if is_lora_ota_no_external_sensors_target "$env_name"; then
      # Preserve both update paths and the complete CLI inside the portable
      # slot. These existing compact implementations retain every OTA target
      # name and the exact Ed25519 key/signature format; fixed-base signing
      # trades more CPU time and stack for the 30 KiB precomputed flash table.
      # Full and ordinary standard images retain their normal implementations.
      # C6 inherits the flash table. A portable build selects only the RAM-built table.
      append_platformio_build_unflags "-DED25519_SMALL_BASE=1"
      export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -DED25519_COMPACT_BASE=1 -DED25519_COMPACT_SHA512=1 -DOTA_TARGET_NAME_FRONT_CODED=1"
    fi
  else
    append_platformio_build_unflags "-DLIGHTWEIGHT_WIFI_OTA=1"
    export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -ULIGHTWEIGHT_WIFI_OTA -DDISABLE_WIFI_OTA=1"
    record_build_reduction \
      "web.browser_ota omitted because this portable radio role does not otherwise require WiFi"
  fi

}

apply_esp32_constrained_companion_size_profile() {
  local env_name=$1

  if [ "${PIO_ENV_PLATFORM_BY_NAME[$env_name]:-}" != "ESP32_PLATFORM" ]; then
    return 0
  fi

  # These 1.25 MiB companion images had only 22-66 KiB of measured app-slot
  # headroom. MeshCore and their source-built dependencies do not use C++
  # exceptions, so omit the exception runtime instead of reducing contacts,
  # queues, BLE, WiFi, GPS, display support, or CLI commands. Keep this scoped
  # to measured constrained targets; expanded FULL builds do not need it.
  case "${env_name,,}" in
    station_g2_companion_radio_ble \
      |thinknode_m2_companion_radio_ble \
      |thinknode_m2_companion_radio_wifi \
      |lilygo_t3s3_companion_radio_ble \
      |lilygo_t3s3_companion_radio_ble_ps \
      |lilygo_t3s3_sx1262_companion_radio_ble \
      |lilygo_t3s3_sx1262_companion_radio_ble_ps \
      |lilygo_t3s3_sx1276_companion_radio_ble \
      |nibble_zero_connect_companion_radio_ble_ \
      |nibble_zero_connect_companion_radio_wifi_ \
      |nibble_screen_connect_companion_radio_ble_ \
      |nibble_screen_connect_companion_radio_wifi_)
      append_platformio_build_unflags "-fexceptions"
      export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -fno-exceptions"
      ;;
  esac
}

apply_esp32_iram_advert_storage_profile() {
  local env_name=$1
  if [ "$ESP32_FULL_BUILD" != "1" ] || ! supports_esp32_full_build "$env_name"; then
    return 0
  fi
  # These measured classic ESP32 Full roles have genuine unused SRAM0 IRAM,
  # distinct from byte-accessible D/IRAM heap. Keep all 128 advert records in
  # its existing SDK NOLOAD section; the backend uses explicit word accesses.
  case "${env_name,,}" in
    lilygo_tlora_v2_1_1_6_repeater|lilygo_tlora_v2_1_1_6_repeater_|\
    lilygo_tlora_v2_1_1_6_repeater_observer_mqtt|lilygo_tlora_v2_1_1_6_repeater_observer_mqtt_|\
    lilygo_tlora_v2_1_1_6_room_server|lilygo_tlora_v2_1_1_6_room_server_|\
    lilygo_tlora_v2_1_1_6_room_server_observer_mqtt|lilygo_tlora_v2_1_1_6_room_server_observer_mqtt_|\
    heltec_v2_repeater|heltec_v2_repeater_observer_mqtt|heltec_v2_room_server|heltec_v2_room_server_observer_mqtt|\
    tbeam_repeater_observer_mqtt|tbeam_sx1262_repeater_observer_mqtt|tbeam_sx1276_repeater_observer_mqtt|\
    tbeam_room_server_observer_mqtt|tbeam_sx1262_room_server_observer_mqtt|tbeam_sx1276_room_server_observer_mqtt)
      export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -DFLOOD_ADVERT_IRAM_WORD_STORAGE=1"
      ;;
  esac
  # Only these measured Full builds also move packet and ACK history to SRAM0.
  case "${env_name,,}" in
    lilygo_tlora_v2_1_1_6_repeater_observer_mqtt_|lilygo_tlora_v2_1_1_6_room_server_observer_mqtt_|tbeam_room_server_observer_mqtt)
      export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -DMESH_PACKET_HISTORY_IRAM=1"
      ;;
  esac
}

apply_esp32_full_size_profile() {
  local env_name=$1
  local max_neighbours=$ESP32_FULL_MAX_NEIGHBOURS

  if [ "$ESP32_FULL_BUILD" != "1" ] || ! supports_esp32_full_build "$env_name"; then
    return 0
  fi

  # On 4 MiB boards, leave space in each slot for the packaged image and
  # sector-aligned mOTA metadata. Preserve authentication and upload APIs.
  # Avoid branch padding and prefer smaller relaxed Xtensa calls on the
  # Full repeaters whose images otherwise crowd out the staging metadata.
  case "${env_name,,}" in
    lilygo_t3s3_repeater_observer_mqtt|ebyte_eora-s3_repeater|ebyte_eora-s3_repeater_observer_mqtt)
      export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -mno-target-align -Wl,--size-opt"
      ;;
  esac
  case "${env_name,,}" in
    ebyte_eora-s3_repeater|ebyte_eora-s3_repeater_observer_mqtt|\
    ebyte_eora-s3_room_server|ebyte_eora-s3_room_server_observer_mqtt|\
    waveshare_s3_lr1121_room_server|waveshare_s3_lr1121_room_server_observer_mqtt|\
    lilygo_tlora_c6_repeater_|xiao_c6_repeater_|\
    waveshare_s3_lr1121_repeater|waveshare_s3_lr1121_repeater_observer_mqtt|\
    lilygo_t3s3_sx1262_repeater|lilygo_t3s3_sx1262_room_server|\
    lilygo_t3s3_sx1276_repeater|lilygo_t3s3_sx1276_room_server|\
    lilygo_t3s3_repeater|lilygo_t3s3_room_server|\
    lilygo_t3s3_repeater_observer_mqtt|lilygo_t3s3_room_server_observer_mqtt)
      export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -DMESH_COMPACT_ELEGANT_OTA=1"
      record_build_reduction "WiFi OTA uses the compact upload page; authenticated upload protocol retained"
      ;;
  esac

  case "${env_name,,}" in
    tbeam_repeater_observer_mqtt|tbeam_room_server_observer_mqtt)
      # Keep boot-time crash reporting and both OTA slots on 4 MiB T-Beams.
      export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -DMESH_CLI_COMPACT_REPLIES=1"
      record_build_reduction "CLI replies use concise wording; commands and settings retained"
      ;;
    lilygo_t3s3_sx1262_repeater|lilygo_t3s3_sx1262_room_server|\
    lilygo_t3s3_sx1276_repeater|lilygo_t3s3_sx1276_room_server|\
    lilygo_t3s3_repeater_observer_mqtt|lilygo_t3s3_room_server_observer_mqtt)
      # Exact legacy identities share the T3S3's 4 MiB flash with two OTA
      # slots. Match the universal image's LTO policy while preserving all
      # services, target names, sensors, and the existing partition layout.
      export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -flto -flto-partition=one -DMESH_UNIVERSAL_LTO=1 -ffunction-sections -fdata-sections -mtext-section-literals -mlongcalls"
      append_platformio_extra_script "post:scripts/esp32_universal_radio_lto.py"
      if [[ "${env_name,,}" == *observer_mqtt ]]; then
        # Leave space for the aligned full LoRa manifest in both OTA slots.
        if [[ "${env_name,,}" == lilygo_t3s3_repeater_observer_mqtt ]]; then
          export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -DMESH_CLI_COMPACT_REPLIES=1 -DMESH_CLI_PACK_FORMATS=1"
          record_build_reduction "CLI replies use concise wording; commands and settings retained"
        fi
        export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -DED25519_COMPACT_BASE=1 -DED25519_COMPACT_SHA512=1 -DOTA_TARGET_NAME_FRONT_CODED=1 -DOTA_TARGET_NAME_FINGERPRINTS=1"
      fi
      ;;
    lilygo_tlora_c6_repeater_|lilygo_tlora_c6_room_server_|xiao_c6_repeater_|meshimi_repeater_|m5stack_unit_c6l_repeater)
      # Keep the complete Full C6 images inside its existing 4 MiB OTA layout.
      export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -flto -flto-partition=one -DMESH_UNIVERSAL_LTO=1 -ffunction-sections -fdata-sections"
      append_platformio_extra_script "post:scripts/esp32_universal_radio_lto.py"
      ;;
    ebyte_eora-s3_repeater|ebyte_eora-s3_repeater_observer_mqtt|\
    ebyte_eora-s3_room_server|ebyte_eora-s3_room_server_observer_mqtt|\
    waveshare_s3_lr1121_repeater|waveshare_s3_lr1121_repeater_observer_mqtt|\
    waveshare_s3_lr1121_room_server|waveshare_s3_lr1121_room_server_observer_mqtt)
      # Keep Full observer images inside the existing dual-OTA slots. The
      # Plain Repeater and Room use their observer compile bases while keeping
      # their own OTA identities. Keep space for staged LoRa update metadata.
      export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -flto -flto-partition=one -DMESH_UNIVERSAL_LTO=1 -ffunction-sections -fdata-sections -mtext-section-literals -mlongcalls"
      append_platformio_extra_script "post:scripts/esp32_universal_radio_lto.py"
      if [[ "${env_name,,}" == ebyte_eora-s3_repeater* ]]; then
        # Pack CLI formats losslessly and retain every target name and ID.
        export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -DOTA_TARGET_NAME_FINGERPRINTS=1 -DMESH_CLI_PACK_FORMATS=1"
      fi
      ;;
    heltec_v2_repeater|heltec_v2_repeater_observer_mqtt|heltec_v2_room_server|heltec_v2_room_server_observer_mqtt|\
    heltec_v3_repeater|heltec_v3_repeater_observer_mqtt)
      # Keep the browser terminal and grow scrollback on demand, using less
      # internal memory when the Full image's transports start together.
      export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -DMESH_TERMINAL_INITIAL_OUTPUT_CAPACITY=1024"
      record_build_reduction "web.terminal initial scrollback 1024 bytes; grows up to 32768 bytes when memory permits"
      ;;
    tenstar_c3_sx1262_repeater|\
    heltec_wireless_tracker_room_server|heltec_wireless_tracker_room_server_observer_mqtt|\
    heltec_wireless_tracker_repeater|heltec_wireless_tracker_repeater_observer_mqtt|\
    heltec_tracker_v1_1_repeater_observer_mqtt)
      # Retain all flood rules and neighbor records. Browser scrollback grows
      # dynamically beyond this initial size when sufficient heap is free.
      export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -DMESH_TERMINAL_INITIAL_OUTPUT_CAPACITY=2048"
      record_build_reduction "web.terminal initial scrollback 2048 bytes; grows up to 32768 bytes when memory permits"
      ;;
    lilygo_tlora_v2_1_1_6_repeater_observer_mqtt_)
      # Keep recent-repeater history in RTC SLOW and preserve the OTA block
      # size with a smaller DEFLATE hash table. Share the room's link policy.
      export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -DMESH_RECENT_REPEATERS_RTC_SLOW=1 -DMESHCORE_OTA_DEFLATE_HASH_BITS=7"
      record_build_reduction "OTA encoder uses a 128-entry match table; 2 KiB blocks retained"
      ;&
    lilygo_tlora_v2_1_1_6_room_server|lilygo_tlora_v2_1_1_6_room_server_|\
    lilygo_tlora_v2_1_1_6_room_server_observer_mqtt|lilygo_tlora_v2_1_1_6_room_server_observer_mqtt_)
      # Keep the complete firmware in both slots and grow scrollback on demand.
      export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -flto -flto-partition=one -DMESH_UNIVERSAL_LTO=1 -ffunction-sections -fdata-sections -mtext-section-literals -mlongcalls -DMESH_TERMINAL_INITIAL_OUTPUT_CAPACITY=512"
      # Reconstruct every OTA target name and verify its full ID on lookup.
      export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -DOTA_TARGET_NAME_FINGERPRINTS=1"
      append_platformio_extra_script "post:scripts/esp32_universal_radio_lto.py"
      record_build_reduction "web.terminal initial scrollback 512 bytes; grows up to 32768 bytes when memory permits"
      ;;
    heltec_wsl3_repeater)
      export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -DMESH_TERMINAL_INITIAL_OUTPUT_CAPACITY=1024"
      record_build_reduction "web.terminal initial scrollback 1024 bytes; grows up to 32768 bytes when memory permits"
      ;;
    thinknode_m7_repeater|thinknode_m7_repeater_observer_mqtt|\
    lilygo_teth_elite_sx1262_repeater|lilygo_teth_elite_sx1262_repeater_observer_mqtt|\
    lilygo_tbeam_1w_repeater|lilygo_tbeam_1w_repeater_bridge_espnow|lilygo_tbeam_1w_repeater_observer_mqtt|\
    t_beam_s3_supreme_sx1262_repeater|t_beam_s3_supreme_sx1262_repeater_bridge_espnow|\
    t_beam_s3_supreme_sx1262_repeater_observer_mqtt|wio_tracker_l2_repeater|\
    heltec_rc32_repeater|heltec_rc32_repeater_bridge_espnow|heltec_rc32_repeater_observer_mqtt|\
    heltec_rc32_without_display_repeater|heltec_rc32_without_display_repeater_bridge_espnow|\
    heltec_rc32_without_display_repeater_observer_mqtt|\
    heltec_e213_repeater|heltec_e213_repeater_bridge_espnow|heltec_e213_repeater_observer_mqtt|\
    heltec_e290_repeater|heltec_e290_repeater_bridge_espnow|heltec_e290_repeater_observer_mqtt|\
    heltec_t190_repeater|heltec_t190_repeater_|heltec_t190_repeater_bridge_espnow|heltec_t190_repeater_observer_mqtt|\
    station_g2_repeater|station_g2_repeater_bridge_espnow|station_g2_logging_repeater|\
    station_g2_logging_repeater_bridge_espnow|station_g2_repeater_observer_mqtt|\
    station_g3_esp32_repeater|station_g3_esp32_logging_repeater|station_g3_esp32_repeater_observer_mqtt|\
    station_g3_esp32_r2_repeater|station_g3_esp32_r2_repeater_observer_mqtt|\
    rak_3112_repeater|rak_3112_repeater_bridge_rs232|rak_3112_repeater_bridge_espnow|rak_3112_repeater_observer_mqtt|\
    meshnology_w12_repeater|meshnology_w12_repeater_bridge_espnow|meshnology_w12_repeater_observer_mqtt|\
    heltec_v4_repeater|heltec_v4_repeater_bridge_espnow|heltec_v4_repeater_observer_mqtt|\
    heltec_v4_expansionkit_repeater|heltec_v4_expansionkit_repeater_observer_mqtt|\
    heltec_v4_tft_repeater|heltec_v4_tft_repeater_bridge_espnow|\
    heltec_v4_r8_repeater|heltec_v4_r8_repeater_bridge_espnow|heltec_v4_r8_repeater_observer_mqtt|\
    heltec_v4_r8_tft_repeater|heltec_v4_r8_tft_repeater_bridge_espnow|heltec_v4_r8_tft_repeater_observer_mqtt)
      # These boards have onboard PSRAM. Keep complete repeater tables in
      # verified external memory; their resident radio paths also use the
      # internal headroom. Missing PSRAM leaves USB recovery alive.
      export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -DMESH_REPEATER_REQUIRE_PSRAM=1"
      ;;
  esac

  case "${env_name,,}" in
    heltec_wireless_tracker_repeater|heltec_wireless_tracker_repeater_observer_mqtt|\
    heltec_tracker_v2_repeater|heltec_tracker_v2_repeater_observer_mqtt)
      # Preserve the full 160x80 UI and panel RGB565 scanout with a compact
      # RGB332 canvas. The eight named UI colors remain exact; intermediate
      # colors use the same supported 256-color path as the T096.
      export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -DST7735_BUFFER_COLOR_DEPTH=8"
      record_build_reduction "display.framebuffer uses 256-color RGB332 storage; 160x80 geometry and all screen controls retained"
      ;;
  esac

  case "${env_name,,}" in
    heltec_wireless_tracker_repeater|heltec_wireless_tracker_repeater_observer_mqtt|\
    heltec_tracker_v2_repeater|heltec_tracker_v2_repeater_observer_mqtt|\
    heltec_wsl3_repeater|heltec_wsl3_repeater_observer_mqtt)
      # These complete S3 repeater images are close to their internal RAM
      # boundary. Optimize the actual linked code instead of lowering the
      # runtime reserve or cutting tables, transports, or OTA capabilities.
      export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -flto -flto-partition=one -DMESH_UNIVERSAL_LTO=1 -ffunction-sections -fdata-sections -mtext-section-literals -mlongcalls"
      append_platformio_extra_script "post:scripts/esp32_universal_radio_lto.py"
      ;;
  esac

  # The FULL artifact uses the board's dual-OTA slots, so restore features that
  # target or legacy-slot profiles disabled only to save application space.
  append_platformio_build_unflags "-DWEBCONFIG_DISABLED=1"
  export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -UWEBCONFIG_DISABLED -DWIFI_OTA_SEEDER=1 -DMESHCORE_EXPANDED_PARTITION_PROFILE=1"
  if is_room_server_role_target "$env_name"; then
    export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -DMESH_ENABLE_ROOM_FLOOD_RULE_ENGINE=1"
  fi

  # Keep ordinary builds at their board-defined neighbor capacity. FULL builds
  # normally use the largest table supported by the one-byte neighbor discovery
  # indexes. Explicitly DRAM-limited classic ESP32 observers retain 50 entries.
  if requires_dram_limited_neighbors "$env_name"; then
    max_neighbours=$DRAM_LIMITED_MAX_NEIGHBOURS
    append_platformio_build_unflags "-DMAX_NEIGHBOURS=8"
  else
    append_platformio_build_unflags "-DMAX_NEIGHBOURS=50 -DMAX_NEIGHBOURS=8"
  fi
  export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -DMAX_NEIGHBOURS=${max_neighbours}"

  case "${env_name,,}" in
    heltec_wireless_tracker_room_server|heltec_wireless_tracker_room_server_observer_mqtt|\
    heltec_tracker_v1_1_room_server_observer_mqtt|heltec_tracker_v2_room_server|\
    heltec_tracker_v2_room_server_observer_mqtt|\
    heltec_t190_room_server_|heltec_t190_room_server_observer_mqtt|\
    lilygo_teth_elite_sx1262_room_server|lilygo_teth_elite_sx1262_room_server_observer_mqtt|\
    thinknode_m7_room_server|thinknode_m7_room_server_observer_mqtt|\
    heltec_e213_room_server*|heltec_e290_room_server*|meshadventurer*_room_server*|\
    rak_3112_room_server*|station_g2_room_server*|station_g3_esp32_room_server*|\
    heltec_rc32_room_server*|heltec_v4_r8*_room_server*|meshnology_w12_room_server*|\
    heltec_v4_room_server|heltec_v4_room_server_observer_mqtt)
      # Preserve the complete Room post table and source geometry; compute
      # Merkle proofs from bounded groups instead of caching every leaf.
      export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -DOTA_BOUNDED_SOURCE_PROOFS=1"
      ;;
    tbeam_room_server|heltec_v2_room_server|heltec_v2_room_server_observer_mqtt|\
    lilygo_tlora_v2_1_1_6_room_server|lilygo_tlora_v2_1_1_6_room_server_|\
    lilygo_tlora_v2_1_1_6_room_server_observer_mqtt|lilygo_tlora_v2_1_1_6_room_server_observer_mqtt_|\
    tbeam_room_server_observer_mqtt|tbeam_sx1262_room_server_observer_mqtt|tbeam_sx1276_room_server_observer_mqtt)
      if [[ "${env_name,,}" == tbeam_room_server_observer_mqtt ]]; then
        export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -DROOM_REPLAY_CACHE_RTC_SLOW_STORAGE=1 -DROOM_GAMES_PSRAM_STORAGE=1"
      elif [[ "${env_name,,}" == lilygo_tlora_v2_1_1_6_room_server* ]]; then
        export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -DROOM_GAMES_RTC_SLOW_STORAGE=1 -DMESH_COMPACT_ELEGANT_OTA=1"
        record_build_reduction "WiFi OTA uses the compact upload page; authenticated upload protocol retained"
      fi
      # Preserve all 32 Room posts in genuine byte-accessible RTC SLOW memory.
      # The bounded proof implementation serves the same maximum 4096 leaves
      # without retaining the legacy 16 KiB leaf cache alongside Room services.
      export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -DROOM_POSTS_RTC_SLOW_STORAGE=1 -DOTA_BOUNDED_SOURCE_PROOFS=1"
      ;;
    tbeam_repeater_observer_mqtt|tbeam_sx1262_repeater_observer_mqtt|tbeam_sx1276_repeater_observer_mqtt)
      # MQTT/TLS plus OTA left only 3.3 KiB of static-region headroom with
      # 63 rules. Retain the complete rule engine with a 31-entry table.
      append_platformio_build_unflags "-DFLOOD_PACKET_FILTER_SLOTS=63"
      export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -DFLOOD_PACKET_FILTER_SLOTS=31"
      export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -DED25519_COMPACT_BASE=1 -DED25519_COMPACT_SHA512=1 -DOTA_TARGET_NAME_FRONT_CODED=1"
      record_build_reduction \
        "mesh.flood_rules limited to 31 by measured internal DRAM; complete rule engine retained"
      ;;
    generic_e22_m33s_repeater_bridge_espnow|\
    meshadventurer_m33s_repeater_bridge_espnow|\
    generic_e22_repeater_bridge_espnow|\
    generic_e22_sx1262_repeater_bridge_espnow|\
    generic_e22_sx1268_repeater_bridge_espnow|\
    heltec_v2_repeater_bridge_espnow|\
    lilygo_tlora_v2_1_1_6_repeater_bridge_espnow|\
    meshadventurer_repeater_bridge_espnow|\
    meshadventurer_sx1262_repeater_bridge_espnow|\
    meshadventurer_sx1268_repeater_bridge_espnow|\
    tbeam_repeater_bridge_espnow|\
    tbeam_sx1262_repeater_bridge_espnow|\
    tbeam_sx1276_repeater_bridge_espnow)
      if [ "${PACKET_LOGGING_OVERRIDE,,}" = "on" ]; then
        append_platformio_build_unflags "-DFLOOD_PACKET_FILTER_SLOTS=63"
        export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -DFLOOD_PACKET_FILTER_SLOTS=47"
        record_build_reduction \
          "mesh.flood_rules limited to 47 by measured internal DRAM; complete rule engine retained"
      fi
      ;;
  esac

  # Preserve all 128 advert-source records and complete Full settings. These
  # exact S3 recipes use real retained RTC banks for part of the same table.
  case "${env_name,,}" in
    sensecapindicator-lora_repeater|sensecapindicator-lora-n16r2_repeater)
      # Keep all 128 Indicator advert records. Place 72 records in RTC RAM to
      # make internal space for the display, local font task and Full wireless.
      export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -DFLOOD_ADVERT_RTC_FAST_SLOTS=32 -DFLOOD_ADVERT_RTC_SLOW_SLOTS=40"
      ;;
    xiao_s3_repeater|xiao_s3_repeater_observer_mqtt)
      export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -DFLOOD_ADVERT_RTC_FAST_SLOTS=40 -DFLOOD_ADVERT_RTC_SLOW_SLOTS=36"
      ;;
    lilygo_t3s3_repeater|lilygo_t3s3_repeater_observer_mqtt|\
    ebyte_eora-s3_repeater|ebyte_eora-s3_repeater_observer_mqtt|xiao_s3_wio_repeater|xiao_s3_wio_repeater_observer_mqtt)
      export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -DFLOOD_ADVERT_RTC_FAST_SLOTS=36 -DFLOOD_ADVERT_RTC_SLOW_SLOTS=36"
      ;;
    heltec_wireless_tracker_repeater|heltec_wireless_tracker_repeater_observer_mqtt|\
    heltec_tracker_v2_repeater|heltec_tracker_v2_repeater_observer_mqtt)
      export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -DFLOOD_ADVERT_RTC_FAST_SLOTS=50 -DFLOOD_ADVERT_RTC_SLOW_SLOTS=50"
      ;;
    heltec_t190_repeater_|heltec_t190_repeater_observer_mqtt|\
    heltec_v3_repeater|heltec_v3_repeater_observer_mqtt|\
    heltec_v3_repeater_bridge_rs232|heltec_v3_repeater_bridge_espnow)
      # Preserve all 128 records while moving 48 into retained RTC banks.
      # V3 uses the released internal space for resident radio switching code.
      export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -DFLOOD_ADVERT_RTC_FAST_SLOTS=16 -DFLOOD_ADVERT_RTC_SLOW_SLOTS=32"
      ;;
  esac

  # Keep the complete seven-day counters in the byte-accessible RTC bank on
  # Full recipes where the table would otherwise consume the internal heap.
  # The linked RAM check validates the bank before removing the heap charge.
  case "${env_name,,}" in
    heltec_tracker_v1_1_repeater_observer_mqtt|heltec_v2_repeater|\
    heltec_v3_repeater|heltec_v3_repeater_observer_mqtt|\
    heltec_wireless_paper_repeater|lilygo_teth_elite_sx1262_repeater|\
    lilygo_tlora_v2_1_1_6_repeater_observer_mqtt_|\
    tenstar_c3_repeater|tenstar_c3_sx1262_repeater|tenstar_c3_sx1268_repeater|\
    xiao_c3_repeater|xiao_s3_repeater|xiao_s3_repeater_observer_mqtt|xiao_s3_wio_repeater)
      export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -DMESH_FLOOD_RULE_ACTIVITY_RTC=1"
      ;;
    lilygo_tlora_v2_1_1_6_room_server_observer_mqtt_)
      # Room posts and games already occupy RTC SLOW. Keep the weekly
      # counters in the normal heap and use the smaller encoder table.
      export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -DMESHCORE_OTA_DEFLATE_HASH_BITS=7"
      record_build_reduction "OTA encoder uses a 128-entry match table; 2 KiB blocks retained"
      ;;
  esac

  # Restore the full ElegantOTA implementation only when the target already
  # declares its dependency. Some ESP32-C6 targets intentionally have no
  # compatible ElegantOTA library and retain their target WiFi-OTA setting.
  if [ "${PIO_ENV_FULL_WIFI_OTA_BY_NAME[$env_name]:-0}" = "1" ]; then
    append_platformio_build_unflags "-DDISABLE_WIFI_OTA=1 -DLIGHTWEIGHT_WIFI_OTA=1"
    export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -UDISABLE_WIFI_OTA -ULIGHTWEIGHT_WIFI_OTA"
  fi

  if requires_esp32_companion_full_ota_fallback "$env_name"; then
    append_platformio_build_unflags "-DMAX_CONTACTS=350 -DMAX_CONTACTS=160 -DMAX_GROUP_CHANNELS=40 -DOFFLINE_QUEUE_SIZE=512 -DOFFLINE_QUEUE_SIZE=256 -DOFFLINE_QUEUE_SIZE=128"
    export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -DMAX_CONTACTS=100 -DMAX_GROUP_CHANNELS=8 -DOFFLINE_QUEUE_SIZE=16"
  fi
}

apply_esp32_full_async_tcp_profile() {
  local env_name=$1

  if [ "${PIO_ENV_PLATFORM_BY_NAME[$env_name]:-}" != "ESP32_PLATFORM" ] \
      || { [ "$ESP32_FULL_BUILD" != "1" ] \
           && ! is_esp32_companion_radio_full_target "$env_name"; }; then
    return 0
  fi

  # AsyncTCP 3.x defaults to a 16 KiB task stack. A feature-complete image can
  # have less than that as one contiguous internal-DRAM block by the time its
  # WebConfig server starts, even when total/PSRAM capacity remains plentiful.
  # Use the library's documented 4 KiB reduced configuration. Eight KiB let
  # the task start on the most constrained measured Full Companion, but left
  # too little internal heap to retire successive HTTP responses reliably.
  # Pin its event/callback task to the application core as recommended by the
  # library. Leaving it on the WiFi/Bluetooth core lets a long response to a
  # lossy client starve the shared radio until even ARP recovery fails.
  # Also disable ESPAsyncWebServer's optional 2-MSS in-flight gate. A slow peer
  # can acknowledge one MSS at a time; after a fixed response crosses the TCP
  # window the gate then waits forever for two MSS of space. WebConfig's
  # response fillers are fast flash/memory copies, and the TCP send buffer still
  # provides back-pressure without that gate.
  export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -DCONFIG_ASYNC_TCP_STACK_SIZE=4096 -DCONFIG_ASYNC_TCP_RUNNING_CORE=1 -DASYNCWEBSERVER_USE_CHUNK_INFLIGHT=0"
}

apply_repeater_neighbor_capacity() {
  local env_name=$1
  local max_neighbours=$REPEATER_MAX_NEIGHBOURS

  if ! is_repeater_role_target "$env_name"; then
    return 0
  fi
  # Paired nRF52 OTA profiles retain their exact board recipe's capacity.
  # Enlarging a table here can invalidate the full image's reserved OTA RAM.
  if [ -n "${NRF52_OTA_SENSOR_PROFILE:-}" ] \
      && is_nrf52_sensor_ota_pair_target "$env_name"; then
    return 0
  fi

  # Repeater discovery uses one-byte indexes, so 254 is the largest usable
  # table. Keep explicitly constrained targets at their measured safe capacity.
  if requires_dram_limited_neighbors "$env_name"; then
    max_neighbours=$DRAM_LIMITED_MAX_NEIGHBOURS
    append_platformio_build_unflags "-DMAX_NEIGHBOURS=8 -DMAX_NEIGHBOURS=254"
    record_build_reduction \
      "mesh.neighbors limited to ${DRAM_LIMITED_MAX_NEIGHBOURS} by measured RAM/flash capacity"
  else
    append_platformio_build_unflags "-DMAX_NEIGHBOURS=8 -DMAX_NEIGHBOURS=50"
  fi
  export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -DMAX_NEIGHBOURS=${max_neighbours}"
}

# FHSS adds one scheduler per transceiver. On the smallest Full builds keep
# the existing cooperative writer instead of allocating a second task.
apply_esp32_fhss_size_profile() {
  local target=${1,,}
  # Leave room in each 4 MiB board's inactive slot for aligned mOTA metadata.
  # Only the expanded observer images combine WiFi, MQTT and these radios.
  if [ "$ESP32_FULL_BUILD" = 1 ]; then
    case "$target" in
      tbeam_repeater_observer_mqtt|tbeam_room_server_observer_mqtt)
        # Use the bounded GPS functions for valid coordinates and share
        # the Arduino timestamp. Reserve space for the aligned OTA manifest.
        export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -DMESH_COMPACT_GPS_MATH=1 -include variants/lilygo_tbeam_universal/CompactArduinoLog.h"
        record_build_reduction "Arduino C and C++ logs omit source locations and function names"
        ;;
      ebyte_eora-s3_repeater|ebyte_eora-s3_repeater_observer_mqtt|\
      ebyte_eora-s3_room_server|ebyte_eora-s3_room_server_observer_mqtt|\
      lilygo_t3s3_repeater|lilygo_t3s3_repeater_observer_mqtt|\
      lilygo_t3s3_room_server|lilygo_t3s3_room_server_observer_mqtt)
        export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -DMESH_FHSS_ONLY=1"
        record_build_reduction "FHSS replaces Radio2. Fixed-frequency primary radio retained"
        ;;
    esac
  fi
  case "$target" in
    heltec_v3_companion_radio_full|heltec_v2_companion_radio_full|heltec_wsl3_companion_radio_full|\
    generic_espnow_companion_radio_full|mke_s3_companion_radio_full|\
    lilygo_tlora_v2_1_1_6_*|meshadventurer*companion_radio_full|\
    tbeam_repeater_observer_mqtt|tbeam_room_server_observer_mqtt|\
    heltec_wireless_paper_repeater*|heltec_wireless_tracker_repeater*|heltec_wireless_tracker_room_server*|\
    heltec_tracker_v1_1_repeater*|heltec_tracker_v2_repeater*|heltec_tracker_v2_room_server*|\
    heltec_v2_repeater*|heltec_v2_room_server*|heltec_v3_repeater*|heltec_wsl3_repeater*|\
    xiao_c3_repeater*|heltec_ct62_repeater*|sensecapindicator-lora*repeater*|\
    tenstar_c3_repeater*|tenstar_c3_sx1262_repeater*|tenstar_c3_sx1268_repeater*|\
    geprc_linkflow_900_repeater*|waveshare_s3_lr1121_repeater*)
      export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -DMESH_FHSS_COOPERATIVE_STORAGE=1"
      record_build_reduction "FHSS uses cooperative storage without a background task"
      ;;
  esac
  case "$target" in
    tbeam_room_server_observer_mqtt|heltec_wireless_paper_repeater*|heltec_v2_repeater*|\
    heltec_tracker_v1_1_repeater*|heltec_wsl3_repeater*|heltec_v3_repeater*|xiao_c3_repeater*)
      export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -DMESHCORE_OTA_DEFLATE_HASH_BITS=7"
      record_build_reduction "OTA encoder uses a 128-entry match table; 2 KiB blocks retained"
      ;;
  esac
}

apply_stm32_companion_size_profile() {
  local env_name=$1

  [ "${PIO_ENV_PLATFORM_BY_NAME[$env_name]:-}" = "STM32_PLATFORM" ] || return 0
  if [ "$STM32_FHSS_ONLY" = 1 ]; then
    export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -DMESH_ENABLE_FHSS=1 -DMESH_FHSS_ONLY=1"
    record_build_reduction "FHSS replaces Radio2. Fixed-frequency primary radio retained"
  fi
  case "$env_name" in
    Tiny_Relay_companion_radio_usb|wio-e5-mini_companion_radio_usb|wio-e5_companion_radio_usb)
      # GCC 14's switch tables put these 1.17.1.8 images 24-156 bytes over
      # their existing app boundary. Branch-based switches preserve the USB
      # protocol, CLI, crypto and 32 KiB filesystem without removing features.
      export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -flto-partition=one -fno-jump-tables -fno-tree-switch-conversion"
      ;;
  esac
}

apply_nrf52_size_profile() {
  local env_name=$1

  if [ "${PIO_ENV_PLATFORM_BY_NAME[$env_name]:-}" != "NRF52_PLATFORM" ]; then
    return 0
  fi
  if ! is_repeater_role_target "$env_name" \
      && ! is_nrf52_companion_radio_full_target "$env_name" \
      && { ! is_lora_ota_build "$env_name" \
           || ! is_lora_ota_only_target "$env_name"; }; then
    return 0
  fi

  # The framework defaults to -Ofast, which expands repeated Curve25519
  # arithmetic when software Ed25519 is linked alongside CC310. Inherit the
  # canonical nrf52_base -Oz optimizer rather than appending a weaker -Os
  # override for repeaters, Full Companion, and constrained OTA
  # recipes. Keep hardware crypto, software fallback, sensors, transports,
  # OTA, the 8 KiB loop stack, and each board's application/storage layout.
  append_platformio_build_unflags "-Ofast"

  if [ "${NRF52_OTA_SENSOR_PROFILE:-}" = full ]; then
    case "${env_name,,}" in
      heltec_t096_repeater_lora_ota_no_external_sensors|heltec_t114_repeater_lora_ota_no_external_sensors|\
      heltec_t096_repeater_bridge_nrf52|heltec_t114_repeater_bridge_nrf52)
        # The standalone T114 Full repeater needs the same 100 KiB S140
        # reserve even when its version predates detachable installers.
        if uses_nrf52_installer_format || [[ -z "${MESHCORE_NRF52_EMBED_BOOTLOADER:-}" \
            && "${env_name,,}" == heltec_t114_repeater_lora_ota_no_external_sensors ]]; then
          # Use the RAK's compact software fallback and settings codec
          # to keep the full display and sensor set with internal OTA.
          export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -DED25519_COMPACT_FIELD=1 -DED25519_COMPACT_SCALAR=1 -DMESH_STM32_COMPACT_PREFS_CORE=1"
          apply_nrf52_slot_size_flags
          apply_nrf52_tight_slot_flags
        fi
        ;;
    esac
    case "${env_name,,}" in
      rak_3401_repeater_lora_ota_no_external_sensors|rak_3401_repeater_unified_lora_ota)
        # Keep the weekly activity table with a two-block adaptive flight.
        export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -DOTA_FETCH_PIPELINE=2"
        record_build_reduction "LoRa OTA receives up to two blocks per flight with Full sensors"
        ;;
      heltec_t096_repeater_bridge_nrf52|heltec_t114_repeater_lora_ota_no_external_sensors|\
      rak_4631_repeater_lora_ota_no_external_sensors|rak_4631_repeater_unified_lora_ota)
        # These Heltec receivers need the same heap headroom as the RAK4631.
        if [[ "${env_name,,}" == heltec_t114_repeater_* ]]; then
          export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -DMC_RADIO_RETUNE_PROGRAM_ONLY=1"
        elif [ "${env_name,,}" = heltec_t096_repeater_bridge_nrf52 ]; then
          export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -DMESH_NRF52_USB_TERMINAL_BUFFER_SIZE=3328"
        fi
        # Keep the weekly activity table alongside one reassembly buffer.
        export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -DOTA_FETCH_PIPELINE=1"
        record_build_reduction "LoRa OTA receives one block per flight with Full sensors"
        ;;
    esac
  fi

  # Color-display repeaters retain the 64 KiB reset-retained OTA arena,
  # 8 KiB loop stack, 50 neighbours, sensors and their full runtime margin.
  # T096 already uses the smaller RGB332 canvas. Select it for T1's
  # constrained repeater too; keep Companion and other T1 display choices.
  # All 160x80 pixels and the driver's eight named UI colors are retained.
  case "${env_name,,}" in
    heltec_t096_repeater_lora_ota_no_external_sensors|heltec_t096_repeater_bridge_nrf52|\
    heltec_t1_repeater_lora_ota_no_external_sensors)
      append_platformio_build_unflags "-DFLOOD_PACKET_FILTER_SLOTS=63"
      export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -DFLOOD_PACKET_FILTER_SLOTS=32"
      if [ "${env_name,,}" = "heltec_t1_repeater_lora_ota_no_external_sensors" ]; then
        append_platformio_build_unflags "-DST7735_BUFFER_COLOR_DEPTH=16"
        export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -DST7735_BUFFER_COLOR_DEPTH=8"
      fi
      record_build_reduction \
        "mesh.flood_rules limited to 32 by qualified internal RAM; complete rule engine, 8 KiB loop stack, 50 neighbors, RGB332 color display, GPS, sensors, and OTA retained"
      ;;
    heltec_t114_repeater_bridge_nrf52|rak_3401_repeater_bridge_rs232_serial1|\
    rak_3401_repeater_bridge_nrf52|rak_4631_repeater_bridge_nrf52|rak_4631_repeater_gps_power)
      # Leave room for the bridge and the retained OTA arena. The 3401
      # serial profile also starts BLE workers, with their own stacks.
      if [ -n "${NRF52_OTA_SENSOR_PROFILE:-}" ]; then
        local rules=59
        if [ "${env_name,,}" = heltec_t114_repeater_bridge_nrf52 ]; then
          rules=47
          export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -DMC_RADIO_RETUNE_PROGRAM_ONLY=1 -DMESH_NRF52_USB_TERMINAL_BUFFER_SIZE=3328"
        elif [ "${env_name,,}" = rak_3401_repeater_bridge_rs232_serial1 ]; then
          rules=32
          # Keep the complete 3072-byte USB reply reserve plus diagnostic space.
          export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -DMESH_NRF52_USB_TERMINAL_BUFFER_SIZE=3328"
        elif [ "${env_name,,}" = rak_4631_repeater_gps_power ]; then
          rules=32
        fi
        append_platformio_build_unflags "-DFLOOD_PACKET_FILTER_SLOTS=63"
        export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -DFLOOD_PACKET_FILTER_SLOTS=${rules} -DOTA_FETCH_PIPELINE=1"
        record_build_reduction "mesh.flood_rules limited to ${rules}. LoRa OTA receives one block per flight to retain bridge and sensor support."
      fi
      ;;
    rak_3401_repeater_unified_lora_ota)
      # Internal staging keeps a reset-retained 64 KiB arena even when the
      # unified image can also select QSPI. Its complete sensor profile is
      # 1,508 bytes short at 63 rules. Reserve 3,200 fewer rule-table bytes;
      # keep the 8 KiB stack, 50 neighbors, all sensors and both OTA stores.
      append_platformio_build_unflags "-DFLOOD_PACKET_FILTER_SLOTS=63"
      export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -DFLOOD_PACKET_FILTER_SLOTS=47"
      record_build_reduction \
        "mesh.flood_rules limited to 47 by measured internal RAM; complete rule engine, 8 KiB loop stack, 50 neighbors, GPS, sensors, and unified internal/QSPI OTA retained"
      ;;
    rak_3401_repeater_lora_ota_no_external_sensors|\
    rak_4631_repeater_lora_ota_no_external_sensors|rak_4631_repeater_unified_lora_ota)
      # Full sensors and the internal staging arena leave little room for
      # the expanded rule table in these RAK storage recipes.
      if [ "${NRF52_OTA_SENSOR_PROFILE:-}" = full ]; then
        append_platformio_build_unflags "-DFLOOD_PACKET_FILTER_SLOTS=63"
        export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -DFLOOD_PACKET_FILTER_SLOTS=59"
        record_build_reduction \
          "mesh.flood_rules limited to 59 by measured internal RAM; full sensors and LoRa OTA retained"
      fi
      ;;
  esac
}

apply_lora_ota_no_external_sensors_profile() {
  local env_name=$1
  local omitted_sensor_flags="ENV_INCLUDE_AHTX0 ENV_INCLUDE_BME280 ENV_INCLUDE_BMP280 ENV_INCLUDE_SHTC3 ENV_INCLUDE_SHT4X ENV_INCLUDE_LPS22HB ENV_INCLUDE_MLX90614 ENV_INCLUDE_VL53L0X ENV_INCLUDE_BME680 ENV_INCLUDE_BMP085 ENV_INCLUDE_RAK12035 ENV_INCLUDE_BME680_BSEC"
  local voltage_monitor_flags="ENV_INCLUDE_INA3221 ENV_INCLUDE_INA219 ENV_INCLUDE_INA226 ENV_INCLUDE_INA260"
  local flag
  local omit_unflags=""
  local omit_overrides=""
  local retain_overrides=""

  if [ "$SKIP_DECLARED_REDUCTIONS" = "1" ]; then
    return 0
  fi
  if ! is_lora_ota_build "$env_name" \
      || { ! is_lora_ota_no_external_sensors_target "$env_name" \
           && [ "${NRF52_OTA_SENSOR_PROFILE:-}" != "reduced" ]; }; then
    return 0
  fi

  # The explicit LoRa-OTA sibling drops selected optional environmental and
  # ranging drivers; it does not globally disable I2C or board peripherals.
  # RAK3401/RAK4631 keep the compact INA voltage/current monitor set because it
  # costs less than 5 KiB and covers their most common external telemetry use.
  # The ordinary sibling remains fully sensor-enabled.
  # GPS availability follows the exact target recipe. In particular, the
  # RAK3401/RAK4631 Serial1 RS-232 bridge omits GPS because both need the
  # same UART; other reduced RAK profiles below retain compatible GPS paths.
  if ! is_rak_i2c_voltage_monitor_ota_target "$env_name"; then
    omitted_sensor_flags+=" ${voltage_monitor_flags}"
  fi
  for flag in $omitted_sensor_flags; do
    omit_unflags+=" -D${flag}=1"
    omit_overrides+=" -U${flag}"
  done
  append_platformio_build_unflags "$omit_unflags"

  if is_rak_i2c_voltage_monitor_ota_target "$env_name"; then
    for flag in $voltage_monitor_flags; do
      retain_overrides+=" -D${flag}=1"
    done
    # Keep only this image's readable OTA name in the reduced RAK profiles.
    # A non-OTA-prefixed marker is deliberately not copied from a reduced
    # logical recipe into the Full sensor pass by apply_logical_ota_tuning_flags.
    retain_overrides+=" -DMESH_OTA_LOCAL_TARGET_NAME_ONLY=1"
    record_build_reduction \
      "ota target-name catalog omitted; local target name and numeric OTA matching retained"
    export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS}${omit_overrides}${retain_overrides}"
    if is_rak_gps_retaining_ota_target "$env_name"; then
      record_build_reduction \
        "selected optional environmental/ranging drivers omitted; INA219/INA226/INA260/INA3221 and board display/RTC/GPS retained; RAK12500 and INA3221 require distinct configured I2C addresses"
    else
      record_build_reduction \
        "selected optional environmental/ranging drivers and GPS omitted; INA219/INA226/INA260/INA3221 and board display/RTC retained; GPS conflicts with RS-232 on Serial1"
    fi
  else
    export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS}${omit_overrides}"
    record_build_reduction \
      "selected optional environmental/ranging drivers omitted; generic I2C and exact-target board peripherals remain unchanged"
  fi
}

# The same GCC size options as the RAK4631 Full Companion. Keep these
# limited to the profiles measured with compressed firmware slots enabled.
apply_nrf52_slot_size_flags() {
  export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -fno-caller-saves -fno-tree-dominator-opts -fno-reorder-blocks -fno-tree-loop-im -fno-tree-pre -fno-tree-slsr -fno-code-hoisting"
}

# Keep the constrained RAK4631 and MeshPocket applications inside 696 KiB.
apply_nrf52_tight_slot_flags() {
  export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -fno-optimize-sibling-calls -fno-tree-ccp -fno-move-loop-invariants -fno-guess-branch-probability"
}

uses_nrf52_installer_format() {
  if [ -n "${MESHCORE_NRF52_EMBED_BOOTLOADER:-}" ]; then
    case "$MESHCORE_NRF52_EMBED_BOOTLOADER" in
      2.4.18|2.4.19|2.4.20|2.4.21|2.4.22|2.4.25|2.4.26) return 0 ;;
      *) return 1 ;;
    esac
  else
    # The earlier Cascade releases still pair with the inline 2.4.13 images.
    case "${firmware_version:-${FIRMWARE_VERSION:-}}" in
      v1.18.*|v1.19.0.1-*) return 1 ;;
      *) return 0 ;;
    esac
  fi
}

apply_nrf52_ota_repeater_check() {
  # Apply the same permanent-image limit to fresh artifacts and resumed
  # builds. Older inline bootloader images have no detachable installer.
  if is_nrf52_sensor_ota_pair_target "$1" && is_repeater_role_target "$1" \
      && is_lora_ota_build "$1" \
      && { [ -z "${MESHCORE_NRF52_EMBED_BOOTLOADER:-}" ] || uses_nrf52_installer_format; }; then
    NRF52_UF2_CHECK_ARGS+=(--ota-repeater "$1")
  fi
}

use_rak_raw_bme680() {
  append_platformio_build_unflags "-DENV_INCLUDE_BME680_BSEC=1"
  export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -UENV_INCLUDE_BME680_BSEC -DMESH_RAK_COMPACT_SENSORS=1"
  record_build_reduction \
    "BME680 reports raw gas resistance instead of Bosch BSEC air-quality score and accuracy. Temperature, humidity, pressure and altitude retained."
}

apply_rak_full_size_profile() {
  local shared="--param=max-crossjump-edges=1000 -fno-inline-functions -DMESH_CLI_SHARE_REPLY_COPIES=1 -DMESH_CLI_SHARE_MEMORY_OPERATIONS=1"
  case "${1,,}:${NRF52_OTA_SENSOR_PROFILE:-}" in
    rak_4631_repeater_lora_ota_no_external_sensors:full|rak_4631_repeater_unified_lora_ota:full|rak_4631_repeater_ethernet:full)
      # The full receiver carries the encoder and storage drivers.
      # Share the software verifier already required by the OTA path.
      if [ -z "${MESHCORE_NRF52_EMBED_BOOTLOADER:-}" ] || uses_nrf52_installer_format; then
        export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -DMESH_SOFTWARE_SIGNATURE_VERIFY=1 -DSFE_UBLOX_REDUCED_PROG_MEM=1 -DSFE_UBLOX_DISABLE_AUTO_NMEA=1"
        record_build_reduction "Software Ed25519 verification to fit S140 recovery. Other CC310 operations retained"
      fi
      ;;
    rak_4631_repeater_lora_ota_no_external_sensors:reduced|rak_4631_repeater_unified_lora_ota:reduced|\
    rak_4631_room_server_lora_ota_no_external_sensors:full|rak_4631_room_server_ethernet_lora_ota_no_external_sensors:full)
      if [ -z "${MESHCORE_NRF52_EMBED_BOOTLOADER:-}" ] || uses_nrf52_installer_format; then
        # The WisBlock drivers use only NAV-PVT and CFG messages.
        export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -DSFE_UBLOX_REDUCED_PROG_MEM=1 -DSFE_UBLOX_DISABLE_AUTO_NMEA=1 -DMESH_COMPACT_GPS_MATH=1"
      fi
      ;;
  esac
  # Share the Mini's table-driven /com_prefs codec across the tight RAK
  # application and installer pairs. Keep all fields and migration markers.
  case "${1,,}:${NRF52_OTA_SENSOR_PROFILE:-}" in
    rak_4631_repeater_lora_ota_no_external_sensors:full|rak_4631_repeater_lora_ota_no_external_sensors:reduced|\
    rak_4631_repeater_unified_lora_ota:full|rak_4631_repeater_unified_lora_ota:reduced|\
    rak_4631_room_server_lora_ota_no_external_sensors:full|rak_4631_room_server_ethernet_lora_ota_no_external_sensors:full|\
    rak_4631_repeater_gps_power:full|rak_4631_repeater_ethernet:full)
      if [ -z "${MESHCORE_NRF52_EMBED_BOOTLOADER:-}" ] || uses_nrf52_installer_format; then
        export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -DMESH_STM32_COMPACT_PREFS_CORE=1"
        apply_nrf52_tight_slot_flags
      fi
      ;;
  esac
  if [[ ( "${1,,}" == rak_3401_repeater_lora_ota_no_external_sensors \
          || "${1,,}" == rak_3401_repeater_bridge_nrf52 || "${1,,}" == rak_3401_repeater_bridge_rs232_serial1 \
          || "${1,,}" == rak_4631_repeater_bridge_nrf52 ) && "${NRF52_OTA_SENSOR_PROFILE:-}" == full ]] \
      && uses_nrf52_installer_format; then
    # Preserve the S140 recovery reserve with the full sensor set.
    export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -DED25519_COMPACT_SCALAR=1 -DMESH_COMPACT_GPS_MATH=1 -DRADIOLIB_EXCLUDE_DIRECT_RECEIVE=1"
    # Share the settings codec and OTA text dictionary to fit defrag
    # alongside BSEC and the full CLI.
    export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} ${shared} -DMESH_CLI_SHARE_ERROR_PREFIXES=1 -DED25519_COMPACT_FIELD=1 -DMESH_NRF52_COMPACT_ASSERT=1 -Wl,--undefined=abort -DMESH_STM32_COMPACT_PREFS_CORE=1 -DMESH_RAK_REPEATER_OTA_CLI_PACKING=1"
    if [[ "${1,,}" == *_repeater_bridge_nrf52 ]]; then
      export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -DMESH_OTA_LOCAL_TARGET_NAME_ONLY=1 -DMESH_CLI_COMPACT_REPLIES=1 -DSFE_UBLOX_REDUCED_PROG_MEM=1 -DSFE_UBLOX_DISABLE_AUTO_NMEA=1"
      record_build_reduction "ota target-name catalog omitted; local target name and numeric OTA matching retained"
      record_build_reduction "CLI replies use concise wording; commands and settings retained"
    fi
    apply_nrf52_tight_slot_flags
    apply_nrf52_slot_size_flags
    return 0
  fi
  if [[ ( "${1,,}" == rak_4631_repeater_unified_lora_ota || "${1,,}" == rak_4631_repeater_lora_ota_no_external_sensors ) \
        && "${NRF52_OTA_SENSOR_PROFILE:-}" == reduced ]] \
      && { [ -z "${MESHCORE_NRF52_EMBED_BOOTLOADER:-}" ] || uses_nrf52_installer_format; }; then
    # Keep the ordinary Reduced image portable with the OTA spill code.
    # The matching installer must use the same application flags. Keep
    # the longer replies and the Reduced sensor and radio settings.
    export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -DMESH_STM32_COMPACT_RX_DELAY=1 -DMESH_COMPACT_RX_EXP=1"
    export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} ${shared} -DMESH_CLI_SHARE_ERROR_PREFIXES=1 -DMESH_RAK_REPEATER_OTA_CLI_PACKING=1"
    apply_nrf52_slot_size_flags
    if [ -z "${MESHCORE_NRF52_EMBED_BOOTLOADER:-}" ]; then
      NRF52_UF2_CHECK_ARGS=(--portable)
    fi
    return 0
  fi
  [ "${NRF52_OTA_SENSOR_PROFILE:-}" = full ] || return 0
  # These Full images are at or within one page of the protected limit.
  # Keep the complete newlib diagnostic without its second printf engine.
  case "${1,,}" in
    rak_3401_repeater_unified_lora_ota|rak_4631_repeater_unified_lora_ota|\
    rak_4631_repeater_gps_power|rak_4631_repeater_ethernet|rak_4631_repeater_lora_ota_no_external_sensors)
      # Standalone applications have the same portable limit even when
      # their version string predates the detachable installer.
      if [ -z "${MESHCORE_NRF52_EMBED_BOOTLOADER:-}" ] || uses_nrf52_installer_format; then
        # Pull abort in before LTO can discard the weak signal stubs.
        export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -DMESH_NRF52_COMPACT_ASSERT=1 -Wl,--undefined=abort"
      fi
      ;;
  esac
  case "${1,,}" in
    rak_3401_repeater_rak13302_w25q16_lora_ota|rak_4631_repeater_w25q16_lora_ota|\
    rak_4631_repeater_rak15001_slot_c_lora_ota)
      # These external-storage profiles use the expanded 0xE0000 limit.
      # Keep BSEC and the full CLI, including in the combined installer.
      uses_nrf52_installer_format || return 0
      export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} ${shared} -DED25519_COMPACT_FIELD=1 -DMESH_CLI_SHARE_ERROR_PREFIXES=1 -DMESH_OTA_LOCAL_TARGET_NAME_ONLY=1"
      apply_nrf52_slot_size_flags
      record_build_reduction \
        "ota target-name catalog omitted; local target name and numeric OTA matching retained"
      return 0
      ;;
    rak_3401_repeater_unified_lora_ota|rak_4631_repeater_gps_power|\
    rak_4631_repeater_ethernet|rak_4631_room_server_lora_ota_no_external_sensors|\
    rak_4631_room_server_ethernet_lora_ota_no_external_sensors)
      # Use the same size flags for both halves of each installer pair.
      case "${MESHCORE_NRF52_EMBED_BOOTLOADER:-}" in
        ""|2.4.14|2.4.15|2.4.16|2.4.18|2.4.19|2.4.20|2.4.21|2.4.22|2.4.25|2.4.26) ;;
        *) return 0 ;;
      esac
      if [[ "${1,,}" == rak_4631_repeater_ethernet && -z "${MESHCORE_NRF52_EMBED_BOOTLOADER:-}" ]] \
          && ! uses_nrf52_installer_format; then
        return 0
      fi
      export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} ${shared} -DED25519_COMPACT_FIELD=1"
      # The shared installer checks take about 6 KiB. Use the Reduced
      # profile's OTA name policy to retain all sensors in protected flash.
      if uses_nrf52_installer_format; then
        export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -DMESH_OTA_LOCAL_TARGET_NAME_ONLY=1"
        record_build_reduction \
          "ota target-name catalog omitted; local target name and numeric OTA matching retained"
        if [[ "${1,,}" == rak_3401_repeater_unified_lora_ota ]]; then
          # This target already omitted the catalog. Keep both variants
          # below the protected limit with the standard BME680 driver.
          use_rak_raw_bme680
        elif [[ "${1,,}" == rak_4631_repeater_gps_power || "${1,,}" == rak_4631_repeater_ethernet ]]; then
          if [[ "${1,,}" == rak_4631_repeater_gps_power ]]; then
            # Keep GPS rail control and the protected S140 recovery copy.
            use_rak_raw_bme680
          fi
          # SX1262 Morse uses RSSI samples,
          # so its packet receiver does not need raw bit capture.
          export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -DRADIOLIB_EXCLUDE_DIRECT_RECEIVE=1"
          export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -DMESH_COMPACT_GPS_MATH=1 -DMESH_RAK_REPEATER_OTA_CLI_PACKING=1 -DMESH_CLI_COMPACT_REPLIES=1"
          record_build_reduction "CLI replies use concise wording; commands and settings retained"
          apply_nrf52_slot_size_flags
        fi
      fi
      if [[ "${1,,}" == rak_3401_repeater_unified_lora_ota || "${1,,}" == rak_4631_room_server_* ]]; then
        # Keep multi-channel fleet control, full CLI replies and all sensors
        # within the portable OTA slot.
        apply_nrf52_slot_size_flags
      fi
      if [[ "${1,,}" == rak_4631_room_server_* ]]; then
        # Room Server does not use the repeater's CLI prefix transform.
        export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -DED25519_COMPACT_SCALAR=1"
      else
        export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -DMESH_CLI_SHARE_ERROR_PREFIXES=1"
      fi
      ;;
    rak_4631_repeater_lora_ota_no_external_sensors|rak_4631_repeater_unified_lora_ota)
      export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} ${shared} -DMESH_CLI_SHARE_ERROR_PREFIXES=1"
      if [ -z "${MESHCORE_NRF52_EMBED_BOOTLOADER:-}" ]; then
        # Share the compact RX delay math with all four barometers so
        # the Full image keeps the entire S140 recovery area.
        use_rak_raw_bme680
        export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -DMESH_STM32_COMPACT_RX_DELAY=1 -DMESH_COMPACT_RX_EXP=1"
        # Keep Thumb branches in these Full builds to leave space for
        # the SD06 markers and EndF below the S140 recovery copy.
        export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -fno-if-conversion"
        # Allow compact switch tables with the larger raw-NOR rollback path.
        export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -fjump-tables -ftree-switch-conversion -DED25519_COMPACT_FIELD=1 -DMESH_RAK_REPEATER_OTA_CLI_PACKING=1"
        # Reuse bounded GPS math to keep the full sensor image inside OTAFIX.
        export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -DMESH_COMPACT_GPS_MATH=1"
        # As on the GPS model, SX1262 Morse samples RSSI. Packet RX and
        # direct-route messages do not use RadioLib's raw bit capture.
        export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -DRADIOLIB_EXCLUDE_DIRECT_RECEIVE=1"
        apply_nrf52_slot_size_flags
      fi
      export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -DMESH_OTA_LOCAL_TARGET_NAME_ONLY=1 -DMESH_CLI_COMPACT_REPLIES=1"
      record_build_reduction \
        "ota target-name catalog omitted; local target name and numeric OTA matching retained"
      record_build_reduction \
        "CLI replies use concise wording; commands and settings retained"
      ;;
    *) return 0 ;;
  esac
  # Check the actual padded image including EndF on both build and resume.
  if [ -z "${MESHCORE_NRF52_EMBED_BOOTLOADER:-}" ]; then
    NRF52_UF2_CHECK_ARGS=(--portable)
  fi
}

# Generated RAK4631 room-server and sensor OTA identities compile an ordinary
# role environment, so their storage recipe cannot live only in a PlatformIO
# stanza.  Apply the same bounded RAK15002 STORE contract as the explicit
# repeater receiver, after reduced-sensor flags have been resolved.  The
# Companion remains source-only; receiver roles retain the adaptive
# internal/NOR path as well as optional SD.
apply_rak4631_rak15002_sd_store_profile() {
  local env_name=$1
  local auto_store_flags="-DOTA_RAK_AUTO_STORE=1 -DOTA_QSPI_STORE=1 -DOTA_FLASH_STORE=1 -DOTA_QSPI_SHARED_WISBLOCK_SPI=1 -DOTA_QSPI_SCK_ARDUINO_PIN=3 -DOTA_QSPI_CS_ARDUINO_PIN=31 -DOTA_QSPI_IO0_ARDUINO_PIN=30 -DOTA_QSPI_IO1_ARDUINO_PIN=29 -DOTA_QSPI_IO2_NOT_CONNECTED=1 -DOTA_QSPI_IO3_NOT_CONNECTED=1 -DOTA_QSPI_SCK_FREQUENCY=NRF_QSPI_FREQ_32MDIV4 -DOTA_QSPI_EXPECTED_SIZE=2097152UL"
  local sd_flags="-DOTA_RAK15002_SD_STORE=1 -DOTA_SD_STORE=1 -DOTA_SD_CS_PIN=26 -DOTA_SD_SCK_MHZ=4 -DOTA_SD_CACHE_MAX=16 -DOTA_MAX_SERVE=24"

  [ "${PIO_ENV_PLATFORM_BY_NAME[$env_name]:-}" = "NRF52_PLATFORM" ] || return 0
  is_rak4631_rak15002_sd_store_target "$env_name" || return 0

  if is_rak4631_rak15002_sd_store_receiver_target "$env_name"; then
    # A receiver may select its existing internal flash or qualified NOR
    # backend when no card is present. The runtime owns the shared slot and
    # never treats RAK15002 as a generic SD-primary bootloader store.
    export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} ${auto_store_flags}"
  fi
  export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} ${sd_flags}"
  if [ "${env_name,,}" = rak_4631_room_server_lora_ota_no_external_sensors ]; then
    # The normal Room ID gains opt-in Ethernet. The deployed Ethernet ID
    # retains its existing power policy and remains separately updatable.
    export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -DETHERNET_ENABLED=1 -DRAK4631_ROOM_OPTIONAL_ETHERNET=1"
  fi
}

append_platformio_build_unflags() {
  local flags=$1
  local flag
  local entry

  for flag in $flags; do
    case "$flag" in
      -D*) entry="-D ${flag#-D}" ;;
      *) entry="$flag" ;;
    esac
    if [ -n "${PLATFORMIO_BUILD_UNFLAGS:-}" ]; then
      PLATFORMIO_BUILD_UNFLAGS+=$'\n'
    fi
    PLATFORMIO_BUILD_UNFLAGS+="$entry"
  done
  export PLATFORMIO_BUILD_UNFLAGS
}

pio_env_option_contains() {
  local env_name=$1
  local option_name=$2
  local needle=$3

  python3 -c '
import json
import sys

env_name, option_name, needle = sys.argv[1:]
for section, options in json.load(sys.stdin):
    if section != f"env:{env_name}":
        continue
    for key, value in options:
        if key != option_name:
            continue
        values = value if isinstance(value, list) else str(value).split()
        if any(needle in str(item) for item in values):
            sys.exit(0)
    break
sys.exit(1)
' "$env_name" "$option_name" "$needle" <<<"$PIO_CONFIG_JSON"
}

pio_env_has_effective_define() {
  local env_name=$1
  local define_name=$2
  python3 -c '
import json, re, sys
rows = {name: dict(options) for name, options in json.load(sys.stdin)}
options = rows.get("env:" + sys.argv[1], {})
flags = options.get("build_flags", [])
if not isinstance(flags, list): flags = str(flags).splitlines()
definitions = {}
for flag in flags:
    match = re.fullmatch(r"-([DU])\s*(\w+)(?:=(.*))?", str(flag).strip())
    if not match: continue
    kind, name, value = match.groups()
    if kind == "U": definitions.pop(name, None)
    else: definitions[name] = "1" if value is None else value
sys.exit(0 if sys.argv[2] in definitions else 1)
' "$env_name" "$define_name" <<<"$PIO_CONFIG_JSON"
}

append_platformio_build_src_filter() {
  local rule=$1

  if [ -n "${PLATFORMIO_BUILD_SRC_FILTER:-}" ]; then
    PLATFORMIO_BUILD_SRC_FILTER+=$'\n'
  fi
  PLATFORMIO_BUILD_SRC_FILTER+="$rule"
  export PLATFORMIO_BUILD_SRC_FILTER
}

append_platformio_extra_script() {
  local script=$1

  if [ -n "${PLATFORMIO_EXTRA_SCRIPTS:-}" ]; then
    PLATFORMIO_EXTRA_SCRIPTS+=$'\n'
  fi
  PLATFORMIO_EXTRA_SCRIPTS+="$script"
  export PLATFORMIO_EXTRA_SCRIPTS
}

ensure_esp32_wifi_scan_fix() {
  local env_platform=$1
  local pio_env_name=$2
  local hook="pre:scripts/esp32_wifi_scan_fix.py"
  local item
  local -a hooks=()
  [ "$env_platform" = "ESP32_PLATFORM" ] || return 0
  pio_env_option_contains "$pio_env_name" extra_scripts "scripts/esp32_wifi_scan_fix.py" && return 0
  read -r -a hooks <<< "${PLATFORMIO_EXTRA_SCRIPTS//$'\n'/ }"
  for item in "${hooks[@]}"; do
    [ "$item" = "$hook" ] && return 0
  done
  append_platformio_extra_script "$hook"
}

apply_lora_ota_flag_order_fix() {
  local env_name=$1
  local pio_env_name=$2

  if ! is_lora_ota_build "$env_name" \
      && ! is_companion_radio_full_target "$env_name"; then
    unset MESHCORE_FORCE_LORA_OTA
    return 0
  fi

  # A few legacy recipes deliberately finish with -UENABLE_OTA. PlatformIO
  # retains that raw undefine after externally supplied definitions, so an OTA
  # overlay can otherwise advertise its controls while compiling out the
  # protocol implementation. Remove the legacy undefine before flags are
  # parsed for every OTA overlay, not just for one platform or role.
  if pio_env_option_contains "$pio_env_name" build_flags "-UENABLE_OTA"; then
    export MESHCORE_FORCE_LORA_OTA=1
    append_platformio_extra_script "pre:scripts/force_lora_ota.py"
  else
    unset MESHCORE_FORCE_LORA_OTA
  fi
}

apply_nrf52_lora_ota_build_recipe() {
  local env_name=$1
  local pio_env_name=$2

  if [ "${PIO_ENV_PLATFORM_BY_NAME[$env_name]:-}" != "NRF52_PLATFORM" ]; then
    return 0
  fi
  if ! is_lora_ota_build "$env_name" \
      && ! is_nrf52_companion_radio_full_target "$env_name"; then
    return 0
  fi

  # Synthetic OTA aliases and full Companions build an ordinary PlatformIO
  # environment with an OTA overlay. Most nRF52 bases already include this
  # recipe, but a new board may not. Add only the missing pieces so ENABLE_OTA
  # never reaches the linker without its implementation or the EndF
  # trailer/zip post-build step.
  if ! pio_env_option_contains "$pio_env_name" build_src_filter "helpers/ota/*.cpp"; then
    append_platformio_build_src_filter "+<helpers/ota/*.cpp>"
  fi
  if ! pio_env_option_contains "$pio_env_name" extra_scripts "tools/mota/pio_endf.py"; then
    append_platformio_extra_script "post:tools/mota/pio_endf.py"
  fi

  if supports_nrf52_internal_bootloader_update "$env_name"; then
    export MESHCORE_NRF52_INTERNAL_BOOTLOADER_UPDATE=1
  else
    unset MESHCORE_NRF52_INTERNAL_BOOTLOADER_UPDATE
  fi
}

# Exact-board OTAFIX manifests currently emitted for shared internal,
# app-preserving bootloader staging. Keep this list narrower than generic nRF52
# OTA support. External-only storage and ExtraFS companions are excluded.
# Adaptive receivers still require the fixed 64 KiB hybrid-RAM arena and
# the exact-board internal bootloader update contract. The same
# inventory is consumed by the nrf52_base pre-script so direct explicit-env and
# build.sh release builds cannot silently differ.
supports_nrf52_internal_bootloader_update() {
  [ "${PIO_ENV_PLATFORM_BY_NAME[$1]:-}" = "NRF52_PLATFORM" ] || return 1
  local rak15002_receiver=0
  if is_rak4631_rak15002_sd_store_receiver_target "$1"; then
    rak15002_receiver=1
  fi
  if [ "${PIO_ENV_QSPI_OTA_BY_NAME[$1]:-0}" != "0" ]; then
    pio_env_option_contains "$1" build_flags "OTA_RAK_AUTO_STORE" \
      || [ "$rak15002_receiver" = "1" ] || return 1
  fi
  [ "${PIO_ENV_SD_OTA_BY_NAME[$1]:-0}" = "0" ] \
    || [ "$rak15002_receiver" = "1" ] || return 1
  is_lora_ota_build "$1" || return 1
  grep -Fqx -- "$1" tools/mota/nrf52_internal_bootloader_targets.txt
}

apply_lora_ota_override() {
  local env_name=$1

  # The full companion has its own serve-only overlay. Do not run the generic
  # install-capable/disabled switch first: PlatformIO build_unflags would also
  # remove the overlay's later ENABLE_OTA definition.
  if is_companion_radio_full_target "$env_name"; then
    return 0
  fi

  if is_lora_ota_build "$env_name"; then
    if pio_env_option_contains "$env_name" build_flags "OTA_RAK_AUTO_STORE"; then
      append_platformio_build_unflags "-UENABLE_OTA -DDISABLE_LORA_OTA=1"
      export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -UDISABLE_LORA_OTA -DENABLE_OTA=1 -DOTA_FLASH_STORE=1 -DOTA_QSPI_STORE=1 -DOTA_FOLDER_SERIAL"
    elif [ "${PIO_ENV_QSPI_OTA_BY_NAME[$env_name]:-0}" = "1" ]; then
      append_platformio_build_unflags "-UENABLE_OTA -DDISABLE_LORA_OTA=1 -DOTA_FLASH_STORE=1 -DOTA_SD_STORE=1"
      export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -UDISABLE_LORA_OTA -DENABLE_OTA=1 -UOTA_FLASH_STORE -UOTA_SD_STORE -DOTA_QSPI_STORE=1 -DOTA_FOLDER_SERIAL"
    elif [ "${PIO_ENV_SD_OTA_BY_NAME[$env_name]:-0}" = "1" ]; then
      if [[ "$env_name" == Heltec_tower_v2_sdcard_repeater_lora_ota_no_external_sensors \
            || "$env_name" == Heltec_tower_v2_room_server_lora_ota_no_external_sensors \
            || "$env_name" == Heltec_tower_v2_room_server ]] \
          && pio_env_option_contains "$(get_pio_build_env "$env_name")" build_flags "OTA_TOWER_AUTO_STORE=1"; then
        append_platformio_build_unflags "-UENABLE_OTA -DDISABLE_LORA_OTA=1"
        export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -UDISABLE_LORA_OTA -DENABLE_OTA=1 -DOTA_FLASH_STORE=1 -DOTA_SD_STORE=1 -DOTA_TOWER_AUTO_STORE=1 -DOTA_FOLDER_SERIAL"
      else
        append_platformio_build_unflags "-UENABLE_OTA -DDISABLE_LORA_OTA=1 -DOTA_FLASH_STORE=1"
        export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -UDISABLE_LORA_OTA -DENABLE_OTA=1 -UOTA_FLASH_STORE -DOTA_SD_STORE=1 -DOTA_FOLDER_SERIAL"
      fi
    else
      append_platformio_build_unflags "-UENABLE_OTA -DDISABLE_LORA_OTA=1"
      export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -UDISABLE_LORA_OTA -DENABLE_OTA=1 -DOTA_FLASH_STORE=1 -DOTA_FOLDER_SERIAL"
    fi
    if is_companion_build "$env_name"; then
      # Do not link an OTA manager into a Companion while compiling out the
      # terminal controls needed to operate it over LoRa.
      export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -DCOMPANION_FEATURE_TEMP_RADIO=1 -DCOMPANION_FEATURE_OTA_CLI=1"
    fi
  else
    append_platformio_build_unflags "-DENABLE_OTA=1"
    export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -UENABLE_OTA"
  fi
}

apply_logical_ota_tuning_flags() {
  local logical_env_name=$1
  local pio_env_name=$2
  local ota_flags

  if [ "$logical_env_name" = "$pio_env_name" ]; then
    return 0
  fi

  # A sensor OTA alias can reuse a non-OTA repeater for its sensor drivers.
  # Keep the alias's BLE selection. Internal nRF52 OTA reserves 64 KiB
  # across reset, which the ordinary bridge build can use for its buffers.
  if [ "${PIO_ENV_PLATFORM_BY_NAME[$logical_env_name]:-}" = "NRF52_PLATFORM" ] \
      && pio_env_has_effective_define "$pio_env_name" WITH_BLE_BRIDGE \
      && ! pio_env_has_effective_define "$logical_env_name" WITH_BLE_BRIDGE; then
    append_platformio_build_unflags "-DWITH_BLE_BRIDGE=1"
    record_build_reduction "BLE bridge available in the non-OTA PlatformIO target $pio_env_name"
  fi

  ota_flags=$(python3 -c '
import json
import sys

logical_env = sys.argv[1]
data = json.load(sys.stdin)
for section, options in data:
    if section != f"env:{logical_env}":
        continue
    for key, value in options:
        if key != "build_flags":
            continue
        values = value if isinstance(value, list) else [str(value)]
        for item in values:
            flag = str(item).strip()
            if flag.startswith("-D OTA_") or flag.startswith("-DOTA_"):
                print(flag)
    break
' "$logical_env_name" <<<"$PIO_CONFIG_JSON")

  if [ -n "$ota_flags" ]; then
    export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} ${ota_flags}"
  fi
}

apply_companion_radio_full_profile() {
  local env_name=$1
  local pio_env_name=$2

  unset MESHCORE_ESP32_FULL_PARTITION_TABLE
  is_companion_radio_full_target "$env_name" || return 0

  # All Full Companions with a matching OTAFIX external store include
  # the bank installer. Keep the decision local to this target in a batch.
  local whole_banks=1

  # Every full Companion is a LoRa mOTA source, never an update destination.
  # Remove inherited staging/install stores before adding the platform's host
  # folder transport. The RAK4631 Full has an optional RAK15002 archive/cache:
  # retain only that STORE while still removing its internal install store.
  # Full also restores WebConfig when a constrained legacy WiFi sibling
  # disabled it only to fit its smaller application partition.
  if is_rak4631_rak15002_sd_store_target "$env_name" ||
      [[ "$env_name" = Heltec_tower_v2_companion_radio_full ]]; then
    append_platformio_build_unflags "-UENABLE_OTA -DOTA_FLASH_STORE=1 -DDISABLE_LORA_OTA=1 -DWEBCONFIG_DISABLED=1"
    export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -UDISABLE_LORA_OTA -DENABLE_OTA=1 -UOTA_FLASH_STORE -DOTA_SD_STORE=1 -UWEBCONFIG_DISABLED -DOTA_SEEDER_ONLY=1 -DMOTA_TARGET_ID=0 -DCOMPANION_RADIO_FULL=1 -DCOMPANION_FEATURE_TEMP_RADIO=1 -DCOMPANION_FEATURE_OTA_CLI=1 -DENABLE_USB_INTERFACE=1 -DBLE_PIN_CODE=123456 -DMESH_DEBUG=1 -DMESH_PACKET_LOGGING=1"
  else
    append_platformio_build_unflags "-UENABLE_OTA -DOTA_FLASH_STORE=1 -DOTA_SD_STORE=1 -DDISABLE_LORA_OTA=1 -DWEBCONFIG_DISABLED=1"
    export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -UDISABLE_LORA_OTA -DENABLE_OTA=1 -UOTA_FLASH_STORE -UOTA_SD_STORE -UWEBCONFIG_DISABLED -DOTA_SEEDER_ONLY=1 -DMOTA_TARGET_ID=0 -DCOMPANION_RADIO_FULL=1 -DCOMPANION_FEATURE_TEMP_RADIO=1 -DCOMPANION_FEATURE_OTA_CLI=1 -DENABLE_USB_INTERFACE=1 -DBLE_PIN_CODE=123456 -DMESH_DEBUG=1 -DMESH_PACKET_LOGGING=1"
  fi

  case "$env_name" in
    t1000e_companion_radio_full|MeshTracker_X1_companion_radio_full)
      ;;
    Heltec_tower_v2_companion_radio_full)
      export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -DHELTEC_TOWER_V2_SDCARD=1 -DMOTA_MANUAL_COMPANION_SLOTS=1 -DOTA_BOUNDED_SOURCE_PROOFS=1 -DOTA_SD_CACHE_MAX=16 -DOTA_MAX_SERVE=24" ;;
    RAK_3401_companion_radio_full|RAK_4631_companion_radio_full)
      export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -DMOTA_MANUAL_COMPANION_SLOTS=1"
      if [[ "$env_name" = RAK_3401_companion_radio_full || "${MESHCORE_SLOT_NOR:-0}" = 1 ]]; then
        # AIN1 is the flash chip select. Never sample or drive it as a button.
        append_platformio_build_unflags "-DPIN_USER_BTN_ANA=31"
        export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -UPIN_USER_BTN_ANA -DONE_KEY_DM_COMPACT_HELD=1 -DMC_RADIO_RETUNE_PROGRAM_ONLY=1 -DOTA_BOUNDED_SOURCE_PROOFS=1 -DMESH_NRF52_FIXED_BLE_INTERVAL=1 -DRADIOLIB_EXCLUDE_DIRECT_RECEIVE=1 -fjump-tables -ftree-switch-conversion"
        apply_nrf52_slot_size_flags
        apply_nrf52_tight_slot_flags
        record_build_reduction "WisBlock NOR uses AIN1 for chip select, analog button disabled"
        export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -DMOTA_MANUAL_NOR=1 -DMOTA_MANUAL_WISBLOCK=1 -DOTA_QSPI_SHARED_WISBLOCK_SPI=1 -DOTA_QSPI_SCK_ARDUINO_PIN=3 -DOTA_QSPI_CS_ARDUINO_PIN=31 -DOTA_QSPI_IO0_ARDUINO_PIN=30 -DOTA_QSPI_IO1_ARDUINO_PIN=29 -DOTA_QSPI_IO2_NOT_CONNECTED=1 -DOTA_QSPI_IO3_NOT_CONNECTED=1 -DOTA_QSPI_SCK_FREQUENCY=NRF_QSPI_FREQ_32MDIV4 -DOTA_QSPI_EXPECTED_SIZE=2097152UL"
        if [[ "$env_name" = RAK_3401_companion_radio_full ]]; then
          # Use the existing raw BME680 driver to keep the journal page free.
          use_rak_raw_bme680
          export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -DOTA_QSPI_RAK3401_RADIO_BUS_HANDOFF=1"
        fi
      fi ;;
    LilyGo_T-Echo-Lite_companion_radio_full|LilyGo_T-Echo-Lite_non_shell_companion_radio_full|ThinkNode_M6_companion_radio_full|SenseCap_Solar_companion_radio_full|PCA10056_companion_radio_full)
      export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -DMOTA_MANUAL_COMPANION_SLOTS=1 -DMOTA_MANUAL_NOR=1 -DOTA_BOUNDED_SOURCE_PROOFS=1" ;;
    *)
      if ! is_nrf52_companion_radio_full_target "$env_name" ||
          ! pio_env_has_effective_define "$pio_env_name" QSPIFLASH; then
        whole_banks=0
      fi ;;
  esac
  if [[ "$whole_banks" = 1 ]]; then
    export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -DMESHCORE_WHOLE_BANKS=1"
  fi
  if [ "$env_name" = t1000e_companion_radio_full ]; then
    export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -DMOTA_MANUAL_COMPANION_SLOTS=1"
  fi

  if is_nrf52_companion_radio_full_target "$env_name"; then
    # CDC 0 starts as an ASCII CLI and automatically hands an incoming framed
    # command to Binary Companion. `motatool serve --serial` switches it into
    # an exclusive host-folder mode with its existing `ota folder on` preamble.
    # CDC 1 is a write-only plaintext packet/debug logging stream; BLE remains
    # an independent Companion link. ESP32 intentionally does not use this
    # dual-CDC capability. The T1000-E has one stable CDC endpoint only: its
    # logging preference claims that primary port as an ASCII terminal plus
    # logs, and therefore never creates CDC 1 or mixes logs with framed USB.
    append_platformio_build_unflags "-UOTA_FOLDER_SERIAL"
    # The nRF52 core's production-safe Bluefruit bootstrap must retain its
    # early SoftDevice diagnostics.  Without CFG_DEBUG, a few nRF52840 USB
    # layouts can finish the radio setup but leave the BLE stack unavailable.
    # Apply the proven bootstrap to every nRF52 Full Companion rather than
    # making a board-specific Bluetooth reliability promise.
    export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -DOTA_FOLDER_SERIAL=1 -DCOMPANION_FEATURE_USB_MOTA_SOURCE=1 -DCOMPANION_FEATURE_BLE_MOTA_SOURCE=1 -DMESH_DEBUG=1 -DMESH_PACKET_LOGGING=1 -DCFG_DEBUG=1 -DRECOVERABLE_EXTERNAL_RADIO=1"
    # Lossless name compression retains every seeder target and its wire ID
    # while recovering flash headroom; reuse the existing bounded OTA decoder.
    export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -DOTA_TARGET_NAME_FRONT_CODED=1"
    if [[ "${env_name,,}" == rak_4631_companion_radio_full ]]; then
      # Keep the complete Full transport set within the RAK4631 app slot
      # after the merged CLI additions by sharing identical reply fragments.
      export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -DMESH_CLI_SHARE_REPLY_COPIES=1 -UMESH_DEBUG"
      # Keep all 256 frames and 350 contacts within the internal heap budget.
      export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -DMC_RADIO_RETUNE_PROGRAM_ONLY=1 -DONE_KEY_DM_COMPACT_HELD=1 -DOTA_BOUNDED_SOURCE_PROOFS=1"
      record_build_reduction "RAK4631: verbose mesh debug output omitted, runtime USB packet logging retained"
    elif [[ "${env_name,,}" == rak_3401_companion_radio_full ]]; then
      # Share the RAK4631 Full's compact CLI, Reader and crypto paths. Keep
      # the local display name and numeric matching for every peer target.
      append_platformio_build_unflags "-DMESH_DEBUG=1 -DMESH_DEBUG"
      export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -UMESH_DEBUG -DMESH_CLI_SHARE_REPLY_COPIES=1 -DMESH_CLI_SHARE_MEMORY_OPERATIONS=1 -DMESH_CLI_SHARE_ERROR_PREFIXES=1 -DMESH_OTA_LOCAL_TARGET_NAME_ONLY=1 -DMESH_NRF52_COMPANION_CLI_PACKING=1 -DCOMPANION_READER_COMPACT_STREAM=1 -DMESH_CLI_COMPACT_REPLIES_DEFAULT=1 -DED25519_COMPACT_FIELD=1 --param=max-crossjump-edges=1000 -fno-inline-functions"
      record_build_reduction "ota target-name catalog omitted; local target name and numeric OTA matching retained"
      record_build_reduction "RAK3401: verbose mesh debug output omitted; runtime USB packet logging retained"
    elif [[ "${env_name,,}" == heltec_t096_companion_radio_full_fem* ||
            "${env_name,,}" == heltec_t114_companion_radio_full ||
            "${env_name,,}" == gat562_30s_mesh_kit_companion_radio_full ||
            "${env_name,,}" == wiotrackerl1_companion_radio_full ||
            "${env_name,,}" == r1neo_companion_radio_full ||
            "${env_name,,}" == mesh_pocket_companion_radio_full ||
            "${env_name,,}" == heltec_t1_companion_radio_full ||
            "${env_name,,}" == rak_wismesh_tag_companion_radio_full ]]; then
      # Share CLI code and retain every OTA target name within the existing app slot.
      export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -DMESH_CLI_SHARE_REPLY_COPIES=1 -DMESH_CLI_SHARE_MEMORY_OPERATIONS=1 -DOTA_TARGET_NAME_FINGERPRINTS=1 --param=max-crossjump-edges=1000 -fno-inline-functions"
      if [[ "${env_name,,}" == mesh_pocket_companion_radio_full ||
            "${env_name,,}" == wiotrackerl1_companion_radio_full ||
            "${env_name,,}" == rak_wismesh_tag_companion_radio_full ||
            "${env_name,,}" == r1neo_companion_radio_full ||
            "${env_name,,}" == heltec_t1_companion_radio_full ||
            "${env_name,,}" == heltec_t114_companion_radio_full ||
            "${env_name,,}" == heltec_t096_companion_radio_full_fem* ]]; then
        # Retain the board UI, Reader and both transports in the 696 KiB slot.
        export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -DED25519_COMPACT_FIELD=1"
      fi
    fi
    # Store the existing Companion reply text compressed, leaving the OTA
    # application windows, UI, packet logging and decoder intact.
    case "$env_name" in
      Heltec_t1_companion_radio_full|Heltec_t096_companion_radio_full_femon|Heltec_t096_companion_radio_full_femoff|\
      Heltec_t114_companion_radio_full|Mesh_pocket_companion_radio_full|WioTrackerL1_companion_radio_full)
        export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -DMESH_NRF52_COMPANION_CLI_PACKING=1"
        ;;
    esac
    if ! has_nrf52_dedicated_usb_logging "$env_name"; then
      # The T1000-E's primary CDC transport is the only USB interface. Its
      # `usb.logging on` selects an input-capable ASCII logging terminal on
      # CDC 0. `usb.logging off` restores automatic framed-Companion detection.
      # Do not instantiate or re-enumerate a second CDC interface on this
      # board: its native USB/SoftDevice handoff is sensitive to that change.
      # UART-backed nRF52 targets such as WM1110 likewise have only their
      # CH340 primary stream; never invent a second USB logging endpoint.
      :
    else
      export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -DCOMPANION_FEATURE_DEDICATED_USB_LOGGING=1 -DCFG_TUD_CDC=2 -DMESH_DUAL_CDC_LOGGING=1"
    fi

    # Every nRF52 Full Companion lends the upper half of its offline queue
    # to the cold mOTA context. Keep 256 slots for everyday use and reserve
    # runtime space for Bluetooth, displays, tasks and filesystem buffers.
    append_platformio_build_unflags "-DOFFLINE_QUEUE_SIZE=512 -DOFFLINE_QUEUE_SIZE=240 -DOFFLINE_QUEUE_SIZE=128 -DOFFLINE_QUEUE_SIZE=16"
    export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -DOFFLINE_QUEUE_SIZE=256 -DOTA_SHARED_COMPANION_QUEUE=1"
    case "$env_name" in
      Heltec_t096_companion_radio_full_*)
        # Preserve the 72 KiB heap and all 15 messages with T1 compact storage.
        # Keep profile programming in RAM and place the switch controller in flash.
        export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -DONE_KEY_DM_COMPACT_HELD=1 -DMC_RADIO_RETUNE_PROGRAM_ONLY=1 -Wl,--defsym=__mesh_nrf52_min_heap_size=73728"
        ;;
      Heltec_t1_companion_radio_full)
        # Like the T096, keep profile programming in RAM and the switch
        # controller in flash. Preserve all held messages and the 72 KiB
        # runtime reserve with the compact 160x80 canvas.
        append_platformio_build_unflags "-DST7735_BUFFER_COLOR_DEPTH=16"
        export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -DONE_KEY_DM_COMPACT_HELD=1 -DST7735_BUFFER_COLOR_DEPTH=8 -DMC_RADIO_RETUNE_PROGRAM_ONLY=1"
        record_build_reduction "display.framebuffer uses 256-color RGB332 storage; 160x80 geometry and all screen controls retained"
        ;;
    esac
    # Use the existing mounted CustomLFS volume. Raw QSPI staging would
    # conflict with Companion data. Check geometry and loader at runtime.
    if [[ "$env_name" != MeshTracker_X1_companion_radio_full && "$env_name" != t1000e_companion_radio_full ]] &&
        pio_env_has_effective_define "$pio_env_name" QSPIFLASH; then
      export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -DMOTA_MANUAL_COMPANION_SLOTS=1 -DMOTA_X1_LFS_SLOTS=1 -DMOTA_CUSTOM_LFS_SLOTS=1"
    fi
    case "$env_name" in
      GAT562_30S_Mesh_Kit_companion_radio_full|RAK_WisMesh_Tag_companion_radio_full|Heltec_t1_companion_radio_full|\
      Heltec_t096_companion_radio_full_femon|Heltec_t096_companion_radio_full_femoff)
        # Leave room for the power status and DFU code in the 696 KiB slot.
        apply_nrf52_slot_size_flags
        ;;
    esac
    if [ "$env_name" = "Mesh_pocket_companion_radio_full" ]; then
      # Fit the complete Reader, displays and transports in the 696 KiB slot.
      export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -DMESH_CLI_COMPACT_REPLIES=1 -DMESH_CLI_SHARE_ERROR_PREFIXES=1 -DMESH_COMPACT_DEBUG_FORMATS=1"
      # Allow GCC to compact switches. Like RAK4631, this SX1262 samples
      # RSSI for Morse and does not use the raw bit capture interface.
      export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -fjump-tables -ftree-switch-conversion -DRADIOLIB_EXCLUDE_DIRECT_RECEIVE=1"
      apply_nrf52_tight_slot_flags
      record_build_reduction "CLI replies use concise wording; commands and settings retained"
    fi
    if [[ "$env_name" = WioTrackerL1_companion_radio_full ||
          ( "$whole_banks" = 1 && "$env_name" = WioTrackerL1Eink_companion_radio_full ) ]]; then
      # Keep the three display modes and QSPI slots. Paired mode needs an
      # extra free page below the smaller of the two settings layouts.
      if [[ "$whole_banks" = 1 ]]; then
        append_platformio_build_unflags "-DMESH_DEBUG=1 -DMESH_DEBUG"
        export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -UMESH_DEBUG -fjump-tables -ftree-switch-conversion -DRADIOLIB_EXCLUDE_DIRECT_RECEIVE=1"
        record_build_reduction "Wio Tracker L1 paired mode omits verbose mesh debug output and retains USB packet logging"
      fi
      export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -DCOMPANION_READER_COMPACT_STREAM=1"
      apply_nrf52_slot_size_flags
    fi
    if [ "$env_name" = "MeshTracker_X1_companion_radio_full" ]; then
      # Preserve both transports, contacts, channels and saved-slot support
      # while fitting the smaller application window enforced by OTAFIX.
      append_platformio_build_unflags "-DMESH_DEBUG=1 -DMESH_DEBUG"
      export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -UMESH_DEBUG -DMOTA_MANUAL_COMPANION_SLOTS=1 -DMOTA_X1_LFS_SLOTS=1 -DMESH_CLI_SHARE_REPLY_COPIES=1 -DMESH_CLI_SHARE_MEMORY_OPERATIONS=1 -DMESH_CLI_SHARE_ERROR_PREFIXES=1 -DMESH_NRF52_COMPANION_CLI_PACKING=1 -DCOMPANION_READER_COMPACT_STREAM=1 -DED25519_COMPACT_FIELD=1 --param=max-crossjump-edges=1000 -fno-inline-functions"
      record_build_reduction "X1: verbose mesh debug output omitted; runtime USB packet logging retained"
      # Use the smaller index while retaining every OTA target name.
      export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -DOTA_TARGET_NAME_FINGERPRINTS=1"
    fi
    record_build_reduction \
      "nRF52 Full: 256 offline frames normally; 128 while mOTA borrows queue storage"

    if ! pio_env_option_contains "$pio_env_name" build_src_filter "helpers/ota/*.cpp"; then
      append_platformio_build_src_filter "+<helpers/ota/*.cpp>"
    fi
    if ! pio_env_option_contains "$pio_env_name" build_src_filter "helpers/nrf52/*.cpp" \
        && ! pio_env_option_contains "$pio_env_name" build_src_filter "helpers/nrf52/SerialBLEInterface.cpp"; then
      append_platformio_build_src_filter "+<helpers/nrf52/SerialBLEInterface.cpp>"
    fi
    return 0
  fi

  # ESP32 keeps both source transports. TCP remains the normal unattended
  # path; a host may explicitly hold the native USB port in Companion terminal
  # mode when WiFi is unavailable and serve the same folder protocol there.
  # The canonical Full Companion target is already built with an expanded
  # partition table even when it is selected from the ordinary Companion
  # release matrix (ESP32_FULL_BUILD remains 0 in that path). Mark that
  # layout explicitly so Full-only runtime policies, including the bounded
  # first-boot WebConfig window, cannot silently compile with legacy defaults.
  export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -DWIFI_OTA_SEEDER=1 -DCOMPANION_FEATURE_USB_MOTA_SOURCE=1 -DCOMPANION_FEATURE_NETWORK_TERMINAL=1 -DCOMPANION_FEATURE_MEMORY_DIAGNOSTICS=1 -DMESHCORE_EXPANDED_PARTITION_PROFILE=1"
  append_platformio_build_unflags "-DDISABLE_WIFI_OTA=1 -fexceptions"
  export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -UDISABLE_WIFI_OTA -DLIGHTWEIGHT_WIFI_OTA=1 -fno-exceptions"

  # Both Indicator radio layouts share the same original NVS/SPIFFS data
  # placement. The LoRa WiFi base names that map directly; the ESP-NOW USB
  # base does not, so pass the physical-board requirement to the partition
  # hook from the canonical target identity rather than guessing from flash
  # size or the generic esp32-s3-devkitc manifest.
  case "${env_name,,}" in
    sensecapindicator-espnow_companion_radio_full|\
    sensecapindicator-lora_companion_radio_full)
      export MESHCORE_ESP32_FULL_PARTITION_TABLE="variants/sensecap_indicator-espnow/dual_ota_2560k_preserve_spiffs.csv"
      # Both physical Indicator radio layouts gain ordinary WiFi in their Full
      # overlay. Keep font recovery tied to that effective capability rather
      # than to whichever historical USB/WiFi environment supplies the recipe.
      export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -DINDICATOR_WIFI_FONT_RECOVERY=1"
      ;;
    sensecapindicator-lora-n16r2_companion_radio_full)
      export MESHCORE_ESP32_FULL_PARTITION_TABLE="variants/sensecap_indicator-espnow/dual_ota_6400k_preserve_spiffs.csv"
      # Both physical Indicator radio layouts gain ordinary WiFi in their Full
      # overlay. Keep font recovery tied to that effective capability rather
      # than to whichever historical USB/WiFi environment supplies the recipe.
      export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -DINDICATOR_WIFI_FONT_RECOVERY=1"
      ;;
  esac

  # Both Indicator Full layouts select exactly one secondary Companion
  # transport per boot. On the ESP-NOW layout, BLE mode leaves the primary
  # ESP-NOW WiFi radio running while omitting only infrastructure WiFi; WiFi
  # mode can release Bluetooth memory without disturbing ESP-NOW.
  case "${env_name,,}" in
    sensecapindicator-espnow_companion_radio_full|\
    sensecapindicator-lora_companion_radio_full|\
    sensecapindicator-lora-n16r2_companion_radio_full)
      export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -DCOMPANION_EXCLUSIVE_WIFI_BLE=1 -DUI_WIFI_SETUP_HOME_PAGE=1 -DWEBCONFIG_AP_PREFIX='\"MC-Set\"'"
      if [ "${env_name,,}" = "sensecapindicator-espnow_companion_radio_full" ]; then
        export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -DINDICATOR_TRANSPORT_RENDER_PROFILE=1"
        # Construct the complete mesh in real PSRAM after board startup;
        # preserve all 350 contacts, 512 queue frames and 15 held DMs.
        export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -DCOMPANION_MESH_PSRAM_STORAGE=1"
      fi
      ;;
  esac

  # Allocate the ESP-NOW native canvas while internal RAM is least fragmented.
  # Preferences may shrink it to 320x320 before BLE starts. LoRa layouts use
  # the fixed 320px profile below to leave room for alerts and held messages.
  case "${env_name,,}" in
    sensecapindicator-espnow_companion_radio_full)
      export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -UUI_ZOOM -DUI_ZOOM=1.0f -UUI_COORD_SCALE -DUI_COORD_SCALE=3"
      ;;
  esac

  # ESP-NOW is the primary mesh radio on these two layouts, so conventional
  # Companion WiFi must share its protocol mask and fixed channel instead of
  # resetting the driver to B/G/N on an arbitrary access-point channel. The
  # runtime policy keeps B/G/N enabled for phones and normal routers while LR
  # remains available for the mesh packets.
  case "${env_name,,}" in
    generic_espnow_companion_radio_full|\
    sensecapindicator-espnow_companion_radio_full)
      export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -DMESH_ESPNOW_RADIO=1 -DMESH_ESPNOW_CHANNEL=1"
      ;;
  esac

  # Qualified BLE-based Full recipes did not previously need WiFi credentials.
  # Supply the same first-boot setup placeholders used by ordinary WiFi
  # Companion recipes; saved credentials and WebConfig replace them at runtime.
  if ! pio_env_option_contains "$pio_env_name" build_flags "WIFI_SSID"; then
    export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -DWIFI_SSID='\"WIFI_SSID\"' -DWIFI_PWD='\"Password\"'"
  fi

  # BLE + WiFi exhaust internal DRAM on these high-capacity ESP32 recipes. Use
  # measured-safe tables for FULL OTA without changing ordinary USB/BLE/WiFi
  # companion builds.
  case "${env_name,,}" in
    tbeam_companion_radio_full|tbeam_sx1262_companion_radio_full|tbeam_sx1276_companion_radio_full|\
    sensecapindicator-espnow_companion_radio_full|wio_tracker_l2_companion_radio_full|\
    heltec_v4_2_v4_3_companion_radio_full_femon)
      # Keep the full queue and transports within internal RAM even with PSRAM
      # present. Generate the same Merkle proofs using a bounded workspace.
      export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -DOTA_BOUNDED_SOURCE_PROOFS=1"
      ;;
    dfrobot_lorawan_esp32s3_companion_radio_full)
      # No PSRAM: retain 350 contacts with USB plus the saved WiFi/BLE choice,
      # as on Cardputer Full. Existing CPU-only frames use RTC RAM; explicit
      # mOTA borrows idle queue storage and preserves unread messages.
      export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -DCOMPANION_EXCLUSIVE_WIFI_BLE=1 -DOTA_SHARED_COMPANION_QUEUE=1 -DOTA_PRESERVE_UNREAD_ON_BORROW=1 -DCOMPANION_RTC_FAST_OFFLINE_FRAMES=32 -DCOMPANION_RTC_SLOW_OFFLINE_FRAMES=32"
      record_build_reduction \
        "DFRobot Full: USB plus selected WiFi or Bluetooth; 350 contacts, 256 offline frames normally, 128 while mOTA borrows queue storage; preserve unread on admission"
      ;;
    m5stack_cardputer_adv_companion_radio_full)
      # Keep the complete keyboard UI and 350/40 tables. USB is
      # independent; the saved WiFi/BLE selection applies on the next boot.
      # Only CPU-owned retained frames use RTC; the borrowed OTA context
      # stays in ordinary DRAM and keeps 128 receive frames while active.
      # 36 FAST and 40 SLOW frames leave DRAM for the UI and game inbox.
      append_platformio_build_unflags "-DOFFLINE_QUEUE_SIZE=256"
      export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -DOFFLINE_QUEUE_SIZE=254 -DCOMPANION_EXCLUSIVE_WIFI_BLE=1 -DOTA_SHARED_COMPANION_QUEUE=1 -DCOMPANION_RTC_FAST_OFFLINE_FRAMES=36 -DCOMPANION_RTC_SLOW_OFFLINE_FRAMES=40 -DMESH_TERMINAL_INITIAL_OUTPUT_CAPACITY=512 -DONE_KEY_DM_COMPACT_HELD=1"
      record_build_reduction \
        "Cardputer Full: USB plus selected WiFi or Bluetooth; 254 offline frames normally, 128 during mOTA"
      record_build_reduction \
        "web.terminal initial scrollback 512 bytes; grows up to 32768 bytes when memory permits"
      ;;
    heltec_wireless_paper_companion_radio_full)
      # The cold mOTA workspace fits in half the offline queue. Keep the
      # board's 350 contacts and all simultaneous Full transports. Offline
      # frames use RTC SLOW while the terminal input buffers use RTC FAST.
      append_platformio_build_unflags "-DMAX_CONTACTS=150 -DOFFLINE_QUEUE_SIZE=512 -DOFFLINE_QUEUE_SIZE=128 -DOFFLINE_QUEUE_SIZE=16"
      export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -DMAX_CONTACTS=350 -DOFFLINE_QUEUE_SIZE=256 -DOTA_SHARED_COMPANION_QUEUE=1 -DCOMPANION_RTC_TERMINAL_INPUT=1 -DCOMPANION_RTC_SLOW_OFFLINE_FRAMES=32"
      record_build_reduction \
        "Wireless Paper Full: 350 contacts; 256 offline frames normally, 128 while mOTA borrows queue storage"
      ;;
    # ESP-NOW Full also needs the C3 queue limit: 256 frames leave only
    # 141376 internal heap bytes against the unchanged 142336-byte reserve.
    generic_espnow_companion_radio_full|\
    heltec_ct62_companion_radio_full|\
    xiao_c3_companion_radio_full|\
    heltec_tracker_v2_companion_radio_full_*)
      append_platformio_build_unflags "-DMAX_CONTACTS=350 -DOFFLINE_QUEUE_SIZE=256"
      local offline_frame_count=224
      if [[ "${env_name,,}" == xiao_c3_companion_radio_full ]]; then
        # Replace the standalone WiFi recipe's cache and RTC overrides.
        # Full selects its own cache policy and 36-frame RTC bank below.
        append_platformio_build_unflags "-DMESH_CONTACT_CACHE=1 -DCOMPANION_RTC_FAST_OFFLINE_FRAMES=32"
      fi
      if [[ "${env_name,,}" == xiao_c3_companion_radio_full || "${env_name,,}" == heltec_ct62_companion_radio_full ]]; then
        offline_frame_count=216
      elif [[ "${env_name,,}" == heltec_tracker_v2_companion_radio_full_* ]]; then
        offline_frame_count=220
      fi
      export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -DMAX_CONTACTS=100 -DOFFLINE_QUEUE_SIZE=${offline_frame_count}"
      # Reuse idle queue storage during explicit OTA.
      if [[ "${env_name,,}" != generic_espnow_companion_radio_full ]]; then
        export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -DOTA_SHARED_COMPANION_QUEUE=1 -DONE_KEY_DM_COMPACT_HELD=1"
        if [[ "${env_name,,}" == xiao_c3_companion_radio_full || "${env_name,,}" == heltec_ct62_companion_radio_full ]]; then
          # Both temporary source buffers fit in the same 88-frame OTA loan.
          export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -DOTA_QUEUE_SOURCE_BUFFERS=1"
          # These C3 targets retain 216 normal and 128 active-OTA frames.
          # The terminal grows its initial scrollback when heap permits.
          export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -DCOMPANION_RTC_FAST_OFFLINE_FRAMES=36 -DMESH_TERMINAL_INITIAL_OUTPUT_CAPACITY=1024"
          record_build_reduction \
            "web.terminal initial scrollback 1024 bytes; grows up to 32768 bytes when memory permits"
        elif [[ "${env_name,,}" == heltec_tracker_v2_companion_radio_full_* ]]; then
          export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -DMESH_TERMINAL_INITIAL_OUTPUT_CAPACITY=1024"
          record_build_reduction \
            "web.terminal initial scrollback 1024 bytes; grows up to 32768 bytes when memory permits"
        fi
      else
        # Keep all 224 frames during OTA too; RTC FAST holds 34 existing
        # slots without borrowing the queue or shrinking held-DM storage.
        # The terminal can grow its initial scrollback when heap permits.
        export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -DCOMPANION_RTC_FAST_OFFLINE_FRAMES=34 -DMESH_TERMINAL_INITIAL_OUTPUT_CAPACITY=512"
        record_build_reduction \
          "web.terminal initial scrollback 512 bytes; grows up to 32768 bytes when memory permits"
      fi
      record_build_reduction \
        "companion.capacity limited to 100 contacts for runtime RAM; ${offline_frame_count} queued frames and all Full transports retained"
      ;;
    heltec_v3_companion_radio_full)
      # Keep authenticated held DMs in the compact form used on the C3.
      # Preserve 100 contacts, all 256 queue frames, Full transports and the
      # runtime heap margin. Each RTC bank holds 34 existing CPU-only slots,
      # and terminal scrollback grows on demand. OTA keeps its own workspace.
      append_platformio_build_unflags "-DMAX_CONTACTS=350"
      export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -DONE_KEY_DM_COMPACT_HELD=1 -DMAX_CONTACTS=100 -DCOMPANION_RTC_FAST_OFFLINE_FRAMES=34 -DCOMPANION_RTC_SLOW_OFFLINE_FRAMES=34 -DMESH_TERMINAL_INITIAL_OUTPUT_CAPACITY=1024"
      record_build_reduction \
        "companion.capacity limited to 100 contacts for runtime RAM; 256 queued frames and all Full transports retained"
      record_build_reduction \
        "web.terminal initial scrollback 1024 bytes; grows up to 32768 bytes when memory permits"
      ;;
    heltec_wsl3_companion_radio_full)
      # Keep all 350 contacts and 256 queue frames. Move existing CPU-only
      # frames into the two qualified ESP32-S3 RTC banks; no OTA borrowing.
      export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -DCOMPANION_RTC_FAST_OFFLINE_FRAMES=32 -DCOMPANION_RTC_SLOW_OFFLINE_FRAMES=32"
      ;;
    heltec_wireless_tracker_companion_radio_full)
      append_platformio_build_unflags "-DMAX_CONTACTS=350"
      export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -DMAX_CONTACTS=150"
      # Retain 256 frames normally and 128 while mOTA borrows the workspace.
      # Keep the RGB565 canvas and grow terminal scrollback on demand.
      export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -DOTA_SHARED_COMPANION_QUEUE=1 -DOTA_PRESERVE_UNREAD_ON_BORROW=1 -DCOMPANION_RTC_FAST_OFFLINE_FRAMES=34 -DCOMPANION_RTC_SLOW_OFFLINE_FRAMES=36 -DMESH_TERMINAL_INITIAL_OUTPUT_CAPACITY=512"
      record_build_reduction \
        "companion.capacity limited to 150 contacts for runtime RAM; 256 queued frames and all Full transports retained"
      record_build_reduction \
        "Companion Full: 256 offline frames normally; 128 while mOTA borrows queue storage; preserve unread on admission"
      record_build_reduction \
        "web.terminal initial scrollback 512 bytes; grows up to 32768 bytes when memory permits"
      ;;
    nibble_zero_connect_companion_radio_full_)
      # Keep room for TinyUSB alongside WiFi and BLE by putting existing
      # queue slots in RTC RAM and growing terminal scrollback on demand.
      export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -DCOMPANION_RTC_FAST_OFFLINE_FRAMES=36 -DCOMPANION_RTC_SLOW_OFFLINE_FRAMES=39 -DMESH_TERMINAL_INITIAL_OUTPUT_CAPACITY=512"
      ;;
    nibble_screen_connect_companion_radio_full_)
      export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -DMESH_TERMINAL_INITIAL_OUTPUT_CAPACITY=1024"
      ;;
    mke_s3_companion_radio_full)
      # Retain all 256 frames and 350 contacts on the non-PSRAM S3. Use 34
      # RTC FAST and 37 RTC SLOW slots, with terminal scrollback on demand.
      export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -DCOMPANION_RTC_FAST_OFFLINE_FRAMES=34 -DCOMPANION_RTC_SLOW_OFFLINE_FRAMES=37 -DMESH_TERMINAL_INITIAL_OUTPUT_CAPACITY=1024"
      record_build_reduction "web.terminal initial scrollback 1024 bytes; grows up to 32768 bytes when memory permits"
      ;;
    sensecapindicator-lora_companion_radio_full|\
    sensecapindicator-lora-n16r2_companion_radio_full)
      # Contacts and the 512-frame queue already live in PSRAM here. Use the
      # existing 320px internal canvas, scaled to the physical 480px panel,
      # to retain those capacities, full messages and all Full transports.
      export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -UINDICATOR_TRANSPORT_RENDER_PROFILE -UUI_ZOOM -DUI_ZOOM=1.5f -UUI_COORD_SCALE -DUI_COORD_SCALE=2"
      record_build_reduction \
        "display.canvas limited to 320x320 internal pixels, scaled to the 480x480 panel; 350 contacts, 512 queued frames and all Full transports retained"
      ;;
    meshadventurer_m33s_companion_radio_full|\
    meshadventurer_companion_radio_full|\
    meshadventurer_sx1262_companion_radio_full|\
    meshadventurer_sx1268_companion_radio_full)
      append_platformio_build_unflags "-DMAX_CONTACTS=160 -DMAX_GROUP_CHANNELS=40 -DOFFLINE_QUEUE_SIZE=128"
      local mesh_contacts=96
      if [[ "${env_name,,}" == meshadventurer_sx126[28]_companion_radio_full ]]; then
        mesh_contacts=100
      fi
      export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -DMAX_CONTACTS=${mesh_contacts} -DMAX_GROUP_CHANNELS=30 -DOFFLINE_QUEUE_SIZE=16"
      # Keep all 16 queue slots and the duplicate history for 29 channels.
      append_platformio_build_unflags "-DCOMPANION_CHANNEL_TEXT_HISTORY_RTC=39"
      export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -DCOMPANION_RTC_SLOW_OFFLINE_FRAMES=12 -DCOMPANION_CHANNEL_TEXT_HISTORY_RTC=29 -DMESH_TERMINAL_INITIAL_OUTPUT_CAPACITY=2048"
      record_build_reduction \
        "companion.capacity limited to ${mesh_contacts} contacts, 30 channels, and 16 queued frames by measured internal DRAM"
      ;;
    *)
      if requires_esp32_companion_full_ota_fallback "$pio_env_name"; then
        append_platformio_build_unflags "-DMAX_CONTACTS=350 -DMAX_CONTACTS=160 -DMAX_GROUP_CHANNELS=40 -DOFFLINE_QUEUE_SIZE=512 -DOFFLINE_QUEUE_SIZE=256 -DOFFLINE_QUEUE_SIZE=128"
        export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -DMAX_CONTACTS=100 -DMAX_GROUP_CHANNELS=8 -DOFFLINE_QUEUE_SIZE=16"
        record_build_reduction \
          "companion.capacity limited to 100 contacts, 8 channels, and 16 queued frames by measured internal DRAM"
        if [ "${env_name,,}" = heltec_v2_companion_radio_full ]; then
          # Retain all 16 frames while freeing static DRAM for classic Wi-Fi/BLE.
          export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -DCOMPANION_RTC_SLOW_OFFLINE_FRAMES=12"
        fi
      fi
      ;;
  esac

  if [ "${env_name,,}" = lilygo_tlora_v2_1_1_6_companion_radio_full ]; then
    # Keep all 16 offline slots and the static DRAM reserve by moving fourteen
    # CPU-owned frames to RTC SLOW, separate from OTA and transport buffers.
    export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -DCOMPANION_RTC_SLOW_OFFLINE_FRAMES=14 -DMESH_TERMINAL_INITIAL_OUTPUT_CAPACITY=2048"
    record_build_reduction "web.terminal initial scrollback 2048 bytes; grows up to 32768 bytes when memory permits"
  fi
  if [ "${env_name,,}" = tbeam_companion_radio_full ]; then
    # Pack the task-context code when both wireless stacks share IRAM.
    export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -mno-target-align"
  fi

  case "${env_name,,}" in
    nibble_screen_connect_companion_radio_full_|nibble_zero_connect_companion_radio_full_)
      # The source workspace borrows idle queue slots under the same guarded
      # admission used by other Full Companions. Preserve normal capacity.
      export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -DOTA_SHARED_COMPANION_QUEUE=1 -DOTA_PRESERVE_UNREAD_ON_BORROW=1"
      record_build_reduction \
        "Companion Full: 256 offline frames normally; 128 while mOTA borrows queue storage; preserve unread on admission"
      ;;
  esac

  # These constrained Full layouts keep the entire held-message count while
  # avoiding the larger retained Packet representation. This recovers static
  # DRAM without reducing either the queue or the required heap margin.
  case "${env_name,,}" in
    heltec_v2_companion_radio_full|\
    tbeam_companion_radio_full|\
    heltec_wireless_paper_companion_radio_full|\
    heltec_wireless_tracker_companion_radio_full|\
    lilygo_tlora_v2_1_1_6_companion_radio_full|\
    mke_s3_companion_radio_full|\
    meshadventurer_sx1262_companion_radio_full|\
    meshadventurer_sx1268_companion_radio_full|\
    nibble_screen_connect_companion_radio_full_|\
    nibble_zero_connect_companion_radio_full_|\
    thinknode_m5_companion_radio_full)
      export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -DONE_KEY_DM_COMPACT_HELD=1"
      ;;
  esac

  # A few BLE recipes list only their BLE implementation instead of the full
  # ESP32 helper directory. Add the WiFi transport explicitly in that case.
  if ! pio_env_option_contains "$pio_env_name" build_src_filter "helpers/wifi/*.cpp" \
      && ! pio_env_option_contains "$pio_env_name" build_src_filter "helpers/wifi/SerialWifiInterface.cpp"; then
    append_platformio_build_src_filter "+<helpers/wifi/SerialWifiInterface.cpp>"
  fi

  # WiFi recipes can have the inverse narrow filter. Preserve the existing
  # guard so both kinds of synthesized Full target receive both transports.
  if ! pio_env_option_contains "$pio_env_name" build_src_filter "helpers/esp32/*.cpp" \
      && ! pio_env_option_contains "$pio_env_name" build_src_filter "helpers/esp32/SerialBLEInterface.cpp"; then
    append_platformio_build_src_filter "+<helpers/esp32/SerialBLEInterface.cpp>"
  fi
}

apply_radio_overrides() {
  local target=${1:-}
  target=${target,,}
  local frequency=$RADIO_FREQ_OVERRIDE
  local low_band=0
  # Fixed low-band radios cannot use the ordinary 900 MHz preset. Preserve
  # valid overrides and use each module's normal startup band otherwise.
  case "$target" in
    *_400m33s_*)
      low_band=1
      if [ -n "$frequency" ] && ! python3 -c 'import sys; sys.exit(0 if 410 <= float(sys.argv[1]) <= 493 else 1)' "$frequency"; then
        frequency=433
        echo "${1}: using 433 MHz for the fitted E22-400M33S (900 MHz preset is incompatible)."
      fi
      ;;
    *_sx1268_*)
      low_band=1
      if [ -n "$frequency" ] && ! python3 -c 'import sys; sys.exit(0 if 410 <= float(sys.argv[1]) <= 810 else 1)' "$frequency"; then
        frequency=434
        echo "${1}: using 434 MHz for the SX1268 (preset outside 410-810 MHz)."
      fi
      ;;
  esac
  if [ -n "$RADIO_FREQ_OVERRIDE" ] && [ -n "$RADIO_BW_OVERRIDE" ] && [ -n "$RADIO_SF_OVERRIDE" ] && [ -n "$RADIO_CR_OVERRIDE" ]; then
    export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -DLORA_FREQ=${frequency} -DLORA_BW=${RADIO_BW_OVERRIDE} -DLORA_SF=${RADIO_SF_OVERRIDE} -DLORA_CR=${RADIO_CR_OVERRIDE}"
    if [ "$low_band" = 0 ] \
        && { [ "$RADIO_SETTING_TITLE" = "$USA_CASCADIA_RADIO_TITLE" ] \
        || is_usa_cascadia_radio_title "$RADIO_SETTING_TITLE"; }; then
      export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -DMESHCORE_USA_RADIO_PRESET=1"
    fi
  fi
}

apply_firmware_profile_overrides() {
  case "${FIRMWARE_PROFILE_OVERRIDE,,}" in
    cascade)
      local rxps_default=1
      case "${1:-}" in
        heltec_v4_r8_*) ;;
        heltec_v4_*)
          # The original V4 needs continuous LoRa RX to arm RX Quiet.
          rxps_default=0
          ;;
      esac
      export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -DCASCADE_PROFILE=1 -DDEFAULT_PATH_HASH_MODE=2 -DDEFAULT_LOOP_DETECT=1 -DDEFAULT_CAD_ENABLED=0 -DDEFAULT_RX_DELAY_BASE=2.0f -DDEFAULT_ADVERT_INTERVAL_MINUTES=0 -DDEFAULT_FLOOD_ADVERT_INTERVAL_HOURS=83 -DDEFAULT_MULTI_ACKS=1 -DDEFAULT_MANUAL_ADD_CONTACTS=1 -DDEFAULT_AUTOADD_CONFIG=0 -DDEFAULT_POWERSAVING_ENABLED=1 -DDEFAULT_RXPS_ENABLED=${rxps_default} -DDEFAULT_RXPS_LEVEL=8 -DDEFAULT_RXPS_PREAMBLE=16 -DRXPS_FIXED_ENABLED=${rxps_default} -DRXPS_FIXED_LEVEL=8 -DRXPS_FIXED_PREAMBLE=16 -DDEFAULT_WIFI_POWER_SAVE_MODE=0"
      ;;
  esac
}

print_build_flags() {
  local pio_env_name=$1
  local logical_env_name=${2:-$pio_env_name}

  if [ "$logical_env_name" = "$pio_env_name" ]; then
    echo "Build flags for ${logical_env_name}:"
  else
    echo "Build flags for ${logical_env_name} (PlatformIO base ${pio_env_name}):"
  fi
  python3 -c '
import json
import os
import shlex
import sys

env_name = sys.argv[1]
data = json.load(sys.stdin)
config_flags = []

for section, options in data:
    if section != f"env:{env_name}":
        continue
    for key, value in options:
        if key != "build_flags":
            continue
        if isinstance(value, list):
            config_flags.extend(str(flag) for flag in value)
        elif value:
            config_flags.extend(shlex.split(str(value)))
    break

env_flags = shlex.split(os.environ.get("PLATFORMIO_BUILD_FLAGS", ""))
env_unflags = os.environ.get("PLATFORMIO_BUILD_UNFLAGS", "").splitlines()

def print_flags(title, flags):
    print(f"  {title}:")
    if not flags:
        print("    (none)")
        return
    for flag in flags:
        print(f"    {flag}")

print_flags("platformio.ini build_flags", config_flags)
print_flags("PLATFORMIO_BUILD_FLAGS", env_flags)
print_flags("PLATFORMIO_BUILD_UNFLAGS", env_unflags)
' "$pio_env_name" <<<"$PIO_CONFIG_JSON"
}

copy_build_output() {
  local source_path=$1
  local output_path=$2

  if ! [ -f "$source_path" ]; then
    echo "Expected build output missing: $source_path"
    return 1
  fi

  cp -- "$source_path" "$output_path"
}

requires_meshtext_companion_code() {
  local env_name=$1
  local pio_env_name=$2
  local decision_status=0
  is_companion_radio_full_target "$env_name" || return 1

  # Check the effective recipe and overlay, including explicit feature-off
  # builds and the Indicator LoRa recipe's inherited ESP-NOW undefine.
  python3 -c '
import json, os, re, shlex, sys
rows = {name: dict(options) for name, options in json.load(sys.stdin)}
options = rows.get("env:" + sys.argv[1], {})

def operations(value):
    words = iter(shlex.split(value if isinstance(value, str) else "\n".join(map(str, value))))
    result = []
    for word in words:
        if word in ("-D", "-U"):
            word += next(words, "")
        match = re.fullmatch(r"-([DU])(\w+)(?:=(.*))?", word)
        if match:
            result.append(match.groups())
    return result

flags = operations(options.get("build_flags", []))
flags += operations(os.environ.get("PLATFORMIO_BUILD_FLAGS", ""))
removed = set(operations(options.get("build_unflags", []))
              + operations(os.environ.get("PLATFORMIO_BUILD_UNFLAGS", "")))
flags = [flag for flag in flags if flag not in removed
         and not (flag[0] == "D" and ("D", flag[1], None) in removed)]
defines = {name: "1" if value is None else value
           for kind, name, value in flags if kind == "D"}
# PlatformIO emits CPPDEFINES before CCFLAGS, so every surviving -U wins.
for kind, name, _value in flags:
    if kind == "U":
        defines.pop(name, None)

def enabled(name, default=False, seen=()):
    if name not in defines:
        return default
    if name in seen:
        return None
    value = defines[name].strip().strip("() ")
    if value in ("false", "true"):
        return value == "true"
    if re.fullmatch(r"[A-Za-z_]\w*", value):
        return enabled(value, False, (*seen, name))
    number = re.fullmatch(r"([+-]?(?:0[xX][0-9a-fA-F]+|[0-9]+))[uUlL]*", value)
    if number:
        value = number[1]
        base = 16 if "x" in value.lower() else 8 if re.fullmatch(r"[+-]?0[0-7]+", value) else 10
        return int(value, base) != 0
    return None

# Explicit enablement overrides the normal ESP-NOW exclusion, as in the header.
# Unknown expressions retain the requirement rather than silently dropping it.
if "MESH_ENABLE_MESHTEXT_CHAT" in defines:
    required = enabled("MESH_ENABLE_MESHTEXT_CHAT") is not False
else:
    required = (enabled("COMPANION_RADIO_FULL", True) is not False
                and enabled("MESH_PRIMARY_ESPNOW") is not True)
sys.exit(0 if required else 3)
' "$pio_env_name" <<<"$PIO_CONFIG_JSON" || decision_status=$?
  case "$decision_status" in
    0) return 0 ;;
    3) return 1 ;;
    *) return 2 ;;
  esac
}

requires_host_kiss_code() {
  local env_name=$1
  local pio_env_name=$2
  local env_platform=$3
  local decision_status=0
  local -a arguments=(--required --env "$pio_env_name" --platform "$env_platform")
  is_kiss_modem_target "$env_name" && return 1
  if is_companion_radio_full_target "$env_name"; then
    arguments+=(--full-companion)
  fi
  python3 scripts/host_kiss_capabilities.py "${arguments[@]}" \
    <<<"$PIO_CONFIG_JSON" || decision_status=$?
  case "$decision_status" in
    0) return 0 ;;
    3) return 1 ;;
    *) return 2 ;;
  esac
}

write_build_capability_manifest() {
  local env_name=$1
  local env_platform=$2
  local pio_env_name=$3
  local firmware_filename=$4
  local artifact_target
  artifact_target=$(embedded_bootloader_artifact_target "${FIRMWARE_OUTPUT_ENV_NAME:-$env_name}") || return 1
  if [ -n "${NRF52_OTA_SENSOR_PROFILE:-}" ] \
      && is_nrf52_sensor_ota_pair_target "$env_name"; then
    artifact_target+="-${NRF52_OTA_SENSOR_PROFILE}-ota"
  fi
  local build_output_dir="${PIO_BUILD_DIR_OVERRIDE:-${PLATFORMIO_BUILD_DIR:-.pio/build}}/${pio_env_name}"
  local -a checker_args=(
    --image "${build_output_dir}/firmware.elf"
    --output "${OUTPUT_DIR}/${firmware_filename}.capabilities.json"
    --target "$env_name"
    --artifact-target "$artifact_target"
    --platformio-env "$pio_env_name"
    --platform "$env_platform"
    --build-profile "$BUILD_PROFILE_FOR_TARGET"
  )
  local item

  if requires_wireless_self_update "$env_name" \
      || is_xiao_qspi_canonical_repeater_build "$env_name"; then
    checker_args+=(--require-ota)
  fi
  local meshtext_status=0
  requires_meshtext_companion_code "$env_name" "$pio_env_name" || meshtext_status=$?
  if [ "$meshtext_status" -eq 0 ]; then
    # Every enabled Full LoRa Companion must retain executable codec and
    # transport definitions, not merely a channel name or CLI help string.
    checker_args+=(--require-meshtext)
  elif [ "$meshtext_status" -ne 1 ]; then
    echo "Cannot determine the Full Companion Meshtext capability contract." >&2
    return "$meshtext_status"
  fi
  local host_kiss_status=0
  requires_host_kiss_code "$env_name" "$pio_env_name" "$env_platform" || host_kiss_status=$?
  if [ "$host_kiss_status" -eq 0 ]; then
    checker_args+=(--require-host-kiss)
  elif [ "$host_kiss_status" -ne 1 ]; then
    echo "Cannot determine the host KISS capability contract." >&2
    return "$host_kiss_status"
  fi
  if [ "$env_platform" = "ESP32_PLATFORM" ]; then
    checker_args+=(--firmware-bin "${build_output_dir}/firmware.bin"
                   --partitions "${build_output_dir}/partitions.bin")
  elif [ "$env_platform" = "NRF52_PLATFORM" ]; then
    checker_args+=(--dfu-package "${build_output_dir}/firmware.zip")
  elif [ "$env_platform" = "RP2040_PLATFORM" ]; then
    checker_args+=(--firmware-bin "${build_output_dir}/firmware.bin"
                   --uf2-package "${build_output_dir}/firmware.uf2")
  fi

  for item in "${BUILD_CAPABILITIES[@]}"; do
    checker_args+=(--capability "$item")
  done
  for item in "${BUILD_REDUCTIONS[@]}"; do
    checker_args+=(--reduction "$item")
  done
  for item in "${BUILD_EXPECTATIONS[@]}"; do
    if [[ "$item" == *"=MeshCore firmware update" ]]; then
      checker_args+=(--expect-gzip "$item")
    else
      checker_args+=(--expect "$item")
    fi
  done
  for item in "${BUILD_APPLICATION_EXPECTATIONS[@]}"; do
    checker_args+=(--expect-application "$item")
  done

  python3 scripts/check_firmware_capabilities.py "${checker_args[@]}" || return $?
  python3 scripts/firmware_build_recipe.py attach \
    "${OUTPUT_DIR}/${firmware_filename}.capabilities.json" \
    "$BUILD_RECIPE_SHA256"
}

collect_esp32_artifacts() {
  local env_name=$1
  local pio_env_name=$2
  local firmware_filename=$3
  local build_output_dir="${PIO_BUILD_DIR_OVERRIDE:-${PLATFORMIO_BUILD_DIR:-.pio/build}}/${pio_env_name}"
  local -a size_check_args=(
    "${build_output_dir}/firmware.bin"
    "${build_output_dir}/partitions.bin"
  )
  local partsig_name=$env_name

  if [ "$BUILD_PROFILE_FOR_TARGET" = "standard" ] \
      && requires_esp32_portable_size_ceiling "$env_name"; then
    size_check_args+=("$ESP32_LORA_OTA_APP_LIMIT")
  fi

  python3 scripts/check_esp32_app_size.py "${size_check_args[@]}"
  local size_status=$?
  if [ "$size_status" -eq 1 ]; then
    return 42
  elif [ "$size_status" -ne 0 ]; then
    return "$size_status"
  fi
  copy_build_output "${build_output_dir}/firmware.bin" "${OUTPUT_DIR}/${firmware_filename}.bin" || return $?
  copy_build_output "${build_output_dir}/firmware-merged.bin" "${OUTPUT_DIR}/${firmware_filename}-merged.bin" || return $?

  # Emit the partition-table signature for OTA partition-compatibility checks.
  # Standard builds keep the env-name key used by the slim-manifest generator;
  # FULL builds use a suffix so their expanded table does not overwrite the
  # legacy-slot signature. The firmware computes the same signature at runtime.
  # Best-effort: local builds without the script's deps just skip it.
  if [ -f "${build_output_dir}/partitions.bin" ]; then
    if [ "$ESP32_FULL_BUILD" = "1" ]; then
      partsig_name="${env_name}-full"
    fi
    python3 scripts/partition_signature.py "${build_output_dir}/partitions.bin" > "${OUTPUT_DIR}/${partsig_name}.partsig" 2>/dev/null || true
  fi
}

collect_nrf52_artifacts() {
  local env_name=$1
  local pio_env_name=$2
  local firmware_filename=$3
  local build_output_dir="${PIO_BUILD_DIR_OVERRIDE:-${PLATFORMIO_BUILD_DIR:-.pio/build}}/${pio_env_name}"

  python3 bin/uf2conv/uf2conv.py "${build_output_dir}/firmware.hex" -c -o "${build_output_dir}/firmware.uf2" -f 0xADA52840 || return $?
  python3 scripts/check_nrf52_uf2.py "${NRF52_UF2_CHECK_ARGS[@]}" "${build_output_dir}/firmware.uf2" || return $?
  copy_build_output "${build_output_dir}/firmware.uf2" "${OUTPUT_DIR}/${firmware_filename}.uf2" || return $?
  if [ -f "${build_output_dir}/firmware.zip" ]; then
    copy_build_output "${build_output_dir}/firmware.zip" "${OUTPUT_DIR}/${firmware_filename}.zip" || return $?
  fi
  python3 scripts/package_nrf52_font_license.py collect "$build_output_dir" \
    --stem "${OUTPUT_DIR}/${firmware_filename}" || return $?
}

collect_stm32_artifacts() {
  local env_name=$1
  local pio_env_name=$2
  local firmware_filename=$3
  local build_output_dir="${PIO_BUILD_DIR_OVERRIDE:-${PLATFORMIO_BUILD_DIR:-.pio/build}}/${pio_env_name}"

  copy_build_output "${build_output_dir}/firmware.bin" "${OUTPUT_DIR}/${firmware_filename}.bin" || return $?
  copy_build_output "${build_output_dir}/firmware.hex" "${OUTPUT_DIR}/${firmware_filename}.hex" || return $?
}

collect_rp2040_artifacts() {
  local env_name=$1
  local pio_env_name=$2
  local firmware_filename=$3
  local build_output_dir="${PIO_BUILD_DIR_OVERRIDE:-${PLATFORMIO_BUILD_DIR:-.pio/build}}/${pio_env_name}"

  copy_build_output "${build_output_dir}/firmware.bin" "${OUTPUT_DIR}/${firmware_filename}.bin" || return $?
  copy_build_output "${build_output_dir}/firmware.uf2" "${OUTPUT_DIR}/${firmware_filename}.uf2" || return $?
}

output_artifact_exists() {
  [ -s "${OUTPUT_DIR}/$1" ]
}

compute_build_recipe_digest() {
  local env_name=$1 env_platform=$2 pio_env_name=$3 embedded_version=$4
  local original_flags=$5 full_source_commit=$6 artifact_target checkout_dir
  artifact_target=$(embedded_bootloader_artifact_target "${FIRMWARE_OUTPUT_ENV_NAME:-$env_name}") || return 1
  if [ -n "${NRF52_OTA_SENSOR_PROFILE:-}" ] \
      && is_nrf52_sensor_ota_pair_target "$env_name"; then
    artifact_target+="-${NRF52_OTA_SENSOR_PROFILE}-ota"
  fi
  checkout_dir=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd -P) || return 1
  MESHCORE_RECIPE_ORIGINAL_FLAGS="$original_flags" \
    python3 "${checkout_dir}/scripts/firmware_build_recipe.py" digest \
      --root "$checkout_dir" --output "$OUTPUT_DIR" \
      --source-commit "$full_source_commit" \
      --target "$env_name" --artifact-target "$artifact_target" \
      --pio-env "$pio_env_name" --platform "$env_platform" \
      --embedded-version "$embedded_version" --profile "$BUILD_PROFILE_FOR_TARGET" \
      --sensor-profile "${NRF52_OTA_SENSOR_PROFILE:-}" \
      --ota-policy "${REQUIRE_OTA_UPDATES:-}" <<<"$PIO_CONFIG_JSON"
}

nrf52_sensor_profile_manifest_matches() {
  python3 - "$1" "$2" "$3" "$4" <<'PY'
import json, sys
try:
    manifest = json.load(open(sys.argv[1]))
    target, profile, artifact_target = sys.argv[2:]
    capabilities = set(manifest.get("capabilities", []))
    sensor = {value for value in capabilities if value.startswith("sensor.profile.")}
    proven = {item.get("capability") for item in manifest.get("verification", [])
              if item.get("present") is True}
    matched = (profile in {"full", "reduced"} and bool(target)
               and manifest.get("platform") == "NRF52_PLATFORM"
               and manifest.get("target") == target
               and manifest.get("artifact_target") == artifact_target
               and sensor == {"sensor.profile." + profile}
               and manifest.get("verified") is True
               and manifest.get("ota_update_verified") is True
               and "lora" in manifest.get("ota_update_methods", [])
               and "ota.update.lora" in capabilities
               and "ota.update.lora" in proven)
except (OSError, ValueError, TypeError, AttributeError):
    matched = False
sys.exit(0 if matched else 1)
PY
}

build_artifacts_exist() {
  # Keep the two-argument helper form usable by focused resume tests and
  # external callers. Production builds pass the logical environment as the
  # first argument so the KISS exemption is applied consistently.
  local env_name=""
  local env_platform
  local firmware_filename
  if [ "$#" -ge 3 ]; then
    env_name=$1
    env_platform=$2
    firmware_filename=$3
  else
    env_platform=$1
    firmware_filename=$2
  fi

  output_artifact_exists "${firmware_filename}.capabilities.json" || return 1
  python3 scripts/firmware_memory_manifest.py validate-package \
    "${OUTPUT_DIR}/${firmware_filename}" >/dev/null 2>&1 || return 1
  grep -q '"verified": true' \
    "${OUTPUT_DIR}/${firmware_filename}.capabilities.json" || return 1
  if [ "$env_platform" = "NRF52_PLATFORM" ] \
      && [ -n "${NRF52_OTA_SENSOR_PROFILE:-}" ]; then
    # A cached pre-pair image may be verified for Bluetooth only, or may carry
    # no sensor policy. Rebuild it instead of claiming a current OTA option.
    nrf52_sensor_profile_manifest_matches \
      "${OUTPUT_DIR}/${firmware_filename}.capabilities.json" "$env_name" \
      "$NRF52_OTA_SENSOR_PROFILE" \
      "$(embedded_bootloader_artifact_target "${FIRMWARE_OUTPUT_ENV_NAME:-$env_name}")-${NRF52_OTA_SENSOR_PROFILE}-ota" || return 1
  fi
  # Old manifests can be marked verified while lacking a newly required
  # capability. Never let --resume bypass the current packaged-logging gate.
  python3 - "${OUTPUT_DIR}/${firmware_filename}.capabilities.json" \
    "${BUILD_APPLICATION_EXPECTATIONS[@]}" <<'PY' || return 1
import json, sys
manifest = json.load(open(sys.argv[1]))
proven = {(item.get("capability"), item.get("evidence"))
          for item in manifest.get("verification", [])
          if item.get("present") is True and item.get("source") == "packaged application"}
required = {tuple(value.split("=", 1)) for value in sys.argv[2:]}
sys.exit(0 if required <= proven else 1)
PY
  if [ -n "$env_name" ] && requires_wireless_self_update "$env_name"; then
    python3 - "${OUTPUT_DIR}/${firmware_filename}.capabilities.json" <<'PY' || return 1
import json, sys
manifest = json.load(open(sys.argv[1]))
target = manifest.get("target", "").lower()
companion = "companion" in target or "comp_radio" in target
sys.exit(0 if manifest.get("schema_version", 0) >= 2 and
         (companion or manifest.get("ota_update_verified")) else 1)
PY
  fi

  case "$env_platform" in
    ESP32_PLATFORM)
      output_artifact_exists "${firmware_filename}.bin" \
        && output_artifact_exists "${firmware_filename}-merged.bin"
      ;;
    NRF52_PLATFORM)
      output_artifact_exists "${firmware_filename}.uf2" \
        && python3 scripts/check_nrf52_uf2.py "${NRF52_UF2_CHECK_ARGS[@]}" "${OUTPUT_DIR}/${firmware_filename}.uf2" >/dev/null 2>&1 \
        && { [ "${REQUIRE_OTA_UPDATES:-0}" != "1" ] \
             || output_artifact_exists "${firmware_filename}.zip"; }
      ;;
    STM32_PLATFORM)
      output_artifact_exists "${firmware_filename}.bin" \
        && output_artifact_exists "${firmware_filename}.hex"
      ;;
    RP2040_PLATFORM)
      output_artifact_exists "${firmware_filename}.bin" \
        && output_artifact_exists "${firmware_filename}.uf2"
      ;;
    *)
      return 1
      ;;
  esac
}

collect_build_artifacts() {
  local env_name=$1
  local env_platform=$2
  local pio_env_name=$3
  local firmware_filename=$4
  local build_output_dir="${PIO_BUILD_DIR_OVERRIDE:-${PLATFORMIO_BUILD_DIR:-.pio/build}}/${pio_env_name}"

  python3 scripts/firmware_memory_manifest.py validate-build "$build_output_dir" || return $?

  # Qualify the linked image before copying anything into out/. A failed
  # capability contract must not leave an apparently publishable firmware
  # binary behind (in particular, an ESP32 field image with no update path).
  write_build_capability_manifest \
    "$env_name" "$env_platform" "$pio_env_name" "$firmware_filename" \
    || return $?

  # Post-build outputs differ by platform, so dispatch to the matching
  # collector after the main firmware build and capability checks succeed.
  case "$env_platform" in
    ESP32_PLATFORM)
      collect_esp32_artifacts "$env_name" "$pio_env_name" "$firmware_filename" || return $?
      ;;
    NRF52_PLATFORM)
      collect_nrf52_artifacts "$env_name" "$pio_env_name" "$firmware_filename" || return $?
      ;;
    STM32_PLATFORM)
      collect_stm32_artifacts "$env_name" "$pio_env_name" "$firmware_filename" || return $?
      ;;
    RP2040_PLATFORM)
      collect_rp2040_artifacts "$env_name" "$pio_env_name" "$firmware_filename" || return $?
      ;;
    *)
      echo "Unsupported or unknown platform for env: $env_name"
      return 1
      ;;
  esac

  python3 scripts/package_meshtext_license.py collect "$build_output_dir" \
    --stem "${OUTPUT_DIR}/${firmware_filename}" || return $?

  python3 scripts/package_pocket_gui_license.py collect "$build_output_dir" \
    --stem "${OUTPUT_DIR}/${firmware_filename}" || return $?

  python3 scripts/package_cardputer_license.py collect "$build_output_dir" \
    --stem "${OUTPUT_DIR}/${firmware_filename}" || return $?

  if [ -n "${MESHCORE_NRF52_EMBED_BOOTLOADER:-}" ]; then
    python3 scripts/qualify_nrf52_embedded_bootloader.py "$build_output_dir" \
      "${OUTPUT_DIR}/${firmware_filename}.capabilities.json" || return $?
  fi

  python3 scripts/firmware_memory_manifest.py package "$build_output_dir" \
    --stem "${OUTPUT_DIR}/${firmware_filename}" || return $?
}

is_pinned_embedded_bootloader_release() {
  case "$1" in
    2.4.12|2.4.13|2.4.14|2.4.15|2.4.16|2.4.18|2.4.19|2.4.20|2.4.21|2.4.22|2.4.25|2.4.26|2.4.13-preview.1) return 0 ;;
    *) return 1 ;;
  esac
}

embedded_bootloader_artifact_target() {
  if [ -n "${MESHCORE_NRF52_EMBED_BOOTLOADER:-}" ]; then
    is_pinned_embedded_bootloader_release "$MESHCORE_NRF52_EMBED_BOOTLOADER" || return 1
    echo "${1}-with-bootloader-${MESHCORE_NRF52_EMBED_BOOTLOADER}"
  else
    echo "$1"
  fi
}

get_firmware_filename() {
  local env_name=$1
  local firmware_version_string=$2
  local filename_infix=$FIRMWARE_FILENAME_INFIX
  local artifact_env_name
  artifact_env_name=$(embedded_bootloader_artifact_target "$env_name") || return 1

  # Make LoRa-OTA artifacts obvious without changing the PlatformIO environment
  # name or the stable MOTA target identity. FULL artifacts retain their
  # profile marker as well as the required OTA marker.
  if [ "$ESP32_FULL_BUILD" = "1" ] && is_lora_ota_build "$env_name"; then
    if [ "$filename_infix" = "full-logging" ]; then
      filename_infix="full-logging-ota"
    elif [ "$filename_infix" = "full-usb-wifi" ]; then
      filename_infix="full-usb-wifi-ota"
    else
      filename_infix="full-ota"
    fi
  elif [ -z "$filename_infix" ] && is_lora_ota_build "$env_name"; then
    filename_infix="ota"
  fi

  if [ -n "$filename_infix" ]; then
    echo "${artifact_env_name}-${filename_infix}-${firmware_version_string}"
  else
    echo "${artifact_env_name}-${firmware_version_string}"
  fi
}

restore_platformio_build_flags() {
  local had_platformio_build_flags=$1
  local original_platformio_build_flags=${2:-}

  if [ "$had_platformio_build_flags" -eq 1 ]; then
    export PLATFORMIO_BUILD_FLAGS="$original_platformio_build_flags"
  else
    unset PLATFORMIO_BUILD_FLAGS
  fi
}

pio_transient_for_url() {
  local output_log=$1 pattern=$2 url=$3 line
  while IFS= read -r line; do
    line=${line%$'\r'}
    case "$line" in *"when downloaded ${url}") return 0 ;; esac
  done < <(grep -Ei "$pattern" "$output_log")
  return 1
}

pio_package_download_interrupted() {
  # A timeout or a reset while streaming a package may have no HTTP status.
  # Require the downloader frame so network failures in tests stay visible.
  grep -Fq 'platformio/package/download.py"' "$1" &&
    grep -Eq 'requests\.exceptions\.((Connect|Read)Timeout:|(ChunkedEncodingError|ConnectionError):.*(ConnectionResetError|Connection reset by peer|IncompleteRead))' "$1"
}

run_pio_with_size_detection() {
  # Only wrap actual compiler invocations. Keep the cache out of the
  # firmware recipe, including the PlatformIO configuration used by --resume.
  local PLATFORMIO_EXTRA_SCRIPTS="${PLATFORMIO_EXTRA_SCRIPTS-}"
  if [ "${1:-}" = run ] && [ -z "${CCACHE_DISABLE:-}" ] \
      && [ -f scripts/firmware_ccache.py ] \
      && [[ "$PLATFORMIO_EXTRA_SCRIPTS" != *scripts/firmware_ccache.py* ]]; then
    if ! command -v ccache >/dev/null; then
      append_platformio_extra_script "pre:scripts/install_ccache.py"
    fi
    append_platformio_extra_script "pre:scripts/firmware_ccache.py"
  fi
  local build_output_log
  local build_status
  local attempt delay fallback_kind kind url recovered_pinned_assets=' '
  local arduino3311_libs_url='https://github.com/espressif/arduino-esp32/releases/download/3.3.11/esp32-core-3.3.11-libs.tar.xz'
  local c6_platform_url='https://github.com/pioarduino/platform-espressif32/releases/download/53.03.13-1/platform-espressif32.zip'
  local c6_libs_url='https://github.com/espressif/esp32-arduino-lib-builder/releases/download/idf-release_v5.3/esp32-arduino-libs-idf-release_v5.3-489d7a2b-v1.zip'
  local iot_core_url='https://github.com/IoTThinks/powersaving-arduino-lib/releases/download/2.0.17/esp32-2.0.17.zip'
  local core3311_url='https://github.com/espressif/arduino-esp32/releases/download/3.3.11/esp32-core-3.3.11.tar.xz'
  local core313_url='https://github.com/espressif/arduino-esp32/releases/download/3.1.3/esp32-3.1.3.zip'
  local picotool_url='https://github.com/earlephilhower/pico-quick-toolchain/releases/download/5.0.0/x86_64-linux-gnu.picotool-6f6458d.260719.tar.gz'
  local pioasm_url='https://github.com/earlephilhower/pico-quick-toolchain/releases/download/5.0.0/x86_64-linux-gnu.pioasm-98a542c1.260719.tar.gz'
  local transient_pattern="PackageException: Got the unrecognized status code '(408|429|500|502|503|504)' when downloaded"
  local -a output_statuses
  # SCons can delete the environment's build directory when flags change.
  # A tee log inside that directory is then unlinked while still open, hiding
  # the size error from the measured-size fallback after PlatformIO exits.
  MESHCORE_PIO_TRANSIENT_EXHAUSTED=0
  MESHCORE_PIO_ESP32_3311_LIBS_EXHAUSTED=0
  build_output_log=$(mktemp "${TMPDIR:-/tmp}/meshcore-build-XXXXXX.log") || return 1
  attempt=1
  while :; do
    if pio "$@" 2>&1 | tee "$build_output_log"; then
      output_statuses=("${PIPESTATUS[@]}")
    else
      output_statuses=("${PIPESTATUS[@]}")
    fi
    build_status=${output_statuses[0]}
    if [ "${output_statuses[1]}" -ne 0 ]; then
      build_status=1
      break
    fi
    if [ "$build_status" -eq 0 ]; then break; fi
    if grep -Eiq \
        'will not fit in region|region .+ overflowed by|section .+ will not fit|sketch too big|program size.*is greater than maximum|exceed(s|ing).*(flash|partition|app)' \
        "$build_output_log"; then
      build_status=42
      break
    fi
    # Retry only PlatformIO's explicit transient download failures. Compiler,
    # checksum, missing-package and all other failures remain immediate.
    if ! grep -Eiq "$transient_pattern" "$build_output_log" &&
        ! pio_package_download_interrupted "$build_output_log"; then
      break
    fi
    if [ "$attempt" -eq 4 ]; then
      MESHCORE_PIO_TRANSIENT_EXHAUSTED=1
      if pio_transient_for_url "$build_output_log" "$transient_pattern" "$arduino3311_libs_url"; then
        MESHCORE_PIO_ESP32_3311_LIBS_EXHAUSTED=1
      fi
      fallback_kind=''
      for kind in platform libs iot_core core3311 core313 picotool pioasm; do
        case "$kind" in
          platform) url=$c6_platform_url ;;
          libs) url=$c6_libs_url ;;
          iot_core) url=$iot_core_url ;;
          core3311) url=$core3311_url ;;
          core313) url=$core313_url ;;
          picotool) url=$picotool_url ;;
          pioasm) url=$pioasm_url ;;
        esac
        case "$recovered_pinned_assets" in *" $kind "*) continue ;; esac
        if pio_transient_for_url "$build_output_log" "$transient_pattern" "$url"; then
          fallback_kind=$kind
          recovered_pinned_assets+="$kind "
          break
        fi
      done
      if [ -n "$fallback_kind" ]; then
        if install_esp32_c6_pinned_fallback "$fallback_kind"; then
          attempt=1
          MESHCORE_PIO_TRANSIENT_EXHAUSTED=0
          MESHCORE_PIO_ESP32_3311_LIBS_EXHAUSTED=0
          continue
        else
          build_status=$?
        fi
      fi
      break
    fi
    case "$attempt" in 1) delay=5 ;; 2) delay=15 ;; *) delay=30 ;; esac
    echo "Transient PlatformIO download failure; retrying in ${delay}s (${attempt}/3)." >&2
    sleep "$delay"
    attempt=$((attempt + 1))
  done
  rm -f -- "$build_output_log"
  return "$build_status"
}

run_nrf52_sensor_ota_pair() {
  local target
  target=$(get_nrf52_sensor_ota_pair_target "$1") || return 1
  # Dynamic locals keep the pair isolated from subsequent ESP32/Companion
  # jobs, even when the matrix caller has a different profile or logging mode.
  local ESP32_FULL_BUILD=0
  local BUILD_PROFILE_EFFECTIVE="auto"
  local REQUIRE_OTA_UPDATES=1
  local FIRMWARE_FILENAME_INFIX=""
  local FIRMWARE_OUTPUT_ENV_NAME=""
  local SKIP_DECLARED_REDUCTIONS=0
  local COMPLETE_OTA_FIRST_PASS=0
  local NRF52_OTA_SENSOR_PROFILE=""
  local full_status=0 reduced_status=0

  if [ -n "${MESHCORE_NRF52_EMBED_BOOTLOADER:-}" ] \
      && [ "${MESHCORE_NRF52_EMBEDDED_REDUCED_ONLY:-}" = "$target" ]; then
    echo "Embedded OTAFIX release profile: ${target} with Reduced sensors."
  else
    echo "Required nRF52 OTA pair: ${target}; exact target identity and storage/layout retained."
    NRF52_OTA_SENSOR_PROFILE="full"
    FIRMWARE_FILENAME_INFIX="full-ota"
    SKIP_DECLARED_REDUCTIONS=1
    COMPLETE_OTA_FIRST_PASS=1
    if build_firmware_one_profile "$target"; then
      echo "Qualified Full sensors + LoRa OTA: ${target}."
    else
      full_status=$?
      echo "QUALIFICATION FAILED: ${target}, Full sensors + LoRa OTA (status ${full_status})." >&2
    fi
  fi

  NRF52_OTA_SENSOR_PROFILE="reduced"
  FIRMWARE_FILENAME_INFIX="reduced-ota"
  SKIP_DECLARED_REDUCTIONS=0
  COMPLETE_OTA_FIRST_PASS=0
  if build_firmware_one_profile "$target"; then
    echo "Qualified Reduced sensors + LoRa OTA: ${target}."
  else
    reduced_status=$?
    echo "QUALIFICATION FAILED: ${target}, Reduced sensors + LoRa OTA (status ${reduced_status})." >&2
  fi
  if [ "$full_status" -ne 0 ] || [ "$reduced_status" -ne 0 ]; then
    echo "INCOMPLETE nRF52 OTA qualification: ${target}; all requested sensor profiles must qualify." >&2
    return 1
  fi
}

build_firmware() {
  if is_nrf52_sensor_ota_pair_target "$1"; then
    run_nrf52_sensor_ota_pair "$1"
  else
    build_firmware_one_profile "$1"
  fi
}

build_firmware_one_profile() {
  local env_name=$1
  local pio_env_name
  local env_platform
  local commit_hash
  local full_source_commit
  local firmware_build_date
  local firmware_build_epoch
  local firmware_version
  local firmware_version_string
  local firmware_filename
  local mota_target_id
  local mota_target_flag=""
  local mota_migration_target=""
  local mota_migration_flag=""
  local original_platformio_build_flags
  local original_platformio_build_unflags
  local original_platformio_build_src_filter
  local original_platformio_extra_scripts
  local had_platformio_build_flags=0
  local had_platformio_build_unflags=0
  local had_platformio_build_src_filter=0
  local had_platformio_extra_scripts=0
  local build_status
  local BUILD_RECIPE_SHA256
  local recipe_build_flags
  local completed_recipe
  local resume_recipe_status
  local resume_artifact_status
  local platformio_package_lock_fd=""
  local -a pio_run_args=()
  local -a NRF52_UF2_CHECK_ARGS=()
  local sd_profile=${MESHCORE_NRF52_SOFTDEVICE:-s140}
  local -a BUILD_CAPABILITIES=()
  local -a BUILD_REDUCTIONS=()
  local -a BUILD_EXPECTATIONS=()
  local -a BUILD_APPLICATION_EXPECTATIONS=()
  local BUILD_PROFILE_FOR_TARGET=$BUILD_PROFILE_EFFECTIVE

  # Bash functions use dynamic scoping. These locals let one target be promoted
  # to FULL without changing the profile selected for later targets in the same
  # batch.
  local inherited_esp32_full_build=$ESP32_FULL_BUILD
  local inherited_firmware_filename_infix=$FIRMWARE_FILENAME_INFIX
  local ESP32_FULL_BUILD=$inherited_esp32_full_build
  local FIRMWARE_FILENAME_INFIX=$inherited_firmware_filename_infix
  local MESHDEBUG_OVERRIDE=$MESHDEBUG_OVERRIDE
  local PACKET_LOGGING_OVERRIDE=$PACKET_LOGGING_OVERRIDE
  local MQTT_BRIDGE_OVERRIDE=$MQTT_BRIDGE_OVERRIDE
  local MQTT_DEBUG_OVERRIDE=$MQTT_DEBUG_OVERRIDE

  env_platform=$(get_platform_for_env "$env_name")
  if ! is_supported_platform "$env_platform"; then
    echo "Unsupported or unknown platform for env: $env_name"
    return 1
  fi
  if [ -n "${MESHCORE_NRF52_EMBED_BOOTLOADER:-}" ]; then
    if ! is_pinned_embedded_bootloader_release "$MESHCORE_NRF52_EMBED_BOOTLOADER" \
        || [ "$env_platform" != "NRF52_PLATFORM" ] \
        || ! { is_repeater_role_target "$env_name" || is_room_server_role_target "$env_name"; }; then
      echo "Embedded bootloader variants require an nRF52 Repeater or Room and a pinned OTAFIX release." >&2
      return 1
    fi
  fi
  pio_env_name=$(get_pio_build_env "$env_name")
  if { [ "$COMPLETE_OTA_FIRST_PASS" = "1" ] \
       || [ -n "${NRF52_OTA_SENSOR_PROFILE:-}" ]; } \
      && [ -n "${PIO_ENV_COMPLETE_OTA_BASE_BY_NAME[$env_name]+x}" ]; then
    pio_env_name=${PIO_ENV_COMPLETE_OTA_BASE_BY_NAME[$env_name]}
    echo "Sensor OTA profile uses feature-rich base environment ${pio_env_name} with stable target identity ${env_name}."
  fi

  # Every ordinary ESP32 bulk image uses Full. Changing an installed app
  # layout still requires its reviewed expander/merged image first; it never
  # authorizes app-only OTA across partition boundaries. Explicit direct
  # standard requests remain installation/recovery developer tools.
  if [ "$ESP32_FULL_BUILD" != "1" ] \
      && [ "$BUILD_PROFILE_FOR_TARGET" = "standard" ] \
      && [ "${BATCH_BUILD_MODE:-0}" = "1" ] \
      && [ "${BUILD_PROFILE_EXPLICIT:-0}" != "1" ] \
      && ! is_companion_radio_full_target "$env_name" \
      && is_esp32_full_release_build_target "$env_name"; then
    ESP32_FULL_BUILD=1
    if ! is_companion_radio_full_target "$env_name"; then
      MESHDEBUG_OVERRIDE="off"
      PACKET_LOGGING_OVERRIDE="on"
      MQTT_BRIDGE_OVERRIDE="off"
      MQTT_DEBUG_OVERRIDE="off"
      FIRMWARE_FILENAME_INFIX="full-logging"
    fi
    echo "Promoting ${env_name} to its canonical exact-identity FULL release image."
  fi

  if [ "$ESP32_FULL_BUILD" != "1" ] \
      && requires_esp32_full_cli_profile "$env_name"; then
    if [ "$BUILD_PROFILE_EXPLICIT" = "1" ] \
        && [ "${BUILD_PROFILE_OVERRIDE,,}" = "standard" ]; then
      echo "Target ${env_name} requires the expanded FULL profile to retain its complete CLI; refusing an explicit standard build."
      return 1
    fi
    ESP32_FULL_BUILD=1
    if [ "$FIRMWARE_FILENAME_INFIX" = "logging" ]; then
      FIRMWARE_FILENAME_INFIX="full-logging"
    else
      FIRMWARE_FILENAME_INFIX="full"
    fi
    echo "Promoting ${env_name} to FULL so the complete CLI is retained."
  fi

  if [ "$ESP32_FULL_BUILD" = "1" ] \
      && is_esp32_canonical_full_release_target "$env_name"; then
    exact_identity_full_pio_env=$(get_exact_identity_full_pio_env "$env_name")
    if [ "$exact_identity_full_pio_env" != "$pio_env_name" ]; then
      if is_esp32_partition_migration_full_target "$env_name"; then
        echo "Partition-migration FULL ${env_name} retains its mOTA identity while compiling observer feature base ${exact_identity_full_pio_env}."
      else
        echo "FULL ${env_name} retains its mOTA identity while compiling observer feature base ${exact_identity_full_pio_env}."
      fi
      pio_env_name=$exact_identity_full_pio_env
    fi
  fi

  if [ "$ESP32_FULL_BUILD" = "1" ] \
      || is_companion_radio_full_target "$env_name"; then
    BUILD_PROFILE_FOR_TARGET="full"
  fi

  if [ "$ESP32_FULL_BUILD" = "1" ]; then
    mota_migration_target=$(get_exact_identity_full_migration_target "$env_name") || mota_migration_target=""
    if [ -n "$mota_migration_target" ]; then
      local mota_migration_target_id
      mota_migration_target_id=$(python3 -c "import hashlib,sys;print('0x%08x'%int.from_bytes(hashlib.sha256(sys.argv[1].encode()).digest()[:4],'little'))" "$mota_migration_target" 2>/dev/null || echo "")
      if [ -n "$mota_migration_target_id" ]; then
        mota_migration_flag=" -DMOTA_MIGRATION_TARGET_ID=${mota_migration_target_id}"
        echo "Legacy FULL ${env_name} will accept successor mOTA target ${mota_migration_target}."
      fi
    fi
  fi
  configure_unified_full_infrastructure_output "$pio_env_name"
  echo "Effective feature profile for ${env_name}: ${BUILD_PROFILE_FOR_TARGET}"

  # Publication tools bind artifacts to an explicit eight-character prefix
  # of the full source commit. Git's adaptive --short length can grow (or be
  # configured differently), which otherwise makes valid releases look stale.
  full_source_commit=$(git rev-parse HEAD) || return 1
  commit_hash=${full_source_commit:0:8}
  firmware_build_date=$(date -u '+%d-%b-%Y')
  firmware_build_epoch=$(date -u '+%s')
  firmware_version=${FIRMWARE_VERSION:-}

  if [ -z "$firmware_version" ]; then
    if [ "$BATCH_BUILD_MODE" -eq 1 ]; then
      firmware_version=$(derive_default_firmware_version "$env_name")
    else
      prompt_for_firmware_version "$env_name" firmware_version
    fi
    echo "FIRMWARE_VERSION not set, using derived default for ${env_name}: ${firmware_version}"
  fi

  firmware_version_string=$(get_firmware_version_string \
    "$env_name" "$firmware_version" "$commit_hash")
  if [ "$STM32_FHSS_ONLY" = 1 ]; then
    FIRMWARE_FILENAME_INFIX="fhss"
  fi
  firmware_filename=$(get_firmware_filename \
    "${FIRMWARE_OUTPUT_ENV_NAME:-$env_name}" "$firmware_version_string")

  # SD06 already defines the fixed ID shared by receiver and loader.
  # Other OTA targets use the environment hash from motalib.target_id_for_env().
  if is_lora_ota_build "$env_name" && [[ "$env_name" != *_repeater_sd06 ]]; then
    mota_target_id=$(python3 -c "import hashlib,sys;print('0x%08x'%int.from_bytes(hashlib.sha256(sys.argv[1].encode()).digest()[:4],'little'))" "$env_name" 2>/dev/null || echo "")
    if [ -n "$mota_target_id" ]; then
      mota_target_flag=" -DMOTA_TARGET_ID=${mota_target_id}"
    fi
  fi

  # Fork CI hooks (consumed by .github/workflows/build-observer*-firmwares.yml).
  # Tag the embedded version and observer filenames with the workflow's channel
  # and published-build counter. Other target filenames retain their fork form.
  # OTA_VARIANT is the env name - it selects the slim per-variant manifest
  # (<OTA_MANIFEST_BASE>/<OTA_VARIANT>.json) that the observer pull-OTA fetches.
  local embedded_version_string
  embedded_version_string=$(get_firmware_version_string \
    "$env_name" "$firmware_version" "$commit_hash" embedded)

  declare_full_logging_application_contract "$env_name"
  if [ "${PLATFORMIO_BUILD_FLAGS+x}" ]; then
    had_platformio_build_flags=1
    original_platformio_build_flags=$PLATFORMIO_BUILD_FLAGS
  else
    original_platformio_build_flags=""
  fi
  if [ "${PLATFORMIO_BUILD_UNFLAGS+x}" ]; then
    had_platformio_build_unflags=1
    original_platformio_build_unflags=$PLATFORMIO_BUILD_UNFLAGS
  else
    original_platformio_build_unflags=""
  fi
  if [ "${PLATFORMIO_BUILD_SRC_FILTER+x}" ]; then
    had_platformio_build_src_filter=1
    original_platformio_build_src_filter=$PLATFORMIO_BUILD_SRC_FILTER
  else
    original_platformio_build_src_filter=""
  fi
  if [ "${PLATFORMIO_EXTRA_SCRIPTS+x}" ]; then
    had_platformio_extra_scripts=1
    original_platformio_extra_scripts=$PLATFORMIO_EXTRA_SCRIPTS
  else
    original_platformio_extra_scripts=""
  fi

  # Scope the ambient values and their export attributes to this target. In
  # particular, a resume skip/conflict must not leak its computed profile into
  # the next target or convert an unset/unexported caller variable to exported.
  local PLATFORMIO_BUILD_FLAGS="$original_platformio_build_flags"
  local PLATFORMIO_BUILD_UNFLAGS="$original_platformio_build_unflags"
  local PLATFORMIO_BUILD_SRC_FILTER="$original_platformio_build_src_filter"
  local PLATFORMIO_EXTRA_SCRIPTS="$original_platformio_extra_scripts"
  local MESHCORE_ESP32_FULL_BUILD="${MESHCORE_ESP32_FULL_BUILD-}"
  local MESHCORE_REQUIRE_PACKET_LOGGING="${MESHCORE_REQUIRE_PACKET_LOGGING-}"
  local MESHCORE_COMPANION_RADIO_FULL="${MESHCORE_COMPANION_RADIO_FULL-}"
  local MESHCORE_ESP32_FULL_PARTITION_TABLE="${MESHCORE_ESP32_FULL_PARTITION_TABLE-}"
  local MESHCORE_NRF52_INTERNAL_BOOTLOADER_UPDATE="${MESHCORE_NRF52_INTERNAL_BOOTLOADER_UPDATE-}"
  local MESHCORE_FORCE_LORA_OTA="${MESHCORE_FORCE_LORA_OTA-}"

  # Only builder-generated wall-clock stamps are excluded from the recipe.
  # User-supplied flags remain verbatim, including any timestamp definitions.
  export PLATFORMIO_BUILD_FLAGS="${original_platformio_build_flags} -DFIRMWARE_VERSION='\"${embedded_version_string}\"' -DOTA_VARIANT='\"${env_name}\"'${mota_target_flag}${mota_migration_flag}"
  apply_observer_ota_channel_flags "$env_name"
  disable_debug_flags "$env_name"
  apply_debug_overrides "$env_name"
  apply_mqtt_bridge_override "$env_name"
  disable_usb_logging_for_mqtt "$env_name"
  apply_merged_standard_usb_logging_profile "$env_name"
  apply_lora_ota_override "$env_name"
  apply_logical_ota_tuning_flags "$env_name" "$pio_env_name"
  apply_companion_radio_full_profile "$env_name" "$pio_env_name"
  apply_lora_ota_flag_order_fix "$env_name" "$pio_env_name"
  apply_nrf52_lora_ota_build_recipe "$env_name" "$pio_env_name"
  apply_esp32_lora_ota_size_profile "$env_name"
  apply_esp32_constrained_companion_size_profile "$env_name"
  apply_esp32_full_size_profile "$env_name"
  apply_esp32_iram_advert_storage_profile "$env_name"
  apply_esp32_full_shared_bridge_profile "$pio_env_name" "$env_name"
  apply_esp32_full_async_tcp_profile "$env_name"
  if [ "$env_platform" = ESP32_PLATFORM ]; then
    apply_esp32_fhss_size_profile "$env_name"
  fi
  apply_repeater_neighbor_capacity "$env_name"
  apply_stm32_companion_size_profile "$env_name"
  apply_nrf52_size_profile "$env_name"
  apply_lora_ota_no_external_sensors_profile "$env_name"
  apply_rak_full_size_profile "$env_name"
  apply_nrf52_ota_repeater_check "$env_name"
  if [[ "$env_platform" == NRF52_PLATFORM && "${sd_profile,,}" == s113 ]]; then
    # All package validators inspect firmware.* in a single build directory.
    # Keep the experimental app and its reports separate from S140.
    local PIO_BUILD_DIR_OVERRIDE="${PIO_BUILD_DIR_OVERRIDE:-${PLATFORMIO_BUILD_DIR:-.pio/build}}/s113"
    local -x PLATFORMIO_BUILD_DIR="$PIO_BUILD_DIR_OVERRIDE"
    firmware_filename+="-s113"
    NRF52_UF2_CHECK_ARGS+=(--s113)
  fi
  apply_rak4631_rak15002_sd_store_profile "$env_name"
  apply_radio_overrides "$env_name"
  apply_firmware_profile_overrides "$pio_env_name"
  # Full LoRa images retain their normal role while a connected host uses
  # an explicitly enabled raw radio2 KISS session. Reduced profiles omit it.
  if [ "$BUILD_PROFILE_FOR_TARGET" = "full" ] \
      || { [ "$env_platform" = "NRF52_PLATFORM" ] \
        && [ "${NRF52_OTA_SENSOR_PROFILE:-}" = "full" ] \
        && is_nrf52_sensor_ota_pair_target "$env_name"; }; then
    case "$env_platform" in
      ESP32_PLATFORM|NRF52_PLATFORM)
        if ! is_kiss_modem_target "$env_name"; then
          export PLATFORMIO_BUILD_FLAGS="${PLATFORMIO_BUILD_FLAGS} -DMESH_ENABLE_HOST_KISS=1"
        fi
        ;;
    esac
  fi
  declare_build_capability_contract "$env_name" "$env_platform"

  if [ "$ESP32_FULL_BUILD" = "1" ] || is_esp32_companion_radio_full_target "$env_name"; then
    export MESHCORE_ESP32_FULL_BUILD=1
    if requires_full_usb_packet_logging "$env_name"; then
      export MESHCORE_REQUIRE_PACKET_LOGGING=1
    else
      unset MESHCORE_REQUIRE_PACKET_LOGGING
    fi
    if is_esp32_companion_radio_full_target "$env_name"; then
      export MESHCORE_COMPANION_RADIO_FULL=1
    else
      unset MESHCORE_COMPANION_RADIO_FULL
    fi
    if ! pio_env_option_contains "$pio_env_name" extra_scripts \
        "scripts/esp32_full_partition.py"; then
      append_platformio_extra_script "pre:scripts/esp32_full_partition.py"
    fi
    # Some board recipes replace esp32_base.extra_scripts. Keep the final
    # infrastructure object-size policy in those exact Full environments too.
    if ! pio_env_option_contains "$pio_env_name" extra_scripts \
        "scripts/esp32_full_size.py"; then
      append_platformio_extra_script "pre:scripts/esp32_full_size.py"
    fi
    if ! pio_env_option_contains "$pio_env_name" extra_scripts \
        "scripts/generate_room_web_html.py"; then
      append_platformio_extra_script "pre:scripts/generate_room_web_html.py"
    fi
    # PlatformIO appends PLATFORMIO_BUILD_FLAGS while resolving every extends
    # layer. Deep ESP32 Full profiles can therefore exceed Windows' process
    # command-line limit before GCC can launch cc1plus. Compact repeated macro
    # flags and Windows include paths after all profiles are resolved.
    if ! pio_env_option_contains "$pio_env_name" extra_scripts \
        "scripts/deduplicate_full_build_flags.py"; then
      append_platformio_extra_script \
        "pre:scripts/deduplicate_full_build_flags.py"
    fi
  else
    unset MESHCORE_ESP32_FULL_BUILD
    unset MESHCORE_REQUIRE_PACKET_LOGGING
    unset MESHCORE_COMPANION_RADIO_FULL
  fi

  # Keep the reviewed scan SDK fix when a target overrides extra_scripts.
  ensure_esp32_wifi_scan_fix "$env_platform" "$pio_env_name"

  if [ "$env_platform" = "ESP32_PLATFORM" ] \
      && ! pio_env_option_contains "$pio_env_name" extra_scripts \
          "scripts/check_esp32_dram.py"; then
    append_platformio_extra_script "post:scripts/check_esp32_dram.py"
  fi

  # Variant-specific extra_scripts can replace their platform base. Every
  # release path, including Option 3 and direct target builds, must be gated.
  if ! pio_env_option_contains "$pio_env_name" extra_scripts \
      "scripts/check_firmware_ram.py"; then
    append_platformio_extra_script "post:scripts/check_firmware_ram.py"
  fi

  # Installer-capable infrastructure pairs must compile the same application.
  # The two standalone-only Full profiles have no corresponding installer.
  local -x MESHCORE_NRF52_INSTALLER_APP=0
  if [ "$env_platform" = NRF52_PLATFORM ] && [ "${sd_profile,,}" = s140 ] \
      && uses_nrf52_installer_format \
      && { is_repeater_role_target "$env_name" || is_room_server_role_target "$env_name"; }; then
    case "${env_name}:${NRF52_OTA_SENSOR_PROFILE:-}" in
      RAK_4631_repeater_unified_lora_ota:full|RAK_4631_repeater_lora_ota_no_external_sensors:full) ;;
      *) MESHCORE_NRF52_INSTALLER_APP=1 ;;
    esac
  fi
  if [ "$MESHCORE_NRF52_INSTALLER_APP" = 1 ] || [ -n "${MESHCORE_NRF52_EMBED_BOOTLOADER:-}" ]; then
    if ! pio_env_option_contains "$pio_env_name" extra_scripts "scripts/nrf52_embedded_bootloader_pio.py"; then
      append_platformio_extra_script "pre:scripts/nrf52_embedded_bootloader_pio.py"
    fi
    if uses_nrf52_installer_format; then
      # Separate builds may run on different days. Use a common source epoch
      # for the version fields and compiler date/time macros in both images.
      firmware_build_epoch=$(git show -s --format=%ct "$full_source_commit") || return 1
      firmware_build_date=$(LC_ALL=C TZ=UTC git show -s --format=%cd --date=format-local:%d-%b-%Y "$full_source_commit") || return 1
      local -x SOURCE_DATE_EPOCH="$firmware_build_epoch"
    fi
  fi

  # Observer's reduced TLS archive is an input to its release recipe. Scope
  # the default to this target so a later non-observer build is unaffected.
  if [[ "$env_name" == *observer* ]]; then
    scripts/fetch_mbedtls_4k.sh --all || return $?
    local MESHCORE_REDUCED_TLS="${MESHCORE_REDUCED_TLS-auto}"
    export MESHCORE_REDUCED_TLS
  fi

  recipe_build_flags=$PLATFORMIO_BUILD_FLAGS
  BUILD_RECIPE_SHA256=$(compute_build_recipe_digest "$env_name" "$env_platform" \
    "$pio_env_name" "$embedded_version_string" "$original_platformio_build_flags" \
    "$full_source_commit") || return 1
  if [ "$RESUME_BUILD_OUTPUT" == "1" ]; then
    if python3 scripts/firmware_build_recipe.py occupied "${OUTPUT_DIR}/${firmware_filename}"; then
      # Keep the recipe-first short circuit while distinguishing its failure
      # from the packaged artifact/capability/RAM gate. Report only exit codes;
      # build inputs and raw manifests can contain private settings.
      resume_artifact_status=not-run
      if python3 scripts/firmware_build_recipe.py matches \
          "${OUTPUT_DIR}/${firmware_filename}.capabilities.json" "$BUILD_RECIPE_SHA256" \
          >/dev/null 2>&1; then
        resume_recipe_status=0
        if build_artifacts_exist "$env_name" "$env_platform" "$firmware_filename" \
            >/dev/null 2>&1; then
          echo "Skipping ${env_name}; matching recipe and qualified artifacts found for ${firmware_filename}."
          return 0
        else
          resume_artifact_status=$?
        fi
      else
        resume_recipe_status=$?
      fi
      printf 'Resume qualification gates: recipe_exit=%s; artifact_capability_ram_exit=%s.\n' \
        "$resume_recipe_status" "$resume_artifact_status" >&2
      echo "Cannot resume ${firmware_filename}: existing package has a missing/different recipe or failed qualification." >&2
      echo "Existing files were preserved. Use a fresh OUTPUT_DIR or a different --firmware-version." >&2
      return 1
    elif [ "$?" -ne 1 ]; then
      echo "Cannot inspect the existing package safely; refusing to build over OUTPUT_DIR." >&2
      return 1
    fi
  fi

  export PLATFORMIO_BUILD_FLAGS="${recipe_build_flags} -DFIRMWARE_BUILD_DATE='\"${firmware_build_date}\"' -DFIRMWARE_BUILD_EPOCH=${firmware_build_epoch}"
  print_build_flags "$pio_env_name" "$env_name"
  build_status=0
  if [ "$env_platform" = "ESP32_PLATFORM" ] && [ -z "$WINDOWS_BUILD_LOCK_PID" ]; then
    # Official ESP32 and pioarduino builds share global package names even
    # though they require incompatible Arduino cores. Hold the lock through
    # dependency selection and compilation so parallel profile workers cannot
    # replace a framework while another ESP32 target is using it.
    mkdir -p -- ".pio"
    build_status=$?
    if [ "$build_status" -eq 0 ]; then
      exec {platformio_package_lock_fd}>".pio/esp32-platformio-packages.lock"
      build_status=$?
    fi
    if [ "$build_status" -eq 0 ]; then
      flock "$platformio_package_lock_fd"
      build_status=$?
    fi
  fi
  if [ "$build_status" -eq 0 ]; then
    prepare_esp32_arduino3_framework "$env_name" "$pio_env_name"
    build_status=$?
  fi
  pio_run_args=(run -e "$pio_env_name")
  if [[ "${PIO_BUILD_JOBS_OVERRIDE:-}" =~ ^[1-9][0-9]*$ ]]; then
    pio_run_args+=(-j "$PIO_BUILD_JOBS_OVERRIDE")
  fi
  if [ "$env_platform" = "ESP32_PLATFORM" ]; then
    # The custom mergebin target depends on firmware.bin, so it compiles and
    # merges in one SCons invocation instead of paying startup twice.
    pio_run_args+=(-t mergebin)
  fi
  if [ "$build_status" -eq 0 ]; then
    run_pio_with_size_detection "${pio_run_args[@]}"
    build_status=$?
  fi
  if [ "$build_status" -eq 0 ]; then
    completed_recipe=$(PLATFORMIO_BUILD_FLAGS="$recipe_build_flags" \
      compute_build_recipe_digest "$env_name" "$env_platform" "$pio_env_name" \
      "$embedded_version_string" "$original_platformio_build_flags" \
      "$full_source_commit") || build_status=1
    if [ "$build_status" -eq 0 ] && [ "$completed_recipe" != "$BUILD_RECIPE_SHA256" ]; then
      echo "Source or build inputs changed during compilation; refusing to publish this package." >&2
      build_status=1
    fi
  fi
  if [ "$build_status" -eq 0 ]; then
    collect_build_artifacts "$env_name" "$env_platform" "$pio_env_name" "$firmware_filename"
    build_status=$?
  fi
  if [ -n "$platformio_package_lock_fd" ]; then
    flock -u "$platformio_package_lock_fd"
    exec {platformio_package_lock_fd}>&-
  fi

  restore_platformio_build_flags "$had_platformio_build_flags" "$original_platformio_build_flags"
  unset MESHCORE_ESP32_FULL_BUILD
  unset MESHCORE_REQUIRE_PACKET_LOGGING
  unset MESHCORE_COMPANION_RADIO_FULL
  unset MESHCORE_ESP32_FULL_PARTITION_TABLE
  unset MESHCORE_NRF52_INTERNAL_BOOTLOADER_UPDATE
  unset MESHCORE_FORCE_LORA_OTA
  if [ "$had_platformio_build_unflags" -eq 1 ]; then
    export PLATFORMIO_BUILD_UNFLAGS="$original_platformio_build_unflags"
  else
    unset PLATFORMIO_BUILD_UNFLAGS
  fi
  if [ "$had_platformio_build_src_filter" -eq 1 ]; then
    export PLATFORMIO_BUILD_SRC_FILTER="$original_platformio_build_src_filter"
  else
    unset PLATFORMIO_BUILD_SRC_FILTER
  fi
  if [ "$had_platformio_extra_scripts" -eq 1 ]; then
    export PLATFORMIO_EXTRA_SCRIPTS="$original_platformio_extra_scripts"
  else
    unset PLATFORMIO_EXTRA_SCRIPTS
  fi
  return "$build_status"
}

resolve_matching_firmwares() {
  local envs

  mapfile -t envs < <(get_pio_envs_containing_string "$1")
  if [ ${#envs[@]} -gt 0 ]; then
    printf '%s\n' "${envs[@]}"
  fi
}

resolve_all_firmwares() {
  local env_name

  while IFS= read -r env_name; do
    if ! is_redundant_bulk_build_target "$env_name"; then
      printf '%s\n' "$env_name"
    fi
  done < <(get_supported_pio_envs)
}

is_legacy_companion_power_saving_target() {
  case "${1,,}" in
    *companion_radio_*_ps|*companion_radio_*_ps_*)
      return 0
      ;;
  esac
  return 1
}

is_legacy_companion_femoff_target() {
  case "${1,,}" in
    *companion_radio_*_femoff)
      return 0
      ;;
  esac
  return 1
}

is_legacy_radio_gain_profile_target() {
  # The Station G2 name only selects the persisted SX126x boosted-RX default;
  # the Station G3 name changes only ADVERT_NAME. The ordinary target supports
  # `set radio.rxgain on|off`, so neither needs a separate release artifact.
  case "${1,,}" in
    station_g2_logging_*|station_g3_esp32_logging_*)
      return 0
      ;;
  esac
  return 1
}

is_exact_companion_recipe_alias_target() {
  # These two Heltec V4 aliases extend the unsuffixed target without changing
  # any effective PlatformIO option. Other _femon names have no unsuffixed
  # target and therefore remain the canonical recipe for that hardware.
  case "${1,,}" in
    heltec_v4_companion_radio_usb_femon|heltec_v4_companion_radio_ble_femon)
      return 0
      ;;
  esac
  return 1
}

get_nrf52_full_companion_replacement() {
  local env_name=$1
  local full_env=""

  [ "${PIO_ENV_PLATFORM_BY_NAME[$env_name]:-}" = "NRF52_PLATFORM" ] || return 1
  case "${env_name,,}" in
    *companion_radio_usb*)
      full_env=${env_name/companion_radio_usb/companion_radio_full}
      ;;
    *companion_radio_ble*)
      full_env=${env_name/companion_radio_ble/companion_radio_full}
      ;;
    *companion_radio_ethernet*)
      full_env=${env_name/companion_radio_ethernet/companion_radio_full}
      ;;
    *)
      return 1
      ;;
  esac

  [ "${PIO_ENV_PLATFORM_BY_NAME[$full_env]:-}" = "NRF52_PLATFORM" ] || return 1
  printf '%s\n' "$full_env"
}

get_esp32_full_companion_replacement() {
  local source_env=$1
  local env_name=${source_env,,}
  local full_env=""

  [ "${PIO_ENV_PLATFORM_BY_NAME[$1]:-}" = "ESP32_PLATFORM" ] || return 1
  case "$env_name" in
    heltec_v3_companion_radio_wifi_mqtt|\
    heltec_v4_companion_radio_wifi_mqtt_femon|\
    heltec_v4_3_companion_radio_wifi_mqtt_femoff) ;;
    *companion_radio_wifi_mqtt*) return 1 ;;
    *companion_radio_usb*|*companion_radio_ble*|*companion_radio_wifi*|\
    *companion_radio_serial*|*companion_radio_ethernet*|*comp_radio_usb*|\
    heltec_e290_companion_ble|heltec_e290_companion_usb|\
    heltec_e290_companion_usb_ble) ;;
    *) return 1 ;;
  esac

  # Full Companion includes USB, BLE, and ordinary WiFi Companion. Map legacy
  # FEM-default aliases to the one runtime-configurable image for each physical
  # V4 display/radio layout. Unified display consolidation below omits the
  # older TFT/expansion aliases only when the canonical driver is configured.
  # Their exact recipes remain available for deployed update identities.
  case "$env_name" in
    heltec_v3_companion_radio_wifi_mqtt)
      full_env=Heltec_v3_companion_radio_full
      ;;
    generic_espnow_comp_radio_*)
      full_env=Generic_ESPNOW_companion_radio_full
      ;;
    heltec_e290_companion_*)
      full_env=Heltec_E290_companion_radio_full
      ;;
    heltec_t190_companion_radio_*)
      full_env=Heltec_T190_companion_radio_full_
      ;;
    sensecapindicator-espnow_comp_radio_*)
      full_env=SenseCapIndicator-ESPNow_companion_radio_full
      ;;
    sensecapindicator-lora-n16r2_comp_radio_*)
      full_env=SenseCapIndicator-LoRa-N16R2_companion_radio_full
      ;;
    sensecapindicator-lora_comp_radio_*)
      full_env=SenseCapIndicator-LoRa_companion_radio_full
      ;;
    heltec_v4_3_expansionkit_tft_companion_radio_*|\
    heltec_v4_expansionkit_tft_companion_radio_*)
      full_env=heltec_v4_expansionkit_tft_companion_radio_full_femon
      ;;
    heltec_v4_r8_tft_companion_radio_*)
      full_env=heltec_v4_r8_tft_companion_radio_full
      ;;
    heltec_v4_r8_companion_radio_*)
      full_env=heltec_v4_r8_companion_radio_full
      ;;
    heltec_v4_3_tft_companion_radio_*|heltec_v4_tft_companion_radio_*)
      full_env=heltec_v4_tft_companion_radio_full_femon
      ;;
    heltec_v4_3_companion_radio_*|heltec_v4_companion_radio_*)
      full_env=heltec_v4_2_v4_3_companion_radio_full_femon
      ;;
    *)
      case "$env_name" in
        *companion_radio_usb*)
          full_env=${source_env/companion_radio_usb/companion_radio_full}
          ;;
        *companion_radio_ble*)
          full_env=${source_env/companion_radio_ble/companion_radio_full}
          ;;
        *companion_radio_wifi*)
          full_env=${source_env/companion_radio_wifi/companion_radio_full}
          ;;
        *companion_radio_serial*)
          full_env=${source_env/companion_radio_serial/companion_radio_full}
          ;;
        *companion_radio_ethernet*)
          full_env=${source_env/companion_radio_ethernet/companion_radio_full}
          ;;
        *)
          return 1
          ;;
      esac
      ;;
  esac

  is_esp32_companion_radio_full_target "$full_env" || return 1
  printf '%s\n' "$full_env"
}

get_full_companion_replacement() {
  get_nrf52_full_companion_replacement "$1" 2>/dev/null \
    || get_esp32_full_companion_replacement "$1"
}

get_terminal_chat_full_companion_replacement() {
  local source_env=$1
  local env_name=${source_env,,}
  local full_env=""

  case "${PIO_ENV_PLATFORM_BY_NAME[$source_env]:-}" in
    ESP32_PLATFORM|NRF52_PLATFORM) ;;
    *) return 1 ;;
  esac

  # Most Terminal Chat and Full Companion targets share an exact hardware
  # prefix. These exceptions use the canonical runtime-configurable Full name
  # instead of the older revision/FEM-specific spelling.
  case "$env_name" in
    heltec_v4_terminal_chat)
      full_env=heltec_v4_2_v4_3_companion_radio_full_femon
      ;;
    heltec_v4_tft_terminal_chat)
      full_env=heltec_v4_tft_companion_radio_full_femon
      ;;
    heltec_tracker_v2_terminal_chat)
      full_env=heltec_tracker_v2_companion_radio_full_femon
      ;;
    *terminal_chat*)
      full_env=${source_env/terminal_chat/companion_radio_full}
      ;;
    *)
      return 1
      ;;
  esac

  is_companion_radio_full_target "$full_env" || return 1
  printf '%s\n' "$full_env"
}

get_terminal_chat_usb_companion_replacement() {
  local source_env=$1
  local env_name=${source_env,,}
  local usb_env=""

  case "$env_name" in
    generic_espnow_terminal_chat)
      usb_env=Generic_ESPNOW_comp_radio_usb
      ;;
    *terminal_chat*)
      usb_env=${source_env/terminal_chat/companion_radio_usb}
      ;;
    *)
      return 1
      ;;
  esac

  [ -n "${PIO_ENV_PLATFORM_BY_NAME[$usb_env]+x}" ] || return 1
  [ "${PIO_ENV_PLATFORM_BY_NAME[$usb_env]:-}" = "${PIO_ENV_PLATFORM_BY_NAME[$source_env]:-}" ] \
    || return 1
  [ "${PIO_ENV_BOARD_BY_NAME[$usb_env]:-}" = "${PIO_ENV_BOARD_BY_NAME[$source_env]:-}" ] \
    || return 1
  printf '%s\n' "$usb_env"
}

get_terminal_chat_companion_replacement() {
  get_terminal_chat_full_companion_replacement "$1" 2>/dev/null \
    || get_terminal_chat_usb_companion_replacement "$1"
}

get_combined_usb_ble_companion_replacement() {
  case "${1,,}" in
    heltec_e290_companion_ble|heltec_e290_companion_usb)
      printf '%s\n' Heltec_E290_companion_usb_ble
      ;;
    heltec_t190_companion_radio_ble_|heltec_t190_companion_radio_usb_)
      printf '%s\n' Heltec_T190_companion_radio_usb_ble_
      ;;
    *)
      return 1
      ;;
  esac
}

get_unified_meshtower_repeater_replacement() {
  case "${1,,}" in
    heltec_tower_v2_repeater|heltec_tower_v2_repeater_lora_ota_no_external_sensors)
      printf '%s\n' Heltec_tower_v2_sdcard_repeater_lora_ota_no_external_sensors
      ;;
    *)
      return 1
      ;;
  esac
}

get_merged_rs232_repeater_replacement() {
  case "${1,,}" in
    heltec_t096_repeater_bridge_rs232)
      printf '%s\n' Heltec_t096_repeater
      ;;
    heltec_t096_repeater_bridge_rs232_lora_ota_no_external_sensors)
      printf '%s\n' Heltec_t096_repeater_lora_ota_no_external_sensors
      ;;
    rak_4631_repeater_bridge_rs232_serial1_lora_ota_no_external_sensors|\
    rak_4631_repeater_bridge_rs232_serial2_lora_ota_no_external_sensors)
      printf '%s\n' RAK_4631_repeater_lora_ota_no_external_sensors
      ;;
    rak_4631_repeater_bridge_rs232_serial1|\
    rak_4631_repeater_bridge_rs232_serial2)
      printf '%s\n' RAK_4631_repeater
      ;;
    promicro_repeater_bridge_rs232_serial1)
      printf '%s\n' ProMicro_repeater
      ;;
    heltec_t114_without_display_repeater_bridge_rs232)
      printf '%s\n' Heltec_t114_without_display_repeater
      ;;
    heltec_t114_repeater_bridge_rs232)
      printf '%s\n' Heltec_t114_repeater
      ;;
    rak_3112_repeater_bridge_rs232)
      printf '%s\n' RAK_3112_repeater
      ;;
    rak_11310_repeater_bridge_rs232)
      printf '%s\n' RAK_11310_repeater
      ;;
    waveshare_rp2040_lora_repeater_bridge_rs232)
      printf '%s\n' waveshare_rp2040_lora_repeater
      ;;
    solarxiao_30s_repeater_bridge_rs232)
      printf '%s\n' solarxiao_30S_repeater
      ;;
    solarxiao_33s_repeater_bridge_rs232)
      printf '%s\n' solarxiao_33S_repeater
      ;;
    xiao_nrf52_repeater_bridge_rs232|xiao_nrf52_repeater_bridge_rs232_lora_ota_no_external_sensors)
      printf '%s\n' Xiao_nrf52_repeater
      ;;
    heltec_v3_repeater_bridge_rs232)
      printf '%s\n' Heltec_v3_repeater
      ;;
    heltec_wsl3_repeater_bridge_rs232)
      printf '%s\n' Heltec_WSL3_repeater
      ;;
    mke_s3_repeater_bridge_rs232)
      printf '%s\n' MKE_s3_repeater
      ;;
    lilygo_tlora_v2_1_1_6_repeater_bridge_rs232)
      printf '%s\n' LilyGo_TLora_V2_1_1_6_repeater
      ;;
    *)
      # Wio-E5 intentionally remains separate: its normal image has only 916
      # bytes free, and the measured combined image exceeds its 240 KiB app
      # partition by 2,192 bytes unless the normal USB/MQTT host CLI is removed.
      return 1
      ;;
  esac
}

is_firmware_role_replaced_by_canonical_artifact() {
  get_unified_meshtower_repeater_replacement "$1" >/dev/null \
    || get_full_companion_replacement "$1" >/dev/null 2>&1 \
    || get_terminal_chat_companion_replacement "$1" >/dev/null \
    || get_combined_usb_ble_companion_replacement "$1" >/dev/null \
    || get_merged_rs232_repeater_replacement "$1" >/dev/null \
    || get_merged_espnow_repeater_replacement "$1" >/dev/null
}

get_merged_espnow_repeater_replacement() {
  local target=$1
  local base=${target%_}
  local candidate
  [[ "${base,,}" == *_repeater_bridge_espnow ]] || return 1
  base=${base%_bridge_espnow}
  # Match resolved exact hardware, including older capitalized roles and
  # trailing underscores. Do not fold different radios, displays or storage.
  for candidate in "$base" "${base}_" "${!PIO_ENV_PLATFORM_BY_NAME[@]}"; do
    [ "${candidate,,}" = "${base,,}" ] \
      || [ "${candidate,,}" = "${base,,}_" ] || continue
    supports_esp32_full_shared_espnow "$candidate" || continue
    [ -n "${PIO_ENV_BOARD_BY_NAME[$target]:-}" ] \
      && [ "${PIO_ENV_BOARD_BY_NAME[$target]}" = "${PIO_ENV_BOARD_BY_NAME[$candidate]:-}" ] || continue
    printf '%s\n' "$candidate"
    return 0
  done
  return 1
}

is_runtime_setting_alias_target() {
  # Physical-slot selection is now runtime/automatic on Station G3. Retain
  # exact R2 environment names for explicit historical builds, not duplicate
  # ordinary releases. This does not rewrite their deployed OTA identities.
  if get_station_g3_shared_slot_replacement "$1" >/dev/null; then
    return 0
  fi
  if get_t114_display_replacement "$1" >/dev/null; then
    return 0
  fi
  if get_consolidated_hardware_replacement "$1" >/dev/null; then
    return 0
  fi
  if is_legacy_companion_power_saving_target "$1" \
      || is_legacy_companion_femoff_target "$1" \
      || is_legacy_radio_gain_profile_target "$1" \
      || is_exact_companion_recipe_alias_target "$1"; then
    return 0
  fi
  case "${1,,}" in
    ikoka_handheld_nrf_e22_30dbm_096_rotated_companion_radio_full)
      return 0
      ;;
  esac
  return 1
}

get_consolidated_hardware_replacement() {
  # Configuration proves the new implementation is selected before omitting
  # an ordinary build. Packaging independently requires its executed marker.
  # Explicit builds still retain the requested historical OTA identity.
  case "${1,,}" in
    tbeam_sx1262_*|tbeam_sx1276_*|lilygo_t3s3_sx1262_*|lilygo_t3s3_sx1276_*|\
    generic_e22_sx1262_*|generic_e22_sx1268_*|meshadventurer_sx1262_*|meshadventurer_sx1268_*|\
    tenstar_c3_sx1262_*|tenstar_c3_sx1268_*|muzi_base_uno_*|muzi_base_duo_*|\
    picow_companion_radio_usb|picow_companion_radio_ble|picow_companion_radio_wifi|\
    heltec_v4_tft_*|heltec_v4_3_tft_*|heltec_v4_expansionkit_*|heltec_v4_3_expansionkit_*|\
    heltec_v4_r8_tft_portrait_repeater_observer_mqtt|heltec_v4_r8_tft_portrait_room_server_observer_mqtt|\
    heltec_v4_r8_tft_kiss_modem|wiotrackerl1eink_kiss_modem|wiotrackerl1eink_companion_radio_*|\
    muzi_base_duo_superio_companion_radio_*|muzi_base_uno_superio_companion_radio_*|lilygo_t-echo-lite_non_shell_companion_radio_*|\
    heltec_rc32_without_display_*) ;;
    *) return 1 ;;
  esac
  [ -n "$PIO_CONFIG_JSON" ] || return 1
  python3 scripts/consolidated_profiles.py replacement "$1" <<<"$PIO_CONFIG_JSON"
}

is_t114_display_autodetect_build() {
  local target=$1
  [ "${PIO_ENV_PLATFORM_BY_NAME[$target]:-}" = NRF52_PLATFORM ] \
    && [ "${PIO_ENV_BOARD_BY_NAME[$target]:-}" = heltec_t114 ] \
    && [ -n "$PIO_CONFIG_JSON" ] || return 1
  python3 -c '
import json,re,sys
rows={name:dict(options) for name,options in json.load(sys.stdin)}
definitions={}
for flag in rows.get("env:"+sys.argv[1],{}).get("build_flags",[]):
    match=re.fullmatch(r"-([DU])\s*(\w+)(?:=(.*))?",str(flag).strip())
    if not match: continue
    kind,key,value=match.groups()
    if kind=="U": definitions.pop(key,None)
    else: definitions[key]="1" if value is None else value
sys.exit(0 if definitions.get("HELTEC_T114","0") not in ("0","false")
         and definitions.get("T114_DISPLAY_AUTODETECT")=="1"
         and definitions.get("DISPLAY_CLASS")=="ST7789Display" else 1)
' "$target" <<<"$PIO_CONFIG_JSON"
}

get_t114_display_replacement() {
  local target=$1 candidate lower=${1,,}
  # Synthetic lean OTA environments are generated before bulk filtering;
  # filter their exact aliases as well as the original five recipe names.
  [[ "$lower" =~ ^heltec_t114_without_display_((repeater(_bridge_rs232)?|room_server)(_lora_ota_no_external_sensors)?|companion_radio_(ble|usb|full))$ ]] || return 1
  candidate=Heltec_t114_${lower#heltec_t114_without_display_}
  [ "${PIO_ENV_PLATFORM_BY_NAME[$target]:-}" = NRF52_PLATFORM ] \
    && [ "${PIO_ENV_BOARD_BY_NAME[$target]:-}" = heltec_t114 ] || return 1
  is_t114_display_autodetect_build "$(get_pio_build_env "$candidate")" || return 1
  printf '%s\n' "$candidate"
}

get_station_g3_shared_slot_replacement() {
  local target=$1 candidate
  case "$target" in
    Station_G3_ESP32_r2_repeater|Station_G3_ESP32_r2_room_server|\
    Station_G3_ESP32_r2_sensor|Station_G3_ESP32_r2_repeater_observer_mqtt|\
    Station_G3_ESP32_r2_room_server_observer_mqtt)
      candidate=${target/Station_G3_ESP32_r2_/Station_G3_ESP32_}
      ;;
    *) return 1 ;;
  esac
  # Do not collapse another radio family, role, platform or missing recipe.
  [ "${PIO_ENV_PLATFORM_BY_NAME[$target]:-}" = ESP32_PLATFORM ] \
    && [ "${PIO_ENV_PLATFORM_BY_NAME[$candidate]:-}" = ESP32_PLATFORM ] \
    && [ "${PIO_ENV_BOARD_BY_NAME[$target]:-}" = station-g3-esp32 ] \
    && [ "${PIO_ENV_BOARD_BY_NAME[$candidate]:-}" = station-g3-esp32 ] || return 1
  [ -n "$PIO_CONFIG_JSON" ] || return 1
  # Use effective flags (including -U/later overrides), not a substring that
  # could mistake an overridden SX1262 declaration for the running radio.
  python3 -c '
import json,re,sys
rows = {name:dict(options) for name,options in json.load(sys.stdin)}
for target in sys.argv[1:]:
    definitions={}
    for flag in rows.get("env:"+target,{}).get("build_flags",[]):
        match=re.fullmatch(r"-([DU])\s*(\w+)(?:=(.*))?",str(flag).strip())
        if not match: continue
        kind,key,value=match.groups()
        if kind=="U": definitions.pop(key,None)
        else: definitions[key]="1" if value is None else value
    if definitions.get("RADIO_CLASS")!="CustomSX1262": sys.exit(1)
    if definitions.get("USE_SX1262","0") in ("0","false"): sys.exit(1)
' "$target" "$candidate" <<<"$PIO_CONFIG_JSON" || return 1
  printf '%s\n' "$candidate"
}

is_solarxiao_internal_room_compatibility_target() {
  case "${1,,}" in
    solarxiao_30s_room_server|solarxiao_33s_room_server) return 0 ;;
    *) return 1 ;;
  esac
}

get_onboard_qspi_normal_replacement() {
  local target=$1 base
  base=${target%_lora_ota_no_external_sensors}
  case "${base,,}" in
    solarxiao_30s_room_server|solarxiao_33s_room_server|xiao_nrf52_room_server|\
    ikoka_nano_nrf_22dbm_room_server|ikoka_nano_nrf_30dbm_room_server|ikoka_nano_nrf_33dbm_room_server|\
    ikoka_stick_nrf_22dbm_room_server|ikoka_stick_nrf_30dbm_room_server|ikoka_stick_nrf_33dbm_room_server|\
    ikoka_handheld_nrf_e22_30dbm_room_server|lilygo_t-echo_room_server|\
    sensecap_solar_room_server|thinknode_m1_room_server|thinknode_m6_room_server|\
    wiotrackerl1_room_server|wiotrackerl1-1w_repeater|wiotrackerl1-1w_room_server|\
    lilygo_t-echo-lite_room_server|lilygo_t-echo-lite_repeater)
      printf '%s_lora_ota\n' "$base"
      return 0
      ;;
    lilygo_t-echo_repeater|sensecap_solar_repeater|thinknode_m1_repeater|\
    thinknode_m6_repeater|wiotrackerl1_repeater|wiotrackerl1eink_repeater)
      if [ "$base" != "$target" ]; then
        printf '%s\n' "$base"
        return 0
      fi
      ;;
    # These unsuffixed roles stage on QSPI and already produce both
    # sensor profiles. Keep explicit aliases out of the ordinary matrix.
    gat562_mesh_watch13_repeater|gat562_mesh_watch13_room_server|gat562_mesh_watch13_sensor|\
    meshtiny_repeater|meshtiny_room_server|meshtiny_sensor|\
    lilygo_t_impulse_plus_repeater|lilygo_t-echo_card_sensor|\
    lilygo_t-echo_card_repeater|lilygo_t-echo_card_room_server|\
    nano_g2_ultra_repeater|nano_g2_ultra_room_server|\
    thinknode_m8_repeater|thinknode_m8_room_server)
      if [ "$base" != "$target" ]; then
        printf '%s\n' "$base"
        return 0
      fi
      ;;
    lilygo_t-echo_card_repeater_lora_ota|lilygo_t-echo_card_room_server_lora_ota|\
    nano_g2_ultra_repeater_lora_ota|nano_g2_ultra_room_server_lora_ota)
      printf '%s\n' "${base%_lora_ota}"
      return 0
      ;;
    muzi_base_uno_repeater*|muzi_base_duo_repeater*|muzi_base_uno_room_server*|muzi_base_duo_room_server*)
      local role=${base#*_*_*_}
      case "${role,,}" in
        repeater|room_server|repeater_lora_ota|room_server_lora_ota)
          printf 'muzi_base_%s\n' "${role%_lora_ota}"
          return 0 ;;
      esac
      ;;
    xiao_nrf52_repeater_bridge_rs232)
      printf '%s\n' Xiao_nrf52_repeater
      return 0
      ;;
  esac
  return 1
}

is_redundant_bulk_build_target() {
  # Dedicated SD06 receivers are hardware test fixtures. Standard roles
  # carry their own recovery record and keep their normal OTA identity.
  [[ "${1,,}" == *_repeater_sd06 ]] && return 0
  # Keep the old OTA IDs directly buildable for compatibility and recovery.
  if get_onboard_qspi_normal_replacement "$1" >/dev/null; then
    return 0
  fi
  # The M7 MQTT/TCP and WebSocket Companions are opt-in builds. Keep
  # the ordinary Full Companion as the published choice for each board.
  case "${1,,}" in
    *_companion_radio_web|*_companion_observer_web|thinknode_m7_companion_observer_mqtt)
      return 0
      ;;
    profile_switch_*|profile_fixed_*|profile_four_tx_v4_rx|*partition_migrator*|*partition_expander*|*_partition_legacy_seed|\
    *_legacy_partition_test|*_sim|heltec_v4_repeater_espnow_txsync_lab|rak_4631_repeater_rak15002_sd_seeder_only)
      return 0
      ;;
  esac
  # Expanded Full is the everyday ESP32 image. Keep compact OTA identities
  # directly buildable for installation/recovery, but never publish them as a
  # second ordinary firmware choice. Other platforms retain their capacity
  # and deployed-target compatibility policies.
  if [ "${PIO_ENV_PLATFORM_BY_NAME[$1]:-}" = "ESP32_PLATFORM" ] \
      && is_lora_ota_no_external_sensors_target "$1"; then
    return 0
  fi
  # Keep every legacy name available to `build-firmware` and
  # `build-matching-firmwares`, but do not republish binaries that differ only
  # by a saved/default setting, or roles already supplied by Full Companion.
  # Its text terminal supersedes standalone Terminal Chat on the same exact
  # hardware, in addition to its combined attached transports. Deployed mOTA
  # IDs are wire compatibility contracts, so their exact targets are the one
  # intentional exception to functional artifact consolidation.
  if is_deployed_lora_ota_compatibility_target "$1"; then
    return 1
  fi
  if is_runtime_setting_alias_target "$1" \
      || is_firmware_role_replaced_by_canonical_artifact "$1"; then
    return 0
  fi
  return 1
}

resolve_logging_matrix_firmwares() {
  # Full Companion replaces normal transport and USB-logging artifacts. It
  # either exposes separate framed/logging CDC interfaces or safely switches a
  # single TTY between Binary Companion and the plaintext logging terminal.
  resolve_all_firmwares
}

resolve_companion_firmwares() {
  local env_name

  while IFS= read -r env_name; do
    if ! is_redundant_bulk_build_target "$env_name"; then
      printf '%s\n' "$env_name"
    fi
  done < <(get_pio_envs_for_variant_role companion)
}

resolve_all_companion_firmwares() {
  resolve_companion_firmwares
}

resolve_companion_logging_matrix_firmwares() {
  resolve_all_companion_firmwares
}

resolve_full_companion_firmwares() {
  local env_name

  for env_name in "${SUPPORTED_PIO_ENVS[@]}"; do
    if is_supported_build_env "$env_name" \
        && is_companion_radio_full_target "$env_name"; then
      if is_redundant_bulk_build_target "$env_name"; then
        continue
      fi
      printf '%s\n' "$env_name"
    fi
  done
}

resolve_repeater_firmwares() {
  local env_name
  while IFS= read -r env_name; do
    if ! is_redundant_bulk_build_target "$env_name"; then
      printf '%s\n' "$env_name"
    fi
  done < <(get_pio_envs_for_variant_role repeater)
}

resolve_room_server_firmwares() {
  local env_name
  while IFS= read -r env_name; do
    if ! is_redundant_bulk_build_target "$env_name"; then
      printf '%s\n' "$env_name"
    fi
  done < <(get_pio_envs_for_variant_role room_server)
}

resolve_sensor_firmwares() {
  local env_name
  while IFS= read -r env_name; do
    if ! is_redundant_bulk_build_target "$env_name"; then
      printf '%s\n' "$env_name"
    fi
  done < <(get_pio_envs_for_variant_role sensor)
}

resolve_kiss_radio_firmwares() {
  get_pio_envs_for_variant_role kiss
}

resolve_full_esp32_firmwares() {
  local env_name

  for env_name in "${SUPPORTED_PIO_ENVS[@]}"; do
    if supports_esp32_full_build "$env_name" \
        && ! is_redundant_bulk_build_target "$env_name"; then
      printf '%s\n' "$env_name"
    fi
  done
}

# Keep bulk build command names mapped to their target resolvers in one place.
get_bulk_build_resolver_name() {
  case "$1" in
    build-firmwares)
      echo "resolve_all_firmwares"
      ;;
    build-firmwares-logging-matrix)
      echo "resolve_logging_matrix_firmwares"
      ;;
    build-companion-firmwares-logging-matrix)
      echo "resolve_companion_logging_matrix_firmwares"
      ;;
    build-full-esp32-firmwares)
      echo "resolve_full_esp32_firmwares"
      ;;
    build-full-esp32-logging-firmwares)
      echo "resolve_full_esp32_firmwares"
      ;;
    build-companion-firmwares)
      echo "resolve_companion_firmwares"
      ;;
    build-full-companion-firmwares)
      echo "resolve_full_companion_firmwares"
      ;;
    build-repeater-firmwares)
      echo "resolve_repeater_firmwares"
      ;;
    build-room-server-firmwares)
      echo "resolve_room_server_firmwares"
      ;;
    build-sensor-firmwares)
      echo "resolve_sensor_firmwares"
      ;;
    build-kiss-radio-firmwares)
      echo "resolve_kiss_radio_firmwares"
      ;;
    *)
      return 1
      ;;
  esac
}

is_bulk_build_command() {
  get_bulk_build_resolver_name "$1" >/dev/null
}

is_build_command() {
  case "$1" in
    build-firmware|build-matching-firmwares)
      return 0
      ;;
    *)
      is_bulk_build_command "$1"
      ;;
  esac
}

resolve_bulk_command_targets() {
  local resolver_name

  resolver_name=$(get_bulk_build_resolver_name "$1") || return $?
  mapfile -t RESOLVED_BUILD_TARGETS < <("$resolver_name")
}

validate_release_build_shard() {
  local command_name=${1:-}
  local shard_index=${MESHCORE_RELEASE_SHARD_INDEX-}
  local shard_count=${MESHCORE_RELEASE_SHARD_COUNT-}

  if [ -z "${MESHCORE_RELEASE_SHARD_INDEX+x}" ] \
      && [ -z "${MESHCORE_RELEASE_SHARD_COUNT+x}" ]; then
    return 0
  fi
  if [ "$command_name" != "build-firmwares-logging-matrix" ]; then
    echo "Release sharding is valid only with build-firmwares-logging-matrix." >&2
    return 1
  fi
  if ! [[ "$shard_index" =~ ^(0|[1-9][0-9]{0,8})$ ]] \
      || ! [[ "$shard_count" =~ ^[1-9][0-9]{0,8}$ ]] \
      || [ "$shard_index" -ge "$shard_count" ]; then
    echo "Set both MESHCORE_RELEASE_SHARD_INDEX (zero-based) and MESHCORE_RELEASE_SHARD_COUNT, with index less than count." >&2
    return 1
  fi
}

apply_release_build_shard() {
  local command_name=${1:-}
  local target position=0 assignments owner
  local selected=()
  local -A full=()

  RELEASE_SHARD_ALL_TARGETS=()
  RELEASE_SHARD_CLASSES=()
  validate_release_build_shard "$command_name" || return $?
  if [ -z "${MESHCORE_RELEASE_SHARD_INDEX+x}" ]; then
    return 0
  fi
  RELEASE_SHARD_ALL_TARGETS=("${RESOLVED_BUILD_TARGETS[@]}")
  # Aliases consume no compile time. Count the same winning Full input as
  # the serial pass, without reordering its priority/tie-breaking list.
  if [ "${REQUIRE_OTA_UPDATES:-0}" = 1 ]; then
    while IFS= read -r owner; do
      full[$owner]=1
    done < <(select_ordinary_full_targets --owners "${RELEASE_SHARD_ALL_TARGETS[@]}")
  fi
  for target in "${RELEASE_SHARD_ALL_TARGETS[@]}"; do
    if [ "${REQUIRE_OTA_UPDATES:-0}" != 1 ]; then
      RELEASE_SHARD_CLASSES+=(single)
    elif is_nrf52_sensor_ota_pair_target "$target"; then
      RELEASE_SHARD_CLASSES+=(pair)
    elif [ "${PIO_ENV_PLATFORM_BY_NAME[$target]:-}" = ESP32_PLATFORM ]; then
      if is_companion_radio_full_target "$target"; then
        RELEASE_SHARD_CLASSES+=(companion)
      elif [ -n "${full[$target]+x}" ]; then
        RELEASE_SHARD_CLASSES+=(full)
      else
        RELEASE_SHARD_CLASSES+=(alias)
      fi
    else
      RELEASE_SHARD_CLASSES+=(single)
    fi
  done
  assignments=$(python3 -B scripts/parallel_release_workers.py "$MESHCORE_RELEASE_SHARD_COUNT" \
    "${RELEASE_SHARD_CLASSES[@]}") || return $?
  local -a slots
  read -r -a slots <<< "$assignments"
  [ "${#slots[@]}" -eq "${#RELEASE_SHARD_ALL_TARGETS[@]}" ] || return 1
  for target in "${RELEASE_SHARD_ALL_TARGETS[@]}"; do
    if [ "${slots[$position]}" -eq "$MESHCORE_RELEASE_SHARD_INDEX" ]; then
      selected+=("$target")
    fi
    position=$((position + 1))
  done
  if [ ${#selected[@]} -eq 0 ]; then
    echo "Release shard ${MESHCORE_RELEASE_SHARD_INDEX}/${MESHCORE_RELEASE_SHARD_COUNT} has no targets; refusing an empty worker." >&2
    return 1
  fi
  RESOLVED_BUILD_TARGETS=("${selected[@]}")
  echo "Release shard ${MESHCORE_RELEASE_SHARD_INDEX}/${MESHCORE_RELEASE_SHARD_COUNT}: ${#selected[@]} of ${#RELEASE_SHARD_ALL_TARGETS[@]} canonical targets."
}

write_release_build_shard_ledgers() {
  if [ -z "${MESHCORE_RELEASE_SHARD_INDEX+x}" ]; then
    return 0
  fi
  local stem="release-shard-${MESHCORE_RELEASE_SHARD_INDEX}-of-${MESHCORE_RELEASE_SHARD_COUNT}"
  printf '%s\n' "${RELEASE_SHARD_CLASSES[@]}" > "${OUTPUT_DIR}/${stem}-classes.txt" || return $?
  printf '%s\n' "${RESOLVED_BUILD_TARGETS[@]}" > "${OUTPUT_DIR}/${stem}-targets.txt" || return $?
  printf '%s\n' "${RELEASE_SHARD_ALL_TARGETS[@]}" > "${OUTPUT_DIR}/${stem}-all-targets.txt"
}

get_build_platform_sort_rank() {
  case "$1" in
    NRF52_PLATFORM)
      echo 10
      ;;
    ESP32_PLATFORM)
      echo 20
      ;;
    RP2040_PLATFORM)
      echo 30
      ;;
    STM32_PLATFORM)
      echo 40
      ;;
    *)
      echo 90
      ;;
  esac
}

sort_build_targets_by_platform_and_name() {
  local env_name
  local env_platform
  local platform_rank

  for env_name in "$@"; do
    env_platform=$(get_platform_for_env "$env_name")
    platform_rank=$(get_build_platform_sort_rank "$env_platform")
    printf '%s\t%s\n' "$platform_rank" "$env_name"
  done \
    | LC_ALL=C sort -t $'\t' -k1,1n -k2,2f -k2,2 \
    | while IFS=$'\t' read -r platform_rank env_name; do
        printf '%s\n' "$env_name"
      done
}

validate_build_target() {
  local env_name=$1
  local env_platform

  if ! is_known_pio_env "$env_name"; then
    echo "Unknown build target: $env_name"
    return 1
  fi

  env_platform=$(get_platform_for_env "$env_name")
  if ! is_supported_platform "$env_platform"; then
    echo "Unsupported build target: $env_name"
    return 1
  fi
}

resolve_command_targets() {
  local target

  RESOLVED_BUILD_TARGETS=()
  case "$1" in
    build-firmware)
      for target in "${@:2}"; do
        validate_build_target "$target" || return $?
        RESOLVED_BUILD_TARGETS+=("$target")
      done
      ;;
    build-matching-firmwares)
      mapfile -t RESOLVED_BUILD_TARGETS < <(resolve_matching_firmwares "$2")
      ;;
    *)
      # Bulk command target resolution is centralized so the build-family
      # command list is not repeated in every command handling case.
      resolve_bulk_command_targets "$1" || return $?
      ;;
  esac

  if [ ${#RESOLVED_BUILD_TARGETS[@]} -eq 0 ]; then
    echo "No supported build targets matched: ${*:2}"
    return 1
  fi

  if is_bulk_build_command "$1" && [ "$1" != "build-kiss-radio-firmwares" ]; then
    prompt_for_kiss_modem_build_policy
    if [ ${#RESOLVED_BUILD_TARGETS[@]} -eq 0 ]; then
      echo "No build targets remain after skipping KISS modem targets."
      return 1
    fi
  fi

  OTA_EXCLUDED_TARGETS=()
  if [ -z "$REQUIRE_OTA_UPDATES" ]; then
    REQUIRE_OTA_UPDATES=0
    if is_logging_matrix_command "$1"; then REQUIRE_OTA_UPDATES=1; fi
  fi
  if [ "$REQUIRE_OTA_UPDATES" = "1" ]; then
    local ota_targets=()
    for target in "${RESOLVED_BUILD_TARGETS[@]}"; do
      if is_companion_build "$target"; then
        ota_targets+=("$target")
        continue
      fi
      case "${PIO_ENV_PLATFORM_BY_NAME[$target]:-}" in
        ESP32_PLATFORM|NRF52_PLATFORM) ota_targets+=("$target") ;;
        *) OTA_EXCLUDED_TARGETS+=("$target") ;;
      esac
    done
    if [ ${#OTA_EXCLUDED_TARGETS[@]} -gt 0 ]; then
      echo "No wireless updater exists for these cable-only targets:"
      printf '  %s\n' "${OTA_EXCLUDED_TARGETS[@]}"
      if [ "$1" = "build-firmware" ]; then return 1; fi
    fi
    RESOLVED_BUILD_TARGETS=("${ota_targets[@]}")
    [ ${#RESOLVED_BUILD_TARGETS[@]} -gt 0 ] || return 1
    echo "OTA required: infrastructure must prove a WiFi, Bluetooth, or LoRa self-update path; Companions may update over USB."
  fi

  # Base and reduced aliases resolve to one exact-identity pair; external
  # storage and deployed compatibility identities deliberately stay separate.
  normalize_nrf52_sensor_ota_pair_targets || return $?

  # Keep one queue so parallel workers stay saturated. The scheduler may pull
  # a later target forward when a generated alias shares an active PlatformIO
  # base environment, so this is a best-effort start order rather than a phase
  # barrier or completion-order guarantee.
  if [ "$1" != "build-firmware" ]; then
    mapfile -t RESOLVED_BUILD_TARGETS < <(
      sort_build_targets_by_platform_and_name "${RESOLVED_BUILD_TARGETS[@]}"
    )
    echo "Bulk target order: nRF52, ESP32, RP2040, STM32; alphabetical within each platform, one PlatformIO process at a time."
  fi
  # Assign a canonical target only after aliases have been normalized. Every
  # generated Full/reduced/logging profile then stays with that target's worker.
  apply_release_build_shard "$1"
}

configure_effective_build_profile() {
  local command_name=$1
  local target=""
  local reduced_target=""
  local unified_target=""

  if [ "${#RESOLVED_BUILD_TARGETS[@]}" -eq 1 ]; then
    target=${RESOLVED_BUILD_TARGETS[0]}
  fi

  AUTO_PREFER_FULL_BUILD=0
  AUTO_COMPLETE_FIRST_PASS=0
  AUTO_REDUCED_FALLBACK_TARGET=""
  AUTO_PUBLISH_REDUCED_SECOND_PASS=0

  case "${BUILD_PROFILE_OVERRIDE,,}" in
    auto|standard|full) ;;
    *)
      echo "Invalid build profile: ${BUILD_PROFILE_OVERRIDE} (use auto, standard, or full)"
      return 1
      ;;
  esac

  if [ "$EXACT_IDENTITY_FULL_BUILD" = "1" ]; then
    if [ "$command_name" != "build-firmware" ] \
        || [ "${#RESOLVED_BUILD_TARGETS[@]}" -ne 1 ] \
        || [ "${PIO_ENV_PLATFORM_BY_NAME[$target]:-}" != ESP32_PLATFORM ] \
        || ! supports_esp32_full_build "$target" \
        || is_esp32_companion_build "$target"; then
      echo "--full-exact requires one supported ESP32 infrastructure target."
      return 1
    fi
    BUILD_PROFILE_EFFECTIVE="full"
  elif [ -n "$target" ] && is_nrf52_sensor_ota_pair_target "$target"; then
    BUILD_PROFILE_EFFECTIVE="auto"
    SINGLE_TARGET_FULL_BUILD=0
    echo "nRF52 sensor OTA policy: both full and reduced profiles are required in the exact existing layout."
  elif [ "$SINGLE_TARGET_FULL_BUILD" = "1" ]; then
    BUILD_PROFILE_EFFECTIVE="full"
  elif is_automatic_profile_command "$command_name"; then
    if [ "$BUILD_PROFILE_EXPLICIT" = "1" ] \
        && [ "${BUILD_PROFILE_OVERRIDE,,}" != "auto" ]; then
      echo "${command_name} manages standard and FULL profiles itself; do not combine it with --build-profile ${BUILD_PROFILE_OVERRIDE}."
      return 1
    fi
    BUILD_PROFILE_EFFECTIVE="standard"
  else
    case "${BUILD_PROFILE_OVERRIDE,,}" in
      auto)
        if [ "$command_name" = "build-firmware" ] \
            && [ "${#RESOLVED_BUILD_TARGETS[@]}" -eq 1 ]; then
          if is_companion_radio_full_target "$target"; then
            BUILD_PROFILE_EFFECTIVE="full"
          elif unified_target=$(get_unified_full_infrastructure_target "$target"); then
            BUILD_PROFILE_EFFECTIVE="full"
            SINGLE_TARGET_FULL_BUILD=1
            RESOLVED_BUILD_TARGETS=("$unified_target")
            echo "Using ${unified_target} as the combined Full image for ${target}; logging, MQTT, and ESP-NOW are runtime settings."
            echo "Use --build-profile standard for the original portable partition/OTA target contract."
          elif supports_esp32_full_build "$target"; then
            BUILD_PROFILE_EFFECTIVE="full"
            AUTO_PREFER_FULL_BUILD=1
            AUTO_REDUCED_FALLBACK_TARGET=$(get_reduced_lora_ota_target "$target" || true)
          elif is_lora_ota_no_external_sensors_target "$target"; then
            # An explicitly selected legacy-named reduced target keeps its
            # exact declared driver trim; do not silently put omitted optional
            # environmental/ranging drivers back into it.
            BUILD_PROFILE_EFFECTIVE="standard"
          elif reduced_target=$(get_reduced_lora_ota_target "$target"); then
            RESOLVED_BUILD_TARGETS[0]=$reduced_target
            BUILD_PROFILE_EFFECTIVE="auto"
            AUTO_COMPLETE_FIRST_PASS=1
            AUTO_REDUCED_FALLBACK_TARGET=$reduced_target
            if [ "${PIO_ENV_PLATFORM_BY_NAME[$target]:-}" = "NRF52_PLATFORM" ] \
                && [ "${PIO_ENV_SD_OTA_BY_NAME[$reduced_target]:-0}" = "0" ] \
                && [ "${PIO_ENV_QSPI_OTA_BY_NAME[$reduced_target]:-0}" = "0" ]; then
              AUTO_PUBLISH_REDUCED_SECOND_PASS=1
            fi
            echo "Auto pass 1 selected: complete LoRa OTA for ${reduced_target}; reductions are deferred unless it is too large."
          else
            # Companion and non-repeater targets without an expanded recipe
            # keep every capability declared by their target and are checked
            # against the current partition.
            BUILD_PROFILE_EFFECTIVE="auto"
          fi
        else
          # Canonical and matching builds are release-oriented. Preserve their
          # deployed partition contract unless FULL was explicitly requested.
          BUILD_PROFILE_EFFECTIVE="standard"
        fi
        ;;
      standard)
        BUILD_PROFILE_EFFECTIVE="standard"
        ;;
      full)
        if [ "$command_name" != "build-firmware" ] \
            || [ "${#RESOLVED_BUILD_TARGETS[@]}" -ne 1 ]; then
          echo "--build-profile full requires exactly one build-firmware target; use a build-full-* command for a matrix."
          return 1
        fi
        if is_companion_radio_full_target "$target"; then
          BUILD_PROFILE_EFFECTIVE="full"
        elif unified_target=$(get_unified_full_infrastructure_target "$target"); then
          BUILD_PROFILE_EFFECTIVE="full"
          SINGLE_TARGET_FULL_BUILD=1
          RESOLVED_BUILD_TARGETS=("$unified_target")
          echo "Using ${unified_target} as the combined Full image for ${target}; MQTT and ESP-NOW are runtime services."
        elif supports_esp32_full_build "$target"; then
          BUILD_PROFILE_EFFECTIVE="full"
          SINGLE_TARGET_FULL_BUILD=1
        else
          echo "Target ${target} has no expanded FULL partition profile. Use --build-profile auto or standard."
          return 1
        fi
        ;;
    esac
  fi

  case "$BUILD_PROFILE_EFFECTIVE" in
    auto)
      echo "Build profile: auto (keep target capabilities; enforce its current partition)."
      ;;
    standard)
      echo "Build profile: standard (preserve the portable/deployed partition contract; documented reductions may apply)."
      ;;
    full)
      if [ "${PIO_ENV_PLATFORM_BY_NAME[$target]:-}" = "ESP32_PLATFORM" ]; then
        echo "Build profile: full (expanded partition; a matching merged image is required when the partition table changes)."
      else
        echo "Build profile: full (feature-complete named target in its existing application layout)."
      fi
      ;;
  esac
}

prepare_output_dir() {
  local output_dir="$OUTPUT_DIR"
  local canonical_output_dir
  local checkout_dir

  checkout_dir=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd -P) || exit 1
  if ! canonical_output_dir=$(python3 - "$output_dir" "$checkout_dir" "$RESUME_BUILD_OUTPUT" <<'PY'
from pathlib import Path
import os
import subprocess
import sys

try:
    raw, checkout, resume = sys.argv[1:]
    if not raw or '\n' in raw or '\r' in raw:
        raise ValueError("empty or multiline output path")
    requested = Path(raw)
    output = requested.resolve()
    checkout = Path(checkout).resolve()
    protected = (Path.cwd().resolve(), checkout, Path.home().resolve())
    if any(output == path or output in path.parents for path in protected):
        raise ValueError("output is a protected directory or its ancestor")
    if resume != "1" and requested.is_symlink():
        raise ValueError("cleaning a symlink would replace it; use --resume or its explicit target")
    if requested.exists() and not requested.is_dir():
        raise ValueError("output already exists and is not a directory")
    def git_path(*arguments):
        value = subprocess.check_output(["git", "-C", str(checkout), *arguments],
                                        stderr=subprocess.PIPE).rstrip(b'\n')
        return (checkout / os.fsdecode(value)).resolve()
    metadata = {checkout / ".git", git_path("rev-parse", "--absolute-git-dir"),
                git_path("rev-parse", "--git-common-dir")}
    if any(output == path or output in path.parents or path in output.parents
           for path in metadata):
        raise ValueError("output overlaps Git metadata")
    tracked = subprocess.check_output(["git", "-C", str(checkout), "ls-files", "-z"],
                                      stderr=subprocess.PIPE)
    if any(output == path or output in path.parents
           for name in tracked.split(b'\0') if name
           for path in [(checkout / os.fsdecode(name)).resolve()]):
        raise ValueError("output contains tracked checkout files")
    print(output)
except (OSError, RuntimeError, ValueError, subprocess.CalledProcessError) as error:
    print(f"Unsafe build output path: {error}", file=sys.stderr)
    sys.exit(1)
PY
  ); then
    echo "Refusing unsafe output directory: $output_dir" >&2
    exit 1
  fi

  if [ "$RESUME_BUILD_OUTPUT" == "1" ]; then
    mkdir -p -- "$output_dir" || exit 1
    echo "Resuming build output in ${output_dir}; existing artifacts will be skipped."
    return 0
  fi

  # Resolve aliases before deletion, and never replace a user's output symlink.
  # Parent symlinks may still point to a legitimate isolated output directory.
  rm -rf -- "$canonical_output_dir" || exit 1
  mkdir -p -- "$canonical_output_dir" || exit 1
}

run_resolved_build_targets() {
  local targets=("$@")
  local env
  local previous_batch_build_mode=$BATCH_BUILD_MODE
  local build_status=0

  if [ ${#targets[@]} -eq 0 ]; then
    echo "No build targets resolved."
    return 1
  fi

  if [ ${#targets[@]} -gt 1 ]; then
    BATCH_BUILD_MODE=1
  fi
  for env in "${targets[@]}"; do
    build_firmware "$env"
    build_status=$?
    if [ "$build_status" -ne 0 ]; then
      break
    fi
  done
  BATCH_BUILD_MODE=$previous_batch_build_mode

  return "$build_status"
}

terminate_process_tree() {
  local parent_pid=$1
  local child_pid
  local -a child_pids=()

  mapfile -t child_pids < <(pgrep -P "$parent_pid" 2>/dev/null || true)
  for child_pid in "${child_pids[@]}"; do
    terminate_process_tree "$child_pid"
  done
  kill -TERM "$parent_pid" 2>/dev/null || true
}

run_logged_build_targets() {
  local targets=("$@")
  local env profile log_dir log_path log_tmp
  local previous_batch_build_mode=$BATCH_BUILD_MODE
  local build_status=0
  local overall_status=0
  local preserved_log=0
  # Never overlap PlatformIO processes in this checkout: environments share
  # .pio/build and can clean one another's objects.
  local worker_limit=1
  local pio_job_limit=${OPTION3_PIO_JOBS:-8}
  local next_index=0
  local candidate_index
  local candidate_env
  local candidate_key
  local pid pio_env_key
  local completed_pid
  local running_pid
  local interrupted=0
  local interrupt_pid
  local -a running_pids=()
  local -A active_pio_envs=()
  local -A job_env_by_pid=()
  local -A job_key_by_pid=()
  local -A job_log_by_pid=()
  local -A job_tmp_by_pid=()

  if [ ${#targets[@]} -eq 0 ]; then
    echo "No build targets resolved."
    return 1
  fi
  if ! [[ "$worker_limit" =~ ^[1-9][0-9]*$ ]]; then
    worker_limit=1
  fi
  if ! [[ "$pio_job_limit" =~ ^[1-9][0-9]*$ ]]; then
    pio_job_limit=8
  fi

  if [ -n "$FIRMWARE_FILENAME_INFIX" ]; then
    profile=$FIRMWARE_FILENAME_INFIX
  elif [ "${MQTT_BRIDGE_OVERRIDE,,}" == "on" ]; then
    profile="mqtt"
  else
    profile="standard"
  fi
  log_dir="${OUTPUT_DIR}/build-logs"
  mkdir -p -- "$log_dir" || return 1

  if [ ${#targets[@]} -gt 1 ]; then
    BATCH_BUILD_MODE=1
  fi

  if [ "$worker_limit" -le 1 ]; then
    for env in "${targets[@]}"; do
      log_path="${log_dir}/${env}-${profile}.log"
      log_tmp="${log_path}.tmp"
      if [ "$RESUME_BUILD_OUTPUT" = "1" ]; then
        log_tmp=$(mktemp "${log_path%.log}-resume-attempt.XXXXXX.log") || {
          BATCH_BUILD_MODE=$previous_batch_build_mode
          return 1
        }
      fi
      preserved_log=0
      echo "Building ${env} (${profile}); log: ${log_path}"
      # A resumed target can return early after changing exported settings.
      # Isolate every target so those settings cannot affect the next recipe.
      ( PIO_BUILD_JOBS_OVERRIDE=$pio_job_limit build_firmware "$env" ) > "$log_tmp" 2>&1
      build_status=$?
      if [ "$build_status" -eq 0 ] \
          && grep -Eq "^Skipping ${env}; (existing artifacts found|matching recipe and qualified artifacts found)" "$log_tmp" \
          && [ -s "$log_path" ]; then
        rm -f -- "$log_tmp"
        preserved_log=1
      elif [ "$build_status" -ne 0 ] \
          && [ "$RESUME_BUILD_OUTPUT" = "1" ] && [ -s "$log_path" ]; then
        # Keep the original compile log. This already-unique attempt file is
        # the failure's real diagnostic log, including in summary/report paths.
        log_path=$log_tmp
      else
        mv -f -- "$log_tmp" "$log_path"
      fi
      if [ "$build_status" -eq 42 ] \
          && [ "${DEFER_ESP32_PORTABLE_OVERFLOW_TO_FULL:-0}" = "1" ] \
          && [ "$profile" = "standard" ] \
          && has_esp32_full_profile "$env"; then
        LOGGING_MATRIX_DEFERRED_TARGETS+=("$env")
        echo "DEFERRED: ${env} (${profile}) exceeds the portable OTA slot; the expanded FULL pass is required."
        echo "DEFERRED: ${env} (${profile}) exceeds the portable OTA slot; the expanded FULL pass is required." >> "$log_path"
      elif [ "$build_status" -ne 0 ]; then
        overall_status=1
        LOGGING_MATRIX_FAILURES+=("${env} (${profile}) -> ${log_path}")
        echo "FAILED: ${env} (${profile}), status ${build_status}; log: ${log_path}"
        echo "FAILED: ${env} (${profile}), status ${build_status}" >> "$log_path"
      else
        echo "SUCCEEDED: ${env} (${profile})"
        if [ "$preserved_log" -eq 0 ]; then
          echo "SUCCEEDED: ${env} (${profile})" >> "$log_path"
        fi
      fi
    done
    BATCH_BUILD_MODE=$previous_batch_build_mode
    return "$overall_status"
  fi

  echo "Running up to ${worker_limit} target builds concurrently with ${pio_job_limit} PlatformIO jobs each."
  mkdir -p -- ".pio/build-option3" || return 1
  trap 'interrupted=1; for interrupt_pid in "${running_pids[@]}"; do terminate_process_tree "$interrupt_pid"; done' INT TERM

  while [ "$next_index" -lt "${#targets[@]}" ] || [ ${#running_pids[@]} -gt 0 ]; do
    while [ "$next_index" -lt "${#targets[@]}" ] \
        && [ ${#running_pids[@]} -lt "$worker_limit" ]; do
      candidate_index=$next_index
      candidate_env=""
      candidate_key=""
      while [ "$candidate_index" -lt "${#targets[@]}" ]; do
        candidate_env=${targets[$candidate_index]}
        candidate_key=$(get_pio_build_env "$candidate_env")
        if [ -z "${active_pio_envs[$candidate_key]+x}" ]; then
          break
        fi
        candidate_index=$((candidate_index + 1))
      done
      if [ "$candidate_index" -ge "${#targets[@]}" ]; then
        break
      fi

      # Pull an available environment forward so a generated alias waiting on
      # its base environment does not leave another worker idle.
      if [ "$candidate_index" -ne "$next_index" ]; then
        targets[candidate_index]=${targets[next_index]}
        targets[next_index]=$candidate_env
      fi
      env=$candidate_env
      pio_env_key=$candidate_key
      log_path="${log_dir}/${env}-${profile}.log"
      log_tmp="${log_path}.tmp"
      if [ "$RESUME_BUILD_OUTPUT" = "1" ]; then
        log_tmp=$(mktemp "${log_path%.log}-resume-attempt.XXXXXX.log") || {
          for interrupt_pid in "${running_pids[@]}"; do terminate_process_tree "$interrupt_pid"; done
          for interrupt_pid in "${running_pids[@]}"; do wait "$interrupt_pid" 2>/dev/null || true; done
          BATCH_BUILD_MODE=$previous_batch_build_mode
          trap - INT TERM
          return 1
        }
      fi
      echo "Building ${env} (${profile}); log: ${log_path}"
      (
        BATCH_BUILD_MODE=1
        PIO_BUILD_JOBS_OVERRIDE=$pio_job_limit
        PIO_BUILD_DIR_OVERRIDE=".pio/build-option3/${pio_env_key}"
        export PLATFORMIO_BUILD_DIR="$PIO_BUILD_DIR_OVERRIDE"
        build_firmware "$env"
      ) > "$log_tmp" 2>&1 &
      pid=$!
      running_pids+=("$pid")
      active_pio_envs["$pio_env_key"]=1
      job_env_by_pid["$pid"]=$env
      job_key_by_pid["$pid"]=$pio_env_key
      job_log_by_pid["$pid"]=$log_path
      job_tmp_by_pid["$pid"]=$log_tmp
      next_index=$((next_index + 1))
    done

    if [ ${#running_pids[@]} -eq 0 ]; then
      echo "Unable to schedule remaining ${profile} targets."
      overall_status=1
      break
    fi

    completed_pid=""
    while [ -z "$completed_pid" ]; do
      for running_pid in "${running_pids[@]}"; do
        if ! kill -0 "$running_pid" 2>/dev/null; then
          completed_pid=$running_pid
          break
        fi
      done
      if [ -z "$completed_pid" ]; then
        sleep 0.1
      fi
    done
    if wait "$completed_pid"; then
      build_status=0
    else
      build_status=$?
    fi
    if [ "$interrupted" -eq 1 ]; then
      for interrupt_pid in "${running_pids[@]}"; do
        wait "$interrupt_pid" 2>/dev/null || true
      done
      BATCH_BUILD_MODE=$previous_batch_build_mode
      trap - INT TERM
      echo "Interrupted ${profile} profile builds."
      return 130
    fi
    pid=$completed_pid
    env=${job_env_by_pid[$pid]}
    pio_env_key=${job_key_by_pid[$pid]}
    log_path=${job_log_by_pid[$pid]}
    log_tmp=${job_tmp_by_pid[$pid]}
    preserved_log=0
    if [ "$build_status" -eq 0 ] \
        && grep -Eq "^Skipping ${env}; (existing artifacts found|matching recipe and qualified artifacts found)" "$log_tmp" \
        && [ -s "$log_path" ]; then
      rm -f -- "$log_tmp"
      preserved_log=1
    elif [ "$build_status" -ne 0 ] \
        && [ "$RESUME_BUILD_OUTPUT" = "1" ] && [ -s "$log_path" ]; then
      log_path=$log_tmp
    else
      mv -f -- "$log_tmp" "$log_path"
    fi
    if [ "$build_status" -eq 42 ] \
        && [ "${DEFER_ESP32_PORTABLE_OVERFLOW_TO_FULL:-0}" = "1" ] \
        && [ "$profile" = "standard" ] \
        && has_esp32_full_profile "$env"; then
      LOGGING_MATRIX_DEFERRED_TARGETS+=("$env")
      echo "DEFERRED: ${env} (${profile}) exceeds the portable OTA slot; the expanded FULL pass is required."
      echo "DEFERRED: ${env} (${profile}) exceeds the portable OTA slot; the expanded FULL pass is required." >> "$log_path"
    elif [ "$build_status" -ne 0 ]; then
      overall_status=1
      LOGGING_MATRIX_FAILURES+=("${env} (${profile}) -> ${log_path}")
      echo "FAILED: ${env} (${profile}), status ${build_status}; log: ${log_path}"
      echo "FAILED: ${env} (${profile}), status ${build_status}" >> "$log_path"
    else
      echo "SUCCEEDED: ${env} (${profile})"
      if [ "$preserved_log" -eq 0 ]; then
        echo "SUCCEEDED: ${env} (${profile})" >> "$log_path"
      fi
    fi

    unset 'active_pio_envs[$pio_env_key]'
    unset 'job_env_by_pid[$pid]' 'job_key_by_pid[$pid]'
    unset 'job_log_by_pid[$pid]' 'job_tmp_by_pid[$pid]'
    local -a remaining_pids=()
    for running_pid in "${running_pids[@]}"; do
      if [ "$running_pid" != "$pid" ]; then
        remaining_pids+=("$running_pid")
      fi
    done
    running_pids=("${remaining_pids[@]}")
  done
  BATCH_BUILD_MODE=$previous_batch_build_mode
  trap - INT TERM

  return "$overall_status"
}

get_esp32_full_profile_target() {
  local target=$1

  # Synthetic reduced LoRa-OTA aliases share an expanded FULL replacement
  # with their complete base repeater. Resolve that base before looking for
  # MQTT/unified siblings so a portable overflow is deferred only when the
  # replacement can actually be built.
  if is_lora_ota_only_target "$target"; then
    local complete_target=${PIO_ENV_COMPLETE_OTA_BASE_BY_NAME[$target]:-${target%_lora_ota_no_external_sensors}}
    if is_supported_build_env "$complete_target"; then
      target=$complete_target
    fi
  fi
  echo "$target"
}

# The ordinary release combines Full images per physical board and role
# where the runtime memory budget permits all transports.
# Keep the exact environment names for direct --full-exact builds and for
# legacy/partition migration packages; this selection applies only to bulk
# Full passes. Include the board in the key so similarly named recipes cannot
# collapse distinct hardware.
get_ordinary_full_group_key() {
  local target=$1
  local base=${target%_}
  local role_base=$base

  [ "${PIO_ENV_PLATFORM_BY_NAME[$target]:-}" = ESP32_PLATFORM ] || return 1
  supports_esp32_full_build "$target" || return 1
  case "${base,,}" in
    *_repeater_observer_mqtt|*_room_server_observer_mqtt)
      role_base=${base%_observer_mqtt} ;;
    *_repeater_bridge_espnow)
      # Merged repeaters and observer-backed Full images include ESP-NOW at
      # runtime. Keep dedicated images for boards without that replacement.
      local combined_target=""
      local repeater_base=${base%_bridge_espnow}
      combined_target=$(get_merged_espnow_repeater_replacement "$target") || combined_target=""
      if [ -n "$combined_target" ] \
          && is_supported_build_env "$combined_target" \
          && supports_esp32_full_build "$combined_target" \
          && [ -n "${PIO_ENV_BOARD_BY_NAME[$target]:-}" ] \
          && [ "${PIO_ENV_BOARD_BY_NAME[$target]}" = "${PIO_ENV_BOARD_BY_NAME[$combined_target]:-}" ]; then
        role_base=$repeater_base
      else
        combined_target=$(get_mqtt_enabled_target "$repeater_base") || combined_target=""
        if [ -n "$combined_target" ] \
            && supports_esp32_full_build "$combined_target" \
            && [ -n "${PIO_ENV_BOARD_BY_NAME[$target]:-}" ] \
            && [ "${PIO_ENV_BOARD_BY_NAME[$target]}" = "${PIO_ENV_BOARD_BY_NAME[$combined_target]:-}" ]; then
          role_base=$repeater_base
        elif is_mqtt_bridge_target "${repeater_base}_observer_mqtt_" \
            && supports_esp32_full_build "${repeater_base}_observer_mqtt_" \
            && [ -n "${PIO_ENV_BOARD_BY_NAME[$target]:-}" ] \
            && [ "${PIO_ENV_BOARD_BY_NAME[$target]}" = "${PIO_ENV_BOARD_BY_NAME[${repeater_base}_observer_mqtt_]:-}" ]; then
          role_base=$repeater_base
        fi
      fi ;;
    *_repeater|*_room_server) ;;
    *) role_base=$base ;;
  esac
  # Real qualification found the triple-transport TLora image 6496 bytes
  # short of its required internal heap. Preserve UART and MQTT as two Full
  # identities, with ESP-NOW available in each.
  if [ "${base,,}" = lilygo_tlora_v2_1_1_6_repeater_observer_mqtt ]; then
    role_base=$base
  fi
  printf '%s|%s\n' "${PIO_ENV_BOARD_BY_NAME[$target]:-$target}" "${role_base,,}"
}

get_ordinary_full_priority() {
  local target=$1
  local base=${target%_}
  case "${base,,}" in
    *_observer_mqtt) echo 20 ;;
    *_bridge_espnow) echo 10 ;;
    tbeam_repeater|tbeam_sx1262_repeater|tbeam_sx1276_repeater) echo 0 ;;
    *)
      # G2's deployed Full identity is the observer. Other audited plain
      # targets keep their own identity, with observer sources where needed.
      if is_ordinary_partition_migration_full_target "$target" \
          || is_esp32_full_only_bulk_target "$target" \
          || { supports_esp32_full_shared_espnow "$target" \
               && ! get_unified_full_infrastructure_target "$target" >/dev/null \
               && ! is_mqtt_bridge_target "$target"; }; then
        echo 30
      else
        echo 0
      fi ;;
  esac
}

select_ordinary_full_targets() {
  local target candidate key priority
  local show_owners=0
  if [ "${1:-}" = --owners ]; then show_owners=1; shift; fi
  local -a keys=()
  local -A choice=() best_priority=() owner=() assigned=()
  # A board's plain, MQTT and bridge recipes may be on different workers.
  # Choose against the same complete list as a serial build. Only the worker
  # assigned the winning input emits it, even when an alias maps to a base.
  if [ ${#RELEASE_SHARD_ALL_TARGETS[@]} -gt 0 ]; then
    for target in "$@"; do assigned[$target]=1; done
    set -- "${RELEASE_SHARD_ALL_TARGETS[@]}"
  fi
  for target in "$@"; do
    candidate=$(get_esp32_full_profile_target "$target")
    key=$(get_ordinary_full_group_key "$candidate") || continue
    priority=$(get_ordinary_full_priority "$candidate")
    if [ -z "${choice[$key]+x}" ]; then
      keys+=("$key")
    elif [ "$priority" -le "${best_priority[$key]}" ]; then
      continue
    fi
    choice[$key]=$candidate
    best_priority[$key]=$priority
    owner[$key]=$target
  done
  for key in "${keys[@]}"; do
    if [ ${#RELEASE_SHARD_ALL_TARGETS[@]} -gt 0 ] && [ -z "${assigned[${owner[$key]}]+x}" ]; then
      continue
    fi
    if [ "$show_owners" = 1 ]; then
      printf '%s\n' "${owner[$key]}"
    else
      printf '%s\n' "${choice[$key]}"
    fi
  done
}

# The board menu is for ordinary installations, so use the same Full choices
# as the release matrix instead of asking users to select a transport/default
# alias or an older partition recipe. Exact names remain accepted by direct
# build commands and migration tooling. Preserve other platforms' qualified
# hardware/storage contracts and KISS, which is a separate host-modem role.
get_interactive_build_targets() {
  local target key priority pair_target
  local -a full_targets=() other_keys=()
  local -A other_choice=() other_priority=()
  for target in "${SUPPORTED_PIO_ENVS[@]}"; do
    is_supported_build_env "$target" || continue
    is_redundant_bulk_build_target "$target" && continue
    if [ "${PIO_ENV_PLATFORM_BY_NAME[$target]:-}" = ESP32_PLATFORM ] \
        && supports_esp32_full_build "$target"; then
      full_targets+=("$target")
    else
      key=$target
      priority=0
      # A normal nRF52 target and its generated reduced alias can both build
      # the exact same Full/Reduced pair. Offer that operation once, preferring
      # the ordinary board/role name. The existing resolver preserves distinct
      # deployed IDs and external-storage contracts, so those remain choices.
      if pair_target=$(get_nrf52_sensor_ota_pair_target "$target"); then
        key=$pair_target
        if ! is_lora_ota_only_target "$target"; then priority=1; fi
      fi
      if [ -z "${other_choice[$key]+x}" ]; then
        other_keys+=("$key")
        other_choice[$key]=$target
        other_priority[$key]=$priority
      elif [ "$priority" -gt "${other_priority[$key]}" ]; then
        other_choice[$key]=$target
        other_priority[$key]=$priority
      fi
    fi
  done
  for key in "${other_keys[@]}"; do
    printf '%s\n' "${other_choice[$key]}"
  done
  select_ordinary_full_targets "${full_targets[@]}"
}

has_esp32_full_profile() {
  local target
  local candidate=""

  target=$(get_esp32_full_profile_target "$1")
  candidate=$(get_mqtt_enabled_target "$target") || candidate=""
  if [ -n "$candidate" ] && supports_esp32_full_build "$candidate"; then
    return 0
  fi
  candidate=$(get_mqtt_disabled_target "$target") || candidate=""
  [ -n "$candidate" ] && supports_esp32_full_build "$candidate"
}

run_full_esp32_profile() {
  local profile_label=$1
  local profile_mode=$2
  shift 2
  local targets=("$@")
  local target
  local full_profile_target
  local full_target
  local mqtt_target
  local full_targets=()
  local -A seen_full_targets=()
  local original_meshdebug_override=$MESHDEBUG_OVERRIDE
  local original_packet_logging_override=$PACKET_LOGGING_OVERRIDE
  local original_mqtt_bridge_override=$MQTT_BRIDGE_OVERRIDE
  local original_mqtt_debug_override=$MQTT_DEBUG_OVERRIDE
  local original_firmware_filename_infix=$FIRMWARE_FILENAME_INFIX
  local original_esp32_full_build=$ESP32_FULL_BUILD
  local build_status=0
  local pass_status=0

  for target in "${targets[@]}"; do
    full_profile_target=$(get_esp32_full_profile_target "$target")
    # An earlier exact-identity pass already emitted this release's chosen
    # Full image. Do this before resolving a plain target to its observer
    # source, which would otherwise emit a second OTA identity.
    if { [ "${PARTITION_MIGRATION_FULL_PROFILE_ACTIVE:-0}" = 1 ] \
        && is_ordinary_partition_migration_full_target "$full_profile_target"; } \
        || { [ "${FULL_ONLY_EXACT_PROFILE_ACTIVE:-0}" = 1 ] \
        && is_esp32_full_release_build_target "$full_profile_target"; }; then
      continue
    fi
    # Use the same exact-board choice as single-target auto builds, including
    # historical trailing-underscore recipes such as Heltec T190.
    mqtt_target=$(get_unified_full_infrastructure_target "$full_profile_target") || mqtt_target=""
    if [ -n "$mqtt_target" ]; then
      full_profile_target=$mqtt_target
    fi
    full_target=""
    if [ "$profile_mode" = "fallback" ]; then
      # A matching MQTT environment is emitted once by the unified profile;
      # do not also build its former non-MQTT FULL-logging twin.
      mqtt_target=$(get_mqtt_enabled_target "$full_profile_target") || mqtt_target=""
      if [ -n "$mqtt_target" ] && supports_esp32_full_build "$mqtt_target"; then
        continue
      fi
      full_target=$(get_mqtt_disabled_target "$full_profile_target") || full_target=""
    else
      full_target=$(get_mqtt_enabled_target "$full_profile_target") || full_target=""
    fi
    if [ -z "$full_target" ] || ! supports_esp32_full_build "$full_target"; then
      continue
    fi
    if [ -z "${seen_full_targets[$full_target]+x}" ]; then
      full_targets+=("$full_target")
      seen_full_targets["$full_target"]=1
    fi
  done

  if [ ${#full_targets[@]} -eq 0 ]; then
    if [ "$profile_mode" = "fallback" ]; then
      echo "${profile_label}: every FULL target has a unified WiFi MQTT profile; no logging-only fallback is needed."
    else
      echo "${profile_label}: no WiFi MQTT ESP32 FULL targets resolved; skipping."
    fi
    return 0
  fi

  if [ "$profile_mode" = "fallback" ]; then
    echo "${profile_label}: building ${#full_targets[@]} feature-complete ESP32 fallback target(s) with up to ${ESP32_FULL_MAX_NEIGHBOURS} neighbors (target DRAM limits apply), USB logging on, no available WiFi MQTT sibling, and expanded dual-OTA partitions."
    echo "Fallback artifacts include LoRa OTA and use filename form: name-full-logging-ota-version."
    MESHDEBUG_OVERRIDE="on"
    PACKET_LOGGING_OVERRIDE="on"
    MQTT_BRIDGE_OVERRIDE="off"
    FIRMWARE_FILENAME_INFIX="full-logging"
  else
    echo "${profile_label}: building ${#full_targets[@]} unified feature-complete ESP32 target(s) with up to ${ESP32_FULL_MAX_NEIGHBOURS} neighbors (target DRAM limits apply), USB packet logging, direct WiFi MQTT plus ESP-NOW, and expanded dual-OTA partitions."
    echo "Unified FULL artifacts include LoRa OTA, keep verbose debug off, and use filename form: name-full-usb-wifi-ota-version."
    MESHDEBUG_OVERRIDE="off"
    PACKET_LOGGING_OVERRIDE="on"
    MQTT_BRIDGE_OVERRIDE="on"
    FIRMWARE_FILENAME_INFIX="full-usb-wifi"
  fi
  echo "Flash the matching merged image once to install the expanded partition table."
  MQTT_DEBUG_OVERRIDE="off"
  ESP32_FULL_BUILD=1

  run_logged_build_targets "${full_targets[@]}"
  pass_status=$?
  if [ "$pass_status" -eq 130 ]; then
    build_status=130
  elif [ "$pass_status" -ne 0 ]; then
    build_status=1
  fi

  MESHDEBUG_OVERRIDE=$original_meshdebug_override
  PACKET_LOGGING_OVERRIDE=$original_packet_logging_override
  MQTT_BRIDGE_OVERRIDE=$original_mqtt_bridge_override
  MQTT_DEBUG_OVERRIDE=$original_mqtt_debug_override
  FIRMWARE_FILENAME_INFIX=$original_firmware_filename_infix
  ESP32_FULL_BUILD=$original_esp32_full_build

  return "$build_status"
}

run_full_only_esp32_profile() {
  local targets=("$@")
  local pass_status=0
  local BUILD_PROFILE_EFFECTIVE=full
  local MESHDEBUG_OVERRIDE=off
  local PACKET_LOGGING_OVERRIDE=on
  local MQTT_BRIDGE_OVERRIDE=off
  local MQTT_DEBUG_OVERRIDE=off
  local FIRMWARE_FILENAME_INFIX=full-logging
  local ESP32_FULL_BUILD=1

  if [ ${#targets[@]} -eq 0 ]; then
    return 0
  fi

  echo "FULL-only exact-identity pass: building ${#targets[@]} audited ESP32 target(s) with expanded dual-OTA partitions and USB packet logging."
  echo "These artifacts retain each target's own mOTA identity and use filename form: name-full-logging-ota-version."
  run_logged_build_targets "${targets[@]}"
  pass_status=$?
  if [ "$pass_status" -eq 130 ]; then
    return 130
  fi
  if [ "$pass_status" -ne 0 ]; then
    return 1
  fi
  return 0
}

is_ordinary_partition_migration_full_target() {
  is_esp32_partition_migration_full_target "$1" || return 1
  # G2's plain identity is built only inside its migration package; the
  # observer identity is the one ordinary Full release image for each role.
  case "$1" in
    Station_G2_repeater|Station_G2_room_server) return 1 ;;
  esac
  return 0
}

run_partition_migration_full_esp32_profile() {
  local targets=("$@")
  local target
  local pass_status=0
  local build_status=0
  local BUILD_PROFILE_EFFECTIVE=full
  local -a migration_targets=()
  local -A seen_migration_targets=()
  local original_meshdebug_override=$MESHDEBUG_OVERRIDE
  local original_packet_logging_override=$PACKET_LOGGING_OVERRIDE
  local original_mqtt_bridge_override=$MQTT_BRIDGE_OVERRIDE
  local original_mqtt_debug_override=$MQTT_DEBUG_OVERRIDE
  local original_firmware_filename_infix=$FIRMWARE_FILENAME_INFIX
  local original_esp32_full_build=$ESP32_FULL_BUILD

  for target in "${targets[@]}"; do
    if ! is_ordinary_partition_migration_full_target "$target" \
        || [ -n "${seen_migration_targets[$target]+x}" ]; then
      continue
    fi
    migration_targets+=("$target")
    seen_migration_targets["$target"]=1
  done

  if [ ${#migration_targets[@]} -eq 0 ]; then
    return 0
  fi

  echo "Partition-migration FULL pass: building ${#migration_targets[@]} canonical ESP32 target(s)."
    echo "Each normal-target FULL artifact keeps its mOTA identity; install its reviewed expansion package or merged image before updating an older partition layout."
  MESHDEBUG_OVERRIDE=off
  PACKET_LOGGING_OVERRIDE=on
  MQTT_BRIDGE_OVERRIDE=off
  MQTT_DEBUG_OVERRIDE=off
  FIRMWARE_FILENAME_INFIX=full-logging
  ESP32_FULL_BUILD=1

  run_logged_build_targets "${migration_targets[@]}"
  pass_status=$?
  if [ "$pass_status" -eq 130 ]; then
    build_status=130
  elif [ "$pass_status" -ne 0 ]; then
    build_status=1
  fi

  MESHDEBUG_OVERRIDE=$original_meshdebug_override
  PACKET_LOGGING_OVERRIDE=$original_packet_logging_override
  MQTT_BRIDGE_OVERRIDE=$original_mqtt_bridge_override
  MQTT_DEBUG_OVERRIDE=$original_mqtt_debug_override
  FIRMWARE_FILENAME_INFIX=$original_firmware_filename_infix
  ESP32_FULL_BUILD=$original_esp32_full_build
  return "$build_status"
}

run_full_esp32_build_targets() {
  local profile_mode=$1
  shift
  local targets=("$@")
  local ordinary_full_targets=()
  local full_only_targets=()
  local target
  local profile_name="FULL unified"
  local build_status=0
  local pass_status=0
  local FULL_ONLY_EXACT_PROFILE_ACTIVE=0
  local PARTITION_MIGRATION_FULL_PROFILE_ACTIVE=0

  if [ "${SINGLE_TARGET_FULL_BUILD:-0}" = 1 ]; then
    # A named single-target build is an explicit operator choice. Keep its
    # historical observer/bridge resolution rather than applying bulk release
    # identity selection to it.
    ordinary_full_targets=("${targets[@]}")
  else
    mapfile -t ordinary_full_targets < <(select_ordinary_full_targets "${targets[@]}")
  fi

  if [ "$profile_mode" = "fallback" ]; then
    profile_name="FULL logging fallback"
  fi

  LOGGING_MATRIX_FAILURES=()
  if [ "$profile_mode" = "fallback" ]; then
    run_full_esp32_profile "${profile_name}-only build" "fallback" "${ordinary_full_targets[@]}"
    build_status=$?
  else
    if [ "${SINGLE_TARGET_FULL_BUILD:-0}" != 1 ]; then
      for target in "${ordinary_full_targets[@]}"; do
        if is_esp32_full_release_build_target "$target"; then
          full_only_targets+=("$target")
        fi
      done
      run_full_only_esp32_profile "${full_only_targets[@]}"
      pass_status=$?
      if [ "$pass_status" -eq 130 ]; then return 130; fi
      if [ "$pass_status" -ne 0 ]; then build_status=1; fi
      FULL_ONLY_EXACT_PROFILE_ACTIVE=1
      PARTITION_MIGRATION_FULL_PROFILE_ACTIVE=1
    fi
    run_full_esp32_profile "${profile_name} build" "unified" "${ordinary_full_targets[@]}"
    pass_status=$?
    if [ "$pass_status" -eq 130 ]; then return 130; fi
    if [ "$pass_status" -ne 0 ]; then build_status=1; fi

    run_full_esp32_profile "FULL logging fallback build" "fallback" "${ordinary_full_targets[@]}"
    pass_status=$?
    if [ "$pass_status" -eq 130 ]; then return 130; fi
    if [ "$pass_status" -ne 0 ]; then build_status=1; fi
  fi

  if [ ${#LOGGING_MATRIX_FAILURES[@]} -gt 0 ]; then
    echo "${profile_name}-only build completed with ${#LOGGING_MATRIX_FAILURES[@]} failed build(s):"
    printf '  %s\n' "${LOGGING_MATRIX_FAILURES[@]}"
  elif [ "$build_status" -ne 0 ]; then
    echo "${profile_name}-only build completed with an output/logging error; inspect ${OUTPUT_DIR}/build-logs/."
  else
    echo "${profile_name}-only build completed successfully. Per-target logs are in ${OUTPUT_DIR}/build-logs/."
  fi

  return "$build_status"
}

run_logging_matrix_build_targets() {
  local targets=("$@")
  local target
  local standard_targets=()
  local full_only_targets=()
  local ordinary_full_targets=()
  local original_meshdebug_override=$MESHDEBUG_OVERRIDE
  local original_packet_logging_override=$PACKET_LOGGING_OVERRIDE
  local original_mqtt_bridge_override=$MQTT_BRIDGE_OVERRIDE
  local original_mqtt_debug_override=$MQTT_DEBUG_OVERRIDE
  local original_firmware_filename_infix=$FIRMWARE_FILENAME_INFIX
  local original_esp32_full_build=$ESP32_FULL_BUILD
  local original_profile_build_workers=$PROFILE_BUILD_WORKERS
  local full_only_standard_skip_count=0
  local full_only_exact_count=0
  local partition_migration_full_count=0
  local merged_usb_logging_count=0
  local constrained_merged_logging_count=0
  local build_status=0
  local pass_status=0
  local DEFER_ESP32_PORTABLE_OVERFLOW_TO_FULL=0
  local FULL_ONLY_EXACT_PROFILE_ACTIVE=0
  local PARTITION_MIGRATION_FULL_PROFILE_ACTIVE=0

  if [ ${#targets[@]} -eq 0 ]; then
    echo "No build targets resolved."
    return 1
  fi
  write_release_build_shard_ledgers || return $?
  LOGGING_MATRIX_FAILURES=()
  LOGGING_MATRIX_DEFERRED_TARGETS=()
  mapfile -t ordinary_full_targets < <(select_ordinary_full_targets "${targets[@]}")
  if [ "${REQUIRE_OTA_UPDATES:-0}" = "1" ]; then
    printf '%s\n' "${OTA_EXCLUDED_TARGETS[@]}" > "${OUTPUT_DIR}/ota-excluded-targets.txt"
  fi
  PROFILE_BUILD_WORKERS=$OPTION3_BUILD_WORKERS
  echo "Option 3 PlatformIO policy: one target build at a time, ${OPTION3_PIO_JOBS} compiler job(s) inside that process."

  for target in "${targets[@]}"; do
    if is_esp32_full_release_build_target "$target"; then
      # Full companion environments already select their complete profile in
      # build_firmware, so keep them in the ordinary pass to preserve their
      # established companion-specific recipe.
      if is_companion_radio_full_target "$target"; then
        standard_targets+=("$target")
      fi
      continue
    fi
    if is_mqtt_bridge_target "$target"; then
      continue
    fi
    if requires_esp32_full_cli_profile "$target"; then
      full_only_standard_skip_count=$((full_only_standard_skip_count + 1))
    else
      standard_targets+=("$target")
      if uses_merged_standard_usb_logging "$target"; then
        merged_usb_logging_count=$((merged_usb_logging_count + 1))
        if is_logging_size_constrained_target "$target"; then
          constrained_merged_logging_count=$((constrained_merged_logging_count + 1))
        fi
      fi
    fi
  done

  for target in "${ordinary_full_targets[@]}"; do
    if is_esp32_full_release_build_target "$target" \
        && ! is_companion_radio_full_target "$target"; then
      full_only_targets+=("$target")
      full_only_exact_count=$((full_only_exact_count + 1))
    fi
  done

  echo "Profile 1/2: building ${#standard_targets[@]} standard target(s); ${merged_usb_logging_count} embed runtime-controlled USB logging in the ordinary artifact."
  if [ "$constrained_merged_logging_count" -gt 0 ]; then
    echo "Keeping verbose MESH_DEBUG off for ${constrained_merged_logging_count} size-constrained STM32 target(s); packet logging remains available at runtime."
  fi
  if [ "$full_only_standard_skip_count" -gt 0 ]; then
    echo "Deferring ${full_only_standard_skip_count} ESP32 ESP-NOW target(s) to their FULL logging fallback; its persistent USB gate also provides normal output-off operation."
  fi
  if [ "$full_only_exact_count" -gt 0 ]; then
    echo "Publishing ${full_only_exact_count} ESP32 target(s) as their exact-identity FULL release only; explicit --standard remains available for recovery."
  fi
  echo "ESP32 ordinary releases contain only Full node images; expansion/recovery tools are packaged separately."
  ESP32_FULL_BUILD=0
  MESHDEBUG_OVERRIDE=""
  PACKET_LOGGING_OVERRIDE=""
  MQTT_BRIDGE_OVERRIDE="off"
  FIRMWARE_FILENAME_INFIX=""
  if [ ${#standard_targets[@]} -gt 0 ]; then
    DEFER_ESP32_PORTABLE_OVERFLOW_TO_FULL=1
    run_logged_build_targets "${standard_targets[@]}"
    pass_status=$?
    DEFER_ESP32_PORTABLE_OVERFLOW_TO_FULL=0
    if [ "$pass_status" -eq 130 ]; then return 130; fi
    if [ "$pass_status" -ne 0 ]; then build_status=1; fi
  fi

  run_full_only_esp32_profile "${full_only_targets[@]}"
  pass_status=$?
  if [ "$pass_status" -eq 130 ]; then return 130; fi
  if [ "$pass_status" -ne 0 ]; then build_status=1; fi

  PARTITION_MIGRATION_FULL_PROFILE_ACTIVE=1

  FULL_ONLY_EXACT_PROFILE_ACTIVE=1
  run_full_esp32_profile "FULL unified pass" "unified" "${ordinary_full_targets[@]}"
  pass_status=$?
  if [ "$pass_status" -eq 130 ]; then return 130; fi
  if [ "$pass_status" -ne 0 ]; then build_status=1; fi

  run_full_esp32_profile "FULL logging fallback pass" "fallback" "${ordinary_full_targets[@]}"
  pass_status=$?
  if [ "$pass_status" -eq 130 ]; then return 130; fi
  if [ "$pass_status" -ne 0 ]; then build_status=1; fi

  MESHDEBUG_OVERRIDE=$original_meshdebug_override
  PACKET_LOGGING_OVERRIDE=$original_packet_logging_override
  MQTT_BRIDGE_OVERRIDE=$original_mqtt_bridge_override
  MQTT_DEBUG_OVERRIDE=$original_mqtt_debug_override
  FIRMWARE_FILENAME_INFIX=$original_firmware_filename_infix
  ESP32_FULL_BUILD=$original_esp32_full_build
  PROFILE_BUILD_WORKERS=$original_profile_build_workers

  if [ ${#LOGGING_MATRIX_DEFERRED_TARGETS[@]} -gt 0 ]; then
    echo "${#LOGGING_MATRIX_DEFERRED_TARGETS[@]} standard ESP32 target(s) exceeded the portable OTA slot and were deferred to the expanded FULL pass:"
    printf '  %s\n' "${LOGGING_MATRIX_DEFERRED_TARGETS[@]}"
  fi
  if [ ${#LOGGING_MATRIX_FAILURES[@]} -gt 0 ]; then
    echo "Logging matrix completed with ${#LOGGING_MATRIX_FAILURES[@]} failed build(s):"
    printf '  %s\n' "${LOGGING_MATRIX_FAILURES[@]}"
  elif [ "$build_status" -ne 0 ]; then
    echo "Logging matrix completed with an output/logging error; inspect ${OUTPUT_DIR}/build-logs/."
  else
    echo "Logging matrix completed successfully. Per-target logs are in ${OUTPUT_DIR}/build-logs/."
  fi

  return "$build_status"
}

validate_command() {
  case "$1" in
    build-firmware)
      if [ "$#" -lt 2 ]; then
        echo "usage: $0 build-firmware <target>"
        exit 1
      fi
      ;;
    build-matching-firmwares)
      if [ -z "${2:-}" ]; then
        echo "usage: $0 build-matching-firmwares <build-match-spec>"
        exit 1
      fi
      ;;
    *)
      # Bulk commands have no required positional arguments; the helper keeps
      # that command set in sync with target resolution.
      if ! is_bulk_build_command "$1"; then
        global_usage
        exit 1
      fi
      ;;
  esac
}

run_auto_two_pass_build() {
  local target=$1
  # nRF52 no longer treats a reduced success as a fallback for a failed full
  # option. The same strict pairing policy covers explicit and matrix builds.
  if is_nrf52_sensor_ota_pair_target "$target"; then
    run_nrf52_sensor_ota_pair "$target"
    return $?
  fi
  local fallback_target=$AUTO_REDUCED_FALLBACK_TARGET
  local original_esp32_full_build=$ESP32_FULL_BUILD
  local original_build_profile_effective=$BUILD_PROFILE_EFFECTIVE
  local original_firmware_filename_infix=$FIRMWARE_FILENAME_INFIX
  local original_skip_declared_reductions=$SKIP_DECLARED_REDUCTIONS
  local original_complete_ota_first_pass=$COMPLETE_OTA_FIRST_PASS
  local original_firmware_output_env_name=$FIRMWARE_OUTPUT_ENV_NAME
  local build_status=0

  if [ "$AUTO_PREFER_FULL_BUILD" = "1" ]; then
    ESP32_FULL_BUILD=1
    BUILD_PROFILE_EFFECTIVE="full"
    FIRMWARE_FILENAME_INFIX="full"
    SKIP_DECLARED_REDUCTIONS=0
    COMPLETE_OTA_FIRST_PASS=0
    FIRMWARE_OUTPUT_ENV_NAME=""
    echo "Auto pass 1/2: building the complete expanded-partition profile for ${target}."
  else
    ESP32_FULL_BUILD=0
    BUILD_PROFILE_EFFECTIVE="auto"
    FIRMWARE_FILENAME_INFIX="full-ota"
    SKIP_DECLARED_REDUCTIONS=1
    COMPLETE_OTA_FIRST_PASS=1
    if [ "$AUTO_PUBLISH_REDUCED_SECOND_PASS" = "1" ]; then
      FIRMWARE_OUTPUT_ENV_NAME=${PIO_ENV_COMPLETE_OTA_BASE_BY_NAME[$target]:-${target%_lora_ota_no_external_sensors}}
    else
      FIRMWARE_OUTPUT_ENV_NAME=""
    fi
    echo "Auto pass 1/2: building complete LoRa OTA for ${target} without declared feature reductions."
  fi

  if build_firmware "$target"; then
    build_status=0
  else
    build_status=$?
  fi

  if [ "$build_status" -eq 42 ]; then
    if [ -z "$fallback_target" ]; then
      echo "The complete image is too large and ${target} has no supported reduced LoRa OTA recipe."
      build_status=1
    else
      echo "Auto pass 1 exceeded measured flash/partition capacity; pass 2 is rebuilding ${fallback_target} with the standard reduced LoRa OTA recipe."
      ESP32_FULL_BUILD=0
      BUILD_PROFILE_EFFECTIVE="standard"
      FIRMWARE_FILENAME_INFIX="reduced-ota"
      SKIP_DECLARED_REDUCTIONS=0
      COMPLETE_OTA_FIRST_PASS=0
      FIRMWARE_OUTPUT_ENV_NAME=""
      if build_firmware "$fallback_target"; then
        build_status=0
      else
        build_status=$?
      fi
      if [ "$build_status" -eq 0 ]; then
        echo "Auto pass 2 succeeded: ${fallback_target} (reduced LoRa OTA)."
      fi
    fi
  elif [ "$build_status" -ne 0 ]; then
    echo "Auto pass 1 failed for a non-size reason; refusing to hide the compiler or capability failure with a reduced build."
  elif [ "$AUTO_PUBLISH_REDUCED_SECOND_PASS" = "1" ] \
      && [ -n "$fallback_target" ]; then
    echo "Auto pass 1 succeeded. Internal-flash nRF52 repeater/room-server policy also publishes a reduced LoRa OTA image with more delta-staging headroom."
    ESP32_FULL_BUILD=0
    BUILD_PROFILE_EFFECTIVE="standard"
    FIRMWARE_FILENAME_INFIX="reduced-ota"
    SKIP_DECLARED_REDUCTIONS=0
    COMPLETE_OTA_FIRST_PASS=0
    FIRMWARE_OUTPUT_ENV_NAME=""
    if build_firmware "$fallback_target"; then
      build_status=0
      echo "Auto pass 2 succeeded: ${fallback_target} (reduced LoRa OTA)."
    else
      build_status=$?
    fi
  else
    echo "Auto pass 1 succeeded; no reductions were needed."
  fi

  ESP32_FULL_BUILD=$original_esp32_full_build
  BUILD_PROFILE_EFFECTIVE=$original_build_profile_effective
  FIRMWARE_FILENAME_INFIX=$original_firmware_filename_infix
  SKIP_DECLARED_REDUCTIONS=$original_skip_declared_reductions
  COMPLETE_OTA_FIRST_PASS=$original_complete_ota_first_pass
  FIRMWARE_OUTPUT_ENV_NAME=$original_firmware_output_env_name
  return "$build_status"
}

run_command() {
  # All build commands share execution after validation resolves their target list.
  if [ "$AUTO_PREFER_FULL_BUILD" = "1" ] \
      || [ "$AUTO_COMPLETE_FIRST_PASS" = "1" ]; then
    run_auto_two_pass_build "${RESOLVED_BUILD_TARGETS[0]}"
    return $?
  fi

  if [ "$EXACT_IDENTITY_FULL_BUILD" = "1" ]; then
    run_full_only_esp32_profile "${RESOLVED_BUILD_TARGETS[@]}"
    return $?
  fi

  if [ "$SINGLE_TARGET_FULL_BUILD" = "1" ]; then
    run_full_esp32_build_targets "all" "${RESOLVED_BUILD_TARGETS[@]}"
    return $?
  fi

  if is_logging_matrix_command "$1"; then
    run_logging_matrix_build_targets "${RESOLVED_BUILD_TARGETS[@]}"
    return $?
  fi

  if is_full_esp32_command "$1"; then
    run_full_esp32_build_targets "all" "${RESOLVED_BUILD_TARGETS[@]}"
    return $?
  fi

  if is_full_esp32_logging_command "$1"; then
    run_full_esp32_build_targets "fallback" "${RESOLVED_BUILD_TARGETS[@]}"
    return $?
  fi

  if is_build_command "$1"; then
    run_resolved_build_targets "${RESOLVED_BUILD_TARGETS[@]}"
    return $?
  fi

  global_usage
  exit 1
}

get_build_project_dir() {
  local script_path=${BASH_SOURCE[0]}
  local script_dir

  if [[ "$script_path" != /* ]]; then
    script_path="${PWD}/${script_path}"
  fi
  script_dir=${script_path%/*}
  (cd -- "$script_dir" && pwd -P)
}

get_background_build_dir() {
  local base_dir=${1:-$PWD}
  local configured_dir=$BUILD_BACKGROUND_DIR

  if [ -z "$configured_dir" ]; then
    configured_dir="${OUTPUT_DIR%/}.background-builds"
  fi
  if [[ "$configured_dir" != /* ]]; then
    configured_dir="${base_dir}/${configured_dir}"
  fi
  printf '%s\n' "$configured_dir"
}

canonicalize_background_build_dir() {
  local configured_dir=$1
  local canonical_dir

  if [ -z "$configured_dir" ] || [ "$configured_dir" = "/" ]; then
    echo "Refusing unsafe background build directory: ${configured_dir}" >&2
    return 1
  fi
  mkdir -p -- "$configured_dir" || return $?
  canonical_dir=$(cd -- "$configured_dir" && pwd -P) || return $?
  if [ -z "$canonical_dir" ] || [ "$canonical_dir" = "/" ]; then
    echo "Refusing unsafe canonical background build directory: ${canonical_dir}" >&2
    return 1
  fi
  printf '%s\n' "$canonical_dir"
}

write_background_build_status() {
  local state=$1
  local exit_code=${2:-}
  local status_tmp="${BUILD_BACKGROUND_STATUS_FILE}.$$"

  {
    printf 'job=%s\n' "$BUILD_BACKGROUND_JOB_ID"
    printf 'state=%s\n' "$state"
    printf 'backend=%s\n' "$BUILD_BACKGROUND_BACKEND"
    printf 'pid=%s\n' "$$"
    printf 'started=%s\n' "$BUILD_BACKGROUND_STARTED_AT"
    printf 'updated=%s\n' "$(date --iso-8601=seconds)"
    if [ -n "$exit_code" ]; then
      printf 'exit_code=%s\n' "$exit_code"
    fi
    printf 'working_directory=%s\n' "$PWD"
    printf 'output_directory=%s\n' "$OUTPUT_DIR"
    printf 'source_commit=%s\n' "$(git rev-parse HEAD)"
    printf 'firmware_version=%s\n' "${FIRMWARE_VERSION:-}"
    printf 'firmware_profile=%s\n' "$FIRMWARE_PROFILE_OVERRIDE"
    printf 'radio_frequency=%s\n' "$RADIO_FREQ_OVERRIDE"
    printf 'radio_bandwidth=%s\n' "$RADIO_BW_OVERRIDE"
    printf 'radio_sf=%s\n' "$RADIO_SF_OVERRIDE"
    printf 'radio_cr=%s\n' "$RADIO_CR_OVERRIDE"
    printf 'log=%s\n' "$BUILD_BACKGROUND_LOG_FILE"
  } > "$status_tmp"
  mv -f -- "$status_tmp" "$BUILD_BACKGROUND_STATUS_FILE"
}

finish_background_build() {
  local exit_code=$1
  local state="failed"

  if [ "$exit_code" -eq 0 ]; then
    state="completed"
  fi
  write_background_build_status "$state" "$exit_code"
  echo "Background build ${BUILD_BACKGROUND_JOB_ID} ${state} (exit ${exit_code})."
  echo "Log: ${BUILD_BACKGROUND_LOG_FILE}"
  return 0
}

setup_background_build_worker() {
  if [ "$BUILD_BACKGROUND_ACTIVE" != "1" ]; then
    return 0
  fi
  if ! [[ "$BUILD_BACKGROUND_JOB_ID" =~ ^meshcore-build-[A-Za-z0-9_.@-]+$ ]]; then
    echo "Invalid background build job id: ${BUILD_BACKGROUND_JOB_ID}" >&2
    return 1
  fi
  BUILD_BACKGROUND_DIR=$(canonicalize_background_build_dir "$BUILD_BACKGROUND_DIR") \
    || return $?
  BUILD_BACKGROUND_LOG_FILE="${BUILD_BACKGROUND_DIR}/${BUILD_BACKGROUND_JOB_ID}.log"
  BUILD_BACKGROUND_STATUS_FILE="${BUILD_BACKGROUND_DIR}/${BUILD_BACKGROUND_JOB_ID}.status"
  BUILD_BACKGROUND_STARTED_AT=$(date --iso-8601=seconds)
  : >> "$BUILD_BACKGROUND_LOG_FILE" || return $?
  exec > >(tee -a -- "$BUILD_BACKGROUND_LOG_FILE") 2>&1
  write_background_build_status "starting"
  echo "Background build: ${BUILD_BACKGROUND_JOB_ID}"
  echo "Working directory: ${PWD}"
  echo "Log: ${BUILD_BACKGROUND_LOG_FILE}"
}

background_systemd_available() {
  command -v systemd-run >/dev/null 2>&1 \
    && command -v systemctl >/dev/null 2>&1 \
    && systemctl --user show-environment >/dev/null 2>&1
}

read_background_build_state() {
  local status_file=$1
  local key value

  if ! [ -s "$status_file" ]; then
    return 1
  fi
  while IFS='=' read -r key value; do
    if [ "$key" = "state" ]; then
      printf '%s\n' "$value"
      return 0
    fi
  done < "$status_file"
  return 1
}

wait_for_background_worker_handoff() {
  local status_file=$1
  local max_attempts=${2:-100}
  local attempt state=""

  BUILD_BACKGROUND_HANDOFF_STATE=""
  for ((attempt = 0; attempt < max_attempts; attempt++)); do
    state=$(read_background_build_state "$status_file" 2>/dev/null) || state=""
    case "$state" in
      running|completed)
        BUILD_BACKGROUND_HANDOFF_STATE=$state
        return 0
        ;;
      failed)
        BUILD_BACKGROUND_HANDOFF_STATE=$state
        return 1
        ;;
    esac
    sleep 0.1
  done
  BUILD_BACKGROUND_HANDOFF_STATE="timeout"
  return 124
}

launch_background_build() {
  local project_dir script_path background_dir command_name timestamp job_id
  local variable_name variable_value handoff_status
  local status_file
  local -a worker_environment=()
  local -a forwarded_environment=(
    PATH HOME USER LOGNAME SHELL LANG LC_ALL LC_CTYPE TMPDIR VIRTUAL_ENV
    XDG_CACHE_HOME XDG_CONFIG_HOME
    PLATFORMIO_CORE_DIR PLATFORMIO_BUILD_DIR PLATFORMIO_BUILD_FLAGS
    PLATFORMIO_BUILD_UNFLAGS PLATFORMIO_BUILD_SRC_FILTER
    PLATFORMIO_EXTRA_SCRIPTS DISABLE_DEBUG OPTION3_PIO_JOBS OUTPUT_DIR
    CCACHE_DIR CCACHE_MAXSIZE CCACHE_DISABLE MESHCORE_CCACHE_AUTO_INSTALL
    MESHCORE_RELEASE_SHARD_INDEX MESHCORE_RELEASE_SHARD_COUNT
    FIRMWARE_VERSION FIRMWARE_BUILD_NUMBER BUILD_PROFILE_OVERRIDE
    BUILD_PROFILE_EXPLICIT SINGLE_TARGET_FULL_BUILD EXACT_IDENTITY_FULL_BUILD FIRMWARE_PROFILE_OVERRIDE
    MESHDEBUG_OVERRIDE PACKET_LOGGING_OVERRIDE MQTT_BRIDGE_OVERRIDE
    MQTT_DEBUG_OVERRIDE RADIO_SETTING_TITLE RADIO_FREQ_OVERRIDE
    RADIO_BW_OVERRIDE RADIO_SF_OVERRIDE RADIO_CR_OVERRIDE
    RESUME_BUILD_OUTPUT KISS_MODE_OVERRIDE REQUIRE_OTA_UPDATES
    SSL_CERT_FILE SSL_CERT_DIR REQUESTS_CA_BUNDLE CURL_CA_BUNDLE
    GIT_CONFIG_GLOBAL
  )

  if [ "$BUILD_BACKGROUND_ACTIVE" = "1" ]; then
    echo "Refusing to detach an already detached background worker." >&2
    return 1
  fi
  if ! background_systemd_available; then
    echo "--background requires a running systemd user manager (systemd-run --user)." >&2
    echo "Run this build in the foreground or enable the user systemd service manager." >&2
    return 1
  fi

  project_dir=$(get_build_project_dir) || return $?
  script_path="${project_dir}/${BASH_SOURCE[0]##*/}"
  background_dir=$(get_background_build_dir "$project_dir")
  background_dir=$(canonicalize_background_build_dir "$background_dir") \
    || return $?

  command_name=${1//[^A-Za-z0-9_.@-]/-}
  timestamp=$(date '+%Y%m%d-%H%M%S')
  job_id="meshcore-build-${command_name}-${timestamp}-$$"

  worker_environment+=(
    "BUILD_BACKGROUND_ACTIVE=1"
    "BUILD_BACKGROUND_CONFIG_RESOLVED=1"
    "BUILD_BACKGROUND_JOB_ID=${job_id}"
    "BUILD_BACKGROUND_DIR=${background_dir}"
    "BUILD_BACKGROUND_BACKEND=systemd"
    "OUTPUT_POLICY_EXPLICIT=1"
  )
  # env -i below prevents stale variables in the user service manager (most
  # importantly DISABLE_DEBUG) from changing the detached build. Always give
  # the worker a usable PATH and HOME, then copy only this explicit allowlist.
  # Credentials and proxy URLs are deliberately not placed in the transient
  # unit's command line, where service inspection could expose them.
  worker_environment+=(
    "PATH=${PATH:-/usr/local/bin:/usr/bin:/bin}"
    "HOME=${HOME:?HOME is required for a background build}"
  )
  for variable_name in "${forwarded_environment[@]}"; do
    case "$variable_name" in
      PATH|HOME) continue ;;
    esac
    if [[ -v $variable_name ]]; then
      variable_value=${!variable_name}
      worker_environment+=("${variable_name}=${variable_value}")
    fi
  done

  if ! systemd-run --user --quiet \
      --collect \
      --unit="$job_id" \
      --description="MeshCore firmware build: ${1}" \
      --service-type=exec \
      --working-directory="$project_dir" \
      /usr/bin/env -i "${worker_environment[@]}" \
      /usr/bin/bash "$script_path" "$@"; then
    echo "Failed to start background build ${job_id}." >&2
    return 1
  fi

  status_file="${background_dir}/${job_id}.status"
  if wait_for_background_worker_handoff "$status_file"; then
    handoff_status=0
  else
    handoff_status=$?
  fi
  if [ "$BUILD_BACKGROUND_HANDOFF_STATE" != "timeout" ]; then
    printf '%s\n' "$job_id" > "${background_dir}/latest-job"
  fi
  if [ "$handoff_status" -ne 0 ]; then
    if [ "$BUILD_BACKGROUND_HANDOFF_STATE" = "failed" ]; then
      echo "Background build ${job_id} failed during startup." >&2
      echo "Result status: ${status_file}" >&2
      echo "Build log: ${background_dir}/${job_id}.log" >&2
    else
      echo "Background build ${job_id} was accepted by systemd, but its worker did not acquire the build lock within 10 seconds." >&2
      echo "Inspect: journalctl --user -u ${job_id}.service" >&2
    fi
    return 1
  fi

  echo "Started background build: ${job_id}"
  echo "Status: systemctl --user status ${job_id}.service"
  echo "Live journal: journalctl --user -u ${job_id}.service -f"
  echo "Build log: ${background_dir}/${job_id}.log"
  echo "Result status: ${background_dir}/${job_id}.status"
}

is_git_for_windows() {
  case "${MSYSTEM:-}" in
    MINGW*|UCRT*|MSYS|CLANG*) return 0 ;;
    *) return 1 ;;
  esac
}

acquire_build_script_lock() {
  local project_dir lock_path owner=""

  if [ -n "$BUILD_SCRIPT_LOCK_FD" ]; then
    return 0
  fi
  project_dir=$(get_build_project_dir) || return $?
  mkdir -p -- "${project_dir}/.pio" || return $?
  lock_path="${project_dir}/.pio/build-sh.lock"
  if is_git_for_windows; then
    # Git for Windows lacks flock. Keep both locks in one native process
    # so native file descriptors never have to cross the MSYS boundary.
    local reply
    coproc WIN_GUARD { python3 -u "$project_dir/scripts/windows_build_lock.py" \
      "$lock_path" "$project_dir/.pio/esp32-platformio-packages.lock"; }
    WINDOWS_BUILD_LOCK_PID=$WIN_GUARD_PID
    BUILD_SCRIPT_LOCK_FD=${WIN_GUARD[1]}
    if ! read -r -u "${WIN_GUARD[0]}" reply || [[ "${reply%$'\r'}" != locked ]]; then
      wait "$WINDOWS_BUILD_LOCK_PID" || true
      WINDOWS_BUILD_LOCK_PID=""
      BUILD_SCRIPT_LOCK_FD=""
      return 1
    fi
    return 0
  fi
  exec {BUILD_SCRIPT_LOCK_FD}>> "$lock_path" || return $?
  if ! flock -n "$BUILD_SCRIPT_LOCK_FD"; then
    owner=$(<"$lock_path")
    echo "Another build.sh firmware build owns this checkout's PlatformIO lock." >&2
    if [ -n "$owner" ]; then
      echo "Lock owner: ${owner}" >&2
    fi
    exec {BUILD_SCRIPT_LOCK_FD}>&-
    BUILD_SCRIPT_LOCK_FD=""
    return 1
  fi
  printf 'pid=%s job=%s started=%s\n' \
    "$$" "${BUILD_BACKGROUND_JOB_ID:-foreground}" "$(date --iso-8601=seconds)" \
    > "$lock_path"
}

release_build_script_lock() {
  if [ -z "$BUILD_SCRIPT_LOCK_FD" ]; then
    return 0
  fi
  if [ -n "$WINDOWS_BUILD_LOCK_PID" ]; then
    exec {BUILD_SCRIPT_LOCK_FD}>&-
    wait "$WINDOWS_BUILD_LOCK_PID"
    WINDOWS_BUILD_LOCK_PID=""
  else
    flock -u "$BUILD_SCRIPT_LOCK_FD" || true
    exec {BUILD_SCRIPT_LOCK_FD}>&-
  fi
  BUILD_SCRIPT_LOCK_FD=""
}

main() {
  local run_status=0

  if ! parse_cli_options "$@"; then
    exit 1
  fi
  set -- "${PARSED_COMMAND_ARGS[@]}"
  if [ "$STM32_FHSS_ONLY" = 1 ]; then
    case "${1:-}:${2:-}" in
      build-firmware:RAK_3x72_companion_radio_usb|build-firmware:Tiny_Relay_companion_radio_usb|\
      build-firmware:wio-e5_companion_radio_usb|build-firmware:wio-e5-mini_companion_radio_usb|\
      build-firmware:wio-e5-mini_repeater) ;;
      *)
        echo "--fhss-only supports STM32WL USB Companions and the Wio-E5 Mini repeater." >&2
        exit 1
        ;;
    esac
  fi


  case "${1:-}" in
    help|usage|-h|--help)
      if [ "$BUILD_BACKGROUND_REQUESTED" = "1" ]; then
        echo "--background is valid only with a firmware build command." >&2
        exit 1
      fi
      global_usage
      exit 0
      ;;
    list|-l)
      if [ "$BUILD_BACKGROUND_REQUESTED" = "1" ]; then
        echo "--background is valid only with a firmware build command." >&2
        exit 1
      fi
      init_project_context
      get_pio_envs
      exit 0
      ;;
    get-companion-firmwares-to-build|get-repeater-firmwares-to-build|get-room-server-firmwares-to-build)
      if [ "$BUILD_BACKGROUND_REQUESTED" = "1" ]; then
        echo "--background is valid only with a firmware build command." >&2
        exit 1
      fi
      init_project_context
      print_release_firmware_targets "$1"
      exit $?
      ;;
  esac

  if [ $# -gt 0 ]; then
    validate_command "$@"
  fi
  validate_release_build_shard "${1:-}" || exit 1

  # Hold one checkout-wide lock from PlatformIO configuration discovery through
  # the final target. Detached and foreground builds must never share or clean
  # the same .pio/build tree concurrently.
  if ! acquire_build_script_lock; then
    exit 1
  fi
  if [ "$BUILD_BACKGROUND_ACTIVE" = "1" ]; then
    write_background_build_status "running"
  fi

  init_project_context

  if [ "$BUILD_BACKGROUND_CONFIG_RESOLVED" = "1" ]; then
    echo "Using build settings resolved by the background launcher."
  elif [ -n "$RADIO_PRESET_SELECTION" ]; then
    if ! apply_cli_radio_preset "$RADIO_PRESET_SELECTION"; then
      exit 1
    fi
  else
    resolve_usa_cascadia_radio_default
  fi

  if [ $# -eq 0 ]; then
    if ! [ -t 0 ]; then
      echo "No command provided and no interactive terminal is available."
      global_usage
      exit 1
    fi

    INTERACTIVE_BUILD_SELECTION=1
    prompt_for_build_mode
    if [ "$SINGLE_TARGET_FULL_BUILD" = "1" ]; then
      echo "Skipping separate debug and MQTT prompts; FULL everything enables USB logging and WiFi MQTT + ESP-NOW where the hardware supports it."
    elif is_automatic_profile_command "${SELECTED_COMMAND_ARGS[0]}"; then
      if is_logging_matrix_command "${SELECTED_COMMAND_ARGS[0]}"; then
        echo "Skipping debug and MQTT prompts; this action builds standard artifacts with merged runtime USB logging and unified FULL profiles automatically."
      elif is_full_esp32_logging_command "${SELECTED_COMMAND_ARGS[0]}"; then
        echo "Skipping debug and MQTT prompts; this action builds only logging fallbacks for FULL targets without WiFi MQTT."
      else
        echo "Skipping debug and MQTT prompts; this action builds unified FULL USB + WiFi profiles and required logging fallbacks."
      fi
    else
      prompt_for_mqtt_bridge_build_setting
      if [ "${MQTT_BRIDGE_OVERRIDE,,}" == "on" ]; then
        MESHDEBUG_OVERRIDE="off"
        PACKET_LOGGING_OVERRIDE="off"
        MQTT_DEBUG_OVERRIDE="off"
        echo "MQTT bridge selected; USB debug and packet logging are disabled."
      else
        prompt_for_debug_build_settings
      fi
    fi
    prompt_for_radio_build_settings
    prompt_for_firmware_profile_settings
    set -- "${SELECTED_COMMAND_ARGS[@]}"
    validate_command "$@"
  fi

  if ! resolve_command_targets "$@"; then
    exit 1
  fi
  if ! is_automatic_profile_command "$1" && [ -n "$MQTT_BRIDGE_OVERRIDE" ]; then
    if ! normalize_resolved_targets_for_mqtt "$1"; then
      exit 1
    fi
  fi
  if ! configure_effective_build_profile "$1"; then
    exit 1
  fi

  refresh_firmware_version_tags
  prompt_for_resolved_firmware_version
  if is_automatic_profile_command "$1" \
      || [ "$SINGLE_TARGET_FULL_BUILD" = "1" ]; then
    if is_logging_matrix_command "$1"; then
      prompt_for_logging_matrix_output_policy "resume"
    else
      prompt_for_logging_matrix_output_policy "clean"
    fi
  else
    # Single-target builds still clean by default, but an explicit output
    # policy must survive profile selection just as it does for a matrix.
    if [ "$OUTPUT_POLICY_EXPLICIT" -eq 1 ]; then
      normalize_resume_build_output
    else
      RESUME_BUILD_OUTPUT=0
    fi
  fi

  if [ "$INTERACTIVE_BUILD_SELECTION" = "1" ] \
      && [ "$BUILD_BACKGROUND_EXPLICIT" != "1" ]; then
    prompt_for_background_build_mode
  fi
  if [ "$BUILD_BACKGROUND_REQUESTED" = "1" ]; then
    # The systemd worker reacquires this lock before invoking PlatformIO.
    release_build_script_lock
    launch_background_build "$@"
    exit $?
  fi

  prepare_output_dir
  run_command "$@"
  run_status=$?
  release_build_script_lock
  return "$run_status"
}

if [[ "${BASH_SOURCE[0]}" == "$0" ]]; then
  if is_git_for_windows; then
    # Prefer an explicitly installed PlatformIO, then its standard venv.
    if ! command -v pio >/dev/null; then
      core_dir=$(cygpath -u "${PLATFORMIO_CORE_DIR:-$HOME/.platformio}")
      export PATH="$core_dir/penv/Scripts:$PATH"
    fi
    if ! command -v pio >/dev/null; then
      echo "Install PlatformIO Core or add pio.exe to PATH." >&2
      exit 1
    fi
    pio_dir=$(dirname -- "$(command -v pio)")
    if [ -x "$pio_dir/python.exe" ]; then
      export PATH="$pio_dir:$PATH"
    fi
    export PATH="$(get_build_project_dir)/scripts/windows:$PATH"
    export PYTHONUTF8=1
  fi
  if [ "$BUILD_BACKGROUND_ACTIVE" = "1" ]; then
    if ! setup_background_build_worker; then
      exit 1
    fi
    trap 'finish_background_build "$?"' EXIT
  fi
  main "$@"
fi
