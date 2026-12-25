// RAK3401 repeater migration only. The admin-approved first image contains
// the manifest, block hashes and full payload SHA-256 of the ONLY next patch.
// The sender cannot supply a manifest, flash address, version or install verb.
#include "radio.h"
#include <nrf52840_bitfields.h>
#include "sha256.h"

enum { BASE=0x26000, PAGE=4096, BLOCK=1024, WIDTH=160, PREFIX=3*PAGE };
#define APP ((const uint8_t *)BASE)
#define PLAN (APP+2*PAGE)
#define HEADER (PLAN+48)
static uint8_t page[PAGE] __attribute__((aligned(4)));
static uint8_t packet[256];
static uint32_t field(const uint8_t *p) {
  uint32_t v; memcpy(&v,p,4); return v;
}
static void digest(const uint8_t *p, size_t n, uint8_t *out) {
  sha256_ctx_t ctx;
  sha256_init(&ctx); sha256_update(&ctx,p,n); sha256_final(&ctx,out);
}
static void stop(void) __attribute__((noreturn));
static void stop(void) {
  NRF_P0->OUTCLR=1u<<CSD;
  NRF_P1->OUTSET=1u<<4;
  NRF_P1->DIRSET=1u<<4;
  for (;;) __WFE();
}
// Software reset can preserve a running nRF watchdog. Keep each inherited
// reload channel alive during radio waits, page writes and the handoff.
static void feed(void) {
  if (NRF_WDT->RUNSTATUS)
    for (unsigned mask=NRF_WDT->RREN&255;mask;mask&=mask-1)
      NRF_WDT->RR[__builtin_ctz(mask)]=WDT_RR_RR_Reload;
}
static void program(uint32_t address, const uint8_t *src, uint32_t ceiling) {
  feed();
  if (address%PAGE || address<BASE+field(PLAN+8)+56 || address>=ceiling) stop();
  if (memcmp((const void *)address,src,PAGE)==0) return;
  NRF_NVMC->CONFIG=2;
  while (!NRF_NVMC->READY) {}
  NRF_NVMC->ERASEPAGE=address;
  while (!NRF_NVMC->READY) {}
  NRF_NVMC->CONFIG=1;
  while (!NRF_NVMC->READY) {}
  for (unsigned i=0;i<PAGE;i+=4) {
    uint32_t v=field(src+i);
    if (v!=0xffffffffu) {
      *(volatile uint32_t *)(address+i)=v;
      while (!NRF_NVMC->READY) {}
    }
  }
  NRF_NVMC->CONFIG=0;
  while (!NRF_NVMC->READY) {}
  for (unsigned i=0;i<PAGE;i+=4)
    if (*(volatile uint32_t *)(address+i)!=field(src+i)) stop();
}
// Wait silently until a matching single-package advertisement. Lost requests
// retry for a bounded window. A disconnected host can resume with another ADV.
static unsigned retries;
static void fetch(uint16_t index, uint8_t *block, unsigned n) {
  const uint8_t *mid=HEADER+28;
  const uint8_t *leaf=HEADER+205+4*index;
  uint8_t sum[32], request[]={0x32,0,6,mid[0],mid[1],mid[2],mid[3],index,index>>8,0,0};
  unsigned all=(1u<<((n+WIDTH-1)/WIDTH))-1, mask=all;
  for (;;) {
    if (!retries) {
      digest(mid,4,sum);
      do { feed(); } while (receive(packet,1000000)!=12 || packet[0]!=0x32 || packet[1] ||
                   packet[2]!=1 || packet[7]!=1 || memcmp(sum,packet+8,4));
      retries=3;
    }
    feed();
    --retries;
    request[9]=mask;
    delay_us(12000);
    send_frame(request,sizeof(request));
    uint32_t start_us=us();
    while (us()-start_us<4500000) {
      unsigned len=receive(packet,900000);
      if (!len) break;
      if (len<=11 || packet[0]!=0x32 || packet[1] || packet[2]!=7 ||
          memcmp(packet+3,request+3,6)) continue;
      unsigned off=packet[9]+256u*packet[10];
      if (off>=n || off%WIDTH || len-11!=(n-off<WIDTH?n-off:WIDTH)) continue;
      unsigned bit=1u<<(off/WIDTH);
      if (!(mask&bit)) continue;
      memcpy(block+off,packet+11,len-11);
      mask&=~bit;
      if (!mask) {
        digest(block,n,sum);
        if (!memcmp(sum,leaf,4)) { retries=3; return; }
        mask=all;
        break;
      }
    }
  }
}

static uint8_t block[BLOCK];
void start(void) {
  __disable_irq();
  SCB->VTOR=BASE;
  feed();
  if (NRF_FICR->INFO.PART!=0x52840 || NRF_FICR->CODEPAGESIZE!=PAGE ||
      NRF_FICR->CODESIZE!=256 || (NRF_UICR->NFCPINS&1) ||
      memcmp(PLAN,"RAKOTAv1",8)) stop();
  uint32_t body=field(PLAN+8), ceiling=field(PLAN+12);
  if (ceiling!=0xd4000) stop();
  if (body<PREFIX-56 || body>ceiling-BASE-56 || memcmp(APP+body,"EndF",4) ||
      field(APP+body+4)!=body || field(APP+body+20)!=0x2fa509c1) stop();
  uint8_t sum[32];
  digest(APP,body,sum);
  if (memcmp(sum,APP+body+8,8)) stop();
  uint32_t total=field(HEADER+4), payload=field(HEADER+23);
  if (!payload || payload>ceiling-BASE || total>ceiling-BASE ||
      memcmp(HEADER,"mOTA",4) || HEADER[8]!=2 || HEADER[9] || HEADER[64]!=2 ||
      HEADER[27]!=10 || field(HEADER+11)!=0x2fa509c1 || field(HEADER+201)!=0xffffffff ||
      field(HEADER+15)<=field(APP+body+16) || memcmp(HEADER+65,"RAK_3401",9)) stop();
  uint32_t blocks=(payload+BLOCK-1)/BLOCK, meta=205+4*blocks;
  uint32_t address=(ceiling-total)&~(PAGE-1);
  if (meta>PAGE-48-56 || total!=meta+payload+5 || address<BASE+body+56+2*PAGE ||
      field(HEADER+19)>address-BASE) stop();

  retries=0;
  radio_init();
  memset(page,255,PAGE);
  memcpy(page,HEADER,meta);
  memcpy(page+97,sum,8); // EndF base hash, excluded from the embedded plan
  uint32_t pos=meta;
  for (uint32_t i=0;i<=blocks;i++) {
    unsigned len;
    if (i==blocks) { memcpy(block,"vk496",5); len=5; }
    else {
      len=payload-i*BLOCK;
      if (len>BLOCK) len=BLOCK;
      // Completed pages survive a reset. Never trust a partially written block.
      const uint8_t *stored=(const uint8_t *)(address+pos);
      digest(stored,len,sum);
      if (!memcmp(sum,HEADER+205+4*i,4)) memcpy(block,stored,len);
      else fetch(i,block,len);
    }
    for (unsigned j=0;j<len;j++) {
      page[pos%PAGE]=block[j];
      if (++pos%PAGE==0) {
        program(address+pos-PAGE,page,ceiling);
        memset(page,255,PAGE);
      }
    }
  }
  if (pos%PAGE) program(address+pos-pos%PAGE,page,ceiling);
  // Validate the complete staged payload before setting APRV. The header
  // came from this application, never from a packet.
  digest((const uint8_t *)(address+meta),payload,sum);
  if (memcmp(sum,PLAN+16,32)) stop();
  memcpy(page,(const void *)address,PAGE);
  memcpy(page+201,"APRV",4);
  program(address,page,ceiling);
  // Completion hint only. The host must verify the final app over admin.
  uint8_t ack[]={0x32,0,8,0,0,0,0,blocks-1,(blocks-1)>>8};
  memcpy(ack+3,HEADER+28,4);
  for (int i=0;i<3;i++) { delay_us(130000); send_frame(ack,sizeof(ack)); }
  feed();
  NRF_POWER->GPREGRET2=0;
  NRF_POWER->GPREGRET=0x6a;
  restart();
}
__attribute__((used,section(".vectors")))
const uintptr_t vectors[]={0x2003fff8,(uintptr_t)start,(uintptr_t)stop,(uintptr_t)stop};
