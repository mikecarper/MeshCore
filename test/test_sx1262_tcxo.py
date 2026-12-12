"""Exercise the SX1262 production startup, duty-cycle and CLI paths on a fake bus."""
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
  bool fail = false;
};
namespace mesh {
struct AtomicFileWriter { enum class Outcome { Committed, NotCommitted }; };
namespace storage {
bool readFixedSettingsFile(FILESYSTEM* fs, const char*, uint8_t* data, size_t n) {
  if (!fs || n!=4) return false;
  memcpy(data,fs->data,n);
  return true;
}
AtomicFileWriter::Outcome writeCheckedSettingsFile(FILESYSTEM* fs, const char*, const uint8_t* data, size_t n) {
  if (fs->fail || n!=4) return AtomicFileWriter::Outcome::NotCommitted;
  memcpy(fs->data,data,n);
  return AtomicFileWriter::Outcome::Committed;
}
}}
'''

DRIVER = r'''
#include <cassert>
#include <helpers/radiolib/SX1262TcxoSettings.h>
#define RADIOLIB_ERR_NONE 0
#define RADIOLIB_ERR_SPI_CMD_FAILED -1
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
  int errors = 0, read_rc = 0;
  int SPIreadStream(int cmd, uint8_t* data, unsigned n) {
    assert(cmd==23 && n==2);
    data[1]=errors;
    return read_rc;
  }
  void setRfSwitchState(int) {}
};
struct SX1262 {
  Module bus, *mod=&bus;
  int probes=0, last_delay=0, write_rc=0, armed_delay=0, arm_rc=0;
  bool bad_start=false;
  int16_t standby(uint8_t mode,bool=false) {
    if (mode) { ++probes; if (bad_start) bus.errors |= 32; }
    return 0;
  }
  float tcxoVoltage=1.8f;
  uint32_t tcxoDelay=5000;
  int16_t setTCXO(float v,uint32_t us) {
    assert(v>0);
    tcxoDelay=us;
    if (write_rc) return write_rc;
    bus.errors=0;
    last_delay=us;
    return 0;
  }
  int16_t calibrate(int) { return 0; }
  int16_t startReceiveDutyCycle(unsigned,unsigned,unsigned,unsigned) {
    assert(!mesh::tcxo::state().restore);
    armed_delay=last_delay;
    return arm_rc;
  }
};
struct Driver : SX1262 {
  struct { void invalidate(){} } _profileSwitch;
  bool _coldStandby=false,_rx_ps_rf_rx_disabled=false,_headerSeen=false;
  unsigned _activityAt=0;
  int16_t standby(uint8_t mode) {
    int16_t rc=SX1262::standby(mode);
    return rc ? rc : finishDutyClock();
  }
  @METHODS@
};
struct Prefs {
  uint32_t rx_ps_rx_us=0,rx_ps_sleep_us=0;
  uint8_t rx_ps_level=8,sf=7,rx_ps_preamble=16;
  float bw=62.5;
};
int main() {
  using namespace mesh::tcxo;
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
  assert(d.standby(0)==0 && p.blocked && p.faults==1 && d.last_delay==6000);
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
  d.tcxoVoltage=0;
  d.last_delay=0;
  assert(d.applyMeshCoreTcxoDelay()==0 && !p.present && d.last_delay==0);
  assert(rxPowerSavingDefaultTransitionUs()==1000);
  assert(command("set radio.rxps.tcxo 800") && strstr(reply,"unavailable"));
  assert(arm()==0 && !p.restore && d.last_delay==0);
  d.tcxoVoltage=1.8f;
  assert(d.applyMeshCoreTcxoDelay()==0);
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
    def test_startup_and_duty_cycle(self):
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
            cpp.write_text("#include <initializer_list>\n" + DRIVER.replace("@METHODS@", methods))
            exe = root / "test"
            subprocess.run([os.environ.get("CXX", "g++"), "-std=c++11", "-Wall", "-Wextra",
                            "-Werror", "-DNRF52_PLATFORM=1", "-DMC_SX1262_NORMAL_TCXO_US=6000",
                            "-DRADIO_CLASS=CustomSX1262", "-I" + str(root), "-I" + str(ROOT / "src"),
                            str(cpp), "-o", str(exe)], check=True, timeout=45)
            subprocess.run([str(exe)], check=True, timeout=10)


if __name__ == "__main__":
    unittest.main()
