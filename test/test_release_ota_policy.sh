#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
source build.sh

fail() { echo "test_release_ota_policy: $*" >&2; exit 1; }

# Exercise release resolution without starting PlatformIO. This inventory
# includes a personal USB Companion and infrastructure on the same platform.
PIO_ENV_PLATFORM_BY_NAME[nrf_repeater]=NRF52_PLATFORM
PIO_ENV_PLATFORM_BY_NAME[esp_companion_radio_full]=ESP32_PLATFORM
PIO_ENV_PLATFORM_BY_NAME[rp_companion_radio_usb]=RP2040_PLATFORM
PIO_ENV_PLATFORM_BY_NAME[rp_repeater]=RP2040_PLATFORM
PIO_ENV_PLATFORM_BY_NAME[stm_sensor]=STM32_PLATFORM
resolve_bulk_command_targets() {
  RESOLVED_BUILD_TARGETS=(nrf_repeater esp_companion_radio_full
                         rp_companion_radio_usb rp_repeater stm_sensor)
}
sort_build_targets_by_platform_and_name() { printf '%s\n' "$@"; }
validate_build_target() { return 0; }

REQUIRE_OTA_UPDATES=""
resolve_command_targets build-firmwares-logging-matrix >/dev/null
[ "$REQUIRE_OTA_UPDATES" = 1 ] || fail "option 3 did not require infrastructure OTA"
[ "${#RESOLVED_BUILD_TARGETS[@]}" = 3 ] || fail "wrong release inventory"
[[ " ${RESOLVED_BUILD_TARGETS[*]} " == *" rp_companion_radio_usb "* ]] \
  || fail "USB-updated Companion was excluded"
[ "${#OTA_EXCLUDED_TARGETS[@]}" = 2 ] || fail "missing exclusion report"

# KISS is a host-controlled modem, so including it in a logging build does
# not turn it into a self-updating infrastructure node. Its cable-only
# maintenance path must not reject an otherwise valid KISS artifact.
REQUIRE_OTA_UPDATES=1
requires_wireless_self_update Heltec_t096_kiss_modem \
  && fail "KISS modem incorrectly requires wireless self-update"
requires_wireless_self_update nrf_repeater \
  || fail "standalone nRF repeater lost wireless self-update requirement"
requires_wireless_self_update esp_companion_radio_full \
  && fail "Companion incorrectly requires wireless self-update"

parse_cli_options build-firmwares-logging-matrix --allow-no-ota
resolve_command_targets "${PARSED_COMMAND_ARGS[@]}" >/dev/null
[ "${#RESOLVED_BUILD_TARGETS[@]}" = 5 ] || fail "development override lost targets"

parse_cli_options build-firmware rp_repeater --require-ota
if resolve_command_targets "${PARSED_COMMAND_ARGS[@]}" >/dev/null; then
  fail "explicit cable-only infrastructure build passed OTA requirement"
fi
resolve_command_targets build-firmware rp_companion_radio_usb >/dev/null
[ "${#RESOLVED_BUILD_TARGETS[@]}" = 1 ] || fail "explicit USB Companion was rejected"

# The portable OTA overlay and the final neighbor overlay must agree: an
# earlier build_unflags entry removes even a later definition in PlatformIO.
for target in Generic_E22_sx1262_repeater_lora_ota_no_external_sensors \
              Generic_E22_sx1268_repeater_lora_ota_no_external_sensors \
              Heltec_v2_repeater_lora_ota_no_external_sensors \
              Meshadventurer_sx1262_repeater_lora_ota_no_external_sensors \
              Meshadventurer_sx1268_repeater_lora_ota_no_external_sensors \
              Tbeam_SX1262_repeater_lora_ota_no_external_sensors \
              Tbeam_repeater_lora_ota_no_external_sensors \
              Tbeam_SX1276_repeater_lora_ota_no_external_sensors; do
  PIO_ENV_PLATFORM_BY_NAME[$target]=ESP32_PLATFORM
  PLATFORMIO_BUILD_FLAGS=""
  PLATFORMIO_BUILD_UNFLAGS=""
  BUILD_PROFILE_FOR_TARGET=standard
  ESP32_FULL_BUILD=0
  apply_esp32_lora_ota_size_profile "$target"
  apply_repeater_neighbor_capacity "$target"
  [[ "$PLATFORMIO_BUILD_FLAGS" == *"-DMAX_NEIGHBOURS=50"* ]] \
    || fail "$target lost its measured-safe neighbor capacity"
  [[ "$PLATFORMIO_BUILD_UNFLAGS" != *"MAX_NEIGHBOURS=50"* ]] \
    || fail "$target removed its selected neighbor capacity"
  [[ "$PLATFORMIO_BUILD_FLAGS" == *"-DLIGHTWEIGHT_WIFI_OTA=1"* ]] \
    || fail "$target lost WiFi OTA while fixing its RAM budget"
done

ESP32_FULL_BUILD=1
BUILD_PROFILE_FOR_TARGET=full
PACKET_LOGGING_OVERRIDE=on
for pair in Tbeam_SX1262_repeater_observer_mqtt:31 \
            Tbeam_SX1276_repeater_observer_mqtt:31 \
            Tbeam_repeater_observer_mqtt:31 \
            Tbeam_repeater_bridge_espnow:47 \
            Generic_E22_sx1262_repeater_bridge_espnow:47 \
            LilyGo_TLora_V2_1_1_6_repeater_bridge_espnow:47 \
            LilyGo_TLora_V2_1_1_6_repeater_observer_mqtt_:default \
            heltec_tracker_v1_1_repeater_observer_mqtt:default \
            heltec_tracker_v2_repeater_observer_mqtt:default; do
  target=${pair%:*}
  rules=${pair##*:}
  PIO_ENV_PLATFORM_BY_NAME[$target]=ESP32_PLATFORM
  PIO_ENV_FULL_BUILD_BY_NAME[$target]=1
  PLATFORMIO_BUILD_FLAGS=""
  PLATFORMIO_BUILD_UNFLAGS=""
  apply_esp32_full_size_profile "$target"
  apply_repeater_neighbor_capacity "$target"
  [[ "$PLATFORMIO_BUILD_FLAGS" == *"-DMAX_NEIGHBOURS=50"* \
     && "$PLATFORMIO_BUILD_UNFLAGS" != *"MAX_NEIGHBOURS=50"* ]] \
    || fail "$target lost its Full profile neighbor capacity"
  if [ "$rules" != default ]; then
    [[ "$PLATFORMIO_BUILD_FLAGS" == *"-DFLOOD_PACKET_FILTER_SLOTS=$rules"* \
       && "$PLATFORMIO_BUILD_UNFLAGS" != *"FLOOD_PACKET_FILTER_SLOTS=$rules"* ]] \
      || fail "$target lost its Full profile rule capacity"
  fi
done

# Full capacity fixes keep the same rule slots on both infrastructure roles.
for full in 0 1; do
  ESP32_FULL_BUILD=$full
  for target in Heltec_v3_repeater Heltec_v3_repeater_observer_mqtt Tenstar_C3_repeater \
                LilyGo_TLora_V2_1_1_6_repeater_observer_mqtt_ \
                LilyGo_TLora_V2_1_1_6_room_server_observer_mqtt_ Heltec_WSL3_repeater; do
    PIO_ENV_PLATFORM_BY_NAME[$target]=ESP32_PLATFORM
    PIO_ENV_FULL_BUILD_BY_NAME[$target]=1
    PLATFORMIO_BUILD_FLAGS=""
    PLATFORMIO_BUILD_UNFLAGS=""
    apply_esp32_full_size_profile "$target"
    if [ "$full" = 1 ] && [[ "$target" = Heltec_v3_repeater || "$target" = Heltec_v3_repeater_observer_mqtt \
      || "$target" = Tenstar_C3_repeater || "$target" = LilyGo_TLora_V2_1_1_6_repeater_observer_mqtt_ ]]; then
      [[ " $PLATFORMIO_BUILD_FLAGS " == *" -DMESH_FLOOD_RULE_ACTIVITY_RTC=1 "* ]] \
        || fail "$target should retain its weekly history in RTC RAM"
    else
      [[ " $PLATFORMIO_BUILD_FLAGS " != *" -DMESH_FLOOD_RULE_ACTIVITY_RTC=1 "* ]] \
        || fail "$target Full=$full unexpectedly relocated its weekly history"
    fi
    [[ " $PLATFORMIO_BUILD_FLAGS " != *" -DFLOOD_PACKET_FILTER_SLOTS="* ]] \
      || fail "$target unexpectedly changed its Full rule capacity"
    if [ "$full" = 1 ]; then
      case "$target" in
        Heltec_WSL3_repeater)
          [[ " $PLATFORMIO_BUILD_FLAGS " == *" -DMESH_TERMINAL_INITIAL_OUTPUT_CAPACITY=1024 "* ]] \
            || fail "$target needs a smaller initial terminal buffer"
          ;;
        LilyGo_TLora_V2_1_1_6_*_observer_mqtt_)
          [[ " $PLATFORMIO_BUILD_FLAGS " == *" -DMESHCORE_OTA_DEFLATE_HASH_BITS=7 "* ]] \
            || fail "$target needs a smaller OTA compression workspace"
          ;;
      esac
    fi
  done
done
ESP32_FULL_BUILD=1

# The Tracker correction is specific to Full MQTT repeaters. Ordinary LoRa
# repeaters and companions keep their existing capacities and services.
for target in heltec_tracker_v1_1_repeater heltec_tracker_v2_repeater \
              heltec_tracker_v2_companion_radio_full_femon; do
  if requires_dram_limited_neighbors "$target"; then
    fail "$target inherited an unrelated MQTT neighbor reduction"
  fi
done
ESP32_FULL_BUILD=0
for target in heltec_tracker_v1_1_repeater_observer_mqtt \
              heltec_tracker_v2_repeater_observer_mqtt; do
  if requires_dram_limited_neighbors "$target"; then
    fail "$target changed its non-Full neighbor policy"
  fi
done

# These exact Full Room profiles preserve all 254 neighbours and
# source geometry while selecting the bounded source-proof implementation.
for full in 0 1; do
  ESP32_FULL_BUILD=$full
  for target in heltec_tracker_v1_1_room_server_observer_mqtt \
                heltec_tracker_v2_room_server \
                heltec_tracker_v2_room_server_observer_mqtt \
                heltec_v4_room_server \
                heltec_v4_room_server_observer_mqtt \
                heltec_tracker_v2_companion_radio_full_femon; do
    PIO_ENV_PLATFORM_BY_NAME[$target]=ESP32_PLATFORM
    PIO_ENV_FULL_BUILD_BY_NAME[$target]=1
    PLATFORMIO_BUILD_FLAGS=""
    PLATFORMIO_BUILD_UNFLAGS=""
    apply_esp32_full_size_profile "$target"
    expected=0
    if [ "$full" = 1 ] && [[ "$target" == *room_server* ]]; then expected=1; fi
    found=0
    [[ " $PLATFORMIO_BUILD_FLAGS " == *" -DOTA_BOUNDED_SOURCE_PROOFS=1 "* ]] && found=1
    [ "$found" = "$expected" ] || fail "$target Full=$full wrong bounded proof policy"
    [[ " $PLATFORMIO_BUILD_FLAGS " != *" -DROOM_POSTS_RTC_SLOW_STORAGE=1 "* ]] \
      || fail "$target unexpectedly relocated its Room posts"
  done
done

# These exact Full Room recipes keep their complete 32-post bank and
# maximum source geometry while moving cold bytes to real RTC SLOW storage.
for full in 0 1; do
  ESP32_FULL_BUILD=$full
  for target in Heltec_v2_room_server \
                Heltec_v2_room_server_observer_mqtt \
                LilyGo_TLora_V2_1_1_6_room_server \
                LilyGo_TLora_V2_1_1_6_room_server_ \
                LilyGo_TLora_V2_1_1_6_room_server_observer_mqtt \
                LilyGo_TLora_V2_1_1_6_room_server_observer_mqtt_ \
                LilyGo_TLora_V2_1_1_6_repeater_observer_mqtt_ \
                LilyGo_TLora_V2_1_1_6_companion_radio_usb \
                Tbeam_room_server_observer_mqtt \
                Tbeam_SX1262_room_server_observer_mqtt \
                Tbeam_SX1276_room_server_observer_mqtt \
                Tbeam_repeater_observer_mqtt \
                LilyGo_T3S3_room_server_observer_mqtt; do
    PIO_ENV_PLATFORM_BY_NAME[$target]=ESP32_PLATFORM
    PIO_ENV_FULL_BUILD_BY_NAME[$target]=1
    PLATFORMIO_BUILD_FLAGS=""
    PLATFORMIO_BUILD_UNFLAGS=""
    apply_esp32_full_size_profile "$target"
    expected=0
    if [ "$full" = 1 ]; then
      case "${target,,}" in
        heltec_v2_room_server*|lilygo_tlora_v2_1_1_6_room_server*|tbeam_room_server_observer_mqtt|\
        tbeam_sx1262_room_server_observer_mqtt|tbeam_sx1276_room_server_observer_mqtt)
          expected=1 ;;
      esac
    fi
    for flag in ROOM_POSTS_RTC_SLOW_STORAGE OTA_BOUNDED_SOURCE_PROOFS; do
      found=0
      [[ " $PLATFORMIO_BUILD_FLAGS " == *" -D$flag=1 "* ]] && found=1
      [ "$found" = "$expected" ] || fail "$target Full=$full wrong $flag policy"
    done
    compact_room=0
    if [ "$full" = 1 ] && [[ "${target,,}" == lilygo_tlora_v2_1_1_6_room_server* ]]; then compact_room=1; fi
    for flag in ROOM_GAMES_RTC_SLOW_STORAGE MESH_COMPACT_ELEGANT_OTA; do
      expected_compact=$compact_room
      if [ "$full" = 1 ] && [[ "${target,,}" == lilygo_t3s3_room_server_observer_mqtt && "$flag" == MESH_COMPACT_ELEGANT_OTA ]]; then
        expected_compact=1
      fi
      found=0
      [[ " $PLATFORMIO_BUILD_FLAGS " == *" -D$flag=1 "* ]] && found=1
      [ "$found" = "$expected_compact" ] || fail "$target Full=$full wrong $flag policy"
    done
  done
done

# Classic T-Beam Full observers retain cold advert bytes in real IRAM. The
# universal family needs the same memory policy; S3 and plain roles do not.
for full in 0 1; do
  ESP32_FULL_BUILD=$full
  for target in Tbeam_repeater_observer_mqtt Tbeam_room_server_observer_mqtt \
                Tbeam_SX1262_repeater_observer_mqtt Tbeam_SX1276_room_server_observer_mqtt \
                Tbeam_repeater LilyGo_T3S3_repeater_observer_mqtt; do
    PIO_ENV_PLATFORM_BY_NAME[$target]=ESP32_PLATFORM
    PIO_ENV_FULL_BUILD_BY_NAME[$target]=1
    PLATFORMIO_BUILD_FLAGS=""
    apply_esp32_iram_advert_storage_profile "$target"
    expected=0
    if [ "$full" = 1 ]; then
      case "${target,,}" in
        tbeam*_repeater_observer_mqtt|tbeam*_room_server_observer_mqtt) expected=1 ;;
      esac
    fi
    found=0
    [[ " $PLATFORMIO_BUILD_FLAGS " == *" -DFLOOD_ADVERT_IRAM_WORD_STORAGE=1 "* ]] && found=1
    [ "$found" = "$expected" ] || fail "$target Full=$full wrong IRAM advert policy"
  done
done

echo "test_release_ota_policy: OK"
