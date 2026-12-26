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
            'static uint16_t readInaRegister(', 'static uint8_t init_ina226(',
            'static uint8_t init_ina260(',
            'static uint8_t init_veml7700(', 'static void query_veml7700(',
            'static uint8_t init_ina219(', 'static void query_ina219(',
            'static bool query_ina219_voltage(', 'static uint8_t init_ina228(',
            'static void query_ina228(', 'static bool query_ina228_voltage('))
        code = r'''
#include <cassert>
#include <cmath>
#include <cstdint>
#include <initializer_list>
#include <limits>
using std::isfinite;
#include <helpers/sensors/I2CAddressClaimPolicy.h>
struct TwoWire {
  uint8_t addr=0, id_count=2, index=0, reg=0;
  int failures=0, begins=0;
  uint16_t manufacturer=0, die=0, ina228_manufacturer=0, config=0x399f;
  void begin(){++begins;}
  void beginTransmission(uint8_t a){addr=a; index=0;}
  int write(uint8_t r){assert(r==0xfe || r==0xff || r==0x3e || r==0x00);reg=r;return 1;}
  uint8_t endTransmission(bool stop){assert(!stop);return 0;}
  int requestFrom(uint8_t a,uint8_t size){assert(a==addr && size==2);if(failures>0){--failures;return 0;}return reg==0x00?2:id_count;}
  int read(){assert(index<2);const uint16_t v=reg==0xfe?manufacturer:reg==0xff?die:reg==0x3e?ina228_manufacturer:config;return index++==0 ? v>>8 : v&255;}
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
  inline static bool works=true; inline static int attempts=0; uint8_t addr; float volts;
  Fake219(uint8_t a):addr(a),volts(a==0x40?12:13){}
  bool begin(TwoWire*) { ++attempts; return works; }
  float getBusVoltage_V(){return volts;}
  float getCurrent_mA(){return 2000;}
  float getPower_mW(){return 10000;}
  bool success(){return works;}
};
using Adafruit_INA219 = Fake219;
Fake219 INA219(TELEM_INA219_ADDRESS);
#define TELEM_INA226_ADDRESS 0x40
#define TELEM_INA226_LAST_ADDRESS 0x4f
#define TELEM_INA226_MAX_AMP 0.8
#define TELEM_INA226_SHUNT_VALUE 0.1
struct Fake226 {
  uint8_t addr;
  Fake226(uint8_t a,TwoWire*):addr(a){}
  bool begin(){return true;}
  int setMaxCurrentShunt(double,double){return 0;}
} INA226(TELEM_INA226_ADDRESS,nullptr);
struct Fake260 {
  bool works=true;
  bool begin(uint8_t,TwoWire*){return works;}
} INA260;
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
 // Never initialize a positively identified TI monitor or SQ52201.
 for(uint16_t id:{0x5449,0x190f}) {
  wire.manufacturer=id;
  assert(init_ina219(&wire,0x40)==0 && wire.addr==0x40);
  assert(init_ina219(&wire,0x41)==0 && wire.addr==0x41);
 }
 assert(Fake219::attempts==0 && INA219.addr==0x40);
 // The INA228 has its manufacturer ID at another register.
 wire.manufacturer=0;wire.ina228_manufacturer=0x5449;
 for(uint8_t address:{0x40,0x41,0x45}) assert(init_ina219(&wire,address)==0);
 assert(Fake219::attempts==0 && INA219.addr==0x40);
 wire.ina228_manufacturer=0;
 // Past 0x41 the config register has to look like an INA219.
 wire.config=0x1234;
 assert(init_ina219(&wire,0x45)==0 && Fake219::attempts==0);
 for(uint16_t config:{0x399f,0x219f,0x019f}) {
  wire.config=config;assert(init_ina219(&wire,0x45)==1 && INA219.addr==0x45);
 }
 // A real INA219 lacks a manufacturer register. A short read is not an ID.
 wire.id_count=0;
 assert(init_ina219(&wire,0x41)==1);
 wire.id_count=2;
 // A phantom ACK reads as zeros. Other monitors have bit 14 of config set, so
 // they are left alone even if their ID can't be read.
 const int attempts=Fake219::attempts;
 for(uint16_t config:{0x0000,0x4127,0x6127,0x7127}) {
  wire.config=config;assert(init_ina219(&wire,0x40)==0 && init_ina219(&wire,0x41)==0);
 }
 assert(Fake219::attempts==attempts);
 // Two failed reads in a row don't hide a sensor or change what it is.
 wire.config=0x399f;wire.failures=2;assert(init_ina219(&wire,0x41)==1);
 wire.config=0x4127;wire.manufacturer=0x5449;wire.die=0x2260;
 wire.failures=2;assert(init_ina226(&wire,0x40)==1 && INA226.addr==0x40);
 // INA226 clones with another ID keep working at 0x44, but nothing else does.
 wire.manufacturer=0x1234;wire.die=0x5678;
 assert(init_ina226(&wire,0x40)==0 && init_ina226(&wire,0x44)==1 && INA226.addr==0x44);
 wire.config=0;assert(init_ina226(&wire,0x44)==0);
 // The INA260 driver can turn the bus off when its begin() fails.
 wire.manufacturer=0x5449;wire.die=0x2270;
 assert(init_ina260(&wire,0x40)==1 && wire.begins==0);
 INA260.works=false;assert(init_ina260(&wire,0x40)==0 && wire.begins==1);
 wire.manufacturer=0;wire.die=0;wire.config=0x399f;
 wire.manufacturer=0;
 query_ina219(2,0,lpp); assert(lpp.v==13 && lpp.a==2 && lpp.w==10);
 assert(query_ina219_voltage(0,volts) && volts==13);
 Fake219::works=false;
 assert(init_ina219(&wire,0x40)==0 && !query_ina219_voltage(0,volts));
 Fake219::works=true;assert(init_ina219(&wire,0x40)==1);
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
