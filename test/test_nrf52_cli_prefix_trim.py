"""Check the opt-in nRF52 CLI size trim and its exact reply bytes."""

import importlib.util
from pathlib import Path
import re
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
SPEC = importlib.util.spec_from_file_location('nrf52_cli_prefix_trim', ROOT / 'scripts/nrf52_cli_prefix_trim.py')
TRIM = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(TRIM)


class Nrf52CliPrefixTrimTest(unittest.TestCase):
    def test_mini_dispatch_uses_single_byte_identical_functions(self):
        original = (ROOT / 'src/helpers/CommonCLI.cpp').read_text(encoding='utf-8')
        patched = TRIM.patched_source('src/helpers/CommonCLI.cpp', original)
        compact = TRIM.mini_compact_dispatch(patched)
        self.assertEqual(compact.count('__attribute__((noipa))') - patched.count('__attribute__((noipa))'), 5)
        for signature in ('handleCommand(', 'handleSetCmd(', 'handleGetCmd(',
                          'loadPrefsInt(', 'loadPrefs('):
            self.assertIn('__attribute__((noipa))\nvoid CommonCLI::' + signature, compact)

    def test_hook_is_opt_in_and_rejects_unqualified_roles(self):
        class Environment(dict):
            def subst(self, value):
                return value.replace('$PROJECT_DIR', str(ROOT)).replace(
                    '$BUILD_DIR', self.get('test_build', '$BUILD_DIR'))

            def BoardConfig(self):
                return {'build.mcu': self.get('test_mcu', 'nrf52840')}

            def AddBuildMiddleware(self, callback, pattern):
                self.setdefault('hooks', []).append((callback, pattern))

            def Append(self, **values):
                for key, items in values.items():
                    self[key] = [*self.get(key, []), *items]

        common = {'SRC_FILTER': ['+<../examples/simple_repeater>'], 'CPPDEFINES': []}
        off = Environment(**common, BUILD_FLAGS=['-DRAK_4631=1'])
        TRIM.install(off)
        self.assertNotIn('hooks', off)
        flags = ['-DRAK_4631=1', '-DMESH_CLI_SHARE_ERROR_PREFIXES=1',
                 '-DMESH_CLI_SHARE_REPLY_COPIES=1']
        active = Environment(**common, BUILD_FLAGS=flags)
        TRIM.install(active)
        self.assertEqual([pattern for _, pattern in active['hooks']],
                         ['*MyMesh.cpp', '*CommonCLI.cpp', '*OtaCli.cpp', '*CLIReplyCopy.cpp'])
        for selected in (flags[:-1], ['-DRAK_3401=0', *flags[1:]]):
            with self.subTest(flags=selected), self.assertRaises(ValueError):
                TRIM.install(Environment(**common, BUILD_FLAGS=selected))
        with self.assertRaises(ValueError):
            TRIM.install(Environment(BUILD_FLAGS=flags, CPPDEFINES=[],
                                     SRC_FILTER=['+<../examples/simple_sensor>']))
        mini_flags = ['-DSTM32_PLATFORM=1', '-DMESH_CLI_SHARE_ERROR_PREFIXES=1',
                      '-DMESH_CLI_SHARE_REPLY_COPIES=1']
        mini = dict(**common, BUILD_FLAGS=mini_flags, PIOENV='wio-e5-mini_repeater',
                    test_mcu='stm32wle5jc')
        with tempfile.TemporaryDirectory() as directory:
            exact_mini = Environment(**mini, test_build=directory)
            TRIM.install(exact_mini)
            self.assertIn('MESH_STM32_MINI_CLI_PACKING', exact_mini['CPPDEFINES'])
            header = Path(exact_mini['CPPPATH'][0]) / 'Stm32PackedCliRepliesGenerated.h'
            self.assertTrue(header.is_file())
        self.assertEqual([pattern for _, pattern in exact_mini['hooks']],
                         ['*MyMesh.cpp', '*CommonCLI.cpp', '*OtaCli.cpp', '*CLIReplyCopy.cpp',
                          '*RadioProfileCLI.cpp'])
        beam = dict(**common, PIOENV='Tbeam_repeater_observer_mqtt',
                    BOARD='ttgo-t-beam', test_mcu='esp32', BUILD_FLAGS=[
                        '-DESP32_PLATFORM=1', '-DMESH_UNIVERSAL_LTO=1', '-DWITH_MQTT_BRIDGE=1',
                        *flags[1:]])
        with tempfile.TemporaryDirectory() as directory:
            exact_beam = Environment(**beam, test_build=directory)
            TRIM.install(exact_beam)
            self.assertIn('MESH_REPEATER_CLI_PACKING', exact_beam['CPPDEFINES'])
            for board in ('RAK_4631', 'RAK_3401'):
                ota = Environment(**common, BUILD_FLAGS=[
                    '-D' + board + '=1', '-DENABLE_OTA=1', *flags[1:]], test_build=directory)
                TRIM.install(ota)
                self.assertIn('MESH_REPEATER_CLI_PACKING', ota['CPPDEFINES'])
                self.assertIn('*RadioProfileCLI.cpp', [pattern for _, pattern in ota['hooks']])
            self.assertEqual([pattern for _, pattern in exact_beam['hooks']],
                             [pattern for _, pattern in exact_mini['hooks']] +
                             ['*' + Path(path).name for path in TRIM.TBEAM_FULL_REPLIES])
            self.assertTrue((Path(exact_beam['CPPPATH'][0]) / 'Stm32PackedCliRepliesGenerated.h').is_file())
            room = dict(beam, PIOENV='Tbeam_room_server_observer_mqtt',
                        SRC_FILTER=['+<../examples/simple_room_server>'], CPPDEFINES=[])
            exact_room = Environment(**room, test_build=directory)
            TRIM.install(exact_room)
            self.assertIn('MESH_REPEATER_CLI_PACKING', exact_room['CPPDEFINES'])
            self.assertEqual([pattern for _, pattern in exact_room['hooks']],
                             [pattern for _, pattern in exact_beam['hooks']])
            for changed in ({'BOARD': 'other'}, {'PIOENV': 'Tbeam_room_server_observer_mqtt'},
                            {'BUILD_FLAGS': beam['BUILD_FLAGS'][1:]},
                            {'SRC_FILTER': ['+<../examples/simple_sensor>']}):
                with self.subTest(beam=changed), self.assertRaises(ValueError):
                    TRIM.install(Environment(**(beam | changed), test_build=directory))
        companion = Environment(BUILD_FLAGS=[
            '-DRAK_4631=1', '-DMESH_CLI_SHARE_ERROR_PREFIXES=1',
            '-DMESH_CLI_SHARE_REPLY_COPIES=1'], CPPDEFINES=[],
            SRC_FILTER=['+<../examples/companion_radio/*.cpp>'],
            PIOENV='RAK_4631_companion_radio_full')
        TRIM.install(companion)
        self.assertEqual(len(companion['hooks']), 4)
        with self.assertRaises(ValueError):
            TRIM.install(Environment(**(companion | {'PIOENV': 'RAK_4631_companion_radio_usb'})))
        pocket_flags = ['-DHELTEC_MESH_POCKET=1', '-DCOMPANION_RADIO_FULL=1',
                        '-DOTA_VARIANT=Mesh_pocket_companion_radio_full',
                        '-DMESH_CLI_SHARE_REPLY_COPIES=1', '-DMESH_CLI_SHARE_ERROR_PREFIXES=1',
                        '-DMESH_NRF52_COMPANION_CLI_PACKING=1']
        pocket = dict(SRC_FILTER=companion['SRC_FILTER'], CPPDEFINES=[],
                      PIOENV='Mesh_pocket_companion_radio_usb')
        full = Environment(**pocket, BUILD_FLAGS=pocket_flags)
        TRIM.install(full)
        self.assertEqual(len(full['hooks']), 4)
        for missing in range(3):
            with self.subTest(missing=pocket_flags[missing]), self.assertRaises(ValueError):
                TRIM.install(Environment(**pocket, BUILD_FLAGS=pocket_flags[:missing] + pocket_flags[missing + 1:]))
        for changed in ({'PIOENV': 'wio-e5-mini_sensor'}, {'PIOENV': 'wio-e5_repeater'},
                        {'test_mcu': 'stm32wl55jc'},
                        {'BUILD_FLAGS': mini_flags[1:]},
                        {'BUILD_FLAGS': mini_flags[:-1]},
                        {'SRC_FILTER': ['+<../examples/simple_sensor>']},
                        {'SRC_FILTER': ['+<../examples/simple_repeater>', '+<../examples/companion_radio>']}):
            with self.subTest(mini=changed), self.assertRaises(ValueError):
                TRIM.install(Environment(**(mini | changed)))

    def test_reviewed_sources_preserve_every_original_literal(self):
        calls = []
        for filename, (_, groups) in TRIM.CASES.items():
            original = (ROOT / filename).read_text(encoding='utf-8')
            patched = TRIM.patched_source(filename, original)
            for prefix, macro, function, count in groups:
                before = re.findall(r'strcpy\s*\(\s*reply\s*,\s*"' + re.escape(prefix)
                                    + r'((?:\\.|[^"\\])*)"\s*\)', original)
                after = re.findall(re.escape(macro) + r'\(reply, "((?:\\.|[^"\\])*)"\)', patched)
                self.assertEqual(len(before), count)
                self.assertEqual(after, before)
                calls.extend(f'check(mesh::cli::{function}, "{prefix}" "{literal}", "{literal}");'
                             for literal in before)
                if filename in TRIM.PAIRED_COUNTS:
                    quoted = r'((?:\\.|[^"\\])*)'
                    pair_before = re.findall(r'strcpy\s*\(\s*reply\s*,\s*MESH_CLI_REPLY_TEXT\(\s*"'
                        + re.escape(prefix) + quoted + r'"\s*,\s*"' + re.escape(prefix)
                        + quoted + r'"\s*\)\s*\)', original)
                    pair_after = re.findall(re.escape(macro)
                        + r'\(reply, MESH_CLI_REPLY_TEXT\("' + quoted + r'", "' + quoted + r'"\)\)', patched)
                    self.assertEqual(len(pair_before), TRIM.PAIRED_COUNTS[filename].get(prefix, 0))
                    self.assertEqual(pair_after, pair_before)
                    calls.extend(f'check(mesh::cli::{function}, MESH_CLI_REPLY_TEXT("{prefix}" "{verbose}", '
                                 f'"{prefix}" "{compact}"), MESH_CLI_REPLY_TEXT("{verbose}", "{compact}"));'
                                 for verbose, compact in pair_before)
            with self.assertRaises(ValueError):
                TRIM.patched_source(filename, original + '\n')
        self.assertGreater(len(calls), 200)
        helper_path = ROOT / 'src/helpers/CLIReplyCopy.cpp'
        helper = TRIM.patched_source('src/helpers/CLIReplyCopy.cpp', helper_path.read_text())
        with self.assertRaises(ValueError):
            TRIM.patched_source('src/helpers/CLIReplyCopy.cpp', helper_path.read_text() + '\n')

        compiler = shutil.which('g++')
        if not compiler:
            self.skipTest('C++ compiler unavailable')
        program = r'''
#include <cassert>
#include <cstring>
#include <helpers/CLIReplyText.h>
namespace mesh { namespace cli {
char* copyErrorDash(char*, const char*);
char* copyOkDash(char*, const char*);
char* copyOtaError(char*, const char*);
char* copyErrorColon(char*, const char*);
char* copyErrorComma(char*, const char*);
char* copyUpperErrorColon(char*, const char*);
} }
static void check(char* (*copy)(char*, const char*), const char* expected, const char* suffix) {
  char actual[512], reference[512];
  memset(actual, 0x55, sizeof(actual));
  memset(reference, 0x55, sizeof(reference));
  assert(strlen(expected) + 4 < sizeof(actual));
  assert(copy(actual + 2, suffix) == actual + 2);
  strcpy(reference + 2, expected);
  assert(memcmp(actual, reference, sizeof(actual)) == 0);
}
int main() {
''' + '\n'.join(calls) + '\n}\n'
        with tempfile.TemporaryDirectory(prefix='nrf-cli-prefix-') as directory:
            directory = Path(directory)
            unit, implementation, binary = directory / 'check.cpp', directory / 'CLIReplyCopy.cpp', directory / 'check'
            unit.write_text(program, encoding='utf-8')
            implementation.write_text(helper, encoding='utf-8')
            for compact in (0, 1):
                command = [compiler, '-std=c++17', '-Os', '-flto', '-Wall', '-Wextra', '-Werror',
                       '-DMESH_CLI_SHARE_REPLY_COPIES=1', '-DMESH_CLI_SHARE_MEMORY_OPERATIONS=1',
                       '-DMESH_CLI_COMPACT_REPLIES=' + str(compact),
                       '-DMESH_CLI_SHARE_ERROR_PREFIXES=1', '-I', str(ROOT / 'src'),
                       '-I', str(ROOT / 'src/helpers'), str(unit), str(implementation), '-o', str(binary)]
                subprocess.run(command, check=True, timeout=60)
                subprocess.run([str(binary)], check=True, timeout=30)

    def test_disabled_trim_macros_preserve_verbose_and_compact_replies(self):
        compiler = shutil.which('g++')
        if not compiler:
            self.skipTest('C++ compiler unavailable')
        checked = 0
        with tempfile.TemporaryDirectory(prefix='cli-prefix-fallback-') as directory:
            directory = Path(directory)
            unit, binary = directory / 'check.cpp', directory / 'check'
            for filename, (_, groups) in TRIM.CASES.items():
                original = (ROOT / filename).read_text(encoding='utf-8')
                patched = TRIM.patched_source(filename, original)
                start = patched.index('#if ' + TRIM.ENABLED)
                end = patched.index('#endif\n\n', start) + len('#endif\n\n')
                # Compile the actual emitted fallback definitions, rather
                # than reproducing their concatenation in the test harness.
                definitions = patched[start:end]
                calls = []
                quoted = r'((?:\\.|[^"\\])*)'
                for prefix, macro, _, _ in groups:
                    direct = re.findall(r'strcpy\s*\(\s*reply\s*,\s*"'
                        + re.escape(prefix) + quoted + r'"\s*\)', original)
                    calls.extend(f'CHECK({macro}, "{prefix}" "{suffix}", "{suffix}");'
                                 for suffix in direct)
                    pairs = re.findall(r'strcpy\s*\(\s*reply\s*,\s*MESH_CLI_REPLY_TEXT\(\s*"'
                        + re.escape(prefix) + quoted + r'"\s*,\s*"' + re.escape(prefix)
                        + quoted + r'"\s*\)\s*\)', original)
                    calls.extend(f'CHECK({macro}, MESH_CLI_REPLY_TEXT("{prefix}" "{verbose}", '
                                 f'"{prefix}" "{compact}"), MESH_CLI_REPLY_TEXT("{verbose}", "{compact}"));'
                                 for verbose, compact in pairs)
                checked += len(calls)
                program = r'''
#include <cassert>
#include <cstring>
#include <helpers/CLIReplyText.h>
''' + definitions + r'''
#define CHECK(COPY, EXPECTED, SUFFIX) do { \
  char actual[512], reference[512]; \
  memset(actual, 0x55, sizeof(actual)); \
  memset(reference, 0x55, sizeof(reference)); \
  assert(strlen(EXPECTED) + 4 < sizeof(actual)); \
  assert(COPY(actual + 2, SUFFIX) == actual + 2); \
  strcpy(reference + 2, EXPECTED); \
  assert(memcmp(actual, reference, sizeof(actual)) == 0); \
} while (0)
int main() {
''' + '\n'.join(calls) + '\n}\n'
                unit.write_text(program, encoding='utf-8')
                for compact in (0, 1):
                    with self.subTest(source=filename, compact=compact):
                        command = [compiler, '-std=c++17', '-Os', '-Wall', '-Wextra', '-Werror',
                            '-DMESH_CLI_SHARE_ERROR_PREFIXES=0', '-DMESH_CLI_SHARE_REPLY_COPIES=0',
                            '-DMESH_CLI_COMPACT_REPLIES=' + str(compact),
                            '-I', str(ROOT / 'src'), str(unit), '-o', str(binary)]
                        subprocess.run(command, check=True, timeout=60)
                        subprocess.run([str(binary)], check=True, timeout=30)
            self.assertEqual(checked, 468)


if __name__ == '__main__':
    unittest.main()
