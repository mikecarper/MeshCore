#pragma once
#include <stdint.h>
struct TestWdt { uint32_t RUNSTATUS = 1, RREN = 1, RR[8] = {}; };
inline TestWdt test_wdt;
#define NRF_WDT (&test_wdt)
#define WDT_RR_RR_Reload 1
