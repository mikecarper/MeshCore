"""Test the native USB mOTA owner on one idle bench Companion with an empty catalog."""
import argparse
import functools
import operator
import time

import serial
from serial.tools.list_ports import comports


def check(port, needle):
    data = port.read_until(needle, 512)
    if not data.endswith(needle):
        raise RuntimeError(f"missing {needle!r} after {len(data)} bytes")
    return data


def attach(port, *, detach=True):
    port.write(b"ota folder on\r")
    check(port, b"MS\x01\x01")
    response = b"ms\x01\x00\x00"
    port.write(response + bytes([functools.reduce(operator.xor, response)]))
    check(port, b"OK folder attached")
    check(port, b"0/0 host mOTAs")
    if detach:
        port.write(b"ota folder off\r")
        check(port, b"OK folder detached")


def run(uid):
    device, = [p.device for p in comports() if p.serial_number == uid
               and p.product == "MeshCore Zephyr"]
    with serial.Serial(device, 115200, timeout=3, write_timeout=2, exclusive=True) as port:
        time.sleep(.3)
        port.write(b"\r+++MESHCORE-TERM-START\r")
        time.sleep(.3)
        port.reset_input_buffer()
        port.write(b"ota status\r")
        check(port, b"install:disabled")
        port.write(b"ota folder\r")
        check(port, b"folder=off")
        attach(port)
        port.write(b"ota folder\r")
        check(port, b"folder=off")
        print("PASS terminal, source-only, empty catalog and return to terminal")
        port.write(b"+++MESHCORE-TERM-STOP\r")
        time.sleep(.3)
        port.reset_input_buffer()
        attach(port)
        port.write(b"\r+++MESHCORE-TERM-START\r")
        time.sleep(.3)
        port.write(b"ver\r")
        check(port, b"Companion v")
        print("PASS binary-mode attach, detach and terminal re-entry")
        # Simulate a host disappearing before it can send the stop token.
        attach(port, detach=False)
    time.sleep(.5)
    with serial.Serial(device, 115200, timeout=3, write_timeout=2, exclusive=True) as port:
        time.sleep(.3)
        port.write(b"\r+++MESHCORE-TERM-START\r")
        time.sleep(.3)
        port.write(b"ota folder\r")
        check(port, b"folder=off")
        port.write(b"+++MESHCORE-TERM-STOP\r")
        print("PASS releasing the folder on host disconnect")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("serial_number")
    run(parser.parse_args().serial_number)
