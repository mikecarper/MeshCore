#!/usr/bin/env python3
"""Compile the real Dispatcher old timer/API for normal and compact radios; no PIO."""
from pathlib import Path
import os,re,shutil,subprocess,tempfile,unittest
from cpp_source import body
ROOT=Path(__file__).resolve().parents[1]
MAIN=r'''
#include <Dispatcher.h>
#include <helpers/StaticPoolPacketManager.h>
#include <cassert>
#include <cstring>
class Clock:public mesh::MillisecondClock {public:unsigned long now=0;unsigned long getMillis()override{return now;}};
class Radio:public mesh::Radio {
 public:
 bool admit=true,calibrating=false,rxps=false;uint32_t configured_cadence_ms=0;unsigned checked_old=0,old_resets=0,primary_resets=0;
 @OLD_FIELDS@
 @OLD_METHODS@
#if MESH_COMPACT_STM32_RADIO
 static constexpr bool SupportsRxPowerSaving=false;
 static_assert(!SupportsRxPowerSaving, "Compact RXPS contract");
 @COMPACT_RXPS_CAPABILITY@
#endif
 void begin()override{}
 mesh::RadioProfiles* config=nullptr;
 mesh::RadioProfiles* profiles()override{return config;}
 const mesh::RadioProfiles* profiles()const override{return config;}
 int recvRaw(uint8_t*,int)override{return 0;}
 uint32_t getEstAirtimeFor(int)override{return 1;}
 float packetScore(float,int)override{return 0;}
 bool startSendRaw(const uint8_t*,int)override{return false;}
 bool isSendComplete()override{return false;}
 void onSendFinished()override{}
 bool isInRecvMode()const override{return true;}
 bool isCalibratingNoiseFloor()const override{return calibrating;}
#if !MESH_COMPACT_STM32_RADIO
 bool isRxPowerSavingEnabled()const override{return rxps;}
#endif
#if !MESH_COMPACT_STM32_RADIO || MESH_WARM_RX_REFRESH
 void configureAGCMaintenance(uint32_t ms)override{configured_cadence_ms=ms;}
#endif
 void resetAGC()override{++primary_resets;}
 bool tryResetAGC()override{
#if MESH_COMPACT_STM32_RADIO && MESH_ENABLE_OLD_AGC
  // Compact radios share this checked entry point between both timers.
  return resetAGCIfIdle();
#else
  if(!admit)return false;
  resetAGC();return true;
#endif
 }
 bool resetAGCIfIdle(bool=true){++checked_old;if(!admit)return false;++old_resets;return true;}
};
#if MESH_ENABLE_OLD_AGC && (!MESH_COMPACT_STM32_RADIO || MESH_WARM_RX_REFRESH)
class Unsupported:public Radio {public:@UNSUPPORTED_CAPABILITY@};
#endif
class Dispatcher:public mesh::Dispatcher {
 public:
 using mesh::Dispatcher::getNextQueueWakeDelay;
 uint32_t primary_ms=0;
 Dispatcher(Radio&r,Clock&c,StaticPoolPacketManager&m):mesh::Dispatcher(r,c,m){}
 mesh::DispatcherAction onRecvPacket(mesh::Packet*)override{return ACTION_RELEASE;}
 int getAGCResetInterval()const override{return primary_ms;}
};
struct Fixture {Clock c;Radio r;StaticPoolPacketManager m{4};Dispatcher d{r,c,m};void loop(uint32_t n){c.now=n;d.loop();}void begin(uint32_t n=0){c.now=n;d.begin();loop(n);}};
#if MESH_ENABLE_OLD_AGC && (!MESH_COMPACT_STM32_RADIO || MESH_WARM_RX_REFRESH)
// A checked chip implementation can distinguish a hardware failure from a
// busy owner. Compile it through the real virtual Radio/Dispatcher boundary.
class CheckedRadio:public Radio {
 public:
 mesh::AGCMaintenanceResult result=mesh::AGCMaintenanceResult::Failed;
 unsigned attempts=0,applied=0;
 mesh::AGCMaintenanceResult periodicOldAGCMaintenance() override {
  ++attempts;if(result==mesh::AGCMaintenanceResult::Applied)++applied;return result;
 }
};
struct CheckedFixture {Clock c;CheckedRadio r;StaticPoolPacketManager m{4};Dispatcher d{r,c,m};void loop(uint32_t n){c.now=n;d.loop();}void begin(){d.begin();loop(0);}};
#endif
int main(int argc,char**argv){assert(argc==2);const char*s=argv[1];
 if(!strcmp(s,"default_range")){Radio r;assert(r.supportsOldAGC()&&r.getOldAGCInterval()==mesh::AGC_OLD_AUTO);assert(r.setOldAGCInterval(86400));assert(r.getOldAGCInterval()==86400);assert(!r.setOldAGCInterval(86401));assert(r.getOldAGCInterval()==86400);assert(r.setOldAGCInterval(0));assert(r.getOldAGCInterval()==0);assert(r.setOldAGCInterval(mesh::AGC_OLD_AUTO));assert(mesh::oldAGCIntervalMillis(r.getOldAGCInterval())==0);Radio fresh;assert(fresh.getOldAGCInterval()==mesh::AGC_OLD_AUTO);}
 else if(!strcmp(s,"old_only_wake")){Fixture f;assert(f.r.setOldAGCInterval(4));f.begin(100);uint32_t delta=0;assert(f.d.getNextQueueWakeDelay(delta)&&delta==4000);f.loop(4099);assert(f.r.old_resets==0);f.loop(4100);assert(f.r.old_resets==1&&f.r.primary_resets==0);f.loop(4100);assert(f.r.old_resets==1);}
 else if(!strcmp(s,"disabled")){Fixture f;f.begin();f.loop(999999);assert(!f.r.old_resets&&!f.r.checked_old);uint32_t delta=99;assert(!f.d.getNextQueueWakeDelay(delta));}
 else if(!strcmp(s,"single_auto")){
  Fixture f;f.d.primary_ms=16000;f.begin();
  // Primary backoff must neither postpone nor accelerate the old timer.
  for(uint32_t t:{16000U,32000U,64000U,96000U,156000U,216000U})f.loop(t);
  assert(f.r.primary_resets+f.r.old_resets==6);
  uint32_t delay=0;assert(f.d.getNextQueueWakeDelay(delay)&&delay==24000);
  const auto previous=f.r.old_resets;
  f.loop(239999);assert(f.r.old_resets==previous);
  f.loop(240000);assert(f.r.old_resets==previous+1);
  assert(f.d.getNextQueueWakeDelay(delay)&&delay==36000);
  assert(f.r.getOldAGCInterval()==mesh::AGC_OLD_AUTO);
 }
 else if(!strcmp(s,"radio2_auto")){
  mesh::RadioProfiles profiles;Fixture f;f.r.config=&profiles;f.d.primary_ms=600000;f.begin();
  f.loop(240000);assert(f.r.old_resets==1);
  f.r.admit=false;f.loop(480000);assert(f.r.checked_old==2);
  profiles.secondary.mode=mesh::RadioProfileMode::Rx;f.loop(480250);
  f.r.admit=true;f.loop(480500);assert(f.r.checked_old==2);
  profiles.secondary.mode=mesh::RadioProfileMode::RxTx;f.loop(481000);
  profiles.secondary.mode=mesh::RadioProfileMode::Off;f.loop(482000);
  f.loop(600000);const auto previous=f.r.old_resets;
  f.loop(721999);assert(f.r.old_resets==previous);
  f.loop(722000);assert(f.r.old_resets==previous+1);
  assert(f.r.getOldAGCInterval()==mesh::AGC_OLD_AUTO);
 }
 else if(!strcmp(s,"radio2_explicit")){
  mesh::RadioProfiles profiles;Fixture f;f.r.config=&profiles;f.d.primary_ms=600000;
  assert(f.r.setOldAGCInterval(0));f.begin();f.loop(240000);assert(!f.r.checked_old);
  assert(f.r.setOldAGCInterval(10));f.loop(241000);
  profiles.secondary.mode=mesh::RadioProfileMode::RxTx;f.loop(246000);
  f.loop(251000);assert(f.r.old_resets==1);
  profiles.secondary.mode=mesh::RadioProfileMode::Off;f.loop(255000);
  f.loop(261000);assert(f.r.old_resets==2&&f.r.getOldAGCInterval()==10);
 }
 else if(!strcmp(s,"deferred")){Fixture f;f.r.setOldAGCInterval(2);f.r.admit=false;f.begin();f.loop(2000);assert(f.r.checked_old==1&&!f.r.old_resets);f.loop(2249);assert(f.r.checked_old==1);f.r.admit=true;f.loop(2250);assert(f.r.checked_old==2&&f.r.old_resets==1);f.loop(4249);assert(f.r.old_resets==1);f.loop(4250);assert(f.r.old_resets==2);}
 else if(!strcmp(s,"both_due")){
  Fixture f;f.d.primary_ms=8000;f.r.setOldAGCInterval(8);f.begin();
  f.loop(8001);assert(f.r.old_resets==1&&f.r.primary_resets==0);
  uint32_t delay=0;assert(f.d.getNextQueueWakeDelay(delay)&&delay==250);
  f.loop(8252);
#if MESH_COMPACT_STM32_RADIO
  assert(f.r.old_resets==2&&f.r.primary_resets==0);
#else
  assert(f.r.old_resets==1&&f.r.primary_resets==1);
#endif
  // A deferred primary must leave the independent old deadline at 16001.
  assert(f.d.getNextQueueWakeDelay(delay)&&delay==7749);
 }
 else if(!strcmp(s,"disable_reenable_wrap")){Fixture f;const uint32_t start=0xfffffff0U;f.r.setOldAGCInterval(2);f.begin(start);f.loop(uint32_t(start+1999));assert(!f.r.old_resets);f.loop(uint32_t(start+2000));assert(f.r.old_resets==1);f.r.setOldAGCInterval(0);f.loop(uint32_t(start+2001));f.loop(uint32_t(start+9000));assert(f.r.old_resets==1);f.r.setOldAGCInterval(2);f.loop(uint32_t(start+9001));f.loop(uint32_t(start+11000));assert(f.r.old_resets==1);f.loop(uint32_t(start+11001));assert(f.r.old_resets==2);}
#if MESH_ENABLE_OLD_AGC && (!MESH_COMPACT_STM32_RADIO || MESH_WARM_RX_REFRESH)
 else if(!strcmp(s,"checked_failure")) {
  using Result=mesh::AGCMaintenanceResult;CheckedFixture f;assert(f.r.setOldAGCInterval(2));f.begin();
  f.loop(2000);assert(f.r.attempts==1&&!f.r.applied);uint32_t delay=0;
  assert(f.d.getNextQueueWakeDelay(delay)&&delay==2000);
  f.loop(2250);f.loop(3999);assert(f.r.attempts==1&&!f.r.applied);
  f.r.result=Result::Deferred;f.loop(4000);assert(f.r.attempts==2&&!f.r.applied);
  assert(f.d.getNextQueueWakeDelay(delay)&&delay==250);
  f.loop(4249);assert(f.r.attempts==2);f.r.result=Result::Applied;f.loop(4250);
  assert(f.r.attempts==3&&f.r.applied==1);
  assert(f.d.getNextQueueWakeDelay(delay)&&delay==2000);
  f.loop(6249);assert(f.r.attempts==3);f.loop(6250);assert(f.r.attempts==4&&f.r.applied==2);
 }
 else if(!strcmp(s,"unsupported")){Unsupported r;assert(!r.supportsOldAGC()&&!r.setOldAGCInterval(600)&&r.getOldAGCInterval()==0);assert(r.periodicOldAGCMaintenance()==mesh::AGCMaintenanceResult::Deferred&&!r.checked_old);}
#endif
 else if(!strcmp(s,"rxps_suspends_primary_only")){
  Fixture f;f.d.primary_ms=16000;f.r.rxps=true;f.begin();f.loop(50000);
  assert(!f.r.primary_resets);uint32_t delay=0;
  assert(f.d.getNextQueueWakeDelay(delay)&&delay==190000);
  f.loop(240000);assert(f.r.old_resets==1&&!f.r.primary_resets);
  assert(f.d.primary_ms==16000);f.r.setOldAGCInterval(2);f.loop(240001);f.loop(242001);
  assert(f.r.old_resets==2&&!f.r.primary_resets);
  f.r.setOldAGCInterval(0);f.r.rxps=false;f.loop(242002);f.loop(258001);
  assert(!f.r.primary_resets);f.loop(258003);assert(f.r.primary_resets==1&&f.d.primary_ms==16000);
 }
 else if(!strcmp(s,"cadence_units")){Fixture f;f.d.primary_ms=16000;f.begin();
#if MESH_WARM_RX_REFRESH && !MESH_COMPACT_STM32_RADIO
 assert(f.r.configured_cadence_ms==16000);f.r.rxps=true;f.loop(1);assert(f.r.configured_cadence_ms==0);f.r.rxps=false;f.loop(2);assert(f.r.configured_cadence_ms==16000);
#endif
 }
 else if(!strcmp(s,"disabled_api")){Fixture f;assert(!f.r.supportsOldAGC()&&!f.r.setOldAGCInterval(600)&&f.r.getOldAGCInterval()==0);assert(f.r.periodicOldAGCMaintenance()==mesh::AGCMaintenanceResult::Deferred);f.d.primary_ms=16000;
#if MESH_COMPACT_STM32_RADIO
 assert(!f.r.supportsRxPowerSaving()&&!f.r.setRxPowerSaving(true,1000,1000));assert(!f.r.isRxPowerSavingEnabled());
 mesh::Radio& api=f.r;
 assert(!api.supportsRxPowerSaving()&&!api.isRxPowerSavingEnabled());
 assert(!api.isRxPowerSavingContinuousFallback());
 assert(!api.supportsRxPowerSavingRfRxDisable()&&!api.isRxPowerSavingRfRxDisabled());
 assert(!api.setRxPowerSavingRfRxDisabled(true)&&!api.setRxPowerSavingRfRxDisabled(false));
 f.begin();f.loop(16001);assert(f.r.primary_resets==1&&f.d.primary_ms==16000);
#else
 f.r.rxps=true;f.begin();f.loop(50000);assert(!f.r.primary_resets&&!f.r.checked_old);uint32_t delay=0;assert(!f.d.getNextQueueWakeDelay(delay));f.r.rxps=false;f.loop(50001);f.loop(66002);assert(f.r.primary_resets==1&&f.d.primary_ms==16000);
#endif
 }
 else assert(false);
}
'''
class OldAGCAllRadios(unittest.TestCase):
 @classmethod
 def setUpClass(cls):
  c=os.environ.get('CXX')or shutil.which('g++')or shutil.which('clang++');assert c
  cls.tmp=tempfile.TemporaryDirectory(prefix='meshcore-old-all-');cls.addClassCleanup(cls.tmp.cleanup);w=Path(cls.tmp.name);h=(ROOT/'src/helpers/radiolib/RadioLibWrappers.h').read_text();cpp=(ROOT/'src/helpers/radiolib/RadioLibWrappers.cpp').read_text()
  # A synthetic no-op backend stays unsupported independently of LR2021's
  # evolving hardware implementation. Concrete LR capability has its own tests.
  unsupported='bool supportsOldAGC() const override { return false; }'
  compact_cap='virtual '+body((ROOT/'src/helpers/radiolib/CustomSTM32WLxWrapper.h').read_text(),'bool supportsRxPowerSaving(')
  methods='\n'.join(body(h,s).replace(' override','')for s in('bool supportsOldAGC(','bool setOldAGCInterval(','uint32_t getOldAGCInterval('))+'\n'+body(cpp,'mesh::AGCMaintenanceResult RadioLibWrapper::periodicOldAGCMaintenance(').replace('RadioLibWrapper::','')
  # Compile the production conditional around its actual field and methods;
  # the model must not bypass an incorrect compact capability guard.
  field=h.index('  uint32_t _old_agc_seconds=mesh::AGC_OLD_AUTO;')
  guard=h[h.rfind('#if ',0,field):].splitlines()[0]
  method_at=h.index('  bool supportsOldAGC() const override')
  assert h[h.rfind('#if ',0,method_at):].splitlines()[0]==guard
  body_at=cpp.index('mesh::AGCMaintenanceResult RadioLibWrapper::periodicOldAGCMaintenance(')
  assert cpp[cpp.rfind('#if ',0,body_at):].splitlines()[0]==guard
  methods=guard+'\n'+methods+'\n#endif'
  fields=guard+'\nuint32_t _old_agc_seconds=mesh::AGC_OLD_AUTO;\n#endif'
  cls.binaries=[]
  for mode,flag,pulse,enabled in [('normal',None,0,True),('warm',None,1,True),('wio','WIO_E5_MINI_COMPACT_UNSUPPORTED_AGC',0,True),('stm32_companion','STM32WL_COMPANION_COMPACT_UNSUPPORTED_AGC',0,True),('wio_default_off','WIO_E5_MINI_COMPACT_UNSUPPORTED_AGC',0,False),('stm32_default_off','STM32WL_COMPANION_COMPACT_UNSUPPORTED_AGC',0,False),('normal_explicit_off',None,0,False),('warm_explicit_off',None,1,False),('wio_warm','WIO_E5_MINI_COMPACT_UNSUPPORTED_AGC',1,True),('stm32_warm','STM32WL_COMPANION_COMPACT_UNSUPPORTED_AGC',1,True),('wio_warm_default_off','WIO_E5_MINI_COMPACT_UNSUPPORTED_AGC',1,False),('stm32_warm_default_off','STM32WL_COMPANION_COMPACT_UNSUPPORTED_AGC',1,False)]:
   src=w/(mode+'.cpp');src.write_text(MAIN.replace('@COMPACT_RXPS_CAPABILITY@',compact_cap).replace('@UNSUPPORTED_CAPABILITY@',unsupported).replace('@OLD_FIELDS@',fields).replace('@OLD_METHODS@',methods),encoding='ascii');exe=w/mode;cmd=[c,'-std=c++17','-Wall','-Wextra','-DMESH_WARM_RX_REFRESH='+str(pulse),'-I'+str(ROOT/'test/mocks'),'-I'+str(ROOT/'src'),str(ROOT/'src/Dispatcher.cpp'),str(ROOT/'src/Packet.cpp'),str(ROOT/'src/helpers/StaticPoolPacketManager.cpp'),str(src),'-o',str(exe)]
   if flag:cmd.insert(4,'-D'+flag+'=1')
   if flag and enabled:cmd.insert(4,'-DMESH_ENABLE_OLD_AGC=1')
   if not flag and not enabled:cmd.insert(4,'-DMESH_ENABLE_OLD_AGC=0')
   built=subprocess.run(cmd,capture_output=True,text=True,timeout=60)
   if built.returncode:raise AssertionError(built.stdout+'\n'.join(x for x in built.stderr.splitlines()if 'error:'in x or 'undefined reference'in x))
   cls.binaries.append((mode,exe,enabled))
 def scenario(self,name):
  for mode,exe,enabled in self.binaries:
   if (name=='disabled_api')==enabled:continue
   if name=='rxps_suspends_primary_only'and (mode.startswith('wio')or mode.startswith('stm32')):continue
   if name=='unsupported'and mode!='normal':continue
   if name=='checked_failure'and mode in ('wio','stm32_companion'):continue
   with self.subTest(mode=mode):
    run=subprocess.run([str(exe),name],capture_output=True,text=True,timeout=10);self.assertEqual(run.returncode,0,run.stdout+run.stderr)
 def test_default_range_and_reboot_off(self):self.scenario('default_range')
 def test_old_only_wakes_without_primary(self):self.scenario('old_only_wake')
 def test_disabled(self):self.scenario('disabled')
 def test_single_auto_with_adaptive_primary(self):self.scenario('single_auto')
 def test_radio2_cancels_deferred_auto_and_restarts_on_disable(self):self.scenario('radio2_auto')
 def test_radio2_leaves_explicit_settings_alone(self):self.scenario('radio2_explicit')
 def test_ownership_defer_and_exact_long_cadence(self):self.scenario('deferred')
 def test_checked_failure_uses_normal_cadence_while_busy_retries_and_success_advances(self):self.scenario('checked_failure')
 def test_both_due_never_reset_twice_in_one_loop(self):self.scenario('both_due')
 def test_disable_reenable_and_millis_wrap(self):self.scenario('disable_reenable_wrap')
 def test_rxps_suspends_primary_but_not_old_or_preferences(self):self.scenario('rxps_suspends_primary_only')
 def test_pulse_cadence_uses_getter_milliseconds_without_rescaling(self):self.scenario('cadence_units')
 def test_optional_tiny_default_and_explicit_normal_disable(self):self.scenario('disabled_api')
 def test_real_compact_capability_contract_rejects_future_rxps_enable(self):
  source=(ROOT/'src/helpers/radiolib/CustomSTM32WLxWrapper.h').read_text();assertion=re.search(r'  static_assert\(!SupportsRxPowerSaving,[^;]+;',source).group();capability=body(source,'bool supportsRxPowerSaving(')
  prefix='#include <cassert>\nstruct Base { static constexpr bool SupportsRxPowerSaving=@SUPPORT@; virtual bool supportsRxPowerSaving() const {return false;} };\n'
  compact='struct Compact:Base {'+assertion+capability+'};\n'
  with tempfile.TemporaryDirectory(prefix='meshcore-compact-rxps-contract-')as tmp:
   f=Path(tmp)/'contract.cpp'
   for static_support,override,passed in [('false',False,True),('true',False,False),('false',True,False)]:
    f.write_text(prefix.replace('@SUPPORT@',static_support)+compact+('struct Future:Compact {bool supportsRxPowerSaving()const override{return true;}};\n'if override else'')+'int main(){Compact r;assert(!r.supportsRxPowerSaving());}\n',encoding='ascii')
    result=subprocess.run([os.environ.get('CXX','c++'),'-std=c++17','-fsyntax-only',str(f)],capture_output=True,text=True,timeout=10);self.assertEqual(result.returncode==0,passed,result.stderr)
 def test_noop_radio_cannot_claim_admission(self):self.scenario('unsupported')
if __name__=='__main__':unittest.main()
