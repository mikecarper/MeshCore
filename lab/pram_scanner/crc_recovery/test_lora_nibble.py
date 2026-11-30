"""Check the PRAM candidate search against a brute-force LoRa CRC reference."""
from binascii import crc_hqx
from ctypes import CDLL, c_char_p, c_uint, c_uint16, c_uint32
from pathlib import Path
from random import Random
import os
import subprocess
import tempfile


def lora_crc(data):
    return crc_hqx(data[:-2], 0) ^ int.from_bytes(data[-2:], 'big')


def main():
    with tempfile.TemporaryDirectory() as build:
        library = Path(build) / 'lora-nibble.so'
        source = Path(__file__).with_name('lora-nibble.c')
        subprocess.run([os.environ.get('CC', 'cc'), '-std=c99', '-Wall', '-Wextra', '-Werror',
                        '-O2', '-shared', '-fPIC', str(source), '-o', str(library)], check=True)
        repair = CDLL(str(library)).lora_nibble_candidate
        repair.argtypes = (c_char_p, c_uint, c_uint16)
        repair.restype = c_uint32

        rng = Random(2021)
        tested = 0
        for length in (2, 3, 4, 17, 101, 124, 132, 255):
            original = rng.randbytes(length)
            expected = lora_crc(original)
            assert repair(original, length, expected) == 0
            collisions = {}
            damaged = bytearray(original)
            for index in range(length):
                for shift in (0, 4):
                    for nibble in range(1, 16):
                        mask = nibble << shift
                        damaged[index] ^= mask
                        packet = bytes(damaged)
                        damaged[index] ^= mask
                        collisions.setdefault(lora_crc(packet), []).append((index << 8 | mask, packet))

            for matches in collisions.values():
                for candidate, packet in matches:
                    want = candidate if len(matches) == 1 else 0xffffffff
                    assert repair(packet, length, expected) == want, (length, candidate, want)
                    tested += 1

        assert repair(b'', 0, 0) == 0
        assert repair(b'\x00', 1, 0) == 0
        assert repair(bytes(256), 256, 0) == 0
        print(f'Checked {tested} corrupted payloads against the brute-force reference')


if __name__ == '__main__':
    main()
