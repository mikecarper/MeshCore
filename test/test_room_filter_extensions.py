"""Run the complete production FULL-room rule engine over host I/O boundaries."""
from pathlib import Path
import os
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]

UTILS = r'''#pragma once
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>
namespace mesh {
inline std::vector<uint8_t> test_plaintext;
inline bool test_decrypt_ok=false;
struct RNG { virtual ~RNG() = default; virtual void random(uint8_t*, size_t) = 0; };
struct Utils {
  static void sha256(uint8_t* out, size_t size, const uint8_t*, size_t) { memset(out, 0, size); }
  static bool isHexChar(char c) { return (c>='0'&&c<='9')||(c>='a'&&c<='f')||(c>='A'&&c<='F'); }
  static unsigned nibble(char c) { return c<='9' ? c-'0' : (c|32)-'a'+10; }
  static bool fromHex(uint8_t* out, int size, const char* text) {
    if (strlen(text)!=size_t(size)*2) return false;
    for (int i=0;i<size;++i) {
      if (!isHexChar(text[i*2])||!isHexChar(text[i*2+1])) return false;
      out[i]=uint8_t(nibble(text[i*2])*16+nibble(text[i*2+1]));
    }
    return true;
  }
  static void toHex(char* out,const uint8_t* bytes,size_t size) {
    const char* digits="0123456789ABCDEF";
    for(size_t i=0;i<size;++i) {out[i*2]=digits[bytes[i]>>4];out[i*2+1]=digits[bytes[i]&15];}
    out[size*2]=0;
  }
  // Explicit crypto boundary. Tests supply the authenticated plaintext.
  static bool verifyMAC(const uint8_t*,const uint8_t*,int) {return test_decrypt_ok;}
  static int MACThenDecrypt(const uint8_t*,uint8_t* out,const uint8_t*,int) {
    if(!test_decrypt_ok)return 0;
    memcpy(out,test_plaintext.data(),test_plaintext.size());return int(test_plaintext.size());
  }
};
}
'''

BOUNDARIES = r'''#pragma once
#include <algorithm>
#include <cassert>
#include <cctype>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>
#include <Packet.h>
#include <Utils.h>
#define TXT_TYPE_PLAIN 0
class MemoryFS;
class File {
  MemoryFS* owner=nullptr;
  std::shared_ptr<std::vector<uint8_t>> bytes;
  size_t cursor=0;
public:
  File()=default;
  File(MemoryFS* fs,std::shared_ptr<std::vector<uint8_t>> data):owner(fs),bytes(data){}
  operator bool() const {return bool(bytes);}
  bool isDirectory() const {return false;}
  size_t size() const {return bytes ? bytes->size() : 0;}
  size_t available() const {return size()-cursor;}
  size_t read(uint8_t* out,size_t count) {
    count=std::min(count,available());
    if(count) memcpy(out,bytes->data()+cursor,count);
    cursor+=count;return count;
  }
  size_t write(const uint8_t*,size_t);
  void close() {bytes.reset();}
};
class MemoryFS {
public:
  std::map<std::string,std::shared_ptr<std::vector<uint8_t>>> files;
  std::set<std::string> faults;
  bool exists(const char* path) const {return files.count(path)!=0;}
  bool remove(const char* path) {return files.erase(path)!=0;}
  bool rename(const char* from,const char* to) {
    if(faults.count(std::string("rename:")+from+":"+to)||!exists(from)||exists(to))return false;
    files[to]=files[from];files.erase(from);return true;
  }
  File open(const char* path,const char* mode="r",bool=false) {
    if(faults.count(std::string("open:")+mode+":"+path))return {};
    if(mode[0]=='w')files[path]=std::make_shared<std::vector<uint8_t>>();
    return exists(path)?File(this,files[path]):File();
  }
};
inline size_t File::write(const uint8_t* data,size_t count) {
  if(!bytes)return 0;
  bytes->insert(bytes->end(),data,data+count);return count;
}
using FILESYSTEM=MemoryFS;
struct TransportKey {
  uint8_t key[16]{};
  bool isNull() const {for(auto byte:key)if(byte)return false;return true;}
  uint16_t calcTransportCode(const mesh::Packet*) const {return 0;}
};
#define REGION_DENY_FLOOD 1
struct RegionEntry {uint8_t flags=0;char name[32]{};bool isWildcard()const{return false;}};
struct RegionMap {
  static bool is_name_char(uint8_t c) {return std::isalnum(c)||c=='_'||c=='-';}
  RegionEntry* findByName(const char*) {return nullptr;}
  RegionEntry* findByNamePrefix(const char* name) {
    static RegionEntry entries[]={{0,"RDU"},{0,"SEA"}};
    for(auto& entry:entries) if(!strcmp(entry.name,name)) return &entry;
    return nullptr;
  }
  int getTransportKeysFor(const RegionEntry&,TransportKey*,int) {return 0;}
};
'''

PROGRAM = r'''
#include "FloodRuleEngine.h"
#include <helpers/ConfigPage.h>
#include <cstdio>
mesh::Packet::Packet():header(ROUTE_TYPE_FLOOD),payload_len(0),path_len(0),
    transport_codes{},path{},payload{},_rssi(0),_snr(0),tx_cr(0),flood_retry_policy(0){}
struct TestRng:mesh::RNG {
  uint32_t value=0;unsigned calls=0;
  void random(uint8_t* out,size_t size) override {assert(size==4);memcpy(out,&value,4);++calls;}
};
static MemoryFS disk;
static RegionMap regions;
static TestRng rng;
static FloodRuleEngine rules;
static char reply[160];
static constexpr uint32_t test_utc = 1785715200;
void command(const char* text,bool success=true) {
  assert(rules.handleCommand(text,reply,test_utc));
  assert((strncmp(reply,"Err",3)!=0)==success);
}
bool blocked(mesh::Packet& packet,uint32_t now=0,bool commit=false) {
  auto matches=rules.evaluate(&packet,false,true,nullptr);
  bool result=rules.shouldBlock(&packet,matches,now);
  if(!result&&commit)rules.commitRates(&packet,matches,now);
  return result;
}
uint8_t battery_percentage = UINT8_MAX;
void reboot() {
  rules.begin(&disk, &regions, &rng,
      [](const void* context) { return *static_cast<const uint8_t*>(context); }, &battery_percentage);
}
uint32_t seedFor(const mesh::Packet& packet,unsigned slot,unsigned wanted) {
  for(uint32_t seed=0;;++seed)
    if(FloodRuleExtensions::probabilityRoll(&packet,seed,slot,0)%100==wanted)return seed;
}
int main() {
  reboot();command("del fr all");
  command("set fr.1 type=grp_data appid=0x01D0 channel=meshmapper hops=3+ drop");
  command("set fr.2 grp_data c=meshmapper appid=0xD001 d");
  command("set fr.3 grp_data c=hash:1A appid=464 d",false);
  command("set fr.3 grp_txt c=meshmapper appid=464 d",false);
  reboot();
  command("get fr.1 appid");
  assert(!strcmp(reply,"> 0x01D0"));
  command("get fr.1");
  assert(strstr(reply,"c=meshmapper") && strstr(reply,"appid=0x01D0"));
  std::string restored=reply;
  command("del fr.1");
  command(restored.c_str());
  mesh::Packet data;
  data.header = (PAYLOAD_TYPE_GRP_DATA << PH_TYPE_SHIFT) | ROUTE_TYPE_FLOOD;
  data.payload_len = 35;
  mesh::test_plaintext = {0xd0,0x01,0x10,0x01};
  mesh::test_plaintext.resize(32);
  mesh::test_decrypt_ok=true;
  data.setPathHashSizeAndCount(1,2);
  assert(!blocked(data));
  // The verification hook can use a key without matching the rule's hops or app ID.
  assert(rules.verifyChannelMAC(&data));
  command("set fr.1 off");
  command("set fr.2 off");
  command("set fr.3 grp_data c=hash:00 d");
  assert(!rules.verifyChannelMAC(&data));
  command("del fr.3");
  command("set fr.1 on");
  command("set fr.2 on");
  ++data.payload[0];
  assert(!rules.verifyChannelMAC(&data));
  --data.payload[0];
  data.setPathHashSizeAndCount(1,3);
  assert(rules.evaluate(&data,false,true,nullptr)==1);
  assert(blocked(data));
  command("set fr.1 grp_data c=meshmapper appid=464 rate=1/min by=channel");
  reboot();
  assert(rules.verifyChannelMAC(&data));  // no rate quota consumed
  assert(!blocked(data,0,true) && blocked(data,1));
  mesh::test_plaintext[0]=0xd1;
  assert(!blocked(data,2));
  mesh::test_decrypt_ok=false;
  command("del fr all");
  command("set fr.1 type=advert battery=0-49 drop");
  reboot();
  mesh::Packet battery_packet;
  battery_packet.header = uint8_t(PAYLOAD_TYPE_ADVERT << 2) | ROUTE_TYPE_FLOOD;
  battery_packet.payload_len = 40;
  for (const uint8_t level : {0, 49, 50, 100, 255}) {
    battery_percentage = level;
    assert(blocked(battery_packet) == (level < 50));
  }
  command("get fr.1");
  assert(strstr(reply, "battery=0-49"));
  command("del fr all");
  command("set fr.1 any drop");
  assert(!rules.prepareFleetFilter(1,2));
  assert(rules.prepareFleetFilter(2,2));
  command("set fr.2 type=grp_txt hops=6+ drop");
  rules.endFleetCommand();
  reboot();
  assert(!rules.prepareFleetFilter(2,3));
  assert(rules.prepareFleetFilter(2,2));
  command("set fr.2 off");
  rules.endFleetCommand();
  reboot();
  assert(!rules.prepareFleetFilter(2,3));
  command("set fr.2 any drop");
  assert(!rules.prepareFleetFilter(2,2));
  command("del fr all");
  assert(!memcmp(disk.files.at("/flood_filter")->data(),"FPF7",4));
  mesh::Packet packet;packet.header=uint8_t(PAYLOAD_TYPE_ADVERT<<2)|ROUTE_TYPE_FLOOD;
  packet.payload_len=40;
  const uint32_t stable=FloodRuleExtensions::probabilityRoll(&packet,12345,3,0);
  packet.path[0]=0xAB;packet.setPathHashSizeAndCount(3,1);packet.transport_codes[0]=0x1234;
  packet.header=uint8_t(PAYLOAD_TYPE_ADVERT<<2)|ROUTE_TYPE_TRANSPORT_FLOOD;
  assert(stable==FloodRuleExtensions::probabilityRoll(&packet,12345,3,0));
  packet.header=uint8_t(PAYLOAD_TYPE_ADVERT<<2)|ROUTE_TYPE_FLOOD;
  assert(stable!=FloodRuleExtensions::probabilityRoll(&packet,12346,3,0));
  assert(stable!=FloodRuleExtensions::probabilityRoll(&packet,12345,4,0));
  assert(stable!=FloodRuleExtensions::probabilityRoll(&packet,12345,3,1));
  packet.payload[0]=1;assert(stable!=FloodRuleExtensions::probabilityRoll(&packet,12345,3,0));
  packet.payload[0]=0;
  command("set flood.rule.4 type=advert len=30-50 prob=25 drop");
  assert(!memcmp(disk.files.at("/flood_filter")->data(),"FPF8",4));
  rng.value=seedFor(packet,3,24);reboot();assert(blocked(packet));
  const unsigned draws=rng.calls;
  for(unsigned i=0;i<20;++i)assert(blocked(packet));
  assert(rng.calls==draws);
  rng.value=seedFor(packet,3,25);reboot();assert(!blocked(packet));
  packet.payload_len=29;assert(!blocked(packet));packet.payload_len=51;assert(!blocked(packet));
  packet.payload_len=40;rng.value=seedFor(packet,3,0);reboot();assert(blocked(packet));
  command("set fr.4 off");assert(!blocked(packet));reboot();assert(!blocked(packet));
  command("set fr.4 e=on");assert(blocked(packet));
  command("set fr.4 enabled=off");assert(!blocked(packet));
  command("get fr.4");assert(strstr(reply,"e=off"));
  command("set fr.4 enabled=on");assert(blocked(packet));
  command("set fr.5 any rt=d d");packet.header=uint8_t(PAYLOAD_TYPE_ACK<<2)|ROUTE_TYPE_DIRECT;
  assert(blocked(packet));packet.header=uint8_t(PAYLOAD_TYPE_ACK<<2)|ROUTE_TYPE_FLOOD;
  assert(!blocked(packet));
  command("set fr.5 any rt=d h=2+ d");packet.setPathHashSizeAndCount(1,3);
  packet.header=uint8_t(PAYLOAD_TYPE_ACK<<2)|ROUTE_TYPE_DIRECT;assert(!blocked(packet));
  command("set fr.5 any rt=d s=test",false);
  command("del fr all");
  packet.header=uint8_t(PAYLOAD_TYPE_ACK<<2)|ROUTE_TYPE_FLOOD;
  command("set fr.4 any pa=AABB>CCDD$ d");
  packet.setPathHashSizeAndCount(2,3);
  const uint8_t path[]={0,1,0xAA,0xBB,0xCC,0xDD};memcpy(packet.path,path,sizeof(path));
  assert(blocked(packet));packet.path[0]=0xAA;packet.path[1]=0xBB;
  packet.path[2]=0xCC;packet.path[3]=0xDD;packet.path[4]=0;packet.path[5]=1;
  assert(!blocked(packet));
  command("set fr.4 any pa=^AA>BB>CC>DD d");packet.setPathHashSizeAndCount(1,4);
  const uint8_t four[]={0xAA,0xBB,0xCC,0xDD};memcpy(packet.path,four,4);
  assert(blocked(packet));reboot();assert(blocked(packet));
  assert(!memcmp(disk.files.at("/flood_filter")->data(),"FPF8",4));
  command("get fr.4");assert(strstr(reply,"pa=^AA>BB>CC>DD"));
  command("set fr.4 any c=public n=\"^(Alice|Bob) Smith$\" x=\"^RX in place\" a");
  command("get fr.4 n");assert(!strcmp(reply,"> ^(Alice|Bob) Smith$"));
  command("get flood.rule.4 text");assert(!strcmp(reply,"> ^RX in place"));
  reboot();command("get fr.4 x");assert(!strcmp(reply,"> ^RX in place"));
  command("set fr.4 any c=hash:11 n=Alice d",false);
  command("set fr.4 any n=Alice d",false);
  command("set fr.4 any c=public n=\"unterminated d",false);
  command("get fr.4 n");assert(!strcmp(reply,"> ^(Alice|Bob) Smith$"));
  command("set fr.31 advert d");
  disk.faults.insert("open:w:/flood_filter.tmp");command("del fr all",false);
  command("get flood.rule.31");assert(strstr(reply,"advert"));
  command("set fr.31 off",false);command("get fr.31");assert(!strstr(reply,"e=off"));
  disk.faults.clear();command("del fr all");
  command("set fr.4 advert q=1");
  packet.header=uint8_t(PAYLOAD_TYPE_ADVERT<<2)|ROUTE_TYPE_FLOOD;
  assert(!blocked(packet,0,true));assert(blocked(packet,1));
  command("set fr.4 off");assert(!blocked(packet,2,true));
  command("set fr.4 on");assert(blocked(packet,3));
  assert(!blocked(packet,60000));
  command("del fr all");
  command("set flood.rule.4 type=advert name=^MDJ.$ pubkey=8f0e drop");
  reboot();
  command("get flood.rule.4 name");assert(!strcmp(reply,"> ^MDJ.$"));
  command("get flood.rule.4 pubkey");assert(!strcmp(reply,"> 8F0E"));
  command("get flood.rule.4");assert(strstr(reply,"name=")&&strstr(reply,"pubkey=8F0E"));
  command("set flood.rule.4 type=any name=MDJR drop",false);
  command("set flood.rule.4 type=advert pubkey=123 drop",false);
  packet.payload_len=105;packet.payload[0]=0x8F;packet.payload[1]=0x0E;
  packet.payload[100]=ADV_NAME_MASK|ADV_TYPE_CHAT;memcpy(packet.payload+101,"MDJR",4);
  assert(blocked(packet));packet.payload[0]=0;assert(!blocked(packet));
  packet.payload[0]=0x8F;packet.payload[101]='X';assert(!blocked(packet));
  command("del fr all");command("set fr.4 any l=0 d");
  packet.payload_len=0;assert(blocked(packet));packet.payload_len=1;assert(!blocked(packet));
  command("del fr all");command("set fr.4 any i=!r:RDU,SEA d");
  reboot();command("get fr.4");assert(strstr(reply,"i=!r:RDU,SEA"));
  assert(blocked(packet));
  packet.header=uint8_t(PAYLOAD_TYPE_ADVERT<<2)|ROUTE_TYPE_TRANSPORT_FLOOD;
  for(const char* name:{"RDU","SEA"}) {
    auto* region=regions.findByNamePrefix(name);
    assert(!rules.shouldBlock(&packet,rules.evaluate(&packet,false,true,region),0));
  }
  assert(rules.shouldBlock(&packet,rules.evaluate(&packet,false,false,nullptr),0));
  command("set fr.4 any i=r:RDU,SEA d");
  reboot();command("get fr.4");assert(strstr(reply,"i=r:RDU,SEA"));
  auto* rdu=regions.findByNamePrefix("RDU");
  assert(rules.shouldBlock(&packet,rules.evaluate(&packet,false,true,rdu),0));
  assert(!rules.shouldBlock(&packet,rules.evaluate(&packet,false,false,nullptr),0));
  command("del fr all");
  for(unsigned slot=1;slot<=31;++slot) {
    char text[256];
    snprintf(text,sizeof(text),"set fr.%u any c=public x=(a|a|a|a|a|a|a|a|a|a|a|a|a|a|a|a|a|a|a|a|a|a)*z q=1 s=test stop",slot);
    command(text);
  }
  packet.header=uint8_t(PAYLOAD_TYPE_GRP_TXT<<2)|ROUTE_TYPE_FLOOD;
  packet.payload_len=179;packet.payload[0]=0;
  mesh::test_plaintext.assign(176,'a');
  memset(mesh::test_plaintext.data(),0,5);
  memcpy(mesh::test_plaintext.data()+5,"U: ",3);
  mesh::test_decrypt_ok=true;
  const uint32_t exhausted=rules.evaluate(&packet,false,true,nullptr);
  assert(exhausted==(uint32_t(1)<<31));
  assert(rules.shouldBlock(&packet,exhausted,0));
  bool scope_set=false,fast_track=false;
  assert(!rules.applyScope(&packet,exhausted,scope_set,fast_track));
  assert(!scope_set&&!fast_track);
  rules.commitRates(&packet,exhausted,0);
  mesh::test_decrypt_ok=false;
  assert(!rules.handleCommand("get fridge",reply,test_utc));
  command("get fb",false);
  command("del fr all");
  command("set fr.1 any d");
  char config[157], scratch[160];
  mesh::config::Page page(config,1,scratch);
  page.finish(rules.exportConfigRules(page));
  assert(!strcmp(config, "C2.1.28.|1 any d"));
  uint32_t actions = 0;
  auto matches = rules.evaluate(&packet, false, true, nullptr, 0, &actions);
  assert(rules.shouldBlock(&packet, matches, 0, &actions));
  rules.recordActivity(test_utc, actions);
  rules.recordActivity(test_utc, 0);
  command("get fr.stats.1");
  assert(strstr(reply,"Mon 2 1 50.00%"));
  command("set fr.1 any rate=2/min");
  command("get fr.stats.1");
  assert(strstr(reply,"Mon 2 0 0.00%"));
  command("del fr all");
  command("set fr.1 req by=dst",false);
  command("set fr.1 req by=dst q=16",false);
  command("set fr.1 req by=dst q=1");
  command("set fr.2 type=req rate=1/min by=src");
  reboot();
  command("get fr.1");assert(!strcmp(reply,"set fr.1 0 by=dst q=1"));
  command("get fr.2");assert(!strcmp(reply,"set fr.2 0 by=src q=1"));
  auto saved=*disk.files.at("/flood_filter");
  packet.header=(PAYLOAD_TYPE_REQ<<PH_TYPE_SHIFT)|ROUTE_TYPE_FLOOD;
  packet.payload_len=20;
  packet.payload[0]=255; packet.payload[1]=1;
  assert(!blocked(packet,0,true));
  packet.payload[0]=128;assert(blocked(packet,1,true));  // source spent
  packet.payload[1]=127;assert(!blocked(packet,2,true)); // prior rejection spent no destination
  packet.payload[1]=2;assert(blocked(packet,3,true));   // destination spent
  packet.payload[0]=0;assert(!blocked(packet,4,true));  // prior rejection spent no source
  command("set fr.1 off");command("set fr.1 on");
  assert(saved==*disk.files.at("/flood_filter")); // live counters have no serialized bytes
  assert(blocked(packet,5));
  reboot();assert(!blocked(packet,6));
  command("set fr.3 grp_txt q=1 by=src",false);
  command("set fr.3 type=txt_msg route=flood rate=1/min by=dst");
  reboot();
  command("get fr.3");assert(strstr(reply,"set fr.3 2 ") && strstr(reply,"by=dst"));
  packet.header=(PAYLOAD_TYPE_TXT_MSG<<PH_TYPE_SHIFT)|ROUTE_TYPE_FLOOD;
  assert(!blocked(packet,7,true));
  ++packet.payload[1];assert(blocked(packet,8));
  packet.header=(PAYLOAD_TYPE_TXT_MSG<<PH_TYPE_SHIFT)|ROUTE_TYPE_DIRECT;
  assert(!blocked(packet,9));
  packet.header=(PAYLOAD_TYPE_GRP_TXT<<PH_TYPE_SHIFT)|ROUTE_TYPE_FLOOD;
  assert(!blocked(packet,10));
  command("set fr.4 any by=channel q=1");
  command("set fr.5 response by=pair q=1");
  command("set fr.6 anon_req by=src q=1");
  reboot();
  command("get fr.4");assert(strstr(reply,"by=channel"));
  command("get fr.5");assert(strstr(reply,"by=pair"));
  saved=*disk.files.at("/flood_filter");
  packet.payload[0]=240;
  packet.payload_len=19;
  assert(!blocked(packet,11,true));
  packet.header=(PAYLOAD_TYPE_GRP_DATA<<PH_TYPE_SHIFT)|ROUTE_TYPE_FLOOD;
  assert(blocked(packet,12));
  ++packet.payload[0];assert(!blocked(packet,13,true));
  packet.header=(PAYLOAD_TYPE_RESPONSE<<PH_TYPE_SHIFT)|ROUTE_TYPE_FLOOD;
  packet.payload_len=20;
  assert(!blocked(packet,14,true));assert(blocked(packet,15));
  ++packet.payload[1];assert(!blocked(packet,16,true));
  packet.header=(PAYLOAD_TYPE_ANON_REQ<<PH_TYPE_SHIFT)|ROUTE_TYPE_FLOOD;
  packet.payload_len=51;
  assert(!blocked(packet,17,true));assert(blocked(packet,18));
  command("set fr.5 off");command("set fr.5 on");
  assert(saved==*disk.files.at("/flood_filter"));
  reboot();assert(!blocked(packet,19));
  puts("FULL-room filter parser, persistence, route, path, probability and rollback passed");
}
'''


MESH_MAPPER = PROGRAM.split("int main() {", 1)[0] + r'''
#include <helpers/FloodFilterPolicy.h>
int main() {
  reboot();
  command("del fr all");
  command("set fr.1 any c=#wardriving d");
  command("set fr.2 grp_data c=meshmapper appid=0xD001 d");
  command("set fr.3 type=grp_data appid=0x01D0 channel=meshmapper hops=3+ drop");
  reboot();
  // E54D6EC4620BB2EB, original unscoped MeshMapper group payload.
  mesh::Packet p;
  p.header = (PAYLOAD_TYPE_GRP_DATA << PH_TYPE_SHIFT) | ROUTE_TYPE_FLOOD;
  p.payload_len = 35;
  assert(mesh::Utils::fromHex(p.payload, p.payload_len,
      "1A9654BA6DF1C5B44D67AB57A6ECC0A7AD9F95D5FCCBF8FB9F4163DBC58EE1DFC87E5E"));
  assert(rules.verifyChannelMAC(&p));
  for (int i : {1, 2}) {
    p.payload[p.payload_len - i] ^= 1;
    assert(!rules.verifyChannelMAC(&p));
    p.payload[p.payload_len - i] ^= 1;
  }
  assert(!blocked(p));
  p.setPathHashSizeAndCount(1,2);
  assert(!blocked(p));
  p.setPathHashSizeAndCount(1,3);
  assert(rules.evaluate(&p,false,true,nullptr)==4 && blocked(p));
  p.payload[1] ^= 1;
  assert(!blocked(p));
  p.payload[1] ^= 1;
  p.header = (PAYLOAD_TYPE_GRP_TXT << PH_TYPE_SHIFT) | ROUTE_TYPE_FLOOD;
  assert(!blocked(p));
  p.header = (PAYLOAD_TYPE_GRP_DATA << PH_TYPE_SHIFT) | ROUTE_TYPE_FLOOD;
  p.setPathHashSizeAndCount(1,0);
  command("set fr.4 grp_data c=301bb0cf9a1450c2e81c43cc66a75f93 appid=464 d");
  assert(rules.evaluate(&p,false,true,nullptr)==8);
  command("set fr.5 grp_data c=meshmapper appid=464 m=bc d");
  assert(rules.evaluate(&p,false,true,nullptr,FloodFilterPolicy::RULE_MODE_BRIDGE)==16);
  assert(rules.evaluate(&p,false,true,nullptr,FloodFilterPolicy::RULE_MODE_CROSS)==16);
}
'''


class RoomFilterExtensionTests(unittest.TestCase):
    def test_complete_production_engine(self):
        self.run_engine(PROGRAM)

    def test_meshmapper_packet_with_firmware_crypto(self):
        # Use the same library as the radios without downloading a board toolchain.
        library = next((p.parent for p in (ROOT / ".pio/libdeps").glob("*/Crypto/AES128.cpp")
                        if (p.parent / "AESCommon.cpp").is_file()), None)
        if not library:
            self.skipTest("rweather/Crypto is not cached in .pio/libdeps")
        self.run_engine(MESH_MAPPER, library)

    def run_engine(self, program, crypto=None):
        with tempfile.TemporaryDirectory(prefix="room-filter-extensions-") as directory:
            work = Path(directory)
            extra = []
            if crypto:
                extra = ["-I", str(crypto), str(ROOT / "src/Utils.cpp")]
                extra.extend(str(crypto / (name + ".cpp")) for name in
                             ("AESCommon", "AES128", "BlockCipher", "Cipher", "SHA256", "Hash", "Crypto"))
            else:
                (work / "Utils.h").write_text(UTILS)
            (work / "boundaries.h").write_text(BOUNDARIES)
            (work / "RoomServerFeatures.h").write_text("#define MESH_ENABLE_ROOM_FLOOD_RULE_ENGINE 1\n")
            header = (ROOT / "examples/simple_room_server/FloodRuleEngine.h").read_text()
            for include in ("Arduino.h", "Mesh.h", "helpers/IdentityStore.h", "helpers/RegionMap.h"):
                header = header.replace(f"#include <{include}>", "")
            (work / "FloodRuleEngine.h").write_text('#include "boundaries.h"\n' + header)
            (work / "FloodRuleEngine.cpp").write_text(
                (ROOT / "examples/simple_room_server/FloodRuleEngine.cpp").read_text())
            (work / "test.cpp").write_text(program)
            executable = work / ("test.exe" if os.name == "nt" else "test")
            sanitizer = [] if os.name == "nt" else [
                "-fsanitize=address,undefined", "-fno-sanitize-recover=all", "-fno-pie", "-no-pie"]
            built = subprocess.run(["g++", "-std=c++17", "-O1", "-g", "-Wall", "-Wextra",
                "-Wno-unused-variable", *sanitizer, "-I", str(work), "-I", str(ROOT / "src"),
                *extra, "-I", str(ROOT / "test/mocks"),
                str(work / "test.cpp"), str(work / "FloodRuleEngine.cpp"), "-o", str(executable)],
                capture_output=True, text=True, timeout=90)
            self.assertEqual(built.returncode, 0, built.stdout + built.stderr)
            run = subprocess.run([str(executable)], capture_output=True, text=True, timeout=20)
            self.assertEqual(run.returncode, 0, run.stdout + run.stderr)


if __name__ == "__main__":
    unittest.main()
