"""Run the linked Zephyr transport callbacks with a simulated Bluetooth peer."""

import argparse
from pathlib import Path
import struct
import sys

from unicorn.arm_const import UC_ARM_REG_PC

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "rak_location/tests"))
from arm_image import ArmImage

# Zephyr 4.3.0, ARM Cortex-M ABI and minimal libc errno values.
EINVAL, EAGAIN, EALREADY, EMSGSIZE, ENOTCONN = 22, 11, 120, 122, 128
NAME, BUFFER, REPLY, SESSION = (0x20030000 + i * 256 for i in range(4))
PEER = 0x20031000
NUS = bytes.fromhex("9ecadc240ee5a9e093f3a3b50100406e")
MAX_FRAME = 176


def exercise(elf, broken_settings=False):
    image = ArmImage(elf)
    attributes = image.symbols["attr_mc_uart"]
    tx = attributes + 2 * 20
    rx = attributes + 6 * 20
    events, notifications, disconnects, timers = [], [], [], []
    mtu, security, subscribed, tx_result = 23, 1, False, 0
    name = b"MeshCore-LinkTest"
    write = image.cpu.mem_write
    write(NAME, name + b"\0")

    def read(addr, size):
        return bytes(image.cpu.mem_read(addr, size))

    def call(symbol, *args):
        return struct.unpack("<i", struct.pack("<I", image.call(symbol, *args)))[0]

    def fields(addr, count):
        data = []
        for i in range(count):
            kind, size, ptr = struct.unpack("<BB2xI", read(addr + i * 8, 8))
            data.append((kind, read(ptr, size)))
        assert sum(2 + len(val) for _, val in data) <= 31
        return data

    def start_adv():
        events.append((image.word(image.arg(0) + 8), fields(image.arg(1), image.arg(2)),
                       fields(image.arg(3), image.arg(4))))
        image.ret(0)

    def load_settings():
        assert read(image.arg(0), 3) == b"bt\0"
        events.append("load")
        image.ret(-5 if broken_settings else 0)

    def notify():
        attr, data, size = struct.unpack("<IIH", read(image.arg(1) + 4, 10))
        assert image.arg(0) == PEER and attr == tx
        notifications.append(read(data, size))
        image.ret(tx_result)

    def disconnect():
        disconnects.append(image.arg(0))
        image.ret(0)

    def request_security():
        assert image.arg(0) == PEER and image.arg(1) == 3
        events.append("secure")
        image.ret(0)

    def schedule():
        timers.append(image.arg(0))
        image.ret(1)

    for symbol in ("settings_subsys_init", "bt_enable", "bt_set_name", "bt_conn_unref",
                   "k_work_cancel_delayable", "k_work_cancel_delayable_sync", "bt_le_adv_stop"):
        image.hook(symbol, lambda: image.ret(0))
    image.hook("bt_get_name", lambda: image.ret(NAME))
    image.hook("bt_le_adv_start", start_adv)
    image.hook("settings_load_subtree", load_settings)
    image.hook("bt_conn_get_security", lambda: image.ret(security))
    image.hook("bt_conn_ref", lambda: image.ret(image.arg(0)))
    image.hook("bt_conn_set_security", request_security)
    image.hook("bt_conn_disconnect", disconnect)
    image.hook("bt_gatt_get_mtu", lambda: image.ret(mtu))
    image.hook("bt_gatt_is_subscribed", lambda: image.ret(int(subscribed)))
    image.hook("bt_gatt_notify_cb", notify)
    image.hook("k_work_reschedule", schedule)
    image.hook("z_impl_k_sched_current_thread_query", lambda: image.ret(0x20032000))
    # Execute the actual notification work item when the application
    # waits for submission. Keep the work pointer and return address.
    image.hook("k_work_submit", lambda: image.ret(1))
    image.hook("k_work_flush", lambda: image.cpu.reg_write(
        UC_ARM_REG_PC, image.symbols["submit_notification"]))

    # Fail closed before advertising when settings are unavailable.
    assert call("mc_ble_set_enabled", 1) == -EAGAIN
    assert call("mc_ble_set_pin", 1) == -EAGAIN
    assert call("mc_ble_start", 0, 1) == -EINVAL
    assert call("mc_ble_start", NAME, 1000000) == -EINVAL
    if broken_settings:
        assert call("mc_ble_start", NAME, 1) == -5
        assert events == ["load"]
        return
    assert call("mc_ble_start", NAME, 1234) == 0
    assert call("mc_ble_start", NAME, 1234) == -EALREADY
    payload = [(1, b"\x06"), (10, b"\x04"), (7, NUS)]
    assert events == ["load", (32, payload, [(9, name)])]
    assert read(image.word(attributes + 12) + 1, 16) == NUS
    for attr, index in ((tx, 3), (rx, 2)):
        assert read(image.word(attr) + 1, 16) == NUS[:12] + bytes([index]) + NUS[13:]
    assert image.word(rx + 8) == image.symbols["rx_write"]
    call("advertise_again", 0)
    call("recycled")
    call("advertise_again", 0)
    assert events[-1] == (244, payload, [(9, name)])

    call("connected", PEER, 0)
    assert events[-1] == "secure"
    assert call("app_passkey", PEER) == 1234
    assert call("mc_ble_set_pin", 2345) == 0
    assert call("mc_ble_set_pin", 1000000) == -EINVAL
    assert call("app_passkey", PEER) == 2345
    assert call("mc_ble_pairing_requested") == 1
    assert call("mc_ble_pairing_requested") == 0
    generation = call("mc_ble_generation")
    packet = bytes(range(MAX_FRAME))
    write(BUFFER, packet)

    def receive(size=MAX_FRAME, offset=0, flags=0):
        return call("rx_write", PEER, rx, BUFFER, size, offset, flags)

    def send(size=MAX_FRAME):
        return call("mc_ble_send", generation, BUFFER, size)

    def dequeue():
        return call("mc_ble_receive", REPLY, MAX_FRAME, SESSION)

    security = 2
    assert receive() == -5 and call("mc_ble_connected") == 0
    security = 4
    call("security_changed", PEER, security, 0)
    assert call("mc_ble_connected") == 0
    subscribed = True
    assert call("mc_ble_connected") == 1
    assert send(1) == -EAGAIN  # Restored CCC is not enough.
    assert call("mc_ble_tx_capacity", generation) == 0
    assert receive(0) == -13 and receive(MAX_FRAME + 1) == -13
    assert receive(offset=1) == -13 and receive(flags=1) == -3
    assert dequeue() == 0
    assert receive(1, flags=2) == 1 and receive() == MAX_FRAME
    assert call("mc_ble_rx_pending") == 1
    assert dequeue() == 1 and dequeue() == MAX_FRAME
    assert call("mc_ble_rx_pending") == 0
    assert image.word(SESSION) == generation and read(REPLY, MAX_FRAME) == packet
    assert dequeue() == 0
    assert send() == -EMSGSIZE and notifications == []  # No partial frame at MTU 23.
    mtu = 185
    assert call("mc_ble_tx_capacity", generation) == 182
    assert send(MAX_FRAME + 1) == -EMSGSIZE
    assert send() == MAX_FRAME and notifications == [packet]
    subscribed = False
    assert send() == -EAGAIN and notifications == [packet]
    subscribed = True
    tx_result = -12
    assert send() == -12
    call("expire_idle", 0)
    assert disconnects == []
    for _ in range(12):
        assert receive() == MAX_FRAME
    assert receive() == -17
    call("disconnected", PEER, 0)
    call("recycled")
    call("advertise_again", 0)
    assert events[-1] == (32, payload, [(9, name)])
    call("connected", PEER, 0)
    assert dequeue() == 0 and send() == -ENOTCONN
    assert call("mc_ble_disconnect_session", generation) == -ENOTCONN
    assert generation != call("mc_ble_generation")
    call("expire_idle", 0)
    assert disconnects == [PEER]
    call("security_changed", PEER, 2, 0)
    assert disconnects == [PEER, PEER]
    assert receive() == MAX_FRAME
    assert call("mc_ble_set_enabled", 0) == 0
    assert call("mc_ble_connected") == 0 and call("mc_ble_rx_pending") == 0
    assert call("mc_ble_set_enabled", 1) == 0
    assert receive() == -14  # The previous peer is still disconnecting.
    call("disconnected", PEER, 0)
    call("recycled")
    call("advertise_again", 0)
    assert events[-1] == (32, payload, [(9, name)])
    assert call("mc_ble_set_enabled", 0) == 0
    num_events = len(events)
    call("recycled")
    call("advertise_again", 0)
    assert len(events) == num_events
    assert timers
    print("PASS", elf, "startup, advertising, passkey, UART frames, errors and reconnect")


if __name__ == "__main__":
    if not __debug__:
        raise SystemExit("Run without -O to enable checks")
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("elf", type=Path)
    args = parser.parse_args()
    exercise(args.elf, broken_settings=True)
    exercise(args.elf)
