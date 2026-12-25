"""Exercise the Bleak client against local protocol fixtures, without a radio."""

import contextlib
import importlib.util
import io
from pathlib import Path
from types import SimpleNamespace
import unittest

spec = importlib.util.spec_from_file_location("hardware", Path(__file__).with_name("hardware.py"))
hardware = importlib.util.module_from_spec(spec)
spec.loader.exec_module(hardware)

TARGET = SimpleNamespace(address="00:00:00:00:00:01", name="MeshCore-Simulated",
                         board="t096", profile="dev", usb_serial=None, enter_legacy=False, enter_secure=False,
                         enter_default=False, signed_recovery=None, recovery_key=None, erased_kib=None)


class Companion:
    def __init__(self):
        self.services = self
        self.rx = SimpleNamespace(properties=["write", "write-without-response"],
                                  max_write_without_response_size=182)
        self.tx = SimpleNamespace(properties=["notify"])
        self.is_connected = True
        self.requests = []
        self.identity = b"redacted" * 4
        self.loader = b"OTAFIX2.4.22"
        self.bad_channel = False
        self.board = b"mesh_t096"
        self.version = b"v1.19-zephyr-dev"

    def get_service(self, service):
        return self if service == hardware.SERVICE else None

    def get_characteristic(self, uuid):
        return {hardware.RX: self.rx, hardware.TX: self.tx}[uuid]

    async def start_notify(self, tx, callback):
        assert tx is self.tx
        self.notify = callback

    async def stop_notify(self, tx):
        assert tx is self.tx
        self.notify = None

    async def write_gatt_char(self, rx, request, response):
        assert rx is self.rx
        self.requests.append((request, response))
        self.notify(self.tx, b"\x83")
        if request == b"\x16\x0e":
            reply = b"\x0d\x0e\x08\x04" + b"redacted".ljust(16, b".")
            reply = ((reply + self.board).ljust(60, b"\0") + self.version).ljust(82, b"\0")
        elif request.startswith(b"\x01" + bytes(7)):
            reply = (b"\x05\x01\0\0" + self.identity).ljust(64, b"\0")
        elif request == b"\x05":
            reply = b"\x09" + bytes(4)
        elif request == b"\x14":
            reply = b"\x0c" + bytes(10 if len(self.requests) > 4 else 2)
        elif request == b"\x38\x00":
            reply = b"\x18\0" + bytes(9)
        elif request == b"\x38\x02":
            reply = b"\x18\x02\x04" + bytes(27)
        elif request == b"\x04":
            self.notify(self.tx, b"\x02\x01\0\0\0")
            self.notify(self.tx, b"\x03" + b"redacted".ljust(147, b"."))
            reply = b"\x04" + bytes(4)
        elif request[0] == 31:
            name = b"redacted" if request[1] % 2 == 0 else b""
            reply = bytes((18, request[1] + int(self.bad_channel)))
            reply += name.ljust(32, b"\0") + b"redacted" * 2
        elif request == b"\x42get bootloader.ver\0":
            reply = b"\x1d> " + self.loader
        elif request == b"\x42get ota.recovery\0":
            reply = (b"\x1d> profile=MCZDFU02 receiver=0123456789abcdef key=123456789abcdef0 "
                     b"app_max_kib=640 erased_kib=60")
        elif request == b"\x42start ota legacy\0":
            reply = b"\x1dOK - Legacy Bluetooth DFU scheduled"
            self.is_connected = False
        elif request in (b"\x42start ota secure\0", b"\x42start ota\0"):
            reply = b"\x1dOK - Secure Bluetooth DFU scheduled"
            self.is_connected = False
        else:
            raise AssertionError("unexpected command")
        self.notify(self.tx, reply)


class TestHardware(unittest.IsolatedAsyncioTestCase):
    def setUp(self):
        self.client = Companion()
        self.args = SimpleNamespace(**vars(TARGET))
        output = io.StringIO()
        redirect = contextlib.redirect_stdout(output)
        redirect.__enter__()
        self.addCleanup(redirect.__exit__, None, None, None)
        self.output = output

    def test_exact_target(self):
        adv = SimpleNamespace(local_name=TARGET.name, service_uuids=[hardware.SERVICE])
        self.assertTrue(hardware.matches(TARGET, adv, self.args))
        self.args.address = "00:00:00:00:00:02"
        self.assertFalse(hardware.matches(TARGET, adv, self.args))
        self.args.address = TARGET.address
        adv.local_name += "more"
        self.assertFalse(hardware.matches(TARGET, adv, self.args))
        adv.local_name = TARGET.name
        adv.service_uuids = []
        self.assertFalse(hardware.matches(TARGET, adv, self.args))

    async def test_read_only_both_links(self):
        identity = await hardware.exercise(self.client, self.args, 1)
        await hardware.exercise(self.client, self.args, 2, identity)
        requests = self.client.requests
        self.assertEqual([(len(r), ack) for r, ack in requests if r[0] == 1],
                         [(20, True), (176, False)])
        self.assertEqual([r[1] for r, _ in requests if r[0] == 31], list(range(4)) * 2)
        self.assertTrue(all(r[0] in (1, 4, 5, 20, 22, 31, 56)
                            or r == b"\x42get bootloader.ver\0" for r, _ in requests))
        output = self.output.getvalue()
        self.assertEqual(output.count("saved_channels=2 queried=4"), 2)
        self.assertEqual(output.count("contacts=1 streamed=1"), 2)
        self.assertEqual(output.count("rx=4 tx=0"), 2)
        self.assertIn("loader=OTAFIX2.4.22", output)
        self.assertNotIn("redacted", output)

    async def test_refuse_wrong_device_or_data(self):
        self.args.enter_legacy = True
        for field, value in (("board", b"mesh_rak3401"), ("version", b"v1.19-zephyr-trial"),
                             ("identity", b"x" * 32),
                             ("bad_channel", True), ("loader", b"OTAFIX2.4.19")):
            client = Companion()
            setattr(client, field, value)
            with self.assertRaises(hardware.CheckError):
                await hardware.exercise(client, self.args, 2, self.client.identity)
            self.assertTrue(client.is_connected)
        self.assertNotIn("redacted", self.output.getvalue())

    async def test_explicit_bootloader(self):
        self.args.enter_legacy = True
        identity = await hardware.exercise(self.client, self.args, 1)
        self.assertTrue(self.client.is_connected)
        await hardware.exercise(self.client, self.args, 2, identity)
        self.assertFalse(self.client.is_connected)
        self.assertEqual(self.client.requests[-1], (b"\x42start ota legacy\0", True))
        self.assertNotIn("redacted", self.output.getvalue())

    async def test_cached_characteristic_size_after_reconnect(self):
        self.client.rx.max_write_without_response_size = 20

        async def acquire():
            self.client.mtu_size = 247

        self.client._backend = SimpleNamespace(_acquire_mtu=acquire)
        await hardware.exercise(self.client, self.args, 2, self.client.identity)
        self.assertIn("negotiated_mtu=247", self.output.getvalue())
        self.assertIn("APP_START tx=176", self.output.getvalue())

        async def small():
            self.client.mtu_size = 23

        self.client._backend = SimpleNamespace(_acquire_mtu=small)
        with self.assertRaises(hardware.CheckError):
            await hardware.exercise(self.client, self.args, 2, self.client.identity)

    async def test_signed_recovery(self):
        self.args.signed_recovery = "0123456789abcdef"
        await hardware.exercise(self.client, self.args, 2, self.client.identity)
        self.assertIn("erased_kib=60", self.output.getvalue())
        self.args.recovery_key = "123456789abcdef0"
        self.args.erased_kib = 60
        await hardware.exercise(self.client, self.args, 2, self.client.identity)
        self.args.signed_recovery = "0123456789abcde0"
        self.args.enter_secure = True
        with self.assertRaises(hardware.CheckError):
            await hardware.exercise(self.client, self.args, 2, self.client.identity)
        self.assertTrue(self.client.is_connected)

    async def test_mismatch_stops_before_dfu(self):
        self.args.signed_recovery = "0123456789abcdef"
        self.args.enter_secure = True
        for key, free in (("123456789abcdef1", 60), ("123456789abcdef0", 56)):
            self.args.recovery_key, self.args.erased_kib = key, free
            with self.assertRaises(hardware.CheckError):
                await hardware.exercise(self.client, self.args, 2, self.client.identity)
            self.assertTrue(self.client.is_connected)
            self.assertEqual(self.client.requests[-1][0], b"\x42get ota.recovery\0")

    async def test_explicit_secure(self):
        self.args.enter_secure = True
        self.client.loader = b"OTAFIX2.4.23-preview.3"
        await hardware.exercise(self.client, self.args, 2, self.client.identity)
        self.assertFalse(self.client.is_connected)
        self.assertEqual(self.client.requests[-1], (b"\x42start ota secure\0", True))

    async def test_default_entry_requires_signed_receiver(self):
        self.args.enter_default = True
        for receiver in (None, "0123456789abcde0"):
            self.args.signed_recovery = receiver
            with self.assertRaises(hardware.CheckError):
                await hardware.exercise(self.client, self.args, 2, self.client.identity)
            self.assertTrue(self.client.is_connected)
            self.assertFalse(any(b"start ota" in req for req, _ in self.client.requests))
        self.args.signed_recovery = "0123456789abcdef"
        identity = await hardware.exercise(self.client, self.args, 1)
        self.assertTrue(self.client.is_connected)
        await hardware.exercise(self.client, self.args, 2, identity)
        self.assertFalse(self.client.is_connected)
        self.assertEqual(self.client.requests[-1], (b"\x42start ota\0", True))
        self.assertIn("Secure DFU acknowledged", self.output.getvalue())


if __name__ == "__main__":
    unittest.main()
