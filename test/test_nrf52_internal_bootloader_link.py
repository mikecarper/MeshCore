#!/usr/bin/env python3
"""Build-wiring and memory-map contracts for the nRF52840 hybrid mOTA linkers."""

import ast
import configparser
import contextlib
import io
import json
import os
from pathlib import Path
import re
import runpy
import shutil
import subprocess
import tempfile
import unittest
from unittest import mock


ROOT = Path(__file__).resolve().parents[1]
SCRIPT = ROOT / "scripts" / "nrf52_internal_bootloader_link.py"
V6_TARGET = "RAK_3401_repeater_lora_ota_no_external_sensors"
V7_TARGET = "KeepteenLT1_repeater_lora_ota_no_external_sensors"


class FakeBoardConfig:
    def __init__(self, values):
        self.values = dict(values)
        self.updates = []

    def get(self, key, default=None):
        return self.values.get(key, default)

    def update(self, key, value):
        self.values[key] = value
        self.updates.append((key, value))


class FakeEnvironment:
    def __init__(self, project, pioenv, board):
        self.values = {
            "PROJECT_DIR": str(project),
            "PIOENV": pioenv,
        }
        self.board = board
        self.cppdefines = []
        self.linkflags = []
        self.replacements = {}

    def __getitem__(self, key):
        return self.values[key]

    def get(self, key, default=None):
        return self.values.get(key, default)

    def BoardConfig(self):
        return self.board

    def AppendUnique(self, **values):
        if "SRC_FILTER" in values:
            self.values.setdefault("SRC_FILTER", []).extend(values["SRC_FILTER"])
            return
        if "LINKFLAGS" in values:
            self.assert_only_key(values, "LINKFLAGS")
            self.linkflags.extend(values["LINKFLAGS"])
            return
        self.assert_only_key(values, "CPPDEFINES")
        for value in values["CPPDEFINES"]:
            if value not in self.cppdefines:
                self.cppdefines.append(value)

    def Replace(self, **values):
        self.replacements.update(values)

    @staticmethod
    def assert_only_key(values, expected):
        if set(values) != {expected}:
            raise AssertionError(f"unexpected fake-SCons call: {values!r}")


def run_selector(*, pioenv, board_values, project=ROOT, requested=False, legacy_flash=None,
                 flags=(), cppdefines=(), board_id=None):
    board = FakeBoardConfig(board_values)
    environment = FakeEnvironment(project, pioenv, board)
    environment.values.update(BUILD_FLAGS=flags, CPPDEFINES=cppdefines)
    if board_id is not None:
        environment.values["BOARD"] = board_id
    process_environment = (
        {"MESHCORE_NRF52_INTERNAL_BOOTLOADER_UPDATE": "1"}
        if requested else {}
    )
    if legacy_flash is not None:
        process_environment["MESHCORE_NRF52_LEGACY_FLASH_OTA"] = legacy_flash
    output = io.StringIO()
    with mock.patch.dict(os.environ, process_environment, clear=True):
        with contextlib.redirect_stdout(output):
            runpy.run_path(
                str(SCRIPT),
                init_globals={
                    "Import": lambda name: None,
                    "env": environment,
                },
            )
    return environment, output.getvalue()


def integer_expression(expression):
    """Evaluate the integer +/- expressions used by these MEMORY declarations."""
    tree = ast.parse(expression.strip(), mode="eval")

    def evaluate(node):
        if isinstance(node, ast.Expression):
            return evaluate(node.body)
        if isinstance(node, ast.Constant) and type(node.value) is int:
            return node.value
        if isinstance(node, ast.UnaryOp) and isinstance(node.op, (ast.UAdd, ast.USub)):
            value = evaluate(node.operand)
            return value if isinstance(node.op, ast.UAdd) else -value
        if isinstance(node, ast.BinOp) and isinstance(node.op, (ast.Add, ast.Sub)):
            left = evaluate(node.left)
            right = evaluate(node.right)
            return left + right if isinstance(node.op, ast.Add) else left - right
        raise ValueError(f"unsupported linker expression: {expression!r}")

    return evaluate(tree)


def memory_regions(path):
    text = path.read_text(encoding="utf-8")
    match = re.search(r"\bMEMORY\s*\{(?P<body>.*?)\}\s*SECTIONS\b", text, re.S)
    if not match:
        raise AssertionError(f"no MEMORY block in {path}")
    regions = {}
    pattern = re.compile(
        r"^\s*(?P<name>[A-Za-z_]\w*)\s*\([^)]*\)\s*:\s*"
        r"ORIGIN\s*=\s*(?P<origin>.*?),\s*LENGTH\s*=\s*(?P<length>.*?)\s*$",
        re.M,
    )
    for region in pattern.finditer(match.group("body")):
        regions[region.group("name")] = (
            integer_expression(region.group("origin")),
            integer_expression(region.group("length")),
        )
    return regions


def c_integer(path, name):
    text = path.read_text(encoding="utf-8")
    match = re.search(
        rf"\b{re.escape(name)}\s*=\s*(0x[0-9A-Fa-f]+|[0-9]+)u?\s*;",
        text,
    )
    if not match:
        raise AssertionError(f"cannot find {name} in {path}")
    return int(match.group(1), 0)


class Nrf52InternalBootloaderSelectorTest(unittest.TestCase):
    def test_role_storage_inventory(self):
        import sys
        with mock.patch.object(sys, "path", [str(ROOT / "tools/mota"), *sys.path]):
            import motalib
            import sd06
        roles = sd06.role_profiles()
        self.assertEqual(len(roles), 102)
        for target, (name, hardware, board) in roles.items():
            with self.subTest(name=name):
                self.assertEqual(motalib.hardware_id_for_env(name), hardware)
                self.assertEqual(motalib.target_id_for_env(name), target)
                recovery, _, pages = sd06.BOARDS[board]
                record, _ = sd06.role_record(recovery, target, hardware)
                self.assertEqual(record, recovery.to_bytes(4, "little") + target.to_bytes(4, "little"))
                with self.assertRaises(ValueError):
                    sd06.role_record(recovery ^ 1, target, hardware)
                suffix = "v6" if pages == 37 else "v7"
                values = {"build.mcu": "nrf52840", "build.ldscript": f"nrf52840_s140_{suffix}.ld"}
                flags = "-DENABLE_OTA=1 -DOTA_FLASH_STORE=1"
                if name in sd06.TOWER_ROLES:
                    values["build.ldscript"] = "nrf52840_s140_v6_sd_ota.ld"
                    flags += (" -DHELTEC_TOWER_V2_SDCARD=1 -DOTA_TOWER_AUTO_STORE=1"
                              " -DOTA_SD_STORE=1 -DOTA_SD_BOOTLOADER_UPDATE=1")
                for adaptive in (False, True) if name.startswith("RAK_") else (False,):
                    selected, _ = run_selector(pioenv=name, board_values=values,
                        flags=flags + (" -DOTA_RAK_AUTO_STORE -DOTA_QSPI_STORE" if adaptive else ""))
                    defs = dict(d for d in selected.cppdefines if isinstance(d, tuple))
                    if name in sd06.TOWER_ROLES:
                        self.assertIn("OTA_HYBRID_RAM_STORE", selected.cppdefines)
                        self.assertNotIn("OTA_INTERNAL_BOOTLOADER_UPDATE", selected.cppdefines)
                        self.assertTrue(selected.replacements["LDSCRIPT_PATH"].endswith("_v6_mota64.ld"))
                    self.assertEqual(int(defs["MOTA_SD06_BOARD"], 0), recovery)
                    self.assertEqual(int(defs["MOTA_TARGET_ID"], 0), target)
                    self.assertEqual(defs["MOTA_PREAPP_PAGES"], pages)
                    self.assertIn("+<helpers/ota/OtaPreApp.c>", selected["SRC_FILTER"])

    def test_release_aliases_select_recovery_on_the_actual_build_environment(self):
        for base, target, recovery, linker in (
                ("ThinkNode_M4_repeater", 0x4984B8A7, 0x5A101420, "v6"),
                ("ThinkNode_M4_room_server", 0x4443D1FA, 0x5A101420, "v6"),
                ("MeshTracker_X1_repeater", 0xDFAF3348, 0x5A100520, "v7"),
                ("MeshTracker_X1_room_server", 0x0AB6B419, 0x5A100520, "v7"),
                ("MeshTracker_X1_sensor", 0xC2C59A26, 0x5A100520, "v7"),
                ("RAK_4631_room_server_ethernet", 0x96FC4C26, 0x5A463120, "v6"),
                ("Heltec_tower_v2_room_server", 0xD227FDD4, 0x5A000220, "v6_sd_ota")):
            with self.subTest(base=base):
                tower = linker.endswith("_sd_ota")
                values = {"build.mcu": "nrf52840", "build.ldscript": f"nrf52840_s140_{linker}.ld"}
                flags = "-DENABLE_OTA=1 -DOTA_FLASH_STORE=1"
                if tower:
                    flags += (" -DHELTEC_TOWER_V2_SDCARD=1 -DOTA_TOWER_AUTO_STORE=1"
                              " -DOTA_SD_STORE=1 -DOTA_SD_BOOTLOADER_UPDATE=1")
                    with self.assertRaisesRegex(RuntimeError, "unexpected MeshTower"):
                        run_selector(pioenv=base, board_values=values, flags=flags + " -DMOTA_TARGET_ID=0x0A9DBBF0")
                selected, _ = run_selector(pioenv=base, board_values=values, requested=not tower,
                                           flags=flags + f" -DMOTA_TARGET_ID={target:#x}")
                defs = dict(d for d in selected.cppdefines if isinstance(d, tuple))
                self.assertNotIn("MOTA_TARGET_ID", defs)
                self.assertEqual(int(defs["MOTA_SD06_BOARD"], 0), recovery)
                self.assertEqual(defs["MESH_GP37_STANDARD_PACK"], 1)
                self.assertIn("OTA_SETTINGS_SPILL", selected.cppdefines)
                self.assertEqual("OTA_INTERNAL_BOOTLOADER_UPDATE" in selected.cppdefines, not tower)

    def test_role_storage_rejects_cross_board_and_excludes_external(self):
        values = {"build.mcu": "nrf52840", "build.ldscript": "nrf52840_s140_v6.ld"}
        flags = "-DENABLE_OTA=1 -DOTA_FLASH_STORE=1"
        with self.assertRaisesRegex(RuntimeError, "build hardware"):
            run_selector(pioenv=V6_TARGET, board_values=values,
                         flags=flags + " -DMOTA_TARGET_ID=0xF7E47568")
        for extra in ("-DOTA_SEEDER_ONLY", "-DOTA_QSPI_STORE", "-DOTA_SD_STORE"):
            selected, _ = run_selector(pioenv=V6_TARGET, board_values=values, flags=flags + " " + extra)
            self.assertNotIn("MOTA_SD06_BOARD", dict(d for d in selected.cppdefines if isinstance(d, tuple)))

    def test_x1_slot_linker_requires_actual_external_filesystem_and_full_build(self):
        target = "MeshTracker_X1_companion_radio_usb"
        config = dict(pioenv=target, board_id="seeed-mesh-tracker-x1",
                      board_values={"build.mcu": "nrf52840",
                                    "build.ldscript": "boards/nrf52840_s140_v7_extrafs.ld"})
        flags = "-DCOMPANION_RADIO_FULL=1 -D QSPIFLASH -DMOTA_MANUAL_COMPANION_SLOTS -DMOTA_X1_LFS_SLOTS=1"
        selected, _ = run_selector(**config, flags=flags)
        self.assertEqual(selected.replacements["LDSCRIPT_PATH"], str(ROOT / "boards/nrf52840_s140_v7.ld"))
        self.assertEqual(selected.board.get("upload.maximum_size"), 0xD4000 - 0x27000)
        for override in [dict(flags=flags + " -UQSPIFLASH"), dict(flags=flags + " -UCOMPANION_RADIO_FULL"),
                         dict(flags=flags + " -UMOTA_MANUAL_COMPANION_SLOTS"),
                         dict(board_id="wrong-board"), dict(requested=True)]:
            with self.subTest(override=override), self.assertRaisesRegex(RuntimeError, "external QSPI"):
                run_selector(**{**config, "flags": flags, **override})
        # Sensor is now a receiver. It must reject the Companion's ExtraFS linker.
        with self.assertRaisesRegex(RuntimeError, "non-ExtraFS"):
            run_selector(**{**config, "flags": flags, "pioenv": "MeshTracker_X1_sensor"})
        for override in [dict(flags=flags + " -UMOTA_X1_LFS_SLOTS"),
                         dict(pioenv="MeshTracker_X1_companion_radio_ble"), dict(pioenv="t1000e_companion_radio_usb")]:
            with self.subTest(override=override):
                untouched, _ = run_selector(**{**config, "flags": flags, **override})
                self.assertEqual(untouched.board.updates, [])

    def test_legacy_sd_receiver_reserves_auth_without_hybrid_features(self):
        for flags, cppdefines in (("-D OTA_SD_STORE=1", ()),
                                  ((), [("OTA_SD_STORE", 1)]),
                                  ("-DOTA_SD_STORE -DOTA_SEEDER_ONLY -UOTA_SEEDER_ONLY", ())):
            with self.subTest(flags=flags, cppdefines=cppdefines):
                environment, output = run_selector(
                    pioenv="RAK_4631_repeater_lora_ota_no_external_sensors",
                    legacy_flash="1", flags=flags, cppdefines=cppdefines,
                    board_values={"build.mcu": "nrf52840",
                                  "build.ldscript": "boards/nrf52840_s140_v6.ld"},
                )
                expected = str(ROOT / "boards/nrf52840_s140_v6_sd_ota.ld")
                self.assertEqual(environment.cppdefines, [])
                self.assertEqual(environment.board.updates, [("build.ldscript", expected)])
                self.assertEqual(environment.replacements, {"LDSCRIPT_PATH": expected})
                self.assertIn("reserved SD authorization", output)

    def test_legacy_source_only_or_undefined_sd_keeps_ordinary_linker(self):
        for flags in ("-DOTA_SD_STORE -DOTA_SEEDER_ONLY=1",
                      "-DOTA_SD_STORE -UOTA_SD_STORE",
                      "-DOTA_SD_STORE -DOTA_SEEDER_ONLY=0"):
            with self.subTest(flags=flags):
                environment, _ = run_selector(
                    pioenv=V6_TARGET, legacy_flash="1", flags=flags,
                    board_values={"build.mcu": "nrf52840",
                                  "build.ldscript": "nrf52840_s140_v6.ld"},
                )
                self.assertEqual(environment.board.updates, [])
                self.assertEqual(environment.replacements, {})

    def test_legacy_sd_unknown_reservation_map_fails_closed(self):
        with self.assertRaisesRegex(RuntimeError, "missing legacy SD authorization linker"):
            run_selector(pioenv=V7_TARGET, legacy_flash="1", flags="-DOTA_SD_STORE=1",
                         board_values={"build.mcu": "nrf52840",
                                       "build.ldscript": "nrf52840_s140_v7.ld"})

    def test_legacy_flash_preserves_linker_for_direct_and_release_builds(self):
        for requested in (False, True):
            with self.subTest(requested=requested):
                environment, output = run_selector(
                    pioenv=V6_TARGET, requested=requested, legacy_flash="1",
                    board_values={"build.mcu": "nrf52840",
                                  "build.ldscript": "boards/nrf52840_s140_v6.ld"},
                )
                self.assertEqual(environment.cppdefines, [])
                self.assertEqual(environment.linkflags, [])
                self.assertEqual(environment.board.updates, [])
                self.assertEqual(environment.replacements, {})
                self.assertIn("no hybrid RAM or bootloader self-update", output)

    def test_legacy_flash_rejects_unqualified_target_and_typo(self):
        for target, value, error in (
            ("RAK_3401_repeater", "1", "qualified internal"),
            (V6_TARGET, "yes", "must be 0 or 1"),
        ):
            with self.subTest(target=target, value=value):
                with self.assertRaisesRegex(RuntimeError, error):
                    run_selector(pioenv=target, legacy_flash=value,
                                 board_values={"build.mcu": "nrf52840"})

    def test_legacy_flash_still_validates_mcu_and_memory_map(self):
        for mcu, linker in (("nrf52832", "nrf52840_s140_v6.ld"),
                            ("nrf52840", "nrf52840_s140_v6_mota64.ld"),
                            ("nrf52840", "custom_nrf52840_s140_v6.ld")):
            with self.subTest(mcu=mcu, linker=linker):
                with self.assertRaisesRegex(RuntimeError, "normal S140 v6/v7"):
                    run_selector(pioenv=V6_TARGET, legacy_flash="1",
                                 board_values={"build.mcu": mcu, "build.ldscript": linker})

    def test_settings_spill_follows_the_entire_internal_receiver_inventory(self):
        inventory = ROOT / "tools/mota/nrf52_internal_bootloader_targets.txt"
        targets = {line.strip() for line in inventory.read_text(encoding="utf-8").splitlines()
                   if line.strip() and not line.lstrip().startswith("#")}
        self.assertTrue({"Heltec_t096_repeater_lora_ota_no_external_sensors",
                         "RAK_3401_repeater_unified_lora_ota",
                         "RAK_4631_repeater_unified_lora_ota"} <= targets)
        for target in sorted(targets):
            with self.subTest(target=target):
                environment, _ = run_selector(
                    pioenv=target,
                    board_values={"build.mcu": "nrf52840",
                                  "build.ldscript": "nrf52840_s140_v6.ld"},
                )
                self.assertIn("OTA_HYBRID_RAM_STORE", environment.cppdefines)
                self.assertIn("OTA_SETTINGS_SPILL", environment.cppdefines)
                self.assertEqual(environment.linkflags, ["-ffunction-sections", "-fdata-sections"])

    def test_direct_v6_target_selects_hybrid_linker_and_features(self):
        environment, output = run_selector(
            pioenv=V6_TARGET,
            board_values={
                "build.mcu": "nrf52840",
                "build.ldscript": "boards/nrf52840_s140_v6.ld",
            },
        )
        expected = str(ROOT / "boards" / "nrf52840_s140_v6_mota64.ld")
        self.assertEqual(
            environment.cppdefines,
            ["OTA_INTERNAL_BOOTLOADER_UPDATE", "OTA_HYBRID_RAM_STORE", "OTA_SETTINGS_SPILL"],
        )
        self.assertEqual(environment.board.values["build.ldscript"], expected)
        self.assertEqual(environment.replacements, {"LDSCRIPT_PATH": expected})
        self.assertIn("nrf52840_s140_v6_mota64.ld", output)

    def test_arduino_v7_fallback_selects_v7_hybrid_linker(self):
        environment, output = run_selector(
            pioenv=V7_TARGET,
            board_values={
                "build.mcu": "NRF52840",
                "build.arduino.ldscript": "nrf52840_s140_v7.ld",
            },
        )
        expected = str(ROOT / "boards" / "nrf52840_s140_v7_mota64.ld")
        self.assertEqual(environment.board.updates, [("build.ldscript", expected)])
        self.assertEqual(environment.replacements["LDSCRIPT_PATH"], expected)
        self.assertIn("nrf52840_s140_v7_mota64.ld", output)

    def test_build_sh_environment_flag_activates_a_synthetic_alias(self):
        environment, _ = run_selector(
            pioenv="Heltec_tower_v2_repeater",
            requested=True,
            board_values={
                "build.mcu": "nrf52840",
                "build.ldscript": "boards/nrf52840_s140_v6.ld",
            },
        )
        self.assertIn("OTA_HYBRID_RAM_STORE", environment.cppdefines)
        self.assertIn("OTA_SETTINGS_SPILL", environment.cppdefines)
        self.assertTrue(environment.replacements["LDSCRIPT_PATH"].endswith("_v6_mota64.ld"))

    @unittest.skipUnless(shutil.which("bash"), "bash is required to exercise build aliases")
    def test_internal_receiver_aliases_select_bootloader_without_changing_board(self):
        roles = {
            "RAK_3401": ("room_server", "sensor"),
            "Heltec_t096": ("room_server", "sensor"),
            "Heltec_t1": ("room_server",),
            "Heltec_t114": ("room_server", "sensor"),
            "Heltec_t114_without_display": ("room_server",),
            "Mesh_pocket": ("room_server",),
            "heltec_meshpocket_v2": ("room_server",),
            "Heltec_mesh_solar": ("room_server",),
            "heltec_rc52": ("room_server",),
            "heltec_rc52_without_display": ("room_server",),
            "KeepteenLT1": ("room_server",),
            "wio_wm1110": ("room_server",),
            "Minewsemi_me25ls01": ("room_server",),
            "ProMicro": ("room_server", "sensor"),
            "ProMicro_m33s": ("room_server", "sensor"),
            "ProMicro_400m33s": ("room_server", "sensor"),
            "t1000e": ("room_server", "sensor"),
            "ThinkNode_M3": ("room_server",),
            "ThinkNode_M4": ("room_server",),
            "RAK_WisMesh_Tag": ("room_server", "sensor"),
            "R1Neo": ("room_server", "sensor"),
            "GAT562_30S_Mesh_Kit": ("room_server",),
            "GAT562_Mesh_Tracker_Pro": ("room_server",),
            "GAT562_Mesh_EVB_Pro": ("room_server",),
        }
        configs = []
        for path in (ROOT / "variants").glob("*/platformio.ini"):
            config = configparser.ConfigParser(interpolation=None, strict=False,
                                                inline_comment_prefixes=(";",))
            config.read(path, encoding="utf-8")
            configs.append(config)

        def hardware_ancestor(config, section):
            seen = set()
            while section.startswith("env:"):
                self.assertNotIn(section, seen)
                seen.add(section)
                self.assertTrue(config.has_section(section), section)
                # A receiver-specific storage override is not an internal slot.
                flags = config.get(section, "build_flags", fallback="")
                for excluded in ("OTA_QSPI_STORE", "OTA_SD_STORE", "OTA_RAK_AUTO_STORE"):
                    self.assertNotIn(excluded, flags)
                section = config.get(section, "extends", fallback="")
            self.assertTrue(section)
            return section

        aliases, bases = [], []
        inventory = (ROOT / "tools/mota/nrf52_internal_bootloader_targets.txt").read_text().splitlines()
        for board, board_roles in roles.items():
            for role in board_roles:
                base = f"{board}_{role}"
                alias = f"{base}_lora_ota_no_external_sensors"
                repeater = f"env:{board}_repeater"
                configs_with_base = [config for config in configs if config.has_section(f"env:{base}")]
                self.assertEqual(len(configs_with_base), 1, base)
                config = configs_with_base[0]
                self.assertEqual(hardware_ancestor(config, f"env:{base}"),
                                 hardware_ancestor(config, repeater), alias)
                self.assertIn(f"{board}_repeater_lora_ota_no_external_sensors", inventory)
                self.assertIn(alias, inventory)
                aliases.append(alias)
                bases.append(base)

        # Drive real synthetic-alias registration with a minimal resolved
        # config fixture. PIO is forbidden so this remains a host-only test.
        fixture = [[f"env:{base}", [["board", "nrf52840"],
                    ["build_flags", ["-DNRF52_PLATFORM=1"]]]] for base in bases]
        build_script = (ROOT / "build_legacy.sh").read_text(encoding="utf-8")
        for name in ("qualified_esp32_full_companion_bases",
                     "qualified_nrf52_full_companion_bases",
                     "qualified_esp32_named_full_companion_specs"):
            match = re.search(r"local -a " + name + r"=\((.*?)\n\s*\)", build_script, re.S)
            self.assertIsNotNone(match, name)
            for entry in match.group(1).splitlines():
                entry = entry.strip().strip("'")
                if not entry or entry.startswith("#"):
                    continue
                full = (entry.split("|", 1)[1] if "|" in entry else
                        entry.replace("companion_radio_ble", "companion_radio_full"))
                fixture.append([f"env:{full}", [["board", "fixture"],
                                ["build_flags", ["-DESP32_PLATFORM=1"]]]])
        script = r'''
set -eu
source build.sh
pio() { echo 'unexpected PlatformIO' >&2; return 99; }
ALL_PIO_ENVS=(fixture)
PIO_CONFIG_JSON=$TEST_PIO_CONFIG
init_project_context >/dev/null
for alias in "$@"; do
  base=${alias%_lora_ota_no_external_sensors}
  is_supported_build_env "$alias"
  [ "$(get_pio_build_env "$alias")" = "$base" ]
  BUILD_PROFILE_FOR_TARGET=standard
  supports_nrf52_internal_bootloader_update "$alias"
  PLATFORMIO_BUILD_SRC_FILTER=""
  PLATFORMIO_EXTRA_SCRIPTS=""
  apply_nrf52_lora_ota_build_recipe "$alias" "$base"
  [ "${MESHCORE_NRF52_INTERNAL_BOOTLOADER_UPDATE:-}" = 1 ]
  [[ "$PLATFORMIO_BUILD_SRC_FILTER" == *'helpers/ota/*.cpp'* ]]
  [[ "$PLATFORMIO_EXTRA_SCRIPTS" == *'tools/mota/pio_endf.py'* ]]
done
'''
        result = subprocess.run(["bash", "-c", script, "test", *aliases], cwd=ROOT,
                                env={**os.environ, "TEST_PIO_CONFIG": json.dumps(fixture)},
                                capture_output=True, text=True)
        self.assertEqual(result.returncode, 0, result.stderr)
        for alias, base in zip(aliases, bases):
            with self.subTest(alias=alias):
                version = "v7" if base.startswith(("t1000e_", "Minewsemi_me25ls01_", "wio_wm1110_")) else "v6"
                environment, _ = run_selector(
                    pioenv=base, requested=True,
                    board_values={"build.mcu": "nrf52840",
                                  "build.ldscript": f"boards/nrf52840_s140_{version}.ld"},
                )
                self.assertIn("OTA_INTERNAL_BOOTLOADER_UPDATE", environment.cppdefines)
                self.assertIn("OTA_HYBRID_RAM_STORE", environment.cppdefines)
                self.assertIn("OTA_SETTINGS_SPILL", environment.cppdefines)
                self.assertTrue(environment.replacements["LDSCRIPT_PATH"].endswith(f"_{version}_mota64.ld"))

    def test_unselected_nrf52_environment_is_untouched(self):
        environment, output = run_selector(
            pioenv="RAK_3401_repeater",
            board_values={
                "build.mcu": "nrf52840",
                "build.ldscript": "boards/nrf52840_s140_v6.ld",
            },
        )
        self.assertEqual(environment.cppdefines, [])
        self.assertEqual(environment.board.updates, [])
        self.assertEqual(environment.replacements, {})
        self.assertEqual(output, "")

    def test_wrong_mcu_and_nonstandard_linkers_fail_closed(self):
        cases = (
            ("nrf52832", "boards/nrf52840_s140_v6.ld"),
            ("nrf52840", "boards/nrf52840_s140_v6_extrafs.ld"),
            ("nrf52840", "boards/custom_nrf52840_s140_v6.ld"),
            ("nrf52840", ""),
        )
        for mcu, linker in cases:
            with self.subTest(mcu=mcu, linker=linker):
                with self.assertRaisesRegex(RuntimeError, "normal S140 v6/v7"):
                    run_selector(
                        pioenv=V6_TARGET,
                        board_values={
                            "build.mcu": mcu,
                            "build.ldscript": linker,
                        },
                    )

    def test_missing_selected_linker_fails_before_mutating_board(self):
        board = FakeBoardConfig({
            "build.mcu": "nrf52840",
            "build.ldscript": "nrf52840_s140_v6.ld",
        })
        environment = FakeEnvironment(ROOT, V6_TARGET, board)
        with mock.patch.object(Path, "is_file", return_value=False):
            with mock.patch.dict(os.environ, {}, clear=True):
                with self.assertRaisesRegex(RuntimeError, "missing mOTA hybrid linker"):
                    runpy.run_path(
                        str(SCRIPT),
                        init_globals={
                            "Import": lambda name: None,
                            "env": environment,
                        },
                    )
        self.assertEqual(board.updates, [])
        self.assertEqual(environment.replacements, {})


class Nrf52HybridLinkerContractTest(unittest.TestCase):
    def test_real_linker_markers_do_not_confuse_late_data_with_reservation(self):
        compiler, linker, nm, readelf = (
            shutil.which(name) for name in ("cc", "ld", "nm", "readelf"))
        if not all((compiler, linker, nm, readelf)):
            self.skipTest("native cc, ld, nm and readelf are required for linker fixtures")
        # A large framework registration prefix moves .data beyond the auth
        # ABI even in an unreserved map. Only the explicit region markers can
        # distinguish it from a genuinely reserved receiver layout.
        assembly = """
.section .persistent_magic,"aw"
.long 0
.section .persistent_data,"aw"
.long 0
.section .regulator_recovery,"aw"
.space 52
.section .svc_data,"aw"
.space 128
.section .fs_data,"aw"
.space 32
.section .data,"aw"
.long 0x3f800000
"""
        common = """
SECTIONS {
  .data : { __data_start__ = .; *(.data) } > RAM
}
__HeapBase = __data_start__ + SIZEOF(.data);
__HeapLimit = ORIGIN(RAM) + LENGTH(RAM);
"""
        with tempfile.TemporaryDirectory(prefix="meshcore-sd-auth-linker-") as directory:
            work = Path(directory)
            (work / "fixture.S").write_text(assembly, encoding="ascii")
            (work / "nrf52_common.ld").write_text(common, encoding="ascii")
            (work / "boards").mkdir()
            shutil.copyfile(ROOT / "boards/nrf52_heap_reserve.ld",
                            work / "boards/nrf52_heap_reserve.ld")
            subprocess.run([compiler, "-c", str(work / "fixture.S"), "-o", str(work / "fixture.o")],
                           check=True, capture_output=True, text=True, timeout=30)
            (work / "overflow.S").write_text(
                assembly.replace('.section .regulator_recovery,"aw"\n.space 52',
                                 '.section .regulator_recovery,"aw"\n.space 53'),
                encoding="ascii")
            subprocess.run([compiler, "-c", str(work / "overflow.S"),
                            "-o", str(work / "overflow.o")],
                           check=True, capture_output=True, text=True, timeout=30)
            for suffix in ("v6", "v7", "v6_extrafs", "v7_extrafs",
                           "v7_xiao_bootloader_ota", "v6_sd_ota", "v6_mota64", "v7_mota64",
                           "v6_qspi_bootloader_ota"):
                with self.subTest(suffix=suffix):
                    source = (ROOT / "boards" / f"nrf52840_s140_{suffix}.ld").read_text()
                    # Native tools suffice: omit only the ARM C library group;
                    # every production MEMORY/SECTIONS/ASSERT is kept verbatim.
                    source = re.sub(r"^GROUP\([^\n]*\)\s*$", "", source, flags=re.M)
                    (work / "fixture.ld").write_text(source, encoding="ascii")
                    linked = subprocess.run([linker, "-T", "fixture.ld", "fixture.o", "-o", "fixture.elf"],
                                            cwd=work, text=True, capture_output=True, timeout=30)
                    self.assertEqual(linked.returncode, 0, linked.stdout + linked.stderr)
                    output = subprocess.check_output([nm, str(work / "fixture.elf")], text=True)
                    symbols = {name: int(value, 16) for value, _kind, name in
                               (line.split() for line in output.splitlines())}
                    self.assertGreaterEqual(symbols["__data_start__"], 0x20006090)
                    self.assertEqual(symbols["__regulator_recovery_start__"], 0x20006050)
                    self.assertEqual(symbols["__otafix_health__"], 0x20006084)
                    self.assertEqual(symbols["__regulator_recovery_end__"], 0x20006090)
                    section_info = subprocess.check_output(
                        [readelf, "-SW", str(work / "fixture.elf")],
                        text=True)
                    self.assertRegex(section_info,
                                     r"\.regulator_recovery\s+NOBITS\s+0*20006050\s+\S+\s+0*40\s")
                    if suffix in ("v6", "v7", "v6_extrafs", "v7_extrafs", "v7_xiao_bootloader_ota", "v6_qspi_bootloader_ota"):
                        self.assertNotIn("__mota_sd_auth_start__", symbols)
                        self.assertNotIn("__mota_sd_auth_end__", symbols)
                    else:
                        self.assertEqual(symbols["__mota_sd_auth_start__"], 0x20006008)
                        self.assertEqual(symbols["__mota_sd_auth_end__"], 0x20006050)
                    overflow = subprocess.run(
                        [linker, "-T", "fixture.ld", "overflow.o", "-o", "overflow.elf"],
                        cwd=work, text=True, capture_output=True, timeout=30)
                    self.assertNotEqual(overflow.returncode, 0,
                                        "53-byte recovery record must fail the production link")

    def test_sd_authorization_has_explicit_reserved_boundaries(self):
        for suffix in ("v6_sd_ota", "v6_mota64", "v7_mota64"):
            with self.subTest(suffix=suffix):
                path = ROOT / "boards" / f"nrf52840_s140_{suffix}.ld"
                regions = memory_regions(path)
                source = path.read_text(encoding="utf-8")
                self.assertEqual(regions["RAM"][0], 0x20006090)
                self.assertEqual(regions["REGULATOR_RECOVERY_RAM"], (0x20006050, 64))
                self.assertEqual(regions["PERSISTENT_RAM"], (0x20006000, 80))
                self.assertIn("__mota_sd_auth_start__ = ", source)
                self.assertIn("__mota_sd_auth_end__ = ", source)
                self.assertIn("ASSERT(ORIGIN(RAM) >= __mota_sd_auth_end__,", source)
                if suffix == "v6_sd_ota":
                    self.assertEqual(regions["RAM"][1], 0x20040000 - 0x20006090)
                    self.assertIn("ASSERT(__mota_sd_auth_start__ == 0x20006008,", source)
                    self.assertIn("ASSERT(__mota_sd_auth_end__ == 0x20006050,", source)
                else:
                    self.assertIn("__mota_sd_auth_start__ = __mota_hybrid_handoff_start__;", source)
                    self.assertIn("__mota_sd_auth_end__ = __mota_hybrid_handoff_end__;", source)
        for version in ("v6", "v7"):
            source = (ROOT / "boards" / f"nrf52840_s140_{version}.ld").read_text()
            self.assertNotIn("__mota_sd_auth_", source)

    def test_v6_and_v7_maps_match_runtime_handoff_abi(self):
        handoff = ROOT / "src" / "helpers" / "ota" / "OtaHybridHandoff.h"
        layout = ROOT / "src" / "helpers" / "ota" / "OtaFlashLayout_nrf52.h"
        auth_start = c_integer(handoff, "MOTA_HYBRID_AUTH_ADDR")
        auth_len = c_integer(handoff, "MOTA_HYBRID_AUTH_LEN")
        arena_start = c_integer(layout, "MOTA_NRF52_HYBRID_RAM_START")
        arena_len = c_integer(layout, "MOTA_NRF52_HYBRID_RAM_SIZE")

        for version, flash_start in (("v6", 0x26000), ("v7", 0x27000)):
            with self.subTest(version=version):
                hybrid_path = ROOT / "boards" / f"nrf52840_s140_{version}_mota64.ld"
                normal_path = ROOT / "boards" / f"nrf52840_s140_{version}.ld"
                hybrid = memory_regions(hybrid_path)
                normal = memory_regions(normal_path)

                self.assertEqual(hybrid["FLASH"], normal["FLASH"])
                self.assertEqual(hybrid["FLASH"], (flash_start, 0xED000 - flash_start))
                self.assertEqual(hybrid["PERSISTENT_RAM"], (0x20006000, 8 + auth_len))
                self.assertEqual(auth_start, 0x20006000 + 8)
                self.assertEqual(hybrid["REGULATOR_RECOVERY_RAM"], (auth_start + auth_len, 64))
                self.assertEqual(normal["REGULATOR_RECOVERY_RAM"], hybrid["REGULATOR_RECOVERY_RAM"])
                self.assertEqual(hybrid["RAM"][0], auth_start + auth_len + 64)
                self.assertEqual(hybrid["RAM"][0] + hybrid["RAM"][1], arena_start)
                self.assertEqual(hybrid["MOTA_RAM"], (arena_start, arena_len))
                self.assertEqual(arena_start + arena_len, 0x20040000)
                self.assertEqual(
                    normal["RAM"][1] - hybrid["RAM"][1],
                    arena_len,
                )

    def test_linkers_export_and_assert_every_fixed_handoff_boundary(self):
        required = (
            "__mota_hybrid_handoff_start__ = ADDR(.persistent) + SIZEOF(.persistent);",
            "__mota_hybrid_handoff_end__ = ORIGIN(PERSISTENT_RAM) + LENGTH(PERSISTENT_RAM);",
            "ASSERT(ADDR(.persistent) == 0x20006000,",
            "ASSERT(SIZEOF(.persistent) == 8,",
            "ASSERT(__mota_hybrid_handoff_start__ == 0x20006008,",
            "ASSERT(__mota_hybrid_handoff_end__ == 0x20006050,",
            "ASSERT(__mota_hybrid_handoff_end__ - __mota_hybrid_handoff_start__ == 72,",
            "ASSERT(ORIGIN(REGULATOR_RECOVERY_RAM) == __mota_hybrid_handoff_end__,",
            "ASSERT(ORIGIN(RAM) == __regulator_recovery_end__,",
            "ASSERT(ORIGIN(RAM) + LENGTH(RAM) == ORIGIN(MOTA_RAM),",
            "ASSERT(ORIGIN(MOTA_RAM) + LENGTH(MOTA_RAM) == 0x20040000,",
            ".mota_ram (NOLOAD)",
            'INCLUDE "nrf52_common.ld"',
        )
        for version in ("v6", "v7"):
            with self.subTest(version=version):
                path = ROOT / "boards" / f"nrf52840_s140_{version}_mota64.ld"
                text = path.read_text(encoding="utf-8")
                for contract in required:
                    self.assertIn(contract, text)


if __name__ == "__main__":
    unittest.main()
