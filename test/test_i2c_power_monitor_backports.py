"""Exercise current monitor probes and light sensor telemetry with simulated I2C."""
from pathlib import Path
import subprocess
import tempfile
import unittest

from cpp_source import body

ROOT = Path(__file__).resolve().parents[1]


class PowerMonitorBackportTests(unittest.TestCase):
    def test_alternate_address_failure_and_ina228_units(self):
        source = (ROOT / 'src/helpers/sensors/EnvironmentSensorManager.cpp').read_text()
        methods = '\n'.join(body(source, signature) for signature in (
            'static mesh::I2cRegisterProbeStatus readI2cRegister16(',
            'static uint8_t init_veml7700(', 'static void query_veml7700(',
            'static uint8_t init_ina219(', 'static void query_ina219(',
            'static bool query_ina219_voltage(', 'static uint8_t init_ina228(',
            'static void query_ina228(', 'static bool query_ina228_voltage('))
        code = r'''
#include <cassert>
#include <cmath>
#include <cstdint>
#include <limits>
using std::isfinite;
#include <helpers/sensors/I2CAddressClaimPolicy.h>
struct TwoWire {
  uint8_t addr=0, count=2, index=0;
  uint16_t manufacturer=0;
  void beginTransmission(uint8_t a){addr=a; index=0;}
  int write(uint8_t reg){assert(reg==0xfe);return 1;}
  uint8_t endTransmission(bool stop){assert(!stop);return 0;}
  int requestFrom(uint8_t a,uint8_t size){assert(a==addr && size==2);return count;}
  int read(){assert(index<2);return index++==0 ? manufacturer>>8 : manufacturer&255;}
};
enum { VEML_LUX_AUTO=1 };
struct FakeVeml {
  float lux=0;
  bool begin(TwoWire* wire){return wire!=nullptr;}
  float readLux(int mode){assert(mode==VEML_LUX_AUTO);return lux;}
} VEML7700;
#define TELEM_INA219_ADDRESS 0x40
#define TELEM_INA228_MAX_AMP 10.0
#define TELEM_INA228_SHUNT_VALUE 0.015
struct Fake219 {
  bool works=true; float volts; int attempts=0; bool begin(TwoWire*) { ++attempts; return works; }
  float getBusVoltage_V(){return volts;}
  float getCurrent_mA(){return 2000;}
  float getPower_mW(){return 10000;}
  bool success(){return works;}
};
using Adafruit_INA219 = Fake219;
Fake219 INA219{true,12},INA219_ALT{true,13};
Fake219* active_ina219=&INA219;
struct Fake228 {
  bool connected=true; unsigned manufacturer=0x5449,id=0x0228;
  int calibration=0,error=0; float volts=24;
  bool begin(){return connected;}
  unsigned getManufacturer(){return manufacturer;}
  unsigned getDieID(){return id;}
  int setMaxCurrentShunt(double amps,double shunt){assert(amps==10 && shunt==0.015);return calibration;}
  int getLastError(){return error;}
  float getBusVoltage(){return volts;}
  float getAmpere(){return 2;}
  float getWatt(){return 48;}
  double getKiloWattHour(){return 1.25;}
} INA228;
struct CayenneLPP {
  double v=0,a=0,w=0,kwh=0;
  int lux=-1;
  void addLuminosity(uint8_t ch,uint16_t value){assert(ch==5);lux=value;}
  void addVoltage(uint8_t,double x){v=x;}
  void addCurrent(uint8_t,double x){a=x;}
  void addPower(uint8_t,double x){w=x;}
  void addEnergy(uint8_t,double x){kwh=x;}
};
@METHODS@
int main(){
 TwoWire wire; CayenneLPP lpp;float volts=0;
 assert(init_veml7700(&wire,0x10)==1);
 VEML7700.lux=NAN; query_veml7700(5,0,lpp); assert(lpp.lux==-1);
 VEML7700.lux=-1; query_veml7700(5,0,lpp); assert(lpp.lux==0);
 VEML7700.lux=23.9f; query_veml7700(5,0,lpp); assert(lpp.lux==23);
 VEML7700.lux=70000; query_veml7700(5,0,lpp); assert(lpp.lux==65535);
 // Neither candidate may be initialized on a positively identified TI monitor.
 wire.manufacturer=0x5449;
 assert(init_ina219(&wire,0x40)==0 && wire.addr==0x40);
 assert(init_ina219(&wire,0x41)==0 && wire.addr==0x41);
 assert(INA219.attempts==0 && INA219_ALT.attempts==0 && active_ina219==&INA219);
 // A real INA219 lacks a manufacturer register. A short read is not an ID.
 wire.count=0;
 assert(init_ina219(&wire,0x41)==1);
 wire.count=2;
 wire.manufacturer=0;
 query_ina219(2,0,lpp); assert(lpp.v==13 && lpp.a==2 && lpp.w==10);
 assert(query_ina219_voltage(0,volts) && volts==13);
 INA219.works=false;
 assert(init_ina219(&wire,0x40)==0 && active_ina219==&INA219_ALT);
 assert(query_ina219_voltage(0,volts) && volts==13);
 INA219.works=true;assert(init_ina219(&wire,0x40)==1);
 assert(query_ina219_voltage(0,volts) && volts==12);
 INA219.volts=std::numeric_limits<float>::quiet_NaN();assert(!query_ina219_voltage(0,volts));
 assert(init_ina228(&wire,0x45)==1);
 query_ina228(3,0,lpp); assert(lpp.v==24 && lpp.a==2 && lpp.w==48 && lpp.kwh==1.25);
 assert(query_ina228_voltage(0,volts) && volts==24);
 INA228.error=1;assert(!query_ina228_voltage(0,volts) && init_ina228(&wire,0x45)==0);
 INA228.error=0;INA228.calibration=1;assert(init_ina228(&wire,0x45)==0);
 INA228.calibration=0;INA228.id=0x226;assert(init_ina228(&wire,0x45)==0);
 INA228.id=0x228;INA228.manufacturer=0;assert(init_ina228(&wire,0x45)==0);
 INA228.manufacturer=0x5449;INA228.connected=false;assert(init_ina228(&wire,0x45)==0);
}
'''.replace('@METHODS@', methods)
        with tempfile.TemporaryDirectory() as temporary:
            cpp, binary = Path(temporary)/'test.cpp', Path(temporary)/'test'
            cpp.write_text(code)
            compiled = subprocess.run(['g++', '-std=c++17', '-Wall', '-Wextra', '-Werror',
                            '-fsanitize=address,undefined', '-fno-pie', '-no-pie',
                            '-I', str(ROOT/'src'), str(cpp), '-o', str(binary)], capture_output=True, text=True)
            self.assertEqual(compiled.returncode, 0, compiled.stderr)
            ran = subprocess.run([str(binary)], capture_output=True, text=True)
            self.assertEqual(ran.returncode, 0, ran.stderr)


if __name__ == '__main__':
    unittest.main()
