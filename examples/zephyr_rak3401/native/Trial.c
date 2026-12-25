/* Opt-in wired qualification only. A normal image never schedules a reset. */
#include <zephyr/init.h>
#include <zephyr/kernel.h>
#include <nrf.h>
#include <cmsis_core.h>

extern int native_storage_sync(void);
extern bool meshNrfUsbPowerLocked(void);
bool native_trial_watchdog;

static int arm_watchdog(void)
{
    /* Do not change the board reset mode on a USB-locked installation. */
    volatile const uint8_t *p = (const uint8_t *)0xed034u;
    const char marker[] = "MCULOCK1";
    for (unsigned copy = 0; copy < 2; ++copy, p += 128) {
        unsigned i = 0;
        while (i < sizeof(marker)-1 && p[i] == marker[i]) ++i;
        if (i == sizeof(marker)-1) return 0;
    }
    NRF_POWER->GPREGRET = 0x57;
    if (NRF_WDT->RUNSTATUS) return 0;
    NRF_WDT->CONFIG = WDT_CONFIG_SLEEP_Msk;
    NRF_WDT->CRV = 420u * 32768u;
    NRF_WDT->RREN = 1;
    native_trial_watchdog = true;
    NRF_WDT->TASKS_START = 1;
    return 0;
}
SYS_INIT(arm_watchdog, PRE_KERNEL_1, 0);

static void return_to_usb(struct k_work *work)
{
    ARG_UNUSED(work);
    if (meshNrfUsbPowerLocked()) return;
    if (native_storage_sync() != 0) return;
    NRF_POWER->GPREGRET = 0x57;
    NVIC_SystemReset();
}
static K_WORK_DELAYABLE_DEFINE(trial_end, return_to_usb);

/* Only expose stages and return codes on the physically connected bench port. */
#include <zephyr/drivers/uart.h>
static atomic_t stage;
static atomic_t result;

static void emit(struct k_work *work);
static K_WORK_DELAYABLE_DEFINE(report, emit);
static void emit(struct k_work *work)
{
    ARG_UNUSED(work);
    const struct device *cdc = DEVICE_DT_GET(DT_NODELABEL(cdc_acm_uart));
    uint32_t dtr = 0;
    if (!meshNrfUsbPowerLocked() && device_is_ready(cdc) &&
        !uart_line_ctrl_get(cdc, UART_LINE_CTRL_DTR, &dtr) && dtr) {
        char text[64];
        int n = snprintk(text, sizeof(text), "Native trial stage=%d rc=%d uptime=%u\r\n",
                         (int)atomic_get(&stage), (int)atomic_get(&result), k_uptime_get_32());
        for (int i = 0; i < n; ++i) uart_poll_out(cdc, text[i]);
    }
    k_work_reschedule(&report, K_SECONDS(2));
}
void native_trial_stage(int step, int code)
{
    if (step == 1 && !meshNrfUsbPowerLocked()) {
        k_work_schedule(&trial_end, K_SECONDS(360));
        k_work_schedule(&report, K_SECONDS(1));
    }
    atomic_set(&stage, step);
    atomic_set(&result, code);
}
