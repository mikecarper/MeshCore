"""Test FHSS on host. Set MESH_TEST_RADIOLIB_SRC to a RadioLib src directory for the SX1262 test."""
import os
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
MOCK_RADIO = r"""
#pragma once
#include <RadioProfiles.h>
inline unsigned long millis() { return 100; }
namespace mesh {
struct Radio {
  RadioProfiles data;
  uint8_t min_sf = 5;
  RadioProfiles* profiles() { return &data; }
  bool isCarrierWaveActive() const { return false; }
  bool isMorseTxActive() const { return false; }
  bool isMorseRxActive() const { return false; }
  bool validateProfile(const RadioProfileParams& p) const {
    return RadioProfiles::valid(p, false) && p.freq <= 960 && p.sf >= min_sf;
  }
};
}
"""

HARNESS = r"""
#include <cassert>
#include <set>
#define ATOMIC_FILE_WRITER_IMPLEMENTATION
#include "FrequencyHoppingCLI.h"
using namespace mesh;
using Mode = FrequencyHopping::Mode;
int main() {
  Radio radio;
  MemoryFS fs;
#if defined(NRF52_PLATFORM) || defined(STM32_PLATFORM)
  fs.rename_replaces = true;
#endif
  char reply[157];
  auto run = [&](const char* cmd) {
    assert(fhss::handle(radio, &fs, cmd, reply, sizeof reply));
    return !strncmp(reply, "OK", 2);
  };
#if defined(STM32_PLATFORM) && MESH_FHSS_ONLY
  constexpr bool binaryOnly = true;
#else
  constexpr bool binaryOnly = false;
#endif
  auto& r = radio.data;
  auto& h = r.hopping;
  // Long and short data preambles never change fixed-channel TX or RX.
  // Keep the resolved setting and tag stable through readback and reboot.
  for (const auto* suffix : {"",",0",",auto",",default",",8",",32",",48",",64"}) {
    Radio node, boot;
    MemoryFS local;
    local.rename_replaces = true;
    const auto cmd=std::string("set fhss 51,122525,0,16,0,902.275,927.775,250/62.5,5/7,5")+suffix;
    assert(fhss::handle(node,&local,cmd.c_str(),reply,sizeof reply) && !strncmp(reply,"OK",2));
    const auto& plan=node.data.hopping.plan;
    const unsigned symbols=atoi(*suffix?suffix+1:"0");
    const unsigned expected=symbols?symbols:64;
    assert(plan.preamble==expected);
    char formatted[144]; plan.format(formatted,sizeof formatted);
    HopPlan parsed;
    assert(HopPlan::parse(formatted,parsed) && parsed==plan);
    assert(fhss::load(boot,&local,100) && boot.data.hopping.plan==plan);
    RadioProfiles& profiles=boot.data;
    auto& hop=profiles.hopping;
    assert(hop.plan.tag()==plan.tag());
    hop.strict=true;
    hop.beginSync(100,0);
    assert(hop.targetingSync() && hop.dataPreamble(255)==32);
    assert(profiles.physicalParams(0).preamble==32 && profiles.preamble(0,128)==32);
    hop.tick(120,false);
    assert(!hop.targetingSync() && hop.dataPreamble(255)==expected);
    assert(profiles.physicalParams(0).preamble==expected && profiles.preamble(0,16)==expected);
    hop.tick(140,false);
    assert(hop.targetingSync() && profiles.preamble(0,128)==32);
  }
  // A legacy FHS1 record on a fast modem still means 32, even though
  // entering the same plan with auto today would choose 64.
  if (!binaryOnly) {
    Radio node, reboot;
    MemoryFS local;
    local.rename_replaces=true;
    assert(fhss::handle(node,&local,"set fhss 50,902,928,250,5,5,32",reply,sizeof reply));
    assert(!strncmp(reply,"OK",2) && local.files.at("/fhss")[3]=='1');
    assert(fhss::load(reboot,&local,100));
    assert(reboot.data.hopping.plan==node.data.hopping.plan && reboot.data.hopping.plan.preamble==32);
  }
  // Data acquisition keeps its 4.6-symbol sweep even when the sync modem
  // is different and Radio2 has a longer minimum. Check the live CLI path.
  for (uint32_t width : {62500U,125000U,250000U,500000U}) {
    for (unsigned sf=5; sf<=12; ++sf) {
      RadioProfiles profiles;
      HopPlan plan;
      plan.count=25;
      plan.bw_hz=width;
      plan.sf=sf;
      plan.sync_bw_hz=62500;
      plan.sync_sf=7;
      const uint32_t expected_us=((4600000ULL << sf)+width-1)/width;
      assert(RadioProfiles::hopListenUs(plan)==expected_us);
      fhss::apply(profiles,plan,Mode::Follow,0);
      auto& scan=profiles.hopping;
      scan.beginSync(0,0);
      scan.tick(20,false);
      assert(!scan.targetingSync());
      scan.tuned(20);
      const uint32_t due=20+(expected_us+999)/1000+1;
      assert(!scan.scanSampleDue(due-1,0) && scan.scanSampleDue(due,0));
    }
  }
  {
    // The formerly unused byte before the preamble now stores the sync SF.
    const HopPlan plan{};
    for (size_t i=0; i<sizeof(plan); ++i) {
      HopPlan changed=plan;
      reinterpret_cast<unsigned char*>(&changed)[i] ^= 1;
      assert(!(plan==changed));
    }
  }
  r.primary = {910.525f,62.5f,32,7,6};
  r.secondary = {{912.5f,62.5f,32,7,5},RadioProfileMode::RxTx};
  const auto saved = r.secondary;
  r.cross = RadioCrossMode::On;
  {
    Radio usa;
    MemoryFS local;
    local.rename_replaces = true;
    assert(fhss::handle(usa,&local,"set fhss 51,122525,0,16,0,902.275,927.775,62.5,7,5",reply,sizeof reply));
    assert(!strncmp(reply,"OK",2));
    assert(usa.data.physicalParams(0).bw==62.5f && usa.data.hopping.targetHz()==910525000);
    assert(fhss::handle(usa,&local,"get fhss.sync",reply,sizeof reply));
    assert(strstr(reply,"hz=910525000 cycle=20400ms channel=16 slot=22"));
  }
  {
    Radio node, boot;
    MemoryFS local;
    local.rename_replaces = true;
    auto command = [&](const char* cmd) {
      assert(fhss::handle(node,&local,cmd,reply,sizeof reply));
      return !strncmp(reply,"OK",2);
    };
    assert(command("set fhss usa"));
    auto& active = node.data.hopping;
    const auto original = local.files.at("/fhss");
    const auto generation = node.data.generation[0];
    const auto tag = active.plan.tag();
    command("get fhss.strict"); assert(!strcmp(reply,"> off"));
    assert(!command("set fhss.strict yes") && !command("set fhss.strict offx"));
    local.fail_write = true;
    assert(!command("set fhss.strict on") && !active.strict);
    local.fail_write = false;
    assert(command("set fhss.strict on") && active.strict);
    assert(node.data.generation[0] == generation && active.plan.tag() == tag);
    command("get fhss.strict"); assert(!strcmp(reply,"> on"));
    assert(local.files.at("/fhss")[3]=='9' && fhss::load(boot,&local,0));
    assert(boot.data.hopping.strict && boot.data.hopping.plan == active.plan);
    assert(command("set fhss.strict off") && local.files.at("/fhss") == original);
    assert(fhss::load(boot,&local,0) && !boot.data.hopping.strict);
    assert(command("set fhss.strict on"));
    assert(command("set fhss 51,122525,0,25,0,904.925,925.325,62.5/500,5,5"));
    assert(active.plan.sf==5 && active.strict && active.plan.sync_bw_hz==500000);
    assert(fhss::load(boot,&local,0) && boot.data.hopping.plan==active.plan);
    assert(command("set fhss 51,122525,0,25,0,904.925,925.325,62.5/500,6,5,32"));
    assert(active.plan.sf==6 && active.plan.preamble==32 && active.strict);
    assert(fhss::load(boot,&local,0) && boot.data.hopping.plan==active.plan);
    assert(!command("set fhss 50,902,928,62.5,4,5") && active.plan.sf==6);
    assert(command("set fhss.strict off") && command("set fhss usa"));
    assert(active.syncSlot()==22 && active.targetHz()==910525000 && active.plan.bw_hz==125000);
    assert(active.plan.sync_bw_hz==62500 && active.mode==Mode::Auto);
    const auto usaTag=active.plan.tag();
    assert(command("set fhss.network 42") && active.plan.tag()!=usaTag);
    command("get fhss.network"); assert(!strcmp(reply,"> 42"));
    command("get fhss.stats"); assert(strstr(reply,"net=42 tag=") && strstr(reply,"air_block=0"));
    assert(command("set fhss follow") && command("set fhss.network 0"));
    assert(active.plan.tag()==usaTag && active.mode==Mode::Follow);
    assert(command("set fhss 51:18:25@42,122525,0,16,0,905.575,921.475,125/62.5,7,5"));
    assert(active.plan.bins()==53 && active.targetHz()==910525000);
    assert(active.plan.centerHz(18)==911425000 && active.plan.centerHz(24)==913525000);
    assert(command("set fhss off") && command("set fhss.network 4294967295"));
    assert(active.mode==Mode::Off && local.files.at("/fhss")[3]=='8');
    assert(fhss::load(boot,&local,0) && boot.data.hopping.plan==active.plan);
    command("get fhss"); assert(strstr(reply,"51:18:25@4294967295,122525,0,16,"));
    for (auto* bad : {"network -1","network 4294967296","network 1x"}) {
      assert(!command((std::string("set fhss.")+bad).c_str()));
      assert(active.plan.network==UINT32_MAX);
    }
    for (auto* head : {"51:1:1","51:3:2","51:1:16","51:2:53","51:1:2:3:4:5:6:7:8:9","51@","51:2@4294967296"}) {
      assert(!command((std::string("set fhss ")+head+",1,0,14+,0,902,928,125,7,5").c_str()));
    }
    assert(command("set fhss 51:1:2:3:4:5:6:7:8@9,1,0,14+,0,902,928,125,7,5"));
    assert(active.plan.bins()==60 && fhss::load(boot,&local,0) && boot.data.hopping.plan==active.plan);
    const char* plans[] = {
      "51:18,122525,0,16,0,905.575,921.175,125/62.5,7,5",
      "26:18,122525,0,16@910.525,0,905.6,913.7,250/62.5,7,5",
      "51:18,122525,0,16,0,905.575,921.175,62.5,7,5",
      "51:18,122525,0,14+,0,905.6,921.5,125/500,7,5",
      "26:18,122525,0,14+,0,905.6,914,250/500,7,5",
      "51:18,122525,0,14+,0,905.6,921.5,62.5/500,7,5"
    };
    const uint32_t tags[] = {0x4c538427,0x496ef66f,0xae84b4ed,0xc64d1d9f,0xd5581eaa,0x80651e93};
    assert(command("set fhss.scan 7") && command("set fhss.pulse 9"));
    for (unsigned i=0;i<6;i++) {
      assert(command((std::string("set fhss ")+plans[i]).c_str()));
      auto& hop = node.data.hopping;
      const auto plan = hop.plan;
      assert(plan.tag()==tags[i] && plan.skip()==18 && plan.pairedSync()==(i>=3));
      assert(plan.centerHz(plan.sync_channel)==(i>=3 ? 910100000U : 910525000U));
      command("get fhss");
      assert(strstr(reply,":18,122525"));
      char text[96]; plan.format(text,sizeof text);
      HopPlan copy;
      assert(HopPlan::parse(text,copy) && copy==plan);
      assert(local.files.at("/fhss").size()==64 && local.files.at("/fhss")[3]==(binaryOnly ? '8' : '7'));
      assert(fhss::load(boot,&local,500) && boot.data.hopping.plan==plan);
      assert(boot.data.hopping.scan_seconds==7 && boot.data.hopping.pulse_seconds==9);
      std::set<uint32_t> data;
      for (unsigned slot=0;slot<plan.count;slot++) {
        if(slot==hop.syncSlot()) continue;
        const uint32_t hz=hop.frequencyHz(slot);
        assert(hz<911025000 || hz>911275000);
        data.insert(hz);
      }
      assert(data.size()==(i%3==1 ? 25 : 50));
    }
    const auto savedGrid=local.files.at("/fhss");
    assert(command("set fhss.strict on") && command("set fhss.scan 7"));
    assert(command("set fhss off") && command("set fhss on"));
    assert(fhss::load(boot,&local,0) && boot.data.hopping.strict);
    assert(boot.data.hopping.plan==active.plan && boot.data.hopping.pulse_seconds==9);
    assert(command("set fhss.strict off") && local.files.at("/fhss") == savedGrid);
    for(auto* bad : {"51:0,902,928,125,7,5","51:51,902,928,125,7,5",
        "51:15,1,0,14+,0,902,928,125,7,5","51:2,1,0,16@927,0,902,928,125,7,5",
        "51,1,0,16@0,0,902,928,125,7,5","128:1,902,928,125,7,5"}) {
      assert(!command((std::string("set fhss ")+bad).c_str()));
      assert(local.files.at("/fhss")==savedGrid);
    }
    assert(command("set fhss default") && local.files.at("/fhss")[3]!='7');
  }
  {
    Radio mixed, reboot;
    MemoryFS local;
    local.rename_replaces = true;
    auto command = [&](const char* cmd) {
      assert(fhss::handle(mixed,&local,cmd,reply,sizeof reply));
      return !strncmp(reply,"OK",2);
    };
    assert(command("set fhss 51,122525,0,25,0,904.8,925.2,125/500,7,5"));
    auto& hop=mixed.data.hopping;
    const auto plan=hop.plan;
    assert(plan.tag()==0xf17f3b64 && !plan.overlap && hop.syncSlot()==18);
    command("get fhss.sync");
    assert(strstr(reply,"hz=915000000 cycle=20400ms channel=25 slot=18"));
    if (!MESH_MINI_FHSS_REPEATER) assert(strstr(reply," bw=500.000"));
    command("get fhss");
    assert(strstr(reply,"51,122525,0,25,0,904.800,925.200,125.000/500.000,7,5"));
    const auto saved=local.files.at("/fhss");
    assert(saved.size()==64 && saved[3]==(binaryOnly ? '8' : '6'));
    assert(fhss::load(reboot,&local,100) && reboot.data.hopping.plan==plan);
    assert(reboot.data.physicalParams(0).bw==500);
    for (auto* bad : {"51,1,0,25,0,910,920,125/500,7,5", "51,1,0,0,0,904.8,925.2,125/500,7,5",
                     "51,902,928,125/0,7,5","51,902,928,125/200,7,5","51,902,928,125/,7,5",
                     "51,902,928,125/500/500,7,5","51,902,928,125/4294967.295,7,5"}) {
      assert(!command((std::string("set fhss ")+bad).c_str()));
      assert(local.files.at("/fhss")==saved && hop.plan==plan);
    }
    assert(command("set fhss leader"));
    hop.beginSync(100,0);
    std::set<uint32_t> data;
    for (int i=0;i<51;++i) {
      uint32_t t=100+i*400;
      hop.tick(t+10);
      const auto params=mixed.data.physicalParams(0);
      assert(params.freq==hop.targetMHz() && params.sf==7 && params.cr==5 && params.preamble==32);
      if (i==0) assert(params.bw==500 && params.freq==915 && !hop.canStart(t+10));
      else {
        assert(params.bw==125 && params.freq!=915 && hop.canStart(t+10));
        data.insert(hop.targetHz());
      }
      hop.tick(t+200); // Idle sync visit, possibly inside a data slot.
      assert(mixed.data.physicalParams(0).bw==500 && hop.targetHz()==915000000);
      hop.tick(t+390); // Early switch for the next data window.
      assert(mixed.data.physicalParams(0).bw==(i==50 ? 500 : 125));
    }
    assert(data.size()==50 && *data.begin()==905000000 && *data.rbegin()==925000000);
    assert(command("set fhss 51,122525,0,25,0,904.8,925.2,125/125,7,5"));
    assert(!hop.plan.sync_bw_hz && hop.plan.tag()!=plan.tag() && local.files.at("/fhss")[3]==(binaryOnly ? '8' : '3'));
    assert(command("set fhss.scan 7") && command("set fhss.pulse 9"));
    assert(command("set fhss 51,4294967295,37,16,0,902.275,927.775,125/62.5,7,5,48"));
    assert(command("set fhss off") && command("set fhss follow"));
    assert(fhss::load(reboot,&local,500));
    assert(reboot.data.hopping.plan==hop.plan && reboot.data.hopping.plan.preamble==48);
    assert(reboot.data.hopping.scan_seconds==7 && reboot.data.hopping.pulse_seconds==9);
    assert(reboot.data.physicalParams(0).bw==62.5f);
  }
  {
    Radio node, boot;
    MemoryFS local;
    local.rename_replaces=true;
    auto command=[&](const char* cmd){
      assert(fhss::handle(node,&local,cmd,reply,sizeof reply));
      return !strncmp(reply,"OK",2);
    };
    auto& hop=node.data.hopping;
    assert(command("set fhss usa"));
    const auto usa=hop.plan;
    const auto legacy=local.files.at("/fhss");
    assert(command("set fhss 51,122525,0,16,0,902.275,927.775,125/62.5,7/7,5"));
    assert(usa==hop.plan && local.files.at("/fhss")==legacy);
    assert(command("set fhss 51:18,122525,0,16@910.525,0,905.6,921.2,250/62.5,8/7,5"));
    const auto split=hop.plan;
    assert(split.sf==8 && split.sync_sf==7 && split.count==51);
    auto shared=split; shared.sync_sf=0;
    assert(shared.tag()!=split.tag() && !(shared==split));
    command("get fhss");
    assert(strstr(reply,"250.000/62.500,8/7,5"));
    HopPlan parsed;
    char formatted[144]; split.format(formatted,sizeof formatted);
    assert(HopPlan::parse(formatted,parsed) && parsed==split);
    command("get fhss.sync");
    assert(strstr(reply,"hz=910525000") && (MESH_MINI_FHSS_REPEATER || strstr(reply," bw=62.500 sf=7")));
    const auto record=local.files.at("/fhss");
    assert(record.size()==64 && record[3]=='8' && uint8_t(record[fhss::MixedPlanOffset+1])==0x78);
    assert(fhss::load(boot,&local,100) && boot.data.hopping.plan==split && !boot.data.hopping.strict);
    assert(command("set fhss.strict on") && command("set fhss leader"));
    assert(fhss::load(boot,&local,100) && boot.data.hopping.plan==split && boot.data.hopping.strict);
    auto& h=boot.data.hopping;
    h.beginSync(100,0);
    for(unsigned i=0;i<=50;++i) {
      const auto t=100+i*400;
      h.tick(t+10);
      auto params=boot.data.physicalParams(0);
      assert(params.sf==(i?8:7) && params.bw==(i?250:62.5f));
      h.tick(t+200); params=boot.data.physicalParams(0);
      assert(params.sf==7 && h.targetHz()==910525000 && params.freq==h.targetMHz() && params.bw==62.5f && params.cr==5);
      h.tick(t+390);
      assert(boot.data.physicalParams(0).sf==(i==50?7:8));
    }
    const auto saved=local.files.at("/fhss");
    for(auto* sf: {"8/0","8/4","8/13","/7","8/","8//7","8/7/6","8/7.0","256/7","8/263"}) {
      assert(!command((std::string("set fhss 51,902,928,125,")+sf+",5").c_str()));
      assert(hop.plan==split && local.files.at("/fhss")==saved);
    }
    node.min_sf=7;
    assert(!command("set fhss 51,902,928,125,6/7,5"));
    assert(!command("set fhss 51,902,928,125,7/6,5"));
    node.min_sf=5;
    for(const char* sf: {"5/7","6/7","8/12"}) {
      assert(command((std::string("set fhss 51,902,928,125,")+sf+",5,48").c_str()));
      assert(!hop.plan.sync_bw_hz && hop.plan.preamble==48);
      assert(fhss::load(boot,&local,350) && boot.data.hopping.plan==hop.plan);
      hop.plan.format(formatted,sizeof formatted);
      assert(strstr(formatted,sf) && HopPlan::parse(formatted,parsed) && parsed==hop.plan);
    }
    // With one bandwidth the scanner must still allow the longer sync SF.
    assert(command("set fhss follow"));
    assert(fhss::load(boot,&local,500));
    h.beginSync(500,0);
    h.tick(580); assert(h.targetingSync());
    h.tick(666); assert(!h.targetingSync());
  }
  // Model two networks on the same frequencies, plus a different hop
  // order. Deliver batches of busy-channel interference around clock wrap.
  {
    HopPlan plan;
    assert(HopPlan::parse("51:18@42,122525,0,16,0,905.575,921.175,125/62.5,7,5",plan));
    const uint32_t base=UINT32_MAX-9000;
    FrequencyHopping a, b, rx;
    a.start(plan,Mode::Leader,base);
    for (bool otherOrder : {false,true}) {
      auto foreign=plan;
      if (otherOrder) ++foreign.seed;
      else ++foreign.network;
      b.start(foreign,Mode::Leader,base); b.beginSync(base,0);
      rx.start(plan,Mode::Auto,base); rx.beginSync(base,0);
      assert(a.frequencyHz(1)==b.frequencyHz(otherOrder ? 5 : 1));
      auto send=[&](FrequencyHopping& sender,uint32_t t,unsigned slot) {
        uint8_t raw[7]={0x12,0};
        sender.wrapData(raw,2);
        rx.capture(a.frequencyHz(slot)/1e6f,t+115,100);
        if (!rx.unwrapData(raw,7)) return false;
        assert(raw[0]==0x12 && raw[1]==0);
        return rx.acceptTaggedData(t+115);
      };
      uint8_t request[14];
      assert(b.requestTime(base) && b.writeControl(request,base+50)==8);
      rx.capture(b.targetMHz(),base+150,100); rx.receiveControl(request,8,base+150);
      assert(!rx.exchangePending());
      const auto start=base+800;
      assert(!send(b,start,1) && rx.awaitingLock() && rx.rejected()==2);
      assert(send(a,start,1) && rx.locks()==1);
      for (unsigned i=1;i<=40;++i) {
        const unsigned slot=1+i;
        if (slot==a.syncSlot()) continue;
        assert(!send(b,start+i*400+80,slot));
      }
      assert(!rx.recoveries() && rx.locks()==1);
      // Miss two dozen starts, then acquire a 75 ms shift from two
      // independent tagged hops, with a foreign frame between them.
      assert(!send(a,start+41*400+75,42));
      assert(!send(b,start+42*400+70,43));
      assert(send(a,start+43*400+75,44) && rx.lastAdjustmentMs()==75);
      const auto timeout=start+43*400+75+115+rx.lockHoldMs();
      rx.tick(timeout,false);
      assert(rx.awaitingLock() && rx.losses()==1);
      assert(!send(b,timeout,1) && send(a,timeout+400,2) && rx.locks()==2);
    }
  }
  {
    // Only the first frame of a burst can supply phase. Keep the peer
    // listening on data long enough to hear each follow-up, including
    // across millis() wrap. Losing the first packet cannot create a lock.
    using H=FrequencyHopping;
    const uint32_t base=UINT32_MAX-600;
    HopPlan plan;
    H tx, peer, missed, leader;
    auto begin = [&](H& h, Mode m) {
      h.start(plan,m,base); h.beginSync(base,0); h.tick(base+415);
    };
    begin(tx,Mode::Leader); begin(peer,Mode::Auto);
    begin(missed,Mode::Follow); begin(leader,Mode::Leader);
    const auto freq=tx.targetMHz();
    for (unsigned i=0;i<3;++i) {
      const auto start=base+415+112*i, done=start+107;
      tx.tick(start);
      assert(tx.targetMHz()==freq && tx.canStart(start,false,false,107));
      uint8_t raw[7]={0x12,0};
      tx.wrapData(raw,2);
      assert(raw[0]==(i ? H::ContinuationMarker : H::DataMarker));
      assert(tx.permitsAirtime(start,107));
      tx.sent(start,107);
      assert(!tx.canStart(done+4));
      for (auto* rx : {&peer,&leader,&missed}) {
        if (rx==&missed && !i) continue;
        uint8_t copy[7]; memcpy(copy,raw,sizeof copy);
        rx->capture(freq,done,107);
        assert(rx->unwrapData(copy,7) && copy[0]==0x12);
        assert(rx->acceptTaggedData(done)==(rx==&peer && i==0));
        if (rx!=&missed && i<2) {
          rx->tick(done+15);
          assert(rx->targetMHz()==freq && !rx->canStart(done+15));
        }
      }
      assert(missed.awaitingLock() && !missed.usingDataPhase());
      assert(peer.locks()==1 && !peer.recoveries() && !peer.rejected());
    }
    tx.tick(base+751);
    assert(tx.canStart(base+751,false,false,33));
    assert(!tx.canStart(base+751,false,false,34));
    assert(!tx.canStart(base+751,false,false,401));
    assert(!tx.canStart(base+766)); // Follow-up window has closed.
    for (auto* h : {&tx,&peer,&leader}) {
      h->tick(base+815);
      assert(h->slot()==2 && h->canStart(base+815,false,false,650));
    }
    // Reusing one entry per slot prevents a busy network exhausting
    // the per-frequency history after only 17 slots of short messages.
    for (unsigned i=2;i<=51;++i) {
      for (unsigned j=0;j<3;++j) {
        const uint32_t t=base+400*i+15+112*j;
        tx.tick(t);
        assert(tx.canStart(t,false,false,107) && tx.permitsAirtime(t,107));
        tx.sent(t,107);
      }
    }
    assert(tx.dataStarts()==153 && !tx.airtimeBlocks());
  }
  {
    // Sliding windows charge successful starts only. A plan change or a
    // clock wrap cannot clear a charge on the same physical frequency.
    const uint32_t base=UINT32_MAX-500;
    for (unsigned width : {125000U,250000U}) {
      HopPlan plan; plan.count=10; plan.bw_hz=width;
      FrequencyHopping tx;
      tx.start(plan,Mode::Leader,base); tx.beginSync(base,0); tx.tick(base+415);
      assert(!tx.permitsAirtime(base+415,0) && !tx.permitsAirtime(base+415,UINT32_MAX));
      assert(tx.permitsAirtime(base+415,400) && tx.permitsAirtime(base+415,401));
      tx.sent(base+415,250);
      tx.tick(base+815); assert(tx.permitsAirtime(base+815,400));
      ++plan.network;
      tx.start(plan,Mode::Leader,base+4000); tx.beginSync(base+4000,0); tx.tick(base+4415);
      assert(tx.permitsAirtime(base+4415,150) && !tx.permitsAirtime(base+4415,151));
      assert(!tx.permitsAirtime(base+4415,401));
      tx.sent(base+4415,150);
      const uint32_t expiry=base+415+250+(width==125000 ? 20000 : 10000);
      assert(!tx.permitsAirtime(expiry-1,1) && tx.permitsAirtime(expiry,250));
      assert(!tx.permitsAirtime(expiry,251));
      assert(tx.permitsAirtime(expiry+4000,400));

      // Cross millis() wrap and the old 9-bit duration field. A long
      // packet occupies only its starting center, for its full duration
      // plus the original window, even after the plan changes.
      for (uint32_t duration : {401U, 644U, 9806U, 66000U}) {
        FrequencyHopping slow;
        slow.start(plan,Mode::Leader,base); slow.beginSync(base,0); slow.tick(base+415);
        const uint32_t start=base+415, done=start+duration;
        assert(slow.canStart(start) && slow.permitsAirtime(start,duration));
        slow.sent(start,duration);
        assert(!slow.canStart(start+1));
        slow.start(plan,Mode::Leader,done); slow.beginSync(done,0); slow.tick(done+415);
        const auto release=done+(width==125000 ? 20000 : 10000);
        assert(!slow.permitsAirtime(done+415,1) && !slow.permitsAirtime(release-1,duration));
        assert(slow.permitsAirtime(release,duration));
      }
    }
  }
  {
    FrequencyHopping tx;
    tx.start({},Mode::Leader,0); tx.beginSync(0,0);
    tx.strict=true;
    assert(tx.targetingSync() && tx.dataPreamble(255)==32 && tx.permitsAirtime(10,501));
    tx.tick(415);
    assert(tx.dataPreamble(239)==32 && tx.dataPreamble(240)==28);
    assert(tx.dataPreamble(246)==23 && tx.dataPreamble(250)==18 && tx.dataPreamble(255)==8);
    assert(!tx.permitsAirtime(415,401) && tx.permitsAirtime(415,400));
    uint8_t frame[255]={0x12};
    tx.wrapData(frame,250);
    assert(frame[0]==tx.ContinuationMarker);
    FrequencyHopping legacy;
    legacy.start(tx.plan,Mode::Auto,0); legacy.beginSync(0,0);
    legacy.capture(tx.targetMHz(),815,425);
    assert(legacy.unwrapData(frame,255) && frame[0]==0x12 && !legacy.acceptTaggedData(815));
    assert(!legacy.usingDataPhase());
    tx.sent(415,100);
    assert(tx.inBurst() && tx.dataPreamble(255)==32);
    assert(!tx.canStart(520,false,false,425) && tx.canStart(520,false,false,100));
    tx.tick(815);
    for (const unsigned bw : {62500U,125000U,250000U,500000U})
    for (unsigned sf=5;sf<=12;sf++) for (int cr=5;cr<=8;cr++)
    for (unsigned pre : {8U,16U,32U,48U}) {
      tx.plan.bw_hz=bw; tx.plan.sf=sf; tx.plan.cr=cr; tx.plan.preamble=pre;
      const double sym=1000.0*(1u<<sf)/bw;
      const int de=sym>=16;
      for(int n=2;n<=255;++n) {
        const double blocks=ceil((8.*n-4*sf+(sf<=6?36:44))/(4*(sf-2*de)));
        auto duration=[&](unsigned v){return (v+(sf<=6?6.25:4.25)+8+blocks*cr)*sym;};
        unsigned expected=pre;
        if(duration(pre)>400) {
          expected=pre>32?32:pre;
          while(expected>=8 && duration(expected)>400) --expected;
          if(expected<8) expected=0;
        }
        assert(tx.dataPreamble(n)==expected);
      }
    }
  }
#if MESH_FHSS_ONLY
  static_assert(!RadioProfiles::SupportsSecondary);
  assert(fhss::load(radio,&fs,100) && !h.active() && !r.needsScanService());
  assert(!r.enabled() && !r.canTransmit(1,true) && !r.canCross());
  assert(run("set fhss default") && h.active() && r.needsScanService());
  assert(!strstr(reply,"radio2") && r.transmitMask(0)==1);
  Radio compact_reboot;
  compact_reboot.data.primary = r.primary;
  assert(fhss::load(compact_reboot,&fs,200) && compact_reboot.data.hopping.active());
  assert(run("set fhss off") && !r.needsScanService() && r.canTransmit(0));
  assert(!r.enabled() && !r.canTransmit(1,true) && !r.canCross());
  assert(r.secondary.params == saved.params && r.secondary.mode == saved.mode);
  return 0;
#endif
  assert(fhss::load(radio,&fs,100) && !h.active() && r.enabled());
  assert(run("set fhss default") && h.plan.count == 64);
  r.resume_mode=h.mode;
  h.start(h.plan,Mode::Off,100);
  r.primary_temporary=true;
  run("get fhss");
  assert(strstr(reply,"auto paused tempradio radio2=off"));
  assert(run("set fhss.scan 12"));
  Radio rebooted;
  assert(fhss::load(rebooted,&fs,200) && rebooted.data.hopping.mode==Mode::Auto);
  assert(run("set fhss off") && !r.hoppingPaused() && !r.hoppingActive());
  r.primary_temporary=false;
  assert(run("set fhss.scan default") && run("set fhss default"));
  assert(!r.enabled() && !r.canTransmit(1,true) && !r.canCross() && r.transmitMask(0)==1);
  assert(r.secondary.params == saved.params && r.secondary.mode == saved.mode);
  assert(run("set fhss 50,,902,928,125,7,5"));
  const auto before=r.generation[0];
  const uint32_t expected[] = {902260000,912140000,918380000,927740000,923580000,904340000};
  for (unsigned i=0;i<6;i++) assert(h.frequencyHz(i)==expected[i]);
  assert(run("set fhss 50,default,902,928,125,7,5"));
  assert(before==r.generation[0]);
  for (unsigned i=0;i<6;i++) assert(h.frequencyHz(i)==expected[i]);
  for (const char* same : {"50,902,928,125,7,5","50,,,902,928,125,7,5","50,1,0,902,928,125,7,5",
                           "50,default,default,902,928,125,7,5"}) {
    assert(run((std::string("set fhss ")+same).c_str()));
    assert(before==r.generation[0]);
    for (unsigned i=0;i<50;i++) assert(h.plan.centerHz(i)==902260000+i*520000);
  }
  assert(run("set fhss 50,,42,902,928,125,7,5"));
  const auto spaced = h.plan;
  const uint32_t centers[] = {902260000,902722000,903389000,903884000,904235000,904682000};
  for (unsigned i=0;i<6;i++) {
    assert(spaced.centerHz(i)==centers[i]);
    assert(h.frequencyHz(i)==spaced.centerHz((expected[i]-902260000)/520000));
  }
  run("get fhss"); assert(strstr(reply, "50,1,42,902.000,928.000,125.000,7,5"));
  assert(run("set fhss 50,2,42,902,928,125,7,5"));
  for (unsigned i=0;i<50;i++) assert(h.plan.centerHz(i)==spaced.centerHz(i));
  assert(run("set fhss 50,902,928,125,7,5"));
  assert(h.plan.seed==1 && !h.plan.spacing_seed && h.frequencyHz(1)==expected[1]);
  assert(run("set fhss 64,902.125,927.875,62.5,12,6"));
  assert(h.plan.seed==1 && !h.plan.spacing_seed && h.plan.bw_hz==62500 && h.plan.low_khz==902125);
  assert(run("set fhss 50,4294967295,4294967295,902,928,125,7,5"));
  Radio seeded;
  run("get fhss.scan"); assert(!strcmp(reply,"> 60"));
  const auto scan_gen = r.generation[0];
  const auto scan_tag = h.plan.tag();
  for (auto val : {"", "-1", "3601", "0.1", "12s", "4294967296"})
    assert(!run((std::string("set fhss.scan ")+val).c_str()));
  for (unsigned seconds : {0U, 1U, 3600U}) {
    assert(run((std::string("set fhss.scan ")+std::to_string(seconds)).c_str()));
    assert(h.scan_seconds==seconds && h.plan.tag()==scan_tag && r.generation[0]==scan_gen);
    assert(fhss::load(seeded,&fs,200) && seeded.data.hopping.scan_seconds==seconds);
    assert(seeded.data.hopping.plan==h.plan);
  }
  assert(run("set fhss.scan default") && h.scan_seconds==60);
  run("get fhss.pulse"); assert(!strcmp(reply,"> 60"));
  for (auto val : {"", "-1", "3601", "0.1", "12s", "4294967296"})
    assert(!run((std::string("set fhss.pulse ")+val).c_str()));
  for (unsigned seconds : {0U,1U,3600U}) {
    assert(run((std::string("set fhss.pulse ")+std::to_string(seconds)).c_str()));
    assert(h.pulse_seconds==seconds && h.plan.tag()==scan_tag && r.generation[0]==scan_gen);
    assert(fhss::load(seeded,&fs,200) && seeded.data.hopping.pulse_seconds==seconds);
    assert(seeded.data.hopping.plan==h.plan && seeded.data.hopping.scan_seconds==60);
  }
  assert(run("set fhss.pulse default") && h.pulse_seconds==60);
  assert(fhss::load(seeded,&fs,200) && seeded.data.hopping.plan==h.plan);
  run("get fhss.sync"); assert(strstr(reply,"hz=902260000 cycle=20000ms"));
  assert(run("fhss.sync") && run("fhss.sync") && strstr(reply,"already pending"));
  assert(run("set fhss 50,0,902,928,125,7,5"));
  assert(h.plan.seed==0 && h.frequencyHz(0)==expected[0] && h.frequencyHz(1)!=expected[1]);
  assert(run("set fhss 64,,902,928,125,12,5"));
  assert(h.plan.sf==12 && h.active());
  assert(run("set fhss 64,4294967295,902.125,927.875,62.5,7,6"));
  assert(h.plan.seed==UINT32_MAX && h.plan.bw_hz==62500);
  assert(r.physicalParams(0).freq==h.targetMHz() && r.physicalParams(0).cr==6);
  run("get fhss");
  assert(strstr(reply,"64,4294967295,902.125,927.875,62.500,7,6 auto search"));
  auto good=fs.files.at("/fhss");
  Radio reboot;
  assert(fhss::load(reboot,&fs,12) && reboot.data.hopping.mode==Mode::Auto);
  for (uint8_t i=0;i<64;i++) assert(h.frequencyHz(i)==reboot.data.hopping.frequencyHz(i));
  const auto generation=r.generation[0];
  for (const char* bad: {"1,,902,928,125,7,5","129,,902,928,125,7,5","64,4294967296,902,928,125,7,5",
      "64,-1,902,928,125,7,5","64,,928,902,125,7,5","64,,902,903,125,7,5",
      "64,,902,928,7,125,5","64,,902,928,125,7,5,","64,,902,928,125,7,5garbage",
      "64,,902,928,125,13,5","64,,902,928,100,7,5","64,,942,988,125,7,5",
      "64,,902.0001,928,125,7,5","64,,902,928,125,7,9","64,,902,928,125,7",
      "50,,4294967296,902,928,125,7,5","50,,bad,902,928,125,7,5","50,,3,902,908.25,125,7,5"}) {
    assert(!run((std::string("set fhss ")+bad).c_str()));
    assert(fs.files.at("/fhss")==good && r.generation[0]==generation);
  }
  fs.fail_write=true;
  assert(!run("set fhss.scan 45") && h.scan_seconds==60 && fs.files.at("/fhss")==good);
  assert(!run("set fhss off") && h.active() && fs.files.at("/fhss")==good);
  fs.fail_write=false;
  fs.files.at("/fhss")[4]^=1;
  Radio corrupt;
  assert(!fhss::load(corrupt,&fs,1) && !corrupt.data.hopping.active());
  assert(run("set fhss off") && r.enabled() && r.canTransmit(1,true) && r.canCross());
  assert(r.physicalParams(0)==r.primary && r.secondary.params==saved.params);
  assert(fhss::load(reboot,&fs,12) && !reboot.data.hopping.active());
  assert(run("set fhss on") && h.plan.seed==UINT32_MAX);

  // Retain the seed permutation. Reserve the selected RF channel's slot
  // and release slot 0 for ordinary data on non-default plans.
  {
    assert(run("set fhss 50,122525,902,928,125,7,5"));
    auto legacy=h.plan;
    assert(legacy.tag()==0xd03cd472 && h.frequencyHz(1)==922540000);
    assert(fs.files.at("/fhss")[3]=='1');
    assert(run("set fhss 50,122525,0,39,902,928,125,7,5"));
    assert(h.plan.sync_channel==39 && h.syncSlot()==1 && h.plan.tag()!=legacy.tag());
    assert(h.frequencyHz(0)==902260000 && h.targetHz()==922540000);
    const auto customTag=h.plan.tag();
    run("get fhss.sync"); assert(strstr(reply,"hz=922540000 cycle=20000ms channel=39 slot=1"));
    run("get fhss"); assert(strstr(reply,"50,122525,0,39,0,902.000,928.000,125.000,7,5"));
    const auto changed=r.generation[0];
    assert(run("set fhss 50,122525,,39,0,902,928,125,7,5") && changed==r.generation[0]);
    assert(run("set fhss 50,122525,0,39,1,902,928,125,7,5"));
    assert(changed!=r.generation[0] && h.plan.overlap && h.plan.tag()!=customTag);
    assert(run("set fhss 50,122525,0,7,1,902,906,125,7,5"));
    assert(h.plan.centerHz(0)==902062500 && h.plan.centerHz(49)==905937500);
    for(unsigned j=1;j<50;j++) {
      const auto gap=h.plan.centerHz(j)-h.plan.centerHz(j-1);
      assert(gap>0 && gap<125000);
    }
    assert(run("set fhss.scan 17") && run("set fhss follow"));
    const auto dense=fs.files.at("/fhss");
    assert(dense.size()==64 && dense[3]=='3' && uint8_t(dense[59])==135);
    assert(fhss::load(reboot,&fs,100));
    const auto& copy=reboot.data.hopping;
    assert(copy.plan==h.plan && copy.scan_seconds==17 && copy.mode==Mode::Follow);
    assert(copy.targetHz()==h.plan.centerHz(7));
    for(auto bad : {"50,1,0,50,902,928,125,7,5","50,1,0,256,902,928,125,7,5",
                    "50,1,0,-1,902,928,125,7,5","50,1,0,1,2,902,928,125,7,5",
                    "50,1,0,0,1.0,902,928,125,7,5","50,1,0,7,0,902,906,125,7,5",
                    "50,1,0,7,1,902,902.125,125,7,5","50,1,0,7,1,902,902.1,125,7,5"}) {
      assert(!run((std::string("set fhss ")+bad).c_str()));
      assert(fs.files.at("/fhss")==dense && copy.plan==h.plan);
    }
    fs.fail_write=true;
    assert(!run("set fhss default") && h.plan==copy.plan);
    assert(!run("set fhss.pulse 0") && h.pulse_seconds==60);
    fs.fail_write=false;
    assert(run("set fhss.pulse 75"));
    assert(run("set fhss 128,4294967295,4294967295,127,1,902,908,125,7,5"));
    assert(fs.files.at("/fhss").size()==64 && fs.files.at("/fhss")[3]=='4');
    assert(fhss::load(reboot,&fs,200) && copy.plan==h.plan && copy.plan.options()==255);
    assert(copy.pulse_seconds==75 && copy.scan_seconds==17);
    assert(run("set fhss.scan 18") && fhss::load(reboot,&fs,200));
    assert(copy.pulse_seconds==75 && copy.scan_seconds==18);
    assert(run("set fhss.pulse default"));
    assert(fs.files.at("/fhss")[3]=='3' && fhss::load(reboot,&fs,200));
    assert(copy.pulse_seconds==60 && copy.plan==h.plan);
    assert(copy.targetHz()==copy.plan.centerHz(127));
    char csv[64];
    h.plan.format(csv,sizeof csv);
    HopPlan parsed;
    assert(HopPlan::parse(csv,parsed) && parsed==h.plan);
    assert(run("set fhss off") && run("set fhss on") && copy.plan==h.plan);
    assert(run("set fhss 50,122525,42,902,928,125,7,5"));
    assert(!h.plan.options() && fs.files.at("/fhss")[3]=='2');
    assert(run("set fhss.scan default"));
    assert(run("set fhss 50,122525,0,default,default,902,928,125,7,5"));
    assert(h.plan==legacy && fs.files.at("/fhss")[3]=='1');
    const auto primary = r.primary;
    const auto generation = r.generation[0];
    const auto record = fs.files.at("/fhss");
    run("get fhss");
    const std::string original_reply(reply);
    for (const auto* suffix : {"32", "auto", "0", "default"}) {
      assert(run((std::string("set fhss 50,122525,902,928,125,7,5,")+suffix).c_str()));
      assert(h.plan==legacy && h.plan.tag()==legacy.tag() && fs.files.at("/fhss")==record);
      run("get fhss");
      assert(original_reply==reply && r.generation[0]==generation);
    }
    for (const char* cmd : {"get radio","get radio2","set radio 909.5,62.5,7,5,32","set radio2 910.5,500,8,5,rxtx,88"})
      assert(!fhss::handle(radio,&fs,cmd,reply,sizeof reply));
    assert(run("set fhss 50,122525,902,928,125,7,5,48"));
    assert(h.plan.preamble==48 && r.physicalParams(0).preamble==32);
    assert(h.plan.tag()!=legacy.tag() && fs.files.at("/fhss")[3]=='5');
    run("get fhss"); assert(strstr(reply,"50,122525,902.000,928.000,125.000,7,5,48 "));
    assert(fhss::load(reboot,&fs,200) && copy.plan==h.plan);
    assert(run("set fhss off") && r.physicalParams(0)==primary && r.physicalParams(1)==saved.params);
    assert(r.secondary.mode==saved.mode && run("set fhss on") && r.physicalParams(0).preamble==32);
    for (auto* bad: {"1","7","65529","65536","9.5","-8","48,32",""}) {
      assert(!run((std::string("set fhss 50,122525,902,928,125,7,5,")+bad).c_str()));
      assert(h.plan.preamble==48);
    }
    assert(run("set fhss 50,902,928,125,7,8") && h.plan.cr==8 && h.plan.preamble==32);
    assert(run("set fhss 50,902,928,125,7,8,8") && h.plan.preamble==8);
    assert(run("set fhss.pulse 12") && run("set fhss.scan 42"));
    assert(run("set fhss 128,4294967295,4294967295,127,1,902,908,125,7,5,65528"));
    assert(run("set fhss follow") && fs.files.at("/fhss").size()==64);
    assert(fhss::load(reboot,&fs,300) && copy.plan==h.plan && copy.plan.preamble==65528);
    assert(copy.pulse_seconds==12 && copy.scan_seconds==42 && copy.mode==Mode::Follow);
    char long_csv[74];
    h.plan.format(long_csv,sizeof long_csv);
    assert(HopPlan::parse(long_csv,parsed) && parsed==h.plan);
    assert(run("set fhss.pulse default") && run("set fhss.scan default"));
    assert(run("set fhss 50,122525,902,928,125,7,5") && h.plan==legacy);
  }

  // Slot zero now carries ordinary packets. Reject a control on the wrong
  // RF channel and one with a mismatched overlap setting on the right channel.
  {
    HopPlan plan;
    assert(HopPlan::parse("50,122525,0,39,902,928,125,7,5",plan));
    FrequencyHopping sender,listener;
    sender.start(plan,Mode::Auto,0); sender.beginSync(0,0);
    assert(sender.requestTime(0));
    uint8_t req[8];
    assert(sender.writeControl(req,50)==8);
    listener.start(plan,Mode::Follow,0); listener.beginSync(0,0);
    // Use the same Hz-to-MHz conversion as the driver cache.
    const float dataMHz=listener.frequencyHz(0)/1000000.0f;
    const float syncMHz=listener.targetMHz();
    listener.capture(dataMHz,150,100); listener.receiveControl(req,sizeof req,150);
    assert(listener.scanning());
    listener.capture(syncMHz,150,100); assert(!listener.acceptTaggedData(150));
    listener.capture(dataMHz,200,100); assert(listener.acceptTaggedData(200));
    assert(listener.slot()==0 && !strcmp(listener.status(),"tentative"));
    plan.overlap=true;
    listener.start(plan,Mode::Follow,0); listener.beginSync(0,0);
    listener.capture(syncMHz,150,100); listener.receiveControl(req,sizeof req,150);
    assert(listener.scanning());
  }

  HopPlan p;
  for (unsigned count=2;count<=HopPlan::MaxChannels;count++) {
    p.count=count;
    for (unsigned seed : {0U,1U,42U,UINT32_MAX}) {
      p.spacing_seed=seed;
      h.start(p,Mode::Leader,0);
      assert(h.frequencyHz(0)==p.centerHz(0));
      assert(p.centerHz(0)>=902000000+p.bw_hz/2);
      for (unsigned i=1;i<count;i++) assert(p.centerHz(i)>=p.centerHz(i-1)+p.bw_hz);
      assert(p.centerHz(count-1)<=928000000-p.bw_hz/2);
    }
    p.spacing_seed=0;
    const uint32_t start=UINT32_MAX-112;
    h.start(p,Mode::Leader,start);
    std::set<uint32_t> frequencies;
    for (unsigned i=0;i<count;i++) {
      uint32_t t=start+400*i;
      h.tick(t);
      assert(h.slot()==i && h.frequencyHz(i)>902000000 && h.frequencyHz(i)<928000000);
      frequencies.insert(h.frequencyHz(i));
      assert(!h.canStart(t+9) && h.canStart(t+10) && h.canStart(t+19) && !h.canStart(t+20));
      h.sent(t+10);
      assert(!h.canStart(t+15));
    }
    assert(frequencies.size()==count);
    h.tick(start+400*count*3);
    assert(h.slot()==0);
  }

  // Originating traffic, passive discovery and independent uptime clocks.
  p=HopPlan{};
  h.start(p,Mode::Auto,123);
  h.requestStart(200,120);
  h.tick(369); assert(!h.canStart(369));
  h.tick(370); assert(h.canStart(380) && h.slot()==0);
  FrequencyHopping peer;
  peer.start(p,Mode::Auto,0);
  peer.requestStart(5000,300);
  peer.capture(h.targetMHz(), 5115,100);
  peer.acceptTaggedData(5116);
  peer.tick(5410); h.tick(780);
  assert(peer.canStart(5410) && peer.targetMHz()==h.targetMHz());
  peer.tick(5116+peer.MinHoldMs); assert(peer.needsStart() && !peer.canStart(5126+peer.MinHoldMs));

  // A busy originator does not restart at slot zero after 90 seconds.
  for (unsigned i=1;i<500;i++) {
    h.tick(370+i*400);
    assert(h.slot()==i%64 && h.canStart(380+i*400));
    h.sent(380+i*400);
  }
  h.tick(300000);
  assert(h.needsStart());
  h.requestStart(300000,0);
  h.tick(300050);
  assert(h.slot()==500%64);

  // Strict followers require a second distinct, in-phase slot.
  peer.start(p,Mode::Follow,0);
  peer.tick(10); assert(peer.slot()==1);
  peer.capture(800.f,115,100); peer.acceptTaggedData(116);
  assert(!strcmp(peer.status(),"search"));
  peer.capture(peer.targetMHz(),115,100); peer.acceptTaggedData(116);
  peer.capture(peer.targetMHz(),115,100); peer.acceptTaggedData(117);
  assert(!strcmp(peer.status(),"tentative"));
  peer.tick(410); assert(!peer.canStart(410));
  peer.capture(peer.targetMHz(),565,100); peer.acceptTaggedData(566);
  assert(!strcmp(peer.status(),"tentative"));
  peer.tick(801);
  peer.capture(peer.targetMHz(),919,100); peer.acceptTaggedData(921);
  assert(!strcmp(peer.status(),"locked"));
  peer.tick(1211); assert(peer.canStart(1211));
  peer.tick(921+peer.MinHoldMs);
  assert(!peer.canStart(931+peer.MinHoldMs) && !strcmp(peer.status(),"search"));

  // Measure freshness from RX_DONE. A packet can span several hops, an
  // entire permutation, and the 32-bit millisecond rollover.
  for (uint32_t air : {371U, 400U, 401U, 1030U, 26300U}) {
    const uint32_t start = UINT32_MAX - 200;
    h.start(p, Mode::Leader, start);
    peer.start(p, Mode::Follow, start);
    const uint32_t done = start + 15 + air;
    peer.capture(h.targetMHz(), done, air);
    peer.acceptTaggedData(done + 1);
    h.tick(done + 1);
    assert(!strcmp(peer.status(),"tentative") && peer.slot()==h.slot());
    peer.capture(h.frequencyHz(0)/1000000.0f, done, air);
    peer.acceptTaggedData(done + 2);
    assert(!strcmp(peer.status(),"tentative"));
    const uint32_t next = start + ((air + 16)/400 + 1)*400;
    h.tick(next);
    const float tx = h.targetMHz();
    const uint32_t end = next + 15 + air;
    peer.tick(end);
    peer.capture(tx, end, air);
    peer.acceptTaggedData(end + 1);
    h.tick(end + 1);
    assert(!strcmp(peer.status(),"locked") && peer.targetMHz()==h.targetMHz());
  }
  peer.start(p,Mode::Auto,0);
  peer.capture(peer.targetMHz(),1250,1200);
  peer.acceptTaggedData(1650);
  assert(!strcmp(peer.status(),"search"));

  // Late payload energy can guide RX only. Simulate an 8 dB rise on
  // the second visit to slot 1, just before the millisecond rollover.
  {
    FrequencyHopping rx;
    HopPlan bench;
    bench.count=50; bench.seed=122525;
    const uint32_t start=UINT32_MAX-1450;
    rx.start(bench,Mode::Follow,start,4711);
    rx.beginSync(start,0);
    uint32_t now=start;
    auto step=[&](uint32_t ms) {
      now+=ms;
      rx.tick(now);
      rx.tuned(now,7);
    };
    for (int slot=1;slot<50;slot++) {
      assert(rx.slot()==0 && !rx.scanSampleDue(now+20,7));
      step(20);
      assert(rx.slot()==slot && !rx.scanSampleDue(now+6,7));
      assert(rx.scanSampleDue(now+7,7));
      rx.scanSignal(now+7,-112);
      step(7);
    }
    assert(!rx.scanHints());
    step(20);
    assert(rx.slot()==1);
    auto weak=rx;
    weak.scanSignal(now+7,0);
    assert(weak.scanSamples()==49);
    weak.scanSignal(now+7,-105);
    assert(!weak.scanHints());
    rx.scanSignal(now+7,-104);
    step(7);
    assert(rx.scanHints()==1 && rx.slot()==0);
    FrequencyHopping noise=rx;
    // 164 ms after a missed start, the next preamble is 236 ms away.
    // The ordinary scan would already have advanced to slot 10.
    for(int i=0; i<=8; i++) {
      assert(rx.slot()==0);
      step(20);
      assert(rx.slot()==2);
      assert(!rx.canStart(now) && !rx.controlDue(now));
      if (i!=8) step(7);
    }
    assert(!strcmp(rx.status(),"search") && !rx.lastEpoch() && !rx.lockHoldMs());
    rx.capture(rx.targetMHz(),now+80,80);
    assert(rx.acceptTaggedData(now+80) && !strcmp(rx.status(),"tentative"));
    rx.tick(now+400);
    assert(rx.slot()==3 && !rx.scanSampleDue(now+400,7));
    rx.capture(rx.targetMHz(),now+480,80);
    assert(rx.acceptTaggedData(now+480) && !strcmp(rx.status(),"locked"));
    // No decoded packet. A constant interferer cannot extend the hint,
    // starve the ordinary sweep or make a passive follower transmit.
    const auto burst=now-236;
    std::set<uint8_t> visited;
    uint8_t previous=0, lastData=0;
    uint32_t visits=0, lastVisit=0, sweeps=0;
    const auto expiry=noise.cycleMs()+3*noise.SlotMs;
    for (uint32_t t=0;t<expiry+2000;t++) {
      if (noise.scanSampleDue(burst+t,7))
        noise.scanSignal(burst+t,noise.slot()==1 ? -97 : -112);
      noise.tick(burst+t);
      if (noise.slot()!=previous) {
        assert(!previous || !noise.slot());
        noise.tuned(burst+t,7);
        if (noise.slot() && t<noise.SlotMs) {
          // A 32-symbol SF7/BW125 preamble is 32.768 ms. The previous
          // alternating scan left a full preamble between visits.
          assert(noise.slot()==2 && t-lastVisit<33);
          lastVisit=t;
          ++visits;
        } else if (noise.slot() && t>=noise.SlotMs && t<2*noise.SlotMs && noise.slot()!=3) {
          ++sweeps;
        }
        if (t>=expiry && noise.slot()) {
          if (lastData) assert(noise.slot()==(lastData%49)+1);
          lastData=noise.slot();
          visited.insert(noise.slot());
        }
        previous=noise.slot();
      }
      assert(!noise.canStart(burst+t) && !noise.controlDue(burst+t));
    }
    assert(visits>=14 && sweeps>=5);
    assert(visited.size()==49 && noise.scanHints()==1 && noise.scanning());
    noise.start(bench,Mode::Auto,now);
    assert(noise.scanHints()==0 && noise.scanSamples()==0);
  }
  // The same channel recurs after the configured cycle, even with a
  // nonzero sync channel, an uneven shuffle and a millis() wrap.
  for (uint8_t count : {50,64,128}) {
    HopPlan plan;
    plan.count=count; plan.seed=122525; plan.sync_channel=7;
    FrequencyHopping rx;
    uint32_t now=UINT32_MAX-10000;
    rx.start(plan,Mode::Follow,now,4711);
    rx.beginSync(now,0);
    const auto sync=rx.syncSlot();
    const auto slot=(sync+1)%count;
    for (int i=0;i<count;i++) {
      assert(rx.slot()==sync);
      rx.tick(now+=20);
      assert(rx.slot()!=sync);
      rx.scanSignal(now+6,i==count-1 ? -79 : -112);
      rx.tick(now+=6);
    }
    assert(rx.scanHints()==1);
    const uint32_t burst=now;
    int matches=0;
    for(uint32_t t=1;t<rx.cycleMs();t++) {
      auto prev=rx.slot();
      rx.tick(burst+t);
      if (prev!=rx.slot() && rx.slot()!=sync && t>rx.cycleMs()-350 && rx.slot()==slot)
        matches++;
    }
    // More than a single chance visit from the ordinary sweep.
    assert(matches>=4 && rx.scanning() && !rx.lastEpoch());
    assert(!rx.canStart(burst+rx.cycleMs()+10));
    assert(!rx.requestTime(burst+rx.cycleMs()));
  }
  // Listen across the entire plan, including uint32_t clock rollover.
  {
    FrequencyHopping scanner;
    const uint32_t at=UINT32_MAX-23000;
    p.count=50;
    scanner.start(p,Mode::Auto,at);
    scanner.beginSync(at,123);
    std::set<uint32_t> visited;
    for (uint32_t ms=0; ms<60000; ++ms) {
      scanner.tick(at+ms);
      scanner.requestStart(at+ms,0);
      assert(!scanner.controlDue(at+ms) && !scanner.canStart(at+ms));
      visited.insert(scanner.targetHz());
    }
    assert(visited.size()==p.count && !strcmp(scanner.syncStatus(),"scanning"));
    scanner.tick(at+60000);
    assert(!strcmp(scanner.syncStatus(),"request") && scanner.slot()==0);
    assert(!scanner.controlDue(at+60172) && scanner.controlDue(at+60173));
    // Inject an ordinary frame on each data frequency only once the sweep
    // actually visits it. Acquisition must follow the next hop without a request.
    HopPlan bench=p;
    bench.seed=122525;
    const auto listen=RadioProfiles::hopListenUs(bench);
    for (uint32_t delay : {0U,3U,6U,9U,12U}) {
      for (unsigned channel=1; channel<bench.count; ++channel) {
        scanner.start(bench,Mode::Auto,at,listen);
        scanner.beginSync(at,123);
        uint32_t now=at;
        while (scanner.slot()!=channel) {
          auto previous=scanner.targetHz();
          scanner.tick(++now);
          if (previous!=scanner.targetHz()) { now+=delay; scanner.tuned(now); }
          assert(now-at<60000 && !scanner.controlDue(now));
        }
        assert(scanner.targetHz()==scanner.frequencyHz(channel));
        scanner.capture(scanner.targetMHz(),now+109,109);
        assert(scanner.acceptTaggedData(now+109) && !strcmp(scanner.status(),"locked"));
        scanner.tick(now+400);
        assert(scanner.slot()==(channel+1)%bench.count);
        scanner.tick(at+61000);
        assert(!scanner.controlDue(at+62000) && !strcmp(scanner.syncStatus(),"idle"));
      }
    }
    scanner.scan_seconds=4;
    scanner.start(p,Mode::Auto,at); scanner.beginSync(at,0);
    scanner.tick(at+3999); assert(!scanner.controlDue(at+4100));
    scanner.tick(at+4000); assert(scanner.controlDue(at+4050));
    // An ordinary packet heard before (or during) the request jitter wins.
    for (unsigned when : {500U,4000U}) {
      scanner.start(p,Mode::Auto,at); scanner.beginSync(at,0);
      scanner.tick(at+when);
      scanner.capture(scanner.frequencyHz(8)/1000000.f,at+when,100);
      assert(scanner.acceptTaggedData(at+when));
      scanner.tick(at+when+20000);
      assert(!strcmp(scanner.status(),"locked") && !strcmp(scanner.syncStatus(),"idle"));
      const auto expired=at+when+scanner.MinHoldMs;
      scanner.tick(expired);
      assert(scanner.scanning());
      scanner.tick(expired+3999); assert(scanner.scanning());
      scanner.tick(expired+4000); assert(!scanner.scanning() && scanner.controlDue(expired+4050));
    }
    scanner.start(p,Mode::Auto,at); scanner.beginSync(at,0); scanner.tick(at+200);
    assert(scanner.requestTime(at+200) && scanner.slot()==0 && scanner.controlDue(at+250));
    uint8_t ask[8];assert(scanner.writeControl(ask,at+250)==8);
    scanner.start(p,Mode::Follow,at); scanner.beginSync(at,0);
    for (auto ms : {100U,1000U}) {
      scanner.capture(scanner.frequencyHz(0)/1000000.f,at+ms,50);
      scanner.receiveControl(ask,8,at+ms);
    }
    scanner.tick(at+20499); assert(scanner.slot()==0 && !scanner.controlDue(at+20499));
    scanner.tick(at+20500); assert(scanner.scanning() && !scanner.canStart(at+20510));
  }
  using Time = FrequencyHopping::Clock;
  const uint32_t utc = 1798000000;
  // A quiet network needs only a normal time reply. Test a nonzero sync
  // channel across millis() wrap with two senders and a passive listener.
  {
    HopPlan plan;
    assert(HopPlan::parse("50,122525,0,39,902,928,125,7,5",plan));
    const uint32_t at=UINT32_MAX-30000, first=at+60000;
    FrequencyHopping leader,other,passive;
    leader.start(plan,Mode::Leader,at); leader.beginSync(at,0);
    other.start(plan,Mode::Leader,at); other.beginSync(at,200);
    passive.start(plan,Mode::Follow,at); passive.beginSync(at,0);
    uint8_t pulse[14];
    leader.setClock(Time::GPS,utc,at);
    leader.tick(at+40010); assert(!leader.controlDue(at+40010));
    leader.tick(first+10);
    assert(!leader.controlDue(first+10)); // stale clock sample
    for (auto source : {Time::Local,Time::None}) {
      leader.setClock(source,utc,first);
      assert(!leader.controlDue(first+10));
    }
    leader.setClock(Time::GPS,0,first); assert(!leader.controlDue(first+10));
    leader.setClock(Time::GPS,utc,first);
    leader.pulse_seconds=0; assert(!leader.controlDue(first+10));
    leader.pulse_seconds=60;
    assert(!leader.controlDue(first+9) && leader.controlSize()==14);
    other.setClock(Time::USB,utc,first); other.tick(first+10);
    assert(!other.controlDue(first+10) && other.controlDue(first+210));
    for (unsigned i=0;i<3;++i) {
      const auto t=first+i*60000;
      leader.tick(t+10); leader.setClock(Time::GPS,utc+i*60,t);
      assert(leader.slot()==1 && leader.writeControl(pulse,t+10)==14);
      assert(pulse[3]==1 && pulse[12]==10 && !pulse[13]);
      leader.controlSent(t+10,80);
      assert(!leader.dataStarts() && !leader.controlDue(t+200));
      for (auto rx : {&passive,&other}) {
        rx->capture(leader.targetMHz(),t+90,80);
        rx->receiveControl(pulse,14,t+90);
        assert(rx->lastEpoch()==utc+i*60);
        rx->tick(t+210); rx->setClock(Time::USB,utc+i*60,t+210);
        assert(!rx->controlDue(t+210));
      }
      assert(!strcmp(passive.status(),i ? "locked" : "tentative"));
    }
    // TX and RX on data hops both suppress the next otherwise due pulse.
    for (bool transmit : {false,true}) {
      leader.start(plan,Mode::Leader,at); leader.beginSync(at,0);
      leader.tick(at+40410);
      if (transmit) leader.sent(at+40410);
      else {
        leader.capture(leader.targetMHz(),at+40510,100);
        assert(!leader.acceptTaggedData(at+40510)); // fixed leader keeps its phase
      }
      for (unsigned ms : {60010U,80010U,100010U,120010U}) {
        leader.tick(at+ms); leader.setClock(Time::MQTT,utc,at+ms);
        assert(leader.controlDue(at+ms)==(ms==120010));
      }
    }
    // An ordinary request for sync must still take priority over the pulse.
    assert(leader.requestTime(at+120010));
    assert(leader.writeControl(pulse,at+120060)==8 && !pulse[3]);
  }
  // The first two eligible sync slots may be 102.4 seconds apart.
  // A follower can still lock, and an Auto radio that heard data during
  // its request jitter sends a timestamp rather than a stale request.
  {
    HopPlan plan; plan.count=128;
    FrequencyHopping tx,rx;
    tx.start(plan,Mode::Auto,0); tx.beginSync(0,0);
    assert(tx.requestTime(0));
    tx.capture(tx.frequencyHz(1)/1000000.f,515,100);
    assert(tx.acceptTaggedData(515) && tx.controlSize()==14);
    rx.start(plan,Mode::Follow,0); rx.beginSync(0,0);
    for (unsigned i=1;i<=4;++i) {
      const auto t=2*i*tx.cycleMs()+10;
      tx.tick(t); tx.setClock(Time::USB,utc+i*102,t);
      uint8_t pulse[14];
      assert(tx.writeControl(pulse,t)==14 && pulse[3]==2);
      tx.controlSent(t,80);
      assert(!tx.lastEpoch() && tx.lockHoldMs()==180000);
      rx.capture(tx.targetMHz(),t+80,80); rx.receiveControl(pulse,14,t+80);
      assert(!strcmp(rx.status(),i==1 ? "tentative" : "locked"));
    }
  }
  // The sync channel is an RF bin. Exercise every possible reserved
  // slot, including the wrap from the last slot to data in slot 0.
  for (unsigned count : {2U,50U,128U}) {
    HopPlan plan;
    plan.seed=122525; plan.count=count;
    const uint32_t base=UINT32_MAX-210;
    for(unsigned ch=0;ch<count;++ch) {
      plan.sync_channel=ch;
      FrequencyHopping a,b;
      a.start(plan,Mode::Auto,base); a.beginSync(base,0);
      b.start(plan,Mode::Follow,base); b.beginSync(base,0);
      const auto sync=a.syncSlot();
      const auto next=(sync+1)%count;
      assert(a.slot()==sync && b.targetHz()==plan.centerHz(ch));
      std::set<unsigned> seen;
      for(unsigned j=0;j<count-1;++j) {
        a.tick(base+40*j+20);
        assert(a.slot()!=sync && seen.insert(a.slot()).second);
        a.tick(base+40*j+40); assert(a.slot()==sync);
      }
      const auto t=base+count*40;
      a.tick(t+20);
      assert(a.slot()==next && a.requestTime(t+20));
      uint8_t request[8];
      assert(a.slot()==sync && a.writeControl(request,t+70)==8);
      b.capture(b.targetMHz(),t+130,60); b.receiveControl(request,sizeof request,t+130);
      assert(!strcmp(b.syncStatus(),"listening") && b.slot()==sync);
      b.start(plan,Mode::Leader,t); b.beginSync(t,0);
      b.setClock(Time::USB,utc,t);
      b.capture(b.targetMHz(),t+130,60); b.receiveControl(request,sizeof request,t+130);
      uint8_t response[14];
      assert(b.writeControl(response,t+150)==14);
      a.controlSent(t+70,60);
      a.capture(a.targetMHz(),t+230,80); a.receiveControl(response,sizeof response,t+230);
      assert(a.lastEpoch()==utc && a.slot()==sync && !strcmp(a.status(),"locked"));
      assert(!a.canStart(t+230,true));
      a.tick(t+383); assert(a.targetHz()==plan.centerHz(ch));
      a.tick(t+384); assert(a.targetHz()==a.frequencyHz(next) && a.slot()==sync);
      assert(!a.canStart(t+394,true));
      a.tick(t+410); assert(a.slot()==next && a.canStart(t+410));
      a.sent(t+410); assert(a.lastTxSlot()==next);
      a.tick(t+410+FrequencyHopping::MinHoldMs);
      assert(a.scanning() && a.slot()==sync);
    }
  }
  // Keep the selected band edges and strict frequency ordering even with
  // overlaps, randomized offsets, and the maximum allowed channel count.
  for(unsigned count=2;count<=128;++count) {
    HopPlan plan;
    plan.count=count; plan.overlap=true; plan.high_khz=plan.low_khz+count*80;
    for (unsigned seed : {0U,42U,UINT32_MAX}) {
      plan.spacing_seed=seed;
      assert(plan.validSpacing() && plan.needsOverlap());
      for (unsigned j=0;j<count;++j) {
        const uint32_t f=plan.centerHz(j);
        assert(f>=plan.low_khz*1000+62500 && f<=plan.high_khz*1000-62500);
        if(j) assert(f>plan.centerHz(j-1));
      }
    }
  }
  for (unsigned count : {2U,50U,64U,128U}) {
    p.count = count;
    const uint32_t base = UINT32_MAX - 250;
    const uint32_t cycle = count*400;
    for (auto source : {Time::GPS, Time::USB, Time::MQTT}) {
      FrequencyHopping asker, repeater, companion;
      for (auto* device : {&asker, &repeater, &companion}) {
        device->start(p,Mode::Auto,base);
        device->beginSync(base,0);
        device->setClock(Time::Local,utc,base);
      }
      repeater.setClock(source,utc+20,base);
      uint8_t request[14], response[14];
      assert(asker.requestTime(base));
      assert(!asker.controlDue(base+49) && asker.writeControl(request,base+50)==8);
      asker.controlSent(base+50,100);
      const float low = asker.targetMHz();
      auto deliver = [&](FrequencyHopping& device,const uint8_t* frame,unsigned len,uint32_t end,unsigned air=100) {
        device.capture(low,end,air);
        device.receiveControl(frame,len,end+1);
      };
      FrequencyHopping passive;
      passive.start(p,Mode::Follow,base); passive.beginSync(base,0);
      deliver(passive,request,8,base+150);
      passive.tick(base+163);
      assert(passive.slot()==0 && !passive.controlDue(base+163));
      assert(!strcmp(passive.syncStatus(),"listening") && !strcmp(passive.status(),"search"));
      deliver(repeater,request,8,base+150);
      deliver(companion,request,8,base+150);
      // Nobody has a schedule. Wait through the next rendezvous before
      // bootstrapping, with trusted clocks ahead of local fallbacks.
      const auto reply_at=base+150+cycle+30;
      assert(!repeater.controlDue(base+165) && !repeater.controlDue(reply_at-1));
      assert(!companion.controlDue(reply_at+100) && !asker.controlDue(reply_at+100));
      assert(repeater.writeControl(response,reply_at)==14);
      repeater.controlSent(reply_at,100);
      passive.tick(reply_at);
      assert(!strcmp(passive.syncStatus(),"listening"));
      deliver(passive,response,14,reply_at+100);
      assert(passive.lastEpoch()==utc+20 && !strcmp(passive.status(),"tentative"));
      assert(!strcmp(passive.syncStatus(),"idle"));
      deliver(companion,response,14,reply_at+100);
      deliver(asker,response,14,reply_at+100);
      for (auto* device : {&asker,&companion}) {
        assert(device->lastSource()==source && device->lastEpoch()==utc+20);
        assert(!strcmp(device->status(),"locked") && !strcmp(device->syncStatus(),"idle"));
        device->tick(reply_at+395);
        assert(device->slot()==1 && device->canStart(reply_at+395));
        device->tick(reply_at+cycle+170);
        assert(!device->controlDue(reply_at+cycle+170));
      }
      // Repeat requests within one cycle cannot cause repeated answers.
      deliver(repeater,request,8,reply_at+300);
      assert(!strcmp(repeater.syncStatus(),"idle"));
    }
    // A peer without trusted time waits one complete cycle from RX_DONE.
    FrequencyHopping a,b;
    a.start(p,Mode::Auto,base); a.beginSync(base,0); a.setClock(Time::None,0,base);
    b.start(p,Mode::Auto,base); b.beginSync(base,0); b.setClock(Time::Local,utc,base);
    uint8_t data[14];
    assert(a.requestTime(base) && a.writeControl(data,base+50)==8); a.controlSent(base+50,100);
    b.capture(a.targetMHz(),base+150,100); b.receiveControl(data,8,base+150);
    b.capture(a.targetMHz(),base+250,100); b.receiveControl(data,8,base+250);
    const auto fallback=base+150+cycle+170;
    assert(!b.controlDue(fallback-1));
    assert(b.writeControl(data,fallback)==14);
    b.controlSent(fallback,1500);
    const uint32_t done = fallback+1500;
    a.tick(done,false); // do not originate while receiving a multi-slot reply
    a.capture(b.targetMHz(),done,1500); a.receiveControl(data,14,done);
    b.tick(done);
    assert(a.lastSource()==Time::Local && a.slot()==b.slot() && a.slot()==3%count);
    // A bad tag, invalid time, wrong RF channel and stale interrupt cannot cancel fallback.
    FrequencyHopping c;
    c.start(p,Mode::Auto,base); c.beginSync(base,0); c.setClock(Time::Local,utc,base);
    assert(c.requestTime(base)); c.controlSent(base+50,100);
    data[4]^=1; c.capture(c.targetMHz(),base+300,100); c.receiveControl(data,14,base+300); data[4]^=1;
    c.capture(c.frequencyHz(1)/1000000.f,base+300,100); c.receiveControl(data,14,base+300);
    c.capture(c.targetMHz(),base+300,100); c.receiveControl(data,14,base+700);
    memset(data+8,0,4); c.capture(c.targetMHz(),base+300,100); c.receiveControl(data,14,base+300);
    assert(c.lastSource()==Time::None && c.controlDue(fallback));
    c.start(p,Mode::Off,base); assert(!c.controlDue(fallback));
  }
  p=HopPlan{};
  h.start(p,Mode::Leader,1000); h.beginSync(1000,0); h.setClock(Time::GPS,utc,1000);
  assert(!h.canStart(1010)); // slot zero is reserved
  h.tick(1410); assert(h.canStart(1410) && h.targetHz()!=h.frequencyHz(0));
  h.tick(1500); assert(h.slot()==1 && h.targetHz()==h.frequencyHz(0));
  peer.start(p,Mode::Auto,0); peer.beginSync(0,0);
  uint8_t req[14]; assert(peer.requestTime(0) && peer.writeControl(req,50)==8);
  h.capture(h.targetMHz(),1600,100); h.receiveControl(req,8,1600);
  assert(!h.controlDue(1700)); // off-slot request, reply at the next slot zero
  h.tick(26610); assert(h.writeControl(req,26610)==14);
  assert(req[12]==10 && req[13]==0);
  peer.capture(h.targetMHz(),1234,100); peer.receiveControl(req,14,1234);
  peer.tick(1534); assert(peer.slot()==1 && peer.canStart(1534));
  // A split schedule: rendezvous replies are audible, but the
  // leader keeps its own schedule. Test both signs across millis rollover.
  const uint32_t start = UINT32_MAX - 300;
  h.start(p,Mode::Leader,start); h.beginSync(start,0);
  run("get fhss.sync"); assert(!strstr(reply,"peer_phase_ms"));
  const float low = h.frequencyHz(0)/1000000.0f;
  for (int skew : {620, -620, 0}) {
    const uint32_t slot_zero = start + h.cycleMs() + skew;
    const uint32_t end = slot_zero + req[12] + 100;
    h.start(p,Mode::Leader,start); h.beginSync(start,0); h.tick(end);
    const auto slot = h.slot();
    h.capture(low,end,100); h.receiveControl(req,14,end+1);
    assert(h.lastSource()==Time::GPS && h.lastPeerPhaseMs()==skew && h.slot()==slot);
    run("get fhss.sync");
    assert(strstr(reply,("peer_phase_ms="+std::to_string(skew)).c_str()));
    h.tick(start+2*h.cycleMs()+410);
    assert(h.slot()==1 && h.canStart(start+2*h.cycleMs()+410));
  }
  assert(run("set fhss auto"));
  h.beginSync(100,0);
  h.capture(low,730,100); h.receiveControl(req,14,731);
  h.tick(1030); assert(h.slot()==1 && h.canStart(1030));
  run("get fhss.sync"); assert(!strstr(reply,"peer_phase_ms"));

  // Start with a real tagged slot-zero response. Move millis rollover
  // into the split listening window, after the radio has been quiet.
  const uint32_t base = UINT32_MAX - 12000;
  // An unaligned USB responder hears the same request as a scheduled
  // radio in hop 5. Both the requester and USB responder must join the
  // existing schedule, even if its only clock is local.
  for (auto source : {Time::GPS,Time::Local}) {
    FrequencyHopping scheduled,usb,join;
    const auto tx=base+2100;
    scheduled.start(p,source==Time::GPS ? Mode::Leader : Mode::Auto,base);
    scheduled.beginSync(base,0);
    if (source==Time::Local) {
      scheduled.capture(scheduled.frequencyHz(1)/1000000.f,base+515,100);
      assert(scheduled.acceptTaggedData(base+515));
    }
    scheduled.setClock(source,utc,tx);
    scheduled.tick(tx);
    assert(scheduled.slot()==5 && scheduled.targetMHz()==low);
    usb.start(p,Mode::Auto,tx); usb.beginSync(tx,0); usb.setClock(Time::USB,utc,tx);
    join.start(p,Mode::Auto,tx-50); join.beginSync(tx-50,0);
    uint8_t frame[14];
    assert(join.requestTime(tx-50) && join.writeControl(frame,tx)==8);
    join.controlSent(tx,80);
    for (auto* rx : {&scheduled,&usb}) {
      rx->capture(low,tx+80,80); rx->receiveControl(frame,8,tx+80);
      rx->tick(tx+95);
      assert(!rx->controlDue(tx+95));
    }
    if (source==Time::GPS) {
      // A legacy peer's off-schedule reply must not silence a fixed leader.
      scheduled.capture(low,tx+195,100); scheduled.receiveControl(req,14,tx+195);
      assert(scheduled.lastPeerPhaseMs()==2185);
    }
    const auto next=base+scheduled.cycleMs();
    const auto answer=next+(source==Time::GPS ? 10 : 140);
    scheduled.tick(answer);
    assert(scheduled.writeControl(frame,answer)==14);
    scheduled.controlSent(answer,100);
    for (auto* rx : {&join,&usb}) {
      rx->tick(answer);
      assert(rx->targetMHz()==low && !rx->controlDue(answer));
      rx->capture(low,answer+100,100); rx->receiveControl(frame,14,answer+100);
      assert(rx->lastSource()==source && !strcmp(rx->syncStatus(),"idle"));
      rx->tick(next+410);
      assert(rx->slot()==1 && rx->canStart(next+410));
    }
  }
  // A wrong first timestamp cannot trap a follower for the full 180 s.
  // At 16 ms a second sample suffices. Beyond it, require a third one.
  for (int skew : {-106,-17,-16,16,17,106,125}) {
    h.start(p,Mode::Follow,base); h.beginSync(base,0);
    h.capture(low,base+110,100); h.receiveControl(req,14,base+110);
    const auto second=base+h.cycleMs()+skew;
    h.capture(low,second+110,100); h.receiveControl(req,14,second+110);
    h.capture(low,second+110,100); h.receiveControl(req,14,second+111);
    const bool matches=skew>=-16 && skew<=16;
    assert(!strcmp(h.status(),matches ? "locked" : "tentative"));
    if (!matches) {
      h.tick(second+410); assert(!h.canStart(second+410));
    }
    const auto third=second+h.cycleMs();
    h.capture(low,third+110,100); h.receiveControl(req,14,third+110);
    assert(!strcmp(h.status(),"locked") && !h.recoveries());
  }
  // Local pulses can keep the schedule alive beyond the signed millis()
  // half-range or a full rollover. Accept a returning peer exactly once.
  for (uint32_t pulses : {28000U,56000U}) {
    h.start(p,Mode::Auto,base); h.beginSync(base,0);
    h.capture(low,base+110,100); h.receiveControl(req,14,base+110);
    const auto period=3*h.cycleMs();
    for (uint32_t i=1;i<=pulses;++i) {
      const auto tx=base+i*period+10;
      h.tick(tx); h.setClock(Time::USB,utc+uint32_t(uint64_t(i)*period/1000),tx);
      assert(h.controlDue(tx)); h.controlSent(tx,100);
    }
    const auto done=base+pulses*period+515;
    const auto mhz=h.frequencyHz(1)/1000000.f;
    h.capture(mhz,done,100); assert(h.acceptTaggedData(done));
    h.capture(mhz,done,100); assert(!h.acceptTaggedData(done+1));
  }
  // An ordinary frame gives us the data channel and RX time, even without
  // a readable Unix timestamp. The first real reply refines that estimate.
  for (int skew : {-125,-5,4,125}) {
    const uint32_t zero = base + h.cycleMs();
    const uint32_t data_end = zero - 400 + 115;
    h.start(p,Mode::Follow,base); h.beginSync(base,0);
    h.capture(h.frequencyHz(p.count-1)/1000000.f,data_end,100);
    assert(h.acceptTaggedData(data_end) && h.usingDataPhase());
    run("get fhss.sync");
    assert(strstr(reply,"last=none utc=0 phase=data"));
    const uint32_t aligned = zero + skew;
    const uint32_t done = aligned + 110;
    req[4]^=1;
    h.capture(low,done,100); h.receiveControl(req,14,done+1);
    assert(h.usingDataPhase() && h.lastSource()==Time::None);
    req[4]^=1;
    h.capture(low,done,100); h.receiveControl(req,14,done+1);
    assert(!h.usingDataPhase() && h.lastSource()==Time::GPS && h.lastEpoch()==utc);
    run("get fhss.sync"); assert(!strstr(reply,"phase=data"));
    const bool matches = skew>=-16 && skew<=16;
    assert(!strcmp(h.status(),matches ? "locked" : "tentative"));
    h.tick(aligned+399); assert(h.slot()==0);
    h.tick(aligned+400); assert(h.slot()==1);
    assert(h.canStart(aligned+410)==matches);
    h.capture(h.frequencyHz(1)/1000000.f,aligned+515,100);
    assert(h.acceptTaggedData(aligned+515) && !strcmp(h.status(),"locked"));
    h.tick(aligned+810);
    assert(h.canStart(aligned+810) && !h.recoveries());
  }
  auto acquire = [&](Mode mode) {
    h.start(p,mode,base); h.beginSync(base,0);
    h.capture(low,base+110,100); h.receiveControl(req,14,base+111);
    h.tick(base+415);
    h.capture(h.targetMHz(),base+515,100);
    assert(h.acceptTaggedData(base+516) && !strcmp(h.status(),"locked"));
    assert(!h.recoveries());
  };
  acquire(Mode::Auto);
  h.tick(base+1000); assert(h.targetMHz()==low); // normal idle rendezvous
  const uint32_t split = base+30*400;
  h.tick(split+10); assert(h.canStart(split+10));
  h.tick(split+199); assert(h.targetHz()==h.frequencyHz(30));
  h.tick(split+200); assert(h.slot()==30 && h.targetHz()==h.frequencyHz(31));
  assert(!h.canStart(split+200,true));
  h.tick(split+410); assert(h.slot()==31 && h.canStart(split+410));
  h.tick(split+630); assert(h.targetHz()==h.frequencyHz(31)); // late edge
  h.tick(split+650); assert(h.targetMHz()==low);
  h.tick(base+h.cycleMs()+210); assert(h.targetMHz()==low); // reserved slot
  assert(h.requestTime(base+h.cycleMs()+220));
  h.tick(base+h.cycleMs()+610); assert(h.targetMHz()==low); // pending request

  // A shifted slot-zero reply is only one timing sample. If it leaves
  // the fallback pending, the radio misses the corroborating data frame.
  acquire(Mode::Auto);
  const uint32_t zero = base+h.cycleMs();
  h.setClock(Time::Local,utc,zero-600);
  assert(h.requestTime(zero-600));
  h.tick(zero+10); assert(h.controlDue(zero+10));
  h.controlSent(zero+10,70);
  req[4]^=1;
  h.capture(low,zero+235,100); h.receiveControl(req,14,zero+236);
  req[4]^=1;
  assert(!strcmp(h.syncStatus(),"waiting"));
  h.capture(low,zero+235,100); h.receiveControl(req,14,zero+236);
  assert(!h.recoveries() && !strcmp(h.syncStatus(),"idle"));
  h.tick(zero+540); assert(h.targetHz()==h.frequencyHz(1));
  h.capture(h.targetMHz(),zero+640,100);
  assert(h.acceptTaggedData(zero+641) && h.lastAdjustmentMs()==125);
  const uint32_t fallback=zero+2*h.cycleMs()+125+200;
  h.tick(fallback);
  assert(h.slot()==0 && !h.controlDue(fallback));
  // A reply outside the recovery range must leave the fallback intact.
  acquire(Mode::Auto);
  h.setClock(Time::Local,utc,zero-600);
  assert(h.requestTime(zero-600));
  h.tick(zero+10); h.controlSent(zero+10,70);
  h.capture(low,zero+311,100); h.receiveControl(req,14,zero+312);
  assert(!strcmp(h.syncStatus(),"waiting") && !h.recoveries());
  h.tick(fallback);
  assert(h.slot()==0 && h.controlDue(fallback));

  // The earliest in-tolerance TX starts 6 ms before our boundary.
  // The previous idle window must have already tuned to its frequency.
  acquire(Mode::Auto);
  h.tick(base+780); assert(h.targetMHz()==low);
  h.tick(base+790); assert(h.slot()==1 && h.targetHz()==h.frequencyHz(2));
  assert(!h.canStart(base+790,true));
  h.tick(base+794); assert(h.targetHz()==h.frequencyHz(2));
  h.tick(base+810); assert(h.slot()==2 && h.canStart(base+810));
  h.tick(zero+383); assert(h.slot()==0 && h.targetMHz()==low);
  h.tick(zero+384); assert(h.slot()==0 && h.targetHz()==h.frequencyHz(1));
  h.tick(zero+399); assert(h.slot()==0 && !h.canStart(zero+399,true));
  // A pending request retains the sync frequency through the control TX gate.
  acquire(Mode::Auto);
  assert(h.requestTime(zero-100));
  h.tick(zero+384); assert(h.targetMHz()==low && h.controlDue(zero+384));
  h.tick(zero+399); assert(h.targetMHz()==low && !h.controlDue(zero+399));

  // Only inject when actually tuned to the peer at preamble start.
  // The FIFO can finish after the scheduled hop has advanced.
  for (auto mode : {Mode::Auto,Mode::Follow}) {
    for (int skew=-200;skew<=200;++skew) {
      if (skew>=-16 && skew<=16) continue;
      acquire(mode);
      unsigned matched=0;
      for (unsigned slot=28;slot<40;++slot) {
        const uint32_t tx = base+400*slot+skew+15;
        h.tick(tx);
        if (h.targetHz()!=h.frequencyHz(slot)) continue;
        const float freq = h.targetMHz();
        const uint32_t air = matched ? 1030 : 90;
        const uint32_t done = tx+air;
        h.tick(done);
        h.capture(freq,done,air);
        if (!matched++) {
          assert(!h.acceptTaggedData(done+1) && !h.recoveries());
          h.capture(freq,done,air);
          assert(!h.acceptTaggedData(done+2) && !h.recoveries()); // same FIFO
          continue;
        }
        assert(h.acceptTaggedData(done+1) && h.recoveries()==1);
        assert(h.lastAdjustmentMs()==skew && h.slot()==slot+2);
        const uint32_t next = tx+3*400-15;
        h.tick(next+9); assert(!h.canStart(next+9));
        h.tick(next+10); assert(h.canStart(next+10) && h.slot()==slot+3);
        assert(h.targetHz()==h.frequencyHz(slot+3));
        break;
      }
      assert(matched==2);
    }
  }
  run("get fhss.sync"); assert(strstr(reply,"recoveries=1 adjust_ms=200"));
  // A data sender may use any millisecond in its TX window. The
  // midpoint estimate can lie outside the half-slot at either edge.
  for (int skew : {-200,200}) {
    for (int offset=10;offset<20;++offset) {
      acquire(Mode::Auto);
      unsigned slot=28;
      for (;slot<40 && !h.recoveries();++slot) {
        const uint32_t tx=base+slot*400+skew+offset;
        h.tick(tx);
        if (h.targetHz()!=h.frequencyHz(slot)) continue;
        h.capture(h.targetMHz(),tx+100,100);
        h.acceptTaggedData(tx+101);
      }
      const int estimate=skew+offset-15;
      const int expected=estimate>200 ? 200 : estimate < -200 ? -200 : estimate;
      assert(h.recoveries()==1 && h.lastAdjustmentMs()==expected);
      const uint32_t next=base+slot*400+expected;
      h.tick(next+9); assert(!h.canStart(next+9));
      h.tick(next+10); assert(h.canStart(next+10) && h.slot()==slot);
    }
  }
  auto inject = [&](unsigned slot,int skew) {
    const uint32_t end = base+400*slot+skew+115;
    h.capture(h.frequencyHz(slot%p.count)/1000000.f,end,100);
    return h.acceptTaggedData(end+1);
  };
  // A tentative follower can recover even if no more time replies arrive.
  // Same-frequency data alone must not move it onto a different schedule.
  h.start(p,Mode::Follow,base); h.beginSync(base,0);
  h.capture(low,base+110,100); h.receiveControl(req,14,base+110);
  assert(!inject(28,106) && !inject(28+p.count,106));
  assert(!strcmp(h.status(),"tentative") && !h.recoveries());
  assert(inject(29+p.count,106) && !strcmp(h.status(),"locked"));
  assert(h.lastAdjustmentMs()==106 && !h.controlDue(base+2*h.cycleMs()+116));

  // Unlike ordinary packets, time replies carry a plan tag and an exact
  // offset. Two different cycles on the reserved frequency are enough.
  acquire(Mode::Auto);
  for (unsigned i=1;i<=2;++i) {
    const auto done=base+i*h.cycleMs()+110+125;
    h.capture(low,done,100); h.receiveControl(req,14,done);
    assert(h.recoveries()==i-1);
  }
  assert(h.lastAdjustmentMs()==125);

  // Each minute confirmed by a peer earns another minute of hold.
  // Silence, duplicate frames, requests and single outliers earn nothing.
  for (Mode mode : {Mode::Auto,Mode::Follow}) {
    h.start(p,mode,base); h.beginSync(base,0);
    if (mode==Mode::Follow) {
      h.capture(low,base+110,100); h.receiveControl(req,14,base+111);
      assert(!h.lockHoldMs());
    }
    assert(inject(1,0) && h.lockHoldMs()==180000);
    for (unsigned minute=1;minute<=13;++minute) {
      const unsigned slot=1+minute*150;
      assert(inject(slot,0) && !inject(slot,0));
      assert(h.lockHoldMs()==(minute<12 ? 180000+60000*minute : 900000));
    }
    run("get fhss.sync"); assert(strstr(reply," hold_s=900"));
    const auto last=base+13*60000+516;
    const auto expiry=last+900000;
    assert(!inject(1+13*150+30,80));
    uint8_t ask[8];
    peer.start(p,Mode::Auto,last); peer.beginSync(last,0);
    assert(peer.requestTime(last) && peer.writeControl(ask,last+50)==8);
    h.capture(low,expiry-500,100); h.receiveControl(ask,8,expiry-500);
    h.tick(expiry-1);
    assert(!strcmp(h.status(),"locked"));
    h.tick(expiry);
    assert(!strcmp(h.status(),"search") && !h.lockHoldMs() && !h.canStart(expiry+10));
    run("get fhss.sync"); assert(!strstr(reply," hold_s="));
    const unsigned next=(expiry-base)/h.SlotMs+1;
    assert(inject(next,0));
    if (mode==Mode::Follow) {
      assert(!strcmp(h.status(),"tentative") && !h.lockHoldMs());
      assert(inject(next+1,0));
    }
    assert(h.lockHoldMs()==180000);
  }
  acquire(Mode::Auto);
  assert(inject(151,0) && h.lockHoldMs()>240000);
  assert(!inject(181,80) && inject(182,80));
  assert(h.recoveries()==1 && h.lockHoldMs()==180000);
  acquire(Mode::Auto);
  assert(!inject(2,40) && !inject(3,40)); // recent healthy timing
  // Reject even after accounting for the earliest and latest TX starts.
  assert(!inject(28,-206) && !inject(29,-206));
  acquire(Mode::Auto);
  assert(!inject(28,204) && !inject(29,185)); // compare before limiting the shift
  acquire(Mode::Auto);
  assert(!inject(28,205) && !inject(29,205));
  assert(!inject(30,100) && !inject(31,60)); // inconsistent
  assert(inject(32,0) && !h.recoveries()); // good timing cancels the candidate
  assert(!inject(62,60) && !h.recoveries());
  assert(inject(63,64) && h.recoveries()==1);
  h.tick(base+h.cycleMs()+64+10);
  assert(h.slot()==0 && h.targetMHz()==low && !h.canStart(base+h.cycleMs()+74));
  // A lone outlier cannot extend lock. Leaders record peer phase only.
  acquire(Mode::Auto);
  assert(!inject(62,-125));
  h.tick(base+516+h.lockHoldMs());
  assert(!strcmp(h.status(),"search") && !h.recoveries());
  h.start(p,Mode::Leader,base); h.beginSync(base,0);
  assert(!inject(30,100) && !inject(31,100) && !h.recoveries());
  h.tick(base+32*400+10); assert(h.canStart(base+32*400+10));
  run("get fhss"); assert(!strstr(reply,"tx_slot="));
  h.sent(base+32*400+10);
  h.tick(base+34*400+90);
  run("get fhss"); assert(strstr(reply,"slot=34 ") && strstr(reply,"tx_slot=32 tx_starts=1"));
  assert(!strstr(reply,"tune_fail="));
  h.noteTuneFailure();
  run("get fhss"); assert(strstr(reply,"tx_slot=32 tx_starts=1 tune_fail=1"));
  h.sendingControl(true); h.sent(base+34*400+90); h.sendingControl(false);
  assert(h.dataStarts()==1 && h.lastTxSlot()==32);
  // A valid time reply can also corroborate a shifted data sample.
  acquire(Mode::Auto);
  run("get fhss"); assert(!strstr(reply,"tx_slot=") && !strstr(reply,"tune_fail="));
  assert(!inject(62,125));
  const uint32_t shifted = base+h.cycleMs()+125;
  h.capture(low,shifted+110,100); h.receiveControl(req,14,shifted+111);
  assert(h.recoveries()==1 && h.lastAdjustmentMs()==125);
  assert(h.lastEpoch()==utc && !h.controlDue(shifted+115));

  // One packet per cycle on a fixed data hop. Repeating the same idle
  // window there every visit would systematically miss one drift direction.
  HopPlan sparse;
  sparse.count=50; sparse.seed=122525;
  // Mercerwood RAK4631: replay the gap between probe 283 (hop 14)
  // and 288 (hop 18), including retune latency and millis() rollover.
  for (unsigned delay : {0U,6U,12U}) {
    const uint32_t start=UINT32_MAX-120000;
    FrequencyHopping rx;
    rx.start(sparse,Mode::Follow,start);
    rx.beginSync(start,0);
    for (unsigned slot : {16U,64U}) {
      const auto done=start+slot*400+115;
      rx.capture(rx.frequencyHz(slot%50)/1000000.f,done,100);
      assert(rx.acceptTaggedData(done));
    }
    assert(!strcmp(rx.status(),"locked"));
    assert(rx.lockHoldMs()==180000);
    unsigned ms=64*400+115+90000;
    for (unsigned slot : {318U,373U}) {
      const auto tx=slot*400+10;
      for (;ms<=tx;++ms) {
        const auto previous=rx.targetHz();
        rx.tick(start+ms);
        assert(!rx.scanning() && !rx.controlDue(start+ms));
        if (rx.targetHz()!=previous) {
          ms+=delay;
          rx.tuned(start+ms);
        }
      }
      assert(ms==tx+1 && rx.targetHz()==rx.frequencyHz(slot%50));
      assert(rx.canStart(start+tx));
      const auto done=start+tx+100;
      rx.capture(rx.targetMHz(),done,100);
      assert(rx.acceptTaggedData(done));
      ms=tx+101;
    }
    assert(!strcmp(rx.status(),"locked") && rx.usingDataPhase() && !rx.lastEpoch());
    assert(rx.lockHoldMs()==180000+(373-64)*400-5);
    rx.tick(start+374*400+10);
    assert(rx.canStart(start+374*400+10));
  }
  for (int skew : {-200,140,200}) {
    for (unsigned first=28;first<77;++first) {
      if (first%sparse.count<2) continue; // slot zero and its protected tail
      h.start(sparse,Mode::Follow,base); h.beginSync(base,0);
      for (unsigned i : {1U,2U}) {
        const uint32_t end=base+400*i+115;
        h.capture(h.frequencyHz(i)/1000000.f,end,100);
        assert(h.acceptTaggedData(end));
      }
      unsigned matches=0;
      for (unsigned slot=first;slot<225;slot+=sparse.count) {
        const uint32_t tx=base+400*slot+skew+15;
        h.tick(tx);
        if (h.targetHz()!=h.frequencyHz(slot%sparse.count)) continue;
        h.capture(h.targetMHz(),tx+100,100);
        assert(!h.acceptTaggedData(tx+101) && !h.recoveries());
        if (++matches<2) continue;
        // Repeated packets on one fixed frequency are insufficient. A
        // matching sample on a different hop must still recover the link.
        for (unsigned i=slot+1;i<=slot+6;++i) {
          if (i%sparse.count<2) continue;
          const auto other=base+400*i+skew+15;
          h.tick(other);
          if (h.targetHz()!=h.frequencyHz(i%sparse.count)) continue;
          h.capture(h.targetMHz(),other+100,100);
          assert(h.acceptTaggedData(other+101));
          break;
        }
        break;
      }
      assert(matches==2 && h.recoveries()==1 && h.lastAdjustmentMs()==skew);
    }
  }
  // The normal SF12/BW125 preamble guard is longer than half a slot.
  sparse.sf=12;
  h.start(sparse,Mode::Follow,base); h.beginSync(base,0);
  for (unsigned i : {1U,6U}) {
    const uint32_t end=base+400*i+1515;
    h.capture(h.frequencyHz(i)/1000000.f,end,1500);
    assert(h.acceptTaggedData(end));
  }
  h.tick(base+40*400+250);
  assert(h.targetHz()==h.frequencyHz(40));

  h.start(p,Mode::Follow,0); h.beginSync(0,0);
  assert(!h.requestTime(10) && !h.controlDue(999));
  // Same RF rendezvous channel, different spacing seed. A valid frame on
  // that other plan must neither change the clock nor start a reply.
  p.spacing_seed=99;
  h.start(p,Mode::Auto,0); h.beginSync(0,0); h.setClock(Time::Local,utc,0);
  assert(h.requestTime(0));
  h.capture(h.targetMHz(),1234,100); h.receiveControl(req,14,1234);
  assert(h.lastSource()==Time::None && !strcmp(h.syncStatus(),"request"));
  h.setClock(Time::Local,0,1234);
  assert(h.source()==Time::None && h.writeControl(req,1234)==8);
  h.controlSent(1234,100);
  h.tick(1334+25600+420);
  assert(!h.controlDue(1334+25600+420) && !h.canStart(1334+25600+420));
  h.tick(1334+25600+430);
  assert(!strcmp(h.status(),"originating") && !h.controlDue(1334+25600+430));
}
"""

DISPATCHER = r"""
struct Parser : Dispatcher {
  using Dispatcher::Dispatcher;
  using mesh::Dispatcher::tryParsePacket;
};
struct Link : Radio {
  std::vector<uint8_t> rx,tx;
  uint32_t now=0;
  bool by_size=false;
  uint32_t getEstAirtimeFor(int len) override {
    if (!by_size) return Radio::getEstAirtimeFor(len);
    // SF7, 125 kHz, CR 4/5 and 32 preamble symbols, rounded up.
    return (45312u+5120u*((2*len+10)/7)+999)/1000;
  }
  bool receiving=true;
  unsigned recoveries=0;
  bool isInRecvMode() const override { return receiving; }
  bool recoverRadio(bool) override { ++recoveries; return true; }
  bool busy=false;
  Clock* clock=nullptr;
  uint32_t scan_ms=0;
  bool isReceivingPassive(int) override { return true; }
  bool isTransmitChannelBusy() override {
    now+=scan_ms;
    clock->now=now;
    return busy;
  }
  int recvRaw(uint8_t* buf,int size) override {
    if (rx.empty()) return 0;
    int len=rx.size(); assert(len<=size);
    memcpy(buf,rx.data(),len); rx.clear();
    auto& hop=profiles_data.hopping;
    hop.capture(hop.targetMHz(),now,packet_airtime);
    return len;
  }
  bool startSendRaw(const uint8_t* raw,int len) override {
    auto& hop=profiles_data.hopping;
    assert(hop.canStart(now));
    if (!Radio::startSendRaw(raw,len)) return false;
    hop.sent(now,getEstAirtimeFor(len),mesh::FrequencyHopping::dataMarker(raw[0]));
    tx.assign(raw,raw+len);
    return true;
  }
};
struct Station {
  struct Dispatch : Dispatcher {
    using Dispatcher::Dispatcher;
    bool cad=false, passive=false;
    std::vector<uint8_t> group_routes;
    mesh::DispatcherAction onRecvPacket(mesh::Packet* p) override {
      if (p->getPayloadType()==PAYLOAD_TYPE_GRP_TXT) group_routes.push_back(p->tx_radio);
      return ACTION_RELEASE;
    }
    bool getCADEnabled() const override { return cad; }
    bool usePassiveChannelCheck(const mesh::Packet*) const override { return passive; }
  };
  struct StationClock : Clock { explicit StationClock(uint32_t t) { now=t; } } c;
  Link r; StaticPoolPacketManager m{5}; Dispatch d{r,c,m};
  mesh::FrequencyHopping& hop=r.profiles_data.hopping;
  Station(mesh::FrequencyHopping::Clock source,uint32_t jitter,uint16_t scan=0,uint32_t start=100) : c(start) {
    r.clock=&c;
    r.expose_profiles=true;
    r.packet_airtime=100;
    r.outcomes={Radio::Success,Radio::Success};
    d.begin();
    hop.start({},mesh::FrequencyHopping::Mode::Auto,start);
    hop.scan_seconds=scan;
    hop.beginSync(start,jitter);
    hop.setClock(source,1798000000,start);
  }
  void loop(uint32_t t) { r.now=c.now=t; hop.tick(t); d.loop(); }
};
int main() {
  {
    using H=mesh::FrequencyHopping;
    auto queueGroup=[](Station& s, bool sync, uint8_t id) {
      auto* p=s.d.obtainNewPacket();
      p->header=ROUTE_TYPE_FLOOD|(PAYLOAD_TYPE_GRP_TXT<<2);
      p->payload_len=19; memset(p->payload,id,19);
      if(sync) p->tx_radio=mesh::RADIO_TX_FHSS_SYNC;
      assert(s.d.sendPacket(p,1));
    };
    // Fixed-channel USA and MediaMesh group traffic stays byte-for-byte
    // unchanged. A tagged data hop is consumed only by the intended mesh.
    for (auto csv : {"51@7,122525,0,16,0,902.275,927.775,125/62.5,7,5",
                     "51@7,122525,0,17@911.15,0,902.275,927.775,125/250,7,5"}) {
      mesh::HopPlan p;
      assert(mesh::HopPlan::parse(csv,p));
      Station tx(H::Clock::None,0,60), rx(H::Clock::None,0,60);
      tx.hop.start(p,H::Mode::Leader,100); tx.hop.beginSync(100,0);
      rx.hop.start(p,H::Mode::Auto,100); rx.hop.beginSync(100,0);
      queueGroup(tx,true,77); tx.loop(110);
      std::vector<uint8_t> expected(21,77);
      expected[0]=ROUTE_TYPE_FLOOD|(PAYLOAD_TYPE_GRP_TXT<<2); expected[1]=0;
      assert(tx.r.tx==expected && !tx.hop.dataStarts());
      rx.r.rx=tx.r.tx; rx.loop(115); rx.loop(800); // release delayed flood
      assert(rx.d.group_routes.size()==1 && rx.d.group_routes[0]==mesh::RADIO_TX_FHSS_SYNC);
      assert(rx.hop.awaitingLock() && !rx.hop.usingDataPhase());
      tx.loop(211);
      queueGroup(tx,false,88); tx.loop(515);
      assert(tx.r.tx.size()==26 && tx.r.tx[0]==H::DataMarker && tx.r.tx[5]==expected[0]);
      auto foreign=tx.r.tx; foreign[1]^=1;
      rx.r.rx=foreign; rx.loop(801);
      assert(rx.hop.awaitingLock() && rx.d.group_routes.size()==1 && rx.hop.rejected()==1);
      rx.r.rx=tx.r.tx; rx.loop(802); rx.loop(1500);
      assert(!rx.hop.awaitingLock() && rx.hop.usingDataPhase() && rx.d.group_routes.size()==2);
    }
    // Three short frames share one hop. Account for the five-byte tag,
    // turnaround and CAD. The fourth must keep its queue entry.
    {
      Station tx(H::Clock::None,0,60);
      tx.hop.start({},H::Mode::Leader,100); tx.hop.beginSync(100,0);
      tx.r.outcomes.assign(4,Radio::Success);
      for (int id=1;id<=4;++id) queueGroup(tx,false,id);
      tx.d.cad=true; tx.r.scan_ms=2;
      for (unsigned i=0;i<3;++i) {
        const auto start=510+110*i;
        tx.loop(start);
        assert(tx.r.calls==i+1 && tx.r.ids.back()==i+1);
        assert(tx.r.tx[0]==(i ? H::ContinuationMarker : H::DataMarker));
        assert(tx.hop.lastTxSlot()==1 && tx.hop.dataStarts()==i+1);
        tx.loop(start+102);
        assert(tx.d.complete==i+1 && tx.r.calls==i+1);
      }
      tx.loop(840);
      assert(tx.r.calls==3 && tx.m.getOutboundTotal()==1 && !tx.d.failed);
      tx.loop(910);
      assert(tx.r.calls==4 && tx.r.tx[0]==H::DataMarker && tx.hop.lastTxSlot()==2);
      tx.loop(1012);
      assert(tx.d.complete==4 && !tx.d.failed && tx.m.getFreeCount()==5);
    }
    // Reorder only when necessary. Two frames ahead of the smaller ones
    // cannot fit. Skip them in a single call and preserve their order
    // and age for the next openings, including across the millis wrap.
    for (bool strict : {false,true}) for (uint32_t start : {100U,UINT32_MAX-750U}) {
      Station tx(H::Clock::None,0,60,start);
      tx.r.by_size=true;
      tx.r.outcomes.assign(5,Radio::Success);
      tx.hop.strict=strict;
      tx.hop.start({},H::Mode::Leader,start); tx.hop.beginSync(start,0);
      auto enqueue=[&](uint8_t id, uint8_t priority,int payload,int path) {
        auto* p=tx.d.obtainNewPacket(); assert(p);
        p->header=ROUTE_TYPE_FLOOD|(PAYLOAD_TYPE_GRP_TXT<<2);
        p->payload_len=payload; memset(p->payload,id,payload);
        p->setPathHashSizeAndCount(1,path); memset(p->path,0x31,path);
        assert(tx.d.sendPacket(p,priority));
        return p;
      };
      enqueue(1,1,19,0); tx.loop(start+415); tx.loop(start+507);
      assert(tx.r.calls==1 && tx.r.ids.back()==1);
      auto* big=enqueue(2,0,179,60); // 246 bytes on air, over 400 ms
      auto* medium=enqueue(3,0,179,0);
      const auto deadline=big->tx_queue_deadline;
      enqueue(4,3,19,0); enqueue(5,1,19,0);
      tx.loop(start+515);
      assert(tx.r.calls==2 && tx.r.ids.back()==5 && tx.r.tx[0]==H::ContinuationMarker);
      tx.loop(start+607); tx.loop(start+615);
      assert(tx.r.calls==3 && tx.r.ids.back()==4 && tx.r.tx[0]==H::ContinuationMarker);
      tx.loop(start+707);
      assert(big->tx_queue_deadline==deadline && tx.m.getOutboundTotal()==2);
      assert(!tx.m.peekNextOutbound(start+770) && tx.m.peekNextOutbound(start+800)==big);
      tx.loop(start+815);
      assert(tx.r.calls==4 && tx.r.ids.back()==2 && tx.r.tx[0]==(strict ? H::ContinuationMarker : H::DataMarker));
      assert(!tx.hop.inBurst() && tx.m.peekNextOutbound(start+816)==medium);
      tx.loop(start+1230); tx.loop(start+1615); tx.loop(start+1937);
      assert(tx.r.calls==5 && tx.r.ids.back()==3 && !tx.d.failed && tx.d.complete==5);
    }
    // A packet which cannot fit at the minimum must leave the queue.
    {
      Station tx(H::Clock::None,0,60);
      mesh::HopPlan slow;
      slow.sf=12;
      tx.hop.strict=true;
      tx.hop.start(slow,H::Mode::Leader,100); tx.hop.beginSync(100,0);
      tx.r.packet_airtime=1500;
      queueGroup(tx,false,1);
      tx.loop(510);
      assert(!tx.r.calls && !tx.m.getOutboundTotal() && tx.d.failed==1);
    }
    // An oversized frame after a short one waits for the next slot. It
    // then crosses a boundary alone and cannot start a burst of its own.
    {
      Station tx(H::Clock::None,0,60);
      tx.hop.start({},H::Mode::Leader,100); tx.hop.beginSync(100,0);
      tx.r.outcomes.assign(3,Radio::Success);
      queueGroup(tx,false,1); queueGroup(tx,false,2);
      tx.loop(510); tx.loop(610);
      tx.r.packet_airtime=644;
      tx.loop(618);
      assert(tx.r.calls==1 && tx.m.getOutboundTotal()==1 && !tx.d.failed);
      tx.loop(910);
      assert(tx.r.calls==2 && tx.r.tx[0]==H::DataMarker && !tx.hop.inBurst());
      queueGroup(tx,false,3);
      tx.r.sending=false;
      tx.loop(1310);
      assert(tx.r.calls==2 && tx.d.complete==1);
      tx.r.sending=true; tx.loop(1554);
      assert(tx.d.complete==2 && tx.hop.slot()==3 && tx.r.calls==2);
      tx.r.packet_airtime=100; tx.loop(1710);
      assert(tx.r.calls==3 && tx.hop.lastTxSlot()==4 && tx.r.tx[0]==H::DataMarker);
    }
    // The first packet waits for sync. The next packet still gets its data
    // window. A sync chat never counts as a data start or moves the clock.
    Station s(H::Clock::None,0,60);
    s.hop.start({},H::Mode::Leader,100); s.hop.beginSync(100,0);
    queueGroup(s,true,77); queueGroup(s,false,88);
    s.loop(510);
    assert(s.r.calls==1 && s.r.ids.back()==88 && s.hop.dataStarts()==1);
    s.loop(611); s.loop(712);
    assert(s.r.calls==2 && s.r.ids.back()==77 && s.hop.dataStarts()==1);
    assert(s.hop.targetHz()==s.hop.plan.centerHz(0) && !s.hop.canStart(712));
    // A radio fault must not turn a sync chat retry into a data send or
    // indefinitely hold a newly requested control exchange.
    for (bool request : {false,true}) {
      Station retry(H::Clock::None,0,60);
      retry.hop.start({},H::Mode::Leader,100); retry.hop.beginSync(100,0);
      retry.r.outcomes[0]=Radio::Unknown;
      queueGroup(retry,true,78); retry.loop(120);
      assert(retry.r.calls==1 && retry.m.getOutboundTotal()==0 && !retry.d.failed);
      if (request) assert(retry.hop.requestTime(140));
      retry.loop(510);
      assert(retry.r.calls==1);
      retry.loop(620);
      if (request) assert(retry.d.failed==1 && retry.r.calls==1);
      else assert(!retry.d.failed && retry.r.calls==2 && retry.r.ids.back()==78);
      assert(!retry.hop.dataStarts());
    }
    // During acquisition an ordinary chat must not block sync traffic.
    Station scan(H::Clock::None,0,60);
    queueGroup(scan,false,42); queueGroup(scan,true,43);
    scan.loop(110);
    assert(scan.r.calls==1 && scan.r.ids.back()==43 && !scan.hop.dataStarts());
    assert(!strcmp(scan.hop.status(),"search"));
    // Stale and non-group work must never fall back to a fixed profile.
    Station stale(H::Clock::None,0,60);
    auto* wrong=stale.d.obtainNewPacket();
    wrong->header=ROUTE_TYPE_DIRECT; wrong->tx_radio=mesh::RADIO_TX_FHSS_SYNC;
    assert(!stale.d.sendPacket(wrong,1));
    queueGroup(stale,true,44);
    stale.hop.start({},H::Mode::Off,109); stale.loop(110);
    assert(!stale.r.calls && stale.m.getOutboundTotal()==0);
    // A sync text that arrives just before the quiet deadline leaves the
    // time pulse due. A queued sync send yields to that pulse.
    Station rx(H::Clock::None,0,60);
    mesh::HopPlan plan; plan.count=5;
    rx.hop.start(plan,H::Mode::Leader,100); rx.hop.beginSync(100,0);
    rx.hop.pulse_seconds=2;
    rx.r.rx.assign(21,55);
    rx.r.rx[0]=ROUTE_TYPE_DIRECT|(PAYLOAD_TYPE_GRP_TXT<<2);
    rx.r.rx[1]=0; rx.loop(2105);
    assert(rx.d.group_routes.size()==1 && rx.d.group_routes[0]==mesh::RADIO_TX_FHSS_SYNC);
    rx.hop.setClock(H::Clock::GPS,1798000000,2110);
    queueGroup(rx,true,123); rx.loop(2110);
    assert(rx.r.tx.size()==16 && rx.r.tx[0]==0x2e && rx.m.getOutboundTotal()==1);
    // A FIFO draining after a retune must keep the physical ingress.
    const auto sync=plan.centerHz(0)/1e6f;
    rx.hop.tick(2510); assert(rx.hop.targetMHz()!=sync);
    rx.hop.capture(sync,2500,100); assert(rx.hop.consumeSyncReception());
    rx.hop.capture(rx.hop.targetMHz(),2510,100); assert(!rx.hop.consumeSyncReception());
  }
  {
    using Time=mesh::FrequencyHopping::Clock;
    Station quiet(Time::Local,0,mesh::FrequencyHopping::DefaultScanSeconds);
    auto* waiting=quiet.d.obtainNewPacket();
    waiting->header=ROUTE_TYPE_DIRECT; waiting->payload_len=1; waiting->payload[0]=87;
    assert(quiet.d.sendPacket(waiting,1));
    for (unsigned t : {101U,150U,35000U,60099U,60100U}) {
      quiet.loop(t);
      assert(!quiet.r.calls && quiet.m.getOutboundTotal()==1);
    }
    // The first control slot opens after the queued packet's 60 s lifetime.
    quiet.loop(60101);
    assert(!quiet.r.calls && quiet.m.getOutboundTotal()==0 && quiet.m.getFreeCount()==5);
    assert(quiet.d.getNumExpired()==1 && quiet.d.failed==1);
    auto* fresh=quiet.d.obtainNewPacket();
    assert(fresh);
    fresh->header=ROUTE_TYPE_DIRECT; fresh->payload_len=1; fresh->payload[0]=88;
    assert(quiet.d.sendPacket(fresh,1));
    quiet.loop(60149);
    assert(!quiet.r.calls && quiet.m.getOutboundTotal()==1);
    quiet.loop(60150);
    assert(quiet.r.calls==1 && quiet.r.tx.size()==10 && quiet.r.tx[0]==0x2e);
    assert(quiet.m.getOutboundTotal()==1 && quiet.d.getNumExpired()==1 && quiet.d.failed==1);
    // Bare requests, encrypted traffic and ACKs do not identify the plan.
    for (unsigned type : {PAYLOAD_TYPE_REQ, PAYLOAD_TYPE_ACK, PAYLOAD_TYPE_TXT_MSG,
                          PAYLOAD_TYPE_GRP_TXT, PAYLOAD_TYPE_GRP_DATA, PAYLOAD_TYPE_ADVERT}) {
      Station rx(Time::None,0,60);
      rx.hop.start({},mesh::FrequencyHopping::Mode::Follow,100);
      rx.hop.beginSync(100,0);
      rx.r.rx=quiet.r.tx;
      rx.loop(110);
      assert(!rx.hop.usingDataPhase() && !strcmp(rx.hop.status(),"search"));
      rx.r.rx.assign(type==PAYLOAD_TYPE_ADVERT ? 103 : type==PAYLOAD_TYPE_ACK ? 6 : 22,0x55);
      rx.r.rx[0]=uint8_t(ROUTE_TYPE_DIRECT | (type<<2));
      rx.r.rx[1]=0;
      rx.loop(110+rx.hop.cycleMs()+401);
      assert(!rx.hop.usingDataPhase() && !strcmp(rx.hop.status(),"search"));
      assert(rx.hop.lastEpoch()==0 && !rx.r.calls);
    }
    Station join(Time::Local,0), gps(Time::GPS,200);
    auto* packet=join.d.obtainNewPacket();
    packet->header=ROUTE_TYPE_DIRECT; packet->payload_len=1; packet->payload[0]=88;
    assert(join.d.sendPacket(packet,1));
    join.loop(101); join.loop(149);
    assert(join.r.calls==0 && join.m.getOutboundTotal()==1 && !join.d.canIdleDualRadio());
    join.loop(150);
    assert(join.r.tx.size()==10 && join.r.tx[0]==0x2e && !join.r.tx[1] && !join.r.tx[5]);
    join.loop(250);
    gps.r.rx=join.r.tx; gps.loop(250);
    assert(!gps.r.calls && gps.m.getFreeCount()==5);
    const auto response=250+gps.hop.cycleMs()+30;
    gps.loop(355); gps.loop(response-1); assert(!gps.r.calls);
    gps.loop(response); assert(gps.r.calls==1 && gps.r.tx.size()==16 && gps.r.tx[5]==1);
    gps.loop(response+100);
    join.r.rx=gps.r.tx; join.loop(response+100);
    assert(join.hop.lastSource()==Time::GPS && join.m.getOutboundTotal()==1);
    join.loop(response+395); assert(join.r.calls==2 && join.r.ids[1]==88);
    join.loop(response+495);
    assert(join.d.complete==2 && gps.d.complete==1 && join.m.getFreeCount()==5);
    join.loop(response+gps.hop.cycleMs()+150); assert(join.r.calls==2); // fallback was cancelled
    Station blocked(Time::Local,0);
    blocked.r.busy=true; blocked.loop(150);
    assert(!blocked.r.calls && blocked.m.getFreeCount()==5);
    blocked.r.busy=false; blocked.loop(1500);
    assert(blocked.r.calls==1 && blocked.r.tx.size()==10);
    blocked.loop(1600); blocked.loop(27369);
    assert(blocked.r.calls==1);
    blocked.loop(27370);
    assert(blocked.r.calls==2 && blocked.r.tx.size()==16 && blocked.r.tx[5]==4);
    Station full(Time::Local,0);
    for (unsigned i=0;i<5;i++) {
      auto* candidate=full.d.obtainNewPacket();
      candidate->header=ROUTE_TYPE_DIRECT; candidate->payload_len=1; candidate->payload[0]=i;
      assert(full.d.sendPacket(candidate,1)==(i<4));
    }
    assert(full.m.getFreeCount()==1);
    full.loop(150); assert(full.r.tx.size()==10);
    full.loop(250); assert(full.m.getOutboundTotal()==4 && full.m.getFreeCount()==1);

    // Exercise the dispatcher with an unsolicited pulse. A busy channel
    // drops that opportunity, and stagger must not accumulate each cycle.
    Station source(Time::USB,223);
    mesh::HopPlan plan; plan.count=5;
    source.hop.start(plan,mesh::FrequencyHopping::Mode::Leader,100);
    source.hop.beginSync(100,223);
    source.hop.pulse_seconds=2;
    for (unsigned i=1;i<=3;++i) {
      const auto t=100+2000*i+233;
      source.hop.setClock(Time::USB,1798000000+i*2,t-10);
      source.loop(t-1);
      assert(source.r.calls==(i==3 ? 1 : 0));
      source.r.busy=i==1;
      source.loop(t);
      source.r.busy=false;
      source.loop(t+100);
      assert(source.r.calls==i-1 && !source.hop.dataStarts());
      assert(source.m.getFreeCount()==5 && !source.m.getOutboundTotal());
      if (i==1) continue;
      assert(source.r.tx.size()==16 && source.r.tx[0]==0x2e && !source.r.tx[1]);
      assert(source.r.tx[5]==2 && source.r.tx[14]==233 && !source.r.tx[15]);
    }
  }
  {
    using Hop=mesh::FrequencyHopping;
    auto queue=[](Station& s, uint8_t id) {
      auto* p=s.d.obtainNewPacket();
      p->header=ROUTE_TYPE_DIRECT; p->payload_len=1; p->payload[0]=id;
      assert(s.d.sendPacket(p,1));
    };
    for (bool retained : {false,true}) {
      Station s(Hop::Clock::None,0);
      s.hop.start({},Hop::Mode::Leader,100); s.hop.beginSync(100,0);
      s.d.cad=true;
      queue(s,42);
      if (retained) {
        s.r.outcomes[0]=Radio::Unknown;
        s.loop(510);
        assert(s.r.calls==1 && s.m.getOutboundTotal()==0 && !s.d.failed);
      }
      queue(s,43);
      // Even a clear CAD can consume the entire window. Repeated misses
      // release only that packet, including an out-of-queue physical retry.
      s.r.scan_ms=retained ? 66 : Hop::TxClose;
      for (unsigned i=0; i<10; ++i) {
        s.loop(900+i*Hop::SlotMs);
        assert(!s.d.failed && !s.d.complete && s.r.calls==unsigned(retained));
      }
      s.loop(4900);
      assert(s.d.failed==1 && (s.d.getErrFlags() & ERR_EVENT_CAD_TIMEOUT));
      assert(s.m.getOutboundTotal()==1 && s.m.getFreeCount()==4);
      s.r.scan_ms=Hop::TxClose-1;
      s.loop(5300); s.loop(5420);
      assert(s.d.complete==1 && s.d.failed==1 && s.r.ids.back()==43);
    }
    // A normal short scan that starts late breaks an overrun streak.
    Station s(Hop::Clock::None,0);
    s.hop.start({},Hop::Mode::Leader,100); s.hop.beginSync(100,0);
    s.d.cad=true;
    queue(s,44);
    s.r.scan_ms=66; s.loop(500);
    s.r.scan_ms=4; s.loop(4518);
    s.r.scan_ms=66; s.loop(4900);
    assert(!s.d.failed && !s.r.calls && s.m.getOutboundTotal()==1);
    s.r.scan_ms=4; s.loop(5310); s.loop(5420);
    assert(s.d.complete==1 && !s.d.failed);
    // An optional retry reaches the same active scan after its passive
    // window. Expire the two waits independently without cycling forever.
    s.d.passive=true;
    queue(s,45);
    s.r.scan_ms=66;
    s.loop(5710);
    s.loop(10100);
    assert(!s.d.failed && s.m.getOutboundTotal()==1);
    s.loop(14100);
    assert(s.d.failed==1 && (s.d.getErrFlags() & ERR_EVENT_CAD_TIMEOUT));
    assert(s.m.getFreeCount()==5 && s.r.calls==1);
    // Control frames have a wider window. A long CAD can still succeed.
    Station join(Hop::Clock::USB,0);
    join.d.cad=true; join.r.scan_ms=66;
    join.loop(150);
    assert(join.r.calls==1 && join.r.tx.size()==10);
  }
  {
    // A lost radio start just before lock expiry must not pin the failed
    // TX while the follower waits indefinitely for a new pair of samples.
    using Hop=mesh::FrequencyHopping;
    for (auto mode : {Hop::Mode::Auto, Hop::Mode::Follow}) {
      Station station(Hop::Clock::None,0,60);
      auto& h=station.hop;
      h.start({},mode,100); h.beginSync(100,0);
      h.capture(h.frequencyHz(1)/1e6f,215,100); assert(h.acceptTaggedData(215));
      h.capture(h.frequencyHz(2)/1e6f,615,100); assert(h.acceptTaggedData(615));
      // Queue fresh work just before lock loss so this exercises a failed
      // radio start, independently of the shorter outbound lifetime.
      const uint32_t tx=615+h.lockHoldMs()-105;
      station.loop(tx-1);
      auto* packet=station.d.obtainNewPacket();
      packet->header=ROUTE_TYPE_DIRECT; packet->payload_len=1; packet->payload[0]=42;
      assert(station.d.sendPacket(packet,1));
      station.r.outcomes={Radio::Unknown};
      station.loop(tx);
      assert(station.r.calls==1 && !station.d.failed && !station.d.getNumExpired()
             && station.m.getFreeCount()==4);
      station.r.receiving=false;
      station.loop(tx+201);
      assert(!strcmp(h.status(),"search") && station.d.failed==1 && station.m.getFreeCount()==5);
      station.loop(tx+8202);
      assert(station.r.recoveries==1 && station.r.calls==1);
    }
  }
  for (auto csv : {"50,,860,870,125,12,5","50,,902,928,125,12,5"}) {
    Fixture longFrame;
    longFrame.r.expose_profiles=true;
    auto& clock=longFrame.r.profiles_data.hopping;
    mesh::HopPlan p;
    assert(mesh::HopPlan::parse(csv,p));
    clock.start(p,mesh::FrequencyHopping::Mode::Leader,100);
    longFrame.r.outcomes={Radio::Success};
    longFrame.r.packet_airtime=9806; // 254 bytes, SF12/BW125, CR5, 32 symbols
    auto* packet=longFrame.d.obtainNewPacket();
    assert(packet);
    packet->header=ROUTE_TYPE_TRANSPORT_DIRECT | (PAYLOAD_TYPE_RAW_CUSTOM << 2);
    packet->setPathHashSizeAndCount(2,32);
    memset(packet->path,0x55,sizeof packet->path);
    packet->payload_len=MAX_PACKET_PAYLOAD;
    memset(packet->payload,0xAB,sizeof packet->payload);
    assert(packet->getRawLength()==254);
    Parser parser(longFrame.r,longFrame.c,longFrame.m);
    mesh::Packet received;
    uint8_t raw[MAX_TRANS_UNIT]={packet->header};
    raw[5]=packet->path_len;
    assert(parser.tryParsePacket(&received,raw,254) && received.payload_len==184);
    assert(!parser.tryParsePacket(&received,raw,255)); // 185 payload bytes
    assert(longFrame.d.sendPacket(packet,1));
    longFrame.loop(110);
    assert(longFrame.r.calls==1 && longFrame.r.sending);
    clock.sent(110,longFrame.r.packet_airtime);
    longFrame.r.sending=false; // withhold simulated TxDone
    for (uint32_t t=500;t<9916;t+=400) {
      clock.tick(t);
      longFrame.loop(t);
      assert(!longFrame.d.failed && !longFrame.d.complete && longFrame.r.calls==1);
    }
    longFrame.r.sending=true;
    longFrame.loop(9916);
    assert(longFrame.d.complete==1 && !longFrame.d.failed && clock.slot()==24);
  }
  Fixture f;
  f.r.expose_profiles = true;
  auto& hop = f.r.profiles_data.hopping;
  hop.start({}, mesh::FrequencyHopping::Mode::Leader,100);
  f.r.outcomes={Radio::Success,Radio::Success};
  f.queue(10,1); f.queue(20,1);
  f.loop(101); f.loop(109);
  assert(!f.r.calls && f.m.getOutboundTotal()==2);
  f.loop(110); assert(f.r.calls==1); hop.sent(110); f.loop(111); f.loop(115);
  f.loop(400); assert(f.r.calls==1 && f.m.getOutboundTotal()==1);
  hop.tick(500); f.loop(521); assert(f.r.calls==1);
  hop.tick(900); f.loop(913); assert(f.r.calls==2);
  f.loop(914); assert(f.d.complete==2 && !f.d.failed);
  hop.start({},mesh::FrequencyHopping::Mode::Follow,1000);
  f.queue(30,1);
  for (unsigned i=0;i<150;i++) { hop.tick(1012+i*400); f.loop(1012+i*400); }
  assert(f.r.calls==2 && f.m.getOutboundTotal()==1);
}
"""


class FrequencyHoppingTests(unittest.TestCase):
    def build_run(self, work, source, flags):
        (work / "test.cpp").write_text(source)
        exe = work / ("test.exe" if os.name == "nt" else "test")
        args = [os.environ.get("CXX", "g++"), "-std=c++17", "-DMESH_ENABLE_FHSS=1"]
        if os.name != "nt":
            args += ["-fsanitize=address,undefined", "-fno-sanitize-recover=all", "-fno-pie", "-no-pie"]
        subprocess.run(args + flags + ["-Isrc", str(work / "test.cpp"), "-o", str(exe)],
                       cwd=ROOT, check=True, timeout=90)
        subprocess.run([str(exe)], check=True, timeout=15, env=dict(os.environ, ASAN_OPTIONS="detect_leaks=0"))

    def test_commands_storage_and_timing(self):
        with tempfile.TemporaryDirectory() as temp:
            work = Path(temp)
            (work / "Dispatcher.h").write_text(MOCK_RADIO)
            (work / "helpers").mkdir()
            transaction = (ROOT / "src/helpers/ContactFileTransaction.h").read_text()
            transaction = transaction.replace('#include "IdentityStore.h"', '#include <helpers/IdentityStore.h>')
            (work / "helpers/ContactFileTransaction.h").write_text(transaction)
            for platform in ("ESP32_PLATFORM", "NRF52_PLATFORM", "STM32_PLATFORM"):
                with self.subTest(platform=platform):
                    flags = ["-DMESH_FHSS_ONLY=1"] if platform == "STM32_PLATFORM" else []
                    self.build_run(work, HARNESS, flags + ["-D" + platform, "-I" + str(work),
                        "-Itest/fixtures/radio_profiles/mocks", "-Isrc/helpers", "-Iexamples/simple_repeater"])

            self.build_run(work, HARNESS, ["-DMESH_FHSS_ONLY=1", "-DSTM32_PLATFORM=1",
                "-DWIO_E5_MINI_NO_EXTERNAL_SENSORS=1", "-I" + str(work),
                "-Itest/fixtures/radio_profiles/mocks", "-Isrc/helpers", "-Iexamples/simple_repeater"])

    def test_dispatcher_queue(self):
        with tempfile.TemporaryDirectory() as temp:
            fixture = (ROOT / "test/fixtures/pre_tx_retry/main.cpp").read_text().split("int main()")[0]
            for compact in (False, True):
                flags = ["-DSTM32_PLATFORM=1", "-DMESH_ROLE_COMPANION=1", "-DMESH_FHSS_ONLY=1",
                         "-DWIO_E5_MINI_NO_EXTERNAL_SENSORS=1"] if compact else []
                self.build_run(Path(temp), fixture + DISPATCHER, flags + ["-DMESH_W12_PRAM_SEQ_TX_LAB=1",
                    "-Itest/mocks", "src/Dispatcher.cpp", "src/Packet.cpp", "src/helpers/StaticPoolPacketManager.cpp"])

    def test_display_yields_service_both_scanners(self):
        if __package__:
            from .cpp_source import body
        else:
            from cpp_source import body
        fixture = r"""
#include <RadioProfiles.h>
#include <cassert>
struct Driver {
  mesh::RadioProfiles data;
  int calls = 0;
  mesh::RadioProfiles* profiles() { return &data; }
  void loop() { ++calls; }
} radio_driver;
struct Display {
  void (*renderYield)();
  void setRenderYieldCallback(void (*cb)()) { renderYield = cb; }
} display;
int main() {
  CALLBACK);
  auto& r = radio_driver.data;
  display.renderYield();
  assert(radio_driver.calls == 0);
  r.secondary.mode = mesh::RadioProfileMode::Rx;
  display.renderYield();
  assert(radio_driver.calls == 1);
  r.secondary.mode = mesh::RadioProfileMode::Off;
  r.hopping.start({}, mesh::FrequencyHopping::Mode::Follow, 0);
  assert(r.hoppingActive() && !r.enabled());
  display.renderYield();
  assert(radio_driver.calls == 2);
}
"""
        with tempfile.TemporaryDirectory() as temp:
            for board in ("lilygo_tdeck", "lilygo_tlora_pager", "thinknode_m9"):
                with self.subTest(board=board):
                    target = (ROOT / "variants" / board / "target.cpp").read_text()
                    callback = body(target, "display.setRenderYieldCallback(")
                    self.build_run(Path(temp), fixture.replace("CALLBACK", callback), [])

    def test_lr11xx_short_frame_phase(self):
        if __package__:
            from .cpp_source import body
        else:
            from cpp_source import body
        lib = ROOT / "src/helpers/radiolib"
        capture = body((lib / "RadioLibWrappers.cpp").read_text(),
                       "if (_profiles.hoppingActive() && _active_profile == 0)")
        fixture = r"""
#include <FrequencyHopping.h>
#include <cassert>
struct RadioLibWrapper {
  virtual uint32_t getEstAirtimeFor(int) { return 75; }
  bool usesLR1121Policy() const { return true; }
  struct {
    mesh::FrequencyHopping hopping;
    bool hoppingActive() const { return hopping.active(); }
  } _profiles;
  void receive(int len, uint32_t rx_done_ms) {
    const int _active_profile = 0;
    const float _cur_freq = _profiles.hopping.targetMHz();
    CAPTURE
  }
};
struct Device : RadioLibWrapper { ESTIMATE };
int main() {
  Device radio;
  auto& hop = radio._profiles.hopping;
  hop.start({}, mesh::FrequencyHopping::Mode::Auto, 1000);
  assert(radio.getEstAirtimeFor(16) == 200);
  radio.receive(16, 1000 + hop.TxMid + 75);
  assert(hop.acceptTaggedData(1091));
  hop.tick(1399); assert(hop.slot() == 0);
  hop.tick(1400); assert(hop.slot() == 1);
}
"""
        with tempfile.TemporaryDirectory() as temp:
            for chip, flag in ((1110, "MESH_RADIO_PROFILE_CHIP=1110"),
                               (1121, "MESH_RADIO_PROFILE_CHIP=1121"),
                               (1121, "MESH_RADIO_AUTO_LR1121=1")):
                with self.subTest(flag=flag):
                    wrapper = (lib / f"CustomLR{chip}Wrapper.h").read_text()
                    estimate = body(wrapper, "uint32_t getEstAirtimeFor(int len_bytes) override")
                    self.build_run(Path(temp), fixture.replace("CAPTURE", capture).replace("ESTIMATE", estimate),
                                   ["-D" + flag])

    def test_sx1262_raw_255(self):
        src = os.environ.get("MESH_TEST_RADIOLIB_SRC")
        if not src:
            self.skipTest("Set MESH_TEST_RADIOLIB_SRC to the RadioLib src directory")
        if __package__:
            from .cpp_source import body
        else:
            from cpp_source import body
        lib = Path(src).resolve()
        wrapper = (ROOT / "src/helpers/radiolib/RadioLibWrappers.cpp").read_text()
        methods = "\n".join(body(wrapper, sig) for sig in (
            "uint32_t RadioLibWrapper::getEstAirtimeFor(",
            "void RadioLibWrapper::restoreHopPreamble(",
            "bool RadioLibWrapper::startSendRaw(",
            "void RadioLibWrapper::onSendFinished(",
            "bool RadioLibWrapper::isSendComplete("))
        fixture = (ROOT / "test/fixtures/fhss_sx1262/main.cpp").read_text()
        sources = ["Hal.cpp", "protocols/PhysicalLayer/PhysicalLayer.cpp",
                   "utils/Utils.cpp", "utils/CRC.cpp", "utils/ConvCode.cpp"]
        sources += ["modules/SX126x/" + name + ".cpp" for name in
                    ("SX1262", "SX126x", "SX126x_commands", "SX126x_config", "SX126x_LR_FHSS")]
        with tempfile.TemporaryDirectory() as temp:
            flags = ["-std=c++20", "-DRADIOLIB_STATIC_ONLY=1", "-I" + str(lib)]
            # RadioLib 7.8.1 standby issues an empty NOP via memcpy(dst, NULL, 0).
            # Limit the nonnull exception to the upstream SPI translation unit.
            module = Path(temp) / "Module.o"
            checks = [] if os.name == "nt" else ["-fno-pie", "-fsanitize=address,undefined",
                                                 "-fno-sanitize=nonnull-attribute", "-fno-sanitize-recover=all"]
            subprocess.run([os.environ.get("CXX", "g++"), *flags, *checks, "-c", str(lib / "Module.cpp"),
                            "-o", str(module)], check=True, timeout=60)
            self.build_run(Path(temp), fixture.replace("@METHODS@", methods),
                           [*flags, str(module), *[str(lib / name) for name in sources]])


if __name__ == "__main__":
    unittest.main()
