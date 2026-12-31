#!/usr/bin/env python3
"""Exercise Full infrastructure selection and final compiler flag precedence."""
import copy
import configparser
import importlib.util
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
SPEC = importlib.util.spec_from_file_location("esp32_full_size", ROOT / "scripts/esp32_full_size.py")
POLICY = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(POLICY)


class Board(dict):
    pass


class FakeEnvironment(dict):
    def __init__(self, *, flash="4MB", mcu="esp32s3", role="simple_repeater"):
        super().__init__(SRC_FILTER="+<../examples/%s>" % role,
                         BUILD_FLAGS=[], CPPDEFINES=[], CCFLAGS=["-Os"],
                         CXXFLAGS=["-std=c++11", "-fexceptions"], CFLAGS=[], LINKFLAGS=["-Wl,--gc-sections"])
        self.board = Board({"build.mcu": mcu, "upload.flash_size": flash})
        self.middleware = []

    def BoardConfig(self):
        return self.board

    def PioPlatform(self):
        return type("Platform", (), {"name": "espressif32"})()

    def Replace(self, **values):
        self.update(values)

    def AppendUnique(self, **values):
        for key, items in values.items():
            self.setdefault(key, []).extend(item for item in items if item not in self.get(key, []))

    def AddBuildMiddleware(self, callback, pattern=None):
        self.middleware.append((callback, pattern))


class FullEsp32SizeTests(unittest.TestCase):
    def test_tbeam_full_observers_keep_radio2_and_compact_only_their_logs(self):
        script = r'''
source build.sh
ESP32_FULL_BUILD=$1
PLATFORMIO_BUILD_FLAGS="-DEXISTING=1"
record_build_reduction() { printf '%s\n' "$1"; }
apply_esp32_fhss_size_profile "$2"
printf '%s\n' "$PLATFORMIO_BUILD_FLAGS"
'''
        for full, target, compact in (
            ("1", "Tbeam_repeater_observer_mqtt", True),
            ("1", "Tbeam_room_server_observer_mqtt", True),
            ("0", "Tbeam_repeater_observer_mqtt", False),
            ("1", "Tbeam_SX1262_repeater_observer_mqtt", False),
            ("1", "Tbeam_companion_radio_full", False),
            ("1", "LilyGo_T3S3_room_server", False),
        ):
            with self.subTest(target=target, full=full):
                flags = subprocess.check_output(["bash", "-c", script, "test", full, target],
                                                cwd=ROOT, text=True)
                self.assertIn("-DEXISTING=1", flags)
                self.assertEqual("-include variants/lilygo_tbeam_universal/CompactArduinoLog.h" in flags, compact)
                self.assertEqual("-DMESH_COMPACT_GPS_MATH=1" in flags, compact)
                if compact:
                    self.assertIn("-DMESH_FHSS_COOPERATIVE_STORAGE=1", flags)
                    self.assertNotIn("MESH_FHSS_ONLY", flags)
                    self.assertNotIn("FHSS replaces Radio2", flags)

    def test_tbeam_compact_log_preserves_prefix_arguments_and_line_ending(self):
        header = ROOT / "variants/lilygo_tbeam_universal/CompactArduinoLog.h"
        with tempfile.TemporaryDirectory() as directory:
            tmp = Path(directory)
            (tmp / "esp32-hal-log.h").write_text(r'''
#define ARDUHAL_LOG_COLOR_E "<E>"
#define ARDUHAL_LOG_RESET_COLOR "</E>"
#define ARDUHAL_LOG_FORMAT(letter, format) "original"
#define log_e(format, ...) snprintf(out, sizeof(out), ARDUHAL_LOG_FORMAT(E, format), ##__VA_ARGS__)
''')
            program = r'''
#include <assert.h>
#include <stdio.h>
#include <string.h>
unsigned long millis(void) { return 123; }
int main(void) {
    char out[100];
    log_e("empty");
    assert(!strcmp(out, "<E>[   123][E] empty</E>\r\n"));
    log_e("x=%d %s %%", 7, "done");
    assert(!strcmp(out, "<E>[   123][E] x=7 done %</E>\r\n"));
}
'''
            for compiler, std, suffix in (("gcc", "gnu99", "c"), ("g++", "gnu++17", "cpp")):
                with self.subTest(compiler=compiler):
                    source = tmp / ("log." + suffix)
                    source.write_text(program)
                    flags = ["-DARDUINO_CORE_BUILD"] if suffix == "c" else []
                    subprocess.run([compiler, "-std=" + std, *flags, "-Werror", "-Wformat", "-I", tmp,
                                    "-include", header, source, "-o", tmp / "log"], check=True)
                    subprocess.run([tmp / "log"], check=True)
            # Third-party C sources such as QRCode define their own bool.
            # Pulling in the HAL first would introduce stdbool.h macros.
            subprocess.run(["gcc", "-x", "c", "-fsyntax-only", "-I", tmp, "-include", header, "-"],
                           input="#ifdef ARDUHAL_LOG_FORMAT\n#error unexpected HAL include\n#endif\n",
                           text=True, check=True)

    def test_direct_c3_observer_uses_compact_dual_ota_build(self):
        for name, role, expected in (("Xiao_C3_repeater_observer_mqtt", "simple_repeater", True),
                                     ("Xiao_C3_repeater", "simple_repeater", False),
                                     ("Xiao_C3_repeater_observer_mqtt", "companion_radio", False)):
            env = FakeEnvironment(mcu="esp32c3", role=role)
            env["PIOENV"] = name
            self.assertEqual(POLICY.install(env, {}), expected)
            if expected:
                self.assertIn("-fno-exceptions", env["CXXFLAGS"])

    def test_direct_tlora_c6_room_omits_unwind_tables_only_for_this_target(self):
        room = "LilyGo_Tlora_C6_room_server_"
        for target, mcu, role, selected in (
            (room, "esp32c6", "simple_room_server", True),
            (room, "esp32s3", "simple_room_server", False),
            (room, "esp32c6", "simple_repeater", False),
            ("Other_room_server", "esp32c6", "simple_room_server", False),
        ):
            with self.subTest(target=target, mcu=mcu, role=role):
                env = FakeEnvironment(mcu=mcu, role=role)
                env["PIOENV"] = target
                self.assertEqual(POLICY.install(env, {}), selected)
                self.assertEqual("-fno-unwind-tables" in env["LINKFLAGS"], selected)

    def test_portable_c6_room_replaces_inherited_flash_table(self):
        script = r'''
set -eu
source build.sh
target=LilyGo_Tlora_C6_room_server_lora_ota_no_external_sensors
BUILD_PROFILE_FOR_TARGET=standard
PIO_ENV_PLATFORM_BY_NAME[$target]=ESP32_PLATFORM
PIO_ENV_OTA_BY_NAME[$target]=1
PLATFORMIO_BUILD_FLAGS=""
PLATFORMIO_BUILD_UNFLAGS=""
apply_esp32_lora_ota_size_profile "$target"
printf '%s\n' "$PLATFORMIO_BUILD_FLAGS" "$PLATFORMIO_BUILD_UNFLAGS"
'''
        flags = subprocess.check_output(["bash", "-c", script], cwd=ROOT, text=True)
        self.assertIn("-DED25519_COMPACT_BASE=1", flags.splitlines()[0])
        self.assertIn("-D ED25519_SMALL_BASE=1", flags.splitlines()[1:])

    def test_constrained_boards_preserve_cli_text_with_shared_copies(self):
        config = configparser.ConfigParser(interpolation=None)
        config.read([ROOT / 'variants/ebyte_eora_s3/platformio.ini', ROOT / 'variants/xiao_c6/platformio.ini', ROOT / 'variants/lilygo_tlora_c6/platformio.ini'])
        sections = {'env:Ebyte_EoRa-S3_repeater_observer_mqtt', 'env:Xiao_C6_repeater_', 'env:LilyGo_Tlora_C6_repeater_',
                    'env:LilyGo_Tlora_C6_room_server_'}
        for name in config.sections():
            flags = config[name].get('build_flags', '')
            if name in sections:
                self.assertIn('-D MESH_CLI_SHARE_REPLY_COPIES=1', flags)
                self.assertNotIn('MESH_CLI_COMPACT_REPLIES', flags)
                if 'C6' in name:
                    self.assertIn('-D MESH_CLI_SHARE_MEMORY_OPERATIONS=1', flags)
                else:
                    self.assertNotIn('MESH_CLI_SHARE_MEMORY_OPERATIONS', flags)
            else:
                self.assertNotIn('MESH_CLI_SHARE_REPLY_COPIES', flags)
                self.assertNotIn('MESH_CLI_SHARE_MEMORY_OPERATIONS', flags)

    def test_constrained_parser_inlining_policy_does_not_affect_radio_or_libraries(self):
        env = FakeEnvironment(mcu='esp32c6')
        env['BUILD_FLAGS'] = ['-DMESH_CLI_SHARE_MEMORY_OPERATIONS=1']
        env.subst = lambda text: text.replace('$PROJECT_DIR', str(ROOT))
        class Node:
            def __init__(self, path): self.path = path
            def srcnode(self): return self
            def get_abspath(self): return str(ROOT / self.path)
        for path in ('src/helpers/CommonCLI.cpp', 'src/helpers/radiolib/RadioLibWrappers.cpp',
                     '.pio/libdeps/RadioLib/SX126x.cpp'):
            clone = copy.deepcopy(env)
            node = Node(path)
            self.assertIs(POLICY.prepare_source(clone, node), node)
            self.assertEqual('-fno-inline-functions-called-once' in clone['CCFLAGS'],
                             path == 'src/helpers/CommonCLI.cpp')

    def test_c6_lto_keeps_the_crypto_aes_sdk_call_boundary(self):
        env = FakeEnvironment(mcu="esp32c6")
        env["BUILD_FLAGS"] = ["-DMESH_UNIVERSAL_LTO=1", "-flto"]
        self.assertTrue(POLICY.install(env, {"MESHCORE_ESP32_FULL_BUILD": "1"}))
        _, (callback, pattern) = env.middleware
        self.assertEqual(pattern, "*Crypto*AESEsp32.cpp")
        node = object()
        self.assertIs(callback(env, node), node)
        self.assertIn("-fno-lto", env["CCFLAGS"])

    def test_only_one_full_esp32_infrastructure_role_is_selected(self):
        for role in POLICY.ROLES:
            self.assertTrue(POLICY.infrastructure_policy("espressif32", "esp32s3", "+<%s>" % role, full=True))
            self.assertFalse(POLICY.infrastructure_policy("espressif32", "esp32s3", "+<%s>" % role))
            self.assertFalse(POLICY.infrastructure_policy("nordicnrf52", "nrf52840", "+<%s>" % role, full=True))
            self.assertFalse(POLICY.infrastructure_policy("espressif32", "esp32", "+<%s>" % role, full=True, companion=True))
        self.assertFalse(POLICY.infrastructure_policy("espressif32", "esp32", "+<../examples/simple_repeater> +<../examples/simple_room_server>", full=True))
        for role in POLICY.EXCLUDED_ROLES:
            self.assertFalse(POLICY.infrastructure_policy("espressif32", "esp32", "+<../examples/simple_repeater> +<%s>" % role, full=True))
        self.assertFalse(POLICY.infrastructure_policy("espressif32", "esp32", "+<../examples/simple_repeater> -<../examples/simple_repeater/main.cpp>", full=True))

    def test_compact_crypto_scopes_small_flash_and_preserves_explicit_options(self):
        self.assertEqual(POLICY.compact_definitions(8 * 1024 * 1024), {})
        values = POLICY.compact_definitions(4 * 1024 * 1024)
        self.assertEqual(values, POLICY.COMPACT_DEFINES)
        self.assertNotIn("ED25519_COMPACT_BASE", values)
        self.assertNotIn("MAX_NEIGHBOURS", values)
        explicit = POLICY.compact_definitions(4 * 1024 * 1024,
                                             "-DED25519_SMALL_BASE=0 -UED25519_COMPACT_FIELD -DED25519_USE_CRYPTO_SHA512=0")
        for name in ("ED25519_SMALL_BASE", "ED25519_COMPACT_FIELD", "ED25519_USE_CRYPTO_SHA512"):
            self.assertNotIn(name, explicit)
        self.assertNotIn("ED25519_SMALL_BASE", POLICY.compact_definitions(4 * 1024 * 1024, "-DED25519_COMPACT_BASE=1"))

    def test_framework_and_library_flags_are_corrected_after_defaults(self):
        env = FakeEnvironment()
        self.assertTrue(POLICY.install(env, {"MESHCORE_ESP32_FULL_BUILD": "1"}))
        self.assertEqual(dict(env["CPPDEFINES"]), POLICY.COMPACT_DEFINES)
        self.assertEqual(len(env.middleware), 1)
        # Emulate Arduino appending its flags after pre-scripts and then
        # PlatformIO cloning environments for framework and dependency code.
        for label in ("framework", "dependency", "application"):
            clone = copy.deepcopy(env)
            clone["CCFLAGS"] += ["-funwind-tables", "-fasynchronous-unwind-tables", "-fexceptions"]
            clone["CXXFLAGS"] += ["-fexceptions", "-funwind-tables"]
            clone["LINKFLAGS"] += ["-fexceptions", "-fasynchronous-unwind-tables"]
            node = object()
            prepare, _ = env.middleware[0]
            self.assertIs(prepare(clone, node), node, label)
            for key in ("CCFLAGS", "CFLAGS", "CXXFLAGS", "LINKFLAGS"):
                self.assertFalse(POLICY.POSITIVE_FLAGS.intersection(clone[key]))
                self.assertTrue(set(POLICY.UNWIND_FLAGS).issubset(clone[key]))
            self.assertIn("-fno-exceptions", clone["CXXFLAGS"])
            self.assertIn("-Wl,--gc-sections", clone["LINKFLAGS"])
            self.assertIn("-Os", clone["CCFLAGS"])
            first = copy.deepcopy(dict(clone))
            POLICY.apply_final_flags(clone)
            self.assertEqual(dict(clone), first)

    def test_companion_standard_and_nrf52_environment_remain_unchanged(self):
        for args, process in (({}, {}), ({}, {"MESHCORE_ESP32_FULL_BUILD": "1", "MESHCORE_COMPANION_RADIO_FULL": "1"}),
                              ({"mcu": "nrf52840"}, {"MESHCORE_ESP32_FULL_BUILD": "1"}),
                              ({"role": "companion_radio"}, {"MESHCORE_ESP32_FULL_BUILD": "1"})):
            env = FakeEnvironment(**args)
            original = copy.deepcopy(dict(env))
            self.assertFalse(POLICY.install(env, process))
            self.assertEqual(dict(env), original)
            self.assertEqual(env.middleware, [])
        large = FakeEnvironment(flash="16MB")
        self.assertTrue(POLICY.install(large, {"MESHCORE_ESP32_FULL_BUILD": "1"}))
        self.assertEqual(large["CPPDEFINES"], [])

    def test_final_flags_remove_unwinding_without_changing_object_functions(self):
        compiler = shutil.which("g++")
        readelf = shutil.which("readelf")
        self.assertTrue(compiler and readelf)
        env = FakeEnvironment()
        env["CCFLAGS"] = ["-Os", "-funwind-tables", "-fasynchronous-unwind-tables"]
        POLICY.apply_final_flags(env)
        with tempfile.TemporaryDirectory() as directory:
            source = Path(directory) / "policy.cpp"
            source.write_text('struct Radio { virtual int receive() = 0; };\nint receive_packet(Radio* r) { return r->receive(); }\n')
            obj = source.with_suffix(".o")
            subprocess.run([compiler, *env["CCFLAGS"], *env["CXXFLAGS"], "-c", str(source), "-o", str(obj)], check=True)
            sections = subprocess.check_output([readelf, "-SW", str(obj)], text=True)
            symbols = subprocess.check_output(["nm", "-C", str(obj)], text=True)
            self.assertNotIn(".eh_frame", sections)
            self.assertIn("receive_packet(Radio*)", symbols)


if __name__ == "__main__":
    unittest.main()
