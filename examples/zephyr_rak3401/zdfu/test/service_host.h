/* Deterministic host simulation. No Zephyr runtime, Bluetooth or real flash. */
#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <sys/types.h>


#define BUILD_ASSERT(x) _Static_assert(x, #x)
#define IS_ENABLED(x) 0
#define CONFIG_BT_MAX_CONN 1
#define CONFIG_BT_L2CAP_TX_MTU 247
#define CONFIG_BT_DEVICE_NAME_MAX 29
#define ARRAY_SIZE(a) (sizeof(a) / sizeof(a[0]))
#define ARG_UNUSED(x) (void)(x)
#define K_NO_WAIT 0
#define K_MSGQ_DEFINE(name, size, count, align) static struct queue name
struct queue { unsigned head, tail; };
struct k_spinlock { int held; };
typedef int k_spinlock_key_t;
static int k_spin_lock(struct k_spinlock *g) { assert(!g->held); return g->held = 1; }
static void k_spin_unlock(struct k_spinlock *g, int key) { assert(key == g->held); g->held = 0; }
typedef int atomic_t;
#define atomic_get(a) (*(a))
#define atomic_set(a, v) (*(a) = (v))
#define atomic_clear(a) atomic_set(a, 0)
static bool atomic_cas(int *p, int old, int value)
{
    if (*p != old) return false;
    *p = value;
    return true;
}
static int k_msgq_put(struct queue *, const void *, int);
static int k_msgq_get(struct queue *, void *, int);
static void k_msgq_purge(struct queue *q) { q->head = q->tail = 0; }
static uint32_t now_ms;
#define k_uptime_get_32() now_ms
static void sys_put_le16(uint16_t v, uint8_t *p) { p[0] = v; p[1] = v >> 8; }
static void sys_put_le32(uint32_t v, uint8_t *p) { sys_put_le16(v, p); sys_put_le16(v >> 16, p + 2); }
#define nrf_ficr_deviceaddr_get(reg, index) ((index) ? 0x1234 : 0xfedcbaffu)
#define BT_ADDR_LE_RANDOM 1
#define BT_ID_DEFAULT 0
typedef struct { int type; struct { uint8_t val[6]; } a; } bt_addr_le_t;
static int bt_id_create(bt_addr_le_t *addr, uint8_t *irk)
{
    assert(!irk && addr->type == BT_ADDR_LE_RANDOM);
    assert(!memcmp(addr->a.val, "\x01\xba\xdc\xfe\x34\xd2", 6));
    return 0;
}
#define bt_enable(cb) 0
static const char *device_name;
static int bt_set_name(const char *name) { device_name = name; return 0; }
#define bt_get_name() device_name
struct bt_data { const void *data; size_t len; };
#define BT_DATA_BYTES(type, ...) {NULL, 0}
#define BT_DATA(type, d, count) {d, count}
static unsigned ads, drops, resets, activity;
static int ad_result;
#define bt_le_adv_start(param, ad, count, sd, ns) advertise_mock(ad, count)
static int advertise_mock(const struct bt_data *ad, size_t count)
{
    assert(count == 3 && !strcmp(ad[2].data, "RadioDFU"));
    ++ads;
    return ad_result;
}
struct bt_conn { unsigned refs; };
static struct bt_conn client;
static struct bt_conn *bt_conn_ref(struct bt_conn *c) { ++c->refs; return c; }
static void bt_conn_unref(struct bt_conn *c) { assert(c->refs); --c->refs; }
#define bt_conn_disconnect(c, reason) (++drops)
#define BT_CONN_CB_DEFINE(name) struct { void (*connected)(struct bt_conn *, uint8_t); \
    void (*disconnected)(struct bt_conn *, uint8_t); } name
struct bt_gatt_attr { int id; };
#define BT_GATT_SERVICE_DEFINE(name, ...) static struct { struct bt_gatt_attr attrs[6]; } name
#define BT_GATT_WRITE_FLAG_CMD 2
#define BT_GATT_ERR(x) (-1)
#define BT_GATT_CCC_NOTIFY 1
static bool subscribed;
#define bt_gatt_is_subscribed(c, attr, type) subscribed
struct bt_gatt_notify_params {
    const struct bt_gatt_attr *attr;
    const void *data;
    size_t len;
    void (*func)(struct bt_conn *, void *);
    void *user_data;
};
static struct bt_gatt_notify_params receipt;
static int notify_error;
static int bt_gatt_notify_cb(struct bt_conn *c, struct bt_gatt_notify_params *p);

#define active traffic_active
#include "../service.c"
#undef active

static struct frame qdata[ZDFU_RX_DEPTH];
static int k_msgq_put(struct queue *q, const void *in, int wait)
{
    assert(!wait);
    if (q->tail - q->head == ZDFU_RX_DEPTH) return -ENOMEM;
    memcpy(&qdata[q->tail++ % ZDFU_RX_DEPTH], in, sizeof(struct frame));
    return 0;
}
static int k_msgq_get(struct queue *q, void *out, int wait)
{
    assert(!wait);
    if (q->tail == q->head) return -ENOENT;
    memcpy(out, &qdata[q->head++ % ZDFU_RX_DEPTH], sizeof(struct frame));
    return 0;
}
static int bt_gatt_notify_cb(struct bt_conn *c, struct bt_gatt_notify_params *p)
{
    assert(!guard.held && c == &client && p->attr == CONTROL && p->len <= 15);
    if (!notify_error) receipt = *p;
    return notify_error;
}
