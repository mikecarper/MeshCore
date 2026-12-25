"""Build and compare link-only RAK3401 BLE probes, using a local Zephyr workspace."""

import argparse
import os
from pathlib import Path
import subprocess

from elftools.elf.elffile import ELFFile

APP = Path(__file__).resolve().parent
FLASH = (0x26000, 0xED000)
RAM = (0x20008000, 0x20030000)
PAGE = 4096
VARIANTS = {"": "", "-lto": "lto.conf", "-compact": "lto.conf;compact.conf"}


def build(folder, profile, flags):
    workspace = Path(os.environ["ZEPHYR_BASE"]).resolve().parent
    hal = workspace / "modules/hal"
    modules = ";".join(str(hal / name) for name in ("cmsis_6", "nordic"))
    subprocess.run([
        "cmake", "-GNinja", "-S", APP, "-B", folder, "-DBOARD=rak4631/nrf52840",
        f"-DPROBE={profile}", f"-DEXTRA_CONF_FILE={flags}", f"-DZEPHYR_MODULES={modules}",
        f"-DUSER_CACHE_DIR={folder.parent / 'cache'}",
    ], check=True)
    subprocess.run(["cmake", "--build", folder], check=True)


def span(ranges, bounds):
    start, limit = bounds
    if not ranges or min(lo for lo, _ in ranges) != start or any(hi > limit for _, hi in ranges):
        raise ValueError(f"Expected image inside {start:#x}..{limit - 1:#x}, got {ranges}")
    return max(hi for _, hi in ranges) - start


def measure(folder, profile, suffix):
    directory = folder / "zephyr"
    config = dict(line.split("=", 1) for line in (directory / ".config").read_text().splitlines()
                  if line.startswith("CONFIG_"))
    ble = profile != "kernel"
    dual = profile == "recovery"
    expected = {
        "SOC_NRF52840": "y", "BT": "y" if ble else "n", "LTO": "y" if suffix else "n",
        "FLASH_LOAD_OFFSET": hex(FLASH[0]), "FLASH_LOAD_SIZE": hex(FLASH[1] - FLASH[0]),
        "SRAM_BASE_ADDRESS": hex(RAM[0]), "SRAM_SIZE": str((RAM[1] - RAM[0]) // 1024),
        "BUILD_OUTPUT_HEX": "n", "BUILD_OUTPUT_BIN": "n", "BUILD_OUTPUT_UF2": "n",
        "BT_LL_SOFTDEVICE": "n", "FLASH": "n", "HW_STACK_PROTECTION": "y",
    }
    if ble:
        mtu = 247 if dual else 23
        expected.update(BT_LL_SW_SPLIT="y", BT_LLL_VENDOR_NORDIC="y", BT_HCI_HOST="y",
                        BT_MAX_CONN="1", BT_SMP="n", BT_GATT_DYNAMIC_DB="y",
                        BT_CTLR_TX_PWR_DBM="8" if dual else "4",
                        BT_ASSERT="y", BT_PERIPHERAL="y", BT_L2CAP_TX_MTU=str(mtu),
                        BT_BUF_ACL_TX_SIZE=str(mtu + 4), BT_BUF_ACL_RX_SIZE=str(mtu + 4))
        for option in ("BT_ASSERT_VERBOSE", "BT_GATT_READ_MULTIPLE", "BT_GATT_READ_MULT_VAR_LEN"):
            expected[option] = "n" if suffix == "-compact" else "y"
    if dual:
        expected.update(BT_CTLR_DATA_LENGTH_MAX="251")
    for key, value in expected.items():
        if config.get("CONFIG_" + key, "n") != value:
            raise ValueError(f"{folder}: expected CONFIG_{key}={value}")

    with (directory / "zephyr.elf").open("rb") as stream:
        elf = ELFFile(stream)
        symbols = {sym.name for sym in elf.get_section_by_name(".symtab").iter_symbols()
                   if sym["st_shndx"] != "SHN_UNDEF"}
        for symbol, present in (("lll_adv_prepare", ble), ("legacy_dfu", ble),
                                ("secure_dfu", dual), ("device_info", dual),
                                ("handoff_requests", profile == "buttonless")):
            if (symbol in symbols) != present:
                raise ValueError(f"{folder}: unexpected presence or absence of {symbol}")

        flash, ram = [], []
        for seg in elf.iter_segments(type="PT_LOAD"):
            physical, virtual = seg["p_paddr"], seg["p_vaddr"]
            # Initialized data has a flash load address and a RAM execution address.
            if seg["p_filesz"]:
                flash.append((physical, physical + seg["p_filesz"]))
            if virtual != physical or not seg["p_filesz"]:
                ram.append((virtual, virtual + seg["p_memsz"]))
            elif physical + seg["p_memsz"] > FLASH[1]:
                raise ValueError(f"{folder}: invalid in-place segment")
        return span(flash, FLASH), span(ram, RAM)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path, help="Parent of the eight CMake build directories")
    parser.add_argument("--build", action="store_true", help="Build offline before measuring")
    args = parser.parse_args()
    results = {}
    for suffix, flags in VARIANTS.items():
        for profile in ("kernel", "buttonless", "recovery"):
            if profile == "kernel" and suffix == "-compact":
                continue  # Only BLE options change relative to kernel-lto.
            name = profile + suffix
            folder = args.output.resolve() / name
            if args.build:
                build(folder, profile, flags)
            results[name] = measure(folder, profile, suffix)

    print(f"{'Profile':22} {'Flash B':>8} {'Pages':>6} {'RAM B':>8} {'Above kernel B':>15}")
    for name, (flash, ram) in results.items():
        baseline = results["kernel-lto" if "-" in name else "kernel"][0]
        print(f"{name:22} {flash:8} {(flash + PAGE - 1) // PAGE:6} {ram:8} {flash - baseline:15}")


if __name__ == "__main__":
    main()
