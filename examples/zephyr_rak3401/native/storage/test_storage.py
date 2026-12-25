"""Offline nRF52840 storage test using the bundled Adafruit LittleFS v1."""
from pathlib import Path
import os
import subprocess
import tempfile
import unittest

HERE = Path(__file__).resolve().parent
# This tree has the same v1.7 lfs.c and disk format as the nRF52 package.
DEFAULT = HERE.parents[3] / "arch/stm32/Adafruit_LittleFS_stm32/src/littlefs"
LFS = Path(os.environ.get("MESH_TEST_LITTLEFS", DEFAULT))

FLASH = r"""
#include <cassert>
#include <cstring>
#include <cstdint>
#include <sys/mman.h>
#define DEVICE_DT_GET(node) (&controller)
#define CONFIG_FLASH_LOAD_OFFSET 0x26000
#define CONFIG_FLASH_LOAD_SIZE 0xac000
struct device {} controller;
bool device_is_ready(const device*) { return true; }
struct flash_pages_info { unsigned start_offset, size; };
int flash_get_page_info_by_offs(const device*,unsigned a,flash_pages_info *info) {
    *info = {a,4096}; return 0;
}
unsigned writes;
bool fail;
void *region(unsigned addr, size_t len) {
    assert(addr>=0xd4000 && addr+len<=0xf4000 && len<=4096);
    return reinterpret_cast<void*>(uintptr_t(addr));
}
int flash_read(const device*,unsigned a,void *out,size_t n) {
    memcpy(out,region(a,n),n); return 0;
}
int flash_erase(const device*,unsigned a,size_t n) {
    assert(!(a%4096) && n==4096);
    ++writes; if(fail)return -1;
    memset(region(a,n),255,n); return 0;
}
int flash_write(const device*,unsigned a,const void *src,size_t n) {
    assert(!(a%4) && !(n%4));
    ++writes; if(fail)return -1;
    auto *dest=static_cast<unsigned char*>(region(a,n));
    for(size_t i=0;i<n;++i)assert(dest[i]==255);
    memcpy(dest,src,n);return 0;
}
"""

ADAFRUIT = r"""
#include <lfs.h>
struct Adafruit_LittleFS {
    lfs_t fs{};
    bool mounted=false;
    bool begin(lfs_config *cfg) {return mounted=lfs_mount(&fs,cfg)==0;}
    void end(){ if(mounted)lfs_unmount(&fs);mounted=false;}
    lfs_t *_getFS(){return &fs;}
    void _lockFS(){}
    void _unlockFS(){}
};
"""

TEST = r"""
#include "native_storage.cpp"
#include <vector>

static void store(Adafruit_LittleFS &fs,const char *path,unsigned char c,unsigned size) {
    lfs_file_t file{};
    assert(!lfs_file_open(&fs.fs,&file,path,LFS_O_CREAT|LFS_O_TRUNC|LFS_O_WRONLY));
    std::vector<uint8_t> data(size,c);
    assert(lfs_file_write(&fs.fs,&file,data.data(),size)==(int)size);
    assert(!native_storage_sync());
    assert(!lfs_file_close(&fs.fs,&file));
}

static void read_back(Adafruit_LittleFS &fs,const char *path,unsigned char c,unsigned size) {
    lfs_file_t file{};
    assert(!lfs_file_open(&fs.fs,&file,path,LFS_O_RDONLY));
    std::vector<uint8_t> data(size);
    assert(lfs_file_read(&fs.fs,&file,data.data(),size)==(int)size);
    assert(data==std::vector<uint8_t>(size,c));
    assert(!lfs_file_close(&fs.fs,&file));
}

static void unmount() {
    InternalFS.end();
    ExtraFS.end();
    writable=false;
    primary.cached=extra.cached=UINT32_MAX;
    writes=0;
}

int main() {
    void *base=reinterpret_cast<void*>(uintptr_t(extra_start));
    size_t bytes=loader_start-extra_start;
    assert(mmap(base,bytes,PROT_READ|PROT_WRITE,
                MAP_ANONYMOUS|MAP_PRIVATE|MAP_FIXED_NOREPLACE,-1,0)==base);
    memset(base,255,bytes);
    assert(native_storage_init()!=0 && !writes); // no format on blank
    // Prepare each volume through the same real LittleFS disk callbacks.
    assert(!extra.mount(ExtraFS));
    writable=true;
    lfs_t scratch{};
    assert(lfs_format(&scratch,&primary.config)==0);
    assert(lfs_format(&scratch,&extra.config)==0);
    unmount();
    assert(!native_storage_init() && !writes);
    store(InternalFS,"/_main.id",1,64);
    store(InternalFS,"/new_prefs",2,413);
    store(ExtraFS,"/channels2",3,1820);
    store(ExtraFS,"/contacts4_00",4,9750);
    store(ExtraFS,"/contacts4_00",5,6400);
    unmount();
    assert(!native_storage_init() && !writes);
    read_back(InternalFS,"/_main.id",1,64);
    read_back(InternalFS,"/new_prefs",2,413);
    read_back(ExtraFS,"/channels2",3,1820);
    read_back(ExtraFS,"/contacts4_00",5,6400);
    assert(extra.config.erase(&extra.config,800)<0);
    assert(primary.config.erase(&primary.config,224)<0);
    assert(!writes);
    unmount();
    std::vector<uint8_t> good(bytes);
    memcpy(good.data(),base,bytes);
    for(auto start : {extra_start,primary_start}) {
        memset(region(start,page),0,page);
        assert(native_storage_init()!=0 && !writes);
        unmount();
        memcpy(base,good.data(),bytes);
    }
    auto *spare=(char*)region(extra_start+page,page);
    memcpy(spare+40,"littlefs",8);
    memcpy(spare+64,"DFU1",4);
    assert(native_storage_init()!=0 && !writes);
    unmount();
    memcpy(base,good.data(),bytes);
    assert(!native_storage_init());
    store(InternalFS,"/extrafs.badpages",0,16);
    unmount();
    assert(native_storage_init()!=0 && !writes);
    unmount();
    memcpy(base,good.data(),bytes);
    assert(!native_storage_init());
    fail=true;
    uint8_t data[128]={};
    assert(!primary.config.prog(&primary.config,220,0,data,sizeof(data)));
    assert(native_storage_sync()<0);
    assert(!memcmp(base,good.data(),bytes));
}
"""


class StorageTest(unittest.TestCase):
    def test_nrf52_littlefs(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp)
            for name, text in {
                "zephyr/drivers/flash.h": FLASH,
                "zephyr/sys/byteorder.h":
                    "uint32_t sys_get_le32(const void *p){uint32_t v; memcpy(&v,p,4);return v;}",
                "Adafruit_LittleFS.h": ADAFRUIT,
                "test.cpp": TEST,
            }.items():
                (path / name).parent.mkdir(parents=True, exist_ok=True)
                (path / name).write_text(text)
            subprocess.run(["cc", "-c", LFS / "lfs.c", LFS / "lfs_util.c"], cwd=path, check=True)
            subprocess.run(["c++", "-std=c++17", "-I.", "-I", HERE, "-I", LFS, "test.cpp",
                            "lfs.o", "lfs_util.o", "-o", "check"], cwd=path, check=True)
            subprocess.run([path / "check"], cwd=path, check=True, timeout=30)


if __name__ == "__main__":
    unittest.main()
