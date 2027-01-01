#include "OtaStore.h"
#include "OtaSlotCandidate.h"
#include <algorithm>
#include <cassert>
#include <vector>

class BaseSerialInterface {
public:
  bool connected = true;
  uint32_t generation = 1;
  bool isConnected() const { return connected; }
  uint32_t sessionGeneration() const { return generation; }
};
namespace mesh {
struct MainBoard {};
namespace ota {
using Bytes = std::vector<uint8_t>;
#ifdef MOTA_X1_LFS_SLOTS
static bool lowerJournal;
bool ota_x1_legacy_journal() { return lowerJournal; }
#endif
uint32_t now;
uint32_t millis() { return now; }
static void hash(const uint8_t* data, size_t n, uint8_t* out) {
  SHA256 sha; sha.update(data, n); sha.finalize(out, 32);
}
Bytes image(uint8_t version, const char* board="t1000e", size_t marker=12) {
  Bytes b(377);
  wr_u32le(b.data(), 0x20010000);
  wr_u32le(b.data()+4, mota_nrf52_app_base()+101);
  memcpy(b.data()+marker, MOTA_SLOT_TRIAL_APP, 8);
  b[100] = version;
#ifdef MOTA_X1_LFS_SLOTS
  if (lowerJournal) memcpy(b.data()+marker, MOTA_X1_SLOT_TRIAL_APP, 12);
#endif
  auto* layout = b.data()+b.size()-80;
  memcpy(layout, "mOTALay1", 8);
  layout[8] = 1; layout[9] = 2; layout[10] = 24;
  wr_u32le(layout+12, mota_nrf52_app_base());
  auto* f = layout+24;
  memcpy(f, "EndF", 4);
  wr_u32le(f+4, b.size()-56);
  uint8_t h[32]; hash(b.data(), b.size()-56, h); memcpy(f+8,h,8);
  wr_u32le(f+16,version);
  strcpy(reinterpret_cast<char*>(f+24),board);
  return b;
}
Bytes live = image(1);
static OtaBootSlot desc(const Bytes& payload, unsigned offset) {
  OtaBootSlot slot{GPREGRET2_OTA_STAGE_QSPI, offset, uint32_t(payload.size()), {}};
  hash(payload.data(),payload.size(),slot.sha256);
  return slot;
}
OtaBootSlot catalog[2]{};
unsigned rejected_boot_slots;
bool eligible = true, owned = true, busy = false, arm = false, corrupt = false;
unsigned writers = 0;
class Writer : public OtaSlotUpload {
  Bytes received;
public:
  Writer(unsigned n) : OtaSlotUpload(n) { ++writers; }
  ~Writer() { --writers; }
  bool writeChunk(uint32_t pos,const uint8_t* d,uint32_t n) override {
    if (pos!=received.size()) return false;
    received.insert(received.end(),d,d+n); return true;
  }
  bool seal(OtaBootSlot& out) override {
    if (corrupt) received[20]^=1;
    out=desc(received,0x18000); return true;
  }
};
class MemoryStore : public OtaStore {
public:
  bool begin(uint32_t) override {return false;}
  bool write(uint32_t,const uint8_t*,uint32_t) override {return false;}
  bool read(uint32_t,uint8_t*,uint32_t) const override {return false;}
  uint32_t capacity() const override {return 0;}
  uint32_t staged_size() const override {return 0;}
  void clear() override {}
  bool supportsBootSlotUpload() const override {return true;}
  OtaSlotUpload* beginBootSlotUpload(uint32_t size,const OtaBootSlot[2]) override {return new Writer(size);}
  bool saveBootSlot(const uint8_t* p,uint32_t n,const OtaBootSlot[2], OtaBootSlot& out) override {
    assert(p==live.data() && n==live.size()); out=desc(live,0x10000); return true;
  }
} medium;
struct OtaContext { uint32_t apply_at=0,apply_hard=0; bool bootloader_apply_pending=false,apply_pending=false; } ctx;
bool ota_acquire_context(char*,size_t) {return true;}
OtaContext& ota_ctx() {return ctx;}
bool ota_slot_trial_supported() {return eligible;}
static uint32_t inplace_limit;
uint32_t ota_dual_boot_inplace_limit() {return inplace_limit;}
bool slot_store_busy(OtaContext&,MainBoard&) {return busy;}
OtaStore* boot_slot_store(OtaContext&) {return owned ? &medium : nullptr;}
bool ota_dual_boot_live(uint32_t& size,uint8_t* out) {
  size=live.size(); hash(live.data(),size,out); return true;
}
bool ota_read_boot_slots(OtaBootSlot out[2]) {memcpy(out,catalog,sizeof catalog); return true;}
int running_boot_slot(const OtaBootSlot slots[2],unsigned size,const uint8_t* sha) {
  for (int i=0;i<2;i++) if (slots[i].size==size && !memcmp(slots[i].sha256,sha,32)) return i;
  return -1;
}
bool verify_boot_slot(OtaStore&,const OtaBootSlot slots[2],int i) {
  assert(!writers); // external flash handle must have been released first
  const auto expected=desc(live,slots[i].offset);
  return !memcmp(&slots[i],&expected,sizeof expected);
}
bool ota_dual_boot_exchange(const OtaBootSlot[2]) {std::swap(catalog[0],catalog[1]);return true;}
bool ota_dual_boot_save(char name,const OtaBootSlot& s) {catalog[name-'A']=s;return true;}
bool ota_slot_trial_arm(const OtaBootSlot slots[2]) {
  arm=!memcmp(slots,catalog,sizeof catalog);return arm;
}
#ifdef MESHCORE_DUAL_SETTINGS
bool paired = false;
bool ota_paired_slots() { return paired; }
bool ota_pair_supported() { return !paired; }
bool ota_dual_boot_available() { return eligible && owned; }
bool ota_pair_slots(const OtaBootSlot& candidate) {
  catalog[0] = candidate;
  paired = true;
  return true;
}
#endif
#include "upload.inc"
} }
using namespace mesh::ota;
int main() {
  mesh::MainBoard board;
  BaseSerialInterface route, stranger;
  uint8_t answer[7], err;
  auto command = [&](const Bytes& b, BaseSerialInterface* who=nullptr) {
    return ota_slot_upload_frame(board,who ? who : &route,b.data(),b.size(),answer,err);
  };
  assert(command({0x4b,0x20})==3 && answer[2]==1 && !writers && !catalog[0].size);
  eligible=false; assert(!command({0x4b,0x20}) && err==1); eligible=true;
  owned=false; assert(!command({0x4b,0x20}) && err==4);
  inplace_limit=704512;
  assert(command({0x4b,0x20})==7 && answer[2]==2 && rd_u32le(answer+3)==inplace_limit);
  assert(!writers && !catalog[0].size);
  busy=true; assert(!command({0x4b,0x20}) && err==4); busy=false;
  owned=true;
  busy=true; assert(!command({0x4b,0x20}) && err==4); busy=false;
  Bytes good=image(2);
  uint8_t digest[32];
  auto begin = [&](const Bytes& b) {
    Bytes f(38); f[0]=0x4b; f[1]=0x21; wr_u32le(f.data()+2,b.size());
    hash(b.data(),b.size(),digest); memcpy(f.data()+6,digest,32);
    assert(command(f)==6 && rd_u32le(answer+2)==0 && writers==1);
    assert(!command(f,&stranger) && err==4);
  };
  auto data = [&](const Bytes& b) {
    for (size_t pos=0;pos<b.size();) {
      size_t n=std::min(size_t(7),b.size()-pos); // split marker, layout and EndF fields
      Bytes f{0x4b,0x22,0,0,0,0};
      wr_u32le(f.data()+2,pos);
      f.insert(f.end(),b.begin()+pos,b.begin()+pos+n);
      assert(command(f)==6 && rd_u32le(answer+2)==pos+n);
      assert(!command(f)); // duplicate offset cannot append twice
      pos+=n;
    }
  };
  auto finish = [&]() {
    Bytes f{0x4b,0x23}; f.insert(f.end(),digest,digest+32); return command(f);
  };
#ifdef MESHCORE_DUAL_SETTINGS
  // A stock app has no trial marker, EndF or MeshCore-specific signature.
  // Bind both saved prefixes and the app base before allocating a writer.
  Bytes other(512, 0x5a);
  wr_u32le(other.data(), 0x20010000);
  wr_u32le(other.data()+4, mota_nrf52_app_base()+101);
  hash(other.data(),other.size(),digest);
  Bytes request(50);
  request[0]=0x4b; request[1]=0x21;
  wr_u32le(request.data()+2,other.size());
  memcpy(request.data()+6,digest,32);
  wr_u32le(request.data()+46,mota_nrf52_app_base());
  assert(!command(request) && !writers); // No saved B.
  const auto retained=desc(live,0x10000);
  catalog[1]=retained;
  memcpy(request.data()+42,retained.sha256,4);
  for (int field : {2,38,42,46}) {
    auto wrong=request; wrong[field]^=1;
    assert(!command(wrong) && !writers && !paired);
  }
  assert(command(request)==6 && writers==1);
  assert(!command({0x4b,0x22,0,0,0,0,0,0,0,0,0,0,0,0}));
  assert(command({0x4b,0x24})==6 && !writers);
  for (int attempt=0;attempt<3;++attempt) {
    assert(command(request)==6 && writers==1);
    for (size_t pos=0;pos<other.size();pos+=128) {
      Bytes f{0x4b,0x22,0,0,0,0};
      wr_u32le(f.data()+2,pos);
      f.insert(f.end(),other.begin()+pos,other.begin()+pos+128);
      assert(command(f)==6 && rd_u32le(answer+2)==pos+128);
    }
    if (attempt==0) {
      corrupt=true; assert(!finish()); corrupt=false;
    } else if (attempt==1) {
      catalog[1].offset++; assert(!finish()); catalog[1]=retained;
    } else {
      assert(finish()==6 && paired && catalog[0].size==other.size());
      assert(!memcmp(catalog[0].sha256,digest,32));
      auto trial=request; trial.resize(38);
      assert(!command(request) && !command(trial));
    }
    assert(!writers && !arm && !ctx.apply_pending && !memcmp(&retained,&catalog[1],sizeof retained));
    if (attempt<2) assert(!paired && !catalog[0].size);
  }
  paired=false; catalog[0]={}; catalog[1]={};
#endif
  begin(good); assert(!finish() && !arm);
  assert(!command({0x4b,0x24},&stranger) && writers);
  assert(command({0x4b,0x24})==6 && !writers && !arm);
  begin(good); ++route.generation;
  assert(!ota_slot_upload_busy() && !writers && !catalog[1].size);
  begin(good); route.connected=false;
  assert(!ota_slot_upload_busy() && !writers); route.connected=true;
  begin(good); now+=90000;
  assert(!ota_slot_upload_busy() && !writers);
  for (auto invalid : {image(2,"x1"), image(2,"t1000e",13), image(2,"")}) {
    begin(invalid); data(invalid); assert(!finish() && !writers && !catalog[1].size);
  }
  for (size_t off : {size_t(100), good.size()-80, good.size()-56, good.size()-36}) {
    Bytes bad=good; bad[off]^=1;
    begin(bad); data(bad); assert(!finish() && !arm && !catalog[1].size);
  }
  begin(good); data(good); corrupt=true; assert(!finish() && !writers && !arm); corrupt=false;
  begin(good); data(good); catalog[0].offset++; assert(!finish() && !arm); catalog[0].offset--;
#ifdef MOTA_X1_LFS_SLOTS
  lowerJournal=true;
  // An older application would keep looking for its trial on the upper page.
  begin(good); data(good); assert(!finish() && !writers && !arm && !catalog[1].size);
  good=image(2);
#endif
  begin(good); data(good); assert(finish()==6 && !writers && arm && ctx.apply_pending);
  assert(rd_u32le(answer+2)==good.size() && !memcmp(catalog[1].sha256,digest,32));
  const auto original=desc(live,catalog[0].offset);
  assert(!memcmp(&catalog[0],&original,sizeof original));
}
