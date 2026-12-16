"""Check the published inventory and run the Nordic battery-wait code with a virtual clock."""
import os
from pathlib import Path
import re
import subprocess
import tempfile
import unittest

from cpp_source import body

ROOT = Path(__file__).resolve().parents[1]


class BatteryMonitoringTests(unittest.TestCase):
    def test_board_limits_and_companion_role_detection(self):
        import sys
        from unittest.mock import patch
        from test_upstream_power_policy_merge import Recipes
        with patch.object(sys, "path", [str(ROOT / "scripts"), *sys.path]):
            from client_acl_role import companion_role_policy
        recipes = Recipes()
        limits = {
            3000: {"heltec_t096", "heltec_t114", "heltec_rc52", "heltec_rc32",
                   "heltec_wireless_paper", "heltec_e213", "heltec_e290",
                   "heltec_t190", "meshtracker_x1", "heltec_wsl3", "heltec_v3"},
            3100: {"heltec_v4", "lilygo_techo_card", "lilygo_techo_lite"},
            3300: {"heltec_v2", "heltec_v4_r8",
                   "heltec_tracker", "heltec_tracker_v2"},
        }
        card_companions = {"t1000-e", "rak_wismesh_tag", "thinknode_m3", "mesh_pocket"}
        card_builds = set()
        expected = {board: mv for mv, boards in limits.items() for board in boards}
        covered = set()
        seen = 0
        for section in recipes.config.sections():
            if not section.startswith("env:"):
                continue
            sources = recipes.value(section, "build_src_filter")
            flags = recipes.value(section, "build_flags")
            if not ("ESP32_PLATFORM" in flags or "NRF52_PLATFORM" in flags):
                continue
            if section.startswith("env:heltec_v4_partition_migrator"):
                continue  # Standalone USB migration utility, no battery service.
            boards = re.findall(r"-I\s*variants/([\w-]+)(?=\s|$)", flags)
            if section.startswith("env:Heltec_WSL3_"):
                boards = ["heltec_wsl3"]
            wanted = {expected[b] for b in boards if b in expected}
            if "examples/companion_radio" in sources:
                for board in card_companions.intersection(boards):
                    wanted.add(3100)
                    card_builds.add((board, section.rsplit("_", 1)[-1]))
            if set(boards).intersection({"lilygo_techo_card", "lilygo_techo_lite", "meshtracker_x1"}):
                # An independent screen cutoff can shut down before ADC confirmation.
                self.assertNotIn("AUTO_SHUTDOWN_MILLIVOLTS", flags, section)
            actual = [int(v) for v in re.findall(r"MESH_BATTERY_MIN_MV=(\d+)", flags)]
            self.assertEqual(actual, sorted(wanted), section)
            covered.update(b for b in boards if b in expected)
            if "examples/companion_radio" not in sources:
                continue
            seen += 1
            explicit = "MESH_ROLE_COMPANION=1" in flags or "COMPANION_RADIO_FULL" in flags
            detected = "client_acl_role.py" in recipes.value(section, "extra_scripts") and companion_role_policy(sources)
            self.assertTrue(explicit or detected, section)
        self.assertGreater(seen, 0)
        self.assertEqual(covered, set(expected))
        self.assertEqual(card_builds, {(b, transport) for b in card_companions
                                       for transport in ("ble", "usb")})

    def test_nordic_adc_loop(self):
        production = (ROOT / "src/helpers/NRF52Board.cpp").read_text()
        loop = body(production, "void NRF52Board::loop()")
        with tempfile.TemporaryDirectory() as folder:
            source, binary = Path(folder) / "test.cpp", Path(folder) / "check"
            source.write_text(ADC_LOOP.replace("@LOOP@", loop))
            for limit, restart in ((None, 3350), (3000, 3350), (3100, 3350),
                                   (3300, 3350), (3700, 3750)):
                for companion in (0, 1):
                    with self.subTest(limit=limit, companion=companion):
                        flags = [f"-DMESH_BATTERY_MIN_MV={limit}"] if limit else []
                        cutoff = limit or (0 if companion else 2950)
                        subprocess.run([os.environ.get("CXX", "c++"), "-std=c++17", "-I", str(ROOT / "src"),
                                        *flags, f"-DMESH_ROLE_COMPANION={companion}", f"-DLIMIT={cutoff}",
                                        f"-DRESTART={restart}", str(source), "-o", str(binary)], check=True)
                        subprocess.run([str(binary)], check=True)
                        subprocess.run([str(binary), "boot-low"], check=True)

    def test_every_variant_is_documented(self):
        guide = (ROOT / "docs/battery_monitoring.md").read_text(encoding="utf-8")
        expected = {p.parent.name for p in (ROOT / "variants").glob("*/platformio.ini")}
        rows = re.findall(r"^\| \x60([^\x60]+)\x60 \| ([^|]+) \| ([^|]+) \| ([^|]+) \|$", guide, re.M)
        self.assertEqual(expected, {name for name, *_ in rows})
        for name, mode, estimate, note in rows:
            if "ULP" in mode:
                self.assertLess(float(estimate.split()[0]), 1, name)
            self.assertGreater(len(note), 10, name)
        for name, variants in (("heltec_v4", ("V4.3", "V4.2")),
                               ("heltec_t114", ("V2.1", "V2.0")),
                               ("heltec_tracker_v2", ("V1.1", "V2")),
                               ("rpi_picow", ("RP2040", "RP2350"))):
            self.assertEqual({mode.split()[0] for key, mode, *_ in rows if key == name}, set(variants))

    def test_nordic_recovery(self):
        board = (ROOT / "src/helpers/NRF52Board.cpp").read_text()
        t114 = (ROOT / "variants/heltec_t114/T114Board.cpp").read_text()
        methods = body(t114, "static bool probeBatteryGate()")
        methods += body(board, "void NRF52Board::waitForVoltageRecovery(")
        methods += body(t114, "void T114Board::initiateShutdown(")
        with tempfile.TemporaryDirectory() as directory:
            source = Path(directory) / "test.cpp"
            binary = Path(directory) / "check"
            source.write_text(HARNESS.replace("@METHODS@", methods))
            subprocess.run([os.environ.get("CXX", "c++"), "-std=c++17", "-I", str(ROOT / "src"),
                            str(source), "-o", str(binary)], check=True)
            subprocess.run([str(binary)], check=True, timeout=5)


ADC_LOOP = r'''
#define NRF52_PLATFORM 1
#include <helpers/BatteryCutoff.h>
#include <helpers/PowerManagementUtils.h>
#include <cassert>
constexpr int SHUTDOWN_REASON_BOOT_PROTECT=1, SHUTDOWN_REASON_LOW_VOLTAGE=2;
uint32_t ms=0xffff0000u;
uint32_t millis(){return ms;}
void delay(unsigned time){ms+=time;}
struct NRF52Board {
  uint16_t voltage = RESTART;
  unsigned reads=0, stops=0, reason=0;
  bool usb=false, updating=false;
  bool isExternalPowered(){return usb;}
  bool isOTAUpdateRunning(){return updating;}
  bool isRadioTestActive(){return false;}
  bool supportsBatteryCalibration(){return true;}
  uint16_t getBattMilliVolts(){++reads;return voltage;}
  void shutdownPeripherals(){++stops;}
  void waitForVoltageRecovery(unsigned r,uint16_t resume){assert(resume==RESTART);reason=r;}
  void loop();
} node;
@LOOP@
int main(int argc,char**){
  static_assert(mesh::power::defaultCutoff()==LIMIT);
  if(argc>1)node.voltage=RESTART-1;
  node.loop();
  if(!LIMIT){assert(!node.reads && !node.stops);return 0;}
  if(argc>1){assert(node.stops==1 && node.reason==1);return 0;}
  assert(node.reads==1 && !node.stops);
  ms+=299999;node.loop();assert(node.reads==1);
  ms++;node.voltage=LIMIT-1;node.loop();assert(node.reads==2);
  auto& samples=mesh::power::batteryCutoffSamples();
  assert(samples.sleepBudget(ms,10000)==1000);
  ms+=500;mesh::power::reportBatteryReading(LIMIT-1,ms);
  assert(samples.sleepBudget(ms,30000)==500);
  node.usb=true;ms+=500;node.loop();assert(!samples.count);
  node.usb=false;
  mesh::power::reportBatteryReading(LIMIT-1,ms);
  for(unsigned i=0;i<9;i++){ms+=1000;node.loop();assert(!node.stops);}
  mesh::power::reportBatteryReading(LIMIT,ms);assert(!samples.count);
  mesh::power::reportBatteryReading(LIMIT-1,ms);
  ms+=1000;node.updating=true;node.loop();node.updating=false;
  ms+=1000;node.loop();assert(samples.count==1);
  for(unsigned i=0;i<9;i++){ms+=1000;node.loop();assert(!node.stops);}
  ms+=1000;node.loop();assert(node.stops==1 && node.reason==2);
}
'''


HARNESS = r'''
#include <cassert>
#include <helpers/BatteryDefaults.h>
#include <helpers/PowerManagementUtils.h>
#define NRF52_POWER_MANAGEMENT 1
#define BLE_MAX_CONNECTION 2
#define BLE_HCI_REMOTE_USER_TERMINATED_CONNECTION 1
#define NRF_WDT (&wdt)
#define pdMS_TO_TICKS(t) (t)
using TickType_t = uint32_t;
constexpr int SHUTDOWN_REASON_LOW_VOLTAGE=1, SHUTDOWN_REASON_BOOT_PROTECT=2;
constexpr int PIN_BAT_CTL=6, SX126X_POWER_EN=7, INPUT_PULLDOWN=1, INPUT_PULLUP=2, OUTPUT=3;
constexpr int LOW=0, HIGH=1;
struct { unsigned RUNSTATUS=1, CRV=32768; } wdt;
int mode, gate, reads, pullReads, resets, offs, compares, feeds, disconnects;
bool weak, external, trial, policy, glitch;
uint32_t now=0xffff0000u;
void pinMode(int pin,int m){assert(pin==6);mode=m;}
void digitalWrite(int pin,int v){if(pin==6)gate=v;else assert(pin==7 && !v);}
int digitalRead(int pin){
  assert(pin==6);
  ++pullReads;
  return mode==INPUT_PULLUP && weak && !(glitch && pullReads==4);
}
void delay(unsigned ms){now+=ms;}
uint32_t millis(){return now;}
void vTaskDelay(unsigned ms){
  assert(!gate && ms && ms<=(trial?10000u:500u));
  now+=ms;
}
namespace mesh {
namespace power {
bool voltagePolicySupported(){return policy;}
uint16_t configuredBootlock(){return 3500;}
}
namespace ota {bool ota_nrf52_trial_pending(){return trial;}}
void nrf52_reload_watchdog(){++feeds;}
}
namespace mesh_nrf52 {
struct State {void invalidate(){}} state;
State& sleepCycleState(){return state;}
}
uint8_t prepareVoltageShutdown(uint8_t){return 1;}
struct {
  struct {void restartOnDisconnect(bool b){assert(!b);} void stop(){}} Advertising;
  int getConnectedHandles(uint16_t* h,int){*h=4;return 1;}
} Bluefruit;
void sd_ble_gap_disconnect(int handle, int){assert(handle==4);++disconnects;}
struct { int lpcomp_ain_channel=2,lpcomp_refsel=1,voltage_bootlock=3300; } power_config;
struct NRF52Board {
  void waitForVoltageRecovery(uint8_t,uint16_t);
  bool isExternalPowered(){return external;}
  void reboot(){++resets;throw 1;}
  uint16_t getBattMilliVolts(){
    assert(!gate);
    const uint16_t series[]={0,0,4200,3350,3350,4200,3500,0,3500};
    assert(reads<9);
    return series[reads++];
  }
};
struct T114Board : NRF52Board {
  bool lowCurrentDivider=false;
  void initiateShutdown(uint8_t);
  void configureVoltageWake(int,int){assert(gate);++compares;}
  void shutdownPeripherals(){}
  void enterSystemOff(int){++offs;}
};
@METHODS@
int main(){
  T114Board board;
  assert(!probeBatteryGate() && !gate);
  weak=true;glitch=true;pullReads=0;
  assert(!probeBatteryGate() && !gate);
  glitch=false;
  board.lowCurrentDivider=probeBatteryGate();
  assert(board.lowCurrentDivider && !gate);
  board.initiateShutdown(SHUTDOWN_REASON_BOOT_PROTECT);
  assert(compares==1 && offs==1 && gate);
  board.initiateShutdown(3);
  assert(compares==1 && offs==2 && !gate);
  board.lowCurrentDivider=false;
  policy=true;
  uint32_t start=now;
  try {board.initiateShutdown(SHUTDOWN_REASON_LOW_VOLTAGE);assert(false);}catch(int){}
  assert(now-start==3*3600000+30 && reads==9 && feeds && resets==1);
  assert(!gate && compares==1 && disconnects==1);
  reads=0;policy=false;trial=true;feeds=0;start=now;
  try {board.initiateShutdown(SHUTDOWN_REASON_BOOT_PROTECT);assert(false);}catch(int){}
  assert(now-start==2*3600000+20 && reads==6 && !feeds && resets==2);
  external=true;start=now;
  try {board.initiateShutdown(SHUTDOWN_REASON_BOOT_PROTECT);assert(false);}catch(int){}
  assert(start==now && resets==3 && !gate);
}
'''
