/* MeshCore Companion transport for the Zephyr host and open controller.
 * Each Nordic UART write or notification is one whole Companion frame.
 * Use from the application's own thread, never from a Bluetooth callback.
 */
#include "mc_ble.h"

#include <errno.h>
#include <string.h>
#include <zephyr/bluetooth/bluetooth.h>
#include <zephyr/bluetooth/conn.h>
#include <zephyr/bluetooth/gatt.h>
#include <zephyr/bluetooth/hci_types.h>
#ifdef CONFIG_BT_CTLR_TX_PWR_DYNAMIC_CONTROL
#include <zephyr/bluetooth/hci.h>
#include <zephyr/bluetooth/hci_vs.h>
#include <zephyr/sys/byteorder.h>
#endif
#include <zephyr/devicetree.h>
#include <zephyr/kernel.h>
#include <zephyr/settings/settings.h>

#if !defined(CONFIG_BT_LL_SW_SPLIT) || defined(CONFIG_BT_LL_SOFTDEVICE)
#error "Use the Zephyr controller"
#endif
#if !defined(CONFIG_BT_SETTINGS) || defined(CONFIG_SETTINGS_NONE) || \
    !defined(CONFIG_BT_BONDING_REQUIRED) || !defined(CONFIG_BT_SMP_ENFORCE_MITM) || \
    defined(CONFIG_BT_USE_DEBUG_KEYS)
#error "Companion Bluetooth requires persistent authenticated bonds"
#endif

BUILD_ASSERT(CONFIG_BT_MAX_CONN == 1);
BUILD_ASSERT(CONFIG_BT_L2CAP_TX_MTU >= MC_BLE_FRAME_MAX + 3);
BUILD_ASSERT(CONFIG_BT_DEVICE_NAME_MAX >= MC_BLE_NAME_MAX);

#if defined(CONFIG_NVS_INIT_BAD_MEMORY_REGION)
/* NVS can reinitialize its partition when an old, larger Companion
 * left application bytes there. Match the settings backend's selection
 * and reject any layout that could place this over user data. */
#if DT_HAS_CHOSEN(zephyr_settings_partition)
#define BOND_PARTITION DT_CHOSEN(zephyr_settings_partition)
#else
#define BOND_PARTITION DT_NODELABEL(storage_partition)
#endif
BUILD_ASSERT(DT_SAME_NODE(DT_GPARENT(BOND_PARTITION), DT_NODELABEL(flash0)));
BUILD_ASSERT(DT_FIXED_PARTITION_ADDR(BOND_PARTITION) == 0xd2000);
BUILD_ASSERT(DT_REG_SIZE(BOND_PARTITION) == 0x2000);
BUILD_ASSERT(CONFIG_FLASH_LOAD_OFFSET + CONFIG_FLASH_LOAD_SIZE <= 0xd2000);
BUILD_ASSERT(CONFIG_SETTINGS_NVS_SECTOR_COUNT == 2 && CONFIG_SETTINGS_NVS_SECTOR_SIZE_MULT == 1);
#endif

struct frame {
    uint32_t generation;
    uint8_t len;
    uint8_t bytes[MC_BLE_FRAME_MAX];
};

K_MSGQ_DEFINE(incoming, sizeof(struct frame), 12, 4);
static struct k_spinlock guard;
static struct bt_conn *active;
static uint32_t generation;
static atomic_t pairing_pin;
static bool data_seen;
static bool retiring;
static atomic_t enabled;
static atomic_t pairing;
static atomic_t started;
enum { OFF, NEED_FAST, FAST, NEED_SLOW, SLOW };
static atomic_t advertising;
#ifdef MESH_ZEPHYR_NATIVE
#include "identity.inc"
#endif

static void advertise_again(struct k_work *work);
static void expire_idle(struct k_work *work);
static K_WORK_DELAYABLE_DEFINE(advertise_work, advertise_again);
static K_WORK_DELAYABLE_DEFINE(idle_work, expire_idle);

#define UART_UUID(id) BT_UUID_128_ENCODE(0x6e400000 + (id), 0xb5a3, 0xf393, 0xe0a9, 0xe50e24dcca9e)
#define UART(id) BT_UUID_DECLARE_128(UART_UUID(id))

static ssize_t rx_write(struct bt_conn *conn, const struct bt_gatt_attr *attr,
                        const void *buf, uint16_t len, uint16_t offset, uint8_t flags)
{
    if (flags & ~BT_GATT_WRITE_FLAG_CMD) {
        return BT_GATT_ERR(BT_ATT_ERR_WRITE_NOT_PERMITTED);
    }
    if (offset || !len || len > MC_BLE_FRAME_MAX) {
        return BT_GATT_ERR(BT_ATT_ERR_INVALID_ATTRIBUTE_LEN);
    }
    if (bt_conn_get_security(conn) < BT_SECURITY_L3) {
        return BT_GATT_ERR(BT_ATT_ERR_AUTHENTICATION);
    }

    struct frame frame = { .len = len };
    memcpy(frame.bytes, buf, len);
    k_spinlock_key_t key = k_spin_lock(&guard);
    if (conn != active || retiring) {
        k_spin_unlock(&guard, key);
        return BT_GATT_ERR(BT_ATT_ERR_UNLIKELY);
    }
    frame.generation = generation;
    data_seen = true;
    k_spin_unlock(&guard, key);

    if (k_msgq_put(&incoming, &frame, K_NO_WAIT)) {
        return BT_GATT_ERR(BT_ATT_ERR_INSUFFICIENT_RESOURCES);
    }
    return len;
}

/* TXD then RXD, including their user descriptors, as in CompanionGatt.h.
 * Subscribers receive notifications. An indication would change the wire API. */
BT_GATT_SERVICE_DEFINE(mc_uart,
    BT_GATT_PRIMARY_SERVICE(UART(1)),
    BT_GATT_CHARACTERISTIC(UART(3), BT_GATT_CHRC_NOTIFY,
                           BT_GATT_PERM_READ_AUTHEN, NULL, NULL, NULL),
    BT_GATT_CUD("TXD", BT_GATT_PERM_READ_AUTHEN),
    BT_GATT_CCC(NULL, BT_GATT_PERM_READ | BT_GATT_PERM_WRITE_AUTHEN),
    BT_GATT_CHARACTERISTIC(UART(2),
                           BT_GATT_CHRC_WRITE | BT_GATT_CHRC_WRITE_WITHOUT_RESP,
                           BT_GATT_PERM_WRITE_AUTHEN, NULL, rx_write, NULL),
    BT_GATT_CUD("RXD", BT_GATT_PERM_NONE)
);
#define UART_TX (&mc_uart.attrs[2])

#ifdef CONFIG_BT_CTLR_TX_PWR_DYNAMIC_CONTROL
static atomic_t adv_power = ATOMIC_INIT(CONFIG_BT_CTLR_TX_PWR_DBM);

int8_t mc_ble_advertising_power(void)
{
    return (int8_t)atomic_get(&adv_power);
}

/* Never send a synchronous command from a Bluetooth callback. The controller
 * has separate power controls for legacy advertising handle 0 and every link. */
static int write_power(uint8_t role, uint16_t handle, int8_t dbm)
{
    struct net_buf *cmd = bt_hci_cmd_alloc(K_NO_WAIT);
    if (!cmd) return -ENOBUFS;
    struct bt_hci_cp_vs_write_tx_power_level *cp = net_buf_add(cmd, sizeof(*cp));
    cp->handle_type = role;
    cp->handle = sys_cpu_to_le16(handle);
    cp->tx_power_level = dbm;
    struct net_buf *rsp;
    int rc = bt_hci_cmd_send_sync(BT_HCI_OP_VS_WRITE_TX_POWER_LEVEL, cmd, &rsp);
    if (rc) return rc;
    const struct bt_hci_rp_vs_write_tx_power_level *rp = (const void *)rsp->data;
    if (rsp->len < sizeof(*rp) || rp->status || rp->handle_type != role ||
        sys_le16_to_cpu(rp->handle) != handle) {
        rc = -EIO;
    } else if (role == BT_HCI_VS_LL_HANDLE_TYPE_ADV) {
        atomic_set(&adv_power, rp->selected_tx_power);
    } else if (rp->selected_tx_power != dbm) {
        rc = -ERANGE;
    }
    net_buf_unref(rsp);
    return rc;
}
#endif

static int advertise_or_refresh(bool fast, bool refresh)
{
    if (!atomic_get(&enabled)) return 0;
    const struct bt_data ad[] = {
        BT_DATA_BYTES(BT_DATA_FLAGS, BT_LE_AD_GENERAL | BT_LE_AD_NO_BREDR),
#ifdef CONFIG_BT_CTLR_TX_PWR_DYNAMIC_CONTROL
        BT_DATA_BYTES(BT_DATA_TX_POWER, (uint8_t)mc_ble_advertising_power()),
#else
        BT_DATA_BYTES(BT_DATA_TX_POWER, CONFIG_BT_CTLR_TX_PWR_DBM),
#endif
        BT_DATA_BYTES(BT_DATA_UUID128_ALL, UART_UUID(1)),
    };
    const char *name = bt_get_name();
    const struct bt_data scan[] = {
        BT_DATA(BT_DATA_NAME_COMPLETE, name, strlen(name)),
    };
    if (refresh) return bt_le_adv_update_data(ad, ARRAY_SIZE(ad), scan, ARRAY_SIZE(scan));
    uint16_t interval = fast ? 32 : 244; /* 20 ms then 152.5 ms. */
    int pending = fast ? NEED_FAST : NEED_SLOW;
    int running = fast ? FAST : SLOW;
    if (!atomic_cas(&advertising, pending, running)) return 0;

    uint32_t options = BT_LE_ADV_OPT_CONN;
#ifdef MESH_ZEPHYR_NATIVE
    if (atomic_get(&restricted)) {
        options |= BT_LE_ADV_OPT_FILTER_CONN | BT_LE_ADV_OPT_FILTER_SCAN_REQ;
    }
#endif
    int rc = bt_le_adv_start(BT_LE_ADV_PARAM(options, interval, interval, NULL),
                             ad, ARRAY_SIZE(ad), scan, ARRAY_SIZE(scan));
    if (rc) {
        atomic_cas(&advertising, running, pending);
    } else if (fast && atomic_get(&advertising) == FAST) {
        k_work_reschedule(&advertise_work, K_SECONDS(30));
    }
    return rc;
}

static int advertise(bool fast)
{
    return advertise_or_refresh(fast, false);
}

/* Reestablish advertising only after the sole connection slot is free. */
static void advertise_again(struct k_work *work)
{
    if (atomic_cas(&advertising, FAST, NEED_SLOW)) {
        /* Stopping connectable advertising frees the preallocated slot.
         * The recycled callback starts slow advertising after that point. */
        if (bt_le_adv_stop() && atomic_cas(&advertising, NEED_SLOW, FAST)) {
            k_work_reschedule(&advertise_work, K_SECONDS(1));
        }
    } else if (advertise(atomic_get(&advertising) == NEED_FAST)) {
        k_work_reschedule(&advertise_work, K_SECONDS(1));
    }
}

static void recycled(void)
{
    int state = atomic_get(&advertising);
    if (atomic_get(&enabled) && (state == NEED_FAST || state == NEED_SLOW)) {
        k_work_reschedule(&advertise_work, K_NO_WAIT);
    }
}

static void connected(struct bt_conn *conn, uint8_t err)
{
    atomic_set(&advertising, err ? NEED_FAST : OFF);
    k_work_cancel_delayable(&advertise_work);
    if (err) {
        return;
    }

    k_spinlock_key_t key = k_spin_lock(&guard);
    active = bt_conn_ref(conn);
    ++generation;
    data_seen = false;
    bool disabled = !atomic_get(&enabled);
    retiring = disabled;
    k_spin_unlock(&guard, key);

    if (disabled) {
        k_work_reschedule(&idle_work, K_SECONDS(1));
        bt_conn_disconnect(conn, BT_HCI_ERR_REMOTE_USER_TERM_CONN);
        return;
    }
    k_work_reschedule(&idle_work, K_SECONDS(60));
    int rc = bt_conn_set_security(conn, BT_SECURITY_L3);
    if (rc && rc != -EALREADY) {
        bt_conn_disconnect(conn, BT_HCI_ERR_AUTH_FAIL);
    }
}

static void disconnected(struct bt_conn *conn, uint8_t reason)
{
    k_spinlock_key_t key = k_spin_lock(&guard);
    if (conn != active) {
        k_spin_unlock(&guard, key);
        return;
    }
    active = NULL;
    ++generation;
    data_seen = false;
    retiring = false;
    k_spin_unlock(&guard, key);

    atomic_clear(&pairing);
    atomic_set(&advertising, atomic_get(&enabled) ? NEED_FAST : OFF);
    k_work_cancel_delayable(&idle_work);
    k_msgq_purge(&incoming);
    bt_conn_unref(conn);
}

static void expire_idle(struct k_work *work)
{
    k_spinlock_key_t key = k_spin_lock(&guard);
    struct bt_conn *conn = active && !data_seen ? bt_conn_ref(active) : NULL;
    k_spin_unlock(&guard, key);
    if (conn) {
        k_work_reschedule(&idle_work, K_SECONDS(1));
        bt_conn_disconnect(conn, BT_HCI_ERR_REMOTE_USER_TERM_CONN);
        bt_conn_unref(conn);
    }
}

static void security_changed(struct bt_conn *conn, bt_security_t level,
                             enum bt_security_err err)
{
    if (err || level < BT_SECURITY_L3) {
        bt_conn_disconnect(conn, BT_HCI_ERR_AUTH_FAIL);
    } else {
        k_work_reschedule(&idle_work, K_SECONDS(15));
    }
}

BT_CONN_CB_DEFINE(mc_link_callbacks) = {
    .connected = connected,
    .disconnected = disconnected,
    .recycled = recycled,
    .security_changed = security_changed,
};

static uint32_t app_passkey(struct bt_conn *conn)
{
    atomic_set(&pairing, 1);
    return (uint32_t)atomic_get(&pairing_pin);
}

int mc_ble_set_pin(uint32_t pin)
{
    if (pin > 999999) return -EINVAL;
    if (atomic_get(&started) != 2) return -EAGAIN;
    atomic_set(&pairing_pin, pin);
    return 0;
}

static const struct bt_conn_auth_cb auth = {
    .app_passkey = app_passkey,
};

int mc_ble_start(const char *name, uint32_t pin)
{
    if (!name || !name[0] || strlen(name) > MC_BLE_NAME_MAX || pin > 999999) {
        return -EINVAL;
    }
    if (!atomic_cas(&started, 0, 1)) {
        return -EALREADY;
    }
    atomic_set(&pairing_pin, pin);
    int rc = settings_subsys_init();
#ifdef MESH_ZEPHYR_NATIVE
    if (!rc && custom) rc = bt_id_create(&local, NULL);
#endif
    if (!rc) rc = bt_conn_auth_cb_register(&auth);
    if (!rc) rc = bt_enable(NULL);
    if (!rc) rc = settings_load_subtree("bt");
#ifdef MESH_ZEPHYR_NATIVE
    if (!rc) rc = load_identity();
#endif
    if (!rc) rc = bt_set_name(name);
#ifdef CONFIG_BT_CTLR_TX_PWR_DYNAMIC_CONTROL
    if (!rc) rc = write_power(BT_HCI_VS_LL_HANDLE_TYPE_ADV, 0, mc_ble_advertising_power());
#endif
    if (!rc) {
        atomic_set(&enabled, 1);
        atomic_set(&advertising, NEED_FAST);
        rc = advertise(true);
        if (rc) {
            atomic_clear(&enabled);
            atomic_clear(&advertising);
        } else {
            atomic_set(&started, 2);
        }
    }
    return rc;
}

int mc_ble_set_enabled(bool on)
{
    if (atomic_get(&started) != 2) return -EAGAIN;
    if (atomic_set(&enabled, on) == on) return 0;

    k_spinlock_key_t key = k_spin_lock(&guard);
    bool idle = !active;
    if (on) {
        k_spin_unlock(&guard, key);
        if (idle) {
            atomic_set(&advertising, NEED_FAST);
            k_work_reschedule(&advertise_work, K_NO_WAIT);
        }
        return 0;
    }

    struct bt_conn *conn = active ? bt_conn_ref(active) : NULL;
    retiring = !idle;
    ++generation;
    data_seen = false;
    k_spin_unlock(&guard, key);
    atomic_clear(&advertising);
    atomic_clear(&pairing);
    struct k_work_sync sync;
    k_work_cancel_delayable_sync(&advertise_work, &sync);
    k_msgq_purge(&incoming);
    if (conn) {
        k_work_reschedule(&idle_work, K_SECONDS(1));
        int rc = bt_conn_disconnect(conn, BT_HCI_ERR_REMOTE_USER_TERM_CONN);
        bt_conn_unref(conn);
        return rc;
    }
    return bt_le_adv_stop();
}

bool mc_ble_rx_pending(void)
{
    return k_msgq_num_used_get(&incoming) != 0;
}

bool mc_ble_pairing_requested(void)
{
    return atomic_cas(&pairing, 1, 0);
}

uint32_t mc_ble_generation(void)
{
    k_spinlock_key_t key = k_spin_lock(&guard);
    uint32_t result = generation;
    k_spin_unlock(&guard, key);
    return result;
}

/* A held reference prevents reuse of the sole connection during I/O.
 * A restored CCC by itself cannot trigger delivery to a new client. */
static struct bt_conn *session(uint32_t expected, bool *ready)
{
    k_spinlock_key_t key = k_spin_lock(&guard);
    struct bt_conn *conn = active && !retiring && generation == expected
                         ? bt_conn_ref(active) : NULL;
    if (ready) *ready = data_seen;
    k_spin_unlock(&guard, key);
    return conn;
}

#ifdef CONFIG_BT_CTLR_TX_PWR_DYNAMIC_CONTROL
int mc_ble_set_tx_power(int8_t dbm)
{
    if (!atomic_get(&started)) {
        atomic_set(&adv_power, dbm);
        return 0;
    }
    if (atomic_get(&started) != 2) return -EAGAIN;
    int rc = write_power(BT_HCI_VS_LL_HANDLE_TYPE_ADV, 0, dbm);
    if (rc) return rc;
    struct bt_conn *conn = session(mc_ble_generation(), NULL);
    if (conn) {
        uint16_t handle;
        rc = bt_hci_get_conn_handle(conn, &handle);
        if (!rc) rc = write_power(BT_HCI_VS_LL_HANDLE_TYPE_CONN, handle,
                                  mc_ble_advertising_power());
        bt_conn_unref(conn);
    } else {
        int state = atomic_get(&advertising);
        if (state == FAST || state == SLOW) rc = advertise_or_refresh(false, true);
    }
    return rc;
}
#endif

static bool subscribed(struct bt_conn *conn)
{
    return bt_conn_get_security(conn) >= BT_SECURITY_L3 &&
           bt_gatt_is_subscribed(conn, UART_TX, BT_GATT_CCC_NOTIFY);
}

#ifdef MESH_ZEPHYR_NATIVE
/* Restrict only an authenticated, bonded client that actually spoke the
 * Companion protocol. Keep the filter installed until the next reboot. */
int mc_ble_claim_peer(uint32_t expected, uint8_t *type, uint8_t peer[6])
{
    bool ready;
    struct bt_conn *conn = session(expected, &ready);
    if (!conn) return -ENOTCONN;
    const bt_addr_le_t id = *bt_conn_get_dst(conn);
    int rc = -EAGAIN;
    if (ready && subscribed(conn) && id.type <= BT_ADDR_LE_RANDOM &&
        (id.type != BT_ADDR_LE_RANDOM || BT_ADDR_IS_STATIC(&id.a))) {
        rc = apply_peer(&id);
        if (!rc) {
            *type = id.type == BT_ADDR_LE_PUBLIC ? 1 : 2;
            for (unsigned i = 0; i < 6; i++) peer[i] = id.a.val[5 - i];
        }
    }
    bt_conn_unref(conn);
    return rc;
}
#endif

int mc_ble_get_timing(struct mc_ble_timing *timing)
{
    struct bt_conn *conn = session(mc_ble_generation(), NULL);
    if (!conn) return -ENOTCONN;
    struct bt_conn_info info;
    int rc = bt_conn_get_info(conn, &info);
    if (!rc) {
        timing->interval = info.le.interval;
        timing->latency = info.le.latency;
        timing->timeout = info.le.timeout;
    }
    bt_conn_unref(conn);
    return rc;
}

int mc_ble_request_interval(uint32_t expected, uint16_t units)
{
    if (units && (units < 6 || units > 2400)) return -EINVAL;
    bool ready;
    struct bt_conn *conn = session(expected, &ready);
    if (!conn) return -ENOTCONN;
    /* Match the nRF52 Companion: allow twelve intervals, capped at 32s. */
    const struct bt_le_conn_param params = {
        .interval_min = units ? units : CONFIG_BT_PERIPHERAL_PREF_MIN_INT,
        .interval_max = units ? units : CONFIG_BT_PERIPHERAL_PREF_MAX_INT,
        .latency = CONFIG_BT_PERIPHERAL_PREF_LATENCY,
        .timeout = CLAMP((3U * units + 1U) / 2U, CONFIG_BT_PERIPHERAL_PREF_TIMEOUT, 3200U),
    };
    int rc = ready && subscribed(conn) ? bt_conn_le_param_update(conn, &params) : -EAGAIN;
    bt_conn_unref(conn);
    return rc;
}

bool mc_ble_connected(void)
{
    struct bt_conn *conn = session(mc_ble_generation(), NULL);
    if (!conn) return false;
    bool connected = subscribed(conn);
    bt_conn_unref(conn);
    return connected;
}

int mc_ble_disconnect(void)
{
    return mc_ble_disconnect_session(mc_ble_generation());
}

int mc_ble_disconnect_session(uint32_t expected)
{
    struct bt_conn *conn = session(expected, NULL);
    if (!conn) return -ENOTCONN;
    int rc = bt_conn_disconnect(conn, BT_HCI_ERR_REMOTE_USER_TERM_CONN);
    bt_conn_unref(conn);
    return rc;
}

size_t mc_ble_tx_capacity(uint32_t expected)
{
    bool ready;
    struct bt_conn *conn = session(expected, &ready);
    if (!conn) return 0;
    uint16_t mtu = ready && subscribed(conn) ? bt_gatt_get_mtu(conn) : 0;
    bt_conn_unref(conn);
    return mtu > 3 ? mtu - 3 : 0;
}

int mc_ble_receive(uint8_t *dest, size_t capacity, uint32_t *source)
{
    if (!dest || !source) return -EINVAL;
    if (capacity < MC_BLE_FRAME_MAX) return -EMSGSIZE;
    if (!k_msgq_num_used_get(&incoming) || !mc_ble_connected()) return 0;

    struct frame frame;
    while (!k_msgq_get(&incoming, &frame, K_NO_WAIT)) {
        if (frame.generation == mc_ble_generation()) {
            memcpy(dest, frame.bytes, frame.len);
            *source = frame.generation;
            return frame.len;
        }
    }
    return 0;
}

struct notification {
    struct k_work work;
    struct bt_conn *conn;
    const uint8_t *src;
    uint16_t len;
    int result;
};

static void submit_notification(struct k_work *work)
{
    struct notification *item = CONTAINER_OF(work, struct notification, work);
    item->result = bt_gatt_notify(item->conn, UART_TX, item->src, item->len);
}

int mc_ble_send(uint32_t expected, const uint8_t *src, size_t len)
{
    if (!src || !len) return -EINVAL;
    if (len > MC_BLE_FRAME_MAX) return -EMSGSIZE;
    if (k_current_get() == k_work_queue_thread_get(&k_sys_work_q)) return -EDEADLK;
    bool ready;
    struct bt_conn *conn = session(expected, &ready);
    if (!conn) return -ENOTCONN;

    int rc;
    if (!ready || !subscribed(conn)) {
        rc = -EAGAIN;
    } else if (len + 3 > bt_gatt_get_mtu(conn)) {
        rc = -EMSGSIZE;
    } else {
        /* In Zephyr 4.3, ATT waits indefinitely for TX buffers from a
         * normal thread. The system workqueue gets an immediate error.
         * Wait for that submission only, keeping this frame and the
         * connection reference alive. MeshCore handles any retries. */
        struct notification item = { .conn = conn, .src = src, .len = len };
        struct k_work_sync sync;
        k_work_init(&item.work, submit_notification);
        rc = k_work_submit(&item.work);
        if (rc >= 0) {
            k_work_flush(&item.work, &sync);
            rc = item.result;
        }
    }
    bt_conn_unref(conn);
    return rc ? rc : (int)len;
}
