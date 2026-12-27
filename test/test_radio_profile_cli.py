"""Run the production shared profile command parser and persistence with a memory FS."""
from pathlib import Path
import itertools
import re
import shutil
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]

class RadioProfileCLITest(unittest.TestCase):
    def test_stm32_compact_errors_keep_other_platform_replies(self):
        compiler = shutil.which('g++') or shutil.which('clang++')
        self.assertIsNotNone(compiler)
        source = (ROOT/'src/helpers/RadioProfileCLI.cpp').read_text()
        blocks = re.findall(r'#if defined\(STM32_PLATFORM\) && MESH_CLI_COMPACT_REPLIES\n.*?#endif', source, re.S)
        self.assertEqual(len(blocks), 6)
        verbose = [
            'use get/set tx.reply auto|radio|radio2|both|off [force for radio2/both]',
            'use get/set radio2.cross [auto|on|off]', 'invalid radio2 command',
            'no regional MediaMesh preset; use tuple', 'MediaMesh region unavailable or full',
            'future UTC start/end required, within 24 days']
        concise = [
            'tx.reply auto|radio|radio2|both|off [force for radio2/both]',
            'radio2.cross [auto|on|off]', 'bad radio2 command',
            'no preset; use tuple', 'MediaMesh region unavailable/full',
            'future UTC start/end within 24 days']
        stm32 = ['tx.reply MODE [force:radio2/both]', 'auto|on|off', 'bad command',
                 'use tuple', 'scope unavailable/full', 'future UTC, <=24 days']
        harness = '#include <helpers/CLICommandUtils.h>\nnamespace mesh {\n'
        harness += '\n'.join('bool error%d(char* reply,size_t capacity){\n%s\nreturn true;}' % (i, block)
                             for i, block in enumerate(blocks))
        harness += '\n}\nint main(){char reply[160];\n'
        harness += '\n'.join('mesh::error%d(reply,sizeof(reply));puts(reply);' % i for i in range(len(blocks)))
        harness += '\n}\n'
        with tempfile.TemporaryDirectory(prefix='profile-stm32-replies-') as work:
            cpp, binary = Path(work)/'test.cpp', Path(work)/'test'
            cpp.write_text(harness)
            for flags, expected in (([], verbose), (['-DMESH_CLI_COMPACT_REPLIES=1'], concise),
                    (['-DSTM32_PLATFORM=1', '-DMESH_CLI_COMPACT_REPLIES=1'], stm32),
                    (['-DSTM32_PLATFORM=1', '-DMESH_CLI_COMPACT_REPLIES=0'], verbose)):
                with self.subTest(flags=flags):
                    compiled = subprocess.run([compiler, '-std=c++17', '-Os', '-Wall', '-Wextra',
                        *flags, '-I', str(ROOT/'src'), str(cpp), '-o', str(binary)],
                        capture_output=True, text=True, timeout=60)
                    self.assertEqual(compiled.returncode, 0, compiled.stderr)
                    ran = subprocess.run([str(binary)], capture_output=True, text=True, timeout=10)
                    self.assertEqual(ran.returncode, 0, ran.stderr)
                    self.assertEqual(ran.stdout.splitlines(), ['Error: '+text for text in expected])

    def test_repeater_retains_radio2_presets_schedules_and_transactions(self):
        compiler = shutil.which('g++') or shutil.which('clang++')
        self.assertIsNotNone(compiler)
        with tempfile.TemporaryDirectory(prefix='profile-repeater-') as work:
            binary = Path(work) / 'repeater'
            compiled = subprocess.run([
                compiler, '-std=c++17', '-Os', '-Wall', '-Wextra',
                '-DMESH_CLIENT_REPEATER_ONLY=1', '-DMESH_ENABLE_FLEET_CONTROL=0',
                '-DMESH_ENABLE_CARRIER_TOOLS=0',
                '-I', str(ROOT/'test/fixtures/radio_profiles/mocks'),
                '-I', str(ROOT/'test/mocks'), '-I', str(ROOT/'src'),
                str(ROOT/'src/helpers/RadioProfileCLI.cpp'),
                str(ROOT/'test/fixtures/radio_profiles/cli_test.cpp'),
                '-o', str(binary)], capture_output=True, text=True, timeout=60)
            self.assertEqual(compiled.returncode, 0, compiled.stderr)
            for scenario in (None, 'permanent_order', 'temporary_boundary', 'lease_creation',
                             'save_failure', 'schedule_permutations', 'storage_isolation',
                             'relative_schedule', 'spectrum_overlap', 'mediamesh', 'regional_mediamesh', 'media_scope'):
                with self.subTest(scenario=scenario):
                    ran = subprocess.run([str(binary)] + ([scenario] if scenario else []),
                                         capture_output=True, text=True, timeout=10)
                    self.assertEqual(ran.returncode, 0, ran.stdout + ran.stderr)
            symbols = subprocess.check_output(['nm', '-C', str(binary)], text=True)
            self.assertNotIn('RadioProfileCLI::stageChannelPreset(', symbols)
            self.assertNotIn('RadioProfileCLI::finishChannelPreset(', symbols)

    @unittest.skipUnless(sys.platform.startswith("linux"), "requires GNU ld --wrap")
    def test_compact_esp32_repeater_keeps_primary_flood_control(self):
        # Map the SPIFFS metadata probe to the same memory FS used by the CLI.
        with tempfile.TemporaryDirectory(prefix='fhss-repeater-') as work:
            source = Path(work) / 'compact.cpp'
            fixture = (ROOT / 'test/fixtures/radio_profiles/cli_test.cpp').read_text()
            source.write_text(fixture.split('int main(')[0] + r"""
#include <cerrno>
static MemoryFS* disk;
extern "C" int __wrap_stat(const char* path, struct stat*) {
  if (disk && !strncmp(path,"/spiffs/", 8) && disk->exists(path + 7)) return 0;
  errno = ENOENT;
  return -1;
}
int main() {
  Fixture f(true);
  disk = &f.fs;
  f.cli.restoreHopping();
  f.cli.beginRepeaterFloodPolicy();
  assert(f.cli.floodProfileAllowed(0));
  f.cmd("set radio.flood off");
  assert(!f.cli.floodProfileAllowed(0));
  assert(!f.cli.handle("set radio2 913,62.5,7,5,rx", f.reply, sizeof f.reply, false));
  f.cmd("set fhss default");
  assert(f.radio.p.hoppingActive() && !f.radio.p.enabled());
  f.cmd("set radio.flood on");
  assert(f.cli.floodProfileAllowed(0));
}
""")
            binary = Path(work) / 'compact'
            subprocess.run([shutil.which('g++') or 'clang++', '-std=c++17', '-Os', '-Wl,--wrap=stat',
                '-DMESH_CLIENT_REPEATER_ONLY=1', '-DMESH_ENABLE_FLEET_CONTROL=0',
                '-DMESH_ENABLE_CARRIER_TOOLS=0', '-DMESH_ENABLE_RADIO_DIRECTION=0',
                '-DMESH_ENABLE_FHSS=1', '-DMESH_FHSS_ONLY=1', '-DESP32_PLATFORM=1',
                '-include', 'Arduino.h', '-Itest/fixtures/radio_profiles', '-Itest/fixtures/radio_profiles/mocks',
                '-Itest/mocks', '-Isrc', '-Isrc/helpers', '-Iexamples/simple_repeater',
                'src/helpers/RadioProfileCLI.cpp', str(source), '-o', str(binary)],
                cwd=ROOT, check=True, timeout=60)
            subprocess.run([str(binary)], check=True, timeout=10)

    def test_channel_preset_preserves_secondary_owners(self):
        compiler = shutil.which('g++') or shutil.which('clang++')
        self.assertIsNotNone(compiler)
        with tempfile.TemporaryDirectory(prefix='profile-channel-owner-') as work:
            binary = Path(work) / 'channel-owner'
            compiled = subprocess.run([
                compiler, '-std=c++17', '-Wall', '-Wextra',
                '-DMESH_ENABLE_MESHTEXT_CHAT=1',
                '-I', str(ROOT/'test/fixtures/radio_profiles/mocks'),
                '-I', str(ROOT/'test/mocks'), '-I', str(ROOT/'src'),
                str(ROOT/'src/helpers/RadioProfileCLI.cpp'),
                str(ROOT/'test/fixtures/radio_profiles/cli_test.cpp'),
                '-o', str(binary)], capture_output=True, text=True, timeout=60)
            self.assertEqual(compiled.returncode, 0, compiled.stderr)
            subprocess.run([str(binary), 'channel_preset'], check=True, timeout=10)

    def test_all_companions_keep_rf_presets_without_unused_region_code(self):
        compiler = shutil.which('g++') or shutil.which('clang++')
        self.assertIsNotNone(compiler)
        code = r'''
#define main existing_cli_main
#include "test/fixtures/radio_profiles/cli_test.cpp"
#undef main
int main() {
  Fixture f;
  const float saved_primary_frequency = 910.525f;
  f.saved_primary_frequency = &saved_primary_frequency;
  MediaScope scope;
  f.cli.setMediaMeshScopeHandler(MediaScope::update, &scope);
  f.cmd("set radio2 mediamesh");
  f.advance(2000);
  assert(f.radio.p.enabled() && fabsf(f.radio.p.secondary.params.freq - 911.150f) < 0.0001f);
#if defined(COMPANION_RADIO_FULL) || MESH_ROLE_COMPANION
  assert(!scope.commits && !scope.checks);
#else
  assert(scope.enabled && scope.durable && scope.commits);
#endif
  f.cmd("set radio2 off");
  assert(!scope.enabled);
  printf("%zu", sizeof(mesh::RadioProfileCLI));
}
'''
        sizes = {}
        with tempfile.TemporaryDirectory(prefix='profile-region-role-') as work:
            source = Path(work)/'role.cpp'
            source.write_text(code, encoding='ascii')
            roles = {'infrastructure': [], 'full': ['-DCOMPANION_RADIO_FULL=1'],
                     'ordinary': ['-DMESH_ROLE_COMPANION=1']}
            for role, flags in roles.items():
                companion = role != 'infrastructure'
                binary = Path(work)/role
                compiled = subprocess.run([
                    compiler, '-std=c++17', '-Os', '-ffunction-sections',
                    '-fdata-sections', '-Wl,--gc-sections',
                    '-DMESH_ENABLE_FLEET_CONTROL=0', '-DMESH_ENABLE_CARRIER_TOOLS=0',
                    '-DMESH_ENABLE_MESHTEXT_CHAT=0', '-DMESH_ENABLE_HOST_KISS=0',
                    '-DMESH_ENABLE_ETHERNET_TUNNEL=0', *flags,
                    '-I', str(ROOT), '-I', str(ROOT/'test/fixtures/radio_profiles/mocks'),
                    '-I', str(ROOT/'test/mocks'), '-I', str(ROOT/'src'),
                    str(ROOT/'src/helpers/RadioProfileCLI.cpp'), str(source),
                    '-o', str(binary)], capture_output=True, text=True, timeout=60)
                self.assertEqual(compiled.returncode, 0, compiled.stderr)
                run = subprocess.run([str(binary)], capture_output=True, text=True, timeout=10)
                self.assertEqual(run.returncode, 0, run.stdout+run.stderr)
                sizes[role] = int(run.stdout)
                image = binary.read_bytes()
                for marker in (b'MediaMesh scope save pending', b'MediaMesh region unavailable or full'):
                    self.assertEqual(marker in image, not companion)
        for role in ('full', 'ordinary'):
            self.assertLess(sizes[role], sizes['infrastructure'])

    def test_commands_persistence_and_timers(self):
        compiler = shutil.which('g++') or shutil.which('clang++')
        self.assertIsNotNone(compiler)
        with tempfile.TemporaryDirectory() as work:
            # Compact STM32 images omit fleet staging. Both paths must preserve
            # local schedules, persistence retries and temporary lease bounds.
            for fleet_enabled, carrier_enabled in itertools.product((False, True), repeat=2):
                exe = Path(work) / f'profiles-{int(fleet_enabled)}-{int(carrier_enabled)}.exe'
                subprocess.run([compiler, '-std=c++17', '-Wall', '-Wextra',
                    f'-DMESH_ENABLE_FLEET_CONTROL={int(fleet_enabled)}',
                    f'-DMESH_ENABLE_CARRIER_TOOLS={int(carrier_enabled)}',
                    '-DMESH_ENABLE_RELAY_DAYLIGHT=1',
                    '-I', str(ROOT/'test/fixtures/radio_profiles/mocks'),
                    '-I', str(ROOT/'test/mocks'), '-I', str(ROOT/'src'),
                    str(ROOT/'src/helpers/RadioProfileCLI.cpp'),
                    str(ROOT/'test/fixtures/radio_profiles/cli_test.cpp'),
                    '-o', str(exe)], check=True, capture_output=True, text=True)
                for scenario in (None, 'permanent_order', 'temporary_boundary', 'lease_creation',
                                 'save_failure', 'schedule_permutations', 'storage_isolation',
                                 'relative_schedule', 'spectrum_overlap', 'mediamesh', 'regional_mediamesh', 'channel_preset',
                                 'media_scope'):
                    with self.subTest(fleet=fleet_enabled, carrier=carrier_enabled,
                                      scenario=scenario or 'commands_persistence_and_timers'):
                        subprocess.run([str(exe)] + ([scenario] if scenario else []), check=True)

if __name__ == '__main__':
    unittest.main()
