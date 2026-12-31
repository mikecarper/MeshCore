"""Exercise the SX1262 production startup, duty-cycle and CLI paths on a fake bus."""
import configparser
from pathlib import Path
import os
import subprocess
import tempfile
import unittest

from cpp_source import body

ROOT = Path(__file__).resolve().parents[1]
RADIO = ROOT / "src/helpers/radiolib"

SETTINGS = r'''
#pragma once
#include <stdint.h>
#include <string.h>
struct FILESYSTEM {
  uint8_t data[4] = {};
  uint8_t patch[4] = {};
  unsigned writes = 0;
  bool fail = false;
  uint8_t* record(const char* name) {
    if (!strcmp(name,"/agc_patch_v1")) return patch;
    assert(!strcmp(name,"/rx_tcxo_v1"));
    return data;
  }
};
namespace mesh {
struct AtomicFileWriter { enum class Outcome { Committed, NotCommitted }; };
namespace storage {
bool readFixedSettingsFile(FILESYSTEM* fs, const char* name, uint8_t* data, size_t n) {
  if (!fs || n!=4) return false;
  memcpy(data,fs->record(name),n);
  return true;
}
AtomicFileWriter::Outcome writeCheckedSettingsFile(FILESYSTEM* fs, const char* name, const uint8_t* data, size_t n) {
  if (fs->fail || n!=4) return AtomicFileWriter::Outcome::NotCommitted;
  memcpy(fs->record(name),data,n);
  ++fs->writes;
  return AtomicFileWriter::Outcome::Committed;
}
}}
'''

DRIVER = r'''
#include <cassert>
#include <helpers/radiolib/SX1262TcxoSettings.h>
#define RADIOLIB_ERR_NONE 0
#define RADIOLIB_ERR_SPI_CMD_TIMEOUT -705
#define RADIOLIB_ERR_SPI_CMD_INVALID -706
#define RADIOLIB_ERR_SPI_CMD_FAILED -707
#define RADIOLIB_SX126X_CMD_GET_DEVICE_ERRORS 23
#define RADIOLIB_SX126X_XOSC_START_ERR 32
#define RADIOLIB_SX126X_STANDBY_XOSC 1
#define RADIOLIB_SX126X_STANDBY_RC 0
#define RADIOLIB_SX126X_CALIBRATE_ALL 127
#define RADIOLIB_IRQ_RX_DEFAULT_FLAGS 1
#define RADIOLIB_IRQ_RX_DEFAULT_MASK 1
#define RADIOLIB_ASSERT(rc) if ((rc)!=0) return (rc)
using RadioLibIrqFlags_t = unsigned;
void delay(unsigned) {}
struct Module {
  enum { MODE_RX = 1 };
  int errors = 0, read_rc = 0, once = -1, corrupt = -1;
  int SPIreadStream(int cmd, uint8_t* data, unsigned n) {
    assert(cmd==23 && n==2);
    const uint16_t flags = once >= 0 ? once : corrupt >= 0 ? corrupt : errors;
    once = -1;
    data[0]=uint8_t(flags >> 8);
    data[1]=uint8_t(flags);
    return read_rc;
  }
  void setRfSwitchState(int) {}
};
struct SX1262 {
  Module bus, *mod=&bus;
  int probes=0, last_delay=0, write_rc=0, armed_delay=0, arm_rc=0;
  int probe_rc=0, arms=0;
  bool bad_start=false, stuck_flag=false;
  virtual int16_t standby() { return 0; }
  virtual int16_t standby(uint8_t mode) { return standby(mode,true); }
  int16_t standby(uint8_t mode,bool) {
    if (mode) { ++probes; if (bad_start) bus.errors |= 32; return probe_rc; }
    return 0;
  }
  float tcxoVoltage=1.8f;
  uint32_t tcxoDelay=5000;
  int16_t setTCXO(float v,uint32_t us) {
    assert(v>0);
    (void)standby(0); // RadioLib calls the driver's virtual standby here.
    tcxoDelay=us;
    if (write_rc) return write_rc;
    // RadioLib clears *all* latched device errors when it sees XOSC_START_ERR.
    if (!stuck_flag && (bus.errors & RADIOLIB_SX126X_XOSC_START_ERR)) bus.errors=0;
    last_delay=us;
    return 0;
  }
  int16_t calibrate(int) { return 0; }
  int16_t startReceiveDutyCycle(unsigned,unsigned,unsigned,unsigned) {
    assert(!mesh::tcxo::state().restore);
    ++arms;
    armed_delay=last_delay;
    return arm_rc;
  }
};
struct Driver : SX1262 {
  struct { void invalidate(){} } _profileSwitch;
  bool _coldStandby=false,_rx_ps_rf_rx_disabled=false,_headerSeen=false;
  unsigned _activityAt=0;
  int16_t standby() override { return standby(0); }
  int16_t standby(uint8_t mode) override {
    int16_t rc=SX1262::standby(mode);
    return rc ? rc : finishDutyClock();
  }
  @METHODS@
};
struct WioTrackerL1Radio : Driver {
  using CustomSX1262 = Driver;
  bool _standbyOk = false;
  @WIO_STANDBY@
};
struct Prefs {
  uint32_t rx_ps_rx_us=0,rx_ps_sleep_us=0;
  uint8_t rx_ps_level=8,sf=7,rx_ps_preamble=16;
  float bw=62.5;
};
static void checkClockFailures() {
  using namespace mesh::tcxo;
  auto& p=state();
  // The 1W PA guard must see failures from the common clock restore.
  {
    WioTrackerL1Radio d; p=Policy{};
    assert(!d.applyMeshCoreTcxoDelay() && !d.startReceiveDutyCycle(39657,15975));
    d.bus.errors=32;
    d.write_rc=RADIOLIB_ERR_SPI_CMD_TIMEOUT;
    assert(d.standby()==d.write_rc && !d._standbyOk && p.restore);
    d.write_rc=0;
    assert(!d.standby() && d._standbyOk && !p.restore && d.last_delay==6000);
    assert(!d.startReceiveDutyCycle(39657,15975) && p.checked && d.probes==3);
    assert(p.wakeFlags==1 && p.faults==0);
  }
  // A failed SPI command or failed error read is not an oscillator diagnosis.
  for (int fault : {0,1,2,3}) {
    Driver d; p=Policy{};
    assert(!d.applyMeshCoreTcxoDelay());
    if (fault==0) d.write_rc=RADIOLIB_ERR_SPI_CMD_TIMEOUT;
    if (fault==1) d.bus.read_rc=RADIOLIB_ERR_SPI_CMD_TIMEOUT;
    if (fault==2) d.probe_rc=RADIOLIB_ERR_SPI_CMD_INVALID;
    if (fault==3) d.probe_rc=RADIOLIB_ERR_SPI_CMD_FAILED;
    assert(d.startReceiveDutyCycle(39657,15975)!=0 && !d.arms);
    assert(!p.checked && !p.blocked && !p.faults);
    d.write_rc=d.bus.read_rc=d.probe_rc=0;
    assert(!d.standby(0) && d.last_delay==6000 && !p.restore);
    assert(!d.startReceiveDutyCycle(39657,15975) && p.checked && d.armed_delay==1600);
  }
  // GetDeviceErrors returns two bytes. A valid SPI status cannot vouch for
  // the payload. RFU bits make this sample invalid, even if bit 5 is high.
  for (int invalid : {0xffff,0x8020,0x00a0}) {
    Driver d; p=Policy{};
    assert(!d.applyMeshCoreTcxoDelay());
    d.bus.corrupt=invalid;
    assert(d.startReceiveDutyCycle(39657,15975)!=0 && !d.arms);
    assert(!p.checked && !p.blocked && !p.faults);
    d.bus.corrupt=-1;
    assert(!d.standby(0) && d.last_delay==6000);
    assert(!d.startReceiveDutyCycle(39657,15975));
    d.bus.corrupt=invalid;
    assert(d.standby(0)!=0 && p.restore && !p.blocked && !p.faults);
    d.bus.corrupt=-1;
    assert(!d.standby(0) && d.last_delay==6000 && !p.restore);
  }
  // A single corrupt sample during duty exit cannot permanently block RXPS.
  for (int transient : {0xffff,0x8020,0x20}) {
    Driver d; p=Policy{};
    assert(!d.applyMeshCoreTcxoDelay() && !d.startReceiveDutyCycle(39657,15975));
    d.bus.once=transient;
    if (d.standby(0)!=0) assert(p.restore && !d.standby(0));
    assert(!p.blocked && !p.faults && !p.restore && d.last_delay==6000);
  }
  // An SX1262 can report XOSC after every native wake, even at 6000 us.
  // Require a fresh probe on each rearm and count only confirmed failures.
  for (int us : {1600,2400,6000}) {
    Driver d; p=Policy{};
    assert(!d.applyMeshCoreTcxoDelay());
    p.admitted=us;
    d.bus.errors=32; // stale before the first arm
    for (int i=0;i<5;++i) {
      assert(!d.startReceiveDutyCycle(39657,15975) && p.checked);
      assert(d.armed_delay==us && d.probes==i+2);
      d.bus.errors=32;
      assert(!d.standby(0) && !p.checked && !p.blocked && !p.restore);
      assert(!p.faults && p.wakeFlags==unsigned(i+1) && d.last_delay==6000);
    }
    d.stuck_flag=true; d.bus.errors=32;
    assert(d.startReceiveDutyCycle(39657,15975)!=0 && d.arms==5 && d.probes==6);
    assert(!p.checked && !p.blocked && !p.faults);
    d.stuck_flag=false;
    assert(!d.standby(0) && !d.startReceiveDutyCycle(39657,15975) && p.checked);
  }
  // A retry's initial standby must finish a pending restore and recheck the
  // oscillator before arming. This time the controlled start really fails.
  {
    Driver d; p=Policy{};
    assert(!d.applyMeshCoreTcxoDelay() && !d.startReceiveDutyCycle(39657,15975));
    d.bus.read_rc=RADIOLIB_ERR_SPI_CMD_TIMEOUT;
    assert(d.standby(0)!=0 && p.restore && !p.blocked);
    d.bus.read_rc=0; d.bus.errors=32; d.bad_start=true;
    assert(d.startReceiveDutyCycle(39657,15975)!=0 && d.arms==1);
    assert(p.blocked && p.faults==1 && !p.checked && p.wakeFlags==1);
    assert(!d.standby(0) && d.last_delay==6000 && !p.restore);
  }
  // XOSC + PLL lock or PA ramp is valid, unlike reserved-bit corruption.
  // Calling setTCXO here would silently clear the other fault as well.
  for (int mixed : {0x60,0x120}) {
    Driver d; p=Policy{};
    assert(!d.applyMeshCoreTcxoDelay() && !d.startReceiveDutyCycle(39657,15975));
    d.bus.errors=mixed;
    assert(d.standby(0)!=0 && p.restore && d.bus.errors==mixed);
  }
  p=Policy{};
}
int main() {
  using namespace mesh::tcxo;
  checkClockFailures();
  auto& p=state();
  Driver d;
  FILESYSTEM fs;
  beginSettings(&fs);
  assert(d.applyMeshCoreTcxoDelay()==0 && d.last_delay==6000 && d.probes==1);
  assert(rxPowerSavingDefaultTransitionUs()==2600);
  auto arm=[&](){return d.startReceiveDutyCycle(39657,15975);};
  assert(arm()==0 && d.armed_delay==1600 && p.checked && d.probes==2);
  assert(d.standby(0)==0 && d.last_delay==6000 && !p.restore);
  assert(arm()==0 && d.probes==2);
  d.bus.errors=32;
  assert(d.standby(0)==0 && !p.blocked && p.wakeFlags==1 && d.last_delay==6000);
  d.bad_start=true;
  assert(arm()!=0 && p.blocked && p.faults==1);
  assert(d.standby(0)==0 && d.last_delay==6000 && !p.restore);
  d.bad_start=false;
  assert(d.applyMeshCoreTcxoDelay()==0 && p.blocked);
  assert(arm()!=0);
  assert(d.standby(0)==0);
  char reply[157];
  Prefs prefs;
  unsigned queued=0;
  auto command=[&](const char* cmd){
    return handleCommand(cmd,reply,sizeof(reply),prefs,[&](){++queued;});
  };
  assert(!command("get radio.rxps") && !command("set radio.rxps.tcxox 900"));
  assert(command("get radio.rxps.tcxo") && strstr(reply,"failed-continuous"));
  assert(strstr(reply,"faults=1,") && strstr(reply,"wake_flags=1 "));
  for (auto bad : {"799","6001","-1","1.6","800foo","99999999999",""})
    assert(!parseDelay(bad));
  fs.fail=true;
  assert(command("set radio.rxps.tcxo 800") && !queued && p.requested==1600);
  fs.fail=false;
  assert(command("set radio.rxps.tcxo 800") && queued==1 && p.pending);
  assert(p.admitted==1600 && p.requested==800 && p.blocked);
  assert(prefs.rx_ps_rx_us==39266 && prefs.rx_ps_sleep_us==15972);
  p.admit();
  assert(!p.blocked && !p.pending && p.activeTransitionUs()==1800);
  d.bad_start=true;
  assert(arm()!=0 && p.blocked && p.faults==2);
  assert(d.standby(0)==0 && d.last_delay==6000);
  d.bad_start=false;
  assert(command("set radio.rxps.tcxo 800"));
  p.admit();
  assert(arm()==0 && d.armed_delay==800);
  d.bus.read_rc=-7;
  assert(d.standby(0)==-7 && p.restore);
  d.bus.read_rc=0;
  d.write_rc=-8;
  assert(d.standby(0)==-8 && p.restore);
  d.write_rc=0;
  assert(d.standby(0)==0 && !p.restore && d.last_delay==6000);
  p=Policy{};
  beginSettings(&fs);
  assert(p.admitted==800);
  fs.data[1]^=1;
  beginSettings(&fs);
  assert(p.admitted==1600);
  // AGC is independent of TCXO presence, timing changes, and the RX queue.
#if MESH_RADIO_AUTO_FAMILY
  for (auto family : {mesh::LoRaRadioFamily::None, mesh::LoRaRadioFamily::SX1268,
                      mesh::LoRaRadioFamily::SX127x, mesh::LoRaRadioFamily::LR1121}) {
    mesh::autoLoRaRxPowerSavingFamily() = family;
    assert(command("set agc.patch off") && strstr(reply,"ERR"));
    assert(command("get agc.patch") && strstr(reply,"ERR"));
    assert(savedAgcPatch()==agcDefault);
  }
  mesh::autoLoRaRxPowerSavingFamily() = mesh::LoRaRadioFamily::SX126x;
#endif
  assert(!command("get agc") && !command("set agc.patchx 1"));
  assert(command("get agc.patch") && strstr(reply,"active=st saved=default default=st"));
  const unsigned previous=queued, writes=fs.writes;
  for (auto bad : {"set agc.patch","set agc.patch 3","set agc.patch -1",
                   "set agc.patch 1x","set agc.patch off extra","set agc.patch 01"})
    assert(command(bad) && strstr(reply,"ERR"));
  assert(fs.writes==writes);
  fs.fail=true;
  assert(command("set agc.patch legacy") && strstr(reply,"ERR"));
  fs.fail=false;
  assert(command("get agc.patch") && strstr(reply,"active=st saved=default"));
  assert(command("set agc.patch 1") && strstr(reply,"reboot required"));
  assert(command("set agc.patch legacy") && fs.writes==writes+1);
  assert(sx126xAgcPatchMode()==2 && p.admitted==1600);
  beginSettings(&fs);
  assert(sx126xAgcPatchMode()==1 && p.admitted==1600);
  assert(command("set agc.patch off") && strstr(reply,"active=legacy saved=off"));
  beginSettings(&fs);
  assert(sx126xAgcPatchMode()==0);
  p.initialize(false);
  assert(command("set agc.patch 0") && !strstr(reply,"reboot"));
  assert(command("set agc.patch on") && strstr(reply,"saved=st"));
  assert(command("set agc.patch 2") && command("set agc.patch st"));
  beginSettings(&fs);
  assert(sx126xAgcPatchMode()==2);
  assert(command("set agc.patch legacy"));
  assert(command("set agc.patch default") && !strstr(reply,"reboot"));
  beginSettings(&fs);
  assert(sx126xAgcPatchMode()==2 && savedAgcPatch()==agcDefault);
  assert(command("set agc.patch off"));
  fs.patch[0]^=1;
  beginSettings(&fs);
  assert(sx126xAgcPatchMode()==2 && savedAgcPatch()==agcDefault && queued==previous);
  d.tcxoVoltage=0;
  d.last_delay=0;
  assert(d.applyMeshCoreTcxoDelay()==0 && !p.present && d.last_delay==0);
  assert(rxPowerSavingDefaultTransitionUs()==1000);
  assert(command("set radio.rxps.tcxo 800") && strstr(reply,"unavailable"));
  assert(arm()==0 && !p.restore && d.last_delay==0);
  d.tcxoVoltage=1.8f;
  assert(d.applyMeshCoreTcxoDelay()==0);
  // Changing the TCXO delay must keep the explicit primary preamble.
  Prefs fast;
  fast.sf=5; fast.bw=250;
  assert(handleCommand("set radio.rxps.tcxo 1600",reply,sizeof(reply),fast,[](){},32));
  assert(fast.rx_ps_rx_us==4860 && fast.rx_ps_sleep_us==3054);
  prefs.rx_ps_level=0;
  assert(command("set radio.rxps.tcxo 6000") && prefs.rx_ps_rx_us==39266);
  p.admit();
  assert(arm()==0 && d.armed_delay==6000);
  assert(d.standby(0)==0 && command("set radio.rxps.tcxo default"));
  p.admit();
  assert(p.admitted==1600);
}
'''


class TcxoTests(unittest.TestCase):
    def test_explicit_sx1268_never_inherits_sx1262_clock_policy(self):
        source = """#include "helpers/radiolib/RXPowerSaving.h"
        #if MESH_SX1262_TCXO
        #error SX1268 should not select the SX1262 TCXO policy
        #endif
        """
        subprocess.run([os.environ.get("CXX", "g++"), "-std=c++11", "-E", "-x", "c++",
                        "-DMC_SX1262_NORMAL_TCXO_US=6000", "-DRADIO_CLASS=CustomSX1268",
                        "-DUSE_SX1262", "-I" + str(ROOT / "src"), "-"],
                       input=source, text=True, stdout=subprocess.DEVNULL, check=True, timeout=45)

    def test_startup_and_duty_cycle(self):
        config = configparser.ConfigParser(interpolation=None, inline_comment_prefixes=(";",))
        config.read(ROOT / "platformio.ini")
        common = config["arduino_base"]["build_flags"].splitlines()
        self.assertIn("-D MC_SX1262_NORMAL_TCXO_US=6000", common)
        source = (RADIO / "CustomSX1262.h").read_text()
        methods = "\n".join(body(source, "int16_t " + name + "(") for name in (
            "readClockErrors", "testClockStart", "prepareDutyClock", "finishDutyClock",
            "applyMeshCoreTcxoDelay", "startReceiveDutyCycle"))
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            (root / "helpers").mkdir()
            (root / "helpers/CheckedSettingsFile.h").write_text(SETTINGS)
            (root / "helpers/AtomicFileWriter.h").touch()
            cpp = root / "test.cpp"
            wio = (ROOT / "variants/wio-tracker-l1-1w/WioTrackerL1Radio.h").read_text()
            harness = DRIVER.replace("@METHODS@", methods).replace(
                "@WIO_STANDBY@", body(wio, "int16_t standby() override"))
            cpp.write_text("#include <initializer_list>\n" + harness)
            exe = root / "test"
            # The storage stub uses the nRF52 API. Exercise each way a board
            # can select the shared SX1262 clock policy independently of it.
            for radio in (
                ("-DRADIO_CLASS=CustomSX1262",),
                ("-DRADIO_CLASS=WioTrackerL1Radio", "-DUSE_SX1262"),
                ("-DUSE_SX1262",),
                ("-DRADIO_CLASS=UniversalLoRaRadio", "-DMESH_RADIO_AUTO_FAMILY=1"),
                ("-DRADIO_CLASS=UniversalLoRaRadio", "-DMESH_RADIO_AUTO_FAMILY=1",
                 "-DMESH_RADIO_AUTO_LR1121=1"),
            ):
                with self.subTest(radio=radio):
                    subprocess.run([os.environ.get("CXX", "g++"), "-std=c++11", "-Wall", "-Wextra",
                                    "-Werror", "-DNRF52_PLATFORM=1", "-DMC_SX1262_NORMAL_TCXO_US=6000",
                                    *radio, "-I" + str(root), "-I" + str(ROOT / "src"),
                                    str(cpp), "-o", str(exe)], check=True, timeout=45)
                    subprocess.run([str(exe)], check=True, timeout=10)


if __name__ == "__main__":
    unittest.main()
