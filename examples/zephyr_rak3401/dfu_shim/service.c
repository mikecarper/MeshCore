/* Emulation fixture only. RAM accepts protocol objects but no installation. */
#include <zephyr/bluetooth/gatt.h>
#include <zephyr/bluetooth/conn.h>
#include "secure_dfu.h"
#include "dfu_power.h"

BUILD_ASSERT(CONFIG_BT_MAX_CONN == 1);

static secure_dfu_t session;

uint32_t secure_dfu_app_base(void) { return 0x26000; }
uint32_t secure_dfu_max_image(void) { return SECURE_DFU_OBJECT_MAX; }
uint16_t secure_dfu_fwid(void) { return 0xb6; }
void secure_dfu_activity(void) {}
bool dfu_power_low(void) { return false; }

secure_dfu_begin_t secure_dfu_begin(const secure_dfu_image_t *image)
{
    return SECURE_BEGIN_DENIED;
}

bool secure_dfu_write(const uint32_t *data, uint32_t length) { return false; }
bool secure_dfu_finish(void) { return false; }

static ssize_t receive(struct bt_conn *, const struct bt_gatt_attr *, const void *,
                       uint16_t, uint16_t, uint8_t);

#define DFU_UUID(id) BT_UUID_DECLARE_128(BT_UUID_128_ENCODE(0x8ec90000 + (id), \
                                          0xf315, 0x4f60, 0x9fb8, 0x838830daea50))
#define CONTROL (&shim.attrs[2])
#define PACKET  (&shim.attrs[5])

BT_GATT_SERVICE_DEFINE(shim,
    BT_GATT_PRIMARY_SERVICE(BT_UUID_DECLARE_16(0xfe59)),
    BT_GATT_CHARACTERISTIC(DFU_UUID(1), BT_GATT_CHRC_WRITE | BT_GATT_CHRC_NOTIFY,
                           BT_GATT_PERM_WRITE, NULL, receive, NULL),
    BT_GATT_CCC(NULL, BT_GATT_PERM_READ | BT_GATT_PERM_WRITE),
    BT_GATT_CHARACTERISTIC(DFU_UUID(2), BT_GATT_CHRC_WRITE_WITHOUT_RESP,
                           BT_GATT_PERM_WRITE, NULL, receive, NULL)
);

static ssize_t receive(struct bt_conn *conn, const struct bt_gatt_attr *attr,
                       const void *data, uint16_t len, uint16_t offset, uint8_t flags)
{
    bool control = attr == CONTROL;
    if ((!control && attr != PACKET) || flags != (control ? 0 : BT_GATT_WRITE_FLAG_CMD))
        return BT_GATT_ERR(BT_ATT_ERR_WRITE_NOT_PERMITTED);
    if (offset) return BT_GATT_ERR(BT_ATT_ERR_INVALID_OFFSET);
    if (!len || len > (control ? 20 : CONFIG_BT_L2CAP_TX_MTU - 3))
        return BT_GATT_ERR(BT_ATT_ERR_INVALID_ATTRIBUTE_LEN);
    if (!bt_gatt_is_subscribed(conn, CONTROL, BT_GATT_CCC_NOTIFY))
        return BT_GATT_ERR(BT_ATT_ERR_CCC_IMPROPER_CONF);

    uint8_t reply[15];
    size_t count = control ? secure_dfu_control(&session, data, len, reply)
                           : secure_dfu_packet(&session, data, len, reply);
    if (count && bt_gatt_notify(conn, CONTROL, reply, count)) {
        /* No retry queue in this fixture. Discard unacknowledged RAM. */
        secure_dfu_init(&session);
        return BT_GATT_ERR(BT_ATT_ERR_INSUFFICIENT_RESOURCES);
    }
    return len;
}

static void disconnected(struct bt_conn *conn, uint8_t reason)
{
    secure_dfu_init(&session);
}

BT_CONN_CB_DEFINE(shim_callbacks) = { .disconnected = disconnected };
