"""Exercise the production LR2021 scan ownership and command selection."""
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

from test_lr2021_apply_transaction import method

ROOT = Path(__file__).resolve().parents[1]


class LR2021ScanReuseTests(unittest.TestCase):
    def test_scan_commands_and_failures(self):
        compiler = shutil.which("g++")
        if not compiler:
            self.skipTest("g++ unavailable")
        source = (ROOT / "src/helpers/radiolib/CustomLR2021.h").read_text()
        warm_scan = source[source.index("void setNextScanStandby("):]
        methods = "\n".join(method(warm_scan, signature).replace(" override", "") for signature in (
            "void setNextScanStandby(", "int16_t standby() override",
            "int16_t setScanModulation(", "int16_t resumeScanReceive("))
        code = r'''
#include <cassert>
#include <cstdint>
#define RADIOLIB_ERR_NONE 0
#define RADIOLIB_ERR_INVALID_SPREADING_FACTOR -10
#define RADIOLIB_ERR_INVALID_CODING_RATE -11
#define RADIOLIB_LR2021_REG_LORA_MODEM_TXRX_CFG0 0xF30A14
#define RADIOLIB_LR2021_IRQ_ALL 0xffffffffu
#define RADIOLIB_LR2021_RX_TIMEOUT_INF 0xffffffu
#define RADIOLIB_RADIO_MODE_RX 3
#define RADIOLIB_LR2021_STANDBY_XOSC 1
struct LR2021 {
  int cold=0, warm=0;
  int16_t standby(){++cold;return 0;}
  int16_t standby(uint8_t mode,bool wake){assert(mode==1&&!wake);++warm;return -14;}
};
struct Radio : LR2021 {
  uint8_t spreadingFactor=0, codingRate=0, stagedMode=0;
  uint32_t rxTimeout=0;
  bool _warm_scan_standby=false;
  int calls=0, fail=0;
  int16_t step(int n){++calls;assert(n==calls);return calls==fail?-705:0;}
  int16_t writeRegMemMask32(uint32_t addr,uint32_t mask,uint32_t v) {
    assert(addr==0xf30a14 && mask==(3u<<18) && !v); return step(1);
  }
  int16_t setBandwidth(float bw){assert(bw==250.f);return step(2);}
  int16_t clearRxFifo(){return step(1);}
  int16_t clearIrqState(uint32_t flags){assert(flags==0xffffffffu);return step(2);}
  int16_t launchMode(){assert(rxTimeout==0xffffffu && stagedMode==3);return step(3);}
  @METHODS@
};
int main(){
  Radio r;
  r.setNextScanStandby(true);
  assert(r.standby()==-14 && r.warm==1);
  assert(r.standby()==0 && r.cold==1);
  r.setNextScanStandby(true);r.setNextScanStandby(false);
  assert(r.standby()==0 && r.cold==2);
  assert(r.setScanModulation(250,4,5)==-10 && !r.calls);
  assert(r.setScanModulation(250,7,9)==-11 && !r.calls);
  for(int sf=5;sf<=12;++sf)for(int cr=4;cr<=8;++cr){
    Radio m;assert(!m.setScanModulation(250,sf,cr));
    assert(m.calls==2 && m.spreadingFactor==sf && m.codingRate==cr-4);
  }
  for(int f=0;f<=3;++f){
    Radio m;m.fail=f;
    assert(m.resumeScanReceive()==(f?-705:0));
    assert(m.calls==(f?f:3));
    if(f<3){
      Radio n;n.fail=f;
      assert(n.setScanModulation(250,7,5)==(f?-705:0));
      assert(n.calls==(f?f:2));
    }
  }
}
'''.replace("@METHODS@", methods)
        with tempfile.TemporaryDirectory(prefix="lr2021-scan-commands-") as temp:
            cpp = Path(temp) / "test.cpp"
            exe = Path(temp) / "test"
            cpp.write_text(code)
            subprocess.run([compiler, "-std=c++17", "-Wall", "-Wextra", "-Werror",
                            str(cpp), "-o", str(exe)], check=True)
            subprocess.run([str(exe)], check=True)

    def test_owned_scan_and_invalidation(self):
        compiler = shutil.which("g++")
        if not compiler:
            self.skipTest("g++ unavailable")
        source = (ROOT / "src/helpers/radiolib/CustomLR2021Wrapper.h").read_text()
        signatures = {
            "INVALIDATE": "void invalidateScanTuple(",
            "BEGIN": "void beginProfileRetune(",
            "END": "void endProfileRetune(",
            "MATCH": "bool scanTargetMatches(",
            "APPLY": "bool applyParams(",
            "SEND": "bool startSendRaw(",
            "CR": "bool setCodingRate(",
            "RX": "int startReceiveMode(",
        }
        snippets = {name: method(source, signature).replace(" override", "")
                    for name, signature in signatures.items()}
        code = r'''
#include <cassert>
#include <cstdint>
#include <initializer_list>
#include <vector>
#include <RadioProfiles.h>
#include <helpers/radiolib/LR2021Band.h>
#include <helpers/radiolib/LR2021ApplyStatus.h>
#define RADIOLIB_ERR_NONE 0
#define RADIOLIB_ERR_UNKNOWN -1
#define LORA_TX_POWER 5
#define RADIOLIB_LR2021_CAL_IMG_FREQ_TRIG_MHZ 20.0f
#define MESH_ENABLE_TX_BEACONS 0
#define MESH_ENABLE_MESHTEXT_WIRE 0
#define MESH_ENABLE_ETHERNET_WIRE 0
#define MESH_ENABLE_HOST_KISS 0
namespace mesh { int8_t clampLoRaTxPower(int8_t p,float) { return p; } }
struct PacketMillis { uint32_t preambleMillis, payloadMillis; };
enum Command { Frequency, Power, Sf, Bw, Cr, Preamble, Side, Standby, Receive, Modulation, Resume };
struct CustomLR2021 {
  std::vector<Command> trace;
  int fail=-1;
  float physicalFrequency=910.525f;
  int16_t run(Command c) {
    trace.push_back(c);
    if (int(c)==fail) { fail=-1; return -705; }
    return 0;
  }
  int16_t setFrequency(float f) {
    const int16_t result=run(Frequency);
    if (!result) physicalFrequency=f;
    return result;
  }
  float getFreqMHz() const { return physicalFrequency; }
  int16_t setOutputPower(int8_t) { return run(Power); }
  int16_t setSpreadingFactor(uint8_t) { return run(Sf); }
  int16_t setBandwidth(float) { return run(Bw); }
  uint8_t last_sf=0, last_cr=0;
  float last_bw=0;
  int16_t setScanModulation(float bw,uint8_t sf,uint8_t cr) {
    last_sf=sf;last_cr=cr;last_bw=bw;return run(Modulation);
  }
  int16_t resumeScanReceive() { return run(Resume); }
  int16_t setCodingRate(uint8_t) { return run(Cr); }
  int16_t setPreambleLength(uint16_t) { return run(Preamble); }
  void setPreambleMillis(uint32_t) {}
  void setMaxPayloadMillis(uint32_t) {}
  bool warm=false;
  void setNextScanStandby(bool enable) { warm=enable; }
  int16_t standby() { return run(Standby); }
  int16_t startReceive() { return run(Receive); }
};
struct Board { bool ready=true; bool prepareRadioFrequency(float) { return ready; } };
struct RadioLibWrapper { bool startSendRaw(const uint8_t*,int) { return true; } };
struct Wrapper : RadioLibWrapper {
  mesh::lr2021::ApplyStatus _apply_status;
  CustomLR2021 chip; CustomLR2021* _radio=&chip;
  Board board; Board* _board=&board;
  mesh::RadioProfiles _profiles;
  uint8_t _active_profile=0, _cur_sf=7, _cur_cr=5;
  float _cur_freq=910.525f, _cur_bw=62.5f;
  uint32_t _profile_generation=1;
  bool _params_valid=true,_profile_refresh_required=false,_profile_repair_required=false;
  bool _dbm_valid=true; int8_t _cur_dbm=5;
  bool _scan_tuple_owned=false,_scan_retune=false,_scan_tuple_applied=false;
  Wrapper() {
    _profiles.primary.freq=910.525f; _profiles.primary.bw=62.5f;
    _profiles.primary.sf=7; _profiles.primary.cr=5;
    _profiles.secondary.params=_profiles.primary;
    _profiles.secondary.params.freq=911.15f; _profiles.secondary.params.bw=250.f;
    _profiles.secondary.mode=mesh::RadioProfileMode::RxTx;
  }
  int16_t recordApply(mesh::lr2021::ApplyStatus::Stage s,int16_t c) { return _apply_status.record(s,c); }
  uint16_t preambleLengthForParams(uint8_t,float) { return 32; }
  bool applySideDetectorConfig(uint8_t,float) { return chip.run(Side)==0; }
  PacketMillis calcMaxPacketMillis(uint8_t,float,uint8_t,uint16_t) { return {44,440}; }
  float hardwareFrequencyMHz(float f) const { return f; }
  bool isCarrierWaveActive() const { return false; }
  @INVALIDATE@
  @BEGIN@
  @END@
  @MATCH@
  @APPLY@
  @SEND@
  @CR@
  @RX@
  bool hop(bool continuous=true, bool defer=false) {
    beginProfileRetune(continuous);
    if (defer) {
#if defined(MESH_TRACKER_X1)
      assert(chip.warm);
#endif
      endProfileRetune(true);
      assert(!chip.warm);
      return false;
    }
    const auto old=_profiles.params(_active_profile);
    const uint8_t old_profile=_active_profile;
    const auto p=_profiles.params(_active_profile^1);
    bool ok=applyParams(p.freq,p.bw,p.sf,p.cr);
    if (ok) {
      _cur_freq=p.freq;_cur_bw=p.bw;_cur_sf=p.sf;_cur_cr=p.cr;
      _active_profile^=1;_profile_generation=_profiles.generation[_active_profile];
      ok=startReceiveMode()==0;
    }
    endProfileRetune(ok);
    if (!ok) {
      // Mirror tuneProfile's rollback after apply or RX-restart failure. It
      // must use the full setter path even when the failed hop was optimized.
      _active_profile=old_profile;_profile_generation=_profiles.generation[old_profile];
      _cur_freq=old.freq;_cur_bw=old.bw;_cur_sf=old.sf;_cur_cr=old.cr;
      assert(applyParams(old.freq,old.bw,old.sf,old.cr));
      assert(startReceiveMode()==0);
    }
    return ok;
  }
  bool saw(Command c) const { for (auto x:chip.trace) if(x==c)return true; return false; }
};
int main() {
  Wrapper w;
#if (!defined(MESHNOLOGY_W12) && (!defined(MESH_LR2021_SCAN_REUSE) || !MESH_LR2021_SCAN_REUSE)) \
    || (defined(MESH_DISABLE_LR2021_SCAN_REUSE) && MESH_DISABLE_LR2021_SCAN_REUSE)
  // A different LR2021 board retains the full pre-existing retune path.
  assert(w.hop()); assert(w.saw(Sf)&&w.saw(Cr));
  w.chip.trace.clear(); assert(w.hop()); assert(w.saw(Sf)&&w.saw(Cr));
#else
  assert(w.hop()); assert(w.saw(Modulation)&&w.saw(Receive)&&!w.saw(Resume)); // first hop establishes ownership
  w.chip.trace.clear(); assert(w.hop());
  assert(!w.saw(Sf)&&!w.saw(Cr)&&w.saw(Bw)&&w.saw(Power)&&w.saw(Preamble)&&w.saw(Side));
  assert(w.saw(Resume)&&!w.saw(Standby)&&!w.saw(Receive));
  // A deferred BUSY hop neither modifies hardware nor discards known ownership.
  w.chip.trace.clear(); assert(!w.hop(true,true)); assert(w.chip.trace.empty());
  assert(w.hop()); assert(!w.saw(Sf)&&!w.saw(Cr));
  // A changed SF or CR commits all three modulation fields together.
  auto& next1=w._active_profile ? w._profiles.primary : w._profiles.secondary.params;
  next1.sf=8;
  w.chip.trace.clear(); assert(w.hop()); assert(w.saw(Modulation)&&!w.saw(Bw)&&w.saw(Resume));
  assert(w.chip.last_sf==8&&w.chip.last_cr==5&&w.chip.last_bw==next1.bw);
  // Change CR alone.
  auto& target=w._active_profile ? w._profiles.primary : w._profiles.secondary.params;
  target.sf=w._cur_sf;target.cr=7;
  w.chip.trace.clear(); assert(w.hop()); assert(w.saw(Modulation)&&!w.saw(Bw)&&w.saw(Resume));
  assert(w.chip.last_sf==8&&w.chip.last_cr==7&&w.chip.last_bw==target.bw);
  w._profiles.primary.cr=w._profiles.secondary.params.cr=7;
  // Packet TX, explicit CR, normal RX restart, and failed apply revoke reuse.
  uint8_t byte=0;w.startSendRaw(&byte,1);
  w.chip.trace.clear(); assert(w.hop()); assert(w.saw(Modulation)&&w.saw(Receive));
  assert(w.setCodingRate(5));
  w.chip.trace.clear();assert(w.hop());assert(w.saw(Modulation)&&w.saw(Receive));
  assert(w.startReceiveMode()==0);
  w.chip.trace.clear();assert(w.hop());assert(w.saw(Modulation)&&w.saw(Receive));
  w.chip.fail=Bw;w.chip.trace.clear();assert(!w.hop());assert(!w._scan_tuple_owned);
  assert(w.saw(Sf)&&w.saw(Cr)); // rollback did not reuse a partial tuple
  w.chip.fail=-1;w.chip.trace.clear();assert(w.hop());assert(w.saw(Modulation)&&w.saw(Receive));
  w.chip.fail=Resume;w.chip.trace.clear();assert(!w.hop());assert(!w._scan_tuple_owned);
  assert(w.saw(Sf)&&w.saw(Cr)); // failed RX restart restored the prior tuple fully
  w.chip.trace.clear();assert(w.hop());assert(w.saw(Modulation)&&w.saw(Receive));
  // A cold/forced refresh and a stale generation never reuse old state.
  w._profile_refresh_required=true;w.chip.trace.clear();assert(w.hop());assert(w.saw(Modulation)&&w.saw(Receive)&&!w.saw(Resume));
  w._profile_refresh_required=false;w.chip.trace.clear();assert(w.hop());assert(w.saw(Resume));
  ++w._profiles.generation[w._active_profile];w.chip.trace.clear();assert(w.hop());
  assert(w.saw(Sf)&&w.saw(Cr));
  Wrapper same;
  same._profiles.secondary.params.bw=same._profiles.primary.bw;
  assert(same.hop());same.chip.trace.clear();assert(same.hop());
  assert(same.saw(Frequency)&&same.saw(Resume)&&!same.saw(Bw)&&!same.saw(Modulation));
  same.chip.fail=Modulation;same.chip.trace.clear();same._profiles.secondary.params.sf=8;
  assert(!same.hop()&&!same._scan_tuple_owned&&same.saw(Sf)&&same.saw(Cr)&&same.saw(Receive));
  same.chip.fail=Receive;assert(!same.hop()&&!same._scan_tuple_owned);
  // Recalibration-size or LF/HF-crossing hops stay on the full path.
  Wrapper far;assert(far.hop());assert(far._scan_tuple_owned);
  far._profiles.primary.freq=far._cur_freq-20.f;
  far.chip.trace.clear();assert(far.hop());
  assert(far.saw(Sf)&&far.saw(Cr));
  Wrapper bands;assert(bands.hop());assert(bands._scan_tuple_owned);
  bands._profiles.primary.freq=2440.f;
  bands.chip.trace.clear();assert(bands.hop());
  assert(bands.saw(Sf)&&bands.saw(Cr));
  // An out-of-band chip change invalidates the wrapper's physical cache.
  Wrapper stale;assert(stale.hop());stale.chip.physicalFrequency+=1.f;
  stale.chip.trace.clear();assert(stale.hop());assert(stale.saw(Sf)&&stale.saw(Cr));
#endif
}
'''
        for name, snippet in snippets.items():
            code = code.replace("@" + name + "@", snippet)
        with tempfile.TemporaryDirectory(prefix="lr2021-scan-reuse-") as temp:
            cpp = Path(temp) / "test.cpp"
            exe = Path(temp) / "test"
            cpp.write_text(code)
            for flags in ([], ["-DMESHNOLOGY_W12=1"],
                          ["-DMESH_LR2021_SCAN_REUSE=1", "-DMESH_TRACKER_X1=1"],
                          ["-DMESH_TRACKER_X1=1"],
                          ["-DMESH_TRACKER_X1=1", "-DMESH_LR2021_SCAN_REUSE=1",
                           "-DMESH_DISABLE_LR2021_SCAN_REUSE=1"],
                          ["-DMESHNOLOGY_W12=1", "-DMESH_DISABLE_LR2021_SCAN_REUSE=1"]):
                with self.subTest(flags=flags):
                    build = subprocess.run([compiler, "-std=c++17", *flags,
                                            "-I", str(ROOT / "src"), str(cpp),
                                            "-o", str(exe)], capture_output=True, text=True)
                    self.assertEqual(build.returncode, 0, build.stdout + build.stderr)
                    run = subprocess.run([str(exe)], capture_output=True, text=True)
                    self.assertEqual(run.returncode, 0, run.stdout + run.stderr)

    def test_x1_opt_in_is_inherited_by_all_roles(self):
        variant = (ROOT / "variants/meshtracker_x1/platformio.ini").read_text()
        base = variant.split("[env:", 1)[0]
        self.assertIn("-D MESH_LR2021_SCAN_REUSE=1", base)
        self.assertIn("-D LR2021_TCXO_VOLTAGE=1.6f", base)


if __name__ == "__main__":
    unittest.main()
