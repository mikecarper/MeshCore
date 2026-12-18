#!/usr/bin/env python3
"""Exercise Companion traversal against real LittleFS and competing writes."""

from pathlib import Path
import subprocess
import tempfile
import unittest

from test_replay_reset_integration import extract_braced

ROOT = Path(__file__).resolve().parents[1]
LFS = ROOT / "arch/stm32/Adafruit_LittleFS_stm32/src/littlefs"

HARNESS = r'''
#include <lfs.h>
#include <atomic>
#include <cassert>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <future>
#include <mutex>
#include <thread>
#include <vector>
#define MESH_DEBUG_PRINTLN(...) ((void)0)
using namespace std::chrono_literals;
struct FILESYSTEM {
  lfs_t fs{};
  lfs_config cfg{};
  std::mutex mutex, gate_mutex;
  std::condition_variable gate;
  std::atomic<bool> locked{false}, writer_attempted{false}, writer_done{false};
  unsigned locks=0, unlocks=0;
  bool armed=false, entered=false, released=false, fail_reads=false, null_raw=false;
  std::vector<uint8_t> bytes;
  FILESYSTEM(bool extra=false):bytes(4096*32,0xFF) {
    cfg.context=this;cfg.read=read;cfg.prog=prog;cfg.erase=erase;cfg.sync=sync;
    cfg.read_size=16;cfg.prog_size=16;cfg.block_size=4096;cfg.block_count=32;
    if(extra) { cfg.block_size=128; cfg.block_count=800; }
    cfg.lookahead=32;
    _lockFS();assert(lfs_format(&fs,&cfg)==0);assert(lfs_mount(&fs,&cfg)==0);_unlockFS();
  }
  ~FILESYSTEM() {_lockFS();assert(lfs_unmount(&fs)==0);_unlockFS();}
  void _lockFS() {mutex.lock();assert(!locked.exchange(true));++locks;}
  void _unlockFS() {++unlocks;assert(locked.exchange(false));mutex.unlock();}
  lfs_t* _getFS() {assert(locked);return null_raw?nullptr:&fs;}
  static FILESYSTEM& owner(const lfs_config* cfg) {
    auto& owner=*static_cast<FILESYSTEM*>(cfg->context);assert(owner.locked);return owner;
  }
  static int read(const lfs_config* cfg,lfs_block_t block,lfs_off_t off,void* out,lfs_size_t len) {
    auto& self=owner(cfg);
    if(self.fail_reads) return LFS_ERR_IO;
    {
      std::unique_lock<std::mutex> guard(self.gate_mutex);
      if(self.armed) {
        self.armed=false;self.entered=true;self.gate.notify_all();
        assert(self.gate.wait_for(guard,3s,[&]{return self.released;}));
      }
    }
    assert(block<cfg->block_count&&off+len<=cfg->block_size);
    memcpy(out,self.bytes.data()+block*cfg->block_size+off,len);return 0;
  }
  static int prog(const lfs_config* cfg,lfs_block_t block,lfs_off_t off,const void* in,lfs_size_t len) {
    auto& self=owner(cfg);assert(block<cfg->block_count&&off+len<=cfg->block_size);
    auto* dest=self.bytes.data()+block*cfg->block_size+off;
    auto* src=static_cast<const uint8_t*>(in);
    for(unsigned i=0;i<len;++i) {assert((dest[i]&src[i])==src[i]);dest[i]=src[i];}
    return 0;
  }
  static int erase(const lfs_config* cfg,lfs_block_t block) {
    auto& self=owner(cfg);assert(block<cfg->block_count);
    memset(self.bytes.data()+block*cfg->block_size,0xFF,cfg->block_size);return 0;
  }
  static int sync(const lfs_config* cfg) {owner(cfg);return 0;}
  void write(unsigned marker) {
    _lockFS();lfs_file_t file{};
    assert(lfs_file_open(&fs,&file,"/contacts",LFS_O_WRONLY|LFS_O_CREAT|LFS_O_TRUNC)==0);
    std::vector<uint8_t> contents(5000,uint8_t(marker));
    assert(lfs_file_write(&fs,&file,contents.data(),contents.size())==int(contents.size()));
    assert(lfs_file_close(&fs,&file)==0);_unlockFS();
  }
  void verify(unsigned marker) {
    _lockFS();lfs_file_t file{};
    assert(lfs_file_open(&fs,&file,"/contacts",LFS_O_RDONLY)==0);
    std::vector<uint8_t> contents(5000);
    assert(lfs_file_read(&fs,&file,contents.data(),contents.size())==int(contents.size()));
    for(auto byte:contents) assert(byte==uint8_t(marker));
    assert(lfs_file_close(&fs,&file)==0);_unlockFS();
  }
};
#define NRF52_PLATFORM
#define EXTRAFS
struct ResilientInternalExtraFS: FILESYSTEM {
  ResilientInternalExtraFS(): FILESYSTEM(true) {}
  static constexpr unsigned PAGE_SIZE=4096, PAGE_COUNT=25, INVALID_PAGE=~0u;
  unsigned _flash_addr=0xd4000, _flash_total_size=0x19000, _block_size=128, _cached_page=0;
  unsigned erases=0, bad=0, compactions=0;
  bool dfuSwitchPending() const {return false;}
  void compactDfuScratch(lfs_t* f, uint32_t live) {
    assert(locked && f==&fs && !fs.files && !fs.dirs && live&1);
    ++compactions;
  }
  bool flush_ok=true, erase_ok=true, _dirty=false, _io_failed=false;
  struct FlashLock {};
  bool pageMapReady() { return true; }
  unsigned badPages() { return bad; }
  unsigned pendingPages() { return 0; }
  bool ioFailed() { return false; }
  bool recoveryPending() { return false; }
  bool mesh_flash_nrf5x_flush_checked() { return flush_ok; }
  void feedInheritedWatchdog() {}
  bool rawPageEquals(unsigned addr, unsigned value) {
    assert(locked && addr>=0xd5000 && addr<0xed000 && addr%PAGE_SIZE==0);
    for(unsigned i=0;i<PAGE_SIZE;i++) if(bytes[addr-_flash_addr+i]!=value) return false;
    return true;
  }
  bool flash_nrf5x_erase(unsigned addr) {
    assert(locked && _cached_page==INVALID_PAGE && !rawPageEquals(addr,0xff));
    ++erases;
    if(erase_ok) memset(bytes.data()+(addr-_flash_addr),0xff,PAGE_SIZE);
    return true; // Emulate a silent failure if erase_ok is false.
  }
  bool prepareDfuScratch(uint32_t live, bool background);
} ExtraFS;
struct DataStore {
  FILESYSTEM* getSecondaryFS() { return &ExtraFS; }
  bool trialStorageReady() { return true; }
  bool prepareDfuScratch(bool background, bool weekly=false);
} store;
struct { void reboot(){assert(false);} } board;
uint32_t now;
bool idle=true, trial=false;
uint32_t millis() { return now; }
bool usbLoggingRecoverySafe(void*) { return idle; }
namespace mesh { namespace ota { bool ota_nrf52_trial_pending() { return trial; } } }
@METHODS@
int main() {
  // Exercise both ends of the usable area and every alignment. With 14 or
  // more consecutive erased pages, never erase anything else.
  constexpr uint32_t all=(1u<<25)-1;
  for(unsigned n=13;n<=24;++n) {
    for(unsigned start=1;start+n<=25;++start) {
      uint32_t blank=((1u<<n)-1)<<start;
      uint32_t clear=dfuScratchErases(1,all^blank,true);
      if(n>=14) assert(!clear);
      else assert(__builtin_popcount(clear)==1 && !(clear & (blank|1)));
    }
  }
  // A fragmented volume may only fit the loader itself. Never use a
  // shorter run, cross live pages, or clear 14 on an explicit DFU request.
  assert(!dfuScratchErases(1|(1u<<9)|(1u<<18),all,true));
  assert(dfuScratchErases(1|(1u<<11)|(1u<<19),all,true)==(0x3ffu<<1));
  assert(dfuScratchErases(1,all,false)==(0x3ffu<<15));
  assert(!dfuScratchErases(1,all^(0x3ffu<<7),false));

  // Put stale bytes in every wholly unused physical page in real LittleFS.
  auto& extra=ExtraFS;
  extra.write(88);
  extra._lockFS();
  LfsTraversalState map={0,800,0};
  assert(!lfs_traverse(&extra.fs,_countLfsBlock,&map));
  for(unsigned page=1;page<25;++page) {
    if(!(map.pages & (1u<<page))) memset(extra.bytes.data()+page*4096,0x51,4096);
  }
  assert(!lfs_unmount(&extra.fs) && !lfs_mount(&extra.fs,&extra.cfg));
  extra._unlockFS();
  auto original=extra.bytes;
  extra.bad=1;
  assert(!store.prepareDfuScratch(true));
  extra.bad=0;
  extra._dirty=true;
  assert(!store.prepareDfuScratch(true));
  extra._dirty=false;
  extra.flush_ok=false;
  meshPrepareDfuScratch();
  extra.flush_ok=true;
  extra.fail_reads=true;
  assert(!store.prepareDfuScratch(true));
  extra.fail_reads=false;
  extra.null_raw=true;
  assert(!store.prepareDfuScratch(true));
  extra.null_raw=false;
  assert(!extra.erases && !extra.locked && extra.bytes==original);
  extra.erase_ok=false;
  meshPrepareDfuScratch();
  assert(extra.erases==1 && !extra.locked && extra.bytes==original);
  extra.erase_ok=true;
  extra.erases=0;
  uint32_t wanted=dfuScratchErases(map.pages,all,true);
  assert(__builtin_popcount(wanted)==14);
  // Exercise the application's actual scheduling and busy guards. Neither
  // a busy radio nor a pending trial may start an erase or a traversal.
  const auto locks=extra.locks;
  now=59999; serviceDfuScratch(false);
  now=60000; serviceDfuScratch(true);
  idle=false; now+=5000; serviceDfuScratch(false);
  idle=true; trial=true; now+=5000; serviceDfuScratch(false);
  trial=false;
  assert(extra.locks==locks && extra.erases==0);
  for(unsigned i=1;i<=14;i++) {
    now+=4999; serviceDfuScratch(false);
    assert(extra.erases==i-1);
    ++now; serviceDfuScratch(false);
    assert(extra.erases==i && !extra.locked);
  }
  const auto done=extra.locks;
  // Daily checks also work when the 32-bit millisecond counter wraps.
  for(unsigned day=0;day<51;++day) {
    now+=86400000-1; serviceDfuScratch(false);
    assert(extra.locks==done+day);
    ++now; serviceDfuScratch(false);
    assert(extra.locks==done+day+1 && !extra.locked);
  }
  meshPrepareDfuScratch();
  for(unsigned page=1;page<25;++page) {
    if(wanted&(1u<<page)) memset(original.data()+page*4096,0xff,4096);
  }
  assert(extra.erases==14 && extra.bytes==original);
  extra._lockFS();
  assert(!lfs_unmount(&extra.fs) && !lfs_mount(&extra.fs,&extra.cfg));
  extra._unlockFS();
  extra.verify(88);

  // An explicit handoff can finish a partially prepared slot without
  // waiting for the next idle interval.
  for(unsigned page=1;page<25;++page) {
    if(wanted&(1u<<page)) memset(extra.bytes.data()+page*4096,0x51,4096);
  }
  extra.erases=0;
  assert(store.prepareDfuScratch(true) && extra.erases==1);
  meshPrepareDfuScratch();
  assert(extra.erases==10);
  extra.verify(88);
  assert(!extra.compactions); // No movement when an ordinary slot fits.
  extra._lockFS();
  for(unsigned page : {9u,18u}) {
    extra.fs.free.off=page*32;extra.fs.free.size=extra.fs.free.i=0;
    extra.fs.free.ack=800;
    lfs_file_t file{};
    assert(!lfs_file_open(&extra.fs,&file,page==9?"a":"b",LFS_O_WRONLY|LFS_O_CREAT));
    assert(lfs_file_write(&extra.fs,&file,"x",1)==1);
    assert(!lfs_file_close(&extra.fs,&file));
  }
  extra._unlockFS();
  // Day 49 was the last weekly check. Two daily passes have elapsed.
  for(unsigned day=52;day<=55;++day) {now+=86400000;serviceDfuScratch(false);}
  assert(!extra.compactions);
  now+=86400000;idle=false;serviceDfuScratch(false);assert(!extra.compactions);
  idle=true;trial=true;now+=5000;serviceDfuScratch(false);assert(!extra.compactions);
  trial=false;
  lfs_file_t busy{};
  extra._lockFS();assert(!lfs_file_open(&extra.fs,&busy,"a",LFS_O_RDONLY));extra._unlockFS();
  now+=5000;serviceDfuScratch(false);assert(!extra.compactions);
  extra._lockFS();assert(!lfs_file_close(&extra.fs,&busy));extra._unlockFS();
  now+=5000;serviceDfuScratch(false);assert(extra.compactions==1);
  now+=86400000;serviceDfuScratch(false);assert(extra.compactions==1);
  assert(meshPrepareDfuScratch());assert(extra.compactions==2);
  trial=true;assert(meshPrepareDfuScratch());assert(extra.compactions==2);trial=false;

  assert(_getLfsUsedBlockCount(nullptr)==-1&&!validateLfsFilesystem(nullptr));
  FILESYSTEM fs;assert(validateLfsFilesystem(&fs));fs.write(7);
  assert(_getLfsUsedBlockCount(&fs)>0&&fs.locks==fs.unlocks&&!fs.locked);
  fs.verify(7);

  // Failed/uninitialized mounts must fail closed without dereferencing their
  // raw handle/configuration or leaving the filesystem mutex held.
  fs.null_raw=true;
  assert(_getLfsUsedBlockCount(&fs)==-1&&!validateLfsFilesystem(&fs));
  assert(fs.locks==fs.unlocks&&!fs.locked);fs.null_raw=false;
  const auto* mounted_config=fs.fs.cfg;fs.fs.cfg=nullptr;
  assert(_getLfsUsedBlockCount(&fs)==-1&&!validateLfsFilesystem(&fs));
  assert(fs.locks==fs.unlocks&&!fs.locked);fs.fs.cfg=mounted_config;
  const auto mounted_blocks=fs.cfg.block_count;fs.cfg.block_count=0;
  assert(_getLfsUsedBlockCount(&fs)==-1&&!validateLfsFilesystem(&fs));
  assert(fs.locks==fs.unlocks&&!fs.locked);fs.cfg.block_count=mounted_blocks;
  fs.verify(7);assert(validateLfsFilesystem(&fs));

  // Pause a real metadata read inside lfs_traverse. A competing writer must
  // wait for the same filesystem mutex until the entire traversal finishes.
  for(unsigned repeat=0;repeat<10;++repeat) {
    {
      std::lock_guard<std::mutex> guard(fs.gate_mutex);
      fs.armed=true;fs.entered=false;fs.released=false;
    }
    fs.writer_attempted=false;fs.writer_done=false;
    auto traversal=std::async(std::launch::async,[&]{return _getLfsUsedBlockCount(&fs);});
    {
      std::unique_lock<std::mutex> guard(fs.gate_mutex);
      assert(fs.gate.wait_for(guard,3s,[&]{return fs.entered;}));
    }
    auto writer=std::async(std::launch::async,[&] {
      fs.writer_attempted=true;fs.write(repeat+10);fs.writer_done=true;
    });
    const auto deadline=std::chrono::steady_clock::now()+3s;
    while(!fs.writer_attempted) {assert(std::chrono::steady_clock::now()<deadline);std::this_thread::yield();}
    assert(fs.locked&&!fs.writer_done);
    // The lock cannot be acquired from a second thread while the traversal
    // callback is paused, independent of scheduler timing for the writer.
    assert(!fs.mutex.try_lock());
    {
      std::lock_guard<std::mutex> guard(fs.gate_mutex);fs.released=true;fs.gate.notify_all();
    }
    assert(traversal.get()>0);writer.get();fs.verify(repeat+10);
    assert(fs.locks==fs.unlocks&&!fs.locked);
  }

  // I/O failure must release the lock and report a failed validation, never
  // an empty healthy filesystem. A later write and traversal still succeed.
  fs.fail_reads=true;
  assert(_getLfsUsedBlockCount(&fs)==-1&&!validateLfsFilesystem(&fs));
  assert(fs.locks==fs.unlocks&&!fs.locked);
  fs.fail_reads=false;fs.write(99);fs.verify(99);assert(validateLfsFilesystem(&fs));

  // Existing corruption bounds remain inclusive at block_count, and cyclic
  // metadata cannot traverse more blocks than the physical filesystem has.
  LfsTraversalState state={0,3};
  assert(_countLfsBlock(&state,3)==LFS_ERR_CORRUPT&&state.visited==0);
  assert(_countLfsBlock(&state,0)==0&&_countLfsBlock(&state,1)==0);
  assert(_countLfsBlock(&state,2)==0&&state.visited==3);
  assert(_countLfsBlock(&state,0)==LFS_ERR_CORRUPT&&state.visited==3);
  LfsTraversalState empty={0,0};assert(_countLfsBlock(&empty,0)==LFS_ERR_CORRUPT);
}
'''


class CompanionLfsTraversalTest(unittest.TestCase):
    def test_actual_traversal_serializes_metadata_writes_and_unlocks_on_error(self):
        source = (ROOT / "examples/companion_radio/DataStore.cpp").read_text()
        methods = extract_braced(source, "struct LfsTraversalState") + ";\n"
        methods += "\n".join(extract_braced(source, signature) for signature in (
            "int _countLfsBlock(", "lfs_ssize_t _getLfsUsedBlockCount(", "bool DataStore::prepareDfuScratch(",
            'extern "C" bool meshPrepareDfuScratch(',
            "static bool validateLfsFilesystem(FILESYSTEM* fs) {",
        ))
        flash = (ROOT / "examples/companion_radio/ResilientInternalExtraFS.cpp").read_text()
        methods += "\n" + extract_braced(flash, "static uint32_t dfuScratchErases(")
        methods += "\n" + extract_braced(flash, "bool ResilientInternalExtraFS::prepareDfuScratch(")
        main = (ROOT / "examples/companion_radio/main.cpp").read_text()
        methods += "\n" + extract_braced(main, "static void serviceDfuScratch(")
        with tempfile.TemporaryDirectory(prefix="mesh-lfs-traversal-") as temp:
            work = Path(temp)
            path = work / "test.cpp"
            path.write_text(HARNESS.replace("@METHODS@", methods))
            flags = ["-g", "-fsanitize=address,undefined", "-fno-sanitize-recover=all",
                     "-fno-pie", "-no-pie", "-I", str(LFS)]
            objects = []
            for name in ("lfs", "lfs_util"):
                obj = work / (name + ".o")
                compiled = subprocess.run(["cc", *flags, "-c", str(LFS / (name + ".c")),
                                           "-o", str(obj)], capture_output=True, text=True, timeout=60)
                self.assertEqual(compiled.returncode, 0, compiled.stdout + compiled.stderr)
                objects.append(str(obj))
            binary = work / "test"
            compiled = subprocess.run([
                "c++", "-std=c++17", "-Werror", *flags, "-pthread", str(path),
                *objects, "-o", str(binary),
            ], capture_output=True, text=True, timeout=60)
            self.assertEqual(compiled.returncode, 0, compiled.stdout + compiled.stderr)
            result = subprocess.run([str(binary)], capture_output=True, text=True, timeout=20)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)


if __name__ == "__main__":
    unittest.main()
