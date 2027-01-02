#!/usr/bin/env python3
"""Guard headless STM32 Companion size recipes and deployed storage contracts.

The stm32-companion-smoke job also links the actual image. These checks prevent
fixing its size limit by silently shrinking storage or Companion capacities.
"""

import configparser
from pathlib import Path
import re
import runpy
import shlex
import signal
import shutil
import subprocess
import tempfile
import textwrap
import unittest

from cpp_source import body
from test_serial_wifi_sessions import SANITIZER_FLAGS

ROOT = Path(__file__).resolve().parents[1]
PACKED_CLI_HOOK = 'pre:scripts/stm32_companion_packed_cli.py'


class CompactAssertionTest(unittest.TestCase):
    def test_assertion_writes_the_complete_newlib_diagnostic_and_aborts(self):
        fixture = r"""
#include <sys/resource.h>
extern "C" void __assert_func(const char*, int, const char*, const char*);
int main(int argc, char** argv) {
  struct rlimit no_core = {0, 0};
  setrlimit(RLIMIT_CORE, &no_core);
  __assert_func(argv[1], 12345, argc > 2 ? argv[2] : nullptr, "ptr != 0");
}
"""
        with tempfile.TemporaryDirectory() as directory:
            binary = Path(directory) / "assertion"
            for platform in ("STM32", "NRF52"):
                subprocess.run(["c++", "-std=c++11", f"-D{platform}_PLATFORM=1",
                                f"-DMESH_{platform}_COMPACT_ASSERT=1",
                                str(ROOT / "src/helpers/CompactAssert.cpp"), "-x", "c++",
                                "-", "-o", str(binary)], input=fixture, text=True, check=True)
                filename = "device/" + "long-path/" * 100 + "source.c"
                for args in ([], ["allocate"]):
                    with self.subTest(platform=platform, function=args):
                        run = subprocess.run([str(binary), filename, *args], capture_output=True, text=True)
                        suffix = ", function: allocate" if args else ""
                        self.assertEqual(run.stderr, f'assertion "ptr != 0" failed: file "{filename}", line 12345{suffix}\n')
                        self.assertEqual(run.returncode, -signal.SIGABRT)


class CompactRxDelayTest(unittest.TestCase):
    def test_compact_log_and_receive_delays_match_libm(self):
        fixture = r"""
#include <cmath>
#include <limits>
#include <stdint.h>
#include "helpers/stm32/CompanionRxDelay.h"

int main() {
  using mesh::stm32::rxDelayLog;
  using mesh::stm32::rxDelayExp;
  for (int i = -104000; i <= 89000; ++i) {
    const float x = i / 1000.f;
    const float reference = std::exp(x);
    const float actual = rxDelayExp(x);
    if (actual == reference) continue;
    const float scale = std::fmax(reference, std::numeric_limits<float>::min());
    if (!std::isfinite(actual) || !std::isfinite(reference)
        || std::abs(actual - reference) > 1e-6f * scale) return 3;
  }
  for (int power = -149; power <= 4; ++power) {
    const float base = std::ldexp(1.0f, power);
    if (std::abs(rxDelayLog(base) - std::log(base)) > 0.00001f) return 1;
  }
  for (int n = 1; n <= 20000; ++n) {
    const float base = n / 1000.0f;
    for (int percent = 0; percent <= 100; ++percent) {
      const float exponent = 0.85f - percent / 100.0f;
      const float reference = std::pow(base, exponent);
      const float compact = rxDelayExp(rxDelayLog(base) * exponent);
      const int reference_delay = (reference - 1.0f) * 32000;
      const int compact_delay = (compact - 1.0f) * 32000;
      if (std::abs(reference_delay - compact_delay) > 1) return 2;
    }
  }
  return 0;
}
"""
        with tempfile.TemporaryDirectory() as directory:
            binary = Path(directory) / "rx-delay"
            for fhss, compact in ((0, 0), (1, 0), (0, 1)):
                subprocess.run(["c++", "-std=c++17", "-O2", f"-DMESH_FHSS_ONLY={fhss}",
                                f"-DMESH_COMPACT_RX_EXP={compact}", "-I", str(ROOT / "src"),
                                "-x", "c++", "-", "-o", str(binary)],
                               input=fixture, text=True, check=True)
                subprocess.run([str(binary)], check=True)


class CompactSTM32WLCompanionAgcTest(unittest.TestCase):
    def test_rak_size_flag_is_scoped_to_compile_and_lto_link(self):
        config = configparser.ConfigParser(interpolation=None, inline_comment_prefixes=(';',))
        config.read(ROOT / 'variants/rak3x72/platformio.ini')
        selected = config['env:RAK_3x72_companion_radio_usb']
        flag = '-fno-tree-loop-im'
        hook = 'post:scripts/stm32_rak_companion_size.py'
        self.assertIn(flag, shlex.split(selected['build_flags']))
        self.assertEqual(selected['extra_scripts'].split(), ['${stm32_base.extra_scripts}', PACKED_CLI_HOOK, hook])
        for section in config.sections():
            if section != selected.name:
                self.assertNotIn(flag, config[section].get('build_flags', ''))
                self.assertNotIn(hook, config[section].get('extra_scripts', ''))
        class Environment(dict):
            def Append(self, **values):
                for key, items in values.items():
                    self.setdefault(key, []).extend(items)
        for target in ('RAK_3x72_companion_radio_usb', 'RAK_3x72_repeater', 'Tiny_Relay_companion_radio_usb'):
            env = Environment(PIOENV=target, LINKFLAGS=['existing'])
            runpy.run_path(str(ROOT / 'scripts/stm32_rak_companion_size.py'), init_globals={
                'env': env, 'Import': lambda name: self.assertEqual(name, 'env')})
            self.assertEqual(env['LINKFLAGS'], ['existing'] + ([flag, '-fno-tree-pre', '-fno-tree-slsr', '-fno-code-hoisting'] if target == 'RAK_3x72_companion_radio_usb' else []))

    def test_mini_loop_size_policy_is_scoped_to_compile_and_link(self):
        config = configparser.ConfigParser(interpolation=None, inline_comment_prefixes=(';',))
        config.read(ROOT / 'variants/wio-e5-mini/platformio.ini')
        target = 'env:wio-e5-mini_companion_radio_usb'
        flag = '-fno-tree-loop-im'
        hook = 'post:scripts/stm32_mini_companion_size.py'
        self.assertIn(flag, shlex.split(config[target]['build_flags']))
        self.assertIn('MESH_CLI_SHARE_REPLY_COPIES=1', shlex.split(config[target]['build_flags']))
        self.assertIn('-fguess-branch-probability', shlex.split(config[target]['build_flags']))
        self.assertNotIn('-fno-guess-branch-probability', shlex.split(config[target]['build_flags']))
        for policy in ('-fno-tree-pre','-fno-tree-slsr','-fno-code-hoisting'):
            self.assertIn(policy, shlex.split(config[target]['build_flags']))
            self.assertIn(policy, shlex.split(config['env:wio-e5-mini_repeater']['build_flags']))
        self.assertEqual(config[target]['extra_scripts'].split(), ['${stm32_base.extra_scripts}', PACKED_CLI_HOOK, hook])
        for section in config.sections():
            if section not in (target, 'env:wio-e5-mini_repeater'):
                self.assertNotIn(flag, config[section].get('build_flags', ''))
            if section != target:
                self.assertNotIn(hook, config[section].get('extra_scripts', ''))
        class Environment(dict):
            def Append(self, **values):
                for key, items in values.items():
                    self.setdefault(key, []).extend(items)
        for name in ('wio-e5-mini_companion_radio_usb', 'wio-e5-mini_repeater', 'Tiny_Relay_companion_radio_usb'):
            env = Environment(PIOENV=name, LINKFLAGS=['existing'])
            runpy.run_path(str(ROOT / 'scripts/stm32_mini_companion_size.py'), init_globals={
                'env': env, 'Import': lambda key: self.assertEqual(key, 'env')})
            self.assertEqual(env['LINKFLAGS'], ['existing'] + ([flag, '-fno-tree-pre', '-fno-tree-slsr', '-fno-code-hoisting', '-fguess-branch-probability'] if name == 'wio-e5-mini_companion_radio_usb' else []))

    def test_every_compact_companion_policy_is_exactly_scoped_and_complete(self):
        profiles=(
            ('wio-e5-mini','wio-e5-mini_companion_radio_usb','stm32_mini_companion_size.py'),
            ('wio-e5-dev','wio-e5_companion_radio_usb','stm32_wio_companion_size.py'),
            ('rak3x72','RAK_3x72_companion_radio_usb','stm32_rak_companion_size.py'),
            ('tiny_relay','Tiny_Relay_companion_radio_usb','stm32_tiny_size.py'),
        )
        policy=['-fno-tree-loop-im','-fno-tree-pre','-fno-tree-slsr','-fno-code-hoisting']
        class Environment(dict):
            def Append(self,**values):
                for key,items in values.items(): self.setdefault(key,[]).extend(items)
        for variant,target,script in profiles:
            target_policy=policy+(['-fguess-branch-probability']
                                  if variant=='wio-e5-mini' else [])
            config=configparser.ConfigParser(interpolation=None,inline_comment_prefixes=(';',))
            config.read(ROOT/'variants'/variant/'platformio.ini')
            selected=config['env:'+target]
            flags=shlex.split(selected['build_flags'])
            for choice in target_policy: self.assertEqual(flags.count(choice),1)
            self.assertEqual(flags.count('MESH_CLI_SHARE_REPLY_COPIES=1'),1)
            self.assertEqual(selected['extra_scripts'].split(),[
                '${stm32_base.extra_scripts}',PACKED_CLI_HOOK,'post:scripts/'+script])
            for section in config.sections():
                if section==selected.name: continue
                other_flags=shlex.split(config[section].get('build_flags',''))
                # The exact Mini Repeater independently opts into the
                # hash-qualified, byte-identical prefix/copy sharing hook.
                mini_repeater=(variant=='wio-e5-mini' and section=='env:wio-e5-mini_repeater')
                self.assertEqual(other_flags.count('MESH_CLI_SHARE_REPLY_COPIES=1'),
                                 int(mini_repeater),section)
                if mini_repeater:
                    self.assertIn('MESH_CLI_SHARE_ERROR_PREFIXES=1',other_flags)
                    self.assertIn('pre:scripts/stm32_mini_cli_replies.py',
                                  config[section]['extra_scripts'].split())
                self.assertNotIn(PACKED_CLI_HOOK, config[section].get('extra_scripts','').split())
                if variant!='wio-e5-mini':
                    for choice in policy: self.assertNotIn(choice,other_flags)
                self.assertNotIn('post:scripts/'+script,config[section].get('extra_scripts','').split())
            # Execute each real target hook for all four Companions, every
            # other role in its board file, and a misleading near-match name.
            candidates={name for _,name,_ in profiles}
            candidates.update(name[4:] for name in config.sections() if name.startswith('env:'))
            candidates.add(target+'_custom')
            for candidate in candidates:
                with self.subTest(script=script,target=candidate):
                    env=Environment(PIOENV=candidate,LINKFLAGS=['existing'])
                    runpy.run_path(str(ROOT/'scripts'/script),init_globals={
                        'env':env,'Import':lambda name:self.assertEqual(name,'env')})
                    self.assertEqual(env['LINKFLAGS'],['existing']+(target_policy if candidate==target else []))

    def test_common_stm32_lto_preserves_dead_sections_for_every_role(self):
        class Environment(dict):
            def Append(self,**values):
                for key,items in values.items(): self.setdefault(key,[]).extend(items)
            def VerboseAction(self,command,label): return (command,label)
            def AddPostAction(self,target,action): self.setdefault('actions',[]).append((target,action))
        for target in ('wio-e5-mini_companion_radio_usb','wio-e5-mini_repeater',
                       'wio-e5-mini_sensor','RAK_3x72_companion_radio_usb',
                       'wio-e5_companion_radio_usb','Tiny_Relay_companion_radio_usb'):
            env=Environment(PIOENV=target,LINKFLAGS=['existing'])
            runpy.run_path(str(ROOT/'arch/stm32/build_hex.py'),init_globals={
                'env':env,'Import':lambda key:self.assertEqual(key,'env')})
            self.assertEqual(env['LINKFLAGS'].count('-ffunction-sections'),1)
            self.assertEqual(env['LINKFLAGS'].count('-fdata-sections'),1)
            self.assertEqual(len(env['actions']),1)
            # Applying the optional Mini hook must retain one common copy.
            runpy.run_path(str(ROOT/'scripts/stm32_mini_companion_size.py'),init_globals={
                'env':env,'Import':lambda key:self.assertEqual(key,'env')})
            self.assertEqual(env['LINKFLAGS'].count('-ffunction-sections'),1)
            self.assertEqual(env['LINKFLAGS'].count('-fdata-sections'),1)

    def test_final_lto_sections_collect_orphaned_bodies_without_behavior_change(self):
        compiler=shutil.which('g++')
        nm=shutil.which('nm')
        if not compiler or not nm:
            self.skipTest('GCC and nm required for final LTO code-generation proof')
        source=r'''#include <cassert>
__attribute__((used,noinline)) int deadLtoProbe() { return 987; }
__attribute__((noinline)) int liveLtoProbe(int x) { return x+7; }
int main(int argc,char**) { assert(liveLtoProbe(argc)==argc+7); }
'''
        with tempfile.TemporaryDirectory(prefix='mini-lto-sections-') as tmp:
            work=Path(tmp);cpp=work/'main.cpp';obj=work/'main.o';cpp.write_text(source)
            built=subprocess.run([compiler,'-Os','-flto','-ffunction-sections','-fdata-sections',
                '-c',str(cpp),'-o',str(obj)],capture_output=True,text=True,timeout=30)
            self.assertEqual(built.returncode,0,built.stdout+built.stderr)
            retained=[]
            for sections in (False,True):
                binary=work/('sections' if sections else 'merged')
                flags=['-ffunction-sections','-fdata-sections'] if sections else []
                linked=subprocess.run([compiler,'-Os','-flto','-flto-partition=one',
                    '-Wl,--gc-sections',*flags,str(obj),'-o',str(binary)],capture_output=True,text=True,timeout=30)
                self.assertEqual(linked.returncode,0,linked.stdout+linked.stderr)
                run=subprocess.run([str(binary)],capture_output=True,text=True,timeout=10)
                self.assertEqual(run.returncode,0,run.stdout+run.stderr)
                symbols=subprocess.run([nm,'-C',str(binary)],capture_output=True,text=True,check=True).stdout
                retained.append('deadLtoProbe' in symbols)
            self.assertEqual(retained,[True,False])

    def test_only_qualified_stm32wl_companions_use_compact_unsupported_route(self):
        for variant, target, base in (
            ('rak3x72', 'RAK_3x72_companion_radio_usb', 'rak3x72'),
            ('wio-e5-mini', 'wio-e5-mini_companion_radio_usb', 'lora_e5_mini'),
            ('wio-e5-dev', 'wio-e5_companion_radio_usb', 'lora_e5'),
            ('tiny_relay', 'Tiny_Relay_companion_radio_usb', 'Tiny_Relay'),
        ):
            config = configparser.ConfigParser(interpolation=None, inline_comment_prefixes=(';',))
            config.read(ROOT / 'variants' / variant / 'platformio.ini')
            self.assertRegex(config[base]['build_flags'], r'-D\s+WRAPPER_CLASS=CustomSTM32WLxWrapper\b')
            for section in config.sections():
                flags = config[section].get('build_flags', '')
                if section == 'env:' + target:
                    self.assertRegex(flags, r'-D\s+STM32WL_COMPANION_COMPACT_UNSUPPORTED_AGC=1\b')
                    self.assertRegex(flags, r'-D\s+RADIOLIB_EXCLUDE_DIRECT_RECEIVE=1\b')
                    self.assertEqual(config[section]['lib_ignore'], 'Wire')
                else:
                    if section != 'env:wio-e5-mini_repeater':
                        self.assertNotIn('RADIOLIB_EXCLUDE_DIRECT_RECEIVE', flags)
                        self.assertNotIn('Wire', config[section].get('lib_ignore', '').split())
                    self.assertNotIn('STM32WL_COMPANION_COMPACT_UNSUPPORTED_AGC', flags)
            for section in (base, 'env:' + target):
                self.assertNotRegex(config[section].get('build_flags', ''), r'-D\s+MESH_WARM_RX_REFRESH(?:=1)?(?:\s|$)')

    def test_original_and_compact_unsupported_replies_match(self):
        compiler = shutil.which('g++') or shutil.which('clang++')
        if not compiler:
            self.skipTest('host C++ compiler required')
        radio = r'''#pragma once
#include <cstddef>
#include <cstdint>
namespace mesh { struct Radio {
  bool supportsWarmRxRefresh() const { return false; }
  bool supportsOldAGC() const { return false; }
  bool setOldAGCInterval(uint32_t) { return false; }
  uint32_t getOldAGCInterval() const { return 0; }
  bool formatWarmRxRefresh(uint8_t, uint32_t, char*, size_t) const { return false; }
}; }
'''
        harness = r'''
#include <cassert>
#include <cstdio>
#include <initializer_list>
#include <helpers/AGCMaintenanceCLI.h>
int main() {
  mesh::Radio radio;
  const char* cmds[]={"get agc.old", "set agc.old ", "set agc.old 0", "set agc.old bad",
    "get agc.status", "get agc.timing", "get agc.recovery", "get agc.pulse", "get agc.sleep", "get agc.checks", "get agc.scan",
    "get agc.old.status", "get agc.old.timing", "get agc.old.errors", "get agc.reset.status",
    "get agc.reset.timing", "get agc.reset.errors", "get agc", "set agc 32", "set agc.old",
    "set agc.oldx 1", "get agc.old ", "get agc.status x", "get agc.statusx", "get agc.test.ms"};
  for (auto* node : {&radio, static_cast<mesh::Radio*>(nullptr)}) for (size_t cap : {size_t(0),size_t(1),size_t(8),size_t(160)})
    for (const auto* cmd : cmds) {
      char reply[160]="unchanged";
      bool handled=mesh::handleAGCMaintenanceCommand(node,cmd,28,reply,cap);
      printf("%d:%s\n",handled,reply);
    }
  char reply[160]={};
  assert(!mesh::handleAGCMaintenanceCommand(&radio,nullptr,0,reply,sizeof(reply)));
  assert(!mesh::handleAGCMaintenanceCommand(&radio,"get agc.old",0,nullptr,sizeof(reply)));
}
'''
        with tempfile.TemporaryDirectory(prefix='stm32wl-companion-agc-') as directory:
            path = Path(directory)
            (path / 'Dispatcher.h').write_text(radio)
            (path / 'main.cpp').write_text(harness)
            outputs = []
            for compact in (0, 1):
                executable = path / ('test' + str(compact))
                result = subprocess.run([compiler, '-std=c++17', '-DSTM32WL_COMPANION_COMPACT_UNSUPPORTED_AGC='+str(compact),
                                         '-I', str(path), '-I', str(ROOT / 'src'), str(path / 'main.cpp'), '-o', str(executable)],
                                        capture_output=True, text=True)
                self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
                result = subprocess.run([str(executable)], capture_output=True, text=True)
                self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
                outputs.append(result.stdout)
            self.assertEqual(outputs[0], outputs[1])


class STM32CompanionProfileTest(unittest.TestCase):
    variant = "rak3x72"
    target = "RAK_3x72_companion_radio_usb"
    base = "rak3x72"
    extra_timer_targets = ()

    def setUp(self):
        self.config = configparser.ConfigParser(
            interpolation=None, inline_comment_prefixes=(";",))
        self.config.read(ROOT / "variants" / self.variant / "platformio.ini")
        self.companion = self.config["env:" + self.target]

    def test_unused_timer_wrappers_are_removed_only_from_approved_headless_roles(self):
        for flag in ("RADIOLIB_TONE_UNSUPPORTED", "HAL_TIM_MODULE_ONLY"):
            self.assertRegex(self.companion["build_flags"], r"-D\s+" + flag + r"\b")
            for section in self.config.sections():
                if section != self.companion.name:
                    flags = self.config[section].get("build_flags", "")
                    if section in self.extra_timer_targets:
                        self.assertRegex(flags, r"-D\s+" + flag + r"\b")
                    else:
                        self.assertNotIn(flag, flags)

    def test_flash_and_filesystem_boundaries_do_not_move(self):
        self.assertNotIn("board_upload.maximum_size", self.companion)
        self.assertEqual(self.config[self.base].getint("board_upload.maximum_size"),
                         229376)
        self.assertNotIn("LFS_FLASH_TOTAL_SIZE", self.companion["build_flags"])
        self.assertNotIn("LFS_FLASH_TOTAL_SIZE", self.config[self.base]["build_flags"])
        header = (ROOT / "src/helpers/stm32/InternalFileSystem.h").read_text()
        self.assertRegex(header, r"#define\s+LFS_FLASH_TOTAL_SIZE\s+\(16\s*\*\s*2048\)")
        self.assertEqual(229376 + 16 * 2048, 256 * 1024)

    def test_companion_capacities_and_interfaces_are_retained(self):
        flags = self.companion["build_flags"]
        for definition in ("MAX_CONTACTS=100", "MAX_GROUP_CHANNELS=8",
                           "ENABLE_USB_INTERFACE"):
            self.assertRegex(flags, r"-D\s+" + re.escape(definition) + r"\b")
        self.assertEqual(set(re.findall(r"COMPANION_FEATURE_(\w+)=0\b", flags)),
                         {"CHANNEL_TEXT_DEDUP", "TELEMETRY_DECODER"})
        self.assertNotRegex(self.config[self.base]["build_flags"], r"COMPANION_FEATURE_\w+=0")
        disabled = set(re.findall(r"-D\s*(MESH_ENABLE_\w+)=0\b", flags))
        self.assertEqual(disabled, {"MESH_ENABLE_BROWSER_RADIO_DEFAULTS",
                                    "MESH_ENABLE_ZERO_HOP_CLI_RETRY"})
        self.assertNotRegex(self.config[self.base]["build_flags"], r"MESH_ENABLE_\w+=0")
        self.assertIn("+<../examples/companion_radio/*.cpp>",
                      self.companion["build_src_filter"])
        self.assertIn("-Oz", self.companion["build_flags"])
        self.assertEqual(self.companion["build_unflags"].split(), ["-Os", "-fno-use-cxa-atexit"])

    def test_size_profile_uses_equivalent_fixed_loop_field_products(self):
        for definition in ("SHA512", "SCALAR", "FIELD"):
            self.assertRegex(self.companion["build_flags"],
                             r"-D\s+ED25519_COMPACT_" + definition + r"=1\b")


class TinyRelaySTM32CompanionProfileTest(STM32CompanionProfileTest):
    variant = "tiny_relay"
    target = "Tiny_Relay_companion_radio_usb"
    base = "Tiny_Relay"

    def test_relay_gpio_and_adc_monitor_are_retained(self):
        header = (ROOT / "variants" / self.variant / "target.h").read_text()
        self.assertIn("digitalWrite(PA0, values & 1)", header)
        self.assertIn("digitalWrite(PA1, (values & 2) >> 1)", header)
        self.assertIn("analogRead(PIN_VBAT_READ)", header)

    def test_compact_loop_flag_reaches_compile_and_link_only_for_tiny_companion(self):
        flag = "-fno-tree-loop-im"
        hook = "post:scripts/stm32_tiny_size.py"
        self.assertIn(flag, shlex.split(self.companion["build_flags"]))
        self.assertEqual(self.companion["extra_scripts"].split(), [
            "${stm32_base.extra_scripts}", PACKED_CLI_HOOK, hook])
        for section in self.config.sections():
            if section != self.companion.name:
                self.assertNotIn(flag, self.config[section].get("build_flags", ""))
                self.assertNotIn(hook, self.config[section].get("extra_scripts", ""))
        common = configparser.ConfigParser(interpolation=None)
        common.read(ROOT / "platformio.ini")
        for inherited in ("post:arch/stm32/build_hex.py",
                          "post:scripts/check_firmware_ram.py"):
            self.assertIn(inherited, common["stm32_base"]["extra_scripts"].split())

        class Environment(dict):
            def Append(self, **values):
                for key, items in values.items():
                    self.setdefault(key, []).extend(items)

        for target in (self.target, "Tiny_Relay_repeater", "Tiny_Relay_sensor",
                       "Tiny_Relay_kiss_modem", "RAK_3x72_companion_radio_usb",
                       "wio-e5-mini_companion_radio_usb", "wio-e5_companion_radio_usb"):
            with self.subTest(target=target):
                environment = Environment(PIOENV=target, LINKFLAGS=["existing"])
                runpy.run_path(str(ROOT / "scripts/stm32_tiny_size.py"), init_globals={
                    "env": environment, "Import": lambda name: self.assertEqual(name, "env")})
                self.assertEqual(dict(environment), {
                    "PIOENV": target,
                    "LINKFLAGS": ["existing", *([flag, "-fno-tree-pre", "-fno-tree-slsr", "-fno-code-hoisting"] if target == self.target else [])]})


class WioDevSTM32CompanionProfileTest(STM32CompanionProfileTest):
    variant = "wio-e5-dev"
    target = "wio-e5_companion_radio_usb"
    base = "lora_e5"

    def test_uart_pins_and_adc_monitor_are_retained(self):
        flags = self.config[self.base]["build_flags"]
        self.assertRegex(flags, r"-D\s+PIN_SERIAL_RX=PB7\b")
        self.assertRegex(flags, r"-D\s+PIN_SERIAL_TX=PB6\b")
        header = (ROOT / "variants" / self.variant / "target.h").read_text()
        self.assertIn("analogRead(PIN_A3)", header)


class WioSTM32CompanionProfileTest(STM32CompanionProfileTest):
    variant = "wio-e5-mini"
    target = "wio-e5-mini_companion_radio_usb"
    base = "lora_e5_mini"
    extra_timer_targets = ("env:wio-e5-mini_repeater",)

    def test_headless_button_controls_are_retained(self):
        self.assertRegex(self.companion["build_flags"],
                         r"-D\s+WIO_E5_MINI_HEADLESS_COMPANION_UI=1\b")
        self.assertRegex(self.config[self.base]["build_flags"],
                         r"-D\s+PIN_USER_BTN=USER_BTN\b")


class STM32CompanionCICoverageTest(unittest.TestCase):
    def test_every_small_companion_is_linked_serially_at_release_version_length(self):
        workflow = (ROOT / ".github/workflows/run-unit-tests.yml").read_text()
        job = re.search(r"^  stm32-companion-smoke:\n(.*?)(?=^  [\w-]+:|\Z)",
                        workflow, re.MULTILINE | re.DOTALL)
        self.assertIsNotNone(job)
        script = job[1].replace("\\\n", "")
        loop = re.search(r"for target in (.*?); do", script, re.DOTALL)
        self.assertIsNotNone(loop)
        self.assertEqual(set(shlex.split(loop[1])), {
            "RAK_3x72_companion_radio_usb", "wio-e5-mini_companion_radio_usb",
            "wio-e5_companion_radio_usb", "Tiny_Relay_companion_radio_usb"})
        self.assertIn("set -euo pipefail", script)
        self.assertIn('bash build.sh build-firmware "$target"', script)
        self.assertIn("--firmware-version v1.18.0.1-halo-keymind-cascade-dev", script)
        self.assertNotIn(" &", script)
        command = textwrap.dedent(job[1].rsplit("        run: |\n", 1)[1])
        subprocess.run(["bash", "-n"], input=command, text=True, check=True)


class RAK3x72BatteryScaleTest(unittest.TestCase):
    variant = "rak3x72"

    def test_all_eight_sample_adc_sums_keep_exact_previous_voltage_and_sampling(self):
        header = (ROOT / "variants" / self.variant / "target.h").read_text()
        scale = re.search(r"^#define\s+ADC_MULTIPLIER\s+(.+)$", header, re.MULTILINE)[1]
        sample = body(header, "uint16_t getBattMilliVolts() override").replace(" override", "")
        supports_calibration = body(
            header, "bool supportsBatteryCalibration() const override"
        ).replace(" override", "")
        source = r'''
#include <cassert>
#include <cstdint>
#include <limits>
#include <helpers/BatteryCalibration.h>
#define PIN_VBAT_READ 7
#define ADC_MULTIPLIER @SCALE@
static unsigned reads, resolutions, calibrations;
static uint32_t remaining;
static uint16_t calibration_input;
static float calibration_multiplier;
void analogReadResolution(int bits) { assert(bits == 12 && reads == 0); ++resolutions; }
int analogRead(int pin) {
  assert(pin == PIN_VBAT_READ && resolutions == 1 && reads < 8);
  ++reads;
  const uint32_t value = remaining > 4095 ? 4095 : remaining;
  remaining -= value;
  return value;
}
class Board {
  uint16_t calibrateBatteryMillivolts(uint16_t raw) const {
    ++calibrations;
    calibration_input = raw;
    return mesh::power::scaleBatteryMillivolts(raw, calibration_multiplier);
  }
public: @SUPPORTS_CALIBRATION@ @BODY@
};
static_assert(ADC_MULTIPLIER == 8650, "revisit the fixed-point scale if calibration changes");
static_assert((5 * 1.73 * 1000) == 8650.0, "original double scale must remain exact");
static_assert(uint64_t(8) * 4095 * 8650 <= std::numeric_limits<uint32_t>::max(),
              "battery accumulation product must not overflow");
int main() {
  Board board;
  assert(board.supportsBatteryCalibration());
  const float multipliers[] = {0.0f, 0.5f, 0.9875f, 1.0f, 1.5f};
  for (float multiplier : multipliers) {
    calibration_multiplier = multiplier;
    for (uint32_t sum = 0; sum <= 8 * 4095; ++sum) {
      reads = resolutions = calibrations = 0;
      remaining = sum;
      // Preserve the original double expression independently of today's macro.
      const uint16_t previous = ((double)sum) * (5 * 1.73 * 1000) / 8 / 4096;
      const uint16_t expected = mesh::power::scaleBatteryMillivolts(previous, multiplier);
      assert(board.getBattMilliVolts() == expected);
      assert(calibrations == 1 && calibration_input == previous);
      assert(reads == 8 && resolutions == 1 && remaining == 0);
    }
  }
}
'''.replace("@SCALE@", scale).replace("@BODY@", sample).replace(
            "@SUPPORTS_CALIBRATION@", supports_calibration)
        with tempfile.TemporaryDirectory(prefix=f"mesh-{self.variant}-battery-") as directory:
            root = Path(directory)
            cpp = root / "battery.cpp"
            cpp.write_text(source)
            binary = root / "battery"
            subprocess.run(["g++", "-std=c++17", "-Wall", "-Wextra", "-Werror",
                            *SANITIZER_FLAGS, "-I", str(ROOT / "src"),
                            str(cpp), "-o", str(binary)], check=True)
            subprocess.run([str(binary)], check=True)


class TinyRelayBatteryScaleTest(RAK3x72BatteryScaleTest):
    variant = "tiny_relay"


if __name__ == "__main__":
    unittest.main()
