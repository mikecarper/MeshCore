// Use the tagged loader's original flash model and its complete apply gate.
// Retain the same NOR contents between steps to catch stale EndF/mOTA markers.
#define main ota_fixture_main
#include "apply_sim.c"
#undef main
#include <assert.h>

int main(int argc, char **argv) {
  assert(argc==14);
  uint8_t *bytes;
  long running=load(argv[1],&bytes);
  assert(running>0 && running<=0x98000);
  memset(FLASH,0xff,sizeof(FLASH));
  memcpy(FLASH+MOTA_NRF52_APP_BASE,bytes,running);
  free(bytes);
  for (int i=2;i<argc;i+=2) {
    long size=load(argv[i],&bytes);
    assert(size>=210 && size<FLASH_LEN);
    uint32_t stage=(FLASH_LEN-size)&~(MOTA_NRF52_FLASH_PAGE-1);
    assert(stage>=MOTA_NRF52_APP_BASE+running+8192);
    if (i==2) assert(stage>=MOTA_NRF52_APP_BASE+0x98000);
    memset(FLASH+stage,0xff,FLASH_LEN-stage);
    memcpy(FLASH+stage,bytes,size);
    free(bytes);
    memcpy(FLASH+stage+201,"APRV",4);
    g_gpregret=GPREGRET_OTA_APPLY;
    g_committed=0;
    assert(ota_delta_check_and_apply());
    running=load(argv[i+1],&bytes);
    assert(g_committed && g_size==running && running<=stage-MOTA_NRF52_APP_BASE);
    assert(!memcmp(FLASH+MOTA_NRF52_APP_BASE,bytes,running));
    free(bytes);
  }
  puts("OTAFIX 2.4 applied six exact application images");
  return 0;
}
