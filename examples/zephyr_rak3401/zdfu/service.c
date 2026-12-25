/* Standalone Zephyr Secure DFU transport. Only the polling thread calls
 * the OTAFIX parser. RX, disconnect and TX callbacks must never enter
 * flash code or change the parser state while an erase is in progress. */
#include "service.h"
#include "secure_dfu.h"
#include <errno.h>
#include <string.h>
#include <hal/nrf_ficr.h>
#include <zephyr/bluetooth/bluetooth.h>
#include <zephyr/bluetooth/conn.h>
#include <zephyr/bluetooth/gatt.h>
#include <zephyr/bluetooth/hci_types.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/byteorder.h>

BUILD_ASSERT(CONFIG_BT_MAX_CONN == 1);
BUILD_ASSERT(CONFIG_BT_L2CAP_TX_MTU == 247);
BUILD_ASSERT(CONFIG_BT_DEVICE_NAME_MAX >= 20);
BUILD_ASSERT(!IS_ENABLED(CONFIG_BT_SETTINGS) && !IS_ENABLED(CONFIG_BT_PRIVACY));

#define DFU_UUID(id) BT_UUID_DECLARE_128(BT_UUID_128_ENCODE(0x8ec90000 + (id), \
                                          0xf315, 0x4f60, 0x9fb8, 0x838830daea50))
#define CONTROL (&zdfu.attrs[2])
#define PACKET  (&zdfu.attrs[5])

static ssize_t receive(struct bt_conn *, const struct bt_gatt_attr *, const void *,
                       uint16_t, uint16_t, uint8_t);
static void subscription_changed(const struct bt_gatt_attr *, uint16_t);

BT_GATT_SERVICE_DEFINE(zdfu,
    BT_GATT_PRIMARY_SERVICE(BT_UUID_DECLARE_16(0xfe59)),
    BT_GATT_CHARACTERISTIC(DFU_UUID(1), BT_GATT_CHRC_WRITE | BT_GATT_CHRC_NOTIFY,
                           BT_GATT_PERM_WRITE, NULL, receive, NULL),
    BT_GATT_CCC(subscription_changed, BT_GATT_PERM_READ | BT_GATT_PERM_WRITE),
    BT_GATT_CHARACTERISTIC(DFU_UUID(2), BT_GATT_CHRC_WRITE_WITHOUT_RESP,
                           BT_GATT_PERM_WRITE, NULL, receive, NULL)
);

struct frame {
    uint32_t epoch;
    uint8_t len;
    bool control;
    uint8_t data[CONFIG_BT_L2CAP_TX_MTU - 3];
};

#ifndef ZDFU_RX_DEPTH
#define ZDFU_RX_DEPTH 48
#endif
K_MSGQ_DEFINE(incoming, sizeof(struct frame), ZDFU_RX_DEPTH, 4);

static struct k_spinlock guard;
static struct bt_conn *peer;
static uint32_t epoch;
static bool blocked, active;
static atomic_t advertise_again;
enum { IDLE, SENDING, SENT };
static atomic_t tx;

/* A Write Command has no ATT error response. Close the link and force
 * SELECT/CRC resume instead of accepting a gap in the stream. Only
 * the polling thread issues the (potentially blocking) HCI disconnect. */
static void retire(struct bt_conn *conn)
{
    k_spinlock_key_t key = k_spin_lock(&guard);
    if (conn == peer) blocked = true;
    k_spin_unlock(&guard, key);
}

static void subscription_changed(const struct bt_gatt_attr *attr, uint16_t value)
{
    ARG_UNUSED(attr);
    k_spinlock_key_t key = k_spin_lock(&guard);
    if (peer && active && !(value & BT_GATT_CCC_NOTIFY)) blocked = true;
    k_spin_unlock(&guard, key);
}

static ssize_t reject(struct bt_conn *conn, uint8_t flags, int status)
{
    if (flags & BT_GATT_WRITE_FLAG_CMD) retire(conn);
    return status;
}

static ssize_t receive(struct bt_conn *conn, const struct bt_gatt_attr *attr,
                       const void *data, uint16_t len, uint16_t offset, uint8_t flags)
{
    bool control = attr == CONTROL;
    if ((!control && attr != PACKET) || flags != (control ? 0 : BT_GATT_WRITE_FLAG_CMD))
        return reject(conn, flags, BT_GATT_ERR(BT_ATT_ERR_WRITE_NOT_PERMITTED));
    if (offset) return reject(conn, flags, BT_GATT_ERR(BT_ATT_ERR_INVALID_OFFSET));
    if (!len || len > (control ? 20 : CONFIG_BT_L2CAP_TX_MTU - 3))
        return reject(conn, flags, BT_GATT_ERR(BT_ATT_ERR_INVALID_ATTRIBUTE_LEN));
    if (!bt_gatt_is_subscribed(conn, CONTROL, BT_GATT_CCC_NOTIFY))
        return reject(conn, flags, BT_GATT_ERR(BT_ATT_ERR_CCC_IMPROPER_CONF));

    struct frame f = {.len = len, .control = control};
    k_spinlock_key_t key = k_spin_lock(&guard);
    bool valid = peer == conn && !blocked;
    if (valid) active = true;
    f.epoch = epoch;
    k_spin_unlock(&guard, key);
    if (!valid) return BT_GATT_ERR(BT_ATT_ERR_UNLIKELY);
    memcpy(f.data, data, len);
    if (k_msgq_put(&incoming, &f, K_NO_WAIT)) {
        retire(conn);
        return BT_GATT_ERR(BT_ATT_ERR_INSUFFICIENT_RESOURCES);
    }
    return len;
}

static void connected(struct bt_conn *conn, uint8_t err)
{
    if (err) {
        atomic_set(&advertise_again, 1);
        return;
    }
    k_spinlock_key_t key = k_spin_lock(&guard);
    peer = bt_conn_ref(conn);
    ++epoch;
    blocked = false;
    active = false;
    k_spin_unlock(&guard, key);
}

static void disconnected(struct bt_conn *conn, uint8_t reason)
{
    ARG_UNUSED(reason);
    k_spinlock_key_t key = k_spin_lock(&guard);
    bool current = peer == conn;
    if (current) peer = NULL;
    k_spin_unlock(&guard, key);
    if (current) {
        k_msgq_purge(&incoming);
        bt_conn_unref(conn);
        atomic_set(&advertise_again, 1);
    }
}

BT_CONN_CB_DEFINE(zdfu_connections) = {
    .connected = connected,
    .disconnected = disconnected,
};

static int advertise(void)
{
    const char *name = bt_get_name();
    const struct bt_data ad[] = {
        BT_DATA_BYTES(BT_DATA_FLAGS, BT_LE_AD_GENERAL | BT_LE_AD_NO_BREDR),
        BT_DATA_BYTES(BT_DATA_UUID16_ALL, 0x59, 0xfe),
        BT_DATA(BT_DATA_NAME_COMPLETE, name, strlen(name)),
    };
    return bt_le_adv_start(BT_LE_ADV_PARAM(BT_LE_ADV_OPT_CONN | BT_LE_ADV_OPT_USE_IDENTITY,
                                          40, 40, NULL), ad, ARRAY_SIZE(ad), NULL, 0);
}

static secure_dfu_t session;

int zdfu_start(const char *name)
{
    if (!name || !name[0] || strlen(name) > 20) return -EINVAL;
    /* Separate GATT cache from the Companion (factory) and Legacy DFU
     * (factory + 1). Add two to the low byte only, with wraparound. */
    bt_addr_le_t addr = {.type = BT_ADDR_LE_RANDOM};
    sys_put_le32(nrf_ficr_deviceaddr_get(NRF_FICR, 0), addr.a.val);
    sys_put_le16(nrf_ficr_deviceaddr_get(NRF_FICR, 1), addr.a.val + 4);
    addr.a.val[0] += 2;
    addr.a.val[5] |= 0xc0;
    int rc = bt_id_create(&addr, NULL);
    if (rc != BT_ID_DEFAULT) return rc < 0 ? rc : -EINVAL;
    rc = bt_enable(NULL);
    if (!rc) rc = bt_set_name(name);
    if (rc) return rc;
    secure_dfu_init(&session);
    return advertise();
}

static void notified(struct bt_conn *conn, void *tag)
{
    k_spinlock_key_t key = k_spin_lock(&guard);
    if (peer == conn && epoch == (uintptr_t)tag && !blocked)
        atomic_cas(&tx, SENDING, SENT);
    k_spin_unlock(&guard, key);
}

static bool live(struct bt_conn *conn, uint32_t id)
{
    k_spinlock_key_t key = k_spin_lock(&guard);
    bool current = peer == conn && epoch == id && !blocked;
    k_spin_unlock(&guard, key);
    return current && bt_gatt_is_subscribed(conn, CONTROL, BT_GATT_CCC_NOTIFY);
}

/* Stop consuming the input queue while a receipt is in flight. In
 * particular, never execute the same flash operation twice to retry TX. */
static uint8_t reply[15];
static size_t reply_len;
static bool final;
static uint32_t last;

static void service(struct bt_conn *conn, uint32_t id, uint32_t now)
{
    if ((uint32_t)(now - last) >= 60000) {
        retire(conn);
        return;
    }
    if (atomic_get(&tx) != IDLE) return;
    struct frame f;
    while (!reply_len) {
        if (k_msgq_get(&incoming, &f, K_NO_WAIT)) return;
        if (f.epoch != id) continue;
        if (!live(conn, id)) {
            retire(conn);
            return;
        }
        last = now;
        reply_len = f.control ? secure_dfu_control(&session, f.data, f.len, reply)
                              : secure_dfu_packet(&session, f.data, f.len, reply);
        /* Re-executing COMMAND after a disconnect acknowledges metadata
         * only. Require the DATA EXECUTE receipt, even on resume. */
        final = f.control && f.len == 1 && f.data[0] == 4 && session.selected == 2 &&
                session.completed && reply_len == 3 && reply[2] == 1;
    }
    if (!live(conn, id)) {
        retire(conn);
        return;
    }
    struct bt_gatt_notify_params params = {
        .attr = CONTROL, .data = reply, .len = reply_len,
        .func = notified, .user_data = (void *)(uintptr_t)id,
    };
    atomic_set(&tx, SENDING);
    int rc = bt_gatt_notify_cb(conn, &params);
    if (rc) {
        atomic_clear(&tx);
        if (rc != -EAGAIN && rc != -ENOMEM && rc != -ENOBUFS && rc != -EBUSY)
            retire(conn);
    }
}

void zdfu_poll(void)
{
    static uint32_t served, committed_at, close_at;
    static bool finishing, closing;
    uint32_t now = k_uptime_get_32();
    if (atomic_cas(&tx, SENT, IDLE)) {
        reply_len = 0;
        if (final) {
            finishing = true;
            committed_at = now;
        }
    }

    k_spinlock_key_t key = k_spin_lock(&guard);
    struct bt_conn *conn = peer ? bt_conn_ref(peer) : NULL;
    bool close = blocked || finishing;
    uint32_t id = epoch;
    k_spin_unlock(&guard, key);
    /* A local TX completion can race delivery of the final notification
     * to the central. Leave several connection events for the client to
     * receive EXECUTE, without servicing another request or flash write. */
    if (finishing && conn && (uint32_t)(now - committed_at) < 300) {
        bt_conn_unref(conn);
        return;
    }
    if (finishing && (!conn || (uint32_t)(now - committed_at) >= 1000)) {
        if (conn) bt_conn_unref(conn);
        zdfu_install_reset();
        return;
    }
    if (!conn) {
        /* The single connection slot may still be recycling. */
        if (atomic_cas(&advertise_again, 1, 0) && advertise())
            atomic_set(&advertise_again, 1);
        return;
    }
    if (served != id) {
        served = id;
        closing = false;
        last = now;
        reply_len = 0;
        atomic_clear(&tx);
        /* Keep committed offsets, partial data and latched flash errors. */
        session.prn_count = 0;
    }
    if (!close) {
        service(conn, id, now);
    } else if (!closing || (uint32_t)(now - close_at) >= 200) {
        closing = true;
        close_at = now;
        bt_conn_disconnect(conn, BT_HCI_ERR_REMOTE_USER_TERM_CONN);
    }
    bt_conn_unref(conn);
}
