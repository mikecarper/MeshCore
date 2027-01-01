#!/usr/bin/env python3
"""Resolved PlatformIO contracts for onboard-NOR Repeater and Room targets.

Set MESHCORE_TEST_PIO_CONFIG to a previously generated PlatformIO JSON file
when sharing a checkout with a build. Otherwise this suite resolves the project
once; it must follow the repository's single-PlatformIO-process rule.
"""

from dataclasses import dataclass
from functools import lru_cache
import glob
import json
import os
from pathlib import Path
import re
import shlex
import subprocess
import unittest


ROOT = Path(__file__).resolve().parents[1]
V6 = "boards/nrf52840_s140_v6.ld"
V7 = "boards/nrf52840_s140_v7.ld"
V6_BOOT = "boards/nrf52840_s140_v6_qspi_bootloader_ota.ld"
XIAO = "boards/nrf52840_s140_v7_xiao_bootloader_ota.ld"
XIAO_BOARD = "seeed-xiao-afruitnrf52-nrf52840"
PENDING = "OTA_QSPI_HARDWARE_QUALIFICATION_PENDING"
INTERNAL_ONLY = ("OTA_HYBRID_RAM_STORE", "OTA_INTERNAL_BOOTLOADER_UPDATE")
STORAGE_CHANGES = {
    "ENABLE_OTA", "DISABLE_LORA_OTA", "QSPIFLASH", "OTA_FLASH_STORE",
    "OTA_QSPI_STORE", "OTA_FOLDER_SERIAL", "OTA_QSPI_BOOTLOADER_UPDATE", PENDING,
    "OTA_QSPI_BOOT_WIO_L1", "OTA_QSPI_BOOT_TECHO", "OTA_QSPI_BOOT_TECHO_LITE",
    "OTA_QSPI_BOOT_THINKNODE_M1", "OTA_QSPI_BOOT_THINKNODE_M6",
    "OTA_QSPI_REQUIRED_LOADER",
}


@dataclass(frozen=True)
class Profile:
    parent: str
    board: str
    variant: str
    linker: str = V6
    maximum_size: int = 815104

    @property
    def target(self):
        return self.parent + "_lora_ota"


SUPPORTED = (
    Profile("Xiao_nrf52_room_server", XIAO_BOARD, "xiao_nrf52", XIAO, 757760),
    Profile("ikoka_handheld_nrf_e22_30dbm_room_server", XIAO_BOARD,
            "ikoka_handheld_nrf", XIAO, 757760),
    *(Profile(f"ikoka_nano_nrf_{power}dbm_room_server", XIAO_BOARD,
              "ikoka_nano_nrf", XIAO, 757760) for power in (22, 30, 33)),
    *(Profile(f"ikoka_stick_nrf_{power}dbm_room_server", XIAO_BOARD,
              "ikoka_stick_nrf", XIAO, 757760) for power in (22, 30, 33)),
    Profile("LilyGo_T-Echo_room_server", "t-echo", "lilygo_techo", V6_BOOT, 761856),
    Profile("ThinkNode_M1_room_server", "thinknode_m1", "thinknode_m1", V6_BOOT, 761856),
    Profile("ThinkNode_M6_room_server", "thinknode_m6", "thinknode_m6", V6_BOOT, 761856),
    Profile("WioTrackerL1_room_server", "seeed-wio-tracker-l1",
            "wio-tracker-l1", XIAO, 757760),
    Profile("WioTrackerL1-1W_repeater", "seeed-wio-tracker-l1",
            "wio-tracker-l1-1w", XIAO, 757760),
    Profile("WioTrackerL1-1W_room_server", "seeed-wio-tracker-l1",
            "wio-tracker-l1-1w", XIAO, 757760),
    Profile("SenseCap_Solar_room_server", "seeed_sensecap_solar",
            "sensecap_solar", XIAO, 757760),
    Profile("LilyGo_T-Echo-Lite_repeater", "t-echo", "lilygo_techo_lite", V6_BOOT, 761856),
    Profile("LilyGo_T-Echo-Lite_room_server", "t-echo", "lilygo_techo_lite", V6_BOOT, 761856),
)
PREEXISTING_SOLAR_ROOMS = (
    Profile("solarxiao_30S_room_server", XIAO_BOARD, "xiao_nrf52", XIAO, 757760),
    Profile("solarxiao_33S_room_server", XIAO_BOARD, "xiao_nrf52", XIAO, 757760),
)
EXPLICIT_ALIASES = (
    *(Profile(f"muzi_base_{radio}_{role}", "muzi_base", "muzi_base")
      for radio in ("uno", "duo") for role in ("repeater", "room_server")),
    *(Profile(f"LilyGo_T-Echo_Card_{role}", "t-echo", "lilygo_techo_card")
      for role in ("repeater", "room_server")),
    *(Profile(f"Nano_G2_Ultra_{role}", "nano-g2-ultra", "nano_g2_ultra")
      for role in ("repeater", "room_server")),
)
STANDARD_ROLES = {
    **{f"GAT562_Mesh_Watch13_{role}": "GATW13_DFU" for role in ("repeater", "room_server", "sensor")},
    **{f"Meshtiny_{role}": "MT001_DFU" for role in ("repeater", "room_server", "sensor")},
    "muzi_base_repeater": "MUZIB_DFU",
    "muzi_base_room_server": "MUZIB_DFU",
    "LilyGo_T-Echo_Card_sensor": "LTECARD_DFU",
    "LilyGo_T_Impulse_Plus_repeater": "LTIMP_DFU",
    "ThinkNode_M8_repeater": "TNM8_DFU",
    "ThinkNode_M8_room_server": "TNM8_DFU",
}
LOADER_NAMES = {"muzi_base": "MUZIB_DFU", "lilygo_techo_card": "LTECARD_DFU",
                    "nano_g2_ultra": "NANOG2_DFU"}


def text_option(value):
    if isinstance(value, list):
        return "\n".join(str(item) for item in value)
    return str(value)


def macro_operations(value):
    """Parse both '-D NAME=1' and '-UNAME', preserving command-line order."""
    tokens = iter(shlex.split(text_option(value)))
    operations = []
    for token in tokens:
        if token in ("-D", "-U"):
            kind, argument = token[1], next(tokens)
        elif token.startswith(("-D", "-U")):
            kind, argument = token[1], token[2:]
        else:
            continue
        name, separator, value = argument.partition("=")
        operations.append((kind, name, value if separator else None))
    return operations


def effective_defines(options):
    # ProcessFlags emits CPPDEFINES first and appends every -U afterwards in
    # _CPPDEFFLAGS, regardless of the order in build_flags. ProcessUnFlags
    # removes matching CPPDEFINES; a bare -D name also removes valued defines.
    # A defined zero still violates raw-QSPI/QSPIFLASH exclusivity.
    removed = set(macro_operations(options.get("build_unflags", "")))
    operations = macro_operations(options.get("build_flags", ""))
    defines = {}
    for operation in operations:
        kind, name, value = operation
        if kind == "D" and operation not in removed and (kind, name, None) not in removed:
            defines[name] = value
    for kind, name, _ in operations:
        if kind == "U":
            defines.pop(name, None)
    return defines


def role_defines(options):
    return {
        name: value for name, value in effective_defines(options).items()
        if name not in STORAGE_CHANGES
    }


def variant_includes(options):
    tokens = iter(shlex.split(text_option(options.get("build_flags", ""))))
    includes = set()
    for token in tokens:
        if token == "-I":
            path = next(tokens)
        elif token.startswith("-I"):
            path = token[2:]
        else:
            continue
        if path.startswith("variants/"):
            includes.add(path)
    return includes


@lru_cache(maxsize=None)
def source_matches(pattern, path):
    # MatchSourceFiles expands glob patterns under PROJECT_SRC_DIR, then
    # recursively includes matched directories. fnmatch('*.cpp') would also
    # match helpers/ota/foo.cpp or ../examples/foo.cpp, which PIO does not.
    source = (ROOT / "src" / path).resolve()
    for candidate in glob.iglob(str(ROOT / "src" / pattern), recursive=True):
        candidate = Path(candidate).resolve()
        if candidate == source or candidate.is_dir() and candidate in source.parents:
            return True
    return False


def source_selected(options, path):
    selected = False
    for action, pattern in re.findall(
        r"([+-])<([^>]+)>", text_option(options.get("build_src_filter", ""))
    ):
        if source_matches(pattern, path):
            selected = action == "+"
    return selected


class OnboardQspiProfilesTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cached = os.environ.get("MESHCORE_TEST_PIO_CONFIG")
        if cached:
            payload = Path(cached).read_text(encoding="utf-8")
        else:
            payload = subprocess.check_output(
                ["pio", "project", "config", "--json-output"], cwd=ROOT, text=True
            )
        cls.config = {section: dict(options) for section, options in json.loads(payload)}

    def options(self, target):
        self.assertIn("env:" + target, self.config)
        return self.config["env:" + target]

    def assert_external_contract(self, profile):
        options = self.options(profile.target)
        parent = self.options(profile.parent)
        defines = effective_defines(options)
        parents = re.split(r"[,\s]+", text_option(options.get("extends", "")).strip())
        self.assertEqual(parents, ["env:" + profile.parent])
        self.assertEqual(options.get("board"), profile.board)
        self.assertEqual(options.get("board"), parent.get("board"))
        expected_role = role_defines(parent)
        if profile in PREEXISTING_SOLAR_ROOMS:
            # Canonical SolarXiao Room OTA adds native power support; its
            # internal-only compatibility/recovery parent keeps legacy behavior.
            self.assertNotIn("MESH_SOLARXIAO_POWER", expected_role)
            expected_role["MESH_SOLARXIAO_POWER"] = "1"
        self.assertEqual(role_defines(options), expected_role)
        self.assertEqual(variant_includes(options), {"variants/" + profile.variant})
        self.assertEqual(variant_includes(options), variant_includes(parent))
        self.assertEqual(options.get("board_build.ldscript"), profile.linker)
        self.assertEqual(int(options.get("board_upload.maximum_size", 0)), profile.maximum_size)
        for name in ("ENABLE_OTA", "OTA_FLASH_STORE", "OTA_QSPI_STORE"):
            self.assertEqual(defines.get(name), "1", name)
        for name in ("QSPIFLASH", "DISABLE_LORA_OTA", "OTA_SD_STORE", *INTERNAL_ONLY):
            self.assertNotIn(name, defines)
        if profile.linker in (XIAO, V6_BOOT):
            self.assertEqual(defines.get("OTA_QSPI_BOOTLOADER_UPDATE"), "1")
        else:
            self.assertNotIn("OTA_QSPI_BOOTLOADER_UPDATE", defines)
        self.assertNotIn(PENDING, defines)
        self.assertIn("post:tools/mota/pio_endf.py", text_option(options.get("extra_scripts", "")))
        for source in ("helpers/ota/OtaStoreQspiNrf52.cpp", "helpers/ota/OtaManager.cpp"):
            self.assertTrue(source_selected(options, source), source)
        role = "simple_room_server" if "_room_server" in profile.parent else "simple_repeater"
        self.assertTrue(source_selected(options, "../examples/" + role + "/main.cpp"))

    def test_supported_external_profiles_keep_exact_legacy_hardware(self):
        self.assertEqual(len(SUPPORTED), 17)
        for profile in (*SUPPORTED, *PREEXISTING_SOLAR_ROOMS):
            with self.subTest(target=profile.target):
                self.assert_external_contract(profile)

    def test_original_internal_recipes_remain_distinct(self):
        for profile in (*SUPPORTED, *PREEXISTING_SOLAR_ROOMS):
            with self.subTest(target=profile.parent):
                options = self.options(profile.parent)
                defines = effective_defines(options)
                self.assertEqual(options.get("board"), profile.board)
                original_linker = V7 if profile.linker == XIAO else V6 if profile.linker == V6_BOOT else profile.linker
                self.assertEqual(options.get("board_build.ldscript"), original_linker)
                for name in ("OTA_QSPI_STORE", "OTA_QSPI_BOOTLOADER_UPDATE", PENDING, *INTERNAL_ONLY):
                    self.assertNotIn(name, defines)
                self.assertNotEqual(profile.target, profile.parent)

    def test_solar_room_role_override_rejects_missing_wrong_or_unrelated_changes(self):
        for profile, suffix in (
            (PREEXISTING_SOLAR_ROOMS[0], "-UMESH_SOLARXIAO_POWER"),
            (PREEXISTING_SOLAR_ROOMS[1], "-DMESH_SOLARXIAO_POWER=0"),
            (PREEXISTING_SOLAR_ROOMS[0], "-DMESH_SOLARXIAO_POWER=2"),
            (PREEXISTING_SOLAR_ROOMS[0], "-DUNRELATED_ROLE_CHANGE=1"),
            (SUPPORTED[0], "-DMESH_SOLARXIAO_POWER=1"),
        ):
            with self.subTest(target=profile.target, suffix=suffix):
                options = self.options(profile.target)
                original = options["build_flags"]
                try:
                    options["build_flags"] = text_option(original) + "\n" + suffix
                    with self.assertRaises(AssertionError):
                        self.assert_external_contract(profile)
                finally:
                    options["build_flags"] = original

    def test_linker_files_keep_the_checked_application_geometry(self):
        for linker, start, end, maximum_size in (
            (V6, 0x26000, 0xED000, 815104),
            (V7, 0x27000, 0xED000, 811008),
            (XIAO, 0x27000, 0xE0000, 757760),
        ):
            with self.subTest(linker=linker):
                source = (ROOT / linker).read_text(encoding="ascii")
                flash = re.search(
                    r"FLASH\s*\(rx\)\s*:\s*ORIGIN\s*=\s*(0x[0-9A-Fa-f]+),"
                    r"\s*LENGTH\s*=\s*(0x[0-9A-Fa-f]+)\s*-\s*(0x[0-9A-Fa-f]+)",
                    source,
                )
                self.assertIsNotNone(flash)
                self.assertEqual(tuple(int(value, 16) for value in flash.groups()), (start, end, start))
                self.assertEqual(end - start, maximum_size)

    def test_board_specific_loader_checks_cover_standard_roles_and_explicit_aliases(self):
        marked = {
            section[4:] for section, options in self.config.items()
            if section.startswith("env:") and "OTA_QSPI_REQUIRED_LOADER" in effective_defines(options)
        }
        self.assertEqual(len(EXPLICIT_ALIASES), 8)
        expected = {p.target: LOADER_NAMES[p.variant] for p in EXPLICIT_ALIASES}
        expected.update({p.parent: LOADER_NAMES[p.variant] for p in EXPLICIT_ALIASES})
        expected.update(STANDARD_ROLES)
        self.assertEqual(marked, set(expected))
        for target, loader in expected.items():
            with self.subTest(target=target):
                options = self.options(target)
                flags = effective_defines(options)
                self.assertNotIn(PENDING, flags)
                self.assertEqual(flags.get("OTA_QSPI_REQUIRED_LOADER"), f'"{loader}"')
                self.assertEqual(flags.get("OTA_QSPI_STORE"), "1")
                self.assertEqual(flags.get("ENABLE_OTA"), "1")
                self.assertEqual(options["board_build.ldscript"], V6)
                for flag in ("QSPIFLASH", "OTA_QSPI_BOOTLOADER_UPDATE", "MESH_GP37_STANDARD_PACK",
                             "OTA_SD_STORE", *INTERNAL_ONLY):
                    self.assertNotIn(flag, flags)
                self.assertTrue(source_selected(options, "helpers/ota/OtaStoreQspiNrf52.cpp"))
        for profile in EXPLICIT_ALIASES:
            with self.subTest(target=profile.target):
                self.assert_external_contract(profile)
                if profile.board == "muzi_base":
                    self.assertIn(
                        ("D", "QSPIFLASH", "1"),
                        macro_operations(self.options(profile.target).get("build_unflags", "")),
                    )

    def test_wio_eink_repeater_uses_the_l1_flash_without_repurposing_companion_storage(self):
        options = self.options("WioTrackerL1Eink_repeater")
        self.assertEqual(options["board_build.ldscript"], XIAO)
        self.assertEqual(int(options["board_upload.maximum_size"]), 757760)
        flags = effective_defines(options)
        for name in ("WIO_TRACKER_L1_EINK", "OTA_QSPI_BOOT_WIO_L1",
                     "OTA_QSPI_BOOTLOADER_UPDATE", "OTA_QSPI_STORE", "ENABLE_OTA"):
            self.assertIn(name, flags)
        self.assertNotIn("QSPIFLASH", flags)
        self.assertNotIn(PENDING, flags)
        self.assertTrue(source_selected(options, "helpers/ota/OtaStoreQspiNrf52.cpp"))
        for profile in ("WioTrackerL1Eink", "ThinkNode_M8", "muzi_base", "LilyGo_T_Impulse_Plus",
                        "LilyGo_T-Echo_Card", "Nano_G2_Ultra"):
            companion = effective_defines(self.options(profile + "_companion_radio_ble"))
            self.assertIn("QSPIFLASH", companion)
            self.assertNotIn("OTA_QSPI_STORE", companion)

    def test_thinknode_m4_keeps_unverified_external_flash_unused(self):
        for role in ("repeater", "room_server", "companion_radio_usb", "companion_radio_ble", "kiss_modem"):
            with self.subTest(role=role):
                options = self.options("ThinkNode_M4_" + role)
                flags = effective_defines(options)
                self.assertEqual(options["board"], "thinknode_m4")
                for flag in ("QSPIFLASH", "OTA_QSPI_STORE", "OTA_SD_STORE", "OTA_QSPI_BOOTLOADER_UPDATE"):
                    self.assertNotIn(flag, flags)
                if role in ("repeater", "room_server"):
                    self.assertEqual(options["board_build.ldscript"], V6)
                    self.assertEqual(flags["ENABLE_OTA"], "1")
                    self.assertEqual(flags["OTA_FLASH_STORE"], "1")
                    self.assertTrue(source_selected(options, "helpers/ota/OtaSettingsDefrag.cpp"))
                else:
                    self.assertNotIn("OTA_FLASH_STORE", flags)

    def test_watch_and_tiny_scratch_flash_matches_loader(self):
        pins = ("SCK", "CS", "IO0", "IO1", "IO2", "IO3")
        for board, size, wiring in (("GAT562_Mesh_Watch13", "2097152UL", (3, 26, 30, 29, 28, 2)),
                                    ("Meshtiny", "1048576UL", (3, 22, 27, 29, 21, 2))):
            for role in ("repeater", "room_server", "sensor"):
                flags = effective_defines(self.options(f"{board}_{role}"))
                self.assertEqual(flags["OTA_QSPI_EXPECTED_SIZE"], size)
                self.assertEqual(tuple(int(flags[f"OTA_QSPI_{pin}_PHYSICAL_PIN"]) for pin in pins), wiring)
            for role in ("companion_radio_ble", "kiss_modem"):
                flags = effective_defines(self.options(f"{board}_{role}"))
                self.assertNotIn("OTA_QSPI_STORE", flags)
                self.assertEqual("QSPIFLASH" in flags, board == "GAT562_Mesh_Watch13")

    def test_release_selector_includes_one_qspi_target_per_board_and_role(self):
        standard = set(STANDARD_ROLES)
        standard.update(p.parent for p in EXPLICIT_ALIASES if p.board != "muzi_base")
        self.assertEqual(len(standard), 16)
        script = r"""
set -eu
source ./build.sh
for role in repeater room_server; do
  base=WioTrackerL1-1W_$role
  for old in "$base" "${base}_lora_ota_no_external_sensors"; do
    test "$(get_onboard_qspi_normal_replacement "$old")" = "${base}_lora_ota"
  done
done
test "$(get_onboard_qspi_normal_replacement WioTrackerL1Eink_repeater_lora_ota_no_external_sensors)" = WioTrackerL1Eink_repeater
for target in "$@"; do
  if is_redundant_bulk_build_target "$target"; then exit 1; fi
  case "$target" in muzi_base_*) continue;; esac
  test "$(get_onboard_qspi_normal_replacement "${target}_lora_ota_no_external_sensors")" = "$target"
done
"""
        subprocess.run(["bash", "-c", script, "qspi-profiles", *sorted(standard)], cwd=ROOT, check=True)

    def test_qspi_profiles_preserve_base_optimization_unflags(self):
        baseline = set(shlex.split(text_option(self.config["nrf52_base"]["build_unflags"])))
        self.assertIn("-Ofast", baseline)
        for profile in EXPLICIT_ALIASES:
            with self.subTest(target=profile.target):
                options = self.options(profile.target)
                unflags = set(shlex.split(text_option(options.get("build_unflags", ""))))
                self.assertTrue(baseline <= unflags, "missing inherited build_unflags: " + repr(baseline - unflags))
                self.assertIn("-Oz", shlex.split(text_option(options.get("build_flags", ""))))

    def test_wireless_bridges_use_their_onboard_qspi(self):
        for target in ("Xiao_nrf52_repeater_bridge_nrf52", "SenseCap_Solar_repeater_bridge_nrf52"):
            with self.subTest(target=target):
                options = self.options(target)
                defines = effective_defines(options)
                self.assertEqual(options.get("board_build.ldscript"), XIAO)
                for name in ("WITH_NRF52_WIRELESS_BRIDGE", "ENABLE_OTA", "OTA_FLASH_STORE",
                             "OTA_QSPI_STORE", "OTA_QSPI_BOOTLOADER_UPDATE"):
                    self.assertEqual(defines.get(name), "1", name)
                for name in (*INTERNAL_ONLY, "MESH_GP37_STANDARD_PACK", "MOTA_SD06_BOARD"):
                    self.assertNotIn(name, defines)

    def test_xiao_normal_repeaters_have_a_disabled_merged_uart_driver(self):
        for target in ("Xiao_nrf52_repeater", "solarxiao_30S_repeater", "solarxiao_33S_repeater"):
            with self.subTest(target=target):
                options = self.options(target)
                defines = effective_defines(options)
                expected = {
                    "WITH_RS232_BRIDGE": "Serial1",
                    "WITH_RS232_BRIDGE_UART": "1",
                    "WITH_RS232_BRIDGE_RX": "PIN_SERIAL1_RX",
                    "WITH_RS232_BRIDGE_TX": "PIN_SERIAL1_TX",
                    "BRIDGE_MAX_BAUD": "500000",
                    "RS232_BRIDGE_MERGED": "1",
                }
                for name, value in expected.items():
                    self.assertEqual(defines.get(name), value, name)
                self.assertNotIn("RS232_BRIDGE_DEFAULT_ON", defines)
                self.assertNotIn("WITH_MQTT_BRIDGE", defines)
                self.assertTrue(source_selected(options, "helpers/bridges/RS232Bridge.cpp"))
        legacy = self.options("Xiao_nrf52_repeater_bridge_rs232")
        defines = effective_defines(legacy)
        self.assertEqual(defines.get("WITH_RS232_BRIDGE"), "Serial1")
        self.assertNotIn("RS232_BRIDGE_MERGED", defines)
        self.assertNotIn("OTA_QSPI_STORE", defines)
        self.assertEqual(legacy.get("board_build.ldscript"), V7)
        self.assertTrue(source_selected(legacy, "helpers/bridges/RS232Bridge.cpp"))

    def test_effective_defines_honor_undefines_and_removed_definitions(self):
        options = {
            "build_flags": ["-D ENABLE_OTA=0 -UENABLE_OTA -DENABLE_OTA=1",
                            "-D QSPIFLASH=1 -D ZERO_IS_DEFINED=0 -UABSENT"],
            "build_unflags": "-D QSPIFLASH=1",
        }
        self.assertEqual(effective_defines(options), {"ZERO_IS_DEFINED": "0"})
        self.assertEqual(effective_defines({
            "build_flags": "-D QSPIFLASH=1 -D KEEP=2",
            "build_unflags": "-DQSPIFLASH",
        }), {"KEEP": "2"})
        self.assertEqual(effective_defines({
            "build_flags": "-D LEVEL=1 -D LEVEL=2",
            "build_unflags": "-D LEVEL=1",
        }), {"LEVEL": "2"})

    def test_source_filters_keep_globs_inside_the_selected_directory(self):
        options = {"build_src_filter": "+<*.cpp> +<helpers/*.cpp>"}
        self.assertFalse(source_selected(options, "../examples/simple_repeater/main.cpp"))
        self.assertFalse(source_selected(options, "helpers/ota/OtaStoreQspiNrf52.cpp"))
        options["build_src_filter"] = "+<*>"
        self.assertFalse(source_selected(options, "../examples/simple_repeater/main.cpp"))
        self.assertTrue(source_selected(options, "helpers/ota/OtaStoreQspiNrf52.cpp"))
        options["build_src_filter"] = "+<../examples/simple_repeater>"
        self.assertTrue(source_selected(options, "../examples/simple_repeater/main.cpp"))
        options["build_src_filter"] = "+<helpers/ota> -<helpers/ota/OtaStoreQspiNrf52.cpp>"
        self.assertFalse(source_selected(options, "helpers/ota/OtaStoreQspiNrf52.cpp"))
        options["build_src_filter"] += " +<helpers/ota/OtaStoreQspiNrf52.cpp>"
        self.assertTrue(source_selected(options, "helpers/ota/OtaStoreQspiNrf52.cpp"))


if __name__ == "__main__":
    unittest.main()
