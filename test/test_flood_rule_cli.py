"""Exercise the production repeater setter and packet-rule evaluation together."""
from pathlib import Path
import os
import subprocess
import tempfile
import unittest

from test_flood_rule_extensions import UTILS
from test_replay_reset_integration import extract_braced

ROOT = Path(__file__).resolve().parents[1]
PRELUDE = r'''
#include <algorithm>
#include <cassert>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#include <Utils.h>
#include <helpers/FloodRuleCLI.h>
#include <helpers/FloodRuleActivity.h>
#include <helpers/RegionNameUtils.h>
#define MESH_ENABLE_FLOOD_RULE_ENGINE 1
#define FLOOD_PACKET_FILTER_SCOPE_NAME_LEN 32
#define FLOOD_GROUP_MODERATION_NAME_LEN 32
#define FLOOD_CHANNEL_KEY_PREFIX_LEN 8
#define FLOOD_PACKET_FILTER_PATH_PREFIX_BYTES_MAX 9
#define FLOOD_PACKET_FILTER_ANY_TYPE 255
#define FLOOD_PACKET_FILTER_MAX_HOPS 63
#define FLOOD_PACKET_FILTER_SLOTS 63
#define FLOOD_GROUP_MODERATION_RATE_UNLIMITED 65535
#define REGION_DENY_FLOOD 1
#undef MESH_DEBUG_PRINTLN
#define MESH_DEBUG_PRINTLN(...) do { if (false) printf(__VA_ARGS__); } while (0)
static const char FLOOD_PACKET_FILTER_USAGE[]="Err - usage";
static const char FLOOD_PACKET_FILTER_DUPLICATE[]="Err - duplicate";
mesh::Packet::Packet() : header(0), payload_len(0), path_len(0), transport_codes{}, path{}, payload{},
    _rssi(0), _snr(0), tx_cr(0), flood_retry_policy(0) {}
static std::vector<uint8_t> decrypted;
static bool authentic = true;
static unsigned decrypts;
int mesh::Utils::MACThenDecrypt(const uint8_t* secret, uint8_t* out, const uint8_t*, int) {
  ++decrypts;
  if (!authentic || secret[0]!=0x42)return 0;
  assert(decrypted.size()<=MAX_PACKET_PAYLOAD);
  memcpy(out,decrypted.data(),decrypted.size());return int(decrypted.size());
}
struct RegionEntry { const char* name="Town"; uint8_t flags=0; bool isWildcard()const{return false;} };
struct TransportKey { bool isNull()const{return true;} uint16_t calcTransportCode(const mesh::Packet*)const{return 0;} };
struct RegionMap {
  static bool is_name_char(uint8_t c){return std::isalnum(c)||c=='_'||c=='-';}
  RegionEntry* findByNamePrefix(const char* name) {
    static RegionEntry entries[] = {{"#RDU"}, {"SEA"}, {"PDX"}, {"LongerRegionNameAlpha"}, {"LongerRegionNameBravo"}};
    for (auto& entry : entries)
      if (RegionNameUtils::equivalent(name, entry.name)) return &entry;
    return nullptr;
  }
  int getTransportKeysFor(const RegionEntry&,TransportKey*,unsigned){return 0;}
};
void StrHelper::strzcpy(char* out,const char* in,size_t size){if(size)snprintf(out,size,"%s",in);}
void StrHelper::strncpy(char* out,const char* in,size_t size){if(size)snprintf(out,size,"%s",in);}
static void deriveFloodFilterScopeKey(const char*,TransportKey&){}
// Channel cryptography/resolution is separately exercised. The setter still
// performs every production key-vs-hash and content/routing compatibility gate.
static bool parseFloodRuleChannel(const char* text,uint8_t* secret,uint8_t& key_len,
                                 uint8_t* prefix,char* name,size_t capacity) {
  memset(secret,0,PUB_KEY_SIZE);memset(prefix,0,FLOOD_CHANNEL_KEY_PREFIX_LEN);
  uint8_t hash;
  if(FloodFilterPolicy::parseChannelHashMatcher(text,hash)){
    key_len=1;secret[0]=hash;prefix[0]=hash;snprintf(name,capacity,"hash:%02X",hash);return true;
  }
  if (strcmp(text, "#weather") && strcmp(text, "public") && strcmp(text, "#bot")
      && strcmp(text, "#hamradio")) return false;
  if (strcmp(text, "#bot") == 0) prefix[0] = 0x12;
  if (strcmp(text, "#hamradio") == 0) prefix[0] = secret[1] = 0x13;
  key_len=16;secret[0]=0x42;snprintf(name,capacity,"%s",text);return true;
}
#define MESH_ENABLE_FLEET_CONTROL 1
class MyMesh {
public:
  uint8_t fleet_filter_owner_ = 0;
@ENTRY@;
  FloodPacketFilterEntry rows[63]{};
  FloodPacketFilterEntry* flood_packet_filters=rows;
  uint8_t flood_packet_filter_slots=63,flood_channel_data_rule_slot=255;
  uint32_t flood_filter_probability_seed=0x12345678;
  struct Clock { uint32_t now=0; uint32_t getMillis() const { return now; } } clock, *_ms=&clock;
  mesh::flood_activity::Week<63, uint64_t> flood_rule_activity;
  RegionMap region_map;
  struct {
    uint8_t percentage = UINT8_MAX;
    uint8_t forwardingBatteryPercent() const { return percentage; }
  } _cli;
  bool save_ok=true;
  unsigned saves=0;
  void setFloodPacketFilter(const char*,char*,bool require_explicit_action=false);
  bool saveFloodPacketFilters(){++saves;return save_ok;}
  void formatFloodPacketFilterDetail(int,char* out,size_t size,bool=false)const{snprintf(out,size,"> saved");}
  bool isAnyTempRadioActive()const{return false;}
  bool floodPacketFilterBlacklistMatches(const mesh::Packet*)const{return false;}
  bool floodPacketFilterFieldsMatch(const FloodPacketFilterEntry&,const mesh::Packet*,bool,uint16_t,bool,const RegionEntry*,uint8_t)const;
  bool resolveFloodPacketFilterTargetRegion(const char*,TransportKey&,const char*&){return false;}
  uint64_t applyFloodPacketFilterStop(uint64_t,uint64_t*);
  uint64_t evaluateFloodPacketFilterMatches(const mesh::Packet*,bool,const RegionEntry*,uint8_t,uint64_t* = nullptr);
  int nextFloodPacketFilterMatch(uint64_t,uint64_t) const;
  bool shouldBlockFloodPacketForward(const mesh::Packet*,uint64_t,uint64_t*) const;
  void commitFloodPacketFilterRates(const mesh::Packet*,uint64_t);
};
'''
SCENARIOS = r'''
static void set(MyMesh& mesh,const char* args,bool expected=true,bool strict=true){
  struct Reply {uint8_t before[8];char text[160];uint8_t after[8];} reply;
  memset(&reply,0xa5,sizeof(reply));
  mesh.setFloodPacketFilter(args,reply.text,strict);
  if (strncmp(reply.text,expected?"OK":"Err",expected?2:3))
    fprintf(stderr, "%s -> %s\n", args, reply.text);
  assert(!strncmp(reply.text,expected?"OK":"Err",expected?2:3));
  for(uint8_t byte:reply.before)assert(byte==0xa5);
  for(uint8_t byte:reply.after)assert(byte==0xa5);
}
static void plain(const std::string& text){
  decrypted.assign(5,0);decrypted.insert(decrypted.end(),text.begin(),text.end());decrypted.push_back(0);
}
static void groupApplicationIds(){
  MyMesh mesh;
  for (const char* bad : {
      ".1 grp_data appid=464 drop", ".1 grp_data c=* appid=464 d",
      ".1 grp_data c=hash:1A appid=464 d", ".1 any c=public appid=464 d",
      ".1 grp_txt c=public appid=464 d", ".1 grp_data c=public appid=464 sender=Alice d",
      ".1 grp_data c=public appid=0 appid=464 d", ".1 grp_data c=public appid= d",
      ".1 grp_data c=public appid=-1 d", ".1 grp_data c=public appid=65536 d",
      ".1 grp_data c=public appid=0x d", ".1 grp_data c=public appid=0x10000 d",
      ".1 grp_data c=public appid=0x1g d", ".1 grp_data c=public appid=464x d"})
    set(mesh,bad,false);
  assert(!mesh.saves);
  set(mesh," type=grp_data channel=public appid=0xD001 drop");
  set(mesh," type=grp_data channel=public appid=464 drop");
  set(mesh," type=grp_data channel=public appid=0x01d0 drop"); // same row
  set(mesh," type=grp_data channel=public drop");
  set(mesh," type=grp_data channel=public appid=0 drop");
  assert(!mesh.rows[4].active);
  mesh::Packet packet;
  packet.header = ROUTE_TYPE_FLOOD | (PAYLOAD_TYPE_GRP_DATA << PH_TYPE_SHIFT);
  packet.payload_len = 35;
  auto matches = [&]() {
    decrypts = 0;
    auto mask = mesh.evaluateFloodPacketFilterMatches(&packet,true,nullptr,0);
    assert(decrypts == 1);
    return mask;
  };
  decrypted = {0xd0, 0x01, 1, 1};
  assert(matches() == (2 | 4)); // first ID mismatch must not poison the cache
  decrypted = {1, 0xd0, 0};
  assert(matches() == (1 | 4));
  decrypted = {0, 0, 0};
  assert(matches() == (4 | 8));
  decrypted = {0xd0, 1}; // short header
  assert(matches() == 4);
  decrypted = {0xd0, 1, 2, 1}; // length exceeds available data
  assert(matches() == 4);
  authentic = false;
  assert(matches() == 0);
  authentic = true;
}
static void subscriptionOwnership(){
  MyMesh mesh;
  mesh.save_ok=true;
  auto allowed=[&](int row,int owner){
    return FloodRuleExtensions::allowFleetRow(mesh.rows,63,row,owner);
  };
  assert(!allowed(0,2)&&!allowed(64,2)&&!allowed(1,0)&&!allowed(1,5));
  set(mesh,".1 any drop");
  assert(!allowed(1,2)&&allowed(2,2));
  mesh.fleet_filter_owner_=2;
  set(mesh,".2 type=grp_txt hops=6+ drop");
  assert(mesh.rows[1].extra.fleet_owner==2&&allowed(2,2)&&!allowed(2,3));
  set(mesh,".2 off");
  assert(allowed(2,2)&&!allowed(2,3));
  mesh.fleet_filter_owner_=0;
  set(mesh,".2 any drop");
  assert(!allowed(2,2)&&!allowed(2,3));
}
static void parserAndRollback(){
  MyMesh mesh;
  set(mesh,R"(.1 grp_txt channel=#weather sender="^(Alice|Bob) [0-9]+$" text='weather (rain|sun)' len=20-80 route=flood prob=25 path=AA>BB$ drop)");
  const auto original=mesh.rows[0];
  assert(original.active&&original.drop_on_match&&original.path_hops==2&&original.extra.path_position==FloodRuleExtensions::Suffix);
  assert(original.extra.probability==25&&original.extra.payload_set&&original.extra.min_payload==20&&original.extra.max_payload==80);
  set(mesh,R"(.2 t=grp_txt c=#weather n="^(Alice|Bob) [0-9]+$" x='weather (rain|sun)' l=20-80 rt=f pr=25 pa=AA>BB$ d)");
  assert(FloodFilterPolicy::sameRuleConfiguration(mesh.rows[0],mesh.rows[1]));
  set(mesh,".1 enabled=off");assert(mesh.rows[0].active&&mesh.rows[0].extra.disabled);
  auto disabled=original;disabled.extra.disabled=1;
  assert(FloodFilterPolicy::sameRuleConfiguration(mesh.rows[0],disabled));
  const auto saves=mesh.saves;
  set(mesh,".1 off");assert(mesh.saves==saves);
  mesh.flood_channel_data_rule_slot=0;
  mesh.save_ok=false;
  set(mesh,".1 e=on",false);assert(mesh.rows[0].extra.disabled);
  assert(mesh.flood_channel_data_rule_slot==0);
  mesh.save_ok=true;
  set(mesh,".1 e=on");assert(mesh.flood_channel_data_rule_slot==255);
  mesh.save_ok=false;
  set(mesh,".1 any route=direct drop",false);
  assert(FloodFilterPolicy::sameRuleConfiguration(mesh.rows[0],original));
  mesh.save_ok=true;set(mesh,".1 on");assert(!mesh.rows[0].extra.disabled);
  assert(FloodFilterPolicy::sameRuleConfiguration(mesh.rows[0],original));
  for(const char* invalid:{".3 grp_txt c=hash:00 n=Alice drop",".3 grp_txt n=Alice drop",
      ".3 advert c=#weather n=Alice drop",".3 grp_txt c=#weather n=[ drop",
      ".3 any route=direct scope=Town", ".3 any route=any retry",
      ".3 any l=1-2 len=2-3 drop", ".3 any pa=AA>BB>CC>DD>EE drop",
      ".3 any", ".3 off", ".0 any drop", ".64 any drop"}) {
    unsigned previous=mesh.saves;set(mesh,invalid,false);assert(mesh.saves==previous&&!mesh.rows[2].active);
  }
  set(mesh,".3 any route=direct drop");assert(mesh.rows[2].extra.route==FloodRuleExtensions::DirectRoute);
  set(mesh,".4 any",true,false);assert(mesh.rows[3].drop_on_match);
}
static void advertSelectors(){
  MyMesh mesh;
  mesh::Packet packet;
  packet.header=ROUTE_TYPE_FLOOD|(PAYLOAD_TYPE_ADVERT<<PH_TYPE_SHIFT);
  packet.payload[100]=ADV_NAME_MASK|ADV_TYPE_CHAT;
  auto matches=[&](const char* name){
    packet.payload_len=101+strlen(name);
    memcpy(packet.payload+101,name,strlen(name));
    return mesh.evaluateFloodPacketFilterMatches(&packet,true,nullptr,0);
  };
  set(mesh,R"( type=advert name="^MDJ.$" drop)");
  assert(mesh.rows[0].drop_on_match);
  for(const char* name:{"MDJR","MDJ1","MDJ2","MDJ0","MDJB"}){
    ++packet.payload[0];
    assert(matches(name)==1);
  }
  for(const char* name:{"MDJ","MDJ12","mdj1","XMDJR"})assert(!matches(name));
  assert(matches("MDJX"));
  packet.header=ROUTE_TYPE_TRANSPORT_FLOOD|(PAYLOAD_TYPE_ADVERT<<PH_TYPE_SHIFT);
  assert(matches("MDJR"));
  packet.header=ROUTE_TYPE_DIRECT|(PAYLOAD_TYPE_ADVERT<<PH_TYPE_SHIFT);
  assert(!matches("MDJR"));
  packet.header=ROUTE_TYPE_FLOOD|(PAYLOAD_TYPE_ADVERT<<PH_TYPE_SHIFT);
  set(mesh,R"(.1 type=advert name="^MDJ[012BR]$" drop)");
  for(const char* name:{"MDJR","MDJ1","MDJ2","MDJ0","MDJB"})assert(matches(name));
  assert(!matches("MDJX")&&!matches("MDJ12"));
  set(mesh,R"(.1 type=advert name="^MDJ.*" drop)");
  assert(matches("MDJ")&&matches("MDJ12")&&!matches("XMDJR"));
  set(mesh,R"(.1 type=advert name="(?i)^MDJ[012BR]$" drop)");
  assert(matches("mdjr")&&!matches("MDJ3"));
  set(mesh,R"(.1 type=advert name="MDJ. 1" drop)");
  assert(matches("MDJ. 1")&&!matches("MDJx 1")&&!matches("MDJ. 12"));
  set(mesh,".1 type=advert pubkey=00ab drop");
  packet.payload[0]=0;packet.payload[1]=0xAB;
  assert(matches("Renamed"));
  packet.payload[1]=0xAC;
  assert(!matches("Renamed"));
  for(const char* invalid:{".2 type=any name=MDJ drop",".2 type=req pubkey=00 drop",
      ".2 type=advert name= drop",".2 type=advert name=^[ drop",
      ".2 type=advert name=(?i) drop",
      ".2 type=advert name=12345678901234567890123456789012 drop",
      ".2 type=advert name=A name=B drop",".2 type=advert pubkey=AB pubkey=00 drop",
      ".2 type=advert sender=X name=Y drop",".2 type=advert pubkey=ab text=Y drop",
      ".2 type=advert name=MDJ channel=public drop",".2 type=advert pubkey= drop",
      ".2 type=advert pubkey=ABC drop",".2 type=advert pubkey=ZZ drop",
      ".2 type=advert pubkey=0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef01 drop"})
    set(mesh,invalid,false);
  set(mesh,".2 type=advert name=MDJR mode=bridge,cross drop");
  assert(!matches("MDJR"));
  for(uint8_t context:{FloodFilterPolicy::RULE_MODE_BRIDGE,FloodFilterPolicy::RULE_MODE_CROSS})
    assert(mesh.evaluateFloodPacketFilterMatches(&packet,true,nullptr,context)==2);
}
static void allowAndDirect(){
  MyMesh mesh;
  set(mesh,".1 grp_txt c=#weather n=^Alice$ a pri=2 rt=a");
  set(mesh,".2 grp_txt c=#weather d pri=1 rt=a");
  mesh::Packet packet;packet.header=ROUTE_TYPE_FLOOD|(PAYLOAD_TYPE_GRP_TXT<<PH_TYPE_SHIFT);packet.payload_len=19;
  assert(mesh.rows[0].stop_on_match&&!mesh.rows[0].drop_on_match&&mesh.rows[1].drop_on_match);
  plain("Alice: hello");assert(mesh.evaluateFloodPacketFilterMatches(&packet,true,nullptr,0)==1);
  plain("Bob: hello");assert(mesh.evaluateFloodPacketFilterMatches(&packet,true,nullptr,0)==2);
  plain(std::string(140,'x')+"Alice: hello");assert(mesh.evaluateFloodPacketFilterMatches(&packet,true,nullptr,0)==2);
  packet.header=ROUTE_TYPE_DIRECT|(PAYLOAD_TYPE_GRP_TXT<<PH_TYPE_SHIFT);
  plain("Alice: hello");assert(mesh.evaluateFloodPacketFilterMatches(&packet,true,nullptr,0)==1);
  plain("Bob: hello");assert(mesh.evaluateFloodPacketFilterMatches(&packet,true,nullptr,0)==2);
  set(mesh,".2 off");assert(mesh.evaluateFloodPacketFilterMatches(&packet,true,nullptr,0)==0);
  set(mesh,".2 on");authentic=false;
  assert(mesh.evaluateFloodPacketFilterMatches(&packet,true,nullptr,0)==0);authentic=true;
  // Existing radio rules keep their flood-only behavior until route is stated.
  MyMesh legacy;set(legacy,".1 any drop");
  assert(legacy.evaluateFloodPacketFilterMatches(&packet,true,nullptr,0)==0);
  set(legacy,".1 any rt=d drop");assert(legacy.evaluateFloodPacketFilterMatches(&packet,true,nullptr,0)==1);
}
static void channelTextOnly() {
  MyMesh mesh;
  set(mesh, " type=grp_txt channel=public priority=255 allow");
  set(mesh, " type=grp_txt channel=#hamradio priority=255 allow");
  set(mesh, " type=any priority=254 drop");
  mesh::Packet packet;
  packet.payload_len = 19;
  plain("Alice: hello");
  auto blocked = [&](uint8_t route, uint8_t type, uint8_t hash) {
    packet.header = route | (type << PH_TYPE_SHIFT);
    packet.payload[0] = hash;
    auto matches = mesh.evaluateFloodPacketFilterMatches(&packet, true, nullptr, 0);
    return mesh.shouldBlockFloodPacketForward(&packet, matches, nullptr);
  };
  for (uint8_t route : {ROUTE_TYPE_FLOOD, ROUTE_TYPE_TRANSPORT_FLOOD}) {
    packet.transport_codes[0] = route == ROUTE_TYPE_TRANSPORT_FLOOD ? 0x1234 : 0;
    for (uint8_t hash : {mesh.rows[0].channel_hash, mesh.rows[1].channel_hash}) {
      for (uint8_t type = 0; type < 16; ++type)
        assert(blocked(route, type, hash) == (type != PAYLOAD_TYPE_GRP_TXT));
      authentic = false;
      assert(blocked(route, PAYLOAD_TYPE_GRP_TXT, hash));
      authentic = true;
    }
    assert(blocked(route, PAYLOAD_TYPE_GRP_TXT, 0x12));
  }
  for (uint8_t route : {ROUTE_TYPE_DIRECT, ROUTE_TYPE_TRANSPORT_DIRECT})
    assert(!blocked(route, PAYLOAD_TYPE_TXT_MSG, 0));
}
static void budgetExhaustion(){
  MyMesh mesh;
  for(unsigned slot=1;slot<=63;++slot){
    char command[128];snprintf(command,sizeof(command),".%u grp_txt c=#weather x=^(a|aa)*b$ d",slot);set(mesh,command);
  }
  mesh::Packet packet;packet.header=ROUTE_TYPE_FLOOD|(PAYLOAD_TYPE_GRP_TXT<<PH_TYPE_SHIFT);packet.payload_len=19;
  plain("Alice: "+std::string(160,'a'));
  // A whole-packet work limit returns the reserved suppression bit rather
  // than accidentally permitting a packet after a partial rule evaluation.
  assert(mesh.evaluateFloodPacketFilterMatches(&packet,true,nullptr,0)==(uint64_t(1)<<63));
}
static void caseInsensitiveSenders(){
  MyMesh mesh;
  set(mesh,R"(.1 grp_txt c=public n="(?i)^(Jeffery Epstein|Ghislaine Maxwell)$" d)");
  assert(mesh.rows[0].drop_on_match);
  mesh::Packet packet;packet.header=ROUTE_TYPE_FLOOD|(PAYLOAD_TYPE_GRP_TXT<<PH_TYPE_SHIFT);packet.payload_len=35;
  for(const char* message:{"Jeffery Epstein: hello","jEfFeRy ePsTeIn: hello","GHISLAINE MAXWELL: hello"}){
    plain(message);assert(mesh.evaluateFloodPacketFilterMatches(&packet,true,nullptr,0)==1);
  }
  for(const char* message:{"Jeffery Epstein Jr: hello","XGhislaine Maxwell: hello","Alice: Ghislaine Maxwell"}){
    plain(message);assert(mesh.evaluateFloodPacketFilterMatches(&packet,true,nullptr,0)==0);
  }
  // Removing the opt-in modifier retains the original case-sensitive behavior.
  set(mesh,R"(.1 grp_txt c=public n="^(Jeffery Epstein|Ghislaine Maxwell)$" d)");
  plain("GHISLAINE MAXWELL: hello");assert(mesh.evaluateFloodPacketFilterMatches(&packet,true,nullptr,0)==0);
  plain("Ghislaine Maxwell: hello");assert(mesh.evaluateFloodPacketFilterMatches(&packet,true,nullptr,0)==1);
}
static void incomingRegionLists() {
  MyMesh mesh;
  set(mesh,".1 any c=#weather in=!region:RDU,SEA drop");
  set(mesh,".2 any c=#weather in=region:RDU,SEA rate=2/min");
  char command[160];
  assert(FloodRuleCLI::formatCompact(command,sizeof(command),1,mesh.rows[0]));
  assert(!strcmp(command,"set fr.1 any c=#weather i=!r:#RDU,SEA d"));
  set(mesh,command+6);
  mesh::Packet packet;
  packet.payload_len=19;
  plain("Alice: hello");
  for(uint8_t type:{PAYLOAD_TYPE_GRP_TXT,PAYLOAD_TYPE_GRP_DATA}) {
    packet.header=ROUTE_TYPE_TRANSPORT_FLOOD|(type<<PH_TYPE_SHIFT);
    for(const char* name:{"RDU","SEA"}) {
      auto* region=mesh.region_map.findByNamePrefix(name);
      assert(mesh.evaluateFloodPacketFilterMatches(&packet,true,region,0)==2);
    }
    auto* other=mesh.region_map.findByNamePrefix("PDX");
    assert(mesh.evaluateFloodPacketFilterMatches(&packet,true,other,0)==1);
    assert(mesh.evaluateFloodPacketFilterMatches(&packet,false,nullptr,0)==1);
    packet.header=ROUTE_TYPE_FLOOD|(type<<PH_TYPE_SHIFT);
    assert(mesh.evaluateFloodPacketFilterMatches(&packet,true,nullptr,0)==1);
    authentic=false;
    assert(mesh.evaluateFloodPacketFilterMatches(&packet,true,nullptr,0)==0);
    authentic=true;
  }
  for(const char* invalid:{".1 any i=!r: d",".1 any i=r:RDU,,SEA d",
      ".1 any i=!r:RDU, d",".1 any i=r:,RDU d",".1 any i=r:RDU,#RDU d",
      ".1 any i=!r:RDU,missing d",".1 any i=r:LongerRegionNameAlpha,LongerRegionNameBravo d"}) {
    auto before=mesh.rows[0];
    set(mesh,invalid,false);
    assert(FloodFilterPolicy::sameRuleConfiguration(before,mesh.rows[0]));
  }
}
static void unscopedBotFloods() {
  MyMesh mesh;
  set(mesh, " type=any channel=#bot in=none hops=3+ drop");
  assert(mesh.rows[0].drop_on_match);
  mesh::Packet packet;
  packet.payload_len = 19;
  packet.payload[0] = mesh.rows[0].channel_hash;
  plain("Bot: sample");

  for (uint8_t type : {PAYLOAD_TYPE_GRP_TXT, PAYLOAD_TYPE_GRP_DATA}) {
    packet.header = ROUTE_TYPE_FLOOD | (type << PH_TYPE_SHIFT);
    for (uint8_t hash_width : {1, 2, 3}) {
      for (uint8_t hops : {0, 1, 2, 3, 4}) {
        packet.path_len = ((hash_width - 1) << 6) | hops;
        assert(mesh.evaluateFloodPacketFilterMatches(&packet, true, nullptr, 0) == (hops >= 3));
      }
    }

    packet.header = ROUTE_TYPE_TRANSPORT_FLOOD | (type << PH_TYPE_SHIFT);
    packet.transport_codes[0] = 0x1234;
    assert(mesh.evaluateFloodPacketFilterMatches(&packet, true, mesh.region_map.findByNamePrefix("RDU"), 0) == 0);
    assert(mesh.evaluateFloodPacketFilterMatches(&packet, false, nullptr, 0) == 0);
    packet.header = ROUTE_TYPE_FLOOD | (type << PH_TYPE_SHIFT);
    authentic = false;
    assert(mesh.evaluateFloodPacketFilterMatches(&packet, true, nullptr, 0) == 0);
    authentic = true;
    packet.payload[0] = 0;
    assert(mesh.evaluateFloodPacketFilterMatches(&packet, true, nullptr, 0) == 0);
    packet.payload[0] = mesh.rows[0].channel_hash;
  }
}
static void unscopedTenHopDrops() {
  MyMesh mesh;
  set(mesh, " type=req hops=10+ in=none drop");
  set(mesh, " type=group_data hops=10+ in=none drop");
  assert(mesh.rows[0].drop_on_match && mesh.rows[1].drop_on_match);
  mesh::Packet packet{};
  packet.payload_len = 19;
  for (uint8_t type : {PAYLOAD_TYPE_REQ, PAYLOAD_TYPE_GRP_DATA, PAYLOAD_TYPE_ANON_REQ,
                       PAYLOAD_TYPE_RESPONSE, PAYLOAD_TYPE_GRP_TXT}) {
    const uint64_t bit = type == PAYLOAD_TYPE_REQ ? 1 : type == PAYLOAD_TYPE_GRP_DATA ? 2 : 0;
    for (uint8_t hops : {0, 9, 10, 11, 20}) {
      packet.path_len = hops;
      for (uint8_t route : {ROUTE_TYPE_FLOOD, ROUTE_TYPE_TRANSPORT_FLOOD, ROUTE_TYPE_DIRECT}) {
        packet.header = route | (type << PH_TYPE_SHIFT);
        packet.transport_codes[0] = route == ROUTE_TYPE_TRANSPORT_FLOOD ? 0x1234 : 0;
        auto matched = mesh.evaluateFloodPacketFilterMatches(&packet, true, nullptr, 0);
        assert(matched == (route == ROUTE_TYPE_FLOOD && hops >= 10 ? bit : 0));
      }
    }
  }
}
static void byteLimits() {
  MyMesh mesh;
  for (auto invalid : {"req by=src", "req drop by=src", "any q=1 by=dst",
                       "req q=1 by=dst by=src", "req q=1 by=", "req rate=16/min by=src",
                       "grp_txt q=1 by=src", "grp_txt c=#weather q=1 by=dst",
                       "req q=1 by=channel", "grp_data q=1 by=pair", "any q=1 by=pair",
                       "grp_txt c=#weather n=Bob q=1 by=channel", "ack q=1 by=src",
                       "path q=1 by=sender", "response q=2 by=pair by=channel"})
    set(mesh, (std::string(".1 ") + invalid).c_str(), false);
  assert(!mesh.saves);
  set(mesh, ".6 type=req rate=6/min by=src");
  set(mesh, ".7 path by=src q=6");
  set(mesh, ".8 type=txt_msg rate=6/min by=src");
  set(mesh, ".9 type=anon_req rate=6/min by=src");
  set(mesh, ".10 type=response rate=6/min by=src");
  auto original = mesh.rows[5];
  mesh::Packet packet{};
  packet.payload_len = 20;
  packet.payload[0] = 0x55;
  auto attempt = [&](uint64_t expected, bool commit=true) {
    uint64_t actions=0;
    auto mask=mesh.evaluateFloodPacketFilterMatches(&packet,true,nullptr,0,&actions);
    assert(mask==expected);
    bool blocked=mesh.shouldBlockFloodPacketForward(&packet,mask,&actions);
    if (!blocked && commit) mesh.commitFloodPacketFilterRates(&packet,mask);
    assert(actions==(blocked ? expected : 0));
    return blocked;
  };
  const uint32_t start=UINT32_MAX-32000;
  mesh.clock.now=start;
  for (unsigned id=0;id<256;++id) {
    packet.payload[1]=id;
    unsigned slot=6;
    for (auto type : {PAYLOAD_TYPE_REQ, PAYLOAD_TYPE_PATH, PAYLOAD_TYPE_TXT_MSG,
                      PAYLOAD_TYPE_ANON_REQ, PAYLOAD_TYPE_RESPONSE}) {
      const uint64_t mask=1ULL<<(slot++-1);
      packet.payload_len=type==PAYLOAD_TYPE_ANON_REQ ? 51 : 20;
      packet.header=ROUTE_TYPE_FLOOD|(type<<PH_TYPE_SHIFT);
      for (unsigned n=0;n<7;++n) assert(!attempt(mask,false)); // rejected by a later gate
      for (unsigned n=0;n<6;++n) assert(!attempt(mask));
      packet.header=ROUTE_TYPE_TRANSPORT_FLOOD|(type<<PH_TYPE_SHIFT);
      packet.path_len=0x82;
      ++packet.payload[0];
      assert(attempt(mask)); // same sender, other destination, scope and path
    }
  }
  assert(FloodFilterPolicy::sameRuleConfiguration(original,mesh.rows[5]));
  char compact[157];
  assert(FloodRuleCLI::formatCompact(compact,sizeof(compact),6,mesh.rows[5]));
  assert(!strcmp(compact,"set fr.6 0 by=src q=6"));
  assert(FloodRuleCLI::formatCompact(compact,sizeof(compact),8,mesh.rows[7]));
  assert(!strcmp(compact,"set fr.8 2 by=src q=6"));
  // A flooded peer message uses address bytes. Direct messages and channel
  // messages with the same leading bytes must bypass this rule.
  for (auto route : {ROUTE_TYPE_DIRECT, ROUTE_TYPE_TRANSPORT_DIRECT}) {
    packet.header=route|(PAYLOAD_TYPE_TXT_MSG<<PH_TYPE_SHIFT);
    assert(!attempt(0));
  }
  for (auto route : {ROUTE_TYPE_FLOOD, ROUTE_TYPE_TRANSPORT_FLOOD}) {
    packet.header=route|(PAYLOAD_TYPE_GRP_TXT<<PH_TYPE_SHIFT);
    assert(!attempt(0));
  }
  set(mesh,".8 txt rt=f q=1 by=dst");
  packet.header=ROUTE_TYPE_FLOOD|(PAYLOAD_TYPE_TXT_MSG<<PH_TYPE_SHIFT);
  packet.path_len=0;
  assert(!attempt(128));
  ++packet.payload[1]; assert(attempt(128));
  ++packet.payload[0]; assert(!attempt(128));
  packet.header=ROUTE_TYPE_FLOOD|(PAYLOAD_TYPE_REQ<<PH_TYPE_SHIFT);
  mesh.clock.now=start+59999;
  for (unsigned id=0;id<256;++id) { packet.payload[1]=id; assert(attempt(32)); }
  packet.payload_len=1; assert(!attempt(0));
  packet.payload_len=20;
  packet.header=ROUTE_TYPE_DIRECT|(PAYLOAD_TYPE_REQ<<PH_TYPE_SHIFT);
  assert(!attempt(0));
  packet.header=ROUTE_TYPE_FLOOD|(PAYLOAD_TYPE_ANON_REQ<<PH_TYPE_SHIFT);
  assert(!attempt(0)); // truncated sender key
  packet.payload_len=51;
  assert(attempt(256));
  set(mesh,".9 anon_req q=1 by=dst");
  assert(!attempt(256));
  ++packet.payload[1]; assert(attempt(256));
  ++packet.payload[0]; assert(!attempt(256));
  packet.payload_len=20;
  packet.header=ROUTE_TYPE_FLOOD|(PAYLOAD_TYPE_REQ<<PH_TYPE_SHIFT);
  mesh.clock.now=start+60000;
  for (unsigned id=0;id<256;++id) { packet.payload[1]=id; assert(!attempt(32)); }
  set(mesh,".6 type=req rate=10/min by=dst");
  for (int n=0;n<10;++n) {packet.payload[1]=n; assert(!attempt(32));}
  assert(attempt(32));
  ++packet.payload[0]; assert(!attempt(32));
  set(mesh,".6 req by=src q=15");
  original=mesh.rows[5];
  for (unsigned id=0;id<256;++id) {
    packet.payload[1]=id;
    for (unsigned n=0;n<15;++n) assert(!attempt(32));
    assert(attempt(32));
  }
  assert(FloodFilterPolicy::sameRuleConfiguration(original,mesh.rows[5]));
  assert(FloodRuleCLI::formatCompact(compact,sizeof(compact),6,mesh.rows[5]));
  assert(!strcmp(compact,"set fr.6 0 by=src q=15"));
  set(mesh,".6 req by=dst q=0");
  assert(attempt(32));
  set(mesh,".6 req q=1");
  assert(!attempt(32));
  ++packet.payload[0]; ++packet.payload[1]; assert(attempt(32));
  set(mesh,".6 req q=65534");
  assert(!attempt(32));

  // An any-type channel limit covers only group packets. Text and data
  // share the same hash counter unless separate rules are requested.
  set(mesh,".1 any q=1 by=channel");
  assert(!attempt(32));
  packet.payload_len=19;
  for (unsigned id=0;id<256;++id) {
    packet.payload[0]=id;
    packet.header=ROUTE_TYPE_FLOOD|(PAYLOAD_TYPE_GRP_TXT<<PH_TYPE_SHIFT);
    assert(!attempt(1));
    packet.header=ROUTE_TYPE_TRANSPORT_FLOOD|(PAYLOAD_TYPE_GRP_DATA<<PH_TYPE_SHIFT);
    ++packet.payload[1]; assert(attempt(1));
  }
  packet.payload_len=1;assert(!attempt(0));
  packet.payload_len=19;
  set(mesh,".1 grp_txt q=1 by=channel");
  set(mesh,".2 grp_data q=1 by=channel");
  assert(!attempt(2));assert(attempt(2));
  packet.header=ROUTE_TYPE_FLOOD|(PAYLOAD_TYPE_GRP_TXT<<PH_TYPE_SHIFT);
  assert(!attempt(1));assert(attempt(1));
  // A named channel verifies its key even when a hash-only rule also applies.
  set(mesh,".3 grp_txt c=#bot q=1");
  packet.payload[0]=0x12;
  plain("Alice: test");
  authentic=false;assert(!attempt(1,false));
  authentic=true;assert(!attempt(5));
  // Ordinary direct traces bypass an optional shared flood limit.
  set(mesh,".4 trace route=flood rate=1/min");
  packet.header=ROUTE_TYPE_FLOOD|(PAYLOAD_TYPE_TRACE<<PH_TYPE_SHIFT);
  assert(!attempt(8));assert(attempt(8));
  packet.header=ROUTE_TYPE_DIRECT|(PAYLOAD_TYPE_TRACE<<PH_TYPE_SHIFT);
  assert(!attempt(0));

  set(mesh,".10 response q=1 by=pair");
  original=mesh.rows[9];
  packet.payload_len=20;
  packet.header=ROUTE_TYPE_FLOOD|(PAYLOAD_TYPE_RESPONSE<<PH_TYPE_SHIFT);
  // Rejected packets must not allocate any of the 42 ordered pair records.
  packet.payload[0]=0xff;
  for (unsigned id=0;id<70;++id) {packet.payload[1]=id;assert(!attempt(512,false));}
  for (unsigned id=0;id<42;++id) {
    packet.payload[0]=id%2;
    packet.payload[1]=id/2;
    assert(!attempt(512));assert(attempt(512));
  }
  packet.payload[0]=0xff;packet.payload[1]=0xff;
  assert(!attempt(512)); // first pair using the shared overflow allowance
  --packet.payload[1];assert(attempt(512));
  packet.payload[0]=packet.payload[1]=0;assert(attempt(512));
  assert(FloodFilterPolicy::sameRuleConfiguration(original,mesh.rows[9]));
  assert(FloodRuleCLI::formatCompact(compact,sizeof(compact),10,mesh.rows[9]));
  assert(!strcmp(compact,"set fr.10 1 by=pair q=1"));
  mesh.clock.now+=60000;
  assert(!attempt(512));
  packet.payload[0]=0xff;packet.payload[1]=0xfe;
  assert(!attempt(512));assert(attempt(512));
  packet.header=ROUTE_TYPE_DIRECT|(PAYLOAD_TYPE_RESPONSE<<PH_TYPE_SHIFT);
  assert(!attempt(0));
}
static void dailyRuleActivity() {
  MyMesh mesh;
  set(mesh, ".1 grp_txt c=#weather n=^Alice$ a pri=2");
  set(mesh, ".2 grp_txt c=#weather d pri=1");
  mesh::Packet packet;
  packet.header = ROUTE_TYPE_FLOOD | (PAYLOAD_TYPE_GRP_TXT << PH_TYPE_SHIFT);
  packet.payload_len = 19;
  uint64_t actions = 0;
  plain("Alice: sample");
  assert(mesh.evaluateFloodPacketFilterMatches(&packet, true, nullptr, 0, &actions) == 1);
  assert(actions == 1);  // Stop suppresses slot 2 and is attributed to slot 1.
  set(mesh, ".2 off");
  actions = 0;
  assert(mesh.evaluateFloodPacketFilterMatches(&packet, true, nullptr, 0, &actions) == 1);
  assert(actions == 0);  // No later matching rule was suppressed.

  constexpr uint32_t monday = 1785715200;
  constexpr uint32_t day = 86400;
  auto& counts = mesh.flood_rule_activity;
  counts.record(0, 3);  // A clock seed cannot create a dated row.
  counts.record(monday, 3);
  counts.record(monday + 1, 1);
  counts.record(monday + 2, 0);
  counts.record(monday + day, 2);
  auto active = [&](unsigned slot) { return mesh.rows[slot].active; };
  char reply[157];
  assert(counts.handleGet("get fr.stats.1", reply, sizeof(reply), monday + day, 63, true, active));
  assert(strstr(reply, "Tue 1 0 0.00%\nMon 3 2 66.67%\nSun 0 0 n/a"));
  assert(counts.handleGet("get flood.rule.stats.2 0", reply, sizeof(reply), monday + day, 63, true, active));
  assert(strstr(reply, "Tue 1 1 100.00%\nMon 3 1 33.33%"));
  assert(counts.handleGet("get flood.filter.stats.2 2", reply, sizeof(reply), monday + 6 * day, 63, true, active));
  assert(strstr(reply, "Mon 3 1 33.33%"));

  mesh.save_ok = false;
  set(mesh, ".1 any drop", false);
  assert(counts.handleGet("get fr.stats.1", reply, sizeof(reply), monday, 63, true, active));
  assert(strstr(reply, "Mon 3 2 66.67%"));
  mesh.save_ok = true;
  set(mesh, ".1 any drop");
  assert(counts.handleGet("get fr.stats.1", reply, sizeof(reply), monday, 63, true, active));
  assert(strstr(reply, "Mon 3 0 0.00%"));
  counts.record(monday + 7 * day, 2);
  counts.record(monday, 2);  // An old timestamp cannot overwrite next Monday.
  assert(counts.handleGet("get fr.stats.2", reply, sizeof(reply), monday + 7 * day, 63, true, active));
  assert(strstr(reply, "Mon 1 1 100.00%"));
}
static void batteryConditions() {
  MyMesh repeater;
  set(repeater, ".1 type=advert battery=0-49 drop");
  mesh::Packet packet;
  packet.header = uint8_t(PAYLOAD_TYPE_ADVERT << 2) | ROUTE_TYPE_FLOOD;
  packet.payload_len = 40;
  for (const uint8_t level : {0, 49, 50, 100, 255}) {
    repeater._cli.percentage = level;
    const auto matches = repeater.evaluateFloodPacketFilterMatches(&packet, true, nullptr, 0);
    assert(repeater.shouldBlockFloodPacketForward(&packet, matches, nullptr) == (level < 50));
  }
  set(repeater, ".2 type=advert battery=50-10 drop", false);
  set(repeater, ".2 type=advert battery=49 battery=50 drop", false);
}
int main() {
  groupApplicationIds();
  subscriptionOwnership();
  parserAndRollback();
  advertSelectors();
  allowAndDirect();
  channelTextOnly();
  budgetExhaustion();
  caseInsensitiveSenders();
  incomingRegionLists();
  unscopedBotFloods();
  unscopedTenHopDrops();
  byteLimits();
  dailyRuleActivity();
  batteryConditions();
}
'''


class FloodRuleCliTests(unittest.TestCase):
    def test_rtc_activity_does_not_adopt_previous_boot_counters(self):
        source = (ROOT / "examples/simple_repeater/MyMesh.cpp").read_text()
        start = source.index("using RepeaterActivity = ")
        storage = '#include <helpers/FloodRuleActivity.h>\n' + source[start:source.index("#endif", start)]
        code = '#include <helpers/FloodRuleActivity.h>\n#include <cassert>\n' + r'''
using RepeaterActivity = mesh::flood_activity::Week<63, uint64_t>;
int main() {
  constexpr uint32_t monday = 1785715200;
  auto active = [](unsigned slot) { return slot == 0; };
  char reply[157];
  {
    RepeaterActivity stats;
    stats.record(monday, 1);
    assert(stats.handleGet("get fr.stats.1", reply, sizeof(reply), monday, 63, true, active));
    assert(strstr(reply, "Mon 1 1 100.00%"));
  }
  RepeaterActivity restarted;
  assert(restarted.handleGet("get fr.stats.1", reply, sizeof(reply), monday, 63, true, active));
  assert(strstr(reply, "Mon 0 0 n/a"));
}
'''
        with tempfile.TemporaryDirectory(prefix="flood-rule-rtc-") as folder:
            work = Path(folder)
            (work / "esp_attr.h").write_text(
                '#define RTC_SLOW_ATTR __attribute__((section(".rtc.force_slow")))\n')
            cpp, rtc, binary = work / "test.cpp", work / "rtc.cpp", work / "rtc"
            cpp.write_text(code)
            rtc.write_text(storage)
            subprocess.run(["g++", "-std=c++11", "-flto", "-DESP32_PLATFORM=1",
                            "-DMESH_FLOOD_RULE_ACTIVITY_RTC=1", "-DFLOOD_PACKET_FILTER_SLOTS=63",
                            "-I" + str(work), "-I" + str(ROOT / "src"), str(cpp), str(rtc), "-o", str(binary)],
                           check=True)
            subprocess.run([str(binary)], check=True)

    def test_actual_repeater_parser_and_evaluator(self):
        source = (ROOT / "examples/simple_repeater/MyMesh.cpp").read_text()
        header = (ROOT / "examples/simple_repeater/MyMesh.h").read_text()
        parts = [PRELUDE.replace("@ENTRY@", extract_braced(header, "struct FloodPacketFilterEntry"))]
        for marker in ("static const char* skipFloodFilterSpaces(", "static bool floodFilterAsciiEqual(",
                       "static bool floodFilterAsciiStartsWith(", "static bool parseFloodFilterUnsigned(",
                       "static bool parseFloodFilterPayloadType(", "static bool parseFloodFilterHopSpec(",
                       "static bool normalizeFloodFilterScopeName("):
            parts.append(extract_braced(source, marker))
        marker = "static bool parseFloodModerationUnsigned("
        parts.append(extract_braced(source[source.rindex(marker):], marker))
        for marker in ("void MyMesh::setFloodPacketFilter(", "bool MyMesh::floodPacketFilterFieldsMatch(",
                       "uint64_t MyMesh::applyFloodPacketFilterStop(",
                       "uint64_t MyMesh::evaluateFloodPacketFilterMatches(",
                       "int MyMesh::nextFloodPacketFilterMatch(",
                       "bool MyMesh::shouldBlockFloodPacketForward(",
                       "void MyMesh::commitFloodPacketFilterRates("):
            parts.append(extract_braced(source, marker))
        parts.append(SCENARIOS)
        with tempfile.TemporaryDirectory(prefix="flood-rule-cli-") as folder:
            folder = Path(folder)
            (folder / "Utils.h").write_text(UTILS)
            cpp = folder / "cli.cpp"
            cpp.write_text("\n".join(parts))
            binary = folder / "cli"
            flags = []
            if os.name != "nt":
                flags = ["-fsanitize=address,undefined", "-fno-omit-frame-pointer", "-fno-pie", "-no-pie"]
            subprocess.run(["g++", "-std=c++17", "-O1", "-Wall", "-Wextra", "-Werror", "-Wno-unused-parameter", *flags,
                            "-I" + str(folder), "-I" + str(ROOT / "src"), str(cpp), "-o", str(binary)], check=True)
            subprocess.run([str(binary)], check=True)


if __name__ == "__main__":
    unittest.main()
