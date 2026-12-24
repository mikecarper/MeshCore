#pragma once
#include "DfuService.h"
#include "DfuJump.h"

extern "C" void meshRegulatorCleanReset() __attribute__((weak));

namespace mesh_nrf52 { namespace dfu {
// Preserve the Nordic app-mode peer record until the final, stack-safe B1
// transfer. Only the assembly helper writes the retained SRAM address.
extern "C" __attribute__((noinline, noipa)) void mesh_nrf52_direct_dfu_handoff(
    uint16_t link, const Peer* peer, uint32_t bootAddress) {
  sd_ble_gap_disconnect(link, BLE_HCI_REMOTE_USER_TERMINATED_CONNECTION);
  if (sd_power_gpregret_clr(0, 0xff) != NRF_SUCCESS ||
      sd_power_gpregret_set(0, 0xb1) != NRF_SUCCESS ||
      sd_softdevice_disable() != NRF_SUCCESS) {
    // A partial entry must never leave a B1 request without its peer record.
    sd_power_gpregret_clr(0, 0xff);
    return;
  }
  SysTick->CTRL = 0;
  SysTick->LOAD = 0;
  SysTick->VAL = 0;
  SCB->ICSR = SCB_ICSR_PENDSTCLR_Msk | SCB_ICSR_PENDSVCLR_Msk;
  NVIC->ICER[0] = NVIC->ICER[1] = 0xffffffff;
  NVIC->ICPR[0] = NVIC->ICPR[1] = 0xffffffff;
  __DSB();
  __ISB();
  if (sd_softdevice_vector_table_base_set(bootAddress) != NRF_SUCCESS) {
    NRF_POWER->GPREGRET = 0;
    NVIC_SystemReset();
  }
  if (meshRegulatorCleanReset) meshRegulatorCleanReset();
  mesh_nrf52_dfu_jump(bootAddress, peer);
}

}} // namespace mesh_nrf52::dfu
