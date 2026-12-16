// Regulated battery-input bench only. Never ship this in a node.
// This sketch does not mount the user filesystem or apply a saved voltage policy.
#include <Arduino.h>
#include <target.h>
#include <esp_system.h>
#include <esp_sleep.h>

#if !MESH_VOLTAGE_LAB || !defined(MESH_HIL_TX_FREQ_MHZ)
#error This lab requires the dedicated TX-locked Heltec voltage recipe
#endif
static_assert(MESH_HIL_TX_FREQ_MHZ == 909.5 && LORA_FREQ == 909.5, "wrong test frequency");

namespace {
const char* model() {
#if defined(HELTEC_LORA_V4)
  return board.loRaFEMControl.getFEMType() == GC1109_PA ? "V4.2" : "V4.3";
#else
  return "V3";
#endif
}

// Private paired link. A responder never originates a request or forwards traffic.
constexpr uint32_t Magic = 0x324256ff;
struct Frame {
  uint32_t magic, from, to, run, seq, boot, uptime, received, previousSeq, txErrors;
  int16_t rssi, snr4;
  uint16_t idleMv, previousTxMv;
  int8_t power;
  uint8_t sleep, reply, reason;
  char boardName[8];
};
static_assert(sizeof(Frame) == 60, "wire format");
uint32_t id, boot, received, previousSeq, txErrors, activeRun, lastReply;
uint16_t previousTxMv;
bool ready, pending;
uint32_t sentAt, lastRequest;
Frame request;
char line[95];
size_t used;

bool transmit(Frame& frame, int8_t drive) {
  if (!radio_driver.setTxPower(drive) || !radio_driver.startSendRaw(
      reinterpret_cast<uint8_t*>(&frame), sizeof(frame))) return false;
  const uint32_t start = millis();
  uint16_t low = UINT16_MAX;
  while (!radio_driver.isSendComplete()) {
    if (millis() - start >= 1500) {
      radio_driver.onSendFinished();
      return false;
    }
    const uint16_t mv = board.getBattMilliVolts();
    if (mv && mv < low) low = mv;
    delay(2);
  }
  radio_driver.onSendFinished();
  previousTxMv = low == UINT16_MAX ? 0 : low;
  previousSeq = frame.seq;
  return true;
}

void command() {
  if (!strcmp(line, "INFO")) {
    Serial.printf("VB2 %s %08lx %08lx %u %u %u 909.500\n", model(), (unsigned long)id,
                  (unsigned long)boot, ready, board.getBattMilliVolts(), esp_reset_reason());
    return;
  }
  unsigned peer, run, seq, nap;
  int power;
  char extra;
  if (!ready || pending || (lastRequest && millis()-lastRequest < 1700) ||
      sscanf(line,"PROBE %x %x %u %d %u %c",&peer,&run,&seq,&power,&nap,&extra)!=5 ||
      !peer || peer==id || !run || !seq || power < -9 || power > 22 || nap > 1) {
    Serial.println("VB2 REJECT");
    return;
  }
  request = {};
  request.magic=Magic; request.from=id; request.to=peer;
  request.run=run; request.seq=seq; request.power=power; request.sleep=nap;
  lastRequest=millis();
  pending=transmit(request,-9);
  sentAt=millis();
  if (!pending) Serial.println("VB2 TX_FAIL");
}

void receive(Frame& f) {
  if (f.magic!=Magic || f.to!=id || !f.from || !f.run || !f.seq ||
      f.power < -9 || f.power > 22 || f.sleep > 1) return;
  const int rssi=roundf(radio_driver.getLastRSSI());
  const int snr4=roundf(4*radio_driver.getLastSNR());
  if (f.reply) {
    if (!pending || f.from!=request.to || f.run!=request.run || f.seq!=request.seq ||
        f.power!=request.power || f.sleep!=request.sleep) return;
    pending=false;
    Serial.printf("VB2 RX %08x %u %.7s %08x %u %u %u %u %u %u %u %d %d %d %d %d %u\n",
        f.run,f.seq,f.boardName,f.boot,f.reason,f.uptime,f.received,f.idleMv,
        f.previousSeq,f.previousTxMv,f.txErrors,f.rssi,f.snr4,rssi,snr4,f.power,millis()-sentAt);
    return;
  }
  if (pending || (lastReply && millis()-lastReply < 1600)) return;
  lastReply=millis();
  if (activeRun!=f.run) {
    activeRun=f.run;
    received=previousSeq=previousTxMv=txErrors=0;
  }
  f.to=f.from; f.from=id; f.reply=1;
  f.boot=boot; f.reason=esp_reset_reason(); f.uptime=millis();
  f.received=++received; f.txErrors=txErrors;
  f.rssi=rssi; f.snr4=snr4; f.idleMv=board.getBattMilliVolts();
  f.previousSeq=previousSeq; f.previousTxMv=previousTxMv;
  snprintf(f.boardName,sizeof(f.boardName),"%s",model());
  delay(70);  // Allow the reference to finish TX and re-arm RX.
  if (!transmit(f,f.power)) { ++txErrors; return; }
  if (f.sleep) board.enterDeepSleep(3);
}
} // namespace

void setup() {
  Serial.begin(115200);
  board.begin();
  id=uint32_t(ESP.getEfuseMac() >> 16);
  boot=esp_random();
  ready=radio_init();
  if (ready) {
    radio_driver.begin();
    ready=radio_driver.setParams(909.5f,62.5f,7,5) && radio_driver.setTxPower(-9);
  }
}

void loop() {
  while (Serial.available()) {
    const char c=char(Serial.read());
    if (c=='\r' || c=='\n') {
      if (used && used<sizeof(line)) { line[used]=0; command(); }
      used=0;
    } else if (used<sizeof(line)) line[used++]=c;
  }
  if (ready) {
    uint8_t packet[256];
    if (radio_driver.recvRaw(packet,sizeof(packet))==sizeof(Frame)) {
      Frame f;
      memcpy(&f,packet,sizeof(f));
      receive(f);
    }
  }
  if (pending && millis()-sentAt>1350) { pending=false; Serial.println("VB2 TIMEOUT"); }
  delay(1);
}
