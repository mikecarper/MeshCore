#include "policy.h"
#include "../../zdfu/descriptor.h"

#include <errno.h>
#include <string.h>
#include <zephyr/kernel.h>
#include <zephyr/drivers/uart.h>
#include <zephyr/usb/usbd.h>
#include <zephyr/sys/printk.h>
#include <cmsis_core.h>
#include <nrf.h>

BUILD_ASSERT(CONFIG_FLASH_LOAD_OFFSET == MC_APP_START);
BUILD_ASSERT(CONFIG_FLASH_LOAD_SIZE == 0xd2000 - MC_APP_START);
BUILD_ASSERT(!IS_ENABLED(CONFIG_USBD_MSG_DEFERRED_MODE));
BUILD_ASSERT(!IS_ENABLED(CONFIG_CDC_ACM_SERIAL_ENABLE_AT_BOOT));

/* The shared UsbDataLock implementation defaults to locked until initialized. */
extern bool meshNrfUsbPowerLocked(void);

static struct mc_recovery_state state;
static atomic_t pending;
static atomic_t usb_epoch;

uint32_t mesh_usb_epoch(void)
{
    return (uint32_t)atomic_get(&usb_epoch);
}

/* The storage module overrides this when persistent storage is mounted. */
__weak int native_storage_sync(void)
{
    return 0;
}

static void enter_loader(struct k_work *work)
{
    ARG_UNUSED(work);
    if (native_storage_sync() != 0) {
        atomic_clear(&pending);
        return;
    }
    unsigned int key = irq_lock();
    NRF_POWER->GPREGRET = atomic_get(&pending);
    NVIC_SystemReset();
    irq_unlock(key);
}

static K_WORK_DELAYABLE_DEFINE(reset_work, enter_loader);

/* The nRF USB driver holds the high-frequency crystal while enabled.
 * Serialize attach and detach outside USB callbacks. A board can already
 * have VBUS when the callback is registered, or be replugged before this
 * work runs. Always use the live supply and honor any intervening unplug. */
static struct usbd_context *usb;
static atomic_t unplugged;
static void update_usb_power(struct k_work *work);
static K_WORK_DELAYABLE_DEFINE(usb_power_work, update_usb_power);

static bool vbus_present(void)
{
    return (NRF_POWER->USBREGSTATUS & POWER_USBREGSTATUS_VBUSDETECT_Msk) != 0;
}

static void update_usb_power(struct k_work *work)
{
    static bool enabled;
    static unsigned retries;
    ARG_UNUSED(work);

    const bool detached = atomic_clear(&unplugged);
    const bool allowed = state.usb && !meshNrfUsbPowerLocked();
    int err = 0;
    if (enabled && (detached || !allowed || !vbus_present())) {
        err = usbd_disable(usb);
        if (!err || err == -EALREADY) {
            enabled = false;
        }
    }
    if (!enabled && allowed && vbus_present()) {
        err = usbd_enable(usb);
        if (!err || err == -EALREADY) {
            enabled = true;
        }
    }
    if (err && err != -EALREADY && retries < 2) {
        ++retries;
        (void)k_work_schedule(&usb_power_work, K_MSEC(50));
    } else {
        retries = 0;
    }
}

bool mesh_recovery_available(enum mesh_recovery_mode mode)
{
    return mc_recovery_magic(&state, mode) != 0;
}

int mesh_recovery_request(enum mesh_recovery_mode mode)
{
    uint8_t magic = mc_recovery_magic(&state, mode);
    if (!magic) {
        return -ENOTSUP;
    }
    if (!atomic_cas(&pending, 0, magic)) {
        return -EBUSY;
    }
    /* Let the final GATT response or USB status stage finish first. */
    int err = k_work_schedule(&reset_work, K_MSEC(1000));
    if (err < 0) {
        atomic_clear(&pending);
        return err;
    }
    return 0;
}

static void usb_event(struct usbd_context *ctx, const struct usbd_msg *msg)
{
    static bool armed;
    static bool open;
    if (msg->type == USBD_MSG_RESET || msg->type == USBD_MSG_CONFIGURATION ||
        msg->type == USBD_MSG_VBUS_REMOVED) {
        open = false;
        atomic_inc(&usb_epoch);
    }
    ARG_UNUSED(ctx);
    if (msg->type == USBD_MSG_VBUS_READY || msg->type == USBD_MSG_VBUS_REMOVED) {
        armed = false;
        if (msg->type == USBD_MSG_VBUS_REMOVED) {
            atomic_set(&unplugged, 1);
        }
        (void)k_work_reschedule(&usb_power_work, K_NO_WAIT);
    } else if (msg->type == USBD_MSG_RESET || msg->type == USBD_MSG_CONFIGURATION ||
               !vbus_present()) {
        armed = false;
    } else if ((msg->type == USBD_MSG_CDC_ACM_LINE_CODING ||
                msg->type == USBD_MSG_CDC_ACM_CONTROL_LINE_STATE) &&
               msg->dev == DEVICE_DT_GET(DT_NODELABEL(cdc_acm_uart))) {
        uint32_t baud, dtr;
        if (uart_line_ctrl_get(msg->dev, UART_LINE_CTRL_BAUD_RATE, &baud) ||
            uart_line_ctrl_get(msg->dev, UART_LINE_CTRL_DTR, &dtr)) {
            armed = false;
        } else {
            if (open && !dtr) atomic_inc(&usb_epoch);
            open = dtr != 0;
            if (mc_recovery_touch(&armed, baud, dtr)) {
                (void)mesh_recovery_request(MESH_RECOVERY_USB);
            }
        }
    }
}

int mesh_recovery_init(void)
{
    /* MBR selection order from Nrf52BootloaderVersion.h. No scanning user
     * files or staging areas for bootloader metadata. The native application
     * never changes either image, so cache this check outside the BLE path. */
    if (NRF_FICR->CODEPAGESIZE != 4096 || NRF_FICR->CODESIZE != 256) {
        return -ENOTSUP;
    }
    uint32_t start = *(const volatile uint32_t *)0xff8;
    if (start == UINT32_MAX) {
        start = NRF_UICR->NRFFW[0];
    }
    if (start != MC_LOADER_START && start != UINT32_MAX) {
        return -ENOTSUP;
    }
    state = mc_recovery_inspect((const uint8_t *)MC_LOADER_START, MC_LOADER_SIZE,
                                (const uint8_t *)MC_STACK_START, MC_APP_START - MC_STACK_START);
    if (!state.usb) {
        return -ENOTSUP;
    }
    if (meshNrfUsbPowerLocked()) {
        state.usb = false;
        return 0;
    }
    STRUCT_SECTION_FOREACH(usbd_context, ctx) {
        if (ctx->dev == DEVICE_DT_GET(DT_NODELABEL(zephyr_udc0))) {
            usb = ctx;
            int err = usbd_msg_register_cb(ctx, usb_event);
            if (err) {
                return err;
            }
            err = k_work_schedule(&usb_power_work, K_NO_WAIT);
            return err < 0 ? err : 0;
        }
    }
    return -ENODEV;
}

#ifndef MESH_NATIVE_S113
static void short_id(char out[17], const uint8_t digest[32])
{
    static const char hex[] = "0123456789abcdef";
    for (unsigned i = 0; i < 8; ++i) {
        out[2*i] = hex[digest[i] >> 4];
        out[2*i+1] = hex[digest[i] & 15];
    }
    out[16] = 0;
}
#endif

static void recovery_status(char *reply, size_t capacity)
{
#ifdef MESH_NATIVE_S113
    snprintk(reply, capacity, "> profile=S113-7.2.0 legacy=%s secure=no usb=%s",
             state.legacy ? "yes" : "no", state.usb ? "yes" : "no");
#else
    const struct zdfu_descriptor *d = state.secure && !state.legacy ?
        zdfu_descriptor_find((const uint8_t *)MC_LOADER_START, MC_LOADER_SIZE) : NULL;
    if (!d) {
        snprintk(reply, capacity, "> legacy=%s secure=%s usb=%s", state.legacy ? "yes" : "no",
                 state.secure ? "yes" : "no", state.usb ? "yes" : "no");
        return;
    }
    /* Report only erased pages outside the authenticated receiver. This
     * count is informational. It grants no OTA staging or write permission. */
    unsigned erased = 0;
    for (uintptr_t page = MC_STACK_START + d->geometry[0] * 4096u; page < MC_APP_START; page += 4096) {
        const uint32_t *words = (const uint32_t *)page;
        unsigned i = 0;
        while (i < 1024 && words[i] == UINT32_MAX) ++i;
        if (i == 1024) erased += 4;
    }
    const bool keyed = d->marker[15] == '2';
    char receiver[17], key[17] = "pinned";
    short_id(receiver, d->resident);
    if (keyed) short_id(key, d->app);
    snprintk(reply, capacity, "> profile=MCZDFU0%c receiver=%s key=%s app_max_kib=%u erased_kib=%u",
             d->marker[15], receiver, key, keyed ? 640u : 648u, erased);
#endif
}

bool mesh_recovery_command(const char *command, char *reply, size_t capacity)
{
    if (!command || !reply || !capacity) {
        return false;
    }
    enum mesh_recovery_mode mode;
    if (!strcmp(command, "get ota.recovery")) {
        recovery_status(reply, capacity);
        return true;
    }
    if (!strcmp(command, "get bootloader.ver")) {
        const uint32_t v = state.version;
        if (!v) {
            snprintk(reply, capacity, "ERR: no matching OTAFIX manifest");
        } else {
            snprintk(reply, capacity, (v & 255) == 255 ? "OTAFIX%u.%u.%u" :
                     "OTAFIX%u.%u.%u-preview.%u",
                     (unsigned)(v >> 24), (unsigned)(v >> 16 & 255),
                     (unsigned)(v >> 8 & 255), (unsigned)(v & 255));
        }
        return true;
    } else if (!strcmp(command, "start ota") && !state.legacy && state.secure) {
        mode = MESH_RECOVERY_SECURE;
    } else if (!strcmp(command, "start ota") || !strcmp(command, "start ota legacy")) {
        mode = MESH_RECOVERY_LEGACY;
    } else if (!strcmp(command, "start ota secure")) {
        mode = MESH_RECOVERY_SECURE;
    } else if (!strcmp(command, "uf2reset")) {
        mode = MESH_RECOVERY_USB;
    } else {
        return false;
    }
    int err = mesh_recovery_request(mode);
    const char *message;
    if (err == -EBUSY) {
        message = "ERR: reboot already scheduled";
    } else if (err && mode == MESH_RECOVERY_SECURE) {
        message = "ERR: Secure DFU unavailable";
    } else if (err && mode == MESH_RECOVERY_LEGACY) {
#ifdef MESH_NATIVE_S113
        message = "ERR: Legacy DFU needs matching OTAFIX and S113 7.2.0";
#else
        message = "ERR: Legacy DFU needs matching OTAFIX 2.4.21+ and S140 6.1.1";
#endif
    } else if (err) {
        message = "ERR: reboot unavailable";
    } else {
        message = mode == MESH_RECOVERY_USB ? "OK - USB DFU scheduled" :
                  mode == MESH_RECOVERY_LEGACY ? "OK - Legacy Bluetooth DFU scheduled" :
                                                "OK - Secure Bluetooth DFU scheduled";
    }
    snprintk(reply, capacity, "%s", message);
    return true;
}
