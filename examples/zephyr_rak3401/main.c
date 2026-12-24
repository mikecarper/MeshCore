/* Link-only unless BENCH_TEST explicitly enables a timed hardware test. */
#include <zephyr/kernel.h>

#ifdef CONFIG_BT
#include <string.h>
#include <zephyr/bluetooth/bluetooth.h>
#include <zephyr/bluetooth/gatt.h>

#if !defined(CONFIG_BT_LL_SW_SPLIT) || defined(CONFIG_BT_LL_SOFTDEVICE)
#error "Use the Zephyr controller"
#endif

#ifdef BENCH_TEST
#include "bench.h"
#define REVISION_TEXT bench_status
#else
#define MODEL "RAK3401"
#define ADV_NAME CONFIG_BT_DEVICE_NAME
#define REVISION_TEXT "size probe"
#endif

#define LEGACY_UUID(id) BT_UUID_128_ENCODE(id, 0x1212, 0xefde, 0x1523, 0x785feabcd123)
#define SECURE_UUID(id) BT_UUID_128_ENCODE(id, 0xf315, 0x4f60, 0x9fb8, 0x838830daea50)
#define READ_WRITE (BT_GATT_PERM_READ | BT_GATT_PERM_WRITE)
#define CONTROL (BT_GATT_CHRC_WRITE | BT_GATT_CHRC_NOTIFY)

#ifdef RECOVERY_PROBE
#define PACKET_PROPS (BT_GATT_CHRC_WRITE_WITHOUT_RESP | BT_GATT_CHRC_WRITE)
#define INTERVAL 40 /* 25 ms */
static const uint8_t revision[] = {8, 0};
#else
#define PACKET_PROPS BT_GATT_CHRC_WRITE_WITHOUT_RESP
#define INTERVAL 32 /* 20 ms */
static const uint8_t revision[] = {1, 0};
static volatile uint32_t handoff_requests;
#endif

static ssize_t read_revision(struct bt_conn *conn, const struct bt_gatt_attr *attr,
                             void *buf, uint16_t len, uint16_t offset)
{
    return bt_gatt_attr_read(conn, attr, buf, len, offset, revision, sizeof(revision));
}

static ssize_t packet(struct bt_conn *conn, const struct bt_gatt_attr *attr,
                      const void *buf, uint16_t len, uint16_t offset, uint8_t flags)
{
    /* Discard commands. Never acknowledge a firmware packet as stored. */
    return BT_GATT_ERR(BT_ATT_ERR_WRITE_NOT_PERMITTED);
}

static ssize_t control(struct bt_conn *conn, const struct bt_gatt_attr *attr,
                       const void *buf, uint16_t len, uint16_t offset, uint8_t flags)
{
    const uint8_t *data = buf;

    if (flags) {
        return BT_GATT_ERR(BT_ATT_ERR_WRITE_NOT_PERMITTED);
    }
    if (offset || !len || len > 23) {
        return BT_GATT_ERR(BT_ATT_ERR_INVALID_ATTRIBUTE_LEN);
    }
#ifndef RECOVERY_PROBE
    /* Mirror the repeater's DfuService.h checks up to the handoff boundary. */
    if (data[0] != 1) {
        return BT_GATT_ERR(BT_ATT_ERR_NOT_SUPPORTED);
    }
#endif
    if (!bt_gatt_is_subscribed(conn, attr, BT_GATT_CCC_NOTIFY)) {
        return BT_GATT_ERR(BT_ATT_ERR_CCC_IMPROPER_CONF);
    }
#ifdef RECOVERY_PROBE
    /* Link the notification path. Both protocols report "unsupported". */
    bool legacy = !bt_uuid_cmp(attr->uuid, BT_UUID_DECLARE_128(LEGACY_UUID(0x1531)));
    if (!legacy && len > 20) {
        return BT_GATT_ERR(BT_ATT_ERR_INVALID_ATTRIBUTE_LEN);
    }
    const uint8_t response[] = {legacy ? 0x10 : 0x60, data[0], legacy ? 3 : 2};
    if (bt_gatt_notify(conn, attr, response, sizeof(response))) {
        return BT_GATT_ERR(BT_ATT_ERR_UNLIKELY);
    }
#else
    handoff_requests++;
#endif
    return len;
}

static struct bt_gatt_attr legacy_dfu[] = {
    BT_GATT_PRIMARY_SERVICE(BT_UUID_DECLARE_128(LEGACY_UUID(0x1530))),
    BT_GATT_CHARACTERISTIC(BT_UUID_DECLARE_128(LEGACY_UUID(0x1532)), PACKET_PROPS,
                           BT_GATT_PERM_WRITE, NULL, packet, NULL),
    BT_GATT_CHARACTERISTIC(BT_UUID_DECLARE_128(LEGACY_UUID(0x1531)), CONTROL,
                           BT_GATT_PERM_WRITE, NULL, control, NULL),
    BT_GATT_CCC(NULL, READ_WRITE),
    BT_GATT_CHARACTERISTIC(BT_UUID_DECLARE_128(LEGACY_UUID(0x1534)), BT_GATT_CHRC_READ,
                           BT_GATT_PERM_READ, read_revision, NULL, NULL),
};

#ifdef RECOVERY_PROBE
static ssize_t read_string(struct bt_conn *conn, const struct bt_gatt_attr *attr,
                           void *buf, uint16_t len, uint16_t offset)
{
    const char *text = attr->user_data;
    return bt_gatt_attr_read(conn, attr, buf, len, offset, text, strlen(text));
}

/* OTAFIX clients cache manufacturer, model and firmware at 0x18, 0x1a, 0x1c. */
static struct bt_gatt_attr device_info[] = {
    BT_GATT_PRIMARY_SERVICE(BT_UUID_DIS),
    BT_GATT_CHARACTERISTIC(BT_UUID_DIS_MANUFACTURER_NAME, BT_GATT_CHRC_READ,
                           BT_GATT_PERM_READ, read_string, NULL, "MeshCore"),
    BT_GATT_CHARACTERISTIC(BT_UUID_DIS_MODEL_NUMBER, BT_GATT_CHRC_READ,
                           BT_GATT_PERM_READ, read_string, NULL, MODEL),
    BT_GATT_CHARACTERISTIC(BT_UUID_DIS_FIRMWARE_REVISION, BT_GATT_CHRC_READ,
                           BT_GATT_PERM_READ, read_string, NULL, REVISION_TEXT),
};

static struct bt_gatt_attr secure_dfu[] = {
    BT_GATT_PRIMARY_SERVICE(BT_UUID_DECLARE_16(0xfe59)),
    BT_GATT_CHARACTERISTIC(BT_UUID_DECLARE_128(SECURE_UUID(0x8ec90001)), CONTROL,
                           BT_GATT_PERM_WRITE, NULL, control, NULL),
    BT_GATT_CCC(NULL, READ_WRITE),
    BT_GATT_CHARACTERISTIC(BT_UUID_DECLARE_128(SECURE_UUID(0x8ec90002)),
                           BT_GATT_CHRC_WRITE_WITHOUT_RESP, BT_GATT_PERM_WRITE,
                           NULL, packet, NULL),
};
#endif

static struct bt_gatt_service services[] = {
    BT_GATT_SERVICE(legacy_dfu),
#ifdef RECOVERY_PROBE
    BT_GATT_SERVICE(device_info),
    BT_GATT_SERVICE(secure_dfu),
#endif
};

#define NAME BT_DATA(BT_DATA_NAME_COMPLETE, ADV_NAME, sizeof(ADV_NAME) - 1)
static const struct bt_data advertising[] = {
    BT_DATA_BYTES(BT_DATA_FLAGS, BT_LE_AD_GENERAL | BT_LE_AD_NO_BREDR),
#ifdef RECOVERY_PROBE
    BT_DATA_BYTES(BT_DATA_UUID128_SOME, LEGACY_UUID(0x1530)),
    BT_DATA_BYTES(BT_DATA_UUID16_ALL, BT_UUID_16_ENCODE(0xfe59)),
#else
    BT_DATA_BYTES(BT_DATA_TX_POWER, 4),
    NAME,
#endif
};
static const struct bt_data scan_response[] = {
#ifdef RECOVERY_PROBE
    NAME,
#else
    BT_DATA_BYTES(BT_DATA_UUID128_ALL, LEGACY_UUID(0x1530)),
#endif
};
#endif

int main(void)
{
#ifdef CONFIG_BT
    /* Static service ordering in Zephyr differs from S140. Reserve the same
     * first user handle, then let the host allocate contiguous attributes. */
    legacy_dfu[0].handle = 0x000e;
    for (size_t i = 0; i < ARRAY_SIZE(services); ++i) {
        int rc = bt_gatt_service_register(&services[i]);
        if (rc) {
            return rc;
        }
    }
#ifdef BENCH_TEST
    return bench_start(advertising, ARRAY_SIZE(advertising), scan_response, ARRAY_SIZE(scan_response));
#else
    int err = bt_enable(NULL);
    if (err) {
        return err;
    }
    return bt_le_adv_start(BT_LE_ADV_PARAM(BT_LE_ADV_OPT_CONN, INTERVAL, INTERVAL, NULL),
                           advertising, ARRAY_SIZE(advertising),
                           scan_response, ARRAY_SIZE(scan_response));
#endif
#else
    return 0;
#endif
}
