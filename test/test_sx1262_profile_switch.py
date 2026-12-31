"""Exercise actual production fast-RX methods and invalidation state."""
import configparser
from pathlib import Path
import unittest
import test_sx1262_batched_modulation as compiler
from test_radio_receive_contract import method

ROOT = Path(__file__).resolve().parents[1]


class FastProfileSwitchTests(unittest.TestCase):
    compile_run = compiler.BatchedModulationTests.compile_run

    def test_gat562_30s_radio_flags(self):
        config = configparser.ConfigParser(interpolation=None, inline_comment_prefixes=(";",))
        config.read(ROOT / "variants/gat562_30s_mesh_kit/platformio.ini")
        board = "GAT562_30S_Mesh_Kit"
        board_flags = config[board]["build_flags"].splitlines()
        self.assertIn("-D MESH_PRIMARY_AUTO_PREAMBLE=32", board_flags)
        self.assertIn("-D MC_SX1262_PRAM_RETUNE=0", board_flags)
        for name in config.sections():
            if name.startswith("env:"):
                with self.subTest(env=name):
                    self.assertEqual(config[name]["extends"], board)
                    flags = config[name].get("build_flags")
                    if flags is not None:
                        self.assertIn("${GAT562_30S_Mesh_Kit.build_flags}", flags.splitlines())
                        self.assertNotIn("MC_SX1262_PRAM_RETUNE", flags)
                        self.assertNotIn("MESH_PRIMARY_AUTO_PREAMBLE", flags)

    def test_primary_default_survives_scan_without_overriding_radio2_or_user_settings(self):
        self.compile_run(r"""
#define MESH_PRIMARY_AUTO_PREAMBLE 32
#include <RadioProfiles.h>
#include <helpers/radiolib/RXPowerSaving.h>
#include <cassert>
int main() {
  mesh::RadioProfiles p;
  // The GAT562 forces a 32-symbol primary even when SF/BW defaults to 64.
  uint32_t rx, sleep;
  assert(recalcRxPowerSavingFromLevel(8, 5, 250, 16, 0, &rx, &sleep,
      nullptr, nullptr, 2600, 6.0f) && sleep == 3054);
  assert(recalcRxPowerSavingFromLevel(8, 5, 250, 16, 64, &rx, &sleep,
      nullptr, nullptr, 2600, 6.0f) && sleep == 7147);
  p.primary = {910.525f, 62.5f, 0, 7, 5};
  assert(p.preamble(0, 16) == 32);
  p.secondary.params = {906.525f, 62.5f, 0, 7, 5};
  p.secondary.mode = mesh::RadioProfileMode::RxTx;
  assert(p.preamble(0, 32) == 32);
  assert(p.preamble(1, 32) == mesh::RadioProfiles::MaxAutomaticPreamble);
  p.switch_maintenance=true;
  p.sampleSwitch(0,1,15046);
  assert(p.switchBudgetUs()==0 && p.switch_test_samples[0]==0);
  p.switch_maintenance=false;
  for (unsigned i = 0; i < mesh::RadioProfiles::SwitchTestSamplesPerDirection; ++i) {
    p.sampleSwitch(0, 1, 7325);
    p.sampleSwitch(1, 0, 7325);
  }
  assert(p.chirpTiming().preamble[0] == 40);
  assert(p.preamble(0, 32) == 32);
  assert(p.preamble(1, 32) == 32);
  p.secondary.params.preamble = 96;
  assert(p.preamble(1, 32) == 96 && p.preamble(0, 32) == 32);
  p.primary.preamble = 48;
  assert(p.preamble(0, 32) == 48 && p.preamble(1, 32) == 96);
  p.primary.preamble = 0;
  p.primary.protocol = mesh::RadioProfileProtocol::Meshtext;
  assert(p.preamble(0, 32) == 16);
}
""")

    def test_two_presets_checked_load_sleep_recovery_and_native_fallback(self):
        radio = (ROOT / "src/helpers/radiolib/CustomSX1262.h").read_text()
        header = (ROOT / "src/helpers/radiolib/SX1262ProfileFrequency.h").read_text()
        header = header.replace("#include <RadioLib.h>", "").replace(
            '#include "SX1262ProfileFrequencyImage.h"',
            '#include <helpers/radiolib/SX1262ProfileFrequencyImage.h>')
        self.compile_run(r"""
#include <cstdint>
#include <cassert>
#include <cstring>
#include <cmath>
#define RADIOLIB_SX126X_CMD_WRITE_REGISTER 13
#define RADIOLIB_SX126X_CMD_READ_REGISTER 29
#define RADIOLIB_SX126X_REG_VERSION_STRING 0x320
#define RADIOLIB_SX126X_REG_PATCH_UPDATE_ENABLE 0x610
#define RADIOLIB_SX126X_REG_PATCH_MEMORY_BASE 0x8000
#define RADIOLIB_SX126X_PATCH_UPDATE_ENABLED 1
#define RADIOLIB_SX126X_PATCH_UPDATE_DISABLED 0
#define RADIOLIB_SX126X_CMD_PRAM_UPDATE 217
#define RADIOLIB_SX126X_CRYSTAL_FREQ 32.0f
#define RADIOLIB_SX126X_DIV_EXPONENT 25
#define RADIOLIB_SX126X_CAL_IMG_FREQ_TRIG_MHZ 20
#define RADIOLIB_SX126X_STANDBY_RC 0
#define RADIOLIB_SX126X_PACKET_TYPE_LORA 1
#define RADIOLIB_ERR_WRONG_MODEM -23
#define RADIOLIB_ERR_NONE 0
#define MC_SX1262_PRAM_RETUNE 1
uint32_t now=0;
uint32_t millis(){return now;}
bool waited=false;
void delayMicroseconds(unsigned us){assert(us>=1000);waited=true;}
struct Module {
  struct { unsigned timeout=1000; } spiConfig;
  char tag[16]="SX1261 V2D 2D02";
  bool gate=false, commandError=false;
  int versions=0, activations=0, writes=0, reads=0, select=0, fail=0, corrupt=-1;
  uint8_t ram[328]={};
  int SPIwriteStream(const uint8_t *c,int len,const uint8_t *v,size_t n,bool wait,bool verify) {
    assert(len==3 && c[0]==13 && wait && !verify);
    int a=c[1]*256+c[2];
    if(a==0x610) {assert(n==1 && tag[14]=='2');gate=*v;return fail==1 && gate ? -1:0;}
    assert(gate && n==164 && (a==0x8000 || a==0x80a4));
    memcpy(ram+a-0x8000,v,n); ++writes;
    return fail==2?-1:0;
  }
  int SPIreadStream(const uint8_t *c,int len,uint8_t *v,size_t n,bool wait,bool verify) {
    assert(len==3 && c[0]==29 && wait && !verify);
    int a=c[1]*256+c[2];
    if(a==0x320) {assert(n==16);++versions;memcpy(v,tag,n);return fail==3?-1:0;}
    assert(gate && n==164 && (a==0x8000 || a==0x80a4));
    memcpy(v,ram+a-0x8000,n);
    if (++reads==corrupt) v[n-1]^=1;
    return fail==4?-1:0;
  }
  int SPIwriteStream(int op,const uint8_t*,int n){
    assert(!gate && !n);
    if(op==217){++activations;if(fail==5)return -1;if(fail!=6)tag[14]='P';return 0;}
    assert(tag[14]=='P' && (op==0x9a || op==0x9c)); select=op;return commandError?-1:0;
  }
};
@HEADER@
struct SX1262 {
  int native=0; float freqMHz=906.525f;
  int standby(int){return 0;}
  int setFrequency(float f){++native;freqMHz=f;return 0;}
};
struct Radio : SX1262 {
  Module mod;
  struct { bool active=true;bool canResumeFast(){return active;} void invalidate(){active=false;}
           void end(bool){invalidate();} } _profileSwitch;
  bool _coldStandby=false;
  sx1262profile::Presets _presets;
  int sleeps=0, sleepError=0, wakeError=0;
  bool maintenance=false;
  bool retained=false;
  int sleep(bool warm){
    assert(warm && !_profileSwitch.active);++sleeps;_presets.sleep();waited=false;
    if(!retained && !sleepError)mod.tag[14]='2';
    return sleepError;
  }
  int standby(int mode){assert(mode==0 && waited && mod.spiConfig.timeout<=25);return wakeError;}
  Module* getMod(){return &mod;}
  int getPacketType(){return 1;}
  @METHOD@
  @END@
  int apply(float f,float a,float b){
    mod.select=0;_profileSwitch.active=true;maintenance=false;
    return setProfileFrequency(f,a,b,maintenance);
  }
  void hop(float f){assert(!apply(f,906.525f,907.525f));}
};
int main(){
  // Byte-for-byte reference from the verified V3/T096 two-frequency image.
  const uint32_t golden[] = {
    0x337fe6, 0x337fe6, 0x337fe6, 0x337fe6, 0x3a7fe0, 0x3f3fff, 0x337fdb, 0x3fffff,
    0x3fffff, 0x3fffff, 0x3fffff, 0x3fffff, 0x337fd3, 0x3fffff, 0x3fffff, 0x3fffff,
    0x3fffff, 0x3fffff, 0x337fe3, 0x3fffff, 0x3fffff, 0x3fffff, 0x3fffff, 0x3fffff,
    0x337fc0, 0x0eacff, 0x0eabff, 0x23ffff, 0x0eacf7, 0x0eabff, 0x23ffff, 0x0ea0d1,
    0x0ea1fc, 0x0eafaf, 0x02cf00, 0x23ffff, 0x0378ff, 0x0379ff, 0x3a7fe0, 0x16a901,
    0x16a801, 0x0eacfd, 0x0eabff, 0x23ffff, 0x00c794, 0x005793, 0x009992, 0x007f91,
    0x04ab94, 0x0e1bc7, 0x327fe3, 0x04ab93, 0x0e1b57, 0x327fe3, 0x04ab92, 0x0e1b99,
    0x327fe3, 0x04ab91, 0x0e1b7f, 0x327fe3, 0x0eacfd, 0x0eabff, 0x23ffff, 0x00c794,
    0x004793, 0x009992, 0x007f91, 0x04ab94, 0x0e1bc7, 0x327fe3, 0x04ab93, 0x0e1b47,
    0x327fe3, 0x04ab92, 0x0e1b99, 0x327fe3, 0x04ab91, 0x0e1b7f, 0x327fe3, 0x0eacfd,
    0x0eabff, 0x23ffff,
  };
  Radio r;
  auto& m=r.mod;
  r.hop(907.525f);
  assert(r.maintenance);
  assert(m.activations==1 && m.writes==2 && m.reads==2 && !m.gate && !m.select);
  for(unsigned i=0;i<sizeof(m.ram);++i)
    assert(m.ram[i]==uint8_t(golden[i/4]>>(24-8*(i%4))));
  r.hop(906.525f);assert(m.select==0x9a && !r.maintenance);
  r.hop(907.525f);assert(m.select==0x9c && m.versions==2);
  r._presets.sleep();r.hop(906.525f);assert(m.activations==1 && m.versions==3);
  r._presets.sleep();m.tag[14]='2';r.hop(907.525f);assert(m.activations==2);
  r._presets.reset();m.tag[14]='2';r.hop(906.525f);assert(m.activations==3);
  m.select=0;r.hop(915);assert(!m.select);
  r.hop(906.525f);assert(m.select==0x9a);
  m.commandError=true;r.hop(907.525f);m.select=0;r.hop(906.525f);assert(!m.select);
  m.commandError=false;
  const int checks=m.versions;
  now+=4999;r.hop(907.525f);assert(!m.select && m.versions==checks && !r.maintenance);
  ++now;r.hop(906.525f);assert(m.activations==4 && r.sleeps==1 && !m.select && r.maintenance);
  r.hop(907.525f);assert(m.select==0x9c);

  Radio pair;
  auto& p=pair.mod;
  const float a=906.525f,b=907.525f,c=908.525f,d=909.525f;
  pair.hop(b);
  // Reversing the order is free. Changing just the other frequency must
  // refresh both handlers even when the target still matches the old pair.
  assert(!pair.apply(b,b,a) && p.select==0x9c && p.versions==2);
  assert(!pair.apply(a,a,c) && !p.select && p.activations==2 && pair.maintenance);
  assert(p.spiConfig.timeout==1000);
  assert(!pair.apply(c,a,c) && p.select==0x9c);
  assert(!pair.apply(d,d,c) && !p.select && p.activations==3);
  assert(!pair.apply(d,d,c) && p.select==0x9a);
  // Both temporary profiles expire. Verify the restored image byte for byte.
  assert(!pair.apply(a,a,b) && !p.select && p.activations==4 && pair.sleeps==3);
  assert(!memcmp(p.ram,m.ram,sizeof(p.ram)));
  for(int i=0;i<100;++i)assert(!pair.apply(i%2?a:b,a,b) && p.select==(i%2?0x9a:0x9c));
  assert(p.activations==4 && p.versions==11);

  // A failure after the preset command also revokes it, even across timer wrap.
  now=0xfffffff0U;
  pair.endProfileSwitch(false);
  pair._presets.sleep();
  now+=4999;assert(!pair.apply(b,a,b) && !p.select && p.versions==11);
  ++now;assert(!pair.apply(b,a,b) && p.activations==5 && pair.sleeps==4);
  assert(!pair.apply(a,a,b) && p.select==0x9a);
  pair.endProfileSwitch(false);p.tag[14]='2';now+=5000;
  assert(!pair.apply(c,a,c) && p.activations==6 && pair.sleeps==4);
  assert(!pair.apply(c,a,c) && p.select==0x9c);

  // No write to live RAM even if the warm sleep didn't clear it. Failed
  // sleep/wake must propagate to the caller for full switch rollback.
  pair.retained=true;
  assert(!pair.apply(a,a,b) && !p.select && p.activations==6);
  assert(!pair.apply(b,a,b) && !p.select && pair.sleeps==5);
  pair.retained=false;pair.sleepError=-8;now+=5000;
  assert(pair.apply(a,a,b)==-8 && p.activations==6);
  pair.sleepError=0;pair.wakeError=-9;now+=5000;p.spiConfig.timeout=12;
  assert(pair.apply(b,a,b)==-9 && p.activations==6);
  assert(p.spiConfig.timeout==12);
  pair.wakeError=0;now+=5000;
  assert(!pair.apply(b,a,b) && p.activations==7);
  assert(!pair.apply(b,a,b) && p.select==0x9c);
  Radio foreign;foreign.mod.tag[14]='P';foreign.hop(a);now+=60000;foreign.hop(b);
  assert(!foreign.sleeps && !foreign.mod.writes && !foreign.mod.select && foreign.mod.versions==1);
  Radio cold;cold._profileSwitch.active=false;cold.setProfileFrequency(907,906,907,cold.maintenance);
  cold.apply(915,863,915);
  assert(cold.native==2 && cold.mod.versions==0);
  Radio wrong;wrong.mod.tag[12]='X';wrong.hop(907.525f);wrong.hop(906.525f);
  assert(!wrong.mod.writes && wrong.native==2 && wrong.mod.versions==1);
  for(int i=1;i<=8;i++){
    Radio x;x.mod.fail=i;x.mod.corrupt=i-6;
    x.hop(907.525f);x.hop(906.525f);
    assert(x.native==2 && !x.mod.gate && !x.mod.select);
    if(i!=5 && i!=6)assert(!x.mod.activations);
    x.mod.fail=0;now+=5000;x.hop(906.525f);x.hop(907.525f);
    assert(x.mod.select==0x9c && !x.mod.gate);
  }
  Radio different;different.freqMHz=910.525f;
  different.apply(914.25f,910.525f,914.25f);
  different.apply(910.525f,910.525f,914.25f);
  assert(different.mod.select==0x9a && memcmp(m.ram,different.mod.ram,328));
}
""".replace("@HEADER@", header).replace("@METHOD@", method(radio, "int16_t setProfileFrequency("))
            .replace("@END@", method(radio, "void endProfileSwitch(")))

    def test_cold_and_unpaired_changes_keep_native_frequency_command(self):
        src = (ROOT / "src/helpers/radiolib/CustomSX1262.h").read_text()
        self.assertNotRegex(src, r"\bint16_t\s+setFrequency\s*\(")
        self.assertNotIn("RADIOLIB_SX126X_CMD_PRAM_UPDATE", src)
        begin = method(src, "int16_t begin(const ConfigLoRa_t&")
        self.assertIn("return SX1262::begin(config);", begin)
        self.assertEqual(begin.count("SX1262::begin("), 1)

    def test_fast_switch_defaults_cover_sx1262_variants_except_indicator(self):
        radio = (ROOT / "src/helpers/radiolib/CustomSX1262.h").read_text()
        self.assertIn("#define MC_SX1262_FAST_PROFILE_SWITCH 1", radio)
        self.assertIn("#define MC_SX1262_FAST_FS MC_SX1262_FAST_PROFILE_SWITCH", radio)
        self.assertIn("#define MC_SX1262_FAST_PACKET_CACHE MC_SX1262_FAST_PROFILE_SWITCH", radio)
        found = set()
        for path in (ROOT / "variants").glob("*/platformio.ini"):
            config = path.read_text()
            if "-D RADIO_CLASS=CustomSX1262" not in config:
                continue
            found.add(path.parent.name)
            if path.parent.name == "sensecap_indicator-espnow":
                self.assertIn("-D MC_SX1262_FAST_PROFILE_SWITCH=1", config)
                self.assertIn("-D MC_SX1262_FAST_FS=0", config)
                self.assertIn("-D MC_SX1262_FAST_PACKET_CACHE=0", config)
                self.assertIn("IndicatorRadioHal", (path.parent / "target.cpp").read_text())
            else:
                self.assertNotIn("-D MC_SX1262_FAST_PROFILE_SWITCH=0", config)
                self.assertNotIn("-D MC_SX1262_FAST_FS=0", config)
                self.assertNotIn("-D MC_SX1262_FAST_PACKET_CACHE=0", config)
        self.assertIn("sensecap_indicator-espnow", found)
        self.assertGreater(len(found), 70)

    def test_packet_tuple_requires_matching_acknowledged_owned_rx(self):
        state = (ROOT / "src/helpers/radiolib/SX1262ProfileSwitchState.h").read_text()
        harness = r'''
#include <cassert>
#include <helpers/RadioSwitchTuning.h>
#include <cstddef>
#include <cstdint>
@STATE@
int main() {
  SX1262ProfileSwitchState s(true);
  s.packetResult(0, 32, 1, 255, 0, 0);
  assert(!s.matchesPacket(32, 1, 255, 0, 0));
  s.rxResult(0, true);
  s.begin(true, true);
  s.standbyResult(0);
  assert(s.matchesPacket(32, 1, 255, 0, 0));
  assert(!s.matchesPacket(33, 1, 255, 0, 0));
  assert(!s.matchesPacket(32, 0, 255, 0, 0));
  assert(!s.matchesPacket(32, 1, 16, 0, 0));
  assert(!s.matchesPacket(32, 1, 255, 1, 0));
  assert(!s.matchesPacket(32, 1, 255, 0, 1));
  s.invalidatePacket();
  assert(!s.matchesPacket(32, 1, 255, 0, 0));
  s.packetResult(0, 32, 1, 255, 0, 0);
  assert(s.matchesPacket(32, 1, 255, 0, 0));
  s.packetResult(-100, 32, 1, 255, 0, 0);
  assert(s.failed() && !s.packetValid && !s.rxValid);
}
'''
        self.compile_run(harness.replace("@STATE@", state))

    def test_owned_rx_window_commands_errors_and_lifecycle_invalidation(self):
        src = (ROOT / "src/helpers/radiolib/CustomSX1262.h").read_text()
        state = (ROOT / "src/helpers/radiolib/SX1262ProfileSwitchState.h").read_text().replace("#pragma once", "")
        signatures = ["uint8_t defaultProfileSwitchFeatures(", "uint8_t profileSwitchCapabilities(", "uint8_t getProfileSwitchFeatures(",
                      "void setProfileSwitchFeatures(", "void setProfileSwitchOptimization(", "void beginProfileSwitch(",
                      "void endProfileSwitch(", "bool profileSwitchFailed(", "int16_t restoreTcxoAfterSleep(",
                      "int16_t standby()", "int16_t standby(uint8_t", "int16_t sleep()",
                      "int16_t sleep(bool", "int16_t reset(bool", "int16_t stageMode(",
                      "int16_t setPreambleLength(", "int16_t setCRC(",
                      "int16_t implicitHeader(", "int16_t explicitHeader()",
                      "int16_t invertIQ(", "int16_t startReceive()",
                      "int16_t startReceiveDutyCycle("]
        methods = "\n".join(method(src, signature).replace(" override", "") for signature in signatures)
        harness = r'''
#include <cassert>
#include <helpers/RadioSwitchTuning.h>
#include <cstdint>
#include <cstddef>
#include <string>
@STATE@
#define MC_SX1262_FAST_PROFILE_SWITCH 1
#define MC_SX1262_FAST_IQ_CACHE 0
#define MC_SX1262_FAST_MODEM_CACHE 0
#define MC_SX1262_FAST_FS @FS@
#define MC_SX1262_FAST_PACKET_CACHE @PACKET@
#define RADIOLIB_ERR_NONE 0
#define RADIOLIB_SX126X_STANDBY_XOSC 1
#define RADIOLIB_SX126X_STANDBY_RC 0
#define RADIOLIB_SX126X_XOSC_START_ERR 32
#define RADIOLIB_ERR_SPI_CMD_FAILED -200
#define RADIOLIB_SX126X_RX_TIMEOUT_INF 0xffffff
#define RADIOLIB_SX126X_PACKET_TYPE_LORA 1
#define RADIOLIB_RADIO_MODE_NONE 0
#define RADIOLIB_IRQ_RX_DEFAULT_FLAGS 1
#define RADIOLIB_IRQ_RX_DEFAULT_MASK 2
#define RADIOLIB_IRQ_PREAMBLE_DETECTED 3
using RadioModeType_t=int;
using RadioLibIrqFlags_t=uint32_t;
struct RadioModeConfig_t {};
struct Module {
  enum { MODE_IDLE=0, MODE_RX=1 };std::string* trace;
  void setRfSwitchState(int mode) { assert(mode==MODE_IDLE || mode==MODE_RX);*trace+=mode==MODE_RX?'W':'I'; }
};
struct SX1262 {
  std::string trace;char fail=0;int modem=1;bool standbyXOSC=true;
  size_t preambleLengthLoRa=32;
  uint8_t crcTypeLoRa=1,implicitLen=255,headerType=0,invertIQEnabled=0;
  uint32_t rxTimeout=0;int stagedMode=3;
  float tcxoVoltage=1.8f;uint32_t tcxoDelay=1600;unsigned errors=32;
  Module module{&trace};Module* mod=&module;
  virtual ~SX1262()=default;
  int16_t call(char c) { trace+=c;return fail==c ? -100:0; }
  Module* getMod() { return mod; }
  int16_t setFs() { return call('f'); }
  virtual int16_t standby() { return call('S'); }
  virtual int16_t standby(uint8_t) { return call('U'); }
  int16_t standby(uint8_t mode,bool wake) { assert(mode==1);return call(wake?'S':'s'); }
  virtual int16_t sleep() { return call('L'); }
  int16_t sleep(bool) { return call('l'); }
  int16_t reset(bool) { return call('Z'); }
  unsigned getDeviceErrors() { call('E');return errors; }
  int16_t setTCXO(float voltage,uint32_t delay) {
    assert(voltage==tcxoVoltage && delay==1600);return call('V');
  }
  virtual int16_t stageMode(RadioModeType_t mode,RadioModeConfig_t*) { return call(mode==1?'G':'T'); }
  virtual int16_t setPreambleLength(size_t n) { preambleLengthLoRa=n;return call('M'); }
  int16_t setCRC(uint8_t,uint16_t,uint16_t,bool) { return call('c'); }
  int16_t implicitHeader(size_t) { return call('h'); }
  int16_t explicitHeader() { return call('e'); }
  virtual int16_t invertIQ(bool) { return call('i'); }
  int16_t startReceive(uint32_t timeout,uint32_t flags,uint32_t mask,size_t len) {
    assert(timeout==0xffffff && flags==9 && mask==2 && len==0);
    int16_t rc=stageMode(1,nullptr);if(rc==0) rc=standby();if(rc==0) rc=call('F');return rc;
  }
  int16_t startReceiveDutyCycle(uint32_t,uint32_t,uint32_t,uint32_t) { return call('D'); }
  uint8_t getPacketType() { call('Q');return modem; }
  int16_t clearIrqStatus() { return call('C'); }
  int16_t setPacketParams(size_t p,int crc,int len,int header,int iq) {
    assert(p==preambleLengthLoRa && crc==1 && len==255 && header==0 && iq==0);return call('P');
  }
  int16_t setRx(uint32_t timeout) { assert(timeout==0xffffff);return call('R'); }
};
struct Radio: SX1262 {
  uint32_t _activityAt=0;bool _headerSeen=false;
  SX1262ProfileSwitchState _profileSwitch{true};
  uint8_t _profileSwitchFeatures=defaultProfileSwitchFeatures();bool _rx_ps_rf_rx_disabled=false;uint32_t _profileFastResumes=0;
  bool _coldStandby=true;
  bool _tcxoWakePending=false;
  @METHODS@
};
void prime(Radio& r) {
  const bool cold=r._coldStandby;
  const bool wake=r._tcxoWakePending;
  r.trace.clear();assert(r.startReceive()==0);assert(r.trace==(wake ? "GUEVFQ":cold ? "GUFQ":"GSFQ"));
  assert(!r._coldStandby);
  assert(!r._profileSwitch.modulationValid); // full RX setup does not prime a tuple
  assert(r._profileSwitch.rxValid && r._profileSwitch.packetValid);r.trace.clear();
}
void fast(Radio& r) {
  r.beginProfileSwitch(true);assert(r.standby()==0);
  assert(r.trace==(MC_SX1262_FAST_FS ? "If" : "s"));r.trace.clear();
  r._profileSwitch.modulationResult(0,8,4,1,0);
  assert(r._profileSwitch.matchesModulation(8,4,1,0));
  assert(r.setPreambleLength(120)==0 && r.trace.empty());
  const bool unchanged = r._profileSwitch.packetValid && r._profileSwitch.packetPreamble==120;
  assert(r.startReceive()==0 && r.trace==(MC_SX1262_FAST_PACKET_CACHE && unchanged ? "CWR" : "CPWR"));
  assert(r.stagedMode==0 && r._profileSwitch.rxValid);
  assert(r._profileSwitch.modulationValid); // successful fast resume preserves it
  r.endProfileSwitch(true);assert(!r._profileSwitch.open);r.trace.clear();
}
int main() {
  Radio r;prime(r);fast(r);fast(r);
  // Deferring before standby changes no hardware and retains the RX context.
  r.beginProfileSwitch(true);r.endProfileSwitch(true);fast(r);
  // No shortcut is legal before a successful owned standby.
  r.beginProfileSwitch(true);assert(r.setPreambleLength(88)==0 && r.trace=="M");
  r.endProfileSwitch(true);r.trace.clear();
  // Ordinary standby, mode staging (TX/CAD), sleep, reset and RXPS revoke RX.
  for(int event=0;event<7;++event) {
    Radio x;prime(x);
    x._profileSwitch.modulationResult(0,8,4,1,0);
    switch(event) {
      case 0:x.standby();break;
      case 1:x.standby(uint8_t(0));break;
      case 2:x.stageMode(2,nullptr);break;
      case 3:x.sleep();break;
      case 4:x.sleep(false);break;
      case 5:x.reset();break;
      case 6:x.startReceiveDutyCycle(1000,1000);break;
    }
    assert(!x._profileSwitch.rxValid && !x._profileSwitch.modulationValid
        && !x._profileSwitch.packetValid);
    x.trace.clear();x.beginProfileSwitch(true);
    const bool cold=x._coldStandby;
    const bool wake=x._tcxoWakePending;
    assert(x.standby()==0 && x.trace==(wake ? "UEV":cold ? "U":"S"));x.endProfileSwitch(true);prime(x);fast(x);
  }
  for(int gate=0;gate<3;++gate) {
    Radio x;prime(x);
    if(gate==0) x.setProfileSwitchOptimization(false);
    if(gate==1) x.standbyXOSC=false;
    x.beginProfileSwitch(gate!=2);x.trace.clear();
    assert(x.standby()==0 && x.trace=="S");x.endProfileSwitch(true);
  }
  for(int setter=0;setter<5;++setter) {
    Radio x;prime(x);
    switch(setter) {
      case 0:x.setPreambleLength(120);break;
      case 1:x.setCRC(1);break;
      case 2:x.implicitHeader(16);break;
      case 3:x.explicitHeader();break;
      case 4:x.invertIQ(true);break;
    }
    assert(!x._profileSwitch.packetValid && x._profileSwitch.rxValid);
  }
  const char standbyFail = MC_SX1262_FAST_FS ? 'f' : 's';
  for(char fail:std::string(1,standbyFail)+"CPR") {
    Radio x;prime(x);x.beginProfileSwitch(true);x.fail=fail;
    if(fail==standbyFail) assert(x.standby()==-100);
    else { assert(x.standby()==0);if(fail=='P') x.setPreambleLength(120);assert(x.startReceive()==-100); }
    assert(x.profileSwitchFailed() && !x._profileSwitch.rxValid);
    assert(x.trace.back()==fail);x.endProfileSwitch(false);x.fail=0;prime(x);fast(x);
  }
  Radio x;prime(x);x.beginProfileSwitch(true);x.standby();
  // A modulation/frequency/packet apply failure must revoke the capability
  // before the wrapper rolls back with normal setup.
  x.endProfileSwitch(false);assert(!x._profileSwitch.rxValid);prime(x);fast(x);
  Radio sleeper;prime(sleeper);assert(sleeper.sleep()==0 && sleeper.trace=="Ul");
  prime(sleeper);sleeper.fail='U';assert(sleeper.sleep(true)==-100 && sleeper.trace=="U");
  assert(!sleeper._profileSwitch.rxValid && sleeper._coldStandby);
  Radio fault;prime(fault);fault.sleep();fault.trace.clear();fault.errors=4;
  assert(fault.standby()==-200 && fault.trace=="UE" && fault._tcxoWakePending);
  fault.errors=32;fault.trace.clear();assert(fault.standby()==0 && fault.trace=="UEV");
  assert(!fault._tcxoWakePending);
  Radio wrong;wrong.modem=0;assert(wrong.startReceive()==0 && !wrong._profileSwitch.rxValid);
  // Every supported feature is independently selectable. Unsupported request
  // bits are masked before ownership changes; setters issue no radio command.
  for(unsigned requested=0;requested<256;++requested) {
    Radio x;x.setProfileSwitchFeatures(uint8_t(requested));
    const uint8_t features=requested & x.profileSwitchCapabilities();
    assert(x.getProfileSwitchFeatures()==features && x.trace.empty());
    assert(x._profileSwitch.enabled==bool(features & mesh::RadioSwitchTuning::Warm));
    assert(!x._profileSwitch.rxValid && !x._profileSwitch.packetValid
        && !x._profileSwitch.modulationValid);
    assert(x.startReceive()==0);x.trace.clear();x.beginProfileSwitch(true);
    assert(x.standby()==0);
    const bool warm=features & mesh::RadioSwitchTuning::Warm;
    const bool fs=features & mesh::RadioSwitchTuning::Fs;
    assert(x.trace==(warm ? (fs ? "If":"s") : "S"));x.trace.clear();
    assert(x.startReceive()==0);
    const bool packet=features & mesh::RadioSwitchTuning::Packet;
    assert(x.trace==(warm ? (packet ? "CWR":"CPWR") : "GSF"));
    x.endProfileSwitch(true);x.trace.clear();
    x.setProfileSwitchFeatures(features);
    assert(x.trace.empty() && !x._profileSwitch.rxValid && !x._profileSwitch.packetValid);
  }
  Radio off;off.setProfileSwitchOptimization(false);assert(off.startReceive()==0);
  assert(off.trace=="GUF" && !off._profileSwitch.rxValid);
}
'''
        for fs, packet in ((0, 0), (1, 1)):
            with self.subTest(fs=fs, packet=packet):
                self.compile_run(harness.replace("@STATE@", state)
                                 .replace("@METHODS@", methods)
                                 .replace("@FS@", str(fs))
                                 .replace("@PACKET@", str(packet)))


if __name__ == "__main__":
    unittest.main()
