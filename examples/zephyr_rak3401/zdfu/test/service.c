#include "service_host.h"
#include "metadata.h"

static unsigned writes, finishes;
uint32_t secure_dfu_max_image(void) { return 0xac000; }
uint16_t secure_dfu_fwid(void) { return 0xfffe; }
uint32_t secure_dfu_app_base(void) { return 0x26000; }
void secure_dfu_activity(void) { ++activity; }
secure_dfu_begin_t secure_dfu_begin(const secure_dfu_image_t *i)
{
    assert(i->size == 4112 && !i->bootloader && !guard.held);
    return SECURE_BEGIN_OK;
}
static bool fail_write;
bool secure_dfu_write(const uint32_t *data, uint32_t length)
{
    assert(data && !guard.held && length == (writes ? 16u : 4096u));
    ++writes;
    return !fail_write;
}
bool secure_dfu_finish(void) { ++finishes; return true; }
void zdfu_install_reset(void) { assert(session.completed && finishes == 1); ++resets; }

static void reconnect(void)
{
    disconnected(&client, 0);
    assert(!client.refs);
    zdfu_poll();
    connected(&client, 0);
    subscribed = true;
}
static void send_frame(bool ctrl, const uint8_t *bytes, size_t len)
{
    assert(receive(&client, ctrl ? CONTROL : PACKET, bytes, len, 0,
                   ctrl ? 0 : BT_GATT_WRITE_FLAG_CMD) == (ssize_t)len);
}
static void expect(uint8_t op, uint8_t status)
{
    zdfu_poll();
    assert(atomic_get(&tx) == SENDING);
    assert(receipt.len >= 3 && !memcmp(receipt.data, (uint8_t[]){0x60, op, status}, 3));
    receipt.func(&client, receipt.user_data);
    zdfu_poll();
}
#define CMD(...) do { uint8_t c[] = {__VA_ARGS__}; send_frame(true, c, sizeof(c)); expect(c[0], 1); } while (0)

static void first_page(void)
{
    CMD(1, 1, sizeof(metadata), 0, 0, 0);
    send_frame(false, metadata, sizeof(metadata));
    CMD(4);
    CMD(1, 2, 0, 16, 0, 0);
    uint8_t page[4096] = {0, 0, 1, 0x20, 9, 0x60, 2};
    for (unsigned i = 0; i < sizeof(page); i += 244)
        send_frame(false, page+i, i + 244 < sizeof(page) ? 244 : sizeof(page)-i);
    assert(!writes);
    CMD(3);
    assert(session.object_offset == 4096 && !writes);
}

int main(int argc, char **argv)
{
    assert(zdfu_start("") == -EINVAL);
    assert(zdfu_start("RadioDFU") == 0 && ads == 1);
    connected(&client, 0);
    uint8_t one = 4;
    assert(receive(&client, CONTROL, &one, 1, 0, 0) < 0);
    subscribed = true;
    assert(receive(&client, CONTROL, &one, 1, 0, BT_GATT_WRITE_FLAG_CMD) < 0);
    zdfu_poll();
    assert(drops == 1);
    reconnect();
    assert(receive(&client, PACKET, &one, 1, 0, 0) < 0);
    assert(receive(&client, PACKET, &one, 245, 0, BT_GATT_WRITE_FLAG_CMD) < 0);
    zdfu_poll();
    assert(drops == 2);
    reconnect();
    assert(receive(&client, CONTROL, &one, 1, 1, 0) < 0);
    send_frame(true, &one, 1);
    subscription_changed(NULL, 0);
    zdfu_poll();
    assert(drops == 3);
    reconnect();
    for (unsigned i = 0; i < ZDFU_RX_DEPTH; ++i) send_frame(true, &one, 1);
    assert(receive(&client, CONTROL, &one, 1, 0, 0) < 0);
    zdfu_poll();
    assert(drops == 4);
    ad_result = -ENOMEM;
    reconnect();
    assert(ads == 5);
    disconnected(&client, 0);
    ad_result = 0;
    zdfu_poll();
    connected(&client, 0);
    assert(ads == 6 && !writes && !activity);

    first_page();
    if (argc == 2 && !strcmp(argv[1], "failure")) {
        /* A flash error latches ownership until reset. */
        fail_write = true;
        send_frame(true, &one, 1);
        expect(4, 10);
        reconnect();
        send_frame(true, (uint8_t[]){1, 1, 32, 0, 0, 0}, 6);
        expect(1, 8);
        assert(writes == 1 && !finishes && !resets);
        now_ms = 60001;
        zdfu_poll();
        zdfu_poll();
        assert(drops == 5);
        return 0;
    }
    notify_error = -ENOMEM;
    send_frame(true, &one, 1);
    zdfu_poll();
    zdfu_poll();
    assert(writes == 1 && !resets && !finishes);
    notify_error = 0;
    expect(4, 1);
    reconnect();
    CMD(6, 1);
    CMD(4);
    CMD(6, 2);
    assert(session.committed == 4096 && writes == 1);
    CMD(4);
    CMD(2, 1, 0);
    CMD(1, 2, 16, 0, 0, 0);
    send_frame(false, (uint8_t[16]){0}, 16);
    expect(3, 1);
    send_frame(true, &one, 1);
    zdfu_poll();
    assert(writes == 2 && finishes == 1 && !resets && tx == SENDING);
    struct bt_gatt_notify_params stale = receipt;
    reconnect();
    CMD(6, 1);
    CMD(4);
    assert(!resets);
    CMD(6, 2);
    send_frame(true, &one, 1);
    zdfu_poll();
    stale.func(&client, stale.user_data);
    zdfu_poll();
    assert(!resets && tx == SENDING);
    receipt.func(&client, receipt.user_data);
    zdfu_poll();
    assert(!resets && drops == 4);
    now_ms = 299;
    zdfu_poll();
    assert(!resets && drops == 4);
    now_ms = 300;
    zdfu_poll();
    assert(!resets && drops == 5);
    if (argc == 2 && !strcmp(argv[1], "timeout")) {
        now_ms = 999;
        zdfu_poll();
        assert(!resets && drops == 6);
        ++now_ms;
    } else {
        disconnected(&client, 0);
    }
    zdfu_poll();
    assert(resets == 1 && writes == 2 && finishes == 1);
    return 0;
}
