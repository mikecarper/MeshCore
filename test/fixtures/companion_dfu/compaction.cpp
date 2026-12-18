// Exercise the actual Companion compactor on the same LittleFS v1 as nRF52.
#include "DfuExtraFs.h"
#include <array>
#include <cassert>
#include <cstdio>
#include <string>
#include <vector>

using Image = std::array<uint8_t, 25*4096>;
static Image image;
static std::vector<Image> cuts;
static unsigned operation, fail;
static bool capture;
static void snapshot() { if (capture) cuts.push_back(image); }

struct Flash {
  static uint8_t* read(unsigned p) { assert(p<25); return &image[4096*p]; }
  static bool erase(unsigned p) {
    assert(p>0);
    if (++operation == fail) return false;
    memset(read(p),0xff,1024); snapshot();
    memset(read(p),0xff,4096); snapshot();
    return true;
  }
  static bool write(unsigned p, const uint8_t* data) {
    if (++operation == fail) return false;
    memset(read(p),0xff,256); snapshot();
    memset(read(p),0xff,4096); snapshot();
    memcpy(read(p),data,128); snapshot();
    memcpy(read(p),data,2000); snapshot();
    memcpy(read(p),data,4096); snapshot();
    return true;
  }
  static bool word(unsigned p, unsigned off, uint32_t value) {
    assert(p && off==64);
    if (++operation == fail) return false;
    uint32_t old;
    memcpy(&old, read(p)+off,4);
    assert((old&value)==value);
    memcpy(read(p)+off, &value,2); snapshot();
    memcpy(read(p)+off, &value,4); snapshot();
    return true;
  }
};
using Compactor = mesh::storage::DfuExtraFs<Flash>;
static uint8_t first[4096];

struct Volume {
  lfs_config cfg{};
  lfs_t fs{};
  explicit Volume(bool format=false) {
    cfg.block_count=800;
    cfg.read_size=cfg.prog_size=cfg.block_size=cfg.lookahead=128;
    cfg.read=[](const lfs_config*,lfs_block_t b,lfs_off_t off,void* d,lfs_size_t n) {
      assert(b<800 && off+n<=128);memcpy(d,image.data()+128*b+off,n);return 0;
    };
    cfg.prog=[](const lfs_config*,lfs_block_t b,lfs_off_t off,const void* d,lfs_size_t n) {
      assert(b<800 && off+n<=128);memcpy(image.data()+128*b+off,d,n);return 0;
    };
    cfg.erase=[](const lfs_config*,lfs_block_t b) {
      assert(b<800);memset(image.data()+128*b,0xff,128);return 0;
    };
    cfg.sync=[](const lfs_config*) {return 0;};
    if(format) {image.fill(0xff);assert(!lfs_format(&fs,&cfg));}
    assert(!lfs_mount(&fs,&cfg));
  }
  ~Volume() {assert(!lfs_unmount(&fs));}
  uint32_t live() {
    uint32_t mask=0;
    assert(!lfs_traverse(&fs,[](void* m,lfs_block_t b) {
      assert(b<800);*static_cast<uint32_t*>(m)|=1u<<(b/32);return 0;
    },&mask));
    return mask;
  }
  void file(const char* name, unsigned count, unsigned seed, bool save) {
    std::vector<uint8_t> data(count);
    for(unsigned i=0;i<count;i++) data[i]=uint8_t(i*41+seed);
    lfs_file_t f{};
    if(save) {
      fs.free.off=seed*32;fs.free.size=fs.free.i=0;fs.free.ack=800;
      assert(!lfs_file_open(&fs,&f,name,LFS_O_CREAT|LFS_O_WRONLY|LFS_O_TRUNC));
      assert(lfs_file_write(&fs,&f,data.data(),count)==int(count));
    } else {
      assert(!lfs_file_open(&fs,&f,name,LFS_O_RDONLY));
      std::vector<uint8_t> check(count);
      assert(f.size==count);
      assert(lfs_file_read(&fs,&f,check.data(),count)==int(count));
      assert(data==check);
    }
    assert(!lfs_file_close(&fs,&f));
  }
  void files(bool save) {
    file("contacts4_00",5042,1,save);
    file("channels2",2731,5,save);
    file("contacts4_01",5011,9,save);
    file("adv_blobs",1995,14,save);
    file("channels2.bak",994,18,save);
    file("contacts4_02",3400,22,save);
    file("empty",0,0,save);
    file("other.tmp",662,0,save);
  }
};
static int slot(uint32_t live) {
  for(unsigned p=1;p<=15;++p)
    if (!(live & (0x3ffu<<p))) return p;
  return 0;
}

int main() {
  {
    Volume v(true);v.files(true);
    assert(!slot(v.live()));
  }
  Image before=image;
  uint32_t staged=0;
  capture=true;
  {
    Volume v;
    Compactor c(first);
    assert(c.compact(v.fs,v.live()));
    capture=false;
    v.files(false);
    staged=slot(v.live());
    assert(staged);
    for(unsigned p=staged;p<staged+10;++p)
      for(unsigned j=0;j<4096;++j) assert(Flash::read(p)[j]==0xff);
    // A second check does no work. Normal writes still see the new tree.
    unsigned n=operation;
    Compactor noOp(first);
    assert(noOp.compact(v.fs,v.live()) && operation==n);
    v.file("after",1300,3,true);
    v.file("after",1300,3,false);
    v.files(false);
  }
  const unsigned total=operation;
  // Simulate a complete bootloader transfer into the ten-page window.
  image=cuts.back();
  memset(Flash::read(staged),0x76,40960);
  assert(Compactor::recover(first));
  { Volume v;v.files(false); }
  std::vector<Image> interruptions;
  cuts.swap(interruptions);
  unsigned checked=0;
  bool damaged=false;
  // A damaged committed snapshot must not be used to replace page zero.
  for(auto& stage:interruptions) {
    image=stage;
    for(unsigned p=1;p<25;++p) {
      if(!memcmp(Flash::read(p)+64,"DFU1",4)) {
        Flash::read(p)[900]^=1;
        Image bad=image;
        assert(!Compactor::recover(first) && image==bad);
        damaged=true;
        break;
      }
    }
    if(damaged) break;
  }
  assert(damaged);
  for(auto& stage:interruptions) {
    image=stage;
    capture=true;
    assert(Compactor::recover(first));
    capture=false;
    { Volume v;v.files(false); }
    ++checked;
    // Recovery itself may lose power, including during root replacement.
    for(auto& interrupted:cuts) {
      image=interrupted;
      assert(Compactor::recover(first));
      Volume v;v.files(false);
      ++checked;
    }
    cuts.clear();
  }
  for(unsigned i=1;i<=total;++i) {
    image=before;operation=0;fail=i;
    { Volume v; Compactor c(first); c.compact(v.fs,v.live()); }
    fail=0;assert(Compactor::recover(first));
    Volume v;v.files(false);
  }
  image=before; operation=0;
  {
    Volume v;Compactor c(first);
    assert(c.compact(v.fs,v.live() ^ 4));assert(!operation);
    assert(!lfs_mkdir(&v.fs,"subdir"));
    Compactor unsupported(first);
    assert(unsupported.compact(v.fs,v.live()));assert(!operation);v.files(false);
  }
  {
    Volume v(true);v.file("full",61000,0,true);
    Compactor c(first);assert(c.compact(v.fs,v.live()));assert(!operation);
    v.file("full",61000,0,false);
  }
  // Vary both allocation order and lengths. Include enough entries for the
  // directory to span several metadata pairs. A skipped pass is always safe.
  unsigned successes=0;
  for(unsigned seed=1;seed<=32;++seed) {
    auto entries = [seed](Volume& v, bool save) {
      for(unsigned j=0;j<16;++j) {
        std::string name="contacts4_"+std::to_string(j);
        v.file(name.c_str(), (j*763+seed*99)%2200+1,(j*7+seed)%24+1,save);
      }
    };
    {
      Volume v(true);entries(v,true);
      assert(!slot(v.live()));
      Compactor c(first);
      assert(c.compact(v.fs,v.live()));
      if(slot(v.live())) ++successes;
      entries(v,false);
    }
    assert(Compactor::recover(first));
    Volume v;entries(v,false);
  }
  printf("Compacted %u of 32 layouts.\n",successes);
  assert(successes==32);
  printf("Verified %u interrupted remounts and %u flash failures.\n", checked, total);
}
