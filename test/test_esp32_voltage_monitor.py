"""Run the ESP32 battery policy and the generated FSM sequence on simulated pins."""
import os
from pathlib import Path
import subprocess
import tempfile
import unittest

from test_esp32_gpio_hold import SDK

ROOT = Path(__file__).resolve().parents[1]

TARGET = r'''
#pragma once
#include <driver/gpio.h>
#include <helpers/esp32/VoltageMonitor.h>
#include <cassert>
#include <cstdio>
#include <string>
#define RTC_DATA_ATTR
#define CONFIG_ULP_COPROC_RESERVE_MEM 512
#define ESP_IDF_VERSION_MAJOR 4
#define OUTPUT 1
#define ESP_RST_DEEPSLEEP 1
#define ESP_SLEEP_WAKEUP_ULP 2
#define ESP_SLEEP_WAKEUP_ALL 3
#define ESP_PD_OPTION_ON 1
#define ESP_PD_OPTION_AUTO 2
#define ESP_PD_DOMAIN_RTC_PERIPH 0
#define ESP_PD_DOMAIN_RTC_SLOW_MEM 1
#define ADC_WIDTH_BIT_12 12
#define ADC_ATTEN_DB_11 11
#define SET_PERI_REG_MASK(a,b)
#define RTC_GPIO_MODE_OUTPUT_ONLY 1
#define RTC_GPIO_OUT_W1TS_REG 1
#define RTC_GPIO_OUT_W1TC_REG 0
#define RTC_GPIO_OUT_DATA_W1TS_S 10
using adc1_channel_t = int;
uint32_t RTC_SLOW_MEM[2048];
uint32_t clock_ms, saved;
uint64_t timer;
bool started, external, busy, fail_start, fail_save;
int reason, shut, adc_channel;
uint16_t mv = 3100, raw = 1550;
uint32_t millis(){return clock_ms;}
void delay(unsigned) {}
void digitalWrite(int pin, int level) {gpio_set_level(pin, level);}
void pinMode(int pin,int){pads[pin].output = true;}
int rtc_io_number_get(int pin){return pin;}
int rtc_gpio_init(int pin){return 0;}
int rtc_gpio_set_direction(int pin,int){pads[pin].output=true;return 0;}
int rtc_gpio_set_level(int pin,int v){return gpio_set_level(pin,v);}
void analogReadResolution(int bits){assert(bits==12);}
unsigned analogRead(int pin){return raw;}
int adc1_config_width(int){return 0;}
int adc1_config_channel_atten(int ch,int){adc_channel=ch;return 0;}
void adc1_ulp_enable(){}
void ulp_timer_stop(){started=false;}
int ulp_set_wakeup_period(int n,uint32_t us){assert(n==0 && us==60000000);return 0;}
int ulp_run(uint32_t offset){assert(offset==0); started=!fail_start; return fail_start;}
int esp_sleep_pd_config(int,int){return 0;}
int esp_sleep_enable_ulp_wakeup(){return 0;}
int esp_sleep_enable_timer_wakeup(uint64_t us){timer=us;return 0;}
void esp_sleep_disable_wakeup_source(int){}
int esp_reset_reason(){return reason;}
void esp_deep_sleep_start(){throw 1;}
void esp_restart(){assert(false);}
struct Preferences {
  bool begin(const char*,bool){return true;}
  uint32_t getUInt(const char*,uint32_t){return saved;}
  size_t putUInt(const char*, uint32_t n){if(fail_save)return 0;saved=n;return 4;}
  void end(){}
};
enum { OTHER_FEM_TYPES, GC1109_PA, KCT8103L_PA };
struct Board {
  struct {
    int type = TEST_FEM;
    int getFEMType() const {return type;}
  } loRaFEMControl;
  float factor = 1.17f;
  bool isExternalPowered(){return external;}
  bool isUsbHostConnected(){return false;}
  bool isOTAUpdateRunning(){return busy;}
  bool isRadioTestActive(){return false;}
  float getAdcMultiplier(){return factor;}
  bool setAdcMultiplier(float f){factor=f;return true;}
  uint16_t getBattMilliVolts(){return mv;}
  bool batteryGateActive(){return false;}
  void restoreBatteryGate(bool active){assert(!active);}
  void powerOff(){++shut;mesh::esp32::voltage::armRecovery();}
} board;

// Model the instructions emitted by the production FSM, including relative branches.
struct ulp_insn_t { uint8_t op,arg; uint16_t data; };
#define R0 0
#define R1 1
#define I_WR_REG_BIT(reg,bit,v) ulp_insn_t{1,uint8_t(reg),uint16_t(bit)}
#define I_DELAY(c) ulp_insn_t{2,0,uint16_t(c)}
#define I_ADC(r,a,c) ulp_insn_t{3,r,uint16_t(c)}
#define I_ADDR(d,a,b) ulp_insn_t{4,d,b}
#define I_BL(offset,value) ulp_insn_t{5,offset,uint16_t(value)}
#define I_HALT() ulp_insn_t{6,0,0}
#define I_WAKE() ulp_insn_t{7,0,0}
'''

TEST = r'''
#include <helpers/ESP32VoltageMonitor.cpp>
using namespace mesh::esp32::voltage;
std::string cli(const char* line) {
  char reply[130] = {};
  assert(command(line, reply, sizeof(reply)));
  return reply;
}
bool runProgram(uint16_t sample) {
  uint16_t regs[2]={};
  bool wake=false;
  for(int pc=0;pc<32;) {
    ulp_insn_t op;
    memcpy(&op,RTC_SLOW_MEM+pc++,sizeof(op));
    switch(op.op) {
      case 1: assert(op.data==Gate+10); digitalWrite(Gate,op.arg); break;
      case 2: break;
      case 3: assert(op.data==adc_channel);
              if(Gate>=0)assert(physical(Gate)==recovery.active);
              regs[op.arg]=sample;break;
      case 4: regs[op.arg]+=regs[op.data];break;
      case 5: if(regs[0]<op.data)pc+=op.arg-1;break;
      case 6: if(Gate>=0)assert(physical(Gate)==(recovery.monitor==Monitor::Held ? recovery.active : !recovery.active));return wake;
      case 7: wake=true;break;
      default:assert(false);
    }
  }
  assert(false); return false;
}
int main(){
  Policy p;
  assert(p.setLevel(false,"6400",2) && p.recovery(2)==6800);
  assert(!p.setLevel(true,"6400",2) && !p.setLevel(false,"3200",2));
  assert(!p.unpack(0xffffffff,2) && !p.unpack(p.pack(),1));
  assert(!wakeCounts(0,3100,3400) && !wakeCounts(4095,3100,3400));
  LowSamples wrap;
  assert(!wrap.observe(0xfffffff0u,true));
  assert(!wrap.due(1) && wrap.due(30000));
  const unsigned routine=mesh::power::CompanionBatteryDefaults?30000:300000;
#if (MESH_ROLE_COMPANION || defined(COMPANION_RADIO_FULL)) && !defined(MESH_BATTERY_MIN_MV)
  assert(cli("get pwrmgt.cutoff")=="> off");
  assert(cli("get pwrmgt.bootlock")=="> off");
#else
#ifdef MESH_BATTERY_MIN_MV
  constexpr unsigned limit=MESH_BATTERY_MIN_MV;
#else
  constexpr unsigned limit=2950*Cells;
#endif
  assert(cli("get pwrmgt.cutoff")=="> "+std::to_string(limit)+" mV");
  assert(cli("get pwrmgt.bootlock")==(Cells==2 ? "> 6700 mV" : "> 3350 mV"));
  mv=3350*Cells-1;
  service(false);assert(shut==1 && recovery.resume==3350*Cells);
  reason=ESP_RST_DEEPSLEEP;mv=3350*Cells;checkWake();assert(!recovery.magic);
  bootPending=true;service(false);assert(!bootPending && shut==1);
  assert(!samples.due(clock_ms+299999) && samples.due(clock_ms+300000));
  mv=limit;clock_ms+=routine;service(false);assert(!samples.count);
  --mv;
  clock_ms+=5000;
  assert(mesh::power::reportBatteryReading(mv,clock_ms)==mv && samples.count==1);
  mesh::power::reportBatteryReading(mv,clock_ms+700);
  assert(samples.count==1 && samples.last==clock_ms);
  for(int i=1;i<=9;i++){
    clock_ms+=999;service(false);assert(samples.count==i);
    assert(samples.sleepBudget(clock_ms,10000)==1);
    ++clock_ms;service(false);assert(shut==1);
  }
  // A TX sag that clears on the last sample must not power down the node.
  ++mv;clock_ms+=1000;service(false);assert(!samples.count && shut==1);
  --mv;clock_ms+=routine;service(false);assert(samples.count==1);
  clock_ms+=2000;service(false);assert(samples.count==1);
  for(int i=1;i<=10;i++){clock_ms+=1000;service(false);}
  assert(shut==2 && recovery.resume==3350*Cells);
  mv=3350*Cells;checkWake();assert(!recovery.magic);
  if(Cells==2)return 0;
  mv=3100;shut=0;
#endif
  assert(cli("set pwrmgt.bootlock 3400").find("OK")==0);
  assert(cli("set pwrmgt.cutoff 3200").find("OK")==0);
  assert(cli("set pwrmgt.bootlock 3200").find("Error")==0);
  assert(cli("set pwrmgt.bootlock 3400").find("OK")==0);
  assert(cli("set pwrmgt.cutoff 3100x").find("Error")==0);
  assert(cli("set pwrmgt.monitor ulp").find("Error")==0);
  fail_save=true;assert(cli("set pwrmgt.cutoff off").find("Error")==0);fail_save=false;
  loaded=false;settings={};assert(cli("get pwrmgt.cutoff")=="> 3200 mV");
  assert(cli("get pwrmgt.monitor").find(EXPECT_ULP?"ULP 60s":"timer 1h")!=std::string::npos);
  service(false); service(false); assert(samples.count==1);
  clock_ms+=routine; mv=0;service(false);assert(samples.count==0);
  clock_ms+=routine; mv=3100;external=true;service(false);external=false;
  const unsigned interval=mesh::power::CompanionBatteryDefaults?30000:1000;
  const unsigned repeats=mesh::power::CompanionBatteryDefaults?2:10;
  clock_ms+=routine;service(false);
  for(unsigned i=1;i<repeats;i++){clock_ms+=interval;service(false);}
  assert(!shut);clock_ms+=interval;busy=true;service(false);busy=false;assert(!shut);
  service(false);assert(shut==1 && recovery.resume==3400);
  assert(started==EXPECT_ULP);
  if(TEST_FEM==KCT8103L_PA) {
    assert(cli("get pwrmgt.monitor").find("GPIO37 held")!=std::string::npos);
    assert(physical(37)==1);
    board.loRaFEMControl.type=OTHER_FEM_TYPES; // early wake before FEM init
    reason=ESP_RST_DEEPSLEEP;
    try {checkWake();assert(false);} catch(int) {}
    assert(started && physical(37)==1);
  }
  if(started) {
    assert(timer==21600000000ULL && adc_channel==EXPECTED_CH);
    assert(!runProgram(1699) && runProgram(1700) && !runProgram(4095));
  } else {
    assert(timer==3600000000ULL);
    if(Gate>=0)assert(physical(Gate)==!recovery.active);
  }
  reason=ESP_RST_DEEPSLEEP;mv=3399;raw=1699;fail_start=true;
  try {checkWake();assert(false);} catch(int) {}
  assert(!started && timer==3600000000ULL);
  if(Gate>=0)assert(physical(Gate)==!recovery.active);
  board.loRaFEMControl.type=TEST_FEM;
  mv=3400;board.factor=1;checkWake();assert(!recovery.magic && board.factor==1);
  timer=0;armRecovery();assert(!timer);
  fail_start=false;
  assert(cli("set pwrmgt.monitor timer").find("OK")==0);
  mv=3150;{ AutomaticShutdown autoSleep(3400); armRecovery(); }
  assert(!started && timer==3600000000ULL && recovery.resume==3600);
  if(Gate>=0)assert(physical(Gate)==!recovery.active);
  external=true;checkWake();assert(!recovery.magic);
  timer=0;armRecovery();assert(timer==0);
  // A configured boot lock also works with the running cutoff disabled.
  assert(cli("set pwrmgt.cutoff off").find("OK")==0);
  external=false;bootPending=true;mv=3350;
  service(true);assert(shut==1);
  service(false);assert(shut==2 && recovery.resume==3400);
  mv=3500;checkWake();assert(!recovery.magic);
  assert(cli("set pwrmgt.bootlock off").find("OK")==0);
  loaded=false;
  assert(cli("get pwrmgt.bootlock")=="> off" && cli("get pwrmgt.cutoff")=="> off");
  mv=3000;for(int i=0;i<4;i++){clock_ms+=30000;service(false);}
  assert(shut==2);
}
'''


class Esp32VoltageMonitorTests(unittest.TestCase):
    def test_board_paths(self):
        with tempfile.TemporaryDirectory() as path:
            work = Path(path)
            for name in ("Preferences.h", "esp_sleep.h", "esp_idf_version.h", "ulp_common.h",
                         "esp32/ulp.h", "esp32s3/ulp.h", "driver/adc.h", "driver/rtc_io.h",
                         "soc/sens_reg.h", "soc/rtc_io_reg.h"):
                (work/name).parent.mkdir(exist_ok=True)
                (work/name).touch()
            (work/"driver/gpio.h").write_text(SDK)
            (work/"target.h").write_text(TARGET)
            (work/"main.cpp").write_text(TEST)
            for chip, pin, gate, ch, model, fem in [
                ("ESP32", 35, -1, 7, "LILYGO_TLORA", 0),
                ("ESP32S3", 1, -1, 0, "HELTEC_V4_R8", 0),
                ("ESP32S3", 1, 36, 0, "RAK_3112", 0),
                ("ESP32S3", 7, 15, 6, "HELTEC_RC32", 0),
                ("ESP32S3", 1, 2, 0, "HELTEC_WIRELESS_TRACKER", 0),
                ("ESP32S3", 1, 37, -1, "HELTEC_LORA_V3", 0),
                ("ESP32S3", 1, 37, -1, "HELTEC_LORA_V4", 0),
                ("ESP32S3", 1, 37, -1, "HELTEC_LORA_V4", 1),
                ("ESP32S3", 1, 37, 0, "HELTEC_LORA_V4", 2),
                ("ESP32S3", 4, -1, 3, "TBEAM_1W", 0),
                ("ESP32S3", 1, -1, -1, "MESH_ROLE_COMPANION", 0),
                ("ESP32S3", 1, -1, -1, "COMPANION_RADIO_FULL", 0),
                ("ESP32S3", 13, -1, -1, "LILYGO_T3S3", 0),
                ("ESP32S3", 1, -1, -1, "UNKNOWN_BOARD", 0),
                ("ESP32C3", 1, -1, -1, "TENSTAR", 0),
            ]:
                with self.subTest(chip=chip, pin=pin, gate=gate, model=model, fem=fem):
                    flags = ["-DESP32_PLATFORM", "-DSOC_RTCIO_INPUT_OUTPUT_SUPPORTED=1", f"-D{model}", f"-DTEST_FEM={fem}",
                             f"-DCHIP_S3={int(chip=='ESP32S3')}", f"-DCONFIG_IDF_TARGET_{chip}=1",
                             f"-DPIN_VBAT_READ={pin}", f"-DEXPECT_ULP={int(ch>=0)}",
                             f"-DEXPECTED_CH={ch}"]
                    if gate >= 0:
                        flags.append(f"-DPIN_ADC_CTRL={gate}")
                    limits = {"HELTEC_LORA_V3": 3000, "HELTEC_LORA_V4": 3100,
                              "HELTEC_RC32": 3000, "HELTEC_V4_R8": 3300,
                              "HELTEC_WIRELESS_TRACKER": 3300}
                    if model in limits:
                        flags.append(f"-DMESH_BATTERY_MIN_MV={limits[model]}")
                    if model == "HELTEC_LORA_V4" and fem == 1:
                        flags.append("-DMESH_ROLE_COMPANION=1")
                    if model == "TBEAM_1W":
                        flags.append("-DBATTERY_PIN=4")
                    if model == "HELTEC_WIRELESS_TRACKER":
                        flags.append("-DMESH_VBAT_AUTO_POLARITY")
                    subprocess.run([os.environ.get("CXX", "g++"), "-std=c++17", "-I", str(work),
                                    "-I", str(ROOT/"src"), *flags, "main.cpp", "-o", "check"],
                                   cwd=work, check=True)
                    subprocess.run([str(work/"check")], cwd=work, check=True)
