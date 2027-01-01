"""No-build contracts for evidence-bound firmware choice consolidation."""
from copy import deepcopy
import json
import os
from pathlib import Path
import shlex
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "scripts"))
import consolidated_profiles as consolidated


SOURCE = "a" * 40
CASES = (
    dict(target="heltec_v4_sensor", legacy="heltec_v4_tft_sensor",
         board="heltec_v4", platform="ESP32_PLATFORM", key="unifiedV4Display",
         capability="display.heltec_v4.unified",
         marker="meshcore.capability.display.heltec_v4.unified.v1",
         flags=["-DHELTEC_V4_DISPLAY_UNIFIED=1", "-DDISPLAY_CLASS=HeltecV4Display"]),
    dict(target="PicoW_companion_radio", legacy="PicoW_companion_radio_wifi",
         board="rpipicow", platform="RP2040_PLATFORM", key="combinedCompanion",
         capability="companion.picow.combined",
         marker="meshcore.capability.companion.picow.combined.v1",
         flags=["-DPICOW_COMBINED_COMPANION=1", "-DENABLE_USB_INTERFACE=1",
                "-DENABLE_WIFI_INTERFACE=1", "-DPIO_FRAMEWORK_ARDUINO_ENABLE_BLUETOOTH=1"]),
    dict(target="heltec_v4_repeater", legacy="heltec_v4_expansionkit_repeater",
         board="heltec_v4", platform="ESP32_PLATFORM", key="oledExpansionCompatible",
         capability="hardware.heltec_v4.oled_kit",
         marker="meshcore.capability.hardware.heltec_v4.oled_kit.v1",
         flags=["-DHELTEC_V4_OLED_KIT_COMPAT=1", "-DHELTEC_LORA_V4_OLED=1",
                "-DDISPLAY_CLASS=SSD1306Display", "-DENV_PIN_SDA=4", "-DENV_PIN_SCL=3"]),
    dict(target="heltec_v4_r8_tft_room_server",
         legacy="heltec_v4_r8_tft_portrait_room_server_observer_mqtt",
         board="heltec_v4_r8", platform="ESP32_PLATFORM", key="displayRotation",
         capability="display.rotation.runtime",
         marker="meshcore.capability.display.rotation.heltec_r8.v1",
         flags=["-DHELTEC_TFT_RUNTIME_ROTATION=1", "-DHELTEC_V4_R8_TFT=1",
                "-DDISPLAY_CLASS=ST7789LCDDisplay"]),
    dict(target="heltec_v4_tft_companion_radio_full_femon",
         legacy="heltec_v4_expansionkit_tft_companion_radio_full_femon",
         board="heltec_v4", platform="ESP32_PLATFORM", key="tftExpansionCompatible",
         capability="hardware.heltec_v4.tft_kit",
         marker="meshcore.capability.hardware.heltec_v4.tft_kit.v1",
         flags=["-DHELTEC_V4_TFT_KIT_COMPAT=1", "-DHELTEC_LORA_V4_TFT=1",
                "-DDISPLAY_CLASS=ST7789LCDDisplay"]),
)
ACCESSORY_CASES = (
    dict(base="muzi_base_uno", legacy="muzi_base_uno_superIO", board="muzi_base",
         marker="muzi_superio", roles=("ble", "full"), flag="MUZI_BASE_ACCESSORY_AUTODETECT",
         flags=["-DMUZI_BASE=1", "-DMUZI_BASE_ACCESSORY_AUTODETECT=1", "-DDISPLAY_CLASS=SH1107Display",
                "-DRADIO_CLASS=CustomSX1262", "-DUSE_SX1262=1"]),
    dict(base="muzi_base_duo", legacy="muzi_base_duo_superIO", board="muzi_base",
         marker="muzi_superio", roles=("ble", "full"), flag="MUZI_BASE_ACCESSORY_AUTODETECT",
         flags=["-DMUZI_BASE=1", "-DMUZI_BASE_ACCESSORY_AUTODETECT=1", "-DDISPLAY_CLASS=SH1107Display",
                "-DRADIO_CLASS=CustomLR1121", "-DUSE_LR1121=1"]),
    dict(base="LilyGo_T-Echo-Lite", legacy="LilyGo_T-Echo-Lite_non_shell", board="t-echo",
         marker="techo_lite", roles=("usb", "ble", "full"), flag="TECHO_LITE_DISPLAY_AUTODETECT",
         flags=["-DLILYGO_TECHO_LITE=1", "-DTECHO_LITE_DISPLAY_AUTODETECT=1",
                "-DDISPLAY_CLASS=GxEPDDisplay", "-DEINK_DISPLAY_MODEL=GxEPD2_122_T61"]),
)

RADIO_CASES = tuple(
    dict(prefix=prefix, fixed=fixed, chip=chip, target=prefix + "_repeater",
         legacy=fixed + "_repeater", board=board, platform="ESP32_PLATFORM", key="autoLoRaRadio",
         capability="radio.autodetect." + family,
         marker="meshcore.capability.radio.autodetect." + family + ".v1",
         flags=["-DMESH_RADIO_AUTO_FAMILY=1", "-DRADIO_CLASS=UniversalLoRaRadio",
                "-DWRAPPER_CLASS=UniversalLoRaRadio", "-DUSE_SX1262=1", "-DMAX_NEIGHBOURS=50", *flags])
    for prefix, fixed, chip, board, family, flags in (
        ("Tbeam", "Tbeam_SX1276", "1276", "ttgo-t-beam", "sx126x_sx127x",
         ["-DMESH_RADIO_AUTO_SX127X=1", "-DUSE_SX1276=1"]),
        ("LilyGo_T3S3", "LilyGo_T3S3_sx1262", "1262", "t3_s3_v1_x", "sx126x_sx127x",
         ["-DMESH_RADIO_AUTO_SX127X=1", "-DUSE_SX1276=1"]),
        ("Generic_E22", "Generic_E22_sx1268", "1268", "esp32doit-devkit-v1", "sx1262_sx1268",
         ["-DMESH_RADIO_AUTO_SX127X=0", "-DMESH_RADIO_AUTO_SX1268=1", "-DUSE_SX1268=1"]),
        ("Meshadventurer", "Meshadventurer_sx1268", "1268", "esp32doit-devkit-v1", "sx1262_sx1268",
         ["-DMESH_RADIO_AUTO_SX127X=0", "-DMESH_RADIO_AUTO_SX1268=1", "-DUSE_SX1268=1"]),
        ("Tenstar_C3", "Tenstar_C3_sx1268", "1268", "esp32-c3-devkitm-1", "sx1262_sx1268",
         ["-DMESH_RADIO_AUTO_SX127X=0", "-DMESH_RADIO_AUTO_SX1268=1", "-DUSE_SX1268=1"]),
    )
) + (
    dict(prefix="muzi_base", fixed="muzi_base_duo", chip="LR1121", target="muzi_base_repeater",
         legacy="muzi_base_duo_repeater", board="muzi_base", platform="NRF52_PLATFORM", key="autoLoRaRadio",
         capability="radio.autodetect.sx1262_lr1121",
         marker="meshcore.capability.radio.autodetect.sx1262_lr1121.v1",
         flags=["-DMESH_RADIO_AUTO_FAMILY=1", "-DMESH_RADIO_AUTO_LR1121=1", "-DMESH_RADIO_AUTO_SX127X=0",
                "-DMESH_MUZI_QSPI_CAPACITY_GUARD=1",
                "-DRADIO_CLASS=UniversalLoRaRadio", "-DWRAPPER_CLASS=UniversalLoRaRadio",
                "-DUSE_SX1262=1", "-DUSE_LR1121=1", "-DMAX_NEIGHBOURS=50"]),
)


def environment(case):
    return dict(board=case["board"], build_flags=list(case["flags"]))


def manifest(case, target=None, proof=True):
    return dict(target=target or case["target"], verified=True,
                platform=case["platform"], source_commit=SOURCE,
                build_profile="full", capabilities=[case["capability"]] if proof else [],
                verification=[dict(capability=case["capability"], present=True,
                                   source="packaged application", evidence=case["marker"])] if proof else [])


def record(case, target=None, proof=True):
    row = manifest(case, target, proof)
    return dict(manifest=row, files=[row["target"] + ".bin"])


def radio_source_environment(case):
    driver = "Custom" + (case["chip"] if case["chip"].startswith("LR") else "SX" + case["chip"])
    flags = ["-DRADIO_CLASS=" + driver,
             "-DWRAPPER_CLASS=" + driver + "Wrapper", "-DMAX_NEIGHBOURS=50"]
    flags += [flag for flag in case["flags"] if flag.startswith((
        "-DMAX_CONTACTS=", "-DMAX_GROUP_CHANNELS=", "-DOFFLINE_QUEUE_SIZE="))]
    return dict(board=case["board"], build_flags=flags)


def radio_companion(case):
    counts = {"Tbeam": (160, 40, 128), "LilyGo_T3S3": (350, 40, 512),
              "Meshadventurer": (160, 40, 128), "muzi_base": (350, 40, 256)}
    contacts, channels, queue = counts[case["prefix"]]
    return {**case, "target": case["prefix"] + "_companion_radio_full",
            "legacy": case["fixed"] + "_companion_radio_ble",
            "flags": case["flags"] + ["-DMAX_CONTACTS=" + str(contacts),
                "-DMAX_GROUP_CHANNELS=" + str(channels), "-DOFFLINE_QUEUE_SIZE=" + str(queue)]}


def radio_records(case):
    legacy, current = record(case, case["legacy"], False), record(case)
    for row in (legacy, current):
        row["manifest"]["capabilities"].append("sensor.profile.full")
    if "_companion_radio_" in case["target"]:
        for key in ("companion.usb", "companion.bluetooth"):
            current["manifest"]["capabilities"].append(key)
            current["manifest"]["verification"].append(dict(
                capability=key, source="linked image", present=True, evidence="actual linked symbol"))
    return legacy, current


class AutoRadioConsolidationTests(unittest.TestCase):
    def test_each_radio_family_has_one_exact_source_bound_metadata_spec(self):
        for case in RADIO_CASES:
            with self.subTest(target=case["target"]):
                self.assertEqual(consolidated.runtime_metadata(manifest(case), environment(case), SOURCE),
                                 dict(autoLoRaRadio=True, autoLoRaRadioSource=SOURCE))
            for change in (dict(board="unknown"), dict(board=RADIO_CASES[0]["board"])):
                if change["board"] != case["board"]:
                    with self.subTest(target=case["target"], change=change), self.assertRaises(ValueError):
                        consolidated.runtime_metadata(manifest(case), {**environment(case), **change}, SOURCE)
            for flag in case["flags"]:
                if flag.startswith("-DMAX_NEIGHBOURS"):
                    continue
                key = flag[2:].split("=", 1)[0]
                bad = {**environment(case), "build_flags": case["flags"] + ["-U" + key]}
                with self.subTest(target=case["target"], removed=key), self.assertRaises(ValueError):
                    consolidated.runtime_metadata(manifest(case), bad, SOURCE)

    def test_replacement_names_cover_only_known_chip_families_and_roles(self):
        for prefix, fixed_pattern, roles in consolidated.RADIO_FAMILIES:
            chips = ("SX1262", "SX1276") if prefix == "Tbeam" else (
                ("sx1262", "sx1276") if prefix == "LilyGo_T3S3" else (
                    ("uno", "duo") if prefix == "muzi_base" else ("sx1262", "sx1268")))
            for chip in chips:
                for role in roles:
                    target = prefix + "_" + chip + "_" + role
                    if role.startswith("companion_radio_") or role == "terminal_chat":
                        expected = [(prefix + "_companion_radio_full", "autoLoRaRadio")]
                    else:
                        expected = [(prefix + "_" + role, "autoLoRaRadio")]
                        if role.endswith("_observer_mqtt"):
                            expected.append((prefix + "_" + role.removesuffix("_observer_mqtt"), "autoLoRaRadio"))
                    with self.subTest(target=target):
                        self.assertEqual(consolidated.replacements(target), expected)
                        self.assertEqual(consolidated.replacements(target + "_custom"), [])
        for target in ("Tbeam_Supreme_SX1262_repeater", "Tbeam_1w_repeater", "LilyGo_T3S3_sx1280_repeater",
                       "Generic_E22_sx1276_repeater", "Meshadventurer_sx1268_sensor", "Tenstar_C3_sx1268_room_server"):
            self.assertEqual(consolidated.replacements(target), [], target)
        for case in RADIO_CASES:
            self.assertEqual(consolidated.replacements(case["target"]), [])

    def test_configuration_demands_the_fixed_source_driver_and_matching_board(self):
        for case in RADIO_CASES:
            canonical, legacy = "env:" + case["target"], "env:" + case["legacy"]
            source = radio_source_environment(case)
            envs = {canonical: environment(case), legacy: source}
            self.assertEqual(consolidated.configuration_replacement(case["legacy"], envs), case["target"])
            for changed in (dict(board="unknown"),
                            dict(build_flags=source["build_flags"] + ["-DRADIO_CLASS=CustomSX1280"]),
                            dict(build_flags=source["build_flags"] + ["-DWRAPPER_CLASS=CustomSX1280Wrapper"]),
                            dict(build_flags=source["build_flags"] + ["-DMESH_RADIO_AUTO_FAMILY=1"])):
                invalid = {**envs, legacy: {**source, **changed}}
                with self.subTest(target=case["legacy"], changed=changed):
                    self.assertIsNone(consolidated.configuration_replacement(case["legacy"], invalid))
            smaller = {**environment(case), "build_flags": case["flags"] + ["-DMAX_NEIGHBOURS=49"]}
            self.assertIsNone(consolidated.configuration_replacement(
                case["legacy"], {**envs, canonical: smaller}))

    def test_actual_chip_specific_recipes_all_keep_a_qualified_successor(self):
        from test_universal_sx126x_builds import UniversalSX126xBuildTests as Recipes
        Recipes.setUpClass()
        recipes = Recipes()
        prefixes = tuple("env:" + row[0] + "_" for row in consolidated.RADIO_FAMILIES)
        envs = {name: dict(board=recipes.option(name, "board"),
                          build_flags=(recipes.option(name, "build_flags") or "").splitlines())
                for name in recipes.config.sections() if name.startswith(prefixes)}
        covered = []
        for name in envs:
            target = name.removeprefix("env:")
            choices = consolidated.radio_replacements(target)
            if not choices:
                continue
            with self.subTest(target=target):
                successor = consolidated.configuration_replacement(target, envs)
                if target.startswith(("Meshadventurer_sx1262_", "Meshadventurer_sx1268_")) \
                        and ("_companion_radio_" in target or target.endswith("_terminal_chat")):
                    # The classic ESP32 universal build has a measured smaller
                    # RAM table. Keep the chip-specific recipe when its larger
                    # capacity cannot be preserved by a successor.
                    self.assertIsNone(successor)
                    continue
                self.assertTrue(any(name == successor and key in ("autoLoRaRadio", "muziRadioAccessories")
                                    for name, key in choices), choices)
                covered.append(target)
        # Keep all currently deployed chip-specific names as exact build inputs.
        self.assertGreaterEqual(len(covered), 63)

    def test_generated_full_resolution_preserves_retained_contacts_channels_and_queue(self):
        for base in (RADIO_CASES[0], RADIO_CASES[1], RADIO_CASES[3], RADIO_CASES[5]):
            case = radio_companion(base)
            canonical_base = "env:" + case["target"].replace("_full", "_ble")
            legacy = "env:" + case["legacy"]
            envs = {canonical_base: environment(case), legacy: radio_source_environment(case)}
            self.assertEqual(consolidated.configuration_replacement(case["legacy"], envs), case["target"])
            for field in ("MAX_CONTACTS", "MAX_GROUP_CHANNELS", "OFFLINE_QUEUE_SIZE"):
                changed = {**environment(case), "build_flags": case["flags"] + ["-D" + field + "=1"]}
                with self.subTest(target=case["target"], cut=field):
                    self.assertIsNone(consolidated.configuration_replacement(
                        case["legacy"], {**envs, canonical_base: changed}))
                    with self.assertRaises(ValueError):
                        consolidated.runtime_metadata(manifest(case), changed, SOURCE)
                oversized_source = radio_source_environment(case)
                oversized_source["build_flags"].append("-D" + field + "=999")
                self.assertIsNone(consolidated.configuration_replacement(
                    case["legacy"], {**envs, legacy: oversized_source}))
            # A smaller USB base cannot hide a qualifying Full BLE recipe.
            usb = "env:" + case["target"].replace("_full", "_usb")
            envs[usb] = {**environment(case), "build_flags": case["flags"] + ["-DMAX_GROUP_CHANNELS=1"]}
            self.assertEqual(consolidated.configuration_replacement(case["legacy"], envs), case["target"])

    def test_ordinary_omission_needs_matching_source_policy_and_packaged_detector(self):
        for case in RADIO_CASES:
            old, new = radio_records(case)
            before = deepcopy([old, new])
            for order in ([old, new], [new, old]):
                self.assertEqual(consolidated.omit_redundant_records(order), [new])
            self.assertEqual([old, new], before)
            self.assertEqual(consolidated.omit_redundant_records([old]), [old])
            invalid = [dict(source_commit=None), dict(source_commit="b" * 40), dict(source_commit="a" * 8),
                       dict(verified=False), dict(platform="OTHER_PLATFORM"), dict(verification=[]),
                       dict(build_profile="standard"), dict(target=case["prefix"] + "_kiss_modem"),
                       dict(capabilities=[case["capability"], "sensor.profile.full", "hardware.qualification.pending"]),
                       dict(capabilities=[case["capability"], "sensor.profile.reduced"])]
            proof = new["manifest"]["verification"][0]
            invalid += [dict(verification=[{**proof, **change}]) for change in (
                dict(present=False), dict(source="linked image"), dict(evidence="wrong detector family"))]
            for changed in invalid:
                candidate = {**new, "manifest": {**new["manifest"], **changed}}
                with self.subTest(target=case["target"], changed=changed):
                    self.assertEqual(consolidated.omit_redundant_records([old, candidate]), [old, candidate])
            historical = {**old, "manifest": {**old["manifest"], "source_commit": None}}
            self.assertEqual(consolidated.omit_redundant_records([historical, new]), [historical, new])

    def test_companion_omission_needs_both_real_full_transports(self):
        for base in (RADIO_CASES[0], RADIO_CASES[1], RADIO_CASES[3], RADIO_CASES[5]):
            case = radio_companion(base)
            old, new = radio_records(case)
            self.assertEqual(consolidated.omit_redundant_records([old, new]), [new])
            for key in ("companion.usb", "companion.bluetooth"):
                for change in (dict(present=False), dict(source="packaged application"), dict(evidence="")):
                    changed = {**new, "manifest": {**new["manifest"], "verification": [
                        {**row, **change} if row["capability"] == key else row
                        for row in new["manifest"]["verification"]]}}
                    with self.subTest(target=case["target"], key=key, change=change):
                        self.assertEqual(consolidated.omit_redundant_records([old, changed]), [old, changed])
            reduced = {**old, "manifest": {**old["manifest"], "build_profile": "standard"}}
            self.assertEqual(consolidated.omit_redundant_records([reduced, new]), [reduced, new])

    def test_observer_successor_preference_and_plain_fallback_require_the_same_proof(self):
        for base in RADIO_CASES[:2]:
            source_target = base["fixed"] + "_repeater_observer_mqtt"
            observer = base["prefix"] + "_repeater_observer_mqtt"
            source = radio_source_environment(base)
            envs = {"env:" + source_target: source, "env:" + observer: environment(base),
                    "env:" + base["target"]: environment(base)}
            self.assertEqual(consolidated.configuration_replacement(source_target, envs), observer)
            envs.pop("env:" + observer)
            self.assertEqual(consolidated.configuration_replacement(source_target, envs), base["target"])
            case = {**base, "legacy": source_target}
            old, new = radio_records(case)
            self.assertEqual(consolidated.omit_redundant_records([old, new]), [new])
            new["manifest"]["verification"] = []
            self.assertEqual(consolidated.omit_redundant_records([old, new]), [old, new])

    def test_muzi_superio_shared_successor_needs_radio_accessories_and_both_transports(self):
        case = radio_companion(RADIO_CASES[5])
        case["flags"] += ["-DMUZI_BASE=1", "-DMUZI_BASE_ACCESSORY_AUTODETECT=1", "-DDISPLAY_CLASS=SH1107Display"]
        for chip, driver in (("uno", "CustomSX1262"), ("duo", "CustomLR1121")):
            target = "muzi_base_" + chip + "_superIO_companion_radio_full"
            source = radio_source_environment({**case, "chip": "1262" if chip == "uno" else "LR1121"})
            self.assertIn("-DRADIO_CLASS=" + driver, source["build_flags"])
            envs = {"env:" + target: source, "env:" + case["target"]: environment(case)}
            self.assertEqual(consolidated.configuration_replacement(target, envs), case["target"])
            for flag in ("MUZI_BASE_ACCESSORY_AUTODETECT", "MESH_RADIO_AUTO_LR1121", "MESH_MUZI_QSPI_CAPACITY_GUARD"):
                invalid = {**environment(case), "build_flags": case["flags"] + ["-U" + flag]}
                self.assertIsNone(consolidated.configuration_replacement(
                    target, {**envs, "env:" + case["target"]: invalid}))
            old, shared = radio_records({**case, "legacy": target})
            self.assertEqual(consolidated.omit_redundant_records([old, shared]), [old, shared])
            display = dict(capability="display.autodetect", present=True, source="packaged application",
                           evidence="meshcore.capability.display.autodetect.muzi_superio.v1")
            shared["manifest"]["capabilities"].append("display.autodetect")
            shared["manifest"]["verification"].append(display)
            self.assertEqual(consolidated.omit_redundant_records([old, shared]), [shared])
            for capability in (case["capability"], "display.autodetect", "companion.usb", "companion.bluetooth"):
                candidate = deepcopy(shared)
                candidate["manifest"]["verification"] = [row for row in candidate["manifest"]["verification"]
                                                        if row["capability"] != capability]
                self.assertEqual(consolidated.omit_redundant_records([old, candidate]), [old, candidate])

    def test_muzi_qualification_ota_names_never_resolve_to_a_shared_normal_target(self):
        for chip in ("uno", "duo"):
            for role in ("repeater", "room_server"):
                target = "muzi_base_" + chip + "_" + role + "_lora_ota"
                self.assertEqual(consolidated.replacements(target), [])
                self.assertIsNone(consolidated.configuration_replacement(target, {}))

    @unittest.skipIf(os.name == "nt", "Bash release contracts run on Linux/WSL")
    def test_muzi_release_setup_includes_qspi_infrastructure_without_duplicate_ota_aliases(self):
        from test_upstream_observer_recipes import Recipes
        recipes = Recipes()
        config = [[name, [["board", recipes.value(name, "board")],
                          ["build_flags", recipes.value(name, "build_flags").splitlines()]]]
                  for name in recipes.config.sections() if name.startswith("env:")]
        with tempfile.TemporaryDirectory() as folder:
            config_file = Path(folder) / "config.json"
            config_file.write_text(json.dumps(config))
            program = r'''
set -euo pipefail
source build.sh
pio() { echo 'PlatformIO must not run in this test' >&2; return 99; }
mapfile -t ALL_PIO_ENVS < <(python3 -c 'import json,sys; print("\n".join(row[0][4:] for row in json.load(sys.stdin)))' < "$1")
PIO_CONFIG_JSON=$(cat "$1")
init_project_context
for target in muzi_base_repeater muzi_base_room_server; do
  is_known_pio_env "$target"
  if is_redundant_bulk_build_target "$target"; then exit 1; fi
  [ "${PIO_ENV_QSPI_OTA_BY_NAME[$target]}" = 1 ]
  [ "$(get_nrf52_sensor_ota_pair_target "$target")" = "$target" ]
  [ "$(get_pio_build_env "$target")" = "$target" ]
  ! is_known_pio_env "${target}_lora_ota_no_external_sensors"
done
is_known_pio_env muzi_base_companion_radio_full
! is_redundant_bulk_build_target muzi_base_companion_radio_full
'''
            result = subprocess.run(["bash", "-c", program, "muzi-release", str(config_file)],
                                    cwd=ROOT, capture_output=True, text=True, timeout=60)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)


class ConsolidatedProfileTests(unittest.TestCase):
    def test_r8_rotation_proof_covers_all_four_supported_roles(self):
        case = next(case for case in CASES if case["key"] == "displayRotation")
        for role in ("repeater", "room_server", "sensor", "companion_radio_full"):
            target = "heltec_v4_r8_tft_" + role
            with self.subTest(target=target):
                self.assertEqual(consolidated.runtime_metadata(manifest(case, target), environment(case), SOURCE),
                                 dict(displayRotation=True, displayRotationSource=SOURCE))
        for role in ("kiss_modem", "partition_expander", "other", "companion_radio_wifi"):
            with self.subTest(role=role), self.assertRaises(ValueError):
                consolidated.runtime_metadata(manifest(case, "heltec_v4_r8_tft_" + role), environment(case), SOURCE)

    def test_original_v4_tft_full_kit_alias_keeps_identical_wiring_and_battery_guard(self):
        from test_upstream_observer_recipes import Recipes
        from test_t114_autodisplay_recipes import defines
        recipes = Recipes()
        canonical = "env:heltec_v4_tft_companion_radio_full_femon"
        legacy = "env:heltec_v4_expansionkit_tft_companion_radio_full_femon"
        flags = defines(recipes.value(canonical, "build_flags"))
        self.assertEqual(flags, defines(recipes.value(legacy, "build_flags")))
        for key, value in dict(HELTEC_V4_TFT_KIT_COMPAT="1", HELTEC_V4_DISPLAY_UNIFIED="1", DISPLAY_CLASS="HeltecV4Display",
                               AUTO_SHUTDOWN_MILLIVOLTS="3400", MESHCORE_REQUIRES_COMPANION_RADIO_FULL="1",
                               PIN_BOARD_SDA="4", PIN_BOARD_SCL="3", PIN_TFT_RST="18", PIN_TFT_LEDA_CTL="21",
                               PIN_TFT_CS="15", PIN_TFT_DC="16", PIN_TFT_SCL="17", PIN_TFT_SDA="33").items():
            self.assertEqual(flags.get(key), value, key)
        for option in ("board", "board_build.partitions", "board_build.flash_mode", "build_src_filter", "lib_deps"):
            self.assertEqual(recipes.value(canonical, option), recipes.value(legacy, option), option)

    def test_exact_current_configuration_and_packaged_marker_emit_source_bound_metadata(self):
        for case in CASES:
            with self.subTest(target=case["target"]):
                self.assertEqual(consolidated.runtime_metadata(manifest(case), environment(case), SOURCE),
                                 {case["key"]: True, case["key"] + "Source": SOURCE})
                self.assertEqual(consolidated.runtime_metadata(manifest(case, proof=False),
                                                               environment(case), SOURCE), {},
                                 "Current recipes must not relabel a historical application")

    def test_metadata_rejects_unverified_or_wrong_application_evidence(self):
        for case in CASES:
            base = manifest(case)
            invalid_rows = (
                {"verified": False}, {"platform": "OTHER_PLATFORM"},
                {"target": "other_board_repeater"}, {"verification": []},
                {"verification": [{**base["verification"][0], "present": False}]},
                {"verification": [{**base["verification"][0], "present": 1}]},
                {"verification": [{**base["verification"][0], "source": "linked image"}]},
                {"verification": [{**base["verification"][0], "evidence": "a familiar driver name"}]},
                {"verification": [{**base["verification"][0], "capability": "other.capability"}]},
            )
            for changed in invalid_rows:
                with self.subTest(target=case["target"], changed=changed), self.assertRaises(ValueError):
                    consolidated.runtime_metadata({**base, **changed}, environment(case), SOURCE)

    def test_metadata_requires_full_matching_release_source(self):
        for case in CASES:
            for source in (None, "a" * 8, "g" * 40, "A" * 40, "b" * 40):
                with self.subTest(target=case["target"], source=source), self.assertRaises(ValueError):
                    consolidated.runtime_metadata({**manifest(case), "source_commit": source},
                                                  environment(case), SOURCE)
            for release_source in (None, "a" * 8, "b" * 40):
                with self.subTest(target=case["target"], release_source=release_source), self.assertRaises(ValueError):
                    consolidated.runtime_metadata(manifest(case), environment(case), release_source)

    def test_metadata_rejects_unknown_board_and_later_define_or_undefine_overrides(self):
        for case in CASES:
            with self.subTest(target=case["target"], board="unknown"), self.assertRaises(ValueError):
                consolidated.runtime_metadata(manifest(case), {**environment(case), "board": "unknown"}, SOURCE)
            for flag in case["flags"]:
                key = flag[2:].split("=", 1)[0]
                for override in ("-U" + key, "-D" + key + "=0"):
                    changed = {**environment(case), "build_flags": case["flags"] + [override]}
                    with self.subTest(target=case["target"], override=override), self.assertRaises(ValueError):
                        consolidated.runtime_metadata(manifest(case), changed, SOURCE)

    def test_replacements_are_limited_to_known_exact_legacy_targets(self):
        for case in CASES:
            self.assertIn((case["target"], case["key"]), consolidated.replacements(case["legacy"]))
            self.assertNotIn((case["target"], case["key"]), consolidated.replacements(case["target"]))
            self.assertEqual(consolidated.replacements(case["legacy"] + "_custom"), [])
        for target in ("other_PicoW_companion_radio_usb", "heltec_v4_r8_expansionkit_sensor",
                       "heltec_v4_r8_tft_portrait_sensor_observer_mqtt", "other_without_display_repeater"):
            with self.subTest(target=target):
                self.assertEqual(consolidated.replacements(target), [])

    def test_configuration_replacement_requires_both_known_matching_boards(self):
        for case in CASES:
            canonical = "env:" + case["target"]
            legacy = "env:" + case["legacy"]
            envs = {canonical: environment(case), legacy: environment(case)}
            self.assertEqual(consolidated.configuration_replacement(case["legacy"], envs), case["target"])
            for changed in ({legacy: environment(case)}, {canonical: environment(case)},
                            {canonical: environment(case), legacy: {**environment(case), "board": "other"}},
                            {canonical: {**environment(case), "board": "unknown"},
                             legacy: {**environment(case), "board": "unknown"}}):
                with self.subTest(target=case["target"], envs=changed):
                    self.assertIsNone(consolidated.configuration_replacement(case["legacy"], changed))

    def test_configuration_replacement_preserves_candidate_flag_overrides(self):
        for case in CASES:
            for flag in case["flags"]:
                key = flag[2:].split("=", 1)[0]
                for override in ("-U" + key, "-D" + key + "=0"):
                    envs = {"env:" + case["legacy"]: environment(case),
                            "env:" + case["target"]: {**environment(case),
                                                     "build_flags": case["flags"] + [override]}}
                    with self.subTest(target=case["target"], override=override):
                        self.assertIsNone(consolidated.configuration_replacement(case["legacy"], envs))

    def test_omission_requires_matching_profile_policy_and_real_packaged_successor(self):
        for case in CASES:
            legacy = record(case, case["legacy"], proof=False)
            canonical = record(case)
            legacy["manifest"]["capabilities"].append("sensor.profile.full")
            canonical["manifest"]["capabilities"].append("sensor.profile.full")
            before = deepcopy([legacy, canonical])
            for inputs in ([legacy, canonical], [canonical, legacy]):
                with self.subTest(target=case["target"], order=[r["manifest"]["target"] for r in inputs]):
                    self.assertEqual(consolidated.omit_redundant_records(inputs), [canonical])
            self.assertEqual([legacy, canonical], before)
            self.assertEqual(consolidated.omit_redundant_records([legacy]), [legacy])
            for changed in (dict(build_profile="reduced"), dict(verified=False), dict(verification=[]),
                            dict(platform="OTHER_PLATFORM"), dict(target=case["target"] + "_custom"),
                            dict(capabilities=[case["capability"], "sensor.profile.reduced"]),
                            dict(verification=[{**canonical["manifest"]["verification"][0], "source": "linked image"}]),
                            dict(verification=[{**canonical["manifest"]["verification"][0], "evidence": "other marker"}])):
                candidate = {**canonical, "manifest": {**canonical["manifest"], **changed}}
                with self.subTest(target=case["target"], changed=changed):
                    self.assertEqual(consolidated.omit_redundant_records([legacy, candidate]), [legacy, candidate])

    def test_historical_manifests_are_never_relabelled_by_current_recipe_defaults(self):
        for case in CASES:
            legacy, current_name_old_image = record(case, case["legacy"], False), record(case, proof=False)
            inputs = [legacy, current_name_old_image]
            before = deepcopy(inputs)
            self.assertEqual(consolidated.omit_redundant_records(inputs), inputs)
            self.assertEqual(inputs, before)

    def test_rc32_headless_choice_requires_exact_canonical_autodetection_marker(self):
        target, legacy_target = "heltec_rc32_repeater", "heltec_rc32_without_display_repeater"
        canonical = dict(manifest=dict(target=target, platform="ESP32_PLATFORM", verified=True,
            build_profile="full", capabilities=["display.autodetect"], verification=[dict(
                capability="display.autodetect", present=True, source="packaged application",
                evidence="meshcore.capability.display.autodetect.rc32.v1")]), files=[target + ".bin"])
        legacy = dict(manifest=dict(target=legacy_target, platform="ESP32_PLATFORM", verified=True,
                                    build_profile="full", capabilities=[], verification=[]), files=[legacy_target + ".bin"])
        before = deepcopy([legacy, canonical])
        self.assertEqual(consolidated.omit_redundant_records([legacy, canonical]), [canonical])
        self.assertEqual([legacy, canonical], before)
        for changed in (dict(verified=False), dict(platform="NRF52_PLATFORM"), dict(capabilities=[]),
                        dict(verification=[]), dict(build_profile="reduced"),
                        dict(capabilities=["display.autodetect", "sensor.profile.reduced"]),
                        dict(verification=[{**canonical["manifest"]["verification"][0], "source": "linked image"}]),
                        dict(verification=[{**canonical["manifest"]["verification"][0], "present": False}]),
                        dict(verification=[{**canonical["manifest"]["verification"][0],
                                            "evidence": "meshcore.capability.display.autodetect.heltec_r8.v1"}])):
            candidate = {**canonical, "manifest": {**canonical["manifest"], **changed}}
            with self.subTest(changed=changed):
                self.assertEqual(consolidated.omit_redundant_records([legacy, candidate]), [legacy, candidate])
        self.assertEqual(consolidated.omit_redundant_records([legacy]), [legacy])

    def test_rc32_configuration_successor_requires_resolved_auto_display_recipe(self):
        target, legacy = "heltec_rc32_companion_radio_full", "heltec_rc32_without_display_companion_radio_full"
        flags = ["-DRC32_DISPLAY_AUTODETECT=1", "-DHELTEC_RC32=1", "-DDISPLAY_CLASS=NV3001BDisplay"]
        env = dict(board="heltec-rc32", build_flags=flags)
        envs = {"env:" + target: env, "env:" + legacy: env}
        self.assertEqual(consolidated.configuration_replacement(legacy, envs), target)
        for override in ("-URC32_DISPLAY_AUTODETECT", "-DRC32_DISPLAY_AUTODETECT=0",
                         "-UHELTEC_RC32", "-DHELTEC_RC32=0", "-DDISPLAY_CLASS=NullDisplayDriver"):
            changed = {**envs, "env:" + target: {**env, "build_flags": flags + [override]}}
            with self.subTest(override=override):
                self.assertIsNone(consolidated.configuration_replacement(legacy, changed))
        changed = {key: {**value, "board": "unknown"} for key, value in envs.items()}
        self.assertIsNone(consolidated.configuration_replacement(legacy, changed))

    @unittest.skipIf(os.name == "nt", "Bash release contracts run on Linux/WSL")
    def test_bulk_shell_wiring_omits_aliases_preserves_direct_identity_and_demands_application_marker(self):
        config = []
        setup, checks = [], []
        for case in CASES:
            for target in (case["target"], case["legacy"]):
                config.append(["env:" + target, [["board", case["board"]], ["build_flags", case["flags"]]]])
                setup.append("SUPPORTED_PIO_ENVS+=(" + shlex.quote(target) + ")")
                for mapping, value in (("PIO_ENV_PLATFORM_BY_NAME", case["platform"]),
                                       ("PIO_ENV_BOARD_BY_NAME", case["board"]),
                                       ("PIO_ENV_BUILD_BASE_BY_NAME", target)):
                    setup.append(mapping + "[" + shlex.quote(target) + "]=" + shlex.quote(value))
            checks.append("check_choice " + " ".join(shlex.quote(value) for value in (
                case["legacy"], case["target"], case["platform"],
                case["capability"] + "=" + case["marker"])))
        program = r'''
set -euo pipefail
source build.sh
pio() { echo 'PlatformIO must not run in this test' >&2; return 99; }
@SETUP@
ALL_PIO_ENVS=("${SUPPORTED_PIO_ENVS[@]}")
PIO_CONFIG_JSON=@CONFIG@
BUILD_PROFILE_FOR_TARGET=full
check_choice() {
  local legacy=$1 canonical=$2 platform=$3 expected=$4
  [ "$(get_consolidated_hardware_replacement "$legacy")" = "$canonical" ]
  is_redundant_bulk_build_target "$legacy"
  is_known_pio_env "$legacy"
  [ "$(get_pio_build_env "$legacy")" = "$legacy" ]
  ! get_consolidated_hardware_replacement "$canonical"
  BUILD_APPLICATION_EXPECTATIONS=() BUILD_EXPECTATIONS=() BUILD_CAPABILITIES=() BUILD_REDUCTIONS=()
  declare_build_capability_contract "$canonical" "$platform"
  [[ " ${BUILD_APPLICATION_EXPECTATIONS[*]} " == *" $expected "* ]]
}
@CHECKS@
PIO_CONFIG_JSON=@OVERRIDDEN@
@OVERRIDE_CHECKS@
'''
        overridden = deepcopy(config)
        for case in CASES:
            row = next(row for row in overridden if row[0] == "env:" + case["target"])
            row[1][1][1].append("-U" + case["flags"][0][2:].split("=", 1)[0])
        program = program.replace("@SETUP@", "\n".join(setup))
        program = program.replace("@CHECKS@", "\n".join(checks))
        program = program.replace("@CONFIG@", shlex.quote(json.dumps(config)))
        program = program.replace("@OVERRIDDEN@", shlex.quote(json.dumps(overridden)))
        program = program.replace("@OVERRIDE_CHECKS@", "\n".join(
            "! get_consolidated_hardware_replacement " + shlex.quote(case["legacy"]) for case in CASES))
        result = subprocess.run(["bash", "-c", program], cwd=ROOT, capture_output=True, text=True, timeout=30)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)

    def test_actual_controls_generator_requires_packaged_proof_from_its_exact_config(self):
        import generate_picker_controls as controls

        family = "v1.18.0.1.preview1-aaaaaaaa"
        with tempfile.TemporaryDirectory(prefix="consolidated-controls-") as folder:
            stage = Path(folder)
            (stage / "companion").mkdir()
            (stage / "release-plan.json").write_text(json.dumps(dict(
                source=SOURCE, groups=[dict(key="companion", tag=family)])))
            path = stage / "companion/TARGET-MANIFEST.json"
            for case in CASES:
                row = manifest(case)
                row.update(platformio_env=case["target"], files=[case["target"] + "-" + family + ".bin"])
                path.write_text(json.dumps([row]))
                config = [["env:" + case["target"], [["board", case["board"]], ["build_flags", case["flags"]]]]]
                profile = controls.generate(stage, config)["profiles"][case["target"]]
                self.assertIs(profile[case["key"]], True)
                self.assertEqual(profile[case["key"] + "Source"], SOURCE)
                changed = deepcopy(config)
                changed[0][1][1][1].append("-U" + case["flags"][0][2:].split("=", 1)[0])
                with self.subTest(target=case["target"], reason="overridden recipe"), self.assertRaises(ValueError):
                    controls.generate(stage, changed)
                row["verification"] = []
                path.write_text(json.dumps([row]))
                with self.subTest(target=case["target"], reason="missing packaged evidence"), self.assertRaises(ValueError):
                    controls.generate(stage, config)
                row["capabilities"] = []
                path.write_text(json.dumps([row]))
                historical = controls.generate(stage, config)["profiles"][case["target"]]
                self.assertNotIn(case["key"], historical)
                self.assertNotIn(case["key"] + "Source", historical)

    def test_generated_accessory_full_targets_require_exact_radio_board_and_optional_display_recipe(self):
        for case in ACCESSORY_CASES:
            canonical = case["base"] + "_companion_radio_full"
            for base_role in ("usb", "ble"):
                canonical_base = case["base"] + "_companion_radio_" + base_role
                legacy_base = case["legacy"] + "_companion_radio_" + base_role
                env = dict(board=case["board"], build_flags=case["flags"])
                envs = {"env:" + canonical_base: env, "env:" + legacy_base: env}
                for role in case["roles"]:
                    target = case["legacy"] + "_companion_radio_" + role
                    # A BLE request needs its real BLE source; generated Full
                    # can resolve either attached-transport source recipe.
                    role_envs = {**envs, "env:" + target: env} if role != "full" else envs
                    with self.subTest(target=target, canonical_base=canonical_base):
                        self.assertEqual(consolidated.configuration_replacement(target, role_envs), canonical)
                    for changed in (
                            {**env, "board": "unknown"},
                            {**env, "build_flags": case["flags"] + ["-U" + case["flag"]]},
                            {**env, "build_flags": case["flags"] + ["-D" + case["flag"] + "=0"]},
                            {**env, "build_flags": case["flags"] + ["-DDISPLAY_CLASS=NullDisplayDriver"]}):
                        invalid = {**role_envs, "env:" + canonical_base: changed}
                        with self.subTest(target=target, changed=changed):
                            self.assertIsNone(consolidated.configuration_replacement(target, invalid))
                if case["base"].startswith("muzi_base_"):
                    other = next(row for row in ACCESSORY_CASES if row["board"] == "muzi_base"
                                 and row["base"] != case["base"])
                    wrong_radio = {**envs, "env:" + canonical_base: dict(board=case["board"], build_flags=other["flags"])}
                    with self.subTest(target=canonical, wrong_radio=other["base"]):
                        self.assertIsNone(consolidated.configuration_replacement(
                            case["legacy"] + "_companion_radio_full", wrong_radio))
                    other_name = other["base"] + "_companion_radio_" + base_role
                    different_hardware = {"env:" + other_name: env, "env:" + legacy_base: env}
                    self.assertIsNone(consolidated.configuration_replacement(
                        case["legacy"] + "_companion_radio_full", different_hardware))

    def test_accessory_full_omission_requires_packaged_display_and_both_linked_transports(self):
        for case in ACCESSORY_CASES:
            canonical_target = case["base"] + "_companion_radio_full"
            display = dict(capability="display.autodetect", present=True, source="packaged application",
                           evidence="meshcore.capability.display.autodetect." + case["marker"] + ".v1")
            transport = [dict(capability=key, present=True, source="linked image", evidence=symbol)
                         for key, symbol in (("companion.usb", "+++MESHCORE-TERM-START"),
                                             ("companion.bluetooth", "Companion: starting Bluetooth"))]
            canonical = dict(manifest=dict(target=canonical_target, platform="NRF52_PLATFORM", verified=True,
                build_profile="full", capabilities=["display.autodetect", "companion.usb", "companion.bluetooth"],
                verification=[display, *transport]), files=[canonical_target + ".uf2"])
            for role in case["roles"]:
                target = case["legacy"] + "_companion_radio_" + role
                legacy = dict(manifest=dict(target=target, platform="NRF52_PLATFORM", verified=True,
                    build_profile="full" if role == "full" else "standard", capabilities=[], verification=[]),
                    files=[target + ".uf2"])
                before = deepcopy([legacy, canonical])
                with self.subTest(target=target):
                    self.assertEqual(consolidated.omit_redundant_records([legacy, canonical]), [canonical])
                    self.assertEqual([legacy, canonical], before)
                    self.assertEqual(consolidated.omit_redundant_records([legacy]), [legacy])
                invalid = [dict(verified=False), dict(platform="ESP32_PLATFORM"), dict(verification=[]),
                           dict(capabilities=["companion.usb", "companion.bluetooth"]),
                           dict(verification=[{**display, "source": "linked image"}, *transport]),
                           dict(verification=[{**display, "evidence": "meshcore.capability.display.autodetect.rc32.v1"}, *transport])]
                for key in ("companion.usb", "companion.bluetooth"):
                    invalid.append(dict(capabilities=[cap for cap in canonical["manifest"]["capabilities"] if cap != key]))
                    for change in (dict(present=False), dict(source="packaged application"), dict(evidence="")):
                        invalid.append(dict(verification=[{**row, **change} if row["capability"] == key else row
                                                          for row in canonical["manifest"]["verification"]]))
                if role == "full":
                    invalid.append(dict(build_profile="standard"))
                if case["base"].startswith("muzi_base_"):
                    other = "muzi_base_duo" if case["base"] == "muzi_base_uno" else "muzi_base_uno"
                    invalid.append(dict(target=other + "_companion_radio_full"))
                for changed in invalid:
                    candidate = {**canonical, "manifest": {**canonical["manifest"], **changed}}
                    with self.subTest(target=target, changed=changed):
                        self.assertEqual(consolidated.omit_redundant_records([legacy, candidate]), [legacy, candidate])


if __name__ == "__main__":
    unittest.main()
