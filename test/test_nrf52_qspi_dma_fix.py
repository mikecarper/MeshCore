"""Exercise actual CustomLFS buffer declarations, DMA admission and build isolation."""
import importlib.util
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location('nrf52_qspi_dma_fix', ROOT / 'scripts/nrf52_qspi_dma_fix.py')
fix = importlib.util.module_from_spec(spec)
spec.loader.exec_module(fix)
FIXTURE = ROOT / 'test/fixtures/customlfs_qspi_dma'
RAW = (FIXTURE / 'CustomLFS_QSPIFlash.cpp').read_text(encoding='ascii')


def configure_method(source, marker='void CustomLFS_QSPIFlash::_configure_lfs()'):
    start = source.index(marker)
    opening = source.index('{', start)
    depth = 1
    for end in range(opening + 1, len(source)):
        if source[end] == '{': depth += 1
        elif source[end] == '}': depth -= 1
        if depth == 0: return source[start:end + 1]
    raise AssertionError('Unclosed reviewed configure method')


HARNESS = r'''
#include <cassert>
#include <cstdint>
#include <cstring>
#define HEX 16
struct SerialStub {
 template<class T> void print(T) {}
 template<class T> void println(T) {}
 template<class T> void println(T, int) {}
} Serial;
struct Config {
 void* context;
 void (*read)(); void (*prog)(); void (*erase)(); void (*sync)();
 uint32_t read_size, prog_size, block_size, block_count, lookahead;
 void *read_buffer, *prog_buffer, *lookahead_buffer, *file_buffer;
};
struct CustomLFS_QSPIFlash {
 Config _lfs_config{};
 bool _operation_pending = false, _qspi_initialized = true;
 uint32_t _sector_size = 4096, _total_size = 2097152;
 uint32_t _flash_addr = 0, _flash_total_size = 0, _block_size = 0;
 static void _qspi_read() {} static void _qspi_prog() {}
 static void _qspi_erase() {} static void _qspi_sync() {}
 void _configure_lfs();
};
@METHOD@
// Exact nrfx contract under test: RAM buffer must be word aligned. This
// adapter records admission and copies only after the alignment gate.
static unsigned admissions;
static bool dma(void* destination, const void* source, size_t bytes) {
 if ((reinterpret_cast<uintptr_t>(destination) & 3u) != 0 ||
     (reinterpret_cast<uintptr_t>(source) & 3u) != 0) return false;
 ++admissions; std::memcpy(destination, source, bytes); return true;
}
int main() {
 CustomLFS_QSPIFlash fs; fs._configure_lfs();
 auto saved = fs._lfs_config;
 assert(saved.context == &fs && saved.block_size == 4096 && saved.block_count == 512);
 assert(saved.read_size == 256 && saved.prog_size == 256 && saved.lookahead == 32);
 assert(saved.file_buffer == nullptr);
 for (void* buffer : {saved.read_buffer, saved.prog_buffer, saved.lookahead_buffer})
   assert((reinterpret_cast<uintptr_t>(buffer) & 3u) == 0);
 alignas(uint32_t) uint8_t pattern[256], media[256], bad[260];
 for (unsigned i=0; i<256; ++i) pattern[i] = static_cast<uint8_t>(i ^ 0xa5);
 std::memset(media, 0, sizeof(media)); std::memset(bad, 0, sizeof(bad));
 assert(!dma(bad + 1, pattern, 256) && !dma(media, bad + 1, 256));
 assert(admissions == 0 && bad[1] == 0 && media[0] == 0);
 assert(dma(saved.prog_buffer, pattern, 256));
 assert(dma(media, saved.prog_buffer, 256));
 assert(dma(saved.read_buffer, media, 256));
 assert(std::memcmp(saved.read_buffer, pattern, 256) == 0 && admissions == 3);
 fs._configure_lfs();
 assert(fs._lfs_config.read_buffer == saved.read_buffer);
 assert(fs._lfs_config.prog_buffer == saved.prog_buffer);
 assert(fs._lfs_config.lookahead_buffer == saved.lookahead_buffer);
 assert(std::memcmp(saved.read_buffer, pattern, 256) == 0);
}
'''


class QspiDmaFixTest(unittest.TestCase):
    def test_x1_littlefs_direct_io_accepts_flash_sources_and_misaligned_buffers(self):
        compiler = shutil.which('g++') or shutil.which('clang++')
        if not compiler:
            self.skipTest('Host C++ compiler required')
        patched = fix.patched_x1_source(RAW)
        methods = '\n'.join(configure_method(patched, 'int CustomLFS_QSPIFlash::_qspi_' + name + '(')
                            for name in ('prog', 'read'))
        code = r'''
#include <cassert>
#include <cstdint>
#include <cstring>
using lfs_block_t = uint32_t;
using lfs_off_t = uint32_t;
using lfs_size_t = uint32_t;
constexpr int LFS_ERR_IO = -5;
constexpr int HEX = 16;
struct { template<class T> void print(T) {} template<class T> void println(T, int) {} } Serial;
struct lfs_config { void *context; uint32_t block_size; };
alignas(uint32_t) static const uint8_t flash[768] = {12, 14, 16};
static bool nrfx_is_in_ram(const void* p) {
  uintptr_t addr = reinterpret_cast<uintptr_t>(p), start = reinterpret_cast<uintptr_t>(flash);
  return addr < start || addr >= start + sizeof(flash);
}
static bool nrfx_is_word_aligned(const void* p) { return !(reinterpret_cast<uintptr_t>(p) & 3); }
struct CustomLFS_QSPIFlash {
  uint8_t media[4096]{}; unsigned calls = 0, failOn = 0;
  bool qspiWrite(uint32_t addr, const void* p, uint32_t size) {
    if (!nrfx_is_in_ram(p) || !nrfx_is_word_aligned(p) || ++calls == failOn) return false;
    assert(addr + size <= sizeof(media)); memcpy(media + addr, p, size); return true;
  }
  bool qspiRead(uint32_t addr, void* p, uint32_t size) {
    if (!nrfx_is_in_ram(p) || !nrfx_is_word_aligned(p) || ++calls == failOn) return false;
    assert(addr + size <= sizeof(media)); memcpy(p, media + addr, size); return true;
  }
  static int _qspi_prog(const lfs_config*, uint32_t, uint32_t, const void*, uint32_t);
  static int _qspi_read(const lfs_config*, uint32_t, uint32_t, void*, uint32_t);
};
@METHODS@
int main() {
  CustomLFS_QSPIFlash fs; lfs_config cfg{&fs, 4096};
  alignas(uint32_t) uint8_t data[768], out[769];
  for (size_t i=0; i<sizeof(data); ++i) data[i] = uint8_t(i);
  assert(fs._qspi_prog(&cfg, 0, 256, flash, sizeof(flash)) == 0 && fs.calls == 3);
  assert(!memcmp(fs.media + 256, flash, sizeof(flash)));
  assert(fs._qspi_prog(&cfg, 0, 0, data, 768) == 0 && fs.calls == 4);
  assert(fs._qspi_prog(&cfg, 0, 4, data + 1, 512) == 0 && fs.calls == 6);
  assert(fs._qspi_read(&cfg, 0, 4, out + 1, 512) == 0 && fs.calls == 8);
  assert(!memcmp(out + 1, data + 1, 512));
  assert(fs._qspi_read(&cfg, 0, 0, out, 768) == 0 && fs.calls == 9);
  fs.failOn = fs.calls + 2;
  assert(fs._qspi_prog(&cfg, 0, 0, flash, 768) == LFS_ERR_IO && fs.calls == 11);
  assert(fs._qspi_read(&cfg, 0, 0, const_cast<uint8_t*>(flash), 256) == LFS_ERR_IO && fs.calls == 11);
}'''.replace('@METHODS@', methods)
        with tempfile.TemporaryDirectory(prefix='x1-direct-io-') as temp:
            cpp, exe = Path(temp) / 'trial.cpp', Path(temp) / 'trial'
            cpp.write_text(code, encoding='ascii')
            subprocess.run([compiler, '-std=c++11', '-Wall', '-Wextra', '-Werror', str(cpp), '-o', str(exe)], check=True)
            subprocess.run([str(exe)], check=True)

    def test_x1_only_formats_a_fully_read_erased_chip_after_mount_failure(self):
        compiler = shutil.which('c++') or shutil.which('g++')
        if not compiler: self.skipTest('Host C++ compiler required')
        source = fix.patched_x1_source(RAW)
        mount = source.split('  // Mount filesystem\n', 1)[1].split('\n}', 1)[0]
        self.assertNotIn('return true;  // Continue with defaults', source)
        harness = r'''
#include <cassert>
#include <cstdint>
#include <cstring>
struct { void println(const char*) {} } Serial;
static struct Chip { uint8_t jedec_id[3]; } chip{{0xc8,0x40,0x17}}, *_chip = &chip;
constexpr unsigned _total_size = 8u << 20;
static uint8_t disk[_total_size];
static unsigned reads, formats, failure = _total_size;
static bool mounted, identified = true;
static int _lfs_config;
namespace Adafruit_LittleFS { bool begin(int*) { return mounted; } }
bool detectChip() { return identified; }
bool format() { ++formats; mounted = true; return true; }
void yield() {}
bool qspiRead(unsigned address, void* out, unsigned length) {
  ++reads;
  if (address == failure) return false;
  memcpy(out, disk + address, length);
  return true;
}
bool mountDisk() {
@MOUNT@
}
int main() {
  mounted = true;
  assert(mountDisk() && !formats && !reads);
  mounted = false;
  memset(disk, 0xff, sizeof disk);
  disk[sizeof disk - 1] = 0;
  assert(!mountDisk() && !formats);
  disk[sizeof disk - 1] = 0xff;
  failure = _total_size - 1024;
  assert(!mountDisk() && !formats);
  failure = _total_size;
  identified = false;
  assert(!mountDisk() && !formats);
  identified = true;
  chip.jedec_id[2] = 0x16; reads = 0;
  assert(!mountDisk() && !formats && !reads);
  chip.jedec_id[2] = 0x17;
  assert(mountDisk() && formats == 1 && reads == _total_size / 1024);
}
'''
        with tempfile.TemporaryDirectory(prefix='x1-mount-') as temp:
            src = Path(temp) / 'mount.cpp'
            exe = Path(temp) / 'mount'
            src.write_text(harness.replace('@MOUNT@', mount), encoding='ascii')
            subprocess.run([compiler, '-std=c++17', '-O2', '-Wall', '-Werror',
                            str(src), '-o', str(exe)], check=True)
            subprocess.run([str(exe)], check=True, timeout=10)

    def test_exact_source_transform_idempotence_and_unknown_refusal(self):
        fixed = fix.patched_source(RAW)
        self.assertEqual(fix.digest(RAW), fix.SOURCE_SHA256)
        self.assertEqual(fix.digest(fixed), fix.PATCHED_SHA256)
        self.assertEqual(fix.patched_source(fixed), fixed)
        self.assertEqual(fix.patched_source(RAW.replace('\n', '\r\n')), fixed)
        self.assertEqual(fixed.replace(fix.PATCHED_BUFFERS, fix.ORIGINAL_BUFFERS), RAW)
        for changed in (RAW + '// future dependency\n', RAW.replace('read_buffer[256]', 'read_buffer[128]'),
                        RAW.replace('static uint8_t read_buffer', 'alignas(uint32_t) static uint8_t read_buffer')):
            with self.subTest(changed=changed[-30:]), self.assertRaises(RuntimeError):
                fix.patched_source(changed)

    def test_compiled_actual_configure_method_retains_pools_and_dma_admission(self):
        compiler = shutil.which('c++') or shutil.which('g++')
        if not compiler: self.skipTest('Host C++ compiler required')
        code = HARNESS.replace('#include <cstring>', '#include <cstring>\n#include <initializer_list>')
        code = code.replace('@METHOD@', configure_method(fix.patched_source(RAW)))
        with tempfile.TemporaryDirectory(prefix='qspi-dma-native-') as temp:
            cpp = Path(temp) / 'check.cpp'; binary = Path(temp) / 'check'
            cpp.write_text(code, encoding='ascii')
            result = subprocess.run([compiler, '-std=c++17', '-O2', '-Wall', '-Wextra', '-Werror',
                '-fsanitize=address,undefined', '-fno-pie', '-no-pie', str(cpp), '-o', str(binary)],
                capture_output=True, text=True, timeout=60)
            self.assertEqual(result.returncode, 0, result.stderr)
            result = subprocess.run([str(binary)], capture_output=True, text=True, timeout=10)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)

    def test_arm_declared_alignment_survives_odd_preceding_section(self):
        core = Path(os.environ.get('PLATFORMIO_CORE_DIR', Path.home() / '.platformio'))
        choices = [os.environ.get('MESHCORE_ARM_GXX', ''),
            str(core / 'packages/toolchain-gccarmnoneeabi/bin/arm-none-eabi-g++'),
            shutil.which('arm-none-eabi-g++') or '']
        compiler = next((p for p in choices if p and Path(p).is_file()), None)
        if not compiler: self.skipTest('ARM C++ compiler required for linked ABI check')
        # Keep the exact dependency declarations. The linker places a retained
        # one-byte object first; only declared alignment may insert padding.
        script = '''SECTIONS { .text 0x10000 : { *(.text*) }
 .bss 0x20000000 (NOLOAD) : { *(.bss.prefix) *(.bss.*read_buffer*)
 *(.bss.*prog_buffer*) *(.bss.*lookahead_buffer*) *(.bss*) } }'''
        for fixed in (False, True):
            with self.subTest(fixed=fixed), tempfile.TemporaryDirectory(prefix='qspi-dma-arm-') as temp:
                work = Path(temp); cpp = work / 'check.cpp'; elf = work / 'check.elf'
                declarations = fix.PATCHED_BUFFERS if fixed else fix.ORIGINAL_BUFFERS
                # Function-local static storage has the original lifetime and
                # symbol form, with no attributes added to the declarations.
                cpp.write_text('''#include <stdint.h>
extern "C" { __attribute__((used,section(".bss.prefix"))) unsigned char prefix[1]; }
extern "C" void* selected(unsigned index) {
''' + declarations + '''
 return index == 0 ? read_buffer : index == 1 ? prog_buffer : lookahead_buffer;
}
''', encoding='ascii')
                (work / 'layout.ld').write_text(script, encoding='ascii')
                result = subprocess.run([compiler, '-std=c++17', '-mcpu=cortex-m4', '-mthumb', '-Oz',
                    '-fdata-sections', '-ffunction-sections', '-nostdlib', '-Wl,--build-id=none',
                    '-Wl,-T,' + str(work / 'layout.ld'), str(cpp), '-o', str(elf)],
                    capture_output=True, text=True, timeout=30)
                self.assertEqual(result.returncode, 0, result.stderr)
                sys.path.insert(0, str(ROOT / 'scripts'))
                from firmware_elf import FirmwareElf
                image = FirmwareElf(elf)
                buffers = {name: symbol[0] for name, symbol in image.symbols.items()
                           if any(buffer in name for buffer in ('read_buffer', 'prog_buffer', 'lookahead_buffer'))}
                self.assertEqual(len(buffers), 3)
                expected = 0 if fixed else 1
                self.assertTrue(all(address % 4 == expected for address in buffers.values()), buffers)

    def test_middleware_uses_reviewed_private_copies_and_leaves_dependency_untouched(self):
        class Node:
            def __init__(self, path): self.path = path
            def srcnode(self): return self
            def get_abspath(self): return str(self.path)
        class Env:
            def __init__(self, build): self.build = build; self.middleware = []
            def get(self, key, default=None): return default
            def subst(self, value):
                self_test.assertEqual(value, '$BUILD_DIR'); return str(self.build)
            def File(self, path): return Path(path)
            def AddBuildMiddleware(self, callback, pattern): self.middleware.append((callback, pattern))
        self_test = self
        with tempfile.TemporaryDirectory(prefix='qspi-dma-build-') as temp:
            root = Path(temp); source = root / 'libdeps/CustomLFS/src'; source.mkdir(parents=True)
            for path in FIXTURE.iterdir(): shutil.copyfile(path, source / path.name)
            originals = {p.name: p.read_bytes() for p in source.iterdir()}
            env = Env(root / 'build'); fix.install(env)
            self.assertEqual(env.middleware, [(fix.replace_qspi_source, '*CustomLFS_QSPIFlash.cpp')])
            node = Node(source / 'CustomLFS_QSPIFlash.cpp')
            target = fix.replace_qspi_source(env, node)
            self.assertEqual(target, env.build / 'patched-nrf52-qspi/CustomLFS_QSPIFlash.cpp')
            self.assertEqual(target.read_text(), fix.patched_macronix_source(RAW))
            self.assertEqual({p.name: p.read_bytes() for p in source.iterdir()}, originals)
            before = {p.name: p.stat().st_mtime_ns for p in target.parent.iterdir()}
            self.assertEqual(fix.replace_qspi_source(env, node), target)
            self.assertEqual({p.name: p.stat().st_mtime_ns for p in target.parent.iterdir()}, before)
            unrelated = Node(source / 'Other.cpp')
            self.assertIs(fix.replace_qspi_source(env, unrelated), unrelated)
            for name in fix.HEADERS:
                self.assertEqual((target.parent / name).read_bytes(), originals[name])
                (source / name).write_text('changed header', encoding='ascii')
                with self.assertRaises(RuntimeError): fix.replace_qspi_source(env, node)
                (source / name).write_bytes(originals[name])
            (source / 'CustomLFS.h').unlink()
            with self.assertRaises(RuntimeError): fix.replace_qspi_source(env, node)

    def test_resolved_qspi_recipes_retain_one_hook(self):
        from platformio.project.config import ProjectConfig
        config = ProjectConfig(str(ROOT / 'platformio.ini'), parse_extra=False)
        for path in sorted((ROOT / 'variants').glob('*/platformio.ini')):
            config.read(str(path), parse_extra=False)
        hook = 'pre:scripts/nrf52_qspi_dma_fix.py'
        selected = []
        for section in config.sections():
            if not section.startswith('env:'): continue
            dependencies = config.get(section, 'lib_deps', [])
            if not any('oltaco/CustomLFS' in item for item in dependencies): continue
            with self.subTest(target=section):
                self.assertEqual(config.get(section, 'extra_scripts', []).count(hook), 1)
            selected.append(section)
        self.assertGreater(len(selected), 100)
        for target in ('Xiao_nrf52_companion_radio_ble', 'Xiao_nrf52_companion_radio_usb',
                       'Xiao_nrf52_repeater', 'Mesh_pocket_companion_radio_usb'):
            self.assertIn('env:' + target, selected)

    def test_nrf52_base_and_ci_load_fix_once(self):
        config = (ROOT / 'platformio.ini').read_text(encoding='ascii')
        hook = 'pre:scripts/nrf52_qspi_dma_fix.py'
        nrf = config.split('[nrf52_base]', 1)[1].split('\n[', 1)[0]
        self.assertEqual(config.count(hook), 1)
        self.assertEqual(nrf.count(hook), 1)
        workflow = (ROOT / '.github/workflows/run-unit-tests.yml').read_text(encoding='ascii')
        # The required storage matrix now delegates its invocations to the
        # shard runner. Verify the real runner with fake Python, keeping this
        # guard tied to an actual once-only call rather than YAML text layout.
        self.assertIn('run: bash tools/ci/run_companion_routing_tests.sh "${{ matrix.suite }}"', workflow)
        self.assertIn('suite: [transport, preferences, storage]', workflow)
        import test_companion_routing_ci_split as routing_ci
        result, calls = routing_ci.CompanionRoutingCiSplitTest().run_shard(['storage'])
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(calls.count(
            ['-B', 'test/test_nrf52_qspi_dma_fix.py', '-v']), 1)
        self.assertIn('bash build.sh build-firmware Xiao_nrf52_companion_radio_full', workflow)


if __name__ == '__main__': unittest.main()
