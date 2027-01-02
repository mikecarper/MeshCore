#include <cassert>
#include <cstdint>
#include <cmath>
#include <vector>
#include <cstring>
#define MESH_WARM_RX_REFRESH 1
#define MESH_W12_PRAM_EXPERIMENT 1
#define MESH_LR2021_RXPS_AVAILABLE 0
#define RADIOLIB_ERR_NONE 0
#define RADIOLIB_ERR_UNSUPPORTED -20
#define RADIOLIB_ERR_UNKNOWN -1
#define RADIOLIB_ERR_INVALID_SLEEP_PERIOD -10
#define RADIOLIB_ERR_INVALID_RX_PERIOD -11
#define RADIOLIB_ERR_SPI_CMD_FAILED -12
#define RADIOLIB_ERR_SPI_CMD_INVALID -706
#define RADIOLIB_LR11X0_IRQ_RX_DONE 8
#define RADIOLIB_LR11X0_IRQ_PREAMBLE_DETECTED 16
#define RADIOLIB_LR11X0_IRQ_SYNC_WORD_HEADER_VALID 32
#define RADIOLIB_LR2021_IRQ_RX_DONE (1UL<<18)
#define RADIOLIB_LR2021_IRQ_PREAMBLE_DETECTED 32
#define RADIOLIB_LR2021_IRQ_LORA_HEADER_VALID 64
#define RADIOLIB_LR11X0_STANDBY_RC 0
#define RADIOLIB_LR2021_STANDBY_RC 0
#define RADIOLIB_LR11X0_LF_CLK_RC 0
#define RADIOLIB_LR11X0_LF_BUSY_RELEASE_DISABLED 0
#define RADIOLIB_LR2021_LF_CLOCK_INTERNAL_RC 0
#define RADIOLIB_LR11X0_CMD_SET_RX_DUTY_CYCLE 0x214
#define RADIOLIB_LR2021_CMD_SET_RX_DUTY_CYCLE 0x210
#define RADIOLIB_IRQ_RX_DEFAULT_FLAGS 1
#define RADIOLIB_IRQ_RX_DEFAULT_MASK 1
#define RADIOLIB_IRQ_PREAMBLE_DETECTED 4
#define RADIOLIB_RADIO_MODE_RX 1
#define RADIOLIB_MODULE_SPI_WIDTH_STATUS 2
static uint32_t clock_us=100000;
uint32_t micros(){return clock_us;}
uint32_t millis(){return clock_us/1000;}
struct RadioModeConfig_t { struct {uint32_t timeout,irqFlags,irqMask;} receive; };
#include "RxpsPulse.h"
#include "RxpsPulseTiming.h"
namespace mesh {struct MainBoard{};enum class AGCMaintenanceResult{Applied,Deferred,Failed};enum class RadioParamApplyResult{APPLIED,BUSY,FAILED};
namespace w12pram {struct AutoPolicy{enum class Reason{Failed};};}
namespace lr2021 {struct ApplyStatus{enum class Stage{Standby,Receive};};}}
struct Module {enum {MODE_RX};enum BitWidth_t{BITS_0=0,BITS_8=8,BITS_16=16};};
struct Chip;
struct Mod {
 Chip* chip;unsigned writes=0;uint16_t opcode=0;std::vector<uint8_t> bytes;
 struct {Module::BitWidth_t widths[3]={Module::BITS_0,Module::BITS_16,MC_LR_AGC_2021?Module::BITS_16:Module::BITS_8};} spiConfig;
 void setRfSwitchState(int){}
 int16_t SPIwriteStream(uint16_t,const uint8_t*,size_t,bool,bool);
};
struct Chip {
 uint32_t tcxoDelay=1600,_maxPayloadMillis=100,_activityAt=0,irq=0;
 bool _headerSeen=false,_lfClockRestoreNeeded=false,busy=false,race=false,missed_irq=false;
 int status_error=0,clock_error=0,arm_error=0,rx_error=0,mode=4,reentry_mode=4;
 unsigned spi=0,stages=0,resumes=0,standbys=0,standby_fail_at=0;Mod module{this};Mod* mod=&module;
 int16_t getStatus(uint8_t* a,uint8_t* b,uint32_t* c){assert(!busy);assert(mod->spiConfig.widths[RADIOLIB_MODULE_SPI_WIDTH_STATUS]==Module::BITS_0);++spi;*a=4;*b=uint8_t(0x60|(MC_LR_AGC_2021?mode:mode<<1));*c=irq;return status_error;}
 int16_t standby(int=0){++spi;++standbys;busy=false;mode=1;if(race)irq=MC_LR_AGC_2021?1UL<<18:8;return standbys==standby_fail_at?-92:0;}
 unsigned clears=0;
#if MC_LR_AGC_2021
 int16_t clear_error=0;
 int16_t clearRxFifo(){assert(mode==1&&!irq);++spi;++clears;return clear_error;}
#endif
 int16_t configLfClock(int value){assert(value==0);++spi;return clock_error;}
 int16_t restoreLfClock(){int rc=configLfClock(0);if(!rc)_lfClockRestoreNeeded=false;return rc;}
 int16_t stageMode(int,RadioModeConfig_t*){assert(!busy);++spi;++stages;irq=0;return 0;}
 int16_t startReceive(){assert(!busy);++spi;++resumes;mode=reentry_mode;irq=0;return rx_error;}
 unsigned scan_resumes=0;
 int16_t resumeScanReceive(){assert(!busy);++spi;++scan_resumes;return rx_error;}
 int16_t setPreambleLength(size_t){return 0;}
 int16_t getLoRaRxHeaderInfo(uint8_t*,bool* crc){*crc=true;return 0;}
#include "LRxxxxAGCChip.inc"
};
using CustomLR2021=Chip;
int16_t Mod::SPIwriteStream(uint16_t op,const uint8_t* p,size_t n,bool wait,bool verify){
 assert(!chip->busy);assert(wait&&!verify);++chip->spi;++writes;opcode=op;bytes.assign(p,p+n);chip->mode=4;return chip->arm_error;
}
struct Profiles {uint32_t generation[2]={2,3};bool enabled_=true;bool enabled()const{return enabled_;}};
struct RadioLibWrapper {
 Chip* _radio;RxpsPulse _rxps_pulse;uint8_t _rxps_pulse_retries=0;
 float _cur_bw=62.5f;uint8_t _cur_sf=7,state=1;uint16_t preamble=32;
 uint32_t _startrx_fails=0,_rx_retry_delay_ms=0,_nf_sample_from=0;bool _rx_retry_pending=false;
 bool _profile_refresh_required=false,_profile_repair_required=false;uint32_t _profile_retry_at=0;Profiles _profiles;
 static constexpr uint32_t NoiseFloorSettleMillis=20;
 RadioLibWrapper(Chip& r,mesh::MainBoard&):_radio(&r){_rxps_pulse.cadence(16000);}
 virtual ~RadioLibWrapper()=default;
 virtual uint32_t agcPulseTimerHz()const{return 64000;}
 virtual uint32_t defaultAGCPulseSleepUs()const{return 0;}
 virtual bool lastRxHadCRC(){return true;}
 virtual uint32_t rxPowerSavingTransitionUs()const{return 0;}
 virtual bool supportsWarmRxRefresh()const{return false;}
 virtual bool startAGCPulse(){return false;}
 virtual int startReceiveMode(){return 0;}
 virtual void onSendFinished(){}
 virtual void serviceAGCPulse(){}
 virtual mesh::AGCMaintenanceResult periodicAGCMaintenance(bool){
  auto c=_rxps_pulse.takeCompletion();
  if(c==RxpsPulse::Result::Applied)return mesh::AGCMaintenanceResult::Applied;
  if(c==RxpsPulse::Result::Failed)return mesh::AGCMaintenanceResult::Failed;
  if(!_rxps_pulse.pending){_rxps_pulse.request(micros());startAGCPulse();}
  return mesh::AGCMaintenanceResult::Deferred;
 }
 uint32_t getAGCPulseSleep()const{return defaultAGCPulseSleepUs();}
 uint16_t currentPreambleLength()const{return preamble;}
 bool isChipBusy(){return _radio->busy;}
 bool hasPendingRadioInterrupt(){return !_radio->missed_irq&&_radio->agcPulsePacketDone(_radio->irq);}
 void admitAGCPulse(uint32_t t){_rxps_pulse.admitted(t);}
 void validateAGCScanLease(){}
 void finishAGCScanLease(){}
};
#include "ACTUAL_LR_WRAPPER"
struct Radio:LRxxxxPulseWrapper<Chip> {
 using LRxxxxPulseWrapper<Chip>::LRxxxxPulseWrapper;
 using LRxxxxPulseWrapper<Chip>::startAGCPulse;
 using LRxxxxPulseWrapper<Chip>::serviceAGCPulse;
 using LRxxxxPulseWrapper<Chip>::defaultAGCPulseSleepUs;
};
struct Pram:Radio {
 using Radio::Radio;using PulseBase=Radio;
 bool _agc_pram_paused=false,_agc_pram_restore_owned=false;
 bool _agc_pram_cold_restore_owned=false,_agc_pram_cold_tried=false;
 bool _agc_pram_arm_issued=false;
 bool _scan_retune=false,_scan_tuple_applied=false,_scan_tuple_owned=false;
 bool _lab_resume_pending=false;uint32_t _lab_resume_at=0;
 uint32_t _agc_pram_generations[2]={0,0};
 bool _lab_scan_active=true,_lab_uncertain=false,_lab_pram_loaded=true,fail_resume=false,busy_resume=false;
 struct {bool enabled_=true,blocked=false;bool enabled()const{return enabled_;}void block(mesh::w12pram::AutoPolicy::Reason){blocked=true;}}_lab_auto;
 struct {bool hooked=true;}_lab_status;
 unsigned pauses=0,starts=0,cold_resets=0;
 void invalidateScanTuple(){_scan_tuple_owned=false;}
 int16_t recordApply(mesh::lr2021::ApplyStatus::Stage,int16_t result){return result;}
 mesh::RadioParamApplyResult pause_result=mesh::RadioParamApplyResult::APPLIED;
 mesh::RadioParamApplyResult labPauseScanner(bool,uint8_t){++pauses;if(pause_result==mesh::RadioParamApplyResult::APPLIED)_lab_scan_active=false;return pause_result;}
 bool labScannerStart(bool automatic){
  ++starts;
  if(automatic){assert(_agc_pram_restore_owned);assert(!_agc_pram_cold_restore_owned);}
  else {
   assert(_agc_pram_cold_restore_owned);assert(_agc_pram_restore_owned);
   if(busy_resume)return false; // admission never consumes a reset attempt
   assert(!_agc_pram_cold_tried);_agc_pram_cold_tried=true;++cold_resets;
   _lab_pram_loaded=false;
  }
  if(fail_resume){_lab_uncertain=true;return false;}
  _lab_pram_loaded=true;_lab_scan_active=true;_lab_status.hooked=true;_lab_resume_pending=false;return true;
 }
 ACTUAL_PRAM_PERIODIC
 ACTUAL_PRAM_RECEIVE
 ACTUAL_PRAM_PACKET_FINISH
 ACTUAL_PRAM_FINISH
};
static void cycle(Radio& r,Chip& chip){
 auto& p=r._rxps_pulse;uint32_t arm=p.armed_at;
 clock_us=arm+100;r.serviceAGCPulse();unsigned quiet=chip.spi;
 clock_us=arm+p.rx_us;chip.busy=true;r.serviceAGCPulse();
 clock_us+=300;r.serviceAGCPulse();assert(chip.spi==quiet);
 clock_us+=300;chip.busy=false;r.serviceAGCPulse();
}
int main(){
 mesh::MainBoard board;
#if MC_LR_AGC_2021
 {Chip c;Pram r(c,board);
  r._scan_retune=r._scan_tuple_applied=r._scan_tuple_owned=true;
  c.rx_error=-93;
  assert(r.startReceiveMode()==-93&&c.scan_resumes==1&&!c.standbys&&!c.resumes);
  c.rx_error=0;r._scan_retune=false;
  assert(!r.startReceiveMode()&&!r._scan_tuple_owned&&c.standbys==1&&c.resumes==1);
  r._scan_retune=true;
  assert(!r.startReceiveMode()&&c.scan_resumes==1&&c.standbys==2&&c.resumes==2);}
 {Chip c;c.clear_error=-91;Radio r(c,board);r._rxps_pulse.request(micros());assert(r.startAGCPulse());
  assert(c.clears==1&&!c.stages&&!c.module.writes&&r._rxps_pulse.failed_step==RxpsPulse::Step::Stage);}
#endif
 {Chip c;Radio r(c,board);assert(r.defaultAGCPulseSleepUs()==3150);r._rxps_pulse.request(micros());assert(r.startAGCPulse());
  assert(c.clears==MC_LR_AGC_2021);
  auto& bytes=c.module.bytes;assert(bytes.size()==7);assert(c.module.opcode==(MC_LR_AGC_2021?0x210:0x214));
  uint32_t rx=(bytes[0]<<16)|(bytes[1]<<8)|bytes[2];uint32_t period=(bytes[3]<<16)|(bytes[4]<<8)|bytes[5];
  assert(r._rxps_pulse.sleep_ticks==18);assert(period==(MC_LR_AGC_2021?rx+18:18));cycle(r,c);
  assert(r._rxps_pulse.ok==1&&r._rxps_pulse.cycles==1&&r._rxps_pulse.verified==1&&r._rxps_pulse.rtc==1);}
 for(int mode:{0,1,2,3,5,6,7}){Chip c;c.reentry_mode=mode;Radio r(c,board);
  r._rxps_pulse.request(micros());r.startAGCPulse();cycle(r,c);
  assert(r._rxps_pulse.cycles==1&&!r._rxps_pulse.ok&&!r._rxps_pulse.verified
      &&r._rxps_pulse.error==RxpsPulse::ModeError&&r._rxps_pulse.failed_step==RxpsPulse::Step::SetRx);}
 {Chip c;c.irq=MC_LR_AGC_2021?32:16;Radio r(c,board);r._rxps_pulse.request(micros());assert(!r.startAGCPulse());assert(!c.module.writes&&r._rxps_pulse.defer==1);}
 {Chip c;c.race=true;Radio r(c,board);r._rxps_pulse.request(micros());r.startAGCPulse();assert(r._rxps_pulse.phase==RxpsPulse::Phase::Packet);assert(c.irq&&!c.clears&&!c.stages&&!c.module.writes);}
 // A command failure after status captured RX_DONE cannot hide a packet
 // from the reader even when no DIO edge made it to the host.
 {Chip c;Radio r(c,board);auto& p=r._rxps_pulse;p.request(micros());assert(r.startAGCPulse());
  c.clock_error=-91;c.missed_irq=true;c.irq=MC_LR_AGC_2021?1UL<<18:8;
  cycle(r,c);for(int i=0;i<4;++i)r.serviceAGCPulse();
  assert(p.phase==RxpsPulse::Phase::Packet&&c.irq&&!c.resumes&&!r._profile_repair_required);
  assert(p.failed_step==RxpsPulse::Step::RtcStop&&p.error==-91&&!p.rtc);
  c.irq=0;c.clock_error=0;p.recovering(micros());r.serviceAGCPulse();
  assert(p.rtc==1&&p.fail==1&&!p.ok&&!p.pending&&p.takeCompletion()==RxpsPulse::Result::Failed);}
 {Chip c;c.clock_error=-91;Radio r(c,board);r._rxps_pulse.request(micros());r.startAGCPulse();for(int i=0;i<4;++i)r.serviceAGCPulse();assert(r._rxps_pulse.fail==1&&!r._rxps_pulse.ok&&!r._rxps_pulse.pending);}
 {Chip c;c.clock_error=-91;Radio r(c,board);r._rxps_pulse.request(micros());r.startAGCPulse();for(int i=0;i<3;++i)r.serviceAGCPulse();
  c.irq=MC_LR_AGC_2021?1UL<<18:8;unsigned before=c.spi;r.serviceAGCPulse();
  assert(c.spi==before&&c.irq&&r.state==1&&!r._profile_repair_required&&!r._profile_refresh_required&&!r._profile_retry_at);
  assert(r._rxps_pulse.fail==1&&!r._rxps_pulse.ok&&!r._rxps_pulse.pending);}
 {Chip c;Radio r(c,board);r._rxps_pulse.request(micros());r.startAGCPulse();clock_us=r._rxps_pulse.armed_at+r._rxps_pulse.deadline_us;c.busy=true;r.serviceAGCPulse();assert(!r._rxps_pulse.ok);clock_us=r._rxps_pulse.armed_at+10000001;r.serviceAGCPulse();r.serviceAGCPulse();
  assert(r._rxps_pulse.forced_wake==1&&r._rxps_pulse.fail==0&&!r._rxps_pulse.ok&&!r._rxps_pulse.cycles);
  assert(!r._rxps_pulse.pending&&!r._rxps_pulse.error&&r._rxps_pulse.missed==1&&r._rxps_pulse.defer==1);
  assert(r._rxps_pulse.rtc==1&&r._rxps_pulse.verified==1&&r._rxps_pulse.takeCompletion()==RxpsPulse::Result::Deferred);}
 // An unconfirmed timeout is quiet, but a real command failure in the
 // exceptional wake must survive the following successful RX recovery.
 {Chip c;c.standby_fail_at=2;Radio r(c,board);r._rxps_pulse.request(micros());r.startAGCPulse();
  clock_us=r._rxps_pulse.armed_at+r._rxps_pulse.deadline_us;c.busy=true;r.serviceAGCPulse();
  assert(!r._rxps_pulse.failed&&!r._rxps_pulse.error&&r._rxps_pulse.missed==1);
  clock_us=r._rxps_pulse.armed_at+10000001;r.serviceAGCPulse();
  assert(r._rxps_pulse.pending&&r._rxps_pulse.failed&&r._rxps_pulse.error==-92);
  assert(r._rxps_pulse.failed_step==RxpsPulse::Step::Recovery&&r._rxps_pulse.forced_wake==1);
  r.serviceAGCPulse();
  assert(!r._rxps_pulse.pending&&r._rxps_pulse.fail==1&&!r._rxps_pulse.ok&&!r._rxps_pulse.cycles);
  assert(!r._rxps_pulse.defer&&!r._rxps_pulse.rearm_fail&&r._rxps_pulse.error==-92);
  assert(r._rxps_pulse.failed_step==RxpsPulse::Step::Recovery&&r._rxps_pulse.rtc==1&&r._rxps_pulse.verified==1);
  assert(r._rxps_pulse.takeCompletion()==RxpsPulse::Result::Failed);}
 {Chip c;Pram r(c,board);r.periodicAGCMaintenance(false);assert(r.pauses==1&&!r._lab_scan_active&&r._rxps_pulse.pending);cycle(r,c);assert(r.starts==1&&r._lab_scan_active&&r._lab_pram_loaded&&r.cold_resets==1&&r._rxps_pulse.ok==1);}
 {Chip c;Pram r(c,board);r._lab_scan_active=false;r.periodicAGCMaintenance(false);cycle(r,c);assert(!r.pauses&&!r.starts&&r._rxps_pulse.ok==1);}
 {Chip c;Pram r(c,board);r._lab_auto.enabled_=false;r.periodicAGCMaintenance(false);assert(r._lab_resume_pending);cycle(r,c);assert(r.starts==1&&r._lab_scan_active&&!r._lab_resume_pending&&!r._lab_auto.enabled_&&r._rxps_pulse.ok==1);}
 {Chip c;Pram r(c,board);r.periodicAGCMaintenance(false);r._lab_resume_pending=false;cycle(r,c);assert(!r.starts&&!r._lab_scan_active&&!r._agc_pram_paused&&!r._rxps_pulse.ok&&r._rxps_pulse.cancel);}
 {Chip c;Pram r(c,board);r.pause_result=mesh::RadioParamApplyResult::FAILED;assert(r.periodicAGCMaintenance(false)==mesh::AGCMaintenanceResult::Failed);assert(!c.module.writes&&!r._rxps_pulse.ok);}
 {Chip c;Pram r(c,board);r.fail_resume=true;r.periodicAGCMaintenance(false);cycle(r,c);assert(!r._rxps_pulse.ok);for(int i=0;i<4;++i)r.serviceAGCPulse();assert(r._rxps_pulse.fail==1&&!r._rxps_pulse.ok&&r.cold_resets==1&&r.starts==1);}
 // A paused lease that never slept still uses the ordinary warm handoff.
 {Chip c;Pram r(c,board);r._lab_scan_active=false;r._agc_pram_paused=true;r._lab_resume_pending=true;
  r._agc_pram_generations[0]=r._profiles.generation[0];r._agc_pram_generations[1]=r._profiles.generation[1];
  assert(r.finishAGCPulseOwner()==0&&r.starts==1&&!r.cold_resets&&r._lab_scan_active);}
 // A witnessed sleep never earns credit when cold admission is busy. Admission
 // remains retryable, but only an actual reset consumes the per-lease limit.
 {Chip c;Pram r(c,board);r.busy_resume=true;r.periodicAGCMaintenance(false);cycle(r,c);
  assert(!r._rxps_pulse.ok&&!r.cold_resets&&!r._agc_pram_cold_tried&&r._rxps_pulse.failed);
  for(int i=0;i<4;++i)r.serviceAGCPulse();
  assert(!r._rxps_pulse.pending&&r._rxps_pulse.fail==1&&!r.cold_resets&&!r._rxps_pulse.ok);}
 // A packet after a witnessed sleep retains its FIFO and pauses completion.
 // Model the existing reader's explicit drain + checked RX reentry, then run
 // the actual derived hook before base receiveEntry can grant any credit.
 {Chip c;Pram r(c,board);r.periodicAGCMaintenance(false);auto& p=r._rxps_pulse;
  p.sample(p.armed_at+100,false,false);p.sample(p.armed_at+p.rx_us,true,false);
  p.sample(p.armed_at+p.rx_us+600,false,false);assert(p.had_cycle);
  c.irq=MC_LR_AGC_2021?1UL<<18:8;r.serviceAGCPulse();
  assert(p.phase==RxpsPulse::Phase::Packet&&c.irq&&!r.starts&&!r.cold_resets&&!p.ok);
  c.irq=0;
  assert(!r.startReceiveMode()&&r.cold_resets==1&&r._lab_scan_active&&!p.ok&&p.pending);
  p.receiveEntry(0,micros());assert(p.ok==1&&!p.pending);}
 // RxDone on the first wake observation bypasses the successful-cycle
 // witness. The arm-issued lease still requires a cold scanner rebuild;
 // restoration succeeds, but this attempt receives no maintenance credit.
 for(bool cancelled:{false,true}){
  Chip c;Pram r(c,board);r.periodicAGCMaintenance(false);auto& p=r._rxps_pulse;
  p.sample(p.armed_at+100,false,false);p.sample(p.armed_at+p.rx_us,true,false);
  p.sample(p.armed_at+p.rx_us+600,false,true);assert(!p.had_cycle);
  c.irq=MC_LR_AGC_2021?1UL<<18:8;r.serviceAGCPulse();
  assert(p.phase==RxpsPulse::Phase::Packet&&c.irq&&!r.cold_resets&&!p.ok);
  c.irq=0;if(cancelled)p.cancelRequest();
  const int16_t rc=r.startReceiveMode();
  assert(!rc&&r.cold_resets==1&&r._lab_scan_active&&!p.ok&&p.pending);
  p.receiveEntry(rc,micros());assert(!p.ok&&!p.pending&&p.defer);}
 // A second packet racing the reader's reentry is never overwritten/reset.
 {Chip c;Pram r(c,board);r.periodicAGCMaintenance(false);auto& p=r._rxps_pulse;
  p.had_cycle=true;p.packetOwned();c.irq=MC_LR_AGC_2021?1UL<<18:8;
  const unsigned resumes=c.resumes;
  const int16_t rc=r.finishPacketAGCPulseOwner(0);
  assert(rc&&c.irq&&!r.starts&&!r.cold_resets&&c.resumes==resumes&&!p.ok);
  p.receiveEntry(rc,micros());assert(!p.ok&&p.pending&&p.phase==RxpsPulse::Phase::Recovery);}
 for(unsigned blocker=0;blocker<3;++blocker){
  Chip c;Pram r(c,board);r._lab_scan_active=false;r._agc_pram_paused=true;r._lab_resume_pending=true;
  r._agc_pram_generations[0]=r._profiles.generation[0];r._agc_pram_generations[1]=r._profiles.generation[1];
  r._agc_pram_arm_issued=true;
  r._rxps_pulse.pending=true;r._rxps_pulse.had_cycle=true;r._rxps_pulse.phase=RxpsPulse::Phase::Rearm;
  if(blocker==0)r._rxps_pulse.failed=true;
  if(blocker==1)r._rxps_pulse.cancel=true;
  if(blocker==2)r._rxps_pulse.phase=RxpsPulse::Phase::Packet;
  const int16_t rc=r.finishAGCPulseOwner();
  if(blocker==2)assert(rc&&!r.starts&&!r.cold_resets&&!r._rxps_pulse.ok);
  else {
   assert(!rc&&r.starts==1&&r.cold_resets==1&&r._lab_scan_active);
   r._rxps_pulse.receiveEntry(rc,micros());assert(!r._rxps_pulse.ok&&!r._rxps_pulse.pending);
   if(blocker==0)assert(r._rxps_pulse.fail==1);else assert(r._rxps_pulse.defer==1);
  }
 }
 {Chip c;Pram r(c,board);r.periodicAGCMaintenance(false);++r._profiles.generation[1];cycle(r,c);assert(!r.starts&&!r._rxps_pulse.ok&&r._rxps_pulse.cancel);}
 return 0;
}
