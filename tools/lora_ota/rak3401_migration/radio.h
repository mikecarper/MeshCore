// RAK3401 with the RAK13302. Dedicated polling-only SX1262 interface for
// the Mercerwood direct transfer profile. No interrupts or SoftDevice.
#pragma once
#include <nrf52840.h>
#include <string.h>

enum { CS=26, RESET=4, BUSY=9, DIO1=10, SCK=3, MOSI=30, MISO=29, CSD=21 };
static void restart(void) __attribute__((noreturn));
static void restart(void) {
  NRF_P0->OUTCLR = 1u << CSD;
  NVIC_SystemReset();
}
static uint32_t us(void) {
  NRF_TIMER2->TASKS_CAPTURE[0]=1;
  return NRF_TIMER2->CC[0];
}
static void delay_us(uint32_t n) {
  uint32_t t=us();
  while (us()-t<n) {}
}
static void pin(unsigned n, int high) {
  if (high) NRF_P0->OUTSET=1u<<n;
  else NRF_P0->OUTCLR=1u<<n;
}
static void ready(void) {
  uint32_t t=us();
  while (NRF_P0->IN & (1u<<BUSY)) if (us()-t>200000) restart();
}
static uint8_t spi(uint8_t x) {
  NRF_SPI2->EVENTS_READY=0;
  NRF_SPI2->TXD=x;
  uint32_t t=us();
  while (!NRF_SPI2->EVENTS_READY) if (us()-t>5000) restart();
  return (uint8_t)NRF_SPI2->RXD;
}
static void command(const uint8_t *out, unsigned len, uint8_t *in, unsigned count) {
  ready();
  pin(CS,0);
  while (len--) spi(*out++);
  while (count--) *in++=spi(0);
  pin(CS,1);
  delay_us(2);
}
#define CMD(...) command((uint8_t[]){__VA_ARGS__}, sizeof((uint8_t[]){__VA_ARGS__}), NULL, 0)
static void listen(void) {
  CMD(0x80,0);
  CMD(0x8c,0,128,0,255,1,0);
  CMD(0x02,255,255);
  CMD(0x82,255,255,255);
}
static void radio_init(void) {
  NRF_TIMER2->TASKS_STOP=1;
  NRF_TIMER2->MODE=0;
  NRF_TIMER2->BITMODE=3;
  NRF_TIMER2->PRESCALER=4;
  NRF_TIMER2->TASKS_CLEAR=1;
  NRF_TIMER2->TASKS_START=1;
  NRF_CLOCK->TASKS_HFCLKSTART=1;
  NRF_P1->OUTSET=4; NRF_P1->DIRSET=4; // WB_IO2 supply
  pin(CSD,0); pin(CS,1); pin(RESET,0);
  NRF_P0->DIRSET=(1u<<CS)|(1u<<RESET)|(1u<<CSD)|(1u<<SCK)|(1u<<MOSI);
  NRF_P0->PIN_CNF[BUSY]=0; NRF_P0->PIN_CNF[DIO1]=0; NRF_P0->PIN_CNF[MISO]=0;
  NRF_SPI2->ENABLE=0;
  NRF_SPI2->PSEL.SCK=SCK; NRF_SPI2->PSEL.MOSI=MOSI; NRF_SPI2->PSEL.MISO=MISO;
  NRF_SPI2->FREQUENCY=0x40000000; // 4 MHz
  NRF_SPI2->CONFIG=0;
  NRF_SPI2->ENABLE=1;
  delay_us(15000);
  pin(RESET,1);
  delay_us(25000);
  CMD(0x80,0);                  // STDBY_RC
  CMD(0x97,2,0,1,64);          // TCXO 1.8 V, 5 ms
  CMD(0x89,0x7f);
  CMD(0x96,1); CMD(0x9d,1);    // DC/DC, DIO2 RF switch
  CMD(0x8a,1); CMD(0x98,0xe1,0xe9);
  uint32_t pll=(uint32_t)(((uint64_t)909950000 << 25)/32000000);
  CMD(0x86,pll>>24,pll>>16,pll>>8,pll);
  CMD(0x8b,5,6,1,0);           // SF5, BW500, CR4/5
  CMD(0x0d,0x07,0x40,0x14,0x24);
  CMD(0x0d,0x08,0xac,0x96);    // boosted RX
  CMD(0x95,4,7,0,1); CMD(0x8e,2,4); // short requests, +2 dBm at chip
  CMD(0x8f,0,0);
  CMD(0x08,0x02,0x63,0x02,0x63,0,0,0,0);
  pin(CSD,1);
  listen();
}
static uint16_t irq(void) {
  uint8_t buf[2];
  command((uint8_t[]){0x12,0},2,buf,2);
  return (buf[0]<<8)|buf[1];
}
static void send_frame(const uint8_t *buf, unsigned len) {
  CMD(0x80,0);
  CMD(0x8c,0,128,0,len,1,0);
  CMD(0x02,255,255);
  ready(); pin(CS,0); spi(0x0e); spi(0);
  while (len--) spi(*buf++);
  pin(CS,1); delay_us(2);
  CMD(0x83,0,0x32,0);
  uint32_t t=us();
  while (!(NRF_P0->IN & (1u<<DIO1)) && us()-t<250000) {}
  listen();
}
static unsigned receive(uint8_t *buf, uint32_t timeout) {
  uint32_t t=us();
  while (us()-t<timeout) {
    if (!(NRF_P0->IN & (1u<<DIO1))) continue;
    uint16_t flags=irq();
    uint8_t state[2]={0};
    if ((flags & 0x262)==2) {
      command((uint8_t[]){0x13,0},2,state,2);
      command((uint8_t[]){0x1e,state[1],0},3,buf,state[0]);
    }
    CMD(0x02,255,255);
    if (state[0]) return state[0];
  }
  return 0;
}
