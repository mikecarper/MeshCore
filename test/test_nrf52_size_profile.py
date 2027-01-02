#!/usr/bin/env python3
"""Exercise the sourced nRF52 recipe helper without invoking PlatformIO."""

import configparser
import json
import os
from pathlib import Path
import re
import shlex
import subprocess
import unittest


ROOT = Path(__file__).resolve().parents[1]
TIGHT_SLOT_FLAGS = {"-fno-optimize-sibling-calls", "-fno-tree-ccp",
                    "-fno-move-loop-invariants", "-fno-guess-branch-probability"}
CONFIG = configparser.ConfigParser(interpolation=None, inline_comment_prefixes=(";",))
CONFIG.read(ROOT / "platformio.ini")
BASE_FLAGS = shlex.split(CONFIG["nrf52_base"]["build_flags"])
SEED_FLAGS = " ".join((
    "-DKEEP_CALLER_FLAG=1", "-DENABLE_OTA=1", "-DOTA_FLASH_STORE=1",
    "-DUSE_CC310_HW_CRYPTO=1", "-DENV_INCLUDE_BME680_BSEC=1",
    "-DMESH_NRF52_LOOP_STACK_WORDS=2048", "-DMAX_NEIGHBOURS=50",
    "-DFLOOD_PACKET_FILTER_SLOTS=63",
))


def recipe(target, *, platform="NRF52_PLATFORM", ota=True, profile="standard", full=False,
           embedded="", sensor_profile="", seed_flags=SEED_FLAGS, firmware_version=""):
    # Use the real eligibility predicates as well as the actual mutating helper.
    # A pio guard makes an accidental expansion into a firmware build fail fast.
    script = r'''
set -euo pipefail
pio() { printf 'unexpected PlatformIO invocation\n' >&2; return 99; }
source ./build.sh
target=$1
PIO_ENV_PLATFORM_BY_NAME[$target]=$2
PIO_ENV_OTA_BY_NAME[$target]=$3
BUILD_PROFILE_FOR_TARGET=$4
BUILD_PROFILE_EFFECTIVE=$4
MESHDEBUG_OVERRIDE=
PACKET_LOGGING_OVERRIDE=
MQTT_BRIDGE_OVERRIDE=
PLATFORMIO_BUILD_FLAGS=$5
PLATFORMIO_BUILD_UNFLAGS=-DKEEP_EXISTING_UNFLAG=1
BUILD_REDUCTIONS=()
NRF52_UF2_CHECK_ARGS=()
repeater=0; full=0; lora_ota=0; ota_only=0
if is_repeater_role_target "$target"; then repeater=1; fi
if is_nrf52_companion_radio_full_target "$target"; then full=1; fi
if is_lora_ota_build "$target"; then lora_ota=1; fi
if is_lora_ota_only_target "$target"; then ota_only=1; fi
MESHCORE_NRF52_EMBED_BOOTLOADER=$7
NRF52_OTA_SENSOR_PROFILE=$8
firmware_version=$9
apply_nrf52_size_profile "$target"
apply_rak_full_size_profile "$target"
if [ "$6" = 1 ]; then
  # Supply actual option data to the real query helper without asking PIO to
  # resolve the configuration. Both source directories already exist here.
  printf -v PIO_CONFIG_JSON '[ [ "env:%s", [ [ "build_src_filter", [ "+<helpers/ota/*.cpp>", "+<helpers/nrf52/SerialBLEInterface.cpp>" ] ] ] ] ]' "$target"
  PLATFORMIO_BUILD_SRC_FILTER=
  apply_companion_radio_full_profile "$target" "$target"
fi
printf '%s\0' "$PLATFORMIO_BUILD_FLAGS" "$PLATFORMIO_BUILD_UNFLAGS" \
  "$repeater" "$full" "$lora_ota" "$ota_only" "${BUILD_REDUCTIONS[*]}" "${NRF52_UF2_CHECK_ARGS[*]}"
apply_nrf52_ota_repeater_check "$target"
printf '%s\0' "${NRF52_UF2_CHECK_ARGS[*]}"
'''
    environment = dict(os.environ)
    for name in ("PLATFORMIO_BUILD_FLAGS", "PLATFORMIO_BUILD_UNFLAGS"):
        environment.pop(name, None)
    completed = subprocess.run(
        ["bash", "-c", script, "size-profile-test", target, platform,
         str(int(ota)), profile, seed_flags, str(int(full)), embedded, sensor_profile, firmware_version],
        cwd=ROOT, env=environment,
        capture_output=True, check=True,
    )
    fields = completed.stdout.decode().split("\0")
    if len(fields) != 10 or fields[-1]:
        raise AssertionError("Unexpected sourced recipe output: %r" % completed.stdout)
    return dict(zip(("flags", "unflags", "repeater", "full", "ota", "ota_only",
                     "reductions", "uf2_args", "release_args"), fields[:-1]))


class Nrf52SizeProfileTest(unittest.TestCase):
    def test_permanent_size_check_applies_to_ota_repeater_artifacts_only(self):
        for target in ("Heltec_t096_repeater_lora_ota_no_external_sensors",
                       "RAK_3401_repeater_unified_lora_ota", "RAK_4631_repeater_unified_lora_ota"):
            for profile in ("full", "reduced"):
                for version in ("", "2.4.22"):
                    result = recipe(target, sensor_profile=profile, embedded=version)
                    self.assertTrue(result["release_args"].endswith("--ota-repeater " + target))
            legacy = recipe(target, sensor_profile="full", embedded="2.4.13")
            self.assertNotIn("--ota-repeater", legacy["release_args"])
        for target in ("RAK_4631_repeater_rak15002_sd_seeder_only", "Heltec_t096_room_server",
                       "Heltec_t096_sensor", "Heltec_t096_companion_radio_full"):
            self.assertNotIn("--ota-repeater", recipe(target)["release_args"])
        self.assertEqual(recipe("Heltec_v4_repeater", platform="ESP32_PLATFORM")["release_args"], "")
        self.assertEqual(recipe("custom_repeater", ota=False)["release_args"], "")

    def test_ota_alias_preserves_declared_bridge_and_staging(self):
        script = r'''
set -euo pipefail
source ./build.sh
PIO_CONFIG_JSON=$1
PIO_ENV_PLATFORM_BY_NAME[$2]=$3
PLATFORMIO_BUILD_FLAGS=-DKEEP=1
PLATFORMIO_BUILD_UNFLAGS=-DOLD=1
apply_logical_ota_tuning_flags "$2" base
printf '%s\n' "$PLATFORMIO_BUILD_FLAGS" "$PLATFORMIO_BUILD_UNFLAGS"
'''
        bridge = "-D WITH_BLE_BRIDGE=1"
        for target, platform, features, strip in (
            ("ota", "NRF52_PLATFORM", [], True),
            ("ota", "NRF52_PLATFORM", [bridge, "-UWITH_BLE_BRIDGE"], True),
            ("ota", "NRF52_PLATFORM", [bridge], False),
            ("base", "NRF52_PLATFORM", [], False),
            ("ota", "ESP32_PLATFORM", [], False),
        ):
            with self.subTest(target=target, platform=platform, features=features):
                config = json.dumps([
                    ["env:base", [["build_flags", [bridge]]]],
                    ["env:ota", [["build_flags", ["-D OTA_FLASH_STORE=1", *features]]]],
                ])
                lines = subprocess.check_output(
                    ["bash", "-c", script, "test", config, target, platform],
                    cwd=ROOT, text=True,
                ).splitlines()
                flags = "-DKEEP=1" + (" -D OTA_FLASH_STORE=1" if target == "ota" else "")
                self.assertEqual(lines, [flags, "-DOLD=1"] + ([bridge] if strip else []))

    def test_only_full_sensor_profiles_with_tight_ram_limit_ota_flights(self):
        targets = {
            "Heltec_t114_repeater_lora_ota_no_external_sensors": 1,
            "RAK_3401_repeater_lora_ota_no_external_sensors": 2,
            "RAK_3401_repeater_unified_lora_ota": 2,
            "RAK_4631_repeater_lora_ota_no_external_sensors": 1,
            "RAK_4631_repeater_unified_lora_ota": 1,
            "RAK_3401_repeater_rak13302_w25q16_lora_ota": None,
        }
        for target, limit in targets.items():
            for profile in ("full", "reduced", ""):
                with self.subTest(target=target, profile=profile):
                    flags = shlex.split(recipe(target, sensor_profile=profile)["flags"])
                    if target.startswith("Heltec_t114_"):
                        self.assertEqual("-DMC_RADIO_RETUNE_PROGRAM_ONLY=1" in flags, profile == "full")
                    expected = [f"-DOTA_FETCH_PIPELINE={limit}"] if limit and profile == "full" else []
                    self.assertEqual([flag for flag in flags if flag.startswith("-DOTA_FETCH_PIPELINE=")],
                                     expected)

    def test_t114_full_repeater_keeps_the_portable_profile_before_detachable_installers(self):
        target = "Heltec_t114_repeater_lora_ota_no_external_sensors"
        current = recipe(target, sensor_profile="full", firmware_version="v1.19.0.3")
        flags = set(shlex.split(current["flags"]))
        self.assertTrue(TIGHT_SLOT_FLAGS <= flags)
        self.assertIn("-DMESH_STM32_COMPACT_PREFS_CORE=1", flags)
        self.assertIn("--ota-repeater " + target, current["release_args"])
        for version in ("v1.18.0.1-halo-keymind-cascade-dev", "v1.19.0.1-halo-keymind-cascade"):
            with self.subTest(version=version):
                self.assertEqual(recipe(target, sensor_profile="full", firmware_version=version), current)
        for profile, embedded in (("reduced", ""), ("full", "2.4.13")):
            other = recipe(target, sensor_profile=profile, embedded=embedded)
            self.assertNotIn("-DMESH_STM32_COMPACT_PREFS_CORE=1", other["flags"])

    def test_rak_portable_size_flags_do_not_depend_on_the_version_label(self):
        for target in ("RAK_4631_repeater_lora_ota_no_external_sensors",
                       "RAK_4631_repeater_unified_lora_ota"):
            for profile in ("full", "reduced"):
                with self.subTest(target=target, profile=profile):
                    current = recipe(target, sensor_profile=profile, firmware_version="v1.19.0.3")
                    older = recipe(target, sensor_profile=profile, firmware_version="v1.18.0.1-halo-keymind-cascade-dev")
                    self.assertEqual(older["flags"], current["flags"])
                    self.assertEqual(older["release_args"], current["release_args"])
                    self.assertIn("-DMESH_STM32_COMPACT_PREFS_CORE=1", current["flags"])
                    self.assertTrue(TIGHT_SLOT_FLAGS <= set(shlex.split(current["flags"])))
                    inline = recipe(target, sensor_profile=profile, embedded="2.4.13")
                    self.assertNotIn("--ota-repeater", inline["release_args"])
                    self.assertNotIn("-DMESH_NRF52_COMPACT_ASSERT=1", inline["flags"])
                    self.assertNotIn("-DMESH_STM32_COMPACT_PREFS_CORE=1", inline["flags"])

    def test_rak_full_slot_profiles_share_the_assertion_handler(self):
        for target in ("RAK_3401_repeater_unified_lora_ota", "RAK_4631_repeater_unified_lora_ota",
                       "RAK_4631_repeater_lora_ota_no_external_sensors", "RAK_4631_repeater_gps_power",
                       "RAK_4631_repeater_ethernet"):
            for profile in ("full", "reduced"):
                for embedded in ("", "2.4.19", "2.4.20", "2.4.21", "2.4.22"):
                    with self.subTest(target=target, profile=profile, embedded=embedded):
                        flags = recipe(target, embedded=embedded, sensor_profile=profile)["flags"]
                        compact = profile == "full"
                        for option in ("-DMESH_NRF52_COMPACT_ASSERT=1", "-Wl,--undefined=abort"):
                            self.assertEqual(option in shlex.split(flags), compact)

    def test_rak_full_images_share_size_flags_and_sensor_selection(self):
        for target in ("RAK_3401_repeater_unified_lora_ota", "RAK_4631_repeater_gps_power",
                       "RAK_4631_repeater_ethernet",
                       "RAK_4631_room_server_lora_ota_no_external_sensors",
                       "RAK_4631_room_server_ethernet_lora_ota_no_external_sensors"):
            with self.subTest(target=target):
                original = recipe(target, sensor_profile="full")
                embedded = recipe(target, embedded="2.4.22", sensor_profile="full")
                raw = target in ("RAK_3401_repeater_unified_lora_ota", "RAK_4631_repeater_gps_power")
                for version in ("2.4.14", "2.4.15", "2.4.16"):
                    previous = recipe(target, embedded=version, sensor_profile="full")
                    added = {"-DMESH_OTA_LOCAL_TARGET_NAME_ONLY=1"}
                    if raw:
                        added.update(("-UENV_INCLUDE_BME680_BSEC", "-DMESH_RAK_COMPACT_SENSORS=1"))
                    if target == "RAK_4631_repeater_ethernet":
                        added.update(("-DMESH_SOFTWARE_SIGNATURE_VERIFY=1", "-DSFE_UBLOX_REDUCED_PROG_MEM=1",
                                      "-DSFE_UBLOX_DISABLE_AUTO_NMEA=1"))
                    if raw or target in ("RAK_4631_repeater_gps_power", "RAK_4631_repeater_ethernet"):
                        added.update(("-DMESH_NRF52_COMPACT_ASSERT=1", "-Wl,--undefined=abort"))
                    if target in ("RAK_4631_repeater_gps_power", "RAK_4631_repeater_ethernet") or "_room_server_" in target:
                        added.update(TIGHT_SLOT_FLAGS)
                        added.add("-DMESH_STM32_COMPACT_PREFS_CORE=1")
                    if "_room_server_" in target:
                        added.update(("-DMESH_COMPACT_GPS_MATH=1", "-DSFE_UBLOX_REDUCED_PROG_MEM=1",
                                      "-DSFE_UBLOX_DISABLE_AUTO_NMEA=1"))
                    if target in ("RAK_4631_repeater_gps_power", "RAK_4631_repeater_ethernet"):
                        added.update(("-DMESH_COMPACT_GPS_MATH=1", "-DMESH_RAK_REPEATER_OTA_CLI_PACKING=1",
                                      "-DMESH_CLI_COMPACT_REPLIES=1", "-DRADIOLIB_EXCLUDE_DIRECT_RECEIVE=1",
                                      "-fno-caller-saves", "-fno-tree-dominator-opts", "-fno-reorder-blocks",
                                      "-fno-tree-loop-im", "-fno-tree-pre", "-fno-tree-slsr", "-fno-code-hoisting"))
                    self.assertEqual(set(shlex.split(embedded["flags"])),
                                     set(shlex.split(previous["flags"])) | added)
                flags = set(shlex.split(embedded["flags"]))
                self.assertTrue({"-DMESH_CLI_SHARE_REPLY_COPIES=1", "-DED25519_COMPACT_FIELD=1",
                                 "-DMESH_CLI_SHARE_MEMORY_OPERATIONS=1",
                                 "-fno-inline-functions", "--param=max-crossjump-edges=1000"} <= flags)
                room = "_room_server_" in target
                self.assertEqual("-DMESH_CLI_SHARE_ERROR_PREFIXES=1" in flags, not room)
                self.assertEqual("-DED25519_COMPACT_SCALAR=1" in flags, room)
                compact = target in ("RAK_4631_repeater_gps_power", "RAK_4631_repeater_ethernet")
                self.assertEqual(flags & TIGHT_SLOT_FLAGS, TIGHT_SLOT_FLAGS if compact or room else set())
                self.assertEqual("-fno-tree-pre" in flags, room or raw or compact)
                self.assertEqual("-DRADIOLIB_EXCLUDE_DIRECT_RECEIVE=1" in flags, compact)
                self.assertEqual("-DMESH_RAK_REPEATER_OTA_CLI_PACKING=1" in flags, compact)
                self.assertEqual(original["reductions"], embedded["reductions"])
                self.assertIn("-DMESH_OTA_LOCAL_TARGET_NAME_ONLY=1", flags)
                self.assertEqual("-DMESH_CLI_COMPACT_REPLIES=1" in flags, compact)
                self.assertEqual(embedded["uf2_args"], "")
                self.assertEqual(original["uf2_args"], "--portable")
                self.assertEqual(original["flags"], embedded["flags"])
                self.assertEqual("-UENV_INCLUDE_BME680_BSEC" in original["flags"], raw)
                self.assertEqual("-D ENV_INCLUDE_BME680_BSEC=1" in original["unflags"], raw)
                self.assertEqual(original["unflags"], embedded["unflags"])
                for version, profile in (("", "reduced"), ("2.4.13", "full"), ("2.4.14", "reduced"),
                                         ("2.4.15", "reduced"), ("2.4.16", "reduced"), ("2.4.18", "reduced"),
                                         ("2.4.19", "reduced"), ("2.4.20", "reduced"), ("2.4.21", "reduced"), ("2.4.22", "reduced")):
                    other = recipe(target, embedded=version, sensor_profile=profile)
                    self.assertNotIn("-DED25519_COMPACT_FIELD=1", shlex.split(other["flags"]))
                    self.assertEqual(other["uf2_args"], "")

    def test_external_rak_installers_share_flags_and_retain_bsec(self):
        for target in ("RAK_3401_repeater_rak13302_w25q16_lora_ota",
                       "RAK_4631_repeater_w25q16_lora_ota", "RAK_4631_repeater_rak15001_slot_c_lora_ota"):
            ordinary = recipe(target, sensor_profile="full")
            combined = recipe(target, embedded="2.4.22", sensor_profile="full")
            self.assertEqual(ordinary["flags"], combined["flags"])
            self.assertIn("-DMESH_OTA_LOCAL_TARGET_NAME_ONLY=1", ordinary["flags"])
            self.assertNotIn("-UENV_INCLUDE_BME680_BSEC", ordinary["flags"])
            self.assertNotIn("-DMESH_CLI_COMPACT_REPLIES=1", ordinary["flags"])

    def test_ordinary_standard_and_unified_4631_full_omit_bsec(self):
        targets = ("RAK_4631_repeater_lora_ota_no_external_sensors",
                   "RAK_4631_repeater_unified_lora_ota")
        full_flags = {
            "-fno-inline-functions", "--param=max-crossjump-edges=1000",
            "-DMESH_CLI_SHARE_REPLY_COPIES=1", "-DMESH_CLI_SHARE_MEMORY_OPERATIONS=1",
            "-DMESH_CLI_SHARE_ERROR_PREFIXES=1",
        }
        compact_flags = {"-DMESH_OTA_LOCAL_TARGET_NAME_ONLY=1", "-DMESH_CLI_COMPACT_REPLIES=1"}
        for target in targets:
            with self.subTest(target=target):
                result = recipe(target, embedded="2.4.12", sensor_profile="full")
                flags = set(shlex.split(result["flags"]))
                self.assertTrue(full_flags | compact_flags <= flags)
                self.assertNotIn("-UENV_INCLUDE_BME680_BSEC", flags)
                self.assertEqual(result["uf2_args"], "")
                self.assertNotIn("-DED25519_COMPACT_BASE=1", flags)
                self.assertNotIn("-DOTA_TRANSFER_DIAGNOSTICS=0", flags)
                self.assertIn("target-name catalog omitted", result["reductions"])
                self.assertIn("CLI replies use concise wording", result["reductions"])
                app_only = recipe(target, sensor_profile="full")
                app_flags = set(shlex.split(app_only["flags"]))
                self.assertTrue(full_flags | compact_flags | {"-DED25519_COMPACT_FIELD=1"} <= app_flags)
                self.assertEqual({flag for flag in app_flags if flag.startswith("-UENV_")},
                                 {"-UENV_INCLUDE_BME680_BSEC"})
                self.assertIn("-D ENV_INCLUDE_BME680_BSEC=1", app_only["unflags"])
                self.assertIn("-DMESH_RAK_COMPACT_SENSORS=1", app_flags)
                self.assertIn("-DMESH_RAK_REPEATER_OTA_CLI_PACKING=1", app_flags)
                self.assertIn("-DMESH_COMPACT_GPS_MATH=1", app_flags)
                self.assertNotIn("-DMESH_COMPACT_GPS_MATH=1", flags)
                self.assertIn("-DRADIOLIB_EXCLUDE_DIRECT_RECEIVE=1", app_flags)
                self.assertNotIn("-DRADIOLIB_EXCLUDE_DIRECT_RECEIVE=1", flags)
                self.assertIn("Bosch BSEC", app_only["reductions"])
                self.assertEqual(app_only["uf2_args"], "--portable")
                reduced = recipe(target, embedded="2.4.12", sensor_profile="reduced")
                self.assertFalse((full_flags | compact_flags) & set(shlex.split(reduced["flags"])))
                ordinary = recipe(target, sensor_profile="reduced")
                self.assertIn("-fno-if-conversion", app_flags)
                for other in (result, reduced, ordinary):
                    self.assertNotIn("-fno-if-conversion", shlex.split(other["flags"]))
                for flag in ("-DMESH_STM32_COMPACT_RX_DELAY=1", "-DMESH_COMPACT_RX_EXP=1"):
                    self.assertIn(flag, app_flags)
                    self.assertIn(flag, ordinary["flags"])
                    self.assertNotIn(flag, flags)
                self.assertIn("-DMESH_RAK_REPEATER_OTA_CLI_PACKING=1", ordinary["flags"])
                self.assertIn("-DMESH_COMPACT_GPS_MATH=1", ordinary["flags"])
                self.assertIn("-DMESH_SOFTWARE_SIGNATURE_VERIFY=1", app_flags)
                self.assertNotIn("-DMESH_SOFTWARE_SIGNATURE_VERIFY=1", ordinary["flags"])
                for flag in ("-DSFE_UBLOX_DISABLE_AUTO_NMEA=1", "-DSFE_UBLOX_REDUCED_PROG_MEM=1"):
                    self.assertIn(flag, app_flags)
                    self.assertIn(flag, ordinary["flags"])
                self.assertNotIn("-DRADIOLIB_EXCLUDE_DIRECT_RECEIVE=1", ordinary["flags"])
                combined = recipe(target, embedded="2.4.22", sensor_profile="reduced")
                self.assertEqual(ordinary["flags"], combined["flags"])
                self.assertEqual(combined["uf2_args"], "")
                self.assertEqual(ordinary["uf2_args"], "--portable")
                self.assertTrue(full_flags <= set(shlex.split(ordinary["flags"])))
                self.assertNotIn("-DMESH_CLI_COMPACT_REPLIES=1", ordinary["flags"])
                self.assertNotIn("-DOTA_FETCH_PIPELINE=1", ordinary["flags"])
        other = recipe("RAK_3401_repeater_unified_lora_ota", embedded="2.4.12",
                       sensor_profile="full")
        self.assertFalse((full_flags | compact_flags) & set(shlex.split(other["flags"])))

    def assert_preserved_policy(self, result):
        flags = BASE_FLAGS + shlex.split(result["flags"])
        optimizers = [flag for flag in flags if re.fullmatch(r"-O(?:[0-3sgz]|fast)", flag)]
        # GCC uses the last optimization flag: -Oz followed by -Os regresses
        # Full Companion even though a simple "contains -Oz" assertion passes.
        self.assertTrue(optimizers)
        self.assertEqual(optimizers[-1], "-Oz")
        self.assertNotIn("-Os", shlex.split(result["flags"]))
        self.assertIn("-Ofast", shlex.split(result["unflags"]))
        self.assertIn("-DKEEP_EXISTING_UNFLAG=1", shlex.split(result["unflags"]))
        self.assertEqual(result["flags"], SEED_FLAGS)
        self.assertEqual(result["reductions"], "")
        self.assertEqual(result["uf2_args"], "")
        self.assertIn("MESH_NRF52_LOOP_STACK_WORDS=2048", flags)
        self.assertIn("-Wl,--wrap=xTaskCreate", flags)
        self.assertIn("USE_CC310_HW_CRYPTO=1", flags)

    def test_repeater_inherits_size_optimizer_without_feature_reductions(self):
        result = recipe("RAK_4631_repeater")
        self.assertEqual(result["repeater"], "1")
        self.assertEqual(result["full"], "0")
        self.assert_preserved_policy(result)

    def test_full_companion_inherits_size_optimizer_without_feature_reductions(self):
        result = recipe("RAK_4631_companion_radio_full")
        self.assertEqual(result["repeater"], "0")
        self.assertEqual(result["full"], "1")
        self.assert_preserved_policy(result)

    def test_small_slot_companions_keep_debug_and_ota_transports(self):
        for target in ("GAT562_30S_Mesh_Kit_companion_radio_full", "RAK_WisMesh_Tag_companion_radio_full",
                       "Heltec_t1_companion_radio_full"):
            with self.subTest(target=target):
                flags = shlex.split(recipe(target, full=True)["flags"])
                self.assertIn("-fno-tree-pre", flags)
                if target.startswith("RAK_WisMesh_Tag_"):
                    self.assertIn("-DED25519_COMPACT_FIELD=1", flags)
                self.assertIn("-DMESH_CLI_SHARE_REPLY_COPIES=1", flags)
                self.assertIn("-DMESH_CLI_SHARE_MEMORY_OPERATIONS=1", flags)
                self.assertIn("-DMESH_DEBUG=1", flags)
                self.assertNotIn("-UMESH_DEBUG", flags)
                self.assertIn("-DCOMPANION_FEATURE_USB_MOTA_SOURCE=1", flags)
                self.assertIn("-DCOMPANION_FEATURE_BLE_MOTA_SOURCE=1", flags)

    def test_rak3401_full_keeps_usb_packet_logging_without_verbose_debug(self):
        result = recipe("RAK_3401_companion_radio_full", full=True)
        flags = shlex.split(result["flags"])
        self.assertGreater(flags.index("-UMESH_DEBUG"), flags.index("-DMESH_DEBUG=1"))
        self.assertIn("-DMESH_PACKET_LOGGING=1", flags)
        self.assertIn("-DCOMPANION_FEATURE_DEDICATED_USB_LOGGING=1", flags)

    def test_constrained_sensor_ota_uses_real_opt_in_eligibility(self):
        result = recipe("RAK_3401_sensor_lora_ota_no_external_sensors")
        self.assertEqual(result["repeater"], "0")
        self.assertEqual(result["full"], "0")
        self.assertEqual(result["ota"], "1")
        self.assertEqual(result["ota_only"], "1")
        self.assert_preserved_policy(result)

    def test_nrf52_full_seeder_compresses_all_names_and_preserves_capabilities(self):
        for target in ("RAK_4631_companion_radio_full", "t1000e_companion_radio_full",
                       "Heltec_t1_companion_radio_full", "Heltec_t096_companion_radio_full_femon",
                       "Heltec_t096_companion_radio_full_femoff",
                       "WioTrackerL1_companion_radio_full", "Heltec_t114_companion_radio_full",
                       "Mesh_pocket_companion_radio_full"):
            with self.subTest(target=target):
                result = recipe(target, full=True)
                flags = shlex.split(result["flags"])
                self.assertEqual(result["full"], "1")
                self.assertIn("-DOTA_TARGET_NAME_FRONT_CODED=1", flags)
                if target == "Mesh_pocket_companion_radio_full":
                    self.assertIn("-DMESH_CLI_COMPACT_REPLIES=1", flags)
                    self.assertIn("-DMESH_CLI_SHARE_ERROR_PREFIXES=1", flags)
                    self.assertIn("-DMESH_COMPACT_DEBUG_FORMATS=1", flags)
                    self.assertIn("-DRADIOLIB_EXCLUDE_DIRECT_RECEIVE=1", flags)
                    self.assertIn("-fjump-tables", flags)
                    self.assertIn("-ftree-switch-conversion", flags)
                else:
                    self.assertNotIn("-DMESH_COMPACT_DEBUG_FORMATS=1", flags)
                    self.assertNotIn("-DRADIOLIB_EXCLUDE_DIRECT_RECEIVE=1", flags)
                self.assertEqual(set(flags) & TIGHT_SLOT_FLAGS,
                                 TIGHT_SLOT_FLAGS if target == "Mesh_pocket_companion_radio_full" else set())
                if target in ("WioTrackerL1_companion_radio_full", "Heltec_t114_companion_radio_full"):
                    self.assertIn("-DOTA_TARGET_NAME_FINGERPRINTS=1", flags)
                if target.startswith(("Heltec_t1_", "Heltec_t096_", "Heltec_t114_")):
                    self.assertIn("-DED25519_COMPACT_FIELD=1", flags)
                if target.startswith(("WioTrackerL1_", "Heltec_t114_", "Heltec_t1_", "Heltec_t096_", "Mesh_pocket_")):
                    self.assertIn("-DMESH_NRF52_COMPANION_CLI_PACKING=1", flags)
                    self.assertIn("-DMESH_DEBUG=1", flags)
                    self.assertNotIn("-UMESH_DEBUG", flags)
                    self.assertNotIn("-DCOMPANION_FEATURE_TELEMETRY_DECODER=0", flags)
                self.assertNotIn("-DOTA_TARGET_NAME_TABLE=0", flags)
                for flag in ("-DOTA_SEEDER_ONLY=1", "-DCOMPANION_RADIO_FULL=1",
                             "-DCOMPANION_FEATURE_USB_MOTA_SOURCE=1",
                             "-DCOMPANION_FEATURE_BLE_MOTA_SOURCE=1",
                             "-DCOMPANION_FEATURE_TEMP_RADIO=1",
                             "-DCOMPANION_FEATURE_OTA_CLI=1",
                             "-DOFFLINE_QUEUE_SIZE=256", "-DOTA_SHARED_COMPANION_QUEUE=1",
                             "-DMESH_NRF52_LOOP_STACK_WORDS=2048",
                             "-DUSE_CC310_HW_CRYPTO=1", "-DENV_INCLUDE_BME680_BSEC=1"):
                    self.assertIn(flag, flags)
                self.assertNotIn("-DED25519_COMPACT_BASE=1", flags)
                self.assertNotIn("-DED25519_COMPACT_SHA512=1", flags)
                optimizers = [flag for flag in BASE_FLAGS + flags
                              if re.fullmatch(r"-O(?:[0-3sgz]|fast)", flag)]
                self.assertEqual(optimizers[-1], "-Oz")
                dedicated = "-DCOMPANION_FEATURE_DEDICATED_USB_LOGGING=1"
                self.assertEqual(dedicated in flags, target != "t1000e_companion_radio_full")

    def test_name_compression_does_not_expand_ordinary_companion_or_esp32_policy(self):
        for target, platform in (("RAK_4631_companion_radio_usb", "NRF52_PLATFORM"),
                                 ("RAK_4631_companion_radio_ble", "NRF52_PLATFORM"),
                                 ("Heltec_t114_companion_radio_usb", "NRF52_PLATFORM"),
                                 ("WioTrackerL1_companion_radio_ble", "NRF52_PLATFORM"),
                                 ("Mesh_pocket_companion_radio_usb", "NRF52_PLATFORM"),
                                 ("heltec_v4_companion_radio_full", "ESP32_PLATFORM")):
            with self.subTest(target=target):
                result = recipe(target, platform=platform, full=True)
                flags = shlex.split(result["flags"])
                self.assertNotIn("-DOTA_TARGET_NAME_FRONT_CODED=1", flags)
                if platform == "NRF52_PLATFORM":
                    self.assertEqual(result["flags"], SEED_FLAGS)
                    self.assertEqual(result["unflags"], "-DKEEP_EXISTING_UNFLAG=1")

    def test_non_eligible_platforms_roles_and_ota_opt_out_are_unchanged(self):
        cases = (
            ("Heltec_v4_repeater", "ESP32_PLATFORM", True),
            ("RAK_3x72_companion_radio_usb", "STM32_PLATFORM", True),
            ("RAK_4631_companion_radio_usb", "NRF52_PLATFORM", True),
            ("RAK_3401_sensor_lora_ota_no_external_sensors", "NRF52_PLATFORM", False),
            ("RAK_3401_sensor", "NRF52_PLATFORM", True),
        )
        for target, platform, ota in cases:
            with self.subTest(target=target, platform=platform, ota=ota):
                result = recipe(target, platform=platform, ota=ota)
                self.assertEqual(result["flags"], SEED_FLAGS)
                self.assertEqual(result["unflags"], "-DKEEP_EXISTING_UNFLAG=1")
                self.assertEqual(result["reductions"], "")

    def test_measured_table_reductions_keep_stack_sensors_and_ota(self):
        cases = (
            ("Heltec_t096_repeater_lora_ota_no_external_sensors", 32),
            ("Heltec_t1_repeater_lora_ota_no_external_sensors", 32),
            ("RAK_3401_repeater_unified_lora_ota", 47),
        )
        for target, slots in cases:
            for sensor_profile in ("full", "reduced"):
                with self.subTest(target=target, sensor_profile=sensor_profile):
                    result = recipe(target, sensor_profile=sensor_profile)
                    self.assertEqual(result["repeater"], "1")
                    flags = shlex.split(result["flags"])
                    seed = shlex.split(SEED_FLAGS)
                    self.assertEqual(flags[:len(seed)], seed)
                    added = ["-DFLOOD_PACKET_FILTER_SLOTS=%d" % slots]
                    if target.startswith("Heltec_t1_"):
                        added.append("-DST7735_BUFFER_COLOR_DEPTH=8")
                    if target.startswith("Heltec_t096_") and sensor_profile == "full":
                        added.extend(("-DED25519_COMPACT_FIELD=1", "-DED25519_COMPACT_SCALAR=1",
                                      "-DMESH_STM32_COMPACT_PREFS_CORE=1", "-fno-caller-saves",
                                      "-fno-tree-dominator-opts", "-fno-reorder-blocks", "-fno-tree-loop-im",
                                      "-fno-tree-pre", "-fno-tree-slsr", "-fno-code-hoisting"))
                        added.extend(TIGHT_SLOT_FLAGS)
                    if target == "RAK_3401_repeater_unified_lora_ota" and sensor_profile == "full":
                        added.extend(("-DOTA_FETCH_PIPELINE=2", "--param=max-crossjump-edges=1000",
                                      "-fno-inline-functions", "-DMESH_CLI_SHARE_REPLY_COPIES=1",
                                      "-DMESH_CLI_SHARE_MEMORY_OPERATIONS=1", "-DED25519_COMPACT_FIELD=1",
                                      "-DMESH_CLI_SHARE_ERROR_PREFIXES=1", "-DMESH_OTA_LOCAL_TARGET_NAME_ONLY=1",
                                      "-UENV_INCLUDE_BME680_BSEC", "-DMESH_RAK_COMPACT_SENSORS=1",
                                      "-DMESH_NRF52_COMPACT_ASSERT=1", "-Wl,--undefined=abort",
                                      "-fno-caller-saves", "-fno-tree-dominator-opts",
                                      "-fno-reorder-blocks", "-fno-tree-loop-im", "-fno-tree-pre",
                                      "-fno-tree-slsr", "-fno-code-hoisting"))
                    self.assertCountEqual(flags[len(seed):], added)
                    unflags = shlex.split(result["unflags"])
                    self.assertIn("-Ofast", unflags)
                    self.assertIn("FLOOD_PACKET_FILTER_SLOTS=63", unflags)
                    if target.startswith("Heltec_t1_"):
                        self.assertIn("ST7735_BUFFER_COLOR_DEPTH=16", unflags)
                    self.assertIn("8 KiB loop stack", result["reductions"])
                    self.assertIn("sensors", result["reductions"])
                    self.assertIn("OTA retained", result["reductions"])
                    self.assertIn("limited to %d" % slots, result["reductions"])
                    self.assertNotIn("MESH_MIN_RUNTIME_HEAP", result["flags"])
                    if target.startswith(("Heltec_t096", "Heltec_t1_")):
                        self.assertIn("RGB332 color display", result["reductions"])
                    optimizers = [flag for flag in BASE_FLAGS + shlex.split(result["flags"])
                                  if re.fullmatch(r"-O(?:[0-3sgz]|fast)", flag)]
                    self.assertEqual(optimizers[-1], "-Oz")

    def test_internal_bridge_and_gps_receiver_limits(self):
        for target, slots in (("RAK_3401_repeater_bridge_rs232_serial1", 32),
                              ("RAK_3401_repeater_bridge_nrf52", 59),
                              ("RAK_4631_repeater_bridge_nrf52", 59),
                              ("RAK_4631_repeater_gps_power", 32),
                              ("Heltec_t096_repeater_bridge_nrf52", 32),
                              ("Heltec_t114_repeater_bridge_nrf52", 47)):
            for profile in ("full", "reduced"):
                with self.subTest(target=target, profile=profile):
                    result = recipe(target, sensor_profile=profile)
                    flags = shlex.split(result["flags"])
                    self.assertIn(f"-DFLOOD_PACKET_FILTER_SLOTS={slots}", flags)
                    self.assertEqual("-DOTA_FETCH_PIPELINE=1" in flags,
                                     profile == "full" or not target.startswith("Heltec_t096"))
                    self.assertNotIn("MESH_MIN_RUNTIME_HEAP", result["flags"])

    def test_rak3401_internal_full_sensors_fit_with_59_flood_rules(self):
        target = "RAK_3401_repeater_lora_ota_no_external_sensors"
        full = recipe(target, sensor_profile="full")
        self.assertIn("-DFLOOD_PACKET_FILTER_SLOTS=59", shlex.split(full["flags"]))
        self.assertIn("FLOOD_PACKET_FILTER_SLOTS=63", full["unflags"])
        self.assertIn("-DMESH_CLI_SHARE_ERROR_PREFIXES=1", full["flags"])
        self.assertIn("-DMESH_RAK_REPEATER_OTA_CLI_PACKING=1", full["flags"])
        self.assertIn("-DMESH_STM32_COMPACT_PREFS_CORE=1", full["flags"])
        self.assertNotIn("-DMESH_CLI_COMPACT_REPLIES=1", full["flags"])
        self.assertNotIn("-UENV_INCLUDE_BME680_BSEC", full["flags"])
        combined = recipe(target, embedded="2.4.22", sensor_profile="full")
        self.assertEqual(full["flags"], combined["flags"])
        self.assertEqual(full["unflags"], combined["unflags"])
        reduced = recipe(target, sensor_profile="reduced")
        self.assertEqual(reduced["flags"], SEED_FLAGS)

    def test_t1_rgb332_override_does_not_change_other_roles_or_ordinary_repeater(self):
        for role in ("repeater", "room_server", "sensor", "companion_radio_usb",
                     "companion_radio_ble", "companion_radio_full"):
            with self.subTest(role=role):
                result = recipe("Heltec_t1_" + role)
                self.assertEqual(result["flags"], SEED_FLAGS)
                self.assertNotIn("ST7735_BUFFER_COLOR_DEPTH", result["unflags"])
                self.assertNotIn("RGB332", result["reductions"])
        config = (ROOT / "variants/heltec_t1/platformio.ini").read_text()
        self.assertNotIn("ST7735_BUFFER_COLOR_DEPTH", config)

    def test_current_nrf52_repeater_inventory_has_at_least_32_rules(self):
        # Use the shared current release allowlist, not historical transition
        # bridges pinned to older source revisions and compact filter formats.
        inventory = (ROOT / "tools/mota/nrf52_internal_bootloader_targets.txt").read_text()
        targets = [line.strip() for line in inventory.splitlines()
                   if line.strip() and not line.lstrip().startswith("#")
                   and "_repeater" in line.lower()]
        self.assertGreaterEqual(len(targets), 20)
        self.assertIn("RAK_3401_repeater_unified_lora_ota", targets)
        header = (ROOT / "examples/simple_repeater/MyMesh.h").read_text()
        default = re.search(r"#if MESH_ENABLE_FLOOD_RULE_ENGINE\s+"
                            r"#define FLOOD_PACKET_FILTER_SLOTS (\d+)", header)
        self.assertIsNotNone(default)
        inherited = int(default.group(1))
        flags = " ".join(flag for flag in shlex.split(SEED_FLAGS)
                         if not flag.startswith("-DFLOOD_PACKET_FILTER_SLOTS="))
        capacities = set()
        for target in targets:
            for profile in ("full", "reduced"):
                with self.subTest(target=target, sensor_profile=profile):
                    result = recipe(target, sensor_profile=profile, seed_flags=flags)
                    self.assertEqual(result["repeater"], "1")
                    overrides = [int(flag.split("=", 1)[1])
                                 for flag in shlex.split(result["flags"])
                                 if flag.startswith("-DFLOOD_PACKET_FILTER_SLOTS=")]
                    capacity = overrides[-1] if overrides else inherited
                    self.assertGreaterEqual(capacity, 32)
                    capacities.add(capacity)
        self.assertEqual(capacities, {32, 47, 59, 63})


if __name__ == "__main__":
    unittest.main()
