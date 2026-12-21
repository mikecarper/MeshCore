"""Exercise the on-air config pages with the Companion's actual local decoder."""
from pathlib import Path
import os
import subprocess
import tempfile
import unittest

from test_replay_reset_integration import extract_braced
from test_flood_rule_extensions import UTILS

ROOT = Path(__file__).resolve().parents[1]
ROLE = ROOT / 'examples/companion_radio'

HARNESS = r'''
#include <cassert>
#include <string>
#include <vector>
#include <Utils.h>
#define MESH_ENABLE_EMERGENCY_POWER 1
#define MESH_ENABLE_BATTERY_FORWARDING 1
#include <helpers/BatteryForwarding.h>
#include <helpers/EmergencyPowerConfig.h>
#include <helpers/OperatingSchedule.h>
#include <helpers/GpsPowerPolicy.h>
#include <helpers/ConfigRules.h>
#include "CompanionTelemetryTerminal.h"
#define MESH_ENABLE_FLOOD_RULE_ENGINE 1
#define FLOOD_PACKET_FILTER_SCOPE_NAME_LEN 32
#define FLOOD_GROUP_MODERATION_NAME_LEN 32
#define FLOOD_PACKET_FILTER_PATH_PREFIX_BYTES_MAX 9
#define FLOOD_CHANNEL_KEY_PREFIX_LEN 8
#define MESH_ENABLE_BRIDGE_INGRESS 1
#define ESP32_PLATFORM 1
#define ESP_PLATFORM 1
#define ADMIN_PASSWORD "never export"
#define WITH_BRIDGE 1
#define WITH_MQTT_BRIDGE 1
#define WITH_RS232_BRIDGE 1
#define WITH_ESPNOW_BRIDGE 1
#define ENV_INCLUDE_GPS 1
#define NETWORK_PREFER_ETHERNET 1
#define MAX_MQTT_SLOTS 6
#define FLOOD_RETRY_BRIDGE_BUCKETS 6

namespace mesh::bridge {
constexpr unsigned MaxIngressRoutes=8;
bool healthy=true;
bool handleIngressCommand(const char* cmd, char* out, size_t) {
  if (!healthy) { strcpy(out,"Error: bridge routes invalid"); return true; }
  if (!strcmp(cmd,"get bridge.ingress")) strcpy(out,"> radio");
  else if (!strcmp(cmd,"get bridge.route.8")) strcpy(out,"> 8 udp:192.0.2.42:4404 radio2");
  else sprintf(out,"> %c off",cmd[strlen(cmd)-1]);
  return true;
}
}
namespace mesh::wifi {
constexpr uint8_t kWifiTxPowerAuto=0;
bool readStationTxPower(uint8_t& power) { power=0; return true; }
void formatTxPowerValue(uint8_t, char*, size_t) { assert(false); }
}
namespace mesh::esp32::voltage {
bool command(const char* cmd, char* out, size_t) {
  assert(!strncmp(cmd,"get pwrmgt.",11));
  strcpy(out,strstr(cmd,"bootlock") ? "> 3350 mV" : "> 3100 mV");
  return true;
}
}

struct CommonCLI {
  @ENTRY@;
  FloodPacketFilterEntry rows[63]{};
  bool ok = true;
  bool extras = false;
  struct Prefs {
    float freq=910.525;
    unsigned cpu_freq_mhz=10, gps_enabled=mesh::gps::Clock, battery_alert_enabled=1;
    unsigned powersaving_enabled=1, gps_sync_interval_hours=12;
    unsigned battery_alert_low_percent=25, battery_alert_critical_percent=10;
    const char* battery_alert_region="#East|West";
  } prefs, *_prefs=&prefs;
  struct Mqtt {
    char mqtt_slot_preset[6][24]={"custom","","","","","custom"};
    char mqtt_slot_host[6][64]={"mqtt.example.org","","","","","user:SECRET@broker"};
    uint16_t mqtt_slot_port[6]={8883,0,0,0,0,1883};
    const char* mqtt_slot_token="SECRET";
  } _mqtt_prefs;
  struct Profiles {
    bool handle(const char* cmd,char* out,size_t,bool remote,float*) {
      assert(remote);
      if (!strcmp(cmd,"get radio2")) strcpy(out,"> 915,62.5,7,6,rxtx");
      else if (!strcmp(cmd,"get radio2.cross")) strcpy(out,"> off");
      else { assert(!strcmp(cmd,"get radio2.timing")); strcpy(out,"> timing; switch=6ms"); }
      return true;
    }
  } _radio_profiles;
  CommonCLI* _sensors=this;
  bool getLocationProvider() { return true; }
  bool supportsAdvancedRetryConfig() { return true; }
  const char* getRole() { return "repeater"; }
  mesh::powerschedule::RelayDaylightState _relay_daylight;
  CommonCLI() {
    _relay_daylight.settings[mesh::powerschedule::FloodDaylight] = {-5,10,true};
    _relay_daylight.settings[mesh::powerschedule::Radio2Daylight] = {0,0,true,60};
  }
  mesh::batteryforward::Settings _battery_forward_settings;
  mesh::batteryforward::HopExceptions _forward_hops;
  unsigned batteryEmptyMv() { return 3000; }
  unsigned batteryFullMv() { return 4200; }
  bool appendConfigSettings(uint32_t, mesh::config::Page&, char*);
  const char* name = "Mercerwood";
  std::string regions = "* F\n PNW F\n";
  CommonCLI *_callbacks = this, *_board = this, *_region_map = this;
  const char* getFirmwareVer() { return "v1.19.0.2"; }
  const char* getBuildDate() { return "Dec 16 2026"; }
  const char* getManufacturerName() { return "Heltec V4.2"; }
  struct Region { const char* name = "#PNW"; } region;
  Region* getDefaultRegion() { return &region; }
  void exportTo(Stream& out) { out.print(regions.c_str()); }
  bool exportConfigRules(mesh::config::Page& out) {
    return ok && mesh::config::exportRules(out, rows, 63);
  }
  void handleConfigPage(uint32_t, const char*, char*);
  void handleGetCmd(uint32_t timestamp, char* cmd, char* out) {
    assert(timestamp == 77 && !strncmp(cmd, "get ", 4));
    const char* keys[] = {"name","lat","lon",nullptr,nullptr,"radio","tx","radio.rxgain",
      "radio.fem.rxgain","radio.rxps","agc.reset.interval","rxdelay","txdelay","direct.txdelay",
      "dutycycle","multi.acks","path.hash.mode","loop.detect","flood.max","flood.max.unscoped",
      "flood.max.advert","repeat","advert.interval","flood.advert.interval",nullptr,nullptr,
      "powersaving","adc.multiplier"};
    const char* values[] = {name,"47.58","-122.22","","","910.5250244,62.5,7,6","22","on",
      "on","off,12000,40000","0","0","0.5","0.5","100.0%","0","0","minimal","64","10","10",
      "on","30","24","","","max","4.900"};
    for (unsigned i=0;i<28;++i) if (keys[i] && !strcmp(keys[i],cmd+4)) {
      if (!ok && i==8) strcpy(out,"Error: unsupported");
      else sprintf(out,"> %s",values[i]);
      return;
    }
    assert(extras && !strstr(cmd,"secret") && !strstr(cmd,"pwd") && !strstr(cmd,"token")
           && !strstr(cmd,"password") && !strstr(cmd,"username"));
    if (!strncmp(cmd,"get flood.retry.bucket.",23))
      strcpy(out,cmd[23]=='6' ? "> abcdef" : "> none");
    else if (!strcmp(cmd,"get wifi.ssid")) strcpy(out,"> Home|West;~60|\\Test");
    else if (!strcmp(cmd,"get radio.watchdog")) strcpy(out,"> 30");
    else if (!strcmp(cmd,"get wifi.cli")) strcpy(out,"> on, waiting for WiFi client");
    else sprintf(out,"> %s-value",cmd+4);
  }
  std::string page(const char* query) {
    char out[161] = "7b|";
    out[160] = 'x';
    handleConfigPage(77,query,out+3);
    assert(out[160]=='x' && !memcmp(out,"7b|",3) && strlen(out)<=159);
    return out+3;
  }
};
@METHOD@
@EXTENDED@
@NAME@

std::string table(const std::string& frame, unsigned n) {
  mesh::CompanionTelemetryTerminal d;
  assert(!d.startConfig(frame.c_str(),n+1));
  assert(d.startConfig(frame.c_str(),n));
  std::string result;
  while(d.active()) {
    char out[156];
    size_t size = d.writeTablePage(out,sizeof(out));
    assert(size && size<=sizeof(out));
    result.append(out,size);
    result+='\n';
  }
  return result;
}

int main() {
  CommonCLI cli;
  for (auto bad : {"","0","-1","1a","1 2","1;reboot","9999","99999999999999"})
    assert(cli.page(bad).find("ERR")==0);
  auto& row=cli.rows[0];
  row.active=true;
  row.max_hops=63;
  row.min_hops=10;
  row.transport_modes=FloodFilterPolicy::RULE_MODE_RADIO;
  row.incoming_scope_kind=FloodFilterPolicy::RULE_IN_NONE;
  row.drop_on_match=true;
  cli.rows[1]=row;
  cli.rows[1].payload_type=5;
  auto last=cli.page("2");
  auto first=cli.page("1");
  assert(last==cli.page("2") && first==cli.page("1"));
  assert(first=="C2.1.0+|Mercerwood|47.58|-122.22|v1.19.0.2 (Build: Dec 16 2026)|Heltec V4.2|910.5250244,62.5,7,6|22|on|on|off,12000,40000|0|0|0.5|0.5|100.0%|0|0|minimal|64");
  assert(last=="C2.2.19.|10|10|on|30|24|* F; PNW F|#PNW|max|4.900|1 0 10+ i=n d;2 5 10+ i=n d");
  assert(cli.page("3").find("Err")==0);
  auto text=table(first,1)+table(last,2);
  assert(text.find("Config 1 (next: get config 2)\nname=Mercerwood\nlat=47.58\nlon=-122.22\n")==0);
  assert(text.find("radio=910.5250244,62.5,7,6\ntx=22\n")!=std::string::npos);
  assert(text.find("Config 2 (last)\nflood.max.unscoped=10\n")!=std::string::npos);
  assert(text.find("region=* F\nregion= PNW F\nregion.default=#PNW\npowersaving=max\nadc.multiplier=4.900\nfr=1 0 10+ i=n d\nfr=2 5 10+ i=n d\n")!=std::string::npos);

  assert(isValidName("Hill|West") && !isValidName("Hill:West"));
  cli.name="Hill|West";
  assert(cli.page("1").find("Hill\\|West|47.58")!=std::string::npos);
  assert(table(cli.page("1"),1).find("name=Hill|West\nlat=47.58")!=std::string::npos);
  cli.name="Hill||West;\\海";
  assert(table(cli.page("1"),1).find("name=Hill||West;\\海\nlat=47.58")!=std::string::npos);
  cli.regions="* F\n  East|West F\n   Bay\\South\n";
  cli.region.name="#East|West";
  strcpy(row.extra.text, "Hello|world;\\end");
  text=table(cli.page("1"),1)+table(cli.page("2"),2);
  assert(text.find("region=  East|West F\nregion=   Bay\\South\nregion.default=#East|West\npowersaving=max")
         !=std::string::npos);
  assert(text.find("x=\"Hello|world;\\\\end\"")!=std::string::npos);
  assert(text.find("\nfr=2 5 10+ i=n d\n")!=std::string::npos);
  row.incoming_scope_kind=FloodFilterPolicy::RULE_IN_REGION;
  strcpy(row.incoming_scope_name, "East|West");
  row.channel_key_len=16;
  strcpy(row.channel_name, "#Hill|Top");
  memset(row.extra.text,0,sizeof(row.extra.text));
  text=table(cli.page("2"),2);
  assert(text.find("fr=1 0 10+ c=#Hill|Top i=r:East|West d\nfr=2 5 10+ i=n d\n")!=std::string::npos);
  row.incoming_scope_kind=FloodFilterPolicy::RULE_IN_NONE;
  row.channel_key_len=0;
  // All settings use the same escaping, including future board names,
  // version strings and text that looks like a reply or another field.
  for (unsigned field=0;field<mesh::config::FieldCount;++field) {
    char raw[157], scratch[160];
    mesh::config::Page page(raw,2,scratch);
    page.add(0,std::string(148,'x').c_str());
    page.add(field,"|a||;\\|~C1.9.2+|Foo:bar");
    if (field+1<mesh::config::FieldCount) page.add(field+1,"next");
    page.add(mesh::config::Timing,std::string(148,'y').c_str());
    page.finish(true);
    std::string want=std::string(mesh::config::fields[field])+"=|a||;\\|~C1.9.2+|Foo:bar\n";
    assert(table(raw,2).find(want)!=std::string::npos);
  }
  for(unsigned length=137;length<=150;++length) {
    std::string body=std::string(length,'x')+"|;\\海|end";
    std::string joined;
    for(unsigned i=1;i<=2;++i) {
      char raw[157], scratch[160];
      mesh::config::Page page(raw,i,scratch);
      page.add(0,body.c_str());
      page.add(1,"47.58");
      page.add(2,std::string(148,'y').c_str());
      page.finish(true);
      std::string result=table(raw,i);
      for(auto line=result.find('\n')+1;line<result.size();) {
        const auto end=result.find('\n',line);
        if (!result.compare(line,4,"lat=")) break;
        auto start=result.find('=',line)+1;
        joined+=result.substr(start,end-start);
        line=end+1;
      }
    }
    assert(joined==body);
  }
  cli.regions="* F\n PNW F\n";
  cli.region.name="#PNW";
  cli.ok=false;
  assert(table(cli.page("1"),1).find("radio.fem.rxgain=-\n")!=std::string::npos);
  assert(cli.page("2").find("Err - incomplete")==0);
  cli.ok=true;
  cli.regions="* F\n";
  for(int i=0;i<32;++i) cli.regions+="  MyRegion"+std::to_string(i)+" F\n";
  cli.rows[1].active=false;
  cli.rows[62]=row;
  auto& longRow=cli.rows[62];
  memset(longRow.extra.sender,'a',63);
  memset(longRow.extra.text,'b',63);
  longRow.extra.disabled=1;
  strcpy(longRow.channel_name,"key:1234ABCD");
  longRow.channel_key_len=16;
  strcpy(reinterpret_cast<char*>(longRow.channel_secret),"PRIVATE");
  text.clear();
  std::string packed;
  for (unsigned i=1;i<20;++i) {
    auto value=cli.page(std::to_string(i).c_str());
    assert(value.find("PRIVATE")==std::string::npos);
    text+=table(value,i);
    auto pos=value.find_first_of("|~");
    assert(pos!=std::string::npos);
    bool more=value[pos-1]=='+';
    packed+=value.substr(pos+1);
    if(!more) break;
  }
  assert(text.find("region=  MyRegion31 F\n")!=std::string::npos);
  assert(text.find("fr=63 0 10+ c=key:1234ABCD")!=std::string::npos);
  assert(text.find("fr=2 ")==std::string::npos);
  char rule[640];
  assert(FloodRuleCLI::formatCompact(rule,sizeof(rule),63,longRow));
  assert(packed.find(rule+7)!=std::string::npos);
  assert(text.find("(last)")!=std::string::npos);
  for(auto bad: {"C2.1.0+|a~99|bad","C2.1.0+|a~42|bad","C2.1.0+|a~","C2.1.0+|a\\",
                 "C1.1.0+|\\", "C1.1.0+|a;b", "C1.1.0+|\\z","C1.1.0.|x",
                 "C1.1.0+|a\nb", "C1.1.29+|x", "C1.1.0+~x","aa|C1.1.0+|x"}) {
    mesh::CompanionTelemetryTerminal d;
    assert(!d.startConfig(bad,1));
  }
  cli.extras=true;
  cli._battery_forward_settings.enabled=mesh::batteryforward::Repeat;
  cli._battery_forward_settings.repeatBelow=30;
  cli._battery_forward_settings.repeatResumeAt=50;
  cli._forward_hops.repeat=0;
  for (bool many : {false,true}) {
    cli.regions="* F\n";
    cli.rows[0].active=cli.rows[62].active=many;
    if (many) for (unsigned i=1;i<8;++i) cli.rows[i]=longRow;
    text.clear();
    unsigned n=1;
    for (;n<=60;++n) {
      auto raw=cli.page(std::to_string(n).c_str());
      assert(raw==cli.page(std::to_string(n).c_str()));
      auto local=table(raw,n);
      text+=local;
      if (local.find("(last)")!=std::string::npos) break;
      assert(local.find("next: get config "+std::to_string(n+1)+")")!=std::string::npos);
    }
    assert(n<=60 && cli.page(std::to_string(n+1).c_str()).find("Err")==0);
    assert(text.find("SECRET")==std::string::npos);
    assert(text.find("repeat.battery=on,30,50")!=std::string::npos);
    assert(text.find("flood.battery=off,25,0")!=std::string::npos);
    assert(text.find("repeat.hops=0")!=std::string::npos);
    assert(text.find("flood.hops=off")!=std::string::npos);
    assert(text.find("flood.daylight=on,-5,10")!=std::string::npos);
    assert(text.find("radio2.daylight=on,0,0,below=60")!=std::string::npos);
    assert(text.find("radio2.cross=off")!=std::string::npos);
    assert(text.find("flood.retry.bucket=6 abcdef")!=std::string::npos);
    assert(text.find("cpu.freq=10")!=std::string::npos && text.find("gps=clock")!=std::string::npos);
    assert(text.find("gps.sync.interval=12")!=std::string::npos);
    assert(text.find("radio.watchdog=30")!=std::string::npos);
    assert(text.find("bridge.route=8 udp:192.0.2.42:4404 radio2")!=std::string::npos);
    assert(text.find("pwrmgt.cutoff=3100 mV")!=std::string::npos);
    assert(text.find("battery.alert.region=#East|West")!=std::string::npos);
    assert(text.find("mqtt.slot=1 custom mqtt.example.org 8883")!=std::string::npos);
    assert(text.find("wifi.ssid=Home|West;~60|\\Test")!=std::string::npos);
    assert(text.find("eth.mode=preferred,dhcp")!=std::string::npos);
    assert(text.find("wifi.tx=auto\n")!=std::string::npos && text.find("wifi.cli=on\n")!=std::string::npos);
    assert(text.find("radio2.timing=timing; switch=6ms")!=std::string::npos);
    if (many) assert(text.find("repeat.battery=")>text.find("Config 8 "));
    else assert(text.find("repeat.battery=")<text.find("Config 3 "));
  }
  mesh::bridge::healthy=false;
  assert(cli.page("99")=="Err - incomplete config");
}
'''


class ConfigPagesTest(unittest.TestCase):
    def test_admin_export_and_companion_decoder(self):
        source = (ROOT / "src/helpers/CommonCLI.cpp").read_text()
        header = (ROOT / "examples/simple_repeater/MyMesh.h").read_text()
        code = HARNESS.replace("@ENTRY@", extract_braced(header, "struct FloodPacketFilterEntry"))
        code = code.replace("@METHOD@", extract_braced(source, "void CommonCLI::handleConfigPage("))
        extended = extract_braced(source, "bool CommonCLI::appendConfigSettings(")
        code = code.replace("@EXTENDED@", extended.replace("{", "{ if (!extras) return true;", 1))
        code = code.replace("@NAME@", extract_braced(source, "static bool isValidName("))
        with tempfile.TemporaryDirectory() as work:
            folder = Path(work)
            (folder / "Utils.h").write_text(UTILS)
            cpp = folder / "config.cpp"
            cpp.write_text(code, encoding="utf-8")
            binary = folder / "config"
            flags = [] if os.name == "nt" else [
                "-fsanitize=address,undefined", "-fno-omit-frame-pointer", "-fno-pie", "-no-pie"]
            subprocess.run(["g++", "-std=c++17", "-O1", *flags,
                            "-I" + work, "-I" + str(ROOT / "test/mocks"),
                            "-I" + str(ROOT / "src"), "-I" + str(ROLE), str(cpp),
                            str(ROLE / "CompanionTelemetryTerminal.cpp"), "-o", str(binary)], check=True)
            subprocess.run([str(binary)], check=True, timeout=10)


if __name__ == "__main__":
    unittest.main()
