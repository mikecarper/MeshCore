#pragma once
#include "SoftDeviceState.h"
#include "SleepCycleState.h"
#ifdef USE_TINYUSB
#include <nrfx_power.h>
extern "C" void tusb_hal_nrf_power_event(uint32_t);
#endif

extern "C" void flash_nrf5x_event_cb(uint32_t) __attribute__((weak));
extern uint32_t __data_start__[];

namespace mesh_nrf52 { namespace runtime {

// Flash completion and USB power events must remain serviced even if a
// connection is down or the BLE worker is waiting on a filesystem write.
static void drainSystemEvents() {
  uint32_t event;
  while (sd_evt_get(&event) == NRF_SUCCESS) {
    switch (event) {
      case NRF_EVT_FLASH_OPERATION_SUCCESS:
      case NRF_EVT_FLASH_OPERATION_ERROR:
        if (flash_nrf5x_event_cb) flash_nrf5x_event_cb(event);
        break;
#ifdef USE_TINYUSB
      case NRF_EVT_POWER_USB_DETECTED: tusb_hal_nrf_power_event(NRFX_POWER_USB_EVT_DETECTED); break;
      case NRF_EVT_POWER_USB_POWER_READY: tusb_hal_nrf_power_event(NRFX_POWER_USB_EVT_READY); break;
      case NRF_EVT_POWER_USB_REMOVED: tusb_hal_nrf_power_event(NRFX_POWER_USB_EVT_REMOVED); break;
#endif
    }
  }
}

static bool enable() {
#if MESH_NRF52_OPTIONAL_S140
  // Leave USB and power events with nrfx when there is no Bluetooth stack.
  if (!mesh_nrf52_has_s140()) return false;
#endif
  sleepCycleState().invalidate();
#ifdef USE_TINYUSB
  nrfx_power_usbevt_disable();
  nrfx_power_usbevt_uninit();
  nrfx_power_uninit();
#endif
#if defined(USE_LFXO)
  const nrf_clock_lf_cfg_t clock{NRF_CLOCK_LF_SRC_XTAL, 0, 0, NRF_CLOCK_LF_ACCURACY_20_PPM};
#elif defined(USE_LFRC)
  const nrf_clock_lf_cfg_t clock{NRF_CLOCK_LF_SRC_RC, 16, 2, NRF_CLOCK_LF_ACCURACY_250_PPM};
#else
#error "Missing nRF52 LF clock configuration"
#endif
  if (sd_softdevice_enable(&clock, [](uint32_t, uint32_t, uint32_t) { NVIC_SystemReset(); }) != NRF_SUCCESS) {
    // Restore TinyUSB if the stack never took ownership. An enabled
    // bridge can request startup at every boot, so do not reset on failure.
#ifdef USE_TINYUSB
    uint8_t state = 0;
    if (softdeviceIsEnabled(state) == NRF_SUCCESS && !state) {
      const nrfx_power_config_t power{};
      nrfx_power_init(&power);
      const nrfx_power_usbevt_config_t events{
        [](nrfx_power_usb_evt_t e) { tusb_hal_nrf_power_event(uint32_t(e)); }};
      nrfx_power_usbevt_init(&events);
      nrfx_power_usbevt_enable();
      const auto status = NRF_POWER->USBREGSTATUS;
      if (status & POWER_USBREGSTATUS_VBUSDETECT_Msk) tusb_hal_nrf_power_event(NRFX_POWER_USB_EVT_DETECTED);
      if (status & POWER_USBREGSTATUS_OUTPUTRDY_Msk) tusb_hal_nrf_power_event(NRFX_POWER_USB_EVT_READY);
    }
#endif
    return false;
  }
  NVIC_EnableIRQ(SD_EVT_IRQn);
#ifdef USE_TINYUSB
  sd_power_usbdetected_enable(1);
  sd_power_usbpwrrdy_enable(1);
  sd_power_usbremoved_enable(1);
  uint32_t usb = 0;
  if (sd_power_usbregstatus_get(&usb) == NRF_SUCCESS &&
      (usb & POWER_USBREGSTATUS_OUTPUTRDY_Msk) && !NRF_USBD->USBPULLUP)
    tusb_hal_nrf_power_event(NRFX_POWER_USB_EVT_READY);
#endif
  return true;
}

}} // namespace mesh_nrf52::runtime
