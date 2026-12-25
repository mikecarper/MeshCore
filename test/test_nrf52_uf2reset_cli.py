#!/usr/bin/env python3
"""Pin local UF2 reset support across every nRF52 text CLI family."""

from pathlib import Path
import re


ROOT = Path(__file__).resolve().parents[1]

main_board = (ROOT / "src/MeshCore.h").read_text()
nrf_board_h = (ROOT / "src/helpers/NRF52Board.h").read_text()
nrf_board_cpp = (ROOT / "src/helpers/NRF52Board.cpp").read_text()
common = (ROOT / "src/helpers/CommonCLI.cpp").read_text()
companion = (ROOT / "examples/companion_radio/MyMesh.cpp").read_text()
chat = (ROOT / "examples/simple_secure_chat/main.cpp").read_text()

# One board capability owns the retained-register transaction. This reaches
# every NRF52Board subclass, including variants which override handleCommand().
assert "virtual bool rebootToUf2Bootloader() { return false; }" in main_board
assert "bool rebootToUf2Bootloader() override;" in nrf_board_h
assert "bool NRF52Board::rebootToUf2Bootloader()" in nrf_board_cpp
assert "return rebootToBootloader(DFU_MAGIC_UF2_RESET);" in nrf_board_cpp
assert "return rebootToBootloader(DFU_MAGIC_OTA_RESET);" in nrf_board_cpp
assert "#define DFU_MAGIC_OTA_RESET 0xA8" in nrf_board_cpp
assert "mesh_nrf52::softdeviceIsEnabled(sd_enabled) != NRF_SUCCESS" in nrf_board_cpp
clear = nrf_board_cpp.index("sd_power_gpregret_clr(0, 0xFF)")
set_magic = nrf_board_cpp.index("sd_power_gpregret_set(0, entry)")
reset = nrf_board_cpp.index("NVIC_SystemReset();", set_magic)
assert clear < set_magic < reset
assert "NRF_POWER->GPREGRET = entry" in nrf_board_cpp

# CommonCLI covers repeater, room-server, and sensor roles. Companion and
# Terminal Chat have independent parsers, so each must delegate explicitly.
assert "mesh::cli::isUf2ResetCommand(command)" in common
assert "_board->rebootToUf2Bootloader()" in common
assert "sender_timestamp == 0" in common

assert "sender_timestamp == 0 && mesh::cli::isUf2ResetCommand(command)" in companion
assert "board.rebootToUf2Bootloader()" in companion
assert "sender_timestamp == 0 && handleDirectCommand(command, reply, reply_capacity)" in companion
direct = companion.split("bool MyMesh::handleDirectCommand", 1)[1]
# Native Zephyr handles recovery separately from the Arduino scheduler.
ota = direct.split("#if defined(NRF52_PLATFORM)", 1)[1].split("  }\n#endif", 1)[0]
native, arduino = ota.split("#else", 1)
assert "return mesh_recovery_command(command, reply, reply_size);" in native
assert 'strcmp(command, "start ota") == 0' in ota
assert arduino.index("prepareForUiShutdown()") < arduino.index("_scheduled_ble_dfu = true")
assert ota.index("futureMillis(1000)") < ota.index("OK - Bluetooth DFU scheduled")
assert 'strcmp(command, "start ota legacy") == 0' in ota and 'strcmp(command, "start ota legacy") == 0' in common
assert 'strcmp(command, "start ota secure") == 0' in ota and 'strcmp(command, "start ota secure") == 0' in common
assert 'const bool legacy = strcmp(command, "start ota secure") != 0;' in common
assert ota.index("supportsLegacyBleDfuEntry()") < ota.index("_scheduled_ble_dfu = true")
assert "if (!prepareForUiShutdown() || !board.rebootToBleBootloader(legacy))" in companion
assert "DFU_MAGIC_OTA_LEGACY = 0x72" in nrf_board_cpp
assert "identity.boot_version >= 0x02041501u" in nrf_board_cpp
assert "supportsLegacyBleDfuEntry() && rebootToBootloader(DFU_MAGIC_OTA_LEGACY)" in nrf_board_cpp
assert "_board->rebootToBleBootloader(legacy)" in common
help_start = companion.index('  } else if (strcmp(command, "help") == 0) {')
help_end = companion.index('  } else if (handleCommand(command, 0, local_reply))', help_start)
help_body = companion[help_start:help_end]
help_output = re.search(r"auto& (\w+) = terminalOutput\(\);", help_body)
assert help_output
# Bounded help writes use the cached selected stream; UF2 help stays nRF-only.
assert '#include "CompanionHelp.inc"' in help_body
assert (f'#define MESH_COMPANION_HELP_LINE_BEGIN {help_output[1]}.println('
        in help_body)
assert 'mesh::companion::writePackedCompanionHelp(output);' in help_body
help_fragments = (ROOT / "examples/companion_radio/CompanionHelp.inc").read_text()
packed_help = (ROOT / "examples/companion_radio/CompanionHelpPacked.cpp").read_text()
assert '#include "CompanionHelp.inc"' in packed_help
assert re.search(
    r"#if defined\(NRF52_PLATFORM\)\s+"
    r'MESH_COMPANION_HELP_LINE_BEGIN\s+"  start ota \[secure\] \(Bluetooth DFU\)"\s+'
    r'MESH_COMPANION_HELP_LINE_END\s+'
    r'MESH_COMPANION_HELP_LINE_BEGIN\s+"  uf2reset"\s+'
    r"MESH_COMPANION_HELP_LINE_END\s+#endif",
    help_fragments,
)

assert "mesh::cli::isUf2ResetCommand(command)" in chat
assert "board.rebootToUf2Bootloader()" in chat
assert 'Serial.println("   uf2reset");' in chat

# Platform register manipulation must not be copied into role-specific CLI
# files; otherwise one role can drift again.
for role_source in (common, companion, chat):
    assert "DFU_MAGIC_UF2_RESET" not in role_source
    assert "sd_power_gpregret_set" not in role_source

print("test_nrf52_uf2reset_cli: PASS")
