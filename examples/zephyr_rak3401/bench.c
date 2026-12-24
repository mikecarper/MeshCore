/* Temporary, wired tests only. Only the storage build writes scratch pages. */
#include <zephyr/kernel.h>
#include <zephyr/init.h>
#include <zephyr/bluetooth/gatt.h>
#include <zephyr/sys/printk.h>
#include <zephyr/sys/byteorder.h>
#include <cmsis_core.h>
#include <nrf.h>
#include "bench.h"

#if defined(CONFIG_XIP)
BUILD_ASSERT(CONFIG_FLASH_LOAD_OFFSET == 0x26000 || CONFIG_FLASH_LOAD_OFFSET == 0x1000);
BUILD_ASSERT(CONFIG_FLASH_LOAD_SIZE == 0x25000);
#define BENCH_RETURN 0x57
#else
BUILD_ASSERT(CONFIG_SRAM_BASE_ADDRESS == 0x20020000 && CONFIG_SRAM_SIZE == 128);
BUILD_ASSERT(IS_ENABLED(CONFIG_ARM_MPU) && IS_ENABLED(CONFIG_MPU_STACK_GUARD));
BUILD_ASSERT(IS_ENABLED(CONFIG_GPIO_HOGS) && !IS_ENABLED(CONFIG_FLASH));
#define BENCH_RETURN 0x6D
#endif
BUILD_ASSERT(!IS_ENABLED(CONFIG_BT_SETTINGS));
#if !defined(MOTA_PREAPP_PAGES)
BUILD_ASSERT(!IS_ENABLED(CONFIG_FLASH));
#endif

/* The watchdog is a fallback for a hang. A watchdog reset alone can
 * lose GPREGRET, so the normal return uses an explicit system reset.
 */
static int arm_return(void)
{
    NRF_POWER->GPREGRET = BENCH_RETURN;
    NRF_WDT->CONFIG = WDT_CONFIG_SLEEP_Msk;
    NRF_WDT->CRV = 100 * 32768;
    NRF_WDT->RREN = 1;
    NRF_WDT->TASKS_START = 1;
    return 0;
}
SYS_INIT(arm_return, PRE_KERNEL_1, 0);

static void return_from_probe(struct k_timer *timer)
{
    NRF_POWER->GPREGRET = BENCH_RETURN;
    NVIC_SystemReset();
}
static K_TIMER_DEFINE(return_timer, return_from_probe, NULL);

char bench_status[32];

#define NUS(id) BT_UUID_DECLARE_128(BT_UUID_128_ENCODE(id, 0xb5a3, 0xf393, 0xe0a9, 0xe50e24dcca9e))

static ssize_t echo(struct bt_conn *conn, const struct bt_gatt_attr *attr,
                    const void *buf, uint16_t len, uint16_t offset, uint8_t flags);

static struct bt_gatt_attr uart_attrs[] = {
    BT_GATT_PRIMARY_SERVICE(NUS(0x6e400001)),
    BT_GATT_CHARACTERISTIC(NUS(0x6e400002), BT_GATT_CHRC_WRITE | BT_GATT_CHRC_WRITE_WITHOUT_RESP,
                           BT_GATT_PERM_WRITE, NULL, echo, NULL),
    BT_GATT_CHARACTERISTIC(NUS(0x6e400003), BT_GATT_CHRC_NOTIFY,
                           BT_GATT_PERM_NONE, NULL, NULL, NULL),
    BT_GATT_CCC(NULL, BT_GATT_PERM_READ | BT_GATT_PERM_WRITE),
};
static struct bt_gatt_service uart_service = BT_GATT_SERVICE(uart_attrs);

static ssize_t echo(struct bt_conn *conn, const struct bt_gatt_attr *attr,
                    const void *buf, uint16_t len, uint16_t offset, uint8_t flags)
{
    const struct bt_gatt_attr *tx = &uart_attrs[4];

    if (flags & BT_GATT_WRITE_FLAG_PREPARE || offset || !len || len > bt_gatt_get_mtu(conn) - 3) {
        return BT_GATT_ERR(BT_ATT_ERR_INVALID_ATTRIBUTE_LEN);
    }
    if (!bt_gatt_is_subscribed(conn, tx, BT_GATT_CCC_NOTIFY)) {
        return BT_GATT_ERR(BT_ATT_ERR_CCC_IMPROPER_CONF);
    }
    if (bt_gatt_notify(conn, tx, buf, len)) {
        return BT_GATT_ERR(BT_ATT_ERR_UNLIKELY);
    }
    return len;
}

/* BT_LE_ADV_OPT_CONN stops after one connection. Wait for the last
 * reference to be released before asking the controller to restart. */
K_SEM_DEFINE(ready, 0, 1);

static void recycled(void)
{
    k_sem_give(&ready);
}
BT_CONN_CB_DEFINE(bench_connections) = {
    .recycled = recycled,
};

int bench_start(const struct bt_data *ad, size_t ad_len, const struct bt_data *sd, size_t sd_len)
{
    k_timer_start(&return_timer, K_SECONDS(75), K_NO_WAIT);
    const bool app = CONFIG_FLASH_LOAD_OFFSET == 0x26000;
    const bool has_sd = *(volatile uint32_t *)0x3004 == 0x51b1e5db &&
                        *(volatile uint32_t *)0x3008 == 0x26000;
#if !defined(CONFIG_XIP)
    const char *layout = "ram";
    if (has_sd || SCB->VTOR != CONFIG_SRAM_BASE_ADDRESS) {
#elif defined(MOTA_PREAPP_PAGES)
#ifdef SPLIT_READ_ONLY
    extern bool mota_preapp_loader_present(void);
    const char *layout = "run";
    const uint64_t serial = ((uint64_t)NRF_FICR->DEVICEID[1] << 32) | NRF_FICR->DEVICEID[0];
    if (!app || has_sd || SCB->VTOR != CONFIG_FLASH_LOAD_OFFSET ||
        serial != BENCH_UID || !mota_preapp_loader_present()) {
#else
    extern bool storage_test(void);
    const char *layout = "gap";
    if (!app || has_sd || !storage_test()) {
#endif
#else
    const char *layout = app ? "app" : "mbr";
    if (SCB->VTOR != CONFIG_FLASH_LOAD_OFFSET || has_sd != app) {
#endif
        return -EINVAL;
    }
    snprintk(bench_status, sizeof(bench_status), "ZEPHYR %s %08X%08X", layout,
             (unsigned int)NRF_FICR->DEVICEID[1], (unsigned int)NRF_FICR->DEVICEID[0]);
    /* Keep the lab service database separate from cached MeshCore bonds. */
    bt_addr_le_t addr = { .type = BT_ADDR_LE_RANDOM };
    sys_put_le32(NRF_FICR->DEVICEID[0], addr.a.val);
    addr.a.val[4] = app ? 0x26 : 0x01;
    addr.a.val[5] = 0xdd;
    int err = bt_id_create(&addr, NULL);
    if (err < 0) {
        return err;
    }
    err = bt_gatt_service_register(&uart_service);
    if (err) {
        return err;
    }
    err = bt_enable(NULL);
    while (!err) {
        err = bt_le_adv_start(BT_LE_ADV_PARAM(BT_LE_ADV_OPT_CONN, 40, 40, NULL),
                              ad, ad_len, sd, sd_len);
        if (!err) {
            k_sem_take(&ready, K_FOREVER);
        }
    }
    return err;
}
