"""Exercise sensor identification and telemetry with simulated I2C."""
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
            'static mesh::I2cRegisterProbeStatus readSensorRegister(',
            'static mesh::I2cRegisterProbeStatus readI2cRegister16(',
            'static bool readInaRegister(', 'static bool matchesIna219Config(',
            'static bool hasInaManufacturerAt3E(',
            'static mesh::I2cIdentityProbeResult probeIna3221Identity(',
            'static uint8_t init_veml7700(', 'static void query_veml7700(',
            'static uint8_t init_ina260(', 'static uint8_t init_ina226(',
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
  uint8_t addr=0, count=2, id_count=2, index=0, reg=0;
  uint16_t manufacturer=0, ina228_manufacturer=0, config=0x399f, die=0, light=0;
  int fault_reg=-1, failures=0, zeros=0, begins=0;
  bool active=true;
  void begin(){++begins;active=true;}
  void beginTransmission(uint8_t a){assert(active);addr=a;index=0;}
  int write(uint8_t r){assert(r==0xfe || r==0x3e || r==0x00 || r==0xff || (r==7 && addr==0x10));reg=r;return 1;}
  uint8_t endTransmission(bool stop){assert(!stop);return 0;}
  int requestFrom(uint8_t a,uint8_t size){
    assert(a==addr && size==2);
    if(reg==fault_reg && failures>0){--failures;return 0;}
    return reg==0?count:id_count;
  }
  int read(){
    assert(index<2);
    if(reg==fault_reg && zeros>0){if(++index==2) --zeros;return 0;}
    const uint16_t v=reg==0xfe?manufacturer:reg==0x3e?ina228_manufacturer:reg==0xff?die:reg==7?light:config;
    return index++==0 ? v>>8 : v&255;
  }
};
#define INA3221_REG_MANUFACTURER_ID 0xfe
#define INA3221_REG_DIE_ID 0xff
#define INA3221_MANUFACTURER_ID 0x5449
#define INA3221_DIE_ID 0x3220
#ifdef TELEM_INA226_ADDRESS
#define TELEM_INA226_LAST_ADDRESS TELEM_INA226_ADDRESS
constexpr uint8_t clone_addr=TELEM_INA226_ADDRESS;
#else
#define TELEM_INA226_ADDRESS 0x40
#define TELEM_INA226_LAST_ADDRESS 0x4f
constexpr uint8_t clone_addr=0x44;
#endif
#define TELEM_INA226_MAX_AMP 10.0
#define TELEM_INA226_SHUNT_VALUE 0.1
struct Fake226 {
  inline static int attempts=0;
  uint8_t addr;
  Fake226(uint8_t a,TwoWire*):addr(a){}
  bool begin(){++attempts;return true;}
  void setMaxCurrentShunt(double,double){}
} INA226(0x40,nullptr);
struct Fake260 {
  int attempts=0;
  bool works=true;
  bool begin(uint8_t,TwoWire* wire){
    ++attempts;
    if(!works && !is_esp32) wire->active=false;
    return works;
  }
#ifdef ARDUINO_ARCH_ESP32
  static constexpr bool is_esp32=true;
#else
  static constexpr bool is_esp32=false;
#endif
} INA260;
enum { VEML_LUX_AUTO=1 };
struct FakeVeml {
  float lux=0; int attempts=0;
  bool begin(TwoWire* wire){++attempts;return wire!=nullptr;}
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
 for(uint16_t id:{0x0000,0xffff,0xc481,0x81d4}) {
  wire.light=id; assert(!init_veml7700(&wire,0x10));
 }
 assert(!VEML7700.attempts);
 wire.light=0x81c4; // bytes in bus order
 assert(init_veml7700(&wire,0x10)==1 && VEML7700.attempts==1);
 VEML7700.lux=NAN; query_veml7700(5,0,lpp); assert(lpp.lux==-1);
 VEML7700.lux=-1; query_veml7700(5,0,lpp); assert(lpp.lux==0);
 VEML7700.lux=23.9f; query_veml7700(5,0,lpp); assert(lpp.lux==23);
 VEML7700.lux=70000; query_veml7700(5,0,lpp); assert(lpp.lux==65535);
 // A mismatched die must not reach begin() even when the manufacturer matches.
 wire.manufacturer=0x5449;
 for(uint16_t die:{0x3220,0x2280,0x0000,0xffff}) {
  wire.die=die;
  assert(!init_ina226(&wire,0x40) && !init_ina260(&wire,0x40));
 }
 assert(Fake226::attempts==0 && INA260.attempts==0);
 wire.die=0x2261;assert(init_ina226(&wire,0x44) && !init_ina260(&wire,0x44));
 wire.die=0x2271;assert(!init_ina226(&wire,0x47) && init_ina260(&wire,0x47));
 wire.manufacturer=0x190f;wire.die=0;
 assert(init_ina226(&wire,0x42) && !init_ina260(&wire,0x42));
 assert(Fake226::attempts==2 && INA260.attempts==1);
 // WisBlock's u-blox path shares 0x42 with every one of these monitors.
 auto try_gps=[&](){return mesh::shouldProbeI2cGps(probeIna3221Identity(&wire,0x42));};
 wire.config=0; assert(!try_gps()); // SQ52201
 wire.manufacturer=0x5449; wire.die=0x3220; assert(!try_gps());
 wire.manufacturer=0; wire.ina228_manufacturer=0x5449; assert(!try_gps());
 wire.ina228_manufacturer=0; wire.config=0x399f; assert(!try_gps());
 wire.config=0; assert(try_gps());
 wire.id_count=1; assert(!try_gps());
 wire.id_count=2; wire.config=0x399f;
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
 // A different peripheral at an early address must not consume the driver
 // or receive the calibration writes intended for the real monitor.
 for(uint8_t address=0x40;address<=0x4f;++address) {
  for(uint16_t config:{0x1111,0x1234,0x4127,0x6127,0x7127,0x0000,0xffff}) {
   wire.config=config;assert(init_ina219(&wire,address)==0);
  }
 }
 assert(Fake219::attempts==0);
 wire.config=0x399f;
 for(uint8_t n:{0,1}) {
  wire.count=n;assert(init_ina219(&wire,0x40)==0 && Fake219::attempts==0);
 }
 wire.count=2;
 // Only the last device on this bus should receive INA219 calibration.
 for(uint8_t address:{0x40,0x41,0x42,0x45}) {
  wire.config=address==0x40?0x1111:0x399f;
  wire.ina228_manufacturer=address==0x41?0x5449:0;
  wire.manufacturer=address==0x42?0x5449:0;
  if(init_ina219(&wire,address)) break;
 }
 assert(Fake219::attempts==1 && INA219.addr==0x45);
 for(uint16_t config:{0x399f,0x219f,0x019f,0x3998}) {
  wire.config=config;assert(init_ina219(&wire,0x45)==1 && INA219.addr==0x45);
 }
 // A real INA219 lacks a manufacturer register. A short read is not an ID.
 wire.id_count=0;
 assert(init_ina219(&wire,0x41)==1);
 wire.id_count=2;
 // Recover from up to two failed or zeroed register reads, then stop.
 wire.config=0x399f;wire.fault_reg=0;wire.failures=2;
 assert(init_ina219(&wire,0x41)==1 && !wire.failures);
 wire.zeros=2;assert(init_ina219(&wire,0x41)==1 && !wire.zeros);
 wire.failures=4;assert(!init_ina219(&wire,0x40) && wire.failures==1);
 wire.failures=0;
 const int before=Fake219::attempts;
 wire.manufacturer=0x5449;wire.fault_reg=0xfe;wire.zeros=2;
 assert(!init_ina219(&wire,0x40));
 wire.manufacturer=0;wire.ina228_manufacturer=0x5449;wire.fault_reg=0x3e;wire.failures=2;
 assert(!init_ina219(&wire,0x41) && Fake219::attempts==before);
 wire.ina228_manufacturer=0;wire.manufacturer=0x5449;wire.die=0x2260;wire.config=0x4127;
 for(int reg:{0xfe,0xff}) {
  wire.fault_reg=reg;wire.failures=2;
  assert(init_ina226(&wire,0x40) && INA226.addr==0x40 && !wire.failures);
 }
 // A failed die read cannot qualify as an SQ52201 without a matching config.
 wire.manufacturer=0x190f;wire.die=0;wire.failures=3;wire.config=0;
 assert(!init_ina226(&wire,clone_addr) && !wire.failures);
 assert(init_ina226(&wire,clone_addr));
 // Only the selected address can accept a compatible clone with unknown or absent IDs.
 wire.config=0x4127;wire.die=0x5678;
 for(uint8_t addr=0x40;addr<=0x4f;++addr) {
  for(uint16_t manufacturer:{0x1234,0x5449}) {
   wire.manufacturer=manufacturer;
   assert(init_ina226(&wire,addr)==(addr==clone_addr));
  }
  wire.id_count=0;
  assert(init_ina226(&wire,addr)==(addr==clone_addr));
  wire.id_count=2;
 }
 for(int reg:{0xfe,0xff}) {
  wire.fault_reg=reg;wire.failures=3;
  assert(init_ina226(&wire,clone_addr) && !wire.failures);
 }
 const int clone_attempts=Fake226::attempts;
 wire.id_count=0;wire.config=0x399f;assert(!init_ina226(&wire,clone_addr));
 wire.config=0x4127;wire.count=0;assert(!init_ina226(&wire,clone_addr));
 wire.count=2;wire.id_count=2;wire.ina228_manufacturer=0x5449;
 assert(!init_ina226(&wire,clone_addr));
 wire.ina228_manufacturer=0;wire.manufacturer=0x5449;wire.fault_reg=0xfe;
 // A known conflicting die still wins when its manufacturer read fails.
 for(uint16_t die:{0x3220,0x1050,0x2271,0x2270}) {
  wire.die=die;
  assert(!init_ina226(&wire,clone_addr));
  wire.failures=3;assert(!init_ina226(&wire,clone_addr) && !wire.failures);
 }
 assert(Fake226::attempts==clone_attempts);
 // A failed driver begin may disable the bus. The next device must be usable.
 wire.failures=2;assert(init_ina260(&wire,0x40) && !wire.begins && !wire.failures);
 INA260.works=false;
 assert(!init_ina260(&wire,0x40) && wire.begins==(Fake260::is_esp32?0:1));
 wire.die=0x2261;assert(init_ina226(&wire,0x44));
 wire.config=0x399f;wire.die=0;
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
        self.run_fixture(code)
        self.run_fixture(code, '-DTELEM_INA226_ADDRESS=0x40')
        self.run_fixture(code, '-DTELEM_INA226_ADDRESS=0x46', '-DARDUINO_ARCH_ESP32')

    def test_shared_addresses_require_sensor_identity_before_begin(self):
        source = (ROOT / 'src/helpers/sensors/EnvironmentSensorManager.cpp').read_text()
        methods = '\n'.join(body(source, signature) for signature in (
            'static mesh::I2cRegisterProbeStatus readSensorRegister(',
            'static bool matchesSensorId(', 'static uint8_t init_ahtx0(', 'static uint8_t init_bme680(',
            'static uint8_t init_bme680_bsec(', 'static uint8_t init_vl53l0x(',
            'static uint8_t init_mlx90614('))
        self.run_fixture(r'''
#include <cassert>
#include <cstdint>
#include <initializer_list>
#include <helpers/sensors/I2CAddressClaimPolicy.h>
struct TwoWire {
  uint8_t addr=0, reg=0, error=0, index=0, count=1;
  int data[3]={0,0,0}, polls=0;
  void beginTransmission(uint8_t a){addr=a; index=0;}
  int write(uint8_t r){reg=r;return 1;}
  uint8_t endTransmission(bool stop){assert(!stop);return error;}
  int requestFrom(uint8_t a,uint8_t size){
    if(a==0x38){assert(size==1);++polls; index=0;return count;}
    assert(a==addr && size==(a==0x5a?3:1));
    assert(reg==(a==0x5a?0x2e:a==0x29?0xc0:0xd0));
    return count;
  }
  int read(){assert(index<count);return data[index++];}
};
struct Driver {
  int calls=0;
  template<class... Args> bool begin(Args...){++calls; return true;}
} BME680, VL53L0X, MLX90614, AHTX0;
void delay(int){}
#define AHTX0_STATUS_BUSY 0x80
#define MLX90614_ADDR 0x2e
enum { BME68X_OK, BSEC_OK, BSEC_SAMPLE_RATE_LP };
enum bsec_virtual_sensor_t {BSEC_OUTPUT_IAQ, BSEC_OUTPUT_SENSOR_HEAT_COMPENSATED_TEMPERATURE,
  BSEC_OUTPUT_SENSOR_HEAT_COMPENSATED_HUMIDITY, BSEC_OUTPUT_RAW_PRESSURE,
  BSEC_OUTPUT_STABILIZATION_STATUS, BSEC_OUTPUT_RUN_IN_STATUS};
struct FakeBsec : Driver {
  int bme68xStatus=BME68X_OK, bsecStatus=BSEC_OK;
  void setConfig(int){}
  void updateSubscription(bsec_virtual_sensor_t*,int,int){}
} bsec_iaq;
int bsec_config_iaq=0;
bool bsec_active=false;
void bsec_load_state(){}
@METHODS@
int main(){
  TwoWire w;
  w.data[0]=0xff;
  assert(!init_ahtx0(&w,0x38) && !AHTX0.calls && w.polls==6);
  w.data[0]=0x18;
  assert(init_ahtx0(&w,0x38)==1 && AHTX0.calls==1);
  for(uint8_t address:{0x76,0x77}){
    for(int id:{0x55,0x58,0x60,0xff,-1}) { // BMP085, BMP280, BME280 and read failures
      w.data[0]=id;
      assert(!init_bme680(&w,address) && !init_bme680_bsec(&w,address));
    }
  }
  assert(!BME680.calls && !bsec_iaq.calls);
  w.data[0]=0x61;
  assert(init_bme680(&w,0x76)==1 && init_bme680_bsec(&w,0x77)==1 && bsec_active);
  w.data[0]=0;assert(!init_vl53l0x(&w,0x29));
  w.data[0]=0xee;w.error=2;assert(!init_vl53l0x(&w,0x29));
  w.error=0;w.count=0;assert(!init_vl53l0x(&w,0x29) && !VL53L0X.calls);
  w.count=1;assert(init_vl53l0x(&w,0x29)==1);
  // EEPROM address read, SMBus frame B4 2E B5 5A 00 has PEC E0.
  w.count=3;w.data[0]=0;assert(!init_mlx90614(&w,0x5a));
  w.data[0]=0x5b;w.data[2]=0xf5;assert(!init_mlx90614(&w,0x5a)); // valid PEC, wrong address
  w.data[0]=0x5a;assert(!init_mlx90614(&w,0x5a)); // corrupt PEC
  w.data[2]=0xe0;w.count=2;assert(!init_mlx90614(&w,0x5a) && !MLX90614.calls);
  w.count=3;assert(init_mlx90614(&w,0x5a)==2 && MLX90614.calls==1);
}
'''.replace('@METHODS@', methods))

    def test_soil_sensor_verifies_selected_address_before_calibration(self):
        source = (ROOT / 'src/helpers/sensors/RAK12035_SoilMoisture.cpp').read_text()
        methods = '\n'.join(body(source, signature) for signature in (
            'bool RAK12035_SoilMoisture::begin(',
            'uint8_t RAK12035_SoilMoisture::get_sensor_version(',
            'uint8_t RAK12035_SoilMoisture::get_I2C_address(',
            'bool RAK12035_SoilMoisture::query_sensor('))
        self.run_fixture(r'''
#include <cassert>
#include <cstdint>
#define MESH_DEBUG_PRINTLN(...) ((void)0)
#define ENABLE_RAK12035_CALIBRATION 1
#define SOILMOISTURESENSOR_GET_I2C_ADDR 2
#define SOILMOISTURESENSOR_GET_VERSION 4
struct RAK12035_SoilMoisture {
  int* _i2c=nullptr;
  uint8_t _addr=0x20, expected=0x20, version=1, reported=0;
  int writes=0, versions=0;
  bool fail_second=false;
  bool begin(uint8_t);
  uint8_t get_sensor_version();
  uint8_t get_I2C_address();
  bool query_sensor();
  bool read_rak12035(uint8_t cmd,uint8_t* data,uint8_t size){
    assert(size==1 && _addr==expected);
    if(cmd==4 && fail_second && ++versions==2) return false;
    *data=cmd==4?version:reported;
    return true;
  }
  void set_humidity_full(uint16_t){++writes;}
  void set_humidity_zero(uint16_t){++writes;}
};
@METHODS@
int main(){
  RAK12035_SoilMoisture sensor;
  assert(!sensor.begin(0x20));
  int bus=1;
  sensor._i2c=&bus;
  assert(!sensor.begin(0x20)); // unrelated chip with a plausible version byte
  sensor.reported=0x20;
  sensor.fail_second=true;
  assert(!sensor.begin(0x20));
  sensor.fail_second=false;
  sensor.version=0xff;assert(!sensor.begin(0x20));
  sensor.version=1;sensor.expected=0x21;
  assert(!sensor.begin(0x21) && !sensor.writes);
  sensor.reported=0x21;
  assert(sensor.begin(0x21) && sensor.writes==2);
}
'''.replace('@METHODS@', methods))

    def run_fixture(self, code, *defines):
        with tempfile.TemporaryDirectory() as temporary:
            cpp, binary = Path(temporary)/'test.cpp', Path(temporary)/'test'
            cpp.write_text(code)
            compiled = subprocess.run(['g++', '-std=c++17', '-Wall', '-Wextra', '-Werror', *defines,
                            '-fsanitize=address,undefined', '-fno-pie', '-no-pie',
                            '-I', str(ROOT/'src'), str(cpp), '-o', str(binary)], capture_output=True, text=True)
            self.assertEqual(compiled.returncode, 0, compiled.stderr)
            ran = subprocess.run([str(binary)], capture_output=True, text=True)
            self.assertEqual(ran.returncode, 0, ran.stderr)


if __name__ == '__main__':
    unittest.main()
