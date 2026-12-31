// Real RadioLib SX1262 with the SPI bus replaced by a register/FIFO recorder.
#include <modules/SX126x/SX1262.h>
#include <RadioProfiles.h>
#include <helpers/radiolib/RadioAirtime.h>
#include <helpers/ota/OtaDirectWire.h>
#include <cassert>
#include <cstdio>
#include <cstring>
#include <initializer_list>

struct Bus : RadioLibHal {
  uint8_t registers[65536] = {}, fifo[255] = {}, modulation[4] = {};
  unsigned starts = 0, length = 0, preamble = 0;
  uint32_t us = 0;
  bool done = false;
  Bus() : RadioLibHal(0,1,0,1,1,0) {
    memcpy(registers + RADIOLIB_SX126X_REG_VERSION_STRING, RADIOLIB_SX1262_CHIP_TYPE, 6);
  }
  void pinMode(uint32_t, uint32_t) override {}
  void digitalWrite(uint32_t, uint32_t) override {}
  uint32_t digitalRead(uint32_t) override { return 0; }
  void attachInterrupt(uint32_t, void (*)(), uint32_t) override {}
  void detachInterrupt(uint32_t) override {}
  void delay(RadioLibTime_t t) override { us += t * 1000; }
  void delayMicroseconds(RadioLibTime_t t) override { us += t; }
  RadioLibTime_t millis() override { return us / 1000; }
  RadioLibTime_t micros() override { return us; }
  long pulseIn(uint32_t,uint32_t,RadioLibTime_t) override { return 0; }
  void spiBegin() override {}
  void spiBeginTransaction() override {}
  void spiEndTransaction() override {}
  void spiEnd() override {}
  void spiTransfer(uint8_t* out, size_t n, uint8_t* in) override {
    memset(in, 0, n);
    if (n > 1) in[1] = 0x24;
    switch (out[0]) {
      case RADIOLIB_SX126X_CMD_GET_PACKET_TYPE: in[2] = RADIOLIB_SX126X_PACKET_TYPE_LORA; break;
      case RADIOLIB_SX126X_CMD_GET_IRQ_STATUS: in[3] = done ? RADIOLIB_SX126X_IRQ_TX_DONE : 0; break;
      case RADIOLIB_SX126X_CMD_READ_REGISTER:
        memcpy(in + 4, registers + (out[1] << 8) + out[2], n - 4); break;
      case RADIOLIB_SX126X_CMD_WRITE_REGISTER:
        memcpy(registers + (out[1] << 8) + out[2], out + 3, n - 3); break;
      case RADIOLIB_SX126X_CMD_SET_MODULATION_PARAMS:
        memcpy(modulation, out + 1, sizeof modulation); break;
      case RADIOLIB_SX126X_CMD_SET_PACKET_PARAMS:
        preamble = out[1]*256 + out[2]; length = out[4]; break;
      case RADIOLIB_SX126X_CMD_WRITE_BUFFER:
        assert(out[1] == 0 && n == length + 2 && length <= sizeof fifo);
        memcpy(fifo, out + 2, length); break;
      case RADIOLIB_SX126X_CMD_SET_TX:
        assert(n == 4 && !out[1] && !out[2] && !out[3]);
        ++starts; break;
    }
  }
};

static uint32_t now;
uint32_t millis() { return now; }
struct Board { void onBeforeTransmit() {} void onAfterTransmit() {} };
enum { STATE_IDLE, STATE_TX_WAIT };
#define MESH_DEBUG_PRINTLN(...) ((void)0)
struct RadioLibWrapper {
  SX1262* _radio;
  Bus* bus;
  Board board, *_board = &board;
  mesh::RadioProfiles _profiles;
  bool _cw_active=false, _rx_hold_continuous=false, _profile_rxps_suspended=true;
  bool _params_valid=true, _profile_refresh_required=false, _profile_repair_required=false;
  bool _loop_event_pending=false;
  bool _hop_short_preamble=false, _rx_retry_pending=false;
  int _active_profile=0, _irq_probe_failures=0, state=STATE_IDLE, n_sent=0;
  float _cur_freq=0, _cur_bw=125;
  int _cur_sf=12, _cur_cr=5, _physical_preamble=32;
  bool hasPendingRadioInterrupt() const { return bus->done; }
  bool claimRadioInterrupt() const { return bus->done; }
  void stopReceiveDutyCycle() {}
  void idle() { state = STATE_IDLE; }
  void recoverRadio(bool) { assert(false); }
  void restoreHopPreamble();
  void onSendFinished();
  uint32_t getEstAirtimeFor(int);
  bool startSendRaw(const uint8_t*,int);
  bool isSendComplete();
};
@METHODS@

struct TestSX1262 : SX1262 {
  using SX1262::SX1262;
  bool reject = true;
  unsigned fail_preamble = 0;
  int16_t setPreambleLength(size_t n) override {
    int16_t result = SX1262::setPreambleLength(n);
    return n == fail_preamble ? RADIOLIB_ERR_UNKNOWN : result;
  }
  int16_t startTransmit(const uint8_t* data, size_t len, uint8_t addr) override {
    if (reject) return RADIOLIB_ERR_PACKET_TOO_LONG;
    return SX1262::startTransmit(data, len, addr);
  }
};

static void checkSplitSF(const char* command, uint32_t expectedDataUs) {
  Bus bus;
  Module module(&bus,1,2,3,4);
  TestSX1262 radio(&module);
  RadioLibWrapper w{&radio, &bus};
  mesh::HopPlan plan;
  assert(mesh::HopPlan::parse(command,plan));
  auto& hop=w._profiles.hopping;
  now=100;
  hop.strict=true;
  hop.start(plan,mesh::FrequencyHopping::Mode::Leader,now);
  hop.beginSync(now,0);
  assert(radio.begin(hop.targetMHz(),62.5,7,5,0x12,10,32,0)==RADIOLIB_ERR_NONE);
  radio.reject=false;
  uint8_t frame[255]={0x12,0};
  for (bool sync : {true,false,true}) {
    hop.tick(now);
    const auto p=w._profiles.physicalParams(0);
    assert(hop.targetingSync()==sync);
    assert(radio.setFrequency(p.freq)==RADIOLIB_ERR_NONE);
    assert(radio.setBandwidth(p.bw)==RADIOLIB_ERR_NONE);
    w._cur_freq=p.freq; w._cur_bw=p.bw;
    hop.sendingSyncGroup(sync);
    const unsigned length=sync?37:255;
    // Frequency and bandwidth already match, but the last SF is stale.
    assert(!w.startSendRaw(frame,length));
    assert(radio.setSpreadingFactor(p.sf)==RADIOLIB_ERR_NONE);
    w._cur_sf=p.sf;
    assert(bus.modulation[0]==(sync?7:plan.sf));
    if (sync) {
      assert(hop.targetHz()==910525000 && p.bw==62.5f);
      assert(radio.getTimeOnAir(10)==131584 && radio.getTimeOnAir(16)==152064);
    }
    assert(w.startSendRaw(frame,length) && bus.preamble==32);
    assert(bus.length==length && !memcmp(bus.fifo,frame,length));
    assert(radio.getTimeOnAir(length)==(sync?213504:expectedDataUs));
    hop.sendingSyncGroup(false);
    now+=w.getEstAirtimeFor(length);
    bus.done=true; assert(w.isSendComplete()); w.onSendFinished(); bus.done=false;
    if(bus.starts==1) now=515; // First data opening.
    if(bus.starts==2) now=1100; // Idle sync visit in the following slot.
  }
  assert(hop.dataStarts()==1 && bus.starts==3);
}

int main() {
  checkSplitSF("51:18,122525,0,16@910.525,0,905.6,921.2,250/62.5,8/7,5",378112);
  checkSplitSF("51,122525,0,16,0,902.275,927.775,125/62.5,6/7,5",243840);
  checkSplitSF("51,122525,0,16,0,902.275,927.775,125/62.5,5/7,5",143680);
  Bus bus;
  Module module(&bus,1,2,3,4);
  TestSX1262 radio(&module);
  RadioLibWrapper w{&radio, &bus};
  mesh::HopPlan plan;
  assert(mesh::HopPlan::parse("50,860,870,125,12,5", plan));
  auto& h = w._profiles.hopping;
  h.start(plan, mesh::FrequencyHopping::Mode::Leader, uint32_t(0)-400);
  h.beginSync(0,0);
  h.tick(0);
  assert(h.slot()==1);
  w._cur_freq = h.targetMHz();
  assert(radio.begin(w._cur_freq, 125, 12, 5, 0x12, 10, 32, 0) == RADIOLIB_ERR_NONE);
  assert(bus.modulation[0]==12 && bus.modulation[1]==RADIOLIB_SX126X_LORA_BW_125_0);
  assert(bus.modulation[2]==1 && bus.modulation[3]==1); // CR4/5, LDRO enabled
  uint8_t message[253] = {mesh::ota::OTA_DATA}, frame[255];
  for (unsigned i=1; i<sizeof message; ++i) message[i]=uint8_t(i);
  assert(mesh::ota::ota_direct_wire_encode(frame,sizeof frame,message,sizeof message)==255);
  assert(radio.getTimeOnAir(255)==9805824 && w.getEstAirtimeFor(255)==9806);
  assert(radio.getTimeOnAir(254)==radio.getTimeOnAir(255));
  const float initial = w._cur_freq;
  now = 15;
  assert(!w.startSendRaw(frame,sizeof frame));
  assert(bus.starts==0 && h.dataStarts()==0 && h.canStart(now));
  radio.reject=false;
  assert(w.startSendRaw(frame,sizeof frame));
  assert(h.dataStarts()==1 && h.lastTxSlot()==1 && !h.canStart(now));
  assert(bus.starts==1 && bus.length==255 && !memcmp(bus.fifo,frame,255));
  for (now=400; now<=9600; now+=400) {
    h.tick(now);
    assert(!w.isSendComplete() && w.state==STATE_TX_WAIT && bus.starts==1);
  }
  now=9821;
  bus.done=true;
  assert(w.isSendComplete() && w.n_sent==1 && h.slot()==25);
  assert(h.lastTxSlot()==1 && h.dataStarts()==1);
  mesh::FrequencyHopping peer;
  peer.start(plan,mesh::FrequencyHopping::Mode::Auto,0);
  peer.beginSync(0,0);
  peer.capture(initial,now,9806);
  peer.acceptTaggedData(now);
  assert(peer.slot()==25 && peer.targetMHz()==h.targetMHz() && !peer.canStart(now));
  h.tick(10010); peer.tick(10010);
  assert(peer.slot()==26 && peer.canStart(10010) && peer.targetMHz()==h.targetMHz());
  puts("SX1262 SF12 BW125 CR5 LDRO 32-symbol preamble, 255 bytes, 9805824 us, 24 boundaries, next TX slot 26");
  // Check both widths against the actual RadioLib modem and airtime paths.
  assert(mesh::HopPlan::parse("51,122525,0,25,0,904.8,925.2,125/500,7,5",plan));
  now=12000; bus.done=false;
  h.start(plan,mesh::FrequencyHopping::Mode::Leader,now);
  h.beginSync(now,0);
  w._cur_freq=h.targetMHz();
  w._cur_sf=7;
  assert(radio.begin(w._cur_freq,125,7,5,0x12,10,32,0)==RADIOLIB_ERR_NONE);
  h.sendingSyncGroup(true);
  assert(!w.startSendRaw(frame,16)); // Sync center but stale data bandwidth.
  w._cur_bw=w._profiles.physicalParams(0).bw;
  assert(radio.setBandwidth(w._cur_bw)==RADIOLIB_ERR_NONE);
  assert(bus.modulation[1]==RADIOLIB_SX126X_LORA_BW_500_0);
  assert(radio.getTimeOnAir(16)==19008 && radio.getTimeOnAir(10)==16448);
  assert(w.startSendRaw(frame,16) && h.dataStarts()==0);
  h.sendingSyncGroup(false);
  bus.done=true; now+=20;
  assert(w.isSendComplete()); bus.done=false;
  now=12410; h.tick(now);
  w._cur_freq=h.targetMHz();
  assert(radio.setFrequency(w._cur_freq)==RADIOLIB_ERR_NONE);
  assert(!w.startSendRaw(frame,37)); // The 500 kHz setting cannot carry data.
  w._cur_bw=w._profiles.physicalParams(0).bw;
  assert(radio.setBandwidth(w._cur_bw)==RADIOLIB_ERR_NONE);
  assert(bus.modulation[1]==RADIOLIB_SX126X_LORA_BW_125_0);
  assert(radio.getTimeOnAir(37)==106752 && radio.getTimeOnAir(240)==403712);
  // Cross a data boundary in the 902-928 MHz band. The modem finishes
  // on the starting frequency while the logical clock keeps advancing.
  const auto slot=h.slot();
  const auto startFreq=w._cur_freq;
  assert(w.startSendRaw(frame,240) && !h.airtimeBlocks() && h.dataStarts()==1);
  assert(bus.length==240 && !memcmp(bus.fifo,frame,240));
  now=12800; h.tick(now);
  assert(!w.isSendComplete() && w.state==STATE_TX_WAIT && w._cur_freq==startFreq);
  now=12814; bus.done=true;
  assert(w.isSendComplete() && h.lastTxSlot()==slot && h.slot()==slot+1);
  assert(w._cur_freq!=h.targetMHz());
  bus.done=false;
  // Return to the schedule without retransmitting the long packet.
  now=13215; h.tick(now);
  w._cur_freq=h.targetMHz();
  assert(radio.setFrequency(w._cur_freq)==RADIOLIB_ERR_NONE);
  // Three 37-byte tagged packets occupy 321 ms of estimated airtime.
  // Enforce the gap at the driver and reject an oversized follow-up.
  for (unsigned i=0;i<3;++i) {
    const uint32_t start=13215+i*112;
    now=start;
    h.tick(now);
    uint8_t packet[37]={0x12,0};
    h.wrapData(packet,32);
    assert(packet[0]==(i ? h.ContinuationMarker : h.DataMarker));
    if (i) assert(!w.startSendRaw(frame,240));
    assert(w.startSendRaw(packet,37) && h.lastTxSlot()==slot+2);
    assert(bus.length==37 && !memcmp(bus.fifo,packet,37));
    now=start+107; bus.done=true;
    assert(w.isSendComplete());
    bus.done=false;
    h.tick(now);
    assert(!w.startSendRaw(packet,37));
  }
  now+=5; h.tick(now);
  assert(!w.startSendRaw(frame,37) && h.dataStarts()==4);
  // Strict mode cannot change the modem in a burst, even for a jumbo.
  h.strict=true;
  assert(!w.startSendRaw(frame,255) && bus.preamble==32);
  for (unsigned size : {239U,240U,246U,250U,255U}) {
    now=(now/400+1)*400+15; h.tick(now);
    w._cur_freq=h.targetMHz();
    assert(radio.setFrequency(w._cur_freq)==RADIOLIB_ERR_NONE);
    const unsigned expected=h.dataPreamble(size);
    assert(expected==(size==239?32:size==240?28:size==246?23:size==250?18:8));
    if (size==240) {
      radio.reject=true;
      assert(!w.startSendRaw(frame,size) && !w._hop_short_preamble && bus.preamble==32);
      radio.reject=false;
      radio.fail_preamble=expected;
      assert(!w.startSendRaw(frame,size) && !w._hop_short_preamble && bus.preamble==32);
      radio.fail_preamble=0;
    }
    assert(w.startSendRaw(frame,size) && bus.preamble==expected && bus.length==size);
    assert(!h.inBurst() && !h.canStart(now+1) && radio.getTimeOnAir(size)<=400000);
    if (size==255) assert(radio.getTimeOnAir(255)==399616);
    now+=400; bus.done=true;
    assert(w.isSendComplete()); w.onSendFinished(); bus.done=false;
    assert(bus.preamble==32 && !w._hop_short_preamble && !w._profile_repair_required);
  }
  assert(radio.setPreambleLength(9)==RADIOLIB_ERR_NONE && radio.getTimeOnAir(255)==400640);
  assert(radio.setPreambleLength(32)==RADIOLIB_ERR_NONE);
  // No fit at 8 chirps. Fixed sync chat still uses the configured length.
  plan.bw_hz=62500; plan.sync_bw_hz=0;
  h.start(plan,mesh::FrequencyHopping::Mode::Leader,20000); h.beginSync(20000,0);
  now=20015; w._cur_freq=h.targetMHz(); w._cur_bw=62.5;
  assert(radio.setFrequency(w._cur_freq)==RADIOLIB_ERR_NONE);
  assert(radio.setBandwidth(62.5)==RADIOLIB_ERR_NONE);
  h.sendingSyncGroup(true);
  assert(w.startSendRaw(frame,255) && bus.preamble==32);
  h.sendingSyncGroup(false);
  bus.done=true; assert(w.isSendComplete()); w.onSendFinished(); bus.done=false;
  now=26015; h.tick(now); w._cur_freq=h.targetMHz();
  assert(radio.setFrequency(w._cur_freq)==RADIOLIB_ERR_NONE);
  const unsigned before=bus.starts;
  assert(!w.startSendRaw(frame,255) && bus.starts==before && bus.preamble==32);
  assert(radio.setSpreadingFactor(6)==RADIOLIB_ERR_NONE);
  assert(radio.getTimeOnAir(255)==487680);
  assert(radio.setPreambleLength(8)==RADIOLIB_ERR_NONE);
  assert(radio.getTimeOnAir(255)==463104);
  assert(radio.getTimeOnAir(217)<=400000 && radio.getTimeOnAir(218)>400000);
  assert(radio.setPreambleLength(32)==RADIOLIB_ERR_NONE);
  assert(radio.setSpreadingFactor(5)==RADIOLIB_ERR_NONE && radio.getTimeOnAir(255)==287360);
  assert(radio.setSpreadingFactor(7)==RADIOLIB_ERR_NONE);
  // Timeout cleanup must also restore. Block RX and TX if that write fails.
  assert(w.startSendRaw(frame,110) && bus.preamble<32);
  radio.fail_preamble=32;
  w.onSendFinished();
  assert(w._profile_repair_required && w._profile_refresh_required && !w.startSendRaw(frame,37));
}
