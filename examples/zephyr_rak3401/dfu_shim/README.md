# OTAFIX Secure DFU transport experiment

The Zephyr FE59 service connects Nordic's control point and packet
characteristics to the original OTAFIX object parser and vector validator.
The application is an **SRAM-only link and emulation fixture**. Its main
function returns immediately. It never starts Bluetooth, advertises, writes
flash, installs an image or requests a reset. Use the ELF with the test
below only. The linker may warn about an executable, writable RAM segment.

## Reproduce

Use the [Zephyr 4.3 environment](../README.md#reproduce) and a local
Adafruit_nRF52_Bootloader_OTAFIX checkout. Tested at
`45b65078dd9130d74b53e143d15b199312dbb0ea`. The Python check needs
`pyelftools` and `unicorn==2.1.4`. From the MeshCore root run

```sh
set -eu
src=examples/zephyr_rak3401/dfu_shim
loader=$(realpath ../Adafruit_nRF52_Bootloader_OTAFIX)
modules=$(dirname "$ZEPHYR_BASE")/modules
out=$(mktemp -d)
for baseline in OFF ON; do
  cmake -GNinja -S "$src" -B "$out/$baseline" \
    -DBOARD=mesh_rak3401/nrf52840 -DOTAFIX="$loader" -DSHIM_BASELINE="$baseline" \
    "-DZEPHYR_MODULES=$modules/hal/cmsis_6;$modules/hal/nordic;$modules/crypto/mbedtls"
  cmake --build "$out/$baseline"
done
python3 -B "$src/check.py" "$out/OFF/zephyr/zephyr.elf"
arm-none-eabi-size "$out/OFF/zephyr/zephyr.elf" "$out/ON/zephyr/zephyr.elf"
```

The test executes the linked ARM callbacks with simulated subscription and
notification delivery. It checks UUIDs, ATT framing, SELECT, CREATE, packet
receipts, CRC, metadata validation, storage refusal, failed notification
and disconnect. Synthetic metadata uses OTAFIX's test hardware ID 0x3401
and FWID 0xb6. The first DATA EXECUTE always returns NOT_PERMITTED, even
for valid vectors. No storage, signing or installation policy is provided.

With GNU Arm 14.2.1 the service added 2,492 bytes of text and 16 bytes of
initialized data to this Zephyr link. The parser session itself takes
4,436 bytes in RAM. Linker alignment affects the total RAM difference.
The complete fixture occupied 126,732 bytes of SRAM, including code and
the Bluetooth stack. This measures reuse on a Zephyr target. It cannot
establish that a production bootloader fits 40 KiB.

## Compressed size experiment

For the same RAK3401 build, use clean output directories and add
`"-DEXTRA_CONF_FILE=../lto.conf;../compact.conf;../packed/size12.conf"`
to both CMake invocations above. With the [probe packer](../packed/README.md)
on PATH, measure the load image only. The temporary file includes linker
padding. Do not flash it.

```sh
for mode in OFF ON; do
  arm-none-eabi-objcopy -O binary "$out/$mode/zephyr/zephyr.elf" "$out/load"
  PYTHONPATH="$loader/tools" python3 -B - "$out/load" <<'PY'
from pathlib import Path
import sys
from pack_boot_code import pack
raw = Path(sys.argv[1]).read_bytes()
print(len(raw), len(pack(raw, thumb_calls=True, level=9)))
PY
done
```

| SRAM test fixture | Load bytes | Compressed bytes |
| --- | ---: | ---: |
| Zephyr without the service | 99,612 | 43,598 |
| Zephyr with Secure DFU callbacks | 99,628 | 45,048 |

The compressed service build exceeds 40 KiB by 4,088 bytes before adding
the unpacker or a recovery backend. Its uncompressed SRAM usage including
the zero-initialized data and stacks was 125,976 bytes. Link optimization
can remove paths unreachable with the storage stub. These results measure
the fixture only. The callback tests above used the non-LTO ELF.

On-device Bluetooth, client interoperability, notification retries, resume
across connections, power checks, signature validation, durable writes and
recovery after interruption remain untested.
